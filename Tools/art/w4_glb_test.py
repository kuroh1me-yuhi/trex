"""W4: GLB round-trip test for Silver Birch (Interchange FBX hangs on its PVE graph)."""
import unreal
import json
import os
import time

OUT = {}
SRC = "/Game/Megaplant_Library/Tree_Silver_Birch/Tree_Silver_Birch_01/Tree_Silver_Birch_01_A"
GLB = "E:/gameset/build/w4/glb/Tree_Silver_Birch_01_A.glb"
os.makedirs("E:/gameset/build/w4/glb", exist_ok=True)
mesh = unreal.load_asset(SRC)
OUT["src"] = str(mesh)
if mesh:
    task = unreal.AssetExportTask()
    task.set_editor_property("object", mesh)
    task.set_editor_property("filename", GLB)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_identical", True)
    task.set_editor_property("prompt", False)
    task.set_editor_property("exporter", unreal.GLTFSkeletalMeshExporter())
    t0 = time.time()
    try:
        ok = unreal.Exporter.run_asset_export_task(task)
        OUT["export"] = str(ok)
    except Exception as e:  # noqa
        OUT["export_err"] = str(e)
    OUT["export_sec"] = round(time.time() - t0, 1)
    OUT["exists"] = os.path.exists(GLB)
    OUT["mb"] = round(os.path.getsize(GLB) / 1048576.0, 2) if os.path.exists(GLB) else 0

if os.path.exists(GLB):
    ui = unreal.FbxImportUI()
    ui.set_editor_property("import_mesh", True)
    ui.set_editor_property("import_as_skeletal", False)
    ui.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    ui.set_editor_property("automated_import_should_detect_type", False)
    ui.set_editor_property("import_materials", False)
    ui.set_editor_property("import_textures", False)
    smid = ui.get_editor_property("static_mesh_import_data")
    smid.set_editor_property("combine_meshes", True)
    smid.set_editor_property("generate_lightmap_u_vs", False)
    smid.set_editor_property("auto_generate_collision", False)
    try:
        smid.set_editor_property("b_build_nanite", False)
    except Exception:
        pass
    it = unreal.AssetImportTask()
    it.set_editor_property("filename", GLB)
    it.set_editor_property("destination_path", "/Game/PCG/Trees")
    it.set_editor_property("destination_name", "SM_Tree_Silver_Birch_A")
    it.set_editor_property("automated", True)
    it.set_editor_property("replace_existing", True)
    it.set_editor_property("replace_existing_settings", True)
    it.set_editor_property("save", True)
    it.set_editor_property("options", ui)
    t0 = time.time()
    try:
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([it])
        OUT["import"] = "ok"
    except Exception as e:  # noqa
        OUT["import_err"] = str(e)
    OUT["import_sec"] = round(time.time() - t0, 1)
    OUT["paths"] = [str(x) for x in it.get_editor_property("imported_object_paths")]
    sm = unreal.load_asset("/Game/PCG/Trees/SM_Tree_Silver_Birch_A")
    OUT["sm"] = str(sm)
    if sm:
        sme = unreal.StaticMeshEditorSubsystem()
        OUT["verts"] = sme.get_number_verts(sm, 0)
        OUT["lods"] = sme.get_lod_count(sm)
        b = sm.get_bounds()
        OUT["bbox"] = [round(b.box_extent.x * 2, 1), round(b.box_extent.y * 2, 1),
                       round(b.box_extent.z * 2, 1)]

unreal.log("[W4GLB] " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/glb_test.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
