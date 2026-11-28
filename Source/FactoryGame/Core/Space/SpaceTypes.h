// world - 太空层共享类型（SP1，引擎无关）。
//
// 设计约束（game/14 第 5/9 节）：
//   - 10 Hz 离散 tick；所有数量/进度/电力/坐标都是整数，没有 float/double，没有随机数；
//   - 太空层只认 ItemStack + 命令 + 快照，不依赖 S3 的 SimWorld/Machine 类型，便于独立单测；
//   - SpaceNodeId / SpaceLinkId 是该层自己的稳定句柄（vector 下标，Phase 1 不做删除/复用）。
//
// 为什么 ItemStack 不直接用 World::Sim::ItemStack：
//   - Space 是 FactoryGame/Core/Space 下的独立模拟，Phase 1 不希望为了一个 4 字节值类型
//     把 Space 头文件绑到 FactorySim 的模块头/导出宏上；
//   - 本结构与其同构（uint16 ItemId + uint16 Count，0xFFFF 为空），Phase 2 的宿主适配层
//     可以逐字段转换（见 SP1 完成报告的 Phase 2 接口清单）。
//
// 本文件不 include 任何 Unreal 头文件，也不 include S1/S3 的数据头。
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace World::Space
{

/// 太空节点/链接句柄 = vector 下标；Phase 1 只追加，不删除、不复用槽位。
using SpaceNodeId = std::uint16_t;
using SpaceLinkId = std::uint16_t;

inline constexpr SpaceNodeId InvalidSpaceNodeId = 0xFFFFu;
inline constexpr SpaceLinkId InvalidSpaceLinkId = 0xFFFFu;
inline constexpr std::uint16_t InvalidSpaceItemId = 0xFFFFu; // 与 Data::InvalidId 同值

// ---- 时间模型（与 S3 同频）----
inline constexpr std::int32_t TicksPerSecond = 10;
inline constexpr std::int32_t StepMilliseconds = 100;
inline constexpr std::int64_t StepMicroseconds = 100000;
inline constexpr std::int32_t MaxCatchUpSteps = 3;

/// 太空快照/存档契约版本（Phase 2 接 S4 v3 时写进存档头）。
inline constexpr std::uint32_t SpaceApiVersion = 1;

// ---- 容量上限（防命令灌爆；基准测试 100 节点/100 链接）----
inline constexpr std::uint16_t MaxSpaceNodes = 256;
inline constexpr std::uint16_t MaxSpaceLinks = 512;
inline constexpr std::uint8_t MaxNodeStorageTypes = 4;
inline constexpr std::int32_t MaxNodeStoragePerType = 200;

inline constexpr std::int32_t MinSpaceCoord = -1000000;
inline constexpr std::int32_t MaxSpaceCoord = 1000000;

// ---- 规则常量（全部整数；Phase 2 可搬到数据表，但 Phase 1 固定）----
/// 100% 轨道效率下，每块太阳能板每 tick 产出的电力单位。
inline constexpr std::int32_t SolarPowerPerPanelPerTick = 10;
/// 轨道 0..3 的太阳能效率百分比；乘完整除，无浮点。
inline constexpr std::array<std::int32_t, 4> SolarEfficiencyPercent{40, 70, 100, 130};

/// 巨构目标 tick 数：6000 tick = 600 s = 10 分钟（game/14 第 2 节 T4）。
inline constexpr std::int32_t MegastructureProgressTargetDefault = 6000;
inline constexpr std::int32_t MegastructurePowerPerTickDefault = 5;
inline constexpr std::int32_t MegastructureFramesPerTickDefault = 1;
inline constexpr std::int32_t LaunchPowerCostDefault = 20;
inline constexpr std::int32_t DronePowerCostDefault = 5;
inline constexpr std::int32_t DefaultNodePowerCapacity = 1000;

/// 太空节点类型。前 4 种来自 game/14 第 5 节；后 3 种是 Phase 1 模拟必需的补充：
///   SolarSatellite 发电、DronePort 发无人机、RestartArray 累积巨构进度。
enum class NodeKind : std::uint8_t
{
    OrbitCore = 0,
    Asteroid = 1,
    ElevatorTop = 2,
    LaunchSite = 3,
    SolarSatellite = 4,
    DronePort = 5,
    RestartArray = 6,
};

inline constexpr std::uint8_t NodeKindCount = 7;

[[nodiscard]] const char* NodeKindKey(NodeKind Kind) noexcept;

/// 与 World::Sim::ItemStack 同构的太空物品栈。
struct ItemStack
{
    std::uint16_t ItemId = InvalidSpaceItemId;
    std::uint16_t Count = 0;

    [[nodiscard]] constexpr bool IsEmpty() const noexcept
    {
        return ItemId == InvalidSpaceItemId || Count == 0;
    }

    friend constexpr bool operator==(const ItemStack&, const ItemStack&) = default;
};

/// 一个太空节点。所有字段都是快照/校验和的一部分（派生标记除外）。
struct SpaceNode
{
    SpaceNodeId Id = InvalidSpaceNodeId;
    NodeKind Kind = NodeKind::OrbitCore;

    /// 轨道网格坐标（抽象，不是米）；只用于快照/UI，不影响 Phase 1 的规则。
    std::int32_t X = 0;
    std::int32_t Y = 0;

    /// 0..3；决定太阳能效率（见 SolarEfficiencyPercent）。
    std::uint16_t Orbit = 0;

    /// 太阳能板数量（仅 SolarSatellite 使用；其他 kind 为 0）。
    std::uint16_t SolarPanels = 0;

    /// 节点本地电力缓冲。Phase 1 电力不跨节点路由；太阳能节点自己蓄电，
    /// 供本节点的发射/无人机/巨构消耗。跨节点电力网留给 Phase 2。
    std::int32_t PowerStored = 0;
    std::int32_t PowerCapacity = DefaultNodePowerCapacity;

    /// 固定 4 种物品、每种上限 MaxNodeStoragePerType。
    std::uint8_t StorageCount = 0;
    std::array<ItemStack, MaxNodeStorageTypes> Storage{};

    /// 巨构进度（仅 RestartArray）：每 tick 通电 + 有料时 +1，直到 ProgressTarget。
    /// 断电/断料只暂停，不倒退（game/14 第 5 节）。
    std::int32_t Progress = 0;
    std::int32_t ProgressTarget = MegastructureProgressTargetDefault;
    std::uint16_t FeedItem = InvalidSpaceItemId;
    bool bCompleted = false;

    [[nodiscard]] std::int32_t CountItem(std::uint16_t InItemId) const noexcept;
    [[nodiscard]] bool CanAccept(std::uint16_t InItemId, std::int32_t InCount) const noexcept;
};

/// 一条有向太空链接。Phase 1 每条链接同一时间最多一个航班（离散包）。
struct SpaceLink
{
    SpaceLinkId Id = InvalidSpaceLinkId;
    SpaceNodeId From = InvalidSpaceNodeId;
    SpaceNodeId To = InvalidSpaceNodeId;

    /// 每次航班最多运量。
    std::uint16_t Capacity = 0;
    /// 飞行时长（tick）；Progress 0..TravelTicks。
    std::uint16_t TravelTicks = 0;
    std::uint16_t Progress = 0;

    /// 飞行中的货物（bInFlight 时有效）。到达后若目标storage 放不下，航班停在
    /// Progress == TravelTicks 等待空间，不复制、不丢货。
    std::uint16_t CargoItem = InvalidSpaceItemId;
    std::uint16_t CargoCount = 0;
    bool bInFlight = false;
};

/// AddNode 的完整参数。初始库存用 AddItem 链式填写（最多 4 种）。
struct SpaceNodeSetup
{
    NodeKind Kind = NodeKind::OrbitCore;
    std::int32_t X = 0;
    std::int32_t Y = 0;
    std::uint16_t Orbit = 0;
    std::uint16_t SolarPanels = 1;
    std::int32_t PowerCapacity = DefaultNodePowerCapacity;
    std::array<ItemStack, MaxNodeStorageTypes> InitialStorage{};
    std::uint8_t InitialCount = 0;
    /// RestartArray 的消耗物（如 megastructure_frame）；其他 kind 忽略。
    std::uint16_t FeedItem = InvalidSpaceItemId;
    /// RestartArray 的目标 tick 数；其他 kind 忽略。
    std::int32_t ProgressTarget = MegastructureProgressTargetDefault;

    SpaceNodeSetup& AddItem(std::uint16_t InItemId, std::uint16_t InCount) noexcept
    {
        if (InitialCount < MaxNodeStorageTypes)
        {
            InitialStorage[InitialCount].ItemId = InItemId;
            InitialStorage[InitialCount].Count = InCount;
            ++InitialCount;
        }
        return *this;
    }
};

/// 宿主注入的规则配置。Phase 1 的 SpaceWorld 不 include DataTables：
///   - RocketFuelItem 由调用方传 Data::FindItemId("rocket_fuel")；Invalid 表示不要求燃料
///     （只用于纯模拟单测；正式接入必须传真实 Id）；
///   - Megastructure 的消耗物是每个节点的 FeedItem（RestartArray），由 AddNode 指定；
///   - 其他成本是 Phase 1 固定值，Phase 2 可移到数据表。
struct SpaceWorldConfig
{
    std::uint16_t RocketFuelItem = InvalidSpaceItemId;
    std::int32_t LaunchPowerCost = LaunchPowerCostDefault;
    std::int32_t DronePowerCost = DronePowerCostDefault;
    std::int32_t MegastructurePowerPerTick = MegastructurePowerPerTickDefault;
    std::int32_t MegastructureFramesPerTick = MegastructureFramesPerTickDefault;
};

enum class SpaceCommandType : std::uint8_t
{
    AddNode = 0,
    AddLink = 1,
    Launch = 2,
    SendDrone = 3,
    AddPower = 4,
};

/// 一条太空命令。和 S3 一样是值类型，在下一次 Tick 开头按入队顺序执行；
/// 同一条命令序列 = 逐位相同的状态与 Checksum。
struct SpaceCommand
{
    SpaceCommandType Type = SpaceCommandType::AddNode;

    SpaceNodeSetup Node{};
    SpaceNodeId From = InvalidSpaceNodeId;
    SpaceNodeId To = InvalidSpaceNodeId;
    std::uint16_t ItemId = InvalidSpaceItemId;
    std::uint16_t Count = 0;
    std::uint16_t Capacity = 0;
    std::uint16_t TravelTicks = 0;
    std::int32_t Power = 0;

    static SpaceCommand AddNode(const SpaceNodeSetup& InSetup) noexcept;
    static SpaceCommand AddLink(SpaceNodeId InFrom, SpaceNodeId InTo,
                                std::uint16_t InCapacity, std::uint16_t InTravelTicks) noexcept;
    static SpaceCommand Launch(SpaceNodeId InFrom, SpaceNodeId InTo,
                               std::uint16_t InItemId, std::uint16_t InCount) noexcept;
    static SpaceCommand SendDrone(SpaceNodeId InFrom, SpaceNodeId InTo,
                                  std::uint16_t InItemId, std::uint16_t InCount) noexcept;
    static SpaceCommand AddPower(SpaceNodeId InNode, std::int32_t InPower) noexcept;
};

struct SpaceCommandResult
{
    SpaceCommand Command{};
    bool bOk = false;
    std::int32_t Value = 0;
    const char* Error = "";
};

struct SpaceStats
{
    std::uint64_t CommandsApplied = 0;
    std::uint64_t CommandsRejected = 0;
    std::uint64_t NodesAdded = 0;
    std::uint64_t LinksAdded = 0;
    std::uint64_t Launches = 0;
    std::uint64_t DronesSent = 0;
    std::uint64_t ItemsDelivered = 0;
    std::uint64_t ItemsConsumedByMegastructure = 0;
    std::uint64_t SolarPowerGenerated = 0;
};

/// 完整快照：Phase 2 的 S4 v3 Space 块直接序列化这些字段即可。
/// Nodes/Links 的下标就是 SpaceNodeId/SpaceLinkId；Phase 1 不做 ApplySnapshot。
struct SpaceSnapshot
{
    std::uint32_t SpaceApiVersion = 0;
    std::uint64_t Tick = 0;
    SpaceStats Stats{};
    std::vector<SpaceNode> Nodes;
    std::vector<SpaceLink> Links;
    std::uint64_t Checksum = 0;
};

} // namespace World::Space
