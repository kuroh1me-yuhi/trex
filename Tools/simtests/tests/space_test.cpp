// world - SP1 太空模拟核心单元测试（发射/航班/无人机/容量/太阳能/巨构/确定性/边界）。
//
// 这些测试跑在 MinGW + CTest 下（Tools/simtests）；太空层不 include UE/
// SimWorld，唯一的外部依赖是测试自己从 S1 生成头里查真实物品 Id。
#include "TestMain.h"

#include "FactoryGame/Core/Space/SpaceWorld.h"
#include "FactorySim/Core/Generated/DataTables.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace World;
using namespace World::Space;

namespace
{

std::uint16_t Item(const char* Key)
{
    const std::uint16_t Id = Data::FindItemId(Key);
    REQUIRE(Id != Data::InvalidId);
    return Id;
}

SpaceWorldConfig MakeConfig()
{
    SpaceWorldConfig Config;
    Config.RocketFuelItem = Item("rocket_fuel");
    return Config;
}

SpaceCommandResult Apply(SpaceWorld& World, const SpaceCommand& Command)
{
    World.Enqueue(Command);
    World.Tick();
    REQUIRE(World.LastCommandResults().size() == 1u);
    return World.LastCommandResults().front();
}

SpaceNodeId AddNode(SpaceWorld& World, const SpaceNodeSetup& Setup)
{
    const SpaceCommandResult Result = Apply(World, SpaceCommand::AddNode(Setup));
    REQUIRE(Result.bOk);
    return static_cast<SpaceNodeId>(Result.Value);
}

SpaceLinkId AddLink(SpaceWorld& World, SpaceNodeId From, SpaceNodeId To,
                    std::uint16_t Capacity, std::uint16_t TravelTicks)
{
    const SpaceCommandResult Result = Apply(
        World, SpaceCommand::AddLink(From, To, Capacity, TravelTicks));
    REQUIRE(Result.bOk);
    return static_cast<SpaceLinkId>(Result.Value);
}

void AddPower(SpaceWorld& World, SpaceNodeId Node, std::int32_t Power)
{
    const SpaceCommandResult Result = Apply(World, SpaceCommand::AddPower(Node, Power));
    REQUIRE(Result.bOk);
}

std::int32_t CountItem(const SpaceWorld& World, SpaceNodeId Node, std::uint16_t ItemId)
{
    const SpaceNode* Found = World.FindNode(Node);
    REQUIRE(Found != nullptr);
    return Found->CountItem(ItemId);
}

std::int32_t PowerOf(const SpaceWorld& World, SpaceNodeId Node)
{
    const SpaceNode* Found = World.FindNode(Node);
    REQUIRE(Found != nullptr);
    return Found->PowerStored;
}

std::int32_t ProgressOf(const SpaceWorld& World, SpaceNodeId Node)
{
    const SpaceNode* Found = World.FindNode(Node);
    REQUIRE(Found != nullptr);
    return Found->Progress;
}

/// 一个发射台 + 一个轨道核心 + 一条链接的固定 2 节点场景。
struct FLaunchScene
{
    SpaceWorld World;
    SpaceNodeId Site = InvalidSpaceNodeId;
    SpaceNodeId Core = InvalidSpaceNodeId;

    FLaunchScene(std::uint16_t TravelTicks, std::uint16_t LinkCapacity,
                 std::uint16_t CargoCount, std::uint16_t CoreInitialCount = 0)
        : World(MakeConfig())
    {
        const std::uint16_t Titanium = Item("titanium_ingot");
        SpaceNodeSetup SiteSetup;
        SiteSetup.Kind = NodeKind::LaunchSite;
        SiteSetup.PowerCapacity = 1000;
        SiteSetup.AddItem(Item("rocket_fuel"), 5).AddItem(Titanium, CargoCount);
        Site = AddNode(World, SiteSetup);
        AddPower(World, Site, 1000);

        SpaceNodeSetup CoreSetup;
        CoreSetup.Kind = NodeKind::OrbitCore;
        if (CoreInitialCount > 0)
        {
            CoreSetup.AddItem(Titanium, CoreInitialCount);
        }
        Core = AddNode(World, CoreSetup);
        AddLink(World, Site, Core, LinkCapacity, TravelTicks);
    }
};

} // namespace

// ---------------------------------------------------------------------------
// 发射 / 航班
// ---------------------------------------------------------------------------

