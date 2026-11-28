import bpy, json
out={"attempt":"separate_by_collision"}
try:
    out["r"]=str(bpy.ops.preferences.addon_enable(module="bl_ext.blender_org.separate_by_collision"))
except Exception as e:
    out["err"]="%s: %s" % (type(e).__name__, e)
out["enabled"]=sorted(bpy.context.preferences.addons.keys())
try:
    bpy.ops.wm.save_userpref(); out["save"]="ok"
except Exception as e: out["save"]=str(e)
print("DSHSBC " + json.dumps(out, ensure_ascii=False))
