#!/usr/bin/env python3
"""Take every screenshot of the documentation again, in English and French.

    make ttui && python3 tools/screenshots.py [--only NAME,NAME] [--lang en|fr]

Writes docs/images/<lang>/<name>.png, drawn by the simulator (qemu-arm), so that they always show
the real interface. Needs qemu-user, pillow, cryptography (fake radio) and, in /mnt/sdcard:

    music/demo.xm                      python3 tools/make_demo_xm.py /mnt/sdcard/music/demo.xm
    tt-mesh-ui/maps/<any>.ttm          the pictures of the docs use Mayotte
    tt-mesh-ui/stories.dat, assistant.dat, tuxracer.dat

A picture whose file is missing is skipped. The simulator may write in /mnt/sdcard/tt-mesh-ui
(settings, messages of the fake radio): use a folder made for this, not a real card.
"""
import argparse, glob, os, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UI = os.path.join(ROOT, 'build/app/tt-mesh-ui')
CARD = '/mnt/sdcard'
MUSIC = CARD + '/music/demo.xm'
MAPS = CARD + '/tt-mesh-ui/maps/*.ttm'
STORIES, ASSISTANT, TUX = (CARD + '/tt-mesh-ui/' + f for f in ('stories.dat', 'assistant.dat', 'tuxracer.dat'))
MAP_AT = '-12.82,45.15'                       # fake nodes around this point (inside the map)
GPS_AT = '1250.1000,S,04506.9000,E'           # ddmm.mmmm: the TomTom's position on the map pictures
XL, ONE = (480, 272), (320, 240)

# LONG: more running time; MAP: GPS position inside the map; RADIO: the same with the fake radio
SIM, LONG, MAP, RADIO, ETR, DEMO = range(6)
# name: (kind, screen, arguments, file needed)
SHOTS = {
    'desktop': (SIM, XL, ['0', MUSIC], MUSIC), 'apps': (SIM, XL, ['1'], None),
    'quick-settings': (SIM, XL, ['8'], None), 'power': (SIM, XL, ['9'], None),
    'gps': (SIM, XL, ['2'], None), 'satellites': (SIM, XL, ['3'], None),
    'music-spectrum': (SIM, XL, ['4', MUSIC, '0'], MUSIC), 'music-tracker': (SIM, XL, ['4', MUSIC, '1'], MUSIC),
    'energy': (SIM, XL, ['5'], None),
    'settings': (SIM, XL, ['6'], None), 'clock': (SIM, XL, ['13'], None),
    'calibration': (SIM, XL, ['15'], None), 'language': (SIM, XL, ['41'], None), 'sleep': (SIM, XL, ['64'], None),
    'map': (MAP, XL, ['14'], MAPS), 'map-nodes': (RADIO, XL, ['52'], MAPS),
    'mesh-chats': (SIM, XL, ['16'], None), 'mesh-contacts': (SIM, XL, ['17'], None),
    'mesh-repeaters': (SIM, XL, ['39'], None), 'mesh-chat': (SIM, XL, ['19'], None),
    'mesh-keyboard': (SIM, XL, ['20'], None), 'mesh-accents': (SIM, XL, ['27'], None),
    'mesh-emoji': (SIM, XL, ['35'], None), 'mesh-quick': (SIM, XL, ['29'], None),
    'mesh-node': (SIM, XL, ['24'], None), 'mesh-telemetry': (SIM, XL, ['43'], None),
    'mesh-radio': (SIM, XL, ['23'], None), 'mesh-regions': (SIM, XL, ['26'], None),
    'mesh-unread': (SIM, XL, ['32'], None), 'mesh-search': (SIM, XL, ['38'], None),
    'stories': (SIM, XL, ['57'], None), 'story': (LONG, XL, ['58'], STORIES),
    'assistant': (SIM, XL, ['60'], None), 'answer': (LONG, XL, ['61'], ASSISTANT),
    'tux-menu': (ETR, XL, ['-3'], TUX), 'tux-race': (ETR, XL, ['9000', '0'], None),
    'tux-daggers': (ETR, XL, ['12000', '4'], TUX), 'tux-river': (ETR, XL, ['12000', '3'], TUX),
    'demo-1': (DEMO, XL, ['36000'], None), 'demo-2': (DEMO, XL, ['75000'], None),
    'demo-3': (DEMO, XL, ['100000'], None), 'demo-4': (DEMO, XL, ['145000'], None),
    'demo-5': (DEMO, XL, ['175000'], None), 'demo-6': (DEMO, XL, ['270000'], None),
    'one-desktop': (SIM, ONE, ['0'], None), 'one-apps': (SIM, ONE, ['1'], None),
    'one-map': (MAP, ONE, ['14'], MAPS),
}
SAME = {'demo-1', 'demo-2', 'demo-3', 'demo-5', 'demo-6'}      # no text: English folder only


