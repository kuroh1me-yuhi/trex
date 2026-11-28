// world - S23 太空 Phase 2 预写单元测试。
//
// 覆盖（任务书要求的 8 项 + 扩展）：
//   1. 地面扫描点确定性 + 发射台建造项复用；
//   2. 装货：地面库存 → 发射台节点（地面扣、节点加）；
//   3. 发射：地面 -100 → 在轨 +100（含燃料/电力/链接占用）；
//   4. 在轨卸货：目标满时等待、腾出空间后只卸一次（不复制/不丢货）；
//   5. 确定性：同场景同命令序列两次 checksum 一致；
//   6. 存档 v4 Space 块：写读往返、航班进度中途存档、v3→v4 迁移占位；
//   7. 资源守恒：地面 + 节点 + 在飞货物 = 常数；
//   8. 航班进度：发射 tick 走第 1 格、精确到货、存档后继续推进一致；
//   9. 节点供电：无电不能发射、补电后能发射；
//  10. 小行星采矿：扣电产出、断电/满仓停机、确定性；
//  11. 轨道 HUD 模型：节点/链路/航班/电力/状态。
//
// 本文件跑在 MinGW + CTest 下；太空层不 include UE/SimWorld，但这里为了存档往返会用到
// FactorySave 与 S1 生成头（都在同一个 core 静态库里）。
#include "TestMain.h"

#include "FactoryGame/Core/Space/SpaceCargoLink.h"
#include "FactoryGame/Core/Space/SpaceHudModel.h"
#include "FactoryGame/Core/Space/SpaceSave.h"
#include "FactoryGame/Core/Space/SpaceScan.h"
#include "FactoryGame/Core/Space/SpaceScenario.h"
#include "FactorySave/Core/Migration.h"
#include "FactorySave/Core/SaveReader.h"
#include "FactorySave/Core/SaveWriter.h"
#include "FactorySim/Core/Generated/DataTables.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace World;
namespace Space = World::Space;
namespace Save = World::Save;

namespace
{

std::uint16_t Item(const char* Key)
{
    const std::uint16_t Id = Data::FindItemId(Key);
    REQUIRE(Id != Data::InvalidId);
    return Id;
}

Space::SpaceWorldConfig MakeSpaceConfig()
{
    Space::SpaceWorldConfig Config;
    Config.RocketFuelItem = Item("rocket_fuel");
    return Config;
}

Space::SpaceSceneConfig MakeSceneConfig()
{
    Space::SpaceSceneConfig Config;
    Config.FrameItem = Item("megastructure_frame");
    return Config;
}

/// 演示场景 + 地面装货链路（HUD/命令/测试共用同一份骨架）。
struct FS23Scene
{
    Space::SpaceWorld World;
    Space::SpaceCargoLink Cargo;
    Space::SpaceDemoScene Ids;

    FS23Scene() : World(MakeSpaceConfig())
    {
        const char* Error = "";
        REQUIRE(Space::BuildSpaceDemoScene(World, MakeSceneConfig(), Ids, &Error));
    }
};

std::int32_t NodeCountOf(const Space::SpaceWorld& World, Space::SpaceNodeId Node,
                         std::uint16_t ItemId)
{
    const Space::SpaceNode* Found = World.FindNode(Node);
    REQUIRE(Found != nullptr);
    return Found->CountItem(ItemId);
}

std::int32_t TotalItemsInNodes(const Space::SpaceWorld& World)
{
    std::int32_t Total = 0;
    for (const Space::SpaceNode& Node : World.Nodes())
    {
        for (std::uint8_t Index = 0; Index < Node.StorageCount; ++Index)
        {
            Total += Node.Storage[Index].Count;
        }
    }
    return Total;
}

std::int32_t InFlightItems(const Space::SpaceWorld& World)
{
    std::int32_t Total = 0;
    for (const Space::SpaceLink& Link : World.Links())
    {
        if (Link.bInFlight)
        {
            Total += Link.CargoCount;
        }
    }
    return Total;
}

/// 推进到下一个航班到达（最多 MaxTicks）。
void TickUntilArrived(Space::SpaceWorld& World, int MaxTicks)
{
    for (int Index = 0; Index < MaxTicks; ++Index)
    {
        const bool bInFlight = World.FindLink(0, 1) != nullptr && World.FindLink(0, 1)->bInFlight;
        if (!bInFlight)
        {
            return;
        }
        World.Tick();
    }
}

struct FTempDir
{
    std::filesystem::path Path;

    explicit FTempDir(const std::string& Name)
    {
        static int Counter = 0;
        Path = std::filesystem::current_path() / "save_test_tmp" / ("space23_" + Name + "_" +
                                                                   std::to_string(++Counter));
        std::error_code Error;
        std::filesystem::remove_all(Path, Error);
        std::filesystem::create_directories(Path, Error);
    }

    ~FTempDir()
    {
        std::error_code Error;
        std::filesystem::remove_all(Path, Error);
    }

    FTempDir(const FTempDir&) = delete;
    FTempDir& operator=(const FTempDir&) = delete;
};

/// 一个最小可写存档：真实 SimWorld 快照 + 太空块。
Save::SaveGame MakeSaveGame(const Space::SpaceWorld& World, std::uint32_t Marker)
{
    Sim::SimWorld Sim(4000u + Marker);
    Save::SaveGame Game;
    Game.World = Sim.BuildSnapshot();
    Game.World.Tick = Marker;
    Game.Meta.SaveName = "space23-" + std::to_string(Marker);
    Game.Meta.BuildName = "dev-S23-tests";
    Game.Meta.PlaytimeSeconds = Marker * 10u;
    Game.Meta.CreatedUnixSeconds = 1760000000ull + Marker;
    Game.Space = Space::BuildSpaceSave(World);
    return Game;
}

} // namespace

