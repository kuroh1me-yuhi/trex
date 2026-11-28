# -*- coding: utf-8 -*-
"""W0 Flat · 阶段 2：修 4 个母材质的 Clamp 断链 + 补导入 LUT + 校验 _Flat 实例。

Clamp 在 UE 5.8 里 connect_material_expressions 的输入 pin 名对不上（"Missing Clamp input"），
而 Roughness 本身在着色器里就会被 saturate —— 所以直接删掉 Clamp，把 Add 接到 Lerp.B。

运行：
  "D:\\ue\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "E:\\gameset\\World.uproject" ^
      -ExecCmds="py exec(open(r'E:/gameset/Tools/art/w0_flat_fix.py').read()); quit" ^
      -unattended -nosplash -nosound
"""
import json
import os
import traceback

import unreal

OUT_DIR = r"E:/gameset/build/w0"
LUT_PNG = r"E:/gameset/ArtStaging/E3_LUT/T_LUT_E3_Flat_16.png"
LUT_PKG = "/Game/Environment/Textures/Atmosphere/LUT"
LUT_NAME = "T_LUT_E3_Flat"

MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary

report = {"ok": True, "steps": [], "fixes": {}, "instances": []}


def log(msg):
    report["steps"].append(str(msg))
    unreal.log("[W0.2] " + str(msg))


def pick_enum(enum_cls, *needles):
    """不硬编码枚举名：按关键字在运行时枚举里找。"""
    for name in dir(enum_cls):
        if not name.isupper():
            continue
        up = name.upper()
        if all(n.upper() in up for n in needles):
            return getattr(enum_cls, name)
    return None


