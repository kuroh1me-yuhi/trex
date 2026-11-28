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

def quick(ob):
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    bnd = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    nm = sum(1 for e in bm.edges if len(e.link_faces) > 2)
    n = len(bm.faces)
    bm.free()
    return bnd, nm, n

objs = []
for i, p in enumerate(parts):
    objs.append(K._make_obj('p%03d' % i, p, coll, mats))

base = objs[0]
dg = bpy.context.evaluated_depsgraph_get()
for i in range(1, len(objs)):
    b = objs[i]
    md = base.modifiers.new('bool', 'BOOLEAN')
    md.operation = 'UNION'
    md.solver = 'EXACT'
    md.object = b
    bpy.context.view_layer.objects.active = base
    try:
        bpy.ops.object.modifier_apply(modifier=md.name)
    except Exception as e:
        print('APPLY_FAIL #%d %s' % (i, e))
        base.modifiers.remove(md)
        continue
    bnd, nm, nf = quick(base)
    flag = ' <<<' if (bnd or nm) else ''
    print('STEP %3d  faces=%5d bnd=%3d nonman=%3d%s' % (i, nf, bnd, nm, flag))
print('DIAG4 done')
