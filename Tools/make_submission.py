# -*- coding: utf-8 -*-
"""生成《归零者》参赛报名与作品提交（个人赛·策划）填写稿：docx + md。"""
import os
from docx import Document
from docx.shared import Pt, Cm, RGBColor
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.enum.table import WD_TABLE_ALIGNMENT
from docx.oxml.ns import qn
from docx.oxml import OxmlElement

OUT_DIR = r"E:\gameset\交付"
DOCX = os.path.join(OUT_DIR, "归零者_参赛报名与作品提交.docx")
MD = os.path.join(OUT_DIR, "归零者_逐项填写文本.md")

# ----------------------------------------------------------------------------
# 内容
# ----------------------------------------------------------------------------
TITLE = "大赛报名与作品提交"
SUB = "个人赛 · 策划岗位"

F_NAME = "归零者"

F_BRIEF = """《归零者》是一款第一人称 3D 大型自动化工厂游戏，核心循环是「采集 → 建造 → 自动化 → 爬科技 → 扩张」。

玩家扮演被「归零者」文明留在原始行星上的一具脆弱壳体：从白色房间的培养舱里醒来，乘电梯深入地底，在机器与管道之间打通第一条产线；随着科技树推进，把手工搬运逐步换成传送带、管道物流与自动防御，最终重新点亮发射井、登上轨道平台，完成宇宙的重启。

想达成的目标：做一款「不会被单一玩法卡住进度」的自动化游戏。既要有《异星工厂》《格雷科技》式的产线深度与后期规模，又不像传统自动化那样把玩家焊死在一条线上——前期保留《森林》式的生存压力，后期用科技解锁替代配方与生产加速，主动去掉挂机与重复作业。

主要成果和亮点：
① 已完成 S0–S44 全部阶段，形成可玩的内容闭环并成功打包（Windows 单机，双击即玩，含开始界面与种子化世界）；
② 架构做到「模拟与渲染分离」：7 个 C++ 模块，其中模拟核心是引擎无关的纯 C++（10 Hz 定步长、机器不是 Actor、不逐帧 Tick），由 CMake 单测覆盖；存档采用区块差分 + CRC32 + 三份备份；
③ 性能已实测：1000 台机器同屏 1080p 灰盒 217 fps，接入 4K 高清材质后仍有 151 fps，为真实资产留出余量；
④ 开场演出完成：培养舱 → 电梯 → 地底隧道 → 火箭点火升空 → 空间站对接；
⑤ 20+ 篇设计文档（世界观、核心玩法、系统、内容规划、技术方案、生产计划、风险与质量）与实现逐条对应，可随作品一并提交。"""

F_BG = """开发时间：2026 年 11 月 15 日首个提交（S0 工程基线）起持续开发至今，仓库累计 144 次提交，按 S / E 系列阶段推进（S0–S44 内容主线，E 系列环境与素材）。

创作背景：个人独立项目。出发点是做一款自己长期想玩的自动化游戏——市面上的自动化游戏要么在中期把玩家锁进一条固定产线，要么靠堆配方拉长时长；本项目想用「科技解锁 + 产线自由度」替代「重复劳动」，并把规模感（太空、轨道平台、巨构）写进设计而不是后期补丁。

本次提交的是持续开发中的可玩 Demo（打包版本 S44，2026-11-22；P1 内容闭环已完成，P1.5 质量门进行中），不是最终成品；由此保留的已知问题见附件《P1 已知问题清单》。"""

F_RUN = """① 网盘下载（无需登录即可查看）：【待填：网盘链接】
② 解压后双击「开始游戏.bat」进入开始界面（默认窗口 1600×900）；点「开始游戏」会载入最近存档，无存档则用随机种子新建世界（界面不显示种子，可用 -worldseed=12345 钉死）。
   也可双击「开始游戏-无菜单.bat」，或运行 World\\Binaries\\Win64\\World.exe -nomenu，跳过开始界面直接进游戏。
③ 操作：WASD 移动，E 交互，Esc 关闭菜单 / 进入世界；控制台命令 world.seed、world.newgame <n>、world.startscreen 1。
④ 环境：Windows 10/11 x64 + 独立显卡；首次启动会做材质编译，约 1–3 分钟属正常。
⑤ 试玩路线与已知问题见附件《P1 试玩指南》《P1 已知问题清单》。"""

