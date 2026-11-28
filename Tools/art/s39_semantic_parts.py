# S39j: 全精度人物语义分件（空间种子 + 连通岛硬分配）
# 只做分件导出：不剥离、不绑骨、不归一化姿势、不进 UE、不 cook。
#
# 用法:
#   blender.exe --background --factory-startup --python s39_semantic_parts.py -- --stage stats
#   blender.exe --background --factory-startup --python s39_semantic_parts.py -- --stage probe --top 48
#   blender.exe --background --factory-startup --python s39_semantic_parts.py -- --stage build
#   blender.exe --background --factory-startup --python s39_semantic_parts.py -- --stage render
#
# 输入: Art/TripoAssets/S39/deliver/char_v1_full.blend (已 1.70m / 脚底 z=0 / scale_k 1.732355)
# 输出: Art/TripoAssets/S39/parts/
import json
import math
import os
import sys

import bpy
import numpy as np
from mathutils import Vector

ARGV = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def arg(key, default=None):
    for i, a in enumerate(ARGV):
        if a == "--" + key and i + 1 < len(ARGV):
            return ARGV[i + 1]
    return default


BLEND = arg("blend", r"E:\gameset\Art\TripoAssets\S39\deliver\char_v1_full.blend")
OUT = arg("out", r"E:\gameset\Art\TripoAssets\S39\parts")
CACHE = os.path.join(OUT, "cache")
STAGE = arg("stage", "stats")
TOP = int(arg("top", "48"))
VIEW = arg("view", "front")
os.makedirs(OUT, exist_ok=True)
os.makedirs(CACHE, exist_ok=True)

EXPECT_TRIS = 1887310
EXPECT_VERTS = 988500


def log(*a):
    print("DSH:", *a, flush=True)


# ---------------------------------------------------------------- load
def load_scene():
    bpy.ops.wm.open_mainfile(filepath=BLEND)
    obs = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    assert len(obs) == 1, "expect exactly 1 mesh, got %d" % len(obs)
    ob = obs[0]
    me = ob.data
    bpy.context.view_layer.objects.active = ob
    bpy.context.view_layer.update()
    return ob, me


def vertex_islands(me):
    """并查集（同 s39_islands.py 口径：按边连通 -> 顶点岛）"""
    nv = len(me.vertices)
    ne = len(me.edges)
    ev = np.empty(ne * 2, dtype=np.int32)
    me.edges.foreach_get("vertices", ev)
    ev = ev.reshape(-1, 2)
    parent = np.arange(nv, dtype=np.int32)
    rank = np.zeros(nv, dtype=np.int8)

    def f(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a

    for a, b in ev.tolist():
        ra = f(a)
        rb = f(b)
        if ra != rb:
            if rank[ra] < rank[rb]:
                ra, rb = rb, ra
            parent[rb] = ra
            if rank[ra] == rank[rb]:
                rank[ra] += 1
    roots = np.array([f(i) for i in range(nv)], dtype=np.int32)
    uniq, vid = np.unique(roots, return_inverse=True)
    return vid.astype(np.int32), len(uniq)


def face_of_vertex(me, vid):
    nf = len(me.polygons)
    nl = len(me.loops)
    loop_v = np.empty(nl, dtype=np.int32)
    me.loops.foreach_get("vertex_index", loop_v)
    pstart = np.empty(nf, dtype=np.int32)
    me.polygons.foreach_get("loop_start", pstart)
    return vid[loop_v[pstart]]


# ---------------------------------------------------------------- stats
def stats_stage():
    ob, me = load_scene()
    nv, nl, nf = len(me.vertices), len(me.loops), len(me.polygons)
    log("MESH", json.dumps({"verts": nv, "loops": nl, "polys": nf,
                            "uv_layers": [u.name for u in me.uv_layers],
                            "color_attrs": [c.name for c in me.color_attributes],
                            "materials": [m.name if m else None for m in me.materials],
                            "obj": ob.name}))
    co = np.empty(nv * 3, dtype=np.float32)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3).astype(np.float64)
    log("BOUNDS", json.dumps({"lo": np.round(co.min(axis=0), 4).tolist(),
                              "hi": np.round(co.max(axis=0), 4).tolist()}))

    vid, nisl = vertex_islands(me)
    log("ISLANDS", nisl, "verts", nv)
    fisl = face_of_vertex(me, vid)

    fc = np.empty(nf * 3, dtype=np.float32)
    me.polygons.foreach_get("center", fc)
    fc = fc.reshape(-1, 3).astype(np.float64)
    fn = np.empty(nf * 3, dtype=np.float32)
    me.polygons.foreach_get("normal", fn)
    fn = fn.reshape(-1, 3).astype(np.float64)

    uv = None
    if len(me.uv_layers):
        uv = np.empty(nl * 2, dtype=np.float32)
        me.uv_layers[0].data.foreach_get("uv", uv)
        uv = uv.reshape(-1, 2).astype(np.float64)

    img = None
    for m in me.materials:
        if not m or not m.use_nodes:
            continue
        for n in m.node_tree.nodes:
            if n.type == "TEX_IMAGE" and n.image and "Color" in n.image.name:
                img = n.image
                break
        if img:
            break
    small = None
    if img is not None:
        try:
            cp = img.copy()
            cp.scale(128, 128)
            w, h = cp.size
            px = np.array(cp.pixels[:], dtype=np.float32).reshape(h, w, 4)
            small = px[::-1]
            bpy.data.images.remove(cp)
            log("TEX", img.name, w, h, tuple(img.size))
        except Exception as e:  # noqa: BLE001
            log("TEXFAIL", str(e))

    sizes = np.bincount(fisl, minlength=nisl)
    face_col = None
    if small is not None and uv is not None:
        pstart = np.empty(nf, dtype=np.int32)
        me.polygons.foreach_get("loop_start", pstart)
        uvc = uv[pstart]
        h, w = small.shape[:2]
        ix = np.clip((uvc[:, 0] % 1.0) * w, 0, w - 1).astype(np.int32)
        iy = np.clip((uvc[:, 1] % 1.0) * h, 0, h - 1).astype(np.int32)
        face_col = small[iy, ix, :3]

    rows = []
    for i in range(nisl):
        m = fisl == i
        c = fc[m].mean(axis=0)
        vs = co[vid == i]
        lo = vs.min(axis=0)
        hi = vs.max(axis=0)
        nrm = fn[m].mean(axis=0)
        ln = np.linalg.norm(nrm)
        if ln > 1e-9:
            nrm = nrm / ln
        d = {"isl": int(i), "faces": int(sizes[i]),
             "ctr": [round(float(v), 4) for v in c],
             "lo": [round(float(v), 4) for v in lo],
             "hi": [round(float(v), 4) for v in hi],
             "dim": [round(float(v), 4) for v in (hi - lo)],
             "nrm": [round(float(v), 3) for v in nrm]}
        if face_col is not None:
            cmean = face_col[m].mean(axis=0)
            d["rgb"] = [round(float(v), 3) for v in cmean]
            d["hex"] = "#%02X%02X%02X" % tuple(
                int(round(min(1.0, max(0.0, float(v))) * 255)) for v in cmean)
        rows.append(d)

    np.save(os.path.join(CACHE, "vid.npy"), vid)
    np.save(os.path.join(CACHE, "fisl.npy"), fisl)
    with open(os.path.join(OUT, "islands_full.json"), "w", encoding="utf-8") as f:
        json.dump({"verts": nv, "tris": nf, "islands": rows, "count": nisl}, f, ensure_ascii=False)

    rows.sort(key=lambda r: -r["faces"])
    log("TOP60")
    for r in rows[:60]:
        log("ISL %4d f=%7d ctr=(%.3f,%.3f,%.3f) dim=(%.3f,%.3f,%.3f) n=(%.2f,%.2f,%.2f) %s" % (
            r["isl"], r["faces"], *r["ctr"], *r["dim"], *r["nrm"], r.get("hex", "")))
    small_rows = [r for r in rows if r["faces"] < 200]
    log("SMALL200", len(small_rows), "faces", sum(r["faces"] for r in small_rows))
    log("STATS_DONE", json.dumps({"islands": nisl, "tris": nf, "verts": nv}))
    return rows, nisl, nf


# ---------------------------------------------------------------- probe sheet
DIGITS = {
    "0": ["111", "101", "101", "101", "111"],
    "1": ["010", "110", "010", "010", "111"],
    "2": ["111", "001", "111", "100", "111"],
    "3": ["111", "001", "111", "001", "111"],
    "4": ["101", "101", "111", "001", "001"],
    "5": ["111", "100", "111", "001", "111"],
    "6": ["111", "100", "111", "101", "111"],
    "7": ["111", "001", "001", "001", "001"],
    "8": ["111", "101", "111", "101", "111"],
    "9": ["111", "101", "111", "001", "111"],
}


def draw_number(px, x0, y0, text, scale, color):
    """px: (h,w,4) float array, top-down. 画像素块数字。"""
    h, w = px.shape[:2]
    cursor = x0
    for ch in text:
        pat = DIGITS.get(ch)
        if pat:
            for r, line in enumerate(pat):
                for c, bit in enumerate(line):
                    if bit != "1":
                        continue
                    ys = y0 + r * scale
                    xs = cursor + c * scale
                    ys = max(0, min(h - 1, ys))
                    xs = max(0, min(w - 1, xs))
                    px[ys:min(h, ys + scale), xs:min(w, xs + scale), :3] = color
        cursor += 4 * scale


