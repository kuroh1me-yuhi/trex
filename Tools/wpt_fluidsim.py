"""Try the Water plugin's built-in shallow-water fluid simulation (the closest
thing to FluidFlux that already ships with UE 5.8).

Spawns /Water/FluidSimulation/Blueprints/BP_FluidSim_01 next to the camera and
shoots it. Nothing is saved, so L_Water_World stays clean.

  UnrealEditor.exe World.uproject /Game/Maps/L_Water_World \
      -ExecCmds="py E:/gameset/Tools/wpt_fluidsim.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-fluidsim.json"
STATE = {"tick": 0, "steps": [], "handle": None}


def log(msg):
    STATE["steps"].append(str(msg))
    print("[WPT-FLUIDSIM] %s" % msg, flush=True)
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


def run():
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    uas = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)

    log("shallow component class = %s" % getattr(unreal, "ShallowWaterSimComponent", None))
    cls = step("load BP_FluidSim_01",
               lambda: unreal.load_class(None, "/Water/FluidSimulation/Blueprints/BP_FluidSim_01.BP_FluidSim_01_C"))
    if not cls:
        return

    def spawn():
        act = eas.spawn_actor_from_class(cls, unreal.Vector(14400.0, -13600.0, 60.0),
                                         unreal.Rotator(0, 0, 0))
        act.set_actor_label("FluidSim_Try")
        comps = [c.get_class().get_name() for c in act.get_components_by_class(unreal.ActorComponent)]
        log("components = %s" % ",".join(comps))
        for prop in ("simulation_area_size", "SimulationAreaSize", "resolution", "Resolution"):
            try:
                log("prop %s = %s" % (prop, act.get_editor_property(prop)))
            except Exception:
                pass
        return act.get_name()

    step("spawn BP_FluidSim_01", spawn)
    step("camera", lambda: uas.set_level_viewport_camera_info(
        unreal.Vector(14000.0, -14000.0, 260.0),
        unreal.Rotator(pitch=-8.0, yaw=45.0, roll=0.0)))


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]
    if t == 12:
        run()
    if t == 220:
        step("shot", lambda: unreal.SystemLibrary.execute_console_command(world(), "HighResShot 1920x1080"))
    if t == 280:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup")
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