// ---------------------------------------------------------------------------
// 1. 扫描点 / 建造项
// ---------------------------------------------------------------------------

TEST("space23.scan_deterministic")
{
    const Space::SpaceScanResult First = Space::ScanGroundPoints(20261118u, 12, 12, 40, 12);
    const Space::SpaceScanResult Second = Space::ScanGroundPoints(20261118u, 12, 12, 40, 12);
    const Space::SpaceScanResult Other = Space::ScanGroundPoints(20261119u, 12, 12, 40, 12);

    CHECK_EQ(First.Points.size(), static_cast<std::size_t>(12));
    CHECK_EQ(First.Checksum(), Second.Checksum());
    CHECK(First.Checksum() != Other.Checksum());
    CHECK_EQ(First.Points.size(), Second.Points.size());
    for (std::size_t Index = 0; Index < First.Points.size(); ++Index)
    {
        CHECK_EQ(First.Points[Index].Id, static_cast<std::uint16_t>(Index));
        CHECK_EQ(First.Points[Index].X, Second.Points[Index].X);
        CHECK_EQ(First.Points[Index].Y, Second.Points[Index].Y);
        CHECK_EQ(First.Points[Index].Tier, Second.Points[Index].Tier);
        CHECK(First.Points[Index].bReachable);
        CHECK(First.Points[Index].DistanceTiles > 0);
        // 全部落在半径内。
        const std::int32_t DX = First.Points[Index].X - 12;
        const std::int32_t DY = First.Points[Index].Y - 12;
        CHECK(DX * DX + DY * DY <= 40 * 40);
    }
    // 最近的点必须是最先看到的（发射台候选）。
    CHECK_EQ(static_cast<std::uint8_t>(First.Points.front().Kind),
             static_cast<std::uint8_t>(Space::SpaceScanKind::LaunchSiteCandidate));

    // 半径 0 / MaxPoints 0 退化为空，不崩溃。
    CHECK(Space::ScanGroundPoints(1u, 0, 0, 0, 12).Points.empty());
    CHECK(Space::ScanGroundPoints(1u, 0, 0, 10, 0).Points.empty());

    // 发射台建造项复用 SP1 的 launch_pad（数据表里已存在，不改 schema）。
    const Space::SpaceBuildItem& Pad = Space::GetLaunchPadBuildItem();
    CHECK_EQ(std::string(Pad.ItemKey), std::string("launch_pad"));
    CHECK_EQ(std::string(Pad.MachineKey), std::string("launch_pad"));
    CHECK_EQ(Pad.FootprintW, 5);
    CHECK_EQ(Pad.FootprintH, 5);
    CHECK_EQ(Pad.PowerKw, 300);
    CHECK(Data::FindMachineId("launch_pad") != Data::InvalidId);
    CHECK(Data::FindItemId("launch_pad") != Data::InvalidId);
    CHECK(Space::FindSpaceBuildItem("launch_pad") == &Space::GetLaunchPadBuildItem());
    CHECK(Space::FindSpaceBuildItem("orbital_core") == nullptr);
}

// ---------------------------------------------------------------------------
// 2. 装货：地面 → 发射台
// ---------------------------------------------------------------------------

TEST("space23.cargo_load_deduct")
{
    FS23Scene Scene;
    const std::uint16_t IronOre = Item("magnetite_ore");
    REQUIRE(Scene.Cargo.RestockGround(IronOre, 250) == 250);
    CHECK_EQ(Scene.Cargo.GroundCount(IronOre), 250);

    const Space::SpaceCargoResult Load =
        Scene.Cargo.LoadIntoLaunchSite(Scene.World, Scene.Ids.LaunchSite, IronOre, 100);
    CHECK(Load.bOk);
    CHECK_EQ(static_cast<int>(Load.Loaded), 100);
    CHECK_EQ(Scene.Cargo.GroundCount(IronOre), 150);
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.LaunchSite, IronOre), 100);

    // 地面不够：拒绝，且零状态变化。
    const int Before = Scene.Cargo.GroundCount(IronOre);
    const Space::SpaceCargoResult Short =
        Scene.Cargo.LoadIntoLaunchSite(Scene.World, Scene.Ids.LaunchSite, IronOre, 200);
    CHECK(!Short.bOk);
    CHECK(Short.Error[0] != '\0');
    CHECK_EQ(Scene.Cargo.GroundCount(IronOre), Before);
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.LaunchSite, IronOre), 100);

    // 剩余 150 全装上：地面归零，节点 250（第一槽 200 + 第二槽 50）。
    const Space::SpaceCargoResult Rest =
        Scene.Cargo.LoadIntoLaunchSite(Scene.World, Scene.Ids.LaunchSite, IronOre, 150);
    CHECK(Rest.bOk);
    CHECK_EQ(static_cast<int>(Rest.Loaded), 150);
    CHECK_EQ(Scene.Cargo.GroundCount(IronOre), 0);
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.LaunchSite, IronOre), 250);
    CHECK_EQ(Scene.World.FindNode(Scene.Ids.LaunchSite)->StorageCount,
             static_cast<std::uint8_t>(3)); // 燃料 + 两个铁槽

    // 只能装进发射场。
    const Space::SpaceCargoResult WrongNode =
        Scene.Cargo.LoadIntoLaunchSite(Scene.World, Scene.Ids.OrbitCore, IronOre, 10);
    CHECK(!WrongNode.bOk);
    CHECK_EQ(Scene.Cargo.GroundCount(IronOre), 0);

    // 无效物品/数量。
    CHECK(!Scene.Cargo.LoadIntoLaunchSite(Scene.World, Scene.Ids.LaunchSite,
                                          Space::InvalidSpaceItemId, 1)
               .bOk);
    CHECK(!Scene.Cargo.LoadIntoLaunchSite(Scene.World, Scene.Ids.LaunchSite, IronOre, 0).bOk);
}

