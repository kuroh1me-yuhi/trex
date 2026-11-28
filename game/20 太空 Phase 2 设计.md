---
title: 太空 Phase 2 设计（预写）
tags:
  - 设计
  - 太空
  - S23
status: 预写完成
owner: S23 太空 Phase 2 预写
updated: 2026-11-18
---

# 20 太空 Phase 2 设计（预写）

> [!success] 结论先行
> S23 把太空从「纯 C++ 模拟原型」（[[14 太空扩展]] / SP1）推进到**能被看见、能存档、能被命令驱动**的最小闭环：
> 地面扫描点 → 发射台装货 → 火箭发射 → 在轨卸货 → 2D 轨道 HUD → v4 存档块 → 小行星采矿。
>
> **本阶段明确不建 3D 轨道场景**：轨道视图是 2D Slate 自绘（节点/链路/航班/货物），
> 发射台也是「数据项 + 装货逻辑 + 面板」，不做火箭模型、飞行镜头、轨道相机。
> 这样做的目的不是省事，而是把**接口、数据、存档、测试**先钉死，让 S23.2/S23.3 只填内容不改契约。

## 1. 范围与冻结线

| 做（S23 预写） | 不做（留给 S23.2 / S23.3） |
|---|---|
| 设计文档（本页） | 3D 轨道场景、火箭/卫星模型、飞行镜头 |
| 地面扫描点生成（确定性） | 扫描点与 S2 真实地形的坡面/海洋过滤（现在只按半径/种子） |
| `launch_pad` 复用为建造项（不改 schema） | 用建造系统真正摆放发射台（现在命令建太空节点） |
| 地面库存 ↔ 火箭装货 ↔ 在轨卸货（纯 C++，可测） | 从相邻箱子/传送带自动取货（现在是命令/背包搬货） |
| `world.launch` / `world.orbit` / `world.asteroid` / `world.spacesave` | 科技门、配方解锁、教程引导 |
| 2D 轨道 HUD（M 开关、鼠标选节点、L 装货面板） | 3D 轨道视图、拖拽/缩放、飞船动画 |
| 存档 v4 Space 块 + v3→v4 迁移占位 + 往返测试 | 把太空层接进 `FSimRuntime` 的自动存档/读档 UI |
| 11 个新 ctest（`space23.*`） | 长期平衡（真实产线 10 分钟循环） |

**冻结线**：不改 `Data/schema/**`、不改 `Data/*.json`（`launch_pad` 在 SP1 已存在）、
不改 `SimSubsystem`/`FactoryMenuWidget`/`Settings`（S20.1、S22 的窗口）、不 cook/打包。

## 2. 地面 → 轨道流程

### 2.1 扫描点（`Core/Space/SpaceScan.{h,cpp}`）

- `ScanGroundPoints(Seed, CenterX, CenterY, RadiusTiles, MaxPoints)`：整数 splitmix64 采样，
  圆内去重、按 `(距离, X, Y)` 排序、`Id = 下标`；
- 4 种类型：`launch_site_candidate` / `asteroid_field` / `solar_window` / `elevator_corridor`，
  最近的点保证是发射台候选（玩家能起步）；
- 同种子 → 同结果（`SpaceScanResult::Checksum()` 稳定），供自动化按种子复现星图；
- 这是「地面 → 轨道」的入口：HUD 的 `world.orbit scan` 会打印 12 个点。

> 现阶段扫描点不读 S2 地形（不改 `WorldGen`，避免和 S16/S21 的生成器抢文件）；
> S23.2 再加「坡面/水位/POI 冲突」过滤，**签名与结果结构不变**。

### 2.2 发射台建造项（复用 `launch_pad`）

SP1 已把 8 台太空机器写进 `Data/machines.json`（`launch_pad` = assembler / 5×5 / 300 kW），
所以 S23 **不新增数据项、不改 schema**，只在 Core 里登记只读描述符：

```cpp
SpaceBuildItem{ "launch_pad", "launch_pad", 5, 5, 300, "rocketry" }
```

- 测试断言 `Data::FindMachineId("launch_pad")`、`Data::FindItemId("launch_pad")` 都存在；
- 真正的摆放仍走 S7 建造系统（`BuildAtTile`），S23 不接；命令侧只建「太空节点」，
  避免和 S20.1/S22 抢 `FactoryS20Commands` / 设置 UI。

### 2.3 装货（`Core/Space/SpaceCargoLink.{h,cpp}`）

任务书里的「SpaceLink」在代码里叫 `SpaceCargoLink`（`SpaceLink` 这个名字已被 SP1 的
「节点间有向链接」结构占用）：

