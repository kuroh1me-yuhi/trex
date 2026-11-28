// world - Z1 world profile measurement tool (engine-independent).
//
// 目的：在**不改生成器**的前提下，对任意种子/窗口量出 Z1 验收需要的数字：
//   海洋占比、各群系面积占比、海岸线曲折度（周长/面积）、陆块（岛屿）数量、
//   高度统计、POI 密度（个/100km²，按群系）、河流连通率与平均长度、采样微秒数。
// 同时输出高度图 / 群系图的 PPM（后续可转 PNG），用于前后对比。
//
// 只读 TerrainGenerator / PoiGenerator 的公开采样接口；不写存档、不改地形。
//
// Usage:
//   z1_profile --seed 1 --center 1024 1024 --size 10240 --stride 4 \
//              --out build/z1/baseline_v14 --tag v14 [--poi-stats 1] [--png-height 1024]
#include "FactorySim/Core/World/PoiGenerator.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <queue>
#include <string>
#include <vector>

using namespace World::WorldGen;

namespace
{

struct Args
{
    std::uint32_t Seed = 1;
    std::int64_t CenterX = 1024;
    std::int64_t CenterY = 1024;
    std::int32_t Size = 10240;   // meters (tiles) per side
    std::int32_t Stride = 4;     // meters (tiles) per sample
    std::string Out = "build/z1/run";
    std::string Tag = "run";
    std::string ProfilePath;         // --profile <path>：额外写 Z1 世界档案（给 z5-env）
    std::int32_t PngHeight = 1024;
    std::int32_t RiverCells = 800; // 干流起点集水面积（4 m 汇流网格格数）：800 格 ≈ 1.28 ha
    bool bErosion = true;            // --no-erosion：关侵蚀残差，快速调参
    bool bRiver = true;              // --no-river：跳过河流追踪（大窗口探参时用）
    bool bPoiStats = true;
};

[[noreturn]] void Fail(const char* Message)
{
    std::fprintf(stderr, "z1_profile: %s\n", Message);
    std::exit(2);
}

Args ParseArgs(int Argc, char** Argv)
{
    Args A;
    for (int Index = 1; Index < Argc; ++Index)
    {
        const std::string Key = Argv[Index];
        auto Next = [&](const char* Name) -> const char* {
            if (Index + 1 >= Argc)
            {
                std::fprintf(stderr, "z1_profile: missing value for %s\n", Name);
                std::exit(2);
            }
            return Argv[++Index];
        };
        if (Key == "--seed")
        {
            A.Seed = static_cast<std::uint32_t>(std::strtoul(Next("--seed"), nullptr, 10));
        }
        else if (Key == "--center")
        {
            A.CenterX = std::strtoll(Next("--center"), nullptr, 10);
            A.CenterY = std::strtoll(Next("--center"), nullptr, 10);
        }
        else if (Key == "--size")
        {
            A.Size = static_cast<std::int32_t>(std::strtol(Next("--size"), nullptr, 10));
        }
        else if (Key == "--stride")
        {
            A.Stride = static_cast<std::int32_t>(std::strtol(Next("--stride"), nullptr, 10));
        }
        else if (Key == "--out")
        {
            A.Out = Next("--out");
        }
        else if (Key == "--tag")
        {
            A.Tag = Next("--tag");
        }
        else if (Key == "--png-height")
        {
            A.PngHeight = static_cast<std::int32_t>(std::strtol(Next("--png-height"), nullptr, 10));
        }
        else if (Key == "--no-poi")
        {
            A.bPoiStats = false;
        }
        else if (Key == "--river-cells")
        {
            A.RiverCells = static_cast<std::int32_t>(std::strtol(Next("--river-cells"), nullptr, 10));
        }
        else if (Key == "--no-erosion")
        {
            A.bErosion = false;
        }
        else if (Key == "--no-river")
        {
            A.bRiver = false;
        }
        else if (Key == "--profile")
        {
            A.ProfilePath = Next("--profile");
        }
        else
        {
            Fail("unknown argument");
        }
    }
    if (A.Stride < 1 || A.Size < 64)
    {
        Fail("bad --size/--stride");
    }
    A.Size = (A.Size / A.Stride) * A.Stride;
    return A;
}

/// 群系调色板（高度图之外的第二张证据图）。
std::array<std::uint8_t, 3> BiomeColor(Biome Value)
{
    switch (Value)
    {
    case Biome::Plains:
        return {120, 200, 90};
    case Biome::Forest:
        return {30, 110, 50};
    case Biome::Desert:
        return {225, 200, 120};
    case Biome::Volcano:
        return {110, 60, 50};
    case Biome::Ocean:
        return {25, 60, 120};
    case Biome::Alpine:
        return {235, 240, 245};
    case Biome::Lake:
        return {60, 140, 200};
    }
    return {0, 0, 0};
}

const char* Z1BiomeKey(Biome Value)
{
    switch (Value)
    {
    case Biome::Plains:
        return "plains";
    case Biome::Forest:
        return "forest";
    case Biome::Desert:
        return "desert";
    case Biome::Volcano:
        return "volcano";
    case Biome::Ocean:
        return "ocean";
    case Biome::Alpine:
        return "alpine";
    case Biome::Lake:
        return "lake";
    }
    return "unknown";
}

double Percentile(std::vector<std::int32_t> Values, double P)
{
    if (Values.empty())
    {
        return 0.0;
    }
    std::sort(Values.begin(), Values.end());
    const double Pos = P * static_cast<double>(Values.size() - 1);
    const std::size_t Lo = static_cast<std::size_t>(std::floor(Pos));
    const std::size_t Hi = std::min(Lo + 1, Values.size() - 1);
    const double Frac = Pos - static_cast<double>(Lo);
    return static_cast<double>(Values[Lo]) * (1.0 - Frac) + static_cast<double>(Values[Hi]) * Frac;
}

void WritePpm(const std::string& Path, std::int32_t Width, std::int32_t Height,
              const std::vector<std::uint8_t>& Rgb)
{
    std::FILE* File = std::fopen(Path.c_str(), "wb");
    if (File == nullptr)
    {
        std::fprintf(stderr, "z1_profile: cannot write %s\n", Path.c_str());
        return;
    }
    std::fprintf(File, "P6\n%d %d\n255\n", Width, Height);
    std::fwrite(Rgb.data(), 1, Rgb.size(), File);
    std::fclose(File);
}

} // namespace

