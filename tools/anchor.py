"""Encode with standard codecs, decode the file, score the decoded pixels. Same scorer is used for murk."""
import sys,os,subprocess,json,time
from concurrent.futures import ThreadPoolExecutor
import numpy as np
sys.path.insert(0,os.path.dirname(__file__))
from clips import *
def planes(b):
    a=np.frombuffer(b,np.uint8).reshape(N,FR); y=WI*HE; c=y//4
    return a[:,:y],a[:,y:y+c],a[:,y+c:]
def psnrs(ref,dec):
    A=planes(open(ref,'rb').read()); B=planes(open(dec,'rb').read()); o=[]
    for p,q in zip(A,B):
        m=[max(np.mean((p[i].astype(np.int32)-q[i])**2),1e-4) for i in range(N)]   # per frame, then averaged in dB
        o.append(float(np.mean(10*np.log10(65025/np.array(m)))))
    return o
def ssim(ref,dec):
    raw=['-f','rawvideo','-pix_fmt','yuv420p','-s',f'{WI}x{HE}']
    r=subprocess.run([E+'ffmpeg','-hide_banner',*raw,'-i',dec,*raw,'-i',ref,'-lavfi','ssim','-f','null','-'],capture_output=True,text=True).stderr
    return float(r.split('SSIM Y:')[1].split()[0])
def score(ref,dec,size):
    y,u,v=psnrs(ref,dec); return dict(bytes=size,y=y,u=u,v=v,yuv=(6*y+u+v)/8,ssim=ssim(ref,dec))
CFG={
 'svt8': (['-c:v','libsvtav1','-preset','2','-svtav1-params','tune=1:keyint=-1:lp=2'],'yuv420p','obu',[24,32,40,48,56]),
 'svt10':(['-c:v','libsvtav1','-preset','2','-svtav1-params','tune=1:keyint=-1:lp=2'],'yuv420p10le','obu',[24,32,40,48,56]),
 'aom10':(['-c:v','libaom-av1','-cpu-used','2','-b:v','0','-lag-in-frames','48','-g','9999','-threads','2','-tune','psnr'],'yuv420p10le','obu',[24,32,40,48,56]),
 'aom8': (['-c:v','libaom-av1','-cpu-used','2','-b:v','0','-lag-in-frames','48','-g','9999','-threads','2','-tune','psnr'],'yuv420p','obu',[24,32,40,48,56]),
 'x265': (['-c:v','libx265','-preset','veryslow','-tune','psnr','-x265-params','keyint=9999:log-level=0'],'yuv420p10le','hevc',[22,26,30,34,38]),
}
def run(a):
    cfg,n,q=a; args,pf,ext,_=CFG[cfg]; t=f'{W}/{cfg}_{n}_{q}'; ref=f'{W}/{n}.yuv'; t0=time.time()
    if not (os.path.exists(f'{t}.{ext}') and '--rescore' in sys.argv): subprocess.run([E+'ffmpeg','-v','error','-y','-f','rawvideo','-pix_fmt','yuv420p','-s',f'{WI}x{HE}','-r','30','-i',ref,'-pix_fmt',pf,*args,'-crf',str(q),f'{t}.{ext}'],check=True,stderr=subprocess.DEVNULL)
    dt=time.time()-t0
    # Decode in the codec's own bit depth and round here: ffmpeg's own 10-to-8-bit conversion adds dither, which penalised AV1.
    subprocess.run([E+'ffmpeg','-v','error','-y','-threads','2','-i',f'{t}.{ext}','-pix_fmt',pf,'-f','rawvideo',t+'.yuv'],check=True)
    if '10' in pf:
        a=np.fromfile(t+'.yuv',np.uint16); np.clip((a+2)>>2,0,255).astype(np.uint8).tofile(t+'.yuv')
    s=score(ref,t+'.yuv',os.path.getsize(f'{t}.{ext}')); os.remove(t+'.yuv')
    return dict(codec=cfg,clip=n,q=q,sec=round(dt,1),**s)
if __name__=='__main__':
    S={'dev':DEV,'test':TEST}[sys.argv[1]]; cfgs=[x for x in sys.argv[2:] if x[0]!='-'] or list(CFG)
    with ThreadPoolExecutor(5) as ex: R=list(ex.map(run,[(c,n,q) for c in cfgs for n in S for q in CFG[c][3]]))
    json.dump(R,open(f'{W}/../results/anchor_{sys.argv[1]}.json','w'),indent=0)
