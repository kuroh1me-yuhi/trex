# Blender: flat-colour ortho render for area measurement + mask.
import bpy, sys, os

ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
OUT = ARGS[0] if ARGS else r"E:\gameset\renders\measure_ortho.png"
BLEND_CAM = ARGS[1] if len(ARGS) > 1 else "CAM-Ortho"
RES = int(ARGS[2]) if len(ARGS) > 2 else 220

sc = bpy.context.scene
sc.render.engine = 'CYCLES'
sc.cycles.samples = 8
sc.cycles.use_denoising = False
sc.render.film_transparent = True
sc.render.resolution_x = RES
sc.render.resolution_y = RES
sc.render.resolution_percentage = 100
sc.view_settings.view_transform = 'Standard'
sc.view_settings.look = 'None'
sc.view_settings.exposure = 0.0
sc.view_settings.gamma = 1.0
sc.render.image_settings.file_format = 'PNG'
sc.render.image_settings.color_mode = 'RGBA'
sc.render.image_settings.color_depth = '8'
sc.camera = bpy.data.objects[BLEND_CAM]
for ob in bpy.data.objects:
    if ob.name.startswith(("GEO-ground", "GEO-cyc")):
        ob.hide_render = True

# every material -> pure emission of its own base colour
for m in bpy.data.materials:
    if not m.use_nodes:
        continue
    nt = m.node_tree
    bsdf = next((n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED'), None)
    out = next((n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL'), None)
    if not bsdf or not out:
        continue
    col = tuple(bsdf.inputs['Base Color'].default_value)
    e = nt.nodes.new('ShaderNodeEmission')
    e.inputs[0].default_value = col
    e.inputs[1].default_value = 1.0
    nt.links.new(e.outputs[0], out.inputs[0])
    nt.nodes.remove(bsdf)

sc.render.filepath = OUT
bpy.ops.render.render(write_still=True)
print("MEASURE_RENDER", OUT, os.path.getsize(OUT))
