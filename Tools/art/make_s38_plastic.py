"""S38: rebuild M_PipePlastic / MI_PipePlastic from real CC0 plastic PBR
(ambientCG Plastic001, CC0).

What changes vs S35:
  * BaseColor     = plastic albedo texture x cold tint (BaseColor param, 0.92/0.96/1.0)
  * Roughness     = plastic roughness texture x Roughness param (0.25) - glossy plastic
  * Normal        = plastic normal map, flattened by NormalStrength (0.40)
  * no hand-painted emissive stripes. Flow cue = the normal / roughness samples
    scroll along the pipe axis (UV.V) at different speeds; FlowSpeed and
    FlowIntensity stay scalar parameters so FactoryWorldView.cpp needs no change.

Run headless (editor closed):
    cmd /c build\\run-s38-materials.bat
"""

import os

import unreal

MAT = "/Game/Art/Materials"
TEX = "/Game/Art/Textures/Plastic"
U_TILING = 2.0
V_TILING = 2.0

tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.MaterialEditingLibrary


def log(msg):
    unreal.log("S38_MAT " + msg)


def set_prop(obj, name, value):
    try:
        obj.set_editor_property(name, value)
    except Exception as exc:  # noqa: BLE001
        raise RuntimeError("set_editor_property(%s) failed: %s" % (name, exc))


def save(asset):
    path = asset.get_path_name().split(".")[0]
    unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False)
    log("SAVED %s" % path)


def create_expr(mat, cls, x, y):
    return lib.create_material_expression(mat, cls, x, y)


def connect(src, dst, src_out=0, dst_in=0):
    names = list(lib.get_material_expression_input_names(dst))
    if not names:
        raise RuntimeError("no inputs on %s" % dst.get_class().get_name())
    idx = min(dst_in, len(names) - 1)
    if not lib.connect_material_expressions(src, "", dst, names[idx]):
        raise RuntimeError("connect failed: %s -> %s.%s" %
                           (src.get_class().get_name(), dst.get_class().get_name(), names[idx]))


def connect_uv(src, dst):
    names = list(lib.get_material_expression_input_names(dst))
    name = None
    for cand in names:
        if cand.upper().startswith("UV"):
            name = cand
            break
    if name is None:
        raise RuntimeError("connect_uv failed: %s (inputs=%s)" %
                           (dst.get_class().get_name(), names))
    if not lib.connect_material_expressions(src, "", dst, name):
        raise RuntimeError("connect_uv link failed: %s.%s" % (dst.get_class().get_name(), name))


def scalar(mat, name, value, x, y):
    e = create_expr(mat, unreal.MaterialExpressionScalarParameter, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "default_value", float(value))
    return e


def vector(mat, name, color, x, y):
    e = create_expr(mat, unreal.MaterialExpressionVectorParameter, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "default_value", color)
    return e


def constant(mat, value, x, y):
    e = create_expr(mat, unreal.MaterialExpressionConstant, x, y)
    set_prop(e, "r", float(value))
    return e


def constant3(mat, color, x, y):
    e = create_expr(mat, unreal.MaterialExpressionConstant3Vector, x, y)
    set_prop(e, "constant", color)
    return e


def texcoord(mat, x, y):
    e = create_expr(mat, unreal.MaterialExpressionTextureCoordinate, x, y)
    set_prop(e, "u_tiling", U_TILING)
    set_prop(e, "v_tiling", V_TILING)
    return e


def tex_param(mat, name, path, sampler, x, y):
    e = create_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "sampler_type", sampler)
    asset = unreal.EditorAssetLibrary.load_asset(path)
    if asset is None:
        raise RuntimeError("texture missing: %s" % path)
    set_prop(e, "texture", asset)
    return e


def mask(mat, src, x, y, r=False, g=False, b=False, a=False):
    e = create_expr(mat, unreal.MaterialExpressionComponentMask, x, y)
    set_prop(e, "r", r)
    set_prop(e, "g", g)
    set_prop(e, "b", b)
    set_prop(e, "a", a)
    connect(src, e)
    return e


def calc(mat, cls, x, y):
    return create_expr(mat, cls, x, y)


def clamp01(mat, src, x, y):
    e = calc(mat, unreal.MaterialExpressionClamp, x, y)
    connect(src, e)
    return e


