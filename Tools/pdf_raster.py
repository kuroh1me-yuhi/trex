"""Minimal PDF page rasterizer (paths + images) using Pillow.

Supports the subset produced by "Microsoft: Print to PDF" (vector glyph outlines):
  cm q Q rg g k K m l c v y h re f f* S s n W W* Do BT ET Tf Tj
Not a full renderer: no text, no shading, no clipping beyond bounding box, no non-axis images.
"""
import re
import sys
import zlib
import math
import os

from PIL import Image, ImageDraw

WS = b"\x00\t\n\x0c\r "
DELIM = b"()<>[]{}/%"


class PDF:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        self.objs = {}
        for m in re.finditer(rb"(?<![0-9])(\d+)\s+(\d+)\s+obj\b", self.data):
            num = int(m.group(1))
            self.objs[num] = m.end()
        self._cache = {}

    def body(self, num):
        start = self.objs[num]
        end = self.data.find(b"endobj", start)
        return self.data[start:end]

    def stream(self, num):
        if num in self._cache:
            return self._cache[num]
        b = self.body(num)
        i = b.find(b"stream")
        if i < 0:
            return None
        s = i + 6
        while s < len(b) and b[s] in b"\r\n":
            s += 1
        e = b.rfind(b"endstream")
        raw = b[s:e]
        hdr = b[:i]
        if b"FlateDecode" in hdr:
            try:
                raw = zlib.decompress(raw)
            except Exception:
                try:
                    raw = zlib.decompressobj().decompress(raw)
                except Exception:
                    return None
        self._cache[num] = raw
        return raw

    def dict_of(self, num):
        return self.body(num).decode("latin-1")

    def resolve(self, ref):
        m = re.match(r"\s*(\d+)\s+0\s+R", ref)
        return int(m.group(1)) if m else None


def tokens(buf):
    i, n = 0, len(buf)
    while i < n:
        c = buf[i : i + 1]
        if c in (b"",):
            break
        if c in b" \t\r\n\x00\x0c":
            i += 1
            continue
        if c == b"%":
            j = buf.find(b"\n", i)
            i = n if j < 0 else j + 1
            continue
        if c == b"(":
            depth, j, out = 1, i + 1, bytearray()
            while j < n:
                ch = buf[j : j + 1]
                if ch == b"\\":
                    nxt = buf[j + 1 : j + 2]
                    mapping = {b"n": b"\n", b"r": b"\r", b"t": b"\t", b"b": b"\b", b"f": b"\f"}
                    if nxt in mapping:
                        out += mapping[nxt]
                        j += 2
                    elif nxt.isdigit():
                        oct_digits = b""
                        k = j + 1
                        while k < n and len(oct_digits) < 3 and buf[k : k + 1].isdigit():
                            oct_digits += buf[k : k + 1]
                            k += 1
                        out.append(int(oct_digits, 8) & 0xFF)
                        j = k
                    else:
                        out += nxt
                        j += 2
                    continue
                if ch == b"(":
                    depth += 1
                elif ch == b")":
                    depth -= 1
                    if depth == 0:
                        j += 1
                        break
                out += ch
                j += 1
            i = j
            yield ("str", bytes(out))
            continue
        if c == b"<":
            if buf[i : i + 2] == b"<<":
                yield ("op", b"<<")
                i += 2
                continue
            j = buf.find(b">", i)
            hexs = re.sub(rb"[^0-9A-Fa-f]", b"", buf[i + 1 : j])
            if len(hexs) % 2:
                hexs += b"0"
            yield ("str", bytes.fromhex(hexs.decode("ascii")))
            i = j + 1
            continue
        if c == b">":
            if buf[i : i + 2] == b">>":
                yield ("op", b">>")
                i += 2
                continue
            i += 1
            continue
        if c == b"/":
            j = i + 1
            while j < n and buf[j : j + 1] not in WS and buf[j : j + 1] not in DELIM:
                j += 1
            yield ("name", buf[i + 1 : j].decode("latin-1"))
            i = j
            continue
        if c in b"[]{}":
            yield ("op", c)
            i += 1
            continue
        j = i
        while j < n and buf[j : j + 1] not in WS and buf[j : j + 1] not in DELIM:
            j += 1
        word = buf[i:j]
        i = j
        if not word:
            i += 1
            continue
        try:
            yield ("num", float(word))
            continue
        except ValueError:
            pass
        if word == b"ID":
            # inline image: skip to EI
            k = buf.find(b"EI", i)
            i = k + 2 if k > 0 else n
            yield ("op", b"EI")
            continue
        yield ("op", word)


