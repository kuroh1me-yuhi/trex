"""Repair pass: clean the actors accidentally saved into L_Boot, then create
/Game/Maps/L_World as a real on-disk copy of the water test level (no level load,
so the editor cannot crash on it).

Launch:
  UnrealEditor.exe World.uproject -ExecCmds="py E:/gameset/Tools/wpt_repair.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-repair.json"
STATE = {"tick": 0, "steps": [], "handle": None}


def log(msg):
    STATE["steps"].append(str(msg))
    print("[WPT-REPAIR] %s" % msg, flush=True)
    try:
        with open(OUT, "w", encoding="utf-8") as fh:
            json.dump(STATE, fh, indent=1, ensure_ascii=False)
    except Exception:
        pass


def step(name, fn):
    try:
        out = fn()
        log("%s OK %s" % (name, "" if out is None else out))
        return out
    except Exception as exc:  # noqa: BLE001
        log("%s FAIL %r" % (name, exc))
        return None


def run():
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    eal = unreal.EditorAssetLibrary
    uas = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)

    world = uas.get_editor_world()
    log("world %s" % world.get_path_name())

    # 1) remove the demo actors that landed in L_Boot by mistake
    for a in list(eas.get_all_level_actors()):
        label = a.get_actor_label()
        if label.startswith("BuoyancyDemo") or label == "PlayerStart_Main":
            step("destroy " + label, lambda act=a: eas.destroy_actor(act))
    step("save_boot", lambda: les.save_current_level())

    # 2) make a real L_World asset (duplicate + save, never load it here)
    dst = "/Game/Maps/L_World"
    if eal.does_asset_exist(dst):
        step("delete_old", lambda: eal.delete_asset(dst))
    dup = step("duplicate",
               lambda: eal.duplicate_asset("/Game/Maps/L_WaterPT_Test", dst))
    if dup:
        step("save_dup", lambda: eal.save_asset(dst, only_if_is_dirty=False))
    log("L_World exists = %s" % eal.does_asset_exist(dst))
    log("actors in boot %s" % [a.get_actor_label() for a in eas.get_all_level_actors()])


def tick(_delta):
    STATE["tick"] += 1
    if STATE["tick"] == 10:
        run()
    if STATE["tick"] == 40:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup")
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
