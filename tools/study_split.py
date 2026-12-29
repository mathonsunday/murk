"""Split clips into particles / water noise / haze / everything else (see STUDY.md)."""
import sys; sys.path.insert(0,'tools')
import numpy as np, cv2, json
from concurrent.futures import ProcessPoolExecutor
from clips import *
cv2.setNumThreads(1)
def load(p): 
    a=np.fromfile(p,np.uint8).reshape(-1,FR); y=WI*HE; c=y//4
    return a[:,:y].reshape(-1,HE,WI),a[:,y:y+c].reshape(-1,HE//2,WI//2),a[:,y+c:].reshape(-1,HE//2,WI//2)
def save(p,Y,U,V):
    with open(p,'wb') as f:
        for a,b,c in zip(Y,U,V): f.write(a.tobytes()+b.tobytes()+c.tobytes())
gy,gx=np.mgrid[0:HE:8,0:WI:8]; gx=gx/WI*2-1; gy=gy/HE*2-1
BASIS=np.stack([gx**i*gy**j for i in range(4) for j in range(4-i)],-1).reshape(-1,10)
def smoothfit(small): # robust cubic surface: what plain water would look like
    v=small.reshape(-1).astype(float); w=np.ones_like(v)
    for _ in range(12):
        c,*_=np.linalg.lstsq(BASIS*w[:,None],v*w,rcond=None); r=np.abs(v-BASIS@c); w=1/np.sqrt(1+(r/2)**2)**2
    return (BASIS@c).reshape(gx.shape)
K=lambda n:cv2.getStructuringElement(cv2.MORPH_ELLIPSE,(n,n))
def animal(y,u,v):
    m=np.zeros(gx.shape,np.uint8)
    for p,t in ((cv2.medianBlur(y,31)[::8,::8],6),(cv2.medianBlur(u,15)[::4,::4],4),(cv2.medianBlur(v,15)[::4,::4],4)): m|=(np.abs(p-smoothfit(p))>t).astype(np.uint8)
    n,l,s,_=cv2.connectedComponentsWithStats(m)
    for i in range(1,n):
        if s[i,4]<25: m[l==i]=0
    return cv2.dilate(cv2.resize(m,(WI,HE),interpolation=cv2.INTER_NEAREST),K(25))
def blobs(y,an):
    med=cv2.medianBlur(y,31).astype(np.int16); d=y-med; w=an==0
    if w.sum()<5000: return np.zeros_like(y),[],med
    s=1.4826*np.median(np.abs(d[w])); core=((d>max(3,4*s))&w).astype(np.uint8)
    n,l,st,ce=cv2.connectedComponentsWithStats(core); m=np.zeros_like(y); det=[]
    for i in range(1,n):
        a=st[i,4]
        if a<2 or a>600: continue
        x0,y0,ww,hh=st[i,:4]; r=(slice(max(0,y0-2),y0+hh+2),slice(max(0,x0-2),x0+ww+2)); e=float((d[r].astype(float)**2).sum())
        m[l==i]=1; det.append((ce[i,0],ce[i,1],e,a))
    return cv2.dilate(m,K(7)),det,med
def track(D): # link detections over time, bridging gaps of up to 3 frames; returns (frames, energy) per particle
    live=[];done=[]
    for t,det in enumerate(D):
        P=np.array([(d[0],d[1]) for d in det]).reshape(-1,2); used=np.zeros(len(P),bool)
        for tr in sorted(live,key=lambda q:-q['n']):
            if not len(P): break
            g=t-tr['t']; e=np.hypot(*(P-(tr['p']+tr['v']*g)).T)+1e9*used; i=int(e.argmin()); lim=5+2*g if tr['n']>1 else 14
            if e[i]<lim: nv=(P[i]-tr['p'])/g; tr['v']=nv if tr['n']==1 else .6*tr['v']+.4*nv; tr['p']=P[i];tr['t']=t;tr['n']+=1;tr['e']+=det[i][2];used[i]=True
        done+=[q for q in live if t-q['t']>3]; live=[q for q in live if t-q['t']<=3]
        live+=[dict(p=P[i],v=np.zeros(2),t=t,n=1,e=det[i][2]) for i in np.where(~used)[0]]
    return [(q['n'],q['e']) for q in done+live]
def split(src,out,full=True):
    Y,U,V=load(src); n=len(Y); an=[animal(Y[t],U[t],V[t]) for t in range(n)]
    B=[a.copy() for a in (Y,U,V)]; D=[]; cov=[]
    for t in range(n):
        m,det,med=blobs(Y[t],an[t]); D.append(det); cov.append(m.mean()); B[0][t][m>0]=med[m>0]; mc=cv2.resize(m,(WI//2,HE//2),interpolation=cv2.INTER_AREA)>0; mc=mc|(m[::2,::2]>0)
        for k in (1,2): p=B[k][t]; q=cv2.medianBlur(p,17); p[mc]=q[mc]
    save(out+'_B.yuv',*B); tr=track(D); info=dict(water=float(np.mean([1-a.mean() for a in an])),det=sum(map(len,D)),tracks=tr,cover=float(np.mean(cov)))
    if full:
        S=[a.copy() for a in B]; Fl=[a.copy() for a in B]
        for k in range(3):
            h,w=B[k].shape[1:]; sg=24 if k==0 else 12; num=[];den=[]
            for t in range(n):
                wt=cv2.resize(1-an[t],(w,h),interpolation=cv2.INTER_NEAREST).astype(np.float32); num.append(cv2.GaussianBlur(B[k][t]*wt,(0,0),sg)); den.append(cv2.GaussianBlur(wt,(0,0),sg)+1e-4)
            allw=np.concatenate([B[k][t][cv2.resize(an[t],(w,h),interpolation=cv2.INTER_NEAREST)==0][::50] for t in range(n)]); c=float(np.median(allw)) if len(allw) else 0
            for t in range(n):
                a,b=max(0,t-4),min(n,t+5); sm=sum(num[a:b])/sum(den[a:b]); al=cv2.GaussianBlur(cv2.resize(cv2.erode(1-an[t],K(9)),(w,h),interpolation=cv2.INTER_AREA).astype(np.float32),(0,0),3)
                S[k][t]=np.clip(B[k][t]*(1-al)+sm*al+.5,0,255); Fl[k][t]=np.clip(B[k][t]*(1-al)+c*al+.5,0,255)
        save(out+'_D.yuv',*S); save(out+'_F.yuv',*Fl)
        def rgb(q,t): return cv2.cvtColor(np.concatenate([q[0][t],np.concatenate([q[1][t].ravel(),q[2][t].ravel()]).reshape(HE//2,WI)]),cv2.COLOR_YUV2BGR_I420)
        cv2.imwrite(out+'_view.png',np.hstack([cv2.resize(rgb(q,48),(480,256),interpolation=cv2.INTER_AREA) for q in ((Y,U,V),B,S,Fl)]))
    return info
def job(n): return n,split(f'{W}/{n}.yuv',f'{W}/st_{n}')
if __name__=='__main__':
    with ProcessPoolExecutor(5) as ex: R=dict(ex.map(job,ORDER))
    json.dump(R,open('results/study_split.json','w'))
    for n,r in R.items(): print(f"{n:20s} water {r['water']:.0%}  detections/frame {r['det']/N:6.1f}  particles {len(r['tracks']):5d}  covered {r['cover']:.1%}")
    cv2.imwrite(f'{W}/study_view.png',np.vstack([cv2.imread(f'{W}/st_{n}_view.png') for n in ORDER]))
