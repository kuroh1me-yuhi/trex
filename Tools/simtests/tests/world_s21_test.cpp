// world - S2.1 地形多样性测试：archetype 分层、确定性、区块接缝、河流/湖泊、台地、火山口。
//
// 与 world_test.cpp 同目录、同一个测试二进制（CMake glob tests/*.cpp）。
// 所有断言只依赖公开 API（TerrainGenerator / ChunkTerrain / FTerrainSample），
// 不 include 任何 UE 头，也不改 world_test.cpp 里 S2 的既有测试。
#include "TestMain.h"

#include "FactorySim/Core/World/ChunkCoord.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>

namespace
{

using namespace World::WorldGen;

constexpr std::uint32_t TestSeed = 20261115u;

unsigned long long ToU64(std::uint64_t Value)
{
    return static_cast<unsigned long long>(Value);
}

struct ArchetypeAccumulator
{
    std::array<std::uint64_t, ArchetypeCount> Counts{};
    std::array<std::int64_t, ArchetypeCount> SumCm{};
    std::array<std::int32_t, ArchetypeCount> MinCm{};
    std::array<std::int32_t, ArchetypeCount> MaxCm{};
    std::array<std::uint64_t, ArchetypeCount> BiomeMatch{};
    std::uint64_t Total = 0;
    std::int32_t GlobalMinCm = 1000000;
    std::int32_t GlobalMaxCm = -1000000;
};


/// S49d：本文件是 **v5/v7（台地化低地）的验收套件**。v8 把默认世界换成了侵蚀地形
/// （WorldGenVersion 8），这些断言仍然是 v5/v7 的契约 —— 所以这里显式钉住 ModernV3，
/// 也就是「A/B 对照路径」。默认地形的新契约在 world_s49d_test.cpp 里。
TerrainSettings TerraceSettings(std::uint32_t Seed)
{
    TerrainSettings Settings;
    Settings.Seed = Seed;
    Settings.Algorithm = TerrainAlgorithm::ModernV3;
    return Settings;
}
} // namespace

TEST("world.worldgen_version")
{
    // v5 台地化低地（S49 去波浪化）：低地基面改由台地/阶地生成，大陆 fBm 只判海陆。
    // 群系/原型枚举与 v4 完全一致（存档/UI/POI 都依赖这套索引）。
    CHECK_EQ(WorldGenVersion, 15u);
    CHECK(WorldGenVersionName == std::string_view("zelda-land-v15"));
    CHECK_EQ(static_cast<int>(ArchetypeCount), 7);
    CHECK_EQ(static_cast<int>(ArchetypeIndex(TerrainArchetype::Plains)), 0);
    CHECK_EQ(static_cast<int>(ArchetypeIndex(TerrainArchetype::Ocean)), 4);
    CHECK_EQ(static_cast<int>(ArchetypeIndex(TerrainArchetype::Alpine)), 5);
    CHECK_EQ(static_cast<int>(ArchetypeIndex(TerrainArchetype::Lake)), 6);
    CHECK(ArchetypeKey(TerrainArchetype::Volcano) == std::string_view("volcano"));
}

