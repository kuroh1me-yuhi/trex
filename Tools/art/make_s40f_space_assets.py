"""S40f: import real space textures and build the space-scene materials.

Sources (real assets, no hand-painted placeholders):
  - Stars: Poly Haven "Satara Night (No Lamps)" 8K HDR, CC0
      https://polyhaven.com/a/satara_night_no_lamps
      local: E:\\ResourceLibrary\\hdri\\ph_satara_night_no_lamps_8k\\*.hdr
      imported as a long-lat UTextureCube (UE 5.8 Interchange default for .hdr).
  - Earth day / clouds / night: Solar System Scope 8K maps, CC BY 4.0
      https://www.solarsystemscope.com/textures/
      local: E:\\gameset\\Art\\S40f\\earth\\earth_{day,clouds,night}_8k.jpg
      (based on NASA Blue Marble / Earth at Night; attribution in the S40f report)
  - Metal PBR: ambientCG Metal032 2K, CC0 (local E:\\ResourceLibrary\\materials)
  - Solar panel PBR: ambientCG SolarPanel003 2K, CC0 (same library)

Run headless (editor closed):
    cmd /c build\\run-s40f-materials.bat
"""

import os

import unreal

TEX = "/Game/Art/S40f/Textures"
MAT = "/Game/Art/S40f/Materials"

LIB = "/ResourceLibrary/materials"
HDRI = r"E:\ResourceLibrary\hdri\ph_satara_night_no_lamps_8k\satara_night_no_lamps_8k.hdr"
# 8K equirectangular PNG converted from HDRI by Tools/art/make_s40f_stars_pano.py
# (Blender): UE imports .hdr as a TextureCube, and a cube sample driven by the
# pixel normal refused to connect via the Python API, so the sky sphere sampled
# the cube with mesh UVs. A Texture2D sampled with the sphere's own UVs is
# deterministic. See report section R-S40F-1.
STARS_PANO = r"E:\gameset\Art\S40f\stars\stars_sky_8k.png"
EARTH = r"E:\gameset\Art\S40f\earth"
METAL = r"E:\ResourceLibrary\materials\acg_Metal032_2K"
SOLAR = r"E:\ResourceLibrary\materials\acg_SolarPanel003_2K"

tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.MaterialEditingLibrary


def log(msg):
    unreal.log("S40F_ASSET %s" % msg)


def set_prop(obj, name, value):
    try:
        obj.set_editor_property(name, value)
    except Exception as exc:  # noqa: BLE001
        raise RuntimeError("set_editor_property(%s) failed: %s" % (name, exc))


def save(asset):
    path = asset.get_path_name().split(".")[0]
    unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False)
    log("SAVED %s" % path)


def ensure_dir(path):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        unreal.EditorAssetLibrary.make_directory(path)


def import_one(source, name, cube=False, max_size=4096, srgb=True, compression=None):
    if not os.path.isfile(source):
        raise RuntimeError("missing source: %s" % source)
    existing = "%s/%s" % (TEX, name)
    if unreal.EditorAssetLibrary.does_asset_exist(existing):
        log("SKIP existing %s" % existing)
        return existing
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", source)
    task.set_editor_property("destination_path", TEX)
    task.set_editor_property("destination_name", name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    tools.import_asset_tasks([task])
    asset_path = "%s/%s" % (TEX, name)
    asset = unreal.load_asset(asset_path)
    if asset is None:
        raise RuntimeError("import failed: %s" % asset_path)
    cls = asset.get_class().get_name()
    if cube and not isinstance(asset, unreal.TextureCube):
        raise RuntimeError("%s imported as %s, expected TextureCube" % (name, cls))
    if not cube and not isinstance(asset, unreal.Texture2D):
        raise RuntimeError("%s imported as %s, expected Texture2D" % (name, cls))
    try:
        set_prop(asset, "max_texture_size", int(max_size))
    except Exception as exc:  # noqa: BLE001
        log("max_texture_size on %s: %s" % (name, exc))
    try:
        set_prop(asset, "srgb", bool(srgb))
    except Exception as exc:  # noqa: BLE001
        log("srgb on %s: %s" % (name, exc))
    if compression is not None:
        try:
            set_prop(asset, "compression_settings", compression)
        except Exception as exc:  # noqa: BLE001
            log("compression on %s: %s" % (name, exc))
    save(asset)
    log("IMPORTED %s <- %s (%s, %d bytes)" % (asset_path, source, cls, os.path.getsize(source)))
    return asset_path


def tex2d(mat, name, path, sampler, x, y):
    e = lib.create_material_expression(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "sampler_type", sampler)
    asset = unreal.EditorAssetLibrary.load_asset(path)
    if asset is None:
        raise RuntimeError("texture missing: %s" % path)
    set_prop(e, "texture", asset)
    return e


def texcube(mat, name, path, x, y):
    e = lib.create_material_expression(mat, unreal.MaterialExpressionTextureSampleParameterCube, x, y)
    set_prop(e, "parameter_name", name)
    asset = unreal.EditorAssetLibrary.load_asset(path)
    if asset is None:
        raise RuntimeError("cube texture missing: %s" % path)
    set_prop(e, "texture", asset)
    return e


def const(mat, value, x, y):
    e = lib.create_material_expression(mat, unreal.MaterialExpressionConstant, x, y)
    set_prop(e, "r", float(value))
    return e


def const3(mat, color, x, y):
    e = lib.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, x, y)
    set_prop(e, "constant", color)
    return e


