---
title: S16 群系与 POI 完成报告
tags:
  - 阶段报告
  - 世界内容
  - 群系
  - POI
status: 已完成（核心测试 / ctest / S5-S8 / S14 / 2 km 验收 / 性能 / 1080p 截图 均已真跑）
owner: S16 群系与 POI
updated: 2026-11-17
---

# S16 群系与 POI · 完成报告

> [!success] 结论先行
> S16 把「几乎无限但只有地形和矿」的地表补成了**可探索的世界内容**：
> 1. **3 个主群系（平原/森林/沙漠）的地表材质与过渡带**：顶点色从 S12.5 的「草/沙/岩」三通道改为
>    **平原草（R）/ 沙（G）/ 森林（B）**三通道 + 隐式岩石权重（`1-R-G-B`），M_Ground 新增 `ForestColor`；
>    群系权重是连续的，所以过渡带是一段**连续的色彩梯度**（截图里森林↔沙漠、平原↔森林都能看出渐变）。
> 2. **植被密度**：每区块道具数按主导群系分档 —— 森林 **8–13**、平原 **4–8**、沙漠 **2–5**、火山 1–3、海洋 0；
>    道具按各自地块的群系选种类，过渡带自然出现两种群系道具混生的生态交错带（实测 plains 5.67、forest 13.00 个/区块）。
> 3. **矿种梯度**：沿用 S2 的 `OreWeightsByBiome`（不改生成），按「群系 × 矿种」统计出可回归矩阵：
>    平原铁/铜/煤/石为主、森林稀有矿、沙漠石油、火山稀有矿；49 区块实测 plains 73 / forest 23 / desert 62 / volcano 4 条矿脉。
> 4. **POI ≥9 处（9 个手工模板）**：坠毁探测器 / 遗迹 / 阵营营地各 3 个，`WorldGen::PoiGenerator` 只读 S2 地形
>    程序化摆放（256 m 格点、8 m 手动模板拼装、避开出生点 200 m、只放平原/森林/沙漠陆地、坡度/高度过滤），
>    每个模板 1 个可交互零件 + 占位奖励（**蓝图 / 消耗品 / 终端文本**三类全覆盖）。
> 5. **2 km 任意方向验收 PASS**（32 方向、200 m 遭遇半径）：最差方向也有 **9 个** POI，平均 11.91；核心测试同样 **9/32 方向最差**。
> 6. **火山/海洋作为环境边界**：POI 与道具都不落在火山/海洋（0 violations），玩家进入火山/海洋深处移动降到 **35%**、
>    HUD 弹一次边界提示 —— 可远观不深入；`world.envzone` 实测海洋 -1.2 m / 火山 36.2 m 均 `zone=海洋/火山`、走速 140 cm/s，离开后恢复 400 cm/s。
> 7. **验收全绿**：UE 构建 **Result: Succeeded**；ctest **1/1（core_tests 126/126）**；S5 **25/25**、S7 **65/65**、S8 **57/57**
>    不退化（p1demo 校验和 **`7338158b089d2cc9`** 不变）；S14 主链路按原验收命令 **16/16 PASS**；
>    1080p 1000 机器 **161.92 fps / 6.18 ms / GPU 5.48 ms**（基线 147.27 fps，+9.9%，无退化）；
>    headless 门 PASS（sim 0.0111 ms/step，P0 校验和 `e5326dc7b55bba2c` 不变）；**10 张 1080p 截图**。

| 项 | 结果 | 证据 |
|---|---|---|
| UE 构建（私有日志 `build/ue-build-s16.log`） | ✅ **Result: Succeeded / EXIT=0** | §3.2 |
| ctest | ✅ **1/1，core_tests 126/126**（+7 个 S16 用例） | `build/s16/ctest.log`、`core-tests.log` |
| S5 / S7 / S8 | ✅ **25/25、65/65+1note、57/57+1note**；p1demo `7338158b089d2cc9` 不变 | `build/s16/S{5,7,8}SelfTest.log` |
| S14 物理回归 | ✅ **16/16 PASS**（原验收命令 `-game -s7`） | `build/s16/s14-regression-s7.log` |
| 9 个 POI 模板 | ✅ 3 类 × 3 个；每个模板 1 个可交互零件；蓝图/消耗品/终端文本各 3 | `poi.templates` |
| POI 摆放（只读 S2） | ✅ 568 个 POI / 6 km 盒；出生点/群系/高度/坡度违规 **0** | `poi.placement_land_and_spawn` |
| 2 km 任意方向 ≥3 POI | ✅ **PASS**，32 方向最差 **9**、平均 11.91（核心测试同口径最差 9） | §3.4 |
| POI 相遇密度 | ✅ **15.9 /km²**（16 km² 255 个），9/9 模板、3/3 类别、3/3 主群系都出现 | `poi.density_and_variety` |
| 交互/占位奖励 | ✅ 探测器→蓝图（research_pack ×1 入包）、遗迹→终端文本、营地→消耗品（钢锭 ×2） | §3.5 |
| 火山/海洋边界 | ✅ POI/道具 0 违规；深处走速 140/400（35%），离开恢复 | `build/s16/envzone-*.log` |
| 1000 机器 1080p 性能 | ✅ **161.92 fps / 6.18 ms / GPU 5.48 ms**（基线 147.27） | `build/perf/20261117-181643-S16_final/` |
| POI 稳态开销 | ✅ **0.0014 ms/帧**（peak 0.0540），场景内 0 实例 | `[S16] poi tick` |
| headless 性能门 | ✅ PASS，sim 0.0111 ms/step，校验和 `e5326dc7b55bba2c` 不变 | `build/perf/...`、§3.8 |
| 1080p 截图 ×10 | ✅ 3 群系 + 2 过渡带 + 3 POI + 海洋/火山边界 | `game/阶段/assets/S16/` |

