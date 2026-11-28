# -*- coding: utf-8 -*-
"""S40c 海底隧道走廊：材质 + 真实机器资产导入（headless）。

素材来源（全部已下载，脚本不联网）：
  E:\\ResourceLibrary\\materials\\acg_*    ambientCG CC0 PBR（走廊地面/墙面/顶棚/钢构）
  E:\\ResourceLibrary\\materials\\ph_*     Poly Haven CC0 PBR（水体深色背景）
  E:\\ResourceLibrary\\machines\\<key>     Poly Haven CC0 glTF（机器/管道/风管/吊灯/罐体）
  Tools\\art\\sources\\s40c\\*.png         make_s40c_signs.py 渲染的牌面

产出：
  /Game/S40c/Textures/T_S40C_*
  /Game/S40c/Materials/M_S40C_*        （走廊建筑面：DefaultLit 分离贴图，走 UV）
  /Game/S40c/Materials/MI_S40C_*       （机器：M_HD_Surface 三平面 + Poly Haven arm 打包）
  /Game/S40c/Machines/<key>/...        （每个 glTF 一件套，槽位全换成对应真实 PBR MI）
  build/s40c/manifest.json             （每个 mesh 的三角面/包围盒，供地图脚本按尺寸选件）

Run headless (editor closed):
  cmd /c build\\run-s40c-assets.bat
"""

import json
import os
import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))
SIGN_SRC = os.path.join(HERE, "sources", "s40c")
SRC_MAT = r"E:\ResourceLibrary\materials"
SRC_MACH = r"E:\ResourceLibrary\machines"
MANIFEST = os.path.join(PROJ, "build", "s40c", "manifest.json")

TEX = "/Game/S40c/Textures"
MAT = "/Game/S40c/Materials"
MACH = "/Game/S40c/Machines"
HD_PARENT = "/Game/Realistic/Materials/HD/M_HD_Surface"
SIGN_PARENT = "/Game/S40b/Materials/M_S40B_Sign"

tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary

MAN = {"materials": [], "machines": {}, "signs": [], "lod": []}


def log(msg):
    unreal.log("S40C_ASSET %s" % msg)


def save(asset):
    path = asset.get_path_name().split(".")[0]
    eal.save_asset(path, only_if_is_dirty=False)
    log("SAVED %s" % path)


def set_prop(obj, name, value):
    obj.set_editor_property(name, value)


# ---------------------------------------------------------------------------
# 贴图导入
# ---------------------------------------------------------------------------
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


# ---------------------------------------------------------------------------
# 材质节点工具
# ---------------------------------------------------------------------------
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


def tex_param(mat, name, path, sampler, x, y, uvs=None):
    e = create_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "sampler_type", sampler)
    asset = eal.load_asset(path)
    if asset is None:
        raise RuntimeError("texture missing: %s" % path)
    set_prop(e, "texture", asset)
    if uvs is not None:
        connect_uv(uvs, e)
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


def binop(mat, cls, a, b, x, y):
    e = calc(mat, cls, x, y)
    connect(a, e, 0, 0)
    connect(b, e, 0, 1)
    return e


def mul(a, b, x, y, mat):
    return binop(mat, unreal.MaterialExpressionMultiply, a, b, x, y)


def add(a, b, x, y, mat):
    return binop(mat, unreal.MaterialExpressionAdd, a, b, x, y)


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


