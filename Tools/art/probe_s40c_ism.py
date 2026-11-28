# -*- coding: utf-8 -*-
"""S40c 探针：ISM 组件能否在 pythonscript commandlet 里建；LOD 能否生成。"""
import unreal

actor = unreal.Actor
for name in ("add_instance_component", "add_component_by_class", "get_components_by_class"):
    unreal.log("S40C_PROBE Actor.%s=%s" % (name, hasattr(actor, name)))

sub = None
try:
    sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
except Exception as exc:  # noqa: BLE001
    unreal.log("S40C_PROBE StaticMeshEditorSubsystem get failed: %s" % exc)
unreal.log("S40C_PROBE StaticMeshEditorSubsystem=%r" % (sub,))

levels = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.log("S40C_PROBE world=%r" % (world,))

spawned = actors.spawn_actor_from_class(unreal.Actor, unreal.Vector(0, 0, 0), unreal.Rotator(0, 0, 0))
unreal.log("S40C_PROBE spawned=%r" % (spawned,))
try:
    comp = unreal.new_object(unreal.HierarchicalInstancedStaticMeshComponent, spawned)
    unreal.log("S40C_PROBE new_object ok comp=%r" % (comp,))
    comp.set_static_mesh(unreal.EditorAssetLibrary.load_asset("/Engine/BasicShapes/Cube.Cube"))
    try:
        spawned.add_instance_component(comp)
        unreal.log("S40C_PROBE add_instance_component ok")
    except Exception as exc:  # noqa: BLE001
        unreal.log("S40C_PROBE add_instance_component failed: %s" % exc)
    ok = comp.add_instance(unreal.Transform(), False)
    unreal.log("S40C_PROBE add_instance=%s count=%s" % (ok, comp.get_instance_count()))
    comp.register_component()
    unreal.log("S40C_PROBE register ok total=%s" % comp.get_instance_count())
except Exception as exc:  # noqa: BLE001
    unreal.log("S40C_PROBE ISM failed: %s" % exc)

unreal.log("S40C_PROBE_OK")
