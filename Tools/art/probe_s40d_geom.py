# -*- coding: utf-8 -*-
"""S40d 探针 5：列出 UE 5.8 GeometryScript 相关库的真实方法名（5.8 改过命名），
并检查 AssetTools / EditorAssetLibrary 里的导出入口。"""
import json
import os

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))
MANIFEST = os.path.join(PROJ, "build", "s40d", "probe5.json")
REPORT = {}


def log(msg):
    unreal.log("S40D_PROBE5 %s" % msg)


def methods(obj):
    return sorted(x for x in dir(obj) if not x.startswith("_"))


def main():
    report = {}
    for name in ("GeometryScript_AssetUtils", "GeometryScript_MeshEdits",
                 "GeometryScript_NewAssetUtils", "GeometryScript_MeshTransforms",
                 "GeometryScript_Primitives"):
        cls = getattr(unreal, name, None)
        report[name] = methods(cls) if cls is not None else None
        log("%s: %s" % (name, report[name]))
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    report["AssetTools"] = [m for m in methods(tools) if "export" in m.lower()]
    log("AssetTools export*: %s" % report["AssetTools"])
    eal = unreal.EditorAssetLibrary
    report["EditorAssetLibrary"] = [m for m in methods(eal) if "export" in m.lower()]
    log("EditorAssetLibrary export*: %s" % report["EditorAssetLibrary"])
    report["module_export"] = [n for n in dir(unreal) if "export" in n.lower()]
    log("module export*: %s" % report["module_export"])
    with open(MANIFEST, "w", encoding="utf-8") as handle:
        json.dump(report, handle, indent=2, ensure_ascii=False)
    log("WROTE %s" % MANIFEST)


main()
