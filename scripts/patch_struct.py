"""Restructure build_mill.py: faceted armour shells, octagonal platform,
tapered legs, projecting side module. Removes the surface-line pass."""
import io
import sys

P = r"E:\gameset\build_mill.py"
s = io.open(P, encoding="utf-8").read()
n = [0]


def rep(old, new, count=1):
    global s
    if old not in s:
        raise SystemExit("MISSING: " + old[:90])
    s = s.replace(old, new, count)
    n[0] += 1


# ---------------------------------------------------------------- helpers
helpers = '''

# --------------------------------------------------------------------- faceted armour
FACET = 8
FACET_ROT = 22.5          # puts a flat face toward -Y


def prism_xy(name, pts, z0, z1, mat, bevel=0.012):
    k = len(pts)
    v = [(x, y, z0) for (x, y) in pts] + [(x, y, z1) for (x, y) in pts]
    f = [tuple(range(k - 1, -1, -1)), tuple(range(k, 2 * k))]
    for i in range(k):
        j = (i + 1) % k
        f.append((i, j, j + k, i + k))
    return mesh_obj(name, v, f, mat, bevel=bevel)


def armour(ob, bevel=0.020):
    """Flat-shade a lathe, rotate so a face looks down -Y and chamfer the edges."""
    for poly in ob.data.polygons:
        poly.use_smooth = False
    ob.rotation_euler[2] = math.radians(FACET_ROT)
    for mod in list(ob.modifiers):
        ob.modifiers.remove(mod)
    m = ob.modifiers.new("Chamfer", "BEVEL")
    m.width = bevel
    m.segments = 2
    m.limit_method = 'ANGLE'
    m.angle_limit = math.radians(30)
    return ob


'''
rep("def setup_studio():", helpers.lstrip("\n") + "def setup_studio():")

# ---------------------------------------------------------------- platform
rep('''    box("GEO-table", (0, 0, LEG_TOP + 0.055), (3.24, 1.86, 0.11), M_W, 0.016)
    box("GEO-table-fascia", (0, 0, LEG_TOP + 0.195), (2.90, 1.78, 0.17), M_W, 0.019)
    box("GEO-table-strip", (0, -0.896, LEG_TOP + 0.122), (2.86, 0.02, 0.020), M_Y, 0.004)
    box("GEO-table-seam", (0, -0.902, LEG_TOP + 0.252), (2.88, 0.02, 0.026), M_N, 0.004)''',
    '''    prism_xy("GEO-table",
             [(-1.28, -0.93), (1.28, -0.93), (1.62, -0.59), (1.62, 0.59),
              (1.28, 0.93), (-1.28, 0.93), (-1.62, 0.59), (-1.62, -0.59)],
             LEG_TOP, LEG_TOP + 0.11, M_W, 0.016)
    prism_xy("GEO-table-fascia",
             [(-1.13, -0.89), (1.13, -0.89), (1.45, -0.57), (1.45, 0.57),
              (1.13, 0.89), (-1.13, 0.89), (-1.45, 0.57), (-1.45, -0.57)],
             LEG_TOP + 0.11, LEG_TOP + 0.28, M_W, 0.019)
    box("GEO-table-strip", (0, -0.896, LEG_TOP + 0.122), (2.20, 0.02, 0.020), M_Y, 0.004)
    box("GEO-table-seam", (0, -0.902, LEG_TOP + 0.252), (2.24, 0.02, 0.026), M_N, 0.004)''')

# ---------------------------------------------------------------- legs (tapered)
rep('''        box(f"GEO-leg-{tag}", (xc, 0, (0.12 + LEG_TOP) / 2),
            (0.80, 1.14, LEG_TOP - 0.12), M_N, 0.021)
        box(f"GEO-leg-foot-{tag}", (xc, 0, 0.060), (0.94, 1.28, 0.12), M_N, 0.014)''',
    '''        prism_xz(f"GEO-leg-{tag}",
                 [(side * 0.560, 0.12), (side * 1.560, 0.12),
                  (side * 1.430, LEG_TOP), (side * 0.690, LEG_TOP)],
                 -0.570, 0.570, M_N, 0.021)
        prism_xz(f"GEO-leg-foot-{tag}",
                 [(side * 0.520, 0.00), (side * 1.600, 0.00),
                  (side * 1.585, 0.12), (side * 0.535, 0.12)],
                 -0.610, 0.610, M_N, 0.014)''')

