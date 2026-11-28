"""Bake the shared 2K PBR trim sheet and detail atlas.

Two texture sets are produced:

  T_TrimSheet_*   machines and hard-surface architecture
  T_DetailAtlas_* resource nodes, biome props and enemy blockouts

Each set contains BaseColor, Normal, Roughness, Metallic, AO and Emissive PNGs.
The maps are baked in Blender/Cycles from procedural material node graphs. The
normal map is a tangent-space normal bake; BaseColor uses a color-only diffuse
bake; scalar/utility channels use material-driven Emission bakes.

Usage:
  blender.exe -b -P Tools/art/blender/gen_textures.py -- --out ArtStaging/Textures
"""

import argparse
import hashlib
import json
import math
import os
import sys
import time

import bpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import artkit  # noqa: E402


RESOLUTION = 2048
MAP_NAMES = ("BaseColor", "Normal", "Roughness", "Metallic", "AO", "Emissive")


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    parser = argparse.ArgumentParser(description="bake world shared PBR atlases")
    parser.add_argument("--out", required=True)
    parser.add_argument("--manifest", default="")
    parser.add_argument("--size", type=int, default=RESOLUTION)
    parser.add_argument("--samples", type=int, default=4)
    return parser.parse_args(argv)


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def make_target_plane(size_m=2.0):
    mesh = bpy.data.meshes.new("PBR_Atlas_TargetMesh")
    half = size_m * 0.5
    mesh.from_pydata(
        [(-half, -half, 0.0), (half, -half, 0.0), (half, half, 0.0), (-half, half, 0.0)],
        [],
        [(0, 1, 2, 3)],
    )
    mesh.update()
    obj = bpy.data.objects.new("PBR_Atlas_Target", mesh)
    bpy.context.collection.objects.link(obj)
    uv = mesh.uv_layers.new(name="UV0_Atlas")
    for loop, point in zip(mesh.loops, ((0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0))):
        uv.data[loop.index].uv = point
    return obj


def _node(nodes, kind, location, name=None):
    node = nodes.new(kind)
    node.location = location
    if name:
        node.name = node.label = name
    return node


def _mix(nodes, links, location, blend_type="MULTIPLY", fac=1.0):
    node = _node(nodes, "ShaderNodeMixRGB", location)
    node.blend_type = blend_type
    node.inputs["Fac"].default_value = fac
    return node


def _ramp(node, stops):
    ramp = node.color_ramp
    while len(ramp.elements) > 2:
        ramp.elements.remove(ramp.elements[-1])
    ramp.elements[0].position = stops[0][0]
    ramp.elements[0].color = stops[0][1]
    ramp.elements[1].position = stops[-1][0]
    ramp.elements[1].color = stops[-1][1]
    for position, color in stops[1:-1]:
        element = ramp.elements.new(position)
        element.color = color
    return node


