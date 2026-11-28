# S12.5 - M_Ground: vertex-color biome blending (grass / sand / rock) for the smooth terrain mesh.
#
# The S10.1 ground graph is a world-space 1 m grid on dark concrete. On a smooth heightfield
# that alone still reads as a flat floor, so S12.5 adds:
#   VertexColor.R/G/B  = biome weights (grass / sand / rock, sum = 1, written by
#                        FFactoryTerrainMeshBuilder::MakeVertexColor)
#   BiomeBlend (0..1)   = 0 keeps the old concrete look (MI_Ground: cubes fallback + far plane),
#                        1 uses the vertex-color biome blend (MI_GroundTerrain: terrain mesh).
#   GridStrength        = how strongly the 1 m build grid is drawn (terrain drops to ~0.18).
# Existing parameters/values are untouched so old material instances keep working.
#
# Run:
#   UnrealEditor-Cmd.exe E:\gameset\World.uproject -run=pythonscript
#       -script=E:\gameset\Tools\art\make_terrain_material.py -unattended -nullrhi -nosplash
import unreal

MAT = "/Game/Art/Materials"
lib = unreal.MaterialEditingLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()


def save(asset):
    path = asset.get_path_name().split(".")[0]
    unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False)
    print("S12_5_SAVED %s" % path)


def create_expr(mat, cls, x, y):
    e = lib.create_material_expression(mat, cls, x, y)
    if e is None:
        raise RuntimeError("create_material_expression failed for %s" % cls)
    return e


def input_name(expr, index=0):
    names = lib.get_material_expression_input_names(expr)
    if not names:
        raise RuntimeError("no inputs on %s" % expr.get_class().get_name())
    return str(names[index])


def connect(src, dst, dst_index=0, src_out=""):
    name = input_name(dst, dst_index)
    if not lib.connect_material_expressions(src, src_out, dst, name):
        raise RuntimeError("connect failed: %s -> %s.%s" % (src.get_name(), dst.get_name(), name))


def set_prop(expr, prop, value):
    try:
        expr.set_editor_property(prop, value)
    except Exception as exc:  # noqa: BLE001 - report and continue, log tells us what broke
        print("S12_5_PROP_WARN %s.%s: %s" % (expr.get_class().get_name(), prop, exc))


def try_connect(src, dst, dst_index=0, src_out=""):
    """Optional connection: returns False instead of aborting the whole graph."""
    try:
        name = input_name(dst, dst_index)
        if not lib.connect_material_expressions(src, src_out, dst, name):
            print("S21_CONNECT_SKIP %s -> %s.%s" % (src.get_name(), dst.get_name(), name))
            return False
        return True
    except Exception as exc:  # noqa: BLE001
        print("S21_CONNECT_SKIP %s -> %s: %s" % (src.get_name(), dst.get_name(), exc))
        return False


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


def mask3(src, component, x, y):
    m = create_expr(src["mat"], unreal.MaterialExpressionComponentMask, x, y)
    set_prop(m, "r", component == "r")
    set_prop(m, "g", component == "g")
    set_prop(m, "b", component == "b")
    set_prop(m, "a", component == "a")
    connect(src["expr"], m)
    return m


# ---------------------------------------------------------------- small graph helpers (S24.1)
def g_wrap(expr):
    """Wrap a raw material expression so the helpers below can chain it."""
    return {"mat": ground, "expr": expr}


def g_sub(src, const, x, y):
    e = create_expr(src["mat"], unreal.MaterialExpressionSubtract, x, y)
    set_prop(e, "const_b", float(const))
    connect(src["expr"], e, 0)
    return {"mat": src["mat"], "expr": e}


def g_rsub(src, const, x, y):
    """const - src"""
    e = create_expr(src["mat"], unreal.MaterialExpressionSubtract, x, y)
    set_prop(e, "const_a", float(const))
    connect(src["expr"], e, 1)
    return {"mat": src["mat"], "expr": e}


def g_div(src, const, x, y):
    e = create_expr(src["mat"], unreal.MaterialExpressionDivide, x, y)
    set_prop(e, "const_b", float(const))
    connect(src["expr"], e, 0)
    return {"mat": src["mat"], "expr": e}


def g_sat(src, x, y):
    e = create_expr(src["mat"], unreal.MaterialExpressionSaturate, x, y)
    connect(src["expr"], e)
    return {"mat": src["mat"], "expr": e}


