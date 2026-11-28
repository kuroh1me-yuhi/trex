// world - SG1 随机星系生成单元测试（引擎无关，纯 Core）。
//
// 覆盖：
//   1. 确定性：同种子同图、不同种子不同图；
//   2. 参数夹紧：系统数 / 半径 / 最小间距，夹紧后的值写回 GalaxyMap；
//   3. 几何：全部系统在圆盘内、两两不小于最小间距、Id 按距中心排序；
//   4. 家星系：Id 0、黄矮星、起步矿齐全、离中心最近；
//   5. 天体与矿体：档位、矿种 Key、丰度范围、同天体不重复矿种；
//   6. 航线：连通、无重复、航程 = max(600, 距离×10)、最短路沿航线且代价一致；
//   7. 恒星分布偏向（红矮星多、蓝星少，不含家）；
//   8. 名字：同图内唯一、格式为「音节-三位编号」；
//   9. 校验和：字段敏感 + 算法版本 2 黄金值（回归锁）；
//  10. 文本摘要与连通性破坏检测；
//  11. 现实天体：稀有配额、遗迹 / 褐矮星的天体规则；
//  12. 星云：数量夹紧、挂靠宿主的物理对应、自由漂浮位置。
#include "TestMain.h"

#include "FactoryGame/Core/Space/SpaceGalaxy.h"

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace
{

using World::Space::FindGalaxyRoute;
using World::Space::FormatGalaxyText;
using World::Space::GalaxyConfig;
using World::Space::GalaxyLane;
using World::Space::GalaxyLaneTravelTicks;
using World::Space::GalaxyMap;
using World::Space::GalaxyPlanetKind;
using World::Space::GalaxyRoute;
using World::Space::GalaxyStarClass;
using World::Space::GalaxyStarOutputPercent;
using World::Space::GalaxySystem;
using World::Space::GenerateGalaxy;
using World::Space::IsGalaxyConnected;

/// 测试用种子集合（小、大、边界值混合）。
constexpr std::uint32_t TestSeeds[] = {1u, 2u, 3u, 42u, 99u, 1234u};

/// 算法版本 2 的黄金校验和：seed 42、24 个系统、默认参数（3 个星云）。
/// 改算法必须升 GalaxyAlgorithmVersion 并更新此值，否则旧存档的星图会漂移。
/// 清单第 4 项（GTNH 矿种）：矿体 Key 参与校验和（MixText(Deposits[I].ItemKey)），
/// 矿石物品改名后此值随之更新；生成算法本身未变，版本号仍是 2。
constexpr std::uint64_t GoldenChecksumV2Seed42 = 11789662293609132437ull;

GalaxyConfig MakeConfig(std::uint32_t Seed, std::int32_t Systems = 24)
{
    GalaxyConfig Config;
    Config.Seed = Seed;
    Config.SystemCount = Systems;
    return Config;
}

std::int64_t CenterD2(const GalaxySystem& Sys) noexcept
{
    return static_cast<std::int64_t>(Sys.X) * Sys.X + static_cast<std::int64_t>(Sys.Y) * Sys.Y;
}

std::int64_t Dist2(const GalaxySystem& A, const GalaxySystem& B) noexcept
{
    const std::int64_t DX = static_cast<std::int64_t>(A.X) - B.X;
    const std::int64_t DY = static_cast<std::int64_t>(A.Y) - B.Y;
    return DX * DX + DY * DY;
}

const GalaxyLane* FindLane(const GalaxyMap& Map, std::uint16_t A, std::uint16_t B) noexcept
{
    const std::uint16_t Lo = std::min(A, B);
    const std::uint16_t Hi = std::max(A, B);
    for (const GalaxyLane& Lane : Map.Lanes)
    {
        if (Lane.A == Lo && Lane.B == Hi)
        {
            return &Lane;
        }
    }
    return nullptr;
}

bool IsKnownItemKey(const char* Key)
{
    static const std::set<std::string> Known{"magnetite_ore",     "chalcopyrite_ore", "stone",   "coal",
                                             "titanium_ore", "monazite_ore",   "water",   "helium3",
                                             "antimatter"};
    return Known.count(Key) != 0;
}

} // namespace

