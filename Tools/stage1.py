import bpy, bmesh, math, os
from mathutils import Vector, Matrix

# =====================================================================
#  STAGE 1 : portable field water pump  -  volute + suction + materials
# =====================================================================
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.unit_settings.system = 'METRIC'

col = bpy.data.collections.new('WaterPump')
scene.collection.children.link(col)
layer = bpy.context.view_layer.layer_collection.children[col.name]
bpy.context.view_layer.active_layer_collection = layer

# ---------------------------------------------------------------- materials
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
M['blue']    = mat('Paint_Blue',    (0.020, 0.075, 0.230), 0.42, 0.0, 0.15)
M['ivory']   = mat('Paint_Ivory',   (0.720, 0.700, 0.640), 0.40, 0.0, 0.15)
M['yellow']  = mat('Paint_Yellow',  (0.600, 0.400, 0.020), 0.45, 0.0, 0.10)
M['steel']   = mat('Steel_Bright',  (0.420, 0.420, 0.430), 0.32, 1.0)
M['dark']    = mat('Steel_Dark',    (0.055, 0.058, 0.062), 0.44, 1.0)
M['rubber']  = mat('Rubber',        (0.012, 0.012, 0.013), 0.78, 0.0)
M['brass']   = mat('Brass',         (0.520, 0.330, 0.100), 0.36, 1.0)
M['motor']   = mat('Motor_Blue',    (0.035, 0.060, 0.130), 0.38, 0.15, 0.20)

# ---------------------------------------------------------------- helpers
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
        for ob in bpy.context.selected_objects:
            ob.select_set(False)
        o.select_set(True)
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
    if washer:
        w = cyl(name + '_w', r * 1.55, 0.0018, out, axis=axis, verts=18, mat=M['steel'])
        w.location = out + vec * 0.0009
    b = cyl(name + '_h', r, h, out + vec * (h / 2 + (0.0018 if washer else 0)),
            axis=axis, verts=6, mat=M['steel'], bevel=0.0008)

def bolt_ring(prefix, center, axis, ring_r, count, phase=0.0, r=0.0052, h=0.006):
    center = Vector(center)
    vec = {'Z': Vector((0, 0, 1)), 'X': Vector((1, 0, 0)), 'Y': Vector((0, 1, 0))}[axis]
    u = {'Z': Vector((1, 0, 0)), 'X': Vector((0, 1, 0)), 'Y': Vector((1, 0, 0))}[axis]
    v = vec.cross(u)
    objs = []
    for i in range(count):
        a = phase + 2 * math.pi * i / count
        p = center + (u * math.cos(a) + v * math.sin(a)) * ring_r
        bolt('%s_%02d' % (prefix, i), p, axis, r=r, h=h)
        objs.append(bpy.context.object)
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.object.join()
    j = bpy.context.object
    j.name = prefix
    return j

def bm_obj(name, bm, material, smooth_angle=40):
    me = bpy.data.meshes.new(name)
    bm.normal_update()
    bm.to_mesh(me)
    bm.free()
    o = bpy.data.objects.new(name, me)
    col.objects.link(o)
    if material:
        me.materials.append(material)
    if smooth_angle:
        me.polygons.foreach_set('use_smooth', [True] * len(me.polygons))
        me.set_sharp_from_angle(angle=math.radians(smooth_angle))
    return o

# ---------------------------------------------------------------- volute band
def superellipse(a, b, n, count=20):
    pts = []
    for i in range(count):
        t = 2 * math.pi * i / count
        c, s = math.cos(t), math.sin(t)
        x = a * math.copysign(abs(c) ** (2.0 / n), c)
        y = b * math.copysign(abs(s) ** (2.0 / n), s)
        pts.append((x, y))
    return pts

# pump axis coords
Z_VOL = 0.205
R0, R1 = 0.066, 0.102
HW, HH = 0.016, 0.030
NSEG = 120

bm = bmesh.new()
prof = superellipse(HW, HH, 7, 24)
rings = []
for i in range(NSEG + 1):
    t = i / NSEG
    phi = math.radians(-90 + 360 * t)
    r = R0 + (R1 - R0) * (t ** 2.0)
    radial = Vector((math.cos(phi), math.sin(phi), 0))
    base = radial * r + Vector((0, 0, Z_VOL))
    ring = []
    for (u, v) in prof:
        ring.append(bm.verts.new(base + radial * u + Vector((0, 0, v))))
    rings.append(ring)

for i in range(NSEG):
    for j in range(len(prof)):
        a = rings[i][j]
        b = rings[i][(j + 1) % len(prof)]
        c = rings[i + 1][(j + 1) % len(prof)]
        d = rings[i + 1][j]
        bm.faces.new((a, b, c, d))
