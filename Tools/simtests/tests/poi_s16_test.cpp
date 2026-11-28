// world - S16 群系 POI 测试：9 个手工模板、陆地/出生点约束、2 km 任意方向 ≥3 个、
// 确定性、区块查询与格点查询一致、密度与多样性。
//
// 与 world_test.cpp / world_s21_test.cpp 同一个测试二进制（CMake glob tests/*.cpp）。
// 只依赖公开 API（TerrainGenerator / PoiGenerator），不 include 任何 UE 头。
#include "TestMain.h"

#include "FactorySim/Core/World/ChunkCoord.h"
#include "FactorySim/Core/World/PoiGenerator.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace
{

using namespace World::WorldGen;

constexpr std::uint32_t TestSeed = 20261117u;

double DistanceToSegmentCm(double PointX, double PointY, double AX, double AY, double BX, double BY)
{
    const double DeltaX = BX - AX;
    const double DeltaY = BY - AY;
    const double LengthSq = DeltaX * DeltaX + DeltaY * DeltaY;
    if (LengthSq <= 1.0e-6)
    {
        return std::hypot(PointX - AX, PointY - AY);
    }
    double T = ((PointX - AX) * DeltaX + (PointY - AY) * DeltaY) / LengthSq;
    T = std::clamp(T, 0.0, 1.0);
    const double ClosestX = AX + DeltaX * T;
    const double ClosestY = AY + DeltaY * T;
    return std::hypot(PointX - ClosestX, PointY - ClosestY);
}

} // namespace

TEST("poi.templates")
{
    CHECK_EQ(PoiTemplateCount, 9u);
    CHECK_EQ(static_cast<int>(PoiKindCount), 3);
    CHECK_EQ(static_cast<int>(PoiPartKindCount), 12);

    std::array<std::string_view, 3> KindKeys{"probe", "ruins", "camp"};
    for (std::size_t KindIndex = 0; KindIndex < PoiKindCount; ++KindIndex)
    {
        const PoiKind Kind = static_cast<PoiKind>(KindIndex);
        CHECK(PoiKindKey(Kind) == KindKeys[KindIndex]);
        CHECK(!PoiKindDisplayName(Kind).empty());
        int KindTemplates = 0;
        for (const PoiTemplate& Template : PoiTemplates)
        {
            KindTemplates += Template.Kind == Kind ? 1 : 0;
        }
        CHECK_EQ(KindTemplates, 3);

        // 每个大类在每个主群系里都至少有 1 个可用模板（三群系都能遇到该类别）。
        for (std::size_t BiomeIndexValue = 0; BiomeIndexValue < 3; ++BiomeIndexValue)
        {
            const Biome TestBiome = static_cast<Biome>(BiomeIndexValue);
            int Usable = 0;
            for (const PoiTemplate& Template : PoiTemplates)
            {
                if (Template.Kind == Kind && (Template.BiomeMask & BiomeBit(TestBiome)) != 0)
                {
                    ++Usable;
                }
            }
            CHECK(Usable >= 1);
        }
    }

    int Blueprints = 0;
    int Consumables = 0;
    int TerminalTexts = 0;
    for (const PoiTemplate& Template : PoiTemplates)
    {
        CHECK(!Template.Key.empty());
        CHECK(!Template.DisplayName.empty());
        CHECK(!Template.LootText.empty());
        CHECK(Template.PartCount >= 4);
        CHECK(Template.PartCount <= static_cast<int>(Template.Parts.size()));
        CHECK(Template.BiomeMask != 0);

        int Interactables = 0;
        for (int PartIndex = 0; PartIndex < Template.PartCount; ++PartIndex)
        {
            const PoiPart& Part = Template.Parts[static_cast<std::size_t>(PartIndex)];
            CHECK(static_cast<int>(Part.Kind) >= 0);
            CHECK(static_cast<std::size_t>(Part.Kind) < PoiPartKindCount);
            CHECK(!PoiPartKindKey(Part.Kind).empty());
            CHECK(Part.ScalePercent >= 50);
            CHECK(Part.ScalePercent <= 250);
            const double RadiusCm = std::hypot(static_cast<double>(Part.OffsetXCm),
                                               static_cast<double>(Part.OffsetYCm));
            CHECK(RadiusCm <= 450.0);
            if (Part.bInteractable)
            {
                ++Interactables;
            }
        }
        // 每个模板恰好一个可交互零件（掉蓝图/消耗品/终端文本）。
        CHECK_EQ(Interactables, 1);

        switch (Template.LootKind)
        {
        case PoiLootKind::Blueprint:
            ++Blueprints;
            CHECK(Template.LootItemId != World::Data::InvalidId);
            CHECK(Template.LootCount > 0);
            break;
        case PoiLootKind::Consumable:
            ++Consumables;
            CHECK(Template.LootItemId != World::Data::InvalidId);
            CHECK(Template.LootCount > 0);
            break;
        case PoiLootKind::TerminalText:
            ++TerminalTexts;
            break;
        }
        CHECK(!PoiLootKindKey(Template.LootKind).empty());
    }
    // 三类占位奖励都覆盖到（蓝图/消耗品/终端文本）。
    CHECK(Blueprints >= 3);
    CHECK(Consumables >= 3);
    CHECK(TerminalTexts >= 3);

    const PoiKind KindsOfTemplate[9] = {
        PoiTemplates[0].Kind, PoiTemplates[1].Kind, PoiTemplates[2].Kind, PoiTemplates[3].Kind,
        PoiTemplates[4].Kind, PoiTemplates[5].Kind, PoiTemplates[6].Kind, PoiTemplates[7].Kind,
        PoiTemplates[8].Kind};
    for (std::size_t Index = 0; Index < PoiTemplateCount; ++Index)
    {
        CHECK_EQ(static_cast<int>(KindsOfTemplate[Index]),
                 static_cast<int>(static_cast<PoiKind>(Index / 3)));
    }
    std::printf("[poi] templates: %zu total, blueprint=%d consumable=%d terminal=%d\n",
                PoiTemplateCount, Blueprints, Consumables, TerminalTexts);
}

