"""W4: test split import (combine_meshes=False, no materials) for one tree."""
import unreal
import json
import os

OUT = {}
FBX = ""
for root, _, files in os.walk("E:/gameset/build/w4/fbx"):
    for f in files:
        if f.lower() == "tree_english_oak_forest_01_a.fbx":
            FBX = os.path.join(root, f)
OUT["fbx"] = FBX
OUT["fbx_ok"] = bool(FBX) and os.path.exists(FBX)

if OUT["fbx_ok"]:
    ui = unreal.FbxImportUI()
    ui.set_editor_property("import_mesh", True)
    ui.set_editor_property("import_as_skeletal", False)
    ui.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    ui.set_editor_property("automated_import_should_detect_type", False)
    ui.set_editor_property("import_materials", False)
    ui.set_editor_property("import_textures", False)
    smid = ui.get_editor_property("static_mesh_import_data")
    smid.set_editor_property("combine_meshes", False)
    smid.set_editor_property("generate_lightmap_u_vs", False)
    smid.set_editor_property("auto_generate_collision", False)

    it = unreal.AssetImportTask()
    it.set_editor_property("filename", FBX)
    it.set_editor_property("destination_path", "/Game/PCG/Trees/SplitTest")
    it.set_editor_property("destination_name", "SM_Oak_Split")
    it.set_editor_property("automated", True)
    it.set_editor_property("replace_existing", True)
    it.set_editor_property("replace_existing_settings", True)
    it.set_editor_property("save", True)
    it.set_editor_property("options", ui)
    try:
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([it])
        OUT["import"] = "ok"
    except Exception as e:  # noqa
        OUT["import_err"] = str(e)
    paths = [str(x) for x in it.get_editor_property("imported_object_paths")]
    OUT["paths"] = paths
    sme = unreal.StaticMeshEditorSubsystem()
    OUT["meshes"] = []
    for p in paths:
        m = unreal.load_asset(p)
        if not m:
            continue
        row = {"path": p, "class": m.get_class().get_name()}
        try:
            row["lod"] = sme.get_lod_count(m)
            row["verts"] = sme.get_number_verts(m, 0)
            mats = m.get_editor_property("static_materials")
            row["slots"] = len(mats)
            row["mats"] = [str(x.material_interface) for x in mats]
            b = m.get_bounds()
            row["bbox"] = [round(b.box_extent.x, 1), round(b.box_extent.y, 1), round(b.box_extent.z, 1)]
        except Exception as e:  # noqa
            row["err"] = str(e)
        OUT["meshes"].append(row)

unreal.log("[W4SPLIT] " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/split_test.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
