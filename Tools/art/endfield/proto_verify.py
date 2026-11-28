# S41b v2 independent verifier: re-imports exported GLBs in a clean Blender process.
# Usage: blender -b --factory-startup --python proto_verify.py -- --dir <endfield dir> --ids furnace,assembler --out <json>
import bpy, bmesh, json, math, os, sys
from collections import Counter


def parse_args():
    argv = sys.argv
    args = argv[argv.index('--') + 1:] if '--' in argv else []
    d = {}
    i = 0
    while i < len(args):
        d[args[i][2:]] = args[i + 1]
        i += 2
    return d


def clear():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)


def verify_one(path):
    clear()
    bpy.ops.import_scene.gltf(filepath=path)
    meshes = [o for o in bpy.context.scene.objects if o.type == 'MESH']
    res = {'file': os.path.basename(path), 'bytes': os.path.getsize(path), 'mesh_objects_imported': len(meshes)}
    bpy.ops.object.select_all(action='DESELECT')
    for o in meshes:
        o.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    if len(meshes) > 1:
        bpy.ops.object.join()
    obj = bpy.context.view_layer.objects.active
    mw = obj.matrix_world
    me = obj.data
    res['material_slots'] = len(me.materials)
    res['materials'] = [m.name if m else None for m in me.materials]
    res['uv_layers'] = len(me.uv_layers)
    res['color_attributes'] = [c.name for c in me.color_attributes]
    bm = bmesh.new()
    bm.from_mesh(me)
    res['tris_raw'] = len(bm.faces)
    bmesh.ops.remove_doubles(bm, verts=list(bm.verts), dist=1e-4)   # weld seams split by UV / material
    bmesh.ops.triangulate(bm, faces=list(bm.faces))
    bm.faces.ensure_lookup_table()
    res['tris'] = len(bm.faces)
    res['boundary_edges'] = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    res['nonmanifold_edges'] = sum(1 for e in bm.edges if len(e.link_faces) > 2)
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
    res['components'] = len(groups)
    res['component_min_z'] = sorted(round(min((mw @ v.co).z for f in g for v in f.verts), 4) for g in groups.values())
    wv = [mw @ v.co for v in bm.verts]
    bmin = [min(p[i] for p in wv) for i in range(3)]
    bmax = [max(p[i] for p in wv) for i in range(3)]
    res['bbox_min'] = [round(x, 4) for x in bmin]
    res['bbox_max'] = [round(x, 4) for x in bmax]
    res['size'] = [round(bmax[i] - bmin[i], 4) for i in range(3)]
    vol = 0.0
    for f in bm.faces:
        a, b, c = [mw @ v.co for v in f.verts]
        vol += a.dot(b.cross(c)) / 6.0
    res['signed_volume_world'] = round(vol, 4)
    cnt = Counter(f.material_index for f in bm.faces)
    res['tris_per_material_index'] = {str(k): v for k, v in sorted(cnt.items())}
    # yellow signal: vertex-colour attribute present and non-uniform?
    if me.color_attributes:
        ca = me.color_attributes[0]
        vals = set()
        for d in ca.data:
            vals.add(tuple(round(x, 2) for x in d.color))
        res['signal_unique_colors'] = len(vals)
    bm.free()
    res['images'] = sorted(set(im.name for im in bpy.data.images if im.name not in ('Render Result',)))
    return res


def main():
    a = parse_args()
    d = a['dir']
    ids = a['ids'].split(',')
    out = {}
    for mid in ids:
        for lod in (0, 1):
            name = f'SM_{mid}_LOD{lod}'
            out[name] = verify_one(os.path.join(d, name + '.glb'))
            print('HEADLESS_VERIFY', name, out[name]['tris'], out[name]['boundary_edges'], out[name]['components'])
    with open(a['out'], 'w', encoding='utf-8') as f:
        json.dump(out, f, ensure_ascii=False, indent=2)
    print('HEADLESS_VERIFY_DONE')


if __name__ == '__main__':
    main()
