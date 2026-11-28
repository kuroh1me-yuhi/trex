# -*- coding: utf-8 -*-
"""Probe v2: island-level facts for the limb groups."""
import bpy, json, math, os
from mathutils import Vector

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
SRC = os.path.join(PARTS, "char_full_parts.glb")
OUT = os.path.join(PARTS, "s39j_measure.json")


def base_name(n):
    for suf in (".001", ".002", ".003", ".004"):
        if n.endswith(suf):
            n = n[: -len(suf)]
    if n.startswith("part_"):
        n = n[5:]
    return n


def islands_of(me):
    n = len(me.vertices)
    par = list(range(n))

    def find(a):
        while par[a] != a:
            par[a] = par[par[a]]
            a = par[a]
        return a

    for e in me.edges:
        ra, rb = find(e.vertices[0]), find(e.vertices[1])
        if ra != rb:
            par[rb] = ra
    buckets = {}
    for i in range(n):
        buckets.setdefault(find(i), []).append(i)
    out = list(buckets.values())
    out.sort(key=len, reverse=True)
    return out


def bbox(pts):
    xs = [p.x for p in pts]; ys = [p.y for p in pts]; zs = [p.z for p in pts]
    return [round(min(xs), 3), round(min(ys), 3), round(min(zs), 3),
            round(max(xs), 3), round(max(ys), 3), round(max(zs), 3)]


def ctr(pts):
    n = float(len(pts))
    return [round(sum(p.x for p in pts) / n, 3), round(sum(p.y for p in pts) / n, 3),
            round(sum(p.z for p in pts) / n, 3)]


def pca(pts):
    """principal axis + extent along it"""
    n = len(pts)
    c = Vector((sum(p.x for p in pts) / n, sum(p.y for p in pts) / n, sum(p.z for p in pts) / n))
    xx = xy = xz = yy = yz = zz = 0.0
    for p in pts:
        d = p - c
        xx += d.x * d.x; xy += d.x * d.y; xz += d.x * d.z
        yy += d.y * d.y; yz += d.y * d.z; zz += d.z * d.z
    # power iteration for dominant eigenvector
    v = Vector((0.3, 0.3, 0.9)).normalized()
    M = ((xx, xy, xz), (xy, yy, yz), (xz, yz, zz))
    for _ in range(80):
        nv = Vector((M[0][0] * v.x + M[0][1] * v.y + M[0][2] * v.z,
                     M[1][0] * v.x + M[1][1] * v.y + M[1][2] * v.z,
                     M[2][0] * v.x + M[2][1] * v.y + M[2][2] * v.z))
        if nv.length < 1e-12:
            break
        v = nv.normalized()
    ts = [(p - c).dot(v) for p in pts]
    lo = min(ts); hi = max(ts)
    a = c + v * lo
    b = c + v * hi
    return {"axis": [round(v.x, 3), round(v.y, 3), round(v.z, 3)],
            "a": [round(q, 3) for q in a], "b": [round(q, 3) for q in b],
            "len": round(hi - lo, 3)}


