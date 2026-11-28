"""W4 probe: create /Game/PCG/PCG_Trees and inspect the PCG Python surface."""
import unreal
import json
import os

OUT = {}


def step(label, fn):
    try:
        r = fn()
        OUT[label] = str(r)
        unreal.log("[W4PCG] %s = %s" % (label, OUT[label]))
        return r
    except Exception as e:  # noqa
        OUT[label] = "_err: " + str(e)
        unreal.log_error("[W4PCG] %s ERR %s" % (label, e))
        return None


OUT["has_factory"] = hasattr(unreal, "PCGGraphFactory")
OUT["factory_type"] = str(type(unreal.PCGGraphFactory)) if hasattr(unreal, "PCGGraphFactory") else ""
OUT["nodes"] = step("nodes", lambda: [x for x in dir(unreal.PCGGraph) if "node" in x.lower() or "edge" in x.lower()])
OUT["sampler_props"] = step("sampler_props", lambda: [x for x in dir(unreal.PCGSurfaceSamplerSettings) if not x.startswith("_")][:60])
OUT["spawner_props"] = step("spawner_props", lambda: [x for x in dir(unreal.PCGStaticMeshSpawnerSettings) if not x.startswith("_")][:60])
OUT["density_props"] = step("density_props", lambda: [x for x in dir(unreal.PCGDensityFilterSettings) if not x.startswith("_")][:40])
OUT["volume_props"] = step("volume_props", lambda: [x for x in dir(unreal.PCGVolume) if not x.startswith("_")][:40])

# create graph asset
AT = unreal.AssetToolsHelpers.get_asset_tools()
asset = None
try:
    if unreal.EditorAssetLibrary.does_asset_exist("/Game/PCG/PCG_Trees"):
        asset = unreal.load_asset("/Game/PCG/PCG_Trees")
        OUT["graph_existing"] = "loaded"
    else:
        factory = unreal.PCGGraphFactory()
        asset = AT.create_asset("PCG_Trees", "/Game/PCG", unreal.PCGGraph, factory)
        OUT["graph_created"] = str(asset)
except Exception as e:  # noqa
    OUT["graph_create_err"] = str(e)

if asset:
    OUT["graph_class"] = str(asset.get_class().get_name())
    # add nodes
    sampler = step("add_sampler", lambda: asset.add_node_of_type(unreal.PCGSurfaceSamplerSettings))
    dens = step("add_density", lambda: asset.add_node_of_type(unreal.PCGDensityFilterSettings))
    spawn = step("add_spawner", lambda: asset.add_node_of_type(unreal.PCGStaticMeshSpawnerSettings))
    OUT["sampler_node"] = str(sampler)
    OUT["density_node"] = str(dens)
    OUT["spawner_node"] = str(spawn)
    OUT["nodes_after"] = step("nodes_after", lambda: [str(n) for n in asset.get_editor_property("nodes")])
    OUT["input_node"] = str(asset.get_input_node())
    OUT["output_node"] = str(asset.get_output_node())
    step("edge1", lambda: asset.add_edge(sampler, "Out", dens, "In"))
    step("edge2", lambda: asset.add_edge(dens, "Out", spawn, "In"))
    OUT["edges"] = step("edges", lambda: [str(e) for e in asset.get_all_edges()])
    # settings of the nodes
    OUT["sampler_settings"] = str(sampler.get_editor_property("settings_interface"))
    OUT["spawner_settings"] = str(spawn.get_editor_property("settings_interface"))
    OUT["node_dir"] = step("node_dir", lambda: [x for x in dir(spawn) if not x.startswith("_")][:40])

    # mesh selector
    ss = spawn.get_editor_property("settings_interface")
    if ss:
        OUT["mesh_selector"] = step("mesh_selector", lambda: str(ss.get_editor_property("mesh_selector_parameters")))
        OUT["mesh_selector_type"] = step("mesh_selector_type", lambda: str(ss.get_editor_property("mesh_selector_type")))
        OUT["spawner_dir"] = step("spawner_dir", lambda: [x for x in dir(ss) if "mesh" in x.lower() or "selector" in x.lower()])
    step("save", lambda: unreal.EditorAssetLibrary.save_loaded_asset(asset, False))

unreal.log("[W4PCG] JSON " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/pcg_probe.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
