# -*- coding: utf-8 -*-
"""S41c independent verifier: re-imports the exported GLB in a fresh process.

Nothing here trusts the build stats.  The point is to catch the cases where the
exporter or the boolean changed the mesh after the build-time measurement --
welded seams, dropped islands, silently re-encoded textures.

  blender.exe -b --factory-startup --python verify_all.py -- --ids furnace,miner

Writes Art/MachineDesigns/s42/_stats/<id>_LOD<n>_verify.json and prints one
VERIFY line per model.
"""
import argparse
import hashlib
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bpy
import bmesh
import math
from mathutils import Vector

import specs

OUT = r'E:\gameset\Art\MachineDesigns\s42'
STATS = os.path.join(OUT, '_stats')

# footprint per DefId -- the authority is Data/machines.json, and these mirror it
FOOT = {
    'miner': (2, 2), 'furnace': (2, 2), 'assembler': (3, 3), 'crusher': (2, 2),
    'foundry': (3, 3), 'chemical_plant': (3, 3), 'storage_tank': (2, 2),
    'generator': (3, 2),
    'assembler_2': (4, 4), 'furnace_2': (3, 3), 'crusher_2': (3, 3),
    'chemical_plant_2': (4, 4), 'storage_tank_2': (3, 3),
}

TRI_LIMIT = {'0': {'T1': 8000, 'T2': 12000}, '1': {'T1': 2000, 'T2': 2000}}
GLB_LIMIT_MB = {'0': 3.0, '1': 1.2}
INSET = 0.05            # 5 cm per side, as required by the task
TEX_LIMIT = 1024

T2 = ('assembler_2', 'furnace_2', 'crusher_2', 'chemical_plant_2',
      'storage_tank_2')


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def tri_bm(me):
    bm = bmesh.new()
    bm.from_mesh(me)
    bmesh.ops.remove_doubles(bm, verts=list(bm.verts), dist=1e-4)
    bmesh.ops.triangulate(bm, faces=list(bm.faces))
    return bm


def components(bm):
    """Union-find over faces sharing an edge."""
    parent = list(range(len(bm.faces)))
    bm.faces.ensure_lookup_table()

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a

    def union(a, b):
        ra, rb = find(a), find(b)
        if ra != rb:
            parent[rb] = ra

    for e in bm.edges:
        lf = e.link_faces
        for i in range(1, len(lf)):
            union(lf[0].index, lf[i].index)
    return len({find(i) for i in range(len(bm.faces))})


