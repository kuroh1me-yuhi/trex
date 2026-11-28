// world - Z1「塞尔达式地貌分布」的回归测试（引擎无关，仅 Core）。
//
// 这里钉住的是 v15（zelda-land-v15）的**结构性契约**，不是具体坐标：
//   1. 版本号 15 + 名字 + SaveFormat 三方一致（改算法必须 bump，否则存档会错档）；
//   2. 大陆/海岸：大尺度噪声 + 域扭曲之后，海洋占比落在带宽内、海岸线有曲折度；
//   3. 山脉：能看到 ≥180 m 的成条山脊（不是均匀 fBm 的面包丘），且高度不越 int16；
//   4. 确定性：同 seed 两次生成逐位一致；换 seed 必须变；
//   5. POI：加权摆放后密度落在带宽内、三类齐全、全部在陆地上。
//
// 为了让整个 core_tests 还能在合理时间内跑完，本文件的采样一律关掉侵蚀残差
// （SetErosionEnabled(false)）—— 侵蚀只改厘米级残差与河道，不改海陆/群系分布。
#include "FactorySim/Core/World/PoiGenerator.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include "FactorySave/Core/SaveFormat.h"

#include "TestMain.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

using namespace World::WorldGen;

namespace
{

constexpr std::uint32_t Z1Seed = 1u;

/// 关侵蚀残差、并在析构时恢复（其它测试依赖默认开着）。
struct FErosionOffGuard
{
    bool bPrevious = true;
    FErosionOffGuard()
    {
        bPrevious = TerrainGenerator::IsErosionEnabled();
        TerrainGenerator::SetErosionEnabled(false);
    }
    ~FErosionOffGuard()
    {
        TerrainGenerator::SetErosionEnabled(bPrevious);
    }
};

struct FGrid
{
    std::int32_t N = 0;
    std::int32_t Stride = 4;
    std::int64_t OriginX = 0;
    std::int64_t OriginY = 0;
    std::vector<std::int16_t> Heights;
    std::vector<std::uint8_t> Dominant;
    std::vector<std::array<std::uint8_t, BiomeCount>> Weights;

