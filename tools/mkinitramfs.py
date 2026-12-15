#!/usr/bin/env python3
"""
Build a gzip'd newc cpio initramfs without root privileges.

  mkinitramfs.py devices.list ROOTDIR out.cpio.gz

devices.list uses the gen_init_cpio syntax (dir / nod / pipe / slink lines);
everything under ROOTDIR is added on top, owned by root:root.
mtimes are fixed (SOURCE_DATE_EPOCH, default 0) so builds are reproducible.
"""
import gzip, os, stat, sys

EPOCH = int(os.environ.get('SOURCE_DATE_EPOCH', '0'))
ino = [1000]
seen = set()


def hdr(name, mode, size=0, nlink=1, rdevmaj=0, rdevmin=0):
    ino[0] += 1
    name_b = name.encode() + b'\0'
    h = '070701' + ''.join('%08X' % v for v in (
        ino[0], mode, 0, 0, nlink, EPOCH, size, 0, 0, rdevmaj, rdevmin, len(name_b), 0))
    out = h.encode() + name_b
    out += b'\0' * ((4 - len(out) % 4) % 4)
    return out


def entry(name, mode, data=b'', **kw):
    name = name.lstrip('/')
    if name in seen:
        return b''
    seen.add(name)
    out = hdr(name, mode, len(data), **kw) + data
    out += b'\0' * ((4 - len(data) % 4) % 4)
    return out


def main():
    devlist, root, outp = sys.argv[1:4]
    blob = bytearray()
    for line in open(devlist):
        f = line.split()
        if not f or f[0].startswith('#'):
            continue
        if f[0] == 'dir':
            blob += entry(f[1], stat.S_IFDIR | int(f[2], 8), nlink=2)
        elif f[0] == 'nod':
            typ = stat.S_IFCHR if f[5] == 'c' else stat.S_IFBLK
            blob += entry(f[1], typ | int(f[2], 8), rdevmaj=int(f[6]), rdevmin=int(f[7]))
        elif f[0] == 'pipe':
            blob += entry(f[1], stat.S_IFIFO | int(f[2], 8))
        elif f[0] == 'slink':
            blob += entry(f[1], stat.S_IFLNK | int(f[3], 8), f[2].encode())
    for dirpath, dirs, files in os.walk(root):
        dirs.sort(); files.sort()
        rel = os.path.relpath(dirpath, root)
        if rel != '.':
            blob += entry(rel, stat.S_IFDIR | (os.lstat(dirpath).st_mode & 0o7777), nlink=2)
        for fn in files + [d for d in dirs if os.path.islink(os.path.join(dirpath, d))]:
            p = os.path.join(dirpath, fn)
            r = os.path.normpath(os.path.join(rel, fn))
            st = os.lstat(p)
            if stat.S_ISLNK(st.st_mode):
                blob += entry(r, stat.S_IFLNK | 0o777, os.readlink(p).encode())
            elif stat.S_ISREG(st.st_mode):
                blob += entry(r, stat.S_IFREG | (st.st_mode & 0o7777), open(p, 'rb').read())
    blob += entry('TRAILER!!!', 0)
    blob += b'\0' * ((512 - len(blob) % 512) % 512)
    with open(outp, 'wb') as fo:
        fo.write(gzip.compress(bytes(blob), compresslevel=9, mtime=0))
    print(f'{outp}: {len(seen)} entries, {len(blob)} bytes uncompressed')


if __name__ == '__main__':
    main()