// ---------------------------------------------------------------------------
// 3/4. 发射到轨 + 在轨卸货
// ---------------------------------------------------------------------------

TEST("space23.launch_to_orbit")
{
    FS23Scene Scene;
    const std::uint16_t IronOre = Item("magnetite_ore");
    const std::uint16_t Fuel = Item("rocket_fuel");
    REQUIRE(Scene.Cargo.RestockGround(IronOre, 100) == 100);

    const int PowerBefore = Scene.World.FindNode(Scene.Ids.LaunchSite)->PowerStored;
    const int FuelBefore = NodeCountOf(Scene.World, Scene.Ids.LaunchSite, Fuel);

    const Space::SpaceCargoResult Launch =
        Scene.Cargo.LaunchFromGround(Scene.World, Scene.Ids.LaunchSite, Scene.Ids.OrbitCore,
                                     IronOre, 100);
    CHECK(Launch.bOk);
    CHECK_EQ(static_cast<int>(Launch.Loaded), 100);
    CHECK_EQ(static_cast<int>(Launch.Launched), 100);

    // 地面 -100、发射台清空、燃料 -1、电力 -20。
    CHECK_EQ(Scene.Cargo.GroundCount(IronOre), 0);
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.LaunchSite, IronOre), 0);
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.LaunchSite, Fuel), FuelBefore - 1);
    CHECK_EQ(Scene.World.FindNode(Scene.Ids.LaunchSite)->PowerStored,
             PowerBefore - Space::LaunchPowerCostDefault);
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.OrbitCore, IronOre), 0);

    // 航班：第 1 格已走（发射 tick），货物在链接上。
    const Space::SpaceLink* Link =
        Scene.World.FindLink(Scene.Ids.LaunchSite, Scene.Ids.OrbitCore);
    REQUIRE(Link != nullptr);
    CHECK(Link->bInFlight);
    CHECK_EQ(Link->CargoCount, static_cast<std::uint16_t>(100));
    CHECK_EQ(Link->Progress, static_cast<std::uint16_t>(1));

    // 在途：地面 0 + 节点 0 + 在飞 100。
    CHECK_EQ(Scene.Cargo.GroundCount(IronOre) + NodeCountOf(Scene.World, Scene.Ids.LaunchSite,
                                                           IronOre) +
                 static_cast<int>(Link->CargoCount),
             100);

    TickUntilArrived(Scene.World, 200);
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.OrbitCore, IronOre), 100);
    CHECK(!Scene.World.FindLink(Scene.Ids.LaunchSite, Scene.Ids.OrbitCore)->bInFlight);
    CHECK_EQ(Scene.World.Stats().Launches, static_cast<std::uint64_t>(1));
    CHECK_EQ(Scene.World.Stats().ItemsDelivered, static_cast<std::uint64_t>(100));
}

TEST("space23.orbit_unload_waits")
{
    FS23Scene Scene;
    const std::uint16_t IronOre = Item("magnetite_ore");
    // 先把轨道核心塞到 199/200，再发 10 件：到达后必须等待，不溢出。
    REQUIRE(Scene.World.DepositToNode(Scene.Ids.OrbitCore, IronOre, 199) == 199);
    REQUIRE(Scene.Cargo.RestockGround(IronOre, 10) == 10);

    const Space::SpaceCargoResult Launch =
        Scene.Cargo.LaunchFromGround(Scene.World, Scene.Ids.LaunchSite, Scene.Ids.OrbitCore,
                                     IronOre, 10);
    CHECK(Launch.bOk);

    for (int Index = 0; Index < 100; ++Index)
    {
        Scene.World.Tick();
    }
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.OrbitCore, IronOre), 199);
    const Space::SpaceLink* Link =
        Scene.World.FindLink(Scene.Ids.LaunchSite, Scene.Ids.OrbitCore);
    REQUIRE(Link != nullptr);
    CHECK(Link->bInFlight);
    CHECK_EQ(Link->Progress, Link->TravelTicks);

    // 腾出 10 格（199 → 189，能放下 10 件）：下一 tick 卸货一次并释放链接。
    CHECK_EQ(Scene.World.WithdrawFromNode(Scene.Ids.OrbitCore, IronOre, 10), 10);
    Scene.World.Tick();
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.OrbitCore, IronOre), 199);
    Link = Scene.World.FindLink(Scene.Ids.LaunchSite, Scene.Ids.OrbitCore);
    REQUIRE(Link != nullptr);
    CHECK(!Link->bInFlight);
    CHECK_EQ(Link->CargoCount, static_cast<std::uint16_t>(0));
}

