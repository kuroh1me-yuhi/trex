// world - 太空 Phase 2 预写：轨道视图数据模型实现（S23）。
#include "FactoryGame/Core/Space/SpaceHudModel.h"

#include <cstdio>
#include <cstring>

namespace World::Space
{
namespace
{

SpaceNodeStatus ComputeNodeStatus(const SpaceNode& Node, bool bHasFlightFrom,
                                  bool bHasFlightTo)
{
    if (Node.Kind == NodeKind::RestartArray && Node.bCompleted)
    {
        return SpaceNodeStatus::Completed;
    }
    bool bStorageFull = Node.StorageCount >= MaxNodeStorageTypes;
    for (std::uint8_t Index = 0; Index < Node.StorageCount && bStorageFull; ++Index)
    {
        if (Node.Storage[Index].Count < MaxNodeStoragePerType)
        {
            bStorageFull = false;
        }
    }
    if (bStorageFull)
    {
        return SpaceNodeStatus::StorageFull;
    }
    // 只有需要电的节点才会「没电」；太阳能/小行星/轨道核心被动运行。
    const bool bNeedsPower = Node.Kind == NodeKind::LaunchSite ||
                             Node.Kind == NodeKind::DronePort ||
                             Node.Kind == NodeKind::RestartArray;
    if (bNeedsPower && Node.PowerStored <= 0)
    {
        return SpaceNodeStatus::NoPower;
    }
    if (bHasFlightFrom || bHasFlightTo)
    {
        return SpaceNodeStatus::Busy;
    }
    return SpaceNodeStatus::Online;
}

std::int32_t PercentOf(std::int32_t Value, std::int32_t MaxValue)
{
    if (MaxValue <= 0)
    {
        return 0;
    }
    const std::int64_t Percent = static_cast<std::int64_t>(Value) * 100 / MaxValue;
    return static_cast<std::int32_t>(Percent < 0 ? 0 : (Percent > 100 ? 100 : Percent));
}

} // namespace

const char* SpaceNodeStatusKey(SpaceNodeStatus Status) noexcept
{
    switch (Status)
    {
    case SpaceNodeStatus::Online:
        return "online";
    case SpaceNodeStatus::NoPower:
        return "no_power";
    case SpaceNodeStatus::Busy:
        return "busy";
    case SpaceNodeStatus::StorageFull:
        return "storage_full";
    case SpaceNodeStatus::Completed:
        return "completed";
    case SpaceNodeStatus::NoPowerSource:
        return "no_power_source";
    }
    return "unknown";
}

SpaceHudModel BuildSpaceHudModel(const SpaceWorld& World)
{
    SpaceHudModel Model;
    Model.Tick = World.TickCount();
    Model.Checksum = World.Checksum();
    Model.LinkCount = static_cast<std::uint32_t>(World.Links().size());

    Model.Nodes.reserve(World.Nodes().size());
    for (const SpaceNode& Node : World.Nodes())
    {
        bool bHasFlightFrom = false;
        bool bHasFlightTo = false;
        for (const SpaceLink& Link : World.Links())
        {
            if (!Link.bInFlight)
            {
                continue;
            }
            if (Link.From == Node.Id)
            {
                bHasFlightFrom = true;
            }
            if (Link.To == Node.Id)
            {
                bHasFlightTo = true;
            }
        }

        SpaceHudNode Hud;
        Hud.Id = Node.Id;
        Hud.Kind = Node.Kind;
        Hud.KindKey = NodeKindKey(Node.Kind);
        Hud.StatusKey = SpaceNodeStatusKey(ComputeNodeStatus(Node, bHasFlightFrom, bHasFlightTo));
        Hud.X = Node.X;
        Hud.Y = Node.Y;
        Hud.PowerStored = Node.PowerStored;
        Hud.PowerCapacity = Node.PowerCapacity;
        Hud.PowerPercent = PercentOf(Node.PowerStored, Node.PowerCapacity);
        Hud.StorageCount = Node.StorageCount;
        Hud.Storage = Node.Storage;
        for (std::uint8_t Index = 0; Index < Node.StorageCount; ++Index)
        {
            Hud.ItemTotal += Node.Storage[Index].Count;
        }
        Hud.Progress = Node.Progress;
        Hud.ProgressTarget = Node.ProgressTarget;
        Hud.ProgressPercent = PercentOf(Node.Progress, Node.ProgressTarget);

        std::snprintf(Hud.Label, sizeof(Hud.Label), "%s #%u", NodeKindKey(Node.Kind),
                      static_cast<unsigned>(Node.Id));

        Model.TotalPowerStored += Node.PowerStored;
        Model.TotalPowerCapacity += Node.PowerCapacity;
        Model.TotalStoredItems += Hud.ItemTotal;
        if (Hud.ProgressPercent > Model.MegastructurePercent)
        {
            Model.MegastructurePercent = Hud.ProgressPercent;
        }
        Model.Nodes.push_back(Hud);
    }

    for (const SpaceLink& Link : World.Links())
    {
        SpaceHudLinkView View;
        View.Id = Link.Id;
        View.From = Link.From;
        View.To = Link.To;
        View.Capacity = Link.Capacity;
        View.TravelTicks = Link.TravelTicks;
        View.Progress = Link.Progress;
        View.bInFlight = Link.bInFlight;
        Model.Links.push_back(View);
    }

    for (const SpaceLink& Link : World.Links())
    {
        if (!Link.bInFlight)
        {
            continue;
        }
        SpaceHudFlight Flight;
        Flight.LinkId = Link.Id;
        Flight.From = Link.From;
        Flight.To = Link.To;
        Flight.CargoItem = Link.CargoItem;
        Flight.CargoCount = Link.CargoCount;
        Flight.Progress = Link.Progress;
        Flight.TravelTicks = Link.TravelTicks;
        Flight.ProgressPercent = PercentOf(Link.Progress, Link.TravelTicks);
        Model.Flights.push_back(Flight);
    }
    return Model;
}

std::string FormatSpaceHudModel(const SpaceHudModel& Model)
{
    std::string Text;
    char Line[256];
    std::snprintf(Line, sizeof(Line), "[orbit] tick=%llu nodes=%u links=%u flights=%u checksum=%016llx",
                  static_cast<unsigned long long>(Model.Tick),
                  static_cast<unsigned>(Model.Nodes.size()),
                  static_cast<unsigned>(Model.LinkCount),
                  static_cast<unsigned>(Model.Flights.size()),
                  static_cast<unsigned long long>(Model.Checksum));
    Text += Line;

    for (const SpaceHudNode& Node : Model.Nodes)
    {
        std::snprintf(Line, sizeof(Line),
                      "\n  node #%u %s power=%d/%d (%d%%) status=%s items=%d",
                      static_cast<unsigned>(Node.Id), Node.KindKey, Node.PowerStored,
                      Node.PowerCapacity, Node.PowerPercent, Node.StatusKey, Node.ItemTotal);
        Text += Line;
        for (std::uint8_t Index = 0; Index < Node.StorageCount; ++Index)
        {
            std::snprintf(Line, sizeof(Line), "\n    - item %u x%u",
                          static_cast<unsigned>(Node.Storage[Index].ItemId),
                          static_cast<unsigned>(Node.Storage[Index].Count));
            Text += Line;
        }
    }

    for (const SpaceHudFlight& Flight : Model.Flights)
    {
        std::snprintf(Line, sizeof(Line),
                      "\n  flight #%u node#%u -> node#%u item=%u x%u %d%% (%u/%u)",
                      static_cast<unsigned>(Flight.LinkId), static_cast<unsigned>(Flight.From),
                      static_cast<unsigned>(Flight.To), static_cast<unsigned>(Flight.CargoItem),
                      static_cast<unsigned>(Flight.CargoCount), Flight.ProgressPercent,
                      static_cast<unsigned>(Flight.Progress),
                      static_cast<unsigned>(Flight.TravelTicks));
        Text += Line;
    }
    return Text;
}

std::string FormatSpaceHudSummary(const SpaceHudModel& Model)
{
    char Line[256];
    std::snprintf(Line, sizeof(Line),
                  "tick=%llu nodes=%u links=%u flights=%u power=%d/%d items=%d mega=%d%% checksum=%016llx",
                  static_cast<unsigned long long>(Model.Tick),
                  static_cast<unsigned>(Model.Nodes.size()),
                  static_cast<unsigned>(Model.LinkCount),
                  static_cast<unsigned>(Model.Flights.size()), Model.TotalPowerStored,
                  Model.TotalPowerCapacity, Model.TotalStoredItems,
                  Model.MegastructurePercent, static_cast<unsigned long long>(Model.Checksum));
    return std::string(Line);
}

} // namespace World::Space
