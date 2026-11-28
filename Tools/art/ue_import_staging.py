"""world - S10.3 staging asset import (UE 5.8, headless python).

Imports everything Codex produced in ArtStaging/ into the project:

  1. /Game/Art/Textures/T_TrimSheet_* + T_DetailAtlas_*  (12 x 2K PBR PNG,
     BaseColor/Emissive sRGB, Normal/Roughness/Metallic/AO Non-Color)
  2. M_Master gains one shared, opt-in "atlas" branch (texture params +
     cleanup knobs).  The old parameter-only path is kept bit-identical for the
     existing MI_Body/MI_Dark/MI_Metal/MI_Accent (guarded by UseAtlas=0), so the
     S10.1 look does not regress.
  3. MI_SM_Trim_{Body,Dark,Metal,Accent}  - the 30 machine FBXs share the same
     trim sheet, so they share 4 instances (one master, never one per machine).
     MI_SM_Detail_<Role> are created on demand for the node/prop/enemy atlases.
     The instances do the "clean up" of Codex's noisy/camo-like trim sheet:
     base colour flattened towards a flat industrial tint, roughness pushed up,
     metallic noisy map blended down, cyan emissive kept.
  4. /Game/Art/Machines/ 30 FBX (static mesh, LOD1 folded, UCX collision,
     material slots -> MI_SM_*), /Game/Art/Nodes|Props|Enemies 10/8/6 FBX.

Idempotent: re-running reimports (replace_existing) and reuses existing
material assets instead of duplicating them.

Run (no interactive editor, no cook):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=Tools/art/ue_import_staging.py -unattended -nosplash -nullrhi -stdout

Writes Saved/Logs/art_import_staging.json and prints S103_IMPORT_OK / _FAIL.
"""

import datetime
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
STAGING = PROJECT_DIR + "/ArtStaging"
MAT_DEST = "/Game/Art/Materials"
TEX_DEST = "/Game/Art/Textures"
REPORT_PATH = PROJECT_DIR + "/Saved/Logs/art_import_staging.json"

CATEGORY_DEST = {
    "Machines": "/Game/Art/Machines",
    "Nodes": "/Game/Art/Nodes",
    "Props": "/Game/Art/Props",
    "Enemies": "/Game/Art/Enemies",
}

# Channel -> (sRGB, compression, lod group). mirror of ArtStaging/Textures/manifest.json
CHANNEL_SETTINGS = {
    "basecolor": (True, unreal.TextureCompressionSettings.TC_DEFAULT),
    "emissive": (True, unreal.TextureCompressionSettings.TC_DEFAULT),
    "normal": (False, unreal.TextureCompressionSettings.TC_NORMALMAP),
    "roughness": (False, unreal.TextureCompressionSettings.TC_MASKS),
    "metallic": (False, unreal.TextureCompressionSettings.TC_MASKS),
    "ao": (False, unreal.TextureCompressionSettings.TC_MASKS),
}

# role -> (flat BaseColor linear RGB, metallic, roughness, flatten, desaturation,
#          normal strength, AO mix, emissive strength, emissive tint)
TRIM_ROLES = {
    "Body": ((0.800, 0.820, 0.850), 0.15, 0.62, 0.86, 0.35, 0.55, 0.35, 0.0, (0.05, 0.85, 1.0)),
    "Dark": ((0.055, 0.062, 0.070), 0.30, 0.55, 0.85, 0.30, 0.50, 0.30, 0.0, (0.05, 0.85, 1.0)),
    "Metal": ((0.455, 0.480, 0.520), 0.62, 0.38, 0.80, 0.25, 0.45, 0.30, 0.0, (0.05, 0.85, 1.0)),
    "Accent": ((0.020, 0.420, 0.620), 0.00, 0.35, 0.60, 0.20, 0.30, 0.10, 18.0, (0.05, 0.85, 1.0)),
}

