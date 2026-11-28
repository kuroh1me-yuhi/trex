"""world - E4: author /Game/Environment/Water/M_Water_Ocean and M_Water_River.

Both materials are one graph family (translucent, surface, per-pixel lighting, two sided):

    UV (world metres from the vertex buffer) / TileMeters        -> Panner(FlowSpeed*Scale)
    T_WaterNormal_01/02 (BC5 normals, green flipped)             -> angle-corrected blend
    SceneDepth - PixelDepth (cm)                                 -> water thickness
      -> level colour (shallow green-turquoise -> deep blue) and opacity 0.8x..0.95
    DepthFade(40 cm) * T_WaterFoam_512                           -> shoreline foam band
    Fresnel (view angle)                                         -> sky/reflection tint

River flow direction: the ripple Panners of M_Water_River take their Speed from the
vertex colour (R,G = 0.5+0.5*Ux,Uy = unit downstream vector in world XY; B = 0 on rivers,
B = 1 on lakes/ocean). Speed = Lerp(-D*|flow|*FlowSpeedScale, flow*FlowSpeedScale, B), so the
pattern travels downstream (a Panner moves its pattern along -Speed). M_Water_Ocean keeps
the constant-speed graph (no vertex path).

Exposed parameters (C++/MIDs read these):
  TileSwell, TileChop, FlowSpeedScale, NormalStrength,
  ShallowColor, DeepColor, ReflectionColor, FresnelExponent,
  DepthRange, DepthCurve, OpacityBase, OpacityDeep, FoamStrength, FoamColor, FoamTile

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=E:/gameset/Tools/art/make_e4_water_materials.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/e4/make_water_materials.log
"""
import json
import math
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = "/Game/Environment/Water"
TEX = OUT + "/Textures"
REPORT = PROJECT_DIR + "/build/e4/water_material_report.json"

NORMAL_SWELL = TEX + "/T_WaterNormal_01_1024"
NORMAL_CHOP = TEX + "/T_WaterNormal_02_1024"
FOAM_MASK = TEX + "/T_WaterFoam_512"

BLEND_ANGLE_FN = "/Engine/Functions/Engine_MaterialFunctions02/Utility/BlendAngleCorrectedNormals"

DATA = {"materials": {}, "errors": []}


def log(msg):
    text = "E4_WATERMAT " + str(msg)
    print(text)
    unreal.log(text)


def warn(msg):
    DATA["errors"].append(str(msg))
    text = "E4_WATERMAT WARN " + str(msg)
    print(text)
    unreal.log_warning(text)


def load_tex(path):
    asset = unreal.load_asset(path)
    if asset is None:
        warn(f"texture missing: {path}")
    return asset