def scalar(mat, name, value, x, y):
    e = lib.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "default_value", float(value))
    return e


def vector(mat, name, color, x, y):
    e = lib.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, x, y)
    set_prop(e, "parameter_name", name)
    set_prop(e, "default_value", color)
    return e


def mul(mat, a, b, x, y):
    e = lib.create_material_expression(mat, unreal.MaterialExpressionMultiply, x, y)
    connect(a, e, "A")
    connect(b, e, "B")
    return e


def pixel_normal(mat, x, y):
    return lib.create_material_expression(mat, unreal.MaterialExpressionPixelNormalWS, x, y)


def mask(mat, src, x, y):
    """取 RGB 的第 0 分量，得到 scalar（Multiply/Opacity 的 float 引脚需要）。"""
    e = lib.create_material_expression(mat, unreal.MaterialExpressionComponentMask, x, y)
    set_prop(e, "r", True)
    set_prop(e, "g", False)
    set_prop(e, "b", False)
    set_prop(e, "a", False)
    connect(src, e)
    return e


def connect(src, dst, src_out_name=None, dst_in_name=None):
    names = list(lib.get_material_expression_input_names(dst))
    if not names:
        raise RuntimeError("no inputs on %s" % dst.get_class().get_name())
    name = dst_in_name
    if name is None:
        name = names[0]
    if not lib.connect_material_expressions(src, src_out_name or "", dst, name):
        raise RuntimeError("connect failed: %s -> %s.%s" %
                           (src.get_class().get_name(), dst.get_class().get_name(), name))


def prop(expr, which):
    if not lib.connect_material_property(expr, "", which):
        raise RuntimeError("connect_material_property failed: %s" % which)