def setup_workbench(res_x, res_y):
    sc = bpy.context.scene
    sc.render.engine = "BLENDER_WORKBENCH"
    sc.render.resolution_x = res_x
    sc.render.resolution_y = res_y
    sc.render.resolution_percentage = 100
    sc.render.film_transparent = False
    sc.render.image_settings.file_format = "PNG"
    sh = sc.display.shading
    sh.light = "STUDIO"
    sh.studio_light = "Default"
    sh.color_type = "VERTEX"
    sh.show_shadows = False
    sh.show_object_outline = False
    sh.show_cavity = False
    if sc.world is None:
        sc.world = bpy.data.worlds.new("W")
    sc.world.use_nodes = True
    sc.world.node_tree.nodes["Background"].inputs[0].default_value = (0.10, 0.10, 0.11, 1)
    cam_data = bpy.data.cameras.new("C")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 1.95
    cam = bpy.data.objects.new("C", cam_data)
    sc.collection.objects.link(cam)
    sc.camera = cam
    return sc, cam


# 模型朝向: 角色面朝 +X（已在 probe 中确认：相机 -Y 处看到的是右侧廓）。
# 因此 left = +Y（角色左手侧），back = -X。
CAM_POS = {
    "front": (4.0, 0.0, 0.88),    # 正对角色脸部
    "back": (-4.0, 0.0, 0.88),
    "left": (0.0, 4.0, 0.88),     # 角色左侧（马尾/背包侧）
    "right": (0.0, -4.0, 0.88),   # 角色右侧
    "q34": (2.828, 2.828, 1.55),  # 前+左 3/4（俯视一点）
    "q34r": (2.828, -2.828, 1.55),  # 前+右 3/4
}


def place_cam(cam, view):
    loc = Vector(CAM_POS[view])
    cam.location = loc
    cam.rotation_euler = (Vector((0, 0, 0.88)) - loc).to_track_quat("-Z", "Y").to_euler()


def probe_stage():
    ob, me = load_scene()
    vid = np.load(os.path.join(CACHE, "vid.npy"))
    meta = json.load(open(os.path.join(OUT, "islands_full.json"), encoding="utf-8"))
    rows = sorted(meta["islands"], key=lambda r: -r["faces"])[:TOP]
    ids = [r["isl"] for r in rows]
    nv = len(me.vertices)
    views = [v.strip() for v in arg("views", "front,left,back").split(",")]

    col = me.color_attributes.new(name="grp", type="FLOAT_COLOR", domain="POINT")
    me.color_attributes.active_color = col
    base = np.tile(np.array([0.58, 0.60, 0.63, 1.0], dtype=np.float32), (nv, 1))
    RED = np.array([0.95, 0.10, 0.08, 1.0], dtype=np.float32)

    TW, TH = 340, 440
    COLS = 6
    ROWS = int(math.ceil(len(ids) / COLS))
    sc, cam = setup_workbench(TW, TH)
    tmp = os.path.join(CACHE, "tile.png")

    for view in views:
        place_cam(cam, view)
        sheet = np.zeros((ROWS * TH, COLS * TW, 4), dtype=np.float32)
        sheet[:, :, 3] = 1.0
        for k, isl in enumerate(ids):
            rgba = base.copy()
            rgba[vid == isl] = RED
            col.data.foreach_set("color", rgba.reshape(-1))
            sc.render.filepath = tmp
            bpy.ops.render.render(write_still=True)
            img = bpy.data.images.load(tmp, check_existing=False)
            arr = np.array(img.pixels[:], dtype=np.float32).reshape(TH, TW, 4)[::-1]
            bpy.data.images.remove(img)
            r, c = divmod(k, COLS)
            tile = arr.copy()
            draw_number(tile, 8, 8, str(isl), 4, (1.0, 1.0, 1.0))
            sheet[r * TH:(r + 1) * TH, c * TW:(c + 1) * TW] = tile
        out_img = bpy.data.images.new("sheet_" + view, COLS * TW, ROWS * TH, alpha=False)
        out_img.pixels = sheet[::-1].reshape(-1).tolist()
        out_img.filepath_raw = os.path.join(OUT, "probe_%s.png" % view)
        out_img.file_format = "PNG"
        out_img.save()
        log("SHEET", view, out_img.filepath_raw, COLS, ROWS)
    log("IDS", json.dumps(ids))


def render_rgba(sc, path, w, h):
    sc.render.resolution_x = w
    sc.render.resolution_y = h
    sc.render.resolution_percentage = 100
    sc.render.image_settings.file_format = "PNG"
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(path, check_existing=False)
    arr = np.array(img.pixels[:], dtype=np.float32).reshape(img.size[1], img.size[0], 4)[::-1]
    bpy.data.images.remove(img)
    return arr


def probe2_stage():
    """幽灵体 + 孤岛高亮：把除目标岛外的所有面压成暗灰，目标岛亮红。
    因为 film_transparent，可把两遍渲染按 alpha 合成，被遮挡的岛也不会消失。"""
    ob, me = load_scene()
    vid = np.load(os.path.join(CACHE, "vid.npy"))
    meta = json.load(open(os.path.join(OUT, "islands_full.json"), encoding="utf-8"))
    rows = sorted(meta["islands"], key=lambda r: -r["faces"])[:TOP]
    ids = [r["isl"] for r in rows]
    nv = len(me.vertices)
    views = [v.strip() for v in arg("views", "front,left").split(",")]

    for c in list(me.color_attributes):
        me.color_attributes.remove(c)
    col = me.color_attributes.new(name="grp", type="FLOAT_COLOR", domain="POINT")
    me.color_attributes.active_color = col

    GHOST = np.array([0.30, 0.32, 0.36, 1.0], dtype=np.float32)
    RED = np.array([1.00, 0.12, 0.05, 1.0], dtype=np.float32)
    BG = np.array([0.09, 0.09, 0.10], dtype=np.float32)

    TW, TH = 340, 440
    COLS = 6
    ROWS = int(math.ceil(len(ids) / COLS))
    sc, cam = setup_workbench(TW, TH)
    sc.render.film_transparent = True
    tmpa = os.path.join(CACHE, "pa.png")
    tmpb = os.path.join(CACHE, "pb.png")

    for view in views:
        place_cam(cam, view)
        sheet = np.zeros((ROWS * TH, COLS * TW, 3), dtype=np.float32)
        sheet[:] = BG
        for k, isl in enumerate(ids):
            ghost = np.tile(GHOST, (nv, 1))
            col.data.foreach_set("color", ghost.reshape(-1))
            ga = render_rgba(sc, tmpa, TW, TH)
            hot = ghost.copy()
            hot[vid == isl] = RED
            col.data.foreach_set("color", hot.reshape(-1))
            ha = render_rgba(sc, tmpb, TW, TH)

            comp = ga[:, :, :3] * ga[:, :, 3:4] + BG * (1.0 - ga[:, :, 3:4])
            comp = ha[:, :, :3] * ha[:, :, 3:4] + comp * (1.0 - ha[:, :, 3:4])
            r, c = divmod(k, COLS)
            draw_number(comp, 8, 8, str(isl), 4, (1.0, 1.0, 1.0))
            sheet[r * TH:(r + 1) * TH, c * TW:(c + 1) * TW] = comp
        out_img = bpy.data.images.new("p2_" + view, COLS * TW, ROWS * TH, alpha=False)
        rgba = np.ones((ROWS * TH, COLS * TW, 4), dtype=np.float32)
        rgba[:, :, :3] = sheet
        out_img.pixels = rgba[::-1].reshape(-1).tolist()
        out_img.filepath_raw = os.path.join(OUT, "probe2_%s.png" % view)
        out_img.file_format = "PNG"
        out_img.save()
        log("SHEET2", view, out_img.filepath_raw, COLS, ROWS)


