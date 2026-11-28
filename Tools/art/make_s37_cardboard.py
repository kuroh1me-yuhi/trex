"""S37: rebuild M_PipeItemBox from real CC0 cardboard PBR (ambientCG Cardboard001)
and build the Cardboard002 colour variant material instance.

Run headless (editor closed):
    cmd /c build\\run-s37-materials.bat
"""

import unreal

MAT = "/Game/Art/Materials"
TEX = "/Game/Art/Textures/Cardboard"
ICONS = "/Game/Art/Icons"
UVTILING = 1.75

tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.MaterialEditingLibrary


def log(msg):
    unreal.log("S37_MAT %s" % msg)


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
        raise RuntimeError("connect_uv failed: %s.%s (inputs=%s)" %
                           (dst.get_class().get_name(), name, names))
    if not lib.connect_material_expressions(src, "", dst, name):
        raise RuntimeError("connect_uv link failed: %s.%s" % (dst.get_class().get_name(), name))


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
    asset = unreal.EditorAssetLibrary.load_asset(path)
    if asset is None:
        raise RuntimeError("texture missing: %s" % path)
    set_prop(e, "texture", asset)
    return e


def calc(mat, cls, x, y):
    return create_expr(mat, cls, x, y)


def mask(mat, src, x, y, r=False, g=False, b=False, a=False, src_out_name=None):
    e = create_expr(mat, unreal.MaterialExpressionComponentMask, x, y)
    set_prop(e, "r", r)
    set_prop(e, "g", g)
    set_prop(e, "b", b)
    set_prop(e, "a", a)
    connect(src, e, src_out_name=src_out_name)
    return e


def clamp01(src, x, y, mat):
    e = create_expr(mat, unreal.MaterialExpressionClamp, x, y)
    set_prop(e, "min_default", 0.0)
    set_prop(e, "max_default", 1.0)
    connect(src, e)
    return e


def mul(a, b, x, y, mat):
    e = calc(mat, unreal.MaterialExpressionMultiply, x, y)
    connect(a, e, 0, 0)
    connect(b, e, 0, 1)
    return e


def sub(a, b, x, y, mat):
    e = calc(mat, unreal.MaterialExpressionSubtract, x, y)
    connect(a, e, 0, 0)
    connect(b, e, 0, 1)
    return e


def add(a, b, x, y, mat):
    e = calc(mat, unreal.MaterialExpressionAdd, x, y)
    connect(a, e, 0, 0)
    connect(b, e, 0, 1)
    return e


def lerp(a, b, alpha, x, y, mat):
    e = calc(mat, unreal.MaterialExpressionLinearInterpolate, x, y)
    connect(a, e, 0, 0)
    connect(b, e, 0, 1)
    connect(alpha, e, 0, 2)
    return e


def fresh_material(name, blend, shading):
    path = "%s/%s" % (MAT, name)
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
        log("deleted old %s" % path)
    mat = tools.create_asset(name, MAT, unreal.Material, unreal.MaterialFactoryNew())
    set_prop(mat, "blend_mode", blend)
    set_prop(mat, "shading_model", shading)
    set_prop(mat, "two_sided", False)
    # S15/R-S13-2: HISM instancing silently falls back to the default material in
    # packaged builds unless both usages are flagged.
    set_prop(mat, "used_with_static_mesh", True)
    set_prop(mat, "used_with_instanced_static_meshes", True)
    return mat


