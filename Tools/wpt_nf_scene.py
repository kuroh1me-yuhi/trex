"""Light and frame the imported NiagaraFluid demo, then save + shoot it.

  UnrealEditor.exe World.uproject /Game/Maps/FluidSimulation \
      -ExecCmds="py E:/gameset/Tools/wpt_nf_scene.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-nf-scene.json"
STATE = {"tick": 0, "steps": [], "handle": None}


def log(msg):
    STATE["steps"].append(str(msg))
    print("[WPT-NFS] %s" % msg, flush=True)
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


def setup():
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    uas = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    actors = {a.get_actor_label(): a for a in eas.get_all_level_actors()}
    log("actors " + ",".join(sorted(actors)))

    cam = actors.get("CameraActor")
    if cam:
        loc = cam.get_actor_location()
        rot = cam.get_actor_rotation()
        log("camera actor %s %s" % (loc, rot))
        step("viewport_camera", lambda: uas.set_level_viewport_camera_info(loc, rot))

    # daylight so the SPH water is readable (the imported map only had skylight + clouds)
    if "WPT_Sun" not in actors:
        def sun():
            s = eas.spawn_actor_from_class(unreal.DirectionalLight,
                                           unreal.Vector(0, 0, 3000),
                                           unreal.Rotator(pitch=-35.0, yaw=40.0, roll=0.0))
            s.set_actor_label("WPT_Sun")
            comp = s.get_component_by_class(unreal.DirectionalLightComponent)
            comp.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
            comp.set_editor_property("intensity", 10.0)
            comp.set_editor_property("atmosphere_sun_light", True)
            return s.get_name()
        step("sun", sun)

    if "WPT_SkyAtmosphere" not in actors:
        step("atmosphere", lambda: eas.spawn_actor_from_class(
            unreal.SkyAtmosphere, unreal.Vector(0, 0, 0), unreal.Rotator(0, 0, 0)).get_name())

    sky = actors.get("SkyLight")
    if sky:
        comp = sky.get_component_by_class(unreal.SkyLightComponent)
        step("skylight", lambda: comp.set_editor_property("real_time_capture", True))
        step("skylight_mobility", lambda: comp.set_editor_property(
            "mobility", unreal.ComponentMobility.MOVABLE))

    step("save", lambda: les.save_current_level())


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]
    if t == 12:
        setup()
    if t == 200:
        step("shot", lambda: unreal.SystemLibrary.execute_console_command(world(), "HighResShot 1920x1080"))
    if t == 260:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup")
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
