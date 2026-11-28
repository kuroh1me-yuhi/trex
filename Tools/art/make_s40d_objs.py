# -*- coding: utf-8 -*-
"""S40d 火箭大厅：参数化建筑几何（OBJ）生成。

为什么自己生成这几个 OBJ：
  game/21 只允许「下载的真实素材」做表面/道具，但 R=20 m 圆柱大厅壳体、
  45° 扇形花瓣盖板、环形走道这类**机构/建筑**几何没有可下载的对应件，
  S40a-c 的做法是用引擎基础网格（Cube/Cylinder）拼。其中 45° 扇形板与
  「带门洞的 32 边圆柱内壁」用 Cube 拼不出来，所以按同样的「我们自己的建筑
  几何」原则用参数化 OBJ 生成：只出顶点/UV/面，所有表面材质仍然是
  E:/ResourceLibrary/materials 里的真实 PBR（挂 M_HD_Surface 的 MI）。

坐标：厘米，Z 上。每个 OBJ 只用一个材质槽，导入后由地图脚本挂 MI。

产出（Tools/art/sources/s40d/，与 S40c 牌面源同目录约定）：
  hall_floor.obj        地面圆盘 R=2000
  hall_wall_lower.obj   内壁下段 z=0..400（含 θ=180° 的 260x260 门洞与侧壁）
  hall_wall_upper.obj   内壁上段 z=400..4000（含 8 根竖肋）
  hall_walkway.obj      环形检修走道 R=1560..1860（甲板 + 外圈两道栏杆 + 立柱）
  petal.obj             45° 扇形盖板（厚 40），铰链在原点、扇形向 -X 展开
"""
import math
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "sources", "s40d")

HALL_R = 2000.0
HALL_H = 4000.0
SEGMENTS = 32
WALL_T = 40.0
DOOR_HALF = 130.0
DOOR_H = 260.0

PETAL_R = 2000.0
PETAL_DEG = 45.0
PETAL_T = 40.0

WALK_R0 = 1560.0
WALK_R1 = 1860.0
WALK_T = 30.0


class Obj(object):
    def __init__(self):
        self.v = []
        self.vt = []
        self.f = []

    def vert(self, x, y, z, u=0.0, w=0.0):
        self.v.append((x, y, z))
        self.vt.append((u, w))
        return len(self.v)

    def quad(self, a, b, c, d):
        self.f.append([a, b, c, d])

    def tri(self, a, b, c):
        self.f.append([a, b, c])

    def write(self, path):
        with open(path, "w", encoding="ascii") as f:
            f.write("# S40d parametric architecture (cm), CCW = outward normal\n")
            for (x, y, z) in self.v:
                f.write("v %.3f %.3f %.3f\n" % (x, y, z))
            for (u, w) in self.vt:
                f.write("vt %.4f %.4f\n" % (u, w))
            for face in self.f:
                f.write("f " + " ".join("%d/%d" % (i, i) for i in face) + "\n")
        return path


FACES = (
    ((1, 0, 0), (1, 1, 0), (1, 1, 1), (1, 0, 1)),   # +X
    ((0, 0, 0), (0, 0, 1), (0, 1, 1), (0, 1, 0)),   # -X
    ((0, 1, 0), (0, 1, 1), (1, 1, 1), (1, 1, 0)),   # +Y
    ((0, 0, 0), (1, 0, 0), (1, 0, 1), (0, 0, 1)),   # -Y
    ((0, 0, 1), (1, 0, 1), (1, 1, 1), (0, 1, 1)),   # +Z
    ((0, 0, 0), (0, 1, 0), (1, 1, 0), (1, 0, 0)),   # -Z
)


def add_box(o, center, axes, half):
    """有朝向的盒子：axes = (u, v, w) 三个单位轴，half = (hu, hv, hw)。"""
    cx, cy, cz = center
    u, v, w = axes
    hu, hv, hw = half
    pts = {}
    for sx in (0, 1):
        for sy in (0, 1):
            for sz in (0, 1):
                su = -hu if sx == 0 else hu
                sv = -hv if sy == 0 else hv
                sw = -hw if sz == 0 else hw
                pts[(sx, sy, sz)] = o.vert(cx + su * u[0] + sv * v[0] + sw * w[0],
                                           cy + su * u[1] + sv * v[1] + sw * w[1],
                                           cz + su * u[2] + sv * v[2] + sw * w[2],
                                           su + sv, sw)
    for face in FACES:
        o.quad(pts[face[0]], pts[face[1]], pts[face[2]], pts[face[3]])


def ring_angles():
    """32 个顶点角：facet 0 以 +X 为中心，facet 16 以 -X（门）为中心。"""
    return [math.radians((j - 0.5) * 360.0 / SEGMENTS) for j in range(SEGMENTS + 1)]


