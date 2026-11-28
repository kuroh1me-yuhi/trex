import bpy, json, os, math
import numpy as np
from collections import defaultdict

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = [o for o in bpy.data.objects if o.type == "MESH"][0]
me = ob.data
n_v = len(me.vertices)
parent = list(range(n_v))
def find(a):
    while parent[a] != a:
        parent[a] = parent[parent[a]]; a = parent[a]
    return a
for e in me.edges:
    ra, rb = find(e.vertices[0]), find(e.vertices[1])
    if ra != rb: parent[rb] = ra
comp = [find(i) for i in range(n_v)]
roots = sorted(set(comp))
idx = {r:i for i,r in enumerate(roots)}
cid = np.array([idx[c] for c in comp], dtype=np.int32)

img = bpy.data.images["Color_6596f076-192c-40ef-8b1d-383655efa0ec"]
W,H = img.size
px = np.array(img.pixels[:], dtype=np.float32).reshape(H,W,4)
uvl = me.uv_layers.active.data
n_poly = len(me.polygons)
pcomp = np.zeros(n_poly, dtype=np.int32)
pcol = np.zeros((n_poly,3), dtype=np.float32)
for poly in me.polygons:
    li = poly.loop_indices
    pcomp[poly.index] = cid[poly.vertices[0]]
    u = sum(uvl[i].uv[0] for i in li)/len(li); v = sum(uvl[i].uv[1] for i in li)/len(li)
    x = int(min(max(u,0.0),0.9999)*W); y = int(min(max(v,0.0),0.9999)*H)
    pcol[poly.index] = px[y,x,:3]
srgb = np.clip(np.where(pcol<=0.0031308, pcol*12.92, 1.055*np.power(np.clip(pcol,0,None),1/2.4)-0.055),0,1)

co = np.array([list(v.co) for v in me.vertices], dtype=np.float64)
rows = []
for i, r in enumerate(roots):
    vm = cid == i
    pts = co[vm]; mn = pts.min(axis=0); mx = pts.max(axis=0)
    fm = pcomp == i
    c = srgb[fm].mean(axis=0) if fm.any() else np.zeros(3)
    mxf = c.max(); mnf = c.min(); sat = 0.0 if mxf <= 0 else (mxf-mnf)/mxf
    rows.append({"i": i, "v": int(vm.sum()), "f": int(fm.sum()),
        "ctr":[round(float(x),3) for x in (mn+mx)/2], "dim":[round(float(x),3) for x in (mx-mn)],
        "z":[round(float(mn[2]),3), round(float(mx[2]),3)], "y":[round(float(mn[1]),3), round(float(mx[1]),3)],
        "rgb":[int(v*255) for v in c], "sat": round(float(sat),3), "val": round(float(mxf),3)})
rows.sort(key=lambda d:-d["v"])
json.dump(rows, open(os.path.join(OUT,"islands_table.json"),"w",encoding="utf-8"), ensure_ascii=False, indent=1)

lines = []
for d in rows[:60]:
    lines.append("%2d v=%5d ctr=(%6.3f,%6.3f,%6.3f) dim=(%5.3f,%5.3f,%5.3f) rgb=(%3d,%3d,%3d) sat=%.2f val=%.2f"
        % (d["i"], d["v"], *d["ctr"], *d["dim"], *d["rgb"], d["sat"], d["val"]))
print("DSHTABLE " + json.dumps({"n":len(rows)}, ensure_ascii=False))
print("DSHLINES\n" + "\n".join(lines))
