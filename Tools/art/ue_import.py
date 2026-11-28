"""world - S7.5 UE asset import (UE 5.8, headless python).

One command imports everything the Blender pipeline generated:

  1. /Game/Art/Materials/M_Master  (BaseColor / Accent / Metallic / Roughness /
     Emissive parameters) + MI_Body / MI_Dark / MI_Metal / MI_Accent instances.
  2. /Game/Art/Machines/SM_<Name>  from Art/Machines/*.fbx:
     LOD1 attached from the same FBX, authored UCX hulls verified (convex
     decomposition fallback if this UE build skips them), material slots
     replaced by the MI set above.
  3. /Game/Art/Icons/T_Icon_*      from Art/Icons/*.png as UI textures.

Run (see Tools/art/run_art_pipeline.ps1):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=Tools/art/ue_import.py -unattended -nosplash -nullrhi -stdout

Writes build/art/ue_import_summary.json and prints UE_IMPORT_OK / UE_IMPORT_FAIL.
"""

import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
ART_DIR = PROJECT_DIR + "/Art"
MACHINE_DEST = "/Game/Art/Machines"
ICON_DEST = "/Game/Art/Icons"
MAT_DEST = "/Game/Art/Materials"
SUMMARY_PATH = PROJECT_DIR + "/build/art/ue_import_summary.json"

MAT_SLOT_TO_INSTANCE = {
    "M_Body": "MI_Body",
    "M_Dark": "MI_Dark",
    "M_Metal": "MI_Metal",
    "M_Accent": "MI_Accent",
}

INSTANCE_PARAMS = {
    # name: (BaseColor linear RGBA, Accent RGBA, Metallic, Roughness, Emissive strength)
    # Metallic stays low on purpose: the scene has no reflection capture yet, so a
    # metallic=1 material renders black (S7.5 finding R-S7.5-2).
    "MI_Body": ((0.82, 0.84, 0.87, 1.0), (0.05, 0.85, 1.0, 1.0), 0.0, 0.42, 0.0),
    "MI_Dark": ((0.075, 0.085, 0.095, 1.0), (0.05, 0.85, 1.0, 1.0), 0.10, 0.60, 0.0),
    "MI_Metal": ((0.46, 0.48, 0.51, 1.0), (0.05, 0.85, 1.0, 1.0), 0.25, 0.38, 0.0),
    "MI_Accent": ((0.02, 0.42, 0.62, 1.0), (0.05, 0.85, 1.0, 1.0), 0.0, 0.30, 6.0),
}

REPORT = {"materials": {}, "machines": [], "icons": {"count": 0, "failed": []}, "errors": []}


def log(message):
    print("S75 " + message)


def fail(message):
    REPORT["errors"].append(message)
    log("ERROR " + message)


def asset_tools():
    return unreal.AssetToolsHelpers.get_asset_tools()


def material_library():
    return unreal.MaterialEditingLibrary


def mesh_subsystem():
    # Commandlet context has no editor subsystem instance; the class instance works
    # even though UE 5.2+ marks it deprecated for editor sessions.
    return unreal.StaticMeshEditorSubsystem()


def save_asset(asset):
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(asset)
    except Exception as exc:  # noqa: BLE001 - report, keep importing
        fail("save failed %s: %r" % (asset.get_name(), exc))


