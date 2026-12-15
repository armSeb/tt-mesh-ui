#!/usr/bin/env python3
"""
mkmap - compile an OpenStreetMap extract (.osm.pbf) into a TTMAP file for tt-mesh-ui.

All the heavy work happens here, once, so that the TomTom only reads and draws:
  * features sorted into draw classes (classes.py), coastline turned into sea polygons
  * Web Mercator projection, generalisation for every zoom level (simplification,
    removal of what is too small to be seen), clipping into 256 px tiles
  * coordinates as 16-bit integers in 1/16 px relative to the tile, delta + varint coded
  * labels (places, street names following the road) placed and de-collided here,
    stored per tile as positioned glyphs; the glyph bitmaps (with halo) are in the file

    mkmap.py region.osm.pbf out.ttm [--zmin 9] [--zmax 17] [--light]
    mkmap.py --header app/map/ttmap_classes.h
"""
import sys, os, math, struct, argparse, time, collections
import numpy as np
import shapely
from shapely import geometry as G
import osmium
from PIL import Image, ImageFont, ImageFilter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from classes import CLASSES, BY_NAME, ID, FONTS, AREA, LINE, osm_class

ZB = 20                       # projected coordinates are world pixels at zoom ZB
WB = 256.0 * (1 << ZB)
SUB = 16                      # 1/16 px fixed point in the file
BUF = 24                      # tile clipping margin, px (wide strokes, joins)
MAGIC = b"TTMAP\x01\x00\x00"
SEA_BG = False
HDR_BOX = None


def rgb565(h):
    r, g, b = (h >> 16) & 255, (h >> 8) & 255, h & 255
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def log(*a):
    print("[%6.1fs]" % (time.time() - T0), *a, flush=True)


# ------------------------------------------------------------------ projection
def _proj(a):
    lon = a[:, 0]
    lat = np.radians(np.clip(a[:, 1], -85.0511, 85.0511))
    x = (lon + 180.0) / 360.0 * WB
    y = (1.0 - np.log(np.tan(lat) + 1.0 / np.cos(lat)) / math.pi) / 2.0 * WB
    return np.column_stack([x, y])


def project(g):
    return shapely.transform(g, _proj)


# ---------------------------------------------------------------------- input
class Data:
    def __init__(self):
        self.geoms, self.cls = [], []            # projected features
        self.places = []                         # (prio, name, x, y, font, color, minz)
        self.streets = collections.defaultdict(list)   # (name, cls) -> [lines]
        self.coast = []


PLACES = {   # place -> (priority, font, min zoom)
    "city": (0, 3, 9), "town": (1, 3, 10), "island": (2, 3, 11), "village": (3, 2, 12),
    "suburb": (4, 1, 13), "quarter": (5, 1, 14), "islet": (6, 1, 13), "hamlet": (7, 1, 14),
    "neighbourhood": (8, 1, 15), "locality": (9, 1, 15),
}
STREET_MINZ = {"PRIMARY": 14, "TRUNK": 14, "MOTORWAY": 14, "SECONDARY": 14, "TERTIARY": 15,
               "MINOR": 15, "PEDESTRIAN": 16, "SERVICE": 16}


