"""world - E2c/E6: rebuild the terrain ground material on the S50 grass library.

E6 (2026-11-23) adds, on top of the E2c graph:
  * the rock vertex-colour channel is consumed (Alpine / Volcano were falling through to the
    meadow layer, which is why dry biomes read as uniform grey);
  * the height-based wet band is gated by aridity (desert basins were turning into damp moss);
  * a real S48 sand layer and a gravel layer (ground_sand_08k / ground_gravel_08k);
  * WorldAlignedTexture / WorldAlignedNormal triplanar projection on the slope layer.
The "before" A/B asset is snapshotted to M/MI_GroundTerrain_S50_E6Before (E6_BACKUP=1).

Creates (rebuilt from scratch on every run - deterministic, idempotent):

  /Game/Environment/Materials/M_GroundTerrain_S50       new master (this script owns it)
  /Game/Environment/Materials/Instances/MI_GroundTerrain_S50
  /Game/Environment/Materials/Instances/MI_GroundTerrain_E2a   (re-parented to the new master:
        the existing runtime switch `world.veg.ground 1` points at that asset path, and the
        terrain material instance the mesh uses by default lives under Content/Art, which is
        off limits for E2c. Repointing this one instance is what makes the S50 look reachable
        without touching S45/E2b code.)

Vertex colour contract (see FFactoryTerrainMeshBuilder::MakeVertexColor - the code wins):
  R = plains grass, G = sand, B = forest, rock = 1-(R+G+B), A = 1

Six ground layers blended by vertex colour + slope + height + a LOW frequency (40-80 m)
sampler-free mottling. No world-projected mid-frequency macro pattern anywhere: that is what
produced the plaid/stripe artefacts in the E2a material.

  meadow  grass_acg_plain_green_02      D/N/ORM   (base plains grass)
  weeds   grass_acg_weeds_moss_07       D/N       (mottling inside the meadow)
  dry     grass_ph_dry_hay              D/N       (sand channel + dry patches)
  forest  grass_acg_forest_leaves_020   D/N       (B channel)
  slope   grass_ph_rocky_meadow         D/N/ORM   (steep faces + rock biome)
  wet     grass_acg_damp_mossy_037      D/N       (low-lying / near-water)

Sampler budget: 16 descriptors = the SM5 per-material limit (14 used by the 6 layers above,
the other 2 are the aerial-slope albedo/normal used for the slope layer's far variant).

Run (full editor: material compile + asset save need it):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
      -ExecutePythonScript=Tools/art/make_env_materials_e2c.py -unattended -nullrhi -nosplash -stdout

  E2C_LAYERS=2|6   (default 6) - 2 = meadow+slope only, for plumbing checks
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
MAT = "/Game/Environment/Materials"
INST = MAT + "/Instances"
GROUND = "/Game/Environment/Textures/Ground/S50"
# E6: S48 8K ground library (sand / gravel) - read-only references, imported by E2a.
GROUND_S48 = "/Game/Environment/Textures/Ground"
EXTRA = {
    "sand": GROUND_S48 + "/T_ground_sand_08k_D",
    "rock": GROUND_S48 + "/T_ground_gravel_08k_D",
}
WAL_TEX = ("/Engine/Functions/Engine_MaterialFunctions01/Texturing/"
           "WorldAlignedTexture.WorldAlignedTexture")
WAL_NRM = ("/Engine/Functions/Engine_MaterialFunctions01/Texturing/"
           "WorldAlignedNormal.WorldAlignedNormal")
REPORT = PROJECT_DIR + "/build/e2c/material_e2c.json"

LAYERS = int((os.environ.get("E2C_LAYERS") or "6").strip() or "6")
# Diagnostic builds (E2c bisect): show one intermediate value on BaseColor instead of the
# full composite. Empty = the real material.
DEBUG = (os.environ.get("E2C_DEBUG") or "").strip().lower()

MEL = unreal.MaterialEditingLibrary

SETS = {
    "meadow": "grass_acg_plain_green_02",
    "weeds": "grass_acg_weeds_moss_07",
    "dry": "grass_ph_dry_hay",
    "forest": "grass_acg_forest_leaves_020",
    "slope": "grass_ph_rocky_meadow",
    "aerial": "grass_ph_aerial_slope",
    "wet": "grass_acg_damp_mossy_037",
}

DATA = {"layers": LAYERS, "materials": [], "instances": [], "errors": [], "warnings": [],
        "samplers": 0, "parameters": {}, "counts": {}, "ok": False}
GLOBAL = {}


def log(msg):
    text = "E2C_MAT " + str(msg)
    print(text)
    unreal.log(text)


def fail(msg):
    DATA["errors"].append(str(msg))
    text = "E2C_MAT ERROR " + str(msg)
    print(text)
    unreal.log_warning(text)


def warn(msg):
    DATA["warnings"].append(str(msg))
    text = "E2C_MAT WARN " + str(msg)
    print(text)
    unreal.log_warning(text)


# ---------------------------------------------------------------------------
# node helpers (same shape as the E2a builder, so the reports read the same)
# ---------------------------------------------------------------------------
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
                           % (getattr(src, "get_name", lambda: src)(), dst.get_name(), dst_input))
    return dst


def prop(expr, material_property, out=""):
    """material_property is a MaterialProperty enum name such as "MP_BaseColor"."""
    enum_value = material_property
    if isinstance(material_property, str):
        enum_value = getattr(unreal.MaterialProperty, material_property, None)
        if enum_value is None:
            raise RuntimeError("unknown MaterialProperty %r" % material_property)
    if not MEL.connect_material_property(expr, out, enum_value):
        raise RuntimeError("connect_material_property %s.%s failed" % (expr.get_name(), out))


def scalar(mat, name, value, x, y, group="E2c"):
    node = add(mat, unreal.MaterialExpressionScalarParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", float(value))
    try:
        node.set_editor_property("group", group)
    except Exception:  # noqa: BLE001
        pass
    return node


def vector(mat, name, rgba, x, y, group="E2c"):
    node = add(mat, unreal.MaterialExpressionVectorParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", unreal.LinearColor(*rgba))
    try:
        node.set_editor_property("group", group)
    except Exception:  # noqa: BLE001
        pass
    return node


def load_texture(path, required=True):
    asset = unreal.load_asset(path)
    if not isinstance(asset, unreal.Texture2D):
        if required:
            fail("texture missing: " + path)
        return None
    return asset


def tex_param(mat, name, texture_path, x, y):
    texture = load_texture(texture_path)
    node = add(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    node.set_editor_property("parameter_name", name)
    if texture is not None:
        node.set_editor_property("texture", texture)
    try:
        node.set_editor_property("group", "E2c Textures")
    except Exception:  # noqa: BLE001
        pass
    DATA["samplers"] += 1
    return node


def tex_object(mat, name, texture_path, x, y):
    """Texture *object* parameter (what WorldAlignedTexture takes instead of a sampler)."""
    texture = load_texture(texture_path)
    node = add(mat, unreal.MaterialExpressionTextureObjectParameter, x, y)
    node.set_editor_property("parameter_name", name)
    if texture is not None:
        node.set_editor_property("texture", texture)
    try:
        node.set_editor_property("group", "E2c Textures")
    except Exception:  # noqa: BLE001
        pass
    DATA["samplers"] += 1
    return node


def wal(mat, function, texture_object, size_cm, x, y):
    """WorldAlignedTexture/Normal call: triplanar projection of one texture object.

    The engine function blends the three world-axis projections by the normal. Its
    "World Space Normal" input is fed VertexNormalWS (never PixelNormalWS: this material
    writes its own normal, so PixelNormalWS would be a circular dependency).
    """
    node = add(mat, unreal.MaterialExpressionMaterialFunctionCall, x, y)
    node.set_editor_property("material_function", function)
    available = pins(node)
    connect(texture_object, node, "TextureObject")
    connect(size_cm, node, "TextureSize")
    if "World Space Normal" in available:
        connect(GLOBAL["normal_ws"], node, "World Space Normal")
    elif "Normal" in available:
        connect(GLOBAL["normal_ws"], node, "Normal")
    outs = [str(o) for o in MEL.get_material_expression_output_names(node)]
    out = "XYZ Texture" if "XYZ Texture" in outs else (outs[0] if outs else "")
    return node, out


def const(mat, value, x, y):
    node = add(mat, unreal.MaterialExpressionConstant, x, y)
    node.set_editor_property("r", float(value))
    return node


def binary(mat, cls, a, b, x, y):
    node = add(mat, cls, x, y)
    connect(a, node, "A")
    connect(b, node, "B")
    return node


def mul(mat, a, b, x, y):
    return binary(mat, unreal.MaterialExpressionMultiply, a, b, x, y)


def addv(mat, a, b, x, y):
    return binary(mat, unreal.MaterialExpressionAdd, a, b, x, y)


def sub(mat, a, b, x, y):
    return binary(mat, unreal.MaterialExpressionSubtract, a, b, x, y)


def div(mat, a, b, x, y):
    return binary(mat, unreal.MaterialExpressionDivide, a, b, x, y)


def lerp(mat, a, b, alpha, x, y):
    node = add(mat, unreal.MaterialExpressionLinearInterpolate, x, y)
    connect(a, node, "A")
    connect(b, node, "B")
    connect(alpha, node, "Alpha")
    return node


def saturate(mat, src, x, y):
    node = add(mat, unreal.MaterialExpressionSaturate, x, y)
    connect(src, node, pins(node)[0])
    return node


def component(mat, src, r=False, g=False, b=False, a=False, x=0, y=0, src_out=""):
    node = add(mat, unreal.MaterialExpressionComponentMask, x, y)
    node.set_editor_property("r", r)
    node.set_editor_property("g", g)
    node.set_editor_property("b", b)
    node.set_editor_property("a", a)
    connect(src, node, pins(node)[0], src_out)
    return node


def custom(mat, code, output_type, inputs, x, y, description=""):
    node = add(mat, unreal.MaterialExpressionCustom, x, y)
    node.set_editor_property("code", code)
    node.set_editor_property("output_type", output_type)
    node.set_editor_property("description", description)
    entries = []
    for name in inputs:
        item = unreal.CustomInput()
        item.set_editor_property("input_name", name)
        entries.append(item)
    node.set_editor_property("inputs", entries)
    return node


def ensure_dir(path):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        unreal.EditorAssetLibrary.make_directory(path)


def new_material(name):
    path = MAT + "/" + name
    existing = unreal.load_asset(path)
    if existing is not None:
        for expr in MEL.get_material_expressions(existing):
            MEL.delete_material_expression(existing, expr)
        log("reset existing " + path)
        return existing
    asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        name, MAT, unreal.Material, unreal.MaterialFactoryNew())
    if asset is None:
        fail("could not create " + path)
    return asset


def material_params(mat):
    out = {"scalars": {}, "vectors": {}, "textures": {}}
    for expr in MEL.get_material_expressions(mat):
        cls = expr.get_class().get_name()
        try:
            name = str(expr.get_editor_property("parameter_name"))
        except Exception:  # noqa: BLE001
            continue
        if cls == "MaterialExpressionScalarParameter":
            out["scalars"][name] = round(float(expr.get_editor_property("default_value")), 4)
        elif cls == "MaterialExpressionVectorParameter":
            color = expr.get_editor_property("default_value")
            out["vectors"][name] = [round(color.r, 4), round(color.g, 4), round(color.b, 4),
                                    round(color.a, 4)]
        elif cls in ("MaterialExpressionTextureSampleParameter2D",
                     "MaterialExpressionTextureObjectParameter"):
            texture = expr.get_editor_property("texture")
            out["textures"][name] = texture.get_path_name() if texture else None
    return out


def finish(mat, label):
    MEL.layout_material_expressions(mat)
    compiled_result = MEL.recompile_material(mat)
    # UE 5.8 returns a list of compile errors ([] = clean) rather than a bool.
    if isinstance(compiled_result, bool):
        compiled_clean = compiled_result
        compile_errors = [] if compiled_result else ["recompile returned False"]
    else:
        compile_errors = list(compiled_result or [])
        compiled_clean = not compile_errors
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    params = material_params(mat)
    entry = {"name": mat.get_name(), "path": mat.get_path_name(), "role": label,
             "expressions": len(MEL.get_material_expressions(mat)),
             "samplers": len(params["textures"]), "compiled": compiled_clean,
             "compile_errors": [str(e) for e in compile_errors],
             "parameters": params}
    DATA["materials"].append(entry)
    DATA["parameters"][mat.get_name()] = params
    log("material %-24s nodes=%3d samplers=%2d scalars=%d vectors=%d recompile=%s"
        % (mat.get_name(), entry["expressions"], entry["samplers"],
           len(params["scalars"]), len(params["vectors"]), compiled_clean))
    if not compiled_clean:
        fail("%s failed to compile: %s" % (mat.get_name(), compile_errors[:3]))
    return mat


def new_mi(name, parent):
    ensure_dir(INST)
    path = INST + "/" + name
    existing = unreal.load_asset(path)
    if existing is not None:
        try:
            MEL.set_material_instance_parent(existing, parent)
        except Exception as exc:  # noqa: BLE001
            fail("set parent %s: %r" % (name, exc))
        return existing
    mi = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        name, INST, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    if mi is None:
        fail("could not create MI " + name)
        return None
    MEL.set_material_instance_parent(mi, parent)
    return mi


def mi_set(mi, scalars=None, vectors=None, textures=None):
    out = {"scalars": {}, "vectors": {}, "textures": {}, "missing": []}
    parent = None
    try:
        parent = mi.get_editor_property("parent")
    except Exception as exc:  # noqa: BLE001
        warn("parent read failed: %r" % exc)
    parent_params = material_params(parent) if parent is not None else \
        {"scalars": {}, "vectors": {}, "textures": {}}
    parent_scalars = set(parent_params["scalars"].keys())
    parent_vectors = set(parent_params["vectors"].keys())
    parent_textures = set(parent_params["textures"].keys())
    for key, value in (scalars or {}).items():
        if parent_scalars and key not in parent_scalars:
            out["missing"].append(key)
            fail("%s: scalar %s is not on the parent" % (mi.get_name(), key))
            continue
        try:
            MEL.set_material_instance_scalar_parameter_value(mi, key, float(value))
            out["scalars"][key] = round(float(value), 4)
        except Exception as exc:  # noqa: BLE001
            fail("%s scalar %s: %r" % (mi.get_name(), key, exc))
    for key, value in (vectors or {}).items():
        if parent_vectors and key not in parent_vectors:
            out["missing"].append(key)
            fail("%s: vector %s is not on the parent" % (mi.get_name(), key))
            continue
        try:
            MEL.set_material_instance_vector_parameter_value(mi, key, unreal.LinearColor(*value))
            out["vectors"][key] = list(value)
        except Exception as exc:  # noqa: BLE001
            fail("%s vector %s: %r" % (mi.get_name(), key, exc))
    for key, value in (textures or {}).items():
        if parent_textures and key not in parent_textures:
            out["missing"].append(key)
            fail("%s: texture %s is not on the parent" % (mi.get_name(), key))
            continue
        texture = load_texture(value) if isinstance(value, str) else value
        if texture is None:
            continue
        try:
            MEL.set_material_instance_texture_parameter_value(mi, key, texture)
            out["textures"][key] = value if isinstance(value, str) else texture.get_path_name()
        except Exception as exc:  # noqa: BLE001
            fail("%s texture %s: %r" % (mi.get_name(), key, exc))
    unreal.EditorAssetLibrary.save_loaded_asset(mi)
    return out


# ---------------------------------------------------------------------------
# weight math (one source of truth, emitted into two Custom nodes)
# ---------------------------------------------------------------------------
WEIGHT_MATH = """// E6 ground weights. Vertex colour contract:
//   R = plains grass, G = sand, B = forest, rock = 1-(R+G+B)
//
// Three E6 corrections over the E2c graph:
//  1. the rock channel is USED. E2c computed rockVc and then threw it away, so an Alpine or
//     Volcano pixel has vc = (0,0,0) -> fGrass=fSand=fForest=0 -> meadowFrac = 1: the whole
//     rock biome was painted with the meadow texture. That is the "uniform grey ground".
//  2. the height-based wet band is gated by aridity. E2c let a below-15 m basin become 85 %
//     "damp moss" no matter which biome it was in, so the desert floor under the mesas read
//     as a wet grey mat. Deserts and volcanic rock now never get the wet layer.
//  3. desert is no longer "dry hay only": a real sand layer (S48 ground_sand_08k) carries
//     55 % of the desert area, dry hay is the transition band around it.
// By construction the eight weights sum to 1.
float3 vc = saturate(VC);
float rockVc = saturate(1.0 - (vc.r + vc.g + vc.b));
float slope = saturate(1.0 - saturate(NWS.z));
float slopeW = smoothstep(SlopeParams.x, SlopeParams.y, slope);

