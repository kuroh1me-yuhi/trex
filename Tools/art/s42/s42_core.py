# -*- coding: utf-8 -*-
"""S41c core: hard-surface part library, three-slot material set, boolean assembly,
UV zoning, GLB export and the preview rig.  Blender 4.5 headless.

Why it is built this way (the full reasoning is in the stage report):
  * every machine is ONE watertight solid - parts overlap and are fused by a single
    EXACT boolean union over a collection operand, so boundary = 0, non-manifold = 0,
    components = 1 and there is no interior geometry;
  * form is described with mechanical language: chamfered volumes (the cut is in the
    massing, not a bevel detail), geometric panel splits (real 30 mm gaps), 2-3 step
    massing, functional openings, and exposed pipe runs with flanges;
  * UVs are world-space triplanar inside reserved zones of one shared 3-slot texture
    set, so texel density is uniform and the signal yellow never needs its own slot -
    it is a painted strip on the body sheet, so bands follow any edge and keep the
    paint's tooth;
  * no hue / saturation / contrast operators anywhere: only one uniform linear gain
    baked into the body colour map (that desaturation was the S41b "plaster" bug).
"""
import hashlib
import json
import math
import os

import bpy
import bmesh
from mathutils import Matrix, Vector

TEX_HI = r'E:\gameset\Tools\art\s42\_tex'
TEX_LO = r'E:\gameset\Tools\art\s42\_tex_lo'
# T2 rule: "clean white, no rust".  The T1 sheets carry the raw CC0 corrosion stains,
# so the five tier-2 machines get their own healed body sheet (same paint, stains
# suppressed, no hue / saturation / contrast operator - see prep_tex.de_rust).
TEX_CLEAN = r'E:\gameset\Tools\art\s42\_tex_clean'
TEX_CLEAN_LO = r'E:\gameset\Tools\art\s42\_tex_clean_lo'

# UV zones.  Paint occupies [PAINT_U0, PAINT_U1]; signal yellow is the strip beyond.
PAINT_U = (0.008, 0.856)
SIGNAL_U = (0.876, 0.994)
UV_MARGIN = 0.004

MAT_BODY, MAT_FRAME, MAT_ACCENT = 0, 1, 2
MAT_NAMES = ('S42_Paint', 'S42_Frame', 'S42_Bare')

# world-space tile size in metres per material: keeps texel density equal on pieces
# of very different size
TILE = {MAT_BODY: 1.20, MAT_FRAME: 0.70, MAT_ACCENT: 0.52}
TILE_LOD1 = {MAT_BODY: 1.90, MAT_FRAME: 1.15, MAT_ACCENT: 0.85}


# --------------------------------------------------------------------------- #
# scene / materials
# --------------------------------------------------------------------------- #
def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.unit_settings.system = 'METRIC'
    sc.unit_settings.scale_length = 1.0
    return sc


def _img(path, non_color, name):
    im = bpy.data.images.load(path, check_existing=True)
    im.name = name
    im.colorspace_settings.name = 'Non-Color' if non_color else 'sRGB'
    return im


def build_materials(tex_dir):
    """Three Principled slots, straight map wiring, nothing else."""
    mats = []
    for name, prefix in zip(MAT_NAMES, ('body', 'frame', 'accent')):
        m = bpy.data.materials.new(name)
        m.use_nodes = True
        nt = m.node_tree
        nt.nodes.clear()
        out = nt.nodes.new('ShaderNodeOutputMaterial')
        out.location = (760, 0)
        bsdf = nt.nodes.new('ShaderNodeBsdfPrincipled')
        bsdf.location = (440, 0)
        nt.links.new(bsdf.outputs['BSDF'], out.inputs['Surface'])
        for y, key, noncol in ((260, 'color', False), (-10, 'rough', True),
                               (-280, 'metal', True), (-550, 'normal', True)):
            tex = nt.nodes.new('ShaderNodeTexImage')
            tex.location = (-380, y)
            tex.image = _img(os.path.join(tex_dir, '%s_%s.jpg' % (prefix, key)), noncol,
                             '%s_%s' % (prefix, key))
            if key == 'color':
                nt.links.new(tex.outputs['Color'], bsdf.inputs['Base Color'])
            elif key == 'rough':
                nt.links.new(tex.outputs['Color'], bsdf.inputs['Roughness'])
            elif key == 'metal':
                nt.links.new(tex.outputs['Color'], bsdf.inputs['Metallic'])
            else:
                nmap = nt.nodes.new('ShaderNodeNormalMap')
                nmap.location = (-70, -550)
                nt.links.new(tex.outputs['Color'], nmap.inputs['Color'])
                nt.links.new(nmap.outputs['Normal'], bsdf.inputs['Normal'])
        bsdf.inputs['Metallic'].default_value = 0.0
        mats.append(m)
    return mats


