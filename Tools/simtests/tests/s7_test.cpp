// world - S7 核心单元测试（建造 / 幽灵 / 拆除 / 背包 / 采矿 / 电网 / 产线 demo）。
//
// 这些测试跑在 MinGW + CTest 下（见 Tools/simtests/CMakeLists.txt），
// 覆盖 Source/FactoryGame/Core/S7 的全部引擎无关逻辑；UE 侧的
// （S43：-run=S7SelfTest 入口已删）
#include "TestMain.h"

#include "FactoryGame/Core/S7/BuildSystem.h"
#include "FactoryGame/Core/S7/Inventory.h"
#include "FactoryGame/Core/S7/OreField.h"
#include "FactoryGame/Core/S7/PowerOverlayModel.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <cmath>
#include <cstdio>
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
        // S7 的矿脉系统通过 S3 的接口钩子接管采矿机产出（S3 默认不装 = 无限产出）。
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

/// 在原点附近找一块压矿的地，返回脚点。
FOreSpot FindSpot(FOreField& Ore, int32_t Radius = 2)
{
    return Ore.FindMinerSpot(0, 0, Radius);
}

void GiveMaterials(FInventory& Inventory)
{
    Inventory.Clear();
    Inventory.AddItem(Data::FindItemId("iron_plate"), 100);
    Inventory.AddItem(Data::FindItemId("iron_gear"), 100);
    Inventory.AddItem(Data::FindItemId("copper_cable"), 100);
    Inventory.AddItem(Data::FindItemId("stone"), 100);
    Inventory.AddItem(Data::FindItemId("coal"), 500);
}

/// 造一个「发电机 + 电线杆」的供电小电网，放在 (X,Y) 为电线杆、发电机在其右侧。
bool BuildPowerPoleAndGenerator(FBuildSystem& Builder, std::int32_t PoleX, std::int32_t PoleY)
{
    const FBuildDef* PoleDef = Def("power_pole");
    const FBuildDef* GeneratorDef = Def("generator");
    if (PoleDef == nullptr || GeneratorDef == nullptr)
    {
        return false;
    }
    if (!Builder.BuildWith(PoleX, PoleY, 0, PoleDef, true).bOk)
    {
        return false;
    }
    if (!Builder.BuildWith(PoleX + 1, PoleY, 0, GeneratorDef, true).bOk)
    {
        return false;
    }
    std::string Error;
    return Builder.InsertAt(PoleX + 1, PoleY, Data::FindItemId("coal"), 200, &Error);
}

/// 找一块海洋地块（按 4 格步长向外搜，够用即可）。
bool FindOceanTile(const WorldGen::TerrainGenerator& Terrain, std::int32_t& OutX, std::int32_t& OutY)
{
    for (std::int32_t Radius = 8; Radius <= 800; Radius += 8)
    {
        for (std::int32_t Step = 0; Step < 8; ++Step)
        {
            static const std::int32_t DirX[8] = {1, 1, 0, -1, -1, -1, 0, 1};
            static const std::int32_t DirY[8] = {0, 1, 1, 1, 0, -1, -1, -1};
            const std::int32_t X = DirX[Step] * Radius;
            const std::int32_t Y = DirY[Step] * Radius;
            if (!WorldGen::IsLandBiome(Terrain.SampleBiomeWeights(X, Y).Dominant()))
            {
                OutX = X;
                OutY = Y;
                return true;
            }
        }
    }
    return false;
}

} // namespace

// ---------------------------------------------------------------------------
// 背包
// ---------------------------------------------------------------------------

TEST("s7.inventory_basics")
{
    CHECK_EQ(InventoryTotalSlots, 50);
    CHECK_EQ(InventoryHotbarSlots, 10);
    CHECK_EQ(InventoryBackpackSlots, 40);

    FInventory Inventory;
    const std::uint16_t Plate = Data::FindItemId("iron_plate"); // StackSize 100
    CHECK(Plate != Data::InvalidId);

    CHECK_EQ(Inventory.AddItem(Plate, 40), 40);
    CHECK_EQ(Inventory.CountOf(Plate), 40);
    CHECK_EQ(Inventory.GetSlot(0).ItemId, Plate);
    CHECK_EQ(Inventory.GetSlot(0).Count, 40);

    CHECK_EQ(Inventory.AddItem(Plate, 90), 90); // 60 补满第一格，30 进第二格
    CHECK_EQ(Inventory.CountOf(Plate), 130);
    CHECK_EQ(Inventory.GetSlot(0).Count, 100);
    CHECK_EQ(Inventory.GetSlot(1).Count, 30);

    // S25：50 格 × 100 = 5000 上限；多加的部分要被拒绝而不是溢出。
    CHECK_EQ(Inventory.AddItem(Plate, 5000), 4870);
    CHECK_EQ(Inventory.CountOf(Plate), 5000);
    CHECK_EQ(Inventory.UsedSlotCount(), 50);

    CHECK_EQ(Inventory.RemoveItem(Plate, 111), 111);
    CHECK_EQ(Inventory.CountOf(Plate), 4889);

    // 未知物品/非法数量不改变状态。
    CHECK_EQ(Inventory.AddItem(Data::InvalidId, 5), 0);
    CHECK_EQ(Inventory.AddItem(Plate, 0), 0);
    CHECK_EQ(Inventory.RemoveItem(Plate, -3), 0);
}

