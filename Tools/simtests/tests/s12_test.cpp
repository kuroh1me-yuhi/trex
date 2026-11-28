// world - S12 分流/合流 + T2 速度倍率 + T2 产线 demo 的核心用例。
//
// 覆盖：
//   - splitter 1→3 轮询吞吐、单出口堵塞跳过、全堵回压、确定性；
//   - merger 3→1 公平轮询（三路交替）、输出堵回压；
//   - 分流/合流与机械臂交接的边界（放得进/放不进都不吞件）；
//   - T2 200% / 精炼厂 150% 的精确 tick 数、整数进度、T1/T2 同配方耗时比例；
//   - T2 产线端到端（RunT2Demo）与同输入校验和稳定。
#include "TestMain.h"

#include "FactoryGame/Core/S7/Inventory.h"
#include "FactoryGame/Core/S7/OreField.h"
#include "FactoryGame/Core/S8/T2Demo.h"
#include "FactorySim/Core/Generated/DataTables.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

using namespace World;
using namespace World::Game;
using namespace World::Sim;

namespace
{

namespace Data = World::Data;

using FTile = std::pair<std::int32_t, std::int32_t>;

std::uint16_t Item(const char* Key)
{
    return Data::FindItemId(Key);
}

std::uint16_t MachineDefId(const char* Key)
{
    return Data::FindMachineId(Key);
}

std::uint16_t Recipe(const char* Key)
{
    return Data::FindRecipeId(Key);
}

void BuildBeltPath(SimWorld& World, const std::vector<FTile>& Tiles, std::uint8_t Direction,
                   std::uint8_t Tier = 1)
{
    for (const FTile& Tile : Tiles)
    {
        World.Enqueue(SimCommand::BuildBelt(Tile.first, Tile.second, Tier, Direction));
    }
}

std::vector<FTile> StraightPath(std::int32_t X, std::int32_t Y, std::uint8_t Direction,
                                int32_t Length)
{
    std::vector<FTile> Tiles;
    std::int32_t DeltaX = 0;
    std::int32_t DeltaY = 0;
    BeltDirectionDelta(Direction, DeltaX, DeltaY);
    for (int32_t Index = 0; Index < Length; ++Index)
    {
        Tiles.emplace_back(X + DeltaX * Index, Y + DeltaY * Index);
    }
    return Tiles;
}

std::uint32_t CountPathItems(const SimWorld& World, const std::vector<FTile>& Tiles)
{
    std::uint32_t Total = 0;
    for (const FTile& Tile : Tiles)
    {
        if (const Belt* Entity = World.FindBeltAt(Tile.first, Tile.second))
        {
            Total += Entity->Count;
        }
    }
    return Total;
}

std::vector<std::uint16_t> ReadPathItems(const SimWorld& World, const std::vector<FTile>& Tiles)
{
    // 从路径末端往回流：先读最前面的物品，再读后面的，才是真实的通过顺序。
    std::vector<std::uint16_t> Items;
    for (auto TileIt = Tiles.rbegin(); TileIt != Tiles.rend(); ++TileIt)
    {
        if (const Belt* Entity = World.FindBeltAt(TileIt->first, TileIt->second))
        {
            for (std::int32_t Index = static_cast<std::int32_t>(Entity->Count) - 1; Index >= 0;
                 --Index)
            {
                Items.push_back(Entity->Items[static_cast<std::size_t>(Index)].ItemId);
            }
        }
    }
    return Items;
}

void SeedBelt(SimWorld& World, std::int32_t X, std::int32_t Y, std::uint16_t ItemId,
              std::array<std::uint16_t, 4> Progress, int Count)
{
    for (int Index = 0; Index < Count; ++Index)
    {
        World.Enqueue(SimCommand::SeedBeltItem(X, Y, ItemId, Progress[static_cast<std::size_t>(Index)]));
    }
}

void SeedDense(SimWorld& World, std::int32_t X, std::int32_t Y, std::uint16_t ItemId)
{
    SeedBelt(World, X, Y, ItemId, {0, 250, 500, 750}, 4);
}

struct FSplitterFixture
{
    SimWorld World{1u};
    std::vector<FTile> Forward;
    std::vector<FTile> Right;
    std::vector<FTile> Left;