int main(int Argc, char** Argv)
{
    const Args A = ParseArgs(Argc, Argv);
    TerrainGenerator::SetErosionBlocking(true);

    TerrainGenerator Terrain(A.Seed);
    if (!A.bErosion)
    {
        // 调参用：关掉侵蚀残差 → 不触发宏块预热（省 3–4 分钟），大尺度海陆/群系分布不变。
        Terrain.SetErosionEnabled(false);
    }
    const TerrainSettings& Settings = Terrain.GetSettings();
    const std::int32_t SeaLevelCm = Settings.SeaLevelCm;

    const auto ProfileBegin = std::chrono::steady_clock::now();

    // 宏块预热：宏块 = 2048 m；半径按窗口大小自适应（小窗口不必预热 9×9，省时间）。
    const std::int64_t MacroSize = 204800; // cm
    const std::int32_t MacroRadius =
        std::max<std::int32_t>(1, static_cast<std::int32_t>((A.Size / 2 + 2047) / 2048) + 1);
    const std::int32_t MacroCenterX =
        static_cast<std::int32_t>((A.CenterX * 100) / MacroSize);
    const std::int32_t MacroCenterY =
        static_cast<std::int32_t>((A.CenterY * 100) / MacroSize);

    const auto WarmBegin = std::chrono::steady_clock::now();
    if (A.bErosion)
    {
        Terrain.WarmupAround(MacroCenterX, MacroCenterY, MacroRadius, 0.0);
    }
    const double WarmMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - WarmBegin)
            .count();

    // ---- 采样网格 ------------------------------------------------------------
    const std::int32_t N = A.Size / A.Stride;
    const std::int64_t OriginX = A.CenterX - A.Size / 2;
    const std::int64_t OriginY = A.CenterY - A.Size / 2;
    std::vector<std::int16_t> Heights(static_cast<std::size_t>(N) * N);
    std::vector<std::uint8_t> Dominant(static_cast<std::size_t>(N) * N);

    const auto SampleBegin = std::chrono::steady_clock::now();
    for (std::int32_t J = 0; J < N; ++J)
    {
        const std::int64_t Y = OriginY + static_cast<std::int64_t>(J) * A.Stride;
        for (std::int32_t I = 0; I < N; ++I)
        {
            const std::int64_t X = OriginX + static_cast<std::int64_t>(I) * A.Stride;
            const BiomeWeights W = Terrain.SampleBiomeWeights(X, Y);
            const std::size_t Index = static_cast<std::size_t>(J) * N + I;
            Heights[Index] = Terrain.SampleHeightCm(X, Y);
            Dominant[Index] = static_cast<std::uint8_t>(W.Dominant());
        }
    }
    const double SampleMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - SampleBegin)
            .count();

    // ---- 面积 / 海洋 / 高度统计 ---------------------------------------------
    const double CellM2 = static_cast<double>(A.Stride) * A.Stride;
    std::array<std::int64_t, BiomeCount> BiomeCells{};
    std::array<std::int64_t, BiomeCount> BiomeHeightSum{};
    std::array<std::int64_t, BiomeCount> BiomeHeightMax{};
    std::int64_t OceanCells = 0;
    std::int64_t LandCells = 0;
    std::vector<std::int32_t> AllHeights;
    AllHeights.reserve(Heights.size());
    for (std::size_t Index = 0; Index < Heights.size(); ++Index)
    {
        const Biome B = static_cast<Biome>(Dominant[Index]);
        const std::int32_t H = Heights[Index];
        AllHeights.push_back(H);
        BiomeCells[BiomeIndex(B)] += 1;
        BiomeHeightSum[BiomeIndex(B)] += H;
        BiomeHeightMax[BiomeIndex(B)] = std::max<std::int64_t>(BiomeHeightMax[BiomeIndex(B)], H);
        if (B == Biome::Ocean || H < SeaLevelCm)
        {
            OceanCells += 1;
        }
        else
        {
            LandCells += 1;
        }
    }
    const std::int64_t TotalCells = static_cast<std::int64_t>(N) * N;
    const double TotalAreaKm2 = static_cast<double>(TotalCells) * CellM2 / 1.0e6;
    const double LandAreaKm2 = static_cast<double>(LandCells) * CellM2 / 1.0e6;

    auto IsOceanCell = [&](std::int32_t I, std::int32_t J) {
        const std::size_t Index = static_cast<std::size_t>(J) * N + I;
        return static_cast<Biome>(Dominant[Index]) == Biome::Ocean ||
               Heights[Index] < SeaLevelCm;
    };

    // ---- 海岸线：4 邻接海陆交界计数 -----------------------------------------
    std::int64_t CoastEdges = 0;
    for (std::int32_t J = 0; J < N; ++J)
    {
        for (std::int32_t I = 0; I < N; ++I)
        {
            const bool bOcean = IsOceanCell(I, J);
            if (I + 1 < N && bOcean != IsOceanCell(I + 1, J))
            {
                CoastEdges += 1;
            }
            if (J + 1 < N && bOcean != IsOceanCell(I, J + 1))
            {
                CoastEdges += 1;
            }
        }
    }
    const double CoastCm = static_cast<double>(CoastEdges) * static_cast<double>(A.Stride) * 100.0;
    const double CoastM = CoastCm / 100.0;

    // ---- 群系高度/坡度 + 高度带（给 z5-env 的地形分带接口）------------------
    // 坡度用中心差分：dh / (2 * stride_m)，deg = atan(slope)（与本工具其它坡度口径一致）。
    std::array<std::vector<std::int32_t>, BiomeCount> BiomeHeights;
    std::array<double, BiomeCount> BiomeSlopeSum{};
    std::array<std::int64_t, BiomeCount> BiomeSlopeCount{};
    std::int64_t BandBeachCells = 0; // 陆地 10–30 m
    std::int64_t BandMeadowCells = 0; // 30–150 m
    std::int64_t BandRockCells = 0;   // 150–250 m
    std::int64_t BandSnowCells = 0;   // > 250 m
    std::int64_t SnowCells = 0;       // 主导群系 = Alpine
    for (std::int32_t J = 0; J < N; ++J)
    {
        for (std::int32_t I = 0; I < N; ++I)
        {
            const std::size_t Index = static_cast<std::size_t>(J) * N + I;
            const Biome B = static_cast<Biome>(Dominant[Index]);
            const std::int32_t H = Heights[Index];
            if (!IsOceanCell(I, J))
            {
                BiomeHeights[BiomeIndex(B)].push_back(H);
                if (H < 3000)
                {
                    BandBeachCells += 1;
                }
                else if (H < 15000)
                {
                    BandMeadowCells += 1;
                }
                else if (H < 25000)
                {
                    BandRockCells += 1;
                }
                else
                {
                    BandSnowCells += 1;
                }
            }
            if (I > 0 && I + 1 < N && J > 0 && J + 1 < N)
            {
                const double DhCm = static_cast<double>(Heights[Index + 1]) -
                                    static_cast<double>(Heights[Index - 1]);
                const double DhY = static_cast<double>(Heights[Index + N]) -
                                   static_cast<double>(Heights[Index - N]);
                const double RunCm = 2.0 * static_cast<double>(A.Stride) * 100.0;
                const double Slope = std::sqrt(DhCm * DhCm + DhY * DhY) / RunCm;
                BiomeSlopeSum[BiomeIndex(B)] += std::atan(Slope) * 180.0 / 3.14159265358979;
                BiomeSlopeCount[BiomeIndex(B)] += 1;
            }
        }
    }
    for (std::size_t K = 0; K < static_cast<std::size_t>(BiomeCount); ++K)
    {
        if (K == static_cast<std::size_t>(Biome::Alpine))
        {
            SnowCells += static_cast<std::int64_t>(BiomeHeights[K].size());
        }
    }

    // ---- 陆块数量（岛屿/大陆）连通域 ----------------------------------------
    std::vector<std::uint8_t> Visited(Heights.size(), 0);
    std::int32_t LandComponents = 0;
    std::int64_t LargestComponentCells = 0;
    std::int64_t SmallComponents = 0;
    std::vector<std::int32_t> Stack;
    for (std::int32_t StartJ = 0; StartJ < N; ++StartJ)
    {
        for (std::int32_t StartI = 0; StartI < N; ++StartI)
        {
            const std::size_t StartIndex = static_cast<std::size_t>(StartJ) * N + StartI;
            if (Visited[StartIndex] != 0 || IsOceanCell(StartI, StartJ))
            {
                continue;
            }
            LandComponents += 1;
            std::int64_t Cells = 0;
            Stack.clear();
            Stack.push_back(StartJ * N + StartI);
            Visited[StartIndex] = 1;
            while (!Stack.empty())
            {
                const std::int32_t Cell = Stack.back();
                Stack.pop_back();
                const std::int32_t CJ = Cell / N;
                const std::int32_t CI = Cell % N;
                ++Cells;
                const std::int32_t Di[4] = {1, -1, 0, 0};
                const std::int32_t Dj[4] = {0, 0, 1, -1};
                for (int D = 0; D < 4; ++D)
                {
                    const std::int32_t NI = CI + Di[D];
                    const std::int32_t NJ = CJ + Dj[D];
                    if (NI < 0 || NJ < 0 || NI >= N || NJ >= N)
                    {
                        continue;
                    }
                    const std::size_t NIndex = static_cast<std::size_t>(NJ) * N + NI;
                    if (Visited[NIndex] == 0 && !IsOceanCell(NI, NJ))
                    {
                        Visited[NIndex] = 1;
                        Stack.push_back(NJ * N + NI);
                    }
                }
            }
            LargestComponentCells = std::max(LargestComponentCells, Cells);
            if (Cells * CellM2 < 1.0e6)
            {
                SmallComponents += 1; // < 1 km² 视为小岛
            }
        }
    }

    // ---- POI 密度 ------------------------------------------------------------
    std::array<std::int64_t, PoiKindCount> PoiByKind{};
    std::array<std::array<std::int64_t, PoiKindCount>, BiomeCount> PoiByBiomeKind{};
    std::int64_t PoiTotal = 0;
    double PoiMs = 0.0;
    if (A.bPoiStats)
    {
        const auto PoiBegin = std::chrono::steady_clock::now();
        PoiGenerator PoiGen(A.Seed);
        const std::int32_t CellSize = PoiGen.GetSettings().CellSizeTiles;
        const std::int32_t CellX0 = static_cast<std::int32_t>(OriginX / CellSize);
        const std::int32_t CellY0 = static_cast<std::int32_t>(OriginY / CellSize);
        const std::int32_t CellX1 = static_cast<std::int32_t>((OriginX + A.Size) / CellSize);
        const std::int32_t CellY1 = static_cast<std::int32_t>((OriginY + A.Size) / CellSize);
        const std::vector<Poi> Pois = PoiGen.GenerateCells(Terrain, CellX0, CellY0, CellX1, CellY1);
        for (const Poi& P : Pois)
        {
            if (P.CenterTileX < OriginX || P.CenterTileX >= OriginX + A.Size ||
                P.CenterTileY < OriginY || P.CenterTileY >= OriginY + A.Size)
            {
                continue;
            }
            PoiTotal += 1;
            PoiByKind[PoiKindIndex(P.Kind)] += 1;
            PoiByBiomeKind[BiomeIndex(P.Biome)][PoiKindIndex(P.Kind)] += 1;
        }
        PoiMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - PoiBegin)
                    .count();
    }

    // ---- 河流：4 m 汇流网格上按 D8 追踪到海 ---------------------------------
    const std::int32_t RiverStride = 4;
    const bool bSkipRiver = !A.bRiver;
    const std::int32_t RN = A.Size / RiverStride;
    std::vector<float> RiverA(static_cast<std::size_t>(RN) * RN, 0.0f);
    std::vector<std::int16_t> RiverH(static_cast<std::size_t>(RN) * RN, 0);
    const auto RiverBegin = std::chrono::steady_clock::now();
    for (std::int32_t J = 0; J < RN && !bSkipRiver; ++J)
    {
        const std::int64_t Y = OriginY + static_cast<std::int64_t>(J) * RiverStride;
        for (std::int32_t I = 0; I < RN; ++I)
        {
            const std::int64_t X = OriginX + static_cast<std::int64_t>(I) * RiverStride;
            const std::size_t Index = static_cast<std::size_t>(J) * RN + I;
            RiverA[Index] = static_cast<float>(Terrain.SampleFlowAccumulation(X, Y));
            RiverH[Index] = Terrain.SampleHeightCm(X, Y);
        }
    }
    const double RiverSampleMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - RiverBegin)
            .count();

    // 干流口径：默认 800 格 × 16 m² = 1.28 ha 集水面积。
    // 实测（seed 1）：本工程引擎的 D8 汇流在宏块（2048 m）边界重置，所以单格汇流值
    // 的物理上限就是「一个宏块内能汇集到的陆地格数」；2 km 窗口 max≈2829、4 km≈3992、
    // 10 km≈1e4 量级 —— 用 25000 格（0.4 km²）会一条河都取不到（实测 trunks=0）。
    // 800 格在 10 km 窗口能取到 ~4000 条干流，且长度量级 200–2300 m，与「河」的直觉一致。
    const float TrunkA = static_cast<float>(std::max<std::int32_t>(1, A.RiverCells));
    float MaxAccum = 0.0f;
    std::int64_t NonzeroAccum = 0;
    for (const float Value : RiverA)
    {
        MaxAccum = std::max(MaxAccum, Value);
        if (Value > 0.0f)
        {
            NonzeroAccum += 1;
        }
    }
    // ---- priority-flood 填洼：把每格的「填洼后水位」算出来 ----
    // 只读最终高度场会在 1 cm 量级的洼地里立刻卡死（旧版河流 meanLen=23 m 就是这个原因），
    // 所以按标准水文口径先填洼，再在填洼面上做 D8 下溯 —— 这样「源头到海」是可判定的。
    std::vector<std::int16_t> FillH(bSkipRiver ? 0 : RiverA.size(), 0);
    std::vector<std::uint8_t> FillClosed(bSkipRiver ? 0 : RiverA.size(), 0);
    if (!bSkipRiver)
    {
        using FHeapItem = std::pair<std::int16_t, std::size_t>;
        std::priority_queue<FHeapItem, std::vector<FHeapItem>, std::greater<FHeapItem>> Heap;
        for (std::int32_t J = 0; J < RN; ++J)
        {
            for (std::int32_t I = 0; I < RN; ++I)
            {
                const std::size_t Index = static_cast<std::size_t>(J) * RN + I;
                const bool bBorder = (I == 0 || J == 0 || I == RN - 1 || J == RN - 1);
                if (bBorder || RiverH[Index] < SeaLevelCm)
                {
                    FillClosed[Index] = 1;
                    FillH[Index] = RiverH[Index];
                    Heap.push(FHeapItem(RiverH[Index], Index));
                }
            }
        }
        while (!Heap.empty())
        {
            const FHeapItem Item = Heap.top();
            Heap.pop();
            const std::int32_t CI0 = static_cast<std::int32_t>(Item.second % RN);
            const std::int32_t CJ0 = static_cast<std::int32_t>(Item.second / RN);
            for (std::int32_t DJ = -1; DJ <= 1; ++DJ)
            {
                for (std::int32_t DI = -1; DI <= 1; ++DI)
                {
                    if (DI == 0 && DJ == 0)
                    {
                        continue;
                    }
                    const std::int32_t NI = CI0 + DI;
                    const std::int32_t NJ = CJ0 + DJ;
                    if (NI < 0 || NJ < 0 || NI >= RN || NJ >= RN)
                    {
                        continue;
                    }
                    const std::size_t NIndex = static_cast<std::size_t>(NJ) * RN + NI;
                    if (FillClosed[NIndex] != 0)
                    {
                        continue;
                    }
                    FillClosed[NIndex] = 1;
                    const std::int32_t Spill = std::min<std::int32_t>(
                        static_cast<std::int32_t>(Item.first) + 1, 30000);
                    FillH[NIndex] = static_cast<std::int16_t>(
                        std::max<std::int32_t>(RiverH[NIndex], Spill));
                    Heap.push(FHeapItem(FillH[NIndex], NIndex));
                }
            }
        }
    }

    std::vector<std::uint8_t> RiverVisited(RiverA.size(), 0);
    std::int32_t RiverCount = 0;
    std::int32_t RiverReachedSea = 0;
    std::int32_t RiverStalled = 0;
    std::int32_t RiverLeftWindow = 0;
    double RiverLengthSumM = 0.0;
    double RiverDropSumM = 0.0;
    std::int64_t TrunkCells = 0;
    double LongestRiverM = 0.0;

    // 返回值：0 = 入海，1 = 走出窗口，2 = 停在洼地（填洼边界效应）。
    const auto TraceToSea = [&](std::int32_t StartI, std::int32_t StartJ,
                                std::vector<std::size_t>& Path, std::int32_t& OutSteps,
                                std::int16_t& OutEndH) -> int
    {
        std::int32_t CI = StartI;
        std::int32_t CJ = StartJ;
        std::int32_t Steps = 0;
        int Result = 2;
        for (;;)
        {
            const std::size_t Index = static_cast<std::size_t>(CJ) * RN + CI;
            Path.push_back(Index);
            if (RiverH[Index] < SeaLevelCm)
            {
                Result = 0;
                break;
            }
            if (Steps >= 20000)
            {
                break;
            }
            // D8：填洼面上「下降最多」的一格；没有下降就停。
            std::int16_t BestH = FillH[Index];
            std::int32_t BestI = -1;
            std::int32_t BestJ = -1;
            for (std::int32_t DJ = -1; DJ <= 1; ++DJ)
            {
                for (std::int32_t DI = -1; DI <= 1; ++DI)
                {
                    if (DI == 0 && DJ == 0)
                    {
                        continue;
                    }
                    const std::int32_t NI = CI + DI;
                    const std::int32_t NJ = CJ + DJ;
                    if (NI < 0 || NJ < 0 || NI >= RN || NJ >= RN)
                    {
                        continue;
                    }
                    const std::int16_t NH = FillH[static_cast<std::size_t>(NJ) * RN + NI];
                    if (NH < BestH)
                    {
                        BestH = NH;
                        BestI = NI;
                        BestJ = NJ;
                    }
                }
            }
            if (BestI < 0)
            {
                break;
            }
            CI = BestI;
            CJ = BestJ;
            ++Steps;
        }
        if (Result != 0 && (CI == 0 || CJ == 0 || CI == RN - 1 || CJ == RN - 1))
        {
            Result = 1;
        }
        OutSteps = Steps;
        OutEndH = RiverH[static_cast<std::size_t>(CJ) * RN + CI];
        return Result;
    };

    // ---- 干流：从「集水面积 ≥ TrunkA 的上游端」起步，追踪到海 ----
    std::vector<std::size_t> Path;
    for (std::int32_t StartJ = 1; StartJ + 1 < RN && !bSkipRiver; ++StartJ)
    {
        for (std::int32_t StartI = 1; StartI + 1 < RN; ++StartI)
        {
            const std::size_t StartIndex = static_cast<std::size_t>(StartJ) * RN + StartI;
            if (RiverA[StartIndex] < TrunkA)
            {
                continue;
            }
            ++TrunkCells;
            if (RiverVisited[StartIndex] != 0)
            {
                continue;
            }
            // 只从「上游端」起步：8 邻域里没有更高汇流的同类格。
            bool bIsSource = true;
            for (std::int32_t DJ = -1; DJ <= 1 && bIsSource; ++DJ)
            {
                for (std::int32_t DI = -1; DI <= 1; ++DI)
                {
                    if (DI == 0 && DJ == 0)
                    {
                        continue;
                    }
                    const std::int32_t NI = StartI + DI;
                    const std::int32_t NJ = StartJ + DJ;
                    const std::size_t NIndex = static_cast<std::size_t>(NJ) * RN + NI;
                    if (RiverA[NIndex] >= TrunkA && RiverA[NIndex] > RiverA[StartIndex] &&
                        RiverH[NIndex] >= RiverH[StartIndex])
                    {
                        bIsSource = false;
                        break;
                    }
                }
            }
            if (!bIsSource)
            {
                continue;
            }

            Path.clear();
            std::int32_t Steps = 0;
            std::int16_t EndH = RiverH[StartIndex];
            const int Result = TraceToSea(StartI, StartJ, Path, Steps, EndH);
            for (const std::size_t Index : Path)
            {
                RiverVisited[Index] = 1;
            }
            ++RiverCount;
            if (Result == 0)
            {
                ++RiverReachedSea;
            }
            else if (Result == 1)
            {
                ++RiverLeftWindow;
            }
            else
            {
                ++RiverStalled;
            }
            const double LengthM =
                static_cast<double>(Steps) * RiverStride * std::sqrt(2.0) * 0.5;
            RiverLengthSumM += LengthM;
            RiverDropSumM += static_cast<double>(RiverH[StartIndex] - EndH) / 100.0;
            LongestRiverM = std::max(LongestRiverM, LengthM);
        }
    }

    // ---- 泉眼抽样：所有陆地格（3 格抽样）都要能流到海，用来查内陆死水洼地 ----
    std::int32_t SpringCount = 0;
    std::int32_t SpringReached = 0;
    std::int32_t SpringLeft = 0;
    std::int32_t SpringStalled = 0;
    double SpringLengthSumM = 0.0;
    for (std::int32_t J = 2; J + 2 < RN && !bSkipRiver; J += 3)
    {
        for (std::int32_t I = 2; I + 2 < RN; I += 3)
        {
            const std::size_t Index = static_cast<std::size_t>(J) * RN + I;
            if (RiverA[Index] < 1.0f || RiverH[Index] < SeaLevelCm)
            {
                continue;
            }
            if (RiverVisited[Index] != 0)
            {
                continue;
            }
            Path.clear();
            std::int32_t Steps = 0;
            std::int16_t EndH = RiverH[Index];
            const int Result = TraceToSea(I, J, Path, Steps, EndH);
            ++SpringCount;
            SpringLengthSumM += static_cast<double>(Steps) * RiverStride * std::sqrt(2.0) * 0.5;
            if (Result == 0)
            {
                ++SpringReached;
            }
            else if (Result == 1)
            {
                ++SpringLeft;
            }
            else
            {
                ++SpringStalled;
            }
        }
    }
    const double RiverMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - RiverBegin)
            .count();

    // ---- 采样微秒数（热缓存，纯 SampleHeightCm）-----------------------------
    const std::int64_t TimeX = A.CenterX;
    const std::int64_t TimeY = A.CenterY;
    volatile std::int16_t Sink = 0;
    const std::int32_t TimeIterations = 200000;
    const auto TimeBegin = std::chrono::steady_clock::now();
    for (std::int32_t Index = 0; Index < TimeIterations; ++Index)
    {
        Sink = Terrain.SampleHeightCm(TimeX + (Index & 255), TimeY + ((Index >> 8) & 255));
    }
    const double TimeUs =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - TimeBegin)
            .count() / static_cast<double>(TimeIterations);
    (void)Sink;

    // ---- 输出 ---------------------------------------------------------------
    std::string Base = A.Out;
    if (!Base.empty() && Base.back() == '/')
    {
        Base.pop_back();
    }

    // 高度图：把 [sea-300m, 400m] 映射成灰阶，海面以下用蓝色梯度。
    {
        const std::int32_t OutN = std::min(A.PngHeight, N);
        std::vector<std::uint8_t> Rgb(static_cast<std::size_t>(OutN) * OutN * 3);
        for (std::int32_t J = 0; J < OutN; ++J)
        {
            const std::int32_t SJ = J * N / OutN;
            for (std::int32_t I = 0; I < OutN; ++I)
            {
                const std::int32_t SI = I * N / OutN;
                const std::size_t Index = static_cast<std::size_t>(SJ) * N + SI;
                const std::int32_t H = Heights[Index];
                std::array<std::uint8_t, 3> C{};
                if (H < SeaLevelCm)
                {
                    const double T = std::clamp(
                        static_cast<double>(SeaLevelCm - H) / 3000.0, 0.0, 1.0);
                    C = {static_cast<std::uint8_t>(20 + 20 * (1 - T)),
                         static_cast<std::uint8_t>(50 + 60 * (1 - T)),
                         static_cast<std::uint8_t>(90 + 100 * (1 - T))};
                }
                else
                {
                    const double T = std::clamp(
                        static_cast<double>(H - SeaLevelCm) / 30000.0, 0.0, 1.0);
                    const double Shade = 0.35 + 0.65 * T;
                    // 简单山体阴影：东西向坡度
                    const std::int32_t HN = (SI + 1 < N) ? Heights[Index + 1] : H;
                    const double Dx = static_cast<double>(HN - H) / 100.0;
                    const double Light = std::clamp(0.75 - Dx * 0.06, 0.35, 1.15);
                    const double V = Shade * Light * 255.0;
                    C = {static_cast<std::uint8_t>(std::min(255.0, V * 1.0)),
                         static_cast<std::uint8_t>(std::min(255.0, V * 1.02)),
                         static_cast<std::uint8_t>(std::min(255.0, V * 0.96))};
                }
                const std::size_t Out = (static_cast<std::size_t>(J) * OutN + I) * 3;
                Rgb[Out + 0] = C[0];
                Rgb[Out + 1] = C[1];
                Rgb[Out + 2] = C[2];
            }
        }
        WritePpm(Base + "_height.ppm", OutN, OutN, Rgb);
    }

    // 群系图
    {
        const std::int32_t OutN = std::min(A.PngHeight, N);
        std::vector<std::uint8_t> Rgb(static_cast<std::size_t>(OutN) * OutN * 3);
        for (std::int32_t J = 0; J < OutN; ++J)
        {
            const std::int32_t SJ = J * N / OutN;
            for (std::int32_t I = 0; I < OutN; ++I)
            {
                const std::int32_t SI = I * N / OutN;
                const std::size_t Index = static_cast<std::size_t>(SJ) * N + SI;
                std::array<std::uint8_t, 3> C =
                    BiomeColor(static_cast<Biome>(Dominant[Index]));
                if (Heights[Index] < SeaLevelCm)
                {
                    C = BiomeColor(Biome::Ocean);
                }
                const std::size_t Out = (static_cast<std::size_t>(J) * OutN + I) * 3;
                Rgb[Out + 0] = C[0];
                Rgb[Out + 1] = C[1];
                Rgb[Out + 2] = C[2];
            }
        }
        WritePpm(Base + "_biomes.ppm", OutN, OutN, Rgb);
    }

    std::FILE* Json = std::fopen((Base + "_profile.json").c_str(), "wb");
    if (Json == nullptr)
    {
        std::fprintf(stderr, "z1_profile: cannot write json\n");
        return 2;
    }
    std::fprintf(Json, "{\n");
    std::fprintf(Json, "  \"tag\": \"%s\",\n", A.Tag.c_str());
    std::fprintf(Json, "  \"seed\": %u,\n", A.Seed);
    std::fprintf(Json, "  \"worldGenVersion\": %u,\n", WorldGenVersion);
    std::fprintf(Json, "  \"worldGenVersionName\": \"%.*s\",\n",
                 static_cast<int>(WorldGenVersionName.size()), WorldGenVersionName.data());
    std::fprintf(Json, "  \"windowMeters\": %d,\n", A.Size);
    std::fprintf(Json, "  \"strideMeters\": %d,\n", A.Stride);
    std::fprintf(Json, "  \"centerTile\": [%lld, %lld],\n",
                 static_cast<long long>(A.CenterX), static_cast<long long>(A.CenterY));
    std::fprintf(Json, "  \"totalAreaKm2\": %.3f,\n", TotalAreaKm2);
    std::fprintf(Json, "  \"landAreaKm2\": %.3f,\n", LandAreaKm2);
    std::fprintf(Json, "  \"oceanShare\": %.4f,\n",
                 static_cast<double>(OceanCells) / static_cast<double>(TotalCells));
    std::fprintf(Json, "  \"coastlineMeters\": %.1f,\n", CoastM);
    std::fprintf(Json, "  \"coastPerimeterPerAreaPerKm\": %.4f,\n",
                 CoastM / 1000.0 / LandAreaKm2);
    std::fprintf(Json, "  \"coastShapeFactor\": %.4f,\n",
                 CoastM / (2.0 * std::sqrt(3.14159265358979 * LandAreaKm2 * 1.0e6)));
    std::fprintf(Json, "  \"landComponents\": %d,\n", LandComponents);
    std::fprintf(Json, "  \"islandsUnder1Km2\": %lld,\n", static_cast<long long>(SmallComponents));
    std::fprintf(Json, "  \"largestLandKm2\": %.3f,\n",
                 static_cast<double>(LargestComponentCells) * CellM2 / 1.0e6);
    std::fprintf(Json, "  \"heightMeanCm\": %.1f,\n",
                 AllHeights.empty() ? 0.0
                                    : static_cast<double>(std::accumulate(AllHeights.begin(),
                                                                         AllHeights.end(), 0LL)) /
                                          static_cast<double>(AllHeights.size()));
    std::fprintf(Json, "  \"heightP10Cm\": %.1f,\n", Percentile(AllHeights, 0.10));
    std::fprintf(Json, "  \"heightP50Cm\": %.1f,\n", Percentile(AllHeights, 0.50));
    std::fprintf(Json, "  \"heightP90Cm\": %.1f,\n", Percentile(AllHeights, 0.90));
    std::fprintf(Json, "  \"heightP99Cm\": %.1f,\n", Percentile(AllHeights, 0.99));
    std::fprintf(Json, "  \"heightMaxCm\": %d,\n", AllHeights.empty() ? 0 : *std::max_element(AllHeights.begin(), AllHeights.end()));
    std::fprintf(Json, "  \"biomes\": [\n");
    for (std::size_t B = 0; B < BiomeCount; ++B)
    {
        const std::int64_t Cells = BiomeCells[B];
        const double Share =
            static_cast<double>(Cells) / static_cast<double>(TotalCells);
        const double AreaKm2 = static_cast<double>(Cells) * CellM2 / 1.0e6;
        const double MeanH = Cells > 0
                                 ? static_cast<double>(BiomeHeightSum[B]) / static_cast<double>(Cells) /
                                       100.0
                                 : 0.0;
        std::int64_t PoiInBiome = 0;
        for (std::size_t K = 0; K < PoiKindCount; ++K)
        {
            PoiInBiome += PoiByBiomeKind[B][K];
        }
        std::fprintf(Json,
                     "    {\"biome\": \"%s\", \"share\": %.4f, \"areaKm2\": %.2f, "
                     "\"meanHeightM\": %.2f, \"maxHeightM\": %.2f, \"poi\": %lld, "
                     "\"poiPer100Km2\": %.3f}%s\n",
                     Z1BiomeKey(static_cast<Biome>(B)), Share, AreaKm2, MeanH,
                     static_cast<double>(BiomeHeightMax[B]) / 100.0,
                     static_cast<long long>(PoiInBiome),
                     AreaKm2 > 0.1 ? static_cast<double>(PoiInBiome) * 100.0 / AreaKm2 : 0.0,
                     (B + 1 == BiomeCount) ? "" : ",");
    }
    std::fprintf(Json, "  ],\n");
    std::fprintf(Json, "  \"poiTotal\": %lld,\n", static_cast<long long>(PoiTotal));
    std::fprintf(Json, "  \"poiPer100Km2\": %.3f,\n",
                 TotalAreaKm2 > 0 ? static_cast<double>(PoiTotal) * 100.0 / TotalAreaKm2 : 0.0);
    std::fprintf(Json, "  \"poiByKind\": {");
    for (std::size_t K = 0; K < PoiKindCount; ++K)
    {
        std::fprintf(Json, "%s\"%s\": %lld", K == 0 ? "" : ", ",
                     std::string(PoiKindKey(static_cast<PoiKind>(K))).c_str(),
                     static_cast<long long>(PoiByKind[K]));
    }
    std::fprintf(Json, "},\n");
    std::fprintf(Json,
                 "  \"rivers\": {\"trunkCells\": %lld, \"count\": %d, \"reachedSea\": %d, "
                 "\"leftWindow\": %d, \"stalled\": %d, \"connectivity\": %.4f, \"meanLengthM\": %.1f, "
                 "\"longestM\": %.1f, \"meanDropM\": %.1f, \"maxAccumCells\": %.0f, "
                 "\"nonzeroAccumCells\": %lld, \"trunkThresholdCells\": %d},\n",
                 static_cast<long long>(TrunkCells), RiverCount, RiverReachedSea, RiverLeftWindow,
                 RiverStalled,
                 (RiverCount - RiverLeftWindow) > 0
                     ? static_cast<double>(RiverReachedSea) / (RiverCount - RiverLeftWindow)
                     : 0.0,
                 RiverCount > 0 ? RiverLengthSumM / RiverCount : 0.0, LongestRiverM,
                 RiverCount > 0 ? RiverDropSumM / RiverCount : 0.0,
                 static_cast<double>(MaxAccum), static_cast<long long>(NonzeroAccum), A.RiverCells);
    std::fprintf(Json,
                 "  \"springs\": {\"sampled\": %d, \"reachedSea\": %d, \"leftWindow\": %d, "
                 "\"stalled\": %d, \"connectivity\": %.4f, \"meanLengthM\": %.1f},\n",
                 SpringCount, SpringReached, SpringLeft, SpringStalled,
                 (SpringCount - SpringLeft) > 0
                     ? static_cast<double>(SpringReached) / (SpringCount - SpringLeft)
                     : 0.0,
                 SpringCount > 0 ? SpringLengthSumM / SpringCount : 0.0);
    std::fprintf(Json,
                 "  \"perf\": {\"warmupMs\": %.1f, \"sampleMs\": %.1f, "
                 "\"sampleUsPerTile\": %.3f, \"poiMs\": %.1f, \"riverMs\": %.1f, "
                 "\"profileTotalS\": %.1f}\n",
                 WarmMs, SampleMs,
                 SampleMs * 1000.0 / static_cast<double>(TotalCells), PoiMs, RiverMs,
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - ProfileBegin)
                     .count());
    std::fprintf(Json, "}\n");
    std::fclose(Json);

    // ---- Z1 世界档案（给 z5-env / UE 侧读的稳定接口）------------------------
    // 字段名一旦发布就不要再改（z5 直接读这个文件）；数值全部来自本次实测窗口。
    if (!A.ProfilePath.empty())
    {
        std::FILE* Pf = std::fopen(A.ProfilePath.c_str(), "wb");
        if (Pf == nullptr)
        {
            std::fprintf(stderr, "z1_profile: cannot write %s\n", A.ProfilePath.c_str());
        }
        else
        {
            const double LandSampled = static_cast<double>(LandCells);
            auto BandShare = [&](std::int64_t Cells) -> double {
                return LandCells > 0 ? static_cast<double>(Cells) * 100.0 / LandSampled : 0.0;
            };
            std::fprintf(Pf, "{\n");
            std::fprintf(Pf, "  \"schema\": \"z1-world-profile/1\",\n");
            std::fprintf(Pf,
                         "  \"generator\": {\"worldGenVersion\": %u, \"worldGenVersionName\": "
                         "\"%.*s\", \"algorithm\": \"ErodedV6\", \"seed\": %u},\n",
                         static_cast<unsigned>(WorldGenVersion),
                         static_cast<int>(WorldGenVersionName.size()),
                         WorldGenVersionName.data(), A.Seed);
            std::fprintf(Pf,
                         "  \"window\": {\"centerTileX\": %lld, \"centerTileY\": %lld, "
                         "\"sizeM\": %d, \"strideM\": %d, \"cells\": %lld, \"areaKm2\": %.3f},\n",
                         static_cast<long long>(A.CenterX), static_cast<long long>(A.CenterY),
                         A.Size, A.Stride, static_cast<long long>(TotalCells), TotalAreaKm2);
            std::fprintf(Pf,
                         "  \"sampling\": {\"heightCmPerM\": 100, \"seaLevelM\": %.2f, "
                         "\"oceanFraction\": %.4f, \"landAreaKm2\": %.3f},\n",
                         static_cast<double>(SeaLevelCm) / 100.0,
                         static_cast<double>(OceanCells) / static_cast<double>(TotalCells),
                         LandAreaKm2);
            // 陆地格高度集合（不含海洋格）：heightLand / heightBandsRecommended 与
            // height.landMeanM 都用它，避免把海洋负高度混进“陆地平均高度”。
            std::vector<std::int32_t> LandH;
            for (const std::vector<std::int32_t>& V : BiomeHeights)
            {
                LandH.insert(LandH.end(), V.begin(), V.end());
            }
            const double LandMeanM =
                LandH.empty()
                    ? 0.0
                    : static_cast<double>(std::accumulate(LandH.begin(), LandH.end(),
                                                          static_cast<std::int64_t>(0))) /
                          static_cast<double>(LandH.size()) / 100.0;
            std::fprintf(Pf,
                         "  \"height\": {\"landMeanM\": %.2f, \"p10M\": %.2f, \"p25M\": %.2f, "
                         "\"p50M\": %.2f, \"p75M\": %.2f, \"p90M\": %.2f, \"p99M\": %.2f, "
                         "\"maxM\": %.2f},\n",
                         LandMeanM,
                         Percentile(AllHeights, 0.10) / 100.0, Percentile(AllHeights, 0.25) / 100.0,
                         Percentile(AllHeights, 0.50) / 100.0, Percentile(AllHeights, 0.75) / 100.0,
                         Percentile(AllHeights, 0.90) / 100.0, Percentile(AllHeights, 0.99) / 100.0,
                         AllHeights.empty()
                             ? 0.0
                             : static_cast<double>(*std::max_element(AllHeights.begin(),
                                                                      AllHeights.end())) /
                                   100.0);
            // 高度带：只统计陆地格（海平面以下属海洋，不参与分带）。
            std::fprintf(Pf, "  \"heightBands\": [\n");
            std::fprintf(Pf,
                         "    {\"key\": \"beach\", \"label\": \"沙滩\", \"minM\": %.1f, "
                         "\"maxM\": 30.0, \"areaPctOfLand\": %.3f, \"areaPctOfAll\": %.3f},\n",
                         static_cast<double>(SeaLevelCm) / 100.0, BandShare(BandBeachCells),
                         static_cast<double>(BandBeachCells) * 100.0 / TotalCells);
            std::fprintf(Pf,
                         "    {\"key\": \"meadow\", \"label\": \"草甸\", \"minM\": 30.0, "
                         "\"maxM\": 150.0, \"areaPctOfLand\": %.3f, \"areaPctOfAll\": %.3f},\n",
                         BandShare(BandMeadowCells),
                         static_cast<double>(BandMeadowCells) * 100.0 / TotalCells);
            std::fprintf(Pf,
                         "    {\"key\": \"bare_rock\", \"label\": \"裸岩\", \"minM\": 150.0, "
                         "\"maxM\": 250.0, \"areaPctOfLand\": %.3f, \"areaPctOfAll\": %.3f},\n",
                         BandShare(BandRockCells),
                         static_cast<double>(BandRockCells) * 100.0 / TotalCells);
            std::fprintf(Pf,
                         "    {\"key\": \"snow\", \"label\": \"雪线以上\", \"minM\": 250.0, "
                         "\"maxM\": 327.67, \"areaPctOfLand\": %.3f, \"areaPctOfAll\": %.3f}\n",
                         BandShare(BandSnowCells),
                         static_cast<double>(BandSnowCells) * 100.0 / TotalCells);
            std::fprintf(Pf, "  ],\n");
            // ---- 陆地高度分位 + 建议分带（给 z5-env 做地形分带用）-------------
            // 上面 heightBands 是需求方给的 0–30/30–150/150–250/>250 口径；实测低地占绝对
            // 多数（陆地 p90 只有 57 m），0–30 m 一段就吃掉 1/3 陆地，做不出“沙滩”观感。
            // 这里再给一份按实测分位收窄的建议分带：0–10/10–60/60–150/150–250/>250。
            std::fprintf(Pf,
                         "  \"heightLand\": {\"cells\": %lld, \"meanM\": %.2f, \"p10M\": %.2f, "
                         "\"p25M\": %.2f, \"p50M\": %.2f, \"p75M\": %.2f, \"p90M\": %.2f, "
                         "\"p97M\": %.2f, \"p99M\": %.2f, \"maxM\": %.2f},\n",
                         static_cast<long long>(LandH.size()), LandMeanM,
                         Percentile(LandH, 0.10) / 100.0, Percentile(LandH, 0.25) / 100.0,
                         Percentile(LandH, 0.50) / 100.0, Percentile(LandH, 0.75) / 100.0,
                         Percentile(LandH, 0.90) / 100.0, Percentile(LandH, 0.97) / 100.0,
                         Percentile(LandH, 0.99) / 100.0,
                         LandH.empty() ? 0.0
                                       : static_cast<double>(*std::max_element(LandH.begin(),
                                                                               LandH.end())) /
                                             100.0);
            {
                const std::int32_t TBeach = 1000;  // 10 m
                const std::int32_t TMeadow = 6000; // 60 m
                const std::int32_t THill = 15000;  // 150 m
                const std::int32_t TRock = 25000;  // 250 m
                std::int64_t Rec[5] = {0, 0, 0, 0, 0};
                for (const std::int32_t H : LandH)
                {
                    if (H < TBeach)
                    {
                        Rec[0] += 1;
                    }
                    else if (H < TMeadow)
                    {
                        Rec[1] += 1;
                    }
                    else if (H < THill)
                    {
                        Rec[2] += 1;
                    }
                    else if (H < TRock)
                    {
                        Rec[3] += 1;
                    }
                    else
                    {
                        Rec[4] += 1;
                    }
                }
                std::fprintf(Pf, "  \"heightBandsRecommended\": [\n");
                std::fprintf(Pf,
                             "    {\"key\": \"beach\", \"label\": \"沙滩\", \"minM\": 0.0, "
                             "\"maxM\": 10.0, \"areaPctOfLand\": %.3f},\n",
                             BandShare(Rec[0]));
                std::fprintf(Pf,
                             "    {\"key\": \"meadow\", \"label\": \"草甸\", \"minM\": 10.0, "
                             "\"maxM\": 60.0, \"areaPctOfLand\": %.3f},\n",
                             BandShare(Rec[1]));
                std::fprintf(Pf,
                             "    {\"key\": \"hill\", \"label\": \"丘陵\", \"minM\": 60.0, "
                             "\"maxM\": 150.0, \"areaPctOfLand\": %.3f},\n",
                             BandShare(Rec[2]));
                std::fprintf(Pf,
                             "    {\"key\": \"bare_rock\", \"label\": \"裸岩\", \"minM\": 150.0, "
                             "\"maxM\": 250.0, \"areaPctOfLand\": %.3f},\n",
                             BandShare(Rec[3]));
                std::fprintf(Pf,
                             "    {\"key\": \"snow\", \"label\": \"雪线以上\", \"minM\": 250.0, "
                             "\"maxM\": 327.67, \"areaPctOfLand\": %.3f}\n",
                             BandShare(Rec[4]));
                std::fprintf(Pf, "  ],\n");
            }
            std::fprintf(Pf, "  \"biomes\": {\n");
            for (std::size_t B = 0; B < static_cast<std::size_t>(BiomeCount); ++B)
            {
                const std::int64_t Cells = BiomeCells[B];
                std::vector<std::int32_t> Own = BiomeHeights[B];
                const double MeanH =
                    Cells > 0 ? static_cast<double>(BiomeHeightSum[B]) / static_cast<double>(Cells) /
                                    100.0
                              : 0.0;
                const double MeanSlopeDeg =
                    BiomeSlopeCount[B] > 0
                        ? BiomeSlopeSum[B] / static_cast<double>(BiomeSlopeCount[B])
                        : 0.0;
                std::int64_t PoiInBiome = 0;
                for (std::size_t K = 0; K < PoiKindCount; ++K)
                {
                    PoiInBiome += PoiByBiomeKind[B][K];
                }
                const double BiomeAreaKm2 =
                    static_cast<double>(Cells) *
                    (static_cast<double>(A.Stride) * static_cast<double>(A.Stride) / 1.0e6);
                std::fprintf(Pf,
                             "    \"%s\": {\"cells\": %lld, \"areaPctOfAll\": %.3f, "
                             "\"areaPctOfLand\": %.3f, \"meanHeightM\": %.2f, \"p50HeightM\": %.2f, "
                             "\"maxHeightM\": %.2f, \"meanSlopeDeg\": %.2f, \"poi\": %lld, "
                             "\"poiPer100Km2\": %.3f}%s\n",
                             Z1BiomeKey(static_cast<Biome>(B)), static_cast<long long>(Cells),
                             static_cast<double>(Cells) * 100.0 / TotalCells,
                             LandCells > 0 ? static_cast<double>(Cells) * 100.0 / LandSampled : 0.0,
                             MeanH, Own.empty() ? 0.0 : Percentile(Own, 0.5) / 100.0,
                             static_cast<double>(BiomeHeightMax[B]) / 100.0, MeanSlopeDeg,
                             static_cast<long long>(PoiInBiome),
                             BiomeAreaKm2 > 0.0
                                 ? static_cast<double>(PoiInBiome) * 100.0 / BiomeAreaKm2
                                 : 0.0,
                             (B + 1 == static_cast<std::size_t>(BiomeCount)) ? "" : ",");
            }
            std::fprintf(Pf, "  },\n");
            std::fprintf(Pf,
                         "  \"coast\": {\"perimeterM\": %.1f, \"perimeterPerAreaPerKm\": %.4f, "
                         "\"shapeFactor\": %.3f, \"landComponents\": %d, \"islandsUnder1Km2\": %lld, "
                         "\"largestComponentKm2\": %.2f},\n",
                         CoastM, CoastM / 1000.0 / std::max(0.001, LandAreaKm2),
                         CoastM / (2.0 * std::sqrt(3.14159265358979 * LandAreaKm2 * 1.0e6)),
                         LandComponents, static_cast<long long>(SmallComponents),
                         static_cast<double>(LargestComponentCells) * CellM2 / 1.0e6);
            std::fprintf(Pf,
                         "  \"rivers\": {\"trunks\": %d, \"reachedSea\": %d, \"leftWindow\": %d, "
                         "\"stalled\": %d, \"connectivity\": %.4f, \"meanLengthM\": %.1f, "
                         "\"longestM\": %.1f},\n",
                         RiverCount, RiverReachedSea, RiverLeftWindow, RiverStalled,
                         (RiverCount - RiverLeftWindow) > 0
                             ? static_cast<double>(RiverReachedSea) /
                                   static_cast<double>(RiverCount - RiverLeftWindow)
                             : 0.0,
                         RiverCount > 0 ? RiverLengthSumM / RiverCount : 0.0, LongestRiverM);
            std::fprintf(Pf, "  \"poi\": {\"total\": %lld, \"per100Km2\": %.2f, \"byKind\": {",
                         static_cast<long long>(PoiTotal),
                         TotalAreaKm2 > 0 ? static_cast<double>(PoiTotal) * 100.0 / TotalAreaKm2
                                          : 0.0);
            for (std::size_t K = 0; K < PoiKindCount; ++K)
            {
                std::fprintf(Pf, "%s\"%s\": %lld", K == 0 ? "" : ", ",
                             std::string(PoiKindKey(static_cast<PoiKind>(K))).c_str(),
                             static_cast<long long>(PoiByKind[K]));
            }
            std::fprintf(Pf, "}},\n");
            // 建议值：由实测分布推出的分带/配色建议，供 z5-env 直接用（不是生成器输出）。
            std::fprintf(Pf, "  \"advice\": {\n");
            std::fprintf(Pf,
                         "    \"vegetationDensityByBiome\": {\"plains\": 0.30, \"forest\": 0.85, "
                         "\"desert\": 0.06, \"volcano\": 0.10, \"alpine\": 0.12, \"lake\": 0.02, "
                         "\"ocean\": 0.0},\n");
            std::fprintf(Pf,
                         "    \"colorBands\": [{\"key\": \"beach\", \"minM\": 0.0, \"maxM\": 10.0, "
                         "\"colorHex\": \"#D8C49B\"}, {\"key\": \"meadow\", \"minM\": 10.0, "
                         "\"maxM\": 60.0, \"colorHex\": \"#7FA45B\"}, {\"key\": \"hill\", "
                         "\"minM\": 60.0, \"maxM\": 150.0, \"colorHex\": \"#456E37\"}, "
                         "{\"key\": \"bare_rock\", \"minM\": 150.0, \"maxM\": 250.0, "
                         "\"colorHex\": \"#8B8678\"}, {\"key\": \"snow\", \"minM\": 250.0, "
                         "\"maxM\": 327.67, \"colorHex\": \"#F2F5F7\"}],\n");
            std::fprintf(Pf,
                         "    \"notes\": [\"heightBands 是需求方口径（0–30/30–150/150–250/"
                         ">250）；heightBandsRecommended 是按实测分位收窄的口径\", "
                         "\"实测陆地最低点约 17 m（海岸过渡带把陆地压到海平面以上一档），"
                         "所以按高度分不出沙滩：0–10 m 占 0%。沙滩请改判「到海岸线距离」"
                         "（建议 <= 40 m），不要用高度带\", "
                         "\"snow 带上限=int16 高度上限 327.67 m（数据结构约束，非设计目标）\", "
                         "\"森林密度建议按 0.85 与草甸 0.30 做混合，边界用群系权重插值避免硬边\"],\n");
            std::fprintf(Pf, "    \"slopeDegByBand\": {\"meadow\": \"<15\", \"hill\": \"15–30\", "
                             "\"bare_rock\": \"25–40\", \"alpine\": \"~42\"}\n");
            std::fprintf(Pf, "  }\n");
            std::fprintf(Pf, "}\n");
            std::fclose(Pf);
            std::printf("profile=%s\n", A.ProfilePath.c_str());
        }
    }


    std::printf(
        "tag=%s seed=%u version=%u %s\n"
        "  ocean=%.1f%%  land=%.1f km2  coast=%.1f m  sinuosity=%.4f/km  shape=%.3f\n"
        "  landComponents=%d  islands<1km2=%lld  largest=%.2f km2\n"
        "  height: mean=%.1f m p50=%.1f p99=%.1f max=%.1f\n"
        "  POI: total=%lld density=%.2f/100km2 kinds=%lld/%lld/%lld\n"
        "  rivers: trunks=%lld count=%d reachedSea=%d conn=%.1f%% meanLen=%.0f m "
        "maxAccum=%.0f nonzero=%lld thr=%d\n"
        "  springs: sampled=%d reachedSea=%d left=%d stalled=%d conn=%.1f%% meanLen=%.0f m\n"
        "  perf: warmup=%.0f ms sample=%.0f ms %.3f us/tile poi=%.0f ms river=%.0f ms\n",
        A.Tag.c_str(), A.Seed, WorldGenVersion, WorldGenVersionName.data(),
        100.0 * static_cast<double>(OceanCells) / static_cast<double>(TotalCells), LandAreaKm2,
        CoastM, CoastM / 1000.0 / LandAreaKm2,
        CoastM / (2.0 * std::sqrt(3.14159265358979 * LandAreaKm2 * 1.0e6)), LandComponents,
        static_cast<long long>(SmallComponents),
        static_cast<double>(LargestComponentCells) * CellM2 / 1.0e6,
        AllHeights.empty() ? 0.0
                           : static_cast<double>(std::accumulate(AllHeights.begin(),
                                                                 AllHeights.end(), 0LL)) /
                                 static_cast<double>(AllHeights.size()) / 100.0,
        Percentile(AllHeights, 0.5) / 100.0, Percentile(AllHeights, 0.99) / 100.0,
        AllHeights.empty() ? 0.0 : static_cast<double>(*std::max_element(AllHeights.begin(), AllHeights.end())) / 100.0,
        static_cast<long long>(PoiTotal),
        TotalAreaKm2 > 0 ? static_cast<double>(PoiTotal) * 100.0 / TotalAreaKm2 : 0.0,
        static_cast<long long>(PoiByKind[0]), static_cast<long long>(PoiByKind[1]),
        static_cast<long long>(PoiByKind[2]), static_cast<long long>(TrunkCells), RiverCount,
        RiverReachedSea,
        (RiverCount - RiverLeftWindow) > 0 ? 100.0 * static_cast<double>(RiverReachedSea) / (RiverCount - RiverLeftWindow) : 0.0,
        RiverCount > 0 ? RiverLengthSumM / RiverCount : 0.0,
        static_cast<double>(MaxAccum), static_cast<long long>(NonzeroAccum), A.RiverCells,
        SpringCount, SpringReached, SpringLeft, SpringStalled,
        (SpringCount - SpringLeft) > 0
            ? 100.0 * static_cast<double>(SpringReached) / (SpringCount - SpringLeft)
            : 0.0,
        SpringCount > 0 ? SpringLengthSumM / SpringCount : 0.0, WarmMs, SampleMs,
        SampleMs * 1000.0 / static_cast<double>(TotalCells), PoiMs, RiverMs);
    return 0;
}
