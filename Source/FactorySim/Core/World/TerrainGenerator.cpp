// world - 程序化地形生成实现（S26 生成数据现实化，引擎无关）。
//
// 噪声全部用 16.16 定点整数实现：没有 float、没有 std::random、没有 std::hash，
// 因此同一份代码在不同编译器/平台上得到逐位一致的结果（地形不落盘，跨平台必须一致）。
//
// 结构（从下到上）：
//   1. domain warp：两层 fBm 扭曲坐标（大尺度 96 m 改山体走向，细节 0.2 倍 ≈ 19 m 打碎圆包）；
//   2. 宏观高程 Macro = SeaLevel + BaseHeight + fBm(大陆, 扭曲后坐标)；
//   3. 5 个地形原型各自给出绝对高度（S2.1 的分层保留），v3 额外叠加：
//        a. ridged multifractal 山脉（5 层 + 逐层权重衰减 + 平方锐化）；
//        b. 近似水力侵蚀（3 次坡度限制/谷底沉积迭代残差）+ 坡度门控细沟；
//   4. 每格按群系权重混合原型（权重三次方 → 边界连续但特征鲜明）；
//   5. 全局特征：河谷（沿坡度推进谷底、河床/河岸宽度渐变）→ 洼地成湖 →
//      海岸连续 falloff + 滩地 → 山体悬崖带 4 m 陡坎 → 沙漠/火山 5/6 m 台地量化；
//   6. 群系评分用「含海拔降温的温度」+ 湿度 + 火山省 + 高度；
//   7. 最后按最终高度反算海洋权重（smoothstep 连续过渡），并给出 7 个气候带。
//
// LegendV2（TerrainAlgorithm::LegacyV2）逐位复现 S2.1 的世界数据，只用于 A/B 控制实验
// 与 v2→v3 迁移回归；运行时默认走 ModernV3。
#include "FactorySim/Core/World/TerrainGenerator.h"

#include "FactorySim/Core/World/TerrainShaping.h"
#include "FactorySim/Core/World/TerrainErosion.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <condition_variable>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace World::WorldGen
{
namespace
{

constexpr std::int32_t Q16One = 65536;

constexpr std::uint32_t SaltContinent = 0xA1B2C3D4u;
constexpr std::uint32_t SaltDetail = 0x5E6F7A8Bu;
constexpr std::uint32_t SaltTemperature = 0x13579BDFu;
constexpr std::uint32_t SaltMoisture = 0x2468ACE0u;
constexpr std::uint32_t SaltVolcanic = 0xC0FFEE11u;
constexpr std::uint32_t SaltSlow = 0x1BADC0DEu;
constexpr std::uint32_t SaltHill = 0x2BADC0DEu;
constexpr std::uint32_t SaltRidge = 0x3BADC0DEu;
constexpr std::uint32_t SaltDune = 0x4BADC0DEu;
constexpr std::uint32_t SaltPlateau = 0x5BADC0DEu;
constexpr std::uint32_t SaltRiver = 0x6BADC0DEu;
constexpr std::uint32_t SaltLake = 0x7BADC0DEu;
constexpr std::uint32_t SaltVolcanoSite = 0x8BADC0DEu;

// S26 v3 盐值（与 v2 的盐值互不相同，保证 v3 是独立的一套数据）。
constexpr std::uint32_t SaltWarpX = 0x9E3779B1u;
constexpr std::uint32_t SaltWarpY = 0x85EBCA77u;
constexpr std::uint32_t SaltMountain = 0xC2B2AE35u;
constexpr std::uint32_t SaltErosion = 0x27D4EB2Fu;
constexpr std::uint32_t SaltGully = 0x165667B1u;
// S49d v8: salt for the lowland fine grain (2.2 m).
constexpr std::uint32_t SaltGrain = 0x51ED270Bu;

// S49 v5 盐值（台地化低地 / 微起伏 / 山岩），与 v4 的所有盐值互不相同。
constexpr std::uint32_t SaltLowWarpX = 0x3C6EF372u;
constexpr std::uint32_t SaltLowWarpY = 0xA54FF53Au;
constexpr std::uint32_t SaltLowland = 0x510E527Fu;
constexpr std::uint32_t SaltMicro = 0x9B05688Cu;
constexpr std::uint32_t SaltSwell = 0x1F83D9ABu;
constexpr std::uint32_t SaltSwellLong = 0x5BE0CD19u;
constexpr std::uint32_t SaltCrag = 0xD6E8FEB8u;

// S49c v7 盐值（台地层理场）：与 v5 的所有盐值互不相同。
constexpr std::uint32_t SaltStrata = 0x2AF98F3Du;

/// 群系评分常量（Q16）。这些是「世界手感」参数，改它们会改变群系覆盖率。
constexpr std::int32_t PlainsScore = 26214;          // 0.40
constexpr std::int32_t ForestGain = 78643;           // 1.20
constexpr std::int32_t DesertGain = 91750;           // 1.40
constexpr std::int32_t VolcanoGain = 157286;         // 2.40
constexpr std::int32_t ForestHeatDamping = 39322;    // 0.60
constexpr std::int32_t VolcanicOnsetQ16 = 45875;     // 0.70
constexpr std::int32_t MountainStartCm = 400;        // 海平面以上 4 m 开始计入山体
constexpr std::int32_t MountainFullCm = 3600;        // 40 m 达到满权重
constexpr std::int32_t MountainFloorFactor = 22938;  // 0.35
constexpr std::int32_t MountainRangeFactor = 42598;  // 0.65

// ---- S2.1 原型/特征常量（LegacyV2 逐位沿用）------------------------------
constexpr std::int32_t PlateauOnsetQ16 = 36045;    // 台地掩膜 0.55 起
constexpr std::int32_t PlateauRampQ16 = 16384;     // 0.25 过渡带（平滑台地边缘）
constexpr std::int32_t PlateauLiftCm = 1600;       // 台地抬高 16 m
constexpr std::int32_t VolcanoConeAmpCm = 3200;    // 火山锥高 32 m
constexpr std::int32_t VolcanoCraterDepthCm = 1900; // 火山口盆地深 19 m
constexpr std::int32_t VolcanoSiteCellCm = 56000;  // 火山中心格 560 m
constexpr std::int32_t VolcanoRadiusMinCm = 16000; // 火山半径 160–250 m
constexpr std::int32_t VolcanoRadiusRangeCm = 9000;
constexpr std::int32_t TerraceEnterQ16 = 22938;    // 原型权重 0.35 起进入台地
constexpr std::int32_t TerraceFullQ16 = 36045;     // 0.55 完全量化（保证台地为台阶整倍数）
constexpr std::int32_t LakeUnitOnsetQ16 = 19661;   // 0.30
constexpr std::int32_t LakeUnitRampQ16 = 6554;     // 0.10

// ---- S26 v3 常量（ColdPlainsGainQ16 / AlpineRockGainQ16 已提升为 TerrainSettings
//      的 PlainsColdGainQ16 / AlpineRockGainQ16，默认值逐位相同）----------------------
constexpr std::int32_t AltitudeCoolFullCm = 6500;   // 65 m 达到最大降温
constexpr std::int32_t AltitudeCoolMaxQ16 = 45875;  // 最大降温 0.70
constexpr std::int32_t MountainErosionGateFloorQ16 = 0; // v5：侵蚀也只在造山省里（v4 是 0.20 底噪）
constexpr std::int32_t MountainMeanQ16 = 24576;    // ridged multifractal 均值 0.375（零均值化）
constexpr std::int32_t RiverValleySmooth = 1;       // 河岸剖面用 smoothstep

std::int32_t ClampToRange(std::int64_t Value, std::int32_t Low, std::int32_t High) noexcept
{
    if (Value < Low)
    {
        return Low;
    }
    if (Value > High)
    {
        return High;
    }
    return static_cast<std::int32_t>(Value);
}

std::int32_t Clamp01Q16(std::int64_t Value) noexcept
{
    return ClampToRange(Value, 0, Q16One);
}

/// Q16 × Q16 → Q16。
std::int32_t MulQ16(std::int32_t A, std::int32_t B) noexcept
{
    return static_cast<std::int32_t>((static_cast<std::int64_t>(A) * B) >> 16);
}

std::int32_t LerpQ16(std::int32_t A, std::int32_t B, std::int32_t T) noexcept
{
    return static_cast<std::int32_t>(A + ((static_cast<std::int64_t>(B) - A) * T >> 16));
}

/// 以 0.5 为中心拉伸对比度：0.5 + (Value - 0.5) * Gain。
std::int32_t ContrastQ16(std::int32_t Value, std::int32_t Gain) noexcept
{
    return Clamp01Q16(
        Q16One / 2 + ((static_cast<std::int64_t>(Value) - Q16One / 2) * Gain >> 16));
}

/// 3t²-2t³，输入/输出都是 Q16。
std::int32_t SmoothstepQ16(std::int32_t T) noexcept
{
    const std::int64_t T2 = (static_cast<std::int64_t>(T) * T) >> 16;
    return static_cast<std::int32_t>((T2 * (3 * static_cast<std::int64_t>(Q16One) - 2 * T)) >> 16);
}

/// 有符号 Q16 → 0..65536。
std::int32_t ToUnitQ16(std::int32_t SignedQ16) noexcept
{
    return static_cast<std::int32_t>((static_cast<std::int64_t>(SignedQ16) + Q16One) >> 1);
}

std::int32_t AbsQ16(std::int32_t Value) noexcept
{
    return Value < 0 ? -Value : Value;
}

/// 整数平方根（不引浮点；坡度用，最大约 10^9）。
std::int64_t ISqrt64(std::int64_t Value) noexcept
{
    if (Value <= 0)
    {
        return 0;
    }
    std::int64_t Result = 0;
    std::int64_t Bit = static_cast<std::int64_t>(1) << 46;
    while (Bit > Value)
    {
        Bit >>= 2;
    }
    while (Bit != 0)
    {
        if (Value >= Result + Bit)
        {
            Value -= Result + Bit;
            Result = (Result >> 1) + Bit;
        }
        else
        {
            Result >>= 1;
        }
        Bit >>= 2;
    }
    return Result;
}

/// 格点值 → 0..65535（Q16 小数）。
std::int32_t LatticeValue(
    std::int64_t LatticeX, std::int64_t LatticeY, std::uint32_t Seed, std::uint32_t Salt) noexcept
{
    const auto UX = static_cast<std::uint64_t>(LatticeX);
    const auto UY = static_cast<std::uint64_t>(LatticeY);
    const std::uint32_t FoldX = static_cast<std::uint32_t>(UX) ^ static_cast<std::uint32_t>(UX >> 32);
    const std::uint32_t FoldY = static_cast<std::uint32_t>(UY) ^ static_cast<std::uint32_t>(UY >> 32);

    std::uint32_t Hash = Hash32(Seed ^ Salt);
    Hash = Hash32(Hash ^ FoldX);
    Hash = Hash32(Hash ^ (FoldY + 0x9E3779B9u));
    return static_cast<std::int32_t>(Hash >> 16);
}

/// 二维 value noise，返回 [-65536, 65534]（Q16 有符号）。
std::int32_t ValueNoise2D(
    std::int64_t Xcm,
    std::int64_t Ycm,
    std::int32_t CellCm,
    std::uint32_t Seed,
    std::uint32_t Salt) noexcept
{
    const std::int64_t LatticeX = FloorDiv(Xcm, CellCm);
    const std::int64_t LatticeY = FloorDiv(Ycm, CellCm);
    const std::int64_t FracX = Xcm - LatticeX * CellCm;
    const std::int64_t FracY = Ycm - LatticeY * CellCm;

    const std::int32_t Tx = SmoothstepQ16(static_cast<std::int32_t>((FracX * Q16One) / CellCm));
    const std::int32_t Ty = SmoothstepQ16(static_cast<std::int32_t>((FracY * Q16One) / CellCm));

    const std::int32_t V00 = LatticeValue(LatticeX, LatticeY, Seed, Salt);
    const std::int32_t V10 = LatticeValue(LatticeX + 1, LatticeY, Seed, Salt);
    const std::int32_t V01 = LatticeValue(LatticeX, LatticeY + 1, Seed, Salt);
    const std::int32_t V11 = LatticeValue(LatticeX + 1, LatticeY + 1, Seed, Salt);

    const std::int32_t Top = LerpQ16(V00, V10, Tx);
    const std::int32_t Bottom = LerpQ16(V01, V11, Tx);
    const std::int32_t Value = LerpQ16(Top, Bottom, Ty);
    return Value * 2 - Q16One;
}

/// fBm：按 1/2 振幅叠加 Octaves 层，返回 [-65536, 65536]（Q16 有符号）。
std::int32_t Fbm2D(
    std::int64_t Xcm,
    std::int64_t Ycm,
    std::int32_t BaseCellCm,
    int Octaves,
    std::uint32_t Seed,
    std::uint32_t Salt) noexcept
{
    if (Octaves <= 0)
    {
        return 0;
    }

    std::int64_t Sum = 0;
    std::int64_t Amplitude = Q16One;
    std::int64_t AmplitudeSum = 0;
    std::int32_t CellCm = BaseCellCm;

    for (int Octave = 0; Octave < Octaves; ++Octave)
    {
        const std::int32_t Noise = ValueNoise2D(
            Xcm, Ycm, CellCm, Seed, Salt + static_cast<std::uint32_t>(Octave) * 0x9E3779B9u);
        Sum += static_cast<std::int64_t>(Noise) * Amplitude;
        AmplitudeSum += Amplitude;
        Amplitude >>= 1;
        CellCm = std::max<std::int32_t>(4, CellCm / 2);
    }

    return static_cast<std::int32_t>(Sum / AmplitudeSum);
}

/// 脊线噪声：1 - |noise|，返回 [0, 65536]，峰顶（原 noise 的 0 交叉）为 65536。
/// 沙丘、山脊、河谷网络都用它：峰线尖锐，谷底平缓。
std::int32_t RidgedFbm2D(
    std::int64_t Xcm,
    std::int64_t Ycm,
    std::int32_t BaseCellCm,
    int Octaves,
    std::uint32_t Seed,
    std::uint32_t Salt) noexcept
{
    if (Octaves <= 0)
    {
        return Q16One / 2;
    }

    std::int64_t Sum = 0;
    std::int64_t Amplitude = Q16One;
    std::int64_t AmplitudeSum = 0;
    std::int32_t CellCm = BaseCellCm;

    for (int Octave = 0; Octave < Octaves; ++Octave)
    {
        const std::int32_t Noise = ValueNoise2D(
            Xcm, Ycm, CellCm, Seed, Salt + static_cast<std::uint32_t>(Octave) * 0x9E3779B9u);
        const std::int32_t Ridge = Q16One - AbsQ16(Noise);
        Sum += static_cast<std::int64_t>(Ridge) * Amplitude;
        AmplitudeSum += Amplitude;
        Amplitude >>= 1;
        CellCm = std::max<std::int32_t>(4, CellCm / 2);
    }

    return static_cast<std::int32_t>(Sum / AmplitudeSum);
}

/// S26：ridged multifractal（Musgrave 风格）。
/// 每层 ridge = (1-|noise|)²，再用上一层信号做权重（weight = clamp(signal·2)）：
/// 高处的细节被放大成尖峰/山脊，低处细节被压平 —— 这正是「山脊 + 谷」的形状，
/// 而不是各向同性的圆包。返回 0..65536。
std::int32_t RidgedMultifractal2D(
    std::int64_t Xcm,
    std::int64_t Ycm,
    std::int32_t BaseCellCm,
    int Octaves,
    std::uint32_t Seed,
    std::uint32_t Salt,
    std::int32_t SharpQ16) noexcept
{
    if (Octaves <= 0)
    {
        return Q16One / 2;
    }

    std::int64_t Sum = 0;
    std::int64_t Amplitude = Q16One;
    std::int64_t AmplitudeSum = 0;
    std::int32_t CellCm = BaseCellCm;
    std::int32_t WeightQ16 = Q16One;

    for (int Octave = 0; Octave < Octaves; ++Octave)
    {
        const std::int32_t Noise = ValueNoise2D(
            Xcm, Ycm, CellCm, Seed, Salt + static_cast<std::uint32_t>(Octave) * 0x9E3779B9u);
        std::int32_t Ridge = Q16One - AbsQ16(Noise);
        // 平方锐化：ridge 越接近 1 越尖（SharpQ16 = 1 时为普通 ridged）。
        const std::int32_t Sharpened = MulQ16(Ridge, Ridge);
        Ridge = LerpQ16(Ridge, Sharpened, Clamp01Q16(SharpQ16));
        const std::int32_t Signal = MulQ16(Ridge, WeightQ16);
        Sum += static_cast<std::int64_t>(Signal) * Amplitude;
        AmplitudeSum += Amplitude;
        // 下一层权重：高处更细、低处几乎消失（clamp(Signal·2)）。
        WeightQ16 = Clamp01Q16(static_cast<std::int64_t>(Signal) * 2);
        Amplitude >>= 1;
        CellCm = std::max<std::int32_t>(4, CellCm / 2);
    }

    return static_cast<std::int32_t>(Sum / std::max<std::int64_t>(1, AmplitudeSum));
}

/// 快速二维向量长度近似：max + 3/8·min（误差 < 7%，无除法、无循环）。
/// 坡度/梯度门控只需要量级，避免每格两次 23 轮循环的整数开方。
std::int32_t FastMagnitude(std::int64_t X, std::int64_t Y) noexcept
{
    const std::int64_t AbsX = X < 0 ? -X : X;
    const std::int64_t AbsY = Y < 0 ? -Y : Y;
    const std::int64_t Max = AbsX > AbsY ? AbsX : AbsY;
    const std::int64_t Min = AbsX > AbsY ? AbsY : AbsX;
    return static_cast<std::int32_t>(Max + (Min * 3) / 8);
}

std::int32_t ScaleNoise(std::int32_t NoiseQ16, std::int32_t AmplitudeCm) noexcept
{
    return static_cast<std::int32_t>((static_cast<std::int64_t>(NoiseQ16) * AmplitudeCm) >> 16);
}

/// 距离最近的火山中心。中心只在「火山省」里生成：候选格点的火山噪声必须超过
/// VolcanicOnset（与群系权重同一噪声），这样火山锥/火山口一定落在火山群系内部。
/// 返回中心距离与强度；没有合格中心时距离是一个很大的值。
std::int64_t NearestVolcanoDistanceCm(
    std::int64_t Xcm,
    std::int64_t Ycm,
    const TerrainSettings& Settings,
    std::int32_t& OutStrengthQ16) noexcept
{
    const std::int64_t CellX = FloorDiv(Xcm, VolcanoSiteCellCm);
    const std::int64_t CellY = FloorDiv(Ycm, VolcanoSiteCellCm);

    std::int64_t BestSquared = std::numeric_limits<std::int64_t>::max();
    std::int32_t BestStrength = 0;

    for (std::int32_t OffsetY = -1; OffsetY <= 1; ++OffsetY)
    {
        for (std::int32_t OffsetX = -1; OffsetX <= 1; ++OffsetX)
        {
            const std::int64_t LatticeX = CellX + OffsetX;
            const std::int64_t LatticeY = CellY + OffsetY;
            const std::uint32_t FoldX = static_cast<std::uint32_t>(
                static_cast<std::uint64_t>(LatticeX) ^ (static_cast<std::uint64_t>(LatticeX) >> 32));
            const std::uint32_t FoldY = static_cast<std::uint32_t>(
                static_cast<std::uint64_t>(LatticeY) ^ (static_cast<std::uint64_t>(LatticeY) >> 32));

            std::uint32_t Hash = Hash32(Settings.Seed ^ SaltVolcanoSite);
            Hash = Hash32(Hash ^ FoldX);
            Hash = Hash32(Hash ^ (FoldY + 0x9E3779B9u));
            const std::uint32_t Hash2 = Hash32(Hash ^ 0x85EBCA6Bu);

            // 中心落在格子中间一半内（±25% 抖动），避免正好压格线。
            const std::int64_t JitterX = static_cast<std::int64_t>(Hash % 32768u) - 16384;
            const std::int64_t JitterY = static_cast<std::int64_t>(Hash2 % 32768u) - 16384;
            const std::int64_t SiteX = LatticeX * VolcanoSiteCellCm + VolcanoSiteCellCm / 2 + JitterX;
            const std::int64_t SiteY = LatticeY * VolcanoSiteCellCm + VolcanoSiteCellCm / 2 + JitterY;

            const std::int32_t SiteNoise = ToUnitQ16(ValueNoise2D(
                SiteX, SiteY, Settings.VolcanoCellCm, Settings.Seed, SaltVolcanic));
            if (SiteNoise < VolcanicOnsetQ16)
            {
                continue;
            }
            const std::int32_t SiteStrength = Clamp01Q16(
                (static_cast<std::int64_t>(SiteNoise) - VolcanicOnsetQ16) * Q16One /
                (Q16One - VolcanicOnsetQ16));

            const std::int64_t DeltaX = Xcm - SiteX;
            const std::int64_t DeltaY = Ycm - SiteY;
            const std::int64_t Squared = DeltaX * DeltaX + DeltaY * DeltaY;
            if (Squared < BestSquared)
            {
                BestSquared = Squared;
                BestStrength = SiteStrength;
            }
        }
    }

    OutStrengthQ16 = BestStrength;
    return BestSquared == std::numeric_limits<std::int64_t>::max()
               ? std::numeric_limits<std::int64_t>::max() / 4
               : ISqrt64(BestSquared);
}

/// 6 个内陆群系的原始评分（Q16，未归一化）。
/// v4 新增 Alpine（高山）与 Lake（湖泊）；Ocean 由海岸 falloff 单独处理。
struct LandScores
{
    std::int32_t Plains = PlainsScore;
    std::int32_t Forest = 0;
    std::int32_t Desert = 0;
    std::int32_t Volcano = 0;
    std::int32_t Alpine = 0;
    std::int32_t Lake = 0;

    std::int32_t Sum() const noexcept
    {
        return Plains + Forest + Desert + Volcano + Alpine + Lake;
    }
};

/// S2.1 评分（LegacyV2）。保持不变以便逐位复现。
LandScores ComputeLandScores(
    std::int32_t HeightCm,
    std::int32_t HeatQ16,
    std::int32_t MoistureQ16,
    std::int32_t VolcanicQ16,
    std::int32_t SeaLevelCm) noexcept
{
    const std::int32_t AltitudeQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(HeightCm - (SeaLevelCm + MountainStartCm)) * Q16One) /
        (MountainFullCm - MountainStartCm));

    const std::int32_t VolcanicRampQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(VolcanicQ16 - VolcanicOnsetQ16) * Q16One) /
        (Q16One - VolcanicOnsetQ16));
    const std::int32_t VolcanicSquaredQ16 = MulQ16(VolcanicRampQ16, VolcanicRampQ16);
    const std::int32_t MountainFactorQ16 = MountainFloorFactor + MulQ16(AltitudeQ16, MountainRangeFactor);

    LandScores Scores;
    Scores.Volcano = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(VolcanicSquaredQ16) * MountainFactorQ16 * VolcanoGain) >> 32);

    const std::int32_t HeatSquaredQ16 = MulQ16(HeatQ16, HeatQ16);
    const std::int32_t MoistureSquaredQ16 = MulQ16(MoistureQ16, MoistureQ16);

    Scores.Forest = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(MoistureSquaredQ16) *
         (Q16One - MulQ16(HeatQ16, ForestHeatDamping)) * ForestGain) >>
        32);
    Scores.Desert = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(HeatSquaredQ16) * (Q16One - MoistureQ16) * DesertGain) >> 32);
    return Scores;
}

