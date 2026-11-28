"""turn 53: build / repair the painted cumulus sky-dome material.

Run INSIDE the Unreal Editor (the lead owns editor Python):
    py Tools/make_e3_sky_cumulus_dome.py
or  Tools > Execute Python Script... and pick this file.

What it produces - /Game/Environment/Atmosphere/M_SkyCumulus
    * Surface domain, Unlit shading model, Opaque blend, Two Sided  <- the combination the
      C++ dome path asserts in [E3][SKY] (two_sided must be 1 or the 20 km dome is invisible
      from inside: every triangle is a back face).
    * Equirect projection built from the WORLD normal, so the engine sphere's own UV layout
      is never trusted:
          u = atan2(N.y, N.x) / 2pi + 0.5 + SkyYaw/360
          v = 0.5 - asin(N.z) / pi          (v = 0 zenith, v = 0.5 horizon, v = 1 nadir)
    * Horizon haze band: below the horizon the panorama is lerped to HorizonFadeColor, which
      FactorySceneLighting pushes as DayFogColor -> NightFogColor, so there is no black band
      under the ground plate.
    * Parameters (names are what the C++ pushes every apply):
          SkyTex            TextureSampleParameter2D  /Game/Environment/Atmosphere/T_SkyboxCumulus
          SkyScale          Scalar  1.0
          SkyYaw            Scalar  0.0   (degrees)
          HorizonFadeStart  Scalar  0.46
          HorizonFadeEnd    Scalar  0.52
          HorizonFadeColor  Vector  (0.60, 0.72, 0.84, 1) = DayFogColor

Texture rows this relies on (T_SkyboxCumulus is 2048x1024, row 0 = zenith):
    row = v * 1024.  Fade starts at row 471 (v 0.46, ~+7 deg elevation) and the panorama is
    fully replaced by haze from row 532 (v 0.52, ~-4 deg) down to row 1023.  So the bottom
    HALF of the image is never sampled meaningfully - if the painted panorama has ground,
    hills or a hard horizon in rows >= 500 it does not matter; if it is only 2048x512 tall
    (half the expected height) the projection will stretch and the texture should be
    regenerated as a full 2:1 equirect.
"""

import unreal

ATMOS = "/Game/Environment/Atmosphere"
MAT_PATH = ATMOS + "/M_SkyCumulus"
TEX_PATH = ATMOS + "/T_SkyboxCumulus"

# ---- dials ---------------------------------------------------------------
# Is Sky = the material is drawn in the sky pass and ignores aerial perspective / height fog.
# A 20 km opaque dome inside height fog is otherwise lerped almost completely to the fog colour
# (the fog exposure at 20 km is ~e^-20), which reads as "the painted sky never shows up".
# Keep this False first: an ordinary opaque mesh is guaranteed to render (the gradient dome in
# the same component proves it).  If the dome renders but looks like flat pale haze, set it True
# and re-run, or tick "Is Sky" on the material by hand and compare the two frames.
IS_SKY = False

FADE_START = 0.46   # v of the equirect projection (0 = zenith, 0.5 = horizon)
FADE_END = 0.52
HAZE = (0.60, 0.72, 0.84, 1.0)   # keep in sync with DayFogColor in FactorySceneLighting.h
SKY_SCALE = 1.0

MEL = unreal.MaterialEditingLibrary


def _log(msg):
    unreal.log("[E3][SKY] " + msg)


def _load_or_create():
    if unreal.EditorAssetLibrary.does_asset_exist(MAT_PATH):
        mat = unreal.EditorAssetLibrary.load_asset(MAT_PATH)
        if mat is None:
            raise RuntimeError("cannot load %s" % MAT_PATH)
        MEL.delete_all_material_expressions(mat)
        _log("rebuilding existing %s" % MAT_PATH)
        return mat, False
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    factory = unreal.MaterialFactoryNew()
    mat = tools.create_asset("M_SkyCumulus", ATMOS, unreal.Material, factory)
    if mat is None:
        raise RuntimeError("cannot create %s" % MAT_PATH)
    _log("created %s" % MAT_PATH)
    return mat, True