F_DONE = """独立完成。

从设计、程序、美术管线到打包分发全部由本人一人完成，过程中只把 AI 当作编码与文档助手（详见第 5 区）。简述过程：

① 设计先行：先写 20+ 篇设计文档锁定世界观、核心玩法与「明确不做什么」清单，再用《12 分阶段执行计划》把工作拆成带验收出口的小阶段，避免范围膨胀。
② 工程底座：S0 工程基线 → S1 数据表与校验器 → S2–S4 纯 C++ 模拟核心（CMake + ctest）→ S5 起 7 个 UE 模块接入；模拟与渲染分离，机器不是 Actor、不逐帧 Tick，传送带用 0–1000 定点进度。
③ 内容闭环：S6–S8 做出「采矿 → 产线 → 研究 → 布防」的可玩闭环与存档系统，随后 S10 系列补视觉与中文化 UI。
④ 视觉与叙事：E 系列做地形、植被、水体、大气、高清材质与 LOD；自研原创 UI；完成主角接入与开场序列（培养舱 → 电梯 → 地底隧道 → 火箭发射 → 空间站对接）。
⑤ 打包与验收：S44 用 BuildCookRun 出 Windows 包，每个阶段都留 world.selfcheck / ctest / 性能基准的验收记录与完成报告。"""

F_ASSET = """一、贴图与材质
· Poly Haven（CC0）：森林地表、草地岩石、沙、岩面、锈蚀金属、金属板、沥青、红砖等；运行时用 4K，8K 源保留。
· ambientCG（CC0）：Metal009 拉丝钢等金属贴图。
· Poliigon（免费区 / 已购授权）：少量高清材质，仅在本项目内使用，不再二次分发。
· 环境光照：Poly Haven HDRI（完整清单见策划案附录）。

二、模型
· 主角高模：Tripo AI 图像生成（详见下方 AI 使用说明）；重拓扑、烘焙、绑骨、蒙皮与动画、语义拆件全部在 Blender 本地完成。
· 机器、道具、场景构件：本人在 Blender 中程序化建模 / 修改（含 LOD、碰撞、UV、母材质），未使用第三方付费模型包。

三、第三方代码（均未直接复制源码，采用方式为「参考结构 / 借鉴思路」）
· NanceDevDiaries/ThumbnailToTextureTool（Apache-2.0）：借鉴编辑器期把资产缩略图导出为 UTexture2D 的做法，用于物品栏图标。
· ryanjon2040/AgoraStaticMeshThumbnailRenderer（MIT）：参考 UThumbnailRenderer 子类写法。
· Auburn/FastNoiseLite（MIT）：仅作备用噪声库参考，最终未引入（会破坏存档校验和）。
· LOD、矿脉、可拖动窗口、工厂游戏架构：未找到许可干净且可直接复制的实现，只作架构参考，代码全部自写。

四、字体与音频
· 字体：系统黑体 / 思源黑体（SIL OFL 1.1）【提交前请确认最终使用的字体与授权】。
· 音频：以引擎内置 MetaSounds 与自制音效为主【提交前请补齐实际使用的音效包来源】。"""

F_AI = """本作品把 AI 当作「编码与文档助手」，所有产出都经过本人阅读、修改与验收，玩法与设计判断由本人完成。

1. 大语言模型（Claude / DeepSeek 等，通过编辑器与自建 Agent 工具链调用）
   用途：C++ / Python / Blender 脚本的编写与重构、阶段文档与完成报告起草、报错定位与方案对比、把设计文档与实现逐条对齐。
   边界：不生成玩法设计结论；代码合入前必须过 ctest + world.selfcheck + 手动试玩；每份阶段报告都记录「AI 参与了什么、验证结果是什么」。

2. Tripo AI（3D 生成，官方网页 / 插件）
   用途：主角高模基模（image_to_model，约 55 积分）。
   未使用其绑定 / 拆分服务：重拓扑（QuadriFlow）、烘焙、绑骨、距离权重、动画与语义拆件均在 Blender 本地完成。
   范围：人物是本作唯一由 AI 生成的资产类别；机器、场景、UI 与全部代码不含 AI 生成的美术资产。

3. 图像生成（Flux 等）
   用途：仅生成 T-pose 参考图辅助建模，不直接进入游戏。

4. 未使用 AI 生成的部分：核心玩法与数值设计、科技树结构、关卡与开场序列分镜、全部游戏内中文文案（本人撰写）。"""