# ---------------------------------------------------------------------------
# 1. Materials
# ---------------------------------------------------------------------------
def create_master_material():
    path = MAT_DEST + "/M_Master"
    existing = unreal.load_asset(path)
    if existing is not None:
        log("M_Master exists, reusing")
        return existing

    factory = unreal.MaterialFactoryNew()
    material = asset_tools().create_asset("M_Master", MAT_DEST, unreal.Material, factory)
    if material is None:
        raise RuntimeError("could not create M_Master")

    lib = material_library()
    base = lib.create_material_expression(material, unreal.MaterialExpressionVectorParameter, -520, 240)
    base.set_editor_property("parameter_name", "BaseColor")
    base.set_editor_property("default_value", unreal.LinearColor(0.72, 0.74, 0.77, 1.0))

    accent = lib.create_material_expression(material, unreal.MaterialExpressionVectorParameter, -520, 60)
    accent.set_editor_property("parameter_name", "Accent")
    accent.set_editor_property("default_value", unreal.LinearColor(0.05, 0.85, 1.0, 1.0))

    emissive = lib.create_material_expression(material, unreal.MaterialExpressionScalarParameter, -520, -120)
    emissive.set_editor_property("parameter_name", "Emissive")
    emissive.set_editor_property("default_value", 0.0)

    metallic = lib.create_material_expression(material, unreal.MaterialExpressionScalarParameter, -520, -260)
    metallic.set_editor_property("parameter_name", "Metallic")
    metallic.set_editor_property("default_value", 0.0)

    roughness = lib.create_material_expression(material, unreal.MaterialExpressionScalarParameter, -520, -400)
    roughness.set_editor_property("parameter_name", "Roughness")
    roughness.set_editor_property("default_value", 0.45)

    multiply = lib.create_material_expression(material, unreal.MaterialExpressionMultiply, -260, 0)
    lib.connect_material_expressions(accent, "", multiply, "A")
    lib.connect_material_expressions(emissive, "", multiply, "B")

    lib.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    lib.connect_material_property(multiply, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    lib.connect_material_property(metallic, "", unreal.MaterialProperty.MP_METALLIC)
    lib.connect_material_property(roughness, "", unreal.MaterialProperty.MP_ROUGHNESS)
    lib.layout_material_expressions(material)
    lib.recompile_material(material)
    save_asset(material)
    log("M_Master created (params BaseColor/Accent/Emissive/Metallic/Roughness)")
    return material


def create_instances(master):
    lib = material_library()
    instances = {}
    for name, (base, accent, metallic, roughness, emissive) in INSTANCE_PARAMS.items():
        path = MAT_DEST + "/" + name
        instance = unreal.load_asset(path)
        if instance is None:
            factory = unreal.MaterialInstanceConstantFactoryNew()
            instance = asset_tools().create_asset(name, MAT_DEST, unreal.MaterialInstanceConstant, factory)
        instance.set_editor_property("parent", master)
        lib.set_material_instance_vector_parameter_value(instance, "BaseColor",
                                                        unreal.LinearColor(*base))
        lib.set_material_instance_vector_parameter_value(instance, "Accent", unreal.LinearColor(*accent))
        lib.set_material_instance_scalar_parameter_value(instance, "Metallic", metallic)
        lib.set_material_instance_scalar_parameter_value(instance, "Roughness", roughness)
        lib.set_material_instance_scalar_parameter_value(instance, "Emissive", emissive)
        save_asset(instance)
        instances[name] = instance
    REPORT["materials"] = {name: inst.get_path_name() for name, inst in instances.items()}
    log("material instances ready: %s" % ", ".join(sorted(instances)))
    return instances


def assign_materials(mesh, instances):
    """Replace imported slots by the MI whose name matches the Blender material."""
    slots = mesh.get_editor_property("static_materials")
    assigned = []
    for index, entry in enumerate(slots):
        slot_name = str(entry.get_editor_property("material_slot_name"))
        target = MAT_SLOT_TO_INSTANCE.get(slot_name)
        if target and target in instances:
            mesh.set_material(index, instances[target])
            assigned.append(slot_name + "->" + target)
        else:
            assigned.append(slot_name + "->(kept)")
    return assigned


# ---------------------------------------------------------------------------
# 2. Static meshes
# ---------------------------------------------------------------------------
def collision_elements(mesh):
    """UE 5.8: GetSimpleCollisionCount() ignores convex hulls, so read the BodySetup.

    Returns (total, breakdown-string). Authored UCX hulls arrive as convex elements.
    """
    body = mesh.get_editor_property("body_setup")
    if body is None:
        return 0, "no-body-setup"
    geometry = body.get_editor_property("agg_geom")
    boxes = len(geometry.get_editor_property("box_elems"))
    convex = len(geometry.get_editor_property("convex_elems"))
    spheres = len(geometry.get_editor_property("sphere_elems"))
    capsules = len(geometry.get_editor_property("sphyl_elems"))
    return boxes + convex + spheres + capsules, "box=%d convex=%d sphere=%d capsule=%d" % (
        boxes, convex, spheres, capsules)


def import_machine(record, instances):
    asset_name = record["asset"]
    fbx = ART_DIR + "/Machines/" + asset_name + ".fbx"
    if not os.path.exists(fbx.replace("/", "\\")):
        fail("missing FBX " + fbx)
        return None

    task = unreal.AssetImportTask()
    task.filename = fbx
    task.destination_path = MACHINE_DEST
    task.destination_name = asset_name
    task.automated = True
    task.replace_existing = True
    task.save = False

    options = unreal.FbxImportUI()
    options.import_mesh = True
    options.import_as_skeletal = False
    options.import_materials = False
    options.import_textures = False
    options.import_animations = False
    options.static_mesh_import_data.import_mesh_lods = True
    options.static_mesh_import_data.one_convex_hull_per_ucx = True
    options.static_mesh_import_data.combine_meshes = False
    options.static_mesh_import_data.convert_scene_unit = True
    options.static_mesh_import_data.generate_lightmap_u_vs = False
    options.static_mesh_import_data.auto_generate_collision = False
    options.static_mesh_import_data.build_nanite = False
    task.options = options

    asset_tools().import_asset_tasks([task])
    mesh = unreal.load_asset(MACHINE_DEST + "/" + asset_name)
    if mesh is None:
        fail("import produced no asset for " + asset_name)
        return None

    sub = mesh_subsystem()
    # UE 5.8 Interchange folds "LOD1_<Name>" into the parent mesh (2 LODs on import).
    # If this build leaves it as a sibling asset instead, attach it explicitly.
    if sub.get_lod_count(mesh) < 2:
        attached = False
        for candidate in ("LOD1_" + asset_name, asset_name + "_LOD1"):
            lod_asset = unreal.load_asset(MACHINE_DEST + "/" + candidate)
            if lod_asset is None:
                continue
            try:
                attached = sub.set_lod_from_static_mesh(mesh, 1, lod_asset, 0, True)
            except Exception as exc:  # noqa: BLE001
                fail("set_lod_from_static_mesh %s: %r" % (asset_name, exc))
            if attached:
                unreal.EditorAssetLibrary.delete_asset(MACHINE_DEST + "/" + candidate)
                break
        if not attached:
            fail("LOD1 not attached for " + asset_name)

    authored_hulls = int(record["collision"]["hulls"])
    collisions, collision_detail = collision_elements(mesh)
    collision_source = "UCX"
    if collisions == 0:
        for hull_precision in (0.0, 0.5):
            try:
                sub.set_convex_decomposition_collisions(mesh, authored_hulls, 16, hull_precision)
                collisions, collision_detail = collision_elements(mesh)
                collision_source = "convex-decomposition"
                if collisions:
                    break
            except Exception as exc:  # noqa: BLE001
                fail("collision fallback %s: %r" % (asset_name, exc))

    slots = assign_materials(mesh, instances)
    save_asset(mesh)

    bounds = mesh.get_bounding_box()
    result = {
        "asset": asset_name,
        "key": record["key"],
        "lods": sub.get_lod_count(mesh),
        "collisions": collisions,
        "collisionDetail": collision_detail,
        "collisionSource": collision_source,
        "materials": slots,
        "boundsCm": [round(getattr(bounds.max, axis) - getattr(bounds.min, axis), 1) for axis in "xyz"],
        "tris": int(mesh.get_num_triangles(0)) if hasattr(mesh, "get_num_triangles") else None,
    }
    log("mesh %s lods=%d collisions=%d(%s,%s) materials=%s size=%s" % (
        asset_name, result["lods"], result["collisions"], result["collisionSource"],
        collision_detail, ",".join(slots), result["boundsCm"]))
    if result["lods"] < 2:
        fail("expected 2 LODs on " + asset_name)
    if result["collisions"] < 1:
        fail("expected collision on " + asset_name)
    return result


# ---------------------------------------------------------------------------
# 3. Icons
# ---------------------------------------------------------------------------
def import_icon(entry):
    name = entry["name"]
    png = ART_DIR + "/Icons/" + name + ".png"
    if not os.path.exists(png.replace("/", "\\")):
        REPORT["icons"]["failed"].append(name + ":missing")
        return False
    task = unreal.AssetImportTask()
    task.filename = png
    task.destination_path = ICON_DEST
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.save = False
    asset_tools().import_asset_tasks([task])
    texture = unreal.load_asset(ICON_DEST + "/" + name)
    if texture is None:
        REPORT["icons"]["failed"].append(name + ":no-asset")
        return False
    try:
        texture.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_UI)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_EDITOR_ICON)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        texture.set_editor_property("srgb", True)
    except Exception as exc:  # noqa: BLE001
        fail("texture settings %s: %r" % (name, exc))
    save_asset(texture)
    return True