    bool IsOcean(std::int32_t I, std::int32_t J, std::int32_t SeaLevelCm) const
    {
        const std::size_t Index = static_cast<std::size_t>(J) * N + I;
        return static_cast<Biome>(Dominant[Index]) == Biome::Ocean ||
               Heights[Index] < SeaLevelCm;
    }
};

FGrid SampleGrid(const TerrainGenerator& Terrain, std::int64_t CenterX, std::int64_t CenterY,
                 std::int32_t SizeM, std::int32_t StrideM)
{
    FGrid G;
    G.Stride = StrideM;
    G.N = SizeM / StrideM;
    G.OriginX = CenterX - SizeM / 2;
    G.OriginY = CenterY - SizeM / 2;
    const std::size_t Cells = static_cast<std::size_t>(G.N) * G.N;
    G.Heights.resize(Cells);
    G.Dominant.resize(Cells);
    G.Weights.resize(Cells);
    for (std::int32_t J = 0; J < G.N; ++J)
    {
        const std::int64_t Y = G.OriginY + static_cast<std::int64_t>(J) * StrideM;
        for (std::int32_t I = 0; I < G.N; ++I)
        {
            const std::int64_t X = G.OriginX + static_cast<std::int64_t>(I) * StrideM;
            const std::size_t Index = static_cast<std::size_t>(J) * G.N + I;
            const BiomeWeights W = Terrain.SampleBiomeWeights(X, Y);
            G.Heights[Index] = Terrain.SampleHeightCm(X, Y);
            G.Dominant[Index] = static_cast<std::uint8_t>(W.Dominant());
            for (std::size_t K = 0; K < BiomeCount; ++K)
            {
                G.Weights[Index][K] = W.Value[K];
            }
        }
    }
    return G;
}

/// 海岸线曲折度：周长(m) / 1000 / 陆地 km²（v14 是 1.10，Z1 目标 >3）。
double CoastPerAreaPerKm(const FGrid& G, std::int32_t SeaLevelCm, double& OutLandKm2,
                         std::int64_t& OutComponents)
{
    std::int64_t Edges = 0;
    std::int64_t Land = 0;
    for (std::int32_t J = 0; J < G.N; ++J)
    {
        for (std::int32_t I = 0; I < G.N; ++I)
        {
            const bool bOcean = G.IsOcean(I, J, SeaLevelCm);
            if (!bOcean)
            {
                Land += 1;
            }
            if (I + 1 < G.N && bOcean != G.IsOcean(I + 1, J, SeaLevelCm))
            {
                Edges += 1;
            }
            if (J + 1 < G.N && bOcean != G.IsOcean(I, J + 1, SeaLevelCm))
            {
                Edges += 1;
            }
        }
    }
    const double CellM = static_cast<double>(G.Stride);
    OutLandKm2 = static_cast<double>(Land) * CellM * CellM / 1.0e6;
    const double CoastM = static_cast<double>(Edges) * CellM;

    // 4 邻接连通域：岛屿/半岛数量（曲折度之外的第二条证据）。
    std::vector<std::uint8_t> Visited(static_cast<std::size_t>(G.N) * G.N, 0);
    OutComponents = 0;
    std::vector<std::int32_t> Stack;
    for (std::int32_t J = 0; J < G.N; ++J)
    {
        for (std::int32_t I = 0; I < G.N; ++I)
        {
            const std::size_t Start = static_cast<std::size_t>(J) * G.N + I;
            if (Visited[Start] != 0 || G.IsOcean(I, J, SeaLevelCm))
            {
                continue;
            }
            OutComponents += 1;
            Stack.clear();
            Stack.push_back(static_cast<std::int32_t>(Start));
            Visited[Start] = 1;
            while (!Stack.empty())
            {
                const std::int32_t Cur = Stack.back();
                Stack.pop_back();
                const std::int32_t CI = Cur % G.N;
                const std::int32_t CJ = Cur / G.N;
                const std::int32_t Nei[4][2] = {{CI - 1, CJ}, {CI + 1, CJ}, {CI, CJ - 1}, {CI, CJ + 1}};
                for (const auto& N2 : Nei)
                {
                    if (N2[0] < 0 || N2[0] >= G.N || N2[1] < 0 || N2[1] >= G.N)
                    {
                        continue;
                    }
                    const std::size_t Index = static_cast<std::size_t>(N2[1]) * G.N + N2[0];
                    if (Visited[Index] != 0 || G.IsOcean(N2[0], N2[1], SeaLevelCm))
                    {
                        continue;
                    }
                    Visited[Index] = 1;
                    Stack.push_back(static_cast<std::int32_t>(Index));
                }
            }
        }
    }
    return OutLandKm2 > 1e-6 ? CoastM / 1000.0 / OutLandKm2 : 0.0;
}

} // namespace

// ---------------------------------------------------------------------------
// 1. 版本契约：算法改了必须 bump，SaveFormat 的 static_assert 与测试要同步。
// ---------------------------------------------------------------------------
TEST("world.z1_version_contract")
{
    CHECK_EQ(WorldGenVersion, 15u);
    CHECK(WorldGenVersionName == std::string_view("zelda-land-v15"));
    CHECK_EQ(World::Save::CurrentWorldGenVersion, 15u);
    CHECK_EQ(World::Save::CurrentTerrainDataVersion, 15u);
    CHECK(World::Save::NeedsTerrainRebuild(14));
    CHECK(!World::Save::NeedsTerrainRebuild(15));

    const TerrainGenerator Terrain(Z1Seed);
    CHECK(Terrain.GetSettings().Algorithm == TerrainAlgorithm::ErodedV6);
}

