"""Probe the NiagaraFluid demo map: renderers, scene-capture settings, PP blendables.

  UnrealEditor.exe World.uproject /Game/Maps/FluidSimulation \
      -ExecCmds="py E:/gameset/Tools/wpt_nf_probe.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-nf-probe.json"
STATE = {"tick": 0, "info": {}, "handle": None}

PROPS_SC = (
    "texture_target", "capture_source", "capture_every_frame", "fov_angle",
    "projection_type", "post_process_blendables", "capture_sort_priority",
    "primitive_render_mode", "enable_post_process", "max_view_distance",
    "ortho_width", "show_flag_settings",
)
PROPS_CAM = ("post_process_settings",)


def log(msg):
    print("[WPT-NFP] %s" % msg, flush=True)
    STATE["info"].setdefault("log", []).append(str(msg))


def dump():
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    out = {"actors": {}}
    for a in eas.get_all_level_actors():
        entry = {"class": a.get_class().get_name(),
                 "loc": [round(v, 1) for v in (a.get_actor_location().x,
                                               a.get_actor_location().y,
                                               a.get_actor_location().z)],
                 "scale": [round(v, 3) for v in (a.get_actor_scale3d().x,
                                                 a.get_actor_scale3d().y,
                                                 a.get_actor_scale3d().z)]}
        if a.get_class().get_name() == "SceneCapture2D":
            comp = a.get_component_by_class(unreal.SceneCaptureComponent2D)
            sc = {}
            for p in PROPS_SC:
                try:
                    v = comp.get_editor_property(p)
                    sc[p] = str(v)
                except Exception:
                    pass
            entry["scene_capture"] = sc
        if a.get_class().get_name() == "CameraActor":
            cam = a.get_component_by_class(unreal.CameraComponent)
            try:
                pps = cam.get_editor_property("post_process_settings")
                entry["pp"] = {
                    "weighted_blendables": str(pps.weighted_blendables),
                    "bloom": pps.bloom_intensity,
                    "auto_exposure": str(pps.auto_exposure_method),
                }
            except Exception as exc:  # noqa: BLE001
                entry["pp_err"] = repr(exc)
        if a.get_class().get_name() == "NiagaraActor":
            comp = a.get_component_by_class(unreal.NiagaraComponent)
            try:
                entry["niagara_asset"] = str(comp.get_editor_property("asset"))
            except Exception:
                pass
        out["actors"][a.get_actor_label()] = entry

    # renderer / material info of the Niagara system
    try:
        sys = unreal.load_asset("/Game/VFXCollections/FluidSimulation/FluidSimulationSystem")
        out["system_class"] = sys.get_class().get_name() if sys else None
    except Exception as exc:  # noqa: BLE001
        out["system_err"] = repr(exc)

    for name in ("PP_Composite_Inst", "PP_DiffuseAndSpecular_Inst"):
        try:
            mi = unreal.load_asset("/Game/VFXCollections/FluidSimulation/" + name)
            mel = unreal.MaterialEditingLibrary
            out[name] = {
                "class": mi.get_class().get_name() if mi else None,
                "parent": str(mel.get_material_instance_parent(mi)) if mi else None,
                "blend_modes": str(mi.get_editor_property("blend_mode")) if mi else None,
            }
            try:
                tex = mel.get_material_instance_texture_parameter_value(mi, "RT_WaterDiffuseAndSpecular")
                out[name]["tex_param"] = str(tex)
            except Exception:
                pass
        except Exception as exc:  # noqa: BLE001
            out[name + "_err"] = repr(exc)

    STATE["info"] = out
    with open(OUT, "w", encoding="utf-8") as fh:
        json.dump(STATE, fh, indent=1, ensure_ascii=False, default=str)
    log("dumped %d actors" % len(out["actors"]))


def tick(_delta):
    STATE["tick"] += 1
    if STATE["tick"] == 15:
        dump()
    if STATE["tick"] == 30:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup")
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
