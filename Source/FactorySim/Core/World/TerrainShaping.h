// world - 地形造型基元（S49 去波浪化，引擎无关）。
//
// 这里只放「纯函数、无状态、整数/定点」的地形造型工具，供 TerrainGenerator 调用，
// 也可以被测试/工具单独引用。所有函数：
//   - 完全确定性：同输入同输出，不读时钟、不用随机数、不依赖浮点；
//   - 位置无关：只依赖传入的标量，不持有跨区块状态（区块间天然无接缝）；
//   - 跨平台一致：只用定宽整数与位移，不依赖编译器/平台的浮点行为。
//
// 为什么不 include 任何 Unreal 头文件：本目录属于 Core，规则见
// game/12 分阶段执行计划.md 第 1 节规则 7。
#pragma once

#include <cstdint>

namespace World::WorldGen::Shaping
{

inline constexpr std::int32_t Q16One = 65536;

/// 3t²-2t³（Q16 输入/输出）。与 TerrainGenerator.cpp 内部的同名逻辑逐位一致。
constexpr std::int32_t SmoothstepQ16(std::int32_t T) noexcept
{
    const std::int64_t Clamped = T < 0 ? 0 : (T > Q16One ? Q16One : T);
    const std::int64_t T2 = (Clamped * Clamped) >> 16;
    return static_cast<std::int32_t>((T2 * (3 * static_cast<std::int64_t>(Q16One) - 2 * Clamped)) >> 16);
}

/// 台地（阶地）曲线：把 0..1 的单位场折成 Steps 级台阶。
///
/// 每个台阶由「踏面（tread）」+「立面（riser）」两段组成：
///   * 踏面占每级的前 TreadQ16/Q16 段，这一段的输出**严格常量**（导数恒为 0），
///     所以台地上的坡度是精确的 0 —— 不是「接近 0」，而是「位图上一模一样」。
///     这正是「平原/草甸更平」能做到的根本原因：台地内部不引入任何低频正弦。
///   * 立面用 smoothstep 过渡（C1 连续，没有硬边跳变），落差 1/Steps。
///
/// 与「正弦/多层 fBm 叠加」的区别：叠加 fBm 的低频分量在空间上是连续起伏，
/// 自相关会出现与噪声格同周期的次峰（读起来就是「波浪」）；阶梯函数在踏面内
/// 是常量，因此自相关在踏面尺度上快速衰减，不会留下周期次峰。
///
/// Steps <= 1 或 TreadQ16 <= 0 时退化为直通/线性，便于参数对照实验。
std::int32_t TerraceQ16(std::int32_t UnitQ16, std::int32_t Steps, std::int32_t TreadQ16) noexcept;

/// 把厘米高度量化到 StepCm 的整数倍（向下取整，负高度也正确）。
/// 与 TerrainGenerator 内部的 FloorDiv 语义一致：负数向 -∞ 取整。
std::int64_t QuantizeDownCm(std::int64_t HeightCm, std::int32_t StepCm) noexcept;

/// 分级台阶（S49c「自然台地」）：把连续高程折成「踏面严格平 + 立面按 Tread 展开的缓坡」。
///
/// 与 QuantizeDownCm（硬量化、立面是单格跳变）的区别：立面把 (1-Tread) 这一段**高程空间**
/// 交给 smoothstep，因此立面在空间上被拉宽成缓坡，坡度最多是原地形的 1/(1-Tread) 倍，
/// 而不是「一格抬升一整个台阶」。这正是 v5「Minecraft 方块台阶」的成因：
/// 硬量化会让相邻两个 1 m 地块之间出现 400–600 cm 的落差（≈76–80°），
/// 分级台阶把它摊到几米宽度上（≈35–55°），台面照样是严格常量。
///
///   * TreadQ16 = 65536 或 StepCm <= 0 时退化为直通（不做台阶）；
///   * TreadQ16 = 0 时是最软的形状（整级都是 smoothstep，几乎不产生平面）；
///   * StrengthQ16 是混合权重（立面的「硬」程度）：65536 = 完整分级台阶。
///
/// OutRiserQ16（可选）回报「立面权重」4·Shape·(1-Shape)：踏面 0、立面中段 65536，
/// 供调用方在立面上叠风化细节（不改变台阶形状）。
std::int64_t GradeStairCm(
    std::int64_t HeightCm,
    std::int32_t StepCm,
    std::int32_t TreadQ16,
    std::int32_t StrengthQ16,
    std::int32_t* OutRiserQ16 = nullptr) noexcept;

/// 台阶高度调制：把基准台阶高度按一个低频场（Q16 有符号）调制，并夹在 [Min,Max]。
/// 用于「台面高低错落」：同一绝对高程在不同位置落在不同台级上，台阶不再等高。
std::int32_t ModulateStepCm(
    std::int32_t BaseStepCm,
    std::int32_t ModFieldQ16,
    std::int32_t ModAmpQ16,
    std::int32_t MinStepCm,
    std::int32_t MaxStepCm) noexcept;

} // namespace World::WorldGen::Shaping
