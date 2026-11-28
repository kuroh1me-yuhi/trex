---
title: S23 太空Phase2预写 完成报告
tags:
  - 阶段报告
  - 太空
  - HUD
  - 存档
status: 完成
owner: S23 太空 Phase 2 预写
updated: 2026-11-18
---

# S23 太空 Phase 2 预写 · 完成报告

> [!success] 结论
> 按 [[20 太空 Phase 2 设计]] 交付「预写」范围：**设计 + 接口 + 数据 + 测试 + 2D 轨道 HUD 骨架 + v4 存档块**，
> 不建 3D 轨道场景、不做火箭/卫星模型、不接完整读档 UI。
>
> - `Source/FactoryGame/Core/Space/` 新增 5 个模块（扫描 / 货运 / HUD 模型 / 演示场景 / 存档桥接），
>   `SpaceWorld` 增加 `ApplySnapshot` 与 3 个宿主搬货/扣电入口；
> - 存档 **v4** 新增 `Space` 块（节点/链接/**航班进度**/库存/巨构进度）+ v3→v4 迁移占位，
>   `SaveWriter/SaveReader/SaveBinary/Migration` 同步；旧 v1/v2/v3 档全部继续可读；
> - UE 新增 `UFactoryOrbitHUDWidget`（2D Slate 自绘：节点列表/链路/在飞飞船/详情/装货面板，
>   M 开关 + 鼠标点节点 + L/F/G/H）与 `UFactorySpaceSubsystem` + 5 条控制台命令；
> - 新增 **11 个 `space23.*` ctest**；`core_tests` **148/148**、`ctest` **1/1**；
> - 验收真跑：`world.launch` 地面 **100→0（-100）** / 轨道 **0→100（+100）**、
>   `world.asteroid` 50 tick 产 **200 钛矿 + 10 稀有矿**（扣 250 电）、
>   `world.spacesave` v4 写读 **checksum 逐位一致**（`d9abba2cdfcc0508`）；
> - UE 构建 **Result: Succeeded**（`build/ue-build-space.log`）；
> - 2 张 **1920×1080** 截图（`game/阶段/assets/S23/`：轨道 HUD / 发射台装货），已逐张肉眼检查。

| 项 | 值 |
|---|---|
| 阶段 | S23 太空 Phase 2 预写（P3 主线的前置） |
| 窗口 | 太空 Phase 2（S23.1） |
| 日期 | 2026-11-18 |
| 依赖 | SP1 `Core/Space` / S4 存档 / S7 背包 / S13.3 管道存档 / S21 预检 |
| 验收 | 8/8：构建 / ctest / 自测不退化 / 发射日志 / 小行星日志 / 存档往返 / 2 张截图 / 设计文档 |
| 需要引擎 | 构建 + 无头验收 + 窗口截图（`world.s23shot`） |
| 提交前缀 | `S23: ` |

## 1. 做了什么

### 1.1 Core/Space（纯 C++，无 UE 头）

| 文件 | 内容 |
|---|---|
| `SpaceScan.{h,cpp}` | `ScanGroundPoints`（splitmix64、圆内去重、按距离排序、稳定 checksum）；`launch_pad` 建造项描述符（5×5 / 300 kW / `rocketry`，**复用 SP1 数据、不改 schema**） |
| `SpaceCargoLink.{h,cpp}` | 任务书里的「SpaceLink」= 地面库存（4×200）→ `LaunchSite` 节点装货 → 入队 `Launch` + 1 tick → 在轨卸货；`GroundChecksum` 供确定性测试 |
| `SpaceHudModel.{h,cpp}` | 节点（名称/类型/电力/状态/库存/巨构进度）、链路、在飞航班（货物/进度）只读模型 + 多行/单行文本格式 |
| `SpaceScenario.{h,cpp}` | 确定性 6 节点 3 链接演示场景（发射场/轨道核心/太阳能卫星/无人机港/小行星/重启阵列）+ `MineAsteroid`（扣电、产矿、满仓/断电停机、推进 `SpaceWorld::Tick`） |
| `SpaceSave.{h,cpp}` | `SpaceWorld` ↔ 存档 `SpaceSave` 双向桥接（逐字段、无浮点）；读档走 `ApplySnapshot` 全量校验，失败不改世界 |
| `SpaceWorld.{h,cpp}`（改） | `ApplySnapshot`（Id 连续/库存/航班/端点/进度校验）、`DepositToNode`、`WithdrawFromNode`、`ConsumeNodePower` |

### 1.2 存档 v4