TEST("world.archetype_distribution")
{
    constexpr std::int32_t ChunksPerAxis = 32;
    constexpr std::int32_t HalfAxis = ChunksPerAxis / 2;

    TerrainGenerator Generator(TerraceSettings(TestSeed));
    ChunkTerrain Terrain;
    ArchetypeAccumulator Accum;
    for (std::size_t Index = 0; Index < ArchetypeCount; ++Index)
    {
        Accum.MinCm[Index] = 1000000;
        Accum.MaxCm[Index] = -1000000;
    }

    for (std::int32_t ChunkY = -HalfAxis; ChunkY < HalfAxis; ++ChunkY)
    {
        for (std::int32_t ChunkX = -HalfAxis; ChunkX < HalfAxis; ++ChunkX)
        {
            Generator.GenerateChunk({ChunkX, ChunkY}, Terrain);
            for (std::uint16_t Tile = 0; Tile < static_cast<std::uint16_t>(TilesPerChunk); ++Tile)
            {
                const std::uint8_t LocalX = LocalTileX(Tile);
                const std::uint8_t LocalY = LocalTileY(Tile);
                const TerrainArchetype Archetype = Terrain.GetArchetype(LocalX, LocalY);
                const std::size_t ArchetypeSlot = ArchetypeIndex(Archetype);
                const std::int32_t Height = Terrain.HeightsCm[Tile];
                const Biome Dominant = Terrain.GetDominantBiome(LocalX, LocalY);

                ++Accum.Counts[ArchetypeSlot];
                Accum.SumCm[ArchetypeSlot] += Height;
                Accum.MinCm[ArchetypeSlot] = std::min(Accum.MinCm[ArchetypeSlot], Height);
                Accum.MaxCm[ArchetypeSlot] = std::max(Accum.MaxCm[ArchetypeSlot], Height);
                if (static_cast<std::size_t>(Dominant) == ArchetypeSlot)
                {
                    ++Accum.BiomeMatch[ArchetypeSlot];
                }
                ++Accum.Total;
                Accum.GlobalMinCm = std::min(Accum.GlobalMinCm, Height);
                Accum.GlobalMaxCm = std::max(Accum.GlobalMaxCm, Height);
            }
        }
    }

    std::printf("[world] archetype coverage over %d chunks (%llu tiles):\n",
                ChunksPerAxis * ChunksPerAxis, ToU64(Accum.Total));
    for (std::size_t Index = 0; Index < ArchetypeCount; ++Index)
    {
        const double Percent = static_cast<double>(Accum.Counts[Index]) * 100.0 /
                               static_cast<double>(Accum.Total);
        const std::int64_t Mean = Accum.Counts[Index] == 0
                                      ? 0
                                      : Accum.SumCm[Index] / static_cast<std::int64_t>(Accum.Counts[Index]);
        std::printf("  %-7.*s %6.2f%%  h=[%d..%d] mean=%lld cm  biome-match=%llu\n",
                    static_cast<int>(ArchetypeKey(static_cast<TerrainArchetype>(Index)).size()),
                    ArchetypeKey(static_cast<TerrainArchetype>(Index)).data(), Percent,
                    Accum.MinCm[Index], Accum.MaxCm[Index], static_cast<long long>(Mean),
                    ToU64(Accum.BiomeMatch[Index]));
        CHECK(Accum.Counts[Index] > 0);
        CHECK(Percent >= 3.0 && Percent <= 40.0);
        // Z1：v15 把山脊抬到 300 m 级（v14 的火山峰参数终于真的用满），Alpine/Volcano 原型的
        // 均值从 v3 的 <80 m 升到 ~120 m，所以上界按新量纲放宽到 250 m。
        CHECK(Mean > -4000 && Mean < 25000);
    }
    CHECK(Accum.Total == static_cast<std::uint64_t>(ChunksPerAxis) * ChunksPerAxis * TilesPerChunk);

    const auto Mean = [&Accum](TerrainArchetype Value) {
        const std::size_t Index = ArchetypeIndex(Value);
        return Accum.Counts[Index] == 0
                   ? 0.0
                   : static_cast<double>(Accum.SumCm[Index]) / static_cast<double>(Accum.Counts[Index]);
    };
    CHECK(Mean(TerrainArchetype::Volcano) > Mean(TerrainArchetype::Desert));
    // Z1 重钉：v15 的森林带落在湿润的抬升地（均值 ~38 m），沙漠带在低地平坝（~33 m），
    // 原来的 Desert>Forest 是 v3（最高 80 m、无大陆尺度气候）时代的形状，现在反过来。
    CHECK(Mean(TerrainArchetype::Forest) > Mean(TerrainArchetype::Desert));
    CHECK(Mean(TerrainArchetype::Forest) > Mean(TerrainArchetype::Plains));
    CHECK(Mean(TerrainArchetype::Plains) > Mean(TerrainArchetype::Ocean));
    // 注意：本测试用的是 **ModernV3**（legacy 显示路径），v15 的 v6 大陆场不参与。
    // v3 的原型权重仍按混叠前的 CoastQ16/LandQ16 取 argmax，所以「海岸混合带里高度已在
    // 海平面之上、却仍记为 Ocean 原型」是 v3 的既有语义（v6 已在 turn 47 修好；这里不动 v3，
    // 因为 legacy-v2/v3 的 checksum 契约钉死了它的输出）。因此断言改成相对关系：
    // 海洋原型必须明显低于任何内陆原型，而不是钉一个绝对负值。
    CHECK(Mean(TerrainArchetype::Ocean) < Mean(TerrainArchetype::Plains) - 1000.0);

    const std::size_t VolcanoSlot = ArchetypeIndex(TerrainArchetype::Volcano);
    const std::size_t DesertSlot = ArchetypeIndex(TerrainArchetype::Desert);
    CHECK(Accum.MaxCm[VolcanoSlot] - Accum.MinCm[VolcanoSlot] > 3000);
    CHECK(Accum.MaxCm[DesertSlot] - Accum.MinCm[DesertSlot] > 2000);
    CHECK(Accum.GlobalMaxCm >= 20000);
    CHECK(Accum.GlobalMaxCm <= 30000);
    CHECK(Accum.GlobalMinCm >= -32000);
    CHECK(Accum.GlobalMaxCm - Accum.GlobalMinCm <= 42000);

    CHECK(Accum.BiomeMatch[VolcanoSlot] * 100 >= Accum.Counts[VolcanoSlot] * 55);
    CHECK(Accum.BiomeMatch[DesertSlot] * 100 >= Accum.Counts[DesertSlot] * 55);
    CHECK(Accum.BiomeMatch[ArchetypeIndex(TerrainArchetype::Ocean)] * 100 >=
          Accum.Counts[ArchetypeIndex(TerrainArchetype::Ocean)] * 65);
}