def build():
    tex = unreal.EditorAssetLibrary.load_asset(TEX_PATH)
    if tex is None:
        raise RuntimeError(
            "missing panorama %s - import the cumulus equirect into %s first" % (TEX_PATH, ATMOS))

    mat, created = _load_or_create()

    # ---- shading flags ---------------------------------------------------
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_SURFACE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    mat.set_editor_property("two_sided", True)
    try:
        mat.set_editor_property("is_sky", IS_SKY)
    except Exception as exc:   # property name differs across versions - not fatal
        _log("is_sky not settable here (%s); set it by hand if needed" % exc)

    def node(cls, x, y):
        return MEL.create_material_expression(mat, cls, x, y)

    def const(value, x, y):
        c = node(unreal.MaterialExpressionConstant, x, y)
        c.set_editor_property("r", float(value))
        return c

    def scalar(name, value, x, y):
        p = node(unreal.MaterialExpressionScalarParameter, x, y)
        p.set_editor_property("parameter_name", name)
        p.set_editor_property("default_value", float(value))
        return p

    def connect(src, src_out, dst, dst_in):
        if not MEL.connect_material_expressions(src, src_out, dst, dst_in):
            raise RuntimeError("connect failed: %s[%s] -> %s[%s]"
                               % (src.get_name(), src_out, dst.get_name(), dst_in))

    # ---- world normal -> equirect uv ------------------------------------
    normal = node(unreal.MaterialExpressionVertexNormalWS, -1200, 0)
    mask = node(unreal.MaterialExpressionComponentMask, -1000, 0)
    mask.set_editor_property("r", True)
    mask.set_editor_property("g", True)
    mask.set_editor_property("b", True)
    mask.set_editor_property("a", False)
    connect(normal, "", mask, "")

    nx = node(unreal.MaterialExpressionComponentMask, -800, -200)
    nx.set_editor_property("r", True)
    nx.set_editor_property("g", False)
    nx.set_editor_property("b", False)
    nx.set_editor_property("a", False)
    connect(mask, "", nx, "")

    ny = node(unreal.MaterialExpressionComponentMask, -800, -60)
    ny.set_editor_property("r", False)
    ny.set_editor_property("g", True)
    ny.set_editor_property("b", False)
    ny.set_editor_property("a", False)
    connect(mask, "", ny, "")

    nz = node(unreal.MaterialExpressionComponentMask, -800, 80)
    nz.set_editor_property("r", False)
    nz.set_editor_property("g", False)
    nz.set_editor_property("b", True)
    nz.set_editor_property("a", False)
    connect(mask, "", nz, "")

    two_pi = const(6.283185307, -800, 240)
    pi = const(3.141592653, -800, 380)

    atan2 = node(unreal.MaterialExpressionArctangent2, -600, -140)   # Y, X
    connect(ny, "", atan2, "Y")
    connect(nx, "", atan2, "X")

    u_norm = node(unreal.MaterialExpressionDivide, -420, -160)
    connect(atan2, "", u_norm, "A")
    connect(two_pi, "", u_norm, "B")
    u_half = node(unreal.MaterialExpressionAdd, -260, -180)
    connect(u_norm, "", u_half, "A")
    connect(const(0.5, -420, -40), "", u_half, "B")

    yaw_deg = scalar("SkyYaw", 0.0, -600, 460)
    yaw_uv = node(unreal.MaterialExpressionDivide, -420, 440)
    connect(yaw_deg, "", yaw_uv, "A")
    connect(const(360.0, -600, 560), "", yaw_uv, "B")

    u = node(unreal.MaterialExpressionAdd, -100, -160)
    connect(u_half, "", u, "A")
    connect(yaw_uv, "", u, "B")

    asin_z = node(unreal.MaterialExpressionArcsine, -600, 120)
    connect(nz, "", asin_z, "")
    v_norm = node(unreal.MaterialExpressionDivide, -420, 140)
    connect(asin_z, "", v_norm, "A")
    connect(pi, "", v_norm, "B")
    v = node(unreal.MaterialExpressionSubtract, -260, 180)   # 0.5 - asin(z)/pi
    connect(const(0.5, -420, 260), "", v, "A")
    connect(v_norm, "", v, "B")

    uv = node(unreal.MaterialExpressionAppendVector, 60, -60)
    connect(u, "", uv, "A")
    connect(v, "", uv, "B")

    # ---- panorama sample -------------------------------------------------
    tex_node = node(unreal.MaterialExpressionTextureSampleParameter2D, 240, -180)
    tex_node.set_editor_property("parameter_name", "SkyTex")
    tex_node.set_editor_property("texture", tex)
    tex_node.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    connect(uv, "", tex_node, "UVs")

    scale = scalar("SkyScale", SKY_SCALE, 240, 220)
    tinted = node(unreal.MaterialExpressionMultiply, 520, -120)
    connect(tex_node, "RGB", tinted, "A")
    connect(scale, "", tinted, "B")

    # ---- horizon haze band ----------------------------------------------
    fade_start = scalar("HorizonFadeStart", FADE_START, 60, 320)
    fade_end = scalar("HorizonFadeEnd", FADE_END, 60, 420)
    mask_fade = node(unreal.MaterialExpressionSmoothStep, 260, 340)
    connect(fade_start, "", mask_fade, "Min")
    connect(fade_end, "", mask_fade, "Max")
    connect(v, "", mask_fade, "Value")

    haze = node(unreal.MaterialExpressionVectorParameter, 260, 520)
    haze.set_editor_property("parameter_name", "HorizonFadeColor")
    haze.set_editor_property("default_value", unreal.LinearColor(HAZE[0], HAZE[1], HAZE[2], HAZE[3]))

    mixed = node(unreal.MaterialExpressionLinearInterpolate, 780, 40)
    connect(tinted, "", mixed, "A")
    connect(haze, "", mixed, "B")
    connect(mask_fade, "", mixed, "Alpha")

    MEL.connect_material_property(mixed, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat, only_if_is_dirty=False)
    _log("saved %s (is_sky=%s two_sided=True unlit) params: %s"
         % (MAT_PATH, IS_SKY,
            "SkyTex, SkyScale, SkyYaw, HorizonFadeColor, HorizonFadeStart, HorizonFadeEnd"))
    _log("expected runtime line: [E3][SKY] cloud dome visible=1 material=%s.M_SkyCumulus ..."
         % MAT_PATH)


if __name__ == "__main__":
    build()