def g_mul(a, b, x, y):
    e = create_expr(a["mat"], unreal.MaterialExpressionMultiply, x, y)
    connect(a["expr"], e, 0)
    connect(b["expr"], e, 1)
    return {"mat": a["mat"], "expr": e}


def g_mulc(src, const, x, y):
    e = create_expr(src["mat"], unreal.MaterialExpressionMultiply, x, y)
    set_prop(e, "const_b", float(const))
    connect(src["expr"], e, 0)
    return {"mat": src["mat"], "expr": e}


def g_add(a, b, x, y):
    e = create_expr(a["mat"], unreal.MaterialExpressionAdd, x, y)
    connect(a["expr"], e, 0)
    connect(b["expr"], e, 1)
    return {"mat": a["mat"], "expr": e}


def g_addc(src, const, x, y):
    e = create_expr(src["mat"], unreal.MaterialExpressionAdd, x, y)
    set_prop(e, "const_b", float(const))
    connect(src["expr"], e, 0)
    return {"mat": src["mat"], "expr": e}


def g_one_minus(src, x, y):
    e = create_expr(src["mat"], unreal.MaterialExpressionOneMinus, x, y)
    connect(src["expr"], e)
    return {"mat": src["mat"], "expr": e}


def g_lerp(a, b, alpha, x, y):
    e = create_expr(a["mat"], unreal.MaterialExpressionLinearInterpolate, x, y)
    connect(a["expr"], e, 0)
    connect(b["expr"], e, 1)
    connect(alpha["expr"], e, 2)
    return {"mat": a["mat"], "expr": e}


def g_noise(scale, x, y, quality=0.25):
    n = create_expr(ground, unreal.MaterialExpressionNoise, x, y)
    set_prop(n, "scale", float(scale))
    set_prop(n, "quality", float(quality))
    try_connect(wp, n, 0)
    return {"mat": ground, "expr": n}


# ---------------------------------------------------------------- M_Ground graph
ground = None
try:
    if unreal.EditorAssetLibrary.does_asset_exist("%s/M_Ground" % MAT):
        ground = unreal.EditorAssetLibrary.load_asset("%s/M_Ground" % MAT)
        lib.delete_all_material_expressions(ground)
        print("S12_5_INFO M_Ground existed, graph cleared")
    else:
        print("S12_5_ERROR M_Ground missing (S10.1 asset must exist)")
except Exception as exc:  # noqa: BLE001
    print("S12_5_ERROR load M_Ground: %s" % exc)
    ground = None

