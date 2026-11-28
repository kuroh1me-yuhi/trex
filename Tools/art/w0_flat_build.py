# -*- coding: utf-8 -*-
"""W0 Flat 平面化 · 资产构建（LUT + PP_Flat + 母材质 FlatAmount + _Flat 实例）。

运行（无界面）：
  "D:\\ue\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "E:\\gameset\\World.uproject" ^
      -ExecCmds="py exec(open(r'E:/gameset/Tools/art/w0_flat_build.py').read()); quit" ^
      -unattended -nosplash -nosound

产出：
  /Game/Environment/Textures/Atmosphere/LUT/T_LUT_E3_Flat
  /Game/Environment/PostProcess/PP_Flat
  四个母材质 + Scalars 参数 FlatAmount（默认 0，=0 时数学上等价于改动前）
  每个母材质 / 每个既有 MI 的 _Flat 兄弟实例（FlatAmount=1）
  build/w0/phase1.json  转储
"""
import json
import os
import traceback

import unreal

OUT_DIR = r"E:/gameset/build/w0"
LUT_PNG = r"E:/gameset/ArtStaging/E3_LUT/T_LUT_E3_Flat_16.png"
LUT_PKG = "/Game/Environment/Textures/Atmosphere/LUT"
LUT_NAME = "T_LUT_E3_Flat"
PP_PKG = "/Game/Environment/PostProcess"
PP_NAME = "PP_Flat"

MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary

HLSL = r"""float3 c = SceneColor;
float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
c = lerp(luma.xxx, c, Sat);
c = (c - 0.5) * Contrast + 0.5;
c = floor(max(c, 0.0) * Steps + 0.5) / Steps;
c = max(c, 0.0);
return lerp(SceneColor, c, Amount);
"""

report = {"ok": True, "steps": [], "dump": {}, "masters": {}, "instances": []}
UNREAL_LOG = unreal.log


def log(msg):
    report["steps"].append(str(msg))
    UNREAL_LOG("[W0] " + str(msg))


def ensure_dir(path):
    if not os.path.isdir(path):
        os.makedirs(path)


# ============================================================ 1. LUT 导入
def import_lut():
    full = LUT_PKG + "/" + LUT_NAME
    if EAL.does_asset_exist(full):
        log("LUT exists -> re-import in place")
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
        "lod_group": unreal.TextureGroup.TEXTUREGROUP_COLORLOOKUP,
        "filter": unreal.TextureFilter.TF_BILINEAR,
        "address_x": unreal.TextureAddress.TA_CLAMP,
        "address_y": unreal.TextureAddress.TA_CLAMP,
        "never_stream": True,
    }
    for k, v in want.items():
        try:
            tex.set_editor_property(k, v)
        except Exception as exc:
            log("LUT set %s failed: %s" % (k, exc))
    try:
        tex.set_editor_property("compression_settings",
                                unreal.TextureCompressionSettings.TC_DEFAULT)
    except Exception:
        pass
    EAL.save_loaded_asset(tex, False)
    readback = {}
    for k in want.keys():
        try:
            readback[k] = str(tex.get_editor_property(k))
        except Exception:
            readback[k] = "?"
    log("LUT imported %s size=%s readback=%s" %
        (full, str(tex.get_editor_property("blueprint_get_size_x")) if False else "?", readback))
    report["lut"] = readback
    return full


