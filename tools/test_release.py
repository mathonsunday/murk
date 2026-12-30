"""Try to cheat release.py in a throwaway copy. Every attempt must be refused. No footage or network needed (downloads and encodes are faked)."""
import sys, os, json, subprocess, tempfile, shutil, hashlib
ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
T = os.path.realpath(tempfile.mkdtemp())
r = lambda *a: subprocess.run(a, cwd=T, check=True, capture_output=True, text=True).stdout.strip()
for d in ('src', 'tools', 'release', 'Makefile', '.githooks'):
    (shutil.copytree if os.path.isdir(f'{ROOT}/{d}') else shutil.copy)(f'{ROOT}/{d}', f'{T}/{d}')


for f in os.listdir(T + '/release'):
    os.remove(f'{T}/release/{f}')


B = '<!-- results: written by tools/release.py, do not edit -->'
E = '<!-- end of results -->'
open(T + '/README.md', 'w').write(f'# test\n{B}\n\n{E}\n')
open(T + '/.gitignore', 'w').write('work/\n__pycache__/\n')
pool = [
    dict(
        id=f'c{i}', group='ab'[i % 2], title=f't{i}', page='p', url=f'u{i}',
        sha1=hashlib.sha1(f'u{i}'.encode()).hexdigest()
    )
    for i in range(8)
]
plan = dict(
    groups=dict(a=2, b=2), murk_q=[1, 2, 3, 4], widen=3, crf=[1, 2, 3, 4], compare=['x'], jobs=2,
    claims={'layer': ['off', 'murk'], 'vs x': ['x', 'murk']}, tested='Fake.'
)
json.dump(pool, open(T + '/release/pool.json', 'w'))
json.dump(plan, open(T + '/release/plan.json', 'w'))
open(T + '/release/ledger.jsonl', 'w').write(
    json.dumps(dict(event='used', clips=['c0'], prev='')) + '\n'
)
r('git', 'init', '-q', '-b', 'dev')
r('git', 'config', 'user.email', 't@example.com')
r('git', 'config', 'user.name', 't')
r('git', 'add', '.')
r('git', 'commit', '-qm', 'start')
r('git', 'config', 'core.hooksPath', '.githooks')
os.environ['PYTHON'] = sys.executable
sys.path.insert(0, T + '/tools')
import release as X, clips
assert X.ROOT == T
real = X.subprocess.run


def fake(a, **k):
    return subprocess.CompletedProcess(a, 0, '', '') if len(a) > 1 and a[1] in (
        'tools/check.py', 'tools/test_release.py'
    ) else real(a, **k)


X.subprocess = type('S', (), dict(run=staticmethod(fake)))
X.bins = lambda c: '/b'
X.need_ffmpeg = lambda: None
seen = []


def fetch(c):
    seen.append(c['id'])
    return 'x'


X.fetch = fetch
BAD = set()


def prep(i, p):
    if i in BAD:
        raise clips.NoShot('no uncut shot')
    return dict(yuv=i)


clips.prep = prep
G = [0.8]
# clips where murk's settings reach only the lower part of the other codec's range
SHORT = set()
LOW = [0]


def score(c, i, q):
    u = q if c == 'x' or i not in SHORT else 5 - q - LOW[0]
    return dict(
        codec=c, clip=i, q=q, bytes=1000 * 2 ** u * (G[0] if c == 'murk' else 1), y=30 + 3 * u,
        yuv=30 + 3 * u, ssim=1 - 10 ** (-(1 + u / 5))
    )


X.encode = lambda b, p, ids, extra=(): [score(c, i, q) for i, q in extra for c in ('murk', 'off')] or [
    score(c, i, q) for c in ('murk', 'off', 'x') for i in ids for q in (1, 2, 3, 4)
]
ok = 0


def refused(what, f, why):
    global ok
    try:
        f()
    except X.Stop as e:
        assert why in str(e), (what, str(e))
        ok += 1
        print('refused:', what)
        return
    except subprocess.CalledProcessError as e:
        assert why in e.stderr, (what, e.stderr)
        ok += 1
        print('refused:', what)
        return
    raise SystemExit('ALLOWED: ' + what)


def commit(m='m'):
    r('git', 'add', '-A')
    r('git', 'commit', '-qm', m)


def edit(f, a, b):
    s = open(f'{T}/{f}').read()
    assert a in s, a
    open(f'{T}/{f}', 'w').write(s.replace(a, b, 1))


undo = lambda: r('git', 'reset', '-q', '--hard')
X.write()
commit()
edit('src/dec.c', '\n', '\n//\n')
refused('testing code that is not committed', X.run, 'uncommitted')
undo()
os.makedirs(T + '/work/release', exist_ok=True)
open(T + '/work/release/c5.src', 'w').close()
refused('having a test clip on disk before the draw', X.run, 'never drawn')
os.remove(T + '/work/release/c5.src')
r('git', 'checkout', '-qb', 'main')
refused(
    'committing an unmeasured codec to main',
    lambda: r('git', 'commit', '--allow-empty', '-qm', 'x'), 'measured'
)
r('git', 'checkout', '-q', 'dev')
# changing things in the middle of a round
enc = X.encode
X.encode = lambda *a: (_ for _ in ()).throw(KeyboardInterrupt)
try:
    X.run()
