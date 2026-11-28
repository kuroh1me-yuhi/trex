// world - S13.3 管道物流网络实现（引擎无关）。
#include "FactorySim/Core/Sim/PipeNetwork.h"

#include <algorithm>
#include <functional>

namespace World::Sim
{
namespace
{

std::uint64_t PipeTileKey(std::int32_t X, std::int32_t Y) noexcept
{
    // 与 SimWorld::TileKey 完全一致（机器/传送带/管道共用同一套地块索引键）。
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(X)) << 32) |
           static_cast<std::uint64_t>(static_cast<std::uint32_t>(Y));
}

void PipeDirectionDelta(std::uint8_t Rotation, std::int32_t& OutDeltaX,
                        std::int32_t& OutDeltaY) noexcept
{
    switch (Rotation & 3u)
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

std::uint64_t Mix(std::uint64_t Hash, std::uint64_t Value) noexcept
{
    return HashCombine64(Hash, Value);
}

} // namespace

const char* PipeNodeKindKey(PipeNodeKind Kind) noexcept
{
    switch (Kind)
    {
    case PipeNodeKind::Joint:
        return "joint";
    case PipeNodeKind::MachinePort:
        return "machine_port";
    case PipeNodeKind::Pump:
        return "pump";
    }
    return "unknown";
}

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------

void PipeNetwork::Clear()
{
    NodesData.clear();
    EdgesData.clear();
    TickOrderData.clear();
    TileIndex.clear();
    bDirty = true;
}

std::uint32_t PipeNetwork::AddNode(std::uint16_t DefId, std::int32_t X, std::int32_t Y,
                                   std::uint8_t Rotation)
{
    const Data::MachineDef* Def = LookupMachine(DefId);
    if (Def == nullptr || Def->Kind != Data::MachineKind::Pipe)
    {
        return InvalidEntityId;
    }

    const std::uint32_t Slot = static_cast<std::uint32_t>(NodesData.size());
    NodesData.emplace_back();
    PipeNode& Node = NodesData.back();
    Node.Id = Slot;
    Node.bAlive = true;
    Node.DefId = DefId;
    Node.X = X;
    Node.Y = Y;
    Node.Rotation = static_cast<std::uint8_t>(Rotation & 3u);
    Node.Kind = Def->bPipePump ? PipeNodeKind::Pump : PipeNodeKind::Joint;
    ApplyDataDefaults(Node);
    IndexNode(Slot);
    bDirty = true;
    return Slot;
}

void PipeNetwork::RemoveNode(std::uint32_t Slot)
{
    if (Slot >= NodesData.size())
    {
        return;
    }
    UnindexNode(Slot);
    NodesData[Slot] = PipeNode{};
    NodesData[Slot].Id = Slot;
    bDirty = true;
}

void PipeNetwork::ApplyDataDefaults(PipeNode& Node) const
{
    const Data::MachineDef* Def = LookupMachine(Node.DefId);
    if (Def == nullptr)
    {
        Node.Tier = 1;
        Node.FlowPerSecond = 0;
        Node.Capacity = PipeJointCapacity;
        return;
    }
    Node.Tier = Def->PipeTier == 0 ? 1 : Def->PipeTier;
    Node.FlowPerSecond = static_cast<std::uint16_t>(std::max<std::int32_t>(0, Def->PipeFlowPerSecond));
    Node.Capacity = Def->bPipePump ? PipePumpCapacity : PipeJointCapacity;
    if (Node.Count > Node.Capacity)
    {
        Node.Count = Node.Capacity;
    }
    if (Node.Count == 0)
    {
        Node.ItemId = Data::InvalidId;
    }
}

void PipeNetwork::IndexNode(std::uint32_t Slot)
{
    const PipeNode& Node = NodesData[Slot];
    TileIndex[PipeTileKey(Node.X, Node.Y)] = Slot;
}

void PipeNetwork::UnindexNode(std::uint32_t Slot)
{
    const PipeNode& Node = NodesData[Slot];
    TileIndex.erase(PipeTileKey(Node.X, Node.Y));
}

// ---------------------------------------------------------------------------
// 重建：边 / 节点种类 / 压力 / 下游优先顺序
// ---------------------------------------------------------------------------