def hall_floor():
    o = Obj()
    c = o.vert(0.0, 0.0, 0.0, 0.0, 0.0)
    ring = [o.vert(HALL_R * math.cos(a), HALL_R * math.sin(a), 0.0,
                   HALL_R * math.cos(a), HALL_R * math.sin(a)) for a in ring_angles()]
    for k in range(SEGMENTS):
        o.tri(c, ring[k], ring[k + 1])
    return o


def _wall_quad(o, x0, y0, x1, y1, z0, z1):
    """竖直内壁面，法线朝大厅内部。"""
    a = o.vert(x0, y0, z0, 0.0, z0)
    b = o.vert(x0, y0, z1, 0.0, z1)
    c = o.vert(x1, y1, z1, 0.0, z1)
    d = o.vert(x1, y1, z0, 0.0, z0)
    o.quad(a, b, c, d)


def hall_wall_lower():
    o = Obj()
    ang = ring_angles()
    xo = -HALL_R * math.cos(math.radians(180.0 / SEGMENTS))
    for k in range(SEGMENTS):
        a0, a1 = ang[k], ang[k + 1]
        x0, y0 = HALL_R * math.cos(a0), HALL_R * math.sin(a0)
        x1, y1 = HALL_R * math.cos(a1), HALL_R * math.sin(a1)
        if k != SEGMENTS // 2:
            _wall_quad(o, x0, y0, x1, y1, 0.0, 400.0)
            continue
        # 门洞 facet：平面 x = xo，y ∈ ±196.1
        ya, yb = -abs(y0), abs(y0)
        for (ylo, yhi) in ((ya, -DOOR_HALF), (DOOR_HALF, yb)):
            _wall_quad(o, xo, ylo, xo, yhi, 0.0, DOOR_H)
        _wall_quad(o, xo, ya, xo, yb, DOOR_H, 400.0)
        # 门洞侧壁：两侧（法线朝向门洞）与顶面（法线朝下）
        x_i, x_o = xo, xo - WALL_T
        a = o.vert(x_i, -DOOR_HALF, 0.0)
        b = o.vert(x_o, -DOOR_HALF, 0.0)
        c = o.vert(x_o, -DOOR_HALF, DOOR_H)
        d = o.vert(x_i, -DOOR_HALF, DOOR_H)
        o.quad(a, b, c, d)
        a = o.vert(x_i, DOOR_HALF, 0.0)
        b = o.vert(x_i, DOOR_HALF, DOOR_H)
        c = o.vert(x_o, DOOR_HALF, DOOR_H)
        d = o.vert(x_o, DOOR_HALF, 0.0)
        o.quad(a, b, c, d)
        a = o.vert(x_i, -DOOR_HALF, DOOR_H)
        b = o.vert(x_i, DOOR_HALF, DOOR_H)
        c = o.vert(x_o, DOOR_HALF, DOOR_H)
        d = o.vert(x_o, -DOOR_HALF, DOOR_H)
        o.quad(a, b, c, d)
    return o


def hall_wall_upper():
    o = Obj()
    ang = ring_angles()
    for k in range(SEGMENTS):
        a0, a1 = ang[k], ang[k + 1]
        x0, y0 = HALL_R * math.cos(a0), HALL_R * math.sin(a0)
        x1, y1 = HALL_R * math.cos(a1), HALL_R * math.sin(a1)
        _wall_quad(o, x0, y0, x1, y1, 400.0, HALL_H)
    # 8 根竖肋：径向 1900..1998，切向 ±30，z=400..4000
    for i in range(8):
        a = math.radians(i * 45.0)
        u = (math.cos(a), math.sin(a), 0.0)
        v = (-math.sin(a), math.cos(a), 0.0)
        w = (0.0, 0.0, 1.0)
        add_box(o, (1949.0 * math.cos(a), 1949.0 * math.sin(a), 2200.0),
                (u, v, w), (49.0, 30.0, 1800.0))
    return o