// ---------------------------------------------------------------------------
// 5. 确定性
// ---------------------------------------------------------------------------

namespace
{

std::uint64_t RunScriptedScenario(bool bUseAdvance)
{
    FS23Scene Scene;
    const std::uint16_t IronOre = Item("magnetite_ore");
    Scene.Cargo.RestockGround(IronOre, 100);
    Scene.Cargo.LaunchFromGround(Scene.World, Scene.Ids.LaunchSite, Scene.Ids.OrbitCore, IronOre,
                                 100);
    for (int Index = 0; Index < 80; ++Index)
    {
        if (bUseAdvance)
        {
            Scene.World.AdvanceMilliseconds(100);
        }
        else
        {
            Scene.World.Tick();
        }
    }
    Space::AsteroidMiningConfig Mining;
    Mining.PrimaryItem = Item("titanium_ore");
    Mining.SecondaryItem = Item("monazite_ore");
    Mining.MaxTicks = 20;
    const Space::AsteroidMiningReport Report =
        Space::MineAsteroid(Scene.World, Scene.Ids.Asteroid, Mining);
    return Scene.World.Checksum() ^ Report.ChecksumAfter ^ Scene.Cargo.GroundChecksum();
}

} // namespace

TEST("space23.deterministic_replay")
{
    const std::uint64_t TickRun = RunScriptedScenario(false);
    const std::uint64_t TickRunAgain = RunScriptedScenario(false);
    const std::uint64_t AdvanceRun = RunScriptedScenario(true);
    CHECK_EQ(TickRun, TickRunAgain);
    CHECK_EQ(TickRun, AdvanceRun);
    CHECK(TickRun != 0u);

    // 同场景、不同发射数量必须得到不同状态。
    FS23Scene A;
    FS23Scene B;
    A.Cargo.RestockGround(Item("magnetite_ore"), 10);
    B.Cargo.RestockGround(Item("magnetite_ore"), 10);
    A.Cargo.LaunchFromGround(A.World, A.Ids.LaunchSite, A.Ids.OrbitCore, Item("magnetite_ore"), 5);
    B.Cargo.LaunchFromGround(B.World, B.Ids.LaunchSite, B.Ids.OrbitCore, Item("magnetite_ore"), 6);
    CHECK(A.World.Checksum() != B.World.Checksum());
}

// ---------------------------------------------------------------------------
// 6. 资源守恒
// ---------------------------------------------------------------------------

TEST("space23.resource_conservation")
{
    FS23Scene Scene;
    const std::uint16_t IronOre = Item("magnetite_ore");
    Scene.Cargo.RestockGround(IronOre, 100);

    // 铁的账：地面 + 发射台 + 在飞 + 轨道核心 = 100，任何时刻都不增不减。
    const auto IronTotal = [&Scene, IronOre]()
    {
        return Scene.Cargo.GroundCount(IronOre) +
               NodeCountOf(Scene.World, Scene.Ids.LaunchSite, IronOre) +
               NodeCountOf(Scene.World, Scene.Ids.OrbitCore, IronOre) +
               InFlightItems(Scene.World);
    };
    CHECK_EQ(IronTotal(), 100);

    // 全物品总量（含燃料/巨构件）：只允许减少（发射烧燃料、巨构吃构件），不能凭空增加。
    const int TotalBefore = Scene.Cargo.GroundCount(IronOre) + TotalItemsInNodes(Scene.World) +
                            InFlightItems(Scene.World);

    CHECK(Scene.Cargo
              .LaunchFromGround(Scene.World, Scene.Ids.LaunchSite, Scene.Ids.OrbitCore, IronOre,
                                100)
              .bOk);
    CHECK_EQ(Scene.Cargo.GroundCount(IronOre), 0);
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.LaunchSite, IronOre), 0);
    CHECK_EQ(InFlightItems(Scene.World), 100);
    CHECK_EQ(IronTotal(), 100);
    CHECK(Scene.Cargo.GroundCount(IronOre) + TotalItemsInNodes(Scene.World) +
              InFlightItems(Scene.World) <=
          TotalBefore);

    TickUntilArrived(Scene.World, 200);
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.OrbitCore, IronOre), 100);
    CHECK_EQ(Scene.Cargo.GroundCount(IronOre), 0);
    CHECK_EQ(InFlightItems(Scene.World), 0);
    CHECK_EQ(IronTotal(), 100);
    // 到货只是把「在飞货物」搬到节点：铁的总量不因到货变化。
    CHECK_EQ(Scene.Cargo.GroundCount(IronOre) + NodeCountOf(Scene.World, Scene.Ids.LaunchSite,
                                                           IronOre) +
                 NodeCountOf(Scene.World, Scene.Ids.OrbitCore, IronOre) + InFlightItems(Scene.World),
             100);
}

// ---------------------------------------------------------------------------
// 7. 存档 v4 Space 块
// ---------------------------------------------------------------------------

