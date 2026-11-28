// world - 供电实现（S3，2026-11-22 改为供电塔范围供电）。
#include "FactorySim/Core/Sim/PowerGrid.h"

#include <algorithm>

namespace World::Sim
{

void PowerGrid::Clear()
{
    TowerSlots.clear();
    SlotZone.clear();
    SummaryData = PowerSummary{};
    SummaryData.MinSupplyPercent = 100;
}

bool PowerGrid::TowerReaches(const Machine& Tower, const Machine& Other) noexcept
{
    if (!Other.bAlive || Tower.SupplyRadius == 0)
    {
        return false;
    }

    const std::int32_t CenterX = Tower.X + (Tower.EffectiveWidth() - 1) / 2;
    const std::int32_t CenterY = Tower.Y + (Tower.EffectiveHeight() - 1) / 2;
    const std::int32_t Radius = Tower.SupplyRadius;

    // Other 占地矩形上离塔中心最近的地块。
    const std::int32_t NearestX =
        std::clamp(CenterX, Other.X, Other.X + Other.EffectiveWidth() - 1);
    const std::int32_t NearestY =
        std::clamp(CenterY, Other.Y, Other.Y + Other.EffectiveHeight() - 1);
    const std::int32_t DeltaX = NearestX - CenterX;
    const std::int32_t DeltaY = NearestY - CenterY;
    return DeltaX * DeltaX + DeltaY * DeltaY <= Radius * Radius;
}

void PowerGrid::Rebuild(const std::vector<Machine>& Machines,
                        const MachineTileIndex& MachineTiles)
{
    (void)MachineTiles; // 覆盖判定按几何距离，不再依赖地块索引。
    Clear();

    SlotZone.assign(Machines.size(), InvalidEntityId);

    for (std::uint32_t Slot = 0; Slot < Machines.size(); ++Slot)
    {
        const Machine& Entity = Machines[Slot];
        if (Entity.bAlive && Entity.IsPowerPole() && Entity.SupplyRadius > 0)
        {
            TowerSlots.push_back(Slot);
        }
    }

    // 供电塔自身视作被覆盖（SupplyPercent 恒 100）。
    for (std::uint32_t Zone = 0; Zone < TowerSlots.size(); ++Zone)
    {
        SlotZone[TowerSlots[Zone]] = Zone;
    }

    // 先到先得：一台机器只归入第一个覆盖它的供电塔，保证确定性。
    for (std::uint32_t Zone = 0; Zone < TowerSlots.size(); ++Zone)
    {
        const Machine& Tower = Machines[TowerSlots[Zone]];
        for (std::uint32_t Slot = 0; Slot < Machines.size(); ++Slot)
        {
            if (SlotZone[Slot] != InvalidEntityId)
            {
                continue;
            }
            if (TowerReaches(Tower, Machines[Slot]))
            {
                SlotZone[Slot] = Zone;
            }
        }
    }

    SummaryData.ComponentCount = static_cast<std::uint32_t>(TowerSlots.size());
}

bool PowerGrid::Compute(std::vector<Machine>& Machines)
{
    bool bAnyChange = false;
    SummaryData = PowerSummary{};
    SummaryData.MinSupplyPercent = 100;
    SummaryData.ComponentCount = static_cast<std::uint32_t>(TowerSlots.size());

    std::int32_t GenerationKw = 0;
    std::int32_t LoadKw = 0;
    std::int32_t CoveredLoadKw = 0;

    for (std::uint32_t Slot = 0; Slot < Machines.size(); ++Slot)
    {
        Machine& Entity = Machines[Slot];
        if (!Entity.bAlive)
        {
            continue;
        }
        if (Entity.IsGenerator())
        {
            Entity.TickGeneratorFuel();
            if (Entity.bFuelActive)
            {
                GenerationKw += Entity.ProduceKw;
            }
        }
        if (Entity.ConsumeKw > 0)
        {
            LoadKw += Entity.ConsumeKw;
            if (SlotZone[Slot] != InvalidEntityId)
            {
                CoveredLoadKw += Entity.ConsumeKw;
            }
        }
    }

    std::uint8_t SupplyPercent = 100;
    if (CoveredLoadKw > 0)
    {
        const std::int64_t Ratio =
            static_cast<std::int64_t>(GenerationKw) * 100 / static_cast<std::int64_t>(CoveredLoadKw);
        SupplyPercent = static_cast<std::uint8_t>(std::clamp<std::int64_t>(Ratio, 0, 100));
    }
    else if (LoadKw > 0)
    {
        // 有负载但没有任何供电塔覆盖：全部断电。
        SupplyPercent = 0;
    }

    for (std::uint32_t Slot = 0; Slot < Machines.size(); ++Slot)
    {
        Machine& Entity = Machines[Slot];
        if (!Entity.bAlive)
        {
            continue;
        }

        std::uint8_t NewPercent = 100;
        if (Entity.IsGenerator() || Entity.IsPowerPole())
        {
            NewPercent = 100;
        }
        else if (Entity.ConsumeKw > 0)
        {
            NewPercent = SlotZone[Slot] != InvalidEntityId ? SupplyPercent : 0;
            SummaryData.MinSupplyPercent =
                std::min(SummaryData.MinSupplyPercent, NewPercent);
        }

        if (Entity.SupplyPercent != NewPercent)
        {
            Entity.SupplyPercent = NewPercent;
            bAnyChange = true;
        }
    }

    SummaryData.GenerationKw = GenerationKw;
    SummaryData.LoadKw = LoadKw;
    return bAnyChange;
}

std::uint32_t PowerGrid::ComponentOfMachine(EntityId MachineSlot) const noexcept
{
    if (MachineSlot >= SlotZone.size())
    {
        return InvalidEntityId;
    }
    return SlotZone[MachineSlot];
}

bool PowerGrid::IsMachineCovered(EntityId MachineSlot) const noexcept
{
    return ComponentOfMachine(MachineSlot) != InvalidEntityId;
}

} // namespace World::Sim
