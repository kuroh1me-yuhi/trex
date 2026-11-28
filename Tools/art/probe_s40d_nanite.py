import unreal
names = [n for n in dir(unreal) if "Nanite" in n or "nanite" in n]
unreal.log("S40D_PROBE nanite_names=%s" % names)
m = unreal.EditorAssetLibrary.load_asset("/Game/Art/Intro/Rocket/Gantry/SM_S40D_Gantry")
unreal.log("S40D_PROBE gantry_nanite=%s" % m.get_editor_property("nanite_settings"))
r = unreal.EditorAssetLibrary.load_asset("/Game/Art/Intro/Rocket/Rocket/SM_S40D_SaturnV")
unreal.log("S40D_PROBE rocket=%s tris=%d slots=%s" % (r.get_path_name(), r.get_num_triangles(0), [str(s.get_editor_property("material_slot_name")) for s in r.get_editor_property("static_materials")]))
l = unreal.EditorAssetLibrary.load_asset("/Game/Art/Intro/Rocket/Launcher/SM_S40D_MobileLauncher")
unreal.log("S40D_PROBE launcher=%s tris=%d slots=%s" % (l.get_path_name(), l.get_num_triangles(0), [str(s.get_editor_property("material_slot_name")) for s in l.get_editor_property("static_materials")]))