TEST("space23.save_v4_roundtrip")
{
    FTempDir Dir("roundtrip");
    const std::filesystem::path File = Dir.Path / "space23.aur1";

    FS23Scene Scene;
    const std::uint16_t IronOre = Item("magnetite_ore");
    Scene.Cargo.RestockGround(IronOre, 100);
    REQUIRE(Scene.Cargo
                .LaunchFromGround(Scene.World, Scene.Ids.LaunchSite, Scene.Ids.OrbitCore, IronOre,
                                  100)
                .bOk);
    for (int Index = 0; Index < 5; ++Index)
    {
        Scene.World.Tick();
    }
    const std::uint64_t ExpectedChecksum = Scene.World.Checksum();
    const Save::SpaceSave ExpectedSpace = Space::BuildSpaceSave(Scene.World);
    REQUIRE(!ExpectedSpace.Nodes.empty());
    REQUIRE(!ExpectedSpace.Links.empty());

    Save::SaveGame Game = MakeSaveGame(Scene.World, 7u);
    REQUIRE(Game.World.Tick == 7u);

    std::string Error;
    CHECK(Save::SaveWriter::Validate(Game, &Error));
    if (!Error.empty())
    {
        std::printf("    validate error: %s\n", Error.c_str());
    }
    const Save::SaveIoResult Write = Save::SaveWriter::WriteFile(File, Game);
    CHECK(Write.bOk);
    if (!Write.bOk)
    {
        std::printf("    write error: %s\n", Write.Error.c_str());
        return;
    }
    CHECK_EQ(Write.SpaceNodeRecords, static_cast<std::uint32_t>(ExpectedSpace.Nodes.size()));
    CHECK_EQ(Write.SpaceLinkRecords, static_cast<std::uint32_t>(ExpectedSpace.Links.size()));

    Save::SaveGame Loaded;
    Save::SaveLoadReport Report;
    CHECK(Save::SaveReader::LoadFile(File, Loaded, &Error, &Report));
    if (!Error.empty())
    {
        std::printf("    load error: %s\n", Error.c_str());
        return;
    }
    CHECK_EQ(Report.SourceSaveVersion, Save::CurrentSaveVersion);
    CHECK_EQ(Report.LoadedSaveVersion, Save::CurrentSaveVersion);
    CHECK(!Report.bMigrated);
    CHECK_EQ(Loaded.Space.ApiVersion, Space::SpaceApiVersion);
    CHECK_EQ(Loaded.Space.Tick, ExpectedSpace.Tick);
    CHECK_EQ(Loaded.Space.Checksum, ExpectedChecksum);
    CHECK_EQ(Loaded.Space.Nodes.size(), ExpectedSpace.Nodes.size());
    CHECK_EQ(Loaded.Space.Links.size(), ExpectedSpace.Links.size());
    CHECK_EQ(Loaded.Space.Stats.Launches, ExpectedSpace.Stats.Launches);

    // 还原到新的 SpaceWorld：校验和必须逐位一致，并且存档块逐字段一致。
    Space::SpaceWorld Restored(MakeSpaceConfig());
    const char* SpaceError = "";
    REQUIRE(Space::ApplySpaceSave(Restored, Loaded.Space, &SpaceError));
    CHECK_EQ(Restored.Checksum(), ExpectedChecksum);
    CHECK_EQ(Restored.TickCount(), Scene.World.TickCount());
    const Save::SpaceSave Rebuilt = Space::BuildSpaceSave(Restored);
    CHECK_EQ(Rebuilt.Checksum, ExpectedChecksum);
    CHECK_EQ(Rebuilt.Nodes.size(), ExpectedSpace.Nodes.size());
    for (std::size_t Index = 0; Index < Rebuilt.Nodes.size(); ++Index)
    {
        CHECK_EQ(Rebuilt.Nodes[Index].Id, ExpectedSpace.Nodes[Index].Id);
        CHECK_EQ(Rebuilt.Nodes[Index].Kind, ExpectedSpace.Nodes[Index].Kind);
        CHECK_EQ(Rebuilt.Nodes[Index].PowerStored, ExpectedSpace.Nodes[Index].PowerStored);
        CHECK_EQ(Rebuilt.Nodes[Index].StorageCount, ExpectedSpace.Nodes[Index].StorageCount);
        CHECK_EQ(Rebuilt.Nodes[Index].Progress, ExpectedSpace.Nodes[Index].Progress);
    }
    // 读档后继续 tick：两边必须同步（航班/太阳能/巨构都一致）。
    for (int Index = 0; Index < 60; ++Index)
    {
        Restored.Tick();
        Scene.World.Tick();
    }
    CHECK_EQ(Restored.Checksum(), Scene.World.Checksum());
    CHECK_EQ(NodeCountOf(Restored, Scene.Ids.OrbitCore, IronOre), 100);

    // 损坏的 Space 块必须被拒绝（API 版本不对）。
    Save::SpaceSave Bad = Loaded.Space;
    Bad.ApiVersion = 99;
    Space::SpaceWorld Untouched(MakeSpaceConfig());
    const std::uint64_t BeforeChecksum = Untouched.Checksum();
    CHECK(!Space::ApplySpaceSave(Untouched, Bad, &SpaceError));
    CHECK(SpaceError[0] != '\0');
    CHECK_EQ(Untouched.Checksum(), BeforeChecksum);
}