# ------------------------------------------------------------- LUT 补导入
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
        return

    group = pick_enum(unreal.TextureGroup, "COLORLOOKUP")
    if group is None:
        group = pick_enum(unreal.TextureGroup, "COLOR", "LOOKUP")
    log("TextureGroup candidate: %s" % group)
    want = [("srgb", False)]
    if group is not None:
        want.append(("lod_group", group))
    if hasattr(unreal.TextureMipGenSettings, "TMGS_NO_MIPMAPS"):
        want.append(("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS))
    want += [
        ("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT),
        ("filter", unreal.TextureFilter.TF_BILINEAR),
        ("address_x", unreal.TextureAddress.TA_CLAMP),
        ("address_y", unreal.TextureAddress.TA_CLAMP),
        ("never_stream", True),
    ]
    for k, v in want:
        try:
            tex.set_editor_property(k, v)
        except Exception as exc:
            log("LUT set %s failed: %s" % (k, exc))
    EAL.save_loaded_asset(tex, False)
    rb = {}
    for k, _ in want:
        try:
            rb[k] = str(tex.get_editor_property(k))
        except Exception:
            rb[k] = "?"
    rb["size"] = "%dx%d" % (tex.get_editor_property("blueprint_get_size_x") if False else 0,
                            tex.get_editor_property("blueprint_get_size_y") if False else 0)
    log("LUT imported readback=%s" % rb)
    report["lut"] = rb


# ------------------------------------------------- 母材质 Clamp 断链修复
def inputs_of(mat, expr):
    """{输入 pin 名: [源表达式 index]}；失败返回 None。"""
    try:
        out = {}
        for item in MEL.get_inputs_for_material_expression(mat, expr):
            name = item.get_editor_property("input_name")
            out[str(name)] = [e.get_editor_property("index")
                              for e in item.get_editor_property("expressions")]
        return out
    except Exception as exc:
        return None


def all_exprs(mat):
    n = MEL.get_num_material_expressions(mat)
    out = []
    for i in range(n):
        e = MEL.get_material_expression(mat, i)
        if e is not None:
            out.append(e)
    return out


def prop_input(mat, prop):
    try:
        return MEL.get_material_property_input_node(mat, prop)
    except Exception:
        return None


def fix_master(path):
    mat = EAL.load_asset(path)
    if mat is None:
        return {"error": "missing"}
    info = {"clamp_deleted": 0, "relinked": 0, "inputs_probe": None}
    exprs = all_exprs(mat)

    # 找到 FlatAmount 参数节点
    param = None
    for e in exprs:
        if e.__class__.__name__ == "MaterialExpressionScalarParameter":
            try:
                if e.get_editor_property("parameter_name") == "FlatAmount":
                    param = e
                    break
            except Exception:
                pass
    if param is None:
        return {"error": "no FlatAmount param"}

    # Alpha 接到 param 的 Lerp = 我们插入的三条；其中 B 是 Clamp 的那条是 roughness
    clamps = [e for e in exprs if e.__class__.__name__ == "MaterialExpressionClamp"]
    info["clamps"] = len(clamps)
    if not clamps:
        info["note"] = "no clamp"
    else:
        # 探测 Clamp 的输入 pin 名，用于诊断
        info["inputs_probe"] = inputs_of(mat, clamps[0])

    for clamp in clamps:
        src = None
        got = inputs_of(mat, clamp)
        if got:
            for name, idxs in got.items():
                if idxs:
                    src_idx = idxs[0]
                    src = src_idx
                    break
        if src is None:
            # 兜底：找「有一个 0.15 常量输入」的 Add
            for e in exprs:
                if e.__class__.__name__ != "MaterialExpressionAdd":
                    continue
                ok_const = False
                got2 = inputs_of(mat, e)
                if got2:
                    for name, idxs in got2.items():
                        for i2 in idxs:
                            c = MEL.get_material_expression(mat, i2)
                            if c is not None and c.__class__.__name__ == "MaterialExpressionConstant":
                                try:
                                    if abs(float(c.get_editor_property("r")) - 0.15) < 1e-4:
                                        ok_const = True
                                except Exception:
                                    pass
                if ok_const:
                    for name, idxs in (inputs_of(mat, e) or {}).items():
                        for i2 in idxs:
                            c = MEL.get_material_expression(mat, i2)
                            if c is not None and c.__class__.__name__ != "MaterialExpressionConstant":
                                src = i2
                                break
                        if src is not None:
                            break
                if src is not None:
                    break

        # 找 Lerp 中 B 接了这个 Clamp 的那一条
        target_lerp = None
        for e in exprs:
            if e.__class__.__name__ != "MaterialExpressionLinearInterpolate":
                continue
            got3 = inputs_of(mat, e)
            if not got3:
                continue
            for name, idxs in got3.items():
                if clamp.get_editor_property("index") in idxs and name in ("B", "Y"):
                    target_lerp = e
                    break
            if target_lerp is not None:
                break

        if target_lerp is None or src is None:
            info["clamp_deleted"] = "unresolved (lerp=%s src=%s)" % (
                target_lerp is not None, src is not None)
            continue

        src_expr = MEL.get_material_expression(mat, src)
        pin = "B"
        try:
            ok = MEL.connect_material_expressions(src_expr, "", target_lerp, pin)
            info["relinked"] += 1 if ok else 0
            log("%s: %s -> Lerp.B ok=%s" % (path.split("/")[-1],
                                            src_expr.__class__.__name__, ok))
        except Exception as exc:
            log("%s: reconnect failed %s" % (path, exc))
        try:
            MEL.delete_material_expression(mat, clamp)
            info["clamp_deleted"] += 1
        except Exception as exc:
            log("%s: delete clamp failed %s" % (path, exc))

    MEL.recompile_material(mat)
    EAL.save_loaded_asset(mat, False)
    return info


MASTERS = [
    "/Game/Environment/Materials/M_GroundTerrain_S50",
    "/Game/Environment/Materials/M_VegCard_Master",
    "/Game/Environment/Water/M_Water_Ocean",
    "/Game/Environment/Props/M_Prop_Master",
]


# ------------------------------------------------- 校验 _Flat 实例
def verify_instances():
    out = []
    for path in report.get("created", []):
        pass
    ar = unreal.AssetRegistryHelpers.get_asset_registry()
    filt = unreal.ARFilter(package_paths=["/Game/Environment"], recursive_paths=True,
                           class_names=["MaterialInstanceConstant"])
    fixed = 0
    bad = []
    for a in ar.get_assets(filt):
        pkg = str(a.package_name)
        if not pkg.endswith("_Flat"):
            continue
        mi = EAL.load_asset(pkg)
        if mi is None:
            continue
        parent = None
        try:
            parent = mi.get_editor_property("parent")
        except Exception:
            pass
        val = None
        try:
            val = MEL.get_material_instance_scalar_parameter_value(mi, "FlatAmount")
            val = val if val is not None else None
        except Exception:
            val = None
        if parent is None or val is None or abs(float(val.default_value) - 1.0) > 1e-4:
            # 就地修：补父级 / 补参数
            try:
                if parent is None:
                    guess = pkg.replace("_Flat", "")
                    src = EAL.load_asset(guess)
                    if src is not None:
                        mi.set_editor_property("parent", src)
                        parent = src
                MEL.set_material_instance_scalar_parameter_value(mi, "FlatAmount", 1.0)
                MEL.update_material_instance(mi)
                EAL.save_loaded_asset(mi, False)
                fixed += 1
            except Exception as exc:
                bad.append("%s: %s" % (pkg, exc))
        if len(out) < 6:
            out.append({"asset": pkg,
                        "parent": str(parent.get_path_name()) if parent else None,
                        "flat_amount": float(val.default_value) if val else None})
    return {"fixed": fixed, "bad": bad[:10], "sample": out}


def main():
    if not os.path.isdir(OUT_DIR):
        os.makedirs(OUT_DIR)
    log("=== phase2 start ===")
    try:
        import_lut()
    except Exception:
        report["ok"] = False
        log("LUT crashed: " + traceback.format_exc())
    for m in MASTERS:
        try:
            report["fixes"][m] = fix_master(m)
            log("fix %s -> %s" % (m, report["fixes"][m]))
        except Exception:
            report["ok"] = False
            log("fix %s crashed: %s" % (m, traceback.format_exc()))
    try:
        report["verify"] = verify_instances()
        log("verify -> fixed=%d bad=%d" % (report["verify"]["fixed"],
                                           len(report["verify"]["bad"])))
    except Exception:
        report["ok"] = False
        log("verify crashed: " + traceback.format_exc())
    with open(os.path.join(OUT_DIR, "phase2.json"), "w") as fh:
        json.dump(report, fh, indent=1, ensure_ascii=False)
    log("=== phase2 done ok=%s ===" % report["ok"])


main()
