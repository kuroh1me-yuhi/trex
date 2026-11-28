// world - C1「地形可编辑核心」测试：编辑覆盖层 + 生成器集成 + 存档块 + 流式加载 + 性能。
//
// 覆盖：
//   1. 存储：覆盖生效/清除恢复/负坐标/幂等/版本号/chunk 上限；
//   2. 压平矩形：同 chunk / 跨 chunk / 负坐标 / 逆序角点 / 幂等 / 超大面积拒绝；
//   3. 生成器：无编辑时与基线**逐位一致**；编辑命中返覆盖值；清除后回到基线；
//      GenerateChunk / SampleTile 一致；编辑**不**使侵蚀宏块缓存失效；
//   4. 确定性：同 seed 同编辑序列 → 逐位一致；
//   5. 存档：写读往返逐格一致；1000 个编辑格的实测字节数；v4 旧档读入无编辑、不重建；
//      v8 档读入不重建；损坏/越界编辑被拒绝（不崩）；
//   6. 流式加载：加载→编辑→卸载→再加载（先写回再读）；未加载块无编辑、不占内存；
//      UnloadAround 释放窗口外块；跨 4 块压平在部分加载时行为确定；
//   7. 性能：SampleHeightCm 命中（含编辑）≤ 1.3 µs。
#include "TestMain.h"

#include "FactorySave/Core/SaveBinary.h"
#include "FactorySave/Core/SaveReader.h"
#include "FactorySave/Core/SaveWriter.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/TerrainEditStore.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace
{

using namespace World;
using namespace World::WorldGen;
namespace Save = World::Save;

constexpr std::uint32_t C1Seed = 20251201u;

// ---------------------------------------------------------------------------
// 工具
// ---------------------------------------------------------------------------

struct CTempDir
{
    std::filesystem::path Path;

    explicit CTempDir(const std::string& Name)
    {
        static int Counter = 0;
        Path = std::filesystem::current_path() / "c1_test_tmp" /
               (Name + "_" + std::to_string(++Counter));
        std::error_code Error;
        std::filesystem::remove_all(Path, Error);
        std::filesystem::create_directories(Path, Error);
    }

    ~CTempDir()
    {
        std::error_code Error;
        std::filesystem::remove_all(Path, Error);
    }

    CTempDir(const CTempDir&) = delete;
    CTempDir& operator=(const CTempDir&) = delete;
};

std::vector<std::uint8_t> ReadFileBytes(const std::filesystem::path& File)
{
    std::ifstream In(File, std::ios::binary);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(In),
                                     std::istreambuf_iterator<char>());
}

bool WriteFileBytes(const std::filesystem::path& File, std::span<const std::uint8_t> Bytes)
{
    std::ofstream Out(File, std::ios::binary | std::ios::trunc);
    if (!Out)
    {
        return false;
    }
    Out.write(reinterpret_cast<const char*>(Bytes.data()),
              static_cast<std::streamsize>(Bytes.size()));
    return Out.good();
}

/// 最小可写存档（没有机器/管道/太空内容）：只要能把 TerrainEdits 块写出去。
Save::SaveGame MakeMinimalGame(std::uint32_t Marker)
{
    Sim::SimWorld World(1000u + Marker);
    Save::SaveGame Game;
    Game.World = World.BuildSnapshot();
    Game.World.Tick = Marker;
    Game.Meta.SaveName = "c1-" + std::to_string(Marker);
    Game.Meta.BuildName = "dev-C1-tests";
    Game.Meta.PlaytimeSeconds = Marker * 10u;
    Game.Meta.CreatedUnixSeconds = 1760000000ull + Marker;
    Game.Player.SlotCount = 0;
    return Game;
}

/// 内存里的编辑块后端（模拟「存档索引」）：LoadChunk/SaveChunk 都是纯内存拷贝。
class FMemoryChunkStorage final : public ITerrainEditChunkStorage
{
public:
    std::map<ChunkCoord, std::vector<TerrainEdit>, ChunkCoordLess> Archive;
    std::int32_t LoadCalls = 0;
    std::int32_t SaveCalls = 0;
    bool bDeferNextLoad = false;
    bool bFailSave = false;
    /// 这些块永远返回 Deferred（模拟「慢盘 + 异步加载中」）。
    std::vector<ChunkCoord> AlwaysDefer;

    bool IsDeferred(ChunkCoord Coord) const
    {
        for (const ChunkCoord& Deferred : AlwaysDefer)
        {
            if (Deferred == Coord)
            {
                return true;
            }
        }
        return false;
    }

    EC1ChunkLoad LoadChunk(ChunkCoord Coord, std::vector<TerrainEdit>& OutEdits) override
    {
        ++LoadCalls;
        if (IsDeferred(Coord))
        {
            return EC1ChunkLoad::Deferred;
        }
        if (bDeferNextLoad)
        {
            bDeferNextLoad = false;
            return EC1ChunkLoad::Deferred;
        }
        OutEdits.clear();
        const auto It = Archive.find(Coord);
        if (It != Archive.end())
        {
            OutEdits = It->second;
        }
        return EC1ChunkLoad::Loaded;
    }

    void RequestAsyncLoad(ChunkCoord Coord) override
    {
        AsyncRequests.push_back(Coord);
    }

    bool SaveChunk(ChunkCoord Coord, std::span<const TerrainEdit> Edits) override
    {
        ++SaveCalls;
        if (bFailSave)
        {
            return false;
        }
        if (Edits.empty())
        {
            Archive.erase(Coord);
            return true;
        }
        Archive[Coord].assign(Edits.begin(), Edits.end());
        return true;
    }

    std::vector<ChunkCoord> AsyncRequests;
};

/// 把编辑层装进存档结构（= 游戏层保存前做的事）。
Save::TerrainEditsSave CaptureEdits(const TerrainEditStore& Store)
{
    return Save::TerrainEditsSave::FromStore(Store);
}

/// 采样一片地块，返回高度向量（用于逐位比较）。
std::vector<std::int16_t> SampleGrid(const TerrainGenerator& Terrain, std::int32_t BaseX,
                                     std::int32_t BaseY, std::int32_t Width, std::int32_t Height)
{
    std::vector<std::int16_t> Out;
    Out.reserve(static_cast<std::size_t>(Width) * Height);
    for (std::int32_t Y = 0; Y < Height; ++Y)
    {
        for (std::int32_t X = 0; X < Width; ++X)
        {
            Out.push_back(Terrain.SampleHeightCm(BaseX + X, BaseY + Y));
        }
    }
    return Out;
}

} // namespace

// ---------------------------------------------------------------------------
// 1. 存储基础
// ---------------------------------------------------------------------------