ATTACH = [
    ("附件 1", "《归零者》可玩版本（Windows x64，解压即玩，S44 打包版）",
     "整包解压约 6.7 GB，压缩后仍超出单文件上限，走网盘链接（无需登录可查看）"),
    ("附件 2", "《归零者》策划案 PDF",
     "20+ 篇设计文档：世界观与叙事、核心玩法、游戏系统、内容规划、技术方案、生产计划、风险与质量、太空扩展等"),
    ("附件 3", "试玩材料",
     "《P1 试玩指南》《P1 已知问题清单》《P1 试玩记录表》"),
    ("附件 4", "作品集截图（第 3–8 页）",
     "开场序列、产线、地道隧道、火箭发射、轨道平台等关键画面"),
]

TODO = [
    "网盘链接：附件 1 的可下载地址（务必设为无需登录即可查看）。",
    "GitHub Releases 地址：当前仓库没有配置 remote，若要用 GitHub 分发需要先建仓库并打 tag。",
    "包体大小：dist/Windows 现在整包 6.7 GB，提交前确认能否精简到 3 GB 左右再压缩上传。",
    "字体与音效授权：第 5 区里标了【提交前请确认】的两处需要你核对实际使用的资源。",
    "个人信息：表单本身还要填姓名、联系方式、学校/单位等，这部分我不代填。",
]

# ----------------------------------------------------------------------------
# docx helpers
# ----------------------------------------------------------------------------
FONT = "微软雅黑"


def set_font(run, name=FONT, size=None, bold=None, color=None):
    run.font.name = name
    run._element.rPr.rFonts.set(qn("w:eastAsia"), name)
    if size:
        run.font.size = Pt(size)
    if bold is not None:
        run.font.bold = bold
    if color:
        run.font.color.rgb = RGBColor(*color)


def shade(cell_or_par, hex_fill):
    el = OxmlElement("w:shd")
    el.set(qn("w:val"), "clear")
    el.set(qn("w:color"), "auto")
    el.set(qn("w:fill"), hex_fill)
    tcpr = cell_or_par._tc.get_or_add_tcPr() if hasattr(cell_or_par, "_tc") else cell_or_par._p.get_or_add_pPr()
    tcpr.append(el)


def cell_borders(cell, color="D9D9D9", sz=6):
    tcPr = cell._tc.get_or_add_tcPr()
    borders = OxmlElement("w:tcBorders")
    for edge in ("top", "left", "bottom", "right"):
        e = OxmlElement(f"w:{edge}")
        e.set(qn("w:val"), "single")
        e.set(qn("w:sz"), str(sz))
        e.set(qn("w:color"), color)
        borders.append(e)
    tcPr.append(borders)


def para(doc_or_cell, text="", size=10.5, bold=False, color=None, space_after=4,
         align=None, indent=None, first_line=None, line=1.45):
    p = doc_or_cell.add_paragraph()
    pf = p.paragraph_format
    pf.space_after = Pt(space_after)
    pf.space_before = Pt(0)
    pf.line_spacing = line
    if indent is not None:
        pf.left_indent = Cm(indent)
    if first_line is not None:
        pf.first_line_indent = Cm(first_line)
    if align:
        p.alignment = align
    if text:
        r = p.add_run(text)
        set_font(r, size=size, bold=bold, color=color)
    return p


def multiline(doc_or_cell, text, size=10.5, color=None, space_after=4, indent=None, line=1.5):
    first = True
    for ln in text.split("\n"):
        p = para(doc_or_cell, ln, size=size, color=color, space_after=space_after,
                 indent=indent, line=line)
        first = False
    return p