- `BlockType::Space = 9`，块顺序 `… / Player / Space / End`；当前写出 **v4**。
- 负载字段见 [[20 太空 Phase 2 设计]] §5.2；物品全部走同一个数据字典（`ItemKeys`）按 Key 重映射。
- **航班进度必须存**：`Progress/CargoItem/CargoCount/bInFlight`；`SpaceWorld::ApplySnapshot` 会校验
  「在飞必有货、空闲无货、Progress ≤ TravelTicks」。
- 迁移：`v3 → v4` 只推进版本、太空层留空（`UpgradeV3ToV4`）；`bWriteLegacyV3` 仅测试用。
- 兼容性：`save.*` 旧用例（v1/v2 迁移、字典重排、备份回退、管道往返）全部继续通过。

### 1.3 UE：轨道 HUD + 命令

| 文件 | 内容 |
|---|---|
| `Public/FactoryOrbitHUDWidget.h` / `Private/FactoryOrbitHUDWidget.cpp` | 纯 Slate 自绘 2D 轨道视图：标题/节点列表/网格+链路+节点框+电力条+在飞飞船（链路插值）/节点详情/在飞航班列表/发射台装货面板；鼠标左键命中节点（半径 64 px）看详情 |
| `Public/FactoryS23Commands.h` / `Private/FactoryS23Commands.cpp` | `UFactorySpaceSubsystem`（UTickableWorldSubsystem，10 Hz；场景/扫描/地面缓冲/存档桥接/键盘 M L F G H）+ `world.launch` / `world.orbit` / `world.asteroid` / `world.spacesave` / `world.s23accept` / `world.s23shot` |

- 打开轨道 HUD 时临时隐藏主 HUD、切 GameAndUI + 光标；关闭时恢复并 `SyncInputMode()`。
- 只有调用过 `world.orbit/world.launch/world.asteroid` 后才会建演示场景并开始 10 Hz 推进，
  **普通战役不受影响**。
- 没有改 `SimSubsystem`、`FactoryMenuWidget`、`FactorySettings`、`Content/Realistic/**`（S20.1/S22 的窗口）。

### 1.4 测试（`Tools/simtests/tests/space_s23_test.cpp`，11 个）

| 用例 | 覆盖 |
|---|---|
| `space23.scan_deterministic` | 同种子同结果 / 不同种子不同 / 半径内 / 发射台候选优先 / `launch_pad` 数据存在 |
| `space23.cargo_load_deduct` | 地面装货扣减、地面不足拒绝且零变化、只能装发射场、坏物品/数量 |
| `space23.launch_to_orbit` | 地面 -100 / 轨道 +100、燃料 -1、电力 -20、链接占用、到货释放 |
| `space23.orbit_unload_waits` | 目标 199/200 时等待、腾空间后卸一次、不复制不丢货 |
| `space23.deterministic_replay` | Tick 与 AdvanceMilliseconds 两种帧切分 checksum 一致；参数不同结果不同 |
| `space23.resource_conservation` | 铁的总量恒为 100（地面+发射台+在飞+轨道），全物品只减不增 |
| `space23.save_v4_roundtrip` | 文件写读、Space 块字段逐项、checksum、读档后 60 tick 与原世界逐位一致、坏 API 版本拒绝 |
| `space23.flight_progress_saved_midflight` | 航班中途存档（Progress=18/60）、读档后进度/货物一致、继续推进到货一致 |
| `space23.migration_v3_to_v4_placeholder` | v3 文件读入→v4、`bMigrated`、太空层为空、v3 写入拒绝带太空内容的档 |
| `space23.node_power` | 无电发射拒绝且零状态变化；补 20 电成功；太阳能 6 板轨道 3 = 78 电/tick |
| `space23.asteroid_mining` | 50 tick 产出/扣电、断电停机（100 tick）、满仓停机（50 tick）、确定性、非小行星节点拒绝 |

### 1.5 文档

- 新增 [[20 太空 Phase 2 设计]]（流程/资源/轨道视图结构/存档 v4/分阶段/验收/风险/接口清单）。
- 更新 [[12 分阶段执行计划]] §5 进度表（S23 一行）。
- 本报告。

## 2. 怎么验证（实际命令与输出）

### 2.1 CMake / ctest

```text
PS> cmake -S Tools/simtests -B build/simtests -G Ninja
PS> cmake --build build/simtests
PS> ctest --test-dir build/simtests --output-on-failure
Test project E:/gameset/build/simtests
    Start 1: core_tests
1/1 Test #1: core_tests .......................   Passed   27.25 sec

100% tests passed out of 1

PS> .\build\simtests\core_tests.exe
[==========] 148 test(s) ran, 148 passed, 0 failed
```

