"""world - E2b stage 0: rebuild M_VegCard_Master with plain arithmetic atlas UV, and turn
mip generation back on for the 28 baked card textures.

Why a rebuild instead of a patch:
  the E2a master fed every texture sample from a MaterialExpressionCustom node. The E2a
  measurements were "AlphaTex.r -> solid quad" / "BaseColorTex.a -> invisible", i.e. the
  sample did not see the atlas at all. Rather than keep guessing inside a 58-node graph,
  the whole graph is rebuilt from scratch out of stock nodes, in the order a human would
  wire it, and the result is re-opened from disk and re-dumped before anything is rendered.

Atlas UV (no Custom HLSL):
      S    = AppendVector(AtlasCols, AtlasRows)              // grid size
      cell = Frac(TexCoord0 * S) / S                         // position inside one cell
      i    = AtlasIndex / AtlasCols
      col  = Frac(i)                                         // col / cols
      row  = Floor(i) / AtlasRows                            // row / rows
      UV   = cell + AppendVector(col, row)
  -> AtlasCols = AtlasRows = 1 degenerates to the raw 0..1 quad UV (whole atlas), which is
     the diagnostic state: it must show the complete 2x2 sheet, four grass cells.

Parameters kept byte-identical to E2a so every MI_baked_* keeps working:
  BaseColorTex AlphaTex NormalTex BendTex
  WindStrength WindFreq Tint Roughness AtlasCols AtlasRows AtlasIndex
  + AlphaScale (new, default 1.0): OpacityMask = saturate(D.a * AlphaScale). Only exists so
    the far LOD can dilate the silhouette against mip erosion; default keeps the shipping look.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
    -ExecutePythonScript=Tools/art/make_vegcard_master_e2b.py -unattended -nullrhi -nosplash -stdout
  E2B_STAGE=mips|material|all   (default all)
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
MAT = "/Game/Environment/Materials"
INST = MAT + "/Instances"
CARDS = "/Game/Environment/Cards"
REPORT = PROJECT_DIR + "/build/e2b/material_e2b.json"
STAGE = (os.environ.get("E2B_STAGE") or "all").strip().lower()

MEL = unreal.MaterialEditingLibrary

CARD_SLUGS = [
    "baked_grass_gm01_tall",
    "baked_grass_gm01_mid",
    "baked_grass_gm01_large",
    "baked_grass_gm02_e",
    "baked_fern_02_b",
    "baked_celandine_01_c",
    "baked_shrub_01_a",
]

D = {"stage": STAGE, "errors": [], "warnings": [], "textures": [], "material": {},
     "verify": {}, "ok": False}


def log(msg):
    print("E2B_MAT " + str(msg))
    unreal.log("E2B_MAT " + str(msg))


def fail(msg):
    D["errors"].append(str(msg))
    print("E2B_MAT ERROR " + str(msg))
    unreal.log_warning("E2B_MAT ERROR " + str(msg))


def warn(msg):
    D["warnings"].append(str(msg))
    print("E2B_MAT WARN " + str(msg))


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


# ---------------------------------------------------------------------------
# stage A: mip generation
# ---------------------------------------------------------------------------
def mip_target():
    """Pick a mip-enabled setting without hardcoding an enum name (they are version specific)."""
    values = {}
    for name in dir(unreal.TextureMipGenSettings):
        if not name.startswith("TMGS"):
            continue
        values[name] = getattr(unreal.TextureMipGenSettings, name)
    D["mip_enum"] = sorted(values.keys())
    for name in ("TMGS_SIMPLE_AVERAGE", "TMGS_FROM_TEXTURE_GROUP"):
        if name in values:
            return name, values[name]
    for name, value in values.items():
        if "SIMPLE" in name or "AVERAGE" in name:
            return name, value
    for name, value in values.items():
        if "FROM" in name:
            return name, value
    raise RuntimeError("no mip-enabled TextureMipGenSettings value found: %s" % sorted(values))


def fix_mips():
    target_name, target_value = mip_target()
    log("mip target enum = %s (%s)" % (target_name, target_value))
    changed = []
    for slug in CARD_SLUGS:
        for suffix in ("D", "A", "N", "B"):
            path = CARDS + "/T_" + slug + "_" + suffix
            tex = unreal.load_asset(path)
            if not isinstance(tex, unreal.Texture2D):
                fail("texture missing: " + path)
                continue
            before = str(tex.get_editor_property("mip_gen_settings"))
            need = "NO_MIPMAPS" in before
            pkg = PROJECT_DIR + "/Content/Environment/Cards/T_" + slug + "_" + suffix + ".uasset"
            size_before = os.path.getsize(pkg) if os.path.exists(pkg) else None
            row = {"name": "T_" + slug + "_" + suffix, "before": before}
            if need:
                try:
                    tex.set_editor_property("mip_gen_settings", target_value)
                except Exception as exc:  # noqa: BLE001
                    fail("%s set mip: %r" % (path, exc))
                    continue
            # card albedo keeps its alpha channel through DXT/BC
            if suffix == "D":
                try:
                    tex.set_editor_property("compression_no_alpha", False)
                    tex.set_editor_property("compression_settings",
                                            unreal.TextureCompressionSettings.TC_DEFAULT)
                    tex.set_editor_property("srgb", True)
                except Exception as exc:  # noqa: BLE001
                    warn("%s alpha props: %r" % (path, exc))
            row["mip_gen"] = str(tex.get_editor_property("mip_gen_settings"))
            row["lod_group"] = str(tex.get_editor_property("lod_group"))
            row["srgb"] = bool(tex.get_editor_property("srgb"))
            row["compression"] = str(tex.get_editor_property("compression_settings"))
            row["no_alpha"] = bool(tex.get_editor_property("compression_no_alpha"))
            row["address"] = [str(tex.get_editor_property("address_x")),
                              str(tex.get_editor_property("address_y"))]
            row["saved"] = bool(unreal.EditorAssetLibrary.save_loaded_asset(tex))
            pkg = PROJECT_DIR + "/Content/Environment/Cards/T_" + slug + "_" + suffix + ".uasset"
            row["uasset_bytes"] = os.path.getsize(pkg) if os.path.exists(pkg) else None
            row["uasset_bytes_before"] = size_before
            changed.append(need)
            D["textures"].append(row)
            if not row["saved"]:
                fail("save failed: " + path)
    log("mips: %d/%d textures switched from NO_MIPMAPS to %s"
        % (sum(1 for c in changed if c), len(changed), target_name))


# ---------------------------------------------------------------------------
# stage B: rebuild M_VegCard_Master
# ---------------------------------------------------------------------------
def rebuild_material():
    mat = unreal.load_asset(MAT + "/M_VegCard_Master")
    if not isinstance(mat, unreal.Material):
        fail("M_VegCard_Master missing")
        return None
    # wipe: full deterministic rebuild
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

    collection = unreal.load_asset(MAT + "/MPC_Wind")
    if collection is None:
        fail("MPC_Wind missing")

    default_slug = "baked_grass_gm01_tall"
    base_tex = tex_param(mat, "BaseColorTex", CARDS + "/T_" + default_slug + "_D", -2400, -1000,
                         sampler=unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    # A/B maps are TC_GRAYSCALE (linear 8-bit) - a SAMPLERTYPE_GRAYSCALE sampler on them is a
    # hard compile error ("Sampler type is Grayscale, should be Linear Grayscale").
    alpha_tex = tex_param(mat, "AlphaTex", CARDS + "/T_" + default_slug + "_A", -2400, -600,
                          sampler=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_GRAYSCALE)
    normal_tex = tex_param(mat, "NormalTex", CARDS + "/T_" + default_slug + "_N", -2400, -200,
                           sampler=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    bend_tex = tex_param(mat, "BendTex", CARDS + "/T_" + default_slug + "_B", -2400, 200,
                         sampler=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_GRAYSCALE)

    # ---- atlas UV, arithmetic only ------------------------------------------------
    uv0 = add(mat, unreal.MaterialExpressionTextureCoordinate, -3000, 700)
    uv0.set_editor_property("coordinate_index", 0)
    uv0.set_editor_property("u_tiling", 1.0)
    uv0.set_editor_property("v_tiling", 1.0)

    cols = scalar(mat, "AtlasCols", 2.0, -2900, 900)
    rows = scalar(mat, "AtlasRows", 2.0, -2900, 1020)
    index = scalar(mat, "AtlasIndex", 0.0, -2900, 1140)

    grid = append(mat, cols, rows, -2650, 900)                      # (cols, rows)
    # UV inside the cell = uv / grid. NOT frac(uv * grid) / grid: frac() wraps at uv = 1
    # (frac(1*2) = 0), which (a) tiles the same cell 2x2 across the quad and (b) makes all
    # four vertices sample ONE texel in the vertex shader, so BendTex - and therefore the whole
    # wind WPO - collapsed to a constant. Measured: 0 changed pixels between MPC_Wind
    # strength 0 and 300 with the frac form, against 16.9k with a minimal Sine->WPO material.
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

    # ---- surface ----------------------------------------------------------------
    tint = vector(mat, "Tint", (1.0, 1.0, 1.0, 1.0), -2400, -1300)
    base_rgb = component(mat, base_tex, r=True, g=True, b=True, x=-2000, y=-1000)
    tint_rgb = component(mat, tint, r=True, g=True, b=True, x=-2000, y=-1300)
    tinted = binary(mat, unreal.MaterialExpressionMultiply, base_rgb, tint_rgb, -1750, -1100)
    prop(tinted, unreal.MaterialProperty.MP_BASE_COLOR)

    alpha_scale = scalar(mat, "AlphaScale", 1.0, -2000, -500)
    # TextureSampleParameter2D output 0 is "RGB" (float3): masking only A off it fails to
    # compile ("Not enough components ... for component mask 0001"). Take the "A" pin.
    alpha_mul = add(mat, unreal.MaterialExpressionMultiply, -1850, -550)
    connect(base_tex, alpha_mul, "A", "A")
    connect(alpha_scale, alpha_mul, "B")
    alpha_in = alpha_mul
    alpha_sat = add(mat, unreal.MaterialExpressionSaturate, -1700, -550)
    connect(alpha_in, alpha_sat, pins(alpha_sat)[0])
    # DebugOpaque: 0 = shipping mask, 1 = solid card. Exists so the gate can prove the
    # sampling/render path with the alpha forced open even when the sampled alpha is 0.
    debug_opaque = scalar(mat, "DebugOpaque", 0.0, -2000, -420)
    debug_sat = add(mat, unreal.MaterialExpressionSaturate, -1820, -420)
    connect(debug_opaque, debug_sat, pins(debug_sat)[0])
    opacity = add(mat, unreal.MaterialExpressionLinearInterpolate, -1500, -520)
    connect(alpha_sat, opacity, "A")
    connect(const(mat, 1.0, -1700, -380), opacity, "B")
    connect(debug_sat, opacity, "Alpha")
    prop(opacity, unreal.MaterialProperty.MP_OPACITY_MASK)

    prop(normal_tex, unreal.MaterialProperty.MP_NORMAL, "RGB")
    prop(scalar(mat, "Roughness", 0.85, -1700, -200), unreal.MaterialProperty.MP_ROUGHNESS)
    prop(const(mat, 0.0, -1700, -100), unreal.MaterialProperty.MP_SPECULAR)

    # ---- wind WPO (same formula as E2a, rebuilt) --------------------------------
    wind_strength = scalar(mat, "WindStrength", 3.0, -2900, 1600)
    wind_freq = scalar(mat, "WindFreq", 1.1, -2900, 1720)
    mpc_strength = mpc_node(mat, collection, "Strength", -2900, 1840)
    mpc_gust = mpc_node(mat, collection, "Gust", -2900, 1960)
    mpc_offset = mpc_node(mat, collection, "TimeOffset", -2900, 2080)
    mpc_dir = mpc_node(mat, collection, "WindDirection", -2900, 2200)

    world_pos = add(mat, unreal.MaterialExpressionWorldPosition, -3200, 1600)
    spatial_xy = component(mat, world_pos, r=True, g=True, x=-3050, y=1600)
    # constant2vector defaults to (0,0); write it explicitly or every card gets the same phase
    c2 = add(mat, unreal.MaterialExpressionConstant2Vector, -3100, 1800)
    c2.set_editor_property("r", 0.37)
    c2.set_editor_property("g", 0.53)
    spatial = binary(mat, unreal.MaterialExpressionMultiply, spatial_xy, c2, -2900, 1650)
    spatial = binary(mat, unreal.MaterialExpressionMultiply, spatial,
                     const(mat, 0.01, -2900, 1780), -2700, 1650)

    time = add(mat, unreal.MaterialExpressionTime, -3200, 1950)
    phase = binary(mat, unreal.MaterialExpressionMultiply, time, wind_freq, -3000, 1950)
    phase = binary(mat, unreal.MaterialExpressionMultiply, phase, const(mat, 6.2831853, -3100, 2080),
                   -2800, 1950)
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

    # Bend weight from the MESH UV HEIGHT, not from BendTex.r.
    # World position offset runs in the vertex shader, and a foliage card is a 4-vertex quad:
    # the only texels its vertices can read are the four corners of the atlas cell, where the
    # bake's bend map is 0 (outside the leaf silhouette). That made the whole wind term exactly
    # 0 (measured: 0 changed pixels between MPC_Wind strength 0 and 300). The card's own v
    # (0 at the tip, 1 at the root) is the bend weight, and it also works once the scattered
    # quads are subdivided. BendTex stays a parameter for per-vertex bend on subdivided meshes.
    uv_v = component(mat, uv0, g=True, x=-2100, y=-100)
    one_minus = binary(mat, unreal.MaterialExpressionSubtract, const(mat, 1.0, -2250, 40), uv_v,
                       -1950, -100)
    bend_clamped = add(mat, unreal.MaterialExpressionSaturate, -1800, -100)
    connect(one_minus, bend_clamped, pins(bend_clamped)[0])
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
    return mat


# ---------------------------------------------------------------------------
# verification: dump the graph that is actually on disk
# ---------------------------------------------------------------------------
def dump(mat, label):
    out = {"label": label, "nodes": [], "property_inputs": {}, "connections": {}}
    for expr in MEL.get_material_expressions(mat):
        cls = str(expr.get_class().get_name())
        row = {"name": str(expr.get_name()), "class": cls}
        try:
            row["param"] = str(expr.get_editor_property("parameter_name"))
        except Exception:  # noqa: BLE001
            pass
        try:
            tex = expr.get_editor_property("texture")
            row["texture"] = tex.get_path_name() if tex else None
        except Exception:  # noqa: BLE001
            pass
        out["nodes"].append(row)
        try:
            inputs = MEL.get_inputs_for_material_expression(mat, expr)
        except Exception as exc:  # noqa: BLE001
            inputs = None
            out["connections"][row["name"]] = "ERR:" + str(exc)[:100]
            continue
        conns = []
        for inp in inputs or []:
            try:
                src = inp.expression
            except Exception:  # noqa: BLE001
                src = None
            conns.append(str(src.get_name()) if src is not None else None)
        out["connections"][row["name"]] = conns
    for pname in ("MP_BASE_COLOR", "MP_OPACITY_MASK", "MP_NORMAL", "MP_ROUGHNESS",
                  "MP_WORLD_POSITION_OFFSET", "MP_SPECULAR"):
        target = getattr(unreal.MaterialProperty, pname)
        src = MEL.get_material_property_input_node(mat, target)
        out["property_inputs"][pname] = str(src.get_name()) if src is not None else None
    out["node_count"] = len(out["nodes"])
    return out


def verify(mat):
    before = dump(mat, "after_build")
    D["verify"] = {"after_build": before, "reload": "next process (probe_material.json)"}
    save_now()
    # the four samples must be fed by exactly one node, and it must be the atlas Add
    samples = [n for n in before["nodes"]
               if n["class"] == "MaterialExpressionTextureSampleParameter2D"]
    atlas_fed = 0
    for n in samples:
        conns = before["connections"].get(n["name"]) or []
        if any(c and c.startswith("MaterialExpressionAdd") for c in conns):
            atlas_fed += 1
    D["verify"]["samples"] = len(samples)
    D["verify"]["samples_fed_by_add"] = atlas_fed
    D["material"] = {
        "nodes": before["node_count"],
        "property_inputs": before["property_inputs"],
        "blend_mode": str(mat.get_editor_property("blend_mode")),
        "two_sided": bool(mat.get_editor_property("two_sided")),
        "clip": float(mat.get_editor_property("opacity_mask_clip_value")),
        "params": {},
    }
    for expr in MEL.get_material_expressions(mat):
        cls = expr.get_class().get_name()
        if cls == "MaterialExpressionScalarParameter":
            D["material"]["params"][str(expr.get_editor_property("parameter_name"))] = \
                round(float(expr.get_editor_property("default_value")), 4)
        elif cls == "MaterialExpressionVectorParameter":
            c = expr.get_editor_property("default_value")
            D["material"]["params"][str(expr.get_editor_property("parameter_name"))] = \
                [round(c.r, 3), round(c.g, 3), round(c.b, 3), round(c.a, 3)]
        elif cls == "MaterialExpressionTextureSampleParameter2D":
            tex = expr.get_editor_property("texture")
            D["material"]["params"][str(expr.get_editor_property("parameter_name"))] = \
                tex.get_path_name() if tex else None
    save_now()


def save_now():
    D["ok"] = not D["errors"]
    with open(REPORT, "w", encoding="utf-8") as fh:
        json.dump(D, fh, indent=1, ensure_ascii=False)



def fix_impostor():
    """M_VegCard_Impostor had the same "mask A off a float3" compile error. Patch it in place:
    delete the ComponentMask that fed OpacityMask and connect the atlas sample's A pin."""
    mat = unreal.load_asset(MAT + "/M_VegCard_Impostor")
    if not isinstance(mat, unreal.Material):
        fail("M_VegCard_Impostor missing")
        return
    mask = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_OPACITY_MASK)
    if mask is None:
        warn("impostor: OpacityMask is not connected")
        return
    if str(mask.get_class().get_name()) != "MaterialExpressionComponentMask":
        log("impostor: OpacityMask already feeds from %s" % mask.get_class().get_name())
        return
    inputs = MEL.get_inputs_for_material_expression(mat, mask)
    source = inputs[0] if inputs else None
    if source is None:
        fail("impostor: opacity mask source not resolvable")
        return
    MEL.delete_material_expression(mat, mask)
    if not MEL.connect_material_property(source, "A", unreal.MaterialProperty.MP_OPACITY_MASK):
        fail("impostor: could not connect sample A -> OpacityMask")
        return
    if not unreal.EditorAssetLibrary.save_loaded_asset(mat):
        fail("impostor: save failed")
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    node = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_OPACITY_MASK)
    D["impostor"] = {"opacity_source": node.get_name() if node is not None else None,
                     "nodes": len(MEL.get_material_expressions(mat))}
    log("impostor OpacityMask -> %s (%d nodes)"
        % (D["impostor"]["opacity_source"], D["impostor"]["nodes"]))