TEST("s7.inventory_interaction")
{
    FInventory Inventory;
    const std::uint16_t Ore = Data::FindItemId("magnetite_ore");     // 50
    const std::uint16_t Gear = Data::FindItemId("iron_gear");   // 100

    Inventory.AddItem(Ore, 50);
    Inventory.AddItem(Gear, 30);

    // 左键拿起整格。
    FInvResult Result = Inventory.PickUpAll(0);
    CHECK(Result.bOk);
    CHECK_EQ(Result.Moved, 50);
    CHECK(Inventory.GetSlot(0).IsEmpty());
    CHECK_EQ(Inventory.GetCursorStack().Count, 50);
    CHECK(!Inventory.PickUpAll(1).bOk); // 光标非空

    // 放下：合并到同类堆（第 2 格是齿轮，不同物品 → 不允许右键放 1 件）。
    CHECK(!Inventory.PlaceCursor(1, /*bOne=*/true).bOk);
    // 整堆放：与不同物品交换。
    Result = Inventory.PlaceCursor(1, false);
    CHECK(Result.bOk);
    CHECK_EQ(Inventory.GetSlot(1).ItemId, Ore);
    CHECK_EQ(Inventory.GetCursorStack().ItemId, Gear);
    CHECK_EQ(Inventory.GetCursorStack().Count, 30);

    Inventory.ReturnCursorToInventory();
    CHECK(!Inventory.HasCursor());

    // 右键分半：向上取整。
    Inventory.Clear();
    Inventory.AddItem(Ore, 31);
    Result = Inventory.PickUpHalf(0);
    CHECK(Result.bOk);
    CHECK_EQ(Inventory.GetCursorStack().Count, 16);
    CHECK_EQ(Inventory.GetSlot(0).Count, 15);

    // Shift 快速移动：快捷栏 → 背包。
    Inventory.Clear();
    Inventory.AddItem(Gear, 40);
    CHECK(Inventory.IsHotbarSlot(0));
    Result = Inventory.QuickMove(0);
    CHECK(Result.bOk);
    CHECK_EQ(Result.Moved, 40);
    CHECK(Inventory.GetSlot(0).IsEmpty());
    CHECK(Inventory.IsBackpackSlot(InventoryHotbarSlots));
    CHECK_EQ(Inventory.GetSlot(InventoryHotbarSlots).Count, 40);

    // 背包 → 快捷栏。
    Result = Inventory.QuickMove(InventoryHotbarSlots);
    CHECK(Result.bOk);
    CHECK_EQ(Inventory.GetSlot(0).Count, 40);

    // 拖拽移动：0 → 5；再拖到不同物品格交换。
    Result = Inventory.DropOn(0, 5);
    CHECK(Result.bOk);
    CHECK_EQ(Inventory.GetSlot(5).Count, 40);
    CHECK(Inventory.GetSlot(0).IsEmpty());

    Inventory.Clear();
    Inventory.SetSlot(0, Gear, 10);
    Inventory.SetSlot(3, Ore, 7);
    Result = Inventory.DropOn(0, 3);
    CHECK(Result.bOk);
    CHECK_EQ(Inventory.GetSlot(3).ItemId, Gear);
    CHECK_EQ(Inventory.GetSlot(0).ItemId, Ore);
}

