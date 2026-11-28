# -*- coding: utf-8 -*-
"""S41c manifest + contact sheet.

Reads the per-machine build and verify statistics that build.py / verify.py wrote and
folds them into one Art/MachineDesigns/s42/manifest.json, then tiles the thirteen LOD0
previews into s42_contact_sheet.png.

Run:  python -X utf8 make_manifest.py [--sheet]
"""
import argparse
import glob
import hashlib
import json
import os
from datetime import datetime, timezone

from PIL import Image

ROOT = r'E:\gameset'
OUT = os.path.join(ROOT, 'Art', 'MachineDesigns', 's42')
STATS = os.path.join(OUT, '_stats')
PREVIEW = os.path.join(OUT, 'preview')

T1 = ['miner', 'furnace', 'assembler', 'crusher', 'foundry',
      'chemical_plant', 'storage_tank', 'generator']
T2 = ['assembler_2', 'furnace_2', 'crusher_2', 'chemical_plant_2', 'storage_tank_2']

FOOTPRINT = {
    'miner': (2, 2), 'furnace': (2, 2), 'assembler': (3, 3), 'crusher': (2, 2),
    'foundry': (3, 3), 'chemical_plant': (3, 3), 'storage_tank': (2, 2),
    'generator': (3, 2),
    'assembler_2': (4, 4), 'furnace_2': (3, 3), 'crusher_2': (3, 3),
    'chemical_plant_2': (4, 4), 'storage_tank_2': (3, 3),
}

TILE_M = 1.0          # 1 unit = 1 m; TileSizeCm = 100 in SimRuntime.h
INSET_M = 0.05        # per edge
BUDGET = {'lod0_t1_tris': 8000, 'lod0_t2_tris': 12000, 'lod1_tris': 2000,
          'lod0_glb_mb': 3.0, 'lod1_glb_mb': 1.2, 'texture_max_px': 1024,
          'material_slots': 3, 'signal_frac_min': 0.02, 'signal_frac_max': 0.06}


def read(path):
    with open(path, encoding='utf-8') as f:
        return json.load(f)


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def collect(did):
    rec = {'defid': did, 'tier': 2 if did in T2 else 1,
           'footprint_m': list(FOOTPRINT[did]), 'lods': {}}
    for lod in (0, 1):
        b = os.path.join(STATS, '%s_LOD%d_build.json' % (did, lod))
        v = os.path.join(STATS, '%s_LOD%d_verify.json' % (did, lod))
        if not (os.path.exists(b) and os.path.exists(v)):
            continue
        bs, vs = read(b), read(v)
        glb = os.path.join(OUT, 'SM_%s_LOD%d.glb' % (did, lod))
        rec['lods']['LOD%d' % lod] = {
            'tris': bs['tris'],
            'tris_verify': vs['tris'],
            'tris_budget': BUDGET['lod1_tris'] if lod else
            (BUDGET['lod0_t2_tris'] if did in T2 else BUDGET['lod0_t1_tris']),
            'size_m': [round(bs['size'][k], 4) for k in 'xyz'],
            'bbox_min': [round(v2, 4) for v2 in vs['bbox'][:3]],
            'bbox_max': [round(v2, 4) for v2 in vs['bbox'][3:]],
            'footprint_pass': bs['footprint_pass'],
            'footprint_limit_m': bs['footprint_limit_m'],
            'inset_per_edge_m': bs['inset_per_edge_m'],
            'boundary_edges': vs['boundary_edges'],
            'nonmanifold_edges': vs['nonmanifold_edges'],
            'components': vs['components'],
            'material_slots': vs['material_slots'],
            'material_names': vs['material_names'],
            'textures': [{'w': i['w'], 'h': i['h'], 'max_edge': i['max_edge']}
                         for i in vs['images']],
            'texture_max_edge': max([i['max_edge'] for i in vs['images']] or [0]),
            'glb_file': os.path.basename(glb),
            'glb_bytes': os.path.getsize(glb),
            'glb_mb': round(os.path.getsize(glb) / 1e6, 3),
            'glb_sha256': sha256(glb),
            'glb_budget_mb': BUDGET['lod0_glb_mb'] if lod == 0 else BUDGET['lod1_glb_mb'],
            'signal_area_frac': round(bs['signal_area_frac'], 4),
            'parts_before_union': bs['parts_before_union'],
            'stitched_braces': bs.get('stitched_braces', 0),
            'texture_set': bs.get('texture_set', ''),
            'verify_ok': vs['ok'],
            'preview': bs.get('preview', ''),
        }
        if lod == 0:
            rec['preview'] = os.path.join('preview', '%s.png' % did)
    l0 = rec['lods'].get('LOD0', {})
    rec['status'] = 'ok' if (l0.get('verify_ok') and l0.get('footprint_pass')
                             and rec['lods'].get('LOD1', {}).get('verify_ok')) else 'incomplete'
    return rec


