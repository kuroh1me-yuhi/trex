"""W3 probe 2: correct asset paths, texture sampling settings, tree atlas export, grass material,
engine white/normal fallback textures. Writes build/w3/probe2.json.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=Tools/art/w3_probe2.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/w3/probe2.log
"""
import json
import os
import traceback

import unreal

PROJECT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT + "/build/w3/probe2.json"
MEL = unreal.MaterialEditingLibrary

DATA = {"ok": False, "textures": {}, "engine_textures": {}, "tree": {}, "grass": {},
        "candidates": [], "errors": []}


def log(msg):
    print("W3P2 " + str(msg))
    unreal.log("W3P2 " + str(msg))


def dump_tex(path, export=None):
    tex = unreal.load_asset(path)
    if tex is None:
        return {"path": path, "missing": True}
    out = {"path": path, "class": tex.get_class().get_name()}
    for prop in ("filter", "srgb", "lod_group", "compression_settings", "mip_gen_settings",
                 "max_texture_size", "never_stream", "virtual_texture_streaming",
                 "address_x", "address_y", "defer_compression"):
        try:
            out[prop] = str(tex.get_editor_property(prop))
        except Exception:  # noqa: BLE001
            pass
    for meth in ("blueprint_get_size_x", "blueprint_get_size_y"):
        try:
            out[meth] = int(getattr(tex, meth)())
        except Exception:  # noqa: BLE001
            pass
    if export:
        try:
            os.makedirs(os.path.dirname(export), exist_ok=True)
            task = unreal.AssetExportTask()
            task.object = tex
            task.filename = export
            task.automated = True
            task.replace_identical = True
            task.prompt = False
            try:
                task.exporter = unreal.TextureExporter()
            except Exception:  # noqa: BLE001
                pass
            unreal.Exporter.run_asset_export_task(task)
            out["export"] = export
        except Exception as exc:  # noqa: BLE001
            out["export_error"] = repr(exc)
    return out


def dump_material(mat, tag):
    out = {"tag": tag, "class": mat.get_class().get_name() if mat else None,
           "scalars": {}, "vectors": {}, "textures": {}, "expressions": []}
    if mat is None:
        return out
    for kind, getter in (("scalars", "scalar_parameters"),
                         ("vectors", "vector_parameters"),
                         ("textures", "texture_parameters")):
        try:
            for p in mat.get_editor_property(getter):
                name = str(p.get_editor_property("parameter_name"))
                if kind == "scalars":
                    out[kind][name] = round(float(p.get_editor_property("default_value")), 4)
                elif kind == "vectors":
                    c = p.get_editor_property("default_value")
                    out[kind][name] = [round(c.r, 3), round(c.g, 3), round(c.b, 3)]
                else:
                    tex = p.get_editor_property("texture")
                    out[kind][name] = tex.get_path_name() if tex else None
        except Exception as exc:  # noqa: BLE001
            out[kind + "_error"] = repr(exc)
    try:
        for expr in MEL.get_material_expressions(mat):
            entry = {"class": expr.get_class().get_name()}
            try:
                entry["x"] = int(expr.get_editor_property("material_expression_editor_x"))
                entry["y"] = int(expr.get_editor_property("material_expression_editor_y"))
            except Exception:  # noqa: BLE001
                pass
            cls = entry["class"]
            if "Parameter" in cls:
                try:
                    entry["param"] = str(expr.get_editor_property("parameter_name"))
                except Exception:  # noqa: BLE001
                    pass
            if cls == "MaterialExpressionCustom":
                entry["desc"] = str(expr.get_editor_property("description"))
                entry["code_len"] = len(str(expr.get_editor_property("code")))
            out["expressions"].append(entry)
    except Exception as exc:  # noqa: BLE001
        out["expr_error"] = repr(exc)
    return out


def tex_stats(path):
    out = dump_tex(path)
    if out.get("missing"):
        return out
    return out