/// S26→v4 评分：温度（含海拔降温）/湿度/火山省/高度 + 苔原、高山露岩、湖泊。
/// 平原/森林/高山的造型参数来自 Settings（默认值 = S26 硬编码常量，除 ForestGain 上调）。
/// LakeUnitQ16 是湖泊噪声场（0..Q16One，越低越可能是湖），与高度凹陷共用同一场。
LandScores ComputeLandScoresV3(
    const TerrainSettings& Settings,
    std::int32_t HeightCm,
    std::int32_t TemperatureQ16,
    std::int32_t MoistureQ16,
    std::int32_t VolcanicQ16,
    std::int32_t AltitudeQ16,
    std::int32_t MountainMaskQ16,
    std::int32_t LakeUnitQ16,
    std::int32_t SeaLevelCm,
    std::int32_t RockQ16) noexcept
{
    const std::int32_t VolcanicRampQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(VolcanicQ16 - VolcanicOnsetQ16) * Q16One) /
        (Q16One - VolcanicOnsetQ16));
    const std::int32_t VolcanicSquaredQ16 = MulQ16(VolcanicRampQ16, VolcanicRampQ16);
    const std::int32_t MountainFactorQ16 = MountainFloorFactor + MulQ16(AltitudeQ16, MountainRangeFactor);

    LandScores Scores;
    // 火山：火山省² × 海拔因子；另外高山（海拔降温强）露岩也算火山群系（岩石质）。
    // v5：岩石度用 RockQ16（= 山体增量归一化，见 AlpineRockFullCm），而不是大陆场海拔。
    const std::int32_t VolcanoBase = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(VolcanicSquaredQ16) * MountainFactorQ16 * VolcanoGain) >> 32);
    Scores.Volcano = VolcanoBase + MulQ16(RockQ16, Settings.AlpineRockGainQ16);

    const std::int32_t TemperatureSquaredQ16 = MulQ16(TemperatureQ16, TemperatureQ16);
    const std::int32_t MoistureSquaredQ16 = MulQ16(MoistureQ16, MoistureQ16);

    Scores.Forest = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(MoistureSquaredQ16) *
         (Q16One - MulQ16(TemperatureQ16, Settings.ForestHeatDampingQ16)) * Settings.ForestGainQ16) >>
        32);
    Scores.Desert = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(TemperatureSquaredQ16) * (Q16One - MoistureQ16) *
         Settings.DesertGainQ16) >>
        32);
    // 冷区偏向平原（苔原是平原群的冷端）：温度越低，平原分值越高。
    Scores.Plains = Settings.PlainsBaseScoreQ16 +
                    MulQ16(Q16One - TemperatureQ16, Settings.PlainsColdGainQ16);

    // v4 Alpine：直接用造山省掩膜（与高山气候带同源），经 Settings 阈值判定后平方放大。
    // 造山省掩膜 0..1，在中高海拔山脊上稳定超过阈值，能让 Alpine 成为可见的主导群系。
    const std::int32_t AlpineRampQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(MountainMaskQ16 - Settings.AlpineBiomeOnsetQ16) * Q16One) /
        std::max<std::int32_t>(1, Q16One - Settings.AlpineBiomeOnsetQ16));
    // 火山省里的高山仍归 Volcano（保留火山锥/台地契约）；Alpine 只占非火山的高山。
    const std::int32_t AlpineNonVolcanicQ16 = Q16One - VolcanicRampQ16;
    Scores.Alpine = MulQ16(
        MulQ16(MulQ16(AlpineRampQ16, AlpineRampQ16), Settings.AlpineGainQ16),
        AlpineNonVolcanicQ16);

    // v4 Lake：湖泊噪声场低于阈值后按 ramp 的平方增长，与高度凹陷共用噪声。
    const std::int32_t LakeRampQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(LakeUnitOnsetQ16 - LakeUnitQ16) * Q16One) / LakeUnitRampQ16);
    Scores.Lake = MulQ16(MulQ16(LakeRampQ16, LakeRampQ16), Settings.LakeGainQ16);

    (void)HeightCm;
    (void)SeaLevelCm;
    return Scores;
}

/// 评分 → 6 个内陆群系在「陆地内部」的单位权重（Q16，和 ≈ 65536）。
/// LegacyV2 的 Alpine/Lake 得分恒为 0，扩到 6 项不改变其结果（逐位兼容）。
void NormalizeLandWeights(const LandScores& Scores, std::int32_t (&OutUnit)[BiomeCount]) noexcept
{
    // 注意：群系索引中 Ocean=4 夹在中间，Alpine=5 / Lake=6 排在后面。
    static constexpr std::size_t InlandIndices[6] = {
        BiomeIndex(Biome::Plains), BiomeIndex(Biome::Forest), BiomeIndex(Biome::Desert),
        BiomeIndex(Biome::Volcano), BiomeIndex(Biome::Alpine), BiomeIndex(Biome::Lake)};
    const std::int32_t Source[6] = {Scores.Plains, Scores.Forest, Scores.Desert,
                                   Scores.Volcano, Scores.Alpine, Scores.Lake};
    const std::int32_t Sum = Scores.Sum();
    for (std::size_t K = 0; K < 6; ++K)
    {
        const std::size_t Index = InlandIndices[K];
        OutUnit[Index] = Sum > 0 ? static_cast<std::int32_t>(
                                        (static_cast<std::int64_t>(Source[K]) * Q16One) / Sum)
                                 : 0;
    }
    OutUnit[BiomeIndex(Biome::Ocean)] = 0;
}

/// Q16 权重 → 0..255，和恒为 255（舍入残差补给最大项）。
void QuantizeWeights(const std::int32_t (&WeightsQ16)[BiomeCount], BiomeWeights& OutWeights) noexcept
{
    std::int32_t Bytes[BiomeCount]{};
    std::int32_t Sum = 0;
    std::size_t Largest = 0;
    for (std::size_t Index = 0; Index < BiomeCount; ++Index)
    {
        Bytes[Index] = (WeightsQ16[Index] * 255 + Q16One / 2) / Q16One;
        Sum += Bytes[Index];
        if (WeightsQ16[Index] > WeightsQ16[Largest])
        {
            Largest = Index;
        }
    }

    const std::int32_t Residual = 255 - Sum;
    if (Residual != 0)
    {
        Bytes[Largest] = ClampToRange(static_cast<std::int64_t>(Bytes[Largest]) + Residual, 0, 255);
        if (Residual > 0)
        {
            // 最大项被 255 卡住时，把残差摊到还有空间的最小项，保证和恒为 255。
            // 注意必须在 Largest 已经加上残差之后重新求和（LegacyV2 原来只累加前 5 项）。
            std::int32_t BytesSum = 0;
            for (std::size_t Index = 0; Index < BiomeCount; ++Index)
            {
                BytesSum += Bytes[Index];
            }
            std::int32_t Left = 255 - BytesSum;
            for (std::size_t Index = 0; Index < BiomeCount && Left != 0; ++Index)
            {
                const std::int32_t Room = 255 - Bytes[Index];
                if (Room <= 0)
                {
                    continue;
                }
                const std::int32_t Take = std::min(Room, Left);
                Bytes[Index] += Take;
                Left -= Take;
            }
        }
    }

    for (std::size_t Index = 0; Index < BiomeCount; ++Index)
    {
        OutWeights.Value[Index] = static_cast<std::uint8_t>(Bytes[Index]);
    }
}

/// 海拔降温系数：0（海平面）→ AltitudeCoolMax（65 m 以上封顶）。
std::int32_t AltitudeCoolQ16(std::int32_t HeightCm, std::int32_t SeaLevelCm) noexcept
{
    const std::int32_t Above = HeightCm - SeaLevelCm;
    if (Above <= 0)
    {
        return 0;
    }
    return MulQ16(Clamp01Q16(static_cast<std::int64_t>(Above) * Q16One / AltitudeCoolFullCm),
                  AltitudeCoolMaxQ16);
}

/// 气候带判定（S26）。优先级：海洋 → 高山 → 苔原 → 寒温带 → 干旱/热带 → 温带。
FClimate BuildClimate(
    const TerrainSettings& Settings,
    std::int32_t HeatQ16,
    std::int32_t MoistureQ16,
    std::int32_t HeightCm,
    std::int32_t OceanQ16,
    std::int32_t MountainMaskQ16,
    std::int32_t SeaLevelCm) noexcept
{
    FClimate Climate;
    const std::int32_t Altitude = Clamp01Q16(
        static_cast<std::int64_t>(HeightCm - (SeaLevelCm + MountainStartCm)) * Q16One /
        (AltitudeCoolFullCm - MountainStartCm));
    const std::int32_t Cool = AltitudeCoolQ16(HeightCm, SeaLevelCm);
    Climate.TemperatureQ16 = Clamp01Q16(static_cast<std::int64_t>(HeatQ16) - Cool);
    Climate.MoistureQ16 = Clamp01Q16(MoistureQ16);
    Climate.AridityQ16 = MulQ16(Climate.TemperatureQ16, Q16One - Climate.MoistureQ16);

    if (OceanQ16 > Q16One / 2)
    {
        Climate.Zone = ClimateZone::Ocean;
    }
    else if (Altitude > Settings.AlpineOnsetQ16 && MountainMaskQ16 > Settings.AlpineMountainMaskQ16)
    {
        Climate.Zone = ClimateZone::Alpine;
    }
    else if (Climate.TemperatureQ16 < 19661) // 0.30
    {
        Climate.Zone = ClimateZone::Tundra;
    }
    else if (Climate.TemperatureQ16 < 29491) // 0.45
    {
        Climate.Zone = ClimateZone::Boreal;
    }
    else if (Climate.MoistureQ16 < 19661 && Climate.TemperatureQ16 > 36045) // 干 + 热
    {
        Climate.Zone = ClimateZone::Arid;
    }
    else if (Climate.TemperatureQ16 > 45875 && Climate.MoistureQ16 > 36045) // 湿热
    {
        Climate.Zone = ClimateZone::Tropical;
    }
    else
    {
        Climate.Zone = ClimateZone::Temperate;
    }
    return Climate;
}

/// 9 点中尺度 relief 窗口（厘米）。3×3、每格 1 地块。
struct FReliefWindow
{
    std::int32_t Cm[9]{}; // row-major, j*3+i
};

/// 3 次「坡度限制 + 谷底沉积」迭代（简化热侵蚀/水力侵蚀）。
/// 每一步：对每个格子，把「比邻居高出的、超过坡度上限的部分」削掉（侵蚀），
/// 同时在低于四邻平均值的格子里按沉积上限堆回（冲积扇/谷底沉积）。
/// 窗口边界外取边界值（保证逐点可算、跨区块无缝）。
/// 返回值 = 迭代后中心 - 原始中心（cm）：山脊为负（侵蚀），谷底为正（沉积）。
std::int32_t RelaxRelief(FReliefWindow& Window, const TerrainSettings& Settings) noexcept
{
    const std::int32_t BaseCenter = Window.Cm[4];
    const std::int32_t SlopeLimit = std::max<std::int32_t>(1, Settings.ErosionSlopeLimitCm);
    const std::int32_t DepositLimit =
        SlopeLimit + std::max<std::int32_t>(0, Settings.ErosionDepositCm);
    const int Iterations = std::clamp<int>(static_cast<int>(Settings.ErosionIterations), 0, 4);

    std::int32_t Cells[9];
    for (int Index = 0; Index < 9; ++Index)
    {
        Cells[Index] = Window.Cm[Index];
    }

    for (int Iteration = 0; Iteration < Iterations; ++Iteration)
    {
        std::int32_t Next[9];
        for (int J = 0; J < 3; ++J)
        {
            for (int I = 0; I < 3; ++I)
            {
                const int Index = J * 3 + I;
                const int XMinus = I > 0 ? I - 1 : I;
                const int XPlus = I < 2 ? I + 1 : I;
                const int YMinus = J > 0 ? J - 1 : J;
                const int YPlus = J < 2 ? J + 1 : J;
                const int Neighbors[4] = {J * 3 + XMinus, J * 3 + XPlus, YMinus * 3 + I, YPlus * 3 + I};

                std::int32_t Flow = 0;    // 超过坡度上限、要搬走的量
                std::int32_t Steepest = 0; // 四邻最大高差（局部坡度）
                for (const int Neighbor : Neighbors)
                {
                    const std::int32_t Delta = Cells[Index] - Cells[Neighbor];
                    const std::int32_t AbsDelta = Delta < 0 ? -Delta : Delta;
                    if (AbsDelta > Steepest)
                    {
                        Steepest = AbsDelta;
                    }
                    if (Delta > SlopeLimit)
                    {
                        Flow += Delta - SlopeLimit;
                    }
                }

                // 谷底/冲积扇沉积：越平缓的格子堆得越多（陡坡上的搬运物质落到缓坡）。
                const std::int32_t FlatQ16 = Clamp01Q16(
                    static_cast<std::int64_t>(SlopeLimit * 4 - Steepest) * Q16One /
                    std::max<std::int32_t>(1, SlopeLimit * 4));
                const std::int32_t Deposit = MulQ16(DepositLimit, FlatQ16);
                Next[Index] = Cells[Index] - Flow / 8 + Deposit;
            }
        }
        for (int Index = 0; Index < 9; ++Index)
        {
            Cells[Index] = Next[Index];
        }
    }

    return Cells[4] - BaseCenter;
}

TerrainSettings SanitizeSettings(TerrainSettings In) noexcept
{
    In.SeaLevelCm = std::clamp<std::int32_t>(In.SeaLevelCm, -30000, 30000);
    In.BaseHeightCm = std::clamp<std::int32_t>(In.BaseHeightCm, -30000, 30000);
    In.ContinentCellCm = std::clamp<std::int32_t>(In.ContinentCellCm, 16, 1000000);
    In.DetailCellCm = std::clamp<std::int32_t>(In.DetailCellCm, 4, 1000000);
    In.ClimateCellCm = std::clamp<std::int32_t>(In.ClimateCellCm, 16, 1000000);
    In.VolcanoCellCm = std::clamp<std::int32_t>(In.VolcanoCellCm, 16, 1000000);
    In.OceanFadeCm = std::clamp<std::int32_t>(In.OceanFadeCm, 1, 100000);
    In.ContinentAmplitudeCm = std::clamp<std::int32_t>(In.ContinentAmplitudeCm, 0, 20000);
    In.DetailAmplitudeCm = std::clamp<std::int32_t>(In.DetailAmplitudeCm, 0, 20000);
    In.ClimateContrastQ16 = std::clamp<std::int32_t>(In.ClimateContrastQ16, Q16One, 8 * Q16One);
    In.ContinentOctaves = std::clamp<std::uint8_t>(In.ContinentOctaves, 1, 6);
    In.DetailOctaves = std::clamp<std::uint8_t>(In.DetailOctaves, 1, 6);
    In.ClimateOctaves = std::clamp<std::uint8_t>(In.ClimateOctaves, 1, 6);

    In.HillCellCm = std::clamp<std::int32_t>(In.HillCellCm, 16, 1000000);
    In.RidgeCellCm = std::clamp<std::int32_t>(In.RidgeCellCm, 16, 1000000);
    In.DuneCellCm = std::clamp<std::int32_t>(In.DuneCellCm, 16, 1000000);
    In.SlowCellCm = std::clamp<std::int32_t>(In.SlowCellCm, 16, 1000000);
    In.PlateauCellCm = std::clamp<std::int32_t>(In.PlateauCellCm, 16, 1000000);
    In.RiverCellCm = std::clamp<std::int32_t>(In.RiverCellCm, 16, 1000000);
    In.RiverDepthCm = std::clamp<std::int32_t>(In.RiverDepthCm, 0, 4000);
    In.RiverHalfWidthQ16 = std::clamp<std::int32_t>(In.RiverHalfWidthQ16, 256, Q16One);
    In.LakeCellCm = std::clamp<std::int32_t>(In.LakeCellCm, 16, 1000000);
    In.LakeDepthCm = std::clamp<std::int32_t>(In.LakeDepthCm, 0, 4000);
    In.DesertTerraceStepCm = std::clamp<std::int32_t>(In.DesertTerraceStepCm, 100, 2000);
    In.VolcanoTerraceStepCm = std::clamp<std::int32_t>(In.VolcanoTerraceStepCm, 100, 2000);
    In.VolcanoPeakCm = std::clamp<std::int32_t>(In.VolcanoPeakCm, 1000, 30000);

    // S26 v3
    In.WarpCellCm = std::clamp<std::int32_t>(In.WarpCellCm, 1000, 1000000);
    In.WarpAmplitudeCm = std::clamp<std::int32_t>(In.WarpAmplitudeCm, 0, 40000);
    In.WarpDetailQ16 = std::clamp<std::int32_t>(In.WarpDetailQ16, 0, Q16One);
    In.WarpOctaves = std::clamp<std::uint8_t>(In.WarpOctaves, 1, 5);
    In.MountainCellCm = std::clamp<std::int32_t>(In.MountainCellCm, 16, 1000000);
    In.MountainOctaves = std::clamp<std::uint8_t>(In.MountainOctaves, 1, 6);
    In.MountainAmplitudeCm = std::clamp<std::int32_t>(In.MountainAmplitudeCm, 0, 20000);
    In.MountainOnsetQ16 = std::clamp<std::int32_t>(In.MountainOnsetQ16, 0, Q16One - 1);
    In.MountainRampQ16 = std::clamp<std::int32_t>(In.MountainRampQ16, 1, Q16One);
    In.MountainSharpQ16 = std::clamp<std::int32_t>(In.MountainSharpQ16, 0, Q16One);
    In.MountainFloorQ16 = std::clamp<std::int32_t>(In.MountainFloorQ16, 0, Q16One);
    In.ErosionCellCm = std::clamp<std::int32_t>(In.ErosionCellCm, 16, 1000000);
    In.ErosionIterations = std::clamp<std::uint8_t>(In.ErosionIterations, 0, 4);
    In.ErosionSlopeLimitCm = std::clamp<std::int32_t>(In.ErosionSlopeLimitCm, 1, 5000);
    In.ErosionDepositCm = std::clamp<std::int32_t>(In.ErosionDepositCm, 0, 2000);
    In.ErosionStrengthQ16 = std::clamp<std::int32_t>(In.ErosionStrengthQ16, 0, 4 * Q16One);
    In.GullyCellCm = std::clamp<std::int32_t>(In.GullyCellCm, 16, 100000);
    In.GullyDepthCm = std::clamp<std::int32_t>(In.GullyDepthCm, 0, 2000);
    In.GullySlopeOnsetQ16 = std::clamp<std::int32_t>(In.GullySlopeOnsetQ16, 0, Q16One);
    In.RiverBedHalfWidthQ16 = std::clamp<std::int32_t>(In.RiverBedHalfWidthQ16, 256, Q16One);
    In.RiverBankWidthQ16 = std::clamp<std::int32_t>(In.RiverBankWidthQ16, 256, Q16One);
    In.RiverValleyDepthCm = std::clamp<std::int32_t>(In.RiverValleyDepthCm, 0, 4000);
    In.RiverWidenQ16 = std::clamp<std::int32_t>(In.RiverWidenQ16, 0, Q16One);
    In.RiverPushCm = std::clamp<std::int32_t>(In.RiverPushCm, 0, 3000);
    In.CoastFadeCm = std::clamp<std::int32_t>(In.CoastFadeCm, 10, 100000);
    In.BeachRangeCm = std::clamp<std::int32_t>(In.BeachRangeCm, 1, 20000);
    In.BeachFlattenQ16 = std::clamp<std::int32_t>(In.BeachFlattenQ16, 0, Q16One);
    In.CliffStepCm = std::clamp<std::int32_t>(In.CliffStepCm, 100, 2000);
    In.SlopeNormalizeCmPerTile = std::clamp<std::int32_t>(In.SlopeNormalizeCmPerTile, 1, 5000);
    In.CliffSlopeOnsetCmPerTile = std::clamp<std::int32_t>(In.CliffSlopeOnsetCmPerTile, 0, 5000);
    In.CliffSlopeRampCmPerTile = std::clamp<std::int32_t>(In.CliffSlopeRampCmPerTile, 1, 5000);
    In.CliffStrengthQ16 = std::clamp<std::int32_t>(In.CliffStrengthQ16, 0, Q16One);

    // 群系造型参数：分值 0..8×Q16（允许放大到 8 倍权重），阻尼/阈值 0..Q16。
    In.PlainsBaseScoreQ16 = std::clamp<std::int32_t>(In.PlainsBaseScoreQ16, 0, 8 * Q16One);
    In.PlainsColdGainQ16 = std::clamp<std::int32_t>(In.PlainsColdGainQ16, 0, 4 * Q16One);
    In.ForestGainQ16 = std::clamp<std::int32_t>(In.ForestGainQ16, 0, 8 * Q16One);
    In.ForestHeatDampingQ16 = std::clamp<std::int32_t>(In.ForestHeatDampingQ16, 0, Q16One);
    In.DesertGainQ16 = std::clamp<std::int32_t>(In.DesertGainQ16, 0, 8 * Q16One);
    In.AlpineRockGainQ16 = std::clamp<std::int32_t>(In.AlpineRockGainQ16, 0, 8 * Q16One);
    In.AlpineOnsetQ16 = std::clamp<std::int32_t>(In.AlpineOnsetQ16, 0, Q16One);
    In.AlpineMountainMaskQ16 = std::clamp<std::int32_t>(In.AlpineMountainMaskQ16, 0, Q16One);
    In.AlpineRockFullCm = std::clamp<std::int32_t>(In.AlpineRockFullCm, 100, 60000);
    In.ClimateMountainScaleQ16 = std::clamp<std::int32_t>(In.ClimateMountainScaleQ16, 0, Q16One);
    // v4 新群系参数：峰值增益 0..8×Q16，阈值 0..Q16。
    In.AlpineGainQ16 = std::clamp<std::int32_t>(In.AlpineGainQ16, 0, 8 * Q16One);
    In.AlpineBiomeOnsetQ16 = std::clamp<std::int32_t>(In.AlpineBiomeOnsetQ16, 0, Q16One - 1);
    In.LakeGainQ16 = std::clamp<std::int32_t>(In.LakeGainQ16, 0, 8 * Q16One);

    // S49 v5：台地化低地 / 微起伏 / 山岩。
    In.LowWarpCellCm = std::clamp<std::int32_t>(In.LowWarpCellCm, 1000, 1000000);
    In.LowWarpAmplitudeCm = std::clamp<std::int32_t>(In.LowWarpAmplitudeCm, 0, 60000);
    In.LowlandCellCm = std::clamp<std::int32_t>(In.LowlandCellCm, 1000, 1000000);
    In.LowlandBaseCm = std::clamp<std::int32_t>(In.LowlandBaseCm, -20000, 20000);
    In.LowlandAmplitudeCm = std::clamp<std::int32_t>(In.LowlandAmplitudeCm, 0, 20000);
    // 台阶数上限 32（TerraceQ16 的实现上限）；1 级等价于「不台地化」，用于对照实验。
    In.LowlandSteps = std::clamp<std::uint8_t>(In.LowlandSteps, 1, 32);
    In.InlandRampCm = std::clamp<std::int32_t>(In.InlandRampCm, 100, 40000);
    // 踏面比例必须留出立面（= Q16One 时立面宽度为 0，会出现硬跳变，因此封顶 0.95）。
    In.LowlandTreadQ16 = std::clamp<std::int32_t>(In.LowlandTreadQ16, 0, 62259);
    In.MicroCellCm = std::clamp<std::int32_t>(In.MicroCellCm, 16, 100000);
    In.MicroAmplitudeCm = std::clamp<std::int32_t>(In.MicroAmplitudeCm, 0, 2000);
    In.SwellCellCm = std::clamp<std::int32_t>(In.SwellCellCm, 100, 1000000);
    In.SwellAmplitudeCm = std::clamp<std::int32_t>(In.SwellAmplitudeCm, 0, 5000);
    In.SwellLongCellCm = std::clamp<std::int32_t>(In.SwellLongCellCm, 100, 1000000);
    In.SwellLongAmplitudeCm = std::clamp<std::int32_t>(In.SwellLongAmplitudeCm, 0, 5000);
    In.RollCellCm = std::clamp<std::int32_t>(In.RollCellCm, 100, 1000000);
    In.RollAmplitudeCm = std::clamp<std::int32_t>(In.RollAmplitudeCm, 0, 5000);
    In.HillsAmplitudeCm = std::clamp<std::int32_t>(In.HillsAmplitudeCm, 0, 5000);
    In.CragCellCm = std::clamp<std::int32_t>(In.CragCellCm, 16, 100000);
    In.CragDepthCm = std::clamp<std::int32_t>(In.CragDepthCm, 0, 5000);
    In.CragSharpQ16 = std::clamp<std::int32_t>(In.CragSharpQ16, 0, Q16One);

    return In;
}

} // namespace

