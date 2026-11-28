import bpy, os, json
out={}
for r in bpy.context.preferences.extensions.repos:
    out[r.module]={"directory":r.directory,"url":getattr(r,"url",""),"enabled":r.enabled}
print("DSHREPOS " + json.dumps(out, ensure_ascii=False))
