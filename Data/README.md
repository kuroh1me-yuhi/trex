# Data · 数据表约定（S1）

四张静态表 + 四个 JSON Schema；改数据后必须重新生成 C++ 头并跑测试。

| 文件 | 内容 | 数量（S12） |
|---|---|---|
| `items.json` | 物品：6 矿、锭、板、零件、组件、燃料、流体、研究包、33 种建筑 | 67 |
| `machines.json` | 机器：15 种 `kind`，传送带按 3 档展开为 33 条定义（含 S11 的 8 台工厂变体） | 33 |
| `recipes.json` | 配方：矿→锭→板/齿轮→电路/电机→机器，含 19 条替代配方 | 80 |
| `tech.json` | 科技 DAG：电力 14 / 物流 15 / 材料 21，共 50 节点 | 50 |
| `schema/*.schema.json` | JSON Schema draft-07，校验器实现其受控子集（未知关键字直接报错） | 4 |

> S11 追加的 8 台工厂变体：`assembler_2 / furnace_2 / crusher_2 / storage_tank_2 /
> chemical_plant_2 / refinery`（T2，建造配方要钢锭/电路/电动机这一档中间物）与
> `splitter / merger`（S12 起是真正的 1×1 流量控制机器；数据仍用 `kind=belt` 复用
> tier1 的 (tier, speed)，避免改 schema，运行期由 DefId 识别为分流/合流实体）。
> 传送带校验因此从「恰好 3 条」改成了「标准 `belt_t1..t3` 必须齐全且速度递增，
> 其他 `kind=belt` 必须原样复用某个标准档的 (tier, speed)」。

## 单位约定

- 时间一律 **10 Hz tick**（1 tick = 100 ms）：`timeTicks`、`ticksPerItem`、`ticksPerSwing`、`ticksPerCycle`。
- 功率 **kW**（整数）；发电/耗电分别记 `produceKw` / `consumeKw`。
- 距离/占地 **地块（1 m）**：`footprint.width/height`、`supplyRadius`、`turret.range`。
- 传送带速度 **件/秒**（整数），S1 为 10 / 20 / 40。
- 燃料 `fuelValue` 是**燃烧 tick 数**（煤 40、固体燃料 160），不是热值物理单位。
- 配方 `count` 是单次产出的整数件数；模拟层不做小数。

## ID 与跨表引用

- 所有 `id` 为小写蛇形（schema 强制）。JSON 里**只用字符串 id 引用**，不写数字下标。
- `gen_data_header.py` 按各表 JSON 顺序分配 `uint16_t` 下标：物品表、机器表、配方表各自独立编号。
  **machines 的 Id 与同名 building item 的 Id 不是同一个数字** —— C++ 侧按 `Key` 互查，
  例如 `FindItemDef(FindMachineDef("assembler")->Key)`。
- 约定：每个 `building` 物品必须有一台同名机器；每台机器必须有同名建造配方。
- `HandStationId = 0xFFFE` 表示手搓工位，`InvalidId = 0xFFFF` 表示空槽。
- 科技在生成头里按**拓扑序**重新编号，保证前置 Id 一定小于节点 Id（`static_assert` 检查）。

## 科技解锁模型

- 配方可用性 = `startingUnlocks.recipes` ∪ 所有 `techs[].unlocks.recipes`。
- 校验器要求**每条配方恰好被覆盖一次**：漏掉或重复解锁都报错。
- 机器本身不做独立解锁；解锁其建造配方即解锁该机器。
- 三条路线（`power` / `logistics` / `materials`）各有根节点，允许跨路线的前置
  （S11 的 `flow_control` / `bulk_fluid_storage` 就同时依赖物流与材料节点）。
- S11 起**科技表全量开放研究**：S8 的 `TechSlice` 仍然只描述 10 个 P1 节点（推荐顺序 /
  HUD 的 NEXT / `T` 键默认目标），但科技树面板与 `world.research <key>` 能研究全部 50 个节点。

## 修改流程

```powershell
# 1. 改 Data/*.json
python Tools/validate_data.py --check     # 结构 + 语义
python Tools/gen_data_header.py           # 重新生成 Source/FactorySim/Core/Generated/DataTables.h
cmake --build build/simtests && ctest --test-dir build/simtests --output-on-failure
```

- **生成头必须提交**：S2–S4 的 Core 代码直接 include 它，不读 JSON、不依赖 Python。
- 只允许在表尾追加并保持既有顺序，否则运行期 Id 变化会让旧存档对不上（S4 的迁移前提）。
- `DataTables.h` 是生成物，不要手改；`gen_data_header.py --check` 会比对是否过期。

## 当前占位与范围

- **清单第 4 项（GTNH 矿种）**：矿石物品与矿种名取自 GTNH（磁铁矿 `magnetite_ore`、黄铜矿 `chalcopyrite_ore`、煤、石料、油砂 `oilsands`、独居石 `monazite_ore`、褐铁矿 `limonite_ore`、天然气 `natural_gas`、硫磺 `sulfur`、铝土矿 `bauxite`、锂辉石 `spodumene_ore`、沥青铀矿 `pitchblende_ore`）；矿脉表见 `game/ref/GTNH 矿脉表.md`。
- `oilsands`、`limonite_ore`、`natural_gas`、`sulfur`、`bauxite`、`spodumene_ore`、`pitchblende_ore` 由采矿机开采（用户选定，无专用抽油机）；尚无配方，石油化工按 `game/11 实现方案.md` 放到 1.0；
  校验器对这些资源给“未被引用”警告（尚无配方），属预期。`limonite_ore` 有 `limonite_ingot`（与 `iron_ingot` 同族的第二条铁矿路线）。
- `water` 标记 `source: true`（环境水源），取水泵 P2 再做；`steam` 由化工厂产出，暂无消耗方。
- 流体在 P1 按物品模拟，储罐只接受 `category=fluid`。
- **分流器/合流器（S12）**：数据上沿用 `kind=belt` 的 tier1 档，但建造后是 1×1 的
  流量控制机器实体（`BuildMachine`，不进 `BeltData`）。分流器 1 进 3 出、按前/右/左
  轮询且堵口跳过；合流器 3 进 1 出、按输入公平轮询；全堵时回压不吞件。
- **范围口径**：`game/11 实现方案.md` 的 MVP 上限是 15 种机器 / 30 科技，本表按“够 P0–P1 用”设计，
  不按 40 机器 / 60 科技的 1.0 目标铺量。P2 扩内容时在表尾追加，不改现有 id。

相关文档：`game/11 实现方案.md` 第 4/5/7 节、`game/12 分阶段执行计划.md` S1 任务卡。
