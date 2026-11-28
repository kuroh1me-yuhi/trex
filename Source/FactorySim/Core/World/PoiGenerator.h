// world - S16 群系 POI（兴趣点）程序化摆放（引擎无关）。
//
// 设计：
//   - 只读 S2/S2.1 的地形数据（TerrainGenerator::SampleTile），**不改任何地形/矿脉/存档数据**；
//     POI 完全由 (Seed, 格点) 决定，不落盘、不进存档，世界重建/读档后按同一种子重建；
//   - 摆放：把世界切成 CellSizeTiles×CellSizeTiles（默认 256 m）的格点，每个格点最多放 1 个 POI。
//     格点内候选位置由整数哈希抖动（默认 ±56 m），按 4 个候选依次尝试，取第一个满足：
//       陆地且主导群系 ∈ {平原, 森林, 沙漠}（火山/海洋是环境边界，不放 POI）、
//       高度 >= MinHeightCm、坡度 <= MaxSlopeCmPerTile、离出生点 >= MinSpawnDistanceCm；
//   - 9 个手工模板：坠毁探测器 / 遗迹 / 阵营营地 各 3 个；模板由「零件（PoiPart）」拼装，
//     每个模板有 1 个可交互零件（蓝图 / 消耗品 / 终端文本三类占位奖励）；
//   - 确定性：同 (Seed, CellX, CellY) 永远得到同一结果，与查询顺序、区块生成顺序无关。
//
// 复用点：S2 的 Hash32/HashCombine/HashChunkCoord（ChunkCoord.h），S1 的 Data::FindItemId。
// 本文件不 include 任何 Unreal 头文件（game/12 分阶段执行计划.md §1 规则 7）。
#pragma once

