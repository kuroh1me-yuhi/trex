# S41c material probe v2: judge body-paint candidates AT MODEL SCALE (chamfer + panel grooves + pipe).
# blender -b --factory-startup --python _probe_mat2.py -- --out <png>
import bpy, bmesh, math, os, sys
from mathutils import Vector, Matrix

ROOT = r'E:\ResourceLibrary\materials'
PACKS = {
    'M32': (os.path.join(ROOT, 'acg_Metal032_2K'), 'Metal032_2K-JPG'),
    'M41': (os.path.join(ROOT, 'acg_Metal041B_2K'), 'Metal041B_2K-JPG'),
    'M64': (os.path.join(ROOT, 'acg_Metal064_2K'), 'Metal064_2K-JPG'),
    'M21': (os.path.join(ROOT, 'acg_Metal021_2K'), 'Metal021_2K-JPG'),
    'PM16': (os.path.join(ROOT, 'acg_PaintedMetal016_2K'), 'PaintedMetal016_2K-JPG'),
}


def a2():
    v = sys.argv
    a = v[v.index('--') + 1:] if '--' in v else []
    d = {}
    i = 0
    while i < len(a):
        if a[i].startswith('--'):
            d[a[i][2:]] = a[i + 1]
            i += 2
        else:
            i += 1
    return d


def tex(key, suffix, cs='sRGB'):
    d, p = PACKS[key]
    p = os.path.join(d, p + suffix)
    im = bpy.data.images.load(p, check_existing=True)
    im.colorspace_settings.name = cs
    return im


def mat_painted(name, key, mult):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    o = nt.nodes.new('ShaderNodeOutputMaterial')
    b = nt.nodes.new('ShaderNodeBsdfPrincipled')
    nt.links.new(b.outputs['BSDF'], o.inputs['Surface'])
    t = nt.nodes.new('ShaderNodeTexImage')
    t.image = tex(key, '_Color.jpg')
    mx = nt.nodes.new('ShaderNodeMix')
    mx.data_type = 'RGBA'
    mx.blend_type = 'MULTIPLY'
    mx.inputs['Factor'].default_value = 1.0
    ia = [s for s in mx.inputs if s.type == 'RGBA' and s.name == 'A'][0]
    ib = [s for s in mx.inputs if s.type == 'RGBA' and s.name == 'B'][0]
    oc = [s for s in mx.outputs if s.type == 'RGBA'][0]
    nt.links.new(t.outputs['Color'], ia)
    ib.default_value = (mult[0], mult[1], mult[2], 1.0)
    nt.links.new(oc, b.inputs['Base Color'])
    for suf, sock in (('_Roughness.jpg', 'Roughness'), ('_Metalness.jpg', 'Metallic')):
        ti = nt.nodes.new('ShaderNodeTexImage')
        ti.image = tex(key, suf, 'Non-Color')
        nt.links.new(ti.outputs['Color'], b.inputs[sock])
    tn = nt.nodes.new('ShaderNodeTexImage')
    tn.image = tex(key, '_NormalGL.jpg', 'Non-Color')
    nm = nt.nodes.new('ShaderNodeNormalMap')
    nt.links.new(tn.outputs['Color'], nm.inputs['Color'])
    nt.links.new(nm.outputs['Normal'], b.inputs['Normal'])
    return m


def mat_raw(name, key):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    o = nt.nodes.new('ShaderNodeOutputMaterial')
    b = nt.nodes.new('ShaderNodeBsdfPrincipled')
    nt.links.new(b.outputs['BSDF'], o.inputs['Surface'])
    t = nt.nodes.new('ShaderNodeTexImage')
    t.image = tex(key, '_Color.jpg')
    nt.links.new(t.outputs['Color'], b.inputs['Base Color'])
    for suf, sock in (('_Roughness.jpg', 'Roughness'), ('_Metalness.jpg', 'Metallic')):
        ti = nt.nodes.new('ShaderNodeTexImage')
        ti.image = tex(key, suf, 'Non-Color')
        nt.links.new(ti.outputS_ if False else ti.outputs['Color'], b.inputs[sock])
    tn = nt.nodes.new('ShaderNodeTexImage')
    tn.image = tex(key, '_NormalGL.jpg', 'Non-Color')
    nm = nt.nodes.new('ShaderNodeNormalMap')
    nt.links.new(tn.outputs['Color'], nm.inputs['Color'])
    nt.links.new(nm.outputs['Normal'], b.inputs['Normal'])
    return m