# --------------------------------------------------------------------------- #
# UV
# --------------------------------------------------------------------------- #
def _zone(u, v, mode):
    u0, u1 = SIGNAL_U if mode == 'signal' else PAINT_U
    inner = (u1 - u0) - 2 * UV_MARGIN
    return (u0 + UV_MARGIN + (u - math.floor(u)) * inner,
            UV_MARGIN + (v - math.floor(v)) * inner)


def uv_triplanar(bm, tile, mode='paint'):
    layer = bm.loops.layers.uv.verify()
    for f in bm.faces:
        n = f.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for lo in f.loops:
            co = lo.vert.co
            if az >= ax and az >= ay:
                a, b = co.x, co.y
            elif ax >= ay:
                a, b = co.y, co.z
            else:
                a, b = co.x, co.z
            lo[layer].uv = _zone(a / tile, b / tile, mode)


def uv_cylindrical(bm, tile, mode='paint'):
    layer = bm.loops.layers.uv.verify()
    cx = sum(v.co.x for v in bm.verts) / max(1, len(bm.verts))
    cy = sum(v.co.y for v in bm.verts) / max(1, len(bm.verts))
    for f in bm.faces:
        if abs(f.normal.z) > 0.85:
            for lo in f.loops:
                co = lo.vert.co
                lo[layer].uv = _zone(co.x / tile, co.y / tile, mode)
        else:
            for lo in f.loops:
                co = lo.vert.co
                ang = math.atan2(co.y - cy, co.x - cx) / (2 * math.pi) + 0.5
                lo[layer].uv = _zone(ang * 2.6, co.z / tile, mode)


# --------------------------------------------------------------------------- #
# primitives
# --------------------------------------------------------------------------- #
class Part:
    __slots__ = ('bm', 'mat', 'mode', 'uv')

    def __init__(self, bm, mat, mode='paint', uv='tri'):
        self.bm, self.mat, self.mode, self.uv = bm, mat, mode, uv

    def finish(self, tiles):
        if self.uv == 'cyl':
            uv_cylindrical(self.bm, tiles[self.mat], self.mode)
        else:
            uv_triplanar(self.bm, tiles[self.mat], self.mode)
        return self


def _bevel(bm, width, segs=1):
    if width <= 0:
        return
    geom = list(bm.verts) + list(bm.edges) + list(bm.faces)
    bmesh.ops.bevel(bm, geom=geom, offset=width, offset_type='OFFSET',
                    segments=segs, profile=0.5, affect='EDGES',
                    clamp_overlap=True, miter_outer='ARC')


def box(center, size, mat=MAT_BODY, chamfer=0.03, mode='paint', segs=1, rotz=0.0):
    """Chamfered box.  `chamfer` cuts the volume itself: this is massing, not a
    modelling bevel list.  `mode='signal'` paints the part signal yellow."""
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=Vector(size), verts=bm.verts)
    if chamfer > 0:
        _bevel(bm, min(chamfer, 0.30 * min(size)), int(segs))
    if rotz:
        bmesh.ops.rotate(bm, verts=bm.verts, cent=(0, 0, 0),
                         matrix=Matrix.Rotation(rotz, 3, 'Z'))
    bmesh.ops.translate(bm, verts=bm.verts, vec=Vector(center))
    return Part(bm, mat, mode)


def prism(center, size, mat=MAT_BODY, top=(1.0, 1.0), chamfer=0.03, mode='paint'):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=Vector(size), verts=bm.verts)
    hz = size[2] * 0.5
    for v in bm.verts:
        if v.co.z > hz * 0.5:
            v.co.x *= top[0]
            v.co.y *= top[1]
    if chamfer > 0:
        _bevel(bm, min(chamfer, 0.30 * min(size)), 1)
    bmesh.ops.translate(bm, verts=bm.verts, vec=Vector(center))
    return Part(bm, mat, mode)


