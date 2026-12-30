"""Check the codec on the two small clips in tests/.

check.py                  the decoder reproduces the encoder's picture exactly, and size and picture
                          are exactly the recorded ones, so no change goes unnoticed
check.py mutants          also: a memory-checked build decodes to the same picture, and every bug
                          planted on purpose is caught
check.py record [worse]   accept the current output as the new reference; 'worse' allows one that
                          compresses worse"""
import json
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import numpy as np

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
WORK = ROOT + '/work/check'
BUILD = os.path.join(ROOT, os.environ.get('MURK_BUILD', 'build'))
EXPECTED = ROOT + '/tests/expected.json'
WIDTH, HEIGHT = 320, 192
CASES = [('seafloor', 5, 22), ('specks', 9, 26)]  # clip, frames, quality number


def build(folder, edits=(), flags=''):
    shutil.rmtree(folder, ignore_errors=True)
    shutil.copytree(ROOT + '/src', folder)
    for file, old, new in edits:
        text = open(f'{folder}/{file}').read()
        if text.count(old) != 1:
            raise RuntimeError(f'{file} must contain this exactly once: {old}')
        open(f'{folder}/{file}', 'w').write(text.replace(old, new))
    for src, out in (('enc', 'murkenc'), ('dec', 'murkdec')):
        subprocess.run(f'clang -O3 -mcpu=native -std=gnu11 -w -ffp-contract=off {flags} '
                       f'-o {out} {src}.c', shell=True, check=True, cwd=folder)


def measure(encoder, decoder, tag, damage=None):
    """Size and PSNR of each case, or a sentence saying what went wrong."""
    out = []
    for clip, frames, q in CASES:
        t = f'{WORK}/{tag}_{clip}'
        source = f'{ROOT}/tests/{clip}.yuv'
        if subprocess.run([encoder, source, str(WIDTH), str(HEIGHT), str(frames), str(q),
                           t + '.murk', t + '.rec'], stderr=subprocess.DEVNULL).returncode:
            return 'encoder failed'
        if damage:
            damage(t + '.murk')
        if os.path.exists(t + '.yuv'):
            os.remove(t + '.yuv')
        if subprocess.run([decoder, t + '.murk', t + '.yuv'], stderr=subprocess.DEVNULL,
                          timeout=60).returncode:
            return 'decoder rejected the file'
        dec, rec = (np.fromfile(t + e, np.uint8) for e in ('.yuv', '.rec'))
        if dec.shape != rec.shape or (dec != rec).any():
            return 'pictures differ'
        error = np.mean((dec.astype(int) - np.fromfile(source, np.uint8, dec.size))**2)
        out.append((os.path.getsize(t + '.murk'), 10 * np.log10(65025 / error)))
    return out


def problem(result, exact=True):
    if isinstance(result, str):
        return result
    for (size, psnr), (size0, psnr0) in zip(result, json.load(open(EXPECTED))):
        change = f'({size} bytes {psnr:.3f} dB, recorded {size0} bytes {psnr0:.3f} dB)'
        if size / size0 * 10**((psnr0 - psnr) / 10 / 2.2) > 1.005:
            return 'worse compression ' + change
        if exact and (size != size0 or abs(psnr - psnr0) > 1e-9):
            return 'output changed ' + change
    return None


