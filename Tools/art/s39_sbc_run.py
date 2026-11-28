import bpy, json, os, time
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
os.makedirs(OUT, exist_ok=True)
t0 = time.time()

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = [o for o in bpy.data.objects if o.type == "MESH"][0]
bpy.context.view_layer.objects.active = ob
bpy.ops.object.select_all(action="DESELECT")
ob.select_set(True)

info = {"in_faces": len(ob.data.polygons)}
# decimate for segmentation speed
mod = ob.modifiers.new("dec", "DECIMATE")
mod.ratio = 12000.0 / max(1, len(ob.data.polygons))
bpy.ops.object.modifier_apply(modifier="dec")
info["dec_faces"] = len(ob.data.polygons)

bpy.ops.object.mode_set(mode="EDIT")
bpy.ops.mesh.select_all(action="SELECT")
info["props"] = [p.identifier for p in bpy.ops.mesh.separate_by_collision.get_rna_type().properties if p.identifier not in ("rna_type",)]
try:
    r = bpy.ops.mesh.separate_by_collision(mode="SURFACE")
except Exception as e:
    r = "ERR %s: %s" % (type(e).__name__, e)
bpy.ops.object.mode_set(mode="OBJECT")
info["result"] = str(r)
parts = [o for o in bpy.data.objects if o.type == "MESH"]
info["n_parts"] = len(parts)
info["parts"] = sorted([{"n": o.name, "f": len(o.data.polygons)} for o in parts], key=lambda d: -d["f"])[:20]
info["elapsed"] = round(time.time()-t0,1)
print("DSHSBCRUN " + json.dumps(info, ensure_ascii=False))