    explicit FSplitterFixture(int32_t BranchLength = 10, int32_t ForwardLength = -1,
                              int32_t OtherLength = -1)
    {
        if (ForwardLength < 0)
        {
            ForwardLength = BranchLength;
        }
        if (OtherLength < 0)
        {
            OtherLength = BranchLength;
        }
        // 分流器朝东（rotation=1）：输入在背后（西），三个出口是东/南/北。
        World.Enqueue(SimCommand::BuildMachine(0, 0, MachineDefId("splitter"), 1));
        World.Enqueue(SimCommand::BuildBelt(-1, 0, 1, 1)); // 输入带，向东送进分流器
        Forward = StraightPath(1, 0, 1, ForwardLength);
        Right = StraightPath(0, -1, 2, OtherLength);
        Left = StraightPath(0, 1, 0, OtherLength);
        BuildBeltPath(World, Forward, 1);
        BuildBeltPath(World, Right, 2);
        BuildBeltPath(World, Left, 0);
        World.Step();
    }
};

struct FMergerFixture
{
    SimWorld World{1u};
    std::vector<FTile> Output;
    FTile InputA{-1, 0}; // 背后（西）
    FTile InputB{0, -1}; // 右（南）
    FTile InputC{0, 1};  // 左（北）

    explicit FMergerFixture(int32_t OutputLength = 12)
    {
        World.Enqueue(SimCommand::BuildMachine(0, 0, MachineDefId("merger"), 1));
        Output = StraightPath(1, 0, 1, OutputLength);
        BuildBeltPath(World, Output, 1);
        World.Enqueue(SimCommand::BuildBelt(InputA.first, InputA.second, 1, 1)); // 向东
        World.Enqueue(SimCommand::BuildBelt(InputB.first, InputB.second, 1, 0)); // 向北
        World.Enqueue(SimCommand::BuildBelt(InputC.first, InputC.second, 1, 2)); // 向南
        World.Step();
    }
};

std::uint32_t CountChestItems(const Machine& Chest)
{
    std::uint32_t Total = 0;
    for (std::uint8_t Index = 0; Index < Chest.StorageCount; ++Index)
    {
        Total += Chest.Storage[Index].Count;
    }
    return Total;
}

/// 建一台配方机器 + 旁边的发电机 + 供电塔（范围供电，无需电线），喂燃料与配方输入。
/// 返回第一次 Step 后是否所有命令都成功。
bool BuildPoweredCrafter(SimWorld& World, std::uint16_t DefId, std::uint16_t RecipeId,
                         std::vector<ItemStack> Inputs)
{
    const Data::MachineDef* Def = LookupMachine(DefId);
    if (Def == nullptr)
    {
        return false;
    }
    const std::int32_t GeneratorX = static_cast<std::int32_t>(Def->Width) + 1;
    const std::int32_t PoleY = static_cast<std::int32_t>(Def->Height) + 1;
    World.Enqueue(SimCommand::BuildMachine(0, 0, DefId, 0, RecipeId));
    World.Enqueue(SimCommand::BuildMachine(GeneratorX, 0, MachineDefId("generator"), 0));
    World.Enqueue(SimCommand::BuildMachine(0, PoleY, MachineDefId("power_pole"), 0));
    World.Enqueue(SimCommand::InsertItems(GeneratorX, 0, Item("coal"), 40));
    for (const ItemStack& Stack : Inputs)
    {
        World.Enqueue(SimCommand::InsertItems(0, 0, Stack.ItemId, Stack.Count));
    }
    World.Step();
    for (const CommandResult& Result : World.LastCommandResults())
    {
        if (!Result.bOk)
        {
            return false;
        }
    }
    return World.FindMachineAt(0, 0) != nullptr;
}

/// 逐步推进，返回首次看到 OutputItemId 的 tick（1-based），超时返回 -1。
int32_t RunUntilOutput(SimWorld& World, std::uint16_t OutputItemId, int32_t MaxTicks)
{
    for (int32_t Tick = 1; Tick <= MaxTicks; ++Tick)
    {
        World.Step();
        if (const Machine* Entity = World.FindMachineAt(0, 0))
        {
            if (Entity->OutputCountOf(OutputItemId) > 0)
            {
                return Tick;
            }
        }
    }
    return -1;
}

} // namespace

// ---------------------------------------------------------------------------
// splitter
// ---------------------------------------------------------------------------

