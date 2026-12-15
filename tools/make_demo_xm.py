#!/usr/bin/env python3
"""Generate an original 6-channel FastTracker 2 module (synthesised samples) for testing."""
import math, random, struct, sys

random.seed(7)

def s8(v):
    return max(-128, min(127, int(round(v))))

def wave(kind, n=32, amp=100):
    out = []
    for i in range(n):
        ph = i / n
        if kind == 'saw':   v = (2 * ph - 1) * amp
        elif kind == 'sq':  v = amp if ph < 0.5 else -amp
        elif kind == 'pulse': v = amp if ph < 0.25 else -amp
        elif kind == 'tri': v = (4 * ph - 1 if ph < 0.5 else 3 - 4 * ph) * amp
        else:               v = math.sin(2 * math.pi * ph) * amp
        out.append(s8(v))
    return out

def drum(kind, rate=8363):
    out = []
    if kind == 'kick':
        n = int(rate * 0.25); ph = 0.0
        for i in range(n):
            t = i / rate
            f = 40 + 110 * math.exp(-t * 30)
            ph += f / rate
            out.append(s8(math.sin(2 * math.pi * ph) * 120 * math.exp(-t * 9)))
    elif kind == 'snare':
        n = int(rate * 0.2)
        for i in range(n):
            t = i / rate
            v = random.uniform(-1, 1) * 90 * math.exp(-t * 18) + math.sin(2 * math.pi * 190 * t) * 50 * math.exp(-t * 25)
            out.append(s8(v))
    else:  # hat
        n = int(rate * 0.06); prev = 0
        for i in range(n):
            t = i / rate
            r = random.uniform(-1, 1)
            out.append(s8((r - prev) * 55 * math.exp(-t * 60))); prev = r
    return out

def delta(data):
    out, old = bytearray(), 0
    for v in data:
        out.append((v - old) & 0xFF); old = v
    return bytes(out)

def env(points, sustain=None):
    pts = b''.join(struct.pack('<HH', x, y) for x, y in points).ljust(48, b'\0')
    return pts, len(points), (0 if sustain is None else sustain), (1 | (2 if sustain is not None else 0))

def instrument(name, sample, loop, vol=64, rel=0, fine=0, envp=None, pan=128, fadeout=0x200):
    sname = name.encode()[:22].ljust(22, b'\0')
    hdr = struct.pack('<I', 263) + sname + bytes([0]) + struct.pack('<H', 1) + struct.pack('<I', 40)
    hdr += bytes(96)
    if envp:
        pts, npts, sus, typ = env(*envp)
    else:
        pts, npts, sus, typ = bytes(48), 0, 0, 0
    hdr += pts + bytes(48) + bytes([npts, 0, sus, 0, 0, 0, 0, 0, typ, 0]) + bytes(4) + struct.pack('<H', fadeout)
    hdr += bytes(22)
    assert len(hdr) == 263, len(hdr)
    length = len(sample)
    lstart, llen, typ = (0, length, 1) if loop else (0, 0, 0)
    sh = struct.pack('<IIIBbBBbB', length, lstart, llen, vol, fine, typ, pan, rel, 0) + sname
    assert len(sh) == 40
    return hdr + sh + delta(sample)

NOTE = {'C': 0, 'C#': 1, 'D': 2, 'D#': 3, 'E': 4, 'F': 5, 'F#': 6, 'G': 7, 'G#': 8, 'A': 9, 'A#': 10, 'B': 11}
def n(name, octv):
    return NOTE[name] + 12 * octv + 1   # XM: C-0 = 1

# channels: 0 kick, 1 snare, 2 hat, 3 bass, 4 arp, 5 lead
INS_KICK, INS_SNARE, INS_HAT, INS_BASS, INS_ARP, INS_LEAD = 1, 2, 3, 4, 5, 6
CH = 6
chords = [('A', [('A', 3), ('C', 4), ('E', 4)]), ('F', [('F', 3), ('A', 3), ('C', 4)]),
          ('C', [('C', 4), ('E', 4), ('G', 4)]), ('G', [('G', 3), ('B', 3), ('D', 4)])]
lead = [('E', 5), None, ('D', 5), ('C', 5), None, ('A', 4), None, None, ('C', 5), None, ('A', 4), None, ('E', 5), None, ('D', 5), None,
        ('C', 5), None, None, ('A', 4), None, ('F', 4), None, None, ('A', 4), None, ('C', 5), None, ('D', 5), None, None, None,
        ('E', 5), None, ('G', 5), None, ('E', 5), None, ('C', 5), None, ('D', 5), None, ('E', 5), None, ('C', 5), None, None, None,
        ('D', 5), None, ('B', 4), None, ('G', 4), None, ('B', 4), None, ('D', 5), None, ('G', 5), None, ('F#', 5), None, ('D', 5), None]

def pattern(drums=True, bass=True, arp=False, mel=False, fill=False):
    rows = []
    for r in range(64):
        cells = [[0, 0, 0, 0, 0] for _ in range(CH)]
        bar, step = divmod(r, 16)
        root, tones = chords[bar]
        if drums:
            if step in (0, 8) or (step == 10 and bar % 2): cells[0] = [n('C', 4), INS_KICK, 0, 0, 0]
            if step in (4, 12) or (fill and bar == 3 and step in (13, 14, 15)): cells[1] = [n('C', 4), INS_SNARE, 0, 0, 0]
            if step % 2 == 0: cells[2] = [n('C', 4), INS_HAT, 0x10 + (40 if step % 4 else 56), 0, 0]
        if bass and step % 2 == 0:
            nt = n(root, 2) + (12 if step % 4 == 2 else 0)
            cells[3] = [nt, INS_BASS, 0, 0, 0]
        if arp:
            t = tones[step % 3]
            cells[4] = [n(t[0], t[1] + 1), INS_ARP, 0x10 + 36, 0, 0]
        if mel and lead[r]:
            cells[5] = [n(*lead[r]), INS_LEAD, 0, 0, 0]
        rows.append(cells)
    data = b''.join(bytes(c) for row in rows for c in row)
    return struct.pack('<IBHH', 9, 0, 64, len(data)) + data

pats = [pattern(), pattern(arp=True), pattern(arp=True, mel=True), pattern(arp=True, mel=True, fill=True),
        pattern(drums=False, arp=True, mel=True)]
order = [0, 1, 2, 3, 4, 2, 3, 1]

ins = [
    instrument('kick', drum('kick'), False, vol=64),
    instrument('snare', drum('snare'), False, vol=52),
    instrument('hat', drum('hat'), False, vol=36, pan=170),
    instrument('bass', wave('saw', amp=110), True, vol=46, envp=([(0, 64), (6, 40), (30, 28)], 2)),
    instrument('arp', wave('pulse', amp=90), True, vol=26, pan=80, envp=([(0, 64), (8, 12), (12, 0)], None)),
    instrument('lead', wave('tri', amp=118), True, vol=48, pan=150, envp=([(0, 50), (4, 64), (20, 40), (60, 30)], 3)),
]

hdr = b'Extended Module: ' + b'TomTom demo'.ljust(20, b'\0') + b'\x1a' + b'ttui gen.py'.ljust(20, b'\0')
hdr += struct.pack('<HIHHHHHHHH', 0x0104, 276, len(order), 0, CH, len(pats), len(ins), 1, 6, 125)
hdr += bytes(order).ljust(256, b'\0')
out = hdr + b''.join(pats) + b''.join(ins)
open(sys.argv[1] if len(sys.argv) > 1 else 'demo.xm', 'wb').write(out)
print('written', len(out), 'bytes')