TEST("poi.settings")
{
    const PoiGenerator Default(TestSeed);
    CHECK_EQ(Default.GetSeed(), TestSeed);
    // Z1：格点 256 → 320 m（加权接受后密度 ~590/100km²，见 Z1 报告 POI 密度表）。
    CHECK_EQ(Default.GetSettings().CellSizeTiles, 320);
    CHECK_EQ(Default.GetSettings().JitterTiles, 56);
    CHECK_EQ(Default.GetSettings().MinSpawnDistanceCm, 20000);
    // S26：v3 地形更陡、海岸更曲折，POI 候选 4 → 10（保证出生点环 3 个 POI 与 2 km 密度不退化）。
    CHECK_EQ(Default.GetSettings().CandidatesPerCell, 10);

    PoiSettings Bad;
    Bad.CellSizeTiles = 4;
    Bad.JitterTiles = 9999;
    Bad.CandidatesPerCell = 99;
    Bad.MinSpawnDistanceCm = -5;
    const PoiGenerator Sanitized(TestSeed, Bad);
    CHECK(Sanitized.GetSettings().CellSizeTiles >= 16);
    CHECK(Sanitized.GetSettings().JitterTiles < Sanitized.GetSettings().CellSizeTiles / 2);
    CHECK(Sanitized.GetSettings().CandidatesPerCell <= 16);
    CHECK(Sanitized.GetSettings().MinSpawnDistanceCm >= 0);
}

