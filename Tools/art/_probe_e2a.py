"""E2a probe: dump the existing ground/HDRI/MPC contracts before touching anything.

Read-only. Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=Tools/art/_probe_e2a.py \
      -unattended -nullrhi -nosplash -stdout
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT_DIR + "/build/e2a/probe.json"
DATA = {"errors": []}


def log(msg):
    print("E2A-PROBE " + str(msg))


def safe(fn, label, *a, **kw):
    try:
        return fn(*a, **kw)
    except Exception as exc:  # noqa: BLE001
        DATA["errors"].append("%s: %r" % (label, exc))
        log("ERR %s: %r" % (label, exc))
        return None


def list_assets(path):
    return sorted(set(unreal.EditorAssetLibrary.list_assets(path, recursive=False, include_folder=False) or []))


def material_has_foliage(mat):
    return None


def mat_props(mat):
    out = {}
    for prop in ("blend_mode", "two_sided", "opacity_mask_clip_value", "shading_model",
                 "material_domain", "blendable_location", "used_with_static_mesh",
                 "used_with_instanced_static_meshes", "used_with_skeletal_mesh",
                 "used_with_landscape", "used_with_particle_sprites", "cast_dynamic_shadow_as_masked",
                 "dithered_lod_transition", "tangent_space_normal", "use_material_attributes"):
        try:
            value = mat.get_editor_property(prop)
            out[prop] = str(value) if not isinstance(value, (int, float, bool)) else value
        except Exception:  # noqa: BLE001
            pass
    return out


def mat_graph(mat):
    nodes = []
    for expr in unreal.MaterialEditingLibrary.get_material_expressions(mat):
        info = {"class": expr.get_class().get_name(), "name": expr.get_name()}
        for prop in ("parameter_name", "texture", "r", "g", "b", "a", "const_b", "desc", "code",
                     "sampler_type", "period", "fractional_part"):
            try:
                value = expr.get_editor_property(prop)
            except Exception:  # noqa: BLE001
                continue
            if value is None:
                continue
            if hasattr(value, "get_path_name"):
                value = value.get_path_name()
            if isinstance(value, (str, int, float, bool)):
                info[prop] = value
        # inputs
        try:
            info["inputs"] = [str(n) for n in unreal.MaterialEditingLibrary.get_material_expression_input_names(expr)]
        except Exception:  # noqa: BLE001
            pass
        nodes.append(info)
    return nodes


def mi_params(mic):
    out = {"textures": {}, "scalars": {}, "vectors": {}, "switches": {}, "static": {}, "font": {}}
    try:
        for v in (mic.get_editor_property("texture_parameter_values") or []):
            info = v.get_editor_property("parameter_info")
            tex = v.get_editor_property("parameter_value")
            out["textures"][str(info.get_editor_property("name"))] = tex.get_path_name() if tex else None
    except Exception as exc:  # noqa: BLE001
        DATA["errors"].append("mi tex %s" % exc)
    for key, prop, sub in (("scalars", "scalar_parameter_values", "parameter_value"),
                           ("vectors", "vector_parameter_values", "parameter_value"),
                           ("switches", "static_switch_parameter_values", "parameter_value"),
                           ("font", "font_parameter_values", "parameter_value")):
        try:
            for v in (mic.get_editor_property(prop) or []):
                info = v.get_editor_property("parameter_info")
                val = v.get_editor_property(sub)
                out[key][str(info.get_editor_property("name"))] = str(val)
        except Exception as exc:  # noqa: BLE001
            DATA["errors"].append("mi %s %s" % (key, exc))
    return out


def tex_props(tex):
    out = {}
    names = ["srgb", "compression_settings", "lod_group", "texture_group", "never_stream",
             "address_x", "address_y", "filter", "sampler_type", "is_virtual", "rgb_curve",
             "compression_no_alpha", "max_texture_size", "lod_bias", "defer_compression",
             "virtual_texture_streaming", "flip_green_channel", "lod_on_demand", "num_mips"]
    for prop in names:
        try:
            value = tex.get_editor_property(prop)
            out[prop] = str(value) if not isinstance(value, (int, float, bool)) else value
        except Exception:  # noqa: BLE001
            pass
    try:
        out["size"] = "%dx%d" % (tex.blueprint_get_size_x(), tex.blueprint_get_size_y())
    except Exception:  # noqa: BLE001
        pass
    try:
        out["has_alpha"] = tex.get_editor_property("has_alpha_channel")
    except Exception:  # noqa: BLE001
        pass
    return out


def main():
    DATA["engine"] = str(unreal.SystemLibrary.get_engine_version())

    # --- existing material tree -------------------------------------------------
    mats = {}
    for path in ("/Game/Art/Materials", "/Game/Realistic/Materials/S28", "/Game/Realistic/Materials/S29",
                 "/Game/Realistic/HDRI", "/Game/Realistic/Materials/HD", "/Game/Environment"):
        entry = {"exists": unreal.EditorAssetLibrary.does_directory_exist(path), "assets": []}
        if entry["exists"]:
            for asset_path in list_assets(path):
                asset = safe(unreal.load_asset, "load " + asset_path, asset_path)
                entry["assets"].append({
                    "path": asset_path,
                    "class": asset.get_class().get_name() if asset else "?",
                })
        mats[path] = entry
    DATA["dirs"] = mats

    # --- MI_GroundTerrain -------------------------------------------------------
    for name in ("MI_GroundTerrain", "MI_GroundTerrain4K", "MI_GroundTerrain8K", "MI_GroundTerrainLegacy",
                 "MI_Ground"):
        mic = safe(unreal.load_asset, "load " + name, "/Game/Art/Materials/" + name)
        if isinstance(mic, unreal.MaterialInstanceConstant):
            DATA[name] = {
                "parent": mic.get_editor_property("parent").get_path_name()
                if mic.get_editor_property("parent") else None,
                "params": mi_params(mic),
            }
            log("MI %s parent=%s" % (name, DATA[name]["parent"]))

    # --- M_Ground graph --------------------------------------------------------
    for name in ("M_Ground", "M_GroundLegacy", "M_Master"):
        mat = safe(unreal.load_asset, "load " + name, "/Game/Art/Materials/" + name)
        if isinstance(mat, unreal.Material):
            DATA[name] = {"props": mat_props(mat), "graph": mat_graph(mat)}
            log("M %s nodes=%d" % (name, len(DATA[name]["graph"])))

    # --- HDRI ------------------------------------------------------------------
    for path in ("/Game/Realistic/HDRI/T_HDRI_KiaraDusk_8K", "/Game/Realistic/HDRI/M_HDRI_Sky"):
        asset = safe(unreal.load_asset, "load " + path, path)
        if asset is None:
            continue
        if isinstance(asset, unreal.Texture2D):
            DATA["hdri_tex"] = {"path": path, "props": tex_props(asset)}
            log("TEX %s %s" % (path, DATA["hdri_tex"]["props"].get("size")))
        elif isinstance(asset, unreal.Material):
            DATA["hdri_mat"] = {"path": path, "props": mat_props(asset), "graph": mat_graph(asset)}
            log("MAT %s nodes=%d" % (path, len(DATA["hdri_mat"]["graph"])))

    # --- MPC -------------------------------------------------------------------
    found = []
    for root in ("/Game", "/Game/Art", "/Game/Realistic"):
        for asset_path in list_assets(root):
            if "ParameterCollection" in asset_path:
                found.append(asset_path)
    DATA["mpc_candidates"] = sorted(set(found))

    # --- engine ini renderer bits ----------------------------------------------
    try:
        DATA["rhi"] = str(unreal.SystemLibrary.get_rhi_name())
    except Exception:  # noqa: BLE001
        pass

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=1, ensure_ascii=False)
    log("wrote " + OUT)
    log("PROBE_OK errors=%d" % len(DATA["errors"]))


try:
    main()
except Exception:  # noqa: BLE001
    DATA["errors"].append("fatal\n" + traceback.format_exc())
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=1, ensure_ascii=False)
    log("PROBE_FAIL " + traceback.format_exc())
unreal.SystemLibrary.quit_editor()
