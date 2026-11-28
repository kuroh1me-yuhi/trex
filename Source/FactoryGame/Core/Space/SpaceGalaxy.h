// world - 太空层：确定性随机星系生成（SG1 + 现实天体扩展，引擎无关）。
//
// 目的（解冻 game/14 第 11 节「程序化星系」）：
//   给太空扩展一张随机星图：星系 → 恒星 / 恒星遗迹 / 褐矮星 → 行星 / 小行星带 → 矿体 → 星际航线，
//   外加星云（发射 / 行星状 / 超新星遗迹 / 暗星云），星云挂在与其物理成因对应的天体上。
//   同种子 + 同参数 → 逐位相同的星图与 Checksum()，所以存档只需存「种子 + 参数 + 算法版本」，
//   读档时重新生成（与 SpaceScan 的「同种子同星图」约定一致）。
//
// 实现约束（与 Core/Space 其它文件一致）：
//   - 全部整数：坐标、距离平方、航程 tick、档位都是整数；不用 float/double、<cmath>、<random>；
//   - 随机数复用 FactorySim/Core/Sim/Random.h 的 SplitMix64（状态可存档），不另起一套；
//   - 本文件不 include 任何 Unreal 头、不 include S1 数据表：资源用稳定字符串 Key，
//     与 Data/items.json 的 id 一致（iron_ore / titanium_ore / helium3 / antimatter …），
//     Key 是否存在由宿主/测试校验；
//   - 算法一旦发布不能改：改动会让旧种子的星图漂移，必须升 GalaxyAlgorithmVersion 并写迁移说明。
//
// 生成流水线（GenerateGalaxy）：
//   1. 圆盘内拒绝采样放星，中心略密，最小间距保证星系不重叠；
//   2. 按到中心的距离排序，Id = 下标；Id 0 永远是「家」（离中心最近的系统）；
//   3. 恒星类型：千分比权重表 + 稀有天体配额（≥8 系统必有 1 颗白矮星，≥16 必有 1 颗中子星，
//      ≥24 必有 1 个黑洞）。配额位置先抽定，其余系统按权重抽取；
//   4. 每个系统的天体：行星（按恒星类型与轨道带决定类型）、小行星带、矿体（主矿 + 伴生矿）。
//      白矮星有金属碎屑盘（一条带），黑洞有吸积盘（稀有矿 + 反物质），中子星几乎无行星、无带；
//   5. 家星系覆写为固定的起步配置（有铁、有钛、有氦-3），保证玩家能开局；
//   6. 航线：Prim 最小生成树保证连通，再给每个系统加到最近两个邻居的边；
//      航程 = 距离 × 10 tick，下限 600 tick（60 s）；
//   7. 星云：发射星云挂在蓝 / 白星上，行星状星云挂在白矮星上，超新星遗迹挂在中子星 / 黑洞上，
//      暗星云自由漂浮。没有对应宿主的行星状 / 超新星星云退化为暗星云；发射星云无宿主时自由漂浮。
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace World::Space
{

/// 算法版本：v1 = SG1 首次实现（仅开发期，未发布）；v2 = 加入现实天体、稀有配额与星云。改算法必须递增。
inline constexpr std::uint32_t GalaxyAlgorithmVersion = 2;

// ---- 容量与规则常量 ----
inline constexpr std::int32_t GalaxyMinSystems = 1;
inline constexpr std::int32_t GalaxyMaxSystems = 64;
inline constexpr std::int32_t GalaxyMinRadiusUnits = 100;
inline constexpr std::int32_t GalaxyMaxRadiusUnits = 2000;
inline constexpr std::int32_t GalaxyMinSeparationUnits = 10;
inline constexpr std::int32_t GalaxyMaxPlanetsPerSystem = 8;
inline constexpr std::int32_t GalaxyMaxBeltsPerSystem = 2;
inline constexpr std::int32_t GalaxyMaxDepositsPerBody = 2;
inline constexpr std::int32_t GalaxyMaxRichness = 5;
/// 航程：每单位距离的 tick 数，以及单段航线的下限（600 tick = 60 s）。
inline constexpr std::int32_t GalaxyLaneTicksPerUnit = 10;
inline constexpr std::int32_t GalaxyLaneMinTicks = 600;
/// 星云数量上限；无宿主标记（自由漂浮）。
inline constexpr std::int32_t GalaxyMaxNebulae = 8;
inline constexpr std::uint16_t GalaxyNoHost = 0xFFFFu;

/// 恒星 / 天体类型。顺序 = 权重表下标（见 SpaceGalaxy.cpp）。
enum class GalaxyStarClass : std::uint8_t
{
    RedDwarf = 0,
    Orange = 1,
    Yellow = 2,
    White = 3,
    Blue = 4,
    /// 褐矮星：亚恒星，几乎不发光，冰 / 气态行星。
    BrownDwarf = 5,
    /// 白矮星：低质量恒星死后的内核，暗而热，有金属碎屑盘。
    WhiteDwarf = 6,
    /// 中子星：大质量恒星超新星后的残骸，脉冲星，无可见光输出，至多 1 颗小行星。
    NeutronStar = 7,
    /// 黑洞：恒星级黑洞，无行星，只有吸积盘。
    BlackHole = 8,
};
inline constexpr std::uint8_t GalaxyStarClassCount = 9;

[[nodiscard]] const char* GalaxyStarClassKey(GalaxyStarClass Star) noexcept;
/// 恒星输出百分比（与 SolarEfficiencyPercent 同口径：100 = 黄矮星）。遗迹与黑洞为 0 或很低。
[[nodiscard]] std::int32_t GalaxyStarOutputPercent(GalaxyStarClass Star) noexcept;
/// 是否为恒星遗迹（白矮星 / 中子星 / 黑洞）。
[[nodiscard]] bool GalaxyStarIsRemnant(GalaxyStarClass Star) noexcept;

/// 行星类型。
enum class GalaxyPlanetKind : std::uint8_t
{
    Rocky = 0,
    Lava = 1,
    Ice = 2,
    GasGiant = 3,
};
inline constexpr std::uint8_t GalaxyPlanetKindCount = 4;

[[nodiscard]] const char* GalaxyPlanetKindKey(GalaxyPlanetKind Kind) noexcept;

/// 星云类型。顺序 = 生成权重表下标（见 SpaceGalaxy.cpp）。
enum class GalaxyNebulaKind : std::uint8_t
{
    /// 发射星云：年轻热星点亮的气体，挂在蓝 / 白星上（恒星形成区）。
    Emission = 0,
    /// 行星状星云：低质量恒星抛出的外壳，中心是白矮星。
    Planetary = 1,
    /// 超新星遗迹：大质量恒星爆炸的残骸，中心是中子星或黑洞。
    SupernovaRemnant = 2,
    /// 暗星云：致密尘埃与分子云，自由漂浮。
    Dark = 3,
};
inline constexpr std::uint8_t GalaxyNebulaKindCount = 4;

[[nodiscard]] const char* GalaxyNebulaKindKey(GalaxyNebulaKind Kind) noexcept;

/// 一个矿体：矿种 Key（与 Data/items.json 的 id 一致）+ 丰度档位 1..GalaxyMaxRichness。
/// Richness == 0 表示空位。
struct GalaxyDeposit
{
    const char* ItemKey = "";
    std::uint8_t Richness = 0;
};

/// 行星：Rank 为距恒星的序号（0 = 最内）。SizeTier 1 小 .. 4 巨。
struct GalaxyPlanet
{
    std::uint8_t Rank = 0;
    GalaxyPlanetKind Kind = GalaxyPlanetKind::Rocky;
    std::uint8_t SizeTier = 1;
    std::uint8_t DepositCount = 0;
    std::array<GalaxyDeposit, GalaxyMaxDepositsPerBody> Deposits{};
};

/// 小行星带（或吸积盘、碎屑盘）：Rank 为它所在的轨道槽（0..PlanetCount，位于第 Rank 颗行星之后）。
struct GalaxyBelt
{
    std::uint8_t Rank = 0;
    std::uint8_t DepositCount = 0;
    std::array<GalaxyDeposit, GalaxyMaxDepositsPerBody> Deposits{};
};

struct GalaxySystem
{
    /// 等于 GalaxyMap::Systems 的下标。
    std::uint16_t Id = 0;
    /// 星图坐标（抽象单位，不是米）；圆盘半径 = GalaxyMap::RadiusUnits。
    std::int32_t X = 0;
    std::int32_t Y = 0;
    GalaxyStarClass Star = GalaxyStarClass::Yellow;
    bool bHome = false;
    /// 显示名：音节前缀 + 音节后缀 + "-" + 三位编号（编号保证唯一）。
    std::string Name;

    std::uint8_t PlanetCount = 0;
    std::array<GalaxyPlanet, GalaxyMaxPlanetsPerSystem> Planets{};

    std::uint8_t BeltCount = 0;
    std::array<GalaxyBelt, GalaxyMaxBeltsPerSystem> Belts{};
};

/// 无向航线，A < B。Distance 为整数欧氏距离（向下取整）。
struct GalaxyLane
{
    std::uint16_t A = 0;
    std::uint16_t B = 0;
    std::uint32_t Distance = 0;
    std::uint16_t TravelTicks = 0;
};

/// 星云：不是恒星，是一块气体 / 尘埃 / 遗迹云。HostId == GalaxyNoHost 表示自由漂浮。
/// 挂靠时中心 = 宿主系统坐标；自由漂浮时中心落在圆盘 90% 半径以内。
struct GalaxyNebula
{
    std::uint16_t Id = 0;
    std::uint16_t HostId = GalaxyNoHost;
    GalaxyNebulaKind Kind = GalaxyNebulaKind::Dark;
    std::int32_t X = 0;
    std::int32_t Y = 0;
    /// 抽象单位半径（与 GalaxyMap::RadiusUnits 同一坐标系）。
    std::int32_t RadiusUnits = 0;
    /// 密度档 1..3：影响半径与发射星云的丰度。
    std::uint8_t Density = 1;
    /// 单个矿体（气体 / 尘埃）；Richness 1..GalaxyMaxRichness。
    GalaxyDeposit Deposit;
    /// 显示名：音节前缀 + "-N" + 两位编号（编号保证唯一）。
    std::string Name;
};

struct GalaxyConfig
{
    std::uint32_t Seed = 1;
    /// 请求的星系数；会被夹到 GalaxyMinSystems..GalaxyMaxSystems。
    /// 放不下时（最小间距太大）实际数量会少于请求值，结果里的 Systems.size() 为准。
    std::int32_t SystemCount = 24;
    std::int32_t RadiusUnits = 600;
    std::int32_t MinSeparationUnits = 60;
    /// 请求的星云数；夹到 0..GalaxyMaxNebulae。
    std::int32_t NebulaCount = 3;
};

struct GalaxyMap
{
    std::uint32_t Seed = 0;
    std::uint32_t AlgorithmVersion = GalaxyAlgorithmVersion;
    /// 生成时夹紧后的值（存档只需要原始参数 + 这两个夹紧后的值用于校验）。
    std::int32_t RadiusUnits = 0;
    std::int32_t MinSeparationUnits = 0;
    /// 家星系 Id（当前恒为 0）。
    std::uint16_t HomeId = 0;
    std::vector<GalaxySystem> Systems;
    std::vector<GalaxyLane> Lanes;
    std::vector<GalaxyNebula> Nebulae;

    /// 稳定 64 位校验和（按固定字段顺序混合，不受容器实现影响）。
    [[nodiscard]] std::uint64_t Checksum() const noexcept;
};

/// 确定性生成。同一 GalaxyConfig → 逐位相同的 GalaxyMap。
[[nodiscard]] GalaxyMap GenerateGalaxy(const GalaxyConfig& Config);

/// 单段航线航程（tick）：max(GalaxyLaneMinTicks, 距离 × GalaxyLaneTicksPerUnit)。
[[nodiscard]] std::int32_t GalaxyLaneTravelTicks(std::int32_t DistanceUnits) noexcept;

/// 航线图是否连通（空图与单系统视为连通）。
[[nodiscard]] bool IsGalaxyConnected(const GalaxyMap& Map) noexcept;

struct GalaxyRoute
{
    bool bFound = false;
    /// 含起点与终点的系统 Id 序列。
    std::vector<std::uint16_t> Path;
    /// 沿途航线 TravelTicks 之和。
    std::int32_t TravelTicks = 0;
};

/// 最短航程路线（Dijkstra，权重 = TravelTicks）。From == To 时返回单点路径、0 tick。
[[nodiscard]] GalaxyRoute FindGalaxyRoute(const GalaxyMap& Map, std::uint16_t From,
                                          std::uint16_t To);

/// 文本摘要（测试 / 控制台 / 报告用），最多列出 MaxSystems 个系统，星云全部列出。
[[nodiscard]] std::string FormatGalaxyText(const GalaxyMap& Map, std::int32_t MaxSystems = 12);

} // namespace World::Space
