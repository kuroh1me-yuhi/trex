import sys, os
sys.path.insert(0, r"E:\gameset\Tools")
from pdf_raster import PDF, page_list, build_res_map, Renderer
from PIL import Image

PDF_PATH = r"C:/Users/user/Desktop/参赛.pdf"
OUT = r"E:\gameset\artifacts\cansai_pages"


def render_page(idx, dpi=300, supersample=1):
    pdf = PDF(PDF_PATH)
    plist = page_list(pdf)
    pnum = plist[idx - 1]
    d = pdf.dict_of(pnum)
    import re
    mb = re.search(r"/MediaBox\s*\[([^\]]+)\]", d)
    vals = [float(v) for v in mb.group(1).split()]
    w, h = vals[2] - vals[0], vals[3] - vals[1]
    m = re.search(r"/Contents\s*\[([^\]]+)\]", d)
    if m:
        cnums = [int(x) for x in re.findall(r"(\d+)\s+0\s+R", m.group(1))]
    else:
        cnums = [int(re.search(r"/Contents\s+(\d+)\s+0\s+R", d).group(1))]
    r = Renderer(pdf, w, h, dpi / 72.0, supersample)
    r.res_map = build_res_map(pdf, pnum)
    for cn in cnums:
        s = pdf.stream(cn)
        if s:
            r.run(s)
    if supersample > 1:
        r.img = r.img.resize((int(w * dpi / 72.0), int(h * dpi / 72.0)), Image.LANCZOS)
    return r.img, w, h


def crop(page, rect_pt, out_name, dpi=300, rotate=0):
    # rect in points with origin at TOP-LEFT of page
    img, w, h = render_page(page, dpi=dpi)
    sc = dpi / 72.0
    x0, y0, x1, y1 = rect_pt
    box = (int(x0 * sc), int(y0 * sc), int(x1 * sc), int(y1 * sc))
    box = (max(0, box[0]), max(0, box[1]), min(img.width, box[2]), min(img.height, box[3]))
    c = img.crop(box)
    if rotate:
        c = c.rotate(rotate, expand=True)
    p = os.path.join(OUT, out_name)
    c.save(p)
    print(p, c.size)
    return p


if __name__ == "__main__":
    page = int(sys.argv[1]); x0, y0, x1, y1 = [float(v) for v in sys.argv[2:6]]
    name = sys.argv[6]; dpi = int(sys.argv[7]) if len(sys.argv) > 7 else 300
    rot = int(sys.argv[8]) if len(sys.argv) > 8 else 0
    crop(page, (x0, y0, x1, y1), name, dpi=dpi, rotate=rot)