## 1. 做了什么

### 1.1 群系边界与过渡带（地表材质 / 植被密度 / 矿种梯度）

**地表材质**（`FactoryTerrainMesh.{h,cpp}` + `Tools/art/make_terrain_material.py`）：

- S12.5 的顶点色是 `R=草(平原+森林), G=沙, B=岩, A=高度`，平原和森林共用一个颜色，画面分不出来。
- S16 改成 **`R=平原草, G=沙, B=森林`**，岩石权重改为隐式 `1-(R+G+B)`（火山/深海床/陡坡），
  四类权重仍然和恒为 1，所以**权重连续变化 = 色彩连续渐变**；
  M_Ground 的最终色 = `PlainsColor*R + SandColor*G + ForestColor*B + RockColor*(1-R-G-B)`。
- 新增材质参数 **`ForestColor`（深绿 0.018/0.052/0.014）**，并把 `GrassColor` 调亮到 0.075/0.125/0.035，
  平原（浅黄绿）与森林（深绿）在黄昏暖光下也能分开；`MI_Ground`（方块 fallback / 远景地板）的 `BiomeBlend=0`，观感不变。
- 顶点色 A 不再承载高度（S12.5 也没人用 A）；**没有改地形高度、群系权重、坡度、碰撞**。

**植被密度**（`FactorySceneContentView.{h,cpp}`）：

| 群系 | 每区块道具数 | 道具种类权重 |
|---|---|---|
| 森林 | **8–13** | 松树 55% / 蕨 22% / 蘑菇 15% / 异星树 8% |
| 平原 | **4–8** | 草丛 55% / 少量松树 25% / 遗迹柱 20% |
| 沙漠 | **2–5** | 巨石 70% / 水晶 30% |
| 火山 | 1–3 | 巨石 55% / 水晶 45% |
| 海洋 | 0 | 不放 |

- 数量由**区块中心主导群系**决定，种类由**该道具自己地块的群系**决定 —— 所以过渡带会「两种群系道具混生」，
  视觉上草地逐渐被松树/沙砾取代，而不是一条硬线。
- 实测（4 区块窗口）：`vegetation density: plains chunks=3 props/chunk=5.67`、`forest chunks=1 props/chunk=13.00`。

**矿种梯度**：不改 `OreGenerator`，只做可视化证据。`world.poi` 每 4 区块取样统计「群系 × 矿种」：

```text
[S16] ore gradient (49 chunks): plains veins=73 iron=29 copper=17 coal=10 stone=15 oil=2 rare=0
[S16] ore gradient (49 chunks): forest veins=23 iron=5  copper=8  coal=4  stone=2  oil=1 rare=3
[S16] ore gradient (49 chunks): desert veins=62 iron=6  copper=17 coal=6  stone=12 oil=17 rare=4
[S16] ore gradient (49 chunks): volcano veins=4 iron=0 copper=1 coal=0 stone=2 oil=0 rare=1
[S16] ore gradient (49 chunks): ocean veins=0
```

- 与 S2 的 `OreWeightsByBiome` 一致：平原铁/铜/煤/石、森林稀有矿、沙漠石油（17 条）、火山稀有矿；
  节点网格本来就按矿种分 6 个桶，所以「矿种梯度」在场景里是可见的（铁/铜/煤/石/油/稀有矿 6 种外观）。

### 1.2 核心 POI 生成器（`Source/FactorySim/Core/World/PoiGenerator.{h,cpp}`，引擎无关）

- **只读 S2**：用 `TerrainGenerator::SampleTile`（高度 + 群系权重 + 坡度）与 `GroundHeightCm`，
  **不写任何地形/矿脉/存档数据**；POI 由 `(Seed, 格点)` 决定，不落盘，世界重建/读档后按同一种子重建。