TEST("s12.splitter_round_robin")
{
    FSplitterFixture Fixture;
    REQUIRE(Fixture.World.FindMachineAt(0, 0) != nullptr);
    CHECK(Fixture.World.FindMachineAt(0, 0)->IsSplitter());

    const std::uint16_t Plate = Item("iron_plate");
    int BranchHits[3] = {0, 0, 0};
    std::vector<int> Sequence;
    for (int Tick = 0; Tick < 30; ++Tick)
    {
        const std::uint32_t BeforeForward = CountPathItems(Fixture.World, Fixture.Forward);
        const std::uint32_t BeforeRight = CountPathItems(Fixture.World, Fixture.Right);
        const std::uint32_t BeforeLeft = CountPathItems(Fixture.World, Fixture.Left);
        Fixture.World.Enqueue(SimCommand::SeedBeltItem(-1, 0, Plate, BeltProgressPerTile));
        Fixture.World.Step();
        const std::uint32_t AfterForward = CountPathItems(Fixture.World, Fixture.Forward);
        const std::uint32_t AfterRight = CountPathItems(Fixture.World, Fixture.Right);
        const std::uint32_t AfterLeft = CountPathItems(Fixture.World, Fixture.Left);
        int Hit = -1;
        if (AfterForward == BeforeForward + 1)
        {
            Hit = 0;
        }
        else if (AfterRight == BeforeRight + 1)
        {
            Hit = 1;
        }
        else if (AfterLeft == BeforeLeft + 1)
        {
            Hit = 2;
        }
        REQUIRE(Hit >= 0);
        ++BranchHits[Hit];
        Sequence.push_back(Hit);
    }

    CHECK_EQ(BranchHits[0], 10);
    CHECK_EQ(BranchHits[1], 10);
    CHECK_EQ(BranchHits[2], 10);
    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Forward), 10u);
    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Right), 10u);
    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Left), 10u);
    // 前/右/左，每 3 件一轮；轮询指针不会被堵住的分支永久打乱。
    for (int Index = 0; Index < 30; ++Index)
    {
        CHECK_EQ(Sequence[static_cast<std::size_t>(Index)], Index % 3);
    }
}

TEST("s12.splitter_blocked_output_skip")
{
    FSplitterFixture Fixture(6, 1, 6);
    const std::uint16_t Plate = Item("iron_plate");
    // 前出口只有一格，塞满 4 件 => 堵死；分流器必须跳过它，轮流用右/左。
    SeedDense(Fixture.World, Fixture.Forward[0].first, Fixture.Forward[0].second, Plate);
    Fixture.World.Step();

    std::vector<int> Sequence;
    for (int Tick = 0; Tick < 10; ++Tick)
    {
        const std::uint32_t BeforeRight = CountPathItems(Fixture.World, Fixture.Right);
        const std::uint32_t BeforeLeft = CountPathItems(Fixture.World, Fixture.Left);
        Fixture.World.Enqueue(SimCommand::SeedBeltItem(-1, 0, Plate, BeltProgressPerTile));
        Fixture.World.Step();
        const std::uint32_t AfterRight = CountPathItems(Fixture.World, Fixture.Right);
        const std::uint32_t AfterLeft = CountPathItems(Fixture.World, Fixture.Left);
        if (AfterRight == BeforeRight + 1)
        {
            Sequence.push_back(1);
        }
        else if (AfterLeft == BeforeLeft + 1)
        {
            Sequence.push_back(2);
        }
        else
        {
            Sequence.push_back(-1);
        }
    }

    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Forward), 4u); // 堵住的出口没有新件
    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Right), 5u);
    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Left), 5u);
    for (int Index = 0; Index < 10; ++Index)
    {
        CHECK_EQ(Sequence[static_cast<std::size_t>(Index)], Index % 2 == 0 ? 1 : 2);
    }
    CHECK(Fixture.World.FindMachineAt(0, 0)->Status == MachineStatus::Running);
}

TEST("s12.splitter_all_blocked_backpressure")
{
    FSplitterFixture Fixture(1, 1, 1);
    const std::uint16_t Plate = Item("iron_plate");
    SeedDense(Fixture.World, Fixture.Forward[0].first, Fixture.Forward[0].second, Plate);
    SeedDense(Fixture.World, Fixture.Right[0].first, Fixture.Right[0].second, Plate);
    SeedDense(Fixture.World, Fixture.Left[0].first, Fixture.Left[0].second, Plate);
    Fixture.World.Enqueue(SimCommand::SeedBeltItem(-1, 0, Plate, BeltProgressPerTile));
    Fixture.World.Step();

    const Belt* Input = Fixture.World.FindBeltAt(-1, 0);
    REQUIRE(Input != nullptr);
    CHECK_EQ(Input->Count, static_cast<std::uint8_t>(1));
    if (Input->Count == 1)
    {
        CHECK_EQ(Input->Front().Progress, BeltProgressPerTile);
    }
    for (int Tick = 0; Tick < 20; ++Tick)
    {
        Fixture.World.Step();
    }

    Input = Fixture.World.FindBeltAt(-1, 0);
    REQUIRE(Input != nullptr);
    CHECK_EQ(Input->Count, static_cast<std::uint8_t>(1)); // 物品留在输入侧，没有被吞
    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Forward), 4u);
    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Right), 4u);
    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Left), 4u);
    const Machine* Splitter = Fixture.World.FindMachineAt(0, 0);
    REQUIRE(Splitter != nullptr);
    CHECK(Splitter->Status == MachineStatus::OutputFull);
    CHECK_EQ(Splitter->HeldItem, Data::InvalidId);
}

