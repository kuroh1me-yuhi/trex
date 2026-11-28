import zipfile, sys, os
import xml.etree.ElementTree as ET
import numpy as np

src = sys.argv[1]
dst = sys.argv[2]
NS = '{http://schemas.microsoft.com/3dmanufacturing/core/2015/02}'

verts = []
tris = []
with zipfile.ZipFile(src) as z:
    with z.open('3D/3dmodel.model') as f:
        for ev, el in ET.iterparse(f, events=('end',)):
            tag = el.tag
            if tag == NS + 'vertex':
                verts.append((float(el.get('x')), float(el.get('y')), float(el.get('z'))))
                el.clear()
            elif tag == NS + 'triangle':
                tris.append((int(el.get('v1')), int(el.get('v2')), int(el.get('v3'))))
                el.clear()

v = np.array(verts, dtype=np.float64)
t = np.array(tris, dtype=np.int64)
print('verts', v.shape, 'tris', t.shape)
print('bounds min', v.min(axis=0), 'max', v.max(axis=0))

with open(dst, 'w', encoding='ascii') as o:
    o.write('# extracted from %s\n' % os.path.basename(src))
    for p in v:
        o.write('v %.5f %.5f %.5f\n' % (p[0], p[1], p[2]))
    for f in t:
        o.write('f %d %d %d\n' % (f[0] + 1, f[1] + 1, f[2] + 1))
print('wrote', dst, os.path.getsize(dst))
