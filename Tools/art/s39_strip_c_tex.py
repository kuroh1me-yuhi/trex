import bpy, json, os
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, "weld.blend"))
info = {"images": [], "nodes": []}
for img in bpy.data.images:
    info["images"].append({"name": img.name, "size": list(img.size), "channels": img.channels, "packed": bool(img.packed_file)})
    try:
        p = os.path.join(OUT, "tex_%s.png" % img.name.replace("/","_"))
        img.filepath_raw = p
        img.file_format = "PNG"
        img.save()
        info.setdefault("saved", []).append(p)
    except Exception as e:
        info.setdefault("save_err", []).append(str(e))
ob = bpy.data.objects["Char"]
for slot in ob.material_slots:
    m = slot.material
    if not m or not m.use_nodes: continue
    for n in m.node_tree.nodes:
        info["nodes"].append({"mat": m.name, "type": n.type, "name": n.name,
                              "image": getattr(getattr(n, "image", None), "name", None)})
print("DSHTEX " + json.dumps(info, ensure_ascii=False))