def sample_machine(loc, mat, mat_dark, mat_bare):
    """A chamfered 2-step mass with 2 panel grooves, a grille recess and one pipe w/ flange."""
    me_objs = []
    bpy.ops.mesh.primitive_cube_add(size=1, location=(0, 0, 0.42))
    o = bpy.context.active_object
    o.scale = (0.44, 0.38, 0.84)
    bpy.ops.object.transform_apply(scale=True)
    bv = o.modifiers.new('bv', 'BEVEL')
    bv.width = 0.05
    bv.segments = 1
    bpy.ops.object.modifier_apply(modifier='bv')
    o.data.materials.append(mat)
    me_objs.append(o)

    bpy.ops.mesh.primitive_cube_add(size=1, location=(0, 0, 0.95))
    t = bpy.context.active_object
    t.scale = (0.30, 0.26, 0.22)
    bpy.ops.object.transform_apply(scale=True)
    bv = t.modifiers.new('bv', 'BEVEL')
    bv.width = 0.04
    bv.segments = 1
    bpy.ops.object.modifier_apply(modifier='bv')
    t.data.materials.append(mat_dark)
    me_objs.append(t)

    # panel grooves: subtract thin slabs
    cutters = []
    for z in (0.30, 0.62):
        bpy.ops.mesh.primitive_cube_add(size=1, location=(0, -0.379, z))
        c = bpy.context.active_object
        c.scale = (0.9, 0.02, 0.006)
        bpy.ops.object.transform_apply(scale=True)
        cutters.append(c)
    for c in cutters:
        md = o.modifiers.new('cut', 'BOOLEAN')
        md.operation = 'DIFFERENCE'
        md.solver = 'EXACT'
        md.object = c
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.modifier_apply(modifier='cut')
    for c in cutters:
        bpy.data.objects.remove(c, do_unlink=True)

    # grille: 4 slots
    for i in range(4):
        bpy.ops.mesh.primitive_cube_add(size=1, location=(0.441, -0.10 + i * 0.075, 0.55))
        c = bpy.context.active_object
        c.scale = (0.03, 0.045, 0.16)
        bpy.ops.object.transform_apply(scale=True)
        md = o.modifiers.new('g', 'BOOLEAN')
        md.operation = 'DIFFERENCE'
        md.solver = 'EXACT'
        md.object = c
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.modifier_apply(modifier='g')
        bpy.data.objects.remove(c, do_unlink=True)

    # bare pipe + flange
    bpy.ops.mesh.primitive_cylinder_add(radius=0.045, depth=1.05, location=(-0.38, -0.30, 0.55))
    p = bpy.context.active_object
    p.data.materials.append(mat_bare)
    me_objs.append(p)
    for z in (0.25, 0.85):
        bpy.ops.mesh.primitive_cylinder_add(radius=0.075, depth=0.04, location=(-0.38, -0.30, z))
        f = bpy.context.active_object
        f.data.materials.append(mat_bare)
        me_objs.append(f)

    for ob in me_objs:
        ob.location.x += loc[0]
        ob.location.y += loc[1]
        ob.location.z += 0.0
    bpy.ops.object.select_all(action='DESELECT')
    for ob in me_objs:
        ob.select_set(True)
    bpy.context.view_layer.objects.active = me_objs[0]
    bpy.ops.object.join()
    return bpy.context.active_object