std::int16_t ChunkTerrain::GetHeight(std::uint8_t LocalX, std::uint8_t LocalY) const noexcept
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return 0;
    }
    return HeightsCm[LocalTileIndex(LocalX, LocalY)];
}

BiomeWeights ChunkTerrain::GetWeights(std::uint8_t LocalX, std::uint8_t LocalY) const noexcept
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return BiomeWeights{};
    }
    return Weights[LocalTileIndex(LocalX, LocalY)];
}

Biome ChunkTerrain::GetDominantBiome(std::uint8_t LocalX, std::uint8_t LocalY) const noexcept
{
    return GetWeights(LocalX, LocalY).Dominant();
}

TerrainArchetype ChunkTerrain::GetArchetype(std::uint8_t LocalX, std::uint8_t LocalY) const noexcept
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return TerrainArchetype::Plains;
    }
    const std::uint8_t Id = ArchetypeIds[LocalTileIndex(LocalX, LocalY)];
    return Id < ArchetypeCount ? static_cast<TerrainArchetype>(Id) : TerrainArchetype::Plains;
}

ClimateZone ChunkTerrain::GetClimateZone(std::uint8_t LocalX, std::uint8_t LocalY) const noexcept
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return ClimateZone::Ocean;
    }
    const std::uint8_t Id = ClimateIds[LocalTileIndex(LocalX, LocalY)];
    return Id < ClimateZoneCount ? static_cast<ClimateZone>(Id) : ClimateZone::Ocean;
}

TerrainGenerator::TerrainGenerator(std::uint32_t Seed) noexcept
    : Settings(SanitizeSettings(TerrainSettings{.Seed = Seed}))
{
}

TerrainGenerator::TerrainGenerator(const TerrainSettings& InSettings) noexcept
    : Settings(SanitizeSettings(InSettings))
{
}

void TerrainGenerator::GenerateChunk(ChunkCoord Coord, ChunkTerrain& Out) const
{
    Out.Coord = Coord;

    const std::int64_t BaseX = static_cast<std::int64_t>(Coord.X) * ChunkSizeTiles;
    const std::int64_t BaseY = static_cast<std::int64_t>(Coord.Y) * ChunkSizeTiles;

    // C1：整个 chunk 都没有编辑时（最常见）不做任何额外查询。
    const bool bHasEdits = !Edits.IsEmpty();

    for (std::int32_t LocalY = 0; LocalY < ChunkSizeTiles; ++LocalY)
    {
        for (std::int32_t LocalX = 0; LocalX < ChunkSizeTiles; ++LocalX)
        {
            const std::uint16_t Index = LocalTileIndex(LocalX, LocalY);
            TerrainArchetype Archetype = TerrainArchetype::Plains;
            FClimate Climate;
            EvaluateTile(
                BaseX + LocalX,
                BaseY + LocalY,
                Out.HeightsCm[Index],
                Out.Weights[Index],
                &Archetype,
                &Climate);
            if (bHasEdits)
            {
                // 覆盖层只改高度；群系权重/气候/原型仍然是生成值（见头文件说明）。
                TrySampleEditHeight(BaseX + LocalX, BaseY + LocalY, Out.HeightsCm[Index]);
            }
            Out.ArchetypeIds[Index] = static_cast<std::uint8_t>(Archetype);
            Out.ClimateIds[Index] = static_cast<std::uint8_t>(Climate.Zone);
        }
    }
}

ChunkTerrain TerrainGenerator::GenerateChunk(ChunkCoord Coord) const
{
    ChunkTerrain Result;
    GenerateChunk(Coord, Result);
    return Result;
}

std::int16_t TerrainGenerator::SampleHeightCm(std::int64_t WorldTileX, std::int64_t WorldTileY) const
{
    // C1：先查编辑覆盖（命中就直接返回，连宏块缓存都不碰）。没有编辑时只多一次
    // `LiveTiles == 0` 的整数比较 —— 无编辑世界与 v8 逐位一致（见 world_c1_test）。
    std::int16_t Height = 0;
    if (!TrySampleEditHeight(WorldTileX, WorldTileY, Height))
    {
        BiomeWeights Ignored{};
        EvaluateTile(WorldTileX, WorldTileY, Height, Ignored);
    }
    return Height;
}

bool TerrainGenerator::TrySampleEditHeight(std::int64_t WorldTileX, std::int64_t WorldTileY,
                                           std::int16_t& OutHeightCm) const noexcept
{
    // 无编辑 → O(1) 返回（常见情况）。
    if (Edits.IsEmpty())
    {
        return false;
    }
    // 编辑层的坐标是 int32（与存档/建造系统一致）；超出 int32 的地块一定没有编辑。
    constexpr std::int64_t MinTile = -2147483648ll;
    constexpr std::int64_t MaxTile = 2147483647ll;
    if (WorldTileX < MinTile || WorldTileX > MaxTile || WorldTileY < MinTile ||
        WorldTileY > MaxTile)
    {
        return false;
    }
    return Edits.TryGetEdit(
        static_cast<std::int32_t>(WorldTileX), static_cast<std::int32_t>(WorldTileY), OutHeightCm);
}

BiomeWeights TerrainGenerator::SampleBiomeWeights(std::int64_t WorldTileX, std::int64_t WorldTileY) const
{
    std::int16_t Ignored = 0;
    BiomeWeights Weights{};
    EvaluateTile(WorldTileX, WorldTileY, Ignored, Weights);
    return Weights;
}

FClimate TerrainGenerator::SampleClimate(std::int64_t WorldTileX, std::int64_t WorldTileY) const
{
    std::int16_t IgnoredHeight = 0;
    BiomeWeights IgnoredWeights{};
    FClimate Climate;
    EvaluateTile(WorldTileX, WorldTileY, IgnoredHeight, IgnoredWeights, nullptr, &Climate);
    return Climate;
}

FTerrainSample TerrainGenerator::SampleTile(std::int64_t WorldTileX, std::int64_t WorldTileY) const
{
    FTerrainSample Sample;
    EvaluateTile(
        WorldTileX, WorldTileY, Sample.HeightCm, Sample.Weights, &Sample.ArchetypeId, &Sample.Climate);
    // C1：中心格也要吃覆盖，否则「压平后的格子」和它的邻居坡度会对不上。
    TrySampleEditHeight(WorldTileX, WorldTileY, Sample.HeightCm);

    const std::int32_t HeightRight =
        static_cast<std::int32_t>(SampleHeightCm(WorldTileX + 1, WorldTileY));
    const std::int32_t HeightUp =
        static_cast<std::int32_t>(SampleHeightCm(WorldTileX, WorldTileY + 1));
    const std::int64_t DeltaX = static_cast<std::int64_t>(HeightRight) - Sample.HeightCm;
    const std::int64_t DeltaY = static_cast<std::int64_t>(HeightUp) - Sample.HeightCm;
    Sample.SlopeCmPerTile =
        static_cast<std::int32_t>(ISqrt64(DeltaX * DeltaX + DeltaY * DeltaY));
    return Sample;
}

TerrainArchetype TerrainGenerator::SampleArchetype(
    std::int64_t WorldTileX, std::int64_t WorldTileY) const
{
    std::int16_t IgnoredHeight = 0;
    BiomeWeights IgnoredWeights{};
    TerrainArchetype Archetype = TerrainArchetype::Plains;
    EvaluateTile(WorldTileX, WorldTileY, IgnoredHeight, IgnoredWeights, &Archetype);
    return Archetype;
}

void TerrainGenerator::EvaluateTile(
    std::int64_t WorldTileX,
    std::int64_t WorldTileY,
    std::int16_t& OutHeightCm,
    BiomeWeights& OutWeights,
    TerrainArchetype* OutArchetype,
    FClimate* OutClimate) const
{
    if (Settings.Algorithm == TerrainAlgorithm::LegacyV2)
    {
        EvaluateTileLegacyV2(WorldTileX, WorldTileY, OutHeightCm, OutWeights, OutArchetype, OutClimate);
        return;
    }
    if (Settings.Algorithm == TerrainAlgorithm::ErodedV6)
    {
        EvaluateTileErodedV6(WorldTileX, WorldTileY, OutHeightCm, OutWeights, OutArchetype, OutClimate);
        return;
    }
    EvaluateTileModern(WorldTileX, WorldTileY, OutHeightCm, OutWeights, OutArchetype, OutClimate);
}

void TerrainGenerator::EvaluateTile(
    std::int64_t WorldTileX,
    std::int64_t WorldTileY,
    std::int16_t& OutHeightCm,
    TerrainArchetype* OutArchetype) const
{
    BiomeWeights IgnoredWeights{};
    EvaluateTile(WorldTileX, WorldTileY, OutHeightCm, IgnoredWeights, OutArchetype, nullptr);
}

// S49b v6 (stream power erosion) implementation block.
//
// This file is #included by TerrainGenerator.cpp right before the v6 section:
// it expects the surrounding anonymous namespace helpers (Fbm2D, Clamp01Q16,
// SmoothstepQ16, ToUnitQ16, RidgedMultifractal2D, ScaleNoise, ComputeLandScoresV3,
// NormalizeLandWeights, QuantizeWeights, BuildClimate, Salt*, Q16One) to be visible.
// (Kept as a separate snippet file so the v6 block stays reviewable.)

namespace
{

constexpr std::int32_t SaltUpliftLow = 0x4F1BBCDCu;
constexpr std::int32_t SaltUpliftRidge = 0x1A2B3C4Du;
constexpr std::int32_t SaltUpliftDetail = 0x7C3D1E2Fu;
// Z1 (v15) 大陆场盐值：与 v3 的 SaltContinent / SaltSlow 完全分开，
// 因此 v15 改写大陆轮廓不会改变 ModernV3/LegacyV2 的逐位结果（A/B 回归仍有效）。
constexpr std::int32_t SaltLandWarpX = 0x2C71A9E3u;
constexpr std::int32_t SaltLandWarpY = 0x5B04D17Fu;
constexpr std::int32_t SaltLandMain = 0x7E1C55A9u;
constexpr std::int32_t SaltCoastDetail = 0x19B3C7EDu;
constexpr std::int32_t SaltCoastRagged = 0x64D20B91u;
constexpr std::int32_t SaltIsland = 0x33AF62C5u;
constexpr std::int32_t SaltUpliftProvince = 0x6D2E41B7u;
constexpr std::int32_t SaltBiomeWarpX = 0x4C15E9B7u;
constexpr std::int32_t SaltBiomeWarpY = 0x71E0C2A3u;
constexpr std::int32_t SaltSpawnJitter = 0x1F6A83D5u;
constexpr std::int32_t UpliftRidgeMeanQ16 = 24576; // ridged multifractal 均值 ≈ 0.375

/// 与 v5 同源的坐标组（域扭曲后的高/低频坐标）。v6 的抬升场与低地纹理共用一次计算。
struct FWarpCoords
{
    std::int64_t ProvX = 0;
    std::int64_t ProvY = 0;
    std::int64_t DetailX = 0;
    std::int64_t DetailY = 0;
    std::int64_t LowX = 0;
    std::int64_t LowY = 0;
};

FWarpCoords ComputeWarpCoords(
    const TerrainSettings& S, std::int64_t Xcm, std::int64_t Ycm) noexcept
{
    FWarpCoords W;
    const std::int32_t WarpX = Fbm2D(Xcm, Ycm, S.WarpCellCm, S.WarpOctaves, S.Seed, SaltWarpX);
    const std::int32_t WarpY = Fbm2D(Xcm, Ycm, S.WarpCellCm, S.WarpOctaves, S.Seed, SaltWarpY);
    const std::int64_t WarpXcm = (static_cast<std::int64_t>(WarpX) * S.WarpAmplitudeCm) >> 16;
    const std::int64_t WarpYcm = (static_cast<std::int64_t>(WarpY) * S.WarpAmplitudeCm) >> 16;
    W.ProvX = Xcm + WarpXcm;
    W.ProvY = Ycm + WarpYcm;
    W.DetailX = Xcm + ((WarpXcm * S.WarpDetailQ16) >> 16);
    W.DetailY = Ycm + ((WarpYcm * S.WarpDetailQ16) >> 16);

    // 低地的**更大尺度**扭曲（v5 用来揉碎台地格点周期；v6 用来揉碎低地 fBm 的格点周期）。
    const std::int32_t LowWarpX = Fbm2D(Xcm, Ycm, S.LowWarpCellCm, 2, S.Seed, SaltLowWarpX);
    const std::int32_t LowWarpY = Fbm2D(Xcm, Ycm, S.LowWarpCellCm, 2, S.Seed, SaltLowWarpY);
    W.LowX = Xcm + ((static_cast<std::int64_t>(LowWarpX) * S.LowWarpAmplitudeCm) >> 16);
    W.LowY = Ycm + ((static_cast<std::int64_t>(LowWarpY) * S.LowWarpAmplitudeCm) >> 16);
    return W;
}

/// v15 大陆场：把「大陆轮廓」从单层 fBm 换成 低频 fBm(1.4 km) + 大尺度域扭曲
/// + 海岸细节(420 m) + ridged 锯齿(90 m) + 近海群岛。轮廓由噪声扯出来，不再是噪声圆斑；
/// 锯齿项给出半岛/海湾/小岛的尖角，群岛项只在近海带抬出岛屿（远海仍是深海）。
struct FCoastField
{
    std::int64_t CoastMacroCm = 0; // 海岸宏观高度（海平面 + 基准 + 大陆起伏）
    std::int32_t ContinentQ16 = 0; // -1..1 归一化大陆值（>0 = 陆地趋势）
    std::int32_t SpawnQ16 = 0;     // 出生地安全区权重 0..1（1 = 原点核心）
};

/// 出生地安全区权重：核心 SpawnCoreCm 内为 1，到 SpawnFadeCm 线性落到 0。
/// 用切比雪夫距离 + smoothstep，边缘再被 900 m 噪声轻微推拉，不会出现规则圆边。
std::int32_t SpawnWeightQ16(const TerrainSettings& S, std::int64_t Xcm, std::int64_t Ycm) noexcept
{
    if (S.SpawnCoreCm <= 0)
    {
        return 0;
    }
    const std::int64_t Dist = std::max(std::abs(Xcm), std::abs(Ycm));
    if (Dist >= S.SpawnFadeCm)
    {
        return 0;
    }
    const std::int32_t Span = std::max<std::int32_t>(1, S.SpawnFadeCm - S.SpawnCoreCm);
    const std::int32_t Ramp =
        Clamp01Q16((static_cast<std::int64_t>(S.SpawnFadeCm) - Dist) * Q16One / Span);
    return SmoothstepQ16(Ramp);
}

FCoastField ComputeCoastField(const TerrainSettings& S, std::int64_t Xcm, std::int64_t Ycm) noexcept
{
    // 1) 域扭曲：±1.1 km 的坐标错动（2.4 km 格，两层）。
    const std::int32_t WarpX = Fbm2D(Xcm, Ycm, S.LandWarpCellCm, 2, S.Seed, SaltLandWarpX);
    const std::int32_t WarpY = Fbm2D(Xcm, Ycm, S.LandWarpCellCm, 2, S.Seed, SaltLandWarpY);
    const std::int64_t LX = Xcm + ((static_cast<std::int64_t>(WarpX) * S.LandWarpAmplitudeCm) >> 16);
    const std::int64_t LY = Ycm + ((static_cast<std::int64_t>(WarpY) * S.LandWarpAmplitudeCm) >> 16);

    // 2) 主轮廓 0.70 + 海岸细节 0.30，再叠 ridged 锯齿（±0.11）。
    const std::int32_t Main = Fbm2D(LX, LY, S.LandCellCm, S.LandOctaves, S.Seed, SaltLandMain);
    const std::int32_t Detail = Fbm2D(LX, LY, S.CoastDetailCellCm, 2, S.Seed, SaltCoastDetail);
    const std::int32_t Ragged = RidgedFbm2D(LX, LY, S.CoastRaggedCellCm, 2, S.Seed, SaltCoastRagged);
    std::int64_t Shape =
        (static_cast<std::int64_t>(Main) * 60 + static_cast<std::int64_t>(Detail) * 26) / 86;
    Shape += ((static_cast<std::int64_t>(Ragged) - Q16One / 2) * 22) / 100;

    // 3) 近海群岛：主轮廓落在 -0.30±0.25 的带子里时，ridged 高值抬出岛来。
    const std::int32_t BandDist =
        std::abs(static_cast<std::int32_t>(Shape) + Q16One * 30 / 100);
    const std::int32_t OffshoreQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(Q16One / 4) - BandDist) * Q16One / (Q16One / 8));
    const std::int32_t IslandRaw = RidgedFbm2D(LX, LY, S.IslandCellCm, 2, S.Seed, SaltIsland);
    const std::int32_t IslandRamp = Clamp01Q16(
        (static_cast<std::int64_t>(IslandRaw) - S.IslandOnsetQ16) * Q16One /
        std::max<std::int32_t>(1, Q16One - S.IslandOnsetQ16));
    Shape += static_cast<std::int64_t>(MulQ16(MulQ16(IslandRamp, OffshoreQ16), S.IslandGainQ16));

    FCoastField Field;
    Field.SpawnQ16 = SpawnWeightQ16(S, Xcm, Ycm);

    // 4) 出生地大陆架：把「本该是海」的格抬到陆地底线，高于底线的地方完全不改
    //    （取 max 而非相加 → 自然起伏全部保留，只有缺地被补上）。边界由 900 m
    //    噪声推动，避免规则的圆形平台。
    if (Field.SpawnQ16 > 0)
    {
        const std::int32_t Jitter = Fbm2D(Xcm, Ycm, S.SpawnJitterCellCm, 2, S.Seed, SaltSpawnJitter);
        const std::int64_t JitterGain = Q16One + ((static_cast<std::int64_t>(Jitter) * 38) >> 8);
        const std::int64_t FloorQ16 =
            ((static_cast<std::int64_t>(S.SpawnLandFloorQ16) * Field.SpawnQ16) >> 16) * JitterGain >>
            16;
        if (Shape < FloorQ16)
        {
            Shape = FloorQ16;
        }
    }

    Field.ContinentQ16 = static_cast<std::int32_t>(std::clamp<std::int64_t>(Shape, -Q16One, Q16One));
    Field.CoastMacroCm = static_cast<std::int64_t>(S.SeaLevelCm) + S.LandBaseHeightCm +
                         ((static_cast<std::int64_t>(Field.ContinentQ16) * S.LandAmplitudeCm) >> 16);
    return Field;
}

