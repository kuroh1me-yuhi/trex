import bpy, math, os
from mathutils import Vector

# ---- clean scene ----
bpy.ops.wm.read_factory_settings(use_empty=True)

# ---- import reference mesh ----
bpy.ops.wm.obj_import(filepath='E:/web/download/pump_ref/ref.obj',
                      forward_axis='Y', up_axis='Z')
objs = [o for o in bpy.context.scene.objects if o.type == 'MESH']
print('imported objects:', len(objs), [o.name for o in objs])
obj = objs[0]
for o in objs[1:]:
    pass
bpy.context.view_layer.objects.active = obj
obj.select_set(True)

# bounds
mn = Vector((1e9, 1e9, 1e9)); mx = Vector((-1e9, -1e9, -1e9))
for v in obj.data.vertices:
    co = obj.matrix_world @ v.co
    for i in range(3):
        mn[i] = min(mn[i], co[i]); mx[i] = max(mx[i], co[i])
print('bounds', tuple(mn), tuple(mx), 'size', tuple(mx - mn))

size = mx - mn
scale = 0.30 / size.z
obj.scale = (scale, scale, scale)
bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
# recenter: xy center to 0, bottom to 0
mn = Vector((1e9, 1e9, 1e9)); mx = Vector((-1e9, -1e9, -1e9))
for v in obj.data.vertices:
    co = obj.matrix_world @ v.co
    for i in range(3):
        mn[i] = min(mn[i], co[i]); mx[i] = max(mx[i], co[i])
obj.location.x -= (mn.x + mx.x) / 2
obj.location.y -= (mn.y + mx.y) / 2
obj.location.z -= mn.z
bpy.ops.object.transform_apply(location=True, rotation=False, scale=False)

# smooth shading with sharp edges
bpy.ops.object.shade_smooth()
obj.data.set_sharp_from_angle(angle=math.radians(30))

# ---- table ----
bpy.ops.mesh.primitive_plane_add(size=3, location=(0, 0, 0))
table = bpy.context.object
table.name = 'Table'
mat = bpy.data.materials.new('Wood')
mat.use_nodes = True
bsdf = mat.node_tree.nodes['Principled BSDF']
bsdf.inputs['Base Color'].default_value = (0.35, 0.22, 0.12, 1)
bsdf.inputs['Roughness'].default_value = 0.55
table.data.materials.append(mat)

# ---- lights ----
def area(name, loc, energy, size, color=(1, 1, 1)):
    d = bpy.data.lights.new(name, 'AREA')
    d.energy = energy
    d.size = size
    d.color = color
    o = bpy.data.objects.new(name, d)
    bpy.context.collection.objects.link(o)
    o.location = loc
    return o

key = area('Key', (1.2, -1.4, 1.6), 350, 1.2, (1.0, 0.96, 0.9))
fill = area('Fill', (-1.6, -0.8, 0.9), 120, 1.5, (0.85, 0.9, 1.0))
rim = area('Rim', (0.4, 1.8, 1.2), 220, 1.0, (1.0, 1.0, 1.0))

# look targets
for L, tgt in [(key, (0, 0, 0.15)), (fill, (0, 0, 0.15)), (rim, (0, 0, 0.15))]:
    c = L.constraints.new('TRACK_TO')
    c.target = table
    c.track_axis = 'TRACK_NEGATIVE_Z'
    c.up_axis = 'UP_Y'

# ---- world ----
world = bpy.data.worlds.new('W')
bpy.context.scene.world = world
world.use_nodes = True
bg = world.node_tree.nodes['Background']
bg.inputs[0].default_value = (0.78, 0.79, 0.80, 1)
bg.inputs[1].default_value = 0.6

# ---- camera ----
cam_data = bpy.data.cameras.new('Cam')
cam_data.lens = 60
cam = bpy.data.objects.new('Cam', cam_data)
bpy.context.collection.objects.link(cam)
bpy.context.scene.camera = cam

target = bpy.data.objects.new('CamTarget', None)
bpy.context.collection.objects.link(target)
target.location = (0, 0, 0.16)
c = cam.constraints.new('TRACK_TO')
c.target = target
c.track_axis = 'TRACK_NEGATIVE_Z'
c.up_axis = 'UP_Y'

# ---- render settings ----
scene = bpy.context.scene
scene.render.engine = 'BLENDER_EEVEE_NEXT'
scene.eevee.taa_render_samples = 48
scene.render.resolution_x = 800
scene.render.resolution_y = 800
scene.render.film_transparent = False
scene.view_settings.view_transform = 'AgX'
scene.view_settings.look = 'AgX - Medium High Contrast'

views = {
    'front':  (0.0, -0.95, 0.55),
    'quarter': (0.72, -0.72, 0.62),
    'side':   (0.95, 0.0, 0.55),
    'back':   (0.0, 0.95, 0.55),
}
os.makedirs('E:/gameset/ref_views', exist_ok=True)
for name, loc in views.items():
    cam.location = loc
    scene.render.filepath = 'E:/gameset/ref_views/ref_%s.png' % name
    bpy.ops.render.render(write_still=True)
    print('rendered', name)

bpy.ops.wm.save_as_mainfile(filepath='E:/gameset/ref_views/ref.blend')
print('SAVED', 'E:/gameset/ref_views/ref.blend')
