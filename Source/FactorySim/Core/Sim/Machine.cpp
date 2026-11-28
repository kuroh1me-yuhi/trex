// world - 机器实现（S3）。
#include "FactorySim/Core/Sim/Machine.h"

#include "FactorySim/Core/Sim/SimWorld.h"

#include <algorithm>
#include <cstring>

namespace World::Sim
{
namespace
{

void CompactStacks(std::array<ItemStack, MaxBufferTypes>& Stacks, std::uint8_t& Count) noexcept
{
    std::uint8_t Write = 0;
    for (std::uint8_t Read = 0; Read < Count; ++Read)
    {
        if (Stacks[Read].Count > 0 && Stacks[Read].ItemId != Data::InvalidId)
        {
            if (Write != Read)
            {
                Stacks[Write] = Stacks[Read];
            }
            ++Write;
        }
    }
    for (std::uint8_t Index = Write; Index < Count; ++Index)
    {
        Stacks[Index] = ItemStack{};
    }
    Count = Write;
}

void CompactStorage(std::array<ItemStack, MaxChestSlots>& Stacks, std::uint8_t& Count) noexcept
{
    std::uint8_t Write = 0;
    for (std::uint8_t Read = 0; Read < Count; ++Read)
    {
        if (Stacks[Read].Count > 0 && Stacks[Read].ItemId != Data::InvalidId)
        {
            if (Write != Read)
            {
                Stacks[Write] = Stacks[Read];
            }
            ++Write;
        }
    }
    for (std::uint8_t Index = Write; Index < Count; ++Index)
    {
        Stacks[Index] = ItemStack{};
    }
    Count = Write;
}

std::uint16_t StackSizeFor(std::uint16_t ItemId) noexcept
{
    const Data::ItemDef* Item = LookupItem(ItemId);
    if (Item != nullptr && Item->StackSize > 0)
    {
        return Item->StackSize;
    }
    return 100;
}

bool KindIsCrafter(Data::MachineKind Kind) noexcept
{
    switch (Kind)
    {
    case Data::MachineKind::Smelter:
    case Data::MachineKind::Assembler:
    case Data::MachineKind::Crusher:
    case Data::MachineKind::Foundry:
    case Data::MachineKind::Chemical:
        return true;
    default:
        return false;
    }
}

} // namespace

bool IsFlowControlMachineDef(const Data::MachineDef& Def) noexcept
{
    return Def.Key == "splitter" || Def.Key == "merger";
}

bool IsFlowControlMachineDefId(std::uint16_t DefId) noexcept
{
    const Data::MachineDef* Def = LookupMachine(DefId);
    return Def != nullptr && IsFlowControlMachineDef(*Def);
}

const char* MachineStatusKey(MachineStatus Status) noexcept
{
    switch (Status)
    {
    case MachineStatus::Idle:
        return "idle";
    case MachineStatus::Running:
        return "running";
    case MachineStatus::NoRecipe:
        return "no_recipe";
    case MachineStatus::NoPower:
        return "no_power";
    case MachineStatus::MissingInput:
        return "missing_input";
    case MachineStatus::OutputFull:
        return "output_full";
    case MachineStatus::NoFuel:
        return "no_fuel";
    case MachineStatus::Blocked:
        return "blocked";
    case MachineStatus::Disabled:
        return "disabled";
    }
    return "unknown";
}

void Machine::Configure(std::uint16_t InDefId, std::uint8_t InRotation) noexcept
{
    const std::uint32_t KeepId = Id;
    const bool KeepAlive = bAlive;
    *this = Machine{};
    Id = static_cast<EntityId>(KeepId);
    bAlive = KeepAlive;

    DefId = InDefId;
    Rotation = static_cast<std::uint8_t>(InRotation & 3u);

    const Data::MachineDef* Def = LookupMachine(InDefId);
    if (Def == nullptr)
    {
        Width = 1;
        Height = 1;
        Kind = Data::MachineKind::Wall;
        Status = MachineStatus::Disabled;
        return;
    }

    Width = Def->Width == 0 ? 1 : Def->Width;
    Height = Def->Height == 0 ? 1 : Def->Height;
    Kind = Def->Kind;
    ConsumeKw = Def->ConsumeKw;
    ProduceKw = Def->ProduceKw;
    SupplyRadius = static_cast<std::uint8_t>(std::max(0, Def->SupplyRadius));
    // 采矿机/研究所的数据表没填 CraftSpeedPercent（默认 0），按 100% 处理。
    CraftSpeedPercent = Def->CraftSpeedPercent > 0 ? Def->CraftSpeedPercent : 100;
    TicksPerSwing = Def->InserterTicksPerSwing;
    if (Kind == Data::MachineKind::Inserter && TicksPerSwing == 0)
    {
        TicksPerSwing = 5;
    }
    MiningTicksPerItem = Def->MiningTicksPerItem;
    LabTicksPerCycle = Def->LabTicksPerCycle;
    LabPacksPerCycle = Def->LabPacksPerCycle;
    LabPointsPerCycle = Def->LabPointsPerCycle;
    FuelItemCount = std::min<std::uint8_t>(Def->FuelItemCount, Data::MaxMachineFuels);
    for (std::uint8_t Index = 0; Index < Data::MaxMachineFuels; ++Index)
    {
        FuelItems[Index] = Def->FuelItems[Index];
    }
    TicksPerFuelUnit = Def->TicksPerFuelUnit;

    if (Kind == Data::MachineKind::Miner)
    {
        OutputItemId = Data::FindItemId("magnetite_ore");
    }

    Status = MachineStatus::Idle;
}

std::int32_t Machine::EffectiveWidth() const noexcept
{
    return (Rotation & 1u) != 0 ? static_cast<std::int32_t>(Height) : static_cast<std::int32_t>(Width);
}

std::int32_t Machine::EffectiveHeight() const noexcept
{
    return (Rotation & 1u) != 0 ? static_cast<std::int32_t>(Width) : static_cast<std::int32_t>(Height);
}

bool Machine::CoversTile(std::int32_t TileX, std::int32_t TileY) const noexcept
{
    return TileX >= X && TileY >= Y && TileX < X + EffectiveWidth() &&
           TileY < Y + EffectiveHeight();
}

bool Machine::IsPowerNode() const noexcept
{
    return Kind == Data::MachineKind::PowerPole || ProduceKw > 0 || ConsumeKw > 0;
}

bool Machine::IsCrafter() const noexcept
{
    return KindIsCrafter(Kind);
}

bool Machine::IsSplitter() const noexcept
{
    return Kind == Data::MachineKind::Belt && DefId == Data::FindMachineId("splitter");
}

bool Machine::IsMerger() const noexcept
{
    return Kind == Data::MachineKind::Belt && DefId == Data::FindMachineId("merger");
}

std::int32_t Machine::EffectiveSpeedPercent() const noexcept
{
    // T1 = 100，T2 = 200，精炼厂 = 150。先乘后除，全程整数；SupplyPercent 也是整数。
    return std::max<std::int32_t>(1, CraftSpeedPercent * static_cast<std::int32_t>(SupplyPercent) /
                                         100);
}

std::int32_t Machine::EstimatedTicksRemaining() const noexcept
{
    if (Duration <= 0 || Progress >= Duration)
    {
        return 0;
    }
    const std::int32_t Speed = EffectiveSpeedPercent();
    return (Duration - Progress + Speed - 1) / Speed;
}

bool Machine::RecipeFits(const Data::RecipeDef& Recipe) const noexcept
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

std::int32_t Machine::InputCountOf(std::uint16_t ItemId) const noexcept
{
    for (std::uint8_t Index = 0; Index < InputCount; ++Index)
    {
        if (Input[Index].ItemId == ItemId)
        {
            return Input[Index].Count;
        }
    }
    return 0;
}

std::int32_t Machine::OutputCountOf(std::uint16_t ItemId) const noexcept
{
    for (std::uint8_t Index = 0; Index < OutputCount; ++Index)
    {
        if (Output[Index].ItemId == ItemId)
        {
            return Output[Index].Count;
        }
    }
    return 0;
}

bool Machine::HasInputs(const Data::RecipeDef& Recipe) const noexcept
{
    for (std::uint8_t Index = 0; Index < Recipe.InputCount; ++Index)
    {
        const Data::RecipeIo& Need = Recipe.Inputs[Index];
        if (InputCountOf(Need.ItemId) < static_cast<std::int32_t>(Need.Count))
        {
            return false;
        }
    }
    return true;
}

std::int32_t Machine::ConsumeInputs(const Data::RecipeDef& Recipe) noexcept
{
    std::int32_t Consumed = 0;
    for (std::uint8_t Index = 0; Index < Recipe.InputCount; ++Index)
    {
        const Data::RecipeIo& Need = Recipe.Inputs[Index];
        for (std::uint8_t Slot = 0; Slot < InputCount; ++Slot)
        {
            if (Input[Slot].ItemId == Need.ItemId)
            {
                const std::uint16_t Take = std::min<std::uint16_t>(Input[Slot].Count, Need.Count);
                Input[Slot].Count = static_cast<std::uint16_t>(Input[Slot].Count - Take);
                Consumed += static_cast<std::int32_t>(Take);
                break;
            }
        }
    }
    CompactStacks(Input, InputCount);
    return Consumed;
}

bool Machine::CanStoreOutputs(const Data::RecipeDef& Recipe) const noexcept
{
    for (std::uint8_t Index = 0; Index < Recipe.OutputCount; ++Index)
    {
        const Data::RecipeIo& Wanted = Recipe.Outputs[Index];
        bool bHasSlot = false;
        for (std::uint8_t Slot = 0; Slot < OutputCount; ++Slot)
        {
            if (this->Output[Slot].ItemId == Wanted.ItemId)
            {
                if (static_cast<std::int32_t>(this->Output[Slot].Count) +
                        static_cast<std::int32_t>(Wanted.Count) >
                    static_cast<std::int32_t>(MaxBufferCount))
                {
                    return false;
                }
                bHasSlot = true;
                break;
            }
        }
        if (!bHasSlot && OutputCount >= MaxBufferTypes)
        {
            return false;
        }
    }
    return true;
}

std::int32_t Machine::AddOutputs(const Data::RecipeDef& Recipe) noexcept
{
    std::int32_t Added = 0;
    for (std::uint8_t Index = 0; Index < Recipe.OutputCount; ++Index)
    {
        const Data::RecipeIo& Need = Recipe.Outputs[Index];
        bool bStored = false;
        for (std::uint8_t Slot = 0; Slot < OutputCount; ++Slot)
        {
            if (Output[Slot].ItemId == Need.ItemId)
            {
                const std::int32_t Room = static_cast<std::int32_t>(MaxBufferCount) -
                                          static_cast<std::int32_t>(Output[Slot].Count);
                const std::int32_t Take = std::min<std::int32_t>(Room, Need.Count);
                Output[Slot].Count = static_cast<std::uint16_t>(Output[Slot].Count + Take);
                Added += Take;
                bStored = true;
                break;
            }
        }
        if (!bStored && OutputCount < MaxBufferTypes)
        {
            Output[OutputCount] = ItemStack{Need.ItemId, Need.Count};
            Added += Need.Count;
            ++OutputCount;
        }
    }
    return Added;
}

std::int32_t Machine::AddInputItem(std::uint16_t ItemId, std::int32_t Count) noexcept
{
    if (ItemId == Data::InvalidId || Count <= 0)
    {
        return 0;
    }

    for (std::uint8_t Slot = 0; Slot < InputCount; ++Slot)
    {
        if (Input[Slot].ItemId == ItemId)
        {
            const std::int32_t Room =
                static_cast<std::int32_t>(MaxBufferCount) - static_cast<std::int32_t>(Input[Slot].Count);
            const std::int32_t Take = std::min(Room, Count);
            Input[Slot].Count = static_cast<std::uint16_t>(Input[Slot].Count + Take);
            return Take;
        }
    }

    if (InputCount >= MaxBufferTypes)
    {
        return 0;
    }

    const std::int32_t Take = std::min<std::int32_t>(Count, MaxBufferCount);
    Input[InputCount] = ItemStack{ItemId, static_cast<std::uint16_t>(Take)};
    ++InputCount;
    return Take;
}

std::int32_t Machine::StoreItem(std::uint16_t ItemId, std::int32_t Count) noexcept
{
    if (ItemId == Data::InvalidId || Count <= 0)
    {
        return 0;
    }

    const std::uint16_t StackSize = StackSizeFor(ItemId);
    std::int32_t Stored = 0;

    while (Stored < Count)
    {
        bool bAdded = false;
        for (std::uint8_t Slot = 0; Slot < StorageCount; ++Slot)
        {
            if (Storage[Slot].ItemId == ItemId && Storage[Slot].Count < StackSize)
            {
                Storage[Slot].Count = static_cast<std::uint16_t>(Storage[Slot].Count + 1);
                ++Stored;
                bAdded = true;
                break;
            }
        }
        if (bAdded)
        {
            continue;
        }
        if (StorageCount >= MaxChestSlots)
        {
            break;
        }
        Storage[StorageCount] = ItemStack{ItemId, 1};
        ++StorageCount;
        ++Stored;
    }

    return Stored;
}

bool Machine::TakeStoredItem(std::uint16_t& OutItemId) noexcept
{
    for (std::uint8_t Slot = 0; Slot < StorageCount; ++Slot)
    {
        if (Storage[Slot].Count > 0)
        {
            OutItemId = Storage[Slot].ItemId;
            Storage[Slot].Count = static_cast<std::uint16_t>(Storage[Slot].Count - 1);
            if (Storage[Slot].Count == 0)
            {
                CompactStorage(Storage, StorageCount);
            }
            return true;
        }
    }
    return false;
}

bool Machine::TakeOutputItem(std::uint16_t& OutItemId) noexcept
{
    if (OutputCount == 0 || Output[0].Count == 0)
    {
        return false;
    }
    OutItemId = Output[0].ItemId;
    Output[0].Count = static_cast<std::uint16_t>(Output[0].Count - 1);
    if (Output[0].Count == 0)
    {
        CompactStacks(Output, OutputCount);
    }
    return true;
}

bool Machine::TakeInputItem(std::uint16_t ItemId) noexcept
{
    for (std::uint8_t Slot = 0; Slot < InputCount; ++Slot)
    {
        if (Input[Slot].ItemId == ItemId && Input[Slot].Count > 0)
        {
            Input[Slot].Count = static_cast<std::uint16_t>(Input[Slot].Count - 1);
            if (Input[Slot].Count == 0)
            {
                CompactStacks(Input, InputCount);
            }
            return true;
        }
    }
    return false;
}

MachineTickOutcome Machine::TickCrafting(const Data::RecipeDef& Recipe,
                                         std::uint8_t SupplyPercentValue) noexcept
{
    MachineTickOutcome Outcome;

    if (!RecipeFits(Recipe))
    {
        Status = MachineStatus::Disabled;
        return Outcome;
    }
    if (SupplyPercentValue == 0)
    {
        Status = MachineStatus::NoPower;
        return Outcome;
    }
    if (Duration <= 0)
    {
        Duration = std::max<std::int32_t>(100, static_cast<std::int32_t>(Recipe.TimeTicks) * 100);
    }

    // S12：T2 速度倍率在这里生效。Progress 是「百分比-ticks」，满速 100/tick：
    // 200% => 每 tick +200，150% => 每 tick +150；全部整数，不累计浮点误差。
    const std::int32_t Speed = std::max<std::int32_t>(
        1, CraftSpeedPercent * static_cast<std::int32_t>(SupplyPercentValue) / 100);

    if (Progress <= 0)
    {
        if (!HasInputs(Recipe))
        {
            Status = MachineStatus::MissingInput;
            return Outcome;
        }
        if (!CanStoreOutputs(Recipe))
        {
            Status = MachineStatus::OutputFull;
            return Outcome;
        }
        Outcome.ItemsConsumed = ConsumeInputs(Recipe);
        Progress = 0;
    }

    Progress += Speed;
    if (Progress >= Duration)
    {
        if (!CanStoreOutputs(Recipe))
        {
            Progress = Duration;
            Status = MachineStatus::OutputFull;
            return Outcome;
        }
        Outcome.ItemsProduced = AddOutputs(Recipe);
        Progress = 0;
    }

    if (Progress == 0 && !HasInputs(Recipe))
    {
        Status = MachineStatus::MissingInput;
    }
    else if (Progress == 0 && !CanStoreOutputs(Recipe))
    {
        Status = MachineStatus::OutputFull;
    }
    else
    {
        Status = MachineStatus::Running;
    }
    return Outcome;
}

MachineTickOutcome Machine::TickMiner(std::uint8_t SupplyPercentValue,
                                      IMinerOreProvider* OreProvider) noexcept
{
    MachineTickOutcome Outcome;

    if (SupplyPercentValue == 0)
    {
        Status = MachineStatus::NoPower;
        return Outcome;
    }
    if (OutputItemId == Data::InvalidId)
    {
        Status = MachineStatus::NoRecipe;
        return Outcome;
    }
    if (Duration <= 0)
    {
        Duration = std::max<std::int32_t>(100, MiningTicksPerItem * 100);
    }

    bool bOutputExists = false;
    bool bOutputRoom = false;
    for (std::uint8_t Slot = 0; Slot < OutputCount; ++Slot)
    {
        if (Output[Slot].ItemId == OutputItemId)
        {
            bOutputExists = true;
            bOutputRoom = Output[Slot].Count < MaxBufferCount;
            break;
        }
    }
    if (!bOutputExists)
    {
        bOutputRoom = OutputCount < MaxBufferTypes;
    }
    if (!bOutputRoom)
    {
        Status = MachineStatus::OutputFull;
        return Outcome;
    }

    const std::int32_t Speed = std::max<std::int32_t>(
        1, CraftSpeedPercent * static_cast<std::int32_t>(SupplyPercentValue) / 100);

    // S7 采矿接入：产出一件之前先向矿脉要 1 件（未安装提供者 = S3 的无限产出）。
    // 矿脉耗尽时不推进进度，Status 用 MissingInput 表达「没有可采矿石」；
    // 储量是否耗尽由 S7 的 FOreField 自己记录，S3 不需要新枚举。
    if (OreProvider != nullptr && Progress + Speed >= Duration && !OreProvider->ConsumeMinerOre(*this))
    {
        Status = MachineStatus::MissingInput;
        return Outcome;
    }

    Progress += Speed;
    if (Progress >= Duration)
    {
        if (bOutputExists)
        {
            for (std::uint8_t Slot = 0; Slot < OutputCount; ++Slot)
            {
                if (Output[Slot].ItemId == OutputItemId)
                {
                    Output[Slot].Count = static_cast<std::uint16_t>(Output[Slot].Count + 1);
                    break;
                }
            }
        }
        else
        {
            Output[OutputCount] = ItemStack{OutputItemId, 1};
            ++OutputCount;
        }
        Outcome.ItemsProduced = 1;
        Progress = 0;
    }
    Status = MachineStatus::Running;
    return Outcome;
}

MachineTickOutcome Machine::TickLab(std::uint8_t SupplyPercentValue) noexcept
{
    MachineTickOutcome Outcome;

    if (SupplyPercentValue == 0)
    {
        Status = MachineStatus::NoPower;
        return Outcome;
    }
    if (Duration <= 0)
    {
        Duration = std::max<std::int32_t>(100, static_cast<std::int32_t>(LabTicksPerCycle) * 100);
    }

    static constexpr std::uint16_t ResearchPackId = Data::FindItemId("research_pack");
    const std::uint8_t PacksPerCycle = LabPacksPerCycle == 0 ? 1 : LabPacksPerCycle;

    if (Progress <= 0)
    {
        for (std::uint8_t Index = 0; Index < PacksPerCycle; ++Index)
        {
            if (!TakeInputItem(ResearchPackId))
            {
                Status = MachineStatus::MissingInput;
                return Outcome;
            }
            ++Outcome.ItemsConsumed;
        }
        Progress = 0;
    }

    const std::int32_t Speed = std::max<std::int32_t>(
        1, CraftSpeedPercent * static_cast<std::int32_t>(SupplyPercentValue) / 100);
    Progress += Speed;
    if (Progress >= Duration)
    {
        Outcome.ResearchPoints = static_cast<std::uint32_t>(std::max(0, LabPointsPerCycle));
        Progress = 0;
    }
    Status = MachineStatus::Running;
    return Outcome;
}

bool Machine::TickGeneratorFuel() noexcept
{
    bFuelActive = false;
    if (Kind != Data::MachineKind::Generator)
    {
        return false;
    }

    if (FuelTicks > 0)
    {
        --FuelTicks;
        bFuelActive = true;
        return true;
    }

    for (std::uint8_t Slot = 0; Slot < InputCount; ++Slot)
    {
        if (Input[Slot].Count == 0)
        {
            continue;
        }
        bool bFuel = false;
        for (std::uint8_t Fuel = 0; Fuel < FuelItemCount; ++Fuel)
        {
            if (FuelItems[Fuel] == Input[Slot].ItemId && FuelItems[Fuel] != Data::InvalidId)
            {
                bFuel = true;
                break;
            }
        }
        if (!bFuel)
        {
            continue;
        }

        const std::uint16_t ItemId = Input[Slot].ItemId;
        Input[Slot].Count = static_cast<std::uint16_t>(Input[Slot].Count - 1);
        if (Input[Slot].Count == 0)
        {
            CompactStacks(Input, InputCount);
        }

        std::int32_t BurnTicks = 1;
        const Data::ItemDef* Item = LookupItem(ItemId);
        if (Item != nullptr)
        {
            BurnTicks = Item->FuelValue * std::max(1, TicksPerFuelUnit);
        }
        if (BurnTicks <= 0)
        {
            BurnTicks = 1;
        }
        FuelTicks = BurnTicks - 1;
        bFuelActive = true;
        return true;
    }

    return false;
}

void Machine::ClearRuntime() noexcept
{
    Status = MachineStatus::Idle;
    SupplyPercent = 0;
    Progress = 0;
    Duration = 0;
    RecipeId = Data::InvalidId;
    OutputItemId = Kind == Data::MachineKind::Miner ? Data::FindItemId("magnetite_ore") : Data::InvalidId;
    InputCount = 0;
    Input = {};
    OutputCount = 0;
    Output = {};
    StorageCount = 0;
    Storage = {};
    FuelTicks = 0;
    bFuelActive = false;
    SwingPhase = 0;
    SwingProgress = 0;
    HeldItem = Data::InvalidId;
    HeldCount = 0;
}

// ---------------------------------------------------------------------------
// SimWorld::TickMachines —— 机器配方阶段
// ---------------------------------------------------------------------------

void SimWorld::TickMachines()
{
    for (std::uint32_t Slot = 0; Slot < MachineData.size(); ++Slot)
    {
        Machine& Entity = MachineData[Slot];
        if (!Entity.bAlive || Entity.IsInserter())
        {
            continue;
        }

        MachineTickOutcome Outcome;
        switch (Entity.Kind)
        {
        case Data::MachineKind::Generator:
            Entity.Status = Entity.bFuelActive ? MachineStatus::Running : MachineStatus::NoFuel;
            break;

        case Data::MachineKind::Miner:
            Outcome = Entity.TickMiner(Entity.SupplyPercent, MinerOreProvider);
            break;

        case Data::MachineKind::Lab:
            if (TechData.CurrentTech == Data::InvalidId)
            {
                Entity.Status = MachineStatus::Idle;
            }
            else
            {
                Outcome = Entity.TickLab(Entity.SupplyPercent);
            }
            break;

        case Data::MachineKind::Smelter:
        case Data::MachineKind::Assembler:
        case Data::MachineKind::Crusher:
        case Data::MachineKind::Foundry:
        case Data::MachineKind::Chemical:
        {
            if (Entity.RecipeId == Data::InvalidId)
            {
                Entity.Status = MachineStatus::NoRecipe;
                break;
            }
            const Data::RecipeDef* Recipe = LookupRecipe(Entity.RecipeId);
            if (Recipe == nullptr)
            {
                Entity.Status = MachineStatus::Disabled;
                break;
            }
            Outcome = Entity.TickCrafting(*Recipe, Entity.SupplyPercent);
            break;
        }

        default:
            Entity.Status = MachineStatus::Idle;
            break;
        }

        StatsData.ItemsProduced += static_cast<std::uint64_t>(Outcome.ItemsProduced);
        StatsData.ItemsConsumed += static_cast<std::uint64_t>(Outcome.ItemsConsumed);
        PendingResearchPoints += Outcome.ResearchPoints;
    }
}

} // namespace World::Sim