void PipeNetwork::Rebuild(const MachineTileIndex& MachineTiles)
{
    EdgesData.clear();
    TickOrderData.clear();

    // 1) 数据默认值 + 节点种类（泵 / 机器接口 / 接头）。
    for (PipeNode& Node : NodesData)
    {
        Node.OutEdge = InvalidEntityId;
        Node.Transferred = 0;
        if (!Node.bAlive)
        {
            continue;
        }
        ApplyDataDefaults(Node);

        const Data::MachineDef* Def = LookupMachine(Node.DefId);
        if (Def != nullptr && Def->bPipePump)
        {
            Node.Kind = PipeNodeKind::Pump;
            continue;
        }

        std::int32_t DeltaX = 0;
        std::int32_t DeltaY = 0;
        PipeDirectionDelta(Node.Rotation, DeltaX, DeltaY);
        const auto Found = MachineTiles.find(PipeTileKey(Node.X + DeltaX, Node.Y + DeltaY));
        Node.Kind = Found != MachineTiles.end() ? PipeNodeKind::MachinePort : PipeNodeKind::Joint;
    }

    // 2) 边：每根管道 → 它朝向的下一根管道（一根管道最多一条出边）。
    for (std::uint32_t Slot = 0; Slot < NodesData.size(); ++Slot)
    {
        PipeNode& Node = NodesData[Slot];
        if (!Node.bAlive)
        {
            continue;
        }
        std::int32_t DeltaX = 0;
        std::int32_t DeltaY = 0;
        PipeDirectionDelta(Node.Rotation, DeltaX, DeltaY);
        const std::uint32_t Target = NodeSlotAt(Node.X + DeltaX, Node.Y + DeltaY);
        if (Target == InvalidEntityId || Target == Slot || !NodesData[Target].bAlive)
        {
            continue;
        }
        PipeEdge Edge;
        Edge.From = Slot;
        Edge.To = Target;
        Edge.FlowPerSecond = Node.FlowPerSecond;
        Node.OutEdge = static_cast<std::uint32_t>(EdgesData.size());
        EdgesData.push_back(Edge);
    }

    // 3) 压力：按「管道相邻」求连通分量；分量内有泵则全分量 ×2。
    std::vector<std::uint8_t> Visited(NodesData.size(), 0);
    std::vector<std::uint32_t> Stack;
    std::vector<std::uint32_t> Component;
    for (std::uint32_t Start = 0; Start < NodesData.size(); ++Start)
    {
        if (!NodesData[Start].bAlive || Visited[Start] != 0)
        {
            continue;
        }
        Component.clear();
        Stack.clear();
        Stack.push_back(Start);
        Visited[Start] = 1;
        bool bHasPump = false;
        while (!Stack.empty())
        {
            const std::uint32_t Slot = Stack.back();
            Stack.pop_back();
            Component.push_back(Slot);
            if (NodesData[Slot].Kind == PipeNodeKind::Pump)
            {
                bHasPump = true;
            }
            const PipeNode& Node = NodesData[Slot];
            static constexpr std::int32_t NeighborX[PipeDirections] = {0, 1, 0, -1};
            static constexpr std::int32_t NeighborY[PipeDirections] = {1, 0, -1, 0};
            for (std::uint8_t Direction = 0; Direction < PipeDirections; ++Direction)
            {
                const std::uint32_t Other =
                    NodeSlotAt(Node.X + NeighborX[Direction], Node.Y + NeighborY[Direction]);
                if (Other != InvalidEntityId && Visited[Other] == 0 && NodesData[Other].bAlive)
                {
                    Visited[Other] = 1;
                    Stack.push_back(Other);
                }
            }
        }
        const std::uint8_t Pressure = bHasPump ? PipeMaxPressure : 1;
        for (const std::uint32_t Slot : Component)
        {
            NodesData[Slot].Pressure = Pressure;
        }
    }

    // 4) 有效每 tick 流量 = 名义流量/10 × 压力。
    for (PipeNode& Node : NodesData)
    {
        if (!Node.bAlive)
        {
            Node.Pressure = 1;
            Node.FlowPerTick = 0;
            continue;
        }
        const std::uint32_t PerTick = static_cast<std::uint32_t>(Node.FlowPerSecond) / 10u;
        const std::uint32_t Effective = std::max<std::uint32_t>(1u, PerTick) * Node.Pressure;
        Node.FlowPerTick = static_cast<std::uint8_t>(std::min<std::uint32_t>(255u, Effective));
    }

    // 5) 下游优先（先处理下游，再处理本节点；环按 DFS 顺序打破）。
    std::vector<std::uint8_t> State(NodesData.size(), 0);
    std::function<void(std::uint32_t)> Visit = [this, &State, &Visit](std::uint32_t Slot)
    {
        if (Slot >= NodesData.size() || !NodesData[Slot].bAlive || State[Slot] != 0)
        {
            return;
        }
        State[Slot] = 1;
        PipeNode& Node = NodesData[Slot];
        if (Node.OutEdge != InvalidEntityId)
        {
            const std::uint32_t Target = EdgesData[Node.OutEdge].To;
            if (Target < State.size() && State[Target] == 0)
            {
                Visit(Target);
            }
        }
        State[Slot] = 2;
        TickOrderData.push_back(Slot);
    };
    for (std::uint32_t Slot = 0; Slot < NodesData.size(); ++Slot)
    {
        if (NodesData[Slot].bAlive && State[Slot] == 0)
        {
            Visit(Slot);
        }
    }

    bDirty = false;
}