#include "FactorySim/Core/Generated/DataTables.h"
#include "FactorySim/Core/World/ChunkCoord.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::WorldGen
{

/// POI 三大类（与「坠毁探测器 / 遗迹 / 阵营营地 各 3 处」一一对应）。
enum class PoiKind : std::uint8_t
{
    CrashedProbe = 0,
    Ruins = 1,
    FactionCamp = 2,
};

inline constexpr std::size_t PoiKindCount = 3;

constexpr std::size_t PoiKindIndex(PoiKind Value) noexcept
{
    return static_cast<std::size_t>(Value);
}

constexpr std::string_view PoiKindKey(PoiKind Value) noexcept
{
    switch (Value)
    {
    case PoiKind::CrashedProbe:
        return "probe";
    case PoiKind::Ruins:
        return "ruins";
    case PoiKind::FactionCamp:
        return "camp";
    }
    return "unknown";
}

constexpr std::string_view PoiKindDisplayName(PoiKind Value) noexcept
{
    switch (Value)
    {
    case PoiKind::CrashedProbe:
        return "坠毁探测器";
    case PoiKind::Ruins:
        return "遗迹";
    case PoiKind::FactionCamp:
        return "阵营营地";
    }
    return "未知";
}

/// 可交互物的奖励类别（S16 先做占位奖励）。
enum class PoiLootKind : std::uint8_t
{
    Blueprint = 0,   // 蓝图碎片（占位：给研究包）
    Consumable = 1,  // 消耗品（占位：给燃料/材料）
    TerminalText = 2, // 终端文本（只弹文本，不给物品）
};

constexpr std::string_view PoiLootKindKey(PoiLootKind Value) noexcept
{
    switch (Value)
    {
    case PoiLootKind::Blueprint:
        return "blueprint";
    case PoiLootKind::Consumable:
        return "consumable";
    case PoiLootKind::TerminalText:
        return "terminal";
    }
    return "unknown";
}

/// 模板拼装用的零件种类。UE 表现层把每个种类映射到一个 /Game 网格资产。
enum class PoiPartKind : std::uint8_t
{
    Hull = 0,     // 探测器主体（Kenney scanner-high）
    Panel,        // 面板/断墙（SM_Wall）
    Scrap,        // 残骸堆（SM_Node_ScrapHeap）
    Crystal,      // 晶簇（SM_Node_CrystalGeode / SM_Prop_CrystalFormation）
    Pillar,       // 遗迹石柱（SM_Prop_RuinedPillar）
    Cache,        // 遗迹储藏（SM_Node_AncientCache）
    Boulder,      // 巨石（SM_Prop_BoulderCluster）
    Crate,        // 补给箱（SM_Chest）
    Turret,       // 炮塔（SM_GunTurret）
    PowerPole,    // 电线杆（SM_PowerPole）
    Tank,         // 储罐（SM_StorageTank）
    Generator,    // 发电机（SM_Generator）
    Count
};

inline constexpr std::size_t PoiPartKindCount = static_cast<std::size_t>(PoiPartKind::Count);

constexpr std::string_view PoiPartKindKey(PoiPartKind Value) noexcept
{
    switch (Value)
    {
    case PoiPartKind::Hull:
        return "hull";
    case PoiPartKind::Panel:
        return "panel";
    case PoiPartKind::Scrap:
        return "scrap";
    case PoiPartKind::Crystal:
        return "crystal";
    case PoiPartKind::Pillar:
        return "pillar";
    case PoiPartKind::Cache:
        return "cache";
    case PoiPartKind::Boulder:
        return "boulder";
    case PoiPartKind::Crate:
        return "crate";
    case PoiPartKind::Turret:
        return "turret";
    case PoiPartKind::PowerPole:
        return "power";
    case PoiPartKind::Tank:
        return "tank";
    case PoiPartKind::Generator:
        return "generator";
    }
    return "unknown";
}

/// 模板里的一个零件（相对 POI 中心的局部坐标）。
struct PoiPart
{
    PoiPartKind Kind = PoiPartKind::Scrap;
    std::int16_t OffsetXCm = 0;
    std::int16_t OffsetYCm = 0;
    std::int16_t OffsetZCm = 0;
    std::uint16_t YawDeg = 0;
    std::int16_t PitchDeg = 0;
    std::int16_t RollDeg = 0;
    std::uint16_t ScalePercent = 100;
    bool bInteractable = false; // 每个模板恰好 1 个（掉奖励的那个零件）
};

/// 手工 POI 模板（9 个）。BiomeMask 的位序 = Biome 枚举。
struct PoiTemplate
{
    PoiKind Kind = PoiKind::CrashedProbe;
    std::string_view Key;
    std::string_view DisplayName;
    std::uint8_t BiomeMask = 0;
    PoiLootKind LootKind = PoiLootKind::Blueprint;
    std::uint16_t LootItemId = Data::InvalidId;
    std::string_view LootText;
    std::uint8_t LootCount = 0;
    std::array<PoiPart, 8> Parts{};
    std::uint8_t PartCount = 0;
};

constexpr std::uint8_t BiomeBit(Biome Value) noexcept
{
    return static_cast<std::uint8_t>(1u << BiomeIndex(Value));
}

constexpr std::uint8_t PoiBiomeMask(Biome A, Biome B) noexcept
{
    return static_cast<std::uint8_t>(BiomeBit(A) | BiomeBit(B));
}

/// 9 个手工模板。零件偏移单位 cm，POI 中心 = 模板原点；所有零件都在 4.5 m 内。
inline constexpr std::array<PoiTemplate, 9> PoiTemplates = {{
    // ---------------------------------------------------------------- 坠毁探测器 ×3
    {PoiKind::CrashedProbe,
     "probe_skew",
     "坠毁探测器·斜插型",
     PoiBiomeMask(Biome::Plains, Biome::Desert),
     PoiLootKind::Blueprint,
     Data::FindItemId("research_pack"),
     "数据核心：轨道扫描记录 87 条 —— 已还原「勘探蓝图」（占位）",
     1,
     {{
         {PoiPartKind::Hull, 0, 0, 95, 25, 35, 10, 180, true},
         {PoiPartKind::Panel, 150, -120, 20, 60, -25, 0, 120, false},
         {PoiPartKind::Scrap, -170, 110, 0, 210, 0, 0, 120, false},
         {PoiPartKind::Crystal, 230, 60, 0, 15, 0, 0, 90, false},
         {PoiPartKind::Boulder, -240, -160, 0, 0, 0, 0, 140, false},
     }},
     5},
    {PoiKind::CrashedProbe,
     "probe_broken",
     "坠毁探测器·断裂桁架",
     PoiBiomeMask(Biome::Forest, Biome::Plains),
     PoiLootKind::Blueprint,
     Data::FindItemId("research_pack"),
     "数据核心：导航日志中断在坠落前 12 秒 —— 已还原「结构蓝图」（占位）",
     1,
     {{
         {PoiPartKind::Hull, 0, 0, 60, 140, 18, 0, 160, true},
         {PoiPartKind::Panel, -200, 80, 40, 90, -60, 0, 150, false},
         {PoiPartKind::Panel, 200, -90, 30, 250, -40, 0, 140, false},
         {PoiPartKind::Scrap, 60, -210, 0, 30, 0, 0, 130, false},
         {PoiPartKind::Crystal, -260, -120, 0, 0, 0, 0, 80, false},
         {PoiPartKind::Boulder, 270, 180, 0, 0, 0, 0, 120, false},
     }},
     6},
    {PoiKind::CrashedProbe,
     "probe_buried",
     "坠毁探测器·半埋沙丘",
     PoiBiomeMask(Biome::Desert, Biome::Plains),
     PoiLootKind::Blueprint,
     Data::FindItemId("research_pack"),
     "数据核心：沙尘掩埋 300 年后仍有余电 —— 已还原「能源蓝图」（占位）",
     1,
     {{
         {PoiPartKind::Hull, 0, 0, -30, 320, -12, 0, 170, true},
         {PoiPartKind::Panel, 180, 150, 15, 30, -70, 0, 130, false},
         {PoiPartKind::Scrap, -190, 60, 0, 120, 0, 0, 110, false},
         {PoiPartKind::Scrap, 140, -180, 0, 300, 0, 0, 100, false},
         {PoiPartKind::Crystal, -60, 220, 0, 0, 0, 0, 110, false},
         {PoiPartKind::Boulder, 250, -40, 0, 0, 0, 0, 130, false},
     }},
     6},

    // ---------------------------------------------------------------- 遗迹 ×3
    {PoiKind::Ruins,
     "ruins_ring",
     "遗迹·环形柱阵",
     PoiBiomeMask(Biome::Plains, Biome::Forest),
     PoiLootKind::TerminalText,
     Data::InvalidId,
     "遗迹终端：环形柱阵是校准阵列，不是祭坛。第 7 根柱子的刻痕与星图对齐。",
     0,
     {{
         {PoiPartKind::Cache, 0, 0, 0, 40, 0, 0, 150, true},
         {PoiPartKind::Pillar, -300, -300, 0, 10, 0, 0, 160, false},
         {PoiPartKind::Pillar, 300, -300, 0, 80, 0, 0, 140, false},
         {PoiPartKind::Pillar, 300, 300, 0, 200, 0, 0, 170, false},
         {PoiPartKind::Pillar, -300, 300, 0, 280, 0, 0, 120, false},
         {PoiPartKind::Boulder, 0, -380, 0, 0, 0, 0, 110, false},
     }},
     6},
    {PoiKind::Ruins,
     "ruins_wall",
     "遗迹·断墙",
     PoiBiomeMask(Biome::Forest, Biome::Desert),
     PoiLootKind::TerminalText,
     Data::InvalidId,
     "遗迹终端：墙上的划痕是计数，最后一条停在 4096 —— 然后所有人都离开了。",
     0,
     {{
         {PoiPartKind::Cache, 0, 0, 0, 120, 0, 0, 140, true},
         {PoiPartKind::Panel, -350, 0, 60, 90, 0, 0, 200, false},
         {PoiPartKind::Panel, 0, -350, 40, 0, 0, 0, 180, false},
         {PoiPartKind::Panel, 350, 100, 20, 90, -15, 0, 160, false},
         {PoiPartKind::Pillar, -200, 200, 0, 40, 0, 0, 130, false},
         {PoiPartKind::Scrap, 250, -220, 0, 300, 0, 0, 110, false},
     }},
     6},
    {PoiKind::Ruins,
     "ruins_entrance",
     "遗迹·地下入口",
     PoiBiomeMask(Biome::Desert, Biome::Plains),
     PoiLootKind::TerminalText,
     Data::InvalidId,
     "遗迹终端：入口向下 40 米，信号在第 32 层中断。不要独自下去。",
     0,
     {{
         {PoiPartKind::Cache, 0, 0, 0, 200, 0, 0, 160, true},
         {PoiPartKind::Boulder, -320, 120, 0, 0, 0, 0, 180, false},
         {PoiPartKind::Boulder, 280, -160, 0, 0, 0, 0, 160, false},
         {PoiPartKind::Pillar, 150, 300, 0, 60, 0, 0, 150, false},
         {PoiPartKind::Pillar, -250, -280, 0, 220, 0, 0, 140, false},
         {PoiPartKind::Crystal, 0, 0, 120, 0, 0, 0, 90, false},
     }},
     6},

    // ---------------------------------------------------------------- 阵营营地 ×3
    {PoiKind::FactionCamp,
     "camp_supply",
     "阵营营地·补给点",
     PoiBiomeMask(Biome::Plains, Biome::Desert),
     PoiLootKind::Consumable,
     Data::FindItemId("solid_fuel"),
     "营地补给：固体燃料 ×2 —— 拾荒者走得太急，箱子没锁。",
     2,
     {{
         {PoiPartKind::Crate, 0, 0, 0, 30, 0, 0, 120, true},
         {PoiPartKind::Crate, 140, 90, 0, 200, 0, 0, 100, false},
         {PoiPartKind::Tank, 260, -60, 0, 90, 0, 0, 100, false},
         {PoiPartKind::PowerPole, -220, 120, 0, 0, 0, 0, 120, false},
         {PoiPartKind::Turret, -120, -200, 0, 45, 0, 0, 100, false},
     }},
     5},
    {PoiKind::FactionCamp,
     "camp_defense",
     "阵营营地·防御阵地",
     PoiBiomeMask(Biome::Desert, Biome::Forest),
     PoiLootKind::Consumable,
     Data::FindItemId("steel_ingot"),
     "营地补给：钢锭 ×2 —— 沙袋后面还有一箱没拆封的。",
     2,
     {{
         {PoiPartKind::Crate, 0, 0, 0, 100, 0, 0, 110, true},
         {PoiPartKind::Turret, -240, -160, 0, 30, 0, 0, 100, false},
         {PoiPartKind::Turret, 240, -160, 0, 330, 0, 0, 100, false},
         {PoiPartKind::Generator, -260, 200, 0, 0, 0, 0, 100, false},
         {PoiPartKind::Panel, 0, -300, 50, 0, 0, 0, 180, false},
         {PoiPartKind::PowerPole, 280, 220, 0, 0, 0, 0, 120, false},
     }},
     6},
    {PoiKind::FactionCamp,
     "camp_tower",
     "阵营营地·哨塔",
     PoiBiomeMask(Biome::Forest, Biome::Plains),
     PoiLootKind::Consumable,
     Data::FindItemId("rare_crystal"),
     "营地补给：稀有晶体 ×1 —— 哨塔的应急能源，没人回来取。",
     1,
     {{
         {PoiPartKind::Crate, 0, 0, 0, 260, 0, 0, 120, true},
         {PoiPartKind::PowerPole, -160, 0, 0, 0, 0, 0, 160, false},
         {PoiPartKind::Generator, 180, 120, 0, 0, 0, 0, 110, false},
         {PoiPartKind::Turret, 0, -260, 0, 0, 0, 0, 110, false},
         {PoiPartKind::Tank, -260, -180, 0, 0, 0, 0, 100, false},
         {PoiPartKind::Crate, 220, -140, 0, 60, 0, 0, 90, false},
     }},
     6},
}};

constexpr std::size_t PoiTemplateCount = PoiTemplates.size();

/// 模板下标合法性 + 取模板（越界回退 0，便于日志/测试不崩）。
constexpr const PoiTemplate& PoiTemplateAt(std::size_t Index) noexcept
{
    return PoiTemplates[Index < PoiTemplateCount ? Index : 0];
}

/// 某一大类下的 3 个模板下标（测试/日志用）。
constexpr std::array<std::size_t, 3> PoiTemplatesOfKind(PoiKind Kind) noexcept
{
    std::array<std::size_t, 3> Result{0, 0, 0};
    std::size_t Found = 0;
    for (std::size_t Index = 0; Index < PoiTemplateCount && Found < 3; ++Index)
    {
        if (PoiTemplates[Index].Kind == Kind)
        {
            Result[Found] = Index;
            ++Found;
        }
    }
    return Result;
}

/// 一个落地的 POI。
struct Poi
{
    PoiKind Kind = PoiKind::CrashedProbe;
    std::uint8_t TemplateId = 0; // PoiTemplates 下标
    ChunkCoord Chunk{};
    std::int32_t CenterTileX = 0;
    std::int32_t CenterTileY = 0;
    Biome Biome = Biome::Plains;
    std::int16_t HeightCm = 0;
    std::uint16_t YawDeg = 0;
    PoiLootKind LootKind = PoiLootKind::Blueprint;
    std::uint16_t LootItemId = Data::InvalidId;
    std::uint8_t LootCount = 0;

    friend constexpr bool operator==(const Poi&, const Poi&) = default;
};

/// 一个区块里的 POI（中心落在该区块）。
struct PoiChunk
{
    ChunkCoord Coord{};
    std::vector<Poi> Pois;
};

/// 摆放参数（默认值就是 S16 交付的世界；改参数不改地形，只换 POI 分布）。
struct PoiSettings
{
    std::uint32_t Seed = 0;

    /// 出生点（地块坐标，默认世界原点）。200 m 内不放 POI。
    std::int32_t SpawnTileX = 0;
    std::int32_t SpawnTileY = 0;
    std::int32_t MinSpawnDistanceCm = 20000; // 200 m

    /// 摆放格点：每格最多 1 个 POI，格点内抖动 ±JitterTiles。
    /// Z1：256→320。原来 256 m 格点几乎每格都放（~1495 个/100km²，地标淹没在噪音里）；
    /// 320 m 格点 + 下面的加权接受，密度落到 ~590/100km²，2 km 内仍有足够遭遇。
    std::int32_t CellSizeTiles = 320;
    std::int32_t JitterTiles = 56;
    // S26：v3 地形更陡、海岸更曲折，候选从 4 提到 6（同一格点内多试两个位置），
    // 保证 2 km 内 POI 密度与 150–300 m 出生点环（3 类）不退化。
    std::int32_t CandidatesPerCell = 10;

    /// 只放在「主要群系」的陆地上：平原/森林/沙漠；火山/海洋是环境边界。
    std::int32_t MinHeightCm = 150;          // 高于海平面 1.5 m（排除滩涂/海床）
    std::int32_t MaxSlopeCmPerTile = 140;    // 太陡的坡不放（零件会悬空/穿地）

    // ---- Z1：加权摆放（塞尔达式「地标稀疏但有理由」）----
    // 旧版是「满足硬条件就必放一个」，密度由格点决定、与地貌无关。现在每个候选
    // 先按群系给一个 Q16 接受概率，再乘坡度因子、加上邻水加成，最后用哈希掷点。
    // 全部由 (Seed,CellX,CellY,Candidate) 决定，仍然零硬编码坐标、零运行期随机。
    std::int32_t AcceptPlainsQ16 = 41288; // 0.63
    std::int32_t AcceptForestQ16 = 43254; // 0.66
    std::int32_t AcceptDesertQ16 = 32768; // 0.50
    /// 邻水加成：ShoreProbeRadiusCm 内有海/湖格，接受概率 +ShoreBonusQ16（海岸营地/湖畔遗迹）。
    std::int32_t ShoreBonusQ16 = 19661;   // 0.30
    std::int32_t ShoreProbeRadiusCm = 4800; // 48 m：零件尺度上的「临水」
    /// 坡度软惩罚：超过 SlopeOnsetCmPerTile 后线性衰减到 SlopeMinFactorQ16。
    std::int32_t SlopeOnsetCmPerTile = 40;
    std::int32_t SlopeMinFactorQ16 = 19661; // 0.30
};

class FACTORYSIM_API PoiGenerator
{
public:
    explicit PoiGenerator(std::uint32_t Seed) noexcept;
    PoiGenerator(std::uint32_t Seed, const PoiSettings& InSettings) noexcept;

    std::uint32_t GetSeed() const noexcept
    {
        return Settings.Seed;
    }

    const PoiSettings& GetSettings() const noexcept
    {
        return Settings;
    }

    /// 生成中心落在 Coord 内的 POI（同一格点无论从哪个区块查询结果一致）。
    void GenerateChunk(const TerrainGenerator& Terrain, ChunkCoord Coord, PoiChunk& Out) const;
    PoiChunk GenerateChunk(const TerrainGenerator& Terrain, ChunkCoord Coord) const;

    /// 生成一个格点矩形范围 [CellX0..CellX1] × [CellY0..CellY1] 内的所有 POI。
    /// 测试/扫描用；UI 按区块查询走 GenerateChunk。
    std::vector<Poi> GenerateCells(const TerrainGenerator& Terrain, std::int32_t CellX0,
                                   std::int32_t CellY0, std::int32_t CellX1,
                                   std::int32_t CellY1) const;

    /// 以地块为中心、半径 RadiusTiles（切比雪夫）内的所有 POI（含中心在半径内的格点）。
    std::vector<Poi> QueryRadius(const TerrainGenerator& Terrain, std::int32_t CenterTileX,
                                 std::int32_t CenterTileY, std::int32_t RadiusTiles) const;

private:
    /// 求一个格点的 POI；没有合法落点时返回 false。
    bool FindPoiInCell(const TerrainGenerator& Terrain, std::int32_t CellX, std::int32_t CellY,
                       Poi& Out) const;

    PoiSettings Settings;
};

} // namespace World::WorldGen
