// world - S8 核心单元测试（科技切片 / 科技门 / 研究 / 战斗 / 电量生存 / P1 demo）。
//
// 与 S7 一样跑在 MinGW + CTest 下；（S43：-run=S8SelfTest 入口已删）
// 并补 HUD/存档运行时检查。
#include "TestMain.h"

#include "FactoryGame/Core/S7/BuildSystem.h"
#include "FactoryGame/Core/S7/Inventory.h"
#include "FactoryGame/Core/S7/OreField.h"
#include "FactoryGame/Core/S8/Combat.h"
#include "FactoryGame/Core/S8/Research.h"
#include "FactoryGame/Core/S8/TechSlice.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace World;
using namespace World::Game;

namespace
{

constexpr std::uint32_t TestSeed = 20261116u;

struct FTestWorld
{
    WorldGen::TerrainGenerator Terrain{TestSeed};
    Sim::SimWorld World{TestSeed};
    FInventory Inventory;
    FOreField Ore;

    FTestWorld()
    {
        Ore.Initialize(Terrain, TestSeed);
        World.SetMinerOreProvider(&Ore);
    }

    FBuildSystem MakeBuilder()
    {
        return FBuildSystem(World, Terrain, Inventory, Ore);
    }
};

const FBuildDef* Def(const char* Key)
{
    for (const FBuildDef& Entry : GetBuildDefs())
    {
        if (std::string(Entry.Key) == Key)
        {
            return &Entry;
        }
    }
    return nullptr;
}

/// 在原点附近找一块能放下 Def 的陆地（材料由调用方保证）。
bool FindSpot(FBuildSystem& Builder, const FBuildDef* BuildDef, std::int32_t Radius,
              std::int32_t& OutX, std::int32_t& OutY)
{
    for (std::int32_t RadiusY = 0; RadiusY <= Radius; ++RadiusY)
    {
        for (std::int32_t DeltaY = -RadiusY; DeltaY <= RadiusY; ++DeltaY)
        {
            for (std::int32_t DeltaX = -RadiusY; DeltaX <= RadiusY; ++DeltaX)
            {
                if (Builder.ValidateWith(DeltaX, DeltaY, 0, BuildDef).bValid)
                {
                    OutX = DeltaX;
                    OutY = DeltaY;
                    return true;
                }
            }
        }
    }
    return false;
}

void GiveMaterials(FInventory& Inventory)
{
    Inventory.Clear();
    Inventory.AddItem(Data::FindItemId("iron_plate"), 200);
    Inventory.AddItem(Data::FindItemId("iron_gear"), 200);
    Inventory.AddItem(Data::FindItemId("copper_cable"), 200);
    Inventory.AddItem(Data::FindItemId("stone"), 200);
    Inventory.AddItem(Data::FindItemId("stone_brick"), 100);
    Inventory.AddItem(Data::FindItemId("circuit_board"), 100);
    Inventory.AddItem(Data::FindItemId("coal"), 500);
    Inventory.AddItem(Data::FindItemId("research_pack"), 60);
}

/// 造一个「发电机 + 电线杆」小电网；返回发电机脚点。
bool BuildPower(FBuildSystem& Builder, std::int32_t X, std::int32_t Y, std::int32_t& OutGenX,
                std::int32_t& OutGenY)
{
    const FBuildDef* PoleDef = Def("power_pole");
    const FBuildDef* GeneratorDef = Def("generator");
    if (PoleDef == nullptr || GeneratorDef == nullptr)
    {
        return false;
    }
    if (!Builder.BuildWith(X, Y, 0, PoleDef, true).bOk)
    {
        return false;
    }
    if (!Builder.BuildWith(X + 2, Y, 0, GeneratorDef, true).bOk)
    {
        return false;
    }
    std::string Error;
    OutGenX = X + 2;
    OutGenY = Y;
    return Builder.InsertAt(OutGenX, OutGenY, Data::FindItemId("coal"), 200, &Error);
}

} // namespace

// ---------------------------------------------------------------------------
// 科技切片
// ---------------------------------------------------------------------------

