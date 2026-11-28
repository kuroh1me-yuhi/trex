// world - AUR1 存档版本迁移实现（S4）
#include "FactorySave/Core/Migration.h"

#include "FactorySave/Core/BackupRotation.h"
#include "FactorySave/Core/SaveBinary.h"
#include "FactorySave/Core/SaveWriter.h"

#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace World::Save::Migration
{

namespace
{

void SetMigrationError(std::string* OutError, std::string Message)
{
    if (OutError != nullptr)
    {
        *OutError = std::move(Message);
    }
}

bool BuildMetadataBlock(const SaveGame& Game, Binary::Block& OutBlock, std::string* OutError)
{
    Binary::Writer Out;
    if (!Out.String(Game.Meta.BuildName) || !Out.String(Game.Meta.SaveName))
    {
        SetMigrationError(OutError, "failed to write v1 metadata");
        return false;
    }
    Out.U64(Game.Meta.CreatedUnixSeconds);
    OutBlock.Type = static_cast<std::uint32_t>(BlockType::Metadata);
    OutBlock.FormatVersion = CurrentBlockFormatVersion;
    OutBlock.Payload = Out.Get();
    return true;
}

bool BuildWorldBlockV1(const SaveGame& Game, Binary::Block& OutBlock, std::string* OutError)
{
    if (Game.World.Tech.Researched.size() != Data::Techs.size())
    {
        SetMigrationError(OutError, "v1 legacy writer requires the current tech table");
        return false;
    }
    Binary::Writer Out;
    Out.U64(Game.World.Tick);
    Out.U32(Game.World.Seed);
    Out.U64(Game.World.RngState);
    Out.U32(Game.World.Tech.Points);
    Out.U16(Game.World.Tech.CurrentTech);
    Out.U16(static_cast<std::uint16_t>(Data::Techs.size()));
    std::vector<std::uint8_t> Bits((Data::Techs.size() + 7u) / 8u, 0);
    for (std::size_t Index = 0; Index < Data::Techs.size(); ++Index)
    {
        if (Game.World.Tech.Researched[Index])
        {
            Bits[Index / 8u] |= static_cast<std::uint8_t>(1u << (Index % 8u));
        }
    }
    Out.Bytes(Bits);
    Out.U64(Game.World.Stats.ItemsProduced);
    Out.U64(Game.World.Stats.ItemsConsumed);
    Out.U64(Game.World.Stats.BeltTransfers);
    Out.U64(Game.World.Checksum);
    OutBlock.Type = static_cast<std::uint32_t>(BlockType::World);
    OutBlock.FormatVersion = CurrentBlockFormatVersion;
    OutBlock.Payload = Out.Get();
    return true;
}

void WriteStackListV1(Binary::Writer& Out, const Sim::ItemStack* Stacks, std::uint8_t Count)
{
    for (std::uint8_t Index = 0; Index < Count; ++Index)
    {
        Out.U16(Stacks[Index].ItemId);
        Out.U16(Stacks[Index].Count);
    }
}

bool BuildMachinesBlockV1(const SaveGame& Game, Binary::Block& OutBlock, std::string* OutError)
{
    std::uint32_t AliveCount = 0;
    for (const Sim::Machine& Entity : Game.World.Machines)
    {
        if (Entity.bAlive)
        {
            ++AliveCount;
        }
    }
    if (AliveCount > MaxMachineRecords)
    {
        SetMigrationError(OutError, "too many machines for v1 save");
        return false;
    }

    Binary::Writer Out;
    Out.U32(AliveCount);
    for (std::size_t Slot = 0; Slot < Game.World.Machines.size(); ++Slot)
    {
        const Sim::Machine& Entity = Game.World.Machines[Slot];
        if (!Entity.bAlive)
        {
            continue;
        }
        Out.U32(static_cast<std::uint32_t>(Slot));
        Out.U16(Entity.DefId);
        Out.U16(Entity.RecipeId);
        Out.I32(Entity.X);
        Out.I32(Entity.Y);
        Out.U8(Entity.Rotation);
        Out.U8(static_cast<std::uint8_t>(Entity.Status));
        Out.U8(Entity.SupplyPercent);
        Out.U8(Entity.InputCount);
        Out.U8(Entity.OutputCount);
        Out.U8(Entity.StorageCount);
        Out.U8(Entity.SwingPhase);
        // v1 没有 SwingProgress / bFuelActive / reserved
Out.U16(Entity.OutputItemId);
        Out.U16(Entity.HeldItem);
        Out.U16(Entity.HeldCount);
        Out.I32(Entity.Progress);
        Out.I32(Entity.Duration);
        Out.I32(Entity.FuelTicks);
        WriteStackListV1(Out, Entity.Input.data(), Entity.InputCount);
        WriteStackListV1(Out, Entity.Output.data(), Entity.OutputCount);
        WriteStackListV1(Out, Entity.Storage.data(), Entity.StorageCount);
    }
    OutBlock.Type = static_cast<std::uint32_t>(BlockType::Machines);
    OutBlock.FormatVersion = CurrentBlockFormatVersion;
    OutBlock.Payload = Out.Get();
    return true;
}

bool BuildBeltsBlockV1(const SaveGame& Game, Binary::Block& OutBlock, std::string* OutError)
{
    std::uint32_t AliveCount = 0;
    for (const Sim::Belt& Entity : Game.World.Belts)
    {
        if (Entity.bAlive)
        {
            ++AliveCount;
        }
    }
    if (AliveCount > MaxBeltRecords)
    {
        SetMigrationError(OutError, "too many belts for v1 save");
        return false;
    }

    Binary::Writer Out;
    Out.U32(AliveCount);
    for (std::size_t Slot = 0; Slot < Game.World.Belts.size(); ++Slot)
    {
        const Sim::Belt& Entity = Game.World.Belts[Slot];
        if (!Entity.bAlive)
        {
            continue;
        }
        Out.U32(static_cast<std::uint32_t>(Slot));
        Out.I32(Entity.X);
        Out.I32(Entity.Y);
        Out.U8(Entity.Direction);
        Out.U8(Entity.Tier);
        Out.U8(Entity.Count);
        Out.U8(0);
        for (std::uint8_t Index = 0; Index < Entity.Count; ++Index)
        {
            Out.U16(Entity.Items[Index].ItemId);
            Out.U16(Entity.Items[Index].Progress);
        }
    }
    OutBlock.Type = static_cast<std::uint32_t>(BlockType::Belts);
    OutBlock.FormatVersion = CurrentBlockFormatVersion;
    OutBlock.Payload = Out.Get();
    return true;
}

bool BuildChunksBlockV1(const SaveGame& Game, Binary::Block& OutBlock, std::string* OutError)
{
    if (Game.Chunks.size() > MaxChunkRecords)
    {
        SetMigrationError(OutError, "too many chunks for v1 save");
        return false;
    }
    std::vector<const ChunkSave*> Ordered;
    Ordered.reserve(Game.Chunks.size());
    for (const ChunkSave& Chunk : Game.Chunks)
    {
        Ordered.push_back(&Chunk);
    }
    std::sort(Ordered.begin(), Ordered.end(), [](const ChunkSave* Left, const ChunkSave* Right)
              { return WorldGen::ChunkCoordLess{}(Left->Coord, Right->Coord); });

    Binary::Writer Out;
    Out.U32(static_cast<std::uint32_t>(Ordered.size()));
    std::array<WorldGen::TileValue, static_cast<std::size_t>(WorldGen::TilesPerChunk)> Tiles{};
    for (const ChunkSave* Chunk : Ordered)
    {
        Tiles.fill(WorldGen::PristineTile);
        if (!Chunk->Terrain.ApplyTo(Tiles))
        {
            SetMigrationError(OutError, "failed to expand chunk tiles for v1 save");
            return false;
        }
        Out.I32(Chunk->Coord.X);
        Out.I32(Chunk->Coord.Y);
        Out.U32(static_cast<std::uint32_t>(Tiles.size()));
        Out.Bytes(Tiles);
    }
    OutBlock.Type = static_cast<std::uint32_t>(BlockType::Chunks);
    OutBlock.FormatVersion = CurrentBlockFormatVersion;
    OutBlock.Payload = Out.Get();
    return true;
}

bool BuildPlayerBlockV1(const SaveGame& Game, Binary::Block& OutBlock, std::string* OutError)
{
    (void)OutError;
    Binary::Writer Out;
    Out.I32(Game.Player.TileX);
    Out.I32(Game.Player.TileY);
    Out.U8(Game.Player.SlotCount);
    Out.U8(0);
    for (std::size_t Index = 0; Index < MaxPlayerSlots; ++Index)
    {
        Out.U16(Game.Player.Slots[Index].ItemId);
        Out.U16(Game.Player.Slots[Index].Count);
    }
    OutBlock.Type = static_cast<std::uint32_t>(BlockType::Player);
    OutBlock.FormatVersion = CurrentBlockFormatVersion;
    OutBlock.Payload = Out.Get();
    return true;
}

} // namespace

const char* VersionDescription(std::uint16_t Version) noexcept
{
    switch (Version)
    {
    case SaveVersionV1:
        return "v1 legacy prototype (direct table ids, raw chunk tiles, no player power/health)";
    case SaveVersionV2:
        return "v2 S4-S12 (belt blocks only, no pipe network)";
    case SaveVersionV3:
        return "v3 S13.3-S21 (pipe network block, no space block)";
    case SaveVersionV4:
        return "v4 S23 (space block for nodes/links/flights, SimApiVersion 2)";
    case CurrentSaveVersion:
        return "v5 C1 current (terrain edit overlay block, terrain-editable world gen v9)";
    default:
        return "unknown";
    }
}

bool UpgradeV1ToV2(SaveGame& Game, std::string* OutError)
{
    if (Game.Info.SourceSaveVersion != SaveVersionV1)
    {
        SetMigrationError(OutError, "migration input is not a v1 save");
        return false;
    }
    if (Game.Info.DataSchemaVersion != 1 && Game.Info.DataSchemaVersion != 0)
    {
        SetMigrationError(OutError, "v1 migration requires data schema version 1");
        return false;
    }

    // v1 快照语义是 SimApiVersion=0（没有这个字段）；v2 用 1，v3 再升到 2。
    Game.World.SimApiVersion = 1;
    Game.World.Stats.CommandsApplied = 0;
    Game.World.Stats.CommandsRejected = 0;

    // v1 机器没有这两个运行期字段：清掉，下一 tick 重新算燃?机械臂相位
for (Sim::Machine& Entity : Game.World.Machines)
    {
        if (Entity.bAlive)
        {
            Entity.SwingProgress = 0;
            Entity.bFuelActive = false;
        }
    }

    // v1 玩家没有电量/生命/子格坐标/朝向/Flags：按新档默认值补齐
Game.Player.Health = MaxPlayerHealth;
    Game.Player.Power = MaxPlayerPower;
    Game.Player.SubTileXMilli = 0;
    Game.Player.SubTileYMilli = 0;
    Game.Player.YawDegrees = 0;
    Game.Player.Flags = 0;

    Game.Info.SaveVersion = SaveVersionV2;
    Game.Info.SimApiVersion = 1;
    Game.Info.WorldGenVersion = 0; // v1 文件没有世界生成版本? = 未知/旧地
Game.Info.bMigrated = true;
    return true;
}

namespace
{

// v2 → v3：把所有旧 Belt 格按 tier 映射成等效管道节点。
//   - tier 1/2/3 → pipe_t1/pipe_t2/pipe_t3；方向沿用 Belt.Direction；
//   - 带上最多 4 件物品：整格件数搬进节点缓冲（节点容量 4）；混合物品时取带尾最前的一件
//     的类型（Phase 1 管道一个节点只存一种物品），件数不变；
//   - 清空 Belt 数组：v3 运行期不再有传送带实体（数据层旧 belt 条目仅保留给读档识别）。
bool ConvertLegacyBeltsToPipes(Sim::WorldSnapshot& World, std::string* OutError)
{
    const char* PipeKeys[3] = {"pipe_t1", "pipe_t2", "pipe_t3"};
    std::uint16_t PipeDefs[3] = {Data::InvalidId, Data::InvalidId, Data::InvalidId};
    for (std::uint8_t Tier = 1; Tier <= 3; ++Tier)
    {
        PipeDefs[Tier - 1] = Data::FindMachineId(PipeKeys[Tier - 1]);
        const Data::MachineDef* Def = Sim::LookupMachine(PipeDefs[Tier - 1]);
        if (Def == nullptr || Def->Kind != Data::MachineKind::Pipe)
        {
            SetMigrationError(OutError, std::string("pipe data is missing for tier ") +
                                            std::to_string(Tier));
            return false;
        }
    }

    std::vector<Sim::PipeNode> Pipes;
    Pipes.reserve(World.Belts.size());
    for (const Sim::Belt& Belt : World.Belts)
    {
        if (!Belt.bAlive)
        {
            continue;
        }
        const std::uint8_t Tier = Belt.Tier >= 1 && Belt.Tier <= 3 ? Belt.Tier : 1;
        const Data::MachineDef* Def = Sim::LookupMachine(PipeDefs[Tier - 1]);
        Sim::PipeNode Node;
        Node.Id = static_cast<Sim::EntityId>(Pipes.size());
        Node.bAlive = true;
        Node.DefId = PipeDefs[Tier - 1];
        Node.X = Belt.X;
        Node.Y = Belt.Y;
        Node.Rotation = Belt.Direction;
        Node.Tier = Tier;
        Node.FlowPerSecond = static_cast<std::uint16_t>(Def->PipeFlowPerSecond);
        Node.Capacity = Sim::PipeJointCapacity;
        Node.Kind = Sim::PipeNodeKind::Joint;
        if (Belt.Count > 0)
        {
            // 带尾(低进度) → 带头(高进度)：取最靠前的一件作为节点物品类型。
            Node.ItemId = Belt.Items[Belt.Count - 1].ItemId;
            Node.Count = static_cast<std::uint16_t>(
                std::min<std::size_t>(Belt.Count, Sim::PipeJointCapacity));
        }
        Pipes.push_back(Node);
    }

    World.Pipes = std::move(Pipes);
    World.PipeEdges.clear(); // 读档/ApplySnapshot 会重算
    World.Belts.clear();
    return true;
}

} // namespace

bool UpgradeV2ToV3(SaveGame& Game, std::string* OutError)
{
    if (Game.Info.SaveVersion != SaveVersionV2 || Game.World.SimApiVersion != 1)
    {
        SetMigrationError(OutError, "migration input is not a v2 save snapshot");
        return false;
    }
    if (!ConvertLegacyBeltsToPipes(Game.World, OutError))
    {
        return false;
    }
    Game.World.SimApiVersion = Sim::SimApiVersion;
    Game.World.Stats.PipeTransfers = 0;
    Game.Info.SimApiVersion = Sim::SimApiVersion;
    Game.Info.SaveVersion = SaveVersionV3;
    Game.Info.bMigrated = true;
    return true;
}

// v3 → v4：只把太空层留空（迁移占位）。
//   - v3 文件没有 Space 块，读入后 `SaveGame::Space` 就是默认空值；
//   - S23 的「预写」只要求结构与往返，不要求把旧的 v3 档凭空补出太空内容；
//   - 真正接太空存档的是 S23.2（先写 Space 块再读），所以这里只做版本推进 + 断言。
bool UpgradeV3ToV4(SaveGame& Game, std::string* OutError)
{
    if (Game.Info.SaveVersion != SaveVersionV3)
    {
        SetMigrationError(OutError, "migration input is not a v3 save");
        return false;
    }
    if (!Game.Space.IsEmpty())
    {
        SetMigrationError(OutError, "a v3 save must not contain a space block");
        return false;
    }
    Game.Info.SaveVersion = SaveVersionV4;
    Game.Info.bMigrated = true;
    return true;
}

// v4 → v5（C1 地形可编辑）：只推进版本。
//   - v4 文件没有 TerrainEdits 块，读入后 `SaveGame::TerrainEdits` 就是默认空值；
//   - 「旧档 = 没有地形编辑」是正确语义（不是「编辑被丢了」），所以不需要补任何东西；
//   - 地表数据版本（v8）没变，读档器也不会触发地表重建（SaveFormat::CurrentTerrainDataVersion）。
bool UpgradeV4ToV5(SaveGame& Game, std::string* OutError)
{
    if (Game.Info.SaveVersion != SaveVersionV4)
    {
        SetMigrationError(OutError, "migration input is not a v4 save");
        return false;
    }
    if (!Game.TerrainEdits.IsEmpty())
    {
        SetMigrationError(OutError, "a v4 save must not contain terrain edits");
        return false;
    }
    Game.Info.SaveVersion = CurrentSaveVersion;
    Game.Info.bMigrated = true;
    return true;
}

bool Migrate(SaveGame& Game, std::uint16_t FromVersion, std::uint16_t ToVersion,
             std::string* OutError)
{
    if (FromVersion == ToVersion)
    {
        return true;
    }
    if (FromVersion > ToVersion)
    {
        SetMigrationError(OutError, "downgrade from save version " + std::to_string(FromVersion) +
                               " to " + std::to_string(ToVersion) + " is not supported");
        return false;
    }
    if (FromVersion < MinSupportedSaveVersion || ToVersion > CurrentSaveVersion)
    {
        SetMigrationError(OutError, "no migration path from save version " +
                               std::to_string(FromVersion) + " to " +
                               std::to_string(ToVersion));
        return false;
    }

    // 只向上逐级迁移：v1 → v2 → v3。每一步都保留旧函数，不在旧迁移里加新语义。
    Game.Info.SaveVersion = FromVersion;
    while (Game.Info.SaveVersion < ToVersion)
    {
        switch (Game.Info.SaveVersion)
        {
        case SaveVersionV1:
            if (!UpgradeV1ToV2(Game, OutError))
            {
                return false;
            }
            break;
        case SaveVersionV2:
            if (!UpgradeV2ToV3(Game, OutError))
            {
                return false;
            }
            break;
        case SaveVersionV3:
            if (!UpgradeV3ToV4(Game, OutError))
            {
                return false;
            }
            break;
        case SaveVersionV4:
            if (!UpgradeV4ToV5(Game, OutError))
            {
                return false;
            }
            break;
        default:
            SetMigrationError(OutError, "no migration step for save version " +
                                           std::to_string(Game.Info.SaveVersion));
            return false;
        }
    }
    return true;
}

bool WriteLegacyV1File(const std::filesystem::path& Path, const SaveGame& Game,
                       std::string* OutError)
{
    if (Data::DataSchemaVersion != 1)
    {
        SetMigrationError(OutError, "v1 legacy writer only supports data schema version 1");
        return false;
    }
    if (!SaveWriter::Validate(Game, OutError))
    {
        return false;
    }

    std::vector<Binary::Block> Blocks;
    Blocks.resize(6);
    if (!BuildMetadataBlock(Game, Blocks[0], OutError) ||
        !BuildWorldBlockV1(Game, Blocks[1], OutError) ||
        !BuildMachinesBlockV1(Game, Blocks[2], OutError) ||
        !BuildBeltsBlockV1(Game, Blocks[3], OutError) ||
        !BuildChunksBlockV1(Game, Blocks[4], OutError) ||
        !BuildPlayerBlockV1(Game, Blocks[5], OutError))
    {
        return false;
    }

    Binary::Header HeaderValue;
    HeaderValue.SaveVersion = SaveVersionV1;
    HeaderValue.DataSchemaVersion = 1;
    HeaderValue.BuildNumber = CurrentSaveBuildNumber;
    HeaderValue.Seed = Game.World.Seed;
    HeaderValue.Tick = Game.World.Tick;
    HeaderValue.PlaytimeSeconds = Game.Meta.PlaytimeSeconds;

    std::vector<std::uint8_t> Bytes;
    Binary::ContainerStats Stats;
    std::string ContainerError;
    if (!Binary::WriteContainer(HeaderValue, Blocks, true, Bytes, &Stats, &ContainerError))
    {
        SetMigrationError(OutError, "failed to write v1 container: " + ContainerError);
        return false;
    }

    BackupRotationOptions Rotation;
    Rotation.BackupCount = 0;
    Rotation.bRotate = false;
    Rotation.bVerifyBeforeRotate = false;
    if (!WriteFileWithRotation(Path, Bytes, Rotation, nullptr, nullptr, OutError))
    {
        return false;
    }
    return true;
}

} // namespace World::Save::Migration
