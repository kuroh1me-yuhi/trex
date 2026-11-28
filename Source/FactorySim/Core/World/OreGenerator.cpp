// world - 哈希矿脉生成实现（S2，引擎无关）。
#include "FactorySim/Core/World/OreGenerator.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace World::WorldGen
{
namespace
{

constexpr std::uint32_t SaltOre = 0x51ED2701u;

std::uint8_t ClampVeinCount(std::uint8_t Value) noexcept
{
    return std::min<std::uint8_t>(Value, 16);
}

std::uint8_t ClampRadius(std::uint8_t Value) noexcept
{
    return std::clamp<std::uint8_t>(Value, 1, 8);
}

OreSettings SanitizeSettings(OreSettings In) noexcept
{
    In.MinVeinsPerChunk = ClampVeinCount(In.MinVeinsPerChunk);
    In.MaxVeinsPerChunk = ClampVeinCount(In.MaxVeinsPerChunk);
    if (In.MinVeinsPerChunk > In.MaxVeinsPerChunk)
    {
        std::swap(In.MinVeinsPerChunk, In.MaxVeinsPerChunk);
    }

    In.MinRadiusTiles = ClampRadius(In.MinRadiusTiles);
    In.MaxRadiusTiles = ClampRadius(In.MaxRadiusTiles);
    if (In.MinRadiusTiles > In.MaxRadiusTiles)
    {
        std::swap(In.MinRadiusTiles, In.MaxRadiusTiles);
    }

    In.MinReservePerTile = std::clamp<std::int32_t>(In.MinReservePerTile, 1, 100000);
    In.MaxReservePerTile = std::clamp<std::int32_t>(In.MaxReservePerTile, 1, 100000);
    if (In.MinReservePerTile > In.MaxReservePerTile)
    {
        std::swap(In.MinReservePerTile, In.MaxReservePerTile);
    }
    return In;
}

/// 线性同余式思路的确定性哈希流：每一步只依赖上一步，跨平台一致。
class HashStream
{
public:
    explicit HashStream(std::uint32_t Start) noexcept
        : State(Start)
    {
    }

    std::uint32_t Next() noexcept
    {
        State = Hash32(State + 0x9E3779B9u);
        return State;
    }

private:
    std::uint32_t State;
};

OreType PickOreType(Biome BiomeValue, std::uint32_t Roll) noexcept
{
    std::uint32_t Total = 0;
    for (std::size_t Index = 0; Index < OreTypeCount; ++Index)
    {
        Total += OreWeight(BiomeValue, static_cast<OreType>(Index));
    }
    if (Total == 0)
    {
        return OreType::Stone; // 海洋；调用方会跳过
    }

    std::uint32_t Pick = Roll % Total;
    for (std::size_t Index = 0; Index < OreTypeCount; ++Index)
    {
        const std::uint32_t Weight = OreWeight(BiomeValue, static_cast<OreType>(Index));
        if (Pick < Weight)
        {
            return static_cast<OreType>(Index);
        }
        Pick -= Weight;
    }
    return OreType::Stone;
}

} // namespace

bool ChunkOres::HasOreAt(std::int32_t LocalX, std::int32_t LocalY) const noexcept
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return false;
    }
    return TileOre[LocalTileIndex(LocalX, LocalY)] != NoOre;
}

bool ChunkOres::TryGetOreType(std::int32_t LocalX, std::int32_t LocalY, OreType& OutType) const noexcept
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return false;
    }

    const std::uint8_t Code = TileOre[LocalTileIndex(LocalX, LocalY)];
    if (Code == NoOre || Code >= OreTypeCount)
    {
        return false;
    }
    OutType = static_cast<OreType>(Code);
    return true;
}

bool ChunkOres::HasOreType(std::int32_t LocalX, std::int32_t LocalY, OreType Type) const noexcept
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return false;
    }
    return (TileOreMask[LocalTileIndex(LocalX, LocalY)] & OreBit(Type)) != 0;
}

std::uint16_t ChunkOres::OreMaskAt(std::int32_t LocalX, std::int32_t LocalY) const noexcept
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return 0;
    }
    return TileOreMask[LocalTileIndex(LocalX, LocalY)];
}

