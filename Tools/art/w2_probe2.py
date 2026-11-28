# -*- coding: utf-8 -*-
"""W2 探针 2：几何草主材质 / 水晶自发光材质 / M_Prop_Master 的参数清单。

用途：
  * 干旱区草要「颜色偏黄绿」—— 必须知道 M_S28_grass_medium_01 暴露了哪些可调参数，
    能不能用 MID 做 tint；不能就得另想办法（换物种 / 新建 M_）。
  * 灰石头的根因 —— M_CrystalGlow / MI_CrystalGlow_Cyan 到底有没有把 BaseColor 接上。
  * MI_Prop_Flat（无贴图的「扁平」兜底）会不会被 POI 用到。
"""
import json
import os

import unreal

PROJ = r"E:\gameset"
OUT = os.path.join(PROJ, "build", "w2", "probe2.json")
eal = unreal.EditorAssetLibrary

TARGETS = [
    "/Game/Realistic/Env/S28/grass_medium_01/grass_medium_01_2k/Materials/M_S28_grass_medium_01",
    "/Game/Environment/Materials/M_CrystalGlow",
    "/Game/Environment/Materials/Instances/MI_CrystalGlow_Cyan",
    "/Game/Environment/Materials/Instances/MI_CrystalGlow_Violet",
    "/Game/Environment/Props/MI_Prop_Flat",
    "/Game/Environment/Props/M_Prop_Master",
]
REPORT = {}


def log(m):
    unreal.log("[W2P2] " + str(m))


def params(mat):
    out = {"textures": {}, "scalars": {}, "vectors": {}}
    try:
        for e in mat.get_editor_property("texture_parameter_values"):
            n = str(e.get_editor_property("parameter_info").get_editor_property("name"))
            v = e.get_editor_property("parameter_value")
            out["textures"][n] = str(v.get_path_name() if v else None)
    except Exception as ex:
        out["textures"]["ERR"] = str(ex)
    try:
        for e in mat.get_editor_property("scalar_parameter_values"):
            n = str(e.get_editor_property("parameter_info").get_editor_property("name"))
            out["scalars"][n] = round(float(e.get_editor_property("parameter_value")), 4)
    except Exception as ex:
        out["scalars"]["ERR"] = str(ex)
    try:
        for e in mat.get_editor_property("vector_parameter_values"):
            n = str(e.get_editor_property("parameter_info").get_editor_property("name"))
            v = e.get_editor_property("parameter_value")
            out["vectors"][n] = [round(float(v.r), 3), round(float(v.g), 3),
                                 round(float(v.b), 3), round(float(v.a), 3)]
    except Exception as ex:
        out["vectors"]["ERR"] = str(ex)
    return out


for t in TARGETS:
    m = eal.load_asset(t)
    if m is None:
        REPORT[t] = {"ok": False}
        log("MISSING %s" % t)
        continue
    entry = {"ok": True, "class": m.get_class().get_name()}
    try:
        p = m.get_editor_property("parent")
        entry["parent"] = str(p.get_path_name()) if p else None
    except Exception:
        entry["parent"] = None
    entry.update(params(m))
    # material expression graph: which parameter nodes exist at all
    nodes = []
    try:
        for n in unreal.MaterialEditingLibrary.get_material_expressions(m):
            cls = n.get_class().get_name()
            pn = ""
            try:
                pn = str(n.get_editor_property("parameter_name"))
            except Exception:
                pn = ""
            nodes.append("%s:%s" % (cls, pn))
    except Exception:
        pass
    entry["nodes"] = nodes[:80]
    REPORT[t] = entry
    log("%s" % t.split("/")[-1])
    log("   class=%s parent=%s" % (entry["class"], entry["parent"]))
    log("   scal=%s" % entry["scalars"])
    log("   vec=%s" % entry["vectors"])
    log("   tex=%s" % {k: (v.split("/")[-1].split(".")[0] if v else None)
                      for k, v in entry["textures"].items()})
    log("   nodes=%s" % nodes[:40])

# all MI/M under Environment/Materials
listing = []
for folder in ("/Game/Environment/Materials", "/Game/Environment/Materials/Instances"):
    for a in eal.list_assets(folder, recursive=True, include_folder=False):
        o = eal.load_asset(a)
        if o is None:
            continue
        listing.append((a, o.get_class().get_name()))
REPORT["env_materials"] = listing
log("env materials: %d" % len(listing))

os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(REPORT, fh, ensure_ascii=False, indent=1)
unreal.SystemLibrary.quit_editor()