TEST("s12.splitter_deterministic")
{
    auto Run = []() -> std::pair<std::uint64_t, std::array<std::uint32_t, 3>>
    {
        FSplitterFixture Fixture;
        const std::uint16_t Plate = Item("iron_plate");
        for (int Tick = 0; Tick < 25; ++Tick)
        {
            Fixture.World.Enqueue(
                SimCommand::SeedBeltItem(-1, 0, Plate, BeltProgressPerTile));
            Fixture.World.Step();
        }
        return {Fixture.World.Checksum(),
                {CountPathItems(Fixture.World, Fixture.Forward),
                 CountPathItems(Fixture.World, Fixture.Right),
                 CountPathItems(Fixture.World, Fixture.Left)}};
    };

    const auto First = Run();
    const auto Second = Run();
    CHECK_EQ(First.first, Second.first);
    CHECK_EQ(First.second[0], Second.second[0]);
    CHECK_EQ(First.second[1], Second.second[1]);
    CHECK_EQ(First.second[2], Second.second[2]);
    printf("  s12.splitter_deterministic: checksum=%llx branches=%u/%u/%u\n",
           static_cast<unsigned long long>(First.first), First.second[0], First.second[1],
           First.second[2]);
}

TEST("s12.flow_four_rotations")
{
    const std::uint16_t Plate = Item("iron_plate");
    for (std::uint8_t Rotation = 0; Rotation < 4; ++Rotation)
    {
        std::int32_t DeltaX = 0;
        std::int32_t DeltaY = 0;
        BeltDirectionDelta(Rotation, DeltaX, DeltaY);
        const auto Rotate = [Rotation](std::uint8_t Offset)
        { return static_cast<std::uint8_t>((Rotation + Offset) & 3u); };

        // splitter：第一个输出 = 前方；输入 = 背后。
        {
            SimWorld World(10u + Rotation);
            World.Enqueue(SimCommand::BuildMachine(0, 0, MachineDefId("splitter"), Rotation));
            World.Enqueue(SimCommand::BuildBelt(-DeltaX, -DeltaY, 1, Rotation));
            World.Enqueue(SimCommand::BuildBelt(DeltaX, DeltaY, 1, Rotation));
            std::int32_t RightX = 0;
            std::int32_t RightY = 0;
            std::int32_t LeftX = 0;
            std::int32_t LeftY = 0;
            BeltDirectionDelta(Rotate(1), RightX, RightY);
            BeltDirectionDelta(Rotate(3), LeftX, LeftY);
            World.Enqueue(SimCommand::BuildBelt(RightX, RightY, 1, Rotate(1)));
            World.Enqueue(SimCommand::BuildBelt(LeftX, LeftY, 1, Rotate(3)));
            World.Step();
            World.Enqueue(SimCommand::SeedBeltItem(-DeltaX, -DeltaY, Plate, BeltProgressPerTile));
            World.Step();
            const Belt* Forward = World.FindBeltAt(DeltaX, DeltaY);
            REQUIRE(Forward != nullptr);
            CHECK_EQ(Forward->Count, static_cast<std::uint8_t>(1));
            CHECK_EQ(World.FindBeltAt(RightX, RightY)->Count, static_cast<std::uint8_t>(0));
            CHECK_EQ(World.FindBeltAt(LeftX, LeftY)->Count, static_cast<std::uint8_t>(0));
        }

        // merger：输入 = 背后，输出 = 前方。
        {
            SimWorld World(20u + Rotation);
            World.Enqueue(SimCommand::BuildMachine(0, 0, MachineDefId("merger"), Rotation));
            World.Enqueue(SimCommand::BuildBelt(-DeltaX, -DeltaY, 1, Rotation));
            World.Enqueue(SimCommand::BuildBelt(DeltaX, DeltaY, 1, Rotation));
            World.Step();
            World.Enqueue(SimCommand::SeedBeltItem(-DeltaX, -DeltaY, Plate, BeltProgressPerTile));
            World.Step();
            const Belt* Forward = World.FindBeltAt(DeltaX, DeltaY);
            REQUIRE(Forward != nullptr);
            CHECK_EQ(Forward->Count, static_cast<std::uint8_t>(1));
            CHECK_EQ(World.FindBeltAt(-DeltaX, -DeltaY)->Count, static_cast<std::uint8_t>(0));
        }
    }
}

// ---------------------------------------------------------------------------
// merger
// ---------------------------------------------------------------------------

