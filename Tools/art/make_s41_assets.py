# -*- coding: utf-8 -*-
"""S41 机器模型接入：真实资产导入 + M_HD_Surface 机器 MI + LOD。

素材（全部已下载，脚本不联网）：
  E:\\ResourceLibrary\\machines\\<key>\\<key>_2k.gltf   Poly Haven CC0（风管/发电机/显微镜/电杆/塑料管/厂房外墙）
  E:\\ResourceLibrary\\machines\\kenney_factory-kit_3.0\\GLB format\\conveyor*.glb  CC0 卡通传送带（任务书唯一允许卡通处）
  E:\\ResourceLibrary\\materials\\...  已在 S40c 导入为 /Game/S40c/Textures（复用，不重复导入）

产出：
  /Game/Art/Machines/S41/Materials/MI_S41_{Paint,Steel,Metal,Rust}   （M_HD_Surface 的三平面 MI）
  /Game/Art/Machines/S41/<key>/...                                 （每个 glTF 一件套，槽位换成机器 MI，Nanite 关）
  /Game/Art/Machines/S41/Kenney/<name>/...                          （传送带）
  build/s41/manifest.json                                           （逐件 LOD0/1/2 面数 + 包围盒 + 材质链校验）

与 S40c 的关键差别：S40c 走 `-run=pythonscript` commandlet，编辑器子系统拿不到，
LOD 全部失败。这里必须在**完整编辑器**里跑（UnrealEditor.exe -ExecutePythonScript），
LOD 才真正生成。

Run (editor closed / 或允许它另开一个编辑器):
  cmd /c build\\run-s41-assets.bat
"""

import json
import os
import traceback

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))
SRC_MACH = r"E:\ResourceLibrary\machines"
KENNEY = os.path.join(SRC_MACH, "kenney_factory-kit_3.0", "GLB format")
MANIFEST = os.path.join(PROJ, "build", "s41", "manifest.json")

TEX40 = "/Game/S40c/Textures"
DEST = "/Game/Art/Machines/S41"
MATD = DEST + "/Materials"
HD_PARENT = "/Game/Realistic/Materials/HD/M_HD_Surface"

tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.MaterialEditingLibrary
eal = unreal.EditorAssetLibrary

MAN = {"hd_parent": HD_PARENT, "materials": [], "assets": {}, "checks": []}


def log(msg):
    unreal.log("S41_ASSET %s" % msg)


def warn(msg):
    unreal.log_warning("S41_ASSET %s" % msg)


def save(asset):
    path = asset.get_path_name().split(".")[0]
    eal.save_asset(path, only_if_is_dirty=False)


def set_prop(obj, name, value):
    obj.set_editor_property(name, value)


# ---------------------------------------------------------------------------
# 机器材质：M_HD_Surface 三平面 MI（贴图全部复用 S40c 已导入的真实 CC0 PBR）
# ---------------------------------------------------------------------------
def build_mi(name, tex_paths, ruff_mul, metal_mul, uv_scale, tint):
    path = "%s/%s" % (MATD, name)
    if eal.does_asset_exist(path):
        eal.delete_asset(path)
    parent = eal.load_asset(HD_PARENT)
    if parent is None:
        raise RuntimeError("missing HD parent %s" % HD_PARENT)
    inst = tools.create_asset(name, MATD, unreal.MaterialInstanceConstant,
                              unreal.MaterialInstanceConstantFactoryNew())
    lib.set_material_instance_parent(inst, parent)
    for param, tex_path in tex_paths.items():
        tex = eal.load_asset(tex_path)
        if tex is None:
            raise RuntimeError("missing texture %s for %s" % (tex_path, name))
        lib.set_material_instance_texture_parameter_value(inst, unreal.Name(param), tex)
    lib.set_material_instance_scalar_parameter_value(inst, unreal.Name("RoughnessMul"), float(ruff_mul))
    lib.set_material_instance_scalar_parameter_value(inst, unreal.Name("MetallicMul"), float(metal_mul))
    lib.set_material_instance_scalar_parameter_value(inst, unreal.Name("UVScale"), float(uv_scale))
    lib.set_material_instance_vector_parameter_value(
        inst, unreal.Name("Tint"), unreal.LinearColor(tint[0], tint[1], tint[2], 1.0))
    save(inst)
    MAN["materials"].append(name)
    log("MATERIAL %s parent=M_HD_Surface uv=%.0f rough=%.2f metal=%.2f tint=%s"
        % (name, uv_scale, ruff_mul, metal_mul, tint))
    return inst


