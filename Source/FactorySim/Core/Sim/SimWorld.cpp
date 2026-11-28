// world - SimWorld 实现：命令、定步长、地块索引、电网/科技阶段、快照与校验和（S3）。
#include "FactorySim/Core/Sim/SimWorld.h"

#include "FactorySim/Core/Sim/Inserter.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <limits>
#include <unordered_map>

namespace World::Sim
{
namespace
{

constexpr std::size_t MaxEventLog = 2048;
constexpr std::size_t EventLogTrimCount = 1024;
constexpr std::uint32_t MaxSnapshotEntities = 10'000'000u;

bool RecipeUsesMachine(const Data::RecipeDef& Recipe, std::uint16_t DefId) noexcept
{
    for (std::uint8_t Index = 0; Index < Recipe.StationCount; ++Index)
    {
        if (Recipe.Stations[Index] == DefId)
        {
            return true;
        }
    }
    return false;
}

const Data::MachineDef* FindBeltDef(std::uint8_t Tier) noexcept
{
    for (const Data::MachineDef& Def : Data::Machines)
    {
        if (Def.Kind == Data::MachineKind::Belt && Def.BeltTier == Tier)
        {
            return &Def;
        }
    }
    return nullptr;
}

std::uint64_t AsU64(std::int32_t Value) noexcept
{
    return static_cast<std::uint64_t>(static_cast<std::uint32_t>(Value));
}

std::uint64_t Mix(std::uint64_t Hash, std::uint64_t Value) noexcept
{
    return HashCombine64(Hash, Value);
}

} // namespace

// ---------------------------------------------------------------------------
// 命令构造
// ---------------------------------------------------------------------------

SimCommand SimCommand::BuildMachine(std::int32_t X, std::int32_t Y, std::uint16_t DefId,
                                    std::uint8_t Rotation, std::uint16_t RecipeId) noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::BuildMachine;
    Command.X = X;
    Command.Y = Y;
    Command.DefId = DefId;
    Command.Rotation = Rotation;
    Command.RecipeId = RecipeId;
    return Command;
}

SimCommand SimCommand::BuildBelt(std::int32_t X, std::int32_t Y, std::uint8_t Tier,
                                 std::uint8_t Direction) noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::BuildBelt;
    Command.X = X;
    Command.Y = Y;
    Command.Tier = Tier;
    Command.Rotation = Direction;
    return Command;
}

SimCommand SimCommand::RemoveTile(std::int32_t X, std::int32_t Y) noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::RemoveTile;
    Command.X = X;
    Command.Y = Y;
    return Command;
}

SimCommand SimCommand::SetRecipe(std::int32_t X, std::int32_t Y, std::uint16_t RecipeId) noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::SetRecipe;
    Command.X = X;
    Command.Y = Y;
    Command.RecipeId = RecipeId;
    return Command;
}

SimCommand SimCommand::InsertItems(std::int32_t X, std::int32_t Y, std::uint16_t ItemId,
                                   std::uint32_t Count) noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::InsertItems;
    Command.X = X;
    Command.Y = Y;
    Command.ItemId = ItemId;
    Command.Count = Count;
    return Command;
}

SimCommand SimCommand::SeedBeltItem(std::int32_t X, std::int32_t Y, std::uint16_t ItemId,
                                    std::uint16_t Progress) noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::SeedBeltItem;
    Command.X = X;
    Command.Y = Y;
    Command.ItemId = ItemId;
    Command.Progress = Progress;
    return Command;
}

SimCommand SimCommand::SetMinerOutput(std::int32_t X, std::int32_t Y,
                                      std::uint16_t ItemId) noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::SetMinerOutput;
    Command.X = X;
    Command.Y = Y;
    Command.ItemId = ItemId;
    return Command;
}

SimCommand SimCommand::StartResearch(std::uint16_t TechId) noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::StartResearch;
    Command.TechId = TechId;
    return Command;
}

SimCommand SimCommand::CancelResearch() noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::CancelResearch;
    return Command;
}

// S13.3：管道命令。DefId 决定 tier（pipe_t1/2/3）与是否泵（pipe_pump）。
SimCommand SimCommand::BuildPipe(std::int32_t X, std::int32_t Y, std::uint16_t DefId,
                                 std::uint8_t Rotation) noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::BuildPipe;
    Command.X = X;
    Command.Y = Y;
    Command.DefId = DefId;
    Command.Rotation = Rotation;
    return Command;
}

SimCommand SimCommand::SeedPipeItem(std::int32_t X, std::int32_t Y, std::uint16_t ItemId,
                                    std::uint32_t Count) noexcept
{
    SimCommand Command;
    Command.Type = SimCommandType::SeedPipeItem;
    Command.X = X;
    Command.Y = Y;
    Command.ItemId = ItemId;
    Command.Count = Count;
    return Command;
}

// ---------------------------------------------------------------------------
// TechState
// ---------------------------------------------------------------------------

bool TechState::IsResearched(std::uint16_t TechId) const noexcept
{
    return TechId < Researched.size() && Researched[TechId];
}

bool TechState::CanStart(std::uint16_t TechId) const noexcept
{
    const Data::TechDef* Tech = LookupTech(TechId);
    if (Tech == nullptr || IsResearched(TechId))
    {
        return false;
    }
    for (std::uint8_t Index = 0; Index < Tech->PrerequisiteCount; ++Index)
    {
        if (!IsResearched(Tech->Prerequisites[Index]))
        {
            return false;
        }
    }
    return true;
}

bool TechState::Start(std::uint16_t TechId) noexcept
{
    if (!CanStart(TechId))
    {
        return false;
    }
    CurrentTech = TechId;
    return true;
}

std::uint16_t TechState::AddPoints(std::uint32_t Amount) noexcept
{
    Points += Amount;
    if (CurrentTech == Data::InvalidId)
    {
        return Data::InvalidId;
    }
    const Data::TechDef* Tech = LookupTech(CurrentTech);
    if (Tech == nullptr)
    {
        CurrentTech = Data::InvalidId;
        return Data::InvalidId;
    }
    if (Points >= Tech->Cost)
    {
        Points -= Tech->Cost;
        if (CurrentTech < Researched.size())
        {
            Researched[CurrentTech] = true;
        }
        const std::uint16_t Completed = CurrentTech;
        CurrentTech = Data::InvalidId;
        return Completed;
    }
    return Data::InvalidId;
}

void TechState::Clear() noexcept
{
    Points = 0;
    CurrentTech = Data::InvalidId;
    Researched.fill(false);
}