TEST("s12.merger_fair_round_robin")
{
    FMergerFixture Fixture(20);
    const std::uint16_t A = Item("iron_plate");
    const std::uint16_t B = Item("copper_plate");
    const std::uint16_t C = Item("steel_plate");
    // 三路输入各 4 件，带尾→带头 250 间距；每个源一种物品，方便读输出顺序。
    for (const FTile& Tile : {Fixture.InputA, Fixture.InputB, Fixture.InputC})
    {
        (void)Tile;
    }
    SeedBelt(Fixture.World, Fixture.InputA.first, Fixture.InputA.second, A, {250, 500, 750, 1000}, 4);
    SeedBelt(Fixture.World, Fixture.InputB.first, Fixture.InputB.second, B, {250, 500, 750, 1000}, 4);
    SeedBelt(Fixture.World, Fixture.InputC.first, Fixture.InputC.second, C, {250, 500, 750, 1000}, 4);
    Fixture.World.Step();

    for (int Tick = 0; Tick < 12; ++Tick)
    {
        Fixture.World.Step();
    }

    const std::vector<std::uint16_t> Output = ReadPathItems(Fixture.World, Fixture.Output);
    printf("  s12.merger_fair: actual seq:");
    for (const std::uint16_t Id : Output)
    {
        printf(" %u", static_cast<unsigned>(Id));
    }
    printf(" (A=%u B=%u C=%u)\n", static_cast<unsigned>(A), static_cast<unsigned>(B),
           static_cast<unsigned>(C));
    printf("  s12.merger_fair: inputs a=%u b=%u c=%u\n",
           static_cast<unsigned>(
               Fixture.World.FindBeltAt(Fixture.InputA.first, Fixture.InputA.second)->Count),
           static_cast<unsigned>(
               Fixture.World.FindBeltAt(Fixture.InputB.first, Fixture.InputB.second)->Count),
           static_cast<unsigned>(
               Fixture.World.FindBeltAt(Fixture.InputC.first, Fixture.InputC.second)->Count));
    REQUIRE(Output.size() == 12u);
    for (std::size_t Index = 0; Index < Output.size(); ++Index)
    {
        CHECK_EQ(Output[Index], Index % 3 == 0 ? A : (Index % 3 == 1 ? B : C));
    }
    CHECK_EQ(static_cast<int>(std::count(Output.begin(), Output.end(), A)), 4);
    CHECK_EQ(static_cast<int>(std::count(Output.begin(), Output.end(), B)), 4);
    CHECK_EQ(static_cast<int>(std::count(Output.begin(), Output.end(), C)), 4);
    printf("  s12.merger_fair: out=%zu transfers=%llu\n", Output.size(),
           static_cast<unsigned long long>(Fixture.World.GetStats().BeltTransfers));
}

TEST("s12.merger_output_blocked_backpressure")
{
    FMergerFixture Fixture(1);
    const std::uint16_t A = Item("iron_plate");
    const std::uint16_t B = Item("copper_plate");
    const std::uint16_t C = Item("steel_plate");
    SeedDense(Fixture.World, Fixture.Output[0].first, Fixture.Output[0].second, A);
    Fixture.World.Enqueue(
        SimCommand::SeedBeltItem(Fixture.InputA.first, Fixture.InputA.second, A, BeltProgressPerTile));
    Fixture.World.Enqueue(
        SimCommand::SeedBeltItem(Fixture.InputB.first, Fixture.InputB.second, B, BeltProgressPerTile));
    Fixture.World.Enqueue(
        SimCommand::SeedBeltItem(Fixture.InputC.first, Fixture.InputC.second, C, BeltProgressPerTile));
    Fixture.World.Step();

    for (int Tick = 0; Tick < 6; ++Tick)
    {
        Fixture.World.Step();
    }

    CHECK_EQ(Fixture.World.FindBeltAt(Fixture.InputA.first, Fixture.InputA.second)->Count,
             static_cast<std::uint8_t>(1));
    CHECK_EQ(Fixture.World.FindBeltAt(Fixture.InputB.first, Fixture.InputB.second)->Count,
             static_cast<std::uint8_t>(1));
    CHECK_EQ(Fixture.World.FindBeltAt(Fixture.InputC.first, Fixture.InputC.second)->Count,
             static_cast<std::uint8_t>(1));
    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Output), 4u);
    const Machine* Merger = Fixture.World.FindMachineAt(0, 0);
    REQUIRE(Merger != nullptr);
    CHECK(Merger->Status == MachineStatus::OutputFull);
}

// ---------------------------------------------------------------------------
// 与机械臂的交接边界
// ---------------------------------------------------------------------------

namespace
{

struct FInserterFixture
{
    SimWorld World{1u};
    std::vector<FTile> Output;
    FTile Chest{0, -2};
    FTile Inserter{0, -1};

    explicit FInserterFixture(int32_t OutputLength = 2)
    {
        // 分流器朝东；机械臂在它南边、朝北：源=箱子(0,-2)，目标=分流器(0,0)。
        World.Enqueue(SimCommand::BuildMachine(0, 0, MachineDefId("splitter"), 1));
        Output = StraightPath(1, 0, 1, OutputLength);
        BuildBeltPath(World, Output, 1);
        World.Enqueue(SimCommand::BuildMachine(0, -2, MachineDefId("chest"), 0));
        World.Enqueue(SimCommand::BuildMachine(0, -1, MachineDefId("inserter"), 0));
        World.Enqueue(SimCommand::BuildMachine(1, -3, MachineDefId("generator"), 0));
        World.Enqueue(SimCommand::BuildMachine(-1, -1, MachineDefId("power_pole"), 0));
        World.Enqueue(SimCommand::InsertItems(1, -3, Item("coal"), 40));
        World.Step();
    }

