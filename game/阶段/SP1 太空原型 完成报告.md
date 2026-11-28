---
title: SP1 太空原型 完成报告
tags:
  - 阶段报告
  - 太空
  - 模拟
status: 完成
owner: SP1 太空原型
updated: 2026-11-16
---

# SP1 太空扩展原型 · 完成报告

> [!success] 结论
> **Phase 1 按 game/14 第 8 节交付完成**：数据表新增 11 种太空资源（+ 复用 S1 的 rare_ore，合计设计里的 12 种）与 8 台机器（+8 条建造物品），18 条新配方、12 个新科技节点；新增 `Source/FactoryGame/Core/Space/` 纯 C++20 模拟（10 Hz 命令队列 / 航班 / 太阳能 / 巨构进度 / 快照 / 校验和）；新增 **12 个 `space.*` 用例**，测试二进制 **66/66** 全绿（原 54 + 12）；100 节点/100 链接基准 **600 tick = 1.412 ms（2.35 µs/tick）**；**validate / gen header / ctest / UE 构建 Result: Succeeded** 全部真跑通过。
>
> 数据口径：设计里的 12 种资源中，`rare_ore` 在 S1 已存在，实际新增 11 条资源；schema 又强制「每台机器必须有同名 building 物品」，所以 `items.json` 实际 **+19 条**（11 资源 + 8 建造物品），不是 12 条。没有改 schema。

| 项 | 值 |
|---|---|
| 阶段 | SP1 太空扩展原型（P3 主线的前置原型） |
| 窗口 | 太空扩展 Phase 1（并行轨道） |
| 日期 | 2026-11-16 |
| 依赖 | S1 数据表 / S3 `ItemStack` 风格 / S4 快照契约 / S1 报告的数据表流程 |
| 验收 | 5/5：validate / gen header / ctest / bench / UE 构建 |
| 需要引擎 | 仅编译验证；Phase 1 不做 UE 表现 |
| 提交前缀 | `SP1: ` |

## 1. 做了什么

### 1.1 数据（`Data/*.json`，未改 schema）

| 表 | 改前 | 改后 | 增量 |
|---|---:|---:|---:|
| `items.json` | 40 | 59 | +19（11 种太空资源 + 8 条建造物品） |
| `machines.json` | 17 | 25 | +8 |
| `recipes.json` | 51 | 69 | +18（9 条资源/中间品 + 8 条建造 + 1 条替代） |
| `tech.json` | 32 | 44 | +12（power 14 / logistics 13 / materials 17） |

- 12 种设计资源：`titanium_ore`、`titanium_ingot`、`helium3`、`rare_ore`（复用 S1）、`antimatter`、`orbital_alloy`、`megastructure_frame`、`rocket_fuel`、`satellite_part`、`drone_part`、`elevator_cable`、`research_satellite`。
- 8 台机器和同名建造物品：`launch_pad`、`orbital_core`、`solar_satellite`、`asteroid_miner`、`drone_port`、`space_elevator`、`particle_collider`、`restart_array_node`。
- 所有新配方都挂到某个新科技上；校验器的「配方恰好被初始解锁或某个科技覆盖一次」通过。新增替代配方 `megastructure_frame_alt`（反物质焊接巨构，`alternativeOf` 指向 `megastructure_frame`）。
- 新科技 DAG 按设计串成主线，并从旧三条路线各挂 2 个前置（`power_basics`/`logistics_basics`、`circuitry`、`steel_processing`、`chemistry_basics`、`advanced_automation`），避免单线卡死。

#### 机器映射（schema 只有 15 种 kind、footprint 上限 5×5）

