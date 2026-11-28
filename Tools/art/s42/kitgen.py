# -*- coding: utf-8 -*-
"""S41c parametric machine generator (kit.py route).

Thirteen machines share one visual language, so they share ONE builder.  A spec
declares masses, seams, functional openings, exposed pipe runs, yellow signal
elements and a status lamp; `gen()` turns that into kit parts.  One code path
means every machine inherits the same clean-boolean rules and the same
three-slot material story.

DESIGN RULE THAT MATTERS: no spec ever states a surface coordinate.  Every
face-attached detail (panel split, window, grille, yellow tab, status lamp)
derives its plane from the masses/cylinders that form the silhouette, via
`_auto_plane`.  Hand-written planes were the single largest bug source -- a
split 5 cm outside its host floats as its own connected component and a window
30 cm inside vanishes entirely.  Deriving them makes that class of bug
impossible and lets a spec be re-fitted to a new footprint without retuning.

ALL dimensions are absolute metres (Z up, origin at footprint centre, floor 0).
The build envelope (footprint/2 - 0.05 per axis) is asserted by kit.
"""
import math

import kit as K


# --------------------------------------------------------------------------- #
# surface derivation
# --------------------------------------------------------------------------- #
def _hosts(spec):
    """Every solid that can own a surface, with (cx, cy, z0, z1, hx, hy)."""
    out = []
    for key in ('plinth', 'masses', 'seams'):
        for m in spec.get(key, []):
            out.append((m[0], m[1], m[2], m[3], m[4] * 0.5, m[5] * 0.5, key))
    for m in spec.get('roof', []):
        # roof = (cx, cy, z_top, sx, sy, ch): it occupies [z_top-0.075, z_top]
        out.append((m[0], m[1], m[2] - 0.075, m[2], m[3] * 0.5, m[4] * 0.5, 'roof'))
    return out


def _auto_plane(spec, face, z0, z1, u=None, skip=()):
    """Outermost surface of `face` over z-span [z0, z1], evaluated at lateral u.

    A host only counts if it actually CONTAINS u laterally.  Without that check
    the casting bay (y=+-1.27 but x only up to 0.37) won every query on the
    foundry's +Y face, so a hatch at x=0.62 got welded to a plane where no
    material existed and floated in mid air.

    `skip` drops host classes from the search: risers pass skip=('plinth',)
    because a skirt is the widest thing at floor level, so querying it put the
    pipe on the skirt edge (y=-0.91) instead of the body wall (y=-0.71) and the
    flange overhung the footprint.
    """
    pos = face in ('+X', '+Y')
    ax = 0 if face in ('+X', '-X') else 1
    lat = 1 - ax
    best = None
    for (cx, cy, mz0, mz1, hx, hy, key) in _hosts(spec):
        if key in skip:
            continue
        if mz1 < z0 - 1e-9 or mz0 > z1 + 1e-9:
            continue
        c = (cx, cy)
        h = (hx, hy)
        if u is not None and abs(u - c[lat]) > h[lat] + 1e-6:
            continue
        v = c[ax] + h[ax] if pos else c[ax] - h[ax]
        best = v if best is None else (max(best, v) if pos else min(best, v))
    for c in spec.get('cyls', []):
        ccx, ccy, cz0, cz1, r = c[0], c[1], c[2], c[3], c[4]
        if cz1 < z0 - 1e-9 or cz0 > z1 + 1e-9:
            continue
        ctr = (ccx, ccy)[ax]
        lc = (ccx, ccy)[lat]
        if u is not None:
            d = abs(u - lc)
            if d > r + 1e-6:
                continue
            h = math.sqrt(max(0.0, r * r - d * d))
        else:
            h = r
        v = ctr + h if pos else ctr - h
        best = v if best is None else (max(best, v) if pos else min(best, v))
    return best


def _auto_span(spec, zc):
    """Dominant host at height zc -> (cx, cy, hx, hy, is_cylinder).

    NOT the union of everything at that height.  A band sized to the union of a
    discontinuous silhouette becomes a full-bbox plate: on the generator the
    cylinder bank and the radiator are 58 cm apart, so the union slab survived
    as a solid yellow table and drove the ratio to 18.7%.
    """
    best = None
    for (cx, cy, z0, z1, rhx, rhy, key) in _hosts(spec):
        if z0 - 1e-9 <= zc <= z1 + 1e-9:
            a = rhx * rhy
            if best is None or a > best[0]:
                best = (a, cx, cy, rhx, rhy, False)
    for c in spec.get('cyls', []):
        ccx, ccy, cz0, cz1, r = c[0], c[1], c[2], c[3], c[4]
        if cz0 - 1e-9 <= zc <= cz1 + 1e-9:
            a = r * r
            if best is None or a > best[0]:
                best = (a, ccx, ccy, r, r, True)
    if best is None:
        return 0.0, 0.0, 0.0, 0.0, False
    return best[1], best[2], best[3], best[4], best[5]


