# -*- coding: utf-8 -*-
"""S41c machine definitions - round 1 (the two prototypes).

Form language, applied consistently to every machine:

  * stepped massing.  Footing -> plinth -> body -> superstructure, three or four
    distinct chamfered volumes.  The silhouette steps; it is never one extrusion.
  * chamfers are 40-75 mm, cut into the mass so the highlight jumps at the edge.
    They are not 3 mm modelling bevels.
  * panel splits are real 55-70 mm channels between proud plates.  The painted
    signal band lies at the bottom of the channel, so the yellow follows the
    structure instead of sitting on top of it like a decal.
  * flow is stated: an inlet you can point at, a processing module in the middle,
    an outlet with a worn bare-steel lip.
  * at least two exposed pipe runs with bolted flanges in raw rust-stained steel.
    That is what the white paint gets to contrast against.

Geometry discipline: adjacent parts always interpenetrate by >= 25 mm, and every
part stays inside footprint - 2*0.05 m so the union is a single watertight solid
that passes the footprint assertion.
"""
import math

from s42_core import (MAT_ACCENT, MAT_BODY, MAT_FRAME, box, cyl, flange, foot,
                      grille, prism, panel)


# --------------------------------------------------------------------------- #
# shared detail vocabulary
# --------------------------------------------------------------------------- #
def frame_ring(center, size, thickness, depth, mat, axis='Y', chamfer=0.01):
    """A rectangular bezel from four overlapping bars.  A ring, not a plate, is what
    makes a window or a hatch read as recessed."""
    cx, cy, cz = center
    sx, sy, sz = size
    out = []
    if axis == 'Y':
        out += [box((cx, cy, cz + sz / 2 - thickness / 2), (sx, depth, thickness), mat, chamfer),
                box((cx, cy, cz - sz / 2 + thickness / 2), (sx, depth, thickness), mat, chamfer),
                box((cx - sx / 2 + thickness / 2, cy, cz), (thickness, depth, sz), mat, chamfer),
                box((cx + sx / 2 - thickness / 2, cy, cz), (thickness, depth, sz), mat, chamfer)]
    else:
        out += [box((cx, cy, cz + sz / 2 - thickness / 2), (depth, sy, thickness), mat, chamfer),
                box((cx, cy, cz - sz / 2 + thickness / 2), (depth, sy, thickness), mat, chamfer),
                box((cx, cy - sy / 2 + thickness / 2, cz), (depth, thickness, sz), mat, chamfer),
                box((cx, cy + sy / 2 - thickness / 2, cz), (depth, thickness, sz), mat, chamfer)]
    return out


def split_panels(center, size, axis, plates=2, gap=0.062, thick=0.075, mat=MAT_BODY,
                 chamfer=0.014, stripe=True):
    """Proud plates across a face, separated by a real gap.  `size` = (u, v, _) where u
    runs along the face and v is vertical.  With stripe, a signal band fills the bottom
    of each channel."""
    cx, cy, cz = center
    u, v = size[0], size[1]
    seg = (u - gap * (plates - 1)) / plates
    plate_h = v - 0.02
    out = []
    for i in range(plates):
        cu = -u / 2 + seg / 2 + i * (seg + gap)
        if axis == 'Y':
            out.append(box((cx + cu, cy, cz), (seg, thick, v), mat, chamfer))
        else:
            out.append(box((cx, cy + cu, cz), (thick, seg, v), mat, chamfer))
    if stripe:
        for i in range(plates - 1):
            cu = -u / 2 + seg + gap / 2 + i * (seg + gap)
            if axis == 'Y':
                out.append(box((cx + cu, cy, cz), (gap * 0.9, thick * 0.42, plate_h * 0.52),
                               mat, 0.005, 'signal'))
            else:
                out.append(box((cx, cy + cu, cz), (thick * 0.42, gap * 0.9, plate_h * 0.52),
                               mat, 0.005, 'signal'))
    return out


def lamp(center, axis='Y', size=(0.105, 0.07, 0.078)):
    """Status lamp: bezel plus saturated lens.  Deliberately small - this is the one
    place the yellow is allowed to be aggressive."""
    cx, cy, cz = center
    out = [box(center, size, MAT_FRAME, 0.006)]
    if axis == 'Y':
        out.append(box((cx, cy - size[1] * 0.30, cz),
                       (size[0] * 0.60, size[1] * 0.52, size[2] * 0.52), MAT_BODY, 0.003, 'signal'))
    else:
        out.append(box((cx + size[0] * 0.30, cy, cz),
                       (size[0] * 0.52, size[1] * 0.60, size[2] * 0.52), MAT_BODY, 0.003, 'signal'))
    return out


def wall_pipe(axis, wall, c0, c1, level, r=0.05, flanges=(), segs=14):
    """Exposed run mounted flush on a wall.  `wall` is the wall's coordinate on the
    perpendicular axis; the pipe is seated 30 mm into the wall so it fuses."""
    centre = wall + (r - 0.03)
    length = c1 - c0
    mid = (c0 + c1) * 0.5
    c = (mid, centre, level) if axis == 'X' else (centre, mid, level)
    out = [cyl(c, r, length, MAT_ACCENT, segs, axis)]
    for cf in flanges:
        fc = (cf, centre, level) if axis == 'X' else (centre, cf, level)
        out.append(flange(fc, r * 1.60, 0.046, axis, MAT_ACCENT, segs))
    return out


def wall_pipe_z(wall, off, z0, z1, r=0.05, flanges=(), axis='X', segs=14):
    """Vertical wall-seated run.  `axis` is the wall normal."""
    if axis == 'X':
        c = (wall + (r - 0.03), off, (z0 + z1) * 0.5)
    else:
        c = (off, wall + (r - 0.03), (z0 + z1) * 0.5)
    out = [cyl(c, r, z1 - z0, MAT_ACCENT, segs)]
    for zf in flanges:
        fc = (c[0], c[1], zf)
        out.append(flange(fc, r * 1.60, 0.046, 'Z', MAT_ACCENT, segs))
    return out


