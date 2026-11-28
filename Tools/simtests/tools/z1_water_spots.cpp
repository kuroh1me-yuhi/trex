// world - Z1 诊断工具：给「拍照机位」找水体（只读，不进 ctest）。
//
// 需求来自 z3 的水体验收：tile(0,0) 落在 v15 的出生地大陆架上（55 m 草地），
// 所以水面网格只在少数低洼处露出来。这个工具在指定窗口里扫三类机位：
//   1) ocean_open  开阔海面：Ocean 群系、水深 > 8 m、方圆 300 m 全是水；
//   2) coast_sand  海岸沙滩：陆地、高度 2–12 m、24 m 内有海水，并给出朝水方向；
//   3) lake_grass  草地湖泊：Lake 群系水体、连通面积 > 0.2 km²、四周是平原/森林。
//
//   build/simtests-release/z1_water_spots [--seed N] [--center X Y] [--size M] [--stride S]
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{

using World::WorldGen::Biome;
using World::WorldGen::BiomeCount;
using World::WorldGen::BiomeIndex;
using World::WorldGen::BiomeWeights;
using World::WorldGen::TerrainGenerator;

struct FArgs
{
    std::uint32_t Seed = 1;
    std::int64_t CenterX = 1024;
    std::int64_t CenterY = 1024;
    std::int64_t SizeM = 12000;
    std::int32_t Stride = 16;
};

FArgs ParseArgs(int ArgC, char** ArgV)
{
    FArgs Out;
    for (int I = 1; I < ArgC; ++I)
    {
        const char* A = ArgV[I];
        const bool bHasNext = I + 1 < ArgC;
        if (std::strcmp(A, "--seed") == 0 && bHasNext)
        {
            Out.Seed = static_cast<std::uint32_t>(std::strtoul(ArgV[++I], nullptr, 10));
        }
        else if (std::strcmp(A, "--center") == 0 && I + 2 < ArgC)
        {
            Out.CenterX = std::strtoll(ArgV[++I], nullptr, 10);
            Out.CenterY = std::strtoll(ArgV[++I], nullptr, 10);
        }
        else if (std::strcmp(A, "--size") == 0 && bHasNext)
        {
            Out.SizeM = std::strtoll(ArgV[++I], nullptr, 10);
        }
        else if (std::strcmp(A, "--stride") == 0 && bHasNext)
        {
            Out.Stride = static_cast<std::int32_t>(std::strtol(ArgV[++I], nullptr, 10));
        }
    }
    Out.Stride = std::clamp<std::int32_t>(Out.Stride, 4, 128);
    return Out;
}

Biome Dominant(const BiomeWeights& Weights)
{
    Biome Best = Biome::Plains;
    std::uint8_t BestValue = 0;
    for (std::size_t Index = 0; Index < BiomeCount; ++Index)
    {
        if (Weights.Value[Index] > BestValue)
        {
            BestValue = Weights.Value[Index];
            Best = static_cast<Biome>(Index);
        }
    }
    return Best;
}

bool IsWaterBiome(Biome Value)
{
    return Value == Biome::Ocean || Value == Biome::Lake;
}

struct FScan
{
    std::int64_t MinX = 0;
    std::int64_t MinY = 0;
    std::int32_t Stride = 16;
    std::int32_t N = 0;
    std::vector<std::int16_t> Height;
    std::vector<std::uint8_t> Biome;  // 主导群系下标
    std::vector<std::uint8_t> Land;   // 1 = 陆地群系

    std::size_t Idx(std::int32_t I, std::int32_t J) const
    {
        return static_cast<std::size_t>(J) * static_cast<std::size_t>(N) + static_cast<std::size_t>(I);
    }
    std::int64_t TileX(std::int32_t I) const { return MinX + static_cast<std::int64_t>(I) * Stride; }
    std::int64_t TileY(std::int32_t J) const { return MinY + static_cast<std::int64_t>(J) * Stride; }
};

void BuildScan(TerrainGenerator& Terrain, const FArgs& A, FScan& Out)
{
    Out.Stride = A.Stride;
    Out.N = static_cast<std::int32_t>(A.SizeM / A.Stride);
    Out.MinX = A.CenterX - A.SizeM / 2;
    Out.MinY = A.CenterY - A.SizeM / 2;
    const std::size_t Count = static_cast<std::size_t>(Out.N) * static_cast<std::size_t>(Out.N);
    Out.Height.assign(Count, 0);
    Out.Biome.assign(Count, 0);
    Out.Land.assign(Count, 0);
    for (std::int32_t J = 0; J < Out.N; ++J)
    {
        for (std::int32_t I = 0; I < Out.N; ++I)
        {
            const std::int64_t X = Out.TileX(I);
            const std::int64_t Y = Out.TileY(J);
            const std::int16_t H = Terrain.SampleHeightCm(X, Y);
            const Biome DominantBiome = Dominant(Terrain.SampleBiomeWeights(X, Y));
            const std::size_t Index = Out.Idx(I, J);
            Out.Height[Index] = H;
            Out.Biome[Index] = static_cast<std::uint8_t>(DominantBiome);
            Out.Land[Index] = IsWaterBiome(DominantBiome) ? 0 : 1;
        }
    }
}

// 沿 8 个方向探水：返回最近水体距离（cm）与方向下标（0..7，45° 一档）。
struct FShoreProbe
{
    std::int64_t DistanceCm = -1;
    int Direction = -1;
};

FShoreProbe ProbeShore(TerrainGenerator& Terrain, std::int64_t X, std::int64_t Y,
                       std::int64_t MaxDistanceCm)
{
    static const int Dx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static const int Dy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    FShoreProbe Best;
    for (std::int64_t Step = 800; Step <= MaxDistanceCm; Step += 800)
    {
        for (int Dir = 0; Dir < 8; ++Dir)
        {
            const std::int64_t Sx = X + Dx[Dir] * Step / 100;
            const std::int64_t Sy = Y + Dy[Dir] * Step / 100;
            if (IsWaterBiome(Dominant(Terrain.SampleBiomeWeights(Sx, Sy))))
            {
                if (Best.DistanceCm < 0 || Step < Best.DistanceCm)
                {
                    Best.DistanceCm = Step;
                    Best.Direction = Dir;
                }
            }
        }
        if (Best.DistanceCm >= 0)
        {
            return Best;  // 由近到远，第一命中就是最近岸线
        }
    }
    return Best;
}

const char* DirectionName(int Dir)
{
    static const char* Names[8] = {"+X", "+X+Y", "+Y", "-X+Y", "-X", "-X-Y", "-Y", "+X-Y"};
    return Dir >= 0 && Dir < 8 ? Names[Dir] : "?";
}

// 湖/海连通面积（在扫描网格上做 4 连通）。
struct FRegion
{
    std::size_t SeedIndex = 0;
    std::int64_t Cells = 0;
    std::int64_t AreaM2 = 0;
    std::int32_t MinI = 0, MaxI = 0, MinJ = 0, MaxJ = 0;
};

FRegion FloodFill(const FScan& S, std::vector<std::uint8_t>& Visited, std::size_t Start,
                  std::uint8_t BiomeId)
{
    FRegion Region;
    Region.SeedIndex = Start;
    Region.MinI = 1000000000;
    Region.MinJ = 1000000000;
    Region.MaxI = -1000000000;
    Region.MaxJ = -1000000000;
    std::vector<std::size_t> Stack{Start};
    Visited[Start] = 1;
    while (!Stack.empty())
    {
        const std::size_t Index = Stack.back();
        Stack.pop_back();
        const std::int32_t I = static_cast<std::int32_t>(Index % static_cast<std::size_t>(S.N));
        const std::int32_t J = static_cast<std::int32_t>(Index / static_cast<std::size_t>(S.N));
        ++Region.Cells;
        Region.MinI = std::min(Region.MinI, I);
        Region.MaxI = std::max(Region.MaxI, I);
        Region.MinJ = std::min(Region.MinJ, J);
        Region.MaxJ = std::max(Region.MaxJ, J);
        static const int Dx[4] = {1, -1, 0, 0};
        static const int Dy[4] = {0, 0, 1, -1};
        for (int Dir = 0; Dir < 4; ++Dir)
        {
            const std::int32_t Ni = I + Dx[Dir];
            const std::int32_t Nj = J + Dy[Dir];
            if (Ni < 0 || Nj < 0 || Ni >= S.N || Nj >= S.N)
            {
                continue;
            }
            const std::size_t NIndex = S.Idx(Ni, Nj);
            if (Visited[NIndex] || S.Biome[NIndex] != BiomeId)
            {
                continue;
            }
            Visited[NIndex] = 1;
            Stack.push_back(NIndex);
        }
    }
    Region.AreaM2 = Region.Cells * static_cast<std::int64_t>(S.Stride) * S.Stride;
    return Region;
}

int DepthMm(std::int32_t HeightCm, std::int32_t SeaLevelCm)
{
    return static_cast<int>((static_cast<std::int64_t>(SeaLevelCm) - HeightCm) * 10);
}

} // namespace

