"""Added after the result: how sensitive is the verdict to the assumed 1 bit per particle per frame, and what do real tracks need?"""
import sys; sys.path.insert(0,'tools')
import study_split as s, json, io, contextlib
from study_split import *
def innov(n):
    Y,U,V=load(f'{W}/{n}.yuv'); D=[]
    for t in range(N):
        _,det,_=blobs(Y[t],animal(Y[t],U[t],V[t])); D.append(det)
    live=[];mv=[];am=[]
    for t,det in enumerate(D):                       # same linking as track(), recording the prediction errors
        P=np.array([(d[0],d[1]) for d in det]).reshape(-1,2); used=np.zeros(len(P),bool)
        for tr in sorted(live,key=lambda q:-q['n']):
            if not len(P): break
            g=t-tr['t']; e=np.hypot(*(P-(tr['p']+tr['v']*g)).T)+1e9*used; i=int(e.argmin()); lim=5+2*g if tr['n']>1 else 14
            if e[i]<lim:
                if tr['n']>=3: mv.append(P[i]-(tr['p']+tr['v']*g)); am.append(np.log2(det[i][2]/tr['e'])/2)
                nv=(P[i]-tr['p'])/g; tr['v']=nv if tr['n']==1 else .6*tr['v']+.4*nv; tr['p']=P[i];tr['t']=t;tr['n']+=1;tr['e']=det[i][2];used[i]=True
        live=[q for q in live if t-q['t']<=3]+[dict(p=P[i],v=np.zeros(2),t=t,n=1,e=det[i][2]) for i in np.where(~used)[0]]
    def H(x): c=np.unique(x,return_counts=True)[1]; p=c/c.sum(); return float(-(p*np.log2(p)).sum())
    mv=np.array(mv); am=np.array(am)
    return n,{str(st):H(np.round(mv[:,0]/st))+H(np.round(mv[:,1]/st)) for st in (.5,1.)},H(np.round(am/.5))
if __name__=='__main__':
    with ProcessPoolExecutor(5) as ex: I={n:(a,b) for n,a,b in ex.map(innov,ORDER)}
    sys.argv=['x','40']
    b=io.StringIO()
    with contextlib.redirect_stdout(b): import study_report as r
    ok=[n for n in ORDER if r.S[n]['water']>=.5]
    def best(n,pf):
        a,bb,d,f=(r.R[k]['bytes'] for k in (n,f'st_{n}_B',f'st_{n}_D',f'st_{n}_F')); L=r.lam(n)
        return (max(0,a-bb-sum(min(27+k*pf,e/L) for k,e in r.S[n]['tracks'])/8)+max(0,d-f))/a
    print('mean best case by bits per particle per frame:',{p:f'{np.mean([best(n,p) for n in ok]):.1%}' for p in (0,1,2,3,4,6)})
    print('without redhead-larvacean, at 1 bit:',f"{np.mean([best(n,1) for n in ok if n[:3]!='red' or n=='red-siphonophore']):.1%}")
    print('clip                 path bits/frame at half-pixel, whole-pixel | brightness bits | best case at half, at whole')
    T=[]
    for n in ok:
        a,b=I[n]; h=[best(n,a['0.5']+b),best(n,a['1.0']+b)]; T.append(h); print(f"{n:20s} {a['0.5']:5.1f} {a['1.0']:5.1f} {b:5.1f}   {h[0]:6.1%} {h[1]:6.1%}")
    print('mean',np.mean(T,0).round(3))
