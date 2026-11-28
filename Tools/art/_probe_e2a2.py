"""E2a probe 2: full M_Ground graph + connections, texture import conventions, HDRI cube props."""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT_DIR + "/build/e2a/probe2.json"
DATA = {"errors": []}
MEL = unreal.MaterialEditingLibrary


def log(msg):
    print("E2A-PROBE2 " + str(msg))


def list_assets(path, recursive=True):
    return sorted(set(unreal.EditorAssetLibrary.list_assets(path, recursive=recursive, include_folder=False) or []))


def tex_props(tex):
    out = {}
    for prop in ("srgb", "compression_settings", "lod_group", "texture_group", "never_stream",
                 "address_x", "address_y", "filter", "sampler_type", "is_virtual", "max_texture_size",
                 "lod_bias", "defer_compression", "virtual_texture_streaming", "flip_green_channel",
                 "num_mips", "compression_no_alpha", "has_alpha_channel", "pad_to_power_of_two",
                 "use_legacy_gamma", "srgb_flag_deprecated", "lod_group_deprecated"):
        try:
            value = tex.get_editor_property(prop)
            out[prop] = str(value) if not isinstance(value, (int, float, bool)) else value
        except Exception:  # noqa: BLE001
            pass
    try:
        out["size"] = "%dx%d" % (tex.blueprint_get_size_x(), tex.blueprint_get_size_y())
    except Exception:  # noqa: BLE001
        pass
    out["class"] = tex.get_class().get_name()
    try:
        out["source"] = str(tex.get_editor_property("asset_import_data").get_first_filename())
    except Exception:  # noqa: BLE001
        pass
    return out


def graph_with_links(mat):
    nodes = {}
    for expr in MEL.get_material_expressions(mat):
        key = expr.get_name()
        info = {"class": expr.get_class().get_name(), "pos": None}
        try:
            info["pos"] = [int(expr.get_editor_property("material_expression_editor_x")),
                           int(expr.get_editor_property("material_expression_editor_y"))]
        except Exception:  # noqa: BLE001
            pass
        for prop in ("parameter_name", "texture", "r", "g", "b", "a", "const_b", "desc", "code",
                     "sampler_type", "period", "fractional_part", "parameter_name", "value"):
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
        nodes[key] = info
    links = []
    try:
        for expr in MEL.get_material_expressions(mat):
            for src_out in ("", "R", "G", "B", "A", "RG", "RGB", "RGBA", "XY", "XYZ"):
                try:
                    inputs = MEL.get_inputs_for_material_expression(mat, expr, src_out) or []
                except Exception:  # noqa: BLE001
                    continue
                for dst in inputs:
                    links.append([expr.get_name(), src_out, dst.get_name()])
    except Exception as exc:  # noqa: BLE001
        DATA["errors"].append("links %r" % exc)
    props = {}
    try:
        for prop in MEL.get_material_properties(mat) or []:
            props[str(prop)] = True
    except Exception as exc:  # noqa: BLE001
        DATA["errors"].append("matprops %r" % exc)
    return nodes, links, props


def main():
    # ---- M_Ground / M_GroundLegacy full graph ---------------------------------
    for name in ("M_Ground", "M_GroundLegacy", "M_HDRI_Sky"):
        path = "/Game/Art/Materials/" + name if name != "M_HDRI_Sky" else "/Game/Realistic/HDRI/" + name
        mat = unreal.load_asset(path)
        if not isinstance(mat, unreal.Material):
            DATA[name] = {"missing": path}
            continue
        nodes, links, props = graph_with_links(mat)
        DATA[name] = {"path": path, "nodes": nodes, "links": links, "properties": props}
        log("%s nodes=%d links=%d props=%s" % (name, len(nodes), len(links), props))

    # ---- existing ground texture conventions ----------------------------------
    tex_dirs = ["/Game/Realistic/Materials/HD/Textures", "/Game/Realistic/Materials/S28/Textures",
                "/Game/Realistic/Materials/S29/Textures", "/Game/Realistic/HDRI"]
    DATA["textures"] = {}
    for path in tex_dirs:
        for asset_path in list_assets(path, recursive=False):
            asset = unreal.load_asset(asset_path)
            if isinstance(asset, unreal.Texture):
                DATA["textures"][asset_path] = tex_props(asset)

    # any texture anywhere that is a cube
    DATA["hdri_all"] = {}
    for asset_path in list_assets("/Game/Realistic/HDRI"):
        asset = unreal.load_asset(asset_path)
        if isinstance(asset, unreal.Texture):
            DATA["hdri_all"][asset_path] = tex_props(asset)

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=1, ensure_ascii=False)
    log("wrote " + OUT)


try:
    main()
except Exception:  # noqa: BLE001
    DATA["errors"].append("fatal\n" + traceback.format_exc())
    log("PROBE2_FAIL " + traceback.format_exc())
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=1, ensure_ascii=False)
unreal.SystemLibrary.quit_editor()