TEST("world.c1_store_basic")
{
    TerrainEditStore Store;
    CHECK(Store.IsEmpty());
    CHECK_EQ(Store.EditedTileCount(), 0);
    CHECK_EQ(Store.GetEditEpoch(), 0u);

    // 没编辑 → TryGetEdit 为 false，且不动输出。
    std::int16_t Out = -12345;
    CHECK(!Store.TryGetEdit(0, 0, Out));
    CHECK_EQ(Out, static_cast<std::int16_t>(-12345));

    // 写入 → 命中。
    CHECK(Store.SetTileHeight(5, 7, 1234));
    Out = 0;
    CHECK(Store.TryGetEdit(5, 7, Out));
    CHECK_EQ(Out, static_cast<std::int16_t>(1234));
    CHECK(Store.IsTileEdited(5, 7));
    CHECK(!Store.IsTileEdited(6, 7));
    CHECK_EQ(Store.EditedTileCount(), 1);
    CHECK_EQ(Store.EditedChunkCount(), 1);
    CHECK(Store.GetEditEpoch() > 0u);

    // 写同一个值 → 不算变化（幂等），epoch 不变。
    const std::uint64_t EpochAfterFirst = Store.GetEditEpoch();
    CHECK(!Store.SetTileHeight(5, 7, 1234));
    CHECK_EQ(Store.GetEditEpoch(), EpochAfterFirst);

    // 写不同值 → 变化。
    CHECK(Store.SetTileHeight(5, 7, -400));
    CHECK_EQ(Store.SampleEditedHeight(5, 7), static_cast<std::int16_t>(-400));

    // 负坐标（负 chunk）也要落格正确：-1 与 -64 - 1 分属不同 chunk。
    CHECK(Store.SetTileHeight(-1, -1, 777));
    CHECK(Store.IsTileEdited(-1, -1));
    CHECK(!Store.IsTileEdited(-65, -1));
    CHECK(Store.SetTileHeight(-65, -1, 888));
    CHECK_EQ(Store.SampleEditedHeight(-1, -1), static_cast<std::int16_t>(777));
    CHECK_EQ(Store.SampleEditedHeight(-65, -1), static_cast<std::int16_t>(888));

    // 局部下标必须落在正确的 chunk 内：世界 (-1,-1) = chunk(\-1,-1) 的局部 (63,63)。
    const ChunkCoord NegChunk = WorldTileToChunk(-1, -1);
    CHECK_EQ(NegChunk.X, -1);
    CHECK_EQ(NegChunk.Y, -1);
    const FChunkTerrainEdits* Chunk = Store.GetChunkEdits(NegChunk);
    REQUIRE(Chunk != nullptr);
    CHECK(Chunk->Tiles.count(LocalTileIndex(63, 63)) == 1u);
    CHECK_EQ(Store.GetEditedChunkVersion(NegChunk) > 0u, true);

    // 清除单格 → 恢复「没编辑」。
    CHECK(Store.ClearTileHeight(5, 7));
    CHECK(!Store.IsTileEdited(5, 7));
    CHECK(!Store.ClearTileHeight(5, 7)); // 再清不算变化

    // 清除整块（注意 -65 在 chunk(-2,-1)，是**另一块**）。
    CHECK(!Store.IsTileEdited(-65, -1) == false);
    CHECK(Store.ClearChunk(NegChunk));
    CHECK(!Store.IsTileEdited(-1, -1));
    CHECK(Store.IsTileEdited(-65, -1)); // 另一块没被清
    CHECK(Store.GetChunkEdits(NegChunk) == nullptr);
    CHECK(Store.ClearChunk(WorldTileToChunk(-65, -1)));
    CHECK(!Store.IsTileEdited(-65, -1));
    CHECK_EQ(Store.EditedTileCount(), 0);
    CHECK(Store.IsEmpty());
    // 清空后版本号仍然保留（UE 需要知道这块变了）。
    CHECK(Store.GetEditedChunkVersion(NegChunk) > 0u);

    // 版本号的语义：两次改动之间版本单调变大。
    const std::uint64_t Before = Store.GetEditEpoch();
    CHECK(Store.SetTileHeight(100, 100, 50));
    const std::uint64_t VersionA = Store.GetEditedChunkVersion(WorldTileToChunk(100, 100));
    CHECK(Store.SetTileHeight(101, 100, 60));
    const std::uint64_t VersionB = Store.GetEditedChunkVersion(WorldTileToChunk(100, 100));
    CHECK(VersionB > VersionA);
    CHECK(VersionA > Before);

    // 脏块查询（未接后端时不会有脏块，见流式测试）。
    CHECK(Store.GetDirtyChunks().empty());
    Store.ClearAll();
    CHECK(Store.IsEmpty());
}

// ---------------------------------------------------------------------------
// 2. 每 chunk 上限
// ---------------------------------------------------------------------------

TEST("world.c1_chunk_limit")
{
    TerrainEditStore Store;
    const ChunkCoord Coord{0, 0};

    // 填满一个 chunk 的上限（1024 = 全块 1/4）。
    for (std::int32_t Tile = 0; Tile < MaxTerrainEditsPerChunk; ++Tile)
    {
        const std::int32_t X = Tile % ChunkSizeTiles;
        const std::int32_t Y = Tile / ChunkSizeTiles;
        REQUIRE(Store.SetTileHeight(X, Y, static_cast<std::int16_t>(Tile)));
    }
    CHECK_EQ(Store.EditedTileCount(), MaxTerrainEditsPerChunk);
    CHECK_EQ(Store.GetRejectedCount(), 0);

    // 第 1025 格（同 chunk 的新格）→ 拒绝 + 计数，但没有抛异常、没有写进去。
    CHECK(!Store.SetTileHeight(40, 40, 999));
    CHECK_EQ(Store.GetRejectedCount(), 1);
    CHECK(!Store.IsTileEdited(40, 40));
    CHECK_EQ(Store.EditedTileCount(), MaxTerrainEditsPerChunk);

    // 覆盖已有格不受上限影响。
    CHECK(Store.SetTileHeight(0, 0, 4242));
    CHECK_EQ(Store.SampleEditedHeight(0, 0), static_cast<std::int16_t>(4242));

    // 别的 chunk 仍然可以写（上限是按块算的）。
    CHECK(Store.SetTileHeight(ChunkSizeTiles, 0, 123));

    // FlattenRect 尽力而为：被拒的格子计入 OutRejected，其余写入，返回值 false。
    Store.ClearAll();
    std::int32_t Changed = -1;
    std::int32_t Rejected = -1;
    const bool bAll = Store.FlattenRect(0, 0, 40, 40, 500, &Changed, &Rejected);
    CHECK(!bAll);
    CHECK_EQ(Changed, MaxTerrainEditsPerChunk);
    CHECK_EQ(Rejected, 41 * 41 - MaxTerrainEditsPerChunk);
    CHECK(Store.GetRejectedCount() >= static_cast<std::int64_t>(Rejected));
}

// ---------------------------------------------------------------------------
// 3. 压平矩形
// ---------------------------------------------------------------------------

TEST("world.c1_flatten_rect")
{
    TerrainEditStore Store;
    std::int32_t Changed = 0;
    std::int32_t Rejected = 0;

    // 同 chunk 的 5×5。
    CHECK(Store.FlattenRect(10, 10, 14, 14, 150, &Changed, &Rejected));
    CHECK_EQ(Changed, 25);
    CHECK_EQ(Rejected, 0);
    for (std::int32_t Y = 10; Y <= 14; ++Y)
    {
        for (std::int32_t X = 10; X <= 14; ++X)
        {
            CHECK_EQ(Store.SampleEditedHeight(X, Y), static_cast<std::int16_t>(150));
        }
    }
    CHECK(!Store.IsTileEdited(9, 10));
    CHECK(!Store.IsTileEdited(15, 14));

    // 幂等：再压同一片 → 0 个变化。
    CHECK(Store.FlattenRect(10, 10, 14, 14, 150, &Changed, &Rejected));
    CHECK_EQ(Changed, 0);

    // 逆序角点也能用（内部交换）。
    CHECK(Store.FlattenRect(20, 20, 18, 18, -50, &Changed, &Rejected));
    CHECK_EQ(Changed, 9);
    CHECK_EQ(Store.SampleEditedHeight(18, 18), static_cast<std::int16_t>(-50));
    CHECK_EQ(Store.SampleEditedHeight(20, 20), static_cast<std::int16_t>(-50));
    CHECK(!Store.IsTileEdited(17, 20));

    // 跨 chunk 边界：x 60..70（chunk 0 → 1），y 30..32。
    Changed = 0;
    CHECK(Store.FlattenRect(60, 30, 70, 32, 200, &Changed, &Rejected));
    CHECK_EQ(Changed, 11 * 3);
    CHECK_EQ(Rejected, 0);
    CHECK_EQ(Store.EditedChunkCount(), 2); // (0,0) + (1,0)
    CHECK_EQ(Store.SampleEditedHeight(64, 31), static_cast<std::int16_t>(200));
    CHECK_EQ(Store.SampleEditedHeight(63, 31), static_cast<std::int16_t>(200));
    CHECK_EQ(Store.SampleEditedHeight(70, 32), static_cast<std::int16_t>(200));
    CHECK(!Store.IsTileEdited(71, 32));
    // 局部下标落在各自的 chunk 里。
    const FChunkTerrainEdits* Chunk1 = Store.GetChunkEdits(ChunkCoord{1, 0});
    REQUIRE(Chunk1 != nullptr);
    CHECK(Chunk1->Tiles.count(LocalTileIndex(0, 31)) == 1u); // 世界 x=64 → 局部 0
    CHECK(Chunk1->Tiles.count(LocalTileIndex(6, 32)) == 1u); // 世界 x=70 → 局部 6

    // 负坐标跨 chunk：x -70..-60（chunk -2 → -1），y -3..-1（chunk -1）。
    Changed = 0;
    CHECK(Store.FlattenRect(-70, -3, -60, -1, 33, &Changed, &Rejected));
    CHECK_EQ(Changed, 11 * 3);
    CHECK_EQ(Store.SampleEditedHeight(-70, -3), static_cast<std::int16_t>(33));
    CHECK_EQ(Store.SampleEditedHeight(-64, -1), static_cast<std::int16_t>(33));
    CHECK_EQ(Store.SampleEditedHeight(-60, -1), static_cast<std::int16_t>(33));
    CHECK(!Store.IsTileEdited(-71, -3));
    CHECK(!Store.IsTileEdited(-60, 0));
    const FChunkTerrainEdits* NegChunk = Store.GetChunkEdits(ChunkCoord{-2, -1});
    REQUIRE(NegChunk != nullptr);
    CHECK(NegChunk->Tiles.count(LocalTileIndex(58, 61)) == 1u); // 世界 (-70,-3) → 局部 (58,61)

    // 超大矩形（> MaxFlattenTiles）被整体拒绝，且一个格都没改。
    const std::int32_t Before = Store.EditedTileCount();
    CHECK(!Store.FlattenRect(0, 0, 300, 300, 10, &Changed, &Rejected));
    CHECK_EQ(Changed, 0);
    CHECK_EQ(Rejected, 301 * 301);
    CHECK_EQ(Store.EditedTileCount(), Before);
}