std::int32_t ChunkOres::TotalReserve() const noexcept
{
    std::int64_t Total = 0;
    for (const OreVein& Vein : Veins)
    {
        Total += Vein.Reserve;
    }
    return static_cast<std::int32_t>(std::min<std::int64_t>(Total, 0x7FFFFFFF));
}

std::int32_t ChunkOres::TotalCompanionReserve() const noexcept
{
    std::int64_t Total = 0;
    for (const OreVein& Vein : Veins)
    {
        Total += Vein.CompanionReserve;
    }
    return static_cast<std::int32_t>(std::min<std::int64_t>(Total, 0x7FFFFFFF));
}

std::int32_t ChunkOres::ExtractFromVein(std::size_t VeinIndex, std::int32_t Amount) noexcept
{
    if (VeinIndex >= Veins.size() || Amount <= 0)
    {
        return 0;
    }

    OreVein& Vein = Veins[VeinIndex];
    if (Vein.bInexhaustible)
    {
        return Amount; // 不可抽干：采出不减少储量
    }
    const std::int32_t Extracted = std::min(Amount, Vein.Reserve);
    Vein.Reserve -= Extracted;
    return Extracted;
}

std::int32_t ChunkOres::ExtractCompanionFromVein(std::size_t VeinIndex, std::int32_t Amount) noexcept
{
    if (VeinIndex >= Veins.size() || Amount <= 0)
    {
        return 0;
    }

    OreVein& Vein = Veins[VeinIndex];
    if (!Vein.bHasCompanion)
    {
        return 0;
    }
    if (Vein.bInexhaustible)
    {
        return Amount; // 不可抽干：伴生副产也不减少储量
    }
    const std::int32_t Extracted = std::min(Amount, Vein.CompanionReserve);
    Vein.CompanionReserve -= Extracted;
    return Extracted;
}

OreGenerator::OreGenerator(std::uint32_t InSeed) noexcept
    : Seed(InSeed), Settings(SanitizeSettings(OreSettings{}))
{
}

OreGenerator::OreGenerator(std::uint32_t InSeed, const OreSettings& InSettings)
    : Seed(InSeed), Settings(SanitizeSettings(InSettings))
{
}

