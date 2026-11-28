# -*- coding: utf-8 -*-
# 生成 /Game/Art/Materials/M_GoldOutline：后处理平面金色描边（CustomStencil 八邻域边缘检测）。
#
# 原理：高亮壳网格以 CustomDepth 模板值 1 写入 CustomStencil，但不画进主通道（bRenderInMainPass=false）。
#       后处理在屏幕上对每个像素取 8 个 PX 像素偏移的模板样本，像素自身不在模板内、邻域在模板内，
#       则为轮廓边缘，按 OutlineColor 平涂金色（不发光、不加法混合）。
#
# 运行（无界面，生成后保存资产）：
#   "D:\ue\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "E:\gameset\World.uproject" ^
#       -ExecCmds="py E:/gameset/Tools/make_gold_outline_material.py; quit" -unattended -nosplash -nosound
import unreal

PKG = "/Game/Art/Materials"
NAME = "M_GoldOutline"
FULL = PKG + "/" + NAME
GOLD = unreal.LinearColor(1.0, 0.78, 0.22, 1.0)
PX = 2.0  # 描边外扩半径（像素）

if unreal.EditorAssetLibrary.does_asset_exist(FULL):
    unreal.EditorAssetLibrary.delete_asset(FULL)

tools = unreal.AssetToolsHelpers.get_asset_tools()
mat = tools.create_asset(NAME, PKG, unreal.Material, unreal.MaterialFactoryNew())
mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)
# blendable_location 不设置：Material.cpp:1199 默认即 BL_SceneColorAfterTonemapping（色调映射之后叠加）。

mel = unreal.MaterialEditingLibrary


def make(cls, x, y):
    return mel.create_material_expression(mat, cls, x, y)


def link(a, b, b_input, a_output=""):
    mel.connect_material_expressions(a, a_output, b, b_input)


def const(value, x, y):
    c = make(unreal.MaterialExpressionConstant, x, y)
    c.set_editor_property("r", float(value))
    return c


def mul(a, b, x, y):
    m = make(unreal.MaterialExpressionMultiply, x, y)
    link(a, m, "A")
    link(b, m, "B")
    return m


def add(a, b, x, y):
    s = make(unreal.MaterialExpressionAdd, x, y)
    link(a, s, "A")
    link(b, s, "B")
    return s


def maxn(a, b, x, y):
    m = make(unreal.MaterialExpressionMax, x, y)
    link(a, m, "A")
    link(b, m, "B")
    return m


# 视口 UV、像素尺寸
tc = make(unreal.MaterialExpressionTextureCoordinate, -1400, 0)
texel = make(unreal.MaterialExpressionSceneTexelSize, -1400, 260)


def stencil_at(uv_node, x, y):
    """CustomStencil 采样，归一化到 0/1（模板值 1 -> 1.0）。"""
    tex = make(unreal.MaterialExpressionSceneTexture, x, y)
    tex.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_CUSTOM_STENCIL)
    if uv_node is not None:
        link(uv_node, tex, "Coordinates")
    return mul(tex, const(255.0, x, y + 80), x + 240, y)


center = stencil_at(None, -700, -420)

# 8 个方向，半径 PX 像素（UV 偏移 = TexelSize * PX * 方向）
DIRS = [(1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)]
neighbor = None
for i, (dx, dy) in enumerate(DIRS):
    col_y = -900 + i * 180
    c2 = make(unreal.MaterialExpressionConstant2Vector, -1400, col_y + 360)
    c2.set_editor_property("r", dx * PX)
    c2.set_editor_property("g", dy * PX)
    off = mul(texel, c2, -1200, col_y + 360)
    uv = add(tc, off, -1000, col_y + 360)
    s = stencil_at(uv, -700, col_y + 360)
    neighbor = s if neighbor is None else maxn(neighbor, s, -300, col_y + 360 + i * 10)

# edge = saturate(邻域最大模板 - 中心模板)：中心在外、邻域在内 -> 边缘
diff = make(unreal.MaterialExpressionSubtract, 200, -200)
link(neighbor, diff, "A")
link(center, diff, "B")
# 钳制到 [0,1]：用 Max/Min 代替 Saturate（Saturate 的 Input 在本脚本里连接失败）
edge_pos = maxn(diff, const(0.0, 360, -120), 420, -200)
edge = make(unreal.MaterialExpressionMin, 560, -200)
link(edge_pos, edge, "A")
link(const(1.0, 560, -120), edge, "B")

strength = make(unreal.MaterialExpressionScalarParameter, 420, 60)
strength.set_editor_property("parameter_name", "OutlineStrength")
strength.set_editor_property("default_value", 1.0)
alpha = mul(edge, strength, 640, -120)

color = make(unreal.MaterialExpressionVectorParameter, 420, 240)
color.set_editor_property("parameter_name", "OutlineColor")
color.set_editor_property("default_value", GOLD)

scene = make(unreal.MaterialExpressionSceneTexture, 420, -460)
# PP 材质的场景颜色必须用 PostProcessInput0（PPI_SceneColor 在 PP 域会编译失败）
scene.set_editor_property("scene_texture_id", unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
link(tc, scene, "Coordinates")

# 场景色（PostProcessInput0）与金色都截成 RGB float3，避免 float4/float3 算术错误
def rgb(expr, x, y):
    m = make(unreal.MaterialExpressionComponentMask, x, y)
    m.set_editor_property("r", True)
    m.set_editor_property("g", True)
    m.set_editor_property("b", True)
    m.set_editor_property("a", False)
    link(expr, m, "")  # 单输入节点：空字符串 = 第一个输入脚（Input 名连接会失败）
    return m


scene_rgb = rgb(scene, 640, -460)
color_rgb = rgb(color, 640, 240)

lerp = make(unreal.MaterialExpressionLinearInterpolate, 860, -200)
link(scene_rgb, lerp, "A")
link(color_rgb, lerp, "B")
link(alpha, lerp, "Alpha")

mel.connect_material_property(lerp, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
mel.layout_material_expressions(mat)
mel.recompile_material(mat)
unreal.EditorAssetLibrary.save_loaded_asset(mat)
unreal.log("[GoldOutline] created " + FULL)
