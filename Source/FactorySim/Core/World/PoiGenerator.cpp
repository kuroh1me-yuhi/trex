// world - S16 群系 POI 程序化摆放实现（引擎无关，只读 S2/S2.1 地形）。
#include "FactorySim/Core/World/PoiGenerator.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>

namespace World::WorldGen
{
namespace
{

constexpr std::uint32_t SaltPoiCell = 0x504F4943u;     // 'POIC'
constexpr std::uint32_t SaltPoiOffset = 0x504F4958u;   // 'POIX'
constexpr std::uint32_t SaltPoiPick = 0x504F4950u;     // 'POIP'
constexpr std::uint32_t SaltPoiTemplate = 0x504F4954u; // 'POIT'
constexpr std::uint32_t SaltPoiYaw = 0x504F4959u;      // 'POIY'
constexpr std::uint32_t SaltPoiCandidate = 0x43414E44u; // 'CAND'
constexpr std::uint32_t SaltPoiAccept = 0x504F4941u;    // 'POIA'

/// Z1：群系基础接受概率（Q16）。海洋/湖泊/高山/火山是环境边界，权重 0（不放内容）。
std::int32_t BiomeAcceptQ16(const PoiSettings& In, Biome Value) noexcept
{
    switch (Value)
    {
    case Biome::Plains:
        return In.AcceptPlainsQ16;
    case Biome::Forest:
        return In.AcceptForestQ16;
    case Biome::Desert:
        return In.AcceptDesertQ16;
    default:
        return 0;
    }
}

/// Z1：坡度软惩罚（Q16 因子）。平地 1.0，超过 onset 后线性衰减到 MinFactor。
std::int32_t SlopeFactorQ16(const PoiSettings& In, std::int32_t SlopeCmPerTile) noexcept
{
    const std::int32_t Onset = std::max<std::int32_t>(1, In.SlopeOnsetCmPerTile);
    if (SlopeCmPerTile <= Onset)
    {
        return 65536;
    }
    const std::int32_t Span = std::max<std::int32_t>(1, In.MaxSlopeCmPerTile - Onset);
    const std::int32_t T =
        std::clamp<std::int32_t>((SlopeCmPerTile - Onset) * 65536 / Span, 0, 65536);
    const std::int32_t Floor = std::clamp<std::int32_t>(In.SlopeMinFactorQ16, 0, 65536);
    return 65536 - static_cast<std::int32_t>((static_cast<std::int64_t>(65536 - Floor) * T) >> 16);
}

/// Z1：邻水判定 —— 8 方向各探一次主群系，Ocean/Lake 即算临水。
/// 只用 SampleBiomeWeights（不评估坡度），比 SampleTile 便宜；调用点已经过哈希闸。
bool HasWaterNearby(const TerrainGenerator& Terrain, std::int32_t TileX, std::int32_t TileY,
                    const PoiSettings& In) noexcept
{
    constexpr std::int32_t DirX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    constexpr std::int32_t DirY[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    const std::int32_t Radius = std::max<std::int32_t>(1, In.ShoreProbeRadiusCm / 100);
    for (std::int32_t Dir = 0; Dir < 8; ++Dir)
    {
        const std::int32_t Scale = (DirX[Dir] != 0 && DirY[Dir] != 0) ? 3 : 4;
        const std::int32_t ProbeX = TileX + DirX[Dir] * Radius * Scale / 4;
        const std::int32_t ProbeY = TileY + DirY[Dir] * Radius * Scale / 4;
        const BiomeWeights Weights = Terrain.SampleBiomeWeights(ProbeX, ProbeY);
        const Biome Dominant = Weights.Dominant();
        if (Dominant == Biome::Ocean || Dominant == Biome::Lake)
        {
            return true;
        }
    }
    return false;
}

PoiSettings SanitizeSettings(PoiSettings In) noexcept
{
    In.CellSizeTiles = std::clamp<std::int32_t>(In.CellSizeTiles, 16, 4096);
    // 抖动必须小于半格，否则相邻格点的 POI 可能重叠/越格。
    In.JitterTiles = std::clamp<std::int32_t>(In.JitterTiles, 0, In.CellSizeTiles / 2 - 1);
    In.CandidatesPerCell = std::clamp<std::int32_t>(In.CandidatesPerCell, 1, 16);
    In.MinSpawnDistanceCm = std::max<std::int32_t>(In.MinSpawnDistanceCm, 0);
    In.MaxSlopeCmPerTile = std::max<std::int32_t>(In.MaxSlopeCmPerTile, 0);
    return In;
}

/// 该格点是否在出生点保护圈外（距离用 cm，地块坐标 * 100）。
bool IsOutsideSpawnRadius(std::int32_t TileX, std::int32_t TileY, const PoiSettings& Settings) noexcept
{
    const std::int64_t DeltaX =
        static_cast<std::int64_t>(TileX - Settings.SpawnTileX) * CmPerMeter;
    const std::int64_t DeltaY =
        static_cast<std::int64_t>(TileY - Settings.SpawnTileY) * CmPerMeter;
    const std::int64_t Radius = Settings.MinSpawnDistanceCm;
    return DeltaX * DeltaX + DeltaY * DeltaY >= Radius * Radius;
}

} // namespace

PoiGenerator::PoiGenerator(std::uint32_t InSeed) noexcept
    : Settings(SanitizeSettings(PoiSettings{InSeed}))
{
}

PoiGenerator::PoiGenerator(std::uint32_t InSeed, const PoiSettings& InSettings) noexcept
    : Settings(SanitizeSettings(InSettings))
{
    Settings.Seed = InSeed;
}

bool PoiGenerator::FindPoiInCell(const TerrainGenerator& Terrain, std::int32_t CellX,
                                 std::int32_t CellY, Poi& Out) const
{
    const std::int32_t CellSize = Settings.CellSizeTiles;
    const std::int32_t Jitter = Settings.JitterTiles;
    const std::int32_t Span = Jitter * 2 + 1;
    const std::int32_t BaseX = CellX * CellSize + CellSize / 2;
    const std::int32_t BaseY = CellY * CellSize + CellSize / 2;

    std::uint32_t Hash =
        HashCombine(HashChunkCoord(ChunkCoord{CellX, CellY}, Settings.Seed), SaltPoiCell);

    for (std::int32_t Candidate = 0; Candidate < Settings.CandidatesPerCell; ++Candidate)
    {
        Hash = HashCombine(Hash, SaltPoiCandidate + static_cast<std::uint32_t>(Candidate) * 0x9E3779B9u);
        const std::int32_t OffsetX = static_cast<std::int32_t>(Hash % static_cast<std::uint32_t>(Span)) - Jitter;
        Hash = HashCombine(Hash, SaltPoiOffset);
        const std::int32_t OffsetY = static_cast<std::int32_t>(Hash % static_cast<std::uint32_t>(Span)) - Jitter;

        const std::int32_t TileX = BaseX + OffsetX;
        const std::int32_t TileY = BaseY + OffsetY;

        if (!IsOutsideSpawnRadius(TileX, TileY, Settings))
        {
            continue;
        }

        const FTerrainSample Sample = Terrain.SampleTile(TileX, TileY);
        if (Sample.HeightCm < Settings.MinHeightCm)
        {
            continue;
        }
        const Biome DominantBiome = Sample.Weights.Dominant();
        const std::int32_t BaseQ16 = BiomeAcceptQ16(Settings, DominantBiome);
        if (BaseQ16 <= 0)
        {
            continue; // 海洋/湖泊/高山/火山：环境边界不放内容
        }
        if (Sample.SlopeCmPerTile > Settings.MaxSlopeCmPerTile)
        {
            continue;
        }

        // ---- Z1 加权接受：群系概率 × 坡度因子 (+ 邻水加成) ----
        const std::int32_t WeightQ16 = static_cast<std::int32_t>(
            (static_cast<std::int64_t>(BaseQ16) * SlopeFactorQ16(Settings, Sample.SlopeCmPerTile)) >>
            16);
        const std::int32_t Roll = static_cast<std::int32_t>(HashCombine(Hash, SaltPoiAccept) & 0xFFFFu);
        bool bShore = false;
        if (Roll >= WeightQ16)
        {
            // 只有「基础权重 + 邻水加成」还有机会时才去探水（省 8 次地形采样）。
            const std::int32_t WithShore =
                std::min<std::int32_t>(65535, WeightQ16 + Settings.ShoreBonusQ16);
            if (Roll >= WithShore)
            {
                continue;
            }
            if (!HasWaterNearby(Terrain, TileX, TileY, Settings))
            {
                continue;
            }
            bShore = true;
        }

        // ---- 位置合法：按同一候选哈希选类别 / 模板 / 朝向（完全确定性）----
        const std::uint32_t PickHash = HashCombine(Hash, SaltPoiPick);
        // 类别权重：临水偏阵营营地，内陆偏坠毁探测器/遗迹（三类都仍会出现）。
        const std::int32_t KindRoll = static_cast<std::int32_t>(PickHash % 100u);
        const PoiKind Kind = bShore ? (KindRoll < 50   ? PoiKind::FactionCamp
                                      : KindRoll < 80 ? PoiKind::Ruins
                                                      : PoiKind::CrashedProbe)
                                   : (KindRoll < 40   ? PoiKind::CrashedProbe
                                      : KindRoll < 75 ? PoiKind::Ruins
                                                      : PoiKind::FactionCamp);

        std::array<std::size_t, PoiTemplateCount> Matching{};
        std::size_t MatchingCount = 0;
        for (std::size_t Index = 0; Index < PoiTemplateCount; ++Index)
        {
            const PoiTemplate& Template = PoiTemplates[Index];
            if (Template.Kind == Kind && (Template.BiomeMask & BiomeBit(DominantBiome)) != 0)
            {
                Matching[MatchingCount++] = Index;
            }
        }
        if (MatchingCount == 0)
        {
            continue; // 理论不可达（三个群系都有 3 类模板）
        }
        const std::uint32_t TemplateHash = HashCombine(PickHash, SaltPoiTemplate);
        const std::size_t TemplateId = Matching[TemplateHash % MatchingCount];
        const PoiTemplate& Template = PoiTemplates[TemplateId];

        Out = Poi{};
        Out.Kind = Kind;
        Out.TemplateId = static_cast<std::uint8_t>(TemplateId);
        Out.Chunk = WorldTileToChunk(TileX, TileY);
        Out.CenterTileX = TileX;
        Out.CenterTileY = TileY;
        Out.Biome = DominantBiome;
        Out.HeightCm = Sample.HeightCm;
        Out.YawDeg = static_cast<std::uint16_t>(HashCombine(PickHash, SaltPoiYaw) % 360u);
        Out.LootKind = Template.LootKind;
        Out.LootItemId = Template.LootItemId;
        Out.LootCount = Template.LootCount;
        return true;
    }

    return false;
}

void PoiGenerator::GenerateChunk(const TerrainGenerator& Terrain, ChunkCoord Coord, PoiChunk& Out) const
{
    Out.Coord = Coord;
    Out.Pois.clear();

    const std::int32_t CellSize = Settings.CellSizeTiles;
    const std::int32_t MinTileX = Coord.X * ChunkSizeTiles;
    const std::int32_t MinTileY = Coord.Y * ChunkSizeTiles;
    const std::int32_t MaxTileX = MinTileX + ChunkSizeTiles - 1;
    const std::int32_t MaxTileY = MinTileY + ChunkSizeTiles - 1;

    const std::int32_t CellX0 = static_cast<std::int32_t>(FloorDiv(MinTileX, CellSize));
    const std::int32_t CellY0 = static_cast<std::int32_t>(FloorDiv(MinTileY, CellSize));
    const std::int32_t CellX1 = static_cast<std::int32_t>(FloorDiv(MaxTileX, CellSize));
    const std::int32_t CellY1 = static_cast<std::int32_t>(FloorDiv(MaxTileY, CellSize));

    for (std::int32_t CellY = CellY0; CellY <= CellY1; ++CellY)
    {
        for (std::int32_t CellX = CellX0; CellX <= CellX1; ++CellX)
        {
            Poi Candidate;
            if (FindPoiInCell(Terrain, CellX, CellY, Candidate) && Candidate.Chunk == Coord)
            {
                Out.Pois.push_back(Candidate);
            }
        }
    }
}

PoiChunk PoiGenerator::GenerateChunk(const TerrainGenerator& Terrain, ChunkCoord Coord) const
{
    PoiChunk Result;
    GenerateChunk(Terrain, Coord, Result);
    return Result;
}

std::vector<Poi> PoiGenerator::GenerateCells(const TerrainGenerator& Terrain, std::int32_t CellX0,
                                             std::int32_t CellY0, std::int32_t CellX1,
                                             std::int32_t CellY1) const
{
    std::vector<Poi> Result;
    if (CellX1 < CellX0)
    {
        std::swap(CellX0, CellX1);
    }
    if (CellY1 < CellY0)
    {
        std::swap(CellY0, CellY1);
    }
    const std::int64_t CellCount = (static_cast<std::int64_t>(CellX1) - CellX0 + 1) *
                                   (static_cast<std::int64_t>(CellY1) - CellY0 + 1);
    if (CellCount <= 0)
    {
        return Result;
    }
    Result.reserve(static_cast<std::size_t>(CellCount / 4 + 1));

    for (std::int32_t CellY = CellY0; CellY <= CellY1; ++CellY)
    {
        for (std::int32_t CellX = CellX0; CellX <= CellX1; ++CellX)
        {
            Poi Candidate;
            if (FindPoiInCell(Terrain, CellX, CellY, Candidate))
            {
                Result.push_back(Candidate);
            }
        }
    }
    return Result;
}

std::vector<Poi> PoiGenerator::QueryRadius(const TerrainGenerator& Terrain, std::int32_t CenterTileX,
                                           std::int32_t CenterTileY, std::int32_t RadiusTiles) const
{
    const std::int32_t Radius = std::max<std::int32_t>(RadiusTiles, 0);
    const std::int32_t CellSize = Settings.CellSizeTiles;
    const std::int32_t CellX0 =
        static_cast<std::int32_t>(FloorDiv(CenterTileX - Radius, CellSize));
    const std::int32_t CellY0 =
        static_cast<std::int32_t>(FloorDiv(CenterTileY - Radius, CellSize));
    const std::int32_t CellX1 =
        static_cast<std::int32_t>(FloorDiv(CenterTileX + Radius, CellSize));
    const std::int32_t CellY1 =
        static_cast<std::int32_t>(FloorDiv(CenterTileY + Radius, CellSize));

    std::vector<Poi> Result = GenerateCells(Terrain, CellX0, CellY0, CellX1, CellY1);
    Result.erase(std::remove_if(Result.begin(), Result.end(),
                                [CenterTileX, CenterTileY, Radius](const Poi& Candidate)
                                {
                                    return std::abs(Candidate.CenterTileX - CenterTileX) > Radius ||
                                           std::abs(Candidate.CenterTileY - CenterTileY) > Radius;
                                }),
                 Result.end());
    return Result;
}

} // namespace World::WorldGen
