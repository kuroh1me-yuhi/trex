# Render one camera view to a file; prints a one-line receipt.
import bpy, sys, os

args = sys.argv[sys.argv.index("--") + 1:]
out, cam = args[0], args[1]
res = int(args[2]) if len(args) > 2 else 900
spp = int(args[3]) if len(args) > 3 else 64
trans = (len(args) > 4 and args[4] == "alpha")

sc = bpy.context.scene
ob = bpy.data.objects[cam]
sc.camera = ob
sc.render.resolution_x = res
sc.render.resolution_y = res
sc.render.resolution_percentage = 100
sc.cycles.samples = spp
sc.render.film_transparent = trans
sc.render.image_settings.file_format = 'PNG'
sc.render.image_settings.color_mode = 'RGBA' if trans else 'RGB'
sc.render.filepath = out
bpy.ops.render.render(write_still=True)
print("RENDER_DONE", out, os.path.getsize(out), cam, res, spp)