TEST("space.launch_arrival")
{
    const std::uint16_t Titanium = Item("titanium_ingot");
    const std::uint16_t Fuel = Item("rocket_fuel");

    FLaunchScene Scene(5, 10, 20);
    const SpaceCommandResult Result = Apply(
        Scene.World, SpaceCommand::Launch(Scene.Site, Scene.Core, Titanium, 10));
    CHECK(Result.bOk);
    CHECK_EQ(Result.Value, 10);

    // 发射 tick：扣货、扣燃料、扣电、航班走第 1 格进度。
    CHECK_EQ(static_cast<int>(CountItem(Scene.World, Scene.Core, Titanium)), 0);
    CHECK_EQ(static_cast<int>(CountItem(Scene.World, Scene.Site, Titanium)), 10);
    CHECK_EQ(static_cast<int>(CountItem(Scene.World, Scene.Site, Fuel)), 4);
    CHECK_EQ(static_cast<int>(PowerOf(Scene.World, Scene.Site)), 980);

    const SpaceLink* Link = Scene.World.FindLink(Scene.Site, Scene.Core);
    REQUIRE(Link != nullptr);
    CHECK(Link->bInFlight);
    CHECK_EQ(Link->Progress, static_cast<std::uint16_t>(1));

    // TravelTicks=5：第 1 格在发射 tick 走，之后 3 tick 到第 4 格，仍不到货。
    for (int Index = 0; Index < 3; ++Index)
    {
        Scene.World.Tick();
    }
    CHECK_EQ(static_cast<int>(CountItem(Scene.World, Scene.Core, Titanium)), 0);
    CHECK_EQ(Link->Progress, static_cast<std::uint16_t>(4));

    Scene.World.Tick();
    CHECK_EQ(static_cast<int>(CountItem(Scene.World, Scene.Core, Titanium)), 10);
    Link = Scene.World.FindLink(Scene.Site, Scene.Core);
    REQUIRE(Link != nullptr);
    CHECK(!Link->bInFlight);
    CHECK_EQ(Link->Progress, static_cast<std::uint16_t>(0));
}

TEST("space.launch_flight_time")
{
    const std::uint16_t Titanium = Item("titanium_ingot");
    constexpr std::uint16_t TravelTicks = 8;

    FLaunchScene Scene(TravelTicks, 10, 20);
    const SpaceCommandResult Result = Apply(
        Scene.World, SpaceCommand::Launch(Scene.Site, Scene.Core, Titanium, 3));
    CHECK(Result.bOk);

    int ArrivalAfterTicks = -1;
    for (int Index = 1; Index <= 12; ++Index)
    {
        Scene.World.Tick();
        if (ArrivalAfterTicks < 0 &&
            CountItem(Scene.World, Scene.Core, Titanium) > 0)
        {
            ArrivalAfterTicks = Index;
        }
    }

    // 发射 tick 已经走第 1 格，所以再 tick (TravelTicks - 1) 次到货。
    CHECK_EQ(ArrivalAfterTicks, static_cast<int>(TravelTicks) - 1);
    CHECK_EQ(static_cast<int>(CountItem(Scene.World, Scene.Core, Titanium)), 3);
}

// ---------------------------------------------------------------------------
// 无人机 / 容量
// ---------------------------------------------------------------------------

TEST("space.drone_throughput")
{
    const std::uint16_t Titanium = Item("titanium_ingot");
    SpaceWorld World;

    SpaceNodeSetup PortSetup;
    PortSetup.Kind = NodeKind::DronePort;
    PortSetup.PowerCapacity = 1000;
    PortSetup.AddItem(Titanium, 100);
    const SpaceNodeId Port = AddNode(World, PortSetup);
    AddPower(World, Port, 1000);

    SpaceNodeSetup CoreSetup;
    CoreSetup.Kind = NodeKind::OrbitCore;
    const SpaceNodeId Core = AddNode(World, CoreSetup);
    AddLink(World, Port, Core, 5, 10);

    int Accepted = 0;
    int Rejected = 0;
    for (int Tick = 0; Tick < 30; ++Tick)
    {
        const SpaceCommandResult Result = Apply(
            World, SpaceCommand::SendDrone(Port, Core, Titanium, 5));
        if (Result.bOk)
        {
            ++Accepted;
        }
        else
        {
            ++Rejected;
        }
    }

    // 一次航班占用链接 10 tick，吞吐 = 5 件 / 10 tick；30 tick 内发出 3 班、到货 15 件。
    CHECK_EQ(Accepted, 3);
    CHECK_EQ(Rejected, 27);
    CHECK_EQ(static_cast<int>(CountItem(World, Core, Titanium)), 15);
    CHECK_EQ(static_cast<int>(CountItem(World, Port, Titanium)), 85);
    CHECK_EQ(static_cast<int>(PowerOf(World, Port)), 985);
    CHECK_EQ(static_cast<int>(World.Stats().DronesSent), 3);
}