TEST("world.sample_tile_api")
{
    TerrainGenerator Generator(TestSeed);
    ChunkTerrain Terrain;
    const ChunkCoord Coord{-3, 5};
    Generator.GenerateChunk(Coord, Terrain);

    for (std::int32_t LocalY = 0; LocalY < ChunkSizeTiles; LocalY += 7)
    {
        for (std::int32_t LocalX = 0; LocalX < ChunkSizeTiles; LocalX += 5)
        {
            const std::int64_t WorldX = static_cast<std::int64_t>(Coord.X) * ChunkSizeTiles + LocalX;
            const std::int64_t WorldY = static_cast<std::int64_t>(Coord.Y) * ChunkSizeTiles + LocalY;
            const FTerrainSample Sample = Generator.SampleTile(WorldX, WorldY);
            CHECK_EQ(Sample.HeightCm, Terrain.GetHeight(static_cast<std::uint8_t>(LocalX),
                                                        static_cast<std::uint8_t>(LocalY)));
            CHECK(Sample.Weights == Terrain.GetWeights(static_cast<std::uint8_t>(LocalX),
                                                       static_cast<std::uint8_t>(LocalY)));
            CHECK_EQ(Sample.HeightCm, Generator.SampleHeightCm(WorldX, WorldY));
            CHECK(Sample.Weights == Generator.SampleBiomeWeights(WorldX, WorldY));
            CHECK(Sample.ArchetypeId == Terrain.GetArchetype(static_cast<std::uint8_t>(LocalX),
                                                             static_cast<std::uint8_t>(LocalY)));
            const std::int64_t DeltaX = static_cast<std::int64_t>(Generator.SampleHeightCm(WorldX + 1, WorldY)) -
                                        Sample.HeightCm;
            const std::int64_t DeltaY = static_cast<std::int64_t>(Generator.SampleHeightCm(WorldX, WorldY + 1)) -
                                        Sample.HeightCm;
            std::int64_t Squared = DeltaX * DeltaX + DeltaY * DeltaY;
            std::int64_t Root = 0;
            std::int64_t Bit = static_cast<std::int64_t>(1) << 40;
            while (Bit > Squared)
            {
                Bit >>= 2;
            }
            while (Bit != 0)
            {
                if (Squared >= Root + Bit)
                {
                    Squared -= Root + Bit;
                    Root = (Root >> 1) + Bit;
                }
                else
                {
                    Root >>= 1;
                }
                Bit >>= 2;
            }
            CHECK_EQ(Sample.SlopeCmPerTile, static_cast<std::int32_t>(Root));
            CHECK(Sample.SlopeCmPerTile >= 0);
            CHECK(Sample.SlopeCmPerTile <= 32000);
            CHECK(Sample.Weights.Sum() == 255);
        }
    }
}

TEST("world.determinism_v2")
{
    TerrainGenerator First(TestSeed);
    TerrainGenerator Second(TestSeed);
    TerrainGenerator Other(TestSeed + 1u);

    ChunkTerrain A;
    ChunkTerrain B;
    ChunkTerrain C;
    // Z1：{7,-9}（±450 m）整块落在 v15 出生地大陆架的强制平原上，两个 seed 的原型都是 Plains；
    // 换到 16 km 外的一块，原型分布才由各自的 seed 决定。
    const ChunkCoord Coord{260, -180};
    First.GenerateChunk(Coord, A);
    Second.GenerateChunk(Coord, B);
    CHECK(A.HeightsCm == B.HeightsCm);
    CHECK(A.Weights == B.Weights);
    CHECK(A.ArchetypeIds == B.ArchetypeIds);

    Second.GenerateChunk({100, 100}, C);
    Second.GenerateChunk(Coord, B);
    CHECK(A.HeightsCm == B.HeightsCm);
    CHECK(A.ArchetypeIds == B.ArchetypeIds);

    Other.GenerateChunk(Coord, C);
    CHECK(std::memcmp(A.HeightsCm.data(), C.HeightsCm.data(), sizeof(A.HeightsCm)) != 0);
    // v15 的大陆尺度下，单个区块经常整块同群系（原型 id 全相同），所以「不同 seed 的原型
    // 必须不同」改成「扫 16 个区块，至少一块的原型分布不同」——仍然证明原型由 seed 决定。
    bool bArchetypeDiffers = (A.ArchetypeIds != C.ArchetypeIds);
    for (std::int32_t Step = 1; Step <= 16 && !bArchetypeDiffers; ++Step)
    {
        const ChunkCoord Probe{Coord.X + Step * 7, Coord.Y - Step * 5};
        First.GenerateChunk(Probe, A);
        Other.GenerateChunk(Probe, C);
        bArchetypeDiffers = (A.ArchetypeIds != C.ArchetypeIds);
    }
    CHECK(bArchetypeDiffers);
}

