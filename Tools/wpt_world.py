"""Wire the demo world map to the project-wide water assets and shoot it.

Opened directly from the command line (loading a freshly duplicated level from
Python crashed the editor, so the map is passed on the command line instead):

  UnrealEditor.exe World.uproject /Game/Maps/L_World \
      -ExecCmds="py E:/gameset/Tools/wpt_world.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-world.json"
STATE = {"tick": 0, "steps": [], "handle": None}


def log(msg):
    STATE["steps"].append(str(msg))
    print("[WPT-WORLD] %s" % msg, flush=True)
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
    les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    actors = {a.get_actor_label(): a for a in eas.get_all_level_actors()}
    log("world %s actors %s" % (world().get_path_name(), ",".join(sorted(actors))))

    mi = unreal.load_asset("/Game/Water/MI_Water_Project")
    ocean = actors.get("Ocean")
    if ocean and mi:
        comp = ocean.get_component_by_class(unreal.WaterBodyOceanComponent)
        step("ocean.material", lambda: comp.set_editor_property("water_material", mi))

    loc = unreal.Vector(14000.0, -14000.0, 260.0)
    rot = unreal.Rotator(pitch=-4.0, yaw=45.0, roll=0.0)
    step("camera", lambda: uas.set_level_viewport_camera_info(loc, rot))

    cls = unreal.load_class(None, "/Water/Blueprints/BP_BuoyancyExample.BP_BuoyancyExample_C")
    log("buoyancy class = %s" % cls)

    def spawn_buoyancy():
        if not cls:
            raise RuntimeError("class missing")
        made = []
        for i, pos in enumerate(((14650.0, -13450.0, 150.0), (15350.0, -12650.0, 150.0))):
            act = eas.spawn_actor_from_class(cls, unreal.Vector(*pos), unreal.Rotator(0, 30 * i, 0))
            if act:
                act.set_actor_label("BuoyancyDemo_%d" % i)
                made.append(act.get_name())
        return made

    step("buoyancy", spawn_buoyancy)

    def add_player_start():
        ps = eas.spawn_actor_from_class(unreal.PlayerStart,
                                        unreal.Vector(14000.0, -14500.0, 140.0),
                                        unreal.Rotator(0, 45, 0))
        ps.set_actor_label("PlayerStart_Main")
        return ps.get_name()

    step("playerstart", add_player_start)
    step("save", lambda: les.save_current_level())


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]
    if t == 20:
        run()
    if t == 200:
        try:
            unreal.SystemLibrary.execute_console_command(world(), "HighResShot 1920x1080")
            log("shot requested")
        except Exception as exc:  # noqa: BLE001
            log("shot FAIL %r" % exc)
    if t == 260:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup")
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
