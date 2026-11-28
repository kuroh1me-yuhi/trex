"""Path-traced frame with a PT-friendly water plane.

The Water plugin never renders inside the offline Path Tracer (its water mesh /
Single Layer Water material are skipped), so for the PT still this session hides
the water body and lays a flat plane with /Game/Water/M_Water_PT over the same
area. Nothing is saved: the level on disk stays on the Water plugin.

  UnrealEditor.exe World.uproject /Game/Maps/L_World \
      -ExecCmds="py E:/gameset/Tools/wpt_ptplane.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-ptplane.json"
STATE = {"tick": 0, "steps": [], "handle": None}


def log(msg):
    STATE["steps"].append(str(msg))
    print("[WPT-PTPLANE] %s" % msg, flush=True)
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


def setup():
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    mat = unreal.load_asset("/Game/Water/M_Water_PT")
    plane = unreal.load_asset("/Engine/BasicShapes/Plane")

    for a in eas.get_all_level_actors():
        if a.get_actor_label() in ("Ocean", "WaterZone"):
            step("hide " + a.get_actor_label(),
                 lambda act=a: act.set_actor_hidden_in_editor(True))

    def make_plane():
        act = eas.spawn_actor_from_class(unreal.StaticMeshActor,
                                         unreal.Vector(14000.0, -14000.0, 0.0),
                                         unreal.Rotator(0, 0, 0))
        act.set_actor_label("PT_WaterPlane")
        act.set_actor_scale3d(unreal.Vector(600.0, 600.0, 1.0))
        smc = act.get_component_by_class(unreal.StaticMeshComponent)
        smc.set_editor_property("static_mesh", plane)
        smc.set_material(0, mat)
        return act.get_name()

    step("water_plane", make_plane)


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]

    if t == 3:
        cmd("r.PathTracing.SamplesPerPixel 32")
        cmd("r.PathTracing.MaxBounces 8")
        cmd("slomo 0")
        setup()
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
