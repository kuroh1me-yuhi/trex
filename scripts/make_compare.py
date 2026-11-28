# Build a 2x2 evidence sheet: reference | front render | 3/4 render | colour zones.
import cv2, numpy as np

T = 480
CAP = 30
GAP = 12
PAD = 16

ref = cv2.imread(r"E:\gameset\ref\mill_ref.jpg")
hero = cv2.imread(r"E:\gameset\renders\mill_front_hero.png")
tq = cv2.imread(r"E:\gameset\renders\mill_3q.png")
zones = cv2.imread(r"E:\gameset\renders\measure_final.png", cv2.IMREAD_UNCHANGED)

ref = cv2.resize(ref, (T, T), interpolation=cv2.INTER_CUBIC)
hero = cv2.resize(hero, (T, T), interpolation=cv2.INTER_AREA)
tq = cv2.resize(tq, (T, T), interpolation=cv2.INTER_AREA)
if zones.shape[2] == 4:
    a = zones[:, :, 3:4].astype(np.float32) / 255.0
    zones = (zones[:, :, :3].astype(np.float32) * a + 255 * (1 - a)).astype(np.uint8)
zones = cv2.resize(zones, (T, T), interpolation=cv2.INTER_NEAREST)

tiles = [(ref, "REFERENCE  (220 px source)"),
         (hero, "MODEL  front  - octagonal tower, chamfered deck, tapered legs"),
         (tq, "MODEL  3/4  - armour belt, angular crown, side service module"),
         (zones, "COLOUR ZONES  white 59.9 / navy 30.3 / yellow 9.8")]

W = PAD * 2 + T * 2 + GAP
H = PAD * 2 + (T + CAP) * 2 + GAP
sheet = np.full((H, W, 3), 250, np.uint8)
for i, (im, cap) in enumerate(tiles):
    r, c = divmod(i, 2)
    x = PAD + c * (T + GAP)
    y = PAD + r * (T + CAP + GAP)
    sheet[y:y + T, x:x + T] = im
    cv2.rectangle(sheet, (x, y), (x + T - 1, y + T - 1), (215, 215, 215), 1)
    cv2.putText(sheet, cap, (x + 2, y + T + 20), cv2.FONT_HERSHEY_SIMPLEX, 0.42, (40, 40, 40), 1, cv2.LINE_AA)

out = r"E:\gameset\renders\comparison_sheet.png"
cv2.imwrite(out, sheet)
print("SHEET", out, sheet.shape)
