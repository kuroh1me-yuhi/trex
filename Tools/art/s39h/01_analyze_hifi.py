"""S39h step 1: read the image-version high-poly into a numeric working form.

Goals
  * import char_hifi_raw.decoded-*.glb, rescale to 1.70 m, save a reusable .blend
  * dump world-space vertices / triangles to .npy so later steps never re-import
  * report connected islands (are the bag / hair separate shells?)
  * slice the cloud at fixed heights and label 2D blobs -> real joint candidates

No guessing from bbox ratios: every joint number later comes from these tables.
"""

import json
import os
import sys

import bpy
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\hifi\char_hifi_raw.decoded-ca3b5976d85c.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\final"
WORK = os.path.join(OUT, "work")
TARGET_HEIGHT = 1.70


def log(message):
    print("[S39H-01] " + message, flush=True)


def main():
    os.makedirs(WORK, exist_ok=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=SRC)

    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    log("meshes=%d" % len(meshes))
    bpy.ops.object.select_all(action="DESELECT")
    for o in meshes:
        o.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    if len(meshes) > 1:
        bpy.ops.object.join()
    obj = bpy.context.view_layer.objects.active
    obj.name = "CHAR_HiFi"

    # bake the world matrix into the data so later steps can use plain coords
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

    n_verts = len(obj.data.vertices)

    def read_co():
        buf = np.empty(n_verts * 3, dtype=np.float32)
        obj.data.vertices.foreach_get("co", buf)
        return buf.reshape(-1, 3).astype(np.float64)

    co = read_co()

    lo = co.min(axis=0)
    hi = co.max(axis=0)
    log("raw bounds lo=%s hi=%s" % (np.round(lo, 5).tolist(), np.round(hi, 5).tolist()))
    log("raw size=%s" % np.round(hi - lo, 5).tolist())

    # Z is up in the imported glTF; the figure's height is the Z extent.
    scale = TARGET_HEIGHT / float(hi[2] - lo[2])
    log("scale to %.2f m = %.6f" % (TARGET_HEIGHT, scale))

    # centre X/Y, drop soles to z=0, scale -- all in one transform
    obj.scale = (scale, scale, scale)
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    co = read_co()
    shift = np.array([
        -0.5 * (co[:, 0].min() + co[:, 0].max()),
        -0.5 * (co[:, 1].min() + co[:, 1].max()),
        -co[:, 2].min(),
    ])
    obj.location = tuple(shift)
    bpy.ops.object.transform_apply(location=True, rotation=False, scale=False)
    co = read_co()

    me = obj.data
    me.calc_loop_triangles()
    tris = np.empty(len(me.loop_triangles) * 3, dtype=np.int32)
    me.loop_triangles.foreach_get("vertices", tris)
    tris = tris.reshape(-1, 3)
    log("verts=%d tris=%d" % (len(co), len(tris)))

    np.save(os.path.join(WORK, "hifi_verts.npy"), co.astype(np.float32))
    np.save(os.path.join(WORK, "hifi_tris.npy"), tris)
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(WORK, "hifi_m.npy".replace(".npy", ".blend")))
    log("saved work blend + npy")

    lo = co.min(axis=0)
    hi = co.max(axis=0)
    report = {
        "source": SRC,
        "verts": int(len(co)),
        "tris": int(len(tris)),
        "bounds_lo": [round(float(v), 5) for v in lo],
        "bounds_hi": [round(float(v), 5) for v in hi],
        "size": [round(float(v), 5) for v in (hi - lo)],
    }

    # ---- islands (union-find over unique edges) -----------------------------
    a = tris[:, [0, 1, 1, 2, 2, 0]].reshape(-1)
    b = tris[:, [1, 2, 2, 0, 0, 1]].reshape(-1)
    parent = np.arange(len(co), dtype=np.int32)
    par = parent.tolist()  # python list is much faster for find loops

    def find(x):
        while par[x] != x:
            par[x] = par[par[x]]
            x = par[x]
        return x

    ea = a.tolist()
    eb = b.tolist()
    for i in range(len(ea)):
        ra = find(ea[i])
        rb = find(eb[i])
        if ra != rb:
            par[rb] = ra

    roots = np.array([find(i) for i in range(len(co))], dtype=np.int32)
    uniq, inverse, counts = np.unique(roots, return_inverse=True, return_counts=True)
    order = np.argsort(-counts)
    log("islands=%d (top 12 by vertex count)" % len(uniq))
    islands = []
    for k in order[:12]:
        mask = inverse == k
        sub = co[mask]
        islands.append({
            "id": int(k),
            "verts": int(counts[k]),
            "lo": [round(float(v), 4) for v in sub.min(axis=0)],
            "hi": [round(float(v), 4) for v in sub.max(axis=0)],
            "centroid": [round(float(v), 4) for v in sub.mean(axis=0)],
        })
        log("  island %d: %d verts lo=%s hi=%s" % (k, counts[k], islands[-1]["lo"], islands[-1]["hi"]))
    report["island_count"] = int(len(uniq))
    report["islands_top"] = islands
    np.save(os.path.join(WORK, "hifi_island.npy"), inverse.astype(np.int32))

    # ---- horizontal slices with 2D blob labelling ---------------------------
    xs, ys, zs = co[:, 0], co[:, 1], co[:, 2]
    cell = 0.01
    slices = []
    heights = np.round(np.arange(0.02, 1.71, 0.02), 3)
    for z in heights:
        sel = np.abs(zs - z) < 0.012
        if sel.sum() < 20:
            continue
        sx, sy = xs[sel], ys[sel]
        i0 = np.floor((sx - (-0.9)) / cell).astype(np.int32)
        j0 = np.floor((sy - (-0.9)) / cell).astype(np.int32)
        i0 = np.clip(i0, 0, 179)
        j0 = np.clip(j0, 0, 179)
        grid = np.zeros((180, 180), dtype=bool)
        grid[i0, j0] = True
        # 4-connected flood fill
        seen = np.zeros_like(grid)
        blobs = []
        for ci in range(180):
            col = np.nonzero(grid[ci] & ~seen[ci])[0]
            for cj in col:
                if seen[ci, cj]:
                    continue
                stack = [(ci, cj)]
                seen[ci, cj] = True
                cells = []
                while stack:
                    pi, pj = stack.pop()
                    cells.append((pi, pj))
                    for di, dj in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                        ni, nj = pi + di, pj + dj
                        if 0 <= ni < 180 and 0 <= nj < 180 and grid[ni, nj] and not seen[ni, nj]:
                            seen[ni, nj] = True
                            stack.append((ni, nj))
                if len(cells) < 4:
                    continue
                ci_arr = np.array(cells)
                bx = (ci_arr[:, 0] - 0.5) * cell - 0.9
                by = (ci_arr[:, 1] - 0.5) * cell - 0.9
                blobs.append({
                    "cells": len(cells),
                    "x": [round(float(bx.min()), 3), round(float(bx.max()), 3)],
                    "y": [round(float(by.min()), 3), round(float(by.max()), 3)],
                    "c": [round(float(bx.mean()), 3), round(float(by.mean()), 3)],
                })
        blobs.sort(key=lambda d: -d["cells"])
        slices.append({"z": float(z), "verts": int(sel.sum()), "blobs": blobs[:6]})

    report["slices"] = slices
    for s in slices[::2]:
        txt = " | ".join("%d@x[%.2f,%.2f]y[%.2f,%.2f]" % (b["cells"], b["x"][0], b["x"][1], b["y"][0], b["y"][1]) for b in s["blobs"][:4])
        log("z=%.2f n=%d :: %s" % (s["z"], s["verts"], txt))

    with open(os.path.join(WORK, "hifi_analysis.json"), "w", encoding="utf-8") as fh:
        json.dump(report, fh, ensure_ascii=False, indent=2)
    log("DONE")


main()