# ============================================================ 2. PP_Flat
def make_scalar(mat, name, default, x, y):
    e = MEL.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, x, y)
    e.set_editor_property("parameter_name", name)
    e.set_editor_property("default_value", float(default))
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
        log("PP_Flat blendable_location=BL_SCENE_COLOR_AFTER_TONEMAPPING")
    except Exception as exc:
        log("blendable_location failed (default is AfterTonemapping): %s" % exc)
    for prop in ("blendable_output_alpha", "b_enable_alpha_output"):
        try:
            mat.set_editor_property(prop, False)
            log("PP_Flat %s=False" % prop)
        except Exception:
            pass

    scene = MEL.create_material_expression(mat, unreal.MaterialExpressionSceneTexture, -1000, -100)
    try:
        scene.set_editor_property("scene_texture_id",
                                  unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
        log("PP_Flat SceneTextureId=PostProcessInput0")
    except Exception as exc:
        log("scene_texture_id failed: %s" % exc)

    p_amount = make_scalar(mat, "EffectStrength", 0.0, -1000, 200)
    p_steps = make_scalar(mat, "Steps", 6.0, -1000, 330)
    p_sat = make_scalar(mat, "Sat", 0.82, -1000, 460)
    p_contrast = make_scalar(mat, "Contrast", 1.14, -1000, 590)

    custom = MEL.create_material_expression(mat, unreal.MaterialExpressionCustom, -500, 0)
    custom.set_editor_property("description", "FlatPosterize")
    custom.set_editor_property("code", HLSL)
    custom.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    names = ["SceneColor", "Amount", "Steps", "Sat", "Contrast"]
    cin = []
    for nm in names:
        ci = unreal.CustomInput()
        ci.set_editor_property("input_name", nm)
        cin.append(ci)
    custom.set_editor_property("inputs", cin)
    srcs = [scene, p_amount, p_steps, p_sat, p_contrast]
    for nm, src in zip(names, srcs):
        MEL.connect_material_expressions(src, "", custom, nm)
    MEL.connect_material_property(custom, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    MEL.recompile_material(mat)
    MEL.layout_material_expressions(mat)
    EAL.save_loaded_asset(mat, False)
    n = MEL.get_num_material_expressions(mat)
    log("PP_Flat created: expressions=%d" % n)
    report["pp_flat"] = full
    return full


# ================================================= 3. 母材质加 FlatAmount
def C3(x, y):
    pass


def add_flat_amount(mat):
    """在母材质最末端插入三条 Lerp(原值, 扁平值, FlatAmount)，只改属性入口。

    FlatAmount=0 时输出与改动前逐像素相同（这是「切回 realistic 精确还原」的数学保证）。
    """
    info = {}
    # --- 参数节点
    p = MEL.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, 300, 900)
    p.set_editor_property("parameter_name", "FlatAmount")
    p.set_editor_property("default_value", 0.0)
    p.set_editor_property("slider_min", 0.0)
    p.set_editor_property("slider_max", 1.0)
    info["param"] = "FlatAmount"

    def const(v, x, y):
        c = MEL.create_material_expression(mat, unreal.MaterialExpressionConstant, x, y)
        c.set_editor_property("r", float(v))
        return c

    def op(cls, x, y):
        return MEL.create_material_expression(mat, cls, x, y)

    def link(a, b, pin, a_out=""):
        MEL.connect_material_expressions(a, a_out, b, pin)

    steps6 = const(6.0, 300, 1050)

    # --- BaseColor: posterize 成 6 档色块，按 FlatAmount 混回
    try:
        base = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_BASE_COLOR)
        if base is not None:
            mul = op(unreal.MaterialExpressionMultiply, 520, 900)
            link(base, mul, "A")
            link(steps6, mul, "B")
            add = op(unreal.MaterialExpressionAdd, 660, 900)
            link(mul, add, "A")
            link(const(0.5, 660, 1010), add, "B")
            flr = op(unreal.MaterialExpressionFloor, 800, 900)
            link(add, flr, "")
            div = op(unreal.MaterialExpressionDivide, 940, 900)
            link(flr, div, "A")
            link(steps6, div, "B")
            lerp = op(unreal.MaterialExpressionLinearInterpolate, 1120, 900)
            link(base, lerp, "A")
            link(div, lerp, "B")
            link(p, lerp, "Alpha")
            MEL.connect_material_property(lerp, "", unreal.MaterialProperty.MP_BASE_COLOR)
            info["basecolor"] = "posterize6+lerp"
    except Exception as exc:
        info["basecolor"] = "FAILED %s" % exc

    # --- Roughness: +0.15 后 clamp，按 FlatAmount 混回
    try:
        rough = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_ROUGHNESS)
        if rough is not None:
            add2 = op(unreal.MaterialExpressionAdd, 520, 1120)
            link(rough, add2, "A")
            link(const(0.15, 520, 1230), add2, "B")
            cl = op(unreal.MaterialExpressionClamp, 660, 1120)
            link(add2, cl, "Input")
            lerp2 = op(unreal.MaterialExpressionLinearInterpolate, 820, 1120)
            link(rough, lerp2, "A")
            link(cl, lerp2, "B")
            link(p, lerp2, "Alpha")
            MEL.connect_material_property(lerp2, "", unreal.MaterialProperty.MP_ROUGHNESS)
            info["roughness"] = "+0.15 clamp + lerp"
    except Exception as exc:
        info["roughness"] = "FAILED %s" % exc

    # --- Normal: 朝 (0,0,1) 收，按 FlatAmount 混回（FlatAmount=1 即"断细节法线"）
    try:
        nrm = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_NORMAL)
        if nrm is not None:
            up = op(unreal.MaterialExpressionConstant3Vector, 520, 1340)
            up.set_editor_property("constant", unreal.LinearColor(0.0, 0.0, 1.0, 1.0))
            lerp3 = op(unreal.MaterialExpressionLinearInterpolate, 680, 1340)
            link(nrm, lerp3, "A")
            link(up, lerp3, "B")
            link(p, lerp3, "Alpha")
            MEL.connect_material_property(lerp3, "", unreal.MaterialProperty.MP_NORMAL)
            info["normal"] = "lerp->(0,0,1)"
    except Exception as exc:
        info["normal"] = "FAILED %s" % exc

    MEL.recompile_material(mat)
    MEL.layout_material_expressions(mat)
    EAL.save_loaded_asset(mat, False)
    return info


# ================================================= 4. _Flat 实例
def root_material(mi):
    cur = mi
    for _ in range(8):
        if isinstance(cur, unreal.Material):
            return cur
        try:
            cur = cur.get_editor_property("parent")
        except Exception:
            return None
        if cur is None:
            return None
    return None


