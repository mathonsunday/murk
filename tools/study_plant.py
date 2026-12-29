"""Method check: add drifting synthetic particles to a cleaned clip (version D), then remove them with the study's remover."""
import sys; sys.path.insert(0,'tools')
from study_split import *
def plant(n,seed):
    Y,U,V=load(f'{W}/st_{n}_D.yuv'); r=np.random.default_rng(seed); k=400
    p=np.stack([r.uniform(-60,WI+60,k),r.uniform(-60,HE+60,k)],1); v=r.normal(0,.4,(k,2))+[0.9,0.5]; amp=r.exponential(30,k)+8; sg=r.uniform(.8,2.2,k); Y=Y.copy()
    for t in range(len(Y)):
        f=Y[t].astype(np.float32)
        for i in range(k):
            x,y=p[i]+v[i]*t; X,Yy=int(x),int(y)
            if X<8 or Yy<8 or X>=WI-8 or Yy>=HE-8: continue
            gy_,gx_=np.mgrid[Yy-7:Yy+8,X-7:X+8]; f[Yy-7:Yy+8,X-7:X+8]+=amp[i]*np.exp(-((gx_-x)**2+(gy_-y)**2)/2/sg[i]**2)
        Y[t]=np.clip(f+.5,0,255)
    save(f'{W}/pl_{n}_add.yuv',Y,U,V); i=split(f'{W}/pl_{n}_add.yuv',f'{W}/pl_{n}',False); print(n,'planted visible ~',k,'detections/frame',i['det']/N,flush=True)
if __name__=='__main__':
    with ProcessPoolExecutor(3) as ex: list(ex.map(plant,['bio','barrel','vol'],[1,2,3]))
