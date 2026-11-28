# -*- coding: utf-8 -*-
"""S41c machine specs (kit.py route).  ALL dimensions are absolute metres.

No surface coordinate is ever written here: kitgen derives every face plane from
the masses and cylinders that form the silhouette (see kitgen._auto_plane).  That
is what keeps panel splits and windows welded to their host instead of floating
5 cm off it.

Each machine is a DIFFERENT structure, not one stack rescaled:
  miner          drill derrick at the back, low deck, bare drill ram
  furnace        process column + top hopper (+Y) + stack (-Y)    [build_proto]
  assembler      long line + rear-left tower + front belt deck    [build_proto]
  crusher        wide mouth + twin gearbox barrels + side chute
  foundry        two-bay hall with a separate stack
  chemical_plant battery of three columns + overhead manifold
  storage_tank   one fat cylinder with a dished head
  generator      long engine block + exhaust stack + radiator bank

T2 variants are MODELLED separately on their own footprint; each carries the
upgrade module the rules demand (second line / twin shell / twin-roll / skid /
second shell) and clean white with a slightly larger yellow area.

spec keys
  fp      (x, y) footprint metres
  plinth  [(cx, cy, z0, z1, sx, sy, ch)]
  masses  [(cx, cy, z0, z1, sx, sy, ch, [mat])]
  seams   same, always dark and strictly smaller than their neighbours
  cyls    [(cx, cy, z0, z1, r, mat, [seg])]
  splits  [(face, z0, z1, n, a, b)]      n splits spread over [a, b]
  ports   [(face, u, cz, w, h, kind)]    kind: win | hatch | grille
  pipes   [(p0, p1, r, nflanges)]        absolute 3D endpoints
  bands   [(zc, dz, grow, ch)]           yellow ring auto-sized at zc
  tabs    [(face, u, cz, w, h)]          yellow plate on a derived surface
  lamp    (face, u, cz)
  roof    [(cx, cy, z1, sx, sy, ch)]
  feet    [(cx, cy, s, h)]
"""
import kit as K

W, D, M = K.W, K.D, K.M


def _s(**kw):
    d = dict(fp=(2, 2), plinth=[], masses=[], seams=[], cyls=[], splits=[],
             ports=[], pipes=[], risers=[], bands=[], tabs=[], roof=[], feet=[],
             lamp=None)
    d.update(kw)
    return d


def _feet(hx, hy):
    return [(sx * (hx - 0.14), sy * (hy - 0.14), 0.18, 0.10)
            for sx in (-1, 1) for sy in (-1, 1)]


# --------------------------------------------------------------------------- #
# T1
# --------------------------------------------------------------------------- #
def miner():
    """2x2 (half 0.95).  Low deck + rear derrick + bare drill ram: reads as a
    machine that works DOWNWARD."""
    return _s(
        fp=(2, 2),
        plinth=[(0, 0, 0.05, 0.22, 1.86, 1.86, 0.13)],
        masses=[
            (0, 0, 0.16, 0.94, 1.52, 1.52, 0.16),           # deck housing
            (-0.16, 0, 1.00, 1.48, 1.04, 0.86, 0.10),       # derrick body
            (-0.16, 0, 1.54, 1.98, 0.84, 0.62, 0.08),       # derrick head
            (0.50, 0, 0.16, 0.66, 0.42, 0.66, 0.05),        # control box
        ],
        seams=[(0, 0, 0.94, 1.04, 1.36, 1.36, 0.12),
               (-0.16, 0, 1.48, 1.56, 0.94, 0.72, 0.08)],
        cyls=[(0.10, 0.06, 0.60, 2.06, 0.155, M, 18)],       # drill ram
        splits=[('+Y', 0.26, 0.90, 3, -0.50, 0.50),
                ('+X', 0.26, 0.90, 2, -0.42, 0.42)],
        ports=[('+Y', -0.20, 1.74, 0.44, 0.28, 'win'),
               ('+Y', 0.50, 0.44, 0.32, 0.26, 'hatch'),
               ('-Y', 0.06, 0.54, 0.62, 0.28, 'grille')],
        risers=[('-Y', -0.62, 0.24, 1.34, 0.046, 2),
                ('-Y', 0.60, 0.28, 1.04, 0.040, 2)],
        bands=[(1.005, 0.070, 0.012, 0.16)],
        tabs=[('+Y', 0.34, 1.386, 0.30, 0.030)],
        roof=[(-0.16, 0, 1.98, 0.70, 0.50, 0.06)],
        lamp=('+Y', 0.50, 1.10),
        feet=_feet(0.95, 0.95),
        )


