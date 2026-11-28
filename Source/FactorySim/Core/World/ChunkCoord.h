// world - 区块坐标与世界尺度常量（S2，引擎无关）。
//
// 世界以「地块」为最小单位：1 地块 = 1×1 m，一个区块 = 64×64 地块 = 64×64 m。
// 全局地块坐标用 int32；区块坐标 = floor(全局地块坐标 / 64)，负坐标也按数学下取整落格。
// 本文件不 include 任何 Unreal 头文件（game/12 分阶段执行计划.md 第 1 节规则 7）。
#pragma once

#include <cstddef>
#include <cstdint>

namespace World::WorldGen
{

inline constexpr std::int32_t TileSizeMeters = 1;
inline constexpr std::int32_t ChunkSizeMeters = 64;
inline constexpr std::int32_t ChunkSizeTiles = ChunkSizeMeters / TileSizeMeters;
inline constexpr std::int32_t TilesPerChunk = ChunkSizeTiles * ChunkSizeTiles;
inline constexpr std::int32_t CmPerMeter = 100;
inline constexpr std::int32_t TileSizeCm = TileSizeMeters * CmPerMeter;

/// 区块坐标（单位：区块）。int32 覆盖 ±20 亿个区块，远超实际玩法范围。
struct ChunkCoord
{
    std::int32_t X = 0;
    std::int32_t Y = 0;

    friend constexpr bool operator==(const ChunkCoord&, const ChunkCoord&) = default;
};

constexpr bool operator!=(const ChunkCoord& Left, const ChunkCoord& Right) noexcept
{
    return !(Left == Right);
}

constexpr ChunkCoord operator+(const ChunkCoord& Left, const ChunkCoord& Right) noexcept
{
    return ChunkCoord{Left.X + Right.X, Left.Y + Right.Y};
}

constexpr ChunkCoord operator-(const ChunkCoord& Left, const ChunkCoord& Right) noexcept
{
    return ChunkCoord{Left.X - Right.X, Left.Y - Right.Y};
}

/// 供 std::map / std::set 使用，按 Y 先 X 后排序。
struct ChunkCoordLess
{
    constexpr bool operator()(const ChunkCoord& Left, const ChunkCoord& Right) const noexcept
    {
        return Left.Y != Right.Y ? Left.Y < Right.Y : Left.X < Right.X;
    }
};

/// 向下取整的整数除法。C++ 的 / 向 0 截断，负坐标会落到错误的区块。
constexpr std::int64_t FloorDiv(std::int64_t A, std::int64_t B) noexcept
{
    const std::int64_t Quotient = A / B;
    return (A % B != 0 && ((A < 0) != (B < 0))) ? Quotient - 1 : Quotient;
}

constexpr std::int64_t FloorMod(std::int64_t A, std::int64_t B) noexcept
{
    return A - FloorDiv(A, B) * B;
}

/// 全局地块坐标 → 区块坐标（负坐标见 FloorDiv）。
constexpr ChunkCoord WorldTileToChunk(std::int32_t WorldTileX, std::int32_t WorldTileY) noexcept
{
    return ChunkCoord{
        static_cast<std::int32_t>(FloorDiv(WorldTileX, ChunkSizeTiles)),
        static_cast<std::int32_t>(FloorDiv(WorldTileY, ChunkSizeTiles))};
}

/// 区块内局部地块坐标是否合法（0..63）。
constexpr bool IsInsideChunk(std::int32_t LocalX, std::int32_t LocalY) noexcept
{
    return LocalX >= 0 && LocalY >= 0 && LocalX < ChunkSizeTiles && LocalY < ChunkSizeTiles;
}

/// 区块内局部坐标 → 0..4095 的线性下标（Y 优先，行为主序）。
constexpr std::uint16_t LocalTileIndex(std::int32_t LocalX, std::int32_t LocalY) noexcept
{
    return static_cast<std::uint16_t>(LocalY * ChunkSizeTiles + LocalX);
}

constexpr std::uint8_t LocalTileX(std::uint16_t Tile) noexcept
{
    return static_cast<std::uint8_t>(Tile % ChunkSizeTiles);
}

constexpr std::uint8_t LocalTileY(std::uint16_t Tile) noexcept
{
    return static_cast<std::uint8_t>(Tile / ChunkSizeTiles);
}

/// 32 位雪崩哈希。只用无符号回绕，跨平台结果一致，不依赖 std::hash 或 std::random。
constexpr std::uint32_t Hash32(std::uint32_t Value) noexcept
{
    Value ^= Value >> 16;
    Value *= 0x7FEB352Du;
    Value ^= Value >> 15;
    Value *= 0x846CA68Bu;
    Value ^= Value >> 16;
    return Value;
}

constexpr std::uint32_t HashCombine(std::uint32_t A, std::uint32_t B) noexcept
{
    return Hash32(A ^ (B + 0x9E3779B9u + (A << 6) + (A >> 2)));
}

/// 由种子与区块坐标得到稳定的 32 位哈希（世界生成的唯一随机源）。
constexpr std::uint32_t HashChunkCoord(ChunkCoord Coord, std::uint32_t Seed) noexcept
{
    const std::uint32_t HashX = HashCombine(static_cast<std::uint32_t>(Coord.X), Seed);
    return HashCombine(HashX, static_cast<std::uint32_t>(Coord.Y));
}

} // namespace World::WorldGen
