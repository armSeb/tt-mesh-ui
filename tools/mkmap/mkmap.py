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

    mkmap.py region.osm.pbf out.ttm [--zmin 9] [--zmax 17] [--light] [--jobs N]
    mkmap.py --header app/map/ttmap_classes.h

Large extracts (a country) are cut into tiles of the map grid and converted in parallel by
split.py (needs osmium-tool): see --split.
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
ZMIN = 9                      # first zoom of the map being made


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
        self.size = []                           # their area / length (feat_size)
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


def scan_pbf(path, places=True, coast=True, allowed=None, streets=True, storage="flex_mem"):
    """What an extract holds for the map, one object at a time:
      ("place", (prio, name, x, y, font, color, minz))
      ("coast", lon/lat linestring)
      ("feat", class id, projected geometry, street name or None, unique id)"""
    wkb = osmium.geom.WKBFactory()
    n = 0
    fp = osmium.FileProcessor(path).with_locations(storage).with_areas().with_filter(osmium.filter.EmptyTagFilter())
    for o in fp:
        n += 1
        try:
            if o.is_node():
                if not places:
                    continue
                t = o.tags
                name = t.get("name")
                if not name:
                    continue
                p = t.get("place")
                if p in PLACES:
                    pr, f, mz = PLACES[p]
                    x, y = _proj(np.array([[o.location.lon, o.location.lat]]))[0]
                    yield "place", (pr, name, x, y, f, 0x202020 if f >= 2 else 0x404040, mz)
                elif t.get("natural") == "peak":
                    x, y = _proj(np.array([[o.location.lon, o.location.lat]]))[0]
                    ele = t.get("ele", "")
                    lbl = name + (" " + ele.split(".")[0] + " m" if ele[:1].isdigit() else "")
                    yield "place", (20, lbl, x, y, 1, 0x6b4f2a, 14)
            elif o.is_way():
                t = o.tags
                if t.get("natural") == "coastline":
                    if coast:
                        yield "coast", shapely.from_wkb(bytes.fromhex(wkb.create_linestring(o)))
                    continue
                c = osm_class(t, LINE)
                if not c or (allowed is not None and ID[c] not in allowed):
                    continue
                g = project(shapely.from_wkb(bytes.fromhex(wkb.create_linestring(o))))
                name = t.get("name") if streets and c in STREET_MINZ else None
                yield "feat", ID[c], g, name, o.id
            elif o.is_area():
                t = o.tags
                c = osm_class(t, AREA)
                p = t.get("place") if places else None
                if c and allowed is not None and ID[c] not in allowed:
                    c = None
                if not c and p not in PLACES:
                    continue
                g = project(shapely.from_wkb(bytes.fromhex(wkb.create_multipolygon(o))))
                if c:
                    yield "feat", ID[c], g, None, -o.id - 1          # area ids are unique among areas
                if p in PLACES and t.get("name"):
                    pr, f, mz = PLACES[p]
                    pt = g.point_on_surface()
                    yield "place", (pr, t["name"], pt.x, pt.y, f, 0x202020, mz)
        except Exception:
            pass                                  # broken geometry in the extract
    log("read %d objects of %s" % (n, os.path.basename(path)))


def feat_size(cid, g):
    """area (areas) or length (lines) in world pixels, before simplification: the minimum size
    rules of build_zoom use it, so that a feature cut between cells is judged whole"""
    return g.area if CLS_KIND[cid] == AREA else g.length


def allowed_classes(maxz=None):
    return {c[0] for c in CLASSES if c[0] not in DROP and (maxz is None or c[3] <= maxz)}


def add_feature(d, cid, g, size, name, tol=None, minsize=None):
    """into Data, with the low zoom filters of read_pbf(maxz)"""
    if minsize is not None and CLS_KIND[cid] == AREA and size < minsize[cid]:
        return
    if tol:
        g = g.simplify(tol, preserve_topology=CLS_KIND[cid] == AREA)
    d.geoms.append(g); d.cls.append(cid); d.size.append(size)
    if name:
        d.streets[(name, CLASSES_BY_ID[cid][1])].append(g)


def low_zoom_filter(maxz):
    """(tolerance, minimum areas) when only zooms <= maxz are made: half the error and half the
    area those zooms tolerate, so nothing visible changes"""
    if maxz is None:
        return None, None
    tol = 0.5 * 0.35 * 2.0 ** (ZB - maxz)
    return tol, {c: 0.5 * CLS_MINAREA[c] * AREA_MUL * 4.0 ** (ZB - maxz) for c in allowed_classes(maxz)}