# ---------------------------------------------------------------- shell becomes octagonal
rep('''    shell_lower = lathe("GEO-shell-lower",
                        [(0, 1.96), (0.8125, 1.96), (0.8125, 2.70), (0.821, 2.735), (0.821, 2.865),
                         (0.8125, 2.90), (0.8625, 2.975), (0.8625, 3.02), (0, 3.02)], M_W, segs=72)
    lathe("GEO-shell-main", [(0, 3.00), (0.8625, 3.00), (0.8625, 3.40), (0, 3.40)], M_W, segs=72)
    lathe("GEO-shell-band", [(0.8625, 3.048), (0.876, 3.048), (0.876, 3.166), (0.8625, 3.166)],
          M_Y, segs=72, closed=True)
    lathe("GEO-flange-cone",
          [(0.760, 3.300), (0.890, 3.300), (0.890, 3.440), (0.760, 3.440)], M_Y, segs=72, closed=True)
    lathe("GEO-cone", [(0, 3.300), (0.7625, 3.300), (0.8625, 4.200), (0, 4.200)], M_W, segs=72)
    lathe("GEO-rim", [(0.772, 4.200), (0.880, 4.200), (0.880, 4.262), (0.862, 4.322),
                      (0.862, 4.390), (0.772, 4.390)], M_W, segs=72, closed=True)
    lathe("GEO-rim-lip", [(0.864, 4.378), (0.871, 4.383), (0.871, 4.400), (0.864, 4.395)],
          M_Y, segs=72, closed=True)
    lathe("GEO-dome",
          [(0, 4.390), (0.800, 4.390), (0.800, 4.440), (0.650, 4.495), (0.560, 4.560),
           (0.480, 4.620), (0.425, 4.675), (0.330, 4.720), (0, 4.740)], M_W, segs=64)''',
    '''    shell_lower = armour(lathe("GEO-shell-lower",
                              [(0, 1.96), (0.8125, 1.96), (0.8125, 2.70), (0.821, 2.735),
                               (0.821, 2.865), (0.8125, 2.90), (0.8625, 2.975),
                               (0.8625, 3.02), (0, 3.02)], M_W, segs=FACET), 0.018)
    armour(lathe("GEO-shell-main", [(0, 3.00), (0.8625, 3.00), (0.8625, 3.40), (0, 3.40)],
                 M_W, segs=FACET), 0.018)
    armour(lathe("GEO-shell-band", [(0.8625, 3.048), (0.876, 3.048), (0.876, 3.166),
                                   (0.8625, 3.166)], M_Y, segs=FACET, closed=True), 0.010)
    armour(lathe("GEO-flange-cone",
                 [(0.760, 3.300), (0.905, 3.300), (0.905, 3.440), (0.760, 3.440)],
                 M_Y, segs=FACET, closed=True), 0.012)
    armour(lathe("GEO-cone", [(0, 3.300), (0.7625, 3.300), (0.8625, 4.200), (0, 4.200)],
                 M_W, segs=FACET), 0.018)
    armour(lathe("GEO-rim", [(0.772, 4.200), (0.900, 4.200), (0.900, 4.268), (0.880, 4.330),
                             (0.880, 4.390), (0.772, 4.390)], M_W, segs=FACET, closed=True), 0.012)
    armour(lathe("GEO-rim-lip", [(0.882, 4.378), (0.890, 4.383), (0.890, 4.400),
                                 (0.882, 4.395)], M_Y, segs=FACET, closed=True), 0.006)
    armour(lathe("GEO-dome",
                 [(0, 4.390), (0.812, 4.390), (0.812, 4.470), (0.700, 4.520),
                  (0.560, 4.585), (0.430, 4.650), (0.300, 4.710), (0, 4.742)],
                 M_W, segs=FACET), 0.018)''')

# ---------------------------------------------------------------- rings follow the octagon
rep('''    lathe("GEO-armor-seal", [(0.812, 2.070), (0.912, 2.070), (0.912, 2.098), (0.812, 2.098)],''',
    '''    armour(lathe("GEO-armor-seal", [(0.812, 2.070), (0.912, 2.070), (0.912, 2.098),
                                   (0.812, 2.098)],''')
rep('''    lathe("GEO-armor-collar",''', '''    armour(lathe("GEO-armor-collar",''')
rep('''    lathe("GEO-armor-glow", [(0.902, 2.186), (0.9085, 2.186), (0.9085, 2.202), (0.902, 2.202)],''',
    '''    armour(lathe("GEO-armor-glow", [(0.902, 2.186), (0.9085, 2.186), (0.9085, 2.202),
                                    (0.902, 2.202)],''')
