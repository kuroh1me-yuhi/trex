# S35 - 透明塑料管道 + 管内纸箱材质。
#   M_PipePlastic   : 半透明塑料管壁（TwoSided / Translucent / Opacity 0.32 - 0.45 可调），
#                     保留 UV.G 流动条纹自发光（FlowColor x FlowIntensity）。
#   MI_PipePlastic  : 浅蓝白塑料实例（代码里优先加载它，FlowIntensity 运行期调参）。
#   M_PipeItemBox   : 管内纸箱（Opaque，牛皮纸色 + ItemIcon 物品图标印花 + 轻微自发光），
#                     运行时按 ItemId 建 MID 换 ItemIcon（TextureParameter）。
# 只建/重建这三个资产；**不动 M_Pipe**（S13.3 的旧材质留在磁盘上做回退）。
# 运行（编辑器必须关闭）：
#   UnrealEditor-Cmd.exe E:\gameset\World.uproject -run=pythonscript
#       -script=E:\gameset\Tools\art\make_s35_pipe_materials.py -unattended -nullrhi -nosplash
import unreal

MAT = "/Game/Art/Materials"
lib = unreal.MaterialEditingLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()


def log(msg):
    unreal.log("S35_MAT " + msg)


def save(asset):
    path = asset.get_path_name().split(".")[0]
    unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False)
    log("SAVED %s" % path)


def create_expr(mat, cls, x, y):
    e = lib.create_material_expression(mat, cls, x, y)
    if e is None:
        raise RuntimeError("create_material_expression failed for %s" % cls)
    return e


def set_prop(expr, prop, value):
    try:
        expr.set_editor_property(prop, value)
    except Exception as exc:  # noqa: BLE001
        log("PROP_WARN %s.%s: %s" % (expr.get_class().get_name(), prop, exc))


def input_name(expr, index=0):
    names = lib.get_material_expression_input_names(expr)
    if not names:
        raise RuntimeError("no inputs on %s" % expr.get_class().get_name())
    return str(names[index])


def connect(src, dst, dst_index=0, src_out=""):
    names = lib.get_material_expression_input_names(dst)
    name = input_name(dst, dst_index)
    if not lib.connect_material_expressions(src, src_out, dst, name):
        raise RuntimeError("connect failed: %s -> %s.%s (inputs=%s)" %
                           (src.get_class().get_name(), dst.get_class().get_name(), name, names))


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


def mask(mat, src, x, y, r=False, g=False, b=False, a=False):
    e = create_expr(mat, unreal.MaterialExpressionComponentMask, x, y)
    set_prop(e, "r", r)
    set_prop(e, "g", g)
    set_prop(e, "b", b)
    set_prop(e, "a", a)
    connect(src, e)
    return e


def fresh_material(name, blend, two_sided):
    path = "%s/%s" % (MAT, name)
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
        log("deleted old %s" % path)
    mat = tools.create_asset(name, MAT, unreal.Material, unreal.MaterialFactoryNew())
    set_prop(mat, "blend_mode", blend)
    set_prop(mat, "two_sided", two_sided)
    # S15/R-S13-2：HISM 实例化渲染必须打这两个 usage，否则打包后静默退回默认材质
    set_prop(mat, "used_with_static_mesh", True)
    set_prop(mat, "used_with_instanced_static_meshes", True)
    return mat