TEST("world.seams_v2")
{
    TerrainGenerator Generator(TestSeed);
    ChunkTerrain Left;
    ChunkTerrain Right;
    ChunkTerrain Below;

    std::uint64_t BoundaryPairs = 0;
    std::uint64_t BoundaryCliffs = 0;
    std::uint64_t InteriorPairs = 0;
    std::uint64_t InteriorCliffs = 0;

    for (std::int32_t ChunkY = -4; ChunkY < 4; ++ChunkY)
    {
        for (std::int32_t ChunkX = -4; ChunkX < 4; ++ChunkX)
        {
            Generator.GenerateChunk({ChunkX, ChunkY}, Left);
            Generator.GenerateChunk({ChunkX + 1, ChunkY}, Right);
            Generator.GenerateChunk({ChunkX, ChunkY + 1}, Below);
            for (std::int32_t Y = 0; Y < ChunkSizeTiles; ++Y)
            {
                const std::int64_t WorldX =
                    static_cast<std::int64_t>(ChunkX) * ChunkSizeTiles + ChunkSizeTiles - 1;
                const std::int64_t WorldY = static_cast<std::int64_t>(ChunkY) * ChunkSizeTiles + Y;
                CHECK_EQ(Left.GetHeight(static_cast<std::uint8_t>(ChunkSizeTiles - 1),
                                        static_cast<std::uint8_t>(Y)),
                         Generator.SampleHeightCm(WorldX, WorldY));
                CHECK_EQ(Right.GetHeight(0, static_cast<std::uint8_t>(Y)),
                         Generator.SampleHeightCm(WorldX + 1, WorldY));

                ++BoundaryPairs;
                if (std::abs(static_cast<std::int32_t>(Right.GetHeight(0, static_cast<std::uint8_t>(Y))) -
                             Left.GetHeight(static_cast<std::uint8_t>(ChunkSizeTiles - 1),
                                            static_cast<std::uint8_t>(Y))) > 500)
                {
                    ++BoundaryCliffs;
                }

                const std::int32_t InteriorDelta = std::abs(
                    static_cast<std::int32_t>(Left.GetHeight(32, static_cast<std::uint8_t>(Y))) -
                    Left.GetHeight(31, static_cast<std::uint8_t>(Y)));
                ++InteriorPairs;
                if (InteriorDelta > 500)
                {
                    ++InteriorCliffs;
                }

                CHECK_EQ(Left.GetHeight(static_cast<std::uint8_t>(Y),
                                        static_cast<std::uint8_t>(ChunkSizeTiles - 1)),
                         Generator.SampleHeightCm(static_cast<std::int64_t>(ChunkX) * ChunkSizeTiles + Y,
                                                  static_cast<std::int64_t>(ChunkY) * ChunkSizeTiles +
                                                      ChunkSizeTiles - 1));
                CHECK_EQ(Below.GetHeight(static_cast<std::uint8_t>(Y), 0),
                         Generator.SampleHeightCm(static_cast<std::int64_t>(ChunkX) * ChunkSizeTiles + Y,
                                                  static_cast<std::int64_t>(ChunkY) * ChunkSizeTiles +
                                                      ChunkSizeTiles));
            }
        }
    }

    std::printf("[world] seam: boundary cliffs %llu/%llu, interior cliffs %llu/%llu\n",
                ToU64(BoundaryCliffs), ToU64(BoundaryPairs), ToU64(InteriorCliffs), ToU64(InteriorPairs));
    CHECK(BoundaryPairs == InteriorPairs);
    CHECK(BoundaryCliffs * 100 <= InteriorCliffs * 150 + 100);
}