def frame(raw, w, h, out):
    """RGB565 -> twice as large (sharp on any screen), in a dark rounded frame"""
    im = Image.frombytes('RGB', (w, h), Image.frombytes('RGB', (w, h), raw, 'raw', 'BGR;16').tobytes())
    im = im.resize((2 * w, 2 * h), Image.NEAREST)
    b = 14
    size = (2 * w + 2 * b, 2 * h + 2 * b)
    mask = Image.new('L', (size[0] * 4, size[1] * 4), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, size[0] * 4 - 1, size[1] * 4 - 1), 4 * 26, fill=255)
    f = Image.new('RGB', size, (52, 58, 70))
    f.paste(im, (b, b))
    f.putalpha(mask.resize(size, Image.LANCZOS))
    f.save(out, optimize=True)


def shoot(name, lang, tmp):
    kind, (w, h), args, need = SHOTS[name]
    if need and not glob.glob(need):
        return print('skipped %s: no %s' % (name, need))
    raw = os.path.join(tmp, name + lang)
    with open(raw, 'wb') as f:
        f.write(bytes(w * h * 2))
    opt = {ETR: '--etr-shot', DEMO: '--demo-shot'}.get(kind, '--sim')
    subprocess.run(['qemu-arm', UI, '--lang', lang, opt, raw] + args, stderr=subprocess.DEVNULL, timeout=120)
    out = os.path.join(ROOT, 'docs/images', lang, name + '.png')
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(raw, 'rb') as f:
        frame(f.read(w * h * 2), w, h, out)
    print(lang, name)


def nmea():
    out = ''
    for s in ('GPGGA,093512.000,%s,1,07,1.1,62.4,M,49.6,M,,0000' % GPS_AT,
              'GPGSA,A,3,02,05,12,13,15,18,25,,,,,,1.9,1.1,1.5',
              'GPRMC,093512.000,A,%s,12.25,142.4,151226,,,A' % GPS_AT):
        c = 0
        for ch in s:
            c ^= ord(ch)
        out += '$%s*%02X\r\n' % (s, c)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--only')
    ap.add_argument('--lang')
    a = ap.parse_args()
    names = a.only.split(',') if a.only else list(SHOTS)
    langs = [a.lang] if a.lang else ['en', 'fr']
    for f in ('/tmp/mc-sim-dev', '/tmp/mc-sim-ms', '/tmp/mc-sim-nmea'):          # the simulator looks at these
        if os.path.exists(f):
            sys.exit(f + ' exists: stop tools/fake_radio.py first')
    jobs = [(n, l) for n in names for l in langs if l == 'en' or n not in SAME]
    with tempfile.TemporaryDirectory() as tmp:
        def batch(kinds, files):
            for f, text in files.items():
                with open(f, 'w') as o:
                    o.write(text)
            try:
                with ThreadPoolExecutor(3 * os.cpu_count()) as ex:
                    for r in [ex.submit(shoot, n, l, tmp) for n, l in jobs if SHOTS[n][0] in kinds]:
                        r.result()
            finally:
                for f in files:
                    os.unlink(f)

        batch((SIM, ETR, DEMO), {})
        batch((LONG,), {'/tmp/mc-sim-ms': '18000'})
        position = {'/tmp/mc-sim-nmea': nmea()}
        batch((MAP,), position)
        for n, l in list(jobs):                              # one fake radio at a time
            if SHOTS[n][0] != RADIO:
                continue
            jobs[:] = [(n, l)]
            radio = subprocess.Popen([sys.executable, os.path.join(ROOT, 'tools/fake_radio.py'), '--map', MAP_AT]
                                     + (['--en'] if l == 'en' else []), stderr=subprocess.DEVNULL)
            try:
                while not os.path.exists('/tmp/mc-sim-dev') and radio.poll() is None:
                    time.sleep(0.1)
                batch((RADIO,), {**position, '/tmp/mc-sim-ms': '7000'})
            finally:
                radio.kill()
                radio.wait()
                if os.path.exists('/tmp/mc-sim-dev'):
                    os.unlink('/tmp/mc-sim-dev')


main()