def crusher():
    """2x2.  Wide hopper mouth, twin gearbox barrels on the flank, chute below:
    mouth -> rolls -> chute is the readable path."""
    return _s(
        fp=(2, 2),
        plinth=[(0, 0, 0.05, 0.26, 1.82, 1.82, 0.13)],
        masses=[
            (0, 0, 0.22, 0.94, 1.68, 1.42, 0.15),            # body block
            (-0.04, 0, 1.04, 1.34, 1.56, 1.18, 0.14),        # hopper shoulder
            (-0.04, 0, 1.30, 1.68, 1.62, 1.30, 0.15),        # hopper rim
            (0.64, -0.34, 0.26, 1.12, 0.28, 0.54, 0.06),     # gearbox housing
        ],
        seams=[(0, 0, 0.94, 1.06, 1.50, 1.24, 0.12)],
        cyls=[(0.64, -0.34, 1.12, 1.50, 0.150, W, 16)],
        splits=[('+Y', 0.34, 0.88, 2, -0.44, 0.44),
                ('-X', 0.30, 0.88, 2, -0.34, 0.34)],
        ports=[('+Y', -0.06, 0.58, 0.56, 0.38, 'hatch'),
               ('-Y', 0.0, 0.64, 0.60, 0.30, 'grille'),
               ('+X', -0.24, 1.18, 0.44, 0.26, 'win')],
        pipes=[((0.64, -0.34, 1.50), (0.64, -0.34, 1.90), 0.072, 1)],
        risers=[('-Y', -0.58, 0.24, 1.28, 0.052, 2)],
        bands=[(1.100, 0.072, 0.010, 0.15)],
        tabs=[('+Y', 0.0, 0.322, 0.40, 0.030), ('+Y', 0.62, 1.644, 0.34, 0.030)],
        lamp=('+Y', 0.50, 0.82),
        feet=_feet(0.95, 0.95),
        )


def foundry():
    """3x3 (half 1.45).  Two-bay hall: tall casting bay on -X, lower bench bay on
    +X, separate metal stack.  Rectangular, unlike the furnace column."""
    return _s(
        fp=(3, 3),
        plinth=[(0, 0, 0.06, 0.24, 2.80, 2.80, 0.14)],
        masses=[
            (-0.44, 0, 0.20, 1.70, 1.62, 2.54, 0.18),        # casting bay
            (0.62, 0, 0.20, 0.90, 1.02, 2.36, 0.13),         # bench bay
            (-0.44, 0, 1.76, 2.26, 1.50, 2.42, 0.16),        # upper hall
        ],
        seams=[(-0.44, 0, 1.70, 1.82, 1.42, 2.36, 0.14)],
        cyls=[(0.62, 0.94, 0.60, 2.66, 0.185, W, 18)],       # stack
        splits=[('+Y', 0.30, 1.64, 2, -1.00, -0.08),
                ('+X', 0.30, 1.64, 2, -0.62, 0.62)],
        ports=[('+Y', -0.44, 1.04, 0.72, 0.52, 'win'),
               ('+Y', 0.62, 0.60, 0.56, 0.40, 'hatch'),
               ('+X', 0.0, 0.54, 0.70, 0.34, 'grille'),
               ('-X', -0.44, 1.34, 0.60, 0.58, 'hatch')],
        risers=[('-Y', -0.92, 0.26, 1.54, 0.054, 2),
                ('-Y', 0.88, 0.30, 1.24, 0.048, 2)],
        bands=[(1.760, 0.074, 0.010, 0.16)],
        tabs=[('+Y', -0.44, 2.238, 0.90, 0.030), ('+X', 0.62, 1.876, 0.34, 0.026)],
        roof=[(-0.44, 0, 2.26, 0.92, 1.30, 0.10)],
        lamp=('+Y', -0.44, 1.96),
        feet=_feet(1.45, 1.45),
        )