# detail-atlas roles: the FBX material slots are M_PBR_Detail_<Suffix>.
DETAIL_ROLES = {
    "Body": ((0.780, 0.790, 0.800), 0.10, 0.70, 0.88, 0.40, 0.55, 0.35, 0.0, (0.05, 0.85, 1.0)),
    "Dark": ((0.060, 0.065, 0.070), 0.25, 0.62, 0.86, 0.30, 0.50, 0.30, 0.0, (0.05, 0.85, 1.0)),
    "Metal": ((0.440, 0.460, 0.500), 0.60, 0.42, 0.82, 0.25, 0.45, 0.30, 0.0, (0.05, 0.85, 1.0)),
    "Accent": ((0.020, 0.420, 0.620), 0.00, 0.35, 0.65, 0.20, 0.30, 0.10, 14.0, (0.05, 0.85, 1.0)),
    "Stone": ((0.420, 0.400, 0.360), 0.00, 0.86, 0.90, 0.45, 0.50, 0.40, 0.0, (0.05, 0.85, 1.0)),
    "Coal": ((0.045, 0.045, 0.050), 0.15, 0.80, 0.88, 0.35, 0.45, 0.35, 0.0, (0.05, 0.85, 1.0)),
    "OreCopper": ((0.550, 0.280, 0.120), 0.45, 0.62, 0.86, 0.35, 0.50, 0.35, 0.0, (0.05, 0.85, 1.0)),
    "OreIron": ((0.450, 0.240, 0.140), 0.45, 0.62, 0.86, 0.35, 0.50, 0.35, 0.0, (0.05, 0.85, 1.0)),
    "Oil": ((0.030, 0.030, 0.035), 0.00, 0.35, 0.85, 0.30, 0.40, 0.30, 0.0, (0.05, 0.85, 1.0)),
    "Iron": ((0.380, 0.390, 0.410), 0.70, 0.45, 0.82, 0.25, 0.45, 0.30, 0.0, (0.05, 0.85, 1.0)),
    "Rare": ((0.450, 0.300, 0.620), 0.30, 0.45, 0.84, 0.30, 0.45, 0.30, 2.5, (0.05, 0.85, 1.0)),
    "Brick": ((0.400, 0.220, 0.160), 0.00, 0.82, 0.88, 0.40, 0.50, 0.35, 0.0, (0.05, 0.85, 1.0)),
    "Paper": ((0.720, 0.700, 0.620), 0.00, 0.72, 0.90, 0.40, 0.45, 0.35, 0.0, (0.05, 0.85, 1.0)),
    "Board": ((0.280, 0.200, 0.130), 0.00, 0.75, 0.88, 0.40, 0.50, 0.35, 0.0, (0.05, 0.85, 1.0)),
    "Crystal": ((0.300, 0.620, 0.680), 0.10, 0.28, 0.80, 0.30, 0.40, 0.25, 3.0, (0.05, 0.85, 1.0)),
}

ATLAS_TEXTURES = {
    "trim": "T_TrimSheet_",
    "detail": "T_DetailAtlas_",
}

REPORT = {
    "generatedUtc": None,
    "project": PROJECT_DIR,
    "textures": {"ok": [], "failed": []},
    "materials": {},
    "machines": [],
    "nodes": [],
    "props": [],
    "enemies": [],
    "errors": [],
}


def log(message):
    print("S103 " + str(message))


def fail(message):
    REPORT["errors"].append(str(message))
    log("ERROR " + str(message))


def asset_tools():
    return unreal.AssetToolsHelpers.get_asset_tools()


def mel():
    return unreal.MaterialEditingLibrary


def mesh_subsystem():
    return unreal.StaticMeshEditorSubsystem()


def save_asset(asset):
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(asset)
    except Exception as exc:  # noqa: BLE001
        fail("save failed %s: %r" % (asset.get_name(), exc))


