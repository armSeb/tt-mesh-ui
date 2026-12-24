#!/usr/bin/env python3
"""mkchat.py - turns a small Llama / Qwen3 chat model (Hugging Face files) into assistant.dat (4-bit weights,
file format "TLM2" of app/llm/llm.c).

    pip install numpy "tokenizers<1"
    python3 -I tools/llm/mkchat.py Supra2.5-Pro-Instruct/ out/assistant.dat

The folder holds config.json, tokenizer.json and model.safetensors. The float model first answers a hundred
questions: this gives the range of its activations, and what each matrix works on. Weights
are 4 bits with a scale for every 32 of them, rounded one column after the other, the next ones making up for the
error on that text (GPTQ, https://arxiv.org/abs/2210.17323).

    --ctx 256       longest question + answer, in tokens (K and V take layers * dim * ctx * 2 bytes of RAM)
    --stats X.npy   keeps these texts, to start again without writing them
    --check T.npy   writes the logits of the float model for these tokens, with its weights and with the 4-bit ones
"""
import argparse, json, os, struct, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkstories import LOG2E, align, pack_norm

THING = ('the moon|a volcano|photosynthesis|gravity|the Roman Empire|a battery|electricity|the internet|a computer virus|an earthquake|'
         'democracy|inflation|a black hole|DNA|a vaccine|the ozone layer|a rainbow|jazz|chess|the Eiffel Tower|a solar panel|GPS|'
         'radio waves|an atom|the French Revolution|a tornado|Mars|coffee|yoga|a mortgage').split('|')
TASK = ('cook rice|sleep better|learn a language|save money|fix a flat tire|treat a cold|grow tomatoes|train a dog|make bread|'
        'prepare for an interview|stay motivated|clean a keyboard|start running|write a letter|calm down before an exam').split('|')
WHO = 'Marie Curie|Albert Einstein|Julius Caesar|Leonardo da Vinci|Cleopatra|Isaac Newton|Mozart|Charles Darwin|Nelson Mandela|Shakespeare'.split('|')
PLACE = 'Spain|Japan|Germany|Egypt|Canada|Brazil|India|Australia|Italy|Norway'.split('|')
QUESTIONS = (['What is %s?' % x for x in THING] + ['How do I %s?' % x for x in TASK] + ['Who was %s?' % x for x in WHO]
             + ['What is the capital of %s?' % x for x in PLACE[:5]] + ['Tell me about %s.' % x for x in PLACE[5:]]
             + ['Hello, who are you?', 'Tell me a joke.', 'Write a short poem about the sea.', 'What is 12 plus 30?', 'Thank you!',
                'Write a Python function that adds two numbers.', 'What should I visit in Rome?', 'Is it safe to eat raw eggs?',
                'Use this text to answer. Text: Anna moved to Lyon in 2019 and works as a baker. Question: Where does Anna live?',
                'Use this text to answer. Text: The bridge opened in 1932 and is 503 meters long. Question: How long is the bridge?'])


