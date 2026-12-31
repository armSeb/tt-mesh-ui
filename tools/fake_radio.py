#!/usr/bin/env python3
"""Fake MeshCore companion radio on a pty, to test the MeshCore app in the simulator.

    python3 tools/fake_radio.py &        # writes the pty name to /tmp/mc-sim-dev
    qemu-arm build/app/tt-mesh-ui --sim fb.raw 16

Frame layouts follow MeshCore examples/companion_radio/MyMesh.cpp (v1.19).
Each command and its answer are logged on stderr. Stops after 60 s.
With --many N, N more messages wait in the queue and come slowly (sync view).
With --lost T, 3 messages are queued T s in WITHOUT the MSG_WAITING push (heard while
the TomTom slept): the app must fetch them by itself. --run S sets the run time.
With --ahead, the radio's clock is 260 s ahead and refuses the TomTom's time.
Answers the CLI ("get ble", "set ble on|off", patch 0002), logins, status and telemetry
requests (the sensor wants the password "jardin").
With --map LAT,LON, 40 more nodes with positions around that point (map views 51-56),
named in English with --en.
"""
import hashlib, hmac, os, struct, sys, time, select, tty
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

M, S = os.openpty()
tty.setraw(S)
open('/tmp/mc-sim-dev', 'w').write(os.ttyname(S))
NOW = 1797327312                      # the simulator's clock (2026-12-15 09:35:12 UTC)


def log(*a):
    print('fake_radio:', *a, file=sys.stderr, flush=True)


def send(payload):
    os.write(M, b'>' + struct.pack('<H', len(payload)) + payload)


def contact(code, k0, typ, path, name, adv, lat=0, lon=0):
    key = bytes((k0 + i) & 0xFF for i in range(32))
    return (bytes([code]) + key + bytes([typ, 0, path & 0xFF]) + bytes(64)
            + name.encode().ljust(32, b'\0')[:32] + struct.pack('<IiiI', adv, lat, lon, adv))


CONTACTS = [(0x30, 1, 1, 'Alice', NOW - 300), (0x10, 2, 0, 'Relais Mont-de-Marsan', NOW - 600, 43890000, -500000),
            (0x40, 1, 0xFF, 'Bob', NOW - 9000), (0x50, 3, 2, 'Salon Landes', NOW - 4000),
            (0x60, 2, 0xFF, 'Relais Dax', NOW - 200),        # no path: found by a path discovery
            (0x70, 4, 1, 'Capteur jardin', NOW - 1200)]
if '--map' in sys.argv:
    import random
    rnd = random.Random(4)
    la, lo = (float(v) for v in sys.argv[sys.argv.index('--map') + 1].split(','))
    en = '--en' in sys.argv
    CONTACTS = [(0x10, 2, 0, 'Hilltop repeater' if en else 'Relais du Mont', NOW - 600, int(la * 1e6), int(lo * 1e6))]
    KINDS = [(2, 'Relais'), (2, 'Répéteur solaire'), (1, 'Bob 📡'), (3, 'Salon'), (4, 'Capteur'), (1, 'Alice')]
    if en:
        KINDS = [(2, 'Repeater'), (2, 'Solar repeater'), (1, 'Bob 📡'), (3, 'Room'), (4, 'Sensor'), (1, 'Alice')]
    for i in range(40):
        typ, name = KINDS[i % len(KINDS)]
        d = (0, 0) if i in (6, 7, 8) else (rnd.gauss(0.06, 0.07), rnd.gauss(0.02, 0.05))   # three at one place
        CONTACTS.append((0x11 + i, typ, i % 4, '%s %d' % (name, i + 1), NOW - 300 * i * i,
                         int((la + 0.03 + d[0]) * 1e6), int((lo + 0.03 + d[1]) * 1e6)))
CHANNELS = {0: 'Public', 1: '#landes'}
SECRET = {0: bytes(range(16)), 1: bytes(range(16, 32))}
region = ''
queue = []
ble = True
AHEAD = 260 if '--ahead' in sys.argv else 0


def repeat_of(idx, ts, name, text, hops):
    """raw GRP_TXT packet as a repeater sends it again (PUSH_LOG_RX_DATA payload)"""
    pt = struct.pack('<I', ts) + b'\0' + (name + ': ' + text).encode()
    pt += bytes(-len(pt) % 16)
    ct = Cipher(algorithms.AES(SECRET[idx]), modes.ECB()).encryptor().update(pt)
    hdr = 5 << 2 | 1                              # GRP_TXT, flood
    return bytes([hdr, (1 << 6) | hops]) + bytes(2 * hops) + bytes([0x11, 0, 0]) + ct