def chemical_plant():
    """3x3.  Three columns of decreasing height on a bed with an overhead
    manifold: vertical-stripe silhouette, unlike the foundry's block."""
    return _s(
        fp=(3, 3),
        plinth=[(0, 0, 0.06, 0.26, 2.70, 2.70, 0.14)],
        masses=[
            (0, 0, 0.22, 0.64, 2.32, 2.32, 0.12),            # process bed
            (0.84, 0.54, 0.64, 1.46, 0.54, 0.58, 0.05),      # control box
        ],
        seams=[(0, 0, 0.64, 0.76, 2.02, 2.02, 0.10)],
        cyls=[(-0.66, -0.18, 0.68, 2.50, 0.300, W, 20),
              (0.10, -0.18, 0.68, 2.20, 0.260, W, 20),
              (0.84, -0.18, 0.68, 1.94, 0.220, W, 18)],
        splits=[('+Y', 0.32, 0.72, 2, -0.90, 0.58)],
        ports=[('+Y', -0.66, 1.64, 0.38, 0.26, 'win'),
               ('+Y', 0.10, 1.42, 0.32, 0.22, 'win'),
               ('-Y', 0.10, 0.90, 0.66, 0.30, 'grille'),
               ('+X', 0.54, 1.02, 0.40, 0.46, 'hatch')],
        pipes=[((-0.66, -0.18, 1.90), (0.84, -0.18, 1.90), 0.052, 2),
               ((0.10, -0.18, 2.20), (0.10, -0.18, 2.48), 0.046, 1)],
        risers=[('-X', 0.54, 0.30, 1.34, 0.044, 2)],
        bands=[(0.700, 0.064, 0.012, 0.12)],
        tabs=[('+Y', 0.10, 2.222, 0.30, 0.026), ('+X', 0.84, 0.700, 0.36, 0.030)],
        lamp=('+Y', 0.10, 2.06),
        feet=_feet(1.45, 1.45),
        )


def storage_tank():
    """2x2.  One fat cylinder, dished top, flanged outlet at the base.  The only
    machine whose silhouette is a single round mass."""
    return _s(
        fp=(2, 2),
        plinth=[(0, 0, 0.05, 0.30, 1.76, 1.76, 0.13)],
        masses=[(0, 0, 0.30, 0.44, 1.52, 1.52, 0.10)],
        cyls=[(0, 0, 0.42, 1.94, 0.660, W, 24),
              (0, 0, 1.88, 2.10, 0.400, W, 20)],             # dished head
        ports=[('-Y', 0.0, 0.88, 0.42, 0.34, 'hatch'),
               ('+Y', 0.0, 1.36, 0.32, 0.22, 'win')],
        pipes=[((0.30, -0.62, 0.52), (0.30, -0.92, 0.52), 0.062, 1)],
        risers=[('-X', 0.30, 0.34, 0.94, 0.048, 1)],
        bands=[(1.940, 0.080, 0.030, 0.16)],
        tabs=[('+Y', 0.0, 2.076, 0.30, 0.026)],
        lamp=('+Y', 0.0, 1.10),
        feet=_feet(0.95, 0.95),
        )


