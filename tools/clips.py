"""Prepare clips. The split is by SHA-256 of the clip name, fixed before any footage was viewed."""
import hashlib, os, subprocess, json
E=os.path.expanduser('~/Documents/robotics-sandbox/.pixi/envs/ros/bin/')
SRC=os.path.expanduser('~/Documents/Codex/2026-12-27/you/outputs/Fieldwork/.tmp/board/')
W=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','work')
NAMES=['redhead-larvacean','barrel','woolly-siphonophore','angler-siphonophore','red-siphonophore','bomber-worm','bio','occ','abyssal-comb-jelly','vol','predatory-tunicate']
ORDER=sorted(NAMES,key=lambda n:hashlib.sha256(n.encode()).hexdigest())
DEV,TEST=ORDER[:5],ORDER[5:]
WI,HE,N=960,512,97
FR=WI*HE*3//2
def cuts(n):
    # Frame numbers where the picture changes abruptly, so no clip contains an edit.
    r=subprocess.run([E+'ffmpeg','-hide_banner','-i',SRC+n+'.mp4','-vf',"scale=480:-2,select='gt(scene,0.12)',showinfo",'-f','null','-'],capture_output=True,text=True).stderr
    return [float(l.split('pts_time:')[1].split()[0]) for l in r.splitlines() if 'pts_time:' in l]
def prep(n):
    o=f'{W}/{n}.yuv'
    p=subprocess.run([E+'ffprobe','-v','error','-select_streams','v:0','-show_entries','stream=r_frame_rate,nb_frames','-of','csv=p=0',SRC+n+'.mp4'],capture_output=True,text=True).stdout.strip().split(',')
    a,b=map(int,p[0].split('/')); fps=a/b; dur=int(p[1])/fps
    c=[0]+cuts(n)+[dur]
    s,e=max(((x,y) for x,y in zip(c,c[1:])),key=lambda t:t[1]-t[0])
    st=(s+e)/2-N/2/fps      # middle of the longest uncut shot
    assert e-s>N/fps+0.1,(n,c)
    subprocess.run([E+'ffmpeg','-v','error','-y','-ss',f'{st:.4f}','-i',SRC+n+'.mp4','-frames:v',str(N),'-vf',f'scale={WI}:-2:flags=lanczos,crop={WI}:{HE}','-pix_fmt','yuv420p','-f','rawvideo',o],check=True)
    assert os.path.getsize(o)==FR*N,(n,os.path.getsize(o)/FR)
    return dict(name=n,set='dev' if n in DEV else 'test',start=round(st,3),fps=p[0],shots=len(c)-1,sha=hashlib.sha256(open(o,'rb').read()).hexdigest()[:16])
if __name__=='__main__':
    m=[prep(n) for n in ORDER]
    json.dump(m,open(f'{W}/../results/clips.json','w'),indent=1)
    for x in m: print(x)
