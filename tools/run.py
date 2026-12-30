"""Development runs. Published results come only from release.py.

run.py NAME [dev|used] [-b builddir] [key=value ...]
Encodes, decodes with the separate decoder, requires an exact match, scores the decoded file and
compares with the AV1 scores from anchor.py. key=value sets an encoder setting, e.g. snow=0."""
import json
import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np

import bd
from anchor import score
from clips import DEV, FRAMES, HEIGHT, ROOT, USED, WIDTH, WORK

QUALITY = [16, 21, 26, 31, 36]


def one(job):
    build, name, clip, q, settings = job
    t = f'{WORK}/m_{name}_{clip}_{q}'
    ref = f'{WORK}/{clip}.yuv'
    t0 = time.time()
    subprocess.run([f'{build}/murkenc', ref, str(WIDTH), str(HEIGHT), str(FRAMES), str(q),
                    t + '.murk', t + '.rec', *settings], check=True)
    t1 = time.time()
    subprocess.run([f'{build}/murkdec', t + '.murk', t + '.yuv'], check=True)
    t2 = time.time()
    if open(t + '.rec', 'rb').read() != open(t + '.yuv', 'rb').read():
        raise RuntimeError(f'the decoder does not match the encoder: {clip} at {q}')
    s = score(ref, t + '.yuv', os.path.getsize(t + '.murk'))
    os.remove(t + '.rec')
    os.remove(t + '.yuv')
    return dict(codec=name, clip=clip, q=q, sec=round(t1 - t0, 1), dec=round(t2 - t1, 2), **s)


if __name__ == '__main__':
    args = sys.argv[1:]
    name, group, build, settings = args.pop(0), 'dev', 'build', []
    while args:
        a = args.pop(0)
        if a == '-b':
            build = args.pop(0)
        elif a in ('dev', 'used'):
            group = a
        elif '=' in a:
            settings.append(a)
        else:
            sys.exit(__doc__)
    build = os.path.join(ROOT, build)
    jobs = [(build, name, c, q, settings) for q in QUALITY for c in (DEV if group == 'dev' else USED)]
    with ThreadPoolExecutor(5) as ex:
        scores = list(ex.map(one, jobs))
    os.makedirs(WORK + '/results', exist_ok=True)
    json.dump(scores, open(f'{WORK}/results/{name}_{group}.json', 'w'), indent=0)
    av1 = f'{WORK}/results/av1_{group}.json'
    if os.path.exists(av1):
        for codec in ('aom10', 'svt8'):
            bd.show(json.load(open(av1)) + scores, codec, name)
    print('seconds per clip: encode %.0f, decode %.1f' %
          (np.mean([s['sec'] for s in scores]), np.mean([s['dec'] for s in scores])))
