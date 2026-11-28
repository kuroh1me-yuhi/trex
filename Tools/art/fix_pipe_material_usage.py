# S15 - fix R-S13-2: MI_Pipe / MI_PipePump are missing the InstancedStaticMeshes
# usage flag, so packaged builds fall back to the engine Default Material and log
#   Material /Game/Art/Materials/MI_Pipe ... missing usage flag InstancedStaticMeshes!
#
# The pipe instances are drawn by HISM (FactoryWorldView), so the flag is required.
# Set it on the parent material and on the instances, recompile, and re-save all
# three assets (an instance only keeps the flag across launches once it is resaved).
#
# Run:
#   UnrealEditor-Cmd.exe E:\gameset\World.uproject -run=pythonscript
#       -script=E:\gameset\Tools\art\fix_pipe_material_usage.py -unattended -nullrhi -nosplash
import unreal

MAT = "/Game/Art/Materials"
lib = unreal.MaterialEditingLibrary
USAGE = unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES
FLAGS = ("used_with_static_mesh", "used_with_instanced_static_meshes")


def save(asset):
    path = asset.get_path_name().split(".")[0]
    unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False)
    print("S15_USAGE_SAVED %s" % path)


pipe = unreal.EditorAssetLibrary.load_asset("%s/M_Pipe" % MAT)
if pipe is None:
    raise RuntimeError("M_Pipe missing")
for flag in FLAGS:
    try:
        pipe.set_editor_property(flag, True)
    except Exception as exc:  # noqa: BLE001
        print("S15_USAGE_PROP_WARN M_Pipe.%s: %s" % (flag, exc))
print("S15_USAGE_BASE M_Pipe static=%s ism=%s" % (
    pipe.get_editor_property("used_with_static_mesh"),
    pipe.get_editor_property("used_with_instanced_static_meshes")))
lib.recompile_material(pipe)
save(pipe)

for name in ("MI_Pipe", "MI_PipePump"):
    mi = unreal.EditorAssetLibrary.load_asset("%s/%s" % (MAT, name))
    if mi is None:
        print("S15_USAGE_ERROR %s missing" % name)
        continue
    try:
        lib.set_material_usage_override(mi, USAGE, True, True)
    except Exception as exc:  # noqa: BLE001
        print("S15_USAGE_OVERRIDE_WARN %s: %s" % (name, exc))
    lib.update_material_instance(mi)
    save(mi)
    print("S15_USAGE_INSTANCE %s ism=%s override=%s" % (
        name,
        lib.has_material_usage(mi, USAGE),
        lib.has_material_usage_override(mi, USAGE)))

print("S15_USAGE_DONE")
