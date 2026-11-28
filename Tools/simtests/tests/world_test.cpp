// world - S2 区块世界测试：确定性、群系覆盖率、矿脉、差分 RLE、区块容器与基准。
#include "TestMain.h"

#include "FactorySim/Core/World/Chunk.h"
#include "FactorySim/Core/World/ChunkCoord.h"
#include "FactorySim/Core/World/OreGenerator.h"
#include "FactorySim/Core/World/TerrainGenerator.h"
#include "FactorySim/Core/World/TileDiff.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace
{

using namespace World::WorldGen;

constexpr std::uint32_t TestSeed = 20261115u;

unsigned long long ToU64(std::uint64_t Value)
{
    return static_cast<unsigned long long>(Value);
}

void PrintBiomePercent(Biome BiomeValue, std::uint64_t Count, std::uint64_t Total)
{
    const double Percent = Total == 0 ? 0.0 : static_cast<double>(Count) * 100.0 / static_cast<double>(Total);
    std::printf(
        "  %-7.*s %8.2f%%  (%llu tiles)\n",
        static_cast<int>(BiomeKey(BiomeValue).size()),
        BiomeKey(BiomeValue).data(),
        Percent,
        ToU64(Count));
}

} // namespace

TEST("world.coords")
{
    CHECK_EQ(ChunkSizeMeters, 64);
    CHECK_EQ(TileSizeMeters, 1);
    CHECK_EQ(ChunkSizeTiles, 64);
    CHECK_EQ(TilesPerChunk, 4096);
    CHECK_EQ(TileSizeCm, 100);

    // 负坐标必须数学下取整，而不是向 0 截断。
    CHECK(WorldTileToChunk(0, 0) == (ChunkCoord{0, 0}));
    CHECK(WorldTileToChunk(63, 63) == (ChunkCoord{0, 0}));
    CHECK(WorldTileToChunk(64, 64) == (ChunkCoord{1, 1}));
    CHECK(WorldTileToChunk(-1, -1) == (ChunkCoord{-1, -1}));
    CHECK(WorldTileToChunk(-64, -64) == (ChunkCoord{-1, -1}));
    CHECK(WorldTileToChunk(-65, 63) == (ChunkCoord{-2, 0}));
    CHECK_EQ(static_cast<int>(FloorMod(-1, 64)), 63);

    CHECK(IsInsideChunk(0, 0));
    CHECK(IsInsideChunk(63, 63));
    CHECK(!IsInsideChunk(64, 0));
    CHECK(!IsInsideChunk(-1, 0));
    CHECK_EQ(LocalTileIndex(1, 2), static_cast<std::uint16_t>(2 * 64 + 1));
    CHECK_EQ(static_cast<int>(LocalTileX(LocalTileIndex(5, 7))), 5);
    CHECK_EQ(static_cast<int>(LocalTileY(LocalTileIndex(5, 7))), 7);
}

TEST("world.terrain_deterministic")
{
    TerrainGenerator First(TestSeed);
    TerrainGenerator Second(TestSeed);
    TerrainGenerator Other(TestSeed + 1u);

    ChunkTerrain A;
    ChunkTerrain B;
    ChunkTerrain C;
    ChunkTerrain Scratch;
    const ChunkCoord Coord{3, -2};

    First.GenerateChunk(Coord, A);
    Second.GenerateChunk(Coord, B);
    CHECK(A.Coord == Coord);
    CHECK(A.HeightsCm == B.HeightsCm);
    CHECK(A.Weights == B.Weights);

    // 先算别的区块再回来，不能受历史影响（无全局缓存/状态）。
    First.GenerateChunk({9, 9}, Scratch);
    First.GenerateChunk(Coord, B);
    CHECK(A.HeightsCm == B.HeightsCm);
    CHECK(A.Weights == B.Weights);

    Other.GenerateChunk(Coord, C);
    CHECK(std::memcmp(A.HeightsCm.data(), C.HeightsCm.data(), sizeof(A.HeightsCm)) != 0);
    CHECK(std::memcmp(A.Weights.data(), C.Weights.data(), sizeof(A.Weights)) != 0);

    // 每格权重和为 255；高度在 int16 的合法范围内。
    for (std::size_t Index = 0; Index < static_cast<std::size_t>(TilesPerChunk); ++Index)
    {
        CHECK_EQ(A.Weights[Index].Sum(), 255);
        CHECK(A.HeightsCm[Index] >= -32000);
        CHECK(A.HeightsCm[Index] <= 32000);
    }

    // 区块接缝：GenerateChunk 与全局单点采样必须给出同一地块的同一结果。
    ChunkTerrain Left;
    ChunkTerrain Right;
    First.GenerateChunk({0, 0}, Left);
    First.GenerateChunk({1, 0}, Right);
    CHECK_EQ(First.SampleHeightCm(63, 17), Left.GetHeight(63, 17));
    CHECK_EQ(First.SampleHeightCm(64, 17), Right.GetHeight(0, 17));
    CHECK(First.SampleBiomeWeights(64, 17) == Right.GetWeights(0, 17));
}

