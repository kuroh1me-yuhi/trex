"""W4: create and save /Game/PCG/PCG_Trees (Surface Sampler -> Density Filter -> Static Mesh Spawner)."""
import unreal
import json

OUT = {}
AT = unreal.AssetToolsHelpers.get_asset_tools()
DEST = "/Game/PCG/Trees"
PATH = "/Game/PCG/PCG_Trees"

graph = unreal.load_asset(PATH)
if graph is None:
    factory = unreal.PCGGraphFactory()
    graph = AT.create_asset("PCG_Trees", "/Game/PCG", unreal.PCGGraph, factory)
OUT["graph"] = str(graph)

if graph:
    # clean re-create: remove every authoring node except the input/output nodes
    for n in list(graph.get_editor_property("nodes")):
        try:
            graph.remove_node(n)
        except Exception:
            pass
    out = graph.get_output_node()
    sampler = graph.add_node_of_type(unreal.PCGSurfaceSamplerSettings)[0]
    dens = graph.add_node_of_type(unreal.PCGDensityFilterSettings)[0]
    spawn = graph.add_node_of_type(unreal.PCGStaticMeshSpawnerSettings)[0]
    OUT["nodes"] = [str(sampler), str(dens), str(spawn)]

    ss = sampler.get_editor_property("settings_interface")
    ss.set_editor_property("points_per_squared_meter", 0.01)
    ss.set_editor_property("point_extents", unreal.Vector(100.0, 100.0, 2000.0))
    ss.set_editor_property("looseness", 1.0)
    ss.set_editor_property("unbounded", False)
    ss.set_editor_property("seed", 20261125)
    ds = dens.get_editor_property("settings_interface")
    ds.set_editor_property("lower_bound", 0.30)
    ds.set_editor_property("upper_bound", 1.0)

    sps = spawn.get_editor_property("settings_interface")
    sps.set_mesh_selector_type(unreal.PCGMeshSelectorWeighted)
    sel = sps.get_editor_property("mesh_selector_parameters") or sps.get_editor_property(
        "mesh_selector_instance")
    SPECIES = [
        "English_Oak", "Silver_Birch", "Norway_Spruce", "European_Aspen"]
    weights = [4, 3, 2, 1]
    entries = []
    for i, key in enumerate(SPECIES):
        sm = unreal.load_asset(DEST + "/SM_Tree_" + key + "_A")
        e = unreal.PCGMeshSelectorWeightedEntry()
        d = e.get_editor_property("descriptor")
        try:
            d.static_mesh = sm
        except Exception as ex:  # noqa
            d.set_editor_property("static_mesh", sm)
        try:
            d.cull_start_distance = 30000
            d.cull_end_distance = 32000
            d.cast_shadow = True
            d.mobility = unreal.ComponentMobility.STATIC
        except Exception as ex:  # noqa
            OUT.setdefault("desc_err", str(ex))
        e.set_editor_property("descriptor", d)
        e.set_editor_property("weight", weights[i])
        entries.append(e)
    sel.set_editor_property("mesh_entries", entries)
    OUT["entries"] = len(entries)

    graph.add_edge(sampler, "Out", dens, "In")
    graph.add_edge(dens, "Out", spawn, "In")
    graph.add_edge(spawn, "Out", out, "In")
    OUT["edges"] = len(graph.get_all_edges())
    OUT["save"] = str(unreal.EditorAssetLibrary.save_loaded_asset(graph, False))
    OUT["nodes_after"] = len(graph.get_editor_property("nodes"))

unreal.log("[W4GRAPH] " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/make_graph.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
