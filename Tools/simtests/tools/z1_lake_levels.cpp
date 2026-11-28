// world - W7 诊断工具：量湖泊水位的候选规则（只读，不进 ctest）。
//
// 需求来自 W7 水体验收：BuildLake 现在用「128 m 块内 Lake 掩码格的最低点 + LakeLiftCm(8) +
// E8LakeShoreSubmergeCm(10) = +18 cm」当水位，而 z3 实测 97 个湖块里只有 5 块产出几何、
// 全场 89 个三角 —— 也就是水沿着地形等高线摊成一条 4 m 宽的细带。这个工具在一个窗口里
// 把湖掩码（Biome::Lake 权重 >= 64）的高度分布、连通分量、以及若干候选水位规则的水面
// 面积/外溢风险都算出来，用数字决定改法。
//
//   build/w7-simtools/z1_lake_levels [--seed N] [--tile X Y] [--window M] [--pitch M]
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

namespace
{

using World::WorldGen::Biome;
using World::WorldGen::BiomeIndex;
using World::WorldGen::BiomeWeights;
using World::WorldGen::TerrainGenerator;

struct FArgs
{
    std::uint32_t Seed = 20261122;
    std::int64_t TileX = 896;
    std::int64_t TileY = 6688;
    std::int64_t WindowM = 512;
    std::int32_t Pitch = 4;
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
        else if (std::strcmp(A, "--tile") == 0 && I + 2 < ArgC)
        {
            Out.TileX = std::strtoll(ArgV[++I], nullptr, 10);
            Out.TileY = std::strtoll(ArgV[++I], nullptr, 10);
        }
        else if (std::strcmp(A, "--window") == 0 && bHasNext)
        {
            Out.WindowM = std::strtoll(ArgV[++I], nullptr, 10);
        }
        else if (std::strcmp(A, "--pitch") == 0 && bHasNext)
        {
            Out.Pitch = static_cast<std::int32_t>(std::strtol(ArgV[++I], nullptr, 10));
        }
    }
    Out.Pitch = std::clamp<std::int32_t>(Out.Pitch, 2, 32);
    Out.WindowM = std::clamp<std::int64_t>(Out.WindowM, 128, 2048);
    return Out;
}

std::uint8_t LakeWeight(const BiomeWeights& W)
{
    return W.Value[BiomeIndex(Biome::Lake)];
}

int Percentile(const std::vector<int>& Sorted, double P)
{
    if (Sorted.empty())
    {
        return 0;
    }
    const double Pos = P * static_cast<double>(Sorted.size() - 1);
    const std::size_t Index = static_cast<std::size_t>(Pos + 0.5);
    return Sorted[std::min(Index, Sorted.size() - 1)];
}

struct FGrid
{
    std::int32_t N = 0;
    std::int64_t MinX = 0;
    std::int64_t MinY = 0;
    std::int32_t Pitch = 4;
    std::vector<std::int32_t> Height;
    std::vector<std::uint8_t> Weight;
    std::vector<std::uint8_t> Mask;   // 1 = 湖掩码（权重 >= 64）

    std::size_t Idx(std::int32_t I, std::int32_t J) const
    {
        return static_cast<std::size_t>(J) * static_cast<std::size_t>(N) + static_cast<std::size_t>(I);
    }
    std::int64_t TileX(std::int32_t I) const { return MinX + static_cast<std::int64_t>(I) * Pitch; }
    std::int64_t TileY(std::int32_t J) const { return MinY + static_cast<std::int64_t>(J) * Pitch; }
};

void BuildGrid(TerrainGenerator& Terrain, const FArgs& A, FGrid& Out)
{
    Out.Pitch = A.Pitch;
    Out.N = static_cast<std::int32_t>(A.WindowM / A.Pitch);
    Out.MinX = A.TileX - A.WindowM / 2;
    Out.MinY = A.TileY - A.WindowM / 2;
    const std::size_t Count = static_cast<std::size_t>(Out.N) * static_cast<std::size_t>(Out.N);
    Out.Height.assign(Count, 0);
    Out.Weight.assign(Count, 0);
    Out.Mask.assign(Count, 0);
    for (std::int32_t J = 0; J < Out.N; ++J)
    {
        for (std::int32_t I = 0; I < Out.N; ++I)
        {
            const std::int64_t X = Out.TileX(I);
            const std::int64_t Y = Out.TileY(J);
            const std::size_t Index = Out.Idx(I, J);
            Out.Height[Index] = Terrain.SampleHeightCm(X, Y);
            const std::uint8_t W = LakeWeight(Terrain.SampleBiomeWeights(X, Y));
            Out.Weight[Index] = W;
            Out.Mask[Index] = W >= 64 ? 1 : 0;
        }
    }
}

