"""The only way to produce a published result.

  release.py check     everything that must hold before footage is drawn
  release.py run       freeze, draw, download, encode, score, publish (resumes if interrupted)
  release.py abandon "reason"   close an open round without a result; its clips are used up
  release.py refactor  show that a rewritten codec gives exactly the output that was tested, so its result still holds
  release.py verify    is what the README says exactly what the last release showed? (the git hook runs this)

Why the test footage can be called unseen: it is not on this machine until the code is committed, checked and frozen.
The frozen commit decides which clips are drawn, so they cannot be known while the code is still changing.
Once drawn, a clip is used up: it joins the development clips and can never be a test clip again.
So after a disappointing result the way forward is simple: change the code, and run a new round on new clips."""
import sys, os, json, hashlib, subprocess, shutil, tempfile, time, urllib.request
from concurrent.futures import ThreadPoolExecutor
ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
sys.path.insert(0, ROOT + '/tools')
R = ROOT + '/release'
LEDGER = 'release/ledger.jsonl'
BEGIN, END = (
    '<!-- results: written by tools/release.py, do not edit -->', '<!-- end of results -->'
)


class Stop(Exception):
    pass


def need(ok, why):
    if not ok:
        raise Stop(why)


def git(*a, check=True):
    r = subprocess.run(['git', '-C', ROOT, *a], capture_output=True, text=True)
    need(not check or r.returncode == 0, f'git {a[0]}: {r.stderr.strip()}')
    return r.stdout.strip()


def load(n):
    return json.load(open(f'{R}/{n}'))


sha = lambda b, h='sha256': hashlib.new(h, b).hexdigest()


def filesha(p, h='sha256'):
    m = hashlib.new(h)
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            m.update(b)
    return m.hexdigest()


# ---- ledger: append-only, each line carries the hash of the one before
def ledger(text=None):
    if text is None:
        text = open(f'{ROOT}/{LEDGER}').read() if os.path.exists(f'{ROOT}/{LEDGER}') else ''
    out = []
    prev = ''
    for l in text.splitlines():
        e = json.loads(l)
        need(
            e.get('prev') == prev,
            'the ledger was edited: its lines no longer follow from each other'
        )
        prev = sha(l.encode())
        out.append(e)
    return out


def append(e):
    p = f'{ROOT}/{LEDGER}'
    L = ledger()
    t = open(p).read() if L else ''
    e = dict(e, prev=sha(t.splitlines()[-1].encode()) if L else '')
    with open(p, 'a') as f:
        f.write(json.dumps(e, sort_keys=True) + '\n')


def used(L):
    return {c for e in L for c in e.get('clips', [])}


def open_round(L):
    o = None
    for e in L:
        if e['event'] == 'frozen':
            o = e
        elif e['event'] in ('result', 'abandoned'):
            o = None
    return o


def last(L):
    return next((e for e in reversed(L) if e['event'] == 'result'), None)


# ---- draw: order fixed by the frozen commit, filled group by group
def order(pool, commit, gone):
    s = lambda c: sha(f"{commit}:{c['id']}".encode())
    return sorted((c for c in pool if c['id'] not in gone), key=s)


def draw(plan, pool, commit, gone):
    out = []
    for g, n in plan['groups'].items():
        o = [c['id'] for c in order(pool, commit, gone) if c['group'] == g]
        need(
            len(o) >= n,
            f'only {len(o)} unused clips left in "{g}", the plan needs {n}: add footage to release/pool.json'
        )
        out += o[:n]
    return out


# ---- checks
def bins(commit):
    """Build from the committed source, not from whatever is in the folder."""
    d = f'{ROOT}/work/release/bin-{commit[:12]}'
    if not os.path.exists(d + '/ok'):
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
        t = subprocess.run(
            ['git', '-C', ROOT, 'archive', commit, 'src', 'Makefile'], capture_output=True,
            check=True
        ).stdout
        subprocess.run(['tar', '-x', '-C', d], input=t, check=True)
        subprocess.run(['make', '-s', '-C', d], check=True)
        open(d + '/ok', 'w').close()
    return d + '/build'


