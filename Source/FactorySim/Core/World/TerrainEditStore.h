// world - 地形编辑覆盖层（C1「地形可编辑」，引擎无关）。
//
// 需求（甲方原话）：「让地形可以被修改，放置机器或建筑时地形变为水平，树、草、石头等被摧毁」。
// 本单元只负责**核心层**：高度覆盖的存储、查询与「压平一片矩形」。植被/道具的摧毁在 UE 层。
//
// 设计要点
// ========
// 1. **覆盖层，不是就地改生成结果**。每格存的是「绝对高度」（int16 cm），不是相对生成值的
//    增量。理由：
//      - 「压平」的语义就是「这一格从此是这个高度」，绝对值和生成算法版本无关；
//      - 换生成算法（WorldGenVersion 提升）时，编辑仍然有意义（只要高度在新地表里合法），
//        不会因为基线变了而得到「-80 cm 的坑变成 -140 cm」这种漂移；
//      - 读档/重进游戏后不需要重算任何东西，覆盖层原样叠回采样结果。
// 2. **按 chunk（64×64 地块）分桶**，桶内 `std::map<uint16 局部下标, int16 高度>`：
//      - 稀疏：1000 个编辑格只占 1000 × 4 B（+ 每桶几十字节），而不是每 chunk 一张满表；
//      - 有序：存档按 tile 升序写、网格重建可顺序遍历、逐格一致性测试好写；
//      - 查询 O(log 1024) = 10 次比较（chunk 桶 O(log N)，N = 有编辑的 chunk 数）。
//    实测（`world.c1_perf_sample_height`，20000 次/轮）：
//      - 命中覆盖值：Release 0.010 µs / Debug 0.154 µs（跳过整条生成路径）；
//      - 「有编辑但这一格没改」：比无编辑基线多 0.124 µs（Release 0.745 → 0.869 µs）。
// 3. **每 chunk 一个版本号**（单调递增的全局 epoch）。UE 侧用
//    `GetEditedChunkVersion(Coord)` 和缓存的旧值比较，就知道网格要不要重建；不需要每帧
//    扫全部格子。`ListChunksEditedSince(Epoch)` 给「拉模式」（只问「上次之后变了哪些」）。
// 4. **每 chunk 编辑格数上限** `MaxTerrainEditsPerChunk`（= TilesPerChunk/4 = 1024）：
//    超限的单格写入返回 false、累计计数（`GetRejectedCount()`），不抛异常——防爆存档。
//    上限之外还有一层天然上限：一个 chunk 只有 4096 格，4096 × 4 B = 16 KB/chunk。
// 5. **无全局状态**：编辑层是 store 对象自己的数据；拷贝 store 就是拷贝编辑（值语义）。
//
// 本文件不 include 任何 Unreal 头文件（game/12 分阶段执行计划 第 1 节规则 7）。
#pragma once