TEST("space.link_capacity")
{
    const std::uint16_t Titanium = Item("titanium_ingot");

    FLaunchScene Scene(2, 10, 20);
    const int SourceBefore = static_cast<int>(CountItem(Scene.World, Scene.Site, Titanium));
    const int PowerBefore = static_cast<int>(PowerOf(Scene.World, Scene.Site));

    // 超过链接容量：拒绝，且不改任何状态。
    const SpaceCommandResult TooBig = Apply(
        Scene.World, SpaceCommand::Launch(Scene.Site, Scene.Core, Titanium, 11));
    CHECK(!TooBig.bOk);
    CHECK(TooBig.Error != nullptr && TooBig.Error[0] != '\0');
    CHECK_EQ(static_cast<int>(CountItem(Scene.World, Scene.Site, Titanium)), SourceBefore);
    CHECK_EQ(static_cast<int>(PowerOf(Scene.World, Scene.Site)), PowerBefore);

    const SpaceLink* Link = Scene.World.FindLink(Scene.Site, Scene.Core);
    REQUIRE(Link != nullptr);
    CHECK(!Link->bInFlight);

    // 正好等于容量：接受。
    const SpaceCommandResult Exact = Apply(
        Scene.World, SpaceCommand::Launch(Scene.Site, Scene.Core, Titanium, 10));
    CHECK(Exact.bOk);
    Scene.World.Tick();
    CHECK_EQ(static_cast<int>(CountItem(Scene.World, Scene.Core, Titanium)), 10);
}

TEST("space.launch_power")
{
    const std::uint16_t Titanium = Item("titanium_ingot");

    // 同样的场景但不预充电：断电时发射必须被拒绝，且不扣货/不占链接。
    SpaceWorld World(MakeConfig());
    SpaceNodeSetup SiteSetup;
    SiteSetup.Kind = NodeKind::LaunchSite;
    SiteSetup.PowerCapacity = 1000;
    SiteSetup.AddItem(Item("rocket_fuel"), 2).AddItem(Titanium, 5);
    const SpaceNodeId Site = AddNode(World, SiteSetup);

    SpaceNodeSetup CoreSetup;
    CoreSetup.Kind = NodeKind::OrbitCore;
    const SpaceNodeId Core = AddNode(World, CoreSetup);
    AddLink(World, Site, Core, 5, 2);

    const SpaceCommandResult NoPower = Apply(
        World, SpaceCommand::Launch(Site, Core, Titanium, 5));
    CHECK(!NoPower.bOk);
    CHECK_EQ(static_cast<int>(CountItem(World, Site, Titanium)), 5);
    CHECK_EQ(static_cast<int>(CountItem(World, Site, Item("rocket_fuel"))), 2);
    CHECK(!World.FindLink(Site, Core)->bInFlight);

    // 刚好补足 1 次发射电费（20）即可发射；发射后电力归零。
    AddPower(World, Site, 20);
    const SpaceCommandResult Powered = Apply(
        World, SpaceCommand::Launch(Site, Core, Titanium, 5));
    CHECK(Powered.bOk);
    CHECK_EQ(static_cast<int>(PowerOf(World, Site)), 0);
}

TEST("space.storage_capacity")
{
    const std::uint16_t Titanium = Item("titanium_ingot");

    // 目标已有 199/200；再送 5 件时航班到达但放不下，应保持 in-flight 而不是溢出/丢货。
    FLaunchScene Scene(2, 5, 5, 199);
    const SpaceCommandResult Result = Apply(
        Scene.World, SpaceCommand::Launch(Scene.Site, Scene.Core, Titanium, 5));
    CHECK(Result.bOk);

    for (int Index = 0; Index < 8; ++Index)
    {
        Scene.World.Tick();
    }

    CHECK_EQ(static_cast<int>(CountItem(Scene.World, Scene.Core, Titanium)), 199);
    const SpaceLink* Link = Scene.World.FindLink(Scene.Site, Scene.Core);
    REQUIRE(Link != nullptr);
    CHECK(Link->bInFlight);
    CHECK_EQ(Link->Progress, Link->TravelTicks);
}