bm.faces.new(tuple(reversed(rings[0])))
bm.faces.new(tuple(rings[-1]))
bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
band = bm_obj('Volute_Band', bm, M['blue'])
band.location = (0, 0, 0)

# ---------------------------------------------------------------- volute drum + cover
drum = cyl('Volute_Drum', 0.066, 0.070, (0, 0, 0.205), verts=64, mat=M['blue'], bevel=0.003)
# lower inlet ring
cyl('Volute_InletRing', 0.050, 0.018, (0, 0, 0.168), verts=48, mat=M['blue'], bevel=0.002)
cyl('Volute_InletBore', 0.040, 0.010, (0, 0, 0.162), verts=40, mat=M['dark'])
bolt_ring('Volute_InletBolts', (0, 0, 0.1595), 'Z', 0.044, 6, phase=math.pi / 6)

# top cover : shallow dish
bpy.ops.mesh.primitive_cylinder_add(vertices=64, radius=0.073, depth=0.012,
                                    end_fill_type='NGON', location=(0, 0, 0.243))
cover = bpy.context.object
cover.name = 'Volute_Cover'
finish(cover, M['blue'], bevel=0.0025)
cyl('Volute_CoverDome', 0.058, 0.010, (0, 0, 0.2525), verts=64, mat=M['blue'], bevel=0.0025)
# radial cover ribs
for i in range(6):
    a = 2 * math.pi * i / 6 + math.pi / 6
    r = 0.044
    box('Cover_Rib_%d' % i, (0.032, 0.008, 0.004), (r * math.cos(a), r * math.sin(a), 0.2555),
        rot=(0, 0, a), mat=M['blue'], bevel=0.0008)
# bearing housing on cover
cyl('Bearing_Housing', 0.038, 0.040, (0, 0, 0.273), verts=48, mat=M['blue'], bevel=0.003)
cyl('Bearing_Cap', 0.032, 0.008, (0, 0, 0.295), verts=48, mat=M['motor'], bevel=0.0015)
bolt_ring('Bearing_Bolts', (0, 0, 0.2745), 'Z', 0.058, 10, phase=math.pi / 10, r=0.0046, h=0.005)
bolt_ring('Cover_Bolts', (0, 0, 0.249), 'Z', 0.066, 12, phase=math.pi / 12, r=0.0046, h=0.005)
# priming plug
cyl('Priming_Plug', 0.011, 0.012, (-0.045, 0.038, 0.249), verts=6, mat=M['brass'])
cyl('Priming_Knob', 0.008, 0.010, (-0.045, 0.038, 0.258), verts=16, mat=M['brass'], bevel=0.001)
# drain plug
cyl('Drain_Plug', 0.010, 0.014, (0.045, -0.035, 0.172), axis='Z', verts=6, mat=M['brass'])
cyl('Drain_Spout', 0.005, 0.010, (0.045, -0.035, 0.163), verts=12, mat=M['brass'])

# ---------------------------------------------------------------- outlet throat
# band end sits at (0, -0.102, 0.205), tangent +X
cyl('Outlet_Neck', 0.031, 0.060, (0.028, -0.102, 0.205), axis='X', verts=40, mat=M['blue'], bevel=0.002)
cyl('Outlet_Flange', 0.044, 0.014, (0.062, -0.102, 0.205), axis='X', verts=40, mat=M['blue'], bevel=0.002)
bolt_ring('Outlet_Bolts', (0.0695, -0.102, 0.205), 'X', 0.036, 6, phase=math.pi / 6, r=0.0042, h=0.005)
cyl('Outlet_Bore', 0.028, 0.004, (0.071, -0.102, 0.205), axis='X', verts=32, mat=M['dark'])

# ---------------------------------------------------------------- suction stack
cyl('Suction_Column', 0.042, 0.062, (0, 0, 0.132), verts=48, mat=M['ivory'], bevel=0.002)
cyl('Suction_BlueBand', 0.0435, 0.012, (0, 0, 0.118), verts=48, mat=M['blue'], bevel=0.0015)
cyl('Suction_YellowStripe', 0.0435, 0.0035, (0, 0, 0.147), verts=48, mat=M['yellow'])
cyl('Suction_TopFlange', 0.056, 0.014, (0, 0, 0.162), verts=48, mat=M['blue'], bevel=0.002)
bolt_ring('Suction_Bolts', (0, 0, 0.171), 'Z', 0.047, 8, phase=math.pi / 8, r=0.0042, h=0.005)
cyl('Suction_BottomFlange', 0.055, 0.012, (0, 0, 0.104), verts=48, mat=M['blue'], bevel=0.002)
bolt_ring('Suction_BotBolts', (0, 0, 0.0975), 'Z', 0.046, 8, phase=math.pi / 8, r=0.0042, h=0.005, )
# strainer cone
cyl('Strainer_Cone', 0.058, 0.072, (0, 0, 0.062), verts=48, r2=0.012, mat=M['dark'], bevel=0.002)
# ribs along cone
for i in range(10):
    a = 2 * math.pi * i / 10
    p1 = (0.058 * math.cos(a), 0.058 * math.sin(a), 0.099)
    p2 = (0.016 * math.cos(a), 0.016 * math.sin(a), 0.029)
    bar('Strainer_Rib_%d' % i, p1, p2, 0.005, 0.007, mat=M['dark'], bevel=0.0008)
