// world - 10 Hz 工厂模拟核心（S3，引擎无关）。
//
// 时间模型：
//   - 固定步长 100 ms（10 Hz），渲染帧只负责把时间喂给 AdvanceMicroseconds；
//   - 每帧最多补 3 步；积压超过 3 步时丢弃多余时间，避免卡顿后追帧雪崩；
//   - 时间累加器是整数微秒，不用 float/double，不会积累浮点误差。
//
// 一个固定步的系统顺序（game/11 实现方案 4.1）：
//   1) 应用命令队列（建造/拆除/设配方/喂料/研究）；
//   2) 结构变了才重建电网连通分量；
//   3) 电网：发电机烧燃料、算发电/负载、写回供电百分比；
//   4) 机器配方（熔炉/组装机/破碎机/铸造厂/化工厂/采矿机/研究所/发电机状态）；
//   5) 传送带（legacy）→ 管道（S13.3）→ 分流/合流接头 → 机械臂；
//   6) 科技/事件（研究点入账、统计、事件日志）。
//
// 约束：所有数量/进度/电量是整数；机器不是 Actor；本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySim/Core/Sim/Belt.h"
#include "FactorySim/Core/Sim/Machine.h"
#include "FactorySim/Core/Sim/PipeNetwork.h"
#include "FactorySim/Core/Sim/PowerGrid.h"
#include "FactorySim/Core/Sim/Random.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::Sim
{

inline constexpr std::int32_t TicksPerSecond = 10;
inline constexpr std::int32_t StepMilliseconds = 100;
inline constexpr std::int64_t StepMicroseconds = 100000;
inline constexpr std::int32_t MaxCatchUpSteps = 3;

/// Sim 快照/存档契约版本。S4 的文件头应同时写 DataSchemaVersion（S1）与本值；
/// 任何改变序列化语义的修改都必须 +1，并在 S4 写迁移函数。
/// S13.3：+2 —— 快照多了 PipeNetwork（管道节点/缓冲/边），旧 v1 快照读档要迁移。
inline constexpr std::uint32_t SimApiVersion = 2;

// 地面掉落物上限（纯表现/拾取态，不进快照/校验和，见 DroppedItem 注释）。
inline constexpr std::uint32_t MaxDroppedItems = 4096;

/// 地块坐标的软边界，防止极端坐标把 int32 运算撑爆；实际玩法远小于它。
inline constexpr std::int32_t MinWorldTile = -1000000;
inline constexpr std::int32_t MaxWorldTile = 1000000;

// ---------------------------------------------------------------------------
// 命令
// ---------------------------------------------------------------------------

enum class SimCommandType : std::uint8_t
{
    BuildMachine = 0,
    BuildBelt = 1,
    RemoveTile = 2,
    SetRecipe = 3,
    InsertItems = 4,
    SeedBeltItem = 5, // 调试/基准：直接往某格传送带塞物品
    SetMinerOutput = 6,
    StartResearch = 7,
    CancelResearch = 8,
    BuildPipe = 9,    // S13.3：放一根管道（DefId 决定 tier / 泵）
    SeedPipeItem = 10, // 调试/基准/测试：直接往管道节点塞 N 件（单一物品）
};

/// 一条玩家/测试/读档命令。命令在下一次 Step 的开头按入队顺序执行；
/// 同一条命令序列 + 同一个种子 = 逐位相同的结果（见 tests/sim_test.cpp）。
struct FACTORYSIM_API SimCommand
{
    SimCommandType Type = SimCommandType::BuildMachine;
    std::int32_t X = 0;
    std::int32_t Y = 0;
    std::uint16_t DefId = Data::InvalidId;
    std::uint16_t RecipeId = Data::InvalidId;
    std::uint16_t ItemId = Data::InvalidId;
    std::uint16_t TechId = Data::InvalidId;
    std::uint32_t Count = 0;
    std::uint8_t Rotation = 0;
    std::uint8_t Tier = 1;
    std::uint16_t Progress = 0;

    static SimCommand BuildMachine(std::int32_t X, std::int32_t Y, std::uint16_t DefId,
                                   std::uint8_t Rotation = 0,
                                   std::uint16_t RecipeId = Data::InvalidId) noexcept;
    static SimCommand BuildBelt(std::int32_t X, std::int32_t Y, std::uint8_t Tier = 1,
                                std::uint8_t Direction = 0) noexcept;
    static SimCommand RemoveTile(std::int32_t X, std::int32_t Y) noexcept;
    static SimCommand SetRecipe(std::int32_t X, std::int32_t Y, std::uint16_t RecipeId) noexcept;
    static SimCommand InsertItems(std::int32_t X, std::int32_t Y, std::uint16_t ItemId,
                                  std::uint32_t Count) noexcept;
    static SimCommand SeedBeltItem(std::int32_t X, std::int32_t Y, std::uint16_t ItemId,
                                   std::uint16_t Progress) noexcept;
    static SimCommand SetMinerOutput(std::int32_t X, std::int32_t Y, std::uint16_t ItemId) noexcept;
    static SimCommand StartResearch(std::uint16_t TechId) noexcept;
    static SimCommand CancelResearch() noexcept;
    /// S13.3：管道的 DefId 决定 tier（pipe_t1/2/3）与是否为泵（pipe_pump）。
    static SimCommand BuildPipe(std::int32_t X, std::int32_t Y, std::uint16_t DefId,
                                std::uint8_t Rotation = 0) noexcept;
    /// S13.3：往管道节点塞 Count 件同一物品（受节点容量限制；返回实际件数）。
    static SimCommand SeedPipeItem(std::int32_t X, std::int32_t Y, std::uint16_t ItemId,
                                   std::uint32_t Count) noexcept;
};

/// 地面掉落物（transient）：玩家丢弃物品后在地面形成的可拾取物。
/// 【不进 WorldSnapshot / Checksum / AUR1】——与 MinerOreProvider 一样是纯运行时态，
/// 读档即丢失。这样既不破坏所有确定性 checksum 基准，也不需要 bump SimApiVersion
/// 或写存档迁移；掉落物本就是「临时掉在地上」的东西。
struct FACTORYSIM_API DroppedItem
{
    EntityId Id = InvalidEntityId;      // 稳定 Id，拾取/渲染用
    std::int32_t X = 0;                 // 地块坐标（1 地块 = 1 m）
    std::int32_t Y = 0;
    std::uint16_t ItemId = Data::InvalidId;
    std::uint16_t Count = 0;
    std::uint64_t DroppedAtTick = 0;
};

/// 命令执行结果。Value 的含义：建造=实体槽位，喂料=实际加入件数，设配方=配方 Id。
struct CommandResult
{
    SimCommand Command{};
    bool bOk = false;
    std::int32_t Value = 0;
    const char* Error = "";
};

enum class SimEventType : std::uint8_t
{
    CommandRejected = 0,
    PowerChanged = 1,
    TechCompleted = 2,
};

struct SimEvent
{
    std::uint64_t Tick = 0;
    SimEventType Type = SimEventType::CommandRejected;
    EntityId Id = InvalidEntityId;
    std::int32_t Value = 0;
};

// ---------------------------------------------------------------------------
// 科技：S3 只做到「研究所产研究点 → 完成节点」，不解析解锁内容
// ---------------------------------------------------------------------------

struct FACTORYSIM_API TechState
{
    std::uint32_t Points = 0;
    std::uint16_t CurrentTech = Data::InvalidId;
    std::array<bool, Data::Techs.size()> Researched{};

    bool IsResearched(std::uint16_t TechId) const noexcept;
    bool CanStart(std::uint16_t TechId) const noexcept;
    bool Start(std::uint16_t TechId) noexcept;
    /// 加研究点；返回本次完成的科技 Id（没有完成返回 InvalidId）。
    std::uint16_t AddPoints(std::uint32_t Amount) noexcept;
    void Clear() noexcept;
};

// ---------------------------------------------------------------------------
// 统计与快照
// ---------------------------------------------------------------------------

struct SimStats
{
    std::uint64_t Tick = 0;
    std::uint32_t MachineCount = 0;
    std::uint32_t BeltCount = 0; // S13.3 起只统计遗留传送带（旧存档/旧测试）
    std::uint32_t BeltItemCount = 0;
    std::uint32_t PipeCount = 0;     // S13.3：存活管道节点数
    std::uint32_t PipeItemCount = 0; // S13.3：管道内缓冲件数（不逐件渲染）
    std::uint64_t ItemsProduced = 0;
    std::uint64_t ItemsConsumed = 0;
    std::uint64_t BeltTransfers = 0;
    std::uint64_t PipeTransfers = 0; // S13.3：管道→管道转移件数
    std::uint64_t CommandsApplied = 0;
    std::uint64_t CommandsRejected = 0;
    std::int32_t PowerGenerationKw = 0;
    std::int32_t PowerLoadKw = 0;
    std::uint8_t PowerSupplyPercent = 100;
    std::uint32_t PowerComponentCount = 0;
};

/// 完整状态快照：S4 存档直接序列化这些字段即可。
/// Machines/Belts 的下标就是 EntityId（含已拆除的空槽，bAlive=false）。
/// 缓存字段（Width/Height/Kind/ConsumeKw/...）由 DefId 推导，读档时 ApplySnapshot 会重算，
/// S4 可以只写 DefId + 运行期状态以缩小体积。
struct WorldSnapshot
{
    std::uint32_t SimApiVersion = 0; // 必须等于 SimApiVersion 才能 ApplySnapshot
    std::uint64_t Tick = 0;
    std::uint32_t Seed = 0;
    std::uint64_t RngState = 0;
    TechState Tech{};
    SimStats Stats{};
    PowerSummary Power{};
    std::vector<Machine> Machines;
    std::vector<Belt> Belts; // 遗留传送带（旧存档 / 旧测试）；S13.3 起不再新建
    std::vector<PipeNode> Pipes;     // S13.3：管道节点（含缓冲件数）
    std::vector<PipeEdge> PipeEdges; // S13.3：管道边（由节点推导，读档时用于校验）
    std::uint64_t Checksum = 0;
};

// ---------------------------------------------------------------------------
// SimWorld
// ---------------------------------------------------------------------------

class FACTORYSIM_API SimWorld
{
public:
    explicit SimWorld(std::uint32_t InSeed = 1);

    /// 清空世界、命令、统计、科技、随机数，回到种子状态。
    void Reset(std::uint32_t InSeed = 1);

    // ---- 命令 ----
    void Enqueue(const SimCommand& Command);
    void Enqueue(std::span<const SimCommand> Commands);
    std::size_t PendingCommandCount() const noexcept
    {
        return PendingCommands.size();
    }
    /// 上一次 Step 里执行的所有命令结果（Step 开头清空）。
    const std::vector<CommandResult>& LastCommandResults() const noexcept
    {
        return LastCommandResultsData;
    }

    // ---- 时间 ----
    /// 直接跑一个固定步（测试/服务器追帧用），返回 1。
    int Step();
    /// 喂入经过的微秒数，按 100 ms/步推进，最多 3 步；返回实际步数。
    int AdvanceMicroseconds(std::int64_t DeltaMicroseconds);
    int AdvanceMilliseconds(std::int64_t DeltaMilliseconds);
    /// 距离下一步还差多少微秒（0..99999）。
    std::int64_t PendingStepMicroseconds() const noexcept
    {
        return StepAccumulatorUs;
    }

    // ---- 查询 ----
    std::uint64_t Tick() const noexcept
    {
        return TickCounter;
    }
    std::uint32_t Seed() const noexcept
    {
        return SeedValue;
    }
    const Random& GetRandom() const noexcept
    {
        return Rng;
    }
    const std::vector<Machine>& Machines() const noexcept
    {
        return MachineData;
    }
    const std::vector<Belt>& Belts() const noexcept
    {
        return BeltData;
    }
    /// S13.3：管道网络（节点/边/流量）。物品不再逐件存在传送带上。
    const PipeNetwork& Pipes() const noexcept
    {
        return PipeData;
    }
    PipeNetwork& Pipes() noexcept
    {
        return PipeData;
    }
    const Machine* FindMachine(EntityId Id) const noexcept;
    const Machine* FindMachineAt(std::int32_t X, std::int32_t Y) const noexcept;
    const Belt* FindBeltAt(std::int32_t X, std::int32_t Y) const noexcept;
    const PipeNode* FindPipeAt(std::int32_t X, std::int32_t Y) const noexcept;
    bool IsTileOccupied(std::int32_t X, std::int32_t Y) const noexcept;

    // ---- 地面掉落物（transient，不存档/不参与校验和） ----
    const std::vector<DroppedItem>& DroppedItems() const noexcept { return DroppedItemData; }
    /// 在地块 (X,Y) 丢下 Count 件 ItemId；返回掉落物 Id（InvalidEntityId 表示失败：
    /// 物品无效/数量为零/达到上限）。同格同物品会合并数量。
    EntityId DropItem(std::int32_t X, std::int32_t Y, std::uint16_t ItemId, std::uint32_t Count) noexcept;
    /// 拾取指定 Id 的掉落物；成功时把数量写进 OutCount 并移除堆，返回 true。
    bool PickUpDroppedItem(EntityId Id, std::uint16_t& OutItemId, std::uint16_t& OutCount) noexcept;
    /// 找离 (X,Y) 最近、半径 RadiusTiles 内、尚未拾取的掉落物 Id。
    EntityId FindNearestDroppedItem(std::int32_t X, std::int32_t Y,
                                    std::int32_t RadiusTiles) const noexcept;
    const TechState& GetTech() const noexcept
    {
        return TechData;
    }
    /// S8：直接标记一个科技为已研究（P1 起始知识/测试用）。
    /// 只写 TechState.Researched，不改变 tick 顺序、配方或电网算法；返回 false 表示 Id 越界。
    bool MarkTechResearched(std::uint16_t TechId) noexcept;
    const SimStats& GetStats() const noexcept
    {
        return StatsData;
    }
    const PowerGrid& GetPowerGrid() const noexcept
    {
        return PowerGridData;
    }

    /// S7 采矿接入：安装/卸载矿脉储量提供者（不参与校验和/快照，纯瞬态）。
    /// 默认 nullptr = S3 的无限产出语义；S7 的 FOreField 在 Initialize/读档后安装。
    void SetMinerOreProvider(IMinerOreProvider* Provider) noexcept
    {
        MinerOreProvider = Provider;
    }
    IMinerOreProvider* GetMinerOreProvider() const noexcept
    {
        return MinerOreProvider;
    }

    // ---- 确定性与存档 ----
    /// 64 位校验和：覆盖 tick、随机数状态、科技、统计计数，以及所有存活机器/传送带
    /// （按槽位顺序、逐字段）。同状态必同值，用于确定性重放与读档校验。
    std::uint64_t Checksum() const;
    WorldSnapshot BuildSnapshot() const;
    /// 从快照恢复完整状态；失败时世界保持不变并写 OutError。
    bool ApplySnapshot(const WorldSnapshot& Snapshot, const char** OutError = nullptr);

    /// 取走自上次调用以来的事件（命令失败/电网变化/科技完成）。
    void PollEvents(std::vector<SimEvent>& Out);

private:
    // ---- 内部系统 ----
    void ApplyQueuedCommands();
    void RebuildStructure(); // 电网 + 传送带顺序 + 喷射缓冲
    void RebuildBeltOrder(); // 传送带下游优先顺序（保证堵塞时不吞物品）
    void RebuildIndexes();   // 地块索引 + 电网（读档用）
    void TickPower();
    void TickMachines();
    void TickBelts();
    void TickPipes(); // S13.3：管道节点之间按整数流量推进（下游优先/回压）
    void TickFlowControls(); // S12：分流/合流（传送带 + 管道接头，在管道之后、机械臂之前）
    void TickInserters();
    void TickTechAndEvents();

    // ---- 地块索引 ----
    static std::uint64_t TileKey(std::int32_t X, std::int32_t Y) noexcept;
    std::uint32_t MachineSlotAt(std::int32_t X, std::int32_t Y) const noexcept;
    std::uint32_t BeltSlotAt(std::int32_t X, std::int32_t Y) const noexcept;
    void IndexMachine(std::uint32_t Slot);
    void UnindexMachine(std::uint32_t Slot);
    void IndexBelt(std::uint32_t Slot);
    void UnindexBelt(std::uint32_t Slot);
    void RemoveMachineSlot(std::uint32_t Slot);
    void RemoveBeltSlot(std::uint32_t Slot);

    // ---- 机械臂取放（Inserter.cpp）----
    bool TakeFromTile(std::int32_t X, std::int32_t Y, std::uint16_t& OutItemId);
    bool PutToTile(std::int32_t X, std::int32_t Y, std::uint16_t ItemId);

    // ---- S12 分流/合流（Flow.cpp）----
    /// 机械臂把 1 件物品交给分流器/合流器（暂存在 HeldItem，下一 tick 路由）。
    /// 已有一件待路由物品时返回 false，调用方（机械臂）保持手持、不丢件。
    bool TryFeedFlowControl(Machine& Flow, std::uint16_t ItemId) noexcept;

    void EmitEvent(SimEventType Type, EntityId Id, std::int32_t Value);
    void TrimEvents();

    // ---- 数据 ----
    std::uint32_t SeedValue = 1;
    Random Rng;
    std::uint64_t TickCounter = 0;
    std::int64_t StepAccumulatorUs = 0;

    std::vector<Machine> MachineData;
    std::vector<Belt> BeltData;
    PipeNetwork PipeData; // S13.3：管道（节点/边/缓冲/流量）
    MachineTileIndex MachineTiles;
    MachineTileIndex BeltTiles;

    std::vector<SimCommand> PendingCommands;
    std::vector<CommandResult> LastCommandResultsData;

    PowerGrid PowerGridData;
    TechState TechData;
    SimStats StatsData;
    std::uint32_t PendingResearchPoints = 0;
    bool bStructureDirty = false;

    /// S7：矿脉储量提供者（可空；不存档、不参与校验和）。
    IMinerOreProvider* MinerOreProvider = nullptr;

    /// 地面掉落物（transient：不进快照/校验和/存档，Reset 时清空）。
    std::vector<DroppedItem> DroppedItemData;
    EntityId NextDroppedItemId = 1;

    // 传送带每 tick 的临时喷射缓冲（不存档）。
    std::vector<std::array<BeltItem, BeltItemsPerTile>> EjectItems;
    std::vector<std::uint8_t> EjectCounts;
    std::vector<std::uint32_t> BeltTickOrder; // 下游优先：先处理下一格，再处理本格

    std::vector<SimEvent> Events;
};

} // namespace World::Sim
