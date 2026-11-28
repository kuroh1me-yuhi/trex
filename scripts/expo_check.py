# Report exposure statistics of a render: blown pixels, background level, patch means.
import cv2, numpy as np, sys

p = sys.argv[1]
img = cv2.imread(p, cv2.IMREAD_UNCHANGED)
if img.shape[2] == 4:
    a = img[:, :, 3] > 127
    bgr = img[:, :, :3]
else:
    bgr = img[:, :, :3]
    a = ~((bgr.max(axis=2) > 250) & (bgr.min(axis=2) > 250))
g = bgr[:, :, 1]
blown = (bgr >= 250).all(axis=2)
print("size", img.shape)
print(f"blown(all ch>=250) share of frame: {100.0 * blown.mean():.2f}%")
if a.sum():
    print(f"object px {int(a.sum())} ; blown inside object {100.0 * (blown & a).sum() / a.sum():.2f}%")
print("corner bg BGR", bgr[8, 8].tolist(), bgr[8, -8].tolist(), bgr[-8, 8].tolist())
h, w = g.shape
y = int(h * 0.30)
print("body row (y=%d) G samples:" % y, [int(g[y, int(w * f)]) for f in (0.25, 0.35, 0.45, 0.55, 0.65, 0.75)])
print("centre column G:", [int(g[int(h * f), w // 2]) for f in (0.14, 0.24, 0.34, 0.44, 0.55, 0.70, 0.85, 0.95)])