| 步骤 | API | 语义 |
|---|---|---|
| 地面缓冲 | `SpaceGroundStock`（4 种 × 200） | 发射台旁的装货区，整数件数 |
| 补货（真实） | `StockFromPlayer(item, n)` | 玩家背包 → 地面缓冲（S7 `FInventory`） |
| 补货（调试） | `RestockGround(item, n)` | 演示/验收用，日志明确标注 |
| 装货 | `LoadIntoLaunchSite(World, Site, item, n)` | 地面 → `LaunchSite` 节点；放不下时地面不扣 |
| 发射 | `LaunchFromGround(World, Site, To, item, n)` | 装货 + 入队 `Launch` + 走 1 tick |

- **只扣真正入库的部分**：`AddItem` 实际入库 `Added`，地面 `Remove(Added)`，不丢货；
- 不消耗 tick 的只有 `LoadIntoLaunchSite`；`LaunchFromGround` 固定走 1 tick（确定性）；
- `GroundChecksum()` 覆盖地面缓冲，用于「同序列 = 同状态」断言。

### 2.4 发射（复用 SP1 的 `SpaceCommand::Launch` 规则）

一次成功发射需要同时满足：

1. 源节点 `Kind == LaunchSite`；
2. 有指向目标节点的链接，且链接空闲；
3. 货物 ≤ 链接 `Capacity`（演示场景 200）；
4. 发射台节点里有货；
5. 有火箭燃料（`World.Config().RocketFuelItem`，每次 1 件；若发射的就是燃料则 `Count+1`）；
6. 发射台电力 ≥ `LaunchPowerCost`（默认 20）。

失败**零状态变化**（SP1 的 `space.launch_power` / `space.link_capacity` 已锁定该语义）。

### 2.5 在轨（航班 / 卸货）

- 发射 tick 走第 1 格；`Progress == TravelTicks` 时尝试卸货；
- 目标放不下（库存上限 4 种 × 200）→ 航班停在到达点等待，链接保持 busy，
  **不复制、不丢货**；腾出空间后下一 tick 整批卸货并释放链接；
- 演示场景：发射场 →（60 tick = 6 s）→ 轨道核心，容量 200。

### 2.6 返回（预留）

S23 **不做返回火箭**。当前「下行」只有宿主搬货入口：

- `SpaceWorld::WithdrawFromNode(node, item, n)`：从节点取货（调试/未来火箭返回舱用）；
- `DepositToNode(node, item, n)`：往节点放货；
- `ConsumeNodePower(node, power)`：小行星矿机等宿主设备扣电。

S23.3 做「返回舱 + 太空电梯连续运输」时，只需要在链接上增加下行方向，不改存档块字段
（航班记录本身没有方向字段，用 `From/To` 表达）。

## 3. 资源与配方

12 种设计资源（[[14 太空扩展]] 第 3 节）与 8 台机器在 SP1 已经进表，本阶段只**使用**不改表：

| 资源 | 本阶段用途 | 说明 |
|---|---|---|
| `iron_ore`（S1） | 验收用的通用货物 | 「装 100 铁 → 轨道 100」 |
| `rocket_fuel` | 每次发射 1 件 | 由 SP1 配方 `rocket_fuel` 产出 |
| `titanium_ore` | 小行星主产物 | `asteroid_miner` 产出 |
| `rare_ore` | 小行星副产物 | 每 5 tick +1（演示参数） |
| `megastructure_frame` | 重启阵列每 tick 1 件 | 进度 6000 tick = 10 分钟 |
| `titanium_ingot` / `orbital_alloy` / `antimatter` / `satellite_part` / `drone_part` / `elevator_cable` / `research_satellite` | S23.2/S23.3 的产线目标 | 数据已在表里，本阶段不接线 |

演示场景参数（`SpaceSceneConfig`，全部整数）：

| 项 | 值 | 备注 |
|---|---:|---|
| 节点 | 6（发射场/轨道核心/太阳能卫星/无人机港/小行星/重启阵列） | 固定 Id 0..5 |
| 链接 | 3（发射→核心 60 tick/200；无人机港→核心 10 tick/20；小行星→核心 20 tick/50） | 小行星链接留给 S23.3 |
| 电力 | 每个主动节点 1000；卫星 6 板 × 轨道 3 = 78 电/tick | Phase 1 电力不跨节点 |
| 发射成本 | 20 电 + 1 燃料/次 | 与 SP1 一致 |
| 小行星采矿 | 10 电/tick、4 钛矿/tick、每 5 tick +1 稀有矿 | 满仓/断电停机 |

