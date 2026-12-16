#!/usr/bin/env python3
"""
Extract files from a TomTom ttsystem image (TTBL container).

  ttsystem_extract.py ttsystem --sections OUTDIR          # raw sections (initramfs.gz and zImage)
  ttsystem_extract.py ttsystem --files OUTDIR bin/gltt bin/ttcalib ...

TTBL layout: "TTBL", then sections [u32 len][u32 load addr][data][16-byte signature],
ended by a zero-length record. One section is a gzip'd newc cpio (initramfs): section 0
on the ONE, section 1 on the XL (kernel first).
"""
import gzip, os, struct, sys


def sections(path):
    d = open(path, 'rb').read()
    if d[:4] != b'TTBL':
        sys.exit(f'{path}: not a TomTom ttsystem (no TTBL magic)')
    p, out = 4, []
    while p + 8 <= len(d):
        ln, addr = struct.unpack_from('<II', d, p)
        if ln == 0 or p + 8 + ln + 16 > len(d):
            break
        out.append((addr, d[p + 8:p + 8 + ln]))
        p += 8 + ln + 16
    return out


def cpio_entries(data):
    p = 0
    while p + 110 <= len(data):
        h = data[p:p + 110]
        if h[:6] not in (b'070701', b'070702'):
            sys.exit('bad cpio header')
        f = [int(h[6 + 8 * i:14 + 8 * i], 16) for i in range(13)]
        mode, fsize, nsize = f[1], f[6], f[11]
        name = data[p + 110:p + 110 + nsize - 1].decode()
        p = (p + 110 + nsize + 3) & ~3
        body = data[p:p + fsize]
        p = (p + fsize + 3) & ~3
        if name == 'TRAILER!!!':
            break
        yield name.lstrip('./'), mode, body


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    img, mode, outdir = sys.argv[1], sys.argv[2], sys.argv[3]
    os.makedirs(outdir, exist_ok=True)
    secs = sections(img)
    if mode == '--sections':
        for i, (addr, data) in enumerate(secs):
            open(os.path.join(outdir, f'sec{i}_{addr:08x}'), 'wb').write(data)
        return
    wanted = set(w.lstrip('/') for w in sys.argv[4:])
    files = {}
    for name, m, body in cpio_entries(gzip.decompress(next(d for a, d in secs if d[:2] == b'\x1f\x8b'))):
        files[name] = (m, body)
    for w in wanted:
        seen = 0
        while w in files and (files[w][0] & 0o170000) == 0o120000 and seen < 8:   # follow symlinks
            tgt = files[w][1].decode()
            w = os.path.normpath(os.path.join(os.path.dirname(w), tgt)).lstrip('/') if not tgt.startswith('/') else tgt.lstrip('/')
            seen += 1
        if w not in files:
            sys.exit(f'{img}: {w} not found in the initramfs')
        dst = os.path.join(outdir, os.path.basename(w))
        open(dst, 'wb').write(files[w][1])
        os.chmod(dst, files[w][0] & 0o777)
        print(f'  {w} -> {dst} ({len(files[w][1])} bytes)')


if __name__ == '__main__':
    main()