/** 水面统计：给定格集合（掩码分量）与水位，算淹没格数、面积、以及「悬空外溢」（水面高于紧邻的非掩码地形）。 */
struct FWaterStat
{
    std::int64_t Cells = 0;
    std::int64_t AreaM2 = 0;
    std::int64_t SpillCells = 0;   // 水格的四邻里存在非掩码且更低的格子 → 水面高出干地
    std::int64_t DeepestCm = 0;
};

FWaterStat Measure(const FGrid& G, const std::vector<std::uint8_t>& InComponent, std::int32_t Level)
{
    FWaterStat Out;
    static const int Dx[4] = {1, -1, 0, 0};
    static const int Dy[4] = {0, 0, 1, -1};
    for (std::int32_t J = 0; J < G.N; ++J)
    {
        for (std::int32_t I = 0; I < G.N; ++I)
        {
            const std::size_t Index = G.Idx(I, J);
            if (!InComponent[Index] || G.Height[Index] >= Level)
            {
                continue;
            }
            ++Out.Cells;
            Out.AreaM2 += static_cast<std::int64_t>(G.Pitch) * G.Pitch;
            Out.DeepestCm = std::max<std::int64_t>(Out.DeepestCm, Level - G.Height[Index]);
            for (int Dir = 0; Dir < 4; ++Dir)
            {
                const std::int32_t Ni = I + Dx[Dir];
                const std::int32_t Nj = J + Dy[Dir];
                if (Ni < 0 || Nj < 0 || Ni >= G.N || Nj >= G.N)
                {
                    continue;
                }
                const std::size_t NIndex = G.Idx(Ni, Nj);
                if (!G.Mask[NIndex] && G.Height[NIndex] < Level)
                {
                    ++Out.SpillCells;
                }
            }
        }
    }
    return Out;
}

void PrintRule(const char* Name, const FWaterStat& S, double LevelCm)
{
    std::printf("    %-26s level=%8.1fcm area=%7.0fm2 cells=%5lld deepest=%3lldcm spillCells=%lld\n", Name,
                LevelCm, static_cast<double>(S.AreaM2), static_cast<long long>(S.Cells),
                static_cast<long long>(S.DeepestCm), static_cast<long long>(S.SpillCells));
}

} // namespace

