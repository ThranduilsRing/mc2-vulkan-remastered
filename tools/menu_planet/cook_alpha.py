# Menu planet loop, alpha pass: carver_NN.png (sky already navy 17,30,70) -> straight-alpha limb frames -> BC7 KTX2.
# The sky becomes transparent so the stock stars and moon show through; the atmosphere rim gets a soft alpha ramp
# derived from the distance of each pixel from the sky colour (no straight keyed edge). Mip 0 only (menu path loads DontShrink).
import sys,glob,os
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0,'G:/mc2-tmp/menu-backdrop-4/wt/tools')  # drive-path: ok operator-run provenance script, paths are the lane layout
os.environ.setdefault('MC2_TEXCONV','A:/Games/mc2-tools/texconv/texconv.exe')  # drive-path: ok operator-run provenance script, paths are the lane layout
from content_pipeline import texcook
import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter
SKY=np.array([17,30,70],np.float32); FULL=105.0; HALO_Y=11.0; HALO_X=3.0; HALO_GAIN=0.55   # colour distance at which the rim is fully opaque
out='G:/mc2-tmp/menu-backdrop-4/wt/data/art'  # drive-path: ok operator-run provenance script, paths are the lane layout
dbg='G:/mc2-assets-src/nasa-earth/carver-loop/frames_alpha'  # drive-path: ok operator-run provenance script, paths are the lane layout
os.makedirs(dbg,exist_ok=True)
def rekey(rgba):
    rgb=rgba[...,:3].astype(np.float32)
    d=np.linalg.norm(rgb-SKY,axis=2)
    a=np.clip(d/FULL,0,1); a=a*a*(3-2*a)
    a=gaussian_filter(a,0.8); a[d<2.0]=0
    a=np.where(a<0.01,0,a)
    c=SKY+(rgb-SKY)/np.maximum(a,1e-3)[...,None]
    c=np.clip(c,0,255); c[a<0.05]=(105,150,215)   # transparent texels carry glow colour so filtering never darkens the rim
    # Atmospheric haze: the planet alpha spread upward by a wide gaussian, coloured by the nearby rim, so the horizon dissolves into
    # space over ~HALO px like the stock limb tile instead of ending in a crisp blue line.
    sg=(HALO_Y,HALO_X)
    pm=gaussian_filter(c*a[...,None],(HALO_Y,HALO_X,0)); ab=gaussian_filter(a,sg)
    hc=pm/np.maximum(ab,1e-4)[...,None]
    h=np.clip(ab*HALO_GAIN,0,1)
    ao=a+(1-a)*h
    co=(c*a[...,None]+hc*((1-a)*h)[...,None])/np.maximum(ao,1e-4)[...,None]
    co=np.clip(co,0,255); ao=np.where(ao<0.004,0,ao)
    return np.dstack([co,ao*255]).round().astype(np.uint8)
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
    h,w=rgba.shape[:2]
    vk,blocks=gpu_bc7(rgba)
    n=n.replace('carver_','mcl_menu_planet_anim_').replace('.png','.ktx2')
    open(f'{out}/{n}','wb').write(texcook.write_ktx2(vk,w,h,blocks)); return n
fs=sorted(glob.glob('G:/mc2-assets-src/nasa-earth/carver-loop/frames/carver_*.png'))  # drive-path: ok operator-run provenance script, paths are the lane layout
with ThreadPoolExecutor(2) as ex:
    for n in ex.map(one,fs): print(n,flush=True)
