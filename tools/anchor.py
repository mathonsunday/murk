"""Encode with AV1, decode the file, score the decoded pixels. murk is scored by the same function.
`python3 tools/anchor.py dev|used` makes the AV1 scores that run.py compares with."""
import json
import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np

from clips import DEV, FFMPEG, FRAME_SIZE, FRAMES, HEIGHT, USED, WIDTH, WORK

QUALITY = [24, 32, 40, 48, 56]
# name: (ffmpeg arguments, pixel format)
CODECS = {
    'svt8': (['-c:v', 'libsvtav1', '-preset', '2', '-svtav1-params', 'tune=1:keyint=-1:lp=2'],
             'yuv420p'),
    'aom10': (['-c:v', 'libaom-av1', '-cpu-used', '2', '-b:v', '0', '-lag-in-frames', '48',
               '-g', '9999', '-threads', '2', '-tune', 'psnr'], 'yuv420p10le'),
}


def planes(data):
    a = np.frombuffer(data, np.uint8).reshape(FRAMES, FRAME_SIZE)
    y = WIDTH * HEIGHT
    return a[:, :y], a[:, y:y + y // 4], a[:, y + y // 4:]


def psnr(ref, dec):
    """PSNR of each plane, taken per frame and then averaged in dB."""
    out = []
    for p, q in zip(planes(open(ref, 'rb').read()), planes(open(dec, 'rb').read())):
        error = [max(np.mean((p[i].astype(np.int32) - q[i])**2), 1e-4) for i in range(FRAMES)]
        out.append(float(np.mean(10 * np.log10(65025 / np.array(error)))))
    return out


def ssim(ref, dec):
    raw = ['-f', 'rawvideo', '-pix_fmt', 'yuv420p', '-s', f'{WIDTH}x{HEIGHT}']
    log = subprocess.run([FFMPEG, '-hide_banner', *raw, '-i', dec, *raw, '-i', ref,
                          '-lavfi', 'ssim', '-f', 'null', '-'], capture_output=True, text=True).stderr
    return float(log.split('SSIM Y:')[1].split()[0])


def score(ref, dec, size):
    y, u, v = psnr(ref, dec)
    return dict(bytes=size, y=y, u=u, v=v, yuv=(6 * y + u + v) / 8, ssim=ssim(ref, dec))


def run(job):
    codec, clip, q = job
    args, fmt = CODECS[codec]
    ref = f'{WORK}/{clip}.yuv'
    file = f'{WORK}/{codec}_{clip}_{q}.obu'
    dec = file + '.yuv'
    t0 = time.time()
    subprocess.run([FFMPEG, '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'yuv420p',
                    '-s', f'{WIDTH}x{HEIGHT}', '-r', '30', '-i', ref, '-pix_fmt', fmt, *args,
                    '-crf', str(q), file], check=True, stderr=subprocess.DEVNULL)
    seconds = time.time() - t0
    # Decode in the codec's own bit depth and round to 8 bits here: ffmpeg's conversion adds dither,
    # which lowers the score of a 10-bit codec.
    subprocess.run([FFMPEG, '-v', 'error', '-y', '-threads', '2', '-i', file, '-pix_fmt', fmt,
                    '-f', 'rawvideo', dec], check=True)
    if '10' in fmt:
        a = np.fromfile(dec, np.uint16)
        np.clip((a + 2) >> 2, 0, 255).astype(np.uint8).tofile(dec)
    s = score(ref, dec, os.path.getsize(file))
    os.remove(dec)
    return dict(codec=codec, clip=clip, q=q, sec=round(seconds, 1), **s)


if __name__ == '__main__':
    clips = {'dev': DEV, 'used': USED}[sys.argv[1]]
    with ThreadPoolExecutor(5) as ex:
        scores = list(ex.map(run, [(c, n, q) for c in CODECS for n in clips for q in QUALITY]))
    os.makedirs(WORK + '/results', exist_ok=True)
    json.dump(scores, open(f'{WORK}/results/av1_{sys.argv[1]}.json', 'w'), indent=0)