// ---------------------------------------------------------------------------
// 4. 生成器集成
// ---------------------------------------------------------------------------

TEST("world.c1_generator_overlay")
{
    const TerrainSettings Settings = [](std::uint32_t Seed)
    {
        TerrainSettings S;
        S.Seed = Seed;
        return S;
    }(C1Seed);
    TerrainGenerator Terrain(Settings);

    const std::int32_t BaseX = 0;
    const std::int32_t BaseY = 0;
    constexpr std::int32_t GridSize = 12;

    // 基线（没有任何编辑）。
    const std::vector<std::int16_t> Baseline =
        SampleGrid(Terrain, BaseX, BaseY, GridSize, GridSize);
    REQUIRE(Baseline.size() == static_cast<std::size_t>(GridSize) * GridSize);
    REQUIRE(Terrain.GetTerrainEdits().IsEmpty());

    // 记录侵蚀缓存状态：编辑之后必须**不变**（编辑是覆盖层，不触发重算）。
    const FErosionCacheStats CacheBefore = Terrain.GetErosionCacheStats();

    // 在以 (6,6) 为中心的 4×4 里压平。
    std::int32_t Changed = 0;
    std::int32_t Rejected = 0;
    CHECK(Terrain.FlattenTerrainRect(4, 4, 7, 7, 5000, &Changed, &Rejected));
    CHECK_EQ(Changed, 16);

    // 覆盖生效：矩形内每格都是 5000，矩形外仍等于基线。
    for (std::int32_t Y = 0; Y < GridSize; ++Y)
    {
        for (std::int32_t X = 0; X < GridSize; ++X)
        {
            const std::int16_t Height = Terrain.SampleHeightCm(BaseX + X, BaseY + Y);
            const bool bInside = X >= 4 && X <= 7 && Y >= 4 && Y <= 7;
            if (bInside)
            {
                CHECK_EQ(Height, static_cast<std::int16_t>(5000));
                CHECK(Terrain.IsTileEdited(BaseX + X, BaseY + Y));
            }
            else
            {
                // 未编辑的格子必须与基线**逐位一致**。
                CHECK_EQ(Height, Baseline[static_cast<std::size_t>(Y) * GridSize + X]);
                CHECK(!Terrain.IsTileEdited(BaseX + X, BaseY + Y));
            }
        }
    }

    // 侵蚀宏块缓存没有被编辑动过：构建次数不变、驻留数不减。
    const FErosionCacheStats CacheAfter = Terrain.GetErosionCacheStats();
    CHECK_EQ(CacheAfter.Builds, CacheBefore.Builds);
    CHECK(CacheAfter.Resident >= CacheBefore.Resident);

    // 版本号让 UE 知道哪个 chunk 变了。
    const ChunkCoord Chunk = WorldTileToChunk(4, 4);
    CHECK(Terrain.GetEditedChunkVersion(Chunk) > 0u);
    CHECK_EQ(Terrain.GetEditedChunkVersion(ChunkCoord{100, 100}), 0u);

    // GenerateChunk 与逐格采样一致（网格重建走的是 GenerateChunk）。
    ChunkTerrain ChunkTerrainData;
    Terrain.GenerateChunk(Chunk, ChunkTerrainData);
    for (std::int32_t Y = 0; Y < ChunkSizeTiles; ++Y)
    {
        for (std::int32_t X = 0; X < ChunkSizeTiles; ++X)
        {
            CHECK_EQ(ChunkTerrainData.GetHeight(static_cast<std::uint8_t>(X),
                                                static_cast<std::uint8_t>(Y)),
                     Terrain.SampleHeightCm(
                         static_cast<std::int64_t>(Chunk.X) * ChunkSizeTiles + X,
                         static_cast<std::int64_t>(Chunk.Y) * ChunkSizeTiles + Y));
        }
    }
    // 压平区在 chunk 内的权重/气候仍然是生成值（编辑只改高度）。
    CHECK_EQ(static_cast<std::int32_t>(ChunkTerrainData.GetHeight(5, 5)), 5000);

    // 坡度采样吃覆盖：压平区边角（7,7）与外面（8,7）之间必须有坡度。
    const FTerrainSample Sample = Terrain.SampleTile(7, 7);
    CHECK_EQ(Sample.HeightCm, static_cast<std::int16_t>(5000));
    CHECK(Sample.SlopeCmPerTile > 0);
    // 压平区内部（4,4）与 +X/+Y 邻居同高 → 坡度 0（水平 = 建造想要的）。
    CHECK_EQ(Terrain.SampleTile(4, 4).SlopeCmPerTile, 0);

    // 清除 → 逐位回到基线。
    Terrain.ClearTerrainEdits();
    const std::vector<std::int16_t> Restored =
        SampleGrid(Terrain, BaseX, BaseY, GridSize, GridSize);
    REQUIRE(Restored.size() == Baseline.size());
    for (std::size_t Index = 0; Index < Baseline.size(); ++Index)
    {
        CHECK_EQ(Restored[Index], Baseline[Index]);
    }
    CHECK(Terrain.GetTerrainEdits().IsEmpty());

    // 单格接口也一致。
    CHECK(Terrain.SetTileHeightCm(1, 1, -250));
    CHECK_EQ(Terrain.SampleHeightCm(1, 1), static_cast<std::int16_t>(-250));
    CHECK(Terrain.ClearTileHeightCm(1, 1));
    CHECK_EQ(Terrain.SampleHeightCm(1, 1), Baseline[static_cast<std::size_t>(1) * GridSize + 1]);
}

// ---------------------------------------------------------------------------
// 5. 确定性
// ---------------------------------------------------------------------------

