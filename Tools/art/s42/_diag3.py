import sys, os, importlib
sys.path.insert(0, r'E:\gameset\Tools\art\s42')
import bpy
import kit as K
import build_proto as B

def stats_for(parts, label):
    for ob in list(bpy.data.objects):
        bpy.data.objects.remove(ob, do_unlink=True)
    for c in list(bpy.data.collections):
        bpy.data.collections.remove(c)
    coll = bpy.data.collections.new('T')
    bpy.context.scene.collection.children.link(coll)
    mats = [K.make_mat('m%d' % i, i, 0) for i in range(3)]
    try:
        ob = K.union_parts(parts, 't', coll, mats)
        K.clean_mesh(ob, 3)
        st = K.topo_stats(ob.data)
        print('SUBSET %-28s tris=%d bnd=%d nonman=%d comp=%d' %
              (label, st['tris'], st['boundary_edges'], st['nonmanifold_edges'], st['components']))
    except Exception as e:
        print('SUBSET %-28s FAILED %s' % (label, e))

allp = B.assembler_parts(0)
print('TOTAL_PARTS', len(allp))
stats_for(allp, 'ALL')

# leave-one-out on the tail (details most likely to be the culprit)
for i in range(len(allp) - 1, max(len(allp) - 40, -1), -1):
    sub = allp[:i] + allp[i + 1:]
    stats_for(sub, 'minus #%d' % i)
print('DIAG3 done')
