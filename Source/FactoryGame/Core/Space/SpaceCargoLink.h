// world - 太空 Phase 2 预写：地面 ↔ 火箭 ↔ 轨道 的货运链路（S23）。
//
// 任务书里的「SpaceLink」在本文件里叫 `SpaceCargoLink`：`World::Space::SpaceLink`
// 已经是「太空节点之间的有向链接」结构（SP1），不能再占这个名字。
//   - 地面库存（`SpaceGroundStock`，4 种 × 200 件，与 SpaceNode 的存储上限一致）；
//   - 装货：地面库存 → LaunchSite 节点库存（`DepositToNode`，不消耗 tick）；
//   - 发射：入队 `SpaceCommand::Launch` + 走一个 tick（扣货/扣燃料/扣电/航班起飞）；
//   - 在轨卸货：由 `SpaceWorld::TickFlights` 在航班到达时完成（目标放不下就等待，
//     不复制、不丢货；见 SP1 的 space.storage_capacity）。
//
// 约束（game/14 第 5 节 + game/20）：
//   - 全部整数；没有随机数/时间/浮点，同调用序列 = 同 GroundChecksum + 同 SpaceWorld::Checksum；
//   - 本文件不 include 任何 Unreal 头，也不 include S1 数据表（物品 Id 由宿主注入）。
#pragma once

#include "FactoryGame/Core/Space/SpaceWorld.h"

#include <array>
#include <cstdint>

namespace World::Space
{

/// 地面缓冲：发射台旁边的「装货区」。上限与节点存储一致（4 种 × 200）。
inline constexpr std::uint8_t MaxGroundStockTypes = MaxNodeStorageTypes;
inline constexpr std::int32_t MaxGroundStockPerType = MaxNodeStoragePerType;

struct SpaceGroundStock
{
    std::array<ItemStack, MaxGroundStockTypes> Slots{};
    std::uint8_t Count = 0;

    void Clear() noexcept
    {
        Slots = {};
        Count = 0;
    }

    [[nodiscard]] std::int32_t CountOf(std::uint16_t ItemId) const noexcept;
    [[nodiscard]] std::int32_t Total() const noexcept;
    [[nodiscard]] bool Empty() const noexcept
    {
        return Total() == 0;
    }

    /// 入库（受 4 种 × 200 上限）；返回实际入库件数。
    std::int32_t Add(std::uint16_t ItemId, std::int32_t Count) noexcept;
    /// 出库；返回实际出库件数。
    std::int32_t Remove(std::uint16_t ItemId, std::int32_t Count) noexcept;
};

/// 一次装货/发射的结果。`Error` 是稳定英文串（不要按文案分支）。
struct SpaceCargoResult
{
    bool bOk = false;
    const char* Error = "";
    std::uint16_t Loaded = 0;   // 本次从地面搬进发射台的件数
    std::uint16_t Launched = 0; // 本次点火发出的件数
};

class SpaceCargoLink
{
public:
    void Reset() noexcept
    {
        Ground.Clear();
    }

    [[nodiscard]] const SpaceGroundStock& GetGroundStock() const noexcept
    {
        return Ground;
    }
    [[nodiscard]] std::int32_t GroundCount(std::uint16_t ItemId) const noexcept
    {
        return Ground.CountOf(ItemId);
    }

    /// 调试/演示：直接给地面缓冲补货（不经过任何产线）。返回实际入库件数。
    std::int32_t RestockGround(std::uint16_t ItemId, std::int32_t Count) noexcept
    {
        return Ground.Add(ItemId, Count);
    }

    /// 装货：地面 → LaunchSite 节点。不消耗 tick；地面与节点同时更新。
    SpaceCargoResult LoadIntoLaunchSite(SpaceWorld& World, SpaceNodeId Site,
                                        std::uint16_t ItemId, std::uint16_t Count) noexcept;

    /// 装货 + 点火：先按需从地面装货，再入队 Launch 并走一个 tick。
    /// 返回的 bOk 是「发射命令是否被接受」；装货失败也会返回 bOk=false。
    SpaceCargoResult LaunchFromGround(SpaceWorld& World, SpaceNodeId Site, SpaceNodeId To,
                                      std::uint16_t ItemId, std::uint16_t Count);

    /// 地面库存的稳定 64 位校验和（确定性测试/存档比对用）。
    [[nodiscard]] std::uint64_t GroundChecksum() const noexcept;

private:
    SpaceGroundStock Ground{};
};

} // namespace World::Space