TEST("galaxy.same_seed_same_map")
{
    for (std::uint32_t Seed : TestSeeds)
    {
        const GalaxyMap A = GenerateGalaxy(MakeConfig(Seed));
        const GalaxyMap B = GenerateGalaxy(MakeConfig(Seed));
        CHECK(A.Systems.size() == B.Systems.size());
        CHECK(A.Lanes.size() == B.Lanes.size());
        CHECK(A.Checksum() == B.Checksum());
        CHECK(FormatGalaxyText(A, 1000) == FormatGalaxyText(B, 1000));
    }
}

TEST("galaxy.seed_changes_map")
{
    const GalaxyMap A = GenerateGalaxy(MakeConfig(1));
    const GalaxyMap B = GenerateGalaxy(MakeConfig(2));
    CHECK(A.Checksum() != B.Checksum());

    const std::size_t Common = std::min(A.Systems.size(), B.Systems.size());
    bool bPositionDiffers = false;
    for (std::size_t I = 0; I < Common && !bPositionDiffers; ++I)
    {
        bPositionDiffers = A.Systems[I].X != B.Systems[I].X || A.Systems[I].Y != B.Systems[I].Y;
    }
    CHECK(bPositionDiffers);
}

TEST("galaxy.golden_checksum_v2")
{
    const GalaxyMap Map = GenerateGalaxy(MakeConfig(42));
    CHECK(Map.Checksum() == GoldenChecksumV2Seed42);
}

TEST("galaxy.checksum_sensitive_to_fields")
{
    const GalaxyMap Base = GenerateGalaxy(MakeConfig(42));
    const std::uint64_t Sum = Base.Checksum();

    GalaxyMap PosMoved = Base;
    PosMoved.Systems[3].X += 1;
    CHECK(PosMoved.Checksum() != Sum);

    GalaxyMap Renamed = Base;
    Renamed.Systems[5].Name += "x";
    CHECK(Renamed.Checksum() != Sum);

    GalaxyMap LaneChanged = Base;
    LaneChanged.Lanes[0].TravelTicks = static_cast<std::uint16_t>(LaneChanged.Lanes[0].TravelTicks + 1);
    CHECK(LaneChanged.Checksum() != Sum);

    // 家的 planet0 固定为 size 2，改成 3 必然改变校验和。
    GalaxyMap SizeChanged = Base;
    SizeChanged.Systems[0].Planets[0].SizeTier = 3;
    CHECK(SizeChanged.Checksum() != Sum);

    // 星云字段也必须进入校验和（seed 42 默认 3 个星云）。
    REQUIRE(!Base.Nebulae.empty());
    GalaxyMap NebulaChanged = Base;
    NebulaChanged.Nebulae[0].RadiusUnits += 1;
    CHECK(NebulaChanged.Checksum() != Sum);
}

TEST("galaxy.system_count_clamped")
{
    const GalaxyMap Zero = GenerateGalaxy(MakeConfig(7, 0));
    CHECK_EQ(Zero.Systems.size(), static_cast<std::size_t>(1));

    const GalaxyMap Negative = GenerateGalaxy(MakeConfig(7, -5));
    CHECK_EQ(Negative.Systems.size(), static_cast<std::size_t>(1));

    const GalaxyMap Huge = GenerateGalaxy(MakeConfig(7, 1000));
    CHECK_EQ(Huge.Systems.size(), static_cast<std::size_t>(World::Space::GalaxyMaxSystems));
}

TEST("galaxy.positions_in_disc_and_spaced")
{
    for (std::uint32_t Seed : TestSeeds)
    {
        const GalaxyMap Map = GenerateGalaxy(MakeConfig(Seed, 40));
        const std::int64_t R2 = static_cast<std::int64_t>(Map.RadiusUnits) * Map.RadiusUnits;
        const std::int64_t Sep2 =
            static_cast<std::int64_t>(Map.MinSeparationUnits) * Map.MinSeparationUnits;
        const std::size_t N = Map.Systems.size();
        for (std::size_t I = 0; I < N; ++I)
        {
            CHECK(CenterD2(Map.Systems[I]) <= R2);
            CHECK(static_cast<std::size_t>(Map.Systems[I].Id) == I);
            if (I > 0)
            {
                CHECK(CenterD2(Map.Systems[I - 1]) <= CenterD2(Map.Systems[I]));
            }
            for (std::size_t J = I + 1; J < N; ++J)
            {
                CHECK(Dist2(Map.Systems[I], Map.Systems[J]) >= Sep2);
            }
        }
    }
}

