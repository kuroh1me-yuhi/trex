// world - W7 诊断工具：在世界里找「真能存水的湖盆」（只读，不进 ctest）。
//
// BuildLake 的水位是「块内湖掩码最低点 + LakeLiftCm + 湖岸淹没」，只有当湖底是真正的平底盆时
// 才会积出可见水面。这个工具按 32 m 格扫一个窗口，把湖掩码（Biome::Lake 权重 >= 64）的
// 4 连通分量逐个算「填到坑底 + LakeDepthCm 时的水面面积 / 外溢格数 / 平底比例」，按水面
// 面积从大到小排 —— 用来挑湖泊验收机位，并给水位规则的改法提供数字。
//
//   build/w7-simtools/z1_lake_scan [--seed N] [--center X Y] [--size M] [--stride S]
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
    std::int64_t CenterX = 0;
    std::int64_t CenterY = 0;
    std::int64_t SizeM = 16384;
    std::int32_t Stride = 32;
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
    Out.Stride = std::clamp<std::int32_t>(Out.Stride, 8, 128);
    return Out;
}

struct FComponent
{
    std::int64_t Cells = 0;
    std::int32_t MinCm = 0;
    std::int32_t MaxCm = 0;
    std::int64_t FillCells = 0;   // 高度 < min + LakeDepthCm 的格数
    std::int64_t SpillCells = 0;  // 水格外邻非掩码且更低
    double CentroidX = 0.0;
    double CentroidY = 0.0;
    std::int64_t AreaM2 = 0;
    std::int64_t FillAreaM2 = 0;
};

} // namespace

