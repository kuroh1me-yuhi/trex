// world - 地形造型基元实现（S49 去波浪化，引擎无关）。
#include "FactorySim/Core/World/TerrainShaping.h"

#include <algorithm>

namespace World::WorldGen::Shaping
{

std::int32_t TerraceQ16(std::int32_t UnitQ16, std::int32_t Steps, std::int32_t TreadQ16) noexcept
{
    const std::int32_t ClampedUnit = std::clamp<std::int32_t>(UnitQ16, 0, Q16One);
    const std::int32_t StepCount = std::clamp<std::int32_t>(Steps, 1, 32);
    if (StepCount <= 1)
    {
        return ClampedUnit;
    }

    const std::int32_t Tread = std::clamp<std::int32_t>(TreadQ16, 0, Q16One);
    if (Tread <= 0)
    {
        // 没有踏面：退化为线性（便于对照实验，不是默认路径）。
        return ClampedUnit;
    }

    // T = Unit * Steps（0 .. Steps*65536）。用 int64 保证不溢出。
    const std::int64_t Scaled = static_cast<std::int64_t>(ClampedUnit) * StepCount;
    std::int32_t Index = static_cast<std::int32_t>(Scaled >> 16);
    if (Index >= StepCount)
    {
        Index = StepCount - 1;
    }
    const std::int32_t Frac = static_cast<std::int32_t>(Scaled - (static_cast<std::int64_t>(Index) << 16));

    // 踏面：Frac <= Tread 时输出严格等于台阶底（Shape = 0 → 恒定位模式）。
    std::int32_t Shape = 0;
    if (Frac > Tread)
    {
        const std::int32_t Riser = Q16One - Tread;
        if (Riser > 0)
        {
            const std::int32_t T = static_cast<std::int32_t>(
                (static_cast<std::int64_t>(Frac - Tread) * Q16One) / Riser);
            Shape = SmoothstepQ16(T);
        }
        else
        {
            Shape = Q16One;
        }
    }

    // (Index + Shape/65536) / Steps → Q16。
    const std::int64_t Result = (static_cast<std::int64_t>(Index) * Q16One + Shape) / StepCount;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(Result, 0, Q16One));
}

std::int64_t QuantizeDownCm(std::int64_t HeightCm, std::int32_t StepCm) noexcept
{
    if (StepCm <= 0)
    {
        return HeightCm;
    }
    const std::int64_t Quotient = HeightCm / StepCm;
    const std::int64_t Remainder = HeightCm % StepCm;
    const std::int64_t Floored = (Remainder != 0 && HeightCm < 0) ? Quotient - 1 : Quotient;
    return Floored * StepCm;
}

std::int64_t GradeStairCm(
    std::int64_t HeightCm,
    std::int32_t StepCm,
    std::int32_t TreadQ16,
    std::int32_t StrengthQ16,
    std::int32_t* OutRiserQ16) noexcept
{
    if (OutRiserQ16 != nullptr)
    {
        *OutRiserQ16 = 0;
    }
    const std::int32_t Tread = std::clamp<std::int32_t>(TreadQ16, 0, Q16One);
    const std::int32_t Strength = std::clamp<std::int32_t>(StrengthQ16, 0, Q16One);
    if (StepCm <= 0 || Strength <= 0 || Tread >= Q16One)
    {
        return HeightCm; // 直通：不做台阶（Tread=1 时整级都是踏面，没有立面可言）
    }

    const std::int64_t Base = QuantizeDownCm(HeightCm, StepCm);
    const std::int64_t Offset = HeightCm - Base; // 0 .. StepCm-1
    const std::int32_t FracQ16 =
        static_cast<std::int32_t>((Offset * Q16One) / static_cast<std::int64_t>(StepCm));

    std::int32_t ShapeQ16 = 0;
    if (FracQ16 > Tread)
    {
        const std::int32_t Riser = Q16One - Tread;
        const std::int32_t T = static_cast<std::int32_t>(
            (static_cast<std::int64_t>(FracQ16 - Tread) * Q16One) / Riser);
        ShapeQ16 = SmoothstepQ16(T);
    }

    // 立面权重 4·s·(1-s)（踏面 0，立面中段 1）：给风化细节用。
    if (OutRiserQ16 != nullptr)
    {
        const std::int64_t Bump =
            (4 * static_cast<std::int64_t>(ShapeQ16) * (Q16One - ShapeQ16)) >> 16;
        *OutRiserQ16 = static_cast<std::int32_t>(std::clamp<std::int64_t>(Bump, 0, Q16One));
    }

    const std::int64_t Graded =
        Base + (static_cast<std::int64_t>(ShapeQ16) * StepCm >> 16);
    // 按 Strength 与原始高程混合。
    const std::int64_t Blended =
        (HeightCm * (Q16One - Strength) + Graded * Strength) >> 16;
    return Blended;
}

std::int32_t ModulateStepCm(
    std::int32_t BaseStepCm,
    std::int32_t ModFieldQ16,
    std::int32_t ModAmpQ16,
    std::int32_t MinStepCm,
    std::int32_t MaxStepCm) noexcept
{
    if (BaseStepCm <= 0)
    {
        return BaseStepCm;
    }
    const std::int64_t Scaled =
        static_cast<std::int64_t>(ModFieldQ16) * std::clamp<std::int32_t>(ModAmpQ16, 0, Q16One);
    const std::int64_t Step =
        static_cast<std::int64_t>(BaseStepCm) * (Q16One + (Scaled >> 16)) >> 16;
    const std::int32_t Low = std::max<std::int32_t>(1, MinStepCm);
    const std::int32_t High = std::max<std::int32_t>(Low, MaxStepCm);
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(Step, Low, High));
}

} // namespace World::WorldGen::Shaping