# ------------------------------------------------------------ M_PipePlastic
def build_pipe_plastic():
    mat = fresh_material("M_PipePlastic", unreal.BlendMode.BLEND_TRANSLUCENT, True)

    # 管：浅蓝白塑料，粗糙度低无金属
    base = vector(mat, "BaseColor", unreal.LinearColor(0.72, 0.82, 0.90, 1.0), -900, 0)
    rough = scalar(mat, "Roughness", 0.12, -900, 220)
    metal = scalar(mat, "Metallic", 0.0, -900, 380)
    spec = scalar(mat, "Specular", 1.0, -900, 540)
    opacity = scalar(mat, "Opacity", 0.30, -900, 700)

    # 流动条纹：UV.G（Cylinder 的 V 沿管长）→ 密度 → +Time×速度 → Frac → sin → 0..1
    uv = create_expr(mat, unreal.MaterialExpressionTextureCoordinate, -1900, -300)
    split = mask(mat, uv, -1700, -300, g=True)
    density = scalar(mat, "StripeDensity", 6.0, -1700, -500)
    d_mul = create_expr(mat, unreal.MaterialExpressionMultiply, -1500, -400)
    connect(split, d_mul, 0)
    connect(density, d_mul, 1)
    time = create_expr(mat, unreal.MaterialExpressionTime, -1900, -720)
    speed = scalar(mat, "FlowSpeed", 1.2, -1900, -880)
    t_mul = create_expr(mat, unreal.MaterialExpressionMultiply, -1650, -760)
    connect(time, t_mul, 0)
    connect(speed, t_mul, 1)
    phase = create_expr(mat, unreal.MaterialExpressionAdd, -1350, -400)
    connect(d_mul, phase, 0)
    connect(t_mul, phase, 1)
    frac = create_expr(mat, unreal.MaterialExpressionFrac, -1200, -400)
    connect(phase, frac)
    two_pi = constant(mat, 6.2831853, -1200, -600)
    rad = create_expr(mat, unreal.MaterialExpressionMultiply, -1050, -450)
    connect(frac, rad, 0)
    connect(two_pi, rad, 1)
    sine = create_expr(mat, unreal.MaterialExpressionSine, -900, -450)
    connect(rad, sine)
    half = constant(mat, 0.5, -900, -650)
    s_mul = create_expr(mat, unreal.MaterialExpressionMultiply, -750, -450)
    connect(sine, s_mul, 0)
    connect(half, s_mul, 1)
    s_add = create_expr(mat, unreal.MaterialExpressionAdd, -600, -450)
    connect(s_mul, s_add, 0)
    connect(half, s_add, 1)
    intensity = scalar(mat, "FlowIntensity", 1.0, -600, -650)
    i_mul = create_expr(mat, unreal.MaterialExpressionMultiply, -450, -450)
    connect(s_add, i_mul, 0)
    connect(intensity, i_mul, 1)
    flow_color = vector(mat, "FlowColor", unreal.LinearColor(0.10, 0.72, 0.95, 1.0), -450, -700)
    tint = create_expr(mat, unreal.MaterialExpressionMultiply, -250, -500)
    connect(i_mul, tint, 0)
    connect(flow_color, tint, 1)

    lib.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    lib.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    lib.connect_material_property(metal, "", unreal.MaterialProperty.MP_METALLIC)
    lib.connect_material_property(spec, "", unreal.MaterialProperty.MP_SPECULAR)
    lib.connect_material_property(opacity, "", unreal.MaterialProperty.MP_OPACITY)
    lib.connect_material_property(tint, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    lib.recompile_material(mat)
    save(mat)
    log("M_PipePlastic built (translucent, two-sided, opacity 0.30, UV.G flow stripes)")
    return mat


# ------------------------------------------------------------ M_PipeItemBox
def build_item_box():
    mat = fresh_material("M_PipeItemBox", unreal.BlendMode.BLEND_OPAQUE, False)
    # 管里是背光环境，Lit 会把纸箱压成暗块；Unlit 让箱面颜色直接上屏，图标一定能认。
    set_prop(mat, "shading_model", unreal.MaterialShadingModel.MSM_UNLIT)

    icon = create_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, -200)
    set_prop(icon, "parameter_name", "ItemIcon")
    set_prop(icon, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    default_icon = unreal.EditorAssetLibrary.load_asset("/Game/Art/Icons/T_Icon_iron_plate")
    if default_icon is not None:
        set_prop(icon, "texture", default_icon)

    # 浅牛皮纸底色 + 深色印花：图标 alpha=1 的地方印深棕，其余是纸色。
    cardboard = constant3(mat, unreal.LinearColor(0.86, 0.72, 0.52, 1.0), -900, 200)
    ink = constant3(mat, unreal.LinearColor(0.12, 0.09, 0.06, 1.0), -900, 340)
    lerp = create_expr(mat, unreal.MaterialExpressionLinearInterpolate, -650, 0)
    connect(ink, lerp, 0)
    connect(cardboard, lerp, 1)
    connect(icon, lerp, 2, "A")

    lib.connect_material_property(lerp, "", unreal.MaterialProperty.MP_BASE_COLOR)
    lib.connect_material_property(lerp, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    lib.recompile_material(mat)
    save(mat)
    log("M_PipeItemBox built (unlit cardboard + dark ItemIcon print)")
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
                                                    unreal.LinearColor(0.72, 0.82, 0.90, 1.0))
    lib.set_material_instance_vector_parameter_value(mi, "FlowColor",
                                                    unreal.LinearColor(0.10, 0.72, 0.95, 1.0))
    lib.set_material_instance_scalar_parameter_value(mi, "Roughness", 0.12)
    lib.set_material_instance_scalar_parameter_value(mi, "Metallic", 0.0)
    lib.set_material_instance_scalar_parameter_value(mi, "Specular", 1.0)
    lib.set_material_instance_scalar_parameter_value(mi, "Opacity", 0.30)
    lib.set_material_instance_scalar_parameter_value(mi, "StripeDensity", 6.0)
    lib.set_material_instance_scalar_parameter_value(mi, "FlowSpeed", 1.2)
    lib.set_material_instance_scalar_parameter_value(mi, "FlowIntensity", 0.28)
    lib.set_material_usage_override(mi, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES, True, True)
    save(mi)
    log("MI_PipePlastic built (parent=%s)" % parent.get_path_name())
    return mi


def main():
    try:
        plastic = build_pipe_plastic()
        build_pipe_instance(plastic)
    except Exception as exc:  # noqa: BLE001
        log("ERROR pipe plastic: %s" % exc)
    try:
        build_item_box()
    except Exception as exc:  # noqa: BLE001
        log("ERROR item box: %s" % exc)
    log("PIPE_MATERIALS_DONE")


main()
