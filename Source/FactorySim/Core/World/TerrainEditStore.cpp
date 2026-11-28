// world - 地形编辑覆盖层实现（C1，引擎无关）。
//
// 结构说明见 TerrainEditStore.h。这里只强调两条不变量：
//   1. `LiveTiles` 恒等于「所有桶里非空地图项的个数」——`IsEmpty()` 是 O(1)，
//      `TerrainGenerator::SampleHeightCm` 的「无编辑」快路径只读这一个整数；
//   2. `Epoch` 只增不减，每个被改动的桶的 `Version` = 改动那一刻的 `Epoch`，
//      所以「Version > 某个旧 Epoch」等价于「这个 chunk 在那之后变过」。
#include "FactorySim/Core/World/TerrainEditStore.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace World::WorldGen
{
namespace
{

/// 全局地块坐标 → 区块内局部坐标（0..63，负坐标按 FloorMod 落格）。
constexpr std::int32_t LocalOf(std::int32_t WorldTile) noexcept
{
    return static_cast<std::int32_t>(FloorMod(WorldTile, ChunkSizeTiles));
}

} // namespace

void TerrainEditStore::BumpVersion(FChunkTerrainEdits& Chunk) noexcept
{
    ++Epoch;
    Chunk.Version = Epoch;
}

bool TerrainEditStore::TryGetEdit(std::int32_t WorldTileX, std::int32_t WorldTileY,
                                 std::int16_t& OutHeightCm) const noexcept
{
    // 热路径：没有任何编辑时只读一个 int32，不碰 map（无编辑的世界与 v8 完全同代价）。
    if (LiveTiles == 0)
    {
        return false;
    }
    const auto It = Chunks.find(WorldTileToChunk(WorldTileX, WorldTileY));
    if (It == Chunks.end())
    {
        return false;
    }
    const FChunkTerrainEdits& Chunk = It->second;
    const auto TileIt = Chunk.Tiles.find(LocalTileIndex(LocalOf(WorldTileX), LocalOf(WorldTileY)));
    if (TileIt == Chunk.Tiles.end())
    {
        return false;
    }
    OutHeightCm = TileIt->second;
    return true;
}

std::int16_t TerrainEditStore::SampleEditedHeight(std::int32_t WorldTileX,
                                                 std::int32_t WorldTileY) const noexcept
{
    std::int16_t Height = 0;
    TryGetEdit(WorldTileX, WorldTileY, Height);
    return Height;
}

bool TerrainEditStore::IsTileEdited(std::int32_t WorldTileX, std::int32_t WorldTileY) const noexcept
{
    std::int16_t Ignored = 0;
    return TryGetEdit(WorldTileX, WorldTileY, Ignored);
}

TerrainEditStore::ETileWrite TerrainEditStore::WriteTileLocal(ChunkCoord Coord, std::uint16_t Tile,
                                                              std::int16_t HeightCm)
{
    auto It = Chunks.find(Coord);
    if (It == Chunks.end())
    {
        // 启用流送：写之前先把目标块载进来；载入挂起（异步）时拒绝写入，避免丢数据。
        if (Storage != nullptr)
        {
            if (!EnsureChunkLoaded(Coord))
            {
                ++Stats.PendingWriteRejects;
                ++RejectedCount;
                return ETileWrite::Rejected;
            }
        }
        else
        {
            InsertEmptyChunk(Coord);
        }
        It = Chunks.find(Coord);
        if (It == Chunks.end())
        {
            // 不应该发生（Ensure 在不挂起时一定会建桶）；防御性失败。
            ++RejectedCount;
            return ETileWrite::Rejected;
        }
    }

    FChunkTerrainEdits& Chunk = It->second;
    const auto TileIt = Chunk.Tiles.find(Tile);
    if (TileIt != Chunk.Tiles.end())
    {
        if (TileIt->second == HeightCm)
        {
            return ETileWrite::Unchanged;
        }
        TileIt->second = HeightCm;
        BumpVersion(Chunk);
        if (Storage != nullptr)
        {
            Chunk.bDirty = true;
        }
        return ETileWrite::Changed;
    }

    if (static_cast<std::int32_t>(Chunk.Tiles.size()) >= MaxTerrainEditsPerChunk)
    {
        ++RejectedCount;
        return ETileWrite::Rejected;
    }
    Chunk.Tiles.emplace(Tile, HeightCm);
    ++LiveTiles;
    BumpVersion(Chunk);
    if (Storage != nullptr)
    {
        Chunk.bDirty = true;
    }
    return ETileWrite::Changed;
}

bool TerrainEditStore::SetTileHeight(std::int32_t WorldTileX, std::int32_t WorldTileY,
                                     std::int16_t HeightCm)
{
    const ChunkCoord Coord = WorldTileToChunk(WorldTileX, WorldTileY);
    const std::uint16_t Tile = LocalTileIndex(LocalOf(WorldTileX), LocalOf(WorldTileY));
    return WriteTileLocal(Coord, Tile, HeightCm) == ETileWrite::Changed;
}

bool TerrainEditStore::ClearTileHeight(std::int32_t WorldTileX, std::int32_t WorldTileY)
{
    const auto It = Chunks.find(WorldTileToChunk(WorldTileX, WorldTileY));
    if (It == Chunks.end())
    {
        return false;
    }
    FChunkTerrainEdits& Chunk = It->second;
    const auto TileIt = Chunk.Tiles.find(LocalTileIndex(LocalOf(WorldTileX), LocalOf(WorldTileY)));
    if (TileIt == Chunk.Tiles.end())
    {
        return false;
    }
    Chunk.Tiles.erase(TileIt);
    --LiveTiles;
    // 桶留着（空桶 + 新版本）：UE 需要知道「这个 chunk 从有编辑变成没编辑」。
    BumpVersion(Chunk);
    if (Storage != nullptr)
    {
        Chunk.bDirty = true;
    }
    return true;
}

bool TerrainEditStore::ClearChunk(ChunkCoord Coord)
{
    const auto It = Chunks.find(Coord);
    if (It == Chunks.end() || It->second.Tiles.empty())
    {
        return false;
    }
    LiveTiles -= static_cast<std::int32_t>(It->second.Tiles.size());
    It->second.Tiles.clear();
    BumpVersion(It->second);
    if (Storage != nullptr)
    {
        It->second.bDirty = true;
    }
    return true;
}

void TerrainEditStore::ClearAll() noexcept
{
    Chunks.clear();
    LiveTiles = 0;
    // Epoch 不归零：它只是「第几次改动」的序号，回退会让缓存的旧版本号看起来「更新」。
}

bool TerrainEditStore::FlattenRect(std::int32_t X0, std::int32_t Y0, std::int32_t X1,
                                   std::int32_t Y1, std::int16_t TargetCm,
                                   std::int32_t* OutChanged, std::int32_t* OutRejected)
{
    if (OutChanged != nullptr)
    {
        *OutChanged = 0;
    }
    if (OutRejected != nullptr)
    {
        *OutRejected = 0;
    }
    if (X0 > X1)
    {
        std::swap(X0, X1);
    }
    if (Y0 > Y1)
    {
        std::swap(Y0, Y1);
    }
    const std::int64_t Width = static_cast<std::int64_t>(X1) - X0 + 1;
    const std::int64_t Height = static_cast<std::int64_t>(Y1) - Y0 + 1;
    const std::int64_t Area = Width * Height;
    if (Area <= 0 || Area > MaxFlattenTiles)
    {
        ++RejectedCount;
        if (OutRejected != nullptr)
        {
            *OutRejected = static_cast<std::int32_t>(std::min<std::int64_t>(Area, 0x7FFFFFFF));
        }
        return false;
    }

    std::int32_t Changed = 0;
    std::int32_t Rejected = 0;
    for (std::int64_t WorldY = Y0; WorldY <= Y1; ++WorldY)
    {
        const std::int32_t ChunkY = static_cast<std::int32_t>(FloorDiv(WorldY, ChunkSizeTiles));
        const std::int32_t LocalY = static_cast<std::int32_t>(FloorMod(WorldY, ChunkSizeTiles));
        std::int64_t WorldX = X0;
        while (WorldX <= X1)
        {
            // 一段「同一个 chunk 内」的连续 x，省掉每格的 chunk 计算。
            const std::int32_t ChunkX = static_cast<std::int32_t>(FloorDiv(WorldX, ChunkSizeTiles));
            const std::int32_t LocalX0 = static_cast<std::int32_t>(FloorMod(WorldX, ChunkSizeTiles));
            const std::int64_t RunEnd =
                std::min<std::int64_t>(X1, WorldX + (ChunkSizeTiles - LocalX0) - 1);
            const ChunkCoord Coord{ChunkX, ChunkY};
            for (std::int64_t RunX = WorldX; RunX <= RunEnd; ++RunX)
            {
                const std::uint16_t Tile = LocalTileIndex(
                    LocalX0 + static_cast<std::int32_t>(RunX - WorldX), LocalY);
                switch (WriteTileLocal(Coord, Tile, TargetCm))
                {
                case ETileWrite::Changed:
                    ++Changed;
                    break;
                case ETileWrite::Rejected:
                    ++Rejected;
                    break;
                case ETileWrite::Unchanged:
                default:
                    break;
                }
            }
            WorldX = RunEnd + 1;
        }
    }

    if (OutChanged != nullptr)
    {
        *OutChanged = Changed;
    }
    if (OutRejected != nullptr)
    {
        *OutRejected = Rejected;
    }
    return Rejected == 0;
}

bool TerrainEditStore::ValidateChunkEdits(std::span<const TerrainEdit> Edits,
                                         std::string* OutError)
{
    auto SetError = [OutError](const char* Message)
    {
        if (OutError != nullptr)
        {
            *OutError = Message;
        }
        return false;
    };

    if (Edits.size() > static_cast<std::size_t>(MaxTerrainEditsPerChunk))
    {
        return SetError("terrain edit chunk exceeds MaxTerrainEditsPerChunk");
    }
    std::uint16_t Previous = 0;
    bool bHasPrevious = false;
    for (const TerrainEdit& Edit : Edits)
    {
        if (Edit.Tile >= static_cast<std::uint16_t>(TilesPerChunk))
        {
            return SetError("terrain edit tile index is out of range");
        }
        if (bHasPrevious && Edit.Tile <= Previous)
        {
            return SetError("terrain edits are not strictly sorted by tile");
        }
        Previous = Edit.Tile;
        bHasPrevious = true;
    }
    return true;
}

bool TerrainEditStore::SetChunkEdits(ChunkCoord Coord, std::span<const TerrainEdit> Edits,
                                     std::string* OutError)
{
    if (!ValidateChunkEdits(Edits, OutError))
    {
        return false;
    }

    if (Edits.empty())
    {
        ClearChunk(Coord);
        return true;
    }

    // 替换整块（含「后端异步载入完成」这条路径）：不标脏 —— 数据来自后端。
    InsertLoadedChunk(Coord, Edits);
    return true;
}

const FChunkTerrainEdits* TerrainEditStore::GetChunkEdits(ChunkCoord Coord) const noexcept
{
    const auto It = Chunks.find(Coord);
    if (It == Chunks.end() || It->second.Tiles.empty())
    {
        return nullptr;
    }
    return &It->second;
}

std::uint64_t TerrainEditStore::GetEditedChunkVersion(ChunkCoord Coord) const noexcept
{
    const auto It = Chunks.find(Coord);
    return It == Chunks.end() ? 0 : It->second.Version;
}

std::int32_t TerrainEditStore::EditedChunkCount() const noexcept
{
    std::int32_t Count = 0;
    for (const auto& [Coord, Chunk] : Chunks)
    {
        (void)Coord;
        if (!Chunk.Tiles.empty())
        {
            ++Count;
        }
    }
    return Count;
}

std::vector<ChunkCoord> TerrainEditStore::ListEditedChunks() const
{
    std::vector<ChunkCoord> Out;
    Out.reserve(Chunks.size());
    for (const auto& [Coord, Chunk] : Chunks)
    {
        if (!Chunk.Tiles.empty())
        {
            Out.push_back(Coord);
        }
    }
    return Out;
}

std::vector<ChunkCoord> TerrainEditStore::ListChunksEditedSince(std::uint64_t SinceEpoch) const
{
    std::vector<ChunkCoord> Out;
    for (const auto& [Coord, Chunk] : Chunks)
    {
        if (Chunk.Version > SinceEpoch)
        {
            Out.push_back(Coord);
        }
    }
    return Out;
}

bool TerrainEditStore::CopyChunkEditsTo(ChunkCoord Coord, std::vector<TerrainEdit>& OutEdits) const
{
    OutEdits.clear();
    const FChunkTerrainEdits* Chunk = GetChunkEdits(Coord);
    if (Chunk == nullptr)
    {
        return false;
    }
    OutEdits.reserve(Chunk->Tiles.size());
    for (const auto& [Tile, HeightCm] : Chunk->Tiles)
    {
        OutEdits.push_back(TerrainEdit{Tile, HeightCm});
    }
    return true;
}

// ---------------------------------------------------------------------------
// C1b：按 chunk 流式加载
// ---------------------------------------------------------------------------

void TerrainEditStore::InsertEmptyChunk(ChunkCoord Coord)
{
    FChunkTerrainEdits Fresh;
    Fresh.Version = ++Epoch;
    Fresh.LastAccessTick = ++AccessTick;
    Chunks.emplace(Coord, std::move(Fresh));
}

void TerrainEditStore::InsertLoadedChunk(ChunkCoord Coord, std::span<const TerrainEdit> Edits)
{
    auto It = Chunks.find(Coord);
    if (It == Chunks.end())
    {
        It = Chunks.emplace(Coord, FChunkTerrainEdits{}).first;
    }
    else
    {
        LiveTiles -= static_cast<std::int32_t>(It->second.Tiles.size());
        It->second.Tiles.clear();
    }
    for (const TerrainEdit& Edit : Edits)
    {
        It->second.Tiles.emplace(Edit.Tile, Edit.HeightCm);
    }
    LiveTiles += static_cast<std::int32_t>(It->second.Tiles.size());
    It->second.LastAccessTick = ++AccessTick;
    It->second.bDirty = false;
    // 新载入的块有一个新版本号：UE 的缓存值必然不同 → 会重建这一块的网格。
    It->second.Version = ++Epoch;
}

void TerrainEditStore::ReleaseChunk(ChunkCoord Coord) noexcept
{
    const auto It = Chunks.find(Coord);
    if (It == Chunks.end())
    {
        return;
    }
    LiveTiles -= static_cast<std::int32_t>(It->second.Tiles.size());
    Chunks.erase(It);
}

bool TerrainEditStore::EnsureChunkLoaded(ChunkCoord Coord)
{
    auto It = Chunks.find(Coord);
    if (It != Chunks.end())
    {
        It->second.LastAccessTick = ++AccessTick;
        return true;
    }
    if (Storage == nullptr)
    {
        // 关闭流送：建一个空桶代表「已加载」，行为与旧版一致。
        InsertEmptyChunk(Coord);
        return true;
    }

    std::vector<TerrainEdit> Loaded;
    const auto Start = std::chrono::steady_clock::now();
    const EC1ChunkLoad Result = Storage->LoadChunk(Coord, Loaded);
    const auto ElapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::steady_clock::now() - Start)
                               .count();
    ++Stats.Loads;
    Stats.LastLoadMicroseconds = static_cast<std::int64_t>(ElapsedUs);
    Stats.MaxLoadMicroseconds = std::max(Stats.MaxLoadMicroseconds, static_cast<std::int64_t>(ElapsedUs));
    if (ElapsedUs > ChunkLoadBudgetMicroseconds)
    {
        ++Stats.SlowLoads;
    }

    if (Result == EC1ChunkLoad::Deferred)
    {
        // 不建桶：这块仍然「未加载」，TryGetEdit 返回 false，写操作被拒（见 WriteTileLocal）。
        ++Stats.DeferredLoads;
        Storage->RequestAsyncLoad(Coord);
        return false;
    }

    std::string Error;
    if (!ValidateChunkEdits(Loaded, &Error))
    {
        ++Stats.InvalidLoads;
        return false;
    }
    if (Loaded.empty())
    {
        ++Stats.LoadMisses;
        InsertEmptyChunk(Coord);
    }
    else
    {
        InsertLoadedChunk(Coord, Loaded);
    }

    // 窗口上限：载入新块后按 LRU 收一次（会先写回被挤出去的脏块）。
    if (MaxResidentChunks > 0 &&
        static_cast<std::int32_t>(Chunks.size()) > MaxResidentChunks)
    {
        EnforceResidentLimit();
    }
    return true;
}