# --------------------------------------------------------------------------- #
# build
# --------------------------------------------------------------------------- #
def gen(spec, lod):
    seg = 18 if lod == 0 else 10
    P = []

    for m in spec.get('plinth', []):
        P.append(_m(m, K.D))
    for m in spec.get('masses', []):
        P.append(_m(m))
    for m in spec.get('seams', []):
        P.append(_m(m, K.D))
    for m in spec.get('roof', []):
        # roof tuples are (cx, cy, z_top, sx, sy, ch): a shallow service hatch
        # seated on the mass below, so the top plane is not a dead white slab
        cx, cy, z1, sx, sy, ch = m[:6]
        z0 = z1 - 0.075
        P.append(K.rbox(cx, cy, z0, z1, sx, sy, ch, K.D))
        P.append(K.rbox(cx, cy, z1, z1 + 0.030, sx * 0.76, sy * 0.78,
                        max(0.02, ch * 0.7), K.W))

    for c in spec.get('cyls', []):
        cx, cy, z0, z1, r, mat = c[:6]
        sg = c[6] if len(c) > 6 else seg
        P.append(K.pipe((cx, cy, z0), (cx, cy, z1), r, mat=mat, seg=sg))

    # panel splits -- derived plane, always bites the host
    for (face, z0, z1, n, a, b) in spec.get('splits', []):
        for i in range(n):
            u = a + (b - a) * ((i + 1.0) / (n + 1.0))
            pl = _auto_plane(spec, face, z0, z1, u)
            if pl is None:
                continue
            P.append(_slit(face, pl, u, z0, z1, K.D))

    # functional openings -- derived plane
    for (face, u, cz, w, h, kind) in spec.get('ports', []):
        pl = _auto_plane(spec, face, cz - h * 0.5, cz + h * 0.5, u)
        if pl is None:
            continue
        iy = pl if face in ('+Y', '-Y') else None
        ix = pl if face in ('+X', '-X') else None
        if kind == 'grille':
            P += K.grille(u, cz, face, w, h, fins=5 if lod == 0 else 3,
                          y=iy, x=ix, depth=0.05, mat_fin=K.D)
        else:
            P += K.port(u, cz, face, w, h, bez=0.042, proud=0.046, inner=0.014,
                        mat_bez=K.D if kind == 'win' else K.W, mat_in=K.D,
                        y=iy, x=ix)

    # exposed risers: axis sits ON the derived wall, so half the pipe is buried
    # in the host (one connected component) and half stands proud (reads as an
    # exposed run).  Hand-placed absolute pipe coords kept floating 3 cm off the
    # body -- either invisible inside it or a separate component outside it.
    for (face, u, z0, z1, r, nfl) in spec.get('risers', []):
        pl = _auto_plane(spec, face, z0, z1, u, skip=('plinth', 'roof'))
        if pl is None:
            continue
        if face in ('+X', '-X'):
            p0, p1 = (pl, u, z0), (pl, u, z1)
        else:
            p0, p1 = (u, pl, z0), (u, pl, z1)
        P.append(K.pipe(p0, p1, r, mat=K.M, seg=seg))
        for i in range(nfl):
            t = (i + 1.0) / (nfl + 1.0)
            c = (p0[0], p0[1], z0 + (z1 - z0) * t)
            P.append(K.flange(c, (p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]),
                              r * 1.55, 0.030, K.M, max(10, seg - 2)))

    # bare-metal runs in absolute coordinates (horizontal manifolds, elbows)
    for (p0, p1, r, nfl) in spec.get('pipes', []):
        P.append(K.pipe(p0, p1, r, mat=K.M, seg=seg))
        for i in range(nfl):
            t = (i + 1.0) / (nfl + 1.0)
            c = tuple(p0[j] + (p1[j] - p0[j]) * t for j in range(3))
            ax = tuple(p1[j] - p0[j] for j in range(3))
            P.append(K.flange(c, ax, r * 1.55, 0.030, K.M, max(10, seg - 2)))

    # yellow structural bands: auto-sized to the silhouette at that height, and
    # recessed 1.000x so the union carves the interior and leaves a proud ring.
    # A band whose z sits above every mass becomes a free plate -- the bug that
    # pushed the first assembler's yellow ratio to 29%.
    for (zc, dz, grow, ch) in spec.get('bands', []):
        cx, cy, hx, hy, is_cyl = _auto_span(spec, zc)
        if hx <= 0 or hy <= 0:
            continue
        if is_cyl:
            # A rectangular strake around a round shell pokes its corners out
            # into thin air and reads as a gold roof plate.  Follow the shell.
            P.append(K.pipe((cx, cy, zc - dz * 0.5), (cx, cy, zc + dz * 0.5),
                            max(hx, hy) + grow, mat=K.W, seg=seg))
        else:
            P.append(K.strake(cx, cy, zc - dz * 0.5, zc + dz * 0.5,
                              (hx + grow) * 2.0, (hy + grow) * 2.0, K.W, ch=ch))

    # yellow tabs: thin plates ON a derived surface (lips, flow stripes)
    for (face, u, cz, w, h) in spec.get('tabs', []):
        pl = _auto_plane(spec, face, cz - h * 0.5, cz + h * 0.5, u)
        if pl is None:
            continue
        s = 1.0 if face in ('+X', '+Y') else -1.0
        d = 0.020
        if face in ('+X', '-X'):
            P.append(K.box(pl + s * (d * 0.5 - 0.030), u, cz - h * 0.5, cz + h * 0.5,
                           d + 0.060, w, K.W))
        else:
            P.append(K.box(u, pl + s * (d * 0.5 - 0.030), cz - h * 0.5, cz + h * 0.5,
                           w, d + 0.060, K.W))

    # status lamp: the high-saturation small-area signal
    if spec.get('lamp'):
        face, u, cz = spec['lamp']
        pl = _auto_plane(spec, face, cz - 0.09, cz + 0.09, u)
        if pl is not None:
            s = 1.0 if face in ('+X', '+Y') else -1.0
            if face in ('+Y', '-Y'):
                P.append(K.box(u, pl + s * 0.008, cz - 0.072, cz + 0.072, 0.130, 0.078, K.D))
                P.append(K.box(u, pl + s * 0.030, cz - 0.058, cz + 0.058, 0.072, 0.040, K.W))
            else:
                P.append(K.box(pl + s * 0.008, u, cz - 0.072, cz + 0.072, 0.078, 0.130, K.D))
                P.append(K.box(pl + s * 0.030, u, cz - 0.058, cz + 0.058, 0.040, 0.072, K.W))

    # bare-metal feet
    for f in spec.get('feet', []):
        P.append(K.foot(*f, mat=K.M))
    return P


