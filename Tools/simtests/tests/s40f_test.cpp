// world - S40f：入轨与平台对接的停靠状态单元测试（纯 C++ core）。
//
// 覆盖：
//   1. OrbitCore 的三格进度字段（Progress/ProgressTarget/bCompleted）在 S23 里是
//      闲置的；S40f 用 Target=4 标记它是对接平台，不新增字段、不升存档版本。
//   2. 四个阶段 Approach→Attitude→Contact→Locked 的写入与读回；
//   3. 锁定 = Progress 4/4 + bCompleted=true；
//   4. SpaceWorld 的正常 Tick（太阳能/航班/巨构）不会改写对接进度；
//   5. v4 Space 存档块（S23 的 BuildSpaceSave/ApplySpaceSave）往返后阶段不变；
//   6. 非法节点/非 OrbitCore 被拒绝，且失败时不改状态（checksum 不变）；
//   7. S23 六节点演示场景：对接状态只落在 OrbitCore，节点/链接数量不变。
#include "TestMain.h"

#include "FactoryGame/Core/Space/S40fDocking.h"
#include "FactoryGame/Core/Space/SpaceSave.h"
#include "FactoryGame/Core/Space/SpaceScenario.h"
#include "FactorySim/Core/Generated/DataTables.h"

#include <cstring>

using namespace World;
namespace Space = World::Space;
namespace S40f = World::Space::S40f;

namespace
{

Space::SpaceNodeSetup MakeOrbitCoreSetup()
{
    Space::SpaceNodeSetup Setup;
    Setup.Kind = Space::NodeKind::OrbitCore;
    Setup.X = 0;
    Setup.Y = 0;
    Setup.Orbit = 1;
    Setup.SolarPanels = 0;
    Setup.PowerCapacity = 1000;
    return Setup;
}

/// 单个 OrbitCore 节点的最小 SpaceWorld。
Space::SpaceWorld MakeSingleCoreWorld()
{
    Space::SpaceWorld World;
    World.Enqueue(Space::SpaceCommand::AddNode(MakeOrbitCoreSetup()));
    World.Tick();
    REQUIRE(World.Nodes().size() == 1u);
    REQUIRE(World.FindNode(0) != nullptr);
    CHECK(World.FindNode(0)->Kind == Space::NodeKind::OrbitCore);
    return World;
}

Space::SpaceWorldConfig MakeDemoConfig()
{
    Space::SpaceWorldConfig Config;
    Config.RocketFuelItem = Data::FindItemId("rocket_fuel");
    return Config;
}

Space::SpaceSceneConfig MakeSceneConfig()
{
    Space::SpaceSceneConfig Config;
    Config.FrameItem = Data::FindItemId("megastructure_frame");
    return Config;
}

} // namespace

