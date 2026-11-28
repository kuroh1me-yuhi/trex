// world - 种子随机世界单元测试（引擎无关，纯 Core）。
//
// 覆盖：
//   1. RandomWorldSeed：非零、熵不同则种子不同；
//   2. FindSeededAnchor：锚点是平原、高度 > 0、坡度受限、落在搜索圆内；
//   3. 确定性：同种子同锚点（重新构造地形后仍一致）；
//   4. 分散性：不同种子的锚点大多不同（种子真的决定出生区域）。
#include "TestMain.h"

#include "FactorySim/Core/World/SeededAnchor.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <cstdint>
#include <cstdlib>
#include <set>
#include <utility>

namespace
{

constexpr std::uint32_t kTestSeeds[] = {20261116u, 1u, 7u, 424242u};

} // namespace

TEST("worldseed.random_seed_nonzero_and_varies")
{
    std::set<std::uint32_t> Values;
    for (std::uint64_t Entropy = 0; Entropy < 256; ++Entropy)
    {
        const std::uint32_t Seed = World::Game::RandomWorldSeed(Entropy);
        CHECK(Seed != 0u);
        Values.insert(Seed);
    }
    CHECK(Values.size() > 250u);
    CHECK_EQ(World::Game::RandomWorldSeed(12345u), World::Game::RandomWorldSeed(12345u));
}

TEST("worldseed.anchor_is_plains_and_slope_limited")
{
    for (const std::uint32_t Seed : kTestSeeds)
    {
        const World::WorldGen::TerrainGenerator Terrain(Seed);
        const World::Game::FSeededAnchor Anchor = World::Game::FindSeededAnchor(Terrain, Seed);
        REQUIRE(Anchor.bFound);
        const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(Anchor.TileX, Anchor.TileY);
        CHECK(Sample.ArchetypeId == World::WorldGen::TerrainArchetype::Plains);
        CHECK(Sample.HeightCm > 0);
        CHECK(Sample.SlopeCmPerTile <= 60);
    }
}

TEST("worldseed.anchor_within_search_disc")
{
    for (const std::uint32_t Seed : kTestSeeds)
    {
        const World::WorldGen::TerrainGenerator Terrain(Seed);
        const World::Game::FSeededAnchor Anchor = World::Game::FindSeededAnchor(Terrain, Seed);
        REQUIRE(Anchor.bFound);
        // 起点 ±1024 + 螺旋半径 ≤ 256。
        CHECK(std::abs(Anchor.TileX) <= 1024 + 256);
        CHECK(std::abs(Anchor.TileY) <= 1024 + 256);
    }
}

TEST("worldseed.anchor_is_deterministic")
{
    for (const std::uint32_t Seed : kTestSeeds)
    {
        const World::WorldGen::TerrainGenerator First(Seed);
        const World::WorldGen::TerrainGenerator Second(Seed);
        const World::Game::FSeededAnchor A = World::Game::FindSeededAnchor(First, Seed);
        const World::Game::FSeededAnchor B = World::Game::FindSeededAnchor(Second, Seed);
        CHECK_EQ(A.TileX, B.TileX);
        CHECK_EQ(A.TileY, B.TileY);
        CHECK(A.bFound == B.bFound);
    }
}

TEST("worldseed.anchors_differ_between_seeds")
{
    std::set<std::pair<std::int32_t, std::int32_t>> Tiles;
    for (std::uint32_t Seed = 100u; Seed < 108u; ++Seed)
    {
        const World::WorldGen::TerrainGenerator Terrain(Seed);
        const World::Game::FSeededAnchor Anchor = World::Game::FindSeededAnchor(Terrain, Seed);
        REQUIRE(Anchor.bFound);
        Tiles.insert({Anchor.TileX, Anchor.TileY});
    }
    CHECK(Tiles.size() >= 6u);
}
