"""world - S7.5 icon generator (Blender 4.5 LTS, EEVEE Next, headless).

Renders the 100 icon set (256x256 PNG, transparent background):

  23 item props (ore / ingot / plate / part / component / fuel / fluid / research)
  17 building items  (machine model, item framing)
  17 machine icons   (machine framing, real-world scale)
  43 machine variants: belt/inserter/turret 4 directions, miner 5 ore accents,
     9 powered machines x on/off

Style: same kit/materials as gen_machines.py; flat white-grey + cyan accent,
low key-to-fill ratio, no textures. Every icon is reproducible from this script.

Usage:
  blender.exe -b -P Tools/art/blender/gen_icons.py -- --out Art/Icons --manifest Art/icons.json
"""

import argparse
import json
import math
import os
import sys

import bpy
from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import artkit  # noqa: E402

SAMPLES = 24
RESOLUTION = 256
# Machine icons keep real-world scale relationships (a 3x3 plant is bigger than a
# 1x1 pole); item props are normalised to a common size.
MACHINE_ORTHO = 3.60
ITEM_ORTHO = 1.42

ORE_ACCENTS = {
    "iron": ((0.42, 0.30, 0.24, 1.0), (0.95, 0.62, 0.35, 1.0)),
    "copper": ((0.30, 0.14, 0.08, 1.0), (1.0, 0.45, 0.18, 1.0)),
    "coal": ((0.10, 0.10, 0.11, 1.0), (0.35, 0.35, 0.38, 1.0)),
    "stone": ((0.28, 0.29, 0.28, 1.0), (0.70, 0.72, 0.68, 1.0)),
    "rare": ((0.24, 0.10, 0.36, 1.0), (0.70, 0.40, 1.0, 1.0)),
}


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    parser = argparse.ArgumentParser(description="world S7.5 icon generator")
    parser.add_argument("--out", required=True)
    parser.add_argument("--manifest", required=True)
    parser.add_argument("--only", default="", help="comma separated icon name subset (debug)")
    parser.add_argument("--samples", type=int, default=SAMPLES)
    return parser.parse_args(argv)


# ---------------------------------------------------------------------------
# Scene: camera + 3 point light rig, EEVEE, transparent background.
# ---------------------------------------------------------------------------
def setup_scene(samples):
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE_NEXT"
    scene.eevee.taa_render_samples = samples
    scene.render.resolution_x = RESOLUTION
    scene.render.resolution_y = RESOLUTION
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = True
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGBA"
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.look = "None"

    world = bpy.data.worlds.new("S75_World")
    world.use_nodes = True
    background = world.node_tree.nodes["Background"]
    background.inputs["Color"].default_value = (0.30, 0.34, 0.38, 1.0)
    background.inputs["Strength"].default_value = 1.0
    scene.world = world

    camera_data = bpy.data.cameras.new("S75_Cam")
    camera_data.type = "ORTHO"
    camera = bpy.data.objects.new("S75_Cam", camera_data)
    bpy.context.collection.objects.link(camera)
    scene.camera = camera

    lights = []
    for name, location, energy, size, color in (
        ("S75_Key", (3.2, -4.2, 5.0), 160.0, 3.0, (1.0, 0.97, 0.92)),
        ("S75_Fill", (-4.0, -2.6, 2.2), 55.0, 5.0, (0.72, 0.82, 1.0)),
        ("S75_Rim", (-1.4, 4.2, 3.6), 110.0, 3.0, (0.55, 0.85, 1.0)),
    ):
        light_data = bpy.data.lights.new(name, type="AREA")
        light_data.energy = energy
        light_data.size = size
        light_data.color = color
        light = bpy.data.objects.new(name, light_data)
        light.location = location
        direction = Vector((0.0, 0.0, 0.0)) - Vector(location)
        light.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
        bpy.context.collection.objects.link(light)
        lights.append(light)
    return scene, camera, lights


def world_bounds(objects):
    points = []
    for obj in objects:
        points.extend([obj.matrix_world @ Vector(corner) for corner in obj.bound_box])
    if not points:
        return Vector((0.0, 0.0, 0.0)), Vector((1.0, 1.0, 1.0))
    lo = Vector((min(p.x for p in points), min(p.y for p in points), min(p.z for p in points)))
    hi = Vector((max(p.x for p in points), max(p.y for p in points), max(p.z for p in points)))
    return lo, hi


def frame_camera(camera, objects, ortho_scale, direction, height_bias=0.0):
    lo, hi = world_bounds(objects)
    center = (lo + hi) * 0.5
    target = center + Vector((0.0, 0.0, height_bias))
    view_dir = Vector(direction).normalized()
    camera.data.ortho_scale = ortho_scale
    camera.location = target + view_dir * 12.0
    camera.rotation_euler = (target - camera.location).to_track_quat("-Z", "Y").to_euler()
    return center


