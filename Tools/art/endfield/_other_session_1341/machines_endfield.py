# -*- coding: utf-8 -*-
"""S41b 终末地风格机器配方（本轮原型：furnace、assembler）。

每个 build_* 接收 endfield_lib.EFMesh，按米制建模。
约定：前面 = -Y；origin = 底面中心；占地尺寸来自 Data/machines.json footprint，每边内缩 0.05 m。
工艺流线：熔炉 = 进料(顶部料斗) → 炉体加热 → 出料(前下方滑槽)；组装机 = 进料(左) → 机械臂工位(台面) → 出料(右)。
T2 变体（assembler_2 4×4、furnace_2 3×3）本轮不做；库按 fw/fh 参数化（s 缩放系数）。
"""
from endfield_lib import DARK, MAT_BODY, MAT_RUST, RUST, YELLOW  # noqa: F401

# id → (footprint_w, footprint_h, 中文名, 基准内缩占地 base_w, base_d, 构建函数)
BASE_OUTER = {"furnace": (2, 2), "assembler": (3, 3)}


def build_furnace(b):
    """熔炉 2×2。"""
    # 底座：锈灰金属
    b.rbox(-b.hw + 0.03, b.hw - 0.03, -b.hd + 0.03, b.hd - 0.03, 0.0, 0.12, MAT_RUST, RUST, r=0.05, f=0.015)

    # 模块 A：炉体（加热段）—— 银灰回转体，下宽上收
    b.lathe([(0.58, 0.12), (0.63, 0.20), (0.63, 1.30), (0.60, 1.40)], 0, 0, MAT_BODY, WHITE)
    b.lathe([(0.645, 1.36), (0.645, 1.44)], 0, 0, MAT_BODY, DARK)          # 炉口压环（深灰）
    b.lathe([(0.655, 0.62), (0.655, 0.68)], 0, 0, MAT_BODY, YELLOW)        # 热区信号环（唯一黄色主块）

    # 模块 B：进料（顶部料斗 + 左侧进料槽）
    b.lathe([(0.50, 1.44), (0.36, 1.70), (0.22, 1.95)], 0, 0, MAT_BODY, WHITE)
    b.lathe([(0.25, 1.95), (0.25, 2.02)], 0, 0, MAT_BODY, DARK)            # 料斗口圈
    b.rbox(-0.92, -0.30, -0.12, 0.12, 1.70, 1.82, MAT_BODY, DARK, r=0.04, f=0.012)

    # 模块 C：出料（前下方滑槽 + 成品锭）
    b.rbox(0.16, 0.46, -0.94, -0.56, 0.12, 0.18, MAT_BODY, DARK, r=0.03, f=0.008)
    b.rbox(0.16, 0.20, -0.94, -0.56, 0.18, 0.32, MAT_BODY, DARK, r=0.03, f=0.008)
    b.rbox(0.42, 0.46, -0.94, -0.56, 0.18, 0.32, MAT_BODY, DARK, r=0.03, f=0.008)
    b.rbox(0.25, 0.37, -0.82, -0.66, 0.18, 0.25, MAT_BODY, WHITE, r=0.02, f=0.008)   # 锭

    # 控制：前门板 + 观察窗 + 状态条
    b.rbox(-0.24, 0.24, -0.68, -0.60, 0.30, 0.84, MAT_BODY, WHITE, r=0.05, f=0.010)
    b.rbox(-0.12, 0.12, -0.73, -0.67, 0.46, 0.66, MAT_BODY, DARK, r=0.03, f=0.008)   # 观察窗（深色）
    b.rbox(-0.12, 0.12, -0.72, -0.67, 0.72, 0.75, MAT_BODY, YELLOW, r=0.01, f=0.0)   # 状态条（小面积）

    # 排烟：烟囱（后右）+ 底座法兰 + 顶口
    b.lathe([(0.17, 0.92), (0.17, 1.02)], 0.46, 0.46, MAT_BODY, DARK)
    b.lathe([(0.10, 1.00), (0.10, 2.45)], 0.46, 0.46, MAT_BODY, WHITE)
    b.lathe([(0.13, 2.42), (0.13, 2.50)], 0.46, 0.46, MAT_BODY, DARK)

    # 裸露管线（锈蚀管，左后）
    b.tube([(-0.64, 0.34, 0.20), (-0.72, 0.34, 0.60), (-0.72, 0.34, 1.28)], 0.028,
           mat=MAT_RUST, col=WHITE, detail=True)