def generator():
    """3x2 (half 1.45 x 0.95).  Long engine block, exhaust stack on +X, radiator
    bank on -X.  Horizontal, unlike every other machine."""
    return _s(
        fp=(3, 2),
        plinth=[(0, 0, 0.05, 0.22, 2.66, 1.62, 0.13)],
        masses=[
            (-0.10, 0, 0.20, 1.08, 1.72, 1.30, 0.16),        # crankcase
            (-0.44, 0, 0.64, 1.38, 1.26, 1.08, 0.13),        # cylinder bank
            (-0.44, 0, 1.36, 1.80, 0.98, 0.84, 0.10),        # valve cover
            (0.70, 0, 0.20, 1.34, 0.62, 1.26, 0.08),         # radiator housing
        ],
        seams=[(0.10, 0, 1.02, 1.14, 1.48, 1.20, 0.11)],
        cyls=[(1.02, 0, 0.32, 2.22, 0.185, W, 20)],          # exhaust stack
        splits=[('+Y', 0.28, 1.02, 2, -0.82, 0.34),
                ('+X', 0.28, 1.02, 2, -0.44, 0.44)],
        ports=[('+Y', -0.34, 0.64, 0.66, 0.36, 'hatch'),
               ('+X', 0.0, 0.74, 0.52, 0.44, 'grille'),
               ('-Y', -0.34, 0.80, 0.54, 0.28, 'win')],
        pipes=[((1.02, 0, 1.76), (1.02, 0, 2.22), 0.070, 1)],
        risers=[('-Y', 0.56, 0.28, 1.38, 0.050, 2)],
        bands=[(1.180, 0.068, 0.010, 0.13)],
        tabs=[('-Y', -0.44, 1.756, 0.60, 0.030), ('+X', 1.02, 2.06, 0.34, 0.026)],
        lamp=('+Y', 0.56, 0.94),
        feet=_feet(1.45, 0.95),
        )


# --------------------------------------------------------------------------- #
# T2 -- separate models, own footprint, one upgrade module each
# --------------------------------------------------------------------------- #
def assembler_2():
    """4x4 (half 1.95).  TWIN lines + cross transfer bridge + rear tower.
    Upgrade module: the second line itself."""
    return _s(
        fp=(4, 4),
        plinth=[(0, 0, 0.06, 0.22, 3.82, 3.82, 0.16)],
        masses=[
            (-0.10, 0, 0.18, 0.96, 3.54, 2.94, 0.22),        # main deck
            (-1.06, 0, 0.98, 2.40, 1.62, 2.54, 0.20),        # rear tower
            (0.56, 1.04, 0.96, 1.44, 1.92, 0.76, 0.12),      # line A rail
            (0.56, -1.04, 0.96, 1.44, 1.92, 0.76, 0.12),     # line B rail
            (1.58, 0, 0.96, 1.66, 0.56, 2.34, 0.10),         # transfer bridge
        ],
        seams=[(-1.06, 0, 2.34, 2.48, 1.70, 2.62, 0.18)],
        splits=[('+Y', 0.28, 0.92, 3, -1.52, 0.94),
                ('+X', 0.28, 0.92, 2, -0.92, 0.92)],
        ports=[('+Y', -1.06, 1.76, 1.10, 0.62, 'win'),
               ('+X', 0.58, 0.88, 1.28, 0.48, 'win'),
               ('-X', 0.0, 0.60, 0.72, 0.60, 'hatch'),
               ('-Y', 0.60, 0.64, 0.80, 0.44, 'grille')],
        risers=[('-Y', -0.32, 0.24, 1.84, 0.052, 2),
                ('-X', -0.70, 0.28, 1.94, 0.046, 2)],
        bands=[(0.870, 0.100, 0.012, 0.22)],
        tabs=[('+Y', 0.56, 1.462, 1.20, 0.034), ('-Y', 0.56, 1.462, 1.20, 0.034)],
        lamp=('+Y', -1.06, 1.32),
        feet=_feet(1.95, 1.95),
        )