- 摆放：世界切成 **256 m 格点**，每格最多 1 个 POI，格内 ±56 m 抖动；每格 4 个候选依次尝试，取第一个满足：
  高度 ≥ 150 cm、主导群系 ∈ {平原, 森林, 沙漠}、坡度 ≤ 140 cm/格、离出生点（默认世界原点）**≥200 m**。
- 9 个手工模板（每个 5–6 个零件，零件偏移 ≤4.5 m，恰好 1 个可交互零件）：

| # | 模板 | 类别 | 可用群系 | 可交互零件 | 占位奖励 |
|---|---|---|---|---|---|
| 0 | `probe_skew` 坠毁探测器·斜插型 | 探测器 | 平原/沙漠 | Hull（Kenney scanner-high，pitch 35°） | 蓝图：research_pack ×1 |
| 1 | `probe_broken` 坠毁探测器·断裂桁架 | 探测器 | 森林/平原 | Hull | 蓝图 ×1 |
| 2 | `probe_buried` 坠毁探测器·半埋沙丘 | 探测器 | 沙漠/平原 | Hull（半埋 -30 cm） | 蓝图 ×1 |
| 3 | `ruins_ring` 遗迹·环形柱阵 | 遗迹 | 平原/森林 | Cache（AncientCache） | 终端文本 |
| 4 | `ruins_wall` 遗迹·断墙 | 遗迹 | 森林/沙漠 | Cache | 终端文本 |
| 5 | `ruins_entrance` 遗迹·地下入口 | 遗迹 | 沙漠/平原 | Cache | 终端文本 |
| 6 | `camp_supply` 阵营营地·补给点 | 营地 | 平原/沙漠 | Crate（SM_Chest） | 消耗品：固体燃料 ×2 |
| 7 | `camp_defense` 营地·防御阵地 | 营地 | 沙漠/森林 | Crate | 消耗品：钢锭 ×2 |
| 8 | `camp_tower` 营地·哨塔 | 营地 | 森林/平原 | Crate | 消耗品：稀有晶体 ×1 |

- 零件种类 12 个（Hull/Panel/Scrap/Crystal/Pillar/Cache/Boulder/Crate/Turret/PowerPole/Tank/Generator），
  UE 层一一映射到 `/Game/Art/{Nodes,Props,Machines}` 与 `/Game/Imported/Free/Kenney/scanner-high`（S10.8/S15 已有资产）。
- 摆放参数（默认）：`CellSizeTiles=256`、`JitterTiles=56`、`CandidatesPerCell=4`、`MinSpawnDistanceCm=20000`、
  `MinHeightCm=150`、`MaxSlopeCmPerTile=140`；实测 **15.9 个/km²**（16 km² 255 个），任意 2 km 路线最差 9 个
  （200 m 遭遇半径）——内容密度足够但不拥挤（格点最小间距 ≥144 m）。

### 1.3 UE 表现层（`Source/FactoryGame/{Public,Private}/FactoryPoiView.*`）

- `UFactoryPoiView` 由 `AFactoryWorldView` 持有，**12 个零件 HISM 桶**（下标 = `PoiPartKind`），零 Actor；
  按 `(Seed, 区块)` 缓存，最多 128 区块；窗口 = `max(地形窗口, 320 m)`，玩家 160 m 外就能看见 POI；新区块按帧摊开（每帧 1 块）。
- 每个零件按 POI 朝向绕 Z 旋转、各自取脚下地形高度（斜坡上也踩地），`looted` 后隐藏可交互零件；
  玩家在 POI 上盖机器/管道时，呈现期过滤掉穿模零件（不改布局）。
- 交互（S16 占位）：
  - 玩家 8 m 内第一次靠近 → HUD toast「发现：<模板名>（E 搜寻）」+ `[S16] poi discover` 日志；
  - 按 **E**（第一人称/建造相机都行，先试 POI 再走原来的送料逻辑）→ 掉奖励并把 `looted` 置 1；
  - 蓝图/消耗品调用 `FInventory::AddItem` 进背包（终端文本只弹文本）；**looted 状态只在内存**（S16 不写存档，读档后重新可搜刮）。
- 控制台命令：`world.poi`（窗口/模板/群系/逐 POI + 1.8 km 扫描 + 矿种梯度）、
  `world.poitest [dirs] [walkM] [encounterM]`（2 km 验收）、
  `world.poiloot <probe|ruins|camp|nearest>`（传送到最近 POI 旁边并搜刮）。

### 1.4 火山 / 海洋环境边界

- **内容层面**：`PoiGenerator` 只接受平原/森林/沙漠；`SceneContentView` 海洋不放道具、矿脉本来就不在海洋；
  实测 `world.poi` 扫描 1.8 km 内 `volcano=0 ocean=0`，`poitest` 的 `biomeViolations=0`。
