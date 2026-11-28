import sys, os
sys.path.insert(0, r'E:\gameset\Tools\art\s42')
import bpy, bmesh
import kit as K
import build_proto as B

for ob in list(bpy.data.objects):
    bpy.data.objects.remove(ob, do_unlink=True)
for c in list(bpy.data.collections):
    bpy.data.collections.remove(c)
coll = bpy.data.collections.new('T')
bpy.context.scene.collection.children.link(coll)
mats = [K.make_mat('m%d' % i, i, 0) for i in range(3)]

parts = B.assembler_parts(0)
objs = [K._make_obj('p%03d' % i, p, coll, mats) for i, p in enumerate(parts)]

base = objs[0]
for i in range(1, 7):
    md = base.modifiers.new('bool', 'BOOLEAN')
    md.operation = 'UNION'
    md.solver = 'EXACT'
    md.object = objs[i]
    bpy.context.view_layer.objects.active = base
    bpy.ops.object.modifier_apply(modifier=md.name)
    if i < 6:
        continue
    bm = bmesh.new()
    bm.from_mesh(base.data)
    bnd = [e for e in bm.edges if len(e.link_faces) == 1]
    nm = [e for e in bm.edges if len(e.link_faces) > 2]
    print('AT STEP %d faces=%d bnd=%d nonman=%d' % (i, len(bm.faces), len(bnd), len(nm)))
    for e in bnd[:14]:
        m = (e.verts[0].co + e.verts[1].co) * 0.5
        print('   BND mid=(%.4f,%.4f,%.4f) len=%.5f' % (m.x, m.y, m.z, e.calc_length()))
    for e in nm[:6]:
        m = (e.verts[0].co + e.verts[1].co) * 0.5
        print('   NM  mid=(%.4f,%.4f,%.4f) faces=%d' % (m.x, m.y, m.z, len(e.link_faces)))
    bm.free()

print('--- part 6 bbox ---')
v = parts[6]['v']
xs = [p[0] for p in v]; ys = [p[1] for p in v]; zs = [p[2] for p in v]
print('part6 x[%.4f,%.4f] y[%.4f,%.4f] z[%.4f,%.4f] nv=%d nf=%d' %
      (min(xs), max(xs), min(ys), max(ys), min(zs), max(zs), len(v), len(parts[6]['f'])))
print('DIAG5 done')