TEST("galaxy.home_is_centre_nearest_and_starter")
{
    for (std::uint32_t Seed : TestSeeds)
    {
        const GalaxyMap Map = GenerateGalaxy(MakeConfig(Seed));
        REQUIRE(!Map.Systems.empty());
        const GalaxySystem& Home = Map.Systems[0];
        CHECK(Map.HomeId == 0);
        CHECK(Home.bHome);
        CHECK(Home.Star == GalaxyStarClass::Yellow);
        for (std::size_t I = 1; I < Map.Systems.size(); ++I)
        {
            CHECK(!Map.Systems[I].bHome);
            CHECK(CenterD2(Home) <= CenterD2(Map.Systems[I]));
        }

        CHECK(Home.PlanetCount >= 4 && Home.PlanetCount <= 6);
        CHECK(Home.Planets[0].Kind == GalaxyPlanetKind::Rocky);
        CHECK(Home.Planets[3].Kind == GalaxyPlanetKind::GasGiant);

        std::set<std::string> Keys;
        for (std::size_t P = 0; P < static_cast<std::size_t>(Home.PlanetCount); ++P)
        {
            for (std::size_t D = 0; D < static_cast<std::size_t>(Home.Planets[P].DepositCount); ++D)
            {
                Keys.insert(Home.Planets[P].Deposits[D].ItemKey);
            }
        }
        for (std::size_t B = 0; B < static_cast<std::size_t>(Home.BeltCount); ++B)
        {
            for (std::size_t D = 0; D < static_cast<std::size_t>(Home.Belts[B].DepositCount); ++D)
            {
                Keys.insert(Home.Belts[B].Deposits[D].ItemKey);
            }
        }
        CHECK(Keys.count("magnetite_ore") == 1);
        CHECK(Keys.count("titanium_ore") == 1);
        CHECK(Keys.count("helium3") == 1);
        CHECK(Home.BeltCount >= 1);
    }
}

TEST("galaxy.bodies_well_formed")
{
    for (std::uint32_t Seed : TestSeeds)
    {
        const GalaxyMap Map = GenerateGalaxy(MakeConfig(Seed, 48));
        for (const GalaxySystem& Sys : Map.Systems)
        {
            CHECK(!Sys.Name.empty());
            CHECK(Sys.PlanetCount <= World::Space::GalaxyMaxPlanetsPerSystem);
            CHECK(Sys.BeltCount <= World::Space::GalaxyMaxBeltsPerSystem);

            for (std::size_t P = 0; P < static_cast<std::size_t>(Sys.PlanetCount); ++P)
            {
                const World::Space::GalaxyPlanet& Planet = Sys.Planets[P];
                CHECK(static_cast<std::size_t>(Planet.Rank) == P);
                CHECK(Planet.SizeTier >= 1 && Planet.SizeTier <= 4);
                CHECK(Planet.DepositCount <= World::Space::GalaxyMaxDepositsPerBody);
                if (Planet.Kind == GalaxyPlanetKind::GasGiant)
                {
                    CHECK(Planet.SizeTier >= 3);
                }
                if (Planet.Kind == GalaxyPlanetKind::Lava || Planet.Kind == GalaxyPlanetKind::Ice)
                {
                    CHECK(Planet.DepositCount >= 1);
                }
                for (std::size_t D = 0; D < static_cast<std::size_t>(Planet.DepositCount); ++D)
                {
                    const World::Space::GalaxyDeposit& Dep = Planet.Deposits[D];
                    CHECK(IsKnownItemKey(Dep.ItemKey));
                    CHECK(Dep.Richness >= 1 && Dep.Richness <= World::Space::GalaxyMaxRichness);
                    if (Planet.Kind == GalaxyPlanetKind::GasGiant)
                    {
                        CHECK(std::string(Dep.ItemKey) == "helium3");
                    }
                }
                if (Planet.DepositCount == 2)
                {
                    CHECK(std::string(Planet.Deposits[0].ItemKey) != Planet.Deposits[1].ItemKey);
                }
            }

            for (std::size_t B = 0; B < static_cast<std::size_t>(Sys.BeltCount); ++B)
            {
                const World::Space::GalaxyBelt& Belt = Sys.Belts[B];
                CHECK(Belt.Rank <= Sys.PlanetCount);
                CHECK(Belt.DepositCount >= 1 && Belt.DepositCount <= 2);
                for (std::size_t D = 0; D < static_cast<std::size_t>(Belt.DepositCount); ++D)
                {
                    CHECK(IsKnownItemKey(Belt.Deposits[D].ItemKey));
                    CHECK(Belt.Deposits[D].Richness >= 1 &&
                          Belt.Deposits[D].Richness <= World::Space::GalaxyMaxRichness);
                }
            }
        }
    }
}