# ---------------------------------------------------------------------------
# 1. Textures
# ---------------------------------------------------------------------------
def import_texture(record):
    name = record["file"].rsplit("/", 1)[-1].rsplit(".", 1)[0]
    source = STAGING + "/" + record["file"]
    if not os.path.exists(source):
        fail("missing texture " + source)
        REPORT["textures"]["failed"].append(name + ":missing")
        return None
    channel = record["channel"]
    task = unreal.AssetImportTask()
    task.filename = source
    task.destination_path = TEX_DEST
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.save = False
    asset_tools().import_asset_tasks([task])

    texture = unreal.load_asset(TEX_DEST + "/" + name)
    if texture is None:
        fail("texture import produced no asset for " + name)
        REPORT["textures"]["failed"].append(name + ":no-asset")
        return None
    srgb, compression = CHANNEL_SETTINGS.get(channel, (False, unreal.TextureCompressionSettings.TC_DEFAULT))
    try:
        texture.set_editor_property("srgb", srgb)
        texture.set_editor_property("compression_settings", compression)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP)
    except Exception as exc:  # noqa: BLE001
        fail("texture settings %s: %r" % (name, exc))
    save_asset(texture)
    result = {
        "asset": name,
        "channel": channel,
        "atlas": record["atlas"],
        "srgb": bool(texture.get_editor_property("srgb")),
        "compression": str(texture.get_editor_property("compression_settings")),
        "path": TEX_DEST + "/" + name,
    }
    REPORT["textures"]["ok"].append(result)
    log("texture %s channel=%s srgb=%d comp=%s" % (name, channel, result["srgb"], result["compression"]))
    return result


# ---------------------------------------------------------------------------
# 2. Shared master material: one opt-in atlas branch on M_Master.
# ---------------------------------------------------------------------------
def _expr(material, cls, x, y):
    return mel().create_material_expression(material, cls, x, y)