void OreGenerator::GenerateChunk(const ChunkTerrain& Terrain, ChunkOres& Out) const
{
    Out.Coord = Terrain.Coord;
    Out.Veins.clear();
    Out.TileOre.fill(ChunkOres::NoOre);
    Out.TileOreMask.fill(0);
    Out.Veins.reserve(Settings.MaxVeinsPerChunk);

    HashStream Rng(HashChunkCoord(Terrain.Coord, Seed) ^ SaltOre);
    const std::uint32_t VeinSpan =
        static_cast<std::uint32_t>(Settings.MaxVeinsPerChunk - Settings.MinVeinsPerChunk) + 1u;
    const std::uint32_t RadiusSpan =
        static_cast<std::uint32_t>(Settings.MaxRadiusTiles - Settings.MinRadiusTiles) + 1u;
    const std::uint32_t ReserveSpan = static_cast<std::uint32_t>(
        Settings.MaxReservePerTile - Settings.MinReservePerTile) + 1u;

    const bool bOverlap = Settings.bAllowVeinOverlap;
    const bool bCompanion = Settings.bGenerateCompanion;
    const std::uint32_t ChunkSeed = HashChunkCoord(Terrain.Coord, Seed);

    const std::uint32_t VeinTarget = Settings.MinVeinsPerChunk + Rng.Next() % VeinSpan;
    for (std::uint32_t Attempt = 0; Attempt < VeinTarget; ++Attempt)
    {
        // 这几个 RNG 抽取的顺序/次数必须与 S2.1 完全一致（LegacySettings 校验和依赖）。
        const std::uint32_t CenterX = Rng.Next() % static_cast<std::uint32_t>(ChunkSizeTiles);
        const std::uint32_t CenterY = Rng.Next() % static_cast<std::uint32_t>(ChunkSizeTiles);
        const Biome CenterBiome =
            Terrain.GetDominantBiome(static_cast<std::uint8_t>(CenterX), static_cast<std::uint8_t>(CenterY));
        if (!IsLandBiome(CenterBiome))
        {
            continue;
        }

        const std::uint32_t Radius = Settings.MinRadiusTiles + Rng.Next() % RadiusSpan;
        const std::int32_t ReservePerTile =
            Settings.MinReservePerTile + static_cast<std::int32_t>(Rng.Next() % ReserveSpan);
        const OreType Type = PickOreType(CenterBiome, Rng.Next());
        const std::int32_t RadiusSquared = static_cast<std::int32_t>(Radius * Radius);

        OreVein Vein;
        Vein.Type = Type;
        Vein.CenterBiome = CenterBiome;
        Vein.CenterTile = LocalTileIndex(static_cast<std::int32_t>(CenterX), static_cast<std::int32_t>(CenterY));
        Vein.RadiusTiles = static_cast<std::uint8_t>(Radius);

        // ---- 清单第 4 项：伴生矿（现实共生组合 + 占比），用确定性哈希选地块，不消耗 RNG 流 ----
        const CompanionRule Rule = CompanionFor(Type);
        const bool bVeinCompanion =
            bCompanion && Rule.RatioPercent > 0 && Rule.Companion != Type;
        const std::uint32_t CompanionSalt =
            HashCombine(ChunkSeed, Vein.CenterTile ^ (static_cast<std::uint32_t>(Type) * 0x9E3779B9u));

        std::uint16_t Tiles = 0;
        std::uint16_t CompanionTiles = 0;
        for (std::int32_t DeltaY = -static_cast<std::int32_t>(Radius);
             DeltaY <= static_cast<std::int32_t>(Radius);
             ++DeltaY)
        {
            for (std::int32_t DeltaX = -static_cast<std::int32_t>(Radius);
                 DeltaX <= static_cast<std::int32_t>(Radius);
                 ++DeltaX)
            {
                if (DeltaX * DeltaX + DeltaY * DeltaY > RadiusSquared)
                {
                    continue;
                }

                const std::int32_t LocalX = static_cast<std::int32_t>(CenterX) + DeltaX;
                const std::int32_t LocalY = static_cast<std::int32_t>(CenterY) + DeltaY;
                if (!IsInsideChunk(LocalX, LocalY))
                {
                    continue;
                }

                const std::uint16_t Tile = LocalTileIndex(LocalX, LocalY);
                const bool bPrimaryFree = Out.TileOre[Tile] == ChunkOres::NoOre;
                // 清单第 4 项：矿脉可重合。关掉时回到旧的「一条矿脉独占地块」行为。
                if (!bOverlap && !bPrimaryFree)
                {
                    continue;
                }
                if (!IsLandBiome(Terrain.GetDominantBiome(
                        static_cast<std::uint8_t>(LocalX), static_cast<std::uint8_t>(LocalY))))
                {
                    continue; // 海岸线上的海洋/湖泊地块不生成矿
                }

                // 主矿：第一条占用该地块的矿脉写入（旧消费方 / 存档兼容）。
                if (bPrimaryFree)
                {
                    Out.TileOre[Tile] = static_cast<std::uint8_t>(Type);
                }
                // 位掩码：主矿 + 伴生矿 + 重合矿脉全部记录。
                Out.TileOreMask[Tile] = static_cast<std::uint16_t>(
                    Out.TileOreMask[Tile] | ChunkOres::OreBit(Type));
                ++Tiles;
                Vein.MainTileIndices.push_back(Tile);

                if (bVeinCompanion &&
                    (Hash32(static_cast<std::uint32_t>(Tile) ^ CompanionSalt) % 100u) <
                        static_cast<std::uint32_t>(Rule.RatioPercent))
                {
                    Out.TileOreMask[Tile] = static_cast<std::uint16_t>(
                        Out.TileOreMask[Tile] | ChunkOres::OreBit(Rule.Companion));
                    ++CompanionTiles;
                    Vein.CompanionTileIndices.push_back(Tile);
                }
            }
        }

        if (Tiles == 0)
        {
            continue;
        }

        Vein.TileCount = Tiles;
        Vein.Reserve = static_cast<std::int32_t>(Tiles) * ReservePerTile;
        if (bVeinCompanion && CompanionTiles > 0)
        {
            Vein.bHasCompanion = true;
            Vein.CompanionType = Rule.Companion;
            Vein.CompanionTiles = CompanionTiles;
            // 伴生矿是副产：每个伴生地块的储量 = 主矿单地块储量 × YieldPercent%（向下取整，至少 1）。
            // 旧规则固定取 1/2，伴生矿产量与主矿几乎相当，不符合副产的量级。
            const std::int32_t PerCompanionTile =
                std::max<std::int32_t>(1, ReservePerTile * static_cast<std::int32_t>(Rule.YieldPercent) / 100);
            Vein.CompanionReserve = static_cast<std::int32_t>(CompanionTiles) * PerCompanionTile;
        }
        Vein.bInexhaustible = Settings.bInexhaustibleVeins;
        Vein.VeinId = HashCombine(
            ChunkSeed,
            static_cast<std::uint32_t>(Out.Veins.size()) * 0x9E3779B9u);
        Out.Veins.push_back(Vein);
    }
}

