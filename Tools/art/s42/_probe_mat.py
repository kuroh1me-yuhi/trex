# S41c material probe: decide the "painted metal" look from CC0 ResourceLibrary maps.
# blender -b --factory-startup --python _probe_mat.py -- --out <png>
import bpy, bmesh, json, math, os, sys
from mathutils import Vector

ROOT = r'E:\ResourceLibrary\materials'


def args_after_dd():
    argv = sys.argv
    a = argv[argv.index('--') + 1:] if '--' in argv else []
    d = {}
    i = 0
    while i < len(a):
        if a[i].startswith('--'):
            d[a[i][2:]] = a[i + 1]
            i += 2
        else:
            i += 1
    return d


def img(pack, name, cs='sRGB'):
    p = os.path.join(ROOT, pack, name)
    if not os.path.isfile(p):
        raise FileNotFoundError(p)
    im = bpy.data.images.load(p, check_existing=True)
    im.colorspace_settings.name = cs
    return im


def base_mat(name):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    out = nt.nodes.new('ShaderNodeOutputMaterial')
    b = nt.nodes.new('ShaderNodeBsdfPrincipled')
    nt.links.new(b.outputs['BSDF'], out.inputs['Surface'])
    return m, nt, b


def wire_color(nt, b, pack, prefix, mult=None, rough_from=None, metal_from=None, normal_from=None,
               rough_scale=1.0, metal_val=None):
    """Build the PBR chain. Returns nothing; caller keeps its material handle."""
    tc = nt.nodes.new('ShaderNodeTexImage')
    tc.image = img(pack, prefix + '_Color.jpg')
    col = tc.outputs['Color']
    if mult:
        mx = nt.nodes.new('ShaderNodeMix')
        mx.data_type = 'RGBA'
        mx.blend_type = 'MULTIPLY'
        mx.inputs['Factor'].default_value = 1.0
        a = [s for s in mx.inputs if s.type == 'RGBA' and s.name == 'A'][0]
        bb = [s for s in mx.inputs if s.type == 'RGBA' and s.name == 'B'][0]
        o = [s for s in mx.outputs if s.type == 'RGBA'][0]
        nt.links.new(col, a)
        bb.default_value = (mult[0], mult[1], mult[2], 1.0)
        col = o
    nt.links.new(col, b.inputs['Base Color'])

    rp, rprefix = rough_from if rough_from else (pack, prefix)
    tr = nt.nodes.new('ShaderNodeTexImage')
    tr.image = img(rp, rprefix + '_Roughness.jpg', 'Non-Color')
    if rough_scale != 1.0:
        mr = nt.nodes.new('ShaderNodeMix')
        mr.data_type = 'RGBA'
        mr.blend_type = 'MULTIPLY'
        mr.inputs['Factor'].default_value = 1.0
        a = [s for s in mr.inputs if s.type == 'RGBA' and s.name == 'A'][0]
        bb = [s for s in mr.inputs if s.type == 'RGBA' and s.name == 'B'][0]
        o = [s for s in mr.outputs if s.type == 'RGBA'][0]
        nt.links.new(tr.outputs['Color'], a)
        bb.default_value = (rough_scale, rough_scale, rough_scale, 1.0)
        nt.links.new(o, b.inputs['Roughness'])
    else:
        nt.links.new(tr.outputs['Color'], b.inputs['Roughness'])

    if metal_val is not None:
        b.inputs['Metallic'].default_value = metal_val
    else:
        mp, mprefix = metal_from if metal_from else (pack, prefix)
        tm = nt.nodes.new('ShaderNodeTexImage')
        tm.image = img(mp, mprefix + '_Metalness.jpg', 'Non-Color')
        nt.links.new(tm.outputs['Color'], b.inputs['Metallic'])

    np_, nprefix = normal_from if normal_from else (pack, prefix)
    tn = nt.nodes.new('ShaderNodeTexImage')
    tn.image = img(np_, nprefix + '_NormalGL.jpg', 'Non-Color')
    nm = nt.nodes.new('ShaderNodeNormalMap')
    nt.links.new(tn.outputs['Color'], nm.inputs['Color'])
    nt.links.new(nm.outputs['Normal'], b.inputs['Normal'])
    return None


PM = ('acg_PaintedMetal016_2K', 'PaintedMetal016_2K-JPG')
M32 = ('acg_Metal032_2K', 'Metal032_2K-JPG')
M21 = ('acg_Metal021_2K', 'Metal021_2K-JPG')
M64 = ('acg_Metal064_2K', 'Metal064_2K-JPG')
M41 = ('acg_Metal041B_2K', 'Metal041B_2K-JPG')