私有日志：`build/s23-ctest.log`、`build/s23-core-tests-tail.log`。

### 2.2 UE 构建

```text
PS> cmd /c build\run-ue-build-s23.bat
...
Result: Succeeded
EXIT=0
```

私有日志：`build/ue-build-space.log`（`build/run-ue-build-s23.bat`，`-WaitMutex -NoUBA`，不覆盖共享
`build/ue-build.log`）。产物：`Binaries/Win64/UnrealEditor-FactoryGame.dll`、
`Intermediate/.../FactoryOrbitHUDWidget.cpp.obj`、`FactoryS23Commands.cpp.obj`、`Space*.cpp.obj`。

### 2.3 验收日志（`build/run-s23-accept.bat` → `build/s23-accept.log`）

`world.s23accept` 等世界就绪后按顺序调用与逐条命令**同一套** `UFactorySpaceSubsystem` 方法
（`RestockGround` / `LaunchItem` / `MineAsteroid` / `SaveRoundTrip`）。

```text
[S23][ACCEPT] world ready, starting
[S23][ACCEPT] --- launch: ground +100 ---
[S23][LOAD] ground += 100 铁矿石 (now 100)
[S23][ACCEPT] --- launch: load + fire ---
[S23][LAUNCH] request item=铁矿石 x100 (ground=100 pad=0 orbit=0)
[S23][LAUNCH] loaded=100 launched=100 flightTicks=59 arrived=1
[S23][LAUNCH] ground 铁矿石: 100 -> 0 (delta -100)
[S23][LAUNCH] pad 铁矿石: 0 -> 0
[S23][LAUNCH] orbit_core 铁矿石: 0 -> 100 (delta +100)
[S23][LAUNCH] RESULT: PASS
[S23][ACCEPT] --- asteroid mining ---
[S23][ASTEROID] ticks=50 power=750/1000 primary=钛矿 x200 secondary=稀有矿石 x10 stop=''
[S23][ASTEROID] stored primary=200 secondary=10 checksum=d8a0e0e6003ddb9d->ea9ea7fd861272ec
[S23][ASTEROID] RESULT: PASS
[S23][ACCEPT] --- save v4 space block ---
[S23][SAVE] file=E:/gameset/Saved/SaveGames/S23SpaceRoundTrip.aur1 bytes=4405 version=v4 migrated=0 nodes=6 links=3
[S23][SAVE] space checksum live=d9abba2cdfcc0508 loaded=d9abba2cdfcc0508
[S23][SAVE] RESULT: PASS
[S23][ACCEPT] RESULT: PASS (see [S23][LAUNCH]/[ASTEROID]/[SAVE] lines)
```

口径说明：

- 「装 100 铁」= 地面缓冲 100 件 `iron_ore` 搬进发射台 → 发射 → 59 tick 后到轨；
  地面 **-100**、在轨 **+100**（`flightTicks=59`：发射 tick 走第 1 格，60 tick 的链接在 59 次
  `Tick()` 后到货，与 SP1 的 `space.launch_flight_time` 语义一致）。
- 小行星 `power=750/1000`：50 tick × 5 电 = 250 电，产出 200 钛矿 = 50 × 4，
  稀有矿 10 = 50/5；产出全部落在小行星节点（无人机运回留给 S23.3）。
- 存档 `bytes=4405`：v4 文件含 Space 块（6 节点 / 3 链接），读回后 `ApplySpaceSave` 重建的
  `SpaceWorld::Checksum()` 与写档时逐位一致。

### 2.4 自测不退化（`build/run-s23-regression.bat` → `build/s23-regression.log`）

| 项 | 结果 | 证据 |
|---|---|---|
| S5 | **PASS 25/25** | `build/s23/S5SelfTest.log`（checksum `de5037e8b7523282`） |
| S7 | **PASS 65 checks + 1 note** | `build/s23/S7SelfTest.log` |
| S8 | **PASS 57 checks + 1 note** | `build/s23/S8SelfTest.log`（P1 `7338158b089d2cc9` 不变） |
| S14 | **PASS 16/16** | `build/s23/s14test.log`（`-s7` 调试出生点 + `t.MaxFPS 60`） |
| S18 | **PASS 23/23** | `build/s23/s18test.log` |
| S19 | **PASS 17/17** | `build/s23/s19test.log`（`t.MaxFPS 60`） |
| S21 `world.selfcheck` | **PASS 10/10** | `build/s23/selfcheck.log` |