| 机器 | kind | 占地 | 耗电 | 说明 |
|---|---|---|---:|---|
| `launch_pad` | assembler | 5×5 | 300 kW | 借用 assembler 的 crafting 槽；点火在 SpaceWorld |
| `orbital_core` | chest | 3×3 | 50 kW | 用 chest 的 24 格承载轨道货物缓冲 |
| `solar_satellite` | power_pole | 2×2 | 0 | 数据层只登记为供电节点；发电在 SpaceWorld |
| `asteroid_miner` | miner | 3×3 | 350 kW | `extraction.oreTypes` 只能填现有 6 类，填 `rare` |
| `drone_port` | chest | 3×3 | 80 kW | 16 格无人机货物缓冲 |
| `space_elevator` | chest | 5×5 | 900 kW | 48 格；连续运输留给 Phase 2 |
| `particle_collider` | chemical | 5×5 | 1500 kW | chemistry 工位：稀有矿 → 反物质 |
| `restart_array_node` | assembler | 5×5 | 2500 kW | 设计 7×7 超出 schema 上限 5×5，Phase 1 按 5×5 |

#### 新增科技（12）

| 节点 | 路线 | 成本 | 前置 | 解锁 |
|---|---|---:|---|---|
| `rocketry` | power | 60 | power_basics, logistics_basics | launch_pad, rocket_fuel |
| `orbital_platform` | logistics | 70 | rocketry, storage_basics | orbital_core |
| `satellite_power` | power | 75 | orbital_platform, grid_layout | solar_satellite, satellite_part, research_satellite |
| `asteroid_scan` | materials | 70 | orbital_platform, circuitry | asteroid_miner |
| `asteroid_mining` | materials | 80 | asteroid_scan | titanium_ingot |
| `drone_logistics` | logistics | 85 | orbital_platform, belt_2 | drone_port, drone_part |
| `space_elevator` | logistics | 100 | drone_logistics, steel_processing | space_elevator, elevator_cable |
| `orbital_alloy` | materials | 95 | asteroid_mining, steel_processing | orbital_alloy |
| `antimatter` | materials | 110 | orbital_alloy, chemistry_basics | antimatter, particle_collider |
| `megastructure_engineering` | power | 120 | space_elevator, antimatter | megastructure_frame |
| `restart_array` | power | 140 | megastructure_engineering, research_basics | restart_array_node |
| `universe_reset` | power | 160 | restart_array, advanced_automation | megastructure_frame_alt |

### 1.2 `Source/FactoryGame/Core/Space/`（纯 C++20，无 UE 头）

```text
Source/FactoryGame/Core/Space/
├── SpaceTypes.h       # SpaceNodeId/SpaceLinkId/NodeKind/SpaceNode/SpaceLink/
│                      # SpaceCommand/SpaceNodeSetup/SpaceSnapshot/ItemStack
└── SpaceWorld.h/.cpp  # 10 Hz tick、命令队列、航班、太阳能、巨构、Snapshot/Checksum
```

**ItemStack 的选择**：太空层自带与 `World::Sim::ItemStack` 同构的 4 字节结构
（`uint16 ItemId + uint16 Count`，`0xFFFF` 为空），不 include `FactorySim/Core/Sim/Machine.h`。
理由：Space 是独立模拟，Phase 1 不想为了一个值类型把它绑到 FactorySim 的模块头/导出宏；
两者字段与 Id 空间一致，Phase 2 适配层可以逐字段转换。`SpaceTypes.h` 也不 include
`Generated/DataTables.h`，真实物品 Id 和燃料规则由宿主通过 `SpaceWorldConfig` 注入。

**一个 Tick 的系统顺序**（`SpaceWorld::Tick`）：

1. `++Tick`，按入队顺序执行 `AddNode / AddLink / Launch / SendDrone / AddPower`；
2. 太阳能：每个 `SolarSatellite` 按 `轨道效率(0..3) = 40/70/100/130%`、每板 10 电力/tick 给自己的缓冲充电；
3. 航班：每条链接 `Progress +1`；到达后把货物加入目标节点（放不下则停在到达点等待，不丢货）；
4. 巨构：每个 `RestartArray` 在「有电 + 有 FeedItem」时进度 +1，直到 `ProgressTarget`（默认 6000 tick = 10 分钟）；断电/断料只暂停，不倒退。

