# -*- coding: utf-8 -*-
"""S40d锛氭妸 gantry 鐨?724 浠跺凡鐑樼剻浣嶅Э StaticMesh 鍚堟垚鍗曚竴 StaticMesh锛圙eometryScript锛孶E 5.8 搴撳悕锛夈€?
UE 5.8 鐨勭湡瀹炲簱鍚嶏紙鎺㈤拡 5锛夛細
  unreal.GeometryScript_AssetUtils.copy_mesh_from_static_mesh
  unreal.GeometryScript_MeshEdits.append_mesh
  unreal.GeometryScript_NewAssetUtils.create_new_static_mesh_asset_from_mesh
  unreal.GeometryScript_MeshTransforms.transform_mesh
"""
import inspect
import json
import os

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))
SRC = "/Game/S40d/_probe3/gantry"
DST_DIR = "/Game/Art/Intro/Rocket/Gantry"
DST_NAME = "SM_S40D_Gantry"
MANIFEST = os.path.join(PROJ, "build", "s40d", "merge_gantry.json")

EXPECT_CM = (2033.4, 1401.1, 1816.1)
eal = unreal.EditorAssetLibrary
AU = unreal.GeometryScript_AssetUtils
ME = unreal.GeometryScript_MeshEdits
NA = unreal.GeometryScript_NewAssetUtils


def log(msg):
    unreal.log("S40D_GANTRY %s" % msg)


def signature(fn):
    try:
        return str(inspect.signature(fn))
    except (TypeError, ValueError):
        return "<no signature>"


def collect():
    out = []
    for path in eal.list_assets(SRC, recursive=True, include_folder=False):
        asset = eal.load_asset(path)
        if isinstance(asset, unreal.StaticMesh):
            out.append(asset)
    out.sort(key=lambda m: m.get_name())
    return out


def merge(meshes):
    report = {}
    log("copy_from sig: %s" % signature(AU.copy_mesh_from_static_mesh))
    log("append sig: %s" % signature(ME.append_mesh))
    log("create_new sig: %s" % signature(NA.create_new_static_mesh_asset_from_mesh))

    accum = unreal.DynamicMesh()
    copy_opts = unreal.GeometryScriptCopyMeshFromAssetOptions()
    edit_opts = unreal.GeometryScriptAppendMeshOptions()
    read_lod = unreal.GeometryScriptMeshReadLOD()
    copied = 0
    for index, mesh in enumerate(meshes):
        part = unreal.DynamicMesh()
        try:
            res = AU.copy_mesh_from_static_mesh(mesh, part, copy_opts, read_lod)
        except TypeError as exc:
            report["copy_error"] = str(exc)
            return None, report
        ok = res[1] if isinstance(res, tuple) and len(res) > 1 else True
        if not ok:
            continue
        try:
            ME.append_mesh(accum, part, unreal.Transform(), False, edit_opts)
        except TypeError:
            ME.append_mesh(accum, part, unreal.Transform())
        copied += 1
        if index % 100 == 0:
            log("copied %d" % copied)
    report["copied"] = copied
    log("copied %d/%d" % (copied, len(meshes)))

    asset_path = "%s/%s" % (DST_DIR, DST_NAME)
    eal.make_directory(DST_DIR)
    if eal.does_asset_exist(asset_path):
        eal.delete_asset(asset_path)
    create_opts = None
    try:
        create_opts = unreal.GeometryScriptCreateNewStaticMeshAssetOptions()
    except Exception as exc:  # noqa: BLE001
        log("create opts unavailable: %s" % exc)
    try:
        result = NA.create_new_static_mesh_asset_from_mesh(accum, asset_path, create_opts)
    except TypeError as exc:
        report["create_error"] = str(exc)
        log("create failed: %s" % exc)
        return None, report
    mesh_asset = result[0] if isinstance(result, tuple) else result
    report["created"] = mesh_asset.get_path_name() if mesh_asset else None
    return mesh_asset, report


def describe(mesh):
    box = mesh.get_bounding_box()
    info = {"path": mesh.get_path_name(),
            "tris": int(mesh.get_num_triangles(0)),
            "verts": int(mesh.get_num_vertices(0)),
            "slots": len(mesh.get_editor_property("static_materials")),
            "size_cm": [round(box.max.x - box.min.x, 1),
                        round(box.max.y - box.min.y, 1),
                        round(box.max.z - box.min.z, 1)]}
    return info


def main():
    report = {"expect_cm": list(EXPECT_CM)}
    meshes = collect()
    report["source_meshes"] = len(meshes)
    log("source meshes=%d" % len(meshes))
    if meshes:
        mesh_asset, merge_report = merge(meshes)
        report.update(merge_report)
        if mesh_asset is not None:
            try:
                mesh_asset.set_editor_property(
                    "nanite_settings", unreal.StaticMeshNaniteSettings(enabled=False))
            except Exception as exc:  # noqa: BLE001
                log("nanite off failed: %s" % exc)
            eal.save_asset(mesh_asset.get_path_name(), only_if_is_dirty=False)
            report["result"] = describe(mesh_asset)
            log("result: %s" % report["result"])
    with open(MANIFEST, "w", encoding="utf-8") as handle:
        json.dump(report, handle, indent=2, ensure_ascii=False)
    log("WROTE %s" % MANIFEST)


main()


