// world - 地块差分与 RLE 编解码（S2，引擎无关）。
//
// 地形由 Seed + 区块坐标 程序化重建，不落盘；存档只保存「相对程序化地形的改动」。
// 本单元提供两层：
//   1. TileDiff：稀疏改动集，按地块下标升序，只记录非 0 值；
//   2. EncodeTileRle / DecodeTileRle：把完整 64×64 地块值数组压成 RLE。
//
// RLE 线上格式（版本 0，无头部，小端）：
//   重复 N 次：uint16 count（1..4096，小端）+ uint8 value
//   所有 count 之和必须恰好等于 4096；不允许尾部多余字节。
// 空差分编码为 3 字节（count=4096, value=0）。格式细节与 S4 存档格式解耦，
// S4 可以原样包进区块记录，也可以在里面加自己的版本头。
#pragma once

#include "FactorySim/Core/World/ChunkCoord.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::WorldGen
{

using TileValue = std::uint8_t;

/// 0 = 与程序化地形一致（无改动）。1..255 的语义由游戏/表现层定义
/// （例如 1=地基、2=挖空、3=铺路）；S2 只负责存取，不解释这些值。
inline constexpr TileValue PristineTile = 0;

/// 一条地块改动。Tile 是 0..4095 的区块内线性下标，Value 非 0。
struct TileEdit
{
    std::uint16_t Tile = 0;
    TileValue Value = PristineTile;

    friend constexpr bool operator==(const TileEdit&, const TileEdit&) = default;
};

inline constexpr std::size_t TileRleRecordSize = 3;
inline constexpr std::size_t MaxTileRleBytes = static_cast<std::size_t>(TilesPerChunk) * TileRleRecordSize;

/// 稀疏的地块改动集。Set 的时间复杂度 O(n)，区块内最多 4096 条，够用且实现简单。
class FACTORYSIM_API TileDiff
{
public:
    /// 写入一条改动；Value == 0 表示撤销该地块的改动。Tile 越界返回 false。
    bool Set(std::uint16_t Tile, TileValue Value);

    /// 按区块内局部坐标写入（X/Y 必须在 0..63）。
    bool SetAt(std::int32_t LocalX, std::int32_t LocalY, TileValue Value);

    /// 读取改动值；未改动或越界返回 PristineTile。
    TileValue Get(std::uint16_t Tile) const noexcept;

    TileValue GetAt(std::int32_t LocalX, std::int32_t LocalY) const noexcept;

    bool IsModified(std::uint16_t Tile) const noexcept;

    void Clear() noexcept;

    bool Empty() const noexcept
    {
        return Edits.empty();
    }

    std::size_t ModifiedCount() const noexcept
    {
        return Edits.size();
    }

    const std::vector<TileEdit>& GetEdits() const noexcept
    {
        return Edits;
    }

    /// 把差分叠加到程序化地形值上：有改动返回改动值，否则返回 BaseValue。
    TileValue Apply(std::uint16_t Tile, TileValue BaseValue) const noexcept;

    /// 原地把差分应用到完整地块数组（长度必须是 4096）。
    bool ApplyTo(std::span<TileValue> Tiles) const noexcept;

    /// 编码成 RLE 字节流（空差分 = 3 字节）。
    std::vector<std::uint8_t> EncodeRle() const;

    /// 从 RLE 字节流解码；失败时不修改 Out，并写入英文错误说明。
    static bool DecodeRle(
        std::span<const std::uint8_t> Bytes, TileDiff& Out, std::string* OutError = nullptr);

    /// 从完整地块数组构造稀疏差分（丢弃 0 值）。
    static TileDiff FromTiles(std::span<const TileValue> Tiles);

    /// 校验并按 Tile 升序归一化外部改动（S4 读档用）；越界/重复/0 值返回 false。
    static bool FromEdits(std::span<const TileEdit> Edits, TileDiff& Out, std::string* OutError = nullptr);

private:
    std::vector<TileEdit> Edits; // 按 Tile 升序，Value != 0
};

/// 把长度 4096 的地块数组编码成 RLE。长度不符时返回空字节流。
FACTORYSIM_API std::vector<std::uint8_t> EncodeTileRle(std::span<const TileValue> Tiles);

/// 把 RLE 解码到长度 4096 的地块数组。失败返回 false 并写错误说明。
FACTORYSIM_API bool DecodeTileRle(
    std::span<const std::uint8_t> Bytes, std::span<TileValue> OutTiles, std::string* OutError = nullptr);

} // namespace World::WorldGen
