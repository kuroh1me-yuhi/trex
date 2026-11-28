---
title: P1 试玩材料索引（S15）
tags:
  - 试玩
  - 索引
status: 待人工（S15 最终包已重打，真人数据 0/5）
updated: 2026-11-17
---

# P1 试玩材料索引（S15）

> [!warning] 当前状态：真人盲测 **待人工（0/5）**
> S15 是 P1.5 的**收尾包**：S13.1 免费模型（已 cook 进包）、S13.2 暂停菜单槽位存读档、
> S13.3 管道物流、S14 角色物理与自动存档全部进包；S13 遗留的免费模型未进包 / `MI_Pipe` 材质警告 /
> 试玩材料仍是 S10.9 文案三个问题已在 S15 关闭。
> 包、指南、问卷、记录模板、G1 口径、自动验收都已就绪；**没有通过率**。5 人盲测由用户执行。

## 建议阅读顺序

1. [[P1 试玩包说明]] —— 包在哪、五个双击入口、本包改了什么、验证输出、已知限制；
2. [[P1 试玩指南]] —— 测试者看的 10–15 分钟操作指南（主菜单→每个入口→测什么→看什么，含键位卡与主持人卡）；
3. [[P1 试玩问卷]] —— 试玩后填的 5 题（`P1 试玩问卷.csv` 是录入表）；
4. [[P1 试玩记录模板]] —— 主持人每场一份（`P1 试玩记录.csv` 是录入表）；
5. [[G1 分析口径]] —— “≥70% 想继续”怎么统计、n=5 的阈值、30 分钟怎么单列；
6. [[P1 已知问题清单]] —— 已知问题 + S10–S15 状态更新 + 盲测新增空表。

## 包与脚本

| 项 | 路径 |
|---|---|
| Windows 试玩包 | `E:\gameset\dist\Windows`（**590.95 MB，57 文件，725 cook 包（732 总，7 跳过）**，S15 最终包） |
| 双击入口（主菜单，推荐先开） | `dist\Windows\试玩.bat`（`-menu`） |
| 双击入口（参考工厂） | `dist\Windows\试玩-参考工厂.bat`（`-p1ref`） |
| 双击入口（防御测试） | `dist\Windows\试玩-战斗.bat`（`-p1combat`） |
| 双击入口（新手） | `dist\Windows\试玩-新手.bat`（`-s8`） |
| 双击入口（性能） | `dist\Windows\试玩-性能.bat`（`L_Perf` + `world.perf`） |
| 重新打包 | [`Tools/playtest/make-playtest-package.ps1`](../../Tools/playtest/make-playtest-package.ps1) |
| 预检（包内 p1demo + 窗口化 + 编辑器 + P0） | [`Tools/playtest/run-s9-preflight.ps1`](../../Tools/playtest/run-s9-preflight.ps1) |
| 命令行启动 | [`Tools/playtest/run-p1-playtest.ps1`](../../Tools/playtest/run-p1-playtest.ps1)（`-Mode Reference/Combat/Clean`） |
| 阶段报告 | [[阶段/S15 包内收尾 完成报告]]（前序：[[阶段/S13 最终打包与验收 完成报告]]、[[阶段/S14 基础物理与运行逻辑 完成报告]]） |

## 数据状态

| 项 | 值 |
|---|---|
| 有效场次 | **0 / 5** |
| 想继续率 | **待人工（不计算）** |
| 30 分钟循环 | **未验证**（只交付 15 分钟切片） |
| G1 结论 | **未判定** |

## 本包自动验收（S15 报告 §3）

| 项 | 结果 |
|---|---|
| 包内 `world.freemodels` | **PASS，spawned=3/3**（S13.1 修复） |
| 包内管道材质警告 | **0 条**（S13.2 修复；`MI_Pipe` / `MI_PipePump` usage flag） |
| 预检 `-WithEditor` | **4/4 PASS**（S15 报告 §3.3） |
| 五个启动器 | **5/5 PASS**（S15 报告 §3.4） |
| 包内 `world.p1demo` | **PASS**（checksum `7338158b089d2cc9`） |
| P0 性能门 | **PASS**（checksum `e5326dc7b55bba2c`） |
