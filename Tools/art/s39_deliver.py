# S39 交付包：把 Tripo 第一版高模（保留全部细节、原始动态姿势）做成可直接拿走的模型文件。
# 产出 deliver/ 下：full GLB（4K 贴图，参考用）、LOD150 GLB+FBX（2048 贴图，可进 UE）、
# LOD60 GLB（1024 贴图，实例化/远处用）、四视图渲染、manifest。
import bpy, os, json, math
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\deliver"
TARGET_H = 1.70
os.makedirs(OUT, exist_ok=True)


def log(*a):
    print("DSH:", *a, flush=True)


def tris_of(me):
    return sum(len(p.vertices) - 2 for p in me.polygons)


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def load():
    bpy.ops.import_scene.gltf(filepath=SRC)
    obs = [o for o in bpy.context.scene.objects if o.type == 'MESH']
    assert len(obs) == 1, f"expect 1 mesh, got {len(obs)}"
    ob = obs[0]
    bpy.context.view_layer.objects.active = ob
    ob.select_set(True)
    # scale to 1.70 m
    bb = [ob.matrix_world @ Vector(c) for c in ob.bound_box]
    zmin = min(v.z for v in bb)
    zmax = max(v.z for v in bb)
    k = TARGET_H / (zmax - zmin)
    ob.scale = (k, k, k)
    bpy.context.view_layer.update()
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    # feet to z=0
    bb = [ob.matrix_world @ Vector(c) for c in ob.bound_box]
    dz = -min(v.z for v in bb)
    ob.location.z += dz
    bpy.context.view_layer.update()
    bpy.ops.object.transform_apply(location=True, rotation=False, scale=False)
    bb = [ob.matrix_world @ Vector(c) for c in ob.bound_box]
    info = {
        "scale_k": round(k, 6),
        "bounds": [[round(v.x, 4), round(v.y, 4), round(v.z, 4)] for v in (Vector((min(p.x for p in bb), min(p.y for p in bb), min(p.z for p in bb))), Vector((max(p.x for p in bb), max(p.y for p in bb), max(p.z for p in bb))))],
        "tris": tris_of(ob.data),
        "verts": len(ob.data.vertices),
    }
    log("LOAD", json.dumps(info))
    return ob, info


def resize_tex(ob, size):
    seen = set()
    for slot in ob.material_slots:
        m = slot.material
        if not m or not m.use_nodes:
            continue
        for n in m.node_tree.nodes:
            if n.type != 'TEX_IMAGE' or not n.image:
                continue
            img = n.image
            if img.name in seen:
                continue
            seen.add(img.name)
            try:
                if max(img.size) > size:
                    img.scale(size, size)
                img.pack()
            except Exception as e:  # noqa: BLE001
                log("TEXFAIL", img.name, str(e))
    log("TEX", size, sorted(seen))


def dup_decimate(ob, name, target_tris):
    bpy.ops.object.select_all(action='DESELECT')
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.duplicate()
    d = bpy.context.view_layer.objects.active
    cur = tris_of(d.data)
    ratio = min(1.0, float(target_tris) / max(1, cur))
    md = d.modifiers.new("dec", 'DECIMATE')
    md.decimate_type = 'COLLAPSE'
    md.ratio = ratio
    md.use_collapse_triangulate = True
    bpy.ops.object.modifier_apply(modifier=md.name)
    d.name = name
    d.data.name = name
    log("DECIMATE", name, "from", cur, "to", tris_of(d.data), "ratio", round(ratio, 4))
    return d


def export_glb(ob, path):
    bpy.ops.object.select_all(action='DESELECT')
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.export_scene.gltf(
        filepath=path,
        export_format='GLB',
        use_selection=True,
        export_apply=True,
        export_image_format='AUTO',
        export_yup=True,
    )
    log("GLB", os.path.basename(path), os.path.getsize(path))


def export_fbx(ob, path):
    bpy.ops.object.select_all(action='DESELECT')
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.export_scene.fbx(
        filepath=path,
        use_selection=True,
        apply_scale_options='FBX_SCALE_ALL',
        path_mode='COPY',
        embed_textures=True,
        mesh_smooth_type='FACE',
        bake_anim=False,
    )
    log("FBX", os.path.basename(path), os.path.getsize(path))