TEST("world.c1_determinism")
{
    auto ApplySequence = [](TerrainGenerator& Terrain)
    {
        std::int32_t Changed = 0;
        Terrain.FlattenTerrainRect(-3, -3, 20, 12, 320, &Changed);
        Terrain.FlattenTerrainRect(60, 60, 75, 70, -120, &Changed);
        Terrain.SetTileHeightCm(-40, -40, 900);
        Terrain.SetTileHeightCm(200, 200, -900);
        Terrain.ClearTileHeightCm(0, 0);
        Terrain.FlattenTerrainRect(-3, -3, 5, 5, 320, &Changed);
    };

    TerrainSettings Settings;
    Settings.Seed = C1Seed;
    TerrainGenerator A(Settings);
    TerrainGenerator B(Settings);
    ApplySequence(A);
    ApplySequence(B);

    CHECK_EQ(A.GetTerrainEdits().EditedTileCount(), B.GetTerrainEdits().EditedTileCount());
    CHECK_EQ(A.GetTerrainEdits().GetEditEpoch(), B.GetTerrainEdits().GetEditEpoch());

    const std::vector<std::int16_t> Left = SampleGrid(A, -50, -50, 40, 40);
    const std::vector<std::int16_t> Right = SampleGrid(B, -50, -50, 40, 40);
    REQUIRE(Left.size() == Right.size());
    for (std::size_t Index = 0; Index < Left.size(); ++Index)
    {
        CHECK_EQ(Left[Index], Right[Index]);
    }

    // 同一个 Generator 重复采样也一致（编辑层是纯数据，没有隐式状态）。
    const std::vector<std::int16_t> Again = SampleGrid(A, -50, -50, 40, 40);
    for (std::size_t Index = 0; Index < Left.size(); ++Index)
    {
        CHECK_EQ(Again[Index], Left[Index]);
    }

    // 存档结构（导出顺序）也确定：同样的编辑序列 → 同样的 chunk 顺序与格顺序。
    const Save::TerrainEditsSave SaveA = CaptureEdits(A.GetTerrainEdits());
    const Save::TerrainEditsSave SaveB = CaptureEdits(B.GetTerrainEdits());
    REQUIRE(SaveA.Chunks.size() == SaveB.Chunks.size());
    for (std::size_t Chunk = 0; Chunk < SaveA.Chunks.size(); ++Chunk)
    {
        CHECK_EQ(SaveA.Chunks[Chunk].Coord.X, SaveB.Chunks[Chunk].Coord.X);
        CHECK_EQ(SaveA.Chunks[Chunk].Coord.Y, SaveB.Chunks[Chunk].Coord.Y);
        REQUIRE(SaveA.Chunks[Chunk].Edits.size() == SaveB.Chunks[Chunk].Edits.size());
        for (std::size_t Edit = 0; Edit < SaveA.Chunks[Chunk].Edits.size(); ++Edit)
        {
            CHECK_EQ(SaveA.Chunks[Chunk].Edits[Edit].Tile,
                     SaveB.Chunks[Chunk].Edits[Edit].Tile);
            CHECK_EQ(SaveA.Chunks[Chunk].Edits[Edit].HeightCm,
                     SaveB.Chunks[Chunk].Edits[Edit].HeightCm);
        }
    }
}

// ---------------------------------------------------------------------------
// 6. 存档往返 + 字节数
// ---------------------------------------------------------------------------

TEST("world.c1_save_roundtrip")
{
    CTempDir Dir("c1_roundtrip");

    // 1000 个编辑格，分布在 5 个 chunk（每块 200 格）。
    TerrainEditStore Store;
    std::int32_t Made = 0;
    for (std::int32_t ChunkIndex = 0; ChunkIndex < 5; ++ChunkIndex)
    {
        const std::int32_t ChunkX = ChunkIndex - 2;
        const std::int32_t CenterX = ChunkX * ChunkSizeTiles + 32;
        for (std::int32_t Index = 0; Index < 200; ++Index)
        {
            const std::int32_t X = CenterX + (Index % 20) - 10;
            const std::int32_t Y = 32 + (Index / 20) - 5;
            if (Store.SetTileHeight(X, Y, static_cast<std::int16_t>(-300 + Made)))
            {
                ++Made;
            }
        }
    }
    REQUIRE(Made == 1000);
    CHECK_EQ(Store.EditedTileCount(), 1000);
    CHECK_EQ(Store.EditedChunkCount(), 5);

    // 空存档（对照）与带编辑的存档。
    Save::SaveGame Empty = MakeMinimalGame(7);
    REQUIRE(Empty.TerrainEdits.IsEmpty());
    const std::filesystem::path EmptyFile = Dir.Path / "empty.aur1";
    Save::SaveIoResult EmptyWrite = Save::SaveWriter::WriteFile(EmptyFile, Empty);
    REQUIRE(EmptyWrite.bOk);

    Save::SaveGame WithEdits = MakeMinimalGame(7);
    WithEdits.TerrainEdits = CaptureEdits(Store);
    REQUIRE(WithEdits.TerrainEdits.TileCount() == 1000u);
    REQUIRE(WithEdits.TerrainEdits.ChunkCount() == 5u);

    const std::filesystem::path File = Dir.Path / "edits.aur1";
    Save::SaveIoResult Write = Save::SaveWriter::WriteFile(File, WithEdits);
    REQUIRE(Write.bOk);
    CHECK_EQ(Write.TerrainEditChunkRecords, 5u);
    CHECK_EQ(Write.TerrainEditTileRecords, 1000u);

    std::printf(
        "[c1] save bytes: empty file = %llu, 1000 edits (5 chunks) = %llu, delta = %lld "
        "(payload = 4 + 5*10 + 1000*4 = %d)\n",
        static_cast<unsigned long long>(EmptyWrite.FileBytes),
        static_cast<unsigned long long>(Write.FileBytes),
        static_cast<long long>(Write.FileBytes) - static_cast<long long>(EmptyWrite.FileBytes),
        4 + 5 * 10 + 1000 * 4);

    Save::SaveGame Loaded;
    Save::SaveLoadReport Report;
    REQUIRE(Save::SaveReader::LoadFile(File, Loaded, nullptr, &Report));
    CHECK(!Report.bTerrainRebuilt);
    CHECK_EQ(Report.Io.TerrainEditChunkRecords, 5u);
    CHECK_EQ(Report.Io.TerrainEditTileRecords, 1000u);
    CHECK_EQ(Report.LoadedSaveVersion, Save::CurrentSaveVersion);

    // 逐格往返一致（chunk 顺序 + 格顺序 + 高度）。
    REQUIRE(Loaded.TerrainEdits.ChunkCount() == WithEdits.TerrainEdits.ChunkCount());
    for (std::size_t Chunk = 0; Chunk < WithEdits.TerrainEdits.Chunks.size(); ++Chunk)
    {
        const Save::ChunkTerrainEditsSave& Expected = WithEdits.TerrainEdits.Chunks[Chunk];
        const Save::ChunkTerrainEditsSave& Actual = Loaded.TerrainEdits.Chunks[Chunk];
        CHECK_EQ(Actual.Coord.X, Expected.Coord.X);
        CHECK_EQ(Actual.Coord.Y, Expected.Coord.Y);
        REQUIRE(Actual.Edits.size() == Expected.Edits.size());
        for (std::size_t Edit = 0; Edit < Expected.Edits.size(); ++Edit)
        {
            CHECK_EQ(Actual.Edits[Edit].Tile, Expected.Edits[Edit].Tile);
            CHECK_EQ(Actual.Edits[Edit].HeightCm, Expected.Edits[Edit].HeightCm);
        }
    }

    // 读档的编辑层能原样灌回 store，并对采样生效。
    TerrainEditStore Restored;
    std::string ImportError;
    REQUIRE(Loaded.TerrainEdits.ApplyToStore(Restored, &ImportError));
    CHECK_EQ(Restored.EditedTileCount(), 1000);
    CHECK_EQ(Restored.SampleEditedHeight(-2 * ChunkSizeTiles + 32 - 10, 32 - 5),
             Store.SampleEditedHeight(-2 * ChunkSizeTiles + 32 - 10, 32 - 5));

    TerrainSettings Settings;
    Settings.Seed = C1Seed;
    TerrainGenerator Terrain(Settings);
    std::string ImportError2;
    REQUIRE(Loaded.TerrainEdits.ApplyToStore(Terrain.GetMutableTerrainEdits(), &ImportError2));
    CHECK_EQ(Terrain.SampleHeightCm(-2 * ChunkSizeTiles + 32 - 10, 32 - 5),
             Restored.SampleEditedHeight(-2 * ChunkSizeTiles + 32 - 10, 32 - 5));
}

// ---------------------------------------------------------------------------
// 7. 旧档：v4 无编辑块 / v8 不重建地表
// ---------------------------------------------------------------------------