// ---------------------------------------------------------------------------
// 太阳能 / 断电
// ---------------------------------------------------------------------------

TEST("space.solar_orbit")
{
    SpaceWorld World;
    std::array<SpaceNodeId, 4> Ids{};

    // 同一 tick 创建 4 个轨道（0..3），保证都只经过 1 次发电。
    for (std::uint16_t Orbit = 0; Orbit < 4; ++Orbit)
    {
        SpaceNodeSetup Setup;
        Setup.Kind = NodeKind::SolarSatellite;
        Setup.Orbit = Orbit;
        Setup.SolarPanels = 2;
        Setup.PowerCapacity = 100000;
        World.Enqueue(SpaceCommand::AddNode(Setup));
    }
    World.Tick();
    REQUIRE(World.Nodes().size() == 4u);
    for (std::uint16_t Orbit = 0; Orbit < 4; ++Orbit)
    {
        Ids[Orbit] = static_cast<SpaceNodeId>(Orbit);
    }

    constexpr std::array<int, 4> ExpectedOneTick{8, 14, 20, 26};
    for (std::size_t Orbit = 0; Orbit < ExpectedOneTick.size(); ++Orbit)
    {
        CHECK_EQ(static_cast<int>(PowerOf(World, Ids[Orbit])), ExpectedOneTick[Orbit]);
    }

    for (int Index = 0; Index < 9; ++Index)
    {
        World.Tick();
    }
    for (std::size_t Orbit = 0; Orbit < ExpectedOneTick.size(); ++Orbit)
    {
        CHECK_EQ(static_cast<int>(PowerOf(World, Ids[Orbit])), ExpectedOneTick[Orbit] * 10);
    }
    CHECK(PowerOf(World, Ids[3]) > PowerOf(World, Ids[2]));
    CHECK(PowerOf(World, Ids[2]) > PowerOf(World, Ids[1]));
    CHECK(PowerOf(World, Ids[1]) > PowerOf(World, Ids[0]));
}

TEST("space.megastructure_power_pause")
{
    SpaceWorld World(MakeConfig());
    const std::uint16_t Frame = Item("megastructure_frame");

    SpaceNodeSetup Setup;
    Setup.Kind = NodeKind::RestartArray;
    Setup.PowerCapacity = 1000;
    Setup.ProgressTarget = 100;
    Setup.FeedItem = Frame;
    Setup.AddItem(Frame, 50);
    const SpaceNodeId Node = AddNode(World, Setup);

    // AddNode 的 tick 没有电：不推进。
    CHECK_EQ(static_cast<int>(ProgressOf(World, Node)), 0);

    AddPower(World, Node, 12);
    CHECK_EQ(static_cast<int>(ProgressOf(World, Node)), 1);
    CHECK_EQ(static_cast<int>(PowerOf(World, Node)), 7);

    World.Tick();
    CHECK_EQ(static_cast<int>(ProgressOf(World, Node)), 2);
    CHECK_EQ(static_cast<int>(PowerOf(World, Node)), 2);

    // 电不够：暂停，不倒退。
    for (int Index = 0; Index < 3; ++Index)
    {
        World.Tick();
    }
    CHECK_EQ(static_cast<int>(ProgressOf(World, Node)), 2);
    CHECK_EQ(static_cast<int>(PowerOf(World, Node)), 2);

    AddPower(World, Node, 100);
    CHECK_EQ(static_cast<int>(ProgressOf(World, Node)), 3);
    for (int Index = 0; Index < 4; ++Index)
    {
        World.Tick();
    }
    CHECK_EQ(static_cast<int>(ProgressOf(World, Node)), 7);
    CHECK_EQ(static_cast<int>(PowerOf(World, Node)), 77);
    CHECK_EQ(static_cast<int>(CountItem(World, Node, Frame)), 43);
    CHECK(!World.FindNode(Node)->bCompleted);
}

