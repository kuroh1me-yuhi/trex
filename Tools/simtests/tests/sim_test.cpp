// world - S3 工厂模拟测试：定步长、配方、传送带吞吐、电网、机械臂、确定性、科技与基准。
#include "TestMain.h"

#include "FactorySim/Core/Sim/Inserter.h"
#include "FactorySim/Core/Sim/SimWorld.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace
{

using namespace World::Sim;
namespace Data = World::Data;

std::uint16_t Def(const char* Key)
{
    return Data::FindMachineId(Key);
}

std::uint16_t Recipe(const char* Key)
{
    return Data::FindRecipeId(Key);
}

std::uint16_t Item(const char* Key)
{
    return Data::FindItemId(Key);
}

bool OkResult(const SimWorld& World, std::size_t Index = 0)
{
    const std::vector<CommandResult>& Results = World.LastCommandResults();
    return Index < Results.size() && Results[Index].bOk;
}

bool FailedResult(const SimWorld& World, std::size_t Index = 0)
{
    const std::vector<CommandResult>& Results = World.LastCommandResults();
    return Index < Results.size() && !Results[Index].bOk && Results[Index].Error != nullptr &&
           Results[Index].Error[0] != '\0';
}

struct RingTile
{
    std::int32_t X = 0;
    std::int32_t Y = 0;
};

/// 顺时针闭合环：底边向东、右边向北、顶边向西、左边向南。
std::vector<RingTile> BuildRingTiles(SimWorld& World, std::int32_t OriginX, std::int32_t OriginY,
                                     std::int32_t Width, std::int32_t Height, std::uint8_t Tier)
{
    std::vector<RingTile> Tiles;
    auto Add = [&](std::int32_t X, std::int32_t Y, std::uint8_t Direction)
    {
        World.Enqueue(SimCommand::BuildBelt(X, Y, Tier, Direction));
        Tiles.push_back(RingTile{X, Y});
    };

    for (std::int32_t X = 0; X < Width - 1; ++X)
    {
        Add(OriginX + X, OriginY, 1); // 东
    }
    Add(OriginX + Width - 1, OriginY, 0); // 东北角
    for (std::int32_t Y = 1; Y < Height - 1; ++Y)
    {
        Add(OriginX + Width - 1, OriginY + Y, 0); // 北
    }
    Add(OriginX + Width - 1, OriginY + Height - 1, 3); // 西北角
    for (std::int32_t X = Width - 2; X >= 1; --X)
    {
        Add(OriginX + X, OriginY + Height - 1, 3); // 西
    }
    Add(OriginX, OriginY + Height - 1, 2); // 西南角
    for (std::int32_t Y = Height - 2; Y >= 1; --Y)
    {
        Add(OriginX, OriginY + Y, 2); // 南
    }
    return Tiles;
}

void SeedDenseRing(SimWorld& World, const std::vector<RingTile>& Tiles, std::uint16_t ItemId)
{
    for (const RingTile& Tile : Tiles)
    {
        for (std::uint16_t Progress = 0; Progress < BeltProgressPerTile; Progress += BeltItemSpacing)
        {
            World.Enqueue(SimCommand::SeedBeltItem(Tile.X, Tile.Y, ItemId, Progress));
        }
    }
}

std::uint32_t BeltItemTotal(const SimWorld& World)
{
    std::uint32_t Total = 0;
    for (const Belt& Entity : World.Belts())
    {
        if (Entity.bAlive)
        {
            Total += Entity.Count;
        }
    }
    return Total;
}

void TestRingTier(std::uint8_t Tier, std::uint32_t ExpectedPerTick)
{
    SimWorld World(100u + Tier);
    const std::vector<RingTile> Tiles = BuildRingTiles(World, 0, 0, 4, 4, Tier);
    REQUIRE(Tiles.size() == 12u);
    World.Step(); // 建造
    REQUIRE(World.LastCommandResults().size() == Tiles.size());
    for (const CommandResult& Result : World.LastCommandResults())
    {
        CHECK(Result.bOk);
    }
    CHECK_EQ(World.GetStats().BeltCount, 12u);

    SeedDenseRing(World, Tiles, Item("magnetite_ore"));
    World.Step(); // 塞入 48 件并让它们开始流动
    CHECK_EQ(BeltItemTotal(World), 48u);

    const std::uint64_t Before = World.GetStats().BeltTransfers;
    for (int Step = 0; Step < 100; ++Step)
    {
        World.Step();
    }
    const std::uint64_t Transfers = World.GetStats().BeltTransfers - Before;
    CHECK_EQ(BeltItemTotal(World), 48u);
    CHECK_EQ(Transfers, static_cast<std::uint64_t>(100) * ExpectedPerTick);
}

} // namespace