- **玩法层面**（`FactoryPlayerController::ApplySurvivalSlow`，只读地形采样）：
  0.5 s 采样一次玩家地块的群系权重 —— 海洋权重 ≥160 且高度 < -1 m，或火山权重 ≥120 且高度 > 10 m 时，
  移动速度乘 **0.35** 并弹一次边界提示（每 12 s 提醒一次），离开后恢复。
  同时 `world.envzone <ocean|volcano|off>` 可以传送进去验证。实测：

```text
[S16] environment boundary enter: zone=海洋 tile=(-1360,-3072) height=-1.2m speed=35%
[S16] envzone: mode=ocean tile=(-1360,-3072) controllerZone=1 speed=140 cm/s (base 400, boundary 35% = 140)
[S16] environment boundary enter: zone=火山 tile=(2560,-1792) height=36.2m speed=35%
[S16] envzone: mode=volcano tile=(2560,-1792) controllerZone=2 speed=140 cm/s (base 400, boundary 35% = 140)
[S16] envzone: mode=off tile=(0,0) controllerZone=0 speed=400 cm/s (base 400, boundary 35% = 140)
```

- 截图：`S16_boundary_ocean.png`（海平面辅助水面 + 深海盆地）、`S16_boundary_volcano.png`（远观火山省轮廓）——
  **可远观**；进入深处走不动，**不深入**。

### 1.5 约束遵守

- **没有改 Core/Sim 判定**：没有改 `SimWorld`/`Machine`/`Belt`/`PipeNetwork`/`SaveFormat`/`SaveWriter`；
  S2 地形生成、`OreGenerator`、S7 `OreField` 一行未改（POI 只读）。
- **没有改存档格式**：POI 不落盘，`PlayerController` 只调用现有 `SetSurvivalSpeedMultiplier`；S4 格式版本不变。
- **没有 cook/打包**：`dist/Windows` 未动；构建全部用私有日志（`build/ue-build-s16.log` 等）。
- **没有 `git add -A`**：只 add 本阶段文件（见 §7）。

## 2. 怎么验证（命令与输出）

### 2.1 核心测试（ctest / core_tests）

```powershell
cmake -S Tools/simtests -B build/simtests -G Ninja -DCMAKE_SUPPRESS_REGENERATION=ON
ninja -C build/simtests -j 4
ctest --test-dir build/simtests --output-on-failure
```

```text
Test project E:/gameset/build/simtests
    Start 1: core_tests
1/1 Test #1: core_tests .......................   Passed   21.46 sec

100% tests passed out of 1
```

新增 7 个用例（`Tools/simtests/tests/poi_s16_test.cpp`，与既有测试同一二进制）：

```text
[poi] templates: 9 total, blueprint=3 consumable=3 terminal=3
[poi] placement: 568 POIs in 6km box, kinds probe=191 ruins=169 camp=208 spawnViolations=0 biome=0 height=0 slope=0
[poi] acceptance 2km: dirs=32 worst=9 (dir=22) avg=12.1 encounter<=200m (<=120m worst=4, strict<=48m worst=0)
[poi] chunk/cell: chunkQuery=3 cellQuery=3 chunks=64
[poi] density: 255 POIs in 16 km^2 = 15.9 /km^2; kinds 91/77/87; biomes plains=105 forest=95 desert=55; templatesUsed=9/9
[==========] 126 test(s) ran, 126 passed, 0 failed
```

- **验收口径**：32 个方向、每个方向走 2 km，POI 中心到路线的垂直距离 ≤**200 m** 记为「路上遇到」（POI 在 160 m 外就能看见，
  200 m 是「看得见、走得到」的遭遇半径）；`worst=9 / avg=12.1`，**任意方向都 ≥3**。
  另给两个更严的参考：120 m 半径最差 **4**、48 m 走廊最差 0（该密度下贴线走不保证，所以验收用 200 m 遭遇半径）。
- 另有 `poi.settings`（参数夹取）、`poi.determinism`（同种子逐位一致、反向遍历一致、不同种子必不同）、
  `poi.chunk_matches_cells`（逐区块查询 == 格点查询）。

### 2.2 UE 构建（私有日志）

```powershell
cmd /c build\run-ue-build-s16.bat
```

```text
[1/4] Compile [x64] FactoryPoiView.cpp [NoUba]
[2/4] Link [x64] UnrealEditor-FactoryGame.lib [NoUba]
[3/4] Link [x64] UnrealEditor-FactoryGame.dll [NoUba]
Result: Succeeded
Total execution time: ...
EXIT=0
```

### 2.3 S5 / S7 / S8 / S14 不退化

```powershell
UnrealEditor-Cmd.exe World.uproject -run=S5SelfTest -unattended -nullrhi -log -abslog=build\s16\S5SelfTest.log
# S7SelfTest / S8SelfTest 同上
UnrealEditor.exe World.uproject -game -s7 -RenderOffscreen -ForceRes -ResX=1280 -ResY=720 `
  -unattended -nosplash -nosound -ExecCmds="DisableAllScreenMessages, world.s14test 30 1 0" `
  -log -abslog=E:\gameset\build\s16\s14-regression-s7.log
```

