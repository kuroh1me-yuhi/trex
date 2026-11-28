---
title: 复用调研：GitHub 相似项目与代码（清单第 7 项）
tags:
  - 工程
  - 调研
  - 复用
status: 已完成
owner: lead
updated: 2026-11-21
---

# 复用调研：GitHub 相似项目与代码

> [!important] 背景
> 用户清单第 7 项「github 上有相似的项目或代码直接用」。遵守 [game/18 工程原则-复用优先](18%20工程原则-复用优先.md)：引擎自带 → 官方/商店 → 开源库 → 最后才自研。
> 本轮通过 `api.github.com/repos/{owner}/{repo}` + `raw.githubusercontent.com` 交叉核对了许可、star 与最近推送时间；下面是**逐项、诚实**的结论，能直接用的才标「采用」。

## 结论速览

真正「许可清晰（MIT/Apache）+ C++/UE + 可直接落地」的只有 3 个：

| 需求 | 项目 | 许可 | 采用方式 |
|---|---|---|---|
| 物品栏图标 / 缩略图 | [NanceDevDiaries/ThumbnailToTextureTool](https://github.com/NanceDevDiaries/ThumbnailToTextureTool) | Apache-2.0 | **采用其思路**：编辑器期把资产缩略图导出为 UTexture2D |
| 静态网格缩略图渲染 | [ryanjon2040/AgoraStaticMeshThumbnailRenderer](https://github.com/ryanjon2040/AgoraStaticMeshThumbnailRenderer) | MIT | 参考 `UThumbnailRenderer` 子类写法 |
| 确定性噪声（备用） | [Auburn/FastNoiseLite](https://github.com/Auburn/FastNoiseLite) | MIT | **仅作为备用/工具库**，不替换现有 Q16 噪声（会破坏存档校验和） |

LOD、矿脉、可拖动窗口、工厂游戏架构：**没有许可干净且能直接复制的 UE/C++ 实现**，只作架构参考，见下。

---

## 1. LOD 过渡（远低模 / 近高模）

- [Thyke/LODManager](https://github.com/Thyke/LODManager) — C++，8 star，最后推送 2024-07-24。**许可存疑**：GitHub API `license=null`，README 声称 MIT 但 `LICENSE.md` 实际 404 → 不采用代码。可借鉴其「配置资产 + 按距离 tick + 可见性切换」设计（`ULODConfig` 里的 `DistantLimitThreshold` / `LODLevels[]`）。它是角色骨骼网格方案，不适合本项目的静态 HISM。
- **引擎原生方案（本项目已具备）**：Nanite + ISM/HISM LOD。S29d 已验证 12 个高精网格开 Nanite 后森林 31→87 fps。社区资料（VertexAnimationToolkit 文档）指出 UE 5.4+ 建议用 ISM 代替 HISM（ISM 同样支持 LOD 且更快）。Acesis HISM Converter 是付费插件，不采用。
- **结论**：直接用引擎的 Nanite/ISM LOD，不引入第三方。

## 2. 矿脉生成（伴生矿 / 丰度比例 / 可重合）

- [GregTechCEu/GregTech-Modern](https://github.com/GregTechCEu/GregTech-Modern) — LGPL-3.0（**非宽松**），Java，589 star。其 veined/layered 生成器有完整的「权重、稀有度、丰度阈值、边角收敛」参数模型（`.oreBlock(mat,4)` / `.rareBlock(mat,1)` / `.richness` 等）。只借鉴参数模型，**不复制 LGPL 代码**。
- [NECKER55/procedural_map](https://github.com/NECKER55/procedural_map) — Go，0 star，无许可，玩具级参考，不采用。
- **结论**：无高质量宽松许可 C++ 矿脉库。本项目的 `OreGenerator` 保持自研，伴生矿/重合按数据驱动的权重表实现（见清单第 4 项实现说明）。

## 3. 可拖动 / 多窗口（Slate/UMG）

- [Frozen-UE5/WindowSystem](https://github.com/Frozen-UE5/WindowSystem) — BUSL 1.1（**非宽松**，限制竞争产品/再发布），Windows-only，24 star。功能上最贴近（UMG 运行时外部窗口、移动/置顶/透明度、拖放文件），但许可与平台限制 → 只作架构参考，不 vendor。
- Epic 官方 `SWindow` + `FSlateApplication` 原生支持拖动/移动/最大化，游戏内窗口可直接在 Slate 实现，不需要插件 → **采用引擎原生**。
- [alex-IchiQ/OptimizationToolkit](https://github.com/alex-IchiQ/OptimizationToolkit) — 编辑器停靠面板示例，许可不明，仅参考。
- **结论**：用 UMG/Slate 原生拖拽实现，见清单第 6 项。

## 4. 物品栏图标 / 模型截图

- [NanceDevDiaries/ThumbnailToTextureTool](https://github.com/NanceDevDiaries/ThumbnailToTextureTool) — **Apache-2.0**，C++，84 star，UE5.3，最后推送 2025-01-01。右键资产「导出缩略图为纹理」，路径可配置、支持透明背景。→ **采用其编辑器期导出思路**为本项目的物品生成图标贴图。
- [ryanjon2040/AgoraStaticMeshThumbnailRenderer](https://github.com/ryanjon2040/AgoraStaticMeshThumbnailRenderer) — **MIT**，25 star，UE 静态网格缩略图渲染器。→ 参考 `UThumbnailRenderer` 子类写法。
- [CelPlays/UnrealThumbnailGenerator](https://github.com/CelPlays/UnrealThumbnailGenerator) — 许可不明、2018 年旧项目，仅概念参考。
- **结论**：以 ThumbnailToTextureTool 的 Apache-2.0 方案为基底；没有现成的运行时物品图标生成器，缺失图标的兜底用「模型截图」自动生成。

## 5. 工厂游戏开源项目

- [jaihysc/Jactorio](https://github.com/jaihysc/Jactorio) — **混合许可**：代码 MIT（Copyright 2019-2020 Johnny Cai），但 `data/` 目录属 Factorio(Wube) 许可，**不可复制 data/**。C++17/SDL2，104 star。传送带/逻辑模拟与确定性十进制数学架构值得参考，测试框架可借鉴。
- [djeada/Standard-of-Iron](https://github.com/djeada/Standard-of-Iron) — **MIT**，C++，72 star。ECS + 生产 tick（`ProductionSystem::update` 遍历实体、扣时间、产出）+ 程序化地形。→ 架构参考，验证本项目的「Core 与渲染分离」思路。
- [Dove-Bren/UnrealFactory](https://github.com/Dove-Bren/UnrealFactory) — UE C++，无许可、0 star。其「逻辑组件在卸载时仍可 tick」的设计与本项目 Core 分离理念最接近，但不可用作代码。
- **结论**：架构参考 Jactorio + Standard-of-Iron；本项目架构已成型，不引入外部代码。

## 6. 确定性地形 / 群系噪声（Q16 定点）

- [Auburn/FastNoiseLite](https://github.com/Auburn/FastNoiseLite) — **MIT**，3559 star，C++98 单头文件，OpenSimplex2/Cellular/Perlin/Value + 域扭曲 + Ridged 分形，种子确定性，float/double。→ 唯一干净可落地项，但它是浮点，本项目 `TerrainGenerator` 是 Q16 定点且存档校验和锁定，**直接替换会破坏世界一致性与迁移**，故仅作为备用工具库，不接入。
- libnoise 家族（LGPL，非宽松）、markaren/threepp 地形文档（概念）均不采用。
- **结论**：现有自研 Q16 噪声保留（世界生成/存档契约所迫），FastNoiseLite 记录为未来浮点模块的备选。

## 7. UE 工厂游戏模板 / Starter

- [ua-livefox/UE5-StarterKit](https://github.com/ua-livefox/UE5-StarterKit) — MIT，0 star，UE5.4 通用脚手架（非工厂专用），仅目录组织可参考。
- **结论**：无专门的开源 UE 工厂游戏模板。不引入。

---

## 通用结论

- 项目现有架构（Core/渲染分离、Q16 确定性世界、AUR1 存档）决定了**地形/矿脉/存档核心不能替换为外部实现**，否则破坏校验和与迁移。
- 采纳的复用：**Nanite/ISM LOD（引擎自带）**、**ThumbnailToTextureTool 思路（Apache-2.0）**、**FastNoiseLite（MIT，备用）**。
- 每一项外部引入都要在阶段报告里记录来源 URL、许可、版本；本文件即记录。