TEST("galaxy.lanes_connected_unique_and_timed")
{
    for (std::uint32_t Seed : TestSeeds)
    {
        const GalaxyMap Map = GenerateGalaxy(MakeConfig(Seed, 32));
        const std::size_t N = Map.Systems.size();
        CHECK(IsGalaxyConnected(Map));
        CHECK(Map.Lanes.size() + 1 >= N);

        std::set<std::uint32_t> Seen;
        std::vector<std::size_t> Degree(N, 0);
        for (const GalaxyLane& Lane : Map.Lanes)
        {
            CHECK(Lane.A < Lane.B);
            CHECK(static_cast<std::size_t>(Lane.B) < N);
            if (static_cast<std::size_t>(Lane.B) >= N)
            {
                continue;
            }
            CHECK(Seen.insert(static_cast<std::uint32_t>(Lane.A) * 65536u + Lane.B).second);
            ++Degree[Lane.A];
            ++Degree[Lane.B];

            const std::int64_t D2 = Dist2(Map.Systems[Lane.A], Map.Systems[Lane.B]);
            const std::int64_t D = static_cast<std::int64_t>(Lane.Distance);
            CHECK(D * D <= D2);
            CHECK(D2 < (D + 1) * (D + 1));
            CHECK(static_cast<std::int32_t>(Lane.TravelTicks) ==
                  GalaxyLaneTravelTicks(static_cast<std::int32_t>(Lane.Distance)));
            CHECK(Lane.TravelTicks >= World::Space::GalaxyLaneMinTicks);
        }

        // 每个系统至少连到自己最近的两个邻居（N >= 3 时度数 >= 2）。
        for (std::size_t I = 0; I < N; ++I)
        {
            CHECK(Degree[I] >= std::min<std::size_t>(2, N - 1));
        }
    }
}

TEST("galaxy.routes_follow_lanes")
{
    const GalaxyMap Map = GenerateGalaxy(MakeConfig(42));
    const std::uint16_t N = static_cast<std::uint16_t>(Map.Systems.size());
    for (std::uint16_t To = 0; To < N; ++To)
    {
        const GalaxyRoute Route = FindGalaxyRoute(Map, 0, To);
        CHECK(Route.bFound);
        if (!Route.bFound)
        {
            continue;
        }
        CHECK(!Route.Path.empty());
        CHECK(Route.Path.front() == 0);
        CHECK(Route.Path.back() == To);

        std::int32_t Sum = 0;
        for (std::size_t I = 1; I < Route.Path.size(); ++I)
        {
            const GalaxyLane* Lane = FindLane(Map, Route.Path[I - 1], Route.Path[I]);
            CHECK(Lane != nullptr);
            if (Lane != nullptr)
            {
                Sum += Lane->TravelTicks;
            }
        }
        CHECK_EQ(Route.TravelTicks, Sum);
    }

    const GalaxyRoute Self = FindGalaxyRoute(Map, 3, 3);
    CHECK(Self.bFound);
    CHECK_EQ(Self.Path.size(), static_cast<std::size_t>(1));
    CHECK_EQ(Self.TravelTicks, 0);

    const GalaxyRoute Bad = FindGalaxyRoute(Map, 0, N);
    CHECK(!Bad.bFound);

    const GalaxyRoute AB = FindGalaxyRoute(Map, 2, 17);
    const GalaxyRoute BA = FindGalaxyRoute(Map, 17, 2);
    CHECK_EQ(AB.TravelTicks, BA.TravelTicks);
}

