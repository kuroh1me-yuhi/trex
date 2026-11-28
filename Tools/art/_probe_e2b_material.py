"""E2b probe 1: exactly what is inside M_VegCard_Master today.

Read-only. Goal: stop guessing about the atlas UV path.
  * full node list with class / parameter name / texture / key props
  * per-node input connections (who feeds UVs, who feeds OpacityMask)
  * what the material property outputs are wired to
  * MI_baked_* overrides (AtlasCols/Rows/Index real values)
  * texture mip settings for all 28 card maps

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
    -ExecutePythonScript=Tools/art/_probe_e2b_material.py -unattended -nullrhi -nosplash -stdout
"""
import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT_DIR + "/build/e2b/probe_material.json"
os.makedirs(os.path.dirname(OUT), exist_ok=True)

MEL = unreal.MaterialEditingLibrary
D = {"errors": [], "mel": [m for m in dir(MEL) if not m.startswith("_")]}


def safe(fn, default=None):
    try:
        return fn()
    except Exception as exc:  # noqa: BLE001
        return "ERR:" + str(exc)[:120]


mat = unreal.load_asset("/Game/Environment/Materials/M_VegCard_Master")
D["mat_loaded"] = mat is not None
if mat is not None:
    D["mat"] = {
        "path": mat.get_path_name(),
        "blend_mode": safe(lambda: str(mat.get_editor_property("blend_mode"))),
        "two_sided": safe(lambda: bool(mat.get_editor_property("two_sided"))),
        "clip": safe(lambda: float(mat.get_editor_property("opacity_mask_clip_value"))),
        "shading_model": safe(lambda: str(mat.get_editor_property("shading_model"))),
        "used_with_static_mesh": safe(lambda: bool(mat.get_editor_property("used_with_static_mesh"))),
        "used_with_instanced_static_meshes": safe(
            lambda: bool(mat.get_editor_property("used_with_instanced_static_meshes"))),
        "used_with_skeletal_mesh": safe(lambda: bool(mat.get_editor_property("used_with_skeletal_mesh"))),
    }
    nodes = []
    by_name = {}
    for expr in MEL.get_material_expressions(mat):
        cls = str(expr.get_class().get_name())
        name = str(expr.get_name())
        entry = {"name": name, "class": cls}
        for prop in ("parameter_name", "texture", "coordinate_index", "sampler_type",
                     "default_value", "code", "output_type", "description", "r", "g", "b", "a",
                     "const_r", "const_g", "const_b", "input_name"):
            if hasattr(expr, prop):
                entry[prop] = safe(lambda p=prop: str(expr.get_editor_property(p)))
        # incoming connections
        ins = {}
        for pin in safe(lambda: [str(n) for n in MEL.get_material_expression_input_names(expr)], []) or []:
            src = safe(lambda p=pin: MEL.get_input_connection(expr, p))
            if src is not None and not isinstance(src, str):
                try:
                    ins[pin] = src.get_name()
                except Exception:  # noqa: BLE001
                    ins[pin] = "noname"
            else:
                ins[pin] = None
        entry["inputs"] = ins
        outs = safe(lambda: [str(n) for n in MEL.get_material_expression_output_names(expr)], []) or []
        entry["outputs"] = outs
        nodes.append(entry)
        by_name[name] = entry
    D["nodes"] = nodes
    D["node_count"] = len(nodes)
    # material property outputs
    props = {}
    for prop in ("MP_BASE_COLOR", "MP_OPACITY_MASK", "MP_NORMAL", "MP_ROUGHNESS",
                 "MP_WORLD_POSITION_OFFSET", "MP_EMISSIVE_COLOR", "MP_OPACITY",
                 "MP_METALLIC", "MP_SPECULAR"):
        target = getattr(unreal.MaterialProperty, prop, None)
        if target is None:
            continue
        src = safe(lambda t=target: MEL.get_material_property_input_node(mat, t))
        props[prop] = None if src is None or isinstance(src, str) else str(src.get_name())
    D["property_inputs"] = props
    # who feeds each texture sample's UVs
    samples = {}
    for entry in nodes:
        if "TextureSample" in entry["class"] or "TextureObject" in entry["class"]:
            samples[entry.get("parameter_name") or entry["name"]] = entry["inputs"]
    D["samples"] = samples
    D["custom_nodes"] = [n for n in nodes if n["class"] == "MaterialExpressionCustom"]

# ---- MI overrides --------------------------------------------------------------
inst_dir = "/Game/Environment/Materials/Instances"
mis = {}
for path in unreal.EditorAssetLibrary.list_assets(inst_dir, recursive=False, include_folder=False):
    name = path.split("/")[-1].split(".")[0]
    if not name.startswith("MI_baked"):
        continue
    mi = unreal.load_asset(path)
    if mi is None:
        mis[name] = "load failed"
        continue
    row = {"parent": safe(lambda: str(mi.get_editor_property("parent").get_path_name()))}
    vals = {}
    for prop in ("scalar", "vector", "texture"):
        try:
            params = mi.get_editor_property(prop + "_parameter_values")
        except Exception as exc:  # noqa: BLE001
            row[prop] = "ERR:" + str(exc)[:60]
            continue
        items = []
        for item in params or []:
            pname = safe(lambda: str(item.get_editor_property("parameter_info").get_editor_property("name")))
            try:
                value = str(item.get_editor_property("parameter_value"))
            except Exception as exc:  # noqa: BLE001
                value = "ERR:" + str(exc)[:60]
            items.append([pname, value])
        vals[prop] = items
    row["overrides"] = vals
    mis[name] = row
D["instances"] = mis

# ---- texture settings ----------------------------------------------------------
tex = {}
for suffix in ("D", "A", "N", "B"):
    for path in unreal.EditorAssetLibrary.list_assets("/Game/Environment/Cards", recursive=False,
                                                      include_folder=False):
        name = path.split("/")[-1].split(".")[0]
        if not name.startswith("T_baked_") or not name.endswith("_" + suffix):
            continue
        t = unreal.load_asset(path)
        if t is None:
            continue
        info = {}
        for prop in ("srgb", "compression_settings", "compression_no_alpha", "filter",
                      "mip_gen_settings", "lod_group", "never_stream", "max_texture_size",
                      "address_x", "address_y", "virtual_texture_streaming"):
            info[prop] = safe(lambda p=prop: str(t.get_editor_property(p)))
        tex[name] = info
D["textures"] = tex

with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=1, ensure_ascii=False)
unreal.log("E2B_PROBE wrote " + OUT)
unreal.SystemLibrary.quit_editor()