TEST("space.s40f.docking_phase_reuses_orbitcore_progress")
{
    Space::SpaceWorld World = MakeSingleCoreWorld();

    // S23 的 AddNode 把非巨构节点的 ProgressTarget 清成 0，S40f 之前它只是普通节点。
    CHECK_EQ(World.FindNode(0)->ProgressTarget, 0);
    CHECK_EQ(World.FindNode(0)->Progress, 0);
    CHECK(!World.FindNode(0)->bCompleted);
    CHECK(!S40f::IsDockingNode(*World.FindNode(0)));

    const std::uint64_t IdleChecksum = World.Checksum();
    const char* Error = nullptr;

    // 阶段 1：接近。写入瞬间只改三个进度格。
    REQUIRE(S40f::SetDockingPhase(World, 0, S40f::DockingPhase::Approach, &Error));
    CHECK_EQ(std::strcmp(Error == nullptr ? "" : Error, ""), 0);
    CHECK(S40f::IsDockingNode(*World.FindNode(0)));
    CHECK_EQ(World.FindNode(0)->ProgressTarget, S40f::DockingProgressTarget);
    CHECK_EQ(World.FindNode(0)->Progress, 1);
    CHECK(!World.FindNode(0)->bCompleted);
    CHECK(World.Checksum() != IdleChecksum);
    CHECK(S40f::GetDockingPhase(World, 0) == S40f::DockingPhase::Approach);

    // 阶段 2/3：姿态微调、捕获环接触。
    REQUIRE(S40f::SetDockingPhase(World, 0, S40f::DockingPhase::Attitude, &Error));
    CHECK(S40f::GetDockingPhase(World, 0) == S40f::DockingPhase::Attitude);
    REQUIRE(S40f::SetDockingPhase(World, 0, S40f::DockingPhase::Contact, &Error));
    CHECK(S40f::GetDockingPhase(World, 0) == S40f::DockingPhase::Contact);

    // 阶段 4：锁定 = 4/4 + bCompleted。
    REQUIRE(S40f::SetDockingPhase(World, 0, S40f::DockingPhase::Locked, &Error));
    const Space::SpaceNode* Locked = World.FindNode(0);
    CHECK_EQ(Locked->Progress, 4);
    CHECK_EQ(Locked->ProgressTarget, 4);
    CHECK(Locked->bCompleted);
    CHECK(S40f::GetDockingPhase(World, 0) == S40f::DockingPhase::Locked);
    const S40f::DockingStatus Status = S40f::ReadDockingStatus(World, 0);
    CHECK(Status.bDockingNode);
    CHECK(Status.bCompleted);
    CHECK(Status.Phase == S40f::DockingPhase::Locked);

    // 正常 Tick 不能把 OrbitCore 的对接进度当成巨构进度推进。
    for (int Tick = 0; Tick < 25; ++Tick)
    {
        World.Tick();
    }
    CHECK_EQ(World.FindNode(0)->Progress, 4);
    CHECK(World.FindNode(0)->bCompleted);

    // bCompleted 的合法性仍由 S23 的 ApplySnapshot 全量校验。
    // 手动构造一个「未到目标却已完成」的快照必须被拒。
    Space::SpaceSnapshot Broken = World.Snapshot();
    Broken.Nodes[0].Progress = 2;
    Broken.Nodes[0].bCompleted = true;
    const std::uint64_t BeforeBroken = World.Checksum();
    CHECK(!World.ApplySnapshot(Broken, &Error));
    CHECK(Error != nullptr && Error[0] != '\0');
    CHECK_EQ(World.Checksum(), BeforeBroken);
}

TEST("space.s40f.docking_state_survives_v4_space_save")
{
    Space::SpaceWorld World = MakeSingleCoreWorld();
    const char* Error = nullptr;
    REQUIRE(S40f::SetDockingPhase(World, 0, S40f::DockingPhase::Locked, &Error));

    const World::Save::SpaceSave Block = Space::BuildSpaceSave(World);
    CHECK_EQ(Block.Nodes.size(), static_cast<std::size_t>(1));
    CHECK_EQ(Block.Nodes[0].ProgressTarget, S40f::DockingProgressTarget);
    CHECK_EQ(Block.Nodes[0].Progress, 4);

    Space::SpaceWorld Restored;
    REQUIRE(Space::ApplySpaceSave(Restored, Block, &Error));
    CHECK(S40f::GetDockingPhase(Restored, 0) == S40f::DockingPhase::Locked);
    CHECK(Restored.FindNode(0)->bCompleted);
    CHECK_EQ(Restored.Checksum(), World.Checksum());
}

TEST("space.s40f.invalid_node_is_rejected_without_changing_state")
{
    Space::SpaceWorld World = MakeSingleCoreWorld();
    const std::uint64_t Before = World.Checksum();
    const char* Error = nullptr;

    // 节点不存在。
    CHECK(!S40f::SetDockingPhase(World, 7, S40f::DockingPhase::Approach, &Error));
    CHECK(Error != nullptr && Error[0] != '\0');
    CHECK_EQ(World.Checksum(), Before);
    CHECK(S40f::GetDockingPhase(World, 7, &Error) == S40f::DockingPhase::Idle);

    // 非 OrbitCore 不能当平台。
    Space::SpaceNodeSetup Launch;
    Launch.Kind = Space::NodeKind::LaunchSite;
    Launch.PowerCapacity = 1000;
    World.Enqueue(Space::SpaceCommand::AddNode(Launch));
    World.Tick();
    REQUIRE(World.Nodes().size() == 2u);
    const std::uint64_t BeforeLaunch = World.Checksum();
    Error = nullptr;
    CHECK(!S40f::SetDockingPhase(World, 1, S40f::DockingPhase::Approach, &Error));
    CHECK(Error != nullptr && Error[0] != '\0');
    CHECK_EQ(World.Checksum(), BeforeLaunch);
    CHECK_EQ(World.FindNode(1)->ProgressTarget, 0);
}