TEST("s8.tech_slice")
{
    const auto& Techs = GetP1Techs();
    CHECK_EQ(Techs.size(), static_cast<std::size_t>(P1TechCount));
    CHECK_EQ(P1TechCount, 10);

    std::uint32_t TotalCost = 0;
    std::vector<std::uint16_t> Ids;
    for (const FP1TechInfo& Info : Techs)
    {
        CHECK(Info.TechId != Data::InvalidId);
        CHECK(Info.Key != nullptr && Info.Key[0] != '\0');
        CHECK(IsP1Tech(Info.TechId));
        TotalCost += Info.Cost;
        Ids.push_back(Info.TechId);
        // 前置闭包：每个前置必须在切片里或起始知识里。
        const Data::TechDef* Tech = Sim::LookupTech(Info.TechId);
        REQUIRE(Tech != nullptr);
        for (std::uint8_t Index = 0; Index < Tech->PrerequisiteCount; ++Index)
        {
            const std::uint16_t Prereq = Tech->Prerequisites[Index];
            CHECK(IsP1Tech(Prereq) || IsP1StarterTech(Prereq));
        }
    }
    CHECK_EQ(TotalCost, 280u);
    for (std::size_t Left = 0; Left < Ids.size(); ++Left)
    {
        for (std::size_t Right = Left + 1; Right < Ids.size(); ++Right)
        {
            CHECK(Ids[Left] != Ids[Right]);
        }
    }

    CHECK_EQ(GetP1StarterTechKeys().size(), static_cast<std::size_t>(P1StarterTechCount));
    CHECK(IsStartingRecipe(Data::FindRecipeId("lab_p1")));
    CHECK(IsStartingRecipe(Data::FindRecipeId("research_pack_hand")));
    CHECK(!IsStartingRecipe(Data::FindRecipeId("gun_turret")));
}

TEST("s8.tech_gate")
{
    FTestWorld Fixture;
    GiveMaterials(Fixture.Inventory);
    FResearchModel Research;
    Research.InitializeP1(Fixture.World);

    const std::uint16_t MinerItem = Data::FindItemId("miner");
    const std::uint16_t TurretItem = Data::FindItemId("gun_turret");
    const std::uint16_t WallItem = Data::FindItemId("wall");
    const std::uint16_t FoundryItem = Data::FindItemId("foundry");

    CHECK(IsBuildItemUnlocked(Fixture.World, MinerItem));
    CHECK(IsBuildItemUnlocked(Fixture.World, Data::FindItemId("lab")));
    CHECK(!IsBuildItemUnlocked(Fixture.World, TurretItem));
    CHECK(!IsBuildItemUnlocked(Fixture.World, WallItem));
    CHECK(!IsBuildItemUnlocked(Fixture.World, FoundryItem));
    CHECK(BuildLockReason(Fixture.World, TurretItem).find("turret_automation") != std::string::npos);
    CHECK_EQ(CountResearchedP1Techs(Fixture.World), 0);

    // 直接标记（模拟研究完成）→ 解锁。
    CHECK(Fixture.World.MarkTechResearched(Data::FindTechId("defense_basics")));
    CHECK(IsBuildItemUnlocked(Fixture.World, WallItem));
    CHECK(Fixture.World.MarkTechResearched(Data::FindTechId("turret_automation")));
    CHECK(IsBuildItemUnlocked(Fixture.World, TurretItem));
    CHECK(Fixture.World.MarkTechResearched(Data::FindTechId("steel_processing")));
    CHECK(IsBuildItemUnlocked(Fixture.World, FoundryItem));
    CHECK_EQ(CountResearchedP1Techs(Fixture.World), 3);

    // S11 起分母是全表科技数（科技树展示全部节点），分子含 3 个起始知识 + 3 个已研究节点。
    CHECK(FormatTechStatus(Fixture.World).find(
              "TECH " + std::to_string(CountResearchedTechs(Fixture.World)) + "/" +
              std::to_string(World::Data::Techs.size())) != std::string::npos);
    CHECK(FormatTechList(Fixture.World).find("turret_automation") != std::string::npos);
}