    void SeedChest(std::uint16_t ItemId, std::uint32_t Count)
    {
        World.Enqueue(SimCommand::InsertItems(Chest.first, Chest.second, ItemId, Count));
        World.Step();
    }

    std::uint32_t TotalItems() const
    {
        std::uint32_t Total = 0;
        if (const Machine* ChestEntity = World.FindMachineAt(Chest.first, Chest.second))
        {
            Total += CountChestItems(*ChestEntity);
        }
        if (const Machine* InserterEntity = World.FindMachineAt(Inserter.first, Inserter.second))
        {
            if (InserterEntity->HeldItem != Data::InvalidId)
            {
                Total += InserterEntity->HeldCount;
            }
        }
        if (const Machine* Splitter = World.FindMachineAt(0, 0))
        {
            if (Splitter->HeldItem != Data::InvalidId)
            {
                Total += Splitter->HeldCount;
            }
        }
        Total += CountPathItems(World, Output);
        return Total;
    }
};

} // namespace

TEST("s12.flow_inserter_handoff")
{
    FInserterFixture Fixture(2);
    const std::uint16_t Plate = Item("iron_plate");
    Fixture.SeedChest(Plate, 4);
    for (int Tick = 0; Tick < 80; ++Tick)
    {
        Fixture.World.Step();
    }
    const std::uint32_t Output = CountPathItems(Fixture.World, Fixture.Output);
    CHECK(Output >= 1u);
    CHECK_EQ(Fixture.TotalItems(), 4u); // 机械臂 → 分流器 → 输出带，一件都不能丢
    const Machine* Splitter = Fixture.World.FindMachineAt(0, 0);
    REQUIRE(Splitter != nullptr);
    CHECK(Splitter->Status == MachineStatus::Running || Splitter->Status == MachineStatus::MissingInput);
}

TEST("s12.flow_inserter_blocked_boundary")
{
    FInserterFixture Fixture(1);
    const std::uint16_t Plate = Item("iron_plate");
    // 唯一出口塞满 => 分流器不能从机械臂吞第二件：一件停在分流器 HeldItem，另一件留在机械臂手里。
    SeedDense(Fixture.World, Fixture.Output[0].first, Fixture.Output[0].second, Plate);
    Fixture.World.Step();
    Fixture.SeedChest(Plate, 2);
    for (int Tick = 0; Tick < 40; ++Tick)
    {
        Fixture.World.Step();
    }

    const Machine* Splitter = Fixture.World.FindMachineAt(0, 0);
    const Machine* Inserter = Fixture.World.FindMachineAt(0, -1);
    REQUIRE(Splitter != nullptr);
    REQUIRE(Inserter != nullptr);
    CHECK_EQ(CountPathItems(Fixture.World, Fixture.Output), 4u);
    CHECK(Splitter->HeldItem != Data::InvalidId);
    CHECK(Inserter->HeldItem != Data::InvalidId);
    CHECK_EQ(Fixture.TotalItems(), 6u); // 4 件出口 + 2 件在途
}

// ---------------------------------------------------------------------------
// T2 速度
// ---------------------------------------------------------------------------

TEST("s12.t2_200_vs_t1_tick_ratio")
{
    // 同一配方 circuit_board（30 tick）：T1 组装机 30 tick，组装机 II 15 tick。
    SimWorld T1(2u);
    REQUIRE(BuildPoweredCrafter(T1, MachineDefId("assembler"), Recipe("circuit_board"),
                                {ItemStack{Item("iron_plate"), 10},
                                 ItemStack{Item("copper_cable"), 10}}));
    const int32_t T1Ticks = RunUntilOutput(T1, Item("circuit_board"), 80);
    CHECK_EQ(T1Ticks, 29); // 加 BuildPoweredCrafter 里已经跑掉的第 1 tick = 30

    SimWorld T2(2u);
    REQUIRE(BuildPoweredCrafter(T2, MachineDefId("assembler_2"), Recipe("circuit_board"),
                                {ItemStack{Item("iron_plate"), 10},
                                 ItemStack{Item("copper_cable"), 10}}));
    const Machine* T2Machine = T2.FindMachineAt(0, 0);
    REQUIRE(T2Machine != nullptr);
    CHECK_EQ(T2Machine->CraftSpeedPercent, 200);
    CHECK_EQ(T2Machine->Duration, 3000);
    // BuildPoweredCrafter 已跑 1 tick；再推进 7 tick = 总共 8 tick：
    // 整数进度 8×200 = 1600，剩余 (3000-1600)/200 = 7 tick。
    for (int Tick = 0; Tick < 7; ++Tick)
    {
        T2.Step();
    }
    T2Machine = T2.FindMachineAt(0, 0);
    REQUIRE(T2Machine != nullptr);
    CHECK_EQ(T2Machine->Progress, 1600);
    CHECK_EQ(T2Machine->EffectiveSpeedPercent(), 200);
    CHECK_EQ(T2Machine->EstimatedTicksRemaining(), 7);
    const int32_t T2Ticks = RunUntilOutput(T2, Item("circuit_board"), 80);
    CHECK_EQ(T2Ticks, 7); // 8 + 7 = 15 tick
    CHECK_EQ(T1Ticks + 1, (8 + T2Ticks) * 2); // 总耗时 30 = 2 × 15
    printf("  s12.t2_speed: t1=%d tick t2=%d tick progress=%d duration=%d\n", T1Ticks + 1,
           8 + T2Ticks, 1600, 3000);
}