bool SimWorld::MarkTechResearched(std::uint16_t TechId) noexcept
{
    if (TechId >= TechData.Researched.size())
    {
        return false;
    }
    TechData.Researched[TechId] = true;
    if (TechData.CurrentTech == TechId)
    {
        TechData.CurrentTech = Data::InvalidId;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 构造 / 重置
// ---------------------------------------------------------------------------

SimWorld::SimWorld(std::uint32_t InSeed)
{
    Reset(InSeed);
}

void SimWorld::Reset(std::uint32_t InSeed)
{
    SeedValue = InSeed;
    Rng.Reseed(SeedValue);
    TickCounter = 0;
    StepAccumulatorUs = 0;

    MachineData.clear();
    BeltData.clear();
    PipeData.Clear();
    MachineTiles.clear();
    BeltTiles.clear();
    DroppedItemData.clear(); // 掉落物是瞬态：世界重建/读档即消失
    NextDroppedItemId = 1;

    PendingCommands.clear();
    LastCommandResultsData.clear();

    PowerGridData.Clear();
    TechData.Clear();
    StatsData = SimStats{};
    PendingResearchPoints = 0;
    bStructureDirty = false;

    EjectItems.clear();
    EjectCounts.clear();
    BeltTickOrder.clear();
    Events.clear();
}

// ---------------------------------------------------------------------------
// 命令入队
// ---------------------------------------------------------------------------

void SimWorld::Enqueue(const SimCommand& Command)
{
    PendingCommands.push_back(Command);
}

void SimWorld::Enqueue(std::span<const SimCommand> Commands)
{
    PendingCommands.insert(PendingCommands.end(), Commands.begin(), Commands.end());
}

// ---------------------------------------------------------------------------
// 时间
// ---------------------------------------------------------------------------

int SimWorld::Step()
{
    ++TickCounter;
    LastCommandResultsData.clear();

    ApplyQueuedCommands();
    if (bStructureDirty)
    {
        RebuildStructure();
        bStructureDirty = false;
    }

    TickPower();
    TickMachines();
    TickBelts();
    TickPipes();
    TickFlowControls();
    TickInserters();
    TickTechAndEvents();
    return 1;
}

int SimWorld::AdvanceMicroseconds(std::int64_t DeltaMicroseconds)
{
    if (DeltaMicroseconds < 0)
    {
        DeltaMicroseconds = 0;
    }
    // 60 秒以上的单帧没有意义，钳一下防止累加器溢出。
    DeltaMicroseconds = std::min<std::int64_t>(DeltaMicroseconds, 60'000'000);

    StepAccumulatorUs += DeltaMicroseconds;

    int Steps = 0;
    while (StepAccumulatorUs >= StepMicroseconds && Steps < MaxCatchUpSteps)
    {
        Step();
        StepAccumulatorUs -= StepMicroseconds;
        ++Steps;
    }

    // 追帧达到上限后仍有积压：丢掉多余时间，避免“越卡越追”的死亡螺旋。
    if (Steps >= MaxCatchUpSteps && StepAccumulatorUs >= StepMicroseconds)
    {
        StepAccumulatorUs = StepMicroseconds - 1;
    }
    return Steps;
}

int SimWorld::AdvanceMilliseconds(std::int64_t DeltaMilliseconds)
{
    return AdvanceMicroseconds(DeltaMilliseconds * 1000);
}

// ---------------------------------------------------------------------------
// 地块索引
// ---------------------------------------------------------------------------

std::uint64_t SimWorld::TileKey(std::int32_t X, std::int32_t Y) noexcept
{
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(X)) << 32) |
           static_cast<std::uint64_t>(static_cast<std::uint32_t>(Y));
}

std::uint32_t SimWorld::MachineSlotAt(std::int32_t X, std::int32_t Y) const noexcept
{
    const auto Found = MachineTiles.find(TileKey(X, Y));
    return Found == MachineTiles.end() ? InvalidEntityId : Found->second;
}

std::uint32_t SimWorld::BeltSlotAt(std::int32_t X, std::int32_t Y) const noexcept
{
    const auto Found = BeltTiles.find(TileKey(X, Y));
    return Found == BeltTiles.end() ? InvalidEntityId : Found->second;
}

void SimWorld::IndexMachine(std::uint32_t Slot)
{
    Machine& Entity = MachineData[Slot];
    const std::int32_t Width = Entity.EffectiveWidth();
    const std::int32_t Height = Entity.EffectiveHeight();
    for (std::int32_t Y = Entity.Y; Y < Entity.Y + Height; ++Y)
    {
        for (std::int32_t X = Entity.X; X < Entity.X + Width; ++X)
        {
            MachineTiles[TileKey(X, Y)] = Slot;
        }
    }
}

void SimWorld::UnindexMachine(std::uint32_t Slot)
{
    Machine& Entity = MachineData[Slot];
    const std::int32_t Width = Entity.EffectiveWidth();
    const std::int32_t Height = Entity.EffectiveHeight();
    for (std::int32_t Y = Entity.Y; Y < Entity.Y + Height; ++Y)
    {
        for (std::int32_t X = Entity.X; X < Entity.X + Width; ++X)
        {
            MachineTiles.erase(TileKey(X, Y));
        }
    }
}

void SimWorld::IndexBelt(std::uint32_t Slot)
{
    Belt& Entity = BeltData[Slot];
    BeltTiles[TileKey(Entity.X, Entity.Y)] = Slot;
}

void SimWorld::UnindexBelt(std::uint32_t Slot)
{
    Belt& Entity = BeltData[Slot];
    BeltTiles.erase(TileKey(Entity.X, Entity.Y));
}

void SimWorld::RemoveMachineSlot(std::uint32_t Slot)
{
    UnindexMachine(Slot);
    MachineData[Slot] = Machine{};
    MachineData[Slot].Id = Slot;
    bStructureDirty = true;
}

void SimWorld::RemoveBeltSlot(std::uint32_t Slot)
{
    UnindexBelt(Slot);
    BeltData[Slot] = Belt{};
    BeltData[Slot].Id = Slot;
    bStructureDirty = true;
}

// ---------------------------------------------------------------------------
// 命令执行
// ---------------------------------------------------------------------------

