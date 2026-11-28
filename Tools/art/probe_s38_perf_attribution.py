"""S38 perf attribution helper (temporary): reparent MI_PipePlastic to a cheap
opaque lit material so `world.pipeitems on` perf can be measured without the
translucent forward-shaded plastic shader. Not part of the deliverable; the real
material is restored by re-running Tools/art/make_s38_plastic.py.
"""
import unreal

MI = "/Game/Art/Materials/MI_PipePlastic"
CHEAP = "/Game/Art/Materials/MI_Metal"

lib = unreal.MaterialEditingLibrary
mi = unreal.EditorAssetLibrary.load_asset(MI)
parent = unreal.EditorAssetLibrary.load_asset(CHEAP)
print("S38_TMP parent before = %s" % (mi.get_editor_property("parent"),))
lib.set_material_instance_parent(mi, parent)
unreal.EditorAssetLibrary.save_asset(MI, only_if_is_dirty=False)
print("S38_TMP MI_PipePlastic parent -> %s" % CHEAP)
print("S38_TMP DONE")
