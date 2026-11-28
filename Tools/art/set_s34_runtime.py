"""world - S34: switch the runtime material assignment between the 8K and 4K HD sets.

Only material assignment / MI texture parameters change (no game logic).

Machine meshes have 8 slots:
  0 M_PBR_Trim_Metal, 1 M_PBR_Trim_Dark, 2 M_PBR_Trim_Body, 3 M_PBR_Trim_Accent,
  4 M_Metal, 5 M_Dark, 6 M_Body, 7 M_Accent
The visible housing is slot 2 (trim body) and slot 6 (body), so the HD set goes there
and the dark/metal/accent trim stays as authored.

Env:
  S34_KRES         8k | 4k     machine + POI MIs (default 8k)
  S34_TERRAIN_RES  8k | 4k     MI_GroundTerrain texture parameters (default 8k)
  S34_ALL_MACHINES 1           perf experiment: put an HD MI on every machine mesh

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=E:/gameset/Tools/art/set_s34_runtime.py -unattended -nullrhi -nosplash -stdout
"""

import json
import os
import sys
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
sys.path.insert(0, PROJECT_DIR + "/Tools/art")
import s34_hd_sets as hd  # noqa: E402

HD_MAT = "/Game/Realistic/Materials/HD"
ART_MAT = "/Game/Art/Materials"
REPORT = PROJECT_DIR + "/build/s34/runtime_assignment.json"
TERRAIN_LAYERS = ("Grass", "Pebble", "Rock", "Sand", "Snow")
BODY_SLOTS = (2, 6)
MACHINE_ASSIGN = [
    ("SM_Assembler", "Concrete"),
    ("SM_Crusher", "Plastic"),
    ("SM_Miner", "Plastic"),
    ("SM_Furnace", "Ceramic"),
    ("SM_Generator", "Concrete"),
    ("SM_MegaMiner", "BrushedSteel"),
    ("SM_Refinery", "Rust"),
    ("SM_TrainLoader", "Asphalt"),
]
POI_ASSIGN = [
    ("modular_fort_01_wall_thin_straight_02", "Concrete"),
    ("modular_fort_01_wall_thick_straight_02", "Brick"),
    ("modular_fort_01_tower_round", "Concrete"),
]
ROLES = ["Concrete", "Plastic", "Ceramic", "BrushedSteel", "Rust", "Asphalt"]
D = {"errors": [], "assignments": [], "terrain": {}, "allMachines": False}


def log(m):
    print("S34RT " + str(m))


def mesh_slots(mesh):
    try:
        return list(mesh.get_editor_property("static_materials"))
    except Exception:  # noqa: BLE001
        return []


def assign(mesh_path, mi, slot=0):
    mesh = unreal.load_asset(mesh_path)
    if mesh is None:
        D["errors"].append("mesh missing " + mesh_path)
        return
    slots = mesh_slots(mesh)
    if not slots or slot >= len(slots):
        return
    ok = False
    try:
        sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
        if sub is not None:
            ok = bool(sub.set_material(mesh, slot, mi))
    except Exception:  # noqa: BLE001
        ok = False
    if not ok:
        try:
            mesh.modify()
        except Exception:  # noqa: BLE001
            pass
        item = slots[slot]
        item.set_editor_property("material_interface", mi)
        slots[slot] = item
        mesh.set_editor_property("static_materials", slots)
    unreal.EditorAssetLibrary.save_asset(mesh_path, only_if_is_dirty=False)
    D["assignments"].append({"mesh": mesh_path, "slot": slot, "material": mi.get_path_name(),
                             "slotCount": len(slots), "subsystem": ok})


def set_terrain(res):
    mi = unreal.load_asset(ART_MAT + "/MI_GroundTerrain")
    if mi is None:
        D["errors"].append("MI_GroundTerrain missing")
        return
    suffix = "_4K" if res == "4k" else ""
    for layer in TERRAIN_LAYERS:
        maps = ["Color"] if layer == "Pebble" else ["Color", "Normal", "ORM"]
        for mapname in maps:
            path = "%s/Textures/T_HD_%s_%s%s" % (HD_MAT, layer, mapname, suffix)
            tex = unreal.load_asset(path)
            if tex is None:
                D["errors"].append("terrain texture missing " + path)
                continue
            unreal.MaterialEditingLibrary.set_material_instance_texture_parameter_value(
                mi, "T_%s_%s" % (layer, mapname), tex)
    unreal.EditorAssetLibrary.save_loaded_asset(mi)
    D["terrain"] = {"mi": mi.get_path_name(), "res": res}


def main():
    kres = os.environ.get("S34_KRES", "8k").lower()
    tres = os.environ.get("S34_TERRAIN_RES", "8k").lower()
    all_machines = os.environ.get("S34_ALL_MACHINES", "0") == "1"
    D["allMachines"] = all_machines
    suffix = "_4K" if kres == "4k" else ""

    if all_machines:
        assets = unreal.EditorAssetLibrary.list_assets("/Game/Art/Machines", recursive=False,
                                                       include_folder=False)
        meshes = sorted(a for a in assets if a.split("/")[-1].split(".")[0].startswith("SM_"))
        for i, path in enumerate(meshes):
            role = ROLES[i % len(ROLES)]
            mi = unreal.load_asset(HD_MAT + "/MI_HD_%s%s" % (role, suffix))
            if mi is None:
                D["errors"].append("MI missing for " + role)
                continue
            for slot in BODY_SLOTS:
                assign(path, mi, slot)
    else:
        for mesh_name, role in MACHINE_ASSIGN:
            mi = unreal.load_asset(HD_MAT + "/MI_HD_%s%s" % (role, suffix))
            path = "/Game/Art/Machines/%s.%s" % (mesh_name, mesh_name)
            for slot in BODY_SLOTS:
                assign(path, mi, slot)
        for mesh_name, role in POI_ASSIGN:
            mi = unreal.load_asset(HD_MAT + "/MI_HD_%s%s" % (role, suffix))
            assign("/Game/Realistic/Env/S28/modular_fort_01/modular_fort_01_2k/StaticMeshes/%s.%s"
                   % (mesh_name, mesh_name), mi, 0)

    set_terrain(tres)
    D["kres"] = kres
    D["terrainRes"] = tres
    log("S34RT kres=%s terrain=%s allMachines=%d assignments=%d errors=%d"
        % (kres, tres, 1 if all_machines else 0, len(D["assignments"]), len(D["errors"])))


try:
    main()
except Exception:
    D["errors"].append(traceback.format_exc())
    log("FATAL " + traceback.format_exc())
finally:
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as fh:
        json.dump(D, fh, indent=2, ensure_ascii=False)
    try:
        unreal.SystemLibrary.quit_editor()
    except Exception:
        pass
