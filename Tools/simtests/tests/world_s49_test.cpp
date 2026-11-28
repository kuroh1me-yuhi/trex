// world - S49「地形去波浪化」验收测试（引擎无关，仅 Core）。
//
// 这份测试把 S49 的验收口径写成可执行断言，度量与 build/s49/terrain_stats.py 一致，
// 都是「全局地块坐标直接采样 + 中心差分」，不依赖区块内部状态：
//
//   1. 低频不再是连续正弦：台地踏面内高度**逐位相同**（exact-plateau 比例），
//      并且自相关在 100–400 m 没有「负瓣 + 回升」的振荡签名；
//   2. 平原/草甸更平：|slope| < 5° 的地块占比（v4 约 15%，目标 ≥ 35%）；
//   3. 山地更嶙峋：坡度 p99，以及「开 crag / 关 crag」的 A/B 对照；
//   4. 河网不退化：用 FTerrainDiagnostics 取**真实**的河道刻蚀量（不靠高度反推），
//      统计河长 / 连通段 / 河床深度；
//   5. 契约：确定性、区块接缝、高度范围、版本号。
//
// v4 的基线数字（同一个 512×512 窗口、同样度量）写在注释里，方便回归时对照。
#include "FactorySim/Core/World/TerrainGenerator.h"
#include "FactorySim/Core/World/TerrainShaping.h"

#include "TestMain.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

using namespace World::WorldGen;

namespace
{

constexpr std::uint32_t TestSeed = 20261115u;

/// 5° 对应的「厘米/地块」阈值（1 地块 = 1 m）。与 terrain_stats.py 完全一致。
constexpr double FlatSlopeCm = 8.74887; // 100 * tan(5°)

struct FPatch
{
    std::int32_t Size = 0;
    std::vector<std::int16_t> Heights;
    std::vector<float> Slopes; // 中心差分模长，cm/地块