# --------------------------------------------------------------------------- #
# SM_furnace - smelter, 2 x 2 m
# --------------------------------------------------------------------------- #
def build_furnace():
    """Ore into the top hopper, reduction in the water-jacketed middle, slag tapped out
    of the front spout, hot gas up the stack.  The massing says exactly that."""
    P = []
    HW = 0.67                      # body half-width
    BZ0, BZ1 = 0.57, 1.83

    # ---------------- 1. footing + plinth: dark skeleton -------------------
    for sx in (-1, 1):
        for sy in (-1, 1):
            P.append(foot((sx * 0.68, sy * 0.68, 0.045), (0.30, 0.30, 0.09)))
    P.append(box((0, 0, 0.225), (1.80, 1.80, 0.30), MAT_FRAME, 0.055))
    for sx in (-1, 1):
        for sy in (-1, 1):
            P.append(cyl((sx * 0.76, sy * 0.76, 0.40), 0.058, 0.055, MAT_ACCENT, 12))

    # ---------------- 2. second step, with the signal collar ---------------
    P.append(box((0, 0, 0.505), (1.56, 1.56, 0.28), MAT_BODY, 0.045))
    # collar sits in the step and wraps the whole volume
    P.append(box((0, 0, 0.385), (1.665, 1.665, 0.085), MAT_BODY, 0.012, 'signal'))

    # ---------------- 3. main body ---------------------------------------
    P.append(box((0, 0, (BZ0 + BZ1) / 2), (HW * 2, HW * 2, BZ1 - BZ0), MAT_BODY, 0.075))

    # ---------------- 4. water-cooled jacket: the processing module -------
    # One solid machined collar in dark structural steel, stiffened by a few painted
    # vertical ribs and clamped by bare-steel straps.  Spaced dark fins on a white body
    # read as a picket fence; a solid collar with proud ribs reads as a jacket.
    JZ0, JZ1 = 0.965, 1.455
    JW = 0.755
    P.append(box((0, 0, (JZ0 + JZ1) / 2), (JW * 2, JW * 2, JZ1 - JZ0), MAT_FRAME, 0.05))
    for z in (JZ0 + 0.028, JZ1 - 0.028):
        P.append(box((0, 0, z), (JW * 2 + 0.014, JW * 2 + 0.014, 0.056), MAT_FRAME, 0.008))
    for i in range(3):
        off = -0.44 + i * 0.44
        for sy in (-1, 1):
            P.append(box((off, sy * (JW + 0.011), (JZ0 + JZ1) / 2),
                         (0.075, 0.026, JZ1 - JZ0 - 0.09), MAT_BODY, 0.008))
        for sx in (-1, 1):
            P.append(box((sx * (JW + 0.011), off, (JZ0 + JZ1) / 2),
                         (0.026, 0.075, JZ1 - JZ0 - 0.09), MAT_BODY, 0.008))
    # bare-steel strap clamps over the cap bands
    for i in range(3):
        off = -0.44 + i * 0.44
        for sy in (-1, 1):
            for z in (JZ0 + 0.028, JZ1 - 0.028):
                P.append(box((off, sy * (JW + 0.017), z), (0.09, 0.036, 0.078),
                             MAT_ACCENT, 0.006))
        for sx in (-1, 1):
            for z in (JZ0 + 0.028, JZ1 - 0.028):
                P.append(box((sx * (JW + 0.017), off, z), (0.036, 0.09, 0.078),
                             MAT_ACCENT, 0.006))

    # ---------------- 5. shoulder + charge hopper ------------------------
    # A hip roof reads as a house, and a hopper buried inside the body reads as nothing.
    # The top is a short stepped shoulder carrying a big open funnel that overhangs the
    # front edge: the silhouette says "shaft furnace, charged from above".
    P.append(box((0, 0.04, 1.925), (1.10, 1.02, 0.19), MAT_BODY, 0.05))
    P.append(box((0, 0.04, 2.045), (1.16, 1.08, 0.055), MAT_FRAME, 0.014))
    P.append(box((0, 0.04, 2.090), (1.04, 0.96, 0.035), MAT_BODY, 0.012))
    # funnel: inverted frustum, mouth forward of the shoulder so it overhangs
    FY = 0.04 - 0.10
    P.append(prism((0, FY, 2.20), (0.84, 0.76, 0.34), MAT_BODY, (1.36, 1.30), 0.022))
    # mouth: a flared rim with the dark inner shell standing proud of the funnel's top
    # face, so the opening is a cavity 50 mm below the rim instead of a closed lid.
    MR_W, MR_D, MR_H, MR_B = 1.145, 0.99, 0.13, 0.105
    RZ = 2.435
    P.append(box((0, FY - (MR_D - MR_B) / 2, RZ), (MR_W, MR_B, MR_H), MAT_ACCENT, 0.012))
    P.append(box((0, FY + (MR_D - MR_B) / 2, RZ), (MR_W, MR_B, MR_H), MAT_ACCENT, 0.012))
    for sx in (-1, 1):
        P.append(box((sx * (MR_W - MR_B) / 2, FY, RZ),
                     (MR_B, MR_D - 2 * MR_B + 0.02, MR_H), MAT_ACCENT, 0.012))
    P.append(box((0, FY, 2.315), (0.86, 0.74, 0.17), MAT_FRAME, 0.012))
    # stack sits off-centre at the back corner, clear of the funnel
    SX, SY = 0.34, 0.36
    P.append(cyl((SX, SY, 2.135), 0.215, 0.14, MAT_FRAME, 20))
    P.append(cyl((SX, SY, 2.47), 0.175, 0.56, MAT_BODY, 20))
    # Stack head.  Every ring must bite into the tube below it, otherwise the export
    # resolves into detached islands and the connectivity check fails.
    P.append(box((SX, SY, 2.715), (0.445, 0.445, 0.085), MAT_BODY, 0.014, 'signal'))
    P.append(cyl((SX, SY, 2.765), 0.210, 0.075, MAT_ACCENT, 20))
    P.append(cyl((SX, SY, 2.798), 0.148, 0.032, MAT_FRAME, 20))

    # ---------------- 7. front face: splits, view window, lamps -----------
    FY = -(HW + 0.0375 - 0.022)             # centre of a 75 mm plate, 22 mm proud
    P += split_panels((0, FY, 0.80), (1.06, 0.62, 0), 'Y', 2, 0.064, 0.075)
    P += frame_ring((0, FY, 1.615), (0.58, 0, 0.34), 0.058, 0.10, MAT_BODY)
    P.append(box((0, FY + 0.012, 1.615), (0.45, 0.055, 0.22), MAT_FRAME, 0.006))
    P += lamp((-0.455, FY + 0.004, 1.72))
    P.append(box((0.455, FY + 0.006, 1.72), (0.26, 0.07, 0.145), MAT_FRAME, 0.008))

    # ---------------- 8. right face: inspection door ----------------------
    RX = (HW + 0.0375 - 0.022)
    P += split_panels((RX, 0.22, 0.80), (0.72, 0.62, 0), 'X', 2, 0.064, 0.075)
    P.append(box((RX + 0.018, -0.30, 1.61), (0.075, 0.60, 0.36), MAT_BODY, 0.014))
    for z in (1.47, 1.75):
        P.append(cyl((RX + 0.030, 0.02, z), 0.033, 0.11, MAT_ACCENT, 10))
    P.append(box((RX + 0.055, -0.56, 1.61), (0.05, 0.10, 0.17), MAT_ACCENT, 0.01))
    P.append(box((RX + 0.060, -0.56, 1.61), (0.055, 0.055, 0.105), MAT_FRAME, 0.006))

    # ---------------- 9. back face: hatch + exhaust duct ------------------
    BY = HW + 0.0375 - 0.022
    P += split_panels((0, BY, 0.80), (1.06, 0.62, 0), 'Y', 2, 0.064, 0.075, stripe=False)
    P.append(box((0, BY + 0.012, 1.61), (0.82, 0.065, 0.36), MAT_BODY, 0.014))
    for x in (-0.24, 0.24):
        P.append(cyl((x, BY + 0.026, 1.61), 0.030, 0.10, MAT_ACCENT, 10, 'Y'))

    # exhaust duct: two segments, two flanges on the back wall, then over the shoulder
    # roof into the stack.  A duct that stops in mid-air is the fastest way to make a
    # machine look like a bag of parts.
    P += wall_pipe('X', BY - 0.01, -0.52, 0.30, 1.58, r=0.052, flanges=(-0.36, 0.14))
    P.append(cyl((0.30, BY + 0.042, 1.58), 0.082, 0.08, MAT_ACCENT, 12, 'X'))
    P.append(prism((0.34, BY + 0.042, 1.75), (0.11, 0.11, 0.34), MAT_FRAME,
                   (1.0, 1.0), 0.01))
    P.append(cyl((0.34, BY + 0.042, 1.96), 0.070, 0.18, MAT_ACCENT, 12))
    # roof run turning forward into the stack base
    P.append(cyl((0.30, 0.50, 2.075), 0.070, 0.42, MAT_ACCENT, 12, 'Y'))
    P.append(flange((0.30, 0.31, 2.075), 0.108, 0.05, 'Y', MAT_ACCENT, 12))

    # ---------------- 10. left coolant riser: pipes + flanges -------------
    LX = -(HW + 0.0525 - 0.03)
    P += wall_pipe_z(LX, -0.42, 0.40, 1.34, r=0.055, flanges=(0.55, 1.26))
    P.append(cyl((LX, -0.42, 1.375), 0.082, 0.075, MAT_ACCENT, 14))
    P.append(cyl((LX, -0.47, 1.375), 0.055, 0.11, MAT_ACCENT, 14, 'Y'))
    P.append(flange((LX, -0.545, 1.375), 0.088, 0.045, 'Y', MAT_ACCENT, 14))
    P.append(cyl((LX + 0.01, -0.42, 1.24), 0.10, 0.10, MAT_FRAME, 14))

    # ---------------- 11. right-side process pipe (hero-view side) --------
    P += wall_pipe('Y', RX - 0.012, -0.58, 0.52, 0.72, r=0.046, flanges=(-0.42, 0.34))

    # ---------------- 12. slag tap: the outlet ---------------------------
    P.append(box((0.34, -0.76, 0.50), (0.34, 0.28, 0.28), MAT_ACCENT, 0.022))
    P.append(prism((0.34, -0.885, 0.425), (0.26, 0.10, 0.10), MAT_ACCENT, (1.0, 1.0), 0.01))
    P.append(box((0.34, -0.75, 0.665), (0.30, 0.25, 0.05), MAT_BODY, 0.008, 'signal'))
    P.append(cyl((0.585, -0.76, 0.54), 0.028, 0.21, MAT_ACCENT, 10, 'X'))
    P.append(box((0.665, -0.76, 0.605), (0.05, 0.05, 0.145), MAT_FRAME, 0.008))

    # ---------------- 13. cooling grilles in the plinth ------------------
    for sx in (-1, 1):
        P += grille((sx * 0.905, 0.0, 0.225), (0.06, 0.86, 0.16), MAT_FRAME, 5, 'X')
    return P


