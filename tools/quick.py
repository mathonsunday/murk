"""quick.py TAG BASE [-b builddir] [key=value]: 33 frames, 3 qualities, about a minute. For ranking ideas only; milestones use run.py."""
import sys; sys.path.insert(0,'tools')
import clips; clips.N=33
import anchor; anchor.N=33
import run; run.N=33; run.QPS=[18,25,32]
import json,os
from clips import *
for n in DEV:
    if not os.path.exists(f'{W}/{n}.q'): open(f'{W}/{n}.q','wb').write(open(f'{W}/{n}.yuv','rb').read(FR*33))
a=sys.argv[1:]; tag=a.pop(0); base=a.pop(0); b='build'; kv=[]
while a:
    x=a.pop(0)
    if x=='-b': b=a.pop(0)
    else: kv.append(x)
o=run.score; run.score=lambda ref,d,s: o(ref.replace('.yuv','.q'),d,s)
r=run.go('q_'+tag,'dev',b,kv)
if base!='-': run.compare(r,'dev','q_'+tag,['q_'+x for x in base.split(',')])
print(tag,'encode %.0fs'%(sum(i['sec'] for i in r)/len(r)))
