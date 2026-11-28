// world - 太空模拟核心实现（SP1，引擎无关）。
//
// 规则实现全部是整数运算；没有 RNG、时间 seed、float/double、unordered_map 迭代。
// 相同命令序列 + 相同配置在任意帧切分下都给出一致的 Checksum（见 space_test.cpp）。
#include "FactoryGame/Core/Space/SpaceWorld.h"

#include <algorithm>
#include <cstddef>
#include <limits>

namespace World::Space
{
namespace
{

constexpr std::uint64_t FnvOffsetBasis = 14695981039346656037ull;
constexpr std::uint64_t FnvPrime = 1099511628211ull;

void Mix(std::uint64_t& Hash, std::uint64_t Value) noexcept
{
    Hash ^= Value;
    Hash *= FnvPrime;
}

void MixSigned(std::uint64_t& Hash, std::int32_t Value) noexcept
{
    Mix(Hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(Value)));
}

} // namespace

const char* NodeKindKey(NodeKind Kind) noexcept
{
    switch (Kind)
    {
    case NodeKind::OrbitCore:
        return "orbit_core";
    case NodeKind::Asteroid:
        return "asteroid";
    case NodeKind::ElevatorTop:
        return "elevator_top";
    case NodeKind::LaunchSite:
        return "launch_site";
    case NodeKind::SolarSatellite:
        return "solar_satellite";
    case NodeKind::DronePort:
        return "drone_port";
    case NodeKind::RestartArray:
        return "restart_array";
    }
    return "unknown";
}

std::int32_t SpaceNode::CountItem(std::uint16_t InItemId) const noexcept
{
    std::int32_t Total = 0;
    for (std::uint8_t Index = 0; Index < StorageCount; ++Index)
    {
        if (Storage[Index].ItemId == InItemId)
        {
            Total += Storage[Index].Count;
        }
    }
    return Total;
}

bool SpaceNode::CanAccept(std::uint16_t InItemId, std::int32_t InCount) const noexcept
{
    if (InItemId == InvalidSpaceItemId || InCount <= 0 || InCount > MaxNodeStoragePerType)
    {
        return false;
    }

    for (std::uint8_t Index = 0; Index < StorageCount; ++Index)
    {
        const ItemStack& Stack = Storage[Index];
        if (Stack.ItemId == InItemId)
        {
            return static_cast<std::int32_t>(Stack.Count) + InCount <= MaxNodeStoragePerType;
        }
    }
    return StorageCount < MaxNodeStorageTypes;
}

// ---------------------------------------------------------------------------
// 命令工厂
// ---------------------------------------------------------------------------

SpaceCommand SpaceCommand::AddNode(const SpaceNodeSetup& InSetup) noexcept
{
    SpaceCommand Command;
    Command.Type = SpaceCommandType::AddNode;
    Command.Node = InSetup;
    return Command;
}

SpaceCommand SpaceCommand::AddLink(SpaceNodeId InFrom, SpaceNodeId InTo,
                                   std::uint16_t InCapacity,
                                   std::uint16_t InTravelTicks) noexcept
{
    SpaceCommand Command;
    Command.Type = SpaceCommandType::AddLink;
    Command.From = InFrom;
    Command.To = InTo;
    Command.Capacity = InCapacity;
    Command.TravelTicks = InTravelTicks;
    return Command;
}

SpaceCommand SpaceCommand::Launch(SpaceNodeId InFrom, SpaceNodeId InTo,
                                  std::uint16_t InItemId, std::uint16_t InCount) noexcept
{
    SpaceCommand Command;
    Command.Type = SpaceCommandType::Launch;
    Command.From = InFrom;
    Command.To = InTo;
    Command.ItemId = InItemId;
    Command.Count = InCount;
    return Command;
}

SpaceCommand SpaceCommand::SendDrone(SpaceNodeId InFrom, SpaceNodeId InTo,
                                     std::uint16_t InItemId, std::uint16_t InCount) noexcept
{
    SpaceCommand Command;
    Command.Type = SpaceCommandType::SendDrone;
    Command.From = InFrom;
    Command.To = InTo;
    Command.ItemId = InItemId;
    Command.Count = InCount;
    return Command;
}

SpaceCommand SpaceCommand::AddPower(SpaceNodeId InNode, std::int32_t InPower) noexcept
{
    SpaceCommand Command;
    Command.Type = SpaceCommandType::AddPower;
    Command.To = InNode;
    Command.Power = InPower;
    return Command;
}