def list_candidates():
    names = []
    for root in ("/Game/Environment/Cards", "/Game/Environment/Textures/Leaf",
                 "/Game/Megaplant_Library"):
        try:
            for path in unreal.EditorAssetLibrary.list_assets(root, recursive=True,
                                                             include_folder=False):
                name = path.split("/")[-1].split(".")[0]
                low = name.lower()
                if any(k in low for k in ("tree", "impostor", "canopy", "leaf", "oak", "birch",
                                          "spruce", "pine", "aspen", "maple", "hornbeam")):
                    if any(k in low for k in ("_d", "albedo", "color", "atlas", "impostor")) or \
                            "impostor" in low:
                        names.append(path)
        except Exception as exc:  # noqa: BLE001
            DATA["errors"].append("list %s: %r" % (root, exc))
    return sorted(set(names))


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    ground = "/Game/Environment/Textures/Ground/S50"
    layers = ["meadow:grass_acg_plain_green_02", "weeds:grass_acg_weeds_moss_07",
              "dry:grass_ph_dry_hay", "forest:grass_acg_forest_leaves_020",
              "slope:grass_ph_rocky_meadow", "wet:grass_acg_damp_mossy_037"]
    for item in layers:
        key, slug = item.split(":")
        for suffix in ("_D", "_N", "_ORM"):
            path = "%s/%s/T_%s%s" % (ground, slug, slug, suffix)
            DATA["textures"][key + suffix] = tex_stats(path)
    for path in ("/Game/Environment/Textures/Ground/T_ground_sand_08k_D",
                 "/Game/Environment/Textures/Ground/T_ground_sand_08k_N",
                 "/Game/Environment/Textures/Ground/T_ground_gravel_08k_D"):
        DATA["textures"][path.split("/")[-1]] = tex_stats(path)

    for path in ("/Engine/EngineResources/WhiteSquareTexture",
                 "/Engine/EngineResources/GreySquareTexture",
                 "/Engine/EngineResources/Black",
                 "/Engine/EngineMaterials/DefaultNormalMap",
                 "/Engine/EngineMaterials/FlatNormal",
                 "/Engine/EngineResources/DefaultNormalMap"):
        DATA["engine_textures"][path] = tex_stats(path)

    DATA["tree"]["atlas"] = dump_tex("/Game/Environment/Cards/T_impostor_island_tree_01_D",
                                     PROJECT + "/build/w3/atlas_island_tree_01.png")
    DATA["tree"]["mi"] = {}
    mi = unreal.load_asset("/Game/Environment/Materials/Instances/MI_Impostor_island_tree_01")
    if isinstance(mi, unreal.MaterialInstanceConstant):
        for kind, getter, cast in (("scalars", "scalar_parameter_values", None),
                                   ("vectors", "vector_parameter_values", None),
                                   ("textures", "texture_parameter_values", None)):
            try:
                for v in (mi.get_editor_property(getter) or []):
                    info = v.get_editor_property("parameter_info")
                    name = str(info.get_editor_property("name"))
                    val = v.get_editor_property("parameter_value")
                    if kind == "scalars":
                        DATA["tree"]["mi"].setdefault("scalars", {})[name] = float(val)
                    elif kind == "vectors":
                        DATA["tree"]["mi"].setdefault("vectors", {})[name] = [
                            round(val.r, 3), round(val.g, 3), round(val.b, 3)]
                    else:
                        DATA["tree"]["mi"].setdefault("textures", {})[name] = \
                            val.get_path_name() if val else None
            except Exception as exc:  # noqa: BLE001
                DATA["errors"].append("mi %s: %r" % (kind, exc))

    DATA["candidates"] = list_candidates()

    DATA["grass"] = dump_material(
        unreal.load_asset("/Game/Realistic/Materials/S28/M_S28_grass_medium_01"), "grass")
    DATA["ground"] = dump_material(
        unreal.load_asset("/Game/Environment/Materials/M_GroundTerrain_S50"), "ground")
    # only the parameter list is large; keep expressions trimmed
    DATA["ground"]["expressions"] = DATA["ground"]["expressions"][:40]

    DATA["ok"] = not DATA["errors"]
    with open(OUT, "w", encoding="utf-8") as fh:
        json.dump(DATA, fh, indent=1, ensure_ascii=False)
    log("wrote " + OUT)


main()
