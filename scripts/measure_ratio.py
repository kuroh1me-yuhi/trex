# Colour-share + silhouette comparison against the reference photo.
import cv2, numpy as np, json, sys

REF = r"E:\gameset\ref\mill_ref.jpg"
REN = sys.argv[1] if len(sys.argv) > 1 else r"E:\gameset\renders\measure_ortho.png"
OUTDIR = r"E:\gameset\ref\out"

palette = {
    "white": (0.905 * 255, 0.910 * 255, 0.895 * 255),
    "navy": (0.075 * 255, 0.110 * 255, 0.235 * 255),
    "navydark": (0.022 * 255, 0.035 * 255, 0.085 * 255),
    "yellow": (0.855 * 255, 1.000 * 255, 0.020 * 255),
}

img = cv2.imread(REN, cv2.IMREAD_UNCHANGED)
h, w = img.shape[:2]
print("render", w, h, "channels", img.shape[2])
if img.shape[2] == 4:
    mask = img[:, :, 3] > 127
    bgr = img[:, :, :3]
else:
    bgr = img
    mask = ~((bgr.max(axis=2) > 240) & (bgr.min(axis=2) > 240))
rgb = bgr[:, :, ::-1].astype(np.float32)

names = list(palette)
cols = np.array([palette[n] for n in names], np.float32)
d = ((rgb[:, :, None, :] - cols[None, None, :, :]) ** 2).sum(axis=3)
lab = np.argmin(d, axis=2)
tot = int(mask.sum())
print("object px", tot, "of", w * h)
counts = {}
for i, n in enumerate(names):
    c = int(((lab == i) & mask).sum())
    if c:
        counts[n] = c
print(json.dumps({k: round(100 * v / tot, 2) for k, v in counts.items()}, indent=1))
# merge navy + navydark
navy = counts.get("navy", 0) + counts.get("navydark", 0)
white = counts.get("white", 0)
yellow = counts.get("yellow", 0)
print("SHARE white=%.2f navy=%.2f yellow=%.2f  (merged dark navy)" %
      (100 * white / tot, 100 * navy / tot, 100 * yellow / tot))

# ---- silhouette vs reference
ref = cv2.imread(REF)
hsv = cv2.cvtColor(ref, cv2.COLOR_BGR2HSV)
val = hsv[:, :, 2].astype(int)
sat = hsv[:, :, 1].astype(int)
rmask = ~((val > 232) & (sat < 26))          # tighter: rejects soft shadow
rmask = cv2.morphologyEx(rmask.astype(np.uint8) * 255, cv2.MORPH_OPEN, np.ones((3, 3), np.uint8)) > 0
n, lb, st, _ = cv2.connectedComponentsWithStats(rmask.astype(np.uint8), 8)
if n > 1:
    idx = 1 + int(np.argmax(st[1:, cv2.CC_STAT_AREA]))
    rmask = lb == idx
ys, xs = np.nonzero(rmask)
print("ref bbox x %d..%d  y %d..%d" % (xs.min(), xs.max(), ys.min(), ys.max()))
ys2, xs2 = np.nonzero(mask)
print("ren bbox x %d..%d  y %d..%d" % (xs2.min(), xs2.max(), ys2.min(), ys2.max()))

inter = int((rmask & mask).sum())
union = int((rmask | mask).sum())
print("IoU %.4f" % (inter / union))
print("ref area", int(rmask.sum()), "ren area", tot, "ratio %.3f" % (tot / rmask.sum()))

# per-row width comparison
print("row  refw  renw  (sampled every 8px)")
for y in range(16, 208, 8):
    a = np.nonzero(rmask[y])[0]
    b = np.nonzero(mask[y])[0]
    rw = (a.min(), a.max()) if len(a) else None
    nw = (b.min(), b.max()) if len(b) else None
    print(y, rw, nw)

# overlay image
ov = np.full((h, w, 3), 255, np.uint8)
ov[mask] = (60, 60, 60)
cont, _ = cv2.findContours(rmask.astype(np.uint8), cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
cv2.drawContours(ov, cont, -1, (0, 0, 255), 1)
ov[rmask & ~mask] = (150, 150, 255)
cv2.imwrite(OUTDIR + r"\overlay_silhouette.png", cv2.resize(ov, None, fx=3, fy=3, interpolation=cv2.INTER_NEAREST))

# colour visualisation
viz = np.zeros((h, w, 3), np.uint8)
for i, c in enumerate(cols):
    viz[(lab == i) & mask] = c[::-1]
cv2.imwrite(OUTDIR + r"\colors.png", viz)