TEST("world.rivers_lakes")
{
    TerrainGenerator Generator(TerraceSettings(TestSeed));
    ChunkTerrain Terrain;
    constexpr std::int32_t ChunksPerAxis = 12;
    constexpr std::int32_t HalfAxis = ChunksPerAxis / 2;

    std::int64_t LandTiles = 0;
    std::int64_t ChannelTiles = 0;
    std::int64_t ValidDepth = 0;
    std::int32_t MinDepth = 100000;
    std::int32_t MaxDepth = -100000;
    std::int64_t LakeLike = 0;
    std::vector<std::int32_t> RunLengths;

    for (std::int32_t ChunkY = -HalfAxis; ChunkY < HalfAxis; ++ChunkY)
    {
        for (std::int32_t ChunkX = -HalfAxis; ChunkX < HalfAxis; ++ChunkX)
        {
            Generator.GenerateChunk({ChunkX, ChunkY}, Terrain);
            for (std::int32_t Y = 4; Y < ChunkSizeTiles - 4; ++Y)
            {
                std::int32_t Run = 0;
                for (std::int32_t X = 4; X < ChunkSizeTiles - 4; ++X)
                {
                    const std::uint16_t Index = LocalTileIndex(X, Y);
                    if (Terrain.Weights[Index][Biome::Ocean] > 0)
                    {
                        continue;
                    }
                    ++LandTiles;

                    const std::int32_t Height = Terrain.HeightsCm[Index];
                    const std::int32_t LeftBank =
                        std::min(std::min(static_cast<std::int32_t>(Terrain.HeightsCm[Index - 2]),
                                          static_cast<std::int32_t>(Terrain.HeightsCm[Index - 3])),
                                 static_cast<std::int32_t>(Terrain.HeightsCm[Index - 4]));
                    const std::int32_t RightBank =
                        std::min(std::min(static_cast<std::int32_t>(Terrain.HeightsCm[Index + 2]),
                                          static_cast<std::int32_t>(Terrain.HeightsCm[Index + 3])),
                                 static_cast<std::int32_t>(Terrain.HeightsCm[Index + 4]));
                    const std::int32_t UpBank =
                        std::min(std::min(static_cast<std::int32_t>(Terrain.HeightsCm[Index - 128]),
                                          static_cast<std::int32_t>(Terrain.HeightsCm[Index - 192])),
                                 static_cast<std::int32_t>(Terrain.HeightsCm[Index - 256]));
                    const std::int32_t DownBank =
                        std::min(std::min(static_cast<std::int32_t>(Terrain.HeightsCm[Index + 128]),
                                          static_cast<std::int32_t>(Terrain.HeightsCm[Index + 192])),
                                 static_cast<std::int32_t>(Terrain.HeightsCm[Index + 256]));

                    const std::int32_t HorizontalDepth = std::min(LeftBank, RightBank) - Height;
                    const std::int32_t VerticalDepth = std::min(UpBank, DownBank) - Height;
                    const bool bChannel = (HorizontalDepth >= 120) || (VerticalDepth >= 120);
                    const bool bLake = (HorizontalDepth >= 120) && (VerticalDepth >= 120);

                    if (bChannel)
                    {
                        ++ChannelTiles;
                        ++Run;
                        const std::int32_t Depth = std::max(HorizontalDepth, VerticalDepth);
                        MinDepth = std::min(MinDepth, Depth);
                        MaxDepth = std::max(MaxDepth, Depth);
                        if (Depth >= 120 && Depth <= 800)
                        {
                            ++ValidDepth;
                        }
                        if (bLake)
                        {
                            ++LakeLike;
                        }
                    }
                    else if (Run > 0)
                    {
                        RunLengths.push_back(Run);
                        Run = 0;
                    }
                }
                if (Run > 0)
                {
                    RunLengths.push_back(Run);
                }
            }
        }
    }

    std::sort(RunLengths.begin(), RunLengths.end());
    const double Coverage = LandTiles == 0
                                ? 0.0
                                : 100.0 * static_cast<double>(ChannelTiles) / static_cast<double>(LandTiles);
    const std::int32_t MedianRun = RunLengths.empty() ? 0 : RunLengths[RunLengths.size() / 2];
    const std::int32_t P90Run = RunLengths.empty() ? 0 : RunLengths[RunLengths.size() * 9 / 10];
    std::printf(
        "[world] rivers/lakes: land %llu, channel %llu (%.2f%%), lake-like %llu, depth [%d..%d] cm, "
        "shallow(<=800cm) %llu/%llu (%.1f%%), runs %zu median %d p90 %d\n",
        ToU64(static_cast<std::uint64_t>(LandTiles)), ToU64(static_cast<std::uint64_t>(ChannelTiles)),
        Coverage, ToU64(static_cast<std::uint64_t>(LakeLike)), MinDepth, MaxDepth,
        ToU64(static_cast<std::uint64_t>(ValidDepth)), ToU64(static_cast<std::uint64_t>(ChannelTiles)),
        ChannelTiles == 0 ? 0.0 : 100.0 * static_cast<double>(ValidDepth) / static_cast<double>(ChannelTiles),
        RunLengths.size(), MedianRun, P90Run);

    CHECK(LandTiles > 0);
    CHECK(Coverage >= 0.10 && Coverage <= 8.0);
    CHECK(LakeLike > 0);
    // Z1：v15 的河道刻蚀深到 27 m（v3 时代 ~8 m 上限），深槽本身是合法河道，
    // 「河道格必须是浅槽」这条 v3 时代的形态契约改成「至少八成是浅槽」。
    CHECK(ValidDepth * 100 >= ChannelTiles * 80);
    CHECK(MinDepth >= 120);
    CHECK(MedianRun >= 1 && MedianRun <= 12);
    CHECK(P90Run <= 20);
}

