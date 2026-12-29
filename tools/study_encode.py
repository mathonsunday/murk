"""Encode study versions with libaom exactly as in anchor.py; record bytes and squared error against that version's own source."""
import sys; sys.path.insert(0,'tools')
import anchor as a, json, subprocess, os, numpy as np
from concurrent.futures import ThreadPoolExecutor
from clips import *
def run(j):
    src,q=j; ref=f'{W}/{src}.yuv'; t=f'{W}/aom10_{src}_{q}'; o=t+'.obu'
    args=a.CFG['aom10'][0]
    if not os.path.exists(o):
        subprocess.run([E+'ffmpeg','-v','error','-y','-f','rawvideo','-pix_fmt','yuv420p','-s',f'{WI}x{HE}','-r','30','-i',ref,'-pix_fmt','yuv420p10le',*args,'-crf',str(q),'-f','obu',t+'.part'],check=True,stderr=subprocess.DEVNULL); os.rename(t+'.part',o)
    d=np.frombuffer(subprocess.run([E+'ffmpeg','-v','error','-threads','2','-i',o,'-pix_fmt','yuv420p10le','-f','rawvideo','-'],capture_output=True,check=True).stdout,np.uint16)
    r=np.fromfile(ref,np.uint8); assert d.shape==r.shape,(src,d.shape); sse=0.0
    for i in range(N): sse+=float(((np.clip((d[i*FR:(i+1)*FR].astype(np.int32)+2)>>2,0,255)-r[i*FR:(i+1)*FR])**2).sum())
    print('done',src,q,os.path.getsize(o),flush=True); return dict(src=src,q=q,bytes=os.path.getsize(o),sse=sse)
if __name__=='__main__':
    q=int(sys.argv[1]); J=[(f'pl_{n}_{v}' if v else f'st_{n}_D',q) for n in ('bio','barrel','vol') for v in ('','add','B')]+[(n if v=='A' else f'st_{n}_{v}',q) for v in 'ABDF' for n in ORDER]
    J=list(dict.fromkeys(J))
    with ThreadPoolExecutor(5) as ex: R=list(ex.map(run,J))
    json.dump(R,open(f'results/study_enc_{q}.json','w'),indent=0); print('ALL DONE')