命令语义与返回：

| 命令 | 成功条件 | `Value` |
|---|---|---:|
| `AddNode` | kind/坐标/orbit/容量/初始库存合法；节点数 < 256 | 新节点 Id |
| `AddLink` | 两端存在且不同、无重复、capacity 1..200、travel 1..10000 | 新链接 Id |
| `Launch` | 源是 LaunchSite、有链接、链接空闲、货 ≤ capacity、有火箭燃料、有电 | 发出件数 |
| `SendDrone` | 源是 DronePort、有链接、链接空闲、货 ≤ capacity、有电 | 发出件数 |
| `AddPower` | 目标存在、power > 0 | 实际入电量（受容量限制） |

- `LastCommandResults()` 与 S3 一样在每次 Tick 开头清空；失败给稳定英文 `Error` 文本（不要依赖文案分支）。
- `Snapshot()` 返回节点/链接/统计/tick/`SpaceChecksum` 的完整副本，Phase 2 的 S4 v3 可直接序列化。
- `Checksum()` 用固定 FNV-1a 混合 tick、统计、所有节点字段与所有链接字段；纯整数，无 float/RNG/时间。
- `AdvanceMilliseconds/AdvanceMicroseconds` 与 S3 一样用整数微秒累加、每帧最多补 3 步。

### 1.3 测试（`Tools/simtests/tests/space_test.cpp`，12 个用例）

| 用例 | 覆盖 |
|---|---|
| `space.launch_arrival` | 发射扣货/扣燃料/扣电，5 tick 后到货，链接释放 |
| `space.launch_flight_time` | TravelTicks=8 的精确到货 tick（发射 tick 走第 1 格） |
| `space.drone_throughput` | 无人机港 → 轨道核心，30 tick 内 3 班/15 件，忙时拒绝 |
| `space.link_capacity` | 超过链接容量拒绝且零状态变化；等于容量接受 |
| `space.launch_power` | 无电不能发射；补足 20 电后发射成功且电力归零 |
| `space.storage_capacity` | 目标 199/200，航班到达后等待空间，不溢出/不丢货 |
| `space.solar_orbit` | 4 个轨道 0..3 × 2 块板：8/14/20/26，且严格递增 |
| `space.megastructure_power_pause` | 断电暂停、补电继续、进度不倒退、消耗巨构件 |
| `space.megastructure_feed_pause` | 断料暂停、不倒退、电力不被继续扣 |
| `space.deterministic_replay` | 同命令序列（Tick 与 AdvanceMilliseconds 两种帧切分）checksum 一致；不同参数不同 |
| `space.command_validation` | 空世界、坏 Id、坏 kind/orbit/太阳能板、重复初始物品、错工位、坏命令类型、256 节点上限 |
| `space.advance_timing` | 10 Hz 累加器、250 ms→2 步、99999 us、每帧最多 3 步 |

### 1.4 基准（`core_tests.exe --bench space`）

- 100 节点（25 太阳能 / 25 无人机港 / 25 轨道核心 / 25 小行星）、100 条链接（capacity 10、travel 5）。
- 600 tick、每 tick 25 条 `SendDrone` 命令；实测见第 2 节。
- 复杂度：节点/链接都是线性扫描；Phase 1 的 256/512 上限足够，未做空间索引。

### 1.5 生成头

`python Tools/gen_data_header.py` 已重新生成 `Source/FactorySim/Core/Generated/DataTables.h`：
59 items / 25 machines / 69 recipes / 44 techs / 10 starting recipes；
`--check` 与数据一致。S1 的 `DataTablesSmoke`（`data.tables_smoke`）在新数据下通过。

## 2. 怎么验证（实际命令与输出）

