"""Frame the open-ocean area that actually renders water, place the props there,
save, and shoot a Lumen frame.

Launch:
  UnrealEditor.exe World.uproject /Game/Maps/L_WaterPT_Test \
      -ExecCmds="py E:/gameset/Tools/wpt_ocean.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-ocean.json"
STATE = {"tick": 0, "trace": [], "handle": None}


def log(msg):
    STATE["trace"].append(str(msg))
    print("[WPT-OCEAN] %s" % msg, flush=True)
    try:
        with open(OUT, "w", encoding="utf-8") as fh:
            json.dump(STATE, fh, indent=1, ensure_ascii=False)
    except Exception:
        pass


def world():
    return unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()


def cmd(text):
    try:
        unreal.SystemLibrary.execute_console_command(world(), text)
        log("cmd %s" % text)
    except Exception as exc:  # noqa: BLE001
        log("cmd FAIL %s %r" % (text, exc))


def layout():
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    uas = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    actors = {a.get_actor_label(): a for a in eas.get_all_level_actors()}

    cam_loc = unreal.Vector(14000.0, -14000.0, 260.0)
    cam_rot = unreal.Rotator(pitch=-4.0, yaw=45.0, roll=0.0)

    placements = {
        "Rock_A": ((15200.0, -12800.0, 40.0), (1.8, 1.8, 1.8)),
        "Rock_B": ((16100.0, -11900.0, 10.0), (1.1, 1.1, 1.1)),
        "Buoy": ((14800.0, -12300.0, 70.0), (0.9, 0.9, 0.9)),
    }
    for label, (loc, scl) in placements.items():
        act = actors.get(label)
        if not act:
            continue
        try:
            act.set_actor_location(unreal.Vector(*loc), False, False)
            act.set_actor_scale3d(unreal.Vector(*scl))
            log("%s placed" % label)
        except Exception as exc:  # noqa: BLE001
            log("%s FAIL %r" % (label, exc))

    bed = actors.get("Seabed")
    if bed:
        try:
            eas.destroy_actor(bed)
            log("seabed removed (open ocean shot)")
        except Exception as exc:  # noqa: BLE001
            log("seabed FAIL %r" % exc)

    try:
        uas.set_level_viewport_camera_info(cam_loc, cam_rot)
        log("camera set")
    except Exception as exc:  # noqa: BLE001
        log("camera FAIL %r" % exc)

    cam = actors.get("WaterCam")
    if cam:
        try:
            cam.set_actor_location(cam_loc, False, False)
            cam.set_actor_rotation(cam_rot, False)
        except Exception as exc:  # noqa: BLE001
            log("WaterCam FAIL %r" % exc)

    try:
        log("save -> %s" % les.save_current_level())
    except Exception as exc:  # noqa: BLE001
        log("save FAIL %r" % exc)


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]
    if t == 10:
        try:
            layout()
        except Exception as exc:  # noqa: BLE001
            log("layout FATAL %r" % exc)
    if t == 150:
        cmd("HighResShot 1920x1080")
    if t == 200:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup")
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