def build_item_box():
    mat = fresh_material("M_PipeItemBox", unreal.BlendMode.BLEND_OPAQUE,
                         unreal.MaterialShadingModel.MSM_DEFAULT_LIT)

    # ---- sampling: box UV 0..1 per face, tiled so Cardboard001 reads as fluting
    uv0 = texcoord(mat, 1.0, -2600, 260)
    uvt = texcoord(mat, UVTILING, -2600, 520)

    albedo = tex_param(mat, "Albedo", "%s/T_Cardboard001_Color" % TEX,
                       unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -2200, 260)
    connect_uv(uvt, albedo)
    normal_tex = tex_param(mat, "Normal", "%s/T_Cardboard001_Normal" % TEX,
                           unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, -2200, 520)
    connect_uv(uvt, normal_tex)
    rough_tex = tex_param(mat, "Roughness", "%s/T_Cardboard001_Roughness" % TEX,
                          unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, -2200, 780)
    connect_uv(uvt, rough_tex)

    # ---- label rectangle: soft-edged UV box 0.20..0.80 on the plain UV set
    u = mask(mat, uv0, -2400, 120, r=True)
    v = mask(mat, uv0, -2400, 200, g=True)
    edge = constant(mat, 200.0, -2400, 380)
    lo_u = constant(mat, 0.22, -2400, 440)
    hi_u = constant(mat, 0.78, -2400, 500)
    left = clamp01(mul(sub(u, lo_u, -2200, 120, mat), edge, -2050, 120, mat), -1950, 120, mat)
    right = clamp01(mul(sub(hi_u, u, -2200, 200, mat), edge, -2050, 200, mat), -1950, 200, mat)
    bottom = clamp01(mul(sub(v, lo_u, -2200, 280, mat), edge, -2050, 280, mat), -1950, 280, mat)
    top = clamp01(mul(sub(hi_u, v, -2200, 360, mat), edge, -2050, 360, mat), -1950, 360, mat)
    rect = mul(mul(left, right, -1800, 120, mat), mul(bottom, top, -1800, 300, mat), -1650, 200, mat)
    log("STAGE1 rect only")
    lib.recompile_material(mat)

    # ---- side-face mask: no label on top / bottom faces
    nws = create_expr(mat, unreal.MaterialExpressionVertexNormalWS, -2400, 640)
    nz = mask(mat, nws, -2250, 640, b=True)
    absz = calc(mat, unreal.MaterialExpressionAbs, -2100, 640)
    connect(nz, absz)
    four = constant(mat, 4.0, -2100, 760)
    one = constant(mat, 1.0, -2100, 820)
    flat = clamp01(sub(one, mul(absz, four, -1950, 700, mat), -1800, 700, mat), -1650, 700, mat)
    label = mul(rect, flat, -1500, 360, mat)
    log("STAGE2 label mask")
    lib.recompile_material(mat)

    # ---- icon UV: inset 2% inside the label rect -> icon 0..1
    two = constant(mat, 1.78, -2400, 80)     # 0.96 / 0.56
    off = constant(mat, 0.37, -2400, 20)     # 0.22 * 1.78 - 0.02
    iu = sub(mul(u, two, -2250, 60, mat), off, -2100, 60, mat)
    iv = sub(mul(v, two, -2250, 20, mat), off, -2100, 20, mat)
    icon_uv = calc(mat, unreal.MaterialExpressionAppendVector, -1950, 40)
    connect(iu, icon_uv, 0, 0)
    connect(iv, icon_uv, 0, 1)

    icon = tex_param(mat, "ItemIcon", "%s/T_Icon_iron_plate" % ICONS,
                     unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -1750, -260)
    connect_uv(icon_uv, icon)
    icon_a = mask(mat, icon, -1520, -260, a=True, src_out_name="A")
    log("STAGE3 icon uv + mask A")
    lib.recompile_material(mat)

    # ---- roughness mask is sampled up front so failures localise to one stage
    rough_r = mask(mat, rough_tex, -2000, 800, r=True, src_out_name="R")
    log("STAGE3b roughness mask")
    lib.recompile_material(mat)

    # ---- colour: cardboard base + cream label paper + dark ink print
    cream = constant3(mat, unreal.LinearColor(0.88, 0.85, 0.78, 1.0), -1750, -460)
    ink = constant3(mat, unreal.LinearColor(0.07, 0.06, 0.05, 1.0), -1750, -540)
    paper_tint = constant(mat, 0.10, -1900, -620)
    paper = lerp(cream, albedo, paper_tint, -1480, -520, mat)
    ink_boost = constant(mat, 3.0, -1700, -340)
    ink_a = clamp01(mul(icon_a, ink_boost, -1600, -300, mat), -1450, -300, mat)
    printed = lerp(paper, ink, ink_a, -1250, -520, mat)
    base = lerp(albedo, printed, label, -1050, -420, mat)
    log("STAGE4 base color")
    lib.recompile_material(mat)
    lib.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)

    # ---- normal: flatten the cardboard relief under the label
    flat_n = constant3(mat, unreal.LinearColor(0.0, 0.0, 1.0, 1.0), -1350, 300)
    final_n = lerp(flat_n, normal_tex, label, -1100, 360, mat)
    log("STAGE5 normal")
    lib.recompile_material(mat)
    lib.connect_material_property(final_n, "", unreal.MaterialProperty.MP_NORMAL)

    # ---- roughness: cardboard * 0.9, label paper is matte print stock
    r_scale = scalar(mat, "RoughnessScale", 0.90, -2000, 900)
    r_card = mul(rough_r, r_scale, -1820, 830, mat)
    r_paper_off = scalar(mat, "LabelRoughness", 0.72, -1820, 940)
    r_paper = add(mul(rough_r, constant(mat, 0.2, -1820, 1000), -1650, 950, mat),
                  r_paper_off, -1500, 950, mat)
    final_r = lerp(r_card, r_paper, label, -1300, 880, mat)
    log("STAGE6 roughness")
    lib.recompile_material(mat)
    lib.connect_material_property(final_r, "", unreal.MaterialProperty.MP_ROUGHNESS)

    metal = scalar(mat, "Metallic", 0.0, -1500, 1080)
    lib.connect_material_property(metal, "", unreal.MaterialProperty.MP_METALLIC)
    spec = scalar(mat, "Specular", 0.30, -1500, 1150)
    lib.connect_material_property(spec, "", unreal.MaterialProperty.MP_SPECULAR)

    # ---- very weak emissive so the shaded side behind two pipe walls is not pure
    # black; this is NOT the S35 glowing icon silhouette.
    fill = scalar(mat, "EmissiveFill", 0.05, -1500, 1220)
    fill_mul = mul(base, fill, -1050, 1200, mat)
    lib.connect_material_property(fill_mul, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    lib.recompile_material(mat)
    save(mat)
    log("M_PipeItemBox rebuilt (DefaultLit/Opaque, cardboard001 PBR + printed label)")
    return mat


def build_variant(parent):
    path = "%s/MI_PipeItemBox_Cardboard002" % MAT
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    mi = tools.create_asset("MI_PipeItemBox_Cardboard002", MAT, unreal.MaterialInstanceConstant,
                            unreal.MaterialInstanceConstantFactoryNew())
    lib.set_material_instance_parent(mi, parent)
    tex = unreal.EditorAssetLibrary.load_asset("%s/T_Cardboard002_Color" % TEX)
    if tex is None:
        raise RuntimeError("T_Cardboard002_Color missing")
    lib.set_material_instance_texture_parameter_value(mi, "Albedo", tex)
    lib.set_material_instance_scalar_parameter_value(mi, "RoughnessScale", 0.94)
    lib.set_material_usage_override(mi, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES, True, True)
    save(mi)
    log("MI_PipeItemBox_Cardboard002 built (parent=%s)" % parent.get_path_name())
    return mi


def main():
    try:
        box = build_item_box()
    except Exception as exc:  # noqa: BLE001
        log("ERROR item box: %s" % exc)
        return
    try:
        build_variant(box)
    except Exception as exc:  # noqa: BLE001
        log("ERROR variant: %s" % exc)
    log("S37_CARDBOARD_DONE")


main()
