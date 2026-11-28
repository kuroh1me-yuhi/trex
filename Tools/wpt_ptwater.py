"""Path-traced frame of /Game/Maps/L_World with the PT-safe water material.

The Water plugin's Single Layer Water material renders black in the offline Path
Tracer, so this session swaps the ocean material to /Game/Water/M_Water_PT
(simple PBR) *without saving* - the level keeps MI_Water_Project on disk.

The level viewport must start in Path Tracing mode (EditorPerProjectUserSettings.ini:
PerspViewModeIndex=VMI_PathTracing).

  UnrealEditor.exe World.uproject /Game/Maps/L_World \
      -ExecCmds="py E:/gameset/Tools/wpt_ptwater.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-ptwater.json"
STATE = {"tick": 0, "steps": [], "handle": None}


def log(msg):
    STATE["steps"].append(str(msg))
    print("[WPT-PTW] %s" % msg, flush=True)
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


def world():
    return unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()


def cmd(text):
    step("cmd " + text, lambda: unreal.SystemLibrary.execute_console_command(world(), text))


def swap_water():
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    mat = unreal.load_asset("/Game/Water/M_Water_PT")
    ocean = None
    for a in eas.get_all_level_actors():
        if a.get_actor_label() == "Ocean":
            ocean = a
    if not ocean:
        raise RuntimeError("Ocean actor not found")
    comp = ocean.get_component_by_class(unreal.WaterBodyOceanComponent)
    comp.set_editor_property("water_material", mat)
    return mat.get_path_name() if mat else None


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]

    if t == 3:
        cmd("r.PathTracing.SamplesPerPixel 32")
        cmd("r.PathTracing.MaxBounces 8")
        cmd("slomo 0")
        step("swap_water", swap_water)
        step("camera", lambda: unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
             .set_level_viewport_camera_info(unreal.Vector(14000.0, -14000.0, 260.0),
                                             unreal.Rotator(pitch=-4.0, yaw=45.0, roll=0.0)))

    if t == 45:
        cmd("HighResShot 1920x1080")

    if t == 55:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup")
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
