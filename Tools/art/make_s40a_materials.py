"""S40a: white room + culture pod materials from real CC0 PBR scans.

Source: ambientCG (CC0 1.0) downloads in E:\\ResourceLibrary\\materials\\s40a\
  PaintedPlaster017_2K-JPG   -> walls   (white painted plaster)
  Concrete034_2K-JPG         -> floor   (smooth poured concrete, polished)
  Metal009_2K-JPG            -> pod base / lid / wall trims
  SurfaceImperfections003_2K-JPG -> pod glass smudge roughness / faint normal

Run headless with the editor closed:
    cmd /c build\\run-s40a-materials.bat

Materials built (all DefaultLit unless noted):
  M_S40A_WallPaint   albedo+normal+roughness, white painted plaster
  M_S40A_Floor       albedo+normal+roughness, cool white polished concrete
  M_S40A_PodMetal    albedo+normal, metallic, brushed steel
  M_S40A_PodGlass    translucent, constant tint, smudge roughness, weak normal
  M_S40A_PodLiquid   translucent pale-blue nutrient liquid, faint emissive
  M_S40A_LightPanel  unlit emissive white light strip
  M_S40A_Button      unlit emissive cyan activation button
"""

import os
import unreal

SRC = r"E:\ResourceLibrary\materials\s40a"
TEX = "/Game/S40a/Textures"
MAT = "/Game/S40a/Materials"

tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary


def log(msg):
    unreal.log("S40A_MAT %s" % msg)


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
    """kind: color | normal | mask | sRGB-optional"""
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


def fresh_material(name, blend, shading, two_sided=False):
    path = "%s/%s" % (MAT, name)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
        log("deleted old %s" % path)
    mat = tools.create_asset(name, MAT, unreal.Material, unreal.MaterialFactoryNew())
    set_prop(mat, "blend_mode", blend)
    set_prop(mat, "shading_model", shading)
    set_prop(mat, "two_sided", two_sided)
    # R-S13-2: HISM / instanced meshes silently fall back to default material
    # in packaged builds unless both usages are flagged.
    set_prop(mat, "used_with_static_mesh", True)
    set_prop(mat, "used_with_instanced_static_meshes", True)
    return mat


def build_pbr(name, albedo_tex, normal_tex, rough_tex, tiling, rough_scale,
              rough_min, metallic, specular, tint, metal_tex=None, two_sided=False):
    mat = fresh_material(name, unreal.BlendMode.BLEND_OPAQUE,
                         unreal.MaterialShadingModel.MSM_DEFAULT_LIT,
                         two_sided=two_sided)
    uvt = texcoord(mat, tiling, -2600, 300)

    albedo = tex_param(mat, "Albedo", "%s/%s" % (TEX, albedo_tex),
                       unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -2200, 200)
    connect_uv(uvt, albedo)
    tinted = mul(albedo, constant3(mat, unreal.LinearColor(tint[0], tint[1], tint[2], 1.0),
                                   -2200, 60), -1950, 120, mat)
    lib.connect_material_property(tinted, "", unreal.MaterialProperty.MP_BASE_COLOR)
    lib.recompile_material(mat)
    log("STAGE base color %s" % name)

    normal = tex_param(mat, "Normal", "%s/%s" % (TEX, normal_tex),
                       unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, -2200, 420)
    connect_uv(uvt, normal)
    n_scale = scalar(mat, "NormalScale", 1.0, -2200, 560)
    n_mul = mul(normal, n_scale, -1950, 470, mat)
    lib.connect_material_property(n_mul, "", unreal.MaterialProperty.MP_NORMAL)
    lib.recompile_material(mat)
    log("STAGE normal %s" % name)

    rough = tex_param(mat, "Roughness", "%s/%s" % (TEX, rough_tex),
                      unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, -2200, 700)
    connect_uv(uvt, rough)
    r_mask = mask(mat, rough, -2000, 700, r=True, src_out_name="R")
    r_scale = scalar(mat, "RoughnessScale", rough_scale, -2000, 800)
    r_mul = mul(r_mask, r_scale, -1820, 740, mat)
    r_final = add(r_mul, constant(mat, rough_min, -1820, 860), -1650, 780, mat)
    lib.connect_material_property(r_final, "", unreal.MaterialProperty.MP_ROUGHNESS)
    lib.recompile_material(mat)
    log("STAGE roughness %s" % name)

    if metal_tex is not None:
        mt_tex = tex_param(mat, "Metalness", "%s/%s" % (TEX, metal_tex),
                           unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, -2200, 940)
        connect_uv(uvt, mt_tex)
        mt_mask = mask(mat, mt_tex, -2000, 940, r=True, src_out_name="R")
        mt_scale = scalar(mat, "MetallicScale", metallic, -2000, 1030)
        mt_final = mul(mt_mask, mt_scale, -1820, 960, mat)
        lib.connect_material_property(mt_final, "", unreal.MaterialProperty.MP_METALLIC)
    else:
        metal = scalar(mat, "Metallic", metallic, -1650, 940)
        lib.connect_material_property(metal, "", unreal.MaterialProperty.MP_METALLIC)
    spec = scalar(mat, "Specular", specular, -1650, 1000)
    lib.connect_material_property(spec, "", unreal.MaterialProperty.MP_SPECULAR)

    lib.recompile_material(mat)
    save(mat)
    log("BUILT %s (tiling=%.2f roughScale=%.2f metallic=%.2f)" %
        (name, tiling, rough_scale, metallic))
    return mat