// ---------------------------------------------------------------------------
// SpaceWorld
// ---------------------------------------------------------------------------

SpaceWorld::SpaceWorld(const SpaceWorldConfig& InConfig) noexcept
{
    Reset(InConfig);
}

void SpaceWorld::Reset(const SpaceWorldConfig& InConfig) noexcept
{
    ConfigData = InConfig;
    // 配置下限归一：负成本当 0，巨构每 tick 至少消耗 1 件，避免“免费进度”。
    ConfigData.LaunchPowerCost = std::max(0, ConfigData.LaunchPowerCost);
    ConfigData.DronePowerCost = std::max(0, ConfigData.DronePowerCost);
    ConfigData.MegastructurePowerPerTick = std::max(0, ConfigData.MegastructurePowerPerTick);
    ConfigData.MegastructureFramesPerTick = std::max(1, ConfigData.MegastructureFramesPerTick);

    TickCounter = 0;
    StepAccumulatorUs = 0;
    NodeData.clear();
    LinkData.clear();
    PendingCommands.clear();
    LastResults.clear();
    StatsData = SpaceStats{};
}

void SpaceWorld::Enqueue(const SpaceCommand& Command)
{
    PendingCommands.push_back(Command);
}

void SpaceWorld::Enqueue(std::span<const SpaceCommand> Commands)
{
    PendingCommands.insert(PendingCommands.end(), Commands.begin(), Commands.end());
}

void SpaceWorld::Tick()
{
    ++TickCounter;
    ApplyQueuedCommands();
    TickSolar();
    TickFlights();
    TickMegastructure();
}

int SpaceWorld::AdvanceMicroseconds(std::int64_t DeltaMicroseconds)
{
    if (DeltaMicroseconds <= 0)
    {
        return 0;
    }

    constexpr std::int64_t MaxSafeDelta = std::numeric_limits<std::int64_t>::max() / 2;
    if (DeltaMicroseconds > MaxSafeDelta)
    {
        DeltaMicroseconds = MaxSafeDelta;
    }

    StepAccumulatorUs += DeltaMicroseconds;
    int Steps = 0;
    while (StepAccumulatorUs >= StepMicroseconds && Steps < MaxCatchUpSteps)
    {
        Tick();
        StepAccumulatorUs -= StepMicroseconds;
        ++Steps;
    }
    if (Steps == MaxCatchUpSteps && StepAccumulatorUs >= StepMicroseconds)
    {
        // 和 S3 一样：积压超过追帧上限就丢弃到不足一步，避免雪崩。
        StepAccumulatorUs = StepMicroseconds - 1;
    }
    return Steps;
}

int SpaceWorld::AdvanceMilliseconds(std::int64_t DeltaMilliseconds)
{
    if (DeltaMilliseconds <= 0)
    {
        return 0;
    }
    constexpr std::int64_t MaxSafeMilliseconds = std::numeric_limits<std::int64_t>::max() / 2000;
    if (DeltaMilliseconds > MaxSafeMilliseconds)
    {
        DeltaMilliseconds = MaxSafeMilliseconds;
    }
    return AdvanceMicroseconds(DeltaMilliseconds * 1000);
}

const SpaceNode* SpaceWorld::FindNode(SpaceNodeId Id) const noexcept
{
    if (Id < NodeData.size() && NodeData[Id].Id == Id)
    {
        return &NodeData[Id];
    }
    return nullptr;
}

SpaceNode* SpaceWorld::FindNodeMutable(SpaceNodeId Id) noexcept
{
    if (Id < NodeData.size() && NodeData[Id].Id == Id)
    {
        return &NodeData[Id];
    }
    return nullptr;
}

const SpaceLink* SpaceWorld::FindLink(SpaceNodeId From, SpaceNodeId To) const noexcept
{
    for (const SpaceLink& Link : LinkData)
    {
        if (Link.From == From && Link.To == To)
        {
            return &Link;
        }
    }
    return nullptr;
}

SpaceLink* SpaceWorld::FindLinkMutable(SpaceNodeId From, SpaceNodeId To) noexcept
{
    for (SpaceLink& Link : LinkData)
    {
        if (Link.From == From && Link.To == To)
        {
            return &Link;
        }
    }
    return nullptr;
}

