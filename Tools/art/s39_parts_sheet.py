import os
from PIL import Image, ImageDraw
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
names = ["skin","light","mid","dark","red","green","yellow"]
tiles = []
for nm in names:
    for tag in ("f","b"):
        p = os.path.join(OUT, "cls_%s_%s.png" % (nm, tag))
        if os.path.exists(p): tiles.append((nm+"_"+tag, p))
w, h = 620, 760
cols = 4
rows = (len(tiles)+cols-1)//cols
sheet = Image.new("RGB", (w*cols, h*rows), (16,16,18))
d = ImageDraw.Draw(sheet)
for i,(lbl,p) in enumerate(tiles):
    im = Image.open(p).convert("RGB")
    x=(i%cols)*w; y=(i//cols)*h
    sheet.paste(im,(x,y))
    d.rectangle([x+4,y+4,x+4+len(lbl)*8,y+22], fill=(0,0,0))
    d.text((x+8,y+7), lbl, fill=(255,255,0))
q = os.path.join(OUT, "cls_parts_sheet.png")
sheet.save(q, optimize=True)
print("OK", q, sheet.size)