def cyl(center, r, h, mat=MAT_ACCENT, segs=16, axis='Z', r2=None, chamfer=0.0,
        mode='paint'):
    """Cylinder or cone along Z / X / Y."""
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, cap_tris=False, segments=segs,
                          radius1=r, radius2=(r if r2 is None else r2), depth=h)
    if chamfer > 0:
        _bevel(bm, chamfer, 1)
    if axis == 'X':
        bmesh.ops.rotate(bm, verts=bm.verts, cent=(0, 0, 0),
                         matrix=Matrix.Rotation(math.radians(90), 3, 'Y'))
    elif axis == 'Y':
        bmesh.ops.rotate(bm, verts=bm.verts, cent=(0, 0, 0),
                         matrix=Matrix.Rotation(math.radians(90), 3, 'X'))
    bmesh.ops.translate(bm, verts=bm.verts, vec=Vector(center))
    return Part(bm, mat, mode, uv='cyl')


def flange(center, r, h=0.045, axis='Z', mat=MAT_ACCENT, segs=16):
    """A bolted collar.  Unpainted steel, so the machine reads as maintained, not
    sealed in plastic."""
    return cyl(center, r, h, mat=mat, segs=segs, axis=axis)


def foot(center, size, mat=MAT_ACCENT, chamfer=0.02):
    return box(center, size, mat=mat, chamfer=chamfer)


def panel(center, size, mat=MAT_BODY, chamfer=0.012, axis='Y'):
    """A proud face plate.  Two plates with a 30 mm gap read as a real panel split
    because the gap is geometry, not a texture line."""
    return box(center, size, mat=mat, chamfer=chamfer)


def grille(center, size, mat=MAT_FRAME, fins=7, axis='Y', mode='paint'):
    """Recessed vent: a pocket plate plus fins across it."""
    out = []
    cx, cy, cz = center
    sx, sy, sz = size
    out.append(box(center, size, mat=mat, chamfer=0.015))
    step = sz / (fins + 1)
    for i in range(fins):
        z = cz - sz * 0.5 + step * (i + 1)
        out.append(box((cx, cy, z), (sx * 0.86, sy * 1.35, step * 0.42),
                       mat=MAT_FRAME, chamfer=0.006))
    return out


# --------------------------------------------------------------------------- #
# assembly
# --------------------------------------------------------------------------- #
def _islands_of(bm):
    """Connected components of a bmesh, largest first, as lists of BMVerts."""
    seen = set()
    out = []
    for v in bm.verts:
        if v.index in seen:
            continue
        stack = [v]
        seen.add(v.index)
        isl = []
        while stack:
            cur = stack.pop()
            isl.append(cur)
            for e in cur.link_edges:
                o = e.other_vert(cur)
                if o.index not in seen:
                    seen.add(o.index)
                    stack.append(o)
        out.append(isl)
    out.sort(key=len, reverse=True)
    return out