class Graph:
    """Thin helper over MaterialEditingLibrary; every call logs a failure instead of raising."""

    def __init__(self, asset, tag):
        self.asset = asset
        self.mel = unreal.MaterialEditingLibrary
        self.tag = tag
        self.nodes = 0

    def expr(self, cls_name, x, y):
        cls = getattr(unreal, cls_name, None)
        if cls is None:
            warn(f"{self.tag}: no expression class {cls_name}")
            return None
        node = self.mel.create_material_expression(self.asset, cls, x, y)
        if node is None:
            warn(f"{self.tag}: could not create {cls_name}")
            return None
        self.nodes += 1
        return node

    def set(self, node, names, value):
        if node is None:
            return False
        if isinstance(names, str):
            names = [names]
        for name in names:
            try:
                node.set_editor_property(name, value)
                return True
            except Exception:  # noqa: BLE001
                continue
        warn(f"{self.tag}: {node.get_class().get_name()}.{names} = {value!r} rejected")
        return False

    def connect(self, src, dst, dst_inputs, src_output=""):
        if src is None or dst is None:
            return False
        if isinstance(dst_inputs, str):
            dst_inputs = [dst_inputs]
        for pin in dst_inputs:
            try:
                if self.mel.connect_material_expressions(src, src_output, dst, pin):
                    return True
            except Exception:  # noqa: BLE001
                continue
        warn(f"{self.tag}: connect {src.get_class().get_name()} -> "
             f"{dst.get_class().get_name()}[{dst_inputs}] failed")
        return False

    def prop(self, src, prop, output=""):
        if src is None:
            return False
        try:
            return bool(self.mel.connect_material_property(src, output, prop))
        except Exception as exc:  # noqa: BLE001
            warn(f"{self.tag}: property {prop} failed ({exc})")
            return False

    # ---- convenience nodes -------------------------------------------------
    def scalar(self, name, value, x, y):
        node = self.expr("MaterialExpressionScalarParameter", x, y)
        self.set(node, "parameter_name", name)
        self.set(node, "default_value", float(value))
        return node

    def vec(self, name, rgba, x, y):
        node = self.expr("MaterialExpressionVectorParameter", x, y)
        self.set(node, "parameter_name", name)
        self.set(node, "default_value", unreal.LinearColor(*rgba))
        return node

    def const2(self, x_value, y_value, x, y):
        node = self.expr("MaterialExpressionConstant2Vector", x, y)
        self.set(node, "r", float(x_value))
        self.set(node, "g", float(y_value))
        return node

    def const1(self, value, x, y):
        node = self.expr("MaterialExpressionConstant", x, y)
        self.set(node, "r", float(value))
        return node

    def const3(self, values, x, y):
        node = self.expr("MaterialExpressionConstant3Vector", x, y)
        self.set(node, "constant", unreal.LinearColor(values[0], values[1], values[2], 1.0))
        return node

    def op(self, cls_name, x, y, a=None, b=None, c=None, pins=("A", "B", "C")):
        node = self.expr(cls_name, x, y)
        if a is not None and len(pins) > 0:
            self.connect(a, node, pins[0])
        if b is not None and len(pins) > 1:
            self.connect(b, node, pins[1])
        if c is not None and len(pins) > 2:
            self.connect(c, node, pins[2])
        return node

    def mul(self, a, b, x, y):
        return self.op("MaterialExpressionMultiply", x, y, a, b)

    def add(self, a, b, x, y):
        return self.op("MaterialExpressionAdd", x, y, a, b)

    def lerp(self, a, b, alpha, x, y):
        return self.op("MaterialExpressionLinearInterpolate", x, y, a, b, alpha,
                       pins=("A", "B", "Alpha"))

    def saturate(self, a, x, y):
        return self.op("MaterialExpressionSaturate", x, y, a, pins=("",))

    def power(self, base, exponent, x, y):
        node = self.expr("MaterialExpressionPower", x, y)
        self.connect(base, node, ["Base"])
        for pin in ("Exponent", "Exp", "B"):
            try:
                if self.mel.connect_material_expressions(exponent, "", node, pin):
                    return node
            except Exception:  # noqa: BLE001
                continue
        warn(f"{self.tag}: could not connect the power exponent")
        return node

    def divide(self, a, b, x, y):
        return self.op("MaterialExpressionDivide", x, y, a, b)

    def oneminus(self, a, x, y):
        return self.op("MaterialExpressionOneMinus", x, y, a, pins=("",))


def river_flow_speeds(g, cfg, flow_scale, swell_const, chop_const):
    """Panner Speed sources for a river whose ripples follow the water.

    VertexColor R,G = 0.5+0.5*Ux,Uy (unit downstream vector); B = 0 on rivers, 1 on lake/ocean.
    D = RG*2-1. The Panner moves its pattern along -Speed, so the river speed is
    -D * |constant| * FlowSpeedScale. B = 1 falls back to the constant (swell_const / chop_const,
    which already include FlowSpeedScale).
    """
    vc = g.expr("MaterialExpressionVertexColor", -2640, -380)
    flow_rg = g.expr("MaterialExpressionComponentMask", -2480, -380)
    g.set(flow_rg, "r", True)
    g.set(flow_rg, "g", True)
    g.connect(vc, flow_rg, "")
    flow_b = g.expr("MaterialExpressionComponentMask", -2480, -260)
    g.set(flow_b, "r", False)
    g.set(flow_b, "g", False)
    g.set(flow_b, "b", True)
    g.connect(vc, flow_b, "")
    two = g.const1(2.0, -2480, -520)
    rg_x2 = g.mul(flow_rg, two, -2300, -420)
    one = g.const1(1.0, -2300, -540)
    downstream = g.op("MaterialExpressionSubtract", -2140, -420, rg_x2, one)

    swell_k = g.const1(-math.hypot(*cfg["flow_swell"]), -2300, -640)
    chop_k = g.const1(-math.hypot(*cfg["flow_chop"]), -2300, -600)
    swell_vec = g.mul(g.mul(downstream, swell_k, -2000, -640), flow_scale, -1860, -640)
    chop_vec = g.mul(g.mul(downstream, chop_k, -2000, -600), flow_scale, -1860, -600)
    swell_out = g.lerp(swell_vec, swell_const, flow_b, -1700, -640)
    chop_out = g.lerp(chop_vec, chop_const, flow_b, -1700, -600)
    return swell_out, chop_out


