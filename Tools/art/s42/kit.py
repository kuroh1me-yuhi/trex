# -*- coding: utf-8 -*-
"""
S41c kit — Endfield-style machine kit for Blender 4.5 headless.

Design language (this round):
  * massing is chamfered prisms (real slanted volume edges), 2-3 stepped tiers
  * panel splits are REAL geometric grooves (recessed dark belts between tiers
    and thin dark spines between skins) -- never texture lines
  * functional openings are implied by a near-flush dark plate inside a proud
    white bezel (cheap, robust, reads as a recessed port/window/grille)
  * exposed piping: >=2 round pipe runs with flanges, bare CC0 metal
  * 3 material slots: 0 painted white, 1 dark structural grey, 2 bare metal
  * yellow is a painted mask on slot 0 driven by a 'Signal' vertex colour,
    only ever aligned to real panel seams / volume breaks / flow direction

CC0 packs (ambientCG, unchanged hue+saturation, colour multiplier only):
  0 Metal032_2K-JPG  x (3.97,3.20,2.57) -> #E9E7E2 painted white
  1 Metal021_2K-JPG  x 1.0  (as authored) -> dark structural grey
  2 Metal064_2K-JPG  x 1.0  (as authored) -> bare / rusted metal
"""
import os
import sys
import json
import math
import hashlib

import bpy
import bmesh
from mathutils import Vector, Matrix

# --------------------------------------------------------------------------- #
# constants
# --------------------------------------------------------------------------- #
MAT_ROOT = r'E:\ResourceLibrary\materials'
TEX_ROOT = r'E:\gameset\Tools\art\s42\_tex'

PKG = {
    'W': ('acg_Metal032_2K', 'Metal032_2K-JPG'),
    'D': ('acg_Metal021_2K', 'Metal021_2K-JPG'),
    'M': ('acg_Metal064_2K', 'Metal064_2K-JPG'),
}
W, D, M = 0, 1, 2                    # material slot indices

# slot -> (cc0 key, linear colour multiplier)
# All three slots read the Metal032 image set.  Two separate CC0 packages were
# tried and rejected on evidence:
#   Metal021 as the structural grey went mottled camo, reading as dirty scrap
#     rather than anodised structure.
#   Metal064 as the bare fitting went heavy orange rust -- at flange and riser
#     scale it dominated every render and drowned the white body, which is the
#     opposite of "white body + dark frame + a little bare metal".
# Metal032's own albedo is a near-neutral cool steel, so a plain scalar gives a
# clean bare-steel fitting while keeping every albedo pixel the author made.
MATDEF = {
    W: ('W', (3.97, 3.20, 2.57)),    # painted white  -> #E9E7E2
    D: ('W', (0.30, 0.30, 0.30)),    # structural dark blue-grey
    M: ('W', (1.85, 1.85, 1.85)),    # bare steel, no tint, no rust
}
SLOT_OF_KEY = {}
YELLOW_MUL = (1.00, 0.505, 0.035)    # extra mask factor on top of the white mul

YX = 8                               # chamfer profile is an 8-gon


# --------------------------------------------------------------------------- #
# tiny helpers
# --------------------------------------------------------------------------- #
def sgn(x):
    return -1.0 if x < 0 else 1.0


def rrect(hx, hy, ch):
    """Rectangle with cut corners (the massing chamfer), CCW seen from +Z."""
    ch = max(0.0, min(ch, hx * 0.8, hy * 0.8))
    if ch <= 1e-6:
        return [(-hx, -hy), (hx, -hy), (hx, hy), (-hx, hy)]
    return [(-hx + ch, -hy), (hx - ch, -hy), (hx, -hy + ch), (hx, hy - ch),
            (hx - ch, hy), (-hx + ch, hy), (-hx, hy - ch), (-hx, -hy + ch)]


def part(verts, faces, mat):
    return {'v': [tuple(v) for v in verts], 'f': [tuple(f) for f in faces], 'm': mat}