def need_ffmpeg():
    from clips import FFMPEG
    try:
        t = subprocess.run(
            [FFMPEG, '-hide_banner', '-encoders'], capture_output=True, text=True
        ).stdout
    except OSError:
        t = ''
    need(
        'libaom-av1' in t and 'libsvtav1' in t,
        'this needs an ffmpeg with libaom and SVT-AV1: set FFMPEG_DIR to the folder it is in'
    )


def preflight():
    L = ledger()
    need(not open_round(L), 'a round is open: finish it with "run" or close it with "abandon"')
    need(
        not git('status', '--porcelain'),
        'there are uncommitted changes: the tested code must be the committed code'
    )
    plan, pool = (load('plan.json'), load('pool.json'))
    ids = [c['id'] for c in pool]
    need(len(set(ids)) == len(ids), 'a clip is listed twice in the pool')
    need_ffmpeg()
    head = git('rev-parse', 'HEAD')
    draw(plan, pool, head, used(L))
    for c in pool:
        need(
            c['id'] in used(L) or not os.path.exists(f"{ROOT}/work/release/{c['id']}.src"),
            f"{c['id']} is already on this machine but was never drawn"
        )
    r = subprocess.run(
        [sys.executable, 'tools/test_release.py'], cwd=ROOT, capture_output=True, text=True
    )
    need(r.returncode == 0, 'the release rules no longer hold:\n' + (r.stdout + r.stderr)[-500:])
    b = bins(head)
    r = subprocess.run(
        [sys.executable, 'tools/check.py', 'mutants'], cwd=ROOT,
        env=dict(os.environ, MURK_BUILD=b), capture_output=True, text=True
    )
    print(r.stdout, end='')
    need(r.returncode == 0, 'the codec checks did not all pass:\n' + r.stderr[-500:])
    return (L, plan, pool, head)


# ---- one round
def fetch(c):
    d = f'{ROOT}/work/release'
    p = f"{d}/{c['id']}.src"
    if not os.path.exists(p):
        q = urllib.request.Request(c['url'], headers={'User-Agent': 'video-codec-test/0.1'})
        for k in range(5):
            try:
                with urllib.request.urlopen(q, timeout=60) as r, open(p + '.part', 'wb') as f:
                    shutil.copyfileobj(r, f)
                break
            except OSError as e:
                if k == 4:
                    raise Stop(f"download failed, run again to resume: {c['id']}: {e}")
                # wait as long as the site asks
                w = str((getattr(e, 'headers', None) or {}).get('Retry-After', ''))
                time.sleep(min(int(w) + 30, 3600) if w.isdigit() else 20 * (k + 1))
        need(
            filesha(p + '.part', 'sha1') == c['sha1'],
            f"{c['id']}: the downloaded file is not the one listed in the pool"
        )
        os.replace(p + '.part', p)
    return p


def prepare(L, rnd, plan, pool):
    """Download and cut. A clip can be replaced only for a mechanical reason, decided before anything is encoded."""
    import clips
    by = {c['id']: c for c in pool}
    keep = []
    rep = []
    before = used(L)
    for g, n in plan['groups'].items():
        k = 0
        for c in order(
            [by[i['id']] for i in pool if i['group'] == g], rnd['commit'],
            before - set(rnd['clips'])
        ):
            if k == n:
                break
            p = fetch(c)
            try:
                m = clips.prep(c['id'], p)
            except clips.NoShot as e:
                rep.append(dict(id=c['id'], why=str(e)))
                continue
            keep.append(dict(c, **m))
            k += 1
        need(k == n, f'not enough usable clips in "{g}"')
    return (keep, rep)


