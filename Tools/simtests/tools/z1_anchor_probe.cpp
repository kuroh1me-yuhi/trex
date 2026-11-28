// world - Z1 诊断工具：开局锚点搜索为什么失败（只读，不进 ctest）。
//
// FindSeededAnchor 依次要求：Plains 原型、高度 > 0、坡度 <= 60 cm/格、陆地群系、
// 以及 150–300 m 环内 >= 3 个 POI。这个工具把「候选点被哪一道门槛挡下」逐环统计出来，
// 用来判断瓶颈是地形（新的大陆尺度让起点落进海里）还是 POI 密度。
//
//   build/simtests-release/z1_anchor_probe [seed ...]
#include "FactorySim/Core/World/SeededAnchor.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{

using World::Game::FSeededAnchor;
using World::Game::FindSeededAnchor;
using World::WorldGen::Biome;
using World::WorldGen::FTerrainSample;
using World::WorldGen::IsLandBiome;
using World::WorldGen::PoiGenerator;
using World::WorldGen::TerrainArchetype;
using World::WorldGen::TerrainGenerator;

struct FCounters
{
    long long Tiles = 0;
    long long Land = 0;
    long long Plains = 0;
    long long HeightOk = 0;
    long long SlopeOk = 0;
    long long LandBiome = 0;
    long long PoiOk = 0;
    int MaxPoiInRing = 0;
    long long PoiHistogram[8] = {0, 0, 0, 0, 0, 0, 0, 0};
};

} // namespace

int main(int argc, char** argv)
{
    std::vector<std::uint32_t> Seeds;
    for (int I = 1; I < argc; ++I)
    {
        Seeds.push_back(static_cast<std::uint32_t>(std::strtoul(argv[I], nullptr, 10)));
    }
    if (Seeds.empty())
    {
        Seeds = {20261116u, 1u, 7u, 424242u};
    }

    for (const std::uint32_t Seed : Seeds)
    {
        const TerrainGenerator Terrain(Seed);
        const PoiGenerator Generator(Seed);
        const FSeededAnchor Anchor = FindSeededAnchor(Terrain, Seed);

        // 起点由 FindSeededAnchor 内的同一哈希决定，这里复算一遍做统计中心。
        const std::uint64_t Hashed = World::Sim::Hash64(Seed, 0x414E43484F525431ull);
        const std::int32_t CenterX = static_cast<std::int32_t>(Hashed % 2049u) - 1024;
        const std::int32_t CenterY = static_cast<std::int32_t>((Hashed >> 21) % 2049u) - 1024;

        FCounters C;
        const std::int32_t Radius = 256;
        for (std::int32_t DY = -Radius; DY <= Radius; ++DY)
        {
            for (std::int32_t DX = -Radius; DX <= Radius; ++DX)
            {
                const std::int32_t X = CenterX + DX;
                const std::int32_t Y = CenterY + DY;
                const FTerrainSample Sample = Terrain.SampleTile(X, Y);
                C.Tiles += 1;
                if (Sample.HeightCm <= 0)
                {
                    continue;
                }
                C.Land += 1;
                if (Sample.ArchetypeId != TerrainArchetype::Plains)
                {
                    continue;
                }
                C.Plains += 1;
                C.HeightOk += 1;
                const bool bSlopeOk = Sample.SlopeCmPerTile <= 60;
                const bool bBiomeOk = IsLandBiome(Terrain.SampleBiomeWeights(X, Y).Dominant());
                if (bSlopeOk)
                {
                    C.SlopeOk += 1;
                }
                if (bBiomeOk)
                {
                    C.LandBiome += 1;
                }
                if (!bSlopeOk || !bBiomeOk)
                {
                    continue;
                }
                // 只有过了地形门槛的候选才查 POI 环（与正式实现一致）。
                const int Ring = World::Game::CountSeededCampaignPoiRing(Generator, Terrain, X, Y);
                if (Ring > C.MaxPoiInRing)
                {
                    C.MaxPoiInRing = Ring;
                }
                C.PoiHistogram[Ring < 7 ? Ring : 7] += 1;
                if (Ring >= 3)
                {
                    C.PoiOk += 1;
                }
            }
        }

        std::printf("seed=%u anchor=(%d,%d) found=%d ring=%d  center=(%d,%d) r=%d\n",
                    Seed, Anchor.TileX, Anchor.TileY, Anchor.bFound ? 1 : 0, Anchor.PoiInRing,
                    CenterX, CenterY, Radius);
        std::printf("  tiles=%lld land=%lld plains=%lld slopeOk=%lld landBiomeOk=%lld "
                    "terrainOkPoiring=%lld poiRing>=3=%lld maxRing=%d\n",
                    C.Tiles, C.Land, C.Plains, C.SlopeOk, C.LandBiome, C.PoiHistogram[0] +
                        C.PoiHistogram[1] + C.PoiHistogram[2] + C.PoiHistogram[3] +
                        C.PoiHistogram[4] + C.PoiHistogram[5] + C.PoiHistogram[6] +
                        C.PoiHistogram[7],
                    C.PoiOk, C.MaxPoiInRing);
        std::printf("  ringHistogram 0..7+: %lld %lld %lld %lld %lld %lld %lld %lld\n",
                    C.PoiHistogram[0], C.PoiHistogram[1], C.PoiHistogram[2], C.PoiHistogram[3],
                    C.PoiHistogram[4], C.PoiHistogram[5], C.PoiHistogram[6], C.PoiHistogram[7]);

        // s7/s8 那批玩法测试直接在原点附近（2..8 格）建造，所以原点必须可建造。
        int OriginLand = 0;
        int OriginFlat = 0;
        int OriginPlains = 0;
        for (std::int32_t DY = 0; DY <= 8; ++DY)
        {
            for (std::int32_t DX = 0; DX <= 8; ++DX)
            {
                const FTerrainSample Sample = Terrain.SampleTile(DX, DY);
                if (Sample.HeightCm > 0)
                {
                    ++OriginLand;
                }
                if (Sample.HeightCm > 0 && Sample.SlopeCmPerTile <= 60)
                {
                    ++OriginFlat;
                }
                if (Sample.ArchetypeId == TerrainArchetype::Plains && Sample.HeightCm > 0 &&
                    Sample.SlopeCmPerTile <= 60)
                {
                    ++OriginPlains;
                }
            }
        }
        const FTerrainSample Origin = Terrain.SampleTile(0, 0);
        std::printf("  origin 9x9: land=%d flat=%d plainsBuildable=%d  tile(0,0) h=%d cm slope=%d "
                    "archetype=%d\n",
                    OriginLand, OriginFlat, OriginPlains, Origin.HeightCm, Origin.SlopeCmPerTile,
                    static_cast<int>(Origin.ArchetypeId));
    }
    return 0;
}