TEST("world.biome_coverage")
{
    // Z1（zelda-land-v15）：大陆尺度放大到 140 km 之后，单个 2 km 窗口只是一个「大洲
    // 内部」或「一片海」，群系占比天然是窗口相关的。所以这里改成在世界各处取 12 个
    // 256 m 窗口聚合 —— 仍然能挡住「某个群系彻底消失 / 参数漂移到单一群系」，
    // 又不会因为窗口落点而假失败。侵蚀残差只改厘米级高度，不影响群系分布，关掉省时。
    constexpr std::int32_t ChunksPerWindow = 4;
    constexpr std::int32_t WindowCount = 12;
    const std::int64_t WindowCenters[WindowCount][2] = {
        {0, 0},       {10240, 10240}, {-10240, 10240}, {10240, -10240},
        {-10240, -10240}, {25600, 0},  {0, 25600},     {-25600, 0},
        {0, -25600},  {32768, 32768}, {-32768, -32768}, {20480, -20480},
    };

    const bool bPreviousErosion = TerrainGenerator::IsErosionEnabled();
    TerrainGenerator::SetErosionEnabled(false);

    TerrainGenerator Generator(TestSeed);
    ChunkTerrain Terrain;
    std::array<std::uint64_t, BiomeCount> Counts{};
    std::uint64_t Total = 0;

    for (std::int32_t Window = 0; Window < WindowCount; ++Window)
    {
        const std::int32_t CenterChunkX = static_cast<std::int32_t>(WindowCenters[Window][0] / ChunkSizeTiles);
        const std::int32_t CenterChunkY = static_cast<std::int32_t>(WindowCenters[Window][1] / ChunkSizeTiles);
        for (std::int32_t ChunkY = CenterChunkY - ChunksPerWindow / 2;
             ChunkY < CenterChunkY + ChunksPerWindow / 2; ++ChunkY)
        {
            for (std::int32_t ChunkX = CenterChunkX - ChunksPerWindow / 2;
                 ChunkX < CenterChunkX + ChunksPerWindow / 2; ++ChunkX)
            {
                Generator.GenerateChunk({ChunkX, ChunkY}, Terrain);
                for (const BiomeWeights& Weights : Terrain.Weights)
                {
                    ++Counts[BiomeIndex(Weights.Dominant())];
                    ++Total;
                }
            }
        }
    }
    TerrainGenerator::SetErosionEnabled(bPreviousErosion);

    std::printf(
        "[world] biome coverage over %d windows x %d chunks (%llu tiles):\n",
        WindowCount,
        ChunksPerWindow * ChunksPerWindow,
        ToU64(Total));

    const double Ocean = static_cast<double>(Counts[BiomeIndex(Biome::Ocean)]) * 100.0 / static_cast<double>(Total);
    const double Plains = static_cast<double>(Counts[BiomeIndex(Biome::Plains)]) * 100.0 / static_cast<double>(Total);
    const double Forest = static_cast<double>(Counts[BiomeIndex(Biome::Forest)]) * 100.0 / static_cast<double>(Total);
    const double Desert = static_cast<double>(Counts[BiomeIndex(Biome::Desert)]) * 100.0 / static_cast<double>(Total);
    const double Volcano = static_cast<double>(Counts[BiomeIndex(Biome::Volcano)]) * 100.0 / static_cast<double>(Total);
    const double Alpine = static_cast<double>(Counts[BiomeIndex(Biome::Alpine)]) * 100.0 / static_cast<double>(Total);
    const double Lake = static_cast<double>(Counts[BiomeIndex(Biome::Lake)]) * 100.0 / static_cast<double>(Total);

    for (std::size_t Index = 0; Index < BiomeCount; ++Index)
    {
        PrintBiomePercent(static_cast<Biome>(Index), Counts[Index], Total);
        CHECK(Counts[Index] > 0);
    }

    // 区间是「世界分布合理」的回归门：v15 实测 12 窗口聚合值留了足够宽的余量，
    // 但仍能挡住参数漂移把某个群系挤掉（例如森林归零、海洋消失）。
    CHECK(Ocean >= 12.0 && Ocean <= 55.0);
    CHECK(Plains >= 10.0 && Plains <= 45.0);
    CHECK(Forest >= 6.0 && Forest <= 35.0);
    CHECK(Desert >= 3.0 && Desert <= 30.0);
    CHECK(Volcano >= 0.5 && Volcano <= 15.0);
    CHECK(Alpine >= 0.5 && Alpine <= 20.0);
    CHECK(Lake >= 0.5 && Lake <= 15.0);
    // 七个群系是完备划分，覆盖率之和必须是 100%。
    double Sum = 0.0;
    for (std::size_t Index = 0; Index < BiomeCount; ++Index)
    {
        Sum += static_cast<double>(Counts[Index]) * 100.0 / static_cast<double>(Total);
    }
    CHECK(Sum >= 99.9);
}