```text
[S5] RESULT: PASS (25 checks)
[S5] summary: hism=36984(terrain=36864 belts=20) machines=100 belts=20 checksum=de5037e8b7523282 RESULT=PASS
[S7] RESULT: PASS (65 checks, 1 notes)
[S8] RESULT: PASS (57 checks, 1 notes)
[S8][ OK ] P1 demo overall: PASS (checksum=7338158b089d2cc9)
[S14][TEST] CHECK step_45cm=PASS
[S14][TEST] summary: checks=16 pass=16 fail=0 failList="" profile=Playing
[S14][TEST] RESULT: PASS
```

- **p1demo 校验和 `7338158b089d2cc9` 与 S13.3/S15 完全一致**：S16 没有动模拟/存档/数据。
- 说明：`world.s14test` 用原验收命令（`-game -s7` + 渲染）16/16 PASS；同一条命令在 `-nullrhi`
  下 `step_45cm` 会因 headless 计时差异失败（同一 z 值 2361.1，属该测试的帧驱动特性），不作为 S14 验收入口。

### 2.4 2 km 任意方向（UE 内，`world.poitest` + `world.poi`）

```powershell
UnrealEditor-Cmd.exe World.uproject -game -nullrhi -s8 `
  -ExecCmds="world.poitest, world.poi, quit" -log -abslog=build\s16\poi-evidence.log
```

```text
[S16] poitest: PASS dirs=32 walk=2000m encounter=200m worst=9 (dir=31) avg=11.91 pois=297 spawnViolations=0 biomeViolations=0
[S16] poitest: RESULT PASS
[S16] poi scan (1.8km around tile (0,0)): total=191 probe=62 ruins=59 camp=70 | biomes plains=82 forest=57 desert=52 volcano=0 ocean=0 | loot blueprint=62 consumable=70 terminal=59 | nearest=probe template=probe_buried tile=(-112,-169) dist=202.7m
[S16] poi scan templates: probe_skew=16 probe_broken=27 probe_buried=19 ruins_ring=27 ruins_wall=16 ruins_entrance=16 camp_supply=22 camp_defense=22 camp_tower=26
[S16] ore gradient (49 chunks): plains veins=73 iron=29 copper=17 coal=10 stone=15 oil=2 rare=0
...
```

- 9 个模板全部出现；三类奖励都有；火山/海洋 0 个 POI；离出生点最近的 POI 202.7 m（>200 m）。

### 2.5 POI 可交互物 / 占位奖励

```powershell
UnrealEditor-Cmd.exe World.uproject -game -nullrhi -s8 `
  -ExecCmds="world.poiloot probe, world.poiloot ruins, world.poiloot camp, quit" -log -abslog=build\s16\poi-loot.log
```

```text
[S16] poi loot kind=probe template=probe_buried tile=(-112,-169) lootKind=blueprint item=22 count=1 looted=1/4
[S16] poiloot: kind=probe ... toast=已回收「坠毁探测器·半埋沙丘」：…已还原「能源蓝图」（占位） ×1（占位蓝图）（入包 1/1）
[S16] poi loot kind=ruins template=ruins_wall tile=(-176,130) lootKind=terminal item=65535 count=0 looted=2/5
[S16] poiloot: kind=ruins ... toast=遗迹终端：墙上的划痕是计数，最后一条停在 4096 —— 然后所有人都离开了。
[S16] poi loot kind=camp template=camp_defense tile=(-348,113) lootKind=consumable item=8 count=2 looted=3/5
[S16] poiloot: kind=camp ... toast=搜到消耗品 ×2（占位）：营地补给：钢锭 ×2 ——…（入包 0/2）
```

- 探测器→蓝图（research_pack，item=22）、遗迹→终端文本、营地→消耗品（钢锭，item=8）；
  营地这次「入包 0/2」是因为 `-s8` 起始套装把 18 格占满（占位奖励不阻塞交互，正式玩法会正常入包/掉落）。