## 4. 轨道视图信息结构

`Core/Space/SpaceHudModel.{h,cpp}` 把 `SpaceWorld` 整理成 HUD 只读模型：

| 结构 | 字段 | 用途 |
|---|---|---|
| `SpaceHudNode` | `Id / Kind / KindKey / StatusKey / X / Y / PowerStored / PowerCapacity / PowerPercent / StorageCount / Storage[4] / ItemTotal / Progress / ProgressTarget / ProgressPercent / Label` | 节点列表 + 详情 |
| `SpaceHudLinkView` | `Id / From / To / Capacity / TravelTicks / Progress / bInFlight` | 画链路 |
| `SpaceHudFlight` | `LinkId / From / To / CargoItem / CargoCount / Progress / TravelTicks / ProgressPercent` | 飞船/货物/进度 |
| `SpaceHudModel` | `Tick / Checksum / Nodes / Links / Flights / LinkCount / TotalPowerStored / TotalPowerCapacity / TotalStoredItems / MegastructurePercent` | 一帧完整快照 |

状态枚举（`SpaceNodeStatusKey`）：`online / no_power / busy / storage_full / completed`。

**HUD 布局（`UFactoryOrbitHUDWidget`，纯 Slate 自绘，无 UMG 资产依赖）**：

```text
┌──────────────────────────────────────────────────────────────────────────┐
│ 轨道视图 ORBIT VIEW      tick · 校验和                                   │
│ M 关闭 · 鼠标点节点看详情 · L 发射台面板 · F 装货 · G 发射 · H 采矿      │
├───────────────┬──────────────────────────────────────┬───────────────────┤
│ 节点列表      │ 轨道网格：链路（容量/tick）+ 节点框   │ 节点详情          │
│ ● 发射场 #0   │   + 电力条 + 在飞飞船（插值点）       │  类型/电力/状态   │
│ ● 轨道核心 #1 │                                      │  库存/巨构进度    │
├───────────────┴──────────────────────────────────────┴───────────────────┤
│ 在飞航班：发射场 → 轨道核心  铁矿石×100  21% (13/60)                     │
│ 或（L）发射台/装货：地面缓冲 / 发射台库存 / 小行星产出 / F G H 提示      │
└──────────────────────────────────────────────────────────────────────────┘
```

- **键位**：M 打开/关闭（`UFactorySpaceSubsystem::HandleKeys` 轮询，避开 S22 的输入设置）、
  鼠标左键点节点看详情、L 切换装货面板、F 装货 100 铁矿石、G 发射、H 小行星采矿 50 tick；
- 打开轨道 HUD 时**临时隐藏主 HUD**，关闭时恢复并 `SyncInputMode()` 回 GameOnly；
- 命令行等价入口：`world.orbit`（open）/ `close` / `launch` / `select <id>` / `log` / `scan`。

## 5. 存档 v4 块

### 5.1 版本与块顺序

| 版本 | 内容 | 兼容 |
|---|---|---|
| v1 | S4 之前的原型 | 读入迁移 |
| v2 | S4–S12，只有 Belt | v2→v3→v4 |
| v3 | S13.3–S21，加 Pipes | v3→v4 |
| **v4（当前）** | 再加 **Space** 块 | 写出永远是 v4 |

块顺序：`Dictionary / Metadata / World / Machines / Belts / Pipes / Chunks / Player / Space / End`。
`BlockType::Space = 9`；v3 文件没有该块，读档后太空层为空（**迁移占位**，`UpgradeV3ToV4`）。

### 5.2 Space 块负载

```text
u32 ApiVersion      // World::Space::SpaceApiVersion（0 只允许出现在空太空层）
u64 Tick
u64 Checksum        // 写档时的模拟层校验和（调试/回归，不强制校验）
u64 Stats[9]        // CommandsApplied/Rejected/NodesAdded/LinksAdded/Launches/
                    // DronesSent/ItemsDelivered/ItemsConsumedByMegastructure/SolarPowerGenerated
u32 NodeCount       // ≤ 256
  每个节点：u16 Id | u8 Kind | i32 X | i32 Y | u16 Orbit | u16 SolarPanels |
            i32 PowerStored | i32 PowerCapacity | u8 StorageCount |
            i32 Progress | i32 ProgressTarget | u16 FeedItem(字典下标) | u8 bCompleted |
            StorageCount × (u16 ItemId(字典下标) | u16 Count)
u32 LinkCount       // ≤ 512
  每条链接：u16 Id | u16 From | u16 To | u16 Capacity | u16 TravelTicks | u16 Progress |
            u16 CargoItem(字典下标) | u16 CargoCount | u8 bInFlight
```

