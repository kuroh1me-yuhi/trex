"""Split the mixed-orientation glyph layers of 参赛.pdf and render each layer upright."""
import sys, re, os
sys.path.insert(0, r"E:\gameset\Tools")
import pdf_raster as pr
from PIL import Image, ImageDraw
import numpy as np

PDF_PATH = r"C:/Users/user/Desktop/参赛.pdf"
OUT = r"E:\gameset\artifacts\cansai_pages"


def classify(paths_local):
    """Return 'rot' | 'up' | None based on the local bbox of one glyph fill."""
    xs = [p[0] for sp in paths_local for p in sp]
    ys = [p[1] for sp in paths_local for p in sp]
    if not xs:
        return None
    xmin, xmax = min(xs), max(xs)
    w = xmax - xmin
    if w > 40 or (max(ys) - min(ys)) > 40:
        return None  # not a glyph (rect / rule / box)
    if xmin > -0.15 and xmax > 0.4:
        return "rot"   # extends right of anchor -> 180deg rotated
    if xmax < 0.15 and xmin < -0.4:
        return "up"    # extends left of anchor -> upright
    return None


class SplitRenderer(pr.Renderer):
    def __init__(self, *a, mode="all", **kw):
        super().__init__(*a, **kw)
        self.mode = mode

    def _fill(self, subpaths, ctm, color):
        cls = classify(subpaths)
        if self.mode != "all" and cls in ("rot", "up") and cls != self.mode:
            return
        if self.mode == "rot" and cls == "rot":
            # rotate this glyph 180 deg about its local bbox centre so it reads upright
            xs = [p[0] for sp in subpaths for p in sp]
            ys = [p[1] for sp in subpaths for p in sp]
            cx = (min(xs) + max(xs)) / 2.0
            cy = (min(ys) + max(ys)) / 2.0
            subpaths = [[(2 * cx - x, 2 * cy - y) for x, y in sp] for sp in subpaths]
        super()._fill(subpaths, ctm, color)


def render(page_idx, mode, dpi=200):
    pdf = pr.PDF(PDF_PATH)
    plist = pr.page_list(pdf)
    pnum = plist[page_idx - 1]
    d = pdf.dict_of(pnum)
    mb = re.search(r"/MediaBox\s*\[([^\]]+)\]", d)
    vals = [float(v) for v in mb.group(1).split()]
    w, h = vals[2] - vals[0], vals[3] - vals[1]
    m = re.search(r"/Contents\s*\[([^\]]+)\]", d)
    if m:
        cnums = [int(x) for x in re.findall(r"(\d+)\s+0\s+R", m.group(1))]
    else:
        cnums = [int(re.search(r"/Contents\s+(\d+)\s+0\s+R", d).group(1))]
    r = SplitRenderer(pdf, w, h, dpi / 72.0, 1, mode=mode)
    r.res_map = pr.build_res_map(pdf, pnum)
    for cn in cnums:
        s = pdf.stream(cn)
        if s:
            r.run(s)
    return r.img


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    for i in (1, 2, 3, 4):
        for mode in ("up", "rot"):
            im = render(i, mode, dpi=200)
            p = os.path.join(OUT, f"p{i}_{mode}.png")
            im.save(p)
            print(p, im.size)
