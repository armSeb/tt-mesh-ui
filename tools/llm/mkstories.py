#!/usr/bin/env python3
"""mkstories.py - turns a TinyStories checkpoint of llama2.c into stories.dat (see app/llm/llm.c).

    python3 -I tools/llm/mkstories.py stories15M.bin tokenizer.bin out/stories.dat

The model writes stories on the PC (floats, numpy) first: this gives the range of every activation, and
which of the 32000 Llama tokens it really uses. The others are dropped: the last step compares the state
with every token, and was 60 % of the work. Weights become bytes with one scale per row.

    --keep 0.9995   share of the probability the kept tokens must cover
    --batch 64      number of calibration stories (all of --ctx tokens)
    --stats X.npz   keeps the statistics, to start again without the calibration
"""
import argparse, os, struct
import numpy as np

ap = argparse.ArgumentParser()
ap.add_argument('model'); ap.add_argument('tokenizer'); ap.add_argument('out')
ap.add_argument('--keep', type=float, default=0.9995)
ap.add_argument('--batch', type=int, default=64)
ap.add_argument('--rounds', type=int, default=4)
ap.add_argument('--stats')
ap.add_argument('--check', help='npy of token numbers of the new file: writes the float logits to CHECK.logits.npy')

LOG2E = 1.4426950408889634


def read_model(path):
    raw = open(path, 'rb').read()
    dim, hid, nl, nh, nkv, voc, ctx = struct.unpack('<7i', raw[:28])
    assert voc > 0 and nh == nkv, 'shared classifier and as many K/V heads as heads expected'
    f = np.frombuffer(raw, '<f4', offset=28)
    o = 0

    def take(*sh):
        nonlocal o
        n = int(np.prod(sh)); a = f[o:o + n].reshape(sh); o += n
        return a
    m = dict(dim=dim, hid=hid, nl=nl, nh=nh, voc=voc, ctx=ctx)
    m['emb'] = take(voc, dim)
    m['an'] = take(nl, dim)
    for k in 'qkvo':
        m[k] = take(nl, dim, dim)
    m['fn'] = take(nl, dim)
    m['w1'] = take(nl, hid, dim); m['w2'] = take(nl, dim, hid); m['w3'] = take(nl, hid, dim)
    m['norm'] = take(dim)
    return m


def read_tokens(path, n):
    raw = open(path, 'rb').read()
    o, out = 4, []
    for i in range(n):
        _, l = struct.unpack_from('<fi', raw, o); o += 8
        t = raw[o:o + l]; o += l
        if len(t) == 6 and t.startswith(b'<0x'):
            t = bytes([int(t[3:5], 16)])
        out.append(t if i > 2 else b'')
    return out


def rope_table(m):
    hs = m['dim'] // m['nh']
    fr = 1.0 / 10000 ** (np.arange(0, hs, 2) / hs)
    a = np.arange(m['ctx'])[:, None] * fr[None]
    return np.cos(a), np.sin(a)


class Float:
    """the float model, a batch of texts at once"""
    def __init__(self, m, batch):
        self.m, self.b = m, batch
        self.cos, self.sin = (x.astype('f4') for x in rope_table(m))
        hs = m['dim'] // m['nh']
        self.K = np.zeros((m['nl'], batch, m['nh'], m['ctx'], hs), 'f4')
        self.V = np.zeros_like(self.K)
        self.kmax = np.zeros(m['nl']); self.vmax = np.zeros(m['nl']); self.rmax = 0.0

    def rot(self, x, pos):
        r = np.empty_like(x); c, s = self.cos[pos], self.sin[pos]
        r[..., 0::2] = x[..., 0::2] * c - x[..., 1::2] * s
        r[..., 1::2] = x[..., 0::2] * s + x[..., 1::2] * c
        return r

    def step(self, tok, pos):
        m = self.m; nh = m['nh']; hs = m['dim'] // nh; b = self.b
        rms = lambda x, g: x * g / np.sqrt((x * x).mean(-1, keepdims=True) + 1e-5)
        x = m['emb'][tok]
        for l in range(m['nl']):
            h = rms(x, m['an'][l])
            q, k, v = ((h @ m[n][l].T).reshape(b, nh, hs) for n in 'qkv')
            q, k = self.rot(q, pos), self.rot(k, pos)
            self.kmax[l] = max(self.kmax[l], abs(k).max()); self.vmax[l] = max(self.vmax[l], abs(v).max())
            self.K[l][:, :, pos] = k; self.V[l][:, :, pos] = v
            s = np.matmul(self.K[l][:, :, :pos + 1], q[..., None])[..., 0] / np.sqrt(hs)
            s = np.exp(s - s.max(-1, keepdims=True)); s /= s.sum(-1, keepdims=True)
            o = np.matmul(s[:, :, None], self.V[l][:, :, :pos + 1])[:, :, 0].reshape(b, -1)
            x = x + o @ m['o'][l].T
            self.rmax = max(self.rmax, abs(x).max())
            h = rms(x, m['fn'][l])
            z = np.clip(h @ m['w1'][l].T, -60, None)
            x = x + (z / (1 + np.exp(-z)) * (h @ m['w3'][l].T)) @ m['w2'][l].T
            self.rmax = max(self.rmax, abs(x).max())
        return rms(x, m['norm']) @ m['emb'].T