TEST("space.s40f.demo_scene_orbitcore_is_available")
{
    Space::SpaceWorld World(MakeDemoConfig());
    Space::SpaceDemoScene Ids;
    const char* Error = nullptr;
    REQUIRE(Space::BuildSpaceDemoScene(World, MakeSceneConfig(), Ids, &Error));

    // 不新增节点/链接：S23 的 6 节点 3 链接场景原样可用。
    CHECK_EQ(World.Nodes().size(), static_cast<std::size_t>(6));
    CHECK_EQ(World.Links().size(), static_cast<std::size_t>(3));
    REQUIRE(World.FindNode(Ids.OrbitCore) != nullptr);
    CHECK(World.FindNode(Ids.OrbitCore)->Kind == Space::NodeKind::OrbitCore);

    const std::uint64_t MegaBefore = static_cast<std::uint64_t>(
        World.FindNode(Ids.Megastructure)->Progress);
    REQUIRE(S40f::SetDockingPhase(World, Ids.OrbitCore, S40f::DockingPhase::Contact, &Error));
    CHECK(S40f::GetDockingPhase(World, Ids.OrbitCore) == S40f::DockingPhase::Contact);
    CHECK_EQ(World.FindNode(Ids.Megastructure)->Progress,
             static_cast<std::int32_t>(MegaBefore));
    CHECK(!World.FindNode(Ids.Megastructure)->bCompleted);
    CHECK_EQ(World.Nodes().size(), static_cast<std::size_t>(6));
    CHECK_EQ(World.Links().size(), static_cast<std::size_t>(3));

    REQUIRE(S40f::SetDockingPhase(World, Ids.OrbitCore, S40f::DockingPhase::Locked, &Error));
    CHECK(S40f::GetDockingPhase(World, Ids.OrbitCore) == S40f::DockingPhase::Locked);
    CHECK_EQ(World.Nodes().size(), static_cast<std::size_t>(6));
}

TEST("space.s40f.docking_write_survives_compacted_storage")
{
    Space::SpaceWorld World = MakeSingleCoreWorld();
    const std::uint16_t Fuel = Data::FindItemId("rocket_fuel");
    const std::uint16_t Frame = Data::FindItemId("megastructure_frame");
    REQUIRE(Fuel != Space::InvalidSpaceItemId);
    REQUIRE(Frame != Space::InvalidSpaceItemId);
    CHECK_EQ(World.DepositToNode(0, Fuel, 5), 5);
    CHECK_EQ(World.DepositToNode(0, Frame, 3), 3);
    REQUIRE(World.FindNode(0)->StorageCount == 2u);

    // 取空第一栈会触发 S23 的稳定压缩：StorageCount 变成 1，但槽 1 的旧数据
    // 仍在 Storage[1]（压缩只搬 [0, StorageCount)）。这是 S23 既有行为，S40f
    // 不改它，只是在写快照前清掉这些非活动槽。
    CHECK_EQ(World.WithdrawFromNode(0, Fuel, 5), 5);
    REQUIRE(World.FindNode(0)->StorageCount == 1u);
    REQUIRE(World.FindNode(0)->Storage[1].Count != 0);
    CHECK(!World.ApplySnapshot(World.Snapshot(), nullptr));

    const char* Error = nullptr;
    REQUIRE(S40f::SetDockingPhase(World, 0, S40f::DockingPhase::Locked, &Error));
    CHECK(S40f::GetDockingPhase(World, 0) == S40f::DockingPhase::Locked);

    // 有效货物原样保留，非活动槽被清空，快照重新自洽。
    REQUIRE(World.FindNode(0)->StorageCount == 1u);
    CHECK_EQ(World.FindNode(0)->Storage[0].ItemId, Frame);
    CHECK_EQ(World.FindNode(0)->Storage[0].Count, 3);
    CHECK_EQ(World.FindNode(0)->Storage[1].Count, 0);
    REQUIRE(World.ApplySnapshot(World.Snapshot(), &Error));
}