def encode(b, plan, ids, extra=()):
    """Every codec at the planned settings; or, given extra (clip, setting) pairs, only murk with and without the layer at those."""
    import run as murk, anchor
    d = f'{ROOT}/work/release/scores'
    os.makedirs(d, exist_ok=True)
    key = sha((b + json.dumps(plan, sort_keys=True)).encode())[:12]
    jobs = [('murk', i, q) for i in ids for q in plan['murk_q']] + [('off', i, q) for i in ids for q in plan['murk_q']] + [
        (c, i, q) for c in plan['compare'] for i in ids for q in plan['crf']
    ]
    if extra:
        jobs = [(c, i, q) for i, q in extra for c in ('murk', 'off')]
    def one(j):
        c, i, q = j
        f = f'{d}/{key}_{c}_{i}_{q}.json'
        if os.path.exists(f):
            return json.load(open(f))
        s = murk.one(
            (b, c, i, q, ['snow=0'] if c == 'off' else [])
        ) if c in ('murk', 'off') else anchor.run((c, i, q))
        json.dump(s, open(f + '.t', 'w'))
        os.replace(f + '.t', f)
        print('.', end='', flush=True)
        return s
    with ThreadPoolExecutor(plan['jobs']) as ex:
        return list(ex.map(one, jobs))


def short(S, plan, ids):
    """Clips where the two quality ranges overlap too little to compare. Looks at whether a comparison exists, never at who is ahead."""
    import numpy as np, bd
    return [
        i for i in ids
        if any(
            (
                not np.isfinite(bd.table([s for s in S if s['clip'] == i], *x)[i]).all()
                for x in plan['claims'].values()
            )
        )
    ]


def measure(b, plan, ids):
    """Fixed settings cannot suit every clip. Where the ranges miss each other, add a murk setting at each end and look again."""
    S = encode(b, plan, ids)
    step = plan['murk_q'][1] - plan['murk_q'][0]
    for k in range(1, plan['widen'] + 1):
        bad = short(S, plan, ids)
        if not bad:
            break
        S += encode(
            b, plan, ids,
            [
                (i, q) for i in bad
                for q in (plan['murk_q'][0] - k * step, plan['murk_q'][-1] + k * step)
            ]
        )
    return S


def summarise(S, plan, keep):
    import numpy as np, bd
    out = {}
    g = {c['id']: c['group'] for c in keep}
    for name, (base, codec) in plan['claims'].items():
        t = bd.table(S, base, codec)
        need(
            all((np.isfinite(v).all() for v in t.values())),
            f'{name}: the quality ranges do not overlap enough to compare'
        )
        v = np.array([t[c] for c in g])
        r = np.random.default_rng(0).integers(0, len(v), (20000, len(v)))
        ci = lambda x: [float(z) for z in np.percentile(x[r].mean(1), [2.5, 97.5])]
        out[name] = dict(
            clips={c: [float(z) for z in t[c]] for c in g}, psnr=float(v[:, 0].mean()),
            psnr_range=ci(v[:, 0]), ssim=float(v[:, 2].mean()), ssim_range=ci(v[:, 2]),
            groups={k: float(np.mean([t[c][0] for c in g if g[c] == k])) for k in plan['groups']}
        )
    return out


