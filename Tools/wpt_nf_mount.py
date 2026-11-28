"""Mount the NiagaraFluid rig + its post-process material into L_Water_World and test.

Reproduces what the NiagaraFluid demo map does:
  - NiagaraActor with FluidSimulationSystem
  - SceneCapture2D (DiffuseAndSpecular) -> RT_WaterDiffuseAndSpecular, FINAL_COLOR_HDR
  - SceneCapture2D (Thickness)          -> RT_WaterThickness,          SCENE_COLOR_HDR
  - unbound PostProcessVolume with PP_Composite_Inst as a blendable

Nothing is saved; the test leaves L_Water_World.umap untouched.

  UnrealEditor.exe World.uproject /Game/Maps/L_Water_World \
      -ExecCmds="py E:/gameset/Tools/wpt_nf_mount.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-nf-mount.json"
STATE = {"tick": 0, "steps": [], "handle": None}
CAPTURES = []
CAM = (14000.0, -14000.0, 260.0)
ROT = (-4.0, 45.0, 0.0)


def log(msg):
    STATE["steps"].append(str(msg))
    print("[WPT-NFM] %s" % msg, flush=True)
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


def mount():
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    uas = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    base = "/Game/VFXCollections/FluidSimulation/"

    step("camera", lambda: uas.set_level_viewport_camera_info(
        unreal.Vector(*CAM), unreal.Rotator(pitch=ROT[0], yaw=ROT[1], roll=ROT[2])))

    # 1) fluid simulation actor
    def spawn_fluid():
        sys = unreal.load_asset(base + "FluidSimulationSystem")
        act = eas.spawn_actor_from_class(unreal.NiagaraActor,
                                         unreal.Vector(15150.0, -13100.0, 260.0),
                                         unreal.Rotator(0, 0, 0))
        act.set_actor_label("NF_FluidSystem")
        act.set_actor_scale3d(unreal.Vector(1.6, 1.6, 1.6))
        comp = act.get_component_by_class(unreal.NiagaraComponent)
        comp.set_editor_property("asset", sys)
        comp.activate(True)
        return act.get_name()
    step("fluid_actor", spawn_fluid)

    # 2) scene captures that feed the RTs
    def spawn_capture(label, rt_name, source, offset):
        rt = unreal.load_asset(base + rt_name)
        act = eas.spawn_actor_from_class(unreal.SceneCapture2D,
                                         unreal.Vector(CAM[0] + offset, CAM[1], CAM[2]),
                                         unreal.Rotator(pitch=ROT[0], yaw=ROT[1], roll=ROT[2]))
        act.set_actor_label(label)
        comp = act.get_component_by_class(unreal.SceneCaptureComponent2D)
        comp.set_editor_property("texture_target", rt)
        comp.set_editor_property("capture_source", source)
        comp.set_editor_property("capture_every_frame", True)
        comp.set_editor_property("fov_angle", 90.0)
        comp.set_editor_property("capture_sort_priority", 1)
        CAPTURES.append(comp)
        return act.get_name()
    step("capture_diffuse", lambda: spawn_capture(
        "NF_Capture_Diffuse", "RT_WaterDiffuseAndSpecular",
        unreal.SceneCaptureSource.SCS_FINAL_COLOR_HDR, 0.0))
    step("capture_thickness", lambda: spawn_capture(
        "NF_Capture_Thickness", "RT_WaterThickness",
        unreal.SceneCaptureSource.SCS_SCENE_COLOR_HDR, 10.0))

    # 3) post-process volume carrying PP_Composite_Inst
    def mount_pp():
        mi = unreal.load_asset(base + "PP_Composite_Inst")
        ppv = eas.spawn_actor_from_class(unreal.PostProcessVolume,
                                         unreal.Vector(*CAM), unreal.Rotator(0, 0, 0))
        ppv.set_actor_label("NF_PostProcess")
        ppv.set_editor_property("unbound", True)
        blendable = unreal.WeightedBlendable()
        blendable.set_editor_property("weight", 0.5)
        blendable.set_editor_property("object", mi)
        wb = unreal.WeightedBlendables()
        wb.set_editor_property("array", [blendable])
        pps = unreal.PostProcessSettings()
        pps.set_editor_property("weighted_blendables", wb)
        ppv.set_editor_property("settings", pps)
        return ppv.get_name()
    step("post_process", mount_pp)


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]
    if t == 12:
        mount()
    if t > 20 and t % 10 == 0:
        for c in CAPTURES:
            try:
                c.capture_scene()
            except Exception:
                pass
    if t == 240:
        for name in ("RT_WaterDiffuseAndSpecular", "RT_WaterThickness"):
            try:
                rt = unreal.load_asset("/Game/VFXCollections/FluidSimulation/" + name)
                log("rt %s size=%s fmt=%s" % (name, rt.get_editor_property("size_x"),
                                              rt.get_editor_property("render_target_format")))
            except Exception as exc:  # noqa: BLE001
                log("rt %s FAIL %r" % (name, exc))
        step("shot", lambda: unreal.SystemLibrary.execute_console_command(world(), "HighResShot 1920x1080"))
    if t == 300:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup")
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