def boxed_answer(doc, text, fill="FAFAFA"):
    """一个带边框浅底的表，用来装答案。"""
    t = doc.add_table(rows=1, cols=1)
    t.alignment = WD_TABLE_ALIGNMENT.CENTER
    t.autofit = False
    t.columns[0].width = Cm(16.5)
    cell = t.cell(0, 0)
    cell.width = Cm(16.5)
    shade(cell, fill)
    cell_borders(cell)
    try:
        t.rows[0].allow_break_across_pages = len(text) > 700
    except Exception:
        pass
    cell.paragraphs[0].text = ""
    first = True
    for ln in text.split("\n"):
        p = cell.paragraphs[0] if first else cell.add_paragraph()
        first = False
        pf = p.paragraph_format
        pf.space_after = Pt(2)
        pf.space_before = Pt(0)
        pf.line_spacing = 1.45
        r = p.add_run(ln)
        set_font(r, size=10)
    doc.add_paragraph().paragraph_format.space_after = Pt(2)


def section_head(doc, num, title):
    p = doc.add_paragraph()
    pf = p.paragraph_format
    pf.space_before = Pt(16)
    pf.space_after = Pt(6)
    r = p.add_run(f"{num}  ")
    set_font(r, size=13, bold=True, color=(0x8C, 0x8C, 0x8C))
    r = p.add_run(title)
    set_font(r, size=13, bold=True, color=(0x1F, 0x1F, 0x1F))
    p.paragraph_format.keep_with_next = True
    # 底部细线
    pPr = p._p.get_or_add_pPr()
    pbdr = OxmlElement("w:pBdr")
    bottom = OxmlElement("w:bottom")
    bottom.set(qn("w:val"), "single")
    bottom.set(qn("w:sz"), "6")
    bottom.set(qn("w:space"), "2")
    bottom.set(qn("w:color"), "BFBFBF")
    pbdr.append(bottom)
    pPr.append(pbdr)


def field_label(doc, text, hint=None):
    p = para(doc, "", space_after=1)
    r = p.add_run(text)
    set_font(r, size=10.5, bold=True, color=(0x33, 0x33, 0x33))
    p.paragraph_format.keep_with_next = True
    if hint:
        p2 = para(doc, hint, size=8.5, color=(0x99, 0x99, 0x99), space_after=3)
        p2.paragraph_format.keep_with_next = True
    return p