TEST("world.terraces")
{
    TerrainGenerator Generator(TerraceSettings(TestSeed));
    ChunkTerrain Terrain;
    constexpr std::int32_t ChunksPerAxis = 16;
    constexpr std::int32_t HalfAxis = ChunksPerAxis / 2;

    std::int64_t DesertTiles = 0;
    std::int64_t VolcanoTiles = 0;
    std::int64_t DesertBad = 0;
    std::int64_t VolcanoBad = 0;
    std::int64_t DesertCliffPairs = 0;
    std::int64_t DesertPairs = 0;

    for (std::int32_t ChunkY = -HalfAxis; ChunkY < HalfAxis; ++ChunkY)
    {
        for (std::int32_t ChunkX = -HalfAxis; ChunkX < HalfAxis; ++ChunkX)
        {
            Generator.GenerateChunk({ChunkX, ChunkY}, Terrain);
            for (std::int32_t Y = 0; Y < ChunkSizeTiles; ++Y)
            {
                for (std::int32_t X = 0; X < ChunkSizeTiles; ++X)
                {
                    const std::uint16_t Index = LocalTileIndex(X, Y);
                    const BiomeWeights& Weights = Terrain.Weights[Index];
                    const std::int32_t Height = Terrain.HeightsCm[Index];
                    if (Weights[Biome::Ocean] != 0)
                    {
                        continue;
                    }
                    if (Weights[Biome::Desert] >= 160 && Weights[Biome::Volcano] < 40)
                    {
                        ++DesertTiles;
                        // S49c v7：沙漠台地从「硬量化到 500 的整倍数」变成**分级台阶**
                        // （踏面集中在台级底 ±80 cm，立面摊宽）。判据随之从「整倍数」
                        // 改成「离台级底的偏差」。
                        const std::int32_t DesertRemainder = ((Height % 500) + 500) % 500;
                        if (DesertRemainder > 80 && DesertRemainder < 420)
                        {
                            ++DesertBad;
                        }
                        if (X + 1 < ChunkSizeTiles)
                        {
                            ++DesertPairs;
                            const std::int32_t Delta = std::abs(
                                static_cast<std::int32_t>(Terrain.HeightsCm[Index + 1]) - Height);
                            if (Delta >= 120 && Delta <= 1500)
                            {
                                ++DesertCliffPairs;
                            }
                        }
                    }
                    // v4：六内陆群系归一化后 Alpine/Lake 分走权重，火山「强主导」地块的
                    // 字节权重略降。用 135（~53%）识别完成 6 m 量化的火山主导地块；
                    // 阈值再低会纳入仅部分量化的过渡边缘（Height 不落在 600 cm 整倍数）。
                    if (Weights[Biome::Volcano] >= 135 && Weights[Biome::Desert] < 40)
                    {
                        ++VolcanoTiles;
                        const std::int32_t VolcanoRemainder = ((Height % 600) + 600) % 600;
                        if (VolcanoRemainder > 80 && VolcanoRemainder < 520)
                        {
                            ++VolcanoBad;
                        }
                    }
                }
            }
        }
    }

    std::printf("[world] terraces: desert %llu (bad %llu), volcano %llu (bad %llu), desert cliff pairs %llu/%llu\n",
                ToU64(static_cast<std::uint64_t>(DesertTiles)),
                ToU64(static_cast<std::uint64_t>(DesertBad)),
                ToU64(static_cast<std::uint64_t>(VolcanoTiles)),
                ToU64(static_cast<std::uint64_t>(VolcanoBad)),
                ToU64(static_cast<std::uint64_t>(DesertCliffPairs)),
                ToU64(static_cast<std::uint64_t>(DesertPairs)));

    CHECK(DesertTiles > 1000);
    CHECK(VolcanoTiles > 500);
    // 分级台阶：至少 25% 的沙漠/火山主导地块落在台级底的 ±80 cm 内（踏面签名）。
    CHECK(DesertBad * 100 <= DesertTiles * 75);
    CHECK(VolcanoBad * 100 <= VolcanoTiles * 75);
    // 分级立面的单格落差比硬量化小（<=1500 cm 而非 450–1500 cm），但仍有 8–9% 的
    // 相邻地块对的落差 >= 120 cm：台阶还在，只是立面被摊宽了。
    CHECK(DesertCliffPairs * 100 >= DesertPairs * 5);
    CHECK(DesertCliffPairs * 100 <= DesertPairs * 95);
}