### 2.6 性能（1000 机器 / 2000 管道 / 1080p）

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\run-perf.ps1 -Name S16_final
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\run-perf.ps1 -Headless -Name S16_headless
```

```text
scenario           L_Perf_1000m_2000p
machines / pipes   1000 / 2000   pipe_items 4000   supply 100%  rejected 0
measured frames    900 in 5.56 s (warmup 300)
fps                161.92 avg | frame 6.18 ms | p50 6.19 | p95 6.69 | p99 7.09 | max 14.28 ms
stat unit          Frame 6.19 / Game 2.41 / Draw 6.19 / RHI 1.01 / GPU 5.48 ms
sim                0.1792 ms/step (52 steps), 0.0104 ms/frame
checksum           e5326dc7b55bba2c
gate               fps >= 60: PASS | sim <= 3 ms: PASS
RESULT: PASS
```

| 指标 | S13.3 基线（任务口径） | **S16** | 差 |
|---|---:|---:|---|
| fps（1080p，1000 机器） | 147.27 | **161.92** | **+9.95%**（门限：不低于 142.85） |
| frame | 6.79 ms | **6.18 ms** | −0.61 ms |
| GPU | 5.89 ms | **5.48 ms** | −0.41 ms |
| P0 校验和 | `e5326dc7b55bba2c` | **`e5326dc7b55bba2c`** | 不变 |
| headless sim | 0.0113 ms/step | **0.0111** | 不变（噪声） |

- 该场景里 POI **0 实例**（出生点 200 m 保护圈 + 机器占满 48×48 窗口），所以内容侧不是 GPU 变快/变慢的原因；
  本阶段 CPU 侧新增开销：`[S16] poi tick: frames=785 avg_ms=0.0014 peak_ms=0.0540`（预算 0.5 ms），
  `[S10.8] content tick avg_ms=0.0123`（S10.8 为 0.0126）。
- 视口外启动时一次性的 `view sync 25.50 ms` 来自「1000 机器 + 2000 管道 + 36 区块 POI 缓存」的首次构建，不在测量帧内。

### 2.7 1080p 截图（`game/阶段/assets/S16/`，均 1920×1080）

| 文件 | 内容 | 取景日志 |
|---|---|---|
| [S16_plains.png](assets/S16/S16_plains.png) | 平原：开阔草地 + 零星松树/遗迹柱 + 远处过渡到沙地 | `biome plains tile=(-388,-716) weight=1.00`，机位 36 m/26 m |
| [S16_forest.png](assets/S16/S16_forest.png) | 森林：深绿地表 + 密松树/蕨/蘑菇，左上角接沙地 | `biome forest tile=(-456,568) weight=0.73` |
| [S16_desert.png](assets/S16/S16_desert.png) | 沙漠：沙丘 + 巨石/水晶，左侧远处森林 | `biome desert tile=(-304,-540) weight=0.78` |
| [S16_transition_forest_desert.png](assets/S16/S16_transition_forest_desert.png) | 森林↔沙漠过渡带：沙→绿连续渐变 + 植被加密 | `transition forest<->desert tile=(-724,-548) wA=0.30 wB=0.30` |
| [S16_transition_plains_forest.png](assets/S16/S16_transition_plains_forest.png) | 平原↔森林过渡带：浅绿→深绿 | `transition plains<->forest tile=(-700,-768) wA=0.50 wB=0.50` |
| [S16_poi_probe.png](assets/S16/S16_poi_probe.png) | 坠毁探测器（斜插探测器框 + 面板 + 残骸 + 晶簇） | `kind=probe template=probe_buried tile=(-112,-169)` |
| [S16_poi_ruins.png](assets/S16/S16_poi_ruins.png) | 遗迹（断墙 + 石柱 + 储藏箱 + 残骸） | `kind=ruins template=ruins_wall tile=(-176,130)` |
| [S16_poi_camp.png](assets/S16/S16_poi_camp.png) | 阵营营地（储罐/发电机/电线杆/炮塔/补给箱） | `kind=camp template=camp_defense tile=(151,168)` |
| [S16_boundary_ocean.png](assets/S16/S16_boundary_ocean.png) | 海洋边界（海平面辅助水面 + 海盆） | `vshotat 856 -3072 ... 90 -18 20 ... 0.0` |
| [S16_boundary_volcano.png](assets/S16/S16_boundary_volcano.png) | 火山边界（远观火山省轮廓） | `vshotat 570 529 ... 60 -20 35` |

![平原](assets/S16/S16_plains.png)
![森林](assets/S16/S16_forest.png)
![沙漠](assets/S16/S16_desert.png)
![森林↔沙漠过渡带](assets/S16/S16_transition_forest_desert.png)
![平原↔森林过渡带](assets/S16/S16_transition_plains_forest.png)
![坠毁探测器](assets/S16/S16_poi_probe.png)
![遗迹](assets/S16/S16_poi_ruins.png)
![阵营营地](assets/S16/S16_poi_camp.png)
![海洋边界](assets/S16/S16_boundary_ocean.png)
![火山边界](assets/S16/S16_boundary_volcano.png)

> 截图用 `world.s16shot <mode> <Name>`（自建，写 `Saved/Screenshots/S16/`）；机位是代码算的：
> 群系取该群系权重最高的地块、36 m 外 / 26 m 高、12 方向遮挡检查 + 顺光；POI 取最近一个该类模板、
> 13 m 外 / 9 m 高。截图进程里把 ACharacter 临时切飞行/关重力（否则 3 s 延时会被重力拉回地面），
> 只影响该进程，不改游戏逻辑。

## 3. 没做什么 / 已知限制

1. **POI 不落盘**：`looted`/`discovered` 只在内存，读档后 POI 重新可搜刮；奖励是占位（研究包/钢锭/稀有晶体），
   没有接科技解锁或蓝图系统 —— 真正的「蓝图/配方」留给后续阶段。
2. **没有水系统**：海洋仍是 S2.1 的海盆高度场；`S16_boundary_ocean.png` 的水面是 `world.vshotat` 的可选
   `WaterZ=0` 截图辅助平面（引擎 WaterMaterial），不是游戏内水；海洋边界靠「深水走速 35% + 提示」表现，不是硬墙。
3. **POI 零件没有碰撞**：HISM 桶都是 NoCollision（与 S10.8 节点/道具一致）；玩家可以穿过墙/箱，
   只影响观感，不影响交互（交互按中心 6 m 半径判定）。
4. **S14 headless 变体**：`world.s14test` 在 `-nullrhi` 下 `step_45cm` 会失败（帧驱动计时差异），
   原验收命令 `-game -s7` 16/16 PASS；未改 S14 代码。
5. **没有做多种子矩阵**：POI 验收/密度只固定种子 `20261117`；换种子会换布局，但 2 km 验收由核心测试同口径覆盖。
6. **没有 cook/打包**：`dist/Windows` 仍是 S15 的包；S16 内容要等下一次重打才会进包。
7. **火山/海洋的「不深入」是软边界**（35% 速度），不是物理阻挡；如果需要硬门，可在 S17 地图/导航阶段加区域标记。
8. **性能基线差异**：本机 1000 机器场景历史值在 146–164 fps 间波动（S12.5 146.11 / S13.3 147.27 / S10.8 164.30）；
   S16 与 S13.3 任务基线比 +9.95%，与同机 S10.8 值同量级；POI 在该场景 0 实例，不构成 GPU 变量。

## 4. 风险

| # | 风险 | 影响 | 应对 |
|---|---|---|---|
| R-S16-1 | POI 密度 15.9/km²，后期可能显得重复 | 探索观感 | 9 模板 × 随机朝向/缩放/群系适配；密度可用 `PoiSettings::CellSizeTiles` 一调就降 |
| R-S16-2 | 过渡带植被混生依赖「道具各自地块群系」，边缘可能「半棵树」 | 视觉 | 只影响 1 格边界，截图确认渐变自然；必要时按 5×5 邻域平滑种类 |
| R-S16-3 | POI 零件无碰撞，玩家可穿墙/箱 | 观感/玩法 | 交互只看 6 m 距离；若需要阻挡，S17 给 POI 中心加 `CollisionBlockers` 实例 |
| R-S16-4 | 占位奖励不进存档 | 读档可重复搜刮 | 明确为占位；正式奖励接 S17/S19 时再加持久化（需要存档版本号） |
| R-S16-5 | 200 m 遭遇半径验收口径偏宽 | 验收严格度 | 同时报告 120 m（最差 4）与 48 m 走廊（最差 0）；如需更严，降 `CellSizeTiles` 到 192（密度 ~28/km²） |
| R-S16-6 | 海洋边界只有截图辅助水面 | 「远观」表现 | 真正的海面留 S18 音频/水系统或后续水渲染；当前用海盆 + 雾表现边界 |

## 5. 复现命令

```powershell
# 1) 核心构建 + 测试
cmake -S Tools/simtests -B build/simtests -G Ninja -DCMAKE_SUPPRESS_REGENERATION=ON
ninja -C build/simtests -j 4
ctest --test-dir build/simtests --output-on-failure
build\simtests\core_tests.exe