`$PY = C:\Users\user\.dsh\dsh-runtimes\dsh-next-primary-runtime\dependencies\python\python.exe`

### 2.1 数据校验

```text
PS> & $PY Tools/validate_data.py --check
world 数据校验
  data: E:\gameset\Data
  schema: JSON Schema draft-07（受控子集，未知关键字会报错）

  table        count  minimum
  items           59       20
  machines        25       15
  recipes         69       25
  techs           44       30
  machine kinds   15       15

  科技路线: power=14, logistics=13, materials=17（总 44，最大深度 10）
  配方: 69 条（替代 19，初始解锁 10）
  传送带: belt_t1(tier=1, 10/s), belt_t2(tier=2, 20/s), belt_t3(tier=3, 40/s)

  警告 1 条:
    [WARN] [item.not_extractable] ore item crude_oil (type=oil) is not in any miner's oreTypes

  [OK] 全部检查通过
EXITCODE=0
```

### 2.2 生成头

```text
PS> & $PY Tools/gen_data_header.py
[OK] 已生成 E:\gameset\Source\FactorySim\Core\Generated\DataTables.h (59 items, 25 machines, 69 recipes, 44 techs, 10 starting recipes)
EXITCODE=0

PS> & $PY Tools/gen_data_header.py --check
[OK] 生成头与数据一致：E:\gameset\Source\FactorySim\Core\Generated\DataTables.h (59 items, 25 machines, 69 recipes, 44 techs)
EXITCODE=0
```

### 2.3 CMake / CTest / 测试二进制

```text
PS> cmake -S Tools/simtests -B build/simtests -G Ninja
-- core: ...;E:/gameset/Source/FactoryGame/Core/Space/SpaceWorld.cpp;...
-- Configuring done
-- Generating done
EXITCODE=0

PS> cmake --build build/simtests
[..] Building CXX object CMakeFiles/core.dir/E_/gameset/Source/FactoryGame/Core/Space/SpaceWorld.cpp.obj
[..] Building CXX object CMakeFiles/core_tests.dir/tests/space_test.cpp.obj
[..] Linking CXX executable core_tests.exe
EXITCODE=0

PS> ctest --test-dir build/simtests --output-on-failure
Test project E:/gameset/build/simtests
    Start 1: core_tests
1/1 Test #1: core_tests .......................   Passed    3.71 sec

100% tests passed out of 1
Total Test time (real) =   3.72 sec
EXITCODE=0

PS> .\build\simtests\core_tests.exe
[==========] 66 test(s) ran, 66 passed, 0 failed
EXITCODE=0
```

12 个 `space.*` 全部 OK：

```text
[ RUN      ] space.launch_arrival
[       OK ] space.launch_arrival
[ RUN      ] space.launch_flight_time
[       OK ] space.launch_flight_time
[ RUN      ] space.drone_throughput
[       OK ] space.drone_throughput
[ RUN      ] space.link_capacity
[       OK ] space.link_capacity
[ RUN      ] space.launch_power
[       OK ] space.launch_power
[ RUN      ] space.storage_capacity
[       OK ] space.storage_capacity
[ RUN      ] space.solar_orbit
[       OK ] space.solar_orbit
[ RUN      ] space.megastructure_power_pause
[       OK ] space.megastructure_power_pause
[ RUN      ] space.megastructure_feed_pause
[       OK ] space.megastructure_feed_pause
[ RUN      ] space.deterministic_replay
[       OK ] space.deterministic_replay
[ RUN      ] space.command_validation
[       OK ] space.command_validation
[ RUN      ] space.advance_timing
[       OK ] space.advance_timing
```

### 2.4 基准

```text
PS> .\build\simtests\core_tests.exe --bench space
[space] bench: 100 nodes / 100 links, 600 ticks in 1.412 ms (2.353 us/tick), checksum 67c0a02480477ccb
[  BENCH   ] space                         1.539 ms
```

### 2.5 UE 构建（MSVC/UBT）

