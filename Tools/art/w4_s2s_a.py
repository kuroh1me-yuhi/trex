"""W4 step A: export one Megaplant skeletal tree to FBX, import as StaticMesh, generate LODs."""
import unreal
import json
import os

OUT = {}
SRC = "/Game/Megaplant_Library/Tree_English_Oak/Tree_English_Oak_Forest_01/Tree_English_Oak_Forest_01_A"
FBX = "E:/gameset/build/w4/fbx/Tree_English_Oak_A.fbx"
DEST_DIR = "/Game/PCG/Trees"
DEST_NAME = "SM_Tree_English_Oak_A"


def step(label, fn):
    try:
        r = fn()
        OUT[label] = r if isinstance(r, (str, int, float, bool, list, dict, type(None))) else str(r)
        unreal.log("[W4A] %s = %s" % (label, OUT[label]))
        return r
    except Exception as e:  # noqa
        OUT[label] = "_err: " + str(e)
        unreal.log_error("[W4A] %s ERR %s" % (label, e))
        return None


os.makedirs("E:/gameset/build/w4/fbx", exist_ok=True)
mesh = unreal.load_asset(SRC)
OUT["src_loaded"] = mesh is not None

# 1) export skeletal -> FBX
step("exporter_classes", lambda: [x for x in dir(unreal) if "Exporter" in x][:30])
_HAS_FBX = any(f.lower().endswith(".fbx") for _, _, fs in os.walk("E:/gameset/build/w4/fbx") for f in fs)
if not _HAS_FBX:
    step("export_ok", lambda: unreal.AssetToolsHelpers.get_asset_tools().export_assets(
        [SRC], "E:/gameset/build/w4/fbx"))
step("fbx_list", lambda: [os.path.join(r, f) for r, _, fs in os.walk("E:/gameset/build/w4/fbx") for f in fs])
for _root, _dirs, _files in os.walk("E:/gameset/build/w4/fbx"):
    for _f in _files:
        if _f.lower().endswith(".fbx"):
            FBX = os.path.join(_root, _f)
step("fbx_exists", lambda: os.path.exists(FBX))
step("fbx_size", lambda: os.path.getsize(FBX) if os.path.exists(FBX) else 0)

# 2) import as static mesh
if os.path.exists(FBX):
    ui = unreal.FbxImportUI()
    ui.set_editor_property("import_mesh", True)
    ui.set_editor_property("import_as_skeletal", False)
    ui.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    ui.set_editor_property("automated_import_should_detect_type", False)
    ui.set_editor_property("import_materials", False)
    ui.set_editor_property("import_textures", False)
    smid = ui.get_editor_property("static_mesh_import_data")
    try:
        smid.set_editor_property("combine_meshes", True)
    except Exception as e:  # noqa
        OUT["combine_err"] = str(e)
    try:
        smid.set_editor_property("generate_lightmap_u_vs", False)
    except Exception as e:  # noqa
        OUT["lmuv_err"] = str(e)

    it = unreal.AssetImportTask()
    it.set_editor_property("filename", FBX)
    it.set_editor_property("destination_path", DEST_DIR)
    it.set_editor_property("destination_name", DEST_NAME)
    it.set_editor_property("automated", True)
    it.set_editor_property("replace_existing", True)
    it.set_editor_property("replace_existing_settings", True)
    it.set_editor_property("save", True)
    it.set_editor_property("options", ui)
    step("import", lambda: unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([it]))
    step("imported_paths", lambda: [str(x) for x in it.get_editor_property("imported_object_paths")])

    sm = unreal.load_asset(DEST_DIR + "/" + DEST_NAME)
    OUT["sm_loaded"] = sm is not None
    if sm:
        sme = unreal.StaticMeshEditorSubsystem()
        OUT["lod_count0"] = str(step("lod_count0", lambda: sme.get_lod_count(sm)))
        OUT["bounds"] = step("bounds", lambda: [round(v, 1) for v in (sm.get_bounds().box_extent * 2)])
        OUT["materials"] = step("slots", lambda: [str(m) for m in sm.get_editor_property("static_materials")])
        OUT["sections"] = step("sections", lambda: len(sm.get_editor_property("static_materials")))
        # triangle count via render data
        OUT["tri0"] = step("tri0", lambda: sm.get_editor_property("nanite_settings") and "nanite" or "")
        # auto LODs
        opts = unreal.StaticMeshReductionOptions()
        rs = unreal.MeshReductionSettings()
        rs.set_editor_property("percent_triangles", 0.25)
        rs.set_editor_property("max_deviation", 1.0)
        opts.set_editor_property("reduction_settings", [rs])
        OUT["set_lods"] = str(step("set_lods", lambda: sme.set_lods(sm, opts)))
        OUT["lod_count1"] = str(step("lod_count1", lambda: sme.get_lod_count(sm)))
        step("save", lambda: unreal.EditorAssetLibrary.save_loaded_asset(sm, False))

unreal.log("[W4A] JSON " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/s2s_a.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception as e:
    unreal.log("[W4A] quit err " + str(e))
