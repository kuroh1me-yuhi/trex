// world - S7 资源节点实现。
#include "FactoryGame/Core/S7/OreField.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace World::Game
{
namespace
{

/// 矿种 → 采矿机产物物品 Id（S2 的 OreItemId 已经是这个映射）。
std::uint16_t OreItemOf(WorldGen::OreType Type)
{
    return WorldGen::OreItemId(Type);
}

/// 采矿机产物物品 Id → 矿种；不是矿物品返回 false。
bool OreTypeOfItem(std::uint16_t ItemId, WorldGen::OreType& OutType)
{
    for (std::size_t Index = 0; Index < WorldGen::OreTypeCount; ++Index)
    {
        const auto Type = static_cast<WorldGen::OreType>(Index);
        if (OreItemOf(Type) == ItemId)
        {
            OutType = Type;
            return true;
        }
    }
    return false;
}

} // namespace

void FOreField::Initialize(const WorldGen::TerrainGenerator& InTerrain, std::uint32_t InSeed)
{
    Terrain = &InTerrain;
    Seed = InSeed;
    Clear();
}

void FOreField::Clear()
{
    Chunks.clear();
    GeneratedChunks = 0;
    CacheFull = false;
    TotalExtracted = 0;
    TotalCompanionExtracted = 0;
    DepletedVeins = 0;
}

const WorldGen::ChunkOres* FOreField::FindChunk(WorldGen::ChunkCoord Coord) const
{
    const auto Found = Chunks.find(Coord);
    return Found == Chunks.end() ? nullptr : &Found->second;
}

const WorldGen::ChunkOres* FOreField::EnsureChunk(WorldGen::ChunkCoord Coord) const
{
    if (const WorldGen::ChunkOres* Existing = FindChunk(Coord))
    {
        return Existing;
    }
    if (Terrain == nullptr || CacheFull)
    {
        return nullptr;
    }
    if (static_cast<int32_t>(Chunks.size()) >= MaxCachedChunks)
    {
        CacheFull = true;
        return nullptr;
    }

    const WorldGen::ChunkTerrain TerrainChunk = Terrain->GenerateChunk(Coord);
    WorldGen::ChunkOres Ores;
    WorldGen::OreGenerator Generator(Seed);
    Generator.GenerateChunk(TerrainChunk, Ores);

    auto Inserted = Chunks.emplace(Coord, std::move(Ores));
    ++GeneratedChunks;
    return &Inserted.first->second;
}

int32_t FOreField::FindVeinAt(const WorldGen::ChunkOres& Chunk, std::int32_t LocalX,
                              std::int32_t LocalY)
{
    if (!WorldGen::IsInsideChunk(LocalX, LocalY))
    {
        return -1;
    }
    const std::uint8_t Code = Chunk.TileOre[WorldGen::LocalTileIndex(LocalX, LocalY)];
    if (Code == WorldGen::ChunkOres::NoOre || Code >= WorldGen::OreTypeCount)
    {
        return -1;
    }
    const WorldGen::OreType Type = static_cast<WorldGen::OreType>(Code);
    const std::uint16_t Tile = WorldGen::LocalTileIndex(LocalX, LocalY);

    // 按成员表精确判定（旧实现用圆心半径近似，矿脉重合后会误判）。
    for (std::size_t Index = 0; Index < Chunk.Veins.size(); ++Index)
    {
        const WorldGen::OreVein& Vein = Chunk.Veins[Index];
        if (Vein.Type == Type && Vein.CoversMainTile(Tile))
        {
            return static_cast<int32_t>(Index);
        }
    }
    return -1;
}

bool FOreField::TryGetOreWorld(std::int32_t WorldX, std::int32_t WorldY, WorldGen::OreType& OutType,
                               std::int32_t* OutReserve) const
{
    const WorldGen::ChunkCoord Coord = WorldGen::WorldTileToChunk(WorldX, WorldY);
    const WorldGen::ChunkOres* Chunk = EnsureChunk(Coord);
    if (Chunk == nullptr)
    {
        return false;
    }
    const std::int32_t LocalX =
        static_cast<std::int32_t>(WorldGen::FloorMod(WorldX, WorldGen::ChunkSizeTiles));
    const std::int32_t LocalY =
        static_cast<std::int32_t>(WorldGen::FloorMod(WorldY, WorldGen::ChunkSizeTiles));
    if (!Chunk->TryGetOreType(LocalX, LocalY, OutType))
    {
        return false;
    }
    if (OutReserve != nullptr)
    {
        const int32_t VeinIndex = FindVeinAt(*Chunk, LocalX, LocalY);
        *OutReserve = VeinIndex >= 0 ? Chunk->Veins[static_cast<std::size_t>(VeinIndex)].Reserve : 0;
    }
    return true;
}

bool FOreField::TryGetOreAt(std::int32_t WorldX, std::int32_t WorldY, WorldGen::OreType& OutType,
                            std::int32_t* OutReserve) const
{
    return TryGetOreWorld(WorldX, WorldY, OutType, OutReserve);
}

std::int32_t FOreField::GetReserveAt(std::int32_t WorldX, std::int32_t WorldY) const
{
    WorldGen::OreType Type = WorldGen::OreType::Magnetite;
    std::int32_t Reserve = 0;
    return TryGetOreWorld(WorldX, WorldY, Type, &Reserve) ? Reserve : 0;
}

std::int32_t FOreField::ReserveInRect(std::int32_t X, std::int32_t Y, std::int32_t Width,
                                      std::int32_t Height) const
{
    std::int32_t Total = 0;
    for (std::int32_t TileY = Y; TileY < Y + Height; ++TileY)
    {
        for (std::int32_t TileX = X; TileX < X + Width; ++TileX)
        {
            Total += GetReserveAt(TileX, TileY);
        }
    }
    return Total;
}

std::int32_t FOreField::GetMinableReserveAt(std::int32_t WorldX, std::int32_t WorldY,
                                            WorldGen::OreType Type) const
{
    const WorldGen::ChunkOres* Chunk = EnsureChunk(WorldGen::WorldTileToChunk(WorldX, WorldY));
    if (Chunk == nullptr)
    {
        return 0;
    }
    const std::int32_t LocalX =
        static_cast<std::int32_t>(WorldGen::FloorMod(WorldX, WorldGen::ChunkSizeTiles));
    const std::int32_t LocalY =
        static_cast<std::int32_t>(WorldGen::FloorMod(WorldY, WorldGen::ChunkSizeTiles));
    if (!Chunk->HasOreType(LocalX, LocalY, Type))
    {
        return 0;
    }

    const std::uint16_t Tile = WorldGen::LocalTileIndex(LocalX, LocalY);
    std::int64_t Total = 0;
    for (const WorldGen::OreVein& Vein : Chunk->Veins)
    {
        if (Vein.Type == Type && Vein.CoversMainTile(Tile))
        {
            Total += Vein.Reserve;
        }
        // 伴生矿是副产：主矿采空后，伴生矿同样不可采（与 ConsumeMinerOre 的判定一致）。
        if (Vein.bHasCompanion && Vein.CompanionType == Type && Vein.Reserve > 0 &&
            Vein.CompanionReserve > 0 && Vein.HasCompanionTile(Tile))
        {
            Total += Vein.CompanionReserve;
        }
    }
    return static_cast<std::int32_t>(std::min<std::int64_t>(Total, 0x7FFFFFFF));
}

std::int32_t FOreField::GetMinableReserveInRect(std::int32_t X, std::int32_t Y, std::int32_t Width,
                                                std::int32_t Height, WorldGen::OreType Type) const
{
    std::int64_t Total = 0;
    for (std::int32_t TileY = Y; TileY < Y + Height; ++TileY)
    {
        for (std::int32_t TileX = X; TileX < X + Width; ++TileX)
        {
            Total += GetMinableReserveAt(TileX, TileY, Type);
        }
    }
    return static_cast<std::int32_t>(std::min<std::int64_t>(Total, 0x7FFFFFFF));
}

bool FOreField::DominantOreInRect(std::int32_t X, std::int32_t Y, std::int32_t Width,
                                  std::int32_t Height, WorldGen::OreType& OutType,
                                  std::int32_t* OutOreTiles) const
{
    // 清单第 4 项：按「可采矿种掩码」计数（主矿 + 重合矿脉 + 伴生矿），不只看首个占用的主矿。
    std::int32_t TilesByType[WorldGen::OreTypeCount] = {};
    for (std::int32_t TileY = Y; TileY < Y + Height; ++TileY)
    {
        for (std::int32_t TileX = X; TileX < X + Width; ++TileX)
        {
            const WorldGen::ChunkOres* Chunk = EnsureChunk(WorldGen::WorldTileToChunk(TileX, TileY));
            if (Chunk == nullptr)
            {
                continue;
            }
            const std::int32_t LocalX =
                static_cast<std::int32_t>(WorldGen::FloorMod(TileX, WorldGen::ChunkSizeTiles));
            const std::int32_t LocalY =
                static_cast<std::int32_t>(WorldGen::FloorMod(TileY, WorldGen::ChunkSizeTiles));
            const std::uint16_t Mask = Chunk->OreMaskAt(LocalX, LocalY);
            if (Mask == 0)
            {
                continue;
            }
            for (std::size_t Index = 0; Index < WorldGen::OreTypeCount; ++Index)
            {
                const auto Type = static_cast<WorldGen::OreType>(Index);
                if ((Mask & WorldGen::ChunkOres::OreBit(Type)) != 0)
                {
                    ++TilesByType[Index];
                }
            }
        }
    }

    std::int32_t Best = -1;
    std::int32_t BestTiles = 0;
    for (std::size_t Index = 0; Index < WorldGen::OreTypeCount; ++Index)
    {
        if (TilesByType[Index] > BestTiles)
        {
            BestTiles = TilesByType[Index];
            Best = static_cast<std::int32_t>(Index);
        }
    }
    if (OutOreTiles != nullptr)
    {
        *OutOreTiles = BestTiles;
    }
    if (Best < 0)
    {
        return false;
    }
    OutType = static_cast<WorldGen::OreType>(Best);
    return true;
}

FOreSpot FOreField::FindMinerSpot(std::int32_t CenterX, std::int32_t CenterY,
                                  int32_t MaxChunkRadius, std::int32_t FootprintWidth,
                                  std::int32_t FootprintHeight, int32_t PreferredOreType) const
{
    FOreSpot Best;
    if (Terrain == nullptr)
    {
        return Best;
    }

    const int32_t Width = std::max<std::int32_t>(1, FootprintWidth);
    const int32_t Height = std::max<std::int32_t>(1, FootprintHeight);
    const WorldGen::ChunkCoord Center = WorldGen::WorldTileToChunk(CenterX, CenterY);
    const int32_t Radius = std::clamp(MaxChunkRadius, 0, 8);

    struct FCandidate
    {
        std::int32_t OreTiles = 0;
        std::int32_t Reserve = 0;
        std::int32_t Distance = 0;
        std::int32_t X = 0;
        std::int32_t Y = 0;
        WorldGen::OreType Type = WorldGen::OreType::Magnetite;
    };
    FCandidate BestCandidate;

    for (int32_t ChunkY = Center.Y - Radius; ChunkY <= Center.Y + Radius; ++ChunkY)
    {
        for (int32_t ChunkX = Center.X - Radius; ChunkX <= Center.X + Radius; ++ChunkX)
        {
            const WorldGen::ChunkCoord Coord{ChunkX, ChunkY};
            const WorldGen::ChunkOres* Chunk = EnsureChunk(Coord);
            if (Chunk == nullptr)
            {
                continue;
            }
            for (const WorldGen::OreVein& Vein : Chunk->Veins)
            {
                if (Vein.Reserve <= 0)
                {
                    continue;
                }
                const std::int32_t CenterLocalX =
                    static_cast<std::int32_t>(Vein.CenterTile % WorldGen::ChunkSizeTiles);
                const std::int32_t CenterLocalY =
                    static_cast<std::int32_t>(Vein.CenterTile / WorldGen::ChunkSizeTiles);
                const std::int32_t VeinWorldX = ChunkX * WorldGen::ChunkSizeTiles + CenterLocalX;
                const std::int32_t VeinWorldY = ChunkY * WorldGen::ChunkSizeTiles + CenterLocalY;

                // 让矿脉中心落在脚点矩形内的四种对齐方式都试一遍。
                for (int32_t OffsetX = 0; OffsetX < Width; ++OffsetX)
                {
                    for (int32_t OffsetY = 0; OffsetY < Height; ++OffsetY)
                    {
                        const std::int32_t OriginX = VeinWorldX - OffsetX;
                        const std::int32_t OriginY = VeinWorldY - OffsetY;

                        WorldGen::OreType Dominant = WorldGen::OreType::Magnetite;
                        std::int32_t OreTiles = 0;
                        if (!DominantOreInRect(OriginX, OriginY, Width, Height, Dominant, &OreTiles) ||
                            OreTiles <= 0)
                        {
                            continue;
                        }
                        // 储量按「该脚点的采矿种类」统计；采空的脚点（含伴生矿已无主矿支撑）不再推荐。
                        const std::int32_t Reserve =
                            GetMinableReserveInRect(OriginX, OriginY, Width, Height, Dominant);
                        if (Reserve <= 0)
                        {
                            continue;
                        }
                        const std::int32_t Distance =
                            std::max(std::abs(OriginX - CenterX), std::abs(OriginY - CenterY));

                        bool bBetter = false;
                        // 优先「至少 2 格矿」的脚点，其次离搜索中心最近的，再比储量/格数。
                        // 这样玩家在原点附近就能开矿，不用跑到 200 米外找大矿脉。
                        const bool bCandidateRich = OreTiles >= 2;
                        const bool bBestRich = Best.bFound && BestCandidate.OreTiles >= 2;
                        const bool bCandidatePreferred =
                            PreferredOreType >= 0 && static_cast<int32_t>(Dominant) == PreferredOreType;
                        const bool bBestPreferred =
                            Best.bFound && PreferredOreType >= 0 &&
                            static_cast<int32_t>(BestCandidate.Type) == PreferredOreType;
                        if (!Best.bFound)
                        {
                            bBetter = true;
                        }
                        else if (PreferredOreType >= 0 && bCandidatePreferred != bBestPreferred)
                        {
                            bBetter = bCandidatePreferred;
                        }
                        else if (bCandidateRich != bBestRich)
                        {
                            bBetter = bCandidateRich;
                        }
                        else if (Distance != BestCandidate.Distance)
                        {
                            bBetter = Distance < BestCandidate.Distance;
                        }
                        else if (Reserve != BestCandidate.Reserve)
                        {
                            bBetter = Reserve > BestCandidate.Reserve;
                        }
                        else
                        {
                            bBetter = OreTiles > BestCandidate.OreTiles;
                        }

                        if (bBetter)
                        {
                            Best.bFound = true;
                            Best.X = OriginX;
                            Best.Y = OriginY;
                            Best.Type = Dominant;
                            Best.OreTiles = OreTiles;
                            Best.Reserve = Reserve;
                            Best.Distance = Distance;
                            BestCandidate = FCandidate{OreTiles, Reserve, Distance, OriginX, OriginY,
                                                      Dominant};
                        }
                    }
                }
            }
        }
    }
    return Best;
}

bool FOreField::ConsumeMinerOre(const Sim::Machine& Miner)
{
    if (!Miner.IsMiner() || Miner.OutputItemId == Data::InvalidId)
    {
        return false;
    }
    WorldGen::OreType OutputType = WorldGen::OreType::Magnetite;
    if (!OreTypeOfItem(Miner.OutputItemId, OutputType))
    {
        return false;
    }
    const std::int32_t Width = std::max<std::int32_t>(1, Miner.EffectiveWidth());
    const std::int32_t Height = std::max<std::int32_t>(1, Miner.EffectiveHeight());

    // 两遍扫描脚点：第一遍采主矿（含重合矿脉），第二遍才采伴生矿（副产）。
    // 这样一台采矿机只有在脚点上没有可采主矿时才会把伴生矿当作产物采出。
    for (std::int32_t Pass = 0; Pass < 2; ++Pass)
    {
        const bool bCompanionPass = Pass == 1;
        for (std::int32_t OffsetY = 0; OffsetY < Height; ++OffsetY)
        {
            for (std::int32_t OffsetX = 0; OffsetX < Width; ++OffsetX)
            {
                const std::int32_t WorldX = Miner.X + OffsetX;
                const std::int32_t WorldY = Miner.Y + OffsetY;
                const WorldGen::ChunkCoord Coord = WorldGen::WorldTileToChunk(WorldX, WorldY);
                const WorldGen::ChunkOres* Chunk = EnsureChunk(Coord);
                if (Chunk == nullptr)
                {
                    continue;
                }
                const std::int32_t LocalX =
                    static_cast<std::int32_t>(WorldGen::FloorMod(WorldX, WorldGen::ChunkSizeTiles));
                const std::int32_t LocalY =
                    static_cast<std::int32_t>(WorldGen::FloorMod(WorldY, WorldGen::ChunkSizeTiles));
                if (!Chunk->HasOreType(LocalX, LocalY, OutputType))
                {
                    continue;
                }
                const std::uint16_t Tile = WorldGen::LocalTileIndex(LocalX, LocalY);

                // 只读缓存是 mutable 的 map，这里通过 const 指针改储量：区块数据本身就是运行期状态。
                auto MutableChunk = const_cast<WorldGen::ChunkOres*>(Chunk);
                // 同一地块可能被多条矿脉覆盖（重合），逐条检查，先到先采。
                for (std::size_t Index = 0; Index < Chunk->Veins.size(); ++Index)
                {
                    const WorldGen::OreVein& Vein = Chunk->Veins[Index];
                    if (Vein.Reserve <= 0)
                    {
                        continue;
                    }
                    if (!bCompanionPass)
                    {
                        if (Vein.Type != OutputType || !Vein.CoversMainTile(Tile))
                        {
                            continue;
                        }
                        if (MutableChunk->ExtractFromVein(Index, 1) > 0)
                        {
                            ++TotalExtracted;
                            if (Vein.Reserve == 0)
                            {
                                ++DepletedVeins;
                            }
                            return true;
                        }
                    }
                    else
                    {
                        if (!Vein.bHasCompanion || Vein.CompanionType != OutputType ||
                            Vein.CompanionReserve <= 0 || !Vein.HasCompanionTile(Tile))
                        {
                            continue;
                        }
                        if (MutableChunk->ExtractCompanionFromVein(Index, 1) > 0)
                        {
                            ++TotalExtracted;
                            ++TotalCompanionExtracted;
                            return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

std::int64_t FOreField::GetRemainingReserve() const
{
    std::int64_t Total = 0;
    for (const auto& Pair : Chunks)
    {
        Total += Pair.second.TotalReserve();
    }
    return Total;
}

std::string FOreField::FormatSummary() const
{
    char Buffer[512];
    std::snprintf(Buffer, sizeof(Buffer),
                  "ore chunks=%d generated=%d cacheFull=%d extracted=%lld depletedVeins=%d "
                  "remaining=%lld seed=%u",
                  GetCachedChunkCount(), GetGeneratedChunkCount(), CacheFull ? 1 : 0,
                  static_cast<long long>(TotalExtracted), DepletedVeins,
                  static_cast<long long>(GetRemainingReserve()), Seed);
    return std::string(Buffer);
}

} // namespace World::Game