ChunkOres OreGenerator::GenerateChunk(const ChunkTerrain& Terrain) const
{
    ChunkOres Result;
    GenerateChunk(Terrain, Result);
    return Result;
}

// ---------------------------------------------------------------------------
// R7：地表矿石露头的概率散布
// ---------------------------------------------------------------------------

namespace
{

constexpr std::uint32_t SaltOutcrop = 0x52374F52u; // 'R7OR'

/// 32 位哈希 → [0,1)。取高 24 位，float 精度内均匀。
float HashUnit(std::uint32_t Hash) noexcept
{
    return static_cast<float>(Hash >> 8) * (1.0f / 16777216.0f);
}

/// 哈希值噪声（格点 + smoothstep 双线性插值），返回 [0,1)。
/// 用来让露头「成簇」而不是均匀撒盐：大片空地和密集小簇交替出现。
float ValueNoise01(std::uint32_t Seed, float X, float Y) noexcept
{
    const float FloorX = std::floor(X);
    const float FloorY = std::floor(Y);
    const float FracX = X - FloorX;
    const float FracY = Y - FloorY;
    const float SmoothX = FracX * FracX * (3.0f - 2.0f * FracX);
    const float SmoothY = FracY * FracY * (3.0f - 2.0f * FracY);
    const std::int32_t CellX = static_cast<std::int32_t>(FloorX);
    const std::int32_t CellY = static_cast<std::int32_t>(FloorY);

    const auto Corner = [Seed](std::int32_t CX, std::int32_t CY) noexcept
    {
        const std::uint32_t Hash = HashCombine(
            HashCombine(Seed, static_cast<std::uint32_t>(CX) * 0x9E3779B1u),
            static_cast<std::uint32_t>(CY) * 0x85EBCA6Bu);
        return HashUnit(Hash);
    };

    const float Top = Corner(CellX, CellY) +
                      (Corner(CellX + 1, CellY) - Corner(CellX, CellY)) * SmoothX;
    const float Bottom = Corner(CellX, CellY + 1) +
                         (Corner(CellX + 1, CellY + 1) - Corner(CellX, CellY + 1)) * SmoothX;
    return Top + (Bottom - Top) * SmoothY;
}

} // namespace

float OutcropRarityFactor(OreType Type) noexcept
{
    switch (Type)
    {
    case OreType::Monazite:    // 独居石：稀土，脉少
    case OreType::Spodumene:   // 锂辉石
    case OreType::Pitchblende: // 沥青铀矿
        return OutcropRareChanceFactor;
    case OreType::NaturalGas: // 天然气：油苗，不是岩石露头
        return 0.70f;
    case OreType::Stone: // 石料：本来就是石头，露头最密
        return 1.10f;
    case OreType::Magnetite: // 铁矿：主矿，肉眼可见的富集
        return 1.15f;
    case OreType::Oilsands:
    case OreType::Bauxite:
        return 0.90f;
    case OreType::Sulfur:
        return 0.85f;
    case OreType::Limonite:
        return 0.95f;
    default:
        return 1.0f;
    }
}