if ground is not None:
    try:
        # ---- world-space 1 m build grid (same math as S10.1) ----
        wp = create_expr(ground, unreal.MaterialExpressionWorldPosition, -1500, 200)
        inv = scalar(ground, "InvTileSize", 0.01, -1500, 0)
        mul = create_expr(ground, unreal.MaterialExpressionMultiply, -1300, 120)
        connect(wp, mul, 0)
        connect(inv, mul, 1)
        frac = create_expr(ground, unreal.MaterialExpressionFrac, -1120, 120)
        connect(mul, frac)
        sub = create_expr(ground, unreal.MaterialExpressionSubtract, -960, 120)
        set_prop(sub, "const_b", 0.5)
        connect(frac, sub, 0)
        ab = create_expr(ground, unreal.MaterialExpressionAbs, -800, 120)
        connect(sub, ab)
        mask_r = mask3({"mat": ground, "expr": ab}, "r", -660, 40)
        mask_g = mask3({"mat": ground, "expr": ab}, "g", -660, 200)
        mx = create_expr(ground, unreal.MaterialExpressionMax, -490, 120)
        connect(mask_r, mx, 0)
        connect(mask_g, mx, 1)
        m2 = create_expr(ground, unreal.MaterialExpressionMultiply, -320, 120)
        set_prop(m2, "const_b", 2.0)
        connect(mx, m2, 0)
        sub2 = create_expr(ground, unreal.MaterialExpressionSubtract, -150, 120)
        set_prop(sub2, "const_b", 0.96)
        connect(m2, sub2, 0)
        linemul = create_expr(ground, unreal.MaterialExpressionMultiply, 20, 120)
        set_prop(linemul, "const_b", 25.0)
        connect(sub2, linemul, 0)
        sat = create_expr(ground, unreal.MaterialExpressionSaturate, 180, 120)
        connect(linemul, sat)

        # ---- distance fade (lines vanish past ~60 m) ----
        pd = create_expr(ground, unreal.MaterialExpressionPixelDepth, -150, -120)
        pdiv = create_expr(ground, unreal.MaterialExpressionDivide, 20, -120)
        set_prop(pdiv, "const_b", 6000.0)
        connect(pd, pdiv, 0)
        psub = create_expr(ground, unreal.MaterialExpressionSubtract, 180, -120)
        set_prop(psub, "const_a", 1.0)
        connect(pdiv, psub, 1)
        psat = create_expr(ground, unreal.MaterialExpressionSaturate, 340, -120)
        connect(psub, psat)

        grid_mask = create_expr(ground, unreal.MaterialExpressionMultiply, 340, 60)
        connect(sat, grid_mask, 0)
        connect(psat, grid_mask, 1)

        # ---- S12.5: grid strength (terrain mesh uses a much fainter grid) ----
        grid_strength = scalar(ground, "GridStrength", 1.0, 340, 240)
        final_mask = create_expr(ground, unreal.MaterialExpressionMultiply, 520, 120)
        connect(grid_mask, final_mask, 0)
        connect(grid_strength, final_mask, 1)

        # ---- S12.5: vertex-color biome blend ----
        # S16: R=plains grass, G=sand, B=forest; rock weight is implicit = 1-(R+G+B)
        # (written by FFactoryTerrainMeshBuilder::MakeVertexColor). Forest is its own darker
        # green so the plains/forest/desert biomes read differently and their transition bands
        # form a gradient.
        vertex_color = create_expr(ground, unreal.MaterialExpressionVertexColor, 340, -320)
        vc_r = mask3({"mat": ground, "expr": vertex_color}, "r", 520, -380)
        vc_g = mask3({"mat": ground, "expr": vertex_color}, "g", 520, -280)
        vc_b = mask3({"mat": ground, "expr": vertex_color}, "b", 520, -180)

        grass = vector(ground, "GrassColor", unreal.LinearColor(0.075, 0.125, 0.035, 1.0), 340, -620)
        sand = vector(ground, "SandColor", unreal.LinearColor(0.30, 0.24, 0.13, 1.0), 340, -520)
        forest = vector(ground, "ForestColor", unreal.LinearColor(0.018, 0.052, 0.014, 1.0), 340, -420)
        rock = vector(ground, "RockColor", unreal.LinearColor(0.085, 0.082, 0.080, 1.0), 340, -320)

        gm = create_expr(ground, unreal.MaterialExpressionMultiply, 700, -620)
        connect(grass, gm, 0)
        connect(vc_r, gm, 1)
        sm = create_expr(ground, unreal.MaterialExpressionMultiply, 700, -520)
        connect(sand, sm, 0)
        connect(vc_g, sm, 1)
        fm = create_expr(ground, unreal.MaterialExpressionMultiply, 700, -420)
        connect(forest, fm, 0)
        connect(vc_b, fm, 1)

        # rock weight = 1 - (R + G + B)
        sum1 = create_expr(ground, unreal.MaterialExpressionAdd, 520, -80)
        connect(vc_r, sum1, 0)
        connect(vc_g, sum1, 1)
        sum2 = create_expr(ground, unreal.MaterialExpressionAdd, 700, -80)
        connect(sum1, sum2, 0)
        connect(vc_b, sum2, 1)
        one_minus = create_expr(ground, unreal.MaterialExpressionOneMinus, 880, -80)
        connect(sum2, one_minus)
        rm = create_expr(ground, unreal.MaterialExpressionMultiply, 1040, -80)
        connect(rock, rm, 0)
        connect(one_minus, rm, 1)

        add1 = create_expr(ground, unreal.MaterialExpressionAdd, 1040, -620)
        connect(gm, add1, 0)
        connect(sm, add1, 1)
        add2 = create_expr(ground, unreal.MaterialExpressionAdd, 1180, -480)
        connect(add1, add2, 0)
        connect(fm, add2, 1)
        biome = create_expr(ground, unreal.MaterialExpressionAdd, 1320, -320)
        connect(add2, biome, 0)
        connect(rm, biome, 1)

        base = vector(ground, "BaseColor", unreal.LinearColor(0.085, 0.090, 0.100, 1.0), 700, 320)
        biome_blend = scalar(ground, "BiomeBlend", 0.0, 700, 460)
        base_mixed = create_expr(ground, unreal.MaterialExpressionLinearInterpolate, 1480, 300)
        connect(base, base_mixed, 0)
        connect(biome, base_mixed, 1)
        connect(biome_blend, base_mixed, 2)

        # ---- S21/S24.1: sub-biome break-up + snow (height + slope + biome), no textures ----
        # S24.1 replaces the single large noise patch (S21) with three octaves: coarse
        # (~6.7 m), mid (~1.7 m) and fine (~0.3 m). Large patches alone read as camouflage;
        # the mid/fine layers give the ground a granular, eroded look. All of it is gated by
        # BiomeBlend so the concrete MI_Ground / far plane keep the S10.1 look.
        noise = None
        try:
            noise = g_noise(0.0015, 1480, -900)
            print("S24_1_INFO coarse noise (scale=0.0015)")
        except Exception as exc:  # noqa: BLE001
            print("S24_1_WARN coarse noise: %s" % exc)

        noise_strength = scalar(ground, "NoiseStrength", 0.22, 1480, -1350)

        def centered(n, strength, x, y):
            return g_mul(g_sub(n, 0.5, x, y), g_wrap(strength), x + 160, y)

        tint_terms = []
        if noise is not None:
            tint_terms.append(centered(noise, noise_strength, 1660, -900))
        if tint_terms:
            combined = tint_terms[0]
            for term_index, term in enumerate(tint_terms[1:]):
                combined = g_add(combined, term, 2000 + term_index * 160, -950)
            tint_factor = g_addc(combined, 1.0, 2400, -950)  # 1 + Σ (noise-0.5)*strength
            tinted = g_mul(g_wrap(base_mixed), tint_factor, 3180, -900)
        else:
            tinted = g_wrap(base_mixed)

        snow_color = vector(ground, "SnowColor", unreal.LinearColor(0.58, 0.62, 0.68, 1.0), 1480, -1200)
        snow_line = scalar(ground, "SnowLineCm", 4200.0, 1480, -1300)
        snow_fade = scalar(ground, "SnowFadeCm", 1400.0, 1480, -1400)
        snow_slope_min = scalar(ground, "SnowSlopeMin", 0.65, 1480, -1500)
        snow_slope_range = scalar(ground, "SnowSlopeRange", 0.35, 1480, -1600)
        snow_rough = scalar(ground, "SnowRoughness", 0.55, 1480, -1700)

        wp_z = mask3({"mat": ground, "expr": wp}, "b", 1660, -1200)
        h_sub = create_expr(ground, unreal.MaterialExpressionSubtract, 1830, -1200)
        connect(wp_z, h_sub, 0)
        connect(snow_line, h_sub, 1)
        h_div = create_expr(ground, unreal.MaterialExpressionDivide, 2000, -1200)
        connect(h_sub, h_div, 0)
        connect(snow_fade, h_div, 1)
        h_sat = create_expr(ground, unreal.MaterialExpressionSaturate, 2170, -1200)
        connect(h_div, h_sat)

        vn = create_expr(ground, unreal.MaterialExpressionVertexNormalWS, 1660, -1400)
        vn_z = mask3({"mat": ground, "expr": vn}, "b", 1830, -1400)
        s_sub = create_expr(ground, unreal.MaterialExpressionSubtract, 2000, -1400)
        connect(vn_z, s_sub, 0)
        connect(snow_slope_min, s_sub, 1)
        s_div = create_expr(ground, unreal.MaterialExpressionDivide, 2170, -1400)
        connect(s_sub, s_div, 0)
        connect(snow_slope_range, s_div, 1)
        s_sat = create_expr(ground, unreal.MaterialExpressionSaturate, 2340, -1400)
        connect(s_div, s_sat)

        # ---- S24.1: scree/talus band + strata (both gated by BiomeBlend) ----
        # slope = 1 - normalZ. Real slopes have three zones: grass (shallow), gravel/scree
        # (medium, material pools at the foot of cliffs) and rock strata (steep, horizontal
        # layers). Colors only — geometry relief comes from the mesh detail noise.
        scree_color = vector(ground, "ScreeColor", unreal.LinearColor(0.205, 0.180, 0.150, 1.0), 1480, -1900)
        scree_strength = scalar(ground, "ScreeStrength", 0.0, 1480, -2000)
        slope = g_one_minus(g_wrap(vn_z), 1880, -1500)
        scree_rise = g_sat(g_div(g_sub(slope, 0.10, 1880, -1650), 0.20, 2050, -1650), 2210, -1650)
        scree_fall = g_sat(g_div(g_rsub(slope, 0.60, 1880, -1750), 0.25, 2050, -1750), 2210, -1750)
        scree_mask = g_mul(g_mul(scree_rise, scree_fall, 2380, -1700), g_wrap(scree_strength), 2540, -1700)
        scree_mask = g_mul(scree_mask, g_wrap(biome_blend), 2700, -1700)
        scenic = g_lerp(tinted, g_wrap(scree_color), scree_mask, 2860, -1650)

        realistic = scenic

        # Snow rarely sits on sand: gate by 1 - sandWeight * 0.85.
        sand_gate = create_expr(ground, unreal.MaterialExpressionMultiply, 2340, -1600)
        set_prop(sand_gate, "const_b", 0.85)
        connect(vc_g, sand_gate, 0)
        sand_one = create_expr(ground, unreal.MaterialExpressionOneMinus, 2510, -1600)
        connect(sand_gate, sand_one)

        snow_a = create_expr(ground, unreal.MaterialExpressionMultiply, 2510, -1200)
        connect(h_sat, snow_a, 0)
        connect(s_sat, snow_a, 1)
        snow_b = create_expr(ground, unreal.MaterialExpressionMultiply, 2680, -1300)
        connect(snow_a, snow_b, 0)
        connect(sand_one, snow_b, 1)
        snow_c = create_expr(ground, unreal.MaterialExpressionMultiply, 2850, -1400)
        connect(snow_b, snow_c, 0)
        connect(biome_blend, snow_c, 1)

        if noise is not None:
            j_mul = create_expr(ground, unreal.MaterialExpressionMultiply, 2680, -1700)
            set_prop(j_mul, "const_b", 0.45)
            connect(noise["expr"], j_mul, 0)
            j_add = create_expr(ground, unreal.MaterialExpressionAdd, 2850, -1700)
            set_prop(j_add, "const_b", 0.72)
            connect(j_mul, j_add, 0)
            snow_mul = create_expr(ground, unreal.MaterialExpressionMultiply, 3010, -1550)
            connect(snow_c, snow_mul, 0)
            connect(j_add, snow_mul, 1)
            snow_mask = create_expr(ground, unreal.MaterialExpressionSaturate, 3180, -1550)
            connect(snow_mul, snow_mask)
        else:
            snow_mask = create_expr(ground, unreal.MaterialExpressionSaturate, 3180, -1550)
            connect(snow_c, snow_mask)

        snowed = create_expr(ground, unreal.MaterialExpressionLinearInterpolate, 3340, 300)
        connect(realistic["expr"], snowed, 0)
        connect(snow_color, snowed, 1)
        connect(snow_mask, snowed, 2)

        line = vector(ground, "LineColor", unreal.LinearColor(0.032, 0.035, 0.042, 1.0), 1040, 460)
        lerp = create_expr(ground, unreal.MaterialExpressionLinearInterpolate, 1240, 300)
        connect(snowed, lerp, 0)
        connect(line, lerp, 1)
        connect(final_mask, lerp, 2)

        rough = scalar(ground, "Roughness", 0.9, 1040, -220)
        metal = scalar(ground, "Metallic", 0.0, 1040, -140)
        spec = scalar(ground, "Specular", 0.32, 1040, -60)

        # Snow is smoother than grass/rock; the fine octave also breaks up the roughness so
        # the surface catches light unevenly (wet/dry, gravel/dust) instead of one glossy sheet.
        rough_base = rough
        rough_mix = create_expr(ground, unreal.MaterialExpressionLinearInterpolate, 3010, -220)
        connect(rough_base, rough_mix, 0)
        connect(snow_rough, rough_mix, 1)
        connect(snow_mask, rough_mix, 2)

        lib.connect_material_property(lerp, "", unreal.MaterialProperty.MP_BASE_COLOR)
        lib.connect_material_property(rough_mix, "", unreal.MaterialProperty.MP_ROUGHNESS)
        lib.connect_material_property(metal, "", unreal.MaterialProperty.MP_METALLIC)
        lib.connect_material_property(spec, "", unreal.MaterialProperty.MP_SPECULAR)

        for flag in ("used_with_static_mesh", "used_with_instanced_static_meshes"):
            try:
                ground.set_editor_property(flag, True)
            except Exception as exc:  # noqa: BLE001
                print("S12_5_PROP_WARN M_Ground.%s: %s" % (flag, exc))

        lib.layout_material_expressions(ground)
        compiled = lib.recompile_material(ground)
        print("S21_INFO M_Ground recompile=%s" % ("OK" if compiled else "FAILED (check graph log)"))
        save(ground)
        print("S12_5_INFO M_Ground graph rebuilt (grid + vertex-color biome blend + S21 snow/noise)")
    except Exception as exc:  # noqa: BLE001
        print("S12_5_ERROR M_Ground graph: %s" % exc)

