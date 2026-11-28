// world - 种子随机世界：新世界种子与开局锚点（纯 Core，不依赖 UE）。
//
// - RandomWorldSeed(Entropy)：把任意熵（时间、周期计数等）折成非零 uint32 世界种子。
//   运行时每次新游戏都用它重新抽一个种子，所以地形、矿点、POI、出生点全部跟着变。
// - FindSeededAnchor(Terrain, Seed)：从种子决定的起点向外做方形螺旋搜索，返回第一块
//   「可开局」的地块，条件与 S17 战役验收完全一致：
//     * 主导原型 == Plains、主导生物群系是陆地、高度 > 0、坡度 <= MaxSlopeCmPerTile；
//     * 出生点 150–300 m（15000–30000 cm）内至少 MinCampaignPoiRing 个 POI。
//   同一种子永远得到同一锚点；不同种子的起点分散在 ±1024 地块内。
// - 覆盖测试（Tools/simtests/tests/world_seed_coverage_test.cpp）保证：任意采样种子都能找到
//   锚点，且以锚点为出生点的 Clean 世界可以构建。（S43：试玩预设已删除，只剩 Clean 开局。）
#pragma once

#include "FactorySim/Core/Sim/Random.h"
#include "FactorySim/Core/World/PoiGenerator.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace World::Game
{

/// 新世界种子：Hash64 混合熵后取低 31 位（保证 <= INT32_MAX，因为 USimSubsystem::ResetSimulation 收 int32），0 替换为 1。
[[nodiscard]] inline std::uint32_t RandomWorldSeed(std::uint64_t Entropy) noexcept
{
    const std::uint64_t Mixed = World::Sim::Hash64(Entropy, 0x57524C4453454544ull);
    const std::uint32_t Seed = static_cast<std::uint32_t>(Mixed ^ (Mixed >> 32)) & 0x7FFFFFFFu;
    return Seed == 0 ? 1u : Seed;
}

/// 锚点：开局出生点地块坐标。bFound=false 时调用方应退回 kSeededFallbackTileX/Y。
struct FSeededAnchor
{
    std::int32_t TileX = 0;
    std::int32_t TileY = 0;
    bool bFound = false;
    /// 锚点处 150–300 m 内的 POI 数量。
    std::int32_t PoiInRing = 0;
};

/// 找不到锚点时的退路地块（保持原退路行为）。
inline constexpr std::int32_t kSeededFallbackTileX = 0;
inline constexpr std::int32_t kSeededFallbackTileY = 25;

/// 锚点的 150–300 m POI 环计数（S17 战役口径；唯一实现）。
[[nodiscard]] inline std::int32_t CountSeededCampaignPoiRing(const World::WorldGen::PoiGenerator& Generator,
                                                             const World::WorldGen::TerrainGenerator& Terrain,
                                                             std::int32_t TileX, std::int32_t TileY)
{
    const std::vector<World::WorldGen::Poi> Pois = Generator.QueryRadius(Terrain, TileX, TileY, /*RadiusTiles=*/300);
    std::int32_t Count = 0;
    for (const World::WorldGen::Poi& Poi : Pois)
    {
        const double DeltaX = static_cast<double>(Poi.CenterTileX - TileX) * 100.0;
        const double DeltaY = static_cast<double>(Poi.CenterTileY - TileY) * 100.0;
        const std::int32_t DistanceCm = static_cast<std::int32_t>(std::sqrt(DeltaX * DeltaX + DeltaY * DeltaY));
        if (DistanceCm >= 15000 && DistanceCm <= 30000)
        {
            ++Count;
        }
    }
    return Count;
}

/// 按种子搜索开局锚点（确定性：同种子 -> 同结果）。
[[nodiscard]] inline FSeededAnchor FindSeededAnchor(const World::WorldGen::TerrainGenerator& Terrain,
                                                    std::uint32_t Seed,
                                                    std::int32_t MaxRadius = 256,
                                                    std::int32_t MaxSlopeCmPerTile = 60,
                                                    std::int32_t MinCampaignPoiRing = 3)
{
    // 种子决定搜索起点（每轴 -1024..+1024 地块）。
    const std::uint64_t Hashed = World::Sim::Hash64(Seed, 0x414E43484F525431ull);
    const std::int32_t CenterX = static_cast<std::int32_t>(Hashed % 2049u) - 1024;
    const std::int32_t CenterY = static_cast<std::int32_t>((Hashed >> 21) % 2049u) - 1024;

    const World::WorldGen::PoiGenerator Generator(Terrain.GetSeed());

    // 先做廉价的地形判定，只有通过的候选才去查 POI 环（QueryRadius 较贵）。
    const auto IsOpeningAnchor = [&](std::int32_t X, std::int32_t Y, std::int32_t& OutPoiInRing) -> bool
    {
        const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(X, Y);
        if (Sample.ArchetypeId != World::WorldGen::TerrainArchetype::Plains || Sample.HeightCm <= 0 ||
            Sample.SlopeCmPerTile > MaxSlopeCmPerTile)
        {
            return false;
        }
        if (!World::WorldGen::IsLandBiome(Terrain.SampleBiomeWeights(X, Y).Dominant()))
        {
            return false;
        }
        OutPoiInRing = CountSeededCampaignPoiRing(Generator, Terrain, X, Y);
        return OutPoiInRing >= MinCampaignPoiRing;
    };

    std::int32_t PoiInRing = 0;
    if (IsOpeningAnchor(CenterX, CenterY, PoiInRing))
    {
        return FSeededAnchor{CenterX, CenterY, true, PoiInRing};
    }
    for (std::int32_t Radius = 1; Radius <= MaxRadius; ++Radius)
    {
        // 方形环：上下两行整行 + 左右两列（去掉四角重复），顺序固定。
        for (std::int32_t DX = -Radius; DX <= Radius; ++DX)
        {
            if (IsOpeningAnchor(CenterX + DX, CenterY - Radius, PoiInRing))
            {
                return FSeededAnchor{CenterX + DX, CenterY - Radius, true, PoiInRing};
            }
            if (IsOpeningAnchor(CenterX + DX, CenterY + Radius, PoiInRing))
            {
                return FSeededAnchor{CenterX + DX, CenterY + Radius, true, PoiInRing};
            }
        }
        for (std::int32_t DY = -Radius + 1; DY <= Radius - 1; ++DY)
        {
            if (IsOpeningAnchor(CenterX - Radius, CenterY + DY, PoiInRing))
            {
                return FSeededAnchor{CenterX - Radius, CenterY + DY, true, PoiInRing};
            }
            if (IsOpeningAnchor(CenterX + Radius, CenterY + DY, PoiInRing))
            {
                return FSeededAnchor{CenterX + Radius, CenterY + DY, true, PoiInRing};
            }
        }
    }
    return FSeededAnchor{};
}

} // namespace World::Game