except KeyboardInterrupt:
    pass


first = set(X.open_round(X.ledger())['clips'])
edit('src/dec.c', '\n', '\n//\n')
refused('changing the codec after the freeze', X.run, 'changed after the freeze')
commit()
refused('the same change, committed', X.run, 'changed after the freeze')
r('git', 'revert', '--no-edit', 'HEAD')
edit('release/plan.json', '"a": 2', '"a": 1')
refused('changing the plan after the freeze', X.run, 'changed after the freeze')
undo()
refused('starting a new draw while one is open', X.preflight, 'round is open')
X.encode = enc
BAD.add(sorted(first)[0])
X.run()
BAD.clear()
L = X.ledger()
res = L[-1]
assert 'c0' not in seen, 'a used clip was drawn'
assert first < set(res['clips']) and len(res['clips']) == 5, res
ok += 1
print('works: interrupted round resumed; unusable clip replaced and still used up')
t = open(T + '/README.md').read()
assert '**Yes.**' in t and '20% smaller' in t
X.verify()
ok += 1
print('works: README written from the result')
SHORT.add('c1')
LOW[0] = 2
S = X.encode('', plan, ['c1', 'c2'])
assert X.short(S, plan, ['c1', 'c2']) == ['c1']
M = X.measure('', plan, ['c1', 'c2'])
assert not X.short(M, plan, ['c1', 'c2']) and {
    s['q'] for s in M if s['clip'] == 'c2'
} == {1, 2, 3, 4}
ok += 1
print('works: settings added only for the clip that needs them')
LOW[0] = 40
refused(
    'publishing a comparison that does not exist',
    lambda: X.summarise(
        X.measure('', plan, ['c1']), dict(plan, groups=dict(a=1)), [dict(id='c1', group='a')]
    ),
    'do not overlap'
)
SHORT.clear()
# misreporting
edit('README.md', '20% smaller', '35% smaller')
refused(
    'editing a published number', lambda: r('git', 'commit', '-qam', 'x'),
    'differ from the recorded'
)
undo()
edit('README.md', '# test', '# test\nSaves 35% on the best clip.')
refused(
    'quoting a number outside the results', lambda: r('git', 'commit', '-qam', 'x'),
    'outside the results'
)
undo()
edit(res['file'], '"psnr"', '"PSNR"')
refused('editing a recorded result', X.verify, 'changed after it was recorded')
undo()
s = open(T + '/release/ledger.jsonl').read().splitlines()
open(T + '/release/ledger.jsonl', 'w').write(s[0] + '\n')
refused('deleting a round from the ledger', X.verify, 'lost or changed')
undo()
open(T + '/release/ledger.jsonl', 'w').write(
    '\n'.join(s).replace('"round": 1', '"round": 7', 1) + '\n'
)
refused('rewriting the ledger', X.verify, 'edited')
undo()
r('git', 'branch', '-f', 'main')
r('git', 'checkout', '-q', 'main')
X.verify()
edit('src/dec.c', '\n', '\n// a comment\n')
r('git', 'commit', '-qam', 'comment only')
ok += 1
print('works: comments and layout may change on main')
edit('src/dec.c', 'return 2;', 'return 3;')
refused(
    'changing the measured codec on main', lambda: r('git', 'commit', '-qam', 'x'),
    'main holds measured'
)
undo()
r('git', 'checkout', '-q', 'dev')
# rewriting the measured codec without changing what it does
edit('src/dec.c', 'return 2;', 'return 3;')
commit('refactor')
D = json.load(open(f"{T}/{X.last(X.ledger())['file']}"))
wrong = [0]
for s in D['scores']:
    s.setdefault('u', 0)
    s.setdefault('v', 0)
X.rescore = lambda b, clips, jobs: [
    dict(next(s for s in D['scores'] if (s['codec'], s['clip'], s['q']) == ('murk', *j)), bytes=1)
    if wrong[0] else next(s for s in D['scores'] if (s['codec'], s['clip'], s['q']) == ('murk', *j))
    for j in jobs
]
real_load = X.json.load
X.json.load = lambda f: D if str(getattr(f, 'name', '')).endswith('round-1.json') else real_load(f)
wrong[0] = 1
refused('calling a changed codec a refactor', X.refactor, 'not the same codec')
wrong[0] = 0
X.refactor()
r('git', 'branch', '-f', 'main')
r('git', 'checkout', '-q', 'main')
X.verify()
r('git', 'commit', '--allow-empty', '-qm', 'x')
r('git', 'checkout', '-q', 'dev')
ok += 1
print('works: a rewrite with identical output may go on main')
X.json.load = real_load
# a second round
G[0] = 1.1
before = set(X.used(X.ledger()))
refused('a new round without enough unseen clips', X.run, 'unused clips left')
pool += [dict(p, id='n' + p['id']) for p in pool]
json.dump(pool, open(T + '/release/pool.json', 'w'))
commit()
X.run()
assert not before & set(X.ledger()[-1]['clips'])
t = open(T + '/README.md').read()
assert 'made things worse' in t and '- Round 1 ' in t and ('- Round 2 ' in t)
ok += 1
print('works: second round uses new clips, and the README shows both rounds')
print(ok, 'of', ok, 'behave')
shutil.rmtree(T)
