// world - 太空 Phase 2 预写：演示场景 + 小行星采矿实现（S23）。
#include "FactoryGame/Core/Space/SpaceScenario.h"

#include <cstddef>

namespace World::Space
{
namespace
{

/// 演示场景的固定布局（轨道网格坐标，不是米）。HUD 的 2D 图直接按这些坐标摆点。
struct FSceneLayout
{
    std::int32_t LaunchX = -6;
    std::int32_t LaunchY = 0;
    std::int32_t CoreX = 0;
    std::int32_t CoreY = 0;
    std::int32_t SolarX = 3;
    std::int32_t SolarY = -3;
    std::int32_t DroneX = 3;
    std::int32_t DroneY = 3;
    std::int32_t AsteroidX = 6;
    std::int32_t AsteroidY = 0;
    std::int32_t MegaX = -3;
    std::int32_t MegaY = 3;
};

SpaceNodeSetup MakeNodeSetup(NodeKind Kind, std::int32_t X, std::int32_t Y,
                             std::int32_t PowerCapacity)
{
    SpaceNodeSetup Setup;
    Setup.Kind = Kind;
    Setup.X = X;
    Setup.Y = Y;
    Setup.PowerCapacity = PowerCapacity;
    return Setup;
}

} // namespace

bool BuildSpaceDemoScene(SpaceWorld& World, const SpaceSceneConfig& Config,
                         SpaceDemoScene& OutScene, const char** OutError)
{
    const auto Fail = [OutError](const char* Error) -> bool
    {
        if (OutError != nullptr)
        {
            *OutError = Error;
        }
        return false;
    };

    OutScene = SpaceDemoScene{};
    World.Reset(World.Config());

    const FSceneLayout Layout;
    const std::int32_t PowerCapacity = Config.NodePowerCapacity;
    const std::uint16_t FuelItem = World.Config().RocketFuelItem;

    // --- tick 1：6 个节点 ---------------------------------------------------
    SpaceNodeSetup LaunchSite =
        MakeNodeSetup(NodeKind::LaunchSite, Layout.LaunchX, Layout.LaunchY, PowerCapacity);
    if (FuelItem != InvalidSpaceItemId && Config.InitialFuel > 0)
    {
        LaunchSite.AddItem(FuelItem, static_cast<std::uint16_t>(Config.InitialFuel));
    }
    World.Enqueue(SpaceCommand::AddNode(LaunchSite));

    World.Enqueue(SpaceCommand::AddNode(
        MakeNodeSetup(NodeKind::OrbitCore, Layout.CoreX, Layout.CoreY, PowerCapacity)));

    SpaceNodeSetup Solar =
        MakeNodeSetup(NodeKind::SolarSatellite, Layout.SolarX, Layout.SolarY,
                      Config.SolarPowerCapacity);
    Solar.SolarPanels = Config.SolarPanels;
    Solar.Orbit = Config.SolarOrbit;
    World.Enqueue(SpaceCommand::AddNode(Solar));

    World.Enqueue(SpaceCommand::AddNode(
        MakeNodeSetup(NodeKind::DronePort, Layout.DroneX, Layout.DroneY, PowerCapacity)));

    World.Enqueue(SpaceCommand::AddNode(
        MakeNodeSetup(NodeKind::Asteroid, Layout.AsteroidX, Layout.AsteroidY, PowerCapacity)));

    SpaceNodeSetup Mega =
        MakeNodeSetup(NodeKind::RestartArray, Layout.MegaX, Layout.MegaY, PowerCapacity);
    if (Config.FrameItem != InvalidSpaceItemId)
    {
        Mega.FeedItem = Config.FrameItem;
        Mega.ProgressTarget = MegastructureProgressTargetDefault;
        if (Config.InitialFrames > 0)
        {
            Mega.AddItem(Config.FrameItem,
                         static_cast<std::uint16_t>(Config.InitialFrames));
        }
    }
    World.Enqueue(SpaceCommand::AddNode(Mega));

    World.Tick();
    if (World.Nodes().size() != 6u)
    {
        return Fail("demo scene node creation failed");
    }

    OutScene.LaunchSite = 0;
    OutScene.OrbitCore = 1;
    OutScene.Solar = 2;
    OutScene.DronePort = 3;
    OutScene.Asteroid = 4;
    OutScene.Megastructure = 5;
    if (World.FindNode(OutScene.LaunchSite)->Kind != NodeKind::LaunchSite ||
        World.FindNode(OutScene.OrbitCore)->Kind != NodeKind::OrbitCore ||
        World.FindNode(OutScene.Solar)->Kind != NodeKind::SolarSatellite ||
        World.FindNode(OutScene.DronePort)->Kind != NodeKind::DronePort ||
        World.FindNode(OutScene.Asteroid)->Kind != NodeKind::Asteroid ||
        World.FindNode(OutScene.Megastructure)->Kind != NodeKind::RestartArray)
    {
        return Fail("demo scene node order is not the documented one");
    }

    // --- tick 2：3 条链接 ---------------------------------------------------
    World.Enqueue(SpaceCommand::AddLink(OutScene.LaunchSite, OutScene.OrbitCore,
                                        Config.LaunchCapacity, Config.LaunchTravelTicks));
    World.Enqueue(SpaceCommand::AddLink(OutScene.DronePort, OutScene.OrbitCore,
                                        Config.DroneCapacity, Config.DroneTravelTicks));
    World.Enqueue(SpaceCommand::AddLink(OutScene.Asteroid, OutScene.OrbitCore, 50, 20));
    World.Tick();
    if (World.Links().size() != 3u)
    {
        return Fail("demo scene link creation failed");
    }

    // --- tick 3：电力 -------------------------------------------------------
    // 发射台/无人机港/小行星都要电；太阳能卫星自己蓄电（Phase 1 电力不跨节点）。
    World.Enqueue(SpaceCommand::AddPower(OutScene.LaunchSite, PowerCapacity));
    World.Enqueue(SpaceCommand::AddPower(OutScene.DronePort, PowerCapacity));
    World.Enqueue(SpaceCommand::AddPower(OutScene.Asteroid, PowerCapacity));
    World.Enqueue(SpaceCommand::AddPower(OutScene.Megastructure, PowerCapacity));
    World.Enqueue(SpaceCommand::AddPower(OutScene.OrbitCore, PowerCapacity));
    World.Tick();

    OutScene.bValid = true;
    return true;
}

AsteroidMiningReport MineAsteroid(SpaceWorld& World, SpaceNodeId Asteroid,
                                  const AsteroidMiningConfig& Config)
{
    AsteroidMiningReport Report;
    Report.Node = Asteroid;
    Report.ChecksumBefore = World.Checksum();

    const SpaceNode* Node = World.FindNode(Asteroid);
    if (Node == nullptr || Node->Kind != NodeKind::Asteroid)
    {
        Report.Error = "asteroid node does not exist";
        return Report;
    }
    if (Config.PrimaryItem == InvalidSpaceItemId || Config.PowerPerTick <= 0 ||
        Config.PrimaryPerTick <= 0 || Config.MaxTicks < 0)
    {
        Report.Error = "invalid mining config";
        return Report;
    }

    for (std::int32_t Tick = 0; Tick < Config.MaxTicks; ++Tick)
    {
        const SpaceNode* Current = World.FindNode(Asteroid);
        if (Current == nullptr || Current->Kind != NodeKind::Asteroid)
        {
            Report.Error = "asteroid node disappeared";
            Report.StopReason = "invalid_node";
            break;
        }
        if (Current->PowerStored < Config.PowerPerTick)
        {
            Report.StopReason = "no_power";
            break;
        }
        // 满仓就停机，不白扣电（CanAccept 与 SpaceWorld::AddItem 的容量规则一致）。
        if (!Current->CanAccept(Config.PrimaryItem, Config.PrimaryPerTick))
        {
            Report.StopReason = "storage_full";
            break;
        }

        (void)World.ConsumeNodePower(Asteroid, Config.PowerPerTick);
        Report.PowerConsumed += Config.PowerPerTick;
        Report.PrimaryProduced +=
            World.DepositToNode(Asteroid, Config.PrimaryItem, Config.PrimaryPerTick);

        if (Config.SecondaryItem != InvalidSpaceItemId && Config.SecondaryEveryTicks > 0 &&
            (Tick + 1) % Config.SecondaryEveryTicks == 0)
        {
            Report.SecondaryProduced +=
                World.DepositToNode(Asteroid, Config.SecondaryItem, 1);
        }

        ++Report.Ticks;
        World.Tick(); // 每天 tick = 100 ms：航班/太阳能/巨构照常推进。
    }

    const SpaceNode* Final = World.FindNode(Asteroid);
    if (Final != nullptr)
    {
        Report.PowerRemaining = Final->PowerStored;
        Report.PrimaryStored = Final->CountItem(Config.PrimaryItem);
        Report.SecondaryStored =
            Config.SecondaryItem == InvalidSpaceItemId
                ? 0
                : Final->CountItem(Config.SecondaryItem);
    }
    Report.ChecksumAfter = World.Checksum();
    Report.bOk = Report.Error[0] == '\0';
    return Report;
}

} // namespace World::Space
