// world - S5 UE 接入：FSimRuntime 实现。
#include "SimRuntime.h"

#include "FactorySave/Core/SaveFormat.h"
#include "FactorySave/Core/SaveReader.h"
#include "FactorySave/Core/SaveWriter.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <type_traits>
#include <utility>

namespace World::Game
{

static_assert(FPlayerSnapshot::MaxSlots == Save::MaxPlayerSlots,
              "FPlayerSnapshot must match Save::PlayerSave slots");
static_assert(InventorySaveSlots == Save::MaxPlayerSlots,
              "S25 inventory keeps AUR1's 18-slot persistence cap");
static_assert(std::is_same_v<decltype(FPlayerSnapshot::Slots), std::array<Sim::ItemStack, 18>>,
              "hotbar slot type must stay Sim::ItemStack");

namespace
{

double NowSeconds()
{
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

constexpr std::int64_t MaxFrameDeltaMs = 250; // 断点/卡顿后不要一次补太多步

std::uint16_t MachineIdByKey(const char* Key)
{
    if (const Data::MachineDef* Def = Data::FindMachineDef(std::string_view(Key)))
    {
        return Def->Id;
    }
    return Data::InvalidId;
}

} // namespace

FSimRuntime::FSimRuntime() = default;

FSimRuntime::~FSimRuntime() = default;

void FSimRuntime::Initialize(std::uint32_t InSeed)
{
    Seed = InSeed == 0 ? 1u : InSeed;
    ++WorldSerial;
    World.Reset(Seed);
    Terrain.emplace(Seed);
    Player = FPlayerSnapshot{};
    Inventory.Clear();
    Metrics = FMetrics{};
    LastBackupIndex = -1;
    bInitialized = true;
}

void FSimRuntime::Shutdown()
{
    bInitialized = false;
    Terrain.reset();
    Player = FPlayerSnapshot{};
    Inventory.Clear();
    Metrics = FMetrics{};
    LastBackupIndex = -1;
    World.Reset(1);
}

void FSimRuntime::SyncPlayerFromInventory()
{
    Player.Slots = {};
    Player.SlotCount = static_cast<std::uint8_t>(Inventory.PackInto(Player.Slots));
}

void FSimRuntime::AdoptInventoryFromPlayer()
{
    Inventory.UnpackFrom(Player.Slots, static_cast<int32_t>(Player.SlotCount));
}

void FSimRuntime::Enqueue(const Sim::SimCommand& Command)
{
    World.Enqueue(Command);
}

void FSimRuntime::Enqueue(std::span<const Sim::SimCommand> Commands)
{
    World.Enqueue(Commands);
}

int FSimRuntime::PumpMilliseconds(std::int64_t DeltaMilliseconds)
{
    if (!bInitialized)
    {
        return 0;
    }

    const std::int64_t Clamped = DeltaMilliseconds < 0
                                     ? 0
                                     : (DeltaMilliseconds > MaxFrameDeltaMs ? MaxFrameDeltaMs
                                                                            : DeltaMilliseconds);

    const double Start = NowSeconds();
    const int Steps = World.AdvanceMilliseconds(Clamped);
    const double ElapsedMs = (NowSeconds() - Start) * 1000.0;
    RecordPump(ElapsedMs, Steps);
    if (Steps > 0 && PostStepHook)
    {
        PostStepHook(Steps);
    }
    return Steps;
}

int FSimRuntime::StepFixed(int Count)
{
    if (!bInitialized || Count <= 0)
    {
        return 0;
    }

    const double Start = NowSeconds();
    int Steps = 0;
    for (int Index = 0; Index < Count; ++Index)
    {
        Steps += World.Step();
    }
    const double ElapsedMs = (NowSeconds() - Start) * 1000.0;
    Metrics.TotalStepMs += ElapsedMs;
    Metrics.TotalSteps += static_cast<std::uint64_t>(Steps);
    Metrics.SimMsPerStep = Metrics.TotalSteps > 0
                               ? Metrics.TotalStepMs / static_cast<double>(Metrics.TotalSteps)
                               : 0.0;
    Metrics.LastPumpMs = ElapsedMs;
    Metrics.LastPumpSteps = Steps;
    if (Steps > 0 && PostStepHook)
    {
        PostStepHook(Steps);
    }
    return Steps;
}

int FSimRuntime::AdvanceMilliseconds(std::int64_t DeltaMilliseconds)
{
    if (!bInitialized)
    {
        return 0;
    }
    const double Start = NowSeconds();
    const int Steps = World.AdvanceMilliseconds(DeltaMilliseconds);
    const double ElapsedMs = (NowSeconds() - Start) * 1000.0;
    Metrics.TotalStepMs += ElapsedMs;
    Metrics.TotalSteps += static_cast<std::uint64_t>(Steps);
    Metrics.SimMsPerStep = Metrics.TotalSteps > 0
                               ? Metrics.TotalStepMs / static_cast<double>(Metrics.TotalSteps)
                               : 0.0;
    Metrics.LastPumpMs = ElapsedMs;
    Metrics.LastPumpSteps = Steps;
    if (Steps > 0 && PostStepHook)
    {
        PostStepHook(Steps);
    }
    return Steps;
}

void FSimRuntime::SetPostStepHook(FPostStepHook Hook)
{
    PostStepHook = std::move(Hook);
}

void FSimRuntime::RecordPump(double ElapsedMs, int Steps)
{
    ++Metrics.Pumps;
    Metrics.LastPumpMs = ElapsedMs;
    Metrics.LastPumpSteps = Steps;
    Metrics.TotalStepMs += ElapsedMs;
    Metrics.TotalSteps += static_cast<std::uint64_t>(Steps);
    Metrics.SimMsPerStep = Metrics.TotalSteps > 0
                               ? Metrics.TotalStepMs / static_cast<double>(Metrics.TotalSteps)
                               : 0.0;
    Metrics.PeakStepsPerPump = Steps > Metrics.PeakStepsPerPump ? Steps : Metrics.PeakStepsPerPump;
}

const WorldGen::TerrainGenerator& FSimRuntime::GetTerrain() const
{
    // 未初始化时返回一个静态默认生成器，调用方不必判空（S5 只读）。
    static const WorldGen::TerrainGenerator Fallback(1u);
    return Terrain ? *Terrain : Fallback;
}

WorldGen::TerrainGenerator& FSimRuntime::GetTerrainMutable()
{
    // C2：未初始化时给一个进程内静态生成器，写入不会崩（也不会被任何东西读到）。
    static WorldGen::TerrainGenerator Fallback(1u);
    return Terrain ? *Terrain : Fallback;
}

std::int32_t FSimRuntime::GroundHeightCm(std::int32_t TileX, std::int32_t TileY) const
{
    if (!Terrain)
    {
        return 0;
    }
    return static_cast<std::int32_t>(Terrain->SampleHeightCm(TileX, TileY));
}

bool FSimRuntime::SaveToFile(const std::string& AbsolutePath, std::string* OutError)
{
    if (!bInitialized)
    {
        if (OutError != nullptr)
        {
            *OutError = "runtime is not initialized";
        }
        return false;
    }

    const std::filesystem::path Path = std::filesystem::path(AbsolutePath);
    if (Path.empty())
    {
        if (OutError != nullptr)
        {
            *OutError = "empty save path";
        }
        return false;
    }

    std::error_code DirectoryError;
    if (!Path.parent_path().empty())
    {
        std::filesystem::create_directories(Path.parent_path(), DirectoryError);
    }

    Save::SaveGame Game;
    if (!BuildSaveGame(Path.filename().string(), Game, OutError))
    {
        return false;
    }

    const Save::SaveIoResult Result = Save::SaveWriter::WriteFile(Path, Game);
    if (!Result.bOk)
    {
        if (OutError != nullptr)
        {
            *OutError = Result.Error.empty() ? "save failed" : Result.Error;
        }
        return false;
    }
    return true;
}

bool FSimRuntime::BuildSaveGame(const std::string& SaveName, Save::SaveGame& OutGame,
                                std::string* OutError)
{
    if (!bInitialized)
    {
        if (OutError != nullptr)
        {
            *OutError = "runtime is not initialized";
        }
        return false;
    }

    OutGame = Save::SaveGame{};
    OutGame.Meta.SaveName = SaveName;
    OutGame.Meta.BuildName = "world-S5";
    OutGame.Meta.PlaytimeSeconds =
        static_cast<std::uint64_t>(World.Tick() / static_cast<std::uint64_t>(Sim::TicksPerSecond));
    OutGame.Meta.CreatedUnixSeconds = 0;
    OutGame.World = World.BuildSnapshot();

    OutGame.Player.TileX = Player.TileX;
    OutGame.Player.TileY = Player.TileY;
    OutGame.Player.SubTileXMilli = Player.SubTileXMilli;
    OutGame.Player.SubTileYMilli = Player.SubTileYMilli;
    OutGame.Player.YawDegrees = Player.YawDegrees;
    OutGame.Player.Health = Player.Health;
    OutGame.Player.Power = Player.Power;
    OutGame.Player.SlotCount = Player.SlotCount;
    OutGame.Player.Slots = Player.Slots;

    // C1/C2：地形高度编辑覆盖层（SaveVersion 5 的 TerrainEdits 块）。
    // 不写这块，放置压平在「存档 → 重进」后就会丢（验收 flatten_save_reload 依赖它）。
    if (Terrain)
    {
        OutGame.TerrainEdits = Save::TerrainEditsSave::FromStore(Terrain->GetTerrainEdits());
    }

    // 写一个出生点区块的地形差分，验证 S2 TileDiff → S4 区块块 的链路。
    OutGame.Chunks.clear();
    Save::ChunkSave SpawnChunk;
    SpawnChunk.Coord = WorldGen::WorldTileToChunk(0, 0);
    SpawnChunk.Terrain.SetAt(0, 0, 1);
    SpawnChunk.Terrain.SetAt(1, 0, 1);
    OutGame.Chunks.push_back(SpawnChunk);
    return true;
}

bool FSimRuntime::LoadFromFile(const std::string& AbsolutePath, std::string* OutError)
{
    const std::filesystem::path Path = std::filesystem::path(AbsolutePath);
    Save::SaveGame Game;
    Save::SaveLoadReport Report;
    if (!Save::SaveReader::LoadWithBackup(Path, Game, &Report))
    {
        if (OutError != nullptr)
        {
            *OutError = Report.Error.empty() ? "load failed" : Report.Error;
        }
        return false;
    }

    const char* ApplyError = nullptr;
    if (!World.ApplySnapshot(Game.World, &ApplyError))
    {
        if (OutError != nullptr)
        {
            *OutError = ApplyError != nullptr ? ApplyError : "ApplySnapshot rejected the save";
        }
        return false;
    }

    Seed = Game.World.Seed == 0 ? Seed : Game.World.Seed;
    ++WorldSerial;
    Terrain.emplace(Seed);
    // C1/C2：把存档里的地形编辑覆盖层灌回新的生成器（v4 及更早读档后为空 → 什么都不做）。
    if (!Game.TerrainEdits.IsEmpty())
    {
        std::string EditError;
        if (!Game.TerrainEdits.ApplyToStore(Terrain->GetMutableTerrainEdits(), &EditError))
        {
            if (OutError != nullptr)
            {
                *OutError = EditError.empty() ? "terrain edits rejected" : EditError;
            }
            return false;
        }
    }
    bInitialized = true;
    LastBackupIndex = Report.BackupIndex;

    Player = FPlayerSnapshot{};
    Player.TileX = Game.Player.TileX;
    Player.TileY = Game.Player.TileY;
    Player.SubTileXMilli = Game.Player.SubTileXMilli;
    Player.SubTileYMilli = Game.Player.SubTileYMilli;
    Player.YawDegrees = Game.Player.YawDegrees;
    Player.Health = Game.Player.Health;
    Player.Power = Game.Player.Power;
    Player.SlotCount = Game.Player.SlotCount;
    Player.Slots = Game.Player.Slots;
    AdoptInventoryFromPlayer();
    return true;
}

FSimRuntime::FSpawnReport FSimRuntime::SpawnTestLayout(int MachineCount, std::int32_t OriginX,
                                                       std::int32_t OriginY, std::int32_t Spacing)
{
    FSpawnReport Report;
    Report.Requested = MachineCount < 0 ? 0 : MachineCount;
    Report.OriginX = OriginX;
    Report.OriginY = OriginY;
    if (!bInitialized || Report.Requested == 0)
    {
        return Report;
    }

    constexpr const char* MachineKeys[] = {
        "miner", "furnace", "assembler", "crusher", "chest",
        "generator", "inserter", "power_pole", "lab", "gun_turret",
    };
    constexpr int MachineKeyCount = static_cast<int>(sizeof(MachineKeys) / sizeof(MachineKeys[0]));

    const int Columns = 10;
    const std::int32_t Step = Spacing < 1 ? 1 : Spacing;

    std::vector<Sim::SimCommand> Commands;
    Commands.reserve(static_cast<std::size_t>(Report.Requested) + 32);

    for (int Index = 0; Index < Report.Requested; ++Index)
    {
        const int Column = Index % Columns;
        const int Row = Index / Columns;
        const std::int32_t X = OriginX + static_cast<std::int32_t>(Column) * Step;
        const std::int32_t Y = OriginY + static_cast<std::int32_t>(Row) * Step;
        const std::uint16_t DefId = MachineIdByKey(MachineKeys[Index % MachineKeyCount]);
        if (DefId == Data::InvalidId)
        {
            continue;
        }
        Commands.push_back(Sim::SimCommand::BuildMachine(X, Y, DefId, static_cast<std::uint8_t>(Index % 4)));
    }

    // 一条传送带（3 档 + 方向）放在机器网格下方，证明传送带也走同一条命令 + 渲染链路。
    const std::int32_t BeltCount = 20;
    const std::int32_t BeltY = OriginY - 3;
    for (std::int32_t Index = 0; Index < BeltCount; ++Index)
    {
        Commands.push_back(Sim::SimCommand::BuildBelt(OriginX + Index, BeltY,
                                                      static_cast<std::uint8_t>(1 + (Index % 3)),
                                                      /*Direction=*/1));
    }

    World.Enqueue(Commands);
    World.Step();

    for (const Sim::CommandResult& Result : World.LastCommandResults())
    {
        if (!Result.bOk)
        {
            ++Report.Rejected;
            continue;
        }
        switch (Result.Command.Type)
        {
        case Sim::SimCommandType::BuildMachine:
            ++Report.MachinesBuilt;
            break;
        case Sim::SimCommandType::BuildBelt:
            ++Report.BeltsBuilt;
            break;
        default:
            break;
        }
    }
    return Report;
}

FHudState FSimRuntime::BuildHudState() const
{
    FHudState State;
    const Sim::SimStats& Stats = World.GetStats();
    State.Tick = World.Tick();
    State.Machines = static_cast<int>(Stats.MachineCount);
    State.Belts = static_cast<int>(Stats.BeltCount);
    State.BeltItems = static_cast<int>(Stats.BeltItemCount);
    State.Pipes = static_cast<int>(Stats.PipeCount);
    State.PipeItems = static_cast<int>(Stats.PipeItemCount);
    State.PowerSupplyPercent = static_cast<int>(Stats.PowerSupplyPercent);
    State.PowerGenerationKw = Stats.PowerGenerationKw;
    State.PowerLoadKw = Stats.PowerLoadKw;
    State.Health = static_cast<int>(Player.Health);
    State.MaxHealth = static_cast<int>(Player.MaxHealth);
    State.HotbarSlots = static_cast<int>(Player.SlotCount);

    // S7：背包非空时以背包为准（快捷栏 9 + 背包 9）；否则退回 S5 的 Player 视图。
    const bool bUseInventory = Inventory.UsedSlotCount() > 0;
    auto SlotText = [](int32_t DisplayIndex, const Sim::ItemStack& Slot) -> std::string
    {
        if (Slot.ItemId != Data::InvalidId && Slot.Count > 0)
        {
            const Data::ItemDef* Def = Sim::LookupItem(Slot.ItemId);
            return std::to_string(DisplayIndex) + ":" +
                   (Def != nullptr ? std::string(Def->Key) : std::string("item")) + " x" +
                   std::to_string(Slot.Count);
        }
        return std::to_string(DisplayIndex) + ":--";
    };

    for (std::size_t Index = 0; Index < State.Hotbar.size(); ++Index)
    {
        std::string Text = std::to_string(Index + 1) + ":--";
        if (bUseInventory)
        {
            if (Index < static_cast<std::size_t>(InventoryHotbarSlots))
            {
                const FInvSlot& Slot = Inventory.GetSlot(static_cast<int32_t>(Index));
                Text = SlotText(static_cast<int32_t>(Index) + 1,
                                Sim::ItemStack{Slot.ItemId, Slot.Count});
            }
        }
        else if (Index < Player.Slots.size())
        {
            Text = SlotText(static_cast<int32_t>(Index) + 1, Player.Slots[Index]);
        }
        State.Hotbar[Index] = Text;
    }

    for (std::size_t Index = 0; Index < State.Backpack.size(); ++Index)
    {
        if (!bUseInventory)
        {
            State.Backpack[Index] = std::to_string(Index + 1) + ":--";
            continue;
        }
        const FInvSlot& Slot =
            Inventory.GetSlot(InventoryHotbarSlots + static_cast<int32_t>(Index));
        State.Backpack[Index] =
            SlotText(static_cast<int32_t>(Index) + 1, Sim::ItemStack{Slot.ItemId, Slot.Count});
    }
    return State;
}

} // namespace World::Game