/// v6 构造抬升场（cm，海平面以上）：低地缓坡 + 造山省山脊 + 中尺度细节。
/// 边界条件：海岸线（大陆场 = 海平面处）抬升为 0，因此宏块侵蚀的基准面就是海岸。
std::int32_t ComputeUpliftCm(
    const TerrainSettings& S, std::int64_t Xcm, std::int64_t Ycm, const FWarpCoords& W,
    const FCoastField& Coast) noexcept
{
    // Z1: 与 EvaluateTileErodedV6 共用同一个大陆场（海陆判定与抬升基准必须逐位一致）。
    // 大陆场由调用方算好后传入（Xcm/Ycm 只用于同签名对照，不再重复采样）。
    (void)Xcm;
    (void)Ycm;
    const std::int64_t CoastMacroCm = Coast.CoastMacroCm;
    // 内陆度：海岸线 0 → 内陆 1（smoothstep，C1 连续）。
    const std::int32_t InlandT = Clamp01Q16(
        (CoastMacroCm - static_cast<std::int64_t>(S.SeaLevelCm)) * Q16One /
        std::max<std::int32_t>(1, S.InlandRampCm));
    const std::int32_t InlandQ16 = SmoothstepQ16(InlandT);
    if (InlandQ16 <= 0)
    {
        return 0;
    }

    const std::int32_t LowUnit =
        ToUnitQ16(Fbm2D(W.LowX, W.LowY, S.UpliftLowCellCm, 2, S.Seed, SaltUpliftLow));
    const std::int32_t LowCm =
        S.UpliftLowBaseCm +
        static_cast<std::int32_t>((static_cast<std::int64_t>(LowUnit) * S.UpliftLowAmplitudeCm) >> 16);

    // 造山省：Z1 用独立的 3.2 km 缓变场（原来的 512 m Slow 场在山脊尺度上产生
    // 「处处小山包」；3.2 km 省 + 更宽的过渡带才形成塞尔达式的成条山系）。
    const std::int32_t Slow = Fbm2D(W.ProvX, W.ProvY, S.UpliftProvinceCellCm, 2, S.Seed, SaltUpliftProvince);
    const std::int32_t ProvinceUnit = ToUnitQ16(Slow);
    const std::int32_t MountainMask = MulQ16(
        Clamp01Q16(
            (static_cast<std::int64_t>(ProvinceUnit) - S.UpliftProvinceOnsetQ16) * Q16One /
            std::max<std::int32_t>(1, S.UpliftProvinceRampQ16)),
        Q16One - Coast.SpawnQ16);

    std::int64_t MountainCm = 0;
    if (MountainMask > 0)
    {
        // Z1: Y 方向 3 倍频 → 山脊沿 X 拉长成条（各向异性 ridged），不再是圆丘。
        const std::int32_t Ridge = RidgedMultifractal2D(
            W.DetailX, W.DetailY * S.MountainStretch, S.UpliftRidgeCellCm, S.UpliftRidgeOctaves,
            S.Seed, SaltUpliftRidge, S.UpliftRidgeSharpQ16);
        // 零均值化：ridged 的均值约 0.375，减掉后山间洼地保持低地高度，只有山脊抬升。
        const std::int32_t Centered = std::max<std::int32_t>(0, Ridge - UpliftRidgeMeanQ16);
        const std::int64_t Ridged =
            (static_cast<std::int64_t>(Centered) * S.UpliftMountainAmplitudeCm) >> 16;
        const std::int64_t Base =
            (static_cast<std::int64_t>(MountainMask) * S.UpliftMountainBaseCm) >> 16;
        MountainCm = ((Base + Ridged) * MountainMask) >> 16;
    }

    const std::int32_t Detail =
        Fbm2D(W.DetailX, W.DetailY, S.UpliftDetailCellCm, 2, S.Seed, SaltUpliftDetail);
    const std::int32_t DetailCm =
        static_cast<std::int32_t>((static_cast<std::int64_t>(Detail) * S.UpliftDetailAmplitudeCm) >> 16);

    const std::int64_t Sum = LowCm + MountainCm + DetailCm;
    const std::int64_t Uplift = (Sum * InlandQ16) >> 16;
    // Z1: 12000（120 m）的上限与 VolcanoPeakCm=40000 矛盾，400 m 峰根本长不出来。
    // 抬到 42000 cm，与 EvaluateTileErodedV6 的 clamp 上限一致。
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(Uplift, 0, 42000));
}

/// 地形设置 → 侵蚀内核参数。
Erosion::FErosionParams MakeErosionParams(const TerrainSettings& S) noexcept
{
    Erosion::FErosionParams P;
    P.CellCm = S.StreamCellCm;
    P.InteriorCells = S.StreamInteriorCells;
    P.HaloCells = S.StreamHaloCells;
    P.FadeCells = S.StreamFadeCells;
    P.Iterations = S.StreamIterations;
    P.OpenBoundaryIterations = S.StreamOpenBoundaryIters;
    P.FlowInterval = S.StreamFlowInterval;
    P.UpliftScaleQ16 = S.StreamUpliftScaleQ16;
    P.StreamPowerKQ16 = S.StreamKQ16;
    P.StreamPowerMQ16 = S.StreamMQ16;
    P.StreamChannelInitArea = S.StreamChannelInitArea;
    P.FlowJitterCm = S.StreamFlowJitterCm;
    P.HillslopeInterval = S.StreamHillslopeInterval;
    P.HillslopeStrengthQ16 = S.StreamHillslopeStrengthQ16;
    P.HillslopeSlopeCapQ16 = S.StreamHillslopeSlopeCapQ16;
    P.HillslopeSlopeFloorQ16 = S.StreamHillslopeSlopeFloorQ16;
    P.Droplets = S.StreamDroplets;
    P.DropletSteps = S.StreamDropletSteps;
    P.DropletErodeQ16 = S.StreamDropletErodeQ16;
    P.DropletDepositQ16 = S.StreamDropletDepositQ16;
    P.ChannelAreaStart = S.StreamChannelAreaStart;
    P.ChannelAreaFull = S.StreamChannelAreaFull;
    P.ChannelDepthCm = S.StreamChannelDepthCm;
    P.ChannelSmoothPasses = S.StreamChannelSmoothPasses;
    P.OceanSkipUpliftCm = S.StreamOceanSkipUpliftCm;
    // S49d v8: talus relaxation / filled-depression mask / 4 m flow grid export.
    P.TalusEnable = S.StreamTalusEnable;
    P.TalusAngleDeg = S.StreamTalusAngleDeg;
    P.TalusStrengthQ16 = S.StreamTalusStrengthQ16;
    P.TalusPasses = S.StreamTalusPasses;
    P.ChannelDepressionMaskCm = S.StreamChannelDepressionMaskCm;
    P.FlowExport = S.StreamFlowExport;
    return P;
}

std::uint64_t ErosionTileKey(std::uint32_t Seed, std::int32_t TileX, std::int32_t TileY) noexcept
{
    // 32 位种子 + 32 位 tileX + 32 位 tileY → 混合成 64 位键（哈希冲突会导致错误地形，
    // 所以这里用两块 FNV 混合后再叠一个乘法，冲突概率可以忽略；实际游戏里种子固定）。
    std::uint64_t Value = (static_cast<std::uint64_t>(Seed) << 32) ^ 0x9E3779B97F4A7C15ull;
    Value = (Value ^ static_cast<std::uint64_t>(static_cast<std::uint32_t>(TileX))) * 0xBF58476D1CE4E5B9ull;
    Value = (Value ^ static_cast<std::uint64_t>(static_cast<std::uint32_t>(TileY))) * 0x94D049BB133111EBull;
    return Value ^ (Value >> 31);
}

} // namespace

/// S49b：v6 全局开关。
///  - ErosionEnabled：false = 只用抬升场 U（O(1)，cvar `world.terrain.erosion 0` 对照用）
///  - ErosionBlocking：true = 缓存未命中时同步构建（测试/离线工具用；游戏默认 false）
std::atomic<bool> ErosionEnabled{true};
std::atomic<bool> ErosionBlocking{false};
std::atomic<std::int32_t> PendingBuilds{0};
// S49e：排在队列里、还没开始构建的任务数。PendingBuilds 只数「正在构建」，
// 于是 WaitForErosionPrefetch 在 worker 还没取到任务时会立刻返回 true（E4 就踩到了：
// drained=1 但块还没建）。两者相加才是「待构建宏块数」。
std::atomic<std::int32_t> PendingQueue{0};

/// 交叉淡化权重：距离块边界 0 → 0.5，Fade 之外 → 0（两次平滑，C1）。
float SeamWeight(double DistanceCm, double FadeCm) noexcept
{
    if (DistanceCm >= FadeCm || FadeCm <= 0.0)
    {
        return 0.0f;
    }
    const double T = (FadeCm - DistanceCm) / FadeCm;
    const double Smoothed = T * T * (3.0 - 2.0 * T);
    return static_cast<float>(0.5 * Smoothed);
}

struct TerrainGenerator::FErosionState
{
    explicit FErosionState(std::int32_t InCapacity) : Capacity(std::max<std::int32_t>(1, InCapacity))
    {
    }

    struct FEntry
    {
        std::uint32_t Seed = 0;
        std::int32_t TileX = 0;
        std::int32_t TileY = 0;
        std::shared_ptr<const Erosion::FErosionTile> Tile;
    };

    std::mutex Mutex;
    std::int32_t Capacity = 64;
    std::list<FEntry> Entries; // 头部 = 最近使用
    std::unordered_map<std::uint64_t, std::list<FEntry>::iterator> Index;
    std::int64_t Hits = 0;
    std::int64_t Misses = 0;
    std::int64_t Builds = 0;
    std::int64_t Evictions = 0;
    double TotalMilliseconds = 0.0;
    double LastMilliseconds = 0.0;
    double MaxMilliseconds = 0.0;
};

std::int32_t TerrainGenerator::SampleUpliftCm(
    std::int64_t WorldTileX, std::int64_t WorldTileY) const
{
    const std::int64_t Xcm = WorldTileX * TileSizeCm;
    const std::int64_t Ycm = WorldTileY * TileSizeCm;
    return ComputeUpliftCm(Settings, Xcm, Ycm, ComputeWarpCoords(Settings, Xcm, Ycm),
                           ComputeCoastField(Settings, Xcm, Ycm));
}

// S49d v8: 4 m flow accumulation interface. The terrace path (ModernV3/LegacyV2) has no
// erosion grid and returns 0; the eroded path returns the area (in 4 m cells) that the
// stored macro tile recorded for this cell. This is deliberately a 4 m query: the 1 m
// height field is a 1 cm-quantised, bicubically interpolated surface, so a D8 network
// rebuilt from it is pure noise (that was one of the v6 problems).
double TerrainGenerator::SampleFlowAccumulation(
    std::int64_t WorldTileX, std::int64_t WorldTileY) const
{
    if (Settings.Algorithm != TerrainAlgorithm::ErodedV6 || !IsErosionEnabled())
    {
        return 0.0;
    }
    const Erosion::FErosionParams Params = MakeErosionParams(Settings);
    const Erosion::FStoredLayout Layout = Erosion::MakeLayout(Params);
    if (Layout.MacroCells <= 2 || Layout.StoredCells <= 1)
    {
        return 0.0;
    }
    const double Xcm = static_cast<double>(WorldTileX) * static_cast<double>(TileSizeCm);
    const double Ycm = static_cast<double>(WorldTileY) * static_cast<double>(TileSizeCm);
    const std::int32_t TileX = Erosion::TileIndexFromCm(Xcm, Layout);
    const std::int32_t TileY = Erosion::TileIndexFromCm(Ycm, Layout);
    const std::shared_ptr<const Erosion::FErosionTile> Tile = AcquireErosionTile(TileX, TileY);
    if (!Tile || Tile->FlowLogQ4.empty())
    {
        return 0.0;
    }
    return static_cast<double>(Erosion::SampleFlowAccumulation(*Tile, Xcm, Ycm));
}

std::int32_t TerrainGenerator::GetFlowAccumulation(
    std::int64_t WorldTileX, std::int64_t WorldTileY) const
{
    const double Area = SampleFlowAccumulation(WorldTileX, WorldTileY);
    return Area <= 0.0 ? 0 : static_cast<std::int32_t>(std::lround(Area));
}

void TerrainGenerator::FillUpliftField(
    std::int32_t TileX, std::int32_t TileY, std::int32_t* OutUpliftCm) const
{
    const Erosion::FErosionParams Params = MakeErosionParams(Settings);
    const Erosion::FStoredLayout Layout = Erosion::MakeLayout(Params);
    const std::int32_t Side = Layout.MacroCells;
    const std::int32_t CellCm = std::max<std::int32_t>(1, Layout.CellCm);
    const std::int64_t OriginTileX = static_cast<std::int64_t>(TileX) * Layout.InteriorCells;
    const std::int64_t OriginTileY = static_cast<std::int64_t>(TileY) * Layout.InteriorCells;
    const std::int64_t HalfCellTiles = CellCm / (2 * TileSizeCm);
    const std::int64_t StepTiles = CellCm / TileSizeCm;
    const TerrainSettings& S = Settings;
    for (std::int32_t Y = 0; Y < Side; ++Y)
    {
        const std::int64_t RowTileY = OriginTileY + static_cast<std::int64_t>(Y) * StepTiles + HalfCellTiles;
        const std::int64_t Ycm = RowTileY * TileSizeCm;
        for (std::int32_t X = 0; X < Side; ++X)
        {
            const std::int64_t ColTileX = OriginTileX + static_cast<std::int64_t>(X) * StepTiles + HalfCellTiles;
            const std::int64_t Xcm = ColTileX * TileSizeCm;
            OutUpliftCm[static_cast<std::size_t>(Y) * static_cast<std::size_t>(Side) +
                        static_cast<std::size_t>(X)] =
                ComputeUpliftCm(S, Xcm, Ycm, ComputeWarpCoords(S, Xcm, Ycm),
                                ComputeCoastField(S, Xcm, Ycm));
        }
    }
}

namespace
{

/// 预取队列（进程级；宏块构建是纯函数，队列只影响延迟，不影响结果）。
/// S49e：一个预取任务。**必须带 enqueue 方的完整设置**（尤其是 Seed）——
/// 旧实现只带 (seed, x, y) 却让工作线程用「第一次调用时的 Settings 快照」建 Builder，
/// 于是 newgame 换 seed 之后每个任务都在 `Builder.GetSettings().Seed == Seed` 处被
/// 静默丢弃（不报错、不重试、PendingErosionTiles 归零，看起来像"完成"）。
struct FPrefetchTask
{
    TerrainSettings Settings;
    std::int32_t TileX = 0;
    std::int32_t TileY = 0;
};

struct FPrefetchQueue
{
    std::mutex Mutex;
    std::condition_variable Wake;
    std::deque<FPrefetchTask> Tasks;
    std::unordered_set<std::uint64_t> Queued;
    std::vector<std::thread> Workers;
    std::atomic<bool> Stop{false};
};

FPrefetchQueue& GlobalPrefetchQueue() noexcept
{
    // 故意泄漏到进程结束：工作线程是 detached 的，不能让静态对象先于线程析构。
    static FPrefetchQueue* Queue = new FPrefetchQueue();
    return *Queue;
}

} // namespace

void TerrainGenerator::EnsureErosionState() const
{
    // 进程级共享缓存（同一 seed/设置的宏块只生成一次）；函数内静态量可以访问私有类型。
    static std::mutex GlobalMutex;
    static std::shared_ptr<FErosionState> Global;
    std::lock_guard<std::mutex> Lock(GlobalMutex);
    if (!Global)
    {
        Global = std::make_shared<FErosionState>(Settings.StreamCacheTiles);
    }
    // S49e：进程级缓存只建一次，容量取「所有 generator 请求过的最大值」（只放大不缩小）。
    // 否则先构造的小容量 generator（例如菜单里的预览世界）会把容量钉死在 32，
    // 后面进游戏的 8 km LOD 环再怎么设置都装不下。
    if (Global->Capacity < Settings.StreamCacheTiles)
    {
        std::lock_guard<std::mutex> StateLock(Global->Mutex);
        Global->Capacity = Settings.StreamCacheTiles;
    }
    ErosionState = Global;
}

std::shared_ptr<const Erosion::FErosionTile> TerrainGenerator::AcquireErosionTile(
    std::int32_t TileX, std::int32_t TileY) const
{
    EnsureErosionState();

    const std::uint64_t Key = ErosionTileKey(Settings.Seed, TileX, TileY);
    {
        std::lock_guard<std::mutex> Lock(ErosionState->Mutex);
        const auto Found = ErosionState->Index.find(Key);
        if (Found != ErosionState->Index.end())
        {
            ++ErosionState->Hits;
            ErosionState->Entries.splice(ErosionState->Entries.begin(), ErosionState->Entries,
                                         Found->second);
            return Found->second->Tile;
        }
        ++ErosionState->Misses;
    }

    // 未命中：默认（游戏线程）**立刻返回 nullptr**，只把宏块塞进异步队列；
    // 只有 ErosionBlocking 模式（测试/离线工具）才在这里同步求解。
    if (!ErosionBlocking.load(std::memory_order_relaxed))
    {
        PrefetchAround(TileX, TileY, 0);
        return nullptr;
    }
    return DoBuildErosionTile(TileX, TileY);
}

std::shared_ptr<const Erosion::FErosionTile> TerrainGenerator::DoBuildErosionTile(
    std::int32_t TileX, std::int32_t TileY) const
{
    EnsureErosionState();
    const std::uint64_t Key = ErosionTileKey(Settings.Seed, TileX, TileY);
    PendingBuilds.fetch_add(1, std::memory_order_relaxed);
    const Erosion::FErosionParams Params = MakeErosionParams(Settings);
    const Erosion::FStoredLayout Layout = Erosion::MakeLayout(Params);
    const std::int32_t Side = Layout.MacroCells;
    std::vector<std::int32_t> Uplift(static_cast<std::size_t>(Side) * static_cast<std::size_t>(Side), 0);
    FillUpliftField(TileX, TileY, Uplift.data());
    auto Tile = std::make_shared<Erosion::FErosionTile>();
    Erosion::BuildTile(Params, Settings.Seed, TileX, TileY, Uplift.data(), *Tile);
    PendingBuilds.fetch_sub(1, std::memory_order_relaxed);

    std::lock_guard<std::mutex> Lock(ErosionState->Mutex);
    const auto Found = ErosionState->Index.find(Key);
    if (Found != ErosionState->Index.end())
    {
        return Found->second->Tile;
    }
    while (static_cast<std::int32_t>(ErosionState->Entries.size()) >= ErosionState->Capacity &&
           !ErosionState->Entries.empty())
    {
        const FErosionState::FEntry& Last = ErosionState->Entries.back();
        ErosionState->Index.erase(ErosionTileKey(Last.Seed, Last.TileX, Last.TileY));
        ErosionState->Entries.pop_back();
        ++ErosionState->Evictions;
    }
    ErosionState->Entries.push_front(FErosionState::FEntry{Settings.Seed, TileX, TileY, Tile});
    ErosionState->Index[Key] = ErosionState->Entries.begin();
    ++ErosionState->Builds;
    ErosionState->TotalMilliseconds += Tile->BuildMilliseconds;
    ErosionState->LastMilliseconds = Tile->BuildMilliseconds;
    ErosionState->MaxMilliseconds = std::max(ErosionState->MaxMilliseconds, Tile->BuildMilliseconds);
    return Tile;
}

