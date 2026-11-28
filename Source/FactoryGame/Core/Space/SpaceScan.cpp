// world - 太空 Phase 2 预写：地面扫描点 + 发射台建造项实现（S23）。
#include "FactoryGame/Core/Space/SpaceScan.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace World::Space
{
namespace
{

constexpr std::uint64_t ScanFnvOffsetBasis = 14695981039346656037ull;
constexpr std::uint64_t ScanFnvPrime = 1099511628211ull;

void ScanMix(std::uint64_t& Hash, std::uint64_t Value) noexcept
{
    Hash ^= Value;
    Hash *= ScanFnvPrime;
}

/// splitmix64：跨标准库/编译器的确定性整数 RNG（不使用 <random>）。
struct FSplitMix64
{
    std::uint64_t State = 0;

    explicit FSplitMix64(std::uint64_t InSeed) : State(InSeed)
    {
    }

    std::uint64_t Next() noexcept
    {
        State += 0x9E3779B97F4A7C15ull;
        std::uint64_t Z = State;
        Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
        Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
        return Z ^ (Z >> 31);
    }

    /// [0, Bound) 的整数；Bound <= 0 返回 0。
    std::int32_t Range(std::int32_t Bound) noexcept
    {
        if (Bound <= 0)
        {
            return 0;
        }
        return static_cast<std::int32_t>(Next() % static_cast<std::uint64_t>(Bound));
    }
};

std::uint16_t IntegerDistance(std::int32_t DX, std::int32_t DY) noexcept
{
    const std::int64_t Squared =
        static_cast<std::int64_t>(DX) * DX + static_cast<std::int64_t>(DY) * DY;
    // 整数开方（Newton），避免 <cmath> 的浮点舍入差异。
    std::int64_t Root = Squared;
    if (Root > 0)
    {
        std::int64_t Guess = Root;
        while (Guess > 0)
        {
            const std::int64_t Next = (Guess + Root / Guess) / 2;
            if (Next >= Guess)
            {
                break;
            }
            Guess = Next;
        }
        Root = Guess;
        if ((Root + 1) * (Root + 1) <= Squared)
        {
            ++Root;
        }
    }
    if (Root > 0xFFFF)
    {
        Root = 0xFFFF;
    }
    return static_cast<std::uint16_t>(Root);
}

constexpr SpaceBuildItem LaunchPadBuild{"launch_pad", "launch_pad", 5, 5, 300, "rocketry"};

} // namespace

const char* SpaceScanKindKey(SpaceScanKind Kind) noexcept
{
    switch (Kind)
    {
    case SpaceScanKind::LaunchSiteCandidate:
        return "launch_site_candidate";
    case SpaceScanKind::AsteroidField:
        return "asteroid_field";
    case SpaceScanKind::SolarWindow:
        return "solar_window";
    case SpaceScanKind::ElevatorCorridor:
        return "elevator_corridor";
    }
    return "unknown";
}

std::uint64_t SpaceScanResult::Checksum() const noexcept
{
    std::uint64_t Hash = ScanFnvOffsetBasis;
    ScanMix(Hash, Seed);
    ScanMix(Hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(CenterX)));
    ScanMix(Hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(CenterY)));
    ScanMix(Hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(RadiusTiles)));
    ScanMix(Hash, Points.size());
    for (const SpaceScanPoint& Point : Points)
    {
        ScanMix(Hash, Point.Id);
        ScanMix(Hash, static_cast<std::uint8_t>(Point.Kind));
        ScanMix(Hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(Point.X)));
        ScanMix(Hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(Point.Y)));
        ScanMix(Hash, Point.DistanceTiles);
        ScanMix(Hash, Point.Tier);
        ScanMix(Hash, Point.bReachable ? 1u : 0u);
    }
    return Hash;
}

