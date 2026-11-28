# -*- coding: utf-8 -*-
"""W5 · 资产构建（无界面 commandlet）

  1. 用 ArtStaging/W5_LUT/T_LUT_E3_Flat_16.png 原地重导 T_LUT_E3_Flat（吉卜力 LUT）
  2. 重建 PP_Flat：天空按 SceneDepth 遮罩不参与色阶，色阶降到 12 档且只混 55%
  3. dump 地面母材质 / _Flat 实例结构 → build/w5/dump.json（决定多贴图随机偏移的落点）

运行：
  "D:\\ue\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "E:\\gameset\\World.uproject" ^
      -ExecCmds="py exec(open(r'E:/gameset/Tools/art/w5_build_assets.py').read()); quit" ^
      -unattended -nosplash -nosound
"""
import json
import os
import traceback

import unreal

OUT_DIR = r"E:/gameset/build/w5"
LUT_PNG = r"E:/gameset/ArtStaging/W5_LUT/T_LUT_E3_Flat_16.png"
LUT_PKG = "/Game/Environment/Textures/Atmosphere/LUT"
LUT_NAME = "T_LUT_E3_Flat"
PP_PKG = "/Game/Environment/PostProcess"
PP_NAME = "PP_Flat"

MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary

# 关键点：
#   · SceneDepth 取自第二个 SceneTexture 节点（SceneTextureId = SceneDepth），它的 Color 输出
#     就是深度（cm）。天空/未写深度的像素读到 0 或极大值，两种都按「天空」处理。
#   · 色阶只是「柔化」，不是色块：Steps=12，只混 55%，天空完全不混（SkyResidual=0）。
#   · 旧的 Flat LUT（posterize 6 档 + 降饱和 0.82）已经换成吉卜力 LUT，所以这里不再压饱和。
HLSL = r"""float3 c = SceneColor;
float luma = dot(c, float3(0.2126, 0.7152, 0.0722));

// 1) 极轻的柔化：12 档，且只混 Amount*0.55 —— 吉卜力要的是柔面，不是色块
c = lerp(luma.xxx, c, Sat);
c = (c - 0.5) * Contrast + 0.5;
float3 q = floor(max(c, 0.0) * Steps + 0.5) / Steps;
c = lerp(c, q, Amount * Soft);

// 2) 天空遮罩：深度为 0（未写）或超过 SkyFar 的都算天空
float d = max(max(SceneDepth.r, SceneDepth.g), SceneDepth.b);
d = (d < 1.0) ? 1.0e9 : d;
float m = saturate((d - SkyNear) / max(SkyFar - SkyNear, 1.0));
m = m * m * (3.0 - 2.0 * m);          // smoothstep：地平线附近软过渡，不出硬边
float keep = lerp(1.0, SkyResidual, m);

return max(lerp(SceneColor, c, keep), 0.0);
"""

report = {"ok": True, "steps": [], "lut": {}, "pp": {}, "dump": {}}
UNREAL_LOG = unreal.log


def log(msg):
    report["steps"].append(str(msg))
    UNREAL_LOG("[W5] " + str(msg))


def ensure_dir(path):
    if not os.path.isdir(path):
        os.makedirs(path)


# ---------------------------------------------------------------- 1. LUT
def _tex_group():
    """UE 5.8 的 Python 枚举名对不上时不要炸：拿不到就不设 lod_group（LUT 采样不依赖它）。"""
    for nm in ("TEXTUREGROUP_COLORLOOKUP", "TextureGroup.TEXTUREGROUP_COLORLOOKUP",
               "TEXTUREGROUP_NUM"):
        try:
            if hasattr(unreal.TextureGroup, nm):
                return getattr(unreal.TextureGroup, nm)
        except Exception:
            pass
    for nm in ("TEXTUREGROUP_COLORLOOKUP", "COLORLOOKUP"):
        try:
            return getattr(unreal.TextureGroup, nm)
        except Exception:
            pass
    try:
        return unreal.TextureGroup["TEXTUREGROUP_COLORLOOKUP"]
    except Exception:
        return None


