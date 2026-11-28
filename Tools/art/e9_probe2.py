# E9 probe 2: Megaplant species loadability + LOD counts + material param API.
import unreal
import json

OUT = {"species": [], "api": {}}


def try_call(label, fn):
    try:
        return fn()
    except Exception as e:  # noqa
        return "_err " + label + ": " + str(e)


SPECIES = [
    ("English_Oak", "/Game/Megaplant_Library/Tree_English_Oak/Tree_English_Oak_Forest_01/Tree_English_Oak_Forest_01_"),
    ("Silver_Birch", "/Game/Megaplant_Library/Tree_Silver_Birch/Tree_Silver_Birch_01/Tree_Silver_Birch_01_"),
    ("European_Aspen", "/Game/Megaplant_Library/Tree_European_Aspen/Tree_European_Aspen_01/Tree_European_Aspen_01_"),
    ("European_Beech", "/Game/Megaplant_Library/Tree_European_Beech/Tree_European_Beech_Saplings_01/Tree_European_Beech_Sapling_01_"),
    ("Norway_Maple", "/Game/Megaplant_Library/Tree_Norway_Maple/Tree_Norway_Maple_Forest_01/Tree_Norway_Maple_Forest_01_"),
    ("Rowan", "/Game/Megaplant_Library/Tree_Rowan/Tree_Rowan_Saplings_01/Tree_Rowan_Sapling_01_"),
    ("Black_Alder", "/Game/Megaplant_Library/Tree_Black_Alder/Tree_Black_Alder_01/Tree_Black_Alder_01_"),
    ("Baltic_Pine", "/Game/Megaplant_Library/Tree_Baltic_Pine/Tree_Baltic_Pine_01/Tree_Baltic_Pine_01_"),
    ("Norway_Spruce", "/Game/Megaplant_Library/Tree_Norway_Spruce/Tree_Norway_Spruce_01/Tree_Norway_Spruce_01_"),
    ("Hornbeam", "/Game/Megaplant_Library/Tree_Hornbeam/Tree_Hornbeam_01/Tree_Hornbeam_01_"),
    ("Common_Hazel", "/Game/Megaplant_Library/Tree_Common_Hazel/Tree_Common_Hazel_01/Tree_Common_Hazel_01_"),
]

for name, base in SPECIES:
    row = {"species": name}
    for var in ["A", "B", "C", "D"]:
        path = base + var
        m = unreal.load_asset(path)
        if m is None:
            row[var] = None
            continue
        b = m.get_bounds()
        info = {"h": round(b.box_extent.z * 2, 1),
                "w": round(b.box_extent.x * 2, 1),
                "origin_z": round(b.origin.z, 1),
                "min_z": round(b.origin.z - b.box_extent.z, 1)}
        if var == "A":
            info["lods"] = try_call("lod", lambda mm=m: int(mm.get_editor_property("lod_info").__len__()))
            info["dir_lod"] = [x for x in dir(m) if "lod" in x.lower()][:12]
            info["implicit_lod"] = try_call("imp", lambda mm=m: len(mm.get_implicit_skinning_lod_levels()))
        row[var] = info
    OUT["species"].append(row)

MEL = unreal.MaterialEditingLibrary
OUT["api"]["MaterialEditingLibrary"] = MEL is not None
OUT["api"]["scalar_names"] = try_call("sc", lambda: [str(x) for x in
                                                     MEL.get_scalar_parameter_names(unreal.load_asset(
                                                         "/Game/Environment/Materials/M_VegCard_Master.M_VegCard_Master"))])
OUT["api"]["mpc_scalar"] = try_call("mpc", lambda: [str(x) for x in
                                                   MEL.get_scalar_parameter_names(
                                                       unreal.load_asset("/Game/Environment/Materials/MPC_Wind.MPC_Wind"))])

mi = unreal.load_asset("/Game/Environment/Materials/Instances/MI_baked_grass_gm01_tall.MI_baked_grass_gm01_tall")
OUT["api"]["mi_dir"] = [x for x in dir(mi) if "override" in x.lower() or "dither" in x.lower()][:20]
OUT["api"]["mi_bpo"] = try_call("bpo", lambda: str(mi.get_editor_property("base_property_overrides")))

# LOD screen sizes of the meshes used by the card layers
for p in ["/Engine/BasicShapes/Plane.Plane",
          "/Game/Environment/Props/forest_american_rock_boulder_stone_large_01/SM_forest_american_rock_boulder_stone_large_01.SM_forest_american_rock_boulder_stone_large_01"]:
    m = unreal.load_asset(p)
    if m:
        OUT["api"]["screen_" + p.split("/")[-1][:28]] = {
            "lod_count": try_call("lc", lambda mm=m: len(mm.get_editor_property("lod_screen_sizes"))),
            "screens": try_call("ss", lambda mm=m: [round(float(x), 3) for x in mm.get_editor_property("lod_screen_sizes")]),
            "auto": try_call("ac", lambda mm=m: bool(mm.get_editor_property("auto_compute_lod_screen_size"))),
        }

unreal.log("[E9PROBE2] JSON_BEGIN")
unreal.log(json.dumps(OUT, indent=1))
unreal.log("[E9PROBE2] JSON_END")
with open("E:/gameset/build/e9/probe2.json", "w") as f:
    json.dump(OUT, f, indent=1)
unreal.log("[E9PROBE2] written")
