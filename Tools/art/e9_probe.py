# E9 probe: dump wind params / dither flags / Megaplant skeletal meshes.
# Runs inside the UE editor (PythonScriptPlugin).
import unreal
import json

OUT = {}
LOG = []


def log(*a):
    line = " ".join(str(x) for x in a)
    LOG.append(line)
    unreal.log("[E9PROBE] " + line)


def scalar_defaults(mat):
    out = {}
    try:
        for p in mat.get_editor_property("scalar_parameters"):
            out[str(p.get_editor_property("parameter_name"))] = float(
                p.get_editor_property("default_value"))
    except Exception as e:  # noqa
        out["_err"] = str(e)
    return out


def vector_defaults(mat):
    out = {}
    try:
        for p in mat.get_editor_property("vector_parameters"):
            c = p.get_editor_property("default_value")
            out[str(p.get_editor_property("parameter_name"))] = [round(c.r, 3), round(c.g, 3), round(c.b, 3)]
    except Exception as e:  # noqa
        out["_err"] = str(e)
    return out


def mi_overrides(mi):
    out = {}
    try:
        for p in mi.get_editor_property("scalar_parameter_values"):
            d = p.get_editor_property("parameter_info").get_editor_property("name")
            out[str(d)] = float(p.get_editor_property("parameter_value"))
    except Exception as e:  # noqa
        out["_err"] = str(e)
    return out


def dump_mat(path):
    m = unreal.load_asset(path)
    if m is None:
        return {"path": path, "loaded": False}
    d = {"path": path, "class": m.get_class().get_name()}
    try:
        d["dither"] = bool(m.get_editor_property("dithered_lod_transition"))
    except Exception as e:  # noqa
        d["dither"] = "_err " + str(e)
    try:
        d["blend_mode"] = str(m.get_editor_property("blend_mode"))
        d["two_sided"] = bool(m.get_editor_property("two_sided"))
    except Exception:
        pass
    try:
        d["scalars"] = scalar_defaults(m)
    except Exception:
        pass
    try:
        d["vectors"] = vector_defaults(m)
    except Exception:
        pass
    try:
        d["parent"] = str(m.get_editor_property("parent").get_name())
    except Exception:
        pass
    try:
        d["mi_scalars"] = mi_overrides(m)
    except Exception:
        pass
    return d


MATS = [
    "/Game/Environment/Materials/M_VegCard_Master.M_VegCard_Master",
    "/Game/Environment/Materials/M_VegCard_Impostor.M_VegCard_Impostor",
    "/Game/Environment/Materials/M_GroundTerrain.M_GroundTerrain",
    "/Game/Environment/Materials/M_GroundTerrain_S50.M_GroundTerrain_S50",
    "/Game/Environment/Materials/Instances/MI_baked_grass_gm01_tall.MI_baked_grass_gm01_tall",
    "/Game/Environment/Materials/Instances/MI_baked_grass_gm01_mid.MI_baked_grass_gm01_mid",
    "/Game/Environment/Materials/Instances/MI_baked_grass_gm01_large.MI_baked_grass_gm01_large",
    "/Game/Environment/Materials/Instances/MI_baked_grass_gm02_e.MI_baked_grass_gm02_e",
    "/Game/Environment/Materials/Instances/MI_baked_fern_02_b.MI_baked_fern_02_b",
    "/Game/Environment/Materials/Instances/MI_baked_celandine_01_c.MI_baked_celandine_01_c",
    "/Game/Environment/Materials/Instances/MI_baked_shrub_01_a.MI_baked_shrub_01_a",
    "/Game/Environment/Materials/Instances/MI_Impostor_island_tree_01.MI_Impostor_island_tree_01",
]
OUT["materials"] = [dump_mat(p) for p in MATS]

# MPC_Wind
try:
    mpc = unreal.load_asset("/Game/Environment/Materials/MPC_Wind.MPC_Wind")
    sc = {}
    for p in mpc.get_editor_property("scalar_parameters"):
        sc[str(p.get_editor_property("parameter_name"))] = float(p.get_editor_property("default_value"))
    vec = {}
    for p in mpc.get_editor_property("vector_parameters"):
        vec[str(p.get_editor_property("parameter_name"))] = "vec"
    OUT["mpc_wind"] = {"scalars": sc, "vectors": vec}