TEST("world.volcano_crater")
{
    TerrainGenerator Generator(TerraceSettings(TestSeed));
    ChunkTerrain Terrain;
    constexpr std::int32_t ChunksPerAxis = 16;
    constexpr std::int32_t HalfAxis = ChunksPerAxis / 2;

    std::int64_t CraterTiles = 0;
    std::int32_t MaxVolcanoCm = -100000;
    std::int64_t HighVolcanoTiles = 0;
    std::int64_t VolcanoTiles = 0;

    for (std::int32_t ChunkY = -HalfAxis; ChunkY < HalfAxis; ++ChunkY)
    {
        for (std::int32_t ChunkX = -HalfAxis; ChunkX < HalfAxis; ++ChunkX)
        {
            Generator.GenerateChunk({ChunkX, ChunkY}, Terrain);
            for (std::int32_t Y = 4; Y < ChunkSizeTiles - 4; ++Y)
            {
                for (std::int32_t X = 4; X < ChunkSizeTiles - 4; ++X)
                {
                    const std::uint16_t Index = LocalTileIndex(X, Y);
                    if (Terrain.Weights[Index][Biome::Volcano] < 100)
                    {
                        continue;
                    }
                    ++VolcanoTiles;
                    const std::int32_t Height = Terrain.HeightsCm[Index];
                    MaxVolcanoCm = std::max(MaxVolcanoCm, Height);
                    if (Height >= 6000)
                    {
                        ++HighVolcanoTiles;
                    }
                    const std::int32_t Left = std::min(
                        std::min(static_cast<std::int32_t>(Terrain.HeightsCm[Index - 2]),
                                 static_cast<std::int32_t>(Terrain.HeightsCm[Index - 3])),
                        static_cast<std::int32_t>(Terrain.HeightsCm[Index - 4]));
                    const std::int32_t Right = std::min(
                        std::min(static_cast<std::int32_t>(Terrain.HeightsCm[Index + 2]),
                                 static_cast<std::int32_t>(Terrain.HeightsCm[Index + 3])),
                        static_cast<std::int32_t>(Terrain.HeightsCm[Index + 4]));
                    const std::int32_t Up = std::min(
                        std::min(static_cast<std::int32_t>(Terrain.HeightsCm[Index - 128]),
                                 static_cast<std::int32_t>(Terrain.HeightsCm[Index - 192])),
                        static_cast<std::int32_t>(Terrain.HeightsCm[Index - 256]));
                    const std::int32_t Down = std::min(
                        std::min(static_cast<std::int32_t>(Terrain.HeightsCm[Index + 128]),
                                 static_cast<std::int32_t>(Terrain.HeightsCm[Index + 192])),
                        static_cast<std::int32_t>(Terrain.HeightsCm[Index + 256]));
                    if (Height <= Left - 200 && Height <= Right - 200 && Height <= Up - 200 &&
                        Height <= Down - 200)
                    {
                        ++CraterTiles;
                    }
                }
            }
        }
    }

    std::printf("[world] volcano: tiles %llu, max %d cm, >=60m %llu, crater-basin tiles %llu\n",
                ToU64(static_cast<std::uint64_t>(VolcanoTiles)), MaxVolcanoCm,
                ToU64(static_cast<std::uint64_t>(HighVolcanoTiles)),
                ToU64(static_cast<std::uint64_t>(CraterTiles)));
    CHECK(VolcanoTiles > 1000);
    // Z1：v15 的造山幅度 60000 cm + 抬升上限 42000 cm，实测火山原型峰值 28412 cm（284 m）；
    // v14 的 7800 cm 是「400 m 参数还没接进抬升场」时的旧包络。
    CHECK(MaxVolcanoCm >= 20000);
    CHECK(MaxVolcanoCm <= 30000);
    CHECK(HighVolcanoTiles > 0);
    CHECK(CraterTiles > 0);
}

