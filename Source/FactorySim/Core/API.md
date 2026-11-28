# FactorySim 模拟核心 API 契约（S3）

> 本文件是 `Source/FactorySim/Core/Sim/` 的公开契约，S4 存档、S5 UE 适配层、S7 建造系统都以这里为准。
> 实现是**纯 C++20**，不 include 任何 Unreal 头文件；所有数量/进度/电量都是整数，不使用浮点。
> 版本：`SimApiVersion = 1`（定义在 `SimWorld.h`）。

## 1. 文件与命名空间

```text
Source/FactorySim/Core/Sim/
├── Random.h        # SplitMix64 确定性 RNG + Hash64（仅头文件）
├── Machine.h       # Machine / ItemStack / MachineStatus / 数据表查找
├── Machine.cpp     # 配方/采矿/研究/燃料/缓冲逻辑 + TickMachines
├── Belt.h          # BeltItem / Belt / 方向 / 定点进度常量
├── Belt.cpp        # 传送带推进、交接、堵塞 + TickBelts
├── Inserter.h      # 机械臂方向工具
├── Inserter.cpp    # 机械臂状态机 + TickInserters + 取放
├── PowerGrid.h     # 供电塔覆盖/发电负载/供电百分比
├── PowerGrid.cpp   # 每塔半径覆盖 + 每步供电计算
├── SimWorld.h      # 命令/快照/科技/统计/SimWorld
└── SimWorld.cpp    # 命令执行、地块索引、快照/校验和、系统顺序
```

命名空间：`World::Sim`。数据表定义在 `World::Data`（S1 生成头 `DataTables.h`）。
include 路径从 `Source` 开始：

```cpp
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/Sim/Inserter.h"
```

## 2. 时间模型

| 常量 | 值 | 含义 |
|---|---:|---|
| `TicksPerSecond` | 10 | 模拟频率 |
| `StepMilliseconds` | 100 | 固定步长 |
| `StepMicroseconds` | 100000 | 固定步长（微秒） |
| `MaxCatchUpSteps` | 3 | 每次 `Advance*` 最多补的步数 |

```cpp
SimWorld World(Seed);
World.Enqueue(Command);
const int Steps = World.AdvanceMilliseconds(DeltaMs); // 0..3
```

- 累加器是 `int64` 微秒，**不是 float**；`PendingStepMicroseconds()` 返回 0..99,999。
- 一帧最多补 3 步；达到 3 步后仍有积压时把积压丢弃到 99,999 us，避免追帧雪崩。
- `Step()` 直接跑一步（不走累加器），测试/服务器可用。
- `Tick()` = 已完成的固定步数；第一个 `Step()` 后为 1。
- 系统顺序（每个 `Step` 内固定）：
  1. `++Tick`，应用命令队列（按入队顺序）；
  2. 结构变化了才重建供电塔覆盖表；
  3. 供电（发电机烧燃料、算发电/覆盖负载、写 `SupplyPercent`）；
  4. 机器配方（熔炉/组装机/破碎机/铸造厂/化工厂/采矿机/研究所/发电机状态）；
  5. 传送带（下游优先）；**分流器/合流器（S12）**；机械臂；
  6. 科技/事件（研究点入账、统计、事件日志）。

## 3. 命令

命令是**值类型**，在下一次 `Step` 开头按入队顺序执行。同一命令序列 + 同一种子 + 同一 tick 对齐 = 逐位相同结果。

```cpp
struct SimCommand {
    SimCommandType Type;
    int32 X, Y;              // 目标地块（机器=脚点；传送带=该格）
    uint16 DefId;             // BuildMachine 的 MachineDef::Id
    uint16 RecipeId;          // BuildMachine / SetRecipe
    uint16 ItemId;            // InsertItems / SeedBeltItem / SetMinerOutput
    uint16 TechId;            // StartResearch
    uint32 Count;             // InsertItems 数量
    uint8  Rotation;          // 机器朝向 0..3（同时用于 BuildBelt 的方向）
    uint8  Tier;              // BuildBelt 1..3
    uint16 Progress;          // SeedBeltItem 的 0..1000 定点进度
};
```