```text
PS> cmd /c E:\gameset\build\run-ue-build.bat
...
Target is up to date
Result: Succeeded
Total execution time: 0.76 seconds
EXIT=0
```

本机证据（同一工作区，2026-11-16 12:57:37 的绿色构建产物）：

```text
Intermediate\Build\Win64\x64\UnrealEditor\Development\FactoryGame\SpaceWorld.cpp.obj
  Size   747,995 bytes
  Time   2026-11-16 12:57:37
```

> `run-ue-build.bat` 用 `-WaitMutex -NoUBA` 和并行窗口串行化；上面的私有日志存于
> `build/ue-build-space.log`（共享的 `build/ue-build.log` 会被最后一次构建覆盖）。
> `SpaceWorld.cpp.obj` 已由 UBT/MSVC 生成，说明新 Core 在 UE 构建里真实编译通过，不只是 CMake/MinGW 通过。
> 最终 `Result: Succeeded / EXIT=0`。

## 3. 没做什么（Phase 1 冻结线）

- **没有 UE 表现**：没有太空 HUD/轨道视图/卫星模型/特效/输入；`Source/FactoryGame/Public|Private` 一行未改（构建期间其它窗口的改动不属于 SP1）。
- **没有接 S3 真实产线**：`launch_pad` 还没有从相邻库存取货、没有把 `Launch` 接到 `USimSubsystem`；SpaceWorld 只留命令/快照接口。
- **没有存档 v3 / ApplySnapshot**：`SpaceSnapshot` 只定义了字段，S4 的 v2→v3 迁移与航班进度持久化留给 Phase 2（设计第 7 节）。
- **没有小行星程序化生成/自动采矿**：测试/基准用固定场景 + `AddNode` 初始库存。
- **没有节点间电力路由**：Phase 1 电力是节点本地的；太阳能只给本节点蓄电，`AddPower` 是测试/宿主注入入口。
- **没有太空电梯连续运输、无人机数量/航程、太空战斗**：只有链接的离散航班与容量。
- **没有科技研究接入**：12 个科技只是数据/生成头；S8 的 P1 科技切片未扩大。
- **没有改 schema、没有改 `Tools/simtests/CMakeLists.txt`**：`Source/*/Core/**/*.cpp` 的既有 GLOB_RECURSE 自动收录 `Space/*.cpp`，测试文件也由既有 `tests/*.cpp` 通配收录，因此不需要改构建脚本。

## 4. 风险与待决策

