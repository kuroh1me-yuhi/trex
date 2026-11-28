# -*- coding: utf-8 -*-
"""W2 资产脚本：
  1. 修「灰色光面石头」—— 水晶/稀有矿位不再用平色发光材质，改成
     「扫描岩石自己的贴图管线 + 同色系矿物扫描的 BaseColor/Normal/ORM/Height」的 MI：
        MI_CrystalRock_Cyan   父级 = MI_forest_american_rock_cluster_stone_medium
                              贴图 = historic_gemstone_mineral_azurite_stone_hard（蓝铜矿）
        MI_CrystalRock_Violet 贴图 = historic_gemstone_mineral_fluorite_stone_hard（萤石）
     `M_Prop_Master` 暴露 BaseColor/Normal/ORM/Height 四个贴图参数与 Tint/FlatAmount 标量，
     所以子 MI 换图即可，不需要新建材质、不需要改母材质。
  2. 打印 M_S28_grass_medium_01（几何草母材质）的真实参数表 —— 干旱区草要「颜色偏黄绿」，
     必须先知道它有没有可 tint 的参数。
"""
import json
import os

import unreal

PROJ = r"E:\gameset"
OUT = os.path.join(PROJ, "build", "w2", "assets.json")
INST = "/Game/Environment/Materials/Instances"
eal = unreal.EditorAssetLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()

REPORT = {}


def log(m):
    unreal.log("[W2ASSET] " + str(m))


ROCK_PARENT = ("/Game/Environment/Props/forest_american_rock_cluster_stone_medium/"
               "MI_forest_american_rock_cluster_stone_medium")
TEXTURE_SETS = {
    "MI_CrystalRock_Cyan": "historic_gemstone_mineral_azurite_stone_hard",
    "MI_CrystalRock_Violet": "historic_gemstone_mineral_fluorite_stone_hard",
}


def tex_path(prop_pkg, suffix):
    name = prop_pkg.split("/")[-1]
    return "%s/Textures/T_%s_%s.T_%s_%s" % (prop_pkg, name, suffix, name, suffix)


made = {}
for mi_name, prop in TEXTURE_SETS.items():
    pkg = "/Game/Environment/Props/" + prop
    dst = INST + "/" + mi_name
    parent = eal.load_asset(ROCK_PARENT)
    if parent is None:
        log("PARENT MISSING %s" % ROCK_PARENT)
        continue
    if eal.does_asset_exist(dst):
        mi = eal.load_asset(dst)
        log("reuse %s" % mi_name)
    else:
        mi = tools.create_asset(mi_name, INST, unreal.MaterialInstanceConstant,
                               unreal.MaterialInstanceConstantFactoryNew())
        if mi is None:
            log("CREATE FAILED %s" % mi_name)
            continue
        unreal.MaterialEditingLibrary.set_material_instance_parent(mi, parent)
        log("created %s" % mi_name)

    # BaseColor / Normal / ORM / Height 四张贴图换到矿物扫描
    mapping = {"BaseColor": "BC", "Normal": "N", "ORM": "ORM", "Height": "H"}
    for param, suffix in mapping.items():
        t = eal.load_asset(tex_path(pkg, suffix))
        if t is None:
            log("  tex missing %s (param %s)" % (prop, param))
            continue
        unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value(
            mi, param, t)
    # 稍微提亮，矿物比岩石浅
    try:
        unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value(
            mi, "Tint", 1.15 if "Cyan" in mi_name else 1.10)
    except Exception as ex:
        log("  Tint failed: %s" % ex)
    unreal.MaterialEditingLibrary.update_material_instance(mi)
    eal.save_asset(dst, only_if_is_dirty=False)
    made[mi_name] = dst
    log("  saved %s -> parent=%s tex=%s" % (dst, ROCK_PARENT.split("/")[-1], prop))

REPORT["crystal_rock_mi"] = made

# --- 几何草母材质参数 -------------------------------------------------------
GRASS_MASTER = "/Game/Realistic/Materials/S28/M_S28_grass_medium_01"
gm = eal.load_asset(GRASS_MASTER)
if gm is None:
    log("GRASS MASTER MISSING %s" % GRASS_MASTER)
    REPORT["grass_master"] = {"ok": False}
else:
    entry = {"ok": True, "class": gm.get_class().get_name(), "textures": {},
             "scalars": {}, "vectors": {}, "nodes": []}
    try:
        for e in gm.get_editor_property("texture_parameter_values"):
            n = str(e.get_editor_property("parameter_info").get_editor_property("name"))
            v = e.get_editor_property("parameter_value")
            entry["textures"][n] = str(v.get_path_name()) if v else None
    except Exception as ex:
        entry["tex_err"] = str(ex)
    try:
        for n in ("scalar_parameter_values",):
            for e in gm.get_editor_property(n):
                nm = str(e.get_editor_property("parameter_info").get_editor_property("name"))
                entry["scalars"][nm] = round(float(e.get_editor_property("parameter_value")), 4)
    except Exception as ex:
        entry["sc_err"] = str(ex)
    try:
        for e in gm.get_editor_property("vector_parameter_values"):
            nm = str(e.get_editor_property("parameter_info").get_editor_property("name"))
            v = e.get_editor_property("parameter_value")
            entry["vectors"][nm] = [round(float(v.r), 3), round(float(v.g), 3), round(float(v.b), 3)]
    except Exception as ex:
        entry["vec_err"] = str(ex)
    try:
        for n in unreal.MaterialEditingLibrary.get_material_expressions(gm):
            cls = n.get_class().get_name()
            pn = ""
            try:
                pn = str(n.get_editor_property("parameter_name"))
            except Exception:
                pn = ""
            entry["nodes"].append(cls + ":" + pn)
    except Exception:
        pass
    REPORT["grass_master"] = entry
    log("grass master class=%s" % entry["class"])
    log("  scalars=%s" % entry["scalars"])
    log("  vectors=%s" % entry["vectors"])
    log("  textures=%s" % {k: (v.split("/")[-1] if v else None) for k, v in entry["textures"].items()})
    log("  nodes=%s" % entry["nodes"][:60])

os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(REPORT, fh, ensure_ascii=False, indent=1)
unreal.SystemLibrary.quit_editor()
