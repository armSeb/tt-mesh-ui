#!/usr/bin/env python3
"""
split.py - mkmap for large extracts (a whole country), in parallel and in bounded memory.
Called by mkmap.py (--split, automatic above 300 Mo of .pbf).

  1. scan: one pass over the extract (after `osmium tags-filter` when osmium-tool is installed,
     which drops what the map does not use and makes the pass faster). Every feature is stored,
     whole and projected, in the buckets (tiles of zoom BUCKET_Z) its box touches, one file per
     bucket and per first zoom of its class. The node locations are kept in a file, not in RAM.
     The coastline and the place names of the whole map are prepared here: the sea of any
     rectangle comes from the same coastline, and place names are placed once, globally.
  2. cells: the map is cut into cells = tiles of the map grid. A cell small enough for the memory
     makes all its zooms; a bigger one makes only the zoom(s) its size allows, with what those
     zooms draw, and is cut into its 16 cells two zooms below. Each tile of the map belongs to
     exactly one cell, and each cell sees the features around it whole: no seams.
  3. merge: the tiles of all cells go into one .ttm (several files above 2 Gio, see write_ttm).

The cells run as separate processes (--jobs), as many at a time as the memory (--mem) allows.
A run that stops (power cut, Ctrl-C) resumes where it was when started again with the same
command: the work folder keeps what is done.
"""
import sys, os, json, time, struct, shutil, pickle, subprocess, collections
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkmap as M
from classes import OSMIUM_FILTER, ID, CLASSES

HERE = os.path.dirname(os.path.abspath(__file__))
BUCKET_Z = 11               # zoom of the tiles the features are stored by
PLACE_BUCKET = 7            # zoom of the buckets the global place names are stored by
FLUSH = 200e6               # bytes of features kept in memory by the scan before writing them
MINZ = sorted({c[3] for c in CLASSES})


def log(*a):
    print("[%s]" % time.strftime("%H:%M:%S"), *a, flush=True)


