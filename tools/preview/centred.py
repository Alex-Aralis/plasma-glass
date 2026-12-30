# centred.py GAP NONE.png LIT.png...: where the drawing sits in what's lit on the panel (panel.sh pictures of the same strip at the
# screen's bottom, one with nothing open, one per open item). GAP: device px below the panel (8; 0 docked);
# SCALE in the environment, 1.1 by default. The lit part comes from
# the difference, the icon from the unlit picture, to fractions of a pixel by how strong its outermost row or column is
import os, sys, numpy as np
from PIL import Image
S=float(os.environ.get('SCALE','1.1')); T=round(32*S)-(sys.argv[1]=="0")
load=lambda p: np.asarray(Image.open(p).convert('RGB')).astype(float)
gap=int(sys.argv[1]); base=load(sys.argv[2]); H=base.shape[0]; y1=H-gap; y0=y1-T
def edges(p):  # first and last position where the profile is ink
    on=np.flatnonzero(p>0.18); i,j=on[0],on[-1]
    return i+1-min(1,p[i]), j+min(1,p[j])
for f in sys.argv[3:]:
    a=load(f); d=(a-base).mean(2)[y0+3:y1-3]
    on=np.flatnonzero(np.median(d,0)>10)
    if not len(on): print(f,'nothing lit'); continue
    r=max(np.split(on,np.flatnonzero(np.diff(on)>10)+1),key=len); x0,x1=r[0],r[-1]+1
    if gap and x0<20: x0=round(8*S)  # at the panel's ends from the glass's edge, whose first pixel is too faint to tell
    if gap and x1>base.shape[1]-20: x1=base.shape[1]-round(8*S)
    m=5 if gap and (x0<20 or x1>base.shape[1]-20) else 0  # the round end's curve
    a0,b0=x0+(m if x0<20 else 0),x1-(m if x1>base.shape[1]-20 else 0)
    box=base[y0+6:y1-6,a0:b0].mean(2); bg=np.median(np.concatenate([box[:, :3],box[:, -3:]],1)); ink=np.clip((box-bg)/(np.percentile(box,99.5)-bg),0,1)
    cl,cr=edges(ink.max(0)); ct,cb=edges(ink.max(1)); l=cl+a0-x0; rr=x1-(cr+a0); t=ct+6; b=T-(cb+6)
    # the middle of what's lit is its centre of area: a round end has less to it than a straight side
    D=(a-base).mean(2)[y0:y1,max(0,x0-1):x1+1]>10; n=m0=0
    for row in D:
        on=np.flatnonzero(row)
        if len(on): n+=on[-1]+1-on[0]; m0+=(on[-1]+1-on[0])*((on[0]+on[-1]+1)/2+max(0,x0-1))
    mid=m0/n; off=(cl+cr)/2+a0-mid
    print(f"{f:14} lit {x1-x0:3} px at {x0:5}  icon {cr-cl:4.1f}x{cb-ct:4.1f}  left {l:4.1f} right {rr:4.1f}  top {t:4.1f} bottom {b:4.1f}   off centre {off:+.1f} across, {(t-b)/2:+.1f} down")
