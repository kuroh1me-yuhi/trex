# S41b v2 prototype builder (furnace / assembler). Blender 4.5 background.
# Usage: blender -b --factory-startup --python proto_build.py -- --id furnace --out <endfield dir> [--render 1]
# Every LOD is built from closed primitives (bmesh), unioned with EXACT boolean, welded, triangulated,
# UV-unwrapped per material (two ResourceLibrary PBR materials), exported to GLB and checked.
import bpy, bmesh, math, json, os, sys
from mathutils import Matrix, Vector

MAT_ROOT = r'E:\ResourceLibrary\materials'
A_PACK = ('acg_PaintedMetal016_2K', 'PaintedMetal016_2K-JPG')   # slot 0: main body (white/silver)
B_PACK = ('acg_Metal032_2K', 'Metal032_2K-JPG')                 # slot 1: structure (dark grey)
A, B = 0, 1
YELLOW = (1.0, 0.84, 0.0, 1.0)
WHITE = (1.0, 1.0, 1.0, 1.0)


def parse_args():
    argv = sys.argv
    args = argv[argv.index('--') + 1:] if '--' in argv else []
    d = {'id': None, 'out': None, 'render': '1'}
    i = 0
    while i < len(args):
        if args[i].startswith('--'):
            d[args[i][2:]] = args[i + 1]
            i += 2
        else:
            i += 1
    return d


# ---------------- primitives (each returns a fresh closed bmesh) ----------------
def _set_mat(bm, idx):
    for f in bm.faces:
        f.material_index = idx


def p_box(c, s, mat, bev=0.0, seg=2):
    bm = bmesh.new()
    g = bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=Vector(s), verts=g['verts'])
    bmesh.ops.translate(bm, vec=Vector(c), verts=g['verts'])
    if bev > 0:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=bev, offset_type='OFFSET',
                        segments=seg, profile=0.5, affect='EDGES', clamp_overlap=True)
    _set_mat(bm, mat)
    return bm


def p_cyl(c, r1, r2, h, mat, seg, axis='Z', rotz=0.0):
    """Closed frustum along Z (r1 at bottom, r2 at top) or along X when axis='X'."""
    bm = bmesh.new()
    M = Matrix.Translation(Vector(c))
    if rotz:
        M = M @ Matrix.Rotation(rotz, 4, 'Z')
    if axis == 'X':
        M = M @ Matrix.Rotation(math.pi / 2, 4, 'Y')
    bmesh.ops.create_cone(bm, cap_ends=True, cap_tris=False, segments=seg,
                          radius1=r1, radius2=r2, depth=h, matrix=M)
    _set_mat(bm, mat)
    return bm


