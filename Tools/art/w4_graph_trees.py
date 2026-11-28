"""W4: finish the PCG_Trees graph + import the remaining 3 static trees."""
import unreal
import json
import os
import time

OUT = {"trees": [], "graph": {}, "api": {}}
AT = unreal.AssetToolsHelpers.get_asset_tools()
DEST = "/Game/PCG/Trees"
FLAT_MAT = "/Game/PCG/Trees/M_Tree_Flat"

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


def find_fbx(name):
    for root, _, files in os.walk("E:/gameset/build/w4/fbx"):
        for f in files:
            if f.lower() == (name + ".fbx").lower():
                return os.path.join(root, f)
    return ""


flat_mat = unreal.load_asset(FLAT_MAT)
OUT["flat_mat"] = str(flat_mat)

for key, asset_name, src in SPECIES:
    row = {"species": key}
    OUT["trees"].append(row)

    def L(k, v):
        row[k] = str(v)
        unreal.log("[W4G] %s.%s = %s" % (key, k, v))

    dst_name = "SM_Tree_" + key + "_A"
    dst = DEST + "/" + dst_name
    if not unreal.EditorAssetLibrary.does_asset_exist(dst):
        fbx = find_fbx(asset_name)
        if not fbx:
            try:
                AT.export_assets([src], "E:/gameset/build/w4/fbx")
            except Exception as e:  # noqa
                L("export_err", e)
            fbx = find_fbx(asset_name)
        L("fbx_mb", round(os.path.getsize(fbx) / 1048576.0, 2) if fbx else 0)
        if fbx:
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
            except Exception as ex:  # noqa
                OUT.setdefault("nanite_toggle_err", str(ex))
            it = unreal.AssetImportTask()
            it.set_editor_property("filename", fbx)
            it.set_editor_property("destination_path", DEST)
            it.set_editor_property("destination_name", dst_name)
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
    sm = unreal.load_asset(dst)
    L("sm", sm is not None)
    if not sm:
        continue
    if flat_mat:
        try:
            mats = sm.get_editor_property("static_materials")
            if len(mats) == 0:
                mats = [unreal.StaticMaterial()]
            mats[0].material_interface = flat_mat
            sm.set_editor_property("static_materials", mats)
            L("mat", "flat")
        except Exception as e:  # noqa
            L("mat_err", e)
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(sm, False)
        L("saved", "1")
    except Exception as e:  # noqa
        L("save_err", e)
    try:
        shape = unreal.ScriptCollisionShapeType.BOX
        n = unreal.StaticMeshEditorSubsystem().add_simple_collisions(sm, shape)
        L("simple_collision", n)
    except Exception as e:  # noqa
        L("collision_err", e)

# ---------------- PCG graph ----------------
graph = unreal.load_asset("/Game/PCG/PCG_Trees")
OUT["graph"]["loaded"] = graph is not None
if graph:
    nodes = list(graph.get_editor_property("nodes"))
    sampler = dens = spawn = None
    for n in nodes:
        s = n.get_editor_property("settings_interface")
        cn = s.get_class().get_name() if s else ""
        if "SurfaceSampler" in cn:
            sampler = n
        elif "DensityFilter" in cn:
            dens = n
        elif "StaticMeshSpawner" in cn:
            spawn = n
    OUT["graph"]["found"] = [str(sampler), str(dens), str(spawn)]

    # sampler: 1 tree per 100 m^2 raw, then density filter keeps 30 %
    ss = sampler.get_editor_property("settings_interface")
    ss.set_editor_property("points_per_squared_meter", 0.01)
    ss.set_editor_property("point_extents", unreal.Vector(100.0, 100.0, 2000.0))
    ss.set_editor_property("looseness", 1.0)
    ss.set_editor_property("unbounded", False)
    ss.set_editor_property("seed", 20261125)
    ds = dens.get_editor_property("settings_interface")
    ds.set_editor_property("lower_bound", 0.30)
    ds.set_editor_property("upper_bound", 1.0)
    ds.set_editor_property("invert_filter", False)

    sps = spawn.get_editor_property("settings_interface")
    try:
        sps.set_mesh_selector_type(unreal.PCGMeshSelectorWeighted)
        OUT["graph"]["selector_type"] = "set"
    except Exception as e:  # noqa
        OUT["graph"]["selector_err"] = str(e)
    sel = sps.get_editor_property("mesh_selector_parameters")
    if sel is None:
        sel = sps.get_editor_property("mesh_selector_instance")
    OUT["graph"]["selector"] = str(sel)
    OUT["api"]["sel_dir"] = [x for x in dir(sel) if not x.startswith("_")][:60] if sel else []
    OUT["api"]["entry_dir"] = [x for x in dir(unreal.PCGMeshSelectorWeightedEntry()) if not x.startswith("_")][:60]
    OUT["api"]["desc_dir"] = [x for x in dir(unreal.FPCGSoftISMComponentDescriptor()) if not x.startswith("_")][:80]

    entries = []
    weights = [4, 3, 2, 1]
    idx = 0
    for key, _, _ in SPECIES:
        sm = unreal.load_asset(DEST + "/SM_Tree_" + key + "_A")
        if not sm:
            continue
        e = unreal.PCGMeshSelectorWeightedEntry()
        d = e.get_editor_property("descriptor")
        try:
            d.static_mesh = sm
        except Exception as ex:  # noqa
            OUT["graph"].setdefault("static_mesh_err", str(ex))
            try:
                d.set_editor_property("static_mesh", sm)
            except Exception as ex2:  # noqa
                OUT["graph"].setdefault("static_mesh_err2", str(ex2))
        try:
            d.cull_start_distance = 30000
            d.cull_end_distance = 32000
            d.cast_shadow = True
            d.mobility = unreal.ComponentMobility.STATIC
        except Exception as ex:  # noqa
            OUT["graph"].setdefault("desc_err", str(ex))
        e.set_editor_property("descriptor", d)
        e.set_editor_property("weight", weights[idx % 4])
        entries.append(e)
        idx += 1
    try:
        sel.set_editor_property("mesh_entries", entries)
        OUT["graph"]["entries"] = len(entries)
    except Exception as e:  # noqa
        OUT["graph"]["entries_err"] = str(e)

    # edges
    try:
        graph.add_edge(sampler, "Out", dens, "In")
        graph.add_edge(dens, "Out", spawn, "In")
        graph.add_edge(spawn, "Out", graph.get_output_node(), "In")
        OUT["graph"]["edges"] = len(graph.get_all_edges())
    except Exception as e:  # noqa
        OUT["graph"]["edge_err"] = str(e)
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(graph, False)
        OUT["graph"]["saved"] = "1"
    except Exception as e:  # noqa
        OUT["graph"]["save_err"] = str(e)

unreal.log("[W4G] " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/graph_trees.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