def main():
    a = a2()
    out = a['out']
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)
    dark = mat_raw('DARK_M21', 'M21')
    bare = mat_raw('BARE_M64', 'M64')
    cands = [
        ('M41 x1.50 white', mat_painted('PB_M41_150', 'M41', (1.42, 1.50, 1.62))),
        ('M41 x1.75 white', mat_painted('PB_M41_175', 'M41', (1.66, 1.75, 1.90))),
        ('M32 x3.80 white', mat_painted('PB_M32_380', 'M32', (3.55, 3.75, 3.95))),
        ('PM16 x9 white', mat_painted('PB_PM16_9', 'PM16', (10.0, 13.0, 20.0))),
    ]
    for i, (label, m) in enumerate(cands):
        sample_machine((i * 1.35 - 2.0, 0), m, dark, bare)
        txt = bpy.data.curves.new('t%d' % i, 'FONT')
        txt.body = label
        txt.size = 0.11
        to = bpy.data.objects.new('t%d' % i, txt)
        bpy.context.scene.collection.objects.link(to)
        to.location = (i * 1.35 - 2.55, -0.75, 0.02)
        to.rotation_euler = (math.radians(70), 0, 0)
        em = bpy.data.materials.new('E%d' % i)
        em.use_nodes = True
        em.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0, 0, 0, 1)
        em.node_tree.nodes['Principled BSDF'].inputs['Emission Color'].default_value = (1, 1, 1, 1)
        em.node_tree.nodes['Principled BSDF'].inputs['Emission Strength'].default_value = 3.0
        to.data.materials.append(em)

    fm = bpy.data.materials.new('FLOOR')
    fm.use_nodes = True
    fm.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0.19, 0.19, 0.20, 1)
    fm.node_tree.nodes['Principled BSDF'].inputs['Roughness'].default_value = 0.75
    bpy.ops.mesh.primitive_plane_add(size=40, location=(0, 0, 0))
    bpy.context.active_object.data.materials.append(fm)

    sc = bpy.context.scene
    cd = bpy.data.cameras.new('C')
    cd.lens = 60
    cam = bpy.data.objects.new('C', cd)
    sc.collection.objects.link(cam)
    tgt = Vector((0, 0, 0.55))
    cam.location = tgt + Vector((0.55, -1.0, 0.36)).normalized() * 7.4
    cam.rotation_euler = (tgt - cam.location).to_track_quat('-Z', 'Y').to_euler()
    sc.camera = cam

    def light(nm, loc, e, size, col=(1, 1, 1)):
        ld = bpy.data.lights.new(nm, 'AREA')
        ld.energy = e
        ld.size = size
        ld.color = col
        lo = bpy.data.objects.new(nm, ld)
        sc.collection.objects.link(lo)
        lo.location = Vector(loc)
        lo.rotation_euler = (Vector((0, 0, 0.6)) - Vector(loc)).to_track_quat('-Z', 'Y').to_euler()
    light('key', (4.5, -5.5, 6.0), 2600, 3.0)
    light('fill', (-6.0, -3.0, 2.5), 420, 5.0, (0.86, 0.91, 1.0))
    light('rim', (-1.5, 5.5, 4.0), 1100, 2.0)
    w = bpy.data.worlds.new('W')
    w.use_nodes = True
    w.node_tree.nodes['Background'].inputs['Color'].default_value = (0.40, 0.43, 0.47, 1)
    w.node_tree.nodes['Background'].inputs['Strength'].default_value = 0.5
    sc.world = w
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = 40
    sc.cycles.use_denoising = True
    sc.render.resolution_x = 1400
    sc.render.resolution_y = 720
    sc.render.filepath = out
    sc.view_settings.view_transform = 'AgX'
    sc.view_settings.look = 'AgX - Medium High Contrast'
    bpy.ops.render.render(write_still=True)
    print('HEADLESS_PROBE2', out)


main()