TEST("s7.inventory_costs_and_packing")
{
    FInventory Inventory;
    const std::uint16_t Plate = Data::FindItemId("iron_plate");
    const std::uint16_t Gear = Data::FindItemId("iron_gear");
    Inventory.AddItem(Plate, 10);
    Inventory.AddItem(Gear, 4);

    const Sim::ItemStack Cost[] = {Sim::ItemStack{Plate, 6}, Sim::ItemStack{Gear, 5}};
    const std::span<const Sim::ItemStack> CostSpan(Cost, 2);

    std::vector<Sim::ItemStack> Missing;
    CHECK(!Inventory.HasCosts(CostSpan, &Missing));
    REQUIRE(Missing.size() == 1);
    CHECK_EQ(Missing[0].ItemId, Gear);
    CHECK_EQ(Missing[0].Count, 1);
    CHECK(!Inventory.ConsumeCosts(CostSpan)); // 不够时不能扣一部分
    CHECK_EQ(Inventory.CountOf(Plate), 10);

    const Sim::ItemStack Affordable[] = {Sim::ItemStack{Plate, 6}, Sim::ItemStack{Gear, 4}};
    CHECK(Inventory.ConsumeCosts(std::span<const Sim::ItemStack>(Affordable, 2)));
    CHECK_EQ(Inventory.CountOf(Plate), 4);
    CHECK_EQ(Inventory.CountOf(Gear), 0);

    // 紧凑存档：空格被跳过，SlotCount = 非空格数；AUR1 固定 18 格上限。
    std::array<Sim::ItemStack, InventorySaveSlots> Packed{};
    CHECK_EQ(Inventory.PackInto(Packed), 1);
    CHECK_EQ(Packed[0].ItemId, Plate);
    CHECK_EQ(Packed[0].Count, 4);

    FInventory Restored;
    Restored.UnpackFrom(Packed, 1);
    CHECK_EQ(Restored.CountOf(Plate), 4);
    CHECK_EQ(Restored.UsedSlotCount(), 1);
}

// ---------------------------------------------------------------------------
// 采矿（S2 矿脉 → S3 采矿机）
// ---------------------------------------------------------------------------

TEST("s7.ore_field_generation")
{
    FTestWorld Fixture;
    CHECK(Fixture.Ore.IsInitialized());

    const FOreSpot Spot = FindSpot(Fixture.Ore);
    CHECK(Spot.bFound);
    printf("  ore spot=(%d,%d) type=%s tiles=%d reserve=%d chunks=%d\n", Spot.X, Spot.Y,
           std::string(WorldGen::OreTypeKey(Spot.Type)).c_str(), Spot.OreTiles, Spot.Reserve,
           Fixture.Ore.GetCachedChunkCount());

    // 脚点矩形的主导矿种 = 采矿机产物；按「可采矿种」统计（主矿+重合+伴生），矩形里真有可采储量。
    WorldGen::OreType Type = WorldGen::OreType::Magnetite;
    std::int32_t OreTiles = 0;
    CHECK(Fixture.Ore.DominantOreInRect(Spot.X, Spot.Y, 2, 2, Type, &OreTiles));
    CHECK(OreTiles == Spot.OreTiles);
    CHECK(Type == Spot.Type);
    CHECK(Spot.Reserve > 0);
    CHECK(Fixture.Ore.GetMinableReserveInRect(Spot.X, Spot.Y, 2, 2, Type) > 0);

    // 同种子同坐标 = 同矿种（确定性）。
    FOreField Second;
    WorldGen::TerrainGenerator SameSeed(TestSeed);
    Second.Initialize(SameSeed, TestSeed);
    WorldGen::OreType TypeAgain = WorldGen::OreType::Magnetite;
    CHECK(Second.DominantOreInRect(Spot.X, Spot.Y, 2, 2, TypeAgain, nullptr));
    CHECK(TypeAgain == Type);

    // 海洋地块（如果找得到）不应该有矿。
    std::int32_t OceanX = 0;
    std::int32_t OceanY = 0;
    if (FindOceanTile(Fixture.Terrain, OceanX, OceanY))
    {
        WorldGen::OreType OceanType = WorldGen::OreType::Magnetite;
        printf("  ocean sample=(%d,%d)\n", OceanX, OceanY);
        CHECK(!Fixture.Ore.TryGetOreAt(OceanX, OceanY, OceanType, nullptr));
    }
}