TEST("poi.placement_land_and_spawn")
{
    const TerrainGenerator Terrain(TestSeed);
    const PoiGenerator Generator(TestSeed);
    const std::vector<Poi> Pois = Generator.QueryRadius(Terrain, 0, 0, 3000);
    CHECK(Pois.size() >= 40);

    int SpawnViolations = 0;
    int BiomeViolations = 0;
    int HeightViolations = 0;
    int SlopeViolations = 0;
    int KindCounts[3] = {0, 0, 0};
    int TemplateCounts[PoiTemplateCount] = {0};

    for (const Poi& Candidate : Pois)
    {
        const double DistanceCm =
            std::hypot(static_cast<double>(Candidate.CenterTileX) * CmPerMeter,
                       static_cast<double>(Candidate.CenterTileY) * CmPerMeter);
        if (DistanceCm < static_cast<double>(Generator.GetSettings().MinSpawnDistanceCm))
        {
            ++SpawnViolations;
        }
        const FTerrainSample Sample =
            Terrain.SampleTile(Candidate.CenterTileX, Candidate.CenterTileY);
        if (Sample.Weights.Dominant() != Candidate.Biome ||
            (Candidate.Biome != Biome::Plains && Candidate.Biome != Biome::Forest &&
             Candidate.Biome != Biome::Desert))
        {
            ++BiomeViolations;
        }
        if (Sample.HeightCm < 150)
        {
            ++HeightViolations;
        }
        if (Sample.SlopeCmPerTile > Generator.GetSettings().MaxSlopeCmPerTile)
        {
            ++SlopeViolations;
        }
        CHECK(Candidate.Chunk == WorldTileToChunk(Candidate.CenterTileX, Candidate.CenterTileY));
        CHECK(Candidate.TemplateId < PoiTemplateCount);
        CHECK(PoiTemplateAt(Candidate.TemplateId).Kind == Candidate.Kind);
        CHECK(Candidate.YawDeg < 360);
        if (static_cast<std::size_t>(Candidate.Kind) < 3)
        {
            ++KindCounts[static_cast<std::size_t>(Candidate.Kind)];
        }
        ++TemplateCounts[Candidate.TemplateId];
    }

    CHECK_EQ(SpawnViolations, 0);
    CHECK_EQ(BiomeViolations, 0);
    CHECK_EQ(HeightViolations, 0);
    CHECK_EQ(SlopeViolations, 0);

    std::printf("[poi] placement: %zu POIs in 6km box, kinds probe=%d ruins=%d camp=%d "
                "spawnViolations=%d biome=%d height=%d slope=%d\n",
                Pois.size(), KindCounts[0], KindCounts[1], KindCounts[2], SpawnViolations,
                BiomeViolations, HeightViolations, SlopeViolations);

    int UsedTemplates = 0;
    for (int Count : TemplateCounts)
    {
        UsedTemplates += Count > 0 ? 1 : 0;
    }
    CHECK_EQ(UsedTemplates, static_cast<int>(PoiTemplateCount));
    CHECK(KindCounts[0] > 0);
    CHECK(KindCounts[1] > 0);
    CHECK(KindCounts[2] > 0);
}