// ---------------------------------------------------------------------------
// 每 tick 推进
// ---------------------------------------------------------------------------

std::uint32_t PipeNetwork::Tick()
{
    std::uint32_t Moved = 0;
    for (const std::uint32_t Slot : TickOrderData)
    {
        PipeNode& From = NodesData[Slot];
        if (!From.bAlive || From.Count == 0 || From.OutEdge == InvalidEntityId)
        {
            continue;
        }
        PipeEdge& Edge = EdgesData[From.OutEdge];
        if (Edge.To >= NodesData.size())
        {
            continue;
        }
        PipeNode& To = NodesData[Edge.To];
        if (!To.bAlive || To.IsFull() || (To.Count > 0 && To.ItemId != From.ItemId))
        {
            continue; // 下游满 / 物品不同：回压，上游暂停
        }
        const std::uint32_t Space = static_cast<std::uint32_t>(To.Capacity - To.Count);
        const std::uint32_t Budget = From.FlowPerTick == 0 ? 1u : From.FlowPerTick;
        const std::uint32_t Amount = std::min<std::uint32_t>(
            {static_cast<std::uint32_t>(From.Count), Space, Budget});
        if (Amount == 0)
        {
            continue;
        }
        To.ItemId = From.ItemId;
        To.Count = static_cast<std::uint16_t>(To.Count + Amount);
        From.Count = static_cast<std::uint16_t>(From.Count - Amount);
        if (From.Count == 0)
        {
            From.ItemId = Data::InvalidId;
        }
        Edge.Transfers += Amount;
        From.Transferred += Amount;
        Moved += Amount;
    }
    return Moved;
}

// ---------------------------------------------------------------------------
// 查询
// ---------------------------------------------------------------------------

std::uint32_t PipeNetwork::NodeSlotAt(std::int32_t X, std::int32_t Y) const noexcept
{
    const auto Found = TileIndex.find(PipeTileKey(X, Y));
    return Found == TileIndex.end() ? InvalidEntityId : Found->second;
}

const PipeNode* PipeNetwork::FindAt(std::int32_t X, std::int32_t Y) const noexcept
{
    const std::uint32_t Slot = NodeSlotAt(X, Y);
    return Slot == InvalidEntityId ? nullptr : &NodesData[Slot];
}

PipeNode* PipeNetwork::FindAtMutable(std::int32_t X, std::int32_t Y) noexcept
{
    const std::uint32_t Slot = NodeSlotAt(X, Y);
    return Slot == InvalidEntityId ? nullptr : &NodesData[Slot];
}

const PipeNode* PipeNetwork::FindBySlot(std::uint32_t Slot) const noexcept
{
    if (Slot >= NodesData.size() || !NodesData[Slot].bAlive)
    {
        return nullptr;
    }
    return &NodesData[Slot];
}