TEST("s7.miner_consumes_vein")
{
    FTestWorld Fixture;
    GiveMaterials(Fixture.Inventory);
    FBuildSystem Builder = Fixture.MakeBuilder();

    const FOreSpot Spot = FindSpot(Fixture.Ore);
    REQUIRE(Spot.bFound);

    const FBuildDef* MinerDef = Def("miner");
    REQUIRE(MinerDef != nullptr);
    const FBuildOutcome Built = Builder.BuildWith(Spot.X, Spot.Y, 0, MinerDef, true);
    CHECK(Built.bOk);

    // 采矿机产物 = 脚下矿种。
    const Sim::Machine* Miner = Fixture.World.FindMachineAt(Spot.X, Spot.Y);
    REQUIRE(Miner != nullptr);
    CHECK(Miner->IsMiner());
    CHECK_EQ(Miner->OutputItemId, WorldGen::OreItemId(Spot.Type));

    CHECK(BuildPowerPoleAndGenerator(Builder, Spot.X + 3, Spot.Y));
    Fixture.World.Step(); // 让电网算一次
    Miner = Fixture.World.FindMachineAt(Spot.X, Spot.Y);
    REQUIRE(Miner != nullptr);
    CHECK(Miner->SupplyPercent > 0);

    const std::int64_t Before = Fixture.Ore.GetTotalExtracted();
    for (int32_t Tick = 0; Tick < 40; ++Tick)
    {
        Fixture.World.Step();
    }
    CHECK(Fixture.Ore.GetTotalExtracted() > Before);
    printf("  miner produced, ore extracted=%lld\n",
           static_cast<long long>(Fixture.Ore.GetTotalExtracted()));

    // 矿脉不可抽干：反复采也不减少储量、不计耗尽，采矿机持续运转（不会停在 MissingInput）。
    Miner = Fixture.World.FindMachineAt(Spot.X, Spot.Y);
    REQUIRE(Miner != nullptr);
    const std::int32_t ReserveBefore = Fixture.Ore.GetMinableReserveInRect(Spot.X, Spot.Y, 2, 2, Spot.Type);
    const std::int64_t MinedBefore = Fixture.Ore.GetTotalExtracted();
    int32_t Successes = 0;
    for (int32_t Guard = 0; Guard < 5000; ++Guard)
    {
        Successes += Fixture.Ore.ConsumeMinerOre(*Miner) ? 1 : 0;
    }
    CHECK_EQ(Successes, 5000);
    CHECK_EQ(Fixture.Ore.GetMinableReserveInRect(Spot.X, Spot.Y, 2, 2, Spot.Type), ReserveBefore);
    CHECK_EQ(Fixture.Ore.GetTotalExtracted(), MinedBefore + 5000);
    CHECK_EQ(Fixture.Ore.GetDepletedVeinCount(), 0);
    for (int32_t Tick = 0; Tick < 60; ++Tick)
    {
        Fixture.World.Step();
    }
    CHECK(Fixture.Ore.GetTotalExtracted() > MinedBefore + 5000);
    Miner = Fixture.World.FindMachineAt(Spot.X, Spot.Y);
    REQUIRE(Miner != nullptr);
    CHECK(Miner->Status != Sim::MachineStatus::MissingInput);
}

namespace
{

/// 测试用采矿机：ConsumeMinerOre 只读 Kind / 脚点 / 尺寸 / 产物，其余字段不需要。
Sim::Machine MakeTestMiner(std::int32_t X, std::int32_t Y, std::int32_t Width, std::int32_t Height,
                           WorldGen::OreType Type)
{
    Sim::Machine Miner;
    Miner.Kind = Data::MachineKind::Miner;
    Miner.X = X;
    Miner.Y = Y;
    Miner.Width = static_cast<std::uint8_t>(Width);
    Miner.Height = static_cast<std::uint8_t>(Height);
    Miner.OutputItemId = WorldGen::OreItemId(Type);
    return Miner;
}

/// 地块 (X,Y) 上是否有覆盖它的同种主矿脉（不算伴生矿）。
bool HasMainVeinOfType(const FOreField& Ore, std::int32_t X, std::int32_t Y, WorldGen::OreType Type)
{
    const WorldGen::ChunkOres* Chunk = Ore.EnsureChunk(WorldGen::WorldTileToChunk(X, Y));
    if (Chunk == nullptr)
    {
        return false;
    }
    const std::int32_t LocalX = static_cast<std::int32_t>(WorldGen::FloorMod(X, WorldGen::ChunkSizeTiles));
    const std::int32_t LocalY = static_cast<std::int32_t>(WorldGen::FloorMod(Y, WorldGen::ChunkSizeTiles));
    const std::uint16_t Tile = WorldGen::LocalTileIndex(LocalX, LocalY);
    for (const WorldGen::OreVein& Vein : Chunk->Veins)
    {
        if (Vein.Type == Type && Vein.CoversMainTile(Tile))
        {
            return true;
        }
    }
    return false;
}

} // namespace

