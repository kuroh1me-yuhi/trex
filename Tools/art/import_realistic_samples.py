"""world - S20.1 realistic resource sample import (UE 5.8 headless python).

Imports a SMALL sample of G:\\ResourceLibrary into /Game/Realistic:
  * 8 Poly Haven environment models (glTF 2k)
  * 3 Poly Haven props + 1 Quaternius modular-ruins GLB
  * 3 ambientCG PBR material sets (+1 emissive panel) with UE materials
  * 1 Poly Haven 8K dusk HDRI as TextureCube
  * 1 Quaternius animated humanoid (Idle/Walk/Run/...)

Writes Content/Realistic/s20_samples.txt (read by the C++ world.realistic command)
and build/s20/import_summary.json.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=Tools/art/import_realistic_samples.py -unattended -nullrhi -nosplash -stdout
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
SRC = "G:/ResourceLibrary"
DEST_ROOT = "/Game/Realistic"
ENV_DEST = DEST_ROOT + "/Env"
PROP_DEST = DEST_ROOT + "/Props"
MAT_DEST = DEST_ROOT + "/Materials"
TEX_DEST = MAT_DEST + "/Textures"
HDRI_DEST = DEST_ROOT + "/HDRI"
CHAR_DEST = DEST_ROOT + "/Character"
MANIFEST = PROJECT_DIR + "/Content/Realistic/s20_samples.txt"
SUMMARY = PROJECT_DIR + "/build/s20/import_summary.json"

ENV_MODELS = [
    ("island_tree_02", "env/ph_island_tree_02/island_tree_02_2k.gltf"),
    ("quiver_tree_01", "env/ph_quiver_tree_01/quiver_tree_01_2k.gltf"),
    ("boulder_01", "env/ph_boulder_01/boulder_01_2k.gltf"),
    ("rock_moss_set_01", "env/ph_rock_moss_set_01/rock_moss_set_01_2k.gltf"),
    ("dead_tree_trunk_02", "env/ph_dead_tree_trunk_02/dead_tree_trunk_02_2k.gltf"),
    ("modular_fort_01", "env/ph_modular_fort_01/modular_fort_01_2k.gltf"),
    ("grass_medium_01", "env/ph_grass_medium_01/grass_medium_01_2k.gltf"),
    ("fern_02", "env/ph_fern_02/fern_02_2k.gltf"),
]

PROP_MODELS = [
    ("barrel_03", "props/ph_barrel_03/barrel_03_2k.gltf"),
    ("wooden_crate_01", "props/ph_wooden_crate_01/wooden_crate_01_2k.gltf"),
    ("large_castle_door", "props/ph_large_castle_door/large_castle_door_2k.gltf"),
]

# name -> (source dir, metallic, roughness scale, emissive, glass)
MATERIALS = [
    ("Concrete049", "materials/acg_Concrete049_2K/Concrete049_2K-JPG", 0.0, 1.0, False, False),
    ("Metal064", "materials/acg_Metal064_2K/Metal064_2K-JPG", 1.0, 1.0, False, False),
    ("Facade001", "materials/acg_Facade001_2K/Facade001_2K-JPG", 0.6, 0.25, False, True),
    ("EmissivePanel", "materials/acg_Metal032_2K/Metal032_2K-JPG", 1.0, 0.6, True, False),
]

HDRI_SRC = "hdri/ph_kiara_9_dusk_8k/kiara_9_dusk_8k.hdr"
CHAR_SRC = "character/quaternius_character_animated/quaternius_character_animated.glb"

REPORT = {"models": [], "materials": [], "hdri": {}, "character": {}, "errors": []}


def log(message):
    print("S20.1 " + message)


def fail(message):
    REPORT["errors"].append(message)
    log("ERROR " + message)


def tools():
    return unreal.AssetToolsHelpers.get_asset_tools()


def save(asset):
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(asset)
    except Exception as exc:  # noqa: BLE001
        fail("save %s: %r" % (asset.get_name(), exc))


def ensure_dir(path):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        unreal.EditorAssetLibrary.make_directory(path)


def import_task(filename, destination_path, destination_name, options=None):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", filename)
    task.set_editor_property("destination_path", destination_path)
    task.set_editor_property("destination_name", destination_name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    if options is not None:
        task.set_editor_property("options", options)
    tools().import_asset_tasks([task])
    return task


def list_assets(path):
    return sorted(set(unreal.EditorAssetLibrary.list_assets(path, recursive=True, include_folder=False) or []))


def assets_of_type(path, cls):
    found = []
    for asset_path in list_assets(path):
        asset = unreal.load_asset(asset_path)
        if isinstance(asset, cls):
            found.append(asset)
    return found


def triangles(mesh):
    try:
        return int(mesh.get_num_triangles(0))
    except Exception:  # noqa: BLE001
        return 0


def bounds(mesh):
    try:
        box = mesh.get_bounding_box()
        return [box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z]
    except Exception:  # noqa: BLE001
        return None


def import_static_model(key, rel_path, dest):
    source = SRC + "/" + rel_path
    if not os.path.exists(source.replace("/", "\\")):
        fail("missing source " + source)
        return []
    import_task(source, dest, key)
    meshes = []
    for mesh in assets_of_type(dest, unreal.StaticMesh):
        if "_Physics" in mesh.get_name():
            continue
        meshes.append(mesh)
    meshes.sort(key=lambda m: (-triangles(m), m.get_name()))
    entry = {
        "key": key,
        "source": source,
        "dest": dest,
        "meshes": [
            {"name": m.get_name(), "path": m.get_path_name(), "triangles": triangles(m), "bounds": bounds(m)}
            for m in meshes
        ],
    }
    REPORT["models"].append(entry)
    log("model %s meshes=%d tris=%s" % (key, len(meshes), [m.get_name() for m in meshes]))
    return meshes


def make_texture(source, name, srgb, compression):
    task = import_task(source, TEX_DEST, name)
    texture = unreal.load_asset(TEX_DEST + "/" + name)
    if texture is None:
        fail("texture import failed: " + name)
        return None
    try:
        texture.set_editor_property("srgb", srgb)
        texture.set_editor_property("compression_settings", compression)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
    except Exception as exc:  # noqa: BLE001
        fail("texture settings %s: %r" % (name, exc))
    save(texture)
    log("texture %s srgb=%d comp=%s" % (name, 1 if srgb else 0, texture.get_editor_property("compression_settings")))
    return texture


def mel():
    return unreal.MaterialEditingLibrary


def add_expr(material, cls, x, y):
    return mel().create_material_expression(material, cls, x, y)


def make_material(name, set_name, color, normal, rough, metallic, emissive, glass):
    path = MAT_DEST + "/M_Realistic_" + name
    material = unreal.load_asset(path)
    if material is None:
        material = tools().create_asset("M_Realistic_" + name, MAT_DEST, unreal.Material, unreal.MaterialFactoryNew())
    if material is None:
        fail("could not create " + path)
        return None
    for expression in mel().get_material_expressions(material):
        mel().delete_material_expression(material, expression)

    base = add_expr(material, unreal.MaterialExpressionTextureSampleParameter2D, -700, 0)
    base.set_editor_property("parameter_name", "BaseColor")
    base.set_editor_property("texture", color)
    mel().connect_material_property(base, "RGB", unreal.MaterialProperty.MP_BASE_COLOR)

    if normal is not None:
        nrm = add_expr(material, unreal.MaterialExpressionTextureSampleParameter2D, -700, -260)
        nrm.set_editor_property("parameter_name", "Normal")
        nrm.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        nrm.set_editor_property("texture", normal)
        mel().connect_material_property(nrm, "RGB", unreal.MaterialProperty.MP_NORMAL)

    if rough is not None:
        rgh = add_expr(material, unreal.MaterialExpressionTextureSampleParameter2D, -700, 260)
        rgh.set_editor_property("parameter_name", "Roughness")
        rgh.set_editor_property("texture", rough)
        mel().connect_material_property(rgh, "R", unreal.MaterialProperty.MP_ROUGHNESS)
    else:
        rgh = add_expr(material, unreal.MaterialExpressionConstant, -700, 260)
        rgh.set_editor_property("r", 0.5)
        mel().connect_material_property(rgh, "", unreal.MaterialProperty.MP_ROUGHNESS)

    met = add_expr(material, unreal.MaterialExpressionConstant, -700, 420)
    met.set_editor_property("r", metallic)
    mel().connect_material_property(met, "", unreal.MaterialProperty.MP_METALLIC)

    if emissive:
        glow = add_expr(material, unreal.MaterialExpressionConstant3Vector, -700, 560)
        glow.set_editor_property("constant", unreal.LinearColor(0.55, 2.4, 3.0, 1.0))
        mel().connect_material_property(glow, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    else:
        dark = add_expr(material, unreal.MaterialExpressionConstant3Vector, -700, 560)
        dark.set_editor_property("constant", unreal.LinearColor(0.0, 0.0, 0.0, 1.0))
        mel().connect_material_property(dark, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    if glass:
        try:
            material.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
            material.set_editor_property("two_sided", True)
        except Exception as exc:  # noqa: BLE001
            fail("glass blend mode: %r" % (exc,))
        opacity = add_expr(material, unreal.MaterialExpressionConstant, -700, 700)
        opacity.set_editor_property("r", 0.42)
        mel().connect_material_property(opacity, "", unreal.MaterialProperty.MP_OPACITY)

    mel().layout_material_expressions(material)
    mel().recompile_material(material)
    save(material)
    log("material %s metallic=%.2f glass=%d emissive=%d" % (path, metallic, 1 if glass else 0, 1 if emissive else 0))
    REPORT["materials"].append({"name": name, "path": material.get_path_name(), "set": set_name})
    return material


def main():
    log("project=%s" % PROJECT_DIR)
    for folder in (ENV_DEST, PROP_DEST, MAT_DEST, TEX_DEST, HDRI_DEST, CHAR_DEST):
        ensure_dir(folder)
    # Re-runs must be deterministic: wipe /Game/Realistic first. Old animation
    # assets may fail to delete after their skeleton is gone; keep going either way.
    for asset_path in list_assets(DEST_ROOT):
        try:
            unreal.EditorAssetLibrary.delete_asset(asset_path)
        except Exception as exc:  # noqa: BLE001
            log("wipe skip %s: %r" % (asset_path, exc))

    env = {}
    for key, rel in ENV_MODELS:
        env[key] = import_static_model(key, rel, ENV_DEST + "/" + key)
    props = {}
    for key, rel in PROP_MODELS:
        props[key] = import_static_model(key, rel, PROP_DEST + "/" + key)

    # Materials: import PBR maps from the extracted ambientCG folders.
    for name, rel_dir, metallic, rough_scale, emissive, glass in MATERIALS:
        folder = SRC + "/" + rel_dir
        color_src = folder + "_Color.jpg"
        normal_src = folder + "_NormalGL.jpg"
        rough_src = folder + "_Roughness.jpg"
        if not os.path.exists(color_src.replace("/", "\\")):
            fail("missing material maps for " + name)
            continue
        color = make_texture(color_src, "T_%s_Color" % name, True, unreal.TextureCompressionSettings.TC_DEFAULT)
        normal = make_texture(normal_src, "T_%s_Normal" % name, False,
                              unreal.TextureCompressionSettings.TC_NORMALMAP) if os.path.exists(normal_src) else None
        rough = make_texture(rough_src, "T_%s_Rough" % name, False,
                             unreal.TextureCompressionSettings.TC_DEFAULT) if os.path.exists(rough_src) else None
        make_material(name, name, color, normal, rough, metallic, emissive, glass)

    # HDRI -> TextureCube (UE imports .hdr as TextureCube).
    hdri_path = ""
    hdri_source = SRC + "/" + HDRI_SRC
    if os.path.exists(hdri_source.replace("/", "\\")):
        import_task(hdri_source, HDRI_DEST, "T_HDRI_KiaraDusk_8K")
        cubes = assets_of_type(HDRI_DEST, unreal.TextureCube)
        if not cubes:
            fail("HDRI import produced no TextureCube")
        else:
            hdri_path = cubes[0].get_path_name()
            cube = cubes[0]
            try:
                cube.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_HDR)
            except Exception:  # noqa: BLE001 - cube HDR is already the default
                pass
            save(cube)
            log("hdri %s class=%s" % (hdri_path, type(cube).__name__))
            REPORT["hdri"] = {"path": hdri_path}
            # Sky dome material: unlit cube sample driven by the view reflection vector,
            # used by world.realistic to show the HDRI as a visible backdrop (not just lighting).
            sky = unreal.load_asset(HDRI_DEST + "/M_HDRI_Sky")
            if sky is None:
                sky = tools().create_asset("M_HDRI_Sky", HDRI_DEST, unreal.Material, unreal.MaterialFactoryNew())
            if sky is not None:
                for expression in mel().get_material_expressions(sky):
                    mel().delete_material_expression(sky, expression)
                cube_sample = add_expr(sky, unreal.MaterialExpressionTextureSampleParameterCube, -500, 0)
                cube_sample.set_editor_property("parameter_name", "HDRI")
                cube_sample.set_editor_property("texture", cube)
                refl = add_expr(sky, unreal.MaterialExpressionCameraVectorWS, -800, 0)
                flip = add_expr(sky, unreal.MaterialExpressionConstant3Vector, -800, 160)
                flip.set_editor_property("constant", unreal.LinearColor(1.0, 1.0, -1.0, 1.0))
                mul = add_expr(sky, unreal.MaterialExpressionMultiply, -620, 80)
                mel().connect_material_expressions(refl, "", mul, "A")
                mel().connect_material_expressions(flip, "", mul, "B")
                mel().connect_material_expressions(mul, "", cube_sample, "UVs")
                mel().connect_material_property(cube_sample, "RGB", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
                try:
                    sky.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
                    sky.set_editor_property("two_sided", True)
                except Exception as exc:  # noqa: BLE001
                    fail("sky material flags: %r" % (exc,))
                mel().layout_material_expressions(sky)
                mel().recompile_material(sky)
                save(sky)
                log("sky material %s" % sky.get_path_name())
    else:
        fail("missing HDRI " + hdri_source)

    # Animated character -> SkeletalMesh + AnimSequences.
    char_mesh = None
    walk_anim = None
    idle_anim = None
    if os.path.exists((SRC + "/" + CHAR_SRC).replace("/", "\\")):
        import_task(SRC + "/" + CHAR_SRC, CHAR_DEST, "quaternius_character")
        char_assets = list_assets(CHAR_DEST)
        # Drop duplicate "CharacterArmature|..." animation copies and the stray NurbsPath mesh.
        for asset_path in char_assets:
            asset = unreal.load_asset(asset_path)
            name = asset.get_name() if asset else ""
            if isinstance(asset, unreal.AnimSequence) and name.startswith("quaternius_characterCharacterArmature_"):
                unreal.EditorAssetLibrary.delete_asset(asset_path)
            elif isinstance(asset, unreal.StaticMesh) and "NurbsPath" in name:
                unreal.EditorAssetLibrary.delete_asset(asset_path)
        skels = assets_of_type(CHAR_DEST, unreal.SkeletalMesh)
        try:
            skels.sort(key=lambda m: -len(m.get_editor_property("materials")))
        except Exception:  # noqa: BLE001
            skels.sort(key=lambda m: m.get_name())
        log("character skeletal meshes=%s" % [s.get_name() for s in skels])
        if skels:
            char_mesh = skels[0]
        for anim in assets_of_type(CHAR_DEST, unreal.AnimSequence):
            if anim.get_name().endswith("Walk") and walk_anim is None:
                walk_anim = anim
            if anim.get_name().endswith("Idle") and idle_anim is None:
                idle_anim = anim
        if char_mesh is None:
            fail("character import produced no SkeletalMesh")
        if walk_anim is None:
            fail("character has no Walk animation")
        REPORT["character"] = {
            "mesh": char_mesh.get_path_name() if char_mesh else "",
            "animations": [a.get_name() for a in assets_of_type(CHAR_DEST, unreal.AnimSequence)],
            "walk": walk_anim.get_path_name() if walk_anim else "",
            "idle": idle_anim.get_path_name() if idle_anim else "",
        }
        log("character mesh=%s walk=%s" % (char_mesh.get_name() if char_mesh else "-",
                                           walk_anim.get_name() if walk_anim else "-"))
    else:
        fail("missing character " + SRC + "/" + CHAR_SRC)

    # Sample manifest consumed by world.realistic.
    lines = ["# S20.1 sample manifest (generated by Tools/art/import_realistic_samples.py)", "# kind|key|asset"]
    for key, rel in ENV_MODELS:
        for mesh in env.get(key, []):
            if "NurbsPath" in mesh.get_name():
                continue
            lines.append("ENV|%s|%s" % (key, mesh.get_path_name()))
    for key, _rel in PROP_MODELS:
        for mesh in props.get(key, []):
            if "NurbsPath" in mesh.get_name():
                continue
            lines.append("PROP|%s|%s" % (key, mesh.get_path_name()))
    for entry in REPORT["materials"]:
        lines.append("MAT|%s|%s|1" % (entry["name"], entry["path"]))
    if hdri_path:
        lines.append("HDRI|kiara_9_dusk|%s|1" % hdri_path)
    if char_mesh is not None:
        lines.append("CHAR|quaternius|%s|%s" % (char_mesh.get_path_name(),
                                                walk_anim.get_path_name() if walk_anim else ""))
    os.makedirs(os.path.dirname(MANIFEST), exist_ok=True)
    with open(MANIFEST, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")
    log("manifest %s (%d lines)" % (MANIFEST, len(lines)))

    REPORT["ok"] = len(REPORT["errors"]) == 0 and len(REPORT["models"]) == len(ENV_MODELS) + len(PROP_MODELS)
    os.makedirs(os.path.dirname(SUMMARY), exist_ok=True)
    with open(SUMMARY, "w", encoding="utf-8") as handle:
        json.dump(REPORT, handle, indent=2, ensure_ascii=False)
    if REPORT["ok"]:
        log("S20IMPORT_OK")
    else:
        log("S20IMPORT_FAIL errors=%d" % len(REPORT["errors"]))
    unreal.SystemLibrary.quit_editor()


try:
    main()
except Exception:  # noqa: BLE001
    fail("fatal\n" + traceback.format_exc())
    REPORT["ok"] = False
    os.makedirs(os.path.dirname(SUMMARY), exist_ok=True)
    with open(SUMMARY, "w", encoding="utf-8") as handle:
        json.dump(REPORT, handle, indent=2, ensure_ascii=False)
    log("S20IMPORT_FAIL " + traceback.format_exc())
    unreal.SystemLibrary.quit_editor()
