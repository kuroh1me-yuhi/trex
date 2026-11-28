"""world - E2c: terrain ground material on the S50 grass library (rebuild of the ground master).

Creates (deterministic + idempotent):

  /Game/Environment/Materials/M_GroundTerrain_S50      5-layer ground master
  /Game/Environment/Materials/Instances/MI_GroundTerrain_S50
  /Game/Environment/Materials/Instances/MI_GroundTerrain_E2a    re-parented to the new master
        (the shipped runtime switch `world.veg.ground 1` loads that asset path, and the default
        terrain instance lives under Content/Art, which E2c may not touch - so the S50 look is
        reachable without editing another stage's code.)

Why a duplicate of /Game/Art/Materials/M_Ground and not a from-scratch graph:
  the from-scratch 6-layer Custom-node graph built in the first E2c pass compiled clean but
  rendered washed out (the weights did not land where the "vertex colour x slope x height"
  design says they should). M_Ground already implements exactly the same contract - vertex
  colour R/G/B x slope rock x height snow, planar UV0 in world tiles, sRGB-correct normal/ORM
  handling - and it is what the shipping terrain uses, so the safe move is to keep its graph
  and swap the surface library + tunables. Nothing under Content/Art is modified: the asset is
  duplicated into Content/Environment and only the duplicate is edited.

Layer mapping (vertex colour contract from FFactoryTerrainMeshBuilder::MakeVertexColor:
  R = plains grass, G = sand, B = forest, rock = 1-(R+G+B), A = 1):

  slot    was (S28 HD set)      now (S50)                          driver
  Grass   T_HD_Grass_*          grass_acg_plain_green_02            R  (plains meadow)
  Sand    T_HD_Sand_*           grass_ph_dry_hay                   G  (sand / dry patches)
  Pebble  T_HD_Pebble_*         grass_acg_forest_leaves_020        B  (forest floor litter)
  Rock    T_HD_Rock_*           grass_ph_rocky_meadow              slope (risers + rock biome)
  Snow    T_HD_Snow_*           grass_acg_damp_mossy_037           low height (wet lowland)

  Every set carries D/N/ORM, so roughness and AO now come from the S50 library (the AO channel
  is what removes the "flat white ground" reading; the previous instance read roughness/AO from
  the S28 HD sets only).

Run (full editor: material compile + asset save need it):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
      -ExecutePythonScript=Tools/art/make_env_materials_e2c.py -unattended -nullrhi -nosplash -stdout
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
MAT = "/Game/Environment/Materials"
INST = MAT + "/Instances"
GROUND = "/Game/Environment/Textures/Ground/S50"
SOURCE_MASTER = "/Game/Art/Materials/M_Ground"
REPORT = PROJECT_DIR + "/build/e2c/material_e2c.json"

MEL = unreal.MaterialEditingLibrary

# slot -> (slug, UV scale (1/cm, i.e. 1 tile per 1/scale cm), tint)
SLOTS = {
    "Grass": ("grass_acg_plain_green_02", 1.0 / 350.0, (1.00, 1.02, 0.96, 1.0)),
    "Sand": ("grass_ph_dry_hay", 1.0 / 450.0, (0.94, 0.90, 0.80, 1.0)),
    "Pebble": ("grass_acg_forest_leaves_020", 1.0 / 520.0, (0.90, 0.96, 0.86, 1.0)),
    "Rock": ("grass_ph_rocky_meadow", 1.0 / 320.0, (0.98, 0.98, 0.98, 1.0)),
    "Snow": ("grass_acg_damp_mossy_037", 1.0 / 420.0, (0.86, 0.94, 0.84, 1.0)),
}
MAP_SUFFIX = {"Color": "D", "Normal": "N", "ORM": "ORM"}

DATA = {"slots": {}, "errors": [], "warnings": [], "material": {}, "instances": [],
        "parameters": {}, "ok": False}


def log(msg):
    text = "E2C_MAT " + str(msg)
    print(text)
    unreal.log(text)


def fail(msg):
    DATA["errors"].append(str(msg))
    print("E2C_MAT ERROR " + str(msg))
    unreal.log_warning("E2C_MAT ERROR " + str(msg))


def warn(msg):
    DATA["warnings"].append(str(msg))
    print("E2C_MAT WARN " + str(msg))
    unreal.log_warning("E2C_MAT WARN " + str(msg))


def add(mat, cls, x=0, y=0):
    node = MEL.create_material_expression(mat, cls, x, y)
    if node is None:
        raise RuntimeError("create_material_expression failed for %s" % cls)
    return node


def pins(node):
    return [str(n) for n in MEL.get_material_expression_input_names(node)]


def connect(src, dst, dst_input=None, src_out=""):
    if dst_input is None:
        dst_input = pins(dst)[0]
    if not MEL.connect_material_expressions(src, src_out, dst, dst_input):
        raise RuntimeError("connect %s -> %s.%s failed"
                           % (src.get_name(), dst.get_name(), dst_input))
    return dst


def prop(expr, material_property, out=""):
    enum_value = material_property
    if isinstance(material_property, str):
        enum_value = getattr(unreal.MaterialProperty, material_property, None)
        if enum_value is None:
            raise RuntimeError("unknown MaterialProperty %r" % material_property)
    if not MEL.connect_material_property(expr, out, enum_value):
        raise RuntimeError("connect_material_property %s.%s failed" % (expr.get_name(), out))


def material_params(mat):
    out = {"scalars": {}, "vectors": {}, "textures": {}}
    for expr in MEL.get_material_expressions(mat):
        cls = expr.get_class().get_name()
        try:
            name = str(expr.get_editor_property("parameter_name"))
        except Exception:  # noqa: BLE001
            continue
        if cls == "MaterialExpressionScalarParameter":
            out["scalars"][name] = round(float(expr.get_editor_property("default_value")), 6)
        elif cls == "MaterialExpressionVectorParameter":
            color = expr.get_editor_property("default_value")
            out["vectors"][name] = [round(color.r, 4), round(color.g, 4), round(color.b, 4),
                                    round(color.a, 4)]
        elif cls in ("MaterialExpressionTextureSampleParameter2D",
                     "MaterialExpressionTextureObjectParameter"):
            texture = expr.get_editor_property("texture")
            out["textures"][name] = texture.get_path_name() if texture else None
    return out


def set_scalar(mat, name, value):
    for expr in MEL.get_material_expressions(mat):
        if expr.get_class().get_name() != "MaterialExpressionScalarParameter":
            continue
        try:
            if str(expr.get_editor_property("parameter_name")) == name:
                expr.set_editor_property("default_value", float(value))
                return True
        except Exception:  # noqa: BLE001
            continue
    return False


def set_texture(mat, name, texture_path):
    for expr in MEL.get_material_expressions(mat):
        if expr.get_class().get_name() not in ("MaterialExpressionTextureSampleParameter2D",
                                               "MaterialExpressionTextureObjectParameter"):
            continue
        try:
            if str(expr.get_editor_property("parameter_name")) != name:
                continue
        except Exception:  # noqa: BLE001
            continue
        texture = unreal.load_asset(texture_path)
        if not isinstance(texture, unreal.Texture2D):
            fail("texture missing: %s" % texture_path)
            return False
        expr.set_editor_property("texture", texture)
        return True
    return False


def duplicate_master():
    """Rebuild M_GroundTerrain_S50 as a fresh duplicate of M_Ground (no E2a macro nodes)."""
    target = MAT + "/M_GroundTerrain_S50"
    if unreal.EditorAssetLibrary.does_asset_exist(target):
        unreal.EditorAssetLibrary.delete_asset(target)
        log("deleted previous M_GroundTerrain_S50 (clean re-duplicate)")
    asset = unreal.EditorAssetLibrary.duplicate_asset(SOURCE_MASTER, target)
    if asset is None:
        fail("duplicate %s -> %s failed" % (SOURCE_MASTER, target))
    else:
        log("duplicated %s -> %s" % (SOURCE_MASTER, target))
    return asset


def retarget_textures(mat):
    rebound = {}
    for slot, (slug, _uv, _tint) in SLOTS.items():
        for key, suffix in MAP_SUFFIX.items():
            param = "T_%s_%s" % (slot, key)
            path = "%s/%s/T_%s_%s" % (GROUND, slug, slug, suffix)
            ok = set_texture(mat, param, path)
            rebound[param] = path if ok else "FAILED"
            if not ok:
                fail("could not rebind %s -> %s" % (param, path))
        set_scalar(mat, "%sUVScale" % slot, SLOTS[slot][1])
        log("slot %-7s -> %-28s uvscale=%.5f" % (slot, slug, SLOTS[slot][1]))
    DATA["slots"] = {slot: {"slug": sl[0], "uv_scale": round(sl[1], 6)}
                     for slot, sl in SLOTS.items()}
    return rebound


def insert_albedo_tint(mat):
    """Multiply the BaseColor chain by a tint parameter (keeps the graph, adds one knob).

    The duplicate's BaseColor is whatever expression M_Ground wired into MP_BASE_COLOR; we
    splice a Multiply(tint) in front of it. Idempotent: a previous run's node is reused.
    """
    base = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_BASE_COLOR)
    if base is None:
        fail("M_GroundTerrain_S50 has no BaseColor input to tint")
        return None
    tint = None
    for expr in MEL.get_material_expressions(mat):
        if expr.get_class().get_name() != "MaterialExpressionVectorParameter":
            continue
        try:
            if str(expr.get_editor_property("parameter_name")) == "AlbedoTint":
                tint = expr
                break
        except Exception:  # noqa: BLE001
            continue
    if tint is None:
        tint = add(mat, unreal.MaterialExpressionVectorParameter, -600, 240)
        tint.set_editor_property("parameter_name", "AlbedoTint")
        tint.set_editor_property("default_value", unreal.LinearColor(1.0, 1.0, 1.0, 1.0))
        try:
            tint.set_editor_property("group", "E2c")
        except Exception:  # noqa: BLE001
            pass
    multiply = None
    for expr in MEL.get_material_expressions(mat):
        if expr.get_class().get_name() != "MaterialExpressionMultiply":
            continue
        try:
            inputs = MEL.get_inputs_for_material_expression(mat, expr) or []
        except Exception:  # noqa: BLE001
            continue
        if tint in inputs and len(inputs) == 2:
            multiply = expr
            break
    if multiply is None:
        multiply = add(mat, unreal.MaterialExpressionMultiply, -300, 240)
        connect(base, multiply, "A")
        connect(tint, multiply, "B")
    prop(multiply, "MP_BASE_COLOR")
    log("BaseColor tint spliced: Multiply(%s, AlbedoTint)" % base.get_name())
    return tint


def insert_roughness_floor(mat, floor_value):
    """Max(Roughness chain, floor): keeps the ground from reading as a pale specular sheet.

    A dry-hay / grass albedo with roughness below ~0.75 under a bright sky reads washed out
    ("地面发白"): the broad specular lobe adds a white sheen on top of the diffuse. The S50 ORM
    supplies the roughness; this floor only stops it from going too low.
    """
    source = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_ROUGHNESS)
    if source is None:
        warn("no Roughness chain to clamp")
        return None
    floor_param = None
    for expr in MEL.get_material_expressions(mat):
        if expr.get_class().get_name() != "MaterialExpressionScalarParameter":
            continue
        try:
            if str(expr.get_editor_property("parameter_name")) == "RoughnessFloor":
                floor_param = expr
                break
        except Exception:  # noqa: BLE001
            continue
    if floor_param is None:
        floor_param = add(mat, unreal.MaterialExpressionScalarParameter, -600, 480)
        floor_param.set_editor_property("parameter_name", "RoughnessFloor")
        floor_param.set_editor_property("default_value", float(floor_value))
        try:
            floor_param.set_editor_property("group", "E2c")
        except Exception:  # noqa: BLE001
            pass
    # reuse an existing Max(source, floor) so a re-run does not stack nodes
    for expr in MEL.get_material_expressions(mat):
        if expr.get_class().get_name() != "MaterialExpressionMax":
            continue
        try:
            inputs = MEL.get_inputs_for_material_expression(mat, expr) or []
        except Exception:  # noqa: BLE001
            continue
        if floor_param in inputs and len(inputs) == 2:
            prop(expr, "MP_ROUGHNESS")
            return floor_param
    node = add(mat, unreal.MaterialExpressionMax, -300, 480)
    connect(source, node, "A")
    connect(floor_param, node, "B")
    prop(node, "MP_ROUGHNESS")
    log("Roughness clamped: Max(%s, RoughnessFloor)" % source.get_name())
    return floor_param


def ensure_mi(name, parent):
    if not unreal.EditorAssetLibrary.does_directory_exist(INST):
        unreal.EditorAssetLibrary.make_directory(INST)
    path = INST + "/" + name
    existing = unreal.load_asset(path)
    if existing is not None:
        MEL.set_material_instance_parent(existing, parent)
        return existing
    mi = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        name, INST, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    if mi is None:
        fail("could not create MI " + name)
        return None
    MEL.set_material_instance_parent(mi, parent)
    return mi


def apply_mi(mi, scalars):
    applied = {}
    parent = mi.get_editor_property("parent")
    parent_scalars = set(material_params(parent)["scalars"].keys()) if parent else set()
    for key, value in scalars.items():
        if parent_scalars and key not in parent_scalars:
            fail("%s: scalar %s not on parent" % (mi.get_name(), key))
            continue
        try:
            MEL.set_material_instance_scalar_parameter_value(mi, key, float(value))
            applied[key] = round(float(value), 5)
        except Exception as exc:  # noqa: BLE001
            fail("%s scalar %s: %r" % (mi.get_name(), key, exc))
    unreal.EditorAssetLibrary.save_loaded_asset(mi)
    return applied


def main():
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    missing = []
    for slot, (slug, _uv, _tint) in SLOTS.items():
        for suffix in ("D", "N", "ORM"):
            path = "%s/%s/T_%s_%s" % (GROUND, slug, slug, suffix)
            if not unreal.EditorAssetLibrary.does_asset_exist(path):
                missing.append(path)
    if missing:
        fail("S50 textures missing (%d) - run Tools/art/import_env_e2c.py first: %s"
             % (len(missing), missing[:3]))
        return

    mat = duplicate_master()
    if mat is None:
        return
    retarget_textures(mat)
    insert_albedo_tint(mat)
    insert_roughness_floor(mat, 0.82)

    # Slope/snow tunables: the risers are the "slope" layer's job now (S49's 4-6 m terrace
    # faces), and the wet lowland layer replaces snow at low height instead of high altitude.
    tunables = {
        "SlopeRockStart": 0.10,
        "SlopeRockRange": 0.34,
        "SnowLineCm": 1500.0,   # wet lowland: below ~15 m, fully "wet" by ~6 m
        "SnowFadeCm": 900.0,
        "SnowSlopeMin": 0.55,
        "SnowSlopeRange": 0.35,
    }
    applied_tunables = {}
    for key, value in tunables.items():
        if set_scalar(mat, key, value):
            applied_tunables[key] = value
        else:
            warn("master has no scalar %s (skipped)" % key)

    MEL.layout_material_expressions(mat)
    compile_result = MEL.recompile_material(mat)
    if isinstance(compile_result, bool):
        clean = compile_result
        compile_errors = [] if compile_result else ["recompile returned False"]
    else:
        compile_errors = list(compile_result or [])
        clean = not compile_errors
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    params = material_params(mat)
    DATA["material"] = {"name": mat.get_name(), "path": mat.get_path_name(),
                        "nodes": len(MEL.get_material_expressions(mat)),
                        "textures": len(params["textures"]), "scalars": len(params["scalars"]),
                        "vectors": len(params["vectors"]), "compiled": clean,
                        "compile_errors": [str(e) for e in compile_errors],
                        "tunables": applied_tunables}
    DATA["parameters"] = params
    log("master %s nodes=%d textures=%d scalars=%d compiled=%s"
        % (mat.get_name(), DATA["material"]["nodes"], len(params["textures"]),
           len(params["scalars"]), clean))
    if not clean:
        fail("%s failed to compile: %s" % (mat.get_name(), compile_errors[:3]))

    overrides = dict(applied_tunables)
    overrides["RoughnessFloor"] = 0.82
    mi = ensure_mi("MI_GroundTerrain_S50", mat)
    if mi is not None:
        applied = apply_mi(mi, overrides)
        DATA["instances"].append({"name": mi.get_name(), "parent": mat.get_path_name(),
                                  "applied": applied})
        log("instance %s v=%s" % (mi.get_name(), json.dumps(applied)))

    alias = unreal.load_asset(INST + "/MI_GroundTerrain_E2a")
    if alias is not None:
        try:
            MEL.set_material_instance_parent(alias, mat)
            applied = apply_mi(alias, overrides)
            DATA["instances"].append({"name": alias.get_name(),
                                      "parent": mat.get_path_name(),
                                      "role": "alias for world.veg.ground 1",
                                      "applied": applied})
            log("re-parented %s -> %s" % (alias.get_name(), mat.get_path_name()))
        except Exception as exc:  # noqa: BLE001
            fail("re-parent MI_GroundTerrain_E2a: %r" % exc)
    else:
        warn("MI_GroundTerrain_E2a not found (world.veg.ground 1 would fall back)")

    DATA["ok"] = not DATA["errors"]
    log("done: ok=%s errors=%d warnings=%d" % (DATA["ok"], len(DATA["errors"]),
                                               len(DATA["warnings"])))


try:
    main()
except Exception:  # noqa: BLE001
    fail("unhandled: " + traceback.format_exc())
    raise
finally:
    try:
        with open(REPORT, "w", encoding="utf-8") as handle:
            json.dump(DATA, handle, indent=1, ensure_ascii=False, default=str)
        log("report -> %s ok=%s" % (REPORT, DATA["ok"]))
    except Exception:  # noqa: BLE001
        pass
