// world - 传送带实现与每 tick 推进（S3）。
#include "FactorySim/Core/Sim/Belt.h"

#include "FactorySim/Core/Sim/SimWorld.h"

#include <algorithm>

namespace World::Sim
{

void BeltDirectionDelta(std::uint8_t Direction, std::int32_t& OutDeltaX,
                        std::int32_t& OutDeltaY) noexcept
{
    switch (Direction & 3u)
    {
    case 0: // 北 +Y
        OutDeltaX = 0;
        OutDeltaY = 1;
        break;
    case 1: // 东 +X
        OutDeltaX = 1;
        OutDeltaY = 0;
        break;
    case 2: // 南 -Y
        OutDeltaX = 0;
        OutDeltaY = -1;
        break;
    default: // 西 -X
        OutDeltaX = -1;
        OutDeltaY = 0;
        break;
    }
}

bool Belt::TakeFront(BeltItem& OutItem) noexcept
{
    if (Count == 0)
    {
        return false;
    }
    --Count;
    OutItem = Items[Count];
    Items[Count] = BeltItem{};
    return true;
}

bool Belt::PushBack(std::uint16_t ItemId, std::uint16_t Progress) noexcept
{
    if (ItemId == Data::InvalidId || Count >= BeltItemsPerTile || Progress > BeltProgressPerTile)
    {
        return false;
    }
    if (Count > 0 && Items[0].Progress < static_cast<std::uint16_t>(Progress + BeltItemSpacing))
    {
        return false;
    }
    for (std::uint8_t Index = Count; Index > 0; --Index)
    {
        Items[Index] = Items[Index - 1];
    }
    Items[0] = BeltItem{ItemId, Progress};
    ++Count;
    return true;
}

bool Belt::InsertSorted(const BeltItem& Item) noexcept
{
    if (Item.ItemId == Data::InvalidId || Count >= BeltItemsPerTile ||
        Item.Progress > BeltProgressPerTile)
    {
        return false;
    }

    std::uint8_t Index = 0;
    while (Index < Count && Items[Index].Progress <= Item.Progress)
    {
        ++Index;
    }

    if (Index > 0 &&
        static_cast<std::int32_t>(Item.Progress) - static_cast<std::int32_t>(Items[Index - 1].Progress) <
            static_cast<std::int32_t>(BeltItemSpacing))
    {
        return false;
    }
    if (Index < Count &&
        static_cast<std::int32_t>(Items[Index].Progress) - static_cast<std::int32_t>(Item.Progress) <
            static_cast<std::int32_t>(BeltItemSpacing))
    {
        return false;
    }

    for (std::uint8_t Move = Count; Move > Index; --Move)
    {
        Items[Move] = Items[Move - 1];
    }
    Items[Index] = Item;
    ++Count;
    return true;
}

bool Belt::CanAccept(const BeltItem* Incoming, std::uint8_t IncomingCount) const noexcept
{
    if (IncomingCount == 0)
    {
        return true;
    }
    if (Incoming == nullptr || Count + IncomingCount > BeltItemsPerTile)
    {
        return false;
    }
    if (Incoming[IncomingCount - 1].Progress > BeltProgressPerTile)
    {
        return false;
    }
    for (std::uint8_t Index = 1; Index < IncomingCount; ++Index)
    {
        if (static_cast<std::int32_t>(Incoming[Index].Progress) -
                static_cast<std::int32_t>(Incoming[Index - 1].Progress) <
            static_cast<std::int32_t>(BeltItemSpacing))
        {
            return false;
        }
    }
    if (Count > 0)
    {
        if (static_cast<std::int32_t>(Items[0].Progress) -
                static_cast<std::int32_t>(Incoming[IncomingCount - 1].Progress) <
            static_cast<std::int32_t>(BeltItemSpacing))
        {
            return false;
        }
    }
    return true;
}

void Belt::Prepend(const BeltItem* Incoming, std::uint8_t IncomingCount) noexcept
{
    if (Incoming == nullptr || IncomingCount == 0 ||
        static_cast<std::uint8_t>(Count + IncomingCount) > BeltItemsPerTile)
    {
        return;
    }
    for (std::uint8_t Index = Count; Index > 0; --Index)
    {
        Items[Index + IncomingCount - 1] = Items[Index - 1];
    }
    for (std::uint8_t Index = 0; Index < IncomingCount; ++Index)
    {
        Items[Index] = Incoming[Index];
    }
    Count = static_cast<std::uint8_t>(Count + IncomingCount);
}

void Belt::Normalize() noexcept
{
    if (Count > BeltItemsPerTile)
    {
        Count = BeltItemsPerTile;
    }
    std::int32_t Limit = BeltProgressPerTile;
    for (std::int32_t Index = static_cast<std::int32_t>(Count) - 1; Index >= 0; --Index)
    {
        std::int32_t Progress = Items[Index].Progress;
        if (Progress > Limit)
        {
            Progress = Limit;
        }
        if (Progress < 0)
        {
            Progress = 0;
        }
        Items[Index].Progress = static_cast<std::uint16_t>(Progress);
        Limit = Progress - static_cast<std::int32_t>(BeltItemSpacing);
        if (Limit < 0)
        {
            Limit = 0;
        }
    }
}

// ---------------------------------------------------------------------------
// SimWorld::TickBelts —— 物流阶段（传送带）
// ---------------------------------------------------------------------------

void SimWorld::TickBelts()
{
    const std::size_t BeltTotal = BeltData.size();
    if (EjectItems.size() != BeltTotal)
    {
        EjectItems.assign(BeltTotal, std::array<BeltItem, BeltItemsPerTile>{});
        EjectCounts.assign(BeltTotal, 0);
    }

    // 阶段 A：格内推进 + 把越过格尾的物品暂存到喷射缓冲（此时不落下一格）。
    for (std::uint32_t Slot = 0; Slot < BeltTotal; ++Slot)
    {
        Belt& Entity = BeltData[Slot];
        EjectCounts[Slot] = 0;
        if (!Entity.bAlive || Entity.Count == 0)
        {
            continue;
        }

        // 上一 tick 卡在格尾的物品：本 tick 不再前进，只重试交接。
        if (Entity.Front().Progress >= BeltProgressPerTile)
        {
            EjectItems[Slot][0] = Entity.Items[--Entity.Count];
            EjectItems[Slot][0].Progress = 0;
            EjectCounts[Slot] = 1;
            continue;
        }

        const std::uint32_t Delta = Entity.ProgressPerTick;
        for (std::uint8_t Index = 0; Index < Entity.Count; ++Index)
        {
            Entity.Items[Index].Progress = static_cast<std::uint16_t>(
                static_cast<std::uint32_t>(Entity.Items[Index].Progress) + Delta);
        }

        std::uint8_t Eject = 0;
        while (Eject < Entity.Count &&
               Entity.Items[Entity.Count - 1 - Eject].Progress >= BeltProgressPerTile)
        {
            ++Eject;
        }
        for (std::uint8_t Index = 0; Index < Eject; ++Index)
        {
            BeltItem Item = Entity.Items[Entity.Count - Eject + Index];
            Item.Progress = static_cast<std::uint16_t>(Item.Progress - BeltProgressPerTile);
            EjectItems[Slot][Index] = Item;
        }
        Entity.Count = static_cast<std::uint8_t>(Entity.Count - Eject);
        EjectCounts[Slot] = Eject;
    }

    // 阶段 B：下游优先，整组交给下一格；装不下就整组退回本格格尾前方。
    for (const std::uint32_t Slot : BeltTickOrder)
    {
        if (!BeltData[Slot].bAlive || EjectCounts[Slot] == 0)
        {
            continue;
        }

        Belt& Entity = BeltData[Slot];
        std::int32_t DeltaX = 0;
        std::int32_t DeltaY = 0;
        BeltDirectionDelta(Entity.Direction, DeltaX, DeltaY);

        bool bAccepted = false;
        const std::uint32_t TargetSlot = BeltSlotAt(Entity.X + DeltaX, Entity.Y + DeltaY);
        if (TargetSlot != InvalidEntityId)
        {
            Belt& Target = BeltData[TargetSlot];
            if (Target.bAlive &&
                Target.CanAccept(EjectItems[Slot].data(), EjectCounts[Slot]))
            {
                Target.Prepend(EjectItems[Slot].data(), EjectCounts[Slot]);
                StatsData.BeltTransfers += EjectCounts[Slot];
                bAccepted = true;
            }
        }

        if (!bAccepted)
        {
            const std::uint8_t Eject = EjectCounts[Slot];
            for (std::uint8_t Index = 0; Index < Eject; ++Index)
            {
                BeltItem Item = EjectItems[Slot][Index];
                const std::int32_t Progress =
                    BeltProgressPerTile -
                    static_cast<std::int32_t>(Eject - 1 - Index) *
                        static_cast<std::int32_t>(BeltItemSpacing);
                Item.Progress = static_cast<std::uint16_t>(std::max<std::int32_t>(0, Progress));
                if (Entity.Count < BeltItemsPerTile)
                {
                    Entity.Items[Entity.Count] = Item;
                    ++Entity.Count;
                }
            }
            Entity.Normalize();
        }
    }
}

} // namespace World::Sim