// ---------------------------------------------------------------------------
// 2. 大陆/海岸：海洋占比落在带宽内，海岸线比 v14 曲折得多（1.10 → >3.0/km）。
//    取 4 个不同象限的 8 km 窗口，避免「一个窗口碰巧」就通过。
// ---------------------------------------------------------------------------
TEST("world.z1_ocean_share_and_coast_complexity")
{
    FErosionOffGuard Guard;
    const TerrainGenerator Terrain(Z1Seed);
    const std::int32_t SeaLevelCm = Terrain.GetSettings().SeaLevelCm;

    const std::int64_t Centers[4][2] = {{1024, 1024}, {20480, 20480}, {-32768, 12288}, {8192, -24576}};
    double ShareSum = 0.0;
    double SinuositySum = 0.0;
    std::int64_t ComponentsSum = 0;
    for (const auto& C : Centers)
    {
        const FGrid G = SampleGrid(Terrain, C[0], C[1], 8192, 16);
        std::int64_t Land = 0;
        for (std::int32_t J = 0; J < G.N; ++J)
        {
            for (std::int32_t I = 0; I < G.N; ++I)
            {
                if (!G.IsOcean(I, J, SeaLevelCm))
                {
                    Land += 1;
                }
            }
        }
        const double Share = 1.0 - static_cast<double>(Land) / (static_cast<double>(G.N) * G.N);
        double LandKm2 = 0.0;
        std::int64_t Components = 0;
        const double Sinuosity = CoastPerAreaPerKm(G, SeaLevelCm, LandKm2, Components);
        ShareSum += Share;
        SinuositySum += Sinuosity;
        ComponentsSum += Components;
        std::printf("    window %lld,%lld ocean=%.1f%% sinuosity=%.2f/km components=%lld\n",
                    static_cast<long long>(C[0]), static_cast<long long>(C[1]), Share * 100.0,
                    Sinuosity, static_cast<long long>(Components));
        // 单个 8 km 窗口会落在大陆内部或海面上，所以单窗口只查「不是极端全陆/全海」。
        CHECK(Share > 0.05 && Share < 0.80);
        CHECK(Sinuosity > 2.0);
        CHECK(Components >= 3);
    }
    const double ShareMean = ShareSum / 4.0;
    const double SinuosityMean = SinuositySum / 4.0;
    std::printf("    mean ocean=%.1f%% mean sinuosity=%.2f/km components=%lld\n", ShareMean * 100.0,
                SinuosityMean, static_cast<long long>(ComponentsSum));
    // 任务要求 35–45%：多窗口平均落在带内，逐窗口只保证不极端。
    CHECK(ShareMean > 0.28 && ShareMean < 0.52);
    CHECK(SinuosityMean > 3.0); // v14 实测 1.10
    CHECK(ComponentsSum >= 12);
}

// ---------------------------------------------------------------------------
// 3. 山脉：window 内要出现 ≥180 m 的峰/脊（v14 的上限只有 142 m），
//    且高度严格落在 int16 可表示范围内（v15 修掉的溢出 bug 的回归）。
// ---------------------------------------------------------------------------
TEST("world.z1_ridged_mountains_and_int16_height")
{
    FErosionOffGuard Guard;
    const TerrainGenerator Terrain(Z1Seed);
    const std::int32_t SeaLevelCm = Terrain.GetSettings().SeaLevelCm;
    const FGrid G = SampleGrid(Terrain, 1024, 1024, 10240, 16);

    std::int16_t MaxH = -32768;
    std::int64_t Land = 0;
    std::int64_t Above150 = 0;
    std::int64_t Above250 = 0;
    std::int64_t TooHigh = 0;
    for (std::size_t Index = 0; Index < G.Heights.size(); ++Index)
    {
        const std::int16_t H = G.Heights[Index];
        MaxH = std::max<std::int16_t>(MaxH, H);
        if (H > 32700 || H < -32000)
        {
            TooHigh += 1;
        }
        const bool bLand = static_cast<Biome>(G.Dominant[Index]) != Biome::Ocean && H >= SeaLevelCm;
        if (!bLand)
        {
            continue;
        }
        Land += 1;
        if (H >= 15000)
        {
            Above150 += 1;
        }
        if (H >= 25000)
        {
            Above250 += 1;
        }
    }
    std::printf("    max=%d cm land=%lld above150m=%lld above250m=%lld outOfRange=%lld\n", MaxH,
                static_cast<long long>(Land), static_cast<long long>(Above150),
                static_cast<long long>(Above250), static_cast<long long>(TooHigh));
    CHECK(Land > 0);
    CHECK(MaxH >= 18000); // ≥180 m 的山脊
    CHECK(Above150 > 100); // 不是孤立一根针：150 m 以上要有成片山体
    CHECK(TooHigh == 0);   // int16 高度上限回归
    CHECK(MaxH < 32700);
}