# --------------------------------------------------------------------------- #
# SM_assembler - fabricator, 3 x 3 m
# --------------------------------------------------------------------------- #
def build_assembler():
    """Load on the roller table at the front, work head descends into the port, part
    leaves through the outfeed on the right.  The table sits forward of the body so no
    3/4 view can hide it."""
    P = []
    BX, BY = 0.0, 0.585
    BW, BD = 2.22, 1.52
    BZ0, BZ1 = 0.50, 1.54

    # ---------------- 1. footing -----------------------------------------
    for sx in (-1, 1):
        for sy in (-1, 1):
            P.append(foot((sx * 1.20, sy * 1.20, 0.048), (0.34, 0.34, 0.096)))
    P.append(box((0, 0, 0.235), (2.82, 2.82, 0.31), MAT_FRAME, 0.06))
    for sx in (-1, 1):
        for sy in (-1, 1):
            P.append(cyl((sx * 1.285, sy * 1.285, 0.415), 0.062, 0.055, MAT_ACCENT, 12))

    # ---------------- 2. deck + signal collar ----------------------------
    P.append(box((0, 0.10, 0.455), (2.56, 2.70, 0.14), MAT_BODY, 0.03))
    P.append(box((0, 0.10, 0.395), (2.625, 2.765, 0.048), MAT_BODY, 0.012, 'signal'))

    # ---------------- 3. main body ---------------------------------------
    P.append(box((BX, BY, (BZ0 + BZ1) / 2), (BW, BD, BZ1 - BZ0), MAT_BODY, 0.07))
    P.append(box((BX, BY - 0.04, 1.615), (1.82, 1.26, 0.17), MAT_BODY, 0.03))
    # Signal rim, four bars, not a slab: a slab's top face is a yellow plain the moment
    # the camera looks down, which blows the 2-6 % budget on its own.
    RZ, RW = 1.700, 0.058
    for dy in (-1, 1):
        P.append(box((BX, BY - 0.04 + dy * 0.600, RZ), (1.78, RW, 0.075), MAT_BODY,
                     0.010, 'signal'))
    for dx in (-1, 1):
        P.append(box((BX + dx * 0.892, BY - 0.04, RZ), (RW, 1.20, 0.075), MAT_BODY,
                     0.010, 'signal'))
    P.append(box((BX, BY + 0.14, 1.755), (1.36, 0.92, 0.15), MAT_FRAME, 0.022))

    # ---------------- 4. roller table: the infeed -------------------------
    TY = -0.945
    P.append(box((0, TY, 0.545), (1.96, 0.80, 0.20), MAT_FRAME, 0.026))
    P.append(box((0, TY - 0.02, 0.672), (1.92, 0.74, 0.065), MAT_BODY, 0.014))
    for y in (-1.175, -0.945, -0.715):
        P.append(cyl((0, y, 0.745), 0.072, 1.74, MAT_ACCENT, 14, 'X'))
    for sx in (-1, 1):
        P.append(box((sx * 0.945, TY, 0.625), (0.075, 0.82, 0.10), MAT_FRAME, 0.01))
        # guard rails stay low: a 300 mm rail in front of the rollers reads as a second
        # shelf and buries the ram head behind it.
        P.append(box((sx * 0.925, TY - 0.02, 0.795), (0.055, 0.78, 0.14), MAT_FRAME, 0.008))
        P.append(box((sx * 0.80, TY, 0.43), (0.16, 0.60, 0.32), MAT_FRAME, 0.012))
    # lead-in lip, worn bare steel
    P.append(prism((0, TY - 0.395, 0.695), (1.72, 0.11, 0.055), MAT_ACCENT, (1.0, 1.0), 0.008))
    P.append(box((0, TY - 0.295, 0.60), (1.84, 0.15, 0.07), MAT_ACCENT, 0.008))
    # flow marker: one signal bar across the front of the table, under the rollers, so the
    # yellow traces the infeed direction instead of ringing the base like a skirt
    P.append(box((0, TY - 0.045, 0.556), (1.90, 0.075, 0.048), MAT_BODY, 0.008, 'signal'))

    # ---------------- 5. loading port behind the table --------------------
    PY = BY - BD * 0.5 - 0.0375 + 0.022
    P += frame_ring((0, PY, 0.94), (0.96, 0, 0.54), 0.078, 0.105, MAT_BODY)
    P.append(box((0, PY + 0.014, 0.94), (0.79, 0.06, 0.37), MAT_FRAME, 0.01))
    P.append(box((0, PY - 0.022, 0.85), (0.54, 0.10, 0.15), MAT_ACCENT, 0.006))
    for sx in (-1, 1):
        P.append(box((sx * 0.53, PY - 0.14, 0.87), (0.07, 0.34, 0.26), MAT_FRAME, 0.01))

    # ---------------- 6. press frame over the table -----------------------
    # The action line is table -> ram -> port.  Mounting the ram over the roller table
    # (not in front of the port) keeps the port face readable and gives the machine a
    # stated task instead of a gantry crane parked on its roof.
    P.append(box((-1.245, -0.62, 0.375), (0.36, 0.38, 0.11), MAT_FRAME, 0.018))
    P.append(box((-1.245, -0.62, 1.16), (0.27, 0.27, 1.52), MAT_FRAME, 0.026))
    P.append(box((-1.245, -0.62, 1.965), (0.355, 0.355, 0.145), MAT_FRAME, 0.02))
    P.append(box((-0.90, -0.62, 1.885), (1.00, 0.245, 0.245), MAT_FRAME, 0.026))
    P.append(box((-0.58, -0.78, 1.885), (0.245, 0.44, 0.245), MAT_FRAME, 0.026))
    P.append(box((-1.295, -0.62, 1.785), (0.26, 0.21, 0.20), MAT_ACCENT, 0.012))
    P.append(prism((-1.10, -0.62, 1.695), (0.30, 0.185, 0.29), MAT_FRAME, (1.0, 1.0), 0.012))
    P.append(cyl((-0.90, -0.62, 1.775), 0.10, 0.055, MAT_ACCENT, 14, 'Y'))
    # ram descends onto the blank sitting on the rollers
    P.append(cyl((-0.58, -0.945, 1.615), 0.088, 0.46, MAT_ACCENT, 14))
    P.append(flange((-0.58, -0.945, 1.815), 0.122, 0.05, 'Z', MAT_ACCENT, 14))
    P.append(box((-0.58, -0.945, 1.335), (0.30, 0.30, 0.30), MAT_BODY, 0.026))
    P.append(cyl((-0.58, -0.945, 1.155), 0.145, 0.055, MAT_ACCENT, 14))
    # guide rod keeps the head from swinging, and welds it to the beam
    P.append(box((-0.43, -0.945, 1.335), (0.19, 0.18, 0.12), MAT_FRAME, 0.008))
    P.append(box((-0.58, -0.945, 1.505), (0.11, 0.11, 0.30), MAT_FRAME, 0.008))
    P += lamp((0.62, -0.30, 1.82), size=(0.12, 0.07, 0.092))
    P.append(box((0.845, -0.30, 1.82), (0.11, 0.07, 0.075), MAT_FRAME, 0.006))
    # lamp housing seated on the top deck
    P.append(box((0.62, -0.30, 1.755), (0.19, 0.15, 0.11), MAT_FRAME, 0.008))

    # ---------------- 7. right face: splits, door, window, lamp -----------
    RX = BX + BW * 0.5 + 0.0375 - 0.022
    P += split_panels((RX, 0.28, 0.82), (0.84, 0.58, 0), 'X', 2, 0.066, 0.075)
    P.append(box((RX + 0.018, 1.02, 0.82), (0.075, 0.36, 0.58), MAT_BODY, 0.012))
    P.append(box((RX + 0.030, 1.02, 0.82), (0.062, 0.21, 0.31), MAT_FRAME, 0.008))
    P.append(cyl((RX + 0.050, 1.25, 0.82), 0.029, 0.32, MAT_ACCENT, 10))
    P += lamp((RX + 0.045, 1.30, 1.36), axis='X', size=(0.075, 0.10, 0.078))
    P += frame_ring((RX, 0.40, 1.31), (0, 0.44, 0.26), 0.048, 0.10, MAT_BODY, 'X')
    P.append(box((RX + 0.014, 0.40, 1.31), (0.06, 0.33, 0.16), MAT_FRAME, 0.006))

    # ---------------- 8. front face above the port: splits, console -------
    FY = BY - BD * 0.5 - 0.0375 + 0.022
    P += split_panels((0.62, FY, 1.31), (0.86, 0.36, 0), 'Y', 2, 0.06, 0.075)
    P.append(box((-0.72, FY + 0.012, 1.26), (0.62, 0.075, 0.44), MAT_FRAME, 0.012))
    P.append(box((-0.72, FY - 0.010, 1.26), (0.47, 0.055, 0.29), MAT_BODY, 0.006))
    for dx in (-0.88, -0.72, -0.56):
        P += lamp((dx, FY - 0.030, 1.37), size=(0.058, 0.045, 0.048))
    P.append(box((-0.72, FY - 0.030, 1.14), (0.31, 0.045, 0.065), MAT_BODY, 0.004, 'signal'))
    # blank white front above the port was the deadest area on the machine: a recessed
    # louvre bank gives the face a shadow line and states "this box sheds heat".
    P += grille((1.02, FY - 0.006, 1.26), (0.62, 0.06, 0.30), MAT_FRAME, 6, 'Y')
    P.append(frame_ring((1.02, FY + 0.020, 1.26), (0.70, 0, 0.38), 0.042, 0.075, MAT_BODY)[0])
    for dz in (-0.19, 0.19):
        P.append(box((1.02, FY + 0.012, 1.26 + dz), (0.70, 0.075, 0.042), MAT_BODY, 0.008))

    # ---------------- 9. outfeed on the right ----------------------------
    P.append(box((1.265, 0.72, 0.875), (0.33, 0.70, 0.32), MAT_ACCENT, 0.02))
    P.append(prism((1.365, 0.72, 0.815), (0.14, 0.58, 0.11), MAT_ACCENT, (1.0, 1.0), 0.01))
    P.append(box((1.265, 0.72, 1.055), (0.30, 0.64, 0.05), MAT_BODY, 0.008, 'signal'))
    P.append(box((1.265, 0.72, 1.33), (0.22, 0.26, 0.22), MAT_FRAME, 0.016))

    # ---------------- 10. back: splits + coolant runs --------------------
    BYb = BY + BD * 0.5 + 0.0375 - 0.022
    P += split_panels((0, BYb, 0.92), (0.92, 0.58, 0), 'Y', 2, 0.066, 0.075, stripe=False)
    P += wall_pipe('X', BYb - 0.012, -1.00, 0.34, 1.28, r=0.052, flanges=(-0.86, 0.18))
    P += wall_pipe_z(BYb - 0.012, 0.34, 0.60, 1.30, r=0.052, flanges=(0.72,), axis='Y')
    P.append(cyl((0.34, BYb + 0.042, 1.33), 0.079, 0.08, MAT_ACCENT, 12))
    P.append(cyl((0.72, BY + 0.30, 1.96), 0.145, 0.28, MAT_FRAME, 16))
    P.append(cyl((0.72, BY + 0.30, 2.11), 0.158, 0.06, MAT_ACCENT, 16))

    # ---------------- 11. grille in the plinth ---------------------------
    for sx in (-1, 1):
        P += grille((sx * 1.415, 0.10, 0.235), (0.07, 0.90, 0.17), MAT_FRAME, 5, 'X')
    return P


# --------------------------------------------------------------------------- #
# shared structural vocabulary for the remaining eleven machines
# --------------------------------------------------------------------------- #
def footing(P, half, ph=0.30, pad=0.30, fh=0.09, mat=MAT_FRAME, half_y=None):
    """Four bare-steel pads under a chamfered dark plinth.  Every machine stands on this,
    so nothing looks like it grew out of the floor.  `half_y` lets a 3x2 machine sit on a
    rectangular plinth instead of a square one that eats its footprint."""
    hy = half if half_y is None else half_y
    for sx in (-1, 1):
        for sy in (-1, 1):
            P.append(foot((sx * half * 0.74, sy * hy * 0.74, fh * 0.5), (pad, pad, fh)))
    P.append(box((0, 0, fh + ph * 0.5 - 0.045), (half * 2, hy * 2, ph), mat, 0.055))
    return fh + ph - 0.045


def collar(P, sx, sy, z, h=0.085):
    """Signal band wrapping a step that already exists in the massing - the yellow has to
    follow structure, never sit on a flat face like a sticker."""
    P.append(box((0, 0, z), (sx, sy, h), MAT_BODY, 0.012, 'signal'))


def stack(P, x, y, z0, r, h, band=True):
    """Flue: dark base ring, white barrel, signal band near the head, bare-steel cap."""
    P.append(cyl((x, y, z0 - 0.02), r * 1.22, 0.14, MAT_FRAME, 18))
    P.append(cyl((x, y, z0 + h * 0.5), r, h, MAT_BODY, 18))
    if band:
        P.append(box((x, y, z0 + h - 0.10), (r * 2.55, r * 2.55, 0.085), MAT_BODY,
                     0.012, 'signal'))
    P.append(cyl((x, y, z0 + h + 0.045), r * 1.18, 0.075, MAT_ACCENT, 18))
    P.append(cyl((x, y, z0 + h + 0.082), r * 0.82, 0.034, MAT_FRAME, 18))


def mouth(P, cx, cy, w, d, z, bar=0.105, h=0.13):
    """An opening, not a lid: four bare-steel bars around a cavity with the dark inner
    shell standing proud of the funnel face."""
    P.append(box((cx, cy - (d - bar) * 0.5, z), (w, bar, h), MAT_ACCENT, 0.012))
    P.append(box((cx, cy + (d - bar) * 0.5, z), (w, bar, h), MAT_ACCENT, 0.012))
    for sx in (-1, 1):
        P.append(box((cx + sx * (w - bar) * 0.5, cy, z),
                     (bar, d - 2 * bar + 0.02, h), MAT_ACCENT, 0.012))
    P.append(box((cx, cy, z - 0.12), (w * 0.76, d * 0.74, 0.17), MAT_FRAME, 0.012))


def hopper(P, cx, cy, base, top, z0, h, rim=None, chamfer=0.02):
    """Inverted frustum plus an open mouth.  This is the one shape that says 'you feed
    this from above' without a label."""
    bw, bd = base
    tw, td = top
    P.append(prism((cx, cy, z0 + h * 0.5), (bw, bd, h), MAT_BODY,
                   (tw / bw, td / bd), chamfer))
    rw, rd = rim if rim else (tw * 1.16, td * 1.16)
    rz = z0 + h + 0.045
    mouth(P, cx, cy, rw, rd, rz)
    return rz


