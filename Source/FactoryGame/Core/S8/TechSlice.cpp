// world - S8 P1 科技切片实现。
#include "FactoryGame/Core/S8/TechSlice.h"

#include "FactoryGame/Core/S7/BuildSystem.h"

#include <cstdio>
#include <string>
#include <vector>

namespace World::Game
{
namespace
{

struct FTechSeed
{
    const char* Key;
    const char* Label;
    const char* Route;
    std::uint16_t Cost;
};

// 顺序 = 展示顺序；前置节点必须在依赖它的节点之前。
const FTechSeed TechSeeds[P1TechCount] = {
    {"stone_processing", "STONE PROCESSING", "materials", 10},
    {"metalworking", "METALWORKING", "materials", 20},
    {"circuitry", "CIRCUITRY", "materials", 35},
    {"steel_processing", "STEEL PROCESSING", "materials", 30},
    {"electric_motors", "ELECTRIC MOTORS", "materials", 40},
    {"research_basics", "RESEARCH BASICS", "materials", 35},
    {"defense_basics", "DEFENSE BASICS", "power", 25},
    {"turret_automation", "TURRET AUTOMATION", "power", 30},
    {"belt_2", "BELT II", "logistics", 20},
    {"belt_3", "BELT III", "logistics", 35},
};

const char* StarterKeys[P1StarterTechCount] = {"power_basics", "logistics_basics",
                                               "storage_basics"};

// S1 tech.json 的 startingUnlocks.recipes（S8 追加 lab_p1 / research_pack_hand）。
const char* StartingRecipeKeys[] = {
    "iron_ingot",     "copper_ingot",       "iron_plate", "copper_plate",
    "iron_gear",      "copper_cable",       "furnace",    "assembler",
    "lab_p1",         "research_pack_hand",
};

std::string RecipeKeyList(std::uint16_t TechId)
{
    const Data::TechDef* Tech = Sim::LookupTech(TechId);
    if (Tech == nullptr)
    {
        return std::string();
    }
    std::string Text;
    for (std::uint8_t Index = 0; Index < Tech->UnlockCount; ++Index)
    {
        const Data::RecipeDef* Recipe = Sim::LookupRecipe(Tech->Unlocks[Index]);
        if (Recipe == nullptr)
        {
            continue;
        }
        if (!Text.empty())
        {
            Text += ",";
        }
        Text += std::string(Recipe->Key);
    }
    return Text;
}

const char* TechRouteKey(Data::TechRoute Route) noexcept
{
    switch (Route)
    {
    case Data::TechRoute::Power:
        return "power";
    case Data::TechRoute::Logistics:
        return "logistics";
    case Data::TechRoute::Materials:
    default:
        return "materials";
    }
}

} // namespace

const std::array<FP1TechInfo, P1TechCount>& GetP1Techs()
{
    static const std::array<FP1TechInfo, P1TechCount> Infos = []
    {
        std::array<FP1TechInfo, P1TechCount> Out{};
        for (int32_t Index = 0; Index < P1TechCount; ++Index)
        {
            const FTechSeed& Seed = TechSeeds[Index];
            Out[static_cast<std::size_t>(Index)] = FP1TechInfo{
                Data::FindTechId(Seed.Key), Seed.Key, Seed.Label, Seed.Route, Seed.Cost};
        }
        return Out;
    }();
    return Infos;
}

const std::array<const char*, P1StarterTechCount>& GetP1StarterTechKeys()
{
    static const std::array<const char*, P1StarterTechCount> Keys = []
    {
        std::array<const char*, P1StarterTechCount> Out{};
        for (int32_t Index = 0; Index < P1StarterTechCount; ++Index)
        {
            Out[static_cast<std::size_t>(Index)] = StarterKeys[Index];
        }
        return Out;
    }();
    return Keys;
}

std::uint16_t FindTechIdByKey(std::string_view Key) noexcept
{
    return Data::FindTechId(Key);
}

bool IsP1Tech(std::uint16_t TechId) noexcept
{
    if (TechId == Data::InvalidId)
    {
        return false;
    }
    for (const FP1TechInfo& Info : GetP1Techs())
    {
        if (Info.TechId == TechId)
        {
            return true;
        }
    }
    return false;
}

bool IsP1StarterTech(std::uint16_t TechId) noexcept
{
    if (TechId == Data::InvalidId)
    {
        return false;
    }
    for (const char* Key : GetP1StarterTechKeys())
    {
        if (Data::FindTechId(Key) == TechId)
        {
            return true;
        }
    }
    return false;
}

void ApplyP1StarterTechs(Sim::SimWorld& World)
{
    for (const char* Key : GetP1StarterTechKeys())
    {
        World.MarkTechResearched(Data::FindTechId(Key));
    }
}

bool IsStartingRecipe(std::uint16_t RecipeId) noexcept
{
    static const std::vector<std::uint16_t> Starting = []
    {
        std::vector<std::uint16_t> Out;
        for (const char* Key : StartingRecipeKeys)
        {
            const std::uint16_t Id = Data::FindRecipeId(Key);
            if (Id != Data::InvalidId)
            {
                Out.push_back(Id);
            }
        }
        return Out;
    }();
    for (const std::uint16_t Id : Starting)
    {
        if (Id == RecipeId)
        {
            return true;
        }
    }
    return false;
}

bool IsRecipeUnlocked(const Sim::SimWorld& World, std::uint16_t RecipeId) noexcept
{
    if (RecipeId == Data::InvalidId)
    {
        return false;
    }
    if (IsStartingRecipe(RecipeId))
    {
        return true;
    }
    const Sim::TechState& Tech = World.GetTech();
    for (std::uint16_t TechId = 0; TechId < Data::Techs.size(); ++TechId)
    {
        if (!Tech.IsResearched(TechId))
        {
            continue;
        }
        const Data::TechDef* Def = Sim::LookupTech(TechId);
        if (Def == nullptr)
        {
            continue;
        }
        for (std::uint8_t Index = 0; Index < Def->UnlockCount; ++Index)
        {
            if (Def->Unlocks[Index] == RecipeId)
            {
                return true;
            }
        }
    }
    return false;
}

bool IsBuildItemUnlocked(const Sim::SimWorld& World, std::uint16_t BuildingItemId,
                         std::uint16_t* OutBlockingTech) noexcept
{
    const FBuildCost& Cost = GetBuildCost(BuildingItemId);
    const bool bUnlocked = Cost.RecipeId != Data::InvalidId && IsRecipeUnlocked(World, Cost.RecipeId);
    if (OutBlockingTech != nullptr)
    {
        *OutBlockingTech = Data::InvalidId;
        if (!bUnlocked)
        {
            // 先找 P1 切片里的节点（给出最相关的提示），再退回任意节点。
            for (int32_t Pass = 0; Pass < 2 && *OutBlockingTech == Data::InvalidId; ++Pass)
            {
                for (std::uint16_t TechId = 0; TechId < Data::Techs.size(); ++TechId)
                {
                    if (Pass == 0 && !IsP1Tech(TechId))
                    {
                        continue;
                    }
                    const Data::TechDef* Def = Sim::LookupTech(TechId);
                    if (Def == nullptr)
                    {
                        continue;
                    }
                    for (std::uint8_t Index = 0; Index < Def->UnlockCount; ++Index)
                    {
                        if (Def->Unlocks[Index] == Cost.RecipeId)
                        {
                            *OutBlockingTech = TechId;
                            break;
                        }
                    }
                    if (*OutBlockingTech != Data::InvalidId)
                    {
                        break;
                    }
                }
            }
        }
    }
    return bUnlocked;
}

std::string BuildLockReason(const Sim::SimWorld& World, std::uint16_t BuildingItemId)
{
    std::uint16_t BlockingTech = Data::InvalidId;
    if (IsBuildItemUnlocked(World, BuildingItemId, &BlockingTech))
    {
        return std::string();
    }
    if (BlockingTech == Data::InvalidId)
    {
        return "LOCKED: NO BUILD RECIPE";
    }
    const Data::TechDef* Tech = Sim::LookupTech(BlockingTech);
    return std::string("LOCKED: RESEARCH ") + (Tech != nullptr ? std::string(Tech->Key)
                                                               : std::string("unknown"));
}

std::string FormatTechStatus(const Sim::SimWorld& World)
{
    const Sim::TechState& Tech = World.GetTech();
    const int32_t Researched = CountResearchedTechs(World);
    const int32_t Total = static_cast<int32_t>(Data::Techs.size());
    char Buffer[256];
    if (Tech.CurrentTech != Data::InvalidId)
    {
        const Data::TechDef* Def = Sim::LookupTech(Tech.CurrentTech);
        std::snprintf(Buffer, sizeof(Buffer), "TECH %d/%d  RESEARCH %s %u/%u", Researched,
                      Total, Def != nullptr ? std::string(Def->Key).c_str() : "?",
                      static_cast<unsigned>(Tech.Points),
                      static_cast<unsigned>(Def != nullptr ? Def->Cost : 0u));
        return std::string(Buffer);
    }

    const std::uint16_t Next = NextAvailableTech(World);
    if (Next != Data::InvalidId)
    {
        const Data::TechDef* Def = Sim::LookupTech(Next);
        std::snprintf(Buffer, sizeof(Buffer), "TECH %d/%d  IDLE  NEXT %s cost=%u  POINTS %u",
                      Researched, Total, Def != nullptr ? std::string(Def->Key).c_str() : "?",
                      static_cast<unsigned>(Def != nullptr ? Def->Cost : 0u),
                      static_cast<unsigned>(Tech.Points));
        return std::string(Buffer);
    }
    std::snprintf(Buffer, sizeof(Buffer), "TECH %d/%d  ALL TECHS RESEARCHED", Researched, Total);
    return std::string(Buffer);
}

std::string FormatTechList(const Sim::SimWorld& World)
{
    const Sim::TechState& Tech = World.GetTech();
    std::string Text;
    for (const Data::TechDef& Def : Data::Techs)
    {
        const bool bResearched = Tech.IsResearched(Def.Id);
        const bool bCurrent = Tech.CurrentTech == Def.Id;
        const char* State = bResearched
                                ? "done"
                                : (bCurrent ? "running"
                                            : (Tech.CanStart(Def.Id) ? "available" : "locked"));
        Text += std::string(bResearched ? "[x] " : (bCurrent ? "[>] " : "[ ] ")) +
                std::string(Def.Key) + " cost=" + std::to_string(Def.Cost) + " route=" +
                TechRouteKey(Def.Route) +
                (IsP1Tech(Def.Id) ? " p1=1" : " p1=0") + " state=" + State +
                " unlocks=" + RecipeKeyList(Def.Id) + "\n";
    }
    Text += std::string("starters: ");
    for (const char* Key : GetP1StarterTechKeys())
    {
        const std::uint16_t Id = Data::FindTechId(Key);
        Text += std::string(Tech.IsResearched(Id) ? "[x] " : "[ ] ") + Key + " ";
    }
    Text += "| points=" + std::to_string(Tech.Points);
    return Text;
}

std::uint16_t NextAvailableP1Tech(const Sim::SimWorld& World) noexcept
{
    const Sim::TechState& Tech = World.GetTech();
    for (const FP1TechInfo& Info : GetP1Techs())
    {
        if (!Tech.IsResearched(Info.TechId) && Tech.CanStart(Info.TechId))
        {
            return Info.TechId;
        }
    }
    return Data::InvalidId;
}

std::uint16_t NextAvailableTech(const Sim::SimWorld& World) noexcept
{
    // P1 切片优先：开局/中期 HUD 的「下一解锁」仍然按 S8 的推荐顺序走。
    const std::uint16_t SliceNext = NextAvailableP1Tech(World);
    if (SliceNext != Data::InvalidId)
    {
        return SliceNext;
    }
    const Sim::TechState& Tech = World.GetTech();
    for (const Data::TechDef& Def : Data::Techs)
    {
        if (!Tech.IsResearched(Def.Id) && Tech.CanStart(Def.Id))
        {
            return Def.Id;
        }
    }
    return Data::InvalidId;
}

int32_t CountResearchedP1Techs(const Sim::SimWorld& World) noexcept
{
    int32_t Count = 0;
    const Sim::TechState& Tech = World.GetTech();
    for (const FP1TechInfo& Info : GetP1Techs())
    {
        if (Tech.IsResearched(Info.TechId))
        {
            ++Count;
        }
    }
    return Count;
}

int32_t CountResearchedTechs(const Sim::SimWorld& World) noexcept
{
    int32_t Count = 0;
    const Sim::TechState& Tech = World.GetTech();
    for (const Data::TechDef& Def : Data::Techs)
    {
        if (Tech.IsResearched(Def.Id))
        {
            ++Count;
        }
    }
    return Count;
}

} // namespace World::Game
