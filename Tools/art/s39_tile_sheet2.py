import os, glob
from PIL import Image, ImageDraw
OUT = r"E:\gameset\Art\TripoAssets\S39\strip\tiles"
for part, rng in [("A", range(0,18)), ("B", range(18,36))]:
    files = []
    for k in rng:
        for tag in ("f","b"):
            p = os.path.join(OUT, "t%02d_%s.png" % (k, tag))
            if os.path.exists(p): files.append(p)
    w, h = 380, 460
    cols = 6
    rows = (len(files)+cols-1)//cols
    sheet = Image.new("RGB", (w*cols, h*rows), (18,18,20))
    d = ImageDraw.Draw(sheet)
    for idx, f in enumerate(files):
        im = Image.open(f).convert("RGB")
        x=(idx%cols)*w; y=(idx//cols)*h
        sheet.paste(im,(x,y))
        lbl = os.path.basename(f).replace(".png","")
        d.rectangle([x+3,y+3,x+3+len(lbl)*7,y+18], fill=(0,0,0))
        d.text((x+6,y+5), lbl, fill=(255,255,0))
    p = os.path.join(OUT, "sheet_%s.png" % part)
    sheet.save(p, optimize=True)
    print("OK", p, sheet.size)