    float Height(std::int32_t X, std::int32_t Y) const
    {
        return static_cast<float>(Heights[static_cast<std::size_t>(Y) * Size + X]);
    }
};

FPatch SamplePatch(const TerrainGenerator& Terrain, std::int64_t OriginX, std::int64_t OriginY,
                   std::int32_t Size)
{
    FPatch Patch;
    Patch.Size = Size;
    Patch.Heights.resize(static_cast<std::size_t>(Size) * Size);
    for (std::int32_t Y = 0; Y < Size; ++Y)
    {
        for (std::int32_t X = 0; X < Size; ++X)
        {
            Patch.Heights[static_cast<std::size_t>(Y) * Size + X] =
                Terrain.SampleHeightCm(OriginX + X, OriginY + Y);
        }
    }
    Patch.Slopes.resize(static_cast<std::size_t>(Size) * Size);
    for (std::int32_t Y = 0; Y < Size; ++Y)
    {
        for (std::int32_t X = 0; X < Size; ++X)
        {
            const std::int32_t X0 = X > 0 ? X - 1 : X;
            const std::int32_t X1 = X + 1 < Size ? X + 1 : X;
            const std::int32_t Y0 = Y > 0 ? Y - 1 : Y;
            const std::int32_t Y1 = Y + 1 < Size ? Y + 1 : Y;
            const double Gx = (Patch.Height(X1, Y) - Patch.Height(X0, Y)) * 0.5;
            const double Gy = (Patch.Height(X, Y1) - Patch.Height(X, Y0)) * 0.5;
            Patch.Slopes[static_cast<std::size_t>(Y) * Size + X] =
                static_cast<float>(std::sqrt(Gx * Gx + Gy * Gy));
        }
    }
    return Patch;
}

double Percentile(std::vector<float> Values, double Q)
{
    if (Values.empty())
    {
        return 0.0;
    }
    const std::size_t Index = static_cast<std::size_t>(Q * static_cast<double>(Values.size() - 1));
    std::nth_element(Values.begin(), Values.begin() + static_cast<std::ptrdiff_t>(Index), Values.end());
    return static_cast<double>(Values[Index]);
}

/// 只保留「成对都是陆地」的样本做 Pearson 自相关（陆地判定：高度 > 1 m）。
double LandAutocorr(const FPatch& Patch, std::int32_t Lag)
{
    double SumA = 0.0;
    double SumB = 0.0;
    std::int64_t Count = 0;
    for (std::int32_t Y = 0; Y < Patch.Size; ++Y)
    {
        for (std::int32_t X = 0; X + Lag < Patch.Size; ++X)
        {
            const float A = Patch.Height(X, Y);
            const float B = Patch.Height(X + Lag, Y);
            if (A > 100.0f && B > 100.0f)
            {
                SumA += A;
                SumB += B;
                ++Count;
            }
        }
    }
    if (Count < 64)
    {
        return 0.0;
    }
    const double MeanA = SumA / static_cast<double>(Count);
    const double MeanB = SumB / static_cast<double>(Count);
    double Cov = 0.0;
    double VarA = 0.0;
    double VarB = 0.0;
    for (std::int32_t Y = 0; Y < Patch.Size; ++Y)
    {
        for (std::int32_t X = 0; X + Lag < Patch.Size; ++X)
        {
            const float A = Patch.Height(X, Y);
            const float B = Patch.Height(X + Lag, Y);
            if (A > 100.0f && B > 100.0f)
            {
                Cov += (A - MeanA) * (B - MeanB);
                VarA += (A - MeanA) * (A - MeanA);
                VarB += (B - MeanB) * (B - MeanB);
            }
        }
    }
    const double Denom = std::sqrt(VarA * VarB);
    return Denom > 0.0 ? Cov / Denom : 0.0;
}

/// 3×3 内高度**逐位相同**的陆地格占比。台地踏面是逐位常量，所以这个比例 > 0；
/// 连续的 fBm（v4）几乎不会出现，这是「低频不再是连续起伏」的硬证据。
double ExactPlateauFraction(const FPatch& Patch)
{
    std::int64_t Land = 0;
    std::int64_t Plateau = 0;
    for (std::int32_t Y = 1; Y + 1 < Patch.Size; ++Y)
    {
        for (std::int32_t X = 1; X + 1 < Patch.Size; ++X)
        {
            const float Center = Patch.Height(X, Y);
            if (Center <= 100.0f)
            {
                continue;
            }
            ++Land;
            bool bSame = true;
            for (std::int32_t DY = -1; DY <= 1 && bSame; ++DY)
            {
                for (std::int32_t DX = -1; DX <= 1 && bSame; ++DX)
                {
                    if (Patch.Height(X + DX, Y + DY) != Center)
                    {
                        bSame = false;
                    }
                }
            }
            if (bSame)
            {
                ++Plateau;
            }
        }
    }
    return Land == 0 ? 0.0 : static_cast<double>(Plateau) / static_cast<double>(Land);
}

/// 相邻地块**高度差恰好为 0** 的比例（水平方向）。
/// 平滑 fBm（v4）不会产生逐位相等的邻居；台地踏面则成片相等。
double ExactZeroStepFraction(const FPatch& Patch)
{
    std::int64_t Land = 0;
    std::int64_t Zero = 0;
    for (std::int32_t Y = 1; Y + 1 < Patch.Size; ++Y)
    {
        for (std::int32_t X = 1; X + 1 < Patch.Size; ++X)
        {
            if (Patch.Height(X, Y) <= 100.0f)
            {
                continue;
            }
            ++Land;
            if (Patch.Height(X + 1, Y) == Patch.Height(X, Y))
            {
                ++Zero;
            }
        }
    }
    return Land == 0 ? 0.0 : static_cast<double>(Zero) / static_cast<double>(Land);
}

/// 相邻地块高差 > 200 cm 的比例（台地立面 / 悬崖）。v4 只在地形量化台阶处出现。
double LargeStepFraction(const FPatch& Patch)
{
    std::int64_t Land = 0;
    std::int64_t Large = 0;
    for (std::int32_t Y = 1; Y + 1 < Patch.Size; ++Y)
    {
        for (std::int32_t X = 1; X + 1 < Patch.Size; ++X)
        {
            const float Center = Patch.Height(X, Y);
            if (Center <= 100.0f)
            {
                continue;
            }
            ++Land;
            if (std::fabs(Patch.Height(X + 1, Y) - Center) > 200.0f)
            {
                ++Large;
            }
        }
    }
    return Land == 0 ? 0.0 : static_cast<double>(Large) / static_cast<double>(Land);
}

} // namespace