def iso_stage():
    """FLAT 着色隔离模式：目标岛亮色，其余压成接近背景的暗灰 -> 形状轮廓清晰可辨。
    可用 --ids 显式给出岛号列表（逗号分隔），否则用 --from/--to 按 faces 排序切片。"""
    ob, me = load_scene()
    vid = np.load(os.path.join(CACHE, "vid.npy"))
    meta = json.load(open(os.path.join(OUT, "islands_full.json"), encoding="utf-8"))
    allrows = sorted(meta["islands"], key=lambda r: -r["faces"])
    ids_arg = arg("ids")
    if ids_arg:
        ids = [int(s) for s in ids_arg.split(",")]
        tag = arg("tag", "ids")
    else:
        lo = int(arg("from", "0"))
        hi = int(arg("to", str(TOP)))
        ids = [r["isl"] for r in allrows[lo:hi]]
        tag = "%d_%d" % (lo, hi)
    nv = len(me.vertices)
    views = [v.strip() for v in arg("views", "front,left").split(",")]
    TW = int(arg("tw", "340"))
    TH = int(arg("th", "440"))
    COLS = int(arg("cols", "6"))

    for c in list(me.color_attributes):
        me.color_attributes.remove(c)
    col = me.color_attributes.new(name="grp", type="FLOAT_COLOR", domain="POINT")
    me.color_attributes.active_color = col

    GHOST = np.array([0.24, 0.25, 0.28, 1.0], dtype=np.float32)
    HOT = np.array([1.00, 0.09, 0.04, 1.0], dtype=np.float32)
    BG = np.array([0.085, 0.085, 0.095], dtype=np.float32)

    ROWS = int(math.ceil(len(ids) / COLS))
    sc, cam = setup_workbench(TW, TH)
    sc.display.shading.light = "FLAT"
    sc.render.film_transparent = False
    tmp = os.path.join(CACHE, "iso.png")

    for view in views:
        place_cam(cam, view)
        sheet = np.tile(BG, (ROWS * TH, COLS * TW, 1))
        rgba = np.tile(GHOST, (nv, 1))
        for k, isl in enumerate(ids):
            rgba[vid == isl] = HOT
            col.data.foreach_set("color", rgba.reshape(-1))
            arr = render_rgba(sc, tmp, TW, TH)[:, :, :3]
            rgba[vid == isl] = GHOST
            r, c = divmod(k, COLS)
            tile = arr.copy()
            draw_number(tile, 8, 8, str(isl), 4, (1.0, 0.88, 0.32))
            sheet[r * TH:(r + 1) * TH, c * TW:(c + 1) * TW] = tile
        out_img = bpy.data.images.new("iso_" + view, COLS * TW, ROWS * TH, alpha=False)
        out = np.ones((ROWS * TH, COLS * TW, 4), dtype=np.float32)
        out[:, :, :3] = sheet
        out_img.pixels = out[::-1].reshape(-1).tolist()
        out_img.filepath_raw = os.path.join(OUT, "iso_%s_%s.png" % (view, tag))
        out_img.file_format = "PNG"
        out_img.save()
        log("ISO", view, out_img.filepath_raw, COLS, ROWS, ids)


def solo_stage():
    """单体隔离 + 每岛自适应取景 + 贴图。把第 k 个岛单独复制出来（带 UV/材质），
    相机对准它并按包围盒缩放 ortho_scale。贴图能直接读出「白发/红飘带/黑皮/皮肤」。"""
    ob, me = load_scene()
    vid = np.load(os.path.join(CACHE, "vid.npy"))
    meta = json.load(open(os.path.join(OUT, "islands_full.json"), encoding="utf-8"))
    allrows = sorted(meta["islands"], key=lambda r: -r["faces"])
    ids_arg = arg("ids")
    if ids_arg:
        ids = [int(s) for s in ids_arg.split(",")]
        tag = arg("tag", "ids")
    else:
        lo = int(arg("from", "0"))
        hi = int(arg("to", str(TOP)))
        ids = [r["isl"] for r in allrows[lo:hi]]
        tag = "%d_%d" % (lo, hi)
    views = [v.strip() for v in arg("views", "q34").split(",")]
    TW = int(arg("tw", "320"))
    TH = int(arg("th", "410"))
    COLS = int(arg("cols", "6"))
    pad = float(arg("pad", "1.30"))

    nv, nl, nf = len(me.vertices), len(me.loops), len(me.polygons)
    co = np.empty(nv * 3, dtype=np.float32)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    loop_v = np.empty(nl, dtype=np.int32)
    me.loops.foreach_get("vertex_index", loop_v)
    pstart = np.empty(nf, dtype=np.int32)
    me.polygons.foreach_get("loop_start", pstart)
    plen = np.empty(nf, dtype=np.int32)
    me.polygons.foreach_get("loop_total", plen)
    fisl = vid[loop_v[pstart]]
    uv = np.empty(nl * 2, dtype=np.float32)
    has_uv = len(me.uv_layers) > 0
    if has_uv:
        me.uv_layers[0].data.foreach_get("uv", uv)
    uv = uv.reshape(-1, 2)
    mat = me.materials[0] if len(me.materials) else None

    ROWS = int(math.ceil(len(ids) / COLS))
    sc, cam = setup_workbench(TW, TH)
    sh = sc.display.shading
    sh.light = "STUDIO"
    sh.color_type = "TEXTURE"
    sh.show_shadows = False
    sh.show_cavity = False
    sc.render.film_transparent = False
    tmp = os.path.join(CACHE, "solo.png")
    BG = np.array([0.085, 0.085, 0.095], dtype=np.float32)
    ob.hide_render = True

    sheets = {v: np.tile(BG, (ROWS * TH, COLS * TW, 1)) for v in views}

    for k, isl in enumerate(ids):
        sel = fisl == isl
        fcount = int(sel.sum())
        if fcount == 0:
            continue
        nl_sel = int(plen[sel].sum())
        off = np.zeros(fcount + 1, dtype=np.int32)
        np.cumsum(plen[sel], out=off[1:])
        fidx = np.nonzero(sel)[0]
        keep_loops = np.concatenate([np.arange(pstart[f], pstart[f] + plen[f])
                                     for f in fidx]).astype(np.int32)
        used = np.zeros(nv, dtype=bool)
        used[loop_v[keep_loops]] = True
        remap = np.full(nv, -1, dtype=np.int32)
        newidx = np.nonzero(used)[0]
        remap[newidx] = np.arange(len(newidx), dtype=np.int32)

        vco = co[newidx]
        ctr = vco.mean(axis=0)
        ext = float(np.max(vco.max(axis=0) - vco.min(axis=0)))
        cam.data.ortho_scale = max(0.04, ext * pad)

        m = bpy.data.meshes.new("solo_%d" % isl)
        m.vertices.add(len(newidx))
        m.vertices.foreach_set("co", vco.reshape(-1))
        m.loops.add(nl_sel)
        m.loops.foreach_set("vertex_index", remap[loop_v[keep_loops]])
        m.polygons.add(fcount)
        m.polygons.foreach_set("loop_start", off[:-1])
        m.update()
        m.polygons.foreach_set("use_smooth", np.ones(fcount, dtype=np.int32))
        m.update()
        if has_uv:
            uvl = m.uv_layers.new(name=me.uv_layers[0].name)
            uvl.data.foreach_set("uv", uv[keep_loops].reshape(-1))
        if mat is not None:
            m.materials.append(mat)
        m.validate()
        o = bpy.data.objects.new("solo_%d" % isl, m)
        sc.collection.objects.link(o)

        for view in views:
            base = Vector(CAM_POS[view]) - Vector((0, 0, 0.88))
            base.normalize()
            cam.location = Vector(ctr) + base * 4.0
            cam.rotation_euler = (Vector(ctr) - cam.location).to_track_quat("-Z", "Y").to_euler()
            arr = render_rgba(sc, tmp, TW, TH)[:, :, :3]
            r, c = divmod(k, COLS)
            tile = arr.copy()
            draw_number(tile, 6, 6, str(isl), 3, (1.0, 0.88, 0.28))
            sheets[view][r * TH:(r + 1) * TH, c * TW:(c + 1) * TW] = tile
        bpy.data.objects.remove(o, do_unlink=True)
        bpy.data.meshes.remove(m)
        if k % 6 == 0:
            log("SOLO", k, isl, "faces", fcount, "ext", round(ext, 3))
    ob.hide_render = False

    for view in views:
        out_img = bpy.data.images.new("solo_" + view, COLS * TW, ROWS * TH, alpha=False)
        out = np.ones((ROWS * TH, COLS * TW, 4), dtype=np.float32)
        out[:, :, :3] = sheets[view]
        out_img.pixels = out[::-1].reshape(-1).tolist()
        out_img.filepath_raw = os.path.join(OUT, "solo_%s_%s.png" % (view, tag))
        out_img.file_format = "PNG"
        out_img.save()
        log("SOLOSHEET", view, out_img.filepath_raw, ids)


def views_stage():
    """带贴图的四视图（Workbench TEXTURE），可选把岛号投影标注在岛质心处。
    这是把「岛号」和「真实外观」对上号的工具。"""
    ob, me = load_scene()
    vid = np.load(os.path.join(CACHE, "vid.npy"))
    meta = json.load(open(os.path.join(OUT, "islands_full.json"), encoding="utf-8"))
    rows = meta["islands"]
    views = [v.strip() for v in arg("views", "front,left,back,right").split(",")]
    W = int(arg("w", "900"))
    H = int(arg("h", "1200"))
    minf = int(arg("minfaces", "0"))
    do_label = arg("labels", "1") == "1"
    tag = arg("tag", "tex")

    sc, cam = setup_workbench(W, H)
    sh = sc.display.shading
    sh.light = "STUDIO"
    sh.color_type = "TEXTURE" if arg("mode", "tex") == "tex" else "VERTEX"
    sh.show_shadows = False
    sh.show_cavity = False
    cam.data.ortho_scale = 1.95
    tmp = os.path.join(CACHE, "views.png")

    # 3D -> 屏幕
    from bpy_extras.object_utils import world_to_camera_view
    for view in views:
        place_cam(cam, view)
        bpy.context.view_layer.update()
        arr = render_rgba(sc, tmp, W, H)[:, :, :3]
        if do_label:
            for r in rows:
                if r["faces"] < minf:
                    continue
                co = Vector(r["ctr"])
                p = world_to_camera_view(bpy.context.scene, cam, co)
                if p.z <= 0:
                    continue
                px = int(p.x * W)
                py = int((1.0 - p.y) * H)
                if 0 <= px < W - 40 and 0 <= py < H - 20:
                    draw_number(arr, px, py, str(r["isl"]), 2, (1.0, 0.85, 0.2))
        out_img = bpy.data.images.new("v_" + view, W, H, alpha=False)
        out = np.ones((H, W, 4), dtype=np.float32)
        out[:, :, :3] = arr
        out_img.pixels = out[::-1].reshape(-1).tolist()
        out_img.filepath_raw = os.path.join(OUT, "view_%s_%s.png" % (tag, view))
        out_img.file_format = "PNG"
        out_img.save()
        log("VIEW", view, out_img.filepath_raw)