def read_pbf(path, places=True, coast=True, maxz=None):
    """Features of an extract. maxz: only what is drawn up to that zoom, simplified for it;
    places / coast: read them or not."""
    d = Data()
    allowed = allowed_classes(maxz)
    streets = maxz is None or maxz >= min(STREET_MINZ.values())
    tol, minsize = low_zoom_filter(maxz)
    for ev in scan_pbf(path, places, coast, allowed, streets):
        if ev[0] == "feat":
            _, cid, g, name, _ = ev
            add_feature(d, cid, g, feat_size(cid, g), name, tol, minsize)
        elif ev[0] == "place":
            d.places.append(ev[1])
        else:
            d.coast.append(ev[1])
    log("%d features, %d places, %d named roads, %d coastline ways"
        % (len(d.geoms), len(d.places), len(d.streets), len(d.coast)))
    return d


# ------------------------------------------------------------------- the sea
class Coast:
    """natural=coastline (land on the left of the way), projected, cut in short chunks.

    The sea of a rectangle: the rectangle is cut along the coastline into faces, and a face is
    sea when the coastline point nearest to it has the face on its right. This needs neither
    closed coastlines (a country extract stops at its borders) nor land polygons, and gives the
    same sea in every cell of a split map. Near a cut end of the coastline (a border), it says
    land."""
    CH = 64                                   # segments per chunk

    def __init__(self, coords, starts, pre, post):
        self.coords = coords                  # (n, 2) chunk vertices, chunk i = coords[starts[i]:starts[i+1]]
        self.starts, self.pre, self.post = starts, pre, post     # vertex before/after a chunk, or nan
        n = len(starts) - 1
        self.lines = np.array([G.LineString(coords[starts[i]:starts[i + 1]]) for i in range(n)], dtype=object)
        self.tree = shapely.STRtree(self.lines) if n else None

    @staticmethod
    def chunks(lines):
        """projected merged coastlines -> (coords, starts, pre, post)"""
        cs, starts, pre, post, k = [], [0], [], [], 0
        nan = np.array([np.nan, np.nan])
        for ln in lines:
            a = np.asarray(ln.coords)[:, :2]
            if len(a) < 2:
                continue
            ring = len(a) > 3 and (a[0] == a[-1]).all()
            for s in range(0, len(a) - 1, Coast.CH):
                e = min(s + Coast.CH, len(a) - 1)
                cs.append(a[s:e + 1]); k += e + 1 - s; starts.append(k)
                pre.append(a[s - 1] if s > 0 else (a[-2] if ring else nan))
                post.append(a[e + 1] if e + 1 < len(a) else (a[1] if ring else nan))
        if not cs:
            return np.zeros((0, 2)), np.array([0]), np.zeros((0, 2)), np.zeros((0, 2))
        return np.concatenate(cs), np.array(starts), np.array(pre), np.array(post)

    @classmethod
    def from_ways(cls, ways):
        if not ways:
            return None
        merged = shapely.get_parts(project(shapely.line_merge(G.MultiLineString(ways))))
        return cls(*cls.chunks(merged))

    def save(self, path):
        np.savez(path, coords=self.coords, starts=self.starts, pre=self.pre, post=self.post)

    @classmethod
    def load(cls, path, rect=None):
        """the chunks of a saved coastline; with rect, only those that can matter for it"""
        z = np.load(path)
        coords, starts, pre, post = z["coords"], z["starts"], z["pre"], z["post"]
        if len(starts) < 2:
            return None
        if rect is not None:
            mn = np.minimum.reduceat(coords, starts[:-1]); mx = np.maximum.reduceat(coords, starts[:-1])
            # grow the window until it holds a chunk; then everything as near as that one
            w = max(rect[2] - rect[0], rect[3] - rect[1])
            while True:
                sel = (mn[:, 0] < rect[2] + w) & (mx[:, 0] > rect[0] - w) & (mn[:, 1] < rect[3] + w) & (mx[:, 1] > rect[1] - w)
                if sel.any() or w > 4 * WB:
                    break
                w *= 2
            # the nearest chunk to a point of rect is at most (distance to a chunk of the window) + diagonal
            idx = np.flatnonzero(sel)
            dx = np.maximum(0, np.maximum(mn[idx, 0] - rect[2], rect[0] - mx[idx, 0]))
            dy = np.maximum(0, np.maximum(mn[idx, 1] - rect[3], rect[1] - mx[idx, 1]))
            far = np.hypot(dx, dy).min() + math.hypot(rect[2] - rect[0], rect[3] - rect[1]) + 1
            sel = (mn[:, 0] < rect[2] + far) & (mx[:, 0] > rect[0] - far) & (mn[:, 1] < rect[3] + far) & (mx[:, 1] > rect[1] - far)
            idx = np.flatnonzero(sel)
            parts = [coords[starts[i]:starts[i + 1]] for i in idx]
            st = np.concatenate([[0], np.cumsum([len(p) for p in parts])])
            return cls(np.concatenate(parts), st, pre[idx], post[idx])
        return cls(coords, starts, pre, post)

    def is_sea(self, p):
        """is point p (projected) on the sea side of the nearest coastline?"""
        cand = self.tree.query_nearest(G.Point(p), all_matches=True)
        best = None
        for i in cand:
            v = self.coords[self.starts[i]:self.starts[i + 1]]
            a, b = v[:-1], v[1:]
            ab = b - a
            l2 = (ab * ab).sum(1)
            t = np.clip(((p - a) * ab).sum(1) / np.where(l2 > 0, l2, 1), 0, 1)
            q = a + ab * t[:, None]
            dist = ((q - p) ** 2).sum(1)
            j = int(dist.argmin())
            if best is None or dist[j] < best[0] - 1e-6:
                best = (dist[j], i, j, t[j])
        _, i, j, t = best
        v = self.coords[self.starts[i]:self.starts[i + 1]]

        def left(u, base):                    # y grows southward: left of u <=> cross < 0
            w = p - base
            return u[0] * w[1] - u[1] * w[0] < 0
        if 0 < t < 1:
            return not left(v[j + 1] - v[j], v[j])
        k = j if t <= 0 else j + 1            # nearest is a vertex
        prv = v[k - 1] if k > 0 else self.pre[i]
        nxt = v[k + 1] if k + 1 < len(v) else self.post[i]
        if np.isnan(prv).any() or np.isnan(nxt).any():
            return False                      # end of a cut coastline: say land
        u, w = v[k] - prv, nxt - v[k]
        lu, lw = left(u, v[k]), left(w, v[k])
        turn_left = u[0] * w[1] - u[1] * w[0] < 0
        return not ((lu and lw) if turn_left else (lu or lw))

    def sea_in(self, rect):
        """sea polygon inside rect (projected), or None"""
        r = G.box(*rect)
        idx = self.tree.query(r)
        pieces = shapely.clip_by_rect(self.lines[idx], *rect) if len(idx) else np.array([], dtype=object)
        pieces = [g for g in pieces if not g.is_empty]
        if not pieces:
            c = ((rect[0] + rect[2]) / 2, (rect[1] + rect[3]) / 2)
            return r if self.is_sea(np.array(c)) else None
        # a coastline that stops inside rect (cut by the extract's border, or a gap in the data)
        # would leave a dangle that splits nothing: one face, all sea or all land. Carry it on
        # straight to the edge of rect.
        diag = math.hypot(rect[2] - rect[0], rect[3] - rect[1])
        eps = 1e-6 * diag
        for ln in shapely.get_parts(shapely.line_merge(shapely.union_all(pieces))):
            c = np.asarray(ln.coords)[:, :2]
            if len(c) < 2 or (c[0] == c[-1]).all():
                continue
            for p, q in ((c[0], c[1]), (c[-1], c[-2])):
                if min(p[0] - rect[0], rect[2] - p[0], p[1] - rect[1], rect[3] - p[1]) <= eps:
                    continue                  # on the edge: not a dangle
                d = p - q
                n = math.hypot(*d)
                if n == 0:
                    continue
                ray = shapely.clip_by_rect(G.LineString([p, p + d / n * 2 * diag]), *rect)
                if not ray.is_empty:
                    pieces.append(ray)
        net = shapely.union_all(pieces + [r.exterior])
        faces = shapely.get_parts(shapely.polygonize(shapely.get_parts(net)))
        sea = [f for f in faces if self.is_sea(np.array(f.point_on_surface().coords[0]))]
        return shapely.union_all(sea) if sea else None


