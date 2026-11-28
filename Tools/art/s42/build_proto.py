# -*- coding: utf-8 -*-
"""S41c prototype build: furnace (2x2) + assembler (3x3), LOD0/LOD1."""
import os
import sys
import json
import math

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy
import kit
from kit import (W, D, M, box, rbox, taper, pipe, flange, pipe_run, port, grille,
                 strake, latch, hinge, foot)

OUT = r'E:\gameset\Art\MachineDesigns\s42'


# --------------------------------------------------------------------------- #
# FURNACE 2x2  (limit +-0.95)
# --------------------------------------------------------------------------- #
def furnace_parts(lod):
    """2x2 smelter.  Vertical continuity: one column, stepped by *recessed*
    dark seam bands (a groove 6-7 cm deep), never by proud collars."""
    P = []
    # --- corner foot pads + plinth (the machine's base, wider than the column)
    for sx in (-1, 1):
        for sy in (-1, 1):
            P.append(foot(sx * 0.76, sy * 0.76, 0.16, 0.10, M))
    P.append(rbox(0, 0, 0.08, 0.22, 1.60, 1.60, 0.11, D))            # plinth

    # --- column: hearth body -> recessed seam -> jacket body -> seam -> exchanger
    P.append(rbox(0, 0, 0.19, 0.86, 1.46, 1.46, 0.16, W))            # hearth body
    P.append(rbox(0, 0, 0.80, 0.98, 1.30, 1.30, 0.12, D))            # seam A (inset)
    P.append(rbox(0, 0, 0.94, 1.44, 1.40, 1.40, 0.15, W))            # jacket body
    P.append(rbox(0, 0, 1.44, 1.62, 1.26, 1.26, 0.11, D))            # seam B (inset)
    P.append(rbox(0, 0, 1.56, 2.02, 1.22, 1.22, 0.13, W))            # exchanger body
    P.append(rbox(0, 0, 2.00, 2.11, 1.08, 1.08, 0.10, D))            # top cap

    # --- vertical panel splits: recessed-looking dark ribs on the two visible faces
    for sx in (-1, 1):
        P.append(box(sx * 0.38, 0.733, 0.22, 0.83, 0.05, 0.022, D))
        P.append(box(0.733, sx * 0.38, 0.22, 0.83, 0.022, 0.05, D))
    for sx in (-1, 1):
        P.append(box(sx * 0.38, 0.703, 1.00, 1.41, 0.045, 0.020, D))
        P.append(box(0.703, sx * 0.38, 1.00, 1.41, 0.020, 0.045, D))

    P.append(rbox(0, 0, 2.00, 2.12, 1.22, 1.22, 0.13, D))            # top deck

    # --- chimney on the -Y half of the deck: bare metal, two flanges, real cowl
    P.append(pipe((0, -0.40, 2.06), (0, -0.40, 2.58), 0.150, mat=M, seg=18))
    P.append(flange((0, -0.40, 2.30), (0, 0, 1), 0.208, 0.044, M, 18))
    P.append(taper(0, -0.40, 2.56, 2.70, (0.42, 0.42), (0.54, 0.54), 0.08, 0.10, D))
    P.append(rbox(0, -0.40, 2.68, 2.76, 0.60, 0.60, 0.12, D))        # cowl cap

    # --- charge hopper on the +Y half of the deck: four real walls around an
    #     open mouth, so the silhouette says "ore goes in the top"
    hx, hy = 0.0, 0.22
    hw, hd, th = 0.35, 0.27, 0.062
    P.append(box(hx, hy + hd - th * 0.5, 2.06, 2.34, hw * 2, th, W))          # front
    P.append(box(hx, hy - hd + th * 0.5, 2.06, 2.34, hw * 2, th, W))          # back
    P.append(box(hx + hw - th * 0.5, hy, 2.06, 2.34, th, hd * 2 - th * 2, W))  # right
    P.append(box(hx - hw + th * 0.5, hy, 2.06, 2.34, th, hd * 2 - th * 2, W))  # left
    P.append(box(hx, hy, 2.06, 2.10, hw * 2 - th * 2.2, hd * 2 - th * 2.2, D))  # floor
    P.append(taper(hx, hy, 2.08, 2.26, (0.54, 0.34), (0.26, 0.16), 0.04, 0.03, D))  # throat

    # --- side control cabinet on -X: the asymmetric mass that breaks the box
    P.append(rbox(-0.76, -0.34, 0.62, 1.28, 0.22, 0.58, 0.05, W))
    P.append(rbox(-0.76, -0.34, 1.26, 1.32, 0.24, 0.60, 0.05, D))    # cabinet lid
    P += port(-0.34, 0.95, '-X', 0.34, 0.26, bez=0.028, proud=0.026,
              inner=0.010, mat_bez=D, mat_in=D, x=-0.865)
    P += latch(-0.34, -0.30, 0.72, face='-X', x=-0.815)
    # --- discharge: outlet housing + bare-metal flanged stub + hazard ring
    P.append(rbox(0.76, 0.0, 0.34, 0.66, 0.20, 0.42, 0.05, D))       # outlet housing
    P.append(pipe((0.84, 0, 0.50), (0.905, 0, 0.50), 0.097, mat=M, seg=18))
    P.append(flange((0.888, 0, 0.50), (1, 0, 0), 0.132, 0.030, M, 18))
    P.append(pipe((0.876, 0, 0.50), (0.900, 0, 0.50), 0.078, mat=D, seg=18))
    P.append(pipe((0.848, 0, 0.50), (0.876, 0, 0.50), 0.112, mat=W, seg=18))
    P.append(rbox(0.64, 0.0, 0.16, 0.37, 0.26, 0.34, 0.04, D))       # catch tray
    P.append(box(0.64, 0.0, 0.362, 0.377, 0.22, 0.28, W))            # tray hazard top

    # --- inspection door on +X (hinged, latched)
    P += port(0.0, 1.02, '+X', 0.50, 0.46, bez=0.042, proud=0.052, inner=0.014,
              mat_bez=W, mat_in=D, x=0.70)
    P += hinge(0.70, 1.02, -0.16)
    P += latch(0.70, 0.18, 1.02, face='+X', x=0.70)

    # --- observation window on +Y into the melt zone
    P += port(0.0, 1.18, '+Y', 0.42, 0.24, bez=0.036, proud=0.044, inner=0.012,
              mat_bez=D, mat_in=D, y=0.70)

    # --- cooling grille on +X of the jacket
    P += grille(0.0, 1.36, '+X', 0.60, 0.20, fins=5 if lod == 0 else 3,
                x=0.70, depth=0.05, mat_fin=D)

    # --- pipe run A: bare-metal riser on -X with two flanges
    P.append(pipe((-0.78, 0.34, 0.22), (-0.78, 0.34, 1.30), 0.060, mat=M, seg=16))
    P.append(flange((-0.78, 0.34, 0.44), (0, 0, 1), 0.090, 0.040, M, 16))
    P.append(flange((-0.78, 0.34, 1.10), (0, 0, 1), 0.090, 0.040, M, 16))
    P.append(pipe((-0.78, 0.34, 1.30), (-0.64, 0.34, 1.30), 0.060, mat=M, seg=16))

    # --- pipe run B: jacket inlet elbow on -Y
    P.append(pipe((-0.30, -0.70, 1.20), (-0.30, -0.80, 1.20), 0.064, mat=M, seg=16))
    P.append(pipe((-0.30, -0.80, 1.20), (-0.30, -0.80, 1.56), 0.064, mat=M, seg=16))
    P.append(flange((-0.30, -0.80, 1.38), (0, 0, 1), 0.092, 0.042, M, 16))
    P.append(flange((-0.30, -0.76, 1.20), (0, 1, 0), 0.092, 0.042, M, 16))

    # --- signal yellow: painted structural band along the jacket-top mass break,
    #     hazard top on the catch tray, and a real lamp housing + lens up front
    P.append(strake(0, 0, 1.330, 1.396, 1.4045, 1.4045, W, ch=0.15))   # painted band
    P.append(box(hx, hy + hd - th * 0.5, 2.322, 2.352, hw * 2, th, W))   # hopper lip
    P.append(box(0.30, 0.598, 1.60, 1.90, 0.10, 0.080, D))           # lamp housing
    P.append(box(0.30, 0.634, 1.64, 1.86, 0.062, 0.024, W))          # lamp lens
    return P