void SimWorld::ApplyQueuedCommands()
{
    if (PendingCommands.empty())
    {
        return;
    }

    std::vector<SimCommand> Commands;
    Commands.swap(PendingCommands);
    LastCommandResultsData.reserve(Commands.size());

    for (const SimCommand& Command : Commands)
    {
        CommandResult Result;
        Result.Command = Command;

        switch (Command.Type)
        {
        case SimCommandType::BuildMachine:
        {
            const Data::MachineDef* Def = LookupMachine(Command.DefId);
            if (Def == nullptr)
            {
                Result.Error = "unknown machine def";
                break;
            }
            // S12：splitter/merger 数据上仍是 kind=belt，但运行期是 1×1 的流量控制机器，
            // 必须走 BuildMachine；普通传送带档位仍然只能走 BuildBelt。
            if (Def->Kind == Data::MachineKind::Belt && !IsFlowControlMachineDef(*Def))
            {
                Result.Error = "use BuildBelt for belt tiles";
                break;
            }
            // S13.3：管道是独立实体（PipeData），不走机器槽位。
            if (Def->Kind == Data::MachineKind::Pipe)
            {
                Result.Error = "use BuildPipe for pipe tiles";
                break;
            }
            if (Command.Rotation >= 4)
            {
                Result.Error = "invalid rotation";
                break;
            }

            std::int32_t Width = Def->Width == 0 ? 1 : static_cast<std::int32_t>(Def->Width);
            std::int32_t Height = Def->Height == 0 ? 1 : static_cast<std::int32_t>(Def->Height);
            if ((Command.Rotation & 1u) != 0)
            {
                std::swap(Width, Height);
            }

            const std::int64_t MinX = Command.X;
            const std::int64_t MinY = Command.Y;
            const std::int64_t MaxX = MinX + Width - 1;
            const std::int64_t MaxY = MinY + Height - 1;
            if (MinX < MinWorldTile || MinY < MinWorldTile || MaxX > MaxWorldTile ||
                MaxY > MaxWorldTile)
            {
                Result.Error = "out of world bounds";
                break;
            }

            bool bFree = true;
            for (std::int64_t Y = MinY; Y <= MaxY && bFree; ++Y)
            {
                for (std::int64_t X = MinX; X <= MaxX; ++X)
                {
                    if (MachineSlotAt(static_cast<std::int32_t>(X), static_cast<std::int32_t>(Y)) !=
                            InvalidEntityId ||
                        BeltSlotAt(static_cast<std::int32_t>(X), static_cast<std::int32_t>(Y)) !=
                            InvalidEntityId)
                    {
                        bFree = false;
                        break;
                    }
                }
            }
            if (!bFree)
            {
                Result.Error = "tile occupied";
                break;
            }

            if (Command.RecipeId != Data::InvalidId)
            {
                const Data::RecipeDef* Recipe = LookupRecipe(Command.RecipeId);
                if (Recipe == nullptr)
                {
                    Result.Error = "unknown recipe";
                    break;
                }
                if (!RecipeUsesMachine(*Recipe, Command.DefId))
                {
                    Result.Error = "recipe does not fit machine";
                    break;
                }
            }

            const std::uint32_t Slot = static_cast<std::uint32_t>(MachineData.size());
            MachineData.emplace_back();
            Machine& Entity = MachineData.back();
            Entity.Id = Slot;
            Entity.bAlive = true;
            Entity.Configure(Command.DefId, Command.Rotation);
            Entity.X = Command.X;
            Entity.Y = Command.Y;
            if (Command.RecipeId != Data::InvalidId)
            {
                const Data::RecipeDef* Recipe = LookupRecipe(Command.RecipeId);
                Entity.RecipeId = Command.RecipeId;
                Entity.Duration = std::max<std::int32_t>(
                    100, static_cast<std::int32_t>(Recipe->TimeTicks) * 100);
                Entity.Progress = 0;
            }
            IndexMachine(Slot);
            bStructureDirty = true;
            Result.bOk = true;
            Result.Value = static_cast<std::int32_t>(Slot);
            break;
        }

        case SimCommandType::BuildBelt:
        {
            if (Command.Tier < 1 || Command.Tier > 3)
            {
                Result.Error = "invalid belt tier";
                break;
            }
            if (Command.Rotation >= 4)
            {
                Result.Error = "invalid belt direction";
                break;
            }
            if (Command.X < MinWorldTile || Command.X > MaxWorldTile ||
                Command.Y < MinWorldTile || Command.Y > MaxWorldTile)
            {
                Result.Error = "out of world bounds";
                break;
            }
            if (MachineSlotAt(Command.X, Command.Y) != InvalidEntityId ||
                BeltSlotAt(Command.X, Command.Y) != InvalidEntityId ||
                PipeData.NodeSlotAt(Command.X, Command.Y) != InvalidEntityId)
            {
                Result.Error = "tile occupied";
                break;
            }
            const Data::MachineDef* Def = FindBeltDef(Command.Tier);
            if (Def == nullptr)
            {
                Result.Error = "no belt def for tier";
                break;
            }

            const std::uint32_t Slot = static_cast<std::uint32_t>(BeltData.size());
            BeltData.emplace_back();
            Belt& Entity = BeltData.back();
            Entity.Id = Slot;
            Entity.bAlive = true;
            Entity.X = Command.X;
            Entity.Y = Command.Y;
            Entity.Direction = Command.Rotation;
            Entity.Tier = Command.Tier;
            Entity.SpeedPerSecond = static_cast<std::uint16_t>(Def->BeltSpeedPerSecond);
            Entity.ProgressPerTick = BeltProgressPerTickForSpeed(Entity.SpeedPerSecond);
            IndexBelt(Slot);
            bStructureDirty = true;
            Result.bOk = true;
            Result.Value = static_cast<std::int32_t>(Slot);
            break;
        }

        case SimCommandType::BuildPipe:
        {
            const Data::MachineDef* Def = LookupMachine(Command.DefId);
            if (Def == nullptr || Def->Kind != Data::MachineKind::Pipe)
            {
                Result.Error = "unknown pipe def";
                break;
            }
            if (Command.Rotation >= 4)
            {
                Result.Error = "invalid pipe direction";
                break;
            }
            if (Command.X < MinWorldTile || Command.X > MaxWorldTile ||
                Command.Y < MinWorldTile || Command.Y > MaxWorldTile)
            {
                Result.Error = "out of world bounds";
                break;
            }
            if (MachineSlotAt(Command.X, Command.Y) != InvalidEntityId ||
                BeltSlotAt(Command.X, Command.Y) != InvalidEntityId ||
                PipeData.NodeSlotAt(Command.X, Command.Y) != InvalidEntityId)
            {
                Result.Error = "tile occupied";
                break;
            }
            const std::uint32_t Slot =
                PipeData.AddNode(Command.DefId, Command.X, Command.Y, Command.Rotation);
            if (Slot == InvalidEntityId)
            {
                Result.Error = "pipe rejected";
                break;
            }
            bStructureDirty = true;
            Result.bOk = true;
            Result.Value = static_cast<std::int32_t>(Slot);
            break;
        }

        case SimCommandType::RemoveTile:
        {
            const std::uint32_t MachineSlot = MachineSlotAt(Command.X, Command.Y);
            if (MachineSlot != InvalidEntityId)
            {
                RemoveMachineSlot(MachineSlot);
                Result.bOk = true;
                Result.Value = static_cast<std::int32_t>(MachineSlot);
                break;
            }
            const std::uint32_t BeltSlot = BeltSlotAt(Command.X, Command.Y);
            if (BeltSlot != InvalidEntityId)
            {
                RemoveBeltSlot(BeltSlot);
                Result.bOk = true;
                Result.Value = static_cast<std::int32_t>(BeltSlot);
                break;
            }
            const std::uint32_t PipeSlot = PipeData.NodeSlotAt(Command.X, Command.Y);
            if (PipeSlot != InvalidEntityId)
            {
                PipeData.RemoveNode(PipeSlot);
                bStructureDirty = true;
                Result.bOk = true;
                Result.Value = static_cast<std::int32_t>(PipeSlot);
                break;
            }
            Result.Error = "no entity at tile";
            break;
        }

        case SimCommandType::SetRecipe:
        {
            const std::uint32_t Slot = MachineSlotAt(Command.X, Command.Y);
            if (Slot == InvalidEntityId)
            {
                Result.Error = "no machine at tile";
                break;
            }
            Machine& Entity = MachineData[Slot];
            if (!Entity.IsCrafter())
            {
                Result.Error = "machine does not craft recipes";
                break;
            }
            if (Command.RecipeId == Data::InvalidId)
            {
                Entity.RecipeId = Data::InvalidId;
                Entity.Progress = 0;
                Entity.Duration = 0;
                Entity.Status = MachineStatus::NoRecipe;
                Result.bOk = true;
                break;
            }
            const Data::RecipeDef* Recipe = LookupRecipe(Command.RecipeId);
            if (Recipe == nullptr)
            {
                Result.Error = "unknown recipe";
                break;
            }
            if (!Entity.RecipeFits(*Recipe))
            {
                Result.Error = "recipe does not fit machine";
                break;
            }
            Entity.RecipeId = Command.RecipeId;
            Entity.Progress = 0;
            Entity.Duration =
                std::max<std::int32_t>(100, static_cast<std::int32_t>(Recipe->TimeTicks) * 100);
            Entity.Status = MachineStatus::Idle;
            Result.bOk = true;
            Result.Value = static_cast<std::int32_t>(Command.RecipeId);
            break;
        }

        case SimCommandType::InsertItems:
        {
            if (Command.Count == 0)
            {
                Result.Error = "count must be positive";
                break;
            }
            if (LookupItem(Command.ItemId) == nullptr)
            {
                Result.Error = "unknown item";
                break;
            }
            const std::uint32_t Slot = MachineSlotAt(Command.X, Command.Y);
            if (Slot == InvalidEntityId)
            {
                Result.Error = "no machine at tile";
                break;
            }
            const std::int32_t Want = static_cast<std::int32_t>(
                std::min<std::uint32_t>(Command.Count, 1'000'000u));
            Machine& Entity = MachineData[Slot];
            std::int32_t Inserted = 0;
            if (Entity.IsChest())
            {
                Inserted = Entity.StoreItem(Command.ItemId, Want);
            }
            else if (Entity.IsGenerator() || Entity.IsLab() || Entity.IsCrafter())
            {
                Inserted = Entity.AddInputItem(Command.ItemId, Want);
            }
            else
            {
                Result.Error = "machine does not accept items";
                break;
            }
            Result.Value = Inserted;
            Result.bOk = Inserted > 0;
            if (!Result.bOk)
            {
                Result.Error = "input full";
            }
            break;
        }

        case SimCommandType::SeedBeltItem:
        {
            if (LookupItem(Command.ItemId) == nullptr)
            {
                Result.Error = "unknown item";
                break;
            }
            const std::uint32_t Slot = BeltSlotAt(Command.X, Command.Y);
            if (Slot == InvalidEntityId)
            {
                Result.Error = "no belt at tile";
                break;
            }
            if (Command.Progress > BeltProgressPerTile)
            {
                Result.Error = "progress out of range";
                break;
            }
            const BeltItem Item{Command.ItemId, Command.Progress};
            if (!BeltData[Slot].InsertSorted(Item))
            {
                Result.Error = "belt full or spacing violation";
                break;
            }
            Result.bOk = true;
            break;
        }

        case SimCommandType::SeedPipeItem:
        {
            if (LookupItem(Command.ItemId) == nullptr)
            {
                Result.Error = "unknown item";
                break;
            }
            if (Command.Count == 0)
            {
                Result.Error = "count must be positive";
                break;
            }
            PipeNode* Node = PipeData.FindAtMutable(Command.X, Command.Y);
            if (Node == nullptr)
            {
                Result.Error = "no pipe at tile";
                break;
            }
            const std::int32_t Want = static_cast<std::int32_t>(
                std::min<std::uint32_t>(Command.Count, 1'000'000u));
            std::int32_t Inserted = 0;
            while (Inserted < Want && Node->AcceptsItem(Command.ItemId))
            {
                Node->ItemId = Command.ItemId;
                ++Node->Count;
                ++Inserted;
            }
            Result.Value = Inserted;
            Result.bOk = Inserted > 0;
            if (!Result.bOk)
            {
                Result.Error = "pipe full or item mismatch";
            }
            break;
        }

        case SimCommandType::SetMinerOutput:
        {
            if (LookupItem(Command.ItemId) == nullptr)
            {
                Result.Error = "unknown item";
                break;
            }
            const std::uint32_t Slot = MachineSlotAt(Command.X, Command.Y);
            if (Slot == InvalidEntityId)
            {
                Result.Error = "no machine at tile";
                break;
            }
            Machine& Entity = MachineData[Slot];
            if (!Entity.IsMiner())
            {
                Result.Error = "machine is not a miner";
                break;
            }
            Entity.OutputItemId = Command.ItemId;
            Entity.Progress = 0;
            Result.bOk = true;
            break;
        }

        case SimCommandType::StartResearch:
        {
            if (!TechData.Start(Command.TechId))
            {
                Result.Error = "tech not available";
                break;
            }
            Result.bOk = true;
            Result.Value = static_cast<std::int32_t>(Command.TechId);
            break;
        }

        case SimCommandType::CancelResearch:
        {
            TechData.CurrentTech = Data::InvalidId;
            Result.bOk = true;
            break;
        }
        }

        if (Result.bOk)
        {
            ++StatsData.CommandsApplied;
        }
        else
        {
            ++StatsData.CommandsRejected;
            EmitEvent(SimEventType::CommandRejected, InvalidEntityId,
                      static_cast<std::int32_t>(Command.Type));
        }
        LastCommandResultsData.push_back(Result);
    }
}

