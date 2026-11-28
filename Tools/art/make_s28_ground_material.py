"""world - S28: M_Ground multi-layer PBR (grass / dirt / rock / sand / snow).

Replaces the S21/S24 vertex-colour-only ground with five 2K PBR layers:
  * weights from the terrain vertex colour (R=plains green, G=sand, B=forest)
    + slope (world normal Z) + height (snow line), all normalised;
  * each layer contributes albedo + tangent normal + roughness;
  * M_Ground is the PBR terrain material; the old graph is preserved as
    M_GroundLegacy and used by MI_Ground (far plane / cube fallback) and
    MI_GroundTerrainLegacy (before/after screenshots).

Textures are imported from G:\\ResourceLibrary (ambientCG 2K JPG, CC0) into
/Game/Realistic/Materials/S28/Textures.

Run (full editor; needs material compile + asset save):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=Tools/art/make_s28_ground_material.py \
      -unattended -nullrhi -nosplash -stdout
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
SRC = "G:/ResourceLibrary/materials"
MAT = "/Game/Art/Materials"
TEX = "/Game/Realistic/Materials/S28/Textures"
REPORT = PROJECT_DIR + "/build/s28/ground_report.json"

# prefix -> (source folder, ambientCG id, source page)
LAYERS = {
    "Grass": ("acg_s28_grass001", "Grass001", "https://ambientcg.com/view?id=Grass001"),
    "Dirt": ("acg_s28_ground048", "Ground048", "https://ambientcg.com/view?id=Ground048"),
    "Rock": ("acg_s28_rock030", "Rock030", "https://ambientcg.com/view?id=Rock030"),
    "Sand": ("acg_s28_ground054", "Ground054", "https://ambientcg.com/view?id=Ground054"),
    "Snow": ("acg_s28_snow006", "Snow006", "https://ambientcg.com/view?id=Snow006"),
}
# layer UV scale (1 cm); 300 = one texture tile per 3 m
UV_SCALE_CM = {"Grass": 300.0, "Dirt": 400.0, "Rock": 600.0, "Sand": 350.0, "Snow": 700.0}

DATA = {"textures": [], "material": "", "ok": False, "errors": []}
WP_NODE = None
VC_NODE = None
VN_NODE = None


def log(msg):
    print("S28G " + msg)


def fail(msg):
    DATA["errors"].append(msg)
    log("ERROR " + msg)


def mel():
    return unreal.MaterialEditingLibrary


def tools():
    return unreal.AssetToolsHelpers.get_asset_tools()


def add_expr(mat, cls, x, y):
    node = mel().create_material_expression(mat, cls, x, y)
    if node is None:
        raise RuntimeError("create_material_expression failed: %s" % cls)
    return node


def inp(dst, index=0):
    return str(mel().get_material_expression_input_names(dst)[index])


def connect(src, dst, dst_index=0, src_out=""):
    name = inp(dst, dst_index)
    if not mel().connect_material_expressions(src, src_out, dst, name):
        raise RuntimeError("connect failed %s -> %s.%s" % (src.get_name(), dst.get_name(), name))


def setp(node, prop, value):
    try:
        node.set_editor_property(prop, value)
    except Exception as exc:  # noqa: BLE001
        log("PROP_WARN %s.%s: %r" % (node.get_class().get_name(), prop, exc))


def scalar(mat, name, value, x, y):
    node = add_expr(mat, unreal.MaterialExpressionScalarParameter, x, y)
    setp(node, "parameter_name", name)
    setp(node, "default_value", float(value))
    return node


def mask_of(mat, src, r=False, g=False, b=False, a=False, x=0, y=0):
    node = add_expr(mat, unreal.MaterialExpressionComponentMask, x, y)
    for attr, on in (("r", r), ("g", g), ("b", b), ("a", a)):
        setp(node, attr, on)
    connect(src, node)
    return node


def sub(a, b, x, y):
    node = add_expr(a["mat"], unreal.MaterialExpressionSubtract, x, y)
    connect(a["expr"], node, 0)
    connect(b["expr"], node, 1)
    return {"mat": a["mat"], "expr": node}


def add(a, b, x, y):
    node = add_expr(a["mat"], unreal.MaterialExpressionAdd, x, y)
    connect(a["expr"], node, 0)
    connect(b["expr"], node, 1)
    return {"mat": a["mat"], "expr": node}


def mul(a, b, x, y):
    node = add_expr(a["mat"], unreal.MaterialExpressionMultiply, x, y)
    connect(a["expr"], node, 0)
    connect(b["expr"], node, 1)
    return {"mat": a["mat"], "expr": node}


def mulc(a, value, x, y):
    node = add_expr(a["mat"], unreal.MaterialExpressionMultiply, x, y)
    setp(node, "const_b", float(value))
    connect(a["expr"], node, 0)
    return {"mat": a["mat"], "expr": node}


def div(a, b, x, y):
    node = add_expr(a["mat"], unreal.MaterialExpressionDivide, x, y)
    connect(a["expr"], node, 0)
    connect(b["expr"], node, 1)
    return {"mat": a["mat"], "expr": node}


def sat(a, x, y):
    node = add_expr(a["mat"], unreal.MaterialExpressionSaturate, x, y)
    connect(a["expr"], node)
    return {"mat": a["mat"], "expr": node}


def one_minus(a, x, y):
    node = add_expr(a["mat"], unreal.MaterialExpressionOneMinus, x, y)
    connect(a["expr"], node)
    return {"mat": a["mat"], "expr": node}


def absnode(a, x, y):
    node = add_expr(a["mat"], unreal.MaterialExpressionAbs, x, y)
    connect(a["expr"], node)
    return {"mat": a["mat"], "expr": node}


def lerp(a, b, alpha, x, y):
    node = add_expr(a["mat"], unreal.MaterialExpressionLinearInterpolate, x, y)
    connect(a["expr"], node, 0)
    connect(b["expr"], node, 1)
    connect(alpha["expr"], node, 2)
    return {"mat": a["mat"], "expr": node}


def make_texture(rel_folder, prefix, map_name, suffix, srgb, compression):
    src = SRC + "/" + rel_folder + "/" + prefix + "_2K-JPG_" + suffix
    if not os.path.exists(src.replace("/", "\\")):
        fail("missing texture source " + src)
        return None
    name = "T_S28_%s_%s" % (prefix.split("0")[0] if False else map_name, suffix.split(".")[0])
    dest = TEX + "/" + name
    existing = unreal.load_asset(dest)
    if existing is None:
        task = unreal.AssetImportTask()
        task.set_editor_property("filename", src)
        task.set_editor_property("destination_path", TEX)
        task.set_editor_property("destination_name", name)
        task.set_editor_property("automated", True)
        task.set_editor_property("replace_existing", True)
        task.set_editor_property("save", True)
        tools().import_asset_tasks([task])
        existing = unreal.load_asset(dest)
    if existing is None:
        fail("texture import failed " + src)
        return None
    setp(existing, "srgb", srgb)
    setp(existing, "compression_settings", compression)
    try:
        existing.set_editor_property("compression_no_alpha", True)
    except Exception:
        pass
    unreal.EditorAssetLibrary.save_loaded_asset(existing)
    DATA["textures"].append({"name": name, "source": src, "srgb": srgb})
    log("texture %s" % name)
    return existing


def build_layer(mat, prefix, x, y, full_pbr=True):
    base = make_texture(LAYERS[prefix][0], LAYERS[prefix][1], prefix, "Color.jpg", True,
                        unreal.TextureCompressionSettings.TC_DEFAULT)
    # Dirt is the grass/rock transition layer: albedo only (uses the grass normal/roughness
    # in the blend) so the material stays inside the 16-sampler SM5 limit. All five 2K
    # material sets are still imported; the dirt normal/rough maps are kept on disk for a
    # future Texture2DArray pass.
    # All five sets are imported in full (albedo + normal + roughness). The dirt
    # normal/roughness maps are not sampled by the 13-sampler graph yet (SM5 limit),
    # but they are part of the imported set for a future Texture2DArray pass.
    normal = make_texture(LAYERS[prefix][0], LAYERS[prefix][1], prefix, "NormalGL.jpg", False,
                          unreal.TextureCompressionSettings.TC_NORMALMAP)
    rough = make_texture(LAYERS[prefix][0], LAYERS[prefix][1], prefix, "Roughness.jpg", False,
                         unreal.TextureCompressionSettings.TC_DEFAULT)
    if base is None or normal is None or rough is None:
        return None

    uv = scalar(mat, prefix + "UVScale", 1.0 / UV_SCALE_CM[prefix], x - 520, y - 360)
    wp = WP_NODE
    wp_xy = mask_of(mat, wp, r=True, g=True, x=-1100, y=y)
    uv_mul = add_expr(mat, unreal.MaterialExpressionMultiply, -900, y - 360)
    connect(wp_xy, uv_mul, 0)
    connect(uv, uv_mul, 1)

    albedo = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -700, y)
    setp(albedo, "parameter_name", "T_%s_Color" % prefix)
    setp(albedo, "texture", base)
    connect(uv_mul, albedo, 0)

    if not full_pbr:
        return {"albedo": {"mat": mat, "expr": albedo}, "normal": None, "rough": None}

    nrm = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -700, y - 260)
    setp(nrm, "parameter_name", "T_%s_Normal" % prefix)
    setp(nrm, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    setp(nrm, "texture", normal)
    connect(uv_mul, nrm, 0)

    rgh = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -700, y + 260)
    setp(rgh, "parameter_name", "T_%s_Rough" % prefix)
    setp(rgh, "texture", rough)
    connect(uv_mul, rgh, 0)
    rgh_r = mask_of(mat, rgh, r=True, x=-480, y=y + 260)

    return {"albedo": {"mat": mat, "expr": albedo}, "normal": {"mat": mat, "expr": nrm},
            "rough": {"mat": mat, "expr": rgh_r}}


def main():
    global DATA, WP_NODE, VC_NODE, VN_NODE
    log("project=%s" % PROJECT_DIR)
    if not unreal.EditorAssetLibrary.does_directory_exist("/Game/Realistic/Materials/S28"):
        unreal.EditorAssetLibrary.make_directory("/Game/Realistic/Materials/S28")
    if not unreal.EditorAssetLibrary.does_directory_exist(TEX):
        unreal.EditorAssetLibrary.make_directory(TEX)

    legacy = unreal.load_asset(MAT + "/M_GroundLegacy")
    ground = unreal.load_asset(MAT + "/M_Ground")
    if ground is None:
        fail("M_Ground missing")
        return
    if legacy is None:
        legacy = tools().duplicate_asset("M_GroundLegacy", MAT, ground)
        if legacy is None:
            fail("could not duplicate M_GroundLegacy")
            return
        unreal.EditorAssetLibrary.save_loaded_asset(legacy)
        log("M_GroundLegacy created")
    else:
        log("M_GroundLegacy exists")

    for expr in mel().get_material_expressions(ground):
        mel().delete_material_expression(ground, expr)

    WP_NODE = add_expr(ground, unreal.MaterialExpressionWorldPosition, -1500, 200)
    VC_NODE = add_expr(ground, unreal.MaterialExpressionVertexColor, -1500, -300)
    VN_NODE = add_expr(ground, unreal.MaterialExpressionVertexNormalWS, -1500, -700)
    vc = VC_NODE
    vn = VN_NODE
    wp = WP_NODE

    layers = {}
    for index, prefix in enumerate(("Grass", "Dirt", "Rock", "Sand", "Snow")):
        layers[prefix] = build_layer(ground, prefix, -300 + index * 30, -900 + index * 700,
                                     full_pbr=(prefix != "Dirt"))
    if any(layer is None for layer in layers.values()):
        fail("one or more layers failed")
        return

    vc_r = mask_of(ground, vc, r=True, x=-1200, y=-300)
    vc_g = mask_of(ground, vc, g=True, x=-1200, y=-200)
    vc_b = mask_of(ground, vc, b=True, x=-1200, y=-100)
    vn_z = mask_of(ground, vn, b=True, x=-1200, y=-700)
    wp_z = mask_of(ground, WP_NODE, b=True, x=-1200, y=-900)

    zero = {"mat": ground, "expr": None}

    def wrap(expr):
        return {"mat": ground, "expr": expr}

    # rock = 1 - (R+G+B), clamped
    sum_rgb = add(wrap(vc_r), wrap(vc_g), -1000, -220)
    sum_rgb = add(sum_rgb, wrap(vc_b), -850, -160)
    rock = sat(one_minus(sum_rgb, -700, -160), -550, -160)

    # slope rock: 1 - normalZ pushes rock onto cliffs
    slope = one_minus(absnode(wrap(vn_z), -1000, -700), -850, -700)
    slope_start = scalar(ground, "SlopeRockStart", 0.10, -1000, -560)
    slope_range = scalar(ground, "SlopeRockRange", 0.30, -1000, -620)
    slope_rock = sat(div(sub(slope, wrap(slope_start), -700, -700), wrap(slope_range), -550, -700), -400, -700)

    # base weights: forest floor is half dirt, plains is grass, desert is sand
    grass_w = add(wrap(vc_r), mulc(wrap(vc_b), 0.35, -1000, -400), -850, -400)
    dirt_w = mulc(wrap(vc_b), 0.65, -1000, -340)
    sand_w = wrap(vc_g)
    rock_w = rock

    non_rock = add(add(grass_w, dirt_w, -700, -420), sand_w, -550, -420)
    keep = one_minus(slope_rock, -400, -560)
    grass_w = mul(grass_w, keep, -550, -400)
    dirt_w = mul(dirt_w, keep, -550, -340)
    sand_w = mul(sand_w, keep, -550, -280)
    rock_w = add(rock_w, mul(non_rock, slope_rock, -400, -500), -250, -500)

    # snow: height * flatness, sand suppresses it
    snow_line = scalar(ground, "SnowLineCm", 5000.0, -1000, -1000)
    snow_fade = scalar(ground, "SnowFadeCm", 900.0, -1000, -1060)
    snow_h = sat(div(sub(wrap(wp_z), wrap(snow_line), -700, -1000), wrap(snow_fade), -550, -1000), -400, -1000)
    snow_flat = sat(div(sub(wrap(vn_z), wrap(scalar(ground, "SnowSlopeMin", 0.60, -1000, -1200)), -700, -1200),
                        wrap(scalar(ground, "SnowSlopeRange", 0.35, -1000, -1260)), -550, -1200), -400, -1200)
    sand_gate = sat(one_minus(mulc(sand_w, 0.85, -400, -300), -250, -300), -100, -300)
    snow_w = mul(mul(snow_h, snow_flat, -250, -1100), sand_gate, -100, -1100)

    # normalise weights
    total = add(add(add(add(grass_w, dirt_w, -250, -200), sand_w, -100, -200), rock_w, 50, -200), snow_w, 200, -200)
    inv_total = {"mat": ground, "expr": add_expr(ground, unreal.MaterialExpressionDivide, 350, -200)}
    setp(inv_total["expr"], "const_a", 1.0)
    connect(total["expr"], inv_total["expr"], 1)
    weights = {}
    for name, weight in (("Grass", grass_w), ("Dirt", dirt_w), ("Rock", rock_w), ("Sand", sand_w), ("Snow", snow_w)):
        weights[name] = mul(weight, inv_total, 600, -300 + len(weights) * 120)

    color = None
    rough = None
    normal = None
    for name in ("Grass", "Dirt", "Rock", "Sand", "Snow"):
        c = mulc(wrap(layers[name]["albedo"]["expr"]), 1.0, 900, -600)
        # albedo is a vector; multiply by scalar weight
        cm = add_expr(ground, unreal.MaterialExpressionMultiply, 1050, -700 - len(name) * 10)
        connect(layers[name]["albedo"]["expr"], cm, 0)
        connect(weights[name]["expr"], cm, 1)
        color = wrap(cm) if color is None else add(color, wrap(cm), 1250, -700)

        rough_source = layers[name] if layers[name]["rough"] is not None else layers["Grass"]
        rm = add_expr(ground, unreal.MaterialExpressionMultiply, 1050, 100)
        connect(rough_source["rough"]["expr"], rm, 0)
        connect(weights[name]["expr"], rm, 1)
        rough = wrap(rm) if rough is None else add(rough, wrap(rm), 1250, 100)

        normal_source = layers[name] if layers[name]["normal"] is not None else layers["Grass"]
        nm = add_expr(ground, unreal.MaterialExpressionMultiply, 1050, 400)
        connect(normal_source["normal"]["expr"], nm, 0)
        connect(weights[name]["expr"], nm, 1)
        normal = wrap(nm) if normal is None else add(normal, wrap(nm), 1250, 400)

    normal_norm = add_expr(ground, unreal.MaterialExpressionNormalize, 1450, 400)
    connect(normal["expr"], normal_norm)

    mel().connect_material_property(color["expr"], "", unreal.MaterialProperty.MP_BASE_COLOR)
    mel().connect_material_property(normal_norm, "", unreal.MaterialProperty.MP_NORMAL)
    mel().connect_material_property(rough["expr"], "", unreal.MaterialProperty.MP_ROUGHNESS)
    metallic = add_expr(ground, unreal.MaterialExpressionConstant, 1450, 650)
    setp(metallic, "r", 0.0)
    mel().connect_material_property(metallic, "", unreal.MaterialProperty.MP_METALLIC)

    try:
        ground.set_editor_property("used_with_static_mesh", True)
        ground.set_editor_property("used_with_instanced_static_meshes", True)
    except Exception as exc:  # noqa: BLE001
        log("ground flags: %r" % (exc,))

    mel().layout_material_expressions(ground)
    compiled = mel().recompile_material(ground)
    log("M_Ground recompile=%s" % ("OK" if compiled else "FAILED"))
    if not compiled:
        fail("M_Ground recompile failed")
    unreal.EditorAssetLibrary.save_loaded_asset(ground)
    DATA["material"] = ground.get_path_name()

    # ---- instances: keep MI_Ground on the legacy graph, terrain on PBR ----
    def get_or_make_instance(name, parent):
        path = MAT + "/" + name
        inst = unreal.load_asset(path)
        if inst is None:
            inst = tools().create_asset(name, MAT, unreal.MaterialInstanceConstant,
                                        unreal.MaterialInstanceConstantFactoryNew())
        mel().set_material_instance_parent(inst, parent)
        return inst

    legacy_params = {
        "BaseColor": unreal.LinearColor(0.085, 0.090, 0.100, 1.0),
        "LineColor": unreal.LinearColor(0.032, 0.035, 0.042, 1.0),
        "GrassColor": unreal.LinearColor(0.085, 0.115, 0.045, 1.0),
        "ForestColor": unreal.LinearColor(0.018, 0.052, 0.014, 1.0),
        "SandColor": unreal.LinearColor(0.28, 0.235, 0.155, 1.0),
        "RockColor": unreal.LinearColor(0.10, 0.098, 0.094, 1.0),
        "SnowColor": unreal.LinearColor(0.58, 0.62, 0.68, 1.0),
        "SnowLineCm": 7000.0, "SnowFadeCm": 900.0, "SnowSlopeMin": 0.55, "SnowSlopeRange": 0.45,
        "SnowRoughness": 0.55, "NoiseStrength": 0.14,
        "ScreeColor": unreal.LinearColor(0.205, 0.180, 0.150, 1.0), "ScreeStrength": 0.30,
        "Roughness": 0.9, "Metallic": 0.0, "Specular": 0.32, "InvTileSize": 0.01,
        "BiomeBlend": 1.0, "GridStrength": 0.18,
    }

    def set_params(inst, values):
        for key, value in values.items():
            if isinstance(value, unreal.LinearColor):
                mel().set_material_instance_vector_parameter_value(inst, key, value)
            else:
                mel().set_material_instance_scalar_parameter_value(inst, key, float(value))

    mi_ground = get_or_make_instance("MI_Ground", legacy)
    set_params(mi_ground, dict(legacy_params, BiomeBlend=0.0, GridStrength=1.0, NoiseStrength=0.10))
    unreal.EditorAssetLibrary.save_loaded_asset(mi_ground)

    mi_terrain = get_or_make_instance("MI_GroundTerrain", ground)
    set_params(mi_terrain, {
        "GrassUVScale": 1.0 / 300.0, "DirtUVScale": 1.0 / 400.0, "RockUVScale": 1.0 / 600.0,
        "SandUVScale": 1.0 / 350.0, "SnowUVScale": 1.0 / 700.0,
        "SnowLineCm": 5000.0, "SnowFadeCm": 800.0, "SnowSlopeMin": 0.10,
        "SnowSlopeRange": 0.35, "SlopeRockStart": 0.10, "SlopeRockRange": 0.30,
    })
    unreal.EditorAssetLibrary.save_loaded_asset(mi_terrain)

    mi_legacy = get_or_make_instance("MI_GroundTerrainLegacy", legacy)
    set_params(mi_legacy, dict(legacy_params, BiomeBlend=1.0, GridStrength=0.18))
    unreal.EditorAssetLibrary.save_loaded_asset(mi_legacy)
    log("instances: MI_Ground->M_GroundLegacy, MI_GroundTerrain->M_Ground, MI_GroundTerrainLegacy->M_GroundLegacy")

    DATA["ok"] = len(DATA["errors"]) == 0
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2, ensure_ascii=False)
    log("S28GROUND_OK" if DATA["ok"] else "S28GROUND_FAIL")
    unreal.SystemLibrary.quit_editor()


try:
    main()
except Exception:  # noqa: BLE001
    fail("fatal\n" + traceback.format_exc())
    DATA["ok"] = False
finally:
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2, ensure_ascii=False)
    if not DATA.get("ok"):
        log("S28GROUND_FAIL errors=%d" % len(DATA["errors"]))
    try:
        unreal.SystemLibrary.quit_editor()
    except Exception:
        pass





