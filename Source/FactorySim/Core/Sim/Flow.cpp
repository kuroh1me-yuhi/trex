// world - S12 分流器 / 合流器（引擎无关；S13.3 起同时是管道接头 junction）。
//
// 数据表里 splitter / merger 仍然是 kind=belt 的 1×1、无电、tier1 衍生件；
// 运行期它们是 Machine 实体（不是 Belt 格，也不是 PipeNode），因此：
//   - S13.3 起优先按「管道接头」工作：从背后朝向本机的管道节点取 1 件，
//     按「轮询 + 回压」推给前/右/左的管道节点；没有管道时退回 S12 的传送带规则。
//   - 传送带规则保持原样（旧存档 / 旧测试 / 旧 demo 兼容）：
//     传送带把物品送到格尾（Progress=1000），TickFlowControls 在 TickPipes 之后从输入带
//     带头「拉」1 件，或把 1 件「推」到输出带带尾；机械臂也可以往 flow 机器的 HeldItem
//     里放 1 件（PutToTile），下一 tick 由这里路由。
//
// 方向约定（0=N +Y, 1=E +X, 2=S -Y, 3=W -X）：
//   splitter：输入 = 背后；输出 = 前 / 右 / 左，按 forward→right→left 轮询，堵住的出口跳过；
//   merger  ：输出 = 前方；输入 = 背后 / 右 / 左，按 behind→right→left 公平轮询，每次只取 1 个源。
//
// 回压：所有出口都收不下时，splitter 不从输入取件（物品留在输入管道节点/传送带带头）；
//       merger 输出满时不从任何输入取件。
//
// 每个 flow 机器每 tick 最多移动 1 件（tier1 = 10 件/秒），与 datasheet 的 10/s 一致。
#include "FactorySim/Core/Sim/SimWorld.h"

#include <algorithm>