def fresh(name, blend, shading, two_sided=False):
    path = "%s/%s" % (MAT, name)
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    mat = tools.create_asset(name, MAT, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None:
        raise RuntimeError("create material failed: %s" % path)
    set_prop(mat, "blend_mode", blend)
    set_prop(mat, "shading_model", shading)
    set_prop(mat, "two_sided", bool(two_sided))
    set_prop(mat, "used_with_static_mesh", True)
    set_prop(mat, "used_with_instanced_static_meshes", True)
    return mat


def finish(mat, name):
    lib.recompile_material(mat)
    save(mat)
    log("MATERIAL %s/%s" % (MAT, name))


def main():
    ensure_dir(TEX)
    ensure_dir(MAT)

    # ---- real texture import -------------------------------------------------
    earth_day = import_one(os.path.join(EARTH, "earth_day_8k.jpg"), "T_S40f_EarthDay",
                           max_size=4096, srgb=True)
    earth_clouds = import_one(os.path.join(EARTH, "earth_clouds_8k.jpg"), "T_S40f_EarthClouds",
                              max_size=4096, srgb=True)
    earth_night = import_one(os.path.join(EARTH, "earth_night_8k.jpg"), "T_S40f_EarthNight",
                             max_size=4096, srgb=True)

    metal_color = import_one(os.path.join(METAL, "Metal032_2K-JPG_Color.jpg"),
                             "T_S40f_MetalColor", max_size=2048, srgb=True)
    metal_normal = import_one(os.path.join(METAL, "Metal032_2K-JPG_NormalDX.jpg"),
                              "T_S40f_MetalNormal", max_size=2048, srgb=False,
                              compression=unreal.TextureCompressionSettings.TC_NORMALMAP)
    metal_rough = import_one(os.path.join(METAL, "Metal032_2K-JPG_Roughness.jpg"),
                             "T_S40f_MetalRoughness", max_size=2048, srgb=False,
                             compression=unreal.TextureCompressionSettings.TC_GRAYSCALE)
    metal_metal = import_one(os.path.join(METAL, "Metal032_2K-JPG_Metalness.jpg"),
                             "T_S40f_MetalMetalness", max_size=2048, srgb=False,
                             compression=unreal.TextureCompressionSettings.TC_GRAYSCALE)

    solar_color = import_one(os.path.join(SOLAR, "SolarPanel003_2K-JPG_Color.jpg"),
                             "T_S40f_SolarColor", max_size=2048, srgb=True)
    solar_normal = import_one(os.path.join(SOLAR, "SolarPanel003_2K-JPG_NormalDX.jpg"),
                              "T_S40f_SolarNormal", max_size=2048, srgb=False,
                              compression=unreal.TextureCompressionSettings.TC_NORMALMAP)
    solar_rough = import_one(os.path.join(SOLAR, "SolarPanel003_2K-JPG_Roughness.jpg"),
                             "T_S40f_SolarRoughness", max_size=2048, srgb=False,
                             compression=unreal.TextureCompressionSettings.TC_GRAYSCALE)
    solar_metal = import_one(os.path.join(SOLAR, "SolarPanel003_2K-JPG_Metalness.jpg"),
                             "T_S40f_SolarMetalness", max_size=2048, srgb=False,
                             compression=unreal.TextureCompressionSettings.TC_GRAYSCALE)

    # ---- stars: unlit equirect panorama on the inside of the sky sphere ------
    # 星空来自 Poly Haven satara_night_no_lamps（CC0）的 8K HDR，经 Blender 转成
    # 等距圆柱 PNG（Tools/art/make_s40f_stars_pano.py）。球体自带 UV 就是经纬映射，
    # 直接采 UV0 即可；不接坐标输入，绕开 S40F 的 cube 采样坐标连不上的问题。
    # 星空贴图源已换成 Blender+Pillow 处理后的星空半幅。UE 的 delete_asset 是延迟
    # 回收，同一帧里再查 does_asset_exist 仍然为真，所以换一个新资产名导入；旧的
    # cube 与旧 pano 在材质重建完（引用断开）之后再删，见 main() 末尾。
    pano = import_one(STARS_PANO, "T_S40f_StarsSky", max_size=4096, srgb=True)
    mat = fresh("M_S40f_Stars", unreal.BlendMode.BLEND_OPAQUE,
                unreal.MaterialShadingModel.MSM_UNLIT, two_sided=True)
    stars = tex2d(mat, "StarsPano", pano, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                  -120, 200)
    prop(stars, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat, "M_S40f_Stars")

    # ---- Earth day: lit base colour + faint night-side city lights -----------
    mat = fresh("M_S40f_Earth", unreal.BlendMode.BLEND_OPAQUE,
                unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    day = tex2d(mat, "EarthDay", earth_day, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR, -700, 300)
    prop(day, unreal.MaterialProperty.MP_BASE_COLOR)
    prop(const(mat, 0.72, -700, -100), unreal.MaterialProperty.MP_ROUGHNESS)
    prop(const(mat, 0.0, -400, -100), unreal.MaterialProperty.MP_METALLIC)
    prop(const(mat, 0.25, -100, -100), unreal.MaterialProperty.MP_SPECULAR)
    night = tex2d(mat, "EarthNight", earth_night, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                  100, 300)
    prop(night, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat, "M_S40f_Earth")

    # ---- clouds: translucent white shell ------------------------------------
    mat = fresh("M_S40f_Clouds", unreal.BlendMode.BLEND_TRANSLUCENT,
                unreal.MaterialShadingModel.MSM_UNLIT)
    clouds = tex2d(mat, "Clouds", earth_clouds, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
                   -600, 300)
    # For a translucent unlit material the visible result is emissive; opacity is
    # driven by the cloud luminance so the texture still shapes coverage.
    prop(clouds, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    prop(mask(mat, clouds, 400, -120), unreal.MaterialProperty.MP_OPACITY)
    finish(mat, "M_S40f_Clouds")

    # ---- atmosphere: fresnel rim -------------------------------------------
    # 用 Translucent（而不是 Additive）承载 Fresnel：Additive 下整颗球会整体加色，
    # 实测会把地球糊成一个白球；Translucent 的 Opacity 能只留下边缘光。
    mat = fresh("M_S40f_Atmosphere", unreal.BlendMode.BLEND_TRANSLUCENT,
                unreal.MaterialShadingModel.MSM_UNLIT)
    fres = lib.create_material_expression(mat, unreal.MaterialExpressionFresnel, -600, 200)
    set_prop(fres, "exponent", 4.0)
    set_prop(fres, "base_reflect_fraction", 0.02)
    prop(const3(mat, unreal.LinearColor(0.18, 0.48, 1.0, 1.0), -250, 200),
         unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    prop(fres, unreal.MaterialProperty.MP_OPACITY)
    finish(mat, "M_S40f_Atmosphere")

    # ---- metal PBR ----------------------------------------------------------
    mat = fresh("M_S40f_Metal", unreal.BlendMode.BLEND_OPAQUE,
                unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    mc = tex2d(mat, "MetalColor", metal_color, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
               -800, 400)
    prop(mc, unreal.MaterialProperty.MP_BASE_COLOR)
    mn = tex2d(mat, "MetalNormal", metal_normal, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
               -800, 100)
    prop(mn, unreal.MaterialProperty.MP_NORMAL)
    mr = tex2d(mat, "MetalRoughness", metal_rough,
               unreal.MaterialSamplerType.SAMPLERTYPE_GRAYSCALE, -800, -200)
    prop(mr, unreal.MaterialProperty.MP_ROUGHNESS)
    mm = tex2d(mat, "MetalMetalness", metal_metal,
               unreal.MaterialSamplerType.SAMPLERTYPE_GRAYSCALE, -800, -500)
    prop(mm, unreal.MaterialProperty.MP_METALLIC)
    finish(mat, "M_S40f_Metal")

    # ---- solar panel PBR ----------------------------------------------------
    mat = fresh("M_S40f_Solar", unreal.BlendMode.BLEND_OPAQUE,
                unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    sc = tex2d(mat, "SolarColor", solar_color, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR,
               -800, 400)
    prop(sc, unreal.MaterialProperty.MP_BASE_COLOR)
    sn = tex2d(mat, "SolarNormal", solar_normal, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL,
               -800, 100)
    prop(sn, unreal.MaterialProperty.MP_NORMAL)
    sr = tex2d(mat, "SolarRoughness", solar_rough,
               unreal.MaterialSamplerType.SAMPLERTYPE_GRAYSCALE, -800, -200)
    prop(sr, unreal.MaterialProperty.MP_ROUGHNESS)
    sm = tex2d(mat, "SolarMetalness", solar_metal,
               unreal.MaterialSamplerType.SAMPLERTYPE_GRAYSCALE, -800, -500)
    prop(sm, unreal.MaterialProperty.MP_METALLIC)
    finish(mat, "M_S40f_Solar")

    # ---- plain white hull / dark joint -------------------------------------
    mat = fresh("M_S40f_White", unreal.BlendMode.BLEND_OPAQUE,
                unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    prop(const3(mat, unreal.LinearColor(0.86, 0.88, 0.92, 1.0), -500, 300),
         unreal.MaterialProperty.MP_BASE_COLOR)
    prop(const(mat, 0.42, -500, 0), unreal.MaterialProperty.MP_ROUGHNESS)
    prop(const(mat, 0.08, -250, 0), unreal.MaterialProperty.MP_METALLIC)
    finish(mat, "M_S40f_White")

    mat = fresh("M_S40f_Dark", unreal.BlendMode.BLEND_OPAQUE,
                unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    prop(const3(mat, unreal.LinearColor(0.06, 0.065, 0.075, 1.0), -500, 300),
         unreal.MaterialProperty.MP_BASE_COLOR)
    prop(const(mat, 0.35, -500, 0), unreal.MaterialProperty.MP_ROUGHNESS)
    prop(const(mat, 0.7, -250, 0), unreal.MaterialProperty.MP_METALLIC)
    finish(mat, "M_S40f_Dark")

    # ---- emissive (RCS, docking ring, windows) ------------------------------
    mat = fresh("M_S40f_Emissive", unreal.BlendMode.BLEND_OPAQUE,
                unreal.MaterialShadingModel.MSM_UNLIT)
    color = vector(mat, "Color", unreal.LinearColor(0.1, 1.0, 0.45, 1.0), -600, 300)
    prop(color, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish(mat, "M_S40f_Emissive")

    log("S40F_ASSETS_OK stars=%s earth=%s clouds=%s metal=%s solar=%s" %
        (pano, earth_day, earth_clouds, metal_color, solar_color))

    # 旧星空资产已无引用，删掉以免仓库里留下 100 MB 的过期 cube。
    for stale in ("T_S40f_StarsCube", "T_S40f_StarsPano"):
        stale_path = "%s/%s" % (TEX, stale)
        if unreal.EditorAssetLibrary.does_asset_exist(stale_path):
            unreal.EditorAssetLibrary.delete_asset(stale_path)
            log("DELETED stale %s" % stale_path)


main()