TEST("world.ore_generation")
{
    TerrainGenerator TerrainGeneratorInstance(TestSeed);
    OreGenerator OreGeneratorInstance(TestSeed);
    ChunkTerrain Terrain;
    ChunkOres Ores;
    ChunkOres Again;

    const ChunkCoord Sample{4, 5};
    TerrainGeneratorInstance.GenerateChunk(Sample, Terrain);
    OreGeneratorInstance.GenerateChunk(Terrain, Ores);
    OreGeneratorInstance.GenerateChunk(Terrain, Again);
    CHECK(Ores == Again);
    CHECK(Ores.Coord == Sample);
    CHECK(Ores.Veins.size() <= OreGeneratorInstance.GetSettings().MaxVeinsPerChunk);

    // 矿脉不可抽干（默认）：采出照常给出产量，但储量不减少（只作富集度）。
    if (!Ores.Veins.empty())
    {
        const std::int32_t Before = Ores.TotalReserve();
        CHECK(Ores.Veins[0].bInexhaustible);
        CHECK_EQ(Ores.ExtractFromVein(0, 10), 10);
        CHECK_EQ(Ores.TotalReserve(), Before);
        CHECK_EQ(Ores.ExtractFromVein(0, 1000000), 1000000);
        CHECK_EQ(Ores.TotalReserve(), Before);
    }

    // 有限储量（设定关闭时）：提取会递减，且不会减成负数。
    OreSettings FiniteSettings;
    FiniteSettings.bInexhaustibleVeins = false;
    OreGenerator FiniteOres(TestSeed, FiniteSettings);
    ChunkOres Finite;
    FiniteOres.GenerateChunk(Terrain, Finite);
    if (!Finite.Veins.empty())
    {
        CHECK(!Finite.Veins[0].bInexhaustible);
        const std::int32_t Before = Finite.TotalReserve();
        const std::int32_t Taken = Finite.ExtractFromVein(0, 10);
        CHECK(Taken > 0);
        CHECK_EQ(Finite.TotalReserve(), Before - Taken);
        Finite.ExtractFromVein(0, 1000000);
        CHECK_EQ(Finite.Veins[0].Reserve, 0);
        CHECK_EQ(Finite.ExtractFromVein(0, 1), 0);
    }

    constexpr std::int32_t ChunksPerAxis = 16;
    constexpr std::int32_t HalfAxis = ChunksPerAxis / 2;

    // Z1：v15 的出生地大陆架把原点 ±2.6 km 变成强制平原，原来的 24×24 区块窗口整块落在
    // 这里，火山/沙漠群系一条矿脉都采不到。改成三个确定性窗口：出生点、就近找到的火山格、
    // 就近找到的沙漠格（扫描出来的位置，不是硬编码坐标）。
    std::array<std::array<std::int32_t, 2>, 3> Windows{};
    Windows[0] = {0, 0};
    Windows[1] = {0, 0};
    Windows[2] = {0, 0};
    {
        bool bFoundVolcano = false;
        bool bFoundDesert = false;
        for (std::int32_t Radius = 2048; Radius <= 65536 && !(bFoundVolcano && bFoundDesert); Radius *= 2)
        {
            for (std::int32_t Y = -Radius; Y <= Radius && !(bFoundVolcano && bFoundDesert); Y += 512)
            {
                for (std::int32_t X = -Radius; X <= Radius; X += 512)
                {
                    const FTerrainSample Sample = TerrainGeneratorInstance.SampleTile(X, Y);
                    const Biome Dominant = Sample.Weights.Dominant();
                    if (!bFoundVolcano && Dominant == Biome::Volcano)
                    {
                        Windows[1] = {X / ChunkSizeTiles, Y / ChunkSizeTiles};
                        bFoundVolcano = true;
                    }
                    else if (!bFoundDesert && Dominant == Biome::Desert)
                    {
                        Windows[2] = {X / ChunkSizeTiles, Y / ChunkSizeTiles};
                        bFoundDesert = true;
                    }
                    if (bFoundVolcano && bFoundDesert)
                    {
                        break;
                    }
                }
            }
        }
        std::printf("[world] ore windows: base(0,0) volcano(%d,%d) desert(%d,%d)\n", Windows[1][0],
                    Windows[1][1], Windows[2][0], Windows[2][1]);
    }
    std::array<std::uint64_t, OreTypeCount> TypeCounts{};
    std::array<std::uint64_t, BiomeCount> VeinCountsByBiome{};
    std::uint64_t TotalVeins = 0;
    std::uint64_t TotalLandChunks = 0;
    std::uint64_t TotalOceanChunks = 0;
    std::uint64_t MaxVeinsInChunk = 0;
    std::uint64_t MinVeinsInLandChunks = 1000;

    for (const auto& Window : Windows)
    {
    for (std::int32_t ChunkY = Window[1] - HalfAxis; ChunkY < Window[1] + HalfAxis; ++ChunkY)
    {
        for (std::int32_t ChunkX = Window[0] - HalfAxis; ChunkX < Window[0] + HalfAxis; ++ChunkX)
        {
            TerrainGeneratorInstance.GenerateChunk({ChunkX, ChunkY}, Terrain);
            OreGeneratorInstance.GenerateChunk(Terrain, Ores);
            CHECK(Ores.Veins.size() <= OreGeneratorInstance.GetSettings().MaxVeinsPerChunk);
            TotalVeins += Ores.Veins.size();
            MaxVeinsInChunk = std::max<std::uint64_t>(MaxVeinsInChunk, Ores.Veins.size());

            std::uint32_t LandTiles = 0;
            for (const BiomeWeights& Weights : Terrain.Weights)
            {
                if (IsLandBiome(Weights.Dominant()))
                {
                    ++LandTiles;
                }
            }

            if (LandTiles == 0)
            {
                ++TotalOceanChunks;
                CHECK(Ores.Veins.empty());
            }
            else
            {
                ++TotalLandChunks;
                MinVeinsInLandChunks = std::min<std::uint64_t>(MinVeinsInLandChunks, Ores.Veins.size());
            }

            std::uint32_t OreTilesWithOre = 0;
            for (std::uint8_t Code : Ores.TileOre)
            {
                CHECK(Code == ChunkOres::NoOre || Code < static_cast<std::uint8_t>(OreTypeCount));
                if (Code != ChunkOres::NoOre)
                {
                    ++OreTilesWithOre;
                }
            }

            std::uint32_t TilesInVeins = 0;
            for (const OreVein& Vein : Ores.Veins)
            {
                CHECK(Vein.Reserve > 0);
                CHECK(Vein.Reserve <= static_cast<std::int32_t>(Vein.TileCount) *
                                           OreGeneratorInstance.GetSettings().MaxReservePerTile);
                CHECK(Vein.TileCount > 0);
                CHECK(Vein.CenterBiome != Biome::Ocean);
                TilesInVeins += Vein.TileCount;
                ++TypeCounts[static_cast<std::size_t>(Vein.Type)];
                ++VeinCountsByBiome[BiomeIndex(Vein.CenterBiome)];
                // 伴生矿按现实比例：占比在 0..100 之间，且不超过主矿地块数。
                if (Vein.bHasCompanion)
                {
                    CHECK(Vein.CompanionTiles > 0);
                    CHECK(Vein.CompanionTiles <= Vein.TileCount);
                    CHECK(Vein.CompanionReserve > 0);
                    CHECK(Vein.CompanionType != Vein.Type);
                }
            }
            // 清单第 4 项：矿脉可重合后，TileOre（主矿）地块数 <= 各矿脉地块数之和；
            // TileOreMask（全部矿种掩码）地块数则与「被任一矿脉覆盖的地块数」一致。
            CHECK(OreTilesWithOre <= TilesInVeins);
            std::uint32_t MaskTiles = 0;
            for (std::uint16_t Mask : Ores.TileOreMask)
            {
                if (Mask != 0)
                {
                    ++MaskTiles;
                }
            }
            CHECK(MaskTiles >= OreTilesWithOre);
            CHECK(MaskTiles <= TilesInVeins);

            // 矿必须落在陆地上（海岸线附近的海洋地块要跳过）。
            for (std::int32_t Tile = 0; Tile < TilesPerChunk; ++Tile)
            {
                if (Ores.TileOre[static_cast<std::size_t>(Tile)] == ChunkOres::NoOre)
                {
                    continue;
                }
                CHECK(IsLandBiome(Terrain.GetDominantBiome(
                    static_cast<std::uint8_t>(Tile % ChunkSizeTiles),
                    static_cast<std::uint8_t>(Tile / ChunkSizeTiles))));
            }
        }
    }
    }

    std::printf(
        "[world] ore sample: %d chunks (%llu land / %llu ocean), %llu veins, avg %.2f/chunk, max %llu\n",
        ChunksPerAxis * ChunksPerAxis * static_cast<std::int32_t>(Windows.size()),
        ToU64(TotalLandChunks),
        ToU64(TotalOceanChunks),
        ToU64(TotalVeins),
        TotalLandChunks == 0 ? 0.0 : static_cast<double>(TotalVeins) / static_cast<double>(TotalLandChunks),
        ToU64(MaxVeinsInChunk));
    for (std::size_t Index = 0; Index < OreTypeCount; ++Index)
    {
        std::printf(
            "  %-6.*s %5llu veins\n",
            static_cast<int>(OreTypeKey(static_cast<OreType>(Index)).size()),
            OreTypeKey(static_cast<OreType>(Index)).data(),
            ToU64(TypeCounts[Index]));
        CHECK(TypeCounts[Index] > 0);
    }

    // 群系梯度：稀有矿在火山权重最高、石油在沙漠权重最高，且样本里真的出现。
    CHECK(OreWeight(Biome::Volcano, OreType::Monazite) > OreWeight(Biome::Plains, OreType::Monazite));
    CHECK(OreWeight(Biome::Desert, OreType::Oilsands) > OreWeight(Biome::Forest, OreType::Oilsands));
    CHECK(VeinCountsByBiome[BiomeIndex(Biome::Volcano)] > 0);
    CHECK(VeinCountsByBiome[BiomeIndex(Biome::Desert)] > 0);

    // 不同种子必须给出不同的矿脉布局（抽 8 个区块，至少一个不同）。
    OreGenerator OtherSeed(TestSeed + 1u);
    bool bAnyDifferent = false;
    for (std::int32_t Offset = 0; Offset < 8; ++Offset)
    {
        TerrainGeneratorInstance.GenerateChunk({Offset - 4, 2}, Terrain);
        OreGeneratorInstance.GenerateChunk(Terrain, Ores);
        OtherSeed.GenerateChunk(Terrain, Again);
        if (!(Ores == Again))
        {
            bAnyDifferent = true;
        }
    }
    CHECK(bAnyDifferent);
    CHECK(TotalLandChunks > 0);
    CHECK(MinVeinsInLandChunks <= OreGeneratorInstance.GetSettings().MaxVeinsPerChunk);
    // 矿脉数量区间：每个陆地区块平均至少 1 条，且不超过配置上限。
    CHECK(TotalVeins >= TotalLandChunks);
    CHECK(TotalVeins <= TotalLandChunks * OreGeneratorInstance.GetSettings().MaxVeinsPerChunk);
}