TEST("space23.flight_progress_saved_midflight")
{
    FTempDir Dir("midflight");
    const std::filesystem::path File = Dir.Path / "midflight.aur1";

    FS23Scene Scene;
    const std::uint16_t IronOre = Item("magnetite_ore");
    Scene.Cargo.RestockGround(IronOre, 40);
    REQUIRE(Scene.Cargo
                .LaunchFromGround(Scene.World, Scene.Ids.LaunchSite, Scene.Ids.OrbitCore, IronOre,
                                  40)
                .bOk);
    for (int Index = 0; Index < 17; ++Index)
    {
        Scene.World.Tick();
    }
    const Space::SpaceLink* Link =
        Scene.World.FindLink(Scene.Ids.LaunchSite, Scene.Ids.OrbitCore);
    REQUIRE(Link != nullptr);
    REQUIRE(Link->bInFlight);
    REQUIRE(Link->Progress > 1);
    REQUIRE(Link->Progress < Link->TravelTicks);

    const std::uint16_t SavedProgress = Link->Progress;
    const std::uint64_t SavedChecksum = Scene.World.Checksum();

    Save::SaveGame Game = MakeSaveGame(Scene.World, 3u);
    const Save::SaveIoResult Write = Save::SaveWriter::WriteFile(File, Game);
    REQUIRE(Write.bOk);
    Save::SaveGame Loaded;
    std::string Error;
    REQUIRE(Save::SaveReader::LoadFile(File, Loaded, &Error));

    Space::SpaceWorld Restored(MakeSpaceConfig());
    const char* SpaceError = "";
    REQUIRE(Space::ApplySpaceSave(Restored, Loaded.Space, &SpaceError));
    CHECK_EQ(Restored.Checksum(), SavedChecksum);
    const Space::SpaceLink* RestoredLink =
        Restored.FindLink(Scene.Ids.LaunchSite, Scene.Ids.OrbitCore);
    REQUIRE(RestoredLink != nullptr);
    CHECK(RestoredLink->bInFlight);
    CHECK_EQ(RestoredLink->Progress, SavedProgress);
    CHECK_EQ(RestoredLink->CargoItem, IronOre);
    CHECK_EQ(RestoredLink->CargoCount, static_cast<std::uint16_t>(40));

    // 继续推进：读档世界必须和原世界同步到货，不丢货。
    TickUntilArrived(Restored, 200);
    TickUntilArrived(Scene.World, 200);
    CHECK_EQ(NodeCountOf(Restored, Scene.Ids.OrbitCore, IronOre), 40);
    CHECK_EQ(Restored.Checksum(), Scene.World.Checksum());
}

TEST("space23.migration_v3_to_v4_placeholder")
{
    FTempDir Dir("migration");
    const std::filesystem::path File = Dir.Path / "legacy-v3.aur1";

    Sim::SimWorld Sim(9001u);
    Save::SaveGame Game;
    Game.World = Sim.BuildSnapshot();
    Game.World.Tick = 123u;
    Game.Meta.SaveName = "legacy-v3";
    Game.Meta.BuildName = "dev-S23-tests";
    Game.Space = Save::SpaceSave{}; // v3 没有太空块

    Save::SaveWriteOptions Options;
    Options.bWriteLegacyV3 = true;
    const Save::SaveIoResult Write = Save::SaveWriter::WriteFile(File, Game, Options);
    CHECK(Write.bOk);
    if (!Write.bOk)
    {
        std::printf("    legacy write error: %s\n", Write.Error.c_str());
        return;
    }

    Save::SaveFileInfo HeaderInfo;
    std::string Error;
    REQUIRE(Save::SaveReader::ReadHeader(File, HeaderInfo, &Error));
    CHECK_EQ(HeaderInfo.SourceSaveVersion, Save::SaveVersionV3);

    Save::SaveGame Loaded;
    Save::SaveLoadReport Report;
    CHECK(Save::SaveReader::LoadFile(File, Loaded, &Error, &Report));
    if (!Error.empty())
    {
        std::printf("    legacy load error: %s\n", Error.c_str());
        return;
    }
    CHECK(Report.bMigrated);
    CHECK_EQ(Report.SourceSaveVersion, Save::SaveVersionV3);
    CHECK_EQ(Report.LoadedSaveVersion, Save::CurrentSaveVersion);
    CHECK_EQ(Loaded.Info.SaveVersion, Save::CurrentSaveVersion);
    CHECK(Loaded.Space.Nodes.empty());
    CHECK(Loaded.Space.Links.empty());
    CHECK_EQ(Loaded.Space.ApiVersion, static_cast<std::uint32_t>(0));

    // 迁移占位：空太空块 → 清空目标世界，不报错。
    Space::SpaceWorld World(MakeSpaceConfig());
    const char* SpaceError = "";
    CHECK(Space::ApplySpaceSave(World, Loaded.Space, &SpaceError));
    CHECK(World.Nodes().empty());

    // 直接调用迁移函数也必须接受 v3 空太空层。
    Save::SaveGame Migrated;
    Migrated.Info.SaveVersion = Save::SaveVersionV3;
    CHECK(Save::Migration::Migrate(Migrated, Save::SaveVersionV3, Save::CurrentSaveVersion,
                                   &Error));
    CHECK_EQ(Migrated.Info.SaveVersion, Save::CurrentSaveVersion);
    CHECK(Migrated.Info.bMigrated);
    CHECK_EQ(std::string(Save::Migration::VersionDescription(Save::SaveVersionV3)),
             std::string("v3 S13.3-S21 (pipe network block, no space block)"));

    // 带太空内容的档不允许写成 v3。
    FS23Scene Scene;
    Save::SaveGame WithSpace = MakeSaveGame(Scene.World, 9u);
    Save::SaveWriteOptions LegacyOptions;
    LegacyOptions.bWriteLegacyV3 = true;
    const Save::SaveIoResult Bad = Save::SaveWriter::WriteFile(File, WithSpace, LegacyOptions);
    CHECK(!Bad.bOk);
}

// ---------------------------------------------------------------------------
// 8. 节点供电
// ---------------------------------------------------------------------------

