"""S29: build a single-variation glTF for pine_tree_01.

Poly Haven's pine_tree_01 glTF carries THREE pine variations (17.18M tris total:
NurbsPath.022/023/024 at node x = -6/1/8). S29 only needs one pine, so this
script writes a sibling glTF that references ONE mesh (and only the materials /
textures / images that mesh actually uses). The 904 MB .bin and every original
file stay untouched: accessors/bufferViews are shared by reference, so the new
glTF is a valid glTF pointing at the same buffer (relative URI unchanged).

Usage: python trim_pine_gltf.py <variation: a|b|c>
"""
import json
import os
import sys

SRC_DIR = r"G:\ResourceLibrary\env_highpoly\ph_hp_pine_tree_01"
GLTF = os.path.join(SRC_DIR, "pine_tree_01_4k.gltf")
OUT = os.path.join(SRC_DIR, "pine_tree_01_b_4k_s29.gltf")
COMPACT_BIN = os.path.join(SRC_DIR, "pine_tree_01_b_s29.bin")

# variation letter -> node index (nodes are ordered a, b, c in the source glTF)
VARIATION_NODE = {"a": 0, "b": 1, "c": 2}

COMPONENT_SIZE = {5120: 1, 5121: 1, 5122: 2, 5123: 2, 5125: 4, 5126: 4}
TYPE_SIZE = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT2": 4, "MAT3": 9, "MAT4": 16}


def bin_path_of(gltf):
    uri = gltf["buffers"][0]["uri"]
    return os.path.join(SRC_DIR, uri.replace("/", os.sep))


def used_accessors(gltf, mesh):
    used = set()
    for prim in mesh["primitives"]:
        if "indices" in prim:
            used.add(prim["indices"])
        for value in prim["attributes"].values():
            used.add(value)
    return used


def compact_buffer(out, gltf, bin_path):
    """Copy only the bufferViews the kept mesh needs into a fresh .bin.

    The original 904 MB .bin holds three trees; Interchange maps/reads the whole buffer
    on import and that is what blew the commit limit. Copying the used views verbatim
    (accessor.bufferOffset inside a view is unchanged) keeps the glTF fully valid.
    Only the accessors the kept mesh references survive, with remapped indices.
    """
    mesh = out["meshes"][0]
    used = sorted(used_accessors(gltf, mesh))
    accessor_map = {old: new for new, old in enumerate(used)}
    for prim in mesh["primitives"]:
        if "indices" in prim:
            prim["indices"] = accessor_map[prim["indices"]]
        prim["attributes"] = {name: accessor_map[index] for name, index in prim["attributes"].items()}

    views_needed = []
    for accessor_index in used:
        view_index = gltf["accessors"][accessor_index].get("bufferView")
        if view_index is not None and view_index not in views_needed:
            views_needed.append(view_index)
    view_map = {old: new for new, old in enumerate(views_needed)}

    with open(bin_path, "rb") as fh:
        source = fh.read()

    new_views = []
    chunks = []
    offset = 0
    for old_index in views_needed:
        view = dict(gltf["bufferViews"][old_index])
        start = view.get("byteOffset", 0)
        length = view["byteLength"]
        payload = source[start:start + length]
        if len(payload) != length:
            raise SystemExit("bufferView %d out of range" % old_index)
        padding = (-offset) % 4  # glTF accessor alignment
        if padding:
            chunks.append(b"\0" * padding)
            offset += padding
        view["byteOffset"] = offset
        new_views.append(view)
        chunks.append(payload)
        offset += length

    new_accessors = []
    for old_index in used:
        accessor = dict(gltf["accessors"][old_index])
        if "bufferView" in accessor:
            accessor["bufferView"] = view_map[accessor["bufferView"]]
        new_accessors.append(accessor)

    out["meshes"][0] = mesh
    out["accessors"] = new_accessors
    out["bufferViews"] = new_views
    return b"".join(chunks)


