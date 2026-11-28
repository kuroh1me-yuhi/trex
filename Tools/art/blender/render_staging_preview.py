"""Render a review contact sheet from exported staging FBX files.

This is a visual QA helper, not part of the rebuild contract. It imports the
actual FBX files (rather than rebuilding in-memory geometry), so it also checks
that LOD0 names, transforms and texture references survive export/import.
"""

import argparse
import math
import os
import sys

import bpy
from mathutils import Vector


SAMPLES = (
    "Machines/SM_Miner.fbx",
    "Machines/SM_MegaMiner.fbx",
    "Machines/SM_Refinery.fbx",
    "Machines/SM_Reactor.fbx",
    "Nodes/SM_Node_IronOre.fbx",
    "Props/SM_Prop_PineTree.fbx",
    "Enemies/SM_Enemy_Brute.fbx",
    "Enemies/SM_Enemy_Titan.fbx",
)


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--out", required=True)
    return parser.parse_args(argv)


def mesh_bounds(objects):
    points = []
    for obj in objects:
        points.extend(obj.matrix_world @ Vector(corner) for corner in obj.bound_box)
    lo = Vector((min(p.x for p in points), min(p.y for p in points), min(p.z for p in points)))
    hi = Vector((max(p.x for p in points), max(p.y for p in points), max(p.z for p in points)))
    return lo, hi


def main():
    args = parse_args()
    root = os.path.abspath(args.root)
    out = os.path.abspath(args.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene

    imported_groups = []
    positions = (
        (-6.2, 4.4), (0.0, 4.6), (6.2, 4.4), (-6.2, -2.2),
        (0.0, -2.1), (6.2, -2.2), (-3.3, -7.4), (3.3, -7.5),
    )
    for relative, position in zip(SAMPLES, positions):
        before = set(bpy.data.objects)
        bpy.ops.import_scene.fbx(filepath=os.path.join(root, relative), use_image_search=True)
        imported = [obj for obj in bpy.data.objects if obj not in before and obj.type == "MESH"]
        keep = [obj for obj in imported if not obj.name.startswith("LOD1_")
                and not obj.name.startswith("UCX_")]
        remove = [obj for obj in imported if obj not in keep]
        for obj in remove:
            bpy.data.objects.remove(obj, do_unlink=True)
        if not keep:
            raise RuntimeError("no LOD0 mesh imported for " + relative)
        lo, hi = mesh_bounds(keep)
        center = (lo + hi) * 0.5
        offset = Vector((position[0] - center.x, position[1] - center.y, -lo.z))
        for obj in keep:
            obj.location += offset
        imported_groups.append((relative, keep))

    all_meshes = [obj for _, group in imported_groups for obj in group]
    lo, hi = mesh_bounds(all_meshes)

    floor_material = bpy.data.materials.new("Preview_Floor")
    floor_material.diffuse_color = (0.025, 0.032, 0.040, 1.0)
    floor_material.use_nodes = True
    floor_bsdf = floor_material.node_tree.nodes.get("Principled BSDF")
    floor_bsdf.inputs["Base Color"].default_value = (0.018, 0.023, 0.030, 1.0)
    floor_bsdf.inputs["Roughness"].default_value = 0.58
    bpy.ops.mesh.primitive_plane_add(size=36.0, location=(0.0, -1.0, -0.03))
    floor = bpy.context.object
    floor.name = "Preview_Floor"
    floor.data.materials.append(floor_material)

    bpy.ops.object.camera_add(location=(15.0, -21.0, 14.0))
    camera = bpy.context.object
    camera.data.type = "ORTHO"
    camera.data.ortho_scale = 24.0
    target = Vector((0.0, -1.0, 1.8))
    camera.rotation_euler = (target - camera.location).to_track_quat("-Z", "Y").to_euler()
    scene.camera = camera

    for name, location, energy, size, color in (
        ("Key", (-4.0, -7.0, 12.0), 3400.0, 8.0, (1.0, 0.92, 0.82)),
        ("Fill", (8.0, -2.0, 8.0), 2100.0, 7.0, (0.52, 0.74, 1.0)),
        ("Rim", (0.0, 9.0, 9.0), 2700.0, 6.0, (0.24, 0.78, 1.0)),
    ):
        light_data = bpy.data.lights.new(name, "AREA")
        light_data.energy = energy
        light_data.shape = "DISK"
        light_data.size = size
        light_data.color = color
        light = bpy.data.objects.new(name, light_data)
        light.location = location
        light.rotation_euler = (target - light.location).to_track_quat("-Z", "Y").to_euler()
        bpy.context.collection.objects.link(light)

    world = bpy.data.worlds.new("Preview_World")
    world.use_nodes = True
    background = world.node_tree.nodes["Background"]
    background.inputs["Color"].default_value = (0.090, 0.110, 0.135, 1.0)
    background.inputs["Strength"].default_value = 0.85
    scene.world = world

    scene.render.engine = "BLENDER_EEVEE_NEXT"
    scene.eevee.taa_render_samples = 64
    scene.render.resolution_x = 1500
    scene.render.resolution_y = 1000
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGB"
    scene.render.filepath = out
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.look = "AgX - Medium High Contrast"
    scene.view_settings.exposure = 0.9
    bpy.ops.render.render(write_still=True)
    print("PREVIEW_OK file=%s assets=%d" % (out, len(imported_groups)))


main()