rep('''    lathe("GEO-rim-trim", [(0.866, 4.296), (0.876, 4.296), (0.876, 4.318), (0.866, 4.318)],''',
    '''    armour(lathe("GEO-rim-trim", [(0.866, 4.296), (0.876, 4.296), (0.876, 4.318),
                                  (0.866, 4.318)],''')

# ---------------------------------------------------------------- details sit on the flat face
rep('''    box("GEO-pod", (0.0, -0.8175, 2.860), (0.26, 0.090, 0.140), M_N, 0.010)''',
    '''    box("GEO-pod", (0.0, -0.7825, 2.860), (0.26, 0.090, 0.140), M_N, 0.010)''')
rep('''    box("GEO-pod-visor", (0.0, -0.8640, 2.868), (0.18, 0.012, 0.046), M_ND, 0.003)''',
    '''    box("GEO-pod-visor", (0.0, -0.8285, 2.868), (0.18, 0.012, 0.046), M_ND, 0.003)''')
rep('''        disc_y("GEO-pod-light-%+d" % k, k * 0.078, 2.868, 0.020, -0.872, -0.866, G, segs=20)''',
    '''        disc_y("GEO-pod-light-%+d" % k, k * 0.078, 2.868, 0.020, -0.836, -0.830, G, segs=20)''')
rep('''    box("GEO-hatch", (0.520, -0.672, 2.400), (0.200, 0.030, 0.260), M_N, 0.008)
    box("GEO-hatch-hinge", (0.520, -0.680, 2.532), (0.180, 0.020, 0.022), M_ND, 0.004)
    box("GEO-hatch-handle", (0.520, -0.686, 2.290), (0.090, 0.018, 0.020), M_S, 0.003)''',
    '''    box("GEO-hatch", (0.230, -0.766, 2.400), (0.170, 0.030, 0.260), M_N, 0.008)
    box("GEO-hatch-hinge", (0.230, -0.774, 2.532), (0.150, 0.020, 0.022), M_ND, 0.004)
    box("GEO-hatch-handle", (0.230, -0.780, 2.290), (0.080, 0.018, 0.020), M_S, 0.003)''')
rep('''    tube("GEO-run-pipe", (px, py, 2.100), (px, py, 3.330), 0.042, M_S)''',
    '''    tube("GEO-run-pipe", (px, py, 2.100), (px, py, 3.330), 0.042, M_S)''')
rep('''    px, py = -0.645, -0.545''', '''    px, py = -0.611, -0.517''')
rep('''    box("GEO-glow-platform", (0.0, -0.9075, 1.952), (1.960, 0.010, 0.014), G, 0.002)''',
    '''    box("GEO-glow-platform", (0.0, -0.9075, 1.952), (1.360, 0.010, 0.014), G, 0.002)''')

# hazard chevrons: keep them on the flat front face, clear of the glow strip
rep("for j, (xa, xb) in enumerate(((-1.430, -1.020), (1.020, 1.430))):",
    "for j, (xa, xb) in enumerate(((-1.120, -0.760), (0.760, 1.120))):")

# ---------------------------------------------------------------- delete the rejected line pass
rep('''    # ---- plate seams: funnel + dome + fascia ----''',
    '''    for _ob in list(bpy.data.objects):
        if _ob.name.startswith(("GEO-cone-mer", "GEO-dome-mer", "GEO-seam",
                                "GEO-drum-seam", "GEO-cone-seam", "GEO-fascia-seam")):
            bpy.data.objects.remove(_ob, do_unlink=True)

    # ---- side service module (asymmetric, chamfered) ----
    prism_xz("GEO-module", [(0.790, 2.080), (1.250, 2.080), (1.250, 2.560), (0.790, 2.560)],
             -0.870, -0.470, M_N, 0.014)
    prism_xz("GEO-module-cap", [(0.790, 2.560), (1.250, 2.560), (1.180, 2.650), (0.860, 2.650)],
             -0.870, -0.470, M_ND, 0.010)
    box("GEO-module-glow", (1.020, -0.878, 2.320), (0.300, 0.012, 0.016), G, 0.002)
    box("GEO-module-vent", (1.020, -0.874, 2.150), (0.300, 0.014, 0.070), M_ND, 0.004)

    # ---- plate seams: funnel + dome + fascia ----''')

io.open(P, "w", encoding="utf-8").write(s)
print("patched", n[0], "edits")
