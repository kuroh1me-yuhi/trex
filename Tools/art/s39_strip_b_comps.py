import bpy, json, os
from collections import defaultdict

OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, "weld.blend"))
ob = bpy.data.objects["Char"]
me = ob.data
n_v = len(me.vertices)
parent = list(range(n_v))

def find(a):
    while parent[a] != a:
        parent[a] = parent[parent[a]]
        a = parent[a]
    return a

def union(a, b):
    ra, rb = find(a), find(b)
    if ra != rb:
        parent[rb] = ra

for e in me.edges:
    union(e.vertices[0], e.vertices[1])

comps = defaultdict(list)
for i in range(n_v):
    comps[find(i)].append(i)

co = [v.co for v in me.vertices]
items = []
for root, verts in comps.items():
    xs = [co[i].x for i in verts]; ys = [co[i].y for i in verts]; zs = [co[i].z for i in verts]
    items.append({
        "verts": len(verts),
        "bbox": [round(min(xs),3), round(max(xs),3), round(min(ys),3), round(max(ys),3), round(min(zs),3), round(max(zs),3)],
        "center": [round((min(xs)+max(xs))/2,3), round((min(ys)+max(ys))/2,3), round((min(zs)+max(zs))/2,3)],
    })
items.sort(key=lambda d: -d["verts"])
res = {"total_verts": n_v, "components": len(items), "top": items[:40], "tiny_below_200": sum(1 for i in items if i["verts"] < 200)}
print("DSHCOMP " + json.dumps(res, ensure_ascii=False))