def contact_sheet(ids, cols=4, cell=512, pad=14):
    tiles = []
    for did in ids:
        p = os.path.join(PREVIEW, '%s.png' % did)
        if os.path.exists(p):
            tiles.append((did, Image.open(p).convert('RGB').resize((cell, cell), Image.LANCZOS)))
    rows = (len(tiles) + cols - 1) // cols
    W = cols * cell + (cols + 1) * pad
    H = rows * cell + (rows + 1) * pad
    sheet = Image.new('RGB', (W, H), (34, 36, 40))
    for i, (_did, im) in enumerate(tiles):
        r, c = divmod(i, cols)
        sheet.paste(im, (pad + c * (cell + pad), pad + r * (cell + pad)))
    path = os.path.join(OUT, 's42_contact_sheet.png')
    sheet.save(path, optimize=True)
    return path, len(tiles)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--sheet', default='1')
    a = ap.parse_args()

    ids = T1 + T2
    built = [collect(d) for d in ids]
    tex_meta = read(os.path.join(ROOT, 'Tools', 'art', 's42', '_tex', 'meta.json'))
    tex_clean = read(os.path.join(ROOT, 'Tools', 'art', 's42', '_tex_clean', 'meta.json'))

    packs = {}
    for src, tag in ((tex_meta, 'tier1'), (tex_clean, 'tier2')):
        for slot, rec in src['slots'].items():
            key = rec['source_pack']
            packs.setdefault(key, {'source_pack': rec['source_pack'],
                                   'licence': rec['licence'], 'slots': [],
                                   'edge': rec['edge']})
            packs[key]['slots'].append({'tier': tag, 'slot': slot,
                                        'slot_index': rec['slot'],
                                        'edge': rec['edge'],
                                        'achieved_hex': rec.get('achieved_hex'),
                                        'maps_bytes': sum(m['bytes'] for m in rec['maps'].values())})

    manifest = {
        'schemaVersion': 3,
        'card': 'S41c',
        'style': 'Arknights: Endfield machine language',
        'generated_utc': datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'),
        'unit_scale': {'metres_per_tile': TILE_M,
                       'tile_source': 'Source/FactorySim/Public/SimRuntime.h TileSizeCm = 100',
                       'up_axis': 'Z', 'origin': 'bottom-face centre', 'foot_m': 0.0},
        'footprint_rule': {'inset_per_edge_m': INSET_M,
                           'assertion': 'size.x <= footprint.x - 2*inset and size.y <= footprint.y - 2*inset'},
        'budgets': BUDGET,
        'materials': {'slots': 3,
                      'notes': 'slot0 painted body (signal yellow is a UV strip, not a slot), '
                               'slot1 dark structural frame, slot2 unpainted bare steel; '
                               'no hue/saturation/contrast operator, single uniform linear gain '
                               'plus highlight shoulder only',
                      'packs': list(packs.values())},
        'counts': {'t1': len(T1), 't2': len(T2), 'total': len(ids),
                   'glb_files': sum(len(r['lods']) for r in built)},
        'contact_sheet': None,
        'machines': built,
    }

    if a.sheet == '1':
        path, n = contact_sheet(ids)
        manifest['contact_sheet'] = {'file': os.path.basename(path),
                                     'tiles': n, 'cols': 4,
                                     'bytes': os.path.getsize(path),
                                     'preview_source': 'preview/<defid>.png (LOD0, 1024^2)'}

    ok = [r for r in built if r['status'] == 'ok']
    manifest['status'] = 'ok' if len(ok) == len(ids) else 'incomplete'
    out = os.path.join(OUT, 'manifest.json')
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(manifest, f, ensure_ascii=False, indent=2)
    print('MANIFEST %s  machines=%d ok=%d  %.1f KB'
          % (out, len(built), len(ok), os.path.getsize(out) / 1024.0))
    for r in built:
        l0 = r['lods'].get('LOD0', {})
        print('  %-18s T%d %-4s tris=%-5d glb=%.2fMB sig=%.2f%% %s'
              % (r['defid'], r['tier'], r['status'], l0.get('tris', 0),
                 l0.get('glb_mb', 0), 100 * l0.get('signal_area_frac', 0),
                 'PASS' if l0.get('footprint_pass') else 'FAIL'))


if __name__ == '__main__':
    main()
