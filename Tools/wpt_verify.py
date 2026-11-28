"""Verify the renamed demo map loads and still holds the water setup; shoot it.

  UnrealEditor.exe World.uproject /Game/Maps/L_Water_World \
      -ExecCmds="py E:/gameset/Tools/wpt_verify.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-verify.json"
STATE = {"tick": 0, "steps": [], "handle": None}


def log(msg):
    STATE["steps"].append(str(msg))
    print("[WPT-VERIFY] %s" % msg, flush=True)
    try:
        with open(OUT, "w", encoding="utf-8") as fh:
            json.dump(STATE, fh, indent=1, ensure_ascii=False)
    except Exception:
        pass


def world():
    return unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]
    if t == 15:
        eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
        uas = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
        log("world %s" % world().get_path_name())
        log("actors %s" % ",".join(sorted(a.get_actor_label() for a in eas.get_all_level_actors())))
        try:
            uas.set_level_viewport_camera_info(
                unreal.Vector(14000.0, -14000.0, 260.0),
                unreal.Rotator(pitch=-4.0, yaw=45.0, roll=0.0))
            log("camera set")
        except Exception as exc:  # noqa: BLE001
            log("camera FAIL %r" % exc)
    if t == 160:
        unreal.SystemLibrary.execute_console_command(world(), "HighResShot 1920x1080")
        log("shot requested")
    if t == 220:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup")
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