def build_sea(d, zmin):
    """Sea polygon from the coastline ways, inside the data box (+ margin)."""
    allb = shapely.bounds(np.array(d.geoms, dtype=object))
    bx0, by0 = np.nanmin(allb[:, 0]), np.nanmin(allb[:, 1])
    bx1, by1 = np.nanmax(allb[:, 2]), np.nanmax(allb[:, 3])
    coast = Coast.from_ways(d.coast)
    if coast:
        cb = coast.coords.min(0), coast.coords.max(0)
        bx0, by0, bx1, by1 = min(bx0, cb[0][0]), min(by0, cb[0][1]), max(bx1, cb[1][0]), max(by1, cb[1][1])
    m = 0.04 * max(bx1 - bx0, by1 - by0)
    box = (bx0 - m, by0 - m, bx1 + m, by1 + m)     # the renderer draws sea outside it
    sea = coast.sea_in(box) if coast else None
    if sea is not None and not sea.is_empty:
        global HDR_BOX     # the renderer paints sea outside a slightly smaller box: no seam
        HDR_BOX = (bx0 - m / 2, by0 - m / 2, bx1 + m / 2, by1 + m / 2)
        d.geoms.insert(0, sea); d.cls.insert(0, ID["SEA"]); d.size.insert(0, sea.area)
        global SEA_BG
        SEA_BG = True
        log("coastline: sea built")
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