工厂函数（推荐用它们构造）：

```cpp
SimCommand::BuildMachine(X, Y, DefId, Rotation = 0, RecipeId = InvalidId);
SimCommand::BuildBelt(X, Y, Tier = 1, Direction = 0);
SimCommand::RemoveTile(X, Y);
SimCommand::SetRecipe(X, Y, RecipeId);
SimCommand::InsertItems(X, Y, ItemId, Count);
SimCommand::SeedBeltItem(X, Y, ItemId, Progress); // 调试/基准/测试
SimCommand::SetMinerOutput(X, Y, ItemId);
SimCommand::StartResearch(TechId);
SimCommand::CancelResearch();
```

### 3.1 命令语义

| 命令 | 成功条件 | 结果 `Value` |
|---|---|---:|
| `BuildMachine` | Def 存在、不是 Belt、Rotation 0..3、占地全部为空、配方（如有）存在且工位匹配、坐标在 ±1,000,000 地块内 | 新机器槽位 `EntityId` |
| `BuildBelt` | Tier 1..3、Direction 0..3、该格为空、坐标合法 | 新传送带槽位 `EntityId` |
| `RemoveTile` | 该格有机器（删整台，含占地）或传送带 | 被删槽位 |
| `SetRecipe` | 目标是 Crafter；`RecipeId=Invalid` 表示清空；否则配方存在且工位匹配 | 配方 Id |
| `InsertItems` | 目标是箱子/发电机/研究所/Crafter；物品存在 | 实际加入件数 |
| `SeedBeltItem` | 该格有传送带、物品存在、进度 0..1000、不违反 250 间距/4 件上限 | 0 |
| `SetMinerOutput` | 目标是采矿机、物品存在 | 0 |
| `StartResearch` | 科技存在、未研究、前置已研究 | 科技 Id |
| `CancelResearch` | 总是成功（清空当前研究） | 0 |

- 机器占地：`BuildMachine` 用 `MachineDef::Width/Height` 与 Rotation 计算；奇数旋转交换宽高。
- 拆除机器会**丢弃**其中的输入/输出/箱内物品（S3 不做掉落物；S7 可在这里加）。
- 传送带与机器不能同格；机器之间不能重叠。
- 坐标为全局地块坐标（`int32`），不是区块内局部坐标；S3 不关心区块，S5/S7 负责把区块坐标换算成全局地块。

### 3.2 结果与拒绝

```cpp
const std::vector<CommandResult>& SimWorld::LastCommandResults() const;
struct CommandResult { SimCommand Command; bool bOk; int32 Value; const char* Error; };
```

- 每次 `Step` 开头清空，只保留本步执行的命令结果。
- 失败时 `bOk=false`、`Error` 为英文静态字符串（如 `"tile occupied"`），并计入 `CommandsRejected`、产生 `CommandRejected` 事件。
- **不要在逻辑里依赖 `Error` 的文本**；需要分支时用 `bOk`/`Value`。错误文本只给日志/UI。

## 4. 实体与 ID

- `using EntityId = uint32_t`，`InvalidEntityId = 0xFFFFFFFF`。
- 机器与传送带分别存在 `std::vector<Machine>` / `std::vector<Belt>` 里，**下标就是 `EntityId`**。
- 拆除只把实体标为 `bAlive=false` 并清空，**不复用槽位**：同一次运行里 ID 稳定，读档也能原样恢复。
- 代价：长期反复建造/拆除会让数组出现空槽（内存增长）；P1 若需要压缩，必须同时重映射 ID/存档，见风险 R-S3-4。
- 机器不是 Actor、不每帧 Tick；渲染层用 `Machine::DefId` + 实例化网格自己映射。