def ladder(P, x, y, z0, z1, w=0.34, rungs=5):
    """Bare-steel ladder seated against a flat face (y is the face it hangs on)."""
    span = z1 - z0
    for sx in (-1, 1):
        P.append(box((x + sx * w * 0.5, y, (z0 + z1) * 0.5), (0.045, 0.055, span),
                     MAT_ACCENT, 0.006))
    for i in range(rungs):
        z = z0 + span * (i + 1) / (rungs + 1)
        P.append(box((x, y, z), (w, 0.038, 0.038), MAT_ACCENT, 0.004))


def railing(P, x0, x1, y, z, posts=4):
    for i in range(posts):
        x = x0 + (x1 - x0) * i / (posts - 1)
        P.append(box((x, y, z - 0.16), (0.05, 0.05, 0.34), MAT_ACCENT, 0.004))
    for dz in (0.0, 0.14):
        P.append(box(((x0 + x1) * 0.5, y, z + dz), (x1 - x0, 0.05, 0.045),
                     MAT_ACCENT, 0.004))


def flywheel(P, x, y, z, r, hub=0.14, axis='X'):
    """Cast wheel: rim, spider disc and a bolted hub.  This is the single part that makes
    a crusher read as a crusher rather than a box with a funnel."""
    P.append(cyl((x, y, z), r, 0.095, MAT_ACCENT, 22, axis))
    P.append(cyl((x, y, z), r * 0.90, 0.115, MAT_FRAME, 22, axis))
    P.append(cyl((x + (0.055 if axis == 'X' else 0), y + (0.055 if axis == 'Y' else 0), z),
                 hub, 0.075, MAT_ACCENT, 14, axis))
    for k in range(4):
        a = math.radians(45 + k * 90)
        ox = math.cos(a) * r * 0.55
        oz = math.sin(a) * r * 0.55
        if axis == 'X':
            P.append(box((x, y + ox, z + oz), (0.10, r * 0.55, r * 0.20), MAT_ACCENT, 0.008))
        else:
            P.append(box((x + ox, y, z + oz), (r * 0.55, 0.10, r * 0.20), MAT_ACCENT, 0.008))


def heat_exchanger(P, cx, cy, z, w=0.40, d=0.50, h=0.66, axis='X'):
    """The T2 upgrade module: a finned exchanger block with two stubs.  Bolt-on, visibly
    extra, and it reads as process hardware rather than another white box."""
    P.append(box((cx, cy, z), (w, d, h), MAT_FRAME, 0.02))
    fins = 6
    for i in range(fins):
        dz = -h * 0.5 + h * (i + 1) / (fins + 1)
        if axis == 'X':
            P.append(box((cx + w * 0.52, cy, z + dz), (0.045, d * 0.86, h * 0.055),
                         MAT_ACCENT, 0.006))
        else:
            P.append(box((cx, cy + d * 0.52, z + dz), (w * 0.86, 0.045, h * 0.055),
                         MAT_ACCENT, 0.006))
    P.append(cyl((cx, cy, z + h * 0.5 + 0.09), 0.075, 0.20, MAT_ACCENT, 12))
    P.append(flange((cx, cy, z + h * 0.5 + 0.17), 0.115, 0.05, 'Z', MAT_ACCENT, 12))
    P.append(cyl((cx, cy, z - h * 0.5 - 0.09), 0.075, 0.20, MAT_ACCENT, 12))


# --------------------------------------------------------------------------- #
# SM_miner - drill rig, 2 x 2 m
# --------------------------------------------------------------------------- #
def build_miner():
    """Mast, head, auger, spoil chute.  One tall vertical plus one angled run, so the
    silhouette is a drill and not a crate."""
    P = []
    pt = footing(P, 0.90, 0.30, 0.30, 0.09)
    P.append(box((0, 0, pt + 0.07), (1.70, 1.70, 0.14), MAT_BODY, 0.035))
    collar(P, 1.755, 1.755, pt - 0.015, 0.075)
    deck = pt + 0.14

    # rear power pack: the driver for the mast
    P.append(box((-0.10, 0.42, deck + 0.40), (1.02, 0.78, 0.80), MAT_BODY, 0.055))
    P.append(box((-0.10, 0.42, deck + 0.86), (0.92, 0.68, 0.11), MAT_FRAME, 0.02))
    P += split_panels((-0.10, 0.03, deck + 0.40), (0.72, 0.60, 0), 'Y', 2, 0.06, 0.075,
                      stripe=False)
    P += grille((0.30, 0.03, deck + 0.44), (0.26, 0.06, 0.28), MAT_FRAME, 5, 'Y')

    # mast, portal beam and the outrigger that carries the drill head
    P.append(box((-0.52, -0.30, deck + 0.55), (0.30, 0.30, 1.10), MAT_FRAME, 0.03))
    P.append(box((-0.52, -0.30, deck + 1.16), (0.40, 0.40, 0.14), MAT_FRAME, 0.02))
    P.append(box((-0.09, -0.30, deck + 1.04), (0.92, 0.26, 0.26), MAT_FRAME, 0.026))
    P.append(box((0.34, -0.30, deck + 0.50), (0.16, 0.16, 1.00), MAT_FRAME, 0.02))
    P.append(box((-0.52, -0.30, deck + 0.70), (0.34, 0.34, 0.075), MAT_BODY, 0.008,
                 'signal'))
    for dx in (-0.36, 0.10):
        P.append(cyl((dx, -0.30, deck + 0.78), 0.058, 0.46, MAT_ACCENT, 12))
        P.append(flange((dx, -0.30, deck + 0.57), 0.090, 0.045, 'Z', MAT_ACCENT, 12))

    # drill head + auger: bare steel, because this is the part that wears
    HX = 0.30
    P.append(box((HX, -0.30, deck + 0.90), (0.38, 0.38, 0.34), MAT_ACCENT, 0.03))
    P.append(cyl((HX, -0.30, 0.95), 0.075, 0.72, MAT_ACCENT, 14))
    for z in (0.78, 0.90, 1.02):
        P.append(cyl((HX, -0.30, z), 0.145, 0.045, MAT_ACCENT, 14))
    P.append(cyl((HX, -0.30, 0.62), 0.10, 0.24, MAT_ACCENT, 12, r2=0.02))
    P.append(cyl((HX, -0.30, deck + 0.02), 0.26, 0.18, MAT_FRAME, 16))

    # spoil chute: stepped drop, bare steel, signal lip so the flow direction is legible
    P.append(box((0.60, -0.56, 0.56), (0.50, 0.42, 0.18), MAT_ACCENT, 0.02))
    P.append(prism((0.72, -0.74, 0.50), (0.28, 0.24, 0.10), MAT_ACCENT, (0.72, 0.72),
                   0.012))
    P.append(box((0.60, -0.56, 0.665), (0.44, 0.36, 0.05), MAT_BODY, 0.008, 'signal'))

    # two exposed runs, both flanged
    P += wall_pipe('Y', 0.41, 0.10, 0.78, deck + 0.30, r=0.045, flanges=(0.30, 0.60))
    P += wall_pipe_z(0.41, 0.74, deck + 0.12, deck + 0.80, r=0.045,
                     flanges=(deck + 0.46,), axis='X')

    P += lamp((-0.32, 0.00, deck + 0.66), size=(0.11, 0.07, 0.08))
    for sx in (-1, 1):
        P += grille((sx * 0.905, 0.0, 0.20), (0.06, 0.78, 0.16), MAT_FRAME, 5, 'X')
    return P


# --------------------------------------------------------------------------- #
# SM_crusher - jaw crusher, 2 x 2 m
# --------------------------------------------------------------------------- #
def build_crusher():
    """Rock in the wide open mouth, the swing jaw doing the work, the flywheel taking the
    shock, screened product out of the front chute."""
    P = []
    pt = footing(P, 0.90, 0.32, 0.32, 0.10)
    P.append(box((0, 0, 0.80), (1.56, 1.34, 0.86), MAT_BODY, 0.07))
    collar(P, 1.63, 1.41, 0.425, 0.075)
    # jaw side plates: heavy white ribs, the visible evidence of a jaw chamber
    for sx in (-1, 1):
        for off in (-0.46, -0.15, 0.15, 0.46):
            P.append(box((sx * 0.79, off, 0.82), (0.032, 0.10, 0.74), MAT_BODY, 0.008))
    P.append(prism((0, -0.02, 1.44), (1.14, 1.06, 0.40), MAT_BODY, (1.44, 1.34), 0.024))
    mouth(P, 0, -0.02, 1.72, 1.56, 1.70)
    # flywheel with the belt guard over its top half only, so the wheel stays visible
    flywheel(P, 0.82, 0.0, 0.86, 0.40)
    P.append(prism((0.76, 0.0, 1.26), (0.26, 0.34, 0.28), MAT_FRAME, (1.0, 1.0), 0.014))
    # discharge chute: the outlet, bare steel with a worn lip
    P.append(box((0.0, -0.76, 0.56), (0.66, 0.30, 0.26), MAT_ACCENT, 0.02))
    P.append(prism((0.0, -0.82, 0.46), (0.52, 0.15, 0.12), MAT_ACCENT, (0.80, 0.85),
                   0.012))
    P.append(box((0.0, -0.76, 0.705), (0.60, 0.26, 0.05), MAT_BODY, 0.008, 'signal'))
    # coolant to the bearings, plus a riser: two runs, three flanges
    P += wall_pipe('X', -0.67, -0.42, 0.42, 0.52, r=0.042, flanges=(-0.24, 0.24))
    P += wall_pipe_z(-0.79, 0.34, 0.46, 1.06, r=0.042, flanges=(0.62,))
    P += split_panels((-0.79, 0.0, 0.80), (0.86, 0.56, 0), 'X', 2, 0.06, 0.075,
                      stripe=False)
    P += lamp((-0.30, -0.685, 1.14), size=(0.11, 0.07, 0.08))
    P.append(box((0.22, -0.675, 1.10), (0.26, 0.055, 0.16), MAT_FRAME, 0.008))
    for sx in (-1, 1):
        P += grille((sx * 0.905, 0.0, 0.20), (0.06, 0.78, 0.16), MAT_FRAME, 5, 'X')
    return P