TEST("s7.companion_ore_is_minable_as_byproduct")
{
    // 清单第 4 项：伴生矿可以被采矿机采出，但是副产——只在脚点上没有该矿种主矿时才出。
    FTestWorld Fixture;
    bool bFound = false;
    std::int32_t FoundX = 0;
    std::int32_t FoundY = 0;
    WorldGen::OreType FoundType = WorldGen::OreType::Magnetite;
    for (std::int32_t Y = -48; Y <= 48 && !bFound; ++Y)
    {
        for (std::int32_t X = -48; X <= 48 && !bFound; ++X)
        {
            WorldGen::OreType Dominant = WorldGen::OreType::Magnetite;
            std::int32_t Tiles = 0;
            if (!Fixture.Ore.DominantOreInRect(X, Y, 2, 2, Dominant, &Tiles) || Tiles <= 0)
            {
                continue;
            }
            // 脚点内没有任何该矿种的主矿（只剩伴生矿）。
            bool bAnyMain = false;
            for (std::int32_t OffsetY = 0; OffsetY < 2; ++OffsetY)
            {
                for (std::int32_t OffsetX = 0; OffsetX < 2; ++OffsetX)
                {
                    bAnyMain = bAnyMain || HasMainVeinOfType(Fixture.Ore, X + OffsetX, Y + OffsetY, Dominant);
                }
            }
            if (bAnyMain || Fixture.Ore.GetMinableReserveInRect(X, Y, 2, 2, Dominant) <= 0)
            {
                continue;
            }
            bFound = true;
            FoundX = X;
            FoundY = Y;
            FoundType = Dominant;
        }
    }
    REQUIRE(bFound);
    printf("  companion-only spot=(%d,%d) type=%s\n", FoundX, FoundY,
           std::string(WorldGen::OreTypeKey(FoundType)).c_str());

    Sim::Machine Miner = MakeTestMiner(FoundX, FoundY, 2, 2, FoundType);
    const std::int64_t ExtractedBefore = Fixture.Ore.GetTotalExtracted();
    const std::int64_t CompanionBefore = Fixture.Ore.GetTotalCompanionExtracted();
    CHECK(Fixture.Ore.ConsumeMinerOre(Miner));
    CHECK_EQ(Fixture.Ore.GetTotalExtracted(), ExtractedBefore + 1);
    CHECK_EQ(Fixture.Ore.GetTotalCompanionExtracted(), CompanionBefore + 1);

    // 矿脉不可抽干：伴生副产可以长期采，储量不减少，每次都是伴生产出。
    const std::int32_t CompanionReserveBefore =
        Fixture.Ore.GetMinableReserveInRect(FoundX, FoundY, 2, 2, FoundType);
    int32_t Successes = 0;
    for (int32_t Guard = 0; Guard < 2000; ++Guard)
    {
        Successes += Fixture.Ore.ConsumeMinerOre(Miner) ? 1 : 0;
    }
    CHECK_EQ(Successes, 2000);
    CHECK_EQ(Fixture.Ore.GetMinableReserveInRect(FoundX, FoundY, 2, 2, FoundType), CompanionReserveBefore);
    CHECK_EQ(Fixture.Ore.GetTotalCompanionExtracted(), CompanionBefore + 1 + 2000);
}

TEST("s7.overlapping_vein_ore_is_minable")
{
    // 清单第 4 项：矿脉重合时，被另一条矿脉覆盖的地块上的矿也能采（旧版只认首个占用的主矿）。
    FTestWorld Fixture;
    bool bFound = false;
    std::int32_t FoundX = 0;
    std::int32_t FoundY = 0;
    WorldGen::OreType Primary = WorldGen::OreType::Magnetite;
    WorldGen::OreType Overlapped = WorldGen::OreType::Magnetite;
    for (std::int32_t Y = -192; Y <= 192 && !bFound; ++Y)
    {
        for (std::int32_t X = -192; X <= 192 && !bFound; ++X)
        {
            WorldGen::OreType Code = WorldGen::OreType::Magnetite;
            if (!Fixture.Ore.TryGetOreAt(X, Y, Code, nullptr))
            {
                continue;
            }
            const WorldGen::ChunkOres* Chunk = Fixture.Ore.EnsureChunk(WorldGen::WorldTileToChunk(X, Y));
            if (Chunk == nullptr)
            {
                continue;
            }
            const std::int32_t LocalX = static_cast<std::int32_t>(WorldGen::FloorMod(X, WorldGen::ChunkSizeTiles));
            const std::int32_t LocalY = static_cast<std::int32_t>(WorldGen::FloorMod(Y, WorldGen::ChunkSizeTiles));
            const std::uint16_t Tile = WorldGen::LocalTileIndex(LocalX, LocalY);
            for (const WorldGen::OreVein& Vein : Chunk->Veins)
            {
                if (Vein.Type != Code && Vein.Reserve > 0 && Vein.CoversMainTile(Tile))
                {
                    bFound = true;
                    FoundX = X;
                    FoundY = Y;
                    Primary = Code;
                    Overlapped = Vein.Type;
                    break;
                }
            }
        }
    }
    REQUIRE(bFound);
    printf("  overlap tile=(%d,%d) primary=%s overlapped=%s\n", FoundX, FoundY,
           std::string(WorldGen::OreTypeKey(Primary)).c_str(),
           std::string(WorldGen::OreTypeKey(Overlapped)).c_str());
    CHECK(Primary != Overlapped);

    // 1x1 采矿机产出被覆盖的矿种：旧实现返回 false，新实现必须能采。
    Sim::Machine Miner = MakeTestMiner(FoundX, FoundY, 1, 1, Overlapped);
    const std::int64_t Before = Fixture.Ore.GetTotalExtracted();
    CHECK(Fixture.Ore.ConsumeMinerOre(Miner));
    CHECK_EQ(Fixture.Ore.GetTotalExtracted(), Before + 1);
}