# 2) UE 构建（私有日志）
cmd /c build\run-ue-build-s16.bat

# 3) 自测
UnrealEditor-Cmd.exe World.uproject -run=S5SelfTest -unattended -nullrhi -log -abslog=build\s16\S5SelfTest.log
UnrealEditor-Cmd.exe World.uproject -run=S7SelfTest -unattended -nullrhi -log -abslog=build\s16\S7SelfTest.log
UnrealEditor-Cmd.exe World.uproject -run=S8SelfTest -unattended -nullrhi -log -abslog=build\s16\S8SelfTest.log
UnrealEditor.exe World.uproject -game -s7 -RenderOffscreen -ForceRes -ResX=1280 -ResY=720 -unattended `
  -nosplash -nosound -ExecCmds="DisableAllScreenMessages, world.s14test 30 1 0" -log -abslog=build\s16\s14-regression-s7.log

# 4) POI 验收 / 扫描 / 搜刮 / 环境边界
UnrealEditor-Cmd.exe World.uproject -game -nullrhi -s8 -ExecCmds="world.poitest, world.poi, quit" -log -abslog=build\s16\poi-evidence.log
UnrealEditor-Cmd.exe World.uproject -game -nullrhi -s8 -ExecCmds="world.poiloot probe, world.poiloot ruins, world.poiloot camp, quit" -log -abslog=build\s16\poi-loot.log
UnrealEditor-Cmd.exe World.uproject -game -nullrhi -s8 -ExecCmds="world.envzone ocean 4" -log -abslog=build\s16\envzone-ocean.log
UnrealEditor-Cmd.exe World.uproject -game -nullrhi -s8 -ExecCmds="world.envzone volcano 4" -log -abslog=build\s16\envzone-volcano.log

# 5) 性能
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\run-perf.ps1 -Name S16_final
powershell -NoProfile -ExecutionPolicy Bypass -File Tools\run-perf.ps1 -Headless -Name S16_headless

# 6) 截图（1920x1080；LOOK 只是截图进程里的临时观感，不写盘）
#    cmd /c build\run-s16-shots.bat / build\run-s16-poi-shots.bat
UnrealEditor.exe World.uproject -game -RenderOffscreen -ForceRes -ResX=1920 -ResY=1080 -nosplash -nosound `
  -unattended -s8 -ExecCmds="DisableAllScreenMessages, world.look sun_pitch -18, world.look exposure 9.5, `
  `world.look fog 0.025, world.s16shot plains S16_plains 3" -log -abslog=build\s16\shots\shot-plains.log
UnrealEditor.exe World.uproject ... world.s16shot transition S16_transition_forest_desert 3 ...
UnrealEditor.exe World.uproject ... world.s16shot probe/ruins/camp S16_poi_* 3 ...
```