def import_lut():
    full = LUT_PKG + "/" + LUT_NAME
    if EAL.does_asset_exist(full):
        EAL.delete_asset(full)
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", LUT_PNG)
    task.set_editor_property("destination_path", LUT_PKG)
    task.set_editor_property("destination_name", LUT_NAME)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("automated", True)
    task.set_editor_property("save", True)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    tex = EAL.load_asset(full)
    if tex is None:
        report["ok"] = False
        log("FATAL: LUT import produced no asset")
        return None
    want = {
        "srgb": False,
        "mip_gen_settings": unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS,
        "compression_settings": unreal.TextureCompressionSettings.TC_DEFAULT,
        "lod_group": _tex_group(),
        "filter": unreal.TextureFilter.TF_BILINEAR,
        "address_x": unreal.TextureAddress.TA_CLAMP,
        "address_y": unreal.TextureAddress.TA_CLAMP,
        "never_stream": True,
    }
    info = {}
    for k, v in want.items():
        try:
            tex.set_editor_property(k, v)
        except Exception as exc:
            info[k] = "ERR " + str(exc)
    for k in want.keys():
        try:
            info[k] = str(tex.get_editor_property(k))
        except Exception:
            info[k] = "?"
    EAL.save_loaded_asset(tex, False)
    report["lut"] = info
    log("LUT imported %s readback=%s" % (full, json.dumps(info, ensure_ascii=False)))
    return full


# ---------------------------------------------------------------- 2. PP_Flat
def make_scalar(mat, name, default, x, y, lo=None, hi=None):
    e = MEL.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", float(default))
    if lo is not None:
        try:
            e.set_editor_property("slider_min", float(lo))
            e.set_editor_property("slider_max", float(hi))
        except Exception:
            pass
    return e