TEST("galaxy.connectivity_detects_break")
{
    GalaxyMap Map = GenerateGalaxy(MakeConfig(42));
    CHECK(IsGalaxyConnected(Map));
    Map.Lanes.clear();
    CHECK(!IsGalaxyConnected(Map));
    CHECK(!FindGalaxyRoute(Map, 0, 5).bFound);

    const GalaxyMap Single = GenerateGalaxy(MakeConfig(42, 1));
    CHECK(IsGalaxyConnected(Single));
    CHECK(Single.Lanes.empty());
}

TEST("galaxy.star_distribution_bias")
{
    std::int64_t Total = 0;
    std::int64_t Red = 0;
    std::int64_t Blue = 0;
    for (std::uint32_t Seed = 1; Seed <= 24; ++Seed)
    {
        const GalaxyMap Map = GenerateGalaxy(MakeConfig(Seed, 64));
        for (const GalaxySystem& Sys : Map.Systems)
        {
            if (Sys.bHome)
            {
                continue;
            }
            ++Total;
            if (Sys.Star == GalaxyStarClass::RedDwarf)
            {
                ++Red;
            }
            if (Sys.Star == GalaxyStarClass::Blue)
            {
                ++Blue;
            }
        }
    }
    CHECK(Total >= 500);
    CHECK(Blue * 100 < Total * 6);
    CHECK(Red * 100 > Total * 45);

    CHECK_EQ(GalaxyStarOutputPercent(GalaxyStarClass::Yellow), 100);
    CHECK_EQ(GalaxyStarOutputPercent(GalaxyStarClass::RedDwarf), 40);
    CHECK_EQ(GalaxyStarOutputPercent(GalaxyStarClass::Blue), 160);
    CHECK_EQ(GalaxyStarOutputPercent(GalaxyStarClass::BrownDwarf), 5);
    CHECK_EQ(GalaxyStarOutputPercent(GalaxyStarClass::WhiteDwarf), 15);
    CHECK_EQ(GalaxyStarOutputPercent(GalaxyStarClass::NeutronStar), 0);
    CHECK_EQ(GalaxyStarOutputPercent(GalaxyStarClass::BlackHole), 0);
    CHECK(World::Space::GalaxyStarIsRemnant(GalaxyStarClass::WhiteDwarf));
    CHECK(World::Space::GalaxyStarIsRemnant(GalaxyStarClass::NeutronStar));
    CHECK(World::Space::GalaxyStarIsRemnant(GalaxyStarClass::BlackHole));
    CHECK(!World::Space::GalaxyStarIsRemnant(GalaxyStarClass::BrownDwarf));
    CHECK(!World::Space::GalaxyStarIsRemnant(GalaxyStarClass::Blue));
}