int main(int ArgC, char** ArgV)
{
    const FArgs Args = ParseArgs(ArgC, ArgV);
    TerrainGenerator Terrain(Args.Seed);
    const std::int32_t SeaLevelCm = Terrain.GetSettings().SeaLevelCm;
    const std::int32_t LakeDepthCm = Terrain.GetSettings().LakeDepthCm;

    std::printf("seed=%u tile=(%lld,%lld) window=%lldm pitch=%dm seaLevel=%dcm lakeDepth=%dcm\n", Args.Seed,
                static_cast<long long>(Args.TileX), static_cast<long long>(Args.TileY),
                static_cast<long long>(Args.WindowM), Args.Pitch, SeaLevelCm, LakeDepthCm);

    FGrid Grid;
    BuildGrid(Terrain, Args, Grid);

    // ---- 掩码高度分布 ----
    std::vector<int> MaskHeights;
    int MaskCells = 0;
    for (std::int32_t J = 0; J < Grid.N; ++J)
    {
        for (std::int32_t I = 0; I < Grid.N; ++I)
        {
            const std::size_t Index = Grid.Idx(I, J);
            if (Grid.Mask[Index])
            {
                ++MaskCells;
                MaskHeights.push_back(Grid.Height[Index]);
            }
        }
    }
    std::sort(MaskHeights.begin(), MaskHeights.end());
    std::printf("mask cells=%d (%.3f km2)  min=%dcm p10=%d p25=%d p50=%d p75=%d p90=%d max=%d  spread=%dcm\n",
                MaskCells, MaskCells * Grid.Pitch * Grid.Pitch / 1.0e6,
                MaskHeights.empty() ? 0 : MaskHeights.front(), Percentile(MaskHeights, 0.10),
                Percentile(MaskHeights, 0.25), Percentile(MaskHeights, 0.50), Percentile(MaskHeights, 0.75),
                Percentile(MaskHeights, 0.90), MaskHeights.empty() ? 0 : MaskHeights.back(),
                MaskHeights.empty() ? 0 : MaskHeights.back() - MaskHeights.front());

    // ---- 连通分量（4 连通），取包含 tile 的那个（不在掩码里就取最大的） ----
    std::vector<std::uint8_t> Visited(static_cast<std::size_t>(Grid.N) * Grid.N, 0);
    std::vector<std::uint8_t> Best;
    std::int64_t BestCells = -1;
    const std::int32_t CenterI = Grid.N / 2;
    const std::int32_t CenterJ = Grid.N / 2;
    std::size_t CenterComponentSeed = static_cast<std::size_t>(-1);
    static const int Dx[4] = {1, -1, 0, 0};
    static const int Dy[4] = {0, 0, 1, -1};
    for (std::int32_t J = 0; J < Grid.N; ++J)
    {
        for (std::int32_t I = 0; I < Grid.N; ++I)
        {
            const std::size_t Start = Grid.Idx(I, J);
            if (Visited[Start] || !Grid.Mask[Start])
            {
                continue;
            }
            std::vector<std::size_t> Stack{Start};
            std::vector<std::uint8_t> Mark(Grid.Mask.size(), 0);
            Mark[Start] = 1;
            Visited[Start] = 1;
            std::int64_t Cells = 0;
            while (!Stack.empty())
            {
                const std::size_t Index = Stack.back();
                Stack.pop_back();
                ++Cells;
                const std::int32_t Ci = static_cast<std::int32_t>(Index % static_cast<std::size_t>(Grid.N));
                const std::int32_t Cj = static_cast<std::int32_t>(Index / static_cast<std::size_t>(Grid.N));
                for (int Dir = 0; Dir < 4; ++Dir)
                {
                    const std::int32_t Ni = Ci + Dx[Dir];
                    const std::int32_t Nj = Cj + Dy[Dir];
                    if (Ni < 0 || Nj < 0 || Ni >= Grid.N || Nj >= Grid.N)
                    {
                        continue;
                    }
                    const std::size_t NIndex = Grid.Idx(Ni, Nj);
                    if (Mark[NIndex] || !Grid.Mask[NIndex])
                    {
                        continue;
                    }
                    Mark[NIndex] = 1;
                    Visited[NIndex] = 1;
                    Stack.push_back(NIndex);
                }
            }
            if (Mark[Grid.Idx(CenterI, CenterJ)])
            {
                CenterComponentSeed = Start;
            }
            if (Cells > BestCells)
            {
                BestCells = Cells;
                Best = Mark;
            }
        }
    }
    (void)CenterComponentSeed;

    // 窗口中心若落在掩码上，优先用它所在分量（否则用最大分量）
    if (!Grid.Mask[Grid.Idx(CenterI, CenterJ)])
    {
        std::printf("note: tile itself is not lake mask; using the largest component in the window\n");
    }

    std::int64_t ComponentCells = 0;
    std::vector<int> ComponentHeights;
    for (std::size_t Index = 0; Index < Best.size(); ++Index)
    {
        if (!Best[Index])
        {
            continue;
        }
        ++ComponentCells;
        ComponentHeights.push_back(Grid.Height[Index]);
    }
    std::sort(ComponentHeights.begin(), ComponentHeights.end());
    const int CompMin = ComponentHeights.empty() ? 0 : ComponentHeights.front();
    std::printf("component cells=%lld (%.3f km2) min=%dcm p25=%d p50=%d max=%dcm\n",
                static_cast<long long>(ComponentCells), ComponentCells * Grid.Pitch * Grid.Pitch / 1.0e6, CompMin,
                Percentile(ComponentHeights, 0.25), Percentile(ComponentHeights, 0.50),
                ComponentHeights.empty() ? 0 : ComponentHeights.back());

    // 外沿：分量内、且四邻里有非掩码格的格子，取最低高度 = 溢出口
    int SpillCm = 1000000000;
    for (std::int32_t J = 0; J < Grid.N; ++J)
    {
        for (std::int32_t I = 0; I < Grid.N; ++I)
        {
            const std::size_t Index = Grid.Idx(I, J);
            if (!Best[Index])
            {
                continue;
            }
            for (int Dir = 0; Dir < 4; ++Dir)
            {
                const std::int32_t Ni = I + Dx[Dir];
                const std::int32_t Nj = J + Dy[Dir];
                if (Ni < 0 || Nj < 0 || Ni >= Grid.N || Nj >= Grid.N)
                {
                    continue;
                }
                if (!Grid.Mask[Grid.Idx(Ni, Nj)])
                {
                    SpillCm = std::min(SpillCm, Grid.Height[Index]);
                    break;
                }
            }
        }
    }

    // ---- 候选水位规则 ----
    std::printf("rules:\n");
    // A: 现状 —— 每个 128 m 块各自 lowest+18cm，这里按块模拟（窗口内切块）
    {
        std::int64_t TotalArea = 0;
        std::int64_t TotalCells = 0;
        std::int64_t Spill = 0;
        std::int64_t Blocks = 0;
        const std::int32_t CellsPerBlock = 12800 / Grid.Pitch;
        for (std::int32_t Bk = 0; Bk * CellsPerBlock < Grid.N; ++Bk)
        {
            for (std::int32_t Bj = 0; Bj * CellsPerBlock < Grid.N; ++Bj)
            {
                int BlockMin = 1000000000;
                bool bAny = false;
                for (std::int32_t J = Bj * CellsPerBlock; J < std::min(Grid.N, (Bj + 1) * CellsPerBlock); ++J)
                {
                    for (std::int32_t I = Bk * CellsPerBlock; I < std::min(Grid.N, (Bk + 1) * CellsPerBlock); ++I)
                    {
                        const std::size_t Index = Grid.Idx(I, J);
                        if (Grid.Mask[Index])
                        {
                            bAny = true;
                            BlockMin = std::min(BlockMin, Grid.Height[Index]);
                        }
                    }
                }
                if (!bAny)
                {
                    continue;
                }
                ++Blocks;
                // 只统计该块内的水格
                const std::int32_t Level = BlockMin + 18;
                for (std::int32_t J = Bj * CellsPerBlock; J < std::min(Grid.N, (Bj + 1) * CellsPerBlock); ++J)
                {
                    for (std::int32_t I = Bk * CellsPerBlock; I < std::min(Grid.N, (Bk + 1) * CellsPerBlock); ++I)
                    {
                        const std::size_t Index = Grid.Idx(I, J);
                        if (!Grid.Mask[Index] || Grid.Height[Index] >= Level)
                        {
                            continue;
                        }
                        ++TotalCells;
                        TotalArea += static_cast<std::int64_t>(Grid.Pitch) * Grid.Pitch;
                        for (int Dir = 0; Dir < 4; ++Dir)
                        {
                            const std::int32_t Ni = I + Dx[Dir];
                            const std::int32_t Nj = J + Dy[Dir];
                            if (Ni < 0 || Nj < 0 || Ni >= Grid.N || Nj >= Grid.N)
                            {
                                continue;
                            }
                            const std::size_t NIndex = Grid.Idx(Ni, Nj);
                            if (!Grid.Mask[NIndex] && Grid.Height[NIndex] < Level)
                            {
                                ++Spill;
                            }
                        }
                    }
                }
            }
        }
        FWaterStat S;
        S.Cells = TotalCells;
        S.AreaM2 = TotalArea;
        S.SpillCells = Spill;
        PrintRule("A: 128m block min+18 (now)", S, 18.0);
    }
    {
        const FWaterStat S = Measure(Grid, Best, CompMin + 18);
        PrintRule("B: component min+18", S, 18.0);
    }
    {
        const FWaterStat S = Measure(Grid, Best, CompMin + LakeDepthCm / 2);
        PrintRule("C: component min+depth/2", S, LakeDepthCm / 2.0);
    }
    {
        const FWaterStat S = Measure(Grid, Best, CompMin + LakeDepthCm);
        PrintRule("D: component min+depth", S, LakeDepthCm);
    }
    {
        const int P50 = Percentile(ComponentHeights, 0.50);
        const FWaterStat S = Measure(Grid, Best, P50);
        PrintRule("E: component p50", S, P50 - CompMin);
    }
    {
        if (SpillCm < 1000000000)
        {
            const FWaterStat S = Measure(Grid, Best, SpillCm);
            PrintRule("F: spill (rim min)", S, SpillCm - CompMin);
        }
        else
        {
            std::printf("    F: spill (rim min)        no rim inside the window\n");
        }
    }

    // ---- 剖面：过 tile 的 X/Y 线，每 8 m 一点（看湖盆形状） ----
    const std::int32_t Step = 8 / Grid.Pitch > 0 ? 8 / Grid.Pitch : 1;
    std::printf("profile X @Y=%lld:\n  ", static_cast<long long>(Args.TileY));
    for (std::int32_t I = 0; I < Grid.N; I += Step)
    {
        std::printf("%d%s", Grid.Height[Grid.Idx(I, CenterJ)], Grid.Mask[Grid.Idx(I, CenterJ)] ? "*" : " ");
    }
    std::printf("\nprofile Y @X=%lld:\n  ", static_cast<long long>(Args.TileX));
    for (std::int32_t J = 0; J < Grid.N; J += Step)
    {
        std::printf("%d%s", Grid.Height[Grid.Idx(CenterI, J)], Grid.Mask[Grid.Idx(CenterI, J)] ? "*" : " ");
    }
    std::printf("\n  (* = lake mask cell; values are height cm)\n");
    return 0;
}