except Exception as e:  # noqa
    OUT["mpc_wind"] = {"error": str(e)}

# Megaplant skeletal meshes
SK = [
    "/Game/Megaplant_Library/Tree_English_Oak/Tree_English_Oak_Forest_01/Tree_English_Oak_Forest_01_A",
    "/Game/Megaplant_Library/Tree_Silver_Birch/Tree_Silver_Birch_Forest_01/Tree_Silver_Birch_Forest_01_A",
    "/Game/Megaplant_Library/Tree_Norway_Spruce/Tree_Norway_Spruce_Forest_01/Tree_Norway_Spruce_Forest_01_A",
    "/Game/Megaplant_Library/Tree_Baltic_Pine/Tree_Baltic_Pine_Forest_01/Tree_Baltic_Pine_Forest_01_A",
]
sk_out = []
for p in SK:
    m = unreal.load_asset(p)
    if m is None:
        sk_out.append({"path": p, "loaded": False})
        continue
    d = {"path": p, "class": m.get_class().get_name()}
    try:
        d["lods"] = int(m.get_num_lod())
    except Exception as e:  # noqa
        d["lods"] = "_err " + str(e)
    try:
        b = m.get_bounds()
        d["bounds"] = [round(b.box_extent.x * 2, 1), round(b.box_extent.y * 2, 1), round(b.box_extent.z * 2, 1)]
        d["origin"] = [round(b.origin.x, 1), round(b.origin.y, 1), round(b.origin.z, 1)]
    except Exception as e:  # noqa
        d["bounds"] = "_err " + str(e)
    try:
        mats = m.get_editor_property("materials")
        d["materials"] = [str(x.get_editor_property("material_interface").get_name())
                          if x.get_editor_property("material_interface") else None for x in mats]
    except Exception as e:  # noqa
        d["materials"] = "_err " + str(e)
    try:
        d["skeleton"] = str(m.get_editor_property("skeleton").get_name())
    except Exception:
        pass
    try:
        ss = m.get_editor_property("lod_info")
        d["lod_info_len"] = len(ss)
    except Exception:
        pass
    sk_out.append(d)
OUT["skeletal"] = sk_out

# static meshes used by the veg scatter: LOD count + screen sizes
SM = [
    "/Engine/BasicShapes/Plane.Plane",
    "/Game/Realistic/Env/S28/grass_medium_01/grass_medium_01_2k/StaticMeshes/grass_medium_01_mid_a_LOD0.grass_medium_01_mid_a_LOD0",
    "/Game/Environment/Props/forest_american_rock_boulder_stone_large_01/SM_forest_american_rock_boulder_stone_large_01.SM_forest_american_rock_boulder_stone_large_01",
]
sm_out = []
for p in SM:
    m = unreal.load_asset(p)
    if m is None:
        sm_out.append({"path": p, "loaded": False})
        continue
    d = {"path": p, "class": m.get_class().get_name()}
    try:
        d["lods"] = int(m.get_num_lod())
        d["lod_screen_sizes"] = [round(float(x), 3) for x in m.get_editor_property("lod_screen_sizes")] \
            if hasattr(m, "get_editor_property") else None
    except Exception as e:  # noqa
        d["lods"] = "_err " + str(e)
    try:
        d["auto_screen"] = bool(m.get_editor_property("auto_compute_lod_screen_size"))
    except Exception:
        pass
    sm_out.append(d)
OUT["static"] = sm_out

OUT["unreal_has"] = {
    "Material_dither_prop": "dithered_lod_transition" in dir(unreal.Material) or True,
}
unreal.log("[E9PROBE] JSON_BEGIN")
unreal.log(json.dumps(OUT, indent=1))
unreal.log("[E9PROBE] JSON_END")
with open("E:/gameset/build/e9/probe.json", "w") as f:
    json.dump(OUT, f, indent=1)
unreal.log("[E9PROBE] written")
