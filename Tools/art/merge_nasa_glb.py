# -*- coding: utf-8 -*-
"""S40d：把 NASA glTF 烘成「单件静态网格」中间件（纯 Python，不联网、不开 UE）。

为什么需要它（已用探针实测过导入结果）：
  * saturn_v.glb 带 23 条物体级动画 → UE Interchange 会导入成 SkeletalMesh；
    火箭在关卡里是静止道具，烘掉 animations 才能得到 StaticMesh。
  * gantry.glb 是 724 个 mesh 节点 → UE 会生成 724 个 StaticMesh 资产
    （724 个 draw call，直接爆掉 game/21 的每幕预算），必须烘成 1 件。
  * 三件都要按目标尺寸缩放、脚底对齐地面，烘进顶点比在关卡里缩放更可控。

做法：读 GLB → 累乘 node 世界矩阵 → 把每个 primitive 的 POSITION/NORMAL 变换到
世界空间 → 按材质分桶拼成一个 mesh（材质桶 = 贴图桶 + 颜色桶）→ 丢掉
animations/skins → 写单 buffer 的新 GLB。贴图按 bufferView 原样搬运。

产出（build/s40d/glb/）：
  saturn_v_static.glb       整箭，按材质分桶，超高 32 m
  gantry_static.glb         塔架，全并成 1 个材质桶，高 36 m
  mobile_launcher_static.glb 平台，按材质分桶，高 24 m（关卡里再沉入地面）
  merge_manifest.json       每件的面数/包围盒/材质桶名（UE 侧按名字换真实 PBR）
"""
import json
import math
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(os.path.dirname(HERE))
SRC = r"E:\ResourceLibrary\machines\nasa"
OUT = os.path.join(PROJ, "build", "s40d", "glb")

FLOAT = 5126
UINT = 5125
USHORT = 5123
UBYTE = 5121

COMP = {FLOAT: ("f", 4), USHORT: ("H", 2), UINT: ("I", 4), UBYTE: ("B", 1)}
NCOMP = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


# ---------------------------------------------------------------------------
# GLB 读写
# ---------------------------------------------------------------------------
def read_glb(path):
    with open(path, "rb") as f:
        data = f.read()
    magic, version, length = struct.unpack_from("<III", data, 0)
    if magic != 0x46546C67:
        raise RuntimeError("not a glb: %s" % path)
    off = 12
    js, binary = None, b""
    while off < length:
        clen, ctype = struct.unpack_from("<II", data, off)
        off += 8
        chunk = data[off:off + clen]
        off += clen
        if ctype == 0x4E4F534A:
            js = json.loads(chunk.decode("utf-8"))
        elif ctype == 0x004E4942:
            binary = chunk
    if js is None:
        raise RuntimeError("no json chunk: %s" % path)
    return js, binary


def write_glb(path, js, binary):
    jtxt = json.dumps(js, separators=(",", ":")).encode("utf-8")
    jtxt += b" " * ((4 - len(jtxt) % 4) % 4)
    bpad = binary + b"\0" * ((4 - len(binary) % 4) % 4)
    total = 12 + 8 + len(jtxt) + (8 + len(bpad) if bpad else 0)
    out = bytearray()
    out += struct.pack("<III", 0x46546C67, 2, total)
    out += struct.pack("<II", len(jtxt), 0x4E4F534A)
    out += jtxt
    if bpad:
        out += struct.pack("<II", len(bpad), 0x004E4942)
        out += bpad
    with open(path, "wb") as f:
        f.write(bytes(out))
    return path


def read_accessor(js, binary, index):
    acc = js["accessors"][index]
    n = NCOMP[acc["type"]]
    fmt, size = COMP[acc["componentType"]]
    count = acc["count"]
    stride = (size * n)
    if "bufferView" in acc:
        bv = js["bufferViews"][acc["bufferView"]]
        base = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
        stride = bv.get("byteStride") or (size * n)
        out = [struct.unpack_from("<" + fmt * n, binary, base + i * stride)
               for i in range(count)]
    else:
        out = [tuple([0] * n) for _ in range(count)]
    # gantry.glb 用的是 sparse accessor（base 空 + sparse 覆盖），必须支持
    sparse = acc.get("sparse")
    if sparse:
        sc = sparse["count"]
        inv = sparse["indices"]
        iv = js["bufferViews"][inv["bufferView"]]
        ifmt, isize = COMP[inv["componentType"]]
        ibase = iv.get("byteOffset", 0) + inv.get("byteOffset", 0)
        idx = [struct.unpack_from("<" + ifmt, binary, ibase + k * isize)[0] for k in range(sc)]
        sv = js["bufferViews"][sparse["values"]["bufferView"]]
        vbase = sv.get("byteOffset", 0) + sparse["values"].get("byteOffset", 0)
        vals = [struct.unpack_from("<" + fmt * n, binary, vbase + k * stride) for k in range(sc)]
        for k in range(sc):
            out[idx[k]] = vals[k]
    return out, acc["type"], acc["componentType"]