def chan_msg(idx, hops, ts, text):
    return bytes([17, 20, 0, 0, idx, hops, 0]) + struct.pack('<I', ts) + text.encode()


def dm(k0, hops, ts, text):
    key6 = bytes((k0 + i) & 0xFF for i in range(6))
    return bytes([16, 28, 0, 0]) + key6 + bytes([hops, 0]) + struct.pack('<I', ts) + text.encode()


def region_key(name):
    return hashlib.sha256(('#' + name).encode()).digest()[:16]


def scoped(idx, ts, name, text, region, hops=1):
    """raw GRP_TXT heard with a region (transport flood): PUSH_LOG_RX_DATA payload"""
    pt = struct.pack('<I', ts) + b'\0' + (name + ': ' + text).encode()
    pt += bytes(-len(pt) % 16)
    ct = Cipher(algorithms.AES(SECRET[idx]), modes.ECB()).encryptor().update(pt)
    chash = hashlib.sha256(SECRET[idx]).digest()[0]
    payload = bytes([chash, 0, 0]) + ct
    code = struct.unpack('<H', hmac.new(region_key(region), bytes([5]) + payload, hashlib.sha256).digest()[:2])[0]
    code = 1 if code == 0 else 0xFFFE if code == 0xFFFF else code
    hdr = 5 << 2 | 0                              # GRP_TXT, transport flood
    return bytes([0x88, 30, 0xA8, hdr]) + struct.pack('<HH', code, 0) + bytes([hops]) + bytes(hops) + payload


MANY = int(sys.argv[sys.argv.index('--many') + 1]) if '--many' in sys.argv else 0
SLOW = 0.12 if MANY else 0

queue += [chan_msg(0, 2, NOW - 900, 'Alice: Salut depuis la vraie trame !'),
          chan_msg(1, 0xFF, NOW - 60, 'Bob: Réunion à 18 h ?'),
          dm(0x30, 1, NOW - 30, 'Coucou, tu me reçois en privé ?')]

for i in range(MANY):
    queue.append(chan_msg(i % 2, i % 3, NOW - 80000 + i * 600, 'Alice: message en attente n°%d' % (i + 1)))

pending_push = []
contacts_iter = None


