"""world - S18 protagonist import (UE 5.8, headless python).

Source: Kenney "Animated Characters Protagonists" (CC0 1.0), see
Art/Imported/Free/KenneyCharacters/License.txt and SOURCE.md.

Imports:
  Model/characterMedium.fbx -> /Game/Imported/Free/KenneyCharacters/SK_Kenney_Protagonist
  Animations/{idle,run,jump}.fbx -> AnimSequence assets bound to the same skeleton
  Skins/skaterMaleA.png -> texture + M_Kenney_Character (base color)

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=Tools/art/import_kenney_character.py -unattended -nosplash -nullrhi -stdout

Writes build/s18/import_summary.json and prints S18CHAR_OK / S18CHAR_FAIL.
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
SRC_DIR = PROJECT_DIR + "/Art/Imported/Free/KenneyCharacters"
DEST = "/Game/Imported/Free/KenneyCharacters"
ANIM_DEST = DEST + "/Animations"
TEX_DEST = DEST + "/Textures"
SUMMARY_PATH = PROJECT_DIR + "/build/s18/import_summary.json"

REPORT = {
    "source": "Kenney Animated Characters Protagonists (CC0 1.0)",
    "model": {},
    "animations": [],
    "texture": {},
    "material": "",
    "assets": [],
    "errors": [],
}


def log(message):
    print("S18CHAR " + message)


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


def unique_assets(path):
    return sorted(set(unreal.EditorAssetLibrary.list_assets(path, recursive=True, include_folder=False) or []))


def find_asset(path, cls):
    for asset_path in unique_assets(path):
        asset = unreal.load_asset(asset_path)
        if isinstance(asset, cls):
            return asset
    return None


def import_task(filename, destination_path, destination_name, options, save_after=True):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", filename)
    task.set_editor_property("destination_path", destination_path)
    task.set_editor_property("destination_name", destination_name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", save_after)
    if options is not None:
        task.set_editor_property("options", options)
    tools().import_asset_tasks([task])
    return task


def make_skeletal_options():
    options = unreal.FbxImportUI()
    options.set_editor_property("import_mesh", True)
    options.set_editor_property("import_as_skeletal", True)
    options.set_editor_property("import_animations", False)
    options.set_editor_property("import_materials", False)
    options.set_editor_property("import_textures", False)
    try:
        options.set_editor_property("mesh_type_to_import",
                                    unreal.FBXImportType.FBXIT_SKELETAL_MESH)
    except Exception as exc:  # noqa: BLE001
        fail("mesh_type_to_import: %r" % (exc,))
    data = options.get_editor_property("skeletal_mesh_import_data")
    for prop, value in (
        ("convert_scene_unit", True),
        ("import_morph_targets", False),
        ("update_skeleton_reference_pose", True),
        ("use_t0_as_ref_pose", True),
        ("preserve_smoothing_groups", True),
    ):
        try:
            data.set_editor_property(prop, value)
        except Exception:  # noqa: BLE001 - property may not exist in this build
            pass
    return options


def make_anim_options(skeleton):
    options = unreal.FbxImportUI()
    options.set_editor_property("import_mesh", False)
    options.set_editor_property("import_as_skeletal", True)
    options.set_editor_property("import_animations", True)
    options.set_editor_property("import_materials", False)
    options.set_editor_property("import_textures", False)
    try:
        options.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_ANIMATION)
    except Exception as exc:  # noqa: BLE001
        fail("anim mesh_type_to_import: %r" % (exc,))
    try:
        options.set_editor_property("skeleton", skeleton)
    except Exception as exc:  # noqa: BLE001
        fail("anim skeleton target: %r" % (exc,))
    data = options.get_editor_property("anim_sequence_import_data")
    for prop, value in (
        ("import_animations", True),
        ("bake_anim", True),
        ("use_default_sample_rate", True),
        ("snap_to_frame_grid", False),
        ("remove_redundant_keys", False),
    ):
        try:
            data.set_editor_property(prop, value)
        except Exception:  # noqa: BLE001
            pass
    return options


def main():
    log("project=%s" % PROJECT_DIR)
    log("FbxImportUI properties: %s" % ", ".join(
        sorted(p for p in dir(unreal.FbxImportUI()) if not p.startswith("_"))))
    for folder in (DEST, ANIM_DEST, TEX_DEST):
        if not unreal.EditorAssetLibrary.does_directory_exist(folder):
            unreal.EditorAssetLibrary.make_directory(folder)

    # Clean previous S18 import so re-runs are deterministic.
    for asset_path in unique_assets(DEST):
        unreal.EditorAssetLibrary.delete_asset(asset_path)

    model_fbx = SRC_DIR + "/Model/characterMedium.fbx"
    if not os.path.exists(model_fbx.replace("/", "\\")):
        raise RuntimeError("missing " + model_fbx)
    import_task(model_fbx, DEST, "SK_Kenney_Protagonist", make_skeletal_options())

    mesh = unreal.load_asset(DEST + "/SK_Kenney_Protagonist")
    if mesh is None:
        # Interchange may nest the asset: take the first SkeletalMesh anywhere below DEST.
        mesh = find_asset(DEST, unreal.SkeletalMesh)
    if mesh is None:
        raise RuntimeError("no SkeletalMesh imported")
    skeleton = mesh.get_editor_property("skeleton")
    if skeleton is None:
        skeleton = find_asset(DEST, unreal.Skeleton)
    if skeleton is None:
        raise RuntimeError("no Skeleton imported")
    log("mesh=%s skeleton=%s" % (mesh.get_path_name(), skeleton.get_path_name()))

    # Import animations against the character skeleton.
    for name in ("Idle", "Run", "Jump"):
        fbx = SRC_DIR + "/Animations/" + name.lower() + ".fbx"
        if not os.path.exists(fbx.replace("/", "\\")):
            fail("missing animation " + fbx)
            continue
        try:
            import_task(fbx, ANIM_DEST, name, make_anim_options(skeleton))
        except Exception as exc:  # noqa: BLE001
            fail("import animation %s: %r\n%s" % (name, exc, traceback.format_exc()))

    # Texture + material.
    # 用完整人形的 skaterMaleA（比 half-cyborg 的皮肤更适合当默认主角）。
    png = SRC_DIR + "/Skins/skaterMaleA.png"
    import_task(png, TEX_DEST, "T_Kenney_SkaterMaleA", None)
    texture = unreal.load_asset(TEX_DEST + "/T_Kenney_SkaterMaleA")
    if texture is None:
        fail("texture import produced no asset")
    else:
        try:
            texture.set_editor_property("srgb", True)
            texture.set_editor_property("compression_settings",
                                        unreal.TextureCompressionSettings.TC_DEFAULT)
        except Exception as exc:  # noqa: BLE001
            fail("texture settings: %r" % (exc,))
        save(texture)
        REPORT["texture"] = {"path": texture.get_path_name()}

    material_path = DEST + "/M_Kenney_Character"
    material = unreal.load_asset(material_path)
    if material is None:
        material = tools().create_asset("M_Kenney_Character", DEST, unreal.Material,
                                        unreal.MaterialFactoryNew())
    if material is None:
        fail("could not create M_Kenney_Character")
    else:
        try:
            # 骨骼网格必须显式打开 usage flag，否则 UE 用默认灰材质渲染。
            material.set_editor_property("used_with_skeletal_mesh", True)
        except Exception as exc:  # noqa: BLE001
            fail("skeletal usage flag: %r" % (exc,))
        lib = unreal.MaterialEditingLibrary
        for expression in lib.get_material_expressions(material):
            lib.delete_material_expression(material, expression)
        sample = lib.create_material_expression(material, unreal.MaterialExpressionTextureSample,
                                                -420, 0)
        if texture is not None:
            sample.set_editor_property("texture", texture)
        rough = lib.create_material_expression(material, unreal.MaterialExpressionConstant,
                                               -420, -220)
        rough.set_editor_property("r", 0.72)
        lib.connect_material_property(sample, "RGB", unreal.MaterialProperty.MP_BASE_COLOR)
        lib.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
        lib.layout_material_expressions(material)
        lib.recompile_material(material)
        save(material)
        REPORT["material"] = material.get_path_name()
        try:
            mesh.set_material(0, material)
            save(mesh)
        except Exception as exc:  # noqa: BLE001
            log("mesh.set_material skipped: %r" % (exc,))

    # Report triangle/bounds/animation data.
    def safe_int(value):
        try:
            return int(value)
        except Exception:  # noqa: BLE001
            return None

    tris = None
    try:
        tris = safe_int(mesh.get_num_triangles(0))
    except Exception:  # noqa: BLE001
        pass
    bounds = None
    for getter in ("get_bounding_box", "get_bounds"):
        try:
            box = getattr(mesh, getter)()
            bounds = {"size": [box.max.x - box.min.x, box.max.y - box.min.y,
                               box.max.z - box.min.z]}
            break
        except Exception:  # noqa: BLE001
            pass
    anims = []
    for asset_path in unique_assets(ANIM_DEST):
        anim = unreal.load_asset(asset_path)
        if isinstance(anim, unreal.AnimSequence):
            entry = {
                "path": anim.get_path_name(),
                "name": anim.get_name(),
                "length": anim.get_play_length(),
                "skeleton": anim.get_editor_property("skeleton").get_path_name()
                if anim.get_editor_property("skeleton") else None,
            }
            anims.append(entry)
    REPORT["model"] = {
        "path": mesh.get_path_name(),
        "skeleton": skeleton.get_path_name(),
        "triangles": tris,
        "bounds": bounds,
    }
    REPORT["animations"] = anims
    REPORT["assets"] = unique_assets(DEST)

    REPORT["ok"] = bool(mesh is not None and skeleton is not None and len(anims) >= 1
                        and not REPORT["errors"])
    os.makedirs(os.path.dirname(SUMMARY_PATH), exist_ok=True)
    with open(SUMMARY_PATH, "w", encoding="utf-8") as handle:
        json.dump(REPORT, handle, indent=2, ensure_ascii=False)

    log("mesh tris=%s bounds=%s anims=%s" % (tris, bounds, [a["name"] for a in anims]))
    log("assets=%s" % "\n  ".join(REPORT["assets"]))
    if REPORT["ok"]:
        log("S18CHAR_OK")
    else:
        log("S18CHAR_FAIL errors=%d" % len(REPORT["errors"]))
    unreal.SystemLibrary.quit_editor()


try:
    main()
except Exception:  # noqa: BLE001
    fail("fatal\n" + traceback.format_exc())
    REPORT["ok"] = False
    os.makedirs(os.path.dirname(SUMMARY_PATH), exist_ok=True)
    with open(SUMMARY_PATH, "w", encoding="utf-8") as handle:
        json.dump(REPORT, handle, indent=2, ensure_ascii=False)
    log("S18CHAR_FAIL " + traceback.format_exc())
    unreal.SystemLibrary.quit_editor()
