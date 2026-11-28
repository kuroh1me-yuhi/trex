// world - 供电（S3，引擎无关）。
//
// 2026-11-22 起去掉「有线电网」：不再要求节点相邻、也不再有拉线连通判定。
//
// 建模：
//   - 供电塔（Kind == PowerPole，SupplyRadius > 0）以自身占地中心为圆心，
//     覆盖半径内所有机器的占地矩形（最近地块距离 <= SupplyRadius）；
//   - 发电机（Kind == Generator）本 tick 有燃料时把 ProduceKw 汇入全局电力池；
//   - 所有被供电塔覆盖的耗电机器共享 发电 / 覆盖负载 的供给百分比；
//   - 未被任何供电塔覆盖的耗电机器 SupplyPercent = 0，不会分到电；
//   - 供电塔与发电机自身恒为 100%；供电塔只提供覆盖范围，不耗电也不发电。
//
// 建造/拆除后由 SimWorld 调用 Rebuild() 重建覆盖表；
// 每个固定步调用一次 Compute()：先让发电机烧一格燃料，再算发电/负载并写回 SupplyPercent。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySim/Core/Sim/Machine.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::Sim
{

/// 地块 → 机器槽位下标。键由 SimWorld::TileKey 生成。
using MachineTileIndex = std::unordered_map<std::uint64_t, std::uint32_t>;

struct PowerSummary
{
    std::int32_t GenerationKw = 0;
    std::int32_t LoadKw = 0;
    /// 供电塔数量（保留旧字段名，HUD/报告仍可显示电网区域数）。
    std::uint32_t ComponentCount = 0;
    /// 所有耗电机器里最低的供电百分比；没有耗电机器时按 100。
    std::uint8_t MinSupplyPercent = 100;
};

class FACTORYSIM_API PowerGrid
{
public:
    void Clear();

    /// 重建供电塔覆盖表。O(供电塔数 × 机器数)。
    void Rebuild(const std::vector<Machine>& Machines, const MachineTileIndex& MachineTiles);

    /// 每个固定步调用一次：烧燃料、算发电/负载、写回每台机器的 SupplyPercent。
    /// 返回任意机器供电百分比是否发生变化（用于事件）。
    bool Compute(std::vector<Machine>& Machines);

    const PowerSummary& Summary() const noexcept
    {
        return SummaryData;
    }

    /// 供电塔数量（历史命名保留）。
    std::uint32_t ComponentCount() const noexcept
    {
        return static_cast<std::uint32_t>(TowerSlots.size());
    }

    /// 覆盖该机器的供电塔下标（TowerSlots 的下标）；未覆盖返回 InvalidEntityId。
    std::uint32_t ComponentOfMachine(EntityId MachineSlot) const noexcept;

    /// 该机器是否落在任意供电塔的范围内。
    bool IsMachineCovered(EntityId MachineSlot) const noexcept;

private:
    /// 供电塔中心到 Other 占地矩形的最近地块距离是否 <= 半径。
    static bool TowerReaches(const Machine& Tower, const Machine& Other) noexcept;

    std::vector<std::uint32_t> TowerSlots; // 供电塔的机器槽位
    std::vector<std::uint32_t> SlotZone;   // 机器槽位 → 覆盖它的塔下标（或 Invalid）
    PowerSummary SummaryData;
};

} // namespace World::Sim
