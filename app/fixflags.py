# Rewrite ELF e_flags to the value used by the TomTom OABI binaries (0x602)
# so the 2.6.13 loader sees a plain "old ABI, soft-float" executable.
import struct, sys
p = sys.argv[1]
d = bytearray(open(p, 'rb').read())
assert d[:4] == b'\x7fELF' and d[18] == 40   # EM_ARM
old = struct.unpack_from('<I', d, 36)[0]
struct.pack_into('<I', d, 36, 0x602)
open(p, 'wb').write(d)
print(f'{p}: e_flags {old:#x} -> 0x602')
