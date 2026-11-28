"""W3 probe: ground material graph/params, texture sampling settings, tree atlases, grass material.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=Tools/art/w3_probe.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/w3/probe.log
"""
import json
import os
import traceback

import unreal

PROJECT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT + "/build/w3/probe.json"
MEL = unreal.MaterialEditingLibrary
AR = unreal.AssetRegistryHelpers.get_asset_registry()

DATA = {"ok": False, "ground": {}, "mi": {}, "textures": {}, "tree": {}, "grass": {},
        "project": {}, "errors": []}


def log(msg):
    print("W3_PROBE " + str(msg))
    unreal.log("W3_PROBE " + str(msg))


def safe(fn, *a, **kw):
    try:
        return fn(*a, **kw)
    except Exception as exc:  # noqa: BLE001
        return {"__error__": repr(exc)}


def expr_xy(expr):
    try:
        return (int(expr.get_editor_property("material_expression_editor_x")),
                int(expr.get_editor_property("material_expression_editor_y")))
    except Exception:  # noqa: BLE001
        return (None, None)


def dump_material_params(mat):
    out = {"class": mat.get_class().get_name() if mat else None,
           "scalars": {}, "vectors": {}, "textures": {}}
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
    return out


def dump_mi(path):
    mi = unreal.load_asset(path)
    if not isinstance(mi, unreal.MaterialInstanceConstant):
        return {"error": "not MI: %s" % path}
    out = {"parent": None, "scalars": {}, "vectors": {}, "textures": {}}
    parent = mi.get_editor_property("parent")
    out["parent"] = parent.get_path_name() if parent else None
    for value in (mi.get_editor_property("scalar_parameter_values") or []):
        info = value.get_editor_property("parameter_info")
        out["scalars"][str(info.get_editor_property("name"))] = round(
            float(value.get_editor_property("parameter_value")), 4)
    for value in (mi.get_editor_property("vector_parameter_values") or []):
        info = value.get_editor_property("parameter_info")
        c = value.get_editor_property("parameter_value")
        out["vectors"][str(info.get_editor_property("name"))] = [
            round(c.r, 3), round(c.g, 3), round(c.b, 3)]
    for value in (mi.get_editor_property("texture_parameter_values") or []):
        info = value.get_editor_property("parameter_info")
        tex = value.get_editor_property("parameter_value")
        out["textures"][str(info.get_editor_property("name"))] = tex.get_path_name() if tex else None
    return out


def dump_tex(path, export=None):
    tex = unreal.load_asset(path)
    if tex is None:
        return {"path": path, "missing": True}
    out = {"path": path}
    props = {
        "filter": "filter",
        "srgb": "srgb",
        "lod_group": "lod_group",
        "compression_settings": "compression_settings",
        "mip_gen_settings": "mip_gen_settings",
        "max_texture_size": "max_texture_size",
        "never_stream": "never_stream",
        "virtual_texture_streaming": "virtual_texture_streaming",
        "address_x": "address_x",
        "address_y": "address_y",
    }
    for key, prop in props.items():
        try:
            value = tex.get_editor_property(prop)
            out[key] = str(value)
        except Exception:  # noqa: BLE001
            pass
    for bx, by in (("blueprint_get_size_x", "blueprint_get_size_y"),):
        try:
            out["size_x"] = int(getattr(tex, bx)())
            out["size_y"] = int(getattr(tex, by)())
        except Exception:  # noqa: BLE001
            try:
                out["size_x"] = int(tex.get_editor_property("blueprint_width"))
            except Exception:  # noqa: BLE001
                pass
    if export:
        try:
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


def ground():
    path = "/Game/Environment/Materials/M_GroundTerrain_S50"
    mat = unreal.load_asset(path)
    g = {"material": dump_material_params(mat)}
    exprs = []
    for expr in MEL.get_material_expressions(mat):
        x, y = expr_xy(expr)
        cls = expr.get_class().get_name()
        entry = {"class": cls, "x": x, "y": y,
                 "name": str(expr.get_editor_property("desc")) if hasattr(expr, "desc") else ""}
        if "Parameter" in cls:
            try:
                entry["param"] = str(expr.get_editor_property("parameter_name"))
            except Exception:  # noqa: BLE001
                pass
        if cls == "MaterialExpressionCustom":
            entry["code_len"] = len(str(expr.get_editor_property("code")))
            entry["description"] = str(expr.get_editor_property("description"))
        if cls == "MaterialExpressionTextureSampleParameter2D":
            try:
                t = expr.get_editor_property("texture")
                entry["texture"] = t.get_path_name() if t else None
            except Exception:  # noqa: BLE001
                pass
        exprs.append(entry)
    g["expressions"] = exprs
    g["expression_count"] = len(exprs)
    return g


