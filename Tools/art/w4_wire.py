"""W4: wire StaticMeshSpawner.Out -> DefaultOutputNode.Out (input pin label is 'Out')."""
import unreal
import json

OUT = {}
graph = unreal.load_asset("/Game/PCG/PCG_Trees")
if graph:
    out = graph.get_output_node()
    spawn = None
    for n in graph.get_editor_property("nodes"):
        s = n.get_editor_property("settings_interface")
        if s and "StaticMeshSpawner" in s.get_class().get_name():
            spawn = n
    try:
        graph.add_edge(spawn, "Out", out, "Out")
        OUT["edge"] = "ok"
    except Exception as e:  # noqa
        OUT["edge_err"] = str(e)
    OUT["edges"] = [str(e) for e in graph.get_all_edges()]
    OUT["save"] = str(unreal.EditorAssetLibrary.save_loaded_asset(graph, False))

unreal.log("[W4WIRE] " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/wire.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
