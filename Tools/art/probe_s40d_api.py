# -*- coding: utf-8 -*-
"""S40d 探针 3：找 Interchange 的目标目录入口 + 摸清 gantry 拆件后各件是否已带到位姿。

要回答：
  1) InterchangeManager / InterchangeEditorScriptLibrary / AssetImportTask 各有哪些方法属性
     —— ImportAssetParameters 没有 destination_path，需要别的入口指定 /Game 目录。
  2) 用普通 AssetImportTask 导入 gantry 后，724 个 StaticMesh 的包围盒并集是否等于整架塔架
     的尺寸（2033×1816×1401 cm）。若相等说明各件顶点已含世界位姿，可以离线合并。
"""
import json
import os

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))
DEST = "/Game/S40d/_probe3/gantry"
MANIFEST = os.path.join(PROJ, "build", "s40d", "probe3.json")

eal = unreal.EditorAssetLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()
REPORT = {}


def log(msg):
    unreal.log("S40D_PROBE3 %s" % msg)


def members(obj):
    return sorted(x for x in dir(obj) if not x.startswith("_"))


def dump_api():
    for label, obj in (
        ("InterchangeManager", unreal.InterchangeManager),
        ("InterchangeEditorScriptLibrary", unreal.InterchangeEditorScriptLibrary),
        ("InterchangePipelineMeshesUtilities", unreal.InterchangePipelineMeshesUtilities),
        ("AssetImportTask", unreal.AssetImportTask()),
        ("GLTFExporter", getattr(unreal, "GLTFExporter", None)),
    ):
        if obj is None:
            REPORT[label] = None
            continue
        try:
            ms = members(obj)
        except Exception as exc:  # noqa: BLE001
            REPORT[label] = "ERR %s" % exc
            continue
        REPORT[label] = ms
        log("%s: %s" % (label, ms))


def union_bbox():
    lo = [1e18] * 3
    hi = [-1e18] * 3
    count = 0
    tris = 0
    for path in eal.list_assets(DEST, recursive=True, include_folder=False):
        mesh = eal.load_asset(path)
        if not isinstance(mesh, unreal.StaticMesh):
            continue
        box = mesh.get_bounding_box()
        lo[0] = min(lo[0], box.min.x)
        lo[1] = min(lo[1], box.min.y)
        lo[2] = min(lo[2], box.min.z)
        hi[0] = max(hi[0], box.max.x)
        hi[1] = max(hi[1], box.max.y)
        hi[2] = max(hi[2], box.max.z)
        count += 1
        tris += int(mesh.get_num_triangles(0))
    return {"count": count, "tris": tris,
            "size_cm": [round(hi[i] - lo[i], 1) for i in range(3)],
            "lo": [round(v, 1) for v in lo], "hi": [round(v, 1) for v in hi]}


def import_gantry():
    task = unreal.AssetImportTask()
    task.filename = r"E:\ResourceLibrary\machines\nasa\gantry.glb"
    task.destination_path = DEST
    task.destination_name = "gantry"
    task.automated = True
    task.replace_existing = True
    task.save = True
    tools.import_asset_tasks([task])
    log("gantry import done: %s" % [e for e in task.get_editor_property("imported_object_paths")])


def main():
    dump_api()
    eal.make_directory(DEST)
    try:
        import_gantry()
        REPORT["gantry_union"] = union_bbox()
        log("gantry union: %s" % REPORT["gantry_union"])
    except Exception as exc:  # noqa: BLE001
        REPORT["gantry_union"] = "ERR %s" % exc
        log("gantry import failed: %s" % exc)
    with open(MANIFEST, "w", encoding="utf-8") as f:
        json.dump(REPORT, f, indent=2, ensure_ascii=False)
    log("WROTE %s" % MANIFEST)


main()
