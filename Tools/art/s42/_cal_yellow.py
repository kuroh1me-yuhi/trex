"""Sweep band/tab parameters for one machine and report the yellow ratio.

Building and eyeballing one value per run is a waste of cycles: the ratio is a
smooth function of (band dz, band grow, tab widths), so sample the grid and pick
the candidate nearest the 4% aim.  No render, no export -- topology only.
"""
import sys, os, json, argparse, importlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy
import kit, kitgen, specs
importlib.reload(kitgen)
importlib.reload(specs)


def ratio_for(spec, lod=0):
    parts = kitgen.gen(spec, lod)
    zones = kitgen.yellow_zones(spec)
    coll = bpy.data.collections.new('cal')
    bpy.context.scene.collection.children.link(coll)
    mats = [kit.make_mat('cal_%d' % s, s, lod) for s in (kit.W, kit.D, kit.M)]
    ob = kit.union_parts(parts, 'cal', coll, mats)
    kit.clean_mesh(ob, 3)
    st = kit.apply_signal(ob, zones)
    r = st['yellow_area_ratio']
    bpy.data.objects.remove(ob, do_unlink=True)
    bpy.data.collections.remove(coll)
    return r


def main():
    argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument('--id', required=True)
    ap.add_argument('--aim', type=float, default=0.040)
    a = ap.parse_args(argv)

    fn, fp, tl = specs.SPECS[a.id]
    base = fn()
    print('CAL %s baseline yellow=%.4f' % (a.id, ratio_for(base)))

    # sweep band dz x grow, keeping everything else
    best = None
    for dz in (0.030, 0.045, 0.060, 0.080, 0.100, 0.130):
        for grow in (0.006, 0.012, 0.020, 0.030):
            s = dict(base)
            b = list(base.get('bands') or [])
            if not b:
                continue
            s['bands'] = [(b[0][0], dz, grow, b[0][3])] + b[1:]
            try:
                r = ratio_for(s)
            except Exception as e:
                continue
            d = abs(r - a.aim)
            tag = ' <<<' if d < 0.004 else ''
            print('CAL dz=%.3f grow=%.3f -> %.4f%s' % (dz, grow, r, tag))
            if best is None or d < best[0]:
                best = (d, r, dz, grow)
    if best:
        print('CAL BEST %s dz=%.3f grow=%.3f ratio=%.4f' % (a.id, best[2], best[3], best[1]))


if __name__ == '__main__':
    main()