def mat_mul(a, b):
    a0, a1, a2, a3, a4, a5 = a
    b0, b1, b2, b3, b4, b5 = b
    return (
        a0 * b0 + a1 * b2,
        a0 * b1 + a1 * b3,
        a2 * b0 + a3 * b2,
        a2 * b1 + a3 * b3,
        a4 * b0 + a5 * b2 + b4,
        a4 * b1 + a5 * b3 + b5,
    )


def apply(m, x, y):
    return (m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5])


def flatten(cur, pts, steps=6):
    x0, y0 = cur
    x1, y1, x2, y2, x3, y3 = pts
    for k in range(1, steps + 1):
        t = k / steps
        mt = 1 - t
        x = mt**3 * x0 + 3 * mt**2 * t * x1 + 3 * mt * t**2 * x2 + t**3 * x3
        y = mt**3 * y0 + 3 * mt**2 * t * y1 + 3 * mt * t**2 * y2 + t**3 * y3
        yield (x, y)


def flatten_q(cur, ctrl, end, steps=6):
    x0, y0 = cur
    x1, y1 = ctrl
    x2, y2 = end
    for k in range(1, steps + 1):
        t = k / steps
        mt = 1 - t
        yield (mt**2 * x0 + 2 * mt * t * x1 + t**2 * x2, mt**2 * y0 + 2 * mt * t * y1 + t**2 * y2)