bool TerrainGenerator::IsErosionTileResident(std::int32_t TileX, std::int32_t TileY) const
{
    // S49e：旧实现直接 `if (!ErosionState) return false;` —— 一个**还没采样过**的
    // generator（例如 newgame 后刚构造、只做预取查询的那个）会永远返回 false，
    // 哪怕缓存里已经有它的块。这里先绑定进程级缓存再查。
    EnsureErosionState();
    if (!ErosionState)
    {
        return false;
    }
    std::lock_guard<std::mutex> Lock(ErosionState->Mutex);
    return ErosionState->Index.find(ErosionTileKey(Settings.Seed, TileX, TileY)) !=
           ErosionState->Index.end();
}

void TerrainGenerator::SetErosionEnabled(bool bEnabled) noexcept
{
    ErosionEnabled.store(bEnabled, std::memory_order_relaxed);
}

bool TerrainGenerator::IsErosionEnabled() noexcept
{
    return ErosionEnabled.load(std::memory_order_relaxed);
}

void TerrainGenerator::SetErosionBlocking(bool bBlocking) noexcept
{
    ErosionBlocking.store(bBlocking, std::memory_order_relaxed);
}

bool TerrainGenerator::IsErosionBlocking() noexcept
{
    return ErosionBlocking.load(std::memory_order_relaxed);
}

std::int32_t TerrainGenerator::PendingErosionTiles() const
{
    // 队列里还没开始 + 正在构建 = 真正「待构建的宏块数」。
    return PendingBuilds.load(std::memory_order_relaxed) +
           PendingQueue.load(std::memory_order_relaxed);
}