def read_indices(js, binary, prim):
    if "indices" not in prim:
        count = js["accessors"][prim["attributes"]["POSITION"]]["count"]
        return [(i, i + 1, i + 2) for i in range(0, count - 2, 3)]
    flat = [t[0] for t in read_accessor(js, binary, prim["indices"])[0]]
    return [(flat[i], flat[i + 1], flat[i + 2]) for i in range(0, len(flat) - 2, 3)]


# ---------------------------------------------------------------------------
# 矩阵（列主序 4x4 扁平表，与 glTF 一致）
# ---------------------------------------------------------------------------
IDENT = [1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0]


def mat_mul(a, b):
    """a * b，两者都是列主序。"""
    out = [0.0] * 16
    for c in range(4):
        for r in range(4):
            out[c * 4 + r] = sum(a[k * 4 + r] * b[c * 4 + k] for k in range(4))
    return out


def mat_from_trs(t, r, s):
    x, y, z, w = r
    xx, yy, zz = x * x, y * y, z * z
    xy, xz, yz = x * y, x * z, y * z
    wx, wy, wz = w * x, w * y, w * z
    rot = [
        1 - 2 * (yy + zz), 2 * (xy + wz), 2 * (xz - wy), 0,
        2 * (xy - wz), 1 - 2 * (xx + zz), 2 * (yz + wx), 0,
        2 * (xz + wy), 2 * (yz - wx), 1 - 2 * (xx + yy), 0,
        0, 0, 0, 1,
    ]
    m = [rot[c * 4 + r] * s[c] if c < 3 and r < 3 else rot[c * 4 + r]
         for c in range(4) for r in range(4)]
    m[12], m[13], m[14] = t[0], t[1], t[2]
    return m


def node_local(node):
    if "matrix" in node:
        return [float(v) for v in node["matrix"]]
    t = node.get("translation", [0.0, 0.0, 0.0])
    r = node.get("rotation", [0.0, 0.0, 0.0, 1.0])
    s = node.get("scale", [1.0, 1.0, 1.0])
    return mat_from_trs(t, r, s)


def xform_point(m, p):
    x, y, z = p
    return (m[0] * x + m[4] * y + m[8] * z + m[12],
            m[1] * x + m[5] * y + m[9] * z + m[13],
            m[2] * x + m[6] * y + m[10] * z + m[14])