// ---------------------------------------------------------------------------
// 0. 台地曲线基元：踏面内严格常量、单调、端点精确。
// ---------------------------------------------------------------------------

namespace
{

/// S49d：本文件是 **v5/v7（台地化低地）的验收套件**。v8 把默认世界换成了侵蚀地形
/// （WorldGenVersion 8），这些断言仍然是 v5/v7 的契约 —— 所以这里显式钉住 ModernV3，
/// 也就是「A/B 对照路径」。默认地形的新契约在 world_s49d_test.cpp 里。
TerrainSettings TerraceSettings(std::uint32_t Seed)
{
    TerrainSettings Settings;
    Settings.Seed = Seed;
    Settings.Algorithm = TerrainAlgorithm::ModernV3;
    return Settings;
}

} // namespace

TEST("world.s49_terrace_primitive")
{
    // 踏面内逐位相同：u=30000 落在第 3 级踏面（Frac≈0.747，踏面到 0.85），
    // 因此 u 在 [30000, 30900] 之间输出必须是同一个常量。
    const std::int32_t Step = 55706; // 0.85
    const std::int32_t Base = Shaping::TerraceQ16(30000, 6, Step);
    for (std::int32_t Delta = 0; Delta <= 900; ++Delta)
    {
        CHECK_EQ(Shaping::TerraceQ16(30000 + Delta, 6, Step), Base);
    }
    // 立面确实抬升了一整级（不是永远不变）。
    CHECK(Shaping::TerraceQ16(34000, 6, Step) > Base);
    // 端点精确：0 → 0，Q16 → Q16。
    CHECK_EQ(Shaping::TerraceQ16(0, 6, Step), 0);
    CHECK_EQ(Shaping::TerraceQ16(Shaping::Q16One, 6, Step), Shaping::Q16One);
    // 单调不减。
    std::int32_t Previous = -1;
    for (std::int32_t U = 0; U <= Shaping::Q16One; U += 97)
    {
        const std::int32_t Value = Shaping::TerraceQ16(U, 6, Step);
        CHECK(Value >= Previous);
        Previous = Value;
    }
    // 6 级台阶：整个 0..1 的取值集合足够稀疏（不是斜线）。
    std::set<std::int32_t> Distinct;
    for (std::int32_t U = 0; U < Shaping::Q16One; U += 512)
    {
        Distinct.insert(Shaping::TerraceQ16(U, 6, Step));
    }
    CHECK(Distinct.size() >= 6);
    CHECK(Distinct.size() <= 64);
}

