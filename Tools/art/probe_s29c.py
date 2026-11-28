"""S29c: authoritative dump of the imported high-poly set (LOD / Nanite / material wiring).

Read-only. Writes build/s29c/probe.json. Run in the full editor:

  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=Tools/art/probe_s29c.py ^
      -unattended -nullrhi -nosplash -nosound -stdout
"""
import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
ENV = "/Game/Realistic/Env/S29"
MAT = "/Game/Realistic/Materials/S29"
OUT = PROJECT_DIR + "/build/s29c/probe.json"

DATA = {"meshes": [], "materials": [], "env_materials": [], "errors": []}


def list_assets(path):
    return sorted(set(unreal.EditorAssetLibrary.list_assets(path, recursive=True, include_folder=False) or []))


def tex_of(sample):
    try:
        tex = sample.get_editor_property("texture")
        return tex.get_name() if tex is not None else None
    except Exception:  # noqa: BLE001
        return None


def material_info(mat):
    """What the renderer actually gets: bound textures, blend mode, opacity wiring."""
    info = {"path": mat.get_path_name(), "name": mat.get_name(),
            "blend": str(mat.get_editor_property("blend_mode")),
            "two_sided": bool(mat.get_editor_property("two_sided")),
            "clip": float(mat.get_editor_property("opacity_mask_clip_value")),
            "params": {}, "opacity": None}
    for expr in unreal.MaterialEditingLibrary.get_material_expressions(mat):
        if isinstance(expr, unreal.MaterialExpressionTextureSampleParameter2D):
            name = str(expr.get_editor_property("parameter_name"))
            info["params"][name] = tex_of(expr)
    # Anything plugged into MP_OPACITY_MASK is what makes leaves cut out.
    try:
        for expr in unreal.MaterialEditingLibrary.get_material_expressions(mat):
            for out in unreal.MaterialEditingLibrary.get_material_expression_output_names(expr):
                pass
    except Exception:  # noqa: BLE001
        pass
    if "BaseColorTexture" in info["params"]:
        info["opacity"] = info["params"].get("OpacityTexture")
    return info


# ---- every mesh under Env/S29 -------------------------------------------------
for path in list_assets(ENV):
    asset = unreal.load_asset(path)
    if not isinstance(asset, unreal.StaticMesh):
        continue
    entry = {"path": path, "name": asset.get_name(), "lods": asset.get_num_lods()}
    entry["tris"] = [asset.get_num_triangles(i) for i in range(entry["lods"])]
    try:
        settings = asset.get_editor_property("nanite_settings")
        entry["nanite"] = bool(settings.get_editor_property("enabled"))
    except Exception as exc:  # noqa: BLE001
        entry["nanite"] = "n/a: %r" % exc
    box = asset.get_bounding_box()
    entry["bounds_cm"] = [round(box.max.x - box.min.x, 1), round(box.max.y - box.min.y, 1),
                          round(box.max.z - box.min.z, 1)]
    try:
        mats = asset.get_editor_property("static_materials")
        entry["slots"] = []
        for slot in mats:
            mi = slot.get_editor_property("material_interface")
            entry["slots"].append(mi.get_name() if mi is not None else None)
    except Exception as exc:  # noqa: BLE001
        entry["slots"] = "n/a: %r" % exc
    DATA["meshes"].append(entry)

# ---- materials created for the set -------------------------------------------
for path in list_assets(MAT):
    asset = unreal.load_asset(path)
    if isinstance(asset, unreal.Material):
        DATA["materials"].append(material_info(asset))

# ---- the imported (source) materials inside each Env package ------------------
# These keep the glTF texture parameter values, so they are the trustworthy
# source when a generated material has to be rebuilt.
for path in list_assets(ENV):
    asset = unreal.load_asset(path)
    if not isinstance(asset, unreal.MaterialInstanceConstant):
        continue
    entry = {"path": path, "name": asset.get_name()}
    try:
        found = {}
        for value in (asset.get_editor_property("texture_parameter_values") or []):
            info = value.get_editor_property("parameter_info")
            tex = value.get_editor_property("parameter_value")
            found[str(info.get_editor_property("name"))] = tex.get_name() if tex is not None else None
        entry["textures"] = found
    except Exception as exc:  # noqa: BLE001
        entry["textures"] = "n/a: %r" % exc
    DATA["env_materials"].append(entry)

os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "w", encoding="utf-8") as handle:
    json.dump(DATA, handle, indent=2, ensure_ascii=False)
print("S29C PROBE OK meshes=%d materials=%d env_materials=%d" % (
    len(DATA["meshes"]), len(DATA["materials"]), len(DATA["env_materials"])))
unreal.SystemLibrary.quit_editor()
