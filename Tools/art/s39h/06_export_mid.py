"""S39h step 6: export the middle version (arms down, no rig) to GLB.

Reads hifi_posed.blend, exports char_mid_arms_down.glb with textures embedded,
then re-imports it to record triangle/material/bounds facts for the self-check.
"""

import json
import os

import bpy
import numpy as np

WORK_BLEND = r"E:\gameset\Art\TripoAssets\S39\final\work\hifi_posed.blend"
OUT_GLB = r"E:\gameset\Art\TripoAssets\S39\final\char_mid_arms_down.glb"
OUT_JSON = r"E:\gameset\Art\TripoAssets\S39\final\work\mid_export_check.json"


def log(message):
    print("[S39H-06] " + message, flush=True)


TARGET_HEIGHT = 1.70


def normalize_height():
    """Scale so sole-to-crown height is TARGET_HEIGHT.

    Step 1 scaled by the raw Z extent, which includes the raised hand; the
    head crown sits lower, so the true figure height was 1.663 m.
    """
    obj = bpy.data.objects["CHAR_HiFi"]
    buf = np.empty(len(obj.data.vertices) * 3, dtype=np.float32)
    obj.data.vertices.foreach_get("co", buf)
    pts = buf.reshape(-1, 3)
    current = float(pts[:, 2].max() - pts[:, 2].min())
    factor = TARGET_HEIGHT / current
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    obj.scale = (factor, factor, factor)
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    log("height %.4f -> %.4f (factor %.5f)" % (current, TARGET_HEIGHT, factor))


def main():
    bpy.ops.wm.open_mainfile(filepath=WORK_BLEND)
    normalize_height()
    bpy.ops.export_scene.gltf(
        filepath=OUT_GLB,
        export_format="GLB",
        use_selection=False,
        export_yup=True,
        export_apply=False,
        export_image_format="AUTO",
    )
    log("exported %s (%d bytes)" % (OUT_GLB, os.path.getsize(OUT_GLB)))

    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=OUT_GLB)
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    tris = 0
    verts = 0
    lo = np.array([1e9, 1e9, 1e9])
    hi = np.array([-1e9, -1e9, -1e9])
    images = []
    for o in meshes:
        me = o.data
        me.calc_loop_triangles()
        tris += len(me.loop_triangles)
        verts += len(me.vertices)
        buf = np.empty(len(me.vertices) * 3, dtype=np.float32)
        me.vertices.foreach_get("co", buf)
        pts = buf.reshape(-1, 3).astype(np.float64)
        # glTF is Y-up; blender import converts back to Z-up, so Z is height here
        lo = np.minimum(lo, pts.min(axis=0))
        hi = np.maximum(hi, pts.max(axis=0))
        for slot in o.material_slots:
            m = slot.material
            if m and m.use_nodes:
                for node in m.node_tree.nodes:
                    if node.type == "TEX_IMAGE" and node.image is not None:
                        images.append({"name": node.image.name, "size": list(node.image.size)})
    result = {
        "glb": OUT_GLB,
        "glb_bytes": os.path.getsize(OUT_GLB),
        "mesh_objects": len(meshes),
        "vertices": verts,
        "triangles": tris,
        "bounds_lo_blender_zup": [round(float(v), 4) for v in lo],
        "bounds_hi_blender_zup": [round(float(v), 4) for v in hi],
        "height_m_z": round(float(hi[2] - lo[2]), 4),
        "textures": images,
        "armature_count": sum(1 for o in bpy.context.scene.objects if o.type == "ARMATURE"),
    }
    with open(OUT_JSON, "w", encoding="utf-8") as fh:
        json.dump(result, fh, ensure_ascii=False, indent=2)
    log("CHECK " + json.dumps(result, ensure_ascii=False))
    log("DONE")


main()