// ---------------------------------------------------------------------------
// 结构重建与系统阶段
// ---------------------------------------------------------------------------

void SimWorld::RebuildStructure()
{
    EjectItems.assign(BeltData.size(), std::array<BeltItem, BeltItemsPerTile>{});
    EjectCounts.assign(BeltData.size(), 0);
    PowerGridData.Rebuild(MachineData, MachineTiles);
    RebuildBeltOrder();
    PipeData.Rebuild(MachineTiles);
}

// ---------------------------------------------------------------------------
// SimWorld::TickPipes —— 物流阶段（S13.3 管道，引擎无关）
// ---------------------------------------------------------------------------

void SimWorld::TickPipes()
{
    const std::uint32_t Moved = PipeData.Tick();
    StatsData.PipeTransfers += Moved;
}

void SimWorld::RebuildBeltOrder()
{
    BeltTickOrder.clear();
    BeltTickOrder.reserve(BeltData.size());
    if (BeltData.empty())
    {
        return;
    }

    std::vector<std::uint8_t> State(BeltData.size(), 0);
    std::function<void(std::uint32_t)> Visit = [&](std::uint32_t Slot)
    {
        if (Slot >= BeltData.size() || !BeltData[Slot].bAlive || State[Slot] != 0)
        {
            return;
        }
        State[Slot] = 1;
        const Belt& Entity = BeltData[Slot];
        std::int32_t DeltaX = 0;
        std::int32_t DeltaY = 0;
        BeltDirectionDelta(Entity.Direction, DeltaX, DeltaY);
        const std::uint32_t Target = BeltSlotAt(Entity.X + DeltaX, Entity.Y + DeltaY);
        if (Target != InvalidEntityId && State[Target] == 0)
        {
            Visit(Target);
        }
        State[Slot] = 2;
        BeltTickOrder.push_back(Slot);
    };

    for (std::uint32_t Slot = 0; Slot < BeltData.size(); ++Slot)
    {
        if (BeltData[Slot].bAlive && State[Slot] == 0)
        {
            Visit(Slot);
        }
    }
}

