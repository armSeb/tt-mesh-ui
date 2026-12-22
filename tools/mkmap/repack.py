#!/usr/bin/env python3
"""
repack - rewrite a .ttm map made by an older mkmap into the compressed format 2, in minutes,
without converting the OpenStreetMap extract again. Optionally leaves classes out.

    repack.py france.ttm france-v2.ttm [--drop GRASS,PATH]

The parts of a big map (france.2.ttm...) are read along with it. Maps of format 2 need
tt-mesh-ui 1.3.0 or later on the TomTom.
"""
import sys, os, struct, mmap, argparse, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkmap as M
from classes import ID


def parts(path):
    yield path
    i = 2
    while os.path.exists(M.part_path(path, i - 1)):
        yield M.part_path(path, i - 1)
        i += 1


def main():
    ap = argparse.ArgumentParser(description="rewrite a .ttm map in the compressed format 2")
    ap.add_argument("src")
    ap.add_argument("out")
    ap.add_argument("--drop", default="", help="classes to leave out, e.g. GRASS,PATH (see classes.py)")
    a = ap.parse_args()
    M.T0 = time.time()
    drop = set()
    for n in filter(None, a.drop.upper().split(",")):
        if n not in ID:
            ap.error("unknown class %s (see tools/mkmap/classes.py)" % n)
        drop.add(ID[n])
    if os.path.abspath(a.src) == os.path.abspath(a.out):
        ap.error("write to another file")
    maps, keys, ents = [], [], []
    for pi, p in enumerate(parts(a.src)):
        f = open(p, "rb")
        d = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        if d[:6] != b"TTMAP\x01":
            raise SystemExit("%s: not a map of format 1" % p)
        zmin, zmax, flags, n, io, go, ng = struct.unpack_from("<BBHIIII", d, 8)
        if pi == 0:
            hdr = (zmin, zmax, flags, go, ng, struct.unpack_from("<iiii", d, 28), d)
        zt = [struct.unpack_from("<II", d, 64 + 8 * i) for i in range(zmax - zmin + 1)]
        for zi, (s, c) in enumerate(zt):
            for j in range(s, s + c):
                x, y, off, l = struct.unpack_from("<IIII", d, io + 16 * j)
                keys.append((zmin + zi, x, y)); ents.append((pi, off, l))
        maps.append(d)
        M.log("%s: %d tiles" % (os.path.basename(p), n))
    zmin, zmax, flags, go, ng, box, d0 = hdr
    glyphs = []
    for i in range(ng):
        fid, w, h, ox, oy, hw, hh, hox, hoy, _, _, off = struct.unpack_from("<BBBbbBBbbBHI", d0, go + 16 * i)
        glyphs.append((fid, w, h, ox, oy, bytes(d0[off:off + w * h]), hw, hh, hox, hoy,
                       bytes(d0[off + w * h:off + w * h + hw * hh])))
    s = 2.0 ** (zmax - M.ZB)
    gzmax = flags >> 8 or zmax
    blobs = (maps[pi][off:off + l] for pi, off, l in ents)
    M.FORMAT = 2
    n = M.write_ttm(a.out, zmin, zmax, keys, [e[2] for e in ents], blobs, glyphs,
                    [v / s for v in box], flags & 1, gzmax, drop=drop)
    total = sum(os.path.getsize(M.part_path(a.out, i)) for i in range(n))
    before = sum(len(m) for m in maps)
    M.log("%.1f Mo -> %.1f Mo (%d%%)%s" % (before / 1e6, total / 1e6, round(100.0 * total / before),
                                         ", %d files: copy them all, side by side" % n if n > 1 else ""))


if __name__ == "__main__":
    main()