# ----------------------------------------------------------------------------
# 生成 docx
# ----------------------------------------------------------------------------
def build_docx():
    doc = Document()
    st = doc.styles["Normal"]
    st.font.name = FONT
    st.element.rPr.rFonts.set(qn("w:eastAsia"), FONT)
    st.font.size = Pt(10.5)

    sec = doc.sections[0]
    sec.top_margin = Cm(2.0)
    sec.bottom_margin = Cm(2.0)
    sec.left_margin = Cm(2.2)
    sec.right_margin = Cm(2.2)

    # 抬头
    para(doc, "← 个人中心", size=9, color=(0x8C, 0x8C, 0x8C), space_after=2)
    p = para(doc, TITLE, size=22, bold=True, color=(0x1A, 0x1A, 0x1A), space_after=2)
    para(doc, "选择个人赛或团队赛，填写作品与成员信息。", size=10, color=(0x66, 0x66, 0x66), space_after=2)
    para(doc, f"填写稿：{SUB}　｜　作品名称：{F_NAME}",
         size=9, color=(0x59, 0x59, 0x99), space_after=2)
    para(doc, "说明：本文件按网页表单原结构整理，灰色小字为表单自带提示；可直接把每个方框里的文字粘贴到网页对应输入框，"
              "也可打印后作为作品说明留档。",
         size=8.5, color=(0x99, 0x99, 0x99), space_after=10)

    # ---- 1 参赛形式
    section_head(doc, "1", "参赛形式")
    para(doc, "先选个人赛还是团队赛，下面会显示需要提交什么。",
         size=9, color=(0x99, 0x99, 0x99), space_after=6)

    t = doc.add_table(rows=2, cols=1)
    t.autofit = False
    t.columns[0].width = Cm(16.5)
    for i, (label, sub, chosen) in enumerate([
        ("个人赛", "按策划、美术、程序岗位投递本人作品", True),
        ("团队赛", "2–3 人组队，提交共同完成的作品", False),
    ]):
        c = t.cell(i, 0)
        c.width = Cm(16.5)
        shade(c, "F2F7FF" if chosen else "FFFFFF")
        cell_borders(c, color="B9C6E8" if chosen else "DDDDDD", sz=8 if chosen else 4)
        c.paragraphs[0].text = ""
        p0 = c.paragraphs[0]
        p0.paragraph_format.space_after = Pt(1)
        r = p0.add_run(("■ " if chosen else "□ ") + label)
        set_font(r, size=11, bold=True, color=(0x1A, 0x2E, 0x6B) if chosen else (0x66, 0x66, 0x66))
        if chosen:
            r2 = p0.add_run("　← 已选")
            set_font(r2, size=8.5, color=(0x2F, 0x6F, 0xD0))
        p1 = c.add_paragraph()
        p1.paragraph_format.space_after = Pt(3)
        r = p1.add_run(sub)
        set_font(r, size=8.5, color=(0x88, 0x88, 0x88))
    doc.add_paragraph().paragraph_format.space_after = Pt(2)

    field_label(doc, "参赛岗位")
    p = para(doc, "", space_after=2)
    for txt, on in (("策划", True), ("美术", False), ("程序", False)):
        r = p.add_run(("■ " if on else "□ ") + txt + "　　")
        set_font(r, size=11, bold=on, color=(0x1A, 0x2E, 0x6B) if on else (0x77, 0x77, 0x77))
    para(doc, "独立完成完整游戏 demo 的，选择最希望被评分的岗位，并在作品说明里写明其他部分的完成情况。",
         size=8.5, color=(0x99, 0x99, 0x99), space_after=4)
    boxed_answer(doc, "已选：策划。\n"
                      "本作从设计、程序、美术管线到打包分发均由本人独立完成；第 4 区写明了全部模块的完成情况，"
                      "便于评委在看到策划材料之外了解实现程度。", fill="F7F9FC")

    # ---- 2 作品信息
    section_head(doc, "2", "作品信息")

    field_label(doc, "作品名称")
    boxed_answer(doc, F_NAME)

    field_label(doc, "作品简介", "作品是什么、想达成什么目标、主要成果和亮点（至少 20 字）")
    boxed_answer(doc, F_BRIEF)

    field_label(doc, "完成时间与创作背景（选填）",
                "作品请写明大致完成时间和背景（课程作业、比赛、个人项目等）；完善后投递的，请说明本次更新了什么。")
    boxed_answer(doc, F_BG)

    field_label(doc, "查看或运行方式", "如：打开链接 / 网盘地址 + 解压后怎么跑 / 需要什么环境")
    boxed_answer(doc, F_RUN)

    # ---- 3 作品材料
    section_head(doc, "3", "作品材料")
    para(doc, "上传压缩包和链接至少提供一项。文件 ≤ 49MB（pdf / doc / docx / ppt / pptx / xls / jpg），"
              "更大的文件、视频和作品集请提供链接。",
         size=9, color=(0x99, 0x99, 0x99), space_after=6)

    t = doc.add_table(rows=1, cols=3)
    t.style = "Table Grid"
    t.autofit = False
    hdr = t.rows[0].cells
    for i, h in enumerate(("项", "内容", "说明")):
        hdr[i].text = ""
        p0 = hdr[i].paragraphs[0]
        p0.paragraph_format.space_after = Pt(2)
        r = p0.add_run(h)
        set_font(r, size=9.5, bold=True)
        shade(hdr[i], "F2F2F2")
    for a, b, c in ATTACH:
        cells = t.add_row().cells
        for i, v in enumerate((a, b, c)):
            cells[i].text = ""
            p0 = cells[i].paragraphs[0]
            p0.paragraph_format.space_after = Pt(2)
            p0.paragraph_format.line_spacing = 1.3
            r = p0.add_run(v)
            set_font(r, size=9)
    widths = (Cm(2.2), Cm(5.6), Cm(8.7))
    for i, w in enumerate(widths):
        t.columns[i].width = w
    for row in t.rows:
        for i, w in enumerate(widths):
            row.cells[i].width = w
    doc.add_paragraph().paragraph_format.space_after = Pt(2)

    # ---- 4 本人完成的内容
    section_head(doc, "4", "本人完成的内容")
    field_label(doc, "本人负责和完成的部分",
                "独立完成的写「独立完成」并简述过程；作品来自过往团队项目的，请写明你在其中负责的部分。")
    boxed_answer(doc, F_DONE)

    # ---- 5 素材来源与 AI 使用说明
    section_head(doc, "5", "素材来源与 AI 使用说明")
    para(doc, "使用了公共素材、第三方代码或 AI 生成内容的，请如实说明；未说明且经核查属实的，取消参赛或获奖资格。",
         size=9, color=(0x99, 0x99, 0x99), space_after=6)

    field_label(doc, "公共素材 / 第三方代码 / 音效来源",
                "如素材商店资源、开源代码、字体、音乐音效等，注明来源和使用范围（没有可留空）")
    boxed_answer(doc, F_ASSET)

    field_label(doc, "AI 工具使用说明")
    boxed_answer(doc, F_AI)

    # ---- 页脚声明
    p = doc.add_paragraph()
    p.paragraph_format.space_before = Pt(18)
    r = p.add_run("截止前可多次更新，以最后一次有效提交为准。")
    set_font(r, size=9, color=(0x8C, 0x8C, 0x8C))

    os.makedirs(OUT_DIR, exist_ok=True)
    doc.save(DOCX)
    print("saved", DOCX)