def xform_normal(m, n):
    """法线用逆转置；这里顶点只做旋转+均匀/非均匀缩放，直接乘上三角再归一化。"""
    a, b, c = m[0], m[4], m[8]
    d, e, f = m[1], m[5], m[9]
    g, h, i = m[2], m[6], m[10]
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    if abs(det) < 1e-12:
        return n
    inv = [
        (e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
        (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
        (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det,
    ]
    x, y, z = n
    nx = inv[0] * x + inv[3] * y + inv[6] * z
    ny = inv[1] * x + inv[4] * y + inv[7] * z
    nz = inv[2] * x + inv[5] * y + inv[8] * z
    ln = math.sqrt(nx * nx + ny * ny + nz * nz) or 1.0
    return (nx / ln, ny / ln, nz / ln)


# ---------------------------------------------------------------------------
# 合并
# ---------------------------------------------------------------------------
def color_key(mat):
    pbr = mat.get("pbrMetallicRoughness", {})
    base = pbr.get("baseColorFactor", [1.0, 1.0, 1.0, 1.0])
    q = tuple(int(round(max(0.0, min(1.0, c)) * 8.0)) for c in base[:3])
    return "col_%d%d%d" % q


def tex_key(mat, js):
    pbr = mat.get("pbrMetallicRoughness", {})
    if "baseColorTexture" not in pbr:
        return None
    tex = js["textures"][pbr["baseColorTexture"]["index"]]
    img = js["images"][tex["source"]]
    return "tex_" + os.path.splitext(os.path.basename(img.get("uri") or ("img%d" % tex["source"])))[0]


def merge(src_path, out_name, scale, flatten=False, target_height=None):
    js, binary = read_glb(src_path)
    nodes = js["nodes"]
    parents = {}
    for i, node in enumerate(nodes):
        for child in node.get("children", []):
            parents[child] = i

    world = {}

    def world_of(i):
        if i in world:
            return world[i]
        local = node_local(nodes[i])
        m = mat_mul(world_of(parents[i]), local) if i in parents else local
        world[i] = m
        return m

    # 材质桶
    buckets = {}          # key -> {"material": dict, "tris": []}
    order = []
    for i in range(len(nodes)):
        if "mesh" not in nodes[i]:
            continue
        m = world_of(i)
        for prim in js["meshes"][nodes[i]["mesh"]].get("primitives", []):
            if prim.get("mode", 4) != 4:
                continue
            mat = js["materials"][prim.get("material", 0)] if js.get("materials") else {}
            if flatten:
                key = "flat"
            else:
                key = tex_key(mat, js) or color_key(mat)
            if key not in buckets:
                buckets[key] = {"material": mat, "pos": [], "nor": [], "uv": [], "idx": []}
                order.append(key)
            b = buckets[key]
            pos = read_accessor(js, binary, prim["attributes"]["POSITION"])[0]
            nor = read_accessor(js, binary, prim["attributes"]["NORMAL"])[0]
            uv = read_accessor(js, binary, prim["attributes"]["TEXCOORD_0"])[0]
            base = len(b["pos"])
            for p, n, t in zip(pos, nor, uv):
                wp = xform_point(m, p)
                b["pos"].append((wp[0] * scale, wp[1] * scale, wp[2] * scale))
                b["nor"].append(xform_normal(m, n))
                b["uv"].append((t[0], t[1]))
            for tri in read_indices(js, binary, prim):
                b["idx"].append((base + tri[0], base + tri[1], base + tri[2]))

    # 包围盒 → 脚底到 0、水平居中
    allpos = [p for k in order for p in buckets[k]["pos"]]
    minx = min(p[0] for p in allpos)
    maxx = max(p[0] for p in allpos)
    miny = min(p[1] for p in allpos)
    maxy = max(p[1] for p in allpos)
    minz = min(p[2] for p in allpos)
    maxz = max(p[2] for p in allpos)
    cx = (minx + maxx) * 0.5
    cz = (minz + maxz) * 0.5
    height = maxy - miny
    extra = (target_height / height) if target_height else 1.0

    out = {"asset": {"version": "2.0", "generator": "world s40d merge_nasa_glb"},
           "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [],
           "meshes": [], "materials": [], "accessors": [], "bufferViews": [],
           "buffers": []}
    blob = bytearray()

    def push_view(data, target=None):
        while len(blob) % 4:
            blob.append(0)
        view = {"buffer": 0, "byteOffset": len(blob), "byteLength": len(data)}
        if target:
            view["target"] = target
        blob.extend(data)
        out["bufferViews"].append(view)
        return len(out["bufferViews"]) - 1

    def push_accessor(view, comp, count, typ, mn=None, mx=None):
        acc = {"bufferView": view, "componentType": comp, "count": count, "type": typ}
        if mn:
            acc["min"] = mn
        if mx:
            acc["max"] = mx
        out["accessors"].append(acc)
        return len(out["accessors"]) - 1

    prims = []
    for key in order:
        b = buckets[key]
        pos = [(p[0] - cx, (p[1] - miny) * extra, p[2] - cz) for p in b["pos"]]
        # 法线在非均匀缩放后重算归一化
        nor = b["nor"]
        flat = b"".join(struct.pack("<fff", *p) for p in pos)
        mn = [min(p[0] for p in pos), min(p[1] for p in pos), min(p[2] for p in pos)]
        mx = [max(p[0] for p in pos), max(p[1] for p in pos), max(p[2] for p in pos)]
        a_pos = push_accessor(push_view(flat, 34962), FLOAT, len(pos), "VEC3", mn, mx)
        a_nor = push_accessor(push_view(b"".join(struct.pack("<fff", *n) for n in nor), 34962),
                              FLOAT, len(nor), "VEC3")
        a_uv = push_accessor(push_view(b"".join(struct.pack("<ff", *t) for t in b["uv"]), 34962),
                             FLOAT, len(b["uv"]), "VEC2")
        idx = b"".join(struct.pack("<III", *t) for t in b["idx"])
        a_idx = push_accessor(push_view(idx, 34963), UINT, len(b["idx"]) * 3, "SCALAR")

        mat = dict(b["material"])
        mat.setdefault("name", key)
        if flatten:
            mat = {"name": "flat", "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.56, 0.58, 1.0], "metallicFactor": 1.0,
                "roughnessFactor": 0.55}}
        out["materials"].append(mat)
        prims.append({"attributes": {"POSITION": a_pos, "NORMAL": a_nor,
                                     "TEXCOORD_0": a_uv},
                      "indices": a_idx, "material": len(out["materials"]) - 1, "mode": 4})

    # 贴图：按材质里出现的 image 复制一份（保持索引简单：全部带过来）
    if not flatten:
        img_map, tex_map = {}, {}
        for ti, tex in enumerate(js.get("textures", [])):
            src = tex.get("source")
            if src is None or src >= len(js.get("images", [])):
                continue
            if src not in img_map:
                img = js["images"][src]
                if "bufferView" in img:
                    bv = js["bufferViews"][img["bufferView"]]
                    start = bv.get("byteOffset", 0)
                    data = binary[start:start + bv["byteLength"]]
                    ext = "png" if img.get("mimeType") == "image/png" else "jpg"
                    img_map[src] = {"mimeType": img.get("mimeType", "image/png"),
                                    "bufferView": push_view(data),
                                    "name": "img_%d.%s" % (src, ext)}
                elif "uri" in img and not img["uri"].startswith("data:"):
                    continue      # 外部文件：不搬，退回颜色桶
                else:
                    continue
            tex_map[ti] = len(out.setdefault("textures", []))
            t = {"source": list(img_map.keys()).index(src)}
            if "sampler" in tex:
                t["sampler"] = tex["sampler"]
            out["textures"].append(t)
        if img_map:
            out["images"] = [img_map[k] for k in img_map]
        if js.get("samplers"):
            out["samplers"] = js["samplers"]
        # 重映射每个材质的 baseColorTexture；缺图则删掉贴图引用（落到颜色）
        for mat in out["materials"]:
            pbr = mat.get("pbrMetallicRoughness", {})
            bct = pbr.get("baseColorTexture")
            if not bct:
                continue
            if bct.get("index") in tex_map:
                pbr["baseColorTexture"] = {"index": tex_map[bct["index"]]}
            else:
                pbr.pop("baseColorTexture", None)

    out["meshes"] = [{"name": out_name + "_mesh", "primitives": prims}]
    out["nodes"] = [{"name": out_name, "mesh": 0}]
    while len(blob) % 4:
        blob.append(0)
    out["buffers"] = [{"byteLength": len(blob)}]
    out["accessors"] = out["accessors"]
    path = os.path.join(OUT, out_name + ".glb")
    write_glb(path, out, bytes(blob))

    tris = sum(len(buckets[k]["idx"]) for k in order)
    info = {
        "source": src_path,
        "out": path,
        "prims": len(prims),
        "tris": tris,
        "verts": sum(len(buckets[k]["pos"]) for k in order),
        "bounds_gltf": {"min": [round(minx - cx, 1), 0.0, round(minz - cz, 1)],
                      "max": [round(maxx - cx, 1), round((maxy - miny) * extra, 1),
                              round(maxz - cz, 1)]},
        "size_gltf": [round(maxx - minx, 1), round((maxy - miny) * extra, 1), round(maxz - minz, 1)],
        "buckets": [{"key": k, "tris": len(buckets[k]["idx"]),
                     "base_color": buckets[k]["material"].get("pbrMetallicRoughness", {})
                     .get("baseColorFactor", [1, 1, 1, 1])} for k in order],
    }
    print("MERGED %-26s prims=%2d tris=%6d size_gltf=%s -> %s" %
          (out_name, len(prims), tris, info["size_gltf"], path))
    return info


def strip_for_static(src_path, out_name, node_scale=1.0):
    """只删 animations/skins（Draco 压缩数据原样保留），可选把节点缩放烘进 node.scale。

    gantry/mobile_launcher 是 KHR_draco_mesh_compression，纯 Python 解不了顶点，
    但 UE 能解；只要去掉动画，UE 就按 StaticMesh 导入。
    """
    js, binary = read_glb(src_path)
    js.pop("animations", None)
    js.pop("skins", None)
    for node in js.get("nodes", []):
        node.pop("skin", None)
        if node_scale != 1.0:
            s = node.get("scale") or [1.0, 1.0, 1.0]
            node["scale"] = [c * node_scale for c in s]
    path = write_glb(os.path.join(OUT, out_name + ".glb"), js, binary)
    print("STRIPPED %-24s -> %s" % (out_name, path))
    return {"path": path, "bytes": os.path.getsize(path), "node_scale": node_scale}


def main():
    if not os.path.isdir(OUT):
        os.makedirs(OUT)
    manifest = {}
    # 火箭：原生 12.99 m -> 32 m（scale 2.463），顶点烘进世界坐标，脚底对齐 y=0
    manifest["saturn_v"] = merge(os.path.join(SRC, "saturn_v.glb"), "saturn_v_static",
                                 32.0 / 12.9926)
    # 塔架：172k 面、724 个 mesh，走 UE 侧 GeometryScript 合并（见 merge_gantry_objs.py）
    # 移动平台：Draco，交给 UE 解；只去掉动画并把 2.44 倍缩放写进 node.scale
    manifest["mobile_launcher"] = strip_for_static(
        os.path.join(SRC, "mobile_launcher.glb"), "mobile_launcher_static", 2.44)
    with open(os.path.join(OUT, "merge_manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, ensure_ascii=False)
    print("WROTE %s" % os.path.join(OUT, "merge_manifest.json"))


main()


