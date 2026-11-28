// world - 机械臂实现（S3）。
#include "FactorySim/Core/Sim/Inserter.h"

#include "FactorySim/Core/Sim/SimWorld.h"

namespace World::Sim
{

void InserterDirectionDelta(std::uint8_t Rotation, std::int32_t& OutDeltaX,
                            std::int32_t& OutDeltaY) noexcept
{
    switch (Rotation & 3u)
    {
    case 0:
        OutDeltaX = 0;
        OutDeltaY = 1;
        break;
    case 1:
        OutDeltaX = 1;
        OutDeltaY = 0;
        break;
    case 2:
        OutDeltaX = 0;
        OutDeltaY = -1;
        break;
    default:
        OutDeltaX = -1;
        OutDeltaY = 0;
        break;
    }
}

bool SimWorld::TakeFromTile(std::int32_t X, std::int32_t Y, std::uint16_t& OutItemId)
{
    // S13.3：管道端点（机器接口/接头）按 1 件粒度与机械臂交换；管道内没有逐件物品。
    if (PipeData.Take(X, Y, OutItemId))
    {
        return true;
    }

    const std::uint32_t BeltSlot = BeltSlotAt(X, Y);
    if (BeltSlot != InvalidEntityId)
    {
        BeltItem Item;
        if (BeltData[BeltSlot].TakeFront(Item))
        {
            OutItemId = Item.ItemId;
            return true;
        }
        return false;
    }

    const std::uint32_t MachineSlot = MachineSlotAt(X, Y);
    if (MachineSlot != InvalidEntityId)
    {
        Machine& Entity = MachineData[MachineSlot];
        if (Entity.IsChest())
        {
            return Entity.TakeStoredItem(OutItemId);
        }
        if (Entity.IsCrafter() || Entity.IsMiner())
        {
            return Entity.TakeOutputItem(OutItemId);
        }
    }
    return false;
}

bool SimWorld::PutToTile(std::int32_t X, std::int32_t Y, std::uint16_t ItemId)
{
    // S13.3：管道端点收 1 件；节点满/物品不同则拒绝（机械臂保持手持，不吞件）。
    if (PipeData.Push(X, Y, ItemId))
    {
        return true;
    }

    const std::uint32_t BeltSlot = BeltSlotAt(X, Y);
    if (BeltSlot != InvalidEntityId)
    {
        return BeltData[BeltSlot].PushBack(ItemId, 0);
    }

    const std::uint32_t MachineSlot = MachineSlotAt(X, Y);
    if (MachineSlot != InvalidEntityId)
    {
        Machine& Entity = MachineData[MachineSlot];
        // S12：分流/合流不是箱子也不是配方机器，但机械臂可以往它手里放 1 件。
        if (Entity.IsFlowControl())
        {
            return TryFeedFlowControl(Entity, ItemId);
        }
        if (Entity.IsChest())
        {
            return Entity.StoreItem(ItemId, 1) > 0;
        }
        if (Entity.IsGenerator() || Entity.IsLab() || Entity.IsCrafter())
        {
            return Entity.AddInputItem(ItemId, 1) > 0;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// SimWorld::TickInserters —— 物流阶段（机械臂）
// ---------------------------------------------------------------------------

void SimWorld::TickInserters()
{
    for (std::uint32_t Slot = 0; Slot < MachineData.size(); ++Slot)
    {
        Machine& Entity = MachineData[Slot];
        if (!Entity.bAlive || !Entity.IsInserter())
        {
            continue;
        }

        if (Entity.SupplyPercent == 0)
        {
            Entity.Status = MachineStatus::NoPower;
            continue;
        }

        const std::uint8_t TicksPerSwing =
            Entity.TicksPerSwing == 0 ? 5 : Entity.TicksPerSwing;
        std::int32_t DeltaX = 0;
        std::int32_t DeltaY = 0;
        InserterDirectionDelta(Entity.Rotation, DeltaX, DeltaY);
        const std::int32_t SourceX = Entity.X - DeltaX;
        const std::int32_t SourceY = Entity.Y - DeltaY;
        const std::int32_t TargetX = Entity.X + DeltaX;
        const std::int32_t TargetY = Entity.Y + DeltaY;

        switch (Entity.SwingPhase)
        {
        case 0: // 待取
        {
            std::uint16_t Item = Data::InvalidId;
            if (Entity.HeldItem != Data::InvalidId)
            {
                // 状态机不应出现；兜底把手里的东西放回目标。
                if (PutToTile(TargetX, TargetY, Entity.HeldItem))
                {
                    Entity.HeldItem = Data::InvalidId;
                    Entity.HeldCount = 0;
                }
                Entity.Status = MachineStatus::Running;
                break;
            }
            if (TakeFromTile(SourceX, SourceY, Item))
            {
                Entity.HeldItem = Item;
                Entity.HeldCount = 1;
                Entity.SwingPhase = 1;
                Entity.SwingProgress = 0;
                Entity.Status = MachineStatus::Running;
            }
            else
            {
                Entity.Status = MachineStatus::Blocked;
            }
            break;
        }

        case 1: // 送向目标
        {
            if (Entity.SwingProgress < TicksPerSwing)
            {
                ++Entity.SwingProgress;
            }
            if (Entity.SwingProgress >= TicksPerSwing)
            {
                if (Entity.HeldItem != Data::InvalidId &&
                    PutToTile(TargetX, TargetY, Entity.HeldItem))
                {
                    Entity.HeldItem = Data::InvalidId;
                    Entity.HeldCount = 0;
                    Entity.SwingPhase = 2;
                    Entity.SwingProgress = 0;
                    Entity.Status = MachineStatus::Running;
                }
                else
                {
                    Entity.Status = MachineStatus::Blocked;
                }
            }
            else
            {
                Entity.Status = MachineStatus::Running;
            }
            break;
        }

        default: // 空手返回
        {
            if (Entity.SwingProgress < TicksPerSwing)
            {
                ++Entity.SwingProgress;
            }
            if (Entity.SwingProgress >= TicksPerSwing)
            {
                Entity.SwingPhase = 0;
                Entity.SwingProgress = 0;
            }
            Entity.Status = MachineStatus::Running;
            break;
        }
        }
    }
}

} // namespace World::Sim
