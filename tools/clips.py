"""Footage: where the clips live, and how a downloaded video is cut to the test size.

DEV and USED are clips from finished rounds, which may be looked at and tuned on.
`python3 tools/clips.py` downloads and cuts all of them. Unseen test clips are handled by release.py.
Set FFMPEG_DIR if the ffmpeg to use is not the one on PATH."""
import hashlib
import json
import os
import subprocess

import numpy as np

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
WORK = ROOT + '/work'
FFMPEG_DIR = os.environ.get('FFMPEG_DIR', '')
FFMPEG = os.path.join(FFMPEG_DIR, 'ffmpeg')
FFPROBE = os.path.join(FFMPEG_DIR, 'ffprobe')
WIDTH, HEIGHT, FRAMES = 960, 512, 97
FRAME_SIZE = WIDTH * HEIGHT * 3 // 2


def used_clips():
    pool = {c['id'] for c in json.load(open(ROOT + '/release/pool.json'))}
    rounds = [json.loads(line) for line in open(ROOT + '/release/ledger.jsonl')]
    done = [e for e in rounds if e['event'] in ('result', 'abandoned')]
    return list(dict.fromkeys(c for e in done for c in e['clips'] if c in pool))


class NoShot(Exception):
    """The video cannot supply a clip, for a reason that has nothing to do with how any codec does."""


def cut_times(src):
    """Times where the picture changes abruptly, so that no clip contains an edit."""
    scan = "scale=480:-2,select='gt(scene,0.12)',showinfo"
    log = subprocess.run([FFMPEG, '-hide_banner', '-i', src, '-vf', scan, '-f', 'null', '-'],
                         capture_output=True, text=True).stderr
    return [float(l.split('pts_time:')[1].split()[0]) for l in log.splitlines() if 'pts_time:' in l]


def prep(name, src):
    """Cut the middle of the longest uncut shot to work/NAME.yuv."""
    out = f'{WORK}/{name}.yuv'
    os.makedirs(WORK, exist_ok=True)
    info = json.loads(subprocess.run(
        [FFPROBE, '-v', 'error', '-select_streams', 'v:0',
         '-show_entries', 'stream=r_frame_rate:format=duration', '-of', 'json', src],
        capture_output=True, text=True).stdout)
    rate = info['streams'][0]['r_frame_rate']
    a, b = map(int, rate.split('/'))
    fps = a / b
    edges = [0] + cut_times(src) + [float(info['format']['duration'])]
    start, end = max(zip(edges, edges[1:]), key=lambda t: t[1] - t[0])
    if end - start <= FRAMES / fps + 0.1:
        raise NoShot(f'no uncut shot of {FRAMES} frames')
    start = (start + end) / 2 - FRAMES / 2 / fps
    r = subprocess.run(
        [FFMPEG, '-v', 'error', '-y', '-ss', f'{start:.4f}', '-i', src, '-frames:v', str(FRAMES),
         '-vf', f'scale={WIDTH}:-2:flags=lanczos,crop={WIDTH}:{HEIGHT}',
         '-pix_fmt', 'yuv420p', '-f', 'rawvideo', out])
    if r.returncode or os.path.getsize(out) != FRAME_SIZE * FRAMES:
        raise NoShot('could not be cut to the test size')
    luma = np.fromfile(out, np.uint8).reshape(FRAMES, FRAME_SIZE)[::16, :WIDTH * HEIGHT].astype(int)
    if np.abs(np.diff(luma, axis=0)).mean() < 0.25:
        raise NoShot('a still picture')
    sha = hashlib.sha256(open(out, 'rb').read()).hexdigest()[:16]
    return dict(start=round(start, 3), fps=rate, yuv=sha)


USED = used_clips()
DEV = USED[:5]

if __name__ == '__main__':
    import release
    for clip in release.load('pool.json'):
        if clip['id'] in USED:
            print(clip['id'], prep(clip['id'], release.fetch(clip)))