def place_places(places, gl, z, col, chars=False):
    """Place names at zoom z, by priority -> runs (color, halo, font, [(gid, x, y, ang)], box).
    chars: glyphs as characters instead of glyph ids (split mode: placed once for the whole map)."""
    s = 2.0 ** (z - ZB)
    runs = []
    for pr, name, x, y, f, color, mz in sorted(places, key=lambda p: (p[0], p[2], p[3], p[1])):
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
            gs.append((ch if chars else gl.gid(f, ch), px, base, 0))
            px += gl.advance(f, ch)
        runs.append((rgb565(color), rgb565(0xffffff), f, gs, b))
    return runs


STREET_ORDER = ["MOTORWAY", "TRUNK", "PRIMARY", "SECONDARY", "TERTIARY", "MINOR", "PEDESTRIAN", "SERVICE"]


def run_tiles(gs, m=24):
    """tile range a run is stored in (glyph origins + margin)"""
    xs = [g[1] for g in gs]; ys = [g[2] for g in gs]
    return (int((min(xs) - m) // 256), int((min(ys) - m) // 256),
            int((max(xs) + m) // 256), int((max(ys) + m) // 256))


def place_streets(d, gl, z, col, own=None):
    """Street names along the road, major roads first. own: tile range (tx0, ty0, tx1, ty1) of
    the cell in split mode; a name is kept only if it stays in the cell's tiles, so that two
    cells never draw parts of different names at their border."""
    s = 2.0 ** (z - ZB)
    runs = []
    items = sorted(d.streets.items(), key=lambda kv: (STREET_ORDER.index(kv[0][1]), kv[0][0]))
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
            spacing = max(W * LABEL_REPEAT, LABEL_GAP)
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
                if own:
                    t = run_tiles(gs)
                    if t[0] < own[0] or t[1] < own[1] or t[2] > own[2] or t[3] > own[3]:
                        continue
                if any(col.hit(b) for b in boxes):
                    continue
                for b in boxes:
                    col.add(b)
                runs.append((rgb565(0x303030), rgb565(0xffffff), f, gs))
    return runs


def place_labels(d, gl, z):
    """Global label placement at zoom z -> list of runs (color, halo, font, [(gid, x, y, ang)])"""
    col = Collide()
    return [r[:4] for r in place_places(d.places, gl, z, col)] + place_streets(d, gl, z, col)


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
CLASSES_BY_ID = {c[0]: c for c in CLASSES}
CLS_MINZ = {c[0]: c[3] for c in CLASSES}
CLS_MINAREA = {c[0]: c[4] for c in CLASSES}
# --light: country-sized maps (no buildings, larger minimum areas, z16 max)
DROP = set()
LABEL_REPEAT, LABEL_GAP = 2.5, 260.0    # a street name again every max(width * REPEAT, GAP) px
AREA_MUL = 1.0
AREA_SIMPLIFY = 0.35          # px; land use outlines can be coarser than roads


def labels_by_tile(runs, trange=None):
    lab = collections.defaultdict(list)
    for r in runs:
        t = run_tiles(r[3])
        for tx in range(t[0], t[2] + 1):
            for ty in range(t[1], t[3] + 1):
                if tx < 0 or ty < 0:
                    continue
                if trange and not (trange[0] <= tx <= trange[2] and trange[1] <= ty <= trange[3]):
                    continue
                lab[(tx, ty)].append(r)
    return lab


OPEN_SEA = None              # blob of a tile of open sea (set by build_zoom)


def keeps_open_sea(z):
    """Tiles of open sea only (sea polygon over the whole tile, nothing else) are written at zmin
    and every 6 zooms; the renderer draws a missing tile from its nearest ancestor (up to 6 zooms
    above, labels left out), so a country's sea does not take millions of tiles."""
    return z <= ZMIN or (z - ZMIN) % 6 == 0


def build_zoom(d, z, box, runs, tiles, trange=None):
    """Tiles of zoom z: of the data box, or of the tile range trange (tx0, ty0, tx1, ty1, inclusive)."""
    s = 2.0 ** (z - ZB)
    sel = np.array([CLS_MINZ[c] <= z and c not in DROP for c in d.cls], dtype=bool)
    geoms = np.array(d.geoms, dtype=object)[sel] if len(d.geoms) else np.array([], dtype=object)
    cls = np.array(d.cls, dtype=int)[sel] if len(d.cls) else np.array([], dtype=int)
    size = np.array(d.size, dtype=float)[sel] if len(d.size) else np.array([], dtype=float)
    if len(geoms):
        geoms = shapely.transform(geoms, lambda a: a * s)
        kinds = np.array([CLS_KIND[c] for c in cls])
        tol = np.where(kinds == AREA, AREA_SIMPLIFY, 0.35)
        geoms = shapely.simplify(geoms, tol, preserve_topology=True)
        minarea = np.array([CLS_MINAREA[c] * AREA_MUL for c in cls])
        lines = kinds == LINE
        keep = lines | (size * s * s >= minarea)
        keep &= ~(lines & (size * s < 1.0))
        keep &= ~shapely.is_empty(geoms)
        geoms, cls = geoms[keep], cls[keep]
    # tile range of the data box (or of the cell) at this zoom
    if trange:
        tx0, ty0, tx1, ty1 = trange
    else:
        tx0, ty0 = int(box[0] * s // 256), int(box[1] * s // 256)
        tx1, ty1 = int(box[2] * s // 256), int(box[3] * s // 256)
    lab_by_tile = labels_by_tile(runs, (tx0, ty0, tx1, ty1))
    lk = np.array(list(lab_by_tile.keys()) or [(-1, -1)])
    sea_ok = keeps_open_sea(z)
    SEA = ID["SEA"]
    global OPEN_SEA
    if OPEN_SEA is None:
        OPEN_SEA = encode_tile({SEA: [G.box(-BUF, -BUF, 256 + BUF, 256 + BUF)]}, [], 0, 0)
    n0 = len(tiles)
    # quadtree descent: clip the geometry set into 4 quadrants until we reach one tile
    n = 1
    while n < max(tx1 - tx0 + 1, ty1 - ty0 + 1):
        n *= 2

    def rec(gs, cs, x0, y0, n, top=False):
        if x0 > tx1 or y0 > ty1:
            return
        if len(gs) == 0:
            for tx in range(x0, min(x0 + n, tx1 + 1)):          # labels only (e.g. over empty sea)
                for ty in range(y0, min(y0 + n, ty1 + 1)):
                    if (tx, ty) in lab_by_tile:
                        tiles.append((z, tx, ty, encode_tile({}, lab_by_tile[(tx, ty)], tx * 256, ty * 256)))
            return
        if len(gs) == 1 and cs[0] == SEA and (n == 1 or not top):
            if not ((lk[:, 0] >= x0) & (lk[:, 0] < x0 + n) & (lk[:, 1] >= y0) & (lk[:, 1] < y0 + n)).any():
                e = BUF - 0.01
                r = G.box(x0 * 256 - e, y0 * 256 - e, (x0 + n) * 256 + e, (y0 + n) * 256 + e)
                if shapely.covers(gs[0], r):
                    if sea_ok:                                 # open sea: the same blob everywhere
                        for tx in range(x0, min(x0 + n, tx1 + 1)):
                            for ty in range(y0, min(y0 + n, ty1 + 1)):
                                tiles.append((z, tx, ty, OPEN_SEA))
                    return                                     # else drawn from an ancestor
        if n == 1:
            items = collections.defaultdict(list)
            for g, c in zip(gs, cs):
                items[int(c)].append(g)
            tiles.append((z, x0, y0, encode_tile(items, lab_by_tile.get((x0, y0), []), x0 * 256, y0 * 256)))
            return
        h = n // 2
        b = shapely.bounds(gs)
        for qx, qy in ((x0, y0), (x0 + h, y0), (x0, y0 + h), (x0 + h, y0 + h)):
            r = (qx * 256 - BUF, qy * 256 - BUF, (qx + h) * 256 + BUF, (qy + h) * 256 + BUF)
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

    rec(geoms, cls, tx0, ty0, n, True)
    log("z%-2d %6d features  %5d label runs  %6d tiles" % (z, len(geoms), len(runs), len(tiles) - n0))


def build_labels_only(z, runs, tiles, trange=None):
    """zoom above the geometry: tiles that only hold labels (the renderer scales the geometry up)"""
    lab_by_tile = labels_by_tile(runs, trange)
    for (tx, ty), rs in lab_by_tile.items():
        tiles.append((z, tx, ty, encode_tile({}, rs, tx * 256, ty * 256)))
    log("z%-2d labels only    %5d label runs  %6d tiles" % (z, len(runs), len(lab_by_tile)))


SAMPLE = 128                 # index entries per block (TM_BLK in ttmap.c)
PART_MAX = int(os.environ.get("MKMAP_PART_MAX", (1 << 31) - (1 << 24)))   # bytes per file: offsets below 2 GiB (signed lseek on the device)


def part_path(path, i):
    """part i (0 = first) of a map: france.ttm, france.2.ttm, france.3.ttm..."""
    return path if i == 0 else "%s.%d.ttm" % (path[:-4] if path.endswith(".ttm") else path, i + 1)


def glyph_bytes(glyphs, base):
    gtab, gdata = bytearray(), bytearray()
    gdata_base = base + 16 * len(glyphs)
    for (fid, w, h, ox, oy, bm, hw, hh, hox, hoy, halo) in glyphs:
        gtab += struct.pack("<BBBbbBBbbBHI", fid, w, h, ox, oy, hw, hh, hox, hoy, 0, 0, gdata_base + len(gdata))
        gdata += bm + halo
    return bytes(gtab + gdata)


FORMAT = int(os.environ.get("MKMAP_FORMAT", 2))   # 1: maps for firmware before 1.3.0
BLOCK_TILES = 64             # format 2: tiles per compressed block...
BLOCK_RAW = 64 << 10         # ...and bytes before compression (a bigger tile is a block alone)


def tile_v2(blob, drop=None):
    """tile blob of format 1 (encode_tile) -> format 2: the classes of drop removed, and the
    labels written compactly (glyph id, then x and y as the difference from the previous glyph,
    as zigzag varints; the angle as a byte difference). Lossless: the same picture."""
    nl, nr = struct.unpack_from("<HH", blob, 0)
    p, layers = 4, []
    for _ in range(nl):
        ln = struct.unpack_from("<I", blob, p + 4)[0]
        if not drop or blob[p] not in drop:
            layers.append(blob[p:p + 8 + ln])
        p += 8 + ln
    out = bytearray(struct.pack("<HH", len(layers), nr))
    for l in layers:
        out += l
    for _ in range(nr):
        out += blob[p:p + 6]
        ng = blob[p + 5]
        p += 6
        px = py = pa = 0
        for _ in range(ng):
            gid, x, y, a = struct.unpack_from("<HhhB", blob, p)
            p += 7
            varint(out, gid); varint(out, zz(x - px) & 0xFFFFFFFF); varint(out, zz(y - py) & 0xFFFFFFFF)
            out.append((a - pa) & 255)
            px, py, pa = x, y, a
    return bytes(out)


def _compress(raw):
    import lzma
    return lzma.compress(raw, format=lzma.FORMAT_XZ, check=lzma.CHECK_NONE,
                         filters=[{"id": lzma.FILTER_LZMA2, "preset": 9, "dict_size": 1 << 16}])


def _pack_block(job):
    """format 1 tiles -> one block. Raw block: offset of each tile (u32, from the block start),
    then the tiles (format 2); on disk: compressed size (u32), raw size (u32), xz stream (LZMA2,
    no check). Returns the block and the length of each tile."""
    tiles = [tile_v2(b, job[1]) for b in job[0]]
    head = 4 * len(tiles)
    offs, o = [], head
    for t in tiles:
        offs.append(o); o += len(t)
    raw = struct.pack("<%dI" % len(tiles), *offs) + b"".join(tiles)
    c = _compress(raw)
    return struct.pack("<II", len(c), len(raw)) + c, [len(t) for t in tiles]


def _blocks_v2(keys, blobs, drop, tmp):
    """format 2: tiles -> compressed blocks in the file tmp. Returns per block (first tile,
    number of tiles, bytes) and the length of every tile once converted."""
    import multiprocessing
    tlen = []
    drop = frozenset(drop or ())

    def gen():          # blocks cut on the format 1 sizes (format 2 is never larger)
        cur, size = [], 0
        for b in blobs:
            b = bytes(b)
            if cur and (len(cur) >= BLOCK_TILES or size + len(b) > BLOCK_RAW):
                yield (cur, drop)
                cur, size = [], 0
            cur.append(b); size += len(b)
        if cur:
            yield (cur, drop)
    blocks, first = [], 0
    jobs = max(1, (os.cpu_count() or 1))
    g = gen()
    with open(tmp, "wb") as fo, multiprocessing.Pool(jobs) as pool:
        while True:                            # by batches: memory stays bounded
            batch = [x for _, x in zip(range(256 * jobs), g)]
            if not batch:
                break
            for data, tl in pool.map(_pack_block, batch, chunksize=16):
                n = len(tl)
                tlen += tl
                blocks.append((first, n, len(data)))
                first += n
                fo.write(data)
            if len(blocks) // (256 * jobs) % 50 == 0:
                log("compressed %d / %d tiles" % (first, len(keys)))
    return blocks, np.array(tlen, dtype=np.int64)


def write_ttm(path, zmin, zmax, keys, lens, blobs, glyphs, box, sea_bg, gzmax, part_max=None, drop=None):
    """Write a map. keys: (n, 3) array of z, x, y sorted by (z, y, x); lens: blob sizes; blobs:
    iterable of the blobs (format 1, as encode_tile makes them) in that order. Above part_max
    bytes the map is cut into several files holding consecutive tiles (header byte 44: number of
    parts, 45: this part, from 1).
    Format 2 (magic TTMAP 2): tiles go by blocks of up to BLOCK_TILES consecutive tiles, each
    compressed (xz/LZMA2); an index entry gives the offset of its block and, in its length field,
    the tile's position in the block (high byte) and its length (low 24 bits). Labels compact
    (tile_v2). drop: class ids left out (format 2 only)."""
    part_max = part_max or PART_MAX
    keys = np.asarray(keys, dtype=np.int64).reshape(-1, 3)
    lens = np.asarray(lens, dtype=np.int64)
    nz = zmax - zmin + 1
    gsize = len(glyph_bytes(glyphs, 0))
    fixed = 64 + 8 * nz + gsize + 12
    v2 = FORMAT >= 2
    tmp = None
    if v2:
        tmp = path + ".blocks.tmp"
        blocks, tlen = _blocks_v2(keys, blobs, drop, tmp)
        units = [(f, f + n, sz) for f, n, sz in blocks]      # cut parts at block boundaries
    else:
        units = [(i, i + 1, int(lens[i])) for i in range(len(keys))]
    cuts, start, size = [], 0, fixed           # parts: [start, end) in tile order
    for a, b, sz in units:
        add = 16 * (b - a) + sz + 12 * ((b - start + SAMPLE - 1) // SAMPLE - (a - start + SAMPLE - 1) // SAMPLE)
        if size + add > part_max and a > start:
            cuts.append((start, a)); start, size = a, fixed
            add = 16 * (b - a) + sz + 12 * ((b - a + SAMPLE - 1) // SAMPLE)
        size += add
    cuts.append((start, len(keys)))
    s = 2.0 ** (zmax - ZB)
    flags = 1 if sea_bg else 0                 # bit 0: outside the data box, draw sea
    flags |= (gzmax if gzmax < zmax else 0) << 8   # high byte: last zoom with geometry (0: zmax)
    magic = b"TTMAP\x02\x00\x00" if v2 else MAGIC
    if v2:
        bi = 0
        src = open(tmp, "rb")
    else:
        it = iter(blobs)
    total = 0
    for pi, (a, b) in enumerate(cuts):
        k = keys[a:b]
        zt = []
        for z in range(zmin, zmax + 1):
            idx = np.flatnonzero(k[:, 0] == z)
            zt.append((int(idx[0]) if len(idx) else 0, len(idx)))
        ztab = b"".join(struct.pack("<II", x, y) for x, y in zt)
        index_off = 64 + len(ztab)
        # every SAMPLE-th entry (z, y, x): the renderer keeps these and reads one block of the index
        samp_off = index_off + 16 * (b - a)
        samp = b"".join(struct.pack("<III", int(k[i, 0]), int(k[i, 2]), int(k[i, 1])) for i in range(0, b - a, SAMPLE))
        glyph_off = samp_off + len(samp)
        gb = glyph_bytes(glyphs, glyph_off)
        off = glyph_off + len(gb)
        index = bytearray()
        if v2:
            pb = []                            # the blocks of this part
            while bi < len(blocks) and blocks[bi][0] < b:
                pb.append(blocks[bi]); bi += 1
            for f, n, sz in pb:
                for j in range(n):
                    index += struct.pack("<IIII", int(keys[f + j, 1]), int(keys[f + j, 2]), off, j << 24 | int(tlen[f + j]))
                off += sz
        else:
            for i in range(a, b):
                index += struct.pack("<IIII", int(keys[i, 1]), int(keys[i, 2]), off, int(lens[i]))
                off += int(lens[i])
        hdr = magic + struct.pack("<BBHIIIIiiii", zmin, zmax, flags, b - a, index_off, glyph_off, len(glyphs),
                                  int(box[0] * s), int(box[1] * s), int(box[2] * s), int(box[3] * s))
        hdr += bytes([len(cuts) if len(cuts) > 1 else 0, pi + 1 if len(cuts) > 1 else 0, 0, 0])
        hdr += struct.pack("<II", samp_off, SAMPLE)
        hdr += b"\0" * (64 - len(hdr))
        with open(part_path(path, pi), "wb") as fo:
            fo.write(hdr + ztab + index + samp + gb)
            if v2:
                left = sum(sz for _, _, sz in pb)
                while left:
                    chunk = src.read(min(left, 1 << 22))
                    fo.write(chunk); left -= len(chunk)
            else:
                for i in range(a, b):
                    blob = next(it)
                    assert len(blob) == lens[i]
                    fo.write(blob)
        total += off
        log("wrote %s: %.1f Mo, %d tiles, %d glyphs" % (part_path(path, pi), off / 1e6, b - a, len(glyphs)))
    if v2:
        src.close()
        os.remove(tmp)
    return len(cuts)


def write_file(path, zmin, zmax, tiles, gl, box, gzmax=0):
    tiles.sort(key=lambda t: (t[0], t[2], t[1]))
    keys = [(t[0], t[1], t[2]) for t in tiles]
    write_ttm(path, zmin, zmax, keys, [len(t[3]) for t in tiles], (t[3] for t in tiles), gl.list,
              HDR_BOX or box, SEA_BG, gzmax)


def gen_header(path):
    with open(path, "w") as f:
        f.write("/* generated by tools/mkmap/mkmap.py --header: do not edit */\n#ifndef TTMAP_CLASSES_H\n#define TTMAP_CLASSES_H\n")
        for cid, name, kind, minz, _ in CLASSES:
            f.write("#define TM_%-12s %2d   /* %s, from z%d */\n" % (name, cid, "area" if kind == AREA else "line", minz))
        f.write("#define TM_NCLASS      48\n#endif\n")


def configure(zmin, light, area_mul, area_simplify, drop=()):
    """module settings shared by the single run and the split jobs"""
    global AREA_MUL, AREA_SIMPLIFY, ZMIN, LABEL_REPEAT, LABEL_GAP
    ZMIN = zmin
    if light:
        DROP.add(ID["BUILDING"])
        LABEL_REPEAT, LABEL_GAP = 4.0, 512.0   # street names: half of the bytes of a country map
    for n in drop:
        DROP.add(ID[n])
    AREA_MUL = area_mul if area_mul is not None else (4.0 if light else 1.0)
    AREA_SIMPLIFY = area_simplify if area_simplify is not None else (1.0 if light else 0.35)


SPLIT_AUTO = 300e6           # bytes of .pbf above which the split mode is used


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
                         "to z15 only (drawn scaled above, with the street names of each zoom), street "
                         "names repeated less often; paths and tracks are kept (see --drop)")
    ap.add_argument("--drop", default="", help="classes to leave out, e.g. GRASS,PATH (see classes.py)")
    ap.add_argument("--gzmax", type=int, default=None, help="last zoom with geometry (default zmax, 15 with --light)")
    ap.add_argument("--area-mul", type=float, default=None, help="minimum area factor (default 1, 4 with --light)")
    ap.add_argument("--area-simplify", type=float, default=None,
                    help="simplification of areas, px (default 0.35, 1.0 with --light)")
    ap.add_argument("--lvgl", default=os.path.join(os.path.dirname(__file__), "../../src/lvgl"))
    ap.add_argument("--header")
    ap.add_argument("--split", choices=("auto", "yes", "no"), default="auto",
                    help="cut the extract into cells of the tile grid and convert them in parallel, then "
                         "merge (needs osmium-tool); auto: above %d Mo of .pbf" % (SPLIT_AUTO / 1e6))
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 1, help="split mode: parallel jobs (default: all cores)")
    ap.add_argument("--mem", type=float, default=None,
                    help="split mode: memory the jobs may use together, Go (default: 80%% of the RAM)")
    ap.add_argument("--work", help="split mode: work folder (default OUT.work; a run that stopped resumes from it)")
    ap.add_argument("--keep-work", action="store_true", help="split mode: keep the work folder at the end")
    a = ap.parse_args()
    if a.gzmax is None:
        a.gzmax = min(15, a.zmax) if a.light else a.zmax
    a.drop = sorted(set(filter(None, a.drop.upper().split(","))))
    for n in a.drop:
        if n not in ID:
            ap.error("unknown class %s (see tools/mkmap/classes.py)" % n)
    configure(a.zmin, a.light, a.area_mul, a.area_simplify, a.drop)
    if a.header:
        gen_header(a.header)
        return
    if not a.pbf or not a.out:
        ap.error("usage: mkmap.py region.osm.pbf out.ttm")
    if a.split == "yes" or (a.split == "auto" and os.path.getsize(a.pbf) > SPLIT_AUTO):
        import split
        split.run(a)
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