TEST("sim.fixed_step")
{
    CHECK_EQ(TicksPerSecond, 10);
    CHECK_EQ(StepMilliseconds, 100);
    CHECK_EQ(StepMicroseconds, static_cast<std::int64_t>(100000));
    CHECK_EQ(MaxCatchUpSteps, 3);

    SimWorld World(7u);
    CHECK_EQ(World.Tick(), 0u);
    CHECK_EQ(World.AdvanceMicroseconds(99'999), 0);
    CHECK_EQ(World.PendingStepMicroseconds(), static_cast<std::int64_t>(99999));
    CHECK_EQ(World.AdvanceMicroseconds(1), 1);
    CHECK_EQ(World.Tick(), 1u);
    CHECK_EQ(World.PendingStepMicroseconds(), static_cast<std::int64_t>(0));

    // 350 ms 只补 3 步，留下 50 ms；不会一次追 3.5 步。
    CHECK_EQ(World.AdvanceMicroseconds(350'000), 3);
    CHECK_EQ(World.Tick(), 4u);
    CHECK_EQ(World.PendingStepMicroseconds(), static_cast<std::int64_t>(50'000));
    CHECK_EQ(World.AdvanceMicroseconds(50'000), 1);

    // 大卡顿：最多 3 步，积压被丢弃到 99,999 us。
    CHECK_EQ(World.AdvanceMicroseconds(10'000'000), 3);
    CHECK(World.PendingStepMicroseconds() < StepMicroseconds);
    CHECK_EQ(World.AdvanceMicroseconds(0), 0);

    // 60 fps 帧：6×16 ms 不够一步，第 7 帧凑满 112 ms 跑一步、余 12 ms。
    SimWorld FrameWorld(9u);
    for (int Frame = 0; Frame < 6; ++Frame)
    {
        CHECK_EQ(FrameWorld.AdvanceMilliseconds(16), 0);
    }
    CHECK_EQ(FrameWorld.AdvanceMilliseconds(16), 1);
    CHECK_EQ(FrameWorld.Tick(), 1u);
    CHECK_EQ(FrameWorld.PendingStepMicroseconds(), static_cast<std::int64_t>(12'000));

    // 直接 Step 不依赖累加器。
    CHECK_EQ(FrameWorld.Step(), 1);
    CHECK_EQ(FrameWorld.Tick(), 2u);
    CHECK_EQ(FrameWorld.PendingStepMicroseconds(), static_cast<std::int64_t>(12'000));
}

TEST("sim.random")
{
    // 黄金值：换平台/编译器必须逐位一致；改算法必须同时升存档版本。
    CHECK_EQ(Hash64(0), 0xE220A8397B1DCDAFull);
    CHECK_EQ(Hash64(1), 0x910A2DEC89025CC1ull);
    CHECK_EQ(Hash64(42, 7), 0x1C4A97A6EDC2A958ull);

    Random A(0);
    Random B(0);
    CHECK_EQ(A.NextU64(), 0x6E789E6AA1B965F4ull);
    CHECK_EQ(A.NextU64(), 0x06C45D188009454Full);
    CHECK_EQ(A.NextU64(), 0xF88BB8A8724C81ECull);
    CHECK_EQ(B.NextU64(), 0x6E789E6AA1B965F4ull);

    const std::uint64_t SavedState = A.GetState();
    const std::uint64_t NextValue = A.NextU64();
    A.SetState(SavedState);
    CHECK_EQ(A.NextU64(), NextValue);

    Random C(123);
    CHECK_EQ(C.NextU64(), 0xFA023CE9F06FB77Cull);

    // 不同种子序列不同。
    Random D(123);
    Random E(124);
    bool bDifferent = false;
    for (int Index = 0; Index < 8; ++Index)
    {
        if (D.NextU64() != E.NextU64())
        {
            bDifferent = true;
        }
    }
    CHECK(bDifferent);

    // 区间闭包、百分比端点。
    Random F(9);
    for (int Index = 0; Index < 100; ++Index)
    {
        const std::int32_t Value = F.Range(-5, 5);
        CHECK(Value >= -5 && Value <= 5);
    }
    CHECK(!F.ChancePercent(0));
    CHECK(F.ChancePercent(100));
}

TEST("sim.machine_recipe")
{
    const std::uint16_t GeneratorDef = Def("generator");
    const std::uint16_t FurnaceDef = Def("furnace");
    const std::uint16_t IronOre = Item("magnetite_ore");
    const std::uint16_t IronIngot = Item("iron_ingot");
    const std::uint16_t Coal = Item("coal");
    REQUIRE(GeneratorDef != Data::InvalidId);
    REQUIRE(FurnaceDef != Data::InvalidId);
    REQUIRE(Recipe("iron_ingot") != Data::InvalidId);

    SimWorld World(42u);
    World.Enqueue(SimCommand::BuildMachine(0, 0, GeneratorDef));
    World.Enqueue(SimCommand::BuildMachine(3, 0, FurnaceDef, 0, Recipe("iron_ingot")));
    World.Enqueue(SimCommand::BuildMachine(0, 2, Def("power_pole")));
    World.Step();
    REQUIRE(World.LastCommandResults().size() == 3u);
    CHECK(OkResult(World, 0));
    CHECK(OkResult(World, 1));
    CHECK(OkResult(World, 2));
    REQUIRE(World.FindMachineAt(0, 0) != nullptr);
    REQUIRE(World.FindMachineAt(3, 0) != nullptr);

    World.Enqueue(SimCommand::InsertItems(0, 0, Coal, 100));
    World.Enqueue(SimCommand::InsertItems(3, 0, IronOre, 10));
    World.Step();
    CHECK(OkResult(World, 0));
    CHECK(OkResult(World, 1));

    const Machine* Furnace = World.FindMachineAt(3, 0);
    REQUIRE(Furnace != nullptr);
    CHECK_EQ(static_cast<int>(Furnace->SupplyPercent), 100);
    CHECK_EQ(static_cast<int>(Furnace->Status), static_cast<int>(MachineStatus::Running));
    CHECK_EQ(Furnace->Progress, 100); // 100% 速度 = 100 百分比-ticks/tick
    CHECK_EQ(Furnace->InputCountOf(IronOre), 8); // 配方吃 2 铁矿石

    for (int Step = 0; Step < 29; ++Step)
    {
        World.Step();
    }
    Furnace = World.FindMachineAt(3, 0);
    REQUIRE(Furnace != nullptr);
    CHECK_EQ(Furnace->OutputCountOf(IronIngot), 1);
    CHECK_EQ(Furnace->Progress, 0);
    CHECK_EQ(World.GetStats().ItemsProduced, 1u);
    CHECK_EQ(World.GetStats().ItemsConsumed, 2u);

    // 拆掉唯一发电机 → 电网重建 → 熔炉断电停机，进度不再推进。
    World.Enqueue(SimCommand::RemoveTile(0, 0));
    World.Step();
    CHECK(OkResult(World, 0));
    CHECK(World.FindMachineAt(0, 0) == nullptr);
    Furnace = World.FindMachineAt(3, 0);
    REQUIRE(Furnace != nullptr);
    CHECK_EQ(static_cast<int>(Furnace->SupplyPercent), 0);
    CHECK_EQ(static_cast<int>(Furnace->Status), static_cast<int>(MachineStatus::NoPower));
    const std::int32_t FrozenProgress = Furnace->Progress;
    World.Step();
    CHECK_EQ(World.FindMachineAt(3, 0)->Progress, FrozenProgress);

    // 配方与工位不匹配必须被拒绝，且不改变原配方。
    World.Enqueue(SimCommand::SetRecipe(3, 0, Recipe("circuit_board")));
    World.Step();
    CHECK(FailedResult(World, 0));
    CHECK_EQ(static_cast<int>(World.FindMachineAt(3, 0)->RecipeId),
             static_cast<int>(Recipe("iron_ingot")));

    // 新熔炉没有输入：有电也停在 MissingInput。
    World.Enqueue(SimCommand::BuildMachine(0, 10, GeneratorDef));
    World.Enqueue(SimCommand::BuildMachine(3, 10, FurnaceDef, 0, Recipe("iron_ingot")));
    World.Enqueue(SimCommand::BuildMachine(0, 12, Def("power_pole")));
    World.Step();
    World.Enqueue(SimCommand::InsertItems(0, 10, Coal, 100));
    World.Step();
    const Machine* EmptyFurnace = World.FindMachineAt(3, 10);
    REQUIRE(EmptyFurnace != nullptr);
    CHECK_EQ(static_cast<int>(EmptyFurnace->SupplyPercent), 100);
    CHECK_EQ(static_cast<int>(EmptyFurnace->Status), static_cast<int>(MachineStatus::MissingInput));
}

TEST("sim.belt_throughput")
{
    // 12 格闭环、每格 4 件，满速时整环每 tick 的跨格次数 = 12 × (速度/10)。
    TestRingTier(1, 12);
    TestRingTier(2, 24);
    TestRingTier(3, 48);
}

TEST("sim.belt_blocking")
{
    SimWorld World(11u);
    World.Enqueue(SimCommand::BuildBelt(0, 0, 1, 1)); // 东
    World.Enqueue(SimCommand::BuildBelt(1, 0, 1, 1)); // 东，尽头
    World.Step();
    CHECK_EQ(World.GetStats().BeltCount, 2u);

    for (std::uint16_t Progress = 0; Progress < BeltProgressPerTile; Progress += BeltItemSpacing)
    {
        World.Enqueue(SimCommand::SeedBeltItem(0, 0, Item("magnetite_ore"), Progress));
        World.Enqueue(SimCommand::SeedBeltItem(1, 0, Item("magnetite_ore"), Progress));
    }
    World.Step();
    CHECK_EQ(BeltItemTotal(World), 8u);

    for (int Step = 0; Step < 50; ++Step)
    {
        World.Step();
    }
    CHECK_EQ(BeltItemTotal(World), 8u); // 尽头不吞物品
    const Belt* Last = World.FindBeltAt(1, 0);
    REQUIRE(Last != nullptr);
    CHECK_EQ(static_cast<int>(Last->Count), 4);
    CHECK_EQ(Last->Front().Progress, BeltProgressPerTile);
}

TEST("sim.power_outage")
{
    const std::uint16_t GeneratorDef = Def("generator");
    const std::uint16_t AssemblerDef = Def("assembler");
    const std::uint16_t IronIngot = Item("iron_ingot");
    const std::uint16_t Coal = Item("coal");
    REQUIRE(GeneratorDef != Data::InvalidId);
    REQUIRE(AssemblerDef != Data::InvalidId);
    const std::uint16_t PowerPoleDef = Def("power_pole");
    REQUIRE(PowerPoleDef != Data::InvalidId);

    SimWorld World(55u);
    World.Enqueue(SimCommand::BuildMachine(0, 0, GeneratorDef));
    // 范围供电：三座供电塔覆盖整排组装机（占地 y=0..2，塔放在 y=3）。
    World.Enqueue(SimCommand::BuildMachine(3, 3, PowerPoleDef));
    World.Enqueue(SimCommand::BuildMachine(9, 3, PowerPoleDef));
    World.Enqueue(SimCommand::BuildMachine(15, 3, PowerPoleDef));
    for (int Index = 0; Index < 6; ++Index)
    {
        World.Enqueue(SimCommand::BuildMachine(3 + Index * 3, 0, AssemblerDef, 0,
                                               Recipe("iron_plate")));
    }
    World.Step();
    CHECK_EQ(World.GetStats().MachineCount, 10u);
    CHECK_EQ(World.GetStats().PowerLoadKw, 900);
    CHECK_EQ(World.GetStats().PowerGenerationKw, 0);
    CHECK_EQ(static_cast<int>(World.GetStats().PowerSupplyPercent), 0);

    // 没燃料时全体 NoPower。
    for (int Index = 0; Index < 6; ++Index)
    {
        const Machine* Entity = World.FindMachineAt(3 + Index * 3, 0);
        REQUIRE(Entity != nullptr);
        CHECK_EQ(static_cast<int>(Entity->Status), static_cast<int>(MachineStatus::NoPower));
    }

    // 一台 500 kW 发电机带 6 台 150 kW 组装机 → 55% 供电、55% 速度。
    World.Enqueue(SimCommand::InsertItems(0, 0, Coal, 10));
    for (int Index = 0; Index < 6; ++Index)
    {
        World.Enqueue(SimCommand::InsertItems(3 + Index * 3, 0, IronIngot, 20));
    }
    World.Step();
    CHECK_EQ(World.GetStats().PowerGenerationKw, 500);
    CHECK_EQ(World.GetStats().PowerLoadKw, 900);
    CHECK_EQ(static_cast<int>(World.GetStats().PowerSupplyPercent), 55);
    const Machine* First = World.FindMachineAt(3, 0);
    REQUIRE(First != nullptr);
    CHECK_EQ(static_cast<int>(First->SupplyPercent), 55);
    CHECK_EQ(First->Progress, 55);
    CHECK_EQ(static_cast<int>(First->Status), static_cast<int>(MachineStatus::Running));

    // 第二台发电机 → 1000 kW ≥ 900 kW，恢复到 100%。
    World.Enqueue(SimCommand::BuildMachine(0, 2, GeneratorDef));
    World.Enqueue(SimCommand::InsertItems(0, 2, Coal, 10));
    World.Step();
    CHECK_EQ(World.GetStats().PowerGenerationKw, 1000);
    CHECK_EQ(static_cast<int>(World.GetStats().PowerSupplyPercent), 100);
    CHECK_EQ(static_cast<int>(World.FindMachineAt(3, 0)->SupplyPercent), 100);
    CHECK_EQ(World.FindMachineAt(3, 0)->Progress, 155); // 55 + 100

    // 拆掉两台发电机 → 0% 停机，进度冻结。
    World.Enqueue(SimCommand::RemoveTile(0, 0));
    World.Enqueue(SimCommand::RemoveTile(0, 2));
    World.Step();
    CHECK_EQ(World.GetStats().PowerGenerationKw, 0);
    CHECK_EQ(World.GetStats().PowerLoadKw, 900);
    CHECK_EQ(static_cast<int>(World.GetStats().PowerSupplyPercent), 0);
    const Machine* Stopped = World.FindMachineAt(3, 0);
    REQUIRE(Stopped != nullptr);
    CHECK_EQ(static_cast<int>(Stopped->Status), static_cast<int>(MachineStatus::NoPower));
    const std::int32_t Frozen = Stopped->Progress;
    World.Step();
    CHECK_EQ(World.FindMachineAt(3, 0)->Progress, Frozen);

    CHECK_EQ(World.GetPowerGrid().ComponentCount(), 3u);
}

TEST("sim.inserter")
{
    const std::uint16_t GeneratorDef = Def("generator");
    const std::uint16_t InserterDef = Def("inserter");
    const std::uint16_t ChestDef = Def("chest");
    const std::uint16_t IronPlate = Item("iron_plate");
    REQUIRE(GeneratorDef != Data::InvalidId);
    REQUIRE(InserterDef != Data::InvalidId);
    REQUIRE(ChestDef != Data::InvalidId);

    SimWorld World(77u);
    World.Enqueue(SimCommand::BuildMachine(6, 6, GeneratorDef));
    World.Enqueue(SimCommand::BuildMachine(5, 6, InserterDef, 0)); // 朝北：源(5,5) 目标(5,7)
    World.Enqueue(SimCommand::BuildMachine(5, 7, ChestDef));
    World.Enqueue(SimCommand::BuildMachine(5, 8, Def("power_pole")));
    World.Enqueue(SimCommand::BuildBelt(5, 5, 1, 1));
    World.Step();
    CHECK_EQ(World.GetStats().MachineCount, 4u);
    CHECK_EQ(World.GetStats().BeltCount, 1u);

    World.Enqueue(SimCommand::InsertItems(6, 6, Item("coal"), 10));
    World.Enqueue(SimCommand::SeedBeltItem(5, 5, IronPlate, 500));
    World.Step();
    const Machine* Arm = World.FindMachineAt(5, 6);
    REQUIRE(Arm != nullptr);
    CHECK_EQ(static_cast<int>(Arm->Status), static_cast<int>(MachineStatus::Running));
    CHECK_EQ(Arm->HeldItem, IronPlate);
    CHECK_EQ(static_cast<int>(Arm->SwingPhase), 1);
    CHECK_EQ(World.FindBeltAt(5, 5)->Count, 0); // 带上那件已被取走

    // 5 tick 后放入箱子（0.5 s 一个动作）。
    for (int Step = 0; Step < 5; ++Step)
    {
        World.Step();
    }
    const Machine* Chest = World.FindMachineAt(5, 7);
    REQUIRE(Chest != nullptr);
    CHECK_EQ(static_cast<int>(Chest->StorageCount), 1);
    CHECK_EQ(Chest->Storage[0].ItemId, IronPlate);
    CHECK_EQ(static_cast<int>(Chest->Storage[0].Count), 1);
    Arm = World.FindMachineAt(5, 6);
    REQUIRE(Arm != nullptr);
    CHECK_EQ(Arm->HeldItem, static_cast<std::uint16_t>(Data::InvalidId));
    CHECK_EQ(static_cast<int>(Arm->SwingPhase), 2);

    // 再 5 tick 回到待取。
    for (int Step = 0; Step < 5; ++Step)
    {
        World.Step();
    }
    CHECK_EQ(static_cast<int>(World.FindMachineAt(5, 6)->SwingPhase), 0);

    // 断电：机械臂冻结，不再取料。
    World.Enqueue(SimCommand::RemoveTile(6, 6));
    World.Step();
    CHECK_EQ(static_cast<int>(World.FindMachineAt(5, 6)->Status),
             static_cast<int>(MachineStatus::NoPower));
    World.Enqueue(SimCommand::SeedBeltItem(5, 5, IronPlate, 0));
    World.Step();
    CHECK_EQ(static_cast<int>(World.FindBeltAt(5, 5)->Count), 1);
    CHECK_EQ(World.FindMachineAt(5, 6)->HeldItem, static_cast<std::uint16_t>(Data::InvalidId));
}

TEST("sim.tech_research")
{
    const std::uint16_t GeneratorDef = Def("generator");
    const std::uint16_t LabDef = Def("lab");
    const std::uint16_t ResearchPack = Item("research_pack");
    REQUIRE(GeneratorDef != Data::InvalidId);
    REQUIRE(LabDef != Data::InvalidId);

    SimWorld World(88u);
    World.Enqueue(SimCommand::BuildMachine(0, 0, GeneratorDef));
    World.Enqueue(SimCommand::BuildMachine(3, 0, LabDef));
    World.Step();
    CHECK_EQ(World.GetStats().MachineCount, 2u);

    World.Enqueue(SimCommand::StartResearch(0)); // 电力基础，无前置
    World.Enqueue(SimCommand::StartResearch(3)); // 燃料压制，前置是 0，此时应失败
    World.Step();
    CHECK(OkResult(World, 0));
    CHECK(FailedResult(World, 1));
    CHECK_EQ(static_cast<int>(World.GetTech().CurrentTech), 0);

    World.Enqueue(SimCommand::InsertItems(0, 0, Item("coal"), 10));
    World.Enqueue(SimCommand::InsertItems(3, 0, ResearchPack, 5));
    World.Enqueue(SimCommand::BuildMachine(0, 2, Def("power_pole")));
    World.Step();
    CHECK_EQ(World.FindMachineAt(3, 0)->Status, MachineStatus::Running);

    for (int Step = 0; Step < 39; ++Step)
    {
        World.Step();
    }
    CHECK(World.GetTech().IsResearched(0));
    CHECK_EQ(static_cast<int>(World.GetTech().CurrentTech), static_cast<int>(Data::InvalidId));
    CHECK_EQ(World.GetTech().Points, 0u);

    World.Enqueue(SimCommand::StartResearch(3));
    World.Step();
    CHECK(OkResult(World, 0));
    CHECK_EQ(static_cast<int>(World.GetTech().CurrentTech), 3);

    std::vector<SimEvent> Events;
    World.PollEvents(Events);
    bool bTechCompleted = false;
    for (const SimEvent& Event : Events)
    {
        if (Event.Type == SimEventType::TechCompleted && Event.Id == 0)
        {
            bTechCompleted = true;
        }
    }
    CHECK(bTechCompleted);
}

TEST("sim.commands")
{
    const std::uint16_t FurnaceDef = Def("furnace");
    const std::uint16_t ChestDef = Def("chest");
    REQUIRE(FurnaceDef != Data::InvalidId);
    REQUIRE(ChestDef != Data::InvalidId);

    SimWorld World(101u);

    World.Enqueue(SimCommand::BuildMachine(0, 0, 0x1234u));
    World.Enqueue(SimCommand::BuildMachine(0, 0, Def("belt_t1")));
    World.Enqueue(SimCommand::BuildMachine(0, 0, FurnaceDef, 5));
    World.Enqueue(SimCommand::BuildMachine(2'000'000, 0, FurnaceDef));
    World.Step();
    CHECK(FailedResult(World, 0));
    CHECK(FailedResult(World, 1));
    CHECK(FailedResult(World, 2));
    CHECK(FailedResult(World, 3));
    CHECK_EQ(World.GetStats().MachineCount, 0u);
    CHECK_EQ(World.GetStats().CommandsRejected, 4u);

    // 正常建造 + 重叠/压带拒绝。
    World.Enqueue(SimCommand::BuildMachine(10, 10, FurnaceDef, 0, Recipe("iron_ingot")));
    World.Step();
    CHECK(OkResult(World, 0));
    CHECK(World.FindMachineAt(10, 10) != nullptr);
    CHECK(World.FindMachineAt(11, 11) != nullptr);

    World.Enqueue(SimCommand::BuildMachine(11, 11, FurnaceDef));
    World.Enqueue(SimCommand::BuildBelt(10, 10, 1, 0));
    World.Step();
    CHECK(FailedResult(World, 0));
    CHECK(FailedResult(World, 1));

    World.Enqueue(SimCommand::BuildBelt(20, 20, 4, 0));
    World.Enqueue(SimCommand::BuildBelt(20, 20, 1, 9));
    World.Enqueue(SimCommand::BuildBelt(20, 20, 1, 0));
    World.Step();
    CHECK(FailedResult(World, 0));
    CHECK(FailedResult(World, 1));
    CHECK(OkResult(World, 2));
    CHECK_EQ(World.GetStats().BeltCount, 1u);

    // 设配方：错误工位拒绝；清空配方允许。
    World.Enqueue(SimCommand::SetRecipe(10, 10, Recipe("circuit_board")));
    World.Step();
    CHECK(FailedResult(World, 0));
    World.Enqueue(SimCommand::SetRecipe(10, 10, Data::InvalidId));
    World.Step();
    CHECK(OkResult(World, 0));
    CHECK_EQ(static_cast<int>(World.FindMachineAt(10, 10)->RecipeId),
             static_cast<int>(Data::InvalidId));

    // 箱子存取。
    World.Enqueue(SimCommand::BuildMachine(30, 30, ChestDef));
    World.Step();
    CHECK(OkResult(World, 0));
    World.Enqueue(SimCommand::InsertItems(30, 30, Item("iron_plate"), 100));
    World.Step();
    CHECK(OkResult(World, 0));
    CHECK_EQ(World.LastCommandResults()[0].Value, 100);
    const Machine* Box = World.FindMachineAt(30, 30);
    REQUIRE(Box != nullptr);
    CHECK_EQ(static_cast<int>(Box->StorageCount), 1);
    CHECK_EQ(static_cast<int>(Box->Storage[0].Count), 100);

    World.Enqueue(SimCommand::InsertItems(31, 30, Item("iron_plate"), 1));
    World.Step();
    CHECK(FailedResult(World, 0));

    // 拆除整台机器释放占地。
    World.Enqueue(SimCommand::RemoveTile(10, 10));
    World.Step();
    CHECK(OkResult(World, 0));
    CHECK(World.FindMachineAt(10, 10) == nullptr);
    CHECK(!World.IsTileOccupied(11, 10));
    World.Enqueue(SimCommand::RemoveTile(10, 10));
    World.Step();
    CHECK(FailedResult(World, 0));

    // 快照/恢复。
    const WorldSnapshot Snapshot = World.BuildSnapshot();
    SimWorld Restored(999u);
    CHECK(Restored.ApplySnapshot(Snapshot));
    CHECK_EQ(Restored.Checksum(), World.Checksum());
    CHECK_EQ(Restored.GetStats().MachineCount, World.GetStats().MachineCount);
    CHECK_EQ(Restored.GetStats().BeltCount, World.GetStats().BeltCount);
    CHECK_EQ(Restored.FindMachineAt(30, 30)->Storage[0].Count, 100);

    // 坏快照必须被拒绝，且不改动原世界。
    WorldSnapshot WrongVersion = Snapshot;
    WrongVersion.SimApiVersion = 0;
    const char* VersionError = nullptr;
    CHECK(!Restored.ApplySnapshot(WrongVersion, &VersionError));
    CHECK(VersionError != nullptr);

    WorldSnapshot Broken = Snapshot;
    for (Machine& Entity : Broken.Machines)
    {
        if (Entity.bAlive)
        {
            Entity.DefId = 0x1234u;
            break;
        }
    }
    const std::uint64_t Before = Restored.Checksum();
    const char* Error = nullptr;
    CHECK(!Restored.ApplySnapshot(Broken, &Error));
    CHECK(Error != nullptr);
    CHECK_EQ(Restored.Checksum(), Before);
}

TEST("sim.dropped_items_transient")
{
    SimWorld World(12345u);
    const std::uint16_t IronOre = Item("magnetite_ore");
    const std::uint16_t CopperOre = Item("chalcopyrite_ore");

    // 无效输入被拒。
    CHECK_EQ(World.DropItem(0, 0, Data::InvalidId, 5), InvalidEntityId);
    CHECK_EQ(World.DropItem(0, 0, IronOre, 0), InvalidEntityId);
    CHECK(World.DroppedItems().empty());

    // 丢下 → 同格合并 → 校验和不因此改变（transient）。
    const std::uint64_t ChecksumBefore = World.Checksum();
    const EntityId A = World.DropItem(10, 20, IronOre, 3);
    CHECK(A != InvalidEntityId);
    CHECK_EQ(World.DropItem(10, 20, IronOre, 2), A); // 同格同物合并
    CHECK_EQ(World.DroppedItems().size(), static_cast<std::size_t>(1));
    CHECK_EQ(World.DroppedItems()[0].Count, 5);
    CHECK_EQ(World.Checksum(), ChecksumBefore); // 不进校验和
    const EntityId B = World.DropItem(11, 20, CopperOre, 7);
    CHECK(B != InvalidEntityId && B != A);
    CHECK_EQ(World.DroppedItems().size(), static_cast<std::size_t>(2));

    // 最近掉落物查询。
    CHECK_EQ(World.FindNearestDroppedItem(10, 19, 3), A);
    CHECK_EQ(World.FindNearestDroppedItem(10, 19, 0), InvalidEntityId);
    CHECK_EQ(World.FindNearestDroppedItem(500, 500, 3), InvalidEntityId);

    // 拾取：返回物品/数量并移除；再次拾取失败。
    std::uint16_t OutItem = Data::InvalidId;
    std::uint16_t OutCount = 0;
    CHECK(World.PickUpDroppedItem(A, OutItem, OutCount));
    CHECK_EQ(OutItem, IronOre);
    CHECK_EQ(OutCount, 5);
    CHECK(!World.PickUpDroppedItem(A, OutItem, OutCount));
    CHECK_EQ(World.DroppedItems().size(), static_cast<std::size_t>(1));

    // 快照不携带掉落物；Reset 清空。
    const WorldSnapshot Snap = World.BuildSnapshot();
    SimWorld Restored(999u);
    CHECK(Restored.ApplySnapshot(Snap));
    CHECK(Restored.DroppedItems().empty());
    World.Reset(12345u);
    CHECK(World.DroppedItems().empty());
}

TEST("sim.deterministic_replay")
{
    const std::uint16_t GeneratorDef = Def("generator");
    const std::uint16_t FurnaceDef = Def("furnace");
    const std::uint16_t IronOre = Item("magnetite_ore");
    const std::uint16_t Coal = Item("coal");

    auto Schedule = [&](SimWorld& World, std::uint64_t Tick)
    {
        if (Tick == 1)
        {
            World.Enqueue(SimCommand::BuildMachine(0, 0, GeneratorDef));
            World.Enqueue(SimCommand::BuildMachine(3, 0, FurnaceDef, 0, Recipe("iron_ingot")));
            for (std::int32_t X = 10; X < 15; ++X)
            {
                World.Enqueue(SimCommand::BuildBelt(X, 10, 1, 1));
            }
            World.Enqueue(SimCommand::InsertItems(0, 0, Coal, 50));
            World.Enqueue(SimCommand::InsertItems(3, 0, IronOre, 50));
            for (std::int32_t X = 10; X < 13; ++X)
            {
                World.Enqueue(SimCommand::SeedBeltItem(X, 10, Item("iron_ingot"), 0));
                World.Enqueue(SimCommand::SeedBeltItem(X, 10, Item("iron_ingot"), 300));
            }
        }
        else if (Tick == 50)
        {
            World.Enqueue(SimCommand::RemoveTile(14, 10));
        }
        else if (Tick == 60)
        {
            World.Enqueue(SimCommand::SetRecipe(3, 0, Recipe("copper_ingot")));
        }
    };

    auto Run = [&](SimWorld& World, std::uint64_t FirstTick, std::uint64_t LastTick, int Mode)
    {
        for (std::uint64_t Current = FirstTick; Current <= LastTick; ++Current)
        {
            Schedule(World, Current);
            if (Mode == 0)
            {
                World.Step();
            }
            else if (Mode == 1)
            {
                CHECK_EQ(World.AdvanceMicroseconds(100'000), 1);
            }
            else
            {
                CHECK_EQ(World.AdvanceMicroseconds(33'333), 0);
                CHECK_EQ(World.AdvanceMicroseconds(33'333), 0);
                CHECK_EQ(World.AdvanceMicroseconds(33'333), 0);
                CHECK_EQ(World.AdvanceMicroseconds(1), 1);
            }
        }
    };

    SimWorld A(2026u);
    SimWorld B(2026u);
    SimWorld C(2026u);
    Run(A, 1, 120, 0);
    Run(B, 1, 120, 1);
    Run(C, 1, 120, 2);
    CHECK_EQ(A.Tick(), 120u);
    CHECK_EQ(B.Tick(), 120u);
    CHECK_EQ(C.Tick(), 120u);
    CHECK_EQ(A.Checksum(), B.Checksum());
    CHECK_EQ(A.Checksum(), C.Checksum());

    // 同命令序列、不同帧切分必须逐 tick 一致（用一个新的参考世界，A 已经跑到 120 tick）。
    SimWorld D(2026u);
    SimWorld Reference(2026u);
    for (std::uint64_t Current = 1; Current <= 120; ++Current)
    {
        Schedule(D, Current);
        Schedule(Reference, Current);
        D.AdvanceMicroseconds(100'000);
        Reference.Step();
        CHECK_EQ(D.Checksum(), Reference.Checksum());
    }
    CHECK_EQ(D.Checksum(), A.Checksum());

    // 存档中途恢复后继续跑，结果必须和没存过一样。
    SimWorld E(999u);
    const WorldSnapshot Snapshot = A.BuildSnapshot();
    CHECK(E.ApplySnapshot(Snapshot));
    CHECK_EQ(E.Checksum(), A.Checksum());
    for (std::uint64_t Current = 121; Current <= 200; ++Current)
    {
        Schedule(A, Current);
        Schedule(E, Current);
        A.Step();
        E.Step();
        CHECK_EQ(E.Checksum(), A.Checksum());
    }
}

BENCH("sim")
{
    const std::uint16_t GeneratorDef = Def("generator");
    const std::uint16_t AssemblerDef = Def("assembler");
    const std::uint16_t PoleDef = Def("power_pole");
    const std::uint16_t IronIngot = Item("iron_ingot");
    const std::uint16_t Coal = Item("coal");
    REQUIRE(GeneratorDef != Data::InvalidId);
    REQUIRE(AssemblerDef != Data::InvalidId);
    REQUIRE(PoleDef != Data::InvalidId);

    SimWorld World(20261116u);

    // 1000 台机器：700 组装机（3×3，25×28 密排）+ 240 发电机（3×2，20×12 密排）+ 60 供电塔。
    // 这是规模/确定性基准，不是可玩布局：密排没有留给塔的空位，60 座塔只覆盖发电机区，
    // 因此组装机全部不在范围内（supply=0）。稳态 tick 成本与供电无关，仍可比较。
    constexpr std::int32_t AssemblerColumns = 25;
    constexpr std::int32_t AssemblerRows = 28;
    constexpr std::int32_t GeneratorColumns = 20;
    constexpr std::int32_t GeneratorRows = 12;
    constexpr std::int32_t GeneratorBlockY = AssemblerRows * 3;

    std::int32_t BuiltAssemblers = 0;
    std::int32_t BuiltGenerators = 0;
    for (std::int32_t Index = 0; Index < AssemblerColumns * AssemblerRows; ++Index)
    {
        const std::int32_t X = (Index % AssemblerColumns) * 3;
        const std::int32_t Y = (Index / AssemblerColumns) * 3;
        World.Enqueue(SimCommand::BuildMachine(X, Y, AssemblerDef, 0, Recipe("iron_plate")));
        ++BuiltAssemblers;
    }
    for (std::int32_t Index = 0; Index < GeneratorColumns * GeneratorRows; ++Index)
    {
        const std::int32_t X = (Index % GeneratorColumns) * 3;
        const std::int32_t Y = GeneratorBlockY + (Index / GeneratorColumns) * 2;
        World.Enqueue(SimCommand::BuildMachine(X, Y, GeneratorDef));
        ++BuiltGenerators;
    }
    for (std::int32_t Index = 0; Index < 60; ++Index)
    {
        World.Enqueue(SimCommand::BuildMachine(GeneratorColumns * 3 + Index, GeneratorBlockY, PoleDef));
    }
    REQUIRE(BuiltAssemblers == 700);
    REQUIRE(BuiltGenerators == 240);

    // 2000 格传送带（502×500 闭环，周长 2×(502+500)-4 = 2000）。
    constexpr std::int32_t BeltOriginX = 50000;
    const std::vector<RingTile> Tiles = BuildRingTiles(World, BeltOriginX, 0, 502, 500, 1);
    REQUIRE(Tiles.size() == 2000u);

    // 喂料：700 台组装机各 500 铁锭；240 台发电机各 100 煤。
    for (std::int32_t Index = 0; Index < AssemblerColumns * AssemblerRows; ++Index)
    {
        const std::int32_t X = (Index % AssemblerColumns) * 3;
        const std::int32_t Y = (Index / AssemblerColumns) * 3;
        World.Enqueue(SimCommand::InsertItems(X, Y, IronIngot, 500));
    }
    for (std::int32_t Index = 0; Index < GeneratorColumns * GeneratorRows; ++Index)
    {
        const std::int32_t X = (Index % GeneratorColumns) * 3;
        const std::int32_t Y = GeneratorBlockY + (Index / GeneratorColumns) * 2;
        World.Enqueue(SimCommand::InsertItems(X, Y, Coal, 100));
    }

    // 5000 件物品：2000 格各 2 件 + 前 1000 格再各 1 件。
    for (std::size_t Index = 0; Index < Tiles.size(); ++Index)
    {
        World.Enqueue(SimCommand::SeedBeltItem(Tiles[Index].X, Tiles[Index].Y, IronIngot, 0));
        World.Enqueue(SimCommand::SeedBeltItem(Tiles[Index].X, Tiles[Index].Y, IronIngot, 250));
        if (Index < 1000)
        {
            World.Enqueue(SimCommand::SeedBeltItem(Tiles[Index].X, Tiles[Index].Y, IronIngot, 500));
        }
    }

    const auto BuildStart = std::chrono::steady_clock::now();
    World.Step(); // 一次性应用约 9k 条命令并建电网
    const auto BuildEnd = std::chrono::steady_clock::now();

    const SimStats& SetupStats = World.GetStats();
    CHECK_EQ(SetupStats.MachineCount, 1000u);
    CHECK_EQ(SetupStats.BeltCount, 2000u);
    CHECK_EQ(SetupStats.BeltItemCount, 5000u);
    // 密集基准不追求覆盖率：塔只覆盖发电机区，700 台组装机全部断电（见上方布局说明）。
    CHECK_EQ(static_cast<int>(SetupStats.PowerSupplyPercent), 0);
    CHECK_EQ(SetupStats.PowerComponentCount, 60u);
    if (SetupStats.MachineCount != 1000u || SetupStats.BeltCount != 2000u ||
        SetupStats.BeltItemCount != 5000u)
    {
        std::printf("[sim] bench setup mismatch: machines=%u belts=%u items=%u\n",
                    static_cast<unsigned>(SetupStats.MachineCount),
                    static_cast<unsigned>(SetupStats.BeltCount),
                    static_cast<unsigned>(SetupStats.BeltItemCount));
    }
    std::printf(
        "[sim] bench setup: %d machines (%d assembler / %d generator / 60 pole), %d belt tiles, "
        "%u items, power %d/%d kW, %.1f ms build\n",
        static_cast<int>(SetupStats.MachineCount),
        static_cast<int>(BuiltAssemblers),
        static_cast<int>(BuiltGenerators),
        static_cast<int>(SetupStats.BeltCount),
        static_cast<unsigned>(SetupStats.BeltItemCount),
        static_cast<int>(SetupStats.PowerGenerationKw),
        static_cast<int>(SetupStats.PowerLoadKw),
        std::chrono::duration<double, std::milli>(BuildEnd - BuildStart).count());

    for (int Warmup = 0; Warmup < 100; ++Warmup)
    {
        World.Step();
    }

    constexpr int MeasuredTicks = 1000;
    const auto Start = std::chrono::steady_clock::now();
    for (int Tick = 0; Tick < MeasuredTicks; ++Tick)
    {
        World.Step();
    }
    const auto End = std::chrono::steady_clock::now();
    const double TotalMs = std::chrono::duration<double, std::milli>(End - Start).count();
    const double MsPerTick = TotalMs / static_cast<double>(MeasuredTicks);

    const SimStats& Stats = World.GetStats();
    CHECK_EQ(Stats.BeltItemCount, 5000u);
    std::printf(
        "[sim] bench: %d ticks, %.3f ms total, %.4f ms/tick, %.2f us/tick, "
        "power %d/%d kW, supply %u%%, components %u, transfers %llu, items %u\n",
        MeasuredTicks,
        TotalMs,
        MsPerTick,
        MsPerTick * 1000.0,
        static_cast<int>(Stats.PowerGenerationKw),
        static_cast<int>(Stats.PowerLoadKw),
        static_cast<unsigned>(Stats.PowerSupplyPercent),
        static_cast<unsigned>(Stats.PowerComponentCount),
        static_cast<unsigned long long>(Stats.BeltTransfers),
        static_cast<unsigned>(Stats.BeltItemCount));
    std::printf("[sim] bench: checksum %016llx\n",
                static_cast<unsigned long long>(World.Checksum()));
}