def build_pp_flat():
    full = PP_PKG + "/" + PP_NAME
    if EAL.does_asset_exist(full):
        log("PP_Flat exists -> rebuild")
        EAL.delete_asset(full)
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    mat = tools.create_asset(PP_NAME, PP_PKG, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)
    try:
        mat.set_editor_property("blendable_location",
                                unreal.BlendableLocation.BL_SCENE_COLOR_AFTER_TONEMAPPING)
    except Exception as exc:
        log("blendable_location: %s" % exc)
    for prop in ("blendable_output_alpha", "b_enable_alpha_output"):
        try:
            mat.set_editor_property(prop, False)
        except Exception:
            pass

    # 场景色
    scene = MEL.create_material_expression(mat, unreal.MaterialExpressionSceneTexture, -1200, -200)
    scene.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
    # 场景深度（天空遮罩用）
    depth = MEL.create_material_expression(mat, unreal.MaterialExpressionSceneTexture, -1200, 60)
    depth.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_SCENE_DEPTH)

    p_amount = make_scalar(mat, "EffectStrength", 1.0, -1200, 320, 0.0, 1.0)
    p_steps = make_scalar(mat, "Steps", 12.0, -1200, 420, 2.0, 64.0)
    p_sat = make_scalar(mat, "Sat", 1.0, -1200, 520, 0.0, 2.0)
    p_contrast = make_scalar(mat, "Contrast", 1.0, -1200, 620, 0.5, 2.0)
    p_soft = make_scalar(mat, "Soft", 0.55, -1200, 720, 0.0, 1.0)
    p_skynear = make_scalar(mat, "SkyNear", 150000.0, -1200, 820)      # 1.5 km
    p_skyfar = make_scalar(mat, "SkyFar", 600000.0, -1200, 920)        # 6 km
    p_skyres = make_scalar(mat, "SkyResidual", 0.0, -1200, 1020, 0.0, 1.0)

    custom = MEL.create_material_expression(mat, unreal.MaterialExpressionCustom, -600, 0)
    custom.set_editor_property("description", "GhibliPost")
    custom.set_editor_property("code", HLSL)
    custom.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    names = ["SceneColor", "SceneDepth", "Amount", "Steps", "Sat", "Contrast", "Soft",
             "SkyNear", "SkyFar", "SkyResidual"]
    cin = []
    for nm in names:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", nm)
        cin.append(ci)
    custom.set_editor_property("inputs", cin)
    srcs = [scene, depth, p_amount, p_steps, p_sat, p_contrast, p_soft, p_skynear, p_skyfar,
            p_skyres]
    for nm, src in zip(names, srcs):
        MEL.connect_material_expressions(src, "", custom, nm)
    MEL.connect_material_property(custom, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    MEL.recompile_material(mat)
    MEL.layout_material_expressions(mat)
    EAL.save_loaded_asset(mat, False)

    info = {"expressions": MEL.get_num_material_expressions(mat)}
    for nm in ("EffectStrength", "Steps", "Sat", "Contrast", "Soft", "SkyNear", "SkyFar",
               "SkyResidual"):
        try:
            info[nm] = MEL.get_material_default_scalar_parameter_value(mat, nm)
        except Exception:
            info[nm] = "?"
    report["pp"] = info
    log("PP_Flat rebuilt: %s" % json.dumps(info, ensure_ascii=False))
    return full


# ---------------------------------------------------------------- 3. dump
def expr_info(e, max_code=900):
    d = {"class": e.__class__.__name__}
    for prop in ("parameter_name", "default_value", "r", "g", "b", "code", "description",
                 "scene_texture_id", "const_a", "const_b", "text", "texture", "material",
                 "coordinate_index", "period"):
        try:
            v = e.get_editor_property(prop)
        except Exception:
            continue
        if isinstance(v, (int, float)):
            d[prop] = v
        elif isinstance(v, str):
            d[prop] = v[:max_code]
        elif v is None:
            d[prop] = None
        else:
            try:
                d[prop] = v.get_path_name() if hasattr(v, "get_path_name") else str(v)
            except Exception:
                d[prop] = "?"
    return d


def dump_material(path):
    mat = EAL.load_asset(path)
    if mat is None:
        return {"missing": path}
    out = {"path": path, "class": mat.__class__.__name__, "expressions": []}
    try:
        parent = mat.get_editor_property("parent")
        out["parent"] = parent.get_path_name() if parent else None
    except Exception:
        pass
    try:
        for e in MEL.get_material_expressions(mat):
            out["expressions"].append(expr_info(e))
    except Exception as exc:
        out["expr_error"] = str(exc)
    try:
        out["scalars"] = {str(n): MEL.get_material_default_scalar_parameter_value(mat, n)
                          for n in MEL.get_scalar_parameter_names(mat)}
    except Exception as exc:
        out["scalars_error"] = str(exc)
    try:
        out["textures"] = {str(n): str(MEL.get_material_default_texture_parameter_value(mat, n))
                           for n in MEL.get_texture_parameter_names(mat)}
    except Exception as exc:
        out["textures_error"] = str(exc)
    # 属性入口节点类型（判断有没有 Specular / Normal 入口）
    entries = {}
    for prop in ("MP_BASE_COLOR", "MP_ROUGHNESS", "MP_SPECULAR", "MP_NORMAL",
                 "MP_METALLIC", "MP_EMISSIVE_COLOR"):
        try:
            flag = getattr(unreal.MaterialProperty, prop)
        except Exception:
            continue
        try:
            node = MEL.get_material_property_input_node(mat, flag)
            entries[prop] = node.__class__.__name__ if node is not None else None
        except Exception as exc:
            entries[prop] = "ERR " + str(exc)
    out["entries"] = entries
    return out


def do_dump():
    out = {}
    out["ground_master"] = dump_material("/Game/Environment/Materials/M_GroundTerrain_S50")
    out["ground_mi"] = dump_material("/Game/Environment/Materials/Instances/MI_GroundTerrain_S50")
    out["ground_flat"] = dump_material(
        "/Game/Environment/Materials/Instances/MI_GroundTerrain_S50_Flat")
    out["ground_flat_alt"] = dump_material(
        "/Game/Environment/Materials/Instances/MI_GroundTerrain_Flat")
    out["veg_master"] = dump_material("/Game/Environment/Materials/M_VegCard_Master")
    out["prop_master"] = dump_material("/Game/Environment/Props/M_Prop_Master")
    out["water_master"] = dump_material("/Game/Environment/Water/M_Water_Ocean")
    try:
        out["flat_assets"] = [str(a) for a in EAL.list_assets("/Game/Environment", recursive=True)
                              if str(a).endswith("_Flat")]
    except Exception as exc:
        out["flat_assets"] = ["ERR " + str(exc)]
    report["dump"] = out


try:
    ensure_dir(OUT_DIR)
    try:
        import_lut()
    except Exception:
        report["ok"] = False
        log("LUT phase crashed: " + traceback.format_exc())
    try:
        build_pp_flat()
    except Exception:
        report["ok"] = False
        log("PP phase crashed: " + traceback.format_exc())
    try:
        do_dump()
    except Exception:
        report["ok"] = False
        log("dump phase crashed: " + traceback.format_exc())
except Exception:
    report["ok"] = False
    log("FATAL " + traceback.format_exc())

with open(os.path.join(OUT_DIR, "build_assets.json"), "w", encoding="utf-8") as f:
    json.dump(report, f, ensure_ascii=False, indent=1)
with open(os.path.join(OUT_DIR, "dump.json"), "w", encoding="utf-8") as f:
    json.dump(report["dump"], f, ensure_ascii=False, indent=1)
log("done -> %s" % os.path.join(OUT_DIR, "build_assets.json"))