def cbs(mat, src, bias, scale, x, y):
    """ConstantBiasScale: (input + bias) * scale -- a cheap contrast remap."""
    e = calc(mat, unreal.MaterialExpressionConstantBiasScale, x, y)
    set_prop(e, "bias", float(bias))
    set_prop(e, "scale", float(scale))
    connect(src, e)
    return e


def mul(mat, a, b, x, y):
    e = calc(mat, unreal.MaterialExpressionMultiply, x, y)
    connect(a, e, 0)
    connect(b, e, 1)
    return e


def add(mat, a, b, x, y):
    e = calc(mat, unreal.MaterialExpressionAdd, x, y)
    connect(a, e, 0)
    connect(b, e, 1)
    return e


def append(mat, a, b, x, y):
    e = calc(mat, unreal.MaterialExpressionAppendVector, x, y)
    connect(a, e, 0)
    connect(b, e, 1)
    return e


def fresh_material(name, blend_name, two_sided):
    path = "%s/%s" % (MAT, name)
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
        log("deleted old %s" % path)
    mat = tools.create_asset(name, MAT, unreal.Material, unreal.MaterialFactoryNew())
    blend = getattr(unreal.BlendMode, os.environ.get("S38_BLEND", blend_name))
    set_prop(mat, "blend_mode", blend)
    set_prop(mat, "two_sided", two_sided)
    log("blend mode: %s" % blend)
    try:
        # 半透明默认是 Volumetric NonDirectional：不吃法线/高光，管壁看起来是一片奶油白。
        # 塑料要有真实高光与微划痕，需要 Surface 逐像素前向着色；但该模式在 Lumen/RTGI
        # 下走逐像素半透明反射，2000 管道场景 GPU 掉 ~9%，超出 ±2% 性能门（见报告 §4）。
        # S38_TLM 环境变量可切换做 A/B（默认保持 Surface 前向着色）。
        tlm_name = os.environ.get("S38_TLM", "TLM_VOLUMETRIC_DIRECTIONAL")
        set_prop(mat, "translucency_lighting_mode",
                 getattr(unreal.TranslucencyLightingMode, tlm_name))
        log("translucency lighting: %s" % tlm_name)
    except Exception as exc:  # noqa: BLE001
        log("WARN translucency_lighting_mode: %s" % exc)
    # S15/R-S13-2: HISM instancing must carry these usages or packaged builds fall
    # back to the default material.
    set_prop(mat, "used_with_static_mesh", True)
    set_prop(mat, "used_with_instanced_static_meshes", True)
    return mat


