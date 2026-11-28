# Export the machine collection only to GLB, then report counts.
import bpy, sys, os

args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
out = args[0] if args else r"E:\gameset\mill_final.glb"

bpy.ops.object.select_all(action='DESELECT')
n = 0
for ob in bpy.data.objects:
    if ob.name.startswith("GEO-") and ob.name != "GEO-cyc":
        ob.select_set(True)
        n += 1
print("SELECTED", n)
bpy.ops.export_scene.gltf(
    filepath=out,
    export_format='GLB',
    use_selection=True,
    export_apply=True,
    export_yup=True,
    export_materials='EXPORT',
    export_cameras=False,
    export_lights=False,
)
print("GLB_DONE", out, os.path.getsize(out), "objects", n)
