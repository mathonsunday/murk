"""Compare with x265 on 1 frame (still coding only) and on 9 frames, to locate a deficit."""
import sys; sys.path.insert(0,'tools')
import subprocess,os,numpy as np
from concurrent.futures import ThreadPoolExecutor
from clips import *; import bd
def ps(a,b,n): 
    y=WI*HE; return np.mean([10*np.log10(65025/max(1e-4,np.mean((a[i*FR:i*FR+y].astype(int)-b[i*FR:i*FR+y])**2))) for i in range(n)])
def x(n,F,q,extra=''):
    t=f'{W}/iso_{n}_{F}_{q}.hevc'
    subprocess.run([E+'ffmpeg','-v','error','-y','-f','rawvideo','-pix_fmt','yuv420p','-s',f'{WI}x{HE}','-r','30','-i',f'{W}/{n}.yuv','-frames:v',str(F),'-pix_fmt','yuv420p10le','-c:v','libx265','-preset','veryslow','-tune','psnr','-x265-params',f'keyint=999:info=0:log-level=0:pools=2'+extra,'-crf',str(q),t],check=True,stderr=subprocess.DEVNULL)
    r=subprocess.run([E+'ffmpeg','-v','error','-i',t,'-pix_fmt','yuv420p10le','-f','rawvideo','-'],capture_output=True).stdout
    a=np.frombuffer(r,np.uint16); return os.path.getsize(t),ps(np.clip((a+2)>>2,0,255),src(n,F),F)
def src(n,F): return np.fromfile(f'{W}/{n}.yuv',np.uint8,FR*F)
def m(n,F,q,kv):
    t=f'{W}/iso_{n}_{F}_{q}_{abs(hash(tuple(kv)))}'; subprocess.run([os.environ.get('B','build')+'/murkenc',f'{W}/{n}.yuv',str(WI),str(HE),str(F),str(q),t+'.murk',t+'.rec',*kv],check=True)
    r=os.path.getsize(t+'.murk'),ps(np.fromfile(t+'.rec',np.uint8),src(n,F),F); os.remove(t+'.rec'); return r
if __name__=='__main__':
    F=int(sys.argv[1]); kvs=[a.split() for a in sys.argv[2:]] or [[]]
    with ThreadPoolExecutor(6) as ex:
        X={n:[ex.submit(x,n,F,q) for q in (16,21,26,31)] for n in DEV}
        M={(n,i):[ex.submit(m,n,F,q,kv) for q in (17,22,27,32)] for n in DEV for i,kv in enumerate(kvs)}
        for i,kv in enumerate(kvs):
            o=[]
            for n in DEV:
                a=[f.result() for f in X[n]]; b=[f.result() for f in M[n,i]]; o.append(bd.bd([u for u,_ in a],[v for _,v in a],[u for u,_ in b],[v for _,v in b]))
                if i==0 and n=='occ': print('occ x265',[(u,round(v,2)) for u,v in a],'\n    murk',[(u,round(v,2)) for u,v in b])
            print(F,'frames',kv,' '.join(f'{n[:5]}={v:.1f}' for n,v in zip(DEV,o)),'mean %.1f'%np.mean(o))