class Renderer:
    def __init__(self, pdf, page_w, page_h, scale, supersample=2):
        self.pdf = pdf
        self.pw, self.ph = page_w, page_h
        self.scale = scale * supersample
        self.img = Image.new("RGB", (int(page_w * self.scale), int(page_h * self.scale)), "white")
        self.draw = ImageDraw.Draw(self.img)

    def px(self, x, y):
        return (x * self.scale, (self.ph - y) * self.scale)

    def run(self, content):
        ctm = (1, 0, 0, 1, 0, 0)
        stack = []
        fill = (0.0, 0.0, 0.0)
        stroke = (0.0, 0.0, 0.0)
        lw = 1.0
        operands = []
        subpaths = []
        cur = None
        start = None
        ops_seen = {}

        def newpath():
            nonlocal subpaths, cur, start
            subpaths = []
            cur = None
            start = None

        for kind, val in tokens(content):
            if kind in ("num", "str", "name"):
                operands.append((kind, val))
                continue
            if kind == "op" and val in (b"<<", b">>", b"[", b"]", b"{"):
                continue
            op = val
            ops_seen[op] = ops_seen.get(op, 0) + 1

            def nums(k=None):
                vals = [v for kk, v in operands if kk == "num"]
                return vals if k is None else vals[-k:]

            if op == b"q":
                stack.append((ctm, fill, stroke, lw))
            elif op == b"Q":
                if stack:
                    ctm, fill, stroke, lw = stack.pop()
            elif op == b"cm":
                v = nums(6)
                if len(v) == 6:
                    ctm = mat_mul(tuple(v), ctm)
            elif op == b"rg":
                v = nums(3)
                if len(v) == 3:
                    fill = tuple(v)
            elif op == b"g":
                v = nums(1)
                if v:
                    fill = (v[0],) * 3
            elif op == b"k":
                v = nums(4)
                if len(v) == 4:
                    c, m_, y_, kk = v
                    fill = ((1 - c) * (1 - kk), (1 - m_) * (1 - kk), (1 - y_) * (1 - kk))
            elif op == b"RG":
                v = nums(3)
                if len(v) == 3:
                    stroke = tuple(v)
            elif op == b"G":
                v = nums(1)
                if v:
                    stroke = (v[0],) * 3
            elif op == b"K":
                v = nums(4)
                if len(v) == 4:
                    c, m_, y_, kk = v
                    stroke = ((1 - c) * (1 - kk), (1 - m_) * (1 - kk), (1 - y_) * (1 - kk))
            elif op == b"w":
                v = nums(1)
                if v:
                    lw = v[0]
            elif op == b"m":
                v = nums(2)
                if len(v) == 2:
                    cur = (v[0], v[1])
                    start = cur
                    subpaths.append([cur])
            elif op == b"l":
                v = nums(2)
                if len(v) == 2:
                    cur = (v[0], v[1])
                    if subpaths:
                        subpaths[-1].append(cur)
            elif op == b"c":
                v = nums(6)
                if len(v) == 6 and cur and subpaths:
                    pts = list(flatten(cur, tuple(v)))
                    subpaths[-1].extend(pts)
                    cur = pts[-1]
            elif op in (b"v", b"y"):
                v = nums(4)
                if len(v) == 4 and cur and subpaths:
                    if op == b"v":
                        c1, c2 = cur, (v[0], v[1])
                        end = (v[2], v[3])
                    else:
                        c1 = (v[0], v[1])
                        c2 = end = (v[2], v[3])
                    pts = list(flatten(cur, (c1[0], c1[1], c2[0], c2[1], end[0], end[1])))
                    subpaths[-1].extend(pts)
                    cur = end
            elif op == b"h":
                if subpaths and start is not None:
                    subpaths[-1].append(start)
                    cur = start
            elif op == b"re":
                v = nums(4)
                if len(v) == 4:
                    x, y, w, h = v
                    subpaths.append([(x, y), (x + w, y), (x + w, y + h), (x, y + h), (x, y)])
                    cur = (x, y)
                    start = cur
            elif op in (b"f", b"f*", b"F", b"b", b"b*", b"B", b"B*"):
                self._fill(subpaths, ctm, fill)
                if op in (b"b", b"b*", b"B", b"B*"):
                    self._stroke(subpaths, ctm, stroke, lw)
                newpath()
            elif op in (b"S", b"s"):
                self._stroke(subpaths, ctm, stroke, lw)
                newpath()
            elif op == b"n":
                newpath()
            elif op == b"Do":
                names = [v for kk, v in operands if kk == "name"]
                if names:
                    self._image(names[0], ctm)
            elif op in (b"W", b"W*"):
                pass
            elif op in (b"BT", b"ET", b"Tf", b"Td", b"TD", b"Tm", b"Tj", b"TJ", b"Tc", b"Tw", b"Tz", b"TL", b"Ts", b"'", b'"', b"Tr"):
                pass
            operands = []
        return ops_seen

    def _fill(self, subpaths, ctm, color):
        if not subpaths:
            return
        rgb = tuple(max(0, min(255, int(round(c * 255)))) for c in color)
        drawn = []
        for sp in subpaths:
            if len(sp) < 3:
                continue
            drawn.append([self.px(*apply(ctm, x, y)) for x, y in sp])
        if not drawn:
            return
        xs = [p[0] for sp in drawn for p in sp]
        ys = [p[1] for sp in drawn for p in sp]
        box = (int(min(xs)) - 1, int(min(ys)) - 1, int(max(xs)) + 2, int(max(ys)) + 2)
        box = (
            max(0, box[0]),
            max(0, box[1]),
            min(self.img.width, box[2]),
            min(self.img.height, box[3]),
        )
        if box[2] <= box[0] or box[3] <= box[1]:
            return
        w, h = box[2] - box[0], box[3] - box[1]
        if len(drawn) == 1:
            self.draw.polygon(drawn[0], fill=rgb)
            return
        # even-odd: XOR each subpath
        import numpy as np

        acc = np.zeros((h, w), dtype=bool)
        for sp in drawn:
            tmp = Image.new("1", (w, h), 0)
            ImageDraw.Draw(tmp).polygon([(x - box[0], y - box[1]) for x, y in sp], fill=1)
            acc ^= np.asarray(tmp, dtype=bool)
        mask = Image.fromarray(acc.astype(np.uint8) * 255, mode="L")
        self.img.paste(rgb, box, mask)

    def _stroke(self, subpaths, ctm, color, lw):
        if not subpaths:
            return
        rgb = tuple(max(0, min(255, int(round(c * 255)))) for c in color)
        w = max(1, int(round(lw * self.scale * math.hypot(ctm[0], ctm[1]))))
        for sp in subpaths:
            if len(sp) < 2:
                continue
            pts = [self.px(*apply(ctm, x, y)) for x, y in sp]
            self.draw.line(pts, fill=rgb, width=w, joint="curve")

    def _image(self, name, ctm):
        num = self.res_map.get(name)
        if not num:
            return
        raw = self.pdf.stream(num)
        if raw is None:
            return
        hdr = self.pdf.body(num)
        if b"DCTDecode" not in hdr:
            return
        import io

        try:
            im = Image.open(io.BytesIO(raw))
            im.load()
        except Exception:
            return
        im = im.convert("RGB")
        # unit square -> device
        corners = [apply(ctm, 0, 0), apply(ctm, 1, 0), apply(ctm, 1, 1), apply(ctm, 0, 1)]
        xs = [c[0] for c in corners]
        ys = [c[1] for c in corners]
        x0, x1 = min(xs), max(xs)
        y0, y1 = min(ys), max(ys)
        px0, py0 = self.px(x0, y1)
        px1, py1 = self.px(x1, y0)
        px0, px1 = int(round(px0)), int(round(px1))
        py0, py1 = int(round(py0)), int(round(py1))
        if px1 <= px0 or py1 <= py0:
            return
        # determine orientation: where does image's (0,0) corner land?
        img00 = self.px(*apply(ctm, 0, 0))
        img01 = self.px(*apply(ctm, 0, 1))
        flip_v = img01[1] < img00[1]
        flip_h = apply(ctm, 1, 0)[0] < apply(ctm, 0, 0)[0]
        if flip_v:
            im = im.transpose(Image.FLIP_TOP_BOTTOM)
        if flip_h:
            im = im.transpose(Image.FLIP_LEFT_RIGHT)
        im = im.resize((px1 - px0, py1 - py0), Image.LANCZOS)
        self.img.paste(im, (px0, py0))


