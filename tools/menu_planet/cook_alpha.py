# Menu planet loop, alpha pass: carver_NN.png -> RGBA limb frames matched to the STOCK limb tile -> BC7 KTX2 (mip 0 only).
# Usage: py -3 tools/menu_planet/cook_alpha.py   (needs the stock-limb 4x render and the carver frames named below)
# What it does, per frame:
#   * grade: per-channel full-CDF match of the planet interior to the stock tile interior (mean, std and highlight rolloff),
#     then a slight blur so the detail level reads like the stock tile at 1920 (4K keeps the extra resolution);
#   * atmosphere: above each column's limb the alpha and colour follow the stock tile's own vertical haze profile
#     (distance above the limb -> straight RGBA), so the horizon dissolves into the stars exactly as the original does.
import sys,glob,os,threading
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0,'G:/mc2-tmp/menu-backdrop-4/wt/tools')  # drive-path: ok operator-run provenance script, paths are the lane layout
os.environ.setdefault('MC2_TEXCONV','A:/Games/mc2-tools/texconv/texconv.exe')  # drive-path: ok operator-run provenance script, paths are the lane layout
from content_pipeline import texcook
import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter
STOCK='G:/mc2-proofs/menu-backdrop-3/source_stock_planet_limb_4x_gpu_3072x1296.png'  # drive-path: ok operator-run provenance script, paths are the lane layout
SRC='G:/mc2-assets-src/nasa-earth/carver-loop/frames/carver_*.png'  # drive-path: ok operator-run provenance script, paths are the lane layout
out='G:/mc2-tmp/menu-backdrop-4/wt/data/art'  # drive-path: ok operator-run provenance script, paths are the lane layout
dbg='G:/mc2-assets-src/nasa-earth/carver-loop/frames_alpha'  # drive-path: ok operator-run provenance script, paths are the lane layout
SCALE=4.0/2.4          # stock render px per loop px (stock tile 768 wide at 4x, loop 1920 wide over the same 800-unit rect: 2.4 px/unit)
BLUR=float(os.environ.get('MENU_PLANET_BLUR','1.1'))
HAZE_MAX=420           # stock px above the limb the haze profile is sampled to
NQ=2001
CONTRAST=float(os.environ.get('MP_CONTRAST','1.35')); GAMMA=float(os.environ.get('MP_GAMMA','1.15'))
TINT=(0.88,0.95,1.03)
GLOW_FULL=40.0; GLOW_FADE=230.0; GLOW_A=0.85; GLOW_RGB=(78,112,168)

def write_atomic(dest,data):
    # sibling temp file, flushed, then os.replace: a failed or interrupted write never truncates an existing frame
    tmp=f'{dest}.{os.getpid()}.{threading.get_ident()}.tmp'
    try:
        with open(tmp,'wb') as f:
            f.write(data); f.flush(); os.fsync(f.fileno())
        os.replace(tmp,dest)
    except BaseException:
        if os.path.exists(tmp): os.remove(tmp)
        raise

def limb_rows(alpha,th): return np.argmax(alpha>=th,axis=0)

# ---- stock reference: haze profile and interior colour distribution
st=np.asarray(Image.open(STOCK).convert('RGBA')).astype(np.float32)
sL=limb_rows(st[...,3],200)
sH,sW=st.shape[:2]
prof=np.zeros((HAZE_MAX+1,4),np.float32)
for d in range(HAZE_MAX+1):
    v=np.array([st[sL[x]-d,x] for x in range(8,sW-8,4) if sL[x]-d>=0])
    prof[d]=np.median(v,axis=0) if len(v)>16 else prof[d-1]
prof[:,3]/=255.0
for c in range(4): prof[:,c]=gaussian_filter(prof[:,c],2.0)
q=np.linspace(0,100,NQ)
BANDS=[0,100,250,420,600,800,4000]   # stock px below the limb (the stock tile darkens toward its bottom: ocean)
# stock limb curve in loop pixels, per loop column (the loop's own limb is more curved; shift columns to the stock curve)
_lx=np.linspace(0,sW-1,1920)
stock_limb_loop=np.interp(_lx,np.arange(sW),gaussian_filter(sL.astype(np.float32),6.0))/SCALE
stock_bq=[]
for a,b in zip(BANDS[:-1],BANDS[1:]):
    v=np.concatenate([st[min(sL[x]+a,sH):min(sL[x]+b,sH),x,:3] for x in range(0,sW,3)],axis=0)
    stock_bq.append([np.percentile(v[:,c],q) for c in range(3)])