| # | 风险/决策 | 影响 | 处理/建议 |
|---|---|---|---|
| R-SP1-1 | schema 的 `oreType` 必须恰好覆盖 6 种旧矿型，新增钛矿无法作为 `ore` | `titanium_ore` 暂按 `material` 登记 | Phase 2 扩 schema（新增 oreType + 矿工枚举）时迁移；当前不改 schema、不破坏 S1 |
| R-SP1-2 | machine.schema 的 footprint 上限 5×5 | `restart_array_node` 从设计 7×7 压到 5×5 | Phase 2 扩 footprint 上限或在 UE 层用多格组合；数据 Id 不变 |
| R-SP1-3 | 15 种 kind 里没有 space miner/drone port/巨构等专用 kind | 8 台机器借 `assembler/chest/power_pole/miner/chemical` | 只影响 S3 行为（太空机器暂不进入 P1 产线）；Phase 2 增加 kind 需同时扩校验器/生成器/S3 分支 |
| R-SP1-4 | `items.json` 实际 +19 而不是 12 | 审核数字时容易被误判 | 11 资源 + 8 建造物品是 schema 强制；报告与提交说明写清（见 §1.1） |
| R-SP1-5 | 物料/配方数值是纸面平衡，没有跑长期生产 | 成本/耗时可能偏乐观 | Phase 2 用真实 S3 产线 + 10 分钟循环回改；只改数值不改 Id |
| R-SP1-6 | 节点电力不跨节点 | 太阳能节点不能给远处发射台供电 | Phase 2 做太空电网/`OrbitalCore` 分配；Phase 1 用 `AddPower` 保证测试可重复 |
| R-SP1-7 | 每条链接一次只能有一个航班 | 吞吐上限 = capacity/travel；无人机数量/并行航班未建模 | 先按离散包验证；Phase 2 加 `DronesAvailable`/多航班槽 |
| R-SP1-8 | 航班到货时刻有「发射 tick 走第 1 格」的约定 | 与直觉的 `T+TravelTicks` 差 1 tick | 已在测试/头文件说明；Phase 2 若改语义必须升 `SpaceApiVersion` |
| R-SP1-9 | 科技按拓扑序重编号，追加新科技会让部分旧科技数字 Id 变化 | 旧存档若直接存数字科技 Id 会错位 | S4 已用字典 Key 映射；SP1 不写存档；不要用 JSON 下标当稳定 Id |
| R-SP1-10 | 没有 ApplySnapshot/校验 | Phase 2 读档可能载入坏快照 | 在 S4 v3 加验证：节点/链接上限、Id 连续、链接端点存在、航班 Progress ≤ TravelTicks、库存上限 |
| R-SP1-11 | 测试/基准用固定场景，不覆盖真实小行星分布 | 平衡与性能结论只代表原型 | Phase 2 接 S3 产线和 S2 小行星数据后再跑基准 |
| D-SP1-1 | 巨构目标默认 6000 tick（10 分钟） | 单测可覆盖 `ProgressTarget` | 保持设计值；测试用小目标，不偷改规则 |
| D-SP1-2 | `RocketFuelItem` 是否由 SpaceWorld 自己查 DataTables | 当前由宿主注入，未注入时允许无燃料发射 | 正式接入必须传 `Data::FindItemId("rocket_fuel")`；Phase 2 可在构造函数断言 |
| D-SP1-3 | 航天机器是否进入 S3 电网 | 现在 `orbital_core/orbital...` 的 `consumeKw` 只是数据 | 等太空层真正接入 `SimWorld` 时再决定是否让 S3 电网感知这些机器 |

## 5. 给 Phase 2 的接口清单

### 5.1 数据 Id（稳定，追加不重排）

- 资源：`titanium_ore`、`titanium_ingot`、`helium3`、`antimatter`、`orbital_alloy`、`megastructure_frame`、`rocket_fuel`、`satellite_part`、`drone_part`、`elevator_cable`、`research_satellite`（`rare_ore` 复用 S1）。
- 建造物/机器（同名）：`launch_pad`、`orbital_core`、`solar_satellite`、`asteroid_miner`、`drone_port`、`space_elevator`、`particle_collider`、`restart_array_node`。
- 关键配方：`rocket_fuel`、`titanium_ingot`、`orbital_alloy`、`satellite_part`、`drone_part`、`elevator_cable`、`megastructure_frame`、`megastructure_frame_alt`、`antimatter`、`research_satellite`。
- 科技 Key：`rocketry` → `orbital_platform` → `satellite_power` / `asteroid_scan` / `drone_logistics` → … → `universe_reset`；用 `Data::FindTechId(key)`，不要存数组下标。

### 5.2 SpaceWorld 公开面

```cpp
SpaceWorldConfig Config;
Config.RocketFuelItem = Data::FindItemId("rocket_fuel"); // 必须注入
Space::SpaceWorld World(Config);

World.Enqueue(Space::SpaceCommand::AddNode(Setup));   // Setup: kind/x/y/orbit/panels/
                                                       //        初始库存/feedItem/progressTarget
World.Enqueue(Space::SpaceCommand::AddLink(From, To, Capacity, TravelTicks));
World.Enqueue(Space::SpaceCommand::Launch(From, To, ItemId, Count));
World.Enqueue(Space::SpaceCommand::SendDrone(From, To, ItemId, Count));
World.Enqueue(Space::SpaceCommand::AddPower(Node, Power));
World.Tick(); // 或 AdvanceMilliseconds(delta)
const Space::SpaceSnapshot Snap = World.Snapshot(); // 节点/链接/统计/checksum
const std::uint64_t Sum = World.Checksum();
```

