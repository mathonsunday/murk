"""Make demo/ocean.yuv, the synthetic clip behind the picture and video in the README: drifting specks around a glowing
jelly shape. Encode it with murk and use the decoder's "scene" and "specks" views to see the two parts."""
import sys, os
sys.path.insert(0, 'tools')
import numpy as np
w, h, n = (960, 512, 97)
r = np.random.default_rng(7)
k = 900
os.makedirs('demo', exist_ok=True)
p = np.stack([r.uniform(-150, w + 50, k), r.uniform(-90, h + 50, k)], 1)
v = r.normal(0, 0.25, (k, 2)) + [1.1, 0.6]
a = r.exponential(38, k) + 8
s = np.clip(r.lognormal(0.1, 0.45, k), 0.6, 4)
wob = r.uniform(0, 6.28, (k, 2))
yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
f = open('demo/ocean.yuv', 'wb')
for t in range(n):
    cx, cy = (w * 0.5 + 30 * np.sin(t / 30), h * 0.47 - t * 0.35)
    pul = 1 + 0.08 * np.sin(t / 7)
    dx, dy = ((xx - cx) / (130 * pul), (yy - cy) / (95 / pul))
    bell = np.clip(1 - dx ** 2 - dy ** 2, 0, 1) * (dy < 0.35)
    ribs = 0.5 + 0.5 * np.cos(10 * np.arctan2(dx, 1.2 - dy))
    Y = 26 + 14 * np.exp(
        -((xx - w * 0.3) ** 2 + (yy + 80) ** 2) / 300000.0
    ) + 95 * bell ** 0.6 * (0.55 + 0.45 * ribs)
    for i in range(9):
        tx = cx + (i - 4) * 22 * pul + 10 * np.sin(yy / 28 + i + t / 9)
        Y += 38 * np.exp(-((xx - tx) / 2.6) ** 2) * np.clip((yy - cy - 25) / 40, 0, 1) * np.clip(
            (cy + 230 - yy) / 160, 0, 1
        )
    U = np.full((h // 2, w // 2), 142.0) - 10 * bell[::2, ::2]
    V = np.full((h // 2, w // 2), 112.0) + 26 * bell[::2, ::2]
    for i in range(k):
        x, y = p[i] + v[i] * t + 0.8 * np.sin(t / 11 + wob[i])
        X, Q = (int(x), int(y))
        R = int(3 * s[i]) + 2
        if X < R or Q < R or X >= w - R or (Q >= h - R):
            continue
        g = np.mgrid[Q - R:Q + R + 1, X - R:X + R + 1]
        Y[Q - R:Q + R + 1, X - R:X + R + 1] += a[i] * np.exp(
            -((g[1] - x) ** 2 + (g[0] - y) ** 2) / 2 / s[i] ** 2
        )
    Y += r.normal(0, 0.6, Y.shape)
    for c in (Y, U, V):
        f.write(np.clip(c + 0.5, 0, 255).astype(np.uint8).tobytes())


f.close()
