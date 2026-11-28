"""W4 probe: skeletal->static export/import API + PCG Python API availability."""
import unreal
import json
import os

OUT = {"export": {}, "import": {}, "pcg": {}, "mesh": {}}


def t(label, fn):
    try:
        return fn()
    except Exception as e:  # noqa
        return "_err %s: %s" % (label, e)


def names(obj, needles):
    try:
        return [x for x in dir(obj) if any(n in x.lower() for n in needles)][:40]
    except Exception as e:  # noqa
        return "_err " + str(e)


OUT["export"]["has_AssetExportTask"] = hasattr(unreal, "AssetExportTask")
OUT["export"]["has_AssetImportTask"] = hasattr(unreal, "AssetImportTask")
OUT["export"]["has_FbxImportUI"] = hasattr(unreal, "FbxImportUI")
OUT["export"]["has_FBXImportType"] = hasattr(unreal, "FBXImportType")
OUT["export"]["fbx_types"] = t("fbxenum", lambda: [str(x) for x in unreal.FBXImportType])
OUT["export"]["asset_export_dir"] = t("aed", lambda: names(unreal.AssetExportTask, ["export", "filename", "object", "automated", "replace", "prompt"]))
OUT["export"]["asset_import_dir"] = t("aid", lambda: names(unreal.AssetImportTask, ["import", "filename", "destination", "automated", "save", "replace", "options"]))
OUT["export"]["fbxui_dir"] = t("fbxui", lambda: names(unreal.FbxImportUI, ["mesh", "skeletal", "static", "lod", "material", "import"]))
OUT["export"]["tools_dir"] = t("tools", lambda: [x for x in dir(unreal.AssetToolsHelpers.get_asset_tools()) if "export" in x.lower() or "import" in x.lower()])
OUT["export"]["sme_dir"] = t("sme", lambda: names(unreal.StaticMeshEditorSubsystem, ["lod", "reduction", "collision"]))

# PCG API
OUT["pcg"]["has_PCGGraph"] = hasattr(unreal, "PCGGraph")
OUT["pcg"]["has_PCGComponent"] = hasattr(unreal, "PCGComponent")
OUT["pcg"]["has_PCGVolume"] = hasattr(unreal, "PCGVolume")
OUT["pcg"]["settings_classes"] = t("settings", lambda: [x for x in dir(unreal) if x.startswith("PCG") and ("Settings" in x or x in (
    "PCGGraph", "PCGComponent", "PCGVolume", "PCGWorldActor"))][:80])
OUT["pcg"]["graph_dir"] = t("graph", lambda: names(unreal.PCGGraph, ["node", "edge", "add", "input", "output"]))
OUT["pcg"]["comp_dir"] = t("comp", lambda: names(unreal.PCGComponent, ["graph", "generate", "seed", "source", "partition"]))

# the source mesh
SM = "/Game/Megaplant_Library/Tree_English_Oak/Tree_English_Oak_Forest_01/Tree_English_Oak_Forest_01_A"
MESH = unreal.load_asset(SM)
OUT["mesh"]["loaded"] = MESH is not None
if MESH:
    OUT["mesh"]["class"] = str(MESH.get_class().get_name())
    OUT["mesh"]["bounds"] = t("b", lambda: [round(MESH.get_bounds().box_extent.x * 2, 1),
                                            round(MESH.get_bounds().box_extent.y * 2, 1),
                                            round(MESH.get_bounds().box_extent.z * 2, 1)])
    OUT["mesh"]["skeleton"] = t("sk", lambda: str(MESH.get_editor_property("skeleton")))
    OUT["mesh"]["materials"] = t("mat", lambda: [str(x) for x in MESH.get_editor_property("materials")])
    OUT["mesh"]["dir"] = t("dir", lambda: [x for x in dir(MESH) if any(n in x.lower() for n in
                                                                    ("lod", "export", "mesh", "material", "bounds", "skel"))][:80])

# Try export to FBX
OUT["export"]["attempt"] = {}
os.makedirs("E:/gameset/build/w4/fbx", exist_ok=True)
if MESH:
    task = t("mk", lambda: unreal.AssetExportTask())
    if not isinstance(task, str):
        try:
            task.set_editor_property("object", MESH)
            task.set_editor_property("filename", "E:/gameset/build/w4/fbx/Tree_English_Oak_A.fbx")
            task.set_editor_property("automated", True)
            task.set_editor_property("replace_identical", True)
            task.set_editor_property("prompt", False)
            task.set_editor_property("exporter", unreal.FbxExporter())
            ok = unreal.AssetToolsHelpers.get_asset_tools().export_asset(task)
            OUT["export"]["attempt"]["ok"] = str(ok)
            OUT["export"]["attempt"]["exists"] = os.path.exists("E:/gameset/build/w4/fbx/Tree_English_Oak_A.fbx")
            OUT["export"]["attempt"]["size"] = os.path.getsize("E:/gameset/build/w4/fbx/Tree_English_Oak_A.fbx") if os.path.exists(
                "E:/gameset/build/w4/fbx/Tree_English_Oak_A.fbx") else 0
        except Exception as e:  # noqa
            OUT["export"]["attempt"]["err"] = str(e)

unreal.log("[W4PROBE] JSON_BEGIN")
unreal.log(json.dumps(OUT, indent=1))
unreal.log("[W4PROBE] JSON_END")
os.makedirs("E:/gameset/build/w4", exist_ok=True)
with open("E:/gameset/build/w4/probe_s2s.json", "w") as f:
    json.dump(OUT, f, indent=1)
unreal.log("[W4PROBE] done")
