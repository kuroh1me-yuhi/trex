"""world - E2a: environment material masters + MPC_Wind.

Creates (idempotent - masters are rebuilt from scratch, MIs are re-parented and re-valued):

  /Game/Environment/Materials/MPC_Wind            WindDirection(vect) Strength Speed Gust TimeOffset
  /Game/Environment/Materials/M_VegCard_Master    Masked/TwoSided foliage card + WPO wind
  /Game/Environment/Materials/M_VegCard_Impostor  Unlit/Masked 4-view yaw impostor
  /Game/Environment/Materials/M_GroundTerrain     duplicate(M_Ground) + detail normal + macro
                                                  variation + view-dependent tiling, all as params
  /Game/Environment/Materials/M_Rock_Master       PBR, world-aligned (WorldAlignedTexture fn)
  /Game/Environment/Materials/M_Bark_Master       PBR, world-aligned
  /Game/Environment/Materials/Instances/MI_*      one MI per master + one per baked card

Ground contract: M_GroundTerrain is a DUPLICATE of /Game/Art/Materials/M_Ground with nodes
appended, so the existing vertex-colour logic is preserved exactly:
  R = plains grass, G = sand, B = forest green, rock = implicit 1-(R+G+B), A = 1.0
(The brief said "A = height"; the shipping C++ FFactoryTerrainMeshBuilder::MakeVertexColor
writes A = 1.0 and rock = 1-R-G-B. The code wins - changing the contract would shift the
look of every existing terrain mesh. See the E2a report, "顶点色契约" section.)

M_Ground itself is NOT modified (it lives under Content/Art, off limits), so existing
terrain keeps MI_GroundTerrain and no save game is affected. E2b swaps in
MI_GroundTerrain_E2a when it takes over the terrain.

Run (full editor; material compile + asset save need it):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
      -ExecutePythonScript=Tools/art/make_env_materials_e2a.py -unattended -nullrhi -nosplash -stdout

  E2A_MAT_STAGE=veg|surface|all   (default all)
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
MAT = "/Game/Environment/Materials"
INST = MAT + "/Instances"
TEX = "/Game/Environment/Textures"
HD_TEX = "/Game/Realistic/Materials/HD/Textures"   # existing 4K PBR sets (read-only reuse)
CARDS = "/Game/Environment/Cards"
REPORT = PROJECT_DIR + "/build/e2a/material_report.json"

STAGE = (os.environ.get("E2A_MAT_STAGE") or "all").strip().lower()

DATA = {"stage": STAGE, "materials": [], "instances": [], "mpc": {}, "errors": [],
        "warnings": [], "parameters": {}, "flags": {}, "wpo": {}, "notes": [], "ok": False}

WAL_TEX = "/Engine/Functions/Engine_MaterialFunctions01/Texturing/WorldAlignedTexture.WorldAlignedTexture"
WAL_NRM = "/Engine/Functions/Engine_MaterialFunctions01/Texturing/WorldAlignedNormal.WorldAlignedNormal"

MEL = unreal.MaterialEditingLibrary

CARD_SLUGS = {
    # slug: (wind strength cm, wind freq Hz) - BAKED_CARDS.md section 7
    "baked_grass_gm01_tall": (3.0, 1.1),
    "baked_grass_gm01_mid": (2.5, 1.1),
    "baked_grass_gm01_large": (1.5, 1.4),
    "baked_grass_gm02_e": (3.0, 1.1),
    "baked_fern_02_b": (5.5, 0.35),
    "baked_celandine_01_c": (2.5, 0.9),
    "baked_shrub_01_a": (4.0, 0.5),
}

ATLAS_UV_CODE = """// E2a card atlas: select one cell of a Cols x Rows atlas from a 0..1 quad UV.
float2 uv = UV;
float cols = max(Cols, 1.0);
float rows = max(Rows, 1.0);
float index = clamp(Index, 0.0, cols * rows - 1.0);
float col = fmod(index, cols);
float row = floor(index / cols);
return uv * float2(1.0 / cols, 1.0 / rows) + float2(col / cols, row / rows);"""

MACRO_NOISE_CODE = """// E2a macro variation, second scale. Sampler-free: the terrain material is already at 15
// texture samplers (M_Ground binds 13), so a second macro sample would hit the SM5 limit of 16.
// Smooth value noise over world XY; tiling is driven by ScaleB (cm).
float2 p = WorldPos.xy / max(ScaleB, 1.0);
float2 i = floor(p);
float2 f = frac(p);
f = f * f * (3.0 - 2.0 * f);
float n00 = frac(sin(dot(i, float2(12.9898, 78.233))) * 43758.5453);
float n10 = frac(sin(dot(i + float2(1.0, 0.0), float2(12.9898, 78.233))) * 43758.5453);
float n01 = frac(sin(dot(i + float2(0.0, 1.0), float2(12.9898, 78.233))) * 43758.5453);
float n11 = frac(sin(dot(i + float2(1.0, 1.0), float2(12.9898, 78.233))) * 43758.5453);
return lerp(lerp(n00, n10, f.x), lerp(n01, n11, f.x), f.y);"""

IMPOSTOR_UV_CODE = """// E2a impostor: pick one of Cols x Rows yaw views.// UseCameraYaw > 0.5 drives the segment from the camera->surface azimuth, else Index.
float2 uv = UV;
float cols = max(Cols, 1.0);
float rows = max(Rows, 1.0);
float idx = Index;
if (UseCameraYaw > 0.5)
{
    float2 d = normalize(CameraVector.xy + float2(1e-5, 0.0));
    float yaw = atan2(d.y, d.x);                             // -pi..pi
    idx = floor(frac(yaw / 6.2831853 + 0.75) * cols);        // 0..cols-1 yaw quadrants
}
idx = clamp(idx, 0.0, cols * rows - 1.0);
float col = fmod(idx, cols);
float row = floor(idx / cols);
return uv * float2(1.0 / cols, 1.0 / rows) + float2(col / cols, row / rows);"""


def log(msg):
    text = "E2A_MAT " + str(msg)
    print(text)
    unreal.log(text)


def fail(msg):
    DATA["errors"].append(str(msg))
    text = "E2A_MAT ERROR " + str(msg)
    print(text)
    unreal.log_warning(text)


def warn(msg):
    DATA["warnings"].append(str(msg))
    text = "E2A_MAT WARN " + str(msg)
    print(text)
    unreal.log_warning(text)


# ---------------------------------------------------------------------------
# graph helpers
# ---------------------------------------------------------------------------
def add(mat, cls, x=0, y=0):
    node = MEL.create_material_expression(mat, cls, x, y)
    if node is None:
        raise RuntimeError("create_material_expression failed for %s" % cls)
    return node


def pins(node):
    return [str(n) for n in MEL.get_material_expression_input_names(node)]


def outs(node):
    return [str(n) for n in MEL.get_material_expression_output_names(node)]


def connect(src, dst, dst_input=None, src_out=""):
    if dst_input is None:
        dst_input = pins(dst)[0]
    if not MEL.connect_material_expressions(src, src_out, dst, dst_input):
        raise RuntimeError("connect %s -> %s.%s failed"
                           % (getattr(src, "get_name", lambda: src)(), dst.get_name(), dst_input))
    return dst


def prop(expr, material_property, out=""):
    if not MEL.connect_material_property(expr, out, material_property):
        raise RuntimeError("connect_material_property %s.%s failed" % (expr.get_name(), out))


def scalar(mat, name, value, x, y):
    node = add(mat, unreal.MaterialExpressionScalarParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", float(value))
    return node


def vector(mat, name, rgba, x, y):
    node = add(mat, unreal.MaterialExpressionVectorParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", unreal.LinearColor(*rgba))
    return node


def tex_param(mat, name, texture_path, x, y, sampler=None):
    texture = load_texture(texture_path, required=name in ("BaseColorTex", "AlphaTex",
                                                          "NormalTex", "BendTex", "AtlasTex"))
    node = add(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    node.set_editor_property("parameter_name", name)
    if texture is not None:
        node.set_editor_property("texture", texture)
    if sampler is not None:
        node.set_editor_property("sampler_type", sampler)
    return node


def tex_object(mat, name, texture_path, x, y):
    texture = load_texture(texture_path)
    node = add(mat, unreal.MaterialExpressionTextureObjectParameter, x, y)
    node.set_editor_property("parameter_name", name)
    if texture is not None:
        node.set_editor_property("texture", texture)
    return node


def const(mat, value, x, y):
    node = add(mat, unreal.MaterialExpressionConstant, x, y)
    node.set_editor_property("r", float(value))
    return node


def two_vector(mat, a, b, x, y):
    node = add(mat, unreal.MaterialExpressionConstant2Vector, x, y)
    node.set_editor_property("r", float(a))
    node.set_editor_property("g", float(b))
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


def component(mat, src, r=False, g=False, b=False, a=False, x=0, y=0):
    node = add(mat, unreal.MaterialExpressionComponentMask, x, y)
    node.set_editor_property("r", r)
    node.set_editor_property("g", g)
    node.set_editor_property("b", b)
    node.set_editor_property("a", a)
    connect(src, node, pins(node)[0])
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


def world_aligned(mat, function, texture_object, size_cm, x, y, output=None):
    node = add(mat, unreal.MaterialExpressionMaterialFunctionCall, x, y)
    node.set_editor_property("material_function", function)
    available = pins(node)
    if "TextureObject" in available:
        connect(texture_object, node, "TextureObject")
    if "TextureSize" in available:
        connect(size_cm, node, "TextureSize")
    if output is None:
        names = outs(node)
        output = "XYZ Texture" if "XYZ Texture" in names else (names[0] if names else "")
    return node, output


def mpc_node(mat, collection, name, x, y):
    node = add(mat, unreal.MaterialExpressionCollectionParameter, x, y)
    node.set_editor_property("collection", collection)
    node.set_editor_property("parameter_name", name)
    return node


# ---------------------------------------------------------------------------
# asset plumbing
# ---------------------------------------------------------------------------
def ensure_dir(path):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        unreal.EditorAssetLibrary.make_directory(path)


def list_assets(path, recursive=False):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        return []
    return sorted(set(unreal.EditorAssetLibrary.list_assets(path, recursive=recursive,
                                                           include_folder=False) or []))


def load_texture(path, required=True):
    asset = unreal.load_asset(path)
    if not isinstance(asset, unreal.Texture2D):
        if required:
            fail("texture missing: " + path)
        return None
    return asset


def new_material(name):
    """Master materials are rebuilt from scratch every run: deterministic, idempotent."""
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


def rebuild_ground_duplicate():
    """Delete + re-duplicate so the asset always matches M_Ground exactly, then append.

    M_GroundTerrain is created by this script only, so deleting it is safe; a partial
    previous run would otherwise leave a half-wired graph behind.
    """
    target = MAT + "/M_GroundTerrain"
    if unreal.EditorAssetLibrary.does_asset_exist(target):
        unreal.EditorAssetLibrary.delete_asset(target)
        log("deleted previous M_GroundTerrain for a clean re-duplicate")
    asset = unreal.EditorAssetLibrary.duplicate_asset("/Game/Art/Materials/M_Ground", target)
    if asset is None:
        fail("duplicate M_Ground -> M_GroundTerrain failed")
    return asset


def material_params(mat):
    out = {"scalars": {}, "vectors": {}, "textures": {}, "switches": {}}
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
        elif cls in ("MaterialExpressionStaticSwitchParameter", "MaterialExpressionStaticSwitch"):
            out["switches"][name] = str(expr.get_editor_property("default_value"))
    return out


def set_flags(mat, blend=None, two_sided=None, clip=None, unlit=False, shadow_two_sided=None):
    applied = {}
    pairs = [("blend_mode", blend), ("two_sided", two_sided),
             ("opacity_mask_clip_value", clip),
             ("used_with_static_mesh", True),
             ("used_with_instanced_static_meshes", True)]
    if unlit:
        pairs.append(("shading_model", unreal.MaterialShadingModel.MSM_UNLIT))
    for key, value in pairs:
        if value is None:
            continue
        try:
            mat.set_editor_property(key, value)
            applied[key] = str(value)
        except Exception as exc:  # noqa: BLE001
            warn("%s.%s not set: %r" % (mat.get_name(), key, exc))
    if shadow_two_sided is not None:
        # The editor property is "Cast Shadow as Two Sided". Its python name moved between
        # versions; if none of the candidates exist, the UE default for a two-sided material
        # is already OFF, which is what E2a wants - say so instead of silently skipping.
        for candidate in ("cast_shadow_as_two_sided", "cast_shadow_as_two_sided_flag",
                          "bcast_shadow_as_two_sided", "shadow_two_sided"):
            try:
                mat.set_editor_property(candidate, bool(shadow_two_sided))
                applied["cast_shadow_as_two_sided"] = "%s=%s" % (candidate, shadow_two_sided)
                break
            except Exception:  # noqa: BLE001
                continue
        else:
            applied["cast_shadow_as_two_sided"] = "default(off)"
    return applied


def finish(mat, label):
    MEL.layout_material_expressions(mat)
    compiled = MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    params = material_params(mat)
    entry = {"name": mat.get_name(), "path": mat.get_path_name(), "role": label,
             "expressions": len(MEL.get_material_expressions(mat)),
             "compiled": bool(compiled), "parameters": params}
    DATA["materials"].append(entry)
    DATA["parameters"][mat.get_name()] = params
    log("material %-22s nodes=%3d scalars=%d vectors=%d textures=%d recompile=%s"
        % (mat.get_name(), entry["expressions"], len(params["scalars"]),
           len(params["vectors"]), len(params["textures"]), compiled))
    return mat


def new_mi(name, parent):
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


def mi_set(mi, scalars=None, vectors=None, textures=None, quiet=False):
    out = {"scalars": {}, "vectors": {}, "textures": {}}
    for key, value in (scalars or {}).items():
        try:
            MEL.set_material_instance_scalar_parameter_value(mi, key, float(value))
            out["scalars"][key] = round(float(value), 4)
        except Exception as exc:  # noqa: BLE001
            fail("%s scalar %s: %r" % (mi.get_name(), key, exc))
    for key, value in (vectors or {}).items():
        try:
            MEL.set_material_instance_vector_parameter_value(mi, key, unreal.LinearColor(*value))
            out["vectors"][key] = list(value)
        except Exception as exc:  # noqa: BLE001
            fail("%s vector %s: %r" % (mi.get_name(), key, exc))
    missing = []
    for key, value in (textures or {}).items():
        if value is None:
            missing.append(key)
            continue
        try:
            MEL.set_material_instance_texture_parameter_value(mi, key, value)
            out["textures"][key] = value.get_path_name()
        except Exception as exc:  # noqa: BLE001
            fail("%s texture %s: %r" % (mi.get_name(), key, exc))
    if missing and not quiet:
        warn("%s: textures not found for %s" % (mi.get_name(), missing))
    unreal.EditorAssetLibrary.save_loaded_asset(mi)
    row = {"name": mi.get_name(), "path": mi.get_path_name(),
           "parent": mi.get_editor_property("parent").get_path_name()
           if mi.get_editor_property("parent") else None,
           "values": out, "missing_textures": missing}
    for existing in reversed(DATA["instances"]):
        if existing["name"] == row["name"]:
            existing["values"]["scalars"].update(row["values"]["scalars"])
            existing["values"]["vectors"].update(row["values"]["vectors"])
            existing["values"]["textures"].update(row["values"]["textures"])
            existing["missing_textures"] = sorted(
                set(existing.get("missing_textures") or []) | set(missing))
            break
    else:
        DATA["instances"].append(row)
    return mi


# ---------------------------------------------------------------------------
# MPC_Wind
# ---------------------------------------------------------------------------
def build_mpc():
    path = MAT + "/MPC_Wind"
    collection = unreal.load_asset(path)
    if collection is None:
        collection = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            "MPC_Wind", MAT, unreal.MaterialParameterCollection,
            unreal.MaterialParameterCollectionFactoryNew())
    if collection is None:
        fail("could not create MPC_Wind")
        return None
    scalars = [("Strength", 1.0), ("Speed", 1.0), ("Gust", 0.35), ("TimeOffset", 0.0)]
    vectors = [("WindDirection", (1.0, 0.0, 0.0, 0.0))]
    scalar_entries = []
    for name, value in scalars:
        item = unreal.CollectionScalarParameter()
        item.set_editor_property("parameter_name", name)
        item.set_editor_property("default_value", float(value))
        scalar_entries.append(item)
    vector_entries = []
    for name, value in vectors:
        item = unreal.CollectionVectorParameter()
        item.set_editor_property("parameter_name", name)
        item.set_editor_property("default_value", unreal.LinearColor(*value))
        vector_entries.append(item)
    collection.set_editor_property("scalar_parameters", scalar_entries)
    collection.set_editor_property("vector_parameters", vector_entries)
    unreal.EditorAssetLibrary.save_loaded_asset(collection)
    DATA["mpc"] = {"path": collection.get_path_name(),
                   "scalars": {n: v for n, v in scalars},
                   "vectors": {n: list(v) for n, v in vectors}}
    log("MPC %s scalars=%s vectors=%s" % (collection.get_path_name(), scalars, vectors))
    return collection


# ---------------------------------------------------------------------------
# M_VegCard_Master
# ---------------------------------------------------------------------------
def build_veg_card(collection):
    mat = new_material("M_VegCard_Master")
    if mat is None:
        return None
    try:
        flags = set_flags(mat, blend=unreal.BlendMode.BLEND_MASKED, two_sided=True, clip=0.4,
                          shadow_two_sided=False)
        DATA["flags"][mat.get_name()] = flags

        base_tex = tex_param(mat, "BaseColorTex", CARDS + "/T_baked_grass_gm01_tall_D", -2200, -900,
                             sampler=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
        alpha_tex = tex_param(mat, "AlphaTex", CARDS + "/T_baked_grass_gm01_tall_A", -2200, -500,
                              sampler=unreal.MaterialSamplerType.SAMPLERTYPE_GRAYSCALE)
        normal_tex = tex_param(mat, "NormalTex", CARDS + "/T_baked_grass_gm01_tall_N", -2200, -100,
                               sampler=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        bend_tex = tex_param(mat, "BendTex", CARDS + "/T_baked_grass_gm01_tall_B", -2200, 300,
                             sampler=unreal.MaterialSamplerType.SAMPLERTYPE_GRAYSCALE)

        cols = scalar(mat, "AtlasCols", 2.0, -2600, 600)
        rows = scalar(mat, "AtlasRows", 2.0, -2600, 720)
        index = scalar(mat, "AtlasIndex", 0.0, -2600, 840)
        uv0 = add(mat, unreal.MaterialExpressionTextureCoordinate, -2800, 600)
        atlas = custom(mat, ATLAS_UV_CODE, unreal.CustomMaterialOutputType.CMOT_FLOAT2,
                       ["UV", "Cols", "Rows", "Index"], -2400, 600, "E2a card atlas cell")
        connect(uv0, atlas, "UV")
        connect(cols, atlas, "Cols")
        connect(rows, atlas, "Rows")
        connect(index, atlas, "Index")
        for node in (base_tex, alpha_tex, normal_tex, bend_tex):
            connect(atlas, node, "UVs")

        tint = vector(mat, "Tint", (1.0, 1.0, 1.0, 1.0), -2200, -1200)
        tinted = mul(mat, base_tex, tint, -1700, -900)
        prop(component(mat, tinted, r=True, g=True, b=True, x=-1500, y=-900),
             unreal.MaterialProperty.MP_BASE_COLOR)
        # v3: the mask comes from the ALBEDO's own alpha. BAKED_CARDS.md defines albedo as
        # RGBA straight alpha ("RGB dilated 6 px") and the separate alpha.png as a convenience
        # copy; sampling the standalone grayscale map left OpacityMask == 1 (solid quads), so
        # the atlas texture is now the single source of truth for the silhouette.
        prop(component(mat, base_tex, a=True, x=-1500, y=-500),
             unreal.MaterialProperty.MP_OPACITY_MASK)
        prop(normal_tex, unreal.MaterialProperty.MP_NORMAL, "RGB")
        prop(scalar(mat, "Roughness", 0.85, -1500, -100),
             unreal.MaterialProperty.MP_ROUGHNESS)

        # ---- WPO wind (MPC phase + bend mask, base of the card pinned) -------
        wind_strength = scalar(mat, "WindStrength", 3.0, -2400, 1200)
        wind_freq = scalar(mat, "WindFreq", 1.1, -2400, 1320)
        mpc_strength = mpc_node(mat, collection, "Strength", -2400, 1440)
        mpc_gust = mpc_node(mat, collection, "Gust", -2400, 1560)
        mpc_offset = mpc_node(mat, collection, "TimeOffset", -2400, 1680)
        mpc_dir = mpc_node(mat, collection, "WindDirection", -2400, 1800)

        world_pos = add(mat, unreal.MaterialExpressionWorldPosition, -2800, 1200)
        spatial = mul(mat, component(mat, world_pos, r=True, g=True, x=-2600, y=1200),
                      two_vector(mat, 0.37, 0.53, -2800, 1400), -2400, 1200)
        spatial = mul(mat, spatial, const(mat, 0.01, -2400, 1350), -2200, 1200)

        time = add(mat, unreal.MaterialExpressionTime, -2800, 1600)
        freq_phase = mul(mat, mul(mat, time, wind_freq, -2400, 1600),
                         const(mat, 6.2831853, -2600, 1750), -2200, 1600)
        phase = addv(mat, addv(mat, freq_phase, mpc_offset, -2000, 1600), spatial, -1800, 1600)
        wobble = add(mat, unreal.MaterialExpressionSine, -1500, 1800)
        connect(mul(mat, phase, const(mat, 0.23, -1700, 1850), -1600, 1800), wobble)
        wobbled = addv(mat, phase, mul(mat, wobble, const(mat, 1.7, -1500, 1950), -1300, 1800),
                       -1100, 1600)
        osc = add(mat, unreal.MaterialExpressionSine, -900, 1600)
        connect(wobbled, osc)

        bend = component(mat, bend_tex, r=True, x=-1800, y=300)
        bend_pow = add(mat, unreal.MaterialExpressionPower, -1500, 300)
        connect(bend, bend_pow, "Base")
        connect(const(mat, 1.5, -1600, 420), bend_pow, "Exp")

        gust_mix = addv(mat, const(mat, 0.35, -1800, 1500),
                        mul(mat, mpc_gust, const(mat, 0.65, -1900, 1600), -1700, 1550),
                        -1500, 1500)
        amount = mul(mat, mul(mat, wind_strength, mpc_strength, -1700, 1200), gust_mix, -1500, 1200)
        amount = mul(mat, amount, osc, -1100, 1300)
        amount = mul(mat, amount, bend_pow, -900, 1250)

        dir_xy = component(mat, mpc_dir, r=True, g=True, x=-2000, y=1900)
        offset2d = mul(mat, dir_xy, amount, -600, 1400)
        bob = mul(mat, osc, bend_pow, -900, 800)
        bob = mul(mat, mul(mat, bob, const(mat, 0.18, -1000, 700), -800, 750), amount, -700, 800)
        offset3d = add(mat, unreal.MaterialExpressionAppendVector, -400, 1300)
        connect(offset2d, offset3d, "A")
        connect(component(mat, bob, r=True, x=-550, y=800), offset3d, "B")
        prop(offset3d, unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)

        DATA["wpo"][mat.get_name()] = (
            "WPO = WindDirection.xy * (WindStrength * MPC.Strength * (0.35 + 0.65*MPC.Gust) * "
            "sin(phase + 1.7*sin(0.23*phase)) * saturate(BendTex.r)^1.5) + up*0.18*(same); "
            "phase = Time*WindFreq*2pi + MPC.TimeOffset + dot(WorldPos.xy, (0.37,0.53))*0.01")
        finish(mat, "veg_card")
    except Exception:  # noqa: BLE001
        fail("M_VegCard_Master\n" + traceback.format_exc())
    return mat


# ---------------------------------------------------------------------------
# M_VegCard_Impostor
# ---------------------------------------------------------------------------
def build_impostor():
    mat = new_material("M_VegCard_Impostor")
    if mat is None:
        return None
    try:
        flags = set_flags(mat, blend=unreal.BlendMode.BLEND_MASKED, two_sided=True, clip=0.4,
                          unlit=True, shadow_two_sided=False)
        DATA["flags"][mat.get_name()] = flags
        atlas_tex = tex_param(mat, "AtlasTex", CARDS + "/T_impostor_island_tree_01_D", -2200, -400,
                              sampler=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
        cols = scalar(mat, "AtlasCols", 4.0, -2600, 200)
        rows = scalar(mat, "AtlasRows", 1.0, -2600, 320)
        view = scalar(mat, "ViewIndex", 0.0, -2600, 440)
        use_yaw = scalar(mat, "UseCameraYaw", 1.0, -2600, 560)
        uv0 = add(mat, unreal.MaterialExpressionTextureCoordinate, -2800, 200)
        cam_vec = add(mat, unreal.MaterialExpressionCameraVectorWS, -2800, 700)
        uv_node = custom(mat, IMPOSTOR_UV_CODE, unreal.CustomMaterialOutputType.CMOT_FLOAT2,
                         ["UV", "Cols", "Rows", "Index", "UseCameraYaw", "CameraVector"],
                         -2400, 400, "E2a impostor yaw atlas")
        connect(uv0, uv_node, "UV")
        connect(cols, uv_node, "Cols")
        connect(rows, uv_node, "Rows")
        connect(view, uv_node, "Index")
        connect(use_yaw, uv_node, "UseCameraYaw")
        connect(cam_vec, uv_node, "CameraVector")
        connect(uv_node, atlas_tex, "UVs")

        tint = vector(mat, "Tint", (1.0, 1.0, 1.0, 1.0), -2000, -800)
        boost = scalar(mat, "EmissiveBoost", 1.0, -2000, -950)
        emissive = mul(mat, mul(mat, atlas_tex, tint, -1600, -500), boost, -1300, -500)
        prop(component(mat, emissive, r=True, g=True, b=True, x=-1100, y=-500),
             unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        prop(component(mat, atlas_tex, a=True, x=-1100, y=-300),
             unreal.MaterialProperty.MP_OPACITY_MASK)
        DATA["wpo"][mat.get_name()] = (
            "none (unlit billboard); atlas segment = floor(frac(atan2(camVec.y, camVec.x)/2pi)"
            " + 0.75) * AtlasCols), or ViewIndex when UseCameraYaw = 0")
        finish(mat, "veg_impostor")
    except Exception:  # noqa: BLE001
        fail("M_VegCard_Impostor\n" + traceback.format_exc())
    return mat


# ---------------------------------------------------------------------------
# M_GroundTerrain: duplicate M_Ground + detail normal + macro variation
# ---------------------------------------------------------------------------
def build_ground_terrain():
    mat = rebuild_ground_duplicate()
    if mat is None:
        return None
    try:
        # M_Ground's four output nodes occupy the right-most editor column; identify them
        # by class (1 Normalize -> normal, 1 Constant -> metallic, 2 Add -> base colour and
        # roughness, ordered by editor Y). Assert the shape instead of guessing.
        columns = {}
        for expr in MEL.get_material_expressions(mat):
            try:
                x = int(expr.get_editor_property("material_expression_editor_x"))
                y = int(expr.get_editor_property("material_expression_editor_y"))
            except Exception:  # noqa: BLE001
                continue
            columns.setdefault(x, []).append((y, expr.get_class().get_name(), expr))
        if not columns:
            fail("M_GroundTerrain: no positioned expressions after duplicate")
            return mat
        right = sorted(columns[max(columns)], key=lambda item: item[0])
        normal_root = [item for item in right if item[1] == "MaterialExpressionNormalize"]
        const_root = [item for item in right if item[1] == "MaterialExpressionConstant"]
        add_roots = [item for item in right if item[1] == "MaterialExpressionAdd"]
        if len(normal_root) != 1 or len(const_root) != 1 or len(add_roots) != 2:
            fail("M_GroundTerrain: unexpected output column %s" % [(c[1], c[0]) for c in right])
            return mat
        normal_node = normal_root[0][2]
        color_node = add_roots[0][2]
        log("M_GroundTerrain output column x=%d: normal=%s color=%s roughness=%s metallic=%s"
            % (max(columns), normal_node.get_name(), color_node.get_name(),
               add_roots[1][2].get_name(), const_root[0][2].get_name()))

        # ---- new parameters ---------------------------------------------------
        enable_detail = scalar(mat, "EnableDetailNormal", 1.0, 1500, -1400)
        enable_macro = scalar(mat, "EnableMacroVariation", 1.0, 1500, -1200)
        enable_view = scalar(mat, "EnableViewTiling", 1.0, 1500, -1000)
        detail_strength = scalar(mat, "DetailNormalStrength", 0.15, 1500, -800)
        detail_tile = scalar(mat, "DetailNormalTileCm", 350.0, 1500, -600)
        macro_strength = scalar(mat, "MacroVariationStrength", 0.22, 1500, -400)
        macro_tile_a = scalar(mat, "MacroTileCm", 6000.0, 1500, -200)
        macro_tile_b = scalar(mat, "MacroTileCm2", 1500.0, 1500, 0)
        view_strength = scalar(mat, "ViewTilingStrength", 0.5, 1500, 200)
        view_distance = scalar(mat, "ViewTilingDistanceCm", 4000.0, 1500, 400)

        world_pos = add(mat, unreal.MaterialExpressionWorldPosition, 1500, 900)
        wp_xy = component(mat, world_pos, r=True, g=True, x=1700, y=900)

        # ---- detail normal ----------------------------------------------------
        detail_tex = tex_param(mat, "DetailNormalTex", HD_TEX + "/T_HD_Pebble_Normal_4K",
                               1500, 1100, sampler=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        detail_uv = binary(mat, unreal.MaterialExpressionDivide, wp_xy, detail_tile, 1700, 1150)
        connect(detail_uv, detail_tex, "UVs")
        detail_scaled = mul(mat, detail_tex, detail_strength, 1900, 1100)
        summed = addv(mat, normal_node, detail_scaled, 2100, 1050)
        blended = add(mat, unreal.MaterialExpressionNormalize, 2300, 1050)
        connect(summed, blended, pins(blended)[0])
        final_n = lerp(mat, normal_node, blended, enable_detail, 2500, 950)
        prop(final_n, unreal.MaterialProperty.MP_NORMAL)

        # ---- macro variation: ONE tileable noise sample, tiling scale follows distance ----
        # v2: the v1 second scale was a Custom-node value noise built on floor(WorldPos/700cm),
        # i.e. a 7 m grid - that is exactly the "plaid" seen in the 4 m close-up. Sampling a
        # second texture would need a 16th sampler (M_Ground already binds 13), so instead the
        # SAME tileable noise is sampled with a UV scale that grows with camera distance:
        #   near: one tile spans MacroTileCm (60 m -> smooth drift, no visible repeat)
        #   far : tiles down to MacroTileCm2 (15 m -> breaks the ground texture's repetition)
        sample_a = tex_param(mat, "MacroSampleA", TEX + "/Cloud/T_CloudDetail_512", 1800, 1400,
                             sampler=unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
        uv_near = binary(mat, unreal.MaterialExpressionDivide, wp_xy, macro_tile_a, 1650, 1450)
        cam_pos = add(mat, unreal.MaterialExpressionCameraPositionWS, 1500, 1900)
        dist = add(mat, unreal.MaterialExpressionDistance, 1700, 1900)
        connect(world_pos, dist, pins(dist)[0])
        connect(cam_pos, dist, pins(dist)[1])
        t_raw = binary(mat, unreal.MaterialExpressionDivide, dist, view_distance, 1900, 1900)
        view_mix = mul(mat, saturate(mat, t_raw, 2100, 1900), view_strength, 2300, 1900)
        view_mix = mul(mat, view_mix, enable_view, 2400, 1900)
        tile_ratio = binary(mat, unreal.MaterialExpressionDivide, macro_tile_a, macro_tile_b,
                            2000, 1650)                     # 6000/1500 = 4.0
        scale = lerp(mat, const(mat, 1.0, 2050, 1500), tile_ratio, view_mix, 2200, 1600)
        connect(mul(mat, uv_near, scale, 2400, 1450), sample_a, "UVs")
        doubled = mul(mat, sample_a, const(mat, 2.0, 2600, 1450), 2700, 1450)
        variation = lerp(mat, const(mat, 1.0, 2700, 1350), doubled,
                         mul(mat, macro_strength, enable_macro, 2600, -400), 2900, 1400)
        color_out = mul(mat, color_node, variation, 3100, 0)
        prop(component(mat, color_out, r=True, g=True, b=True, x=3300, y=0),
             unreal.MaterialProperty.MP_BASE_COLOR)

        # EnableDetailNormal = 0 -> the untouched M_Ground normal chain
        finish(mat, "ground_terrain")
        DATA["notes"].append(
            "M_GroundTerrain = duplicate(M_Ground) + detail normal + 2-scale macro variation + "
            "view-dependent tiling; every M_Ground parameter and the vertex-colour logic inherited")
        DATA["wpo"][mat.get_name()] = "unchanged (terrain uses no WPO)"
        DATA["ground_formula"] = (
            "v2: baseColor = M_GroundBaseColor * lerp(1, 2*noise(worldXY/MacroTileCm * "
            "lerp(1, MacroTileCm/MacroTileCm2, viewMix)), MacroVariationStrength*EnableMacroVariation); "
            "viewMix = saturate(dist/ViewTilingDistanceCm) * ViewTilingStrength * EnableViewTiling; "
            "normal = lerp(M_GroundNormal, normalize(M_GroundNormal + DetailNormalTex*"
            "DetailNormalStrength), EnableDetailNormal). NO second noise source: one tileable "
            "sample, distance changes only its UV scale (v1's floor()-cell noise caused the plaid).")
    except Exception:  # noqa: BLE001
        fail("M_GroundTerrain\n" + traceback.format_exc())
    return mat


# ---------------------------------------------------------------------------
# M_Rock_Master / M_Bark_Master (world-aligned triplanar approximation)
# ---------------------------------------------------------------------------
def build_world_aligned(name, base_path, normal_path, orm_path, world_size, roughness,
                        metallic, label):
    mat = new_material(name)
    if mat is None:
        return None
    try:
        flags = set_flags(mat, blend=unreal.BlendMode.BLEND_OPAQUE)
        DATA["flags"][mat.get_name()] = flags
        base_obj = tex_object(mat, "BaseColorTex", base_path, -2000, -800)
        normal_obj = tex_object(mat, "NormalTex", normal_path, -2000, -500)
        orm_obj = tex_object(mat, "ORMTex", orm_path, -2000, -200)
        size = scalar(mat, "WorldSize", world_size, -2000, 100)
        tint = vector(mat, "Tint", (1.0, 1.0, 1.0, 1.0), -2000, 250)
        rough_scale = scalar(mat, "Roughness", roughness, -2000, 400)
        metal_scale = scalar(mat, "Metallic", metallic, -2000, 550)
        ao_strength = scalar(mat, "AOStrength", 0.85, -2000, 700)

        wal_tex = unreal.load_asset(WAL_TEX)
        wal_nrm = unreal.load_asset(WAL_NRM)
        if wal_tex is None or wal_nrm is None:
            fail("%s: world-aligned material functions missing" % name)
            return mat

        color_call, color_pin = world_aligned(mat, wal_tex, base_obj, size, -1600, -800)
        tinted = add(mat, unreal.MaterialExpressionMultiply, -1300, -800)
        connect(color_call, tinted, pins(tinted)[0], color_pin)
        connect(tint, tinted, pins(tinted)[1])

        orm_call, orm_pin = world_aligned(mat, wal_tex, orm_obj, size, -1600, -200)
        roughness_out = mul(mat, component(mat, orm_call, g=True, x=-1300, y=-100), rough_scale,
                            -1100, -100)
        metallic_out = mul(mat, component(mat, orm_call, b=True, x=-1300, y=-300), metal_scale,
                           -1100, -300)
        ao = lerp(mat, const(mat, 1.0, -1300, -500), component(mat, orm_call, r=True, x=-1500, y=-500),
                  ao_strength, -1100, -500)
        shadowed = mul(mat, tinted, ao, -900, -700)
        prop(component(mat, shadowed, r=True, g=True, b=True, x=-700, y=-700),
             unreal.MaterialProperty.MP_BASE_COLOR)
        prop(roughness_out, unreal.MaterialProperty.MP_ROUGHNESS)
        prop(metallic_out, unreal.MaterialProperty.MP_METALLIC)

        normal_call, normal_pin = world_aligned(mat, wal_nrm, normal_obj, size, -1600, -1100)
        prop(normal_call, unreal.MaterialProperty.MP_NORMAL, normal_pin)
        DATA["wpo"][mat.get_name()] = (
            "none; UV = WorldAlignedTexture/WorldAlignedNormal(TextureObject=*, TextureSize=%s cm) "
            "- triplanar world projection, mesh UVs ignored" % world_size)
        finish(mat, label)
    except Exception:  # noqa: BLE001
        fail("%s\n%s" % (name, traceback.format_exc()))
    return mat


# ---------------------------------------------------------------------------
# instances
# ---------------------------------------------------------------------------
# v2 layer -> imported set (4K-clamped from the 8K sources). New assets, so nothing under
# /Game/Realistic/Materials/HD is overwritten (lead's warning about forrest_ground_01 vs _03).
TERRAIN_LAYER_SETS = {
    "T_Grass": TEX + "/Ground/T_ground_grass_lush_08k",
    "T_Pebble": TEX + "/Ground/T_ground_gravel_08k",
    "T_Rock": TEX + "/Ground/T_ground_rock_08k",
    "T_Sand": TEX + "/Ground/T_ground_sand_08k",
    "T_Snow": TEX + "/Ground/T_ground_snow_fresh_08k",
}


def _terrain_layer_textures():
    out = {}
    for layer, stem in TERRAIN_LAYER_SETS.items():
        for suffix, key in (("_D", layer + "_Color"), ("_N", layer + "_Normal"),
                            ("_ORM", layer + "_ORM")):
            out[key] = load_texture(stem + suffix, False)
    return out


def _copy_ground_parameters(mi):
    source = unreal.load_asset("/Game/Art/Materials/MI_GroundTerrain")
    scalars, vectors, textures = {}, {}, {}
    if isinstance(source, unreal.MaterialInstanceConstant):
        for value in (source.get_editor_property("texture_parameter_values") or []):
            info = value.get_editor_property("parameter_info")
            textures[str(info.get_editor_property("name"))] = value.get_editor_property("parameter_value")
        for value in (source.get_editor_property("scalar_parameter_values") or []):
            info = value.get_editor_property("parameter_info")
            scalars[str(info.get_editor_property("name"))] = float(
                value.get_editor_property("parameter_value"))
        for value in (source.get_editor_property("vector_parameter_values") or []):
            info = value.get_editor_property("parameter_info")
            color = value.get_editor_property("parameter_value")
            vectors[str(info.get_editor_property("name"))] = [color.r, color.g, color.b, color.a]
    else:
        warn("MI_GroundTerrain not found - MI_GroundTerrain_E2a starts from material defaults")
    # start from the shipping terrain's values, then replace the five layer sets with the
    # v2 4K-clamped 8K sources (same 15 texture parameters, just better data)
    textures.update(_terrain_layer_textures())
    mi_set(mi, scalars=scalars, vectors=vectors, textures=textures, quiet=True)
    mi_set(mi, scalars={"EnableDetailNormal": 1.0, "EnableMacroVariation": 1.0,
                        "EnableViewTiling": 1.0, "DetailNormalStrength": 0.15,
                        "DetailNormalTileCm": 350.0, "MacroVariationStrength": 0.22,
                        "MacroTileCm": 6000.0, "MacroTileCm2": 1500.0,
                        "ViewTilingStrength": 0.6, "ViewTilingDistanceCm": 6000.0},
           textures={"DetailNormalTex": load_texture(HD_TEX + "/T_HD_Pebble_Normal_4K", False),
                     "MacroSampleA": load_texture(TEX + "/Cloud/T_CloudDetail_512", False)},
           quiet=True)


def build_instances(card_master, impostor_master, ground_master, rock_master, bark_master):
    for slug, (strength, freq) in CARD_SLUGS.items():
        mi = new_mi("MI_%s" % slug, card_master)
        if mi is None:
            continue
        mi_set(mi, scalars={"WindStrength": strength, "WindFreq": freq, "Roughness": 0.85,
                            "AtlasCols": 2.0, "AtlasRows": 2.0, "AtlasIndex": 0.0},
               vectors={"Tint": (1.0, 1.0, 1.0, 1.0)},
               textures={"BaseColorTex": load_texture(CARDS + "/T_%s_D" % slug, False),
                         "AlphaTex": load_texture(CARDS + "/T_%s_A" % slug, False),
                         "NormalTex": load_texture(CARDS + "/T_%s_N" % slug, False),
                         "BendTex": load_texture(CARDS + "/T_%s_B" % slug, False)})
        mi_set(mi, scalars={"AtlasIndex": 0.0})

    atlas = load_texture(CARDS + "/T_impostor_island_tree_01_D", False)
    mi = new_mi("MI_Impostor_island_tree_01", impostor_master)
    if mi is not None:
        mi_set(mi, scalars={"AtlasCols": 4.0, "AtlasRows": 1.0, "ViewIndex": 0.0,
                            "UseCameraYaw": 1.0, "EmissiveBoost": 1.0},
               vectors={"Tint": (1.0, 1.0, 1.0, 1.0)},
               textures={"AtlasTex": atlas})

    if ground_master is not None:
        mi = new_mi("MI_GroundTerrain_E2a", ground_master)
        if mi is not None:
            _copy_ground_parameters(mi)

    if rock_master is not None:
        for name, stem, size in (
                ("MI_Rock_Scree_08k", TEX + "/Rock/T_rock_scree_08k", 300.0),):
            mi = new_mi(name, rock_master)
            if mi is None:
                continue
            mi_set(mi, scalars={"WorldSize": size, "Roughness": 1.0, "Metallic": 1.0},
                   textures={"BaseColorTex": load_texture(stem + "_D", False),
                             "NormalTex": load_texture(stem + "_N", False),
                             "ORMTex": load_texture(stem + "_ORM", False)})

    if bark_master is not None:
        # No bark set survived round 1 (bark_brown_02 2K was deleted); the tileable leaf set is
        # the only organic D/N/ORM trio imported in E2a, so the bark MI points at it until E2c
        # brings in bark_*_08k. Reported as a leftover, not hidden.
        # v2: real bark is available now (bark_brown_02_08k, 4K-clamped)
        mi = new_mi("MI_Bark_Brown_08k", bark_master)
        if mi is not None:
            mi_set(mi, scalars={"WorldSize": 150.0, "Roughness": 1.0, "Metallic": 1.0,
                                "AOStrength": 0.7},
                   textures={"BaseColorTex": load_texture(TEX + "/Bark/T_bark_brown_02_08k_D", False),
                             "NormalTex": load_texture(TEX + "/Bark/T_bark_brown_02_08k_N", False),
                             "ORMTex": load_texture(TEX + "/Bark/T_bark_brown_02_08k_ORM", False)})


def main():
    ensure_dir(MAT)
    ensure_dir(INST)
    log("stage=%s" % STAGE)
    collection = build_mpc()
    if collection is None:
        return
    card_master = impostor_master = None
    ground_master = rock_master = bark_master = None
    if STAGE in ("veg", "all"):
        card_master = build_veg_card(collection)
        impostor_master = build_impostor()
    if STAGE in ("surface", "all"):
        ground_master = build_ground_terrain()
        rock_master = build_world_aligned("M_Rock_Master", TEX + "/Rock/T_rock_scree_08k_D",
                                          TEX + "/Rock/T_rock_scree_08k_N",
                                          TEX + "/Rock/T_rock_scree_08k_ORM",
                                          300.0, 0.9, 0.0, "rock")
        bark_master = build_world_aligned("M_Bark_Master", TEX + "/Bark/T_bark_brown_02_08k_D",
                                          TEX + "/Bark/T_bark_brown_02_08k_N",
                                          TEX + "/Bark/T_bark_brown_02_08k_ORM",
                                          150.0, 0.85, 0.0, "bark")
    if STAGE == "all":
        missing = [name for name, asset in (("M_VegCard_Master", card_master),
                                            ("M_VegCard_Impostor", impostor_master),
                                            ("M_GroundTerrain", ground_master),
                                            ("M_Rock_Master", rock_master),
                                            ("M_Bark_Master", bark_master)) if asset is None]
        if missing:
            fail("not every master was built (%s) - instances skipped" % missing)
        else:
            build_instances(card_master, impostor_master, ground_master, rock_master, bark_master)

    DATA["ok"] = not DATA["errors"]
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=1, ensure_ascii=False)
    log("materials=%d instances=%d errors=%d" % (len(DATA["materials"]),
                                                 len(DATA["instances"]), len(DATA["errors"])))
    log("E2A_MAT_OK" if DATA["ok"] else "E2A_MAT_FAIL")


try:
    main()
except Exception:  # noqa: BLE001
    fail("fatal\n" + traceback.format_exc())
    DATA["ok"] = False
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=1, ensure_ascii=False)
    log("E2A_MAT_FAIL " + traceback.format_exc())
unreal.SystemLibrary.quit_editor()
