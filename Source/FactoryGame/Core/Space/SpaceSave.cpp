// world - 太空 Phase 2 预写：Space 块桥接实现（S23）。
#include "FactoryGame/Core/Space/SpaceSave.h"

#include <cstddef>

namespace World::Space
{

World::Save::SpaceSave BuildSpaceSave(const SpaceWorld& World)
{
    World::Save::SpaceSave Save;
    Save.ApiVersion = SpaceApiVersion;
    Save.Tick = World.TickCount();
    Save.Checksum = World.Checksum();

    const SpaceStats& Stats = World.Stats();
    Save.Stats.CommandsApplied = Stats.CommandsApplied;
    Save.Stats.CommandsRejected = Stats.CommandsRejected;
    Save.Stats.NodesAdded = Stats.NodesAdded;
    Save.Stats.LinksAdded = Stats.LinksAdded;
    Save.Stats.Launches = Stats.Launches;
    Save.Stats.DronesSent = Stats.DronesSent;
    Save.Stats.ItemsDelivered = Stats.ItemsDelivered;
    Save.Stats.ItemsConsumedByMegastructure = Stats.ItemsConsumedByMegastructure;
    Save.Stats.SolarPowerGenerated = Stats.SolarPowerGenerated;

    Save.Nodes.reserve(World.Nodes().size());
    for (const SpaceNode& Node : World.Nodes())
    {
        World::Save::SpaceNodeSave Out;
        Out.Id = Node.Id;
        Out.Kind = static_cast<std::uint8_t>(Node.Kind);
        Out.X = Node.X;
        Out.Y = Node.Y;
        Out.Orbit = Node.Orbit;
        Out.SolarPanels = Node.SolarPanels;
        Out.PowerStored = Node.PowerStored;
        Out.PowerCapacity = Node.PowerCapacity;
        Out.StorageCount = Node.StorageCount;
        // 只搬 StorageCount 内的槽：SpaceNode::RemoveItem 走压缩后会留下尾部脏字节，
        // 而存档/快照要求「StorageCount 之后必须为空」（ApplySnapshot 会校验）。
        for (std::size_t Index = 0; Index < Node.StorageCount; ++Index)
        {
            Out.Storage[Index].ItemId = Node.Storage[Index].ItemId;
            Out.Storage[Index].Count = Node.Storage[Index].Count;
        }
        Out.Progress = Node.Progress;
        Out.ProgressTarget = Node.ProgressTarget;
        Out.FeedItem = Node.FeedItem;
        Out.bCompleted = Node.bCompleted;
        Save.Nodes.push_back(Out);
    }

    Save.Links.reserve(World.Links().size());
    for (const SpaceLink& Link : World.Links())
    {
        World::Save::SpaceLinkSave Out;
        Out.Id = Link.Id;
        Out.From = Link.From;
        Out.To = Link.To;
        Out.Capacity = Link.Capacity;
        Out.TravelTicks = Link.TravelTicks;
        Out.Progress = Link.Progress;
        Out.CargoItem = Link.CargoItem;
        Out.CargoCount = Link.CargoCount;
        Out.bInFlight = Link.bInFlight;
        Save.Links.push_back(Out);
    }
    return Save;
}

bool ApplySpaceSave(SpaceWorld& World, const World::Save::SpaceSave& Save,
                    const char** OutError)
{
    const auto Fail = [OutError](const char* Error) -> bool
    {
        if (OutError != nullptr)
        {
            *OutError = Error;
        }
        return false;
    };

    // v3 及更早的档没有太空内容：清空太空层（保留当前世界规则配置）。
    if (Save.IsEmpty() && Save.ApiVersion == 0)
    {
        World.Reset(World.Config());
        return true;
    }
    if (Save.ApiVersion != SpaceApiVersion)
    {
        return Fail("save space api version does not match this build");
    }

    SpaceSnapshot Snapshot;
    Snapshot.SpaceApiVersion = SpaceApiVersion;
    Snapshot.Tick = Save.Tick;
    Snapshot.Stats.CommandsApplied = Save.Stats.CommandsApplied;
    Snapshot.Stats.CommandsRejected = Save.Stats.CommandsRejected;
    Snapshot.Stats.NodesAdded = Save.Stats.NodesAdded;
    Snapshot.Stats.LinksAdded = Save.Stats.LinksAdded;
    Snapshot.Stats.Launches = Save.Stats.Launches;
    Snapshot.Stats.DronesSent = Save.Stats.DronesSent;
    Snapshot.Stats.ItemsDelivered = Save.Stats.ItemsDelivered;
    Snapshot.Stats.ItemsConsumedByMegastructure = Save.Stats.ItemsConsumedByMegastructure;
    Snapshot.Stats.SolarPowerGenerated = Save.Stats.SolarPowerGenerated;

    Snapshot.Nodes.reserve(Save.Nodes.size());
    for (const World::Save::SpaceNodeSave& In : Save.Nodes)
    {
        SpaceNode Node;
        Node.Id = In.Id;
        Node.Kind = static_cast<NodeKind>(In.Kind);
        Node.X = In.X;
        Node.Y = In.Y;
        Node.Orbit = In.Orbit;
        Node.SolarPanels = In.SolarPanels;
        Node.PowerStored = In.PowerStored;
        Node.PowerCapacity = In.PowerCapacity;
        Node.StorageCount = In.StorageCount;
        for (std::size_t Index = 0; Index < In.StorageCount; ++Index)
        {
            Node.Storage[Index].ItemId = In.Storage[Index].ItemId;
            Node.Storage[Index].Count = In.Storage[Index].Count;
        }
        Node.Progress = In.Progress;
        Node.ProgressTarget = In.ProgressTarget;
        Node.FeedItem = In.FeedItem;
        Node.bCompleted = In.bCompleted;
        Snapshot.Nodes.push_back(Node);
    }

    Snapshot.Links.reserve(Save.Links.size());
    for (const World::Save::SpaceLinkSave& In : Save.Links)
    {
        SpaceLink Link;
        Link.Id = In.Id;
        Link.From = In.From;
        Link.To = In.To;
        Link.Capacity = In.Capacity;
        Link.TravelTicks = In.TravelTicks;
        Link.Progress = In.Progress;
        Link.CargoItem = In.CargoItem;
        Link.CargoCount = In.CargoCount;
        Link.bInFlight = In.bInFlight;
        Snapshot.Links.push_back(Link);
    }

    return World.ApplySnapshot(Snapshot, OutError);
}

} // namespace World::Space