# --------------------------------------------------------------------------- #
# SM_foundry - casting line, 3 x 3 m
# --------------------------------------------------------------------------- #
def build_foundry():
    """Tap the shell, pour the ladle, fill the moulds.  The overhead rail is what makes
    the front table a production line instead of a workbench."""
    P = []
    pt = footing(P, 1.35, 0.30, 0.32, 0.10)
    P.append(box((0, 0.06, pt + 0.07), (2.56, 2.56, 0.14), MAT_BODY, 0.035))
    collar(P, 2.63, 2.63, pt - 0.015, 0.075)

    # furnace shell, shoulder, and the dark capping band
    P.append(box((0.0, 0.62, 0.96), (2.10, 1.02, 0.94), MAT_BODY, 0.075))
    P.append(box((0.0, 0.62, 1.53), (1.92, 0.92, 0.22), MAT_BODY, 0.05))
    P.append(box((0.0, 0.62, 1.665), (1.98, 0.98, 0.055), MAT_FRAME, 0.014))
    for x in (-0.78, -0.26, 0.26, 0.78):
        P.append(box((x, 0.095, 1.00), (0.10, 0.035, 0.78), MAT_BODY, 0.008))
    P += split_panels((-0.45, 0.095, 0.80), (0.78, 0.56, 0), 'Y', 2, 0.062, 0.075)

    # charge hopper and flue at the back
    hopper(P, -0.62, 0.62, (0.80, 0.70), (1.02, 0.90), 1.68, 0.30, rim=(1.20, 1.06))
    stack(P, -1.02, 1.02, 1.70, 0.17, 0.72)

    # tapping spout: shell -> ladle, bare steel with a signal lip
    P.append(box((0.72, 0.06, 0.80), (0.30, 0.32, 0.26), MAT_ACCENT, 0.022))
    P.append(prism((0.72, -0.16, 0.72), (0.24, 0.26, 0.10), MAT_ACCENT, (0.78, 0.9),
                   0.012))
    P.append(box((0.72, 0.04, 0.955), (0.34, 0.28, 0.05), MAT_BODY, 0.008, 'signal'))

    # mould table with three flasks
    P.append(box((0.0, -0.72, 0.60), (2.24, 0.86, 0.18), MAT_BODY, 0.02))
    for sx in (-1, 1):
        for sy in (-1, 1):
            P.append(box((sx * 0.94, -0.72 + sy * 0.30, 0.40), (0.15, 0.15, 0.30),
                         MAT_FRAME, 0.01))
    for x in (-0.74, 0.0, 0.74):
        P.append(box((x, -0.72, 0.77), (0.58, 0.60, 0.17), MAT_ACCENT, 0.014))
        P.append(box((x, -0.72, 0.865), (0.50, 0.52, 0.035), MAT_FRAME, 0.006))
    P.append(box((0.0, -1.135, 0.60), (2.30, 0.06, 0.10), MAT_ACCENT, 0.008))
    P.append(box((0.0, -1.135, 0.695), (2.30, 0.055, 0.045), MAT_BODY, 0.006, 'signal'))

    # overhead ladle rail
    for sx in (-1, 1):
        P.append(box((sx * 1.02, -0.20, 1.16), (0.16, 0.16, 1.36), MAT_FRAME, 0.02))
        P.append(box((sx * 1.02, -0.20, 0.52), (0.28, 0.28, 0.18), MAT_FRAME, 0.015))
    P.append(box((0.0, -0.20, 1.90), (2.24, 0.22, 0.22), MAT_FRAME, 0.026))
    P.append(box((0.44, -0.20, 1.78), (0.30, 0.28, 0.16), MAT_FRAME, 0.012))
    P.append(cyl((0.44, -0.20, 1.60), 0.075, 0.24, MAT_ACCENT, 12))
    P.append(cyl((0.44, -0.20, 1.44), 0.26, 0.30, MAT_ACCENT, 16, r2=0.20))
    P.append(cyl((0.44, -0.20, 1.28), 0.20, 0.06, MAT_ACCENT, 16))
    P += lamp((-1.02, -0.20, 1.30), size=(0.12, 0.075, 0.09))

    # process runs: one on the back wall, one on the left face
    P += wall_pipe('X', 1.13, -0.80, 0.70, 1.10, r=0.050, flanges=(-0.56, 0.44))
    P += wall_pipe_z(1.13, 0.70, 1.02, 1.60, r=0.050, flanges=(1.32,), axis='Y')
    P += wall_pipe('Y', -1.05, 0.30, 1.00, 0.86, r=0.048, flanges=(0.48, 0.86))
    for sx in (-1, 1):
        P += grille((sx * 1.355, 0.06, 0.22), (0.06, 0.86, 0.16), MAT_FRAME, 5, 'X')
    return P


# --------------------------------------------------------------------------- #
# SM_chemical_plant - reactor train, 3 x 3 m
# --------------------------------------------------------------------------- #
def build_chemical_plant():
    """Two jacketed vessels and a reagent column tied into a manifold: the pipework is the
    readable statement of what this plant does."""
    P = []
    pt = footing(P, 1.35, 0.30, 0.32, 0.10)
    P.append(box((0, 0.06, pt + 0.07), (2.56, 2.56, 0.14), MAT_BODY, 0.035))
    collar(P, 2.63, 2.63, pt - 0.015, 0.075)

    # two main reactors
    for sx in (-1, 1):
        cx = sx * 0.60
        P.append(cyl((cx, 0.34, 1.14), 0.40, 1.24, MAT_BODY, 20))
        P.append(cyl((cx, 0.34, 1.83), 0.40, 0.16, MAT_BODY, 20, r2=0.28))
        P.append(cyl((cx, 0.34, 0.46), 0.40, 0.14, MAT_BODY, 20, r2=0.30))
        for z in (0.72, 1.58):
            P.append(cyl((cx, 0.34, z), 0.425, 0.065, MAT_ACCENT, 20))
        P.append(box((cx, 0.34, 0.44), (1.00, 1.00, 0.16), MAT_FRAME, 0.02))
        if sx > 0:
            P.append(cyl((cx, 0.34, 1.02), 0.41, 0.075, MAT_BODY, 20))
    # reagent column at the front, smaller and darker
    P.append(cyl((0.0, -0.52, 0.98), 0.27, 0.98, MAT_BODY, 18))
    P.append(cyl((0.0, -0.52, 1.50), 0.27, 0.12, MAT_BODY, 18, r2=0.19))
    P.append(cyl((0.0, -0.52, 0.46), 0.30, 0.16, MAT_FRAME, 18))
    P.append(cyl((0.0, -0.52, 1.28), 0.285, 0.06, MAT_BODY, 18))
    # manifold across the two reactor heads
    P.append(cyl((0.0, 0.34, 1.95), 0.085, 1.62, MAT_ACCENT, 14, 'X'))
    for x in (-0.60, 0.0, 0.60):
        P.append(flange((x, 0.34, 1.95), 0.135, 0.05, 'X', MAT_ACCENT, 14))
    for sx in (-1, 1):
        P.append(cyl((sx * 0.60, 0.34, 1.88), 0.075, 0.22, MAT_ACCENT, 12))
    P.append(cyl((0.60, -0.10, 1.62), 0.075, 0.50, MAT_ACCENT, 12, 'Y'))
    P.append(flange((0.60, 0.08, 1.62), 0.118, 0.05, 'Y', MAT_ACCENT, 12))
    # walkway with a bare-steel handrail.  It has to bite the reagent column behind it:
    # when its front edge merely grazes the column wall the union leaves a non-manifold
    # seam, so the deck is deepened to overlap the vessel properly.
    P.append(box((-0.10, -0.06, 1.04), (2.10, 0.50, 0.075), MAT_BODY, 0.012))
    railing(P, -1.10, 0.92, -0.235, 1.30, 4)
    ladder(P, 1.16, 0.02, 0.50, 1.20, 0.34, 4)
    # condenser block + control cabinet
    P.append(box((0.94, 0.62, 1.30), (0.44, 0.52, 0.66), MAT_FRAME, 0.02))
    for i in range(4):
        P.append(box((1.14, 0.62, 1.08 + i * 0.15), (0.045, 0.44, 0.055), MAT_ACCENT,
                     0.006))
    P.append(box((-0.86, -0.62, 1.02), (0.62, 0.30, 0.52), MAT_FRAME, 0.016))
    P.append(box((-0.86, -0.775, 1.02), (0.50, 0.045, 0.34), MAT_BODY, 0.006))
    for dy in (0.0, -0.03):
        P += lamp((-0.98, -0.79 + dy, 1.12), size=(0.075, 0.06, 0.06))
    P.append(box((-0.86, -0.79, 0.90), (0.40, 0.04, 0.05), MAT_BODY, 0.004, 'signal'))
    # process runs, three flanges each
    P += wall_pipe('Y', -1.06, 0.30, 1.00, 0.66, r=0.048, flanges=(0.46, 0.86))
    P += wall_pipe_z(-1.06, 1.00, 0.50, 1.10, r=0.048, flanges=(0.80,), axis='X')
    P += wall_pipe_z(1.28, 0.20, 0.50, 1.00, r=0.042, flanges=(0.74,), axis='X')
    for sx in (-1, 1):
        P += grille((sx * 1.355, 0.06, 0.22), (0.06, 0.86, 0.16), MAT_FRAME, 5, 'X')
    return P


# --------------------------------------------------------------------------- #
# SM_storage_tank - vertical tank, 2 x 2 m
# --------------------------------------------------------------------------- #
def build_storage_tank():
    """A tank has one job: hold volume.  The bands, the skirt and the manway do the
    reading, so it never becomes a plain drum."""
    P = []
    pt = footing(P, 0.89, 0.28, 0.28, 0.09)
    P.append(cyl((0, 0, 0.36), 0.80, 0.22, MAT_FRAME, 22))
    P.append(cyl((0, 0, 1.10), 0.72, 1.30, MAT_BODY, 24))
    for z in (0.70, 1.10, 1.48):
        P.append(cyl((0, 0, z), 0.742, 0.058, MAT_ACCENT, 24))
    P.append(cyl((0, 0, 1.83), 0.72, 0.18, MAT_BODY, 24, r2=0.34))
    # signal band at the shoulder, where the shell turns in - structure, not a sticker
    P.append(cyl((0, 0, 1.735), 0.738, 0.085, MAT_BODY, 24, mode='signal'))
    P.append(cyl((0, 0, 0.53), 0.735, 0.075, MAT_BODY, 24))
    # manway: the one place a person goes in
    P.append(cyl((0, 0, 1.96), 0.24, 0.12, MAT_ACCENT, 16))
    P.append(flange((0, 0, 2.04), 0.28, 0.05, 'Z', MAT_ACCENT, 16))
    P.append(cyl((0, 0, 2.09), 0.155, 0.045, MAT_FRAME, 12))
    for k in range(3):
        a = math.radians(k * 120)
        P.append(box((math.cos(a) * 0.10, math.sin(a) * 0.10, 2.12),
                     (0.16, 0.035, 0.03), MAT_FRAME, 0.004))
    # ladder on the +x flank
    ladder(P, 0.755, 0.0, 0.55, 1.72, 0.34, 5)
    P.append(box((0.755, 0.0, 1.78), (0.38, 0.06, 0.05), MAT_ACCENT, 0.005))
    # outlet with a hand valve, bare steel
    P.append(cyl((0, -0.66, 0.60), 0.078, 0.34, MAT_ACCENT, 14, 'Y'))
    P.append(flange((0, -0.80, 0.60), 0.122, 0.05, 'Y', MAT_ACCENT, 14))
    P.append(cyl((0, -0.86, 0.60), 0.17, 0.045, MAT_FRAME, 12, 'Y'))
    for k in range(3):
        a = math.radians(k * 60)
        P.append(box((math.cos(a) * 0.14, -0.885, 0.60 + math.sin(a) * 0.14),
                     (0.14, 0.03, 0.03), MAT_ACCENT, 0.004))
    # tank top riser + a second, flanged run at the skirt
    P.append(cyl((0.34, 0.34, 1.98), 0.062, 0.30, MAT_ACCENT, 12))
    P.append(flange((0.34, 0.34, 2.10), 0.098, 0.045, 'Z', MAT_ACCENT, 12))
    P += wall_pipe('X', 0.60, -0.40, 0.34, 0.44, r=0.046, flanges=(-0.22, 0.16))
    P += lamp((-0.30, -0.71, 0.86), size=(0.11, 0.07, 0.08))
    P += grille((0.0, -0.795, 0.36), (0.44, 0.06, 0.14), MAT_FRAME, 4, 'Y')
    return P


