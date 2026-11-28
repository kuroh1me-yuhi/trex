# -*- coding: utf-8 -*-
"""Dump BodySkin-ish material graphs from person_body.blend (diagnostic)."""
import bpy
import os

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
bpy.ops.wm.open_mainfile(filepath=os.path.join(PARTS, "person_body.blend"))
for o in bpy.context.scene.objects:
    if o.type != "MESH":
        continue
    print("DSH OBJ", o.name, len(o.data.materials), "mats")
    for m in o.data.materials:
        if m is None:
            continue
        print("DSH MAT", m.name, "nodes", m.use_nodes)
        if not m.use_nodes:
            continue
        for nd in m.node_tree.nodes:
            inputs = ""
            if nd.type == "BSDF_PRINCIPLED":
                bc = nd.inputs.get("Base Color")
                inputs = " base=%s linked=%s" % (
                    tuple(round(x, 3) for x in bc.default_value), bc.is_linked)
            if nd.type == "MIX":
                a = nd.inputs.get("A")
                inputs = " A_linked=%s A=%s B=%s" % (
                    a.is_linked,
                    (a.links[0].from_node.type if a.is_linked else None),
                    tuple(round(x, 3) for x in nd.inputs["B"].default_value))
            print("DSH   NODE", nd.type, nd.name, inputs)
    cols = [c.name for c in o.data.color_attributes]
    print("DSH OBJ", o.name, "color_attrs", cols)