void TerrainGenerator::PrefetchTile(
    std::int32_t TileX, std::int32_t TileY, bool bFront) const
{
    FPrefetchQueue& Queue = GlobalPrefetchQueue();
    static std::once_flag Started;
    {
        std::lock_guard<std::mutex> Lock(Queue.Mutex);
        // turn 42: drop tasks queued for a previous world/seed. The macro tile is a pure
        // function of (seed, x, y), so a stale task only delays the one we are waiting for
        // (at newgame the old seed's 3x3 was ahead of the spawn tile: 4 s timeout, no tile).
        for (auto It = Queue.Tasks.begin(); It != Queue.Tasks.end();)
        {
            if (It->Settings.Seed != Settings.Seed)
            {
                Queue.Queued.erase(ErosionTileKey(It->Settings.Seed, It->TileX, It->TileY));
                PendingQueue.fetch_sub(1, std::memory_order_relaxed);
                It = Queue.Tasks.erase(It);
            }
            else
            {
                ++It;
            }
        }
        const std::uint64_t Key = ErosionTileKey(Settings.Seed, TileX, TileY);
        if (!IsErosionTileResident(TileX, TileY))
        {
            if (Queue.Queued.count(Key) != 0)
            {
                // Already queued: move it to the front so a waiting caller gets it next.
                for (auto It = Queue.Tasks.begin(); It != Queue.Tasks.end(); ++It)
                {
                    if (It->Settings.Seed == Settings.Seed && It->TileX == TileX &&
                        It->TileY == TileY)
                    {
                        const FPrefetchTask Task = *It;
                        Queue.Tasks.erase(It);
                        Queue.Tasks.push_front(Task);
                        break;
                    }
                }
            }
            else
            {
                Queue.Queued.insert(Key);
                if (bFront)
                {
                    Queue.Tasks.push_front(FPrefetchTask{Settings, TileX, TileY});
                }
                else
                {
                    Queue.Tasks.push_back(FPrefetchTask{Settings, TileX, TileY});
                }
                PendingQueue.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
    std::call_once(Started, [this, &QueueCapture = Queue]() {
        std::lock_guard<std::mutex> Lock(QueueCapture.Mutex);
        for (std::int32_t Worker = 0; Worker < 2; ++Worker)
        {
            QueueCapture.Workers.emplace_back([]() {
                FPrefetchQueue& QueueRef = GlobalPrefetchQueue();
                // S49e：Builder 按「任务自带的 seed/设置」重建（不是一次性快照）。
                // 宏块缓存在进程级共享，所以重建 Builder 只是拷一份 Settings + 共享指针，
                // 切换 seed 的代价可以忽略；同一 seed 的连续任务复用同一个 Builder。
                std::unique_ptr<TerrainGenerator> Builder;
                std::uint32_t BuilderSeed = 0;
                for (;;)
                {
                    FPrefetchTask Task;
                    {
                        std::unique_lock<std::mutex> WaitLock(QueueRef.Mutex);
                        QueueRef.Wake.wait(WaitLock, [&QueueRef]() {
                            return QueueRef.Stop.load() || !QueueRef.Tasks.empty();
                        });
                        if (QueueRef.Stop.load() && QueueRef.Tasks.empty())
                        {
                            return;
                        }
                        Task = QueueRef.Tasks.front();
                        QueueRef.Tasks.pop_front();
                    }
                    if (!Builder || BuilderSeed != Task.Settings.Seed)
                    {
                        Builder = std::make_unique<TerrainGenerator>(Task.Settings);
                        BuilderSeed = Task.Settings.Seed;
                    }
                    Builder->DoBuildErosionTile(Task.TileX, Task.TileY);
                    {
                        std::lock_guard<std::mutex> DoneLock(QueueRef.Mutex);
                        QueueRef.Queued.erase(
                            ErosionTileKey(Task.Settings.Seed, Task.TileX, Task.TileY));
                        PendingQueue.fetch_sub(1, std::memory_order_relaxed);
                    }
                    QueueRef.Wake.notify_all();
                }
            });
            QueueCapture.Workers.back().detach();
        }
    });
    Queue.Wake.notify_all();
}

void TerrainGenerator::PrefetchAround(
    std::int32_t TileX, std::int32_t TileY, std::int32_t RadiusMacro) const
{
    const std::int32_t Radius = std::clamp<std::int32_t>(RadiusMacro, 0, 16);
    for (std::int32_t OffsetY = -Radius; OffsetY <= Radius; ++OffsetY)
    {
        for (std::int32_t OffsetX = -Radius; OffsetX <= Radius; ++OffsetX)
        {
            PrefetchTile(TileX + OffsetX, TileY + OffsetY, false);
        }
    }
}

bool TerrainGenerator::WarmupAround(
    std::int32_t TileX, std::int32_t TileY, std::int32_t RadiusMacro, double BudgetMs) const
{
    const auto Start = std::chrono::steady_clock::now();
    const std::int32_t Radius = std::clamp<std::int32_t>(RadiusMacro, 0, 8);
    for (std::int32_t OffsetY = -Radius; OffsetY <= Radius; ++OffsetY)
    {
        for (std::int32_t OffsetX = -Radius; OffsetX <= Radius; ++OffsetX)
        {
            if (IsErosionTileResident(TileX + OffsetX, TileY + OffsetY))
            {
                continue;
            }
            if (BudgetMs > 0.0)
            {
                const double Elapsed = std::chrono::duration<double, std::milli>(
                                           std::chrono::steady_clock::now() - Start).count();
                if (Elapsed > BudgetMs)
                {
                    return false;
                }
            }
            DoBuildErosionTile(TileX + OffsetX, TileY + OffsetY);
        }
    }
    return true;
}

bool TerrainGenerator::WaitForErosionTile(
    std::int32_t TileX, std::int32_t TileY, double TimeoutMs) const
{
    const auto Start = std::chrono::steady_clock::now();
    for (;;)
    {
        if (IsErosionTileResident(TileX, TileY))
        {
            return true;
        }
        if (TimeoutMs > 0.0)
        {
            const double Elapsed = std::chrono::duration<double, std::milli>(
                                       std::chrono::steady_clock::now() - Start).count();
            if (Elapsed > TimeoutMs)
            {
                return false;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

bool TerrainGenerator::WaitForErosionPrefetch(double TimeoutMs) const
{
    const auto Start = std::chrono::steady_clock::now();
    for (;;)
    {
        if (PendingErosionTiles() == 0)
        {
            return true;
        }
        if (TimeoutMs > 0.0)
        {
            const double Elapsed = std::chrono::duration<double, std::milli>(
                                       std::chrono::steady_clock::now() - Start).count();
            if (Elapsed > TimeoutMs)
            {
                return false;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

FErosionCacheStats TerrainGenerator::GetErosionCacheStats() const noexcept
{
    FErosionCacheStats Stats;
    // S49e：报进程级缓存的真实容量（旧实现报的是本 generator 的设置值，E4 因此误判）。
    EnsureErosionState();
    {
        std::lock_guard<std::mutex> Lock(ErosionState->Mutex);
        Stats.Capacity = ErosionState->Capacity;
    }
    if (!ErosionState)
    {
        return Stats;
    }
    std::lock_guard<std::mutex> Lock(ErosionState->Mutex);
    Stats.Capacity = ErosionState->Capacity;
    Stats.Resident = static_cast<std::int32_t>(ErosionState->Entries.size());
    Stats.Builds = ErosionState->Builds;
    Stats.Evictions = ErosionState->Evictions;
    Stats.Hits = ErosionState->Hits;
    Stats.Misses = ErosionState->Misses;
    Stats.TotalBuildMilliseconds = ErosionState->TotalMilliseconds;
    Stats.LastBuildMilliseconds = ErosionState->LastMilliseconds;
    Stats.MaxBuildMilliseconds = ErosionState->MaxMilliseconds;
    return Stats;
}

void TerrainGenerator::ClearErosionCache() const noexcept
{
    // S49e：新构造的 generator 还没有绑定进程级缓存，旧实现直接 return —— 清缓存静默
    // 失效（测试里刚清完就还是满的）。这里先绑定再清。
    EnsureErosionState();
    if (!ErosionState)
    {
        return;
    }
    std::lock_guard<std::mutex> Lock(ErosionState->Mutex);
    ErosionState->Entries.clear();
    ErosionState->Index.clear();
}

// ---------------------------------------------------------------------------
// v6：构造抬升 + stream power 侵蚀
//
// 与 v5 的区别（高度怎么来的）：
//   * 海拔 = 解析抬升场 U(x,y) + 宏块侵蚀残差（H_eroded − U），残差跨块按 256 m
//     交叉淡化（只淡残差，整体高度是解析函数，天然无缝）；
//   * 山脉/河谷/细沟/台地量化/悬崖带全部由侵蚀过程取代（不再有量化台阶伪影）；
//   * 群系权重从「侵蚀后的高度 + 坡度 + 湿度/温度」重新推导，7 元组布局不变；
//   * 海岸线/海洋原型/滩地保留 v5 的公式（海岸线逐位不变，旧档迁移更稳）。
// ---------------------------------------------------------------------------
void TerrainGenerator::EvaluateTileErodedV6(
    std::int64_t WorldTileX,
    std::int64_t WorldTileY,
    std::int16_t& OutHeightCm,
    BiomeWeights& OutWeights,
    TerrainArchetype* OutArchetype,
    FClimate* OutClimate,
    FTerrainDiagnostics* OutDiagnostics) const
{
    const TerrainSettings& S = Settings;
    const std::int32_t SeaLevelCm = S.SeaLevelCm;
    const std::int64_t Xcm = WorldTileX * TileSizeCm;
    const std::int64_t Ycm = WorldTileY * TileSizeCm;

    // ---- 1. 海/陆（Z1：低频+域扭曲大陆场；海岸线仍不随侵蚀改变）----
    const FWarpCoords Warp = ComputeWarpCoords(S, Xcm, Ycm);
    const FCoastField CoastField = ComputeCoastField(S, Xcm, Ycm);
    const std::int64_t CoastMacroCm = CoastField.CoastMacroCm;
    const std::int32_t CoastFadeCm = std::max<std::int32_t>(1, S.CoastFadeCm);
    const std::int32_t CoastT = Clamp01Q16(
        (static_cast<std::int64_t>(SeaLevelCm + CoastFadeCm) - CoastMacroCm) * Q16One /
        (2 * CoastFadeCm));
    const std::int32_t CoastQ16 = SmoothstepQ16(CoastT);
    const std::int32_t LandQ16 = Q16One - CoastQ16;

    // ---- 2. 气候场（Z1：气候格放大到 900 m + 采样坐标做群系边界扰动）----
    // 扰动把气候等值线扭成噪声曲线，群系边界因此不是直的（禁止硬切直线）。
    const std::int32_t EdgeWarpX = Fbm2D(Xcm, Ycm, S.BiomeEdgeWarpCellCm, 2, S.Seed, SaltBiomeWarpX);
    const std::int32_t EdgeWarpY = Fbm2D(Xcm, Ycm, S.BiomeEdgeWarpCellCm, 2, S.Seed, SaltBiomeWarpY);
    const std::int64_t CX = Xcm + ((static_cast<std::int64_t>(EdgeWarpX) * S.BiomeEdgeWarpCm) >> 16);
    const std::int64_t CY = Ycm + ((static_cast<std::int64_t>(EdgeWarpY) * S.BiomeEdgeWarpCm) >> 16);
    const std::int32_t Heat = ContrastQ16(
        ToUnitQ16(Fbm2D(CX, CY, S.ClimateCellLandCm, S.ClimateOctaves, S.Seed, SaltTemperature)),
        S.ClimateContrastQ16);
    const std::int32_t Moisture = ContrastQ16(
        ToUnitQ16(Fbm2D(CX, CY, S.ClimateCellLandCm, S.ClimateOctaves, S.Seed, SaltMoisture)),
        S.ClimateContrastQ16);
    const std::int32_t Volcanic =
        ToUnitQ16(ValueNoise2D(Xcm, Ycm, S.VolcanoCellCm, S.Seed, SaltVolcanic));
    const std::int32_t LakeUnit =
        ToUnitQ16(Fbm2D(Warp.DetailX, Warp.DetailY, S.LakeCellLandCm, 2, S.Seed, SaltLake));

    // ---- 3. 抬升基面 + 侵蚀残差（跨块交叉淡化）----
    // Z1：把已经算好的大陆场传进去，避免抬升场再算一遍（采样成本 ~0.3 µs/tile）。
    const std::int32_t Uplift = ComputeUpliftCm(S, Xcm, Ycm, Warp, CoastField);
    const std::int64_t BaseCm = static_cast<std::int64_t>(SeaLevelCm) + Uplift;

    const Erosion::FErosionParams Params = MakeErosionParams(S);
    const Erosion::FStoredLayout Layout = Erosion::MakeLayout(Params);

    float ResidualCm = 0.0f;
    float ChannelCm = 0.0f;
    float SlopeCmPerTile = 0.0f;

    const double XcmD = static_cast<double>(Xcm);
    const double YcmD = static_cast<double>(Ycm);
    const std::int32_t TileX = Erosion::TileIndexFromCm(XcmD, Layout);
    const std::int32_t TileY = Erosion::TileIndexFromCm(YcmD, Layout);
    // cvar `world.terrain.erosion 0` → 只用抬升场 U（O(1)，用于 A/B 对照卡顿）。
    const std::shared_ptr<const Erosion::FErosionTile> OwnTile =
        IsErosionEnabled() ? AcquireErosionTile(TileX, TileY) : nullptr;

    if (OwnTile && Layout.MacroSizeCm > 0 && !OwnTile->ResidualCm.empty())
    {
        const double OriginX = static_cast<double>(TileX) * static_cast<double>(Layout.MacroSizeCm);
        const double OriginY = static_cast<double>(TileY) * static_cast<double>(Layout.MacroSizeCm);
        const double LocalX = XcmD - OriginX;
        const double LocalY = YcmD - OriginY;
        const double FadeCm = static_cast<double>(Layout.FadeCells) * static_cast<double>(Layout.CellCm);
        const double SizeCm = static_cast<double>(Layout.MacroSizeCm);

        // 淡化权重（每个轴最多一个邻居：Fade < MacroSize/2）。
        std::int32_t OffsetX = 0;
        std::int32_t OffsetY = 0;
        float WeightX = 0.0f;
        float WeightY = 0.0f;
        if (LocalX + FadeCm > SizeCm)
        {
            OffsetX = 1;
            WeightX = SeamWeight(SizeCm - LocalX, FadeCm);
        }
        else if (LocalX < FadeCm)
        {
            OffsetX = -1;
            WeightX = SeamWeight(LocalX, FadeCm);
        }
        if (LocalY + FadeCm > SizeCm)
        {
            OffsetY = 1;
            WeightY = SeamWeight(SizeCm - LocalY, FadeCm);
        }
        else if (LocalY < FadeCm)
        {
            OffsetY = -1;
            WeightY = SeamWeight(LocalY, FadeCm);
        }

        const float OwnWeight = (1.0f - WeightX) * (1.0f - WeightY);
        ResidualCm += OwnWeight * Erosion::SampleResidual(*OwnTile, XcmD, YcmD);

        if (OffsetX != 0 && IsErosionEnabled())
        {
            const std::shared_ptr<const Erosion::FErosionTile> Neighbor =
                AcquireErosionTile(TileX + OffsetX, TileY);
            if (Neighbor && !Neighbor->ResidualCm.empty())
            {
                ResidualCm += WeightX * (1.0f - WeightY) * Erosion::SampleResidual(*Neighbor, XcmD, YcmD);
            }
        }
        if (OffsetY != 0 && IsErosionEnabled())
        {
            const std::shared_ptr<const Erosion::FErosionTile> Neighbor =
                AcquireErosionTile(TileX, TileY + OffsetY);
            if (Neighbor && !Neighbor->ResidualCm.empty())
            {
                ResidualCm += (1.0f - WeightX) * WeightY * Erosion::SampleResidual(*Neighbor, XcmD, YcmD);
            }
        }
        if (OffsetX != 0 && OffsetY != 0 && IsErosionEnabled())
        {
            const std::shared_ptr<const Erosion::FErosionTile> Corner =
                AcquireErosionTile(TileX + OffsetX, TileY + OffsetY);
            if (Corner && !Corner->ResidualCm.empty())
            {
                ResidualCm += WeightX * WeightY * Erosion::SampleResidual(*Corner, XcmD, YcmD);
            }
        }

        ChannelCm = Erosion::SampleChannel(*OwnTile, XcmD, YcmD);
        SlopeCmPerTile = Erosion::SampleSlopeCmPerTile(*OwnTile, XcmD, YcmD);
    }

    // ---- 4. 低地细节（微起伏 + 缓波）：掩盖 4 m 网格双线性插值的刻面 ----
    const std::int32_t Micro = Fbm2D(Warp.DetailX, Warp.DetailY, S.MicroCellCm, 2, S.Seed, SaltMicro);
    const std::int32_t Swell = Fbm2D(Warp.LowX, Warp.LowY, S.SwellCellCm, 2, S.Seed, SaltSwell);
    const std::int32_t SwellLong =
        Fbm2D(Warp.LowX, Warp.LowY, S.RollCellCm, 2, S.Seed, SaltSwellLong);
    const std::int32_t MicroCm = ScaleNoise(Micro, S.MicroAmplitudeCm);
    const std::int32_t SwellCm = ScaleNoise(Swell, S.SwellAmplitudeCm) +
                                 ScaleNoise(SwellLong, S.RollAmplitudeCm);

    // ---- 5. 陆地高度 = 抬升 + 侵蚀残差 + 低地细节 ----
    std::int64_t LandHeight = BaseCm + static_cast<std::int64_t>(std::lround(ResidualCm)) +
                              static_cast<std::int64_t>(MicroCm + SwellCm);

    // ---- 6. 群系权重：从最终高度/坡度/湿度推导（7 元组布局不变）----
    const std::int32_t AltitudeForClimate = Clamp01Q16(
        (LandHeight - (SeaLevelCm + MountainStartCm)) * Q16One /
        (AltitudeCoolFullCm - MountainStartCm));
    const std::int32_t AltitudeCool = MulQ16(AltitudeForClimate, AltitudeCoolMaxQ16);
    const std::int32_t TemperatureLand = Clamp01Q16(static_cast<std::int64_t>(Heat) - AltitudeCool);
    // 造山省掩膜：侵蚀后的「陡」就是山 —— 用坡度而不是 v5 的造山省噪声。
    const std::int32_t MountainMaskQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(std::lround(SlopeCmPerTile)) - S.StreamMountainSlopeOnsetCm) * Q16One /
        std::max<std::int32_t>(1, S.StreamMountainSlopeRampCm));
    // 岩石度：陡坡露岩（山脊/峡谷壁），缓坡为 0。
    const std::int32_t RockQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(std::lround(SlopeCmPerTile)) - 60) * Q16One / 220);
    LandScores Scores = ComputeLandScoresV3(
        S,
        static_cast<std::int32_t>(LandHeight),
        TemperatureLand,
        Moisture,
        Volcanic,
        AltitudeForClimate,
        MountainMaskQ16,
        LakeUnit,
        SeaLevelCm,
        RockQ16);
    // v6 群系偏置：沙漠/高山的分布由「热干区 / 陡坡区」的面积决定，与 v5 的台地化
    // 世界不同，这里按 Q16 增益微调（不影响 v5 路径）。
    Scores.Desert = MulQ16(Scores.Desert, S.StreamDesertGainQ16);
    Scores.Forest = MulQ16(Scores.Forest, S.StreamForestGainQ16);
    Scores.Alpine = MulQ16(Scores.Alpine, S.StreamAlpineGainQ16);
    // 出生地安全区：湖泊/火山/沙漠在出生点让位给平原——玩家出生点不能是湖心或火山口，
    // 否则锚点（要求 Plains 原型）在整块大陆架上都找不到候选。
    if (CoastField.SpawnQ16 > 0)
    {
        const std::int32_t LandW = Q16One - CoastField.SpawnQ16;
        Scores.Lake = MulQ16(Scores.Lake, LandW);
        Scores.Volcano = MulQ16(Scores.Volcano, LandW);
        // 沙漠只压一半：出生点是沙漠仍可玩（POI 允许沙漠），但概率减半。
        Scores.Desert = MulQ16(Scores.Desert, 32768 + ((LandW * 32768) >> 16));
        // 平原权重给到 3.0：出生地不论气候带都读作平原（森林/沙漠的原始分可能 > 1.0）。
        Scores.Plains = std::max<std::int32_t>(Scores.Plains, CoastField.SpawnQ16 * 3);
    }
    // Z1 雪线：绝对高程越线后 Alpine 权重按 smoothstep² 直接抬升。用绝对高程而不是
    // 坡度掩膜 —— 「缓而高」的高原顶也该是雪原，而不只是陡壁。雪线以上必出雪冠。
    const std::int32_t SnowRampQ16 = Clamp01Q16(
        ((static_cast<std::int64_t>(LandHeight) - S.SnowLineCm) * Q16One) /
        std::max<std::int32_t>(1, S.SnowFadeCm));
    if (SnowRampQ16 > 0)
    {
        const std::int32_t SnowCurveQ16 = SmoothstepQ16(SnowRampQ16);
        const std::int32_t SnowScore =
            MulQ16(MulQ16(SnowCurveQ16, SnowCurveQ16), S.StreamAlpineGainQ16);
        Scores.Alpine = std::max(Scores.Alpine, SnowScore);
    }
    std::int32_t Unit[BiomeCount]{};
    NormalizeLandWeights(Scores, Unit);

    // 群系高度偏置（cm）：保证「Volcano > Desert > Forest > Plains」的原型高度契约，
    // 幅度远小于真实起伏，不会形成台阶。
    static constexpr std::int32_t BiomeLiftCm[6] = {0, 90, 210, 430, 260, -60};
    static constexpr std::size_t InlandIndices[6] = {
        BiomeIndex(Biome::Plains), BiomeIndex(Biome::Forest), BiomeIndex(Biome::Desert),
        BiomeIndex(Biome::Volcano), BiomeIndex(Biome::Alpine), BiomeIndex(Biome::Lake)};
    std::int64_t LiftNumerator = 0;
    std::int64_t LiftDenominator = 0;
    for (std::size_t K = 0; K < 6; ++K)
    {
        const std::int32_t Weight = Unit[InlandIndices[K]];
        LiftNumerator += static_cast<std::int64_t>(Weight) * BiomeLiftCm[K];
        LiftDenominator += Weight;
    }
    if (LiftDenominator > 0)
    {
        LandHeight += (LiftNumerator * LandQ16) / (LiftDenominator * Q16One);
    }

    // ---- 7. 海洋原型（与 v5 逐位一致）+ 海陆混合 ----
    const std::int32_t SlowProv = Fbm2D(Warp.ProvX, Warp.ProvY, S.SlowCellCm, 2, S.Seed, SaltSlow);
    const std::int32_t Hills = Fbm2D(Warp.DetailX, Warp.DetailY, S.HillCellCm, 3, S.Seed, SaltHill);
    const std::int32_t DetailField =
        Fbm2D(Warp.DetailX, Warp.DetailY, S.DetailCellCm, S.DetailOctaves, S.Seed, SaltDetail);
    const std::int32_t ShelfQ16 = SmoothstepQ16(CoastQ16);
    const std::int64_t OceanHeight = -350 - ((static_cast<std::int64_t>(ShelfQ16) * 2650) >> 16) +
                                     ScaleNoise(SlowProv, 300) + ScaleNoise(Hills, 150) +
                                     ScaleNoise(DetailField, 100);
    std::int64_t Height = (static_cast<std::int64_t>(CoastQ16) * OceanHeight +
                           static_cast<std::int64_t>(LandQ16) * LandHeight) >>
                          16;

    // ---- 8. 滩地：海平面 ±2.2 m 压平（与 v5 一致）----
    {
        const std::int32_t BeachRange = std::max<std::int32_t>(1, S.BeachRangeCm);
        const std::int32_t SeaDistance = static_cast<std::int32_t>(Height) - SeaLevelCm;
        const std::int32_t Distance = SeaDistance < 0 ? -SeaDistance : SeaDistance;
        if (Distance < BeachRange)
        {
            const std::int32_t BeachT = Clamp01Q16(
                static_cast<std::int64_t>(BeachRange - Distance) * Q16One / BeachRange);
            const std::int32_t Flatten = MulQ16(SmoothstepQ16(BeachT), S.BeachFlattenQ16);
            const std::int32_t FlatHeight = SeaLevelCm + static_cast<std::int32_t>(
                (static_cast<std::int64_t>(SeaDistance) * 12000) >> 16);
            Height = LerpQ16(static_cast<std::int32_t>(Height), FlatHeight, Flatten);
        }
    }

    // ---- 8.5 S49d v8: lowland fine grain (gentle ground only) ----
    // 1 cm quantisation + bicubic interpolation leaves bit-identical plateaus on very
    // gentle ground (v6 measured 3.0-4.2% of land cells with a bit-identical +X
    // neighbour) - the last remnant of the terraced look. A 2.2 m, +-10 cm grain on
    // ground gentler than StreamGrainGateCm breaks those ties (10 cm / 2.2 m = 2.6 deg,
    // so the flat-area metric is unaffected) and never touches real slopes, which are
    // shaped by erosion + talus and must not get noisy.
    if (S.StreamGrainAmplitudeCm > 0 && S.StreamGrainCellCm > 0)
    {
        const std::int32_t GrainGateCm = std::max<std::int32_t>(1, S.StreamGrainGateCm);
        const std::int32_t GrainSlope = static_cast<std::int32_t>(std::lround(SlopeCmPerTile));
        const std::int32_t GrainGateQ16 = Clamp01Q16(
            static_cast<std::int64_t>(GrainGateCm - GrainSlope) * Q16One / GrainGateCm);
        if (GrainGateQ16 > 0)
        {
            const std::int32_t GrainValue =
                Fbm2D(Warp.DetailX, Warp.DetailY, S.StreamGrainCellCm, 1, S.Seed, SaltGrain);
            const std::int32_t GrainCm = ScaleNoise(GrainValue, S.StreamGrainAmplitudeCm);
            if (GrainCm != 0)
            {
                Height += static_cast<std::int64_t>(GrainCm) * GrainGateQ16 / Q16One;
            }
        }
    }

    // Z1：FTerrainSample::HeightCm 是 int16，最高只能表示 327.67 m；v14 的
    // VolcanoPeakCm=40000 cm 一旦真的用满，窄化成 int16 会翻转成负数（地表出现坑洞）。
    // 这里显式夹到 int16 安全上界：山峰高度仍由 VolcanoPeakCm 决定，但不超过 327 m。
    Height = ClampToRange(Height, -32000, std::min<std::int32_t>(S.VolcanoPeakCm, 32700));

    // ---- 9. 由最终高度反算海洋权重（与 v5 相同的连续过渡）----
    const std::int32_t OceanT = Clamp01Q16(
        (static_cast<std::int64_t>(SeaLevelCm + CoastFadeCm) - Height) * Q16One / (2 * CoastFadeCm));
    const std::int32_t OceanQ16 = SmoothstepQ16(OceanT);
    const std::int32_t FinalLandQ16 = Q16One - OceanQ16;

    std::int32_t WeightsQ16[BiomeCount]{};
    for (std::size_t K = 0; K < 6; ++K)
    {
        const std::size_t Index = InlandIndices[K];
        WeightsQ16[Index] =
            static_cast<std::int32_t>((static_cast<std::int64_t>(Unit[Index]) * FinalLandQ16) >> 16);
    }
    WeightsQ16[BiomeIndex(Biome::Ocean)] = OceanQ16;
    QuantizeWeights(WeightsQ16, OutWeights);

    OutHeightCm = static_cast<std::int16_t>(Height);

    if (OutArchetype != nullptr)
    {
        // Z1：原型必须和群系权重同源。用混叠前的 CoastQ16/LandQ16 会把「最终高度已在
        // 海平面之上」的海岸混合带判成 Ocean 原型（实测该原型均值 +14 m、biome-match 掉到 65%）。
        std::int32_t ArchetypeWeights[BiomeCount]{};
        for (std::size_t K = 0; K < 6; ++K)
        {
            const std::size_t Index = InlandIndices[K];
            ArchetypeWeights[Index] =
                static_cast<std::int32_t>((static_cast<std::int64_t>(Unit[Index]) * FinalLandQ16) >> 16);
        }
        ArchetypeWeights[BiomeIndex(Biome::Ocean)] = OceanQ16;
        std::size_t Best = 0;
        for (std::size_t Index = 1; Index < BiomeCount; ++Index)
        {
            if (ArchetypeWeights[Index] > ArchetypeWeights[Best])
            {
                Best = Index;
            }
        }
        *OutArchetype = static_cast<TerrainArchetype>(Best);
    }

    if (OutClimate != nullptr)
    {
        *OutClimate = BuildClimate(
            S, Heat, Moisture, OutHeightCm, OceanQ16, MountainMaskQ16, SeaLevelCm);
    }

    if (OutDiagnostics != nullptr)
    {
        OutDiagnostics->RiverCarveCm = static_cast<std::int32_t>(std::lround(ChannelCm));
        OutDiagnostics->LakeCarveCm = 0;
        OutDiagnostics->MountainBlendQ16 = MountainMaskQ16;
        OutDiagnostics->LowlandTerraceQ16 = 0;
        OutDiagnostics->CragCm = 0;
        OutDiagnostics->ErosionResidualCm = static_cast<std::int32_t>(std::lround(ResidualCm));
        OutDiagnostics->ChannelStrengthQ16 = Clamp01Q16(
            static_cast<std::int64_t>(std::lround(ChannelCm)) * Q16One /
            std::max<std::int32_t>(1, S.StreamChannelDepthCm));
    }
}

// ---------------------------------------------------------------------------
// v7：v5 的台地化低地 + S49c「自然台地」（分级立面 / 层理步长调制 / 硬岩平顶 / 立面风化）
//
// v5：台地化低地基面（去波浪化）+ ridged 山脉 + 近似水力侵蚀 + 河谷/海岸/悬崖 + 气候带
//
// 与 v4 的结构差别只有两处，但都改在「高度怎么来」这个根上：
//   1. 大陆 fBm 不再当海拔：它只用于判定海/陆（CoastMacroCm），所以海岸线逐位不变；
//   2. 海拔基面 = SeaLevel + 台地化低地（TerraceQ16）—— 踏面内高度严格常量。
// 山脉/侵蚀/河谷/湖泊/海岸/悬崖/台地量化的代码路径全部保留。
// ---------------------------------------------------------------------------
void TerrainGenerator::EvaluateTileModern(
    std::int64_t WorldTileX,
    std::int64_t WorldTileY,
    std::int16_t& OutHeightCm,
    BiomeWeights& OutWeights,
    TerrainArchetype* OutArchetype,
    FClimate* OutClimate,
    FTerrainDiagnostics* OutDiagnostics) const
{
    const TerrainSettings& S = Settings;
    const std::int32_t SeaLevelCm = S.SeaLevelCm;
    const std::int64_t Xcm = WorldTileX * TileSizeCm;
    const std::int64_t Ycm = WorldTileY * TileSizeCm;

    // ---- 1. domain warp：大尺度改山体走向，小尺度打碎圆包 ----
    const std::int32_t WarpX = Fbm2D(Xcm, Ycm, S.WarpCellCm, S.WarpOctaves, S.Seed, SaltWarpX);
    const std::int32_t WarpY = Fbm2D(Xcm, Ycm, S.WarpCellCm, S.WarpOctaves, S.Seed, SaltWarpY);
    const std::int64_t WarpXcm = (static_cast<std::int64_t>(WarpX) * S.WarpAmplitudeCm) >> 16;
    const std::int64_t WarpYcm = (static_cast<std::int64_t>(WarpY) * S.WarpAmplitudeCm) >> 16;
    // 大陆/温度/湿度/火山省用**未扭曲**坐标：海岸线与火山中心不随域扭曲移动，
    // 旧档与战役出生点的地形包络在 v3 里保持稳定（域扭曲只作用于地形场）。
    const std::int64_t WX = Xcm;
    const std::int64_t WY = Ycm;
    // 造山省（512 m 缓变场）用大尺度扭曲：山体走向被弯曲，不再是各向同性圆包。
    const std::int64_t PROVX = Xcm + WarpXcm;
    const std::int64_t PROVY = Ycm + WarpYcm;
    const std::int64_t DX = Xcm + ((WarpXcm * S.WarpDetailQ16) >> 16); // 细节坐标（丘陵/山脊）
    const std::int64_t DY = Ycm + ((WarpYcm * S.WarpDetailQ16) >> 16);

    // v5：低地专用的**更大尺度**扭曲（2 层、±140 m）。它把台地噪声的格点周期彻底揉碎，
    // 台地边界不再是噪声格子上的规则正弦状轮廓 —— 自相关不再留下周期次峰的关键之一。
    const std::int32_t LowWarpX = Fbm2D(Xcm, Ycm, S.LowWarpCellCm, 2, S.Seed, SaltLowWarpX);
    const std::int32_t LowWarpY = Fbm2D(Xcm, Ycm, S.LowWarpCellCm, 2, S.Seed, SaltLowWarpY);
    const std::int64_t LXcm = Xcm + ((static_cast<std::int64_t>(LowWarpX) * S.LowWarpAmplitudeCm) >> 16);
    const std::int64_t LYcm = Ycm + ((static_cast<std::int64_t>(LowWarpY) * S.LowWarpAmplitudeCm) >> 16);

    // ---- 2. 海/陆分类 + 连续海岸 falloff ----
    // 注意：这里的 CoastMacroCm **只**用于判海/陆，不再参与陆地海拔（v5 的关键改动）。
    // 因此海岸线/滩地位置与 v4 逐位一致，图里的海陆形状不会跟着「去波浪化」变。
    const std::int32_t Continent = Fbm2D(
        WX, WY, S.ContinentCellCm, S.ContinentOctaves, S.Seed, SaltContinent);
    const std::int64_t CoastMacroCm = static_cast<std::int64_t>(SeaLevelCm) + S.BaseHeightCm +
                                      ((static_cast<std::int64_t>(Continent) * S.ContinentAmplitudeCm) >> 16);

    const std::int32_t CoastFadeCm = std::max<std::int32_t>(1, S.CoastFadeCm);
    const std::int32_t CoastT = Clamp01Q16(
        (static_cast<std::int64_t>(SeaLevelCm + CoastFadeCm) - CoastMacroCm) * Q16One / (2 * CoastFadeCm));
    // smoothstep：海岸线两侧是 C1 连续的缓坡，不是硬边。
    const std::int32_t CoastQ16 = SmoothstepQ16(CoastT);
    const std::int32_t LandQ16 = Q16One - CoastQ16;

    // ---- 3. 气候（温/湿/火山省）----
    const std::int32_t Heat = ContrastQ16(
        ToUnitQ16(Fbm2D(
            WX, WY, S.ClimateCellCm, S.ClimateOctaves, S.Seed, SaltTemperature)),
        S.ClimateContrastQ16);
    const std::int32_t Moisture = ContrastQ16(
        ToUnitQ16(Fbm2D(
            WX, WY, S.ClimateCellCm, S.ClimateOctaves, S.Seed, SaltMoisture)),
        S.ClimateContrastQ16);
    // 火山省噪声不扭曲：火山锥/火山口中心与 PoiGenerator 的火山省判定保持一致。
    const std::int32_t Volcanic = ToUnitQ16(
        ValueNoise2D(Xcm, Ycm, S.VolcanoCellCm, S.Seed, SaltVolcanic));
    // v4 湖泊噪声场（与高度凹陷共用）：越低越可能是湖，供 Lake 群系评分使用。
    const std::int32_t LakeUnit = ToUnitQ16(Fbm2D(DX, DY, S.LakeCellCm, 2, S.Seed, SaltLake));

    // ---- 4. 低地基面：台地（踏面内高度严格常量）----
    // 关键设计：**先**把「低地基准 + 台地噪声场」变成一条连续高程曲线，**再**整体台地化。
    // 顺序反过来（先台地化噪声、再乘海岸坡带）会让海岸坡带重新把踏面拉成斜面 ——
    // 而海岸坡带覆盖了大约一半的陆地面积，那才是「低地仍然像波浪」的最后一个大头。
    // 现在台地化作用在最终高程上，所以无论输入坡度多大，踏面内部都是严格常量。
    // v7：低地场从 2 阶加到 3 阶 —— 台面等高线在 60–120 m 尺度上开始起伏，
    // 立面线不再是 200 m 尺度的长弧（「等高线状同心台阶」的观感来源之一）。
    const std::int32_t LowlandSmoothUnit =
        ToUnitQ16(Fbm2D(LXcm, LYcm, S.LowlandCellCm, 3, S.Seed, SaltLowland));
    // 平滑基面高程（给气候/海拔用，不跟着台阶跳变）。
    const std::int32_t ElevSmoothCm =
        S.LowlandBaseCm +
        static_cast<std::int32_t>(
            (static_cast<std::int64_t>(LowlandSmoothUnit) * S.LowlandAmplitudeCm) >> 16);
    // 内陆度：海岸线处 0，向内陆在 InlandRampCm 的大陆场范围内升到 1；
    // 允许负值（下探到 -1）以保持 v4 的「陆架侧基面随大陆场下降」行为。
    const std::int32_t InlandQ16 = ClampToRange(
        (CoastMacroCm - static_cast<std::int64_t>(SeaLevelCm)) * Q16One /
            std::max<std::int32_t>(1, S.InlandRampCm),
        -Q16One, Q16One);
    const std::int32_t ElevRampedCm =
        static_cast<std::int32_t>((static_cast<std::int64_t>(ElevSmoothCm) * InlandQ16) >> 16);
    const std::int32_t MaxElevationCm = std::max<std::int32_t>(
        1, S.LowlandBaseCm + S.LowlandAmplitudeCm);
    const std::int32_t LowlandSmoothCm = ElevRampedCm;

    // ---- 4b. S49c v7：分级台地（层理步长调制 + 硬岩平顶 + 立面风化）----
    // v5 的写法是先归一化到 0..1、再用 TerraceQ16 折成 6 级：踏面严格常量、立面只占
    // 6.25% 的高程空间 → 相邻 1 m 地块之间直接跳一整个台阶（565 cm ≈ 80°），
    // 近看就是 Minecraft 方块台阶。v7 换成 GradeStairCm（分级台阶）：
    //   * 立面把 28% 的高程空间交给 smoothstep，565 cm 的落差摊到 8–15 m 宽的坡上
    //     （≈30–50°），台面照样严格常量；
    //   * 台阶高度被「层理场」（260 m、2 阶）调制到 3.5–11.5 m：同一绝对高程在不同位置
    //     落到不同台级，台面高低错落，边界不再与高程等高线对齐（= 不再同心）；
    //   * 层理场的上饱和区是「厚层硬岩」：台阶恒为基准厚度、台面严格平（真台地平顶）；
    //     其余区域是软岩半量化（台面带缓倾斜）—— 风化岩层的差异侵蚀；
    //   * 立面带叠 ridged 细沟（复用既有 3.2 m 细沟场，零额外采样）：台缘长出冲沟/残丘。
    const std::int32_t StepBaseCm =
        std::max<std::int32_t>(100, MaxElevationCm / std::max<std::int32_t>(1, S.LowlandSteps));
    // v7：3.2 m ridged 细沟场在台地段（4b）与山体细沟段共用同一次采样（零额外开销）。
    const std::int32_t GullyRidgeSame = RidgedFbm2D(DX, DY, S.GullyCellCm, 1, S.Seed, SaltGully);
    std::int32_t TreadUnitQ16 = 0; // 诊断用：0 = 踏面，Q16 = 立面中点
    std::int32_t LowlandCm = ElevRampedCm;
    // 层理场（260 m、2 阶）：低地台地的步长调制与沙漠/火山台地的强度门控共用同一次采样。
    const std::int32_t Strata =
        Fbm2D(LXcm, LYcm, S.TerraceStrataCellCm, 2, S.Seed, SaltStrata);
    const std::int32_t StrataUnit = ToUnitQ16(Strata);
    // 硬岩门控（0 = 软岩，65536 = 厚层硬岩）：硬岩区层厚恒定、台面严格平。
    const std::int32_t HardQ16 = SmoothstepQ16(Clamp01Q16(
        (static_cast<std::int64_t>(StrataUnit) - S.TerraceHardOnsetQ16) * Q16One /
        std::max<std::int32_t>(1, S.TerraceHardRampQ16)));
    if (S.LowlandSteps > 1)
    {
        // 软岩区台阶被层理场调制；硬岩区恒为基准厚度（层厚恒定 → 台面严格平）。
        const std::int32_t ModulatedStepCm = Shaping::ModulateStepCm(
            StepBaseCm, Strata, S.TerraceStepModAmpQ16, S.TerraceStepMinCm, S.TerraceStepMaxCm);
        const std::int32_t StepEffCm = ClampToRange(
            LerpQ16(ModulatedStepCm, StepBaseCm, HardQ16), 1, S.TerraceStepMaxCm);
        // 相位扭曲：±半个台阶，由低地大尺度扭曲场驱动（零额外采样），
        // 让台面边界与绝对高程脱钩，同时不改变低地整体高度分布。
        const std::int64_t PhaseWarpCm = ((static_cast<std::int64_t>(LowWarpX) * StepEffCm) >> 17);
        const std::int64_t PhaseCm =
            static_cast<std::int64_t>(ElevRampedCm) +
            ((PhaseWarpCm * S.TerraceWarpHalfStepQ16) >> 16);
        std::int32_t RiserQ16 = 0;
        const std::int64_t GradedCm =
            Shaping::GradeStairCm(PhaseCm, StepEffCm, S.LowlandTreadQ16, Q16One, &RiserQ16);
        // 立面风化：只在立面中段（4·s·(1-s)）刻 ridged 细沟 → 台缘的冲沟与残丘。
        const std::int64_t RiserDetailCm =
            (static_cast<std::int64_t>(GullyRidgeSame) * S.TerraceRiserDepthCm * RiserQ16) >> 32;
        TreadUnitQ16 = RiserQ16;
        LowlandCm = ClampToRange(GradedCm + RiserDetailCm, -12000, 16000);
    }

    // 陆地海拔基面（台地化）与气候用海拔（平滑）：两者只差台阶那一下。
    const std::int64_t LandBaseCm = static_cast<std::int64_t>(SeaLevelCm) + LowlandCm;
    const std::int64_t ClimateBaseCm = static_cast<std::int64_t>(SeaLevelCm) + LowlandSmoothCm;

    // ---- 5. 共享地形场 ----
    const std::int32_t Slow = Fbm2D(PROVX, PROVY, S.SlowCellCm, 2, S.Seed, SaltSlow);
    const std::int32_t Hills = Fbm2D(DX, DY, S.HillCellCm, 3, S.Seed, SaltHill);
    const std::int32_t Detail = Fbm2D(
        DX, DY, S.DetailCellCm, S.DetailOctaves, S.Seed, SaltDetail);
    const std::int32_t DetailFineCm = std::max<std::int32_t>(0, S.DetailAmplitudeCm / 5);
    // v5 低地纹理：3–8 m 微起伏 + 16–32 m 缓波 + 64–128 m 长缓波。
    // 三档都远低于 5° 坡度阈值，但叠起来足以避免「塑料板」。
    const std::int32_t Micro = Fbm2D(DX, DY, S.MicroCellCm, 2, S.Seed, SaltMicro);
    const std::int32_t Swell = Fbm2D(LXcm, LYcm, S.SwellCellCm, 2, S.Seed, SaltSwell);
    const std::int32_t SwellLong = Fbm2D(LXcm, LYcm, S.SwellLongCellCm, 2, S.Seed, SaltSwellLong);
    const std::int32_t MicroCm = ScaleNoise(Micro, S.MicroAmplitudeCm);
    const std::int32_t SwellCm = ScaleNoise(Swell, S.SwellAmplitudeCm) +
                                 ScaleNoise(SwellLong, S.SwellLongAmplitudeCm);

    // ---- 6. ridged multifractal 山脉 + 造山省掩膜（复用 512 m 缓变场）----
    const std::int32_t MountainField = RidgedMultifractal2D(
        DX, DY, S.MountainCellCm, S.MountainOctaves, S.Seed, SaltMountain, S.MountainSharpQ16);
    const std::int32_t ProvinceUnit = ToUnitQ16(Slow);
    const std::int32_t MountainMask = Clamp01Q16(
        (static_cast<std::int64_t>(ProvinceUnit) - S.MountainOnsetQ16) * Q16One /
        std::max<std::int32_t>(1, S.MountainRampQ16));
    const std::int32_t MountainBlend = Clamp01Q16(MulQ16(MountainMask, Q16One) +
                                                  S.MountainFloorQ16 - MulQ16(S.MountainFloorQ16, MountainMask));
    // 山脉是**增量**（0..amp）：山脊抬高、山脚不变；用 blend 与平原/丘陵平滑混合。
    const std::int32_t MountainCm = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(MountainField) * S.MountainAmplitudeCm * MountainBlend) >> 32);
    // v5：山岩 crag —— 高频 ridged（9 m 格 2 层）只在高山混合权重高的地方出现（blend²
    // 门控），让山脊更嶙峋；山脚/低地几乎完全不受影响（这也是「平原更平」的一部分）。
    const std::int32_t CragField = RidgedMultifractal2D(
        DX, DY, S.CragCellCm, 2, S.Seed, SaltCrag, S.CragSharpQ16);
    const std::int32_t CragGateQ16 = MulQ16(MountainBlend, MountainBlend);
    const std::int32_t CragCm = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(CragField) * S.CragDepthCm * CragGateQ16) >> 32);

    // ---- 6. 近似水力侵蚀：5 点十字采样 + 3 次坡度限制/沉积 ----
    // 窗口取「山体高度场」本身（2 层 ridged multifractal × MountainAmplitudeCm），
    // 十字 5 个真值（中心 + 四邻），四个角取相邻边中点均值。
    // 这样迭代残差与真实地形（山脊/沟谷）同源：山脊被削、谷底沉积，而不是独立噪声。
    FReliefWindow Window;
    constexpr int CrossX[5] = {0, 1, -1, 0, 0};
    constexpr int CrossY[5] = {0, 0, 0, -1, 1};
    for (int K = 0; K < 5; ++K)
    {
        const std::int32_t RidgeNoise = RidgedMultifractal2D(
            DX + CrossX[K] * TileSizeCm, DY + CrossY[K] * TileSizeCm, S.MountainCellCm, 2, S.Seed,
            SaltMountain, S.MountainSharpQ16);
        Window.Cm[(CrossY[K] + 1) * 3 + (CrossX[K] + 1)] = ScaleNoise(RidgeNoise, S.MountainAmplitudeCm);
    }
    Window.Cm[0] = (Window.Cm[1] + Window.Cm[3]) / 2;
    Window.Cm[2] = (Window.Cm[1] + Window.Cm[5]) / 2;
    Window.Cm[6] = (Window.Cm[3] + Window.Cm[7]) / 2;
    Window.Cm[8] = (Window.Cm[5] + Window.Cm[7]) / 2;
    const std::int32_t ErosionResidualCm = RelaxRelief(Window, S);

    // 窗口内的局部坡度（cm/格）与「谷底程度」，细沟 / 悬崖 / 河道都用它。
    const std::int32_t GradXCm = (Window.Cm[5] - Window.Cm[3]) / 2;
    const std::int32_t GradYCm = (Window.Cm[7] - Window.Cm[1]) / 2;
    const std::int32_t SlopeCmPerTile = FastMagnitude(GradXCm, GradYCm);
    const std::int32_t SlopeQ16 = Clamp01Q16(
        static_cast<std::int64_t>(SlopeCmPerTile) * Q16One /
        std::max<std::int32_t>(1, S.SlopeNormalizeCmPerTile));

    // 细沟：坡度门控的 3 m ridged 线，刻出山坡上的沟壑。
    // （v7：这个 3.2 m ridged 场在低地台地段（4b）就已经算好，这里直接复用。）
    const std::int32_t& GullyRidge = GullyRidgeSame;
    const std::int32_t GullyGate = SmoothstepQ16(Clamp01Q16(
        (static_cast<std::int64_t>(SlopeQ16) - S.GullySlopeOnsetQ16) * Q16One /
        std::max<std::int32_t>(1, Q16One - S.GullySlopeOnsetQ16)));
    std::int32_t GullyRidge2 = MulQ16(GullyRidge, GullyRidge);
    GullyRidge2 = MulQ16(GullyRidge2, GullyRidge);
    const std::int32_t GullyCm = static_cast<std::int32_t>(
        (static_cast<std::int64_t>(GullyRidge2) * S.GullyDepthCm * GullyGate *
         MountainBlend) >>
        48);

    // ---- 7. 陆地群系权重（含海拔降温的温度）----
    // v5：海拔改用「台地化基面 + 山体」的真实高程（ClimateBaseCm 是平滑基面，
    // 不跟着台阶跳变，避免群系边界沿立面出现条带）。把山体计入海拔是必要的：
    // 否则 70 m 的山峰与 30 m 的台地拿到同一个「海拔」，高山/火山群体会被削弱。
    const std::int64_t ClimateElevationCm =
        ClimateBaseCm +
        ((static_cast<std::int64_t>(MountainCm + CragCm) * S.ClimateMountainScaleQ16) >> 16);
    const std::int32_t AltitudeForClimate = Clamp01Q16(
        (ClimateElevationCm - (SeaLevelCm + MountainStartCm)) * Q16One /
        (AltitudeCoolFullCm - MountainStartCm));
    // 岩石度（v5）：只由「山体增量」决定 —— 低地永远是 0，山顶接近 1。
    // v4 用的是大陆场海拔，低地也会被算成露岩，v5 改成真正的山上才有岩石。
    const std::int32_t RockQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(MountainCm) + CragCm) * Q16One /
        std::max<std::int32_t>(1, S.AlpineRockFullCm));
    const std::int32_t AltitudeCool = MulQ16(AltitudeForClimate, AltitudeCoolMaxQ16);
    const std::int32_t TemperatureLand = Clamp01Q16(static_cast<std::int64_t>(Heat) - AltitudeCool);
    LandScores Scores = ComputeLandScoresV3(
        S,
        static_cast<std::int32_t>(LandBaseCm),
        TemperatureLand,
        Moisture,
        Volcanic,
        AltitudeForClimate,
        MountainMask,
        LakeUnit,
        SeaLevelCm,
        RockQ16);
    std::int32_t Unit[BiomeCount]{};
    NormalizeLandWeights(Scores, Unit);

    // ---- 8. 6 个原型高度；按权重三次方混合 ----
    std::int64_t LandHeight = 0;
    // 诊断用：河道/湖泊刻蚀量（LandQ16 == 0 时保持 0）。
    std::int32_t RiverCarveOut = 0;
    std::int32_t LakeCarveOut = 0;
    if (LandQ16 > 0)
    {
        const std::int32_t Dunes = RidgedFbm2D(DX, DY, S.DuneCellCm, 2, S.Seed, SaltDune);
        const std::int32_t PlateauUnit =
            ToUnitQ16(Fbm2D(DX, DY, S.PlateauCellCm, 2, S.Seed, SaltPlateau));

        // v5 低地造型：基面已经是台地（踏面严格平），这里只叠**低幅度**分量。
        // v4 的 PlainsOffset 是 `250 + Slow*350 + Hills*520 + Detail*120`（±10 m，48 m 格），
        // 与大陆 fBm 的 ±26 m 叠在一起就是「沙丘/波浪」；v5 把振幅压到「5° 打不过」的量级。
        const std::int32_t PlainsOffset = 60 + MicroCm + SwellCm;
        // 森林比平原高、比沙漠低（world.archetype_distribution 的平均高度序：
        // Volcano > Desert > Forest > Plains > Ocean 是既有契约，必须保持）。
        const std::int32_t ForestOffset = 800 + ScaleNoise(Slow, 200) +
                                          ScaleNoise(Hills, S.HillsAmplitudeCm) + MicroCm + SwellCm;
        const std::int32_t PlateauQ16 = Clamp01Q16(
            (static_cast<std::int64_t>(PlateauUnit) - PlateauOnsetQ16) * Q16One / PlateauRampQ16);
        const std::int32_t DesertOffset = 350 + ScaleNoise(Slow, 400) + ScaleNoise(Dunes, 1350) +
                                          ScaleNoise(Detail, DetailFineCm) +
                                          static_cast<std::int32_t>(
                                              (static_cast<std::int64_t>(PlateauQ16) * PlateauLiftCm) >> 16);

        std::int32_t VolcanoOffset = 2000 + ScaleNoise(Slow, 600) +
                                     ScaleNoise(MountainField, 5500) +
                                     ScaleNoise(Dunes, 300);
        if (Unit[BiomeIndex(Biome::Volcano)] > 0)
        {
            std::int32_t StrengthQ16 = 0;
            const std::int64_t DistanceCm =
                NearestVolcanoDistanceCm(Xcm, Ycm, S, StrengthQ16);
            const std::int64_t RadiusCm =
                VolcanoRadiusMinCm + (static_cast<std::int64_t>(StrengthQ16) * VolcanoRadiusRangeCm >> 16);
            if (DistanceCm < RadiusCm)
            {
                const std::int32_t ConeQ16 = Clamp01Q16(
                    (RadiusCm - DistanceCm) * Q16One / std::max<std::int64_t>(1, RadiusCm));
                const std::int32_t ConeShapedQ16 = MulQ16(ConeQ16, ConeQ16);
                VolcanoOffset += static_cast<std::int32_t>(
                    (static_cast<std::int64_t>(ConeShapedQ16) * VolcanoConeAmpCm) >> 16);
                const std::int64_t CraterRadiusCm = std::max<std::int64_t>(1, RadiusCm / 3);
                if (DistanceCm < CraterRadiusCm)
                {
                    const std::int32_t BowlQ16 = Clamp01Q16(
                        (CraterRadiusCm - DistanceCm) * Q16One / CraterRadiusCm);
                    VolcanoOffset -= static_cast<std::int32_t>(
                        (static_cast<std::int64_t>(BowlQ16) * VolcanoCraterDepthCm) >> 16);
                }
            }
        }

        // v4 Alpine：高海拔露岩山脊（继承山体高度 + 噪声）。
        const std::int32_t AlpineOffset = 900 + ScaleNoise(MountainField, 4200) +
                                          ScaleNoise(Slow, 700);
        // v4 Lake：内陆静水盆地原型（低于周边陆地，凹陷由 LakeAmount 二次施加）。
        const std::int32_t LakeOffset = -260 + ScaleNoise(Dunes, 240);

        // 6 个原型索引与群系索引一致（Ocean=4 居中，Alpine=5 / Lake=6 在末尾）。
        static constexpr std::size_t InlandIndices[6] = {
            BiomeIndex(Biome::Plains), BiomeIndex(Biome::Forest), BiomeIndex(Biome::Desert),
            BiomeIndex(Biome::Volcano), BiomeIndex(Biome::Alpine), BiomeIndex(Biome::Lake)};
        const std::int32_t Offsets[6] = {PlainsOffset, ForestOffset, DesertOffset, VolcanoOffset,
                                         AlpineOffset, LakeOffset};
        std::int32_t BlendWeight[6]{};
        std::int64_t BlendSum = 0;
        for (std::size_t K = 0; K < 6; ++K)
        {
            const std::int32_t W = Unit[InlandIndices[K]];
            BlendWeight[K] = MulQ16(MulQ16(W, W), W);
            BlendSum += BlendWeight[K];
        }
        if (BlendSum <= 0)
        {
            for (std::size_t K = 0; K < 6; ++K)
            {
                BlendWeight[K] = Unit[InlandIndices[K]];
                BlendSum += BlendWeight[K];
            }
        }
        for (std::size_t K = 0; K < 6; ++K)
        {
            if (BlendWeight[K] == 0)
            {
                continue;
            }
            const std::size_t Index = InlandIndices[K];
            const std::int64_t BaseCm =
                (Index == BiomeIndex(Biome::Volcano))
                    ? ((LandBaseCm * 55) / 100 + Offsets[K])
                    : (LandBaseCm + Offsets[K]);
            LandHeight += static_cast<std::int64_t>(BlendWeight[K]) * BaseCm;
        }
        LandHeight /= BlendSum;

        // ---- 8a/8b. 山脊 + 山岩 crag + 侵蚀残差 + 细沟 ----
        // v5：整块山体增量再按 LandQ16 门控一次。原因是高度按
        //   Height = CoastQ16*Ocean + LandQ16*LandHeight
        // 混合，v4 里 LandHeight 本身就是大陆场（海岸处≈0），所以山体增量对海面高度的影响
        // 很小；v5 的基面与大陆场解耦后，如果不再门控，海岸边的造山省会把海底抬出水面
        // （「海洋原型却在水面之上」的地块）。门控后山体只长在真正的陆地上。
        const std::int32_t ErosionGate =
            MountainErosionGateFloorQ16 + MulQ16(MountainBlend, Q16One - MountainErosionGateFloorQ16);
        const std::int32_t ErosionCm = static_cast<std::int32_t>(
            (static_cast<std::int64_t>(ErosionResidualCm) * S.ErosionStrengthQ16 * ErosionGate) >> 32);
        const std::int32_t MountainTotalCm = MountainCm + CragCm + ErosionCm - GullyCm;
        LandHeight += static_cast<std::int64_t>(MountainTotalCm) * LandQ16 >> 16;
        RiverCarveOut = 0;
        LakeCarveOut = 0;

        // ---- 8c. 河谷：河道沿最低势能线刻槽，河床/河岸宽度渐变 ----
        const std::int32_t GradLength = std::max<std::int32_t>(1, FastMagnitude(GradXCm, GradYCm));
        // 沿下坡方向（-梯度）偏移采样坐标 → 河道场的高值线落进谷底。
        const std::int64_t PushX = static_cast<std::int64_t>(GradXCm) * S.RiverPushCm / GradLength;
        const std::int64_t PushY = static_cast<std::int64_t>(GradYCm) * S.RiverPushCm / GradLength;
        const std::int32_t RiverUnit = RidgedFbm2D(
            DX - PushX, DY - PushY, S.RiverCellCm, 2, S.Seed, SaltRiver);

        // 平缓处河床更宽（宽度渐变）：坡度 0..4×limit 从宽到窄。
        const std::int32_t FlatQ16 = Q16One - SlopeQ16;
        const std::int32_t BankWidth = Clamp01Q16(
            static_cast<std::int64_t>(S.RiverBankWidthQ16) + MulQ16(FlatQ16, S.RiverWidenQ16));
        const std::int32_t BedHalf = Clamp01Q16(
            static_cast<std::int64_t>(S.RiverBedHalfWidthQ16) * (Q16One + S.RiverWidenQ16) / Q16One);
        const std::int32_t RiverThreshold = Q16One - BankWidth;
        const std::int32_t RiverDepthQ16 = RiverUnit - RiverThreshold;
        if (RiverDepthQ16 > 0)
        {
            std::int32_t RiverT = Clamp01Q16(
                static_cast<std::int64_t>(RiverDepthQ16) * Q16One / std::max<std::int32_t>(1, BankWidth));
            if (RiverValleySmooth != 0)
            {
                RiverT = SmoothstepQ16(RiverT);
            }
            // 谷底：t 超过 (1-BedHalf) 之后是平底，深度封顶 → 河床有宽度。
            const std::int32_t BedT = Clamp01Q16(
                static_cast<std::int64_t>(RiverT - (Q16One - BedHalf)) * Q16One /
                std::max<std::int32_t>(1, BedHalf));
            const std::int32_t Profile = LerpQ16(RiverT, Q16One, BedT);
            const std::int64_t Carve = static_cast<std::int64_t>(S.RiverValleyDepthCm) * Profile * LandQ16 >> 32;
            LandHeight -= Carve;
            RiverCarveOut = static_cast<std::int32_t>(Carve);
        }

        // v4 湖泊凹陷：LakeUnit 已在气候场处统一计算，与 Lake 群系评分共用同一噪声。
        const std::int32_t LakeAmount = Clamp01Q16(
            (static_cast<std::int64_t>(LakeUnitOnsetQ16) - LakeUnit) * Q16One / LakeUnitRampQ16);
        const std::int64_t LakeCarve =
            static_cast<std::int64_t>(S.LakeDepthCm) * LakeAmount * LandQ16 >> 32;
        LandHeight -= LakeCarve;
        LakeCarveOut = static_cast<std::int32_t>(LakeCarve);
    }

    // ---- 9. 海洋原型：离岸越远越深，近岸是大陆架 ----
    // v5：海底起伏减半（v4 的 ±1150 cm 低频让整个海底也不平，占掉了全图 17% 的平坦度；
    // 深海本来就该是平缓的沉积平原）。
    const std::int32_t ShelfQ16 = SmoothstepQ16(CoastQ16);
    const std::int64_t OceanHeight =
        -350 - ((static_cast<std::int64_t>(ShelfQ16) * 2650) >> 16) + ScaleNoise(Slow, 300) +
        ScaleNoise(Hills, 150) + ScaleNoise(Detail, 100);

    std::int64_t Height = (static_cast<std::int64_t>(CoastQ16) * OceanHeight +
                           static_cast<std::int64_t>(LandQ16) * LandHeight) >>
                          16;

    // ---- 10. 悬崖带：陡坡处 4 m 陡坎（S24 网格平滑后仍是可读的台阶）----
    if (MountainMask > 0)
    {
        const std::int32_t CliffQ16 = SmoothstepQ16(Clamp01Q16(
            (static_cast<std::int64_t>(SlopeCmPerTile) - S.CliffSlopeOnsetCmPerTile) * Q16One /
            std::max<std::int32_t>(1, S.CliffSlopeRampCmPerTile)));
        const std::int32_t CliffBlend =
            MulQ16(MulQ16(CliffQ16, MountainMask), S.CliffStrengthQ16);
        if (CliffBlend > 0)
        {
            // v7：分级陡坎（立面摊到 (1-Tread) 的高程空间上），不再一格跳 4 m
            //（山体上另一种方块台阶）。
            const std::int32_t Step = std::max<std::int32_t>(1, S.CliffStepCm);
            Height = static_cast<std::int32_t>(
                Shaping::GradeStairCm(Height, Step, S.TerraceStairTreadQ16, CliffBlend));
        }
    }

    // ---- 11. 滩地：海平面 ±2.2 m 压平（连续海岸线，不再硬边）----
    {
        const std::int32_t BeachRange = std::max<std::int32_t>(1, S.BeachRangeCm);
        const std::int32_t SeaDistance = static_cast<std::int32_t>(Height) - SeaLevelCm;
        const std::int32_t Distance = SeaDistance < 0 ? -SeaDistance : SeaDistance;
        if (Distance < BeachRange)
        {
            const std::int32_t BeachT = Clamp01Q16(
                static_cast<std::int64_t>(BeachRange - Distance) * Q16One / BeachRange);
            const std::int32_t Flatten = MulQ16(SmoothstepQ16(BeachT), S.BeachFlattenQ16);
            const std::int32_t FlatHeight = SeaLevelCm + static_cast<std::int32_t>(
                (static_cast<std::int64_t>(SeaDistance) * 12000) >> 16);
            Height = LerpQ16(static_cast<std::int32_t>(Height), FlatHeight, Flatten);
        }
    }

    // ---- 12. 台地量化：沙漠 5 m / 火山 6 m 台阶（最后一步，保证严格是台阶整倍数）----
    // v4：6 内陆群系归一化后，Alpine/Lake 分走权重会稀释台地信号。用「在四个原始陆地
    // 群系中的占比」还原，分母剔除 Alpine/Lake；LegacyV2 这两项恒 0，逐位保持兼容。
    const std::int32_t TerraceBaseQ16 =
        Unit[BiomeIndex(Biome::Desert)] + Unit[BiomeIndex(Biome::Volcano)];
    const std::int32_t ClassicLandQ16 =
        Q16One - Unit[BiomeIndex(Biome::Alpine)] - Unit[BiomeIndex(Biome::Lake)];
    const std::int32_t TerraceRawQ16 = ClassicLandQ16 > 0
        ? static_cast<std::int32_t>(
              (static_cast<std::int64_t>(TerraceBaseQ16) * Q16One) / ClassicLandQ16)
        : TerraceBaseQ16;
    if (TerraceRawQ16 > 0)
    {
        std::int32_t TerraceQ16 = Clamp01Q16(
            (static_cast<std::int64_t>(TerraceRawQ16) - TerraceEnterQ16) * Q16One /
            (TerraceFullQ16 - TerraceEnterQ16));
        // 坡度锐化：山脊越强，量化越早介入（台地边缘从缓坡变陡崖）。
        TerraceQ16 = Clamp01Q16(
            (static_cast<std::int64_t>(TerraceQ16) * (Q16One + (MountainField >> 1))) >> 16);
        if (TerraceQ16 > 0)
        {
            const std::int32_t StepCm =
                Unit[BiomeIndex(Biome::Desert)] >= Unit[BiomeIndex(Biome::Volcano)]
                    ? S.DesertTerraceStepCm
                    : S.VolcanoTerraceStepCm;
            // v7：沙漠/火山台地也改成分级台阶 + 部分强度。旧写法是硬量化的整倍数
            //（5–6 m 一跳）：实测它就是坡度 p99（≈77°）的尾部来源，也是「方块感」的
            //另一半。分级后立面摊到 10–20 m 宽（≈25–45°），并保留 25% 的原地形坡度，
            //踏面不再是「整片严格常量」。
            // v7 陡坡回退（S49c 目标 4）：山体混合权重高的地方**不做台地化**，
            // 让山脊保留自然起伏 —— 台阶只长在「本来是缓坡」的沙漠/火山台地上。
            // 硬岩区满强度（踏面严格平），软岩区半强度（台面带缓倾斜）：
            // 两者的面积比由硬岩门控决定 → 「邻居逐位相等」落在自然量级，而不是二选一。
            const std::int32_t RockStrength = LerpQ16(
                S.TerraceStairSoftStrengthQ16, S.TerraceStairStrengthQ16, HardQ16);
            const std::int32_t StairStrength =
                MulQ16(TerraceQ16, MulQ16(RockStrength, Q16One - MountainBlend));
            Height = static_cast<std::int32_t>(
                Shaping::GradeStairCm(Height, StepCm, S.TerraceStairTreadQ16, StairStrength));
        }
    }

    Height = ClampToRange(Height, -32000, S.VolcanoPeakCm);

    // ---- 13. 由最终高度反算海洋权重（smoothstep 连续过渡）----
    const std::int32_t OceanT = Clamp01Q16(
        (static_cast<std::int64_t>(SeaLevelCm + CoastFadeCm) - Height) * Q16One / (2 * CoastFadeCm));
    const std::int32_t OceanQ16 = SmoothstepQ16(OceanT);
    const std::int32_t FinalLandQ16 = Q16One - OceanQ16;

    std::int32_t WeightsQ16[BiomeCount]{};
    {
        static constexpr std::size_t InlandIndices[6] = {
            BiomeIndex(Biome::Plains), BiomeIndex(Biome::Forest), BiomeIndex(Biome::Desert),
            BiomeIndex(Biome::Volcano), BiomeIndex(Biome::Alpine), BiomeIndex(Biome::Lake)};
        for (std::size_t K = 0; K < 6; ++K)
        {
            const std::size_t Index = InlandIndices[K];
            WeightsQ16[Index] =
                static_cast<std::int32_t>((static_cast<std::int64_t>(Unit[Index]) * FinalLandQ16) >> 16);
        }
    }
    WeightsQ16[BiomeIndex(Biome::Ocean)] = OceanQ16;
    QuantizeWeights(WeightsQ16, OutWeights);

    OutHeightCm = static_cast<std::int16_t>(Height);

    if (OutArchetype != nullptr)
    {
        std::int32_t ArchetypeWeights[BiomeCount]{};
        static constexpr std::size_t InlandIndices[6] = {
            BiomeIndex(Biome::Plains), BiomeIndex(Biome::Forest), BiomeIndex(Biome::Desert),
            BiomeIndex(Biome::Volcano), BiomeIndex(Biome::Alpine), BiomeIndex(Biome::Lake)};
        for (std::size_t K = 0; K < 6; ++K)
        {
            const std::size_t Index = InlandIndices[K];
            ArchetypeWeights[Index] =
                static_cast<std::int32_t>((static_cast<std::int64_t>(Unit[Index]) * LandQ16) >> 16);
        }
        ArchetypeWeights[BiomeIndex(Biome::Ocean)] = CoastQ16;
        std::size_t Best = 0;
        for (std::size_t Index = 1; Index < BiomeCount; ++Index)
        {
            if (ArchetypeWeights[Index] > ArchetypeWeights[Best])
            {
                Best = Index;
            }
        }
        *OutArchetype = static_cast<TerrainArchetype>(Best);
    }

    if (OutClimate != nullptr)
    {
        const FClimate Climate = BuildClimate(
            S, Heat, Moisture, OutHeightCm, OceanQ16, MountainMask, SeaLevelCm);
        *OutClimate = Climate;
    }

    if (OutDiagnostics != nullptr)
    {
        OutDiagnostics->RiverCarveCm = RiverCarveOut;
        OutDiagnostics->LakeCarveCm = LakeCarveOut;
        OutDiagnostics->MountainBlendQ16 = MountainBlend;
        OutDiagnostics->LowlandTerraceQ16 = TreadUnitQ16;
        OutDiagnostics->CragCm = CragCm;
    }
}

FTerrainDiagnostics TerrainGenerator::SampleDiagnostics(
    std::int64_t WorldTileX, std::int64_t WorldTileY) const
{
    FTerrainDiagnostics Diagnostics;
    if (Settings.Algorithm == TerrainAlgorithm::LegacyV2)
    {
        return Diagnostics; // v2 路径没有 v5 特征（也没有台地/嶙峋概念）。
    }
    std::int16_t IgnoredHeight = 0;
    BiomeWeights IgnoredWeights{};
    if (Settings.Algorithm == TerrainAlgorithm::ErodedV6)
    {
        EvaluateTileErodedV6(
            WorldTileX, WorldTileY, IgnoredHeight, IgnoredWeights, nullptr, nullptr, &Diagnostics);
        return Diagnostics;
    }
    EvaluateTileModern(
        WorldTileX, WorldTileY, IgnoredHeight, IgnoredWeights, nullptr, nullptr, &Diagnostics);
    return Diagnostics;
}

// ---------------------------------------------------------------------------
// LegacyV2：S2.1 的原始生成路径（A/B 控制实验 + v2 迁移回归，逐位复现 v2 数据）
// ---------------------------------------------------------------------------
void TerrainGenerator::EvaluateTileLegacyV2(
    std::int64_t WorldTileX,
    std::int64_t WorldTileY,
    std::int16_t& OutHeightCm,
    BiomeWeights& OutWeights,
    TerrainArchetype* OutArchetype,
    FClimate* OutClimate) const
{
    const TerrainSettings& S = Settings;
    const std::int64_t Xcm = WorldTileX * TileSizeCm;
    const std::int64_t Ycm = WorldTileY * TileSizeCm;

    // ---- 1. 宏观高程：只决定陆地/海洋与山体海拔因子 ----
    const std::int32_t Continent = Fbm2D(
        Xcm, Ycm, S.ContinentCellCm, S.ContinentOctaves, S.Seed, SaltContinent);
    const std::int64_t MacroCm =
        static_cast<std::int64_t>(S.SeaLevelCm) + S.BaseHeightCm +
        ((static_cast<std::int64_t>(Continent) * S.ContinentAmplitudeCm) >> 16);

    const std::int32_t OceanFadeCm = std::max<std::int32_t>(1, S.OceanFadeCm);
    const std::int32_t SeaLevelCm = S.SeaLevelCm;
    const std::int32_t CoastQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(SeaLevelCm + OceanFadeCm) - MacroCm) * Q16One / (2 * OceanFadeCm));
    const std::int32_t LandQ16 = Q16One - CoastQ16;

    // ---- 2. 气候：温度/湿度/火山省 ----
    const std::int32_t Heat = ContrastQ16(
        ToUnitQ16(Fbm2D(
            Xcm, Ycm, S.ClimateCellCm, S.ClimateOctaves, S.Seed, SaltTemperature)),
        S.ClimateContrastQ16);
    const std::int32_t Moisture = ContrastQ16(
        ToUnitQ16(Fbm2D(
            Xcm, Ycm, S.ClimateCellCm, S.ClimateOctaves, S.Seed, SaltMoisture)),
        S.ClimateContrastQ16);
    const std::int32_t Volcanic = ToUnitQ16(
        ValueNoise2D(Xcm, Ycm, S.VolcanoCellCm, S.Seed, SaltVolcanic));

    // ---- 3. 共享地形场 ----
    const std::int32_t Slow = Fbm2D(Xcm, Ycm, S.SlowCellCm, 2, S.Seed, SaltSlow);
    const std::int32_t Hills = Fbm2D(Xcm, Ycm, S.HillCellCm, 3, S.Seed, SaltHill);
    const std::int32_t Detail =
        Fbm2D(Xcm, Ycm, S.DetailCellCm, S.DetailOctaves, S.Seed, SaltDetail);
    const std::int32_t DetailFineCm = std::max<std::int32_t>(0, S.DetailAmplitudeCm / 5);
    std::int32_t Ridge = 0;

    // ---- 4. 陆地群系权重 ----
    const LandScores Scores = ComputeLandScores(
        static_cast<std::int32_t>(MacroCm), Heat, Moisture, Volcanic, SeaLevelCm);
    std::int32_t Unit[BiomeCount]{};
    NormalizeLandWeights(Scores, Unit);

    // ---- 5. 5 个原型的高度；按权重混合 ----
    std::int64_t LandHeight = 0;
    std::int32_t MountainMask = 0;
    if (LandQ16 > 0)
    {
        Ridge = RidgedFbm2D(Xcm, Ycm, S.RidgeCellCm, 3, S.Seed, SaltRidge);
        const std::int32_t Dunes = RidgedFbm2D(Xcm, Ycm, S.DuneCellCm, 2, S.Seed, SaltDune);
        const std::int32_t PlateauUnit =
            ToUnitQ16(Fbm2D(Xcm, Ycm, S.PlateauCellCm, 2, S.Seed, SaltPlateau));

        const std::int32_t PlainsOffset =
            250 + ScaleNoise(Slow, 350) + ScaleNoise(Hills, 520) + ScaleNoise(Detail, DetailFineCm);
        const std::int32_t ForestOffset =
            500 + ScaleNoise(Slow, 500) + ScaleNoise(Hills, 1250) + ScaleNoise(Ridge, 700);
        const std::int32_t PlateauQ16 = Clamp01Q16(
            (static_cast<std::int64_t>(PlateauUnit) - PlateauOnsetQ16) * Q16One / PlateauRampQ16);
        const std::int32_t DesertOffset = 350 + ScaleNoise(Slow, 400) + ScaleNoise(Dunes, 1350) +
                                          ScaleNoise(Detail, DetailFineCm) +
                                          static_cast<std::int32_t>(
                                              (static_cast<std::int64_t>(PlateauQ16) * PlateauLiftCm) >> 16);

        std::int32_t VolcanoOffset = 2000 + ScaleNoise(Slow, 600) + ScaleNoise(Ridge, 5500) +
                                     ScaleNoise(Dunes, 300);
        if (Unit[BiomeIndex(Biome::Volcano)] > 0)
        {
            std::int32_t StrengthQ16 = 0;
            const std::int64_t DistanceCm =
                NearestVolcanoDistanceCm(Xcm, Ycm, S, StrengthQ16);
            const std::int64_t RadiusCm =
                VolcanoRadiusMinCm + (static_cast<std::int64_t>(StrengthQ16) * VolcanoRadiusRangeCm >> 16);
            if (DistanceCm < RadiusCm)
            {
                const std::int32_t ConeQ16 = Clamp01Q16(
                    (RadiusCm - DistanceCm) * Q16One / std::max<std::int64_t>(1, RadiusCm));
                const std::int32_t ConeShapedQ16 = MulQ16(ConeQ16, ConeQ16);
                VolcanoOffset += static_cast<std::int32_t>(
                    (static_cast<std::int64_t>(ConeShapedQ16) * VolcanoConeAmpCm) >> 16);
                const std::int64_t CraterRadiusCm = std::max<std::int64_t>(1, RadiusCm / 3);
                if (DistanceCm < CraterRadiusCm)
                {
                    const std::int32_t BowlQ16 = Clamp01Q16(
                        (CraterRadiusCm - DistanceCm) * Q16One / CraterRadiusCm);
                    VolcanoOffset -= static_cast<std::int32_t>(
                        (static_cast<std::int64_t>(BowlQ16) * VolcanoCraterDepthCm) >> 16);
                }
            }
        }

        const std::int32_t Offsets[4] = {PlainsOffset, ForestOffset, DesertOffset, VolcanoOffset};
        std::int32_t BlendWeight[4]{};
        std::int64_t BlendSum = 0;
        for (std::size_t Index = 0; Index < 4; ++Index)
        {
            BlendWeight[Index] = MulQ16(MulQ16(Unit[Index], Unit[Index]), Unit[Index]);
            BlendSum += BlendWeight[Index];
        }
        if (BlendSum <= 0)
        {
            for (std::size_t Index = 0; Index < 4; ++Index)
            {
                BlendWeight[Index] = Unit[Index];
                BlendSum += Unit[Index];
            }
        }
        for (std::size_t Index = 0; Index < 4; ++Index)
        {
            if (BlendWeight[Index] == 0)
            {
                continue;
            }
            const std::int64_t ArchetypeHeight =
                (Index == BiomeIndex(Biome::Volcano))
                    ? ((MacroCm * 55) / 100 + Offsets[Index])
                    : (MacroCm + Offsets[Index]);
            LandHeight += static_cast<std::int64_t>(BlendWeight[Index]) * ArchetypeHeight;
        }
        LandHeight /= BlendSum;

        const std::int32_t RiverUnit =
            RidgedFbm2D(Xcm, Ycm, S.RiverCellCm, 2, S.Seed, SaltRiver);
        const std::int32_t RiverThreshold = S.RiverHalfWidthQ16;
        const std::int32_t RiverDepthQ16 = RiverUnit - (Q16One - RiverThreshold);
        if (RiverDepthQ16 > 0)
        {
            const std::int32_t RiverAmount = Clamp01Q16(
                static_cast<std::int64_t>(RiverDepthQ16) * Q16One / RiverThreshold);
            LandHeight -= static_cast<std::int64_t>(S.RiverDepthCm) * RiverAmount * LandQ16 >>
                          (16 + 16);
        }

        const std::int32_t LakeUnit = ToUnitQ16(Fbm2D(
            Xcm, Ycm, S.LakeCellCm, 2, S.Seed, SaltLake));
        const std::int32_t LakeAmount = Clamp01Q16(
            (static_cast<std::int64_t>(LakeUnitOnsetQ16) - LakeUnit) * Q16One / LakeUnitRampQ16);
        LandHeight -= static_cast<std::int64_t>(S.LakeDepthCm) * LakeAmount * LandQ16 >> (16 + 16);
    }

    // ---- 6. 海洋原型 ----
    const std::int32_t ShelfQ16 = SmoothstepQ16(CoastQ16);
    const std::int64_t OceanHeight =
        -350 - ((static_cast<std::int64_t>(ShelfQ16) * 2650) >> 16) + ScaleNoise(Slow, 600) +
        ScaleNoise(Hills, 350) + ScaleNoise(Detail, 200);

    std::int64_t Height = (static_cast<std::int64_t>(CoastQ16) * OceanHeight +
                           static_cast<std::int64_t>(LandQ16) * LandHeight) >>
                          16;

    // ---- 7. 台地量化 ----
    const std::int32_t TerraceRawQ16 =
        Unit[BiomeIndex(Biome::Desert)] + Unit[BiomeIndex(Biome::Volcano)];
    if (TerraceRawQ16 > 0)
    {
        std::int32_t TerraceQ16 = Clamp01Q16(
            (static_cast<std::int64_t>(TerraceRawQ16) - TerraceEnterQ16) * Q16One /
            (TerraceFullQ16 - TerraceEnterQ16));
        TerraceQ16 = Clamp01Q16(
            (static_cast<std::int64_t>(TerraceQ16) * (Q16One + (Ridge >> 1))) >> 16);
        if (TerraceQ16 > 0)
        {
            const std::int32_t StepCm =
                Unit[BiomeIndex(Biome::Desert)] >= Unit[BiomeIndex(Biome::Volcano)]
                    ? S.DesertTerraceStepCm
                    : S.VolcanoTerraceStepCm;
            const std::int64_t Quantized = FloorDiv(Height, StepCm) * StepCm;
            Height = LerpQ16(
                static_cast<std::int32_t>(Height), static_cast<std::int32_t>(Quantized), TerraceQ16);
        }
    }

    Height = ClampToRange(Height, -32000, S.VolcanoPeakCm);

    // ---- 8. 由最终高度反算海洋权重 ----
    const std::int32_t OceanQ16 = Clamp01Q16(
        (static_cast<std::int64_t>(SeaLevelCm + OceanFadeCm) - Height) * Q16One / (2 * OceanFadeCm));
    const std::int32_t FinalLandQ16 = Q16One - OceanQ16;

    std::int32_t WeightsQ16[BiomeCount]{};
    for (std::size_t Index = 0; Index < 4; ++Index)
    {
        WeightsQ16[Index] =
            static_cast<std::int32_t>((static_cast<std::int64_t>(Unit[Index]) * FinalLandQ16) >> 16);
    }
    WeightsQ16[BiomeIndex(Biome::Ocean)] = OceanQ16;
    QuantizeWeights(WeightsQ16, OutWeights);

    OutHeightCm = static_cast<std::int16_t>(Height);

    if (OutArchetype != nullptr)
    {
        std::int32_t ArchetypeWeights[BiomeCount]{};
        for (std::size_t Index = 0; Index < 4; ++Index)
        {
            ArchetypeWeights[Index] =
                static_cast<std::int32_t>((static_cast<std::int64_t>(Unit[Index]) * LandQ16) >> 16);
        }
        ArchetypeWeights[BiomeIndex(Biome::Ocean)] = CoastQ16;
        std::size_t Best = 0;
        for (std::size_t Index = 1; Index < BiomeCount; ++Index)
        {
            if (ArchetypeWeights[Index] > ArchetypeWeights[Best])
            {
                Best = Index;
            }
        }
        *OutArchetype = static_cast<TerrainArchetype>(Best);
    }

    if (OutClimate != nullptr)
    {
        const FClimate Climate = BuildClimate(
            S, Heat, Moisture, OutHeightCm, OceanQ16, MountainMask, SeaLevelCm);
        *OutClimate = Climate;
    }
    (void)MountainMask;
}

