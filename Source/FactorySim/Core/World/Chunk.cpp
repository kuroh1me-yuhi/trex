// world - 区块容器实现（S2，引擎无关）。
#include "FactorySim/Core/World/Chunk.h"

#include <algorithm>

namespace World::WorldGen
{
namespace
{

struct Footprint
{
    std::int32_t Width = 0;
    std::int32_t Height = 0;
};

bool ResolveFootprint(std::uint16_t DefId, std::uint8_t Rotation, Footprint& Out) noexcept
{
    if (Rotation >= RotationCount)
    {
        return false;
    }
    const Data::MachineDef* Def = Data::FindMachineDef(DefId);
    if (Def == nullptr)
    {
        return false;
    }

    const bool bSwap = (Rotation % 2) != 0;
    Out.Width = bSwap ? Def->Height : Def->Width;
    Out.Height = bSwap ? Def->Width : Def->Height;
    return Out.Width > 0 && Out.Height > 0;
}

bool RectsOverlap(
    std::int32_t AX, std::int32_t AY, std::int32_t AWidth, std::int32_t AHeight,
    std::int32_t BX, std::int32_t BY, std::int32_t BWidth, std::int32_t BHeight) noexcept
{
    return AX < BX + BWidth && BX < AX + AWidth && AY < BY + BHeight && BY < AY + AHeight;
}

void SetError(const char** OutError, const char* Message) noexcept
{
    if (OutError != nullptr)
    {
        *OutError = Message;
    }
}

} // namespace

bool Chunk::CanPlaceMachine(const MachinePlacement& Placement, const char** OutError) const
{
    Footprint Size;
    if (!ResolveFootprint(Placement.DefId, Placement.Rotation, Size))
    {
        SetError(OutError, "machine def or rotation is invalid");
        return false;
    }

    if (Placement.X + Size.Width > ChunkSizeTiles || Placement.Y + Size.Height > ChunkSizeTiles)
    {
        SetError(OutError, "machine footprint is outside the chunk");
        return false;
    }

    for (const MachinePlacement& Existing : Machines)
    {
        Footprint ExistingSize;
        if (!ResolveFootprint(Existing.DefId, Existing.Rotation, ExistingSize))
        {
            continue; // 损坏数据不阻塞检查，由 Smoke/存档校验负责
        }
        if (RectsOverlap(
                Placement.X, Placement.Y, Size.Width, Size.Height,
                Existing.X, Existing.Y, ExistingSize.Width, ExistingSize.Height))
        {
            SetError(OutError, "machine overlaps another machine");
            return false;
        }
    }

    for (const BeltPlacement& Belt : Belts)
    {
        const std::int32_t BeltX = LocalTileX(Belt.Tile);
        const std::int32_t BeltY = LocalTileY(Belt.Tile);
        if (BeltX >= Placement.X && BeltX < Placement.X + Size.Width &&
            BeltY >= Placement.Y && BeltY < Placement.Y + Size.Height)
        {
            SetError(OutError, "machine overlaps a belt");
            return false;
        }
    }

    return true;
}

bool Chunk::AddMachine(const MachinePlacement& Placement, const char** OutError)
{
    if (!CanPlaceMachine(Placement, OutError))
    {
        return false;
    }

    Machines.push_back(Placement);
    Dirty.bEntities = true;
    Dirty.bSave = true;
    return true;
}

bool Chunk::RemoveMachine(std::size_t Index)
{
    if (Index >= Machines.size())
    {
        return false;
    }

    Machines.erase(Machines.begin() + static_cast<std::ptrdiff_t>(Index));
    Dirty.bEntities = true;
    Dirty.bSave = true;
    return true;
}

const MachinePlacement* Chunk::FindMachineAt(std::int32_t LocalX, std::int32_t LocalY) const
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return nullptr;
    }

    for (const MachinePlacement& Existing : Machines)
    {
        Footprint Size;
        if (!ResolveFootprint(Existing.DefId, Existing.Rotation, Size))
        {
            continue;
        }
        if (LocalX >= Existing.X && LocalX < Existing.X + Size.Width &&
            LocalY >= Existing.Y && LocalY < Existing.Y + Size.Height)
        {
            return &Existing;
        }
    }
    return nullptr;
}

bool Chunk::AddBelt(const BeltPlacement& Placement, const char** OutError)
{
    if (Placement.Tile >= static_cast<std::uint16_t>(TilesPerChunk))
    {
        SetError(OutError, "belt tile index is out of range");
        return false;
    }
    if (Placement.Direction >= RotationCount)
    {
        SetError(OutError, "belt direction is invalid");
        return false;
    }
    if (Placement.Tier < 1 || Placement.Tier > 3)
    {
        SetError(OutError, "belt tier must be 1..3");
        return false;
    }
    if (FindBeltAt(Placement.Tile) != nullptr)
    {
        SetError(OutError, "belt tile is already occupied");
        return false;
    }

    const std::int32_t BeltX = LocalTileX(Placement.Tile);
    const std::int32_t BeltY = LocalTileY(Placement.Tile);
    if (FindMachineAt(BeltX, BeltY) != nullptr)
    {
        SetError(OutError, "belt overlaps a machine");
        return false;
    }

    Belts.push_back(Placement);
    Dirty.bEntities = true;
    Dirty.bSave = true;
    return true;
}

bool Chunk::RemoveBelt(std::uint16_t Tile)
{
    const auto It = std::find_if(Belts.begin(), Belts.end(), [Tile](const BeltPlacement& Belt) {
        return Belt.Tile == Tile;
    });
    if (It == Belts.end())
    {
        return false;
    }

    Belts.erase(It);
    Dirty.bEntities = true;
    Dirty.bSave = true;
    return true;
}

const BeltPlacement* Chunk::FindBeltAt(std::uint16_t Tile) const noexcept
{
    for (const BeltPlacement& Belt : Belts)
    {
        if (Belt.Tile == Tile)
        {
            return &Belt;
        }
    }
    return nullptr;
}

bool Chunk::IsTileOccupied(std::int32_t LocalX, std::int32_t LocalY) const
{
    if (!IsInsideChunk(LocalX, LocalY))
    {
        return false;
    }
    return FindMachineAt(LocalX, LocalY) != nullptr || FindBeltAt(LocalTileIndex(LocalX, LocalY)) != nullptr;
}

void Chunk::Clear() noexcept
{
    Machines.clear();
    Belts.clear();
    TerrainDiff.Clear();
    bGenerated = false;
    Dirty.Clear();
}

} // namespace World::WorldGen