## 5. 快照（S4 存档的核心）

```cpp
struct WorldSnapshot {
    uint32 SimApiVersion;     // 必须 == SimApiVersion
    uint64 Tick;
    uint32 Seed;
    uint64 RngState;          // Random::GetState()
    TechState Tech;           // Points / CurrentTech / Researched[32]
    SimStats Stats;           // 统计（可选保存；读档后由 ApplySnapshot 重算计数）
    PowerSummary Power;       // 派生值，仅 UI；读档后下个 tick 重算
    std::vector<Machine> Machines; // 下标 = EntityId，含死槽
    std::vector<Belt> Belts;       // 下标 = EntityId，含死槽
    uint64 Checksum;
};

WorldSnapshot SimWorld::BuildSnapshot() const;
bool SimWorld::ApplySnapshot(const WorldSnapshot&, const char** OutError = nullptr);
uint64 SimWorld::Checksum() const;
```

### 5.1 `ApplySnapshot` 契约

- 校验 `SimApiVersion`、机器 Def/配方/工位、Rotation、占地不重叠、机器不压传送带、物品 Id、缓冲数量、传送带 Tier/Direction/物品间距、坐标边界。
- 失败返回 `false`，写 `OutError`，**世界保持原样**（先构造临时数组/索引，成功后整体替换）。
- 成功后：重建地块索引、供电塔覆盖表、传送带下游顺序；**清空命令队列、命令结果、事件、时间累加器**。
- `Stats` 的计数（产量/消耗/跨格次数/命令数）从快照恢复；`MachineCount`/`BeltCount`/`BeltItemCount` 重算。
- 快照可以包含死槽；S4 也可只写存活实体，但读档时必须按原槽位放回（或自己重映射并同步更新存档里的槽位）。
- `Checksum` 只用于调试/回归/读档比对，**不是 CRC**；S4 自己的文件 CRC 另做。

### 5.2 校验和覆盖范围

`Checksum()` 覆盖：tick、seed、RNG 状态、科技（点数/当前/已研究位）、累计统计、所有存活机器（槽位、Def/Recipe、坐标/旋转、缓存配置、状态/供电/进度/缓冲/燃料/机械臂状态）、所有存活传送带（槽位/坐标/方向/等级/物品）。

不覆盖：`StepAccumulatorUs`、命令队列、命令结果、事件、地块索引、供电覆盖表、传送带临时喷射缓冲——这些都是派生/瞬态数据。

## 6. 系统规则

### 6.1 供电（`PowerGrid`）

- 节点 = `ConsumeKw > 0`、`ProduceKw > 0` 或 `Kind == PowerPole` 的机器。
- 覆盖规则（P1 可调，**无电线**）：
  - 每座供电塔（`Kind == PowerPole && SupplyRadius > 0`）以**占地中心为圆心**，覆盖半径 `SupplyRadius`（当前 6 格）内的所有耗电机器；
  - 半径按塔中心到机器占地矩形**最近地块**的欧氏距离计算；重叠时先建的塔优先；
  - 发电机/供电塔自身恒为 100%，不靠覆盖。
- 建造/拆除后重建覆盖表；每个固定步：
  - 发电机先 `TickGeneratorFuel()`：`FuelTicks > 0` 就烧一格；否则从输入缓冲取 1 个 `FuelItems` 里的燃料，`FuelTicks = FuelValue * TicksPerFuelUnit - 1`；
  - `GenerationKw` = 本步有燃料的发电机 `ProduceKw` 之和；`LoadKw` = 全部耗电机器 `ConsumeKw` 之和；
  - `CoveredLoadKw` = 被任一供电塔覆盖的耗电机器 `ConsumeKw` 之和；
  - `SupplyPercent = CoveredLoadKw > 0 ? min(100, gen*100/CoveredLoadKw) : (LoadKw > 0 ? 0 : 100)`（整数向下取整）；
  - 写回：耗电机器 = 覆盖 ? `SupplyPercent` : 0；发电机/供电塔 = 100；其余不耗电机器 = 100。
