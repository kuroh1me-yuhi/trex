# -*- coding: utf-8 -*-
"""W0 Flat · 阶段 3：修 4 个母材质的 Clamp 断链 + 校验 _Flat 实例。

UE 5.8 的 MaterialEditingLibrary 没有 get_material_expression()，改从
UMaterial.Expressions 属性读节点；连线走 FExpressionInput.expression 读、connect 写。

Clamp 的输入 pin 名在 connect_material_expressions 里对不上（"Missing Clamp input"），
而 Roughness 在着色器里本来就会被 saturate —— 直接把 Add 接到 Lerp.B 并删掉 Clamp。
"""
import json
import os
import traceback

import unreal

OUT_DIR = r"E:/gameset/build/w0"
MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary

report = {"ok": True, "steps": [], "fixes": {}, "verify": {}}


def log(msg):
    report["steps"].append(str(msg))
    unreal.log("[W0.3] " + str(msg))


def exprs_of(mat):
    try:
        return [e for e in mat.get_editor_property("expressions") if e is not None]
    except Exception:
        return []


def src_of(expr, prop):
    """FExpressionInput 属性里的源表达式（没接返回 None）。"""
    try:
        inp = expr.get_editor_property(prop)
        return inp.get_editor_property("expression")
    except Exception:
        return None


def fix_master(path):
    mat = EAL.load_asset(path)
    if mat is None:
        return {"error": "missing"}
    info = {"clamps": 0, "relinked": 0, "deleted": 0}
    exprs = exprs_of(mat)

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
        return {"error": "no FlatAmount param", "expressions": len(exprs)}

    clamps = [e for e in exprs if e.__class__.__name__ == "MaterialExpressionClamp"]
    info["clamps"] = len(clamps)
    for clamp in clamps:
        src = src_of(clamp, "input")
        # 找 B 接了这个 Clamp 的 Lerp
        lerp = None
        for e in exprs:
            if e.__class__.__name__ != "MaterialExpressionLinearInterpolate":
                continue
            if src_of(e, "b") == clamp:
                lerp = e
                break
        if lerp is None:
            info["relinked"] = "no lerp for clamp"
            continue
        if src is None:
            info["relinked"] = "clamp has no input"
            continue
        try:
            ok = MEL.connect_material_expressions(src, "", lerp, "B")
            info["relinked"] += 1 if ok else 0
            log("%s: %s -> Lerp.B ok=%s" % (path.split("/")[-1],
                                            src.__class__.__name__, ok))
        except Exception as exc:
            log("%s: reconnect failed %s" % (path, exc))
        try:
            MEL.delete_material_expression(mat, clamp)
            info["deleted"] += 1
        except Exception as exc:
            log("%s: delete clamp skipped (%s)" % (path, exc))

    MEL.recompile_material(mat)
    EAL.save_loaded_asset(mat, False)
    info["expressions_after"] = len(exprs_of(mat))
    return info


def verify_instances():
    ar = unreal.AssetRegistryHelpers.get_asset_registry()
    filt = unreal.ARFilter(package_paths=["/Game/Environment"], recursive_paths=True,
                           class_names=["MaterialInstanceConstant"])
    fixed = 0
    bad = []
    total = 0
    sample = []
    for a in ar.get_assets(filt):
        pkg = str(a.package_name)
        if not pkg.endswith("_Flat"):
            continue
        total += 1
        mi = EAL.load_asset(pkg)
        if mi is None:
            bad.append("%s: load failed" % pkg)
            continue
        parent = None
        try:
            parent = mi.get_editor_property("parent")
        except Exception:
            pass
        val = None
        try:
            val = MEL.get_material_instance_scalar_parameter_value(mi, "FlatAmount")
        except Exception:
            val = None
        need_fix = parent is None or val is None or abs(float(val) - 1.0) > 1e-4
        if need_fix:
            try:
                if parent is None:
                    src = EAL.load_asset(pkg.replace("_Flat", ""))
                    if src is not None:
                        mi.set_editor_property("parent", src)
                        parent = src
                MEL.set_material_instance_scalar_parameter_value(mi, "FlatAmount", 1.0)
                MEL.update_material_instance(mi)
                EAL.save_loaded_asset(mi, False)
                fixed += 1
                try:
                    val = MEL.get_material_instance_scalar_parameter_value(mi, "FlatAmount")
                except Exception:
                    pass
            except Exception as exc:
                bad.append("%s: %s" % (pkg, exc))
        if len(sample) < 8:
            sample.append({"asset": pkg,
                           "parent": str(parent.get_path_name()) if parent else None,
                           "flat_amount": float(val) if val is not None else None})
    return {"total": total, "fixed": fixed, "bad": bad[:10], "sample": sample}


MASTERS = [
    "/Game/Environment/Materials/M_GroundTerrain_S50",
    "/Game/Environment/Materials/M_VegCard_Master",
    "/Game/Environment/Water/M_Water_Ocean",
    "/Game/Environment/Props/M_Prop_Master",
]


def main():
    if not os.path.isdir(OUT_DIR):
        os.makedirs(OUT_DIR)
    log("=== phase3 start ===")
    for m in MASTERS:
        try:
            report["fixes"][m] = fix_master(m)
            log("fix %s -> %s" % (m, report["fixes"][m]))
        except Exception:
            report["ok"] = False
            log("fix %s crashed: %s" % (m, traceback.format_exc()))
    try:
        report["verify"] = verify_instances()
        log("verify -> total=%d fixed=%d bad=%d" % (report["verify"]["total"],
                                                    report["verify"]["fixed"],
                                                    len(report["verify"]["bad"])))
        for s in report["verify"]["sample"]:
            log("  %s" % s)
    except Exception:
        report["ok"] = False
        log("verify crashed: " + traceback.format_exc())
    with open(os.path.join(OUT_DIR, "phase3.json"), "w") as fh:
        json.dump(report, fh, indent=1, ensure_ascii=False)
    log("=== phase3 done ok=%s ===" % report["ok"])


main()
