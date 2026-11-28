// world - S11 数据/科技扩展单元测试（8 台工厂变体 + 科技树全量节点）。
//
// 覆盖任务「S11 内容与科技扩展」的判定：
//   - 8 台工厂变体有 DefId / 建造物品 / 建造配方，建造栏能索引到（顺序不变）；
//   - 6 台 T2 机器的建造配方需要 T2 中间物（钢锭/钢板/电路板/电动机/先进电路）；
//   - T2 机器确实能跑配方（stations 里有它的 DefId），且速度/产能高于 T1；
//   - 科技表 50 个节点全部可达、可研究；新增 6 个节点解锁这 8 台机器；
//   - 科技树 UI 的布局预算（<=7 列 / <=6 行）不被数据撑破；
//   - splitter / merger 可建；S12 起建造出来是 1×1 的流量控制机器实体（逻辑见 s12_test.cpp）。
#include "TestMain.h"

#include "FactoryGame/Core/S7/BuildSystem.h"
#include "FactoryGame/Core/S7/Inventory.h"
#include "FactoryGame/Core/S7/OreField.h"
#include "FactoryGame/Core/S8/Research.h"
#include "FactoryGame/Core/S8/TechSlice.h"
#include "FactorySim/Core/Generated/DataTables.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

using namespace World;
using namespace World::Game;

namespace
{

constexpr std::uint32_t S11Seed = 20261117u;

// 8 台工厂变体 -> 解锁它的科技节点。
struct FS11Machine
{
    const char* Key;
    const char* TechKey;
    bool bFlowControl;
};

constexpr FS11Machine S11Machines[] = {
    {"assembler_2", "advanced_automation", false},
    {"furnace_2", "advanced_smelting", false},
    {"crusher_2", "industrial_crushing", false},
    {"storage_tank_2", "bulk_fluid_storage", false},
    {"chemical_plant_2", "chemical_processing", false},
    {"refinery", "refining", false},
    {"splitter", "flow_control", true},
    {"merger", "flow_control", true},
};
constexpr int S11MachineCount = static_cast<int>(sizeof(S11Machines) / sizeof(S11Machines[0]));

// T2 中间物：T2 机器的建造配方至少要吃到其中一种。
constexpr const char* T2Intermediates[] = {"steel_ingot", "steel_plate", "circuit_board",
                                           "advanced_circuit", "electric_motor"};
constexpr int T2IntermediateCount =
    static_cast<int>(sizeof(T2Intermediates) / sizeof(T2Intermediates[0]));

struct FS11World
{
    WorldGen::TerrainGenerator Terrain{S11Seed};
    Sim::SimWorld World{S11Seed};
    FInventory Inventory;
    FOreField Ore;

    FS11World()
    {
        Ore.Initialize(Terrain, S11Seed);
        World.SetMinerOreProvider(&Ore);
    }

    FBuildSystem MakeBuilder()
    {
        return FBuildSystem(World, Terrain, Inventory, Ore);
    }