def verify_one(did, lod):
    name = 'SM_%s_LOD%d' % (did, lod)
    path = os.path.join(OUT, name + '.glb')
    if not os.path.exists(path):
        return None
    clear()
    bpy.ops.import_scene.gltf(filepath=path)

    meshes = [o for o in bpy.context.scene.objects if o.type == 'MESH']
    if not meshes:
        return {'id': did, 'lod': lod, 'error': 'no mesh imported'}

    bpy.ops.object.select_all(action='DESELECT')
    for o in meshes:
        o.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    if len(meshes) > 1:
        bpy.ops.object.join()
    ob = bpy.context.view_layer.objects.active
    me = ob.data

    bm = tri_bm(me)
    tris = len(bm.faces)
    boundary = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    nonman = sum(1 for e in bm.edges if len(e.link_faces) > 2)
    comps = components(bm)

    mw = ob.matrix_world
    co = [mw @ v.co for v in bm.verts]
    mn = Vector((min(c.x for c in co), min(c.y for c in co), min(c.z for c in co)))
    mx = Vector((max(c.x for c in co), max(c.y for c in co), max(c.z for c in co)))
    size = [round(mx[i] - mn[i], 4) for i in range(3)]

    vol = 0.0
    for f in bm.faces:
        pts = [mw @ v.co for v in f.verts]
        for i in range(1, len(pts) - 1):
            vol += pts[0].dot(pts[i].cross(pts[i + 1])) / 6.0

    slots = len([m for m in me.materials if m is not None])
    uvs = [l.name for l in me.uv_layers]
    cols = [a.name for a in me.color_attributes]

    # texture resolution straight off the imported images
    tex = []
    for im in bpy.data.images:
        if im.size[0] == 0:
            continue
        tex.append({'name': im.name, 'w': im.size[0], 'h': im.size[1]})
    max_tex = max([t['w'] for t in tex], default=0)

    fp = FOOT[did]
    limit = [fp[0] - 2 * INSET, fp[1] - 2 * INSET]
    fp_ok = size[0] <= limit[0] + 1e-6 and size[1] <= limit[1] + 1e-6

    tier = 'T2' if did in T2 else 'T1'
    tri_lim = TRI_LIMIT[str(lod)][tier]
    glb_mb = os.path.getsize(path) / 1048576.0

    checks = {
        'tris_ok': tris <= tri_lim,
        'glb_mb_ok': glb_mb <= GLB_LIMIT_MB[str(lod)] + 1e-9,
        'boundary_ok': boundary == 0,
        'nonmanifold_ok': nonman == 0,
        'components_ok': comps == 1,
        'footprint_ok': fp_ok,
        'slots_ok': 1 <= slots <= 3,
        'texture_ok': max_tex <= TEX_LIMIT,
        'z0_ground_ok': abs(mn.z) <= 1e-3,
        'volume_ok': vol > 0.0,
        'uv_ok': len(uvs) >= 1,
        'color_ok': len(cols) >= 1,
    }
    return {
        'id': did, 'lod': lod, 'name': name,
        'tris': tris, 'tri_limit': tri_lim, 'tier': tier,
        'boundary_edges': boundary, 'nonmanifold_edges': nonman,
        'components': comps,
        'bbox_min': [round(v, 4) for v in mn],
        'bbox_max': [round(v, 4) for v in mx],
        'size': size,
        'footprint': list(fp),
        'footprint_limit': [round(v, 4) for v in limit],
        'signed_volume': round(vol, 6),
        'material_slots': slots,
        'materials': [m.name for m in me.materials if m is not None],
        'uv_layers': uvs,
        'color_attributes': cols,
        'textures': tex,
        'max_texture': max_tex,
        'glb_bytes': os.path.getsize(path),
        'glb_mb': round(glb_mb, 4),
        'glb_sha256': hashlib.sha256(open(path, 'rb').read()).hexdigest(),
        'checks': checks,
        'pass': all(checks.values()),
    }


def main():
    argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--ids', required=True)
    ap.add_argument('--lod', default='0,1')
    a = ap.parse_args(argv)

    os.makedirs(STATS, exist_ok=True)
    ids = [s.strip() for s in a.ids.split(',') if s.strip()]
    lods = [int(s) for s in a.lod.split(',') if s.strip()]

    bad = 0
    for did in ids:
        for lod in lods:
            st = verify_one(did, lod)
            if st is None:
                print('VERIFY %-16s LOD%d MISSING' % (did, lod))
                bad += 1
                continue
            if 'error' in st:
                print('VERIFY %-16s LOD%d ERROR %s' % (did, lod, st['error']))
                bad += 1
                continue
            with open(os.path.join(STATS, '%s_LOD%d_verify.json' % (did, lod)),
                      'w', encoding='utf-8') as f:
                json.dump(st, f, ensure_ascii=False, indent=2)
            fails = [k for k, v in st['checks'].items() if not v]
            if fails:
                bad += 1
            print('VERIFY %-16s LOD%d tris=%-5d/%d bnd=%-3d non=%-3d comp=%-2d '
                  'size=(%.3f,%.3f,%.3f) lim=(%.2f,%.2f) slots=%d tex=%d '
                  'glb=%.3fMB %s%s'
                  % (did, lod, st['tris'], st['tri_limit'], st['boundary_edges'],
                     st['nonmanifold_edges'], st['components'],
                     st['size'][0], st['size'][1], st['size'][2],
                     st['footprint_limit'][0], st['footprint_limit'][1],
                     st['material_slots'], st['max_texture'], st['glb_mb'],
                     'PASS' if st['pass'] else 'FAIL',
                     '' if st['pass'] else ' ' + ','.join(fails)))
    print('VERIFY_DONE bad=%d' % bad)


if __name__ == '__main__':
    main()