bool TerrainEditStore::UnloadChunk(ChunkCoord Coord)
{
    const auto It = Chunks.find(Coord);
    if (It == Chunks.end())
    {
        return false;
    }
    if (Storage == nullptr)
    {
        // 没有后端：卸载等于丢数据，直接拒绝（调用方应先接上 Storage）。
        return false;
    }
    if (It->second.bDirty)
    {
        std::vector<TerrainEdit> Edits;
        Edits.reserve(It->second.Tiles.size());
        for (const auto& [Tile, HeightCm] : It->second.Tiles)
        {
            Edits.push_back(TerrainEdit{Tile, HeightCm});
        }
        if (!Storage->SaveChunk(Coord, Edits))
        {
            // 写回失败 → 保持驻留，绝不丢玩家的地形改动。
            ++Stats.SaveFailures;
            return false;
        }
        ++Stats.Saves;
        It->second.bDirty = false;
    }
    ReleaseChunk(Coord);
    ++Stats.Unloads;
    return true;
}

std::int32_t TerrainEditStore::UnloadAround(ChunkCoord Center, std::int32_t RadiusChunks)
{
    if (RadiusChunks < 0)
    {
        RadiusChunks = 0;
    }
    std::vector<ChunkCoord> Victims;
    for (const auto& [Coord, Chunk] : Chunks)
    {
        (void)Chunk;
        const std::int64_t DX = static_cast<std::int64_t>(Coord.X) - Center.X;
        const std::int64_t DY = static_cast<std::int64_t>(Coord.Y) - Center.Y;
        if (DX < -RadiusChunks || DX > RadiusChunks || DY < -RadiusChunks || DY > RadiusChunks)
        {
            Victims.push_back(Coord);
        }
    }
    std::int32_t Unloaded = 0;
    for (const ChunkCoord Coord : Victims)
    {
        if (UnloadChunk(Coord))
        {
            ++Unloaded;
        }
    }
    return Unloaded;
}