const SpaceLink* SpaceWorld::FindLinkById(SpaceLinkId Id) const noexcept
{
    if (Id < LinkData.size() && LinkData[Id].Id == Id)
    {
        return &LinkData[Id];
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// 命令执行
// ---------------------------------------------------------------------------

void SpaceWorld::ApplyQueuedCommands()
{
    LastResults.clear();
    LastResults.reserve(PendingCommands.size());
    for (const SpaceCommand& Command : PendingCommands)
    {
        LastResults.push_back(ApplyCommand(Command));
    }
    PendingCommands.clear();
}

SpaceCommandResult SpaceWorld::ApplyCommand(const SpaceCommand& Command)
{
    SpaceCommandResult Result;
    Result.Command = Command;

    const auto Reject = [this, &Result](const char* Error) -> SpaceCommandResult
    {
        Result.bOk = false;
        Result.Error = Error;
        ++StatsData.CommandsRejected;
        return Result;
    };

    switch (Command.Type)
    {
    case SpaceCommandType::AddNode:
    {
        const SpaceNodeSetup& Setup = Command.Node;
        if (static_cast<std::uint8_t>(Setup.Kind) >= NodeKindCount)
        {
            return Reject("invalid node kind");
        }
        if (Setup.X < MinSpaceCoord || Setup.X > MaxSpaceCoord ||
            Setup.Y < MinSpaceCoord || Setup.Y > MaxSpaceCoord)
        {
            return Reject("node coordinate out of range");
        }
        if (Setup.Orbit > 3)
        {
            return Reject("orbit must be 0..3");
        }
        if (Setup.SolarPanels > 64)
        {
            return Reject("too many solar panels");
        }
        if (Setup.PowerCapacity < 0 || Setup.PowerCapacity > 1000000)
        {
            return Reject("power capacity out of range");
        }
        if (Setup.InitialCount > MaxNodeStorageTypes)
        {
            return Reject("too many initial storage types");
        }
        if (Setup.Kind == NodeKind::RestartArray &&
            (Setup.ProgressTarget < 0 || Setup.ProgressTarget > 1000000))
        {
            return Reject("progress target out of range");
        }
        if (NodeData.size() >= MaxSpaceNodes)
        {
            return Reject("node capacity reached");
        }
        for (std::uint8_t Index = 0; Index < Setup.InitialCount; ++Index)
        {
            const ItemStack& Stack = Setup.InitialStorage[Index];
            if (Stack.ItemId == InvalidSpaceItemId || Stack.Count == 0)
            {
                return Reject("invalid initial storage item");
            }
            for (std::uint8_t Other = 0; Other < Index; ++Other)
            {
                if (Setup.InitialStorage[Other].ItemId == Stack.ItemId)
                {
                    return Reject("duplicate initial storage item");
                }
            }
        }

        SpaceNode Node;
        Node.Id = static_cast<SpaceNodeId>(NodeData.size());
        Node.Kind = Setup.Kind;
        Node.X = Setup.X;
        Node.Y = Setup.Y;
        Node.Orbit = Setup.Orbit;
        Node.SolarPanels = Setup.Kind == NodeKind::SolarSatellite ? Setup.SolarPanels : 0;
        Node.PowerCapacity = Setup.PowerCapacity;
        Node.Progress = 0;
        Node.ProgressTarget =
            Setup.Kind == NodeKind::RestartArray ? Setup.ProgressTarget : 0;
        Node.FeedItem =
            Setup.Kind == NodeKind::RestartArray ? Setup.FeedItem : InvalidSpaceItemId;

        for (std::uint8_t Index = 0; Index < Setup.InitialCount; ++Index)
        {
            (void)AddItem(Node, Setup.InitialStorage[Index].ItemId,
                          Setup.InitialStorage[Index].Count);
        }

        NodeData.push_back(Node);
        ++StatsData.CommandsApplied;
        ++StatsData.NodesAdded;
        Result.bOk = true;
        Result.Value = static_cast<std::int32_t>(Node.Id);
        return Result;
    }

    case SpaceCommandType::AddLink:
    {
        if (Command.From == InvalidSpaceNodeId || Command.To == InvalidSpaceNodeId ||
            Command.From == Command.To)
        {
            return Reject("invalid link endpoints");
        }
        if (FindNode(Command.From) == nullptr || FindNode(Command.To) == nullptr)
        {
            return Reject("link endpoint does not exist");
        }
        if (Command.Capacity == 0 || Command.Capacity > MaxNodeStoragePerType)
        {
            return Reject("link capacity out of range");
        }
        if (Command.TravelTicks == 0 || Command.TravelTicks > 10000)
        {
            return Reject("link travel time out of range");
        }
        if (FindLink(Command.From, Command.To) != nullptr)
        {
            return Reject("duplicate link");
        }
        if (LinkData.size() >= MaxSpaceLinks)
        {
            return Reject("link capacity reached");
        }

        SpaceLink Link;
        Link.Id = static_cast<SpaceLinkId>(LinkData.size());
        Link.From = Command.From;
        Link.To = Command.To;
        Link.Capacity = Command.Capacity;
        Link.TravelTicks = Command.TravelTicks;
        LinkData.push_back(Link);

        ++StatsData.CommandsApplied;
        ++StatsData.LinksAdded;
        Result.bOk = true;
        Result.Value = static_cast<std::int32_t>(Link.Id);
        return Result;
    }

    case SpaceCommandType::Launch:
    {
        SpaceNode* From = FindNodeMutable(Command.From);
        SpaceNode* To = FindNodeMutable(Command.To);
        if (From == nullptr || To == nullptr || Command.From == Command.To)
        {
            return Reject("launch endpoint does not exist");
        }
        if (Command.ItemId == InvalidSpaceItemId || Command.Count == 0)
        {
            return Reject("invalid launch cargo");
        }
        if (From->Kind != NodeKind::LaunchSite)
        {
            return Reject("launch requires a launch site");
        }
        SpaceLink* Link = FindLinkMutable(Command.From, Command.To);
        if (Link == nullptr)
        {
            return Reject("launch has no link");
        }
        if (Link->bInFlight)
        {
            return Reject("link busy");
        }
        if (Command.Count > Link->Capacity)
        {
            return Reject("exceeds link capacity");
        }
        if (From->CountItem(Command.ItemId) < static_cast<std::int32_t>(Command.Count))
        {
            return Reject("not enough launch cargo");
        }

        const std::uint16_t FuelItem = ConfigData.RocketFuelItem;
        if (FuelItem != InvalidSpaceItemId)
        {
            const std::int32_t FuelNeeded =
                Command.ItemId == FuelItem ? static_cast<std::int32_t>(Command.Count) + 1 : 1;
            if (From->CountItem(FuelItem) < FuelNeeded)
            {
                return Reject("not enough rocket fuel");
            }
        }
        if (From->PowerStored < ConfigData.LaunchPowerCost)
        {
            return Reject("launch site has no power");
        }

        if (FuelItem != InvalidSpaceItemId && Command.ItemId == FuelItem)
        {
            (void)RemoveItem(*From, Command.ItemId,
                             static_cast<std::int32_t>(Command.Count) + 1);
        }
        else
        {
            (void)RemoveItem(*From, Command.ItemId, Command.Count);
            if (FuelItem != InvalidSpaceItemId)
            {
                (void)RemoveItem(*From, FuelItem, 1);
            }
        }
        From->PowerStored -= ConfigData.LaunchPowerCost;

        StartFlight(*Link, Command.ItemId, Command.Count);
        ++StatsData.CommandsApplied;
        ++StatsData.Launches;
        Result.bOk = true;
        Result.Value = Command.Count;
        return Result;
    }

    case SpaceCommandType::SendDrone:
    {
        SpaceNode* From = FindNodeMutable(Command.From);
        SpaceNode* To = FindNodeMutable(Command.To);
        if (From == nullptr || To == nullptr || Command.From == Command.To)
        {
            return Reject("drone endpoint does not exist");
        }
        if (Command.ItemId == InvalidSpaceItemId || Command.Count == 0)
        {
            return Reject("invalid drone cargo");
        }
        if (From->Kind != NodeKind::DronePort)
        {
            return Reject("send drone requires a drone port");
        }
        SpaceLink* Link = FindLinkMutable(Command.From, Command.To);
        if (Link == nullptr)
        {
            return Reject("drone has no link");
        }
        if (Link->bInFlight)
        {
            return Reject("link busy");
        }
        if (Command.Count > Link->Capacity)
        {
            return Reject("exceeds link capacity");
        }
        if (From->CountItem(Command.ItemId) < static_cast<std::int32_t>(Command.Count))
        {
            return Reject("not enough drone cargo");
        }
        if (From->PowerStored < ConfigData.DronePowerCost)
        {
            return Reject("drone port has no power");
        }

        (void)RemoveItem(*From, Command.ItemId, Command.Count);
        From->PowerStored -= ConfigData.DronePowerCost;
        StartFlight(*Link, Command.ItemId, Command.Count);
        ++StatsData.CommandsApplied;
        ++StatsData.DronesSent;
        Result.bOk = true;
        Result.Value = Command.Count;
        return Result;
    }

    case SpaceCommandType::AddPower:
    {
        SpaceNode* Node = FindNodeMutable(Command.To);
        if (Node == nullptr)
        {
            return Reject("power target does not exist");
        }
        if (Command.Power <= 0)
        {
            return Reject("power amount must be positive");
        }
        const std::int32_t Room = Node->PowerCapacity - Node->PowerStored;
        const std::int32_t Accepted =
            Room > 0 ? std::min(Command.Power, Room) : 0;
        Node->PowerStored += Accepted;
        ++StatsData.CommandsApplied;
        Result.bOk = true;
        Result.Value = Accepted;
        return Result;
    }
    }

    return Reject("unknown command type");
}

// ---------------------------------------------------------------------------
// 每 tick 系统
// ---------------------------------------------------------------------------

void SpaceWorld::TickSolar()
{
    for (SpaceNode& Node : NodeData)
    {
        if (Node.Kind != NodeKind::SolarSatellite || Node.SolarPanels == 0)
        {
            continue;
        }
        const std::uint16_t Orbit = Node.Orbit <= 3 ? Node.Orbit : 0;
        const std::int64_t Efficiency = SolarEfficiencyPercent[Orbit];
        const std::int64_t PerPanel = SolarPowerPerPanelPerTick * Efficiency / 100;
        const std::int64_t Generated = PerPanel * Node.SolarPanels;
        const std::int32_t Room = Node.PowerCapacity - Node.PowerStored;
        if (Room <= 0)
        {
            continue;
        }
        const std::int32_t Added = static_cast<std::int32_t>(std::min<std::int64_t>(Generated, Room));
        Node.PowerStored += Added;
        StatsData.SolarPowerGenerated += static_cast<std::uint64_t>(Added);
    }
}

void SpaceWorld::TickFlights()
{
    for (SpaceLink& Link : LinkData)
    {
        if (!Link.bInFlight)
        {
            continue;
        }
        if (Link.Progress < Link.TravelTicks)
        {
            ++Link.Progress;
        }
        if (Link.Progress < Link.TravelTicks)
        {
            continue;
        }

        SpaceNode* Destination = FindNodeMutable(Link.To);
        if (Destination == nullptr)
        {
            // Phase 1 没有删除命令；万一快照/未来扩展留下坏链接，清掉不崩溃、不复制货物。
            Link.bInFlight = false;
            Link.Progress = 0;
            Link.CargoItem = InvalidSpaceItemId;
            Link.CargoCount = 0;
            continue;
        }
        if (!Destination->CanAccept(Link.CargoItem, Link.CargoCount))
        {
            // 目标满：航班停在到达点等待空间；链接保持 busy，不丢货。
            continue;
        }

        const std::int32_t Added = AddItem(*Destination, Link.CargoItem, Link.CargoCount);
        if (Added == static_cast<std::int32_t>(Link.CargoCount))
        {
            StatsData.ItemsDelivered += static_cast<std::uint64_t>(Added);
            Link.bInFlight = false;
            Link.Progress = 0;
            Link.CargoItem = InvalidSpaceItemId;
            Link.CargoCount = 0;
        }
    }
}

void SpaceWorld::TickMegastructure()
{
    for (SpaceNode& Node : NodeData)
    {
        if (Node.Kind != NodeKind::RestartArray || Node.bCompleted)
        {
            continue;
        }
        if (Node.ProgressTarget <= 0 || Node.Progress >= Node.ProgressTarget)
        {
            Node.bCompleted = Node.Progress >= Node.ProgressTarget;
            continue;
        }
        if (Node.PowerStored < ConfigData.MegastructurePowerPerTick)
        {
            continue;
        }
        if (Node.FeedItem == InvalidSpaceItemId ||
            Node.CountItem(Node.FeedItem) < ConfigData.MegastructureFramesPerTick)
        {
            continue;
        }

        Node.PowerStored -= ConfigData.MegastructurePowerPerTick;
        (void)RemoveItem(Node, Node.FeedItem, ConfigData.MegastructureFramesPerTick);
        StatsData.ItemsConsumedByMegastructure +=
            static_cast<std::uint64_t>(ConfigData.MegastructureFramesPerTick);
        ++Node.Progress;
        if (Node.Progress >= Node.ProgressTarget)
        {
            Node.Progress = Node.ProgressTarget;
            Node.bCompleted = true;
        }
    }
}

// ---------------------------------------------------------------------------
// 物品/电力辅助
// ---------------------------------------------------------------------------

std::int32_t SpaceWorld::AddItem(SpaceNode& Node, std::uint16_t ItemId,
                                 std::int32_t Count) noexcept
{
    if (ItemId == InvalidSpaceItemId || Count <= 0)
    {
        return 0;
    }

    std::int32_t Remaining = Count;
    std::int32_t Added = 0;

    for (std::uint8_t Index = 0; Index < Node.StorageCount && Remaining > 0; ++Index)
    {
        ItemStack& Stack = Node.Storage[Index];
        if (Stack.ItemId != ItemId)
        {
            continue;
        }
        const std::int32_t Room = MaxNodeStoragePerType - Stack.Count;
        const std::int32_t Take = std::min(Room, Remaining);
        if (Take > 0)
        {
            Stack.Count = static_cast<std::uint16_t>(Stack.Count + Take);
            Remaining -= Take;
            Added += Take;
        }
    }

    while (Remaining > 0 && Node.StorageCount < MaxNodeStorageTypes)
    {
        const std::int32_t Take = std::min(Remaining, MaxNodeStoragePerType);
        ItemStack& Stack = Node.Storage[Node.StorageCount];
        Stack.ItemId = ItemId;
        Stack.Count = static_cast<std::uint16_t>(Take);
        ++Node.StorageCount;
        Remaining -= Take;
        Added += Take;
    }

    return Added;
}

std::int32_t SpaceWorld::RemoveItem(SpaceNode& Node, std::uint16_t ItemId,
                                    std::int32_t Count) noexcept
{
    if (ItemId == InvalidSpaceItemId || Count <= 0)
    {
        return 0;
    }

    std::int32_t Remaining = Count;
    std::int32_t Removed = 0;
    for (std::uint8_t Index = 0; Index < Node.StorageCount && Remaining > 0; ++Index)
    {
        ItemStack& Stack = Node.Storage[Index];
        if (Stack.ItemId != ItemId)
        {
            continue;
        }
        const std::int32_t Take = std::min(static_cast<std::int32_t>(Stack.Count), Remaining);
        Stack.Count = static_cast<std::uint16_t>(Stack.Count - Take);
        Remaining -= Take;
        Removed += Take;
    }

    // 稳定压缩：保留剩余物品的相对顺序（校验和/存档都按 Storage[0..StorageCount) 读）。
    std::uint8_t WriteIndex = 0;
    for (std::uint8_t ReadIndex = 0; ReadIndex < Node.StorageCount; ++ReadIndex)
    {
        if (Node.Storage[ReadIndex].Count == 0)
        {
            continue;
        }
        if (WriteIndex != ReadIndex)
        {
            Node.Storage[WriteIndex] = Node.Storage[ReadIndex];
        }
        ++WriteIndex;
    }
    Node.StorageCount = WriteIndex;

    return Removed;
}

void SpaceWorld::StartFlight(SpaceLink& Link, std::uint16_t ItemId,
                             std::uint16_t Count) noexcept
{
    Link.Progress = 0;
    Link.CargoItem = ItemId;
    Link.CargoCount = Count;
    Link.bInFlight = true;
}

// ---------------------------------------------------------------------------
// 校验和 / 快照
// ---------------------------------------------------------------------------

std::uint64_t SpaceWorld::Checksum() const noexcept
{
    std::uint64_t Hash = FnvOffsetBasis;

    Mix(Hash, SpaceApiVersion);
    Mix(Hash, TickCounter);

    Mix(Hash, NodeData.size());
    for (const SpaceNode& Node : NodeData)
    {
        Mix(Hash, Node.Id);
        Mix(Hash, static_cast<std::uint8_t>(Node.Kind));
        MixSigned(Hash, Node.X);
        MixSigned(Hash, Node.Y);
        Mix(Hash, Node.Orbit);
        Mix(Hash, Node.SolarPanels);
        MixSigned(Hash, Node.PowerStored);
        MixSigned(Hash, Node.PowerCapacity);
        Mix(Hash, Node.StorageCount);
        for (std::uint8_t Index = 0; Index < Node.StorageCount; ++Index)
        {
            Mix(Hash, Node.Storage[Index].ItemId);
            Mix(Hash, Node.Storage[Index].Count);
        }
        MixSigned(Hash, Node.Progress);
        MixSigned(Hash, Node.ProgressTarget);
        Mix(Hash, Node.FeedItem);
        Mix(Hash, Node.bCompleted ? 1u : 0u);
    }

    Mix(Hash, LinkData.size());
    for (const SpaceLink& Link : LinkData)
    {
        Mix(Hash, Link.Id);
        Mix(Hash, Link.From);
        Mix(Hash, Link.To);
        Mix(Hash, Link.Capacity);
        Mix(Hash, Link.TravelTicks);
        Mix(Hash, Link.Progress);
        Mix(Hash, Link.CargoItem);
        Mix(Hash, Link.CargoCount);
        Mix(Hash, Link.bInFlight ? 1u : 0u);
    }

    Mix(Hash, StatsData.CommandsApplied);
    Mix(Hash, StatsData.CommandsRejected);
    Mix(Hash, StatsData.NodesAdded);
    Mix(Hash, StatsData.LinksAdded);
    Mix(Hash, StatsData.Launches);
    Mix(Hash, StatsData.DronesSent);
    Mix(Hash, StatsData.ItemsDelivered);
    Mix(Hash, StatsData.ItemsConsumedByMegastructure);
    Mix(Hash, StatsData.SolarPowerGenerated);

    return Hash;
}

SpaceSnapshot SpaceWorld::Snapshot() const
{
    SpaceSnapshot Result;
    Result.SpaceApiVersion = SpaceApiVersion;
    Result.Tick = TickCounter;
    Result.Stats = StatsData;
    Result.Nodes = NodeData;
    Result.Links = LinkData;
    Result.Checksum = Checksum();
    return Result;
}

// ---------------------------------------------------------------------------
// S23：快照恢复（读档）与桥接搬货
// ---------------------------------------------------------------------------

bool SpaceWorld::ApplySnapshot(const SpaceSnapshot& Snapshot, const char** OutError)
{
    const auto Fail = [OutError](const char* Error) -> bool
    {
        if (OutError != nullptr)
        {
            *OutError = Error;
        }
        return false;
    };

    // 空快照（SpaceApiVersion 0 / 全空）等价于「清空太空层」，用于旧档迁移。
    const bool bEmpty = Snapshot.Nodes.empty() && Snapshot.Links.empty();
    if (Snapshot.SpaceApiVersion != SpaceApiVersion && !(bEmpty && Snapshot.SpaceApiVersion == 0))
    {
        return Fail("space snapshot api version mismatch");
    }
    if (Snapshot.Nodes.size() > MaxSpaceNodes)
    {
        return Fail("space snapshot has too many nodes");
    }
    if (Snapshot.Links.size() > MaxSpaceLinks)
    {
        return Fail("space snapshot has too many links");
    }

    for (std::size_t Index = 0; Index < Snapshot.Nodes.size(); ++Index)
    {
        const SpaceNode& Node = Snapshot.Nodes[Index];
        if (Node.Id != static_cast<SpaceNodeId>(Index))
        {
            return Fail("space node id does not match its slot");
        }
        if (static_cast<std::uint8_t>(Node.Kind) >= NodeKindCount)
        {
            return Fail("space node kind is out of range");
        }
        if (Node.X < MinSpaceCoord || Node.X > MaxSpaceCoord || Node.Y < MinSpaceCoord ||
            Node.Y > MaxSpaceCoord)
        {
            return Fail("space node coordinate is out of range");
        }
        if (Node.Orbit > 3 || Node.SolarPanels > 64)
        {
            return Fail("space node orbit/solar panels are out of range");
        }
        if (Node.PowerCapacity < 0 || Node.PowerCapacity > 1000000 ||
            Node.PowerStored < 0 || Node.PowerStored > Node.PowerCapacity)
        {
            return Fail("space node power is out of range");
        }
        if (Node.StorageCount > MaxNodeStorageTypes)
        {
            return Fail("space node has too many storage types");
        }
        if (Node.Progress < 0 || Node.ProgressTarget < 0 || Node.ProgressTarget > 1000000)
        {
            return Fail("space node progress is out of range");
        }
        if (Node.ProgressTarget > 0 && Node.Progress > Node.ProgressTarget)
        {
            return Fail("space node progress exceeds its target");
        }
        if (Node.bCompleted && (Node.ProgressTarget <= 0 || Node.Progress < Node.ProgressTarget))
        {
            return Fail("space node is completed without reaching its target");
        }
        for (std::uint8_t StackIndex = 0; StackIndex < MaxNodeStorageTypes; ++StackIndex)
        {
            const ItemStack& Stack = Node.Storage[StackIndex];
            if (StackIndex >= Node.StorageCount)
            {
                if (Stack.ItemId != InvalidSpaceItemId || Stack.Count != 0)
                {
                    return Fail("space node has a stack past its storage count");
                }
                continue;
            }
            if (Stack.ItemId == InvalidSpaceItemId || Stack.Count == 0 ||
                Stack.Count > MaxNodeStoragePerType)
            {
                return Fail("space node storage stack is invalid");
            }
            for (std::uint8_t Other = 0; Other < StackIndex; ++Other)
            {
                if (Node.Storage[Other].ItemId == Stack.ItemId)
                {
                    return Fail("space node has a duplicate storage item");
                }
            }
        }
    }

    for (std::size_t Index = 0; Index < Snapshot.Links.size(); ++Index)
    {
        const SpaceLink& Link = Snapshot.Links[Index];
        if (Link.Id != static_cast<SpaceLinkId>(Index))
        {
            return Fail("space link id does not match its slot");
        }
        if (Link.From == InvalidSpaceNodeId || Link.To == InvalidSpaceNodeId ||
            Link.From == Link.To || Link.From >= Snapshot.Nodes.size() ||
            Link.To >= Snapshot.Nodes.size())
        {
            return Fail("space link endpoint is invalid");
        }
        if (Link.Capacity == 0 || Link.Capacity > MaxNodeStoragePerType ||
            Link.TravelTicks == 0 || Link.TravelTicks > 10000)
        {
            return Fail("space link capacity/travel time is out of range");
        }
        if (Link.Progress > Link.TravelTicks)
        {
            return Fail("space link progress exceeds its travel time");
        }
        if (Link.bInFlight)
        {
            if (Link.CargoItem == InvalidSpaceItemId || Link.CargoCount == 0 ||
                Link.CargoCount > Link.Capacity)
            {
                return Fail("space link cargo is invalid");
            }
        }
        else if (Link.CargoItem != InvalidSpaceItemId || Link.CargoCount != 0 ||
                 Link.Progress != 0)
        {
            return Fail("idle space link still has flight state");
        }
        for (std::size_t Other = 0; Other < Index; ++Other)
        {
            if (Snapshot.Links[Other].From == Link.From && Snapshot.Links[Other].To == Link.To)
            {
                return Fail("space snapshot has a duplicate link");
            }
        }
    }

    NodeData = Snapshot.Nodes;
    LinkData = Snapshot.Links;
    StatsData = Snapshot.Stats;
    TickCounter = Snapshot.Tick;
    PendingCommands.clear();
    LastResults.clear();
    StepAccumulatorUs = 0;
    return true;
}

std::int32_t SpaceWorld::DepositToNode(SpaceNodeId Node, std::uint16_t ItemId,
                                       std::int32_t Count) noexcept
{
    SpaceNode* Target = FindNodeMutable(Node);
    if (Target == nullptr)
    {
        return 0;
    }
    return AddItem(*Target, ItemId, Count);
}

std::int32_t SpaceWorld::WithdrawFromNode(SpaceNodeId Node, std::uint16_t ItemId,
                                          std::int32_t Count) noexcept
{
    SpaceNode* Target = FindNodeMutable(Node);
    if (Target == nullptr)
    {
        return 0;
    }
    return RemoveItem(*Target, ItemId, Count);
}

std::int32_t SpaceWorld::ConsumeNodePower(SpaceNodeId Node, std::int32_t Power) noexcept
{
    SpaceNode* Target = FindNodeMutable(Node);
    if (Target == nullptr || Power <= 0)
    {
        return 0;
    }
    const std::int32_t Taken = std::min(Target->PowerStored, Power);
    Target->PowerStored -= Taken;
    return Taken;
}

} // namespace World::Space