def run():
    L = ledger()
    o = open_round(L)
    if not o:
        L, plan, pool, head = preflight()
        n = 1 + sum((e['event'] == 'frozen' for e in L))
        append(
            dict(
                event='frozen', round=n, commit=head, codec=git('rev-parse', 'HEAD:src'),
                clips=draw(plan, pool, head, used(L)),
                plan=sha(open(R + '/plan.json', 'rb').read()),
                pool=sha(open(R + '/pool.json', 'rb').read()),
                time=time.strftime('%Y-%m-%d %H:%M')
            )
        )
        git('add', LEDGER)
        git('commit', '-q', '--no-verify', '-m', f'Round {n}: frozen, clips drawn')
        L = ledger()
        o = open_round(L)
    # everything below uses the frozen version of the plan, pool, tools and codec, even after an interruption
    need(
        not git(
            'diff', '--name-only', o['commit'], '--', 'src', 'tools', 'release/plan.json',
            'release/pool.json'
        ),
        'the code, tools, plan or pool changed after the freeze: restore them, or "abandon" this round'
    )
    plan, pool = (load('plan.json'), load('pool.json'))
    keep, rep = prepare(L, o, plan, pool)
    b = bins(o['commit'])
    S = measure(b, plan, [c['id'] for c in keep])
    s = summarise(S, plan, keep)
    f = f"release/round-{o['round']}.json"
    json.dump(
        dict(
            round=o['round'], commit=o['commit'], codec=o['codec'], plan=plan, clips=keep,
            replaced=rep, summary=s, scores=S
        ),
        open(f'{ROOT}/{f}', 'w'), indent=1
    )
    append(
        dict(
            event='result', round=o['round'], commit=o['commit'], codec=o['codec'],
            clips=sorted({c['id'] for c in keep} | {r['id'] for r in rep}), file=f,
            sha=filesha(f'{ROOT}/{f}')
        )
    )
    write()
    git('add', 'release', 'README.md')
    git('commit', '-q', '-m', f"Round {o['round']}: result")
    print(f"\nround {o['round']} published")


# ---- the README section: the answer and every sentence follow from the numbers
def size(x):
    return f'{abs(round(x))}% ' + (
        'smaller' if x < 0 else 'bigger'
    ) if round(x) else 'the same size'


def clear(c):
    return c['psnr_range'][1] < 0 or c['psnr_range'][0] > 0


def block():
    L = ledger()
    e = last(L)
    if not e:
        return 'No release has been measured yet.'
    need(
        filesha(f"{ROOT}/{e['file']}") == e['sha'],
        f"{e['file']} was changed after it was recorded"
    )
    d = json.load(open(f"{ROOT}/{e['file']}"))
    p = d['plan']
    s = d['summary']
    n = len(d['clips'])
    names = load('names.json') if os.path.exists(R + '/names.json') else {}
    nm = lambda c: names.get(c['id'], c['title'])
    by = {c['id']: nm(c) for c in d['clips']}
    low = lambda t: t[0].lower() + t[1:]
    (_, snow), *rest = s.items()
    short = lambda k: k.split(' vs ')[-1].replace(' (AV1)', '')
    # the answer first, then the comparison, then where it did best and worst
    ans = '**Yes.**' if snow[
        'psnr_range'
    ][1] < 0 else '**No, it made things worse.**' if snow['psnr_range'][0] > 0 else '**No, not in this test.**'
    o = [
        f"{ans} murk's one underwater feature is storing drifting specks separately. Across {n} new underwater clips, "
        + (
            f"turning it on made files {size(snow['psnr'])} on average." if clear(snow)
            else 'turning it on made no real difference to file size.'
        )
    ]
    b = min(snow['clips'], key=lambda c: snow['clips'][c][0])
    if round(snow['clips'][b][0]) < 0:
        o[0] += f" The most it saved on any clip was {abs(round(snow['clips'][b][0]))}% ({low(by[b])})."
    o += [
        '',
        'For comparison, AV1 is a widely used modern video format, and these are two programs that make AV1 files. At the same picture quality:',
        ''
    ]
    for k, c in rest:
        o.append(
            f"- murk's files were **{size(c['psnr'])}** than {short(k)}'s on average"
            + ('.' if clear(c) else ', but clips varied too much to call that a real difference.')
        )
    k, c = rest[0]
    v = c['clips']
    lo, hi = (min(v, key=lambda i: v[i][0]), max(v, key=lambda i: v[i][0]))
    o += [
        '',
        f"Against {short(k)}, murk's best clip was {size(v[lo][0])} ({low(by[lo])}) and its worst was {size(v[hi][0])} ({low(by[hi])})."
    ]
    o += [
        '', '<details><summary>Every clip</summary>', '', 'File size at the same picture quality.',
        '',
        '| Clip | Specks stored separately, vs not | '
        + ' | '.join((f'murk vs {short(k)}' for k, _ in rest)) + ' |',
        '|---' * (1 + len(s)) + '|'
    ]
    for g in p['groups']:
        o.append(
            f'| **{g}, average** | '
            + ' | '.join((f"**{size(x['groups'][g])}**" for x in s.values())) + ' |'
        )
        for c in d['clips']:
            if c['group'] == g:
                o.append(
                    f"| [{nm(c)}]({c['page']}) | "
                    + ' | '.join((size(x['clips'][c['id']][0]) for x in s.values())) + ' |'
                )
    o += [
        '', '</details>', '', '<details><summary>How it was measured</summary>', '',
        p['tested']
        + f" This is codec version `{d['commit'][:7]}`, frozen before the clips were downloaded.",
        '',
        'Quality above means PSNR. SSIM is a second quality measure. The range is where the average would likely fall with a different set of clips (95% bootstrap); a difference counts as real when the PSNR range does not include zero.',
        '', '| | PSNR | Range | SSIM | Range |', '|---|---|---|---|---|'
    ]
    pc = lambda x: f'{round(x):+d}%' if round(x) else '0%'
    for k, c in s.items():
        o.append(
            f"| {k} | {pc(c['psnr'])} | {pc(c['psnr_range'][0])} to {pc(c['psnr_range'][1])} | {pc(c['ssim'])} | {pc(c['ssim_range'][0])} to {pc(c['ssim_range'][1])} |"
        )
    rounds = [x for x in L if 'round' in x]
    if len({x['round'] for x in rounds}) > 1:
        o += ['', 'Every round so far:', '']
        for x in rounds:
            if x['event'] == 'frozen':
                continue
            z = 'closed without a result: ' + x['why'] if x['event'] == 'abandoned' else ', '.join(
                (
                    f"{k} {pc(c['psnr'])}" for k,
                    c in json.load(open(f"{ROOT}/{x['file']}"))['summary'].items()
                )
            )
            o.append(f"- Round {x['round']} (`{x['commit'][:7]}`): {z}.")
    return '\n'.join(o + ['', '</details>'])