def textures():
    paths = [
        "/Game/Environment/Textures/Ground/grass_ph_aerial_slope/T_grass_ph_aerial_slope_D",
        "/Game/Environment/Textures/Ground/grass_ph_dry_hay/T_grass_ph_dry_hay_D",
        "/Game/Environment/Textures/Ground/grass_ph_leaves_mud/T_grass_ph_leaves_mud_D",
        "/Game/Environment/Textures/Ground/grass_ph_rocky_meadow/T_grass_ph_rocky_meadow_D",
        "/Game/Environment/Textures/Ground/grass_ph_sparse_meadow/T_grass_ph_sparse_meadow_D",
        "/Game/Environment/Textures/Ground/grass_acg_damp_mossy_037/T_grass_acg_damp_mossy_037_D",
        "/Game/Environment/Textures/Ground/S50/T_ground_grass_lush_08k_D",
        "/Game/Environment/Textures/Ground/S50/T_ground_sand_08k_D",
        "/Game/Environment/Textures/Ground/S50/T_ground_gravel_08k_D",
        "/Game/Environment/Textures/Ground/S50/T_ground_sand_08k_N",
    ]
    out = {}
    for p in paths:
        out[p] = dump_tex(p)
    return out


def tree():
    out = {}
    out["mi_island_tree"] = dump_mi(
        "/Game/Environment/Materials/Instances/MI_Impostor_island_tree_01")
    out["atlas"] = dump_tex("/Game/Environment/Cards/T_impostor_island_tree_01_D",
                            PROJECT + "/build/w3/atlas_island_tree_01.png")
    filt = unreal.ARFilter(package_paths=["/Game/Environment/Cards", "/Game/Environment/Textures"],
                           recursive_paths=True,
                           class_paths=["/Script/Engine.Texture2D"])
    names = []
    for item in AR.get_assets(filt) or []:
        name = str(item.asset_name)
        if any(k in name.lower() for k in ("tree", "leaf", "canopy", "oak", "birch", "spruce",
                                           "pine", "aspen", "maple", "hornbeam", "alder")):
            names.append(str(item.package_name))
    out["candidate_textures"] = sorted(names)
    # Megaplant: one skeletal mesh material dump + its texture params
    mp = "/Game/Megaplant_Library/Tree_English_Oak/Tree_English_Oak_Forest_01/"
    mp = mp + "Tree_English_Oak_Forest_01_A"
    mesh = unreal.load_asset(mp)
    if mesh is not None:
        mats = []
        try:
            for m in mesh.get_editor_property("materials") or []:
                mi = m.get_editor_property("material_interface")
                mats.append(dump_mi(mi.get_path_name()) if isinstance(
                    mi, unreal.MaterialInstanceConstant) else
                    {"material": mi.get_path_name() if mi else None})
        except Exception as exc:  # noqa: BLE001
            mats.append({"error": repr(exc)})
        out["megaplant_oak_materials"] = mats
    return out


def grass():
    path = ("/Game/Realistic/Env/S28/grass_medium_01/grass_medium_01_2k/Materials/"
            "M_S28_grass_medium_01")
    mat = unreal.load_asset(path)
    out = {"material": dump_material_params(mat)}
    exprs = []
    for expr in MEL.get_material_expressions(mat):
        x, y = expr_xy(expr)
        cls = expr.get_class().get_name()
        entry = {"class": cls, "x": x, "y": y}
        if "Parameter" in cls:
            try:
                entry["param"] = str(expr.get_editor_property("parameter_name"))
            except Exception:  # noqa: BLE001
                pass
        if cls == "MaterialExpressionTextureSampleParameter2D":
            try:
                t = expr.get_editor_property("texture")
                entry["texture"] = t.get_path_name() if t else None
            except Exception:  # noqa: BLE001
                pass
        exprs.append(entry)
    out["expressions"] = exprs
    return out


def project():
    out = {}
    try:
        out["max_anisotropy"] = str(unreal.SystemLibrary.get_console_variable_int_value(
            "r.MaxAnisotropy"))
    except Exception as exc:  # noqa: BLE001
        out["max_anisotropy_error"] = repr(exc)
    return out


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    for name, fn in (("ground", ground), ("mi", lambda: dump_mi(
                         "/Game/Environment/Materials/Instances/MI_GroundTerrain_S50")),
                     ("textures", textures), ("tree", tree), ("grass", grass),
                     ("project", project)):
        try:
            DATA[name] = fn()
            log("section %s ok" % name)
        except Exception:  # noqa: BLE001
            DATA["errors"].append(name + ": " + traceback.format_exc())
            log("section %s FAILED" % name)
    DATA["ok"] = not DATA["errors"]
    with open(OUT, "w", encoding="utf-8") as fh:
        json.dump(DATA, fh, indent=1, ensure_ascii=False)
    log("wrote " + OUT)


main()