int main(int ArgC, char** ArgV)
{
    const FArgs Args = ParseArgs(ArgC, ArgV);
    TerrainGenerator Terrain(Args.Seed);
    const std::int32_t LakeDepthCm = Terrain.GetSettings().LakeDepthCm;

    const std::int32_t N = static_cast<std::int32_t>(Args.SizeM / Args.Stride);
    const std::int64_t MinX = Args.CenterX - Args.SizeM / 2;
    const std::int64_t MinY = Args.CenterY - Args.SizeM / 2;
    const std::size_t Count = static_cast<std::size_t>(N) * static_cast<std::size_t>(N);

    std::vector<std::int32_t> Height(Count, 0);
    std::vector<std::uint8_t> Mask(Count, 0);
    for (std::int32_t J = 0; J < N; ++J)
    {
        for (std::int32_t I = 0; I < N; ++I)
        {
            const std::int64_t X = MinX + static_cast<std::int64_t>(I) * Args.Stride;
            const std::int64_t Y = MinY + static_cast<std::int64_t>(J) * Args.Stride;
            const std::size_t Index = static_cast<std::size_t>(J) * N + static_cast<std::size_t>(I);
            Height[Index] = Terrain.SampleHeightCm(X, Y);
            const BiomeWeights W = Terrain.SampleBiomeWeights(X, Y);
            Mask[Index] = W.Value[BiomeIndex(Biome::Lake)] >= 64 ? 1 : 0;
        }
    }

    std::vector<std::uint8_t> Visited(Count, 0);
    std::vector<FComponent> Components;
    static const int Dx[4] = {1, -1, 0, 0};
    static const int Dy[4] = {0, 0, 1, -1};
    for (std::int32_t J = 0; J < N; ++J)
    {
        for (std::int32_t I = 0; I < N; ++I)
        {
            const std::size_t Start = static_cast<std::size_t>(J) * N + static_cast<std::size_t>(I);
            if (Visited[Start] || !Mask[Start])
            {
                continue;
            }
            std::vector<std::size_t> Stack{Start};
            std::vector<std::size_t> Members;
            Visited[Start] = 1;
            FComponent C;
            C.MinCm = 1000000000;
            C.MaxCm = -1000000000;
            while (!Stack.empty())
            {
                const std::size_t Index = Stack.back();
                Stack.pop_back();
                Members.push_back(Index);
                const std::int32_t Ci = static_cast<std::int32_t>(Index % static_cast<std::size_t>(N));
                const std::int32_t Cj = static_cast<std::int32_t>(Index / static_cast<std::size_t>(N));
                C.MinCm = std::min(C.MinCm, Height[Index]);
                C.MaxCm = std::max(C.MaxCm, Height[Index]);
                C.CentroidX += MinX + static_cast<double>(Ci) * Args.Stride;
                C.CentroidY += MinY + static_cast<double>(Cj) * Args.Stride;
                for (int Dir = 0; Dir < 4; ++Dir)
                {
                    const std::int32_t Ni = Ci + Dx[Dir];
                    const std::int32_t Nj = Cj + Dy[Dir];
                    if (Ni < 0 || Nj < 0 || Ni >= N || Nj >= N)
                    {
                        continue;
                    }
                    const std::size_t NIndex = static_cast<std::size_t>(Nj) * N + static_cast<std::size_t>(Ni);
                    if (Visited[NIndex] || !Mask[NIndex])
                    {
                        continue;
                    }
                    Visited[NIndex] = 1;
                    Stack.push_back(NIndex);
                }
            }
            C.Cells = static_cast<std::int64_t>(Members.size());
            C.CentroidX /= static_cast<double>(std::max<std::int64_t>(1, C.Cells));
            C.CentroidY /= static_cast<double>(std::max<std::int64_t>(1, C.Cells));
            C.AreaM2 = C.Cells * Args.Stride * Args.Stride;
            const std::int32_t Level = C.MinCm + LakeDepthCm;
            for (const std::size_t Index : Members)
            {
                if (Height[Index] >= Level)
                {
                    continue;
                }
                ++C.FillCells;
                const std::int32_t Ci = static_cast<std::int32_t>(Index % static_cast<std::size_t>(N));
                const std::int32_t Cj = static_cast<std::int32_t>(Index / static_cast<std::size_t>(N));
                for (int Dir = 0; Dir < 4; ++Dir)
                {
                    const std::int32_t Ni = Ci + Dx[Dir];
                    const std::int32_t Nj = Cj + Dy[Dir];
                    if (Ni < 0 || Nj < 0 || Ni >= N || Nj >= N)
                    {
                        continue;
                    }
                    const std::size_t NIndex = static_cast<std::size_t>(Nj) * N + static_cast<std::size_t>(Ni);
                    if (!Mask[NIndex] && Height[NIndex] < Level)
                    {
                        ++C.SpillCells;
                        break;
                    }
                }
            }
            C.FillAreaM2 = C.FillCells * Args.Stride * Args.Stride;
            if (C.Cells >= 8)  // 太小的分量不报
            {
                Components.push_back(C);
            }
        }
    }

    std::sort(Components.begin(), Components.end(), [](const FComponent& A, const FComponent& B) {
        return A.FillAreaM2 > B.FillAreaM2;
    });

    std::printf("seed=%u center=(%lld,%lld) size=%lldm stride=%dm lakeDepth=%dcm components=%zu\n", Args.Seed,
                static_cast<long long>(Args.CenterX), static_cast<long long>(Args.CenterY),
                static_cast<long long>(Args.SizeM), Args.Stride, LakeDepthCm, Components.size());
    const std::size_t Top = std::min<std::size_t>(Components.size(), 12);
    for (std::size_t Index = 0; Index < Top; ++Index)
    {
        const FComponent& C = Components[Index];
        std::printf("  #%zu tile=(%lld,%lld) maskArea=%.2fkm2 fill=%.0fm2 min=%dm max=%dm spread=%dm spillCells=%lld\n", Index,
                    static_cast<long long>(C.CentroidX), static_cast<long long>(C.CentroidY), C.AreaM2 / 1.0e6,
                    static_cast<double>(C.FillAreaM2), C.MinCm / 100, C.MaxCm / 100, (C.MaxCm - C.MinCm) / 100,
                    static_cast<long long>(C.SpillCells));
    }
    return 0;
}