TEST("world.ore_companion_and_overlap")
{
    // 清单第 4 项：矿脉重合 + 伴生矿（现实共生组合按比例）的确定性验收。
    TerrainGenerator TerrainGen(TestSeed);
    ChunkTerrain Terrain;

    OreSettings LegacySettings;
    LegacySettings.bAllowVeinOverlap = false;
    LegacySettings.bGenerateCompanion = false;
    OreGenerator LegacyOres(TestSeed, LegacySettings);
    OreGenerator NewOres(TestSeed);

    std::uint64_t CompanionVeins = 0;
    std::uint64_t OverlapTiles = 0; // 主矿位掩码里出现 >1 个 bit 的地块
    std::uint64_t CheckedChunks = 0;
    // 按主矿种聚合伴生地块占比（单条小矿脉统计波动大，聚合后才贴近现实比例）。
    std::array<std::uint64_t, OreTypeCount> CompanionTilesByType{};
    std::array<std::uint64_t, OreTypeCount> TotalTilesByType{};
    for (std::int32_t ChunkY = -8; ChunkY < 8; ++ChunkY)
    {
        for (std::int32_t ChunkX = -8; ChunkX < 8; ++ChunkX)
        {
            const ChunkCoord Coord{ChunkX, ChunkY};
            TerrainGen.GenerateChunk(Coord, Terrain);
            ChunkOres Legacy;
            ChunkOres Fresh;
            LegacyOres.GenerateChunk(Terrain, Legacy);
            NewOres.GenerateChunk(Terrain, Fresh);
            ++CheckedChunks;

            // 伴生矿：共生矿种按现实组合，占比 0..100。
            for (const OreVein& Vein : Fresh.Veins)
            {
                TotalTilesByType[static_cast<std::size_t>(Vein.Type)] += Vein.TileCount;
                if (Vein.bHasCompanion)
                {
                    ++CompanionVeins;
                    CHECK(Vein.CompanionType == CompanionFor(Vein.Type).Companion);
                    CHECK(Vein.CompanionType != Vein.Type);
                    CHECK(Vein.CompanionTiles > 0);
                    CHECK(Vein.CompanionTiles <= Vein.TileCount);
                    CompanionTilesByType[static_cast<std::size_t>(Vein.Type)] += Vein.CompanionTiles;
                }
            }

            // 位掩码包含主矿：每个 TileOre 非 NoOre 的地块，其 bit 必在 TileOreMask 中。
            for (std::size_t Tile = 0; Tile < TilesPerChunk; ++Tile)
            {
                if (Fresh.TileOre[Tile] != ChunkOres::NoOre)
                {
                    CHECK((Fresh.TileOreMask[Tile] &
                           ChunkOres::OreBit(static_cast<OreType>(Fresh.TileOre[Tile]))) != 0);
                }
                // 一个地块同时含两种矿（重合或伴生）→ 掩码里 >=2 bit。
                std::uint16_t Mask = Fresh.TileOreMask[Tile];
                int Bits = 0;
                while (Mask != 0)
                {
                    Bits += Mask & 1u;
                    Mask >>= 1;
                }
                if (Bits > 1)
                {
                    ++OverlapTiles;
                }
                // 旧规则：矿脉不重合，主矿地块数 == 各矿脉地块数之和；新规则 >=。
                CHECK(Legacy.TileOre[Tile] == ChunkOres::NoOre ||
                      Legacy.TileOre[Tile] < static_cast<std::uint8_t>(OreTypeCount));
            }
        }
    }

    // 现实比例验收（按矿种聚合）：伴生地块 / 主矿地块 ≈ CompanionByOre 的占比（±4%）。
    for (std::size_t Type = 0; Type < OreTypeCount; ++Type)
    {
        if (TotalTilesByType[Type] < 200)
        {
            continue;
        }
        const double Ratio =
            100.0 * static_cast<double>(CompanionTilesByType[Type]) /
            static_cast<double>(TotalTilesByType[Type]);
        const double Expected = static_cast<double>(CompanionFor(static_cast<OreType>(Type)).RatioPercent);
        std::printf("[world] companion %.*s: %.1f%% (expect %.0f%%)\n",
                    static_cast<int>(OreTypeKey(static_cast<OreType>(Type)).size()),
                    OreTypeKey(static_cast<OreType>(Type)).data(), Ratio, Expected);
        CHECK(Ratio >= Expected - 4.0);
        CHECK(Ratio <= Expected + 4.0);
    }

    std::printf("[world] ore companion/overlap: %llu chunks, %llu companion veins, %llu multi-ore tiles\n",
                ToU64(CheckedChunks), ToU64(CompanionVeins), ToU64(OverlapTiles));
    CHECK(CompanionVeins > 0);
    CHECK(OverlapTiles > 0);
}