TEST("s8.build_gate")
{
    FTestWorld Fixture;
    GiveMaterials(Fixture.Inventory);
    FResearchModel Research;
    Research.InitializeP1(Fixture.World);
    FBuildSystem Builder = Fixture.MakeBuilder();
    Builder.SetBuildGate(
        [&Fixture](std::uint16_t, std::uint16_t ItemId, std::string* OutReason)
        {
            if (IsBuildItemUnlocked(Fixture.World, ItemId))
            {
                return true;
            }
            if (OutReason != nullptr)
            {
                *OutReason = BuildLockReason(Fixture.World, ItemId);
            }
            return false;
        });

    const FBuildDef* TurretDef = Def("gun_turret");
    REQUIRE(TurretDef != nullptr);
    // 找一块空陆地（科技门会拒绝未解锁炮塔，所以这里绕开幽灵，只用地块/海洋判定）。
    std::int32_t X = 0;
    std::int32_t Y = 0;
    bool bFoundSpot = false;
    for (std::int32_t Radius = 0; Radius <= 10 && !bFoundSpot; ++Radius)
    {
        for (std::int32_t DeltaY = -Radius; DeltaY <= Radius && !bFoundSpot; ++DeltaY)
        {
            for (std::int32_t DeltaX = -Radius; DeltaX <= Radius; ++DeltaX)
            {
                if (Fixture.World.IsTileOccupied(DeltaX, DeltaY))
                {
                    continue;
                }
                if (!WorldGen::IsLandBiome(Fixture.Terrain.SampleBiomeWeights(DeltaX, DeltaY).Dominant()))
                {
                    continue;
                }
                X = DeltaX;
                Y = DeltaY;
                bFoundSpot = true;
                break;
            }
        }
    }
    REQUIRE(bFoundSpot);
    const FGhostState Locked = Builder.ValidateWith(X, Y, 0, TurretDef);
    CHECK(!Locked.bValid);
    CHECK(Locked.Issue == EBuildIssue::Locked);
    CHECK(Locked.Reason.find("LOCKED") != std::string::npos);
    const FBuildOutcome Rejected = Builder.BuildWith(X, Y, 0, TurretDef, true);
    CHECK(!Rejected.bOk);
    CHECK_EQ(Builder.GetBuiltMachines(), 0);

    // 研究完成后同一格变绿并可建造。
    Fixture.World.MarkTechResearched(Data::FindTechId("defense_basics"));
    Fixture.World.MarkTechResearched(Data::FindTechId("turret_automation"));
    CHECK(Builder.ValidateWith(X, Y, 0, TurretDef).bValid);
    const FBuildOutcome Built = Builder.BuildWith(X, Y, 0, TurretDef, true);
    CHECK(Built.bOk);
    CHECK_EQ(Builder.GetBuiltMachines(), 1);
}

// ---------------------------------------------------------------------------
// 研究
// ---------------------------------------------------------------------------

TEST("s8.research_lab")
{
    FTestWorld Fixture;
    GiveMaterials(Fixture.Inventory);
    FResearchModel Research;
    Research.InitializeP1(Fixture.World);
    FBuildSystem Builder = Fixture.MakeBuilder();

    const FBuildDef* LabDef = Def("lab");
    REQUIRE(LabDef != nullptr);
    std::int32_t LabX = 0;
    std::int32_t LabY = 0;
    REQUIRE(FindSpot(Builder, LabDef, 20, LabX, LabY));
    const FBuildOutcome LabBuilt = Builder.BuildWith(LabX, LabY, 0, LabDef, true);
    CHECK(LabBuilt.bOk);
    std::int32_t GenX = 0;
    std::int32_t GenY = 0;
    CHECK(BuildPower(Builder, LabX + 4, LabY, GenX, GenY));
    Fixture.World.Step();
    Fixture.World.Step();
    const Sim::Machine* Lab = Fixture.World.FindMachineAt(LabX, LabY);
    REQUIRE(Lab != nullptr);
    CHECK(Lab->SupplyPercent > 0);

    std::string Error;
    const std::uint16_t PackId = Data::FindItemId("research_pack");
    CHECK(Builder.InsertAt(LabX, LabY, PackId, 30, &Error));
    Lab = Fixture.World.FindMachineAt(LabX, LabY);
    CHECK(Lab->InputCountOf(PackId) == 30);

    const std::uint16_t Defense = Data::FindTechId("defense_basics");
    CHECK(Research.StartTech(Fixture.World, Defense, &Error));
    Fixture.World.Step();
    CHECK_EQ(Fixture.World.GetTech().CurrentTech, Defense);
    for (int Tick = 0; Tick < 600 && !Fixture.World.GetTech().IsResearched(Defense); ++Tick)
    {
        Fixture.World.Step();
    }
    CHECK(Fixture.World.GetTech().IsResearched(Defense));
    CHECK_EQ(CountResearchedP1Techs(Fixture.World), 1);
    CHECK(IsBuildItemUnlocked(Fixture.World, Data::FindItemId("wall")));
    const std::uint32_t PointsAfterFirst = Fixture.World.GetTech().Points;

    const std::uint16_t TurretTech = Data::FindTechId("turret_automation");
    CHECK(Research.StartTech(Fixture.World, TurretTech, &Error));
    Fixture.World.Step();
    for (int Tick = 0; Tick < 600 && !Fixture.World.GetTech().IsResearched(TurretTech); ++Tick)
    {
        Fixture.World.Step();
    }
    CHECK(Fixture.World.GetTech().IsResearched(TurretTech));
    CHECK(IsBuildItemUnlocked(Fixture.World, Data::FindItemId("gun_turret")));
    // S11：分母是全表科技数，分子含 3 个起始知识 + 2 个已研究节点。
    CHECK(FormatTechStatus(Fixture.World).find("TECH " +
                                               std::to_string(CountResearchedTechs(Fixture.World)) +
                                               "/" + std::to_string(World::Data::Techs.size())) !=
          std::string::npos);

    const std::vector<std::string>& Unlocks = Research.PollUnlocks(Fixture.World);
    CHECK(!Unlocks.empty());
    (void)PointsAfterFirst;
}