def normalize_objects(objects, target=1.0):
    lo, hi = world_bounds(objects)
    size = hi - lo
    longest = max(size.x, size.y, size.z, 1e-4)
    scale = target / longest
    center = (lo + hi) * 0.5
    for obj in objects:
        obj.scale = (scale, scale, scale)
        obj.location = (-center.x * scale, -center.y * scale, -lo.z * scale)
    bpy.context.view_layer.update()


def rotate_objects(objects, yaw_degrees):
    if not yaw_degrees:
        return
    for obj in objects:
        obj.rotation_euler = (0.0, 0.0, math.radians(yaw_degrees))
    bpy.context.view_layer.update()


def set_accent(mode):
    """Recolour / dim the shared accent material for on/off/ore variants."""
    mat = artkit.material("M_Accent")
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    if mode in (None, "on"):
        base, emit, strength = (0.02, 0.42, 0.62, 1.0), (0.05, 0.85, 1.0, 1.0), 3.0
    elif mode == "off":
        base, emit, strength = (0.10, 0.12, 0.14, 1.0), (0.0, 0.0, 0.0, 1.0), 0.0
    else:
        base, emit = ORE_ACCENTS[mode]
        strength = 2.4
    bsdf.inputs["Base Color"].default_value = base
    if "Emission Color" in bsdf.inputs:
        bsdf.inputs["Emission Color"].default_value = emit
        bsdf.inputs["Emission Strength"].default_value = strength
    else:
        bsdf.inputs["Emission"].default_value = emit
        bsdf.inputs["Emission Strength"].default_value = strength
    return mat


def delete_objects(objects):
    for obj in objects:
        if obj and obj.name in bpy.data.objects:
            bpy.data.objects.remove(obj, do_unlink=True)


def render_icon(spec, scene, camera):
    """Build, frame and render one icon; returns the record for the manifest."""
    if spec.get("machine"):
        key = spec["source"]
        objects = [artkit.build_machine(key, lod=0)]
        rotate_objects(objects, spec.get("yaw", 0.0))
        if spec.get("accent"):
            set_accent(spec["accent"])
        lo, hi = world_bounds(objects)
        frame_camera(camera, objects, MACHINE_ORTHO, (1.05, -1.30, 0.82),
                     height_bias=-(hi.z - lo.z) * 0.06)
    else:
        objects = [artkit.build_item(spec["source"])]
        normalize_objects(objects, target=1.0)
        frame_camera(camera, objects, ITEM_ORTHO, (0.95, -1.25, 0.86))

    path = os.path.join(ICON_DIR, spec["name"] + ".png")
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)
    record = dict(spec)
    record["file"] = "Art/Icons/" + spec["name"] + ".png"
    record["bytes"] = os.path.getsize(path)
    record["tris"] = artkit.tri_count(objects[0])
    delete_objects(objects)
    set_accent(None)
    return record


ICON_DIR = ""


def main():
    global ICON_DIR
    args = parse_args()
    artkit.clear_scene()
    ICON_DIR = os.path.abspath(args.out)
    args.manifest = os.path.abspath(args.manifest)
    os.makedirs(ICON_DIR, exist_ok=True)

    scene, camera, lights = setup_scene(args.samples)
    specs = artkit.icon_specs()
    only = [s.strip() for s in args.only.split(",") if s.strip()]
    if only:
        specs = [s for s in specs if s["name"] in only]

    records = []
    for index, spec in enumerate(specs):
        record = render_icon(spec, scene, camera)
        records.append(record)
        print("GEN_ICON %03d/%03d %s kind=%s framing=%s tris=%d bytes=%d" % (
            index + 1, len(specs), spec["name"], spec["kind"], spec["framing"], record["tris"],
            record["bytes"]))

    manifest = {
        "generator": "Tools/art/blender/gen_icons.py",
        "blender": bpy.app.version_string,
        "engine": "BLENDER_EEVEE_NEXT",
        "samples": args.samples,
        "resolution": [RESOLUTION, RESOLUTION],
        "format": "PNG RGBA (transparent background)",
        "counts": {
            "total": len(records),
            "items": sum(1 for r in records if r["kind"] == "item"),
            "machines": sum(1 for r in records if r["kind"] == "machine"),
            "variants": sum(1 for r in records if r.get("yaw") or r.get("accent")),
        },
        "icons": records,
    }
    with open(args.manifest, "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, ensure_ascii=False)
    print("GEN_ICONS_OK total=%d items=%d machines=%d variants=%d dir=%s manifest=%s" % (
        manifest["counts"]["total"], manifest["counts"]["items"], manifest["counts"]["machines"],
        manifest["counts"]["variants"], ICON_DIR, args.manifest))


main()
