"""Make the two small clips that tools/check.py encodes. Already run; the clips are in this folder.
seafloor: part of a NOAA Okeanos Explorer dive (public domain dedication, Commons "Ex1402-dive06 red animal").
specks:   synthetic round specks and streaks drifting over a dark gradient."""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
W, H = 320, 192


def crop(src, frames, x, y, w=960, h=512):
    size = w * h * 3 // 2
    out = b''
    for f in np.fromfile(src, np.uint8, size * frames).reshape(frames, size):
        luma = f[:w * h].reshape(h, w)
        chroma = f[w * h:].reshape(2, h // 2, w // 2)
        out += luma[y:y + H, x:x + W].tobytes()
        out += chroma[:, y // 2:(y + H) // 2, x // 2:(x + W) // 2].tobytes()
    return out


def specks(frames, count=260):
    r = np.random.default_rng(3)
    yy, xx = np.mgrid[0:H, 0:W]
    pos = np.stack([r.uniform(-10, W + 10, count), r.uniform(-10, H + 10, count)], 1)
    move = r.normal(0, 0.2, (count, 2)) + [1.3, 0.7]
    bright = r.exponential(40, count) + 25
    size = r.uniform(0.7, 1.8, count)
    streak = r.random(count) < 0.4
    out = b''
    for t in range(frames):
        luma = 24 + yy * 0.08 + r.normal(0, 0.8, (H, W))
        for i in range(count):
            dx, dy = xx - pos[i, 0] - move[i, 0] * t, yy - pos[i, 1] - move[i, 1] * t
            if streak[i]:
                dx = dx / 3
            luma += bright[i] * np.exp(-(dx ** 2 + dy ** 2) / 2 / size[i] ** 2)
        out += np.clip(luma + 0.5, 0, 255).astype(np.uint8).tobytes()
        out += bytes([140]) * (W * H // 4) + bytes([112]) * (W * H // 4)
    return out


if __name__ == '__main__':
    open(HERE + '/seafloor.yuv', 'wb').write(crop(sys.argv[1], 5, 320, 160))
    open(HERE + '/specks.yuv', 'wb').write(specks(9))