TEST("world.ore_vein_tile_lists_consistent")
{
    // 清单第 4 项：矿脉地块表、掩码位与伴生产量口径一致（采矿、小矿簇、伴生副产都依赖这些表）。
    for (std::size_t Type = 0; Type < OreTypeCount; ++Type)
    {
        const CompanionRule Rule = CompanionFor(static_cast<OreType>(Type));
        CHECK(Rule.RatioPercent <= 100);
        CHECK(Rule.YieldPercent >= 1);
        CHECK(Rule.YieldPercent <= 40); // 伴生是副产：单地块产量不超过主矿的 40%
    }
    CHECK(CompanionFor(OreType::Monazite).Companion == OreType::Pitchblende); // GTNH：独居石含钍/铀，稀土与铀共生于碳酸岩/伟晶岩

    TerrainGenerator TerrainGen(TestSeed);
    ChunkTerrain Terrain;
    OreGenerator Ores(TestSeed);
    std::uint64_t CheckedVeins = 0;
    for (std::int32_t ChunkY = -4; ChunkY < 4; ++ChunkY)
    {
        for (std::int32_t ChunkX = -4; ChunkX < 4; ++ChunkX)
        {
            TerrainGen.GenerateChunk(ChunkCoord{ChunkX, ChunkY}, Terrain);
            ChunkOres Chunk;
            Ores.GenerateChunk(Terrain, Chunk);
            for (const OreVein& Vein : Chunk.Veins)
            {
                ++CheckedVeins;
                CHECK(Vein.Reserve > 0);
                CHECK(Vein.MainTileIndices.size() == static_cast<std::size_t>(Vein.TileCount));
                for (std::uint16_t Tile : Vein.MainTileIndices)
                {
                    CHECK(Vein.CoversMainTile(Tile));
                    CHECK((Chunk.TileOreMask[Tile] & ChunkOres::OreBit(Vein.Type)) != 0);
                }

                if (Vein.bHasCompanion)
                {
                    CHECK(Vein.CompanionType == CompanionFor(Vein.Type).Companion);
                    CHECK(Vein.CompanionTileIndices.size() == static_cast<std::size_t>(Vein.CompanionTiles));
                    CHECK(Vein.CompanionReserve > 0);
                    CHECK(Vein.CompanionReserve < Vein.Reserve);
                    for (std::uint16_t Tile : Vein.CompanionTileIndices)
                    {
                        CHECK(Vein.HasCompanionTile(Tile));
                        CHECK(Vein.CoversMainTile(Tile)); // 伴生矿只出现在本矿脉的主矿地块里
                        CHECK((Chunk.TileOreMask[Tile] & ChunkOres::OreBit(Vein.CompanionType)) != 0);
                    }
                }
                else
                {
                    CHECK(Vein.CompanionTileIndices.empty());
                    CHECK(Vein.CompanionReserve == 0);
                }
            }
        }
    }
    std::printf("[world] vein tile lists checked: %llu veins\n", ToU64(CheckedVeins));
    CHECK(CheckedVeins > 0);
}