def readme():
    t = open(ROOT + '/README.md').read()
    need(t.count(BEGIN) == 1 and t.count(END) == 1, 'the README has lost its results markers')
    a, r = t.split(BEGIN)
    m, z = r.split(END)
    return (a, m, z)


def write():
    a, _, z = readme()
    open(ROOT + '/README.md', 'w').write(a + BEGIN + '\n' + block() + '\n' + END + z)


def same_program(a, b):
    """Do two versions of src compile to exactly the same machine code? Then layout and comments may differ."""
    out = []
    for tree in (a, b):
        with tempfile.TemporaryDirectory() as d:
            t = subprocess.run(
                ['git', '-C', ROOT, 'archive', tree], capture_output=True, check=True
            ).stdout
            subprocess.run(['tar', '-x', '-C', d], input=t, check=True)
            for p in ('enc', 'dec'):
                need(
                    subprocess.run(
                        [
                            'clang', '-O3', '-mcpu=native', '-std=gnu11', '-w',
                            '-ffp-contract=off', '-c', p + '.c', '-o', p + '.o'
                        ],
                        cwd=d, capture_output=True
                    ).returncode == 0,
                    'the codec does not compile'
                )
            out.append([open(f'{d}/{p}.o', 'rb').read() for p in ('enc', 'dec')])
    return out[0] == out[1]