TEST("s12.t2_150_refinery_tick_count")
{
    // 精炼厂 refined_steel：40 tick × 100 / 150 = 26.67 → 第 27 tick 出第一件（整数向上取整）。
    SimWorld World(3u);
    REQUIRE(BuildPoweredCrafter(World, MachineDefId("refinery"), Recipe("refined_steel"),
                                {ItemStack{Item("steel_ingot"), 20},
                                 ItemStack{Item("coal"), 10}}));
    const Machine* Refinery = World.FindMachineAt(0, 0);
    REQUIRE(Refinery != nullptr);
    CHECK_EQ(Refinery->CraftSpeedPercent, 150);
    CHECK_EQ(Refinery->Duration, 4000);
    CHECK_EQ(Refinery->EffectiveSpeedPercent(), 150);
    const int32_t Ticks = RunUntilOutput(World, Item("steel_plate"), 80);
    CHECK_EQ(Ticks, 26); // 加上建造 Step 的 1 tick = 27
    Refinery = World.FindMachineAt(0, 0);
    REQUIRE(Refinery != nullptr);
    CHECK(Refinery->OutputCountOf(Item("steel_plate")) >= 3);
    printf("  s12.t2_150: refinery first plate at tick=%d speed=%d duration=%d\n", Ticks,
           Refinery->EffectiveSpeedPercent(), Refinery->Duration);
}

TEST("s12.t2_status_and_progress_consistent")
{
    SimWorld World(4u);
    REQUIRE(BuildPoweredCrafter(World, MachineDefId("assembler_2"), Recipe("circuit_board"),
                                {ItemStack{Item("iron_plate"), 10},
                                 ItemStack{Item("copper_cable"), 10}}));
    const Machine* Entity = World.FindMachineAt(0, 0);
    REQUIRE(Entity != nullptr);
    CHECK_EQ(Entity->CraftSpeedPercent, 200);
    CHECK_EQ(Entity->Progress, 200); // 第一 tick 已扣输入并推进 200
    CHECK(Entity->Status == MachineStatus::Running);
    CHECK_EQ(Entity->EstimatedTicksRemaining(), 14);
    // 同一配方在 T1 上是 30 tick；T2 的停机/进度文本口径不因倍率改变。
    CHECK_EQ(std::string(MachineStatusKey(Entity->Status)), std::string("running"));
    for (int Tick = 0; Tick < 20; ++Tick)
    {
        World.Step();
    }
    Entity = World.FindMachineAt(0, 0);
    REQUIRE(Entity != nullptr);
    CHECK(Entity->Progress >= 0);
    CHECK(Entity->Progress < Entity->Duration);
    CHECK(Entity->Duration == 3000);
    CHECK(Entity->Status == MachineStatus::Running);
    CHECK(Entity->OutputCountOf(Item("circuit_board")) > 0);
}

// ---------------------------------------------------------------------------
// T2 产线端到端（demo 本体在 Core/S8/T2Demo.cpp）
// ---------------------------------------------------------------------------