void SimWorld::RebuildIndexes()
{
    MachineTiles.clear();
    BeltTiles.clear();
    for (std::uint32_t Slot = 0; Slot < MachineData.size(); ++Slot)
    {
        if (MachineData[Slot].bAlive)
        {
            IndexMachine(Slot);
        }
        else
        {
            MachineData[Slot].Id = Slot;
        }
    }
    for (std::uint32_t Slot = 0; Slot < BeltData.size(); ++Slot)
    {
        if (BeltData[Slot].bAlive)
        {
            IndexBelt(Slot);
        }
        else
        {
            BeltData[Slot].Id = Slot;
        }
    }
    RebuildStructure();
}

void SimWorld::TickPower()
{
    const bool bChanged = PowerGridData.Compute(MachineData);
    if (bChanged)
    {
        EmitEvent(SimEventType::PowerChanged, InvalidEntityId,
                  static_cast<std::int32_t>(PowerGridData.Summary().MinSupplyPercent));
    }
}

void SimWorld::TickTechAndEvents()
{
    if (PendingResearchPoints > 0)
    {
        const std::uint16_t Completed = TechData.AddPoints(PendingResearchPoints);
        PendingResearchPoints = 0;
        if (Completed != Data::InvalidId)
        {
            EmitEvent(SimEventType::TechCompleted, Completed, 0);
        }
    }

    StatsData.Tick = TickCounter;
    StatsData.MachineCount = 0;
    StatsData.BeltCount = 0;
    StatsData.BeltItemCount = 0;
    StatsData.PipeCount = PipeData.AliveCount();
    StatsData.PipeItemCount = PipeData.TotalItems();

    for (const Machine& Entity : MachineData)
    {
        if (Entity.bAlive)
        {
            ++StatsData.MachineCount;
        }
    }
    for (const Belt& Entity : BeltData)
    {
        if (Entity.bAlive)
        {
            ++StatsData.BeltCount;
            StatsData.BeltItemCount += Entity.Count;
        }
    }

    const PowerSummary& Summary = PowerGridData.Summary();
    StatsData.PowerGenerationKw = Summary.GenerationKw;
    StatsData.PowerLoadKw = Summary.LoadKw;
    StatsData.PowerSupplyPercent = Summary.MinSupplyPercent;
    StatsData.PowerComponentCount = Summary.ComponentCount;

    TrimEvents();
}

void SimWorld::EmitEvent(SimEventType Type, EntityId Id, std::int32_t Value)
{
    Events.push_back(SimEvent{TickCounter, Type, Id, Value});
}

void SimWorld::TrimEvents()
{
    if (Events.size() > MaxEventLog)
    {
        Events.erase(Events.begin(), Events.begin() + EventLogTrimCount);
    }
}

void SimWorld::PollEvents(std::vector<SimEvent>& Out)
{
    Out.insert(Out.end(), Events.begin(), Events.end());
    Events.clear();
}

// ---------------------------------------------------------------------------
// 查询
// ---------------------------------------------------------------------------

const Machine* SimWorld::FindMachine(EntityId Id) const noexcept
{
    if (Id >= MachineData.size() || !MachineData[Id].bAlive)
    {
        return nullptr;
    }
    return &MachineData[Id];
}

const Machine* SimWorld::FindMachineAt(std::int32_t X, std::int32_t Y) const noexcept
{
    const std::uint32_t Slot = MachineSlotAt(X, Y);
    return Slot == InvalidEntityId ? nullptr : &MachineData[Slot];
}

const Belt* SimWorld::FindBeltAt(std::int32_t X, std::int32_t Y) const noexcept
{
    const std::uint32_t Slot = BeltSlotAt(X, Y);
    return Slot == InvalidEntityId ? nullptr : &BeltData[Slot];
}

const PipeNode* SimWorld::FindPipeAt(std::int32_t X, std::int32_t Y) const noexcept
{
    return PipeData.FindAt(X, Y);
}

bool SimWorld::IsTileOccupied(std::int32_t X, std::int32_t Y) const noexcept
{
    return MachineSlotAt(X, Y) != InvalidEntityId || BeltSlotAt(X, Y) != InvalidEntityId ||
           PipeData.NodeSlotAt(X, Y) != InvalidEntityId;
}

// ---------------------------------------------------------------------------
// 地面掉落物（transient；不进校验和/快照）
// ---------------------------------------------------------------------------

EntityId SimWorld::DropItem(std::int32_t X, std::int32_t Y, std::uint16_t ItemId,
                            std::uint32_t Count) noexcept
{
    if (ItemId == Data::InvalidId || Count == 0)
    {
        return InvalidEntityId;
    }
    // 同格同物品合并，避免一堆物品塞满上限。
    for (DroppedItem& Existing : DroppedItemData)
    {
        if (Existing.ItemId == ItemId && Existing.X == X && Existing.Y == Y)
        {
            const std::uint32_t Combined = static_cast<std::uint32_t>(Existing.Count) + Count;
            Existing.Count = static_cast<std::uint16_t>(Combined > 0xFFFFu ? 0xFFFFu : Combined);
            return Existing.Id;
        }
    }
    if (DroppedItemData.size() >= MaxDroppedItems)
    {
        return InvalidEntityId;
    }
    DroppedItem Item;
    Item.Id = NextDroppedItemId++;
    if (NextDroppedItemId == InvalidEntityId) // 回绕保护
    {
        NextDroppedItemId = 1;
    }
    Item.X = X;
    Item.Y = Y;
    Item.ItemId = ItemId;
    Item.Count = static_cast<std::uint16_t>(Count > 0xFFFFu ? 0xFFFFu : Count);
    Item.DroppedAtTick = TickCounter;
    DroppedItemData.push_back(Item);
    return Item.Id;
}

bool SimWorld::PickUpDroppedItem(EntityId Id, std::uint16_t& OutItemId,
                                 std::uint16_t& OutCount) noexcept
{
    for (auto It = DroppedItemData.begin(); It != DroppedItemData.end(); ++It)
    {
        if (It->Id == Id)
        {
            OutItemId = It->ItemId;
            OutCount = It->Count;
            DroppedItemData.erase(It);
            return true;
        }
    }
    return false;
}