- 机器降速：`Speed = max(1, CraftSpeedPercent * SupplyPercent / 100)`；0 供电时停机（`NoPower`），进度冻结。
- **T2 速度倍率（S12）**：`CraftSpeedPercent` 由数据表给出（T1=100、T2=200、精炼厂=150）。
  `Progress` 的单位是“百分比-ticks”，每 tick 直接加 `Speed`（整数）；`Duration = TimeTicks * 100`
  不变。因此同一配方 200% 恰好用一半 tick、150% 用 `ceil(TimeTicks * 100 / 150)` tick，
  没有浮点累计误差。`Machine::EffectiveSpeedPercent()` / `EstimatedTicksRemaining()`
  给 UI/测试提供同一口径。
- 传送带**不耗电、不参与供电**；game/11 的“断电传送带停”仍未实现（见完成报告待决策 D-S3-2）。
- `PowerSummary.MinSupplyPercent` = 所有耗电机器里最低的供电百分比；没有耗电机器时按 100。HUD 可以直接用。

### 6.2 机器（`Machine`）

- 输入/输出缓冲各最多 4 种物品；每件上限 `MaxBufferCount = 2000`（防命令灌爆）。箱子 32 格，按 `ItemDef::StackSize` 叠。
- 配方进度 `Progress` 与 `Duration` 的单位是“百分比-ticks”：`Duration = TimeTicks * 100`，满速每 tick +100。全整数，不受浮点误差影响。
- 启动条件顺序：工位匹配 → 有电 → 有输入 → 输出有位。启动时一次性扣输入；完成时一次性加产出。
- 停机原因 `MachineStatus`：`Idle / Running / NoRecipe / NoPower / MissingInput / OutputFull / NoFuel / Blocked / Disabled`，`MachineStatusKey()` 给稳定英文 key 供 UI/日志。
- `Miner`：`Duration = MiningTicksPerItem * 100`，每期产 1 个 `OutputItemId`（默认 `iron_ore`，用 `SetMinerOutput` 改）。S3 不查 S2 矿脉储量；S7 接入。
- `Lab`：只有 `TechState::CurrentTech != Invalid` 时才跑；每 `LabTicksPerCycle` 消耗 `LabPacksPerCycle` 个研究包、产 `LabPointsPerCycle` 点，点数在“科技/事件”阶段入账。
- `Generator`：燃料在电网阶段烧；`NoFuel` 时 `ProduceKw` 不计入发电。
- `Chest`：`Storage[32]`；`Inserter`/`InsertItems` 存取。
- `PowerPole / Wall / Turret / StorageTank`：S3 只占位；战斗/流体/储罐容量不在本阶段。

### 6.3 传送带（`Belt`）

- 方向：`0=N(+Y) 1=E(+X) 2=S(-Y) 3=W(-X)`。
- 等级：S1 的 `BeltSpeedPerSecond = 10/20/40` 件/秒；每 tick 进度增量 = `Speed * 1000 / (10 * 4) = Speed * 25` → Tier1 250、Tier2 500、Tier3 1000。
- 每格最多 4 件，格内进度 0..1000 定点；最小间距 250（满密度 4 件/格）。
- 数组按“带尾→带头”升序：`Items[0]` 进度最低，`Items[Count-1]` 最高。
- 每 tick：先格内推进并把越过 1000 的物品收进喷射缓冲；然后**按下游优先顺序**把整组交给下一格。下一格必须 `CanAccept` 整组（容量 + 与带尾间距 + 组内间距），否则整组退回本格格尾前方并压缩间距。
- 下游优先排序在结构变化时重建（`BeltTickOrder`），保证“尽头堵塞”不会吞物品。
- 没有下一格时物品停在 `Progress = 1000`，不会消失；机械臂可以从带头取走。
- **分流/合流（S12）不是传送带格**：`splitter / merger` 数据上仍是 `kind=belt`，但 `BuildMachine`
  会创建 1×1 `Machine` 实体（`Machine::IsFlowControl()`）。它们在 `TickBelts` 之后、机械臂之前运行：
  - `splitter`：输入 = 背后；出口 = 前/右/左，按 forward→right→left 轮询，某出口满就跳过；
    三个出口都不收时**不**从输入带取件，物品留在输入带带头（回压，不吞件）；
  - `merger`：输出 = 前方；输入 = 背后/右/左，按 behind→right→left 每 tick 只取 1 个源，避免饿死；
    输出带满时暂停、三路输入都回压；
  - 每个流量控制机器每 tick 最多移动 1 件（tier1 = 10 件/秒）；`BeltTransfers` 记一次交接；
  - 机械臂可往 flow 机器 `HeldItem` 放 1 件，下一 tick 由该机器路由；已有待路由件时 `PutToTile`
    返回 false，机械臂保持手持不丢件。