def read_pbf(path):
    d = Data()
    wkb = osmium.geom.WKBFactory()
    n = 0
    for o in osmium.FileProcessor(path).with_locations().with_areas():
        n += 1
        try:
            if o.is_node():
                t = o.tags
                name = t.get("name")
                if not name:
                    continue
                p = t.get("place")
                if p in PLACES:
                    pr, f, mz = PLACES[p]
                    x, y = _proj(np.array([[o.location.lon, o.location.lat]]))[0]
                    d.places.append((pr, name, x, y, f, 0x202020 if f >= 2 else 0x404040, mz))
                elif t.get("natural") == "peak":
                    x, y = _proj(np.array([[o.location.lon, o.location.lat]]))[0]
                    ele = t.get("ele", "")
                    lbl = name + (" " + ele.split(".")[0] + " m" if ele[:1].isdigit() else "")
                    d.places.append((20, lbl, x, y, 1, 0x6b4f2a, 14))
            elif o.is_way():
                t = o.tags
                if t.get("natural") == "coastline":
                    d.coast.append(shapely.from_wkb(bytes.fromhex(wkb.create_linestring(o))))
                    continue
                c = osm_class(t, LINE)
                if not c:
                    continue
                g = project(shapely.from_wkb(bytes.fromhex(wkb.create_linestring(o))))
                d.geoms.append(g); d.cls.append(ID[c])
                name = t.get("name")
                if name and c in STREET_MINZ:
                    d.streets[(name, c)].append(g)
            elif o.is_area():
                t = o.tags
                c = osm_class(t, AREA)
                p = t.get("place")
                if not c and p not in PLACES:
                    continue
                g = project(shapely.from_wkb(bytes.fromhex(wkb.create_multipolygon(o))))
                if c:
                    d.geoms.append(g); d.cls.append(ID[c])
                if p in PLACES and t.get("name"):
                    pr, f, mz = PLACES[p]
                    pt = g.point_on_surface()
                    d.places.append((pr, t["name"], pt.x, pt.y, f, 0x202020, mz))
        except Exception:
            pass                                  # broken geometry in the extract
    log("read %d objects: %d features, %d places, %d named roads, %d coastline ways"
        % (n, len(d.geoms), len(d.places), len(d.streets), len(d.coast)))
    return d


def build_sea(d, zmin):
    """Land polygons from the coastline ways, sea = data box minus land."""
    allb = shapely.bounds(np.array(d.geoms, dtype=object))
    bx0, by0 = np.nanmin(allb[:, 0]), np.nanmin(allb[:, 1])
    bx1, by1 = np.nanmax(allb[:, 2]), np.nanmax(allb[:, 3])
    if d.coast:
        coast = project(shapely.line_merge(G.MultiLineString(d.coast)))
        land = shapely.union_all(shapely.get_parts(shapely.polygonize(shapely.get_parts(coast))))
        cb = land.bounds
        bx0, by0, bx1, by1 = min(bx0, cb[0]), min(by0, cb[1]), max(bx1, cb[2]), max(by1, cb[3])
    m = 0.04 * max(bx1 - bx0, by1 - by0)
    box = (bx0 - m, by0 - m, bx1 + m, by1 + m)     # the renderer draws sea outside it
    if d.coast and not land.is_empty:
        sea = G.box(*box).difference(land)
        global HDR_BOX     # the renderer paints sea outside a slightly smaller box: no seam
        HDR_BOX = (bx0 - m / 2, by0 - m / 2, bx1 + m / 2, by1 + m / 2)
        d.geoms.insert(0, sea); d.cls.insert(0, ID["SEA"])
        global SEA_BG
        SEA_BG = True
        log("coastline: %d land polygons, sea built" % len(shapely.get_parts(land)))
    return box


# ---------------------------------------------------------------- glyph atlas
class Glyphs:
    def __init__(self, lvgl):
        self.fonts = {}
        for fid, f, size in FONTS:
            self.fonts[fid] = (ImageFont.truetype(os.path.join(lvgl, f), size), size)
        self.ids = {}
        self.list = []        # (font, w, h, ox, oy, bitmap, hw, hh, hox, hoy, halo)
        self.adv = {}

    def advance(self, fid, ch):
        k = (fid, ch)
        if k not in self.adv:
            self.adv[k] = self.fonts[fid][0].getlength(ch)
        return self.adv[k]

    def gid(self, fid, ch):
        k = (fid, ch)
        if k in self.ids:
            return self.ids[k]
        font = self.fonts[fid][0]
        mask, (ox, oy) = font.getmask2(ch, mode="L", anchor="ls")
        w, h = mask.size
        img = Image.frombytes("L", (w, h), bytes(mask)) if w and h else Image.new("L", (1, 1))
        if not (w and h):
            w = h = 0
        # halo: glyph dilated by 2 px, softened
        pad = 3
        big = Image.new("L", (max(w, 1) + 2 * pad, max(h, 1) + 2 * pad))
        if w and h:
            big.paste(img, (pad, pad))
        halo = big.filter(ImageFilter.MaxFilter(3)).filter(ImageFilter.MaxFilter(3)).filter(ImageFilter.GaussianBlur(0.5))
        halo = halo.point(lambda v: min(255, v * 2))
        self.list.append((fid, w, h, ox, oy, img.tobytes() if w and h else b"",
                          big.size[0], big.size[1], ox - pad, oy - pad, halo.tobytes()))
        self.ids[k] = len(self.list) - 1
        return self.ids[k]

    def size(self, fid):
        return self.fonts[fid][1]


