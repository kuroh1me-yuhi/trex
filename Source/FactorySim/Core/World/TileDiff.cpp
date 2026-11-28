// world - 地块差分与 RLE 编解码实现（S2，引擎无关）。
#include "FactorySim/Core/World/TileDiff.h"

#include <algorithm>
#include <array>

namespace World::WorldGen
{
namespace
{

void SetError(std::string* OutError, const char* Message)
{
    if (OutError != nullptr)
    {
        *OutError = Message;
    }
}

} // namespace

bool TileDiff::Set(std::uint16_t Tile, TileValue Value)
{
    if (Tile >= static_cast<std::uint16_t>(TilesPerChunk))
    {
        return false;
    }

    const auto It = std::lower_bound(
        Edits.begin(), Edits.end(), Tile, [](const TileEdit& Edit, std::uint16_t InTile) {
            return Edit.Tile < InTile;
        });

    if (It != Edits.end() && It->Tile == Tile)
    {
        if (Value == PristineTile)
        {
            Edits.erase(It);
        }
        else
        {
            It->Value = Value;
        }
        return true;
    }

    if (Value != PristineTile)
    {
        Edits.insert(It, TileEdit{Tile, Value});
    }
    return true;
}

bool TileDiff::SetAt(std::int32_t LocalX, std::int32_t LocalY, TileValue Value)
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return false;
    }
    return Set(LocalTileIndex(LocalX, LocalY), Value);
}

TileValue TileDiff::Get(std::uint16_t Tile) const noexcept
{
    if (Tile >= static_cast<std::uint16_t>(TilesPerChunk))
    {
        return PristineTile;
    }

    const auto It = std::lower_bound(
        Edits.begin(), Edits.end(), Tile, [](const TileEdit& Edit, std::uint16_t InTile) {
            return Edit.Tile < InTile;
        });
    return (It != Edits.end() && It->Tile == Tile) ? It->Value : PristineTile;
}

TileValue TileDiff::GetAt(std::int32_t LocalX, std::int32_t LocalY) const noexcept
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return PristineTile;
    }
    return Get(LocalTileIndex(LocalX, LocalY));
}

bool TileDiff::IsModified(std::uint16_t Tile) const noexcept
{
    return Get(Tile) != PristineTile;
}

void TileDiff::Clear() noexcept
{
    Edits.clear();
}

TileValue TileDiff::Apply(std::uint16_t Tile, TileValue BaseValue) const noexcept
{
    const TileValue Diff = Get(Tile);
    return Diff != PristineTile ? Diff : BaseValue;
}

bool TileDiff::ApplyTo(std::span<TileValue> Tiles) const noexcept
{
    if (Tiles.size() != static_cast<std::size_t>(TilesPerChunk))
    {
        return false;
    }
    for (const TileEdit& Edit : Edits)
    {
        Tiles[Edit.Tile] = Edit.Value;
    }
    return true;
}

std::vector<std::uint8_t> TileDiff::EncodeRle() const
{
    std::array<TileValue, TilesPerChunk> Tiles{};
    ApplyTo(Tiles);
    return EncodeTileRle(Tiles);
}

bool TileDiff::DecodeRle(std::span<const std::uint8_t> Bytes, TileDiff& Out, std::string* OutError)
{
    std::array<TileValue, TilesPerChunk> Tiles{};
    if (!DecodeTileRle(Bytes, Tiles, OutError))
    {
        return false;
    }
    Out = FromTiles(Tiles);
    return true;
}

TileDiff TileDiff::FromTiles(std::span<const TileValue> Tiles)
{
    TileDiff Result;
    if (Tiles.size() != static_cast<std::size_t>(TilesPerChunk))
    {
        return Result;
    }

    Result.Edits.reserve(32);
    for (std::size_t Index = 0; Index < Tiles.size(); ++Index)
    {
        if (Tiles[Index] != PristineTile)
        {
            Result.Edits.push_back(TileEdit{static_cast<std::uint16_t>(Index), Tiles[Index]});
        }
    }
    return Result;
}

