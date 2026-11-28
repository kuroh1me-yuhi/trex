# -*- coding: utf-8 -*-
"""S40d 探针 4：把 /Game/S40d/_probe3/gantry 里 724 个已烘焙位姿的 StaticMesh
合并成 1 个 StaticMesh 资产（GeometryScript），并报告可用 API。

探针 3 已证明：724 件包围盒并集 = 2033.4×1401.1×1816.1 cm，与整架塔架一致，
说明每件顶点已是场景空间，直接 append 即可。
"""
import json
import os

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))
SRC = "/Game/S40d/_probe3/gantry"
DST_DIR = "/Game/Art/Intro/Rocket/Gantry"
DST_NAME = "SM_S40D_Gantry"
MANIFEST = os.path.join(PROJ, "build", "s40d", "probe4.json")

eal = unreal.EditorAssetLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()
REPORT = {}


def log(msg):
    unreal.log("S40D_PROBE4 %s" % msg)


def names(pred):
    return sorted(n for n in dir(unreal) if pred(n))


def dump_api():
    REPORT["exporters"] = names(lambda n: "Export" in n)
    REPORT["geometry"] = names(lambda n: "GeometryScript" in n)
    REPORT["dynamic"] = names(lambda n: "DynamicMesh" in n and "Library" not in n)
    REPORT["subsystems"] = names(lambda n: "Subsystem" in n)
    for key, val in REPORT.items():
        log("%s(%d): %s" % (key, len(val), val[:80]))


def collect_assets():
    out = []
    for path in eal.list_assets(SRC, recursive=True, include_folder=False):
        asset = eal.load_asset(path)
        if isinstance(asset, unreal.StaticMesh):
            out.append(asset)
    return out


def append_all(meshes):
    accum = unreal.DynamicMesh()
    geo = unreal.GeometryScriptLibrary_StaticMeshFunctions
    edit = unreal.GeometryScriptLibrary_MeshBasicEditFunctions
    copy_opts = unreal.GeometryScriptCopyMeshFromAssetOptions()
    edit_opts = unreal.GeometryScriptMeshEditOptions()
    appended = 0
    for mesh in meshes:
        part = unreal.DynamicMesh()
        try:
            ok, _ = geo.copy_mesh_from_static_mesh(mesh, part, copy_opts)
        except Exception as exc:  # noqa: BLE001
            log("copy failed on %s: %s" % (mesh.get_name(), exc))
            continue
        if not ok:
            continue
        try:
            edit.append_mesh(accum, part, False, edit_opts)
        except TypeError:
            edit.append_mesh(accum, part, False)
        appended += 1
    return accum, appended


def main():
    dump_api()
    meshes = collect_assets()
    log("source meshes=%d" % len(meshes))
    if not meshes:
        REPORT["error"] = "no source meshes"
    else:
        try:
            accum, appended = append_all(meshes)
            REPORT["appended"] = appended
            log("appended %d" % appended)
            eal.make_directory(DST_DIR)
            asset_path = "%s/%s" % (DST_DIR, DST_NAME)
            target = eal.load_asset(asset_path)
            if target is None:
                target = tools.create_asset(DST_NAME, DST_DIR, unreal.StaticMesh,
                                            unreal.StaticMeshFactory())
            conv = unreal.GeometryScriptCopyMeshToAssetOptions()
            geo = unreal.GeometryScriptLibrary_StaticMeshFunctions
            try:
                geo.copy_mesh_to_static_mesh(accum, target, conv)
            except TypeError:
                geo.copy_mesh_to_static_mesh(accum, target, conv, None)
            box = target.get_bounding_box()
            REPORT["result"] = {
                "path": target.get_path_name(),
                "tris": int(target.get_num_triangles(0)),
                "verts": int(target.get_num_vertices(0)),
                "size_cm": [round(box.max.x - box.min.x, 1),
                            round(box.max.y - box.min.y, 1),
                            round(box.max.z - box.min.z, 1)],
            }
            log("merged: %s" % REPORT["result"])
            eal.save_asset(target.get_path_name(), only_if_is_dirty=False)
        except Exception as exc:  # noqa: BLE001
            REPORT["merge_error"] = "%s: %s" % (type(exc).__name__, exc)
            log("merge failed: %s" % REPORT["merge_error"])
    with open(MANIFEST, "w", encoding="utf-8") as f:
        json.dump(REPORT, f, indent=2, ensure_ascii=False)
    log("WROTE %s" % MANIFEST)


main()
