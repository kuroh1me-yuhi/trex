# -*- coding: utf-8 -*-
"""S41c independent verification.

  blender.exe --background --factory-startup --python verify.py -- --ids furnace,assembler

Re-imports each exported GLB into an empty scene and re-measures it from scratch.  The
point is that nothing here trusts the build statistics: if the exporter dropped a part,
merged two materials or scaled the mesh, this pass says so.  Writes
Art/MachineDesigns/s42/_stats/<DefId>_LOD<n>_verify.json and prints one line per file.
"""
import argparse
import hashlib
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bpy  # noqa: E402
import bmesh  # noqa: E402

OUT = r'E:\gameset\Art\MachineDesigns\s42'
STATS = os.path.join(OUT, '_stats')
INSET = 0.05
FOOTPRINT = {
    'miner': (2, 2), 'furnace': (2, 2), 'assembler': (3, 3), 'crusher': (2, 2),
    'foundry': (3, 3), 'chemical_plant': (3, 3), 'storage_tank': (2, 2),
    'generator': (3, 2),
    'assembler_2': (4, 4), 'furnace_2': (3, 3), 'crusher_2': (3, 3),
    'chemical_plant_2': (4, 4), 'storage_tank_2': (3, 3),
}


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def verify_one(path, defid, lod):
    clear()
    bpy.ops.import_scene.gltf(filepath=path)
    meshes = [o for o in bpy.context.scene.objects if o.type == 'MESH']
    if not meshes:
        return {'defid': defid, 'lod': lod, 'error': 'no mesh imported'}

    # Bake world transforms into the mesh so the bbox is measured in metres.
    bpy.ops.object.select_all(action='DESELECT')
    for o in meshes:
        o.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    bpy.ops.object.join()
    ob = bpy.context.view_layer.objects.active

    bm = bmesh.new()
    bm.from_mesh(ob.data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-4)
    bmesh.ops.triangulate(bm, faces=bm.faces, quad_method='SHORT_EDGE',
                          ngon_method='BEAUTY')
    bm.verts.ensure_lookup_table()

    tris = sum(max(0, len(f.verts) - 2) for f in bm.faces)
    boundary = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    nonmanifold = sum(1 for e in bm.edges if len(e.link_faces) > 2)

    seen = set()
    components = 0
    islands = []
    for v in bm.verts:
        if v.index in seen:
            continue
        components += 1
        stack = [v]
        seen.add(v.index)
        comp_verts = [v]
        while stack:
            cur = stack.pop()
            for e in cur.link_edges:
                o = e.other_vert(cur)
                if o.index not in seen:
                    seen.add(o.index)
                    stack.append(o)
                    comp_verts.append(o)
        cxs = [w.co.x for w in comp_verts]
        cys = [w.co.y for w in comp_verts]
        czs = [w.co.z for w in comp_verts]
        islands.append({'verts': len(comp_verts),
                        'bbox': [round(min(cxs), 3), round(max(cxs), 3),
                                 round(min(cys), 3), round(max(cys), 3),
                                 round(min(czs), 3), round(max(czs), 3)]})
    islands.sort(key=lambda i: -i['verts'])

    xs = [v.co.x for v in bm.verts]
    ys = [v.co.y for v in bm.verts]
    zs = [v.co.z for v in bm.verts]
    bbox = [min(xs), max(xs), min(ys), max(ys), min(zs), max(zs)]
    size = {'x': bbox[1] - bbox[0], 'y': bbox[3] - bbox[2], 'z': bbox[5] - bbox[4]}
    bm.free()

    fp = FOOTPRINT[defid]
    limit = [fp[0] - 2 * INSET, fp[1] - 2 * INSET]
    fp_ok = bool(size['x'] <= limit[0] + 1e-6 and size['y'] <= limit[1] + 1e-6)

    # material slots, triangle share per slot, and the texture images the GLB carries
    slots = []
    for m in ob.data.materials:
        slots.append(m.name if m else None)
    tex = []
    for img in bpy.data.images:
        if img.name in ('Render Result', 'Viewer Node') or img.size[0] == 0:
            continue
        tex.append({'name': img.name, 'w': img.size[0], 'h': img.size[1],
                    'max_edge': max(img.size[0], img.size[1])})
    tex_ok = all(t['max_edge'] <= 1024 for t in tex) if tex else False

    tris_per_slot = [0] * max(1, len(slots))
    for p in ob.data.polygons:
        i = p.material_index if p.material_index < len(tris_per_slot) else 0
        tris_per_slot[i] += max(0, len(p.vertices) - 2)

    return {
        'defid': defid, 'lod': lod,
        'file': os.path.basename(path),
        'bytes': os.path.getsize(path),
        'mb': round(os.path.getsize(path) / 1e6, 3),
        'sha256': sha256(path),
        'tris': tris,
        'boundary_edges': boundary,
        'nonmanifold_edges': nonmanifold,
        'components': components,
        'islands': islands[:8],
        'footprint_m': list(fp),
        'footprint_limit_m': [round(v, 4) for v in limit],
        'inset_per_edge_m': INSET,
        'footprint_pass': fp_ok,
        'size': {k: round(v, 4) for k, v in size.items()},
        'bbox': [round(v, 4) for v in bbox],
        'material_slots': len(slots),
        'material_names': slots,
        'tris_per_slot': tris_per_slot,
        'images': tex,
        'textures_within_1024': tex_ok,
        'min_z': round(bbox[4], 4),
        'grounded': abs(bbox[4]) < 1e-3,
    }


def main():
    argv = sys.argv
    argv = argv[argv.index('--') + 1:] if '--' in argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--ids', default='furnace,assembler')
    ap.add_argument('--lod', default='0,1')
    a = ap.parse_args(argv)
    os.makedirs(STATS, exist_ok=True)
    for did in [s.strip() for s in a.ids.split(',') if s.strip()]:
        for lod in [int(s) for s in a.lod.split(',') if s.strip()]:
            glb = os.path.join(OUT, 'SM_%s_LOD%d.glb' % (did, lod))
            if not os.path.exists(glb):
                print('MISSING %s' % glb)
                continue
            r = verify_one(glb, did, lod)
            with open(os.path.join(STATS, '%s_LOD%d_verify.json' % (did, lod)), 'w',
                      encoding='utf-8', newline='\n') as f:
                json.dump(r, f, ensure_ascii=False, indent=2)
            ok = (r.get('boundary_edges') == 0 and r.get('nonmanifold_edges') == 0
                  and r.get('components') == 1 and r.get('footprint_pass')
                  and r.get('textures_within_1024'))
            print('VERIFY %-16s LOD%d tris=%-5d bnd=%-2d nm=%-2d comp=%-2d slots=%d '
                  'tex=%d %s %.2fMB'
                  % (did, lod, r.get('tris', 0), r.get('boundary_edges', -1),
                     r.get('nonmanifold_edges', -1), r.get('components', -1),
                     r.get('material_slots', 0), len(r.get('images', [])),
                     'OK  ' if ok else 'FAIL', r.get('mb', 0)))


if __name__ == '__main__':
    main()
