"""W4: export 4 Megaplant skeletal trees to FBX and import them as StaticMeshes."""
import unreal
import json
import os
import time

OUT = {"species": []}
FBX_ROOT = "E:/gameset/build/w4/fbx"
DEST_DIR = "/Game/PCG/Trees"

SPECIES = [
    ("English_Oak", "Tree_English_Oak_Forest_01_A",
     "/Game/Megaplant_Library/Tree_English_Oak/Tree_English_Oak_Forest_01/Tree_English_Oak_Forest_01_A"),
    ("Silver_Birch", "Tree_Silver_Birch_01_A",
     "/Game/Megaplant_Library/Tree_Silver_Birch/Tree_Silver_Birch_01/Tree_Silver_Birch_01_A"),
    ("Norway_Spruce", "Tree_Norway_Spruce_01_A",
     "/Game/Megaplant_Library/Tree_Norway_Spruce/Tree_Norway_Spruce_01/Tree_Norway_Spruce_01_A"),
    ("European_Aspen", "Tree_European_Aspen_01_A",
     "/Game/Megaplant_Library/Tree_European_Aspen/Tree_European_Aspen_01/Tree_European_Aspen_01_A"),
]


def log(label, value):
    OUT[label] = str(value)
    unreal.log("[W4SM] %s = %s" % (label, value))


def find_fbx(name):
    for root, _, files in os.walk(FBX_ROOT):
        for f in files:
            if f.lower() == (name + ".fbx").lower():
                return os.path.join(root, f)
    return ""


AT = unreal.AssetToolsHelpers.get_asset_tools()
sme = unreal.StaticMeshEditorSubsystem()

for key, asset_name, src in SPECIES:
    row = {"species": key}
    OUT["species"].append(row)

    def L(k, v):
        row[k] = str(v)
        unreal.log("[W4SM] %s.%s = %s" % (key, k, v))

    mesh = unreal.load_asset(src)
    L("src_loaded", mesh is not None)
    if not mesh:
        continue

    fbx = find_fbx(asset_name)
    if not fbx:
        t0 = time.time()
        try:
            AT.export_assets([src], FBX_ROOT)
            L("export_ok", "1")
        except Exception as e:  # noqa
            L("export_err", e)
        L("export_sec", round(time.time() - t0, 1))
        fbx = find_fbx(asset_name)
    L("fbx", fbx)
    L("fbx_mb", round(os.path.getsize(fbx) / 1048576.0, 2) if fbx else 0)
    if not fbx:
        continue

    dest_name = "SM_Tree_" + key + "_A"
    existing = unreal.EditorAssetLibrary.does_asset_exist(DEST_DIR + "/" + dest_name)
    if existing:
        L("already", "1")
    else:
        ui = unreal.FbxImportUI()
        ui.set_editor_property("import_mesh", True)
        ui.set_editor_property("import_as_skeletal", False)
        ui.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
        ui.set_editor_property("automated_import_should_detect_type", False)
        ui.set_editor_property("import_materials", True)
        ui.set_editor_property("import_textures", False)
        try:
            smid = ui.get_editor_property("static_mesh_import_data")
            smid.set_editor_property("combine_meshes", True)
            smid.set_editor_property("generate_lightmap_u_vs", False)
            smid.set_editor_property("auto_generate_collision", False)
        except Exception as e:  # noqa
            L("smid_err", e)

        it = unreal.AssetImportTask()
        it.set_editor_property("filename", fbx)
        it.set_editor_property("destination_path", DEST_DIR)
        it.set_editor_property("destination_name", dest_name)
        it.set_editor_property("automated", True)
        it.set_editor_property("replace_existing", True)
        it.set_editor_property("replace_existing_settings", True)
        it.set_editor_property("save", True)
        it.set_editor_property("options", ui)
        t0 = time.time()
        try:
            AT.import_asset_tasks([it])
            L("import_ok", "1")
        except Exception as e:  # noqa
            L("import_err", e)
        L("import_sec", round(time.time() - t0, 1))

    sm = unreal.load_asset(DEST_DIR + "/" + dest_name)
    L("sm_loaded", sm is not None)
    if not sm:
        continue
    try:
        L("lod_count", sme.get_lod_count(sm))
        L("verts0", sme.get_number_verts(sm, 0))
    except Exception as e:  # noqa
        L("stat_err", e)
    try:
        mats = sm.get_editor_property("static_materials")
        L("slot_count", len(mats))
        L("slots", [str(m.material_interface) for m in mats])
    except Exception as e:  # noqa
        L("mat_err", e)
    try:
        b = sm.get_bounds()
        L("bbox_m", [round(b.box_extent.x * 0.02, 2), round(b.box_extent.y * 0.02, 2),
                     round(b.box_extent.z * 0.02, 2)])
    except Exception as e:  # noqa
        L("bounds_err", e)
    # simple box collision (only used by the near-tree collision proxies)
    try:
        n = sme.add_simple_collisions(sm, [unreal.SimpleCollisionShapeType.BOX])
        L("simple_collision_added", n)
    except Exception as e:  # noqa
        L("collision_err", e)
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(sm, False)
        L("saved", "1")
    except Exception as e:  # noqa
        L("save_err", e)

unreal.log("[W4SM] JSON " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/static_trees.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
