"""Build starting statistics from bit counts. With 'loo', also one file per clip that excludes that clip."""
import sys; sys.path.insert(0,'tools')
import numpy as np, glob
from clips import *
A=48*6*1024; B=48*64*6; CAP=float(os.environ.get('CAP','20'))
def load(n): 
    o=[np.fromfile(f,np.uint32) for f in sorted(glob.glob(f'{W}/{n}_*.cnt'))]
    return [(x[:A*2].reshape(A,2).astype(float),x[A*2:].view(np.float32)) for x in o]
D={n:load(n) for n in DEV}
def make(names,out):
    # each file votes with a capped weight so long, noisy clips do not dominate
    c=np.zeros((A,2)); w=np.zeros(B); k=0
    for n in names:
        for cnt,ww in D[n]:
            t=cnt.sum(1,keepdims=True); c+=cnt*np.minimum(1,200/np.maximum(t,1)); w+=ww; k+=1
    t=c.sum(1); p=np.clip((c[:,1]+0.4)/(t+0.8)*65536,32,65503).astype(np.uint16); n_=np.minimum(t/4,CAP).astype(np.uint16)
    s=np.empty(A*2,np.uint16); s[0::2]=np.where(t>0,p,32768); s[1::2]=n_
    with open(out,'wb') as f: f.write(s.tobytes()); f.write((w/k).astype(np.float32).tobytes())
make(DEV,f'{W}/prior_all.bin')
for n in DEV: make([m for m in DEV if m!=n],f'{W}/prior_no_{n}.bin')
print('files per clip',{n[:5]:len(D[n]) for n in DEV})