def build_glass():
    mat = fresh_material("M_S40A_PodGlass", unreal.BlendMode.BLEND_TRANSLUCENT,
                         unreal.MaterialShadingModel.MSM_DEFAULT_LIT, two_sided=True)
    uvt = texcoord(mat, 2.0, -2400, 300)

    # real glass is a dielectric: colour is the tint of transmitted light, not a
    # texture. The ambientCG surface-imperfection scan only drives roughness so the
    # panes read as slightly smudged instead of perfect mirrors.
    tint = constant3(mat, unreal.LinearColor(0.80, 0.92, 0.97, 1.0), -2200, 120)
    lib.connect_material_property(tint, "", unreal.MaterialProperty.MP_BASE_COLOR)

    smudge = tex_param(mat, "Smudge", "%s/T_S40A_Glass_Smudge" % TEX,
                       unreal.MaterialSamplerType.SAMPLERTYPE_MASKS, -2200, 300)
    connect_uv(uvt, smudge)
    s_mask = mask(mat, smudge, -2000, 300, r=True, src_out_name="R")
    s_scale = scalar(mat, "SmudgeRoughness", 0.55, -2000, 420)
    s_mul = mul(s_mask, s_scale, -1820, 340, mat)
    r_final = add(s_mul, constant(mat, 0.03, -1820, 460), -1650, 380, mat)
    lib.connect_material_property(r_final, "", unreal.MaterialProperty.MP_ROUGHNESS)

    opacity = scalar(mat, "Opacity", 0.10, -1650, 300)
    lib.connect_material_property(opacity, "", unreal.MaterialProperty.MP_OPACITY)
    spec = scalar(mat, "Specular", 1.0, -1650, 500)
    lib.connect_material_property(spec, "", unreal.MaterialProperty.MP_SPECULAR)

    normal = tex_param(mat, "Normal", "%s/T_S40A_Glass_Normal" % TEX,
                       unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL, -2200, 600)
    connect_uv(uvt, normal)
    flat_n = constant3(mat, unreal.LinearColor(0.0, 0.0, 1.0, 1.0), -2200, 760)
    n_final = lerp(flat_n, normal, constant(mat, 0.25, -2000, 760), -1900, 660, mat)
    lib.connect_material_property(n_final, "", unreal.MaterialProperty.MP_NORMAL)

    # a whisper of emissive keeps the glass silhouette readable from inside a dark
    # pod without turning it into a light source
    gl = constant3(mat, unreal.LinearColor(0.02, 0.05, 0.07, 1.0), -1650, 820)
    lib.connect_material_property(gl, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

    lib.recompile_material(mat)
    save(mat)
    log("BUILT M_S40A_PodGlass (translucent, real smudge roughness, opacity 0.16)")
    return mat


def build_liquid():
    mat = fresh_material("M_S40A_PodLiquid", unreal.BlendMode.BLEND_TRANSLUCENT,
                         unreal.MaterialShadingModel.MSM_DEFAULT_LIT, two_sided=True)
    tint = constant3(mat, unreal.LinearColor(0.30, 0.68, 0.90, 1.0), -2000, 120)
    lib.connect_material_property(tint, "", unreal.MaterialProperty.MP_BASE_COLOR)
    opacity = scalar(mat, "Opacity", 0.30, -2000, 260)
    lib.connect_material_property(opacity, "", unreal.MaterialProperty.MP_OPACITY)
    rough = scalar(mat, "Roughness", 0.08, -2000, 340)
    lib.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    spec = scalar(mat, "Specular", 0.9, -2000, 420)
    lib.connect_material_property(spec, "", unreal.MaterialProperty.MP_SPECULAR)
    glow = constant3(mat, unreal.LinearColor(0.03, 0.10, 0.16, 1.0), -2000, 500)
    lib.connect_material_property(glow, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    lib.recompile_material(mat)
    save(mat)
    log("BUILT M_S40A_PodLiquid (translucent pale blue, faint emissive)")
    return mat


def build_unlit(name, color, strength):
    mat = fresh_material(name, unreal.BlendMode.BLEND_OPAQUE,
                         unreal.MaterialShadingModel.MSM_UNLIT)
    c = constant3(mat, unreal.LinearColor(color[0], color[1], color[2], 1.0), -1800, 100)
    s = constant(mat, strength, -1800, 220)
    e = mul(c, s, -1600, 160, mat)
    lib.connect_material_property(e, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    lib.recompile_material(mat)
    save(mat)
    log("BUILT %s (unlit emissive %.1f)" % (name, strength))
    return mat


def purge_legacy_assets():
    """删掉已弃用的素材（Tiles074 棋盘格 / PaintedMetal004 红漆）。

    这两套贴图下载后被渲染截图否掉（赌场地板 / 红色护墙），对应材质已不再生成；
    残留的 uasset 只会让 Content/S40a 看起来比实际用到的多，这里一并清掉。
    """
    library = unreal.EditorAssetLibrary
    legacy = [
        "/Game/S40a/Materials/M_S40A_LabTile",
        "/Game/S40a/Materials/M_S40A_EquipPaint",
    ]
    for prefix in ("T_S40A_Tile_", "T_S40A_Paint_"):
        for suffix in ("Color", "Normal", "Roughness", "Metalness", "Opacity"):
            legacy.append("/Game/S40a/Textures/%s%s" % (prefix, suffix))
    for path in legacy:
        if library.does_asset_exist(path):
            library.delete_asset(path)
            log("PURGED %s" % path)


def main():
    try:
        purge_legacy_assets()
    except Exception as exc:  # noqa: BLE001
        log("ERROR purge legacy: %s" % exc)
    try:
        import_texture("T_S40A_Wall_Color", os.path.join(
            SRC, "PaintedPlaster017_2K-JPG", "PaintedPlaster017_2K-JPG_Color.jpg"), "color")
        import_texture("T_S40A_Wall_Normal", os.path.join(
            SRC, "PaintedPlaster017_2K-JPG", "PaintedPlaster017_2K-JPG_NormalDX.jpg"), "normal")
        import_texture("T_S40A_Wall_Roughness", os.path.join(
            SRC, "PaintedPlaster017_2K-JPG", "PaintedPlaster017_2K-JPG_Roughness.jpg"), "mask")

        import_texture("T_S40A_Floor_Color", os.path.join(
            SRC, "Concrete034_2K-JPG", "Concrete034_2K-JPG_Color.jpg"), "color")
        import_texture("T_S40A_Floor_Normal", os.path.join(
            SRC, "Concrete034_2K-JPG", "Concrete034_2K-JPG_NormalDX.jpg"), "normal")
        import_texture("T_S40A_Floor_Roughness", os.path.join(
            SRC, "Concrete034_2K-JPG", "Concrete034_2K-JPG_Roughness.jpg"), "mask")

        import_texture("T_S40A_Metal_Color", os.path.join(
            SRC, "Metal009_2K-JPG", "Metal009_2K-JPG_Color.jpg"), "color")
        import_texture("T_S40A_Metal_Normal", os.path.join(
            SRC, "Metal009_2K-JPG", "Metal009_2K-JPG_NormalDX.jpg"), "normal")
        import_texture("T_S40A_Metal_Roughness", os.path.join(
            SRC, "Metal009_2K-JPG", "Metal009_2K-JPG_Roughness.jpg"), "mask")
        import_texture("T_S40A_Metal_Metalness", os.path.join(
            SRC, "Metal009_2K-JPG", "Metal009_2K-JPG_Metalness.jpg"), "mask")

        import_texture("T_S40A_Glass_Smudge", os.path.join(
            SRC, "SurfaceImperfections003_2K-JPG",
            "SurfaceImperfections003_2K-JPG_Color.jpg"), "mask")
        import_texture("T_S40A_Glass_Normal", os.path.join(
            SRC, "SurfaceImperfections003_2K-JPG",
            "SurfaceImperfections003_2K-JPG_NormalDX.jpg"), "normal")

        # S40a-2 实验室摆设：白色塑料柜体 / 防疲劳橡胶垫
        # （地面沿用 Concrete034 抛光水泥：Tiles074 是黑白大理石棋盘格、
        #   PaintedMetal004 是亮红刮痕漆，都与白色实验室气质不符，已弃用）
        import_texture("T_S40A_Plastic_Color", os.path.join(
            SRC, "Plastic010_2K-JPG", "Plastic010_2K-JPG_Color.jpg"), "color")
        import_texture("T_S40A_Plastic_Normal", os.path.join(
            SRC, "Plastic010_2K-JPG", "Plastic010_2K-JPG_NormalDX.jpg"), "normal")
        import_texture("T_S40A_Plastic_Roughness", os.path.join(
            SRC, "Plastic010_2K-JPG", "Plastic010_2K-JPG_Roughness.jpg"), "mask")

        import_texture("T_S40A_Rubber_Color", os.path.join(
            SRC, "Rubber004_2K-JPG", "Rubber004_2K-JPG_Color.jpg"), "color")
        import_texture("T_S40A_Rubber_Normal", os.path.join(
            SRC, "Rubber004_2K-JPG", "Rubber004_2K-JPG_NormalDX.jpg"), "normal")
        import_texture("T_S40A_Rubber_Roughness", os.path.join(
            SRC, "Rubber004_2K-JPG", "Rubber004_2K-JPG_Roughness.jpg"), "mask")
    except Exception as exc:  # noqa: BLE001
        log("ERROR textures: %s" % exc)
        return

    try:
        # walls: white painted plaster, tiled 2 m, matte
        build_pbr("M_S40A_WallPaint", "T_S40A_Wall_Color", "T_S40A_Wall_Normal",
                  "T_S40A_Wall_Roughness", tiling=4.0, rough_scale=0.9, rough_min=0.06,
                  metallic=0.0, specular=0.5, tint=(1.0, 1.0, 1.0))
        # floor: cool white polished concrete, more specular than the walls
        build_pbr("M_S40A_Floor", "T_S40A_Floor_Color", "T_S40A_Floor_Normal",
                  "T_S40A_Floor_Roughness", tiling=6.0, rough_scale=0.55, rough_min=0.04,
                  metallic=0.0, specular=0.6, tint=(0.92, 0.95, 1.0))
        # pod shell / wall trims: brushed steel, fully metallic
        build_pbr("M_S40A_PodMetal", "T_S40A_Metal_Color", "T_S40A_Metal_Normal",
                  "T_S40A_Metal_Roughness", tiling=2.0, rough_scale=0.75, rough_min=0.06,
                  metallic=1.0, specular=1.0, tint=(1.0, 1.0, 1.0),
                  metal_tex="T_S40A_Metal_Metalness", two_sided=True)
        # S40a-2 实验室：白色塑料柜体、防疲劳橡胶垫
        build_pbr("M_S40A_Plastic", "T_S40A_Plastic_Color", "T_S40A_Plastic_Normal",
                  "T_S40A_Plastic_Roughness", tiling=3.0, rough_scale=0.7, rough_min=0.05,
                  metallic=0.0, specular=0.5, tint=(0.96, 0.97, 0.98))
        build_pbr("M_S40A_Rubber", "T_S40A_Rubber_Color", "T_S40A_Rubber_Normal",
                  "T_S40A_Rubber_Roughness", tiling=4.0, rough_scale=0.9, rough_min=0.08,
                  metallic=0.0, specular=0.25, tint=(1.0, 1.0, 1.0))
    except Exception as exc:  # noqa: BLE001
        log("ERROR pbr materials: %s" % exc)
        return

    try:
        build_glass()
        build_liquid()
        build_unlit("M_S40A_LightPanel", (1.0, 0.99, 0.96), 3.0)
        build_unlit("M_S40A_Button", (0.35, 0.95, 1.0), 1.6)
    except Exception as exc:  # noqa: BLE001
        log("ERROR pod materials: %s" % exc)
        return

    log("S40A_MATERIALS_DONE")


main()