def build_pbr(name, color_path, normal_path, rough_path, metal_path, ao_path=None,
              tiling=1.0, rough_scale=1.0, rough_min=0.02, metallic=1.0,
              specular=0.5, tint=(1.0, 1.0, 1.0), two_sided=False):
    """建筑面：ambientCG 分离贴图（Color/NormalGL/Roughness/Metalness/AO）走 UV 平铺。"""
    mat = fresh_material(name, unreal.BlendMode.BLEND_OPAQUE,
                         unreal.MaterialShadingModel.MSM_DEFAULT_LIT, two_sided)
    uv = texcoord(mat, tiling, -2700, 900)

    col = tex_param(mat, "BaseColorTex", color_path,
                    unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -2400, -200, uv)
    tint_n = constant3(mat, unreal.LinearColor(tint[0], tint[1], tint[2], 1.0), -2400, 60)
    base = mul(col, tint_n, -2150, -120, mat)
    lib.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)

    nrm = tex_param(mat, "NormalTex", normal_path,
                    unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, -2400, 220, uv)
    n_scale = scalar(mat, "NormalScale", 1.0, -2400, 420)
    n_scaled = mul(nrm, n_scale, -2150, 300, mat)
    lib.connect_material_property(n_scaled, "", unreal.MaterialProperty.MP_NORMAL)

    rgh = tex_param(mat, "RoughnessTex", rough_path,
                    unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, -2400, 520, uv)
    r_ch = mask(mat, rgh, -2200, 520, r=True)
    r_scale = scalar(mat, "RoughnessScale", rough_scale, -2400, 700)
    r_mul = mul(r_ch, r_scale, -2000, 560, mat)
    r_min = scalar(mat, "RoughnessMin", rough_min, -2200, 700)
    rough = add(r_mul, r_min, -1820, 600, mat)
    lib.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)

    if metal_path:
        mtl = tex_param(mat, "MetallicTex", metal_path,
                        unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, -2400, 820, uv)
        m_ch = mask(mat, mtl, -2200, 820, r=True)
        m_scale = scalar(mat, "MetallicScale", metallic, -2400, 960)
        metal = mul(m_ch, m_scale, -2000, 860, mat)
    else:
        metal = scalar(mat, "MetallicScale", metallic, -2200, 860)
    lib.connect_material_property(metal, "", unreal.MaterialProperty.MP_METALLIC)

    if ao_path:
        ao = tex_param(mat, "AOTex", ao_path,
                       unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, -2400, 1040, uv)
        ao_ch = mask(mat, ao, -2200, 1040, r=True)
        lib.connect_material_property(ao_ch, "", unreal.MaterialProperty.MP_AMBIENT_OCCLUSION)

    spec = scalar(mat, "Specular", specular, -2200, 1180)
    lib.connect_material_property(spec, "", unreal.MaterialProperty.MP_SPECULAR)

    lib.recompile_material(mat)
    save(mat)
    MAN["materials"].append(name)
    log("BUILT %s (opaque lit, uv tiling=%.3f)" % (name, tiling))
    return mat