# --------------------------------------------------------------------------- #
# SM_generator - turbine genset, 3 x 2 m
# --------------------------------------------------------------------------- #
def build_generator():
    """Turbine barrel into the generator block, exhaust up the stack, radiator at the
    front.  The horizontal barrel against the vertical stack is the whole silhouette."""
    P = []
    pt = footing(P, 1.35, 0.30, 0.32, 0.10, half_y=0.90)
    P.append(box((0, 0, pt + 0.07), (2.56, 1.68, 0.14), MAT_BODY, 0.035))
    collar(P, 2.63, 1.75, pt - 0.015, 0.075)

    # turbine barrel
    P.append(cyl((-0.42, 0.0, 1.06), 0.40, 1.34, MAT_BODY, 20, 'X'))
    P.append(cyl((-0.42, 0.0, 1.06), 0.435, 0.075, MAT_ACCENT, 20, 'X'))
    for x in (-1.02, 0.22):
        P.append(cyl((x, 0.0, 1.06), 0.42, 0.075, MAT_ACCENT, 20, 'X'))
    P.append(cyl((-1.10, 0.0, 1.06), 0.34, 0.10, MAT_FRAME, 18, 'X'))
    P.append(box((-0.42, 0.0, 0.62), (1.10, 0.60, 0.20), MAT_FRAME, 0.02))
    # generator block
    P.append(box((0.90, 0.0, 1.02), (0.90, 0.88, 0.94), MAT_BODY, 0.06))
    P.append(box((0.90, 0.0, 1.50), (0.96, 0.94, 0.055), MAT_FRAME, 0.014))
    P.append(cyl((0.34, 0.0, 1.02), 0.17, 0.16, MAT_ACCENT, 16, 'X'))
    # cooling fins on the +y flank: four distinct fins, spread across the face.  They
    # must not be coincident - four identical solids in one place make the exact solver
    # spit out a duplicate shell, which the connectivity check reports as components > 1.
    for i in range(4):
        fx = 0.90 + (i - 1.5) * 0.20
        P.append(box((fx, 0.452, 1.02), (0.115, 0.052, 0.40), MAT_FRAME, 0.006))
    # exhaust stack at the back, tied into the barrel
    P.append(cyl((-0.82, 0.44, 1.30), 0.19, 0.24, MAT_FRAME, 16))
    stack(P, -0.82, 0.44, 1.44, 0.15, 0.72)
    P.append(cyl((-0.82, 0.30, 1.22), 0.11, 0.30, MAT_ACCENT, 12, 'Y'))
    # radiator: a real louvre bank, front face
    P.append(box((1.28, 0.0, 1.06), (0.22, 0.72, 0.62), MAT_FRAME, 0.02))
    P += grille((1.385, 0.0, 1.06), (0.06, 0.56, 0.46), MAT_FRAME, 7, 'X')
    P.append(cyl((1.22, 0.0, 0.60), 0.058, 0.20, MAT_ACCENT, 12))
    # fuel and coolant runs
    P += wall_pipe('X', 0.46, -0.90, 0.10, 0.80, r=0.046, flanges=(-0.70, -0.10))
    P += wall_pipe_z(-0.42, -0.42, 0.50, 1.02, r=0.046, flanges=(0.76,), axis='Y')
    P.append(cyl((0.90, -0.46, 0.70), 0.09, 0.28, MAT_ACCENT, 12, 'Y'))
    P.append(flange((0.90, -0.58, 0.70), 0.135, 0.05, 'Y', MAT_ACCENT, 12))
    # cable duct into a junction box
    P.append(box((0.30, 0.44, 0.74), (0.44, 0.16, 0.14), MAT_FRAME, 0.012))
    P.append(box((0.10, 0.44, 0.52), (0.16, 0.16, 0.30), MAT_FRAME, 0.01))
    P += lamp((1.30, -0.30, 1.42), axis='X', size=(0.075, 0.10, 0.085))
    P.append(box((0.62, 0.455, 0.90), (0.24, 0.05, 0.14), MAT_BODY, 0.006, 'signal'))
    for sx in (-1, 1):
        P += grille((sx * 1.355, 0.0, 0.20), (0.06, 0.70, 0.16), MAT_FRAME, 5, 'X')
    return P


# --------------------------------------------------------------------------- #
# T2 machines: modelled to their own footprint, never a scaled T1.
# They are clean white with no weathering, carry a little more signal area, and each
# adds one visible upgrade module.
# --------------------------------------------------------------------------- #
def build_assembler_2():
    """Twin-station fabricator, 4 x 4 m: two rams on one portal, a wider roller table, and
    a bolt-on heat exchanger as the tier upgrade."""
    P = []
    pt = footing(P, 1.80, 0.32, 0.36, 0.10)
    P.append(box((0, 0.12, pt + 0.075), (3.56, 3.56, 0.15), MAT_BODY, 0.038))
    collar(P, 3.63, 3.63, pt - 0.01, 0.08)
    BX, BY = 0.0, 0.62
    BW, BD = 2.92, 1.98

    P.append(box((BX, BY, 1.10), (BW, BD, 1.10), MAT_BODY, 0.08))
    P.append(box((BX, BY - 0.04, 1.72), (2.50, 1.66, 0.16), MAT_BODY, 0.03))
    P.append(box((BX, BY + 0.30, 1.83), (1.76, 1.16, 0.15), MAT_FRAME, 0.022))
    RZ, RW = 1.815, 0.062
    for dy in (-1, 1):
        P.append(box((BX, BY - 0.04 + dy * 0.78, RZ), (2.44, RW, 0.08), MAT_BODY,
                     0.010, 'signal'))
    for dx in (-1, 1):
        P.append(box((BX + dx * 1.20, BY - 0.04, RZ), (RW, 1.58, 0.08), MAT_BODY,
                     0.010, 'signal'))

    # roller table: wide enough that the two stations are both fed
    TY = -1.02
    P.append(box((0, TY, 0.56), (2.70, 0.94, 0.22), MAT_FRAME, 0.028))
    P.append(box((0, TY - 0.02, 0.695), (2.64, 0.88, 0.075), MAT_BODY, 0.014))
    for y in (-1.355, -1.115, -0.875, -0.635):
        P.append(cyl((0, y, 0.775), 0.076, 2.44, MAT_ACCENT, 14, 'X'))
    for sx in (-1, 1):
        P.append(box((sx * 1.315, TY, 0.64), (0.075, 0.96, 0.11), MAT_FRAME, 0.01))
        P.append(box((sx * 1.29, TY - 0.02, 0.83), (0.055, 0.90, 0.15), MAT_FRAME, 0.008))
        P.append(box((sx * 1.14, TY, 0.44), (0.17, 0.70, 0.34), MAT_FRAME, 0.012))
    P.append(prism((0, TY - 0.44, 0.725), (2.44, 0.12, 0.06), MAT_ACCENT, (1.0, 1.0),
                   0.008))
    P.append(box((0, TY - 0.33, 0.62), (2.56, 0.16, 0.075), MAT_ACCENT, 0.008))
    P.append(box((0, TY - 0.05, 0.57), (2.60, 0.08, 0.05), MAT_BODY, 0.008, 'signal'))

    # loading ports behind the table: two of them
    PY = BY - BD * 0.5 - 0.04 + 0.022
    for dx in (-0.72, 0.72):
        P += frame_ring((dx, PY, 1.02), (0.90, 0, 0.52), 0.075, 0.10, MAT_BODY)
        P.append(box((dx, PY + 0.014, 1.02), (0.72, 0.06, 0.35), MAT_FRAME, 0.01))
        P.append(box((dx, PY - 0.02, 0.92), (0.50, 0.09, 0.14), MAT_ACCENT, 0.006))

    # twin-ram portal over the table
    for sx in (-1, 1):
        P.append(box((sx * 1.28, -0.90, 0.40), (0.40, 0.42, 0.12), MAT_FRAME, 0.018))
        P.append(box((sx * 1.28, -0.90, 1.30), (0.30, 0.30, 1.68), MAT_FRAME, 0.028))
        P.append(box((sx * 1.28, -0.90, 2.20), (0.38, 0.38, 0.15), MAT_FRAME, 0.02))
    P.append(box((0.0, -0.90, 2.11), (2.66, 0.28, 0.28), MAT_FRAME, 0.028))
    for dx in (-0.70, 0.70):
        P.append(box((dx, -1.00, 2.11), (0.26, 0.44, 0.26), MAT_FRAME, 0.026))
        P.append(cyl((dx, -1.24, 1.82), 0.092, 0.50, MAT_ACCENT, 14))
        P.append(flange((dx, -1.24, 2.03), 0.128, 0.05, 'Z', MAT_ACCENT, 14))
        P.append(box((dx, -1.24, 1.50), (0.32, 0.32, 0.32), MAT_BODY, 0.026))
        P.append(cyl((dx, -1.24, 1.32), 0.155, 0.055, MAT_ACCENT, 14))
        P.append(box((dx + 0.19, -1.24, 1.50), (0.19, 0.18, 0.12), MAT_FRAME, 0.008))
    P.append(box((0.0, -0.90, 1.82), (0.60, 0.20, 0.20), MAT_FRAME, 0.014))

    # front face: console, lamps, louvres
    FY = PY
    P += split_panels((-1.02, FY, 1.40), (1.30, 0.44, 0), 'Y', 2, 0.06, 0.075)
    P.append(box((1.02, FY + 0.012, 1.36), (1.36, 0.075, 0.46), MAT_FRAME, 0.012))
    P.append(box((1.02, FY - 0.010, 1.36), (1.16, 0.055, 0.30), MAT_BODY, 0.006))
    for dx in (0.60, 0.78, 0.96):
        P += lamp((dx, FY - 0.032, 1.46), size=(0.06, 0.045, 0.05))
    P.append(box((1.02, FY - 0.030, 1.22), (0.90, 0.045, 0.065), MAT_BODY, 0.004, 'signal'))
    P += grille((-1.02, FY - 0.006, 1.36), (0.86, 0.06, 0.34), MAT_FRAME, 6, 'Y')

    # upgrade module: finned exchanger bolted to the right flank, with pipework
    heat_exchanger(P, 1.50, 0.42, 1.06, w=0.40, d=0.56, h=0.72, axis='X')
    P += wall_pipe('Y', 1.46, 0.10, 0.86, 1.46, r=0.048, flanges=(0.34, 0.70))
    P += wall_pipe_z(1.46, 0.86, 1.30, 1.92, r=0.048, flanges=(1.62,), axis='X')

    # outfeed on the far right and the back coolant bank
    P.append(box((1.48, 1.28, 0.90), (0.40, 0.84, 0.34), MAT_ACCENT, 0.02))
    P.append(prism((1.60, 1.28, 0.84), (0.16, 0.70, 0.12), MAT_ACCENT, (1.0, 1.0), 0.01))
    P.append(box((1.48, 1.28, 1.09), (0.36, 0.78, 0.05), MAT_BODY, 0.008, 'signal'))
    BYb = BY + BD * 0.5 + 0.04 - 0.022
    P += split_panels((0, BYb, 0.92), (1.20, 0.62, 0), 'Y', 2, 0.066, 0.075, stripe=False)
    P += wall_pipe('X', BYb - 0.012, -1.30, 0.50, 1.30, r=0.055, flanges=(-1.14, 0.34))
    P += wall_pipe_z(BYb - 0.012, 0.50, 0.62, 1.34, r=0.055, flanges=(0.74,), axis='Y')
    P.append(cyl((0.50, BY + 0.42, 1.90), 0.16, 0.30, MAT_FRAME, 16))
    P.append(cyl((0.50, BY + 0.42, 2.06), 0.175, 0.06, MAT_ACCENT, 16))
    for sx in (-1, 1):
        P += grille((sx * 1.805, 0.12, 0.24), (0.07, 1.10, 0.17), MAT_FRAME, 5, 'X')
    return P


