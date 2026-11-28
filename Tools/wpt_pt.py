"""Shoot a path-traced frame of the water level (early shutter version).

The level viewport starts in Path Tracing mode
(PerspViewModeIndex=VMI_PathTracing in EditorPerProjectUserSettings.ini) because
r.PathTracing is read-only at runtime. PT rendering is slow, so Slate ticks are
slow too: keep the wait to a few dozen frames and rely on 32 spp / frame.

Launch:
  UnrealEditor.exe World.uproject /Game/Maps/L_WaterPT_Test \
      -ExecCmds="py E:/gameset/Tools/wpt_pt.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-pt.json"
STATE = {"tick": 0, "trace": [], "handle": None}


def log(msg):
    STATE["trace"].append(str(msg))
    print("[WPT-PT] %s" % msg, flush=True)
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


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]

    if t == 3:
        cmd("r.PathTracing.SamplesPerPixel 32")
        cmd("r.PathTracing.MaxBounces 8")
        cmd("slomo 0")
        log("PT settings applied")

    if t == 6:
        try:
            uas = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
            uas.set_level_viewport_camera_info(
                unreal.Vector(14000.0, -14000.0, 260.0),
                unreal.Rotator(pitch=-4.0, yaw=45.0, roll=0.0))
            log("camera set")
        except Exception as exc:  # noqa: BLE001
            log("camera FAIL %r" % exc)

    if t == 40:
        cmd("HighResShot 1920x1080")
        log("PT shot requested")

    if t == 50:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup world=%s" % (world().get_path_name() if world() else None))
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
log("ticker registered")
