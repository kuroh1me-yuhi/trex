// world - AUR1 存档格式契约（S4，引擎无关）。
//
// 设计目标：
//   - 二进制、Little-Endian、块式布局；每块独立 CRC32，坏一块就能定位并回退备份；
//   - 机器/传送带/科技/统计**直接使用 S3 的 WorldSnapshot / Machine / Belt 值类型**，
//     本文件不复制一份模拟状态；
//   - 物品/配方/机器/科技在文件里用「数据字典下标」，字典里放 S1 的稳定字符串 Key。
//     数据表顺序变化时，读档按 Key 重映射，不会让旧存档错位。
//   - 区块地形只存 S2 TileDiff（相对程序化地形的改动），并直接复用 S2 的 RLE 编解码。
//
// 文件总体布局（v4）：
//   Header (56 B, 自身 CRC)
//   Block* (每块 20 B 头 + 负载)
//   End 块（type = 0xFFFFFFFF，负载为空）
//
// 块内负载可选 PackBits 风格 RLE（见 RleCodec.h）；块头 CRC 计算的是**落盘字节**
// （压缩后的字节），读档先校验 CRC 再解压，损坏的块不会进入解析器。
//
// 版本策略：SaveVersion 只允许向上迁移（Migration.h）。v1 是 S4 之前的原型格式，
// v2 是 S4–S12（只有 Belt），v3 是 S13.3–S21（管道），当前写出的永远是 v4（新增
// Space 块）；v1/v2/v3 读入后在内存中升级为 v4：v2 → v3 把旧 Belt 块按 tier 映射成
// 等效管道节点，v3 → v4 只是把太空层留空（迁移占位，等 S23.2 接真实太空存档）。
//
// 本文件不 include 任何 Unreal 头文件（game/12 分阶段执行计划 第 1 节规则 7）。
#pragma once