#include "FactorySim/Core/World/ChunkCoord.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::WorldGen
{

/// 一格编辑覆盖：区块内局部下标（0..4095，Y 优先）+ 绝对高度（cm）。
/// 存档、网格重建、逐格比对都用这个 POD，不再引入第二种表示。
struct TerrainEdit
{
    std::uint16_t Tile = 0;
    std::int16_t HeightCm = 0;

    friend constexpr bool operator==(const TerrainEdit&, const TerrainEdit&) = default;
};

/// 每 chunk 编辑格数上限：全块的 1/4（64×64 = 4096 格 → 1024 格）。
/// 超限写入返回 false 并计数；见 `TerrainEditStore::GetRejectedCount()`。
inline constexpr std::int32_t MaxTerrainEditsPerChunk = TilesPerChunk / 4;

/// `FlattenRect` 一次能覆盖的最大格数（16 个 chunk）。防止误传超大矩形卡住游戏线程；
/// 一次放建筑/机器远小于这个数（一个 10×10 机器 = 100 格）。
inline constexpr std::int32_t MaxFlattenTiles = TilesPerChunk * 16;

/// 流送窗口默认上限（chunk 数）。超过就按「最后访问 tick」卸载最旧的块（先写回）。
/// 1000 = 玩家周围约 ±15 chunk（±960 m）的方形窗口，足够 UE 的网格/碰撞流送。
inline constexpr std::int32_t DefaultMaxResidentChunks = 1024;

/// 同步读一块的预算（微秒）。超预算的后端应当返回 Deferred 走异步（见下文）。
inline constexpr std::int64_t ChunkLoadBudgetMicroseconds = 2000;

// ---------------------------------------------------------------------------
// 按 chunk 流式加载（C1b）
// ---------------------------------------------------------------------------
//
// 编辑层的存储本来就按 chunk 分桶；流式加载把**生命周期**也按 chunk 管理：
//   - 只有「已加载」的 chunk 的格子驻留内存、参与 TryGetEdit/SampleHeightCm；
//   - 未加载的 chunk，TryGetEdit 返回 false（= 无编辑），采样回落到程序化地形；
//   - 卸载时若有未写回的改动，先调后端 SaveChunk 写回再释放（不丢数据）；
//   - 后端（存档/缓存）由游戏层实现；核心层不碰文件系统。
//
// 典型接线（UE 流送层）：
//   1. 玩家跨 chunk / 流送窗口变化时，对窗口内每块调 EnsureChunkLoaded(Coord)
//      （驻留的块会刷新最后访问 tick，不会反复读盘）；
//   2. 对窗口外的块调 UnloadAround(PlayerChunk, RadiusChunks) —— 有改动的块先写回；
//   3. 每帧/每 N 帧用 GetDirtyChunks() 拿脏块（只含已加载的块），存档时按块写，
//      写完 MarkChunkClean(Coord)（或直接 FlushDirtyChunks()）。
//
// 未加载的 chunk 的内存：**不含**——`Chunks` 里没有它的桶，`ResidentEditCount()` 也不数它。
enum class EC1ChunkLoad : std::uint8_t
{
    Loaded = 0,   // 立即拿到（OutEdits 有效；空 = 这块没有编辑）
    Deferred = 1, // 超预算，已排异步；调用方稍后用 SetChunkEdits 填充
};

/// 编辑层的持久化后端。由游戏层实现（内存里索引一份 TerrainEditsSave，或者读 AUR1 文件）。
class FACTORYSIM_API ITerrainEditChunkStorage
{
public:
    virtual ~ITerrainEditChunkStorage() = default;

    /// 同步读一块。预算 `ChunkLoadBudgetMicroseconds`（2 ms）；超预算请返回 Deferred。
    /// OutEdits 必须按 Tile 严格升序（`TerrainEditStore::ValidateChunkEdits` 会校验）。
    virtual EC1ChunkLoad LoadChunk(ChunkCoord Coord,
                                   std::vector<TerrainEdit>& OutEdits) = 0;

    /// 收到 Deferred 后调用（在核心层把它记成「挂起」）；默认什么都不做。
    virtual void RequestAsyncLoad(ChunkCoord Coord)
    {
        (void)Coord;
    }

    /// 写回一块（卸载/存档时）。失败返回 false → 核心层**不会**释放这块的数据。
    virtual bool SaveChunk(ChunkCoord Coord, std::span<const TerrainEdit> Edits) = 0;
};

/// 流送统计（诊断/测试/报告用）。
struct FTerrainEditStreamingStats
{
    std::int64_t Loads = 0;          // 调后端 LoadChunk 的次数
    std::int64_t LoadMisses = 0;     // 后端没有这块（空块）
    std::int64_t DeferredLoads = 0;  // 后端要求异步
    std::int64_t InvalidLoads = 0;   // 后端返回的编辑不合法（已拒绝）
    std::int64_t Saves = 0;          // 调后端 SaveChunk 成功的次数
    std::int64_t SaveFailures = 0;   // 写回失败（块保持驻留，不丢数据）
    std::int64_t Unloads = 0;        // 真正释放掉的块数
    std::int64_t SlowLoads = 0;      // 超过 2 ms 预算的同步读
    std::int64_t PendingWriteRejects = 0; // 对「异步挂起中」的块写入被拒的次数
    std::int64_t LastLoadMicroseconds = 0;
    std::int64_t MaxLoadMicroseconds = 0;
};

/// 一个 chunk 的编辑集。
///
/// `Tiles` 的键是局部线性下标（`LocalTileIndex(X, Y)`），值是**绝对**高度 cm。
/// `Version` 是该 chunk 最后一次被修改时的全局 epoch：调用方缓存旧值，值变了就重建网格。
/// 注意：`ClearChunk` 之后 `Tiles` 为空但 `Version` 仍然保留——「这个 chunk 被清空」
/// 本身也是需要让 UE 知道的变化。
struct FChunkTerrainEdits
{
    using FTileMap = std::map<std::uint16_t, std::int16_t>;

    FTileMap Tiles;
    std::uint64_t Version = 0;
    /// 最后访问 tick（流送的 LRU 依据；由 EnsureChunkLoaded/TouchChunk 更新）。
    std::uint64_t LastAccessTick = 0;
    /// 相对后端存储有未写回的改动（只在启用流送时可能为 true）。
    bool bDirty = false;

    bool IsEmpty() const noexcept
    {
        return Tiles.empty();
    }

    std::size_t Count() const noexcept
    {
        return Tiles.size();
    }
};

/// 地形编辑覆盖层。所有写接口返回「是否真的发生了变化」，重复写入同值不算变化。
class FACTORYSIM_API TerrainEditStore
{
public:
    using FTileMap = FChunkTerrainEdits::FTileMap;

    // ---- 写 ----

    /// 把一格设为绝对高度 HeightCm。
    /// 返回是否真的发生变化；越界/超限返回 false（超限会累计到 GetRejectedCount）。
    bool SetTileHeight(std::int32_t WorldTileX, std::int32_t WorldTileY, std::int16_t HeightCm);

    /// 清除一格的覆盖（恢复程序化地形）。返回是否真的清掉了东西。
    bool ClearTileHeight(std::int32_t WorldTileX, std::int32_t WorldTileY);

    /// 清空一个 chunk 的全部覆盖。返回是否真的清掉了东西（空桶 → 只推进版本）。
    bool ClearChunk(ChunkCoord Coord);

    /// 清空全部编辑（换世界/读档前用）。**会丢弃未写回的脏数据**（不调用后端）；
    /// 想保住数据请先 `FlushDirtyChunks()` / `UnloadAll()`。版本号一并消失。
    void ClearAll() noexcept;

    /// 一步压平一片矩形（含端点，闭区间）：矩形内每一格都写成 TargetCm。
    ///
    /// - `X0..X1` / `Y0..Y1` 允许逆序（内部交换），负坐标合法（跨 chunk、跨负 chunk 都行）；
    /// - 已经是 TargetCm 的格子不会重复写（ChangedCount 只数真实变化），所以同一块地
    ///   反复「压平到同一高度」不会把 chunk 撑爆；
    /// - 超 `MaxFlattenTiles` 直接返回 false（不改任何格子）并计数；
    /// - 单个 chunk 超上限的格子计入 OutRejected，其余仍然写入（尽力而为），
    ///   返回值 = 「全部格都写成功」。
    bool FlattenRect(std::int32_t X0, std::int32_t Y0, std::int32_t X1, std::int32_t Y1,
                     std::int16_t TargetCm, std::int32_t* OutChanged = nullptr,
                     std::int32_t* OutRejected = nullptr);

    /// 读档导入：替换一个 chunk 的全部覆盖。
    /// Edits 必须按 Tile 严格升序、Tile < 4096、数量 <= MaxTerrainEditsPerChunk；
    /// 失败时不修改 store，并把英文原因写 OutError。
    bool SetChunkEdits(ChunkCoord Coord, std::span<const TerrainEdit> Edits,
                       std::string* OutError = nullptr);

    /// 只校验不写入（读档在落库前做整体校验，失败不会把 store 弄脏）。
    static bool ValidateChunkEdits(std::span<const TerrainEdit> Edits,
                                   std::string* OutError = nullptr);

    // ---- 读 ----

    /// 取一格覆盖。命中写 OutHeightCm 并返回 true；否则不动 OutHeightCm 返回 false。
    /// 这是 `TerrainGenerator::SampleHeightCm` 的热路径，必须尽量便宜。
    bool TryGetEdit(std::int32_t WorldTileX, std::int32_t WorldTileY,
                    std::int16_t& OutHeightCm) const noexcept;

    /// 取一格覆盖；没有覆盖返回 0。**要区分「没有覆盖」和「覆盖成 0 cm」请用 TryGetEdit。**
    std::int16_t SampleEditedHeight(std::int32_t WorldTileX, std::int32_t WorldTileY) const noexcept;

    bool IsTileEdited(std::int32_t WorldTileX, std::int32_t WorldTileY) const noexcept;

    /// 一个 chunk 的编辑集；没有编辑（或已清空）返回 nullptr。
    const FChunkTerrainEdits* GetChunkEdits(ChunkCoord Coord) const noexcept;

    /// 一个 chunk 的版本号（0 = 从来没有编辑过）。UE 用它判断要不要重建网格。
    std::uint64_t GetEditedChunkVersion(ChunkCoord Coord) const noexcept;

    /// 全局单调 epoch：每次真实变化 +1。可以当作「编辑层第几次改动」的总序号。
    std::uint64_t GetEditEpoch() const noexcept
    {
        return Epoch;
    }

    /// 有没有任何编辑格（O(1)）。
    bool IsEmpty() const noexcept
    {
        return LiveTiles == 0;
    }

    std::int32_t EditedTileCount() const noexcept
    {
        return LiveTiles;
    }

    /// 有非空编辑的 chunk 数（O(chunks)）。
    std::int32_t EditedChunkCount() const noexcept;

    /// 有非空编辑的 chunk 坐标，按 (Y, X) 升序——存档按这个顺序写，保证字节确定。
    std::vector<ChunkCoord> ListEditedChunks() const;

    /// 版本号 > SinceEpoch 的 chunk（含「被清空但版本更新」的 chunk）。拉模式脏块查询。
    std::vector<ChunkCoord> ListChunksEditedSince(std::uint64_t SinceEpoch) const;

    /// 把一个 chunk 的覆盖拷成 POD 列表（按 Tile 升序），给存档/网格重建用。
    bool CopyChunkEditsTo(ChunkCoord Coord, std::vector<TerrainEdit>& OutEdits) const;

    /// 超限被拒绝的写入次数（单格 + FlattenRect 的每格拒绝都计）。
    std::int64_t GetRejectedCount() const noexcept
    {
        return RejectedCount;
    }

    void ResetRejectedCount() noexcept
    {
        RejectedCount = 0;
    }

    // ---- 按 chunk 流式加载（C1b）----

    /// 接上/断开持久化后端。nullptr = 关闭流送（全部常驻，旧行为；所有 chunk 视为已加载）。
    void SetChunkStorage(ITerrainEditChunkStorage* InStorage) noexcept
    {
        Storage = InStorage;
    }

    ITerrainEditChunkStorage* GetChunkStorage() const noexcept
    {
        return Storage;
    }

    bool IsStreamingEnabled() const noexcept
    {
        return Storage != nullptr;
    }

    /// 这个 chunk 是否驻留。**关闭流送时恒为 true**（全部常驻）。
    bool IsChunkLoaded(ChunkCoord Coord) const noexcept
    {
        return Storage == nullptr || Chunks.find(Coord) != Chunks.end();
    }

    /// 从后端同步载入一块（驻留的块只刷新访问 tick，不重复读）。
    /// 返回 false = 后端要求异步（已 RequestAsyncLoad）或载入数据非法或写回失败；
    /// 此时这块仍然「未加载」，TryGetEdit 对它返回 false。
    bool EnsureChunkLoaded(ChunkCoord Coord);

    /// 卸载一块：先写回未保存的改动（失败则**不卸载**，返回 false），再释放内存。
    /// 返回是否真的卸载了（未驻留 / 关闭流送 / 写回失败都返回 false）。
    bool UnloadChunk(ChunkCoord Coord);

    /// 卸载 [Center ± RadiusChunks] 的切比雪夫窗口之外的全部驻留块，返回卸载数。
    std::int32_t UnloadAround(ChunkCoord Center, std::int32_t RadiusChunks);

    /// 卸载全部驻留块（先写回脏块）；返回卸载数。
    std::int32_t UnloadAll();

    /// 刷新访问 tick（流送层每帧对玩家附近的块调用；TryGetEdit 自己不写 tick）。
    void TouchChunk(ChunkCoord Coord) noexcept;

    /// 驻留窗口上限（0 = 不限制）。默认 DefaultMaxResidentChunks。
    void SetMaxResidentChunks(std::int32_t Max) noexcept
    {
        MaxResidentChunks = Max < 0 ? 0 : Max;
    }

    std::int32_t GetMaxResidentChunks() const noexcept
    {
        return MaxResidentChunks;
    }

    /// 超过窗口上限时按 LRU 卸载到上限以内；返回卸载数（会先写回脏块）。
    std::int32_t EnforceResidentLimit();

    /// 驻留 chunk 数（O(1)）。
    std::int32_t ResidentChunkCount() const noexcept
    {
        return static_cast<std::int32_t>(Chunks.size());
    }

    /// 驻留的编辑格数（= 常驻内存里的格数；未加载的块不数）。
    std::int32_t ResidentEditCount() const noexcept
    {
        return LiveTiles;
    }

    /// 驻留的 chunk 坐标，按 (Y, X) 升序（流送层扫描用）。
    std::vector<ChunkCoord> GetLoadedChunks() const;

    /// 脏 chunk（已加载且未写回），按 (Y, X) 升序。存档按这个列表逐块写即可。
    std::vector<ChunkCoord> GetDirtyChunks() const;

    bool IsChunkDirty(ChunkCoord Coord) const noexcept;

    /// 标记已写回（存档写成功后调用）。
    void MarkChunkClean(ChunkCoord Coord) noexcept;

    /// 把全部脏块写回后端（不卸载）。返回是否全部成功。
    bool FlushDirtyChunks();

    const FTerrainEditStreamingStats& GetStreamingStats() const noexcept
    {
        return Stats;
    }

    void ResetStreamingStats() noexcept
    {
        Stats = FTerrainEditStreamingStats{};
    }

private:
    /// 单格写入结果：未变化 / 已变化 / 超限被拒。`SetTileHeight` 只关心「是否变化」，
    /// `FlattenRect` 要把「本来就是这个高度」和「写不进去」分开计数。
    enum class ETileWrite : std::uint8_t
    {
        Unchanged = 0,
        Changed = 1,
        Rejected = 2,
    };

    /// 写入口（已算好 chunk/局部下标）。超限时累计 GetRejectedCount 并返回 Rejected。
    /// 启用流送时会把目标 chunk 自动载入（载入挂起则拒绝写入，见 PendingWriteRejects）。
    ETileWrite WriteTileLocal(ChunkCoord Coord, std::uint16_t Tile, std::int16_t HeightCm);

    void BumpVersion(FChunkTerrainEdits& Chunk) noexcept;

    /// 把后端返回的编辑灌进一个桶（不标脏）。
    void InsertLoadedChunk(ChunkCoord Coord, std::span<const TerrainEdit> Edits);

    /// 建一个空桶（= 已加载但没有编辑），用于「后端说这块没编辑」。
    void InsertEmptyChunk(ChunkCoord Coord);

    /// 释放一个驻留桶（调用方负责先写回）。
    void ReleaseChunk(ChunkCoord Coord) noexcept;

    std::map<ChunkCoord, FChunkTerrainEdits, ChunkCoordLess> Chunks;
    /// 持久化后端；nullptr = 关闭流送。
    ITerrainEditChunkStorage* Storage = nullptr;
    std::uint64_t Epoch = 0;
    std::uint64_t AccessTick = 0;
    std::int32_t LiveTiles = 0;
    std::int64_t RejectedCount = 0;
    std::int32_t MaxResidentChunks = DefaultMaxResidentChunks;
    FTerrainEditStreamingStats Stats;
};

} // namespace World::WorldGen
