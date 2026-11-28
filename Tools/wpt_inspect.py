"""Inspect the water setup and re-frame the camera where water actually renders.

Writes build/wpt-inspect.json and (after ~2 s) a HighResShot.
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-inspect.json"
STATE = {"tick": 0, "info": {}, "trace": [], "handle": None}


def log(msg):
    STATE["trace"].append(str(msg))
    print("[WPT-INSPECT] %s" % msg, flush=True)


def dump():
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    uas = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    actors = {a.get_actor_label(): a for a in eas.get_all_level_actors()}
    info = {"labels": sorted(actors)}
    STATE["info"] = info

    zone = actors.get("WaterZone")
    if zone:
        try:
            ext = zone.get_editor_property("ZoneExtent")
            info["zone_extent"] = [ext.x, ext.y]
        except Exception as exc:  # noqa: BLE001
            info["zone_extent_err"] = repr(exc)
        try:
            loc = zone.get_actor_location()
            info["zone_loc"] = [loc.x, loc.y, loc.z]
        except Exception as exc:  # noqa: BLE001
            info["zone_loc_err"] = repr(exc)

    ocean = actors.get("Ocean")
    if ocean:
        comp = ocean.get_component_by_class(unreal.WaterBodyOceanComponent)
        if comp:
            for prop in ("OceanExtents", "CollisionExtents"):
                try:
                    val = comp.get_editor_property(prop)
                    info["ocean_" + prop] = [val.x, val.y] if hasattr(val, "x") else str(val)
                except Exception as exc:  # noqa: BLE001
                    info["ocean_%s_err" % prop] = repr(exc)
        spline = ocean.get_component_by_class(unreal.WaterSplineComponent)
        if spline:
            try:
                n = spline.get_number_of_spline_points()
                info["spline_points"] = n
                pts = []
                for i in range(min(n, 12)):
                    p = spline.get_location_at_spline_point(i, unreal.SplineCoordinateSpace.WORLD)
                    pts.append([round(p.x, 1), round(p.y, 1), round(p.z, 1)])
                info["spline_sample"] = pts
            except Exception as exc:  # noqa: BLE001
                info["spline_err"] = repr(exc)

    # frame the water where it actually exists: 14 km out, looking back at the zone
    try:
        uas.set_level_viewport_camera_info(
            unreal.Vector(14000.0, -14000.0, 900.0),
            unreal.Rotator(pitch=-6.0, yaw=45.0, roll=0.0))
        info["camera"] = "14000,-14000,900"
    except Exception as exc:  # noqa: BLE001
        info["camera_err"] = repr(exc)


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]
    if t == 10:
        try:
            dump()
        except Exception as exc:  # noqa: BLE001
            STATE["info"]["dump_err"] = repr(exc)
        with open(OUT, "w", encoding="utf-8") as fh:
            json.dump(STATE, fh, indent=1, ensure_ascii=False)
        log("dumped")
    if t == 60:
        unreal.SystemLibrary.execute_console_command(
            unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world(),
            "HighResShot 1920x1080")
        log("shot requested")
    if t == 110:
        try:
            unreal.unregister_slate_post_tick_callback(STATE["handle"])
        except Exception:
            pass
        log("done")


log("startup")
STATE["handle"] = unreal.register_slate_post_tick_callback(tick)