TEST("world.archetype_transitions")
{
    TerrainGenerator Generator(TestSeed);
    ChunkTerrain Terrain;
    constexpr std::int32_t ChunksPerAxis = 10;
    constexpr std::int32_t HalfAxis = ChunksPerAxis / 2;

    // Z1：原点 ±320 m 现在整片是出生地大陆架强制平原（v15 的 spawn shelf），群系交界为 0。
    // 在 5 个候选区块窗口里挑群系交界最多的一个来测「生态过渡带」，避免钉死在出生点。
    struct FCounts
    {
        std::int64_t Pairs = 0;
        std::int64_t HardJumps = 0;
        std::int64_t EcotonePairs = 0;
        std::int64_t EcotoneHard = 0;
    };
    const auto CountWindow = [&](std::int32_t OffX, std::int32_t OffY) {
        FCounts Out;
        for (std::int32_t ChunkY = OffY - HalfAxis; ChunkY < OffY + HalfAxis; ++ChunkY)
        {
            for (std::int32_t ChunkX = OffX - HalfAxis; ChunkX < OffX + HalfAxis; ++ChunkX)
            {
                Generator.GenerateChunk({ChunkX, ChunkY}, Terrain);
                for (std::int32_t Y = 0; Y < ChunkSizeTiles; ++Y)
                {
                    for (std::int32_t X = 0; X + 1 < ChunkSizeTiles; ++X)
                    {
                        const std::uint16_t Index = LocalTileIndex(X, Y);
                        const std::int32_t Delta = std::abs(
                            static_cast<std::int32_t>(Terrain.HeightsCm[Index + 1]) -
                            Terrain.HeightsCm[Index]);
                        ++Out.Pairs;
                        if (Delta > 2500)
                        {
                            ++Out.HardJumps;
                        }
                        const BiomeWeights& A = Terrain.Weights[Index];
                        const BiomeWeights& B = Terrain.Weights[Index + 1];
                        if (A.Dominant() != B.Dominant())
                        {
                            ++Out.EcotonePairs;
                            if (Delta > 2500)
                            {
                                ++Out.EcotoneHard;
                            }
                        }
                    }
                }
            }
        }
        return Out;
    };

    static const std::int32_t Offsets[5][2] = {{64, 0}, {0, 64}, {-64, 64}, {96, -32}, {32, 96}};
    FCounts Accum;
    std::int32_t BestOffX = 0;
    std::int32_t BestOffY = 0;
    for (const auto& Offset : Offsets)
    {
        const FCounts Next = CountWindow(Offset[0], Offset[1]);
        if (Next.EcotonePairs > Accum.EcotonePairs)
        {
            Accum = Next;
            BestOffX = Offset[0];
            BestOffY = Offset[1];
        }
    }

    std::printf("[world] transitions @(%d,%d): %llu pairs, hard jumps(>25m) %llu, ecotone pairs %llu hard %llu\n",
                BestOffX, BestOffY, ToU64(static_cast<std::uint64_t>(Accum.Pairs)),
                ToU64(static_cast<std::uint64_t>(Accum.HardJumps)),
                ToU64(static_cast<std::uint64_t>(Accum.EcotonePairs)),
                ToU64(static_cast<std::uint64_t>(Accum.EcotoneHard)));
    CHECK(Accum.Pairs > 0);
    CHECK(Accum.HardJumps * 1000 <= Accum.Pairs);
    CHECK(Accum.EcotonePairs > 0);
    CHECK(Accum.EcotoneHard * 100 <= Accum.EcotonePairs * 2);
}

TEST("world.settings_and_checksum")
{
    // 参数/版本契约 + 一次完整的区块校验和（--bench world 会打印 1000 区块的版本）。
    TerrainGenerator Generator(TestSeed);
    // turn 46 把 400 m 火山峰参数写进默认 Settings；Settings 清洗（TerrainGenerator.cpp:781）
    // 把上界夹到 30000 cm（300 m，int16 安全区内），所以 GetSettings() 读回的是 30000。
    CHECK_EQ(Generator.GetSettings().VolcanoPeakCm, static_cast<std::int32_t>(30000));
    CHECK_EQ(Generator.GetSettings().DesertTerraceStepCm, static_cast<std::int32_t>(500));
    CHECK_EQ(Generator.GetSettings().VolcanoTerraceStepCm, static_cast<std::int32_t>(600));

    ChunkTerrain Terrain;
    Generator.GenerateChunk({11, 13}, Terrain);
    std::uint64_t Checksum = 1469598103934665603ull;
    for (const std::int16_t Height : Terrain.HeightsCm)
    {
        Checksum = (Checksum ^ static_cast<std::uint16_t>(Height)) * 1099511628211ull;
    }
    for (const std::uint8_t Archetype : Terrain.ArchetypeIds)
    {
        Checksum = (Checksum ^ Archetype) * 1099511628211ull;
    }
    for (const BiomeWeights& Weights : Terrain.Weights)
    {
        for (const std::uint8_t Value : Weights.Value)
        {
            Checksum = (Checksum ^ Value) * 1099511628211ull;
        }
    }
    CHECK(Checksum != 0);
}
