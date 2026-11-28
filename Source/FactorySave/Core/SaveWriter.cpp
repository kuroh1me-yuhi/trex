// world - AUR1 存档写入实现（S4）
#include "FactorySave/Core/SaveWriter.h"

#include "FactorySave/Core/BackupRotation.h"
#include "FactorySave/Core/SaveBinary.h"
#include "FactorySave/Core/SaveIdMap.h"
#include "FactorySave/Core/SaveReader.h"

#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace World::Save
{

namespace
{

void SetWriterError(std::string* OutError, std::string Message)
{
    if (OutError != nullptr)
    {
        *OutError = std::move(Message);
    }
}

bool ValidateItemStack(const Sim::ItemStack& Stack, const char* What, std::string* OutError)
{
    if (Stack.ItemId == Data::InvalidId)
    {
        if (Stack.Count != 0)
        {
            SetWriterError(OutError, std::string(What) + " has a count but no item id");
            return false;
        }
        return true;
    }
    if (Sim::LookupItem(Stack.ItemId) == nullptr)
    {
        SetWriterError(OutError, std::string(What) + " references an unknown item id " +
                               std::to_string(Stack.ItemId));
        return false;
    }
    if (Stack.Count == 0 || Stack.Count > MaxBufferCount)
    {
        SetWriterError(OutError, std::string(What) + " has an out-of-range count");
        return false;
    }
    return true;
}

bool ValidatePlayer(const PlayerSave& Player, std::string* OutError)
{
    if (Player.TileX < Sim::MinWorldTile || Player.TileX > Sim::MaxWorldTile ||
        Player.TileY < Sim::MinWorldTile || Player.TileY > Sim::MaxWorldTile)
    {
        SetWriterError(OutError, "player position is outside the world bounds");
        return false;
    }
    if (Player.SubTileXMilli > 999 || Player.SubTileYMilli > 999)
    {
        SetWriterError(OutError, "player sub-tile offset is out of range");
        return false;
    }
    if (Player.YawDegrees >= 360)
    {
        SetWriterError(OutError, "player yaw is out of range");
        return false;
    }
    if (Player.Health > MaxPlayerHealth || Player.Power > MaxPlayerPower)
    {
        SetWriterError(OutError, "player health/power is out of range");
        return false;
    }
    if (Player.SlotCount > MaxPlayerSlots)
    {
        SetWriterError(OutError, "player slot count is out of range");
        return false;
    }
    for (std::size_t Index = 0; Index < MaxPlayerSlots; ++Index)
    {
        if (Index < Player.SlotCount)
        {
            if (!ValidateItemStack(Player.Slots[Index], "player slot", OutError))
            {
                return false;
            }
        }
        else if (Player.Slots[Index].ItemId != Data::InvalidId ||
                 Player.Slots[Index].Count != 0)
        {
            SetWriterError(OutError, "player has a non-empty slot past SlotCount");
            return false;
        }
    }
    return true;
}

bool ValidateSpace(const SpaceSave& Space, std::string* OutError)
{
    if (Space.Nodes.size() > MaxSpaceNodeRecords || Space.Links.size() > MaxSpaceLinkRecords)
    {
        SetWriterError(OutError, "space block has too many records");
        return false;
    }
    for (std::size_t Index = 0; Index < Space.Nodes.size(); ++Index)
    {
        const SpaceNodeSave& Node = Space.Nodes[Index];
        if (Node.Id != static_cast<std::uint16_t>(Index) || Node.Kind >= 7)
        {
            SetWriterError(OutError, "space node id/kind is out of range");
            return false;
        }
        if (Node.X < -1000000 || Node.X > 1000000 || Node.Y < -1000000 || Node.Y > 1000000)
        {
            SetWriterError(OutError, "space node coordinate is out of range");
            return false;
        }
        if (Node.Orbit > 3 || Node.SolarPanels > 64 || Node.PowerCapacity < 0 ||
            Node.PowerCapacity > 1000000 || Node.PowerStored < 0 ||
            Node.PowerStored > Node.PowerCapacity)
        {
            SetWriterError(OutError, "space node power/orbit is out of range");
            return false;
        }
        if (Node.StorageCount > MaxSpaceStorageTypes || Node.Progress < 0 ||
            Node.ProgressTarget < 0 || Node.ProgressTarget > 1000000 ||
            (Node.ProgressTarget > 0 && Node.Progress > Node.ProgressTarget))
        {
            SetWriterError(OutError, "space node storage/progress is out of range");
            return false;
        }
        if (Node.bCompleted &&
            (Node.ProgressTarget <= 0 || Node.Progress < Node.ProgressTarget))
        {
            SetWriterError(OutError, "space node is completed without reaching its target");
            return false;
        }
        if (Node.FeedItem != Data::InvalidId && Sim::LookupItem(Node.FeedItem) == nullptr)
        {
            SetWriterError(OutError, "space node feed item is unknown");
            return false;
        }
        for (std::size_t StackIndex = 0; StackIndex < MaxSpaceStorageTypes; ++StackIndex)
        {
            const Sim::ItemStack& Stack = Node.Storage[StackIndex];
            if (StackIndex >= static_cast<std::size_t>(Node.StorageCount))
            {
                if (Stack.ItemId != Data::InvalidId || Stack.Count != 0)
                {
                    SetWriterError(OutError, "space node has a stack past its storage count");
                    return false;
                }
                continue;
            }
            if (Stack.ItemId == Data::InvalidId || Stack.Count == 0 ||
                Stack.Count > MaxSpaceStoragePerType || Sim::LookupItem(Stack.ItemId) == nullptr)
            {
                SetWriterError(OutError, "space node storage stack is invalid");
                return false;
            }
            for (std::size_t Other = 0; Other < StackIndex; ++Other)
            {
                if (Node.Storage[Other].ItemId == Stack.ItemId)
                {
                    SetWriterError(OutError, "space node has a duplicate storage item");
                    return false;
                }
            }
        }
    }
    for (std::size_t Index = 0; Index < Space.Links.size(); ++Index)
    {
        const SpaceLinkSave& Link = Space.Links[Index];
        if (Link.Id != static_cast<std::uint16_t>(Index) ||
            static_cast<std::size_t>(Link.From) >= Space.Nodes.size() ||
            static_cast<std::size_t>(Link.To) >= Space.Nodes.size() || Link.From == Link.To)
        {
            SetWriterError(OutError, "space link id/endpoints are out of range");
            return false;
        }
        if (Link.Capacity == 0 || Link.Capacity > MaxSpaceStoragePerType ||
            Link.TravelTicks == 0 || Link.TravelTicks > 10000 ||
            Link.Progress > Link.TravelTicks)
        {
            SetWriterError(OutError, "space link capacity/travel/progress is out of range");
            return false;
        }
        if (Link.bInFlight)
        {
            if (Link.CargoItem == Data::InvalidId || Link.CargoCount == 0 ||
                Link.CargoCount > Link.Capacity ||
                Sim::LookupItem(Link.CargoItem) == nullptr)
            {
                SetWriterError(OutError, "space link cargo is invalid");
                return false;
            }
        }
        else if (Link.CargoItem != Data::InvalidId || Link.CargoCount != 0 ||
                 Link.Progress != 0)
        {
            SetWriterError(OutError, "idle space link still has flight state");
            return false;
        }
        for (std::size_t Other = 0; Other < Index; ++Other)
        {
            if (Space.Links[Other].From == Link.From && Space.Links[Other].To == Link.To)
            {
                SetWriterError(OutError, "space block has a duplicate link");
                return false;
            }
        }
    }
    return true;
}

bool ValidateChunks(const std::vector<ChunkSave>& Chunks, std::string* OutError)
{
    if (Chunks.size() > MaxChunkRecords)
    {
        SetWriterError(OutError, "too many chunk records");
        return false;
    }
    std::set<std::pair<std::int32_t, std::int32_t>> Seen;
    for (const ChunkSave& Chunk : Chunks)
    {
        if (Chunk.Coord.X < -MaxChunkCoordinate || Chunk.Coord.X > MaxChunkCoordinate ||
            Chunk.Coord.Y < -MaxChunkCoordinate || Chunk.Coord.Y > MaxChunkCoordinate)
        {
            SetWriterError(OutError, "chunk coordinate is out of range");
            return false;
        }
        if (!Seen.emplace(Chunk.Coord.X, Chunk.Coord.Y).second)
        {
            SetWriterError(OutError, "duplicate chunk record");
            return false;
        }
        if (Chunk.Terrain.ModifiedCount() > static_cast<std::size_t>(WorldGen::TilesPerChunk))
        {
            SetWriterError(OutError, "chunk has too many tile edits");
            return false;
        }
        if (Chunk.Terrain.EncodeRle().size() > WorldGen::MaxTileRleBytes)
        {
            SetWriterError(OutError, "chunk RLE exceeds the format limit");
            return false;
        }
    }
    return true;
}

bool ValidateTerrainEdits(const TerrainEditsSave& Edits, std::string* OutError)
{
    if (Edits.Chunks.size() > MaxTerrainEditChunkRecords)
    {
        SetWriterError(OutError, "too many terrain edit chunk records");
        return false;
    }
    WorldGen::ChunkCoord Previous{};
    bool bHasPrevious = false;
    for (const ChunkTerrainEditsSave& Chunk : Edits.Chunks)
    {
        if (Chunk.Coord.X < -MaxChunkCoordinate || Chunk.Coord.X > MaxChunkCoordinate ||
            Chunk.Coord.Y < -MaxChunkCoordinate || Chunk.Coord.Y > MaxChunkCoordinate)
        {
            SetWriterError(OutError, "terrain edit chunk coordinate is out of range");
            return false;
        }
        if (bHasPrevious && !WorldGen::ChunkCoordLess{}(Previous, Chunk.Coord))
        {
            SetWriterError(OutError, "terrain edit chunks are not strictly sorted by coordinate");
            return false;
        }
        Previous = Chunk.Coord;
        bHasPrevious = true;
        std::string EditError;
        if (!WorldGen::TerrainEditStore::ValidateChunkEdits(Chunk.Edits, &EditError))
        {
            SetWriterError(OutError,
                           EditError.empty() ? "invalid terrain edit record" : EditError);
            return false;
        }
    }
    return true;
}

bool ValidateGameInternal(const SaveGame& Game, std::string* OutError)
{
    if (Game.World.SimApiVersion != Sim::SimApiVersion)
    {
        SetWriterError(OutError, "snapshot SimApiVersion does not match this build");
        return false;
    }
    if (Game.World.Machines.size() > MaxEntitySlots || Game.World.Belts.size() > MaxEntitySlots ||
        Game.World.Pipes.size() > MaxEntitySlots)
    {
        SetWriterError(OutError, "snapshot has more entity slots than the save format allows");
        return false;
    }
    if (Game.Meta.BuildName.size() > MaxMetadataStringBytes ||
        Game.Meta.SaveName.size() > MaxMetadataStringBytes)
    {
        SetWriterError(OutError, "save metadata string is too long");
        return false;
    }
    for (std::size_t Slot = 0; Slot < Game.World.Machines.size(); ++Slot)
    {
        const Sim::Machine& Entity = Game.World.Machines[Slot];
        if (Entity.bAlive && Entity.Id != Slot)
        {
            SetWriterError(OutError, "alive machine id does not match its slot");
            return false;
        }
    }
    for (std::size_t Slot = 0; Slot < Game.World.Belts.size(); ++Slot)
    {
        const Sim::Belt& Entity = Game.World.Belts[Slot];
        if (Entity.bAlive && Entity.Id != Slot)
        {
            SetWriterError(OutError, "alive belt id does not match its slot");
            return false;
        }
    }
    for (std::size_t Slot = 0; Slot < Game.World.Pipes.size(); ++Slot)
    {
        const Sim::PipeNode& Entity = Game.World.Pipes[Slot];
        if (Entity.bAlive && Entity.Id != Slot)
        {
            SetWriterError(OutError, "alive pipe id does not match its slot");
            return false;
        }
    }
    if (!ValidatePlayer(Game.Player, OutError) || !ValidateChunks(Game.Chunks, OutError) ||
        !ValidateTerrainEdits(Game.TerrainEdits, OutError) || !ValidateSpace(Game.Space, OutError))
    {
        return false;
    }

    // ?S3 自己的快照校验做最终判定（Def/配方/占地/物品间距/边界）
Sim::SimWorld Validator;
    const char* SnapshotError = nullptr;
    if (!Validator.ApplySnapshot(Game.World, &SnapshotError))
    {
        SetWriterError(OutError, std::string("world snapshot rejected: ") +
                               (SnapshotError != nullptr ? SnapshotError : "unknown reason"));
        return false;
    }
    return true;
}

bool WriteKeyList(Binary::Writer& Out, const std::vector<std::string>& Keys, const char* Kind,
                  std::string* OutError)
{
    if (Keys.empty() || Keys.size() > MaxDataKeys)
    {
        SetWriterError(OutError, std::string("invalid number of ") + Kind + " dictionary keys");
        return false;
    }
    Out.U16(static_cast<std::uint16_t>(Keys.size()));
    for (const std::string& Key : Keys)
    {
        if (Key.empty() || Key.size() > MaxDataKeyBytes)
        {
            SetWriterError(OutError, std::string("invalid ") + Kind + " dictionary key");
            return false;
        }
        if (!Out.String(Key))
        {
            SetWriterError(OutError, std::string("failed to write ") + Kind + " dictionary key");
            return false;
        }
    }
    return true;
}

std::vector<std::uint8_t> BuildDictionaryPayload(const SaveDataDictionary& Dictionary,
                                                 std::string* OutError)
{
    Binary::Writer Out;
    if (!WriteKeyList(Out, Dictionary.ItemKeys, "item", OutError) ||
        !WriteKeyList(Out, Dictionary.MachineKeys, "machine", OutError) ||
        !WriteKeyList(Out, Dictionary.RecipeKeys, "recipe", OutError) ||
        !WriteKeyList(Out, Dictionary.TechKeys, "tech", OutError))
    {
        return {};
    }
    return Out.Get();
}

std::vector<std::uint8_t> BuildMetadataPayload(const SaveGame& Game, std::string* OutError)
{
    Binary::Writer Out;
    if (!Out.String(Game.Meta.BuildName) || !Out.String(Game.Meta.SaveName))
    {
        SetWriterError(OutError, "failed to write save metadata");
        return {};
    }
    Out.U64(Game.Meta.CreatedUnixSeconds);
    return Out.Get();
}

bool MapOptionalItem(std::uint16_t CurrentId, const SaveWriteIdMap& Map, std::uint16_t& OutSaved,
                     std::string* OutError)
{
    return MapWriteId(CurrentId, Map.ItemToSaved, OutSaved, "item", OutError);
}

bool MapRequiredMachine(std::uint16_t CurrentId, const SaveWriteIdMap& Map, std::uint16_t& OutSaved,
                        std::string* OutError)
{
    if (CurrentId == Data::InvalidId)
    {
        SetWriterError(OutError, "alive machine has no definition id");
        return false;
    }
    return MapWriteId(CurrentId, Map.MachineToSaved, OutSaved, "machine", OutError);
}

std::vector<std::uint8_t> BuildWorldPayload(const SaveGame& Game, const SaveDataDictionary& Dictionary,
                                            const SaveWriteIdMap& Map, bool bLegacyV2,
                                            std::string* OutError)
{
    Binary::Writer Out;
    Out.U64(Game.World.Tick);
    Out.U32(Game.World.Seed);
    Out.U64(Game.World.RngState);
    Out.U32(Game.World.Tech.Points);

    std::uint16_t SavedCurrentTech = Data::InvalidId;
    if (!MapWriteId(Game.World.Tech.CurrentTech, Map.TechToSaved, SavedCurrentTech, "tech",
                    OutError))
    {
        return {};
    }
    Out.U16(SavedCurrentTech);

    const std::size_t TechCount = Dictionary.TechKeys.size();
    Out.U16(static_cast<std::uint16_t>(TechCount));
    std::vector<std::uint8_t> Bits((TechCount + 7u) / 8u, 0);
    for (std::size_t Index = 0; Index < Game.World.Tech.Researched.size(); ++Index)
    {
        if (!Game.World.Tech.Researched[Index])
        {
            continue;
        }
        std::uint16_t SavedIndex = Data::InvalidId;
        if (!MapWriteId(static_cast<std::uint16_t>(Index), Map.TechToSaved, SavedIndex, "tech",
                        OutError))
        {
            return {};
        }
        if (SavedIndex >= TechCount)
        {
            SetWriterError(OutError, "researched tech is outside the save dictionary");
            return {};
        }
        Bits[SavedIndex / 8u] |= static_cast<std::uint8_t>(1u << (SavedIndex % 8u));
    }
    Out.Bytes(Bits);

    Out.U64(Game.World.Stats.ItemsProduced);
    Out.U64(Game.World.Stats.ItemsConsumed);
    Out.U64(Game.World.Stats.BeltTransfers);
    if (!bLegacyV2)
    {
        Out.U64(Game.World.Stats.PipeTransfers); // v3 起
    }
    Out.U64(Game.World.Stats.CommandsApplied);
    Out.U64(Game.World.Stats.CommandsRejected);
    Out.U64(Game.World.Checksum);
    return Out.Get();
}

bool WriteStacks(Binary::Writer& Out, const Sim::ItemStack* Stacks, std::uint8_t Count,
                 const SaveWriteIdMap& Map, const char* What, std::string* OutError)
{
    for (std::uint8_t Index = 0; Index < Count; ++Index)
    {
        const Sim::ItemStack& Stack = Stacks[Index];
        if (!ValidateItemStack(Stack, What, OutError))
        {
            return false;
        }
        std::uint16_t SavedItem = Data::InvalidId;
        if (!MapOptionalItem(Stack.ItemId, Map, SavedItem, OutError))
        {
            return false;
        }
        Out.U16(SavedItem);
        Out.U16(Stack.Count);
    }
    return true;
}

std::vector<std::uint8_t> BuildMachinesPayload(const SaveGame& Game, const SaveWriteIdMap& Map,
                                               std::uint32_t& OutRecords, std::string* OutError)
{
    OutRecords = 0;
    for (const Sim::Machine& Entity : Game.World.Machines)
    {
        if (Entity.bAlive)
        {
            ++OutRecords;
        }
    }
    if (OutRecords > MaxMachineRecords)
    {
        SetWriterError(OutError, "too many alive machines for the save format");
        return {};
    }

    Binary::Writer Out;
    Out.U32(static_cast<std::uint32_t>(Game.World.Machines.size()));
    Out.U32(OutRecords);
    for (std::size_t Slot = 0; Slot < Game.World.Machines.size(); ++Slot)
    {
        const Sim::Machine& Entity = Game.World.Machines[Slot];
        if (!Entity.bAlive)
        {
            continue;
        }
        if (Entity.Id != Slot || Entity.DefId == Data::InvalidId || Entity.Rotation >= 4 ||
            Entity.InputCount > Sim::MaxBufferTypes || Entity.OutputCount > Sim::MaxBufferTypes ||
            Entity.StorageCount > Sim::MaxChestSlots ||
            Entity.Progress < 0 || Entity.Duration < 0 || Entity.FuelTicks < 0 ||
            Entity.SupplyPercent > 100 || Entity.SwingPhase > 2 ||
            static_cast<std::uint8_t>(Entity.Status) >
                static_cast<std::uint8_t>(Sim::MachineStatus::Disabled))
        {
            SetWriterError(OutError, "machine state is out of range");
            return {};
        }
        if (Entity.HeldItem == Data::InvalidId && Entity.HeldCount != 0)
        {
            SetWriterError(OutError, "machine holds a count without an item");
            return {};
        }
        if (Entity.HeldItem != Data::InvalidId && Entity.HeldCount == 0)
        {
            SetWriterError(OutError, "machine holds an item with zero count");
            return {};
        }

        std::uint16_t SavedDef = Data::InvalidId;
        if (!MapRequiredMachine(Entity.DefId, Map, SavedDef, OutError))
        {
            return {};
        }
        std::uint16_t SavedRecipe = Data::InvalidId;
        std::uint16_t SavedOutput = Data::InvalidId;
        std::uint16_t SavedHeld = Data::InvalidId;
        if (!MapWriteId(Entity.RecipeId, Map.RecipeToSaved, SavedRecipe, "recipe", OutError) ||
            !MapOptionalItem(Entity.OutputItemId, Map, SavedOutput, OutError) ||
            !MapOptionalItem(Entity.HeldItem, Map, SavedHeld, OutError))
        {
            return {};
        }

        Out.U32(static_cast<std::uint32_t>(Slot));
        Out.U16(SavedDef);
        Out.U16(SavedRecipe);
        Out.I32(Entity.X);
        Out.I32(Entity.Y);
        Out.U8(Entity.Rotation);
        Out.U8(static_cast<std::uint8_t>(Entity.Status));
        Out.U8(Entity.SupplyPercent);
        Out.U8(Entity.InputCount);
        Out.U8(Entity.OutputCount);
        Out.U8(Entity.StorageCount);
        Out.U8(Entity.SwingPhase);
        Out.U8(Entity.SwingProgress);
        Out.U8(Entity.bFuelActive ? 1u : 0u);
        Out.U8(0); // reserved，v2 固定 0
        Out.U16(SavedOutput);
        Out.U16(SavedHeld);
        Out.U16(Entity.HeldCount);
        Out.I32(Entity.Progress);
        Out.I32(Entity.Duration);
        Out.I32(Entity.FuelTicks);

        if (!WriteStacks(Out, Entity.Input.data(), Entity.InputCount, Map, "machine input",
                         OutError) ||
            !WriteStacks(Out, Entity.Output.data(), Entity.OutputCount, Map, "machine output",
                         OutError) ||
            !WriteStacks(Out, Entity.Storage.data(), Entity.StorageCount, Map, "machine storage",
                         OutError))
        {
            return {};
        }
    }
    return Out.Get();
}

std::vector<std::uint8_t> BuildBeltsPayload(const SaveGame& Game, const SaveWriteIdMap& Map,
                                            std::uint32_t& OutRecords, std::string* OutError)
{
    OutRecords = 0;
    for (const Sim::Belt& Entity : Game.World.Belts)
    {
        if (Entity.bAlive)
        {
            ++OutRecords;
        }
    }
    if (OutRecords > MaxBeltRecords)
    {
        SetWriterError(OutError, "too many alive belts for the save format");
        return {};
    }

    Binary::Writer Out;
    Out.U32(static_cast<std::uint32_t>(Game.World.Belts.size()));
    Out.U32(OutRecords);
    for (std::size_t Slot = 0; Slot < Game.World.Belts.size(); ++Slot)
    {
        const Sim::Belt& Entity = Game.World.Belts[Slot];
        if (!Entity.bAlive)
        {
            continue;
        }
        if (Entity.Id != Slot || Entity.Direction >= Sim::BeltDirections || Entity.Tier < 1 ||
            Entity.Tier > Sim::BeltTiers || Entity.Count > Sim::BeltItemsPerTile)
        {
            SetWriterError(OutError, "belt state is out of range");
            return {};
        }

        Out.U32(static_cast<std::uint32_t>(Slot));
        Out.I32(Entity.X);
        Out.I32(Entity.Y);
        Out.U8(Entity.Direction);
        Out.U8(Entity.Tier);
        Out.U8(Entity.Count);
        Out.U8(0); // reserved

        for (std::uint8_t Index = 0; Index < Entity.Count; ++Index)
        {
            const Sim::BeltItem& Item = Entity.Items[Index];
            if (Sim::LookupItem(Item.ItemId) == nullptr ||
                Item.Progress > Sim::BeltProgressPerTile)
            {
                SetWriterError(OutError, "belt item is invalid");
                return {};
            }
            if (Index > 0 && static_cast<std::int32_t>(Item.Progress) -
                                     static_cast<std::int32_t>(Entity.Items[Index - 1].Progress) <
                                 static_cast<std::int32_t>(Sim::BeltItemSpacing))
            {
                SetWriterError(OutError, "belt item spacing is invalid");
                return {};
            }
            std::uint16_t SavedItem = Data::InvalidId;
            if (!MapOptionalItem(Item.ItemId, Map, SavedItem, OutError))
            {
                return {};
            }
            Out.U16(SavedItem);
            Out.U16(Item.Progress);
        }
    }
    return Out.Get();
}

std::vector<std::uint8_t> BuildPipesPayload(const SaveGame& Game, const SaveWriteIdMap& Map,
                                            std::uint32_t& OutRecords, std::string* OutError)
{
    OutRecords = 0;
    for (const Sim::PipeNode& Entity : Game.World.Pipes)
    {
        if (Entity.bAlive)
        {
            ++OutRecords;
        }
    }
    if (OutRecords > MaxPipeRecords)
    {
        SetWriterError(OutError, "too many alive pipes for the save format");
        return {};
    }

    Binary::Writer Out;
    Out.U32(static_cast<std::uint32_t>(Game.World.Pipes.size()));
    Out.U32(OutRecords);
    for (std::size_t Slot = 0; Slot < Game.World.Pipes.size(); ++Slot)
    {
        const Sim::PipeNode& Entity = Game.World.Pipes[Slot];
        if (!Entity.bAlive)
        {
            continue;
        }
        const Data::MachineDef* Def = Sim::LookupMachine(Entity.DefId);
        if (Entity.Id != Slot || Def == nullptr || Def->Kind != Data::MachineKind::Pipe ||
            Entity.Rotation >= Sim::PipeDirections || Entity.Tier < 1 ||
            Entity.Tier > Sim::PipeTiers ||
            static_cast<std::uint8_t>(Entity.Kind) >
                static_cast<std::uint8_t>(Sim::PipeNodeKind::Pump))
        {
            SetWriterError(OutError, "pipe state is out of range");
            return {};
        }
        const std::uint16_t Capacity =
            Def->bPipePump ? Sim::PipePumpCapacity : Sim::PipeJointCapacity;
        if (Entity.Count > Capacity)
        {
            SetWriterError(OutError, "pipe buffer is out of range");
            return {};
        }
        if (Entity.Count > 0 && Sim::LookupItem(Entity.ItemId) == nullptr)
        {
            SetWriterError(OutError, "pipe has an invalid buffered item");
            return {};
        }

        std::uint16_t SavedDef = Data::InvalidId;
        std::uint16_t SavedItem = Data::InvalidId;
        if (!MapRequiredMachine(Entity.DefId, Map, SavedDef, OutError) ||
            !MapOptionalItem(Entity.ItemId, Map, SavedItem, OutError))
        {
            return {};
        }

        Out.U32(static_cast<std::uint32_t>(Slot));
        Out.U16(SavedDef);
        Out.I32(Entity.X);
        Out.I32(Entity.Y);
        Out.U8(Entity.Rotation);
        Out.U8(Entity.Tier);
        Out.U8(static_cast<std::uint8_t>(Entity.Kind));
        Out.U8(0); // reserved
        Out.U16(Entity.Count);
        Out.U16(SavedItem);
        Out.U16(Entity.FlowPerSecond);
        Out.U16(0); // reserved
    }

    // 边：由节点推导，但写进文件便于校验拓扑（读档会重算并比对）。
    const auto& Edges = Game.World.PipeEdges;
    if (Edges.size() > MaxPipeRecords)
    {
        SetWriterError(OutError, "too many pipe edges for the save format");
        return {};
    }
    Out.U32(static_cast<std::uint32_t>(Edges.size()));
    for (const Sim::PipeEdge& Edge : Edges)
    {
        if (Edge.From >= Game.World.Pipes.size() || Edge.To >= Game.World.Pipes.size())
        {
            SetWriterError(OutError, "pipe edge references an unknown node");
            return {};
        }
        Out.U32(static_cast<std::uint32_t>(Edge.From));
        Out.U32(static_cast<std::uint32_t>(Edge.To));
        Out.U16(Edge.FlowPerSecond);
        Out.U16(0);
    }
    return Out.Get();
}

std::vector<std::uint8_t> BuildChunksPayload(const SaveGame& Game, std::uint32_t& OutRecords,
                                             std::string* OutError)
{
    if (Game.Chunks.size() > MaxChunkRecords)
    {
        SetWriterError(OutError, "too many chunk records for the save format");
        return {};
    }
    std::vector<const ChunkSave*> Ordered;
    Ordered.reserve(Game.Chunks.size());
    for (const ChunkSave& Chunk : Game.Chunks)
    {
        Ordered.push_back(&Chunk);
    }
    std::sort(Ordered.begin(), Ordered.end(), [](const ChunkSave* Left, const ChunkSave* Right)
              { return WorldGen::ChunkCoordLess{}(Left->Coord, Right->Coord); });

    OutRecords = static_cast<std::uint32_t>(Ordered.size());
    Binary::Writer Out;
    Out.U32(OutRecords);
    for (const ChunkSave* Chunk : Ordered)
    {
        const std::vector<std::uint8_t> Rle = Chunk->Terrain.EncodeRle();
        if (Rle.size() > WorldGen::MaxTileRleBytes || Rle.size() > 0xFFFFFFFFu)
        {
            SetWriterError(OutError, "chunk RLE exceeds the format limit");
            return {};
        }
        if (Chunk->Terrain.ModifiedCount() > static_cast<std::size_t>(WorldGen::TilesPerChunk))
        {
            SetWriterError(OutError, "chunk has too many tile edits");
            return {};
        }
        Out.I32(Chunk->Coord.X);
        Out.I32(Chunk->Coord.Y);
        Out.U16(static_cast<std::uint16_t>(Chunk->Terrain.ModifiedCount()));
        Out.U32(static_cast<std::uint32_t>(Rle.size()));
        Out.Bytes(Rle);
    }
    return Out.Get();
}

std::vector<std::uint8_t> BuildTerrainEditsPayload(const SaveGame& Game,
                                                   std::uint32_t& OutChunkRecords,
                                                   std::uint32_t& OutTileRecords,
                                                   std::string* OutError)
{
    const TerrainEditsSave& Edits = Game.TerrainEdits;
    if (Edits.Chunks.size() > MaxTerrainEditChunkRecords)
    {
        SetWriterError(OutError, "too many terrain edit chunk records for the save format");
        return {};
    }

    OutChunkRecords = static_cast<std::uint32_t>(Edits.Chunks.size());
    OutTileRecords = 0;
    Binary::Writer Out;
    Out.U32(OutChunkRecords);
    for (const ChunkTerrainEditsSave& Chunk : Edits.Chunks)
    {
        if (Chunk.Edits.size() > static_cast<std::size_t>(WorldGen::MaxTerrainEditsPerChunk))
        {
            SetWriterError(OutError, "terrain edit chunk has too many tiles");
            return {};
        }
        if (Chunk.Edits.size() > 0xFFFFu)
        {
            SetWriterError(OutError, "terrain edit record count does not fit u16");
            return {};
        }
        OutTileRecords += static_cast<std::uint32_t>(Chunk.Edits.size());
        Out.I32(Chunk.Coord.X);
        Out.I32(Chunk.Coord.Y);
        Out.U16(static_cast<std::uint16_t>(Chunk.Edits.size()));
        for (const WorldGen::TerrainEdit& Edit : Chunk.Edits)
        {
            Out.U16(Edit.Tile);
            // 高度按 int16 的位模式写；读档 static_cast 回来（C++20 起二进制补码语义明确）。
            Out.U16(static_cast<std::uint16_t>(Edit.HeightCm));
        }
    }
    return Out.Get();
}

std::vector<std::uint8_t> BuildSpacePayload(const SaveGame& Game, const SaveWriteIdMap& Map,
                                            std::uint32_t& OutNodeRecords,
                                            std::uint32_t& OutLinkRecords,
                                            std::string* OutError)
{
    const SpaceSave& Space = Game.Space;
    OutNodeRecords = static_cast<std::uint32_t>(Space.Nodes.size());
    OutLinkRecords = static_cast<std::uint32_t>(Space.Links.size());

    Binary::Writer Out;
    Out.U32(Space.ApiVersion);
    Out.U64(Space.Tick);
    Out.U64(Space.Checksum);

    Out.U64(Space.Stats.CommandsApplied);
    Out.U64(Space.Stats.CommandsRejected);
    Out.U64(Space.Stats.NodesAdded);
    Out.U64(Space.Stats.LinksAdded);
    Out.U64(Space.Stats.Launches);
    Out.U64(Space.Stats.DronesSent);
    Out.U64(Space.Stats.ItemsDelivered);
    Out.U64(Space.Stats.ItemsConsumedByMegastructure);
    Out.U64(Space.Stats.SolarPowerGenerated);

    Out.U32(OutNodeRecords);
    for (const SpaceNodeSave& Node : Space.Nodes)
    {
        std::uint16_t SavedFeedItem = Data::InvalidId;
        if (!MapOptionalItem(Node.FeedItem, Map, SavedFeedItem, OutError))
        {
            return {};
        }
        Out.U16(Node.Id);
        Out.U8(Node.Kind);
        Out.I32(Node.X);
        Out.I32(Node.Y);
        Out.U16(Node.Orbit);
        Out.U16(Node.SolarPanels);
        Out.I32(Node.PowerStored);
        Out.I32(Node.PowerCapacity);
        Out.U8(Node.StorageCount);
        Out.I32(Node.Progress);
        Out.I32(Node.ProgressTarget);
        Out.U16(SavedFeedItem);
        Out.U8(Node.bCompleted ? 1u : 0u);
        for (std::uint8_t StackIndex = 0; StackIndex < Node.StorageCount; ++StackIndex)
        {
            std::uint16_t SavedItem = Data::InvalidId;
            if (!MapOptionalItem(Node.Storage[StackIndex].ItemId, Map, SavedItem, OutError))
            {
                return {};
            }
            Out.U16(SavedItem);
            Out.U16(Node.Storage[StackIndex].Count);
        }
    }

    Out.U32(OutLinkRecords);
    for (const SpaceLinkSave& Link : Space.Links)
    {
        std::uint16_t SavedCargo = Data::InvalidId;
        if (!MapOptionalItem(Link.CargoItem, Map, SavedCargo, OutError))
        {
            return {};
        }
        Out.U16(Link.Id);
        Out.U16(Link.From);
        Out.U16(Link.To);
        Out.U16(Link.Capacity);
        Out.U16(Link.TravelTicks);
        Out.U16(Link.Progress);
        Out.U16(SavedCargo);
        Out.U16(Link.CargoCount);
        Out.U8(Link.bInFlight ? 1u : 0u);
    }
    return Out.Get();
}

std::vector<std::uint8_t> BuildPlayerPayload(const SaveGame& Game, const SaveWriteIdMap& Map,
                                             std::string* OutError)
{
    Binary::Writer Out;
    Out.I32(Game.Player.TileX);
    Out.I32(Game.Player.TileY);
    Out.U16(Game.Player.SubTileXMilli);
    Out.U16(Game.Player.SubTileYMilli);
    Out.U16(Game.Player.YawDegrees);
    Out.U8(Game.Player.Health);
    Out.U8(Game.Player.Power);
    Out.U32(Game.Player.Flags);
    Out.U8(Game.Player.SlotCount);
    Out.U8(0);
    Out.U8(0);
    Out.U8(0);

    for (std::size_t Index = 0; Index < MaxPlayerSlots; ++Index)
    {
        const Sim::ItemStack& Stack = Game.Player.Slots[Index];
        if (!ValidateItemStack(Stack, "player slot", OutError))
        {
            return {};
        }
        std::uint16_t SavedItem = Data::InvalidId;
        if (!MapOptionalItem(Stack.ItemId, Map, SavedItem, OutError))
        {
            return {};
        }
        Out.U16(SavedItem);
        Out.U16(Stack.Count);
    }
    return Out.Get();
}

} // namespace

bool SaveWriter::Validate(const SaveGame& Game, std::string* OutError)
{
    if (OutError != nullptr)
    {
        OutError->clear();
    }
    return ValidateGameInternal(Game, OutError);
}

bool SaveWriter::Serialize(const SaveGame& Game, const SaveWriteOptions& Options,
                           std::vector<std::uint8_t>& OutBytes, std::string* OutError,
                           SaveIoResult* OutStats)
{
    OutBytes.clear();
    if (OutError != nullptr)
    {
        OutError->clear();
    }
    if (!ValidateGameInternal(Game, OutError))
    {
        return false;
    }
    if (Options.bWriteLegacyV2)
    {
        if (!Game.World.Pipes.empty() || !Game.World.PipeEdges.empty())
        {
            SetWriterError(OutError, "a legacy v2 save cannot contain pipes");
            return false;
        }
    }
    if ((Options.bWriteLegacyV2 || Options.bWriteLegacyV3) && !Game.Space.IsEmpty())
    {
        SetWriterError(OutError, "a legacy save cannot contain a space block");
        return false;
    }
    if ((Options.bWriteLegacyV2 || Options.bWriteLegacyV3 || Options.bWriteLegacyV4) &&
        !Game.TerrainEdits.IsEmpty())
    {
        // v5 之前没有 TerrainEdits 块。静默丢弃玩家的地形编辑是不可接受的，直接拒绝写。
        SetWriterError(OutError, "a pre-v5 save format cannot store terrain edits");
        return false;
    }

    SaveDataDictionary LocalDictionary;
    const SaveDataDictionary* Dictionary = Options.DictionaryOverride;
    if (Dictionary == nullptr)
    {
        LocalDictionary = SaveDataDictionary::BuildCurrent();
        Dictionary = &LocalDictionary;
    }

    SaveWriteIdMap Map;
    std::string BuildError;
    if (!BuildWriteIdMap(*Dictionary, Map, &BuildError))
    {
        SetWriterError(OutError, std::move(BuildError));
        return false;
    }

    SaveIoResult Result;
    Result.MachineRecords = 0;
    Result.BeltRecords = 0;
    Result.PipeRecords = 0;
    Result.ChunkRecords = 0;

    std::vector<Binary::Block> Blocks;
    auto AddBlock = [&Blocks](BlockType Type, std::vector<std::uint8_t>&& Payload)
    {
        Binary::Block NewBlock;
        NewBlock.Type = static_cast<std::uint32_t>(Type);
        NewBlock.FormatVersion = CurrentBlockFormatVersion;
        NewBlock.Payload = std::move(Payload);
        Blocks.push_back(std::move(NewBlock));
    };

    auto HasBuildError = [&BuildError, OutError]() -> bool
    {
        if (BuildError.empty())
        {
            return false;
        }
        SetWriterError(OutError, std::move(BuildError));
        return true;
    };

    AddBlock(BlockType::DataDictionary, BuildDictionaryPayload(*Dictionary, &BuildError));
    if (HasBuildError())
    {
        return false;
    }
    AddBlock(BlockType::Metadata, BuildMetadataPayload(Game, &BuildError));
    if (HasBuildError())
    {
        return false;
    }
    AddBlock(BlockType::World,
             BuildWorldPayload(Game, *Dictionary, Map, Options.bWriteLegacyV2, &BuildError));
    if (HasBuildError())
    {
        return false;
    }
    AddBlock(BlockType::Machines,
             BuildMachinesPayload(Game, Map, Result.MachineRecords, &BuildError));
    if (HasBuildError())
    {
        return false;
    }
    AddBlock(BlockType::Belts, BuildBeltsPayload(Game, Map, Result.BeltRecords, &BuildError));
    if (HasBuildError())
    {
        return false;
    }
    if (!Options.bWriteLegacyV2)
    {
        AddBlock(BlockType::Pipes, BuildPipesPayload(Game, Map, Result.PipeRecords, &BuildError));
        if (HasBuildError())
        {
            return false;
        }
    }
    AddBlock(BlockType::Chunks, BuildChunksPayload(Game, Result.ChunkRecords, &BuildError));
    if (HasBuildError())
    {
        return false;
    }
    // C1：地形高度编辑覆盖层（v5）。放在 Chunks 之后、Player 之前。
    // 写成 v2/v3/v4 旧格式时**不写**这个块（旧格式没有它）。
    if (!Options.bWriteLegacyV2 && !Options.bWriteLegacyV3 && !Options.bWriteLegacyV4)
    {
        AddBlock(BlockType::TerrainEdits,
                 BuildTerrainEditsPayload(Game, Result.TerrainEditChunkRecords,
                                          Result.TerrainEditTileRecords, &BuildError));
        if (HasBuildError())
        {
            return false;
        }
    }
    AddBlock(BlockType::Player, BuildPlayerPayload(Game, Map, &BuildError));
    if (HasBuildError())
    {
        return false;
    }
    if (!Options.bWriteLegacyV2 && !Options.bWriteLegacyV3)
    {
        AddBlock(BlockType::Space,
                 BuildSpacePayload(Game, Map, Result.SpaceNodeRecords, Result.SpaceLinkRecords,
                                   &BuildError));
        if (HasBuildError())
        {
            return false;
        }
    }

    Binary::Header HeaderValue;
    HeaderValue.SaveVersion = Options.bWriteLegacyV2
                                  ? SaveVersionV2
                                  : (Options.bWriteLegacyV3
                                         ? SaveVersionV3
                                         : (Options.bWriteLegacyV4 ? SaveVersionV4
                                                                   : CurrentSaveVersion));
    HeaderValue.SimApiVersion = Options.bWriteLegacyV2 ? 1u : Sim::SimApiVersion;
    HeaderValue.DataSchemaVersion = Data::DataSchemaVersion;
    HeaderValue.WorldGenVersion =
        Options.WorldGenVersionOverride != 0 ? Options.WorldGenVersionOverride : CurrentWorldGenVersion;
    HeaderValue.Seed = Game.World.Seed;
    HeaderValue.Tick = Game.World.Tick;
    HeaderValue.PlaytimeSeconds = Game.Meta.PlaytimeSeconds;
    HeaderValue.BuildNumber = CurrentSaveBuildNumber;

    Binary::ContainerStats Container;
    std::string ContainerError;
    if (!Binary::WriteContainer(HeaderValue, Blocks, Options.bCompressBlocks, OutBytes,
                                &Container, &ContainerError))
    {
        SetWriterError(OutError, "failed to write save container: " + ContainerError);
        return false;
    }

    Result.bOk = true;
    Result.FileBytes = Container.FileBytes;
    Result.UncompressedPayloadBytes = Container.UncompressedPayloadBytes;
    Result.StoredPayloadBytes = Container.StoredPayloadBytes;
    Result.Blocks = Container.Blocks;
    Result.RleBlocks = Container.RleBlocks;
    if (OutStats != nullptr)
    {
        *OutStats = Result;
    }
    return true;
}

SaveIoResult SaveWriter::WriteFile(const std::filesystem::path& Path, const SaveGame& Game,
                                   const SaveWriteOptions& Options)
{
    SaveIoResult Result;
    std::vector<std::uint8_t> Bytes;
    std::string Error;
    if (!Serialize(Game, Options, Bytes, &Error, &Result))
    {
        Result.bOk = false;
        Result.Error = std::move(Error);
        return Result;
    }

    BackupRotationOptions Rotation;
    Rotation.BackupCount = Options.BackupCount;
    Rotation.bRotate = Options.bRotateBackups;
    Rotation.bVerifyBeforeRotate = Options.bVerifyExistingBeforeRotate;

    BackupRotationResult RotationResult;
    if (!WriteFileWithRotation(Path, Bytes, Rotation, &SaveReader::VerifyFile, &RotationResult,
                               &Error))
    {
        Result.bOk = false;
        Result.Error = std::move(Error);
        return Result;
    }

    Result.bOk = true;
    return Result;
}

} // namespace World::Save