TEST("poi.determinism")
{
    const TerrainGenerator Terrain(TestSeed);
    const PoiGenerator First(TestSeed);
    const PoiGenerator Second(TestSeed);

    const std::vector<Poi> A = First.QueryRadius(Terrain, 640, -320, 700);
    const std::vector<Poi> B = Second.QueryRadius(Terrain, 640, -320, 700);
    CHECK(A == B); // Poi 有默认 operator==

    // 反向区块顺序遍历必须得到同样的集合（与生成顺序无关）。
    std::vector<Poi> Forward;
    std::vector<Poi> Backward;
    for (std::int32_t ChunkY = -2; ChunkY <= 2; ++ChunkY)
    {
        for (std::int32_t ChunkX = -2; ChunkX <= 2; ++ChunkX)
        {
            for (const Poi& Candidate : First.GenerateChunk(Terrain, ChunkCoord{ChunkX, ChunkY}).Pois)
            {
                Forward.push_back(Candidate);
            }
        }
    }
    for (std::int32_t ChunkY = 2; ChunkY >= -2; --ChunkY)
    {
        for (std::int32_t ChunkX = 2; ChunkX >= -2; --ChunkX)
        {
            for (const Poi& Candidate : Second.GenerateChunk(Terrain, ChunkCoord{ChunkX, ChunkY}).Pois)
            {
                Backward.push_back(Candidate);
            }
        }
    }
    // 同一集合（按 (X,Y,Template) 排序后比较，反向收集顺序不同）。
    auto Sorted = [](std::vector<Poi> List)
    {
        std::sort(List.begin(), List.end(), [](const Poi& Left, const Poi& Right)
                  {
                      if (Left.CenterTileX != Right.CenterTileX)
                      {
                          return Left.CenterTileX < Right.CenterTileX;
                      }
                      if (Left.CenterTileY != Right.CenterTileY)
                      {
                          return Left.CenterTileY < Right.CenterTileY;
                      }
                      return Left.TemplateId < Right.TemplateId;
                  });
        return List;
    };
    CHECK(Sorted(Forward) == Sorted(Backward));

    // 不同种子必然产生不同布局（至少 1 个 POI 不同）。
    const PoiGenerator OtherSeed(TestSeed + 1);
    const std::vector<Poi> Different = OtherSeed.QueryRadius(Terrain, 640, -320, 700);
    CHECK(!(Sorted(A) == Sorted(Different)));
}

TEST("poi.acceptance_2km")
{
    const TerrainGenerator Terrain(TestSeed);
    const PoiGenerator Generator(TestSeed);
    // 2 km 路线 + 200 m 遭遇半径的包围盒。
    const std::vector<Poi> Pois = Generator.QueryRadius(Terrain, 0, 0, 2200);
    CHECK(Pois.size() > 50);

    constexpr double WalkCm = 200000.0;     // 2 km
    constexpr double EncounterCm = 20000.0; // 200 m：站在路上就能看见/走过去的距离
    constexpr int Directions = 32;

    int WorstCount = 1 << 30;
    int WorstDirection = -1;
    int TotalCount = 0;
    int StrictWorst = 1 << 30;
    int MidWorst = 1 << 30;
    std::array<int, 8> Sample{};
    for (int Direction = 0; Direction < Directions; ++Direction)
    {
        const double Angle = 2.0 * 3.14159265358979323846 * static_cast<double>(Direction) /
                             static_cast<double>(Directions);
        const double EndX = std::cos(Angle) * WalkCm;
        const double EndY = std::sin(Angle) * WalkCm;
        int Count = 0;
        int Strict = 0;
        int Mid = 0;
        for (const Poi& Candidate : Pois)
        {
            const double PointX = static_cast<double>(Candidate.CenterTileX) * CmPerMeter;
            const double PointY = static_cast<double>(Candidate.CenterTileY) * CmPerMeter;
            // 投影参数必须在 [0, 2 km] 内（跑完 2 km 才算「路上遇到」）。
            const double DeltaX = EndX;
            const double DeltaY = EndY;
            const double LengthSq = DeltaX * DeltaX + DeltaY * DeltaY;
            double T = (PointX * DeltaX + PointY * DeltaY) / LengthSq;
            if (T < 0.0 || T > 1.0)
            {
                continue;
            }
            const double Distance = DistanceToSegmentCm(PointX, PointY, 0.0, 0.0, EndX, EndY);
            if (Distance <= EncounterCm)
            {
                ++Count;
            }
            if (Distance <= 12000.0)
            {
                ++Mid;
            }
            if (Distance <= 4800.0)
            {
                ++Strict;
            }
        }
        TotalCount += Count;
        if (Count < WorstCount)
        {
            WorstCount = Count;
            WorstDirection = Direction;
        }
        StrictWorst = std::min(StrictWorst, Strict);
        MidWorst = std::min(MidWorst, Mid);
        if (Direction % 4 == 0)
        {
            Sample[static_cast<std::size_t>(Direction / 4)] = Count;
        }
        // 验收：任意方向走 2 km 都能遇到 ≥3 个 POI。
        CHECK(Count >= 3);
    }
    std::printf("[poi] acceptance 2km: dirs=%d worst=%d (dir=%d) avg=%.1f encounter<=200m "
                "(<=120m worst=%d, strict<=48m worst=%d) sample(%d dirs every 45deg)=",
                Directions, WorstCount, WorstDirection,
                static_cast<double>(TotalCount) / Directions, MidWorst, StrictWorst,
                static_cast<int>(Sample.size()));
    for (int Value : Sample)
    {
        std::printf("%d ", Value);
    }
    std::printf("\n");
}

