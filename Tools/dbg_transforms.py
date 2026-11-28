import re, sys
sys.path.insert(0, r"E:\gameset\Tools")
from pdf_raster import PDF, tokens, mat_mul, apply

p = r"C:/Users/user/Desktop/参赛.pdf"
pdf = PDF(p)
cnums = [5, 6, 7, 10]
out = []
for cn in cnums:
    buf = pdf.stream(cn)
    ctm = (1, 0, 0, 1, 0, 0)
    stack = []
    ops = []
    last_cm = None
    subpts = []
    cur = None
    n_fill = 0
    for kind, val in tokens(buf):
        if kind != "op":
            ops.append((kind, val))
            continue
        op = val
        nums = [v for k, v in ops if k == "num"]
        if op == b"cm":
            v = nums[-6:]
            ctm = mat_mul(tuple(v), ctm)
            last_cm = tuple(v)
        elif op == b"q":
            stack.append(ctm)
        elif op == b"Q":
            if stack:
                ctm = stack.pop()
        elif op == b"m":
            cur = (nums[-2], nums[-1]); subpts.append([cur])
        elif op == b"l":
            cur = (nums[-2], nums[-1])
            if subpts: subpts[-1].append(cur)
        elif op == b"c":
            v = nums[-6:]
            cur = (v[4], v[5])
            if subpts: subpts[-1].append(cur)
        elif op in (b"f", b"f*"):
            n_fill += 1
            if subpts:
                pts = [apply(ctm, x, y) for sp in subpts for x, y in sp]
                xs = [q[0] for q in pts]; ys = [q[1] for q in pts]
                bb = (min(xs), min(ys), max(xs), max(ys))
            else:
                bb = (0, 0, 0, 0)
            print(f"f#{n_fill:4d} cm={last_cm} ctm={tuple(round(v,3) for v in ctm)} npts={sum(len(s) for s in subpts)} bb=({bb[0]:.1f},{bb[1]:.1f})-({bb[2]:.1f},{bb[3]:.1f})")
            subpts = []
            last_cm = None
        elif op == b"n":
            subpts = []
        if op in (b"m", b"l", b"c", b"f", b"f*", b"cm", b"q", b"Q", b"rg", b"g", b"k", b"w", b"S", b"n", b"Do", b"W*", b"j", b"J", b"M", b"RG"):
            ops = []
    print("=== end stream", cn, "fills", n_fill)
