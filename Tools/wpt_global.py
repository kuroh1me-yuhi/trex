"""Build the project-wide water setup and the demo world map.

Creates
  /Game/Water/MI_Water_Project        - the project water material (MI of Water_Material_Ocean)
  /Game/Water/M_Water_PT              - simple PBR water for offline Path Tracer shots
  /Game/Water/BP_WaterBodyOcean_Project - WaterBodyOcean subclass whose default material is MI_Water_Project
  /Game/Maps/L_World                  - copy of the water test level, wired to the project material,
                                        with a buoyancy demo actor

Launch:
  UnrealEditor.exe World.uproject /Game/Maps/L_WaterPT_Test \
      -ExecCmds="py E:/gameset/Tools/wpt_global.py"
"""

import json

import unreal

OUT = "E:/gameset/build/wpt-global.json"
STATE = {"tick": 0, "steps": [], "handle": None}


def log(msg):
    STATE["steps"].append(str(msg))
    print("[WPT-GLOBAL] %s" % msg, flush=True)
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


def assets():
    at = unreal.AssetToolsHelpers.get_asset_tools()
    eal = unreal.EditorAssetLibrary
    mel = unreal.MaterialEditingLibrary
    out = {}

    ocean_mat = unreal.load_asset("/Water/Materials/WaterSurface/Water_Material_Ocean")
    log("ocean material = %s" % ocean_mat)

    # --- project water material -------------------------------------
    path = "/Game/Water"
    if not eal.does_directory_exist(path):
        eal.make_directory(path)
    mi_path = path + "/MI_Water_Project"
    if eal.does_asset_exist(mi_path):
        mi = unreal.load_asset(mi_path)
    else:
        mi = at.create_asset("MI_Water_Project", path,
                             unreal.MaterialInstanceConstant,
                             unreal.MaterialInstanceConstantFactoryNew())
    if mi and ocean_mat:
        step("mi.parent", lambda: mel.set_material_instance_parent(mi, ocean_mat))
        try:
            params = [str(p) for p in mel.get_scalar_parameter_names(ocean_mat)]
            log("ocean scalar params: " + ",".join(params[:24]))
        except Exception as exc:  # noqa: BLE001
            log("params FAIL %r" % exc)
        step("mi.save", lambda: eal.save_asset(mi_path))
    out["mi"] = mi

    # --- simple water material for the offline path tracer -----------
    pt_path = path + "/M_Water_PT"
    if eal.does_asset_exist(pt_path):
        mat = unreal.load_asset(pt_path)
    else:
        mat = at.create_asset("M_Water_PT", path, unreal.Material,
                              unreal.MaterialFactoryNew())
        if mat:
            col = mel.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -420, 0)
            col.set_editor_property("constant", unreal.LinearColor(0.015, 0.09, 0.14, 1.0))
            mel.connect_material_property(col, "", unreal.MaterialProperty.MP_BASE_COLOR)
            rough = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -420, 160)
            rough.set_editor_property("r", 0.06)
            mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
            spec = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -420, 260)
            spec.set_editor_property("r", 0.85)
            mel.connect_material_property(spec, "", unreal.MaterialProperty.MP_SPECULAR)
            mel.recompile_material(mat)
            step("m_pt.save", lambda: eal.save_asset(pt_path))
    out["pt_mat"] = mat

    # --- water body blueprint with the project material as CDO --------
    bp_path = path + "/BP_WaterBodyOcean_Project"
    if not eal.does_asset_exist(bp_path):
        def make_bp():
            factory = unreal.BlueprintFactory()
            factory.set_editor_property("parent_class", unreal.WaterBodyOcean)
            bp = at.create_asset("BP_WaterBodyOcean_Project", path, unreal.Blueprint, factory)
            cdo = unreal.get_default_object(bp.generated_class())
            comp = cdo.get_component_by_class(unreal.WaterBodyOceanComponent)
            comp.set_editor_property("water_material", mi)
            unreal.BlueprintEditorLibrary.compile_blueprint(bp)
            unreal.EditorAssetLibrary.save_asset(bp_path)
            return bp.get_path_name()
        step("bp_ocean", make_bp)
    out["bp"] = bp_path
    return out


def world_map(mi):
    eal = unreal.EditorAssetLibrary
    les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)

    src = "/Game/Maps/L_WaterPT_Test"
    dst = "/Game/Maps/L_World"
    if not eal.does_asset_exist(dst):
        step("duplicate_map", lambda: eal.duplicate_asset(src, dst))
    step("open L_World", lambda: les.load_level(dst))
    log("world = %s" % world().get_path_name())

    actors = {a.get_actor_label(): a for a in eas.get_all_level_actors()}
    log("actors " + ",".join(sorted(actors)))

    ocean = actors.get("Ocean")
    if ocean and mi:
        comp = ocean.get_component_by_class(unreal.WaterBodyOceanComponent)
        step("ocean.material",
             lambda: comp.set_editor_property("water_material", mi))

    # buoyancy demo on the water surface in front of the camera
    def spawn_buoyancy():
        cls = unreal.load_class(None, "/Water/Blueprints/BP_BuoyancyExample.BP_BuoyancyExample_C")
        if not cls:
            raise RuntimeError("BP_BuoyancyExample class not found")
        made = []
        for loc in ((14600.0, -13500.0, 120.0), (15300.0, -12700.0, 120.0)):
            act = eas.spawn_actor_from_class(cls, unreal.Vector(*loc), unreal.Rotator(0, 0, 0))
            if act:
                act.set_actor_label("BuoyancyDemo")
                made.append(act.get_name())
        return made

    step("buoyancy", spawn_buoyancy)

    def add_player_start():
        ps = eas.spawn_actor_from_class(unreal.PlayerStart,
                                        unreal.Vector(14000.0, -14500.0, 120.0),
                                        unreal.Rotator(0, 45, 0))
        ps.set_actor_label("PlayerStart")
        return ps.get_name()

    step("playerstart", add_player_start)
    step("save", lambda: les.save_current_level())


def tick(_delta):
    STATE["tick"] += 1
    t = STATE["tick"]
    if t == 10:
        made = assets()
        world_map(made.get("mi"))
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