class Model:
    def __init__(self, d):
        c = self.c = json.load(open(d + '/config.json'))
        f = open(d + '/model.safetensors', 'rb')
        n = struct.unpack('<Q', f.read(8))[0]
        head = json.loads(f.read(n)); head.pop('__metadata__', 0); raw = f.read()

        def get(k):
            e = head[k]; b = raw[e['data_offsets'][0]:e['data_offsets'][1]]
            a = np.frombuffer(b, '<f4') if e['dtype'] == 'F32' else (np.frombuffer(b, '<u2').astype('<u4') << 16).view('<f4')
            assert e['dtype'] in ('F32', 'BF16')
            return a.reshape(e['shape']).astype('f4')
        self.dim, self.hid, self.nl = c['hidden_size'], c['intermediate_size'], c['num_hidden_layers']
        self.nh, self.voc = c['num_attention_heads'], c['vocab_size']
        self.hs = self.dim // self.nh
        assert c['num_key_value_heads'] == self.nh and (c.get('head_dim') or self.hs) == self.hs and c['tie_word_embeddings']
        assert self.dim % 32 == 0 and self.hid % 32 == 0
        self.theta = c.get('rope_theta') or c['rope_parameters']['rope_theta']
        # these files rotate (i, i + hs/2) pairs: put them side by side, as llm.c wants them
        swap = np.stack([np.arange(self.hs // 2), np.arange(self.hs // 2) + self.hs // 2], 1).ravel()
        rows = (np.arange(self.nh)[:, None] * self.hs + swap[None]).ravel()
        self.emb, self.norm, self.L = get('model.embed_tokens.weight'), get('model.norm.weight'), []
        for l in range(self.nl):
            p = 'model.layers.%d.' % l; a = p + 'self_attn.'; m = p + 'mlp.'
            y = dict(an=get(p + 'input_layernorm.weight'), fn=get(p + 'post_attention_layernorm.weight'),
                     q=get(a + 'q_proj.weight')[rows], k=get(a + 'k_proj.weight')[rows], v=get(a + 'v_proj.weight'),
                     o=get(a + 'o_proj.weight'), w1=get(m + 'gate_proj.weight'), w2=get(m + 'down_proj.weight'), w3=get(m + 'up_proj.weight'))
            if a + 'q_norm.weight' in head:
                y['qn'], y['kn'] = get(a + 'q_norm.weight')[swap], get(a + 'k_norm.weight')[swap]
            self.L.append(y)
        self.kmax, self.vmax, self.rmax = np.zeros(self.nl), np.zeros(self.nl), 0.0

    def rope(self, pos):
        a = np.asarray(pos)[:, None] / self.theta ** (np.arange(0, self.hs, 2) / self.hs)
        return np.cos(a), np.sin(a)

    def generate(self, prompts, n, rng):
        """texts [prompts, n]: the prompts carried on by the model, tokens drawn at temperature 0.7"""
        hs, nh, batch = self.hs, self.nh, len(prompts); t = np.zeros((batch, n), int)
        for i, p in enumerate(prompts):
            t[i, :len(p)] = p
        size = np.array([len(p) for p in prompts])
        K = np.zeros((self.nl, batch, nh, n, hs), 'f4'); V = np.zeros_like(K)
        for pos in range(n - 1):
            x = self.emb[t[:, pos]]; C, S = (a[0].astype('f4') for a in self.rope([pos]))
            for l, y in enumerate(self.L):
                h = self.rms(x, y['an']); q, k, v = ((h @ y[i].T).reshape(batch, nh, hs) for i in 'qkv')
                if 'qn' in y:
                    q, k = self.rms(q, y['qn']), self.rms(k, y['kn'])
                for a in (q, k):
                    u, w = a[..., 0::2] * C - a[..., 1::2] * S, a[..., 0::2] * S + a[..., 1::2] * C
                    a[..., 0::2], a[..., 1::2] = u, w
                K[l][:, :, pos], V[l][:, :, pos] = k, v
                s = (K[l][:, :, :pos + 1] @ q[..., None])[..., 0] / np.sqrt(hs)
                s = np.exp(s - s.max(-1, keepdims=True)); s /= s.sum(-1, keepdims=True)
                x = x + (s[:, :, None] @ V[l][:, :, :pos + 1])[:, :, 0].reshape(batch, -1) @ y['o'].T
                h = self.rms(x, y['fn']); z = np.clip(h @ y['w1'].T, -60, None)
                x = x + (z / (1 + np.exp(-z)) * (h @ y['w3'].T)) @ y['w2'].T
            i = np.nonzero(size <= pos + 1)[0]
            if len(i):
                p = self.rms(x[i], self.norm) @ self.emb.T / 0.7
                p = np.exp(p - p.max(-1, keepdims=True)).cumsum(-1)
                t[i, pos + 1] = np.minimum((p < rng.random((len(i), 1)) * p[:, -1:]).sum(-1), self.voc - 1)
        return t

    def rms(self, x, g):
        return x * g / np.sqrt((x * x).mean(-1, keepdims=True) + self.c['rms_norm_eps'])

    def note(self, key, x):
        if self.H is not None:
            self.H[key] = self.H.get(key, 0) + (x.T @ x).astype('f8')

    H = None

    def run(self, tok, p0, kv, every=False):
        rms = self.rms
        n = len(tok); C, S = (a[:, None].astype('f4') for a in self.rope(range(p0, p0 + n)))

        def rot(x):
            r = np.empty_like(x); r[..., 0::2] = x[..., 0::2] * C - x[..., 1::2] * S
            r[..., 1::2] = x[..., 0::2] * S + x[..., 1::2] * C
            return r
        x = self.emb[tok]
        for l, y in enumerate(self.L):
            h = rms(x, y['an']); self.note((l, 'a'), h)
            q, k, v = ((h @ y[i].T).reshape(n, self.nh, self.hs) for i in 'qkv')
            if 'qn' in y:
                q, k = rms(q, y['qn']), rms(k, y['kn'])
            q, k = rot(q), rot(k)
            self.kmax[l] = max(self.kmax[l], abs(k).max()); self.vmax[l] = max(self.vmax[l], abs(v).max())
            if l in kv:
                k, v = np.concatenate([kv[l][0], k]), np.concatenate([kv[l][1], v])
            kv[l] = k, v
            s = q.transpose(1, 0, 2) @ k.transpose(1, 2, 0) / np.sqrt(self.hs) + np.triu(np.full((n, len(k)), -1e9, 'f4'), p0 + 1)
            s = np.exp(s - s.max(-1, keepdims=True)); s /= s.sum(-1, keepdims=True)
            h = (s @ v.transpose(1, 0, 2)).transpose(1, 0, 2).reshape(n, -1); self.note((l, 'o'), h)
            x = x + h @ y['o'].T
            self.rmax = max(self.rmax, abs(x).max())
            h = rms(x, y['fn']); self.note((l, 'f'), h); z = np.clip(h @ y['w1'].T, -60, None)
            h = z / (1 + np.exp(-z)) * (h @ y['w3'].T); self.note((l, 'w2'), h)
            x = x + h @ y['w2'].T
            self.rmax = max(self.rmax, abs(x).max())
        h = rms(x if every else x[-1:], self.norm); self.note('head', h)
        return h @ self.emb.T


def best_scale(g):
    """g [rows, 32] -> the scale [rows, 1] of the 4-bit values -8..7 with the least square error (a few are tried)"""
    top = np.take_along_axis(g, abs(g).argmax(-1)[:, None], -1)
    top = np.where(top == 0, 1e-9, top)
    best, scale = np.full(top.shape, np.inf, 'f4'), top / -8
    for f in np.linspace(0.7, 1.1, 9):
        s = top / -8 * f
        err = ((np.clip(np.round(g / s), -8, 7) * s - g) ** 2).sum(-1, keepdims=True)
        scale = np.where(err < best, s, scale); best = np.minimum(best, err)
    return scale


def quant4(w, H):
    """-> q + 8, sc (signed bytes, one per 32 weights), step (one per row): weight = q * sc * step"""
    w = w.astype('f4').copy(); rows, cols = w.shape
    step = np.max([abs(best_scale(w[:, j:j + 32])) for j in range(0, cols, 32)], 0) * 1.15 / 127
    H = H + np.eye(cols) * np.trace(H) / cols * 0.02
    U = np.linalg.cholesky(np.linalg.inv(H)).T.astype('f4')                  # GPTQ's: inv(H) = U^T U
    q, sc = np.empty((rows, cols), 'u1'), np.empty((rows, cols // 32), 'i1')
    for j in range(0, cols, 32):
        b = w[:, j:j + 32]
        c = np.clip(np.round(best_scale(b) / step), -127, 127); c[c == 0] = 1
        sc[:, j // 32] = c[:, 0]; s = (c * step)[:, 0]
        E = np.empty_like(b)
        for i in range(32):
            v = np.clip(np.round(b[:, i] / s), -8, 7)
            q[:, j + i] = v + 8
            E[:, i] = (b[:, i] - v * s) / U[j + i, j + i]
            b[:, i + 1:] -= E[:, i:i + 1] * U[j + i, j + i + 1:j + 32]
        w[:, j + 32:] -= E @ U[j:j + 32, j + 32:]
    return q, sc, step[:, 0]


def unquant4(q, sc, step):
    return ((q.reshape(*sc.shape, 32).astype('f4') - 8) * (sc * step[:, None])[..., None]).reshape(q.shape).astype('f4')


def pack_mat4(w, H, out):
    q, sc, step = quant4(w, H)
    ws = int(np.floor(np.log2(65535 / step.max())))
    out += struct.pack('<4i', *w.shape, ws, 4) + np.round(step * 2.0 ** ws).astype('<i4').tobytes() + sc.tobytes()
    align(out)
    n = q.reshape(-1, 8)[:, [0, 2, 4, 6, 1, 3, 5, 7]]             # see llm_dot4
    out += (n[:, 0::2] | n[:, 1::2] << 4).tobytes(); align(out)
    return unquant4(q, sc, step)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('model'); ap.add_argument('out')
    ap.add_argument('--ctx', type=int, default=256); ap.add_argument('--stats'); ap.add_argument('--check')
    a = ap.parse_args()
    from tokenizers import Tokenizer
    m = Model(a.model); tk = Tokenizer.from_file(a.model + '/tokenizer.json')
    tj = json.load(open(a.model + '/tokenizer.json'))
    enc = lambda s: tk.encode(s, add_special_tokens=False).ids
    pre, post = enc('<|im_start|>user\n'), enc('<|im_end|>\n<|im_start|>assistant\n')
    eos = enc('<|im_end|>')[0]
    print(m.dim, m.hid, m.nl, m.nh, m.voc, 'template', pre, post)

    if a.stats and os.path.exists(a.stats):
        text = np.load(a.stats)
    else:
        text = m.generate([pre + enc(q) + post for q in QUESTIONS], 112, np.random.default_rng(1))
        if a.stats:
            np.save(a.stats, text)
    print(tk.decode(text[0].tolist(), skip_special_tokens=False)[:300], flush=True)
    m.H = {}
    for t in text.tolist():
        n = next((i for i in range(12, len(t)) if t[i] == eos and len(pre) + 12 < i), len(t))   # up to the end of the answer
        m.run(np.array(t[:n + 1]), 0, {}, True)
    print('%d texts' % len(text), flush=True)
    H, m.H = m.H, None

    # byte-level texts of the tokens
    keep = [*range(33, 127), *range(161, 173), *range(174, 256)]
    uni = {chr(b): b for b in keep}; uni.update({chr(256 + i): b for i, b in enumerate(b for b in range(256) if b not in keep)})
    vocab = tj['model']['vocab']; special = {t['id'] for t in tj['added_tokens'] if t['special']}
    tx = [b''] * m.voc
    for s, i in vocab.items():
        tx[i] = b'' if i in special else bytes(uni.get(c, 63) for c in s)
    mg = [x if isinstance(x, list) else x.split(' ') for x in tj['model']['merges']]
    merge0 = vocab[mg[0][0] + mg[0][1]]
    assert all(vocab[x + y] == merge0 + i for i, (x, y) in enumerate(mg)), 'tokens in the order of the merges expected'

    t2 = np.round(65536 * 2.0 ** (-np.arange(257) / 256)).astype('<i4')
    z = -8 + np.arange(513) / 32
    silu = np.round(4096 * z / (1 + np.exp(-z))).astype('<i4')
    rope = np.round(16384 * np.stack(m.rope(range(a.ctx)), -1)).astype('<i2')
    out = bytearray(160); off = []
    for t in (t2, silu, rope):
        align(out); off.append(len(out)); out += t.tobytes()
    align(out); off.append(len(out))
    out += np.cumsum([0] + [len(t) for t in tx]).astype('<u4').tobytes() + b''.join(tx)
    align(out); omg = len(out)
    out += np.array([[vocab[x], vocab[y]] for x, y in mg], '<u2').tobytes()
    align(out); off.append(len(out))

    if a.check:
        seq = np.load(a.check)
        np.save(a.check + '.float.npy', m.run(seq, 0, {}, True))
    lg = lambda lim, x: int(np.floor(np.log2(lim / (float(x) * 1.15))))
    rq = min(24, lg(2.0 ** 30, m.rmax))
    ks, vs = m.kmax.copy(), m.vmax.copy()
    m.emb = pack_mat4(m.emb, H['head'], out); pack_norm(m.norm, out)
    for l, y in enumerate(m.L):
        out += struct.pack('<2i', lg(7700, ks[l]), lg(127 * 64, vs[l])); align(out)
        pack_norm(y['an'], out)
        if 'qn' in y:
            pack_norm(y['qn'], out); pack_norm(y['kn'], out)
        for k in 'qkvo':
            y[k] = pack_mat4(y[k], H[l, 'o' if k == 'o' else 'a'], out)
        pack_norm(y['fn'], out)
        for k in ('w1', 'w2', 'w3'):
            y[k] = pack_mat4(y[k], H[l, 'w2' if k == 'w2' else 'f'], out)
    out[:160] = (struct.pack('<4s15i', b'TLM2', m.dim, m.hid, m.nl, m.nh, m.voc, a.ctx, rq, round(LOG2E / np.sqrt(m.hs) * 2 ** 30),
                             round(LOG2E * 2 ** 30), *off, len(out))
                 + struct.pack('<8i', 'qn' in m.L[0], 1, eos, omg, len(mg), merge0, len(pre), len(post))
                 + struct.pack('<16i', *(pre + post + [0] * 16)[:16]))
    assert len(pre + post) <= 16 and len(out) % 32 == 0
    open(a.out, 'wb').write(out)
    print('%s: %.1f MB, k max %s, v max %s, state max %.1f' % (a.out, len(out) / 1e6, ks.round(1), vs.round(1), m.rmax))
    if a.check:
        np.save(a.check + '.q4.npy', m.run(seq, 0, {}, True))


if __name__ == '__main__':
    main()
