"""S40b: elevator / shaft / lobby materials.

两个新材质都不是 PBR 表面：

  M_S40B_StripFlow  MSM_UNLIT  井道与轿厢的竖向灯带。
                    V * Density - Time * Speed -> Frac -> Power -> x Intensity x Glow
                    参数：Speed(UV/s) / Intensity / Density，C++ 在下行时把 Speed 调大。
  M_S40B_Sign       MSM_UNLIT  自发光牌面，SignTex x Brightness x 3。
                    参数：SignTex / Brightness（呼叫提示牌由 C++ 调亮度）。

牌面贴图来自 Tools/art/make_s40b_signs.py（Pillow + 系统 msyhbd 字体渲染，
见 Content/S40b/SOURCE.md 的许可说明）。表面材质继续复用 S40a 的 ambientCG
CC0 PBR 贴图，本脚本不下载任何新素材。

Run headless (editor closed):
  cmd /c build\\run-s40b-materials.bat
"""

import os
import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
SIGN_SRC = os.path.join(HERE, "sources", "s40b")

TEX = "/Game/S40b/Textures"
MAT = "/Game/S40b/Materials"

tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary


def log(msg):
    unreal.log("S40B_MAT %s" % msg)


def set_prop(obj, name, value):
    try:
        obj.set_editor_property(name, value)
    except Exception as exc:  # noqa: BLE001
        raise RuntimeError("set_editor_property(%s) failed: %s" % (name, exc))


def save(asset):
    path = asset.get_path_name().split(".")[0]
    eal.save_asset(path, only_if_is_dirty=False)
    log("SAVED %s" % path)