SpaceScanResult ScanGroundPoints(std::uint32_t Seed, std::int32_t CenterX, std::int32_t CenterY,
                                 std::int32_t RadiusTiles, std::int32_t MaxPoints)
{
    SpaceScanResult Result;
    Result.Seed = Seed;
    Result.CenterX = CenterX;
    Result.CenterY = CenterY;
    Result.RadiusTiles = std::max(0, RadiusTiles);
    const std::int32_t Wanted =
        std::clamp(MaxPoints, 0, static_cast<std::int32_t>(SpaceMaxScanPoints));
    if (Wanted == 0 || Result.RadiusTiles == 0)
    {
        return Result;
    }

    FSplitMix64 Rng(static_cast<std::uint64_t>(Seed) * 0x2545F4914F6CDD1Dull + 0x9E3779B9ull);

    // 候选：极坐标抖动采样（角度/半径都是整数），保证落在圆内且不重复。
    struct FCandidate
    {
        std::int32_t X = 0;
        std::int32_t Y = 0;
        std::uint16_t Distance = 0;
    };
    std::vector<FCandidate> Candidates;
    Candidates.reserve(static_cast<std::size_t>(Wanted) * 4u);
    const std::int32_t AttemptLimit = std::max(64, Wanted * 32);
    for (std::int32_t Attempt = 0;
         Attempt < AttemptLimit && static_cast<std::int32_t>(Candidates.size()) < Wanted;
         ++Attempt)
    {
        const std::int32_t DX = Rng.Range(Result.RadiusTiles * 2 + 1) - Result.RadiusTiles;
        const std::int32_t DY = Rng.Range(Result.RadiusTiles * 2 + 1) - Result.RadiusTiles;
        if (DX == 0 && DY == 0)
        {
            continue;
        }
        if (DX * DX + DY * DY > Result.RadiusTiles * Result.RadiusTiles)
        {
            continue;
        }
        const bool bDuplicate = std::any_of(
            Candidates.begin(), Candidates.end(),
            [DX, DY](const FCandidate& Other) { return Other.X == DX && Other.Y == DY; });
        if (bDuplicate)
        {
            continue;
        }
        Candidates.push_back(
            FCandidate{Result.CenterX + DX, Result.CenterY + DY, IntegerDistance(DX, DY)});
    }

    // 近的优先（玩家先看到最近的候选点），同距离按 X/Y 稳定排序。
    std::sort(Candidates.begin(), Candidates.end(),
              [](const FCandidate& Left, const FCandidate& Right)
              {
                  if (Left.Distance != Right.Distance)
                  {
                      return Left.Distance < Right.Distance;
                  }
                  if (Left.X != Right.X)
                  {
                      return Left.X < Right.X;
                  }
                  return Left.Y < Right.Y;
              });

    Result.Points.reserve(Candidates.size());
    for (std::size_t Index = 0; Index < Candidates.size(); ++Index)
    {
        SpaceScanPoint Point;
        Point.Id = static_cast<std::uint16_t>(Index);
        // 4 种类型按固定节奏轮换：最近的 1/4 是发射台候选，保证玩家能起步。
        Point.Kind = static_cast<SpaceScanKind>(Index % SpaceScanKindCount);
        Point.X = Candidates[Index].X;
        Point.Y = Candidates[Index].Y;
        Point.DistanceTiles = Candidates[Index].Distance;
        // 距离越近 tier 越高（1..3）。
        const std::int32_t Tier =
            1 + (Result.RadiusTiles > 0
                     ? std::clamp((Result.RadiusTiles - Point.DistanceTiles) * 3 /
                                      std::max(1, Result.RadiusTiles),
                                  0, 2)
                     : 0);
        Point.Tier = static_cast<std::uint8_t>(Tier);
        Point.bReachable = true;
        Result.Points.push_back(Point);
    }
    return Result;
}

const SpaceBuildItem& GetLaunchPadBuildItem() noexcept
{
    return LaunchPadBuild;
}

const SpaceBuildItem* FindSpaceBuildItem(const char* Key) noexcept
{
    if (Key == nullptr)
    {
        return nullptr;
    }
    if (std::strcmp(Key, LaunchPadBuild.ItemKey) == 0)
    {
        return &LaunchPadBuild;
    }
    return nullptr;
}

} // namespace World::Space