def build_furnace_2():
    """3 x 3 m shaft furnace: taller, twin flue, and a side heat exchanger that recovers
    the off-gas before it leaves the stack."""
    P = []
    pt = footing(P, 1.35, 0.32, 0.32, 0.10)
    P.append(box((0, 0, pt + 0.075), (2.56, 2.56, 0.15), MAT_BODY, 0.038))
    collar(P, 2.63, 2.63, pt - 0.01, 0.08)
    HW = 0.98
    BZ0, BZ1 = 0.66, 2.20

    P.append(box((0, 0, (BZ0 + BZ1) * 0.5), (HW * 2, HW * 2, BZ1 - BZ0), MAT_BODY, 0.085))
    JZ0, JZ1 = 1.10, 1.72
    JW = 1.07
    P.append(box((0, 0, (JZ0 + JZ1) * 0.5), (JW * 2, JW * 2, JZ1 - JZ0), MAT_FRAME, 0.05))
    for z in (JZ0 + 0.03, JZ1 - 0.03):
        P.append(box((0, 0, z), (JW * 2 + 0.016, JW * 2 + 0.016, 0.060), MAT_FRAME, 0.008))
    for i in range(3):
        off = -0.60 + i * 0.60
        for sy in (-1, 1):
            P.append(box((off, sy * (JW + 0.012), (JZ0 + JZ1) * 0.5),
                         (0.085, 0.028, JZ1 - JZ0 - 0.10), MAT_BODY, 0.008))
        for sx in (-1, 1):
            P.append(box((sx * (JW + 0.012), off, (JZ0 + JZ1) * 0.5),
                         (0.028, 0.085, JZ1 - JZ0 - 0.10), MAT_BODY, 0.008))
    for i in range(3):
        off = -0.60 + i * 0.60
        for sy in (-1, 1):
            for z in (JZ0 + 0.03, JZ1 - 0.03):
                P.append(box((off, sy * (JW + 0.019), z), (0.10, 0.038, 0.084),
                             MAT_ACCENT, 0.006))
        for sx in (-1, 1):
            for z in (JZ0 + 0.03, JZ1 - 0.03):
                P.append(box((sx * (JW + 0.019), off, z), (0.038, 0.10, 0.084),
                             MAT_ACCENT, 0.006))

    # stepped shoulder + big open charge hopper
    P.append(box((0, 0.06, 2.30), (1.68, 1.58, 0.22), MAT_BODY, 0.055))
    P.append(box((0, 0.06, 2.435), (1.76, 1.66, 0.06), MAT_FRAME, 0.014))
    P.append(box((0, 0.06, 2.485), (1.60, 1.50, 0.04), MAT_BODY, 0.012))
    hopper(P, 0, -0.04, (1.22, 1.10), (1.56, 1.42), 2.50, 0.38, rim=(1.78, 1.62))

    # twin flues at the back corners, tied together by a cross duct
    for sx in (-1, 1):
        P.append(cyl((sx * 0.80, 0.86, 2.10), 0.20, 0.16, MAT_FRAME, 16))
        stack(P, sx * 0.80, 0.86, 2.26, 0.155, 0.78)
    P.append(cyl((0, 0.86, 2.72), 0.105, 1.44, MAT_ACCENT, 12, 'X'))
    P.append(flange((0, 0.86, 2.72), 0.155, 0.05, 'X', MAT_ACCENT, 12))

    # tap spout, front
    P.append(box((0.34, -0.90, 0.66), (0.40, 0.34, 0.30), MAT_ACCENT, 0.024))
    P.append(prism((0.34, -1.09, 0.58), (0.30, 0.24, 0.11), MAT_ACCENT, (0.78, 0.86),
                   0.012))
    P.append(box((0.34, -0.92, 0.83), (0.36, 0.30, 0.05), MAT_BODY, 0.008, 'signal'))

    # inspection door, window and lamps on the front
    FY = -(HW + 0.04 - 0.022)
    P += split_panels((-0.52, FY, 0.92), (0.80, 0.56, 0), 'Y', 2, 0.064, 0.078)
    P += frame_ring((-0.52, FY, 1.90), (0.54, 0, 0.32), 0.056, 0.10, MAT_BODY)
    P.append(box((-0.52, FY + 0.012, 1.90), (0.42, 0.055, 0.20), MAT_FRAME, 0.006))
    P += lamp((-0.90, FY + 0.004, 1.98), size=(0.10, 0.07, 0.075))
    P += lamp((0.10, FY + 0.004, 1.98), size=(0.10, 0.07, 0.075))

    # upgrade module: off-gas heat exchanger on the right flank
    heat_exchanger(P, 1.16, -0.30, 1.10, w=0.42, d=0.58, h=0.80, axis='X')
    P += wall_pipe('Y', 1.10, 0.20, 0.92, 1.50, r=0.052, flanges=(0.46, 0.80))
    P += wall_pipe('X', 1.10, -0.72, 0.34, 0.72, r=0.052, flanges=(-0.56, 0.18))
    # left coolant riser
    LX = -(HW + 0.05 - 0.03)
    P += wall_pipe_z(LX, -0.62, 0.50, 1.48, r=0.055, flanges=(0.66, 1.38))
    P.append(cyl((LX + 0.02, -0.62, 1.06), 0.10, 0.10, MAT_FRAME, 14))
    # rear access hatch + duct
    BYb = HW + 0.04 - 0.022
    P += split_panels((0, BYb, 0.92), (0.90, 0.58, 0), 'Y', 2, 0.064, 0.078, stripe=False)
    P.append(box((0, BYb + 0.014, 1.78), (0.86, 0.07, 0.36), MAT_BODY, 0.014))
    P += grille((0.34, BYb - 0.006, 1.30), (0.70, 0.06, 0.34), MAT_FRAME, 6, 'Y')
    for sx in (-1, 1):
        P += grille((sx * 1.355, 0.0, 0.24), (0.06, 0.90, 0.16), MAT_FRAME, 5, 'X')
    return P


def build_crusher_2():
    """3 x 3 m double-roll crusher: one flywheel per roll, twin drive guards, and a raised
    surge hopper on legs as the tier upgrade."""
    P = []
    pt = footing(P, 1.35, 0.32, 0.34, 0.10)
    P.append(box((0, 0, 0.94), (2.30, 1.92, 0.98), MAT_BODY, 0.08))
    collar(P, 2.37, 1.99, 0.445, 0.08)
    for sx in (-1, 1):
        for off in (-0.66, -0.22, 0.22, 0.66):
            P.append(box((sx * 1.16, off, 0.96), (0.034, 0.11, 0.84), MAT_BODY, 0.008))
    # feed box + mouth.  `prism`'s fourth argument is a *scale factor* for the +Z face,
    # not a size: passing 1.90 there flares the box to 1.63 m half-width and blows the
    # footprint on its own.
    P.append(prism((0, -0.02, 1.62), (1.72, 1.50, 0.42), MAT_BODY, (1.10, 1.10), 0.026))
    mouth(P, 0, -0.02, 1.86, 1.64, 1.90)
    # two flywheels, one per roll
    for sx in (-1, 1):
        flywheel(P, sx * 1.24, 0.0, 0.92, 0.46)
        P.append(prism((sx * 1.18, 0.0, 1.46), (0.24, 0.34, 0.26), MAT_FRAME, (1.0, 1.0),
                       0.014))
    P.append(cyl((0, 0.0, 0.92), 0.26, 1.70, MAT_ACCENT, 16, 'X'))
    # discharge chute, front
    P.append(box((0, -1.06, 0.62), (0.94, 0.36, 0.28), MAT_ACCENT, 0.022))
    P.append(prism((0, -1.18, 0.50), (0.76, 0.24, 0.14), MAT_ACCENT, (0.80, 0.86), 0.012))
    P.append(box((0, -1.06, 0.78), (0.86, 0.32, 0.05), MAT_BODY, 0.008, 'signal'))
    # upgrade module: surge hopper on four legs above the feed box
    for sx in (-1, 1):
        for sy in (-1, 1):
            P.append(box((sx * 0.66, -0.02 + sy * 0.52, 2.30), (0.12, 0.12, 0.60),
                         MAT_FRAME, 0.01))
    P.append(box((0, -0.02, 2.62), (1.48, 1.16, 0.44), MAT_BODY, 0.05))
    P.append(box((0, -0.02, 2.86), (1.56, 1.24, 0.06), MAT_FRAME, 0.014))
    hopper(P, 0, -0.02, (1.30, 1.00), (1.58, 1.22), 2.90, 0.34, rim=(1.80, 1.42))
    P.append(box((0, -0.02, 2.60), (1.40, 1.10, 0.05), MAT_BODY, 0.006, 'signal'))
    # coolant + lubricant runs
    P += wall_pipe('X', -0.96, -0.60, 0.60, 0.60, r=0.046, flanges=(-0.40, 0.40))
    P += wall_pipe_z(-1.16, 0.52, 0.55, 1.40, r=0.046, flanges=(0.78,), axis='X')
    P += wall_pipe_z(1.16, -0.52, 0.55, 1.30, r=0.046, flanges=(0.72,), axis='X')
    for sx in (-1, 1):
        P += grille((sx * 1.355, 0.0, 0.24), (0.06, 1.10, 0.17), MAT_FRAME, 5, 'X')
    P += lamp((-0.66, -0.985, 1.30), size=(0.12, 0.075, 0.09))
    P += split_panels((0.66, 0.985, 0.94), (0.86, 0.56, 0), 'Y', 2, 0.06, 0.075,
                      stripe=False)
    return P


