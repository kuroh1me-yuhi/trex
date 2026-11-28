"""Lay out the water demo properly and shoot a Lumen frame.

Ocean water renders OUTSIDE its shoreline spline (the spline was a +-10000 square,
which is why the camera sat on dry seabed). This script shrinks the shoreline to a
small square, frames open water instead, and saves.

Launch:
  UnrealEditor.exe World.uproject /Game/Maps/L_WaterPT_Test \
      -ExecCmds="py E:/gameset/Tools/wpt_layout.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-layout.json"
STATE = {"tick": 0, "trace": [], "handle": None}


def log(msg):
    STATE["trace"].append(str(msg))
    print("[WPT-LAYOUT] %s" % msg, flush=True)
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

    ocean = actors.get("Ocean")
    if ocean:
        spline = ocean.get_component_by_class(unreal.WaterSplineComponent)
        if spline:
            pts = [
                unreal.Vector(-150.0, -150.0, 0.0),
                unreal.Vector(150.0, -150.0, 0.0),
                unreal.Vector(150.0, 150.0, 0.0),
                unreal.Vector(-150.0, 150.0, 0.0),
            ]
            try:
                spline.set_spline_points(pts, True)
                log("shoreline shrunk to +-150 (water fills the zone)")
            except Exception as exc:  # noqa: BLE001
                log("spline FAIL %r" % exc)
        comp = ocean.get_component_by_class(unreal.WaterBodyOceanComponent)
        if comp:
            for prop, val in (("OceanExtents", unreal.Vector2D(11000.0, 11000.0)),
                              ("CollisionExtents", unreal.Vector(11000.0, 11000.0, 1500.0))):
                try:
                    comp.set_editor_property(prop, val)
                    log("ocean %s set" % prop)
                except Exception as exc:  # noqa: BLE001
                    log("ocean %s FAIL %r" % (prop, exc))

    zone = actors.get("WaterZone")
    if zone:
        try:
            zone.set_editor_property("ZoneExtent", unreal.Vector2D(11000.0, 11000.0))
            log("zone extent 11000")
        except Exception as exc:  # noqa: BLE001
            log("zone FAIL %r" % exc)

    bed = actors.get("Seabed")
    if bed:
        try:
            bed.set_actor_location(unreal.Vector(0.0, 0.0, -900.0), False, False)
            bed.set_actor_scale3d(unreal.Vector(220.0, 220.0, 1.0))
            log("seabed set")
        except Exception as exc:  # noqa: BLE001
            log("seabed FAIL %r" % exc)

    placements = {
        "Rock_A": ((-450.0, 900.0, 55.0), (1.9, 1.9, 1.9)),
        "Rock_B": ((700.0, 1500.0, 20.0), (1.2, 1.2, 1.2)),
        "Buoy": ((250.0, 2100.0, 85.0), (0.9, 0.9, 0.9)),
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

    loc = unreal.Vector(0.0, -3000.0, 240.0)
    rot = unreal.Rotator(pitch=-4.0, yaw=90.0, roll=0.0)
    try:
        uas.set_level_viewport_camera_info(loc, rot)
        log("camera set")
    except Exception as exc:  # noqa: BLE001
        log("camera FAIL %r" % exc)

    cam = actors.get("WaterCam")
    if cam:
        try:
            cam.set_actor_location(loc, False, False)
            cam.set_actor_rotation(rot, False)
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