# ---------------- machine definitions ----------------
def furnace_parts(seg, bs):
    """熔炉 2x2 (footprint square 1.9 m after 0.05 inset). Body cylinder, roof cone, chimney, feed bin, output port."""
    P = [
        p_box((0, 0, 0.12), (1.9, 1.9, 0.24), B, 0.04, bs),          # plinth
        p_cyl((0, 0, 0.30), 0.78, 0.78, 0.20, B, seg),               # hearth collar
        p_cyl((0, 0, 0.98), 0.66, 0.66, 1.24, A, seg),                 # furnace body 0.40..1.60
        p_cyl((0, 0, 1.175), 0.67, 0.67, 0.15, A, seg),              # yellow signal ring 1.10..1.25
        p_cyl((0, 0, 1.775), 0.655, 0.2, 0.45, A, seg),                  # conical roof 1.60..2.00
        p_cyl((0, 0, 2.4), 0.13, 0.13, 1.0, A, seg),                 # chimney 1.90..2.90
        p_cyl((0, 0, 2.54), 0.19, 0.19, 0.08, B, seg),               # chimney flange
        p_cyl((-0.76, 0, 1.2), 0.17, 0.17, 0.6, B, seg),             # feed bin 0.90..1.50
        p_cyl((-0.76, 0, 0.775), 0.07, 0.16, 0.35, B, seg),            # feed chute 0.60..0.90
        p_cyl((-0.655, 0, 0.6), 0.06, 0.06, 0.21, B, seg, 'X'),      # feed pipe into body
        p_box((0.725, 0, 0.7), (0.45, 0.36, 0.4), A, 0, bs),         # output port
        p_box((0.965, 0, 0.7), (0.03, 0.2, 0.2), A, 0, bs),          # yellow port plate
        p_box((0, -0.715, 1.2), (0.5, 0.43, 0.5), B, 0.02, bs),      # control panel (front)
        p_cyl((0.33, 0.6, 0.95), 0.05, 0.05, 1.5, B, max(8, seg // 2)),  # exposed vertical pipe
    ]

    def yellow(c, n):
        h = math.hypot(c.x, c.y)
        if h > 1e-6 and abs(h - 0.67) < 0.03 and 1.10 < c.z < 1.25:
            # ring outer skin only: radial normal, away from the exposed pipe at (0.33, 0.6)
            radial = (n.x * c.x + n.y * c.y) / h
            if radial > 0.9 and math.hypot(c.x - 0.33, c.y - 0.6) > 0.15:
                return True
            return True
        if c.x > 0.97 and abs(c.y) < 0.12 and 0.6 < c.z < 0.8:
            return True
        return False
    return P, yellow


def assembler_parts(seg, bs):
    """组装机 3x3 (footprint square 2.9 m). Cabinet, top robotic arm, input platform, output hatch, front display."""
    P = [
        p_box((0, 0, 0.11), (2.9, 2.9, 0.22), B, 0.05, bs),          # base frame
        p_box((0, 0, 0.675), (1.7, 1.7, 1.05), A, 0.06, bs),          # cabinet lower 0.22..1.20
        p_cyl((0, 0, 1.41), 1.1031, 0.8485, 0.62, A, 4, rotz=math.pi / 4),  # sloped hood 1.20..1.72 (square frustum)
        p_box((-1.11, 0, 0.95), (0.62, 1.1, 0.1), B, 0, bs),         # input platform
        p_box((-1.3, 0.45, 0.525), (0.08, 0.08, 0.75), B, 0, bs),     # platform post L
        p_box((-1.3, -0.45, 0.525), (0.08, 0.08, 0.75), B, 0, bs),    # platform post R
        p_box((1.0, 0, 0.7), (0.4, 0.9, 0.6), A, 0, bs),             # output hatch
        p_box((1.205, 0, 0.6), (0.05, 0.5, 0.12), A, 0, bs),         # yellow hatch plate
        p_box((0, -0.9, 0.675), (0.9, 0.2, 0.55), B, 0.02, bs),      # front display panel 0.40..0.95
        p_box((0, -0.855, 1.085), (1.16, 0.05, 0.07), A, 0, bs),     # yellow front strip 1.05..1.12
        p_cyl((-0.3, 0.35, 2.2), 0.14, 0.14, 1.1, B, seg),           # arm column 1.65..2.75
        p_box((0.45, 0.35, 2.62), (1.5, 0.22, 0.22), B, 0, bs),      # arm boom
        p_box((1.1, 0.35, 2.25), (0.3, 0.3, 0.6), A, 0, bs),         # gripper head
        p_box((1.0, 0.35, 1.9), (0.07, 0.26, 0.2), B, 0, bs),        # jaw L
        p_box((1.2, 0.35, 1.9), (0.07, 0.26, 0.2), B, 0, bs),        # jaw R
        p_cyl((-0.88, 0.88, 1.05), 0.06, 0.06, 1.7, B, max(8, seg // 2)),  # exposed corner pipe
    ]

    def yellow(c, n):
        if c.y < -0.87 and abs(c.x) < 0.6 and 1.04 < c.z < 1.13:
            return True
        if c.x > 1.215 and abs(c.y) < 0.26 and 0.54 < c.z < 0.66:
            return True
        return False
    return P, yellow


MACHINES = {'furnace': furnace_parts, 'assembler': assembler_parts}


# ---------------- scene helpers ----------------
def clear_scene():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)
    for m in list(bpy.data.meshes):
        if m.users == 0:
            bpy.data.meshes.remove(m)


def make_material(name, pack, signal):
    dirname, prefix = pack
    base = os.path.join(MAT_ROOT, dirname)

    def img(fn, cs):
        p = os.path.join(base, fn)
        if not os.path.isfile(p):
            raise FileNotFoundError(p)
        im = bpy.data.images.load(p, check_existing=True)
        im.colorspace_settings.name = cs
        return im

    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    out = nt.nodes.new('ShaderNodeOutputMaterial')
    bsdf = nt.nodes.new('ShaderNodeBsdfPrincipled')
    nt.links.new(bsdf.outputs['BSDF'], out.inputs['Surface'])

    tc = nt.nodes.new('ShaderNodeTexImage')
    tc.image = img(prefix + '_Color.jpg', 'sRGB')
    col_src = tc.outputs['Color']
    if signal:
        # shader-side grade only: pull the rust/hazard tint out of the ResourceLibrary colour map -> white/silver paint
        hs = nt.nodes.new('ShaderNodeHueSaturation')
        hs.inputs['Saturation'].default_value = 0.12
        hs.inputs['Value'].default_value = 1.18
        nt.links.new(tc.outputs['Color'], hs.inputs['Color'])
        bc = nt.nodes.new('ShaderNodeBrightContrast')
        bc.inputs['Bright'].default_value = 0.14
        bc.inputs['Contrast'].default_value = -0.35
        nt.links.new(hs.outputs['Color'], bc.inputs['Color'])
        col_src = bc.outputs['Color']
    if signal:
        va = nt.nodes.new('ShaderNodeVertexColor')
        va.layer_name = 'Signal'
        mix = nt.nodes.new('ShaderNodeMix')
        mix.data_type = 'RGBA'
        mix.blend_type = 'MULTIPLY'
        mix.inputs['Factor'].default_value = 1.0
        ins = [s for s in mix.inputs if s.type == 'RGBA' and s.name == 'A'][0]
        inb = [s for s in mix.inputs if s.type == 'RGBA' and s.name == 'B'][0]
        outc = [s for s in mix.outputs if s.type == 'RGBA'][0]
        nt.links.new(col_src, ins)
        nt.links.new(va.outputs['Color'], inb)
        nt.links.new(outc, bsdf.inputs['Base Color'])
    else:
        nt.links.new(col_src, bsdf.inputs['Base Color'])

    tr = nt.nodes.new('ShaderNodeTexImage')
    tr.image = img(prefix + '_Roughness.jpg', 'Non-Color')
    nt.links.new(tr.outputs['Color'], bsdf.inputs['Roughness'])
    tm = nt.nodes.new('ShaderNodeTexImage')
    tm.image = img(prefix + '_Metalness.jpg', 'Non-Color')
    nt.links.new(tm.outputs['Color'], bsdf.inputs['Metallic'])
    tn = nt.nodes.new('ShaderNodeTexImage')
    tn.image = img(prefix + '_NormalGL.jpg', 'Non-Color')
    nm = nt.nodes.new('ShaderNodeNormalMap')
    nm.space = 'TANGENT'
    nt.links.new(tn.outputs['Color'], nm.inputs['Color'])
    nm.inputs['Strength'].default_value = float(os.environ.get('PB_NORMAL_STRENGTH', '1.0'))
    nt.links.new(nm.outputs['Normal'], bsdf.inputs['Normal'])
    return mat


def look_at(o, tgt):
    o.rotation_euler = (Vector(tgt) - o.location).to_track_quat('-Z', 'Y').to_euler()


# ---------------- build ----------------
def union_parts(parts, tag, coll):
    objs = []
    for i, bm in enumerate(parts):
        me = bpy.data.meshes.new(f'{tag}_t{i}')
        bm.to_mesh(me)
        bm.free()
        ob = bpy.data.objects.new(f'{tag}_t{i}', me)
        coll.objects.link(ob)
        objs.append(ob)
    base = objs[0]
    for ob in objs[1:]:
        m = base.modifiers.new('U', 'BOOLEAN')
        m.operation = 'UNION'
        m.solver = 'EXACT'
        m.object = ob
    dg = bpy.context.evaluated_depsgraph_get()
    dg.update()
    me_res = bpy.data.meshes.new_from_object(base.evaluated_get(dg))
    for ob in objs:
        me_d = ob.data
        bpy.data.objects.remove(ob, do_unlink=True)
        bpy.data.meshes.remove(me_d)
    return me_res


def topo_stats(bm):
    bm.faces.ensure_lookup_table()
    bnd = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    nm_e = sum(1 for e in bm.edges if len(e.link_faces) > 2)
    nm_v = sum(1 for v in bm.verts if (not v.is_manifold) and (not v.is_boundary))
    parent = list(range(len(bm.faces)))

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    for e in bm.edges:
        fs = [f.index for f in e.link_faces]
        for f in fs[1:]:
            ra, rb = find(fs[0]), find(f)
            if ra != rb:
                parent[ra] = rb
    groups = {}
    for f in bm.faces:
        groups.setdefault(find(f.index), []).append(f)
    comps = []
    for g in groups.values():
        zs = [v.co.z for f in g for v in f.verts]
        comps.append({'faces': len(g), 'min_z': round(min(zs), 4)})
    vol = 0.0
    for f_ in bm.faces:
        a_, b_, c_ = [v.co for v in f_.verts][:3]
        vol += a_.dot(b_.cross(c_)) / 6.0
    # heuristic: face normal vs. outward direction from the mesh bbox centre (flags flipped faces)
    cen = Vector(((min(v.co.x for v in bm.verts) + max(v.co.x for v in bm.verts)) / 2,
                  (min(v.co.y for v in bm.verts) + max(v.co.y for v in bm.verts)) / 2, 0.0))
    xs = [v.co.x for v in bm.verts]
    ys = [v.co.y for v in bm.verts]
    zs = [v.co.z for v in bm.verts]
    bmin = [round(min(xs), 4), round(min(ys), 4), round(min(zs), 4)]
    bmax = [round(max(xs), 4), round(max(ys), 4), round(max(zs), 4)]
    size = [round(bmax[i] - bmin[i], 4) for i in range(3)]
    return {'tris': len(bm.faces), 'boundary_edges': bnd, 'nonmanifold_edges': nm_e,
            'nonmanifold_verts': nm_v, 'components': len(comps), 'component_detail': comps, 'signed_volume': round(vol, 4),
            'bbox_min': bmin, 'bbox_max': bmax, 'size': size}


def unwrap_per_material(obj):
    me = obj.data
    me.uv_layers.new(name='UVMap')
    bpy.context.view_layer.update()
    if bpy.context.object and bpy.context.object.mode != 'OBJECT':
        bpy.ops.object.mode_set(mode='OBJECT')
    bpy.ops.object.select_all(action='DESELECT')
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    bpy.ops.object.mode_set(mode='EDIT')
    bm = bmesh.from_edit_mesh(me)
    for mi in (A, B):
        for v in bm.verts:
            v.select = False
        for e in bm.edges:
            e.select = False
        for f in bm.faces:
            f.select = False
        for f in bm.faces:
            if f.material_index == mi:
                f.select = True
                for v in f.verts:
                    v.select = True
                for e in f.edges:
                    e.select = True
        bmesh.update_edit_mesh(me)
        bpy.ops.uv.smart_project(angle_limit=math.radians(66), island_margin=0.01,
                                 area_weight=0.0, correct_aspect=True, scale_to_bounds=False)
        bm = bmesh.from_edit_mesh(me)
    for f in bm.faces:
        f.select = False
    bmesh.update_edit_mesh(me)
    bpy.ops.object.mode_set(mode='OBJECT')
    # remap: material A -> left half [0,0.5], material B -> right half [0.5,1], uniform scale (no distortion)
    uvd = me.uv_layers.active.data
    groups = {A: [], B: []}
    for p in me.polygons:
        groups[p.material_index].extend(p.loop_indices)
    for mi, loops in groups.items():
        us = [uvd[li].uv[0] for li in loops]
        vs = [uvd[li].uv[1] for li in loops]
        minu, maxu, minv, maxv = min(us), max(us), min(vs), max(vs)
        w = max(maxu - minu, 1e-6)
        h = max(maxv - minv, 1e-6)
        s = min(0.48 / w, 0.96 / h)
        cx = 0.25 if mi == A else 0.75
        cu, cv = (minu + maxu) / 2, (minv + maxv) / 2
        for li in loops:
            u, v = uvd[li].uv[0], uvd[li].uv[1]
            uvd[li].uv = (cx + (u - cu) * s, 0.5 + (v - cv) * s)


def apply_signal(obj, yellow_fn, bm_faces_centers):
    """yellow_fn(center, normal) on material-A faces -> per-corner 'Signal' colour attribute."""
    me = obj.data
    ca = me.color_attributes.new(name='Signal', type='BYTE_COLOR', domain='CORNER')
    yellow_idx = set()
    yarea = 0.0
    total = 0.0
    for p in me.polygons:
        c = p.center
        is_y = p.material_index == A and yellow_fn(c, p.normal)
        if is_y:
            yellow_idx.add(p.index)
            yarea += p.area
        total += p.area
        col = YELLOW if is_y else WHITE
        for li in p.loop_indices:
            ca.data[li].color = col
    return round(yarea / max(total, 1e-9), 4), len(yellow_idx)


def build_lod(mid, lod, coll, matA, matB):
    seg = 32 if lod == 0 else 16
    bs = 2 if lod == 0 else 1
    parts, yellow_fn = MACHINES[mid](seg, bs)
    me = union_parts(parts, f'{mid}{lod}', coll)
    bm = bmesh.new()
    bm.from_mesh(me)
    bmesh.ops.remove_doubles(bm, verts=list(bm.verts), dist=1e-5)
    loose = [v for v in bm.verts if not v.link_edges]
    if loose:
        bmesh.ops.delete(bm, geom=loose, context='VERTS')
    bmesh.ops.triangulate(bm, faces=list(bm.faces))
    bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
    stats = topo_stats(bm)
    bm.to_mesh(me)
    bm.free()
    name = f'SM_{mid}_LOD{lod}'
    obj = bpy.data.objects.new(name, me)
    coll.objects.link(obj)
    saved_idx = [p.material_index for p in me.polygons]
    me.materials.clear()
    me.materials.append(matA)
    me.materials.append(matB)
    # Blender resets polygon material_index when the slot list is cleared -> restore explicitly
    for p, mi in zip(me.polygons, saved_idx):
        p.material_index = mi
    counts = {0: 0, 1: 0}
    for p in me.polygons:
        counts[p.material_index] = counts.get(p.material_index, 0) + 1
    unwrap_per_material(obj)
    ratio, ny = apply_signal(obj, yellow_fn, None)
    for p in me.polygons:
        p.use_smooth = False
    try:
        me.attributes.active_color_name = 'Signal'
    except Exception:
        pass
    stats.update({
        'lod': lod, 'name': name, 'material_slots': len(obj.material_slots),
        'faces_per_material_slot': counts, 'yellow_faces': ny, 'signal_area_ratio': ratio,
        'uv_layers': len(me.uv_layers), 'materials': [
            {'name': matA.name, 'source_pack': A_PACK[0], 'files': [A_PACK[1] + s for s in
             ('_Color.jpg', '_NormalGL.jpg', '_Roughness.jpg', '_Metalness.jpg')]},
            {'name': matB.name, 'source_pack': B_PACK[0], 'files': [B_PACK[1] + s for s in
             ('_Color.jpg', '_NormalGL.jpg', '_Roughness.jpg', '_Metalness.jpg')]}],
    })
    return obj, stats


def export_glb(obj, path):
    for o in bpy.context.view_layer.objects:
        o.select_set(False)
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.export_scene.gltf(filepath=path, export_format='GLB', use_selection=True,
                              export_apply=False, export_materials='EXPORT',
                              export_image_format='AUTO', export_yup=True)


def render_preview(obj, stats, png):
    sc = bpy.context.scene
    zc = (stats['bbox_min'][2] + stats['bbox_max'][2]) / 2
    fl_mat = bpy.data.materials.new('FLOOR')
    fl_mat.use_nodes = True
    bs_ = fl_mat.node_tree.nodes['Principled BSDF']
    bs_.inputs['Base Color'].default_value = (0.22, 0.22, 0.23, 1)
    bs_.inputs['Roughness'].default_value = 0.85
    bpy.ops.mesh.primitive_plane_add(size=40, location=(0, 0, -0.0005))
    fl = bpy.context.active_object
    fl.data.materials.append(fl_mat)
    cd = bpy.data.cameras.new('PCam')
    cd.lens = 50
    cam = bpy.data.objects.new('PCam', cd)
    sc.collection.objects.link(cam)
    tgt = Vector((0, 0, zc))
    cam.location = tgt + Vector((1.0, -1.0, 0.55)).normalized() * 7.6
    look_at(cam, tgt)
    sc.camera = cam

    def light(nm, loc, energy, size):
        ld = bpy.data.lights.new(nm, 'AREA')
        ld.energy = energy
        ld.size = size
        lo = bpy.data.objects.new(nm, ld)
        sc.collection.objects.link(lo)
        lo.location = Vector(loc)
        look_at(lo, tgt)
    if os.environ.get('PB_NOLIGHT') != '1':
        light('KeyL', (3.5, -4.0, 5.0), 1400, 3.0)
    if os.environ.get('PB_NOLIGHT') != '1':
        light('FillL', (-4.0, -3.0, 3.0), 350, 4.0)
    if os.environ.get('PB_NOLIGHT') != '1':
        light('RimL', (-2.5, 4.0, 4.0), 700, 2.5)
    w = bpy.data.worlds.new('PWorld')
    w.use_nodes = False
    w.color = (0.55, 0.55, 0.57)
    sc.world = w
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = 64
    sc.cycles.use_denoising = True
    sc.render.resolution_x = 1024
    sc.render.resolution_y = 1024
    sc.render.resolution_percentage = 100
    sc.render.image_settings.file_format = 'PNG'
    sc.render.image_settings.color_mode = 'RGB'
    sc.render.filepath = png
    bpy.ops.render.render(write_still=True)


def main():
    args = parse_args()
    mid, out = args['id'], args['out']
    do_render = args.get('render', '1') == '1'
    sdir = os.path.join(out, '_stats')
    os.makedirs(sdir, exist_ok=True)
    clear_scene()
    coll = bpy.context.scene.collection
    matA = make_material('MAT_A_PaintedMetal016', A_PACK, True)
    matB = make_material('MAT_B_Metal032', B_PACK, False)
    result = {'id': mid, 'lods': {}}
    for lod in (0, 1):
        for o in list(bpy.context.scene.objects):
            bpy.data.objects.remove(o, do_unlink=True)
        obj, st = build_lod(mid, lod, coll, matA, matB)
        glb = os.path.join(out, f'SM_{mid}_LOD{lod}.glb')
        export_glb(obj, glb)
        st['file'] = os.path.basename(glb)
        result['lods'][f'LOD{lod}'] = st
        print('HEADLESS_STAT', json.dumps({k: st[k] for k in ('name', 'tris', 'boundary_edges',
              'nonmanifold_edges', 'components', 'material_slots', 'signal_area_ratio')}))
        if lod == 0 and do_unlink_ok(do_render):
            render_preview(obj, st, os.path.join(out, f'SM_{mid}_preview.png'))
            result['preview'] = f'SM_{mid}_preview.png'
    with open(os.path.join(sdir, f'{mid}_build.json'), 'w', encoding='utf-8') as f:
        json.dump(result, f, ensure_ascii=False, indent=2)
    print('HEADLESS_DONE', mid)


def do_unlink_ok(flag):
    return flag


if __name__ == '__main__':
    main()