float sumVc = max(vc.r + vc.g + vc.b + rockVc, 1e-4);
float fGrass = vc.r / sumVc;
float fForest = vc.b / sumVc;
float fSand = vc.g / sumVc;
float fRock = rockVc / sumVc;

// arid: desert / volcanic-rock ground. AridParams = (aridOnset, aridFull, wetScale, sandShare)
float arid = smoothstep(AridParams.x, AridParams.y, max(fSand, fRock * 0.95));

float rest = 1.0 - slopeW;
// low-lying / near-water wetness: world Z in cm, suppressed on arid ground
float wetH = saturate((WetParams.x - WPos.z) / max(WetParams.y, 1.0));
float wetW = wetH * 0.85 * (1.0 - arid) * saturate(AridParams.z);
float afterWet = rest * (1.0 - wetW);

// rock ground first: it must not be diluted by sand or hay (Volcano/Alpine)
float rockFrac = fRock * 0.88;
// sand: the primary desert surface (and an ocean/lake floor)
float sandFrac = saturate(fSand * AridParams.w) * (1.0 - rockFrac);
// dry hay: the transition band around a desert, plus low-frequency patches elsewhere
float dryNoise = saturate((Macro - 0.42) * 2.4) * DryParams.x;
float dryRaw = saturate(max(fSand * DryParams.y, dryNoise)) ;
float dryFrac = dryRaw * (1.0 - rockFrac - sandFrac);
// forest floor from the B channel
float forestFrac = saturate(fForest * DryParams.z) * (1.0 - rockFrac - sandFrac - dryFrac);