namespace World::Sim
{
namespace
{

// 相对朝向的输出/输入方向偏移。前=0，右=+1，左=-1（即 +3），背后=+2。
constexpr std::uint8_t SplitterOutputOffsets[3] = {0, 1, 3}; // forward, right, left
constexpr std::uint8_t MergerInputOffsets[3] = {2, 1, 3};    // behind, right, left

std::uint8_t FlowDirection(std::uint8_t Facing, std::uint8_t Offset) noexcept
{
    return static_cast<std::uint8_t>((Facing + Offset) & 3u);
}

void DirectionDelta(std::uint8_t Direction, std::int32_t& OutDeltaX,
                    std::int32_t& OutDeltaY) noexcept
{
    switch (Direction & 3u)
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

bool BeltPointsInto(const Belt& Entity, std::int32_t X, std::int32_t Y) noexcept
{
    std::int32_t DeltaX = 0;
    std::int32_t DeltaY = 0;
    BeltDirectionDelta(Entity.Direction, DeltaX, DeltaY);
    return Entity.X + DeltaX == X && Entity.Y + DeltaY == Y;
}

bool BeltCanAcceptOne(const Belt& Target, std::uint16_t ItemId) noexcept
{
    const BeltItem Item{ItemId, 0};
    return Target.CanAccept(&Item, 1);
}

/// 管道节点是否把物品送进 (X,Y)：节点的朝向正好指向该格。
bool PipePointsInto(const PipeNode& Node, std::int32_t X, std::int32_t Y) noexcept
{
    std::int32_t DeltaX = 0;
    std::int32_t DeltaY = 0;
    DirectionDelta(Node.Rotation, DeltaX, DeltaY);
    return Node.X + DeltaX == X && Node.Y + DeltaY == Y;
}

/// 管道节点是否被接头当作「输入」：节点朝接头、节点里有物品。
bool PipeFeedsInto(const PipeNode& Node, std::int32_t X, std::int32_t Y) noexcept
{
    return PipePointsInto(Node, X, Y) && Node.Count > 0;
}

} // namespace

bool SimWorld::TryFeedFlowControl(Machine& Flow, std::uint16_t ItemId) noexcept
{
    if (!Flow.IsFlowControl() || ItemId == Data::InvalidId || Flow.HeldItem != Data::InvalidId)
    {
        return false;
    }
    Flow.HeldItem = ItemId;
    Flow.HeldCount = 1;
    Flow.Status = MachineStatus::Running;
    return true;
}

void SimWorld::TickFlowControls()
{
    PipeNetwork& Pipes = PipeData;

    for (std::uint32_t Slot = 0; Slot < MachineData.size(); ++Slot)
    {
        Machine& Entity = MachineData[Slot];
        if (!Entity.bAlive || !Entity.IsFlowControl())
        {
            continue;
        }

        const bool bSplitter = Entity.IsSplitter();
        const std::int32_t MachineX = Entity.X;
        const std::int32_t MachineY = Entity.Y;

        // 输出口 i 的地块：splitter 前/右/左，merger 只有前方。
        auto OutputTile = [&Entity, bSplitter](std::uint8_t Index, std::int32_t& OutX,
                                               std::int32_t& OutY) noexcept
        {
            const std::uint8_t Direction =
                bSplitter ? FlowDirection(Entity.Rotation, SplitterOutputOffsets[Index])
                          : FlowDirection(Entity.Rotation, 0);
            std::int32_t DeltaX = 0;
            std::int32_t DeltaY = 0;
            DirectionDelta(Direction, DeltaX, DeltaY);
            OutX = Entity.X + DeltaX;
            OutY = Entity.Y + DeltaY;
        };

        // 输出口是否收得下这 1 件（管道节点优先；管道不能正对回本机，否则是死端）。
        auto SinkAccepts = [&Pipes, &Entity, &OutputTile](std::uint8_t Index,
                                                          std::uint16_t ItemId) -> bool
        {
            std::int32_t X = 0;
            std::int32_t Y = 0;
            OutputTile(Index, X, Y);
            if (const PipeNode* Node = Pipes.FindAt(X, Y))
            {
                return !PipePointsInto(*Node, Entity.X, Entity.Y) && Node->AcceptsItem(ItemId);
            }
            return false; // 传送带在下面单独判（需要 SimWorld 的索引）
        };

        // 推 1 件到输出口；成功返回 true，并累计对应介质的转移统计。
        auto PushToSink = [this, &Pipes, &Entity, &OutputTile](std::uint8_t Index,
                                                               std::uint16_t ItemId) -> bool
        {
            std::int32_t X = 0;
            std::int32_t Y = 0;
            OutputTile(Index, X, Y);
            if (PipeNode* Node = Pipes.FindAtMutable(X, Y))
            {
                if (PipePointsInto(*Node, Entity.X, Entity.Y) || !Node->AcceptsItem(ItemId))
                {
                    return false;
                }
                Node->ItemId = ItemId;
                ++Node->Count;
                ++StatsData.PipeTransfers;
                return true;
            }
            const std::uint32_t Target = BeltSlotAt(X, Y);
            if (Target == InvalidEntityId)
            {
                return false;
            }
            Belt& BeltEntity = BeltData[Target];
            if (!BeltEntity.PushBack(ItemId, 0))
            {
                return false;
            }
            ++StatsData.BeltTransfers;
            return true;
        };

        // 输入源 i：管道节点（朝本机且有物品）优先，否则传送带（朝本机且物品到格尾）。
        auto FindInput = [this, &Pipes, &Entity, bSplitter](std::uint8_t Index, std::uint16_t& OutItem,
                                                            std::int32_t& OutX,
                                                            std::int32_t& OutY) -> bool
        {
            const std::uint8_t Offset =
                bSplitter ? 2 : MergerInputOffsets[Index]; // splitter 只有背后一个入口
            std::int32_t DeltaX = 0;
            std::int32_t DeltaY = 0;
            DirectionDelta(FlowDirection(Entity.Rotation, Offset), DeltaX, DeltaY);
            const std::int32_t X = Entity.X + DeltaX;
            const std::int32_t Y = Entity.Y + DeltaY;

            if (const PipeNode* Node = Pipes.FindAt(X, Y))
            {
                if (!PipeFeedsInto(*Node, Entity.X, Entity.Y))
                {
                    return false;
                }
                OutItem = Node->ItemId;
                OutX = X;
                OutY = Y;
                return true;
            }

            const std::uint32_t Source = BeltSlotAt(X, Y);
            if (Source == InvalidEntityId)
            {
                return false;
            }
            Belt& BeltEntity = BeltData[Source];
            if (!BeltPointsInto(BeltEntity, Entity.X, Entity.Y) || BeltEntity.Count == 0 ||
                BeltEntity.Front().Progress < BeltProgressPerTile)
            {
                return false;
            }
            OutItem = BeltEntity.Front().ItemId;
            OutX = X;
            OutY = Y;
            return true;
        };

        // 从输入源取走 1 件；成功时 OutItem 是取到的物品。
        auto TakeFromSource = [this, &Pipes](std::int32_t X, std::int32_t Y,
                                             std::uint16_t& OutItem) -> bool
        {
            if (Pipes.FindAt(X, Y) != nullptr)
            {
                if (!Pipes.Take(X, Y, OutItem))
                {
                    return false;
                }
                ++StatsData.PipeTransfers;
                return true;
            }
            const std::uint32_t Source = BeltSlotAt(X, Y);
            if (Source == InvalidEntityId)
            {
                return false;
            }
            BeltItem Taken;
            if (!BeltData[Source].TakeFront(Taken))
            {
                return false;
            }
            OutItem = Taken.ItemId;
            return true;
        };

        // 把取出的物品放回输入源（PushToSink 理论上不会失败；兜底绝不吞件）。
        auto RestoreToSource = [this, &Pipes](std::int32_t X, std::int32_t Y,
                                              std::uint16_t ItemId) noexcept
        {
            if (PipeNode* Node = Pipes.FindAtMutable(X, Y))
            {
                if (Node->AcceptsItem(ItemId))
                {
                    Node->ItemId = ItemId;
                    ++Node->Count;
                }
                return;
            }
            const std::uint32_t Source = BeltSlotAt(X, Y);
            if (Source != InvalidEntityId)
            {
                BeltData[Source].InsertSorted(BeltItem{ItemId, 0});
            }
        };

        // 1) 机械臂刚放进来 / 上一 tick 没送出去的待路由物品优先。
        if (Entity.HeldItem != Data::InvalidId)
        {
            const std::uint16_t ItemId = Entity.HeldItem;
            const std::uint8_t SinkCount = bSplitter ? 3 : 1;
            const std::uint8_t Start = bSplitter ? Entity.SwingPhase : 0;
            bool bPushed = false;
            for (std::uint8_t Probe = 0; Probe < SinkCount; ++Probe)
            {
                const std::uint8_t Index = static_cast<std::uint8_t>((Start + Probe) % SinkCount);
                if (PushToSink(Index, ItemId))
                {
                    if (bSplitter)
                    {
                        Entity.SwingPhase = static_cast<std::uint8_t>((Index + 1) % 3);
                    }
                    bPushed = true;
                    break;
                }
            }
            if (bPushed)
            {
                Entity.HeldItem = Data::InvalidId;
                Entity.HeldCount = 0;
                Entity.Status = MachineStatus::Running;
            }
            else
            {
                Entity.Status = MachineStatus::OutputFull;
            }
            continue; // 每 tick 最多 1 件
        }

        if (bSplitter)
        {
            // 2) 从背后输入口取 1 件；先找能收下的出口，全堵就回压、不取件。
            std::uint16_t ItemId = Data::InvalidId;
            std::int32_t SourceX = 0;
            std::int32_t SourceY = 0;
            if (!FindInput(0, ItemId, SourceX, SourceY))
            {
                Entity.Status = MachineStatus::MissingInput;
                continue;
            }
            int Chosen = -1;
            for (std::uint8_t Probe = 0; Probe < 3; ++Probe)
            {
                const std::uint8_t Index =
                    static_cast<std::uint8_t>((Entity.SwingPhase + Probe) % 3);
                std::int32_t SinkX = 0;
                std::int32_t SinkY = 0;
                OutputTile(Index, SinkX, SinkY);
                if (const PipeNode* Node = Pipes.FindAt(SinkX, SinkY))
                {
                    if (!PipePointsInto(*Node, Entity.X, Entity.Y) && Node->AcceptsItem(ItemId))
                    {
                        Chosen = static_cast<int>(Index);
                        break;
                    }
                    continue;
                }
                const std::uint32_t Target = BeltSlotAt(SinkX, SinkY);
                if (Target != InvalidEntityId && BeltCanAcceptOne(BeltData[Target], ItemId))
                {
                    Chosen = static_cast<int>(Index);
                    break;
                }
            }
            if (Chosen < 0)
            {
                Entity.Status = MachineStatus::OutputFull;
                continue;
            }

            std::uint16_t Taken = Data::InvalidId;
            if (!TakeFromSource(SourceX, SourceY, Taken))
            {
                Entity.Status = MachineStatus::MissingInput;
                continue;
            }
            if (!PushToSink(static_cast<std::uint8_t>(Chosen), Taken))
            {
                // 理论上不会发生（刚检查过）；兜底放回输入，绝不吞件。
                RestoreToSource(SourceX, SourceY, Taken);
                Entity.Status = MachineStatus::OutputFull;
                continue;
            }
            Entity.SwingPhase = static_cast<std::uint8_t>((Chosen + 1) % 3);
            Entity.Status = MachineStatus::Running;
            continue;
        }

        // 3) merger：输出口满就整机暂停，不碰任何输入（回压到 3 路输入）。
        std::int32_t SinkX = 0;
        std::int32_t SinkY = 0;
        OutputTile(0, SinkX, SinkY);
        const PipeNode* SinkPipe = Pipes.FindAt(SinkX, SinkY);
        const std::uint32_t SinkBelt = BeltSlotAt(SinkX, SinkY);
        if (SinkPipe == nullptr && SinkBelt == InvalidEntityId)
        {
            Entity.Status = MachineStatus::OutputFull;
            continue;
        }
        if (SinkPipe != nullptr && PipePointsInto(*SinkPipe, Entity.X, Entity.Y))
        {
            Entity.Status = MachineStatus::OutputFull;
            continue;
        }

        bool bAnyInput = false;
        bool bOutputFull = false;
        bool bTook = false;
        for (std::uint8_t Probe = 0; Probe < 3; ++Probe)
        {
            const std::uint8_t Index =
                static_cast<std::uint8_t>((Entity.SwingPhase + Probe) % 3);
            std::uint16_t ItemId = Data::InvalidId;
            std::int32_t InputX = 0;
            std::int32_t InputY = 0;
            if (!FindInput(Index, ItemId, InputX, InputY))
            {
                continue;
            }
            bAnyInput = true;

            bool bAccept = SinkPipe != nullptr ? SinkPipe->AcceptsItem(ItemId)
                                               : BeltCanAcceptOne(BeltData[SinkBelt], ItemId);
            if (!bAccept)
            {
                bOutputFull = true;
                continue;
            }

            std::uint16_t Taken = Data::InvalidId;
            if (!TakeFromSource(InputX, InputY, Taken))
            {
                continue;
            }
            if (!PushToSink(0, Taken))
            {
                RestoreToSource(InputX, InputY, Taken);
                bOutputFull = true;
                break;
            }
            Entity.SwingPhase = static_cast<std::uint8_t>((Index + 1) % 3);
            Entity.Status = MachineStatus::Running;
            bTook = true;
            break;
        }
        if (bTook)
        {
            continue;
        }
        Entity.Status = bOutputFull || bAnyInput ? MachineStatus::OutputFull
                                                 : MachineStatus::MissingInput;
    }
}

} // namespace World::Sim