EntityId SimWorld::FindNearestDroppedItem(std::int32_t X, std::int32_t Y,
                                          std::int32_t RadiusTiles) const noexcept
{
    EntityId Best = InvalidEntityId;
    std::int64_t BestDistSq = static_cast<std::int64_t>(RadiusTiles) * RadiusTiles;
    for (const DroppedItem& Item : DroppedItemData)
    {
        const std::int64_t DX = static_cast<std::int64_t>(Item.X) - X;
        const std::int64_t DY = static_cast<std::int64_t>(Item.Y) - Y;
        const std::int64_t DistSq = DX * DX + DY * DY;
        if (DistSq <= BestDistSq)
        {
            BestDistSq = DistSq;
            Best = Item.Id;
        }
    }
    return Best;
}

// ---------------------------------------------------------------------------
// 校验和 / 快照
// ---------------------------------------------------------------------------

std::uint64_t SimWorld::Checksum() const
{
    std::uint64_t Hash = 0xCBF29CE484222325ull;
    Hash = Mix(Hash, TickCounter);
    Hash = Mix(Hash, SeedValue);
    Hash = Mix(Hash, Rng.GetState());

    Hash = Mix(Hash, TechData.Points);
    Hash = Mix(Hash, TechData.CurrentTech);
    for (const bool bResearched : TechData.Researched)
    {
        Hash = Mix(Hash, bResearched ? 1u : 0u);
    }

    Hash = Mix(Hash, StatsData.ItemsProduced);
    Hash = Mix(Hash, StatsData.ItemsConsumed);
    Hash = Mix(Hash, StatsData.BeltTransfers);
    // 纯传送带世界（旧存档/对照组）保持历史校验和：管道相关字段只在确实有管道/流量时混入。
    if (StatsData.PipeTransfers > 0)
    {
        Hash = Mix(Hash, StatsData.PipeTransfers);
    }
    Hash = Mix(Hash, StatsData.CommandsApplied);
    Hash = Mix(Hash, StatsData.CommandsRejected);

    for (std::uint32_t Slot = 0; Slot < MachineData.size(); ++Slot)
    {
        const Machine& Entity = MachineData[Slot];
        if (!Entity.bAlive)
        {
            continue;
        }
        Hash = Mix(Hash, Slot);
        Hash = Mix(Hash, Entity.DefId);
        Hash = Mix(Hash, Entity.RecipeId);
        Hash = Mix(Hash, AsU64(Entity.X));
        Hash = Mix(Hash, AsU64(Entity.Y));
        Hash = Mix(Hash, Entity.Rotation);
        Hash = Mix(Hash, Entity.Width);
        Hash = Mix(Hash, Entity.Height);
        Hash = Mix(Hash, static_cast<std::uint8_t>(Entity.Kind));
        Hash = Mix(Hash, AsU64(Entity.ConsumeKw));
        Hash = Mix(Hash, AsU64(Entity.ProduceKw));
        Hash = Mix(Hash, Entity.SupplyRadius);
        Hash = Mix(Hash, AsU64(Entity.CraftSpeedPercent));
        Hash = Mix(Hash, Entity.TicksPerSwing);
        Hash = Mix(Hash, AsU64(Entity.MiningTicksPerItem));
        Hash = Mix(Hash, Entity.LabTicksPerCycle);
        Hash = Mix(Hash, Entity.LabPacksPerCycle);
        Hash = Mix(Hash, AsU64(Entity.LabPointsPerCycle));
        Hash = Mix(Hash, Entity.FuelItemCount);
        Hash = Mix(Hash, Entity.FuelItems[0]);
        Hash = Mix(Hash, Entity.FuelItems[1]);
        Hash = Mix(Hash, AsU64(Entity.TicksPerFuelUnit));
        Hash = Mix(Hash, static_cast<std::uint8_t>(Entity.Status));
        Hash = Mix(Hash, Entity.SupplyPercent);
        Hash = Mix(Hash, AsU64(Entity.Progress));
        Hash = Mix(Hash, AsU64(Entity.Duration));
        Hash = Mix(Hash, Entity.OutputItemId);
        Hash = Mix(Hash, Entity.InputCount);
        for (std::uint8_t Index = 0; Index < Entity.InputCount; ++Index)
        {
            Hash = Mix(Hash, Entity.Input[Index].ItemId);
            Hash = Mix(Hash, Entity.Input[Index].Count);
        }
        Hash = Mix(Hash, Entity.OutputCount);
        for (std::uint8_t Index = 0; Index < Entity.OutputCount; ++Index)
        {
            Hash = Mix(Hash, Entity.Output[Index].ItemId);
            Hash = Mix(Hash, Entity.Output[Index].Count);
        }
        Hash = Mix(Hash, Entity.StorageCount);
        for (std::uint8_t Index = 0; Index < Entity.StorageCount; ++Index)
        {
            Hash = Mix(Hash, Entity.Storage[Index].ItemId);
            Hash = Mix(Hash, Entity.Storage[Index].Count);
        }
        Hash = Mix(Hash, AsU64(Entity.FuelTicks));
        Hash = Mix(Hash, Entity.bFuelActive ? 1u : 0u);
        Hash = Mix(Hash, Entity.SwingPhase);
        Hash = Mix(Hash, Entity.SwingProgress);
        Hash = Mix(Hash, Entity.HeldItem);
        Hash = Mix(Hash, Entity.HeldCount);
    }

    for (std::uint32_t Slot = 0; Slot < BeltData.size(); ++Slot)
    {
        const Belt& Entity = BeltData[Slot];
        if (!Entity.bAlive)
        {
            continue;
        }
        Hash = Mix(Hash, Slot);
        Hash = Mix(Hash, AsU64(Entity.X));
        Hash = Mix(Hash, AsU64(Entity.Y));
        Hash = Mix(Hash, Entity.Direction);
        Hash = Mix(Hash, Entity.Tier);
        Hash = Mix(Hash, Entity.SpeedPerSecond);
        Hash = Mix(Hash, Entity.ProgressPerTick);
        Hash = Mix(Hash, Entity.Count);
        for (std::uint8_t Index = 0; Index < Entity.Count; ++Index)
        {
            Hash = Mix(Hash, Entity.Items[Index].ItemId);
            Hash = Mix(Hash, Entity.Items[Index].Progress);
        }
    }

    // S13.3：管道网络（节点类型/朝向/缓冲件数/边拓扑）同样进入校验和；
    // 没有管道时（旧存档迁移前 / 传送带对照组）不混入，保持历史校验和逐位不变。
    if (PipeData.AliveCount() > 0)
    {
        Hash = Mix(Hash, PipeData.Checksum());
    }

    return Hash;
}

WorldSnapshot SimWorld::BuildSnapshot() const
{
    WorldSnapshot Snapshot;
    Snapshot.SimApiVersion = SimApiVersion;
    Snapshot.Tick = TickCounter;
    Snapshot.Seed = SeedValue;
    Snapshot.RngState = Rng.GetState();
    Snapshot.Tech = TechData;
    Snapshot.Stats = StatsData;
    Snapshot.Power = PowerGridData.Summary();
    Snapshot.Machines = MachineData;
    Snapshot.Belts = BeltData;
    Snapshot.Pipes = PipeData.Nodes();
    Snapshot.PipeEdges = PipeData.Edges();
    Snapshot.Checksum = Checksum();
    return Snapshot;
}