def handle(f):
    global contacts_iter, region, ble
    c = f[0]
    log('cmd', c, f[1:].hex()[:40])
    if c == 22:                                   # DEVICE_QUERY
        p = bytes([13, 9, 175, 40]) + struct.pack('<I', 123456) + b'15-Dec-2026\0'
        p += b'ProMicro nRF52840'.ljust(40, b'\0') + b'v1.19.0'.ljust(20, b'\0')
        send(p)
    elif c == 1:                                  # APP_START
        p = bytes([5, 1, 22, 22]) + bytes(range(32)) + struct.pack('<ii', 0, 0) + bytes([0, 0, 0, 0])
        p += struct.pack('<II', 869618, 62500) + bytes([8, 8]) + b'Seb XL'
        send(p)
    elif c == 6:                                  # SET_DEVICE_TIME (len 6: from the GPS)
        t = struct.unpack('<I', f[1:5])[0]
        log('time set to', t, 'len', len(f), 'refused' if t < NOW + AHEAD else '')
        send(bytes([1, 6]) if t < NOW + AHEAD else bytes([0]))
    elif c == 5:                                  # GET_DEVICE_TIME
        send(bytes([9]) + struct.pack('<I', int(time.time() - T0) + NOW + AHEAD))
    elif c == 66:                                 # RUN_CLI_COMMAND
        cmd = f[1:].decode()
        if cmd == 'set ble on': ble = True
        if cmd == 'set ble off': ble = False
        reply = ('> on' if ble else '> off') if cmd in ('get ble', 'set ble on', 'set ble off') else 'Unknown command'
        log('cli', repr(cmd), '->', reply)
        send(bytes([29]) + reply.encode())
    elif c == 26:                                 # SEND_LOGIN
        pw = f[33:].decode()
        log('login to', f[1:7].hex(), 'password', repr(pw))
        send(bytes([6, 0]) + f[1:5] + struct.pack('<I', 1200))
        ok = pw == 'jardin' if f[1] == 0x70 else True
        pending_push.append(('bin', time.time() + 1.0, bytes([0x85 if ok else 0x86, 0]) + f[1:7]
                             + (struct.pack('<I', NOW) + bytes([1, 0]) if ok else b'')))
    elif c == 27:                                 # SEND_STATUS_REQ
        log('status of', f[1:7].hex())
        send(bytes([6, 0]) + f[1:5] + struct.pack('<I', 1200))
        st = struct.pack('<HHhhIIIIIIIIHhHHII', 4087, 0, -112, -87, 18342, 9411, 2730, 5 * 86400 + 7 * 3600,
                         6120, 3291, 13980, 4362, 0, 30, 12, 392, 9140, 3)
        pending_push.append(('bin', time.time() + 1.0, bytes([0x87, 0]) + f[1:7] + st))
    elif c == 39:                                 # SEND_TELEMETRY_REQ
        log('telemetry of', f[4:10].hex())
        send(bytes([6, 0]) + f[4:8] + struct.pack('<I', 1200))
        lpp = bytes([1, 116, 0x01, 0x9C, 1, 103, 0x00, 0xB9])
        if f[4] == 0x70:
            lpp += bytes([2, 104, 122, 2, 115, 0x27, 0x94, 3, 136, 0x06, 0xB2, 0x74, 0xFF, 0xEC, 0x78, 0x00, 0x09, 0xC4])
        pending_push.append(('bin', time.time() + 1.0, bytes([0x8B, 0]) + f[4:10] + lpp))
    elif c == 4:                                  # GET_CONTACTS
        send(bytes([2]) + struct.pack('<I', len(CONTACTS)))
        contacts_iter = list(CONTACTS)
    elif c == 31:                                 # GET_CHANNEL
        i = f[1]
        if i >= 40:
            send(bytes([1, 2]))
        else:
            send(bytes([18, i]) + CHANNELS.get(i, '').encode().ljust(32, b'\0') + SECRET.get(i, bytes(16)))
    elif c == 10:                                 # SYNC_NEXT_MESSAGE
        time.sleep(SLOW)
        send(queue.pop(0) if queue else bytes([10]))
    elif c == 32:                                 # SET_CHANNEL
        name = f[2:34].split(b'\0')[0].decode()
        log('channel', f[1], repr(name), 'secret', f[34:50].hex())
        if name:
            CHANNELS[f[1]] = name
            SECRET[f[1]] = f[34:50]
        else:
            CHANNELS.pop(f[1], None)
        send(bytes([0]))
    elif c == 54:                                 # SET_FLOOD_SCOPE_KEY
        log('scope', f[1:].hex())
        send(bytes([0]))
    elif c == 42:                                 # GET_ADVERT_PATH: the path its advert came along
        if f[2] == 0x60:
            send(bytes([22]) + struct.pack('<I', NOW - 200) + bytes([0x42, 0xA1, 0xA2, 0xB1, 0xB2]))
        else:
            send(bytes([1, 2]))
    elif c == 55:                                 # SEND_CONTROL_DATA: node discovery, two repeaters answer
        tag = f[3:7]
        log('node discover, filter', f[2], 'tag', tag.hex())
        send(bytes([0]))
        for k, k0 in enumerate((0x10, 0x70)):
            key = bytes((k0 + i) & 0xFF for i in range(32))
            pending_push.append(('bin', time.time() + 0.8 + k, bytes([0x8E, 24 - 8 * k, 0xA0, 0, 0x92, 20]) + tag + key))
    elif c == 9:                                  # ADD_UPDATE_CONTACT
        log('contact update', f[1:7].hex(), 'path_len', hex(f[35]), 'path', f[36:40].hex(), 'name', f[100:132].split(b'\0')[0])
        send(bytes([0]))
    elif c == 57:                                 # SEND_ANON_REQ: regions of a repeater
        log('anon req to', f[1:7].hex(), 'data', f[33:].hex())
        tag = struct.pack('<I', 0x11223300 + f[1])
        send(bytes([6, 0]) + tag + struct.pack('<I', 1500))
        pending_push.append(('bin', time.time() + 2.5,          # answers come after the next request
                             bytes([0x8C, 0]) + tag + struct.pack('<I', NOW)
                             + (b'landes,fr,pays-basque,' if f[1] == 0x10 else b'landes,gironde,')))
    elif c == 20:                                 # GET_BATT_AND_STORAGE
        send(bytes([12]) + struct.pack('<HII', 3987, 100, 1000))
    elif c == 3:                                  # SEND_CHANNEL_TXT_MSG
        log('channel', f[2], 'text', f[7:].decode())
        send(bytes([0]))
        queue.append(chan_msg(f[2], 1, NOW + 5, 'Alice: Bien reçu le TomTom !'))
        ts = struct.unpack('<I', f[3:7])[0]
        for k, h in enumerate((1, 2, 2)):          # three repeaters send it again (2-byte path hashes)
            pending_push.append(('rep', time.time() + 0.6 + 0.5 * k,
                                 bytes([0x88, 28, 0xA6]) + repeat_of(f[2], ts, 'Seb XL', f[7:].decode(), h)))
        pending_push.append(time.time() + 1.0)
    elif c == 2:                                  # SEND_TXT_MSG
        text = f[13:].decode()
        log('dm to', f[7:13].hex(), 'attempt', f[2], 'text', text)
        ack = 0xA1B2C3D4 if 'perdu' not in text else 0x0BAD0BAD
        send(bytes([6, 1 if f[2] >= 2 else 0]) + struct.pack('<II', ack, 2000))
        if 'perdu' not in text:                   # this one never gets its ACK
            pending_push.append(('ack', time.time() + 0.8))
    elif c == 13:                                 # RESET_PATH
        log('reset path', f[1:7].hex())
        send(bytes([0]))
    elif c == 7:
        send(bytes([0]))
    elif c == 64:                                 # GET_DEFAULT_FLOOD_SCOPE
        send(bytes([28]) + region.encode().ljust(31, b'\0') + bytes(16) if region else bytes([28]))
    elif c == 63:                                 # SET_DEFAULT_FLOOD_SCOPE
        region = f[1:32].split(b'\0')[0].decode() if len(f) >= 48 else ''
        log('region', repr(region), 'key', f[32:48].hex())
        send(bytes([0]))
    else:
        send(bytes([1, 1]))