TEST("galaxy.remnant_quota_and_bodies")
{
    // 默认 24 个系统：白矮星 / 中子星 / 黑洞三类配额都必须出现（每个种子）。
    for (std::uint32_t Seed : TestSeeds)
    {
        const GalaxyMap Map = GenerateGalaxy(MakeConfig(Seed));
        std::int32_t WhiteDwarfs = 0;
        std::int32_t NeutronStars = 0;
        std::int32_t BlackHoles = 0;
        for (const GalaxySystem& Sys : Map.Systems)
        {
            if (Sys.bHome)
            {
                continue;
            }
            switch (Sys.Star)
            {
            case GalaxyStarClass::WhiteDwarf:
            {
                ++WhiteDwarfs;
                // 白矮星：至多 2 颗岩质碎块，必有一条金属碎屑带。
                CHECK(Sys.PlanetCount <= 2);
                for (std::size_t P = 0; P < static_cast<std::size_t>(Sys.PlanetCount); ++P)
                {
                    CHECK(Sys.Planets[P].Kind == GalaxyPlanetKind::Rocky);
                }
                CHECK(Sys.BeltCount == 1);
                for (std::size_t D = 0; D < static_cast<std::size_t>(Sys.Belts[0].DepositCount); ++D)
                {
                    const std::string Key = Sys.Belts[0].Deposits[D].ItemKey;
                    CHECK(Key == "magnetite_ore" || Key == "titanium_ore" || Key == "monazite_ore");
                }
                break;
            }
            case GalaxyStarClass::NeutronStar:
            {
                ++NeutronStars;
                // 中子星：至多 1 颗小行星（岩质或冰），没有带。
                CHECK(Sys.PlanetCount <= 1);
                CHECK(Sys.BeltCount == 0);
                for (std::size_t P = 0; P < static_cast<std::size_t>(Sys.PlanetCount); ++P)
                {
                    CHECK(Sys.Planets[P].Kind == GalaxyPlanetKind::Rocky ||
                          Sys.Planets[P].Kind == GalaxyPlanetKind::Ice);
                }
                break;
            }
            case GalaxyStarClass::BlackHole:
            {
                ++BlackHoles;
                // 黑洞：没有行星，只有紧贴内侧的吸积盘（稀有矿 / 反物质）。
                CHECK(Sys.PlanetCount == 0);
                CHECK(Sys.BeltCount == 1);
                CHECK(Sys.Belts[0].Rank == 0);
                for (std::size_t D = 0; D < static_cast<std::size_t>(Sys.Belts[0].DepositCount); ++D)
                {
                    const std::string Key = Sys.Belts[0].Deposits[D].ItemKey;
                    CHECK(Key == "monazite_ore" || Key == "antimatter");
                }
                break;
            }
            case GalaxyStarClass::BrownDwarf:
            {
                // 褐矮星：至多 2 颗冰 / 气态行星。
                CHECK(Sys.PlanetCount <= 2);
                for (std::size_t P = 0; P < static_cast<std::size_t>(Sys.PlanetCount); ++P)
                {
                    CHECK(Sys.Planets[P].Kind == GalaxyPlanetKind::Ice ||
                          Sys.Planets[P].Kind == GalaxyPlanetKind::GasGiant);
                }
                break;
            }
            default:
                break;
            }
        }
        CHECK(WhiteDwarfs >= 1);
        CHECK(NeutronStars >= 1);
        CHECK(BlackHoles >= 1);
    }
}

TEST("galaxy.nebulae_hosts_and_placement")
{
    for (std::uint32_t Seed : TestSeeds)
    {
        const GalaxyMap Map = GenerateGalaxy(MakeConfig(Seed, 40));
        const std::int64_t R2 = static_cast<std::int64_t>(Map.RadiusUnits) * Map.RadiusUnits;
        std::set<std::uint16_t> UsedHosts;
        std::set<std::string> Names;
        for (std::size_t I = 0; I < Map.Nebulae.size(); ++I)
        {
            const World::Space::GalaxyNebula& Neb = Map.Nebulae[I];
            CHECK(static_cast<std::size_t>(Neb.Id) == I);
            CHECK(!Neb.Name.empty());
            Names.insert(Neb.Name);
            CHECK(Neb.Density >= 1 && Neb.Density <= 3);
            CHECK(Neb.RadiusUnits >= 20 && Neb.RadiusUnits <= 200);
            CHECK(Neb.Deposit.Richness >= 1 && Neb.Deposit.Richness <= World::Space::GalaxyMaxRichness);
            CHECK(IsKnownItemKey(Neb.Deposit.ItemKey));

            if (Neb.HostId == World::Space::GalaxyNoHost)
            {
                // 自由漂浮：中心在圆盘内；只有发射 / 暗星云允许自由漂浮。
                CHECK(static_cast<std::int64_t>(Neb.X) * Neb.X +
                          static_cast<std::int64_t>(Neb.Y) * Neb.Y <=
                      R2);
                CHECK(Neb.Kind == World::Space::GalaxyNebulaKind::Emission ||
                      Neb.Kind == World::Space::GalaxyNebulaKind::Dark);
                continue;
            }

            REQUIRE(Neb.HostId < Map.Systems.size());
            const GalaxySystem& Host = Map.Systems[Neb.HostId];
            CHECK(!Host.bHome);
            CHECK(Neb.X == Host.X && Neb.Y == Host.Y);
            CHECK(UsedHosts.insert(Neb.HostId).second);
            switch (Neb.Kind)
            {
            case World::Space::GalaxyNebulaKind::Emission:
                CHECK(Host.Star == GalaxyStarClass::Blue || Host.Star == GalaxyStarClass::White);
                break;
            case World::Space::GalaxyNebulaKind::Planetary:
                CHECK(Host.Star == GalaxyStarClass::WhiteDwarf);
                break;
            case World::Space::GalaxyNebulaKind::SupernovaRemnant:
                CHECK(Host.Star == GalaxyStarClass::NeutronStar ||
                      Host.Star == GalaxyStarClass::BlackHole);
                break;
            case World::Space::GalaxyNebulaKind::Dark:
                // 暗星云不挂靠任何天体。
                CHECK(false);
                break;
            }
        }
        CHECK(Names.size() == Map.Nebulae.size());
    }
}