TEST("space23.node_power")
{
    // 无电场景：发射必须被拒绝，且不扣货/不占链接。
    Space::SpaceWorld World(MakeSpaceConfig());
    const std::uint16_t Titanium = Item("titanium_ingot");
    Space::SpaceNodeSetup SiteSetup;
    SiteSetup.Kind = Space::NodeKind::LaunchSite;
    SiteSetup.PowerCapacity = 1000;
    SiteSetup.AddItem(Item("rocket_fuel"), 2).AddItem(Titanium, 5);
    World.Enqueue(Space::SpaceCommand::AddNode(SiteSetup));
    Space::SpaceNodeSetup CoreSetup;
    CoreSetup.Kind = Space::NodeKind::OrbitCore;
    World.Enqueue(Space::SpaceCommand::AddNode(CoreSetup));
    World.Enqueue(Space::SpaceCommand::AddLink(0, 1, 5, 3));
    World.Tick();
    REQUIRE(World.Nodes().size() == 2u);

    World.Enqueue(Space::SpaceCommand::Launch(0, 1, Titanium, 5));
    World.Tick();
    REQUIRE(World.LastCommandResults().size() == 1u);
    CHECK(!World.LastCommandResults().front().bOk);
    CHECK_EQ(NodeCountOf(World, 0, Titanium), 5);
    CHECK(!World.FindLink(0, 1)->bInFlight);

    // 补 20 电（正好一次发射）→ 发射成功，电力归零。
    World.Enqueue(Space::SpaceCommand::AddPower(0, 20));
    World.Tick();
    World.Enqueue(Space::SpaceCommand::Launch(0, 1, Titanium, 5));
    World.Tick();
    REQUIRE(World.LastCommandResults().size() == 1u);
    CHECK(World.LastCommandResults().front().bOk);
    CHECK_EQ(World.FindNode(0)->PowerStored, 0);

    // 太阳能卫星自己蓄电：轨道 3 / 6 块板 = 78 电/tick（与 HUD 的电力列一致）。
    Space::SpaceWorld Solar(MakeSpaceConfig());
    Space::SpaceNodeSetup SolarSetup;
    SolarSetup.Kind = Space::NodeKind::SolarSatellite;
    SolarSetup.Orbit = 3;
    SolarSetup.SolarPanels = 6;
    SolarSetup.PowerCapacity = 5000;
    Solar.Enqueue(Space::SpaceCommand::AddNode(SolarSetup));
    Solar.Tick();
    REQUIRE(Solar.Nodes().size() == 1u);
    CHECK_EQ(Solar.FindNode(0)->PowerStored, 78);
}

// ---------------------------------------------------------------------------
// 9. 小行星采矿
// ---------------------------------------------------------------------------

TEST("space23.asteroid_mining")
{
    FS23Scene Scene;
    Space::AsteroidMiningConfig Mining;
    Mining.PrimaryItem = Item("titanium_ore");
    Mining.SecondaryItem = Item("monazite_ore");
    Mining.PowerPerTick = 10;
    Mining.PrimaryPerTick = 4;
    Mining.SecondaryEveryTicks = 5;
    Mining.MaxTicks = 10;

    const Space::AsteroidMiningReport Report =
        Space::MineAsteroid(Scene.World, Scene.Ids.Asteroid, Mining);
    CHECK(Report.bOk);
    CHECK_EQ(Report.Ticks, 10);
    CHECK_EQ(Report.PrimaryProduced, 40);
    CHECK_EQ(Report.SecondaryProduced, 2);
    CHECK_EQ(Report.PowerConsumed, 100);
    CHECK_EQ(Report.PowerRemaining, 900);
    CHECK_EQ(Report.PrimaryStored, 40);
    CHECK_EQ(Report.SecondaryStored, 2);
    CHECK_EQ(Report.StopReason[0], '\0');
    CHECK_EQ(NodeCountOf(Scene.World, Scene.Ids.Asteroid, Item("titanium_ore")), 40);
    CHECK(Report.ChecksumBefore != Report.ChecksumAfter);

    // 确定性：同一场景同一参数两次结算 checksum 一致。
    FS23Scene Again;
    const Space::AsteroidMiningReport Second =
        Space::MineAsteroid(Again.World, Again.Ids.Asteroid, Mining);
    CHECK_EQ(Second.ChecksumAfter, Report.ChecksumAfter);
    CHECK_EQ(Again.World.Checksum(), Scene.World.Checksum());

    // 断电停机：电只够 100 tick，产出 100 件后停在 no_power。
    FS23Scene PowerLimited;
    Space::AsteroidMiningConfig PowerConfig;
    PowerConfig.PrimaryItem = Item("titanium_ore");
    PowerConfig.PowerPerTick = 10;
    PowerConfig.PrimaryPerTick = 1;
    PowerConfig.SecondaryEveryTicks = 0;
    PowerConfig.MaxTicks = 150;
    const Space::AsteroidMiningReport PowerReport =
        Space::MineAsteroid(PowerLimited.World, PowerLimited.Ids.Asteroid, PowerConfig);
    CHECK(PowerReport.bOk);
    CHECK_EQ(PowerReport.Ticks, 100);
    CHECK_EQ(PowerReport.PrimaryProduced, 100);
    CHECK_EQ(PowerReport.PowerRemaining, 0);
    CHECK_EQ(std::string(PowerReport.StopReason), std::string("no_power"));

    // 满仓停机：每次 4 件，200 件上限 → 50 tick 后 storage_full。
    FS23Scene StorageLimited;
    Space::AsteroidMiningConfig StorageConfig;
    StorageConfig.PrimaryItem = Item("titanium_ore");
    StorageConfig.PowerPerTick = 1;
    StorageConfig.PrimaryPerTick = 4;
    StorageConfig.SecondaryEveryTicks = 0;
    StorageConfig.MaxTicks = 200;
    const Space::AsteroidMiningReport StorageReport =
        Space::MineAsteroid(StorageLimited.World, StorageLimited.Ids.Asteroid, StorageConfig);
    CHECK(StorageReport.bOk);
    CHECK_EQ(StorageReport.Ticks, 50);
    CHECK_EQ(StorageReport.PrimaryStored, Space::MaxNodeStoragePerType);
    CHECK_EQ(std::string(StorageReport.StopReason), std::string("storage_full"));

    // 非小行星节点/坏配置直接拒绝。
    FS23Scene Invalid;
    CHECK(!Space::MineAsteroid(Invalid.World, Invalid.Ids.OrbitCore, Mining).bOk);
    Space::AsteroidMiningConfig BadConfig;
    BadConfig.PowerPerTick = 0;
    BadConfig.PrimaryItem = Item("titanium_ore");
    CHECK(!Space::MineAsteroid(Invalid.World, Invalid.Ids.Asteroid, BadConfig).bOk);
}