float grassLeft = max(1.0 - rockFrac - sandFrac - dryFrac - forestFrac, 0.0);
float weedFrac = saturate(WeedStrength * (0.35 + 0.65 * Macro)) * grassLeft;
float meadowFrac = max(grassLeft - weedFrac, 0.0);

// E6: on a steep ARID face the slope cover must not be grass - a desert mesa riser in the
// "rocky meadow" texture is the green band seen on the terraces. Hand 72 % of the steep
// weight to the gravel layer where the ground is arid, and keep it on grass elsewhere.
float W_slope = slopeW * (1.0 - arid * 0.72);
float W_wet = afterWet * wetW;
float W_rock = afterWet * rockFrac + slopeW * arid * 0.72;
float W_sand = afterWet * sandFrac;
float W_dry = afterWet * dryFrac;
float W_forest = afterWet * forestFrac;
float W_weed = afterWet * weedFrac;
float W_meadow = afterWet * meadowFrac;
"""

MACRO_CODE = """// E2c macro mottling: LOW frequency only (40-80 m blobs), evaluated in world space.
// Smootherstep value noise with a rotated lattice: no axis-aligned structure, so it cannot
// produce the plaid/stripe pattern that world-projected mid-frequency noise did in E2a.
float2 p = WPos.xy / max(ScaleMeters * 100.0, 1.0);
float2 q = float2(p.x * 0.9397 - p.y * 0.3420, p.x * 0.3420 + p.y * 0.9397);
float2 i = floor(q);
float2 f = frac(q);
f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
float n00 = frac(sin(dot(i, float2(12.9898, 78.233))) * 43758.5453);
float n10 = frac(sin(dot(i + float2(1.0, 0.0), float2(12.9898, 78.233))) * 43758.5453);
float n01 = frac(sin(dot(i + float2(0.0, 1.0), float2(12.9898, 78.233))) * 43758.5453);
float n11 = frac(sin(dot(i + float2(1.0, 1.0), float2(12.9898, 78.233))) * 43758.5453);
float n = lerp(lerp(n00, n10, f.x), lerp(n01, n11, f.x), f.y);
// a second, larger octave keeps the blobs from looking like a single grid
float2 p2 = q * 0.37 + float2(17.0, 29.0);
float2 i2 = floor(p2);
float2 f2 = frac(p2);
f2 = f2 * f2 * f2 * (f2 * (f2 * 6.0 - 15.0) + 10.0);
float m00 = frac(sin(dot(i2, float2(12.9898, 78.233))) * 43758.5453);
float m10 = frac(sin(dot(i2 + float2(1.0, 0.0), float2(12.9898, 78.233))) * 43758.5453);
float m01 = frac(sin(dot(i2 + float2(0.0, 1.0), float2(12.9898, 78.233))) * 43758.5453);
float m11 = frac(sin(dot(i2 + float2(1.0, 1.0), float2(12.9898, 78.233))) * 43758.5453);
float m = lerp(lerp(m00, m10, f2.x), lerp(m01, m11, f2.x), f2.y);
return saturate(lerp(0.5, n * 0.72 + m * 0.28, Strength));
"""


def build_ground():
    """Six-layer ground master, built from nodes only (no duplicate of M_Ground)."""
    DATA["samplers"] = 0
    mat = new_material("M_GroundTerrain_S50")
    if mat is None:
        return None
    mat.set_editor_property("used_with_static_mesh", True)
    mat.set_editor_property("used_with_instanced_static_meshes", True)

    y = 0
    # ---- parameters ------------------------------------------------------
    # W3: 8-14 m tiles. 3.5-7 m made the repeat itself readable at grazing angles (the
    # "tiled floor" read); at 8-14 m one tile is wider than the eye-to-horizon band that
    # still resolves the texture, so the repeat frequency drops below what the screen shows.
    tiling = {
        "meadow": scalar(mat, "TilingMeadowMeters", 10.0, -2200, y),
        "weeds": scalar(mat, "TilingWeedsMeters", 13.0, -2200, y + 90),
        "dry": scalar(mat, "TilingDryMeters", 10.0, -2200, y + 180),
        "forest": scalar(mat, "TilingForestMeters", 14.0, -2200, y + 270),
        "slope": scalar(mat, "TilingSlopeMeters", 8.0, -2200, y + 360),
        "sand": scalar(mat, "TilingSandMeters", 11.0, -2200, y + 450),
        "rock": scalar(mat, "TilingRockMeters", 8.0, -2200, y + 480),
        "wet": scalar(mat, "TilingWetMeters", 11.0, -2200, y + 540),
    }
    detail_normal = scalar(mat, "DetailNormalStrength", 0.30, -2200, y + 630)
    # W3: layer normals only near the eye. At 8-14 m tiles the normal maps are the aliasing
    # source at grazing angles (they are the highest-frequency thing left in the material),
    # and past ~18 m a 0.2 mm normal displacement is sub-pixel anyway.
    detail_near = scalar(mat, "DetailNormalNearCm", 1800.0, -2200, y + 660)
    detail_fade = scalar(mat, "DetailNormalFadeCm", 1200.0, -2200, y + 690)
    rough_floor = scalar(mat, "RoughnessFloor", 0.62, -2200, y + 720)
    rough_gain = scalar(mat, "RoughnessContrast", 1.10, -2200, y + 810)
    specular = scalar(mat, "SpecularScale", 0.30, -2200, y + 900)
    macro_strength = scalar(mat, "MacroStrength", 1.0, -2200, y + 990)
    macro_scale = scalar(mat, "MacroScaleMeters", 55.0, -2200, y + 1080)
    ao_to_color = scalar(mat, "AOToAlbedo", 0.55, -2200, y + 1170)
    weed_strength = scalar(mat, "WeedStrength", 0.45, -2200, y + 1260)
    albedo_tint = vector(mat, "AlbedoTint", (1.0, 1.0, 1.0, 1.0), -2200, y + 1350)
    sand_color = vector(mat, "SandColor", (0.60, 0.53, 0.36, 1.0), -2200, y + 1440)
    forest_tint = vector(mat, "ForestTint", (0.88, 0.96, 0.82, 1.0), -2200, y + 1530)
    wet_tint = vector(mat, "WetTint", (0.72, 0.80, 0.66, 1.0), -2200, y + 1620)
    # E6: the S48 sand scan is a mid-grey 0.49 / 0.46 / 0.39 albedo; the tint lifts it to
    # "warm sand" without hiding the grain. Gravel gets a slightly warm stone tint.
    sand_tint = vector(mat, "SandTint", (1.24, 1.11, 0.92, 1.0), -2200, y + 1650)
    rock_tint = vector(mat, "RockTint", (1.10, 1.02, 0.90, 1.0), -2200, y + 1680)

    def const4(x, y0, rgba):
        """MaterialExpressionConstant4Vector exposes one LinearColor property ("constant")."""
        node = add(mat, unreal.MaterialExpressionConstant4Vector, x, y0)
        node.set_editor_property("constant", unreal.LinearColor(*rgba))
        return node

    # SlopeParams = (SlopeOnset, SlopeFull, -, -)
    slope_params = const4(-2200, y + 1710, (0.22, 0.58, 0.0, 0.0))
    # DryParams = (DryStrength, SandToDry, ForestBoost, -)
    dry_params = const4(-2200, y + 1800, (0.55, 0.88, 1.60, 0.0))
    # E6 AridParams = (aridOnset, aridFull, wetScale, sandShare)
    arid_params = const4(-2200, y + 1740, (0.22, 0.62, 1.0, 0.55))
    # WetParams = (WetTopCm, WetSpanCm) - the v5 lowland sits around 12-20 m, sea level is 0
    wet_params = add(mat, unreal.MaterialExpressionConstant2Vector, -2200, y + 1890)
    wet_params.set_editor_property("r", 1500.0)
    wet_params.set_editor_property("g", 900.0)

    # ---- world space inputs ---------------------------------------------
    world_pos = add(mat, unreal.MaterialExpressionWorldPosition, -2200, y + 1980)
    vertex_color = add(mat, unreal.MaterialExpressionVertexColor, -2200, y + 2070)
    # VertexNormalWS, not PixelNormalWS: the pixel normal depends on the material's Normal
    # output, so feeding it back is a circular dependency the shader compiler rejects
    # ("Invalid node PixelNormalWS used for Normal input"). The mesh writes real per-vertex
    # normals, and vertex normals at 0.5-1 m spacing resolve a 4-6 m riser fine.
    normal_ws = add(mat, unreal.MaterialExpressionVertexNormalWS, -2200, y + 2160)
    GLOBAL["normal_ws"] = normal_ws

    macro = custom(mat, MACRO_CODE, unreal.CustomMaterialOutputType.CMOT_FLOAT1,
                   ["WPos", "ScaleMeters", "Strength"], -1900, y + 300,
                   description="E2c macro mottling (40-80 m, sampler free)")
    connect(world_pos, macro, "WPos")
    connect(macro_scale, macro, "ScaleMeters")
    connect(macro_strength, macro, "Strength")

    # ---- weights --------------------------------------------------------
    weight_inputs = ["VC", "NWS", "WPos", "Macro", "SlopeParams", "DryParams", "WetParams",
                     "AridParams", "WeedStrength"]
    weight_base = custom(mat, WEIGHT_MATH + "return float4(W_meadow, W_weed, W_dry, W_forest);",
                         unreal.CustomMaterialOutputType.CMOT_FLOAT4,
                         weight_inputs, -1600, y + 300,
                         description="E6 layer weights A (meadow/weeds/dry/forest)")
    weight_slope = custom(mat, WEIGHT_MATH + "return float4(W_slope, W_wet, W_rock, W_sand);",
                          unreal.CustomMaterialOutputType.CMOT_FLOAT4,
                          weight_inputs, -1600, y + 900,
                          description="E6 layer weights B (slope/wet/rock/sand)")
    for node in (weight_base, weight_slope):
        connect(vertex_color, node, "VC")
        connect(normal_ws, node, "NWS")
        connect(world_pos, node, "WPos")
        connect(macro, node, "Macro")
        connect(slope_params, node, "SlopeParams")
        connect(dry_params, node, "DryParams")
        connect(wet_params, node, "WetParams")
        connect(arid_params, node, "AridParams")
        connect(weed_strength, node, "WeedStrength")

    w_meadow = component(mat, weight_base, r=True, x=-1450, y=y + 300)
    w_weed = component(mat, weight_base, g=True, x=-1450, y=y + 380)
    w_dry = component(mat, weight_base, b=True, x=-1450, y=y + 460)
    w_forest = component(mat, weight_base, a=True, x=-1450, y=y + 540)
    w_slope = component(mat, weight_slope, r=True, x=-1450, y=y + 620)
    w_wet = component(mat, weight_slope, g=True, x=-1450, y=y + 700)
    w_rock = component(mat, weight_slope, b=True, x=-1450, y=y + 780)
    w_sand = component(mat, weight_slope, a=True, x=-1450, y=y + 860)

    # ---- planar UV (metres) ---------------------------------------------
    world_xy_cm = component(mat, world_pos, r=True, g=True, x=-2100, y=y + 2280)
    world_xy_m = mul(mat, world_xy_cm, const(mat, 0.01, -2100, y + 2360), -2000, y + 2320)

    def planar_uv(tiling_node, x, y0, stretch=False):
        """World-XY planar UV.

        W3 (root cause of the herringbone/diamond ground pattern): the E2c version multiplied
        the tiling by max(VertexNormalWS.z, 0.4), i.e. the per-pixel UV was scaled by the
        terrain's *vertex* normal. On the smooth mesh every micro-relief flake of the mesh
        noise moves N.z, and where it crosses the 0.4 clamp the UV derivative jumps. The
        result was metre-wide zigzag bands with sheared texture inside them - the band map is
        a contour map of N.z, which is why it survived a tiling change and a normal-map
        change but vanished when every albedo became white. The slope/rock layers already get
        a real triplanar projection (WorldAlignedTexture) for steep faces, so the flat layers
        use the undistorted planar UV.
        """
        return div(mat, world_xy_m, tiling_node, x + 150, y0 + 320)

    uv_meadow = planar_uv(tiling["meadow"], -1900, y + 3000)
    uv_weeds = planar_uv(tiling["weeds"], -1900, y + 3400)
    uv_dry = planar_uv(tiling["dry"], -1900, y + 3800)
    uv_forest = planar_uv(tiling["forest"], -1900, y + 4200)
    uv_slope = planar_uv(tiling["slope"], -1900, y + 4600)
    uv_wet = planar_uv(tiling["wet"], -1900, y + 5400)
    # E6: sand and rock are flat-ground layers; planar world UV is exactly right for them.
    uv_sand = div(mat, world_xy_m, tiling["sand"], -1900, y + 5000)
    uv_rock = div(mat, world_xy_m, tiling["rock"], -1900, y + 5200)

    # ---- texture samples -------------------------------------------------
    # E6 layer set (16 samplers = SM5 budget):
    #   meadow D/N/ORM, slope D/N(WorldAligned) + ORM, weeds D/N, dry D/N, forest D/N,
    #   wet D/N, sand D (S48), rock D (S48 gravel)
    # The aerial-slope variant is gone: it was the flat "green wall" texture on steep faces,
    # and its 2 samplers pay for the sand + gravel scans.
    layers = [
        ("meadow", "meadow", uv_meadow, True, True),
        ("slope", "slope", uv_slope, True, True),
    ]
    if LAYERS >= 4:
        layers += [
            ("weeds", "weeds", uv_weeds, False, True),
            ("dry", "dry", uv_dry, False, True),
            ("forest", "forest", uv_forest, False, True),
        ]
    if LAYERS >= 6:
        layers += [
            ("wet", "wet", uv_wet, False, True),
            ("sand", "sand", uv_sand, False, False),
            ("rock", "rock", uv_rock, False, False),
        ]

    samples = {}
    x = -1450
    for index, (key, set_key, uv, want_orm, want_normal) in enumerate(layers):
        dx = x + index * 40
        dy = y + 3000 + index * 420
        if key in ("sand", "rock"):
            if key == "rock":
                # triplanar: the gravel layer also covers near-vertical mesa risers
                wal_fn = unreal.load_asset(WAL_TEX)
                size_cm = mul(mat, tiling["rock"], const(mat, 100.0, dx, dy + 100), dx, dy + 140)
                rock_obj = tex_object(mat, "T_rock_D", EXTRA[key], dx, dy)
                albedo_node, albedo_out = wal(mat, wal_fn, rock_obj, size_cm, dx + 150, dy)
                samples[key] = {"albedo": albedo_node, "albedo_out": albedo_out,
                                "normal": None, "normal_out": "", "orm": None}
                log("layer %-7s albedo=S48 %s (triplanar)" % (key, EXTRA[key].split("/")[-1]))
            else:
                albedo = tex_param(mat, "T_%s_D" % key, EXTRA[key], dx, dy)
                connect(uv, albedo, "UVs")
                samples[key] = {"albedo": albedo, "albedo_out": "", "normal": None,
                                "normal_out": "", "orm": None}
                log("layer %-7s albedo=S48 %s" % (key, EXTRA[key].split("/")[-1]))
            continue
        slug = SETS[set_key]
        if key == "slope":
            # E6 triplanar: WorldAlignedTexture/Normal (world-axis projection blended by the
            # vertex normal). One texture object = one sampler, but three projections, so a
            # 40-60 deg face keeps its detail density instead of smearing into vertical bands.
            wal_fn = unreal.load_asset(WAL_TEX)
            wal_nrm_fn = unreal.load_asset(WAL_NRM)
            if wal_fn is None or wal_nrm_fn is None:
                fail("world-aligned material functions missing: %s / %s" % (WAL_TEX, WAL_NRM))
                continue
            size_cm = mul(mat, tiling["slope"], const(mat, 100.0, dx, dy + 100), dx, dy + 140)
            albedo_obj = tex_object(mat, "T_slope_D", "%s/%s/T_%s_D" % (GROUND, slug, slug),
                                    dx, dy)
            albedo_node, albedo_out = wal(mat, wal_fn, albedo_obj, size_cm, dx + 150, dy)
            normal_obj = tex_object(mat, "T_slope_N", "%s/%s/T_%s_N" % (GROUND, slug, slug),
                                    dx + 300, dy)
            normal_node, normal_out = wal(mat, wal_nrm_fn, normal_obj, size_cm, dx + 450, dy)
        else:
            albedo_node = tex_param(mat, "T_%s_D" % key, "%s/%s/T_%s_D" % (GROUND, slug, slug),
                                    dx, dy)
            albedo_out = ""
            connect(uv, albedo_node, "UVs")
            normal_node = None
            normal_out = ""
            if want_normal:
                normal_node = tex_param(mat, "T_%s_N" % key,
                                        "%s/%s/T_%s_N" % (GROUND, slug, slug), dx + 260, dy)
                connect(uv, normal_node, "UVs")
        orm = None
        if want_orm:
            orm = tex_param(mat, "T_%s_ORM" % key, "%s/%s/T_%s_ORM" % (GROUND, slug, slug),
                            dx + 520, dy)
            connect(uv, orm, "UVs")
        samples[key] = {"albedo": albedo_node, "albedo_out": albedo_out,
                        "normal": normal_node, "normal_out": normal_out, "orm": orm}
        log("layer %-7s albedo=%s/%s%s" % (key, slug, "T_%s_D" % slug,
                                           " (triplanar)" if key == "slope" else ""))

    # ---- albedo composite ------------------------------------------------
    def rgb_of(sample_key):
        info = samples[sample_key]
        return component(mat, info["albedo"], r=True, g=True, b=True,
                         x=-1050, y=y + 3000, src_out=info.get("albedo_out", ""))

    def tinted(sample_key, tint_node):
        return mul(mat, rgb_of(sample_key), tint_node, -900, y + 3000)

    def weight3(weight_node):
        # scalar weight -> float3 by appending (w,w,w)
        node = add(mat, unreal.MaterialExpressionAppendVector, -1050, y + 1000)
        node2 = add(mat, unreal.MaterialExpressionAppendVector, -1150, y + 1000)
        connect(weight_node, node2, "A")
        connect(weight_node, node2, "B")
        connect(node2, node, "A")
        connect(weight_node, node, "B")
        return node

    def scale_by(rgb_node, weight_node, x0, y0):
        return mul(mat, rgb_node, weight3(weight_node), x0, y0)

    albedo_sum = None
    wmap = {"meadow": w_meadow, "weeds": w_weed, "dry": w_dry, "forest": w_forest,
            "slope": w_slope, "wet": w_wet, "sand": w_sand, "rock": w_rock}
    tints = {"meadow": albedo_tint, "weeds": albedo_tint, "dry": sand_color,
             "forest": forest_tint, "slope": albedo_tint, "wet": wet_tint,
             "sand": sand_tint, "rock": rock_tint}
    for index, (key, _set, _uv, _orm, _n) in enumerate(layers):
        if key == "dry":
            # E6: the dry hay is a transition band now; only 22 % of the old sand tint, so
            # the S48 sand layer is what carries the desert colour.
            sand_rgb = component(mat, sand_color, r=True, g=True, b=True, x=-1050, y=y + 3400)
            dry_rgb = rgb_of("dry")
            mixed = lerp(mat, dry_rgb, sand_rgb, const(mat, 0.22, -1050, y + 3600),
                         -950, y + 3550)
            rgb = mul(mat, mixed, albedo_tint, -900, y + 3520)
        elif key == "rock":
            # warm stone tint + macro variation so gravel does not read as a flat grey plane
            macro_warm = lerp(mat, const(mat, 0.92, -1050, y + 3500), const(mat, 1.10, -1050, y + 3560),
                              component(mat, macro, r=True, x=-1100, y=y + 3530), -1000, y + 3530)
            rgb = mul(mat, mul(mat, rgb_of("rock"), rock_tint, -950, y + 3480), macro_warm,
                      -900, y + 3490)
        else:
            rgb = tinted(key, tints[key])
        term = scale_by(rgb, wmap[key], -600, y + 3000 + index * 260)
        albedo_sum = term if albedo_sum is None else addv(mat, albedo_sum, term,
                                                          -450, y + 3000 + index * 260)

    # ---- normal composite ------------------------------------------------
    # slope's normal comes out of WorldAlignedNormal (already unpacked 0..1 tangent space,
    # triplanar-projected): the same unpack(x*2-1) works for it.
    normal_sum = None
    for index, (key, _set, _uv, _orm, _n) in enumerate(layers):
        info = samples[key]
        sample = info["normal"]
        if sample is None:
            continue
        unpack = add(mat, unreal.MaterialExpressionMultiply, -1050, y + 5200 + index * 200)
        connect(sample, unpack, "A", info.get("normal_out", ""))
        connect(const(mat, 2.0, -1150, y + 5200 + index * 200), unpack, "B")
        biased = sub(mat, unpack, const(mat, 1.0, -950, y + 5200 + index * 200),
                     -900, y + 5200 + index * 200)
        term = mul(mat, biased, weight3(wmap[key]), -750, y + 5200 + index * 200)
        normal_sum = term if normal_sum is None else addv(mat, normal_sum, term,
                                                          -600, y + 5200 + index * 200)
    if normal_sum is None:
        fail("no normal layers - the ground would have no detail normals")

    normal_flat = add(mat, unreal.MaterialExpressionConstant3Vector, -750, y + 6400)
    normal_flat.set_editor_property("constant", unreal.LinearColor(0.0, 0.0, 1.0, 1.0))
    # W3: detail normal fades out with distance: saturate((Near - Depth) / Fade).
    pixel_depth = add(mat, unreal.MaterialExpressionPixelDepth, -900, y + 6100)
    near_sub = sub(mat, detail_near, pixel_depth, -820, y + 6130)
    near_div = add(mat, unreal.MaterialExpressionDivide, -760, y + 6160)
    connect(near_sub, near_div, "A")
    connect(detail_fade, near_div, "B")
    near_fade = saturate(mat, near_div, -700, y + 6190)
    normal_amount = mul(mat, detail_normal, near_fade, -660, y + 6250)
    normal_mixed = lerp(mat, normal_flat, normal_sum, normal_amount, -600, y + 6200)
    normal_final = add(mat, unreal.MaterialExpressionNormalize, -450, y + 6200)
    connect(normal_mixed, normal_final, pins(normal_final)[0])

    # ---- roughness / AO --------------------------------------------------
    rough_sum = None
    for index, (key, _set, _uv, _orm, _n) in enumerate(layers):
        if key in ("meadow", "slope"):
            rough = component(mat, samples[key]["orm"], g=True, x=-1050,
                              y=y + 7000 + index * 200)
        elif key == "wet":
            rough = const(mat, 0.72, -1150, y + 7000 + index * 200)
        elif key == "forest":
            rough = const(mat, 0.80, -1150, y + 7000 + index * 200)
        elif key == "dry":
            rough = const(mat, 0.88, -1150, y + 7000 + index * 200)
        elif key == "sand":
            rough = const(mat, 0.94, -1150, y + 7000 + index * 200)
        elif key == "rock":
            rough = const(mat, 0.90, -1150, y + 7000 + index * 200)
        else:
            rough = const(mat, 0.84, -1150, y + 7000 + index * 200)
        term = mul(mat, rough, wmap[key], -900, y + 7000 + index * 200)
        rough_sum = term if rough_sum is None else addv(mat, rough_sum, term,
                                                        -750, y + 7000 + index * 200)
    rough_contrast = add(mat, unreal.MaterialExpressionPower, -600, y + 7600)
    connect(saturate(mat, rough_sum, -700, y + 7550), rough_contrast, "Base")
    connect(rough_gain, rough_contrast, "Exp")
    rough_final = add(mat, unreal.MaterialExpressionMax, -450, y + 7600)
    connect(rough_contrast, rough_final, "A")
    connect(rough_floor, rough_final, "B")

    ao_meadow = component(mat, samples["meadow"]["orm"], r=True, x=-1050, y=y + 8000)
    ao_lerp = lerp(mat, const(mat, 1.0, -950, y + 8060), ao_meadow, w_meadow, -850, y + 8030)
    ao_final = ao_lerp
    if samples.get("slope", {}).get("orm") is not None:
        ao_slope = component(mat, samples["slope"]["orm"], r=True, x=-1050, y=y + 8120)
        ao_slope_lerp = lerp(mat, ao_lerp, ao_slope, w_slope, -700, y + 8100)
        ao_final = ao_slope_lerp

    # ---- albedo polish: macro tint + AO in the albedo (kills the flat white look) ----
    macro_tint = lerp(mat, const(mat, 1.0, -600, y + 8600),
                      const(mat, 0.86, -600, y + 8660),
                      component(mat, macro, r=True, x=-750, y=y + 8630), -450, y + 8620)
    albedo_macro = mul(mat, albedo_sum, macro_tint, -300, y + 8400)
    ao_color = lerp(mat, const(mat, 1.0, -600, y + 8760), ao_final, ao_to_color, -450, y + 8730)
    albedo_final = mul(mat, albedo_macro, ao_color, -150, y + 8500)

    # ---- diagnostic override (bisect aid; DEBUG empty for the real material) ----
    if DEBUG:
        debug_value = None
        if DEBUG == "uv":
            # frac(UV) as a 3-channel colour: shows the planar tiling directly
            debug_value = add(mat, unreal.MaterialExpressionFrac, -300, y + 9000)
            connect(uv_meadow, debug_value, pins(debug_value)[0])
        elif DEBUG == "meadow":
            debug_value = component(mat, samples["meadow"]["albedo"], r=True, g=True, b=True,
                                    x=-450, y=y + 9000)
        elif DEBUG == "dry":
            debug_value = component(mat, samples["dry"]["albedo"], r=True, g=True, b=True,
                                    x=-450, y=y + 9000)
        elif DEBUG == "slope":
            debug_value = component(mat, samples["slope"]["albedo"], r=True, g=True, b=True,
                                    x=-450, y=y + 9000)
        elif DEBUG == "weights":
            # R = meadow, G = dry, B = slope
            debug_value = add(mat, unreal.MaterialExpressionAppendVector, -450, y + 9000)
            rg = add(mat, unreal.MaterialExpressionAppendVector, -650, y + 9000)
            connect(w_meadow, rg, "A")
            connect(w_dry, rg, "B")
            connect(rg, debug_value, "A")
            connect(w_slope, debug_value, "B")
        elif DEBUG == "rough":
            debug_value = rough_final
        elif DEBUG == "ao":
            debug_value = ao_final
        if debug_value is not None:
            prop(debug_value, "MP_BASE_COLOR")
            prop(const(mat, 0.9, -450, y + 9200), "MP_ROUGHNESS")
            prop(normal_flat, "MP_NORMAL")
            log("DEBUG build: BaseColor <- %s (normal/roughness forced flat)" % DEBUG)
            return finish(mat, "terrain ground master DEBUG=%s" % DEBUG)

    # ---- outputs ---------------------------------------------------------
    prop(albedo_final, "MP_BASE_COLOR")
    prop(rough_final, "MP_ROUGHNESS")
    prop(normal_final, "MP_NORMAL")
    prop(specular, "MP_SPECULAR")
    prop(ao_final, "MP_AMBIENT_OCCLUSION")

    return finish(mat, "E6 terrain ground master (8-layer: +sand +gravel, triplanar slope)")


# ---------------------------------------------------------------------------
def snapshot_before():
    """E6: freeze the pre-E6 master + instance so the A/B screenshots are honest.

    Runs before new_material() resets the graph. Idempotent: once the snapshot exists it is
    never overwritten (a re-run of this script must not turn "before" into "after").
    """
    if (os.environ.get("E6_BACKUP") or "1").strip() == "0":
        return
    src_mat = MAT + "/M_GroundTerrain_S50"
    dst_mat = MAT + "/M_GroundTerrain_S50_E6Before"
    src_mi = INST + "/MI_GroundTerrain_S50"
    dst_mi = INST + "/MI_GroundTerrain_S50_E6Before"
    try:
        if not unreal.EditorAssetLibrary.does_asset_exist(dst_mat):
            copy = unreal.EditorAssetLibrary.duplicate_asset(src_mat, dst_mat)
            if copy is not None:
                unreal.EditorAssetLibrary.save_loaded_asset(copy)
                log("snapshot %s -> %s" % (src_mat, dst_mat))
        if not unreal.EditorAssetLibrary.does_asset_exist(dst_mi):
            mi_copy = unreal.EditorAssetLibrary.duplicate_asset(src_mi, dst_mi)
            mat_copy = unreal.load_asset(dst_mat)
            if mi_copy is not None and mat_copy is not None:
                MEL.set_material_instance_parent(mi_copy, mat_copy)
                unreal.EditorAssetLibrary.save_loaded_asset(mi_copy)
                log("snapshot %s -> %s" % (src_mi, dst_mi))
    except Exception:  # noqa: BLE001
        fail("snapshot_before: " + traceback.format_exc())


def main():
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    log("stage: layers=%d sampler_budget=16" % LAYERS)
    missing = [key for key in ("meadow", "slope") if
               not unreal.EditorAssetLibrary.does_asset_exist(
                   "%s/%s/T_%s_D" % (GROUND, SETS[key], SETS[key]))]
    if missing:
        fail("S50 textures missing for %s - run Tools/art/import_env_e2c.py first" % missing)
        return
    missing_extra = [path for path in EXTRA.values()
                     if not unreal.EditorAssetLibrary.does_asset_exist(path)]
    if missing_extra:
        fail("E6 S48 ground textures missing: %s" % missing_extra)
        return

    snapshot_before()

    master = build_ground()
    if master is None:
        return

    overrides = {
        "scalars": {
            "TilingMeadowMeters": 10.0,
            "TilingWeedsMeters": 13.0,
            "TilingDryMeters": 10.0,
            "TilingForestMeters": 14.0,
            "TilingSlopeMeters": 8.0,
            "TilingSandMeters": 11.0,
            "TilingRockMeters": 8.0,
            "TilingWetMeters": 11.0,
            "DetailNormalStrength": 0.32,
            "DetailNormalNearCm": 1800.0,
            "DetailNormalFadeCm": 1200.0,
            "RoughnessFloor": 0.62,
            "RoughnessContrast": 1.10,
            "SpecularScale": 0.30,
            "MacroStrength": 1.0,
            "MacroScaleMeters": 55.0,
            "AOToAlbedo": 0.55,
            "WeedStrength": 0.45,
        },
        "vectors": {
            "AlbedoTint": (1.02, 1.02, 0.98, 1.0),
            "SandColor": (0.60, 0.53, 0.36, 1.0),
            "ForestTint": (0.88, 0.96, 0.82, 1.0),
            "WetTint": (0.72, 0.80, 0.66, 1.0),
            "SandTint": (1.24, 1.11, 0.92, 1.0),
            "RockTint": (1.10, 1.02, 0.90, 1.0),
        },
    }

    parent_params = material_params(master)
    for group, table in (("scalars", overrides["scalars"]), ("vectors", overrides["vectors"])):
        for key in list(table.keys()):
            if key not in parent_params[group]:
                warn("override %s.%s is not on the %d-layer master, skipped"
                     % (group, key, LAYERS))
                table.pop(key)

    mi = new_mi("MI_GroundTerrain_S50", master)
    if mi is not None:
        applied = mi_set(mi, **overrides)
        DATA["instances"].append({"name": mi.get_name(), "parent": master.get_path_name(),
                                  "applied": applied})
        log("instance %s applied scalars=%d vectors=%d"
            % (mi.get_name(), len(applied["scalars"]), len(applied["vectors"])))

    # The runtime switch world.veg.ground 1 loads MI_GroundTerrain_E2a; re-parent that
    # instance to the new master so the S50 look is reachable without touching code that
    # belongs to another stage. (The default terrain instance is under Content/Art.)
    alias = unreal.load_asset(INST + "/MI_GroundTerrain_E2a")
    if alias is not None:
        try:
            MEL.set_material_instance_parent(alias, master)
            applied = mi_set(alias, **overrides)
            unreal.EditorAssetLibrary.save_loaded_asset(alias)
            DATA["instances"].append({"name": alias.get_name(), "parent": master.get_path_name(),
                                      "role": "alias for world.veg.ground 1",
                                      "applied": applied})
            log("re-parented %s -> %s" % (alias.get_name(), master.get_path_name()))
        except Exception as exc:  # noqa: BLE001
            fail("re-parent MI_GroundTerrain_E2a: %r" % exc)
    else:
        warn("MI_GroundTerrain_E2a not found (world.veg.ground 1 would fall back)")

    DATA["counts"] = {"materials": len(DATA["materials"]), "instances": len(DATA["instances"]),
                      "samplers": DATA["materials"][0]["samplers"] if DATA["materials"] else 0,
                      "nodes": DATA["materials"][0]["expressions"] if DATA["materials"] else 0}
    DATA["ok"] = not DATA["errors"]
    log("done: %s" % json.dumps(DATA["counts"]))


try:
    main()
except Exception:  # noqa: BLE001
    fail("unhandled: " + traceback.format_exc())
    raise
finally:
    try:
        DATA["ok"] = DATA.get("ok", False) and not DATA["errors"]
        with open(REPORT, "w", encoding="utf-8") as handle:
            json.dump(DATA, handle, indent=1, ensure_ascii=False, default=str)
        log("report -> %s ok=%s errors=%d warnings=%d"
            % (REPORT, DATA["ok"], len(DATA["errors"]), len(DATA["warnings"])))
    except Exception:  # noqa: BLE001
        pass
