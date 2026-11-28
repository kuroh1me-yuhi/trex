import io
p = r'E:\gameset\game\12 分阶段执行计划.md'
s = io.open(p, encoding='utf-8').read()
anchor = '| [[阶段/S41b 终末地风格机器重建 完成报告]] |'
assert s.count(anchor) == 1, s.count(anchor)
row = (
 '| S41c 机器重建 v3 | 已完成（**13 台全部重做 + 独立进程校验 26/26 PASS**：'
 'kit.py 参数化生成器（切角棱柱 / 内缩分件缝 / 阶梯体量 / 凹陷开口 / 贴墙 risers + 法兰）'
 '经 EXACT 布尔并成单体，全部 bnd=0 / nonmanifold=0 / comp=1；'
 '**材质改回 CC0 原色**：三槽共用一套 ambientCG Metal032 贴图集，只乘颜色（白 3.97/3.20/2.57 → ≈#E9E7E2、深灰 0.30、裸钢 1.85），'
 '无任何色相/饱和度/亮度节点，石膏感根因（PaintedMetal016 本身是黄黑条纹锈板）已排除；'
 '黄色改为结构色带 2.07%–5.28%（13 台全部落在 2–6% 规范内）+ 状态灯；'
 'LOD0 1006–2542 tri / 0.15–0.26 MB（旧 30.8 MB → 约 1/120），LOD1 ≤ 1980 tri / ≤ 0.156 MB；'
 '占地 13/13 通过（每边内缩 0.05 m）；T2 全部按各自 footprint 单独建模（assembler_2 4×4、'
 'furnace_2 3×3、crusher_2 3×3、chemical_plant_2 4×4、storage_tank_2 3×3），不缩放 T1；'
 '仍为程序化几何，与 S41 真实 CC0 资产组合相比在磨损细节与形变上仍有差距；未接入 UE） '
 '| S41c 机器重建 v3 | [[阶段/S41c 机器重建 v3 完成报告]] |'
)
s = s.replace(anchor, anchor + '\n' + row)
io.open(p, 'w', encoding='utf-8', newline='\n').write(s)
print('OK inserted')