std::uint32_t PipeNetwork::AliveCount() const noexcept
{
    std::uint32_t Count = 0;
    for (const PipeNode& Node : NodesData)
    {
        if (Node.bAlive)
        {
            ++Count;
        }
    }
    return Count;
}

std::uint32_t PipeNetwork::TotalItems() const noexcept
{
    std::uint32_t Count = 0;
    for (const PipeNode& Node : NodesData)
    {
        if (Node.bAlive)
        {
            Count += Node.Count;
        }
    }
    return Count;
}

std::uint32_t PipeNetwork::TotalCapacity() const noexcept
{
    std::uint32_t Count = 0;
    for (const PipeNode& Node : NodesData)
    {
        if (Node.bAlive)
        {
            Count += Node.Capacity;
        }
    }
    return Count;
}

// ---------------------------------------------------------------------------
// 机械臂 / 接头接口
// ---------------------------------------------------------------------------

bool PipeNetwork::CanPush(std::int32_t X, std::int32_t Y, std::uint16_t ItemId) const noexcept
{
    const PipeNode* Node = FindAt(X, Y);
    return Node != nullptr && Node->AcceptsItem(ItemId);
}

bool PipeNetwork::Push(std::int32_t X, std::int32_t Y, std::uint16_t ItemId) noexcept
{
    PipeNode* Node = FindAtMutable(X, Y);
    if (Node == nullptr || !Node->AcceptsItem(ItemId))
    {
        return false;
    }
    Node->ItemId = ItemId;
    ++Node->Count;
    return true;
}

bool PipeNetwork::CanTake(std::int32_t X, std::int32_t Y) const noexcept
{
    const PipeNode* Node = FindAt(X, Y);
    return Node != nullptr && Node->Count > 0;
}

bool PipeNetwork::Take(std::int32_t X, std::int32_t Y, std::uint16_t& OutItemId) noexcept
{
    PipeNode* Node = FindAtMutable(X, Y);
    if (Node == nullptr || Node->Count == 0)
    {
        return false;
    }
    OutItemId = Node->ItemId;
    --Node->Count;
    if (Node->Count == 0)
    {
        Node->ItemId = Data::InvalidId;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 读档 / 校验和
// ---------------------------------------------------------------------------

void PipeNetwork::SetNodes(std::vector<PipeNode> InNodes)
{
    NodesData = std::move(InNodes);
    TileIndex.clear();
    EdgesData.clear();
    TickOrderData.clear();
    for (std::uint32_t Slot = 0; Slot < NodesData.size(); ++Slot)
    {
        PipeNode& Node = NodesData[Slot];
        Node.Id = Slot;
        Node.OutEdge = InvalidEntityId;
        Node.Transferred = 0;
        if (Node.bAlive)
        {
            IndexNode(Slot);
        }
    }
    bDirty = true;
}

std::uint64_t PipeNetwork::Checksum() const noexcept
{
    std::uint64_t Hash = 0xCBF29CE484222325ull;
    for (std::uint32_t Slot = 0; Slot < NodesData.size(); ++Slot)
    {
        const PipeNode& Node = NodesData[Slot];
        if (!Node.bAlive)
        {
            continue;
        }
        Hash = Mix(Hash, Slot);
        Hash = Mix(Hash, Node.DefId);
        Hash = Mix(Hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(Node.X)));
        Hash = Mix(Hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(Node.Y)));
        Hash = Mix(Hash, Node.Rotation);
        Hash = Mix(Hash, Node.Tier);
        Hash = Mix(Hash, Node.FlowPerSecond);
        Hash = Mix(Hash, static_cast<std::uint8_t>(Node.Kind));
        Hash = Mix(Hash, Node.Pressure);
        Hash = Mix(Hash, Node.FlowPerTick);
        Hash = Mix(Hash, Node.Capacity);
        Hash = Mix(Hash, Node.Count);
        Hash = Mix(Hash, Node.ItemId);
    }
    for (const PipeEdge& Edge : EdgesData)
    {
        Hash = Mix(Hash, Edge.From);
        Hash = Mix(Hash, Edge.To);
        Hash = Mix(Hash, Edge.FlowPerSecond);
    }
    return Hash;
}

} // namespace World::Sim
