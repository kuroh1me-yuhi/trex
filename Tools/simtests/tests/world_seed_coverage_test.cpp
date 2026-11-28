// world - 种子覆盖单元测试（引擎无关，纯 Core）。
//
// 目的：证明「任意种子开局」都能拿到锚点，并且 Clean 开局（空世界 + 起始物资）可以落地。
// 对一组种子（由 RandomWorldSeed 确定性生成）：
//   1. FindSeededAnchor 必须找到锚点；
//   2. 以该种子构建 Clean 世界：没有预置机器，起始物资 GiveP1StartingKit 可以发放。
// 失败的种子会在输出里列出来，便于定位。
#include "TestMain.h"

#include "FactoryGame/Core/S7/Inventory.h"
#include "FactoryGame/Core/S7/OreField.h"
#include "FactoryGame/Core/S8/StartingKit.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/SeededAnchor.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace World;
using namespace World::Game;

namespace
{

constexpr std::uint64_t kCoverageSampleCount = 16;

struct FSeedFixture
{
    WorldGen::TerrainGenerator Terrain;
    Sim::SimWorld World;
    FInventory Inventory;
    FOreField Ore;

    explicit FSeedFixture(std::uint32_t Seed) : Terrain(Seed), World(Seed)
    {
        Ore.Initialize(Terrain, Seed);
        World.SetMinerOreProvider(&Ore);
    }
};

} // namespace

TEST("coverage.every_sample_seed_has_anchor")
{
    for (std::uint64_t Index = 1; Index <= kCoverageSampleCount; ++Index)
    {
        const std::uint32_t Seed = RandomWorldSeed(Index * 0x9E3779B97F4A7C15ull);
        WorldGen::TerrainGenerator Terrain(Seed);
        const FSeededAnchor Anchor = FindSeededAnchor(Terrain, Seed);
        if (!Anchor.bFound)
        {
            std::printf("[COVERAGE] seed %u has no anchor\n", Seed);
        }
        CHECK(Anchor.bFound);
    }
}

TEST("coverage.clean_world_builds_at_every_sample_seed")
{
    std::vector<std::string> Failures;
    for (std::uint64_t Index = 1; Index <= kCoverageSampleCount; ++Index)
    {
        const std::uint32_t Seed = RandomWorldSeed(Index * 0x9E3779B97F4A7C15ull);
        WorldGen::TerrainGenerator Terrain(Seed);
        const FSeededAnchor Anchor = FindSeededAnchor(Terrain, Seed);
        if (!Anchor.bFound)
        {
            Failures.push_back("seed " + std::to_string(Seed) + " no anchor");
            continue;
        }
        FSeedFixture Fixture(Seed);
        GiveP1StartingKit(Fixture.Inventory);
        if (!Fixture.World.Machines().empty())
        {
            Failures.push_back("seed " + std::to_string(Seed) + " clean world has preset machines");
        }
    }
    for (const std::string& Line : Failures)
    {
        std::printf("[COVERAGE] %s\n", Line.c_str());
    }
    CHECK(Failures.empty());
}
