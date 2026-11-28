// world - S1 数据表测试：生成头可编译、自洽，且能被正常查询。
#include "TestMain.h"

#include "FactorySim/Core/DataTablesSmoke.h"
#include "FactorySim/Core/Generated/DataTables.h"

#include <cstdint>
#include <cstdio>
#include <string_view>

namespace
{

void PrintSmokeFailure(const World::Data::DataTablesSmokeResult& Result)
{
    if (!Result.bOk)
    {
        std::printf("[data] smoke errors: %u\n", static_cast<unsigned>(Result.ErrorCount));
        if (!Result.FirstError.empty())
        {
            std::printf(
                "[data] first error: %.*s\n",
                static_cast<int>(Result.FirstError.size()),
                Result.FirstError.data());
        }
    }
}

} // namespace

TEST("data.tables_smoke")
{
    const World::Data::DataTablesSmokeResult Result = World::Data::RunDataTablesSmoke();
    PrintSmokeFailure(Result);

    CHECK(Result.bOk);
    CHECK_EQ(Result.ErrorCount, 0u);
    CHECK_EQ(Result.ItemCount, static_cast<std::uint32_t>(World::Data::Items.size()));
    CHECK_EQ(Result.MachineCount, static_cast<std::uint32_t>(World::Data::Machines.size()));
    CHECK_EQ(Result.RecipeCount, static_cast<std::uint32_t>(World::Data::Recipes.size()));
    CHECK_EQ(Result.TechCount, static_cast<std::uint32_t>(World::Data::Techs.size()));

    // 数据下限由 S1 退出标准固定，防止生成器把空表当成功。
    CHECK(Result.ItemCount >= 20u);
    CHECK(Result.MachineCount >= 15u);
    CHECK(Result.RecipeCount >= 25u);
    CHECK(Result.TechCount >= 30u);
}

TEST("data.tables_lookup")
{
    using namespace World::Data;

    const std::uint16_t IronOre = FindItemId("magnetite_ore");
    REQUIRE(IronOre != InvalidId);
    CHECK_EQ(FindItemDef(IronOre)->Category, ItemCategory::Ore);

    const MachineDef* Belt1 = FindMachineDef("belt_t1");
    const MachineDef* Belt2 = FindMachineDef("belt_t2");
    const MachineDef* Belt3 = FindMachineDef("belt_t3");
    REQUIRE(Belt1 != nullptr);
    REQUIRE(Belt2 != nullptr);
    REQUIRE(Belt3 != nullptr);
    CHECK_EQ(Belt1->BeltTier, static_cast<std::uint8_t>(1));
    CHECK_EQ(Belt2->BeltTier, static_cast<std::uint8_t>(2));
    CHECK_EQ(Belt3->BeltTier, static_cast<std::uint8_t>(3));
    CHECK(Belt1->BeltSpeedPerSecond < Belt2->BeltSpeedPerSecond);
    CHECK(Belt2->BeltSpeedPerSecond < Belt3->BeltSpeedPerSecond);

    const RecipeDef* Circuit = FindRecipeDef("circuit_board");
    REQUIRE(Circuit != nullptr);
    // S11 起组装机 II 也能跑 assembly 配方（stations = assembler + assembler_2）。
    CHECK_EQ(Circuit->StationCount, static_cast<std::uint8_t>(2));
    CHECK_EQ(Circuit->InputCount, static_cast<std::uint8_t>(2));
    CHECK_EQ(Circuit->OutputCount, static_cast<std::uint8_t>(1));
    CHECK_EQ(Circuit->Outputs[0].ItemId, FindItemId("circuit_board"));
    CHECK_EQ(Circuit->Inputs[0].ItemId, FindItemId("iron_plate"));
    CHECK_EQ(Circuit->Inputs[1].ItemId, FindItemId("copper_cable"));

    const RecipeDef* Assembler = FindRecipeDef("assembler");
    REQUIRE(Assembler != nullptr);
    CHECK(IsHandStation(Assembler->Stations[0]));

    const TechDef* Advanced = FindTechDef("advanced_automation");
    REQUIRE(Advanced != nullptr);
    CHECK_EQ(Advanced->Route, TechRoute::Materials);
    CHECK_EQ(Advanced->PrerequisiteCount, static_cast<std::uint8_t>(3));
    for (std::uint8_t Index = 0; Index < Advanced->PrerequisiteCount; ++Index)
    {
        CHECK(Advanced->Prerequisites[Index] < Advanced->Id);
        CHECK(FindTechDef(Advanced->Prerequisites[Index]) != nullptr);
    }
}

TEST("data.tech_routes")
{
    using namespace World::Data;

    int Power = 0;
    int Logistics = 0;
    int Materials = 0;
    for (const TechDef& Tech : Techs)
    {
        switch (Tech.Route)
        {
        case TechRoute::Power:
            ++Power;
            break;
        case TechRoute::Logistics:
            ++Logistics;
            break;
        case TechRoute::Materials:
            ++Materials;
            break;
        }
    }
    CHECK(Power >= 8);
    CHECK(Logistics >= 8);
    CHECK(Materials >= 8);
    CHECK_EQ(Power + Logistics + Materials, static_cast<int>(Techs.size()));
}