TEST("s8.research_all_ten")
{
    FTestWorld Fixture;
    GiveMaterials(Fixture.Inventory);
    FResearchModel Research;
    Research.InitializeP1(Fixture.World);
    FBuildSystem Builder = Fixture.MakeBuilder();

    const FBuildDef* LabDef = Def("lab");
    REQUIRE(LabDef != nullptr);
    std::int32_t LabX = 0;
    std::int32_t LabY = 0;
    REQUIRE(FindSpot(Builder, LabDef, 20, LabX, LabY));
    REQUIRE(Builder.BuildWith(LabX, LabY, 0, LabDef, true).bOk);
    std::int32_t GenX = 0;
    std::int32_t GenY = 0;
    REQUIRE(BuildPower(Builder, LabX + 4, LabY, GenX, GenY));
    Fixture.World.Step();
    Fixture.World.Step();
    std::string Error;
    REQUIRE(Builder.InsertAt(LabX, LabY, Data::FindItemId("research_pack"), 60, &Error));

    for (const FP1TechInfo& Info : GetP1Techs())
    {
        CHECK(Research.StartTech(Fixture.World, Info.TechId, &Error));
        Fixture.World.Step();
        for (int Tick = 0; Tick < 1000 && !Fixture.World.GetTech().IsResearched(Info.TechId); ++Tick)
        {
            Fixture.World.Step();
        }
        if (!Fixture.World.GetTech().IsResearched(Info.TechId))
        {
            std::printf("s8.research_all_ten: stuck on %s (%s)\n", Info.Key, Error.c_str());
        }
        CHECK(Fixture.World.GetTech().IsResearched(Info.TechId));
    }
    CHECK_EQ(CountResearchedP1Techs(Fixture.World), P1TechCount);
    CHECK(IsBuildItemUnlocked(Fixture.World, Data::FindItemId("gun_turret")));
    CHECK(IsBuildItemUnlocked(Fixture.World, Data::FindItemId("belt_t3")));
    CHECK(IsBuildItemUnlocked(Fixture.World, Data::FindItemId("foundry")));
    CHECK(IsRecipeUnlocked(Fixture.World, Data::FindRecipeId("research_pack")));
    CHECK(IsRecipeUnlocked(Fixture.World, Data::FindRecipeId("steel_plate")));
}

// ---------------------------------------------------------------------------
// 战斗
// ---------------------------------------------------------------------------

