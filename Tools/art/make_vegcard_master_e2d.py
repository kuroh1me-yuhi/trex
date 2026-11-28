"""world - E2d stage 1: rebuild M_VegCard_Master so foliage cards are lit like foliage.

Why a rebuild: E3's `ground_grass_2m.png` shows the 1 600 cards/100 m^2 as black silhouettes
while the same meadow is bright green. The card material was a plain Lit material whose only
normal source was the baked tangent-space normal map. Measured on the source art
(ArtStaging/S47_Vegetation/baked_cards/*/normal.png) the baked normals average
(Nx, Ny, Nz) = (0.00, +0.42, +0.54) in tangent space, and a foliage card is a *vertical* quad,
so the tangent basis is (right, **down**, card normal): a +Y normal leans at the ground and a
5-62 deg sun gives N.L ~ 0 for half the cards and ~0 for the rest. Only sky ambient was left
-> measured card luminance p05 = 0.003 (linear) against 0.15 for the meadow next to it.

The E2d fix, all in the master so every MI_baked_* inherits it:

  1. ShadingModel = TwoSidedFoliage (MSM_TWO_SIDED_FOLIAGE) + SubsurfaceColor, so the card's
     back side transmits light instead of going black, and the diffuse wraps around the leaf.
  2. Normal strategy: the shading normal is bent toward world up. For a card that is a vertical
     quad rotated only about Z, world up is *always* the same direction in the card's tangent
     space: -Y (CardQuat puts local +Y on world -Z). So "lerp(cardNormal, up, k)" is a plain
     tangent-space vector  normalize((0, -k, 1-k))  with the baked normal map left in as a small
     in-plane perturbation:
         N_ts = normalize( (Nmap.x * NormalDetail, Nmap.y * NormalDetail - NormalUpBlend,
                            1 - NormalUpBlend) )
     NormalUpBlend = 0.65 keeps 65 % of the sun response independent of the card's yaw.
  3. Per-instance colour variation: two per-instance custom-data floats
       CD0 = brightness  (0.88 .. 1.12, default 1.0)
       CD1 = hue mix     (0 .. 1, default 0.5)
     feed  BaseColor *= lerp(TintCool, TintWarm, CD1) * CD0.  The scatter writes them; a HISM
     that has NumCustomDataFloats = 0 falls back to the defaults, i.e. the old uniform look.

Everything else (atlas UV, wind WPO, opacity mask, DebugOpaque, AlphaScale) is copied from the
proven E2b graph so the current look and the wind proof stay valid.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
    -script=Tools/art/make_vegcard_master_e2d.py -unattended -nosplash -stdout \
    -abslog=build/e2d/material.log
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\\\", "/").rstrip("/")
MAT = "/Game/Environment/Materials"
CARDS = "/Game/Environment/Cards"
OUT_DIR = PROJECT_DIR + "/build/e2d"
REPORT = OUT_DIR + "/material_e2d.json"
os.makedirs(OUT_DIR, exist_ok=True)

MEL = unreal.MaterialEditingLibrary

D = {"stage": "e2d", "errors": [], "warnings": [], "ok": False}


def log(msg):
    print("E2D_MAT " + str(msg))
    unreal.log("E2D_MAT " + str(msg))


def fail(msg):
    D["errors"].append(str(msg))
    print("E2D_MAT ERROR " + str(msg))
    unreal.log_warning("E2D_MAT ERROR " + str(msg))


def warn(msg):
    D["warnings"].append(str(msg))
    print("E2D_MAT WARN " + str(msg))


# ---------------------------------------------------------------------------
# graph helpers (same vocabulary as make_vegcard_master_e2b.py)
# ---------------------------------------------------------------------------
def add(mat, cls, x=0, y=0, label=None):
    node = MEL.create_material_expression(mat, cls, x, y)
    if node is None:
        raise RuntimeError("create_material_expression failed for %s" % cls)
    if label:
        try:
            node.set_editor_property("desc", label)
        except Exception:  # noqa: BLE001
            pass
    return node


def pins(node):
    return [str(n) for n in MEL.get_material_expression_input_names(node)]


def connect(src, dst, dst_input=None, src_out=""):
    if dst_input is None:
        dst_input = pins(dst)[0]
    ok = MEL.connect_material_expressions(src, src_out, dst, dst_input)
    if not ok:
        raise RuntimeError("connect %s -> %s.%s failed"
                           % (src.get_name(), dst.get_name(), dst_input))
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


def const(mat, value, x, y):
    node = add(mat, unreal.MaterialExpressionConstant, x, y)
    node.set_editor_property("r", float(value))
    return node


def component(mat, src, r=False, g=False, b=False, a=False, x=0, y=0):
    node = add(mat, unreal.MaterialExpressionComponentMask, x, y)
    node.set_editor_property("r", bool(r))
    node.set_editor_property("g", bool(g))
    node.set_editor_property("b", bool(b))
    node.set_editor_property("a", bool(a))
    connect(src, node, pins(node)[0])
    return node


def binary(mat, cls, a, b, x, y):
    node = add(mat, cls, x, y)
    connect(a, node, "A")
    connect(b, node, "B")
    return node


def append(mat, a, b, x, y):
    node = add(mat, unreal.MaterialExpressionAppendVector, x, y)
    connect(a, node, "A")
    connect(b, node, "B")
    return node


def load_texture(path, required=True):
    asset = unreal.load_asset(path)
    if not isinstance(asset, unreal.Texture2D):
        if required:
            fail("texture missing: " + path)
        return None
    return asset


def tex_param(mat, name, texture_path, x, y, sampler=None):
    texture = load_texture(texture_path)
    node = add(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    node.set_editor_property("parameter_name", name)
    if texture is not None:
        node.set_editor_property("texture", texture)
    if sampler is not None:
        node.set_editor_property("sampler_type", sampler)
    return node


def mpc_node(mat, collection, name, x, y):
    node = add(mat, unreal.MaterialExpressionCollectionParameter, x, y)
    node.set_editor_property("collection", collection)
    node.set_editor_property("parameter_name", name)
    return node


def per_instance(mat, index, default, x, y):
    """Per-instance custom data (float). Falls back to `default` when the HISM has
    NumCustomDataFloats == 0, so non-instanced users of the MI keep the old look."""
    cls = None
    for name in ("MaterialExpressionPerInstanceCustomData",
                 "MaterialExpressionPerInstanceCustomData3Vector"):
        if hasattr(unreal, name):
            cls = getattr(unreal, name)
            break
    if cls is None:
        raise RuntimeError("no PerInstanceCustomData material expression in this build")
    node = add(mat, cls, x, y)
    index_ok = False
    for key in ("data_index", "DataIndex"):
        try:
            node.set_editor_property(key, int(index))
            index_ok = True
            break
        except Exception:  # noqa: BLE001
            continue
    if not index_ok:
        fail("PerInstanceCustomData(index=%d): could not set data_index" % index)
    # 5.8 exposes the fallback value as the node's *input pin* named DefaultValue, not as a
    # float property (set_editor_property("DefaultValue") raises). Wire a constant into it:
    # a HISM with NumCustomDataFloats == 0 then evaluates the constant instead of 0.
    _ = connect(const(mat, default, x - 250, y), node, "DefaultValue")
    try:
        D.setdefault("custom_data_nodes", []).append(
            {"index": int(node.get_editor_property("data_index")), "default": float(default)})
    except Exception as exc:  # noqa: BLE001
        warn("PerInstanceCustomData read-back: %r" % (exc,))
    log("per-instance custom data node index=%d default=%.2f" % (index, default))
    return node


# ---------------------------------------------------------------------------
# rebuild
# ---------------------------------------------------------------------------
def rebuild_material():
    mat = unreal.load_asset(MAT + "/M_VegCard_Master")
    if not isinstance(mat, unreal.Material):
        fail("M_VegCard_Master missing")
        return None
    for expr in MEL.get_material_expressions(mat):
        MEL.delete_material_expression(mat, expr)
    log("wiped M_VegCard_Master graph")

    for key, value in (("blend_mode", unreal.BlendMode.BLEND_MASKED),
                       ("two_sided", True),
                       ("opacity_mask_clip_value", 0.4),
                       ("used_with_static_mesh", True),
                       ("used_with_instanced_static_meshes", True),
                       ("used_with_skeletal_mesh", False)):
        try:
            mat.set_editor_property(key, value)
        except Exception as exc:  # noqa: BLE001
            warn("mat.%s: %r" % (key, exc))

    # E2d: foliage shading model. TwoSidedFoliage is what the engine uses for tree/grass
    # cards: light wraps around the leaf and the back face transmits instead of going black.
    shading = None
    for attempt in ("MSM_TWO_SIDED_FOLIAGE", "MSM_SUBSURFACE", "MSM_SUBSURFACE_PROFILE"):
        value = getattr(unreal.MaterialShadingModel, attempt, None)
        if value is None:
            continue
        try:
            mat.set_editor_property("shading_model", value)
            shading = attempt
            break
        except Exception as exc:  # noqa: BLE001
            warn("shading_model %s: %r" % (attempt, exc))
    if shading is None:
        fail("could not set a foliage shading model")
    log("shading model = %s" % shading)
    D["shading_model"] = shading

    collection = unreal.load_asset(MAT + "/MPC_Wind")
    if collection is None:
        fail("MPC_Wind missing")

    default_slug = "baked_grass_gm01_tall"
    base_tex = tex_param(mat, "BaseColorTex", CARDS + "/T_" + default_slug + "_D", -2400, -1000,
                         sampler=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    alpha_tex = tex_param(mat, "AlphaTex", CARDS + "/T_" + default_slug + "_A", -2400, -600,
                          sampler=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_GRAYSCALE)
    normal_tex = tex_param(mat, "NormalTex", CARDS + "/T_" + default_slug + "_N", -2400, -200,
                           sampler=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    bend_tex = tex_param(mat, "BendTex", CARDS + "/T_" + default_slug + "_B", -2400, 200,
                         sampler=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_GRAYSCALE)

    # ---- atlas UV, arithmetic only (identical to E2b) ---------------------------
    uv0 = add(mat, unreal.MaterialExpressionTextureCoordinate, -3000, 700)
    uv0.set_editor_property("coordinate_index", 0)
    uv0.set_editor_property("u_tiling", 1.0)
    uv0.set_editor_property("v_tiling", 1.0)

    cols = scalar(mat, "AtlasCols", 2.0, -2900, 900)
    rows = scalar(mat, "AtlasRows", 2.0, -2900, 1020)
    index = scalar(mat, "AtlasIndex", 0.0, -2900, 1140)

    grid = append(mat, cols, rows, -2650, 900)
    cell = binary(mat, unreal.MaterialExpressionDivide, uv0, grid, -2250, 700)

    idx_over_cols = binary(mat, unreal.MaterialExpressionDivide, index, cols, -2650, 1150)
    col_frac = add(mat, unreal.MaterialExpressionFrac, -2450, 1150)
    connect(idx_over_cols, col_frac, pins(col_frac)[0])
    idx_floor = add(mat, unreal.MaterialExpressionFloor, -2650, 1270)
    connect(idx_over_cols, idx_floor, pins(idx_floor)[0])
    row_frac = binary(mat, unreal.MaterialExpressionDivide, idx_floor, rows, -2450, 1270)
    offs = append(mat, col_frac, row_frac, -2250, 1200)
    atlas_uv = binary(mat, unreal.MaterialExpressionAdd, cell, offs, -1850, 900)

    for node in (base_tex, alpha_tex, normal_tex, bend_tex):
        connect(atlas_uv, node, "UVs")

    # ---- surface ---------------------------------------------------------------
    tint = vector(mat, "Tint", (1.0, 1.0, 1.0, 1.0), -2400, -1300)
    base_rgb = component(mat, base_tex, r=True, g=True, b=True, x=-2000, y=-1000)
    tint_rgb = component(mat, tint, r=True, g=True, b=True, x=-2000, y=-1300)
    tinted = binary(mat, unreal.MaterialExpressionMultiply, base_rgb, tint_rgb, -1750, -1100)

    # ---- E2d: per-instance tint (custom data 0 = brightness, 1 = hue mix) ------
    cd_bright = per_instance(mat, 0, 1.0, -2400, -1600)
    cd_hue = per_instance(mat, 1, 0.5, -2400, -1750)
    tint_cool = vector(mat, "TintCool", (0.88, 1.00, 0.92, 1.0), -2400, -1900)
    tint_warm = vector(mat, "TintWarm", (1.06, 1.00, 0.82, 1.0), -2400, -2050)
    cool_rgb = component(mat, tint_cool, r=True, g=True, b=True, x=-2200, y=-1900)
    warm_rgb = component(mat, tint_warm, r=True, g=True, b=True, x=-2200, y=-2050)
    hue_mix = add(mat, unreal.MaterialExpressionLinearInterpolate, -2000, -1950)
    connect(cool_rgb, hue_mix, "A")
    connect(warm_rgb, hue_mix, "B")
    connect(cd_hue, hue_mix, "Alpha")
    hue_scaled = binary(mat, unreal.MaterialExpressionMultiply, hue_mix, cd_bright, -1800, -1850)
    final_color = binary(mat, unreal.MaterialExpressionMultiply, tinted, hue_scaled, -1550, -1150)
    prop(final_color, unreal.MaterialProperty.MP_BASE_COLOR)

    # E2d: subsurface colour for TwoSidedFoliage (transmission tint through the leaf)
    subsurface = vector(mat, "SubsurfaceColor", (0.10, 0.22, 0.05, 1.0), -2000, -1450)
    prop(subsurface, unreal.MaterialProperty.MP_SUBSURFACE_COLOR)

    alpha_scale = scalar(mat, "AlphaScale", 1.0, -2000, -500)
    alpha_mul = add(mat, unreal.MaterialExpressionMultiply, -1850, -550)
    connect(base_tex, alpha_mul, "A", "A")
    connect(alpha_scale, alpha_mul, "B")
    alpha_sat = add(mat, unreal.MaterialExpressionSaturate, -1700, -550)
    connect(alpha_mul, alpha_sat, pins(alpha_sat)[0])
    debug_opaque = scalar(mat, "DebugOpaque", 0.0, -2000, -420)
    debug_sat = add(mat, unreal.MaterialExpressionSaturate, -1820, -420)
    connect(debug_opaque, debug_sat, pins(debug_sat)[0])
    opacity = add(mat, unreal.MaterialExpressionLinearInterpolate, -1500, -520)
    connect(alpha_sat, opacity, "A")
    connect(const(mat, 1.0, -1700, -380), opacity, "B")
    connect(debug_sat, opacity, "Alpha")
    prop(opacity, unreal.MaterialProperty.MP_OPACITY_MASK)

    # ---- E2d: normal bent toward world up -------------------------------------
    # A card is a vertical quad rotated about Z only, so world up is tangent -Y for every card.
    #   N_ts = normalize( (Nmap.x * Detail, Nmap.y * Detail - UpBlend, 1 - UpBlend) )
    up_blend = scalar(mat, "NormalUpBlend", 0.65, -2400, -350)
    normal_detail = scalar(mat, "NormalDetail", 0.35, -2400, -250)
    n_rg = component(mat, normal_tex, r=True, g=True, x=-2200, y=-200)
    n_scaled = binary(mat, unreal.MaterialExpressionMultiply, n_rg, normal_detail, -2050, -200)
    one_minus = binary(mat, unreal.MaterialExpressionSubtract, const(mat, 1.0, -2300, -60),
                       up_blend, -2150, -60)
    n3_map = append(mat, n_scaled, one_minus, -1900, -150)          # (dx, dy, 1-up)
    neg_up = binary(mat, unreal.MaterialExpressionMultiply, up_blend,
                    const(mat, -1.0, -2300, 60), -2150, 60)
    up2 = append(mat, const(mat, 0.0, -2300, 140), neg_up, -2000, 100)  # (0, -up)
    up3 = append(mat, up2, const(mat, 0.0, -2150, 220), -1850, 120)     # (0, -up, 0)
    n_sum = binary(mat, unreal.MaterialExpressionAdd, n3_map, up3, -1700, -80)
    n_norm = add(mat, unreal.MaterialExpressionNormalize, -1550, -80)
    connect(n_sum, n_norm, pins(n_norm)[0])
    prop(n_norm, unreal.MaterialProperty.MP_NORMAL)

    prop(scalar(mat, "Roughness", 0.85, -1700, -200), unreal.MaterialProperty.MP_ROUGHNESS)
    prop(const(mat, 0.0, -1700, -100), unreal.MaterialProperty.MP_SPECULAR)

    # ---- wind WPO (byte-identical to E2b: the 17.16 % wind proof must stay valid) ----
    wind_strength = scalar(mat, "WindStrength", 3.0, -2900, 1600)
    wind_freq = scalar(mat, "WindFreq", 1.1, -2900, 1720)
    mpc_strength = mpc_node(mat, collection, "Strength", -2900, 1840)
    mpc_gust = mpc_node(mat, collection, "Gust", -2900, 1960)
    mpc_offset = mpc_node(mat, collection, "TimeOffset", -2900, 2080)
    mpc_dir = mpc_node(mat, collection, "WindDirection", -2900, 2200)

    world_pos = add(mat, unreal.MaterialExpressionWorldPosition, -3200, 1600)
    spatial_xy = component(mat, world_pos, r=True, g=True, x=-3050, y=1600)
    c2 = add(mat, unreal.MaterialExpressionConstant2Vector, -3100, 1800)
    c2.set_editor_property("r", 0.37)
    c2.set_editor_property("g", 0.53)
    spatial = binary(mat, unreal.MaterialExpressionMultiply, spatial_xy, c2, -2900, 1650)
    spatial = binary(mat, unreal.MaterialExpressionMultiply, spatial,
                     const(mat, 0.01, -2900, 1780), -2700, 1650)

    time = add(mat, unreal.MaterialExpressionTime, -3200, 1950)
    phase = binary(mat, unreal.MaterialExpressionMultiply, time, wind_freq, -3000, 1950)
    phase = binary(mat, unreal.MaterialExpressionMultiply, phase,
                   const(mat, 6.2831853, -3100, 2080), -2800, 1950)
    phase = binary(mat, unreal.MaterialExpressionAdd, phase, mpc_offset, -2600, 1950)
    phase = binary(mat, unreal.MaterialExpressionAdd, phase, spatial, -2450, 1950)

    wobble_in = binary(mat, unreal.MaterialExpressionMultiply, phase,
                       const(mat, 0.23, -2700, 2150), -2300, 2100)
    wobble = add(mat, unreal.MaterialExpressionSine, -2150, 2100)
    connect(wobble_in, wobble, pins(wobble)[0])
    wobbled = binary(mat, unreal.MaterialExpressionAdd, phase,
                     binary(mat, unreal.MaterialExpressionMultiply, wobble,
                            const(mat, 1.7, -2300, 2250), -2100, 2250), -1950, 2050)
    osc = add(mat, unreal.MaterialExpressionSine, -1800, 2050)
    connect(wobbled, osc, pins(osc)[0])

    uv_v = component(mat, uv0, g=True, x=-2100, y=-100)
    one_minus_v = binary(mat, unreal.MaterialExpressionSubtract, const(mat, 1.0, -2250, 40), uv_v,
                         -1950, -100)
    bend_clamped = add(mat, unreal.MaterialExpressionSaturate, -1800, -100)
    connect(one_minus_v, bend_clamped, pins(bend_clamped)[0])
    bend_pow = add(mat, unreal.MaterialExpressionPower, -1650, -100)
    connect(bend_clamped, bend_pow, "Base")
    connect(const(mat, 1.5, -1750, 20), bend_pow, "Exp")

    gust_mix = binary(mat, unreal.MaterialExpressionAdd, const(mat, 0.35, -2200, 1750),
                      binary(mat, unreal.MaterialExpressionMultiply, mpc_gust,
                             const(mat, 0.65, -2300, 1850), -2100, 1800), -1950, 1750)
    amount = binary(mat, unreal.MaterialExpressionMultiply, wind_strength, mpc_strength, -2600, 1500)
    amount = binary(mat, unreal.MaterialExpressionMultiply, amount, gust_mix, -1750, 1500)
    amount = binary(mat, unreal.MaterialExpressionMultiply, amount, osc, -1550, 1500)
    amount = binary(mat, unreal.MaterialExpressionMultiply, amount, bend_pow, -1350, 1450)

    dir_xy = component(mat, mpc_dir, r=True, g=True, x=-2700, y=2300)
    offset2d = binary(mat, unreal.MaterialExpressionMultiply, dir_xy, amount, -1100, 1600)
    bob = binary(mat, unreal.MaterialExpressionMultiply, osc, bend_pow, -1150, 900)
    bob = binary(mat, unreal.MaterialExpressionMultiply, bob, const(mat, 0.18, -1300, 780), -1000, 850)
    bob = binary(mat, unreal.MaterialExpressionMultiply, bob, amount, -850, 900)
    offset3d = append(mat, offset2d, component(mat, bob, r=True, x=-700, y=900), -500, 1300)
    prop(offset3d, unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)

    MEL.layout_material_expressions(mat)
    if not unreal.EditorAssetLibrary.save_loaded_asset(mat):
        fail("save M_VegCard_Master failed")
    compiled = MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    log("rebuilt M_VegCard_Master nodes=%d recompile=%s"
        % (len(MEL.get_material_expressions(mat)), compiled))
    D["recompile"] = bool(compiled)
    return mat


def dump(mat):
    out = {"nodes": [], "property_inputs": {}}
    for expr in MEL.get_material_expressions(mat):
        row = {"name": str(expr.get_name()), "class": str(expr.get_class().get_name())}
        try:
            row["param"] = str(expr.get_editor_property("parameter_name"))
        except Exception:  # noqa: BLE001
            pass
        out["nodes"].append(row)
    for pname in ("MP_BASE_COLOR", "MP_OPACITY_MASK", "MP_NORMAL", "MP_ROUGHNESS",
                  "MP_WORLD_POSITION_OFFSET", "MP_SPECULAR", "MP_SUBSURFACE_COLOR"):
        target = getattr(unreal.MaterialProperty, pname, None)
        if target is None:
            continue
        src = MEL.get_material_property_input_node(mat, target)
        out["property_inputs"][pname] = str(src.get_name()) if src is not None else None
    out["node_count"] = len(out["nodes"])
    return out


def verify(mat):
    d = dump(mat)
    D["graph"] = {
        "node_count": d["node_count"],
        "property_inputs": d["property_inputs"],
        "shading_model": str(mat.get_editor_property("shading_model")),
        "blend_mode": str(mat.get_editor_property("blend_mode")),
        "two_sided": bool(mat.get_editor_property("two_sided")),
        "clip": float(mat.get_editor_property("opacity_mask_clip_value")),
        "params": {},
    }
    for expr in MEL.get_material_expressions(mat):
        cls = expr.get_class().get_name()
        name = None
        try:
            name = str(expr.get_editor_property("parameter_name"))
        except Exception:  # noqa: BLE001
            pass
        if name is None:
            continue
        if cls == "MaterialExpressionScalarParameter":
            D["graph"]["params"][name] = round(float(expr.get_editor_property("default_value")), 4)
        elif cls == "MaterialExpressionVectorParameter":
            c = expr.get_editor_property("default_value")
            D["graph"]["params"][name] = [round(c.r, 3), round(c.g, 3), round(c.b, 3),
                                          round(c.a, 3)]
        elif cls == "MaterialExpressionTextureSampleParameter2D":
            tex = expr.get_editor_property("texture")
            D["graph"]["params"][name] = tex.get_path_name() if tex else None
    cd = [n for n in d["nodes"] if "PerInstanceCustomData" in n["class"]]
    D["graph"]["custom_data_nodes"] = len(cd)
    D["graph"]["normal_input"] = D["graph"]["property_inputs"].get("MP_NORMAL")
    D["graph"]["subsurface_input"] = D["graph"]["property_inputs"].get("MP_SUBSURFACE_COLOR")
    if D["graph"]["normal_input"] is None:
        fail("MP_NORMAL is not connected")
    if D["graph"]["subsurface_input"] is None and "FOLIAGE" in D["graph"]["shading_model"]:
        warn("MP_SUBSURFACE_COLOR not connected")
    if len(cd) < 2:
        warn("expected 2 PerInstanceCustomData nodes, found %d" % len(cd))


def save_now():
    D["ok"] = not D["errors"]
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(D, handle, indent=1, ensure_ascii=False)


def main():
    try:
        mat = rebuild_material()
        if mat is not None:
            verify(mat)
            static_shader_check(mat)
    except Exception:  # noqa: BLE001
        fail(traceback.format_exc())
    save_now()
    log("wrote %s ok=%s errors=%d" % (REPORT, D["ok"], len(D["errors"])))
    unreal.SystemLibrary.quit_editor()


def static_shader_check(mat):
    problems = []
    for expr in MEL.get_material_expressions(mat):
        if str(expr.get_class().get_name()) != "MaterialExpressionTextureSampleParameter2D":
            continue
        tex = expr.get_editor_property("texture")
        sampler = str(expr.get_editor_property("sampler_type"))
        if tex is None:
            continue
        comp = str(tex.get_editor_property("compression_settings"))
        if "GRAYSCALE" in comp and "LINEAR_GRAYSCALE" not in sampler:
            problems.append("%s sampler %s on %s" % (expr.get_editor_property("parameter_name"),
                                                     sampler, comp))
        if "NORMALMAP" in comp and "NORMAL" not in sampler:
            problems.append("%s sampler %s on normal map"
                            % (expr.get_editor_property("parameter_name"), sampler))
    D["static_shader_check"] = {"problems": problems, "ok": not problems}
    for item in problems:
        fail("static shader check: " + item)


main()