TEST("poi.chunk_matches_cells")
{
    const TerrainGenerator Terrain(TestSeed);
    const PoiGenerator Generator(TestSeed);

    // 64 个区块的逐区块查询 == 同范围格点查询（区块归属、去重都一致）。
    std::vector<Poi> ByChunk;
    for (std::int32_t ChunkY = -4; ChunkY < 4; ++ChunkY)
    {
        for (std::int32_t ChunkX = -4; ChunkX < 4; ++ChunkX)
        {
            const PoiChunk Chunk = Generator.GenerateChunk(Terrain, ChunkCoord{ChunkX, ChunkY});
            for (const Poi& Candidate : Chunk.Pois)
            {
                const ChunkCoord Expected{ChunkX, ChunkY};
                CHECK(Candidate.Chunk == Expected);
                ByChunk.push_back(Candidate);
            }
        }
    }

    std::vector<Poi> ByCell;
    const std::int32_t CellX0 = static_cast<std::int32_t>(FloorDiv(-4 * ChunkSizeTiles, 256));
    const std::int32_t CellY0 = static_cast<std::int32_t>(FloorDiv(-4 * ChunkSizeTiles, 256));
    const std::int32_t CellX1 = static_cast<std::int32_t>(FloorDiv(4 * ChunkSizeTiles - 1, 256));
    const std::int32_t CellY1 = static_cast<std::int32_t>(FloorDiv(4 * ChunkSizeTiles - 1, 256));
    for (const Poi& Candidate : Generator.GenerateCells(Terrain, CellX0, CellY0, CellX1, CellY1))
    {
        if (Candidate.CenterTileX >= -4 * ChunkSizeTiles && Candidate.CenterTileX < 4 * ChunkSizeTiles &&
            Candidate.CenterTileY >= -4 * ChunkSizeTiles && Candidate.CenterTileY < 4 * ChunkSizeTiles)
        {
            ByCell.push_back(Candidate);
        }
    }

    auto Sorted = [](std::vector<Poi> List)
    {
        std::sort(List.begin(), List.end(), [](const Poi& Left, const Poi& Right)
                  {
                      if (Left.CenterTileX != Right.CenterTileX)
                      {
                          return Left.CenterTileX < Right.CenterTileX;
                      }
                      return Left.CenterTileY < Right.CenterTileY;
                  });
        return List;
    };
    CHECK(!ByChunk.empty());
    CHECK(Sorted(ByChunk) == Sorted(ByCell));
    std::printf("[poi] chunk/cell: chunkQuery=%zu cellQuery=%zu chunks=64\n", ByChunk.size(),
                ByCell.size());
}