def furnace_2():
    """3x3 (half 1.45).  Twin-shell furnace: an outer water shell wrapped around
    an inner column, its own pipe ring.  Upgrade module: the second shell."""
    return _s(
        fp=(3, 3),
        plinth=[(0, 0, 0.06, 0.22, 2.66, 2.66, 0.15)],
        masses=[
            (0, 0, 0.18, 1.20, 2.34, 2.34, 0.22),            # outer shell
            (0, 0, 1.28, 1.96, 1.78, 1.78, 0.18),            # inner column
            (0, 0, 2.12, 2.70, 1.62, 1.62, 0.15),            # upper column
        ],
        seams=[(0, 0, 1.20, 1.36, 2.04, 2.04, 0.16),
               (0, 0, 1.96, 2.14, 1.74, 1.74, 0.13)],
        cyls=[(0, -0.62, 2.62, 3.34, 0.190, M, 20)],         # stack
        splits=[('+Y', 0.26, 1.14, 2, -0.86, 0.86),
                ('+X', 1.36, 1.90, 2, -0.68, 0.68)],
        ports=[('+X', 0.0, 1.48, 0.60, 0.54, 'hatch'),
               ('+Y', 0.0, 1.66, 0.50, 0.30, 'win'),
               ('+Y', 0.0, 2.36, 0.70, 0.26, 'grille'),
               ('-X', 0.0, 0.72, 0.54, 0.48, 'hatch')],
        pipes=[((-0.50, -0.94, 1.44), (-0.50, -1.14, 1.96), 0.070, 2),
               ((0.88, 0.60, 0.30), (0.88, 0.60, 1.20), 0.052, 1)],
        risers=[('-X', 0.50, 0.24, 1.76, 0.066, 3)],
        bands=[(1.700, 0.078, 0.012, 0.18)],
        tabs=[('+Y', 0.0, 2.686, 0.70, 0.036), ('+X', 0.66, 2.34, 0.40, 0.030)],
        lamp=('+Y', 0.62, 2.30),
        feet=_feet(1.45, 1.45),
        )


def crusher_2():
    """3x3.  TWIN-ROLL crusher: two gearbox barrels side by side under one wide
    mouth.  Upgrade module: the second roll + its drive."""
    return _s(
        fp=(3, 3),
        plinth=[(0, 0, 0.06, 0.28, 2.72, 2.72, 0.15)],
        masses=[
            (0, 0, 0.22, 1.12, 2.44, 2.12, 0.18),            # body
            (-0.04, 0, 1.08, 1.58, 2.32, 1.72, 0.16),        # mouth shoulder
            (-0.04, 0, 1.50, 2.04, 2.42, 1.92, 0.18),        # mouth rim
        ],
        seams=[(0, 0, 1.04, 1.26, 2.24, 1.96, 0.13)],
        cyls=[(-0.46, -0.52, 0.34, 1.44, 0.185, W, 18),
              (0.46, -0.52, 0.34, 1.44, 0.185, W, 18)],
        splits=[('+Y', 0.40, 1.06, 2, -0.78, 0.78),
                ('-X', 0.40, 1.06, 2, -0.62, 0.62)],
        ports=[('+Y', 0.0, 0.72, 0.70, 0.46, 'hatch'),
               ('-Y', 0.0, 0.76, 0.76, 0.34, 'grille'),
               ('+X', -0.26, 1.42, 0.52, 0.30, 'win')],
        pipes=[((0.46, -0.52, 1.44), (0.46, -0.52, 1.92), 0.078, 1)],
        risers=[('-Y', -0.86, 0.26, 1.54, 0.058, 2)],
        bands=[(1.340, 0.082, 0.012, 0.16)],
        tabs=[('+Y', 0.0, 2.028, 1.10, 0.036), ('+Y', 0.62, 0.322, 0.50, 0.030)],
        lamp=('+Y', 0.74, 0.94),
        feet=_feet(1.45, 1.45),
        )


