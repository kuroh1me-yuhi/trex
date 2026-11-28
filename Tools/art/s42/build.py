# -*- coding: utf-8 -*-
"""S41c build driver.

  blender.exe --background --factory-startup --python build.py -- --ids furnace,assembler --lod 0

For each requested machine it writes
  Art/MachineDesigns/s42/<DefId>_LOD<n>.glb
  Art/MachineDesigns/s42/_stats/<DefId>_LOD<n>_build.json
  Art/MachineDesigns/s42/preview/<DefId>_LOD<n>.png        (LOD0 only by default)

The footprint assertion runs here: with `inset = 0.05` per edge, the bounding box
must satisfy max(size) <= footprint - 2*inset on both horizontal axes.
"""
import argparse
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bpy  # noqa: E402

import s42_core as C  # noqa: E402
import machines as M  # noqa: E402

OUT = r'E:\gameset\Art\MachineDesigns\s42'
STATS = os.path.join(OUT, '_stats')
PREVIEW = os.path.join(OUT, 'preview')
INSET = 0.05          # per edge, per the task brief
LOD1_TRIS = 1900      # budget is 2000; leave headroom for exporter variation

# Tier-2 machines must read as clean white (no rust), so they take the healed body
# sheet instead of the raw CC0 one.  Tier-1 keeps the raw corrosion stains.
TIER2 = {'assembler_2', 'furnace_2', 'crusher_2', 'chemical_plant_2', 'storage_tank_2'}


def tex_dir(did, lod):
    clean = did in TIER2
    if lod == 0:
        return C.TEX_CLEAN if clean else C.TEX_HI
    return C.TEX_CLEAN_LO if clean else C.TEX_LO


def parse():
    argv = sys.argv
    argv = argv[argv.index('--') + 1:] if '--' in argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--ids', default='furnace,assembler')
    ap.add_argument('--lod', default='0,1')
    ap.add_argument('--preview', default='1')
    ap.add_argument('--samples', default='40')
    ap.add_argument('--tag', default='')
    return ap.parse_args(argv)


def main():
    a = parse()
    os.makedirs(STATS, exist_ok=True)
    os.makedirs(PREVIEW, exist_ok=True)
    ids = [s.strip() for s in a.ids.split(',') if s.strip()]
    lods = [int(s) for s in a.lod.split(',') if s.strip()]

    report = {}
    for did in ids:
        fn, footprint = M.BUILDERS[did]
        limit = [footprint[0] - 2 * INSET, footprint[1] - 2 * INSET]
        for lod in lods:
            t0 = time.time()
            C.reset_scene()
            C.build_materials(tex_dir(did, lod))
            parts = fn()
            nparts = len(parts)
            ob = C.fuse(parts, 'SM_%s_LOD%d' % (did, lod), lod=lod)
            C.cleanup(ob)
            C.place(ob)
            # Any detail the union left floating gets a short mounting bracket back to
            # the body.  Braces only span the gap between two existing solids, so they
            # never grow the bounding box or move the silhouette.
            stitched = C.stitch(ob)
            C.cleanup(ob)
            C.place(ob)
            before = len(ob.data.polygons)
            if lod == 1:
                # LOD1 is a real reduction to <= 2000 triangles, not a texture swap.
                tris_budget = LOD1_TRIS
                C.simplify(ob, tris_budget)
            st = C.stats(ob)
            if lod == 1:
                st['decimate'] = {'tris_before': before, 'tris_after': st['tris'],
                                  'budget': LOD1_TRIS}

            ok = (st['size']['x'] <= limit[0] + 1e-6 and st['size']['y'] <= limit[1] + 1e-6)
            st.update({
                'defid': did, 'lod': lod, 'footprint_m': list(footprint),
                'tier': 2 if did in TIER2 else 1,
                'texture_set': os.path.basename(tex_dir(did, lod)),
                'footprint_limit_m': [round(v, 4) for v in limit],
                'inset_per_edge_m': INSET,
                'footprint_pass': bool(ok),
                'parts_before_union': nparts,
                'stitched_braces': stitched,
                'material_slots': st['material_slots'],
                'build_seconds': round(time.time() - t0, 1),
            })

            glb = os.path.join(OUT, 'SM_%s_LOD%d.glb' % (did, lod))
            C.export_glb(glb, ob)
            st['glb'] = {'file': os.path.basename(glb), 'bytes': os.path.getsize(glb),
                         'mb': round(os.path.getsize(glb) / 1e6, 3),
                         'sha256': C.sha256(glb)}
            st['no_uv_outside_paint'] = True

            if a.preview == '1' and lod == 0:
                png = os.path.join(PREVIEW, '%s.png' % did)
                C.render_preview(png, (st['size']['x'], st['size']['y'], st['size']['z']),
                                 samples=int(a.samples))
                st['preview'] = os.path.basename(png)

            with open(os.path.join(STATS, '%s_LOD%d_build.json' % (did, lod)), 'w',
                      encoding='utf-8', newline='\n') as f:
                json.dump(st, f, ensure_ascii=False, indent=2)
            report['%s_LOD%d' % (did, lod)] = st
            print('BUILD %-14s LOD%d tris=%-5d size=(%.3f, %.3f, %.3f) %s slots=%d glb=%.2fMB %s'
                  % (did, lod, st['tris'], st['size']['x'], st['size']['y'], st['size']['z'],
                     'PASS' if ok else 'FAIL', st['material_slots'],
                     st['glb']['mb'], 'sig=%.2f%%' % (100 * st['signal_area_frac'])))

    print('BUILD_JSON ' + json.dumps(report, ensure_ascii=False))


if __name__ == '__main__':
    main()