- 多条带指向同一格时按槽位顺序由先处理者占用，后到者退回（确定性）。

### 6.4 机械臂（`Inserter`）

- 是 `Kind == Inserter` 的 `Machine`（1×1，耗电 5 kW）。
- `Rotation` 决定方向：目标 = 本格 + 方向，源 = 本格 − 方向（伸手 1 格）。
- 固定动作 `TicksPerSwing = 5`（0.5 s）：
  - Phase 0 待取 → 取到 1 件，Phase 1；
  - Phase 1 用 5 tick 送向目标，放入成功 → Phase 2；
  - Phase 2 用 5 tick 空手返回 → Phase 0。
  - 完整一取一放 = 10 tick = 1 件/秒。
- 源可以是：传送带（取带头）、箱子、Crafter/Miner 的输出缓冲。
- 目标可以是：传送带（放带尾，需间距）、箱子、Crafter/Generator/Lab 的输入缓冲。
- 目标满/源空：`Blocked`，持有物品不丢；断电：`NoPower`，冻结在当前相位。

### 6.5 科技与事件

- `TechState` 只做“研究点 → 节点完成”：`Points` 累计，`CurrentTech` 由 `StartResearch` 设置；点数 ≥ 节点 `Cost` 时标记 `Researched`、扣点数、清空当前研究。
- 事件 `SimEvent { Tick, Type, Id, Value }`：
  - `CommandRejected`：`Value` = 命令类型；
  - `PowerChanged`：`Value` = 当前最低供电百分比；
  - `TechCompleted`：`Id` = 科技 Id。
- 事件日志上限 2048，超出丢最早 1024 条；`PollEvents()` 取走并清空。事件不参与校验和。

## 7. 确定性保证

1. 所有模拟状态是整数；没有 float/double，没有 `std::random_device`、时间种子、`std::hash` 参与逻辑。
2. 迭代顺序固定：机器/传送带按槽位下标；供电塔按槽位下标、覆盖表按塔顺序；传送带交接按 `BeltTickOrder`（由几何决定）。
3. `std::unordered_map` 只做 `find/emplace` 查找，**从不迭代**来决定行为。
4. 同一命令序列在同 tick 对齐时，`Step()` 与任意 `Advance*` 帧切分给出相同 `Checksum`（测试 `sim.deterministic_replay`）。
5. 快照恢复后 `Checksum` 必须与恢复前一致（测试覆盖）；RNG 状态随快照保存，后续随机序列可复现。
6. `Hash64`/`Random` 有黄金值测试（`sim.random`），换平台/编译器必须逐位一致；改算法必须升 `SimApiVersion` 并写迁移。

## 8. 给 S4 的存档清单

### 8.1 必须写

