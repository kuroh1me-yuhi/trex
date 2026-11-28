# -*- coding: utf-8 -*-
"""S40d 探针 2：用 InterchangeManager + CombineStaticMeshesBehavior=All 导入
Draco 压缩的 gantry.glb / mobile_launcher.glb，确认能合成少量 StaticMesh。

背景（探针 1 实测）：
  * gantry.glb / mobile_launcher.glb 用 KHR_draco_mesh_compression（required），
    纯 Python 解不了；UE 的 Interchange 能解。
  * 默认导入把 gantry 拆成 724 个 StaticMesh 资产 → 724 draw call，不可接受。
  * InterchangeGenericMeshPipeline 有 CombineStaticMeshesBehavior{All,VisibleOnly,DoNotCombine}。
"""
import json
import os

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))
OUT_DIR = "/Game/S40d/_probe2"
MANIFEST = os.path.join(PROJ, "build", "s40d", "probe2.json")

eal = unreal.EditorAssetLibrary
REPORT = {"api": {}}


def log(msg):
    unreal.log("S40D_PROBE2 %s" % msg)


def dump_api():
    names = [n for n in dir(unreal) if "Interchange" in n or "ImportAsset" in n
             or "CombineStatic" in n]
    REPORT["api"]["unreal_names"] = sorted(names)
    log("api names: %s" % sorted(names))
    try:
        p = unreal.InterchangeGenericMeshPipeline()
        props = [x for x in dir(p) if not x.startswith("_")]
        REPORT["api"]["pipeline_props"] = props
        log("pipeline props: %s" % props)
    except Exception as exc:  # noqa: BLE001
        log("pipeline ctor failed: %s" % exc)
    try:
        params = unreal.ImportAssetParameters()
        REPORT["api"]["params_props"] = [x for x in dir(params) if not x.startswith("_")]
        log("ImportAssetParameters: %s" % REPORT["api"]["params_props"])
    except Exception as exc:  # noqa: BLE001
        log("ImportAssetParameters failed: %s" % exc)


def combine_all_pipeline():
    p = unreal.InterchangeGenericMeshPipeline()
    p.set_editor_property("combine_static_meshes_behavior",
                          unreal.InterchangeCombineStaticMeshesBehavior.ALL)
    # 关 Nanite（game/21：不新增 Nanite 资产）
    try:
        p.set_editor_property("build_nanite", False)
    except Exception as exc:  # noqa: BLE001
        log("build_nanite off skipped: %s" % exc)
    return p


def import_combined(filename, dest, name):
    mgr = unreal.InterchangeManager.get_interchange_manager_scripted()
    params = unreal.ImportAssetParameters()
    params.set_editor_property("is_automated", True)
    params.set_editor_property("destination_path", dest)
    params.set_editor_property("override_pipelines", [combine_all_pipeline()])
    try:
        params.set_editor_property("import_level", None)
    except Exception:  # noqa: BLE001
        pass
    src = unreal.InterchangeSourceData(filename)
    if mgr.import_asset(src, params):
        log("import_asset returned True for %s" % name)
    else:
        log("import_asset returned False for %s" % name)


def describe(dest):
    rows = []
    for asset_path in sorted(eal.list_assets(dest, recursive=True, include_folder=False)):
        mesh = eal.load_asset(asset_path)
        if not isinstance(mesh, unreal.StaticMesh):
            continue
        box = mesh.get_bounding_box()
        rows.append({"name": asset_path.rsplit("/", 1)[-1], "path": asset_path,
                     "tris": int(mesh.get_num_triangles(0)),
                     "slots": len(mesh.get_editor_property("static_materials")),
                     "size_cm": [round(box.max.x - box.min.x, 1),
                                 round(box.max.y - box.min.y, 1),
                                 round(box.max.z - box.min.z, 1)]})
    return rows


def main():
    dump_api()
    eal.make_directory(OUT_DIR)
    src = r"E:\ResourceLibrary\machines\nasa"
    for name in ("gantry", "mobile_launcher"):
        dest = "%s/%s" % (OUT_DIR, name)
        try:
            import_combined(os.path.join(src, name + ".glb"), dest, name)
            rows = describe(dest)
            REPORT[name] = {"count": len(rows), "meshes": rows}
            log("%s: meshes=%d tris=%d" % (name, len(rows), sum(r["tris"] for r in rows)))
            for r in rows[:5]:
                log("  %s tris=%d slots=%d size=%s" % (r["name"], r["tris"], r["slots"], r["size_cm"]))
        except Exception as exc:  # noqa: BLE001
            REPORT[name] = {"error": str(exc)}
            log("FAIL %s: %s" % (name, exc))
    with open(MANIFEST, "w", encoding="utf-8") as f:
        json.dump(REPORT, f, indent=2, ensure_ascii=False)
    log("WROTE %s" % MANIFEST)


main()