// ---------------------------------------------------------------------------
// C1：地形编辑覆盖层的转发接口（存储与校验在 TerrainEditStore）
// ---------------------------------------------------------------------------

bool TerrainGenerator::SetTileHeightCm(std::int32_t WorldTileX, std::int32_t WorldTileY,
                                       std::int16_t HeightCm) const
{
    return Edits.SetTileHeight(WorldTileX, WorldTileY, HeightCm);
}

bool TerrainGenerator::ClearTileHeightCm(std::int32_t WorldTileX, std::int32_t WorldTileY) const
{
    return Edits.ClearTileHeight(WorldTileX, WorldTileY);
}

bool TerrainGenerator::FlattenTerrainRect(std::int32_t X0, std::int32_t Y0, std::int32_t X1,
                                          std::int32_t Y1, std::int16_t TargetCm,
                                          std::int32_t* OutChanged,
                                          std::int32_t* OutRejected) const
{
    return Edits.FlattenRect(X0, Y0, X1, Y1, TargetCm, OutChanged, OutRejected);
}

bool TerrainGenerator::ImportChunkEdits(ChunkCoord Coord, std::span<const TerrainEdit> InEdits,
                                        std::string* OutError) const
{
    return Edits.SetChunkEdits(Coord, InEdits, OutError);
}

void TerrainGenerator::ClearTerrainEdits() const noexcept
{
    Edits.ClearAll();
}

bool TerrainGenerator::IsTileEdited(std::int32_t WorldTileX, std::int32_t WorldTileY) const noexcept
{
    return Edits.IsTileEdited(WorldTileX, WorldTileY);
}

std::uint64_t TerrainGenerator::GetEditedChunkVersion(ChunkCoord Coord) const noexcept
{
    return Edits.GetEditedChunkVersion(Coord);
}

} // namespace World::WorldGen