def build_glass(name, color_path, normal_path, rough_path, opacity, tint, fresnel_color,
                fresnel_strength, two_sided=True):
    """隧道玻璃：半透明 + 双面 + Fresnel 边缘发光。Opacity 用同名标量参数暴露。"""
    mat = fresh_material(name, unreal.BlendMode.BLEND_TRANSLUCENT,
                         unreal.MaterialShadingModel.MSM_DEFAULT_LIT, two_sided)
    uv = texcoord(mat, 1.0, -2700, 900)

    col = tex_param(mat, "BaseColorTex", color_path,
                    unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -2400, -200, uv)
    tint_n = constant3(mat, unreal.LinearColor(tint[0], tint[1], tint[2], 1.0), -2400, 60)
    base = mul(col, tint_n, -2150, -120, mat)
    lib.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)

    op = scalar(mat, "Opacity", opacity, -2150, 60)
    lib.connect_material_property(op, "", unreal.MaterialProperty.MP_OPACITY)

    nrm = tex_param(mat, "NormalTex", normal_path,
                    unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, -2400, 300, uv)
    n_scale = scalar(mat, "NormalScale", 0.35, -2400, 460)
    n_scaled = mul(nrm, n_scale, -2150, 340, mat)
    lib.connect_material_property(n_scaled, "", unreal.MaterialProperty.MP_NORMAL)

    rgh = tex_param(mat, "RoughnessTex", rough_path,
                    unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, -2400, 560, uv)
    r_ch = mask(mat, rgh, -2200, 560, r=True)
    r_scale = scalar(mat, "RoughnessScale", 0.55, -2400, 700)
    r_mul = mul(r_ch, r_scale, -2000, 600, mat)
    r_min = scalar(mat, "RoughnessMin", 0.03, -2200, 700)
    rough = add(r_mul, r_min, -1820, 620, mat)
    lib.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)

    # Fresnel：掠射角边缘更亮（贴图是真实 PBR，这里只叠一层边缘高光）
    fres = calc(mat, unreal.MaterialExpressionFresnel, -2400, 820)
    set_prop(fres, "exponent", 4.0)
    set_prop(fres, "base_reflect_fraction", 0.06)
    f_pow = calc(mat, unreal.MaterialExpressionPower, -2200, 820)
    connect(fres, f_pow, 0, 0)
    connect(constant(mat, 1.0, -2400, 940), f_pow, 0, 1)
    f_str = scalar(mat, "FresnelStrength", fresnel_strength, -2200, 960)
    f_shaped = mul(f_pow, f_str, -2020, 860, mat)
    f_col = constant3(mat, unreal.LinearColor(fresnel_color[0], fresnel_color[1],
                                              fresnel_color[2], 1.0), -2020, 1000)
    emissive = mul(f_shaped, f_col, -1840, 900, mat)
    lib.connect_material_property(emissive, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    lib.recompile_material(mat)
    save(mat)
    MAN["materials"].append(name)
    log("BUILT %s (translucent two_sided, opacity=%.2f, fresnel=%.2f)" %
        (name, opacity, fresnel_strength))
    return mat


def build_hd_instance(name, tex_set, ruff_mul=1.0, metal_mul=1.0, uv_scale=None, tint=None):
    """机器用 MI：母材质 M_HD_Surface（三平面），贴图是 Poly Haven 打包 arm。"""
    path = "%s/%s" % (MAT, name)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    parent = eal.load_asset(HD_PARENT)
    if parent is None:
        raise RuntimeError("missing HD parent %s" % HD_PARENT)
    inst = tools.create_asset(name, MAT, unreal.MaterialInstanceConstant,
                              unreal.MaterialInstanceConstantFactoryNew())
    lib.set_material_instance_parent(inst, parent)
    for param, tex_path in tex_set.items():
        tex = eal.load_asset(tex_path)
        if tex is None:
            raise RuntimeError("missing texture %s for instance %s" % (tex_path, name))
        lib.set_material_instance_texture_parameter_value(inst, unreal.Name(param), tex)
    lib.set_material_instance_scalar_parameter_value(inst, unreal.Name("RoughnessMul"),
                                                    float(ruff_mul))
    lib.set_material_instance_scalar_parameter_value(inst, unreal.Name("MetallicMul"),
                                                    float(metal_mul))
    if uv_scale is not None:
        lib.set_material_instance_scalar_parameter_value(inst, unreal.Name("UVScale"),
                                                        float(uv_scale))
    if tint is not None:
        lib.set_material_instance_vector_parameter_value(
            inst, unreal.Name("Tint"), unreal.LinearColor(tint[0], tint[1], tint[2], 1.0))
    save(inst)
    MAN["materials"].append(name)
    log("BUILT INSTANCE %s" % name)
    return inst


def build_sign_instance(name, tex_path, brightness):
    path = "%s/%s" % (MAT, name)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    parent = eal.load_asset(SIGN_PARENT)
    if parent is None:
        raise RuntimeError("missing sign parent %s" % SIGN_PARENT)
    inst = tools.create_asset(name, MAT, unreal.MaterialInstanceConstant,
                              unreal.MaterialInstanceConstantFactoryNew())
    lib.set_material_instance_parent(inst, parent)
    tex = eal.load_asset(tex_path)
    if tex is None:
        raise RuntimeError("missing sign texture %s" % tex_path)
    lib.set_material_instance_texture_parameter_value(inst, unreal.Name("SignTex"), tex)
    lib.set_material_instance_scalar_parameter_value(inst, unreal.Name("Brightness"),
                                                    float(brightness))
    save(inst)
    MAN["signs"].append(name)
    log("BUILT SIGN INSTANCE %s" % name)
    return inst


# ---------------------------------------------------------------------------
# 建筑面贴图 + 材质
# ---------------------------------------------------------------------------
def acg_set(folder, stem):
    base = os.path.join(SRC_MAT, folder)
    return {
        "color": os.path.join(base, "%s_Color.jpg" % stem),
        "normal": os.path.join(base, "%s_NormalGL.jpg" % stem),
        "rough": os.path.join(base, "%s_Roughness.jpg" % stem),
        "metal": os.path.join(base, "%s_Metalness.jpg" % stem),
        "ao": os.path.join(base, "%s_AmbientOcclusion.jpg" % stem),
    }


def ph_set(key):
    """Poly Haven 目录名 ph_<stem>_2k，贴图文件名 <stem>_{diff,arm,nor_gl}_2k.jpg。"""
    base = os.path.join(SRC_MAT, key)
    stem = key[3:] if key.startswith("ph_") else key
    if stem.endswith("_2k"):
        stem = stem[:-3]
    return {
        "diff": os.path.join(base, "%s_diff_2k.jpg" % stem),
        "arm": os.path.join(base, "%s_arm_2k.jpg" % stem),
        "nor": os.path.join(base, "%s_nor_gl_2k.jpg" % stem),
    }


def build_architecture():
    concrete = acg_set("acg_Concrete042C_2K", "Concrete042C_2K-JPG")
    paint = acg_set("acg_PaintedMetal016_2K", "PaintedMetal016_2K-JPG")
    corr = acg_set("acg_CorrugatedSteel009_2K", "CorrugatedSteel009_2K-JPG")
    metal64 = acg_set("acg_Metal064_2K", "Metal064_2K-JPG")
    metal41b = acg_set("acg_Metal041B_2K", "Metal041B_2K-JPG")
    metal32 = acg_set("acg_Metal032_2K", "Metal032_2K-JPG")
    plastic = {
        "color": os.path.join(SRC_MAT, "acg_plastic001_2k-jpg", "Plastic001_2K-JPG_Color.jpg"),
        "normal": os.path.join(SRC_MAT, "acg_plastic001_2k-jpg", "Plastic001_2K-JPG_NormalGL.jpg"),
        "rough": os.path.join(SRC_MAT, "acg_plastic001_2k-jpg", "Plastic001_2K-JPG_Roughness.jpg"),
    }
    panels = ph_set("ph_concrete_panels_2k")

    import_texture("T_S40C_Concrete_Color", concrete["color"], "color")
    import_texture("T_S40C_Concrete_Normal", concrete["normal"], "normal")
    import_texture("T_S40C_Concrete_Rough", concrete["rough"], "mask")
    import_texture("T_S40C_Concrete_Metal", concrete["metal"], "mask")
    import_texture("T_S40C_Concrete_AO", concrete["ao"], "mask")
    import_texture("T_S40C_Paint_Color", paint["color"], "color")
    import_texture("T_S40C_Paint_Normal", paint["normal"], "normal")
    import_texture("T_S40C_Paint_Rough", paint["rough"], "mask")
    import_texture("T_S40C_Paint_Metal", paint["metal"], "mask")
    import_texture("T_S40C_Paint_AO", paint["ao"], "mask")
    import_texture("T_S40C_Corrug_Color", corr["color"], "color")
    import_texture("T_S40C_Corrug_Normal", corr["normal"], "normal")
    import_texture("T_S40C_Corrug_Rough", corr["rough"], "mask")
    import_texture("T_S40C_Corrug_Metal", corr["metal"], "mask")
    import_texture("T_S40C_Steel_Color", metal64["color"], "color")
    import_texture("T_S40C_Steel_Normal", metal64["normal"], "normal")
    import_texture("T_S40C_Steel_Rough", metal64["rough"], "mask")
    import_texture("T_S40C_Steel_Metal", metal64["metal"], "mask")
    import_texture("T_S40C_Metal041B_Color", metal41b["color"], "color")
    import_texture("T_S40C_Metal041B_Normal", metal41b["normal"], "normal")
    import_texture("T_S40C_Dark_Color", metal32["color"], "color")
    import_texture("T_S40C_Dark_Normal", metal32["normal"], "normal")
    import_texture("T_S40C_Dark_Rough", metal32["rough"], "mask")
    import_texture("T_S40C_Dark_Metal", metal32["metal"], "mask")
    import_texture("T_S40C_Plastic_Color", plastic["color"], "color")
    import_texture("T_S40C_Plastic_Normal", plastic["normal"], "normal")
    import_texture("T_S40C_Plastic_Rough", plastic["rough"], "mask")
    import_texture("T_S40C_Panel_Diff", panels["diff"], "color")
    import_texture("T_S40C_Panel_Nor", panels["nor"], "normal")
    import_texture("T_S40C_Panel_Arm", panels["arm"], "mask")

    # 走廊的结构面全是 box（无逐面 UV），DefaultLit + 一张 2K 贴图会被拉成长条
    # 花纹（48 m 地面 = 一张贴图）。改用 M_HD_Surface 三平面母材质，按 cm 定
    # 纹素密度，贴图仍是 ambientCG 的原始 CC0 贴图；ORM 是
    # Tools/art/pack_s40c_orm.py 把 AO/Rough/Metal 灰度图打包成的单张贴图。
    orm_src = os.path.join(SIGN_SRC, "orm")
    for key, stem in (("Concrete042C", "Concrete042C"),
                      ("PaintedMetal016", "PaintedMetal016"),
                      ("CorrugatedSteel009", "CorrugatedSteel009"),
                      ("Metal041B", "Metal041B"),
                      ("Metal032", "Metal032")):
        import_texture("T_S40C_%s_ORM" % key,
                       os.path.join(orm_src, "T_S40C_%s_ORM.png" % key), "mask")

    # 走廊地面：混凝土板（triplanar，200 cm 一 tile）
    build_hd_instance("M_S40C_Floor",
                      {"T_BaseColor": "%s/T_S40C_Concrete_Color" % TEX,
                       "T_Normal": "%s/T_S40C_Concrete_Normal" % TEX,
                       "T_ORM": "%s/T_S40C_Concrete042C_ORM" % TEX},
                      ruff_mul=0.90, metal_mul=0.0, uv_scale=1.0 / 200.0,
                      tint=(0.56, 0.58, 0.57))
    # 墙面：喷漆金属板（无菌/工业白）
    build_hd_instance("M_S40C_Wall",
                      {"T_BaseColor": "%s/T_S40C_Paint_Color" % TEX,
                       "T_Normal": "%s/T_S40C_Paint_Normal" % TEX,
                       "T_ORM": "%s/T_S40C_PaintedMetal016_ORM" % TEX},
                      ruff_mul=0.85, metal_mul=0.12, uv_scale=1.0 / 200.0,
                      tint=(0.80, 0.84, 0.87))
    # 顶棚：波纹钢
    build_hd_instance("M_S40C_Ceil",
                      {"T_BaseColor": "%s/T_S40C_Corrug_Color" % TEX,
                       "T_Normal": "%s/T_S40C_Corrug_Normal" % TEX,
                       "T_ORM": "%s/T_S40C_CorrugatedSteel009_ORM" % TEX},
                      ruff_mul=0.95, metal_mul=1.0, uv_scale=1.0 / 260.0,
                      tint=(0.54, 0.57, 0.59))
    # 结构钢（框/柱/管束支架）：Metal032 是干净的蓝灰钢板；Metal041B 是重锈斑板，
    # 铺到 4.8 m 横梁上会变成大块橙锈斑，所以只留作备用不用于结构。
    build_hd_instance("M_S40C_Steel",
                      {"T_BaseColor": "%s/T_S40C_Dark_Color" % TEX,
                       "T_Normal": "%s/T_S40C_Dark_Normal" % TEX,
                       "T_ORM": "%s/T_S40C_Metal032_ORM" % TEX},
                      ruff_mul=0.75, metal_mul=1.0, uv_scale=1.0 / 140.0,
                      tint=(0.50, 0.54, 0.58))
    # 深色金属（设备底座/牌框/门框）：同一张钢板贴图压暗，纹素更细
    build_hd_instance("M_S40C_Dark",
                      {"T_BaseColor": "%s/T_S40C_Dark_Color" % TEX,
                       "T_Normal": "%s/T_S40C_Dark_Normal" % TEX,
                       "T_ORM": "%s/T_S40C_Metal032_ORM" % TEX},
                      ruff_mul=0.80, metal_mul=1.0, uv_scale=1.0 / 110.0,
                      tint=(0.17, 0.19, 0.21))
    # 隧道玻璃：Opacity 0.20 + 双面 + Fresnel 边缘
    build_glass("M_S40C_Glass", "%s/T_S40C_Plastic_Color" % TEX,
                "%s/T_S40C_Plastic_Normal" % TEX, "%s/T_S40C_Plastic_Rough" % TEX,
                opacity=0.20, tint=(0.62, 0.86, 0.92),
                fresnel_color=(0.34, 0.82, 1.00), fresnel_strength=6.0)
    # 水体深色背景（Poly Haven 石板贴图 + 深蓝染色，不是自绘）
    build_hd_instance("MI_S40C_WaterWall",
                      {"T_BaseColor": "%s/T_S40C_Panel_Diff" % TEX,
                       "T_Normal": "%s/T_S40C_Panel_Nor" % TEX,
                       "T_ORM": "%s/T_S40C_Panel_Arm" % TEX},
                      ruff_mul=1.15, metal_mul=0.1, uv_scale=1.0 / 260.0,
                      tint=(0.08, 0.21, 0.33))
    build_hd_instance("MI_S40C_WaterSand",
                      {"T_BaseColor": "%s/T_S40C_Panel_Diff" % TEX,
                       "T_Normal": "%s/T_S40C_Panel_Nor" % TEX,
                       "T_ORM": "%s/T_S40C_Panel_Arm" % TEX},
                      ruff_mul=1.5, metal_mul=0.05, uv_scale=1.0 / 300.0,
                      tint=(0.10, 0.23, 0.31))


# ---------------------------------------------------------------------------
# 牌面
# ---------------------------------------------------------------------------
def build_signs():
    import_texture("T_S40C_SignEnd", os.path.join(SIGN_SRC, "T_S40C_SignEnd.png"), "color")
    import_texture("T_S40C_SignEntry", os.path.join(SIGN_SRC, "T_S40C_SignEntry.png"), "color")
    build_sign_instance("M_S40C_Sign_End", "%s/T_S40C_SignEnd" % TEX, 1.0)
    build_sign_instance("M_S40C_Sign_Entry", "%s/T_S40C_SignEntry" % TEX, 0.75)


# ---------------------------------------------------------------------------
# 机器（Poly Haven glTF）：导入 → 每件套一个 M_HD_Surface MI → 生成 LOD
# ---------------------------------------------------------------------------
def machine_textures(key):
    base = os.path.join(SRC_MACH, key, "textures")
    if not os.path.isdir(base):
        return None
    files = os.listdir(base)

    def pick(suffixes):
        for name in sorted(files):
            low = name.lower()
            for suf in suffixes:
                if low.endswith(suf):
                    return os.path.join(base, name)
        return None

    return {
        "diff": pick(["_diff_2k.jpg"]),
        "arm": pick(["_arm_2k.jpg"]),
        "nor": pick(["_nor_gl_2k.jpg", "_nor_2k.jpg"]),
    }


def add_lod(mesh, percent):
    """尝试用 StaticMeshEditorSubsystem 生成 LOD1（-run=pythonscript 不一定可用）。"""
    try:
        sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
        if sub is None:
            return "no-subsystem"
        opts = unreal.StaticMeshReductionOptions()
        set_prop(opts, "auto_compute_lod_screen_size", False)

        def settings(percent_tris, screen):
            s = unreal.StaticMeshReductionSettings()
            set_prop(s, "percent_triangles", percent_tris)
            set_prop(s, "screen_size", screen)
            return s

        set_prop(opts, "reduction_settings", [settings(1.0, 1.0), settings(percent, 0.35)])
        sub.set_lods_with_notification(mesh, opts, True)
        return "ok"
    except Exception as exc:  # noqa: BLE001
        return "fail:%s" % exc


def import_machine(key, lod_percent):
    src = os.path.join(SRC_MACH, key, "%s_2k.gltf" % key)
    if not os.path.isfile(src):
        alt = os.path.join(SRC_MACH, key, "%s.gltf" % key)
        src = alt if os.path.isfile(alt) else src
    if not os.path.isfile(src):
        raise RuntimeError("missing gltf for %s" % key)
    dest = "%s/%s" % (MACH, key)
    task = unreal.AssetImportTask()
    set_prop(task, "filename", src)
    set_prop(task, "destination_path", dest)
    set_prop(task, "destination_name", key)
    set_prop(task, "automated", True)
    set_prop(task, "replace_existing", True)
    set_prop(task, "save", True)
    tools.import_asset_tasks([task])

    tex = machine_textures(key)
    mi = None
    if tex and tex["diff"] and tex["arm"] and tex["nor"]:
        d = import_texture("T_S40C_%s_Diff" % key, tex["diff"], "color")
        a = import_texture("T_S40C_%s_Arm" % key, tex["arm"], "mask")
        n = import_texture("T_S40C_%s_Nor" % key, tex["nor"], "normal")
        mi = build_hd_instance("MI_S40C_%s" % key, {
            "T_BaseColor": d.get_path_name().split(".")[0],
            "T_Normal": n.get_path_name().split(".")[0],
            "T_ORM": a.get_path_name().split(".")[0],
        })
    else:
        log("WARN %s: no polyhaven texture set found, keep importer materials" % key)

    entries = []
    for asset_path in sorted(eal.list_assets(dest, recursive=True, include_folder=False)):
        mesh = eal.load_asset(asset_path)
        if not isinstance(mesh, unreal.StaticMesh):
            continue
        if mi is not None:
            slots = list(mesh.get_editor_property("static_materials"))
            for slot in slots:
                slot.set_editor_property("material_interface", mi)
            mesh.set_editor_property("static_materials", slots)
        # game/21 的约束是「不新增 Nanite」：glTF 导入默认给网格打开 Nanite，
        # 这里逐件关掉（都是几 k 面的小件，Nanite 只会白吃预算）。
        try:
            ns = mesh.get_editor_property("nanite_settings")
            ns.set_editor_property("enabled", False)
            mesh.set_editor_property("nanite_settings", ns)
        except Exception as exc:  # pragma: no cover
            log("WARN %s: nanite off failed: %s" % (key, exc))
        box = mesh.get_bounding_box()
        entry = {
            "path": asset_path,
            "name": asset_path.rsplit("/", 1)[-1],
            "tris": int(mesh.get_num_triangles(0)),
            "min": [round(box.min.x, 1), round(box.min.y, 1), round(box.min.z, 1)],
            "max": [round(box.max.x, 1), round(box.max.y, 1), round(box.max.z, 1)],
            "slots": len(mesh.get_editor_property("static_materials")),
        }
        if lod_percent:
            entry["lod"] = add_lod(mesh, lod_percent)
            if entry["lod"] == "ok":
                entry["lod1_tris"] = int(mesh.get_num_triangles(1))
                MAN["lod"].append(entry["name"])
        save(mesh)
        entries.append(entry)
    MAN["machines"][key] = entries
    total = sum(e["tris"] for e in entries)
    log("MACHINE %s meshes=%d tris=%d" % (key, len(entries), total))
    return entries


# 要导入的 Poly Haven 件：重网格（吊灯/压缩机/气罐）给 25% LOD1
MACHINE_JOBS = [
    ("modular_industrial_pipes_01", 0.25),
    ("modular_pipes", 0.25),
    ("modular_airduct_circular_01", 0.25),
    ("modular_electric_cables", 0.25),
    ("propane_tank", 0.25),
    ("small_lpg_tank", 0.25),
    ("old_military_compressor", 0.20),
    ("hanging_industrial_lamp", 0.25),
    ("barrel_03", 0.30),
    ("wooden_crate_02", 0.30),
    ("industrial_pastic_container", 0.30),
    ("industrial_storage_cart", 0.25),
    ("ladder_sectioned_01", 0.25),
]


def main():
    for path in (TEX, MAT, MACH):
        if not eal.does_directory_exist(path):
            eal.make_directory(path)
    build_architecture()
    build_signs()
    for key, lod in MACHINE_JOBS:
        try:
            import_machine(key, lod)
        except Exception as exc:  # noqa: BLE001
            log("ERROR %s: %s" % (key, exc))
            MAN["machines"][key] = []
    os.makedirs(os.path.dirname(MANIFEST), exist_ok=True)
    with open(MANIFEST, "w", encoding="utf-8") as fh:
        json.dump(MAN, fh, indent=1, ensure_ascii=False)
    tris = sum(e["tris"] for entries in MAN["machines"].values() for e in entries)
    log("S40C_ASSETS_OK materials=%d machines=%d meshes=%d tris=%d lod=%d" %
        (len(MAN["materials"]), len([k for k, v in MAN["machines"].items() if v]),
         sum(len(v) for v in MAN["machines"].values()), tris, len(MAN["lod"])))


main()
