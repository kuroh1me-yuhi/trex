// world - S7 建造系统实现。
#include "FactoryGame/Core/S7/BuildSystem.h"

#include <algorithm>
#include <cstdio>
#include <iterator>

namespace World::Game
{
namespace
{

// 建造栏的固定顺序 = 1..N 数字键 / [ ] 循环顺序。
// Key 是机器 Id；建造物品取 MachineDef::BuildItemId（S13.3 起管道复用 管道 I/II/III 物品），
// 这样在表尾追加机器不会让任何一条建造项指错 DefId/ItemId（S11 扩到 22 种，S13.3 扩到 23 种）。
struct FBuildSeed
{
    const char* Key;
    const char* Label;
    bool bBelt;
    bool bPipe;
    std::uint8_t Tier;
};

const FBuildSeed BuildSeeds[] = {
    // 任务要求的 5 台机器
    {"miner", "MINER", false, false, 1},
    {"furnace", "FURNACE", false, false, 1},
    {"assembler", "ASSEMBLER", false, false, 1},
    {"pipe_t1", "PIPE", false, true, 1},
    {"chest", "CHEST", false, false, 1},
    // 产线要通电 / 搬运，这 3 个也必须可造（game/11 §5）
    {"inserter", "INSERTER", false, false, 1},
    {"generator", "GENERATOR", false, false, 1},
    {"power_pole", "POLE", false, false, 1},
    // S8 P1：研究所 / 机枪塔 / 墙 / 管道 II·III / 铸造厂（科技解锁）
    {"lab", "LAB", false, false, 1},
    {"gun_turret", "TURRET", false, false, 1},
    {"wall", "WALL", false, false, 1},
    {"pipe_t2", "PIPE II", false, true, 2},
    {"pipe_t3", "PIPE III", false, true, 3},
    {"foundry", "FOUNDRY", false, false, 1},
    // S11：8 台工厂变体（T2 六台 + 分流/合流）
    // S12：splitter / merger 走 BuildMachine（1×1 流量控制机器实体），不再按传送带直通建造。
    {"assembler_2", "ASSEMBLER II", false, false, 1},
    {"furnace_2", "FURNACE II", false, false, 1},
    {"crusher_2", "CRUSHER II", false, false, 1},
    {"storage_tank_2", "TANK II", false, false, 1},
    {"chemical_plant_2", "CHEMICAL II", false, false, 1},
    {"refinery", "REFINERY", false, false, 1},
    {"splitter", "SPLITTER", false, false, 1},
    {"merger", "MERGER", false, false, 1},
    // S13.3：管道泵（压力源；建在管线上）
    {"pipe_pump", "PUMP", false, true, 1},
};

static_assert(std::size(BuildSeeds) == static_cast<std::size_t>(BuildDefCount),
              "BuildSeeds must match BuildDefCount");

std::string ItemText(const Sim::ItemStack& Stack)
{
    const Data::ItemDef* Def = Sim::LookupItem(Stack.ItemId);
    const char* Key = Def != nullptr ? Def->Key.data() : "item";
    char Buffer[96];
    std::snprintf(Buffer, sizeof(Buffer), "%s x%u", Key, static_cast<unsigned>(Stack.Count));
    return std::string(Buffer);
}

std::string JoinStacks(const Sim::ItemStack* Stacks, int32_t Count, const char* Sep)
{
    std::string Text;
    for (int32_t Index = 0; Index < Count; ++Index)
    {
        if (!Text.empty())
        {
            Text += Sep;
        }
        Text += ItemText(Stacks[Index]);
    }
    return Text;
}

} // namespace

// ---- 清单 8/9/10：建造栏分类 / 机械子类 / 尺寸筛选（外部链接，供 UI 与测试共用） ----
const char* BuildFilterName(EBuildFilter Filter) noexcept
{
    switch (Filter)
    {
    case EBuildFilter::All: return "全部";
    case EBuildFilter::CategoryBuilding: return "建筑";
    case EBuildFilter::CategoryMachine: return "机械";
    case EBuildFilter::CategoryDecoration: return "装饰";
    case EBuildFilter::CategoryVehicle: return "载具";
    case EBuildFilter::GroupShaping: return "形变";
    case EBuildFilter::GroupReaction: return "反应";
    case EBuildFilter::GroupSynthesis: return "合成";
    case EBuildFilter::GroupStorage: return "存储";
    case EBuildFilter::GroupPower: return "发电/导线";
    case EBuildFilter::GroupOther: return "其它";
    case EBuildFilter::SizeSmall: return "小型";
    case EBuildFilter::SizeLarge: return "大型";
    case EBuildFilter::SizeMega: return "巨构";
    case EBuildFilter::SizeOrbital: return "天体";
    case EBuildFilter::Count: break;
    }
    return "?";
}

bool BuildDefMatchesFilter(const FBuildDef& Def, EBuildFilter Filter) noexcept
{
    if (Filter == EBuildFilter::All)
    {
        return true;
    }
    const Data::MachineDef* Machine = Def.DefId != Data::InvalidId
                                          ? Data::FindMachineDef(Def.DefId)
                                          : nullptr;
    if (Machine == nullptr)
    {
        return false;
    }
    switch (Filter)
    {
    case EBuildFilter::CategoryBuilding: return Machine->Category == Data::MachineCategory::Building;
    case EBuildFilter::CategoryMachine: return Machine->Category == Data::MachineCategory::Machine;
    case EBuildFilter::CategoryDecoration: return Machine->Category == Data::MachineCategory::Decoration;
    case EBuildFilter::CategoryVehicle: return Machine->Category == Data::MachineCategory::Vehicle;
    case EBuildFilter::GroupShaping: return Machine->Group == Data::MachineGroup::Shaping;
    case EBuildFilter::GroupReaction: return Machine->Group == Data::MachineGroup::Reaction;
    case EBuildFilter::GroupSynthesis: return Machine->Group == Data::MachineGroup::Synthesis;
    case EBuildFilter::GroupStorage: return Machine->Group == Data::MachineGroup::Storage;
    case EBuildFilter::GroupPower: return Machine->Group == Data::MachineGroup::Power;
    case EBuildFilter::GroupOther: return Machine->Group == Data::MachineGroup::Other;
    case EBuildFilter::SizeSmall: return Machine->Size == Data::MachineSize::Small;
    case EBuildFilter::SizeLarge: return Machine->Size == Data::MachineSize::Large;
    case EBuildFilter::SizeMega: return Machine->Size == Data::MachineSize::Mega;
    case EBuildFilter::SizeOrbital: return Machine->Size == Data::MachineSize::Orbital;
    case EBuildFilter::All:
    case EBuildFilter::Count: break;
    }
    return false;
}

const char* BuildIssueKey(EBuildIssue Issue) noexcept
{
    switch (Issue)
    {
    case EBuildIssue::Ok:
        return "ok";
    case EBuildIssue::NoSelection:
        return "no_selection";
    case EBuildIssue::OutOfBounds:
        return "out_of_bounds";
    case EBuildIssue::Occupied:
        return "occupied";
    case EBuildIssue::Ocean:
        return "ocean";
    case EBuildIssue::NoOre:
        return "no_ore";
    case EBuildIssue::NotEnoughResources:
        return "not_enough_resources";
    case EBuildIssue::InvalidDef:
        return "invalid_def";
    case EBuildIssue::NothingHere:
        return "nothing_here";
    case EBuildIssue::Locked:
        return "locked";
    }
    return "unknown";
}

const char* BuildIssueText(EBuildIssue Issue) noexcept
{
    switch (Issue)
    {
    case EBuildIssue::Ok:
        return "READY";
    case EBuildIssue::NoSelection:
        return "NO BUILD SELECTED";
    case EBuildIssue::OutOfBounds:
        return "OUT OF BOUNDS";
    case EBuildIssue::Occupied:
        return "TILE OCCUPIED";
    case EBuildIssue::Ocean:
        return "CANNOT BUILD ON OCEAN";
    case EBuildIssue::NoOre:
        return "MINER NEEDS ORE";
    case EBuildIssue::NotEnoughResources:
        return "NOT ENOUGH RESOURCES";
    case EBuildIssue::InvalidDef:
        return "INVALID BUILD";
    case EBuildIssue::NothingHere:
        return "NOTHING TO DEMOLISH";
    case EBuildIssue::Locked:
        return "TECH LOCKED";
    }
    return "UNKNOWN";
}

const std::array<FBuildDef, BuildDefCount>& GetBuildDefs()
{
    static const std::array<FBuildDef, BuildDefCount> Defs = []
    {
        std::array<FBuildDef, BuildDefCount> Out{};
        for (int32_t Index = 0; Index < BuildDefCount; ++Index)
        {
            const FBuildSeed& Seed = BuildSeeds[static_cast<std::size_t>(Index)];
            const std::uint16_t DefId = Data::FindMachineId(Seed.Key);
            const Data::MachineDef* Def = Sim::LookupMachine(DefId);
            // S13.3：建造物品来自 MachineDef::BuildItemId（管道复用 管道 I/II/III）。
            const std::uint16_t ItemId = Def != nullptr ? Def->BuildItemId : Data::InvalidId;
            Out[static_cast<std::size_t>(Index)] = FBuildDef{DefId, ItemId, Seed.Key, Seed.Label,
                                                             Seed.bBelt, Seed.bPipe, Seed.Tier};
        }
        return Out;
    }();
    return Defs;
}

const FBuildCost& GetBuildCost(std::uint16_t BuildingItemId)
{
    static const std::array<FBuildCost, Data::Items.size()> Costs = []
    {
        std::array<FBuildCost, Data::Items.size()> Out{};
        for (std::size_t Index = 0; Index < Out.size(); ++Index)
        {
            const std::uint16_t ItemId = static_cast<std::uint16_t>(Index);
            const Data::RecipeDef* Best = nullptr;
            bool bBestHand = false;
            for (const Data::RecipeDef& Recipe : Data::Recipes)
            {
                bool bProduces = false;
                for (std::uint8_t Slot = 0; Slot < Recipe.OutputCount; ++Slot)
                {
                    if (Recipe.Outputs[Slot].ItemId == ItemId)
                    {
                        bProduces = true;
                        break;
                    }
                }
                if (!bProduces)
                {
                    continue;
                }
                bool bHand = false;
                for (std::uint8_t Slot = 0; Slot < Recipe.StationCount; ++Slot)
                {
                    if (Recipe.Stations[Slot] == Data::HandStationId)
                    {
                        bHand = true;
                        break;
                    }
                }
                if (Best == nullptr || (bHand && !bBestHand))
                {
                    Best = &Recipe;
                    bBestHand = bHand;
                    if (bHand)
                    {
                        break; // 手搓配方优先
                    }
                }
            }
            if (Best != nullptr)
            {
                FBuildCost& Cost = Out[Index];
                Cost.RecipeId = Best->Id;
                Cost.bHandRecipe = bBestHand;
                Cost.Count = Best->InputCount;
                for (std::uint8_t Slot = 0; Slot < Best->InputCount; ++Slot)
                {
                    Cost.Parts[Slot] = Sim::ItemStack{Best->Inputs[Slot].ItemId, Best->Inputs[Slot].Count};
                }
            }
        }
        return Out;
    }();
    static const FBuildCost Empty{};
    if (BuildingItemId >= Costs.size())
    {
        return Empty;
    }
    return Costs[BuildingItemId];
}

FBuildSystem::FBuildSystem(Sim::SimWorld& InWorld, const WorldGen::TerrainGenerator& InTerrain,
                           FInventory& InInventory, FOreField& InOre)
    : World(InWorld), Terrain(InTerrain), Inventory(InInventory), Ore(InOre)
{
    SelectedIndex = 0;
    Selected = &GetBuildDefs()[0];
}

void FBuildSystem::SetStepHook(std::function<int()> InHook)
{
    StepHook = std::move(InHook);
}

void FBuildSystem::SetBuildGate(FBuildGate Gate)
{
    BuildGate = std::move(Gate);
}

int FBuildSystem::StepOnce()
{
    if (StepHook)
    {
        return StepHook();
    }
    return World.Step();
}

const FBuildDef* FBuildSystem::GetSelectedDef() const
{
    return Selected;
}

void FBuildSystem::SelectIndex(int32_t Index)
{
    if (BuildDefCount <= 0)
    {
        return;
    }
    int32_t Wrapped = Index % BuildDefCount;
    if (Wrapped < 0)
    {
        Wrapped += BuildDefCount;
    }
    SelectedIndex = Wrapped;
    Selected = &GetBuildDefs()[static_cast<std::size_t>(SelectedIndex)];
    Rotation = 0;
}

bool FBuildSystem::SelectBuildingItem(std::uint16_t ItemId)
{
    const std::array<FBuildDef, BuildDefCount>& Defs = GetBuildDefs();
    for (int32_t Index = 0; Index < BuildDefCount; ++Index)
    {
        if (Defs[static_cast<std::size_t>(Index)].ItemId == ItemId)
        {
            SelectIndex(Index);
            return true;
        }
    }
    return false;
}

void FBuildSystem::CycleSelection(int32_t Delta)
{
    SelectIndex(SelectedIndex + Delta);
}

void FBuildSystem::SetBuildFilter(EBuildFilter Filter)
{
    if (Filter == BuildFilter || Filter == EBuildFilter::Count)
    {
        return;
    }
    BuildFilter = Filter;
    // 切换筛选后如果当前选择不可见，自动跳到该筛选下的第一项，避免幽灵指向隐藏条目。
    const FBuildDef* Current = GetSelectedDef();
    if (Current != nullptr && BuildDefMatchesFilter(*Current, BuildFilter))
    {
        return;
    }
    const std::vector<int32_t> Visible = VisibleBuildIndices();
    if (!Visible.empty())
    {
        SelectIndex(Visible.front());
    }
}

EBuildFilter FBuildSystem::CycleBuildFilter(int32_t Delta)
{
    constexpr int32_t FilterCount = static_cast<int32_t>(EBuildFilter::Count);
    int32_t Next = (static_cast<int32_t>(BuildFilter) + Delta) % FilterCount;
    if (Next < 0)
    {
        Next += FilterCount;
    }
    SetBuildFilter(static_cast<EBuildFilter>(Next));
    return BuildFilter;
}

std::vector<int32_t> FBuildSystem::VisibleBuildIndices() const
{
    std::vector<int32_t> Out;
    const std::array<FBuildDef, BuildDefCount>& Defs = GetBuildDefs();
    for (int32_t Index = 0; Index < BuildDefCount; ++Index)
    {
        if (BuildDefMatchesFilter(Defs[static_cast<std::size_t>(Index)], BuildFilter))
        {
            Out.push_back(Index);
        }
    }
    return Out;
}

void FBuildSystem::CycleSelectionInFilter(int32_t Delta)
{
    const std::vector<int32_t> Visible = VisibleBuildIndices();
    if (Visible.empty())
    {
        return;
    }
    int32_t Pos = 0;
    for (std::size_t I = 0; I < Visible.size(); ++I)
    {
        if (Visible[I] == SelectedIndex)
        {
            Pos = static_cast<int32_t>(I);
            break;
        }
    }
    const int32_t Count = static_cast<int32_t>(Visible.size());
    Pos = (Pos + Delta) % Count;
    if (Pos < 0)
    {
        Pos += Count;
    }
    SelectIndex(Visible[static_cast<std::size_t>(Pos)]);
}

void FBuildSystem::Rotate()
{
    Rotation = static_cast<std::uint8_t>((Rotation + 1u) & 3u);
}

bool FBuildSystem::IsBuildableItem(std::uint16_t ItemId, std::uint16_t* OutDefId)
{
    const std::array<FBuildDef, BuildDefCount>& Defs = GetBuildDefs();
    for (const FBuildDef& Def : Defs)
    {
        if (Def.ItemId == ItemId)
        {
            if (OutDefId != nullptr)
            {
                *OutDefId = Def.DefId;
            }
            return true;
        }
    }
    return false;
}

FGhostState FBuildSystem::ValidateAt(std::int32_t X, std::int32_t Y) const
{
    return ValidateWith(X, Y, Rotation, Selected);
}

FGhostState FBuildSystem::ValidateWith(std::int32_t X, std::int32_t Y, std::uint8_t InRotation,
                                       const FBuildDef* Def) const
{
    FGhostState State;
    State.bVisible = true;
    State.Def = Def;
    State.X = X;
    State.Y = Y;
    State.Rotation = static_cast<std::uint8_t>(InRotation & 3u);

    if (Def == nullptr || Def->DefId == Data::InvalidId || Def->ItemId == Data::InvalidId)
    {
        State.Issue = EBuildIssue::NoSelection;
        State.Reason = BuildIssueText(State.Issue);
        return State;
    }

    const Data::MachineDef* MachineDef = Sim::LookupMachine(Def->DefId);
    if (MachineDef == nullptr)
    {
        State.Issue = EBuildIssue::InvalidDef;
        State.Reason = BuildIssueText(State.Issue);
        return State;
    }

    // 旋转奇数交换宽高（与 S3 Machine::EffectiveWidth/Height 的规则一致）。
    const bool bSwap = (State.Rotation & 1u) != 0;
    State.Width = bSwap ? MachineDef->Height : MachineDef->Width;
    State.Height = bSwap ? MachineDef->Width : MachineDef->Height;
    State.Width = std::max<std::int32_t>(1, State.Width);
    State.Height = std::max<std::int32_t>(1, State.Height);
    State.Cost = GetBuildCost(Def->ItemId);

    // 0) S8 科技门：未解锁的建造物在幽灵阶段就拦住（不扣材料）。
    if (BuildGate)
    {
        std::string GateReason;
        if (!BuildGate(State.Cost.RecipeId, Def->ItemId, &GateReason))
        {
            State.Issue = EBuildIssue::Locked;
            State.Reason = GateReason.empty() ? BuildIssueText(State.Issue) : GateReason;
            return State;
        }
    }

    // 1) 边界（S3 的软边界，避免把 int32 撑爆）。
    if (X < Sim::MinWorldTile || Y < Sim::MinWorldTile || X + State.Width - 1 > Sim::MaxWorldTile ||
        Y + State.Height - 1 > Sim::MaxWorldTile)
    {
        State.Issue = EBuildIssue::OutOfBounds;
        State.Reason = BuildIssueText(State.Issue);
        return State;
    }

    // 2) 占位：机器 / 传送带（S3 的地块索引唯一权威）。
    for (std::int32_t TileY = Y; TileY < Y + State.Height; ++TileY)
    {
        for (std::int32_t TileX = X; TileX < X + State.Width; ++TileX)
        {
            if (World.IsTileOccupied(TileX, TileY))
            {
                State.Issue = EBuildIssue::Occupied;
                State.Reason = BuildIssueText(State.Issue);
                return State;
            }
        }
    }

    // 3) 地基：海洋不能建（S2 的群系判定；高度只影响表现）。
    for (std::int32_t TileY = Y; TileY < Y + State.Height; ++TileY)
    {
        for (std::int32_t TileX = X; TileX < X + State.Width; ++TileX)
        {
            const WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(TileX, TileY);
            if (!WorldGen::IsLandBiome(Weights.Dominant()))
            {
                State.Issue = EBuildIssue::Ocean;
                State.Reason = BuildIssueText(State.Issue);
                return State;
            }
        }
    }

    // 4) 采矿机必须压在矿脉上（S2 → S7 的资源节点）。
    if (MachineDef->Kind == Data::MachineKind::Miner)
    {
        WorldGen::OreType Type = WorldGen::OreType::Magnetite;
        std::int32_t OreTiles = 0;
        if (!Ore.DominantOreInRect(X, Y, State.Width, State.Height, Type, &OreTiles) || OreTiles <= 0)
        {
            State.Issue = EBuildIssue::NoOre;
            State.Reason = BuildIssueText(State.Issue);
            return State;
        }
    }

    // 5) 材料。
    State.MissingCount = 0;
    for (int32_t Index = 0; Index < State.Cost.Count; ++Index)
    {
        const Sim::ItemStack& Part = State.Cost.Parts[static_cast<std::size_t>(Index)];
        if (Part.ItemId == Data::InvalidId || Part.Count == 0)
        {
            continue;
        }
        const std::int32_t Have = Inventory.CountOf(Part.ItemId);
        if (Have < static_cast<std::int32_t>(Part.Count))
        {
            State.Missing[static_cast<std::size_t>(State.MissingCount)] = Sim::ItemStack{
                Part.ItemId, static_cast<std::uint16_t>(Part.Count - Have)};
            ++State.MissingCount;
        }
    }
    if (State.MissingCount > 0)
    {
        State.Issue = EBuildIssue::NotEnoughResources;
        State.Reason = BuildIssueText(State.Issue);
        State.MissingText = JoinStacks(State.Missing.data(), State.MissingCount, ", ");
        return State;
    }

    State.bValid = true;
    State.Issue = EBuildIssue::Ok;
    State.Reason = BuildIssueText(State.Issue);
    return State;
}

FGhostState FBuildSystem::UpdateGhost(std::int32_t X, std::int32_t Y)
{
    Ghost = ValidateAt(X, Y);
    return Ghost;
}

FBuildOutcome FBuildSystem::Reject(EBuildIssue Issue, std::int32_t X, std::int32_t Y,
                                   const FBuildDef* Def, const char* Detail)
{
    FBuildOutcome Outcome;
    Outcome.bOk = false;
    Outcome.Issue = Issue;
    Outcome.Error = Detail != nullptr ? Detail : BuildIssueText(Issue);
    Outcome.X = X;
    Outcome.Y = Y;
    Outcome.DefId = Def != nullptr ? Def->DefId : Data::InvalidId;
    ++RejectedCount;
    LastActionText = std::string("rejected ") + BuildIssueKey(Issue) + " at (" + std::to_string(X) +
                     "," + std::to_string(Y) + "): " + Outcome.Error;
    return Outcome;
}

FBuildOutcome FBuildSystem::BuildAt(std::int32_t X, std::int32_t Y)
{
    return BuildWith(X, Y, Rotation, Selected, /*bConsumeCosts=*/true);
}

FBuildOutcome FBuildSystem::BuildWith(std::int32_t X, std::int32_t Y, std::uint8_t InRotation,
                                      const FBuildDef* Def, bool bConsumeCosts)
{
    const FGhostState Validated = ValidateWith(X, Y, InRotation, Def);
    if (!Validated.bValid)
    {
        return Reject(Validated.Issue, X, Y, Def, Validated.Reason.c_str());
    }

    const FBuildCost& Cost = Validated.Cost;
    int32_t Consumed = 0;
    if (bConsumeCosts)
    {
        const std::span<const Sim::ItemStack> Parts(Cost.Parts.data(),
                                                   static_cast<std::size_t>(Cost.Count));
        if (!Inventory.ConsumeCosts(Parts))
        {
            return Reject(EBuildIssue::NotEnoughResources, X, Y, Def, "not enough resources");
        }
        for (int32_t Index = 0; Index < Cost.Count; ++Index)
        {
            Consumed += Cost.Parts[static_cast<std::size_t>(Index)].Count;
        }
    }

    const std::uint8_t RotationValue = static_cast<std::uint8_t>(InRotation & 3u);
    if (Def->bPipe)
    {
        World.Enqueue(Sim::SimCommand::BuildPipe(X, Y, Def->DefId, RotationValue));
    }
    else if (Def->bBelt)
    {
        World.Enqueue(Sim::SimCommand::BuildBelt(X, Y, Def->Tier, RotationValue));
    }
    else
    {
        World.Enqueue(Sim::SimCommand::BuildMachine(X, Y, Def->DefId, RotationValue));
        // 采矿机：把产物设成脚点下最多的矿种（S2 矿脉 → S3 输出）。
        if (const Data::MachineDef* MachineDef = Sim::LookupMachine(Def->DefId))
        {
            if (MachineDef->Kind == Data::MachineKind::Miner)
            {
                WorldGen::OreType Type = WorldGen::OreType::Magnetite;
                const bool bSwap = (RotationValue & 1u) != 0;
                const std::int32_t Width = bSwap ? MachineDef->Height : MachineDef->Width;
                const std::int32_t Height = bSwap ? MachineDef->Width : MachineDef->Height;
                if (Ore.DominantOreInRect(X, Y, Width, Height, Type, nullptr))
                {
                    World.Enqueue(
                        Sim::SimCommand::SetMinerOutput(X, Y, WorldGen::OreItemId(Type)));
                }
            }
        }
    }

    StepOnce();

    const Sim::SimCommandType Expected =
        Def->bPipe   ? Sim::SimCommandType::BuildPipe
        : Def->bBelt ? Sim::SimCommandType::BuildBelt
                     : Sim::SimCommandType::BuildMachine;
    const Sim::CommandResult* BuildResult = nullptr;
    for (const Sim::CommandResult& Result : World.LastCommandResults())
    {
        if (Result.Command.Type == Expected && Result.Command.X == X && Result.Command.Y == Y)
        {
            BuildResult = &Result;
            break;
        }
    }

    FBuildOutcome Outcome;
    Outcome.X = X;
    Outcome.Y = Y;
    Outcome.DefId = Def->DefId;
    // C2：幽灵校验已经算好含旋转的足迹，直接带给调用方（放置压平用）。
    Outcome.Width = std::max(1, Validated.Width);
    Outcome.Height = std::max(1, Validated.Height);
    if (BuildResult != nullptr && BuildResult->bOk)
    {
        Outcome.bOk = true;
        Outcome.Issue = EBuildIssue::Ok;
        Outcome.EntityId = BuildResult->Value;
        Outcome.CostConsumed = Consumed;
        if (Def->bPipe)
        {
            ++BuiltPipes;
        }
        else if (Def->bBelt)
        {
            ++BuiltBelts;
        }
        else
        {
            ++BuiltMachines;
        }
        LastActionText = "built " + std::string(Def->Key) + " at (" + std::to_string(X) + "," +
                         std::to_string(Y) + ") rot=" + std::to_string(RotationValue) +
                         " cost=" + std::to_string(Consumed);
        return Outcome;
    }

    // S3 拒绝（占位校验和幽灵检查理论上一致，但读到新状态时可能不同）：退材料。
    if (bConsumeCosts && Consumed > 0)
    {
        int32_t Refunded = 0;
        RefundCost(Cost, &Refunded);
        (void)Refunded;
    }
    const char* Detail = BuildResult != nullptr && BuildResult->Error != nullptr
                             ? BuildResult->Error
                             : "command rejected";
    return Reject(EBuildIssue::InvalidDef, X, Y, Def, Detail);
}

void FBuildSystem::RefundCost(const FBuildCost& Cost, int32_t* OutRefunded)
{
    int32_t Refunded = 0;
    for (int32_t Index = 0; Index < Cost.Count; ++Index)
    {
        const Sim::ItemStack& Part = Cost.Parts[static_cast<std::size_t>(Index)];
        if (Part.ItemId == Data::InvalidId || Part.Count == 0)
        {
            continue;
        }
        Refunded += Inventory.AddItem(Part.ItemId, Part.Count);
    }
    if (OutRefunded != nullptr)
    {
        *OutRefunded = Refunded;
    }
}

FBuildOutcome FBuildSystem::DemolishAt(std::int32_t X, std::int32_t Y)
{
    FBuildOutcome Outcome;
    Outcome.X = X;
    Outcome.Y = Y;

    const Sim::Machine* Machine = World.FindMachineAt(X, Y);
    const Sim::Belt* Belt = World.FindBeltAt(X, Y);
    const bool bPipe = World.FindPipeAt(X, Y) != nullptr;
    if (Machine == nullptr && Belt == nullptr && !bPipe)
    {
        return Reject(EBuildIssue::NothingHere, X, Y, nullptr, "no machine, belt or pipe at tile");
    }

    World.Enqueue(Sim::SimCommand::RemoveTile(X, Y));
    StepOnce();

    const Sim::CommandResult* RemoveResult = nullptr;
    for (const Sim::CommandResult& Result : World.LastCommandResults())
    {
        if (Result.Command.Type == Sim::SimCommandType::RemoveTile && Result.Command.X == X &&
            Result.Command.Y == Y)
        {
            RemoveResult = &Result;
            break;
        }
    }

    if (RemoveResult == nullptr || !RemoveResult->bOk)
    {
        return Reject(EBuildIssue::NothingHere, X, Y, nullptr, "remove rejected");
    }

    Outcome.bOk = true;
    Outcome.EntityId = RemoveResult->Value;
    ++DemolishedCount;
    LastActionText = std::string(Machine != nullptr ? "demolished machine"
                              : bPipe              ? "demolished pipe"
                                                   : "demolished belt") +
                     " at (" + std::to_string(X) + "," + std::to_string(Y) + ")";
    return Outcome;
}

FDemolishReport FBuildSystem::DemolishRect(std::int32_t X0, std::int32_t Y0, std::int32_t X1,
                                           std::int32_t Y1)
{
    FDemolishReport Report;

    const std::int32_t MinX = std::min(X0, X1);
    const std::int32_t MaxX = std::max(X0, X1);
    const std::int32_t MinY = std::min(Y0, Y1);
    const std::int32_t MaxY = std::max(Y0, Y1);

    std::vector<Sim::EntityId> MachineSlots;
    std::vector<std::pair<std::int32_t, std::int32_t>> Targets;
    std::vector<std::pair<std::int32_t, std::int32_t>> BeltTiles;
    std::vector<std::pair<std::int32_t, std::int32_t>> PipeTiles;

    for (std::int32_t TileY = MinY; TileY <= MaxY; ++TileY)
    {
        for (std::int32_t TileX = MinX; TileX <= MaxX; ++TileX)
        {
            if (const Sim::Machine* Machine = World.FindMachineAt(TileX, TileY))
            {
                if (std::find(MachineSlots.begin(), MachineSlots.end(), Machine->Id) ==
                    MachineSlots.end())
                {
                    MachineSlots.push_back(Machine->Id);
                    Targets.emplace_back(TileX, TileY);
                }
                continue;
            }
            if (World.FindBeltAt(TileX, TileY) != nullptr)
            {
                BeltTiles.emplace_back(TileX, TileY);
                Targets.emplace_back(TileX, TileY);
            }
            else if (World.FindPipeAt(TileX, TileY) != nullptr)
            {
                PipeTiles.emplace_back(TileX, TileY);
                Targets.emplace_back(TileX, TileY);
            }
        }
    }

    if (Targets.empty())
    {
        ++RejectedCount;
        LastActionText = "demolish rect: nothing inside";
        return Report;
    }

    for (const auto& Target : Targets)
    {
        World.Enqueue(Sim::SimCommand::RemoveTile(Target.first, Target.second));
    }
    StepOnce();

    // 结果按 (X,Y) 对应回机器/传送带；只认 ok。
    const std::vector<Sim::CommandResult>& Results = World.LastCommandResults();
    for (const Sim::CommandResult& Result : Results)
    {
        if (Result.Command.Type != Sim::SimCommandType::RemoveTile)
        {
            continue;
        }
        ++Report.Commands;
        if (!Result.bOk)
        {
            ++Report.Rejected;
            continue;
        }
        const bool bWasBelt =
            std::find(BeltTiles.begin(), BeltTiles.end(),
                      std::make_pair(Result.Command.X, Result.Command.Y)) != BeltTiles.end();
        const bool bWasPipe =
            std::find(PipeTiles.begin(), PipeTiles.end(),
                      std::make_pair(Result.Command.X, Result.Command.Y)) != PipeTiles.end();
        if (bWasPipe)
        {
            ++Report.Pipes;
        }
        else if (bWasBelt)
        {
            ++Report.Belts;
        }
        else
        {
            ++Report.Machines;
        }
    }

    Report.bOk = Report.Machines + Report.Belts + Report.Pipes > 0;
    DemolishedCount += Report.Machines + Report.Belts + Report.Pipes;
    LastActionText = "demolish rect (" + std::to_string(MinX) + "," + std::to_string(MinY) + ")-(" +
                     std::to_string(MaxX) + "," + std::to_string(MaxY) + "): machines=" +
                     std::to_string(Report.Machines) + " belts=" + std::to_string(Report.Belts) +
                     " pipes=" + std::to_string(Report.Pipes) +
                     " rejected=" + std::to_string(Report.Rejected);
    return Report;
}

bool FBuildSystem::SetRecipeAt(std::int32_t X, std::int32_t Y, std::uint16_t RecipeId,
                               std::string* OutError)
{
    World.Enqueue(Sim::SimCommand::SetRecipe(X, Y, RecipeId));
    StepOnce();
    for (const Sim::CommandResult& Result : World.LastCommandResults())
    {
        if (Result.Command.Type == Sim::SimCommandType::SetRecipe && Result.Command.X == X &&
            Result.Command.Y == Y)
        {
            if (Result.bOk)
            {
                return true;
            }
            if (OutError != nullptr)
            {
                *OutError = Result.Error != nullptr ? Result.Error : "set recipe rejected";
            }
            return false;
        }
    }
    if (OutError != nullptr)
    {
        *OutError = "set recipe: no result";
    }
    return false;
}

bool FBuildSystem::InsertAt(std::int32_t X, std::int32_t Y, std::uint16_t ItemId, int32_t Count,
                            std::string* OutError)
{
    if (Count <= 0)
    {
        if (OutError != nullptr)
        {
            *OutError = "count must be positive";
        }
        return false;
    }
    World.Enqueue(Sim::SimCommand::InsertItems(X, Y, ItemId, static_cast<std::uint32_t>(Count)));
    StepOnce();
    for (const Sim::CommandResult& Result : World.LastCommandResults())
    {
        if (Result.Command.Type == Sim::SimCommandType::InsertItems && Result.Command.X == X &&
            Result.Command.Y == Y)
        {
            if (Result.bOk)
            {
                return true;
            }
            if (OutError != nullptr)
            {
                *OutError = Result.Error != nullptr ? Result.Error : "insert rejected";
            }
            return false;
        }
    }
    if (OutError != nullptr)
    {
        *OutError = "insert: no result";
    }
    return false;
}

bool FBuildSystem::CanAfford(const FBuildDef& Def) const
{
    return Inventory.HasCosts(GetBuildCost(Def.ItemId).Parts);
}

int32_t FBuildSystem::FeedFromInventory(std::int32_t X, std::int32_t Y, std::uint16_t ItemId,
                                        int32_t Count, std::string* OutError)
{
    if (ItemId == Data::InvalidId || Count <= 0)
    {
        if (OutError != nullptr)
        {
            *OutError = "invalid item or count";
        }
        return 0;
    }
    const Sim::Machine* Machine = World.FindMachineAt(X, Y);
    if (Machine == nullptr)
    {
        if (OutError != nullptr)
        {
            *OutError = "no machine at tile";
        }
        return 0;
    }

    const std::int32_t Available = Inventory.CountOf(ItemId);
    const std::int32_t Wanted = std::min(Count, Available);
    if (Wanted <= 0)
    {
        if (OutError != nullptr)
        {
            *OutError = "inventory has none";
        }
        return 0;
    }

    // 先扣背包，再让 S3 收；S3 收得少的部分退回背包（不吞物品）。
    const std::int32_t Taken = Inventory.RemoveItem(ItemId, Wanted);
    World.Enqueue(Sim::SimCommand::InsertItems(X, Y, ItemId, static_cast<std::uint32_t>(Taken)));
    StepOnce();

    std::int32_t Inserted = 0;
    for (const Sim::CommandResult& Result : World.LastCommandResults())
    {
        if (Result.Command.Type == Sim::SimCommandType::InsertItems && Result.Command.X == X &&
            Result.Command.Y == Y)
        {
            Inserted = Result.bOk ? Result.Value : 0;
            break;
        }
    }
    if (Inserted < Taken)
    {
        Inventory.AddItem(ItemId, Taken - Inserted);
    }
    if (OutError != nullptr)
    {
        *OutError = Inserted > 0 ? "" : "machine rejected the item";
    }
    return Inserted;
}

} // namespace World::Game