# rings on the cone
for z, rr in ((0.088, 0.046), (0.071, 0.033), (0.052, 0.020)):
    torus('Strainer_Ring_%d' % int(z * 1000), rr, 0.0028, (0, 0, z), mat=M['dark'], maj_seg=40, min_seg=8)
# rounded tip
bpy.ops.mesh.primitive_uv_sphere_add(segments=24, ring_count=12, radius=0.014, location=(0, 0, 0.030))
tip = bpy.context.object
tip.name = 'Strainer_Tip'
finish(tip, M['dark'])
# intake slots (dark recesses) - simple dark boxes between ribs near bottom
for i in range(10):
    a = 2 * math.pi * (i + 0.5) / 10
    box('Strainer_Slot_%d' % i, (0.012, 0.003, 0.30), (0.028 * math.cos(a), 0.028 * math.sin(a), 0.062),
        rot=(0, 0, 0), mat=M['steel'])

print('STAGE1 objects:', len(bpy.data.objects))

# ---------------------------------------------------------------- preview scene
bpy.ops.mesh.primitive_plane_add(size=3, location=(0, 0, 0))
table = bpy.context.object
table.name = 'Table'
wm = bpy.data.materials.new('Wood')
wm.use_nodes = True
b = wm.node_tree.nodes['Principled BSDF']
b.inputs['Base Color'].default_value = (0.28, 0.17, 0.09, 1)
b.inputs['Roughness'].default_value = 0.6
table.data.materials.append(wm)

def area(name, loc, energy, size, color=(1, 1, 1)):
    d = bpy.data.lights.new(name, 'AREA')
    d.energy = energy
    d.size = size
    d.color = color
    o = bpy.data.objects.new(name, d)
    col.objects.link(o)
    o.location = loc
    t = bpy.data.objects.new(name + '_t', None)
    col.objects.link(t)
    t.location = (0, 0, 0.28)
    c = o.constraints.new('TRACK_TO')
    c.target = t
    c.track_axis = 'TRACK_NEGATIVE_Z'
    c.up_axis = 'UP_Y'
    return o

area('Key', (0.8, -1.0, 1.2), 260, 0.8, (1.0, 0.96, 0.9))
area('Fill', (-1.2, -0.6, 0.8), 90, 1.2, (0.85, 0.9, 1.0))
area('Rim', (0.2, 1.2, 1.0), 160, 0.7, (1.0, 0.98, 0.95))

world = bpy.data.worlds.new('W')
scene.world = world
world.use_nodes = True
world.node_tree.nodes['Background'].inputs[0].default_value = (0.62, 0.64, 0.66, 1)
world.node_tree.nodes['Background'].inputs[1].default_value = 0.5

camd = bpy.data.cameras.new('Cam')
camd.lens = 62
cam = bpy.data.objects.new('Cam', camd)
col.objects.link(cam)
scene.camera = cam
target = bpy.data.objects.new('CamTarget', None)
col.objects.link(target)
target.location = (0, 0, 0.30)
c = cam.constraints.new('TRACK_TO')
c.target = target
c.track_axis = 'TRACK_NEGATIVE_Z'
c.up_axis = 'UP_Y'
cam.location = (0.62, -0.80, 0.45)

scene.render.engine = 'BLENDER_EEVEE'
scene.eevee.taa_render_samples = 48
scene.render.resolution_x = 800
scene.render.resolution_y = 900
scene.view_settings.view_transform = 'AgX'
scene.view_settings.look = 'AgX - Medium High Contrast'

os.makedirs('E:/gameset/water_pump/preview', exist_ok=True)
scene.render.filepath = 'E:/gameset/water_pump/preview/stage1.png'
bpy.ops.render.render(write_still=True)
print('PREVIEW DONE')

bpy.ops.wm.save_as_mainfile(filepath='E:/gameset/water_pump/water_pump.blend')
print('SAVED')
dsh_result = {'objects': len(bpy.data.objects)}