    void GiveMaterials()
    {
        // 18 格背包：只发 13 种、每种 <= 90（一路叠一槽），够 S11 的建造检查。
        Inventory.Clear();
        Inventory.AddItem(Data::FindItemId("iron_plate"), 90);
        Inventory.AddItem(Data::FindItemId("iron_gear"), 90);
        Inventory.AddItem(Data::FindItemId("copper_cable"), 90);
        Inventory.AddItem(Data::FindItemId("copper_plate"), 90);
        Inventory.AddItem(Data::FindItemId("stone"), 90);
        Inventory.AddItem(Data::FindItemId("stone_brick"), 90);
        Inventory.AddItem(Data::FindItemId("steel_plate"), 90);
        Inventory.AddItem(Data::FindItemId("steel_ingot"), 90);
        Inventory.AddItem(Data::FindItemId("circuit_board"), 90);
        Inventory.AddItem(Data::FindItemId("advanced_circuit"), 90);
        Inventory.AddItem(Data::FindItemId("electric_motor"), 45);
        Inventory.AddItem(Data::FindItemId("rare_crystal"), 90);
        Inventory.AddItem(Data::FindItemId("coal"), 45);
    }
};

const FBuildDef* S11Def(const char* Key)
{
    for (const FBuildDef& Entry : GetBuildDefs())
    {
        if (Entry.Key != nullptr && std::string(Entry.Key) == Key)
        {
            return &Entry;
        }
    }
    return nullptr;
}

bool S11FindSpot(FBuildSystem& Builder, const FBuildDef* BuildDef, std::int32_t Radius,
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

int S11CountRecipesForMachine(std::uint16_t MachineDefId)
{
    int Count = 0;
    for (const Data::RecipeDef& Recipe : Data::Recipes)
    {
        for (std::uint8_t Slot = 0; Slot < Recipe.StationCount; ++Slot)
        {
            if (Recipe.Stations[Slot] == MachineDefId)
            {
                ++Count;
                break;
            }
        }
    }
    return Count;
}

bool S11RecipeUsesItem(std::uint16_t RecipeId, std::uint16_t ItemId)
{
    const Data::RecipeDef* Recipe = Sim::LookupRecipe(RecipeId);
    if (Recipe == nullptr)
    {
        return false;
    }
    for (std::uint8_t Slot = 0; Slot < Recipe->InputCount; ++Slot)
    {
        if (Recipe->Inputs[Slot].ItemId == ItemId)
        {
            return true;
        }
    }
    return false;
}

int S11CountTechsUnlocking(std::uint16_t RecipeId)
{
    int Count = 0;
    for (const Data::TechDef& Tech : Data::Techs)
    {
        for (std::uint8_t Slot = 0; Slot < Tech.UnlockCount; ++Slot)
        {
            if (Tech.Unlocks[Slot] == RecipeId)
            {
                ++Count;
            }
        }
    }
    for (const std::uint16_t Starting : Data::StartingRecipes)
    {
        if (Starting == RecipeId)
        {
            ++Count;
        }
    }
    return Count;
}

std::int32_t S11RouteIndex(const Data::TechDef& Def)
{
    switch (Def.Route)
    {
    case Data::TechRoute::Power:
        return 0;
    case Data::TechRoute::Logistics:
        return 1;
    case Data::TechRoute::Materials:
    default:
        return 2;
    }
}

} // namespace

// ---------------------------------------------------------------------------
// 数据表
// ---------------------------------------------------------------------------

TEST("s11.data_counts")
{
    // S11 数据扩展后的表规模（生成器按 JSON 顺序编号，数值变了说明数据被改）。
    CHECK_EQ(static_cast<int>(Data::Items.size()), 73); // S12 矿物扩展：+6（页岩气/天然气/硫磺/铝土矿/锂矿/铀矿）
    CHECK_EQ(static_cast<int>(Data::Machines.size()), 37);
    CHECK_EQ(static_cast<int>(Data::Recipes.size()), 81); // 清单第 4 项（GTNH）：+limonite_ingot（褐铁矿炼铁，与 iron_ingot 同族）
    CHECK_EQ(static_cast<int>(Data::Techs.size()), 50);
    CHECK_EQ(static_cast<int>(Data::StartingRecipes.size()), 11); // +limonite_ingot
    CHECK(Data::TechPrerequisitesAreTopological());
}

TEST("s11.machines_registered")
{
    struct FExpect
    {
        const char* Key;
        Data::MachineKind Kind;
        std::uint8_t Width;
        std::uint8_t Height;
        std::uint8_t Feature; // 0 = belt, 1 = crafting, 2 = tank
    };
    const FExpect Expected[] = {
        {"assembler_2", Data::MachineKind::Assembler, 4, 4, 1},
        {"furnace_2", Data::MachineKind::Smelter, 3, 3, 1},
        {"crusher_2", Data::MachineKind::Crusher, 3, 3, 1},
        {"storage_tank_2", Data::MachineKind::StorageTank, 3, 3, 2},
        {"chemical_plant_2", Data::MachineKind::Chemical, 4, 4, 1},
        {"refinery", Data::MachineKind::Chemical, 4, 4, 1},
        {"splitter", Data::MachineKind::Belt, 1, 1, 0},
        {"merger", Data::MachineKind::Belt, 1, 1, 0},
    };
    CHECK_EQ(static_cast<int>(sizeof(Expected) / sizeof(Expected[0])), S11MachineCount);

    for (const FExpect& Entry : Expected)
    {
        const Data::MachineDef* Def = Sim::LookupMachine(Data::FindMachineId(Entry.Key));
        REQUIRE(Def != nullptr);
        CHECK_EQ(Def->Kind, Entry.Kind);
        CHECK_EQ(static_cast<int>(Def->Width), static_cast<int>(Entry.Width));
        CHECK_EQ(static_cast<int>(Def->Height), static_cast<int>(Entry.Height));
        switch (Entry.Feature)
        {
        case 0:
            CHECK(Def->BeltTier >= 1);
            CHECK(Def->BeltSpeedPerSecond > 0);
            break;
        case 1:
            CHECK(Def->InputSlots > 0);
            CHECK(Def->OutputSlots > 0);
            CHECK(Def->CraftSpeedPercent >= 150); // T2 至少 1.5x 速度
            break;
        case 2:
            CHECK(Def->TankCapacity > 0);
            break;
        default:
            CHECK(false);
            break;
        }
    }

    // T2 的产能/速度确实高于 T1（速度 + 储罐容量）。
    CHECK(Sim::LookupMachine(Data::FindMachineId("assembler_2"))->CraftSpeedPercent >
          Sim::LookupMachine(Data::FindMachineId("assembler"))->CraftSpeedPercent);
    CHECK(Sim::LookupMachine(Data::FindMachineId("furnace_2"))->CraftSpeedPercent >
          Sim::LookupMachine(Data::FindMachineId("furnace"))->CraftSpeedPercent);
    CHECK(Sim::LookupMachine(Data::FindMachineId("crusher_2"))->CraftSpeedPercent >
          Sim::LookupMachine(Data::FindMachineId("crusher"))->CraftSpeedPercent);
    CHECK(Sim::LookupMachine(Data::FindMachineId("chemical_plant_2"))->CraftSpeedPercent >
          Sim::LookupMachine(Data::FindMachineId("chemical_plant"))->CraftSpeedPercent);
    CHECK(Sim::LookupMachine(Data::FindMachineId("storage_tank_2"))->TankCapacity >
          Sim::LookupMachine(Data::FindMachineId("storage_tank"))->TankCapacity);

    // splitter / merger 复用 tier1 传送带的档位（S11 的「直通占位」）。
    const Data::MachineDef* Belt1 = Sim::LookupMachine(Data::FindMachineId("belt_t1"));
    REQUIRE(Belt1 != nullptr);
    const Data::MachineDef* Splitter = Sim::LookupMachine(Data::FindMachineId("splitter"));
    const Data::MachineDef* Merger = Sim::LookupMachine(Data::FindMachineId("merger"));
    REQUIRE(Splitter != nullptr);
    REQUIRE(Merger != nullptr);
    CHECK_EQ(Splitter->BeltTier, Belt1->BeltTier);
    CHECK_EQ(Merger->BeltTier, Belt1->BeltTier);
    CHECK_EQ(Splitter->BeltSpeedPerSecond, Belt1->BeltSpeedPerSecond);
    CHECK_EQ(Merger->BeltSpeedPerSecond, Belt1->BeltSpeedPerSecond);
}

TEST("s11.build_defs")
{
    CHECK_EQ(static_cast<int>(BuildDefCount), 23);
    CHECK_EQ(static_cast<int>(GetBuildDefs().size()), 23);

    // 前 14 项的顺序不能动：1..9/0 的数字键与 S7/S8 的验收脚本都按位置选。
    static const char* LegacyOrder[] = {"miner", "furnace", "assembler", "pipe_t1", "chest",
                                        "inserter", "generator", "power_pole", "lab",
                                        "gun_turret", "wall", "pipe_t2", "pipe_t3", "foundry"};
    for (int Index = 0; Index < 14; ++Index)
    {
        CHECK_EQ(std::string(GetBuildDefs()[static_cast<std::size_t>(Index)].Key),
                 std::string(LegacyOrder[Index]));
    }

    for (const FS11Machine& Machine : S11Machines)
    {
        const FBuildDef* Def = S11Def(Machine.Key);
        REQUIRE(Def != nullptr);
        CHECK(Def->DefId != Data::InvalidId);
        CHECK(Def->ItemId != Data::InvalidId);
        // S12：8 台全部走 BuildMachine（splitter/merger 也不再是传送带直通占位）。
        CHECK(!Def->bBelt);
        // 建造材料来自同名建造配方（S1 约定：machine id == building item id == recipe id）。
        const Data::RecipeDef* BuildRecipe = Sim::LookupRecipe(Data::FindRecipeId(Machine.Key));
        REQUIRE(BuildRecipe != nullptr);
        CHECK(BuildRecipe->OutputCount >= 1);
        CHECK_EQ(BuildRecipe->Outputs[0].ItemId, Def->ItemId);
        CHECK(GetBuildCost(Def->ItemId).RecipeId == BuildRecipe->Id);
        CHECK(GetBuildCost(Def->ItemId).Count > 0);
        // 8 台机器的建造项都在建造栏里（1-based 15..22）。
        int Position = -1;
        for (int Index = 0; Index < BuildDefCount; ++Index)
        {
            if (std::string(GetBuildDefs()[static_cast<std::size_t>(Index)].Key) == Machine.Key)
            {
                Position = Index + 1;
                break;
            }
        }
        CHECK(Position >= 15);
    }
}

TEST("s11.build_filter_categories")
{
    // 清单 8/9/10：三维度分类字段 + 筛选谓词。MachineDef 的 Category/Group/Size 来自数据层。
    const auto& Defs = GetBuildDefs();

    // All 恒匹配。
    for (const FBuildDef& Def : Defs)
    {
        CHECK(BuildDefMatchesFilter(Def, EBuildFilter::All));
    }

    // 建造栏里的墙是建筑，矿机是机械，二者互斥。
    const FBuildDef* Wall = nullptr;
    const FBuildDef* Miner = nullptr;
    for (const FBuildDef& Def : Defs)
    {
        if (std::string(Def.Key) == "wall") Wall = &Def;
        if (std::string(Def.Key) == "miner") Miner = &Def;
    }
    REQUIRE(Wall != nullptr);
    REQUIRE(Miner != nullptr);
    CHECK(BuildDefMatchesFilter(*Wall, EBuildFilter::CategoryBuilding));
    CHECK(!BuildDefMatchesFilter(*Wall, EBuildFilter::CategoryMachine));
    CHECK(BuildDefMatchesFilter(*Miner, EBuildFilter::CategoryMachine));
    CHECK(!BuildDefMatchesFilter(*Miner, EBuildFilter::CategoryBuilding));

    // 机械子类：矿机=形变，熔炉=反应，组装机=合成，发电机=发电/导线。
    const FBuildDef* Furnace = nullptr;
    const FBuildDef* Assembler = nullptr;
    const FBuildDef* Generator = nullptr;
    for (const FBuildDef& Def : Defs)
    {
        if (std::string(Def.Key) == "furnace") Furnace = &Def;
        if (std::string(Def.Key) == "assembler") Assembler = &Def;
        if (std::string(Def.Key) == "generator") Generator = &Def;
    }
    REQUIRE(Furnace != nullptr);
    REQUIRE(Assembler != nullptr);
    REQUIRE(Generator != nullptr);
    CHECK(BuildDefMatchesFilter(*Miner, EBuildFilter::GroupShaping));
    CHECK(BuildDefMatchesFilter(*Furnace, EBuildFilter::GroupReaction));
    CHECK(BuildDefMatchesFilter(*Assembler, EBuildFilter::GroupSynthesis));
    CHECK(BuildDefMatchesFilter(*Generator, EBuildFilter::GroupPower));

    // 尺寸：小型/大型都有条目；装饰/载具/巨构/天体这些"标签先于数据"的筛选允许为空。
    CHECK(BuildDefMatchesFilter(*Miner, EBuildFilter::SizeSmall));
    CHECK(BuildDefMatchesFilter(*Assembler, EBuildFilter::SizeLarge));
    int DecorationCount = 0;
    int VehicleCount = 0;
    int MegaCount = 0;
    int OrbitalCount = 0;
    for (const FBuildDef& Def : Defs)
    {
        DecorationCount += BuildDefMatchesFilter(Def, EBuildFilter::CategoryDecoration) ? 1 : 0;
        VehicleCount += BuildDefMatchesFilter(Def, EBuildFilter::CategoryVehicle) ? 1 : 0;
        MegaCount += BuildDefMatchesFilter(Def, EBuildFilter::SizeMega) ? 1 : 0;
        OrbitalCount += BuildDefMatchesFilter(Def, EBuildFilter::SizeOrbital) ? 1 : 0;
    }
    // 建造栏 23 项里没有装饰/载具/巨构/天体（这些是数据层标签，未进建造栏），但筛选不能报错。
    CHECK(DecorationCount == 0);
    CHECK(VehicleCount == 0);
    CHECK(MegaCount == 0);
    CHECK(OrbitalCount == 0);

    // 枚举与显示名一一对应，且顺序 = 滚轮切换顺序。
    CHECK_EQ(static_cast<int>(EBuildFilter::All), 0);
    CHECK_EQ(static_cast<int>(EBuildFilter::Count), 15);
    CHECK(std::string(BuildFilterName(EBuildFilter::All)) == "全部");
    CHECK(std::string(BuildFilterName(EBuildFilter::CategoryMachine)) == "机械");
    CHECK(std::string(BuildFilterName(EBuildFilter::SizeOrbital)) == "天体");
}

TEST("s11.build_costs_t2")
{
    // 8 台机器的建造配方都要吃到 T2 中间物（钢锭/钢板/电路板/先进电路/电动机）。
    for (const FS11Machine& Machine : S11Machines)
    {
        const std::uint16_t RecipeId = Data::FindRecipeId(Machine.Key);
        REQUIRE(RecipeId != Data::InvalidId);
        bool bHasT2 = false;
        for (int Index = 0; Index < T2IntermediateCount; ++Index)
        {
            const std::uint16_t ItemId = Data::FindItemId(T2Intermediates[Index]);
            if (ItemId != Data::InvalidId && S11RecipeUsesItem(RecipeId, ItemId))
            {
                bHasT2 = true;
            }
        }
        CHECK(bHasT2);
    }
    // 分流器/合流器也要吃到电路板这一档（不是纯铁板白菜价）。
    for (const FS11Machine& Machine : S11Machines)
    {
        if (!Machine.bFlowControl)
        {
            continue;
        }
        const std::uint16_t RecipeId = Data::FindRecipeId(Machine.Key);
        REQUIRE(RecipeId != Data::InvalidId);
        CHECK(S11RecipeUsesItem(RecipeId, Data::FindItemId("circuit_board")));
    }
}

TEST("s11.recipe_stations")
{
    // T2 机器真的能跑配方（SetRecipe 要求 stations 里有机器 DefId）。
    const int Assembler2Recipes = S11CountRecipesForMachine(Data::FindMachineId("assembler_2"));
    printf("  s11: assembler_2 runs %d recipes\n", Assembler2Recipes);
    CHECK(Assembler2Recipes >= 40); // 全部 assembly 配方（含建造配方）
    CHECK(S11CountRecipesForMachine(Data::FindMachineId("furnace_2")) >= 6);
    CHECK(S11CountRecipesForMachine(Data::FindMachineId("crusher_2")) >= 1);
    CHECK(S11CountRecipesForMachine(Data::FindMachineId("chemical_plant_2")) >= 2);
    CHECK_EQ(S11CountRecipesForMachine(Data::FindMachineId("storage_tank_2")), 0);

    // 精炼厂只跑自己的 T2 精炼配方（吃钢锭）。
    CHECK_EQ(S11CountRecipesForMachine(Data::FindMachineId("refinery")), 1);
    const std::uint16_t RefinedSteel = Data::FindRecipeId("refined_steel");
    REQUIRE(RefinedSteel != Data::InvalidId);
    CHECK(S11RecipeUsesItem(RefinedSteel, Data::FindItemId("steel_ingot")));

    // 基础配方仍然只有 T1 机器在前（回归：没有把 T1 的步子改掉）。
    const Data::RecipeDef* IronIngot = Sim::LookupRecipe(Data::FindRecipeId("iron_ingot"));
    REQUIRE(IronIngot != nullptr);
    CHECK_EQ(static_cast<int>(IronIngot->StationCount), 2);
    CHECK_EQ(IronIngot->Stations[0], Data::FindMachineId("furnace"));
    CHECK_EQ(IronIngot->Stations[1], Data::FindMachineId("furnace_2"));
}

// ---------------------------------------------------------------------------
// 科技
// ---------------------------------------------------------------------------

TEST("s11.tech_unlocks")
{
    CHECK_EQ(static_cast<int>(Data::Techs.size()), 50);

    // 6 个新节点存在，路线/成本/前置合法。
    struct FExpect
    {
        const char* Key;
        Data::TechRoute Route;
    };
    const FExpect NewTechs[] = {
        {"advanced_smelting", Data::TechRoute::Materials},
        {"industrial_crushing", Data::TechRoute::Materials},
        {"refining", Data::TechRoute::Materials},
        {"chemical_processing", Data::TechRoute::Materials},
        {"flow_control", Data::TechRoute::Logistics},
        {"bulk_fluid_storage", Data::TechRoute::Logistics},
    };
    for (const FExpect& Entry : NewTechs)
    {
        const Data::TechDef* Tech = Sim::LookupTech(Data::FindTechId(Entry.Key));
        REQUIRE(Tech != nullptr);
        CHECK_EQ(Tech->Route, Entry.Route);
        CHECK(Tech->Cost > 0);
        CHECK(Tech->PrerequisiteCount > 0);
        CHECK(Tech->UnlockCount > 0);
    }

    // 每台新机器的建造配方恰好被一个节点解锁（数据覆盖率校验的 C++ 侧对照）。
    for (const FS11Machine& Machine : S11Machines)
    {
        const std::uint16_t RecipeId = Data::FindRecipeId(Machine.Key);
        REQUIRE(RecipeId != Data::InvalidId);
        CHECK_EQ(S11CountTechsUnlocking(RecipeId), 1);
        const Data::TechDef* Tech = Sim::LookupTech(Data::FindTechId(Machine.TechKey));
        REQUIRE(Tech != nullptr);
        bool bUnlocks = false;
        for (std::uint8_t Slot = 0; Slot < Tech->UnlockCount; ++Slot)
        {
            if (Tech->Unlocks[Slot] == RecipeId)
            {
                bUnlocks = true;
            }
        }
        CHECK(bUnlocks);
    }
}

TEST("s11.tech_gate_eight_machines")
{
    FS11World Fixture;
    Fixture.GiveMaterials();
    FResearchModel Research;
    Research.InitializeP1(Fixture.World);

    // 开局：8 台全部锁定，且锁定原因指向正确的科技节点。
    for (const FS11Machine& Machine : S11Machines)
    {
        const std::uint16_t ItemId = Data::FindItemId(Machine.Key);
        REQUIRE(ItemId != Data::InvalidId);
        CHECK(!IsBuildItemUnlocked(Fixture.World, ItemId));
        const std::string Reason = BuildLockReason(Fixture.World, ItemId);
        CHECK(Reason.find(Machine.TechKey) != std::string::npos);
    }
    // 原有的 T1 机器不受影响。
    CHECK(IsBuildItemUnlocked(Fixture.World, Data::FindItemId("miner")));
    CHECK(IsBuildItemUnlocked(Fixture.World, Data::FindItemId("furnace")));

    // 研究后逐台解锁。
    for (const FS11Machine& Machine : S11Machines)
    {
        const std::uint16_t TechId = Data::FindTechId(Machine.TechKey);
        REQUIRE(TechId != Data::InvalidId);
        CHECK(Fixture.World.MarkTechResearched(TechId));
        CHECK(IsBuildItemUnlocked(Fixture.World, Data::FindItemId(Machine.Key)));
    }
    CHECK(CountResearchedTechs(Fixture.World) >= S11MachineCount);
}

TEST("s11.tech_research_all")
{
    FS11World Fixture;
    Fixture.GiveMaterials();
    FResearchModel Research;
    Research.InitializeP1(Fixture.World);

    // 50 个节点全部可达：按科技表（拓扑序）逐个 CanStart -> Mark -> 已研究。
    for (const Data::TechDef& Def : Data::Techs)
    {
        if (Fixture.World.GetTech().IsResearched(Def.Id))
        {
            continue; // 3 个起始知识
        }
        if (!Fixture.World.GetTech().CanStart(Def.Id))
        {
            printf("  s11.tech_research_all: cannot start %.*s\n",
                   static_cast<int>(Def.Key.size()), Def.Key.data());
        }
        CHECK(Fixture.World.GetTech().CanStart(Def.Id));
        CHECK(Fixture.World.MarkTechResearched(Def.Id));
    }
    CHECK_EQ(CountResearchedTechs(Fixture.World), static_cast<std::int32_t>(Data::Techs.size()));
    const std::string Status = FormatTechStatus(Fixture.World);
    CHECK(Status.find("ALL TECHS RESEARCHED") != std::string::npos);
    CHECK(Status.find("/" + std::to_string(Data::Techs.size())) != std::string::npos);
    CHECK_EQ(NextAvailableTech(Fixture.World), Data::InvalidId);
}

TEST("s11.tech_tree_budget")
{
    // 科技树 UI 的布局预算：每条路线 <=7 列、每列 <=6 行（FactoryTechTreeWidget 的常量）。
    constexpr int MaxColumns = 7;
    constexpr int MaxRows = 6;
    const int TechCount = static_cast<int>(Data::Techs.size());
    REQUIRE(TechCount >= 30);

    std::vector<int> Depth(static_cast<std::size_t>(TechCount), 0);
    for (int Index = 0; Index < TechCount; ++Index)
    {
        const Data::TechDef& Def = Data::Techs[static_cast<std::size_t>(Index)];
        int Best = 0;
        for (std::uint8_t Slot = 0; Slot < Def.PrerequisiteCount; ++Slot)
        {
            const std::uint16_t Prereq = Def.Prerequisites[Slot];
            if (Prereq < static_cast<std::uint16_t>(TechCount))
            {
                Best = std::max(Best, Depth[Prereq] + 1);
            }
        }
        Depth[static_cast<std::size_t>(Index)] = Best;
    }

    int RouteCounts[3] = {0, 0, 0};
    for (int Route = 0; Route < 3; ++Route)
    {
        std::vector<int> Columns;
        for (int Index = 0; Index < TechCount; ++Index)
        {
            const Data::TechDef& Def = Data::Techs[static_cast<std::size_t>(Index)];
            if (S11RouteIndex(Def) != Route)
            {
                continue;
            }
            ++RouteCounts[Route];
            Columns.push_back(Depth[static_cast<std::size_t>(Index)]);
        }
        std::sort(Columns.begin(), Columns.end());
        Columns.erase(std::unique(Columns.begin(), Columns.end()), Columns.end());
        CHECK(Columns.size() <= static_cast<std::size_t>(MaxColumns));

        int MaxRowCount = 0;
        for (const int Column : Columns)
        {
            int Count = 0;
            for (int Index = 0; Index < TechCount; ++Index)
            {
                const Data::TechDef& Def = Data::Techs[static_cast<std::size_t>(Index)];
                if (S11RouteIndex(Def) == Route && Depth[static_cast<std::size_t>(Index)] == Column)
                {
                    ++Count;
                }
            }
            MaxRowCount = std::max(MaxRowCount, Count);
        }
        CHECK(MaxRowCount <= MaxRows);
        printf("  s11.tech_tree: route=%d nodes=%d columns=%d maxRows=%d\n", Route,
               RouteCounts[Route], static_cast<int>(Columns.size()), MaxRowCount);
    }
    for (int Route = 0; Route < 3; ++Route)
    {
        CHECK(RouteCounts[Route] >= 8);
    }
}

// ---------------------------------------------------------------------------
// splitter / merger：S12 起是 1×1 的流量控制机器实体（不再按传送带直通）
// ---------------------------------------------------------------------------

TEST("s11.splitter_merger_buildable")
{
    FS11World Fixture;
    Fixture.GiveMaterials();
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

    const FBuildDef* Splitter = S11Def("splitter");
    const FBuildDef* Merger = S11Def("merger");
    REQUIRE(Splitter != nullptr);
    REQUIRE(Merger != nullptr);
    CHECK(!Splitter->bBelt && !Merger->bBelt);

    // 未研究：科技门直接拦住（建筑物品/DefId 已登记）。
    const FGhostState Locked = Builder.ValidateWith(0, 0, 0, Splitter);
    CHECK(!Locked.bValid);
    CHECK(Locked.Issue == EBuildIssue::Locked);
    CHECK(Locked.Reason.find("flow_control") != std::string::npos);

    // 研究后：建出来的是 Machine 实体（Kind 仍是数据表里的 belt），不是传送带格。
    CHECK(Fixture.World.MarkTechResearched(Data::FindTechId("flow_control")));
    CHECK(Builder.ValidateWith(0, 0, 0, Splitter).bValid ||
          Builder.ValidateWith(0, 0, 0, Splitter).Issue != EBuildIssue::Locked);
    const std::size_t BeltsBefore = Fixture.World.Belts().size();
    const std::size_t MachinesBefore = Fixture.World.Machines().size();
    std::int32_t X = 0;
    std::int32_t Y = 0;
    REQUIRE(S11FindSpot(Builder, Splitter, 12, X, Y));
    const FBuildOutcome Built = Builder.BuildWith(X, Y, 0, Splitter, true);
    CHECK(Built.bOk);
    CHECK_EQ(Fixture.World.Belts().size(), BeltsBefore);
    CHECK_EQ(Fixture.World.Machines().size(), MachinesBefore + 1);
    const Sim::Machine* SplitterMachine = Fixture.World.FindMachineAt(X, Y);
    REQUIRE(SplitterMachine != nullptr);
    CHECK_EQ(SplitterMachine->DefId, Splitter->DefId);
    CHECK(SplitterMachine->IsFlowControl());
    CHECK(SplitterMachine->IsSplitter());
    CHECK(Fixture.World.FindBeltAt(X, Y) == nullptr);

    // 合流器同样可建（另一格），并且也走 Machine 实体。
    std::int32_t MergerX = 0;
    std::int32_t MergerY = 0;
    REQUIRE(S11FindSpot(Builder, Merger, 12, MergerX, MergerY));
    CHECK(Builder.BuildWith(MergerX, MergerY, 0, Merger, true).bOk);
    const Sim::Machine* MergerMachine = Fixture.World.FindMachineAt(MergerX, MergerY);
    REQUIRE(MergerMachine != nullptr);
    CHECK(MergerMachine->IsMerger());
    CHECK(Fixture.World.FindBeltAt(MergerX, MergerY) == nullptr);
}
