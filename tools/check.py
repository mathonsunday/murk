"""Regression check, and with 'mutants' a test of the check itself: each planted bug must be caught.
Check 1: the separate decoder reproduces the encoder's picture exactly. Check 2: size and picture are exactly the recorded ones, so no change goes unnoticed ('record' accepts a new one, unless it compresses worse).
Check 3: a second build with other compiler settings and memory checking decodes to the same picture."""
import sys,os,subprocess,json,shutil; sys.path.insert(0,'tools')
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from clips import *
CASES=[('bio',5,22),('occ',5,30)]
def build(d,edits=(),flags=''):
    os.makedirs(d,exist_ok=True)
    for f in ('common.h','format.h','snow.h','snowfit.h','enc.c','dec.c'): shutil.copy('src/'+f,d)
    for f,a,b in edits:
        s=open(f'{d}/{f}').read(); assert a in s,('edit not found',f,a); open(f'{d}/{f}','w').write(s.replace(a,b,1))
    for p,o in (('enc','murkenc'),('dec','murkdec')):
        subprocess.run(f'clang -O3 -mcpu=native -std=gnu11 -w -ffp-contract=off {flags} -o {d}/{o} {d}/{p}.c',shell=True,check=True)
def measure(E_,D_,tag,hook=None):
    out=[]
    for n,F,q in CASES:
        t=f'{W}/ck_{tag}_{n}'
        if subprocess.run([E_,f'{W}/{n}.yuv',str(WI),str(HE),str(F),str(q),t+'.murk',t+'.rec'],stderr=subprocess.DEVNULL).returncode: return 'encoder failed'
        if hook: hook(t+'.murk')
        if os.path.exists(t+'.yuv'): os.remove(t+'.yuv')
        if subprocess.run([D_,t+'.murk',t+'.yuv'],stderr=subprocess.DEVNULL,timeout=60).returncode: return 'decoder rejected the file'
        a=np.fromfile(t+'.yuv',np.uint8); b=np.fromfile(t+'.rec',np.uint8)
        if a.shape!=b.shape or (a!=b).any(): return 'pictures differ'
        s=np.fromfile(f'{W}/{n}.yuv',np.uint8,FR*F); out.append((os.path.getsize(t+'.murk'),10*np.log10(65025/np.mean((a.astype(int)-s)**2))))
    return out
BUILD=os.environ.get('MURK_BUILD','build'); G='results/golden.json'
def verdict(r,exact=True):
    if isinstance(r,str): return r
    for (b,p),(gb,gp) in zip(r,json.load(open(G))):
        if b/gb*10**((gp-p)/10/2.2)>1.005: return f'worse compression ({b} bytes {p:.2f} dB, recorded {gb} bytes {gp:.2f} dB)'
        if exact and (b!=gb or abs(p-gp)>1e-9): return f'output changed ({b} bytes {p:.3f} dB, recorded {gb} bytes {gp:.3f} dB)'
    return None
def flip(f): b=bytearray(open(f,'rb').read()); b[len(b)//2]^=16; open(f,'wb').write(b)
def cut(f): b=open(f,'rb').read(); open(f,'wb').write(b[:len(b)//2])
SH,DE,EN='both','decoder','encoder'
M=[('decoder rounds bi-prediction differently',DE,[('format.h','+16)>>5)','+15)>>5)')],None),
 ('decoder skips deblocking',DE,[('dec.c','deblock(C);','')],None),
 ('decoder fuses multiply-adds',DE,[],None),
 ('encoder reports the source as its picture',EN,[('enc.c','*o++=clampi((z+2)>>2,0,255);}','*o++=srcb[s[i].poc*fs+(pl?W*H+(pl-1)*W*H/4:0)+y*w+x];}')],None),
 ('one byte damaged',None,[],flip),('file cut in half',None,[],cut),
 ('shared: wrong half-pixel filter',SH,[('common.h','{-1,4,-11,40,40,-11,4,-1}','{-1,4,-11,44,36,-11,4,-1}')],None),
 ('shared: 4x4 transforms lost (the real defect)',SH,[('format.h','#define TXMIN 8','#define TXMIN 16')],None),
 ('shared: transform scaled wrongly',SH,[('common.h','(k?2.0:1.0)','(k?2.0:1.1)')],None),
 ('shared: adaptive filter classes scrambled',SH,[('format.h','dir=2*a<=3*b?0','dir=x&1?0')],None),
 ('shared: chroma motion off by one eighth',SH,[('format.h','*b=CF[mv[1]&7]','*b=CF[(mv[1]+1)&7]')],None),
 ('decoder draws specks 1/16 pixel off',DE,[('snow.h','int X=x>>4,Y=y>>4,r=GR[sg]+1;','x++;int X=x>>4,Y=y>>4,r=GR[sg]+1;')],None),
 ('decoder forgets the specks',DE,[('dec.c','if(SNOW&&!pl&&view!=1)','if(0)')],None),
 ('decoder ignores streak shapes',DE,[('snow.h','if(!p->sh){','if(1){')],None),
 ('encoder finder draws at the wrong place',EN,[('snowfit.h','for(int u=lo;u<=hi;u++){speck_draw(&p,u,D);','for(int u=lo;u<=hi;u++){speck_draw(&p,MAX(lo,u-1),D);')],None),
 ('shared: motion prediction ignored',SH,[('format.h','if(c[i].ref[k]==r){mv[0]=c[i].mv[k][0]','if(0){mv[0]=c[i].mv[k][0]'),],None)]
def mutant(a):
    i,(name,side,ed,hook)=a; d=f'{W}/mut{i}'
    if side: build(d,ed,'-DDUMMY'+(' -ffp-contract=fast' if 'fuses' in name else ''))
    e=f'{d}/murkenc' if side in (SH,EN) else BUILD+'/murkenc'; k=f'{d}/murkdec' if side in (SH,DE) else BUILD+'/murkdec'
    return name,verdict(measure(e,k,f'm{i}',hook))
if __name__=='__main__':
    r=measure(BUILD+'/murkenc',BUILD+'/murkdec','base')
    if 'record' in sys.argv:
        v=verdict(r,False)
        if v and 'worse' not in sys.argv: sys.exit('not recorded, '+v)
        json.dump(r,open(G,'w'))
    v=verdict(r); print('real codec:',v or 'passes'); bad=bool(v)
    if 'mutants' in sys.argv:
        d=f'{W}/other'; build(d,flags='-O1 -mcpu=apple-m1 -fno-vectorize -fno-slp-vectorize -g -fsanitize=address,undefined -fno-sanitize-recover=all')
        o=verdict(measure(BUILD+'/murkenc',d+'/murkdec','other')); print('second build, memory checked:',o or 'same picture'); bad|=bool(o)
        with ThreadPoolExecutor(5) as ex: R=list(ex.map(mutant,enumerate(M)))
        for n,v in R: print(('caught ' if v else 'MISSED '),n,'->',v)
        c=sum(bool(v) for _,v in R); print(c,'of',len(R),'planted bugs caught'); bad|=c<len(R)
    sys.exit(bad)
