# -*- coding: utf-8 -*-
"""把 make_submission 的内容用 PIL 近似排成 A4 预览图（仅用于快速目检，非 Word 渲染）。"""
import os
import sys
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_submission as M

DPI = 200
PT = DPI / 72.0
CM = DPI / 2.54
W, H = int(21.0 * CM), int(29.7 * CM)
ML = int(2.2 * CM)
MT = int(2.0 * CM)
TW = int(16.5 * CM)

FONT_R = r"C:\Windows\Fonts\msyh.ttc"
FONT_B = r"C:\Windows\Fonts\msyhbd.ttc"
_cache = {}


def F(size_pt, bold=False):
    key = (size_pt, bold)
    if key not in _cache:
        _cache[key] = ImageFont.truetype(FONT_B if bold else FONT_R, int(size_pt * PT))
    return _cache[key]


class Flow:
    def __init__(self):
        self.pages = []
        self.img = None
        self.d = None
        self.y = MT
        self.new_page()

    def new_page(self):
        self.img = Image.new("RGB", (W, H), "white")
        self.d = ImageDraw.Draw(self.img)
        self.pages.append(self.img)
        self.y = MT

    def need(self, h):
        if self.y + h > H - MT:
            self.new_page()

    def wrap(self, text, font, width):
        lines, cur = [], ""
        for ch in text:
            if ch == "\n":
                lines.append(cur)
                cur = ""
                continue
            trial = cur + ch
            if self.d.textlength(trial, font=font) <= width:
                cur = trial
            else:
                # 拉丁词尽量不拆
                cut = cur.rstrip()
                if cut and cut[-1].isascii() and ch.isascii() and " " in cut:
                    idx = cut.rfind(" ")
                    lines.append(cut[:idx])
                    cur = cut[idx + 1:] + ch
                else:
                    lines.append(cur)
                    cur = ch
        if cur:
            lines.append(cur)
        return lines or [""]

    def text(self, s, size=10.5, bold=False, color=(0, 0, 0), space_after=2,
             indent=0, line=1.45, width=None):
        font = F(size, bold)
        width = width or (TW - indent)
        lh = int(size * PT * line)
        for ln in self.wrap(s, font, width):
            self.need(lh)
            self.d.text((ML + indent, self.y), ln, font=font, fill=color)
            self.y += lh
        self.y += int(space_after * PT)

    def box(self, text, fill=(0xFA, 0xFA, 0xFA), size=10.0, line=1.45):
        font = F(size)
        lh = int(size * PT * line)
        lines = self.wrap(text, font, TW - 16)
        h = len(lines) * lh + 12
        self.need(h + 4)
        self.d.rounded_rectangle([ML, self.y, ML + TW, self.y + h], 6,
                                 fill=fill, outline=(0xD9, 0xD9, 0xD9), width=1)
        yy = self.y + 6
        for ln in lines:
            self.d.text((ML + 8, yy), ln, font=font, fill=(0x1A, 0x1A, 0x1A))
            yy += lh
        self.y += h + int(6 * PT)

    def rule(self, color=(0xBF, 0xBF, 0xBF)):
        self.need(10)
        self.d.line([ML, self.y, ML + TW, self.y], fill=color, width=1)
        self.y += 4

    def section(self, num, title):
        self.y += int(8 * PT)
        self.need(int(28 * PT))
        self.text(f"{num}  {title}", size=13, bold=True, color=(0x1A, 0x1A, 0x1A), space_after=4)
        self.rule()

    def label(self, s, hint=None):
        self.text(s, size=10.5, bold=True, color=(0x33, 0x33, 0x33), space_after=1)
        if hint:
            self.text(hint, size=8.5, color=(0x99, 0x99, 0x99), space_after=3)


