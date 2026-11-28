import bpy, json, time, os

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
os.makedirs(OUT, exist_ok=True)
t0 = time.time()

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=SRC)
meshes = [o for o in bpy.data.objects if o.type == "MESH"]
info = {"objects": [o.name for o in meshes]}
info["raw_verts"] = sum(len(o.data.vertices) for o in meshes)
info["raw_polys"] = sum(len(o.data.polygons) for o in meshes)

bpy.ops.object.select_all(action="DESELECT")
for o in meshes:
    o.select_set(True)
bpy.context.view_layer.objects.active = meshes[0]
if len(meshes) > 1:
    bpy.ops.object.join()
ob = bpy.context.active_object
ob.name = "Char"
info["joined_verts"] = len(ob.data.vertices)
info["joined_polys"] = len(ob.data.polygons)

bpy.ops.object.mode_set(mode="EDIT")
bpy.ops.mesh.select_all(action="SELECT")
bpy.ops.mesh.remove_doubles(threshold=0.0005)
bpy.ops.mesh.normals_make_consistent(inside=False)
bpy.ops.object.mode_set(mode="OBJECT")
info["welded_verts"] = len(ob.data.vertices)
info["welded_polys"] = len(ob.data.polygons)
info["bbox_min"] = [round(v,4) for v in ob.bound_box[0]]
info["dims"] = [round(v,4) for v in ob.dimensions]
info["materials"] = [m.name if m else None for m in ob.data.materials]
info["elapsed"] = round(time.time()-t0,1)

bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, "weld.blend"))
print("DSHWELD " + json.dumps(info, ensure_ascii=False))