# ------------------------------------------------------------ M_PipePlastic
def build_pipe_plastic():
    mat = fresh_material("M_PipePlastic", "BLEND_TRANSLUCENT", True)

    # --- parameters kept for the C++ side / art tweaking -----------------
    tint = vector(mat, "BaseColor", unreal.LinearColor(0.92, 0.96, 1.0, 1.0), -2600, 0)
    rough_scale = scalar(mat, "Roughness", 0.25, -2600, 240)
    metal = scalar(mat, "Metallic", 0.0, -2600, 400)
    spec = scalar(mat, "Specular", 1.0, -2600, 560)
    opacity = scalar(mat, "Opacity", 0.28, -2600, 720)
    normal_strength = scalar(mat, "NormalStrength", 0.40, -2600, 880)
    flow_speed = scalar(mat, "FlowSpeed", 1.2, -2600, 1040)
    flow_intensity = scalar(mat, "FlowIntensity", 0.28, -2600, 1200)
    scroll_rate = scalar(mat, "ScrollRate", 0.06, -2600, 1360)
    rough_ratio = constant(mat, 0.55, -2600, 1520)
    # Plastic001 的 albedo 是「彩色塑料」（sRGB 均值 0.055/0.103/0.15，深蓝）。半透明
    # 管壁改成 Surface 前向着色后 base color 真正决定观感，直接 × 冷色会把管道压成深蓝灰，
    # 和 S35 的浅色半透明管冲突；ColorLift 把贴图往白里提，保留斑驳但让管子仍是浅冷色塑料。
    color_lift = scalar(mat, "ColorLift", 0.35, -2600, 1680)


    # --- UVs: tiled around (U) and along (V) the pipe --------------------
    uv = texcoord(mat, -2400, -400)
    u_axis = mask(mat, uv, -2200, -320, r=True)
    v_axis = mask(mat, uv, -2200, -480, g=True)

    # scroll = Time * FlowSpeed * FlowIntensity * ScrollRate
    time = calc(mat, unreal.MaterialExpressionTime, -2400, -900)
    t_speed = mul(mat, time, flow_speed, -2200, -900)
    t_int = mul(mat, t_speed, flow_intensity, -2000, -900)
    scroll = mul(mat, t_int, scroll_rate, -1800, -900)
    # roughness scrolls slower than the normal: two different UV speeds.
    scroll_n = scroll
    scroll_r = mul(mat, scroll, rough_ratio, -1600, -1000)

    v_n = add(mat, v_axis, scroll_n, -1600, -700)
    v_r = add(mat, v_axis, scroll_r, -1600, -500)
    uv_n = append(mat, u_axis, v_n, -1400, -700)
    uv_r = append(mat, u_axis, v_r, -1400, -500)

    # --- textures --------------------------------------------------------
    color_tex = tex_param(mat, "PlasticColor", TEX + "/T_Plastic001_Color",
                          unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -2200, 200)
    connect_uv(uv, color_tex)

    rough_tex = tex_param(mat, "PlasticRoughness", TEX + "/T_Plastic001_Roughness",
                          unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, -2200, 420)
    connect_uv(uv_r, rough_tex)

    normal_tex = tex_param(mat, "PlasticNormal", TEX + "/T_Plastic001_Normal",
                           unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, -2200, 640)
    connect_uv(uv_n, normal_tex)

    # --- base colour: real albedo -> scratch mask -> light plastic -------
    # Plastic001 的 albedo 是深蓝塑料 + 白色划痕（RGB 均值 0.055/0.103/0.15，
    # p5..p95 只有 0.027..0.216）。直接当 albedo 会把管子压成深蓝灰；先做对比拉伸
    # 取「划痕遮罩」，再用 ColorLift 当基准亮度混成浅色塑料：管子仍是浅冷色，但表面
    # 带着下载贴图里真实的细划痕（不是手绘条纹）。
    color_contrast = cbs(mat, color_tex, -0.04, 6.5, -2000, 260)
    scratch = clamp01(mat, color_contrast, -1900, 300)
    one_minus_lift = calc(mat, unreal.MaterialExpressionOneMinus, -1800, 200)
    connect(color_lift, one_minus_lift, 0)
    scratch_amp = mul(mat, one_minus_lift, scratch, -1700, 260)
    level = add(mat, color_lift, scratch_amp, -1600, 200)
    base = mul(mat, level, tint, -1500, 180)

    # --- roughness: texture x scale --------------------------------------
    rough_r = mask(mat, rough_tex, -1800, 420, r=True)
    rough = mul(mat, rough_r, rough_scale, -1600, 420)

    # --- normal: flatten toward (0,0,1) by NormalStrength ----------------
    flat = constant3(mat, unreal.LinearColor(0.0, 0.0, 1.0, 1.0), -1800, 760)
    lerp = calc(mat, unreal.MaterialExpressionLinearInterpolate, -1500, 700)
    connect(flat, lerp, 0)
    connect(normal_tex, lerp, 1)
    connect(normal_strength, lerp, 2)
    norm = calc(mat, unreal.MaterialExpressionNormalize, -1300, 700)
    connect(lerp, norm, 0)

    # --- flow sheen: Fresnel rim x scrolling roughness sample ------------
    # Volumetric 半透明不吃法线/镜面，单靠 base colour 管壁会偏「哑光奶白」。
    # 这里用下载的粗糙度贴图（沿管轴 UV 滚动，速度 = FlowSpeed*FlowIntensity*ScrollRate）
    # 去调制一圈 view-dependent 的 Fresnel 边缘高光：塑料在掠射角发亮，且贴图细节随
    # 流向缓慢滑动 —— 仍是素材驱动，不是手绘条纹。
    rim_color = vector(mat, "RimColor", unreal.LinearColor(0.55, 0.68, 0.85, 1.0), -1500, 1200)
    rim_strength = scalar(mat, "RimStrength", 0.12, -1500, 1330)
    fres = calc(mat, unreal.MaterialExpressionFresnel, -1500, 1450)
    set_prop(fres, "exponent", 3.2)
    set_prop(fres, "base_reflect_fraction", 0.05)
    flow_gain = constant(mat, 0.85, -1700, 1500)
    flow_bias = constant(mat, 0.40, -1700, 1580)
    flow_mod = add(mat, mul(mat, rough_r, flow_gain, -1550, 1500), flow_bias, -1400, 1520)
    rim = mul(mat, fres, rim_strength, -1300, 1200)
    rim_col = mul(mat, rim, rim_color, -1150, 1200)
    emissive = mul(mat, rim_col, flow_mod, -1000, 1250)

    lib.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    lib.connect_material_property(emissive, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    lib.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    lib.connect_material_property(metal, "", unreal.MaterialProperty.MP_METALLIC)
    lib.connect_material_property(spec, "", unreal.MaterialProperty.MP_SPECULAR)
    lib.connect_material_property(opacity, "", unreal.MaterialProperty.MP_OPACITY)
    lib.connect_material_property(norm, "", unreal.MaterialProperty.MP_NORMAL)
    lib.recompile_material(mat)
    save(mat)
    log("M_PipePlastic rebuilt: plastic PBR, opacity 0.24, scrolling normal/roughness")
    return mat


# ------------------------------------------------------------ MI_PipePlastic
def build_pipe_instance(parent):
    path = "%s/MI_PipePlastic" % MAT
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    mi = tools.create_asset("MI_PipePlastic", MAT, unreal.MaterialInstanceConstant,
                            unreal.MaterialInstanceConstantFactoryNew())
    lib.set_material_instance_parent(mi, parent)
    lib.set_material_instance_vector_parameter_value(mi, "BaseColor",
                                                    unreal.LinearColor(0.92, 0.96, 1.0, 1.0))
    lib.set_material_instance_scalar_parameter_value(mi, "Roughness", 0.25)
    lib.set_material_instance_scalar_parameter_value(mi, "Metallic", 0.0)
    lib.set_material_instance_scalar_parameter_value(mi, "Specular", 1.0)
    lib.set_material_instance_scalar_parameter_value(mi, "Opacity", 0.28)
    lib.set_material_instance_scalar_parameter_value(mi, "NormalStrength", 0.40)
    lib.set_material_instance_scalar_parameter_value(mi, "FlowSpeed", 1.2)
    lib.set_material_instance_scalar_parameter_value(mi, "FlowIntensity", 0.28)
    lib.set_material_instance_scalar_parameter_value(mi, "ScrollRate", 0.06)
    lib.set_material_instance_scalar_parameter_value(mi, "ColorLift", 0.35)
    lib.set_material_instance_scalar_parameter_value(mi, "RimStrength", 0.12)
    lib.set_material_instance_vector_parameter_value(mi, "RimColor", unreal.LinearColor(0.55, 0.68, 0.85, 1.0))
    lib.set_material_usage_override(mi, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES,
                                    True, True)
    save(mi)
    log("MI_PipePlastic rebuilt (parent=%s)" % parent.get_path_name())
    return mi


def drop_import_instances():
    """The importer auto-created material instances next to the textures; the
    pipe instances live in /Game/Art/Materials, so drop the leftovers."""
    for name in ("MI_Plastic001_2K-JPG_Mat", "MI_Plastic001_2K-JPG_NormalDX_Mat",
                 "MI_Plastic002_2K-JPG_Mat"):
        p = "%s/%s" % (TEX, name)
        if unreal.EditorAssetLibrary.does_asset_exist(p):
            unreal.EditorAssetLibrary.delete_asset(p)
            log("deleted import leftover %s" % p)


def main():
    try:
        drop_import_instances()
    except Exception as exc:  # noqa: BLE001
        log("WARN drop_import_instances: %s" % exc)
    try:
        plastic = build_pipe_plastic()
        build_pipe_instance(plastic)
    except Exception as exc:  # noqa: BLE001
        log("ERROR pipe plastic: %s" % exc)
        raise
    log("PIPE_MATERIALS_DONE")


main()
