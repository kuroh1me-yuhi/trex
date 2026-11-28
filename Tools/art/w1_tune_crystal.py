# -*- coding: utf-8 -*-
"""W1 收尾：把水晶自发光压暗（第一次渲染实测偏「浅蓝塑料」，不是「深色晶体」）。

只改两个 MI 的参数，不动材质图：
  GemColor  -> 更暗的宝石底色（×0.06 之后几乎是黑的）
  Glow      -> 1.10（青）/ 0.85（紫）：自发光只做「阴影里还能认出这是水晶」，不能把石头点成灯
"""
import unreal

MI_DIR = "/Game/Environment/Materials/Instances"
MEL = unreal.MaterialEditingLibrary

JOBS = [
    ("MI_CrystalGlow_Cyan", (0.06, 0.60, 0.68, 1.0), 0.10),
    ("MI_CrystalGlow_Violet", (0.52, 0.14, 0.86, 1.0), 0.08),
]

for name, color, glow in JOBS:
    mi = unreal.load_asset(MI_DIR + "/" + name)
    if mi is None:
        unreal.log_warning("[W1] missing " + name)
        continue
    MEL.set_material_instance_vector_parameter_value(mi, "GemColor", unreal.LinearColor(*color))
    MEL.set_material_instance_scalar_parameter_value(mi, "Glow", glow)
    unreal.EditorAssetLibrary.save_asset(MI_DIR + "/" + name)
    unreal.log("[W1] %s -> %s glow=%.2f" % (name, color, glow))
unreal.log("[W1] crystal glow tuned")