std::int32_t TerrainEditStore::UnloadAll()
{
    std::vector<ChunkCoord> All;
    All.reserve(Chunks.size());
    for (const auto& [Coord, Chunk] : Chunks)
    {
        (void)Chunk;
        All.push_back(Coord);
    }
    std::int32_t Unloaded = 0;
    for (const ChunkCoord Coord : All)
    {
        if (UnloadChunk(Coord))
        {
            ++Unloaded;
        }
    }
    return Unloaded;
}

void TerrainEditStore::TouchChunk(ChunkCoord Coord) noexcept
{
    const auto It = Chunks.find(Coord);
    if (It != Chunks.end())
    {
        It->second.LastAccessTick = ++AccessTick;
    }
}

std::int32_t TerrainEditStore::EnforceResidentLimit()
{
    if (Storage == nullptr || MaxResidentChunks <= 0 ||
        static_cast<std::int32_t>(Chunks.size()) <= MaxResidentChunks)
    {
        return 0;
    }
    std::vector<std::pair<std::uint64_t, ChunkCoord>> Order;
    Order.reserve(Chunks.size());
    for (const auto& [Coord, Chunk] : Chunks)
    {
        Order.emplace_back(Chunk.LastAccessTick, Coord);
    }
    std::sort(Order.begin(), Order.end(),
              [](const auto& Left, const auto& Right) { return Left.first < Right.first; });

    std::int32_t Unloaded = 0;
    std::size_t Index = 0;
    while (static_cast<std::int32_t>(Chunks.size()) > MaxResidentChunks && Index < Order.size())
    {
        if (UnloadChunk(Order[Index].second))
        {
            ++Unloaded;
        }
        ++Index;
    }
    return Unloaded;
}