# ----------------------------------------------------------------------------
# 生成 md
# ----------------------------------------------------------------------------
def build_md():
    L = []
    A = L.append
    A(f"# {TITLE} · 填写稿")
    A("")
    A(f"> {SUB}　｜　作品名称：**{F_NAME}**")
    A("> 直接复制每个「填写」代码块里的内容，粘进网页表单对应输入框即可。")
    A("")
    A("---")
    A("")
    A("## 1 参赛形式")
    A("")
    A("| 项 | 选择 |")
    A("|---|---|")
    A("| 参赛形式 | **■ 个人赛**　□ 团队赛 |")
    A("| 参赛岗位 | **■ 策划**　□ 美术　□ 程序 |")
    A("")
    A("> 表单提示：独立完成完整游戏 demo 的，选择最希望被评分的岗位，并在作品说明里写明其他部分的完成情况。")
    A("")
    A("---")
    A("")
    A("## 2 作品信息")
    A("")
    A("### 作品名称")
    A("```text")
    A(F_NAME)
    A("```")
    A("")
    A("### 作品简介（≥20 字）")
    A("```text")
    A(F_BRIEF)
    A("```")
    A("")
    A("### 完成时间与创作背景（选填）")
    A("```text")
    A(F_BG)
    A("```")
    A("")
    A("### 查看或运行方式")
    A("```text")
    A(F_RUN)
    A("```")
    A("")
    A("---")
    A("")
    A("## 3 作品材料")
    A("")
    A("> 表单提示：上传压缩包和链接至少提供一项。文件 ≤ 49MB（pdf / doc / docx / ppt / pptx / xls / jpg），"
      "更大的文件、视频和作品集请提供链接。")
    A("")
    A("| 项 | 内容 | 说明 |")
    A("|---|---|---|")
    for a, b, c in ATTACH:
        A(f"| {a} | {b} | {c} |")
    A("")
    A("---")
    A("")
    A("## 4 本人完成的内容")
    A("")
    A("### 本人负责和完成的部分")
    A("```text")
    A(F_DONE)
    A("```")
    A("")
    A("---")
    A("")
    A("## 5 素材来源与 AI 使用说明")
    A("")
    A("### 公共素材 / 第三方代码 / 音效来源")
    A("```text")
    A(F_ASSET)
    A("```")
    A("")
    A("### AI 工具使用说明")
    A("```text")
    A(F_AI)
    A("```")
    A("")
    A("---")
    A("")
    A("## 提交前还需要你补的事项")
    A("")
    for i, t in enumerate(TODO, 1):
        A(f"{i}. {t}")
    A("")
    os.makedirs(OUT_DIR, exist_ok=True)
    with open(MD, "w", encoding="utf-8") as f:
        f.write("\n".join(L))
    print("saved", MD)


if __name__ == "__main__":
    build_docx()
    build_md()
