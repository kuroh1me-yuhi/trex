"""W4: print PCG pin labels so the output edge can be wired."""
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


    def pins(node):
        rows = []
        for key in ("input_pins", "output_pins"):
            try:
                arr = node.get_editor_property(key)
                for p in arr:
                    pr = p.get_editor_property("properties")
                    rows.append([key, str(pr.label), str(pr.allowed_types)])
            except Exception as e:  # noqa
                rows.append([key, "ERR " + str(e)])
        return rows

    OUT["out_pins"] = pins(out) if out else []
    OUT["spawn_pins"] = pins(spawn) if spawn else []
    OUT["sampler_pins"] = pins(
        next((n for n in graph.get_editor_property("nodes")
              if "SurfaceSampler" in n.get_editor_property("settings_interface").get_class().get_name()), None))

unreal.log("[W4PINS] " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/pins.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
