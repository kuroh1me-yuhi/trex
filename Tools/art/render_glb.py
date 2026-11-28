"""Render one GLB to a PNG with simple 3-point lighting. Usage:
blender.exe --background --factory-startup --python render_glb.py -- <in.glb> <out.png> [size]
"""
import sys
import bpy
import math
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
src, out = argv[0], argv[1]
size = int(argv[2]) if len(argv) > 2 else 640

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=src)

meshes = [o for o in bpy.context.scene.objects if o.type == 'MESH']
if not meshes:
    raise SystemExit("no mesh imported")

tris = 0
for o in meshes:
    o.data.calc_loop_triangles()
    tris += len(o.data.loop_triangles)

# bounds in world space
mn = Vector((1e9, 1e9, 1e9))
mx = Vector((-1e9, -1e9, -1e9))
for o in meshes:
    for c in o.bound_box:
        w = o.matrix_world @ Vector(c)
        mn = Vector((min(mn.x, w.x), min(mn.y, w.y), min(mn.z, w.z)))
        mx = Vector((max(mx.x, w.x), max(mx.y, w.y), max(mx.z, w.z)))
center = (mn + mx) * 0.5
span = max((mx - mn).x, (mx - mn).y, (mx - mn).z, 0.001)

# ground plane
bpy.ops.mesh.primitive_plane_add(size=span * 6, location=(center.x, center.y, mn.z - 0.001))
ground = bpy.context.object
mat = bpy.data.materials.new("Ground")
mat.use_nodes = True
mat.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.28, 0.28, 0.30, 1)
mat.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.85
ground.data.materials.append(mat)

# lights
def add_light(kind, loc, energy, size_=2.0):
    bpy.ops.object.light_add(type=kind, location=loc)
    L = bpy.context.object
    L.data.energy = energy
    if kind == 'AREA':
        L.data.size = size_
    L.rotation_euler = (math.radians(55), 0, math.radians(35))
    return L

add_light('AREA', (center.x + span * 1.6, center.y - span * 1.6, center.z + span * 1.6), 2200, span * 1.2)
add_light('AREA', (center.x - span * 1.8, center.y - span * 0.8, center.z + span * 0.9), 700, span * 1.2)
add_light('AREA', (center.x, center.y + span * 2.0, center.z + span * 1.2), 900, span * 1.2)

# world
world = bpy.data.worlds.new("W")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs[0].default_value = (0.05, 0.06, 0.08, 1)
world.node_tree.nodes["Background"].inputs[1].default_value = 1.0
bpy.context.scene.world = world

# camera
cam_data = bpy.data.cameras.new("Cam")
cam_data.lens = 50
cam = bpy.data.objects.new("Cam", cam_data)
bpy.context.scene.collection.objects.link(cam)
d = span * 2.1
cam.location = (center.x + d * 0.75, center.y - d * 0.95, center.z + span * 0.55)
direction = center - cam.location
cam.rotation_euler = direction.to_track_quat('-Z', 'Y').to_euler()
bpy.context.scene.camera = cam

sc = bpy.context.scene
sc.render.engine = 'BLENDER_EEVEE_NEXT'
sc.render.resolution_x = size
sc.render.resolution_y = size
sc.render.film_transparent = False
sc.render.filepath = out
bpy.ops.render.render(write_still=True)

print("TRIS", tris)
print("BOUNDS", round((mx - mn).x, 3), round((mx - mn).y, 3), round((mx - mn).z, 3))
print("SAVED", out)