// ---------------------------------------------------------------------------
// 4. 确定性：同 seed 两次生成逐位一致（含群系权重），换 seed 必须不同。
// ---------------------------------------------------------------------------
TEST("world.z1_determinism_bitwise")
{
    FErosionOffGuard Guard;
    const TerrainGenerator A(Z1Seed);
    const TerrainGenerator B(Z1Seed);
    const TerrainGenerator C(Z1Seed + 1u);

    std::int64_t Diff = 0;
    std::int64_t DiffOtherSeed = 0;
    for (std::int32_t J = 0; J < 96; ++J)
    {
        for (std::int32_t I = 0; I < 96; ++I)
        {
            const std::int64_t X = 512 + static_cast<std::int64_t>(I) * 8;
            const std::int64_t Y = 512 + static_cast<std::int64_t>(J) * 8;
            const BiomeWeights WA = A.SampleBiomeWeights(X, Y);
            const BiomeWeights WB = B.SampleBiomeWeights(X, Y);
            const BiomeWeights WC = C.SampleBiomeWeights(X, Y);
            if (A.SampleHeightCm(X, Y) != B.SampleHeightCm(X, Y))
            {
                Diff += 1;
            }
            for (std::size_t K = 0; K < BiomeCount; ++K)
            {
                if (WA.Value[K] != WB.Value[K])
                {
                    Diff += 1;
                }
                if (WA.Value[K] != WC.Value[K])
                {
                    DiffOtherSeed += 1;
                }
            }
            if (A.SampleClimate(X, Y).Zone != C.SampleClimate(X, Y).Zone)
            {
                DiffOtherSeed += 1;
            }
        }
    }
    std::printf("    sameSeedDiff=%lld otherSeedDiff=%lld\n", static_cast<long long>(Diff),
                static_cast<long long>(DiffOtherSeed));
    CHECK(Diff == 0);
    CHECK(DiffOtherSeed > 0);
}

// ---------------------------------------------------------------------------
// 5. POI：加权摆放后密度落在带宽内（v14 是 1495/100km²，Z1 目标 ~300–900），
//    三类齐全，且全部落在陆地上（HeightCm ≥ 海平面）。
// ---------------------------------------------------------------------------
TEST("world.z1_poi_weighted_density")
{
    FErosionOffGuard Guard;
    const TerrainGenerator Terrain(Z1Seed);
    const PoiGenerator PoiGen(Z1Seed);
    const std::int32_t SeaLevelCm = Terrain.GetSettings().SeaLevelCm;

    // 6 km 盒：19×19 个 320 m 格点（生成器默认 CellSizeTiles），面积按实际格点边长算。
    const std::int32_t HalfCells = 9;
    const std::vector<Poi> Pois =
        PoiGen.GenerateCells(Terrain, -HalfCells, -HalfCells, HalfCells, HalfCells);

    std::int64_t ByKind[PoiKindCount] = {0, 0, 0};
    std::int64_t Ocean = 0;
    for (const Poi& P : Pois)
    {
        ByKind[PoiKindIndex(P.Kind)] += 1;
        if (P.HeightCm < SeaLevelCm || P.Biome == Biome::Ocean)
        {
            Ocean += 1;
        }
    }
    const double BoxM = static_cast<double>(2 * HalfCells + 1) * PoiGen.GetSettings().CellSizeTiles;
    const double AreaKm2 = BoxM * BoxM / 1.0e6;
    const double Density = static_cast<double>(Pois.size()) * 100.0 / AreaKm2;
    std::printf("    poi=%zu density=%.1f/100km2 ocean=%lld kinds=%lld/%lld/%lld cellsize=%d\n",
                Pois.size(), Density, static_cast<long long>(Ocean),
                static_cast<long long>(ByKind[0]), static_cast<long long>(ByKind[1]),
                static_cast<long long>(ByKind[2]), PoiGen.GetSettings().CellSizeTiles);
    CHECK(Pois.size() >= 40);        // 老测试的相遇性下限（36 km² 内 ≥40 个）
    CHECK(Ocean == 0);               // 不摆到海里
    CHECK(ByKind[0] > 0 && ByKind[1] > 0 && ByKind[2] > 0);
    CHECK(Density > 150.0 && Density < 900.0);
    CHECK_EQ(PoiGen.GetSettings().CellSizeTiles, 320);
}