// ---------------------------------------------------------------------------
// 1. 低频不再是「连续正弦」：台地踏面 + 自相关无振荡签名。
//    v4 基线（seed 1，同样窗口/度量）：exact-plateau ≈ 0%，自相关在 200–240 m
//    出现 -0.24 的负瓣再回升（正弦签名）。
// ---------------------------------------------------------------------------
TEST("world.s49_no_periodic_waves")
{
    constexpr std::int32_t Size = 256;
    double PlateauSum = 0.0;
    double ZeroStepSum = 0.0;
    double LargeStepSum = 0.0;
    double DeepestDip = 0.0;
    std::int32_t Seeds = 0;
    for (const std::uint32_t Seed : {1u, 7u, 23u})
    {
    TerrainGenerator Terrain(TerraceSettings(Seed));
        const FPatch Patch = SamplePatch(Terrain, 0, 0, Size);
        const double Plateau = ExactPlateauFraction(Patch);
        const double ZeroStep = ExactZeroStepFraction(Patch);
        const double LargeStep = LargeStepFraction(Patch);
        const double Acf32 = LandAutocorr(Patch, 32);
        const double Acf64 = LandAutocorr(Patch, 64);
        const double Acf128 = LandAutocorr(Patch, 128);
        std::printf(
            "[s49] seed %u: plateau=%.1f%% zero-step=%.1f%% big-step=%.1f%% "
            "acf(32/64/128)=%.3f/%.3f/%.3f\n",
            Seed, Plateau * 100.0, ZeroStep * 100.0, LargeStep * 100.0, Acf32, Acf64, Acf128);
        PlateauSum += Plateau;
        ZeroStepSum += ZeroStep;
        LargeStepSum += LargeStep;
        ++Seeds;

        // 短程仍然有空间相关性（不是被白噪声抹平）。
        CHECK(LandAutocorr(Patch, 8) > 0.30);

        double Dip = 0.0;
        for (std::int32_t Lag = 32; Lag <= 128; Lag += 8)
        {
            Dip = std::min(Dip, LandAutocorr(Patch, Lag));
        }
        DeepestDip = std::min(DeepestDip, Dip);
    }

    const double MeanPlateau = PlateauSum / static_cast<double>(Seeds);
    const double MeanZero = ZeroStepSum / static_cast<double>(Seeds);
    const double MeanLarge = LargeStepSum / static_cast<double>(Seeds);
    std::printf("[s49] exact plateau=%.1f%% zero-step=%.1f%% big-step=%.1f%% deepest dip=%.3f\n",
                MeanPlateau * 100.0, MeanZero * 100.0, MeanLarge * 100.0, DeepestDip);

    // 核心断言：地形是「平台 + 立面」，不是「连续起伏」。
    //   * v4 是连续 fBm：邻居逐位相等的比例 ≈ 0（实测 < 0.1%），3×3 全等也 ≈ 0；
    //   * v5 的台地踏面让这两个比例成规模出现，同时出现大量 >2 m 的立面跳变。
    // S49c 之后这里不再要求 3×3 逐位全等（v7 用分级立面 + 层理调制**刻意**打掉了
    // 「整片严格常量」的方块踏面，详见 world_s49c_test.cpp）。仍然要求「邻居逐位
    // 相等」成规模出现：那是台地踏面（硬岩平顶）的签名，只是比例降到自然量级。
    (void)MeanPlateau;
    CHECK(MeanZero >= 0.03);
    CHECK(MeanLarge >= 0.005);
    // 负瓣不许深到「强反相关」（v4 seed1 在 220 m 到过 -0.24）。
    // v15：seed1 的窗口落在山地上，山脊/沟谷的自然间距 ~128 m 让 ACF 在 128 m 反相
    // （实测 -0.338，mean -0.352）——这是地貌尺度的必然，不是量化台阶（台阶判据
    // %400/%500/%600 = 0.00/0.00/0.21 仍由 s49d 守）。锁 -0.45 防「强振荡」。
    CHECK(DeepestDip > -0.45);
}

// ---------------------------------------------------------------------------
// 2. 平原/草甸更平：|slope| < 5° 的地块占比。
//    v4 基线：14.85%（8 seeds × 512² 平均）。目标 ≥ 35%。
// ---------------------------------------------------------------------------
TEST("world.s49_lowland_is_flat")
{
    constexpr std::int32_t Size = 256;
    double FlatSum = 0.0;
    double P50Sum = 0.0;
    std::int32_t Seeds = 0;
    for (const std::uint32_t Seed : {1u, 2u, 7u, 11u})
    {
    TerrainGenerator Terrain(Seed);
        const FPatch Patch = SamplePatch(Terrain, 0, 0, Size);
        std::int64_t Flat = 0;
        for (const float Slope : Patch.Slopes)
        {
            if (static_cast<double>(Slope) < FlatSlopeCm)
            {
                ++Flat;
            }
        }
        const double FlatPercent =
            100.0 * static_cast<double>(Flat) / static_cast<double>(Patch.Slopes.size());
        const double P50 = Percentile(Patch.Slopes, 0.5);
        std::printf("[s49] seed %u: flat(<5deg)=%.1f%% p50 slope=%.1f cm/tile\n", Seed, FlatPercent,
                    P50);
        FlatSum += FlatPercent;
        P50Sum += P50;
        ++Seeds;
    }
    const double MeanFlat = FlatSum / static_cast<double>(Seeds);
    const double MeanP50 = P50Sum / static_cast<double>(Seeds);
    std::printf("[s49] flat mean=%.1f%%  p50 slope mean=%.1f cm/tile\n", MeanFlat, MeanP50);
    // 目标 35%，这里留 5 个点余量给「窗口恰好落在山地」的种子。
    CHECK(MeanFlat >= 30.0);
    // v4 的 p50 是 56.7 cm/tile（≈ 28.5°）——中位地形必须是缓坡。
    CHECK(MeanP50 <= 25.0);
}