TEST("galaxy.nebula_count_clamped")
{
    GalaxyConfig None = MakeConfig(9);
    None.NebulaCount = 0;
    CHECK(GenerateGalaxy(None).Nebulae.empty());

    GalaxyConfig Negative = MakeConfig(9);
    Negative.NebulaCount = -4;
    CHECK(GenerateGalaxy(Negative).Nebulae.empty());

    GalaxyConfig Many = MakeConfig(9);
    Many.NebulaCount = 100;
    CHECK_EQ(GenerateGalaxy(Many).Nebulae.size(),
             static_cast<std::size_t>(World::Space::GalaxyMaxNebulae));

    CHECK_EQ(GenerateGalaxy(MakeConfig(9)).Nebulae.size(), static_cast<std::size_t>(3));
}

TEST("galaxy.names_unique_and_formatted")
{
    for (std::uint32_t Seed : TestSeeds)
    {
        const GalaxyMap Map = GenerateGalaxy(MakeConfig(Seed, 40));
        std::set<std::string> Names;
        for (std::size_t I = 0; I < Map.Systems.size(); ++I)
        {
            const std::string& Name = Map.Systems[I].Name;
            Names.insert(Name);
            CHECK(Name.size() >= 8);
            CHECK(Name.size() >= 4 && Name.substr(Name.size() - 4, 1) == "-");
            const std::string Expected = std::to_string(1000 + static_cast<int>(I) + 1).substr(1);
            CHECK(Name.substr(Name.size() - 3) == Expected);
        }
        CHECK(Names.size() == Map.Systems.size());
    }
}

TEST("galaxy.lane_travel_ticks")
{
    CHECK_EQ(GalaxyLaneTravelTicks(0), 600);
    CHECK_EQ(GalaxyLaneTravelTicks(60), 600);
    CHECK_EQ(GalaxyLaneTravelTicks(61), 610);
    CHECK_EQ(GalaxyLaneTravelTicks(100), 1000);
}

TEST("galaxy.config_clamps_reported")
{
    GalaxyConfig Small;
    Small.Seed = 5;
    Small.SystemCount = 8;
    Small.RadiusUnits = 50;
    Small.MinSeparationUnits = 60;
    const GalaxyMap A = GenerateGalaxy(Small);
    CHECK_EQ(A.RadiusUnits, 100);
    CHECK_EQ(A.MinSeparationUnits, 50);

    GalaxyConfig Large;
    Large.Seed = 5;
    Large.SystemCount = 8;
    Large.RadiusUnits = 5000;
    Large.MinSeparationUnits = 5000;
    const GalaxyMap B = GenerateGalaxy(Large);
    CHECK_EQ(B.RadiusUnits, 2000);
    CHECK_EQ(B.MinSeparationUnits, 1000);
    CHECK(!B.Systems.empty());

    GalaxyConfig Tight;
    Tight.Seed = 5;
    Tight.RadiusUnits = 600;
    Tight.MinSeparationUnits = 1;
    CHECK_EQ(GenerateGalaxy(Tight).MinSeparationUnits, 10);
}

TEST("galaxy.text_summary_has_home")
{
    const GalaxyMap Map = GenerateGalaxy(MakeConfig(42));
    const std::string Text = FormatGalaxyText(Map, 3);
    CHECK(Text.find("GALAXY seed=42") != std::string::npos);
    CHECK(Text.find("[HOME]") != std::string::npos);
    CHECK(Text.find("nebulae=3") != std::string::npos);
    CHECK(Text.find("star=yellow") != std::string::npos);
    CHECK(FormatGalaxyText(Map, 3) == Text);

    std::size_t Lines = 0;
    for (std::size_t Pos = Text.find("\n#"); Pos != std::string::npos; Pos = Text.find("\n#", Pos + 1))
    {
        ++Lines;
    }
    CHECK_EQ(Lines, static_cast<std::size_t>(3));
}
