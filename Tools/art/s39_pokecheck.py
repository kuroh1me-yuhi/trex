# -*- coding: utf-8 -*-
"""S39j：独立穿模检查（奇偶穿越法，不依赖人体构建脚本自己的统计）。

对每件衣物抽样顶点，沿 +Z 打射线并逐次跳过命中点，统计穿越次数：
奇数 = 在人体内部（被包住）。同时对「内部」顶点记录它到人体表面的最近距离，
作为穿出深度。抽样步长用 --step 控制，默认 24。

用法：
    blender -b --factory-startup --python Tools/art/s39_pokecheck.py -- --step 24
"""

import bpy
import os
import sys
from mathutils import Vector
from mathutils.bvhtree import BVHTree

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
BODY = os.path.join(PARTS, "char_body_full.glb")
WEAR = os.path.join(PARTS, "char_full_parts.glb")
GARMENTS = ["clothes", "skirt", "socks", "boots", "glove"]
BODY_GROUPS = {"face", "hair", "legs", "arm_skin"}
RAY_DIR = Vector((0.0061, 0.0037, 1.0)).normalized()  # 非轴向，避免擦边镂空

ARGV = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def arg(k, d=""):
    if "--" + k in ARGV:
        i = ARGV.index("--" + k)
        if i + 1 < len(ARGV):
            return ARGV[i + 1]
    return d


def log(*a):
    print("DSH:", *a, flush=True)


def base_name(o):
    n = o.name
    for suf in (".001", ".002", ".003"):
        if n.endswith(suf):
            n = n[: -len(suf)]
    return n.replace("part_", "")


def crossings(bvh, p, d, limit=256):
    n = 0
    o = p.copy()
    for _ in range(limit):
        loc, nor, idx, dist = bvh.ray_cast(o, d)
        if loc is None:
            break
        n += 1
        o = loc + d * 0.0004
    return n


bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=BODY)
for o in bpy.context.scene.objects:
    if o.type == "MESH":
        o.name = "person_body"
body = bpy.data.objects["person_body"]

bpy.ops.import_scene.gltf(filepath=WEAR)
garments = {}
for o in list(bpy.context.scene.objects):
    if o.type != "MESH":
        continue
    if o.name == "person_body":
        continue
    n = base_name(o)
    if n in BODY_GROUPS:
        o.hide_render = True
        o.hide_viewport = True
        continue
    if n in GARMENTS:
        garments[n] = o

depsgraph = bpy.context.evaluated_depsgraph_get()
bvh = BVHTree.FromObject(body, depsgraph)
log("BODY", "tris", len(body.data.polygons))

step = int(arg("step", "24"))
for g in GARMENTS:
    o = garments.get(g)
    if not o:
        log("MISSING", g)
        continue
    me = o.data
    mw = o.matrix_world
    inside = 0
    tested = 0
    deepest = 0.0
    for i in range(0, len(me.vertices), step):
        p = mw @ me.vertices[i].co
        tested += 1
        if crossings(bvh, p, RAY_DIR) % 2 == 1:
            inside += 1
            loc, nor, idx, dist = bvh.find_nearest(p)
            if loc is not None:
                deepest = max(deepest, dist)
    ratio = (inside / float(tested) * 100.0) if tested else 0.0
    log(
        "POKE",
        "%-8s tested=%-6d inside=%-5d ratio=%.2f%% deepest=%.1fmm"
        % (g, tested, inside, ratio, deepest * 1000.0),
    )
log("DONE")