TEST("poi.density_and_variety")
{
    const TerrainGenerator Terrain(TestSeed);
    const PoiGenerator Generator(TestSeed);
    const std::int32_t Radius = 2000; // 4 km × 4 km
    const std::vector<Poi> Pois = Generator.QueryRadius(Terrain, 0, 0, Radius);
    const double AreaKm2 = (2.0 * static_cast<double>(Radius) / 1000.0) *
                           (2.0 * static_cast<double>(Radius) / 1000.0);

    int KindCounts[3] = {0, 0, 0};
    int TemplateCounts[PoiTemplateCount] = {0};
    int BiomeCounts[BiomeCount] = {};
    for (const Poi& Candidate : Pois)
    {
        if (static_cast<std::size_t>(Candidate.Kind) < 3)
        {
            ++KindCounts[static_cast<std::size_t>(Candidate.Kind)];
        }
        ++TemplateCounts[Candidate.TemplateId];
        ++BiomeCounts[BiomeIndex(Candidate.Biome)];
    }
    const double PerKm2 = static_cast<double>(Pois.size()) / AreaKm2;
    int UsedTemplates = 0;
    for (int Count : TemplateCounts)
    {
        UsedTemplates += Count > 0 ? 1 : 0;
    }
    std::printf("[poi] density: %zu POIs in %.0f km^2 = %.1f /km^2; kinds %d/%d/%d; "
                "biomes plains=%d forest=%d desert=%d; templatesUsed=%d/%zu\n",
                Pois.size(), AreaKm2, PerKm2, KindCounts[0], KindCounts[1], KindCounts[2],
                BiomeCounts[0], BiomeCounts[1], BiomeCounts[2], UsedTemplates, PoiTemplateCount);

    // Z1：v15 出生地大陆架把原点 ±2.6 km 变成强制平原，单一窗口采不到森林/沙漠 POI。
    // 密度仍按出生点窗口算（这是玩家实际体感的区域），群系/模板多样性按 4 km 内 5 个
    // 窗口聚合（含原点），位置是确定性网格而不是挑出来的点。
    static const std::int32_t VarietyOffsets[5][2] = {
        {0, 0}, {12000, 0}, {-12000, 0}, {0, 12000}, {0, -12000}};
    int VarietyBiomes[BiomeCount] = {};
    int VarietyTemplates[PoiTemplateCount] = {0};
    int VarietyKinds[3] = {0, 0, 0};
    for (const auto& Offset : VarietyOffsets)
    {
        for (const Poi& Candidate : Generator.QueryRadius(Terrain, Offset[0], Offset[1], Radius))
        {
            ++VarietyBiomes[BiomeIndex(Candidate.Biome)];
            ++VarietyTemplates[Candidate.TemplateId];
            if (static_cast<std::size_t>(Candidate.Kind) < 3)
            {
                ++VarietyKinds[static_cast<std::size_t>(Candidate.Kind)];
            }
        }
    }
    int VarietyUsedTemplates = 0;
    for (int Count : VarietyTemplates)
    {
        VarietyUsedTemplates += Count > 0 ? 1 : 0;
    }
    std::printf("[poi] variety over 5 windows: biomes plains=%d forest=%d desert=%d "
                "volcano=%d alpine=%d; kinds %d/%d/%d; templatesUsed=%d/%zu\n",
                VarietyBiomes[0], VarietyBiomes[1], VarietyBiomes[2], VarietyBiomes[3],
                VarietyBiomes[5], VarietyKinds[0], VarietyKinds[1], VarietyKinds[2],
                VarietyUsedTemplates, PoiTemplateCount);

    // 密度区间：既有内容又不至于「每 100 m 一个」。
    CHECK(PerKm2 >= 5.0);
    CHECK(PerKm2 <= 30.0);
    CHECK(KindCounts[0] > 0);
    CHECK(KindCounts[1] > 0);
    CHECK(KindCounts[2] > 0);
    CHECK(BiomeCounts[0] > 0);
    CHECK(VarietyBiomes[1] > 0);
    CHECK(VarietyBiomes[2] > 0);
    CHECK(VarietyUsedTemplates >= 6);
    CHECK(VarietyUsedTemplates <= static_cast<int>(PoiTemplateCount));
}
