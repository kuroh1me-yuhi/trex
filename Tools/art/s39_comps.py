import bpy, json, os, numpy as np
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
comp_of = [find(i) for i in range(n_v)]
roots = sorted(set(comp_of))
idx = {r: i for i, r in enumerate(roots)}
cid = [idx[c] for c in comp_of]

n_poly = len(me.polygons)
poly_comp = np.zeros(n_poly, dtype=np.int32)
for poly in me.polygons:
    poly_comp[poly.index] = cid[poly.vertices[0]]

img = bpy.data.images["Color_6596f076-192c-40ef-8b1d-383655efa0ec"]
W, H = img.size
px = np.array(img.pixels[:], dtype=np.float32).reshape(H, W, 4)
uv = me.uv_layers.active.data
pcol = np.zeros((n_poly, 3), dtype=np.float32)
for poly in me.polygons:
    li = poly.loop_indices
    u = sum(uv[i].uv[0] for i in li)/len(li); v = sum(uv[i].uv[1] for i in li)/len(li)
    x = int(min(max(u,0.0),0.9999)*W); y = int(min(max(v,0.0),0.9999)*H)
    pcol[poly.index] = px[y, x, :3]
srgb = np.where(pcol <= 0.0031308, pcol*12.92, 1.055*np.power(np.clip(pcol,0,None),1/2.4)-0.055)
srgb = np.clip(srgb,0,1)

co = np.array([list(v.co) for v in me.vertices], dtype=np.float64)
out = []
for c in roots:
    i = idx[c]
    m = poly_comp == i
    vm = np.array([j for j in range(n_v) if cid[j] == i])
    pts = co[vm]
    mn = pts.min(axis=0); mx = pts.max(axis=0)
    dim = mx - mn
    ctr = (mn + mx) / 2.0
    out.append({
        "id": i, "verts": int(len(vm)), "faces": int(m.sum()),
        "mn": [round(float(v),3) for v in mn], "mx": [round(float(v),3) for v in mx],
        "dim": [round(float(v),3) for v in dim],
        "ctr": [round(float(v),3) for v in ctr],
        "rgb": [int(v*255) for v in (srgb[m].mean(axis=0) if m.any() else [0,0,0])],
    })
out.sort(key=lambda d: -d["verts"])
json.dump({"components": out}, open(os.path.join(OUT, "comps.json"), "w", encoding="utf-8"), ensure_ascii=False, indent=1)
print("DSHCOMPS " + json.dumps({"n": len(out), "top12": out[:12]}, ensure_ascii=False))