TEST("world.c1_save_legacy")
{
    CTempDir Dir("c1_legacy");

    // (a) v4 档：没有 TerrainEdits 块 → 读入后编辑层为空、迁移到 v5、不重建地表。
    {
        Save::SaveGame Game = MakeMinimalGame(11);
        Save::SaveWriteOptions Options;
        Options.bWriteLegacyV4 = true;
        const std::filesystem::path File = Dir.Path / "v4.aur1";
        const Save::SaveIoResult Write = Save::SaveWriter::WriteFile(File, Game, Options);
        REQUIRE(Write.bOk);
        CHECK_EQ(Write.TerrainEditTileRecords, 0u);

        Save::SaveGame Loaded;
        Save::SaveLoadReport Report;
        std::string Error;
        REQUIRE(Save::SaveReader::LoadFile(File, Loaded, &Error, &Report));
        if (!Error.empty())
        {
            std::printf("[c1] v4 load error: %s\n", Error.c_str());
        }
        CHECK_EQ(Report.SourceSaveVersion, Save::SaveVersionV4);
        CHECK_EQ(Report.LoadedSaveVersion, Save::CurrentSaveVersion);
        CHECK(Report.bMigrated);
        CHECK(Loaded.TerrainEdits.IsEmpty());
        CHECK(!Report.bTerrainRebuilt);
    }

    // (b) 头里写「当前地表数据版本」：不重建、丢的只是编辑（这档本来没有）。
    //     版本号随生成算法 bump（v15 起是 15），所以这里用常量而不是字面量 8。
    {
        Save::SaveGame Game = MakeMinimalGame(12);
        TerrainEditStore Store;
        REQUIRE(Store.FlattenRect(0, 0, 3, 3, 1200));
        Game.TerrainEdits = CaptureEdits(Store);
        Save::SaveWriteOptions Options;
        Options.WorldGenVersionOverride = Save::CurrentTerrainDataVersion;
        const std::filesystem::path File = Dir.Path / "v8.aur1";
        REQUIRE(Save::SaveWriter::WriteFile(File, Game, Options).bOk);

        Save::SaveGame Loaded;
        Save::SaveLoadReport Report;
        REQUIRE(Save::SaveReader::LoadFile(File, Loaded, nullptr, &Report));
        CHECK_EQ(Loaded.Info.WorldGenVersion, Save::CurrentTerrainDataVersion);
        CHECK(!Report.bTerrainRebuilt);   // 当前地表数据版本 → 不重建
        CHECK_EQ(Loaded.TerrainEdits.TileCount(), 16u); // 编辑保留
    }

    // (c) 头里写「上一个地表数据版本」：走地表重建，编辑一并丢弃。
    {
        Save::SaveGame Game = MakeMinimalGame(13);
        TerrainEditStore Store;
        REQUIRE(Store.FlattenRect(0, 0, 3, 3, 1200));
        Game.TerrainEdits = CaptureEdits(Store);
        Save::SaveWriteOptions Options;
        Options.WorldGenVersionOverride = Save::CurrentTerrainDataVersion - 1;
        const std::filesystem::path File = Dir.Path / "v7.aur1";
        REQUIRE(Save::SaveWriter::WriteFile(File, Game, Options).bOk);

        Save::SaveGame Loaded;
        Save::SaveLoadReport Report;
        REQUIRE(Save::SaveReader::LoadFile(File, Loaded, nullptr, &Report));
        CHECK(Report.bTerrainRebuilt);
        CHECK(Loaded.TerrainEdits.IsEmpty());
    }
}

// ---------------------------------------------------------------------------
// 8. 损坏/越界编辑：拒绝并报错，不崩
// ---------------------------------------------------------------------------

TEST("world.c1_save_rejects_bad_edits")
{
    CTempDir Dir("c1_bad");

    // (a) 写档前校验：越界 tile / 未排序 / 重复 chunk / 超上限，全部拒绝。
    {
        Save::SaveGame Game = MakeMinimalGame(21);
        Save::ChunkTerrainEditsSave Chunk;
        Chunk.Coord = ChunkCoord{0, 0};
        Chunk.Edits.push_back(TerrainEdit{5000, 10}); // tile >= 4096
        Game.TerrainEdits.Chunks.push_back(Chunk);
        std::string Error;
        CHECK(!Save::SaveWriter::Validate(Game, &Error));
        CHECK(!Error.empty());

        Game.TerrainEdits.Chunks.clear();
        Chunk.Edits.clear();
        Chunk.Edits.push_back(TerrainEdit{9, 10});
        Chunk.Edits.push_back(TerrainEdit{5, 10}); // 逆序
        Game.TerrainEdits.Chunks.push_back(Chunk);
        CHECK(!Save::SaveWriter::Validate(Game, &Error));

        Game.TerrainEdits.Chunks.clear();
        Chunk.Edits.clear();
        Chunk.Edits.push_back(TerrainEdit{5, 10});
        Game.TerrainEdits.Chunks.push_back(Chunk);
        Game.TerrainEdits.Chunks.push_back(Chunk); // 重复 chunk
        CHECK(!Save::SaveWriter::Validate(Game, &Error));

        Game.TerrainEdits.Chunks.clear();
        Save::ChunkTerrainEditsSave Big;
        Big.Coord = ChunkCoord{1, 1};
        Big.Edits.reserve(MaxTerrainEditsPerChunk + 1);
        for (std::int32_t Tile = 0; Tile <= MaxTerrainEditsPerChunk; ++Tile)
        {
            Big.Edits.push_back(TerrainEdit{static_cast<std::uint16_t>(Tile), 1});
        }
        Game.TerrainEdits.Chunks.push_back(Big);
        CHECK(!Save::SaveWriter::Validate(Game, &Error));
    }

    // (b) 导入校验：同样的坏数据在 ApplyToStore 也被拒绝，且 store 不被弄脏。
    {
        TerrainEditStore Store;
        REQUIRE(Store.SetTileHeight(0, 0, 42));
        Save::TerrainEditsSave Bad;
        Save::ChunkTerrainEditsSave Chunk;
        Chunk.Coord = ChunkCoord{0, 0};
        Chunk.Edits.push_back(TerrainEdit{4096, 1});
        Bad.Chunks.push_back(Chunk);
        std::string Error;
        CHECK(!Bad.ApplyToStore(Store, &Error));
        CHECK(!Error.empty());
        // 失败没有清掉已有的编辑。
        CHECK_EQ(Store.SampleEditedHeight(0, 0), static_cast<std::int16_t>(42));
    }

    // (c) 端到端：写一个合法文件，把 TerrainEdits 块换成坏负载（重算 CRC 后仍能通过容器校验），
    //     读档必须报错而不是崩。
    auto BuildTamperedFile = [&Dir](const std::filesystem::path& Source,
                                    const std::filesystem::path& Dest,
                                    const std::vector<std::uint8_t>& BadPayload) -> bool
    {
        const std::vector<std::uint8_t> Bytes = ReadFileBytes(Source);
        Save::Binary::Header Header;
        std::vector<Save::Binary::Block> Blocks;
        std::string Error;
        if (!Save::Binary::ReadContainer(Bytes, Header, Blocks, nullptr, &Error))
        {
            std::printf("[c1] tamper read failed: %s\n", Error.c_str());
            return false;
        }
        bool bFound = false;
        for (Save::Binary::Block& Block : Blocks)
        {
            if (Block.Type == static_cast<std::uint32_t>(Save::BlockType::TerrainEdits))
            {
                Block.Payload = BadPayload;
                bFound = true;
            }
        }
        std::vector<std::uint8_t> Out;
        if (!bFound || !Save::Binary::WriteContainer(Header, Blocks, true, Out, nullptr, &Error))
        {
            std::printf("[c1] tamper write failed: %s\n", Error.c_str());
            return false;
        }
        return WriteFileBytes(Dest, Out);
    };

    Save::SaveGame Valid = MakeMinimalGame(22);
    TerrainEditStore Store;
    REQUIRE(Store.FlattenRect(0, 0, 2, 2, 300)); // 9 格
    Valid.TerrainEdits = CaptureEdits(Store);
    const std::filesystem::path ValidFile = Dir.Path / "valid.aur1";
    REQUIRE(Save::SaveWriter::WriteFile(ValidFile, Valid).bOk);

    auto ExpectRejected = [&](const char* Name, const std::vector<std::uint8_t>& Payload)
    {
        const std::filesystem::path Bad = Dir.Path / (std::string(Name) + ".aur1");
        REQUIRE(BuildTamperedFile(ValidFile, Bad, Payload));
        Save::SaveGame Loaded;
        Save::SaveLoadReport Report;
        std::string Error;
        const bool bLoaded = Save::SaveReader::LoadFile(Bad, Loaded, &Error, &Report);
        CHECK(!bLoaded);
        CHECK(!Error.empty() || !Report.Error.empty());
        std::printf("[c1] rejected '%s': %s\n", Name,
                    (Error.empty() ? Report.Error : Error).c_str());
    };

    // c1：tile 下标越界（4096）。
    {
        std::vector<std::uint8_t> Payload;
        Save::Binary::Writer Out;
        Out.U32(1);          // chunk count
        Out.I32(0);
        Out.I32(0);
        Out.U16(1);          // edit count
        Out.U16(4096);       // tile 越界
        Out.U16(0);
        Payload = Out.Get();
        ExpectRejected("bad_tile", Payload);
    }
    // c2：未排序。
    {
        Save::Binary::Writer Out;
        Out.U32(1);
        Out.I32(0);
        Out.I32(0);
        Out.U16(2);
        Out.U16(9);
        Out.U16(0);
        Out.U16(5); // 逆序
        Out.U16(0);
        ExpectRejected("bad_order", Out.Get());
    }
    // c3：chunk 坐标越界（> MaxChunkCoordinate）。
    {
        Save::Binary::Writer Out;
        Out.U32(1);
        Out.I32(Save::MaxChunkCoordinate + 1);
        Out.I32(0);
        Out.U16(1);
        Out.U16(0);
        Out.U16(0);
        ExpectRejected("bad_coord", Out.Get());
    }
    // c4：记录被截断（声明 2 格只给 1 格）。
    {
        Save::Binary::Writer Out;
        Out.U32(1);
        Out.I32(0);
        Out.I32(0);
        Out.U16(2);
        Out.U16(0);
        Out.U16(0);
        ExpectRejected("truncated", Out.Get());
    }
    // c5：格数为 0（必须是非空 chunk 才会被写）。
    {
        Save::Binary::Writer Out;
        Out.U32(1);
        Out.I32(0);
        Out.I32(0);
        Out.U16(0);
        ExpectRejected("zero_count", Out.Get());
    }
    // c6：尾部多字节。
    {
        Save::Binary::Writer Out;
        Out.U32(0);
        Out.U8(0xFF);
        ExpectRejected("trailing", Out.Get());
    }

    // (d) 文件字节被改坏：CRC 拒绝，不崩。
    {
        const std::filesystem::path Corrupt = Dir.Path / "corrupt.aur1";
        std::vector<std::uint8_t> Bytes = ReadFileBytes(ValidFile);
        REQUIRE(Bytes.size() > 64);
        Bytes[Bytes.size() / 2] ^= 0xFFu;
        REQUIRE(WriteFileBytes(Corrupt, Bytes));
        Save::SaveGame Loaded;
        std::string Error;
        CHECK(!Save::SaveReader::LoadFile(Corrupt, Loaded, &Error));
        CHECK(!Error.empty());
    }
}