# ---------------------------------------------------------------- instances
GROUND_PARAMS = {
    "BaseColor": unreal.LinearColor(0.085, 0.090, 0.100, 1.0),
    "LineColor": unreal.LinearColor(0.032, 0.035, 0.042, 1.0),
    "GrassColor": unreal.LinearColor(0.085, 0.115, 0.045, 1.0),
    "ForestColor": unreal.LinearColor(0.018, 0.052, 0.014, 1.0),
    "SandColor": unreal.LinearColor(0.28, 0.235, 0.155, 1.0),
    "RockColor": unreal.LinearColor(0.10, 0.098, 0.094, 1.0),
    # S21: snow line / noise break-up (BiomeBlend=0 instances ignore the snow mask).
    "SnowColor": unreal.LinearColor(0.58, 0.62, 0.68, 1.0),
    "SnowLineCm": 7000.0,
    "SnowFadeCm": 900.0,
    "SnowSlopeMin": 0.55,
    "SnowSlopeRange": 0.45,
    "SnowRoughness": 0.55,
    "NoiseStrength": 0.14,
    "ScreeColor": unreal.LinearColor(0.205, 0.180, 0.150, 1.0),
    "ScreeStrength": 0.0,
    "Roughness": 0.9,
    "Metallic": 0.0,
    "Specular": 0.32,
    "InvTileSize": 0.01,
    "BiomeBlend": 0.0,
    "GridStrength": 1.0,
}


