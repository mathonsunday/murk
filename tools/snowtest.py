"""snowtest.py FRAMES CLIPS|dev "kv set" ...: bits at equal PSNR with the snow layer, relative to the same codec without it. Checks exact decoding."""
import sys,os,subprocess,re; sys.path.insert(0,'tools')
import numpy as np, bd
from concurrent.futures import ThreadPoolExecutor
from clips import *
F=int(sys.argv[1]); C=DEV if sys.argv[2]=='dev' else sys.argv[2].split(','); K=[[]]+[k.split() for k in sys.argv[3:]]; Q=(17,23,29,35); B=os.environ.get('B','build')
def one(j):
    n,i,q=j; t=f'{W}/sn_{os.getpid()}_{n}_{i}_{q}'
    r=subprocess.run([B+'/murkenc',f'{W}/{n}.yuv',str(WI),str(HE),str(F),str(q),t+'.m',t+'.r','v=1',*K[i]],check=True,capture_output=True,text=True).stderr
    subprocess.run([B+'/murkdec',t+'.m',t+'.y'],check=True); a=np.fromfile(t+'.y',np.uint8).reshape(F,FR); assert (a==np.fromfile(t+'.r',np.uint8).reshape(F,FR)).all(),'MISMATCH'
    s=np.fromfile(f'{W}/{n}.yuv',np.uint8,FR*F).reshape(F,FR); y=WI*HE; p=np.mean([10*np.log10(65025/np.mean((a[f,:y].astype(int)-s[f,:y])**2)) for f in range(F)])
    m=re.search(r'snow: (\d+) specks, (\d+)',r); z=os.path.getsize(t+'.m'); [os.remove(t+e) for e in ('.m','.r','.y')]; return z,p,int(m[1]) if m else 0,int(m[2]) if m else 0
with ThreadPoolExecutor(6) as ex: R=dict(zip([(n,i,q) for n in C for i in range(len(K)) for q in Q],ex.map(one,[(n,i,q) for n in C for i in range(len(K)) for q in Q])))
for i in range(1,len(K)):
    o=[bd.bd([R[n,0,q][0] for q in Q],[R[n,0,q][1] for q in Q],[R[n,i,q][0] for q in Q],[R[n,i,q][1] for q in Q]) for n in C]
    print(' '.join(K[i]),'| mean %+.2f%% |'%np.mean(o),' '.join(f'{n[:9]}={v:+.1f}' for n,v in zip(C,o)))
if os.environ.get('V'):
    for k in R: print(k,'bytes %d psnr %.2f specks %d layer %d'%R[k])