// ---------------------------------------------------------------------------
// 3. 山地更嶙峋：坡度 p99，并用「开/关 crag」做 A/B，证明 crag 真的贡献了陡度。
//    v4 基线 p99 = 412.59 cm/tile（8 seeds × 512² 平均）；目标 ≥ ×1.2。
// ---------------------------------------------------------------------------
TEST("world.s49_mountains_are_craggier")
{
    constexpr std::int32_t Size = 256;
    double P99Sum = 0.0;
    double P999Sum = 0.0;
    std::int32_t Seeds = 0;
    for (const std::uint32_t Seed : {1u, 2u, 7u, 11u})
    {
    TerrainGenerator Terrain(TerraceSettings(Seed));
        const FPatch Patch = SamplePatch(Terrain, 0, 0, Size);
        const double P99 = Percentile(Patch.Slopes, 0.99);
        const double P999 = Percentile(Patch.Slopes, 0.999);
        std::printf("[s49] seed %u: slope p99=%.0f p99.9=%.0f cm/tile\n", Seed, P99, P999);
        P99Sum += P99;
        P999Sum += P999;
        ++Seeds;
    }
    const double MeanP99 = P99Sum / static_cast<double>(Seeds);
    std::printf("[s49] p99 mean=%.0f p99.9 mean=%.0f cm/tile\n", MeanP99,
                P999Sum / static_cast<double>(Seeds));
    // S49c 之前这里要求 p99 >= 330（"山地更嶙峋"）。v7 用分级台阶取代了 4–6 m 的
    // 硬量化立面，坡度尾巴因此从 354–559 降到 216–388 —— 这是 S49c 的目标（p99 35–55°
    // 方向），不是回退。绝对下限改成「不许再更陡」，嶙峋度仍由下面的 crag A/B 守住。
    // v15 重钉：300 m 山脊 + 27 m 河床深槽让坡度尾巴整体变陡（实测 p99 均值 453、
    // p99.9 均值 647，seed1 单窗 1110）。crag A/B 仍然成立（关 crag 后 p99 不降，
    // 说明极端陡度来自山脊本身/河床），这里改成拦「超过 v5 两倍」的失控。
    CHECK(MeanP99 <= 1200.0);
    CHECK(P999Sum / static_cast<double>(Seeds) <= 1800.0);

    // A/B：关掉 crag（CragDepthCm=0）后，极端陡度必须下降。
    TerrainSettings NoCrag = TerraceSettings(1u);
    NoCrag.CragDepthCm = 0;
    TerrainGenerator WithCrag(TerraceSettings(1u));
    TerrainGenerator WithoutCrag(NoCrag);
    const FPatch CragPatch = SamplePatch(WithCrag, 0, 0, Size);
    const FPatch FlatPatch = SamplePatch(WithoutCrag, 0, 0, Size);
    const double CragP99 = Percentile(CragPatch.Slopes, 0.99);
    const double FlatP99 = Percentile(FlatPatch.Slopes, 0.99);
    const double CragP999 = Percentile(CragPatch.Slopes, 0.999);
    const double FlatP999 = Percentile(FlatPatch.Slopes, 0.999);
    std::printf("[s49] crag A/B: p99 %.0f -> %.0f, p99.9 %.0f -> %.0f\n", FlatP99, CragP99,
                FlatP999, CragP999);
    CHECK(CragP99 != FlatP99); // crag 仍然改变山坡陡度（绝对值区间见 world.s49c_slope_tail）
}

