// world - S1 数据表冒烟检查实现（引擎无关，只依赖 constexpr 生成头）。
#include "DataTablesSmoke.h"

#include "Generated/DataTables.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace World::Data
{
namespace
{

class SmokeCheck
{
public:
    explicit SmokeCheck(DataTablesSmokeResult& InResult) noexcept
        : Result(InResult)
    {
    }

    void Expect(bool bCondition, std::string_view Message) noexcept
    {
        if (!bCondition)
        {
            ++Result.ErrorCount;
            if (Result.FirstError.empty())
            {
                Result.FirstError = Message;
            }
        }
    }

private:
    DataTablesSmokeResult& Result;
};

void CheckItems(SmokeCheck& Check)
{
    for (std::size_t Index = 0; Index < Items.size(); ++Index)
    {
        const ItemDef& Item = Items[Index];
        Check.Expect(Item.Id == static_cast<std::uint16_t>(Index), "item id must equal its index");
        Check.Expect(!Item.Key.empty(), "item key must not be empty");
        Check.Expect(!Item.Name.empty(), "item name must not be empty");
        Check.Expect(Item.StackSize > 0, "item stack size must be positive");
        Check.Expect(
            static_cast<std::uint8_t>(Item.Category) <= static_cast<std::uint8_t>(ItemCategory::Building),
            "item category out of range");

        for (std::size_t Other = Index + 1; Other < Items.size(); ++Other)
        {
            Check.Expect(Item.Key != Items[Other].Key, "duplicate item key");
        }
    }

    // building 物品与机器建造物品一一对应（S13.3 起经 MachineDef.BuildItemId 映射；
    // 管道 3 档 + 泵复用 管道 I/II/III，所以同名约定放宽为「每台机器一个有效建造物品」）。
    for (const ItemDef& Item : Items)
    {
        if (Item.Category != ItemCategory::Building)
        {
            continue;
        }
        bool bUsedAsBuildItem = false;
        for (const MachineDef& Machine : Machines)
        {
            if (Machine.BuildItemId == Item.Id)
            {
                bUsedAsBuildItem = true;
                break;
            }
        }
        Check.Expect(bUsedAsBuildItem, "building item is not the build item of any machine");
    }
}

void CheckMachines(SmokeCheck& Check)
{
    for (std::size_t Index = 0; Index < Machines.size(); ++Index)
    {
        const MachineDef& Machine = Machines[Index];
        Check.Expect(Machine.Id == static_cast<std::uint16_t>(Index), "machine id must equal its index");
        Check.Expect(!Machine.Key.empty(), "machine key must not be empty");
        Check.Expect(Machine.Width >= 1 && Machine.Width <= 5, "machine width out of range");
        Check.Expect(Machine.Height >= 1 && Machine.Height <= 5, "machine height out of range");
        Check.Expect(Machine.ConsumeKw >= 0, "machine power consumption must not be negative");
        Check.Expect(Machine.ProduceKw >= 0, "machine power production must not be negative");
        Check.Expect(
            static_cast<std::uint8_t>(Machine.Kind) <= static_cast<std::uint8_t>(MachineKind::Pipe),
            "machine kind out of range");

        const ItemDef* BuildItem = FindItemDef(Machine.BuildItemId);
        Check.Expect(BuildItem != nullptr, "machine has no building item");
        if (BuildItem != nullptr)
        {
            Check.Expect(BuildItem->Category == ItemCategory::Building, "machine item must be category building");
        }

        for (std::size_t Other = Index + 1; Other < Machines.size(); ++Other)
        {
            Check.Expect(Machine.Key != Machines[Other].Key, "duplicate machine key");
        }

        for (std::uint8_t FuelIndex = 0; FuelIndex < Machine.FuelItemCount; ++FuelIndex)
        {
            const ItemDef* Fuel = FindItemDef(Machine.FuelItems[FuelIndex]);
            Check.Expect(Fuel != nullptr, "machine fuel item does not exist");
            if (Fuel != nullptr)
            {
                Check.Expect(Fuel->FuelValue > 0, "machine fuel item needs a positive fuel value");
            }
        }
    }

    // 传送带：标准三档齐全、tier 与速度严格递增。
    // S11 起允许「同档的流量控制件」（分流器/合流器，kind=belt）以传送带直通方式登记：
    // 它们必须复用某个标准档的 (tier, speedPerSecond)，不是新档位。
    struct FStandardBelt
    {
        bool bFound = false;
        std::int32_t Speed = 0;
    };
    std::array<FStandardBelt, 3> Standard{};
    for (const MachineDef& Machine : Machines)
    {
        if (Machine.Kind != MachineKind::Belt)
        {
            continue;
        }
        if (Machine.BeltTier < 1 || Machine.BeltTier > Standard.size())
        {
            Check.Expect(false, "belt tier out of range");
            continue;
        }
        FStandardBelt& Slot = Standard[static_cast<std::size_t>(Machine.BeltTier - 1)];
        if (!Slot.bFound)
        {
            Slot.bFound = true;
            Slot.Speed = Machine.BeltSpeedPerSecond;
        }
        else
        {
            Check.Expect(Machine.BeltSpeedPerSecond == Slot.Speed,
                         "belt placeholders must reuse a standard tier speed");
        }
    }
    for (std::size_t Tier = 0; Tier < Standard.size(); ++Tier)
    {
        Check.Expect(Standard[Tier].bFound, "missing standard belt tier (1..3)");
        if (Tier > 0 && Standard[Tier - 1].bFound && Standard[Tier].bFound)
        {
            Check.Expect(Standard[Tier - 1].Speed < Standard[Tier].Speed,
                         "belt speed must strictly increase");
        }
    }

    // 管道（S13.3）：标准三档齐全、流量严格递增；额外条目必须是复用标准档的泵。
    struct FStandardPipe
    {
        bool bFound = false;
        std::int32_t Flow = 0;
    };
    std::array<FStandardPipe, 3> StandardPipes{};
    bool bHasPump = false;
    for (const MachineDef& Machine : Machines)
    {
        if (Machine.Kind != MachineKind::Pipe)
        {
            continue;
        }
        if (Machine.PipeTier < 1 || Machine.PipeTier > StandardPipes.size())
        {
            Check.Expect(false, "pipe tier out of range");
            continue;
        }
        FStandardPipe& Slot = StandardPipes[static_cast<std::size_t>(Machine.PipeTier - 1)];
        if (!Slot.bFound)
        {
            Slot.bFound = true;
            Slot.Flow = Machine.PipeFlowPerSecond;
        }
        else
        {
            Check.Expect(Machine.PipeFlowPerSecond == Slot.Flow,
                         "pipe definitions must reuse a standard tier flow");
        }
        if (Machine.bPipePump)
        {
            bHasPump = true;
        }
    }
    for (std::size_t Tier = 0; Tier < StandardPipes.size(); ++Tier)
    {
        Check.Expect(StandardPipes[Tier].bFound, "missing standard pipe tier (1..3)");
        if (Tier > 0 && StandardPipes[Tier - 1].bFound && StandardPipes[Tier].bFound)
        {
            Check.Expect(StandardPipes[Tier - 1].Flow < StandardPipes[Tier].Flow,
                         "pipe flow must strictly increase");
        }
    }
    Check.Expect(bHasPump, "missing pipe pump definition");

    // 每台机器必须有建造配方输出它的建造物品（BuildItemId）。
    for (const MachineDef& Machine : Machines)
    {
        const ItemDef* BuildItem = FindItemDef(Machine.BuildItemId);
        bool bHasBuildRecipe = false;
        for (const RecipeDef& Recipe : Recipes)
        {
            for (std::uint8_t OutputIndex = 0; OutputIndex < Recipe.OutputCount; ++OutputIndex)
            {
                if (BuildItem != nullptr && Recipe.Outputs[OutputIndex].ItemId == BuildItem->Id)
                {
                    bHasBuildRecipe = true;
                }
            }
        }
        Check.Expect(bHasBuildRecipe, "machine has no build recipe");
    }
}

void CheckRecipes(SmokeCheck& Check)
{
    for (std::size_t Index = 0; Index < Recipes.size(); ++Index)
    {
        const RecipeDef& Recipe = Recipes[Index];
        Check.Expect(Recipe.Id == static_cast<std::uint16_t>(Index), "recipe id must equal its index");
        Check.Expect(!Recipe.Key.empty(), "recipe key must not be empty");
        Check.Expect(Recipe.TimeTicks > 0, "recipe time must be positive");
        Check.Expect(
            static_cast<std::uint8_t>(Recipe.Category) <= static_cast<std::uint8_t>(RecipeCategory::Chemistry),
            "recipe category out of range");
        Check.Expect(Recipe.StationCount >= 1, "recipe needs at least one station");
        Check.Expect(Recipe.StationCount <= MaxRecipeStations, "recipe station overflow");
        Check.Expect(Recipe.InputCount >= 1, "recipe needs at least one input");
        Check.Expect(Recipe.InputCount <= MaxRecipeInputs, "recipe input overflow");
        Check.Expect(Recipe.OutputCount >= 1, "recipe needs at least one output");
        Check.Expect(Recipe.OutputCount <= MaxRecipeOutputs, "recipe output overflow");

        for (std::size_t Other = Index + 1; Other < Recipes.size(); ++Other)
        {
            Check.Expect(Recipe.Key != Recipes[Other].Key, "duplicate recipe key");
        }

        for (std::uint8_t StationIndex = 0; StationIndex < Recipe.StationCount; ++StationIndex)
        {
            const std::uint16_t StationId = Recipe.Stations[StationIndex];
            Check.Expect(
                StationId == HandStationId || FindMachineDef(StationId) != nullptr,
                "recipe station does not resolve");
        }

        for (std::uint8_t InputIndex = 0; InputIndex < Recipe.InputCount; ++InputIndex)
        {
            Check.Expect(FindItemDef(Recipe.Inputs[InputIndex].ItemId) != nullptr, "recipe input item missing");
            Check.Expect(Recipe.Inputs[InputIndex].Count > 0, "recipe input count must be positive");
        }
        for (std::uint8_t OutputIndex = 0; OutputIndex < Recipe.OutputCount; ++OutputIndex)
        {
            Check.Expect(FindItemDef(Recipe.Outputs[OutputIndex].ItemId) != nullptr, "recipe output item missing");
            Check.Expect(Recipe.Outputs[OutputIndex].Count > 0, "recipe output count must be positive");
        }

        if (Recipe.AlternativeOf != InvalidId)
        {
            const RecipeDef* Base = FindRecipeDef(Recipe.AlternativeOf);
            Check.Expect(Base != nullptr, "alternative recipe target missing");
            if (Base != nullptr)
            {
                Check.Expect(Base->AlternativeOf == InvalidId, "alternative recipe must target a base recipe");
            }
        }
    }
}

void CheckTechs(SmokeCheck& Check)
{
    std::array<bool, Recipes.size()> Unlocked{};

    for (const std::uint16_t RecipeId : StartingRecipes)
    {
        Check.Expect(FindRecipeDef(RecipeId) != nullptr, "starting recipe does not resolve");
        if (RecipeId < Unlocked.size())
        {
            Check.Expect(!Unlocked[RecipeId], "recipe unlocked twice");
            Unlocked[RecipeId] = true;
        }
    }

    std::array<int, 3> RouteCounts{};
    for (std::size_t Index = 0; Index < Techs.size(); ++Index)
    {
        const TechDef& Tech = Techs[Index];
        Check.Expect(Tech.Id == static_cast<std::uint16_t>(Index), "tech id must equal its index");
        Check.Expect(!Tech.Key.empty(), "tech key must not be empty");
        Check.Expect(Tech.Cost > 0, "tech cost must be positive");
        Check.Expect(Tech.PrerequisiteCount <= MaxTechPrerequisites, "tech prerequisite overflow");
        Check.Expect(Tech.UnlockCount >= 1, "tech must unlock at least one recipe");
        Check.Expect(Tech.UnlockCount <= MaxTechUnlocks, "tech unlock overflow");

        for (std::size_t Other = Index + 1; Other < Techs.size(); ++Other)
        {
            Check.Expect(Tech.Key != Techs[Other].Key, "duplicate tech key");
        }

        const std::uint8_t RouteIndex = static_cast<std::uint8_t>(Tech.Route);
        Check.Expect(RouteIndex < RouteCounts.size(), "tech route out of range");
        if (RouteIndex < RouteCounts.size())
        {
            ++RouteCounts[RouteIndex];
        }

        for (std::uint8_t PrereqIndex = 0; PrereqIndex < Tech.PrerequisiteCount; ++PrereqIndex)
        {
            const std::uint16_t PrereqId = Tech.Prerequisites[PrereqIndex];
            Check.Expect(PrereqId < Tech.Id, "tech prerequisites must precede the tech (topological order)");
        }

        for (std::uint8_t UnlockIndex = 0; UnlockIndex < Tech.UnlockCount; ++UnlockIndex)
        {
            const std::uint16_t RecipeId = Tech.Unlocks[UnlockIndex];
            Check.Expect(FindRecipeDef(RecipeId) != nullptr, "tech unlock recipe missing");
            if (RecipeId < Unlocked.size())
            {
                Check.Expect(!Unlocked[RecipeId], "recipe unlocked twice");
                Unlocked[RecipeId] = true;
            }
        }
    }

    for (const bool bUnlocked : Unlocked)
    {
        Check.Expect(bUnlocked, "recipe is neither starting nor unlocked by a tech");
    }

    for (const int RouteCount : RouteCounts)
    {
        Check.Expect(RouteCount >= 8, "each tech route needs at least 8 nodes");
    }
}

} // namespace

DataTablesSmokeResult RunDataTablesSmoke()
{
    DataTablesSmokeResult Result;
    Result.ItemCount = static_cast<std::uint32_t>(Items.size());
    Result.MachineCount = static_cast<std::uint32_t>(Machines.size());
    Result.RecipeCount = static_cast<std::uint32_t>(Recipes.size());
    Result.TechCount = static_cast<std::uint32_t>(Techs.size());

    SmokeCheck Check(Result);
    CheckItems(Check);
    CheckMachines(Check);
    CheckRecipes(Check);
    CheckTechs(Check);

    Result.bOk = Result.ErrorCount == 0;
    return Result;
}

} // namespace World::Data