def rekey(rgba):
    rgb=rgba[...,:3].astype(np.float32)
    h,w=rgb.shape[:2]
    # shift each column vertically so the frame's limb follows the stock tile's limb curve (framing matches the original)
    L0=limb_rows(rgb.mean(axis=2)>=95,1).astype(np.float32)
    L0=gaussian_filter(L0,4.0)
    sh=L0-stock_limb_loop                                # >0: move the column up (sub-pixel, mirrored at the bottom edge)
    ry=np.arange(h)[:,None]+sh[None,:]
    ry=np.where(ry>h-1,2*(h-1)-ry,ry); ry=np.clip(ry,0,h-1)
    y0=np.floor(ry).astype(np.int32); fy=(ry-y0)[...,None]; y1=np.minimum(y0+1,h-1)
    t0=np.take_along_axis(rgb,y0[...,None].repeat(3,axis=2),axis=0); t1=np.take_along_axis(rgb,y1[...,None].repeat(3,axis=2),axis=0)
    rgb=t0*(1-fy)+t1*fy
    # limb = first bright row: the source frames carry a dark navy rim a few rows deep that would read as a dark line
    L=limb_rows(rgb.mean(axis=2)>=95,1).astype(np.int32)
    ys=np.arange(h)[:,None]
    depth=(ys-L[None,:]).astype(np.float32)*SCALE     # stock px below the limb
    # banded CDF match (the stock limb band is greyer than its deep interior), blended between band centres
    ctr=np.array([(a+b)/2 for a,b in zip(BANDS[:-1],BANDS[1:])],np.float32)
    g=np.zeros_like(rgb); wsum=np.zeros(rgb.shape[:2],np.float32)
    for bi,(a,b) in enumerate(zip(BANDS[:-1],BANDS[1:])):
        sel=(depth>=a)&(depth<b)
        if sel.sum()<500: continue
        wb=np.clip(1-np.abs(depth-ctr[bi])/(ctr[min(bi+1,len(ctr)-1)]-ctr[max(bi-1,0)]+1e-3)*2,0,1)
        wb=np.where(depth>=ctr[bi],np.clip(1-(depth-ctr[bi])/(ctr[min(bi+1,len(ctr)-1)]-ctr[bi]+1e-3),0,1) if bi<len(ctr)-1 else 1.0,
                    np.clip(1-(ctr[bi]-depth)/(ctr[bi]-ctr[max(bi-1,0)]+1e-3),0,1) if bi>0 else 1.0)
        for c in range(3):
            sq=np.percentile(rgb[...,c][sel],q)
            g[...,c]+=wb*np.interp(rgb[...,c],sq,stock_bq[bi][c])
        wsum+=wb
    g=np.where(wsum[...,None]>1e-3,g/np.maximum(wsum[...,None],1e-3),rgb)
    g=gaussian_filter(g,(BLUR,BLUR,0))
    # deep-blue pass: the stock planet reads deep blue with bright cloud masses over darker gaps. Contrast about the local mean,
    # darker and bluer with depth (footage texture kept; only tone moves). Weight ramps in over the first ~120 stock px.
    wd=np.clip((depth-40)/160.0,0,1)[...,None]
    lum=g.mean(axis=2,keepdims=True); loc=gaussian_filter(lum,(40,40,0))
    g2=loc+(g-loc)*CONTRAST+(lum-loc)*0   # contrast on chroma+luma around the local mean
    g2=g2*np.array(TINT,np.float32)
    g2=255*np.power(np.clip(g2,0,255)/255.0,GAMMA)
    g=g*(1-wd)+g2*wd
    dist=(L[None,:]-ys).astype(np.float32)*SCALE       # stock px above the limb (<=0 inside the planet)
    di=np.clip(np.round(dist),0,HAZE_MAX).astype(np.int32)
    pa=prof[di,3]; pc=prof[di,:3]
    # atmosphere glow: a lighter, bluer strip that stays opaque (dims the stars just above the limb) and fades up into the sky
    gl=np.clip(1-(dist-GLOW_FULL)/(GLOW_FADE-GLOW_FULL),0,1); gl=gl*gl*(3-2*gl)
    pa=np.maximum(pa,gl*GLOW_A)
    wg=(gl*0.55)[...,None]
    pc=pc*(1-wg)+np.array(GLOW_RGB,np.float32)*wg
    above=dist>0
    t=np.clip(1.0-dist/6.0,0,1)                         # cross-fade the first stock px so the planet meets the haze without a seam
    A=np.where(above,np.maximum(pa,t),1.0)
    Cc=np.where(above[...,None],pc*(1-t[...,None])+g*t[...,None],g)
    A=np.where(dist>=HAZE_MAX,0,A); A=np.where(A<0.004,0,A)
    return np.dstack([np.clip(Cc,0,255),A*255]).round().astype(np.uint8)

def gpu_bc7(rgba):
    # Same texconv BC7_UNORM settings as texcook._texconv_level (full quality, no quick mode) but on the GPU: ~0.3 s a frame, not minutes.
    import subprocess,tempfile
    sys.path.insert(0,'G:/mc2-tmp/menu-backdrop-4/wt/scripts')  # drive-path: ok operator-run provenance script, paths are the lane layout
    import console_child
    from pathlib import Path
    h,w=rgba.shape[:2]
    with tempfile.TemporaryDirectory(prefix='mc2tex-menuplanet-') as d:
        d=Path(d); Image.fromarray(rgba,'RGBA').save(d/'level.png')
        # background-launch: allow offline texconv encoder (MC2_TEXCONV), never the game
        subprocess.run([os.environ['MC2_TEXCONV'],'-nologo','-y','-dx10','--ignore-srgb','-m','1','-f','BC7_UNORM','-ft','dds','-o',str(d),str(d/'level.png')],check=True,capture_output=True,**console_child.child_kwargs(redirected=True))
        data=(d/'level.dds').read_bytes()
    assert data[:4]==b'DDS ' and data[84:88]==b'DX10'
    blocks=data[148:]; assert len(blocks)==((w+3)//4)*((h+3)//4)*16
    return texcook.VK_BC7_UNORM,[blocks]
def one(p):
    rgba=rekey(np.asarray(Image.open(p).convert('RGBA')))
    n=os.path.basename(p)
    Image.fromarray(rgba,'RGBA').save(f'{dbg}/{n}')
    vk,blocks=gpu_bc7(rgba)
    h,w=rgba.shape[:2]
    n=n.replace('carver_','mcl_menu_planet_anim_').replace('.png','.ktx2')
    write_atomic(f'{out}/{n}',texcook.write_ktx2(vk,w,h,blocks)); return n
if __name__=='__main__':
    os.makedirs(dbg,exist_ok=True)
    fs=sorted(glob.glob(SRC))
    if os.environ.get('MP_ONE'): fs=fs[:1]
    with ThreadPoolExecutor(2) as ex:
        for n in ex.map(one,fs): print(n,flush=True)