- 节点类型：`OrbitCore / Asteroid / ElevatorTop / LaunchSite / SolarSatellite / DronePort / RestartArray`（后 3 个是 Phase 1 补充，Phase 2 扩 schema kind 时对齐）。
- 巨构：`AddNode` 时设置 `Kind=RestartArray`、`FeedItem=Data::FindItemId("megastructure_frame")`、`ProgressTarget`；每 tick 消耗 1 件 + 5 电，进度 +1。
- `ItemStack` 转换：`World::Sim::ItemStack { uint16 ItemId; uint16 Count; }` ↔ `World::Space::ItemStack` 同构，逐字段赋值即可（Phase 2 适配层做，Space 不 include Sim）。

### 5.3 S4 存档 v3 必存字段

- 头部：`SpaceApiVersion`、`SpaceChecksum`（调试/回归，不作强校验）。
- 节点：Id/Kind/X/Y/Orbit/SolarPanels/PowerStored/PowerCapacity/Storage（ItemId+Count，≤4）/Progress/ProgressTarget/FeedItem/bCompleted。
- 链接：Id/From/To/Capacity/TravelTicks/Progress/CargoItem/CargoCount/bInFlight（**航班进度必须存**，否则读档丢货）。
- 统计：`SpaceStats` 9 个计数（可选，但不存会让报表从 0 开始）。
- 读档顺序：先 `ApplySnapshot`（Phase 2 新增，失败保持原世界）再进 tick；不要保存命令队列/`StepAccumulatorUs`/`LastCommandResults`。

### 5.4 UE/主线接入

1. `USimSubsystem` 持有 `World::Space::SpaceWorld`，与 `SimWorld` 同一 10 Hz tick；Space 不依赖 UE。
2. `launch_pad` 相邻库存 → 生成 `Launch`；`orbital_core`/`drone_port` 的货物 → `SendDrone`；地表→轨道的连续运输（`ElevatorTop`）留到 Phase 2。
3. 建议在 `Source/FactoryGame/Core/Space/` 增加 `SpaceBridge.{h,cpp}` 做 `Sim::ItemStack` 转换与命令生成，不改 Space 核心。
4. HUD/轨道视图只读 `Snapshot()`；不要在 UI 线程写 SpaceWorld。
5. 性能：100 节点/100 链接 2.43 µs/tick（Debug MinGW）；UE 侧接 10 Hz 只占极小预算，但 Phase 2 仍应在 S6 基准中加太空项。

## 6. 文件清单

```text
Data/
├── items.json                  # 40 -> 59（+19：11 资源 + 8 建造）
├── machines.json               # 17 -> 25（+8）
├── recipes.json                # 51 -> 69（+18，含 1 条替代）
└── tech.json                   # 32 -> 44（+12）

Source/FactoryGame/Core/Space/
├── SpaceTypes.h
├── SpaceWorld.h
└── SpaceWorld.cpp

Source/FactorySim/Core/Generated/DataTables.h   # 重新生成（59/25/69/44/10）

Tools/simtests/tests/space_test.cpp             # 12 个 space.* + bench("space")

game/阶段/SP1 太空原型 完成报告.md
game/12 分阶段执行计划.md                        # 进度表 +SP1 一行
```

未修改：`Data/schema/**`、`Tools/validate_data.py`、`Tools/gen_data_header.py`、`Tools/simtests/CMakeLists.txt`、`Source/FactoryGame/Public|Private`、`Source/FactorySim/Core`（除生成头）、`Tools/art/**`、`Content/**`、`Config/**`。