TEST("s7.miner_without_provider_is_unlimited")
{
    // S3 的回归：未安装矿脉提供者时，采矿机仍然无限产出（行为不变）。
    WorldGen::TerrainGenerator Terrain(TestSeed);
    Sim::SimWorld World(TestSeed);
    CHECK(World.GetMinerOreProvider() == nullptr);

    World.Enqueue(Sim::SimCommand::BuildMachine(0, 0, 0, 0));
    World.Enqueue(Sim::SimCommand::InsertItems(0, 0, Data::FindItemId("coal"), 10));
    World.Step();

    // 没有电就不会跑：接一台发电机 + 供电塔（塔放在矿机下方的空地）。
    World.Enqueue(Sim::SimCommand::BuildMachine(0, 2, 11, 0));  // pole
    World.Enqueue(Sim::SimCommand::BuildMachine(2, 0, 10, 0));  // generator
    World.Enqueue(Sim::SimCommand::InsertItems(2, 0, Data::FindItemId("coal"), 50));
    World.Step();

    const Sim::Machine* Miner = World.FindMachineAt(0, 0);
    REQUIRE(Miner != nullptr);
    CHECK(Miner->SupplyPercent > 0);
    for (int32_t Tick = 0; Tick < 40; ++Tick)
    {
        World.Step();
    }
    Miner = World.FindMachineAt(0, 0);
    REQUIRE(Miner != nullptr);
    CHECK(Miner->OutputCount > 0);
    CHECK(Miner->Status == Sim::MachineStatus::Running);
}

// ---------------------------------------------------------------------------
// 建造 / 幽灵 / 拆除
// ---------------------------------------------------------------------------

TEST("s7.build_ghost_validation")
{
    FTestWorld Fixture;
    FBuildSystem Builder = Fixture.MakeBuilder();
    const FBuildDef* ChestDef = Def("chest");
    const FBuildDef* MinerDef = Def("miner");
    const FBuildDef* GeneratorDef = Def("generator");
    REQUIRE(ChestDef != nullptr && MinerDef != nullptr && GeneratorDef != nullptr);

    // 没材料：资源不足。
    FGhostState Ghost = Builder.ValidateWith(0, 0, 0, ChestDef);
    CHECK(!Ghost.bValid);
    CHECK(Ghost.Issue == EBuildIssue::NotEnoughResources);
    CHECK(Ghost.MissingCount > 0);
    CHECK(!Ghost.MissingText.empty());

    GiveMaterials(Fixture.Inventory);
    Ghost = Builder.ValidateWith(0, 0, 0, ChestDef);
    CHECK(Ghost.bValid);
    CHECK(Ghost.Issue == EBuildIssue::Ok);

    // 旋转：发电机 3×2 → 1 号旋转变成 2×3。
    const FGhostState Wide = Builder.ValidateWith(4, 4, 0, GeneratorDef);
    const FGhostState Tall = Builder.ValidateWith(4, 4, 1, GeneratorDef);
    CHECK_EQ(Wide.Width, 3);
    CHECK_EQ(Wide.Height, 2);
    CHECK_EQ(Tall.Width, 2);
    CHECK_EQ(Tall.Height, 3);

    // 占位。
    CHECK(Builder.BuildWith(0, 0, 0, ChestDef, true).bOk);
    Ghost = Builder.ValidateWith(0, 0, 0, ChestDef);
    CHECK(!Ghost.bValid);
    CHECK(Ghost.Issue == EBuildIssue::Occupied);

    // 采矿机必须压矿。
    const FOreSpot Spot = FindSpot(Fixture.Ore);
    REQUIRE(Spot.bFound);
    const std::int32_t FarX = Spot.X + 40;
    const std::int32_t FarY = Spot.Y + 40;
    const FGhostState NoOre = Builder.ValidateWith(FarX, FarY, 0, MinerDef);
    if (NoOre.Issue == EBuildIssue::Ocean)
    {
        printf("  (skip no-ore check: far tile is ocean)\n");
    }
    else
    {
        CHECK(!NoOre.bValid);
        CHECK(NoOre.Issue == EBuildIssue::NoOre);
    }

    // 海洋。
    std::int32_t OceanX = 0;
    std::int32_t OceanY = 0;
    if (FindOceanTile(Fixture.Terrain, OceanX, OceanY))
    {
        const FGhostState Ocean = Builder.ValidateWith(OceanX, OceanY, 0, ChestDef);
        CHECK(!Ocean.bValid);
        CHECK(Ocean.Issue == EBuildIssue::Ocean);
    }
    else
    {
        printf("  (no ocean tile found within 800 m, skipping ocean check)\n");
    }
}