> 帧率口径：S14/S19 的部分检查按**帧**测量（物理台阶、平滑收敛），`-nullrhi` 不锁帧时会跑到
> 上千 FPS，导致 s14 `step_45cm`、s19 `smoothing_keeps_total_rotation` 在容差边缘抖动
> （实测 15/16、16/17）。加 `t.MaxFPS 60`（真实游戏帧率）后 **16/16、17/17**，
> 与 S14/S19/S21 各阶段的验收口径一致。S23 没有改玩家/相机/视角/地形任何一行。

> S14 用 `-s7`：S14 自测第一步会把角色传送到 (50,50) 并沿用「当前脚下地面高度」作安全高度；
> 在战役 PlayerStart（0,25）出生时该高度不足，会掉进 (50,50) 的地形（**S14 自身已知脆弱点**，
> 与 S23 改动无关；S25 的回归脚本同样用调试出生点）。

### 2.5 截图（`world.s23shot 1` → `Saved/Screenshots/S23/` → `game/阶段/assets/S23/`）

| 文件 | 内容 | 检查点 |
|---|---|---|
| `S23_01_orbit_hud.png` | 轨道视图：节点列表（6 节点 · 电力% · 状态）、3 条链路+容量/tick、在飞飞船在链路 35%（21/60）、右侧详情（发射场 980/1000、库存、燃料 19）、底部在飞航班 | 1920×1080，日志 `taken with size: 1920 x 1080` |
| `S23_02_launch_pad.png` | 发射台/装货：地面缓冲 铁矿石×60、发射台库存（电力/燃料/火箭燃料×19）、小行星产出、F/G/H/L 提示 | 同上 |

## 3. 没做什么（S23.1 冻结线）

- **没有 3D 轨道场景/火箭模型/飞行动画**：HUD 是 2D Slate 自绘；截图里的「飞船」是链路插值方块。
- **没有把发射台放进 S7 建造系统**：`launch_pad` 数据已存在并登记描述符，摆放/相邻库存自动取货留给 S23.2。
- **没有接 `FSimRuntime` 的自动存档/读档 UI**：只提供 `CaptureSpaceSave/ApplySpaceSaveBlock` 与
  `world.spacesave` 自检；读档时主模拟仍会忽略 Space 块（S23.2 接）。
- **没有无人机往返/太空电梯/返回舱**：`MineAsteroid` 产出直接进小行星节点；`WithdrawFromNode/
  DepositToNode` 是给 S23.3 留的搬货入口。
- **没有科技门**：12 个太空科技是 SP1 的既有数据，S23 不接研究流程。
- **没有改 `Data/schema/**`、`Data/*.json`、`Content/**`、`Tools/simtests/CMakeLists.txt`、
  `Source/FactoryGame/Private|Public` 的既有文件**（只新增 4 个 UE 文件）。
- **没有 cook/打包**（按任务要求）。

## 4. 风险与待决策

| # | 风险/决策 | 影响 | 处理/建议 |
|---|---|---|---|
| R-S23-1 | 2D HUD 与未来 3D 轨道场景是两套表现 | S23.2 可能重写 UI | HUD 只吃 `SpaceHudModel`；3D 换渲染不换数据契约 |
| R-S23-2 | 演示场景是固定 6 节点，真实星图/性能未验证 | 平衡结论偏乐观 | 扫描点/节点生成数据驱动；S23.2 接 S2 星图后重跑基准 |
| R-S23-3 | S14/S19 在 `-nullrhi` 无锁帧下会抖动（15/16、16/17） | 看起来像退化 | 加 `t.MaxFPS 60` 后 **16/16、17/17**（见 §2.4）；S23 未改玩家/相机/视角/地形；回归脚本已写死该口径 |
| R-S23-4 | 太空层独立 10 Hz，未与 `FSimRuntime` 共用步进 | 读档后两套时间可能差几 tick | 存档只存 tick/状态；S23.2 用同一帧驱动 |
| R-S23-5 | v4 让旧档迁移链变长（v1→v2→v3→v4） | 旧档回归风险 | `save.*` 旧用例全绿；`bWriteLegacyV3` 生成 v3 回归文件 |
| R-S23-6 | 并行窗口（S20.1/S22/S24/S25）会覆盖共享构建日志/抢 DLL/改工作区 | 构建证据被覆盖、测试抖动 | 私有 `build/ue-build-space.log` + `-WaitMutex -NoUBA`；验收/截图/自测各自独立日志；只按文件清单提交 |
| R-S23-7 | `launch_pad` 仍是 assembler kind，不是真正的发射台 | S7 面板/电力语义不匹配 | 不改 schema；S23.2 扩 kind 时做数据迁移（与 SP1 R-SP1-3 合并） |
| R-S23-8 | 「装货」目前是命令/背包搬货，不是相邻箱子自动取货 | 玩家体验缺口 | S23.2 接 S3 库存/管道；Core 入口已就绪 |