def build_material(name, cfg):
    mel = unreal.MaterialEditingLibrary
    path = f"{OUT}/{name}"
    asset = unreal.load_asset(path)
    if asset is None:
        factory = unreal.MaterialFactoryNew()
        asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            name, OUT, unreal.Material, factory)
        if asset is None:
            warn(f"could not create {name}")
            return None
        log(f"created {name}")
    else:
        for expr in list(mel.get_material_expressions(asset)):
            mel.delete_material_expression(asset, expr)
        log(f"cleared {name}")

    g = Graph(asset, name)
    g.set(asset, "material_domain", unreal.MaterialDomain.MD_SURFACE)
    g.set(asset, "shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    g.set(asset, "blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    g.set(asset, ["translucency_lighting_mode", "lighting_mode"],
          unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
    g.set(asset, "two_sided", True)
    g.set(asset, "used_with_static_lighting", False)

    # ---------------------------------------------------------------- inputs
    tex_coord = g.expr("MaterialExpressionTextureCoordinate", -2400, 900)
    g.set(tex_coord, "coordinate_index", 0)

    tile_swell = g.scalar("TileSwell", cfg["tile_swell"], -2400, 300)
    tile_chop = g.scalar("TileChop", cfg["tile_chop"], -2400, 420)
    flow_scale = g.scalar("FlowSpeedScale", 1.0, -2400, 540)
    normal_strength = g.scalar("NormalStrength", cfg.get("normal_strength", 1.0), -2400, 660)

    flow_swell = g.const2(cfg["flow_swell"][0], cfg["flow_swell"][1], -2400, -260)
    flow_chop = g.const2(cfg["flow_chop"][0], cfg["flow_chop"][1], -2400, -140)
    swell_speed = g.mul(flow_swell, flow_scale, -2200, -220)
    chop_speed = g.mul(flow_chop, flow_scale, -2200, -100)
    swell_flow, chop_flow = swell_speed, chop_speed
    if cfg.get("flow_from_vertex"):
        # rivers: the ripples follow the downstream direction stored in vertex colour
        swell_flow, chop_flow = river_flow_speeds(g, cfg, flow_scale, swell_speed, chop_speed)

    uv_swell = g.divide(tex_coord, tile_swell, -2200, 300)
    uv_chop = g.divide(tex_coord, tile_chop, -2200, 440)
    pan_swell = g.expr("MaterialExpressionPanner", -2000, 300)
    g.connect(uv_swell, pan_swell, "Coordinate")
    g.connect(swell_flow, pan_swell, "Speed")
    pan_chop = g.expr("MaterialExpressionPanner", -2000, 460)
    g.connect(uv_chop, pan_chop, "Coordinate")
    g.connect(chop_flow, pan_chop, "Speed")

    samp_swell = g.expr("MaterialExpressionTextureSampleParameter2D", -1760, 300)
    g.set(samp_swell, "parameter_name", "NormalSwell")
    g.set(samp_swell, "texture", load_tex(NORMAL_SWELL))
    g.connect(pan_swell, samp_swell, ["UVs", "Coordinates", ""])

    samp_chop = g.expr("MaterialExpressionTextureSampleParameter2D", -1760, 520)
    g.set(samp_chop, "parameter_name", "NormalChop")
    g.set(samp_chop, "texture", load_tex(NORMAL_CHOP))
    g.connect(pan_chop, samp_chop, ["UVs", "Coordinates", ""])

    # ---------------------------------------------------- normal blending
    # /Engine/.../BlendAngleCorrectedNormals has inputs BaseNormal / AdditionalNormal
    # (read out of the function asset), so the engine function is used directly.
    fn = unreal.load_asset(BLEND_ANGLE_FN)
    normal_out = None
    if fn is not None:
        call = g.expr("MaterialExpressionMaterialFunctionCall", -1520, 380)
        g.set(call, "material_function", fn)
        base_ok = g.connect(samp_swell, call, ["BaseNormal", "Normal 01", "A"])
        add_ok = g.connect(samp_chop, call, ["AdditionalNormal", "Normal 02", "B"])
        if base_ok and add_ok:
            normal_out = call
            DATA["materials"].setdefault(name, {})["normal_blend"] = "BlendAngleCorrectedNormals fn"
        else:
            warn(f"{name}: model function inputs (base={base_ok} add={add_ok})")
            g.set(call, "material_function", None)
    if normal_out is None:
        custom = g.expr("MaterialExpressionCustom", -1520, 380)
        g.set(custom, "code", cfg["blend_code"])
        g.set(custom, "description", "BlendAngleCorrectedNormals")
        g.set(custom, "output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
        inputs = []
        for pin in ("A", "B"):
            entry = unreal.CustomInput()
            entry.set_editor_property("input_name", pin)
            inputs.append(entry)
        if g.set(custom, "inputs", inputs):
            g.connect(samp_swell, custom, "A")
            g.connect(samp_chop, custom, "B")
            normal_out = custom
            DATA["materials"].setdefault(name, {})["normal_blend"] = "custom node"
        else:
            warn(f"{name}: custom node inputs rejected")
    if normal_out is None:
        # last resort: UDN whiteout blend on the two normal maps
        mask_xy_a = g.expr("MaterialExpressionComponentMask", -1300, 380)
        g.set(mask_xy_a, "r", True)
        g.set(mask_xy_a, "g", True)
        g.connect(samp_swell, mask_xy_a, "")
        mask_xy_b = g.expr("MaterialExpressionComponentMask", -1300, 500)
        g.set(mask_xy_b, "r", True)
        g.set(mask_xy_b, "g", True)
        g.connect(samp_chop, mask_xy_b, "")
        mask_z_a = g.expr("MaterialExpressionComponentMask", -1300, 620)
        g.set(mask_z_a, "r", False)
        g.set(mask_z_a, "g", False)
        g.set(mask_z_a, "b", True)
        g.connect(samp_swell, mask_z_a, "")
        mask_z_b = g.expr("MaterialExpressionComponentMask", -1300, 740)
        g.set(mask_z_b, "r", False)
        g.set(mask_z_b, "g", False)
        g.set(mask_z_b, "b", True)
        g.connect(samp_chop, mask_z_b, "")
        flat = g.add(mask_xy_a, mask_xy_b, -1080, 400)
        zz = g.mul(mask_z_a, mask_z_b, -1080, 560)
        normal_out = g.op("MaterialExpressionAppendVector", -880, 460, flat, zz, pins=("A", "B"))
        DATA["materials"].setdefault(name, {})["normal_blend"] = "whiteout fallback"
    DATA["materials"].setdefault(name, {})["normal_blend_nodes"] = g.nodes

    flat_normal = g.const3((0.0, 0.0, 1.0), -1300, 700)
    normal = g.lerp(flat_normal, normal_out, normal_strength, -1080, 520)

    # ------------------------------------------------------- thickness
    # E8: 掠射角修正。SceneDepth-PixelDepth 量的是「视线在水面后走了多远才碰到地形」，在
    # 近水平视角下会被放大 1/sin(俯角) 倍（-6° 时 10 倍），直接把 1 cm 的浅水读成 5 m 的
    # 深水 —— 岸线因此永远没有渐变、也没有泡沫带，整片水就是一块平灰。这里乘上
    # |CameraVectorWS.z|（水平面法线的投影 = sin 俯角）把它还原成「近似垂直水深」。
    scene_depth = g.expr("MaterialExpressionSceneDepth", -1080, 60)
    pixel_depth = g.expr("MaterialExpressionPixelDepth", -1080, 180)
    thickness_raw = g.op("MaterialExpressionSubtract", -880, 120, scene_depth, pixel_depth)
    camera_vec = g.expr("MaterialExpressionCameraVectorWS", -1300, 40)
    camera_z = g.expr("MaterialExpressionComponentMask", -1140, 40)
    g.set(camera_z, "r", False)
    g.set(camera_z, "g", False)
    g.set(camera_z, "b", True)
    g.connect(camera_vec, camera_z, "")
    angle = g.expr("MaterialExpressionAbs", -980, 40)
    g.connect(camera_z, angle, "")
    # 下界 0.08：正俯视永远不会到 0，掠射角也不会除到无穷
    angle_floor = g.const1(0.08, -980, -80)
    angle_safe = g.saturate(g.add(angle, angle_floor, -820, 40), -660, 40)
    thickness = g.mul(thickness_raw, angle_safe, -540, 120)
    depth_range = g.scalar("DepthRange", cfg["depth_range"], -1300, 1000)
    depth_t = g.saturate(g.divide(thickness, depth_range, -700, 140), -400, 140)
    depth_curve_param = g.scalar("DepthCurve", cfg["depth_curve"], -1300, 1120)
    depth_curve = g.power(depth_t, depth_curve_param, -240, 140)

    # ------------------------------------------------------- colour + opacity
    shallow = g.vec("ShallowColor", cfg["shallow"], -1300, 1240)
    deep = g.vec("DeepColor", cfg["deep"], -1300, 1360)
    water_color = g.lerp(shallow, deep, depth_curve, -180, 240)
    reflection = g.vec("ReflectionColor", cfg["reflection"], -1300, 1480)
    fresnel_exp = g.scalar("FresnelExponent", cfg["fresnel"], -1300, 1600)
    fresnel = g.expr("MaterialExpressionFresnel", -360, 420)
    g.set(fresnel, "exponent", cfg["fresnel"])
    g.set(fresnel, "base_reflect_fraction", 0.02)
    g.connect(normal, fresnel, "Normal")
    g.connect(fresnel_exp, fresnel, "ExponentIn")
    base_color = g.lerp(water_color, reflection, fresnel, 40, 260)

    opacity_base = g.scalar("OpacityBase", cfg["opacity_base"], -1300, 1720)
    opacity_deep = g.scalar("OpacityDeep", cfg["opacity_deep"], -1300, 1840)
    opacity = g.lerp(opacity_base, opacity_deep, depth_curve, 40, 700)

    # ------------------------------------------------------- foam band
    foam_strength = g.scalar("FoamStrength", cfg["foam"], -1300, 1960)
    foam_color = g.vec("FoamColor", (0.86, 0.92, 0.96, 1.0), -1300, 2080)
    foam_tile = g.scalar("FoamTile", 2.5, -1300, 2200)
    foam_uv = g.divide(tex_coord, foam_tile, -1080, 2200)
    foam_pan_speed = g.mul(g.const2(0.02, -0.01, -1300, 2320), flow_scale, -1080, 2320)
    foam_pan = g.expr("MaterialExpressionPanner", -880, 2200)
    g.connect(foam_uv, foam_pan, "Coordinate")
    g.connect(foam_pan_speed, foam_pan, "Speed")
    foam_tex = g.expr("MaterialExpressionTextureSampleParameter2D", -660, 2200)
    g.set(foam_tex, "parameter_name", "FoamMask")
    g.set(foam_tex, "texture", load_tex(FOAM_MASK))
    g.connect(foam_pan, foam_tex, ["UVs", "Coordinates", ""])

    # E8: 岸边泡沫带 0-40 cm —— 用同一个（已做掠射角修正的）水深算，不再用 DepthFade：
    # DepthFade 内部也是未修正的 SceneDepth-PixelDepth，掠射角下永远 SATURATE 到 1，
    # 所以 E4 的两张水面图岸边一粒泡沫都没有。
    foam_distance = g.scalar("FoamDistance", cfg["foam_distance"], -1300, 2360)
    shore_t = g.saturate(g.divide(thickness, foam_distance, -700, 1600), -540, 1600)
    shore = g.oneminus(shore_t, -400, 1600)
    foam = g.saturate(g.mul(g.mul(shore, foam_tex, -440, 1900), foam_strength, -220, 1900),
                      -40, 1900)
    foam_tinted = g.mul(foam, foam_color, 180, 1900)
    final_color = g.add(base_color, foam_tinted, 360, 300)
    final_opacity = g.saturate(g.add(opacity, foam, 360, 760), 540, 760)

    roughness = g.expr("MaterialExpressionConstant", -1080, 1500)
    g.set(roughness, "r", cfg["roughness"])
    specular = g.expr("MaterialExpressionConstant", -1080, 1380)
    g.set(specular, "r", 1.0)
    metallic = g.expr("MaterialExpressionConstant", -1080, 1260)
    g.set(metallic, "r", 0.0)

    # ------------------------------------------------------- outputs
    g.prop(final_color, unreal.MaterialProperty.MP_BASE_COLOR)
    g.prop(final_opacity, unreal.MaterialProperty.MP_OPACITY)
    g.prop(normal, unreal.MaterialProperty.MP_NORMAL)
    g.prop(roughness, unreal.MaterialProperty.MP_ROUGHNESS)
    g.prop(specular, unreal.MaterialProperty.MP_SPECULAR)
    g.prop(metallic, unreal.MaterialProperty.MP_METALLIC)

    errors = None
    try:
        errors = mel.recompile_material(asset)
    except Exception as exc:  # noqa: BLE001
        warn(f"{name}: recompile raised ({exc})")
    compile_errors = []
    try:
        if errors is not None:
            compile_errors = [str(e) for e in errors]
    except Exception:  # noqa: BLE001
        pass
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(asset, only_if_is_dirty=False)
    except Exception as exc:  # noqa: BLE001
        warn(f"{name}: save failed ({exc})")

    info = DATA["materials"].setdefault(name, {})
    info.update({
        "material": path,
        "nodes": len(mel.get_material_expressions(asset)),
        "compile_errors": compile_errors,
        "blend": str(asset.get_editor_property("blend_mode")),
        "translucency": str(asset.get_editor_property("translucency_lighting_mode")),
        "two_sided": bool(asset.get_editor_property("two_sided")),
    })
    log(f"{name}: nodes={info['nodes']} blend={info['blend']} translucent={info['translucency']} "
        f"twosided={info['two_sided']} compile_errors={len(compile_errors)}")
    if compile_errors:
        log(f"{name}: COMPILE {json.dumps(compile_errors)}")
    return asset


BLEND_CODE = """// BlendAngleCorrectedNormals (UE material function equivalent)
float3 NB = normalize(A * float3(1, 1, 0) + float3(0, 0, 1));
float3 NA = normalize(B * float3(1, 1, 0) + float3(0, 0, 1));
float3 T = normalize(float3(-NB.y, NB.x, 0.0001));
float3 Bv = cross(NB, T);
return normalize(T * NA.x + Bv * NA.y + NB * NA.z);"""

OCEAN = {
    "tile_swell": 20.0,     # E8: 12 -> 20 m（远处法线平铺的棋盘格走样）
    "tile_chop": 3.6,       # E8: 2.4 -> 3.6 m
    "flow_swell": (0.02, 0.01),
    "flow_chop": (0.10, 0.035),
    "normal_strength": 1.0,
    # E8: 0-60 cm 浅水渐变（DepthRange 90 = 渐变在中段就接近饱和），掠射角已修正
    "depth_range": 90.0,
    "depth_curve": 0.85,
    "shallow": (0.060, 0.285, 0.255, 1.0),  # green-turquoise
    "deep": (0.004, 0.024, 0.060, 1.0),     # deep blue
    "reflection": (0.22, 0.30, 0.38, 1.0),  # E8: 压暗，别把天空反成一条平灰
    "fresnel": 3.0,
    "opacity_base": 0.55,   # E8: 水线处 0.86 -> 0.55（软一点，浅水也不会整个消失）
    "opacity_deep": 0.94,
    "foam": 0.80,
    "foam_distance": 26.0,  # E8: 岸边泡沫 0-26 cm（只留一道边）
    "roughness": 0.06,
    "blend_code": BLEND_CODE,
}

RIVER = {
    "tile_swell": 6.0,
    "tile_chop": 2.0,
    "flow_swell": (0.15, 0.05),
    "flow_chop": (0.22, 0.09),
    "flow_from_vertex": True,  # ripples follow the downstream vector in vertex colour (river_flow_speeds)
    "normal_strength": 0.85,
    "depth_range": 70.0,    # E8: 400 -> 70 cm（河/湖浅、几十厘米就见底）
    "depth_curve": 0.80,
    "shallow": (0.050, 0.290, 0.230, 1.0),
    "deep": (0.010, 0.080, 0.095, 1.0),
    "reflection": (0.18, 0.26, 0.32, 1.0),
    "fresnel": 3.0,
    "opacity_base": 0.55,
    "opacity_deep": 0.90,
    "foam": 0.65,           # E8: 0 -> 0.65（河/湖岸的一道泡沫边）
    "foam_distance": 16.0,
    "roughness": 0.05,
    "blend_code": BLEND_CODE,
}


def main():
    os.makedirs(PROJECT_DIR + "/build/e4", exist_ok=True)
    only = globals().get("E4_ONLY")  # optional: a wrapper may set e.g. ("M_Water_River",)
    for name, cfg in (("M_Water_Ocean", OCEAN), ("M_Water_River", RIVER)):
        if only and name not in only:
            continue
        build_material(name, cfg)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2)
    log(f"done errors={len(DATA['errors'])} report={REPORT}")
    if DATA["errors"]:
        log("ERRORS " + json.dumps(DATA["errors"][:12]))


main()