// ---------------------------------------------------------------------------
// 9. 流式加载：生命周期
// ---------------------------------------------------------------------------

TEST("world.c1_streaming_lifecycle")
{
    FMemoryChunkStorage Storage;
    TerrainEditStore Store;
    CHECK(!Store.IsStreamingEnabled());
    CHECK(Store.IsChunkLoaded(ChunkCoord{0, 0})); // 关闭流送时恒为 true

    Store.SetChunkStorage(&Storage);
    CHECK(Store.IsStreamingEnabled());
    const ChunkCoord Coord{2, -3};
    CHECK(!Store.IsChunkLoaded(Coord));

    // 加载 → 编辑。
    CHECK(Store.EnsureChunkLoaded(Coord));
    CHECK(Store.IsChunkLoaded(Coord));
    CHECK_EQ(Storage.LoadCalls, 1);
    CHECK(Store.SetTileHeight(Coord.X * ChunkSizeTiles + 3, Coord.Y * ChunkSizeTiles + 4, 640));
    CHECK_EQ(Store.SampleEditedHeight(Coord.X * ChunkSizeTiles + 3,
                                      Coord.Y * ChunkSizeTiles + 4),
             static_cast<std::int16_t>(640));
    CHECK(Store.IsChunkDirty(Coord));
    CHECK_EQ(Store.GetDirtyChunks().size(), 1u);
    CHECK_EQ(Store.ResidentEditCount(), 1);

    // 再 Ensure：驻留的块不重复读盘。
    CHECK(Store.EnsureChunkLoaded(Coord));
    CHECK_EQ(Storage.LoadCalls, 1);

    // 卸载 → 先写回，再释放。
    CHECK(Store.UnloadChunk(Coord));
    CHECK_EQ(Storage.SaveCalls, 1);
    CHECK_EQ(Storage.Archive.count(Coord), 1u);
    CHECK(!Store.IsChunkLoaded(Coord));
    CHECK_EQ(Store.ResidentChunkCount(), 0);
    CHECK_EQ(Store.ResidentEditCount(), 0);
    CHECK_EQ(Store.GetStreamingStats().Unloads, 1);
    CHECK_EQ(Store.GetStreamingStats().Saves, 1);

    // 未加载的块：TryGetEdit 返回 false、不占内存、采样回落生成值。
    std::int16_t Out = 0;
    CHECK(!Store.TryGetEdit(Coord.X * ChunkSizeTiles + 3, Coord.Y * ChunkSizeTiles + 4, Out));
    CHECK(!Store.IsTileEdited(Coord.X * ChunkSizeTiles + 3, Coord.Y * ChunkSizeTiles + 4));
    CHECK_EQ(Store.ResidentEditCount(), 0);

    TerrainSettings Settings;
    Settings.Seed = C1Seed;
    TerrainGenerator Terrain(Settings);
    // 生成器有自己的编辑层：接上同一个后端，但**不会**共享 Store 的驻留窗口。
    Terrain.SetTerrainEditStorage(&Storage);
    const std::int16_t Generated =
        Terrain.SampleHeightCm(Coord.X * ChunkSizeTiles + 3, Coord.Y * ChunkSizeTiles + 4);
    CHECK(Generated != 640); // 未加载 → 编辑不生效（= 生成值）
    CHECK(!Terrain.IsChunkEditsLoaded(Coord));

    // 游戏层跨块时调 Ensure → 生成器的编辑层从后端载入，覆盖生效。
    CHECK(Terrain.EnsureChunkEditsLoaded(Coord));
    CHECK_EQ(Terrain.SampleHeightCm(Coord.X * ChunkSizeTiles + 3, Coord.Y * ChunkSizeTiles + 4),
             static_cast<std::int16_t>(640));
    // 生成器的编辑层与 Store 是两份数据（各自有驻留窗口），互不影响。
    CHECK_EQ(Store.ResidentChunkCount(), 0);

    // 再次加载 → 编辑回来（先写回再读）。
    const std::int32_t LoadsBefore = Storage.LoadCalls;
    CHECK(Store.EnsureChunkLoaded(Coord));
    CHECK_EQ(Storage.LoadCalls, LoadsBefore + 1);
    CHECK_EQ(Store.SampleEditedHeight(Coord.X * ChunkSizeTiles + 3,
                                      Coord.Y * ChunkSizeTiles + 4),
             static_cast<std::int16_t>(640));
    CHECK(!Store.IsChunkDirty(Coord)); // 从后端载入的数据不算脏

    // 写回失败 → 不卸载（绝不丢数据）。
    CHECK(Store.SetTileHeight(Coord.X * ChunkSizeTiles + 9, Coord.Y * ChunkSizeTiles + 9, 111));
    Storage.bFailSave = true;
    CHECK(!Store.UnloadChunk(Coord));
    CHECK(Store.IsChunkLoaded(Coord));
    CHECK(Store.IsChunkDirty(Coord));
    Storage.bFailSave = false;
    CHECK(Store.FlushDirtyChunks());
    CHECK(!Store.IsChunkDirty(Coord));

    // 后端要求异步：Ensure 返回 false，TryGetEdit 仍为 false，写操作被拒（不建桶）。
    const ChunkCoord Deferred{40, 40};
    Storage.AlwaysDefer.push_back(Deferred);
    CHECK(!Store.EnsureChunkLoaded(Deferred));
    CHECK(!Storage.AsyncRequests.empty());
    CHECK_EQ(Store.GetStreamingStats().DeferredLoads >= 1, true);
    CHECK(!Store.IsChunkLoaded(Deferred));
    const std::int64_t RejectsBefore = Store.GetStreamingStats().PendingWriteRejects;
    CHECK(!Store.SetTileHeight(Deferred.X * ChunkSizeTiles, Deferred.Y * ChunkSizeTiles, 10));
    CHECK_EQ(Store.GetStreamingStats().PendingWriteRejects, RejectsBefore + 1);
    CHECK(!Store.IsChunkLoaded(Deferred));

    // 异步完成后（游戏层用 SetChunkEdits 灌入）→ 可用。
    std::vector<TerrainEdit> AsyncEdits{TerrainEdit{LocalTileIndex(0, 0), 222}};
    std::string Error;
    CHECK(Store.SetChunkEdits(Deferred, AsyncEdits, &Error));
    CHECK_EQ(Store.SampleEditedHeight(Deferred.X * ChunkSizeTiles,
                                      Deferred.Y * ChunkSizeTiles),
             static_cast<std::int16_t>(222));

    Store.SetChunkStorage(nullptr);
    CHECK(!Store.IsStreamingEnabled());
}