def setup_render():
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_EEVEE_NEXT'
    sc.render.resolution_x = 900
    sc.render.resolution_y = 1200
    sc.render.film_transparent = False
    sc.view_settings.view_transform = 'AgX'
    sc.view_settings.look = 'AgX - Medium High Contrast'
    w = bpy.data.worlds.new("W")
    sc.world = w
    w.use_nodes = True
    w.node_tree.nodes["Background"].inputs[0].default_value = (0.55, 0.56, 0.58, 1)
    w.node_tree.nodes["Background"].inputs[1].default_value = 0.6
    # floor
    bpy.ops.mesh.primitive_plane_add(size=12, location=(0, 0, 0))
    fl = bpy.context.active_object
    fl.name = "Floor"
    fm = bpy.data.materials.new("FloorMat")
    fm.use_nodes = True
    fm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.42, 0.43, 0.45, 1)
    fm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.8
    fl.data.materials.append(fm)
    # lights
    for name, loc, energy, size in [
        ("Key", (2.4, -2.8, 3.4), 700, 2.0),
        ("Fill", (-2.8, -1.6, 1.8), 260, 2.6),
        ("Rim", (0.6, 3.2, 2.6), 500, 2.0),
    ]:
        lt = bpy.data.lights.new(name, 'AREA')
        lt.energy = energy
        lt.size = size
        lo = bpy.data.objects.new(name, lt)
        bpy.context.collection.objects.link(lo)
        lo.location = loc
        d = Vector((0, 0, 1.0)) - Vector(loc)
        lo.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
    # camera
    cam = bpy.data.cameras.new("Cam")
    cam.lens = 70
    co = bpy.data.objects.new("Cam", cam)
    bpy.context.collection.objects.link(co)
    sc.camera = co
    return co


def shoot(co, name, angle_deg, dist=3.4, height=1.05, look_z=0.95):
    a = math.radians(angle_deg)
    co.location = (math.sin(a) * dist, -math.cos(a) * dist, height)
    d = Vector((0, 0, look_z)) - co.location
    co.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
    bpy.context.scene.render.filepath = os.path.join(OUT, name)
    bpy.ops.render.render(write_still=True)
    log("SHOT", name)


manifest = {}

# ---------- pass A: full detail, 4K textures ----------
reset()
ob, info = load()
manifest["full"] = info
export_glb(ob, os.path.join(OUT, "char_v1_full.glb"))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, "char_v1_full.blend"))
co = setup_render()
shoot(co, "char_v1_full_front.png", 0)
shoot(co, "char_v1_full_q34.png", 38)

# ---------- pass B: 150k LOD, 2048 textures ----------
reset()
ob, info = load()
lod150 = dup_decimate(ob, "char_v1_lod150k", 150000)
bpy.ops.object.select_all(action='DESELECT')
ob.select_set(True)
bpy.context.view_layer.objects.active = ob
bpy.ops.object.delete()
resize_tex(lod150, 2048)
manifest["lod150k"] = {"tris": tris_of(lod150.data), "verts": len(lod150.data.vertices), "tex": 2048}
export_glb(lod150, os.path.join(OUT, "char_v1_lod150k.glb"))
export_fbx(lod150, os.path.join(OUT, "char_v1_lod150k.fbx"))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, "char_v1_lod150k.blend"))
co = setup_render()
for nm, ang in [("front", 0), ("side", 90), ("back", 180), ("q34", 38)]:
    shoot(co, f"char_v1_lod150k_{nm}.png", ang)

# ---------- pass C: 60k LOD, 1024 textures ----------
reset()
ob, info = load()
lod60 = dup_decimate(ob, "char_v1_lod60k", 60000)
bpy.ops.object.select_all(action='DESELECT')
ob.select_set(True)
bpy.context.view_layer.objects.active = ob
bpy.ops.object.delete()
resize_tex(lod60, 1024)
manifest["lod60k"] = {"tris": tris_of(lod60.data), "verts": len(lod60.data.vertices), "tex": 1024}
export_glb(lod60, os.path.join(OUT, "char_v1_lod60k.glb"))
export_fbx(lod60, os.path.join(OUT, "char_v1_lod60k.fbx"))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, "char_v1_lod60k.blend"))

with open(os.path.join(OUT, "manifest.json"), "w", encoding="utf-8") as f:
    json.dump(manifest, f, ensure_ascii=False, indent=2)
log("MANIFEST", json.dumps(manifest, ensure_ascii=False))
log("DONE")
