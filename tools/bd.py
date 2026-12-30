"""Bjontegaard rate difference using monotone cubic (PCHIP) interpolation; negative means fewer bits."""
import numpy as np


def _pchip(x, y):
    h = np.diff(x)
    d = np.diff(y) / h
    m = np.zeros(len(x))
    for i in range(1, len(x) - 1):
        if d[i - 1] * d[i] > 0:
            a, b = (2 * h[i] + h[i - 1], h[i] + 2 * h[i - 1])
            m[i] = (a + b) / (a / d[i - 1] + b / d[i])
    def end(h0, h1, d0, d1):
        s = ((2 * h0 + h1) * d0 - h0 * d1) / (h0 + h1)
        return 0 if s * d0 <= 0 else 3 * d0 if d0 * d1 <= 0 and abs(s) > 3 * abs(d0) else s
    m[0] = end(h[0], h[1], d[0], d[1]) if len(x) > 2 else d[0]
    m[-1] = end(h[-1], h[-2], d[-1], d[-2]) if len(x) > 2 else d[0]
    def f(t):
        i = np.clip(np.searchsorted(x, t) - 1, 0, len(h) - 1)
        s = (t - x[i]) / h[i]
        return y[i] * (1 + 2 * s) * (1 - s) ** 2 + m[i] * h[i] * s * (1 - s) ** 2 + y[i + 1] * s * s * (3 - 2 * s) + m[i + 1] * h[i] * s * s * (s - 1)
    return f


def bd(ra, qa, rb, qb):
    def prep(r, q):
        o = np.argsort(q)
        return (np.array(q, float)[o], np.log(np.array(r, float))[o])
    xa, ya = prep(ra, qa)
    xb, yb = prep(rb, qb)
    lo, hi = (max(xa[0], xb[0]), min(xa[-1], xb[-1]))
    # Refuse comparisons over a small part of the reference's range: they describe a different quality level.
    if hi - lo < 0.7 * (xa[-1] - xa[0]):
        return float('nan')
    t = np.linspace(lo, hi, 2001)
    d = _pchip(xb, yb)(t) - _pchip(xa, ya)(t)
    return 100 * (np.exp(np.trapezoid(d, t) / (hi - lo)) - 1)


def table(R, base, codec, metrics=('y', 'yuv', 'ssim')):
    clips = list(dict.fromkeys((r['clip'] for r in R if r['codec'] == codec)))
    out = {}
    for c in clips:
        a = [r for r in R if r['codec'] == base and r['clip'] == c]
        b = [r for r in R if r['codec'] == codec and r['clip'] == c]
        g = lambda L, m: [-10 * np.log10(1 - r[m]) if m == 'ssim' else r[m] for r in L]
        out[c] = [
            bd([r['bytes'] for r in a], g(a, m), [r['bytes'] for r in b], g(b, m)) for m in metrics
        ]
    return out


def show(R, base, codec):
    t = table(R, base, codec)
    print(f'{codec} vs {base}   BD-rate%  Y  YUV  SSIM')
    for c, v in t.items():
        print(f'  {c:22s}' + ''.join((f'{x:8.1f}' for x in v)))
    print(f"  {'MEAN':22s}" + ''.join((f'{x:8.1f}' for x in np.mean(list(t.values()), 0))))


if __name__ == '__main__':
    # Known answers: identical curves give 0, 10% smaller files give -10, swapped gives +11.1
    r = [100, 200, 400, 800]
    q = [30, 33, 36, 39]
    assert abs(bd(r, q, r, q)) < 1e-09 and abs(bd(r, q, [x * 0.9 for x in r], q) + 10) < 1e-06 and (
        abs(bd([x * 0.9 for x in r], q, r, q) - 11.111) < 0.01
    )
    print('bd self-test ok')
