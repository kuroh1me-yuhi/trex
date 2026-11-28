"""Probe the imported NiagaraFluid demo map and shoot it.

  UnrealEditor.exe World.uproject /Game/Maps/FluidSimulation \
      -ExecCmds="py E:/gameset/Tools/wpt_niagarafluid.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-niagarafluid.json"
STATE = {"tick": 0, "steps": [], "handle": None}


def log(msg):
    STATE["steps"].append(str(msg))
    print("[WPT-NF] %s" % msg, flush=True)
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


def probe():
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    uas = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    actors = list(eas.get_all_level_actors())
    log("world %s" % world().get_path_name())
    for a in actors:
        log("actor %s (%s)" % (a.get_actor_label(), a.get_class().get_name()))
    for a in actors:
        if "Niagara" in a.get_class().get_name():
            comp = a.get_component_by_class(unreal.NiagaraComponent)
            if comp:
                step("niagara.activate", lambda c=comp: c.activate(True))
                step("niagara.asset", lambda c=comp: c.get_editor_property("asset"))
    # frame whatever is in the map
    step("focus_all", lambda: unreal.SystemLibrary.execute_console_command(world(), "ShowFlag.Niagara 1"))


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]
    if t == 12:
        probe()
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