def _m(m, mat=None):
    cx, cy, z0, z1, sx, sy, ch = m[:7]
    mm = m[7] if len(m) > 7 else (mat if mat is not None else K.W)
    if mat is not None and len(m) <= 7:
        mm = mat
    return K.rbox(cx, cy, z0, z1, sx, sy, ch, mm)


def _slit(face, plane, u, z0, z1, mat):
    """Panel split: bites 3 cm in, stands 2.2 cm proud.  A hair-thin box
    straddling the surface makes the EXACT boolean emit sliver faces."""
    s = 1.0 if face in ('+X', '+Y') else -1.0
    bite, d = 0.030, 0.022
    c = plane - s * (bite - d)
    if face in ('+X', '-X'):
        return K.box(c, u, z0, z1, d * 2.0, 0.050, mat)
    return K.box(u, c, z0, z1, 0.050, d * 2.0, mat)


def yellow_zones(spec):
    """Boxes for kit.apply_signal, mirroring exactly what gen() built."""
    Z = []
    for (zc, dz, grow, ch) in spec.get('bands', []):
        cx, cy, hx, hy, is_cyl = _auto_span(spec, zc)
        if hx <= 0 or hy <= 0:
            continue
        Z.append((cx - (hx + grow) - 0.005, cx + (hx + grow) + 0.005,
                  cy - (hy + grow) - 0.005, cy + (hy + grow) + 0.005,
                  zc - dz * 0.5, zc + dz * 0.5))
    for (face, u, cz, w, h) in spec.get('tabs', []):
        pl = _auto_plane(spec, face, cz - h * 0.5, cz + h * 0.5, u)
        if pl is None:
            continue
        s = 1.0 if face in ('+X', '+Y') else -1.0
        if face in ('+X', '-X'):
            Z.append((pl + s * 0.032 - 0.010, pl + s * 0.032 + 0.010,
                      u - w * 0.5, u + w * 0.5, cz - h * 0.5, cz + h * 0.5))
        else:
            Z.append((u - w * 0.5, u + w * 0.5,
                      pl + s * 0.032 - 0.010, pl + s * 0.032 + 0.010,
                      cz - h * 0.5, cz + h * 0.5))
    if spec.get('lamp'):
        face, u, cz = spec['lamp']
        pl = _auto_plane(spec, face, cz - 0.09, cz + 0.09, u)
        if pl is not None:
            s = 1.0 if face in ('+X', '+Y') else -1.0
            if face in ('+Y', '-Y'):
                Z.append((u - 0.042, u + 0.042, pl + s * 0.018, pl + s * 0.056,
                          cz - 0.064, cz + 0.064))
            else:
                Z.append((pl + s * 0.018, pl + s * 0.056, u - 0.042, u + 0.042,
                          cz - 0.064, cz + 0.064))
    return Z
