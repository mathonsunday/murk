"""Clip preparation. DEV is the quick set, USED is everything that may be looked at and tuned on.
Test clips are not listed here: tools/release.py draws and downloads them after the code is frozen."""
import hashlib, os, subprocess, json
E=os.path.expanduser('~/Documents/robotics-sandbox/.pixi/envs/ros/bin/')
SRC=os.path.expanduser('~/Documents/Codex/2026-12-27/you/outputs/Fieldwork/.tmp/board/')
W=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','work')
NAMES=['redhead-larvacean','barrel','woolly-siphonophore','angler-siphonophore','red-siphonophore','bomber-worm','bio','occ','abyssal-comb-jelly','vol','predatory-tunicate']
ORDER=sorted(NAMES,key=lambda n:hashlib.sha256(n.encode()).hexdigest())
DEV,USED=ORDER[:5],ORDER
class NoShot(Exception): pass
WI,HE,N=960,512,97
FR=WI*HE*3//2
def cuts(src):
    # Times where the picture changes abruptly, so no clip contains an edit.
    r=subprocess.run([E+'ffmpeg','-hide_banner','-i',src,'-vf',"scale=480:-2,select='gt(scene,0.12)',showinfo",'-f','null','-'],capture_output=True,text=True).stderr
    return [float(l.split('pts_time:')[1].split()[0]) for l in r.splitlines() if 'pts_time:' in l]
def prep(n,src):
    """Cut N frames from the middle of the longest uncut shot. NoShot is raised only for reasons that do not depend on how any codec does."""
    import numpy as np
    o=f'{W}/{n}.yuv'; os.makedirs(W,exist_ok=True)
    p=json.loads(subprocess.run([E+'ffprobe','-v','error','-select_streams','v:0','-show_entries','stream=r_frame_rate:format=duration','-of','json',src],capture_output=True,text=True).stdout)
    a,b=map(int,p['streams'][0]['r_frame_rate'].split('/')); fps=a/b; c=[0]+cuts(src)+[float(p['format']['duration'])]
    s,e=max(((x,y) for x,y in zip(c,c[1:])),key=lambda t:t[1]-t[0])
    if e-s<=N/fps+0.1: raise NoShot(f'no uncut shot of {N} frames')
    st=(s+e)/2-N/2/fps
    r=subprocess.run([E+'ffmpeg','-v','error','-y','-ss',f'{st:.4f}','-i',src,'-frames:v',str(N),'-vf',f'scale={WI}:-2:flags=lanczos,crop={WI}:{HE}','-pix_fmt','yuv420p','-f','rawvideo',o])
    if r.returncode or os.path.getsize(o)!=FR*N: raise NoShot('could not be cut to the test size')
    f=np.fromfile(o,np.uint8).reshape(N,FR)[::16,:WI*HE].astype(int)
    if np.abs(np.diff(f,axis=0)).mean()<0.25: raise NoShot('a still picture')
    return dict(start=round(st,3),fps=p['streams'][0]['r_frame_rate'],yuv=hashlib.sha256(open(o,'rb').read()).hexdigest()[:16])
if __name__=='__main__':
    for n in USED: print(n,prep(n,SRC+n+'.mp4'))