def hall_walkway():
    o = Obj()
    ang = ring_angles()
    for k in range(SEGMENTS):
        a0, a1 = ang[k], ang[k + 1]
        am = (a0 + a1) * 0.5
        p = [(WALK_R0 * math.cos(a0), WALK_R0 * math.sin(a0)),
             (WALK_R1 * math.cos(a0), WALK_R1 * math.sin(a0)),
             (WALK_R1 * math.cos(a1), WALK_R1 * math.sin(a1)),
             (WALK_R0 * math.cos(a1), WALK_R0 * math.sin(a1))]
        uv = [(WALK_R0, a0 * WALK_R0), (WALK_R1, a0 * WALK_R1),
              (WALK_R1, a1 * WALK_R1), (WALK_R0, a1 * WALK_R0)]
        top = [o.vert(p[i][0], p[i][1], 0.0, uv[i][0], uv[i][1]) for i in range(4)]
        bot = [o.vert(p[i][0], p[i][1], -WALK_T, uv[i][0], uv[i][1]) for i in range(4)]
        o.quad(top[0], top[1], top[2], top[3])                 # +Z
        o.quad(bot[0], bot[3], bot[2], bot[1])                 # -Z
        o.quad(top[0], top[3], bot[3], bot[0])                 # 内缘，法线 -r
        o.quad(top[1], bot[1], bot[2], top[2])                 # 外缘，法线 +r
        # 外圈栏杆：两道横杆 + 立柱
        u = (-math.sin(am), math.cos(am), 0.0)
        v = (math.cos(am), math.sin(am), 0.0)
        w = (0.0, 0.0, 1.0)
        seg = 2.0 * math.pi * (WALK_R1 - 30.0) / SEGMENTS
        rc = (WALK_R1 - 30.0) * math.cos(am)
        rs = (WALK_R1 - 30.0) * math.sin(am)
        for rz in (55.0, 100.0):
            add_box(o, (rc, rs, rz), (u, v, w), (seg * 0.5 + 2.0, 3.0, 3.0))
        if k % 4 == 0:
            add_box(o, (rc, rs, 50.0), (u, v, w), (4.0, 4.0, 50.0))
    return o


def petal():
    """45° 扇形盖板：铰链（弦线）在原点沿 Y，扇形向 -X 展开到圆心。"""
    o = Obj()
    half = math.radians(PETAL_DEG * 0.5)
    hinge_x = PETAL_R * math.cos(half)
    n = 10
    arc = [(PETAL_R * math.cos(-half + 2.0 * half * i / n) - hinge_x,
            PETAL_R * math.sin(-half + 2.0 * half * i / n)) for i in range(n + 1)]
    zt, zb = PETAL_T * 0.5, -PETAL_T * 0.5

    def V(x, y, z):
        return o.vert(x, y, z, (x + hinge_x) * 0.5, y * 0.5)

    apex_t = V(-hinge_x, 0.0, zt)
    apex_b = V(-hinge_x, 0.0, zb)
    arc_t = [V(p[0], p[1], zt) for p in arc]
    arc_b = [V(p[0], p[1], zb) for p in arc]
    for i in range(n):
        o.tri(apex_t, arc_t[i], arc_t[i + 1])                  # 顶面 +Z
        o.tri(apex_b, arc_b[i + 1], arc_b[i])                  # 底面 -Z
        o.quad(arc_b[i], arc_b[i + 1], arc_t[i + 1], arc_t[i])  # 弧边，法线 +r
    # 两条径向边：-22.5° 一侧法线 -t，+22.5° 一侧法线 +t
    o.quad(apex_b, arc_b[0], arc_t[0], apex_t)
    o.quad(apex_b, apex_t, arc_t[n], arc_b[n])
    return o


def sky_dome(radius=2600.0, elev_step=9.0, azim_step=7.5):
    """夜空穹顶：半球，法线朝内，UV 用等距圆柱（M_S40f_Stars 是 equirect unlit 材质）。

    半球覆盖仰角 0..90°，对应全景图的上半（v=0.5..1.0 = 天空半幅），
    俯仰按球面纬度线性映射，方位按经度映射。
    """
    o = Obj()
    elevs = [k * elev_step for k in range(0, int(90.0 / elev_step) + 1)]
    n_az = int(360.0 / azim_step) + 1
    ring = []
    for elev in elevs:
        row = []
        if elev >= 89.999:
            row = [o.vert(0.0, 0.0, radius, 0.5, 0.0)] * n_az
        else:
            ce = math.cos(math.radians(elev))
            se = math.sin(math.radians(elev))
            for i in range(n_az):
                az = math.radians(i * azim_step)
                row.append(o.vert(radius * se * math.cos(az), radius * se * math.sin(az), radius * ce,
                                  i * azim_step / 360.0, 0.5 - 0.5 * elev / 90.0))
        ring.append(row)
    for r in range(len(elevs) - 1):
        lo, hi = ring[r], ring[r + 1]
        for i in range(n_az - 1):
            # 法线朝内（从下方看是正面）：lo[i] -> lo[i+1] -> hi[i+1] -> hi[i]
            o.quad(lo[i], lo[i + 1], hi[i + 1], hi[i])
    return o


def main():
    if not os.path.isdir(OUT):
        os.makedirs(OUT)
    jobs = (("hall_floor", hall_floor()), ("hall_wall_lower", hall_wall_lower()),
            ("hall_wall_upper", hall_wall_upper()), ("hall_walkway", hall_walkway()),
            ("petal", petal()), ("sky_dome", sky_dome()))
    for name, o in jobs:
        path = o.write(os.path.join(OUT, name + ".obj"))
        print("OBJ %-18s verts=%5d faces=%4d -> %s" % (name, len(o.v), len(o.f), path))


main()
