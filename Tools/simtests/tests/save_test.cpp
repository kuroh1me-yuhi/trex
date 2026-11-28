// world - S4 存档测试：CRC/RLE/往返/损坏回退/迁移/字典重排/备份轮转 + --bench save。
#include "TestMain.h"

#include "FactorySave/Core/BackupRotation.h"
#include "FactorySave/Core/Crc32.h"
#include "FactorySave/Core/Migration.h"
#include "FactorySave/Core/RleCodec.h"
#include "FactorySave/Core/SaveBinary.h"
#include "FactorySave/Core/SaveIdMap.h"
#include "FactorySave/Core/SaveReader.h"
#include "FactorySave/Core/SaveWriter.h"
#include "FactorySave/Core/TerrainMigration.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/TileDiff.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace
{

using namespace World;
using namespace World::Sim;
using namespace World::Save;
namespace Save = World::Save;

std::uint16_t Def(const char* Key)
{
    return Data::FindMachineId(Key);
}

std::uint16_t Recipe(const char* Key)
{
    return Data::FindRecipeId(Key);
}

std::uint16_t Item(const char* Key)
{
    return Data::FindItemId(Key);
}

std::uint16_t Tech(const char* Key)
{
    return Data::FindTechId(Key);
}

struct TempDir
{
    std::filesystem::path Path;

    explicit TempDir(const std::string& Name)
    {
        static int Counter = 0;
        Path = std::filesystem::current_path() / "save_test_tmp" /
               (Name + "_" + std::to_string(++Counter));
        std::error_code Error;
        std::filesystem::remove_all(Path, Error);
        std::filesystem::create_directories(Path, Error);
    }

    ~TempDir()
    {
        std::error_code Error;
        std::filesystem::remove_all(Path, Error);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

std::vector<std::uint8_t> ReadFileBytes(const std::filesystem::path& Path)
{
    std::vector<std::uint8_t> Bytes;
    std::ifstream In(Path, std::ios::binary);
    if (!In)
    {
        return Bytes;
    }
    In.seekg(0, std::ios::end);
    const std::streamoff Size = In.tellg();
    In.seekg(0, std::ios::beg);
    if (Size <= 0)
    {
        return Bytes;
    }
    Bytes.resize(static_cast<std::size_t>(Size));
    In.read(reinterpret_cast<char*>(Bytes.data()), Size);
    return Bytes;
}

bool WriteFileBytes(const std::filesystem::path& Path, std::span<const std::uint8_t> Bytes)
{
    std::ofstream Out(Path, std::ios::binary | std::ios::trunc);
    if (!Out)
    {
        return false;
    }
    Out.write(reinterpret_cast<const char*>(Bytes.data()),
              static_cast<std::streamsize>(Bytes.size()));
    return static_cast<bool>(Out);
}

SaveGame MakeMinimalGame(std::uint32_t Marker)
{
    SimWorld World(1000u + Marker);
    SaveGame Game;
    Game.World = World.BuildSnapshot();
    Game.World.Tick = Marker;
    Game.Meta.SaveName = "minimal-" + std::to_string(Marker);
    Game.Meta.BuildName = "dev-S4-tests";
    Game.Meta.PlaytimeSeconds = Marker * 10u;
    Game.Meta.CreatedUnixSeconds = 1760000000ull + Marker;
    Game.Player.Flags = Marker;
    Game.Player.SlotCount = 0;
    return Game;
}

struct RingTile
{
    std::int32_t X = 0;
    std::int32_t Y = 0;
};

std::vector<RingTile> BuildRingTiles(SimWorld& World, std::int32_t OriginX, std::int32_t OriginY,
                                     std::int32_t Width, std::int32_t Height, std::uint8_t Tier)
{
    std::vector<RingTile> Tiles;
    auto Add = [&](std::int32_t X, std::int32_t Y, std::uint8_t Direction)
    {
        World.Enqueue(SimCommand::BuildBelt(X, Y, Tier, Direction));
        Tiles.push_back(RingTile{X, Y});
    };

    for (std::int32_t X = 0; X < Width - 1; ++X)
    {
        Add(OriginX + X, OriginY, 1);
    }
    Add(OriginX + Width - 1, OriginY, 0);
    for (std::int32_t Y = 1; Y < Height - 1; ++Y)
    {
        Add(OriginX + Width - 1, OriginY + Y, 0);
    }
    Add(OriginX + Width - 1, OriginY + Height - 1, 3);
    for (std::int32_t X = Width - 2; X >= 1; --X)
    {
        Add(OriginX + X, OriginY + Height - 1, 3);
    }
    Add(OriginX, OriginY + Height - 1, 2);
    for (std::int32_t Y = Height - 2; Y >= 1; --Y)
    {
        Add(OriginX, OriginY + Y, 2);
    }
    return Tiles;
}

std::vector<Save::ChunkSave> MakeChunks()
{
    std::vector<Save::ChunkSave> Chunks;

    Save::ChunkSave Sparse;
    Sparse.Coord = WorldGen::ChunkCoord{0, 0};
    Sparse.Terrain.SetAt(0, 0, 1);
    Sparse.Terrain.SetAt(5, 7, 2);
    Sparse.Terrain.SetAt(63, 63, 3);
    Chunks.push_back(std::move(Sparse));

    Save::ChunkSave Dense;
    Dense.Coord = WorldGen::ChunkCoord{-1, 2};
    for (std::int32_t Index = 0; Index < 256; ++Index)
    {
        Dense.Terrain.Set(static_cast<std::uint16_t>(Index * 16),
                           static_cast<std::uint8_t>((Index % 254) + 1));
    }
    Chunks.push_back(std::move(Dense));

    Save::ChunkSave Single;
    Single.Coord = WorldGen::ChunkCoord{3, -4};
    Single.Terrain.SetAt(31, 17, 7);
    Chunks.push_back(std::move(Single));
    return Chunks;
}

PlayerSave MakePlayer()
{
    PlayerSave Player;
    Player.TileX = -12;
    Player.TileY = 34;
    Player.SubTileXMilli = 123;
    Player.SubTileYMilli = 789;
    Player.YawDegrees = 271;
    Player.Health = 2;
    Player.Power = 73;
    Player.Flags = 0xA5A5u;
    Player.SlotCount = Save::MaxPlayerSlots;
    for (std::uint8_t Index = 0; Index < Save::MaxPlayerSlots; ++Index)
    {
        const Data::ItemDef& ItemDef = Data::Items[(Index * 3u + 7u) % Data::Items.size()];
        Player.Slots[Index].ItemId = ItemDef.Id;
        Player.Slots[Index].Count = static_cast<std::uint16_t>(1 + Index * 2);
    }
    return Player;
}

struct BuiltGame
{
    SimWorld World;
    SaveGame Game;
};

BuiltGame BuildRepresentativeGame()
{
    BuiltGame Built;
    Built.World = SimWorld(20261116u);
    SimWorld& World = Built.World;

    World.Enqueue(SimCommand::BuildMachine(0, 0, Def("generator")));
    World.Enqueue(SimCommand::BuildMachine(4, 0, Def("furnace"), 0, Recipe("iron_ingot")));
    World.Enqueue(SimCommand::BuildMachine(7, 0, Def("assembler"), 0, Recipe("iron_plate")));
    World.Enqueue(SimCommand::BuildMachine(11, 0, Def("lab")));
    World.Enqueue(SimCommand::BuildMachine(6, 0, Def("inserter"), 1));
    World.Enqueue(SimCommand::BuildMachine(0, 3, Def("power_pole")));
    World.Enqueue(SimCommand::BuildMachine(6, 3, Def("power_pole")));
    World.Enqueue(SimCommand::BuildMachine(12, 3, Def("power_pole")));

    const std::vector<RingTile> Tiles = BuildRingTiles(World, 20, 20, 4, 4, 2);
    World.Enqueue(SimCommand::InsertItems(0, 0, Item("coal"), 50));
    World.Enqueue(SimCommand::InsertItems(4, 0, Item("magnetite_ore"), 100));
    World.Enqueue(SimCommand::InsertItems(11, 0, Item("research_pack"), 50));
    World.Enqueue(SimCommand::StartResearch(Tech("power_basics")));
    World.Step();

    World.Enqueue(SimCommand::SeedBeltItem(Tiles[0].X, Tiles[0].Y, Item("iron_ingot"), 0));
    World.Enqueue(SimCommand::SeedBeltItem(Tiles[0].X, Tiles[0].Y, Item("iron_ingot"), 250));
    World.Enqueue(SimCommand::SeedBeltItem(Tiles[1].X, Tiles[1].Y, Item("iron_ingot"), 500));
    World.Step();

    for (int Step = 0; Step < 100; ++Step)
    {
        World.Step();
    }

    // 制造两个已拆除槽位，验证读档按原槽位恢复（不能压缩 ID）。
    World.Enqueue(SimCommand::BuildMachine(30, 30, Def("wall")));
    World.Step();
    World.Enqueue(SimCommand::RemoveTile(30, 30));
    World.Step();
    World.Enqueue(SimCommand::BuildBelt(40, 40, 1, 1));
    World.Step();
    World.Enqueue(SimCommand::RemoveTile(40, 40));
    World.Step();

    Built.Game.World = World.BuildSnapshot();
    Built.Game.Meta.SaveName = "representative";
    Built.Game.Meta.BuildName = "dev-S4-tests";
    Built.Game.Meta.PlaytimeSeconds = 12345;
    Built.Game.Meta.CreatedUnixSeconds = 1760000123ull;
    Built.Game.Player = MakePlayer();
    Built.Game.Chunks = MakeChunks();
    return Built;
}

const Save::ChunkSave* FindChunk(const std::vector<Save::ChunkSave>& Chunks,
                                 WorldGen::ChunkCoord Coord)
{
    for (const Save::ChunkSave& Chunk : Chunks)
    {
        if (Chunk.Coord == Coord)
        {
            return &Chunk;
        }
    }
    return nullptr;
}

bool SameChunkEdits(const Save::ChunkSave& Left, const Save::ChunkSave& Right)
{
    return Left.Terrain.GetEdits() == Right.Terrain.GetEdits();
}

void CheckPlayerEqual(const PlayerSave& Expected, const PlayerSave& Actual)
{
    CHECK_EQ(Actual.TileX, Expected.TileX);
    CHECK_EQ(Actual.TileY, Expected.TileY);
    CHECK_EQ(Actual.SubTileXMilli, Expected.SubTileXMilli);
    CHECK_EQ(Actual.SubTileYMilli, Expected.SubTileYMilli);
    CHECK_EQ(Actual.YawDegrees, Expected.YawDegrees);
    CHECK_EQ(Actual.Health, Expected.Health);
    CHECK_EQ(Actual.Power, Expected.Power);
    CHECK_EQ(Actual.Flags, Expected.Flags);
    CHECK_EQ(Actual.SlotCount, Expected.SlotCount);
    for (std::size_t Index = 0; Index < Save::MaxPlayerSlots; ++Index)
    {
        CHECK_EQ(Actual.Slots[Index].ItemId, Expected.Slots[Index].ItemId);
        CHECK_EQ(Actual.Slots[Index].Count, Expected.Slots[Index].Count);
    }
}

std::uint32_t CountAliveMachines(const std::vector<Machine>& Machines)
{
    std::uint32_t Count = 0;
    for (const Machine& Entity : Machines)
    {
        if (Entity.bAlive)
        {
            ++Count;
        }
    }
    return Count;
}

std::uint32_t CountAliveBelts(const std::vector<Belt>& Belts)
{
    std::uint32_t Count = 0;
    for (const Belt& Entity : Belts)
    {
        if (Entity.bAlive)
        {
            ++Count;
        }
    }
    return Count;
}

} // namespace

// ---------------------------------------------------------------------------
// CRC / RLE
// ---------------------------------------------------------------------------

TEST("save.crc32")
{
    const std::string Text = "123456789";
    const std::span<const std::uint8_t> Bytes(
        reinterpret_cast<const std::uint8_t*>(Text.data()), Text.size());
    CHECK_EQ(Save::Crc32::Compute(Bytes), 0xCBF43926u);
    CHECK_EQ(Save::Crc32::Compute(std::span<const std::uint8_t>()), 0u);

    Save::Crc32 Incremental;
    for (std::size_t Index = 0; Index < Bytes.size(); ++Index)
    {
        Incremental.UpdateByte(Bytes[Index]);
    }
    CHECK_EQ(Incremental.Finalize(), 0xCBF43926u);

    std::vector<std::uint8_t> Corrupt(Bytes.begin(), Bytes.end());
    Corrupt[0] ^= 0xFFu;
    CHECK(Save::Crc32::Compute(Corrupt) != Save::Crc32::Compute(Bytes));
}

TEST("save.rle")
{
    // 空输入。
    CHECK(Save::RleCodec::Encode({}).empty());
    {
        std::vector<std::uint8_t> Out;
        CHECK(Save::RleCodec::Decode({}, 0, Out));
        CHECK(Out.empty());
    }

    // 字面量边界：1、2、128、129 个互不相同的字节。
    for (std::size_t Size : {std::size_t{1}, std::size_t{2}, std::size_t{128},
                             std::size_t{129}})
    {
        std::vector<std::uint8_t> Input(Size);
        for (std::size_t Index = 0; Index < Size; ++Index)
        {
            Input[Index] = static_cast<std::uint8_t>(Index);
        }
        const std::vector<std::uint8_t> Encoded = Save::RleCodec::Encode(Input);
        std::vector<std::uint8_t> Decoded;
        CHECK(Save::RleCodec::Decode(Encoded, Input.size(), Decoded));
        CHECK_EQ(Decoded, Input);
    }

    // 重复边界：3、130、131。
    for (std::size_t Size : {std::size_t{3}, std::size_t{130}, std::size_t{131}})
    {
        std::vector<std::uint8_t> Input(Size, 0x5Au);
        const std::vector<std::uint8_t> Encoded = Save::RleCodec::Encode(Input);
        CHECK(Encoded.size() < Input.size());
        std::vector<std::uint8_t> Decoded;
        CHECK(Save::RleCodec::Decode(Encoded, Input.size(), Decoded));
        CHECK_EQ(Decoded, Input);
    }

    // 4096 个 0：区块/缓冲的典型输入。
    {
        std::vector<std::uint8_t> Input(4096, 0);
        const std::vector<std::uint8_t> Encoded = Save::RleCodec::Encode(Input);
        CHECK(Encoded.size() <= 64);
        std::vector<std::uint8_t> Decoded;
        CHECK(Save::RleCodec::Decode(Encoded, Input.size(), Decoded));
        CHECK_EQ(Decoded, Input);
    }

    // 确定性伪随机混合（有长串也有字面量）。
    {
        std::vector<std::uint8_t> Input(10000);
        std::uint32_t State = 0x12345678u;
        std::uint8_t Value = 0;
        for (std::size_t Index = 0; Index < Input.size(); ++Index)
        {
            State = State * 1664525u + 1013904223u;
            if ((State & 0x7u) == 0u)
            {
                Value = static_cast<std::uint8_t>(State >> 24);
            }
            Input[Index] = Value;
        }
        const std::vector<std::uint8_t> Encoded = Save::RleCodec::Encode(Input);
        std::vector<std::uint8_t> Decoded;
        CHECK(Save::RleCodec::Decode(Encoded, Input.size(), Decoded));
        CHECK_EQ(Decoded, Input);
    }

    // 坏输入必须失败：截断、期望长度不符、repeat 缺字节、literal 越界。
    {
        const std::vector<std::uint8_t> Input(500, 0x33);
        const std::vector<std::uint8_t> Encoded = Save::RleCodec::Encode(Input);
        std::vector<std::uint8_t> Decoded;
        CHECK(!Save::RleCodec::Decode(
            std::span<const std::uint8_t>(Encoded).first(Encoded.size() - 1), Input.size(), Decoded));
        CHECK(!Save::RleCodec::Decode(Encoded, Input.size() + 1, Decoded));
        CHECK(!Save::RleCodec::Decode(Encoded, Input.size() - 1, Decoded));

        const std::array<std::uint8_t, 1> DanglingRepeat{0xFF};
        CHECK(!Save::RleCodec::Decode(DanglingRepeat, 10, Decoded));

        const std::array<std::uint8_t, 2> ShortLiteral{0x7F, 0x01};
        CHECK(!Save::RleCodec::Decode(ShortLiteral, 128, Decoded));
    }
}

// ---------------------------------------------------------------------------
// 往返
// ---------------------------------------------------------------------------

TEST("save.roundtrip")
{
    TempDir Dir("roundtrip");
    const std::filesystem::path File = Dir.Path / "roundtrip.aur1";

    BuiltGame Built = BuildRepresentativeGame();
    SimWorld& Source = Built.World;
    const SaveGame& Expected = Built.Game;

    REQUIRE(Source.GetStats().MachineCount == 8u);
    REQUIRE(Source.GetStats().BeltCount == 12u);
    REQUIRE(Source.GetTech().IsResearched(Tech("power_basics")));
    REQUIRE(Expected.World.Machines.size() > 5u);
    REQUIRE(Expected.World.Belts.size() > 12u);

    std::string Error;
    CHECK(Save::SaveWriter::Validate(Expected, &Error));
    if (!Error.empty())
    {
        std::printf("    validate error: %s\n", Error.c_str());
    }

    const Save::SaveIoResult Write = Save::SaveWriter::WriteFile(File, Expected);
    CHECK(Write.bOk);
    if (!Write.bOk)
    {
        std::printf("    write error: %s\n", Write.Error.c_str());
        return;
    }
    CHECK(Write.FileBytes > 0);
    CHECK(Write.MachineRecords == CountAliveMachines(Expected.World.Machines));
    CHECK(Write.BeltRecords == CountAliveBelts(Expected.World.Belts));
    CHECK(Write.ChunkRecords == 3u);

    SaveFileInfo HeaderInfo;
    CHECK(Save::SaveReader::ReadHeader(File, HeaderInfo, &Error));
    CHECK_EQ(HeaderInfo.Seed, Expected.World.Seed);
    CHECK_EQ(HeaderInfo.Tick, Expected.World.Tick);
    CHECK_EQ(HeaderInfo.PlaytimeSeconds, Expected.Meta.PlaytimeSeconds);
    CHECK_EQ(HeaderInfo.SourceSaveVersion, Save::CurrentSaveVersion);
    CHECK(Save::SaveReader::VerifyFile(File, &Error));

    SaveGame Loaded;
    Save::SaveLoadReport Report;
    CHECK(Save::SaveReader::LoadFile(File, Loaded, &Error, &Report));
    if (!Error.empty())
    {
        std::printf("    load error: %s\n", Error.c_str());
        return;
    }
    CHECK(Report.bOk);
    CHECK(!Report.bUsedBackup);
    CHECK_EQ(Report.SourceSaveVersion, Save::CurrentSaveVersion);
    CHECK_EQ(Report.LoadedSaveVersion, Save::CurrentSaveVersion);
    CHECK(!Report.bMigrated);
    CHECK_EQ(Loaded.Info.SourceSaveVersion, Save::CurrentSaveVersion);
    CHECK_EQ(Loaded.Info.SaveVersion, Save::CurrentSaveVersion);
    CHECK_EQ(Loaded.Info.Seed, Expected.World.Seed);
    CHECK_EQ(Loaded.Info.Tick, Expected.World.Tick);
    CHECK_EQ(Loaded.Meta.PlaytimeSeconds, Expected.Meta.PlaytimeSeconds);
    CHECK_EQ(Loaded.Meta.SaveName, Expected.Meta.SaveName);
    CHECK_EQ(Loaded.Meta.BuildName, Expected.Meta.BuildName);

    CHECK_EQ(Loaded.World.Tick, Expected.World.Tick);
    CHECK_EQ(Loaded.World.Seed, Expected.World.Seed);
    CHECK_EQ(Loaded.World.RngState, Expected.World.RngState);
    CHECK_EQ(Loaded.World.Tech.Points, Expected.World.Tech.Points);
    CHECK_EQ(Loaded.World.Tech.CurrentTech, Expected.World.Tech.CurrentTech);
    for (std::size_t Index = 0; Index < Data::Techs.size(); ++Index)
    {
        CHECK_EQ(Loaded.World.Tech.Researched[Index], Expected.World.Tech.Researched[Index]);
    }
    CHECK_EQ(Loaded.World.Stats.ItemsProduced, Expected.World.Stats.ItemsProduced);
    CHECK_EQ(Loaded.World.Stats.ItemsConsumed, Expected.World.Stats.ItemsConsumed);
    CHECK_EQ(Loaded.World.Stats.BeltTransfers, Expected.World.Stats.BeltTransfers);
    CHECK_EQ(Loaded.World.Stats.CommandsApplied, Expected.World.Stats.CommandsApplied);
    CHECK_EQ(Loaded.World.Stats.CommandsRejected, Expected.World.Stats.CommandsRejected);
    CHECK_EQ(Loaded.World.Checksum, Expected.World.Checksum);

    // 槽位数量与存活标记必须逐位一致（不能压缩 ID）。
    CHECK_EQ(Loaded.World.Machines.size(), Expected.World.Machines.size());
    CHECK_EQ(Loaded.World.Belts.size(), Expected.World.Belts.size());
    for (std::size_t Slot = 0;
         Slot < std::min(Loaded.World.Machines.size(), Expected.World.Machines.size()); ++Slot)
    {
        CHECK_EQ(Loaded.World.Machines[Slot].bAlive, Expected.World.Machines[Slot].bAlive);
        CHECK_EQ(Loaded.World.Machines[Slot].Id, Expected.World.Machines[Slot].Id);
    }
    for (std::size_t Slot = 0;
         Slot < std::min(Loaded.World.Belts.size(), Expected.World.Belts.size()); ++Slot)
    {
        CHECK_EQ(Loaded.World.Belts[Slot].bAlive, Expected.World.Belts[Slot].bAlive);
        CHECK_EQ(Loaded.World.Belts[Slot].Id, Expected.World.Belts[Slot].Id);
    }

    CheckPlayerEqual(Expected.Player, Loaded.Player);
    CHECK_EQ(Loaded.Chunks.size(), Expected.Chunks.size());
    for (const Save::ChunkSave& Chunk : Expected.Chunks)
    {
        const Save::ChunkSave* LoadedChunk = FindChunk(Loaded.Chunks, Chunk.Coord);
        REQUIRE(LoadedChunk != nullptr);
        CHECK(SameChunkEdits(Chunk, *LoadedChunk));
    }

    // 用 S3 ApplySnapshot 重建，校验和必须一致；再跑 100 tick 仍一致。
    SimWorld Restored;
    const char* SimError = nullptr;
    REQUIRE(Restored.ApplySnapshot(Loaded.World, &SimError));
    CHECK_EQ(Restored.Checksum(), Source.Checksum());
    CHECK_EQ(Restored.GetStats().MachineCount, Source.GetStats().MachineCount);
    CHECK_EQ(Restored.GetStats().BeltCount, Source.GetStats().BeltCount);
    CHECK_EQ(Restored.GetStats().BeltItemCount, Source.GetStats().BeltItemCount);
    for (int Step = 0; Step < 100; ++Step)
    {
        Restored.Step();
        Source.Step();
    }
    CHECK_EQ(Restored.Checksum(), Source.Checksum());
}

TEST("save.dictionary_reorder")
{
    TempDir Dir("reorder");
    const std::filesystem::path File = Dir.Path / "reordered.aur1";

    BuiltGame Built = BuildRepresentativeGame();
    Save::SaveDataDictionary Permuted = Save::SaveDataDictionary::BuildCurrent();
    std::reverse(Permuted.ItemKeys.begin(), Permuted.ItemKeys.end());
    std::reverse(Permuted.MachineKeys.begin(), Permuted.MachineKeys.end());
    std::reverse(Permuted.RecipeKeys.begin(), Permuted.RecipeKeys.end());
    std::reverse(Permuted.TechKeys.begin(), Permuted.TechKeys.end());

    Save::SaveWriteOptions Options;
    Options.DictionaryOverride = &Permuted;
    const Save::SaveIoResult Write = Save::SaveWriter::WriteFile(File, Built.Game, Options);
    CHECK(Write.bOk);
    if (!Write.bOk)
    {
        std::printf("    write error: %s\n", Write.Error.c_str());
        return;
    }

    SaveGame Loaded;
    std::string Error;
    CHECK(Save::SaveReader::LoadFile(File, Loaded, &Error));
    if (!Error.empty())
    {
        std::printf("    load error: %s\n", Error.c_str());
        return;
    }

    SimWorld OriginalWorld;
    SimWorld Restored;
    const char* SimError = nullptr;
    REQUIRE(OriginalWorld.ApplySnapshot(Built.Game.World, &SimError));
    REQUIRE(Restored.ApplySnapshot(Loaded.World, &SimError));
    CHECK_EQ(Restored.Checksum(), OriginalWorld.Checksum());
    CheckPlayerEqual(Built.Game.Player, Loaded.Player);
    CHECK_EQ(Loaded.Chunks.size(), Built.Game.Chunks.size());
}

TEST("save.legacy_ore_item_keys_still_load")
{
    // 清单第 4 项（GTNH 矿种）：物品 Key 改名后，旧存档的数据字典里仍是旧 Key。
    struct FLegacyPair
    {
        const char* Old;
        const char* Current;
    };
    const FLegacyPair Pairs[] = {
        {"iron_ore", "magnetite_ore"},     {"copper_ore", "chalcopyrite_ore"},
        {"crude_oil", "oilsands"},         {"rare_ore", "monazite_ore"},
        {"shale_gas", "limonite_ore"},     {"lithium_ore", "spodumene_ore"},
        {"uranium_ore", "pitchblende_ore"},
    };

    for (const FLegacyPair& Pair : Pairs)
    {
        CHECK_EQ(std::string(Save::LegacyItemKeyAlias(Pair.Old)), std::string(Pair.Current));
        CHECK(Data::FindItemId(Pair.Current) != Data::InvalidId);
    }
    CHECK(Save::LegacyItemKeyAlias("magnetite_ore").empty());
    CHECK(Save::LegacyItemKeyAlias("coal").empty());

    // 旧 Key 的字典必须能建出读写映射；读回的下标指向当前物品。
    Save::SaveDataDictionary Legacy = Save::SaveDataDictionary::BuildCurrent();
    for (const FLegacyPair& Pair : Pairs)
    {
        for (std::size_t Index = 0; Index < Legacy.ItemKeys.size(); ++Index)
        {
            if (Legacy.ItemKeys[Index] == Pair.Current)
            {
                Legacy.ItemKeys[Index] = Pair.Old;
            }
        }
    }
    Save::SaveWriteIdMap WriteMap;
    Save::SaveReadIdMap ReadMap;
    std::string Error;
    REQUIRE(Save::BuildWriteIdMap(Legacy, WriteMap, &Error));
    CHECK(Error.empty());
    REQUIRE(Save::BuildReadIdMap(Legacy, ReadMap, &Error));
    CHECK(Error.empty());
    CHECK_EQ(ReadMap.ItemFromSaved.size(), Legacy.ItemKeys.size());
    for (std::size_t Index = 0; Index < Legacy.ItemKeys.size(); ++Index)
    {
        const std::string_view Aliased = Save::LegacyItemKeyAlias(Legacy.ItemKeys[Index]);
        const std::string_view ExpectKey =
            Aliased.empty() ? std::string_view(Legacy.ItemKeys[Index]) : Aliased;
        CHECK_EQ(ReadMap.ItemFromSaved[Index], Data::FindItemId(ExpectKey));
        const std::uint16_t CurrentId = ReadMap.ItemFromSaved[Index];
        REQUIRE(CurrentId != Data::InvalidId);
        CHECK_EQ(WriteMap.ItemToSaved[CurrentId], static_cast<std::uint16_t>(Index));
    }

    // 整份存档往返：用旧 Key 字典写、再读回，世界校验和必须一致。
    TempDir Dir("legacy_ore");
    const std::filesystem::path File = Dir.Path / "legacy.aur1";
    BuiltGame Built = BuildRepresentativeGame();

    Save::SaveWriteOptions Options;
    Options.DictionaryOverride = &Legacy;
    const Save::SaveIoResult Write = Save::SaveWriter::WriteFile(File, Built.Game, Options);
    CHECK(Write.bOk);
    if (!Write.bOk)
    {
        std::printf("    write error: %s\n", Write.Error.c_str());
        return;
    }

    SaveGame Loaded;
    CHECK(Save::SaveReader::LoadFile(File, Loaded, &Error));
    if (!Error.empty())
    {
        std::printf("    load error: %s\n", Error.c_str());
        return;
    }

    SimWorld OriginalWorld;
    SimWorld Restored;
    const char* SimError = nullptr;
    REQUIRE(OriginalWorld.ApplySnapshot(Built.Game.World, &SimError));
    REQUIRE(Restored.ApplySnapshot(Loaded.World, &SimError));
    CHECK_EQ(Restored.Checksum(), OriginalWorld.Checksum());
    CheckPlayerEqual(Built.Game.Player, Loaded.Player);
}

// ---------------------------------------------------------------------------
// 备份与损坏回退
// ---------------------------------------------------------------------------
TEST("save.backup_rotation_and_fallback")
{
    TempDir Dir("backup");
    const std::filesystem::path File = Dir.Path / "backup.aur1";

    Save::SaveGame Games[4];
    for (std::uint32_t Index = 0; Index < 4; ++Index)
    {
        Games[Index] = MakeMinimalGame(10u + Index);
    }

    for (std::uint32_t Index = 0; Index < 4; ++Index)
    {
        const Save::SaveIoResult Result = Save::SaveWriter::WriteFile(File, Games[Index]);
        CHECK(Result.bOk);
        if (!Result.bOk)
        {
            std::printf("    write error: %s\n", Result.Error.c_str());
            return;
        }
    }

    // main = 第 4 份，bak1 = 第 3 份，bak2 = 第 2 份，bak3 = 第 1 份。
    const std::array<std::filesystem::path, 4> Expected = {
        Save::BackupPath(File, 1), Save::BackupPath(File, 2), Save::BackupPath(File, 3), File};
    const std::array<std::uint32_t, 4> ExpectedMarker = {12u, 11u, 10u, 13u};
    CHECK(!std::filesystem::exists(Save::BackupPath(File, 4)));
    for (std::size_t Index = 0; Index < Expected.size(); ++Index)
    {
        CHECK(std::filesystem::exists(Expected[Index]));
        SaveGame Loaded;
        std::string Error;
        CHECK(Save::SaveReader::LoadFile(Expected[Index], Loaded, &Error));
        if (!Error.empty())
        {
            std::printf("    load %s error: %s\n", Expected[Index].string().c_str(), Error.c_str());
            continue;
        }
        CHECK_EQ(Loaded.Player.Flags, ExpectedMarker[Index]);
    }

    // 损坏主文件：翻一个块负载字节，CRC 必须发现并回退到 bak1。
    std::vector<std::uint8_t> Bytes = ReadFileBytes(File);
    REQUIRE(Bytes.size() > 100);
    Bytes[82] ^= 0xFFu;
    REQUIRE(WriteFileBytes(File, Bytes));
    std::string VerifyError;
    CHECK(!Save::SaveReader::VerifyFile(File, &VerifyError));

    SaveGame Fallback;
    Save::SaveLoadReport Report;
    CHECK(Save::SaveReader::LoadWithBackup(File, Fallback, &Report));
    CHECK(Report.bOk);
    CHECK(Report.bUsedBackup);
    CHECK_EQ(Report.BackupIndex, 1);
    CHECK_EQ(Fallback.Player.Flags, 12u);

    // 四份全坏：必须失败且不崩溃，报告里能看到尝试过哪些候选。
    for (const std::filesystem::path& Candidate : Save::BackupCandidates(File))
    {
        std::vector<std::uint8_t> Bad = ReadFileBytes(Candidate);
        if (Bad.size() > 100)
        {
            Bad[100] ^= 0xFFu;
            REQUIRE(WriteFileBytes(Candidate, Bad));
        }
    }
    SaveGame Broken;
    Save::SaveLoadReport BrokenReport;
    CHECK(!Save::SaveReader::LoadWithBackup(File, Broken, &BrokenReport));
    CHECK(!BrokenReport.bOk);
    CHECK(!BrokenReport.Error.empty());
    CHECK_EQ(BrokenReport.Attempts.size(), 4u);

    // 写失败不能破坏主文件：未知 DefId 的存档必须在落盘前被拒绝。
    TempDir AtomicDir("atomic");
    const std::filesystem::path AtomicFile = AtomicDir.Path / "atomic.aur1";
    CHECK(Save::SaveWriter::WriteFile(AtomicFile, MakeMinimalGame(20u)).bOk);

    SaveGame Bad = MakeMinimalGame(21u);
    Bad.World.Machines.resize(1);
    Bad.World.Machines[0].bAlive = true;
    Bad.World.Machines[0].Id = 0;
    Bad.World.Machines[0].DefId = 60000;
    Bad.World.Machines[0].X = 0;
    Bad.World.Machines[0].Y = 0;
    const Save::SaveIoResult BadWrite = Save::SaveWriter::WriteFile(AtomicFile, Bad);
    CHECK(!BadWrite.bOk);
    CHECK(!BadWrite.Error.empty());
    CHECK(!std::filesystem::exists(AtomicFile.string() + ".tmp"));

    SaveGame StillThere;
    std::string Error;
    CHECK(Save::SaveReader::LoadFile(AtomicFile, StillThere, &Error));
    CHECK_EQ(StillThere.Player.Flags, 20u);

    // 旧主文件已损坏时，轮转应跳过它，保留上一份好备份。
    TempDir SkipDir("skip");
    const std::filesystem::path SkipFile = SkipDir.Path / "skip.aur1";
    CHECK(Save::SaveWriter::WriteFile(SkipFile, MakeMinimalGame(30u)).bOk);
    CHECK(Save::SaveWriter::WriteFile(SkipFile, MakeMinimalGame(31u)).bOk);
    std::vector<std::uint8_t> SkipBytes = ReadFileBytes(SkipFile);
    REQUIRE(SkipBytes.size() > 82);
    SkipBytes[82] ^= 0xFFu;
    REQUIRE(WriteFileBytes(SkipFile, SkipBytes));
    CHECK(Save::SaveWriter::WriteFile(SkipFile, MakeMinimalGame(32u)).bOk);

    SaveGame SkipMain;
    SaveGame SkipBackup;
    CHECK(Save::SaveReader::LoadFile(SkipFile, SkipMain, &Error));
    CHECK(Save::SaveReader::LoadFile(Save::BackupPath(SkipFile, 1), SkipBackup, &Error));
    CHECK_EQ(SkipMain.Player.Flags, 32u);
    CHECK_EQ(SkipBackup.Player.Flags, 30u);

    // 主文件缺失时 LoadWithBackup 直接使用 bak1。
    TempDir MissingDir("missing");
    const std::filesystem::path MissingFile = MissingDir.Path / "missing.aur1";
    CHECK(Save::SaveWriter::WriteFile(MissingFile, MakeMinimalGame(50u)).bOk);
    CHECK(Save::SaveWriter::WriteFile(MissingFile, MakeMinimalGame(51u)).bOk);
    REQUIRE(std::filesystem::remove(MissingFile));
    SaveGame MissingLoaded;
    Save::SaveLoadReport MissingReport;
    CHECK(Save::SaveReader::LoadWithBackup(MissingFile, MissingLoaded, &MissingReport));
    CHECK(MissingReport.bUsedBackup);
    CHECK_EQ(MissingReport.BackupIndex, 1);
    CHECK_EQ(MissingLoaded.Player.Flags, 50u);
}

// ---------------------------------------------------------------------------
// v1 → v2 迁移
// ---------------------------------------------------------------------------

TEST("save.migration_v1_to_v2")
{
    TempDir Dir("migration");
    const std::filesystem::path File = Dir.Path / "legacy-v1.aur1";

    BuiltGame Built = BuildRepresentativeGame();
    SaveGame Legacy = Built.Game;
    Legacy.Meta.SaveName = "legacy-v1";
    // v1 没有这些字段：把源状态调成迁移后的值，便于校验和对比。
    Legacy.World.Stats.CommandsApplied = 0;
    Legacy.World.Stats.CommandsRejected = 0;
    for (Machine& Entity : Legacy.World.Machines)
    {
        if (Entity.bAlive)
        {
            Entity.SwingProgress = 0;
            Entity.bFuelActive = false;
        }
    }
    Legacy.Player = PlayerSave{};
    Legacy.Player.TileX = -12;
    Legacy.Player.TileY = 34;
    Legacy.Player.SlotCount = 2;
    Legacy.Player.Slots[0] = ItemStack{Item("magnetite_ore"), 10};
    Legacy.Player.Slots[1] = ItemStack{Item("coal"), 20};

    std::string Error;
    CHECK(Save::Migration::WriteLegacyV1File(File, Legacy, &Error));
    if (!Error.empty())
    {
        std::printf("    v1 write error: %s\n", Error.c_str());
        return;
    }

    SaveGame Loaded;
    Save::SaveLoadReport Report;
    CHECK(Save::SaveReader::LoadFile(File, Loaded, &Error, &Report));
    if (!Error.empty())
    {
        std::printf("    v1 load error: %s\n", Error.c_str());
        return;
    }
    CHECK_EQ(Report.SourceSaveVersion, Save::SaveVersionV1);
    CHECK_EQ(Report.LoadedSaveVersion, Save::CurrentSaveVersion);
    CHECK(Report.bMigrated);
    CHECK_EQ(Loaded.Info.SourceSaveVersion, Save::SaveVersionV1);
    CHECK_EQ(Loaded.Info.SaveVersion, Save::CurrentSaveVersion);
    CHECK_EQ(Loaded.Info.SimApiVersion, Sim::SimApiVersion);
    CHECK_EQ(Loaded.Info.WorldGenVersion, 0u);
    CHECK(Loaded.Info.bMigrated);

    // v1 缺失字段按迁移约定补默认值。
    CHECK_EQ(Loaded.Player.Health, Save::MaxPlayerHealth);
    CHECK_EQ(Loaded.Player.Power, Save::MaxPlayerPower);
    CHECK_EQ(Loaded.Player.SubTileXMilli, 0);
    CHECK_EQ(Loaded.Player.SubTileYMilli, 0);
    CHECK_EQ(Loaded.Player.YawDegrees, 0);
    CHECK_EQ(Loaded.Player.Flags, 0u);
    CHECK_EQ(Loaded.Player.SlotCount, 2);
    CHECK_EQ(Loaded.Player.Slots[0].ItemId, Item("magnetite_ore"));
    CHECK_EQ(Loaded.Player.Slots[0].Count, 10);
    CHECK_EQ(Loaded.Player.Slots[1].ItemId, Item("coal"));
    CHECK_EQ(Loaded.Player.Slots[1].Count, 20);

    for (const Machine& Entity : Loaded.World.Machines)
    {
        if (Entity.bAlive)
        {
            CHECK(!Entity.bFuelActive);
            CHECK_EQ(Entity.SwingProgress, 0);
        }
    }
    CHECK_EQ(Loaded.World.Stats.CommandsApplied, 0u);
    CHECK_EQ(Loaded.World.Stats.CommandsRejected, 0u);

    // S13.3：v1 迁移链现在是 v1 -> v2 -> v3，旧 Belt 会被映射成管道节点。
    // S26：v1 头没有 WorldGenVersion（迁移补 0）→ 读档时走「地表重建」：区块差分丢弃、
    // 机器/管道按坐标重投影（新地表为海洋/越界者丢弃）。参考世界也走同一条链 + 同一次
    // 地表重建（确定性），再比校验和。
    CHECK(Report.bTerrainRebuilt);
    CHECK(!Report.TerrainRebuildMessage.empty());
    CHECK_EQ(Loaded.Info.TerrainRebuildFromWorldGenVersion, 0u);
    CHECK(Loaded.World.Belts.empty());
    SaveGame ReferenceGame = Legacy;
    ReferenceGame.Info.SourceSaveVersion = Save::SaveVersionV1;
    REQUIRE(Save::Migration::Migrate(ReferenceGame, Save::SaveVersionV1,
                                     Save::CurrentSaveVersion, &Error));
    Save::Migration::RebuildTerrainForWorldGen(ReferenceGame, 0u, Save::CurrentWorldGenVersion);
    SimWorld Reference;
    SimWorld Migrated;
    const char* SimError = nullptr;
    REQUIRE(Reference.ApplySnapshot(ReferenceGame.World, &SimError));
    REQUIRE(Migrated.ApplySnapshot(Loaded.World, &SimError));
    CHECK_EQ(Migrated.Checksum(), Reference.Checksum());

    // S26：旧档的地块改动全部丢弃（地表按 v3 重建），区块记录本身保留。
    CHECK_EQ(Loaded.Chunks.size(), Legacy.Chunks.size());
    for (const Save::ChunkSave& Chunk : Loaded.Chunks)
    {
        CHECK(Chunk.Terrain.Empty());
    }
    CHECK_EQ(Loaded.Info.DroppedMachines, static_cast<std::uint32_t>(0));
    std::uint32_t AliveMachines = 0;
    for (const Machine& Entity : Loaded.World.Machines)
    {
        if (Entity.bAlive)
        {
            ++AliveMachines;
        }
    }
    CHECK_EQ(Loaded.Info.ReprojectedMachines, AliveMachines);

    // 只允许向上迁移。
    SaveGame Downgrade = Loaded;
    CHECK(!Save::Migration::Migrate(Downgrade, Save::CurrentSaveVersion, Save::SaveVersionV1,
                                    &Error));
    CHECK(!Error.empty());
}

TEST("save.rejects_future_and_truncated")
{
    TempDir Dir("reject");
    const std::filesystem::path File = Dir.Path / "future.aur1";
    CHECK(Save::SaveWriter::WriteFile(File, MakeMinimalGame(40u)).bOk);

    std::vector<std::uint8_t> Bytes = ReadFileBytes(File);
    REQUIRE(Bytes.size() > Save::Binary::HeaderSizeV2);
    // 把版本改成 99，并重算文件头 CRC（前 52 字节）。
    Bytes[4] = 99;
    Bytes[5] = 0;
    const std::uint32_t HeaderCrc =
        Save::Crc32::Compute(std::span<const std::uint8_t>(Bytes).first(Save::Binary::HeaderSizeV2 - 4));
    Bytes[Save::Binary::HeaderSizeV2 - 4] = static_cast<std::uint8_t>(HeaderCrc & 0xFFu);
    Bytes[Save::Binary::HeaderSizeV2 - 3] = static_cast<std::uint8_t>((HeaderCrc >> 8) & 0xFFu);
    Bytes[Save::Binary::HeaderSizeV2 - 2] = static_cast<std::uint8_t>((HeaderCrc >> 16) & 0xFFu);
    Bytes[Save::Binary::HeaderSizeV2 - 1] = static_cast<std::uint8_t>((HeaderCrc >> 24) & 0xFFu);
    const std::filesystem::path FutureFile = Dir.Path / "future-bad.aur1";
    REQUIRE(WriteFileBytes(FutureFile, Bytes));

    SaveGame Ignored;
    std::string Error;
    CHECK(!Save::SaveReader::LoadFile(FutureFile, Ignored, &Error));
    CHECK(!Error.empty());
    CHECK(Error.find("99") != std::string::npos);

    // 截断文件。
    std::vector<std::uint8_t> Short = ReadFileBytes(File);
    Short.resize(12);
    const std::filesystem::path ShortFile = Dir.Path / "short.aur1";
    REQUIRE(WriteFileBytes(ShortFile, Short));
    CHECK(!Save::SaveReader::LoadFile(ShortFile, Ignored, &Error));
    CHECK(!Error.empty());

    // 文件头 CRC 坏。
    std::vector<std::uint8_t> BadHeader = ReadFileBytes(File);
    REQUIRE(BadHeader.size() > 8);
    BadHeader[8] ^= 0xFFu;
    const std::filesystem::path BadHeaderFile = Dir.Path / "bad-header.aur1";
    REQUIRE(WriteFileBytes(BadHeaderFile, BadHeader));
    CHECK(!Save::SaveReader::LoadFile(BadHeaderFile, Ignored, &Error));
    CHECK(!Error.empty());
}

// ---------------------------------------------------------------------------
// 100 区块体积/耗时基准
// ---------------------------------------------------------------------------

BENCH("save")
{
    TempDir Dir("bench");
    const std::filesystem::path File = Dir.Path / "bench.aur1";

    const auto SetupStart = std::chrono::steady_clock::now();

    SimWorld World(20261116u);
    World.Enqueue(SimCommand::BuildMachine(0, 0, Def("generator")));
    World.Enqueue(SimCommand::BuildMachine(4, 0, Def("furnace"), 0, Recipe("iron_ingot")));
    World.Enqueue(SimCommand::BuildMachine(7, 0, Def("assembler"), 0, Recipe("iron_plate")));
    World.Enqueue(SimCommand::BuildMachine(11, 0, Def("lab")));
    World.Enqueue(SimCommand::BuildMachine(6, 0, Def("inserter"), 1));

    // 1000 台机器：700 组装机 + 240 发电机 + 60 电线杆（与 S3 基准同布局）。
    constexpr std::int32_t AssemblerColumns = 25;
    constexpr std::int32_t AssemblerRows = 28;
    constexpr std::int32_t GeneratorColumns = 20;
    constexpr std::int32_t GeneratorRows = 12;
    constexpr std::int32_t GeneratorBlockY = AssemblerRows * 3;
    for (std::int32_t Index = 0; Index < AssemblerColumns * AssemblerRows; ++Index)
    {
        const std::int32_t X = 10000 + (Index % AssemblerColumns) * 3;
        const std::int32_t Y = (Index / AssemblerColumns) * 3;
        World.Enqueue(SimCommand::BuildMachine(X, Y, Def("assembler"), 0, Recipe("iron_plate")));
    }
    for (std::int32_t Index = 0; Index < GeneratorColumns * GeneratorRows; ++Index)
    {
        const std::int32_t X = 10000 + (Index % GeneratorColumns) * 3;
        const std::int32_t Y = GeneratorBlockY + (Index / GeneratorColumns) * 2;
        World.Enqueue(SimCommand::BuildMachine(X, Y, Def("generator")));
    }
    for (std::int32_t Index = 0; Index < 60; ++Index)
    {
        World.Enqueue(
            SimCommand::BuildMachine(10000 + GeneratorColumns * 3 + Index, GeneratorBlockY,
                                     Def("power_pole")));
    }

    const std::vector<RingTile> Tiles = BuildRingTiles(World, 50000, 0, 502, 500, 1);
    for (std::size_t Index = 0; Index < Tiles.size(); ++Index)
    {
        World.Enqueue(SimCommand::SeedBeltItem(Tiles[Index].X, Tiles[Index].Y, Item("iron_ingot"), 0));
        World.Enqueue(SimCommand::SeedBeltItem(Tiles[Index].X, Tiles[Index].Y, Item("iron_ingot"), 250));
        if (Index < 1000)
        {
            World.Enqueue(
                SimCommand::SeedBeltItem(Tiles[Index].X, Tiles[Index].Y, Item("iron_ingot"), 500));
        }
    }
    for (std::int32_t Index = 0; Index < AssemblerColumns * AssemblerRows; ++Index)
    {
        const std::int32_t X = 10000 + (Index % AssemblerColumns) * 3;
        const std::int32_t Y = (Index / AssemblerColumns) * 3;
        World.Enqueue(SimCommand::InsertItems(X, Y, Item("iron_ingot"), 500));
    }
    for (std::int32_t Index = 0; Index < GeneratorColumns * GeneratorRows; ++Index)
    {
        const std::int32_t X = 10000 + (Index % GeneratorColumns) * 3;
        const std::int32_t Y = GeneratorBlockY + (Index / GeneratorColumns) * 2;
        World.Enqueue(SimCommand::InsertItems(X, Y, Item("coal"), 100));
    }
    World.Step();

    SaveGame Game;
    Game.World = World.BuildSnapshot();
    Game.Meta.SaveName = "bench-save";
    Game.Meta.BuildName = "dev-S4-bench";
    Game.Meta.PlaytimeSeconds = 36000;
    Game.Meta.CreatedUnixSeconds = 1760000999ull;
    Game.Player = MakePlayer();

    // 100 个区块，每个 256 条稀疏差分。
    for (std::int32_t ChunkIndex = 0; ChunkIndex < 100; ++ChunkIndex)
    {
        Save::ChunkSave Chunk;
        Chunk.Coord = WorldGen::ChunkCoord{ChunkIndex % 10, ChunkIndex / 10};
        for (std::int32_t Edit = 0; Edit < 256; ++Edit)
        {
            Chunk.Terrain.Set(static_cast<std::uint16_t>(Edit * 16),
                              static_cast<std::uint8_t>((Edit % 254) + 1));
        }
        Game.Chunks.push_back(std::move(Chunk));
    }

    const auto SetupEnd = std::chrono::steady_clock::now();
    const double SetupMs = std::chrono::duration<double, std::milli>(SetupEnd - SetupStart).count();

    std::string Error;
    REQUIRE(Save::SaveWriter::Validate(Game, &Error));
    if (!Error.empty())
    {
        std::printf("[save] bench validate error: %s\n", Error.c_str());
        return;
    }

    REQUIRE(World.GetStats().MachineCount == 1005u);
    REQUIRE(World.GetStats().BeltCount == 2000u);
    REQUIRE(World.GetStats().BeltItemCount == 5000u);

    const auto WriteStart = std::chrono::steady_clock::now();
    const Save::SaveIoResult FirstWrite = Save::SaveWriter::WriteFile(File, Game);
    const auto WriteEnd = std::chrono::steady_clock::now();
    REQUIRE(FirstWrite.bOk);
    const double FirstWriteMs =
        std::chrono::duration<double, std::milli>(WriteEnd - WriteStart).count();

    // 第二次写：已有主文件，会验证 + 轮转 + 原子替换。
    const auto RotateStart = std::chrono::steady_clock::now();
    const Save::SaveIoResult SecondWrite = Save::SaveWriter::WriteFile(File, Game);
    const auto RotateEnd = std::chrono::steady_clock::now();
    REQUIRE(SecondWrite.bOk);
    const double SecondWriteMs =
        std::chrono::duration<double, std::milli>(RotateEnd - RotateStart).count();

    SaveGame Loaded;
    Save::SaveLoadReport Report;
    const auto ReadStart = std::chrono::steady_clock::now();
    const bool bLoaded = Save::SaveReader::LoadFile(File, Loaded, &Error, &Report);
    const auto ReadEnd = std::chrono::steady_clock::now();
    REQUIRE(bLoaded);
    REQUIRE(Error.empty());
    const double ReadMs = std::chrono::duration<double, std::milli>(ReadEnd - ReadStart).count();

    SimWorld Restored;
    const char* SimError = nullptr;
    REQUIRE(Restored.ApplySnapshot(Loaded.World, &SimError));
    REQUIRE(Restored.Checksum() == World.Checksum());

    const double FileBytes = static_cast<double>(FirstWrite.FileBytes);
    const double ChunkCount = 100.0;
    const double WriteMbps = FileBytes / (1024.0 * 1024.0) / (FirstWriteMs / 1000.0);
    const double ReadMbps = FileBytes / (1024.0 * 1024.0) / (ReadMs / 1000.0);

    std::printf(
        "[save] bench setup: 100 chunks (256 edits each), %u machines, %u belt tiles, %u items, "
        "%u player slots, %.1f ms build\n",
        static_cast<unsigned>(World.GetStats().MachineCount),
        static_cast<unsigned>(World.GetStats().BeltCount),
        static_cast<unsigned>(World.GetStats().BeltItemCount), Save::MaxPlayerSlots, SetupMs);
    std::printf(
        "[save] bench write: %llu bytes, %u blocks (%u RLE), raw payload %llu bytes, "
        "%.2f ms, %.3f ms/chunk, %.1f MB/s, %u machines/%u belts/%u chunks\n",
        static_cast<unsigned long long>(FirstWrite.FileBytes),
        static_cast<unsigned>(FirstWrite.Blocks), static_cast<unsigned>(FirstWrite.RleBlocks),
        static_cast<unsigned long long>(FirstWrite.UncompressedPayloadBytes), FirstWriteMs,
        FirstWriteMs / ChunkCount, WriteMbps, static_cast<unsigned>(FirstWrite.MachineRecords),
        static_cast<unsigned>(FirstWrite.BeltRecords),
        static_cast<unsigned>(FirstWrite.ChunkRecords));
    std::printf(
        "[save] bench write+rotate: %.2f ms (verify old + 3 backups + atomic replace), "
        "file %.2f KiB\n",
        SecondWriteMs, FileBytes / 1024.0);
    std::printf(
        "[save] bench read: %.2f ms, %.3f ms/chunk, %.1f MB/s, %u blocks, migrate=%s, "
        "checksum %016llx\n",
        ReadMs, ReadMs / ChunkCount, ReadMbps, static_cast<unsigned>(Report.Io.Blocks),
        Report.bMigrated ? "yes" : "no",
        static_cast<unsigned long long>(Restored.Checksum()));
}

// ---------------------------------------------------------------------------
// S13.3 管道存档
// ---------------------------------------------------------------------------

namespace
{

/// v2 旧格式（只有 Belt 块）的写档工具：World 块不含 PipeTransfers、无 Pipes 块。
Save::SaveIoResult WriteLegacyV2(const std::filesystem::path& Path, const SaveGame& Game)
{
    SaveWriteOptions Options;
    Options.bRotateBackups = false;
    Options.bWriteLegacyV2 = true;
    return SaveWriter::WriteFile(Path, Game, Options);
}

} // namespace

TEST("save.migration_v2_belts_to_pipes")
{
    TempDir Dir("migrate-v2");
    const std::filesystem::path File = Dir.Path / "legacy-v2.aur1";

    // 一个带 3 档传送带 + 机器/科技/统计的 v2 世界。
    SimWorld Source(9133u);
    Source.Enqueue(SimCommand::BuildMachine(0, 0, Def("generator")));
    Source.Enqueue(SimCommand::BuildMachine(4, 0, Def("furnace"), 0, Recipe("iron_ingot")));
    Source.Enqueue(SimCommand::BuildBelt(10, 0, 1, 1));
    Source.Enqueue(SimCommand::BuildBelt(11, 0, 2, 1));
    Source.Enqueue(SimCommand::BuildBelt(12, 0, 3, 1));
    Source.Enqueue(SimCommand::BuildBelt(15, 0, 1, 2));
    Source.Enqueue(SimCommand::InsertItems(0, 0, Item("coal"), 20));
    Source.Enqueue(SimCommand::InsertItems(4, 0, Item("magnetite_ore"), 20));
    Source.Enqueue(SimCommand::SeedBeltItem(10, 0, Item("iron_plate"), 0));
    Source.Enqueue(SimCommand::SeedBeltItem(11, 0, Item("copper_plate"), 250));
    Source.Enqueue(SimCommand::SeedBeltItem(15, 0, Item("steel_plate"), 0));
    Source.Step();
    for (int Tick = 0; Tick < 5; ++Tick)
    {
        Source.Step();
    }
    const Sim::WorldSnapshot Snapshot = Source.BuildSnapshot();
    REQUIRE(Snapshot.SimApiVersion == Sim::SimApiVersion);

    SaveGame Game;
    Game.World = Snapshot;
    Game.Meta.SaveName = "legacy-v2";
    Game.Meta.BuildName = "S13.3-migration";
    Game.Player.SlotCount = 0;

    const Save::SaveIoResult Write = WriteLegacyV2(File, Game);
    CHECK(Write.bOk);
    if (!Write.bOk)
    {
        std::printf("    legacy v2 write error: %s\n", Write.Error.c_str());
        return;
    }

    SaveGame Loaded;
    Save::SaveLoadReport Report;
    std::string Error;
    REQUIRE(SaveReader::LoadFile(File, Loaded, &Error, &Report));
    if (!Error.empty())
    {
        std::printf("    legacy v2 load error: %s\n", Error.c_str());
        return;
    }
    CHECK_EQ(Report.SourceSaveVersion, Save::SaveVersionV2);
    CHECK_EQ(Report.LoadedSaveVersion, Save::CurrentSaveVersion);
    CHECK(Report.bMigrated);
    CHECK_EQ(Loaded.Info.SimApiVersion, Sim::SimApiVersion);
    CHECK(Loaded.Info.bMigrated);

    // 旧 Belt 块 → 等效管道：1:1 映射位置/朝向/tier，件数搬进节点缓冲。
    std::vector<const Sim::Belt*> AliveBelts;
    for (const Sim::Belt& Belt : Snapshot.Belts)
    {
        if (Belt.bAlive)
        {
            AliveBelts.push_back(&Belt);
        }
    }
    CHECK(Loaded.World.Belts.empty());
    CHECK_EQ(Loaded.World.Pipes.size(), AliveBelts.size());
    for (std::size_t Index = 0; Index < AliveBelts.size() && Index < Loaded.World.Pipes.size();
         ++Index)
    {
        const Sim::Belt& Belt = *AliveBelts[Index];
        const Sim::PipeNode& Pipe = Loaded.World.Pipes[Index];
        CHECK_EQ(Pipe.X, Belt.X);
        CHECK_EQ(Pipe.Y, Belt.Y);
        CHECK_EQ(static_cast<int>(Pipe.Rotation), static_cast<int>(Belt.Direction));
        CHECK_EQ(static_cast<int>(Pipe.Tier), static_cast<int>(Belt.Tier));
        CHECK_EQ(Pipe.DefId, Def(Belt.Tier == 1 ? "pipe_t1" : (Belt.Tier == 2 ? "pipe_t2" : "pipe_t3")));
        CHECK_EQ(static_cast<int>(Pipe.Count), static_cast<int>(Belt.Count));
    }

    // 迁移后的快照必须能进 SimWorld，且运行一步不崩、管道统计出现。
    SimWorld Migrated;
    const char* SimError = nullptr;
    REQUIRE(Migrated.ApplySnapshot(Loaded.World, &SimError));
    CHECK(Migrated.GetStats().PipeCount == static_cast<std::uint32_t>(AliveBelts.size()));
    CHECK(Migrated.GetStats().PipeItemCount > 0u);
    Migrated.Step();
    CHECK(Migrated.GetStats().PipeCount == static_cast<std::uint32_t>(AliveBelts.size()));
    printf("  save.migration_v2: belts=%zu -> pipes=%u items=%u transfers=%llu\n",
           AliveBelts.size(), Migrated.GetStats().PipeCount,
           Migrated.GetStats().PipeItemCount,
           static_cast<unsigned long long>(Migrated.GetStats().PipeTransfers));
}

TEST("save.pipe_roundtrip")
{
    TempDir Dir("pipe-roundtrip");
    const std::filesystem::path File = Dir.Path / "pipes.aur1";

    SimWorld Source(9207u);
    Source.Enqueue(SimCommand::BuildMachine(0, 0, Def("chest")));
    Source.Enqueue(SimCommand::BuildMachine(1, 0, Def("inserter"), 1));
    // 机械臂要电：发电机 + 电线杆 + 燃料。
    Source.Enqueue(SimCommand::BuildMachine(0, 3, Def("generator")));
    Source.Enqueue(SimCommand::BuildMachine(4, 3, Def("power_pole")));
    Source.Enqueue(SimCommand::InsertItems(0, 3, Item("coal"), 40));
    // 管道链 + 泵 + 一个朝机器的接口节点。
    for (std::int32_t X = 2; X < 8; ++X)
    {
        Source.Enqueue(SimCommand::BuildPipe(X, 0, Def("pipe_t1"), 1));
    }
    Source.Enqueue(SimCommand::BuildPipe(4, 1, Def("pipe_pump"), 0));
    Source.Enqueue(SimCommand::BuildMachine(9, 0, Def("furnace"), 0, Recipe("iron_ingot")));
    Source.Enqueue(SimCommand::BuildPipe(8, 0, Def("pipe_t2"), 1)); // 1×1，不会和 2×2 熔炉重叠
    Source.Enqueue(SimCommand::InsertItems(0, 0, Item("iron_plate"), 12));
    Source.Step();
    for (int Tick = 0; Tick < 60; ++Tick)
    {
        Source.Step();
    }
    const Sim::WorldSnapshot Expected = Source.BuildSnapshot();
    REQUIRE(!Expected.Pipes.empty());
    REQUIRE(Expected.Stats.PipeTransfers > 0u);
    REQUIRE(Expected.Stats.PipeItemCount > 0u);

    SaveGame Game;
    Game.World = Expected;
    Game.Meta.SaveName = "pipes";
    Game.Meta.BuildName = "S13.3";
    Game.Player.SlotCount = 0;
    const Save::SaveIoResult Write = SaveWriter::WriteFile(File, Game, SaveWriteOptions{});
    CHECK(Write.bOk);
    CHECK(Write.PipeRecords > 0u);
    if (!Write.bOk)
    {
        std::printf("    pipe write error: %s\n", Write.Error.c_str());
        return;
    }

    SaveGame Loaded;
    Save::SaveLoadReport Report;
    std::string Error;
    REQUIRE(SaveReader::LoadFile(File, Loaded, &Error, &Report));
    CHECK_EQ(Report.SourceSaveVersion, Save::CurrentSaveVersion);
    CHECK(!Report.bMigrated);
    CHECK_EQ(Report.Io.PipeRecords, Write.PipeRecords);
    CHECK_EQ(Loaded.World.Pipes.size(), Expected.Pipes.size());
    CHECK_EQ(Loaded.World.PipeEdges.size(), Expected.PipeEdges.size());
    for (std::size_t Index = 0; Index < Expected.Pipes.size(); ++Index)
    {
        const Sim::PipeNode& Left = Loaded.World.Pipes[Index];
        const Sim::PipeNode& Right = Expected.Pipes[Index];
        CHECK_EQ(Left.bAlive, Right.bAlive);
        CHECK_EQ(Left.DefId, Right.DefId);
        CHECK_EQ(Left.X, Right.X);
        CHECK_EQ(Left.Y, Right.Y);
        CHECK_EQ(static_cast<int>(Left.Rotation), static_cast<int>(Right.Rotation));
        CHECK_EQ(static_cast<int>(Left.Count), static_cast<int>(Right.Count));
        CHECK_EQ(Left.ItemId, Right.ItemId);
    }

    SimWorld Restored(9207u);
    const char* SimError = nullptr;
    REQUIRE(Restored.ApplySnapshot(Loaded.World, &SimError));
    CHECK_EQ(Restored.Checksum(), Source.Checksum());
    CHECK_EQ(Restored.GetStats().PipeCount, Source.GetStats().PipeCount);
    CHECK_EQ(Restored.GetStats().PipeItemCount, Source.GetStats().PipeItemCount);
    CHECK_EQ(Restored.GetStats().PipeTransfers, Source.GetStats().PipeTransfers);
    printf("  save.pipe_roundtrip: %u pipes, %u items, %llu transfers, checksum=%llx\n",
           Restored.GetStats().PipeCount, Restored.GetStats().PipeItemCount,
           static_cast<unsigned long long>(Restored.GetStats().PipeTransfers),
           static_cast<unsigned long long>(Restored.Checksum()));
}