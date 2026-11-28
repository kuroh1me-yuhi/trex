import sys
sys.path.insert(0, r'E:\gameset\Tools\art\s42')
import kitgen, specs
fn, fp, tl = specs.SPECS['crusher']
spec = fn()
parts = kitgen.gen(spec, 0)
for i, p in enumerate(parts):
    vs = p['v']
    xs = [v[0] for v in vs]; ys = [v[1] for v in vs]; zs = [v[2] for v in vs]
    print('P%02d m=%s  x[%.3f %.3f] y[%.3f %.3f] z[%.3f %.3f]' % (
        i, p['m'], min(xs), max(xs), min(ys), max(ys), min(zs), max(zs)))