std::vector<ChunkCoord> TerrainEditStore::GetLoadedChunks() const
{
    std::vector<ChunkCoord> Out;
    Out.reserve(Chunks.size());
    for (const auto& [Coord, Chunk] : Chunks)
    {
        (void)Chunk;
        Out.push_back(Coord);
    }
    return Out;
}

std::vector<ChunkCoord> TerrainEditStore::GetDirtyChunks() const
{
    std::vector<ChunkCoord> Out;
    for (const auto& [Coord, Chunk] : Chunks)
    {
        if (Chunk.bDirty)
        {
            Out.push_back(Coord);
        }
    }
    return Out;
}

bool TerrainEditStore::IsChunkDirty(ChunkCoord Coord) const noexcept
{
    const auto It = Chunks.find(Coord);
    return It != Chunks.end() && It->second.bDirty;
}

void TerrainEditStore::MarkChunkClean(ChunkCoord Coord) noexcept
{
    const auto It = Chunks.find(Coord);
    if (It != Chunks.end())
    {
        It->second.bDirty = false;
    }
}

bool TerrainEditStore::FlushDirtyChunks()
{
    if (Storage == nullptr)
    {
        // 关闭流送时没有后端可写；这不是错误，但也没写任何东西。
        return true;
    }
    bool bAllOk = true;
    for (const ChunkCoord Coord : GetDirtyChunks())
    {
        const auto It = Chunks.find(Coord);
        if (It == Chunks.end())
        {
            continue;
        }
        std::vector<TerrainEdit> Edits;
        Edits.reserve(It->second.Tiles.size());
        for (const auto& [Tile, HeightCm] : It->second.Tiles)
        {
            Edits.push_back(TerrainEdit{Tile, HeightCm});
        }
        if (Storage->SaveChunk(Coord, Edits))
        {
            ++Stats.Saves;
            It->second.bDirty = false;
        }
        else
        {
            ++Stats.SaveFailures;
            bAllOk = false;
        }
    }
    return bAllOk;
}

} // namespace World::WorldGen