TEST("world.tile_diff")
{
    TileDiff Diff;
    CHECK(Diff.Empty());
    CHECK_EQ(Diff.ModifiedCount(), 0u);
    CHECK_EQ(Diff.GetAt(10, 10), PristineTile);

    const std::vector<std::uint8_t> EmptyBytes = Diff.EncodeRle();
    CHECK_EQ(EmptyBytes.size(), 3u);
    CHECK_EQ(EmptyBytes[0], static_cast<std::uint8_t>(0x00));
    CHECK_EQ(EmptyBytes[1], static_cast<std::uint8_t>(0x10));
    CHECK_EQ(EmptyBytes[2], static_cast<std::uint8_t>(0x00));

    TileDiff Decoded;
    CHECK(TileDiff::DecodeRle(EmptyBytes, Decoded));
    CHECK(Decoded.Empty());

    CHECK(Diff.SetAt(10, 10, 2));
    CHECK(Diff.SetAt(11, 10, 2));
    CHECK(Diff.SetAt(12, 10, 2));
    CHECK(Diff.Set(static_cast<std::uint16_t>(4000), 7));
    CHECK_EQ(Diff.ModifiedCount(), 4u);
    CHECK_EQ(Diff.GetAt(10, 10), 2);
    CHECK_EQ(Diff.Get(static_cast<std::uint16_t>(4000)), 7);
    CHECK_EQ(Diff.Apply(LocalTileIndex(10, 10), 9), 2);
    CHECK_EQ(Diff.Apply(LocalTileIndex(20, 20), 9), 9);

    std::array<std::uint8_t, TilesPerChunk> Tiles{};
    Tiles.fill(5);
    CHECK(Diff.ApplyTo(Tiles));
    CHECK_EQ(Tiles[LocalTileIndex(10, 10)], 2);
    CHECK_EQ(Tiles[LocalTileIndex(20, 20)], 5);

    const std::vector<std::uint8_t> Bytes = Diff.EncodeRle();
    CHECK(Bytes.size() >= TileRleRecordSize);
    CHECK(Bytes.size() < static_cast<std::size_t>(TilesPerChunk));

    TileDiff RoundTrip;
    CHECK(TileDiff::DecodeRle(Bytes, RoundTrip));
    CHECK(RoundTrip.GetEdits() == Diff.GetEdits());

    std::array<std::uint8_t, TilesPerChunk> Raw{};
    CHECK(DecodeTileRle(Bytes, Raw));
    CHECK_EQ(Raw[LocalTileIndex(10, 10)], 2);
    CHECK_EQ(Raw[LocalTileIndex(20, 20)], 0);
    CHECK_EQ(Raw[4000], 7);

    // 全图一个值 → 一条 run。
    std::array<std::uint8_t, TilesPerChunk> Full{};
    Full.fill(3);
    const std::vector<std::uint8_t> FullBytes = EncodeTileRle(Full);
    CHECK_EQ(FullBytes.size(), 3u);
    const TileDiff FullDiff = TileDiff::FromTiles(Full);
    CHECK_EQ(FullDiff.ModifiedCount(), static_cast<std::size_t>(TilesPerChunk));
    CHECK_EQ(FullDiff.EncodeRle().size(), 3u);

    // 撤销一条改动。
    CHECK(Diff.SetAt(10, 10, 0));
    CHECK(!Diff.IsModified(LocalTileIndex(10, 10)));
    CHECK_EQ(Diff.ModifiedCount(), 3u);

    // 解码失败路径：空、截断、0 长度、覆盖不足、越界、尾部多余。
    std::string Error;
    CHECK(!TileDiff::DecodeRle(std::span<const std::uint8_t>{}, RoundTrip, &Error));
    CHECK(!Error.empty());

    const std::array<std::uint8_t, 2> Truncated{0x00, 0x10};
    CHECK(!TileDiff::DecodeRle(Truncated, RoundTrip, &Error));

    const std::array<std::uint8_t, 3> ZeroRun{0x00, 0x00, 0x00};
    CHECK(!TileDiff::DecodeRle(ZeroRun, RoundTrip, &Error));

    const std::array<std::uint8_t, 3> ShortCoverage{0x10, 0x00, 0x00};
    CHECK(!TileDiff::DecodeRle(ShortCoverage, RoundTrip, &Error));

    const std::array<std::uint8_t, 6> OverflowGrid{0x00, 0x10, 0x00, 0x01, 0x00, 0x01};
    CHECK(!TileDiff::DecodeRle(OverflowGrid, RoundTrip, &Error));

    const std::array<std::uint8_t, 4> TrailingByte{0x00, 0x10, 0x00, 0x00};
    CHECK(!TileDiff::DecodeRle(TrailingByte, RoundTrip, &Error));

    const std::array<TileEdit, 2> DuplicateEdits{TileEdit{5, 1}, TileEdit{5, 2}};
    CHECK(!TileDiff::FromEdits(DuplicateEdits, RoundTrip, &Error));

    const std::array<TileEdit, 1> ZeroEdit{TileEdit{5, 0}};
    CHECK(!TileDiff::FromEdits(ZeroEdit, RoundTrip, &Error));

    const std::array<TileEdit, 1> OutOfRange{TileEdit{static_cast<std::uint16_t>(TilesPerChunk), 1}};
    CHECK(!TileDiff::FromEdits(OutOfRange, RoundTrip, &Error));

    const std::array<TileEdit, 2> Unsorted{TileEdit{9, 1}, TileEdit{3, 2}};
    TileDiff Sorted;
    CHECK(TileDiff::FromEdits(Unsorted, Sorted, &Error));
    REQUIRE(Sorted.ModifiedCount() == 2u);
    CHECK_EQ(Sorted.GetEdits()[0].Tile, static_cast<std::uint16_t>(3));
    CHECK_EQ(Sorted.GetEdits()[1].Tile, static_cast<std::uint16_t>(9));
}