def build():
    f = Flow()
    f.text("← 个人中心", size=9, color=(0x8C, 0x8C, 0x8C), space_after=1)
    f.text(M.TITLE, size=22, bold=True, space_after=2)
    f.text("选择个人赛或团队赛，填写作品与成员信息。", size=10, color=(0x66, 0x66, 0x66), space_after=1)
    f.text(f"填写稿：{M.SUB}　｜　作品名称：{M.F_NAME}", size=9, color=(0x59, 0x59, 0x99), space_after=8)

    f.section("1", "参赛形式")
    f.text("先选个人赛还是团队赛，下面会显示需要提交什么。", size=9, color=(0x99, 0x99, 0x99), space_after=4)
    for label, sub, on in [("个人赛", "按策划、美术、程序岗位投递本人作品", True),
                           ("团队赛", "2–3 人组队，提交共同完成的作品", False)]:
        h = int(34 * PT)
        f.need(h + 4)
        f.d.rounded_rectangle([ML, f.y, ML + TW, f.y + h], 6,
                              fill=(0xF2, 0xF7, 0xFF) if on else "white",
                              outline=(0xB9, 0xC6, 0xE8) if on else (0xDD, 0xDD, 0xDD), width=2 if on else 1)
        f.d.text((ML + 10, f.y + 4), ("■ " if on else "□ ") + label,
                 font=F(11, True), fill=(0x1A, 0x2E, 0x6B) if on else (0x66, 0x66, 0x66))
        if on:
            f.d.text((ML + 10 + int(11 * PT * 4), f.y + 8), "← 已选", font=F(8.5), fill=(0x2F, 0x6F, 0xD0))
        f.d.text((ML + 10, f.y + 4 + int(15 * PT)), sub, font=F(8.5), fill=(0x88, 0x88, 0x88))
        f.y += h + 4
    f.label("参赛岗位")
    f.text("■ 策划　　□ 美术　　□ 程序", size=11, bold=True, color=(0x1A, 0x2E, 0x6B), space_after=2)
    f.text("独立完成完整游戏 demo 的，选择最希望被评分的岗位，并在作品说明里写明其他部分的完成情况。",
           size=8.5, color=(0x99, 0x99, 0x99), space_after=3)
    f.box("已选：策划。\n本作从设计、程序、美术管线到打包分发均由本人独立完成；第 4 区写明了全部模块的完成情况，"
          "便于评委在看到策划材料之外了解实现程度。", fill=(0xF7, 0xF9, 0xFC))

    f.section("2", "作品信息")
    f.label("作品名称")
    f.box(M.F_NAME)
    f.label("作品简介", "作品是什么、想达成什么目标、主要成果和亮点（至少 20 字）")
    f.box(M.F_BRIEF)
    f.label("完成时间与创作背景（选填）",
            "作品请写明大致完成时间和背景（课程作业、比赛、个人项目等）；完善后投递的，请说明本次更新了什么。")
    f.box(M.F_BG)
    f.label("查看或运行方式", "如：打开链接 / 网盘地址 + 解压后怎么跑 / 需要什么环境")
    f.box(M.F_RUN)

    f.section("3", "作品材料")
    f.text("上传压缩包和链接至少提供一项。文件 ≤ 49MB（pdf / doc / docx / ppt / pptx / xls / jpg），"
           "更大的文件、视频和作品集请提供链接。", size=9, color=(0x99, 0x99, 0x99), space_after=4)
    for a, b, c in M.ATTACH:
        f.text(f"{a}｜{b}", size=9.5, bold=True, space_after=0)
        f.text(c, size=9, color=(0x66, 0x66, 0x66), space_after=4, indent=int(6 * PT))

    f.section("4", "本人完成的内容")
    f.label("本人负责和完成的部分",
            "独立完成的写「独立完成」并简述过程；作品来自过往团队项目的，请写明你在其中负责的部分。")
    f.box(M.F_DONE)

    f.section("5", "素材来源与 AI 使用说明")
    f.text("使用了公共素材、第三方代码或 AI 生成内容的，请如实说明；未说明且经核查属实的，取消参赛或获奖资格。",
           size=9, color=(0x99, 0x99, 0x99), space_after=4)
    f.label("公共素材 / 第三方代码 / 音效来源",
            "如素材商店资源、开源代码、字体、音乐音效等，注明来源和使用范围（没有可留空）")
    f.box(M.F_ASSET)
    f.label("AI 工具使用说明")
    f.box(M.F_AI)

    f.y += int(10 * PT)
    f.text("截止前可多次更新，以最后一次有效提交为准。", size=9, color=(0x8C, 0x8C, 0x8C))
    return f.pages


if __name__ == "__main__":
    out = r"E:\gameset\artifacts\submission_preview"
    os.makedirs(out, exist_ok=True)
    pages = build()
    paths = []
    for i, im in enumerate(pages, 1):
        p = os.path.join(out, f"preview_p{i}.png")
        im.save(p)
        paths.append(p)
        print(p, im.size)
