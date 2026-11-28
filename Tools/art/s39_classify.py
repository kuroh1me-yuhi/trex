import bpy, json, os, math, colorsys
import numpy as np

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = [o for o in bpy.data.objects if o.type == "MESH"][0]
me = ob.data
img = bpy.data.images["Color_6596f076-192c-40ef-8b1d-383655efa0ec"]
W,H = img.size
px = np.array(img.pixels[:], dtype=np.float32).reshape(H,W,4)
uvl = me.uv_layers.active.data
n_poly = len(me.polygons)
rgb = np.zeros((n_poly,3), dtype=np.float32)
for poly in me.polygons:
    li = poly.loop_indices
    u = sum(uvl[i].uv[0] for i in li)/len(li); v = sum(uvl[i].uv[1] for i in li)/len(li)
    x = int(min(max(u,0.0),0.9999)*W); y = int(min(max(v,0.0),0.9999)*H)
    c = px[y,x,:3]
    rgb[poly.index] = np.where(c<=0.0031308, c*12.92, 1.055*np.power(np.clip(c,0,None),1/2.4)-0.055)
rgb = np.clip(rgb,0,1)
np.save(os.path.join(OUT,"face_rgb.npy"), rgb)

mx = rgb.max(axis=1); mn = rgb.min(axis=1)
sat = np.where(mx>0, (mx-mn)/np.maximum(mx,1e-6), 0)
r,g,b = rgb[:,0], rgb[:,1], rgb[:,2]
hue = np.zeros(n_poly, dtype=np.float32)
for i in range(n_poly):
    h,s,v = colorsys.rgb_to_hsv(float(r[i]), float(g[i]), float(b[i]))
    hue[i] = h*360.0

lab = np.full(n_poly, -1, dtype=np.int32)
# red / pink leather accents
lab[((hue>330)|(hue<25)) & (sat>0.35) & (mx>0.25)] = 1      # RED
# green accents
lab[(hue>80)&(hue<170)&(sat>0.25)&(mx>0.25)] = 2            # GREEN
# yellow / gold
lab[(hue>=25)&(hue<=70)&(sat>0.28)&(mx>0.3)] = 3            # YELLOW
# dark leather / black
lab[(lab==-1)&(mx<0.30)] = 4                                 # DARK
# skin: warm, moderate sat
lab[(lab==-1)&(sat>0.10)&(sat<0.40)&(hue>=5)&(hue<=45)&(mx>0.45)] = 5   # SKIN
# hair / cloth light-neutral (cool or very low sat, bright)
lab[(lab==-1)&(mx>0.78)] = 6
lab[(lab==-1)] = 7   # mid grey / other
names = {1:"RED",2:"GREEN",3:"YELLOW",4:"DARK",5:"SKIN",6:"LIGHT",7:"MID"}
cnt = {names[k]: int((lab==k).sum()) for k in names}
json.dump({"counts":cnt}, open(os.path.join(OUT,"face_classes.json"),"w"), indent=1)
np.save(os.path.join(OUT,"face_class.npy"), lab)
print("DSHCLS " + json.dumps(cnt, ensure_ascii=False))