def make_instance(name, biome_blend, grid_strength, noise_strength, extras=None):
    try:
        if unreal.EditorAssetLibrary.does_asset_exist("%s/%s" % (MAT, name)):
            mi = unreal.EditorAssetLibrary.load_asset("%s/%s" % (MAT, name))
        else:
            mi = tools.create_asset(name, MAT, unreal.MaterialInstanceConstant,
                                    unreal.MaterialInstanceConstantFactoryNew())
        if ground is not None:
            lib.set_material_instance_parent(mi, ground)
        for key, value in GROUND_PARAMS.items():
            if isinstance(value, unreal.LinearColor):
                lib.set_material_instance_vector_parameter_value(mi, key, value)
            else:
                lib.set_material_instance_scalar_parameter_value(mi, key, float(value))
        lib.set_material_instance_scalar_parameter_value(mi, "BiomeBlend", float(biome_blend))
        lib.set_material_instance_scalar_parameter_value(mi, "GridStrength", float(grid_strength))
        lib.set_material_instance_scalar_parameter_value(mi, "NoiseStrength", float(noise_strength))
        for key, value in (extras or {}).items():
            if isinstance(value, unreal.LinearColor):
                lib.set_material_instance_vector_parameter_value(mi, key, value)
            else:
                lib.set_material_instance_scalar_parameter_value(mi, key, float(value))
        save(mi)
        print("S12_5_INFO %s parent=%s BiomeBlend=%.2f GridStrength=%.2f NoiseStrength=%.2f extras=%s" % (
            name, ground.get_path_name() if ground is not None else "MISSING",
            biome_blend, grid_strength, noise_strength, sorted((extras or {}).keys())))
        return mi
    except Exception as exc:  # noqa: BLE001
        print("S12_5_ERROR %s: %s" % (name, exc))
        return None


# Keep the old concrete look everywhere MI_Ground is used (cube fallback + 8 km far plane).
make_instance("MI_Ground", 0.0, 1.0, 0.10)
# Smooth terrain mesh: biome blend + snow + S24.1 multi-octave break-up / scree / strata.
make_instance("MI_GroundTerrain", 1.0, 0.18, 0.22, {
    "ScreeStrength": 0.30,
})

print("S12_5_TERRAIN_MATERIALS_DONE")
