import bpy, bmesh, math, os
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.unit_settings.system = 'METRIC'

col = bpy.data.collections.new('WaterPump')
scene.collection.children.link(col)
bpy.context.view_layer.active_layer_collection = bpy.context.view_layer.layer_collection.children[col.name]

def mat(name, color, rough, metal=0.0, coat=0.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    n = m.node_tree.nodes.get('Principled BSDF')
    n.inputs['Base Color'].default_value = (*color, 1)
    n.inputs['Roughness'].default_value = rough
    n.inputs['Metallic'].default_value = metal
    try:
        n.inputs['Coat Weight'].default_value = coat
    except Exception:
        pass
    m.diffuse_color = (*color, 1)
    return m

M = {}
M['blue']    = mat('Paint_Blue',    (0.012, 0.040, 0.140), 0.42, 0.0, 0.15)
M['ivory']   = mat('Paint_Ivory',   (0.640, 0.615, 0.545), 0.42, 0.0, 0.12)
M['yellow']  = mat('Paint_Yellow',  (0.520, 0.330, 0.010), 0.46, 0.0, 0.08)
M['steel']   = mat('Steel_Bright',  (0.380, 0.380, 0.390), 0.34, 1.0)
M['dark']    = mat('Steel_Dark',    (0.045, 0.048, 0.052), 0.50, 1.0)
M['rubber']  = mat('Rubber',        (0.010, 0.010, 0.011), 0.80, 0.0)
M['brass']   = mat('Brass',         (0.480, 0.300, 0.080), 0.38, 1.0)
M['motor']   = mat('Motor_Blue',    (0.028, 0.048, 0.105), 0.40, 0.10, 0.18)

def finish(o, material, bevel=0.0, smooth=True, angle=38, segs=2):
    if material:
        o.data.materials.append(material)
    if bevel > 0:
        m = o.modifiers.new('Bevel', 'BEVEL')
        m.width = bevel
        m.segments = segs
        m.limit_method = 'ANGLE'
        m.angle_limit = math.radians(40)
    if smooth:
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.shade_smooth()
        o.data.set_sharp_from_angle(angle=math.radians(angle))
    return o

def cyl(name, r, depth, loc, axis='Z', verts=48, r2=None, mat=None, bevel=0.0):
    rot = {'Z': (0, 0, 0), 'X': (0, math.pi / 2, 0), 'Y': (math.pi / 2, 0, 0)}[axis]
    if r2 is None:
        bpy.ops.mesh.primitive_cylinder_add(vertices=verts, radius=r, depth=depth,
                                            end_fill_type='NGON', location=loc, rotation=rot)
    else:
        bpy.ops.mesh.primitive_cone_add(vertices=verts, radius1=r, radius2=r2, depth=depth,
                                        end_fill_type='NGON', location=loc, rotation=rot)
    o = bpy.context.object
    o.name = name
    return finish(o, mat, bevel)

def box(name, size, loc, rot=(0, 0, 0), mat=None, bevel=0.0):
    bpy.ops.mesh.primitive_cube_add(size=1, location=loc, rotation=rot)
    o = bpy.context.object
    o.name = name
    o.scale = size
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    return finish(o, mat, bevel)

def torus(name, major, minor, loc, axis='Z', mat=None, maj_seg=64, min_seg=12):
    rot = {'Z': (0, 0, 0), 'X': (0, math.pi / 2, 0), 'Y': (math.pi / 2, 0, 0)}[axis]
    bpy.ops.mesh.primitive_torus_add(major_radius=major, minor_radius=minor,
                                     major_segments=maj_seg, minor_segments=min_seg,
                                     location=loc, rotation=rot)
    o = bpy.context.object
    o.name = name
    return finish(o, mat)

def bar(name, p1, p2, w, d, mat=None, bevel=0.0):
    p1 = Vector(p1); p2 = Vector(p2)
    v = p2 - p1
    bpy.ops.mesh.primitive_cube_add(size=1, location=(p1 + p2) / 2)
    o = bpy.context.object
    o.name = name
    o.scale = (w, d, v.length)
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    o.rotation_mode = 'QUATERNION'
    o.rotation_quaternion = v.to_track_quat('Z', 'Y')
    return finish(o, mat, bevel)

def bolt(name, loc, axis, r=0.0052, h=0.006, washer=True):
    vec = {'Z': Vector((0, 0, 1)), 'X': Vector((1, 0, 0)), 'Y': Vector((0, 1, 0))}[axis]
    out = Vector(loc)
    out_objs = []
    if washer:
        w = cyl(name + '_w', r * 1.55, 0.0018, out + vec * 0.0009, axis=axis, verts=18, mat=M['steel'])
        out_objs.append(w)
    b = cyl(name + '_h', r, h, out + vec * (h / 2 + (0.0018 if washer else 0)),
            axis=axis, verts=6, mat=M['steel'], bevel=0.0007)
    out_objs.append(b)
    return out_objs

def bolt_ring(prefix, center, axis, ring_r, count, phase=0.0, r=0.0052, h=0.006):
    center = Vector(center)
    vec = {'Z': Vector((0, 0, 1)), 'X': Vector((1, 0, 0)), 'Y': Vector((0, 1, 0))}[axis]
    u = {'Z': Vector((1, 0, 0)), 'X': Vector((0, 1, 0)), 'Y': Vector((1, 0, 0))}[axis]
    v = vec.cross(u)
    objs = []
    for i in range(count):
        a = phase + 2 * math.pi * i / count
        p = center + (u * math.cos(a) + v * math.sin(a)) * ring_r
        objs += bolt('%s_%02d' % (prefix, i), p, axis, r=r, h=h)
    for o in bpy.context.selected_objects:
        o.select_set(False)
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.object.join()
    j = bpy.context.object
    j.name = prefix
    return j

# ------------------------------------------------------------------ VOLUTE (solid spiral + tangential neck)
Z0, Z1 = 0.175, 0.238
R0, R1, L = 0.058, 0.100, 0.046
N = 150

pts = []
for i in range(N + 1):
    t = i / N
    phi = math.radians(-90 + 360 * t)
    r = R0 + (R1 - R0) * (t ** 0.9)
    pts.append((r * math.cos(phi), r * math.sin(phi)))
pts[-1] = (0.0, -R1)
# neck outer wall : (0,-R1) -> (L,-R1)
pts.append((L, -R1))
# neck end
pts.append((L, -R0))
# neck inner wall back to start
pts.append((0.0, -R0))

bm = bmesh.new()
bot = [bm.verts.new((x, y, Z0)) for (x, y) in pts]
top = [bm.verts.new((x, y, Z1)) for (x, y) in pts]
n = len(pts)
bm.faces.new(tuple(reversed(bot)))
bm.faces.new(tuple(top))
for i in range(n):
    j = (i + 1) % n
    bm.faces.new((bot[i], bot[j], top[j], top[i]))
bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
me = bpy.data.meshes.new('Volute_Body')
bm.to_mesh(me); bm.free()
volute = bpy.data.objects.new('Volute_Body', me)
col.objects.link(volute)
me.materials.append(M['blue'])
me.polygons.foreach_set('use_smooth', [True] * len(me.polygons))
me.set_sharp_from_angle(angle=math.radians(38))
bv = volute.modifiers.new('Bevel', 'BEVEL')
bv.width = 0.0035; bv.segments = 2; bv.limit_method = 'ANGLE'; bv.angle_limit = math.radians(50)

# bottom inlet boss + ring
cyl('Volute_InletBoss', 0.054, 0.014, (0, 0, 0.171), verts=48, mat=M['blue'], bevel=0.002)
cyl('Volute_InletRing', 0.048, 0.016, (0, 0, 0.162), verts=48, mat=M['blue'], bevel=0.002)
cyl('Volute_InletBore', 0.038, 0.008, (0, 0, 0.1555), verts=40, mat=M['dark'])
bolt_ring('Volute_InletBolts', (0, 0, 0.1535), 'Z', 0.042, 6, phase=math.pi / 6, r=0.0044, h=0.005)

# top cover + dome + bearing housing
cyl('Volute_Cover', 0.074, 0.013, (0, 0, 0.2445), verts=64, mat=M['blue'], bevel=0.0025)
cyl('Volute_CoverDome', 0.056, 0.009, (0, 0, 0.2555), verts=48, mat=M['blue'], bevel=0.002)
cyl('Bearing_Flange', 0.047, 0.010, (0, 0, 0.2645), verts=48, mat=M['blue'], bevel=0.002)
cyl('Bearing_Housing', 0.033, 0.032, (0, 0, 0.285), verts=40, mat=M['blue'], bevel=0.0025)
cyl('Bearing_Cap', 0.029, 0.007, (0, 0, 0.3045), verts=40, mat=M['motor'], bevel=0.0015)
bolt_ring('Cover_Bolts', (0, 0, 0.251), 'Z', 0.066, 10, phase=math.pi / 10, r=0.0044, h=0.005)
bolt_ring('Bearing_Bolts', (0, 0, 0.2695), 'Z', 0.040, 6, phase=math.pi / 6, r=0.0040, h=0.0045)
for i in range(5):
    a = 2 * math.pi * i / 5 + math.pi / 2
    box('Cover_Rib_%d' % i, (0.026, 0.007, 0.004),
        (0.052 * math.cos(a), 0.052 * math.sin(a), 0.2595), rot=(0, 0, a),
        mat=M['blue'], bevel=0.0008)
cyl('Priming_Plug', 0.010, 0.012, (-0.048, -0.020, 0.252), verts=6, mat=M['brass'])
cyl('Priming_Knob', 0.008, 0.010, (-0.048, -0.020, 0.262), verts=16, mat=M['brass'], bevel=0.001)
cyl('Drain_Plug', 0.009, 0.014, (0.040, -0.040, 0.174), verts=6, mat=M['brass'])
cyl('Drain_Spout', 0.0045, 0.010, (0.040, -0.040, 0.165), verts=12, mat=M['brass'])

# outlet flange (neck points +X at y=-0.079)
cyl('Outlet_Flange', 0.036, 0.013, (0.0525, -0.079, 0.2065), axis='X', verts=40, mat=M['blue'], bevel=0.002)
bolt_ring('Outlet_Bolts', (0.0605, -0.079, 0.2065), 'X', 0.029, 6, phase=math.pi / 6, r=0.0038, h=0.0045)
cyl('Outlet_Bore', 0.026, 0.004, (0.0605, -0.079, 0.2065), axis='X', verts=32, mat=M['dark'])

# ------------------------------------------------------------------ SUCTION
cyl('Suction_Column', 0.040, 0.056, (0, 0, 0.130), verts=48, mat=M['ivory'], bevel=0.002)
cyl('Suction_BlueBand', 0.0415, 0.011, (0, 0, 0.118), verts=48, mat=M['blue'], bevel=0.0015)
cyl('Suction_YellowStripe', 0.0415, 0.0035, (0, 0, 0.1445), verts=48, mat=M['yellow'])
cyl('Suction_BottomFlange', 0.052, 0.011, (0, 0, 0.1035), verts=48, mat=M['blue'], bevel=0.002)
bolt_ring('Suction_BotBolts', (0, 0, 0.0975), 'Z', 0.044, 8, phase=math.pi / 8, r=0.0040, h=0.0045)

# strainer
cyl('Strainer_Cone', 0.054, 0.070, (0, 0, 0.061), verts=48, r2=0.010, mat=M['dark'], bevel=0.002)
for i in range(12):
    a = 2 * math.pi * i / 12
    p1 = (0.0545 * math.cos(a), 0.0545 * math.sin(a), 0.095)
    p2 = (0.012 * math.cos(a), 0.012 * math.sin(a), 0.026)
    bar('Strainer_Rib_%d' % i, p1, p2, 0.0042, 0.0065, mat=M['dark'], bevel=0.0007)
for z, rr in ((0.085, 0.0435), (0.069, 0.0325), (0.050, 0.0205), (0.036, 0.0125)):
    torus('Strainer_Ring_%d' % int(z * 1000), rr, 0.0022, (0, 0, z), mat=M['dark'], maj_seg=44, min_seg=8)
bpy.ops.mesh.primitive_uv_sphere_add(segments=24, ring_count=12, radius=0.0125, location=(0, 0, 0.027))
tip = bpy.context.object
tip.name = 'Strainer_Tip'
finish(tip, M['dark'])

print('STAGE1 objects:', len([o for o in bpy.data.objects if o.type == 'MESH']))

# ------------------------------------------------------------------ preview
bpy.ops.mesh.primitive_plane_add(size=3, location=(0, 0, 0))
table = bpy.context.object
table.name = 'Table'
wm = bpy.data.materials.new('Wood_Preview')
wm.use_nodes = True
b = wm.node_tree.nodes['Principled BSDF']
b.inputs['Base Color'].default_value = (0.26, 0.15, 0.08, 1)
b.inputs['Roughness'].default_value = 0.6
table.data.materials.append(wm)

def area(name, loc, energy, size, color=(1, 1, 1)):
    d = bpy.data.lights.new(name, 'AREA')
    d.energy = energy; d.size = size; d.color = color
    o = bpy.data.objects.new(name, d)
    col.objects.link(o); o.location = loc
    t = bpy.data.objects.new(name + '_t', None)
    col.objects.link(t); t.location = (0, 0, 0.30)
    c = o.constraints.new('TRACK_TO'); c.target = t
    c.track_axis = 'TRACK_NEGATIVE_Z'; c.up_axis = 'UP_Y'
    return o

area('Key', (0.9, -1.1, 1.3), 220, 0.7, (1.0, 0.95, 0.86))
area('Fill', (-1.3, -0.7, 0.8), 70, 1.2, (0.82, 0.88, 1.0))
area('Rim', (0.1, 1.2, 1.1), 140, 0.7, (1.0, 0.98, 0.95))

world = bpy.data.worlds.new('W'); scene.world = world
world.use_nodes = True
world.node_tree.nodes['Background'].inputs[0].default_value = (0.42, 0.44, 0.46, 1)
world.node_tree.nodes['Background'].inputs[1].default_value = 0.35

camd = bpy.data.cameras.new('Cam'); camd.lens = 68
cam = bpy.data.objects.new('Cam', camd); col.objects.link(cam); scene.camera = cam
target = bpy.data.objects.new('CamTarget', None); col.objects.link(target)
target.location = (0, 0, 0.31)
c = cam.constraints.new('TRACK_TO'); c.target = target
c.track_axis = 'TRACK_NEGATIVE_Z'; c.up_axis = 'UP_Y'
cam.location = (0.56, -0.82, 0.42)

scene.render.engine = 'BLENDER_EEVEE'
scene.eevee.taa_render_samples = 48
scene.render.resolution_x = 800
scene.render.resolution_y = 900
scene.view_settings.view_transform = 'AgX'
scene.view_settings.look = 'AgX - Medium High Contrast'

os.makedirs('E:/gameset/water_pump/preview', exist_ok=True)
scene.render.filepath = 'E:/gameset/water_pump/preview/stage1b.png'
bpy.ops.render.render(write_still=True)
print('PREVIEW DONE')

bpy.ops.wm.save_as_mainfile(filepath='E:/gameset/water_pump/water_pump.blend')
print('SAVED')
dsh_result = {'objects': len([o for o in bpy.data.objects if o.type == 'MESH'])}