TEST("space.megastructure_feed_pause")
{
    SpaceWorld World(MakeConfig());
    const std::uint16_t Frame = Item("megastructure_frame");

    SpaceNodeSetup Setup;
    Setup.Kind = NodeKind::RestartArray;
    Setup.PowerCapacity = 1000;
    Setup.ProgressTarget = 100;
    Setup.FeedItem = Frame;
    Setup.AddItem(Frame, 3);
    const SpaceNodeId Node = AddNode(World, Setup);

    AddPower(World, Node, 1000);
    CHECK_EQ(static_cast<int>(ProgressOf(World, Node)), 1);
    CHECK_EQ(static_cast<int>(CountItem(World, Node, Frame)), 2);

    // 3 件料只够 3 个 tick；之后断料暂停。
    for (int Index = 0; Index < 5; ++Index)
    {
        World.Tick();
    }
    CHECK_EQ(static_cast<int>(ProgressOf(World, Node)), 3);
    CHECK_EQ(static_cast<int>(CountItem(World, Node, Frame)), 0);
    CHECK_EQ(static_cast<int>(PowerOf(World, Node)), 985);

    for (int Index = 0; Index < 5; ++Index)
    {
        World.Tick();
    }
    CHECK_EQ(static_cast<int>(ProgressOf(World, Node)), 3);
    CHECK(!World.FindNode(Node)->bCompleted);
}

// ---------------------------------------------------------------------------
// 确定性 / 快照 / 时间
// ---------------------------------------------------------------------------

namespace
{

std::uint64_t RunDeterministicScenario(bool bUseAdvance, bool bDifferentSecondLaunch)
{
    SpaceWorld World(MakeConfig());
    const std::uint16_t Titanium = Item("titanium_ingot");
    const std::uint16_t Frame = Item("megastructure_frame");

    SpaceNodeSetup SiteSetup;
    SiteSetup.Kind = NodeKind::LaunchSite;
    SiteSetup.PowerCapacity = 1000;
    SiteSetup.AddItem(Item("rocket_fuel"), 20).AddItem(Titanium, 100);
    const SpaceNodeId Site = AddNode(World, SiteSetup);
    AddPower(World, Site, 1000);

    SpaceNodeSetup CoreSetup;
    CoreSetup.Kind = NodeKind::OrbitCore;
    const SpaceNodeId Core = AddNode(World, CoreSetup);
    AddLink(World, Site, Core, 10, 4);

    SpaceNodeSetup PortSetup;
    PortSetup.Kind = NodeKind::DronePort;
    PortSetup.PowerCapacity = 1000;
    PortSetup.AddItem(Titanium, 100);
    const SpaceNodeId Port = AddNode(World, PortSetup);
    AddPower(World, Port, 1000);
    AddLink(World, Port, Core, 5, 6);

    SpaceNodeSetup MegaSetup;
    MegaSetup.Kind = NodeKind::RestartArray;
    MegaSetup.PowerCapacity = 1000;
    MegaSetup.ProgressTarget = 50;
    MegaSetup.FeedItem = Frame;
    MegaSetup.AddItem(Frame, 50);
    const SpaceNodeId Mega = AddNode(World, MegaSetup);
    AddPower(World, Mega, 1000);

    for (int Tick = 0; Tick < 100; ++Tick)
    {
        if (Tick == 2)
        {
            World.Enqueue(SpaceCommand::Launch(Site, Core, Titanium, 5));
        }
        if (Tick == 12)
        {
            World.Enqueue(SpaceCommand::Launch(Site, Core, Titanium,
                                               bDifferentSecondLaunch ? 4 : 3));
        }
        if (Tick == 20)
        {
            World.Enqueue(SpaceCommand::SendDrone(Port, Core, Titanium, 3));
        }
        if (Tick == 45)
        {
            World.Enqueue(SpaceCommand::SendDrone(Port, Core, Titanium, 2));
        }
        if (Tick == 60)
        {
            World.Enqueue(SpaceCommand::AddPower(Mega, 500));
        }
        if (bUseAdvance)
        {
            World.AdvanceMilliseconds(100);
        }
        else
        {
            World.Tick();
        }
    }
    return World.Checksum();
}

} // namespace