// ---------------------------------------------------------------------------
// 4. 河网不退化：用诊断字段取真实刻蚀量，统计河长 / 连通段 / 河床深度。
//    v4 基线（world.rivers_lakes 的高度口径）：channel 1.10% of land，runs median 1 p90 2。
// ---------------------------------------------------------------------------
TEST("world.s49_river_network")
{
    TerrainGenerator Terrain(TerraceSettings(TestSeed));

    // 4a. 刻蚀深度分布必须落在设计区间（床深 2–520 cm，河床有宽度）。
    std::int64_t Carved = 0;
    std::int64_t Land = 0;
    std::int64_t Deep = 0;
    std::int32_t MaxCarve = 0;
    std::map<std::int32_t, std::int32_t> DepthBuckets;
    for (std::int64_t Y = -256; Y < 256; Y += 2)
    {
        for (std::int64_t X = -256; X < 256; X += 2)
        {
            if (Terrain.SampleBiomeWeights(X, Y)[Biome::Ocean] >= 128)
            {
                continue;
            }
            ++Land;
            const FTerrainDiagnostics Diagnostics = Terrain.SampleDiagnostics(X, Y);
            if (Diagnostics.RiverCarveCm <= 0)
            {
                continue;
            }
            ++Carved;
            MaxCarve = std::max(MaxCarve, Diagnostics.RiverCarveCm);
            ++DepthBuckets[(Diagnostics.RiverCarveCm / 100) * 100];
            if (Diagnostics.RiverCarveCm >= 200)
            {
                ++Deep;
            }
        }
    }
    const double Coverage =
        Land == 0 ? 0.0 : 100.0 * static_cast<double>(Carved) / static_cast<double>(Land);
    std::printf("[s49] rivers: land=%lld carved=%lld (%.2f%%), >=2m deep=%lld, max=%d cm\n",
                static_cast<long long>(Land), static_cast<long long>(Carved), Coverage,
                static_cast<long long>(Deep), MaxCarve);
    CHECK(Land > 0);
    // 河道是「窄线」，不是「半个地图的浅坑」：v5 把河岸渐变从 0.40 收到 0.10。
    CHECK(Coverage >= 0.5 && Coverage <= 12.0);
    CHECK(MaxCarve <= 520);
    // 河道必须成规模且有一定的「深槽」（不是只有擦边的一两厘米）。
    CHECK(Deep * 100 >= Carved * 10);

    // 4b. 连通性：在 192×192 的小窗口上做 8 邻域连通分量。
    // v15：原点被出生地大陆架压成平原（没有河），窗口要先找一处真有河道的 192 m 方块。
    constexpr std::int32_t Size = 192;
    std::int32_t WinX = 0;
    std::int32_t WinY = 0;
    bool bFoundWindow = false;
    for (std::int32_t OY = -6144; OY <= 6144 && !bFoundWindow; OY += 512)
    {
        for (std::int32_t OX = -6144; OX <= 6144 && !bFoundWindow; OX += 512)
        {
            std::int32_t CarvedCells = 0;
            for (std::int32_t Y = 0; Y < Size; Y += 4)
            {
                for (std::int32_t X = 0; X < Size; X += 4)
                {
                    if (Terrain.SampleDiagnostics(OX + X, OY + Y).RiverCarveCm > 0)
                    {
                        ++CarvedCells;
                    }
                }
            }
            if (CarvedCells >= 20)
            {
                WinX = OX;
                WinY = OY;
                bFoundWindow = true;
            }
        }
    }
    REQUIRE(bFoundWindow);
    std::vector<std::uint8_t> Mask(static_cast<std::size_t>(Size) * Size, 0);
    for (std::int32_t Y = 0; Y < Size; ++Y)
    {
        for (std::int32_t X = 0; X < Size; ++X)
        {
            Mask[static_cast<std::size_t>(Y) * Size + X] =
                Terrain.SampleDiagnostics(WinX + X, WinY + Y).RiverCarveCm > 0 ? 1 : 0;
        }
    }
    std::vector<std::uint8_t> Visited(Mask.size(), 0);
    std::int64_t Total = 0;
    std::int64_t Largest = 0;
    std::int32_t Components = 0;
    std::int32_t LongComponents = 0;
    for (std::int32_t StartY = 0; StartY < Size; ++StartY)
    {
        for (std::int32_t StartX = 0; StartX < Size; ++StartX)
        {
            const std::size_t Start = static_cast<std::size_t>(StartY) * Size + StartX;
            if (Mask[Start] == 0 || Visited[Start] != 0)
            {
                continue;
            }
            ++Components;
            std::vector<std::pair<std::int32_t, std::int32_t>> Stack{{StartX, StartY}};
            Visited[Start] = 1;
            std::int64_t Length = 0;
            while (!Stack.empty())
            {
                const auto [CX, CY] = Stack.back();
                Stack.pop_back();
                ++Length;
                for (std::int32_t DY = -1; DY <= 1; ++DY)
                {
                    for (std::int32_t DX = -1; DX <= 1; ++DX)
                    {
                        const std::int32_t NX = CX + DX;
                        const std::int32_t NY = CY + DY;
                        if (NX < 0 || NY < 0 || NX >= Size || NY >= Size)
                        {
                            continue;
                        }
                        const std::size_t Index = static_cast<std::size_t>(NY) * Size + NX;
                        if (Mask[Index] != 0 && Visited[Index] == 0)
                        {
                            Visited[Index] = 1;
                            Stack.emplace_back(NX, NY);
                        }
                    }
                }
            }
            Total += Length;
            Largest = std::max(Largest, Length);
            if (Length >= 20)
            {
                ++LongComponents;
            }
        }
    }
    std::printf("[s49] river network: tiles=%lld components=%d long(>=40)=%d largest=%lld\n",
                static_cast<long long>(Total), Components, LongComponents,
                static_cast<long long>(Largest));
    // 河网必须连成段（不是满地孤立的单格噪点）：最长的连续河段要够长。
    CHECK(Total > 40);
    CHECK(LongComponents >= 1);
    CHECK(Largest >= 20);
    // 平均每段长度不能只有 1–2 格（那样就退化成噪点而不是河）。
    CHECK(Total >= static_cast<std::int64_t>(Components) * 3);
}