## 6. 文件清单

```text
Source/FactorySim/Core/World/PoiGenerator.h        # 新增：POI 类别/零件/9 模板/生成器（引擎无关）
Source/FactorySim/Core/World/PoiGenerator.cpp      # 新增：256 m 格点 + 4 候选 + 出生点/群系/坡度过滤 + 确定性
Tools/simtests/tests/poi_s16_test.cpp              # 新增：7 个用例（模板/摆放/2km/确定性/区块一致/密度）
Source/FactoryGame/Public/FactoryPoiView.h         # 新增：POI 表现层组件（12 零件桶 + 发现/搜刮）
Source/FactoryGame/Private/FactoryPoiView.cpp      # 新增：按区块生成、HISM、world.poi/poitest/poiloot
Source/FactoryGame/Private/FactoryTerrainMesh.cpp  # 顶点色 R=平原/G=沙/B=森林 + 隐式岩
Source/FactoryGame/Public/FactoryTerrainMesh.h     # 注释/契约更新
Source/FactoryGame/Private/FactorySceneContentView.cpp # 群系密度表 + 平原松树 + 节点群系 + 矿种梯度统计
Source/FactoryGame/Public/FactorySceneContentView.h    # 节点 Biome / 区块密度字段
Source/FactoryGame/Private/FactoryWorldView.cpp    # PoiView 接线 + world.s16shot + world.envzone + 每帧开销日志
Source/FactoryGame/Public/FactoryWorldView.h       # PoiView 成员/接口/统计
Source/FactoryGame/Private/FactoryPlayerController.cpp # E 先搜刮 POI + 火山/海洋 35% 速度边界
Source/FactoryGame/Public/FactoryPlayerController.h    # 环境区号/采样计时 + GetEnvironmentZone
Tools/art/make_terrain_material.py                 # M_Ground/MI_Ground/MI_GroundTerrain：+ForestColor
Content/Art/Materials/{M_Ground,MI_Ground,MI_GroundTerrain}.uasset # 重新生成/保存
build/run-ue-build-s16.bat / run-s16-*.bat         # 本阶段私有构建/验收脚本（build/ 已 gitignore）
game/阶段/assets/S16/*.png                         # 10 张 1920x1080 截图
game/阶段/S16 群系与POI 完成报告.md                # 本报告
game/12 分阶段执行计划.md §5                       # S16 行
```

## 7. 结论

S16 把地表从「只有地形和矿」推进到**有 3 个可辨群系、有边界/过渡带、有 9 类手工 POI、有占位交互奖励**的世界内容：
- 地表材质/植被密度/矿种梯度三件事都有**截图 + 日志**证据；
- POI 由核心生成器确定性摆放（只读 S2，不落盘、不改存档），2 km 任意方向最差 **9 个**（验收 ≥3）；
- 9 个手工模板全部出现，三类占位奖励（蓝图/消耗品/终端文本）都能搜刮；
- 火山/海洋是**环境边界**：0 个 POI/道具，深处移动 35%，`world.envzone` 可复验；
- 构建 `Succeeded`、ctest **126/126**、S5/S7/S8 不退化（p1demo `7338158b089d2cc9` 不变）、S14 16/16、
  1080p 1000 机器 **161.92 fps**（基线 147.27，+9.95%）、headless PASS、10 张 1080p 截图。
- 未 cook/打包；POI 奖励与状态持久化、水系统、POI 碰撞留给后续阶段（见 §3/§4）。