- 物品一律走**同一个数据字典**（`ItemKeys`），读档按 Key 重映射，数据表顺序变化不错位；
- **航班进度必须存**（`Progress/CargoItem/CargoCount/bInFlight`），否则读档丢货；
- 节点/链接的 `Id` 必须等于数组下标（与模拟层一致，读档器会校验）；
- 不存命令队列 / 步进累加器 / `LastCommandResults`（SP1 第 5.3 节）。

### 5.3 桥接与校验

- `FactorySave/Core/SaveFormat.h` 只放值字段（`SpaceSave/SpaceNodeSave/SpaceLinkSave/SpaceStatsSave`），
  **不 include `FactoryGame/Core/Space`**（FactorySave 不能依赖 FactoryGame，否则模块循环）；
- `FactoryGame/Core/Space/SpaceSave.{h,cpp}` 做双向转换：
  `BuildSpaceSave(SpaceWorld)` / `ApplySpaceSave(SpaceWorld&, SpaceSave)`；
- 读档走 `SpaceWorld::ApplySnapshot` 的完整校验：Id 连续、Kind 0..6、Orbit ≤ 3、
  库存 ≤ 4×200 且无重复、`Progress ≤ ProgressTarget`、链接端点存在且不重复、
  `Progress ≤ TravelTicks`、在飞必有货、空闲必须无货；**失败不修改当前世界**；
- v3→v4 迁移占位：旧档太空层为空，`ApplySpaceSave` 用空块清空太空层（保留世界规则配置）。

## 6. 分阶段

### S23.1 接口 + HUD（本阶段，已交付）

- Core：`ApplySnapshot` / `DepositToNode` / `WithdrawFromNode` / `ConsumeNodePower`；
- `SpaceScan` / `SpaceCargoLink` / `SpaceHudModel` / `SpaceScenario`；
- 存档 v4 Space 块 + 迁移占位 + 桥接层；
- 2D 轨道 HUD + `world.launch/orbit/asteroid/spacesave/s23shot`；
- 11 个 `space23.*` ctest。
- 出口：构建 Succeeded、ctest 全绿、S5/S7/S8/S14/S18/S19/S21 不退化、
  `world.launch` 日志（地面 -100 / 轨道 +100）、存档写读一致、2 张 1080p 截图。

### S23.2 发射 → 在轨（下一步）

- `launch_pad` 真正进 S7 建造系统；从相邻箱子/管道取货自动装填；
- `rocket_fuel` 消耗进 S3 产线（现在由演示场景预置）；
- 太空层接进 `FSimRuntime`：自动存档/读档带 Space 块（现在只是 `world.spacesave` 自检）；
- 轨道 HUD 加 3D 预览（可选）与飞船动画；
- 出口：玩家能自己建发射台 → 装货 → 看到火箭到轨，读档不丢航班。

### S23.3 小行星 / 巨构

- 小行星节点与 S2 星图/小行星带扫描点绑定；无人机自动往返；
- `restart_array_node` 接真实供电与供料（现在每 tick 1 件巨构件 + 5 电）；
- 太空电梯连续运输、返回舱；
- 出口：地→轨连续供货 10 分钟不掉线，巨构进度 10 分钟可完成。

## 7. 验收标准（可执行）

| # | 判据 | 证据 |
|---|---|---|
| 1 | 构建 `Result: Succeeded` | `build/ue-build-space.log` |
| 2 | `ctest` 1/1、`core_tests` 143/143 | `build/s23-ctest.log` |
| 3 | S5/S7/S8/S14/S18/S19/S21 自测不退化 | `build/s23-selftests.log` |
| 4 | `world.launch`：地面 -100、轨道 +100 | `build/s23-accept.log` 的 `[S23][LAUNCH]` 行 |
| 5 | `world.asteroid`：有产出、扣电、无凭空增加 | 同上 `[S23][ASTEROID]` |
| 6 | `world.spacesave`：v4 写读 checksum 一致 | 同上 `[S23][SAVE]` |
| 7 | 2 张 1920×1080 截图：轨道 HUD、发射台/装货 | `game/阶段/assets/S23/` |
| 8 | 存档往返用 `SaveWriter::WriteFile` → `SaveReader::LoadFile` → `ApplySpaceSave` | `space23.save_v4_roundtrip` / `space23.flight_progress_saved_midflight` |

## 8. 给 S23.2 的接口清单

