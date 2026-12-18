# Carver V planet loop: NASA Earth footage (day-2017, ISS, 138.3-146.3 s) -> 36 RGBA frames 1920x780 shaped to the stock limb tile.
import subprocess,sys,os,glob,numpy as np
sys.path.insert(0,'scripts')
import console_child
from PIL import Image
SRC='G:/mc2-assets-src/nasa-earth/earth-day-2017/original.webm'  # drive-path: ok operator-run provenance script, paths are the lane layout
T0=138.3; L=6.0; X=2.0; N=36; W,H=1920,780; Y0=53; CH=1555
raw='G:/mc2-tmp/menu-backdrop-4/raw'; os.makedirs(raw,exist_ok=True)  # drive-path: ok operator-run provenance script, paths are the lane layout
if not glob.glob(raw+'/r_*.png'):
    subprocess.run(['ffmpeg','-v','error','-ss',str(T0),'-t',str(L+X+0.1),'-i',SRC,'-vf',f'fps=30000/1001,crop=3840:{CH}:0:{Y0},scale={W}:{H}:flags=area','-pix_fmt','rgb24',raw+'/r_%04d.png'],check=True,**console_child.child_kwargs())
fps=30000/1001
fs=sorted(glob.glob(raw+'/r_*.png'))
def src(t):
    i=min(len(fs)-1,max(0,int(round(t*fps)))); return np.asarray(Image.open(fs[i]).convert('RGB'),np.float32)
def smooth(x): return x*x*(3-2*x)
frames=[]
for k in range(N):
    t=k*L/N
    if t>=X: f=src(t)
    else:
        w=smooth(t/X); f=src(L+t)*(1-w)+src(t)*w
    frames.append(f)
# colour grade to the stock limb: per-channel quantile map (ref = stock limb below the horizon), strength .85
st=np.asarray(Image.open('G:/mc2-proofs/menu-backdrop-3/source_stock_planet_limb_4x_gpu_3072x1296.png').convert('RGB'),np.float32)[400:]  # drive-path: ok operator-run provenance script, paths are the lane layout
ref=frames[0][300:]
q=np.linspace(0,100,101)
lut=[]
for c in range(3):
    a=np.percentile(ref[...,c],q); b=np.percentile(st[...,c],q)
    lut.append((a,b))
def grade(f,strength=0.85):
    o=np.empty_like(f)
    for c in range(3):
        a,b=lut[c]; g=np.interp(f[...,c],a,b); o[...,c]=f[...,c]*(1-strength)+g*strength
    return np.clip(o,0,255)
out='G:/mc2-assets-src/nasa-earth/carver-loop/frames'  # drive-path: ok operator-run provenance script, paths are the lane layout
for k,f in enumerate(frames):
    g=grade(f); mx=f.max(2)
    al=np.clip((mx-8)/28,0,1); al=al*al*(3-2*al)
    rgba=np.dstack([g,al*255]).astype(np.uint8)
    Image.fromarray(rgba,'RGBA').save(f'{out}/carver_{k:02d}.png')
print('done',len(frames))
