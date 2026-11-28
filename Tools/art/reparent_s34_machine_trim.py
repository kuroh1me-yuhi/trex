"""world - S34: reparent the shared machine trim MIs onto the HD master (in place).

MI_SM_Trim_Body  -> M_HD_Surface + Concrete 4K
MI_SM_Trim_Dark  -> M_HD_Surface + Plastic 4K
MI_SM_Trim_Metal -> M_HD_Surface + BrushedSteel 4K
MI_SM_Trim_Accent stays on the authored cyan emissive instance.
"""
import json
import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
MAT = "/Game/Art/Materials"
HD = "/Game/Realistic/Materials/HD"
TEX = HD + "/Textures"
D = {"reparented": [], "errors": []}
MAP = [
    ("MI_SM_Trim_Body", "Concrete", 250.0, 1.0, 1.0, 1.0),
    ("MI_SM_Trim_Dark", "Plastic", 120.0, 1.0, 0.0, 1.0),
    ("MI_SM_Trim_Metal", "BrushedSteel", 200.0, 1.0, 1.0, 1.0),
]
master = unreal.load_asset(HD + "/M_HD_Surface")
mel = unreal.MaterialEditingLibrary
for mi_name, role, uv_cm, rmul, mmul, nstr in MAP:
    try:
        mi = unreal.load_asset(MAT + "/" + mi_name)
        if mi is None or master is None:
            D["errors"].append("missing " + mi_name)
            continue
        mel.set_material_instance_parent(mi, master)
        for key, suffix in (("T_BaseColor", "Color"), ("T_Normal", "Normal"), ("T_ORM", "ORM")):
            tex = unreal.load_asset("%s/T_HD_%s_%s_4K" % (TEX, role, suffix))
            if tex is None:
                D["errors"].append("missing tex %s %s" % (role, suffix))
                continue
            mel.set_material_instance_texture_parameter_value(mi, key, tex)
        mel.set_material_instance_scalar_parameter_value(mi, "UVScale", 1.0 / uv_cm)
        mel.set_material_instance_scalar_parameter_value(mi, "RoughnessMul", rmul)
        mel.set_material_instance_scalar_parameter_value(mi, "MetallicMul", mmul)
        mel.set_material_instance_scalar_parameter_value(mi, "NormalStrength", nstr)
        mel.set_material_instance_scalar_parameter_value(mi, "AOStrength", 1.0)
        mel.set_material_instance_vector_parameter_value(mi, "Tint", unreal.LinearColor(1, 1, 1, 1))
        unreal.EditorAssetLibrary.save_asset(MAT + "/" + mi_name, only_if_is_dirty=False)
        D["reparented"].append({"mi": mi_name, "role": role})
    except Exception as exc:  # noqa: BLE001
        D["errors"].append("%s: %r" % (mi_name, exc))
print("S34TRIM " + json.dumps(D))
with open(PROJECT_DIR + "/build/s34/machine_trim.json", "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=2)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