def import_texture(asset_name, filename, kind):
    """kind: color | normal | mask"""
    if not os.path.isfile(filename):
        raise RuntimeError("missing source image: %s" % filename)
    task = unreal.AssetImportTask()
    set_prop(task, "filename", filename)
    set_prop(task, "destination_path", TEX)
    set_prop(task, "destination_name", asset_name)
    set_prop(task, "automated", True)
    set_prop(task, "replace_existing", True)
    set_prop(task, "save", True)
    tools.import_asset_tasks([task])
    tex = eal.load_asset("%s/%s" % (TEX, asset_name))
    if tex is None:
        raise RuntimeError("import failed: %s" % asset_name)
    if kind == "normal":
        set_prop(tex, "compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
        set_prop(tex, "srgb", False)
    elif kind == "mask":
        set_prop(tex, "compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
        set_prop(tex, "srgb", False)
    set_prop(tex, "lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
    save(tex)
    log("TEXTURE %s <- %s" % (asset_name, os.path.basename(filename)))
    return tex


def create_expr(mat, cls, x, y):
    return lib.create_material_expression(mat, cls, x, y)


def connect(src, dst, src_out=0, dst_in=0, src_out_name=None):
    names = list(lib.get_material_expression_input_names(dst))
    if not names:
        raise RuntimeError("no inputs on %s" % dst.get_class().get_name())
    idx = min(dst_in, len(names) - 1)
    if not lib.connect_material_expressions(src, src_out_name or "", dst, names[idx]):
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
        raise RuntimeError("connect_uv failed: inputs=%s" % names)
    if not lib.connect_material_expressions(src, "", dst, name):
        raise RuntimeError("connect_uv link failed: %s" % name)


def scalar(mat, name, value, x, y):
    e = create_expr(mat, unreal.MaterialExpressionScalarParameter, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "default_value", float(value))
    return e


def constant(mat, value, x, y):
    e = create_expr(mat, unreal.MaterialExpressionConstant, x, y)
    set_prop(e, "r", float(value))
    return e


def constant3(mat, color, x, y):
    e = create_expr(mat, unreal.MaterialExpressionConstant3Vector, x, y)
    set_prop(e, "constant", color)
    return e


def texcoord(mat, tiling, x, y):
    e = create_expr(mat, unreal.MaterialExpressionTextureCoordinate, x, y)
    if tiling != 1.0:
        set_prop(e, "u_tiling", float(tiling))
        set_prop(e, "v_tiling", float(tiling))
    return e


def tex_param(mat, name, path, sampler, x, y):
    e = create_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "sampler_type", sampler)
    asset = eal.load_asset(path)
    if asset is None:
        raise RuntimeError("texture missing: %s" % path)
    set_prop(e, "texture", asset)
    return e


def mask(mat, src, x, y, r=False, g=False, b=False, a=False, src_out_name=None):
    e = create_expr(mat, unreal.MaterialExpressionComponentMask, x, y)
    set_prop(e, "r", r)
    set_prop(e, "g", g)
    set_prop(e, "b", b)
    set_prop(e, "a", a)
    connect(src, e, src_out_name=src_out_name)
    return e


def calc(mat, cls, x, y):
    return create_expr(mat, cls, x, y)


def mul(a, b, x, y, mat):
    e = calc(mat, unreal.MaterialExpressionMultiply, x, y)
    connect(a, e, 0, 0)
    connect(b, e, 0, 1)
    return e


def fresh_material(name, blend, shading, two_sided=False):
    path = "%s/%s" % (MAT, name)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
        log("deleted old %s" % path)
    mat = tools.create_asset(name, MAT, unreal.Material, unreal.MaterialFactoryNew())
    set_prop(mat, "blend_mode", blend)
    set_prop(mat, "shading_model", shading)
    set_prop(mat, "two_sided", two_sided)
    set_prop(mat, "used_with_static_mesh", True)
    set_prop(mat, "used_with_instanced_static_meshes", True)
    return mat


def build_strip_flow():
    """竖向灯带：V 方向上反复流动的亮条（unlit）。"""
    mat = fresh_material("M_S40B_StripFlow", unreal.BlendMode.BLEND_OPAQUE,
                         unreal.MaterialShadingModel.MSM_UNLIT)

    uvt = texcoord(mat, 1.0, -2700, 200)
    # TextureCoordinate 的输出是 (UVs, U, V)；取 V 用 ComponentMask(G) 最稳。
    v = mask(mat, uvt, -2500, 200, g=True)
    density = scalar(mat, "Density", 6.0, -2500, 320)
    vd = mul(v, density, -2300, 240, mat)

    tm = calc(mat, unreal.MaterialExpressionTime, -2700, 460)
    speed = scalar(mat, "Speed", 0.02, -2500, 460)
    ts = mul(tm, speed, -2300, 440, mat)

    sub = calc(mat, unreal.MaterialExpressionSubtract, -2100, 320)
    connect(vd, sub, 0, 0)
    connect(ts, sub, 0, 1)

    frac = calc(mat, unreal.MaterialExpressionFrac, -1920, 320)
    connect(sub, frac, 0, 0)

    power = calc(mat, unreal.MaterialExpressionPower, -1740, 320)
    connect(frac, power, 0, 0)
    connect(constant(mat, 1.7, -1920, 440), power, 0, 1)

    intensity = scalar(mat, "Intensity", 9.0, -1740, 460)
    shaped = mul(power, intensity, -1560, 360, mat)
    glow = constant3(mat, unreal.LinearColor(0.10, 0.85, 1.00, 1.0), -1740, 560)
    emissive = mul(shaped, glow, -1380, 420, mat)
    lib.connect_material_property(emissive, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    lib.recompile_material(mat)
    save(mat)
    log("BUILT M_S40B_StripFlow (unlit, V-scroll by Speed)")
    return mat


def build_sign():
    """自发光牌面：一张 sRGB 贴图 + 亮度参数。"""
    mat = fresh_material("M_S40B_Sign", unreal.BlendMode.BLEND_OPAQUE,
                         unreal.MaterialShadingModel.MSM_UNLIT)

    tex = tex_param(mat, "SignTex", "%s/T_S40B_SignLobby" % TEX,
                    unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -2000, 200)
    brightness = scalar(mat, "Brightness", 1.0, -2000, 380)
    boost = constant(mat, 3.0, -2000, 460)
    scale = mul(brightness, boost, -1820, 420, mat)
    emissive = mul(tex, scale, -1640, 300, mat)
    lib.connect_material_property(emissive, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    lib.recompile_material(mat)
    save(mat)
    log("BUILT M_S40B_Sign (unlit, SignTex x Brightness x 3)")
    return mat


def build_instance(name, parent, textures, brightness=None):
    path = "%s/%s" % (MAT, name)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    inst = tools.create_asset(name, MAT, unreal.MaterialInstanceConstant,
                              unreal.MaterialInstanceConstantFactoryNew())
    try:
        lib.set_material_instance_parent(inst, parent)
    except AttributeError:
        # 老接口路径：直接写 parent 属性。
        set_prop(inst, "parent", parent)
    for param, tex_path in textures.items():
        tex = eal.load_asset(tex_path)
        if tex is None:
            raise RuntimeError("instance %s: missing texture %s" % (name, tex_path))
        lib.set_material_instance_texture_parameter_value(inst, unreal.Name(param), tex)
    if brightness is not None:
        lib.set_material_instance_scalar_parameter_value(inst, unreal.Name("Brightness"),
                                                         float(brightness))
    save(inst)
    log("BUILT INSTANCE %s <- %s" % (name, parent.get_name()))
    return inst


def main():
    for asset_name, filename in (
            ("T_S40B_SignLobby", "T_S40B_SignLobby.png"),
            ("T_S40B_SignPrompt", "T_S40B_SignPrompt.png"),
            ("T_S40B_SignB1", "T_S40B_SignB1.png")):
        import_texture(asset_name, os.path.join(SIGN_SRC, filename), "color")

    flow = build_strip_flow()
    sign = build_sign()

    build_instance("M_S40B_Sign_Lobby", sign,
                   {"SignTex": "%s/T_S40B_SignLobby" % TEX}, brightness=1.0)
    build_instance("M_S40B_Sign_Prompt", sign,
                   {"SignTex": "%s/T_S40B_SignPrompt" % TEX}, brightness=0.1)
    build_instance("M_S40B_Sign_B1", sign,
                   {"SignTex": "%s/T_S40B_SignB1" % TEX}, brightness=0.8)

    log("S40B_MATERIALS_OK flow=%s sign=%s instances=3" %
        (flow.get_name(), sign.get_name()))


main()