// ---------------------------------------------------------------------------
// 10. 流式加载：窗口 + 跨块压平
// ---------------------------------------------------------------------------

TEST("world.c1_streaming_window")
{
    FMemoryChunkStorage Storage;
    TerrainEditStore Store;
    Store.SetChunkStorage(&Storage);
    Store.SetMaxResidentChunks(0); // 先不限制，手动验证窗口语义

    // ---- 1. 驻留 7×7 ----
    const ChunkCoord Center{0, 0};
    for (std::int32_t DY = -3; DY <= 3; ++DY)
    {
        for (std::int32_t DX = -3; DX <= 3; ++DX)
        {
            REQUIRE(Store.EnsureChunkLoaded(ChunkCoord{Center.X + DX, Center.Y + DY}));
        }
    }
    const std::int32_t Loaded = Store.ResidentChunkCount();
    CHECK_EQ(Loaded, 49);

    // ---- 2. 中心 3×3 写编辑（脏块 9 个）----
    for (std::int32_t DY = -1; DY <= 1; ++DY)
    {
        for (std::int32_t DX = -1; DX <= 1; ++DX)
        {
            REQUIRE(Store.SetTileHeight(DX * ChunkSizeTiles, DY * ChunkSizeTiles, 700));
        }
    }
    CHECK_EQ(Store.GetDirtyChunks().size(), 9u);

    // ---- 3. 只保留 ±1 窗口：外面 40 块被卸载（脏块先写回）----
    const std::int32_t Unloaded = Store.UnloadAround(Center, 1);
    CHECK_EQ(Unloaded, Loaded - 9);
    CHECK_EQ(Store.ResidentChunkCount(), 9);
    CHECK_EQ(Store.GetLoadedChunks().size(), 9u);
    for (const ChunkCoord Coord : Store.GetLoadedChunks())
    {
        CHECK(Coord.X >= Center.X - 1 && Coord.X <= Center.X + 1);
        CHECK(Coord.Y >= Center.Y - 1 && Coord.Y <= Center.Y + 1);
    }
    CHECK(!Store.IsChunkLoaded(ChunkCoord{3, 3}));
    CHECK_EQ(Store.ResidentEditCount(), 9); // 每块 1 格
    // 窗口内的块还没有写回（仍脏），窗口外的块已经在 Archive 里。
    CHECK_EQ(Storage.SaveCalls, 0);
    CHECK(Store.IsChunkDirty(ChunkCoord{1, 1}));

    // ---- 4. LRU 上限：压到 4 块 ----
    Store.SetMaxResidentChunks(4);
    const std::int32_t Evicted = Store.EnforceResidentLimit();
    CHECK_EQ(Evicted, 5);
    CHECK_EQ(Store.ResidentChunkCount(), 4);
    CHECK_EQ(Storage.SaveCalls, 5); // 被挤出去的脏块都写回了
    Store.SetMaxResidentChunks(0);

    // ---- 5. 全部卸载 → 内存归零，数据在后端 ----
    CHECK_EQ(Storage.Archive.size() >= 1, true);
    CHECK(Store.UnloadAll() >= 1);
    CHECK_EQ(Store.ResidentChunkCount(), 0);
    CHECK_EQ(Store.ResidentEditCount(), 0);
    CHECK(!Storage.Archive.empty());

    // ---- 6. 跨 2 块的压平（部分块未加载 → 自动载入）----
    // 矩形 x 30..34 / y 62..66 跨 chunk (0,0) 与 (0,1) 的边界 y=63。
    std::int32_t Changed = 0;
    std::int32_t Rejected = 0;
    CHECK(Store.FlattenRect(30, 62, 34, 66, 450, &Changed, &Rejected));
    CHECK_EQ(Changed, 25);
    CHECK_EQ(Rejected, 0);
    CHECK(Store.IsChunkLoaded(ChunkCoord{0, 0}));
    CHECK(Store.IsChunkLoaded(ChunkCoord{0, 1}));
    CHECK_EQ(Store.SampleEditedHeight(30, 62), static_cast<std::int16_t>(450));
    CHECK_EQ(Store.SampleEditedHeight(34, 66), static_cast<std::int16_t>(450));
    CHECK(Store.IsChunkDirty(ChunkCoord{0, 1}));

    // ---- 7. 跨 4 块的压平：x 62..66 / y 62..66 → (0,0)(1,0)(0,1)(1,1) ----
    CHECK(Store.FlattenRect(62, 62, 66, 66, 460, &Changed, &Rejected));
    CHECK_EQ(Changed, 25);
    CHECK_EQ(Store.EditedChunkCount() >= 4, true);
    for (std::int32_t Y = 62; Y <= 66; ++Y)
    {
        for (std::int32_t X = 62; X <= 66; ++X)
        {
            CHECK_EQ(Store.SampleEditedHeight(X, Y), static_cast<std::int16_t>(460));
        }
    }

    // ---- 8. 卸载再载入：逐格一致 ----
    CHECK(Store.UnloadAll() >= 4);
    CHECK_EQ(Store.ResidentChunkCount(), 0);
    CHECK(Store.EnsureChunkLoaded(ChunkCoord{1, 1}));
    CHECK_EQ(Store.SampleEditedHeight(66, 66), static_cast<std::int16_t>(460));
    CHECK(Store.EnsureChunkLoaded(ChunkCoord{0, 0}));
    CHECK_EQ(Store.SampleEditedHeight(63, 63), static_cast<std::int16_t>(460));
    CHECK_EQ(Store.SampleEditedHeight(30, 62), static_cast<std::int16_t>(450));
    CHECK_EQ(Store.GetStreamingStats().SaveFailures, 0);

    std::printf(
        "[c1] streaming: loads=%lld saves=%lld unloads=%lld slow=%lld lastLoad=%lldus "
        "maxLoad=%lldus deferred=%lld residentChunks=%d\n",
        static_cast<long long>(Store.GetStreamingStats().Loads),
        static_cast<long long>(Store.GetStreamingStats().Saves),
        static_cast<long long>(Store.GetStreamingStats().Unloads),
        static_cast<long long>(Store.GetStreamingStats().SlowLoads),
        static_cast<long long>(Store.GetStreamingStats().LastLoadMicroseconds),
        static_cast<long long>(Store.GetStreamingStats().MaxLoadMicroseconds),
        static_cast<long long>(Store.GetStreamingStats().DeferredLoads),
        Store.ResidentChunkCount());

    // 内存估算的输入（报告里用）：桶 / 一格的 POD / 一格 map 节点（估算值）。
    std::printf(
        "[c1] sizeof: FChunkTerrainEdits=%zu FTileMap=%zu map_value=%zu TerrainEdit=%zu "
        "(map node ~= 32B header + 4B value, rounded to 48B by malloc)\n",
        sizeof(FChunkTerrainEdits), sizeof(FChunkTerrainEdits::FTileMap),
        sizeof(FChunkTerrainEdits::FTileMap::value_type), sizeof(TerrainEdit));
}

// ---------------------------------------------------------------------------
// 11. 性能：SampleHeightCm 命中（含编辑）≤ 1.3 µs
// ---------------------------------------------------------------------------