TEST("space.deterministic_replay")
{
    const std::uint64_t Baseline = RunDeterministicScenario(false, false);
    const std::uint64_t Replay = RunDeterministicScenario(false, false);
    const std::uint64_t Advanced = RunDeterministicScenario(true, false);
    const std::uint64_t Different = RunDeterministicScenario(false, true);

    CHECK_EQ(Baseline, Replay);
    CHECK_EQ(Baseline, Advanced);
    CHECK(Baseline != Different);

    // 快照里的 checksum 必须等于实时计算值。
    SpaceWorld World(MakeConfig());
    const std::uint16_t Titanium = Item("titanium_ingot");
    SpaceNodeSetup Setup;
    Setup.Kind = NodeKind::OrbitCore;
    Setup.AddItem(Titanium, 7);
    const SpaceNodeId Node = AddNode(World, Setup);
    const SpaceSnapshot Snapshot = World.Snapshot();
    CHECK_EQ(Snapshot.SpaceApiVersion, SpaceApiVersion);
    CHECK_EQ(Snapshot.Tick, World.TickCount());
    CHECK_EQ(Snapshot.Nodes.size(), 1u);
    CHECK_EQ(Snapshot.Checksum, World.Checksum());
    CHECK_EQ(static_cast<int>(CountItem(World, Node, Titanium)), 7);

    const std::uint64_t Before = World.Checksum();
    AddPower(World, Node, 10);
    CHECK(World.Checksum() != Before);
}

TEST("space.command_validation")
{
    SpaceWorld Empty(MakeConfig());
    for (int Index = 0; Index < 3; ++Index)
    {
        Empty.Tick();
    }
    CHECK(Empty.Nodes().empty());
    CHECK(Empty.Links().empty());
    CHECK_EQ(Empty.Stats().CommandsRejected, static_cast<std::uint64_t>(0));
    CHECK(Empty.Checksum() != 0u);

    // 空节点/坏 Id。
    CHECK(!Apply(Empty, SpaceCommand::AddPower(InvalidSpaceNodeId, 10)).bOk);
    CHECK(!Apply(Empty, SpaceCommand::AddPower(0, -1)).bOk);
    CHECK(!Apply(Empty, SpaceCommand::AddLink(0, 1, 10, 5)).bOk);

    // 坏节点参数。
    SpaceNodeSetup Bad;
    Bad.Kind = static_cast<NodeKind>(200);
    CHECK(!Apply(Empty, SpaceCommand::AddNode(Bad)).bOk);

    Bad = SpaceNodeSetup{};
    Bad.Orbit = 4;
    CHECK(!Apply(Empty, SpaceCommand::AddNode(Bad)).bOk);

    Bad = SpaceNodeSetup{};
    Bad.Kind = NodeKind::SolarSatellite;
    Bad.SolarPanels = 65;
    CHECK(!Apply(Empty, SpaceCommand::AddNode(Bad)).bOk);

    Bad = SpaceNodeSetup{};
    Bad.AddItem(Item("titanium_ingot"), 1).AddItem(Item("titanium_ingot"), 2);
    CHECK(!Apply(Empty, SpaceCommand::AddNode(Bad)).bOk);

    // 合法场景上的错命令。
    FLaunchScene Scene(3, 5, 10);
    CHECK(!Apply(Scene.World,
                 SpaceCommand::Launch(Scene.Core, Scene.Site, Item("titanium_ingot"), 1))
               .bOk);
    CHECK(!Apply(Scene.World,
                 SpaceCommand::SendDrone(Scene.Site, Scene.Core, Item("titanium_ingot"), 1))
               .bOk);
    CHECK(!Apply(Scene.World,
                 SpaceCommand::Launch(Scene.Site, Scene.Core, Item("titanium_ingot"), 0))
               .bOk);
    CHECK(!Apply(Scene.World,
                 SpaceCommand::Launch(Scene.Site, Scene.Core, Data::InvalidId, 1))
               .bOk);

    SpaceCommand BadType;
    BadType.Type = static_cast<SpaceCommandType>(99);
    CHECK(!Apply(Scene.World, BadType).bOk);

    // 节点上限。
    SpaceWorld Full(MakeConfig());
    for (std::uint16_t Index = 0; Index < MaxSpaceNodes; ++Index)
    {
        SpaceNodeSetup NodeSetup;
        NodeSetup.Kind = NodeKind::OrbitCore;
        Full.Enqueue(SpaceCommand::AddNode(NodeSetup));
    }
    Full.Tick();
    CHECK_EQ(Full.Nodes().size(), static_cast<std::size_t>(MaxSpaceNodes));
    SpaceNodeSetup OneMore;
    OneMore.Kind = NodeKind::OrbitCore;
    CHECK(!Apply(Full, SpaceCommand::AddNode(OneMore)).bOk);
}