def stitch(ob, tries=4, gauge=0.045):
    """Weld any island the boolean solver left floating back onto the main body.

    The union of many closed primitives can leave a detail detached when it only
    approaches its host without entering it (a lamp on a curved tank shell, a stripe
    sitting on a chamfer).  No amount of tolerance tuning fixes that, because the two
    solids genuinely do not touch -- and inflating the detail to force contact moves the
    silhouette and blows the footprint and signal-area budgets.

    So instead of moving the detail, add a brace: measure the real gap from the island to
    the nearest point on the main body and union in a short `gauge`-wide bracket spanning
    it.  A 45 mm bracket reads as a mounting stay, not as an error, and the union leaves
    exactly one shell.  Re-checked and repeated, since removing one island can expose
    another.
    """
    from mathutils.bvhtree import BVHTree

    added = 0
    for attempt in range(tries):
        me = ob.data
        bm = bmesh.new()
        bm.from_mesh(me)
        bm.verts.ensure_lookup_table()
        isls = _islands_of(bm)
        if len(isls) <= 1:
            bm.free()
            break
        main = isls[0]
        remap = {v: i for i, v in enumerate(main)}
        verts = [v.co.copy() for v in main]
        poly = [[remap[v] for v in f.verts] for f in bm.faces
                if all(v in remap for v in f.verts)]
        tree = BVHTree.FromPolygons(verts, poly, all_triangles=False)

        braces = []
        for isl in isls[1:]:
            # nearest island vertex to the main body decides where the brace starts
            best = None
            for v in isl:
                hit = tree.find_nearest(v.co)
                if hit[0] is not None and (best is None or hit[3] < best[0]):
                    best = (hit[3], v.co.copy(), hit[0].copy())
            if best is None:
                continue
            dist, a, b = best
            d = b - a
            if d.length < 1e-6:
                continue
            # grow each end so the brace bites into both solids
            pad = gauge * 0.8
            start = a - d.normalized() * pad
            end = b + d.normalized() * pad
            mid = (start + end) * 0.5
            span = end - start
            # The brace must *contain* both endpoints, not merely span the dominant
            # axis: when the gap runs diagonally an axis-aligned box sized on one axis
            # only grazes one end and the solver leaves a sliver behind.
            size = [abs(span[k]) + gauge for k in range(3)]
            # material follows the island's own material, so the stay does not read as a
            # new colour band on the machine
            mat = MAT_ACCENT
            try:
                faces = [f for f in bm.faces if all(v in isl for v in f.verts)]
                if faces:
                    mat = faces[0].material_index
            except Exception:
                pass
            braces.append((tuple(mid), tuple(size), mat))
        bm.free()
        if not braces:
            break

        tiles = TILE
        newparts = [box(c, s, m, 0.008) for (c, s, m) in braces]
        objs = []
        for i, p in enumerate(newparts):
            p.finish(tiles)
            nm = bpy.data.meshes.new('%s_stitch%02d_%d' % (ob.name, attempt, i))
            p.bm.normal_update()
            p.bm.to_mesh(nm)
            p.bm.free()
            for mn in MAT_NAMES:
                nm.materials.append(bpy.data.materials[mn])
            for pf in nm.polygons:
                pf.material_index = p.mat
            o = bpy.data.objects.new(nm.name, nm)
            bpy.context.scene.collection.objects.link(o)
            objs.append(o)
        coll = bpy.data.collections.new(ob.name + '_stitch')
        bpy.context.scene.collection.children.link(coll)
        for o in objs:
            bpy.context.scene.collection.objects.unlink(o)
            coll.objects.link(o)
        mod = ob.modifiers.new('stitch', 'BOOLEAN')
        mod.operand_type = 'COLLECTION'
        mod.collection = coll
        mod.operation = 'UNION'
        # EXACT, not MANIFOLD: the body can already carry a non-manifold seam from two
        # parts meeting exactly coplanar, and the MANIFOLD solver refuses such input
        # outright ("Cannot execute, non-manifold inputs").
        mod.solver = 'EXACT'
        mod.use_self = True
        mod.use_hole_tolerant = True
        with bpy.context.temp_override(object=ob, active_object=ob,
                                      selected_objects=[ob],
                                      selected_editable_objects=[ob]):
            bpy.ops.object.modifier_apply(modifier='stitch')
        for o in list(coll.objects):
            bpy.data.objects.remove(o, do_unlink=True)
        bpy.data.collections.remove(coll)
        added += len(braces)
        cleanup(ob)
        place(ob)
    return added


