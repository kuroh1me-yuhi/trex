// world - S7 资源节点（把 S2 的 OreGenerator / 矿脉接进玩法层，引擎无关）。
//
// S2 的矿脉是「按种子重建」的：`OreGenerator::GenerateChunk(ChunkTerrain)` 给出
// 每个地块的矿种（`ChunkOres::TileOre`）与每条矿脉的有限储量（`OreVein::Reserve`）。
// 本类负责：
//   - 按需生成并缓存区块矿脉（懒加载，不在启动时生成全世界）；
//   - 查询某个地块/某个矩形下的矿种与储量（建造预览、采矿机产物）；
//   - 实现 S3 的 `IMinerOreProvider`：采矿机产出一件（矿脉不可抽干时不扣储量），
//     有限储量矿脉耗尽时返回 false（S3 的 TickMiner 会停在 MissingInput）；
//   - 统计：已采出件数、已耗尽矿脉数、已生成区块数（HUD/验收日志用）。
//
// 不落盘：矿脉储量是运行期状态（S2 的设计是地形不落盘、矿脉由种子重建）。
// 读档后储量回到满值——这是 S7 已知边界，见完成报告。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySim/Core/Sim/Machine.h"
#include "FactorySim/Core/World/OreGenerator.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace World::Game
{

/// 一个可放采矿机的矿点（脚点 + 该处矿种）。
struct FOreSpot
{
    bool bFound = false;
    int32_t X = 0;
    int32_t Y = 0;
    WorldGen::OreType Type = WorldGen::OreType::Magnetite;
    int32_t OreTiles = 0;   // 脚点矩形内是矿的地块数
    int32_t Reserve = 0;    // 脚点矩形内的总储量
    int32_t Distance = 0;   // 到搜索中心的切比雪夫距离
};

class FOreField final : public Sim::IMinerOreProvider
{
public:
    /// 缓存上限：防止玩家一直往边上走把内存吃光（每区块约 30 KB）。
    static constexpr int32_t MaxCachedChunks = 512;

    void Initialize(const WorldGen::TerrainGenerator& InTerrain, std::uint32_t InSeed);
    void Clear();

    bool IsInitialized() const noexcept
    {
        return Terrain != nullptr;
    }
    std::uint32_t GetSeed() const noexcept
    {
        return Seed;
    }

    /// 取一个已生成区块的矿脉数据；没有生成返回 nullptr（不触发生成）。
    const WorldGen::ChunkOres* FindChunk(WorldGen::ChunkCoord Coord) const;
    /// 取区块矿脉；没有就生成。缓存满时返回 nullptr。
    const WorldGen::ChunkOres* EnsureChunk(WorldGen::ChunkCoord Coord) const;

    /// 全局地块的矿种；没有矿返回 false。Reserve 返回该地块所属矿脉剩余储量。
    bool TryGetOreAt(std::int32_t WorldX, std::int32_t WorldY, WorldGen::OreType& OutType,
                     std::int32_t* OutReserve = nullptr) const;
    std::int32_t GetReserveAt(std::int32_t WorldX, std::int32_t WorldY) const;

    /// 矩形内数量最多的矿种（采矿机脚点判定用）。清单第 4 项：统计的是「可采矿种」——
    /// 主矿、重合矿脉、伴生矿地块都算，所以伴生矿富集的脚点也能放对应矿种的采矿机。
    bool DominantOreInRect(std::int32_t X, std::int32_t Y, std::int32_t Width, std::int32_t Height,
                           WorldGen::OreType& OutType, std::int32_t* OutOreTiles = nullptr) const;
    /// 旧口径：只统计主矿（首个占用地块的矿脉）的储量，供兼容旧调用方。
    std::int32_t ReserveInRect(std::int32_t X, std::int32_t Y, std::int32_t Width,
                               std::int32_t Height) const;
    /// 某地块上「该矿种」的可采储量：覆盖该地块的同种主矿 + 伴生矿（主矿未采空时）。
    std::int32_t GetMinableReserveAt(std::int32_t WorldX, std::int32_t WorldY,
                                     WorldGen::OreType Type) const;
    /// 矩形内「该矿种」的可采储量合计（FindMinerSpot 的储量比较、0 储量脚点过滤用）。
    std::int32_t GetMinableReserveInRect(std::int32_t X, std::int32_t Y, std::int32_t Width,
                                         std::int32_t Height, WorldGen::OreType Type) const;

    /// 在 Center 周围按区块环向外找最适合放采矿机的脚点（优先矿地块多/离得近/储量大）。
    /// PreferredOreType >= 0 时，该矿种的候选优先级最高（demo 要铁/铜才能跑熔炼→组装）。
    FOreSpot FindMinerSpot(std::int32_t CenterX, std::int32_t CenterY, int32_t MaxChunkRadius = 3,
                           std::int32_t FootprintWidth = 2, std::int32_t FootprintHeight = 2,
                           int32_t PreferredOreType = -1) const;

    // ---- 统计 ----
    int32_t GetCachedChunkCount() const noexcept
    {
        return static_cast<int32_t>(Chunks.size());
    }
    std::int32_t GetGeneratedChunkCount() const noexcept
    {
        return GeneratedChunks;
    }
    std::int64_t GetTotalExtracted() const noexcept
    {
        return TotalExtracted;
    }
    int32_t GetDepletedVeinCount() const noexcept
    {
        return DepletedVeins;
    }
    /// 其中伴生矿（副产）采出件数，是 GetTotalExtracted 的子集。
    std::int64_t GetTotalCompanionExtracted() const noexcept
    {
        return TotalCompanionExtracted;
    }
    /// 所有已生成区块的名义储量合计（矿脉不可抽干时只作富集度参考，不代表剩余量）。
    std::int64_t GetRemainingReserve() const;
    bool IsCacheFull() const noexcept
    {
        return CacheFull;
    }

    // ---- IMinerOreProvider ----
    /// 采矿机产出一件（不可抽干时不扣储量）。脚点内两遍扫描：先采与 OutputItemId 同种的主矿
    /// （含被其他矿脉重合覆盖的地块），主矿采尽后才采伴生矿（副产，需所在矿脉主矿仍有储量）。
    bool ConsumeMinerOre(const Sim::Machine& Miner) override;

    std::string FormatSummary() const;

private:
    /// 该地块所属矿脉下标；没有返回 -1。
    static int32_t FindVeinAt(const WorldGen::ChunkOres& Chunk, std::int32_t LocalX,
                              std::int32_t LocalY);
    bool TryGetOreWorld(std::int32_t WorldX, std::int32_t WorldY, WorldGen::OreType& OutType,
                        std::int32_t* OutReserve) const;

    const WorldGen::TerrainGenerator* Terrain = nullptr;
    std::uint32_t Seed = 0;
    mutable std::map<WorldGen::ChunkCoord, WorldGen::ChunkOres, WorldGen::ChunkCoordLess> Chunks;
    mutable std::int32_t GeneratedChunks = 0;
    mutable bool CacheFull = false;
    std::int64_t TotalExtracted = 0;
    std::int64_t TotalCompanionExtracted = 0;
    std::int32_t DepletedVeins = 0;
};

} // namespace World::Game