def make_instance(parent, pkg, name):
    full = pkg + "/" + name
    if EAL.does_asset_exist(full):
        EAL.delete_asset(full)
    factory = unreal.MaterialInstanceConstantFactoryNew()
    try:
        factory.set_editor_property("initial_parent", parent)
    except Exception as exc:
        log("initial_parent failed: %s" % exc)
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    inst = tools.create_asset(name, pkg, unreal.MaterialInstanceConstant, factory)
    if inst is None:
        return None
    try:
        if inst.get_editor_property("parent") is None:
            inst.set_editor_property("parent", parent)
    except Exception:
        pass
    try:
        MEL.set_material_instance_scalar_parameter_value(inst, "FlatAmount", 1.0)
    except Exception as exc:
        log("set FlatAmount on %s failed: %s" % (full, exc))
    try:
        MEL.update_material_instance(inst)
    except Exception:
        pass
    EAL.save_loaded_asset(inst, False)
    return full


MASTERS = [
    "/Game/Environment/Materials/M_GroundTerrain_S50",
    "/Game/Environment/Materials/M_VegCard_Master",
    "/Game/Environment/Water/M_Water_Ocean",
    "/Game/Environment/Props/M_Prop_Master",
]

# 教程 Part 4 指定的四个实例名（放在各自母材质旁边）
NAMED_FLAT = {
    "/Game/Environment/Materials/M_GroundTerrain_S50":
        ("/Game/Environment/Materials/Instances", "MI_GroundTerrain_Flat"),
    "/Game/Environment/Materials/M_VegCard_Master":
        ("/Game/Environment/Materials/Instances", "MI_VegCard_Flat"),
    "/Game/Environment/Water/M_Water_Ocean":
        ("/Game/Environment/Water", "MI_Water_Flat"),
    "/Game/Environment/Props/M_Prop_Master":
        ("/Game/Environment/Props", "MI_Prop_Flat"),
}


def main():
    ensure_dir(OUT_DIR)
    log("=== W0 flat assets start ===")
    try:
        import_lut()
    except Exception:
        report["ok"] = False
        log("LUT phase crashed: " + traceback.format_exc())
    try:
        build_pp_flat()
    except Exception:
        report["ok"] = False
        log("PP_Flat phase crashed: " + traceback.format_exc())

    # 母材质
    loaded = {}
    for m in MASTERS:
        try:
            mat = EAL.load_asset(m)
            if mat is None:
                log("missing master %s" % m)
                continue
            loaded[m] = mat
            report["masters"][m] = add_flat_amount(mat)
            log("master %s -> %s" % (m, report["masters"][m]))
        except Exception:
            report["ok"] = False
            log("master %s crashed: %s" % (m, traceback.format_exc()))

    # 四张教程命名的实例
    for m, (pkg, name) in NAMED_FLAT.items():
        if m in loaded:
            try:
                full = make_instance(loaded[m], pkg, name)
                log("named flat instance %s" % full)
                report["instances"].append(full)
            except Exception:
                report["ok"] = False
                log("named instance %s crashed: %s" % (name, traceback.format_exc()))

    # 既有 MI 的 _Flat 兄弟（保留各自贴图/染色，只把 FlatAmount 打成 1）
    try:
        ar = unreal.AssetRegistryHelpers.get_asset_registry()
        filt = unreal.ARFilter(package_paths=["/Game/Environment"],
                               recursive_paths=True,
                               class_names=["MaterialInstanceConstant"])
        assets = ar.get_assets(filt)
        for a in assets:
            pkg = str(a.package_name)
            if pkg.endswith("_Flat"):
                continue
            try:
                mi = EAL.load_asset(pkg)
                if mi is None:
                    continue
                rm = root_material(mi)
                if rm is None:
                    continue
                rm_path = str(rm.get_path_name()).split(".")[0]
                if rm_path not in MASTERS:
                    continue
                name = pkg.split("/")[-1]
                # 已经是本次生成的 MI_*_Flat 就跳过
                if name in [n for (_, n) in NAMED_FLAT.values()]:
                    continue
                par_pkg = "/".join(pkg.split("/")[:-1])
                full = make_instance(mi, par_pkg, name + "_Flat")
                if full:
                    report["instances"].append(full)
                    log("sibling flat instance %s" % full)
            except Exception as exc:
                log("sibling for %s failed: %s" % (pkg, exc))
    except Exception:
        report["ok"] = False
        log("sibling scan crashed: " + traceback.format_exc())

    try:
        EAL.save_directory("/Game/Environment/PostProcess", True, True)
    except Exception:
        pass

    with open(os.path.join(OUT_DIR, "phase1.json"), "w") as fh:
        json.dump(report, fh, indent=1, ensure_ascii=False)
    log("=== W0 flat assets done ok=%s instances=%d ===" %
        (report["ok"], len(report["instances"])))


main()
