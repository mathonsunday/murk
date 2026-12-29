"""Rough trial: open-loop motion-compensated 5/3 temporal wavelet vs closed-loop hierarchical prediction.
Both use the same block motion, 8x8 DCT, uniform quantiser and entropy estimate; motion bits are ignored for both. Luma, 17 frames."""
import sys,os; sys.path.insert(0,os.path.dirname(__file__))
import numpy as np
from clips import *; import bd
F=17; B=16
def load(n): return np.frombuffer(open(f'{W}/{n}.yuv','rb').read(FR*F),np.uint8).reshape(F,FR)[:,:WI*HE].reshape(F,HE,WI).astype(np.float32)
def shift(r,dy,dx): 
    p=np.pad(r,12,mode='edge'); return p[12+dy:12+dy+HE,12+dx:12+dx+WI]
def bsum(a): return a.reshape(HE//B,B,WI//B,B).sum((1,3))
def me(cur,ref): # full search, whole pixels, +-8
    best=np.full((HE//B,WI//B),1e18); mv=np.zeros((HE//B,WI//B,2),int)
    for dy in range(-8,9):
        for dx in range(-8,9):
            c=bsum(np.abs(cur-shift(ref,dy,dx)))+2*(abs(dy)+abs(dx)); m=c<best; best[m]=c[m]; mv[m]=(dy,dx)
    return mv
yy,xx=np.mgrid[0:HE,0:WI]
def mc(r,mv):
    u=np.repeat(np.repeat(mv,B,0),B,1); return r[np.clip(yy+u[...,0],0,HE-1),np.clip(xx+u[...,1],0,WI-1)]
k=np.arange(8)[:,None]; D=np.sqrt(np.where(k==0,1,2)/8)*np.cos(np.pi*(2*np.arange(8)+1)*k/16); D=D.astype(np.float32)
def dct(a): return np.einsum('ij,yjxk,lk->yixl',D,a.reshape(HE//8,8,WI//8,8),D)
def idct(c): return np.einsum('ji,yjxk,kl->yixl',D,c,D).reshape(HE,WI)
def code(a,q): # returns reconstruction and estimated bits
    c=dct(a); l=np.sign(c)*np.floor(np.abs(c)/q+0.33); bits=0
    act=np.abs(l).sum((1,3)); p=np.pad(act,1); nb=p[:-2,1:-1]+p[1:-1,:-2]; g=np.digitize(nb,[1,3,8])  # context: decoded neighbours above and left
    f=np.add.outer(np.arange(8),np.arange(8))
    for s in range(15):
        ys,xs=np.where(f==s); v=np.clip(np.abs(l[:,ys,:,xs]),0,15).astype(int)
        for a_ in range(4):
            h=np.bincount(v[:,g==a_].ravel(),minlength=16).astype(float); t=h.sum()
            if t: h=h[h>0]; bits+=-(h*np.log2(h/t)).sum()+4*len(h)
    return idct(l*q),bits+np.count_nonzero(l)
def psnr(a,b): return np.mean([10*np.log10(65025/max(1e-4,np.mean((np.clip(np.round(x),0,255)-y)**2))) for x,y in zip(a,b)])
def run(n):
    X=load(n); mvs={}
    for s in (1,2,4,8):
        for t in range(s,F,2*s):
            for o in (-s,s): mvs[t,t+o]=me(X[t],X[t+o]); mvs[t+o,t]=me(X[t+o],X[t])
    hb,wv=[],[]
    for q in (3,5,9,16):
        R=[None]*F; bits=0; lay={8:1.1,4:1.25,2:1.4,1:1.6}
        for t in (0,16):
            if t: 
                if (16,0) not in mvs: mvs[16,0]=me(X[16],X[0])
                P=mc(R[0],mvs[16,0])
            else: P=128
            r,b=code(X[t]-P,q); R[t]=P+r; bits+=b
        for s in (8,4,2,1):
            for t in range(s,F,2*s): P=(mc(R[t-s],mvs[t,t-s])+mc(R[t+s],mvs[t,t+s]))/2; r,b=code(X[t]-P,q*lay[s]); R[t]=P+r; bits+=b
        hb.append((bits,psnr(R,X)))
        best=None
        for g in (1.0,1.25): # step ratio between temporal levels; keep whichever is better for the wavelet
            for up in (0.25,0.125,0.0):
                Y=list(X); H={}
                for s in (1,2,4,8):
                    for t in range(s,F,2*s): H[t]=Y[t]-(mc(Y[t-s],mvs[t,t-s])+mc(Y[t+s],mvs[t,t+s]))/2
                    for t in range(0,F,2*s): Y[t]=Y[t]+up*sum(mc(H[t+o],mvs[t,t+o]) for o in (-s,s) if t+o in H and 0<=t+o<F)
                bits=0; Z=[None]*F; Q={8:1.1,4:1.25,2:1.4,1:1.6}
                for t in (0,16):
                    P=128 if t==0 else mc(Z[0],mvs[16,0]); r,b=code(Y[t]-P,q); Z[t]=P+r; bits+=b
                HH={}
                for s in (8,4,2,1):
                    for t in range(s,F,2*s): HH[t],b=code(H[t],q*(1+(Q[s]-1)*g)); bits+=b
                    for t in range(0,F,2*s): Z[t]=Z[t]-up*sum(mc(HH[t+o],mvs[t,t+o]) for o in (-s,s) if 0<=t+o<F)
                    for t in range(s,F,2*s): Z[t]=HH[t]+(mc(Z[t-s],mvs[t,t-s])+mc(Z[t+s],mvs[t,t+s]))/2
                wv.append((g,up,bits,psnr(Z,X)))
    out={}
    for g in (1.0,1.25):
        for up in (0.25,0.125,0.0):
            w=[(b,p) for a,u,b,p in wv if a==g and u==up]; out[g,up]=bd.bd([b for b,_ in hb],[p for _,p in hb],[b for b,_ in w],[p for _,p in w])
    return n,out
if __name__=='__main__':
    from concurrent.futures import ProcessPoolExecutor
    with ProcessPoolExecutor(3) as ex: R=dict(ex.map(run,DEV))
    print('wavelet vs block prediction, estimated BD-rate % (positive = wavelet needs more bits)')
    for k in next(iter(R.values())): print('step ratio %.2f update %.3f'%k,' '.join(f'{n[:5]}={R[n][k]:.1f}' for n in R),'mean %.1f'%np.mean([R[n][k] for n in R]))
