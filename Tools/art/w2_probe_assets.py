# -*- coding: utf-8 -*-
"""W2 探针：道具/材质全库自检。

回答四个问题：
  1. /Game/Environment/Props/ 下 41 件扫描件各自的三角数、包围盒尺寸、材质槽材质。
  2. 同一目录下所有 MI / M 的 BaseColor / Normal / ORM 三张贴图参数是否非空（灰石头根因）。
  3. POI 零件表 + 场景道具表当前引用的 /Game/Art/** 低模有几个材质槽、
     材质是不是无贴图的白模。
  4. 几何草网格 grass_medium_01 的材质暴露了哪些可调参数（干旱区黄绿色 tint 用哪个）。

产出：build/w2/probe.json + 控制台摘要。
"""
import json
import os

import unreal

PROJ = r"E:\gameset"
OUT_JSON = os.path.join(PROJ, "build", "w2", "probe.json")
PROPS = "/Game/Environment/Props"
eal = unreal.EditorAssetLibrary
ar = unreal.AssetRegistryHelpers.get_asset_registry()

REPORT = {}
TEX_HINTS = ("basecolor", "base_color", "albedo", "diffuse", "normal", "orm", "roughness",
             "ao", "occlusion", "metallic", "packed")


def log(msg):
    unreal.log("[W2PROBE] " + str(msg))


def tex_params_of(material):
    """Return {param_name: texture_path_or_None} for every texture parameter."""
    out = {}
    try:
        mp = material.get_editor_property("texture_parameter_values")
    except Exception:
        return out
    for entry in mp:
        name = None
        val = None
        try:
            info = entry.get_editor_property("parameter_info")
            name = str(info.get_editor_property("name"))
        except Exception:
            pass
        try:
            val = entry.get_editor_property("parameter_value")
        except Exception:
            pass
        out[name or "?"] = str(val) if val else None
    return out


def scalar_params_of(material):
    out = {}
    try:
        mp = material.get_editor_property("scalar_parameter_values")
    except Exception:
        return out
    for entry in mp:
        try:
            name = str(entry.get_editor_property("parameter_info").get_editor_property("name"))
            val = entry.get_editor_property("parameter_value")
            out[name] = round(float(val), 4)
        except Exception:
            pass
    return out


def vector_params_of(material):
    out = {}
    try:
        mp = material.get_editor_property("vector_parameter_values")
    except Exception:
        return out
    for entry in mp:
        try:
            name = str(entry.get_editor_property("parameter_info").get_editor_property("name"))
            val = entry.get_editor_property("parameter_value")
            out[name] = [round(float(v), 4) for v in (val.r, val.g, val.b, val.a)]
        except Exception:
            pass
    return out


def parent_of(material):
    try:
        p = material.get_editor_property("parent")
        return str(p.get_path_name()) if p else None
    except Exception:
        return None


def base_of(path):
    try:
        return eal.load_asset(path)
    except Exception:
        return None


def mesh_info(mesh_path):
    m = base_of(mesh_path)
    if m is None:
        return None
    info = {"path": mesh_path, "ok": True}
    try:
        info["tris"] = int(m.get_num_triangles(0))
    except Exception:
        info["tris"] = -1
    try:
        box = m.get_bounding_box()
        info["size_cm"] = [round(float(box.max.x - box.min.x), 1),
                           round(float(box.max.y - box.min.y), 1),
                           round(float(box.max.z - box.min.z), 1)]
    except Exception:
        info["size_cm"] = None
    mats = []
    try:
        for i in range(m.get_num_lods() and 1 or 1):
            pass
    except Exception:
        pass
    try:
        slots = m.get_editor_property("static_materials")
        for s in slots:
            mm = s.get_editor_property("material_interface")
            mats.append(str(mm.get_path_name()) if mm else None)
    except Exception:
        pass
    info["materials"] = mats
    return info


# ---------------------------------------------------------------- 1 + 2: props tree
props = {}
mat_report = {}
mesh_report = {}
for folder in sorted(eal.list_assets(PROPS, recursive=True, include_folder=False)):
    obj = base_of(folder)
    if obj is None:
        continue
    cls = obj.get_class().get_name()
    if cls == "StaticMesh":
        mesh_report[folder] = mesh_info(folder)
    elif cls in ("MaterialInstanceConstant", "Material"):
        entry = {"class": cls, "parent": parent_of(obj)}
        if cls == "MaterialInstanceConstant":
            entry["textures"] = tex_params_of(obj)
            entry["scalars"] = scalar_params_of(obj)
            entry["vectors"] = vector_params_of(obj)
        else:
            entry["textures"] = tex_params_of(obj)
            entry["scalars"] = scalar_params_of(obj)
            entry["vectors"] = vector_params_of(obj)
            entry["base"] = [str(obj.get_editor_property("blend_mode")),
                             str(obj.get_editor_property("shading_model"))]
        mat_report[folder] = entry