def calibrate(m, batch, rounds):
    rng = np.random.default_rng(1)
    mass = np.zeros(m['voc'])
    st = None
    for r in range(rounds):
        f = Float(m, batch)
        if st is not None:
            f.kmax, f.vmax, f.rmax = st
        tok = np.ones(batch, int); live = np.ones(batch, bool)
        for pos in range(m['ctx'] - 1):
            lg = f.step(tok, pos)
            p = np.exp(lg - lg.max(-1, keepdims=True)); p /= p.sum(-1, keepdims=True)
            mass += p[live].sum(0)
            c = p.cumsum(-1)
            tok = np.minimum((c < rng.random((batch, 1)) * c[:, -1:]).sum(-1), m['voc'] - 1)
            tok[tok < 3] = 1                       # end of a story: another one starts
        st = f.kmax, f.vmax, f.rmax
        print('calibration %d/%d' % (r + 1, rounds), flush=True)
    return dict(mass=mass, kmax=st[0], vmax=st[1], rmax=st[2])


def pack_mat(w, out):
    rows, cols = w.shape
    s = np.maximum(abs(w).max(1), 1e-9) / 127
    ws = int(np.floor(np.log2(65535 / s.max())))
    mul = np.round(s * 2.0 ** ws).astype('<i4')
    q = np.clip(np.round(w / s[:, None]), -127, 127).astype(int) + 128
    pc = (cols + 31) & ~31
    full = np.full((rows, pc), 128, 'u1'); full[:, :cols] = q
    full = full.reshape(rows, -1, 4)[:, :, [0, 2, 1, 3]]          # order 0 2 1 3 (see dot8)
    out += struct.pack('<4i', rows, cols, ws, 0) + mul.tobytes()
    align(out); out += full.tobytes(); align(out)


def pack_norm(g, out):
    e = int(np.floor(np.log2(32767 / abs(g).max())))
    out += struct.pack('<i', e) + np.round(g * 2.0 ** e).astype('<i2').tobytes()
    align(out)


def align(out):
    out += bytes(-len(out) % 32)


def main():
    a = ap.parse_args()
    m = read_model(a.model)
    toks = read_tokens(a.tokenizer, m['voc'])
    print({k: v for k, v in m.items() if isinstance(v, int)})
    if a.stats and os.path.exists(a.stats):
        st = dict(np.load(a.stats))
    else:
        st = calibrate(m, a.batch, a.rounds)
        if a.stats:
            np.savez(a.stats, **st)

    order = np.argsort(-st['mass'])
    cum = np.cumsum(st['mass'][order]) / st['mass'].sum()
    keep = set(order[:int(np.searchsorted(cum, a.keep)) + 1].tolist()) | {0, 1, 2}
    keep |= {i for i, t in enumerate(toks) if i > 258 and len(t) == 1 and 32 <= t[0] < 127}   # to spell any word
    keep = sorted(keep)                            # BOS and EOS stay 1 and 2
    print('tokens kept: %d of %d' % (len(keep), m['voc']))

    hs = m['dim'] // m['nh']
    t2 = np.round(65536 * 2.0 ** (-np.arange(257) / 256)).astype('<i4')
    z = -8 + np.arange(513) / 32
    silu = np.round(4096 * z / (1 + np.exp(-z))).astype('<i4')
    c, s = rope_table(m)
    rope = np.round(16384 * np.stack([c, s], -1)).astype('<i2')
    out = bytearray(64); off = []
    for t in (t2, silu, rope):
        align(out); off.append(len(out)); out += t.tobytes()
    align(out); off.append(len(out))
    tx = [toks[i] for i in keep]
    out += np.cumsum([0] + [len(t) for t in tx]).astype('<u4').tobytes() + b''.join(tx)
    align(out); off.append(len(out))

    lg = lambda lim, x: int(np.floor(np.log2(lim / (float(x) * 1.4))))
    pack_mat(m['emb'][keep], out); pack_norm(m['norm'], out)
    for l in range(m['nl']):
        out += struct.pack('<2i', lg(7700, st['kmax'][l]), lg(16383, st['vmax'][l])); align(out)
        pack_norm(m['an'][l], out)
        for k in 'qkvo':
            pack_mat(m[k][l], out)
        pack_norm(m['fn'][l], out)
        for k in ('w1', 'w2', 'w3'):
            pack_mat(m[k][l], out)
    rq = min(24, lg(2.0 ** 30, st['rmax']))
    out[:64] = struct.pack('<4s15i', b'TLM1', m['dim'], m['hid'], m['nl'], m['nh'], len(keep), m['ctx'], rq,
                           round(LOG2E / np.sqrt(hs) * 2 ** 30), round(LOG2E * 2 ** 30), *off, len(out))
    open(a.out, 'wb').write(out)
    print('%s: %.1f MB, k max %s, v max %s, state max %.1f' % (a.out, len(out) / 1e6, st['kmax'].round(1), st['vmax'].round(1), st['rmax']))

    if a.check:
        seq = np.load(a.check); f = Float(m, 1); r = []
        for i, t in enumerate(seq):
            r.append(f.step(np.array([keep[t]]), i)[0][keep])
        np.save(a.check + '.logits.npy', np.array(r))



if __name__ == '__main__':
    main()