def build_assembler(b):
    """组装机 3×3。"""
    # 底座
    b.rbox(-1.40, 1.40, -1.40, 1.40, 0.0, 0.12, MAT_RUST, RUST, r=0.08, f=0.02)

    # 模块 B（主体）：机柜，下宽上收，圆角竖棱
    b.rloft([(0.12, 2.00, 1.80, 0.12), (1.70, 2.00, 1.80, 0.12), (1.78, 1.94, 1.74, 0.10)],
            0, 0, MAT_BODY, WHITE)
    b.rbox(-1.04, 1.04, -0.92, 0.92, 1.78, 1.84, MAT_BODY, DARK, r=0.05, f=0.012)       # 台面盖板

    # 前面板：屏（深色）+ 状态条（唯一黄色）
    b.rbox(-0.52, 0.52, -0.97, -0.90, 1.18, 1.56, MAT_BODY, DARK, r=0.04, f=0.010)
    b.rbox(-0.52, 0.52, -0.96, -0.90, 1.08, 1.11, MAT_BODY, YELLOW, r=0.01, f=0.0)

    # 模块 B2：机械臂（立柱 + 大臂 + 小臂 + 夹爪）
    b.lathe([(0.26, 1.84), (0.22, 2.10)], 0.0, 0.05, MAT_BODY, DARK)                  # 转台
    b.ball((0.0, 0.05, 2.22), 0.13, MAT_BODY, DARK)                                   # 肩
    b.tube([(0.0, 0.05, 2.22), (0.55, 0.05, 2.85)], 0.085, mat=MAT_BODY, col=WHITE, detail=False)
    b.ball((0.55, 0.05, 2.85), 0.10, MAT_BODY, DARK)                                  # 肘
    b.tube([(0.55, 0.05, 2.85), (0.78, -0.32, 2.10)], 0.07, mat=MAT_BODY, col=WHITE, detail=False)
    b.ball((0.78, -0.32, 2.10), 0.07, MAT_BODY, DARK)                                 # 腕
    b.rbox(0.74, 0.82, -0.36, -0.28, 1.94, 2.06, MAT_BODY, DARK, r=0.02, f=0.006)      # 夹爪本体
    b.rbox(0.71, 0.74, -0.37, -0.27, 1.84, 1.96, MAT_BODY, DARK, r=0.01, f=0.0)        # 指 1
    b.rbox(0.82, 0.85, -0.37, -0.27, 1.84, 1.96, MAT_BODY, DARK, r=0.01, f=0.0)        # 指 2

    # 模块 A：进料（左侧高位滑槽，朝向机柜）
    b.rbox(-1.44, -0.98, -0.40, 0.40, 0.96, 1.00, MAT_BODY, DARK, r=0.02, f=0.006)
    b.rbox(-1.44, -0.98, -0.42, -0.38, 1.00, 1.10, MAT_BODY, DARK, r=0.02, f=0.006)
    b.rbox(-1.44, -0.98, 0.38, 0.42, 1.00, 1.10, MAT_BODY, DARK, r=0.02, f=0.006)
    b.rbox(-1.36, -1.16, -0.22, 0.22, 1.00, 1.10, MAT_BODY, WHITE, r=0.02, f=0.008)     # 待加工件

    # 模块 C：出料（右侧低位滑槽）
    b.rbox(0.98, 1.44, -0.40, 0.40, 0.46, 0.50, MAT_BODY, DARK, r=0.02, f=0.006)
    b.rbox(0.98, 1.44, -0.42, -0.38, 0.50, 0.58, MAT_BODY, DARK, r=0.02, f=0.006)
    b.rbox(0.98, 1.44, 0.38, 0.42, 0.50, 0.58, MAT_BODY, DARK, r=0.02, f=0.006)
    b.rbox(1.18, 1.34, -0.22, 0.22, 0.50, 0.60, MAT_BODY, WHITE, r=0.02, f=0.008)     # 成品
    b.rbox(1.22, 1.30, -0.10, 0.10, 0.12, 0.46, MAT_RUST, RUST, r=0.02, f=0.006)     # 出料支柱

    # 裸露管线（后侧电缆管，锈蚀金属）
    b.tube([(-0.70, 0.98, 0.14), (-0.70, 0.98, 1.60), (-0.40, 1.00, 1.84)], 0.035,
           mat=MAT_RUST, col=WHITE, detail=True)


# id → (footprint_w, footprint_h, 中文名, 构建函数)
MACHINES = {
    "furnace": (2, 2, "熔炉", build_furnace),
    "assembler": (3, 3, "组装机", build_assembler),
}