// ---------------------------------------------------------------------------
// 10. 轨道 HUD 模型
// ---------------------------------------------------------------------------

TEST("space23.hud_model")
{
    FS23Scene Scene;
    const std::uint16_t IronOre = Item("magnetite_ore");
    Scene.Cargo.RestockGround(IronOre, 100);
    REQUIRE(Scene.Cargo
                .LaunchFromGround(Scene.World, Scene.Ids.LaunchSite, Scene.Ids.OrbitCore, IronOre,
                                  100)
                .bOk);

    const Space::SpaceHudModel Model = Space::BuildSpaceHudModel(Scene.World);
    CHECK_EQ(Model.Nodes.size(), static_cast<std::size_t>(6));
    CHECK_EQ(Model.LinkCount, static_cast<std::uint32_t>(3));
    CHECK_EQ(Model.Flights.size(), static_cast<std::size_t>(1));
    CHECK_EQ(Model.Tick, Scene.World.TickCount());
    CHECK_EQ(Model.Checksum, Scene.World.Checksum());

    // 节点：名称/类型/电力/状态都要有。
    const Space::SpaceHudNode* Pad = nullptr;
    const Space::SpaceHudNode* Solar = nullptr;
    for (const Space::SpaceHudNode& Node : Model.Nodes)
    {
        if (Node.Kind == Space::NodeKind::LaunchSite)
        {
            Pad = &Node;
        }
        if (Node.Kind == Space::NodeKind::SolarSatellite)
        {
            Solar = &Node;
        }
    }
    REQUIRE(Pad != nullptr);
    REQUIRE(Solar != nullptr);
    CHECK_EQ(std::string(Pad->KindKey), std::string("launch_site"));
    CHECK_EQ(std::string(Pad->StatusKey), std::string("busy"));
    CHECK_EQ(Pad->PowerCapacity, 1000);
    CHECK_EQ(Pad->PowerStored, 980);
    CHECK_EQ(Pad->PowerPercent, 98);
    CHECK_EQ(Pad->ItemTotal, 19); // 20 燃料 - 1
    CHECK(Pad->Label[0] != '\0');
    CHECK_EQ(std::string(Solar->StatusKey), std::string("online"));
    CHECK(Solar->PowerPercent > 0);

    // 在飞航班：飞船/货物/进度。
    const Space::SpaceHudFlight& Flight = Model.Flights.front();
    CHECK_EQ(Flight.From, Scene.Ids.LaunchSite);
    CHECK_EQ(Flight.To, Scene.Ids.OrbitCore);
    CHECK_EQ(Flight.CargoItem, IronOre);
    CHECK_EQ(Flight.CargoCount, static_cast<std::uint16_t>(100));
    CHECK_EQ(Flight.Progress, static_cast<std::uint16_t>(1));
    CHECK_EQ(Flight.TravelTicks, static_cast<std::uint16_t>(60));
    CHECK_EQ(Flight.ProgressPercent, 1);
    CHECK(Model.TotalPowerStored > 0);
    CHECK(Model.TotalStoredItems > 0);

    const std::string Text = Space::FormatSpaceHudModel(Model);
    CHECK(Text.find("[orbit]") != std::string::npos);
    CHECK(Text.find("launch_site") != std::string::npos);
    CHECK(Text.find("flight #") != std::string::npos);
    const std::string Summary = Space::FormatSpaceHudSummary(Model);
    CHECK(Summary.find("nodes=6") != std::string::npos);
    CHECK(Summary.find("flights=1") != std::string::npos);

    // 巨构节点：进度与状态。
    const Space::SpaceHudNode* Mega = nullptr;
    for (const Space::SpaceHudNode& Node : Model.Nodes)
    {
        if (Node.Kind == Space::NodeKind::RestartArray)
        {
            Mega = &Node;
        }
    }
    REQUIRE(Mega != nullptr);
    CHECK(Mega->ProgressTarget == Space::MegastructureProgressTargetDefault);
    CHECK(Mega->Progress >= 1);
}