def furnace_yellow(lod):
    return [
        (-0.716, 0.716, -0.716, 0.716, 1.326, 1.400),   # structural band
        (-0.36, 0.36, 0.490, 0.520, 2.318, 2.356),      # hopper lip band
        (0.52, 0.76, -0.15, 0.15, 0.360, 0.379),        # tray hazard top
        (0.268, 0.332, 0.620, 0.648, 1.632, 1.868),     # status lamp lens
    ]


# --------------------------------------------------------------------------- #
# ASSEMBLER 3x3  (limit +-1.45)
# --------------------------------------------------------------------------- #
def assembler_parts(lod):
    """3x3 assembler.  Directional layout: a long low base slab carrying a
    processing tower at the -X end, an infeed table pushed out on +Y under a
    cantilever arm, and a discharge stub on +X.  The silhouette is deliberately
    NOT a cube: mass is stacked back-left, the work deck stays low front-right."""
    P = []
    # --- plinth + long main slab (long along X, so the footprint reads as a line)
    P.append(rbox(0, 0, 0.06, 0.20, 2.82, 2.82, 0.14, D))           # plinth
    P.append(rbox(-0.05, 0.02, 0.16, 0.86, 2.64, 2.10, 0.20, W))    # main slab
    # --- OPEN PROCESS DECK on the front-right: a belt channel sunk between two
    #     white cheek walls, running along Y from the infeed table back into the
    #     machine.  The channel is what makes the material path readable from
    #     geometry (the old version had a dead flat lid here).
    # Cheeks only stand 0.16 above the slab top (0.86).  Taller cheeks turn the
    # channel into an empty open-topped bin and hide the belt entirely at an
    # 18-degree camera elevation.
    P.append(rbox(0.20, 0.44, 0.86, 1.02, 0.40, 1.18, 0.09, W))     # left cheek
    P.append(rbox(1.09, 0.44, 0.86, 1.02, 0.34, 1.18, 0.08, W))     # right cheek
    P.append(rbox(0.66, 0.44, 0.880, 0.902, 0.56, 1.18, 0.05, D))   # channel floor
    P.append(rbox(0.66, -0.13, 0.86, 1.02, 0.56, 0.16, 0.05, D))    # channel back stop
    for ry in (0.02, 0.34, 0.66, 0.94):                              # belt slats
        P.append(box(0.66, ry, 0.896, 0.916, 0.46, 0.070, D))
    # --- processing tower at the -X end (two steps, chamfered)
    P.append(rbox(-0.62, 0.02, 1.06, 1.94, 1.30, 1.86, 0.18, W))    # tower body
    P.append(rbox(-0.62, 0.02, 1.88, 2.02, 1.14, 1.70, 0.12, D))    # tower seam
    # Roof base is deliberately 1 cm SMALLER than the seam above it and starts
    # INSIDE the seam solid: coplanar side faces between stacked prisms are what
    # makes the EXACT boolean emit sliver faces around the tower shoulders.
    P.append(taper(-0.62, 0.02, 1.96, 2.38, (1.12, 1.68), (1.00, 1.52), 0.15, 0.11, W))
    # The roof is a big blank plane otherwise; a service hatch plus two
    # stiffener ribs give the top face something to catch the key light.
    P.append(rbox(-0.62, 0.02, 2.375, 2.435, 0.62, 0.94, 0.06, D))   # hatch frame
    P.append(rbox(-0.62, 0.02, 2.430, 2.455, 0.48, 0.78, 0.05, W))   # hatch lid
    for ry in (-0.52, 0.56):
        P.append(box(-0.62, ry, 2.355, 2.395, 0.96, 0.055, D))       # roof ribs

    # --- vertical panel splits on the two camera-facing faces of the slab.
    #     Slab faces: +Y = 1.07, +X = 1.27.  A batten must BITE 3 cm into the
    #     body and stand 1.5 cm proud; a hair-thin box straddling the surface
    #     makes the EXACT boolean emit sliver faces (boundary edges).
    for sx in (-1, 1):
        P.append(box(0.04 + sx * 0.30, 1.0625, 0.22, 0.96, 0.050, 0.045, D))
        P.append(box(1.2625, -0.40 + sx * 0.36, 0.22, 0.96, 0.045, 0.050, D))

    # --- process window on the tower front (+Y) with real mullions, plus +X window
    P += port(-0.62, 1.52, '+Y', 1.02, 0.52, bez=0.046, proud=0.050, inner=0.014,
              mat_bez=D, mat_in=D, y=0.940)
    # The +X window must stay clear of the slab's 0.20 chamfer zone (y>0.87):
    # a bezel that straddles the chamfer plane makes EXACT emit a coplanar
    # sliver, which showed up as the single non-manifold edge.
    P += port(0.48, 0.60, '+X', 0.60, 0.52, bez=0.042, proud=0.046, inner=0.014,
              mat_bez=D, mat_in=D, x=1.262)
    for mx in (-0.94, -0.30):
        P.append(box(mx, 0.960, 1.28, 1.76, 0.034, 0.048, D))

    # --- infeed table on +Y, shoved out proud of the slab so it reads at 3/4.
    #     Its belt surface is FLUSH with the channel floor so the material path
    #     is one continuous line from the outside into the deck.
    ty = 1.10
    P.append(box(0.66, ty, 0.78, 0.866, 0.54, 0.58, W))              # deck
    for sx in (-1, 1):
        P.append(box(0.66 + sx * 0.255, ty, 0.760, 0.930, 0.060, 0.58, D))  # rails
    P.append(box(0.66, 1.36, 0.858, 0.886, 0.46, 0.16, W))           # entry lip (signal)
    for sx in (-1, 1):
        lx = 0.66 + sx * 0.215
        P.append(foot(lx, 1.30, 0.17, 0.16, D))                      # leg pad
        P.append(pipe((lx, 1.30, 0.12), (lx, 1.30, 0.80), 0.030, mat=M, seg=12))
        P.append(flange((lx, 1.30, 0.34), (0, 0, 1), 0.048, 0.026, M, 12))

    # --- cantilever manipulator: one thick ram off the tower head reaching out
    P.append(box(-0.10, 0.30, 2.06, 2.24, 0.30, 0.50, D))            # shoulder pad
    P.append(box(0.34, 0.62, 2.02, 2.20, 0.92, 0.19, D))             # arm tube
    P.append(box(0.66, 0.88, 2.00, 2.16, 0.20, 0.58, D))             # forearm link
    P.append(box(0.66, ty, 1.98, 2.12, 0.24, 0.24, W))               # wrist housing
    P.append(pipe((0.66, ty, 2.00), (0.66, ty, 1.30), 0.046, mat=M, seg=12))
    P.append(box(0.66, ty, 1.16, 1.32, 0.26, 0.16, M))               # gripper body
    for sx in (-1, 1):
        P.append(box(0.66 + sx * 0.086, ty, 1.02, 1.18, 0.046, 0.11, M))
    P.append(flange((0.66, ty, 1.52), (0, 0, 1), 0.072, 0.030, M, 12))

    # --- discharge on +X: housing + bare-metal flanged stub + catch tray
    P.append(rbox(1.18, -0.34, 0.34, 0.64, 0.22, 0.46, 0.05, D))
    P.append(pipe((1.24, -0.34, 0.48), (1.34, -0.34, 0.48), 0.080, mat=M, seg=16))
    P.append(flange((1.325, -0.34, 0.48), (1, 0, 0), 0.112, 0.028, M, 16))
    P.append(pipe((1.32, -0.34, 0.48), (1.334, -0.34, 0.48), 0.062, mat=D, seg=16))
    P.append(rbox(1.10, -0.34, 0.18, 0.34, 0.24, 0.34, 0.04, D))     # catch tray

    # --- access door on -X of the slab, hinged and latched
    P += port(-0.05, 0.56, '-X', 0.62, 0.56, bez=0.038, proud=0.046, inner=0.016,
              mat_bez=W, mat_in=D, x=-1.30)
    P += hinge(-1.30, 0.56, 0.20)
    P.append(box(-1.320, -0.34, 0.56, 0.70, 0.050, 0.10, M))         # latch knuckle

    # --- heat-exchanger grille on the -Y face of the slab (flush at y=-1.03)
    P += grille(0.44, 0.56, '-Y', 0.70, 0.42, fins=5 if lod == 0 else 3,
                y=-1.030, depth=0.05, mat_fin=D)

    # --- bare-metal pipe run on the -Y face: riser + two flanges + elbow
    P.append(pipe((-0.34, -1.030, 0.22), (-0.34, -1.030, 1.62), 0.048, mat=M, seg=14))
    P.append(flange((-0.34, -1.030, 0.52), (0, 0, 1), 0.074, 0.032, M, 14))
    P.append(flange((-0.34, -1.030, 1.40), (0, 0, 1), 0.074, 0.032, M, 14))
    P.append(pipe((-0.34, -1.030, 1.62), (-0.34, -0.880, 1.62), 0.048, mat=M, seg=14))
    # second run: up the -X face into the tower
    P.append(pipe((-1.24, -0.60, 0.26), (-1.24, -0.60, 1.70), 0.042, mat=M, seg=12))
    P.append(flange((-1.24, -0.60, 0.58), (0, 0, 1), 0.066, 0.028, M, 12))
    P.append(pipe((-1.24, -0.60, 1.70), (-1.10, -0.60, 1.70), 0.042, mat=M, seg=12))

    # --- signal yellow: band along the slab/tower mass break, a flow stripe in
    #     the belt channel pointing +Y -> -X, the infeed lip, a hazard top on
    #     the tray, and a lamp housing + lens on the tower face
    # Band must sit INSIDE the slab's z-range so the union carves the interior
    # and leaves only a 12 mm proud ring; floating it above the slab turns it
    # into a full-face plate and the yellow ratio explodes.
    # Band MUST share the slab's centre (-0.05, 0.02) and oversize it by ~3 cm
    # per side.  Offsetting the centre instead buries one side and makes the
    # opposite side a 7 cm ledge.
    P.append(strake(-0.05, 0.02, 0.716, 0.846, 2.70, 2.16, W, ch=0.20))  # mass band
    P.append(box(0.66, 0.58, 0.898, 0.914, 0.46, 0.30, W))           # belt flow stripe
    P.append(box(1.10, -0.34, 0.342, 0.358, 0.22, 0.30, W))          # tray hazard top
    P.append(box(-0.62, 0.900, 1.08, 1.24, 0.12, 0.12, D))           # lamp housing
    P.append(box(-0.62, 0.972, 1.10, 1.22, 0.07, 0.030, W))          # lamp lens
    # foot pads
    for sx in (-1, 1):
        for sy in (-1, 1):
            P.append(foot(sx * 1.28, sy * 1.28, 0.18, 0.10, M))
    return P