#include "FactorySim/Core/Generated/DataTables.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/TerrainGenerator.h"
#include "FactorySim/Core/World/TileDiff.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace World::Save
{

// ---------------------------------------------------------------------------
// 格式常量
// ---------------------------------------------------------------------------

inline constexpr std::array<std::uint8_t, 4> SaveMagic{{'A', 'U', 'R', '1'}};

/// v1：S4 之前的原型（无数据字典、无 SimApiVersion/WorldGenVersion、玩家无电量/生命）。
inline constexpr std::uint16_t SaveVersionV1 = 1;
/// v2：S4–S12 格式（数据字典 + 版本头 + 玩家扩展；只有 Belt 块，没有 PipeNetwork）。
inline constexpr std::uint16_t SaveVersionV2 = 2;
/// v3：S13.3–S21 格式（新增 PipeNetwork 块；旧 Belt 块读档时迁移成等效管道）。
inline constexpr std::uint16_t SaveVersionV3 = 3;
/// v4：S23 格式（新增 Space 块：太空节点/链接/航班/库存/巨构进度）。
inline constexpr std::uint16_t SaveVersionV4 = 4;
/// v5：C1「地形可编辑」格式（新增 TerrainEdits 块：地形高度覆盖层）。
/// 旧档（v1..v4）没有该块，读入后编辑层为空（地表与改动**不需要重建**）。
inline constexpr std::uint16_t SaveVersionV5 = 5;
/// 当前写出的版本。
inline constexpr std::uint16_t CurrentSaveVersion = SaveVersionV5;
inline constexpr std::uint16_t MinSupportedSaveVersion = SaveVersionV1;

/// 游戏 Build 号。S5 接入 UE 后可由构建系统写真实值；它只用于 UI/日志，不参与迁移判定。
inline constexpr std::uint32_t CurrentSaveBuildNumber = 1;

/// 世界生成算法版本。S26 起直接引用 World::WorldGen::WorldGenVersion（C1 起为 9）。
/// 旧存档（v1 文件补 0、v2 文件写 1、S2.1 的 v2 档写 2、S26 的 v3 档写 3、
/// 七群系的 v4 档写 4、台地化低地的 v5 档写 5、河流侵蚀 v6、台地自然化 v7、
/// 去台地化 v8）表示「不同的地表数据」：区块差分与当前地形不对应。
/// 策略见 Migration::RebuildTerrainForWorldGen：
/// 读档时丢弃全部区块差分（地表按当前算法重建），机器/管道按坐标重投影，
/// 新地表为水体（海洋/湖泊）或越界的条目丢弃并提示；读档报告带 TerrainRebuilt 标记。
inline constexpr std::uint32_t CurrentWorldGenVersion = World::WorldGen::WorldGenVersion;
static_assert(
            CurrentWorldGenVersion == 15,
        "Z1 bumps WorldGenVersion to 15 (zelda-land-v15): the land/coast field, uplift field, "
    "climate scale and biome edges all change the generated terrain, so this release also "
    "raises CurrentTerrainDataVersion to 15. Update SaveFormat.md and the migration notes "
    "together with this constant");

/// **地表数据版本**：最后一次「改变生成数据本身」的 WorldGenVersion。
///
/// Z1（v15）换了大陆轮廓/抬升场/气候尺度/群系边界，地表数据与 v8..v14 不再对应，因此
/// `CurrentTerrainDataVersion` 提到 15：
///   - v14 及更早的存档读入时重建地表（`NeedsTerrainRebuild(v) == true`）；
///   - v15 档不重建。
/// 下次真的改生成算法时，同时提升 WorldGenVersion 与本常量。
inline constexpr std::uint32_t CurrentTerrainDataVersion = 15;

/// 读档前提示文案（菜单/控制台在载入旧档前可以用它提示玩家）。
inline constexpr std::string_view TerrainRebuildNotice =
    "旧存档地表将重建（世界生成 v15：塞尔达式地貌分布，地表数据版本 15）："
    "v15 之前的档区块内的地块改动会丢弃，机器/管道按坐标重投影，"
    "新地表为水体（海洋/湖泊）/越界者会被移除；v15 档保留地块改动与地形编辑。";

/// 该存档是否需要走「地表重建」迁移（判定用**地表数据版本**，不是文件头的
/// WorldGenVersion —— 见 CurrentTerrainDataVersion）。
constexpr bool NeedsTerrainRebuild(std::uint32_t FileWorldGenVersion) noexcept
{
    return FileWorldGenVersion < CurrentTerrainDataVersion;
}

/// 单个块的格式版本（块头里的 FormatVersion）。当前所有块都是 1。
inline constexpr std::uint16_t CurrentBlockFormatVersion = 1;

/// 块头标志：负载用 RleCodec 压缩。
inline constexpr std::uint16_t BlockFlagRle = 0x0001;

/// 存档规模硬上限：读档时先按上限拒绝，避免坏文件诱导超大分配。
inline constexpr std::uint64_t MaxSaveFileBytes = 512ull * 1024ull * 1024ull;
inline constexpr std::uint32_t MaxSaveBlocks = 4096;
inline constexpr std::uint32_t MaxBlockPayloadBytes = 128u * 1024u * 1024u;
inline constexpr std::uint32_t MaxMachineRecords = 100000u;
inline constexpr std::uint32_t MaxBeltRecords = 100000u;
inline constexpr std::uint32_t MaxPipeRecords = 100000u;
/// S23：太空层上限与 `World::Space` 的模拟上限一致（256 节点 / 512 链接 / 4×200 库存）。
inline constexpr std::uint32_t MaxSpaceNodeRecords = 256u;
inline constexpr std::uint32_t MaxSpaceLinkRecords = 512u;
inline constexpr std::uint8_t MaxSpaceStorageTypes = 4;
inline constexpr std::uint16_t MaxSpaceStoragePerType = 200;
inline constexpr std::uint32_t MaxChunkRecords = 262144u;
inline constexpr std::uint32_t MaxEntitySlots = 100000u;
inline constexpr std::int32_t MaxChunkCoordinate = 1000000;
inline constexpr std::uint8_t MaxPlayerSlots = 18;
inline constexpr std::uint8_t MaxPlayerHealth = 3;
inline constexpr std::uint8_t MaxPlayerPower = 100;
inline constexpr std::uint16_t MaxBufferCount = 2000;
inline constexpr std::size_t MaxMetadataStringBytes = 4096;
inline constexpr std::size_t MaxDataKeyBytes = 128;
inline constexpr std::uint16_t MaxDataKeys = 4096;

/// 块类型。未知类型读档时跳过（前向兼容），已知类型不允许重复。
/// v3 起 Blocks 顺序：Dictionary / Metadata / World / Machines / Belts / Pipes / Chunks / Player。
/// v4 在 Player 之后追加 Space（v3 文件没有该块，读档时迁移成空太空层）。
/// v5 在 Chunks 之后追加 TerrainEdits（C1 地形高度覆盖层；v1..v4 文件没有该块，
/// 读入后编辑层为空 —— 「无编辑」是旧档的正确语义，不需要重建地形）。
enum class BlockType : std::uint32_t
{
    DataDictionary = 1,
    Metadata = 2,
    World = 3,
    Machines = 4,
    Belts = 5,
    Chunks = 6,
    Player = 7,
    Pipes = 8,         // S13.3：管道节点 + 边
    Space = 9,         // S23：太空层（节点/链接/航班/库存/巨构进度）
    TerrainEdits = 10, // C1：地形高度覆盖层（按 chunk 分组的绝对高度格）
    End = 0xFFFFFFFFu,
};

constexpr bool IsKnownBlockType(std::uint32_t Type) noexcept
{
    return Type == static_cast<std::uint32_t>(BlockType::DataDictionary) ||
           Type == static_cast<std::uint32_t>(BlockType::Metadata) ||
           Type == static_cast<std::uint32_t>(BlockType::World) ||
           Type == static_cast<std::uint32_t>(BlockType::Machines) ||
           Type == static_cast<std::uint32_t>(BlockType::Belts) ||
           Type == static_cast<std::uint32_t>(BlockType::Chunks) ||
           Type == static_cast<std::uint32_t>(BlockType::Player) ||
           Type == static_cast<std::uint32_t>(BlockType::Pipes) ||
           Type == static_cast<std::uint32_t>(BlockType::Space) ||
           Type == static_cast<std::uint32_t>(BlockType::TerrainEdits);
}

// ---------------------------------------------------------------------------
// 数据字典：文件内的稳定 ID
// ---------------------------------------------------------------------------

/// 文件里的所有 DefId / RecipeId / ItemId / TechId 都是本字典的下标。
/// 字典内容为 S1 的字符串 Key（Data::*Def::Key），读档时按 Key 查回当前表 ID。
struct SaveDataDictionary
{
    std::vector<std::string> ItemKeys;
    std::vector<std::string> MachineKeys;
    std::vector<std::string> RecipeKeys;
    std::vector<std::string> TechKeys;

    /// 按当前编译进程序的数据表构造字典（顺序 = 当前表顺序）。
    static SaveDataDictionary BuildCurrent()
    {
        SaveDataDictionary Dictionary;
        Dictionary.ItemKeys.reserve(Data::Items.size());
        for (const Data::ItemDef& Def : Data::Items)
        {
            Dictionary.ItemKeys.emplace_back(Def.Key);
        }
        Dictionary.MachineKeys.reserve(Data::Machines.size());
        for (const Data::MachineDef& Def : Data::Machines)
        {
            Dictionary.MachineKeys.emplace_back(Def.Key);
        }
        Dictionary.RecipeKeys.reserve(Data::Recipes.size());
        for (const Data::RecipeDef& Def : Data::Recipes)
        {
            Dictionary.RecipeKeys.emplace_back(Def.Key);
        }
        Dictionary.TechKeys.reserve(Data::Techs.size());
        for (const Data::TechDef& Def : Data::Techs)
        {
            Dictionary.TechKeys.emplace_back(Def.Key);
        }
        return Dictionary;
    }
};

// ---------------------------------------------------------------------------
// 玩家、区块、元数据
// ---------------------------------------------------------------------------

/// 玩家状态由 S5 的游戏层拥有；S3 的 SimWorld 不含玩家，所以这里只定义
/// 存档所需的**容器**，不复制任何模拟器状态。坐标是全局地块 + 0..999 的千分位，
/// 由 S5 把 UE 的浮点位置量化后写入；读档后 S5 再还原成世界坐标。
struct PlayerSave
{
    std::int32_t TileX = 0;
    std::int32_t TileY = 0;
    std::uint16_t SubTileXMilli = 0; // 0..999
    std::uint16_t SubTileYMilli = 0; // 0..999
    std::uint16_t YawDegrees = 0;    // 0..359
    std::uint8_t Health = MaxPlayerHealth;
    std::uint8_t Power = MaxPlayerPower;
    std::uint32_t Flags = 0; // 游戏层自定义位（任务标记、已读终端等）
    std::uint8_t SlotCount = 0;
    std::array<Sim::ItemStack, MaxPlayerSlots> Slots{};
};

/// 一个区块的地形差分。直接持有 S2 的 TileDiff（不复制/不改写其结构），
/// 写盘时调用 TileDiff::EncodeRle()，读盘时调用 TileDiff::DecodeRle()。
struct ChunkSave
{
    WorldGen::ChunkCoord Coord{};
    WorldGen::TileDiff Terrain;
};

// ---------------------------------------------------------------------------
// C1：地形高度编辑覆盖层（TerrainEdits 块，v5）
// ---------------------------------------------------------------------------
//
// 与 `ChunkSave::Terrain`（TileDiff，只存「地表类型」1 字节）是**两层**，互不替代：
//   - TileDiff：地块的材质/地表类型差分（铺路、挖空…），RLE 编码，值域 1..255；
//   - TerrainEdits：地块的**绝对高度**（int16 cm），编辑覆盖层，直接决定碰撞/网格高度。
//
// 线上格式（小端，无块内版本头 —— 块头有 FormatVersion）：
//   u32  ChunkCount
//   ChunkCount × {
//       i32 X, i32 Y              区块坐标
//       u16 EditCount             1..MaxTerrainEditsPerChunk
//       EditCount × { u16 Tile, i16 HeightCm }   Tile 严格升序、< 4096
//   }
// 只写有编辑的 chunk；空存档 = 4 字节（ChunkCount = 0）。一格 4 字节，
// 实测见 game/阶段/C1 地形可编辑核心 完成报告.md §3。
struct ChunkTerrainEditsSave
{
    WorldGen::ChunkCoord Coord{};
    /// 按 Tile 严格升序；HeightCm 是绝对高度（cm，正负均可）。
    std::vector<WorldGen::TerrainEdit> Edits;
};

/// 整张地图的编辑覆盖层（存档里的 TerrainEdits 块）。
struct TerrainEditsSave
{
    /// 按 (Y, X) 严格升序，只含非空 chunk。
    std::vector<ChunkTerrainEditsSave> Chunks;

    bool IsEmpty() const noexcept
    {
        return Chunks.empty();
    }

    std::size_t ChunkCount() const noexcept
    {
        return Chunks.size();
    }

    std::size_t TileCount() const noexcept
    {
        std::size_t Count = 0;
        for (const ChunkTerrainEditsSave& Chunk : Chunks)
        {
            Count += Chunk.Edits.size();
        }
        return Count;
    }

    /// 从运行期编辑层导出（只含非空 chunk，坐标有序）。
    static TerrainEditsSave FromStore(const WorldGen::TerrainEditStore& Store)
    {
        TerrainEditsSave Out;
        for (const WorldGen::ChunkCoord Coord : Store.ListEditedChunks())
        {
            ChunkTerrainEditsSave Chunk;
            Chunk.Coord = Coord;
            Store.CopyChunkEditsTo(Coord, Chunk.Edits);
            Out.Chunks.push_back(std::move(Chunk));
        }
        return Out;
    }

    /// **流送模式下的存档合并**：以「上次读档的编辑层（Archive）」为底，把本次运行变脏的
    /// chunk 覆盖上去（这块被清空 → 从结果里删掉）。
    ///
    /// - 只遍历 `Store.GetDirtyChunks()`（不是全部已加载块，更不是整张地图）；
    /// - 没有脏块 → 原样返回 Archive（存档路径零遍历）；
    /// - **关闭流送时**走 `FromStore(Store)`（此时 store 就是全世界，Archive 无意义）；
    /// - 输出的 chunk 顺序与格顺序都是升序，可以直接交给 SaveWriter。
    static TerrainEditsSave MergeArchiveAndStore(const TerrainEditsSave& Archive,
                                                 const WorldGen::TerrainEditStore& Store)
    {
        if (!Store.IsStreamingEnabled())
        {
            return FromStore(Store);
        }
        const std::vector<WorldGen::ChunkCoord> Dirty = Store.GetDirtyChunks();
        if (Dirty.empty())
        {
            return Archive;
        }

        std::map<WorldGen::ChunkCoord, std::vector<WorldGen::TerrainEdit>, WorldGen::ChunkCoordLess>
            Merged;
        for (const ChunkTerrainEditsSave& Chunk : Archive.Chunks)
        {
            Merged[Chunk.Coord] = Chunk.Edits;
        }
        for (const WorldGen::ChunkCoord Coord : Dirty)
        {
            std::vector<WorldGen::TerrainEdit> Edits;
            if (Store.CopyChunkEditsTo(Coord, Edits))
            {
                Merged[Coord] = std::move(Edits);
            }
            else
            {
                Merged.erase(Coord);
            }
        }

        TerrainEditsSave Out;
        Out.Chunks.reserve(Merged.size());
        for (auto& [Coord, Edits] : Merged)
        {
            ChunkTerrainEditsSave Chunk;
            Chunk.Coord = Coord;
            Chunk.Edits = std::move(Edits);
            Out.Chunks.push_back(std::move(Chunk));
        }
        return Out;
    }

    /// 导入到运行期编辑层（先整体校验，再落库；失败不改 OutStore）。
    bool ApplyToStore(WorldGen::TerrainEditStore& OutStore, std::string* OutError = nullptr) const
    {
        auto SetError = [OutError](const char* Message)
        {
            if (OutError != nullptr)
            {
                *OutError = Message;
            }
            return false;
        };

        if (Chunks.size() > MaxChunkRecords)
        {
            return SetError("too many terrain edit chunk records");
        }
        WorldGen::ChunkCoord Previous{};
        bool bHasPrevious = false;
        for (const ChunkTerrainEditsSave& Chunk : Chunks)
        {
            if (Chunk.Coord.X < -MaxChunkCoordinate || Chunk.Coord.X > MaxChunkCoordinate ||
                Chunk.Coord.Y < -MaxChunkCoordinate || Chunk.Coord.Y > MaxChunkCoordinate)
            {
                return SetError("terrain edit chunk coordinate is out of range");
            }
            if (bHasPrevious && !WorldGen::ChunkCoordLess{}(Previous, Chunk.Coord))
            {
                return SetError("terrain edit chunks are not strictly sorted by coordinate");
            }
            Previous = Chunk.Coord;
            bHasPrevious = true;
            std::string EditError;
            if (!WorldGen::TerrainEditStore::ValidateChunkEdits(Chunk.Edits, &EditError))
            {
                return SetError(EditError.empty() ? "invalid terrain edit record"
                                                  : EditError.c_str());
            }
        }

        OutStore.ClearAll();
        for (const ChunkTerrainEditsSave& Chunk : Chunks)
        {
            if (!OutStore.SetChunkEdits(Chunk.Coord, Chunk.Edits, OutError))
            {
                return false;
            }
        }
        return true;
    }
};

/// 地形编辑块的规模上限（读档先按上限拒绝，避免坏文件诱导超大分配）。
/// 每 chunk 的格数上限用 `WorldGen::MaxTerrainEditsPerChunk`。
inline constexpr std::uint32_t MaxTerrainEditChunkRecords = MaxChunkRecords;

// ---------------------------------------------------------------------------
// S23：太空层（Space 块）
// ---------------------------------------------------------------------------
//
// 布局原则与机器/管道一致：
//   - 记录里只放「值」，不 include `FactoryGame/Core/Space` 的头（FactorySave 不能依赖
//     FactoryGame，否则模块循环）；Space 快照 ↔ SpaceSave 的转换在
//     `FactoryGame/Core/Space/SpaceSave.{h,cpp}` 里做；
//   - 物品一律走同一个数据字典（ItemKeys），读档按 Key 重映射；
//   - 航班进度（Progress/Cargo）必须存，否则读档丢货（game/14 第 7 节）。
struct SpaceNodeSave
{
    std::uint16_t Id = 0;       // = 数组下标（与模拟层一致）
    std::uint8_t Kind = 0;      // World::Space::NodeKind
    std::int32_t X = 0;
    std::int32_t Y = 0;
    std::uint16_t Orbit = 0;
    std::uint16_t SolarPanels = 0;
    std::int32_t PowerStored = 0;
    std::int32_t PowerCapacity = 0;
    std::uint8_t StorageCount = 0;
    std::array<Sim::ItemStack, MaxSpaceStorageTypes> Storage{};
    std::int32_t Progress = 0;
    std::int32_t ProgressTarget = 0;
    std::uint16_t FeedItem = Data::InvalidId; // 数据字典下标；0xFFFF = 无
    bool bCompleted = false;
};

struct SpaceLinkSave
{
    std::uint16_t Id = 0;   // = 数组下标
    std::uint16_t From = 0; // 节点 Id
    std::uint16_t To = 0;
    std::uint16_t Capacity = 0;
    std::uint16_t TravelTicks = 0;
    std::uint16_t Progress = 0;
    std::uint16_t CargoItem = Data::InvalidId;
    std::uint16_t CargoCount = 0;
    bool bInFlight = false;
};

struct SpaceStatsSave
{
    std::uint64_t CommandsApplied = 0;
    std::uint64_t CommandsRejected = 0;
    std::uint64_t NodesAdded = 0;
    std::uint64_t LinksAdded = 0;
    std::uint64_t Launches = 0;
    std::uint64_t DronesSent = 0;
    std::uint64_t ItemsDelivered = 0;
    std::uint64_t ItemsConsumedByMegastructure = 0;
    std::uint64_t SolarPowerGenerated = 0;
};

struct SpaceSave
{
    /// 模拟层契约版本（`World::Space::SpaceApiVersion`）；0 = 空/未初始化。
    std::uint32_t ApiVersion = 0;
    std::uint64_t Tick = 0;
    /// 写档时的模拟层校验和（调试/回归用，读档不强制校验）。
    std::uint64_t Checksum = 0;
    SpaceStatsSave Stats{};
    std::vector<SpaceNodeSave> Nodes;
    std::vector<SpaceLinkSave> Links;

    [[nodiscard]] bool IsEmpty() const noexcept
    {
        return Nodes.empty() && Links.empty() && Tick == 0;
    }
};

struct SaveMetadata
{
    std::string SaveName;
    std::string BuildName;
    std::uint64_t PlaytimeSeconds = 0;
    std::uint64_t CreatedUnixSeconds = 0;
};

/// 文件头/块里解析出来的只读信息。读档后由 SaveReader 填写。
struct SaveFileInfo
{
    std::uint16_t SourceSaveVersion = 0; // 落盘版本（1 或 2）
    std::uint16_t SaveVersion = 0;       // 迁移后的版本（当前 2）
    std::uint32_t SimApiVersion = 0;
    std::uint32_t DataSchemaVersion = 0;
    std::uint32_t WorldGenVersion = 0;
    std::uint32_t BuildNumber = 0;
    std::uint32_t Seed = 0;
    std::uint64_t Tick = 0;
    std::uint64_t PlaytimeSeconds = 0;
    std::uint32_t BlockCount = 0; // 含 End 块
    std::uint64_t FileBytes = 0;
    bool bMigrated = false;

    // ---- S26：地表重建（WorldGenVersion 低于当前算法时由读档器执行）----
    bool bTerrainRebuilt = false;
    std::uint32_t TerrainRebuildFromWorldGenVersion = 0;
    std::uint32_t ReprojectedMachines = 0;
    std::uint32_t ReprojectedPipes = 0;
    std::uint32_t ReprojectedBelts = 0;
    std::uint32_t DroppedMachines = 0;
    std::uint32_t DroppedPipes = 0;
    std::uint32_t DroppedBelts = 0;
    std::string TerrainRebuildMessage;
};

// ---------------------------------------------------------------------------
// 完整存档
// ---------------------------------------------------------------------------

/// 一次存档/读档的全部内容。
///   - World 直接来自 SimWorld::BuildSnapshot()；
///   - Chunks 直接来自 S2 的 Chunk::TerrainDiff（只写非空差分）；
///   - Player 是 S5 游戏层的状态容器。
struct SaveGame
{
    SaveFileInfo Info; // 读档输出；写档时忽略（由 SaveWriter 重新填写）
    SaveMetadata Meta;
    Sim::WorldSnapshot World;
    PlayerSave Player;
    std::vector<ChunkSave> Chunks;
    SpaceSave Space;          // v4：太空层；v3 及更早读档后为空
    TerrainEditsSave TerrainEdits; // v5：地形高度编辑覆盖层；v4 及更早读档后为空
};

struct SaveWriteOptions
{
    /// 写主文件前把旧的 3 份备份轮转（main → bak1 → bak2 → bak3）。
    bool bRotateBackups = true;
    /// 轮转前先用 SaveReader::VerifyFile 验证旧主文件；旧文件已损坏时保留备份不动。
    bool bVerifyExistingBeforeRotate = true;
    /// 块负载做 RLE 压缩（压缩后不变小就存原样）。
    bool bCompressBlocks = true;
    /// 备份数量（当前固定支持 1..3；默认 3）。
    std::uint32_t BackupCount = 3;
    /// 仅测试/迁移工具使用：用自定义顺序的数据字典写档，用来验证按 Key 重映射。
    const SaveDataDictionary* DictionaryOverride = nullptr;
    /// 仅测试/迁移工具使用：写成 v2 旧格式（无 Pipes 块、World 块无 PipeTransfers、
    /// 头部 SimApiVersion=1），用来回归「旧 Belt 块 → 等效管道」迁移。
    bool bWriteLegacyV2 = false;
    /// 仅测试/迁移工具使用：写成 v3 旧格式（有 Pipes 块、没有 Space 块），
    /// 用来回归 v3 → v4 的迁移占位（旧档读入后太空层为空）。
    bool bWriteLegacyV3 = false;
    /// 仅测试/迁移工具使用：写成 v4 旧格式（有 Space 块、**没有** TerrainEdits 块），
    /// 用来回归「v4 → v5：读档后地形编辑层为空且不重建地表」。
    bool bWriteLegacyV4 = false;
    /// 仅测试/迁移工具使用：覆盖头部的 WorldGenVersion（0 = 写当前版本）。
    /// 用来回归 S26「v2 世界数据 → v3 地表重建」的读档迁移。
    std::uint32_t WorldGenVersionOverride = 0;
};

struct SaveIoResult
{
    bool bOk = false;
    std::string Error;
    std::uint64_t FileBytes = 0;
    std::uint64_t UncompressedPayloadBytes = 0;
    std::uint64_t StoredPayloadBytes = 0;
    std::uint32_t Blocks = 0;
    std::uint32_t RleBlocks = 0;
    std::uint32_t MachineRecords = 0;
    std::uint32_t BeltRecords = 0;
    std::uint32_t PipeRecords = 0; // S13.3：存活管道节点数
    std::uint32_t SpaceNodeRecords = 0; // S23：太空节点数
    std::uint32_t SpaceLinkRecords = 0; // S23：太空链接数
    std::uint32_t ChunkRecords = 0;
    std::uint32_t TerrainEditChunkRecords = 0; // C1：有编辑的 chunk 数
    std::uint32_t TerrainEditTileRecords = 0;  // C1：编辑格总数
};

struct SaveLoadReport
{
    bool bOk = false;
    bool bUsedBackup = false;
    int BackupIndex = -1; // 0 = 主文件，1..3 = bak1..bak3
    bool bMigrated = false;
    std::uint16_t SourceSaveVersion = 0;
    std::uint16_t LoadedSaveVersion = 0;
    std::uint64_t FileBytes = 0;
    std::string SourcePath;
    std::string Error;
    std::vector<std::string> Attempts;
    SaveIoResult Io;

    // ---- S26：地表重建（WorldGenVersion 低于当前算法时）----
    bool bTerrainRebuilt = false;
    std::uint32_t TerrainRebuildFromWorldGenVersion = 0;
    std::uint32_t DroppedMachines = 0;
    std::uint32_t DroppedPipes = 0;
    std::uint32_t DroppedBelts = 0;
    std::string TerrainRebuildMessage;
};

} // namespace World::Save
