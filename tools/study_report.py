"""Apply STUDY.md's formula and stopping rule."""
import sys; sys.path.insert(0,'tools')
import json, numpy as np
from clips import *
q=int(sys.argv[1]); R={r['src']:r for r in json.load(open(f'results/study_enc_{q}.json'))}
A={(r['clip'],r['q']):r for s in ('dev','test') for r in json.load(open(f'results/anchor_{s}.json')) if r['codec']=='aom10'}
S=json.load(open('results/study_split.json'))
print('METHOD CHECK (planted particles; pass = left-over cost within 10%)')
for n in ('bio','barrel','vol'):
    c,p,b=(R[k]['bytes'] for k in (f'st_{n}_D',f'pl_{n}_add',f'pl_{n}_B')); print(f'  {n:8s} clean {c}  planted {p}  after removal {b}  left over {(b-c)/(p-c):+.1%}')
def sse(r): return sum(k*65025/10**(r[p]/10) for k,p in ((1,'y'),(.25,'u'),(.25,'v')))*WI*HE*N
def lam(n): # squared error AV1 trades for one bit at this quality, from its own rate curve
    a,b=A[n,q-8],A[n,q+8]; s=-np.log(sse(b)/sse(a))/np.log(b['bytes']/a['bytes']); return s*R[n]['sse']/(8*R[n]['bytes'])
print(f'\nCRF {q}: share of AV1 bits (percent)\n{"clip":20s} water  bytes  partic  model  noise   haze | BEST CASE | upper figure')
T=[];X=[];pool=[0,0]
for n in ORDER:
    a,b,d,f=(R[k]['bytes'] for k in (n,f'st_{n}_B',f'st_{n}_D',f'st_{n}_F')); L=lam(n); w=S[n]['water']
    m=sum(min(27+k,e/L) for k,e in S[n]['tracks'])/8
    best=max(0,a-b-m)+max(0,d-f)
    dist=(R[n]['sse']-R[f'st_{n}_B']['sse'])/L/8            # also credit the particle error AV1 leaves in the picture
    up=max(0,(a-b+dist)/w-m)+max(0,d-f)                      # and particles in front of the animal
    print(f'{n:20s} {w:4.0%} {a:7d} {100*(a-b)/a:6.1f} {100*m/a:6.1f} {100*(b-d)/a:6.1f} {100*(d-f)/a:6.1f} | {100*best/a:8.1f}  | {100*up/a:6.1f}')
    if w>=.5: T.append(best/a); X.append(up/a); pool[0]+=best; pool[1]+=a
T=np.array(T); r=np.random.default_rng(0); bs=[r.choice(T,len(T)).mean() for _ in range(10000)]
print(f'\nRULE: mean best case over {len(T)} open-water clips = {T.mean():.1%}  (threshold 10%)   resampling range {np.percentile(bs,5):.1%} to {np.percentile(bs,95):.1%}')
print(f'median {np.median(T):.1%}, pooled bytes {pool[0]/pool[1]:.1%}, without the largest {np.sort(T)[:-1].mean():.1%}, upper figure {np.mean(X):.1%}')