def slabs(pts, axis_hint, nbins=14):
    """centerline by iterative perpendicular-slab centroids along a polyline"""
    n = len(pts)
    if n < 60:
        return []
    c = Vector((sum(p.x for p in pts) / n, sum(p.y for p in pts) / n, sum(p.z for p in pts) / n))
    axis = Vector(axis_hint).normalized()
    ts = [(p - c).dot(axis) for p in pts]
    lo, hi = min(ts), max(ts)
    stations = []
    for i in range(nbins):
        t0 = lo + (hi - lo) * i / nbins
        t1 = lo + (hi - lo) * (i + 1) / nbins
        sel = [p for p in pts if t0 <= (p - c).dot(axis) <= t1]
        if len(sel) < 12:
            continue
        stations.append([Vector((sum(p.x for p in sel) / len(sel),
                                 sum(p.y for p in sel) / len(sel),
                                 sum(p.z for p in sel) / len(sel))), len(sel)])
    # refine: local direction from neighbours, keep same station count
    for it in range(3):
        new = []
        for i, (sc, cnt) in enumerate(stations):
            if i == 0:
                d = stations[1][0] - sc
            elif i == len(stations) - 1:
                d = sc - stations[-2][0]
            else:
                d = stations[i + 1][0] - stations[i - 1][0]
            if d.length < 1e-9:
                new.append([sc, cnt]); continue
            d = d.normalized()
            sel = [p for p in pts if abs((p - sc).dot(d)) < 0.022]
            if len(sel) < 12:
                new.append([sc, cnt]); continue
            nc = Vector((sum(p.x for p in sel) / len(sel),
                         sum(p.y for p in sel) / len(sel),
                         sum(p.z for p in sel) / len(sel)))
            new.append([nc, len(sel)])
        stations = new
    out = []
    for i, (sc, cnt) in enumerate(stations):
        if i == 0:
            d = stations[1][0] - sc
        elif i == len(stations) - 1:
            d = sc - stations[-2][0]
        else:
            d = stations[i + 1][0] - stations[i - 1][0]
        d = d.normalized() if d.length > 1e-9 else Vector((0, 0, 1))
        sel = [p for p in pts if abs((p - sc).dot(d)) < 0.02]
        if len(sel) < 12:
            continue
        rs = sorted([(p - sc).length for p in sel])
        out.append({"c": [round(sc.x, 3), round(sc.y, 3), round(sc.z, 3)],
                    "d": [round(d.x, 2), round(d.y, 2), round(d.z, 2)],
                    "n": len(sel), "r": round(rs[len(rs) // 2], 3),
                    "r9": round(rs[int(len(rs) * 0.9)], 3)})
    return out


def main():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=SRC)
    objs = {}
    for o in bpy.context.scene.objects:
        if o.type == "MESH":
            objs[base_name(o.name)] = o
    data = {}

    def pts_of(g):
        o = objs[g]
        mw = o.matrix_world
        return [mw @ v.co for v in o.data.vertices]

    def isl_pts(g):
        o = objs[g]
        mw = o.matrix_world
        me = o.data
        return [[mw @ me.vertices[i].co for i in iv] for iv in islands_of(me)]

    print("=== GLOBAL ===")
    allp = []
    for g, o in objs.items():
        mw = o.matrix_world
        allp.extend([mw @ v.co for v in o.data.vertices])
    print("bbox", bbox(allp))

    for g in ("legs", "socks", "boots", "glove", "arm_skin", "face", "skirt"):
        if g not in objs:
            continue
        print("=== %s ===" % g)
        rec = {"bbox": bbox(pts_of(g)), "islands": []}
        for k, ip in enumerate(isl_pts(g)):
            if len(ip) < 150:
                continue
            r = {"i": k, "n": len(ip), "bb": bbox(ip), "c": ctr(ip), "pca": pca(ip)}
            rec["islands"].append(r)
            print(" isl%-3d n=%-6d bb=%s c=%s pca=%s" % (k, len(ip), r["bb"], r["c"],
                                                          [r["pca"]["a"], r["pca"]["b"], r["pca"]["len"]]))
        if g in ("legs", "boots", "glove"):
            # centerline per island via pca axis hint
            for r in rec["islands"][:6]:
                ip = isl_pts(g)[r["i"]]
                r["chain"] = slabs(ip, r["pca"]["axis"], 12)
                print("   chain", r["i"])
                for s in r["chain"]:
                    print("    ", s)
        data[g] = rec

    # clothes silhouette (central band) for torso radius
    if "clothes" in objs:
        pts = pts_of("clothes")
        print("=== clothes silhouette (band |y-0.1|<0.13) ===")
        rows = []
        zs = [p.z for p in pts]
        lo, hi = min(zs), max(zs)
        for i in range(44):
            z0 = lo + (hi - lo) * i / 44
            z1 = lo + (hi - lo) * (i + 1) / 44
            sel = [p for p in pts if z0 <= p.z <= z1]
            if len(sel) < 30:
                continue
            band = [p for p in sel if abs(p.y - 0.1) < 0.13]
            if len(band) < 20:
                continue
            xs = sorted(p.x for p in band)
            ys = sorted(p.y for p in band)
            rows.append({"z": round((z0 + z1) / 2, 3), "n": len(band),
                         "x": [round(xs[0], 3), round(xs[-1], 3)],
                         "y": [round(ys[0], 3), round(ys[-1], 3)]})
            print("  z=%.3f n=%-5d x=%s y=%s" % ((z0 + z1) / 2, len(band),
                                                 [round(xs[0], 3), round(xs[-1], 3)],
                                                 [round(ys[0], 3), round(ys[-1], 3)]))
        data["clothes"] = {"silhouette": rows, "bbox": bbox(pts)}

    with open(OUT, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False, indent=1)
    print("DSH WROTE", OUT)


main()