def verify(gltf_path):
    """Re-read the written glTF and check every accessor stays inside the (new) buffer."""
    with open(gltf_path, "r", encoding="utf-8") as fh:
        g = json.load(fh)
    bin_path = os.path.join(os.path.dirname(gltf_path), g["buffers"][0]["uri"])
    size = os.path.getsize(bin_path)
    if size != g["buffers"][0]["byteLength"]:
        raise SystemExit("VERIFY FAIL: bin size %d != declared %d" % (size, g["buffers"][0]["byteLength"]))
    bad = 0
    checked = 0
    for index, accessor in enumerate(g["accessors"]):
        if "bufferView" not in accessor:
            continue
        view = g["bufferViews"][accessor["bufferView"]]
        comp = COMPONENT_SIZE[accessor["componentType"]]
        elem = comp * TYPE_SIZE[accessor["type"]]
        stride = view.get("byteStride", elem)
        end = view.get("byteOffset", 0) + accessor.get("byteOffset", 0) + stride * (accessor["count"] - 1) + elem
        checked += 1
        if end > size:
            bad += 1
            print("VERIFY FAIL accessor %d ends at %d > bin %d" % (index, end, size))
    tris = sum(g["accessors"][p["indices"]]["count"] // 3 for p in g["meshes"][0]["primitives"])
    print("verify           : %d accessors in range, %d bad, %d tris, bin %.1f MB"
          % (checked, bad, tris, size / 1048576.0))
    if bad:
        raise SystemExit("VERIFY FAILED")


def main():
    want = (sys.argv[1] if len(sys.argv) > 1 else "b").lower()
    compact = "--no-compact" not in sys.argv
    if want not in VARIATION_NODE:
        raise SystemExit("variation must be a|b|c")
    with open(GLTF, "r", encoding="utf-8") as fh:
        g = json.load(fh)

    node_index = VARIATION_NODE[want]
    node = g["nodes"][node_index]
    mesh_index = node["mesh"]
    mesh = g["meshes"][mesh_index]
    accs = g["accessors"]
    tris = sum(accs[p["indices"]]["count"] // 3 for p in mesh["primitives"])

    used_mats = sorted({p["material"] for p in mesh["primitives"] if "material" in p})
    mat_map = {old: new for new, old in enumerate(used_mats)}
    new_materials = []
    used_tex = set()
    for old in used_mats:
        m = json.loads(json.dumps(g["materials"][old]))
        pbr = m.get("pbrMetallicRoughness", {})
        if "baseColorTexture" in pbr:
            used_tex.add(pbr["baseColorTexture"]["index"])
        if "metallicRoughnessTexture" in pbr:
            used_tex.add(pbr["metallicRoughnessTexture"]["index"])
        if "normalTexture" in m:
            used_tex.add(m["normalTexture"]["index"])
        new_materials.append(m)

    tex_list = sorted(used_tex)
    tex_map = {old: new for new, old in enumerate(tex_list)}
    new_textures = []
    used_img = set()
    for old in tex_list:
        t = dict(g["textures"][old])
        used_img.add(t["source"])
        new_textures.append(t)

    img_list = sorted(used_img)
    img_map = {old: new for new, old in enumerate(img_list)}
    new_images = [dict(g["images"][old]) for old in img_list]

    # remap texture indices inside materials, then image indices inside textures
    for m in new_materials:
        pbr = m.get("pbrMetallicRoughness", {})
        if "baseColorTexture" in pbr:
            pbr["baseColorTexture"]["index"] = tex_map[pbr["baseColorTexture"]["index"]]
        if "metallicRoughnessTexture" in pbr:
            pbr["metallicRoughnessTexture"]["index"] = tex_map[pbr["metallicRoughnessTexture"]["index"]]
        if "normalTexture" in m:
            m["normalTexture"]["index"] = tex_map[m["normalTexture"]["index"]]
    for t in new_textures:
        t["source"] = img_map[t["source"]]

    new_mesh = json.loads(json.dumps(mesh))
    for p in new_mesh["primitives"]:
        if "material" in p:
            p["material"] = mat_map[p["material"]]

    out = {
        "asset": {"version": "2.0", "generator": "S29 trim_pine_gltf.py (single variation)"},
        "scene": 0,
        "scenes": [{"name": "pine_tree_01_" + want, "nodes": [0]}],
        "nodes": [{"name": "pine_tree_01_%s_LOD0" % want, "mesh": 0}],
        "meshes": [new_mesh],
        "materials": new_materials,
        "textures": new_textures,
        "images": new_images,
        "accessors": g["accessors"],
        "bufferViews": g["bufferViews"],
        "buffers": g["buffers"],
    }
    # preserve sampler definitions verbatim (indices are untouched by texture remap)
    if "samplers" in g:
        out["samplers"] = g["samplers"]
    if "extensionsUsed" in g:
        out["extensionsUsed"] = g["extensionsUsed"]

    compact_bytes = None
    if compact:
        compact_bytes = compact_buffer(out, g, bin_path_of(g))
        out["buffers"] = [{"uri": os.path.basename(COMPACT_BIN), "byteLength": len(compact_bytes)}]

    with open(OUT, "w", encoding="utf-8") as fh:
        json.dump(out, fh, indent=1)
    if compact_bytes is not None:
        with open(COMPACT_BIN, "wb") as fh:
            fh.write(compact_bytes)

    print("source mesh      : %s (mesh %d)" % (mesh["name"], mesh_index))
    print("variation node   : %s" % node.get("name"))
    print("triangles kept   : %d" % tris)
    print("primitives       : %d" % len(new_mesh["primitives"]))
    print("materials kept   : %d %s" % (len(new_materials), [m["name"] for m in new_materials]))
    print("textures/images  : %d / %d" % (len(new_textures), len(new_images)))
    print("images           : %s" % [i["uri"] for i in new_images])
    print("buffer           : %s (%d bytes declared)" % (out["buffers"][0]["uri"],
                                                        out["buffers"][0]["byteLength"]))
    if compact_bytes is not None:
        print("compact bin      : %s (%.1f MB, %.1fx smaller than the shared 904 MB .bin)"
              % (COMPACT_BIN, len(compact_bytes) / 1048576.0,
                 948849556.0 / max(1, len(compact_bytes))))
    print("wrote            : %s (%.1f KB)" % (OUT, os.path.getsize(OUT) / 1024.0))
    verify(OUT)


main()