def _common_pattern(mat, atlas):
    """Build the material pattern and return named output sockets."""
    nodes = mat.node_tree.nodes
    links = mat.node_tree.links
    nodes.clear()

    coord = _node(nodes, "ShaderNodeTexCoord", (-1100, 0), "UV Coordinates")
    brick = _node(nodes, "ShaderNodeTexBrick", (-850, 240), "Trim Tiles")
    brick.offset = 0.5 if atlas == "trim" else 0.25
    brick.offset_frequency = 2
    brick.squash = 1.0
    brick.squash_frequency = 2
    brick.inputs["Scale"].default_value = 7.0 if atlas == "trim" else 10.0
    brick.inputs["Mortar Size"].default_value = 0.018 if atlas == "trim" else 0.012
    brick.inputs["Mortar Smooth"].default_value = 0.12
    brick.inputs["Brick Width"].default_value = 0.52
    brick.inputs["Row Height"].default_value = 0.28
    if atlas == "trim":
        brick.inputs["Color1"].default_value = (0.24, 0.29, 0.34, 1.0)
        brick.inputs["Color2"].default_value = (0.40, 0.43, 0.47, 1.0)
    else:
        brick.inputs["Color1"].default_value = (0.16, 0.15, 0.13, 1.0)
        brick.inputs["Color2"].default_value = (0.29, 0.22, 0.15, 1.0)
    brick.inputs["Mortar"].default_value = (0.018, 0.022, 0.026, 1.0)
    links.new(coord.outputs["UV"], brick.inputs["Vector"])

    noise = _node(nodes, "ShaderNodeTexNoise", (-850, -40), "Wear Noise")
    noise.inputs["Scale"].default_value = 72.0 if atlas == "trim" else 34.0
    noise.inputs["Detail"].default_value = 4.0
    noise.inputs["Roughness"].default_value = 0.68
    noise.inputs["Distortion"].default_value = 0.12
    links.new(coord.outputs["UV"], noise.inputs["Vector"])

    wear_ramp = _ramp(_node(nodes, "ShaderNodeValToRGB", (-620, -40), "Wear Bands"), [
        (0.28, (0.32, 0.32, 0.32, 1.0)),
        (0.52, (0.72, 0.72, 0.72, 1.0)),
        (0.76, (1.0, 1.0, 1.0, 1.0)),
    ])
    links.new(noise.outputs["Fac"], wear_ramp.inputs["Fac"])

    base_mix = _mix(nodes, links, (-360, 240), "MULTIPLY", 0.42)
    links.new(brick.outputs["Color"], base_mix.inputs[1])
    links.new(wear_ramp.outputs["Color"], base_mix.inputs[2])

    wave = _node(nodes, "ShaderNodeTexWave", (-850, -320), "Panel Stripe")
    wave.wave_type = "BANDS"
    wave.bands_direction = "DIAGONAL"
    wave.inputs["Scale"].default_value = 6.0 if atlas == "trim" else 4.0
    wave.inputs["Distortion"].default_value = 5.5
    wave.inputs["Detail"].default_value = 2.0
    wave.inputs["Detail Scale"].default_value = 1.0
    wave.inputs["Detail Roughness"].default_value = 0.35
    links.new(coord.outputs["UV"], wave.inputs["Vector"])

    stripe_ramp = _ramp(_node(nodes, "ShaderNodeValToRGB", (-620, -320), "Stripe Mask"), [
        (0.78, (0.0, 0.0, 0.0, 1.0)),
        (0.84, (1.0, 1.0, 1.0, 1.0)),
        (0.91, (0.0, 0.0, 0.0, 1.0)),
    ])
    links.new(wave.outputs["Fac"], stripe_ramp.inputs["Fac"])

    accent = (0.02, 0.52, 0.78, 1.0) if atlas == "trim" else (0.75, 0.30, 0.08, 1.0)
    accent_mix = _mix(nodes, links, (-100, 200), "SCREEN", 0.52)
    accent_mix.inputs[2].default_value = accent
    links.new(base_mix.outputs["Color"], accent_mix.inputs[1])
    links.new(stripe_ramp.outputs["Color"], accent_mix.inputs["Fac"])

    seam_noise = _mix(nodes, links, (-100, 0), "MULTIPLY", 0.16)
    seam_noise.inputs[2].default_value = (0.54, 0.54, 0.54, 1.0)
    links.new(brick.outputs["Color"], seam_noise.inputs[1])
    links.new(noise.outputs["Fac"], seam_noise.inputs["Fac"])

    base_final = _mix(nodes, links, (160, 160), "MULTIPLY", 0.66)
    links.new(accent_mix.outputs["Color"], base_final.inputs[1])
    links.new(seam_noise.outputs["Color"], base_final.inputs[2])

    rough_ramp = _ramp(_node(nodes, "ShaderNodeValToRGB", (-360, -640), "Roughness Values"), [
        (0.0, (0.24, 0.24, 0.24, 1.0)),
        (0.45, (0.38, 0.38, 0.38, 1.0)),
        (0.82, (0.72, 0.72, 0.72, 1.0)),
        (1.0, (0.88, 0.88, 0.88, 1.0)),
    ])
    rough_base = _mix(nodes, links, (-620, -640), "MULTIPLY", 0.42)
    links.new(brick.outputs["Fac"], rough_base.inputs[1])
    links.new(wear_ramp.outputs["Color"], rough_base.inputs[2])
    links.new(rough_base.outputs["Color"], rough_ramp.inputs["Fac"])

    metal_ramp = _ramp(_node(nodes, "ShaderNodeValToRGB", (-360, -900), "Metallic Values"), [
        (0.0, (0.12, 0.12, 0.12, 1.0)),
        (0.30, (0.38, 0.38, 0.38, 1.0)),
        (0.62, (0.88, 0.88, 0.88, 1.0)),
        (1.0, (0.96, 0.96, 0.96, 1.0)),
    ])
    metal_invert = _node(nodes, "ShaderNodeInvert", (-620, -900), "Non-Mortar")
    links.new(brick.outputs["Fac"], metal_invert.inputs["Color"])
    metal_add = _mix(nodes, links, (-360, -1080), "ADD", 0.22)
    links.new(metal_invert.outputs["Color"], metal_add.inputs[1])
    links.new(wear_ramp.outputs["Color"], metal_add.inputs[2])
    links.new(metal_add.outputs["Color"], metal_ramp.inputs["Fac"])

    ao_invert = _ramp(_node(nodes, "ShaderNodeValToRGB", (-360, -1320), "Cavity AO"), [
        (0.0, (0.32, 0.32, 0.32, 1.0)),
        (0.18, (0.55, 0.55, 0.55, 1.0)),
        (0.48, (0.88, 0.88, 0.88, 1.0)),
        (1.0, (1.0, 1.0, 1.0, 1.0)),
    ])
    ao_mix = _mix(nodes, links, (-620, -1320), "MULTIPLY", 0.48)
    links.new(metal_invert.outputs["Color"], ao_mix.inputs[1])
    links.new(wear_ramp.outputs["Color"], ao_mix.inputs[2])
    links.new(ao_mix.outputs["Color"], ao_invert.inputs["Fac"])

    emissive_ramp = _ramp(_node(nodes, "ShaderNodeValToRGB", (-360, -1560), "Emissive Stripe"), [
        (0.86, (0.0, 0.0, 0.0, 1.0)),
        (0.89, (0.0, 0.72, 1.0, 1.0)),
        (0.94, (0.0, 0.14, 0.22, 1.0)),
        (0.96, (0.0, 0.0, 0.0, 1.0)),
    ])
    links.new(wave.outputs["Fac"], emissive_ramp.inputs["Fac"])

    bump_mix = _mix(nodes, links, (-620, -1800), "MIX", 0.55)
    links.new(brick.outputs["Fac"], bump_mix.inputs[1])
    links.new(wear_ramp.outputs["Color"], bump_mix.inputs[2])
    bump = _node(nodes, "ShaderNodeBump", (-360, -1800), "Surface Relief")
    bump.inputs["Strength"].default_value = 0.55
    bump.inputs["Distance"].default_value = 0.035
    links.new(bump_mix.outputs["Color"], bump.inputs["Height"])

    return {
        "base": base_final.outputs["Color"],
        "roughness": rough_ramp.outputs["Color"],
        "metallic": metal_ramp.outputs["Color"],
        "ao": ao_invert.outputs["Color"],
        "emissive": emissive_ramp.outputs["Color"],
        "normal": bump.outputs["Normal"],
    }