TEST("world.c1_perf_sample_height")
{
    TerrainSettings Settings;
    Settings.Seed = C1Seed;
    TerrainGenerator Terrain(Settings);

    // 采样窗口：16×16 格，固定坐标（A/B 两轮必须采样同一批格子）。
    constexpr std::int32_t WindowX = 0;
    constexpr std::int32_t WindowY = 200;
    constexpr std::int32_t Iterations = 20000;

    // 预热：第一次采样会同步构建 ~1.8 s 的侵蚀宏块，不能算进测量窗口。
    for (std::int32_t Y = 0; Y < 16; ++Y)
    {
        for (std::int32_t X = 0; X < 16; ++X)
        {
            (void)Terrain.SampleHeightCm(WindowX + X, WindowY + Y);
        }
    }

    auto TimeWindow = [&]() -> double
    {
        double Best = 1e9;
        for (int Repetition = 0; Repetition < 3; ++Repetition)
        {
            const auto Start = std::chrono::steady_clock::now();
            std::int64_t Sink = 0;
            for (std::int32_t Index = 0; Index < Iterations; ++Index)
            {
                Sink += Terrain.SampleHeightCm(
                    WindowX + (Index & 15), WindowY + ((Index >> 4) & 15));
            }
            const auto End = std::chrono::steady_clock::now();
            if (Sink == 0x7FFFFFFF)
            {
                std::printf("[c1] sink %lld\n", static_cast<long long>(Sink));
            }
            const double Us =
                std::chrono::duration<double, std::micro>(End - Start).count() / Iterations;
            Best = std::min(Best, Us);
        }
        return Best;
    };

    // A：编辑层完全为空 → 与 v8 同路径（多一次 LiveTiles==0 的整数比较）。
    REQUIRE(Terrain.GetTerrainEdits().IsEmpty());
    const double NoEditsUs = TimeWindow();
    // 两轮 A 之间的抖动（测量噪声的下界）。
    const double NoEditsAgainUs = TimeWindow();

    // B：编辑层非空（编辑放在别的 chunk），同一批采样点全是「查表未命中」。
    //    这量的是编辑层给**未编辑格**加的成本，不含地形生成本身。
    REQUIRE(Terrain.FlattenTerrainRect(1000, 1000, 1007, 1007, 900));
    const double MissInEditedWorldUs = TimeWindow();

    // C：命中覆盖 → 直接返回覆盖值，连生成路径都不走。
    REQUIRE(Terrain.FlattenTerrainRect(WindowX, WindowY, WindowX + 15, WindowY + 15, 700));
    const auto HitStart = std::chrono::steady_clock::now();
    for (std::int32_t Index = 0; Index < Iterations; ++Index)
    {
        (void)Terrain.SampleHeightCm(WindowX + (Index & 15), WindowY + ((Index >> 4) & 15));
    }
    const auto HitEnd = std::chrono::steady_clock::now();
    const double HitUs =
        std::chrono::duration<double, std::micro>(HitEnd - HitStart).count() / Iterations;

    const double OverheadUs = MissInEditedWorldUs - NoEditsUs;
    const double NoiseUs = std::abs(NoEditsAgainUs - NoEditsUs);

    std::printf(
        "[c1] SampleHeightCm (%d samples/round, best of 3):\n"
        "     no-edit=%.3fus  same-coords-with-edits-elsewhere=%.3fus  edit-hit=%.3fus\n"
        "     edit-layer overhead on un-edited tiles=%.3fus (measurement noise %.3fus)\n",
        Iterations, NoEditsUs, MissInEditedWorldUs, HitUs, OverheadUs, NoiseUs);
    std::printf(
        "[c1] budget: edit-hit must be <= 1.3us (it skips generation entirely). "
        "If the base path is within budget in this build (Release/O2), both paths are asserted "
        "<= 1.3us; the Debug build only asserts the edit-layer overhead.\n");

    // 1) 命中覆盖必须廉价（Debug 构建同样成立）。
    CHECK(HitUs <= 1.3);
    // 2) 编辑层给未编辑格加的成本必须很小（Debug 下测量噪声本身就有 ~0.1 µs，
    //    所以门槛取 0.5 µs：相对 4 µs 的生成路径仍是「可忽略」；精确值看 Release 构建）。
    CHECK(OverheadUs <= 0.5);
    // 3) 如果这个构建的基线本来就 ≤1.3 µs（Release/O2），那么带编辑的路径也必须 ≤1.3 µs。
    if (NoEditsUs <= 1.3)
    {
        std::printf("[c1] base path is within budget in this build; asserting both paths <= 1.3us\n");
        CHECK(MissInEditedWorldUs <= 1.3);
    }
}

// ---------------------------------------------------------------------------
// 12. 流送模式下的存档合并（只写脏块）
// ---------------------------------------------------------------------------

TEST("world.c1_streaming_save_merge")
{
    FMemoryChunkStorage Storage;
    TerrainEditStore Store;
    Store.SetChunkStorage(&Storage);

    // 「上次读档」的编辑层：2 个 chunk。同一份内容既当 Archive、也当后端数据。
    std::vector<TerrainEdit> Edits00;
    Edits00.push_back(TerrainEdit{LocalTileIndex(1, 1), 100});
    Edits00.push_back(TerrainEdit{LocalTileIndex(2, 1), 100});
    std::vector<TerrainEdit> Edits55;
    Edits55.push_back(TerrainEdit{LocalTileIndex(0, 0), 200});
    Storage.Archive[ChunkCoord{0, 0}] = Edits00;
    Storage.Archive[ChunkCoord{5, 5}] = Edits55;

    Save::TerrainEditsSave Archive;
    {
        Save::ChunkTerrainEditsSave A;
        A.Coord = ChunkCoord{0, 0};
        A.Edits = Edits00;
        Archive.Chunks.push_back(A);
        Save::ChunkTerrainEditsSave B;
        B.Coord = ChunkCoord{5, 5};
        B.Edits = Edits55;
        Archive.Chunks.push_back(B);
    }

    // 本次运行：清空 (0,0)、在 (5,5) 增加一格、在 (2,2) 新压一片。
    REQUIRE(Store.EnsureChunkLoaded(ChunkCoord{0, 0}));
    CHECK_EQ(Store.GetChunkEdits(ChunkCoord{0, 0})->Count(), 2u);
    CHECK(Store.ClearChunk(ChunkCoord{0, 0}));
    REQUIRE(Store.EnsureChunkLoaded(ChunkCoord{5, 5}));
    CHECK(Store.SetTileHeight(5 * ChunkSizeTiles + 7, 5 * ChunkSizeTiles + 7, 300));
    CHECK(Store.SetTileHeight(2 * ChunkSizeTiles + 1, 2 * ChunkSizeTiles + 1, 400));
    CHECK_EQ(Store.GetDirtyChunks().size(), 3u);

    // 合并：只遍历脏块 → Archive 的 (0,0) 被删、(5,5) 被覆盖、(2,2) 新增。
    const Save::TerrainEditsSave Merged = Save::TerrainEditsSave::MergeArchiveAndStore(Archive, Store);
    REQUIRE(Merged.ChunkCount() == 2u);
    CHECK_EQ(Merged.Chunks[0].Coord.X, 2);
    CHECK_EQ(Merged.Chunks[0].Coord.Y, 2);
    CHECK_EQ(Merged.Chunks[0].Edits.size(), 1u);
    CHECK_EQ(Merged.Chunks[1].Coord.X, 5);
    CHECK_EQ(Merged.Chunks[1].Coord.Y, 5);
    REQUIRE(Merged.Chunks[1].Edits.size() == 2u);
    CHECK_EQ(Merged.Chunks[1].Edits[0].Tile, LocalTileIndex(0, 0));
    CHECK_EQ(Merged.Chunks[1].Edits[0].HeightCm, static_cast<std::int16_t>(200));
    CHECK_EQ(Merged.Chunks[1].Edits[1].HeightCm, static_cast<std::int16_t>(300));
    CHECK_EQ(Merged.TileCount(), 3u);

    // 没有脏块（比如刚写回）→ 原样返回 Archive，一个 chunk 都不遍历。
    REQUIRE(Store.FlushDirtyChunks());
    CHECK(Store.GetDirtyChunks().empty());
    const Save::TerrainEditsSave PassThrough =
        Save::TerrainEditsSave::MergeArchiveAndStore(Archive, Store);
    REQUIRE(PassThrough.ChunkCount() == Archive.ChunkCount());
    CHECK_EQ(PassThrough.TileCount(), 3u); // 2 + 1

    // 关闭流送 → 走全量快照（此时 store 就是全世界）。
    Store.SetChunkStorage(nullptr);
    const Save::TerrainEditsSave Snapshot =
        Save::TerrainEditsSave::MergeArchiveAndStore(Archive, Store);
    // 关闭流送后 store 里现有的 3 块（(0,0) 空 / (5,5) 2 格 / (2,2) 1 格）里只有 2 块非空。
    CHECK_EQ(Snapshot.ChunkCount(), 2u);
    CHECK_EQ(Snapshot.TileCount(), 3u);
    CHECK_EQ(Snapshot.Chunks[1].Edits.size(), 2u); // (5,5)：原 1 格 + 本次 1 格
}
