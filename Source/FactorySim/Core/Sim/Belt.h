// world - 传送带（S3，引擎无关）。
//
// 模型：一格传送带最多 4 件物品，物品在格内进度用 0..1000 定点（1000 = 到达格尾）。
//   - 4 个方向：0=N(+Y) 1=E(+X) 2=S(-Y) 3=W(-X)；
//   - 3 个等级：S1 表的 BeltSpeedPerSecond = 10 / 20 / 40 件每秒；
//   - 每 tick 推进 = SpeedPerSecond * 1000 / (10 tick/s * 4 件每格) = Speed * 25：
//     Tier1 250（1 件/tick = 10/s），Tier2 500（2 件/tick = 20/s），Tier3 1000（4 件/tick = 40/s）。
// 物品在格内最小间距 250（满密度 4 件/格）。数组按「带尾 → 带头」升序存：
//   Items[0] 进度最低（带尾），Items[Count-1] 进度最高（带头）。
// 满速时整组物品同速前进，越过 1000 的物品整组交给下一格；下一格装不下就整组退回。
// 这样吞吐量只由 SpeedPerSecond 决定，不受“每格最多 4 件”的格子吞吐上限限制。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySim/Core/Sim/Machine.h"

#include <array>
#include <cstdint>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::Sim
{

inline constexpr std::uint8_t BeltItemsPerTile = 4;
inline constexpr std::uint16_t BeltProgressPerTile = 1000;
inline constexpr std::uint16_t BeltItemSpacing = BeltProgressPerTile / BeltItemsPerTile; // 250
inline constexpr std::uint16_t BeltDirections = 4;
inline constexpr std::uint16_t BeltTiers = 3;

/// 一格上的物品。Progress 是 0..1000 的格内定点进度，1000 = 已到格尾。
struct FACTORYSIM_API BeltItem
{
    std::uint16_t ItemId = Data::InvalidId;
    std::uint16_t Progress = 0;

    friend constexpr bool operator==(const BeltItem&, const BeltItem&) = default;
};

struct FACTORYSIM_API Belt
{
    EntityId Id = InvalidEntityId;
    bool bAlive = false;
    std::int32_t X = 0;
    std::int32_t Y = 0;
    std::uint8_t Direction = 0; // 0..3
    std::uint8_t Tier = 1;      // 1..3
    std::uint16_t SpeedPerSecond = 0;
    std::uint16_t ProgressPerTick = 0;

    std::uint8_t Count = 0;
    std::array<BeltItem, BeltItemsPerTile> Items{}; // 带尾(低进度) → 带头(高进度)

    bool IsFull() const noexcept
    {
        return Count >= BeltItemsPerTile;
    }

    /// 带尾/带头的物品（调用前保证 Count > 0）。
    const BeltItem& Back() const noexcept
    {
        return Items[0];
    }
    const BeltItem& Front() const noexcept
    {
        return Items[Count - 1];
    }

    /// 从带头取走 1 件；空带返回 false。
    bool TakeFront(BeltItem& OutItem) noexcept;

    /// 在带尾插入 1 件（进度必须是 0，且与带尾物品至少间隔 250）；满/挤返回 false。
    bool PushBack(std::uint16_t ItemId, std::uint16_t Progress = 0) noexcept;

    /// 按进度有序插入（调试/基准/读档用）；与相邻物品间距不足 250 或满格返回 false。
    bool InsertSorted(const BeltItem& Item) noexcept;

    /// 判断能否整组接收 Incoming（Incoming 按带尾→带头升序，最多 4 件）。
    bool CanAccept(const BeltItem* Incoming, std::uint8_t IncomingCount) const noexcept;

    /// 整组插到带尾前方（Incoming 升序）；调用前必须 CanAccept。
    void Prepend(const BeltItem* Incoming, std::uint8_t IncomingCount) noexcept;

    /// 把进度/间距压回合法范围：进度 <= 1000，相邻 -> 间距 >= 250。
    void Normalize() noexcept;

    std::uint32_t TotalItems() const noexcept
    {
        return Count;
    }
};

/// 方向 → 地块增量。+Y = 北，+X = 东。
FACTORYSIM_API void BeltDirectionDelta(std::uint8_t Direction, std::int32_t& OutDeltaX, std::int32_t& OutDeltaY) noexcept;

/// 速度（件/秒）→ 每 tick 进度增量（定点）。10 tick/s、4 件/格。
constexpr std::uint16_t BeltProgressPerTickForSpeed(std::uint16_t SpeedPerSecond) noexcept
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint32_t>(SpeedPerSecond) * BeltProgressPerTile / (10u * BeltItemsPerTile));
}

} // namespace World::Sim