def build_channel_material(atlas, channel, target_image):
    mat = bpy.data.materials.new("_BAKE_%s_%s" % (atlas, channel))
    mat.use_nodes = True
    outputs = _common_pattern(mat, atlas)
    nodes = mat.node_tree.nodes
    links = mat.node_tree.links
    output = _node(nodes, "ShaderNodeOutputMaterial", (560, 0), "Output")
    if channel == "Normal":
        bsdf = _node(nodes, "ShaderNodeBsdfPrincipled", (320, 0), "Normal Surface")
        bsdf.inputs["Roughness"].default_value = 0.5
        links.new(outputs["normal"], bsdf.inputs["Normal"])
        links.new(bsdf.outputs["BSDF"], output.inputs["Surface"])
    elif channel == "BaseColor":
        bsdf = _node(nodes, "ShaderNodeBsdfPrincipled", (320, 0), "Base Surface")
        links.new(outputs["base"], bsdf.inputs["Base Color"])
        bsdf.inputs["Roughness"].default_value = 0.5
        links.new(bsdf.outputs["BSDF"], output.inputs["Surface"])
    else:
        emission = _node(nodes, "ShaderNodeEmission", (320, 0), "Bake Emission")
        links.new(outputs["roughness" if channel == "Roughness" else
                           "metallic" if channel == "Metallic" else
                           "ao" if channel == "AO" else "emissive"],
                  emission.inputs["Color"])
        emission.inputs["Strength"].default_value = 1.0
        links.new(emission.outputs["Emission"], output.inputs["Surface"])

    image_node = _node(nodes, "ShaderNodeTexImage", (560, 280), "BAKE_TARGET")
    image_node.image = target_image
    image_node.select = True
    nodes.active = image_node
    return mat


def make_image(name, size, non_color=False, clear=(0.0, 0.0, 0.0, 1.0)):
    image = bpy.data.images.new(name, width=size, height=size, alpha=False, float_buffer=False)
    image.generated_color = clear
    image.colorspace_settings.name = "Non-Color" if non_color else "sRGB"
    return image


