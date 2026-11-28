// world - S40f：停靠状态（复用 S23 SpaceNode 的 Progress/ProgressTarget/bCompleted）。
#include "FactoryGame/Core/Space/S40fDocking.h"

namespace World::Space::S40f
{

const char* DockingPhaseKey(DockingPhase Phase) noexcept
{
    switch (Phase)
    {
    case DockingPhase::Idle:
        return "Idle";
    case DockingPhase::Approach:
        return "Approach";
    case DockingPhase::Attitude:
        return "Attitude";
    case DockingPhase::Contact:
        return "Contact";
    case DockingPhase::Locked:
        return "Locked";
    default:
        return "Unknown";
    }
}

bool IsDockingNode(const SpaceNode& Node) noexcept
{
    return Node.ProgressTarget == DockingProgressTarget;
}

DockingStatus ReadDockingStatus(const SpaceWorld& World, SpaceNodeId Node) noexcept
{
    DockingStatus Status;
    Status.Node = Node;
    const SpaceNode* Found = World.FindNode(Node);
    if (Found == nullptr)
    {
        return Status;
    }
    Status.bDockingNode = IsDockingNode(*Found);
    Status.Progress = Found->Progress;
    Status.ProgressTarget = Found->ProgressTarget;
    Status.bCompleted = Found->bCompleted;
    if (Status.bDockingNode)
    {
        if (Found->bCompleted && Found->Progress >= DockingProgressTarget)
        {
            Status.Phase = DockingPhase::Locked;
        }
        else if (Found->Progress >= 1 && Found->Progress <= 3)
        {
            Status.Phase = static_cast<DockingPhase>(Found->Progress);
        }
        else
        {
            Status.Phase = DockingPhase::Idle;
        }
    }
    return Status;
}

DockingPhase GetDockingPhase(const SpaceWorld& World, SpaceNodeId Node,
                             const char** OutError) noexcept
{
    if (World.FindNode(Node) == nullptr)
    {
        if (OutError != nullptr)
        {
            *OutError = "s40f docking node does not exist";
        }
        return DockingPhase::Idle;
    }
    return ReadDockingStatus(World, Node).Phase;
}

bool SetDockingPhase(SpaceWorld& World, SpaceNodeId Node, DockingPhase Phase,
                     const char** OutError) noexcept
{
    const auto Fail = [OutError](const char* Error) -> bool
    {
        if (OutError != nullptr)
        {
            *OutError = Error;
        }
        return false;
    };

    const SpaceNode* Existing = World.FindNode(Node);
    if (Existing == nullptr)
    {
        return Fail("s40f docking node does not exist");
    }
    if (Existing->Kind != NodeKind::OrbitCore)
    {
        return Fail("s40f docking node must be an OrbitCore");
    }
    const auto PhaseValue = static_cast<std::uint8_t>(Phase);
    if (PhaseValue > static_cast<std::uint8_t>(DockingPhase::Locked))
    {
        return Fail("s40f docking phase is out of range");
    }

    // 走 S23 的读档接口：先取快照、只改这一颗节点的三个进度格，再交回
    // ApplySnapshot 做全量校验。这样无论存档格式还是校验规则都只有一份。
    SpaceSnapshot Snapshot = World.Snapshot();
    if (Node >= Snapshot.Nodes.size())
    {
        return Fail("s40f docking node is not in the snapshot");
    }
    // S23 的 RemoveItem 会做稳定压缩，但不会清掉 StorageCount 之外的旧槽；而
    // ApplySnapshot 要求这些槽必须为空（"stack past its storage count"）。这里
    // 只把非活动槽清零，活动槽 [0, StorageCount) 原样保留，因此不会改变任何
    // 有效货物状态，也不改 Core 的压缩逻辑。
    for (SpaceNode& NodeState : Snapshot.Nodes)
    {
        for (std::uint8_t Index = NodeState.StorageCount; Index < MaxNodeStorageTypes; ++Index)
        {
            NodeState.Storage[Index].ItemId = InvalidSpaceItemId;
            NodeState.Storage[Index].Count = 0;
        }
    }

    SpaceNode& Target = Snapshot.Nodes[Node];
    Target.ProgressTarget = DockingProgressTarget;
    Target.Progress = static_cast<std::int32_t>(PhaseValue);
    Target.bCompleted = Phase == DockingPhase::Locked;
    return World.ApplySnapshot(Snapshot, OutError);
}

} // namespace World::Space::S40f