int main(int ArgC, char** ArgV)
{
    const FArgs Args = ParseArgs(ArgC, ArgV);

    // --probe X Y：单点核对（UE 水面的两条判据：Ocean 用 SeaLevel+15cm，Lake 用块内最低点+8+10cm）。
    if (ArgC >= 5 && std::strcmp(ArgV[1], "--probe") == 0)
    {
        const std::int64_t PX = std::strtoll(ArgV[2], nullptr, 10);
        const std::int64_t PY = std::strtoll(ArgV[3], nullptr, 10);
        TerrainGenerator ProbeTerrain(Args.Seed);
        std::printf("probe seed=%u tile=(%lld,%lld) seaLevel=%dcm\n", Args.Seed,
                    static_cast<long long>(PX), static_cast<long long>(PY),
                    ProbeTerrain.GetSettings().SeaLevelCm);
        for (int K = 0; K < 4; ++K)
        {
            const std::int64_t X = PX + K * 400;
            const std::int64_t Y = PY + K * 400;
            const BiomeWeights W = ProbeTerrain.SampleBiomeWeights(X, Y);
            std::printf("  tile=(%lld,%lld) h=%.2fm ocean=%u lake=%u plains=%u forest=%u dominant=%d arch=%d\n",
                        static_cast<long long>(X), static_cast<long long>(Y),
                        ProbeTerrain.SampleHeightCm(X, Y) / 100.0, W.Value[BiomeIndex(Biome::Ocean)],
                        W.Value[BiomeIndex(Biome::Lake)], W.Value[BiomeIndex(Biome::Plains)],
                        W.Value[BiomeIndex(Biome::Forest)], static_cast<int>(Dominant(W)),
                        static_cast<int>(ProbeTerrain.SampleArchetype(X, Y)));
        }
        return 0;
    }

    TerrainGenerator Terrain(Args.Seed);
    const std::int32_t SeaLevelCm = Terrain.GetSettings().SeaLevelCm;

    std::printf("seed=%u center=(%lld,%lld) size=%lldm stride=%dm seaLevel=%dcm (%.1f m)\n",
                Args.Seed, static_cast<long long>(Args.CenterX), static_cast<long long>(Args.CenterY),
                static_cast<long long>(Args.SizeM), Args.Stride, SeaLevelCm, SeaLevelCm / 100.0);

    FScan Scan;
    BuildScan(Terrain, Args, Scan);
    std::printf("scan grid %dx%d cells (%lld m pitch)\n", Scan.N, Scan.N,
                static_cast<long long>(Scan.Stride));

    // ---- 1) 开阔海面 ----
    int BestOceanScore = -1;
    std::int64_t OceanX = 0;
    std::int64_t OceanY = 0;
    std::int32_t OceanH = 0;
    int OceanListed = 0;
    for (std::int32_t J = 0; J < Scan.N && OceanListed < 6; ++J)
    {
        for (std::int32_t I = 0; I < Scan.N && OceanListed < 6; ++I)
        {
            const std::size_t Index = Scan.Idx(I, J);
            if (Scan.Biome[Index] != static_cast<std::uint8_t>(Biome::Ocean))
            {
                continue;
            }
            const std::int32_t H = Scan.Height[Index];
            if (SeaLevelCm - H < 800)
            {
                continue;  // 要 > 8 m 水深
            }
            // 300 m 环内 24 点必须全是海水；再要求 1 km 环也全水（找不到时退回 300 m 口径）
            bool bAllWater = true;
            bool bWideWater = true;
            for (int K = 0; K < 32 && bAllWater; ++K)
            {
                const double Angle = K * 3.14159265358979 * 2.0 / 32.0;
                for (const int Radius : {300, 600, 1000})
                {
                    const std::int64_t X = Scan.TileX(I) + static_cast<std::int64_t>(std::cos(Angle) * Radius);
                    const std::int64_t Y = Scan.TileY(J) + static_cast<std::int64_t>(std::sin(Angle) * Radius);
                    if (!IsWaterBiome(Dominant(Terrain.SampleBiomeWeights(X, Y))))
                    {
                        bAllWater = false;
                        if (Radius > 300)
                        {
                            bWideWater = false;
                        }
                        break;
                    }
                }
            }
            if (!bAllWater)
            {
                continue;
            }
            const int WideRank = bWideWater ? 1 : 0;
            const int Score = (WideRank * 100000) + (SeaLevelCm - H);
            if (Score > BestOceanScore)
            {
                BestOceanScore = Score;
                OceanX = Scan.TileX(I);
                OceanY = Scan.TileY(J);
                OceanH = H;
            }
            if (OceanListed < 6)
            {
                std::printf("  ocean_cand[%d] tile=(%lld,%lld) ground=%.1fm depth=%.1fm\n", OceanListed,
                            static_cast<long long>(Scan.TileX(I)), static_cast<long long>(Scan.TileY(J)),
                            H / 100.0, (SeaLevelCm - H) / 100.0);
                ++OceanListed;
            }
        }
    }
    std::printf("ocean_open  tile=(%lld,%lld) ground=%.1fm depth=%.1fm\n",
                static_cast<long long>(OceanX), static_cast<long long>(OceanY), OceanH / 100.0,
                (SeaLevelCm - OceanH) / 100.0);

    // ---- 2) 海岸沙滩 ----
    std::int64_t CoastX = 0;
    std::int64_t CoastY = 0;
    std::int32_t CoastH = 0;
    int CoastDir = -1;
    int CoastListed = 0;
    for (std::int32_t J = 1; J + 1 < Scan.N && CoastListed < 6; ++J)
    {
        for (std::int32_t I = 1; I + 1 < Scan.N && CoastListed < 6; ++I)
        {
            const std::size_t Index = Scan.Idx(I, J);
            if (Scan.Biome[Index] == static_cast<std::uint8_t>(Biome::Ocean) ||
                Scan.Biome[Index] == static_cast<std::uint8_t>(Biome::Lake))
            {
                continue;
            }
            const std::int32_t H = Scan.Height[Index];
            if (H < 200 || H > 1200)
            {
                continue;  // 2–12 m
            }
            const FShoreProbe Probe = ProbeShore(Terrain, Scan.TileX(I), Scan.TileY(J), 2400);
            if (Probe.DistanceCm < 0)
            {
                continue;
            }
            if (CoastListed == 0 || H < CoastH)
            {
                CoastX = Scan.TileX(I);
                CoastY = Scan.TileY(J);
                CoastH = H;
                CoastDir = Probe.Direction;
            }
            std::printf("  coast_cand[%d] tile=(%lld,%lld) ground=%.1fm shore=%lldcm facing=%s\n",
                        CoastListed, static_cast<long long>(Scan.TileX(I)),
                        static_cast<long long>(Scan.TileY(J)), H / 100.0,
                        static_cast<long long>(Probe.DistanceCm), DirectionName(Probe.Direction));
            ++CoastListed;
        }
    }
    std::printf("coast_sand  tile=(%lld,%lld) ground=%.1fm facing=%s\n",
                static_cast<long long>(CoastX), static_cast<long long>(CoastY), CoastH / 100.0,
                DirectionName(CoastDir));

    // ---- 3) 草地湖泊 ----
    std::vector<std::uint8_t> Visited(Scan.Biome.size(), 0);
    FRegion BestLake;
    for (std::int32_t J = 0; J < Scan.N; ++J)
    {
        for (std::int32_t I = 0; I < Scan.N; ++I)
        {
            const std::size_t Index = Scan.Idx(I, J);
            if (Visited[Index] || Scan.Biome[Index] != static_cast<std::uint8_t>(Biome::Lake))
            {
                continue;
            }
            const FRegion Region = FloodFill(Scan, Visited, Index,
                                             static_cast<std::uint8_t>(Biome::Lake));
            if (Region.AreaM2 > BestLake.AreaM2)
            {
                BestLake = Region;
            }
        }
    }
    if (BestLake.AreaM2 > 0)
    {
        // 取湖心（质心附近最深的格），并核对四周是平原/森林。
        const std::int32_t CenterI = (BestLake.MinI + BestLake.MaxI) / 2;
        const std::int32_t CenterJ = (BestLake.MinJ + BestLake.MaxJ) / 2;
        std::size_t LakeIndex = Scan.Idx(CenterI, CenterJ);
        std::int32_t LakeH = Scan.Height[LakeIndex];
        for (std::int32_t J = BestLake.MinJ; J <= BestLake.MaxJ; ++J)
        {
            for (std::int32_t I = BestLake.MinI; I <= BestLake.MaxI; ++I)
            {
                const std::size_t Index = Scan.Idx(I, J);
                if (Scan.Biome[Index] == static_cast<std::uint8_t>(Biome::Lake) &&
                    Scan.Height[Index] < LakeH)
                {
                    LakeH = Scan.Height[Index];
                    LakeIndex = Index;
                    (void)LakeH;
                }
            }
        }
        const std::int32_t FinalI = static_cast<std::int32_t>(LakeIndex % static_cast<std::size_t>(Scan.N));
        const std::int32_t FinalJ = static_cast<std::int32_t>(LakeIndex / static_cast<std::size_t>(Scan.N));
        int GrassRing = 0;
        int RingSamples = 0;
        for (int K = 0; K < 64; ++K)
        {
            const double Angle = K * 3.14159265358979 * 2.0 / 64.0;
            const std::int64_t X = Scan.TileX(FinalI) + static_cast<std::int64_t>(std::cos(Angle) * 260.0);
            const std::int64_t Y = Scan.TileY(FinalJ) + static_cast<std::int64_t>(std::sin(Angle) * 260.0);
            const Biome RingBiome = Dominant(Terrain.SampleBiomeWeights(X, Y));
            if (RingBiome == Biome::Plains || RingBiome == Biome::Forest)
            {
                ++GrassRing;
            }
            ++RingSamples;
        }
        std::printf("lake_grass  tile=(%lld,%lld) ground=%.1fm area=%.2fkm2 grassRing=%d/%d\n",
                    static_cast<long long>(Scan.TileX(FinalI)),
                    static_cast<long long>(Scan.TileY(FinalJ)), Scan.Height[LakeIndex] / 100.0,
                    BestLake.AreaM2 / 1.0e6, GrassRing, RingSamples);
    }
    else
    {
        std::printf("lake_grass  none found in window\n");
    }

    (void)DepthMm;
    return 0;
}