def bake_channel(obj, atlas, channel, size, samples, out_dir):
    non_color = channel != "BaseColor" and channel != "Emissive"
    clear = (0.5, 0.5, 1.0, 1.0) if channel == "Normal" else (0.0, 0.0, 0.0, 1.0)
    image_name = "T_%s_%s" % ("TrimSheet" if atlas == "trim" else "DetailAtlas", channel)
    image = make_image(image_name, size, non_color=non_color, clear=clear)
    material = build_channel_material(atlas, channel, image)
    obj.data.materials.clear()
    obj.data.materials.append(material)
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj

    if channel == "BaseColor":
        bpy.ops.object.bake(type="DIFFUSE", pass_filter={"COLOR"}, use_clear=True, margin=12)
        bake_type = "DIFFUSE_COLOR"
    elif channel == "Normal":
        bpy.ops.object.bake(type="NORMAL", use_clear=True, margin=12)
        bake_type = "NORMAL_TANGENT"
    else:
        bpy.ops.object.bake(type="EMIT", use_clear=True, margin=12)
        bake_type = "EMIT_MATERIAL_CHANNEL"

    filename = image_name + ".png"
    filepath = os.path.join(out_dir, filename)
    image.filepath_raw = filepath
    image.file_format = "PNG"
    image.save()
    bpy.data.materials.remove(material, do_unlink=True)
    bpy.data.images.remove(image, do_unlink=True)
    return {
        "file": filename,
        "channel": channel,
        "atlas": atlas,
        "bakeType": bake_type,
        "resolution": [size, size],
        "colorspace": "Non-Color" if non_color else "sRGB",
        "bytes": os.path.getsize(filepath),
        "sha256": sha256_of(filepath),
    }


def main():
    args = parse_args()
    started = time.time()
    out_dir = os.path.abspath(args.out)
    manifest_path = os.path.abspath(args.manifest) if args.manifest else os.path.join(out_dir, "manifest.json")
    os.makedirs(out_dir, exist_ok=True)
    if args.size < 64 or args.size > 8192:
        raise ValueError("texture size must be between 64 and 8192")

    artkit.clear_scene()
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = max(1, args.samples)
    scene.cycles.use_denoising = False
    scene.render.bake.margin = 12
    scene.render.bake.use_clear = True
    scene.render.bake.use_selected_to_active = False
    scene.render.bake.use_pass_direct = False
    scene.render.bake.use_pass_indirect = False
    scene.render.bake.use_pass_color = True
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGB"
    scene.render.image_settings.color_depth = "8"

    target = make_target_plane()
    records = []
    for atlas in ("trim", "detail"):
        for channel in MAP_NAMES:
            record = bake_channel(target, atlas, channel, args.size, args.samples, out_dir)
            records.append(record)
            print(
                "BAKE_TEXTURE %-6s %-10s %4dx%-4d %8d bytes"
                % (atlas, channel, args.size, args.size, record["bytes"]),
                flush=True,
            )

    records.sort(key=lambda row: (row["atlas"], MAP_NAMES.index(row["channel"])))
    manifest = {
        "schemaVersion": 1,
        "generator": "Tools/art/blender/gen_textures.py",
        "blender": bpy.app.version_string,
        "engine": "CYCLES",
        "resolution": [args.size, args.size],
        "samples": args.samples,
        "format": "PNG RGB 8-bit",
        "atlases": {
            "trim": {
                "purpose": "machines and hard-surface architecture",
                "share": "one shared 2K trim sheet across the machine roster",
            },
            "detail": {
                "purpose": "resource nodes, biome props and enemy blockouts",
                "share": "one shared 2K detail atlas across the environment/character blockouts",
            },
        },
        "maps": [
            {
                "name": row["file"].rsplit(".", 1)[0],
                "file": "Textures/" + row["file"],
                "atlas": row["atlas"],
                "channel": row["channel"],
                "bakeType": row["bakeType"],
                "resolution": row["resolution"],
                "colorspace": row["colorspace"],
                "bytes": row["bytes"],
                "sha256": row["sha256"],
            }
            for row in records
        ],
        "totals": {
            "maps": len(records),
            "atlases": 2,
            "bytes": sum(row["bytes"] for row in records),
        },
        "elapsedSeconds": round(time.time() - started, 3),
    }
    with open(manifest_path, "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, ensure_ascii=False)
    print(
        "GEN_TEXTURES_OK maps=%d atlases=%d resolution=%dx%d bytes=%d seconds=%.2f manifest=%s"
        % (
            len(records),
            2,
            args.size,
            args.size,
            manifest["totals"]["bytes"],
            time.time() - started,
            manifest_path,
        ),
        flush=True,
    )


main()