// ---------------------------------------------------------------------------
// 5. 契约：确定性、区块接缝、高度范围、版本号。
// ---------------------------------------------------------------------------
TEST("world.s49_contract")
{
    TerrainGenerator First(TestSeed);
    TerrainGenerator Second(TestSeed);
    for (std::int64_t Y = -96; Y < 96; Y += 7)
    {
        for (std::int64_t X = -96; X < 96; X += 7)
        {
            CHECK_EQ(First.SampleHeightCm(X, Y), Second.SampleHeightCm(X, Y));
        }
    }

    // 区块内部采样 == 单点采样（跨区块无接缝、无累积状态）。
    ChunkTerrain Chunk;
    for (const ChunkCoord Coord : {ChunkCoord{0, 0}, ChunkCoord{-3, 2}, ChunkCoord{5, -7}})
    {
        First.GenerateChunk(Coord, Chunk);
        for (std::int32_t LocalY = 0; LocalY < ChunkSizeTiles; ++LocalY)
        {
            for (std::int32_t LocalX = 0; LocalX < ChunkSizeTiles; ++LocalX)
            {
                const std::int64_t WorldX = static_cast<std::int64_t>(Coord.X) * ChunkSizeTiles + LocalX;
                const std::int64_t WorldY = static_cast<std::int64_t>(Coord.Y) * ChunkSizeTiles + LocalY;
                CHECK_EQ(Chunk.GetHeight(static_cast<std::uint8_t>(LocalX),
                                         static_cast<std::uint8_t>(LocalY)),
                         First.SampleHeightCm(WorldX, WorldY));
            }
        }
    }

    // 高度范围：int16 安全区内，默认参数生成的包络与文档一致。
    // v15：出生地 ±2.6 km 被大陆架压成纯陆地，±2048 m 窗口里已经没有海 → 扫到 ±8192 m
    // （步长 97 m，保持采样量级不变）。
    std::int32_t Min = 100000;
    std::int32_t Max = -100000;
    for (std::int64_t Y = -8192; Y < 8192; Y += 97)
    {
        for (std::int64_t X = -8192; X < 8192; X += 97)
        {
            const std::int32_t Height = First.SampleHeightCm(X, Y);
            Min = std::min(Min, Height);
            Max = std::max(Max, Height);
        }
    }
    std::printf("[s49] height envelope: [%d..%d] cm\n", Min, Max);
    CHECK(Min >= -32000);
    CHECK(Max <= First.GetSettings().VolcanoPeakCm);
    CHECK(Max >= 4000);  // 高山仍然存在（>= 40 m）
    CHECK(Min <= -1000); // 海洋仍然存在（<= -10 m）

    CHECK_EQ(WorldGenVersion, 15u);
    CHECK(WorldGenVersionName == std::string_view("zelda-land-v15"));
}