def sh(cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        raise SystemExit("failed (%d): %s\n%s" % (r.returncode, " ".join(cmd), r.stdout or ""))
    return r.stdout


def hms(t):
    return "%dh%02d" % (t // 3600, t % 3600 // 60)


# ------------------------------------------------------------------ geometry
def cell_rect(k, x, y):
    """world pixels (zoom ZB) of tile x, y of zoom k"""
    s = 256.0 * (1 << (M.ZB - k))
    return (x * s, y * s, (x + 1) * s, (y + 1) * s)


def cell_range(k, x, y, z):
    """tile range (inclusive) of zoom z >= k covered by cell k/x/y"""
    d = z - k
    return (x << d, y << d, ((x + 1) << d) - 1, ((y + 1) << d) - 1)


def tiles_of(rect, k):
    s = 256.0 * (1 << (M.ZB - k))
    return int(rect[0] // s), int(rect[1] // s), int(rect[2] // s), int(rect[3] // s)


def cells_of_box(box, k, within=None):
    x0, y0, x1, y1 = tiles_of(box, k)
    if within:
        wk, wx, wy = within
        d = k - wk
        x0, y0 = max(x0, wx << d), max(y0, wy << d)
        x1, y1 = min(x1, ((wx + 1) << d) - 1), min(y1, ((wy + 1) << d) - 1)
    return [(k, x, y) for x in range(x0, x1 + 1) for y in range(y0, y1 + 1)]


def margin(z):
    """world pixels around a cell whose first zoom is z: twice the tile clipping margin"""
    return 2 * M.BUF * (1 << (M.ZB - z))


def cid(c):
    return "%d_%d_%d" % tuple(c)


def params_of(P):
    M.configure(P["zmin"], P["light"], P["area_mul"], P["area_simplify"], P.get("drop", ()))


# ---------------------------------------------------------------------- scan
def bucket_path(work, minz, bx, by):
    return os.path.join(work, "buckets", "%d" % minz, "%d_%d.pkl" % (bx, by))


def scan(P, src):
    """one pass over the extract: features into buckets, coastline, place names"""
    work = P["work"]
    params_of(P)
    M.T0 = time.time()
    shutil.rmtree(os.path.join(work, "buckets"), ignore_errors=True)
    for mz in MINZ:
        os.makedirs(os.path.join(work, "buckets", "%d" % mz))
    buf, held = collections.defaultdict(list), [0]
    places, coast = [], []
    minz = {c[0]: c[3] for c in CLASSES}

    def flush():
        for (mz, bx, by), recs in buf.items():
            with open(bucket_path(work, mz, bx, by), "ab") as f:
                pickle.dump(recs, f, protocol=pickle.HIGHEST_PROTOCOL)
        buf.clear()
        held[0] = 0
    allowed = M.allowed_classes()
    store = "sparse_file_array," + os.path.join(work, "locations.bin")
    n, t = 0, time.time()
    bb = [np.inf, np.inf, -np.inf, -np.inf]          # data box
    for ev in M.scan_pbf(src, True, True, allowed, True, store):
        if ev[0] == "feat":
            _, c, g, name, fid = ev
            if g.is_empty:
                continue
            b = g.bounds
            bb = [min(bb[0], b[0]), min(bb[1], b[1]), max(bb[2], b[2]), max(bb[3], b[3])]
            w = M.shapely.to_wkb(g)
            rec = (fid, c, M.feat_size(c, g), name, b, w)
            x0, y0, x1, y1 = tiles_of(b, BUCKET_Z)
            for bx in range(x0, x1 + 1):
                for by in range(y0, y1 + 1):
                    buf[(minz[c], bx, by)].append(rec)
            held[0] += (len(w) + 100) * (x1 - x0 + 1) * (y1 - y0 + 1)
            if held[0] > FLUSH:
                flush()
            n += 1
            if n % 1000000 == 0:
                log("%d features (%.0f/s)" % (n, n / (time.time() - t)))
        elif ev[0] == "place":
            places.append(ev[1])
        else:
            coast.append(ev[1])
    flush()
    if n == 0:
        raise SystemExit("no map data in %s" % src)
    try:
        os.remove(os.path.join(work, "locations.bin"))
    except OSError:
        pass
    log("%d features, %d places, %d coastline ways" % (n, len(places), len(coast)))
    # coastline
    c = M.Coast.from_ways(coast)
    (c or M.Coast(*M.Coast.chunks([]))).save(os.path.join(work, "coast.npz"))
    if c is not None:
        lo, hi = c.coords.min(0), c.coords.max(0)
        bb = [min(bb[0], lo[0]), min(bb[1], lo[1]), max(bb[2], hi[0]), max(bb[3], hi[1])]
    # place names, placed once for the whole map, stored by bucket
    gl = M.Glyphs(P["lvgl"])
    pdir = os.path.join(work, "places")
    shutil.rmtree(pdir, ignore_errors=True)
    os.makedirs(pdir)
    uid = 0
    for z in range(P["zmin"], P["zmax"] + 1):
        runs = M.place_places(places, gl, z, M.Collide(), chars=True)
        buckets = collections.defaultdict(list)
        dz = z - PLACE_BUCKET
        f = (lambda v: v >> dz) if dz >= 0 else (lambda v: v << -dz)
        for r in runs:
            t0 = M.run_tiles(r[3])
            for bx in range(f(max(t0[0], 0)), f(max(t0[2], 0)) + 1):
                for by in range(f(max(t0[1], 0)), f(max(t0[3], 0)) + 1):
                    buckets[(bx, by)].append((uid, r))
            uid += 1
        for (bx, by), rs in buckets.items():
            with open(os.path.join(pdir, "%d_%d_%d.pkl" % (z, bx, by)), "wb") as fo:
                pickle.dump(rs, fo)
        M.log("z%d: %d place names" % (z, len(runs)))
    return c is not None, bb


# ----------------------------------------------------------------- cell jobs
def load_place_runs(work, z, trange):
    """global place runs that reach the tiles of trange at zoom z"""
    d = z - PLACE_BUCKET
    if d >= 0:
        bx0, by0, bx1, by1 = trange[0] >> d, trange[1] >> d, trange[2] >> d, trange[3] >> d
    else:
        bx0, by0, bx1, by1 = trange[0] << -d, trange[1] << -d, ((trange[2] + 1) << -d) - 1, ((trange[3] + 1) << -d) - 1
    seen, runs = set(), []
    for bx in range(bx0, bx1 + 1):
        for by in range(by0, by1 + 1):
            p = os.path.join(work, "places", "%d_%d_%d.pkl" % (z, bx, by))
            if not os.path.exists(p):
                continue
            with open(p, "rb") as f:
                for i, r in pickle.load(f):
                    if i not in seen:
                        seen.add(i); runs.append(r)
    return runs


def load_features(work, rect, maxz):
    """features whose box meets rect, of the classes drawn up to maxz (None: all)"""
    d = M.Data()
    tol, minsize = M.low_zoom_filter(maxz)
    allowed = M.allowed_classes(maxz)
    streets = maxz is None or maxz >= min(M.STREET_MINZ.values())
    seen = set()
    x0, y0, x1, y1 = tiles_of(rect, BUCKET_Z)
    for mz in MINZ:
        if maxz is not None and mz > maxz:
            continue
        for bx in range(x0, x1 + 1):
            for by in range(y0, y1 + 1):
                p = bucket_path(work, mz, bx, by)
                if not os.path.exists(p):
                    continue
                with open(p, "rb") as f:
                    while True:
                        try:
                            recs = pickle.load(f)
                        except EOFError:
                            break
                        for fid, c, size, name, b, w in recs:
                            if fid in seen or c not in allowed:
                                continue
                            if b[0] > rect[2] or b[2] < rect[0] or b[1] > rect[3] or b[3] < rect[1]:
                                continue
                            seen.add(fid)
                            M.add_feature(d, c, M.shapely.from_wkb(w), size, name if streets else None,
                                          tol, minsize)
    return d


def gid_positions(blob):
    """offsets of the glyph ids in a tile blob (to renumber them in the merge)"""
    nl, nr = struct.unpack_from("<HH", blob, 0)
    p = 4
    for _ in range(nl):
        p += 8 + struct.unpack_from("<I", blob, p + 4)[0]
    out = []
    for _ in range(nr):
        n = blob[p + 5]
        p += 6
        out.extend(range(p, p + 7 * n, 7))
        p += 7 * n
    return out


def write_tiles(path, tiles, gl):
    """tiles of a job: records <B I I I> z x y len + blob, sorted (z, y, x); positions of the
    glyph ids; glyph keys of the job's own ids"""
    tiles.sort(key=lambda t: (t[0], t[2], t[1]))
    pos = []
    with open(path + ".tmp", "wb") as f:
        off = 0
        for z, x, y, b in tiles:
            f.write(struct.pack("<BIII", z, x, y, len(b)))
            off += 13
            pos.extend(off + p for p in gid_positions(b))
            f.write(b)
            off += len(b)
    np.save(path + ".gid.npy", np.array(pos, dtype=np.int64))
    keys = [None] * len(gl.list)
    for k, i in gl.ids.items():
        keys[i] = list(k)
    with open(path + ".glyphs.json", "w") as f:
        json.dump(keys, f)
    os.replace(path + ".tmp", path)


def do_cell(P, cell, build, leaf, gl, tiles):
    work = P["work"]
    k, x, y = cell
    r = cell_rect(k, x, y)
    m = margin(build[0])
    rect = (r[0] - m, r[1] - m, r[2] + m, r[3] + m)
    d = load_features(work, rect, None if leaf else build[-1])
    if P["sea"]:
        coast = M.Coast.load(os.path.join(work, "coast.npz"), rect)
        sea = coast.sea_in(rect) if coast else None
        if sea is not None and not sea.is_empty:
            d.geoms.insert(0, sea); d.cls.insert(0, ID["SEA"]); d.size.insert(0, sea.area)
    M.log("cell %s: %d features" % (cid(cell), len(d.geoms)))
    for z in build:
        tr = cell_range(k, x, y, z)
        col = M.Collide()
        runs = []
        for color, halo, f, gs, b in load_place_runs(work, z, tr):
            col.add(b)
            runs.append((color, halo, f, [(gl.gid(f, ch), gx, gy, a) for ch, gx, gy, a in gs]))
        if d.streets:
            runs += M.place_streets(d, gl, z, col, own=tr)
        if z <= P["gzmax"]:
            M.build_zoom(d, z, None, runs, tiles, tr)
        else:
            M.build_labels_only(z, runs, tiles, tr)


def job(path):
    """a batch of cells"""
    M.T0 = time.time()
    J = json.load(open(path))
    P = J["params"]
    params_of(P)
    gl = M.Glyphs(P["lvgl"])
    tiles = []
    for c in J["cells"]:
        do_cell(P, tuple(c["cell"]), c["build"], c["leaf"], gl, tiles)
    out = None
    if tiles:
        out = os.path.join(P["work"], "tiles", J["id"] + ".bin")
        write_tiles(out, tiles, gl)
    with open(path[:-5] + ".done.json.tmp", "w") as f:
        json.dump({"tiles": out, "ntiles": len(tiles)}, f)
    os.replace(path[:-5] + ".done.json.tmp", path[:-5] + ".done.json")
    M.log("done: %d tiles" % len(tiles))


# ------------------------------------------------------------------ planning
def plan(P, box, limit, zmin, zmax):
    """cells and the zooms each makes. Data size of a cell = bytes of its buckets (by class zoom)."""
    work = P["work"]
    size = collections.defaultdict(lambda: np.zeros(len(MINZ)))     # bucket -> bytes by MINZ index
    for i, mz in enumerate(MINZ):
        dd = os.path.join(work, "buckets", "%d" % mz)
        for fn in os.listdir(dd):
            bx, by = map(int, fn[:-4].split("_"))
            size[(bx, by)][i] += os.path.getsize(os.path.join(dd, fn))
    agg = {BUCKET_Z: dict(size)}
    for k in range(BUCKET_Z - 1, -1, -1):
        a = collections.defaultdict(lambda: np.zeros(len(MINZ)))
        for (bx, by), v in agg[k + 1].items():
            a[(bx >> 1, by >> 1)] += v
        agg[k] = dict(a)

    def nbytes(k, x, y, maxz=None):
        if k <= BUCKET_Z:
            v = agg[k].get((x, y))
        else:
            v = agg[BUCKET_Z].get((x >> (k - BUCKET_Z), y >> (k - BUCKET_Z)))
            v = None if v is None else v / 4 ** (k - BUCKET_Z)
        if v is None:
            return 0.0
        return float(v.sum() if maxz is None else v[[i for i, mz in enumerate(MINZ) if mz <= maxz]].sum())
    L0 = zmin
    while L0 > 0 and len(cells_of_box(box, L0)) > 16:
        L0 -= 1
    cells = []                                  # (cell, build zooms, leaf, bytes to load)

    def rec(c, za):
        k = c[0]
        tot = nbytes(*c)
        if tot / 1e6 <= limit or k + 2 > zmax or k >= BUCKET_Z + 2:
            cells.append((c, list(range(za, zmax + 1)), True, tot))
            return
        b = [z for z in range(za, k + 2) if z <= zmax]
        if b:
            cells.append((c, b, False, nbytes(*c, maxz=b[-1])))
        for ch in cells_of_box(box, k + 2, c):
            rec(ch, max(za, k + 2))
    for c in cells_of_box(box, L0):
        rec(c, zmin)
    return cells


# ------------------------------------------------------------ orchestration
class Pool:
    """runs jobs as separate processes, as many as --jobs and the memory budget allow"""

    def __init__(self, jobs, budget, work):
        self.jobs, self.budget, self.work = jobs, budget, work
        self.pending, self.running = [], {}

    def add(self, jid, args, est, then):
        self.pending.append((jid, args, est, then))

    def step(self):
        self.pending.sort(key=lambda t: t[2])           # biggest first (taken from the end)
        used = sum(r[1] for r in self.running.values())
        while self.pending and len(self.running) < self.jobs:
            jid, args, est, then = self.pending[-1]
            if self.running and used + est > self.budget:
                break
            self.pending.pop()
            lf = open(os.path.join(self.work, "logs", jid + ".log"), "w")
            p = subprocess.Popen([sys.executable, os.path.join(HERE, "split.py")] + args, stdout=lf,
                                 stderr=subprocess.STDOUT)
            self.running[p.pid] = (p, est, jid, then, lf)
            used += est
        if not self.running:
            return False
        pid, status = os.wait()
        if pid not in self.running:
            return True
        p, est, jid, then, lf = self.running.pop(pid)
        lf.close()
        if status:
            for q in self.running.values():
                q[0].terminate()
            tail = open(os.path.join(self.work, "logs", jid + ".log")).read()[-3000:]
            raise SystemExit("job %s failed:\n%s\nstart the same command again to resume" % (jid, tail))
        then()
        return True


def run(a):
    T0 = time.time()
    out = os.path.abspath(a.out)
    work = os.path.abspath(a.work or out + ".work")
    for d in ("", "jobs", "tiles", "logs"):
        os.makedirs(os.path.join(work, d), exist_ok=True)
    mem = a.mem
    if mem is None:
        with open("/proc/meminfo") as f:
            mem = int(f.readline().split()[1]) / 1e6 * 0.8
    P = {"zmin": a.zmin, "zmax": a.zmax, "gzmax": a.gzmax, "light": a.light, "area_mul": a.area_mul,
         "area_simplify": a.area_simplify, "drop": a.drop, "lvgl": os.path.abspath(a.lvgl), "work": work,
         "pbf": os.path.abspath(a.pbf)}
    pp = os.path.join(work, "params.json")
    if os.path.exists(pp):
        old = json.load(open(pp))
        if {k: v for k, v in old.items() if k not in ("sea", "box", "hdr_box")} != P:
            raise SystemExit("%s holds a run with other settings: delete it or give another --work" % work)
        P = old
        log("resuming the run in", work)
    have_osmium = shutil.which("osmium") is not None
    # 1. scan
    if "sea" not in P:
        src = a.pbf
        if have_osmium:
            src = os.path.join(work, "filtered.osm.pbf")
            log("osmium tags-filter %s (%.0f Mo)" % (a.pbf, os.path.getsize(a.pbf) / 1e6))
            ex = [e for e in OSMIUM_FILTER if not (a.light and e == "wr/building")]
            sh(["osmium", "tags-filter", "-O", "-o", src, a.pbf] + ex)
            log("kept %.0f Mo  (%s)" % (os.path.getsize(src) / 1e6, hms(time.time() - T0)))
        else:
            log("osmium-tool not found (apt install osmium-tool): reading the whole extract, slower")
        log("scanning (one pass over the data)")
        sea, (x0, y0, x1, y1) = scan(P, src)
        if src != a.pbf:
            os.remove(src)
        m = 0.04 * max(x1 - x0, y1 - y0)       # the same box as a single run
        P["box"] = [x0 - m, y0 - m, x1 + m, y1 + m]
        P["hdr_box"] = [x0 - m / 2, y0 - m / 2, x1 + m / 2, y1 + m / 2]
        P["sea"] = sea
        with open(pp, "w") as f:
            json.dump(P, f)
        log("scan done (%s)" % hms(time.time() - T0))
    # 2. cells
    base = 0.25                                # Go: a job process with nothing loaded
    ratio = (12.0 if a.light else 15.0) / 1e3  # Go of memory per Mo of stored features
    limit = max(4.0, (mem / a.jobs - base) / ratio)
    cells = plan(P, P["box"], limit, a.zmin, a.zmax)
    total = sum(c[3] for c in cells) / 1e6
    log("%d cells, %.0f Mo of features to read; %d jobs, %.1f Go of memory: up to %.0f Mo per cell"
        % (len(cells), total, a.jobs, mem, limit))
    # small cells go by batches: fewer process starts
    batches, cur = [], []
    for c in sorted(cells, key=lambda c: (c[0][0], c[0][1], c[0][2])):
        if c[3] / 1e6 > limit / 8:
            batches.append([c])
            continue
        cur.append(c)
        if len(cur) >= 32 or sum(x[3] for x in cur) / 1e6 > limit / 8:
            batches.append(cur); cur = []
    if cur:
        batches.append(cur)
    pool = Pool(a.jobs, mem, work)
    tiles_files = []
    st = {"done": 0, "mo": 0.0}
    T1 = time.time()
    for bi, b in enumerate(batches):
        jid = "b%04d_%s" % (bi, cid(b[0][0]))
        jp = os.path.join(work, "jobs", jid + ".json")
        donep = jp[:-5] + ".done.json"
        mo = sum(c[3] for c in b) / 1e6

        def then(donep=donep, jid=jid, mo=mo, b=b, resumed=False):
            r = json.load(open(donep))
            if r["tiles"]:
                tiles_files.append(r["tiles"])
            st["done"] += 1
            if resumed:
                return
            st["mo"] += mo
            el = time.time() - T1
            left = max(0.0, el / max(st["mo"], 1e-3) * (total - st["mo"]))
            log("%-20s %2d cell%s %6.0f Mo  %4d/%d  %d running  %s, about %s left" % (
                jid, len(b), "s" if len(b) > 1 else " ", mo, st["done"], len(batches), len(pool.running),
                hms(time.time() - T0), hms(left)))
        if os.path.exists(donep):
            total -= mo
            then(resumed=True)
            continue
        with open(jp, "w") as f:
            json.dump({"id": jid, "params": P,
                       "cells": [{"cell": list(c[0]), "build": c[1], "leaf": c[2]} for c in b]}, f)
        pool.add(jid, ["--job", jp], base + ratio * max(x[3] for x in b) / 1e6, then)
    while pool.step():
        pass
    # 3. merge
    merge(out, P, sorted(tiles_files))
    if not a.keep_work:
        shutil.rmtree(work)
    log("finished in %s" % hms(time.time() - T0))


def merge(out, P, files):
    log("merging %d tile files" % len(files))
    gl = M.Glyphs(P["lvgl"])
    local, keys = [], set()
    for f in files:
        k = [tuple(x) for x in json.load(open(f + ".glyphs.json"))]
        local.append(k); keys.update(k)
    for k in sorted(keys):
        gl.gid(*k)
    if len(gl.list) > 65535:
        raise SystemExit("too many glyphs")
    parts = []
    for fi, f in enumerate(files):
        data = bytearray(open(f, "rb").read())
        pos = np.load(f + ".gid.npy")
        if len(pos):            # the job's glyph ids -> ids of the merged atlas
            lut = np.array([gl.ids[k] for k in local[fi]], dtype=np.int64)
            arr = np.frombuffer(data, dtype=np.uint8)
            g = lut[arr[pos].astype(np.int64) | (arr[pos + 1].astype(np.int64) << 8)]
            arr[pos] = g & 255
            arr[pos + 1] = g >> 8
            with open(f + ".tmp", "wb") as fo:
                fo.write(data)
            with open(f + ".glyphs.json", "w") as fo:          # now in merged ids (for a resume)
                json.dump([list(k) for k in sorted(keys)], fo)
            os.replace(f + ".tmp", f)
        rec = []
        p, n = 0, len(data)
        while p < n:
            z, x, y, ln = struct.unpack_from("<BIII", data, p)
            rec.append((z, x, y, ln, p + 13))
            p += 13 + ln
        a = np.array(rec, dtype=np.int64).reshape(-1, 5)
        parts.append(np.column_stack([a, np.full(len(a), fi, dtype=np.int64)]))
        del data
    t = np.concatenate(parts) if parts else np.zeros((0, 6), dtype=np.int64)
    o = np.lexsort((t[:, 1], t[:, 2], t[:, 0]))
    t = t[o]
    keys3 = t[:, :3]
    if len(keys3) > 1 and (np.diff(keys3, axis=0) == 0).all(1).any():
        raise SystemExit("merge: a tile was made twice")
    handles = {}

    def blobs():
        for z, x, y, ln, off, fi in t.tolist():
            f = handles.get(fi)
            if f is None:
                if len(handles) > 200:
                    for h in handles.values():
                        h.close()
                    handles.clear()
                f = handles[fi] = open(files[fi], "rb")
            if f.tell() != off:
                f.seek(off)
            yield f.read(ln)
    M.T0 = time.time()
    n = M.write_ttm(out, P["zmin"], P["zmax"], keys3, t[:, 3], blobs(), gl.list, P["hdr_box"], P["sea"], P["gzmax"])
    for h in handles.values():
        h.close()
    if n > 1:
        log("the map is in %d files: copy them all, side by side" % n)


if __name__ == "__main__":
    if sys.argv[1] == "--job":
        job(sys.argv[2])
