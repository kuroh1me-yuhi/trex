"""W4: convert all 4 Megaplant species via GLB (fast) + finish PCG_Trees graph."""
import unreal
import json
import os
import time

OUT = {"trees": [], "graph": {}}
AT = unreal.AssetToolsHelpers.get_asset_tools()
SME = unreal.StaticMeshEditorSubsystem()
DEST = "/Game/PCG/Trees"
FLAT_MAT = "/Game/PCG/Trees/M_Tree_Flat"
GLB_DIR = "E:/gameset/build/w4/glb"
os.makedirs(GLB_DIR, exist_ok=True)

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
flat_mat = unreal.load_asset(FLAT_MAT)

for key, asset_name, src in SPECIES:
    row = {"species": key}
    OUT["trees"].append(row)

    def L(k, v):
        row[k] = str(v)
        unreal.log("[W4ALL] %s.%s = %s" % (key, k, v))

    dst_name = "SM_Tree_" + key + "_A"
    dst = DEST + "/" + dst_name
    glb = os.path.join(GLB_DIR, asset_name + ".glb")

    # export every species through GLB; the FBX/Interchange path hangs on PVE trees
    mesh = unreal.load_asset(src)
    if mesh and not os.path.exists(glb):
        task = unreal.AssetExportTask()
        task.set_editor_property("object", mesh)
        task.set_editor_property("filename", glb)
        task.set_editor_property("automated", True)
        task.set_editor_property("replace_identical", True)
        task.set_editor_property("prompt", False)
        task.set_editor_property("exporter", unreal.GLTFSkeletalMeshExporter())
        t0 = time.time()
        try:
            ok = unreal.Exporter.run_asset_export_task(task)
            L("export", ok)
        except Exception as e:  # noqa
            L("export_err", e)
        L("export_sec", round(time.time() - t0, 1))
    L("glb_mb", round(os.path.getsize(glb) / 1048576.0, 2) if os.path.exists(glb) else 0)

    if os.path.exists(glb):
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
        it.set_editor_property("filename", glb)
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
            L("import", "ok")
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
        L("verts", SME.get_number_verts(sm, 0))
        L("lods", SME.get_lod_count(sm))
        b = sm.get_bounds()
        L("bbox_m", [round(b.box_extent.x * 0.02, 1), round(b.box_extent.y * 0.02, 1),
                     round(b.box_extent.z * 0.02, 1)])
        n = SME.add_simple_collisions(sm, unreal.ScriptCollisionShapeType.BOX)
        L("simple_collision", n)
    except Exception as e:  # noqa
        L("stat_err", e)
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(sm, False)
        L("saved", "1")
    except Exception as e:  # noqa
        L("save_err", e)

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
    OUT["graph"]["nodes_found"] = [str(sampler), str(dens), str(spawn)]
    if sampler and dens and spawn:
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
        except Exception as e:  # noqa
            OUT["graph"]["selector_err"] = str(e)
        sel = sps.get_editor_property("mesh_selector_parameters")
        if sel is None:
            sel = sps.get_editor_property("mesh_selector_instance")
        OUT["graph"]["selector"] = str(sel)
        entries = []
        weights = [4, 3, 2, 1]
        for i, (key, _, _) in enumerate(SPECIES):
            sm = unreal.load_asset(DEST + "/SM_Tree_" + key + "_A")
            if not sm:
                continue
            e = unreal.PCGMeshSelectorWeightedEntry()
            d = e.get_editor_property("descriptor")
            try:
                d.static_mesh = sm
            except Exception as ex:  # noqa
                try:
                    d.set_editor_property("static_mesh", sm)
                except Exception as ex2:  # noqa
                    OUT["graph"].setdefault("mesh_err", str(ex) + " / " + str(ex2))
            try:
                d.cull_start_distance = 30000
                d.cull_end_distance = 32000
                d.cast_shadow = True
                d.mobility = unreal.ComponentMobility.STATIC
            except Exception as ex:  # noqa
                OUT["graph"].setdefault("desc_err", str(ex))
            e.set_editor_property("descriptor", d)
            e.set_editor_property("weight", weights[i])
            entries.append(e)
        try:
            sel.set_editor_property("mesh_entries", entries)
            OUT["graph"]["entries"] = len(entries)
        except Exception as e:  # noqa
            OUT["graph"]["entries_err"] = str(e)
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

unreal.log("[W4ALL] " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/all_trees.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
