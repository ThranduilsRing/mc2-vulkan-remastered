import sys,glob
from PIL import Image,ImageDraw
pre,t0,step,out=sys.argv[1],float(sys.argv[2]),float(sys.argv[3]),sys.argv[4]
fs=sorted(glob.glob(pre+'*.jpg'))
cols=6;w,h=320,180
rows=(len(fs)+cols-1)//cols
S=Image.new('RGB',(cols*w,rows*h),'black');d=ImageDraw.Draw(S)
for i,f in enumerate(fs):
    im=Image.open(f).resize((w,h));x,y=(i%cols)*w,(i//cols)*h;S.paste(im,(x,y))
    d.text((x+4,y+4),f"{int(t0+i*step)}",fill='yellow')
S.save(out,quality=88)