def assembler_yellow(lod):
    return [
        (-1.36, 1.26, -1.05, 1.07, 0.714, 0.848),         # mass-break band
        (0.41, 0.91, 0.41, 0.75, 0.896, 0.916),           # belt flow stripe
        (0.42, 0.90, 1.27, 1.40, 0.856, 0.888),           # infeed entry lip
        (0.98, 1.22, -0.49, -0.19, 0.338, 0.362),         # tray hazard top
        (-0.660, -0.580, 0.955, 0.990, 1.094, 1.226),     # status lamp lens
    ]


# --------------------------------------------------------------------------- #
MACHINES = {
    'furnace': dict(fp=(2, 2), parts=furnace_parts, yellow=furnace_yellow, tri=8000),
    'assembler': dict(fp=(3, 3), parts=assembler_parts, yellow=assembler_yellow, tri=8000),
}


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def main():
    argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
    ids = argv[0].split(',') if argv else ['furnace', 'assembler']
    lods = [int(x) for x in argv[1].split(',')] if len(argv) > 1 else [0, 1]
    do_render = (argv[2] == '1') if len(argv) > 2 else True
    out = {}
    for mid in ids:
        cfg = MACHINES[mid]
        for lod in lods:
            clear()
            ob, st = kit.build_machine(
                mid, cfg['fp'], cfg['parts'], cfg['yellow'], OUT, lod=lod,
                render=do_render,
                tri_limit=cfg['tri'] if lod == 0 else 2000)
            out['%s_LOD%d' % (mid, lod)] = st
            print('HEADLESS_BUILD %s LOD%d tris=%d bnd=%d nonman=%d comp=%d '
                  'size=%s yellow=%.4f glb=%.3fMB fp_ok=%s' % (
                      mid, lod, st['tris'], st['boundary_edges'], st['nonmanifold_edges'],
                      st['components'], st['size'], st['signal']['yellow_area_ratio'],
                      st['glb_mb'], st['footprint_ok']))
    with open(os.path.join(OUT, '_stats', '_proto_build.json'), 'w', encoding='utf-8') as f:
        json.dump(out, f, indent=2, ensure_ascii=False)
    print('HEADLESS_BUILD_DONE')

if __name__ == '__main__':
    main()
