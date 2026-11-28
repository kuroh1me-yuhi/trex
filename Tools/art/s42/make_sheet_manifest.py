# -*- coding: utf-8 -*-
"""S41c contact sheet + manifest from the built stats and verify JSONs.

  python make_sheet_manifest.py

Reads _stats/*_build.json and _stats/*_verify.json, cross-checks them, tiles the
13 LOD0 previews, and writes manifest.json.  Deliberately separate from Blender:
the manifest is a report about files on disk, so it must not depend on a scene.
"""
import glob
import hashlib
import json
import os
import sys

from PIL import Image, ImageDraw

OUT = r'E:\gameset\Art\MachineDesigns\s42'
STATS = os.path.join(OUT, '_stats')
PREVIEW = os.path.join(OUT, 'preview')

ORDER = [
    'miner', 'furnace', 'assembler', 'crusher', 'foundry',
    'chemical_plant', 'storage_tank', 'generator',
    'assembler_2', 'furnace_2', 'crusher_2', 'chemical_plant_2',
    'storage_tank_2',
]
T2 = ('assembler_2', 'furnace_2', 'crusher_2', 'chemical_plant_2',
      'storage_tank_2')


def load(path):
    if not os.path.exists(path):
        return None
    with open(path, 'r', encoding='utf-8') as f:
        return json.load(f)


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def main():
    rows = []
    problems = []
    for did in ORDER:
        b0 = load(os.path.join(STATS, '%s_LOD0_build.json' % did))
        v0 = load(os.path.join(STATS, '%s_LOD0_verify.json' % did))
        b1 = load(os.path.join(STATS, '%s_LOD1_build.json' % did))
        v1 = load(os.path.join(STATS, '%s_LOD1_verify.json' % did))
        if not (b0 and v0):
            problems.append('%s: missing LOD0 build/verify' % did)
            continue

        # build vs verify agreement -- the whole point of a second process.
        # Triangle counts may differ by a hair: the verifier welds coincident
        # verts at 1e-4 before counting, which can merge two coplanar slivers
        # into one face.  Anything beyond 8 tris means a real export difference.
        tris_delta = v0['tris'] - b0['tris']
        agree = (abs(tris_delta) <= 8
                 and b0['components'] == v0['components']
                 and b0['boundary_edges'] == v0['boundary_edges']
                 and b0['nonmanifold_edges'] == v0['nonmanifold_edges'])
        if not agree:
            problems.append('%s: build/verify mismatch tris %s/%s comp %s/%s'
                            % (did, b0['tris'], v0['tris'],
                               b0['components'], v0['components']))

        glb0 = os.path.join(OUT, 'SM_%s_LOD0.glb' % did)
        glb1 = os.path.join(OUT, 'SM_%s_LOD1.glb' % did)
        row = {
            'defid': did,
            'tier': 'T2' if did in T2 else 'T1',
            'footprint': v0['footprint'],
            'footprint_limit_m': v0['footprint_limit'],
            'bbox_m': {'min': v0['bbox_min'], 'max': v0['bbox_max'],
                       'size': v0['size']},
            'footprint_ok': v0['checks']['footprint_ok'],
            'lod0': {
                'tris': v0['tris'],
                'boundary_edges': v0['boundary_edges'],
                'nonmanifold_edges': v0['nonmanifold_edges'],
                'components': v0['components'],
                'material_slots': v0['material_slots'],
                'materials': v0['materials'],
                'max_texture': v0['max_texture'],
                'textures': v0['textures'],
                'glb_bytes': os.path.getsize(glb0) if os.path.exists(glb0) else 0,
                'glb_mb': round(os.path.getsize(glb0) / 1048576.0, 3)
                if os.path.exists(glb0) else 0.0,
                'sha256': sha256(glb0) if os.path.exists(glb0) else '',
                'preview': os.path.join('preview', '%s.png' % did),
                'yellow_area_ratio': b0['signal']['yellow_area_ratio'],
            },
            'lod1': {
                'tris': v1['tris'] if v1 else None,
                'boundary_edges': v1['boundary_edges'] if v1 else None,
                'nonmanifold_edges': v1['nonmanifold_edges'] if v1 else None,
                'components': v1['components'] if v1 else None,
                'max_texture': v1['max_texture'] if v1 else None,
                'glb_bytes': os.path.getsize(glb1) if os.path.exists(glb1) else 0,
                'glb_mb': round(os.path.getsize(glb1) / 1048576.0, 3)
                if os.path.exists(glb1) else 0.0,
                'sha256': sha256(glb1) if os.path.exists(glb1) else '',
            },
            'verify_pass': v0['pass'],
            'checks': v0['checks'],
            'build_verify_agree': agree,
        }
        rows.append(row)

    # contact sheet: 13 LOD0 previews, labelled
    tile, cols, pad = 512, 4, 8
    rowsn = (len(ORDER) + cols - 1) // cols
    W = cols * tile + pad * (cols + 1)
    H = rowsn * (tile + 26) + pad * (rowsn + 1)
    sheet = Image.new('RGB', (W, H), (26, 28, 33))
    d = ImageDraw.Draw(sheet)
    for i, did in enumerate(ORDER):
        p = os.path.join(PREVIEW, '%s.png' % did)
        if not os.path.exists(p):
            continue
        im = Image.open(p).convert('RGB').resize((tile, tile), Image.LANCZOS)
        c, r = i % cols, i // cols
        x = pad + c * (tile + pad)
        y = pad + r * (tile + 26 + pad)
        sheet.paste(im, (x, y))
        tag = 'T2' if did in T2 else 'T1'
        d.text((x + 6, y + tile + 6), '%s   [%s]' % (did, tag),
               fill=(232, 232, 236))
    sheet_path = os.path.join(OUT, 's42_contact_sheet.png')
    sheet.save(sheet_path)

    manifest = {
        'stage': 'S41c',
        'style': 'Arknights: Endfield',
        'units': 'metre, Z up, origin at footprint centre on the ground',
        'inset_per_side_m': 0.05,
        'materials': {
            'slot0': 'S42_Paint  (ambientCG Metal032 colour x colour-multiplier '
                     '(3.97,3.20,2.57) -> approx #E9E7E2)',
            'slot1': 'S42_Frame  (same Metal032 map set x (0.30,0.30,0.30))',
            'slot2': 'S42_Bare   (same Metal032 map set x (1.85,1.85,1.85), '
                     'clean bare steel, no rust tint)',
            'note': 'no hue/saturation/brightness node anywhere; the base colour '
                    'is only scaled, so the CC0 albedo is preserved.  Metal021 '
                    'and Metal064 were evaluated and rejected: camo mottling and '
                    'heavy orange rust respectively.',
        },
        'cc0_packs': ['ambientCG Metal032 (2K-JPG)'],
        'count': len(rows),
        'contact_sheet': 's42_contact_sheet.png',
        'machines': rows,
        'problems': problems,
        'all_pass': (not problems) and all(r['verify_pass'] for r in rows),
    }
    with open(os.path.join(OUT, 'manifest.json'), 'w', encoding='utf-8') as f:
        json.dump(manifest, f, ensure_ascii=False, indent=2)

    print('MANIFEST %d machines, all_pass=%s'
          % (len(rows), manifest['all_pass']))
    for p in problems:
        print('PROBLEM %s' % p)
    print('SHEET %s' % sheet_path)


if __name__ == '__main__':
    main()