def build_res_map(pdf, page_obj):
    d = pdf.dict_of(page_obj)
    m = re.search(r"/Resources\s+(\d+)\s+0\s+R", d)
    if m:
        res = pdf.dict_of(int(m.group(1)))
    else:
        res = d
    out = {}
    for nm, num in re.findall(r"/([A-Za-z0-9#_.+-]+)\s+(\d+)\s+0\s+R", res):
        out[nm] = int(num)
    return out


def page_list(pdf):
    root = re.search(r"/Root\s+(\d+)\s+0\s+R", pdf.data.decode("latin-1"))
    cat = pdf.dict_of(int(root.group(1)))
    pages_ref = int(re.search(r"/Pages\s+(\d+)\s+0\s+R", cat).group(1))
    pd = pdf.dict_of(pages_ref)
    kids = [int(x) for x in re.findall(r"(\d+)\s+0\s+R", pd)]
    pages = []
    for k in kids:
        kd = pdf.dict_of(k)
        if "/Kids" in kd:
            pages.extend(int(x) for x in re.findall(r"(\d+)\s+0\s+R", kd))
        else:
            pages.append(k)
    return pages


def render(path, outdir, dpi=200, supersample=2, pages=None):
    pdf = PDF(path)
    os.makedirs(outdir, exist_ok=True)
    plist = page_list(pdf)
    scale = dpi / 72.0
    outs = []
    for idx, pnum in enumerate(plist, 1):
        if pages and idx not in pages:
            continue
        d = pdf.dict_of(pnum)
        mb = re.search(r"/MediaBox\s*\[([^\]]+)\]", d)
        vals = [float(v) for v in mb.group(1).split()]
        w, h = vals[2] - vals[0], vals[3] - vals[1]
        contents = re.search(r"/Contents\s*\[([^\]]+)\]", d)
        if contents:
            cnums = [int(x) for x in re.findall(r"(\d+)\s+0\s+R", contents.group(1))]
        else:
            cnums = [int(re.search(r"/Contents\s+(\d+)\s+0\s+R", d).group(1))]
        r = Renderer(pdf, w, h, scale, supersample)
        r.res_map = build_res_map(pdf, pnum)
        ops = {}
        for cn in cnums:
            s = pdf.stream(cn)
            if s:
                seen = r.run(s)
                for k, v in seen.items():
                    ops[k] = ops.get(k, 0) + v
        if supersample > 1:
            r.img = r.img.resize((int(w * scale), int(h * scale)), Image.LANCZOS)
        out = os.path.join(outdir, f"page{idx}_{dpi}dpi.png")
        r.img.save(out)
        outs.append(out)
        print(f"page {idx}: {w}x{h}pt -> {r.img.size} ops={ {k.decode('latin-1'): v for k, v in sorted(ops.items())} }")
    return outs


if __name__ == "__main__":
    path = sys.argv[1]
    outdir = sys.argv[2]
    dpi = int(sys.argv[3]) if len(sys.argv) > 3 else 200
    render(path, outdir, dpi=dpi, supersample=2)