TEST("s7.build_and_demolish")
{
    FTestWorld Fixture;
    GiveMaterials(Fixture.Inventory);
    FBuildSystem Builder = Fixture.MakeBuilder();

    const FBuildDef* ChestDef = Def("chest");
    const FBuildDef* PipeDef = Def("pipe_t1");
    REQUIRE(ChestDef != nullptr && PipeDef != nullptr);

    const std::int32_t PlatesBefore = Fixture.Inventory.CountOf(Data::FindItemId("iron_plate"));
    const FBuildOutcome Chest = Builder.BuildWith(2, 2, 0, ChestDef, true);
    CHECK(Chest.bOk);
    CHECK(Chest.CostConsumed > 0);
    CHECK_EQ(Fixture.Inventory.CountOf(Data::FindItemId("iron_plate")),
             PlatesBefore - Chest.CostConsumed);
    CHECK_EQ(Builder.GetBuiltMachines(), 1);
    CHECK(Fixture.World.IsTileOccupied(2, 2));

    // 材料不足时不能建（幽灵红色 + 不扣材料）。
    FInventory Saved = Fixture.Inventory;
    Fixture.Inventory.Clear();
    const FBuildOutcome Rejected = Builder.BuildWith(5, 5, 0, ChestDef, true);
    CHECK(!Rejected.bOk);
    CHECK(Rejected.Issue == EBuildIssue::NotEnoughResources);
    CHECK(Fixture.Inventory.UsedSlotCount() == 0);
    Fixture.Inventory = Saved;

    // 传送带。
    CHECK(Builder.BuildWith(3, 2, 1, PipeDef, true).bOk);
    CHECK_EQ(Builder.GetBuiltPipes(), 1);

    // 单点拆除。
    const FBuildOutcome Removed = Builder.DemolishAt(2, 2);
    CHECK(Removed.bOk);
    CHECK(!Fixture.World.IsTileOccupied(2, 2));
    CHECK_EQ(Builder.GetDemolishedCount(), 1);

    // 框选拆除：3×3 组装机 + 两条传送带，一次删干净。
    const FBuildDef* AssemblerDef = Def("assembler");
    REQUIRE(AssemblerDef != nullptr);
    CHECK(Builder.BuildWith(10, 10, 0, AssemblerDef, true).bOk); // 占地 10..12 × 10..12
    CHECK(Builder.BuildWith(13, 10, 1, PipeDef, true).bOk);
    CHECK(Builder.BuildWith(14, 10, 1, PipeDef, true).bOk);

    const FDemolishReport Report = Builder.DemolishRect(9, 9, 15, 13);
    CHECK(Report.bOk);
    CHECK_EQ(Report.Machines, 1);
    CHECK_EQ(Report.Pipes, 2);
    CHECK_EQ(Report.Rejected, 0);
    CHECK(!Fixture.World.IsTileOccupied(10, 10));
    CHECK(!Fixture.World.IsTileOccupied(14, 10));
}

// ---------------------------------------------------------------------------
// 电网可视化
// ---------------------------------------------------------------------------

