// world - 区块数据容器（S2，引擎无关）。
//
// 一个 Chunk 是 64×64 地块。这里只放「属于区块」的持久数据：
//   - 机器/传送带的摆放（模拟状态在 S3 的 SimWorld 里，不复制到这里）；
//   - 相对程序化地形的差分（TerrainDiff）；
//   - 生成/脏标记。
// 机器 DefId 与 S1 生成的 MachineDef::Id 对齐；传送带 Tier 与 S1 BeltTier 1..3 对齐。
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySim/Core/Generated/DataTables.h"
#include "FactorySim/Core/World/ChunkCoord.h"
#include "FactorySim/Core/World/TileDiff.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::WorldGen
{

/// 旋转：0=北(+Y) 1=东(+X) 2=南(-Y) 3=西(-X)。奇数旋转会交换占地宽高。
enum class Rotation : std::uint8_t
{
    North = 0,
    East = 1,
    South = 2,
    West = 3,
};

inline constexpr std::uint8_t RotationCount = 4;

/// 机器摆放。X/Y 是区块内脚点地块（0..63），不是全局坐标。
/// RecipeId / 进度 / 缓冲等运行期状态由 S3 拥有，本结构只存存档需要的静态摆放。
struct MachinePlacement
{
    std::uint16_t DefId = Data::InvalidId; // S1 MachineDef::Id
    std::uint16_t RecipeId = Data::InvalidId;
    std::uint8_t X = 0;
    std::uint8_t Y = 0;
    std::uint8_t Rotation = 0;

    friend constexpr bool operator==(const MachinePlacement&, const MachinePlacement&) = default;
};

/// 一格传送带。Tile 是区块内 0..4095 线性下标；Tier 对应 S1 BeltTier。
struct BeltPlacement
{
    std::uint16_t Tile = 0;
    std::uint8_t Direction = 0; // 0..3，含义同 Rotation
    std::uint8_t Tier = 1;      // 1..3

    friend constexpr bool operator==(const BeltPlacement&, const BeltPlacement&) = default;
};

/// 区块脏标记。S4 存档可以只写 bSave 为真的区块。
struct ChunkDirtyFlags
{
    bool bTerrain = false;  // 地块差分变了，渲染/碰撞要重建
    bool bEntities = false; // 机器/传送带增删
    bool bSave = false;     // 需要写进存档

    bool Any() const noexcept
    {
        return bTerrain || bEntities || bSave;
    }

    void Clear() noexcept
    {
        bTerrain = false;
        bEntities = false;
        bSave = false;
    }
};

struct FACTORYSIM_API Chunk
{
    ChunkCoord Coord{};
    std::vector<MachinePlacement> Machines;
    std::vector<BeltPlacement> Belts;
    TileDiff TerrainDiff;
    bool bGenerated = false;
    ChunkDirtyFlags Dirty;

    /// 检查机器能否放下：定义存在、旋转合法、占地不越界、不与现有机器/传送带重叠。
    bool CanPlaceMachine(const MachinePlacement& Placement, const char** OutError = nullptr) const;

    /// 放入一台机器；成功后 Machines 追加并置 Dirty.bEntities / bSave。
    bool AddMachine(const MachinePlacement& Placement, const char** OutError = nullptr);

    /// 按索引删除机器；索引越界返回 false。
    bool RemoveMachine(std::size_t Index);

    /// 占用该地块的机器；没有则返回 nullptr（会按占地判定）。
    const MachinePlacement* FindMachineAt(std::int32_t LocalX, std::int32_t LocalY) const;

    /// 放入一格传送带；地块必须为空且 Tier 1..3、Direction 0..3。
    bool AddBelt(const BeltPlacement& Placement, const char** OutError = nullptr);

    /// 删除该地块上的传送带；不存在返回 false。
    bool RemoveBelt(std::uint16_t Tile);

    const BeltPlacement* FindBeltAt(std::uint16_t Tile) const noexcept;

    /// 地块是否被机器（含占地）或传送带占用。
    bool IsTileOccupied(std::int32_t LocalX, std::int32_t LocalY) const;

    /// 标记地形改动需要重建/存档。
    void MarkTerrainDirty() noexcept
    {
        Dirty.bTerrain = true;
        Dirty.bSave = true;
    }

    /// 清空区块内容（保留 Coord）。
    void Clear() noexcept;
};

} // namespace World::WorldGen