buf = b''
T0 = time.time()
LOST = float(sys.argv[sys.argv.index('--lost') + 1]) if '--lost' in sys.argv else 0
t_lost = time.time() + LOST if LOST else 0
t_end = time.time() + (float(sys.argv[sys.argv.index('--run') + 1]) if '--run' in sys.argv else 60)
pending_push.append(time.time() + 2.0)        # a message arrives while the app runs
while time.time() < t_end:
    r, _, _ = select.select([M], [], [], 0.02)
    if r:
        try:
            buf += os.read(M, 512)
        except OSError:
            break
    while True:
        i = buf.find(b'<')
        if i < 0 or len(buf) < i + 3:
            break
        n = struct.unpack('<H', buf[i + 1:i + 3])[0]
        if len(buf) < i + 3 + n:
            break
        handle(buf[i + 3:i + 3 + n])
        buf = buf[i + 3 + n:]
    if contacts_iter is not None:                 # one contact per loop, like the radio
        if contacts_iter:
            send(contact(3, *contacts_iter.pop(0)))
        else:
            send(bytes([4]) + struct.pack('<I', NOW))
            contacts_iter = None
    if t_lost and time.time() > t_lost:
        t_lost = 0
        for i in range(3):
            queue.append(chan_msg(0, 1, NOW + 10 + i, 'Dave: reçu pendant la veille n°%d' % (i + 1)))
        log('3 messages queued silently (no MSG_WAITING push)')
    for p in list(pending_push):
        if isinstance(p, tuple) and p[0] in ('rep', 'bin'):
            if time.time() > p[1]:
                send(p[2])
                pending_push.remove(p)
        elif isinstance(p, tuple):
            if time.time() > p[1]:
                send(bytes([0x82]) + struct.pack('<II', 0xA1B2C3D4, 812))
                pending_push.remove(p)
        elif time.time() > p:
            send(scoped(0, NOW + 2, 'Carole', 'Nouveau message en direct 📡', 'landes'))
            queue.append(chan_msg(0, 1, NOW + 2, 'Carole: Nouveau message en direct 📡'))
            send(bytes([0x83]))
            pending_push.remove(p)
os.unlink('/tmp/mc-sim-dev')