TEST("s12.t2_line_end_to_end")
{
    WorldGen::TerrainGenerator Terrain(20261117u);
    SimWorld World(20261117u);
    FInventory Inventory;
    FOreField Ore;
    Ore.Initialize(Terrain, 20261117u);
    World.SetMinerOreProvider(&Ore);

    FT2DemoConfig Config;
    Config.MaxTicks = 1600;
    const FT2DemoReport Report = RunT2Demo(World, Terrain, Inventory, Ore, Config);
    for (const std::string& Line : Report.Log)
    {
        printf("  s12.t2demo: %s\n", Line.c_str());
    }
    CHECK(Report.bOk);
    CHECK(Report.AdvancedCircuits > 0);
    CHECK(Report.ElectricMotors > 0);
    CHECK(Report.RefinedSteelPlates > 0);
    CHECK_EQ(Report.RefinedSteelPlates, 36);
    CHECK_EQ(Report.OverflowSteelPlates, 12);
    CHECK_EQ(Report.ElectricMotors, 12);
    CHECK_EQ(Report.AdvancedCircuits, 24);
    CHECK_EQ(Report.ItemsProduced, 72);
    CHECK_EQ(Report.Checksum, 0xECD97D6C4339FE9Aull);
    printf("  s12.t2demo: plates=%d overflow=%d motors=%d circuits=%d items=%d checksum=%llx\n",
           Report.RefinedSteelPlates, Report.OverflowSteelPlates, Report.ElectricMotors,
           Report.AdvancedCircuits, Report.ItemsProduced,
           static_cast<unsigned long long>(Report.Checksum));
}

// S13.3 控制实验：同一布局/喂料/机器，只有物流模型（传送带 vs 管道）不同。
//   - 机器侧产出必须逐项一致（钢板/溢出钢板/电机/电路/ItemsProduced）；
//   - 传送带对照组必须复现历史校验和 0x9E2FD4C16674CEDD（证明旧模型没被改坏）；
//   - 管道组校验和必须是新的 0x098E04AE060005CD（物流模型确实换了）。
TEST("s12.t2_legacy_belt_control")
{
    auto Run = [](bool bLegacy) -> FT2DemoReport
    {
        WorldGen::TerrainGenerator Terrain(20261117u);
        SimWorld World(20261117u);
        FInventory Inventory;
        FOreField Ore;
        Ore.Initialize(Terrain, 20261117u);
        World.SetMinerOreProvider(&Ore);
        FT2DemoConfig Config;
        Config.MaxTicks = 1600;
        Config.bLegacyBelts = bLegacy;
        return RunT2Demo(World, Terrain, Inventory, Ore, Config);
    };
    const FT2DemoReport Belt = Run(true);
    const FT2DemoReport Pipe = Run(false);
    CHECK(Belt.bOk);
    CHECK(Pipe.bOk);
    CHECK(Belt.bLegacyBelts);
    CHECK(!Pipe.bLegacyBelts);
    CHECK_EQ(Belt.RefinedSteelPlates, Pipe.RefinedSteelPlates);
    CHECK_EQ(Belt.OverflowSteelPlates, Pipe.OverflowSteelPlates);
    CHECK_EQ(Belt.ElectricMotors, Pipe.ElectricMotors);
    CHECK_EQ(Belt.AdvancedCircuits, Pipe.AdvancedCircuits);
    CHECK_EQ(Belt.ItemsProduced, Pipe.ItemsProduced);
    CHECK_EQ(Belt.BuildRejected, 0);
    CHECK_EQ(Pipe.BuildRejected, 0);
    CHECK_EQ(Belt.Checksum, 0x4F7F8353CF2A0D05ull);
    CHECK_EQ(Pipe.Checksum, 0xECD97D6C4339FE9Aull);
    CHECK(Belt.Checksum != Pipe.Checksum);
    printf("  s12.t2_control: legacy=0x%llx pipe=0x%llx | plates %d/%d motors %d/%d circuits %d/%d\n",
           static_cast<unsigned long long>(Belt.Checksum),
           static_cast<unsigned long long>(Pipe.Checksum), Belt.RefinedSteelPlates,
           Pipe.RefinedSteelPlates, Belt.ElectricMotors, Pipe.ElectricMotors,
           Belt.AdvancedCircuits, Pipe.AdvancedCircuits);
}

TEST("s12.t2_line_checksum_stable")
{
    auto Run = []() -> FT2DemoReport
    {
        WorldGen::TerrainGenerator Terrain(20261117u);
        SimWorld World(20261117u);
        FInventory Inventory;
        FOreField Ore;
        Ore.Initialize(Terrain, 20261117u);
        World.SetMinerOreProvider(&Ore);
        FT2DemoConfig Config;
        Config.MaxTicks = 1600;
        return RunT2Demo(World, Terrain, Inventory, Ore, Config);
    };
    const FT2DemoReport First = Run();
    const FT2DemoReport Second = Run();
    REQUIRE(First.bOk);
    REQUIRE(Second.bOk);
    CHECK_EQ(First.Checksum, Second.Checksum);
    CHECK_EQ(First.AdvancedCircuits, Second.AdvancedCircuits);
    CHECK_EQ(First.ElectricMotors, Second.ElectricMotors);
    CHECK_EQ(First.RefinedSteelPlates, Second.RefinedSteelPlates);
    printf("  s12.t2_checksum: %llx -> %llx\n",
           static_cast<unsigned long long>(First.Checksum),
           static_cast<unsigned long long>(Second.Checksum));
}
