"""Development runs only; published results come from release.py.
run.py TAG [dev|used] [-b builddir] [key=value ...]: encode, decode with the separate decoder, require an exact match, score the decoded file."""
import sys,os,subprocess,json,time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0,os.path.dirname(__file__))
from clips import *; from anchor import score; import bd
PRIOR=os.environ.get('PRIOR',''); DUMP=os.environ.get('DUMP','')
QPS=[16,21,26,31,36]
R0=W+'/..'
def one(a):
    b,tag,n,q,kv=a; t=f'{W}/m_{tag}_{n}_{q}'; ref=f'{W}/{n}.yuv'; env=dict(os.environ)
    if PRIOR: env['MURK_PRIOR']=PRIOR.replace('@',n)
    if DUMP: env['MURK_DUMP']=f'{W}/{n}_{q}.cnt'
    B=b if os.path.isabs(b) else f'{R0}/{b}'; t0=time.time()
    subprocess.run([f'{B}/murkenc',ref,str(WI),str(HE),str(N),str(q),t+'.murk',t+'.rec',*kv],check=True,env=env); t1=time.time()
    subprocess.run([f'{B}/murkdec',t+'.murk',t+'.yuv'],check=True,env=env); t2=time.time()
    assert open(t+'.rec','rb').read()==open(t+'.yuv','rb').read(),f'MISMATCH {n} {q}'
    s=score(ref,t+'.yuv',os.path.getsize(t+'.murk')); os.remove(t+'.rec'); os.remove(t+'.yuv')
    return dict(codec=tag,clip=n,q=q,sec=round(t1-t0,1),dec=round(t2-t1,2),**s)
def go(tag,st='dev',b='build',kv=()):
    with ThreadPoolExecutor(6) as ex: r=list(ex.map(one,[(b,tag,n,q,list(kv)) for q in QPS for n in (DEV if st=='dev' else USED)]))
    json.dump(r,open(f'{R0}/results/{tag}_{st}.json','w'),indent=0); return r
def compare(r,st,tag,bases):
    for x in bases:
        A=[]
        for p in (f'anchor_{st}',f'{x}_{st}'):
            f=f'{R0}/results/{p}.json'
            if os.path.exists(f): A+=[i for i in json.load(open(f)) if i['codec']==x]
        t=bd.table(A+r,x,tag); m=bd.np.mean(list(t.values()),0)
        print(f'vs {x:9s} Y {m[0]:6.2f}  YUV {m[1]:6.2f}  SSIM {m[2]:6.2f}   per clip Y:',' '.join(f'{c[:5]}={v[0]:.1f}' for c,v in t.items()))
if __name__=='__main__':
    a=sys.argv[1:]; tag=a.pop(0); st='dev'; b='build'; bases=['aom10']; kv=[]
    while a:
        x=a.pop(0)
        if x=='-b': b=a.pop(0)
        elif x=='-v': bases+=a.pop(0).split(',')
        elif '=' in x: kv.append(x)
        elif x=='used': st=x
    r=go(tag,st,b,kv); compare(r,st,tag,bases)
    print('  encode %.0fs decode %.1fs per clip (mean)'%(sum(i['sec'] for i in r)/len(r),sum(i['dec'] for i in r)/len(r)))