def weld_parts(parts, grow=0.020, limit=14):
    """Make every near-touching part genuinely overlap its neighbour.

    A detail authored 15 mm proud of the face it decorates is invisible to the eye but
    lethal to the union: the solver leaves it as a detached shell and the connectivity
    check reports components > 1.  This finds the largest box-overlap cluster as the main
    body and inflates each stranded part along its shortest gap until it bites `grow`
    into a neighbour.  Iterated, because inflating one part can leave the sibling it was
    attached to behind.  Details that float for real (no contact at any tolerance) are
    caught afterwards by `stitch()`, which adds a bracket rather than moving them, so the
    silhouette and the footprint stay put.
    """

    def aabb(p):
        xs = [v.co.x for v in p.bm.verts]
        ys = [v.co.y for v in p.bm.verts]
        zs = [v.co.z for v in p.bm.verts]
        return [min(xs), max(xs), min(ys), max(ys), min(zs), max(zs)]

    def gap(a, b):
        """Per-axis separation; negative means overlap on that axis."""
        return [max(a[0] - b[1], b[0] - a[1]),
                max(a[2] - b[3], b[2] - a[3]),
                max(a[4] - b[5], b[4] - a[5])]

    n = len(parts)
    if n < 2:
        return {'welded': [], 'rounds': 0}
    welded = []
    rounds = 0
    for round_no in range(6):
        rounds = round_no + 1
        boxes = [aabb(p) for p in parts]
        parent = list(range(n))

        def find(i):
            while parent[i] != i:
                parent[i] = parent[parent[i]]
                i = parent[i]
            return i

        def union(i, j):
            ri, rj = find(i), find(j)
            if ri != rj:
                parent[rj] = ri

        for i in range(n):
            for j in range(i + 1, n):
                g = gap(boxes[i], boxes[j])
                if g[0] < 0 and g[1] < 0 and g[2] < 0:
                    union(i, j)

        groups = {}
        for i in range(n):
            groups.setdefault(find(i), []).append(i)
        if len(groups) <= 1:
            break
        main = max(groups.values(), key=len)
        main_root = find(main[0])
        main_set = set(main)
        moved = 0
        for root, members in list(groups.items()):
            if root == main_root:
                continue
            for k in members:
                if k in main_set:
                    continue
                best = None
                for m in main:
                    g = gap(boxes[k], boxes[m])
                    cand = sorted(((abs(v), ax) for ax, v in enumerate(g)))
                    for _, ax in cand:
                        # gap == 0 is the nastiest case: the faces meet exactly, the
                        # solver cannot decide which side owns the contact and leaves a
                        # non-manifold edge.  Treat it exactly like a gap.
                        if g[ax] >= 0:
                            if best is None or g[ax] < best[0]:
                                best = (g[ax], ax, m)
                            break
                if best is None:
                    continue
                dist, axis, m = best
                p = parts[k]
                lo, hi = axis * 2, axis * 2 + 1
                c = (boxes[k][lo] + boxes[k][hi]) * 0.5
                half = (boxes[k][hi] - boxes[k][lo]) * 0.5
                if half < 1e-9:
                    continue
                scale = (half + dist + grow) / half
                for v in p.bm.verts:
                    co = v.co
                    cur = (co.x, co.y, co.z)[axis]
                    val = c + (cur - c) * scale
                    if axis == 0:
                        co.x = val
                    elif axis == 1:
                        co.y = val
                    else:
                        co.z = val
                boxes[k] = aabb(p)
                main_set.add(k)
                moved += 1
                welded.append({'round': round_no, 'part': k, 'axis': 'xyz'[axis],
                               'gap_m': round(dist, 4),
                               'grew_m': round(dist + grow, 4)})
        if moved == 0:
            break
    return {'welded': welded, 'rounds': rounds}


def fuse(parts, name, lod=0):
    """One EXACT boolean union of every part into a single watertight solid."""
    tiles = TILE if lod == 0 else TILE_LOD1
    weld = weld_parts(parts)
    objs = []
    for i, p in enumerate(parts):
        p.finish(tiles)
        me = bpy.data.meshes.new('%s_p%03d' % (name, i))
        p.bm.normal_update()
        p.bm.to_mesh(me)
        p.bm.free()
        for mn in MAT_NAMES:
            me.materials.append(bpy.data.materials[mn])
        for poly in me.polygons:
            poly.material_index = p.mat
        ob = bpy.data.objects.new('%s_p%03d' % (name, i), me)
        bpy.context.scene.collection.objects.link(ob)
        objs.append(ob)

    base, rest = objs[0], objs[1:]
    ob = base
    if rest:
        coll = bpy.data.collections.new(name + '_ops')
        bpy.context.scene.collection.children.link(coll)
        for o in rest:
            bpy.context.scene.collection.objects.unlink(o)
            coll.objects.link(o)
        mod = ob.modifiers.new('fuse', 'BOOLEAN')
        mod.operand_type = 'COLLECTION'
        mod.collection = coll
        mod.operation = 'UNION'
        # Blender 4.5 added a MANIFOLD solver that is designed for exactly this case:
        # many closed primitives unioned into one watertight solid.  EXACT leaves thin
        # slivers and duplicate shells behind when parts share a coplanar face, which is
        # what produced the stray islands.  MANIFOLD is faster and does not.
        mod.solver = 'MANIFOLD'
        mod.use_self = True
        mod.use_hole_tolerant = True
        with bpy.context.temp_override(object=ob, active_object=ob,
                                       selected_objects=[ob],
                                       selected_editable_objects=[ob]):
            bpy.ops.object.modifier_apply(modifier='fuse')
        for o in list(coll.objects):
            bpy.data.objects.remove(o, do_unlink=True)
        bpy.data.collections.remove(coll)

    ob.name = name
    ob.data.name = name + '_mesh'
    ob['s42_weld'] = weld
    return ob


