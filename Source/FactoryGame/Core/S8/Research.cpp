// world - S8 研究流程实现。
#include "FactoryGame/Core/S8/Research.h"

#include "FactorySim/Core/Sim/SimWorld.h"

namespace World::Game
{

void FResearchModel::Reset()
{
    LastResearched.fill(false);
    bHasSnapshot = false;
    RecentUnlocks.clear();
}

void FResearchModel::InitializeP1(Sim::SimWorld& World)
{
    ApplyP1StarterTechs(World);
    Reset();
    // 把起始知识记进快照，避免下一次 PollUnlocks 把它们当成「刚完成」。
    for (std::uint16_t TechId = 0; TechId < Data::Techs.size(); ++TechId)
    {
        LastResearched[TechId] = World.GetTech().IsResearched(TechId);
    }
    bHasSnapshot = true;
}

bool FResearchModel::StartTech(Sim::SimWorld& World, std::uint16_t TechId,
                               std::string* OutError)
{
    const Data::TechDef* Tech = Sim::LookupTech(TechId);
    if (Tech == nullptr)
    {
        if (OutError != nullptr)
        {
            *OutError = "unknown tech id";
        }
        return false;
    }
    // S11：科技表全量开放（科技树展示/研究全部节点），只保留「已研究/研究中/前置」三条规则。
    if (World.GetTech().IsResearched(TechId))
    {
        if (OutError != nullptr)
        {
            *OutError = std::string(Tech->Key) + " is already researched";
        }
        return false;
    }
    if (World.GetTech().CurrentTech != Data::InvalidId &&
        World.GetTech().CurrentTech != TechId)
    {
        if (OutError != nullptr)
        {
            *OutError = "another tech is already being researched";
        }
        return false;
    }
    if (!World.GetTech().CanStart(TechId))
    {
        if (OutError != nullptr)
        {
            *OutError = "prerequisites not researched";
        }
        return false;
    }

    World.Enqueue(Sim::SimCommand::StartResearch(TechId));
    if (OutError != nullptr)
    {
        OutError->clear();
    }
    return true;
}

bool FResearchModel::StartNext(Sim::SimWorld& World, std::string* OutError)
{
    // P1 切片顺序优先；S11 起切片研究完后继续按科技表顺序找下一个可研究节点。
    const std::uint16_t Next = NextAvailableTech(World);
    if (Next == Data::InvalidId)
    {
        if (OutError != nullptr)
        {
            *OutError = "no tech is currently available";
        }
        return false;
    }
    return StartTech(World, Next, OutError);
}

const std::vector<std::string>& FResearchModel::PollUnlocks(const Sim::SimWorld& World)
{
    RecentUnlocks.clear();
    const Sim::TechState& Tech = World.GetTech();
    if (!bHasSnapshot)
    {
        for (std::uint16_t TechId = 0; TechId < Data::Techs.size(); ++TechId)
        {
            LastResearched[TechId] = Tech.IsResearched(TechId);
        }
        bHasSnapshot = true;
        return RecentUnlocks;
    }

    for (std::uint16_t TechId = 0; TechId < Data::Techs.size(); ++TechId)
    {
        const bool bNow = Tech.IsResearched(TechId);
        if (bNow && !LastResearched[TechId])
        {
            const Data::TechDef* Def = Sim::LookupTech(TechId);
            std::string Line = "RESEARCHED " + std::string(Def != nullptr ? Def->Key : "unknown");
            if (Def != nullptr && Def->UnlockCount > 0)
            {
                Line += " unlocks";
                for (std::uint8_t Index = 0; Index < Def->UnlockCount; ++Index)
                {
                    const Data::RecipeDef* Recipe = Sim::LookupRecipe(Def->Unlocks[Index]);
                    if (Recipe != nullptr)
                    {
                        Line += " " + std::string(Recipe->Key);
                    }
                }
            }
            RecentUnlocks.push_back(Line);
        }
        LastResearched[TechId] = bNow;
    }
    return RecentUnlocks;
}

} // namespace World::Game
