import os, glob, json
from PIL import Image, ImageDraw
OUT = r"E:\gameset\Art\TripoAssets\S39\strip\isl_sheet"
files = sorted(glob.glob(os.path.join(OUT, "i*_f.png")))
order = json.load(open(os.path.join(OUT, "order.json")))
cols, rows = 5, 6
w, h = 420, 520
sheet = Image.new("RGB", (w*cols, h*rows), (20,20,22))
d = ImageDraw.Draw(sheet)
for idx, f in enumerate(files[:30]):
    im = Image.open(f).convert("RGB")
    x = (idx % cols) * w; y = (idx // cols) * h
    sheet.paste(im, (x, y))
    label = "i%02d v=%d" % (order[idx]["k"], order[idx]["verts"])
    d.rectangle([x+4, y+4, x+4+len(label)*7, y+20], fill=(0,0,0))
    d.text((x+7, y+6), label, fill=(255,255,0))
p = os.path.join(OUT, "sheet_front.png")
sheet.save(p)
print("DSHCONTACT", p, sheet.size)