TEST("s7.power_overlay")
{
    FTestWorld Fixture;
    GiveMaterials(Fixture.Inventory);
    FBuildSystem Builder = Fixture.MakeBuilder();

    const FOreSpot Spot = FindSpot(Fixture.Ore);
    REQUIRE(Spot.bFound);
    const FBuildDef* MinerDef = Def("miner");
    const FBuildDef* FurnaceDef = Def("furnace");
    const FBuildDef* PoleDef = Def("power_pole");
    REQUIRE(MinerDef != nullptr && FurnaceDef != nullptr && PoleDef != nullptr);

    CHECK(Builder.BuildWith(Spot.X, Spot.Y, 0, MinerDef, true).bOk);
    CHECK(BuildPowerPoleAndGenerator(Builder, Spot.X + 3, Spot.Y));
    Fixture.World.Step();

    FPowerOverlayModel Model;
    Model.Rebuild(Fixture.World, [&Fixture](std::int32_t X, std::int32_t Y)
                  { return static_cast<float>(Fixture.Terrain.SampleHeightCm(X, Y)); });
    const FPowerOverlayData& Data = Model.GetData();
    printf("  %s\n", Model.FormatSummary().c_str());
    CHECK(Data.NodeCount >= 3); // 供电塔 + 发电机 + 采矿机
    CHECK(Data.Generators == 1);
    CHECK(Data.Poles == 1);
    CHECK(Data.Wires.empty()); // 范围供电：不再画电线
    CHECK_EQ(Data.UnpoweredMachines, 0);
    CHECK_EQ(Data.MinSupplyPercent, 100);
    CHECK(Data.Warning.empty());

    const FPowerPip* MinerPip = Model.FindPipAt(Spot.X, Spot.Y);
    REQUIRE(MinerPip != nullptr);
    CHECK(MinerPip->State == EPowerPipState::Connected);
    CHECK(MinerPip->bPowered);

    // 远处孤立的熔炉：没有发电 → 断电，警告文本出现。
    CHECK(Builder.BuildWith(Spot.X + 40, Spot.Y + 40, 0, FurnaceDef, true).bOk);
    Fixture.World.Step();
    Model.Rebuild(Fixture.World, nullptr);
    CHECK(Model.GetData().UnpoweredMachines >= 1);
    CHECK(!Model.GetData().Warning.empty());

    // 在孤立熔炉旁补一座供电塔 → 覆盖后恢复供电，全程没有电线。
    CHECK(Builder.BuildWith(Spot.X + 42, Spot.Y + 42, 0, PoleDef, true).bOk);
    Fixture.World.Step();
    Model.Rebuild(Fixture.World, nullptr);
    CHECK_EQ(Model.GetData().UnpoweredMachines, 0);
    CHECK_EQ(Model.GetData().ComponentCount, 2u);
    CHECK(Model.GetData().Wires.empty());
    printf("  %s\n", Model.FormatSummary().c_str());
}

// ---------------------------------------------------------------------------
// E 交互：背包 → 机器（燃料/原料/箱子）
// ---------------------------------------------------------------------------

TEST("s7.feed_machine")
{
    FTestWorld Fixture;
    GiveMaterials(Fixture.Inventory);
    FBuildSystem Builder = Fixture.MakeBuilder();

    const FBuildDef* FurnaceDef = Def("furnace");
    const FBuildDef* ChestDef = Def("chest");
    REQUIRE(FurnaceDef != nullptr && ChestDef != nullptr);

    CHECK(Builder.BuildWith(5, 5, 0, FurnaceDef, true).bOk);
    Fixture.Inventory.AddItem(Data::FindItemId("magnetite_ore"), 50);

    // 放进熔炉输入缓冲：背包扣 20、机器 +20。
    std::string Error;
    CHECK_EQ(Builder.FeedFromInventory(5, 5, Data::FindItemId("magnetite_ore"), 20, &Error), 20);
    CHECK_EQ(Fixture.Inventory.CountOf(Data::FindItemId("magnetite_ore")), 30);
    const Sim::Machine* Furnace = Fixture.World.FindMachineAt(5, 5);
    REQUIRE(Furnace != nullptr);
    CHECK_EQ(Furnace->InputCountOf(Data::FindItemId("magnetite_ore")), 20);

    // 要 100 但只有 30：只放 30，不吞。
    CHECK_EQ(Builder.FeedFromInventory(5, 5, Data::FindItemId("magnetite_ore"), 100, &Error), 30);
    CHECK_EQ(Fixture.Inventory.CountOf(Data::FindItemId("magnetite_ore")), 0);

    // 空地块 / 背包没有：拒绝且不改变状态。
    CHECK_EQ(Builder.FeedFromInventory(40, 40, Data::FindItemId("magnetite_ore"), 5, &Error), 0);
    CHECK(!Error.empty());

    // 箱子走 Storage。
    CHECK(Builder.BuildWith(7, 5, 0, ChestDef, true).bOk);
    Fixture.Inventory.AddItem(Data::FindItemId("coal"), 10);
    CHECK_EQ(Builder.FeedFromInventory(7, 5, Data::FindItemId("coal"), 10, &Error), 10);
    const Sim::Machine* Chest = Fixture.World.FindMachineAt(7, 5);
    REQUIRE(Chest != nullptr);
    CHECK(Chest->IsChest());
    std::int32_t CoalInChest = 0;
    for (std::uint8_t Slot = 0; Slot < Chest->StorageCount; ++Slot)
    {
        if (Chest->Storage[Slot].ItemId == Data::FindItemId("coal"))
        {
            CoalInChest += Chest->Storage[Slot].Count;
        }
    }
    CHECK_EQ(CoalInChest, 10);
}