def cleanup(ob, merge=2.5e-4):
    me = ob.data
    bm = bmesh.new()
    bm.from_mesh(me)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=merge)
    bmesh.ops.dissolve_degenerate(bm, dist=merge * 0.6, edges=bm.edges)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bmesh.ops.triangulate(bm, faces=bm.faces, quad_method='SHORT_EDGE')
    bm.to_mesh(me)
    bm.free()
    me.update()
    for poly in me.polygons:
        poly.use_smooth = False
    me.update()


def place(ob):
    """Ground the mesh (lowest point exactly z = 0) and centre it in XY."""
    me = ob.data
    if not me.vertices:
        return
    xs = [v.co.x for v in me.vertices]
    ys = [v.co.y for v in me.vertices]
    zmin = min(v.co.z for v in me.vertices)
    cx = (min(xs) + max(xs)) * 0.5
    cy = (min(ys) + max(ys)) * 0.5
    for v in me.vertices:
        v.co.x -= cx
        v.co.y -= cy
        v.co.z -= zmin
    me.update()


def stats(ob):
    me = ob.data
    bm = bmesh.new()
    bm.from_mesh(me)
    bm.verts.ensure_lookup_table()
    boundary = nonman = 0
    for e in bm.edges:
        n = len(e.link_faces)
        if n == 1:
            boundary += 1
        elif n > 2:
            nonman += 1
    seen = set()
    comps = 0
    islands = []
    for v in bm.verts:
        if v.index in seen:
            continue
        comps += 1
        stack = [v]
        seen.add(v.index)
        isl = []
        while stack:
            cur = stack.pop()
            isl.append(cur)
            for e in cur.link_edges:
                o = e.other_vert(cur)
                if o.index not in seen:
                    seen.add(o.index)
                    stack.append(o)
        if len(isl) > 3:
            xs = [i.co.x for i in isl]
            ys = [i.co.y for i in isl]
            zs = [i.co.z for i in isl]
            islands.append({'verts': len(isl),
                            'bbox': [round(min(xs), 3), round(max(xs), 3),
                                     round(min(ys), 3), round(max(ys), 3),
                                     round(min(zs), 3), round(max(zs), 3)]})
    islands.sort(key=lambda d: -d['verts'])
    co = [ob.matrix_world @ v.co for v in bm.verts]
    xs = [c.x for c in co]
    ys = [c.y for c in co]
    zs = [c.z for c in co]
    per_mat = {}
    area_signal = 0.0
    area_total = 0.0
    uv = bm.loops.layers.uv.active
    for f in bm.faces:
        a = f.calc_area()
        area_total += a
        per_mat[f.material_index] = per_mat.get(f.material_index, 0) + 1
        if uv and f.material_index == MAT_BODY:
            us = [l[uv].uv.x for l in f.loops]
            if min(us) > SIGNAL_U[0] - 0.004:
                area_signal += a
    tris = len(bm.faces)
    bm.free()
    # exposed-surface area: discard faces buried inside the solid is not needed after a
    # union - every surviving face is on the surface - but we do want the *visible*
    # share, so normalise by total area
    return {
        'tris': tris,
        'boundary_edges': boundary,
        'nonmanifold_edges': nonman,
        'components': comps,
        'islands': islands[:12],
        'material_slots': len(me.materials),
        'tris_per_material': {MAT_NAMES[k]: v for k, v in sorted(per_mat.items())},
        'bbox': {'x': [round(min(xs), 5), round(max(xs), 5)],
                 'y': [round(min(ys), 5), round(max(ys), 5)],
                 'z': [round(min(zs), 5), round(max(zs), 5)]},
        'size': {'x': round(max(xs) - min(xs), 4), 'y': round(max(ys) - min(ys), 4),
                 'z': round(max(zs) - min(zs), 4)},
        'surface_area_m2': round(area_total, 4),
        'signal_area_m2': round(area_signal, 4),
        'signal_area_frac': round(area_signal / area_total, 4) if area_total else 0.0,
    }


def export_glb(path, ob, lod=0):
    for o in bpy.context.scene.objects:
        o.select_set(False)
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.export_scene.gltf(
        filepath=path, export_format='GLB', use_selection=True,
        export_yup=True, export_apply=True,
        export_image_format='JPEG', export_jpeg_quality=85,
        export_materials='EXPORT', export_normals=True,
        export_tangents=False, export_texcoords=True,
        export_animations=False, export_extras=False,
    )