## 5. 给 S23.2 的接口清单

见 [[20 太空 Phase 2 设计]] §8。最短路径：

1. `USimSubsystem` 增加 `World::Space::SpaceWorld` + 每帧 `AdvanceMilliseconds`（或复用本阶段的
   `UFactorySpaceSubsystem`，把 `bSceneReady` 门去掉）；
2. `launch_pad` 建造完成后，用 `SpaceCargoLink::LoadIntoLaunchSite/LaunchFromGround` 把相邻库存装货；
3. 自动存档：`Game.Space = UFactorySpaceSubsystem::CaptureSpaceSave()`；读档：`ApplySpaceSaveBlock`；
4. HUD：可直接复用 `UFactoryOrbitHUDWidget`，或用 `BuildSpaceHudModel` 驱动 3D 视图。

## 6. 文件清单

```text
Source/FactoryGame/Core/Space/
├── SpaceScan.h/.cpp                 # 新
├── SpaceCargoLink.h/.cpp            # 新
├── SpaceHudModel.h/.cpp             # 新
├── SpaceScenario.h/.cpp             # 新
├── SpaceSave.h/.cpp                 # 新
└── SpaceWorld.h/.cpp                # 改（+ApplySnapshot/+DepositToNode/+WithdrawFromNode/+ConsumeNodePower）

Source/FactorySave/Core/
├── SaveFormat.h                     # 改（v4 / Space 块 / 上限 / bWriteLegacyV3 / 统计）
├── SaveBinary.cpp                   # 改（接受 56 字节头的 v4）
├── SaveWriter.cpp                   # 改（ValidateSpace / BuildSpacePayload / 块顺序 / 版本）
├── SaveReader.cpp                   # 改（ParseSpace / v3/v4 分支 / 报告）
├── Migration.h/.cpp                 # 改（UpgradeV3ToV4 / VersionDescription）
└── SaveFormat.md                    # 改（新增 §4.8b Space 块 / §7 v3→v4）

Source/FactoryGame/Public|Private/   # 只新增，不改既有文件
├── FactoryOrbitHUDWidget.h/.cpp
└── FactoryS23Commands.h/.cpp

Tools/simtests/tests/space_s23_test.cpp

game/20 太空 Phase 2 设计.md
game/阶段/S23 太空Phase2预写 完成报告.md
game/阶段/assets/S23/S23_01_orbit_hud.png
game/阶段/assets/S23/S23_02_launch_pad.png
game/12 分阶段执行计划.md              # §5 +S23 一行

build/ue-build-space.log              # 构建私有日志
build/s23-ctest.log                   # ctest
build/s23-accept.log                  # world.launch/asteroid/spacesave
build/s23-shots.log                   # 截图
build/s23-regression.log + build/s23/ # S5/S7/S8/S14/S18/S19/S21
build/run-s23-*.bat                   # 验收脚本
```

## 7. 并行与冲突

- 只改 `Core/Space/**`、新增 HUD/命令文件、`FactorySave/Core` 的 Space 块、测试、文档；
- **没有碰** `Content/Realistic/**`、`FactoryS20Commands.cpp`（S20.1）、`FactoryMenuWidget/Settings`
  的既有文件（S22）。期间共享 UE 构建曾两次被并行窗口的未完成改动阻断
  （`FactoryMenuWidget.cpp` 的三元类型、`FactoryS22Commands.cpp` 的匿名命名空间重名），
  我坚持只用自己的私有日志 + 周期重试，最终由 **S25 提交 `fa34d9d`** 修掉（其提交说明也记录了
  「顺带修并行窗口 3 处构建阻塞」），S23 没有改他们一行；
- S24/S25 的提交（`af70cba`/`fa34d9d`）已包含在最终构建里，S5/S7/S8/S14/S18/S19/S21 全部在
  该构建上复跑通过；
- 未 `git add -A`：只按 §6 文件清单提交（`Config/DefaultInput.ini` 等并行窗口的改动不在本次提交内）。