bool TileDiff::FromEdits(std::span<const TileEdit> Edits, TileDiff& Out, std::string* OutError)
{
    std::vector<TileEdit> Sorted(Edits.begin(), Edits.end());
    std::sort(Sorted.begin(), Sorted.end(), [](const TileEdit& Left, const TileEdit& Right) {
        return Left.Tile < Right.Tile;
    });

    for (std::size_t Index = 0; Index < Sorted.size(); ++Index)
    {
        const TileEdit& Edit = Sorted[Index];
        if (Edit.Tile >= static_cast<std::uint16_t>(TilesPerChunk))
        {
            SetError(OutError, "tile edit index out of range");
            return false;
        }
        if (Edit.Value == PristineTile)
        {
            SetError(OutError, "tile edit value must be non-zero for a diff");
            return false;
        }
        if (Index > 0 && Sorted[Index - 1].Tile == Edit.Tile)
        {
            SetError(OutError, "duplicate tile edit");
            return false;
        }
    }

    TileDiff Result;
    Result.Edits = std::move(Sorted);
    Out = std::move(Result);
    return true;
}

std::vector<std::uint8_t> EncodeTileRle(std::span<const TileValue> Tiles)
{
    std::vector<std::uint8_t> Bytes;
    if (Tiles.size() != static_cast<std::size_t>(TilesPerChunk))
    {
        return Bytes;
    }

    Bytes.reserve(TileRleRecordSize * 8);
    std::size_t RunStart = 0;
    while (RunStart < Tiles.size())
    {
        std::size_t RunEnd = RunStart + 1;
        while (RunEnd < Tiles.size() && Tiles[RunEnd] == Tiles[RunStart])
        {
            ++RunEnd;
        }

        const auto Count = static_cast<std::uint16_t>(RunEnd - RunStart);
        Bytes.push_back(static_cast<std::uint8_t>(Count & 0xFFu));
        Bytes.push_back(static_cast<std::uint8_t>(Count >> 8));
        Bytes.push_back(Tiles[RunStart]);
        RunStart = RunEnd;
    }
    return Bytes;
}

bool DecodeTileRle(std::span<const std::uint8_t> Bytes, std::span<TileValue> OutTiles, std::string* OutError)
{
    if (OutTiles.size() != static_cast<std::size_t>(TilesPerChunk))
    {
        SetError(OutError, "target tile array must hold 4096 tiles");
        return false;
    }
    if (Bytes.empty())
    {
        SetError(OutError, "RLE payload is empty");
        return false;
    }
    if (Bytes.size() % TileRleRecordSize != 0)
    {
        SetError(OutError, "RLE payload size is not a multiple of 3");
        return false;
    }

    std::array<TileValue, TilesPerChunk> Decoded{};
    std::size_t DecodedCount = 0;
    for (std::size_t Offset = 0; Offset < Bytes.size(); Offset += TileRleRecordSize)
    {
        const auto Count = static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(Bytes[Offset]) |
            static_cast<std::uint16_t>(static_cast<std::uint16_t>(Bytes[Offset + 1]) << 8));
        const TileValue Value = Bytes[Offset + 2];

        if (Count == 0)
        {
            SetError(OutError, "RLE run count must be in 1..4096");
            return false;
        }
        if (DecodedCount + Count > static_cast<std::size_t>(TilesPerChunk))
        {
            SetError(OutError, "RLE run overflows the 4096-tile grid");
            return false;
        }

        std::fill_n(Decoded.begin() + static_cast<std::ptrdiff_t>(DecodedCount), Count, Value);
        DecodedCount += Count;
    }

    if (DecodedCount != static_cast<std::size_t>(TilesPerChunk))
    {
        SetError(OutError, "RLE payload does not cover all 4096 tiles");
        return false;
    }

    std::copy(Decoded.begin(), Decoded.end(), OutTiles.begin());
    return true;
}

} // namespace World::WorldGen
