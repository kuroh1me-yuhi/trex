# S41b v2 metadata writer (system Python, no Blender). Merges build + verify stats into _meta/<id>.json.
# Usage: python -X utf8 proto_meta.py --ids furnace,assembler
import hashlib, json, os, sys

ROOT = r'E:\gameset'
OUT = os.path.join(ROOT, 'Art', 'MachineDesigns', 'endfield')
STATS = os.path.join(OUT, '_stats')
META = os.path.join(ROOT, 'Tools', 'art', 'endfield', '_meta')


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def main():
    ids = sys.argv[sys.argv.index('--ids') + 1].split(',')
    machines = json.load(open(os.path.join(ROOT, 'Data', 'machines.json'), encoding='utf-8'))['machines']
    by_id = {m['id']: m for m in machines}
    build = {i: json.load(open(os.path.join(STATS, f'{i}_build.json'), encoding='utf-8')) for i in ids}
    verify = json.load(open(os.path.join(STATS, 'verify_v2.json'), encoding='utf-8'))
    os.makedirs(META, exist_ok=True)
    for mid in ids:
        fp = by_id[mid]['footprint']
        rec = {
            'id': mid,
            'name': by_id[mid]['name'],
            'footprint': {'width': fp['width'], 'height': fp['height']},
            'tile_m': 1.0,
            'inset_m': 0.05,
            'units': 'metres, Z up, origin at bottom-centre, base at z=0',
            'prototype': 'S41b v2 (furnace / assembler only; T2 variants and the other six machines not built)',
            'preview': f'SM_{mid}_preview.png',
            'preview_render': 'Cycles CPU 64 spp, 1024x1024, 3/4 view, 3-point area lights, grey background',
            'build_script': 'Tools/art/endfield/proto_build.py',
            'verify_script': 'Tools/art/endfield/proto_verify.py (re-import in separate Blender process)',
            'verify_stats_file': '_stats/verify_v2.json',
        }
        for lod in ('LOD0', 'LOD1'):
            b = build[mid]['lods'][lod]
            glb = os.path.join(OUT, b['file'])
            v = verify[b['name']]
            rec[lod] = {
                'tris': b['tris'],
                'boundary_edges': b['boundary_edges'],
                'nonmanifold_edges': b['nonmanifold_edges'],
                'components': b['components'],
                'bbox_min': b['bbox_min'],
                'bbox_max': b['bbox_max'],
                'size': b['size'],
                'material_slots': b['material_slots'],
                'materials': [{'name': m['name'], 'source_pack': m['source_pack'], 'files': m['files']}
                              for m in b['materials']],
                'signal_area_ratio': b['signal_area_ratio'],
                'signal_mat': 'MAT_A base colour = graded Color map x Color Attribute "Signal" (yellow mask)',
                'file': b['file'],
                'bytes': os.path.getsize(glb),
                'sha256': sha256(glb),
                'verify_reimport': {
                    'tris': v['tris'], 'boundary_edges': v['boundary_edges'],
                    'nonmanifold_edges': v['nonmanifold_edges'], 'components': v['components'],
                    'material_slots': v['material_slots'], 'bbox_min': v['bbox_min'],
                    'bbox_max': v['bbox_max'], 'signed_volume_world': v['signed_volume_world'],
                },
            }
        with open(os.path.join(META, f'{mid}.json'), 'w', encoding='utf-8') as f:
            json.dump(rec, f, ensure_ascii=False, indent=2)
        print('META_WRITTEN', mid)


if __name__ == '__main__':
    main()
