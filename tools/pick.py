"""Effect of keeping the better of the two encodes, computed from runs already made (the encodes are deterministic, so no new ones are needed)."""
import sys,json; sys.path.insert(0,'tools')
import numpy as np, bd
from clips import *
def qs(qp): k=qp-4; return 2**(k/6)*4
def cost(r):
    s=sum(k*65025/10**(r[p]/10) for k,p in ((1,'y'),(.25,'u'),(.25,'v')))*WI*HE*N*16; return s/(.42*.26*qs(r['q']+6)**2)+8*r['bytes']
L=lambda p,c:{(r['clip'],r['q']):r for r in json.load(open(f'results/{p}.json')) if r['codec']==c}
for st,off,on in (('dev','v4','s3streak'),('test','test_final','snow_final')):
    a,b=L(f'{off}_{st}',off),L(f'{on}_{st}',on); m={k:(b[k] if cost(b[k])<cost(a[k]) else a[k]) for k in a}
    out=[dict(r,codec='pick') for r in m.values()]; A=json.load(open(f'results/anchor_{st}.json'))+list(a.values())
    print(st,'layer kept:',{c[:9]:''.join('Y' if m[c,q] is b[c,q] else '-' for q in (16,21,26,31,36)) for c in dict.fromkeys(k[0] for k in a)})
    for base in ('aom10','svt8',off):
        t=bd.table(A+out,base,'pick'); v=np.mean(list(t.values()),0); print(f'  vs {base:10s} Y {v[0]:+.1f} YUV {v[1]:+.1f} SSIM {v[2]:+.1f} |',' '.join(f'{c[:9]}={x[0]:+.1f}' for c,x in t.items()))