# ---------------------------------------------------------------------------
def main():
    log("project=%s" % PROJECT_DIR)
    for folder in (MACHINE_DEST, ICON_DEST, MAT_DEST):
        if not unreal.EditorAssetLibrary.does_directory_exist(folder):
            unreal.EditorAssetLibrary.make_directory(folder)

    with open(ART_DIR + "/manifest.json", "r", encoding="utf-8") as handle:
        machine_manifest = json.load(handle)
    with open(ART_DIR + "/icons.json", "r", encoding="utf-8") as handle:
        icon_manifest = json.load(handle)

    ok = True
    # Stale LOD helper assets from an older naming scheme would shadow the new import.
    for asset_path in list(unreal.EditorAssetLibrary.list_assets(MACHINE_DEST) or []):
        short = asset_path.rsplit("/", 1)[-1].split(".")[0]
        if short.endswith("_LOD1") or short.startswith("LOD1_"):
            unreal.EditorAssetLibrary.delete_asset(asset_path)
            log("removed stale LOD asset " + asset_path)

    try:
        master = create_master_material()
        instances = create_instances(master)
    except Exception:  # noqa: BLE001
        fail("materials failed\n" + traceback.format_exc())
        master, instances = None, {}

    for record in machine_manifest["machines"]:
        try:
            result = import_machine(record, instances)
            if result:
                REPORT["machines"].append(result)
            else:
                ok = False
        except Exception:  # noqa: BLE001
            ok = False
            fail("machine %s crashed\n%s" % (record["asset"], traceback.format_exc()))

    icons = icon_manifest["icons"]
    imported = 0
    for entry in icons:
        try:
            if import_icon(entry):
                imported += 1
        except Exception:  # noqa: BLE001
            REPORT["icons"]["failed"].append(entry["name"] + ":crash " + traceback.format_exc())
    REPORT["icons"]["count"] = imported

    expected_machines = len(machine_manifest["machines"])
    expected_icons = len(icons)
    ok = ok and len(REPORT["machines"]) == expected_machines
    ok = ok and imported == expected_icons and not REPORT["icons"]["failed"]
    ok = ok and not REPORT["errors"]
    REPORT["expected"] = {"machines": expected_machines, "icons": expected_icons}
    REPORT["ok"] = ok

    os.makedirs(os.path.dirname(SUMMARY_PATH), exist_ok=True)
    with open(SUMMARY_PATH, "w", encoding="utf-8") as handle:
        json.dump(REPORT, handle, indent=2, ensure_ascii=False)

    if ok:
        log("UE_IMPORT_OK machines=%d icons=%d materials=%d" % (
            len(REPORT["machines"]), imported, len(REPORT["materials"])))
    else:
        log("UE_IMPORT_FAIL machines=%d/%d icons=%d/%d errors=%d" % (
            len(REPORT["machines"]), expected_machines, imported, expected_icons,
            len(REPORT["errors"])))
    unreal.SystemLibrary.quit_editor()


main()
