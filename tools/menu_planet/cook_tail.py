import sys,glob,os
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0,'G:/mc2-tmp/menu-backdrop-4/wt/tools')  # drive-path: ok operator-run provenance script, paths are the lane layout
os.environ.setdefault('MC2_TEXCONV','A:/Games/mc2-tools/texconv/texconv.exe')  # drive-path: ok operator-run provenance script, paths are the lane layout
from content_pipeline import texcook
import numpy as np
from PIL import Image
out='G:/mc2-tmp/menu-backdrop-4/wt/data/art'  # drive-path: ok operator-run provenance script, paths are the lane layout
def one(p):
    n=os.path.basename(p).replace('carver_','mcl_menu_planet_anim_').replace('.png','.ktx2')
    if os.path.exists(f'{out}/{n}'): return n+' (exists)'
    rgba=np.asarray(Image.open(p).convert('RGBA'))
    h,w=rgba.shape[:2]
    vk,blocks=texcook.encode_levels([rgba],'base_color')
    tmp=f'{out}/{n}.tmp'; open(tmp,'wb').write(texcook.write_ktx2(vk,w,h,blocks))
    if os.path.exists(f'{out}/{n}'): os.remove(tmp)
    else: os.replace(tmp,f'{out}/{n}')
    return n
fs=sorted(glob.glob('G:/mc2-assets-src/nasa-earth/carver-loop/frames/carver_*.png'))[::-1][:12]  # drive-path: ok operator-run provenance script, paths are the lane layout
with ThreadPoolExecutor(6) as ex:
    for n in ex.map(one,fs): print(n,flush=True)