def variants():
    V = []

    m, nt, b = base_mat('V0_PM_raw')
    wire_color(nt, b, *PM)
    V.append(('V0 PaintedMetal016 raw', m))

    # Metal032 colour pushed to #E9E7E2, paint wear from PaintedMetal016, dielectric
    m, nt, b = base_mat('V1_M32x_paint')
    wire_color(nt, b, *M32, mult=(3.6, 3.35, 3.0), rough_from=PM, normal_from=PM, metal_val=0.0)
    V.append(('V1 M32x4.0 paint A', m))

    m, nt, b = base_mat('V2_M32x_clean')
    wire_color(nt, b, *M32, mult=(3.6, 3.35, 3.0), metal_val=0.0)
    V.append(('V2 M32x4.0 clean A', m))

    m, nt, b = base_mat('V3_M41x')
    wire_color(nt, b, *M41, mult=(2.1, 2.35, 2.6), rough_from=PM, normal_from=PM, metal_val=0.0)
    V.append(('V3 M41Bx2.3 paint A', m))

    # saturated-restore compromise: PaintedMetal016 hue kept, contrast squashed only
    m, nt, b = base_mat('V4_PM_val')
    wire_color(nt, b, *PM, mult=(7.0, 9.0, 14.0))
    V.append(('V4 PM x7/9/14', m))

    m, nt, b = base_mat('V5_M32_bare')
    wire_color(nt, b, *M32)
    V.append(('V5 Metal032 bare (C)', m))

    m, nt, b = base_mat('V6_M21_dark')
    wire_color(nt, b, *M21)
    V.append(('V6 Metal021 dark (B)', m))

    m, nt, b = base_mat('V7_M64_rust')
    wire_color(nt, b, *M64)
    V.append(('V7 Metal064 rust (C)', m))
    return V


def build():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)
    V = variants()
    # 2 rows of 4 slabs, each 0.9 x 0.5 x 0.06 with a 0.12 chamfer, plus a small pipe stub
    for i, (label, mat) in enumerate(V):
        x = (i % 4) * 1.25 - 1.9
        y = (i // 4) * -1.45 + 0.72
        bpy.ops.mesh.primitive_cube_add(size=1, location=(x, y, 0.30))
        o = bpy.context.active_object
        o.scale = (0.55, 0.42, 0.14)
        bpy.ops.object.transform_apply(scale=True)
        bv = o.modifiers.new('b', 'BEVEL')
        bv.width = 0.02
        bv.segments = 2
        o.data.materials.append(mat)
        bpy.ops.mesh.primitive_cylinder_add(radius=0.06, depth=0.5, location=(x + 0.42, y, 0.28))
        p = bpy.context.active_object
        p.data.materials.append(mat)
        txt = bpy.data.curves.new(label, 'FONT')
        txt.body = label
        txt.size = 0.13
        to = bpy.data.objects.new(label, txt)
        bpy.context.scene.collection.objects.link(to)
        to.location = (x - 0.5, y - 0.52, 0.02)
        to.rotation_euler = (math.radians(60), 0, 0)
        # emissive label
        tm = bpy.data.materials.new('T' + str(i))
        tm.use_nodes = True
        tm.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0, 0, 0, 1)
        tm.node_tree.nodes['Principled BSDF'].inputs['Emission Color'].default_value = (1, 1, 1, 1)
        tm.node_tree.nodes['Principled BSDF'].inputs['Emission Strength'].default_value = 2.0
        to.data.materials.append(tm)
    # floor
    fm = bpy.data.materials.new('FLOOR')
    fm.use_nodes = True
    fb = fm.node_tree.nodes['Principled BSDF']
    fb.inputs['Base Color'].default_value = (0.20, 0.20, 0.21, 1)
    fb.inputs['Roughness'].default_value = 0.8
    bpy.ops.mesh.primitive_plane_add(size=24, location=(0, 0, 0))
    bpy.context.active_object.data.materials.append(fm)


def render(png):
    sc = bpy.context.scene
    cd = bpy.data.cameras.new('C')
    cd.lens = 45
    cam = bpy.data.objects.new('C', cd)
    sc.collection.objects.link(cam)
    tgt = Vector((0, 0.1, 0.35))
    cam.location = tgt + Vector((2.2, -3.4, 1.5)).normalized() * 8.2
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
        lo.rotation_euler = (Vector((0, 0, 0.5)) - Vector(loc)).to_track_quat('-Z', 'Y').to_euler()
    light('key', (4.0, -5.0, 6.5), 2200, 3.2)
    light('fill', (-5.5, -3.5, 3.0), 500, 4.5, (0.85, 0.9, 1.0))
    light('rim', (-2.0, 5.5, 4.5), 900, 2.5)
    w = bpy.data.worlds.new('W')
    w.use_nodes = True
    w.node_tree.nodes['Background'].inputs['Color'].default_value = (0.42, 0.44, 0.47, 1)
    w.node_tree.nodes['Background'].inputs['Strength'].default_value = 0.55
    sc.world = w
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = 48
    sc.cycles.use_denoising = True
    sc.render.resolution_x = 1200
    sc.render.resolution_y = 760
    sc.render.filepath = png
    sc.view_settings.view_transform = 'AgX'
    sc.view_settings.look = 'AgX - Medium High Contrast'
    bpy.ops.render.render(write_still=True)


def main():
    a = args_after_dd()
    out = a['out']
    build()
    render(out)
    print('HEADLESS_PROBE', out)


main()