def chemical_plant_2():
    """4x4 (half 1.95).  Five columns in two rows, overhead manifold ring, plus a
    heat-exchanger skid.  Upgrade module: the skid."""
    return _s(
        fp=(4, 4),
        plinth=[(0, 0, 0.06, 0.28, 3.64, 3.64, 0.16)],
        masses=[
            (0, 0, 0.24, 0.72, 3.34, 3.34, 0.14),            # process bed
            (-1.12, -0.32, 0.86, 1.40, 0.84, 1.42, 0.06),    # exchanger skid
            (1.30, 1.04, 0.72, 1.98, 0.60, 0.64, 0.05),      # control cabinet
        ],
        seams=[(0, 0, 0.72, 0.86, 2.94, 2.94, 0.11)],
        cyls=[(-1.12, -0.98, 0.74, 2.92, 0.330, W, 20),
              (0.02, -0.98, 0.74, 2.56, 0.290, W, 20),
              (1.04, -0.98, 0.74, 2.24, 0.240, W, 18),
              (-1.12, 0.88, 0.74, 2.38, 0.280, W, 18),
              (0.02, 0.88, 0.74, 2.10, 0.240, W, 18)],
        splits=[('+Y', 0.36, 0.80, 2, -1.32, 1.12)],
        ports=[('+Y', -1.12, 1.90, 0.42, 0.30, 'win'),
               ('+Y', 0.02, 1.66, 0.36, 0.26, 'win'),
               ('-Y', 0.02, 1.00, 0.72, 0.34, 'grille'),
               ('+X', 0.96, 1.24, 0.50, 0.56, 'hatch'),
               ('-X', -0.32, 1.06, 0.54, 0.44, 'hatch')],
        pipes=[((-1.12, -0.98, 2.34), (1.04, -0.98, 2.34), 0.058, 2),
               ((-1.12, 0.88, 2.10), (0.02, 0.88, 2.10), 0.050, 1),
               ((0.30, -0.98, 2.56), (0.30, -0.98, 3.00), 0.044, 1)],
        risers=[('-X', 0.64, 0.34, 1.64, 0.048, 2)],
        bands=[(0.800, 0.070, 0.012, 0.14)],
        tabs=[('+Y', 0.02, 2.096, 0.30, 0.028), ('+X', 0.96, 0.800, 0.40, 0.032)],
        lamp=('+Y', 0.02, 1.94),
        feet=_feet(1.95, 1.95),
        )


def storage_tank_2():
    """3x3 (half 1.45).  Big tank with a SECOND SHELL (jacketed lower band),
    walkway and top hatch.  Upgrade module: the outer shell."""
    return _s(
        fp=(3, 3),
        plinth=[(0, 0, 0.06, 0.32, 2.72, 2.72, 0.15)],
        masses=[
            (0, 0, 0.32, 0.46, 2.46, 2.46, 0.11),            # base ring
            (0, 0, 0.46, 1.66, 1.98, 1.98, 0.13),            # outer shell
            (0, 0, 1.66, 1.80, 1.82, 1.82, 0.10),            # shell lip
            (0, 1.16, 1.62, 1.92, 2.24, 0.48, 0.06),         # walkway deck
        ],
        cyls=[(0, 0, 1.76, 2.96, 0.900, W, 24),              # inner tank
              (0, 0, 2.92, 3.14, 0.560, W, 20),              # top head
              (0, 0, 3.10, 3.44, 0.320, W, 18)],             # top hatch drum
        ports=[('-Y', 0.0, 1.04, 0.52, 0.42, 'hatch'),
               ('+Y', 0.0, 2.36, 0.40, 0.28, 'win'),
               ('+X', 0.0, 1.84, 0.44, 0.36, 'grille')],
        pipes=[((0.46, -0.92, 0.62), (0.46, -1.28, 0.62), 0.072, 1),
               ((0.46, -1.28, 0.62), (0.46, -1.28, 1.46), 0.072, 1)],
        risers=[('-X', 0.46, 0.40, 1.16, 0.054, 2)],
        bands=[(1.680, 0.130, 0.006, 0.10)],
        tabs=[('+Y', 0.0, 3.114, 0.58, 0.030), ('+X', 0.0, 3.404, 0.56, 0.030),
              ('+Y', 0.0, 1.700, 1.10, 0.058), ('-Y', 0.0, 1.700, 1.10, 0.058)],
        lamp=('+Y', 0.0, 1.80),
        feet=_feet(1.45, 1.45),
        )


SPECS = {
    'miner': (miner, (2, 2), 8000),
    'crusher': (crusher, (2, 2), 8000),
    'foundry': (foundry, (3, 3), 8000),
    'chemical_plant': (chemical_plant, (3, 3), 8000),
    'storage_tank': (storage_tank, (2, 2), 8000),
    'generator': (generator, (3, 2), 8000),
    'assembler_2': (assembler_2, (4, 4), 12000),
    'furnace_2': (furnace_2, (3, 3), 12000),
    'crusher_2': (crusher_2, (3, 3), 12000),
    'chemical_plant_2': (chemical_plant_2, (4, 4), 12000),
    'storage_tank_2': (storage_tank_2, (3, 3), 12000),
}
