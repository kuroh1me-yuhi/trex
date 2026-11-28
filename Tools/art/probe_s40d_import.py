# -*- coding: utf-8 -*-
"""S40d 导入探针：先搞清楚 glTF/OBJ 导入到 UE 后的真实形态。

要回答四个问题（决定后面 assets/map 脚本怎么写）：
  1. gantry.glb（724 mesh）导入后是 1 个 StaticMesh 还是 724 个？
  2. saturn_v.glb / mobile_launcher.glb 的包围盒单位（cm 还是 m）、三角面数。
  3. .obj（参数化建筑件）能否导入成 StaticMesh，单位与法线如何。
  4. 各件默认导入后有几个材质槽、Nanite 是否默认开。

产出：build/s40d/probe.json + stdout 摘要。跑完即可删 /Game/S40d/_probe。
"""
import json
import os

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))
SRC_MACH = r"E:\ResourceLibrary\machines\nasa"
SRC_OBJ = os.path.join(HERE, "sources", "s40d")
OUT_DIR = "/Game/S40d/_probe"
MANIFEST = os.path.join(PROJ, "build", "s40d", "probe.json")

tools = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary

REPORT = {}


def log(msg):
    unreal.log("S40D_PROBE %s" % msg)


def import_one(filename, dest, name):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", filename)
    task.set_editor_property("destination_path", dest)
    task.set_editor_property("destination_name", name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    tools.import_asset_tasks([task])
    return task


def describe(dest):
    rows = []
    for asset_path in sorted(eal.list_assets(dest, recursive=True, include_folder=False)):
        mesh = eal.load_asset(asset_path)
        if not isinstance(mesh, unreal.StaticMesh):
            continue
        box = mesh.get_bounding_box()
        nanite = None
        try:
            nanite = bool(mesh.get_editor_property("nanite_settings").get_editor_property("enabled"))
        except Exception:  # noqa: BLE001
            pass
        rows.append({
            "name": asset_path.rsplit("/", 1)[-1],
            "path": asset_path,
            "tris": int(mesh.get_num_triangles(0)),
            "slots": len(mesh.get_editor_property("static_materials")),
            "nanite": nanite,
            "size": [round(box.max.x - box.min.x, 2), round(box.max.y - box.min.y, 2),
                     round(box.max.z - box.min.z, 2)],
            "min": [round(box.min.x, 2), round(box.min.y, 2), round(box.min.z, 2)],
            "max": [round(box.max.x, 2), round(box.max.y, 2), round(box.max.z, 2)],
        })
    return rows


def main():
    eal.make_directory(OUT_DIR)
    jobs = [
        ("saturn_v", os.path.join(SRC_MACH, "saturn_v.glb")),
        ("gantry", os.path.join(SRC_MACH, "gantry.glb")),
        ("mobile_launcher", os.path.join(SRC_MACH, "mobile_launcher.glb")),
        ("petal", os.path.join(SRC_OBJ, "petal.obj")),
        ("hall_floor", os.path.join(SRC_OBJ, "hall_floor.obj")),
    ]
    for name, filename in jobs:
        if not os.path.isfile(filename):
            REPORT[name] = {"error": "missing %s" % filename}
            log("MISSING %s" % filename)
            continue
        dest = "%s/%s" % (OUT_DIR, name)
        try:
            import_one(filename, dest, name)
            rows = describe(dest)
            REPORT[name] = {"source": filename, "count": len(rows), "meshes": rows}
            log("%s: meshes=%d total_tris=%d" %
                (name, len(rows), sum(r["tris"] for r in rows)))
            for r in rows[:4]:
                log("  %s tris=%d slots=%d size=%s nanite=%s" %
                    (r["name"], r["tris"], r["slots"], r["size"], r["nanite"]))
        except Exception as exc:  # noqa: BLE001
            REPORT[name] = {"error": str(exc)}
            log("FAIL %s: %s" % (name, exc))

    if not os.path.isdir(os.path.dirname(MANIFEST)):
        os.makedirs(os.path.dirname(MANIFEST))
    with open(MANIFEST, "w", encoding="utf-8") as f:
        json.dump(REPORT, f, indent=2, ensure_ascii=False)
    log("WROTE %s" % MANIFEST)


main()