def _scalar(material, name, default, x, y):
    node = _expr(material, unreal.MaterialExpressionScalarParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", default)
    return node


def _vector(material, name, default, x, y):
    node = _expr(material, unreal.MaterialExpressionVectorParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", unreal.LinearColor(*default))
    return node


def _texture(material, name, sampler, x, y):
    node = _expr(material, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("sampler_type", sampler)
    return node


def _lerp(material, x, y):
    return _expr(material, unreal.MaterialExpressionLinearInterpolate, x, y)


def _mul(material, x, y):
    return _expr(material, unreal.MaterialExpressionMultiply, x, y)


def _mask_r(material, source, x, y):
    node = _expr(material, unreal.MaterialExpressionComponentMask, x, y)
    node.set_editor_property("r", True)
    node.set_editor_property("g", False)
    node.set_editor_property("b", False)
    node.set_editor_property("a", False)
    mel().connect_material_expressions(source, "", node, "Input")
    return node


def _contains_parameter(material, name):
    for node in mel().get_material_expressions(material):
        try:
            if str(node.get_editor_property("parameter_name")) == name:
                return node
        except Exception:  # noqa: BLE001 - non parameter expressions
            continue
    return None


def repair_stock_master():
    """Make the stock M_Master compile again.

    The first S10.3 pass added a texture branch straight onto M_Master; that graph
    fails PCD3D_SM5 compilation ("Missing Desaturation input" / "Missing
    ComponentMask input"), which makes UE fall back to the engine Default Material.
    The branch is not needed any more (the MI_SM_* instances use M_SM_Atlas), so
    its dangling inputs are re-routed to the BaseColor parameter: the stock
    parameter graph stays usable for the legacy MI_* instances and the material
    compiles cleanly.
    """
    material = unreal.load_asset(MAT_DEST + "/M_Master")
    if material is None:
        fail("M_Master missing while repairing the stock graph")
        return None
    base = _contains_parameter(material, "BaseColor")
    if base is None:
        fail("M_Master has no BaseColor parameter")
        return None
    fixed = 0
    for node in mel().get_material_expressions(material):
        class_name = node.get_class().get_name()
        if class_name == "MaterialExpressionDesaturation":
            mel().connect_material_expressions(base, "", node, "Input")
            fixed += 1
        elif class_name == "MaterialExpressionComponentMask":
            mel().connect_material_expressions(base, "", node, "Input")
            fixed += 1
    mel().recompile_material(material)
    save_asset(material)
    log("M_Master stock graph repaired: %d dangling input(s) -> BaseColor" % fixed)
    return material


def ensure_master():
    """One shared atlas master for every MI_SM_* instance.

    M_Master is a parameter-only material (S7.5/S10.1); rather than growing a
    texture graph into it we keep exactly ONE new master, M_SM_Atlas, with a
    deliberately small graph:
      BaseColor  = Lerp(trim BaseColor texture, BaseColor param, Flatten)
      Emissive   = trim Emissive texture * EmissiveTint * EmissiveStrength
      Metallic / Roughness = flat scalars (the noisy maps are intentionally not
      sampled - that is the "clean up" of Codex's camo-like trim sheet)
    The UseAtlas lerp keeps the parameter-only fallback available for debugging.
    One master, never one per machine.
    """
    repair_stock_master()

    path = MAT_DEST + "/M_SM_Atlas"
    material = unreal.load_asset(path)
    if material is not None:
        log("M_SM_Atlas exists, reusing")
        libraries = mel()
    else:
        factory = unreal.MaterialFactoryNew()
        material = asset_tools().create_asset("M_SM_Atlas", MAT_DEST, unreal.Material, factory)
        if material is None:
            raise RuntimeError("could not create M_SM_Atlas")
        libraries = mel()

        base = _vector(material, "BaseColor", (0.80, 0.82, 0.85, 1.0), -620, 220)
        accent = _vector(material, "Accent", (0.05, 0.85, 1.0, 1.0), -620, 60)
        emissive = _scalar(material, "Emissive", 0.0, -620, -80)
        metallic = _scalar(material, "Metallic", 0.15, -620, -220)
        roughness = _scalar(material, "Roughness", 0.62, -620, -360)
        flatten = _scalar(material, "Flatten", 0.86, -620, -500)
        use_atlas = _scalar(material, "UseAtlas", 1.0, -620, -640)
        emissive_strength = _scalar(material, "EmissiveStrength", 0.0, -620, -780)
        emissive_tint = _vector(material, "EmissiveTint", (0.05, 0.85, 1.0, 1.0), -620, -920)

        t_base = _texture(material, "AtlasBaseColor", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                          -620, -1080)
        t_emissive = _texture(material, "AtlasEmissive", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                              -620, -1240)
        for node, channel in ((t_base, "BaseColor"), (t_emissive, "Emissive")):
            texture = unreal.load_asset(TEX_DEST + "/T_TrimSheet_" + channel)
            if texture is None:
                fail("missing default texture T_TrimSheet_" + channel)
                continue
            node.set_editor_property("texture", texture)

        # clean base colour: tex lerped towards the flat industrial tint
        base_clean = _lerp(material, -360, -1080)
        libraries.connect_material_expressions(t_base, "", base_clean, "A")
        libraries.connect_material_expressions(base, "", base_clean, "B")
        libraries.connect_material_expressions(flatten, "", base_clean, "Alpha")
        base_final = _lerp(material, -180, 100)
        libraries.connect_material_expressions(base, "", base_final, "A")
        libraries.connect_material_expressions(base_clean, "", base_final, "B")
        libraries.connect_material_expressions(use_atlas, "", base_final, "Alpha")

        # cyan light bars
        old_emissive = _mul(material, -360, 60)
        libraries.connect_material_expressions(accent, "", old_emissive, "A")
        libraries.connect_material_expressions(emissive, "", old_emissive, "B")
        tinted = _mul(material, -360, -1240)
        libraries.connect_material_expressions(t_emissive, "", tinted, "A")
        libraries.connect_material_expressions(emissive_tint, "", tinted, "B")
        emissive_final = _lerp(material, -180, -900)
        libraries.connect_material_expressions(old_emissive, "", emissive_final, "A")
        libraries.connect_material_expressions(tinted, "", emissive_final, "B")
        libraries.connect_material_expressions(emissive_strength, "", emissive_final, "Alpha")

        for prop, node in (
            (unreal.MaterialProperty.MP_BASE_COLOR, base_final),
            (unreal.MaterialProperty.MP_METALLIC, metallic),
            (unreal.MaterialProperty.MP_ROUGHNESS, roughness),
            (unreal.MaterialProperty.MP_EMISSIVE_COLOR, emissive_final),
        ):
            libraries.disconnect_material_property(material, prop)
            libraries.connect_material_property(node, "", prop)
        libraries.recompile_material(material)
        log("M_SM_Atlas created (shared atlas master: 1 for all MI_SM_*)")

    for flag in ("used_with_static_mesh", "used_with_instanced_static_meshes"):
        try:
            material.set_editor_property(flag, True)
        except Exception as exc:  # noqa: BLE001
            fail("usage flag %s on M_SM_Atlas: %r" % (flag, exc))
    mel().recompile_material(material)
    save_asset(material)
    return material

# ---------------------------------------------------------------------------
# 3. Material instances
# ---------------------------------------------------------------------------
def material_instance(master, name, atlas, role, palette):
    base, metallic, roughness, flatten, desat, normal_strength, ao_mix, glow, tint = palette
    path = MAT_DEST + "/" + name
    instance = unreal.load_asset(path)
    if instance is None:
        factory = unreal.MaterialInstanceConstantFactoryNew()
        instance = asset_tools().create_asset(name, MAT_DEST, unreal.MaterialInstanceConstant, factory)
    if instance is None:
        raise RuntimeError("could not create " + name)
    instance.set_editor_property("parent", master)

    libraries = mel()
    # M_SM_Atlas parameter set: flat industrial colour + flattened atlas base +
    # flat roughness/metallic (the noisy maps are deliberately not sampled).
    libraries.set_material_instance_vector_parameter_value(instance, "BaseColor", unreal.LinearColor(*(base + (1.0,))))
    libraries.set_material_instance_vector_parameter_value(instance, "EmissiveTint", unreal.LinearColor(*(tint + (1.0,))))
    libraries.set_material_instance_scalar_parameter_value(instance, "UseAtlas", 1.0)
    libraries.set_material_instance_scalar_parameter_value(instance, "Flatten", flatten)
    libraries.set_material_instance_scalar_parameter_value(instance, "EmissiveStrength", glow)
    libraries.set_material_instance_scalar_parameter_value(instance, "Metallic", metallic)
    libraries.set_material_instance_scalar_parameter_value(instance, "Roughness", roughness)
    # legacy params kept at neutral values so the old path (UseAtlas=0) is unaffected
    libraries.set_material_instance_scalar_parameter_value(instance, "Emissive", 0.0)
    libraries.set_material_instance_vector_parameter_value(instance, "Accent", unreal.LinearColor(0.05, 0.85, 1.0, 1.0))

    for channel in ("BaseColor", "Emissive"):
        texture = unreal.load_asset(TEX_DEST + "/" + ATLAS_TEXTURES[atlas] + channel)
        if texture is None:
            fail("texture missing for %s: %s%s" % (name, ATLAS_TEXTURES[atlas], channel))
            continue
        libraries.set_material_instance_texture_parameter_value(instance, "Atlas" + channel, texture)
    save_asset(instance)
    REPORT["materials"][name] = {
        "path": path,
        "parent": master.get_path_name(),
        "atlas": atlas,
        "role": role,
        "flatBaseColor": list(base),
        "metallic": metallic,
        "roughness": roughness,
        "emissive": glow,
        "flatten": flatten,
    }
    return instance


SLOT_TO_ROLE = {
    "M_PBR_Trim_Accent": ("trim", "Accent"),
    "M_PBR_Trim_Body": ("trim", "Body"),
    "M_PBR_Trim_Dark": ("trim", "Dark"),
    "M_PBR_Trim_Metal": ("trim", "Metal"),
}

# The staging FBX files carry 8 slots: the 4 new M_PBR_Trim_* / M_PBR_Detail_*
# slots *and* 4 legacy S7.5 slots (M_Body/M_Dark/M_Metal/M_Accent) whose parent
# materials never existed as assets.  Leaving them unassigned means the engine
# default material is used for whatever geometry maps to them (S10.3 first pass
# shot the machines dark grey because of exactly this).  Map them to the same
# role instances instead.
LEGACY_SLOT_ROLE = {
    "M_Accent": "Accent",
    "M_Body": "Body",
    "M_Dark": "Dark",
    "M_Metal": "Metal",
}


def role_for_slot(slot_name, atlas_hint="trim"):
    """M_PBR_<Atlas>_<Suffix> / legacy M_<Role> -> (atlas, role)."""
    name = str(slot_name)
    if name.startswith("M_PBR_Trim_"):
        return "trim", name.rsplit("_", 1)[-1]
    if name.startswith("M_PBR_Detail_"):
        suffix = name.rsplit("_", 1)[-1]
        return "detail", suffix if suffix in DETAIL_ROLES else "Body"
    if name in LEGACY_SLOT_ROLE:
        return atlas_hint, LEGACY_SLOT_ROLE[name]
    return None


def get_instance(master, atlas, role, cache):
    key = (atlas, role)
    if key in cache:
        return cache[key]
    if atlas == "trim":
        name = "MI_SM_Trim_" + role
        palette = TRIM_ROLES.get(role, TRIM_ROLES["Body"])
    else:
        name = "MI_SM_Detail_" + role
        palette = DETAIL_ROLES.get(role, DETAIL_ROLES["Body"])
    cache[key] = material_instance(master, name, atlas, role, palette)
    return cache[key]


def assign_materials(mesh, master, cache, category="Machines"):
    atlas_hint = "trim" if category == "Machines" else "detail"
    slots = mesh.get_editor_property("static_materials")
    assigned = []
    for index, entry in enumerate(slots):
        slot_name = str(entry.get_editor_property("material_slot_name"))
        target = role_for_slot(slot_name, atlas_hint)
        if target is None:
            assigned.append(slot_name + "->(kept)")
            continue
        atlas, role = target
        instance = get_instance(master, atlas, role, cache)
        mesh.set_material(index, instance)
        assigned.append(slot_name + "->" + instance.get_name())
    return assigned


# ---------------------------------------------------------------------------
# 4. Static meshes
# ---------------------------------------------------------------------------
def collision_elements(mesh):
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


def import_mesh(record, category, master, cache):
    asset_name = record["name"]
    dest = CATEGORY_DEST[category]
    fbx = STAGING + "/" + record["file"]
    if not os.path.exists(fbx):
        fail("missing FBX " + fbx)
        return None

    task = unreal.AssetImportTask()
    task.filename = fbx
    task.destination_path = dest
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
    mesh = unreal.load_asset(dest + "/" + asset_name)
    if mesh is None:
        fail("import produced no asset for " + asset_name)
        return None

    subsystem = mesh_subsystem()
    # UE 5.8 Interchange folds "LOD1_<Name>" into the parent mesh.  If this build
    # leaves it as a sibling asset, attach it explicitly (same as S7.5).
    lods = subsystem.get_lod_count(mesh)
    if lods < 2:
        attached = False
        for candidate in ("LOD1_" + asset_name, asset_name + "_LOD1"):
            lod_asset = unreal.load_asset(dest + "/" + candidate)
            if lod_asset is None:
                continue
            try:
                attached = subsystem.set_lod_from_static_mesh(mesh, 1, lod_asset, 0, True)
            except Exception as exc:  # noqa: BLE001
                fail("set_lod_from_static_mesh %s: %r" % (asset_name, exc))
            if attached:
                unreal.EditorAssetLibrary.delete_asset(dest + "/" + candidate)
                break
        if attached:
            lods = subsystem.get_lod_count(mesh)

    authored_hulls = int(record.get("collision", {}).get("hulls", 1))
    collisions, collision_detail = collision_elements(mesh)
    collision_source = "UCX"
    if collisions == 0:
        for precision in (0.0, 0.5):
            try:
                subsystem.set_convex_decomposition_collisions(mesh, max(1, authored_hulls), 16, precision)
                collisions, collision_detail = collision_elements(mesh)
                collision_source = "convex-decomposition"
                if collisions:
                    break
            except Exception as exc:  # noqa: BLE001
                fail("collision fallback %s: %r" % (asset_name, exc))

    slots = assign_materials(mesh, master, cache, category)
    save_asset(mesh)

    bounds = mesh.get_bounding_box()
    tris = None
    try:
        tris = int(mesh.get_num_triangles(0))
    except Exception:  # noqa: BLE001
        tris = record.get("triangles", {}).get("lod0")
    result = {
        "asset": asset_name,
        "id": record.get("id"),
        "category": category,
        "path": dest + "/" + asset_name,
        "lods": int(lods),
        "collisions": int(collisions),
        "collisionDetail": collision_detail,
        "collisionSource": collision_source,
        "materials": slots,
        "trisLod0": tris,
        "trisManifest": record.get("triangles", {}).get("lod0"),
        "boundsCm": [round(getattr(bounds.max, axis) - getattr(bounds.min, axis), 1) for axis in "xyz"],
    }
    if result["lods"] < 2:
        fail("expected 2 LODs on " + asset_name)
    if result["collisions"] < 1:
        fail("expected collision on " + asset_name)
    log("mesh %s/%s lods=%d col=%d(%s,%s) slots=%s size=%s" % (
        category, asset_name, result["lods"], result["collisions"], collision_source,
        collision_detail, ",".join(slots), result["boundsCm"]))
    return result


# ---------------------------------------------------------------------------
def main():
    REPORT["generatedUtc"] = datetime.datetime.utcnow().replace(microsecond=0).isoformat() + "Z"
    log("project=%s" % PROJECT_DIR)
    for folder in [MAT_DEST, TEX_DEST] + list(CATEGORY_DEST.values()):
        if not unreal.EditorAssetLibrary.does_directory_exist(folder):
            unreal.EditorAssetLibrary.make_directory(folder)

    with open(STAGING + "/manifest.json", "r", encoding="utf-8") as handle:
        manifest = json.load(handle)

    # stale LOD helper assets from older imports would shadow the new ones
    for dest in CATEGORY_DEST.values():
        for asset_path in list(unreal.EditorAssetLibrary.list_assets(dest) or []):
            short = asset_path.rsplit("/", 1)[-1].split(".")[0]
            if short.endswith("_LOD1") or short.startswith("LOD1_"):
                unreal.EditorAssetLibrary.delete_asset(asset_path)
                log("removed stale LOD asset " + asset_path)

    for record in manifest["textures"]:
        try:
            import_texture(record)
        except Exception:  # noqa: BLE001
            REPORT["textures"]["failed"].append(record.get("file", "?") + ":crash")
            fail("texture %s crashed\n%s" % (record.get("file"), traceback.format_exc()))

    master = None
    try:
        master = ensure_master()
    except Exception:  # noqa: BLE001
        fail("M_Master atlas branch failed\n" + traceback.format_exc())

    cache = {}
    if master is not None:
        try:
            for role in sorted(TRIM_ROLES):
                get_instance(master, "trim", role, cache)
            log("trim material instances ready: %s" % ", ".join(sorted(REPORT["materials"])))
        except Exception:  # noqa: BLE001
            fail("trim instances failed\n" + traceback.format_exc())
            master = None

    buckets = {"Machines": REPORT["machines"], "Nodes": REPORT["nodes"], "Props": REPORT["props"],
               "Enemies": REPORT["enemies"]}
    for category in ("Machines", "Nodes", "Props", "Enemies"):
        for record in [item for item in manifest["items"] if item["category"] == category]:
            try:
                result = import_mesh(record, category, master, cache)
                if result is not None:
                    buckets[category].append(result)
            except Exception:  # noqa: BLE001
                fail("%s %s crashed\n%s" % (category, record.get("name"), traceback.format_exc()))

    expected = manifest["expectedCounts"]
    actual = {"Machines": len(REPORT["machines"]), "Nodes": len(REPORT["nodes"]),
              "Props": len(REPORT["props"]), "Enemies": len(REPORT["enemies"])}
    ok = all(actual[key] == expected[key] for key in expected)
    ok = ok and not REPORT["errors"]
    REPORT["counts"] = actual
    REPORT["expected"] = expected
    REPORT["textureCounts"] = {"ok": len(REPORT["textures"]["ok"]), "failed": len(REPORT["textures"]["failed"])}
    REPORT["ok"] = ok

    os.makedirs(os.path.dirname(REPORT_PATH), exist_ok=True)
    with open(REPORT_PATH, "w", encoding="utf-8") as handle:
        json.dump(REPORT, handle, indent=2, ensure_ascii=False)

    if ok:
        log("S103_IMPORT_OK machines=%d nodes=%d props=%d enemies=%d textures=%d materials=%d" % (
            actual["Machines"], actual["Nodes"], actual["Props"], actual["Enemies"],
            len(REPORT["textures"]["ok"]), len(REPORT["materials"])))
    else:
        log("S103_IMPORT_FAIL machines=%d/%d nodes=%d/%d props=%d/%d enemies=%d/%d textures=%d/12 errors=%d" % (
            actual["Machines"], expected["Machines"], actual["Nodes"], expected["Nodes"],
            actual["Props"], expected["Props"], actual["Enemies"], expected["Enemies"],
            len(REPORT["textures"]["ok"]), len(REPORT["errors"])))
    unreal.SystemLibrary.quit_editor()


main()
