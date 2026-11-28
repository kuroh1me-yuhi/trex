import glob, os
from PIL import Image
R=r"E:\ResourceLibrary\materials"
names=["acg_Metal021_2K","acg_Metal041B_2K","acg_Facade001_2K","acg_Concrete034_2K","acg_Concrete049_2K","acg_Facade009_2K","acg_Metal064_2K","acg_Bricks105_2K"]
W=256
sheet=Image.new("RGB",(W*4,W*2),(0,0,0))
for i,n in enumerate(names):
    hits=glob.glob(os.path.join(R,n,"*_Color.jpg"))
    if not hits: print("none",n); continue
    im=Image.open(hits[0]).convert("RGB").resize((W,W))
    sheet.paste(im,((i%4)*W,(i//4)*W))
    print(i,n, sum(im.resize((1,1)).getpixel((0,0))))
sheet.save(r"E:\gameset\Tools\art\endfield\_cache\cands.png")