TEST("space.advance_timing")
{
    SpaceWorld World;
    CHECK_EQ(World.AdvanceMilliseconds(0), 0);
    CHECK_EQ(World.AdvanceMilliseconds(250), 2);
    CHECK_EQ(World.TickCount(), static_cast<std::uint64_t>(2));
    CHECK_EQ(World.PendingStepMicroseconds(), static_cast<std::int64_t>(50000));

    CHECK_EQ(World.AdvanceMilliseconds(50), 1);
    CHECK_EQ(World.PendingStepMicroseconds(), static_cast<std::int64_t>(0));

    CHECK_EQ(World.AdvanceMicroseconds(99999), 0);
    CHECK_EQ(World.PendingStepMicroseconds(), static_cast<std::int64_t>(99999));
    CHECK_EQ(World.AdvanceMicroseconds(1), 1);
    CHECK_EQ(World.TickCount(), static_cast<std::uint64_t>(4));

    // 一帧最多补 3 步，超出积压被丢到不足一步。
    CHECK_EQ(World.AdvanceMilliseconds(1000), 3);
    CHECK(World.PendingStepMicroseconds() < StepMicroseconds);
}

// ---------------------------------------------------------------------------
// 基准：100 节点 / 100 链接
// ---------------------------------------------------------------------------

BENCH("space")
{
    const auto Start = std::chrono::steady_clock::now();
    const std::uint16_t Titanium = Item("titanium_ingot");

    SpaceWorld World(MakeConfig());
    constexpr int NodeCount = 100;
    constexpr int LinkCount = 100;
    constexpr int TickCount = 600;

    for (int Index = 0; Index < NodeCount; ++Index)
    {
        SpaceNodeSetup Setup;
        Setup.Orbit = static_cast<std::uint16_t>(Index % 4);
        switch (Index % 4)
        {
        case 0:
            Setup.Kind = NodeKind::SolarSatellite;
            Setup.SolarPanels = 2;
            Setup.PowerCapacity = 100000;
            break;
        case 1:
            Setup.Kind = NodeKind::DronePort;
            Setup.PowerCapacity = 100000;
            Setup.AddItem(Titanium, 200);
            break;
        case 2:
            Setup.Kind = NodeKind::OrbitCore;
            break;
        default:
            Setup.Kind = NodeKind::Asteroid;
            Setup.PowerCapacity = 100000;
            Setup.AddItem(Titanium, 200);
            break;
        }
        World.Enqueue(SpaceCommand::AddNode(Setup));
    }
    World.Tick();
    REQUIRE(World.Nodes().size() == static_cast<std::size_t>(NodeCount));

    for (int Index = 0; Index < LinkCount; ++Index)
    {
        World.Enqueue(SpaceCommand::AddLink(
            static_cast<SpaceNodeId>(Index),
            static_cast<SpaceNodeId>((Index + 1) % NodeCount), 10, 5));
    }
    World.Tick();
    REQUIRE(World.Links().size() == static_cast<std::size_t>(LinkCount));

    for (int Index = 0; Index < NodeCount; ++Index)
    {
        World.Enqueue(SpaceCommand::AddPower(static_cast<SpaceNodeId>(Index), 100000));
    }
    World.Tick();

    for (int TickIndex = 0; TickIndex < TickCount; ++TickIndex)
    {
        for (int Index = 1; Index < NodeCount; Index += 4)
        {
            World.Enqueue(SpaceCommand::SendDrone(
                static_cast<SpaceNodeId>(Index),
                static_cast<SpaceNodeId>((Index + 1) % NodeCount), Titanium, 1));
        }
        World.Tick();
    }

    const auto End = std::chrono::steady_clock::now();
    const double Milliseconds = std::chrono::duration<double, std::milli>(End - Start).count();
    const std::uint64_t Checksum = World.Checksum();
    std::printf(
        "[space] bench: %d nodes / %d links, %d ticks in %.3f ms (%.3f us/tick), "
        "checksum %016llx\n",
        NodeCount, LinkCount, TickCount, Milliseconds,
        Milliseconds * 1000.0 / static_cast<double>(TickCount),
        static_cast<unsigned long long>(Checksum));
    CHECK(Checksum != 0u);
    CHECK_EQ(World.Nodes().size(), static_cast<std::size_t>(NodeCount));
    CHECK_EQ(World.Links().size(), static_cast<std::size_t>(LinkCount));
}
