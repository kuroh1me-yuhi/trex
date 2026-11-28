// world - 太空模拟核心（SP1，引擎无关）。
//
// 10 Hz 固定步长；命令队列 + 离散航班 + 太阳能/电力 + 巨构进度 + 快照/校验和。
// 一个 Tick 的固定系统顺序：
//   1) ++Tick，按入队顺序执行命令（AddNode/AddLink/Launch/SendDrone/AddPower）；
//   2) 太阳能：每个 SolarSatellite 按 Orbit 效率给自身电力缓冲充电；
//   3) 航班：每条链接的 Progress +1；到达后尝试把货物加进目标节点（放不下则等待）；
//   4) 巨构：每个 RestartArray 检查电力与 FeedItem，满足则 +1 进度（不倒退）。
//
// 所有状态是整数；不使用随机数/时间/浮点，因此同命令序列 + 同配置 = 同 Checksum。
// 本文件不 include 任何 Unreal 头文件，也不 include S1/S3 的模拟头（见 SpaceTypes.h）。
#pragma once

#include "FactoryGame/Core/Space/SpaceTypes.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace World::Space
{

class SpaceWorld
{
public:
    explicit SpaceWorld(const SpaceWorldConfig& InConfig = SpaceWorldConfig{}) noexcept;

    /// 清空节点/链接/命令/统计/时间累加器，回到空太空。
    void Reset(const SpaceWorldConfig& InConfig = SpaceWorldConfig{}) noexcept;

    // ---- 命令 ----
    void Enqueue(const SpaceCommand& Command);
    void Enqueue(std::span<const SpaceCommand> Commands);
    [[nodiscard]] std::size_t PendingCommandCount() const noexcept
    {
        return PendingCommands.size();
    }
    /// 上一次 Tick 里执行的命令结果（Tick 开头清空）。
    [[nodiscard]] const std::vector<SpaceCommandResult>& LastCommandResults() const noexcept
    {
        return LastResults;
    }

    // ---- 时间 ----
    /// 直接跑一个固定步。
    void Tick();
    /// 喂入毫秒，按 100 ms/步推进，最多 MaxCatchUpSteps 步；返回实际步数。
    int AdvanceMilliseconds(std::int64_t DeltaMilliseconds);
    int AdvanceMicroseconds(std::int64_t DeltaMicroseconds);
    [[nodiscard]] std::int64_t PendingStepMicroseconds() const noexcept
    {
        return StepAccumulatorUs;
    }
    [[nodiscard]] std::uint64_t TickCount() const noexcept
    {
        return TickCounter;
    }

    // ---- 查询 ----
    [[nodiscard]] const std::vector<SpaceNode>& Nodes() const noexcept
    {
        return NodeData;
    }
    [[nodiscard]] const std::vector<SpaceLink>& Links() const noexcept
    {
        return LinkData;
    }
    [[nodiscard]] const SpaceWorldConfig& Config() const noexcept
    {
        return ConfigData;
    }
    [[nodiscard]] const SpaceStats& Stats() const noexcept
    {
        return StatsData;
    }
    [[nodiscard]] const SpaceNode* FindNode(SpaceNodeId Id) const noexcept;
    [[nodiscard]] const SpaceLink* FindLink(SpaceNodeId From, SpaceNodeId To) const noexcept;
    [[nodiscard]] const SpaceLink* FindLinkById(SpaceLinkId Id) const noexcept;

    // ---- 确定性 / 存档 ----
    /// 64 位校验和：tick、统计、所有节点（按 Id）与链接（按 Id）的完整状态。
    [[nodiscard]] std::uint64_t Checksum() const noexcept;
    [[nodiscard]] SpaceSnapshot Snapshot() const;

    /// S23：从快照恢复（读档用）。校验失败返回 false 且**不修改**当前状态。
    /// 不恢复命令队列/步进累加器/LastCommandResults（与 SP1 第 5.3 节一致）。
    bool ApplySnapshot(const SpaceSnapshot& Snapshot, const char** OutError = nullptr);

    // ---- S23：宿主/桥接层的搬货入口 ----
    /// 把货物直接放进节点（等价于传送带入场，不消耗 tick）。返回实际入库件数。
    /// 只由桥接层（地面装货 / 小行星采矿卸货）调用；不写 ItemsDelivered 统计。
    std::int32_t DepositToNode(SpaceNodeId Node, std::uint16_t ItemId,
                               std::int32_t Count) noexcept;
    /// 从节点取出货物（桥接层搬运用）。返回实际取出件数。
    std::int32_t WithdrawFromNode(SpaceNodeId Node, std::uint16_t ItemId,
                                  std::int32_t Count) noexcept;
    /// 消耗节点电力（小行星矿机等宿主侧设备）。返回实际扣掉的电量（不足则全扣剩余）。
    std::int32_t ConsumeNodePower(SpaceNodeId Node, std::int32_t Power) noexcept;

private:
    SpaceCommandResult ApplyCommand(const SpaceCommand& Command);
    void ApplyQueuedCommands();

    void TickSolar();
    void TickFlights();
    void TickMegastructure();

    void StartFlight(SpaceLink& Link, std::uint16_t ItemId, std::uint16_t Count) noexcept;

    [[nodiscard]] SpaceNode* FindNodeMutable(SpaceNodeId Id) noexcept;
    [[nodiscard]] SpaceLink* FindLinkMutable(SpaceNodeId From, SpaceNodeId To) noexcept;

    [[nodiscard]] std::int32_t AddItem(SpaceNode& Node, std::uint16_t ItemId,
                                       std::int32_t Count) noexcept;
    [[nodiscard]] std::int32_t RemoveItem(SpaceNode& Node, std::uint16_t ItemId,
                                          std::int32_t Count) noexcept;

    // ---- 数据 ----
    SpaceWorldConfig ConfigData{};
    std::uint64_t TickCounter = 0;
    std::int64_t StepAccumulatorUs = 0;

    std::vector<SpaceNode> NodeData;
    std::vector<SpaceLink> LinkData;
    std::vector<SpaceCommand> PendingCommands;
    std::vector<SpaceCommandResult> LastResults;
    SpaceStats StatsData{};
};

} // namespace World::Space
