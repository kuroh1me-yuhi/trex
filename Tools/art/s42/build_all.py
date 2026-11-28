# -*- coding: utf-8 -*-
"""S41c build driver (kit.py route).

  blender.exe -b --factory-startup --python build_all.py -- --ids miner,crusher --lod 0,1 --preview 1

furnace and assembler keep their hand-tuned builders in build_proto.py (they were
iterated five rounds against the reference previews); the other eleven are
parametric specs in specs.py driven by kitgen.gen.
"""
import argparse
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bpy  # noqa: E402

import kit  # noqa: E402
import kitgen  # noqa: E402
import specs  # noqa: E402
import build_proto as BP  # noqa: E402

OUT = r'E:\gameset\Art\MachineDesigns\s42'
STATS = os.path.join(OUT, '_stats')
PREVIEW = os.path.join(OUT, 'preview')
LOD1_TRIS = 1980          # budget 2000; headroom for exporter rounding


def built_fn(spec):
    def parts(lod):
        return kitgen.gen(spec, lod)
    return parts


def yellow_fn(spec):
    def zones(lod):
        return kitgen.yellow_zones(spec)
    return zones


def source_for(did):
    if did == 'furnace':
        cfg = BP.MACHINES['furnace']
        return cfg['fp'], cfg['parts'], cfg['yellow'], 8000
    if did == 'assembler':
        cfg = BP.MACHINES['assembler']
        return cfg['fp'], cfg['parts'], cfg['yellow'], 8000
    spec_fn, fp, tri = specs.SPECS[did]
    sp = spec_fn()
    sp['fp'] = fp
    return fp, built_fn(sp), yellow_fn(sp), tri


def parse():
    argv = sys.argv
    argv = argv[argv.index('--') + 1:] if '--' in argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--ids', default='furnace,assembler')
    ap.add_argument('--lod', default='0,1')
    ap.add_argument('--preview', default='1')
    ap.add_argument('--samples', default='64')
    return ap.parse_args(argv)


def main():
    a = parse()
    os.makedirs(STATS, exist_ok=True)
    os.makedirs(PREVIEW, exist_ok=True)
    ids = [s.strip() for s in a.ids.split(',') if s.strip()]
    lods = [int(s) for s in a.lod.split(',') if s.strip()]

    for did in ids:
        fp, parts, yellow, tri0 = source_for(did)
        for lod in lods:
            bpy.ops.wm.read_factory_settings(use_empty=True)
            ob, st = kit.build_machine(
                did, fp, parts, yellow, OUT, lod=lod,
                render=(a.preview == '1' and lod == 0),
                tri_limit=tri0 if lod == 0 else LOD1_TRIS,
                samples=int(a.samples))
            name = 'SM_%s_LOD%d' % (did, lod)
            # the driver writes SM_-prefixed files so the verifier and the
            # manifest agree on one naming scheme
            src = os.path.join(OUT, '%s_LOD%d.glb' % (did, lod))
            dst = os.path.join(OUT, name + '.glb')
            if os.path.exists(src):
                os.replace(src, dst)
            st['glb'] = dst
            st['glb_bytes'] = os.path.getsize(dst)
            st['glb_mb'] = round(st['glb_bytes'] / 1048576.0, 3)
            st['glb_sha256'] = kit.sha256(dst)
            png_src = os.path.join(OUT, '%s_LOD0_preview.png' % did)
            if lod == 0 and os.path.exists(png_src):
                png_dst = os.path.join(PREVIEW, '%s.png' % did)
                os.replace(png_src, png_dst)
                st['preview'] = os.path.basename(png_dst)
            with open(os.path.join(STATS, '%s_LOD%d_build.json' % (did, lod)),
                      'w', encoding='utf-8') as f:
                json.dump(st, f, ensure_ascii=False, indent=2)
            print('BUILD %-16s LOD%d tris=%-5d bnd=%-3d non=%-3d comp=%-2d '
                  'size=(%.3f,%.3f,%.3f) yellow=%.4f glb=%.3fMB fp=%s'
                  % (did, lod, st['tris'], st['boundary_edges'],
                     st['nonmanifold_edges'], st['components'],
                     st['size'][0], st['size'][1], st['size'][2],
                     st['signal']['yellow_area_ratio'], st['glb_mb'],
                     'PASS' if st['footprint_ok'] else 'FAIL'))
    print('BUILD_ALL_DONE')


if __name__ == '__main__':
    main()