TEST("world.chunk_container")
{
    using namespace World::Data;

    Chunk Container;
    Container.Coord = ChunkCoord{1, 2};
    CHECK(!Container.bGenerated);
    CHECK(!Container.Dirty.Any());

    const MachineDef* Smelter = FindMachineDef("furnace");
    REQUIRE(Smelter != nullptr);
    CHECK_EQ(Smelter->Width, static_cast<std::uint8_t>(2));
    CHECK_EQ(Smelter->Height, static_cast<std::uint8_t>(2));

    MachinePlacement Machine;
    Machine.DefId = Smelter->Id;
    Machine.X = 10;
    Machine.Y = 10;
    CHECK(Container.AddMachine(Machine));
    CHECK_EQ(Container.Machines.size(), 1u);
    CHECK(Container.Dirty.bEntities);
    CHECK(Container.Dirty.bSave);

    Container.Dirty.Clear();
    CHECK(!Container.Dirty.Any());
    CHECK(Container.FindMachineAt(10, 10) != nullptr);
    CHECK(Container.FindMachineAt(11, 11) != nullptr);
    CHECK(Container.FindMachineAt(12, 12) == nullptr);

    MachinePlacement Overlap = Machine;
    Overlap.X = 11;
    CHECK(!Container.AddMachine(Overlap));
    CHECK_EQ(Container.Machines.size(), 1u);

    MachinePlacement Outside = Machine;
    Outside.X = 63;
    Outside.Y = 63;
    CHECK(!Container.AddMachine(Outside));

    MachinePlacement BadRotation = Machine;
    BadRotation.Rotation = 9;
    CHECK(!Container.AddMachine(BadRotation));

    BeltPlacement Belt;
    Belt.Tile = LocalTileIndex(10, 10);
    CHECK(!Container.AddBelt(Belt)); // 机器占着

    Belt.Tile = LocalTileIndex(20, 20);
    Belt.Direction = 1;
    Belt.Tier = 2;
    CHECK(Container.AddBelt(Belt));
    CHECK(Container.FindBeltAt(Belt.Tile) != nullptr);
    CHECK(Container.IsTileOccupied(20, 20));
    CHECK(!Container.AddBelt(Belt)); // 同格重复

    BeltPlacement BadTier = Belt;
    BadTier.Tile = LocalTileIndex(21, 21);
    BadTier.Tier = 4;
    CHECK(!Container.AddBelt(BadTier));

    BeltPlacement BadDirection = Belt;
    BadDirection.Tile = LocalTileIndex(22, 22);
    BadDirection.Direction = 7;
    CHECK(!Container.AddBelt(BadDirection));

    CHECK(Container.RemoveMachine(0));
    CHECK(!Container.RemoveMachine(0));
    CHECK(Container.FindMachineAt(10, 10) == nullptr);

    CHECK(Container.RemoveBelt(Belt.Tile));
    CHECK(!Container.RemoveBelt(Belt.Tile));

    Container.TerrainDiff.SetAt(5, 5, 3);
    Container.MarkTerrainDirty();
    CHECK(Container.Dirty.bTerrain);
    CHECK(Container.Dirty.bSave);
    CHECK_EQ(Container.TerrainDiff.GetAt(5, 5), 3);

    Container.Clear();
    CHECK(Container.Machines.empty());
    CHECK(Container.Belts.empty());
    CHECK(Container.TerrainDiff.Empty());
    CHECK(!Container.bGenerated);
    CHECK(!Container.Dirty.Any());
}

