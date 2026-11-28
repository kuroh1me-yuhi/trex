// world - 确定性随机数与哈希（S3，引擎无关，仅头文件）。
//
// 设计目标：
//   - 状态只有一个 uint64，可原样写进存档（S4），读档后随机序列继续一致；
//   - 不依赖 std::random_device / std::mt19937 / 时间，跨平台同状态同序列；
//   - 不用浮点。
// 算法是 SplitMix64：State += 黄金比例常数，输出做 avalanche 混合。
// 算法与常量一旦发布就不能改，否则旧存档重放会漂移（改算法必须升存档版本）。
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include <cstdint>

namespace World::Sim
{

/// 64 位混合函数（SplitMix64 finalizer）。纯整数、无分支，跨平台逐位一致。
constexpr std::uint64_t Hash64(std::uint64_t Value, std::uint64_t Salt = 0) noexcept
{
    std::uint64_t Z = Value + Salt + 0x9E3779B97F4A7C15ull;
    Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
    Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
    return Z ^ (Z >> 31);
}

/// 把两个 64 位值稳定地合成一个（用于校验和 / 派生种子）。
constexpr std::uint64_t HashCombine64(std::uint64_t Left, std::uint64_t Right) noexcept
{
    return Hash64(Left ^ (Right + 0x9E3779B97F4A7C15ull + (Left << 6) + (Left >> 2)));
}

/// SplitMix64 伪随机数生成器。State() 是完整状态，可直接存档。
class Random
{
public:
    explicit constexpr Random(std::uint64_t Seed = 0x9E3779B97F4A7C15ull) noexcept
        : State(Seed)
    {
    }

    /// 重置种子；同样的种子给出同样的序列。
    constexpr void Reseed(std::uint64_t Seed) noexcept
    {
        State = Seed;
    }

    constexpr std::uint64_t GetState() const noexcept
    {
        return State;
    }

    /// 读档恢复：直接写回 GetState() 的快照值。
    constexpr void SetState(std::uint64_t InState) noexcept
    {
        State = InState;
    }

    std::uint64_t NextU64() noexcept
    {
        State += 0x9E3779B97F4A7C15ull;
        return Hash64(State);
    }

    std::uint32_t NextU32() noexcept
    {
        return static_cast<std::uint32_t>(NextU64() >> 32);
    }

    /// [Min, Max] 闭区间；Max < Min 时返回 Min。
    std::int32_t Range(std::int32_t Min, std::int32_t Max) noexcept
    {
        if (Max <= Min)
        {
            return Min;
        }
        const std::uint64_t Span = static_cast<std::uint64_t>(
            static_cast<std::int64_t>(Max) - static_cast<std::int64_t>(Min) + 1);
        return static_cast<std::int32_t>(static_cast<std::int64_t>(Min) +
                                         static_cast<std::int64_t>(NextU64() % Span));
    }

    /// 百分比判定：Percent <= 0 恒 false，>= 100 恒 true。
    bool ChancePercent(std::uint32_t Percent) noexcept
    {
        if (Percent >= 100)
        {
            return true;
        }
        if (Percent == 0)
        {
            return false;
        }
        return NextU32() % 100u < Percent;
    }

    /// 从当前状态派生一个独立种子但不推进主序列（给子系统/事件用）。
    constexpr std::uint32_t Fork(std::uint32_t Salt) const noexcept
    {
        return static_cast<std::uint32_t>(Hash64(State, Salt) >> 32);
    }

private:
    std::uint64_t State = 0x9E3779B97F4A7C15ull;
};

} // namespace World::Sim