float OutcropEmphasisScale(OreType Type) noexcept
{
    switch (Type)
    {
    case OreType::Monazite:
    case OreType::Spodumene:
    case OreType::Pitchblende:
        return OutcropRareScaleFactor;
    default:
        return 1.0f;
    }
}

void ScatterVeinOutcrops(const OreVein& Vein, std::uint32_t Seed, std::vector<OreOutcrop>& Out) noexcept
{
    if (Vein.MainTileIndices.empty())
    {
        return;
    }
    const std::int32_t CenterX = static_cast<std::int32_t>(Vein.CenterTile % ChunkSizeTiles);
    const std::int32_t CenterY = static_cast<std::int32_t>(Vein.CenterTile / ChunkSizeTiles);
    const float Radius = static_cast<float>(std::max<std::int32_t>(1, Vein.RadiusTiles));
    const float Rarity = OutcropRarityFactor(Vein.Type);
    const float Emphasis = OutcropEmphasisScale(Vein.Type);
    // 噪声格 4 地块（4 m）：一个簇大约 2~4 个地块宽，肉眼像「一片露头」而不是噪点。
    constexpr float NoiseCellTiles = 4.0f;

    for (const std::uint16_t Tile : Vein.MainTileIndices)
    {
        const std::int32_t LocalX = static_cast<std::int32_t>(LocalTileX(Tile));
        const std::int32_t LocalY = static_cast<std::int32_t>(LocalTileY(Tile));
        const float DeltaX = static_cast<float>(LocalX - CenterX);
        const float DeltaY = static_cast<float>(LocalY - CenterY);
        const float Distance = std::sqrt(DeltaX * DeltaX + DeltaY * DeltaY) / Radius; // 0=脉心
        // 越靠近脉心概率越高：脉心 1.00 → 脉缘 0.22。
        const float CenterWeight = std::clamp(1.0f - 0.78f * Distance, 0.0f, 1.0f);
        const float Noise = ValueNoise01(
            Seed ^ SaltOutcrop, static_cast<float>(LocalX) / NoiseCellTiles,
            static_cast<float>(LocalY) / NoiseCellTiles);
        const float ClusterWeight = 0.45f + 1.10f * Noise; // 0.45..1.55

        const float Chance = std::clamp(OutcropBaseChance * CenterWeight * ClusterWeight * Rarity,
                                        0.0f, 0.95f);
        // 一个地块最多两颗：第二颗只在 P>0.5（= 很靠近脉心）时出现，让脉心堆成一簇。
        const std::uint32_t TileHash =
            HashCombine(HashCombine(Seed ^ SaltOutcrop, Vein.VeinId), static_cast<std::uint32_t>(Tile));
        const float Roll = HashUnit(TileHash);
        int32_t Count = 0;
        if (Roll < Chance)
        {
            Count = 1;
        }
        if (Roll + 0.5f < Chance)
        {
            Count = 2;
        }
        for (int32_t Index = 0; Index < Count; ++Index)
        {
            const std::uint32_t Style =
                HashCombine(TileHash, static_cast<std::uint32_t>(Index) * 0x27D4EB2Fu + 1u);
            OreOutcrop Outcrop;
            Outcrop.LocalTile = Tile;
            Outcrop.OffsetX = (HashUnit(Style) - 0.5f) * 0.70f;
            Outcrop.OffsetY = (HashUnit(HashCombine(Style, 0x5BD1E995u)) - 0.5f) * 0.70f;
            const float Roll01 = HashUnit(HashCombine(Style, 0x1B873593u));
            Outcrop.ScaleMul =
                (OutcropScaleMin + (OutcropScaleMax - OutcropScaleMin) * Roll01) * Emphasis;
            Outcrop.Style = Style;
            Out.push_back(Outcrop);
        }
    }
}

} // namespace World::WorldGen