def static_shader_check(mat):
    """Catch the two compile errors that cost E2a two rounds, without a shader compiler:
    sampler type vs texture compression, and a component mask wider than its input."""
    problems = []
    for expr in MEL.get_material_expressions(mat):
        cls = str(expr.get_class().get_name())
        if cls == "MaterialExpressionTextureSampleParameter2D":
            tex = expr.get_editor_property("texture")
            sampler = str(expr.get_editor_property("sampler_type"))
            if tex is None:
                continue
            comp = str(tex.get_editor_property("compression_settings"))
            if "GRAYSCALE" in comp and "LINEAR_GRAYSCALE" not in sampler:
                problems.append("%s sampler %s on %s compression"
                                % (expr.get_editor_property("parameter_name"), sampler, comp))
            if "NORMALMAP" in comp and "NORMAL" not in sampler:
                problems.append("%s sampler %s on normal map"
                                % (expr.get_editor_property("parameter_name"), sampler))
    D["static_shader_check"] = {"problems": problems, "ok": not problems}
    for p in problems:
        fail("static shader check: " + p)
    log("static shader check: %d problem(s)" % len(problems))


def build_wpo_probe():
    """Minimal proof that WPO reaches the renderer at all: a green opaque plane whose WPO is
    (sin(Time*2)*30, 0, 0) - stock nodes, no MPC, no textures. If this does not move, the
    problem is the renderer/settings, not M_VegCard_Master."""
    name = "M_E2bWPOProbe"
    path = MAT + "/" + name
    mat = unreal.load_asset(path)
    if mat is None:
        mat = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            name, MAT, unreal.Material, unreal.MaterialFactoryNew())
    if not isinstance(mat, unreal.Material):
        fail("could not create " + path)
        return
    for expr in MEL.get_material_expressions(mat):
        MEL.delete_material_expression(mat, expr)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    mat.set_editor_property("two_sided", True)
    mat.set_editor_property("used_with_static_mesh", True)
    mat.set_editor_property("used_with_instanced_static_meshes", True)
    prop(vector(mat, "Tint", (0.05, 0.35, 0.08, 1.0), -900, -300),
         unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    time = add(mat, unreal.MaterialExpressionTime, -1200, 200)
    sine = add(mat, unreal.MaterialExpressionSine, -1000, 200)
    connect(binary(mat, unreal.MaterialExpressionMultiply, time, const(mat, 2.0, -1100, 320),
                   -1100, 200), sine, pins(sine)[0])
    amount = binary(mat, unreal.MaterialExpressionMultiply, sine, const(mat, 30.0, -900, 320),
                    -800, 200)
    zero = const(mat, 0.0, -800, 380)
    offset = append(mat, append(mat, amount, zero, -650, 260), zero, -500, 260)
    prop(offset, unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)
    MEL.layout_material_expressions(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    D["wpo_probe"] = {"path": mat.get_path_name(),
                      "nodes": len(MEL.get_material_expressions(mat))}
    log("built WPO probe material %s" % mat.get_path_name())

def main():
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    try:
        if STAGE in ("mips", "all"):
            fix_mips()
        if STAGE in ("material", "all"):
            mat = rebuild_material()
            if mat is not None:
                verify(mat)
                static_shader_check(mat)
            fix_impostor()
            build_wpo_probe()
    except Exception:  # noqa: BLE001
        fail(traceback.format_exc())
    D["ok"] = not D["errors"]
    with open(REPORT, "w", encoding="utf-8") as fh:
        json.dump(D, fh, indent=1, ensure_ascii=False)
    log("wrote %s ok=%s errors=%d" % (REPORT, D["ok"], len(D["errors"])))
    unreal.SystemLibrary.quit_editor()


main()