```cpp
// 场景 / 节点
bool BuildSpaceDemoScene(SpaceWorld&, const SpaceSceneConfig&, SpaceDemoScene&, const char**);
SpaceNodeId SpaceDemoScene::{LaunchSite, OrbitCore, Solar, DronePort, Asteroid, Megastructure};

// 货运
SpaceCargoResult SpaceCargoLink::LoadIntoLaunchSite(SpaceWorld&, SpaceNodeId, uint16, uint16);
SpaceCargoResult SpaceCargoLink::LaunchFromGround(SpaceWorld&, SpaceNodeId, SpaceNodeId, uint16, uint16);
int32 SpaceCargoLink::RestockGround(uint16, int32);
uint64 SpaceCargoLink::GroundChecksum() const;

// 世界搬货/扣电
int32 SpaceWorld::DepositToNode(SpaceNodeId, uint16, int32);
int32 SpaceWorld::WithdrawFromNode(SpaceNodeId, uint16, int32);
int32 SpaceWorld::ConsumeNodePower(SpaceNodeId, int32);
bool SpaceWorld::ApplySnapshot(const SpaceSnapshot&, const char**);

// 存档
World::Save::SpaceSave BuildSpaceSave(const SpaceWorld&);
bool ApplySpaceSave(SpaceWorld&, const World::Save::SpaceSave&, const char**);

// HUD
SpaceHudModel BuildSpaceHudModel(const SpaceWorld&);
std::string FormatSpaceHudModel(const SpaceHudModel&);
```

## 9. 风险与对策

| # | 风险 | 影响 | 对策 |
|---|---|---|---|
| R-20-1 | 2D HUD 与后续 3D 轨道场景是两套表现 | S23.2 可能重写 UI | HUD 只吃 `SpaceHudModel`，3D 场景换渲染不换数据契约 |
| R-20-2 | 演示场景固定 6 节点，掩盖真实星图问题 | 平衡/性能结论偏乐观 | 扫描点/节点生成都是数据驱动；S23.2 接 S2 星图后重跑基准 |
| R-20-3 | 太空层 tick 与主模拟不同步（独立 10 Hz） | 读档后两套时间可能差几 tick | 存档只存 tick/状态；S23.2 接 `FSimRuntime` 时用同一帧驱动 |
| R-20-4 | v4 存档块让旧档迁移路径变长 | v1/v2/v3 回归风险 | 保留逐级迁移 + 4 个存档回归用例（`save.*` 仍 131 用例全绿） |
| R-20-5 | `launch_pad` 仍是 assembler kind，不是真正的发射台 | S7 面板/电力语义不匹配 | 不改 schema；S23.2 扩 kind 时做数据迁移（与 SP1 R-SP1-3 合并） |
| R-20-6 | 与 S20.1/S22 的并行窗口抢文件 | 构建被别人的进行中改动阻断 | 只新增文件 + 只改 Core/Space 与 FactorySave/Core；私有构建日志；不 `git add -A` |
| R-20-7 | 小行星产出直接进节点，没有无人机往返 | T2 的「无人机运回」体验缺失 | S23.3 用链接/无人机做真实往返；Core 已有 `SendDrone` 能力 |

## 10. 文件清单

```text
Source/FactoryGame/Core/Space/
├── SpaceTypes.h / SpaceWorld.{h,cpp}      # +ApplySnapshot/+DepositToNode/+WithdrawFromNode/+ConsumeNodePower
├── SpaceScan.{h,cpp}                       # 地面扫描点 + launch_pad 描述符
├── SpaceCargoLink.{h,cpp}                  # 「SpaceLink」地面→火箭→轨道货运
├── SpaceHudModel.{h,cpp}                   # 轨道视图只读模型 + 文本格式
├── SpaceScenario.{h,cpp}                   # 演示场景 + 小行星采矿
└── SpaceSave.{h,cpp}                       # SpaceWorld ↔ v4 Space 块

Source/FactorySave/Core/
├── SaveFormat.h                            # v4 + Space 块类型/记录/上限
├── SaveBinary.cpp                          # 56 字节头接受 v4
├── SaveWriter.cpp                          # ValidateSpace + BuildSpacePayload + bWriteLegacyV3
├── SaveReader.cpp                          # ParseSpace + v3/v4 分支
└── Migration.{h,cpp}                       # UpgradeV3ToV4（迁移占位）

Source/FactoryGame/Public|Private/
├── FactoryOrbitHUDWidget.{h,cpp}           # 2D 轨道 HUD（新 HUD 文件）
├── FactoryS23Commands.{h,cpp}              # 太空运行时 + world.launch/orbit/asteroid/spacesave/s23shot

Tools/simtests/tests/space_s23_test.cpp      # 11 个 space23.*
```