def simplify(ob, target_tris):
    """Collapse-decimate to a triangle budget.  LOD1 must be an actual reduction, not the
    same mesh with smaller textures.  Collapse preserves the manifold state, and the
    result is re-triangulated and re-grounded afterwards."""
    n = len(ob.data.polygons)
    if n <= target_tris:
        return n, n
    mod = ob.modifiers.new('lod', 'DECIMATE')
    mod.decimate_type = 'COLLAPSE'
    mod.ratio = max(0.02, float(target_tris) / float(n))
    mod.use_collapse_triangulate = True
    with bpy.context.temp_override(object=ob, active_object=ob,
                                   selected_objects=[ob],
                                   selected_editable_objects=[ob]):
        bpy.ops.object.modifier_apply(modifier='lod')
    cleanup(ob)
    place(ob)
    return n, len(ob.data.polygons)


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


# --------------------------------------------------------------------------- #
# preview rig
# --------------------------------------------------------------------------- #
def render_preview(path, size, res=1024, samples=40, elev=18.0, azim=36.0,
                   ground_grey=0.26, sunless=True):
    """Two main lights + ambient fill + a light rim; camera at 3/4 with `elev`
    degrees of downward tilt, so chamfers and panel splits stay readable."""
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = samples
    sc.cycles.use_denoising = True
    sc.cycles.max_bounces = 6
    sc.render.resolution_x = res
    sc.render.resolution_y = res
    sc.render.resolution_percentage = 100
    sc.render.film_transparent = False
    sc.view_settings.view_transform = 'AgX'
    sc.view_settings.look = 'AgX - Punchy'
    sc.view_settings.exposure = 0.42

    world = bpy.data.worlds.new('S42_World')
    world.use_nodes = True
    bg = world.node_tree.nodes['Background']
    bg.inputs[0].default_value = (0.52, 0.56, 0.62, 1.0)
    bg.inputs[1].default_value = 0.50
    sc.world = world

    bpy.ops.mesh.primitive_plane_add(size=40, location=(0, 0, 0))
    gm = bpy.context.object
    gm.name = 'S42_Ground'
    mat = bpy.data.materials.new('S42_GroundMat')
    mat.use_nodes = True
    b = mat.node_tree.nodes['Principled BSDF']
    b.inputs['Base Color'].default_value = (ground_grey, ground_grey, ground_grey * 1.05, 1)
    b.inputs['Roughness'].default_value = 0.55
    gm.data.materials.append(mat)

    def area(name, loc, rot, size_, power, color=(1, 1, 1)):
        d = bpy.data.lights.new(name, 'AREA')
        d.energy = power
        d.size = size_
        d.color = color
        o = bpy.data.objects.new(name, d)
        o.location = loc
        o.rotation_euler = rot
        sc.collection.objects.link(o)

    area('Key', (2.8, -2.6, 3.2), (math.radians(50), 0, math.radians(45)), 3.4, 1150)
    area('Key2', (-3.0, -1.5, 2.1), (math.radians(70), 0, math.radians(-62)), 2.8, 420,
         (0.92, 0.96, 1.0))
    area('Rim', (-1.2, 3.4, 2.8), (math.radians(118), 0, math.radians(-158)), 2.4, 780,
         (1.0, 0.97, 0.90))
    area('Amb', (0.0, 0.0, 4.6), (0, 0, 0), 6.0, 150)

    h = size[2] * 0.5
    span = max(size[0], size[1], size[2] * 0.8)
    rad = span * 2.55 + 1.4
    e = math.radians(elev)
    a = math.radians(azim)
    cam_d = bpy.data.cameras.new('S42_Cam')
    cam_d.lens = 72
    cam = bpy.data.objects.new('S42_Cam', cam_d)
    cam.location = (rad * math.cos(e) * math.sin(a), -rad * math.cos(e) * math.cos(a),
                    h + rad * math.sin(e))
    cam.rotation_euler = (Vector((0, 0, h)) - cam.location).to_track_quat('-Z', 'Y').to_euler()
    sc.collection.objects.link(cam)
    sc.camera = cam

    sc.render.filepath = path
    sc.render.image_settings.file_format = 'PNG'
    sc.render.image_settings.color_mode = 'RGB'
    sc.render.image_settings.compression = 20
    bpy.ops.render.render(write_still=True)
    return path
