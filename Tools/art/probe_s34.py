"""world - S34 read-only probe: machine meshes, materials, texture properties."""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT_DIR + "/build/s34/probe.json"
DATA = {"meshes": [], "materials": {}, "texture_props": {}, "errors": []}


def log(m):
    print("S34P " + str(m))


def safe(fn, default=None):
    try:
        return fn()
    except Exception as exc:  # noqa: BLE001
        return "ERR:%r" % (exc,)


def main():
    # ---- 1. machine static meshes ----
    asset = unreal.EditorAssetLibrary
    paths = asset.list_assets("/Game/Art/Machines", recursive=False, include_folder=False)
    for p in sorted(paths):
        name = p.split("/")[-1].split(".")[0]
        if not name.startswith("SM_"):
            continue
        mesh = unreal.load_asset(p)
        if mesh is None:
            continue
        rec = {"name": name, "path": p}
        mats = safe(lambda: [str(m.get_path_name()) if m else "" for m in mesh.get_editor_property("static_materials")])
        rec["static_materials"] = mats
        # per-LOD material slots
        try:
            lods = mesh.get_editor_property("lod_info")
            rec["lods"] = len(lods)
        except Exception:
            rec["lods"] = -1
        # uv channels if exposed
        rec["uv_channels"] = safe(lambda: int(mesh.get_num_uv_channels()))
        if isinstance(rec["uv_channels"], str) and rec["uv_channels"].startswith("ERR"):
            rec["uv_channels"] = safe(lambda: int(mesh.call_method("GetNumUVChannels")))
        rec["bounds"] = safe(lambda: [round(v, 2) for v in mesh.get_bounds().box_extent.__reduce__()[1][0]] if False else str(mesh.get_bounds().box_extent))
        DATA["meshes"].append(rec)

    # ---- 2. materials: parameters + expressions ----
    for mat_path in ("/Game/Art/Materials/M_Ground", "/Game/Art/Materials/M_Master",
                     "/Game/Art/Materials/M_Pipe", "/Game/Art/Materials/M_GroundLegacy"):
        mat = unreal.load_asset(mat_path)
        if mat is None:
            DATA["materials"][mat_path] = "MISSING"
            continue
        info = {"params": {}, "expressions": {}, "texture_samples": []}
        # reliable: enumerate expressions
        exprs = safe(lambda: unreal.MaterialEditingLibrary.get_material_expressions(mat))
        counts = {}
        samples = []
        if isinstance(exprs, list):
            for e in exprs:
                cls = e.get_class().get_name()
                counts[cls] = counts.get(cls, 0) + 1
                if "TextureSample" in cls:
                    nm = safe(lambda e=e: str(e.get_editor_property("parameter_name")))
                    tex = safe(lambda e=e: str(e.get_editor_property("texture").get_path_name()) if e.get_editor_property("texture") else "")
                    samples.append({"class": cls, "param": nm, "texture": tex})
        info["expressions"] = counts
        info["texture_samples"] = samples
        info["used_with_instanced"] = safe(lambda: bool(mat.get_editor_property("used_with_instanced_static_meshes")))
        DATA["materials"][mat_path] = info

    # ---- 3. texture properties available for import settings ----
    tex = unreal.load_asset("/Game/Realistic/Materials/S28/Textures/T_S28_Grass_Color")
    rec = {"loaded": tex is not None}
    if tex is not None:
        for prop in ("srgb", "compression_settings", "lod_group", "filter", "mip_gen_settings",
                     "virtual_texture_streaming", "never_stream", "max_texture_size",
                     "compression_no_alpha", "flip_green_channel"):
            rec[prop] = safe(lambda p=prop: str(tex.get_editor_property(p)))
        rec["size"] = safe(lambda: [int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())])
        rec["vram_bytes_estimate"] = safe(lambda: int(tex.blueprint_get_size_x()) * int(tex.blueprint_get_size_y()) * 0)
    DATA["texture_props"] = rec
    # MaterialInstance API availability
    DATA["mi_api"] = {
        "texture": safe(lambda: str(unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value)),
        "scalar": safe(lambda: str(unreal.MaterialEditingLibrary.set_material_instance_scalar_parameter_value)),
    }

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as h:
        json.dump(DATA, h, indent=2, ensure_ascii=False)
    log("wrote %s meshes=%d" % (OUT, len(DATA["meshes"])))


try:
    main()
except Exception:
    DATA["errors"].append(traceback.format_exc())
    log("FATAL " + traceback.format_exc())
    try:
        with open(OUT, "w", encoding="utf-8") as h:
            json.dump(DATA, h, indent=2, ensure_ascii=False)
    except Exception:
        pass
finally:
    try:
        unreal.SystemLibrary.quit_editor()
    except Exception:
        pass
