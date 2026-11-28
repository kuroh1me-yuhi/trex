"""A-pose check: import GLB, print bounds & symmetric measurements, render ortho front/side/back."""
import sys
from pathlib import Path

import bpy
from mathutils import Vector

GLB = Path(r"E:\gameset\Art\TripoAssets\S39\apose\char_apose_raw.glb")
OUT = GLB.parent


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def import_glb(path: Path):
    bpy.ops.import_scene.gltf(filepath=str(path))
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    return meshes


def main():
    clear()
    meshes = import_glb(GLB)
    print("MESHES", [(m.name, len(m.data.polygons)) for m in meshes])
    if not meshes:
        print("ERROR: no mesh")
        return 1

    # join for measurement
    bpy.ops.object.select_all(action="DESELECT")
    for m in meshes:
        m.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    if len(meshes) > 1:
        bpy.ops.object.join()
    obj = bpy.context.view_layer.objects.active
    verts = [obj.matrix_world @ v.co for v in obj.data.vertices]
    xs = [v.x for v in verts]
    ys = [v.y for v in verts]
    zs = [v.z for v in verts]
    lo = Vector((min(xs), min(ys), min(zs)))
    hi = Vector((max(xs), max(ys), max(zs)))
    size = hi - lo
    print(f"BOUNDS min=({lo.x:.3f},{lo.y:.3f},{lo.z:.3f}) max=({hi.x:.3f},{hi.y:.3f},{hi.z:.3f}) size=({size.x:.3f},{size.y:.3f},{size.z:.3f})")

    # normalize scale so height = 1.70
    s = 1.70 / size.z if size.z else 1.0
    print(f"SCALE_FOR_170={s:.4f}")

    # symmetry: compare x histogram sides
    left = [v for v in verts if v.x < -0.02 * size.z]
    right = [v for v in verts if v.x > 0.02 * size.z]
    print(f"VERTS left={len(left)} right={len(right)} ratio={len(right)/max(1,len(left)):.3f}")

    # arm angle: take the widest ring band near shoulder height (upper 25% of body)
    z_top = hi.z
    z_shoulder = lo.z + size.z * 0.78
    band = [v for v in verts if z_shoulder <= v.z <= z_shoulder + size.z * 0.05]
    if band:
        extremes = max(band, key=lambda v: abs(v.x))
        print(f"ARM_EXTREME x={extremes.x:.3f} z={extremes.z:.3f} (z_range center {z_shoulder:.3f})")

    # leg check: bottom 20% z, are there two clusters separated in x?
    z_feet = lo.z + size.z * 0.05
    feet = [v for v in verts if v.z <= z_feet]
    if feet:
        fxs = sorted(v.x for v in feet)
        span = fxs[-1] - fxs[0]
        print(f"FEET count={len(feet)} x_span={span:.3f} min={fxs[0]:.3f} max={fxs[-1]:.3f}")

    # ground the object at z=0 and center x
    cx = (lo.x + hi.x) / 2
    for v in obj.data.vertices:
        v.co.x -= cx / s if s else 0
        v.co.z -= lo.z / s if s else 0
    obj.data.update()

    # render setup
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE_NEXT"
    scene.render.resolution_x = 900
    scene.render.resolution_y = 1200
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.look = "AgX - Medium High Contrast"

    world = bpy.data.worlds.new("W")
    world.use_nodes = True
    world.node_tree.nodes["Background"].inputs[0].default_value = (0.55, 0.57, 0.60, 1)
    world.node_tree.nodes["Background"].inputs[1].default_value = 0.5
    scene.world = world

    for loc, energy in [((4, -5, 5), 800), ((-5, -3, 3), 260), ((0, 5, 4), 380)]:
        bpy.ops.object.light_add(type="AREA", location=loc)
        L = bpy.context.object
        L.data.energy = energy
        L.data.size = 4
        d = Vector((0, 0, 1.2)) - Vector(loc)
        L.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()

    bpy.ops.mesh.primitive_plane_add(size=20, location=(0, 0, 0))
    g = bpy.context.object
    gm = bpy.data.materials.new("G")
    gm.use_nodes = True
    gm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.30, 0.31, 0.33, 1)
    gm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.7
    g.data.materials.append(gm)

    cam_data = bpy.data.cameras.new("C")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 2.2
    cam = bpy.data.objects.new("C", cam_data)
    scene.collection.objects.link(cam)
    scene.camera = cam

    target = Vector((0, 0, 0.85))
    shots = [
        ("apose_front", Vector((0, -6, 0.9))),
        ("apose_side", Vector((6, 0, 0.9))),
        ("apose_back", Vector((0, 6, 0.9))),
        ("apose_three_quarter", Vector((4.2, -4.2, 1.6))),
    ]
    for name, pos in shots:
        cam.location = pos
        cam.rotation_euler = (target - pos).to_track_quat("-Z", "Y").to_euler()
        if name == "apose_three_quarter":
            scene.render.resolution_x = 1024
            scene.render.resolution_y = 1024
        scene.render.filepath = str(OUT / f"{name}.png")
        bpy.ops.render.render(write_still=True)
        print("SHOT", scene.render.filepath)
    print("ALL DONE")
    return 0


if __name__ == "__main__":
    sys.exit(main())