def build_materials():
    """四套按机器类型的 PBR：白漆机身 / 结构钢 / 管道罐体金属 / 锈蚀。"""
    return {
        "Paint": build_mi(
            "MI_S41_Paint",
            {"T_BaseColor": TEX40 + "/T_S40C_Paint_Color",
             "T_Normal": TEX40 + "/T_S40C_Paint_Normal",
             "T_ORM": TEX40 + "/T_S40C_PaintedMetal016_ORM"},
            0.80, 0.35, 120.0, (0.80, 0.83, 0.86)),
        "Steel": build_mi(
            "MI_S41_Steel",
            {"T_BaseColor": TEX40 + "/T_S40C_Dark_Color",
             "T_Normal": TEX40 + "/T_S40C_Dark_Normal",
             "T_ORM": TEX40 + "/T_S40C_Metal032_ORM"},
            0.85, 1.0, 130.0, (0.52, 0.55, 0.60)),
        "Metal": build_mi(
            "MI_S41_Metal",
            {"T_BaseColor": TEX40 + "/T_S40C_Metal041B_Color",
             "T_Normal": TEX40 + "/T_S40C_Metal041B_Normal",
             "T_ORM": TEX40 + "/T_S40C_Metal041B_ORM"},
            0.55, 1.0, 140.0, (0.66, 0.68, 0.70)),
        "Rust": build_mi(
            "MI_S41_Rust",
            {"T_BaseColor": TEX40 + "/T_S40C_Metal041B_Color",
             "T_Normal": TEX40 + "/T_S40C_Metal041B_Normal",
             "T_ORM": TEX40 + "/T_S40C_Metal041B_ORM"},
            0.95, 0.55, 110.0, (0.46, 0.29, 0.20)),
    }


# ---------------------------------------------------------------------------
# LOD（只有完整编辑器里才有 StaticMeshEditorSubsystem）
# ---------------------------------------------------------------------------
def add_lods(mesh, lods):
    """lods = [(percent, screen_size), ...] LOD1..N（LOD0 恒为 1.0）。"""
    try:
        sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
        if sub is None:
            return "no-subsystem"
        opts = unreal.StaticMeshReductionOptions()
        set_prop(opts, "auto_compute_lod_screen_size", False)
        settings = []
        first = unreal.StaticMeshReductionSettings()
        set_prop(first, "percent_triangles", 1.0)
        set_prop(first, "screen_size", 1.0)
        settings.append(first)
        for percent, screen in lods:
            s = unreal.StaticMeshReductionSettings()
            set_prop(s, "percent_triangles", float(percent))
            set_prop(s, "screen_size", float(screen))
            settings.append(s)
        set_prop(opts, "reduction_settings", settings)
        sub.set_lods_with_notification(mesh, opts, True)
        return "ok"
    except Exception as exc:  # noqa: BLE001
        return "fail:%s" % exc


def material_chain_has_hd(mat):
    """沿 Parent 上溯，确认这条 MI 链最终挂在 M_HD_Surface 上。"""
    cur = mat
    for _ in range(16):
        if cur is None:
            return False
        path = cur.get_path_name().split(".")[0]
        if path.endswith("/M_HD_Surface"):
            return True
        try:
            cur = cur.get_editor_property("parent")
        except Exception:  # noqa: BLE001
            return False
    return False


def process_meshes(dest, mi, lod_min_tris=1200):
    entries = []
    for asset_path in sorted(eal.list_assets(dest, recursive=True, include_folder=False)):
        mesh = eal.load_asset(asset_path)
        if not isinstance(mesh, unreal.StaticMesh):
            continue
        if mi is not None:
            slots = list(mesh.get_editor_property("static_materials"))
            for slot in slots:
                slot.set_editor_property("material_interface", mi)
            mesh.set_editor_property("static_materials", slots)
        try:
            ns = mesh.get_editor_property("nanite_settings")
            ns.set_editor_property("enabled", False)
            mesh.set_editor_property("nanite_settings", ns)
        except Exception as exc:  # noqa: BLE001
            warn("%s: nanite off failed: %s" % (asset_path, exc))
        box = mesh.get_bounding_box()
        entry = {
            "path": asset_path,
            "name": asset_path.rsplit("/", 1)[-1],
            "tris": int(mesh.get_num_triangles(0)),
            "min": [round(box.min.x, 1), round(box.min.y, 1), round(box.min.z, 1)],
            "max": [round(box.max.x, 1), round(box.max.y, 1), round(box.max.z, 1)],
            "size": [round(box.max.x - box.min.x, 1), round(box.max.y - box.min.y, 1),
                     round(box.max.z - box.min.z, 1)],
            "slots": len(mesh.get_editor_property("static_materials")),
        }
        if entry["tris"] >= lod_min_tris:
            entry["lod"] = add_lods(mesh, [(0.35, 0.30), (0.12, 0.08)])
            if entry["lod"] == "ok":
                entry["lod1_tris"] = int(mesh.get_num_triangles(1))
                entry["lod2_tris"] = int(mesh.get_num_triangles(2))
        mats = [slot.get_editor_property("material_interface")
                for slot in mesh.get_editor_property("static_materials")]
        entry["hd_chain"] = bool(mats) and all(material_chain_has_hd(m) for m in mats)
        save(mesh)
        entries.append(entry)
    entries.sort(key=lambda e: -e["tris"])
    return entries