def build_chemical_plant_2():
    """4 x 4 m reactor house: three vessels, a condenser bank, a full catwalk, and a
    control cabinet as the tier upgrade."""
    P = []
    pt = footing(P, 1.80, 0.32, 0.36, 0.10)
    P.append(box((0, 0.06, pt + 0.075), (3.56, 3.56, 0.15), MAT_BODY, 0.038))
    collar(P, 3.63, 3.63, pt - 0.01, 0.08)

    for cx in (-1.10, 0.0, 1.10):
        P.append(cyl((cx, 0.62, 1.24), 0.44, 1.36, MAT_BODY, 22))
        P.append(cyl((cx, 0.62, 2.00), 0.44, 0.18, MAT_BODY, 22, r2=0.30))
        P.append(cyl((cx, 0.62, 0.50), 0.44, 0.16, MAT_BODY, 22, r2=0.32))
        for z in (0.80, 1.70):
            P.append(cyl((cx, 0.62, z), 0.468, 0.068, MAT_ACCENT, 22))
        P.append(box((cx, 0.62, 0.48), (1.06, 1.06, 0.17), MAT_FRAME, 0.02))
        P.append(cyl((cx, 0.62, 1.10), 0.455, 0.075, MAT_BODY, 22))
    # manifold tying all three heads
    P.append(cyl((0, 0.62, 2.14), 0.09, 2.72, MAT_ACCENT, 14, 'X'))
    for cx in (-1.10, 0.0, 1.10):
        P.append(flange((cx, 0.62, 2.14), 0.14, 0.05, 'X', MAT_ACCENT, 14))
        P.append(cyl((cx, 0.62, 2.06), 0.08, 0.22, MAT_ACCENT, 12))
    P.append(cyl((1.36, 0.62, 1.86), 0.08, 0.56, MAT_ACCENT, 12, 'Y'))
    P.append(flange((1.36, 1.10, 1.86), 0.125, 0.05, 'Y', MAT_ACCENT, 12))
    # reagent column at the front
    P.append(cyl((-0.30, -0.72, 1.02), 0.30, 1.06, MAT_BODY, 18))
    P.append(cyl((-0.30, -0.72, 1.58), 0.30, 0.13, MAT_BODY, 18, r2=0.21))
    P.append(cyl((-0.30, -0.72, 0.50), 0.33, 0.17, MAT_FRAME, 18))
    P.append(cyl((-0.30, -0.72, 1.34), 0.315, 0.06, MAT_BODY, 18))
    P.append(cyl((-0.30, -0.72, 1.66), 0.075, 0.26, MAT_ACCENT, 12))
    # condenser bank on the right flank
    P.append(box((1.44, -0.10, 1.24), (0.44, 0.62, 0.80), MAT_FRAME, 0.02))
    for i in range(5):
        P.append(box((1.665, -0.10, 0.94 + i * 0.15), (0.05, 0.52, 0.058), MAT_ACCENT,
                     0.006))
    # catwalk across the front with a handrail and a ladder
    P.append(box((0.0, -0.28, 1.16), (2.90, 0.50, 0.08), MAT_BODY, 0.014))
    railing(P, -1.44, 1.44, -0.51, 1.44, 5)
    ladder(P, 1.56, -0.28, 0.56, 1.32, 0.36, 4)
    # upgrade module: control cabinet with its own lamps
    P.append(box((-1.46, -0.90, 1.06), (0.56, 0.36, 0.94), MAT_FRAME, 0.018))
    P.append(box((-1.46, -1.09, 1.06), (0.44, 0.05, 0.72), MAT_BODY, 0.006))
    for dz in (0.24, 0.10, -0.04):
        P += lamp((-1.32, -1.115, 1.06 + dz), size=(0.075, 0.055, 0.055))
    P.append(box((-1.46, -1.115, 0.68), (0.38, 0.04, 0.05), MAT_BODY, 0.004, 'signal'))
    # process runs
    P += wall_pipe('X', 1.30, -0.86, 0.60, 0.82, r=0.052, flanges=(-0.70, 0.44))
    P += wall_pipe_z(1.30, -0.86, 0.60, 1.10, r=0.052, flanges=(0.92,), axis='Y')
    P += wall_pipe_z(-1.10, 1.30, 0.62, 1.50, r=0.052, flanges=(1.02,), axis='X')
    for sx in (-1, 1):
        P += grille((sx * 1.805, 0.06, 0.24), (0.07, 1.10, 0.17), MAT_FRAME, 5, 'X')
    return P


def build_storage_tank_2():
    """3 x 3 m tank pair with an equalising manifold and a pump skid: the upgrade is the
    transfer hardware, not a bigger drum."""
    P = []
    pt = footing(P, 1.32, 0.30, 0.30, 0.09)
    P.append(box((0, 0.10, pt + 0.07), (2.56, 2.56, 0.14), MAT_BODY, 0.035))
    collar(P, 2.63, 2.63, pt - 0.015, 0.075)
    for sx in (-1, 1):
        cx = sx * 0.66
        P.append(cyl((cx, 0.24, 0.44), 0.58, 0.20, MAT_FRAME, 22))
        P.append(cyl((cx, 0.24, 1.16), 0.56, 1.28, MAT_BODY, 24))
        for z in (0.74, 1.14, 1.52):
            P.append(cyl((cx, 0.24, z), 0.578, 0.055, MAT_ACCENT, 24))
        P.append(cyl((cx, 0.24, 1.87), 0.56, 0.18, MAT_BODY, 24, r2=0.28))
        P.append(cyl((cx, 0.24, 2.00), 0.20, 0.10, MAT_ACCENT, 14))
        P.append(flange((cx, 0.24, 2.06), 0.24, 0.045, 'Z', MAT_ACCENT, 14))
        P.append(cyl((cx, 0.24, 0.58), 0.575, 0.07, MAT_BODY, 24))
    # equalising manifold between the two shells
    P.append(cyl((0, 0.24, 1.94), 0.085, 0.90, MAT_ACCENT, 14, 'X'))
    P.append(flange((0, 0.24, 1.94), 0.135, 0.05, 'X', MAT_ACCENT, 14))
    P.append(cyl((0, 0.24, 1.72), 0.075, 0.44, MAT_ACCENT, 12))
    P.append(box((0, 0.24, 1.52), (0.22, 0.22, 0.16), MAT_FRAME, 0.01))
    # platform between the tanks
    P.append(box((0, -0.30, 1.06), (1.10, 0.62, 0.075), MAT_BODY, 0.012))
    railing(P, -0.52, 0.52, -0.60, 1.34, 3)
    ladder(P, 0.98, 0.24, 0.52, 1.24, 0.34, 4)
    # upgrade module: pump skid with motor and two flanged runs
    P.append(box((-1.14, -0.78, 0.62), (0.56, 0.46, 0.16), MAT_FRAME, 0.014))
    P.append(cyl((-1.14, -0.78, 0.86), 0.16, 0.36, MAT_ACCENT, 14, 'X'))
    P.append(box((-0.86, -0.78, 0.90), (0.26, 0.28, 0.30), MAT_BODY, 0.016))
    P.append(cyl((-1.14, -0.78, 0.86), 0.185, 0.055, MAT_ACCENT, 14, 'Y'))
    # the run has to bite the shell, not graze it: a pipe laid tangent to the cylinder
    # wall at y = -0.265 meets it at exactly one line and the union leaves a
    # non-manifold seam there.
    P += wall_pipe('X', -0.26, -1.28, -0.76, 0.66, r=0.05, flanges=(-1.10, -0.90))
    P += wall_pipe_z(0.24, 0.62, 0.62, 1.20, r=0.05, flanges=(0.86,), axis='Y')
    for sx in (-1, 1):
        P += grille((sx * 1.305, 0.10, 0.22), (0.06, 0.80, 0.16), MAT_FRAME, 5, 'X')
    P += lamp((-0.42, -0.05, 1.90), size=(0.11, 0.07, 0.08))
    P.append(box((0.42, 0.24, 2.08), (0.20, 0.20, 0.06), MAT_BODY, 0.006, 'signal'))
    return P


BUILDERS = {
    'miner': (build_miner, (2, 2)),
    'furnace': (build_furnace, (2, 2)),
    'assembler': (build_assembler, (3, 3)),
    'crusher': (build_crusher, (2, 2)),
    'foundry': (build_foundry, (3, 3)),
    'chemical_plant': (build_chemical_plant, (3, 3)),
    'storage_tank': (build_storage_tank, (2, 2)),
    'generator': (build_generator, (3, 2)),
    'assembler_2': (build_assembler_2, (4, 4)),
    'furnace_2': (build_furnace_2, (3, 3)),
    'crusher_2': (build_crusher_2, (3, 3)),
    'chemical_plant_2': (build_chemical_plant_2, (4, 4)),
    'storage_tank_2': (build_storage_tank_2, (3, 3)),
}