# -------------------------------------------------------------------- labels
class Collide:
    def __init__(self, cell=32):
        self.cell, self.g = cell, collections.defaultdict(list)

    def _cells(self, b):
        c = self.cell
        for cx in range(int(b[0] // c), int(b[2] // c) + 1):
            for cy in range(int(b[1] // c), int(b[3] // c) + 1):
                yield (cx, cy)

    def hit(self, b):
        for k in self._cells(b):
            for o in self.g[k]:
                if b[0] < o[2] and o[0] < b[2] and b[1] < o[3] and o[1] < b[3]:
                    return True
        return False

    def add(self, b):
        for k in self._cells(b):
            self.g[k].append(b)


def place_labels(d, gl, z):
    """Global label placement at zoom z -> list of runs (color, halo, font, [(gid, x, y, ang)])"""
    s = 2.0 ** (z - ZB)
    col = Collide()
    runs = []
    # 1. places, by priority
    for pr, name, x, y, f, color, mz in sorted(d.places, key=lambda p: p[0]):
        if z < mz:
            continue
        size = gl.size(f)
        w = sum(gl.advance(f, ch) for ch in name)
        cx, cy = x * s, y * s
        ox, base = cx - w / 2, cy + size * 0.35
        b = (ox - 3, base - size * 0.85 - 3, ox + w + 3, base + size * 0.3 + 3)
        if col.hit(b):
            continue
        col.add(b)
        gs, px = [], ox
        for ch in name:
            gs.append((gl.gid(f, ch), px, base, 0))
            px += gl.advance(f, ch)
        runs.append((rgb565(color), rgb565(0xffffff), f, gs))
    # 2. street names along the road, major roads first
    order = ["MOTORWAY", "TRUNK", "PRIMARY", "SECONDARY", "TERTIARY", "MINOR", "PEDESTRIAN", "SERVICE"]
    items = sorted(d.streets.items(), key=lambda kv: order.index(kv[0][1]))
    f = 0
    size = gl.size(f)
    for (name, cls), lines in items:
        if z < STREET_MINZ[cls]:
            continue
        adv = [gl.advance(f, ch) for ch in name]
        W = sum(adv)
        merged = shapely.line_merge(shapely.union_all(lines)) if len(lines) > 1 else lines[0]
        merged = shapely.transform(merged, lambda a: a * s)
        for line in shapely.get_parts(merged):
            line = line.simplify(1.0)
            L = line.length
            if L < W + 24:
                continue
            spacing = max(W * 2.5, 260.0)
            cands = [L / 2]
            k = 1
            while L / 2 + k * spacing + W / 2 < L - 8:
                cands += [L / 2 + k * spacing, L / 2 - k * spacing]
                k += 1
            for c in cands:
                r = glyph_path(line, c, adv, name, gl, f, size)
                if not r:
                    continue
                gs, boxes = r
                if any(col.hit(b) for b in boxes):
                    continue
                for b in boxes:
                    col.add(b)
                runs.append((rgb565(0x303030), rgb565(0xffffff), f, gs))
    return runs


def glyph_path(line, center, adv, text, gl, f, size):
    W = sum(adv)
    s0 = center - W / 2
    if s0 < 4 or s0 + W > line.length - 4:
        return None

    def tangent(dist):
        a, b = line.interpolate(max(dist - 3, 0)), line.interpolate(min(dist + 3, line.length))
        dx, dy = b.x - a.x, b.y - a.y
        n = math.hypot(dx, dy) or 1.0
        return dx / n, dy / n

    # read left to right: reverse the path when it runs right to left
    t0, t1 = tangent(s0), tangent(s0 + W)
    if t0[0] + t1[0] < 0:
        line = line.reverse()
        s0 = line.length - s0 - W
    gs, boxes, prev = [], [], None
    pos = s0
    for ch, a in zip(text, adv):
        mid = pos + a / 2
        p = line.interpolate(mid)
        tx, ty = tangent(mid)
        ang = math.atan2(ty, tx)
        if prev is not None:
            da = abs((ang - prev + math.pi) % (2 * math.pi) - math.pi)
            if da > math.radians(28):
                return None
        prev = ang
        nx, ny = -ty, tx                     # "down" for the text
        off = size * 0.35
        ox = p.x - tx * a / 2 + nx * off
        oy = p.y - ty * a / 2 + ny * off
        gs.append((gl.gid(f, ch), ox, oy, int(round(ang / (2 * math.pi) * 256)) & 255))
        r = size * 0.6
        boxes.append((p.x - r, p.y - r, p.x + r, p.y + r))
        pos += a
    return gs, boxes


# --------------------------------------------------------------------- tiles
def zz(v):
    return (v << 1) ^ (v >> 31)


def varint(out, v):
    while v >= 0x80:
        out.append((v & 0x7F) | 0x80)
        v >>= 7
    out.append(v)


def quant_ring(coords, ox, oy, closed):
    q = np.rint((np.asarray(coords)[:, :2] - (ox, oy)) * SUB).astype(np.int32)
    if closed and len(q) > 1 and (q[0] == q[-1]).all():
        q = q[:-1]
    if len(q) > 1:
        keep = np.ones(len(q), bool)
        keep[1:] = (q[1:] != q[:-1]).any(axis=1)
        q = q[keep]
    return q


def enc_points(out, q):
    varint(out, len(q))
    px = py = 0
    for x, y in q.tolist():
        varint(out, zz(x - px)); varint(out, zz(y - py))
        px, py = x, y


def encode_tile(items, labels, ox, oy):
    """items: {cls: [geoms]} already clipped, in zoom pixels -> tile blob"""
    layers = []
    for cid in sorted(items):
        kind = CLS_KIND[cid]
        out = bytearray()
        n = 0
        for g in items[cid]:
            if kind == AREA:
                g = shapely.orient_polygons(g, exterior_cw=False)
                for poly in shapely.get_parts(g):
                    if poly.geom_type != "Polygon" or poly.is_empty:
                        continue
                    for ring in [poly.exterior] + list(poly.interiors):
                        q = quant_ring(ring.coords, ox, oy, True)
                        if len(q) >= 3:
                            enc_points(out, q); n += 1
            else:
                for ln in shapely.get_parts(g):
                    if ln.geom_type != "LineString" or ln.is_empty:
                        continue
                    q = quant_ring(ln.coords, ox, oy, False)
                    if len(q) >= 2:
                        enc_points(out, q); n += 1
        if n:
            layers.append(struct.pack("<BBHI", cid, kind, min(n, 65535), len(out)) + bytes(out))
    lab = bytearray()
    for color, halo, f, gs in labels:
        lab += struct.pack("<HHBB", color, halo, f, len(gs))
        for gid, x, y, a in gs:
            lab += struct.pack("<HhhB", gid, int(round((x - ox) * SUB)), int(round((y - oy) * SUB)), a)
    blob = struct.pack("<HH", len(layers), len(labels)) + b"".join(layers) + bytes(lab)
    return blob


CLS_KIND = {c[0]: c[2] for c in CLASSES}
CLS_MINZ = {c[0]: c[3] for c in CLASSES}
CLS_MINAREA = {c[0]: c[4] for c in CLASSES}
# --light: country-sized maps (no buildings, larger minimum areas, z16 max)
DROP = set()
AREA_MUL = 1.0
AREA_SIMPLIFY = 0.35          # px; land use outlines can be coarser than roads


def build_zoom(d, z, box, runs, tiles):
    s = 2.0 ** (z - ZB)
    sel = np.array([CLS_MINZ[c] <= z and c not in DROP for c in d.cls])
    geoms = np.array(d.geoms, dtype=object)[sel]
    cls = np.array(d.cls)[sel]
    geoms = shapely.transform(geoms, lambda a: a * s)
    kinds = np.array([CLS_KIND[c] for c in cls])
    tol = np.where(kinds == AREA, AREA_SIMPLIFY, 0.35)
    geoms = shapely.simplify(geoms, tol, preserve_topology=True)
    area = shapely.area(geoms)
    minarea = np.array([CLS_MINAREA[c] * AREA_MUL for c in cls])
    keep = (kinds == LINE) | (area >= minarea)
    lines = kinds == LINE
    keep &= ~(lines & (shapely.length(geoms) < 1.0))
    geoms, cls = geoms[keep], cls[keep]
    # tile range of the data box at this zoom
    tx0, ty0 = int(box[0] * s // 256), int(box[1] * s // 256)
    tx1, ty1 = int(box[2] * s // 256), int(box[3] * s // 256)
    # labels -> tiles
    lab_by_tile = collections.defaultdict(list)
    for r in runs:
        xs = [g[1] for g in r[3]]; ys = [g[2] for g in r[3]]
        m = 24
        for tx in range(int((min(xs) - m) // 256), int((max(xs) + m) // 256) + 1):
            for ty in range(int((min(ys) - m) // 256), int((max(ys) + m) // 256) + 1):
                lab_by_tile[(tx, ty)].append(r)
    n0 = len(tiles)
    # quadtree descent: clip the geometry set into 4 quadrants until we reach one tile
    n = 1
    while n < max(tx1 - tx0 + 1, ty1 - ty0 + 1):
        n *= 2

    def rec(gs, cs, x0, y0, n):
        if len(gs) == 0:
            for tx in range(x0, x0 + n):          # labels only (e.g. over empty sea)
                for ty in range(y0, y0 + n):
                    if (tx, ty) in lab_by_tile:
                        tiles.append((z, tx, ty, encode_tile({}, lab_by_tile[(tx, ty)], tx * 256, ty * 256)))
            return
        if n == 1:
            items = collections.defaultdict(list)
            for g, c in zip(gs, cs):
                items[int(c)].append(g)
            tiles.append((z, x0, y0, encode_tile(items, lab_by_tile.get((x0, y0), []), x0 * 256, y0 * 256)))
            return
        h = n // 2
        for qx, qy in ((x0, y0), (x0 + h, y0), (x0, y0 + h), (x0 + h, y0 + h)):
            r = (qx * 256 - BUF, qy * 256 - BUF, (qx + h) * 256 + BUF, (qy + h) * 256 + BUF)
            b = shapely.bounds(gs)
            inter = (b[:, 0] < r[2]) & (b[:, 2] > r[0]) & (b[:, 1] < r[3]) & (b[:, 3] > r[1])
            sub, sc = gs[inter], cs[inter]
            if len(sub):
                bb = b[inter]
                inside = (bb[:, 0] >= r[0]) & (bb[:, 2] <= r[2]) & (bb[:, 1] >= r[1]) & (bb[:, 3] <= r[3])
                if (~inside).any():
                    sub = sub.copy()
                    sub[~inside] = shapely.clip_by_rect(sub[~inside], *r)
                    ok = ~shapely.is_empty(sub)
                    sub, sc = sub[ok], sc[ok]
            rec(sub, sc, qx, qy, h)

    rec(geoms, cls, tx0, ty0, n)
    log("z%-2d %6d features  %5d label runs  %6d tiles" % (z, len(geoms), len(runs), len(tiles) - n0))


def build_labels_only(z, runs, tiles):
    """zoom above the geometry: tiles that only hold labels (the renderer scales the geometry up)"""
    lab_by_tile = collections.defaultdict(list)
    for r in runs:
        xs = [g[1] for g in r[3]]; ys = [g[2] for g in r[3]]
        m = 24
        for tx in range(int((min(xs) - m) // 256), int((max(xs) + m) // 256) + 1):
            for ty in range(int((min(ys) - m) // 256), int((max(ys) + m) // 256) + 1):
                lab_by_tile[(tx, ty)].append(r)
    for (tx, ty), rs in lab_by_tile.items():
        if tx >= 0 and ty >= 0:
            tiles.append((z, tx, ty, encode_tile({}, rs, tx * 256, ty * 256)))
    log("z%-2d labels only    %5d label runs  %6d tiles" % (z, len(runs), len(lab_by_tile)))


def write_file(path, zmin, zmax, tiles, gl, box, gzmax=0):
    tiles.sort(key=lambda t: (t[0], t[2], t[1]))
    hdr_size = 64
    zt = []
    for z in range(zmin, zmax + 1):
        idx = [i for i, t in enumerate(tiles) if t[0] == z]
        zt.append((idx[0] if idx else 0, len(idx)))
    ztab = b"".join(struct.pack("<II", a, b) for a, b in zt)
    index_off = hdr_size + len(ztab)
    glyph_off = index_off + 16 * len(tiles)
    # glyph table + bitmaps
    gtab, gdata = bytearray(), bytearray()
    gdata_base = glyph_off + 16 * len(gl.list)
    for (fid, w, h, ox, oy, bm, hw, hh, hox, hoy, halo) in gl.list:
        gtab += struct.pack("<BBBbbBBbbBHI", fid, w, h, ox, oy, hw, hh, hox, hoy, 0, 0, gdata_base + len(gdata))
        gdata += bm + halo
    blob_off = gdata_base + len(gdata)
    index, blobs = bytearray(), bytearray()
    for z, x, y, b in tiles:
        index += struct.pack("<IIII", x, y, blob_off + len(blobs), len(b))
        blobs += b
    s = 2.0 ** (zmax - ZB)
    box = HDR_BOX or box
    flags = 1 if SEA_BG else 0               # bit 0: outside the data, draw sea
    flags |= (gzmax if gzmax < zmax else 0) << 8   # high byte: last zoom with geometry (0: zmax)
    hdr = MAGIC + struct.pack("<BBHIIIIiiii", zmin, zmax, flags, len(tiles), index_off, glyph_off, len(gl.list),
                              int(box[0] * s), int(box[1] * s), int(box[2] * s), int(box[3] * s))
    hdr += b"\0" * (hdr_size - len(hdr))
    with open(path, "wb") as fo:
        fo.write(hdr + ztab + index + gtab + gdata + blobs)
    log("wrote %s: %.1f Mo, %d tiles, %d glyphs" % (path, (blob_off + len(blobs)) / 1e6, len(tiles), len(gl.list)))


def gen_header(path):
    with open(path, "w") as f:
        f.write("/* generated by tools/mkmap/mkmap.py --header: do not edit */\n#ifndef TTMAP_CLASSES_H\n#define TTMAP_CLASSES_H\n")
        for cid, name, kind, minz, _ in CLASSES:
            f.write("#define TM_%-12s %2d   /* %s, from z%d */\n" % (name, cid, "area" if kind == AREA else "line", minz))
        f.write("#define TM_NCLASS      48\n#endif\n")


def main():
    global T0
    T0 = time.time()
    ap = argparse.ArgumentParser()
    ap.add_argument("pbf", nargs="?")
    ap.add_argument("out", nargs="?")
    ap.add_argument("--zmin", type=int, default=9)
    ap.add_argument("--zmax", type=int, default=17)
    ap.add_argument("--light", action="store_true",
                    help="smaller map for large regions: no buildings, small areas dropped, geometry up "
                         "to z16 only (drawn scaled above, with the street names of each zoom); "
                         "paths and tracks are kept")
    ap.add_argument("--gzmax", type=int, default=None, help="last zoom with geometry (default zmax, 16 with --light)")
    ap.add_argument("--area-mul", type=float, default=None, help="minimum area factor (default 1, 4 with --light)")
    ap.add_argument("--area-simplify", type=float, default=None,
                    help="simplification of areas, px (default 0.35, 1.0 with --light)")
    ap.add_argument("--lvgl", default=os.path.join(os.path.dirname(__file__), "../../src/lvgl"))
    ap.add_argument("--header")
    a = ap.parse_args()
    global AREA_MUL, AREA_SIMPLIFY
    if a.gzmax is None:
        a.gzmax = min(16, a.zmax) if a.light else a.zmax
    if a.light:
        DROP.add(ID["BUILDING"])
    AREA_MUL = a.area_mul if a.area_mul is not None else (4.0 if a.light else 1.0)
    AREA_SIMPLIFY = a.area_simplify if a.area_simplify is not None else (1.0 if a.light else 0.35)
    if a.header:
        gen_header(a.header)
        return
    d = read_pbf(a.pbf)
    box = build_sea(d, a.zmin)
    gl = Glyphs(a.lvgl)
    tiles = []
    for z in range(a.zmin, a.zmax + 1):
        runs = place_labels(d, gl, z)
        if z <= a.gzmax:
            build_zoom(d, z, box, runs, tiles)
        else:
            build_labels_only(z, runs, tiles)
    write_file(a.out, a.zmin, a.zmax, tiles, gl, box, a.gzmax)


if __name__ == "__main__":
    main()
