// world - 太空层：确定性随机星系生成实现（SG1）。见 SpaceGalaxy.h。
#include "FactoryGame/Core/Space/SpaceGalaxy.h"

#include "FactorySim/Core/Sim/Random.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace World::Space
{
namespace
{

/// 星图种子盐（"GALAXYSG"）：把星图随机流与其它子系统的随机流分开。
constexpr std::uint64_t GalaxySeedSalt = 0x47414C4158595347ull;
/// 校验和初值（FNV offset basis，与 SpaceScan 一致）。
constexpr std::uint64_t GalaxyChecksumBasis = 0xCBF29CE484222325ull;
/// 行星类型的轨道带数量（内圈 / 近中 / 中外 / 外圈）。
constexpr std::size_t PlanetBucketCount = 4;
/// 热恒星（白 / 蓝）在内圈与近中带把这么多百分点的岩质权重让给熔岩。
constexpr std::int32_t HotStarLavaShift = 15;
/// 每个系统的邻居航线数（最近的 N 个）。
constexpr std::size_t NearestLaneCount = 2;

/// 恒星类型权重（千分比，合计 1000）。顺序 = GalaxyStarClass。
/// 主序星约 92%，褐矮星 4%，白矮星 2.5%，中子星 1%，黑洞 0.5%；稀有天体另有配额保证（见 GenerateGalaxy）。
constexpr std::array<std::int32_t, GalaxyStarClassCount> StarWeights{560, 190, 100, 50, 20,
                                                                     40,  25,  10,  5};
/// 恒星输出百分比（顺序同上）。遗迹与黑洞不发可见光，记 0。
constexpr std::array<std::int32_t, GalaxyStarClassCount> StarOutputPercent{40, 70, 100, 130, 160,
                                                                           5,  15,  0,   0};
/// 稀有天体配额：星系数达到 MinSystems 时，星图至少有 1 个该类天体（位置在权重抽取前先抽定）。
struct RemnantQuota
{
    GalaxyStarClass Star;
    std::int32_t MinSystems;
};
constexpr std::array<RemnantQuota, 3> RemnantQuotas{{
    {GalaxyStarClass::WhiteDwarf, 8},
    {GalaxyStarClass::NeutronStar, 16},
    {GalaxyStarClass::BlackHole, 24},
}};

/// 行星类型权重：按轨道带（0 内圈 .. 3 外圈）给出 {岩质, 熔岩, 冰, 气态} 百分比，每行合计 100。
constexpr std::array<std::array<std::int32_t, 4>, PlanetBucketCount> PlanetKindWeights{{
    {70, 25, 0, 5},
    {75, 10, 5, 10},
    {35, 0, 35, 30},
    {0, 0, 45, 55},
}};

/// 次恒星 / 脉冲星的行星类型权重（顺序 = Rocky, Lava, Ice, GasGiant）。
constexpr std::array<std::int32_t, 4> BrownDwarfPlanetWeights{0, 0, 70, 30};
constexpr std::array<std::int32_t, 4> NeutronPlanetWeights{60, 0, 40, 0};

/// 矿种表：权重决定出现概率；MaxRichness 限制稀有矿的丰度上限。
struct ResourceEntry
{
    const char* ItemKey;
    std::int32_t Weight;
    std::int32_t MaxRichness;
};

constexpr std::array<ResourceEntry, 6> RockyResources{{
    {"magnetite_ore", 35, 5},
    {"chalcopyrite_ore", 25, 5},
    {"stone", 20, 5},
    {"coal", 12, 4},
    {"titanium_ore", 6, 3},
    {"monazite_ore", 2, 2},
}};
constexpr std::array<ResourceEntry, 4> LavaResources{{
    {"titanium_ore", 35, 4},
    {"magnetite_ore", 25, 4},
    {"stone", 25, 5},
    {"monazite_ore", 15, 3},
}};
constexpr std::array<ResourceEntry, 2> IceResources{{
    {"water", 75, 5},
    {"helium3", 25, 3},
}};
constexpr std::array<ResourceEntry, 1> GasResources{{
    {"helium3", 1, 5},
}};
constexpr std::array<ResourceEntry, 3> BeltResources{{
    {"titanium_ore", 40, 5},
    {"monazite_ore", 25, 4},
    {"magnetite_ore", 35, 5},
}};
/// 黑洞吸积盘：稀有矿与反物质（科幻设定）。
constexpr std::array<ResourceEntry, 2> AccretionResources{{
    {"monazite_ore", 60, 4},
    {"antimatter", 40, 2},
}};

constexpr std::array<const char*, 12> NamePrefixes{
    {"Ar", "Vel", "Kor", "Syn", "Nav", "Ith", "Oss", "Qor", "Tal", "Ven", "Ry", "Dun"}};
constexpr std::array<const char*, 10> NameSuffixes{
    {"ax", "or", "ia", "en", "os", "ur", "ith", "ara", "on", "eth"}};
constexpr std::array<const char*, 7> NebulaPrefixes{
    {"Ash", "Lume", "Hyra", "Sable", "Veil", "Opal", "Cind"}};
/// 星云类型权重（百分比，合计 100）。顺序 = GalaxyNebulaKind。
constexpr std::array<std::int32_t, GalaxyNebulaKindCount> NebulaKindWeights{35, 25, 15, 25};
/// 星云基础半径（单位）。顺序 = GalaxyNebulaKind。
constexpr std::array<std::int32_t, GalaxyNebulaKindCount> NebulaBaseRadius{70, 25, 40, 110};

using DepositArray = std::array<GalaxyDeposit, GalaxyMaxDepositsPerBody>;

/// 整数平方根（向下取整）。Newton 迭代，不用浮点。
std::int64_t ISqrt64(std::int64_t Value) noexcept
{
    if (Value <= 0)
    {
        return 0;
    }
    std::int64_t X = Value;
    std::int64_t Y = (X + 1) / 2;
    while (Y < X)
    {
        X = Y;
        Y = (X + Value / X) / 2;
    }
    return X;
}

/// 按权重抽取下标；权重和 <= 0 时返回 0（调用方负责检查）。
std::size_t PickWeighted(World::Sim::Random& Rng, const std::int32_t* Weights,
                         std::size_t Count)
{
    std::int32_t Total = 0;
    for (std::size_t I = 0; I < Count; ++I)
    {
        Total += Weights[I];
    }
    if (Total <= 0)
    {
        return 0;
    }
    std::int32_t Roll = Rng.Range(0, Total - 1);
    for (std::size_t I = 0; I < Count; ++I)
    {
        if (Roll < Weights[I])
        {
            return I;
        }
        Roll -= Weights[I];
    }
    return Count - 1;
}

bool IsHotStar(GalaxyStarClass Star) noexcept
{
    return Star == GalaxyStarClass::White || Star == GalaxyStarClass::Blue;
}

/// 星云类型能挂在哪种天体上：发射 → 蓝 / 白星；行星状 → 白矮星；超新星遗迹 → 中子星 / 黑洞。
bool NebulaHostMatches(GalaxyNebulaKind Kind, GalaxyStarClass Star) noexcept
{
    switch (Kind)
    {
    case GalaxyNebulaKind::Emission:
        return Star == GalaxyStarClass::Blue || Star == GalaxyStarClass::White;
    case GalaxyNebulaKind::Planetary:
        return Star == GalaxyStarClass::WhiteDwarf;
    case GalaxyNebulaKind::SupernovaRemnant:
        return Star == GalaxyStarClass::NeutronStar || Star == GalaxyStarClass::BlackHole;
    case GalaxyNebulaKind::Dark:
        break;
    }
    return false;
}

/// 把 0..Count-1 映射到 0..PlanetBucketCount-1（内圈 → 外圈）。
std::size_t BucketOf(std::size_t Rank, std::size_t Count) noexcept
{
    if (Count == 0)
    {
        return 0;
    }
    return std::min(PlanetBucketCount - 1, Rank * PlanetBucketCount / Count);
}

std::string RollName(World::Sim::Random& Rng, std::uint16_t Id)
{
    const std::size_t Prefix = static_cast<std::size_t>(
        Rng.Range(0, static_cast<std::int32_t>(NamePrefixes.size()) - 1));
    const std::size_t Suffix = static_cast<std::size_t>(
        Rng.Range(0, static_cast<std::int32_t>(NameSuffixes.size()) - 1));
    // 编号从 001 开始：to_string(1000 + n).substr(1) 得到三位零填充。
    const int Number = 1000 + static_cast<int>(Id) + 1;
    return std::string(NamePrefixes[Prefix]) + NameSuffixes[Suffix] + "-" +
           std::to_string(Number).substr(1);
}

GalaxyStarClass RollStar(World::Sim::Random& Rng)
{
    return static_cast<GalaxyStarClass>(
        PickWeighted(Rng, StarWeights.data(), StarWeights.size()));
}

GalaxyPlanetKind RollPlanetKind(World::Sim::Random& Rng, GalaxyStarClass Star, std::size_t Bucket)
{
    // 次恒星与遗迹有各自的行星结构，不走轨道带表。
    switch (Star)
    {
    case GalaxyStarClass::BrownDwarf:
        // 冷的伴星周围：冰 / 气态为主。
        return static_cast<GalaxyPlanetKind>(
            PickWeighted(Rng, BrownDwarfPlanetWeights.data(), BrownDwarfPlanetWeights.size()));
    case GalaxyStarClass::WhiteDwarf:
        // 金属污染的白矮星：残留的岩质碎块。
        return GalaxyPlanetKind::Rocky;
    case GalaxyStarClass::NeutronStar:
        // 脉冲星行星（如 PSR B1257+12）：小型岩质 / 冰。
        return static_cast<GalaxyPlanetKind>(
            PickWeighted(Rng, NeutronPlanetWeights.data(), NeutronPlanetWeights.size()));
    default:
        break;
    }
    std::array<std::int32_t, 4> Weights = PlanetKindWeights[Bucket];
    if (IsHotStar(Star) && Bucket <= 1)
    {
        // 热恒星把内圈 / 近中的岩质权重让给熔岩（总和不变）。
        Weights[0] -= HotStarLavaShift;
        Weights[1] += HotStarLavaShift;
    }
    return static_cast<GalaxyPlanetKind>(PickWeighted(Rng, Weights.data(), Weights.size()));
}

/// 从矿种表抽取最多 Wanted 个不重复的矿体（主矿在前，伴生矿在后）。
void RollDeposits(World::Sim::Random& Rng, const ResourceEntry* Table, std::size_t TableCount,
                  std::int32_t Wanted, std::uint8_t& OutCount, DepositArray& Out)
{
    std::vector<std::int32_t> Weights(TableCount);
    for (std::size_t I = 0; I < TableCount; ++I)
    {
        Weights[I] = Table[I].Weight;
    }
    OutCount = 0;
    for (std::int32_t Slot = 0; Slot < Wanted && Slot < GalaxyMaxDepositsPerBody; ++Slot)
    {
        const std::size_t Pick = PickWeighted(Rng, Weights.data(), TableCount);
        if (Weights[Pick] <= 0)
        {
            break;
        }
        const ResourceEntry& Entry = Table[Pick];
        // 同一天体不重复同一矿种：抽中后把权重清零。
        Weights[Pick] = 0;
        Out[OutCount].ItemKey = Entry.ItemKey;
        Out[OutCount].Richness =
            static_cast<std::uint8_t>(Rng.Range(1, static_cast<std::int32_t>(Entry.MaxRichness)));
        ++OutCount;
    }
}

GalaxyPlanet BuildWildPlanet(World::Sim::Random& Rng, GalaxyStarClass Star, std::size_t Rank,
                             std::size_t Count)
{
    GalaxyPlanet Planet;
    Planet.Rank = static_cast<std::uint8_t>(Rank);
    Planet.Kind = RollPlanetKind(Rng, Star, BucketOf(Rank, Count));
    switch (Planet.Kind)
    {
    case GalaxyPlanetKind::Rocky:
    {
        Planet.SizeTier = static_cast<std::uint8_t>(Rng.Range(1, 3));
        const std::int32_t Wanted = Rng.ChancePercent(30) ? 0 : (Rng.ChancePercent(65) ? 1 : 2);
        RollDeposits(Rng, RockyResources.data(), RockyResources.size(), Wanted,
                     Planet.DepositCount, Planet.Deposits);
        break;
    }
    case GalaxyPlanetKind::Lava:
        Planet.SizeTier = static_cast<std::uint8_t>(Rng.Range(1, 3));
        RollDeposits(Rng, LavaResources.data(), LavaResources.size(), Rng.Range(1, 2),
                     Planet.DepositCount, Planet.Deposits);
        break;
    case GalaxyPlanetKind::Ice:
        Planet.SizeTier = static_cast<std::uint8_t>(Rng.Range(1, 3));
        RollDeposits(Rng, IceResources.data(), IceResources.size(), Rng.Range(1, 2),
                     Planet.DepositCount, Planet.Deposits);
        break;
    case GalaxyPlanetKind::GasGiant:
        Planet.SizeTier = static_cast<std::uint8_t>(Rng.Range(3, 4));
        RollDeposits(Rng, GasResources.data(), GasResources.size(), 1, Planet.DepositCount,
                     Planet.Deposits);
        break;
    }
    return Planet;
}

GalaxyBelt BuildBelt(World::Sim::Random& Rng, std::uint8_t Rank)
{
    GalaxyBelt Belt;
    Belt.Rank = Rank;
    RollDeposits(Rng, BeltResources.data(), BeltResources.size(), Rng.Range(1, 2),
                 Belt.DepositCount, Belt.Deposits);
    return Belt;
}

/// 固定的起步行星（家星系用）：主矿在前，伴生矿可选。
GalaxyPlanet FixedPlanet(std::uint8_t Rank, GalaxyPlanetKind Kind, std::uint8_t SizeTier,
                         const char* KeyA, std::uint8_t RichA, const char* KeyB = nullptr,
                         std::uint8_t RichB = 0)
{
    GalaxyPlanet Planet;
    Planet.Rank = Rank;
    Planet.Kind = Kind;
    Planet.SizeTier = SizeTier;
    Planet.Deposits[0].ItemKey = KeyA;
    Planet.Deposits[0].Richness = RichA;
    Planet.DepositCount = 1;
    if (KeyB != nullptr)
    {
        Planet.Deposits[1].ItemKey = KeyB;
        Planet.Deposits[1].Richness = RichB;
        Planet.DepositCount = 2;
    }
    return Planet;
}

void BuildWildBodies(World::Sim::Random& Rng, GalaxySystem& Sys)
{
    // 行星数：普通恒星 0..6（两个 0..3 相加，偏少）；次恒星 / 遗迹各自上限。
    std::size_t Count = 0;
    switch (Sys.Star)
    {
    case GalaxyStarClass::BlackHole:
        Count = 0;
        break;
    case GalaxyStarClass::NeutronStar:
        Count = static_cast<std::size_t>(Rng.Range(0, 1));
        break;
    case GalaxyStarClass::WhiteDwarf:
    case GalaxyStarClass::BrownDwarf:
        Count = static_cast<std::size_t>(Rng.Range(0, 2));
        break;
    default:
        Count = static_cast<std::size_t>(Rng.Range(0, 3) + Rng.Range(0, 3));
        break;
    }
    Sys.PlanetCount = static_cast<std::uint8_t>(Count);
    for (std::size_t I = 0; I < Count; ++I)
    {
        Sys.Planets[I] = BuildWildPlanet(Rng, Sys.Star, I, Count);
    }
    Sys.BeltCount = 0;
    if (Sys.Star == GalaxyStarClass::BlackHole)
    {
        // 吸积盘：紧贴事件视界外侧，只有一条带（稀有矿 + 反物质）。
        GalaxyBelt Disk;
        Disk.Rank = 0;
        RollDeposits(Rng, AccretionResources.data(), AccretionResources.size(), Rng.Range(1, 2),
                     Disk.DepositCount, Disk.Deposits);
        Sys.Belts[0] = Disk;
        Sys.BeltCount = 1;
        return;
    }
    if (Sys.Star == GalaxyStarClass::WhiteDwarf)
    {
        // 金属碎屑盘：白矮星周围必有一条带（金属污染白矮星的观测特征）。
        Sys.Belts[0] = BuildBelt(
            Rng, static_cast<std::uint8_t>(Rng.Range(0, static_cast<std::int32_t>(Count))));
        Sys.BeltCount = 1;
        return;
    }
    if (Sys.Star == GalaxyStarClass::NeutronStar)
    {
        // 中子星：超新星之后没有保留下来的带。
        return;
    }
    if (Rng.ChancePercent(35))
    {
        Sys.Belts[0] = BuildBelt(Rng, static_cast<std::uint8_t>(Rng.Range(0, static_cast<std::int32_t>(Count))));
        Sys.BeltCount = 1;
        if (Rng.ChancePercent(15))
        {
            Sys.Belts[1] = BuildBelt(Rng, static_cast<std::uint8_t>(Rng.Range(0, static_cast<std::int32_t>(Count))));
            Sys.BeltCount = 2;
        }
    }
}

/// 家星系：固定的起步配置（铁、钛、氦-3 都在伸手可及的位置），其余行星随机。
void BuildHomeBodies(World::Sim::Random& Rng, GalaxySystem& Sys)
{
    const std::size_t Count = static_cast<std::size_t>(Rng.Range(4, 6));
    Sys.PlanetCount = static_cast<std::uint8_t>(Count);
    Sys.Planets[0] = FixedPlanet(0, GalaxyPlanetKind::Rocky, 2, "magnetite_ore", 3, "chalcopyrite_ore", 2);
    Sys.Planets[1] = FixedPlanet(1, GalaxyPlanetKind::Rocky, 2, "titanium_ore", 2, "magnetite_ore", 2);
    Sys.Planets[2] = FixedPlanet(2, GalaxyPlanetKind::Rocky, 1, "stone", 3);
    Sys.Planets[3] = FixedPlanet(3, GalaxyPlanetKind::GasGiant, 4, "helium3", 3);
    for (std::size_t I = 4; I < Count; ++I)
    {
        Sys.Planets[I] = BuildWildPlanet(Rng, Sys.Star, I, Count);
    }

    // 家的小行星带（槽 2，位于第 2 颗岩质行星之后）：钛 + 稀有矿，给 T2 小行星探测起步。
    GalaxyBelt Belt;
    Belt.Rank = 2;
    Belt.Deposits[0].ItemKey = "titanium_ore";
    Belt.Deposits[0].Richness = 2;
    Belt.Deposits[1].ItemKey = "monazite_ore";
    Belt.Deposits[1].Richness = 1;
    Belt.DepositCount = 2;
    Sys.Belts[0] = Belt;
    Sys.BeltCount = 1;
}

/// 作为校验和的一部分：字节级混合，字符串以 0x100 收尾（与任何字节值不冲突）。
void MixText(std::uint64_t& Hash, const char* Text) noexcept
{
    if (Text != nullptr)
    {
        for (const char* P = Text; *P != '\0'; ++P)
        {
            Hash = World::Sim::HashCombine64(Hash, static_cast<std::uint8_t>(*P));
        }
    }
    Hash = World::Sim::HashCombine64(Hash, 0x100u);
}

std::string DepositsText(std::uint8_t Count, const DepositArray& Deposits)
{
    std::string Text;
    const std::size_t Used = static_cast<std::size_t>(Count);
    for (std::size_t I = 0; I < Used; ++I)
    {
        if (!Text.empty())
        {
            Text += ", ";
        }
        Text += Deposits[I].ItemKey;
        Text += "*" + std::to_string(Deposits[I].Richness);
    }
    return Text.empty() ? std::string("-") : Text;
}

std::string LaneListText(const GalaxyMap& Map, std::uint16_t Id)
{
    std::string Text = "[";
    bool bFirst = true;
    for (const GalaxyLane& Lane : Map.Lanes)
    {
        std::uint16_t Other = 0xFFFFu;
        if (Lane.A == Id)
        {
            Other = Lane.B;
        }
        else if (Lane.B == Id)
        {
            Other = Lane.A;
        }
        if (Other == 0xFFFFu)
        {
            continue;
        }
        if (!bFirst)
        {
            Text += ",";
        }
        Text += std::to_string(Other);
        bFirst = false;
    }
    Text += "]";
    return Text;
}

std::string PadId(std::uint16_t Id)
{
    return std::to_string(1000 + static_cast<int>(Id)).substr(1);
}

} // namespace

const char* GalaxyStarClassKey(GalaxyStarClass Star) noexcept
{
    switch (Star)
    {
    case GalaxyStarClass::RedDwarf:
        return "red_dwarf";
    case GalaxyStarClass::Orange:
        return "orange";
    case GalaxyStarClass::Yellow:
        return "yellow";
    case GalaxyStarClass::White:
        return "white";
    case GalaxyStarClass::Blue:
        return "blue";
    case GalaxyStarClass::BrownDwarf:
        return "brown_dwarf";
    case GalaxyStarClass::WhiteDwarf:
        return "white_dwarf";
    case GalaxyStarClass::NeutronStar:
        return "neutron_star";
    case GalaxyStarClass::BlackHole:
        return "black_hole";
    }
    return "unknown";
}

bool GalaxyStarIsRemnant(GalaxyStarClass Star) noexcept
{
    return Star == GalaxyStarClass::WhiteDwarf || Star == GalaxyStarClass::NeutronStar ||
           Star == GalaxyStarClass::BlackHole;
}

std::int32_t GalaxyStarOutputPercent(GalaxyStarClass Star) noexcept
{
    const std::size_t Index = static_cast<std::size_t>(Star);
    return Index < StarOutputPercent.size() ? StarOutputPercent[Index] : 0;
}

const char* GalaxyPlanetKindKey(GalaxyPlanetKind Kind) noexcept
{
    switch (Kind)
    {
    case GalaxyPlanetKind::Rocky:
        return "rocky";
    case GalaxyPlanetKind::Lava:
        return "lava";
    case GalaxyPlanetKind::Ice:
        return "ice";
    case GalaxyPlanetKind::GasGiant:
        return "gas_giant";
    }
    return "unknown";
}

const char* GalaxyNebulaKindKey(GalaxyNebulaKind Kind) noexcept
{
    switch (Kind)
    {
    case GalaxyNebulaKind::Emission:
        return "emission";
    case GalaxyNebulaKind::Planetary:
        return "planetary";
    case GalaxyNebulaKind::SupernovaRemnant:
        return "supernova_remnant";
    case GalaxyNebulaKind::Dark:
        return "dark";
    }
    return "unknown";
}

std::uint64_t GalaxyMap::Checksum() const noexcept
{
    std::uint64_t Hash = GalaxyChecksumBasis;
    const auto Mix = [&Hash](std::uint64_t Value)
    { Hash = World::Sim::HashCombine64(Hash, Value); };
    const auto MixInt = [&Mix](std::int64_t Value)
    { Mix(static_cast<std::uint64_t>(Value)); };
    const auto MixDeposits = [&Hash](std::uint8_t Count, const DepositArray& Deposits)
    {
        Hash = World::Sim::HashCombine64(Hash, Count);
        const std::size_t Used = static_cast<std::size_t>(Count);
        for (std::size_t I = 0; I < Used; ++I)
        {
            MixText(Hash, Deposits[I].ItemKey);
            Hash = World::Sim::HashCombine64(Hash, Deposits[I].Richness);
        }
    };

    Mix(Seed);
    Mix(AlgorithmVersion);
    MixInt(RadiusUnits);
    MixInt(MinSeparationUnits);
    Mix(HomeId);
    Mix(Systems.size());
    for (const GalaxySystem& Sys : Systems)
    {
        Mix(Sys.Id);
        MixInt(Sys.X);
        MixInt(Sys.Y);
        Mix(static_cast<std::uint8_t>(Sys.Star));
        Mix(Sys.bHome ? 1u : 0u);
        MixText(Hash, Sys.Name.c_str());
        Mix(Sys.PlanetCount);
        for (std::size_t I = 0; I < static_cast<std::size_t>(Sys.PlanetCount); ++I)
        {
            const GalaxyPlanet& Planet = Sys.Planets[I];
            Mix(Planet.Rank);
            Mix(static_cast<std::uint8_t>(Planet.Kind));
            Mix(Planet.SizeTier);
            MixDeposits(Planet.DepositCount, Planet.Deposits);
        }
        Mix(Sys.BeltCount);
        for (std::size_t I = 0; I < static_cast<std::size_t>(Sys.BeltCount); ++I)
        {
            const GalaxyBelt& Belt = Sys.Belts[I];
            Mix(Belt.Rank);
            MixDeposits(Belt.DepositCount, Belt.Deposits);
        }
    }
    Mix(Lanes.size());
    for (const GalaxyLane& Lane : Lanes)
    {
        Mix(Lane.A);
        Mix(Lane.B);
        Mix(Lane.Distance);
        Mix(Lane.TravelTicks);
    }
    Mix(Nebulae.size());
    for (const GalaxyNebula& Neb : Nebulae)
    {
        Mix(Neb.Id);
        Mix(Neb.HostId);
        Mix(static_cast<std::uint8_t>(Neb.Kind));
        MixInt(Neb.X);
        MixInt(Neb.Y);
        MixInt(Neb.RadiusUnits);
        Mix(Neb.Density);
        MixText(Hash, Neb.Deposit.ItemKey);
        Mix(Neb.Deposit.Richness);
        MixText(Hash, Neb.Name.c_str());
    }
    return Hash;
}

GalaxyMap GenerateGalaxy(const GalaxyConfig& Config)
{
    GalaxyMap Map;
    Map.Seed = Config.Seed;
    Map.AlgorithmVersion = GalaxyAlgorithmVersion;

    const std::int32_t Radius =
        std::clamp(Config.RadiusUnits, GalaxyMinRadiusUnits, GalaxyMaxRadiusUnits);
    const std::int32_t Separation =
        std::clamp(Config.MinSeparationUnits, GalaxyMinSeparationUnits, Radius / 2);
    const std::int32_t Wanted =
        std::clamp(Config.SystemCount, GalaxyMinSystems, GalaxyMaxSystems);
    Map.RadiusUnits = Radius;
    Map.MinSeparationUnits = Separation;

    World::Sim::Random Rng(World::Sim::Hash64(static_cast<std::uint64_t>(Config.Seed), GalaxySeedSalt));

    // ---- 1. 放星：圆盘拒绝采样，中心略密（边缘保留率 50%），最小间距保证不重叠 ----
    struct FPoint
    {
        std::int32_t X = 0;
        std::int32_t Y = 0;
        std::int64_t R2 = 0;
    };
    const std::int64_t R2Limit = static_cast<std::int64_t>(Radius) * Radius;
    const std::int64_t Sep2 = static_cast<std::int64_t>(Separation) * Separation;
    std::vector<FPoint> Points;
    Points.reserve(static_cast<std::size_t>(Wanted));
    const std::int32_t AttemptLimit = Wanted * 400;
    for (std::int32_t Attempt = 0;
         Attempt < AttemptLimit && static_cast<std::int32_t>(Points.size()) < Wanted; ++Attempt)
    {
        const std::int32_t X = Rng.Range(-Radius, Radius);
        const std::int32_t Y = Rng.Range(-Radius, Radius);
        const std::int64_t D2 = static_cast<std::int64_t>(X) * X + static_cast<std::int64_t>(Y) * Y;
        if (D2 > R2Limit)
        {
            continue;
        }
        // 保留概率 = (2R² - D²) / 2R²：中心 100%，边缘 50%。
        const std::int32_t Keep = Rng.Range(0, static_cast<std::int32_t>(2 * R2Limit - 1));
        if (Keep < D2)
        {
            continue;
        }
        bool bTooClose = false;
        for (const FPoint& Other : Points)
        {
            const std::int64_t DX = static_cast<std::int64_t>(X) - Other.X;
            const std::int64_t DY = static_cast<std::int64_t>(Y) - Other.Y;
            if (DX * DX + DY * DY < Sep2)
            {
                bTooClose = true;
                break;
            }
        }
        if (!bTooClose)
        {
            Points.push_back(FPoint{X, Y, D2});
        }
    }
    if (Points.empty())
    {
        // 理论上不可达（第一次采样必然通过间距检查），但保持函数总有输出。
        Points.push_back(FPoint{0, 0, 0});
    }
    // ---- 2. 按到中心距离排序：Id 0 = 离中心最近的系统 = 家 ----
    std::sort(Points.begin(), Points.end(),
              [](const FPoint& Left, const FPoint& Right)
              {
                  if (Left.R2 != Right.R2)
                  {
                      return Left.R2 < Right.R2;
                  }
                  if (Left.X != Right.X)
                  {
                      return Left.X < Right.X;
                  }
                  return Left.Y < Right.Y;
              });

    // ---- 3a. 恒星类型：先按配额抽定稀有天体的位置，其余系统在循环中按权重抽取 ----
    const std::size_t Total = Points.size();
    std::vector<std::int32_t> PlannedStar(Total, -1);
    PlannedStar[0] = static_cast<std::int32_t>(GalaxyStarClass::Yellow);
    for (const RemnantQuota& Quota : RemnantQuotas)
    {
        if (static_cast<std::int32_t>(Total) < Quota.MinSystems)
        {
            continue;
        }
        std::size_t Slot = Total;
        for (std::int32_t Attempt = 0; Attempt < 64 && Slot == Total; ++Attempt)
        {
            const std::size_t Candidate =
                static_cast<std::size_t>(Rng.Range(1, static_cast<std::int32_t>(Total) - 1));
            if (PlannedStar[Candidate] < 0)
            {
                Slot = Candidate;
            }
        }
        for (std::size_t Scan = 1; Scan < Total && Slot == Total; ++Scan)
        {
            if (PlannedStar[Scan] < 0)
            {
                Slot = Scan;
            }
        }
        if (Slot < Total)
        {
            PlannedStar[Slot] = static_cast<std::int32_t>(Quota.Star);
        }
    }

    Map.Systems.reserve(Total);
    for (std::size_t Index = 0; Index < Total; ++Index)
    {
        GalaxySystem Sys;
        Sys.Id = static_cast<std::uint16_t>(Index);
        Sys.X = Points[Index].X;
        Sys.Y = Points[Index].Y;
        Sys.bHome = Index == 0;
        Sys.Name = RollName(Rng, Sys.Id);
        // ---- 3b. 恒星 + 天体 ----
        if (Sys.bHome)
        {
            Sys.Star = GalaxyStarClass::Yellow;
            BuildHomeBodies(Rng, Sys);
        }
        else
        {
            Sys.Star = PlannedStar[Index] >= 0 ? static_cast<GalaxyStarClass>(PlannedStar[Index])
                                               : RollStar(Rng);
            BuildWildBodies(Rng, Sys);
        }
        Map.Systems.push_back(std::move(Sys));
    }
    Map.HomeId = 0;

    // ---- 4. 航线：Prim 最小生成树（连通）+ 每个系统连最近 2 个邻居 ----
    const std::size_t N = Map.Systems.size();
    if (N >= 2)
    {
        const auto Dist2 = [&Map](std::size_t A, std::size_t B) -> std::int64_t
        {
            const std::int64_t DX = static_cast<std::int64_t>(Map.Systems[A].X) - Map.Systems[B].X;
            const std::int64_t DY = static_cast<std::int64_t>(Map.Systems[A].Y) - Map.Systems[B].Y;
            return DX * DX + DY * DY;
        };
        std::vector<std::vector<bool>> Linked(N, std::vector<bool>(N, false));
        const auto Link = [&Linked](std::size_t A, std::size_t B)
        {
            Linked[A][B] = true;
            Linked[B][A] = true;
        };

        std::vector<bool> InTree(N, false);
        std::vector<std::int64_t> Best(N, std::numeric_limits<std::int64_t>::max());
        std::vector<std::size_t> BestFrom(N, N);
        Best[0] = 0;
        for (std::size_t Step = 0; Step < N; ++Step)
        {
            std::size_t U = N;
            for (std::size_t V = 0; V < N; ++V)
            {
                if (!InTree[V] && (U == N || Best[V] < Best[U]))
                {
                    U = V;
                }
            }
            InTree[U] = true;
            if (BestFrom[U] != N)
            {
                Link(BestFrom[U], U);
            }
            for (std::size_t V = 0; V < N; ++V)
            {
                if (InTree[V])
                {
                    continue;
                }
                const std::int64_t D = Dist2(U, V);
                if (D < Best[V])
                {
                    Best[V] = D;
                    BestFrom[V] = U;
                }
            }
        }

        for (std::size_t I = 0; I < N; ++I)
        {
            std::vector<std::size_t> Order;
            Order.reserve(N - 1);
            for (std::size_t J = 0; J < N; ++J)
            {
                if (J != I)
                {
                    Order.push_back(J);
                }
            }
            std::sort(Order.begin(), Order.end(),
                      [&](std::size_t Left, std::size_t Right)
                      {
                          const std::int64_t DL = Dist2(I, Left);
                          const std::int64_t DR = Dist2(I, Right);
                          if (DL != DR)
                          {
                              return DL < DR;
                          }
                          return Left < Right;
                      });
            const std::size_t Take = std::min(NearestLaneCount, Order.size());
            for (std::size_t K = 0; K < Take; ++K)
            {
                if (!Linked[I][Order[K]])
                {
                    Link(I, Order[K]);
                }
            }
        }

        for (std::size_t A = 0; A < N; ++A)
        {
            for (std::size_t B = A + 1; B < N; ++B)
            {
                if (!Linked[A][B])
                {
                    continue;
                }
                GalaxyLane Lane;
                Lane.A = static_cast<std::uint16_t>(A);
                Lane.B = static_cast<std::uint16_t>(B);
                Lane.Distance = static_cast<std::uint32_t>(ISqrt64(Dist2(A, B)));
                const std::int32_t Ticks =
                    GalaxyLaneTravelTicks(static_cast<std::int32_t>(Lane.Distance));
                Lane.TravelTicks = static_cast<std::uint16_t>(std::min<std::int32_t>(Ticks, 0xFFFF));
                Map.Lanes.push_back(Lane);
            }
        }
    }

    // ---- 5. 星云：挂在与成因对应的天体上（每个天体至多一个），没有宿主则自由漂浮 ----
    const std::int32_t NebulaWanted = std::clamp(Config.NebulaCount, 0, GalaxyMaxNebulae);
    std::vector<bool> Hosted(N, false);
    for (std::int32_t I = 0; I < NebulaWanted; ++I)
    {
        GalaxyNebula Neb;
        Neb.Id = static_cast<std::uint16_t>(I);
        Neb.Kind = static_cast<GalaxyNebulaKind>(
            PickWeighted(Rng, NebulaKindWeights.data(), NebulaKindWeights.size()));
        Neb.Density = static_cast<std::uint8_t>(Rng.Range(1, 3));

        std::vector<std::size_t> Hosts;
        if (Neb.Kind != GalaxyNebulaKind::Dark)
        {
            for (std::size_t J = 0; J < N; ++J)
            {
                if (!Hosted[J] && !Map.Systems[J].bHome &&
                    NebulaHostMatches(Neb.Kind, Map.Systems[J].Star))
                {
                    Hosts.push_back(J);
                }
            }
        }

        if (!Hosts.empty())
        {
            const std::size_t Pick = Hosts[static_cast<std::size_t>(
                Rng.Range(0, static_cast<std::int32_t>(Hosts.size()) - 1))];
            Hosted[Pick] = true;
            Neb.HostId = static_cast<std::uint16_t>(Pick);
            Neb.X = Map.Systems[Pick].X;
            Neb.Y = Map.Systems[Pick].Y;
        }
        else
        {
            // 无宿主：行星状 / 超新星星云退化为暗星云；发射星云保持自由漂浮。
            if (Neb.Kind == GalaxyNebulaKind::Planetary ||
                Neb.Kind == GalaxyNebulaKind::SupernovaRemnant)
            {
                Neb.Kind = GalaxyNebulaKind::Dark;
            }
            // 自由漂浮：圆盘 90% 半径内拒绝采样，失败则落在原点。
            const std::int32_t Edge = Radius * 9 / 10;
            const std::int64_t Edge2 = static_cast<std::int64_t>(Edge) * Edge;
            bool bPlaced = false;
            for (std::int32_t Attempt = 0; Attempt < 64 && !bPlaced; ++Attempt)
            {
                Neb.X = Rng.Range(-Edge, Edge);
                Neb.Y = Rng.Range(-Edge, Edge);
                bPlaced = static_cast<std::int64_t>(Neb.X) * Neb.X +
                              static_cast<std::int64_t>(Neb.Y) * Neb.Y <=
                          Edge2;
            }
            if (!bPlaced)
            {
                Neb.X = 0;
                Neb.Y = 0;
            }
        }

        Neb.RadiusUnits = NebulaBaseRadius[static_cast<std::size_t>(Neb.Kind)] +
                          static_cast<std::int32_t>(Neb.Density) * 6 + Rng.Range(0, 15);
        switch (Neb.Kind)
        {
        case GalaxyNebulaKind::Emission:
            Neb.Deposit.ItemKey = "helium3";
            Neb.Deposit.Richness = static_cast<std::uint8_t>(Neb.Density + 1);
            break;
        case GalaxyNebulaKind::Planetary:
            Neb.Deposit.ItemKey = "helium3";
            Neb.Deposit.Richness = static_cast<std::uint8_t>(Rng.Range(1, 2));
            break;
        case GalaxyNebulaKind::SupernovaRemnant:
            Neb.Deposit.ItemKey = "monazite_ore";
            Neb.Deposit.Richness = static_cast<std::uint8_t>(Rng.Range(1, 3));
            break;
        case GalaxyNebulaKind::Dark:
            Neb.Deposit.ItemKey = "stone";
            Neb.Deposit.Richness = static_cast<std::uint8_t>(Rng.Range(1, 2));
            break;
        }
        const std::size_t Prefix = static_cast<std::size_t>(
            Rng.Range(0, static_cast<std::int32_t>(NebulaPrefixes.size()) - 1));
        // 编号 = 生成序号 + 1（两位零填充），保证同图内唯一。
        Neb.Name = std::string(NebulaPrefixes[Prefix]) + "-N" +
                   std::to_string(100 + I + 1).substr(1);
        Map.Nebulae.push_back(Neb);
    }

    return Map;
}

std::int32_t GalaxyLaneTravelTicks(std::int32_t DistanceUnits) noexcept
{
    return std::max(GalaxyLaneMinTicks, DistanceUnits * GalaxyLaneTicksPerUnit);
}

bool IsGalaxyConnected(const GalaxyMap& Map) noexcept
{
    const std::size_t N = Map.Systems.size();
    if (N <= 1)
    {
        return true;
    }
    std::vector<bool> Seen(N, false);
    std::vector<std::size_t> Queue;
    Queue.reserve(N);
    const std::size_t Home = Map.HomeId;
    const std::size_t Start = Home < N ? Home : 0;
    Seen[Start] = true;
    Queue.push_back(Start);
    for (std::size_t Head = 0; Head < Queue.size(); ++Head)
    {
        const std::size_t U = Queue[Head];
        for (const GalaxyLane& Lane : Map.Lanes)
        {
            const std::size_t A = Lane.A;
            const std::size_t B = Lane.B;
            if (A >= N || B >= N)
            {
                continue;
            }
            std::size_t V = N;
            if (A == U)
            {
                V = B;
            }
            else if (B == U)
            {
                V = A;
            }
            if (V < N && !Seen[V])
            {
                Seen[V] = true;
                Queue.push_back(V);
            }
        }
    }
    return Queue.size() == N;
}

GalaxyRoute FindGalaxyRoute(const GalaxyMap& Map, std::uint16_t From, std::uint16_t To)
{
    GalaxyRoute Route;
    const std::size_t N = Map.Systems.size();
    const std::size_t Src = From;
    const std::size_t Dst = To;
    if (Src >= N || Dst >= N)
    {
        return Route;
    }
    if (Src == Dst)
    {
        Route.bFound = true;
        Route.Path.push_back(From);
        return Route;
    }

    constexpr std::int64_t Unreached = std::numeric_limits<std::int64_t>::max();
    std::vector<std::int64_t> Dist(N, Unreached);
    std::vector<std::size_t> Prev(N, N);
    std::vector<bool> Done(N, false);
    Dist[Src] = 0;
    for (;;)
    {
        std::size_t U = N;
        for (std::size_t V = 0; V < N; ++V)
        {
            if (!Done[V] && Dist[V] != Unreached && (U == N || Dist[V] < Dist[U]))
            {
                U = V;
            }
        }
        if (U == N)
        {
            break;
        }
        Done[U] = true;
        if (U == Dst)
        {
            break;
        }
        for (const GalaxyLane& Lane : Map.Lanes)
        {
            const std::size_t A = Lane.A;
            const std::size_t B = Lane.B;
            if (A >= N || B >= N)
            {
                continue;
            }
            std::size_t V = N;
            if (A == U)
            {
                V = B;
            }
            else if (B == U)
            {
                V = A;
            }
            if (V == N || Done[V])
            {
                continue;
            }
            const std::int64_t Candidate = Dist[U] + Lane.TravelTicks;
            if (Candidate < Dist[V])
            {
                Dist[V] = Candidate;
                Prev[V] = U;
            }
        }
    }

    if (Dist[Dst] == Unreached)
    {
        return Route;
    }
    std::vector<std::size_t> Reverse;
    std::size_t Cur = Dst;
    for (;;)
    {
        Reverse.push_back(Cur);
        if (Cur == Src)
        {
            break;
        }
        Cur = Prev[Cur];
    }
    Route.Path.reserve(Reverse.size());
    for (auto It = Reverse.rbegin(); It != Reverse.rend(); ++It)
    {
        Route.Path.push_back(static_cast<std::uint16_t>(*It));
    }
    Route.TravelTicks = static_cast<std::int32_t>(Dist[Dst]);
    Route.bFound = true;
    return Route;
}

std::string FormatGalaxyText(const GalaxyMap& Map, std::int32_t MaxSystems)
{
    std::string Out;
    Out += "GALAXY seed=" + std::to_string(Map.Seed) + " algo=v" +
           std::to_string(Map.AlgorithmVersion) + " systems=" +
           std::to_string(Map.Systems.size()) + " lanes=" + std::to_string(Map.Lanes.size()) +
           " nebulae=" + std::to_string(Map.Nebulae.size()) +
           " radius=" + std::to_string(Map.RadiusUnits) +
           " checksum=" + std::to_string(Map.Checksum()) + "\n";

    const std::size_t Limit = std::min<std::size_t>(
        Map.Systems.size(), static_cast<std::size_t>(std::max(0, MaxSystems)));
    for (std::size_t I = 0; I < Limit; ++I)
    {
        const GalaxySystem& Sys = Map.Systems[I];
        Out += "#" + PadId(Sys.Id) + " " + Sys.Name + (Sys.bHome ? " [HOME]" : "") +
               " star=" + GalaxyStarClassKey(Sys.Star) + " pos=(" + std::to_string(Sys.X) +
               "," + std::to_string(Sys.Y) + ") lanes=" + LaneListText(Map, Sys.Id) + "\n";
        for (std::size_t P = 0; P < static_cast<std::size_t>(Sys.PlanetCount); ++P)
        {
            const GalaxyPlanet& Planet = Sys.Planets[P];
            Out += "  p" + std::to_string(Planet.Rank) + " " +
                   GalaxyPlanetKindKey(Planet.Kind) + " size=" + std::to_string(Planet.SizeTier) +
                   " : " + DepositsText(Planet.DepositCount, Planet.Deposits) + "\n";
        }
        for (std::size_t B = 0; B < static_cast<std::size_t>(Sys.BeltCount); ++B)
        {
            const GalaxyBelt& Belt = Sys.Belts[B];
            Out += "  belt@" + std::to_string(Belt.Rank) + " : " +
                   DepositsText(Belt.DepositCount, Belt.Deposits) + "\n";
        }
    }
    for (const GalaxyNebula& Neb : Map.Nebulae)
    {
        Out += "NEBULA " + Neb.Name + " kind=" + GalaxyNebulaKindKey(Neb.Kind) + " host=" +
               (Neb.HostId == GalaxyNoHost ? std::string("-") : "#" + PadId(Neb.HostId)) +
               " pos=(" + std::to_string(Neb.X) + "," + std::to_string(Neb.Y) + ") r=" +
               std::to_string(Neb.RadiusUnits) + " density=" + std::to_string(Neb.Density) +
               " : " + Neb.Deposit.ItemKey + "*" + std::to_string(Neb.Deposit.Richness) + "\n";
    }
    return Out;
}

} // namespace World::Space
