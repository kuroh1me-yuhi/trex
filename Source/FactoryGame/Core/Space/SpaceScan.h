// world - 太空 Phase 2 预写：地面扫描点 + 发射台建造项（S23）。
//
// 目的（game/20 第 3 节）：
//   - 玩家在地面扫描出「可建发射台」的候选点；扫描结果必须是确定性的（同种子同结果），
//     因为 S23 的自动化验收要按种子复现同一张星图；
//   - 发射台复用 SP1 已有的 `launch_pad` 机器/物品定义（不改 Data/schema），
//     本文件只提供只读描述符，真实数据表查询由宿主（UE/测试）完成。
//
// 实现约束：
//   - 不用 <random>（不同标准库实现不同），用固定的 splitmix64；
//   - 全部整数；坐标/半径/距离都是「地块」，不是米；
//   - 本文件不 include 任何 Unreal 头，也不 include S1 数据表。
#pragma once

#include <cstdint>
#include <vector>

namespace World::Space
{

/// 扫描点类型：决定 HUD 图标/文案与后续可建内容。
enum class SpaceScanKind : std::uint8_t
{
    LaunchSiteCandidate = 0, // 可建 launch_pad 的平地
    AsteroidField = 1,       // 小行星带（T2）
    SolarWindow = 2,         // 高轨道日照窗口（卫星/太阳能）
    ElevatorCorridor = 3,    // 太空电梯走廊（T3）
};

inline constexpr std::uint8_t SpaceScanKindCount = 4;

[[nodiscard]] const char* SpaceScanKindKey(SpaceScanKind Kind) noexcept;

struct SpaceScanPoint
{
    std::uint16_t Id = 0;
    SpaceScanKind Kind = SpaceScanKind::LaunchSiteCandidate;
    /// 地块坐标（与 S2 的 TileX/TileY 同一空间）。
    std::int32_t X = 0;
    std::int32_t Y = 0;
    /// 与扫描中心的整数距离（地块）。
    std::uint16_t DistanceTiles = 0;
    /// 1..3：越靠近中心越高（决定建造顺序/资源档位）。
    std::uint8_t Tier = 1;
    bool bReachable = true;
};

struct SpaceScanResult
{
    std::uint32_t Seed = 0;
    std::int32_t CenterX = 0;
    std::int32_t CenterY = 0;
    std::int32_t RadiusTiles = 0;
    std::vector<SpaceScanPoint> Points;

    /// 扫描结果的稳定 64 位校验和（排序后计算，不受插入顺序影响）。
    [[nodiscard]] std::uint64_t Checksum() const noexcept;
};

/// 确定性地面扫描。Points 按 (DistanceTiles, X, Y) 升序，Id = 下标。
/// MaxPoints 会被夹到 1..SpaceMaxScanPoints；点数不足时退化为已找到的数量。
inline constexpr std::int32_t SpaceMaxScanPoints = 32;

[[nodiscard]] SpaceScanResult ScanGroundPoints(std::uint32_t Seed, std::int32_t CenterX,
                                               std::int32_t CenterY, std::int32_t RadiusTiles,
                                               std::int32_t MaxPoints = 12);

// ---------------------------------------------------------------------------
// 发射台建造项（复用 SP1 的 launch_pad 数据，不改 schema）
// ---------------------------------------------------------------------------

struct SpaceBuildItem
{
    /// 机器/物品 Key（都在 Data/*.json 里已存在）。
    const char* ItemKey = "";
    const char* MachineKey = "";
    std::int32_t FootprintW = 0;
    std::int32_t FootprintH = 0;
    std::int32_t PowerKw = 0;
    /// 解锁它需要的科技 Key（S1 的 rocketry）。
    const char* RequiredTechKey = "";
};

/// `launch_pad`：5×5 / 300 kW / 需要 rocketry（见 SP1 报告 §1.1 的机器映射）。
[[nodiscard]] const SpaceBuildItem& GetLaunchPadBuildItem() noexcept;

/// 按 Key 找太空建造项（目前只有 launch_pad；找不到返回 nullptr）。
[[nodiscard]] const SpaceBuildItem* FindSpaceBuildItem(const char* Key) noexcept;

} // namespace World::Space