- 文件头：`AUR1` magic、`SaveVersion`、`SimApiVersion`、`DataSchemaVersion`（S1）、`WorldGenVersion`（S2 建议）、seed、tick、playtime、CRC。
- 模拟：`Tick`、`Seed`、`RngState`。
- 科技：`Tech.Points`、`Tech.CurrentTech`、32 位 `Researched` 位图。
- 每台存活机器（按槽位）：槽位 Id、`DefId`、`RecipeId`、`X/Y`、`Rotation`、`Status`、`Progress`、`Duration`、`OutputItemId`、`Input`/`Output` 栈、`Storage` 栈、`FuelTicks`、`bFuelActive`、`SwingPhase/SwingProgress/HeldItem/HeldCount`。
- 每格存活传送带：槽位 Id、`X/Y`、`Direction`、`Tier`、`Count`、`Items`（ItemId + Progress）。
- 统计计数（可选）：`ItemsProduced/ItemsConsumed/BeltTransfers/CommandsApplied/CommandsRejected`；不写也不影响模拟，但读档后产量报表会从 0 开始。

### 8.2 必须跳过 / 重新计算

- 缓存配置：`Width/Height/Kind/ConsumeKw/ProduceKw/SupplyRadius/CraftSpeedPercent/TicksPerSwing/...` 由 `ApplySnapshot` 调 `Configure(DefId, Rotation)` 重算。
- `SupplyPercent`、`bFuelActive` 等每步派生值：可以写也可以不写；`Power` 汇总一定重算。
- 传送带的 `SpeedPerSecond/ProgressPerTick` 由 `Tier` 重算。
- 瞬态：命令队列、命令结果、事件、`StepAccumulatorUs`、地块索引、`EjectItems/EjectCounts`、`BeltTickOrder`。
- `MachineCount/BeltCount/BeltItemCount` 由 `ApplySnapshot` 重算。

### 8.3 读档流程建议

```cpp
WorldSnapshot Snapshot;
// ... 从文件读字段，填 Snapshot.Machines / Snapshot.Belts（死槽可省略但要保留槽位）
Snapshot.SimApiVersion = SimApiVersion; // 或校验文件头一致
const char* Error = nullptr;
if (!World.ApplySnapshot(Snapshot, &Error)) { /* 回退到上一份备份 */ }
```

- 存档只应在 tick 边界做（`Step()` 之后），不要保存 `StepAccumulatorUs`。
- 物品/配方/机器/科技标识必须用 S1 的稳定 Id（或稳定字符串 key + 启动时解析），**不能用 JSON 数组下标**。
- 若 S4 压缩死槽导致 Id 变化，必须同时重写所有引用；当前 S3 没有跨实体的 Id 引用（机械臂按地块解析、电网重建），所以压缩行为安全，但校验和/调试日志里的 Id 会变。

## 9. 已知边界（S3 有意不做）

- 传送带不耗电；地下带、不同等级混接的规则未做。分流/合流已由 S12 实现（见 §6.3）。
- 机器掉落物、拆除返还、耐久/维修、战斗、流体、储罐容量、机枪塔开火未做。
- 采矿机不读 S2 矿脉储量；矿脉耗尽留给 S7。
- 没有“区块”概念；全球地块坐标由 S5/S7 映射。`Chunk::MachinePlacement` 与本文件的 `Machine` 是两套数据：前者是 S2 的静态摆放，后者是 S3 的运行期状态，S4 读档时只恢复后者。
- 没有多线程；所有系统单线程按固定顺序执行。S5 若要放任务线程，必须保证 `Step()` 串行且渲染只读快照。

## 10. 版本历史

| 版本 | 内容 |
|---|---|
| 1 | S3 初版：10 Hz 定步长、命令、机器/传送带/机械臂/电网、科技、快照与校验和 |
| 1（S12 行为扩展，序列化格式不变） | 新增 splitter/merger 运行期实体（复用 `Machine` 的 `HeldItem/SwingPhase` 字段与 `BuildMachine` 命令）、T2 速度口径；`SimApiVersion` 保持 1（快照/存档字段没有增减） |
