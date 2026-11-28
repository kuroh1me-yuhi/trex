// world - 地表重建迁移实现（引擎无关；v1..v4 → 当前 v5 共用这一条路径）。
#include "FactorySave/Core/TerrainMigration.h"

#include "FactorySim/Core/World/TerrainGenerator.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace World::Save::Migration
{
namespace
{

/// 新地表上这个地块能不能放东西：坐标在界内、不是水体（海洋/湖泊）、不低于海平面。
bool IsBuildableTile(const WorldGen::TerrainGenerator& Terrain, std::int64_t TileX,
                     std::int64_t TileY) noexcept
{
    if (TileX < -Sim::MaxWorldTile || TileX > Sim::MaxWorldTile || TileY < -Sim::MaxWorldTile ||
        TileY > Sim::MaxWorldTile)
    {
        return false;
    }
    const WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(TileX, TileY);
    // v4 起：湖泊同海洋一样是不可建造的静水水体（v5 的低地台地不改变这条判定）。
    if (Weights[WorldGen::Biome::Ocean] >= 128 || Weights[WorldGen::Biome::Lake] >= 128)
    {
        return false;
    }
    return static_cast<std::int32_t>(Terrain.SampleHeightCm(TileX, TileY)) >=
           Terrain.GetSettings().SeaLevelCm;
}

std::string FormatMessage(const TerrainRebuildReport& Report)
{
    char Buffer[512];
    std::snprintf(
        Buffer, sizeof(Buffer),
        "地表将重建（世界生成 v%u → v%u）：已丢弃 %u 个区块的 %u 条地块改动，地表按新算法重新生成；"
        "保留 %u 台机器 / %u 根管道 / %u 格传送带（按坐标重投影），"
        "丢弃 %u 台机器 / %u 根管道 / %u 格传送带（新地表为海洋/水下或越界）。",
        static_cast<unsigned>(Report.FromWorldGenVersion), static_cast<unsigned>(Report.ToWorldGenVersion),
        static_cast<unsigned>(Report.ClearedChunks), static_cast<unsigned>(Report.ClearedEdits),
        static_cast<unsigned>(Report.KeptMachines), static_cast<unsigned>(Report.KeptPipes),
        static_cast<unsigned>(Report.KeptBelts), static_cast<unsigned>(Report.DroppedMachines),
        static_cast<unsigned>(Report.DroppedPipes), static_cast<unsigned>(Report.DroppedBelts));
    return std::string(Buffer);
}

} // namespace

TerrainRebuildReport RebuildTerrainForWorldGen(SaveGame& Game, std::uint32_t FromWorldGenVersion,
                                               std::uint32_t ToWorldGenVersion)
{
    TerrainRebuildReport Report;
    Report.FromWorldGenVersion = FromWorldGenVersion;
    Report.ToWorldGenVersion = ToWorldGenVersion;
    if (FromWorldGenVersion >= ToWorldGenVersion)
    {
        return Report;
    }
    Report.bRebuilt = true;

    const std::uint32_t Seed = Game.World.Seed == 0 ? 1u : Game.World.Seed;
    const WorldGen::TerrainGenerator Terrain(Seed);

    // ---- 1. 丢弃区块差分：地表按当前算法重新生成 ----
    for (ChunkSave& Chunk : Game.Chunks)
    {
        Report.ClearedEdits += static_cast<std::uint32_t>(Chunk.Terrain.ModifiedCount());
        Chunk.Terrain.Clear();
        ++Report.ClearedChunks;
    }

    // ---- 1b. C1：地形高度编辑也一起丢弃 ----
    // 地表算法变了，旧档里「压平到 -120 cm」的绝对高度在新地形上可能落在山体内部或水面以下；
    // 与地块差分同理，重建时一并清掉，由玩家重新放置。
    Report.ClearedTerrainEdits = static_cast<std::uint32_t>(Game.TerrainEdits.TileCount());
    Game.TerrainEdits.Chunks.clear();

    // ---- 2. 机器：按坐标重投影，越界/海洋/水下丢弃 ----
    for (Sim::Machine& Machine : Game.World.Machines)
    {
        if (!Machine.bAlive)
        {
            continue;
        }
        const std::int32_t Width = std::max<std::int32_t>(1, Machine.Width);
        const std::int32_t Height = std::max<std::int32_t>(1, Machine.Height);
        const std::int32_t CenterX = Machine.X + Width / 2;
        const std::int32_t CenterY = Machine.Y + Height / 2;
        bool bKeep = IsBuildableTile(Terrain, CenterX, CenterY);
        // 4 个脚点也要在地表上（大机器跨到海里时整台丢弃，避免一半悬空）。
        for (std::int32_t DY = 0; bKeep && DY < Height; DY += std::max<std::int32_t>(1, Height - 1))
        {
            for (std::int32_t DX = 0; bKeep && DX < Width; DX += std::max<std::int32_t>(1, Width - 1))
            {
                bKeep = IsBuildableTile(Terrain, Machine.X + DX, Machine.Y + DY);
            }
        }
        if (!bKeep)
        {
            Machine.bAlive = false;
            ++Report.DroppedMachines;
            continue;
        }
        ++Report.KeptMachines;
    }

    // ---- 3. 遗留传送带（v2 档里还在）：1 格 1 条 ----
    for (Sim::Belt& Belt : Game.World.Belts)
    {
        if (!Belt.bAlive)
        {
            continue;
        }
        if (!IsBuildableTile(Terrain, Belt.X, Belt.Y))
        {
            Belt.bAlive = false;
            ++Report.DroppedBelts;
            continue;
        }
        ++Report.KeptBelts;
    }

    // ---- 4. 管道节点：1 格 1 个 ----
    std::vector<bool> PipeAlive;
    PipeAlive.resize(Game.World.Pipes.size(), false);
    for (std::size_t Index = 0; Index < Game.World.Pipes.size(); ++Index)
    {
        Sim::PipeNode& Pipe = Game.World.Pipes[Index];
        if (!Pipe.bAlive)
        {
            continue;
        }
        if (!IsBuildableTile(Terrain, Pipe.X, Pipe.Y))
        {
            Pipe.bAlive = false;
            ++Report.DroppedPipes;
            continue;
        }
        PipeAlive[Index] = true;
        ++Report.KeptPipes;
    }

    // 指向被丢弃节点的边一起过滤（读档后 ApplySnapshot 会用节点重建边）。
    const std::size_t EdgesBefore = Game.World.PipeEdges.size();
    Game.World.PipeEdges.erase(
        std::remove_if(Game.World.PipeEdges.begin(), Game.World.PipeEdges.end(),
                       [&PipeAlive](const Sim::PipeEdge& Edge)
                       {
                           const bool bFromAlive = Edge.From < PipeAlive.size() && PipeAlive[Edge.From];
                           const bool bToAlive = Edge.To < PipeAlive.size() && PipeAlive[Edge.To];
                           return !(bFromAlive && bToAlive);
                       }),
        Game.World.PipeEdges.end());
    Report.DroppedPipeEdges = static_cast<std::uint32_t>(EdgesBefore - Game.World.PipeEdges.size());

    Report.Message = FormatMessage(Report);
    return Report;
}

} // namespace World::Save::Migration