TEST("s8.combat_patrol_chase")
{
    FTestWorld Fixture;
    FCombatModel Combat;
    Combat.SetSeed(TestSeed);
    FPlayerSurvival Survival;
    Survival.Reset();

    // 远处巡逻：10 tick 后位置应变化，且不会进入攻击状态。
    const int EnemyId = Combat.SpawnEnemyAt(0, 0);
    CHECK(EnemyId > 0);
    const FCombatEnemy Before = Combat.GetEnemies()[0];
    Combat.Tick(Fixture.World, 10, Survival, 100 * 1000, 100 * 1000);
    const FCombatEnemy After = Combat.GetEnemies()[0];
    CHECK(Before.XMilli != After.XMilli || Before.YMilli != After.YMilli);
    CHECK(After.State == EEnemyState::Patrol);
    CHECK_EQ(Survival.GetHealth(), 3);

    // 仇恨/追击：玩家出现在 5 格外，敌人应 Chase 并靠近。
    Combat.Clear();
    Combat.SpawnEnemyAt(0, 0);
    const std::int32_t PlayerX = 5 * 1000;
    const std::int32_t PlayerY = 0;
    for (int Tick = 0; Tick < 20; ++Tick)
    {
        Combat.Tick(Fixture.World, 1, Survival, PlayerX, PlayerY);
    }
    const FCombatEnemy Chaser = Combat.GetEnemies()[0];
    CHECK(Chaser.State == EEnemyState::Chase || Chaser.State == EEnemyState::Attack);
    CHECK(Chaser.XMilli > 500);

    // 贴身攻击：护盾下降。
    const std::int32_t PowerBefore = Survival.GetPower();
    for (int Tick = 0; Tick < 30; ++Tick)
    {
        Combat.Tick(Fixture.World, 1, Survival, Chaser.XMilli + 500, Chaser.YMilli);
    }
    CHECK(Survival.GetPower() < PowerBefore);
}

TEST("s8.turret_power")
{
    FTestWorld Fixture;
    GiveMaterials(Fixture.Inventory);
    FResearchModel Research;
    Research.InitializeP1(Fixture.World);
    FBuildSystem Builder = Fixture.MakeBuilder();
    Builder.SetBuildGate(
        [&Fixture](std::uint16_t, std::uint16_t ItemId, std::string* OutReason)
        {
            if (IsBuildItemUnlocked(Fixture.World, ItemId))
            {
                return true;
            }
            if (OutReason != nullptr)
            {
                *OutReason = BuildLockReason(Fixture.World, ItemId);
            }
            return false;
        });
    Fixture.World.MarkTechResearched(Data::FindTechId("defense_basics"));
    Fixture.World.MarkTechResearched(Data::FindTechId("turret_automation"));

    const FBuildDef* TurretDef = Def("gun_turret");
    REQUIRE(TurretDef != nullptr);

    // 有电炮塔：电线杆 + 发电机 + 炮塔。
    std::int32_t PoleX = 0;
    std::int32_t PoleY = 0;
    REQUIRE(FindSpot(Builder, Def("power_pole"), 10, PoleX, PoleY));
    CHECK(Builder.BuildWith(PoleX, PoleY, 0, Def("power_pole"), true).bOk);
    std::int32_t GenX = 0;
    std::int32_t GenY = 0;
    REQUIRE(FindSpot(Builder, Def("generator"), 15, GenX, GenY));
    CHECK(Builder.BuildWith(GenX, GenY, 0, Def("generator"), true).bOk);
    std::string Error;
    CHECK(Builder.InsertAt(GenX, GenY, Data::FindItemId("coal"), 200, &Error));
    const FBuildOutcome Powered = Builder.BuildWith(PoleX + 1, PoleY + 1, 0, TurretDef, true);
    CHECK(Powered.bOk);

    // 断电炮塔：远离电网（至少 25 格，超出电线杆 6 格半径）。
    std::int32_t IsoX = 0;
    std::int32_t IsoY = 0;
    bool bFoundIsolated = false;
    for (std::int32_t Radius = 25; Radius <= 45 && !bFoundIsolated; ++Radius)
    {
        for (std::int32_t DeltaY = -Radius; DeltaY <= Radius && !bFoundIsolated; ++DeltaY)
        {
            for (std::int32_t DeltaX = -Radius; DeltaX <= Radius; ++DeltaX)
            {
                if (std::max(std::abs(DeltaX), std::abs(DeltaY)) < 25)
                {
                    continue;
                }
                const FGhostState Ghost =
                    Builder.ValidateWith(PoleX + DeltaX, PoleY + DeltaY, 0, TurretDef);
                if (Ghost.bValid)
                {
                    IsoX = PoleX + DeltaX;
                    IsoY = PoleY + DeltaY;
                    bFoundIsolated = true;
                    break;
                }
            }
        }
    }
    REQUIRE(bFoundIsolated);
    const FBuildOutcome Isolated = Builder.BuildWith(IsoX, IsoY, 0, TurretDef, true);
    CHECK(Isolated.bOk);
    Fixture.World.Step();
    Fixture.World.Step();

    const Sim::Machine* PoweredMachine =
        Fixture.World.FindMachineAt(PoleX + 1, PoleY + 1);
    const Sim::Machine* IsolatedMachine = Fixture.World.FindMachineAt(IsoX, IsoY);
    REQUIRE(PoweredMachine != nullptr);
    REQUIRE(IsolatedMachine != nullptr);
    CHECK(PoweredMachine->SupplyPercent > 0);
    CHECK_EQ(IsolatedMachine->SupplyPercent, 0);

    FCombatModel Combat;
    Combat.SetSeed(TestSeed);
    FPlayerSurvival Survival;
    Survival.Reset();
    Combat.SpawnWave(Fixture.World, 4, PoleX + 8, PoleY, 2);
    Combat.SpawnWave(Fixture.World, 3, IsoX + 5, IsoY, 1);
    const std::int32_t PlayerX = (PoleX + 1) * 1000;
    const std::int32_t PlayerY = PoleY * 1000;
    CHECK(Combat.CountEnemiesWithinMilli(IsoX * 1000 + 500, IsoY * 1000 + 500, 12000) >= 2);

    for (int Tick = 0; Tick < 600 && Combat.GetKills() < 4; ++Tick)
    {
        Combat.Tick(Fixture.World, 1, Survival, PlayerX, PlayerY);
    }
    CHECK(Combat.GetShotsFor(static_cast<Sim::EntityId>(Powered.EntityId)) > 0);
    CHECK(Combat.GetKills() > 0);
    CHECK_EQ(Combat.GetShotsFor(static_cast<Sim::EntityId>(Isolated.EntityId)), 0);

    // 断电炮塔再给 200 tick 也不会开火。
    for (int Tick = 0; Tick < 200; ++Tick)
    {
        Combat.Tick(Fixture.World, 1, Survival, PlayerX, PlayerY);
    }
    CHECK_EQ(Combat.GetShotsFor(static_cast<Sim::EntityId>(Isolated.EntityId)), 0);
}