def axis_stage():
    """四方向对照图：同一姿势分别从 +X / -X / +Y / -Y 拍一次，拼成 2x2，
    用来一次性确定模型朝向（哪一面是脸）。"""
    ob, me = load_scene()
    W, H = 620, 840
    sc, cam = setup_workbench(W, H)
    sh = sc.display.shading
    sh.light = "STUDIO"
    sh.color_type = "TEXTURE"
    sh.show_shadows = False
    sh.show_cavity = False
    cam.data.ortho_scale = 1.85
    tmp = os.path.join(CACHE, "ax.png")
    dirs = [("+X", (4.0, 0.0, 0.88), (0, 0)), ("-X", (-4.0, 0.0, 0.88), (0, 1)),
            ("+Y", (0.0, 4.0, 0.88), (1, 0)), ("-Y", (0.0, -4.0, 0.88), (1, 1))]
    sheet = np.zeros((2 * H, 2 * W, 3), dtype=np.float32)
    for name, loc, (rr, cc) in dirs:
        cam.location = Vector(loc)
        cam.rotation_euler = (Vector((0, 0, 0.88)) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
        arr = render_rgba(sc, tmp, W, H)[:, :, :3]
        draw_number(arr, 10, 10, "", 3, (1, 1, 1))
        td = {"+": ["010", "111"], "-": ["000", "111"]}
        x0 = 10
        for ch in name:
            pat = td.get(ch, DIGITS.get(ch))
            if pat:
                for r, line in enumerate(pat):
                    for c, bit in enumerate(line):
                        if bit == "1":
                            arr[10 + r * 6:16 + r * 6, x0 + c * 6:x0 + 6 + c * 6, :3] = (1, 0.9, 0.2)
            x0 += 26
        sheet[rr * H:(rr + 1) * H, cc * W:(cc + 1) * W] = arr
    out_img = bpy.data.images.new("axis", 2 * W, 2 * H, alpha=False)
    out = np.ones((2 * H, 2 * W, 4), dtype=np.float32)
    out[:, :, :3] = sheet
    out_img.pixels = out[::-1].reshape(-1).tolist()
    out_img.filepath_raw = os.path.join(OUT, "axis_views.png")
    out_img.file_format = "PNG"
    out_img.save()
    log("AXIS", out_img.filepath_raw)


# ============================ 语义分件 build ============================
# 口径：模型 +X = 正面（脸），+Y = 角色左侧，-Y = 角色右侧，z=0 脚底，总高 1.70 m。
# 方法：锚岛（逐岛单独渲染目视确认语义）+ 质心最近锚 Voronoi 硬分配。
# 每个岛有且只有一个组；锚岛直接钉死；其余岛取最近锚质心的组。
# 贴图 hex 只写进 manifest 做标注，绝不参与判定（stats 里 hex 采样单 loop，本身不可靠）。

GROUP_ORDER = [
    "hair_top", "hair_bangs", "hair_ponytail",
    "head_face",
    "coat_body", "coat_sleeve_raised",
    "shirt_white", "ribbon", "strap",
    "glove_bracer", "arm_skin", "cloth_tatters",
    "case_black",
    "pouch_brown",
    "skirt", "legs_skin", "socks_red", "boots",
    "debris",
]

PALETTE = {
    "hair_top":          (0.93, 0.93, 0.96),
    "hair_bangs":        (0.72, 0.78, 0.86),
    "hair_ponytail":     (0.55, 0.62, 0.74),
    "head_face":         (0.96, 0.76, 0.68),
    "coat_body":         (0.62, 0.64, 0.60),
    "coat_sleeve_raised": (0.44, 0.48, 0.44),
    "shirt_white":       (0.97, 0.96, 0.88),
    "ribbon":            (0.92, 0.24, 0.26),
    "strap":             (0.66, 0.52, 0.30),
    "glove_bracer":      (0.16, 0.16, 0.19),
    "cloth_tatters":     (0.52, 0.56, 0.32),
    "case_black":        (0.09, 0.09, 0.12),
    "pouch_brown":       (0.55, 0.33, 0.18),
    "skirt":             (0.88, 0.86, 0.78),
    "legs_skin":         (0.90, 0.72, 0.62),
    "socks_red":         (0.80, 0.16, 0.20),
    "boots":             (0.20, 0.34, 0.28),
    "debris":            (1.00, 0.10, 0.90),
}

REASONS = {
    "hair_top": "头顶/额上发块与呆毛：逐岛渲染为灰白发束、含红发绳的圆顶（96/135/210/296）",
    "hair_bangs": "脸侧与额前碎发，位于面部 x>0.15 的前上区域",
    "hair_ponytail": "双马尾与垂落发束：极长、垂到膝/腰以下的浅色条带（391/539/519/520 等）",
    "head_face": "头部皮肤：176 单独渲染为清晰五官脸部；236/132 为同色皮肤块",
    "coat_body": "灰色大翻领外套躯干：上背/胸侧大片灰色壳（275/253/18/93）",
    "coat_sleeve_raised": "抬起扶头那侧的手臂袖筒（337 为头高处的黑色棱纹筒+手腕）",
    "shirt_white": "白色内衫/胸衣，胸口中央的浅色壳",
    "ribbon": "胸前金/青/红三条飘带与领结（249 渲染为黄+青+米三色）",
    "strap": "背带/腰带/织带：背侧 y 0.3~0.4 的窄条带（405/429/453）",
    "glove_bracer": "黑色护腕/手套/指部护甲（25 金属爪状、85 黑色棱纹块）",
    "cloth_tatters": "垂落布条束：位于角色右侧最外缘（y<-0.42）的橄榄绿长条布片，逐岛贴图渲染与单独原位渲染确认为一簇独立悬垂布",
    "case_black": "背部黑色硬质行李箱/枪箱：大块带横向加强筋的哑光黑板（335/420/317/202）",
    "pouch_brown": "腰间棕色皮质小包（255 渲染为大块棕色皮革+米色底）",
    "skirt": "白色短裙/外套下摆：z 0.5~0.85 的浅色壳片",
    "legs_skin": "裸露大腿与小腿皮肤（334/384 为粉色长筒状）",
    "socks_red": "红色罗纹长袜（360 渲染为红色罗纹筒）",
    "boots": "深灰绿短靴与鞋跟（326 渲染为清晰高跟鞋、183 带绿蝴蝶结）",
    "debris": "孤立小碎片：faces<200 且离最近锚 >0.22 m，单独成组并计数",
}

# v3 组（--labels Tools/art/s39_labels_v3.json 时使用）：头发整件、衣服整件、裙、腿、腰包、背箱、
# 配件（皮带/背带/饰物）、彩带、橄榄绿布束、护腕手套、靴、袜、脸。
PALETTE.update({
    "hair":        (0.90, 0.90, 0.94),
    "face":        (0.96, 0.76, 0.68),
    "clothes":     (0.60, 0.62, 0.60),
    "skirt":       (0.88, 0.86, 0.78),
    "legs":        (0.90, 0.72, 0.62),
    "pouch":       (0.55, 0.33, 0.18),
    "case":        (0.09, 0.09, 0.12),
    "strap":       (0.66, 0.52, 0.30),
    "ribbon":      (0.92, 0.24, 0.26),
    "cloth_tatters": (0.52, 0.56, 0.32),
    "glove":       (0.16, 0.16, 0.19),
    "arm_skin":    (0.86, 0.62, 0.54),
    "boots":       (0.20, 0.34, 0.28),
    "socks":       (0.80, 0.16, 0.20),
})
REASONS.update({
    "hair": "头发整件：白/灰白长发、双马尾、发髻与额前发（逐岛贴图渲染判定，含 96/391/539/275 等）",
    "face": "脸部皮肤（176、132）",
    "clothes": "衣服整件：灰色外套、白内衫、袖筒、衣摆与胸口片（逐岛判定）",
    "skirt": "裙摆：深色/浅色裙片与裙下摆（76/148/238/427 等）",
    "legs": "裸露腿部皮肤：粉色长筒状（334/384/318/279/82）",
    "pouch": "腰间棕色皮具：腰包、皮带扣区的棕色皮块（363/255/385/333 等）",
    "case": "背部黑色硬质箱板（335/420/317/202/407 等）",
    "strap": "皮带、背带、织带、饰扣（168/398/292/405/429 等）",
    "ribbon": "彩色飘带与结（249/84/141/216 等）",
    "cloth_tatters": "橄榄绿垂落布束（6/39/5/12/0/19/17 等）",
    "glove": "护腕与手套（337/25/85/72/368）",
    "arm_skin": "抬起的双臂裸露皮肤与腕部绑带（82/149/215/269，ctr z 1.11~1.66，v4 从 legs 移出）",
    "boots": "靴子（201/183/326/394/314 等）",
    "socks": "红色袜与袜口（360/203/243/304/409）",
})
# v5 起的分件三层：人物本体 / 穿戴部件 / 独立部件
CLASS = {
    "face": "body", "hair": "body", "legs": "body", "arm_skin": "body",
    "clothes": "outfit", "skirt": "outfit", "socks": "outfit", "boots": "outfit", "glove": "outfit",
    "case": "prop", "pouch": "prop", "strap": "prop", "ribbon": "prop", "cloth_tatters": "prop",
}
CLASS_REASON = {
    "body": "人物本体：皮肤与头发（去掉全部穿戴与道具后仍是完整人体）",
    "outfit": "穿戴部件：衣服/裙/袜/靴/手套，保持原位可整体套回人体",
    "prop": "独立部件：箱子/腰包/背带/飘带/布束，可单独拿开",
}
CLS_RANK = {"body": 0, "outfit": 1, "prop": 2}
SPLIT_ORDER = [
    "face", "hair", "legs", "arm_skin",
    "clothes", "skirt", "socks", "boots", "glove",
    "case", "pouch", "strap", "ribbon", "cloth_tatters",
]

# 锚岛：均已用 solo 贴图渲染逐张目视确认（见 parts/solo_q34_*.png）
ANCHORS = {
    # --- 头发：头顶 ---
    96: "hair_top", 135: "hair_top", 260: "hair_top", 296: "hair_top",
    210: "hair_top", 217: "hair_top", 261: "hair_top", 215: "hair_top",
    398: "hair_top", 385: "hair_top",
    # --- 头发：马尾 / 垂落长束 ---
    391: "hair_ponytail", 539: "hair_ponytail", 519: "hair_ponytail",
    374: "hair_ponytail", 520: "hair_ponytail", 525: "hair_ponytail",
    506: "hair_ponytail", 487: "hair_ponytail", 492: "hair_ponytail",
    503: "hair_ponytail", 534: "hair_ponytail", 502: "hair_ponytail",
    508: "hair_ponytail", 479: "hair_ponytail", 483: "hair_ponytail",
    459: "hair_ponytail", 366: "hair_ponytail",
    # --- 头发：额前碎发 ---
    84: "hair_bangs", 94: "hair_bangs", 110: "hair_bangs", 117: "hair_bangs",
    123: "hair_bangs", 125: "hair_bangs",
    # --- 头部皮肤 ---
    176: "head_face", 236: "head_face", 132: "head_face",
    # --- 外套躯干 ---
    18: "coat_body", 93: "coat_body", 275: "coat_body", 253: "coat_body",
    312: "coat_body", 329: "coat_body", 292: "coat_body", 349: "coat_body",
    401: "coat_body", 371: "coat_body", 355: "coat_body", 350: "coat_body",
    # --- 抬臂袖 ---
    337: "coat_sleeve_raised", 304: "coat_sleeve_raised",
    333: "coat_sleeve_raised", 168: "coat_sleeve_raised",
    # --- 垂落布条束（角色右侧最外缘，y<-0.42，与身体分离，见 subset_olive.png） ---
    6: "cloth_tatters", 39: "cloth_tatters", 5: "cloth_tatters",
    12: "cloth_tatters", 0: "cloth_tatters", 1: "cloth_tatters",
    3: "cloth_tatters", 8: "cloth_tatters", 10: "cloth_tatters",
    17: "cloth_tatters", 19: "cloth_tatters", 26: "cloth_tatters",
    34: "cloth_tatters",
    # --- 手套/护腕 ---
    25: "glove_bracer", 85: "glove_bracer", 72: "glove_bracer",
    # --- 外套躯干补充（垂布/袖外侧，避免被归到布条束） ---
    48: "coat_body", 52: "coat_body", 24: "coat_body",
    # --- 黑色硬箱 ---
    335: "case_black", 420: "case_black", 317: "case_black",
    202: "case_black", 83: "case_black", 356: "case_black",
    # --- 棕色小包 ---
    255: "pouch_brown", 330: "pouch_brown", 363: "pouch_brown",
    310: "pouch_brown", 377: "pouch_brown",
    # --- 飘带 / 领结 ---
    249: "ribbon", 97: "ribbon",
    # --- 背带 ---
    405: "strap", 429: "strap", 453: "strap", 428: "strap",
    426: "strap", 445: "strap", 461: "strap",
    # --- 白内衫 ---
    231: "shirt_white", 191: "shirt_white", 104: "shirt_white",
    # --- 裙摆 ---
    318: "skirt", 279: "skirt", 273: "skirt", 252: "skirt",
    238: "skirt", 148: "skirt", 81: "skirt", 131: "skirt",
    # --- 腿 ---
    334: "legs_skin", 384: "legs_skin", 358: "legs_skin",
    380: "legs_skin", 353: "legs_skin", 351: "legs_skin",
    # --- 红袜 ---
    360: "socks_red", 203: "socks_red",
    # --- 靴 ---
    326: "boots", 314: "boots", 322: "boots", 243: "boots",
    201: "boots", 183: "boots", 198: "boots", 211: "boots",
}


# 区域门（硬过滤）：最近锚所属组若与岛所在空间区间冲突，则退到次近的合规锚。
# 轴向：+X = 角色正面（脸朝 +X），+Y = 角色左侧，-Y = 角色右侧，z 向上、脚底 0、总高 1.70。
# 依据：axis_stage 四向对照 + solo 单体贴图渲染 + 219 岛坐标表。
def _gates():
    return {
        "hair_top":            lambda c: c[2] > 1.38,
        "hair_bangs":          lambda c: c[2] > 1.26 and c[0] > 0.02,
        "hair_ponytail":       lambda c: c[2] < 1.50 and c[0] < 0.22,
        "head_face":           lambda c: False,       # 仅锚岛（176/236/132）
        "coat_body":           lambda c: 0.80 < c[2] < 1.50 and abs(c[1]) < 0.34,
        "coat_sleeve_raised":  lambda c: c[2] > 1.24,
        "shirt_white":         lambda c: 0.88 < c[2] < 1.46 and c[0] > -0.16,
        "ribbon":              lambda c: 0.85 < c[2] < 1.52 and c[0] > -0.02,
        "strap":               lambda c: 0.68 < c[2] < 1.42,
        "glove_bracer":        lambda c: 0.62 < c[2] < 1.32 and c[1] < -0.40,
        "cloth_tatters":       lambda c: c[1] < -0.34 and 0.60 < c[2] < 1.16,
        "case_black":          lambda c: c[0] < 0.10 and c[2] > 0.55,
        "pouch_brown":         lambda c: 0.86 < c[2] < 1.24 and abs(c[1]) < 0.32 and c[0] > -0.14,
        "skirt":               lambda c: 0.32 < c[2] < 0.96,
        "legs_skin":           lambda c: c[2] < 0.92,
        "socks_red":           lambda c: c[2] < 0.60,
        "boots":               lambda c: c[2] < 0.30,
        "debris":              lambda c: True,
    }


def resolve_assignment(rows, overrides, anchors=None):
    """锚岛钉死；其余按「最近锚」Voronoi 硬分配（v1 带区域门；v3 标注表 anchors 不带门）；孤立小岛 -> debris。"""
    use_gates = anchors is None
    if anchors is None:
        anchors = ANCHORS
    gates = _gates() if use_gates else {}
    by = {r["isl"]: r for r in rows}
    assign, how = {}, {}
    for isl, g in anchors.items():
        if isl in by:
            assign[isl] = g
            how[isl] = "anchor"
    aid = [i for i in anchors if i in by]
    apts = np.array([by[i]["ctr"] for i in aid], dtype=np.float64)
    agrp = [anchors[i] for i in aid]
    for r in rows:
        isl = r["isl"]
        if isl in assign:
            continue
        c = [float(v) for v in r["ctr"]]
        d = np.linalg.norm(apts - np.array(c), axis=1)
        order = np.argsort(d)
        if use_gates:
            pick = -1
            for k in order:
                if gates.get(agrp[k], lambda _c: True)(c):
                    pick = int(k)
                    break
            if pick < 0:
                pick = int(order[0])
            dk = float(d[pick])
            if r["faces"] < 200 and dk > 0.22:
                assign[isl] = "debris"
                how[isl] = "auto:isolated<200f d=%.3f" % dk
            else:
                assign[isl] = agrp[pick]
                how[isl] = "auto:nearest gate-pass anchor %d d=%.3f" % (aid[pick], dk)
        else:
            # v3：对最近 K 个已标注岛做「面数×1/(d+0.03)」加权投票，避免单个小锚把整片躯干拉成一组
            K = 5
            score = {}
            for k in order[:K]:
                w = float(by[aid[k]]["faces"]) / (float(d[k]) + 0.03)
                score[agrp[k]] = score.get(agrp[k], 0.0) + w
            best = max(score.items(), key=lambda kv: kv[1])[0]
            dk = float(d[order[0]])
            if r["faces"] < 200 and dk > 0.22:
                assign[isl] = "debris"
                how[isl] = "auto:isolated<200f d=%.3f" % dk
            else:
                assign[isl] = best
                how[isl] = "auto:knn-vote K=%d d0=%.3f" % (K, dk)
    for isl, g in overrides.items():
        if isl in by:
            assign[isl] = g
            how[isl] = "manual override"
    for isl in by:
        if isl not in assign:
            assign[isl] = "debris"
            how[isl] = "auto:fallback"
    return assign, how


def _extract(name, mask, co, loop_v, pstart, plen, uv, has_uv, mat, nv):
    """把一个面掩码抽成新 mesh（全精度顶点/UV/材质，不删点不减面）。"""
    fcount = int(mask.sum())
    nl_sel = int(plen[mask].sum())
    off = np.zeros(fcount + 1, dtype=np.int32)
    np.cumsum(plen[mask], out=off[1:])
    fidx = np.nonzero(mask)[0]
    keep = np.concatenate([np.arange(pstart[f], pstart[f] + plen[f]) for f in fidx]).astype(np.int32)
    used = np.zeros(nv, dtype=bool)
    used[loop_v[keep]] = True
    newidx = np.nonzero(used)[0]
    remap = np.full(nv, -1, dtype=np.int32)
    remap[newidx] = np.arange(len(newidx), dtype=np.int32)
    m = bpy.data.meshes.new(name)
    m.vertices.add(len(newidx))
    m.vertices.foreach_set("co", co[newidx].reshape(-1))
    m.loops.add(nl_sel)
    m.loops.foreach_set("vertex_index", remap[loop_v[keep]])
    m.polygons.add(fcount)
    m.polygons.foreach_set("loop_start", off[:-1])
    m.update()
    m.polygons.foreach_set("use_smooth", np.ones(fcount, dtype=np.int32))
    m.update()
    if has_uv:
        uvl = m.uv_layers.new(name="UVMap")
        uvl.data.foreach_set("uv", uv[keep].reshape(-1))
    if mat is not None:
        m.materials.append(mat)
    m.update()
    m.validate()
    return m, len(newidx), nl_sel, fcount


def _paint(me, rgb):
    ca = me.color_attributes.new(name="gcol", type="FLOAT_COLOR", domain="POINT")
    n = len(me.vertices)
    buf = np.empty(n * 4, dtype=np.float32)
    buf[0::4] = rgb[0]
    buf[1::4] = rgb[1]
    buf[2::4] = rgb[2]
    buf[3::4] = 1.0
    ca.data.foreach_set("color", buf)
    me.color_attributes.active_color = ca
    me.color_attributes.render_color_index = 0


def _frame_all(sc, cam, view, pad=1.08, hint_w=None):
    pts = []
    for o in sc.objects:
        if o.type != "MESH" or o.hide_render:
            continue
        for c in o.bound_box:
            pts.append(o.matrix_world @ Vector(c))
    if not pts:
        return None
    xs = [p.x for p in pts]
    ys = [p.y for p in pts]
    zs = [p.z for p in pts]
    lo = Vector((min(xs), min(ys), min(zs)))
    hi = Vector((max(xs), max(ys), max(zs)))
    ctr = (lo + hi) / 2.0
    base = Vector(CAM_POS[view]) - Vector((0, 0, 0.88))
    base.normalize()
    cam.location = ctr + base * 8.0
    cam.rotation_euler = (ctr - cam.location).to_track_quat("-Z", "Y").to_euler()
    aspect = sc.render.resolution_x / float(sc.render.resolution_y)
    w = hint_w if hint_w else max(hi.x - lo.x, hi.y - lo.y)
    cam.data.ortho_scale = max(w, (hi.z - lo.z) * aspect) * pad
    return lo, hi


def subset_stage():
    """只显示指定岛（其余隐藏），贴图色、原位，多视角出图。用于确认一簇岛到底是什么。"""
    ids = [int(x) for x in arg("ids", "").split(",") if x.strip() != ""]
    views = arg("views", "front,left,back").split(",")
    W = int(arg("w", "760"))
    H = int(arg("h", "980"))
    ob, me = load_scene()
    fisl = np.load(os.path.join(CACHE, "fisl.npy"))
    nv, nl, nf = len(me.vertices), len(me.loops), len(me.polygons)
    co = np.empty(nv * 3, dtype=np.float32)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    loop_v = np.empty(nl, dtype=np.int32)
    me.loops.foreach_get("vertex_index", loop_v)
    pstart = np.empty(nf, dtype=np.int32)
    me.polygons.foreach_get("loop_start", pstart)
    plen = np.empty(nf, dtype=np.int32)
    me.polygons.foreach_get("loop_total", plen)
    uv = np.empty(nl * 2, dtype=np.float32)
    me.uv_layers[0].data.foreach_get("uv", uv)
    uv = uv.reshape(-1, 2)
    mat = me.materials[0] if len(me.materials) else None

    mask = np.zeros(nf, dtype=bool)
    for i in ids:
        mask |= (fisl == i)
    log("SUBSET faces", int(mask.sum()), "of", nf)
    m, nvv, nll, fc = _extract("subset", mask, co, loop_v, pstart, plen, uv, True, mat, nv)

    sc = bpy.context.scene
    ob.hide_render = True
    o = bpy.data.objects.new("subset", m)
    sc.collection.objects.link(o)
    sh = sc.display.shading
    sc.render.engine = "BLENDER_WORKBENCH"
    sh.light = "STUDIO"
    sh.color_type = "TEXTURE"
    sh.show_object_outline = False
    sh.show_shadows = False
    sh.show_cavity = False
    if sc.world is None:
        sc.world = bpy.data.worlds.new("W")
    sc.world.use_nodes = True
    sc.world.node_tree.nodes["Background"].inputs[0].default_value = (0.10, 0.10, 0.11, 1)
    cd = bpy.data.cameras.new("C")
    cd.type = "ORTHO"
    cd.ortho_scale = 1.95
    cam = bpy.data.objects.new("C", cd)
    sc.collection.objects.link(cam)
    sc.camera = cam
    sc.render.film_transparent = False

    sheet = np.zeros((H, W * len(views), 4), dtype=np.float32)
    sheet[:, :, 0:3] = 0.10
    sheet[:, :, 3] = 1.0
    tmp = os.path.join(CACHE, "b.png")
    # 自动取景到该子集本身（否则缩小到整身尺度、看不清）
    lo = Vector((min(v.co.x for v in m.vertices), min(v.co.y for v in m.vertices),
                 min(v.co.z for v in m.vertices)))
    hi = Vector((max(v.co.x for v in m.vertices), max(v.co.y for v in m.vertices),
                 max(v.co.z for v in m.vertices)))
    ctr = (lo + hi) / 2.0
    ext = max(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z)
    log("SUBSET BBOX", tuple(round(x, 3) for x in ctr), "ext", round(ext, 3), "aspect", W / float(H))
    for vi, view in enumerate(views):
        base = Vector(CAM_POS[view]) - Vector((0, 0, 0.88))
        base.normalize()
        cam.location = ctr + base * 8.0
        cam.rotation_euler = (ctr - cam.location).to_track_quat("-Z", "Y").to_euler()
        cd.ortho_scale = max(ext * 1.25, 0.05)
        arr = render_rgba(sc, tmp, W, H)
        sheet[:, vi * W:(vi + 1) * W, :] = arr
        draw_number(sheet, vi * W + 8, 10, view[:6], 2, (1.0, 0.92, 0.1))
    img = bpy.data.images.new("subset", sheet.shape[1], H, alpha=True)
    img.pixels = sheet.reshape(-1).tolist()
    img.filepath_raw = os.path.join(OUT, "subset_%s.png" % arg("tag", "x"))
    img.file_format = "PNG"
    img.save()
    log("RENDER", img.filepath_raw)


def build_stage():
    import json
    do_export = arg("export", "0") == "1"
    do_render = arg("render", "1") == "1"
    ob, me = load_scene()
    vid = np.load(os.path.join(CACHE, "vid.npy"))
    fisl = np.load(os.path.join(CACHE, "fisl.npy"))
    meta = json.load(open(os.path.join(OUT, "islands_full.json"), encoding="utf-8"))
    rows = meta["islands"]
    by = {r["isl"]: r for r in rows}

    ov = {}
    op = arg("override")
    if op and os.path.exists(op):
        raw = json.load(open(op, encoding="utf-8"))
        ov = {int(k): v for k, v in raw.items()}
        log("OVERRIDE", len(ov), "entries from", op)

    lab = arg("labels", "")
    anchors = None
    if lab:
        raw_l = json.load(open(lab, encoding="utf-8"))
        anchors = {int(k): v for k, v in raw_l.items()}
        log("LABELS", len(anchors), "from", lab)
    assign, how = resolve_assignment(rows, ov, anchors)

    groups = {}
    for isl, g in assign.items():
        groups.setdefault(g, []).append(isl)
    for g in groups:
        groups[g].sort(key=lambda i: -by[i]["faces"])
    # 面级切割（--facesplit json）：混合岛按面质心某轴阈值拆给两个组，面不删，只改归属
    fs_path = arg("facesplit", "")
    fs_spec = []
    if fs_path:
        fs_spec = json.load(open(fs_path, encoding="utf-8"))
        for s in fs_spec:
            for g in (s["lo"], s["hi"]):
                groups.setdefault(g, [])
        log("FACESPLIT", len(fs_spec), "islands from", fs_path)
    present = [g for g in GROUP_ORDER if g in groups]
    extra = [g for g in groups if g not in GROUP_ORDER]
    present += sorted(extra)
    log("GROUPS", len(present), present)
    if len([g for g in present if g != "debris"]) < 12:
        log("WARN groups<12")

    nv, nl, nf = len(me.vertices), len(me.loops), len(me.polygons)
    co = np.empty(nv * 3, dtype=np.float32)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    loop_v = np.empty(nl, dtype=np.int32)
    me.loops.foreach_get("vertex_index", loop_v)
    pstart = np.empty(nf, dtype=np.int32)
    me.polygons.foreach_get("loop_start", pstart)
    plen = np.empty(nf, dtype=np.int32)
    me.polygons.foreach_get("loop_total", plen)
    has_uv = len(me.uv_layers) > 0
    uv = np.empty(nl * 2, dtype=np.float32)
    if has_uv:
        me.uv_layers[0].data.foreach_get("uv", uv)
    uv = uv.reshape(-1, 2)
    mat = me.materials[0] if len(me.materials) else None

    # 每个岛的面掩码（一次算好，按组 OR 起来）
    isl_mask = {}
    for isl in assign:
        isl_mask[isl] = (fisl == isl)

    SPLIT_M = {}
    for s in fs_spec:
        isl = int(s["isl"])
        ax = {"x": 0, "y": 1, "z": 2}[s["axis"]]
        fidx = np.nonzero(isl_mask[isl])[0]
        cen = np.zeros(len(fidx), dtype=np.float64)
        for k, f in enumerate(fidx):
            vs = loop_v[pstart[f]:pstart[f] + plen[f]]
            cen[k] = float(co[vs, ax].mean())
        lo_sel = cen < float(s["thr"])
        m_lo = np.zeros(nf, dtype=bool)
        m_lo[fidx[lo_sel]] = True
        m_hi = np.zeros(nf, dtype=bool)
        m_hi[fidx[~lo_sel]] = True
        SPLIT_M[isl] = {s["lo"]: m_lo, s["hi"]: m_hi}
        log("SPLIT isl", isl, s["axis"], "<", s["thr"], "->", s["lo"], int(lo_sel.sum()),
            "| else ->", s["hi"], int((~lo_sel).sum()))

    sc = bpy.context.scene
    ob.hide_render = True
    made = []
    man_groups = []
    sum_tris = 0
    for gi, g in enumerate(present):
        ilist = groups[g]
        mask = np.zeros(nf, dtype=bool)
        for isl in ilist:
            if isl in SPLIT_M:
                continue
            mask |= isl_mask[isl]
        for isl, gm in SPLIT_M.items():
            if g in gm:
                mask |= gm[g]
        m, nvv, nll, fc = _extract("part_%s" % g, mask, co, loop_v, pstart, plen,
                                   uv, has_uv, mat, nv)
        o = bpy.data.objects.new(g, m)
        sc.collection.objects.link(o)
        _paint(m, PALETTE.get(g, (0.5, 0.5, 0.5)))
        o["seg_group"] = g
        made.append(o)
        sum_tris += fc

        lo = np.array([1e9, 1e9, 1e9])
        hi = np.array([-1e9, -1e9, -1e9])
        wsum = 0.0
        acc = np.zeros(3)
        for isl in ilist:
            r = by[isl]
            acc += np.array(r["ctr"]) * r["faces"]
            wsum += r["faces"]
            lo = np.minimum(lo, np.array(r["lo"]))
            hi = np.maximum(hi, np.array(r["hi"]))
        ctr = acc / max(wsum, 1.0)
        man_groups.append({
            "name": g,
            "island_count": len(ilist),
            "tris": fc,
            "verts": nvv,
            "ctr": [round(float(v), 4) for v in ctr],
            "dim": [round(float(v), 4) for v in (hi - lo)],
            "bbox_lo": [round(float(v), 4) for v in lo],
            "bbox_hi": [round(float(v), 4) for v in hi],
            "reason": REASONS.get(g, "（未登记）"),
            "class": CLASS.get(g, "prop"),
            "class_reason": CLASS_REASON.get(CLASS.get(g, "prop"), "（未登记）"),
            "manual": any(how.get(i) == "manual override" for i in ilist),
            "islands": [{
                "isl": isl,
                "faces": by[isl]["faces"],
                "ctr": by[isl]["ctr"],
                "dim": by[isl]["dim"],
                "how": how.get(isl, ""),
            } for isl in ilist],
        })
        log("BUILD", gi, g, "islands", len(ilist), "tris", fc)

    # ---------- 守恒 ----------
    dropped = 0
    for g in groups:
        if g not in present:
            dropped += sum(by[i]["faces"] for i in groups[g])
    nf_now = sum(len(o.data.polygons) for o in made)
    log("CONSERVATION src=%d parts=%d dropped=%d" % (nf, nf_now, nf - nf_now))

    manifest = {
        "source_glb": r"E:\gameset\Art\TripoAssets\S39\deliver\char_v1_full.glb",
        "source_blend": arg("blend", ""),
        "axis_convention": "+X=正面(脸) +Y=角色左侧 -Y=角色右侧 z=0 脚底 高1.70m",
        "method": "锚岛目视钉死 + 质心最近锚 Voronoi 硬分配；每岛一个组；不做逐顶点软权重",
        "islands_total": len(rows),
        "unassigned": 0,
        "source_tris": nf,
        "source_verts": nv,
        "parts_tris": int(nf_now),
        "dropped_tris": int(nf - nf_now),
        "group_count": len([g for g in present if g != "debris"]),
        "groups": man_groups,
    }
    with open(os.path.join(OUT, "part_manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=1)
    log("MANIFEST", os.path.join(OUT, "part_manifest.json"))

    # ---------- 渲染 ----------
    if arg("gqa", "0") == "1":
        _gqa_stage(sc, made, present)
    if do_render:
        _render_stage(sc, ob, made, present)

    # ---------- 人物与部件分开 ----------
    if arg("split", "1") == "1":
        _separate_stage(sc, made, do_render=do_render, do_export=do_export)

    # ---------- 导出 ----------
    if do_export:
        _export_stage(sc, made, present)
    log("DONE build")


def _gqa_stage(sc, made, present):
    """逐组隔离渲染（贴图色）：每组一图，用来确认组内容是否正确。"""
    sh = sc.display.shading
    sc.render.engine = "BLENDER_WORKBENCH"
    sh.light = "STUDIO"
    sh.color_type = "TEXTURE"
    sh.show_object_outline = False
    sh.show_shadows = False
    sh.show_cavity = False
    if sc.world is None:
        sc.world = bpy.data.worlds.new("W")
    sc.world.use_nodes = True
    sc.world.node_tree.nodes["Background"].inputs[0].default_value = (0.10, 0.10, 0.11, 1)
    if sc.camera is None:
        cd = bpy.data.cameras.new("C")
        cd.type = "ORTHO"
        cm = bpy.data.objects.new("C", cd)
        sc.collection.objects.link(cm)
        sc.camera = cm
    cam = sc.camera
    cam.data.type = "ORTHO"
    tmp = os.path.join(CACHE, "b.png")

    TW, TH, COLS = 380, 500, 6
    rows_n = (len(made) + COLS - 1) // COLS
    sheet = np.zeros((rows_n * TH, COLS * TW, 4), dtype=np.float32)
    sheet[:, :, 0:3] = 0.10
    sheet[:, :, 3] = 1.0

    for i, o in enumerate(made):
        for q in made:
            q.hide_render = (q is not o)
        bpy.context.view_layer.update()
        _frame_all(sc, cam, "q34", pad=1.12)
        arr = render_rgba(sc, tmp, TW, TH)
        r, c = divmod(i, COLS)
        y0 = (rows_n - 1 - r) * TH
        x0 = c * TW
        sheet[y0:y0 + TH, x0:x0 + TW, :] = arr
        draw_number(sheet, x0 + 6, y0 + 8, str(i), 3, (1.0, 0.92, 0.1))

    for q in made:
        q.hide_render = False
    img = bpy.data.images.new("gqa", sheet.shape[1], sheet.shape[0], alpha=True)
    img.pixels = sheet.reshape(-1).tolist()
    img.filepath_raw = os.path.join(OUT, "group_qa_sheet.png")
    img.file_format = "PNG"
    img.save()
    log("RENDER", img.filepath_raw)
    for i, o in enumerate(made):
        log("GQA-INDEX", i, o.name, len(o.data.polygons))


def _render_stage(sc, ob, made, present):
    sh = sc.display.shading
    sc.render.engine = "BLENDER_WORKBENCH"
    sh.light = "STUDIO"
    sh.color_type = "VERTEX"
    sh.show_object_outline = False
    sh.show_shadows = False
    sh.show_cavity = False
    if sc.world is None:
        sc.world = bpy.data.worlds.new("W")
    sc.world.use_nodes = True
    sc.world.node_tree.nodes["Background"].inputs[0].default_value = (0.10, 0.10, 0.11, 1)
    if sc.camera is None:
        cd = bpy.data.cameras.new("C")
        cd.type = "ORTHO"
        cd.ortho_scale = 1.95
        cm = bpy.data.objects.new("C", cd)
        sc.collection.objects.link(cm)
        sc.camera = cm
    sc.camera.data.type = "ORTHO"
    tmp = os.path.join(CACHE, "b.png")

    # 原位四视图（1024²）
    for view in ("front", "left", "back"):
        sc.render.resolution_x = 1024
        sc.render.resolution_y = 1024
        cam = sc.camera
        cam.data.type = "ORTHO"
        cam.data.ortho_scale = 1.95
        base = Vector(CAM_POS[view]) - Vector((0, 0, 0.88))
        base.normalize()
        cam.location = Vector((0, 0, 0.88)) + base * 8.0
        cam.rotation_euler = (Vector((0, 0, 0.88)) - cam.location).to_track_quat("-Z", "Y").to_euler()
        arr = render_rgba(sc, tmp, 1024, 1024)
        img = bpy.data.images.new("pc_" + view, 1024, 1024, alpha=True)
        arr[:, :, 3] = 1.0
        img.pixels = arr[::-1].reshape(-1).tolist()
        img.filepath_raw = os.path.join(OUT, "parts_colored_%s.png" % view)
        img.file_format = "PNG"
        img.save()
        log("RENDER", img.filepath_raw)

    # 原位 3/4
    sc.render.resolution_x = 1920
    sc.render.resolution_y = 1080
    cam = sc.camera
    cam.data.ortho_scale = 2.0
    base = Vector(CAM_POS["q34"]) - Vector((0, 0, 0.88))
    base.normalize()
    cam.location = Vector((0, 0, 0.88)) + base * 8.0
    cam.rotation_euler = (Vector((0, 0, 0.88)) - cam.location).to_track_quat("-Z", "Y").to_euler()
    arr = render_rgba(sc, tmp, 1920, 1080)
    arr[:, :, 3] = 1.0
    img = bpy.data.images.new("pc_intact", 1920, 1080, alpha=True)
    img.pixels = arr[::-1].reshape(-1).tolist()
    img.filepath_raw = os.path.join(OUT, "parts_intact.png")
    img.file_format = "PNG"
    img.save()
    log("RENDER", img.filepath_raw)

    # 爆炸图：沿 X 每 0.35 m
    STEP = 0.35
    for gi, o in enumerate(made):
        o.location = Vector(((gi - (len(made) - 1) / 2.0) * STEP, 0.0, 0.0))
    bpy.context.view_layer.update()
    _frame_all(sc, cam, "q34", pad=1.04, hint_w=None)
    arr = render_rgba(sc, tmp, 1920, 1080)
    arr[:, :, 3] = 1.0
    img = bpy.data.images.new("pc_exploded", 1920, 1080, alpha=True)
    img.pixels = arr[::-1].reshape(-1).tolist()
    img.filepath_raw = os.path.join(OUT, "parts_exploded.png")
    img.file_format = "PNG"
    img.save()
    log("RENDER", img.filepath_raw)
    for o in made:
        o.location = Vector((0, 0, 0))
    bpy.context.view_layer.update()


def _gname(o):
    """对象名 → 组名（有的构建路径会给对象加 part_ 前缀）。"""
    return o.name[5:] if o.name.startswith("part_") else o.name


def _split_order(made):
    """拆件图的排布顺序：本体 → 穿戴 → 独立部件。"""
    def key(i):
        n = _gname(made[i])
        c = CLASS.get(n, "prop")
        k = SPLIT_ORDER.index(n) if n in SPLIT_ORDER else 90
        return (CLS_RANK.get(c, 3), k)
    return sorted(range(len(made)), key=key)


def _place_split(made, gap=1.9):
    """本体保持原样组装在原点，全部非本体部件整体平移到 +Y——人物与部件两坨并排。"""
    order = _split_order(made)
    for i in range(len(made)):
        n = _gname(made[i])
        if CLASS.get(n, "prop") == "body":
            made[i].location = Vector((0.0, 0.0, 0.0))
        else:
            made[i].location = Vector((0.0, gap, 0.0))
    bpy.context.view_layer.update()
    return order


def _place_row(made, gap=1.5, step=0.85):
    """本体留在原点，非本体部件在最右侧一字排开（拆件清单视图）。"""
    order = _split_order(made)
    parts = [i for i in order if CLASS.get(_gname(made[i]), "prop") != "body"]
    for i in range(len(made)):
        made[i].location = Vector((0.0, 0.0, 0.0))
    n = len(parts)
    for k, i in enumerate(parts):
        made[i].location = Vector((0.0, gap + k * step, 0.0))
    bpy.context.view_layer.update()
    return order


def _reset_place(made):
    for o in made:
        o.location = Vector((0.0, 0.0, 0.0))
    bpy.context.view_layer.update()


def _separate_stage(sc, made, do_render=True, do_export=True):
    """人物与部件分开：
    book 布局 = 人物整体留在原点，全部部件整体右移（两坨并排，最像「人和配件分开」）
    row  布局 = 人物留在原点，部件逐件在最右一字排开（拆件清单）
    """
    cam = None
    if do_render:
        sh = sc.display.shading
        sc.render.engine = "BLENDER_WORKBENCH"
        sh.light = "STUDIO"
        sh.color_type = "VERTEX"
        sh.show_object_outline = False
        sh.show_shadows = False
        sh.show_cavity = False
        if sc.world is None:
            sc.world = bpy.data.worlds.new("W")
        sc.world.use_nodes = True
        sc.world.node_tree.nodes["Background"].inputs[0].default_value = (0.10, 0.10, 0.11, 1)
        if sc.camera is None:
            cd = bpy.data.cameras.new("C")
            cm = bpy.data.objects.new("C", cd)
            sc.collection.objects.link(cm)
            sc.camera = cm
        cam = sc.camera
        cam.data.type = "ORTHO"
        sc.render.resolution_x = 2200
        sc.render.resolution_y = 1000

    order = None
    for tag, fn in (("book", _place_split), ("row", _place_row)):
        order = fn(made)
        if not do_render:
            continue
        tmp = os.path.join(CACHE, "b.png")
        for view in ("front", "q34"):
            base = Vector(CAM_POS[view]) - Vector((0, 0, 0.88))
            base.normalize()
            cam.location = Vector((0, 0, 0.88)) + base * 12.0
            cam.rotation_euler = (Vector((0, 0, 0.88)) - cam.location).to_track_quat("-Z", "Y").to_euler()
            _frame_all(sc, cam, view, pad=1.12, hint_w=None)
            arr = render_rgba(sc, tmp, 2200, 1000)
            arr[:, :, 3] = 1.0
            img = bpy.data.images.new("split_%s_%s" % (tag, view), 2200, 1000, alpha=True)
            img.pixels = arr[::-1].reshape(-1).tolist()
            img.filepath_raw = os.path.join(OUT, "parts_%s_%s.png" % (tag, view))
            img.file_format = "PNG"
            img.save()
            log("RENDER", img.filepath_raw)
        if tag == "book" and do_export:
            bpy.ops.object.select_all(action="DESELECT")
            for o in made:
                o.select_set(True)
            bpy.context.view_layer.objects.active = made[0]
            p = os.path.join(OUT, "char_split_all.glb")
            bpy.ops.export_scene.gltf(filepath=p, export_format="GLB", use_selection=True,
                                      export_apply=False, export_yup=True)
            log("EXPORT", p, os.path.getsize(p))

    _reset_place(made)
    for k, i in enumerate(order):
        log("SPLIT", k, made[i].name, CLASS.get(_gname(made[i]), "?"))


def _export_stage(sc, made, present):
    vl = bpy.context.view_layer
    bpy.ops.object.select_all(action="DESELECT")
    for o in made:
        o.select_set(True)
    vl.objects.active = made[0]
    p = os.path.join(OUT, "char_full_parts.glb")
    bpy.ops.export_scene.gltf(filepath=p, export_format="GLB", use_selection=True,
                              export_apply=False, export_yup=True)
    log("EXPORT", p, os.path.getsize(p))
    for o in made:
        bpy.ops.object.select_all(action="DESELECT")
        o.select_set(True)
        vl.objects.active = o
        p = os.path.join(OUT, "part_%s.glb" % o.name)
        try:
            bpy.ops.export_scene.gltf(filepath=p, export_format="GLB", use_selection=True,
                                      export_apply=False, export_yup=True)
            log("EXPORT", p, os.path.getsize(p))
        except Exception as e:
            log("EXPORT FAIL", o.name, repr(e))

    # 人物 / 穿戴 / 独立部件 三档单独导出（原位，可直接套在人体上）
    for fn, cls in (("char_body", "body"), ("char_outfit", "outfit"), ("char_props", "prop")):
        sel = [o for o in made if CLASS.get(_gname(o), "") == cls]
        if not sel:
            log("EXPORT SKIP", fn, cls, "no object")
            continue
        bpy.ops.object.select_all(action="DESELECT")
        for o in sel:
            o.select_set(True)
        vl.objects.active = sel[0]
        p = os.path.join(OUT, fn + ".glb")
        try:
            bpy.ops.export_scene.gltf(filepath=p, export_format="GLB", use_selection=True,
                                      export_apply=False, export_yup=True)
            log("EXPORT", p, os.path.getsize(p), cls, len(sel))
        except Exception as e:
            log("EXPORT FAIL", fn, repr(e))


if STAGE == "stats":
    stats_stage()
elif STAGE == "probe":
    probe_stage()
elif STAGE == "probe2":
    probe2_stage()
elif STAGE == "iso":
    iso_stage()
elif STAGE == "solo":
    solo_stage()
elif STAGE == "axis":
    axis_stage()
elif STAGE == "views":
    views_stage()
elif STAGE == "build":
    build_stage()
elif STAGE == "subset":
    subset_stage()
