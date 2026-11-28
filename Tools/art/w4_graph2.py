"""W4: diagnose/repair the PCG_Trees output edge."""
import unreal
import json

OUT = {}
graph = unreal.load_asset("/Game/PCG/PCG_Trees")
OUT["graph"] = str(graph)
if graph:
    out = graph.get_output_node()
    OUT["output"] = str(out)
    OUT["nodes"] = [str(n) for n in graph.get_editor_property("nodes")]
    OUT["edges"] = [str(e) for e in graph.get_all_edges()]
    if out:
        try:
            OUT["out_inputs"] = [str(p.get_editor_property("label")) for p in out.get_input_pins()]
        except Exception as e:  # noqa
            OUT["pins_err"] = str(e)
        try:
            OUT["out_dir"] = [x for x in dir(out) if "pin" in x.lower()][:20]
        except Exception:
            pass
        spawn = None
        for n in graph.get_editor_property("nodes"):
            s = n.get_editor_property("settings_interface")
            if s and "StaticMeshSpawner" in s.get_class().get_name():
                spawn = n
        if spawn:
            for label in ("Out", "Output", "Spawned"):
                try:
                    graph.add_edge(spawn, label, out, "In")
                    OUT["edge_added"] = label
                    break
                except Exception as e:  # noqa
                    OUT.setdefault("edge_err", []).append(label + ": " + str(e))
    OUT["edges_after"] = [str(e) for e in graph.get_all_edges()]
    OUT["save"] = str(unreal.EditorAssetLibrary.save_loaded_asset(graph, False))

unreal.log("[W4GRAPH2] " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/graph2.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