// ---------------------------------------------------------------------------
// 电量生存
// ---------------------------------------------------------------------------

TEST("s8.player_survival")
{
    FTestWorld Fixture;
    GiveMaterials(Fixture.Inventory);
    FResearchModel Research;
    Research.InitializeP1(Fixture.World);
    FBuildSystem Builder = Fixture.MakeBuilder();
    std::int32_t PoleX = 0;
    std::int32_t PoleY = 0;
    REQUIRE(FindSpot(Builder, Def("power_pole"), 10, PoleX, PoleY));
    CHECK(Builder.BuildWith(PoleX, PoleY, 0, Def("power_pole"), true).bOk);
    std::int32_t GenX = 0;
    std::int32_t GenY = 0;
    REQUIRE(FindSpot(Builder, Def("generator"), 15, GenX, GenY));
    CHECK(Builder.BuildWith(GenX, GenY, 0, Def("generator"), true).bOk);
    std::string Error;
    CHECK(Builder.InsertAt(GenX, GenY, Data::FindItemId("coal"), 200, &Error));
    Fixture.World.Step();
    Fixture.World.Step();

    FPlayerSurvival Survival;
    Survival.Reset();
    CHECK(Survival.GetPower() == 100);
    CHECK(!Survival.IsSlowed());
    bool bBroke = false;
    for (int Hit = 0; Hit < 4; ++Hit)
    {
        if (Survival.ApplyHit(1))
        {
            bBroke = true;
        }
    }
    CHECK(bBroke);
    CHECK_EQ(Survival.GetPower(), 0);
    CHECK(Survival.IsSlowed());
    CHECK(Survival.GetSpeedMultiplier() < 1.0f);

    // 远离电网：50 tick 掉 1 血。
    const std::int32_t FarX = 500;
    const std::int32_t FarY = 500;
    const std::int32_t HealthBefore = Survival.GetHealth();
    for (int Tick = 0; Tick < 60; ++Tick)
    {
        Survival.Tick(Fixture.World, FarX, FarY);
    }
    CHECK(Survival.GetHealth() < HealthBefore);
    CHECK(Survival.GetHealthDrained() > 0);

    // 回到有电电网旁：护盾回充、减速解除。
    for (int Tick = 0; Tick < 100; ++Tick)
    {
        Survival.Tick(Fixture.World, GenX, GenY);
    }
    CHECK(Survival.GetPower() > 0);
    CHECK(!Survival.IsSlowed());
    CHECK(Survival.GetRechargeEvents() > 0);
}

