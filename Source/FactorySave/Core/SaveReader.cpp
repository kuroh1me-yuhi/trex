// world - AUR1 存档读取实现（S4）
#include "FactorySave/Core/SaveReader.h"

#include "FactorySave/Core/BackupRotation.h"
#include "FactorySave/Core/Migration.h"
#include "FactorySave/Core/SaveBinary.h"
#include "FactorySave/Core/SaveIdMap.h"
#include "FactorySave/Core/SaveWriter.h"
#include "FactorySave/Core/TerrainMigration.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <set>
#include <string_view>
#include <utility>

namespace World::Save
{

namespace
{

void SetReaderError(std::string* OutError, std::string Message)
{
    if (OutError != nullptr)
    {
        *OutError = std::move(Message);
    }
}

bool ReadAllBytes(const std::filesystem::path& Path, std::vector<std::uint8_t>& OutBytes,
                  std::string* OutError)
{
    std::error_code Error;
    if (!std::filesystem::exists(Path, Error))
    {
        SetReaderError(OutError, "save file does not exist: " + Path.string());
        return false;
    }
    if (!std::filesystem::is_regular_file(Path, Error))
    {
        SetReaderError(OutError, "save path is not a regular file: " + Path.string());
        return false;
    }
    const std::uintmax_t FileSize = std::filesystem::file_size(Path, Error);
    if (Error)
    {
        SetReaderError(OutError, "cannot stat save file: " + Error.message());
        return false;
    }
    if (FileSize > MaxSaveFileBytes)
    {
        SetReaderError(OutError, "save file is larger than the format limit");
        return false;
    }

    std::ifstream In(Path, std::ios::binary);
    if (!In)
    {
        SetReaderError(OutError, "cannot open save file for read: " + Path.string());
        return false;
    }
    OutBytes.resize(static_cast<std::size_t>(FileSize));
    if (FileSize > 0)
    {
        In.read(reinterpret_cast<char*>(OutBytes.data()),
                static_cast<std::streamsize>(OutBytes.size()));
        if (!In)
        {
            SetReaderError(OutError, "short read from save file");
            return false;
        }
    }
    return true;
}

bool ReadPrefix(const std::filesystem::path& Path, std::size_t MaxBytes,
                std::vector<std::uint8_t>& OutBytes, std::string* OutError)
{
    std::ifstream In(Path, std::ios::binary);
    if (!In)
    {
        SetReaderError(OutError, "cannot open save file for read: " + Path.string());
        return false;
    }
    OutBytes.resize(MaxBytes);
    In.read(reinterpret_cast<char*>(OutBytes.data()), static_cast<std::streamsize>(MaxBytes));
    const std::streamsize Got = In.gcount();
    if (Got <= 0)
    {
        SetReaderError(OutError, "save file is empty");
        return false;
    }
    OutBytes.resize(static_cast<std::size_t>(Got));
    return true;
}

struct BlockRefs
{
    const Binary::Block* Dictionary = nullptr;
    const Binary::Block* Metadata = nullptr;
    const Binary::Block* World = nullptr;
    const Binary::Block* Machines = nullptr;
    const Binary::Block* Belts = nullptr;
    const Binary::Block* Pipes = nullptr;
    const Binary::Block* Chunks = nullptr;
    const Binary::Block* TerrainEdits = nullptr;
    const Binary::Block* Player = nullptr;
    const Binary::Block* Space = nullptr;
};

bool CollectBlocks(const std::vector<Binary::Block>& Blocks, bool bRequireDictionary,
                   bool bRequirePipes, bool bRequireSpace, bool bRequireTerrainEdits,
                   BlockRefs& Out, std::string* OutError)
{
    for (const Binary::Block& Block : Blocks)
    {
        if (!IsKnownBlockType(Block.Type))
        {
            continue;
        }
        if (Block.FormatVersion != CurrentBlockFormatVersion)
        {
            SetReaderError(OutError, "known block has an unsupported format version");
            return false;
        }

        const Binary::Block** Slot = nullptr;
        switch (static_cast<BlockType>(Block.Type))
        {
        case BlockType::DataDictionary:
            Slot = &Out.Dictionary;
            break;
        case BlockType::Metadata:
            Slot = &Out.Metadata;
            break;
        case BlockType::World:
            Slot = &Out.World;
            break;
        case BlockType::Machines:
            Slot = &Out.Machines;
            break;
        case BlockType::Belts:
            Slot = &Out.Belts;
            break;
        case BlockType::Pipes:
            Slot = &Out.Pipes;
            break;
        case BlockType::Chunks:
            Slot = &Out.Chunks;
            break;
        case BlockType::TerrainEdits:
            Slot = &Out.TerrainEdits;
            break;
        case BlockType::Player:
            Slot = &Out.Player;
            break;
        case BlockType::Space:
            Slot = &Out.Space;
            break;
        case BlockType::End:
        default:
            break;
        }
        if (Slot == nullptr)
        {
            continue;
        }
        if (*Slot != nullptr)
        {
            SetReaderError(OutError, "save contains a duplicate block");
            return false;
        }
        *Slot = &Block;
    }

    if (bRequireDictionary && Out.Dictionary == nullptr)
    {
        SetReaderError(OutError, "save is missing its data dictionary");
        return false;
    }
    if (!bRequireDictionary && Out.Dictionary != nullptr)
    {
        SetReaderError(OutError, "v1 save must not contain a data dictionary");
        return false;
    }
    if (Out.Metadata == nullptr || Out.World == nullptr || Out.Machines == nullptr ||
        Out.Belts == nullptr || Out.Chunks == nullptr || Out.Player == nullptr)
    {
        SetReaderError(OutError, "save is missing one or more required blocks");
        return false;
    }
    if (bRequirePipes && Out.Pipes == nullptr)
    {
        SetReaderError(OutError, "save is missing its pipe network block");
        return false;
    }
    if (!bRequirePipes && Out.Pipes != nullptr)
    {
        SetReaderError(OutError, "legacy save must not contain a pipe network block");
        return false;
    }
    if (bRequireSpace && Out.Space == nullptr)
    {
        SetReaderError(OutError, "save is missing its space block");
        return false;
    }
    if (!bRequireSpace && Out.Space != nullptr)
    {
        SetReaderError(OutError, "legacy save must not contain a space block");
        return false;
    }
    if (bRequireTerrainEdits && Out.TerrainEdits == nullptr)
    {
        SetReaderError(OutError, "save is missing its terrain edit block");
        return false;
    }
    if (!bRequireTerrainEdits && Out.TerrainEdits != nullptr)
    {
        SetReaderError(OutError, "legacy save must not contain a terrain edit block");
        return false;
    }
    return true;
}

bool ReadKeyList(Binary::Reader& In, std::vector<std::string>& OutKeys, const char* Kind,
                 std::string* OutError)
{
    std::uint16_t Count = 0;
    if (!In.U16(Count))
    {
        SetReaderError(OutError, std::string("truncated ") + Kind + " dictionary");
        return false;
    }
    if (Count == 0 || Count > MaxDataKeys)
    {
        SetReaderError(OutError, std::string("invalid ") + Kind + " dictionary size");
        return false;
    }
    OutKeys.clear();
    OutKeys.reserve(Count);
    for (std::uint16_t Index = 0; Index < Count; ++Index)
    {
        std::string Key;
        if (!In.String(Key, MaxDataKeyBytes))
        {
            SetReaderError(OutError, std::string("invalid ") + Kind + " dictionary key");
            return false;
        }
        OutKeys.push_back(std::move(Key));
    }
    return true;
}

bool ParseDictionary(std::span<const std::uint8_t> Payload, SaveDataDictionary& OutDictionary,
                     std::string* OutError)
{
    Binary::Reader In(Payload);
    if (!ReadKeyList(In, OutDictionary.ItemKeys, "item", OutError) ||
        !ReadKeyList(In, OutDictionary.MachineKeys, "machine", OutError) ||
        !ReadKeyList(In, OutDictionary.RecipeKeys, "recipe", OutError) ||
        !ReadKeyList(In, OutDictionary.TechKeys, "tech", OutError))
    {
        return false;
    }
    if (!In.AtEnd())
    {
        SetReaderError(OutError, "data dictionary has trailing bytes");
        return false;
    }
    return ValidateSaveDictionary(OutDictionary, OutError);
}

bool ParseMetadata(std::span<const std::uint8_t> Payload, SaveMetadata& OutMetadata,
                   std::string* OutError)
{
    Binary::Reader In(Payload);
    if (!In.String(OutMetadata.BuildName, MaxMetadataStringBytes) ||
        !In.String(OutMetadata.SaveName, MaxMetadataStringBytes) ||
        !In.U64(OutMetadata.CreatedUnixSeconds))
    {
        SetReaderError(OutError, "truncated save metadata block");
        return false;
    }
    if (!In.AtEnd())
    {
        SetReaderError(OutError, "save metadata has trailing bytes");
        return false;
    }
    return true;
}

bool FillTechV2(const std::vector<std::uint8_t>& Bits, std::uint16_t BitCount,
                std::uint16_t CurrentTechSaved, const SaveReadIdMap& Map, Sim::TechState& OutTech,
                std::string* OutError)
{
    if (BitCount != Map.TechFromSaved.size())
    {
        SetReaderError(OutError, "tech bit count does not match the data dictionary");
        return false;
    }
    OutTech.Researched.fill(false);
    for (std::uint16_t Index = 0; Index < BitCount; ++Index)
    {
        if ((Bits[Index / 8u] & static_cast<std::uint8_t>(1u << (Index % 8u))) == 0u)
        {
            continue;
        }
        std::uint16_t CurrentId = Data::InvalidId;
        if (!MapReadId(Index, Map.TechFromSaved, CurrentId, "tech", OutError))
        {
            return false;
        }
        if (CurrentId >= OutTech.Researched.size())
        {
            SetReaderError(OutError, "save sets a researched tech outside the current table");
            return false;
        }
        OutTech.Researched[CurrentId] = true;
    }
    if (!MapReadId(CurrentTechSaved, Map.TechFromSaved, OutTech.CurrentTech, "tech", OutError))
    {
        return false;
    }
    return true;
}

bool FillTechV1(const std::vector<std::uint8_t>& Bits, std::uint16_t BitCount,
                std::uint16_t CurrentTechSaved, Sim::TechState& OutTech, std::string* OutError)
{
    if (BitCount != Data::Techs.size())
    {
        SetReaderError(OutError, "v1 save tech count does not match the current data schema");
        return false;
    }
    OutTech.Researched.fill(false);
    for (std::uint16_t Index = 0; Index < BitCount; ++Index)
    {
        if ((Bits[Index / 8u] & static_cast<std::uint8_t>(1u << (Index % 8u))) != 0u)
        {
            OutTech.Researched[Index] = true;
        }
    }
    if (CurrentTechSaved != Data::InvalidId && CurrentTechSaved >= Data::Techs.size())
    {
        SetReaderError(OutError, "v1 save has an invalid current tech");
        return false;
    }
    OutTech.CurrentTech = CurrentTechSaved;
    return true;
}

bool ParseWorldV2(std::span<const std::uint8_t> Payload, bool bHasPipeTransfers,
                  const SaveReadIdMap& Map, Sim::WorldSnapshot& OutWorld, std::string* OutError)
{
    Binary::Reader In(Payload);
    std::uint64_t Tick = 0;
    std::uint32_t Seed = 0;
    std::uint64_t RngState = 0;
    std::uint32_t TechPoints = 0;
    std::uint16_t CurrentTech = Data::InvalidId;
    std::uint16_t BitCount = 0;
    if (!In.U64(Tick) || !In.U32(Seed) || !In.U64(RngState) || !In.U32(TechPoints) ||
        !In.U16(CurrentTech) || !In.U16(BitCount))
    {
        SetReaderError(OutError, "truncated world block");
        return false;
    }
    if (BitCount == 0 || BitCount > MaxDataKeys)
    {
        SetReaderError(OutError, "invalid tech bit count in world block");
        return false;
    }
    std::vector<std::uint8_t> Bits((BitCount + 7u) / 8u, 0);
    if (!In.Bytes(Bits.size(), Bits))
    {
        SetReaderError(OutError, "truncated tech bits in world block");
        return false;
    }

    Sim::WorldSnapshot World;
    World.SimApiVersion = Sim::SimApiVersion;
    World.Tick = Tick;
    World.Seed = Seed;
    World.RngState = RngState;
    World.Tech.Points = TechPoints;
    if (!FillTechV2(Bits, BitCount, CurrentTech, Map, World.Tech, OutError))
    {
        return false;
    }

    World.Stats.Tick = Tick;
    if (!In.U64(World.Stats.ItemsProduced) || !In.U64(World.Stats.ItemsConsumed) ||
        !In.U64(World.Stats.BeltTransfers))
    {
        SetReaderError(OutError, "truncated world statistics");
        return false;
    }
    if (bHasPipeTransfers && !In.U64(World.Stats.PipeTransfers))
    {
        SetReaderError(OutError, "truncated v3 pipe statistics");
        return false;
    }
    if (!In.U64(World.Stats.CommandsApplied) || !In.U64(World.Stats.CommandsRejected) ||
        !In.U64(World.Checksum))
    {
        SetReaderError(OutError, "truncated world statistics");
        return false;
    }
    if (!In.AtEnd())
    {
        SetReaderError(OutError, "world block has trailing bytes");
        return false;
    }
    OutWorld = std::move(World);
    return true;
}

bool ParseWorldV1(std::span<const std::uint8_t> Payload, Sim::WorldSnapshot& OutWorld,
                  std::string* OutError)
{
    Binary::Reader In(Payload);
    std::uint64_t Tick = 0;
    std::uint32_t Seed = 0;
    std::uint64_t RngState = 0;
    std::uint32_t TechPoints = 0;
    std::uint16_t CurrentTech = Data::InvalidId;
    std::uint16_t BitCount = 0;
    if (!In.U64(Tick) || !In.U32(Seed) || !In.U64(RngState) || !In.U32(TechPoints) ||
        !In.U16(CurrentTech) || !In.U16(BitCount))
    {
        SetReaderError(OutError, "truncated v1 world block");
        return false;
    }
    if (BitCount == 0 || BitCount > MaxDataKeys)
    {
        SetReaderError(OutError, "invalid v1 tech bit count");
        return false;
    }
    std::vector<std::uint8_t> Bits((BitCount + 7u) / 8u, 0);
    if (!In.Bytes(Bits.size(), Bits))
    {
        SetReaderError(OutError, "truncated v1 tech bits");
        return false;
    }

    Sim::WorldSnapshot World;
    World.SimApiVersion = 0; // 迁移函数?SimApiVersion
    World.Tick = Tick;
    World.Seed = Seed;
    World.RngState = RngState;
    World.Tech.Points = TechPoints;
    if (!FillTechV1(Bits, BitCount, CurrentTech, World.Tech, OutError))
    {
        return false;
    }

    World.Stats.Tick = Tick;
    if (!In.U64(World.Stats.ItemsProduced) || !In.U64(World.Stats.ItemsConsumed) ||
        !In.U64(World.Stats.BeltTransfers) || !In.U64(World.Checksum))
    {
        SetReaderError(OutError, "truncated v1 world statistics");
        return false;
    }
    if (!In.AtEnd())
    {
        SetReaderError(OutError, "v1 world block has trailing bytes");
        return false;
    }
    OutWorld = std::move(World);
    return true;
}

bool ParseMachines(std::span<const std::uint8_t> Payload, bool bV1, const SaveReadIdMap& Map,
                   std::vector<Sim::Machine>& OutMachines, std::string* OutError)
{
    Binary::Reader In(Payload);
    std::uint32_t SlotCount = 0;
    std::uint32_t Count = 0;
    if (bV1)
    {
        if (!In.U32(Count) || Count > MaxMachineRecords)
        {
            SetReaderError(OutError, "invalid v1 machine record count");
            return false;
        }
    }
    else
    {
        if (!In.U32(SlotCount) || SlotCount > MaxEntitySlots)
        {
            SetReaderError(OutError, "invalid machine slot count");
            return false;
        }
        if (!In.U32(Count) || Count > MaxMachineRecords)
        {
            SetReaderError(OutError, "invalid machine record count");
            return false;
        }
    }

    auto ResolveDef = [&](std::uint16_t Saved, std::uint16_t& Current) -> bool
    {
        if (bV1)
        {
            if (Saved == Data::InvalidId || Saved >= Data::Machines.size() ||
                Sim::LookupMachine(Saved) == nullptr)
            {
                SetReaderError(OutError, "v1 machine has an invalid definition id");
                return false;
            }
            Current = Saved;
            return true;
        }
        if (Saved == Data::InvalidId || !MapReadId(Saved, Map.MachineFromSaved, Current, "machine", OutError) ||
            Sim::LookupMachine(Current) == nullptr)
        {
            SetReaderError(OutError, "machine has an invalid definition id");
            return false;
        }
        return true;
    };

    auto ResolveRecipe = [&](std::uint16_t Saved, std::uint16_t& Current) -> bool
    {
        if (bV1)
        {
            if (Saved != Data::InvalidId && Saved >= Data::Recipes.size())
            {
                SetReaderError(OutError, "v1 machine has an invalid recipe id");
                return false;
            }
            Current = Saved;
            return true;
        }
        return MapReadId(Saved, Map.RecipeFromSaved, Current, "recipe", OutError);
    };

    auto ResolveItem = [&](std::uint16_t Saved, std::uint16_t& Current) -> bool
    {
        if (bV1)
        {
            if (Saved != Data::InvalidId && Saved >= Data::Items.size())
            {
                SetReaderError(OutError, "v1 machine references an invalid item id");
                return false;
            }
            Current = Saved;
            return true;
        }
        return MapReadId(Saved, Map.ItemFromSaved, Current, "item", OutError);
    };

    std::vector<Sim::Machine> Parsed;
    Parsed.reserve(Count);
    for (std::uint32_t Record = 0; Record < Count; ++Record)
    {
        std::uint32_t Slot = 0;
        std::uint16_t DefSaved = Data::InvalidId;
        std::uint16_t RecipeSaved = Data::InvalidId;
        std::int32_t X = 0;
        std::int32_t Y = 0;
        std::uint8_t Rotation = 0;
        std::uint8_t Status = 0;
        std::uint8_t SupplyPercent = 0;
        std::uint8_t InputCount = 0;
        std::uint8_t OutputCount = 0;
        std::uint8_t StorageCount = 0;
        std::uint8_t SwingPhase = 0;
        std::uint8_t SwingProgress = 0;
        std::uint8_t FuelActive = 0;
        std::uint8_t Reserved = 0;
        std::uint16_t OutputItemSaved = Data::InvalidId;
        std::uint16_t HeldItemSaved = Data::InvalidId;
        std::uint16_t HeldCount = 0;
        std::int32_t Progress = 0;
        std::int32_t Duration = 0;
        std::int32_t FuelTicks = 0;

        if (!In.U32(Slot) || !In.U16(DefSaved) || !In.U16(RecipeSaved) || !In.I32(X) ||
            !In.I32(Y) || !In.U8(Rotation) || !In.U8(Status) || !In.U8(SupplyPercent) ||
            !In.U8(InputCount) || !In.U8(OutputCount) || !In.U8(StorageCount) ||
            !In.U8(SwingPhase))
        {
            SetReaderError(OutError, "truncated machine record");
            return false;
        }
        if (!bV1)
        {
            if (!In.U8(SwingProgress) || !In.U8(FuelActive) || !In.U8(Reserved))
            {
                SetReaderError(OutError, "truncated machine record");
                return false;
            }
        }
        if (!In.U16(OutputItemSaved) || !In.U16(HeldItemSaved) || !In.U16(HeldCount) ||
            !In.I32(Progress) || !In.I32(Duration) || !In.I32(FuelTicks))
        {
            SetReaderError(OutError, "truncated machine record");
            return false;
        }

        if (Slot >= MaxEntitySlots || (!Parsed.empty() && Slot <= Parsed.back().Id))
        {
            SetReaderError(OutError, "machine slots are not in ascending order or exceed the limit");
            return false;
        }
        if (Rotation >= 4 || SupplyPercent > 100 || InputCount > Sim::MaxBufferTypes ||
            OutputCount > Sim::MaxBufferTypes || StorageCount > Sim::MaxChestSlots ||
            SwingPhase > 2 || Status > static_cast<std::uint8_t>(Sim::MachineStatus::Disabled) ||
            Progress < 0 || Duration < 0 || FuelTicks < 0 || FuelActive > 1 ||
            (!bV1 && Reserved != 0))
        {
            SetReaderError(OutError, "machine record has an out-of-range field");
            return false;
        }

        std::uint16_t DefId = Data::InvalidId;
        std::uint16_t RecipeId = Data::InvalidId;
        std::uint16_t OutputItemId = Data::InvalidId;
        std::uint16_t HeldItem = Data::InvalidId;
        if (!ResolveDef(DefSaved, DefId) || !ResolveRecipe(RecipeSaved, RecipeId) ||
            !ResolveItem(OutputItemSaved, OutputItemId) ||
            !ResolveItem(HeldItemSaved, HeldItem))
        {
            return false;
        }
        if (OutputItemId != Data::InvalidId && Sim::LookupItem(OutputItemId) == nullptr)
        {
            SetReaderError(OutError, "machine has an unknown output item");
            return false;
        }
        if (HeldItem == Data::InvalidId && HeldCount != 0)
        {
            SetReaderError(OutError, "machine holds a count without an item");
            return false;
        }
        if (HeldItem != Data::InvalidId && (HeldCount == 0 || Sim::LookupItem(HeldItem) == nullptr))
        {
            SetReaderError(OutError, "machine holds an invalid item");
            return false;
        }

        Sim::Machine Entity;
        Entity.Id = Slot;
        Entity.bAlive = true;
        Entity.Configure(DefId, Rotation);
        Entity.X = X;
        Entity.Y = Y;
        Entity.RecipeId = RecipeId;
        Entity.Status = static_cast<Sim::MachineStatus>(Status);
        Entity.SupplyPercent = SupplyPercent;
        Entity.Progress = Progress;
        Entity.Duration = Duration;
        Entity.OutputItemId = OutputItemId;
        Entity.SwingPhase = SwingPhase;
        Entity.SwingProgress = SwingProgress;
        Entity.bFuelActive = FuelActive != 0;
        Entity.HeldItem = HeldItem;
        Entity.HeldCount = HeldCount;
        Entity.FuelTicks = FuelTicks;

        auto ReadStacks = [&](std::uint8_t StackCount, auto& Array, const char* What) -> bool
        {
            for (std::uint8_t Index = 0; Index < StackCount; ++Index)
            {
                std::uint16_t ItemSaved = Data::InvalidId;
                std::uint16_t StackCountValue = 0;
                if (!In.U16(ItemSaved) || !In.U16(StackCountValue))
                {
                    SetReaderError(OutError, std::string("truncated ") + What);
                    return false;
                }
                std::uint16_t ItemId = Data::InvalidId;
                if (!ResolveItem(ItemSaved, ItemId))
                {
                    return false;
                }
                if (ItemId == Data::InvalidId || StackCountValue == 0 ||
                    StackCountValue > MaxBufferCount || Sim::LookupItem(ItemId) == nullptr)
                {
                    SetReaderError(OutError, std::string(What) + " has an invalid stack");
                    return false;
                }
                Array[Index].ItemId = ItemId;
                Array[Index].Count = StackCountValue;
            }
            return true;
        };

        Entity.InputCount = InputCount;
        Entity.OutputCount = OutputCount;
        Entity.StorageCount = StorageCount;
        if (!ReadStacks(InputCount, Entity.Input, "machine input") ||
            !ReadStacks(OutputCount, Entity.Output, "machine output") ||
            !ReadStacks(StorageCount, Entity.Storage, "machine storage"))
        {
            return false;
        }
        Parsed.push_back(Entity);
    }

    if (!In.AtEnd())
    {
        SetReaderError(OutError, "machine block has trailing bytes");
        return false;
    }

    if (!bV1)
    {
        const std::uint32_t NeededSlots = Parsed.empty() ? 0u : Parsed.back().Id + 1u;
        if (SlotCount < NeededSlots)
        {
            SetReaderError(OutError, "machine slot count is smaller than its highest record");
            return false;
        }
    }
    else
    {
        SlotCount = Parsed.empty() ? 0u : Parsed.back().Id + 1u;
    }

    std::vector<Sim::Machine> Machines(SlotCount);
    for (std::uint32_t Slot = 0; Slot < SlotCount; ++Slot)
    {
        Machines[Slot].Id = Slot;
    }
    for (const Sim::Machine& Entity : Parsed)
    {
        Machines[Entity.Id] = Entity;
    }
    OutMachines = std::move(Machines);
    return true;
}

const Data::MachineDef* FindBeltDefForTier(std::uint8_t Tier) noexcept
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

bool ParseBelts(std::span<const std::uint8_t> Payload, bool bV1, const SaveReadIdMap& Map,
                std::vector<Sim::Belt>& OutBelts, std::string* OutError)
{
    Binary::Reader In(Payload);
    std::uint32_t SlotCount = 0;
    std::uint32_t Count = 0;
    if (bV1)
    {
        if (!In.U32(Count) || Count > MaxBeltRecords)
        {
            SetReaderError(OutError, "invalid v1 belt record count");
            return false;
        }
    }
    else
    {
        if (!In.U32(SlotCount) || SlotCount > MaxEntitySlots)
        {
            SetReaderError(OutError, "invalid belt slot count");
            return false;
        }
        if (!In.U32(Count) || Count > MaxBeltRecords)
        {
            SetReaderError(OutError, "invalid belt record count");
            return false;
        }
    }

    auto ResolveItem = [&](std::uint16_t Saved, std::uint16_t& Current) -> bool
    {
        if (bV1)
        {
            if (Saved == Data::InvalidId || Saved >= Data::Items.size())
            {
                SetReaderError(OutError, "v1 belt references an invalid item id");
                return false;
            }
            Current = Saved;
            return true;
        }
        return MapReadId(Saved, Map.ItemFromSaved, Current, "item", OutError);
    };

    std::vector<Sim::Belt> Parsed;
    Parsed.reserve(Count);
    for (std::uint32_t Record = 0; Record < Count; ++Record)
    {
        std::uint32_t Slot = 0;
        std::int32_t X = 0;
        std::int32_t Y = 0;
        std::uint8_t Direction = 0;
        std::uint8_t Tier = 0;
        std::uint8_t ItemCount = 0;
        std::uint8_t Reserved = 0;
        if (!In.U32(Slot) || !In.I32(X) || !In.I32(Y) || !In.U8(Direction) || !In.U8(Tier) ||
            !In.U8(ItemCount) || !In.U8(Reserved))
        {
            SetReaderError(OutError, "truncated belt record");
            return false;
        }
        if (Slot >= MaxEntitySlots || (!Parsed.empty() && Slot <= Parsed.back().Id) ||
            Direction >= Sim::BeltDirections || Tier < 1 || Tier > Sim::BeltTiers ||
            ItemCount > Sim::BeltItemsPerTile || Reserved != 0)
        {
            SetReaderError(OutError, "belt record has an out-of-range field");
            return false;
        }

        Sim::Belt Entity;
        Entity.Id = Slot;
        Entity.bAlive = true;
        Entity.X = X;
        Entity.Y = Y;
        Entity.Direction = Direction;
        Entity.Tier = Tier;
        Entity.Count = ItemCount;
        if (const Data::MachineDef* Def = FindBeltDefForTier(Tier))
        {
            Entity.SpeedPerSecond = static_cast<std::uint16_t>(Def->BeltSpeedPerSecond);
            Entity.ProgressPerTick = Sim::BeltProgressPerTickForSpeed(Entity.SpeedPerSecond);
        }

        for (std::uint8_t Index = 0; Index < ItemCount; ++Index)
        {
            std::uint16_t ItemSaved = Data::InvalidId;
            std::uint16_t Progress = 0;
            if (!In.U16(ItemSaved) || !In.U16(Progress))
            {
                SetReaderError(OutError, "truncated belt item");
                return false;
            }
            std::uint16_t ItemId = Data::InvalidId;
            if (!ResolveItem(ItemSaved, ItemId) || Sim::LookupItem(ItemId) == nullptr ||
                Progress > Sim::BeltProgressPerTile)
            {
                SetReaderError(OutError, "belt item is invalid");
                return false;
            }
            if (Index > 0 && static_cast<std::int32_t>(Progress) -
                                     static_cast<std::int32_t>(Entity.Items[Index - 1].Progress) <
                                 static_cast<std::int32_t>(Sim::BeltItemSpacing))
            {
                SetReaderError(OutError, "belt item spacing is invalid");
                return false;
            }
            Entity.Items[Index].ItemId = ItemId;
            Entity.Items[Index].Progress = Progress;
        }
        Parsed.push_back(Entity);
    }

    if (!In.AtEnd())
    {
        SetReaderError(OutError, "belt block has trailing bytes");
        return false;
    }

    if (!bV1)
    {
        const std::uint32_t NeededSlots = Parsed.empty() ? 0u : Parsed.back().Id + 1u;
        if (SlotCount < NeededSlots)
        {
            SetReaderError(OutError, "belt slot count is smaller than its highest record");
            return false;
        }
    }
    else
    {
        SlotCount = Parsed.empty() ? 0u : Parsed.back().Id + 1u;
    }

    std::vector<Sim::Belt> Belts(SlotCount);
    for (std::uint32_t Slot = 0; Slot < SlotCount; ++Slot)
    {
        Belts[Slot].Id = Slot;
    }
    for (const Sim::Belt& Entity : Parsed)
    {
        Belts[Entity.Id] = Entity;
    }
    OutBelts = std::move(Belts);
    return true;
}

bool ParsePipes(std::span<const std::uint8_t> Payload, const SaveReadIdMap& Map,
                std::vector<Sim::PipeNode>& OutPipes, std::vector<Sim::PipeEdge>& OutEdges,
                std::string* OutError)
{
    Binary::Reader In(Payload);
    std::uint32_t SlotCount = 0;
    std::uint32_t Count = 0;
    if (!In.U32(SlotCount) || SlotCount > MaxEntitySlots)
    {
        SetReaderError(OutError, "invalid pipe slot count");
        return false;
    }
    if (!In.U32(Count) || Count > MaxPipeRecords)
    {
        SetReaderError(OutError, "invalid pipe record count");
        return false;
    }

    std::vector<Sim::PipeNode> Parsed;
    Parsed.reserve(Count);
    for (std::uint32_t Record = 0; Record < Count; ++Record)
    {
        std::uint32_t Slot = 0;
        std::uint16_t SavedDef = Data::InvalidId;
        std::int32_t X = 0;
        std::int32_t Y = 0;
        std::uint8_t Rotation = 0;
        std::uint8_t Tier = 0;
        std::uint8_t Kind = 0;
        std::uint8_t Reserved = 0;
        std::uint16_t ItemCount = 0;
        std::uint16_t SavedItem = Data::InvalidId;
        std::uint16_t Flow = 0;
        std::uint16_t Reserved2 = 0;
        if (!In.U32(Slot) || !In.U16(SavedDef) || !In.I32(X) || !In.I32(Y) || !In.U8(Rotation) ||
            !In.U8(Tier) || !In.U8(Kind) || !In.U8(Reserved) || !In.U16(ItemCount) ||
            !In.U16(SavedItem) || !In.U16(Flow) || !In.U16(Reserved2))
        {
            SetReaderError(OutError, "truncated pipe record");
            return false;
        }
        if (Slot >= MaxEntitySlots || (!Parsed.empty() && Slot <= Parsed.back().Id) ||
            Rotation >= Sim::PipeDirections || Tier < 1 || Tier > Sim::PipeTiers ||
            Kind > static_cast<std::uint8_t>(Sim::PipeNodeKind::Pump) || Reserved != 0 ||
            Reserved2 != 0)
        {
            SetReaderError(OutError, "pipe record has an out-of-range field");
            return false;
        }

        std::uint16_t DefId = Data::InvalidId;
        if (!MapReadId(SavedDef, Map.MachineFromSaved, DefId, "machine", OutError))
        {
            return false;
        }
        const Data::MachineDef* Def = Sim::LookupMachine(DefId);
        if (Def == nullptr || Def->Kind != Data::MachineKind::Pipe)
        {
            SetReaderError(OutError, "pipe record references a non-pipe def");
            return false;
        }
        const std::uint16_t Capacity =
            Def->bPipePump ? Sim::PipePumpCapacity : Sim::PipeJointCapacity;
        if (ItemCount > Capacity)
        {
            SetReaderError(OutError, "pipe record buffer is out of range");
            return false;
        }
        std::uint16_t ItemId = Data::InvalidId;
        if (!MapReadId(SavedItem, Map.ItemFromSaved, ItemId, "item", OutError))
        {
            return false;
        }
        if (ItemCount > 0 &&
            (ItemId == Data::InvalidId || Sim::LookupItem(ItemId) == nullptr))
        {
            SetReaderError(OutError, "pipe record has an invalid buffered item");
            return false;
        }
        if (ItemCount == 0 && ItemId != Data::InvalidId)
        {
            SetReaderError(OutError, "pipe record has an item id but no items");
            return false;
        }

        Sim::PipeNode Entity;
        Entity.Id = Slot;
        Entity.bAlive = true;
        Entity.DefId = DefId;
        Entity.X = X;
        Entity.Y = Y;
        Entity.Rotation = Rotation;
        Entity.Tier = Tier;
        Entity.FlowPerSecond = Flow; // 仅供参考；ApplySnapshot 会按当前数据表重算
        Entity.Capacity = Capacity;
        Entity.Kind = static_cast<Sim::PipeNodeKind>(Kind);
        Entity.Count = ItemCount;
        Entity.ItemId = ItemId;
        Parsed.push_back(Entity);
    }

    // 边：读档时保存下来，交给 ApplySnapshot 与重算结果比对（校验拓扑）。
    std::uint32_t EdgeCount = 0;
    if (!In.U32(EdgeCount) || EdgeCount > MaxPipeRecords)
    {
        SetReaderError(OutError, "invalid pipe edge count");
        return false;
    }
    std::vector<Sim::PipeEdge> Edges;
    Edges.reserve(EdgeCount);
    for (std::uint32_t Record = 0; Record < EdgeCount; ++Record)
    {
        std::uint32_t From = 0;
        std::uint32_t To = 0;
        std::uint16_t Flow = 0;
        std::uint16_t Reserved = 0;
        if (!In.U32(From) || !In.U32(To) || !In.U16(Flow) || !In.U16(Reserved))
        {
            SetReaderError(OutError, "truncated pipe edge record");
            return false;
        }
        if (From >= SlotCount || To >= SlotCount || From == To || Reserved != 0)
        {
            SetReaderError(OutError, "pipe edge record has an out-of-range field");
            return false;
        }
        Sim::PipeEdge Edge;
        Edge.From = From;
        Edge.To = To;
        Edge.FlowPerSecond = Flow;
        Edges.push_back(Edge);
    }
    if (!In.AtEnd())
    {
        SetReaderError(OutError, "pipe block has trailing bytes");
        return false;
    }

    const std::uint32_t NeededSlots = Parsed.empty() ? 0u : Parsed.back().Id + 1u;
    if (SlotCount < NeededSlots)
    {
        SetReaderError(OutError, "pipe slot count is smaller than its highest record");
        return false;
    }

    std::vector<Sim::PipeNode> Pipes(SlotCount);
    for (std::uint32_t Slot = 0; Slot < SlotCount; ++Slot)
    {
        Pipes[Slot].Id = Slot;
    }
    for (const Sim::PipeNode& Entity : Parsed)
    {
        Pipes[Entity.Id] = Entity;
    }
    OutPipes = std::move(Pipes);
    OutEdges = std::move(Edges);
    return true;
}

bool ParseSpace(std::span<const std::uint8_t> Payload, const SaveReadIdMap& Map,
                SpaceSave& OutSpace, std::string* OutError)
{
    Binary::Reader In(Payload);
    SpaceSave Space;
    if (!In.U32(Space.ApiVersion) || Space.ApiVersion > 1000u)
    {
        SetReaderError(OutError, "invalid space api version");
        return false;
    }
    if (!In.U64(Space.Tick) || !In.U64(Space.Checksum) ||
        !In.U64(Space.Stats.CommandsApplied) || !In.U64(Space.Stats.CommandsRejected) ||
        !In.U64(Space.Stats.NodesAdded) || !In.U64(Space.Stats.LinksAdded) ||
        !In.U64(Space.Stats.Launches) || !In.U64(Space.Stats.DronesSent) ||
        !In.U64(Space.Stats.ItemsDelivered) ||
        !In.U64(Space.Stats.ItemsConsumedByMegastructure) ||
        !In.U64(Space.Stats.SolarPowerGenerated))
    {
        SetReaderError(OutError, "truncated space header");
        return false;
    }

    auto ResolveItem = [&In, &Map, OutError](std::uint16_t Saved, std::uint16_t& OutCurrent,
                                             const char* What) -> bool
    {
        if (!MapReadId(Saved, Map.ItemFromSaved, OutCurrent, "item", OutError))
        {
            return false;
        }
        if (OutCurrent != Data::InvalidId && Sim::LookupItem(OutCurrent) == nullptr)
        {
            SetReaderError(OutError, std::string(What) + " references an unknown item");
            return false;
        }
        return true;
    };

    std::uint32_t NodeCount = 0;
    if (!In.U32(NodeCount) || NodeCount > MaxSpaceNodeRecords)
    {
        SetReaderError(OutError, "invalid space node count");
        return false;
    }
    Space.Nodes.reserve(NodeCount);
    for (std::uint32_t Record = 0; Record < NodeCount; ++Record)
    {
        SpaceNodeSave Node;
        std::uint8_t Completed = 0;
        std::uint16_t SavedFeedItem = Data::InvalidId;
        if (!In.U16(Node.Id) || !In.U8(Node.Kind) || !In.I32(Node.X) || !In.I32(Node.Y) ||
            !In.U16(Node.Orbit) || !In.U16(Node.SolarPanels) || !In.I32(Node.PowerStored) ||
            !In.I32(Node.PowerCapacity) || !In.U8(Node.StorageCount) || !In.I32(Node.Progress) ||
            !In.I32(Node.ProgressTarget) || !In.U16(SavedFeedItem) || !In.U8(Completed))
        {
            SetReaderError(OutError, "truncated space node record");
            return false;
        }
        if (Node.Id != static_cast<std::uint16_t>(Record) || Node.Kind >= 7 ||
            Node.X < -1000000 || Node.X > 1000000 || Node.Y < -1000000 || Node.Y > 1000000 ||
            Node.Orbit > 3 || Node.SolarPanels > 64 || Node.PowerCapacity < 0 ||
            Node.PowerCapacity > 1000000 || Node.PowerStored < 0 ||
            Node.PowerStored > Node.PowerCapacity || Node.StorageCount > MaxSpaceStorageTypes ||
            Node.Progress < 0 || Node.ProgressTarget < 0 || Node.ProgressTarget > 1000000 ||
            (Node.ProgressTarget > 0 && Node.Progress > Node.ProgressTarget) || Completed > 1)
        {
            SetReaderError(OutError, "space node record has an out-of-range field");
            return false;
        }
        Node.bCompleted = Completed != 0;
        if (Node.bCompleted &&
            (Node.ProgressTarget <= 0 || Node.Progress < Node.ProgressTarget))
        {
            SetReaderError(OutError, "space node is completed without reaching its target");
            return false;
        }
        if (!ResolveItem(SavedFeedItem, Node.FeedItem, "space node feed item"))
        {
            return false;
        }
        for (std::uint8_t StackIndex = 0; StackIndex < Node.StorageCount; ++StackIndex)
        {
            std::uint16_t SavedItem = Data::InvalidId;
            std::uint16_t Count = 0;
            if (!In.U16(SavedItem) || !In.U16(Count))
            {
                SetReaderError(OutError, "truncated space node storage");
                return false;
            }
            std::uint16_t ItemId = Data::InvalidId;
            if (!ResolveItem(SavedItem, ItemId, "space node storage"))
            {
                return false;
            }
            if (ItemId == Data::InvalidId || Count == 0 || Count > MaxSpaceStoragePerType)
            {
                SetReaderError(OutError, "space node storage stack is invalid");
                return false;
            }
            for (std::uint8_t Other = 0; Other < StackIndex; ++Other)
            {
                if (Node.Storage[Other].ItemId == ItemId)
                {
                    SetReaderError(OutError, "space node has a duplicate storage item");
                    return false;
                }
            }
            Node.Storage[StackIndex].ItemId = ItemId;
            Node.Storage[StackIndex].Count = Count;
        }
        Space.Nodes.push_back(Node);
    }

    std::uint32_t LinkCount = 0;
    if (!In.U32(LinkCount) || LinkCount > MaxSpaceLinkRecords)
    {
        SetReaderError(OutError, "invalid space link count");
        return false;
    }
    Space.Links.reserve(LinkCount);
    for (std::uint32_t Record = 0; Record < LinkCount; ++Record)
    {
        SpaceLinkSave Link;
        std::uint8_t InFlight = 0;
        std::uint16_t SavedCargo = Data::InvalidId;
        if (!In.U16(Link.Id) || !In.U16(Link.From) || !In.U16(Link.To) ||
            !In.U16(Link.Capacity) || !In.U16(Link.TravelTicks) || !In.U16(Link.Progress) ||
            !In.U16(SavedCargo) || !In.U16(Link.CargoCount) || !In.U8(InFlight))
        {
            SetReaderError(OutError, "truncated space link record");
            return false;
        }
        if (Link.Id != static_cast<std::uint16_t>(Record) ||
            static_cast<std::size_t>(Link.From) >= Space.Nodes.size() ||
            static_cast<std::size_t>(Link.To) >= Space.Nodes.size() || Link.From == Link.To ||
            Link.Capacity == 0 || Link.Capacity > MaxSpaceStoragePerType ||
            Link.TravelTicks == 0 || Link.TravelTicks > 10000 ||
            Link.Progress > Link.TravelTicks || InFlight > 1)
        {
            SetReaderError(OutError, "space link record has an out-of-range field");
            return false;
        }
        Link.bInFlight = InFlight != 0;
        if (!ResolveItem(SavedCargo, Link.CargoItem, "space link cargo"))
        {
            return false;
        }
        if (Link.bInFlight)
        {
            if (Link.CargoItem == Data::InvalidId || Link.CargoCount == 0 ||
                Link.CargoCount > Link.Capacity)
            {
                SetReaderError(OutError, "space link cargo is invalid");
                return false;
            }
        }
        else if (Link.CargoItem != Data::InvalidId || Link.CargoCount != 0 ||
                 Link.Progress != 0)
        {
            SetReaderError(OutError, "idle space link still has flight state");
            return false;
        }
        for (const SpaceLinkSave& Other : Space.Links)
        {
            if (Other.From == Link.From && Other.To == Link.To)
            {
                SetReaderError(OutError, "space block has a duplicate link");
                return false;
            }
        }
        Space.Links.push_back(Link);
    }

    if (!In.AtEnd())
    {
        SetReaderError(OutError, "space block has trailing bytes");
        return false;
    }
    // ApiVersion 0 只允许出现在「空太空层」（S23 迁移占位 / 未初始化）。
    if (Space.ApiVersion == 0 &&
        (!Space.Nodes.empty() || !Space.Links.empty() || Space.Tick != 0))
    {
        SetReaderError(OutError, "space block has content but no api version");
        return false;
    }
    OutSpace = std::move(Space);
    return true;
}

bool ParseChunksV2(std::span<const std::uint8_t> Payload, std::vector<ChunkSave>& OutChunks,
                   std::string* OutError)
{
    Binary::Reader In(Payload);
    std::uint32_t Count = 0;
    if (!In.U32(Count) || Count > MaxChunkRecords)
    {
        SetReaderError(OutError, "invalid chunk record count");
        return false;
    }
    std::set<std::pair<std::int32_t, std::int32_t>> Seen;
    std::vector<ChunkSave> Chunks;
    Chunks.reserve(Count);
    for (std::uint32_t Record = 0; Record < Count; ++Record)
    {
        std::int32_t X = 0;
        std::int32_t Y = 0;
        std::uint16_t EditCount = 0;
        std::uint32_t RleSize = 0;
        if (!In.I32(X) || !In.I32(Y) || !In.U16(EditCount) || !In.U32(RleSize))
        {
            SetReaderError(OutError, "truncated chunk record");
            return false;
        }
        if (X < -MaxChunkCoordinate || X > MaxChunkCoordinate || Y < -MaxChunkCoordinate ||
            Y > MaxChunkCoordinate)
        {
            SetReaderError(OutError, "chunk coordinate is out of range");
            return false;
        }
        if (RleSize > WorldGen::MaxTileRleBytes || !Seen.emplace(X, Y).second)
        {
            SetReaderError(OutError, "invalid or duplicate chunk record");
            return false;
        }
        std::vector<std::uint8_t> Rle;
        if (!In.Bytes(RleSize, Rle))
        {
            SetReaderError(OutError, "truncated chunk RLE");
            return false;
        }
        ChunkSave Chunk;
        Chunk.Coord = WorldGen::ChunkCoord{X, Y};
        std::string RleError;
        if (!WorldGen::TileDiff::DecodeRle(Rle, Chunk.Terrain, &RleError))
        {
            SetReaderError(OutError, "chunk RLE decode failed: " + RleError);
            return false;
        }
        if (Chunk.Terrain.ModifiedCount() != EditCount)
        {
            SetReaderError(OutError, "chunk edit count does not match its RLE");
            return false;
        }
        Chunks.push_back(std::move(Chunk));
    }
    if (!In.AtEnd())
    {
        SetReaderError(OutError, "chunk block has trailing bytes");
        return false;
    }
    OutChunks = std::move(Chunks);
    return true;
}

bool ParseChunksV1(std::span<const std::uint8_t> Payload, std::vector<ChunkSave>& OutChunks,
                   std::string* OutError)
{
    Binary::Reader In(Payload);
    std::uint32_t Count = 0;
    if (!In.U32(Count) || Count > MaxChunkRecords)
    {
        SetReaderError(OutError, "invalid v1 chunk record count");
        return false;
    }
    std::set<std::pair<std::int32_t, std::int32_t>> Seen;
    std::vector<ChunkSave> Chunks;
    Chunks.reserve(Count);
    std::array<WorldGen::TileValue, static_cast<std::size_t>(WorldGen::TilesPerChunk)> Tiles{};
    std::vector<std::uint8_t> TileBytes;
    for (std::uint32_t Record = 0; Record < Count; ++Record)
    {
        std::int32_t X = 0;
        std::int32_t Y = 0;
        std::uint32_t TileByteCount = 0;
        if (!In.I32(X) || !In.I32(Y) || !In.U32(TileByteCount))
        {
            SetReaderError(OutError, "truncated v1 chunk record");
            return false;
        }
        if (X < -MaxChunkCoordinate || X > MaxChunkCoordinate || Y < -MaxChunkCoordinate ||
            Y > MaxChunkCoordinate || !Seen.emplace(X, Y).second)
        {
            SetReaderError(OutError, "invalid or duplicate v1 chunk record");
            return false;
        }
        if (TileByteCount != Tiles.size())
        {
            SetReaderError(OutError, "v1 chunk must contain exactly one 64x64 tile array");
            return false;
        }
        if (!In.Bytes(TileByteCount, TileBytes))
        {
            SetReaderError(OutError, "truncated v1 chunk tiles");
            return false;
        }
        std::copy(TileBytes.begin(), TileBytes.end(), Tiles.begin());
        ChunkSave Chunk;
        Chunk.Coord = WorldGen::ChunkCoord{X, Y};
        Chunk.Terrain = WorldGen::TileDiff::FromTiles(Tiles);
        Chunks.push_back(std::move(Chunk));
    }
    if (!In.AtEnd())
    {
        SetReaderError(OutError, "v1 chunk block has trailing bytes");
        return false;
    }
    OutChunks = std::move(Chunks);
    return true;
}

bool ParsePlayerV2(std::span<const std::uint8_t> Payload, const SaveReadIdMap& Map,
                   PlayerSave& OutPlayer, std::string* OutError)
{
    Binary::Reader In(Payload);
    PlayerSave Player;
    std::uint8_t Reserved0 = 0;
    std::uint8_t Reserved1 = 0;
    std::uint8_t Reserved2 = 0;
    if (!In.I32(Player.TileX) || !In.I32(Player.TileY) || !In.U16(Player.SubTileXMilli) ||
        !In.U16(Player.SubTileYMilli) || !In.U16(Player.YawDegrees) || !In.U8(Player.Health) ||
        !In.U8(Player.Power) || !In.U32(Player.Flags) || !In.U8(Player.SlotCount) ||
        !In.U8(Reserved0) || !In.U8(Reserved1) || !In.U8(Reserved2))
    {
        SetReaderError(OutError, "truncated player block");
        return false;
    }
    if (Reserved0 != 0 || Reserved1 != 0 || Reserved2 != 0)
    {
        SetReaderError(OutError, "player block reserved bytes must be zero");
        return false;
    }
    if (Player.SubTileXMilli > 999 || Player.SubTileYMilli > 999 || Player.YawDegrees >= 360 ||
        Player.Health > MaxPlayerHealth || Player.Power > MaxPlayerPower ||
        Player.SlotCount > MaxPlayerSlots)
    {
        SetReaderError(OutError, "player block has an out-of-range field");
        return false;
    }

    for (std::size_t Index = 0; Index < MaxPlayerSlots; ++Index)
    {
        std::uint16_t ItemSaved = Data::InvalidId;
        std::uint16_t Count = 0;
        if (!In.U16(ItemSaved) || !In.U16(Count))
        {
            SetReaderError(OutError, "truncated player inventory");
            return false;
        }
        std::uint16_t ItemId = Data::InvalidId;
        if (!MapReadId(ItemSaved, Map.ItemFromSaved, ItemId, "item", OutError))
        {
            return false;
        }
        if (Index < Player.SlotCount)
        {
            if (ItemId == Data::InvalidId || Count == 0 || Count > MaxBufferCount ||
                Sim::LookupItem(ItemId) == nullptr)
            {
                SetReaderError(OutError, "player inventory slot is invalid");
                return false;
            }
        }
        else if (ItemId != Data::InvalidId || Count != 0)
        {
            SetReaderError(OutError, "player inventory has data past SlotCount");
            return false;
        }
        Player.Slots[Index].ItemId = ItemId;
        Player.Slots[Index].Count = Count;
    }
    if (!In.AtEnd())
    {
        SetReaderError(OutError, "player block has trailing bytes");
        return false;
    }
    OutPlayer = std::move(Player);
    return true;
}

bool ParsePlayerV1(std::span<const std::uint8_t> Payload, PlayerSave& OutPlayer,
                   std::string* OutError)
{
    Binary::Reader In(Payload);
    PlayerSave Player;
    std::uint8_t Reserved = 0;
    if (!In.I32(Player.TileX) || !In.I32(Player.TileY) || !In.U8(Player.SlotCount) ||
        !In.U8(Reserved))
    {
        SetReaderError(OutError, "truncated v1 player block");
        return false;
    }
    if (Reserved != 0 || Player.SlotCount > MaxPlayerSlots)
    {
        SetReaderError(OutError, "v1 player block has an out-of-range field");
        return false;
    }
    // v1 没有电量/生命/子格坐标/朝向：迁移时按新档默认值补齐
Player.Health = MaxPlayerHealth;
    Player.Power = MaxPlayerPower;
    Player.SubTileXMilli = 0;
    Player.SubTileYMilli = 0;
    Player.YawDegrees = 0;
    Player.Flags = 0;

    for (std::size_t Index = 0; Index < MaxPlayerSlots; ++Index)
    {
        std::uint16_t ItemId = Data::InvalidId;
        std::uint16_t Count = 0;
        if (!In.U16(ItemId) || !In.U16(Count))
        {
            SetReaderError(OutError, "truncated v1 player inventory");
            return false;
        }
        if (ItemId != Data::InvalidId && ItemId >= Data::Items.size())
        {
            SetReaderError(OutError, "v1 player references an invalid item id");
            return false;
        }
        if (Index < Player.SlotCount)
        {
            if (ItemId == Data::InvalidId || Count == 0 || Count > MaxBufferCount ||
                Sim::LookupItem(ItemId) == nullptr)
            {
                SetReaderError(OutError, "v1 player inventory slot is invalid");
                return false;
            }
        }
        else if (ItemId != Data::InvalidId || Count != 0)
        {
            SetReaderError(OutError, "v1 player inventory has data past SlotCount");
            return false;
        }
        Player.Slots[Index].ItemId = ItemId;
        Player.Slots[Index].Count = Count;
    }
    if (!In.AtEnd())
    {
        SetReaderError(OutError, "v1 player block has trailing bytes");
        return false;
    }
    OutPlayer = std::move(Player);
    return true;
}

bool ParseTerrainEditsV2(std::span<const std::uint8_t> Payload, TerrainEditsSave& OutEdits,
                         std::string* OutError)
{
    Binary::Reader In(Payload);
    std::uint32_t ChunkCount = 0;
    if (!In.U32(ChunkCount) || ChunkCount > MaxTerrainEditChunkRecords)
    {
        SetReaderError(OutError, "invalid terrain edit chunk count");
        return false;
    }

    TerrainEditsSave Edits;
    Edits.Chunks.reserve(ChunkCount);
    WorldGen::ChunkCoord Previous{};
    bool bHasPrevious = false;
    for (std::uint32_t Record = 0; Record < ChunkCount; ++Record)
    {
        std::int32_t X = 0;
        std::int32_t Y = 0;
        std::uint16_t EditCount = 0;
        if (!In.I32(X) || !In.I32(Y) || !In.U16(EditCount))
        {
            SetReaderError(OutError, "truncated terrain edit chunk record");
            return false;
        }
        if (X < -MaxChunkCoordinate || X > MaxChunkCoordinate || Y < -MaxChunkCoordinate ||
            Y > MaxChunkCoordinate)
        {
            SetReaderError(OutError, "terrain edit chunk coordinate is out of range");
            return false;
        }
        const WorldGen::ChunkCoord Coord{X, Y};
        if (bHasPrevious && !WorldGen::ChunkCoordLess{}(Previous, Coord))
        {
            SetReaderError(OutError, "terrain edit chunks are not strictly sorted by coordinate");
            return false;
        }
        Previous = Coord;
        bHasPrevious = true;
        if (EditCount == 0 ||
            static_cast<std::int32_t>(EditCount) > WorldGen::MaxTerrainEditsPerChunk)
        {
            SetReaderError(OutError, "terrain edit chunk has an invalid tile count");
            return false;
        }

        ChunkTerrainEditsSave Chunk;
        Chunk.Coord = Coord;
        Chunk.Edits.reserve(EditCount);
        std::uint16_t LastTile = 0;
        for (std::uint16_t Index = 0; Index < EditCount; ++Index)
        {
            std::uint16_t Tile = 0;
            std::uint16_t RawHeight = 0;
            if (!In.U16(Tile) || !In.U16(RawHeight))
            {
                SetReaderError(OutError, "truncated terrain edit record");
                return false;
            }
            if (Tile >= static_cast<std::uint16_t>(WorldGen::TilesPerChunk))
            {
                SetReaderError(OutError, "terrain edit tile index is out of range");
                return false;
            }
            if (Index > 0 && Tile <= LastTile)
            {
                SetReaderError(OutError, "terrain edits are not strictly sorted by tile");
                return false;
            }
            LastTile = Tile;
            Chunk.Edits.push_back(
                WorldGen::TerrainEdit{Tile, static_cast<std::int16_t>(RawHeight)});
        }
        Edits.Chunks.push_back(std::move(Chunk));
    }
    if (!In.AtEnd())
    {
        SetReaderError(OutError, "terrain edit block has trailing bytes");
        return false;
    }
    OutEdits = std::move(Edits);
    return true;
}

bool ParseV2(const std::vector<Binary::Block>& Blocks, const Binary::Header& Header,
             SaveGame& Game, const Binary::ContainerStats& Stats, std::string* OutError)
{
    const bool bLegacyV2 = Header.SaveVersion == SaveVersionV2;
    // v4 起有 Space 块；v5 起有 TerrainEdits 块。v2/v3 都不允许出现这两块。
    const bool bRequireSpace = Header.SaveVersion >= SaveVersionV4;
    const bool bRequireTerrainEdits = Header.SaveVersion >= SaveVersionV5;
    BlockRefs Refs;
    if (!CollectBlocks(Blocks, true, !bLegacyV2, bRequireSpace, bRequireTerrainEdits, Refs,
                       OutError))
    {
        return false;
    }
    if (bLegacyV2)
    {
        if (Header.SimApiVersion != 1)
        {
            SetReaderError(OutError, "v2 save has an unexpected SimApiVersion");
            return false;
        }
    }
    else if (Header.SimApiVersion != Sim::SimApiVersion)
    {
        SetReaderError(OutError, "save SimApiVersion does not match this build");
        return false;
    }
    if (Header.WorldGenVersion > CurrentWorldGenVersion)
    {
        SetReaderError(OutError, "save requires a newer world generation version");
        return false;
    }

    SaveDataDictionary Dictionary;
    if (!ParseDictionary(Refs.Dictionary->Payload, Dictionary, OutError))
    {
        return false;
    }
    SaveReadIdMap Map;
    if (!BuildReadIdMap(Dictionary, Map, OutError))
    {
        return false;
    }
    if (!ParseMetadata(Refs.Metadata->Payload, Game.Meta, OutError) ||
        !ParseWorldV2(Refs.World->Payload, !bLegacyV2, Map, Game.World, OutError) ||
        !ParseMachines(Refs.Machines->Payload, false, Map, Game.World.Machines, OutError) ||
        !ParseBelts(Refs.Belts->Payload, false, Map, Game.World.Belts, OutError) ||
        !ParseChunksV2(Refs.Chunks->Payload, Game.Chunks, OutError) ||
        !ParsePlayerV2(Refs.Player->Payload, Map, Game.Player, OutError))
    {
        return false;
    }
    if (Refs.Pipes != nullptr &&
        !ParsePipes(Refs.Pipes->Payload, Map, Game.World.Pipes, Game.World.PipeEdges, OutError))
    {
        return false;
    }
    if (Refs.Space != nullptr && !ParseSpace(Refs.Space->Payload, Map, Game.Space, OutError))
    {
        return false;
    }
    // C1：地形高度编辑覆盖层（v5；v1..v4 没有这块 → 编辑层为空）。
    if (Refs.TerrainEdits != nullptr &&
        !ParseTerrainEditsV2(Refs.TerrainEdits->Payload, Game.TerrainEdits, OutError))
    {
        return false;
    }

    if (bLegacyV2)
    {
        // v2 快照语义是 SimApiVersion=1；迁移到 v3 时转换成管道并升级到 2。
        Game.World.SimApiVersion = 1;
    }
    Game.Info.SaveVersion = Header.SaveVersion;
    Game.Info.bMigrated = bLegacyV2;
    (void)Stats;
    return true;
}

bool ParseV1(const std::vector<Binary::Block>& Blocks, const Binary::Header& Header,
             SaveGame& Game, std::string* OutError)
{
    BlockRefs Refs;
    if (!CollectBlocks(Blocks, false, false, false, false, Refs, OutError))
    {
        return false;
    }
    if (Header.DataSchemaVersion != 1)
    {
        SetReaderError(OutError, "v1 save requires data schema version 1");
        return false;
    }

    SaveReadIdMap NoMap; // v1 使用直接 ID，构?校验?Migration 里做
if (!ParseMetadata(Refs.Metadata->Payload, Game.Meta, OutError) ||
        !ParseWorldV1(Refs.World->Payload, Game.World, OutError) ||
        !ParseMachines(Refs.Machines->Payload, true, NoMap, Game.World.Machines, OutError) ||
        !ParseBelts(Refs.Belts->Payload, true, NoMap, Game.World.Belts, OutError) ||
        !ParseChunksV1(Refs.Chunks->Payload, Game.Chunks, OutError) ||
        !ParsePlayerV1(Refs.Player->Payload, Game.Player, OutError))
    {
        return false;
    }

    Game.Info.SaveVersion = SaveVersionV1;
    Game.Info.bMigrated = false;
    if (!Migration::Migrate(Game, SaveVersionV1, CurrentSaveVersion, OutError))
    {
        return false;
    }
    return true;
}

bool ValidateLoadedGame(const SaveGame& Game, std::string* OutError)
{
    if (Game.World.SimApiVersion != Sim::SimApiVersion)
    {
        SetReaderError(OutError, "loaded snapshot has the wrong SimApiVersion");
        return false;
    }
    if (Game.Info.SaveVersion != CurrentSaveVersion)
    {
        SetReaderError(OutError, "loaded save was not migrated to the current version");
        return false;
    }
    return SaveWriter::Validate(Game, OutError);
}

} // namespace

bool SaveReader::LoadFile(const std::filesystem::path& Path, SaveGame& OutGame,
                          std::string* OutError, SaveLoadReport* OutReport)
{
    if (OutError != nullptr)
    {
        OutError->clear();
    }

    SaveLoadReport Report;
    Report.SourcePath = Path.string();

    std::vector<std::uint8_t> Bytes;
    std::string Error;
    if (!ReadAllBytes(Path, Bytes, &Error))
    {
        SetReaderError(OutError, Error);
        Report.Error = std::move(Error);
        if (OutReport != nullptr)
        {
            *OutReport = std::move(Report);
        }
        return false;
    }

    Binary::Header Header;
    std::vector<Binary::Block> Blocks;
    Binary::ContainerStats Stats;
    if (!Binary::ReadContainer(Bytes, Header, Blocks, &Stats, &Error))
    {
        SetReaderError(OutError, Error);
        Report.Error = std::move(Error);
        if (OutReport != nullptr)
        {
            *OutReport = std::move(Report);
        }
        return false;
    }

    SaveGame Game;
    Game.Info.SourceSaveVersion = Header.SaveVersion;
    Game.Info.SaveVersion = Header.SaveVersion;
    Game.Info.SimApiVersion = Header.SimApiVersion;
    Game.Info.DataSchemaVersion = Header.DataSchemaVersion;
    Game.Info.WorldGenVersion = Header.WorldGenVersion;
    Game.Info.BuildNumber = Header.BuildNumber;
    Game.Info.Seed = Header.Seed;
    Game.Info.Tick = Header.Tick;
    Game.Info.PlaytimeSeconds = Header.PlaytimeSeconds;
    Game.Info.BlockCount = Header.BlockCount;
    Game.Info.FileBytes = Bytes.size();
    Game.Meta.PlaytimeSeconds = Header.PlaytimeSeconds;

    bool bParsed = false;
    if (Header.SaveVersion == CurrentSaveVersion)
    {
        bParsed = ParseV2(Blocks, Header, Game, Stats, &Error);
    }
    else if (Header.SaveVersion == SaveVersionV4)
    {
        // v4（S23）：没有 TerrainEdits 块，读入后编辑层为空（地表数据版本仍是 v8，不重建）。
        bParsed = ParseV2(Blocks, Header, Game, Stats, &Error) &&
                  Migration::Migrate(Game, SaveVersionV4, CurrentSaveVersion, &Error);
    }
    else if (Header.SaveVersion == SaveVersionV3)
    {
        bParsed = ParseV2(Blocks, Header, Game, Stats, &Error) &&
                  Migration::Migrate(Game, SaveVersionV3, CurrentSaveVersion, &Error);
    }
    else if (Header.SaveVersion == SaveVersionV2)
    {
        bParsed = ParseV2(Blocks, Header, Game, Stats, &Error) &&
                  Migration::Migrate(Game, SaveVersionV2, CurrentSaveVersion, &Error);
    }
    else if (Header.SaveVersion == SaveVersionV1)
    {
        bParsed = ParseV1(Blocks, Header, Game, &Error);
    }
    else
    {
        SetReaderError(&Error, "unsupported save version " + std::to_string(Header.SaveVersion));
    }
    if (!bParsed)
    {
        SetReaderError(OutError, Error);
        Report.Error = std::move(Error);
        if (OutReport != nullptr)
        {
            *OutReport = std::move(Report);
        }
        return false;
    }

    Game.Info.FileBytes = Bytes.size();
    Game.Info.BlockCount = Header.BlockCount;

    // ---- S26：旧世界生成版本 → 地表重建（丢弃区块差分、机器/管道按坐标重投影）----
    if (NeedsTerrainRebuild(Game.Info.WorldGenVersion))
    {
        const Migration::TerrainRebuildReport Rebuild = Migration::RebuildTerrainForWorldGen(
            Game, Game.Info.WorldGenVersion, CurrentWorldGenVersion);
        Game.Info.bTerrainRebuilt = Rebuild.bRebuilt;
        Game.Info.TerrainRebuildFromWorldGenVersion = Rebuild.FromWorldGenVersion;
        Game.Info.ReprojectedMachines = Rebuild.KeptMachines;
        Game.Info.ReprojectedPipes = Rebuild.KeptPipes;
        Game.Info.ReprojectedBelts = Rebuild.KeptBelts;
        Game.Info.DroppedMachines = Rebuild.DroppedMachines;
        Game.Info.DroppedPipes = Rebuild.DroppedPipes;
        Game.Info.DroppedBelts = Rebuild.DroppedBelts;
        Game.Info.TerrainRebuildMessage = Rebuild.Message;
    }

    if (Game.World.Tick != Header.Tick || Game.World.Seed != Header.Seed)
    {
        SetReaderError(&Error, "save header does not match the world block");
    }
    else if (Game.Meta.PlaytimeSeconds != Header.PlaytimeSeconds)
    {
        SetReaderError(&Error, "save metadata does not match the header playtime");
    }
    else if (!ValidateLoadedGame(Game, &Error))
    {
        // ValidateLoadedGame already wrote Error.
    }
    if (!Error.empty())
    {
        SetReaderError(OutError, Error);
        Report.Error = std::move(Error);
        if (OutReport != nullptr)
        {
            *OutReport = std::move(Report);
        }
        return false;
    }

    OutGame = std::move(Game);

    Report.bOk = true;
    Report.bUsedBackup = false;
    Report.BackupIndex = 0;
    Report.bMigrated = OutGame.Info.bMigrated;
    Report.SourceSaveVersion = OutGame.Info.SourceSaveVersion;
    Report.LoadedSaveVersion = OutGame.Info.SaveVersion;
    Report.bTerrainRebuilt = OutGame.Info.bTerrainRebuilt;
    Report.TerrainRebuildFromWorldGenVersion = OutGame.Info.TerrainRebuildFromWorldGenVersion;
    Report.DroppedMachines = OutGame.Info.DroppedMachines;
    Report.DroppedPipes = OutGame.Info.DroppedPipes;
    Report.DroppedBelts = OutGame.Info.DroppedBelts;
    Report.TerrainRebuildMessage = OutGame.Info.TerrainRebuildMessage;
    Report.FileBytes = Bytes.size();
    Report.SourcePath = Path.string();
    Report.Io.bOk = true;
    Report.Io.FileBytes = Stats.FileBytes;
    Report.Io.UncompressedPayloadBytes = Stats.UncompressedPayloadBytes;
    Report.Io.StoredPayloadBytes = Stats.StoredPayloadBytes;
    Report.Io.Blocks = Stats.Blocks;
    Report.Io.RleBlocks = Stats.RleBlocks;
    Report.Io.MachineRecords = 0;
    Report.Io.BeltRecords = 0;
    Report.Io.PipeRecords = 0;
    for (const Sim::Machine& Entity : OutGame.World.Machines)
    {
        if (Entity.bAlive)
        {
            ++Report.Io.MachineRecords;
        }
    }
    for (const Sim::Belt& Entity : OutGame.World.Belts)
    {
        if (Entity.bAlive)
        {
            ++Report.Io.BeltRecords;
        }
    }
    for (const Sim::PipeNode& Entity : OutGame.World.Pipes)
    {
        if (Entity.bAlive)
        {
            ++Report.Io.PipeRecords;
        }
    }
    Report.Io.SpaceNodeRecords = static_cast<std::uint32_t>(OutGame.Space.Nodes.size());
    Report.Io.SpaceLinkRecords = static_cast<std::uint32_t>(OutGame.Space.Links.size());
    Report.Io.ChunkRecords = static_cast<std::uint32_t>(OutGame.Chunks.size());
    Report.Io.TerrainEditChunkRecords = static_cast<std::uint32_t>(OutGame.TerrainEdits.ChunkCount());
    Report.Io.TerrainEditTileRecords = static_cast<std::uint32_t>(OutGame.TerrainEdits.TileCount());
    if (OutReport != nullptr)
    {
        *OutReport = std::move(Report);
    }
    return true;
}

bool SaveReader::LoadWithBackup(const std::filesystem::path& MainPath, SaveGame& OutGame,
                                SaveLoadReport* OutReport)
{
    const std::vector<std::filesystem::path> Candidates = BackupCandidates(MainPath);
    std::vector<std::string> Attempts;
    std::string LastError;

    for (std::size_t Index = 0; Index < Candidates.size(); ++Index)
    {
        const std::filesystem::path& CandidatePath = Candidates[Index];
        std::error_code ExistsError;
        if (!std::filesystem::exists(CandidatePath, ExistsError))
        {
            Attempts.push_back("missing: " + CandidatePath.string());
            continue;
        }

        SaveGame Candidate;
        SaveLoadReport LocalReport;
        std::string CandidateError;
        if (LoadFile(CandidatePath, Candidate, &CandidateError, &LocalReport))
        {
            LocalReport.bUsedBackup = Index > 0;
            LocalReport.BackupIndex = static_cast<int>(Index);
            LocalReport.Attempts = Attempts;
            LocalReport.Attempts.push_back("loaded: " + CandidatePath.string());
            OutGame = std::move(Candidate);
            if (OutReport != nullptr)
            {
                *OutReport = std::move(LocalReport);
            }
            return true;
        }

        LastError = CandidatePath.string() + ": " + CandidateError;
        Attempts.push_back(LastError);
    }

    if (OutReport != nullptr)
    {
        SaveLoadReport Report;
        Report.bOk = false;
        Report.bUsedBackup = false;
        Report.BackupIndex = -1;
        Report.SourcePath = MainPath.string();
        Report.Error = LastError.empty() ? "no save file found" :
                                           "no valid save file; last error: " + LastError;
        Report.Attempts = std::move(Attempts);
        *OutReport = std::move(Report);
    }
    return false;
}

bool SaveReader::ReadHeader(const std::filesystem::path& Path, SaveFileInfo& OutInfo,
                            std::string* OutError)
{
    std::vector<std::uint8_t> Prefix;
    std::string Error;
    if (!ReadPrefix(Path, Binary::HeaderSizeV2, Prefix, &Error))
    {
        SetReaderError(OutError, Error);
        return false;
    }

    Binary::Header Header;
    if (!Binary::ReadHeader(Prefix, Header, &Error))
    {
        SetReaderError(OutError, Error);
        return false;
    }

    std::error_code SizeError;
    const std::uintmax_t FileSize = std::filesystem::file_size(Path, SizeError);
    if (SizeError)
    {
        SetReaderError(OutError, "cannot stat save file: " + SizeError.message());
        return false;
    }
    if (FileSize > MaxSaveFileBytes)
    {
        SetReaderError(OutError, "save file is larger than the format limit");
        return false;
    }

    SaveFileInfo Info;
    Info.SourceSaveVersion = Header.SaveVersion;
    Info.SaveVersion = Header.SaveVersion;
    Info.SimApiVersion = Header.SimApiVersion;
    Info.DataSchemaVersion = Header.DataSchemaVersion;
    Info.WorldGenVersion = Header.WorldGenVersion;
    Info.BuildNumber = Header.BuildNumber;
    Info.Seed = Header.Seed;
    Info.Tick = Header.Tick;
    Info.PlaytimeSeconds = Header.PlaytimeSeconds;
    Info.BlockCount = Header.BlockCount;
    Info.FileBytes = FileSize;
    Info.bMigrated = false;
    OutInfo = Info;
    return true;
}

bool SaveReader::VerifyFile(const std::filesystem::path& Path, std::string* OutError)
{
    std::vector<std::uint8_t> Bytes;
    std::string Error;
    if (!ReadAllBytes(Path, Bytes, &Error))
    {
        SetReaderError(OutError, Error);
        return false;
    }
    Binary::Header Header;
    std::vector<Binary::Block> Blocks;
    if (!Binary::ReadContainer(Bytes, Header, Blocks, nullptr, &Error))
    {
        SetReaderError(OutError, Error);
        return false;
    }
    return true;
}

} // namespace World::Save