# ---------------------------------------------------------------------------
# 导入
# ---------------------------------------------------------------------------
def import_source(filename, dest_path):
    task = unreal.AssetImportTask()
    set_prop(task, "filename", filename)
    set_prop(task, "destination_path", dest_path)
    set_prop(task, "destination_name", os.path.splitext(os.path.basename(filename))[0])
    set_prop(task, "automated", True)
    set_prop(task, "replace_existing", True)
    set_prop(task, "save", True)
    tools.import_asset_tasks([task])


def import_polyhaven(key, mat_name, mi):
    src = os.path.join(SRC_MACH, key, "%s_2k.gltf" % key)
    if not os.path.isfile(src):
        src = os.path.join(SRC_MACH, key, "%s.gltf" % key)
    if not os.path.isfile(src):
        raise RuntimeError("missing gltf: %s" % src)
    dest = "%s/%s" % (DEST, key)
    import_source(src, dest)
    entries = process_meshes(dest, mi)
    MAN["assets"][key] = {"source": src, "license": "CC0 / Poly Haven",
                          "ue_path": dest, "material": mat_name, "meshes": entries}
    log("IMPORT %s meshes=%d tris=%d material=%s" %
        (key, len(entries), sum(e["tris"] for e in entries), mat_name))


def import_kenney(name, mat_name, mi):
    src = os.path.join(KENNEY, "%s.glb" % name)
    if not os.path.isfile(src):
        raise RuntimeError("missing glb: %s" % src)
    dest = "%s/Kenney/%s" % (DEST, name)
    import_source(src, dest)
    entries = process_meshes(dest, mi, lod_min_tris=100000)
    MAN["assets"]["kenney_" + name] = {"source": src, "license": "CC0 / Kenney Fashion Factory Kit",
                                       "ue_path": dest, "material": mat_name, "meshes": entries}
    log("IMPORT kenney/%s meshes=%d tris=%d material=%s" %
        (name, len(entries), sum(e["tris"] for e in entries), mat_name))


def main():
    os.makedirs(os.path.dirname(MANIFEST), exist_ok=True)
    mats = build_materials()

    jobs = [
        ("portable_generator", "Paint"),
        ("industrial_microscope", "Steel"),
        ("modular_airduct_rectangular_01", "Paint"),
        ("modular_electricity_poles", "Steel"),
        ("modular_pipes_plastic_01", "Metal"),
    ]
    failures = []
    for key, mat_name in jobs:
        try:
            import_polyhaven(key, mat_name, mats[mat_name])
        except Exception as exc:  # noqa: BLE001
            failures.append("%s: %s" % (key, exc))
            warn("FAIL %s: %s" % (key, exc))
            traceback.print_exc()

    kenney_jobs = [
        ("conveyor", "Metal"),
        ("conveyor-stripe", "Metal"),
        ("conveyor-bars", "Metal"),
        ("conveyor-junction-t", "Metal"),
        ("conveyor-cross", "Metal"),
    ]
    for name, mat_name in kenney_jobs:
        try:
            import_kenney(name, mat_name, mats[mat_name])
        except Exception as exc:  # noqa: BLE001
            failures.append("%s: %s" % (name, exc))
            warn("FAIL kenney/%s: %s" % (name, exc))
            traceback.print_exc()

    total_tris = 0
    total_meshes = 0
    lod_ok = 0
    lod_fail = 0
    hd_ok = 0
    hd_bad = 0
    for key, info in MAN["assets"].items():
        for e in info["meshes"]:
            total_tris += e["tris"]
            total_meshes += 1
            if e.get("lod") == "ok":
                lod_ok += 1
            elif "lod" in e:
                lod_fail += 1
            if e["hd_chain"]:
                hd_ok += 1
            else:
                hd_bad += 1
    MAN["summary"] = {"assets": len(MAN["assets"]), "meshes": total_meshes,
                      "tris": total_tris, "lod_ok": lod_ok, "lod_fail": lod_fail,
                      "hd_chain_ok": hd_ok, "hd_chain_bad": hd_bad,
                      "failures": failures}
    with open(MANIFEST, "w", encoding="utf-8") as fh:
        json.dump(MAN, fh, ensure_ascii=False, indent=1)
    log("SUMMARY assets=%d meshes=%d tris=%d lod_ok=%d lod_fail=%d hd_chain=%d/%d failures=%d"
        % (len(MAN["assets"]), total_meshes, total_tris, lod_ok, lod_fail, hd_ok,
           hd_ok + hd_bad, len(failures)))
    log("S41_ASSETS_DONE %s" % ("FAIL" if failures else "PASS"))


try:
    main()
except Exception:  # noqa: BLE001
    traceback.print_exc()
    log("S41_ASSETS_DONE FAIL")
finally:
    unreal.SystemLibrary.quit_editor()