bool SimWorld::ApplySnapshot(const WorldSnapshot& Snapshot, const char** OutError)
{
    auto Fail = [OutError](const char* Error) -> bool
    {
        if (OutError != nullptr)
        {
            *OutError = Error;
        }
        return false;
    };

    if (Snapshot.SimApiVersion != SimApiVersion)
    {
        return Fail("unsupported snapshot version");
    }
    if (Snapshot.Machines.size() > MaxSnapshotEntities ||
        Snapshot.Belts.size() > MaxSnapshotEntities ||
        Snapshot.Pipes.size() > MaxSnapshotEntities)
    {
        return Fail("snapshot too large");
    }
    if (Snapshot.Tech.CurrentTech != Data::InvalidId &&
        LookupTech(Snapshot.Tech.CurrentTech) == nullptr)
    {
        return Fail("snapshot has unknown current tech");
    }

    std::vector<Machine> NewMachines = Snapshot.Machines;
    std::vector<Belt> NewBelts = Snapshot.Belts;
    MachineTileIndex NewMachineTiles;
    MachineTileIndex NewBeltTiles;
    NewMachineTiles.reserve(NewMachines.size() * 4);
    NewBeltTiles.reserve(NewBelts.size());

    auto MakeKey = [](std::int32_t X, std::int32_t Y) -> std::uint64_t
    {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(X)) << 32) |
               static_cast<std::uint64_t>(static_cast<std::uint32_t>(Y));
    };

    for (std::uint32_t Slot = 0; Slot < NewMachines.size(); ++Slot)
    {
        Machine& Entity = NewMachines[Slot];
        if (!Entity.bAlive)
        {
            Entity = Machine{};
            Entity.Id = Slot;
            continue;
        }

        const Data::MachineDef* Def = LookupMachine(Entity.DefId);
        if (Def == nullptr)
        {
            return Fail("snapshot machine has unknown def");
        }
        if (Entity.Rotation >= 4)
        {
            return Fail("snapshot machine has invalid rotation");
        }

        const Machine Serialized = Entity;
        Entity = Machine{};
        Entity.Id = Slot;
        Entity.bAlive = true;
        Entity.Configure(Serialized.DefId, Serialized.Rotation);
        Entity.X = Serialized.X;
        Entity.Y = Serialized.Y;
        Entity.RecipeId = Serialized.RecipeId;
        Entity.Status = Serialized.Status;
        Entity.SupplyPercent = Serialized.SupplyPercent;
        Entity.Progress = Serialized.Progress;
        Entity.Duration = Serialized.Duration;
        Entity.OutputItemId = Serialized.OutputItemId;
        Entity.InputCount = Serialized.InputCount;
        Entity.Input = Serialized.Input;
        Entity.OutputCount = Serialized.OutputCount;
        Entity.Output = Serialized.Output;
        Entity.StorageCount = Serialized.StorageCount;
        Entity.Storage = Serialized.Storage;
        Entity.FuelTicks = Serialized.FuelTicks;
        Entity.bFuelActive = Serialized.bFuelActive;
        Entity.SwingPhase = Serialized.SwingPhase;
        Entity.SwingProgress = Serialized.SwingProgress;
        Entity.HeldItem = Serialized.HeldItem;
        Entity.HeldCount = Serialized.HeldCount;

        if (Entity.RecipeId != Data::InvalidId)
        {
            const Data::RecipeDef* Recipe = LookupRecipe(Entity.RecipeId);
            if (Recipe == nullptr || !Entity.RecipeFits(*Recipe))
            {
                return Fail("snapshot machine has invalid recipe");
            }
            if (Entity.Duration <= 0)
            {
                Entity.Duration = std::max<std::int32_t>(
                    100, static_cast<std::int32_t>(Recipe->TimeTicks) * 100);
            }
        }
        if (Entity.InputCount > MaxBufferTypes || Entity.OutputCount > MaxBufferTypes ||
            Entity.StorageCount > MaxChestSlots)
        {
            return Fail("snapshot machine buffer count out of range");
        }
        if (Entity.Progress < 0 || Entity.Duration < 0 || Entity.SupplyPercent > 100 ||
            Entity.FuelTicks < 0 || Entity.SwingPhase > 2 ||
            static_cast<std::uint8_t>(Entity.Status) >
                static_cast<std::uint8_t>(MachineStatus::Disabled))
        {
            return Fail("snapshot machine state out of range");
        }
        for (std::uint8_t Index = 0; Index < Entity.InputCount; ++Index)
        {
            if (LookupItem(Entity.Input[Index].ItemId) == nullptr ||
                Entity.Input[Index].Count == 0)
            {
                return Fail("snapshot machine has invalid input stack");
            }
        }
        for (std::uint8_t Index = 0; Index < Entity.OutputCount; ++Index)
        {
            if (LookupItem(Entity.Output[Index].ItemId) == nullptr ||
                Entity.Output[Index].Count == 0)
            {
                return Fail("snapshot machine has invalid output stack");
            }
        }
        for (std::uint8_t Index = 0; Index < Entity.StorageCount; ++Index)
        {
            if (LookupItem(Entity.Storage[Index].ItemId) == nullptr ||
                Entity.Storage[Index].Count == 0)
            {
                return Fail("snapshot machine has invalid storage stack");
            }
        }

        const std::int32_t Width = Entity.EffectiveWidth();
        const std::int32_t Height = Entity.EffectiveHeight();
        const std::int64_t MinX = Entity.X;
        const std::int64_t MinY = Entity.Y;
        if (MinX < MinWorldTile || MinY < MinWorldTile || MinX + Width - 1 > MaxWorldTile ||
            MinY + Height - 1 > MaxWorldTile)
        {
            return Fail("snapshot machine out of world bounds");
        }
        for (std::int32_t Y = Entity.Y; Y < Entity.Y + Height; ++Y)
        {
            for (std::int32_t X = Entity.X; X < Entity.X + Width; ++X)
            {
                if (!NewMachineTiles.emplace(MakeKey(X, Y), Slot).second)
                {
                    return Fail("snapshot machine footprint overlaps");
                }
            }
        }
    }

    for (std::uint32_t Slot = 0; Slot < NewBelts.size(); ++Slot)
    {
        Belt& Entity = NewBelts[Slot];
        if (!Entity.bAlive)
        {
            Entity = Belt{};
            Entity.Id = Slot;
            continue;
        }
        const Belt Serialized = Entity;
        Entity = Belt{};
        Entity.Id = Slot;
        Entity.bAlive = true;
        Entity.X = Serialized.X;
        Entity.Y = Serialized.Y;
        Entity.Direction = Serialized.Direction;
        Entity.Tier = Serialized.Tier;
        Entity.Count = Serialized.Count;
        Entity.Items = Serialized.Items;

        if (Entity.Direction >= 4 || Entity.Tier < 1 || Entity.Tier > 3)
        {
            return Fail("snapshot belt direction/tier out of range");
        }
        const Data::MachineDef* Def = FindBeltDef(Entity.Tier);
        if (Def == nullptr)
        {
            return Fail("snapshot belt tier has no def");
        }
        Entity.SpeedPerSecond = static_cast<std::uint16_t>(Def->BeltSpeedPerSecond);
        Entity.ProgressPerTick = BeltProgressPerTickForSpeed(Entity.SpeedPerSecond);
        if (Entity.Count > BeltItemsPerTile)
        {
            return Fail("snapshot belt item count out of range");
        }
        if (Entity.X < MinWorldTile || Entity.X > MaxWorldTile || Entity.Y < MinWorldTile ||
            Entity.Y > MaxWorldTile)
        {
            return Fail("snapshot belt out of world bounds");
        }
        for (std::uint8_t Index = 0; Index < Entity.Count; ++Index)
        {
            if (LookupItem(Entity.Items[Index].ItemId) == nullptr ||
                Entity.Items[Index].Progress > BeltProgressPerTile)
            {
                return Fail("snapshot belt has invalid item");
            }
            if (Index > 0 &&
                static_cast<std::int32_t>(Entity.Items[Index].Progress) -
                        static_cast<std::int32_t>(Entity.Items[Index - 1].Progress) <
                    static_cast<std::int32_t>(BeltItemSpacing))
            {
                return Fail("snapshot belt item spacing violated");
            }
        }
        const std::uint64_t Key = MakeKey(Entity.X, Entity.Y);
        if (NewMachineTiles.find(Key) != NewMachineTiles.end() ||
            !NewBeltTiles.emplace(Key, Slot).second)
        {
            return Fail("snapshot belt tile overlaps");
        }
    }

    // ---- S13.3 管道节点（缓冲是整数件数，没有逐件物品位置）----
    std::vector<PipeNode> NewPipes = Snapshot.Pipes;
    MachineTileIndex NewPipeTiles;
    NewPipeTiles.reserve(NewPipes.size());
    for (std::uint32_t Slot = 0; Slot < NewPipes.size(); ++Slot)
    {
        PipeNode& Entity = NewPipes[Slot];
        if (!Entity.bAlive)
        {
            Entity = PipeNode{};
            Entity.Id = Slot;
            continue;
        }
        const Data::MachineDef* Def = LookupMachine(Entity.DefId);
        if (Def == nullptr || Def->Kind != Data::MachineKind::Pipe)
        {
            return Fail("snapshot pipe has an unknown def");
        }
        if (Entity.Rotation >= PipeDirections ||
            static_cast<std::uint8_t>(Entity.Kind) > static_cast<std::uint8_t>(PipeNodeKind::Pump))
        {
            return Fail("snapshot pipe direction/kind out of range");
        }
        if (Entity.X < MinWorldTile || Entity.X > MaxWorldTile || Entity.Y < MinWorldTile ||
            Entity.Y > MaxWorldTile)
        {
            return Fail("snapshot pipe out of world bounds");
        }
        const std::uint16_t Capacity = Def->bPipePump ? PipePumpCapacity : PipeJointCapacity;
        if (Entity.Count > Capacity)
        {
            return Fail("snapshot pipe buffer out of range");
        }
        if (Entity.Count > 0 && LookupItem(Entity.ItemId) == nullptr)
        {
            return Fail("snapshot pipe has an invalid item");
        }
        if (Entity.Count == 0 && Entity.ItemId != Data::InvalidId)
        {
            return Fail("snapshot pipe has an item id but no items");
        }
        if (Entity.Count > 0 && Entity.ItemId == Data::InvalidId)
        {
            return Fail("snapshot pipe has items but no item id");
        }
        Entity.Id = Slot;
        Entity.Tier = Def->PipeTier == 0 ? 1 : Def->PipeTier;
        Entity.FlowPerSecond =
            static_cast<std::uint16_t>(std::max<std::int32_t>(0, Def->PipeFlowPerSecond));
        Entity.Capacity = Capacity;
        Entity.OutEdge = InvalidEntityId;
        Entity.Transferred = 0;
        const std::uint64_t Key = MakeKey(Entity.X, Entity.Y);
        if (NewMachineTiles.find(Key) != NewMachineTiles.end() ||
            NewBeltTiles.find(Key) != NewBeltTiles.end() ||
            !NewPipeTiles.emplace(Key, Slot).second)
        {
            return Fail("snapshot pipe tile overlaps");
        }
    }

    // 边由节点推导；快照带了边就必须与重建结果一致（坏档不能静默改拓扑）。
    {
        PipeNetwork Validator;
        Validator.SetNodes(NewPipes);
        Validator.Rebuild(NewMachineTiles);
        if (!Snapshot.PipeEdges.empty())
        {
            const std::vector<PipeEdge>& Actual = Validator.Edges();
            if (Actual.size() != Snapshot.PipeEdges.size())
            {
                return Fail("snapshot pipe edge count does not match its tiles");
            }
            for (std::size_t Index = 0; Index < Actual.size(); ++Index)
            {
                const PipeEdge& Saved = Snapshot.PipeEdges[Index];
                if (Saved.From != Actual[Index].From || Saved.To != Actual[Index].To ||
                    Saved.FlowPerSecond != Actual[Index].FlowPerSecond)
                {
                    return Fail("snapshot pipe edges do not match its tiles");
                }
            }
        }
    }

    // 校验通过，整体替换。
    MachineData = std::move(NewMachines);
    BeltData = std::move(NewBelts);
    MachineTiles = std::move(NewMachineTiles);
    BeltTiles = std::move(NewBeltTiles);
    PipeData.SetNodes(std::move(NewPipes));

    TickCounter = Snapshot.Tick;
    SeedValue = Snapshot.Seed;
    Rng.SetState(Snapshot.RngState);
    TechData = Snapshot.Tech;
    StatsData = Snapshot.Stats;
    PendingCommands.clear();
    LastCommandResultsData.clear();
    PendingResearchPoints = 0;
    StepAccumulatorUs = 0;
    bStructureDirty = false;
    Events.clear();

    EjectItems.assign(BeltData.size(), std::array<BeltItem, BeltItemsPerTile>{});
    EjectCounts.assign(BeltData.size(), 0);
    PowerGridData.Rebuild(MachineData, MachineTiles);
    RebuildBeltOrder();
    PipeData.Rebuild(MachineTiles);

    StatsData.Tick = TickCounter;
    StatsData.MachineCount = 0;
    StatsData.BeltCount = 0;
    StatsData.BeltItemCount = 0;
    StatsData.PipeCount = PipeData.AliveCount();
    StatsData.PipeItemCount = PipeData.TotalItems();
    for (const Machine& Entity : MachineData)
    {
        if (Entity.bAlive)
        {
            ++StatsData.MachineCount;
        }
    }
    for (const Belt& Entity : BeltData)
    {
        if (Entity.bAlive)
        {
            ++StatsData.BeltCount;
            StatsData.BeltItemCount += Entity.Count;
        }
    }
    return true;
}

} // namespace World::Sim