def flip_bit(file):
    b = bytearray(open(file, 'rb').read())
    b[len(b) // 2] ^= 16
    open(file, 'wb').write(b)


def cut_in_half(file):
    b = open(file, 'rb').read()
    open(file, 'wb').write(b[:len(b) // 2])


BOTH, DEC, ENC = 'both', 'decoder', 'encoder'
# name, which program gets the bug, [(file, code, replacement)], damage to the encoded file
MUTANTS = [
    ('decoder rounds bi-prediction differently', DEC,
     [('format.h', 'b[j * st + i] + 16) >> 5', 'b[j * st + i] + 15) >> 5')], None),
    ('decoder skips deblocking', DEC, [('dec.c', 'deblock(C);', '')], None),
    ('decoder fuses multiply-adds', DEC, [], None),
    ('encoder reports the source as its picture', ENC,
     [('enc.c', '*o++ = clampi((z + 2) >> 2, 0, 255);',
       '*o++ = srcb[(size_t)t * W * H * 3 / 2 + (pl ? W * H + (pl - 1) * W * H / 4 : 0) + y * w + x];')], None),
    ('one byte damaged', None, [], flip_bit),
    ('file cut in half', None, [], cut_in_half),
    ('both: wrong half-pixel filter', BOTH,
     [('common.h', '{-1, 4, -11, 40, 40, -11, 4, -1}', '{-1, 4, -11, 44, 36, -11, 4, -1}')], None),
    ('both: 4x4 transforms lost', BOTH,
     [('format.h', '#define TXMIN 8', '#define TXMIN 16')], None),
    ('both: transform scaled wrongly', BOTH, [('common.h', '(k ? 2.0 : 1.0)', '(k ? 2.0 : 1.1)')],
     None),
    ('both: adaptive filter classes scrambled', BOTH,
     [('format.h', 'dir = 2 * a <= 3 * b ? 0', 'dir = x & 1 ? 0')], None),
    ('both: chroma motion off by one eighth', BOTH,
     [('format.h', '*b = CF[mv[1] & 7]', '*b = CF[(mv[1] + 1) & 7]')], None),
    ('decoder draws specks 1/16 pixel off', DEC,
     [('snow.h', 'int X = x >> 4, Y = y >> 4, r = GR[sg] + 1;',
       'x++; int X = x >> 4, Y = y >> 4, r = GR[sg] + 1;')], None),
    ('decoder forgets the specks', DEC,
     [('dec.c', 'if (SNOW && !pl && view != 1)', 'if (0)')], None),
    ('decoder ignores streak shapes', DEC, [('snow.h', 'if (!p->sh) {', 'if (1) {')], None),
    ('encoder finder draws at the wrong place', ENC,
     [('snowfit.h', 'speck_draw(&p, u, D2);', 'speck_draw(&p, MAX(lo, u - 1), D2);')], None),
    ('both: motion prediction ignored', BOTH,
     [('format.h', 'if (c[i].ref[k] == r) {\n        mv[0]', 'if (0) {\n        mv[0]')], None),
]


def mutant(job):
    i, (name, side, edits, damage) = job
    folder = f'{WORK}/mutant{i}'
    if side:
        build(folder, edits, '-ffp-contract=fast' if 'fuses' in name else '')
    encoder = folder if side in (ENC, BOTH) else BUILD
    decoder = folder if side in (DEC, BOTH) else BUILD
    return name, problem(measure(encoder + '/murkenc', decoder + '/murkdec', f'm{i}', damage))


if __name__ == '__main__':
    os.makedirs(WORK, exist_ok=True)
    result = measure(BUILD + '/murkenc', BUILD + '/murkdec', 'real')
    if 'record' in sys.argv:
        p = None if isinstance(result, list) and 'worse' in sys.argv else problem(result, exact=False)
        if p:
            sys.exit('not recorded, ' + p)
        json.dump(result, open(EXPECTED, 'w'))
    p = problem(result)
    print('real codec:', p or 'passes')
    failed = bool(p)
    if 'mutants' in sys.argv:
        build(WORK + '/memory', flags='-O1 -fno-vectorize -fno-slp-vectorize -g '
              '-fsanitize=address,undefined -fno-sanitize-recover=all')
        p = problem(measure(BUILD + '/murkenc', WORK + '/memory/murkdec', 'memory'))
        print('memory-checked build:', p or 'same picture')
        failed |= bool(p)
        with ThreadPoolExecutor(5) as ex:
            found = list(ex.map(mutant, enumerate(MUTANTS)))
        for name, p in found:
            print('caught' if p else 'MISSED', name, '->', p)
        caught = sum(bool(p) for _, p in found)
        print(caught, 'of', len(found), 'planted bugs caught')
        failed |= caught < len(found)
    sys.exit(failed)