def verify(branch=None):
    import re
    L = ledger()
    old = ''
    # no version of the ledger may drop or change earlier lines
    for c in git('log', '--format=%H', '--reverse', '--', LEDGER).split():
        t = git('show', f'{c}:{LEDGER}', check=False)
        need(t.startswith(old), 'the ledger lost or changed an earlier entry')
        old = t
    need(
        open(f'{ROOT}/{LEDGER}').read().startswith(old),
        'the ledger lost or changed an earlier entry'
    )
    a, m, z = readme()
    need(
        m.strip() == block().strip(),
        'the README results differ from the recorded release: run "release.py write"'
    )
    for l in (a + z).splitlines():
        need(
            not re.search('\\d\\s?%|\\d\\s?percent|\\bBD-rate\\b.*\\d|\\bdB\\b', l),
            f'a measured number outside the results section: "{l.strip()[:90]}"'
        )
    if (branch or git('branch', '--show-current')) == 'main':
        e = last(L)
        need(e, 'main holds measured versions only, and nothing has been measured yet')
        now = git('write-tree', '--prefix=src/')
        same = [e['codec']] + [x['codec'] for x in L if x['event'] == 'refactor' and x['same_as'] == e['round']]
        need(
            any(now == c or same_program(now, c) for c in same),
            'main holds measured versions only: this codec differs from the last measured one. Commit it on a branch, then run a round'
        )


def rescore(b, clips, jobs):
    """Encode, decode and score with build b; finished encodes are kept, so this can be interrupted."""
    import run as murk
    from clips import WORK, prep
    for c in clips:
        file = f"{WORK}/{c['id']}.yuv"
        if not os.path.exists(file):
            prep(c['id'], fetch(c))
        need(filesha(file).startswith(c['yuv']), f"{c['id']}: this is not the clip that was tested")
    d = f'{ROOT}/work/release/same-' + sha(b.encode())[:12]
    os.makedirs(d, exist_ok=True)

    def one(job):
        file = f'{d}/{job[0]}_{job[1]}.json'
        if not os.path.exists(file):
            s = murk.one((b, 'same', *job, []))
            json.dump(s, open(file + '.t', 'w'))
            os.replace(file + '.t', file)
            print('.', end='', flush=True)
        return json.load(open(file))
    with ThreadPoolExecutor(5) as ex:
        return list(ex.map(one, jobs))


def refactor():
    """A rewrite that changes no output keeps its result: same size and same picture for every encode of the last round."""
    L = ledger()
    e = last(L)
    need(e, 'nothing has been measured yet')
    need(not open_round(L), 'a round is open')
    need(not git('status', '--porcelain'), 'there are uncommitted changes')
    d = json.load(open(f"{ROOT}/{e['file']}"))
    old = [s for s in d['scores'] if s['codec'] == 'murk']
    new = rescore(bins(git('rev-parse', 'HEAD')), d['clips'], [(s['clip'], s['q']) for s in old])
    for a, b in zip(old, new):
        need(
            all(a[k] == b[k] for k in ('clip', 'q', 'bytes', 'y', 'u', 'v', 'ssim')),
            f"not the same codec: {a['clip']} at {a['q']} was {a['bytes']} bytes, now {b['bytes']}"
        )
    append(
        dict(
            event='refactor', codec=git('rev-parse', 'HEAD:src'), same_as=e['round'],
            why=f'gives the same size and picture in all {len(old)} encodes of the round'
        )
    )
    git('add', LEDGER)
    git('commit', '-q', '-m', f"Same output as round {e['round']}")
    print(f"\nsame output as round {e['round']} in all {len(old)} encodes")


def abandon(why):
    o = open_round(ledger())
    need(o, 'no round is open')
    need(why.strip(), 'give a reason')
    append(dict(event='abandoned', round=o['round'], commit=o['commit'], clips=o['clips'], why=why))
    write()
    git('add', LEDGER, 'README.md')
    git('commit', '-q', '-m', f"Round {o['round']}: abandoned")


if __name__ == '__main__':
    a = sys.argv[1:]
    try:
        if a == ['check']:
            preflight()
            print('ready to run')
        elif a == ['run']:
            run()
        elif a == ['refactor']:
            refactor()
        elif a == ['write']:
            write()
        elif a == ['verify']:
            verify()
            print('README and ledger agree')
        elif len(a) == 2 and a[0] == 'abandon':
            abandon(a[1])
        else:
            print(__doc__)
            sys.exit(2)
    except Stop as e:
        print('STOPPED:', e, file=sys.stderr)
        sys.exit(1)