REPORT["props_meshes"] = mesh_report
REPORT["props_materials"] = mat_report

# ---------------------------------------------------------------- 3: white low-poly tables
LOW = [
    "/Game/Imported/Free/Kenney/scanner-high/StaticMeshes/SM_Kenney_ScannerHigh.SM_Kenney_ScannerHigh",
    "/Game/Art/Machines/SM_Wall.SM_Wall",
    "/Game/Art/Nodes/SM_Node_ScrapHeap.SM_Node_ScrapHeap",
    "/Game/Art/Nodes/SM_Node_CrystalGeode.SM_Node_CrystalGeode",
    "/Game/Art/Props/SM_Prop_RuinedPillar.SM_Prop_RuinedPillar",
    "/Game/Art/Nodes/SM_Node_AncientCache.SM_Node_AncientCache",
    "/Game/Art/Props/SM_Prop_BoulderCluster.SM_Prop_BoulderCluster",
    "/Game/Art/Machines/SM_Chest.SM_Chest",
    "/Game/Art/Machines/SM_GunTurret.SM_GunTurret",
    "/Game/Art/Machines/SM_PowerPole.SM_PowerPole",
    "/Game/Art/Machines/SM_StorageTank.SM_StorageTank",
    "/Game/Art/Machines/SM_Generator.SM_Generator",
]
low_report = {}
for p in LOW:
    mi = mesh_info(p)
    low_report[p] = mi if mi else {"ok": False}
REPORT["lowpoly"] = low_report

# material texture census of everything the low-poly meshes point at
seen = {}
for p, info in low_report.items():
    if not info or not info.get("materials"):
        continue
    for mp in info["materials"]:
        if not mp or mp in seen:
            continue
        short = mp.split(".")[0]
        m = base_of(short)
        if m is None:
            seen[mp] = {"ok": False}
            continue
        seen[mp] = {"class": m.get_class().get_name(), "parent": parent_of(m),
                    "textures": tex_params_of(m), "vectors": vector_params_of(m),
                    "scalars": scalar_params_of(m)}
REPORT["lowpoly_materials"] = seen

# ---------------------------------------------------------------- 4: grass material knobs
GRASS = [
    "/Game/Realistic/Env/S28/grass_medium_01/grass_medium_01_2k/StaticMeshes/"
    "grass_medium_01_tall_a_LOD0.grass_medium_01_tall_a_LOD0",
    "/Game/Realistic/Env/S28/grass_medium_01/grass_medium_01_2k/StaticMeshes/"
    "grass_medium_01_large_a_LOD0.grass_medium_01_large_a_LOD0",
    "/Game/Realistic/Env/S28/grass_medium_01/grass_medium_01_2k/StaticMeshes/"
    "grass_medium_01_mid_a_LOD0.grass_medium_01_mid_a_LOD0",
]
grass_report = {}
for p in GRASS:
    info = mesh_info(p)
    grass_report[p] = info
    if info and info.get("materials"):
        for mp in info["materials"]:
            if not mp:
                continue
            short = mp.split(".")[0]
            m = base_of(short)
            if m is None:
                continue
            grass_report[p + "::mat"] = {
                "class": m.get_class().get_name(),
                "parent": parent_of(m),
                "textures": tex_params_of(m),
                "vectors": vector_params_of(m),
                "scalars": scalar_params_of(m),
            }
REPORT["grass"] = grass_report

# ---------------------------------------------------------------- write
os.makedirs(os.path.dirname(OUT_JSON), exist_ok=True)
with open(OUT_JSON, "w", encoding="utf-8") as fh:
    json.dump(REPORT, fh, ensure_ascii=False, indent=1)
log("wrote %s (%d meshes, %d materials)" % (OUT_JSON, len(mesh_report), len(mat_report)))

# short console summary of the parts that matter
for p, info in low_report.items():
    if not info or not info.get("ok"):
        log("LOW MISSING %s" % p)
        continue
    log("LOW %-58s tris=%-6d size=%s mats=%s" %
        (p.split("/")[-1].split(".")[0], info.get("tris"), info.get("size_cm"),
         [m.split("/")[-1].split(".")[0] if m else None for m in info.get("materials") or []]))
for p, e in mat_report.items():
    if e["class"] != "MaterialInstanceConstant":
        continue
    tex = e.get("textures") or {}
    log("MI %-56s parent=%-40s tex=%s" %
        (p.split("/")[-1], (e.get("parent") or "?").split(".")[0].split("/")[-1], tex))
unreal.SystemLibrary.quit_editor()