def solid_from_rings(rings, mat, cap0=True, cap1=True):
    """rings: list of equal-length 3D point lists. Closed tube + optional caps."""
    n = len(rings[0])
    verts = []
    for r in rings:
        verts.extend(r)
    faces = []
    for k in range(len(rings) - 1):
        a = k * n
        b = (k + 1) * n
        for i in range(n):
            j = (i + 1) % n
            faces.append((a + i, a + j, b + j, b + i))
    if cap0:
        faces.append(tuple(range(n - 1, -1, -1)))
    if cap1:
        off = (len(rings) - 1) * n
        faces.append(tuple(range(off, off + n)))
    return part(verts, faces, mat)


def box(cx, cy, z0, z1, sx, sy, mat=W):
    hx, hy = sx * 0.5, sy * 0.5
    v = [(cx - hx, cy - hy, z0), (cx + hx, cy - hy, z0),
         (cx + hx, cy + hy, z0), (cx - hx, cy + hy, z0),
         (cx - hx, cy - hy, z1), (cx + hx, cy - hy, z1),
         (cx + hx, cy + hy, z1), (cx - hx, cy + hy, z1)]
    f = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4),
         (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    return part(v, f, mat)


def rbox(cx, cy, z0, z1, sx, sy, ch=0.0, mat=W, ch_top=None):
    """Chamfered prism. ch_top gives a different chamfer on the upper ring."""
    r0 = [(cx + p[0], cy + p[1], z0) for p in rrect(sx * 0.5, sy * 0.5, ch)]
    ct = ch if ch_top is None else ch_top
    r1 = [(cx + p[0], cy + p[1], z1) for p in rrect(sx * 0.5, sy * 0.5, ct)]
    return solid_from_rings([r0, r1], mat)


def taper(cx, cy, z0, z1, s0, s1, ch0=0.0, ch1=0.0, mat=W):
    """Tapered chamfered prism (hood / funnel / shoulder)."""
    r0 = [(cx + p[0], cy + p[1], z0) for p in rrect(s0[0] * .5, s0[1] * .5, ch0)]
    r1 = [(cx + p[0], cy + p[1], z1) for p in rrect(s1[0] * .5, s1[1] * .5, ch1)]
    return solid_from_rings([r0, r1], mat)


def _frame(d):
    z = d.normalized()
    a = Vector((0, 0, 1)) if abs(z.z) < 0.9 else Vector((1, 0, 0))
    x = a.cross(z).normalized()
    y = z.cross(x)
    return x, y, z


def pipe(p0, p1, r0, r1=None, mat=M, seg=16):
    """Round pipe between two 3D points (bare metal by default)."""
    p0 = Vector(p0)
    p1 = Vector(p1)
    d = p1 - p0
    x, y, _ = _frame(d)
    r1 = r0 if r1 is None else r1
    rings = []
    for k, rr in ((0.0, r0), (1.0, r1)):
        c = p0 + d * k
        rings.append([tuple(c + x * (rr * math.cos(t)) + y * (rr * math.sin(t)))
                      for t in [2 * math.pi * i / seg for i in range(seg)]])
    return solid_from_rings(rings, mat)


def flange(center, axis, r, thick, mat=M, seg=16):
    c = Vector(center)
    a = Vector(axis).normalized()
    return pipe(c - a * (thick * 0.5), c + a * (thick * 0.5), r, r, mat, seg)


def pipe_run(p0, p1, r, mat=M, seg=14, flanges=2, fr=None):
    """Pipe plus evenly spaced flange collars."""
    out = [pipe(p0, p1, r, r, mat, seg)]
    a = Vector(p0)
    b = Vector(p1)
    ax = (b - a)
    L = ax.length
    ax = ax.normalized()
    fr = fr if fr else r * 1.55
    for i in range(flanges):
        t = (i + 1) / (flanges + 1)
        out.append(flange(a + ax * (L * t), ax, fr, min(0.055, L * 0.12), mat, seg))
    return out


def foot(cx, cy, s=0.15, h=0.10, mat=M):
    return rbox(cx, cy, 0.0, h, s, s, s * 0.22, mat)


# --------------------------------------------------------------------------- #
# detail helpers (the "machine language" vocabulary)
# --------------------------------------------------------------------------- #
def port(cx, cz, face, w, h, bez=0.035, proud=0.030, inner=0.010,
         mat_bez=W, mat_in=D, y=None, x=None, bite=0.040):
    """
    Recessed opening / window / inspection port on an axis-facing wall.
    face: '-Y','+Y','-X','+X'.  Reads as inset because of the proud bezel ring
    plus a very dark plate sitting just below the bezel top.

    `bite` is how far the bezel reaches INTO the host.  Without it the bezel is
    a free-floating slab on the surface and the union leaves it as an isolated
    component -- that is what produced components>1 on the first parametric
    machines.
    """
    out = []
    if face in ('-Y', '+Y'):
        yy = y
        s = 1.0 if face == '+Y' else -1.0
        out.append(box(cx, yy + s * (proud - bite) * 0.5, cz - h * 0.5,
                       cz + h * 0.5, w, proud + bite, mat_bez))
        out.append(box(cx, yy + s * (inner * 0.5 - 0.002), cz - (h - 2 * bez) * 0.5,
                       cz + (h - 2 * bez) * 0.5, w - 2 * bez, inner, mat_in))
    else:
        xx = x
        s = 1.0 if face == '+X' else -1.0
        out.append(box(xx + s * (proud - bite) * 0.5, cx, cz - h * 0.5,
                       cz + h * 0.5, proud + bite, w, mat_bez))
        out.append(box(xx + s * (inner * 0.5 - 0.002), cx, cz - (h - 2 * bez) * 0.5,
                       cz + (h - 2 * bez) * 0.5, inner, w - 2 * bez, mat_in))
    return out


def grille(cx, cz, face, w, h, fins=5, y=None, x=None, depth=0.05, mat_fin=M):
    """Vent grille: dark recess plate + louvre fins (both bite into the host)."""
    out = port(cx, cz, face, w, h, bez=0.022, proud=0.020, inner=0.012,
               mat_bez=D, mat_in=D, y=y, x=x)
    n = fins
    for i in range(n):
        t = (i + 0.5) / n
        zc = cz - h * 0.5 + h * t
        if face in ('-Y', '+Y'):
            s = 1.0 if face == '+Y' else -1.0
            # fin straddles the wall: 2 cm proud, 2 cm buried
            out.append(box(cx, y + s * (depth * 0.5 - 0.02), zc - h / n * 0.20,
                           zc + h / n * 0.20, w - 0.03, depth + 0.04, mat_fin))
        else:
            s = 1.0 if face == '+X' else -1.0
            out.append(box(x + s * (depth * 0.5 - 0.02), cx, zc - h / n * 0.20,
                           zc + h / n * 0.20, depth + 0.04, w - 0.03, mat_fin))
    return out


def strake(cx, cy, z0, z1, sx, sy, mat=W, ch=None):
    """Thin proud painted band (yellow via the Signal mask).
    ch defaults to a 4 cm corner cut; pass the host body's chamfer so the band
    follows the silhouette instead of fanning out at the corners."""
    if ch is None:
        ch = 0.04
    return rbox(cx, cy, z0, z1, sx, sy, ch, mat)


def collar_ring(cx, cy, z0, z1, sx, sy, ch, mat=D):
    return rbox(cx, cy, z0, z1, sx, sy, ch, mat)


def latch(cx, cy, cz, face='-Y', y=None, x=None, mat=M):
    """Bare-metal handle / latch knuckle."""
    out = []
    if face in ('-Y', '+Y'):
        s = 1.0 if face == '+Y' else -1.0
        out.append(box(cx, y + s * 0.045, cz - 0.055, cz + 0.055, 0.035, 0.09, mat))
        out.append(pipe((cx, y + s * 0.055, cz - 0.075), (cx, y + s * 0.055, cz + 0.075), 0.020, mat=mat, seg=10))
    else:
        s = 1.0 if face == '+X' else -1.0
        out.append(box(x + s * 0.045, cy, cz - 0.055, cz + 0.055, 0.09, 0.035, mat))
        out.append(pipe((x + s * 0.055, cy, cz - 0.075), (x + s * 0.055, cy, cz + 0.075), 0.020, mat=mat, seg=10))
    return out


def hinge(cx, cz, y, sx=0.05, mat=M):
    """Bare-metal hinge knuckle on a -Y facing door; returns a list of parts."""
    return [pipe((cx, y, cz - 0.09), (cx, y, cz + 0.09), sx, mat=mat, seg=10)]


# --------------------------------------------------------------------------- #
# object creation / boolean union / topology
# --------------------------------------------------------------------------- #
def _make_obj(name, p, coll, mats):
    me = bpy.data.meshes.new(name)
    me.from_pydata(p['v'], [], p['f'])
    me.validate(verbose=False)
    for m in mats:
        me.materials.append(m)
    for poly in me.polygons:
        poly.material_index = p['m']
        poly.use_smooth = False
    ob = bpy.data.objects.new(name, me)
    coll.objects.link(ob)
    bm = bmesh.new()
    bm.from_mesh(me)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(me)
    bm.free()
    return ob


def union_parts(parts, tag, coll, mats):
    objs = []
    for i, p in enumerate(parts):
        objs.append(_make_obj('%s_p%03d' % (tag, i), p, coll, mats))
    base = objs[0]
    for o in objs[1:]:
        md = base.modifiers.new(name='u', type='BOOLEAN')
        md.operation = 'UNION'
        md.solver = 'EXACT'
        md.object = o
        md.use_self = False
        md.use_hole_tolerant = False
    bpy.context.view_layer.update()
    dg = bpy.context.evaluated_depsgraph_get()
    me = bpy.data.meshes.new_from_object(base.evaluated_get(dg))
    me.name = tag
    for o in objs:
        bpy.data.objects.remove(o, do_unlink=True)
    ob = bpy.data.objects.new(tag, me)
    coll.objects.link(ob)
    return ob


def clean_mesh(ob, mat_slots=3):
    me = ob.data
    bm = bmesh.new()
    bm.from_mesh(me)
    bmesh.ops.remove_doubles(bm, verts=list(bm.verts), dist=1e-5)
    loose = [v for v in bm.verts if not v.link_faces]
    if loose:
        bmesh.ops.delete(bm, geom=loose, context='VERTS')
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bmesh.ops.triangulate(bm, faces=bm.faces, quad_method='BEAUTY', ngon_method='BEAUTY')
    bm.to_mesh(me)
    bm.free()
    me.update()
    return ob


def decimate_to(ob, target_tris):
    """Collapse-decimate down to `target_tris`.  Used for LOD1, where the spec
    caps the budget at 2000 tris; boolean-generated faces are so uniform that
    the only practical way down is a collapse pass.  Re-triangulates and
    recomputes normals afterwards so the topology checks still hold."""
    me = ob.data
    cur = len(me.polygons)
    if cur <= target_tris:
        return cur
    md = ob.modifiers.new('dec', 'DECIMATE')
    md.decimate_type = 'COLLAPSE'
    md.ratio = max(0.05, min(1.0, target_tris / float(cur)))
    md.use_collapse_triangulate = True
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.modifier_apply(modifier=md.name)
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    bmesh.ops.triangulate(bm, faces=bm.faces, quad_method='BEAUTY', ngon_method='BEAUTY')
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(ob.data)
    bm.free()
    ob.data.update()
    return len(ob.data.polygons)


def topo_stats(me):
    bm = bmesh.new()
    bm.from_mesh(me)
    tris = len(bm.faces)
    boundary = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    nonman = sum(1 for e in bm.edges if len(e.link_faces) > 2)
    parent = {}

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a

    for v in bm.verts:
        parent[v.index] = v.index
    for e in bm.edges:
        a, b = e.verts[0].index, e.verts[1].index
        ra, rb = find(a), find(b)
        if ra != rb:
            parent[ra] = rb
    comps = len({find(v.index) for v in bm.verts}) if bm.verts else 0
    vol = 0.0
    for f in bm.faces:
        vs = [v.co for v in f.verts]
        for i in range(1, len(vs) - 1):
            a, b, c = vs[0], vs[i], vs[i + 1]
            vol += a.dot(b.cross(c)) / 6.0
    xs = [v.co.x for v in bm.verts]
    ys = [v.co.y for v in bm.verts]
    zs = [v.co.z for v in bm.verts]
    st = {
        'tris': tris, 'boundary_edges': boundary, 'nonmanifold_edges': nonman,
        'components': comps, 'signed_volume': round(vol, 4),
        'bbox_min': [round(min(xs), 4), round(min(ys), 4), round(min(zs), 4)],
        'bbox_max': [round(max(xs), 4), round(max(ys), 4), round(max(zs), 4)],
        'size': [round(max(xs) - min(xs), 4), round(max(ys) - min(ys), 4), round(max(zs) - min(zs), 4)],
        'verts': len(bm.verts),
    }
    bm.free()
    return st


# --------------------------------------------------------------------------- #
# materials
# --------------------------------------------------------------------------- #
def load_img(path, srgb):
    im = bpy.data.images.load(path, check_existing=True)
    im.colorspace_settings.name = 'sRGB' if srgb else 'Non-Color'
    return im


def _rgba_sockets(node, kind):
    seq = node.inputs if kind == 'in' else node.outputs
    return [s for s in seq if s.type == 'RGBA']


def make_mat(name, slot, lod):
    key, mul = MATDEF[slot]
    size = 1024 if lod == 0 else 512
    d = os.path.join(TEX_ROOT, '%s_%d' % (PKG[key][0], size))
    pf = PKG[key][1]
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    nodes, links = nt.nodes, nt.links
    nodes.clear()

    out = nodes.new('ShaderNodeOutputMaterial')
    out.location = (900, 0)
    bsdf = nodes.new('ShaderNodeBsdfPrincipled')
    bsdf.location = (600, 0)
    links.new(bsdf.outputs['BSDF'], out.inputs['Surface'])

    tc = nodes.new('ShaderNodeTexCoord')
    tc.location = (-900, 0)

    def tex(fn, srgb, loc):
        n = nodes.new('ShaderNodeTexImage')
        n.image = load_img(os.path.join(d, pf + fn), srgb)
        n.location = loc
        links.new(tc.outputs['UV'], n.inputs['Vector'])
        return n

    tc_col = tex('_Color.jpg', True, (-700, 260))
    # single glTF-compatible packed map: G = Roughness, B = Metalness
    tc_mr = tex('_MR.jpg', False, (-700, 0))
    sep = nodes.new('ShaderNodeSeparateColor')
    sep.location = (-380, 0)
    sep.mode = 'RGB'
    links.new(tc_mr.outputs['Color'], sep.inputs['Color'])

    tc_nrm = tex('_NormalGL.jpg', False, (-700, -360))

    links.new(sep.outputs['Green'], bsdf.inputs['Roughness'])
    links.new(sep.outputs['Blue'], bsdf.inputs['Metallic'])

    nm = nodes.new('ShaderNodeNormalMap')
    nm.location = (-380, -360)
    nm.space = 'TANGENT'
    nm.inputs['Strength'].default_value = 1.0
    links.new(tc_nrm.outputs['Color'], nm.inputs['Color'])
    links.new(nm.outputs['Normal'], bsdf.inputs['Normal'])

    colour_out = tc_col.outputs['Color']
    # colour multiplier only -> CC0 texture keeps its authored hue/saturation
    const = nodes.new('ShaderNodeRGB')
    const.location = (-700, 470)
    const.outputs[0].default_value = (mul[0], mul[1], mul[2], 1.0)
    m1 = nodes.new('ShaderNodeMix')
    m1.location = (-380, 300)
    m1.data_type = 'RGBA'
    m1.blend_type = 'MULTIPLY'
    m1.inputs['Factor'].default_value = 1.0
    a, b = _rgba_sockets(m1, 'in')
    links.new(const.outputs[0], a)
    links.new(colour_out, b)

    if slot == W:
        # painted body: the Signal vertex mask flips chosen faces to signal yellow
        vc = nodes.new('ShaderNodeVertexColor')
        vc.location = (-380, 90)
        vc.layer_name = 'Signal'
        m2 = nodes.new('ShaderNodeMix')
        m2.location = (-120, 260)
        m2.data_type = 'RGBA'
        m2.blend_type = 'MULTIPLY'
        m2.inputs['Factor'].default_value = 1.0
        a2, b2 = _rgba_sockets(m2, 'in')
        links.new(_rgba_sockets(m1, 'out')[0], a2)
        links.new(vc.outputs['Color'], b2)
        links.new(_rgba_sockets(m2, 'out')[0], bsdf.inputs['Base Color'])
    else:
        links.new(_rgba_sockets(m1, 'out')[0], bsdf.inputs['Base Color'])

    return m


# --------------------------------------------------------------------------- #
# yellow signal mask
# --------------------------------------------------------------------------- #
def apply_signal(ob, zones, mat_slot=W):
    """zones: list of (x0,x1,y0,y1,z0,z1) boxes in local space."""
    me = ob.data
    if 'Signal' in me.color_attributes:
        me.color_attributes.remove(me.color_attributes['Signal'])
    attr = me.color_attributes.new(name='Signal', type='BYTE_COLOR', domain='CORNER')
    data = attr.data
    white = (1.0, 1.0, 1.0, 1.0)
    yellow = (YELLOW_MUL[0], YELLOW_MUL[1], YELLOW_MUL[2], 1.0)
    yel_faces = 0
    yel_area = 0.0
    tot_area = 0.0
    for poly in me.polygons:
        c = poly.center
        is_y = False
        if poly.material_index == mat_slot:
            for z in zones:
                if (z[0] <= c.x <= z[1] and z[2] <= c.y <= z[3] and z[4] <= c.z <= z[5]):
                    is_y = True
                    break
        col = yellow if is_y else white
        if is_y:
            yel_faces += 1
            yel_area += poly.area
        if poly.material_index == mat_slot:
            tot_area += poly.area
        for li in poly.loop_indices:
            data[li].color = col
    me.attributes.active_color_name = 'Signal'
    me.attributes.default_color_name = 'Signal'
    ratio = (yel_area / tot_area) if tot_area > 0 else 0.0
    return {'yellow_faces': yel_faces, 'yellow_area_ratio': round(ratio, 4),
            'yellow_area_m2': round(yel_area, 4)}


# --------------------------------------------------------------------------- #
# uv
# --------------------------------------------------------------------------- #
def unwrap_slots(ob, nslots=3):
    me = ob.data
    if not me.uv_layers:
        me.uv_layers.new(name='UVMap')
    bpy.context.view_layer.objects.active = ob
    ob.select_set(True)
    uvl = me.uv_layers.active
    for mi in range(nslots):
        bpy.ops.object.mode_set(mode='EDIT')
        bpy.ops.mesh.select_all(action='DESELECT')
        bpy.ops.object.mode_set(mode='OBJECT')
        n = 0
        for p in me.polygons:
            sel = (p.material_index == mi)
            p.select = sel
            if sel:
                n += 1
        if n == 0:
            continue
        bpy.ops.object.mode_set(mode='EDIT')
        bpy.ops.uv.smart_project(angle_limit=math.radians(66), island_margin=0.008,
                                 area_weight=0.0, correct_aspect=True,
                                 scale_to_bounds=False)
        bpy.ops.object.mode_set(mode='OBJECT')
    bpy.ops.object.mode_set(mode='OBJECT')


# --------------------------------------------------------------------------- #
# export
# --------------------------------------------------------------------------- #
def export_glb(ob, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    bpy.ops.object.select_all(action='DESELECT')
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.export_scene.gltf(
        filepath=path,
        export_format='GLB',
        use_selection=True,
        export_apply=False,
        export_materials='EXPORT',
        export_image_format='AUTO',
        export_yup=True,
        export_normals=True,
        export_tangents=False,
        export_texcoords=True,
        export_vertex_color='MATERIAL',
        export_attributes=False,
        export_cameras=False,
        export_lights=False,
        export_extras=False,
    )
    return path


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


# --------------------------------------------------------------------------- #
# preview render: two-point key + ambient fill + slight rim, 3/4 at 18 deg
# --------------------------------------------------------------------------- #
def _look_at(ob, target):
    d = Vector(target) - ob.location
    ob.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()


def add_area(name, az, el, dist, size, energy, color, target=(0, 0, 0)):
    az, el = math.radians(az), math.radians(el)
    loc = Vector((dist * math.cos(el) * math.cos(az),
                  dist * math.cos(el) * math.sin(az),
                  dist * math.sin(el)))
    ld = bpy.data.lights.new(name, 'AREA')
    ld.shape = 'RECTANGLE'
    ld.size = size
    ld.size_y = size * 0.8
    ld.energy = energy
    ld.color = color
    ob = bpy.data.objects.new(name, ld)
    bpy.context.scene.collection.objects.link(ob)
    ob.location = loc
    _look_at(ob, target)
    return ob


def render_preview(target_obj, png, samples=96, res=1024, az=44.0, el=18.0,
                   dist_mul=2.35, lens=62.0, ground=True, note=None):
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = samples
    sc.cycles.use_denoising = True
    sc.render.resolution_x = res
    sc.render.resolution_y = res
    sc.render.resolution_percentage = 100
    sc.render.image_settings.file_format = 'PNG'
    sc.render.film_transparent = False
    sc.view_settings.view_transform = 'AgX'
    sc.view_settings.look = 'AgX - Medium High Contrast'
    sc.view_settings.exposure = 0.0

    # world: cool ambient fill only
    wd = bpy.data.worlds.new('W')
    sc.world = wd
    wd.use_nodes = True
    bg = wd.node_tree.nodes['Background']
    bg.inputs['Color'].default_value = (0.030, 0.034, 0.042, 1.0)
    bg.inputs['Strength'].default_value = 1.0

    st = topo_stats(target_obj.data)
    size = max(st['size'])
    cz = (st['bbox_min'][2] + st['bbox_max'][2]) * 0.5
    ctr = (0.0, 0.0, cz * 1.02)

    if ground:
        bpy.ops.mesh.primitive_plane_add(size=size * 14.0, location=(0, 0, -0.001))
        gp = bpy.context.active_object
        gp.name = 'Ground'
        gm = bpy.data.materials.new('GroundMat')
        gm.use_nodes = True
        bs = gm.node_tree.nodes['Principled BSDF']
        bs.inputs['Base Color'].default_value = (0.115, 0.118, 0.124, 1.0)
        bs.inputs['Roughness'].default_value = 0.62
        bs.inputs['Metallic'].default_value = 0.0
        gp.data.materials.append(gm)

    # two-point key + ambient + slight rim
    add_area('Key',  az=-38.0, el=40.0, dist=size * 3.4, size=size * 1.45,
             energy=size * size * 260.0, color=(1.0, 0.985, 0.965), target=ctr)
    add_area('Key2', az=68.0, el=16.0, dist=size * 3.2, size=size * 2.1,
             energy=size * size * 78.0, color=(0.90, 0.945, 1.0), target=ctr)
    add_area('Rim',  az=196.0, el=34.0, dist=size * 3.2, size=size * 0.9,
             energy=size * size * 130.0, color=(0.80, 0.885, 1.0), target=ctr)

    cam_d = bpy.data.cameras.new('Cam')
    cam_d.lens = lens
    cam = bpy.data.objects.new('Cam', cam_d)
    bpy.context.scene.collection.objects.link(cam)
    a, e = math.radians(az), math.radians(el)
    d = size * dist_mul
    cam.location = (d * math.cos(e) * math.cos(a), d * math.cos(e) * math.sin(a),
                    cz + d * math.sin(e))
    _look_at(cam, ctr)
    sc.camera = cam

    sc.render.filepath = png
    os.makedirs(os.path.dirname(png), exist_ok=True)
    bpy.ops.render.render(write_still=True)
    return png


# --------------------------------------------------------------------------- #
# build driver
# --------------------------------------------------------------------------- #
def build_machine(mid, footprint, parts_fn, yellow_fn, out_dir, lod=0,
                  render=True, tri_limit=8000, tag_extra=None, samples=96):
    """
    parts_fn(lod) -> list of parts
    yellow_fn(lod) -> list of zone boxes
    """
    fp_x, fp_y = footprint
    os.makedirs(os.path.join(out_dir, '_stats'), exist_ok=True)
    scene = bpy.context.scene
    for c in list(bpy.data.collections):
        bpy.data.collections.remove(c)
    coll = bpy.data.collections.new('M_' + mid)
    scene.collection.children.link(coll)

    mats = [make_mat('S42_%s_%s' % (mid, k), s, lod)
            for s, k in ((W, 'W'), (D, 'D'), (M, 'M'))]

    parts = parts_fn(lod)
    ob = union_parts(parts, mid + ('_LOD%d' % lod), coll, mats)
    clean_mesh(ob, 3)
    # LOD1 is a real decimation pass, not just "fewer segments on the pipes":
    # the boolean union produces a nearly constant face count regardless of
    # source-polygon resolution, so the budget can only be met by collapsing.
    if lod > 0:
        decimate_to(ob, tri_limit)

    # material slot order / indices sanity
    names = [m.name if m else None for m in ob.data.materials]
    if len(names) != 3 or not all(names):
        raise RuntimeError('slot mismatch after union: %r' % (names,))

    unwrap_slots(ob, 3)
    sig = apply_signal(ob, yellow_fn(lod))
    # Flat shading everywhere except the round shells: a 24-gon tank shell under
    # flat shading bands into visible facets, which reads as a low-poly cylinder
    # rather than a fabricated vessel.  30 deg keeps every chamfer and panel edge
    # crisp while smoothing only the segments of an actual curve.
    bpy.context.view_layer.objects.active = ob
    ob.select_set(True)
    bpy.ops.object.shade_smooth_by_angle(angle=math.radians(30.0))
    ob.select_set(False)

    st = topo_stats(ob.data)
    st['id'] = mid
    st['lod'] = lod
    st['parts'] = len(parts)
    st['material_slots'] = len(ob.data.materials)
    st['material_names'] = names
    st['cc0_packs'] = [PKG[MATDEF[s][0]][0] for s in (W, D, M)]
    st['signal'] = sig

    dx = fp_x * 0.5 - 0.05
    dy = fp_y * 0.5 - 0.05
    bx0, by0, bz0 = st['bbox_min']
    bx1, by1, bz1 = st['bbox_max']
    tol = 1e-4
    inside = (bx0 >= -dx - tol and bx1 <= dx + tol and by0 >= -dy - tol and by1 <= dy + tol)
    st['footprint'] = [fp_x, fp_y]
    st['footprint_limit'] = [round(dx, 4), round(dy, 4)]
    st['footprint_ok'] = bool(inside)
    st['footprint_margin_x'] = round(dx - max(abs(bx0), abs(bx1)), 4)
    st['footprint_margin_y'] = round(dy - max(abs(by0), abs(by1)), 4)
    st['z0_ground_ok'] = abs(bz0) < 1e-4

    glb = os.path.join(out_dir, '%s_LOD%d.glb' % (mid, lod))
    export_glb(ob, glb)
    st['glb'] = glb
    st['glb_bytes'] = os.path.getsize(glb)
    st['glb_mb'] = round(st['glb_bytes'] / 1048576.0, 3)
    st['glb_sha256'] = sha256(glb)

    png = None
    if render:
        png = os.path.join(out_dir, '%s_LOD%d_preview.png' % (mid, lod))
        render_preview(ob, png, samples=samples)
        st['preview'] = png
    return ob, st