BENCH("world")
{
    constexpr std::int32_t ChunkCount = 1000;

    TerrainGenerator Terrain(TestSeed);
    OreGenerator Ores(TestSeed);
    ChunkTerrain Chunk;
    ChunkOres OreChunk;

    std::uint64_t Checksum = 1469598103934665603ull;
    std::uint64_t TotalVeins = 0;

    const auto Start = std::chrono::steady_clock::now();
    for (std::int32_t Index = 0; Index < ChunkCount; ++Index)
    {
        const ChunkCoord Coord{Index % 40 - 20, Index / 40 - 12};
        Terrain.GenerateChunk(Coord, Chunk);
        Ores.GenerateChunk(Chunk, OreChunk);

        for (const std::int16_t Height : Chunk.HeightsCm)
        {
            Checksum = (Checksum ^ static_cast<std::uint16_t>(Height)) * 1099511628211ull;
        }
        for (const BiomeWeights& Weights : Chunk.Weights)
        {
            Checksum = (Checksum ^ Weights[Biome::Ocean]) * 1099511628211ull;
        }
        for (const OreVein& Vein : OreChunk.Veins)
        {
            Checksum = (Checksum ^ Vein.VeinId) * 1099511628211ull;
        }
        TotalVeins += OreChunk.Veins.size();
    }
    const auto End = std::chrono::steady_clock::now();
    const double TotalMs = std::chrono::duration<double, std::milli>(End - Start).count();

    std::printf(
        "[world] bench: %d chunks, %llu tiles, %llu veins\n",
        ChunkCount,
        ToU64(static_cast<std::uint64_t>(ChunkCount) * TilesPerChunk),
        ToU64(TotalVeins));
    std::printf(
        "[world] bench: %.3f ms total, %.3f ms/chunk, %.1f ns/tile, checksum %016llx\n",
        TotalMs,
        TotalMs / static_cast<double>(ChunkCount),
        TotalMs * 1000.0 * 1000.0 / (static_cast<double>(ChunkCount) * TilesPerChunk),
        ToU64(Checksum));
}
