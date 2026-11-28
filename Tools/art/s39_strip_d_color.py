import bpy, json, os, numpy as np
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, "weld.blend"))
ob = bpy.data.objects["Char"]
me = ob.data
img = bpy.data.images["Color_6596f076-192c-40ef-8b1d-383655efa0ec"]
W, H = img.size
px = np.array(img.pixels[:], dtype=np.float32).reshape(H, W, 4)

uv = me.uv_layers.active.data
cols = np.zeros((len(me.polygons), 3), dtype=np.float32)
cent = np.zeros((len(me.polygons), 3), dtype=np.float32)
for poly in me.polygons:
    li = poly.loop_indices
    us = [uv[i].uv[0] for i in li]; vs = [uv[i].uv[1] for i in li]
    u = sum(us)/len(us); v = sum(vs)/len(vs)
    x = int(min(max(u,0.0),0.9999)*W); y = int(min(max(v,0.0),0.9999)*H)
    cols[poly.index] = px[y, x, :3]
    cent[poly.index] = tuple(poly.center)

# srgb encode for readability
srgb = np.where(cols <= 0.0031308, cols*12.92, 1.055*np.power(np.clip(cols,0,None), 1/2.4)-0.055)
q = (np.clip(srgb,0,1)*255).astype(np.int32)
key = (q[:,0]//24)*10000 + (q[:,1]//24)*100 + (q[:,2]//24)
uniq, counts = np.unique(key, return_counts=True)
order = np.argsort(-counts)[:25]
buckets = []
for i in order:
    k = uniq[i]; mask = key == k
    m = q[mask].mean(axis=0)
    c = cent[mask].mean(axis=0)
    z = cent[mask][:,2]
    buckets.append({"rgb": [int(v) for v in m], "faces": int(counts[i]),
                    "ctr": [round(float(v),3) for v in c],
                    "zmin": round(float(z.min()),3), "zmax": round(float(z.max()),3)})
print("DSHATLAS " + json.dumps({"faces": len(me.polygons), "buckets": buckets}, ensure_ascii=False))
