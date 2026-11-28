// world - 哈希矿脉生成（S2，引擎无关）。
//
// 设计：
//   - 每个区块用 HashChunkCoord(Seed) 派生的固定哈希序列决定矿脉数量/位置/半径/种类；
//   - 矿脉只落在陆地上，种类按「群系 × 矿种」权重表抽（沙漠偏石油、火山偏稀有矿……）；
//   - 每条矿脉有有限 Reserve（矿物品数），S3 采矿时递减；地形不落盘，矿脉由 Seed 重建；
//   - 矿种与 S1 items.json 的 oreType 对齐，OreItemId() 直接给出对应物品 Id。
// 本文件不 include 任何 Unreal 头文件。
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

/// 与 Data/items.json 的 oreType 一一对应（顺序固定，存档/测试依赖）。
/// 清单第 4 项（GTNH 矿种）：矿种名取自格雷科技：新视野（GTNH）的矿脉材料，
/// 数值顺序保持不变（0..5 仍对应原来的铁/铜/煤/石/油/稀有），所以矿脉分布与校验和不变。
enum class OreType : std::uint8_t
{
    Magnetite = 0,    // 磁铁矿（GTNH: Magnetite / Magnetite & Gold，炼铁主矿）
    Chalcopyrite = 1, // 黄铜矿（GTNH: Chalcopyrite & Copper，炼铜主矿）
    Coal = 2,         // 煤（GTNH: Coal / Lignite Coal）
    Stone = 3,        // 石料（基础岩石，非 GTNH 矿种）
    Oilsands = 4,     // 油砂（GTNH: Oilsands）
    Monazite = 5,     // 独居石（GTNH 稀土矿，产稀有晶体）
    Limonite = 6,     // 褐铁矿（GTNH: Brown Limonite & Iron，同族第二个铁矿）
    NaturalGas = 7,   // 天然气（GTNH 流体矿脉）
    Sulfur = 8,       // 硫磺（GTNH 硫磺矿脉）
    Bauxite = 9,      // 铝土矿（GTNH）
    Spodumene = 10,   // 锂辉石（GTNH: Rock Salt & Salt 伴生，锂源）
    Pitchblende = 11, // 沥青铀矿（GTNH 铀源）
};

inline constexpr std::size_t OreTypeCount = 12;

constexpr std::string_view OreTypeKey(OreType Type) noexcept
{
    switch (Type)
    {
    case OreType::Magnetite:
        return "magnetite";
    case OreType::Chalcopyrite:
        return "chalcopyrite";
    case OreType::Coal:
        return "coal";
    case OreType::Stone:
        return "stone";
    case OreType::Oilsands:
        return "oilsands";
    case OreType::Monazite:
        return "monazite";
    case OreType::Limonite:
        return "limonite";
    case OreType::NaturalGas:
        return "natural_gas";
    case OreType::Sulfur:
        return "sulfur";
    case OreType::Bauxite:
        return "bauxite";
    case OreType::Spodumene:
        return "spodumene";
    case OreType::Pitchblende:
        return "pitchblende";
    }
    return "unknown";
}

constexpr std::string_view OreTypeDisplayName(OreType Type) noexcept
{
    switch (Type)
    {
    case OreType::Magnetite:
        return "磁铁矿";
    case OreType::Chalcopyrite:
        return "黄铜矿";
    case OreType::Coal:
        return "煤矿";
    case OreType::Stone:
        return "石矿";
    case OreType::Oilsands:
        return "油砂";
    case OreType::Monazite:
        return "独居石";
    case OreType::Limonite:
        return "褐铁矿";
    case OreType::NaturalGas:
        return "天然气";
    case OreType::Sulfur:
        return "硫磺";
    case OreType::Bauxite:
        return "铝土矿";
    case OreType::Spodumene:
        return "锂辉石";
    case OreType::Pitchblende:
        return "沥青铀矿";
    }
    return "未知";
}

constexpr std::string_view OreItemKey(OreType Type) noexcept
{
    switch (Type)
    {
    case OreType::Magnetite:
        return "magnetite_ore";
    case OreType::Chalcopyrite:
        return "chalcopyrite_ore";
    case OreType::Coal:
        return "coal";
    case OreType::Stone:
        return "stone";
    case OreType::Oilsands:
        return "oilsands";
    case OreType::Monazite:
        return "monazite_ore";
    case OreType::Limonite:
        return "limonite_ore";
    case OreType::NaturalGas:
        return "natural_gas";
    case OreType::Sulfur:
        return "sulfur";
    case OreType::Bauxite:
        return "bauxite";
    case OreType::Spodumene:
        return "spodumene_ore";
    case OreType::Pitchblende:
        return "pitchblende_ore";
    }
    return "";
}

/// 矿种 ↔ S1 物品 Id。static_assert 保证每个 OreType 在 items.json 里都存在。
constexpr std::uint16_t OreItemId(OreType Type) noexcept
{
    return Data::FindItemId(OreItemKey(Type));
}

constexpr bool OreItemIdsAreAligned() noexcept
{
    for (std::size_t Index = 0; Index < OreTypeCount; ++Index)
    {
        if (OreItemId(static_cast<OreType>(Index)) == Data::InvalidId)
        {
            return false;
        }
    }
    return true;
}

static_assert(OreItemIdsAreAligned(), "every OreType must map to an item in the S1 data tables");

/// 群系 × 矿种相对权重（不要求总和为 100）。前 6 列为原有矿种，后 6 列为石油系/硫磺/铝土/锂/铀新增。
/// 海洋/湖泊全 0，矿脉不会生成在水体地块。
/// 行顺序必须匹配 Biome 枚举：Plains0/Forest1/Desert2/Volcano3/Ocean4/Alpine5/Lake6。
inline constexpr std::uint16_t OreWeightsByBiome[BiomeCount][OreTypeCount] = {
    /* 平原 0 */ {35, 25, 15, 20, 3, 2, 4, 3, 1, 3, 0, 1},
    /* 森林 1 */ {25, 20, 20, 20, 5, 10, 2, 1, 1, 4, 1, 0},
    /* 沙漠 2 */ {15, 25, 10, 20, 25, 5, 6, 6, 2, 1, 1, 2},
    /* 火山 3 */ {30, 10, 5, 25, 0, 30, 0, 0, 6, 2, 3, 2},
    /* 海洋 4 */ {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    /* 高山 5 */ {30, 10, 5, 25, 0, 30, 0, 0, 1, 0, 4, 2}, // 露岩山脊：矿脉分布类比火山（锂/铀为高山伟晶岩与铀矿化带）
    /* 湖泊 6 */ {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},     // 静水水体：不生成矿脉
};

constexpr std::uint16_t OreWeight(Biome BiomeValue, OreType Type) noexcept
{
    return OreWeightsByBiome[BiomeIndex(BiomeValue)][static_cast<std::size_t>(Type)];
}

/// 伴生矿规则（清单第 4 项）：地质上常见的共生组合，以及「按现实比例」的伴生量。
///   RatioPercent：一条矿脉里有百分之多少的地块同时带伴生矿（0..100，地块占比）；
///   YieldPercent：每个伴生地块的伴生储量 = 主矿单地块储量 × YieldPercent%（0..100，储量占比）。
/// 伴生矿是副产：单地块产量远低于主矿（YieldPercent 取 10..40，远小于 100），
/// 且只有在所在矿脉的主矿还有储量时才能采出（见 OreField::ConsumeMinerOre）。
/// 注意：两个百分比都是游戏调参值，不是地质实测数据；真实品位比（如斑岩铜矿里的金）
/// 往往低 3～4 个数量级，这里为了让玩家能采到，压到了游戏可玩的量级。
struct CompanionRule
{
    OreType Companion = OreType::Stone;
    std::uint8_t RatioPercent = 0;
    std::uint8_t YieldPercent = 0;
};

/// 现实共生关系（GTNH 矿脉表的 Secondary/Sporadic 槽位 + 矿床学常识）：
///   磁铁矿→褐铁矿    (条带状铁建造里磁铁矿与褐铁矿/赤铁矿互层，褐铁矿是磁铁矿的风化产物)
///   黄铜矿→硫磺      (块状硫化物矿床中黄铜矿与黄铁矿/自然硫共生；GTNH 里黄铁矿即硫源)
///   煤→石料          (夹矸、顶底板页岩/砂岩混入的废石)
///   石料→磁铁矿      (灰岩接触带矽卡岩型磁铁矿)
///   油砂→天然气      (同一油气藏，油砂层顶部的伴生气)
///   独居石→沥青铀矿  (独居石砂矿含钍、铀；稀土与铀共生于碳酸岩/伟晶岩)
///   褐铁矿→磁铁矿    (褐铁矿是磁铁矿的表生蚀变，两者在同一矿体中交替出现)
///   天然气→油砂      (凝析油/油环，气藏下部常带油砂层)
///   硫磺→黄铜矿      (火山成因块状硫化物：硫与铜硫化物同层)
///   铝土矿→磁铁矿    (红土型铝土矿中的残余铁氧化物)
///   锂辉石→独居石    (伟晶岩型锂矿伴生铌、钽、稀土，GTNH 里 Rock Salt & Salt 也带锂辉石)
///   沥青铀矿→独居石  (铀矿常与稀土、钍共生)
inline constexpr CompanionRule CompanionByOre[OreTypeCount] = {
    /* 磁 Magnetite 0    */ {OreType::Limonite, 20, 18},
    /* 黄 Chalcopyrite 1 */ {OreType::Sulfur, 15, 12},
    /* 煤 Coal 2         */ {OreType::Stone, 22, 40},
    /* 石 Stone 3        */ {OreType::Magnetite, 10, 20},
    /* 油 Oilsands 4     */ {OreType::NaturalGas, 12, 25},
    /* 独 Monazite 5     */ {OreType::Pitchblende, 16, 10},
    /* 褐 Limonite 6     */ {OreType::Magnetite, 18, 20},
    /* 天 NaturalGas 7   */ {OreType::Oilsands, 10, 15},
    /* 硫 Sulfur 8       */ {OreType::Chalcopyrite, 20, 15},
    /* 铝 Bauxite 9      */ {OreType::Magnetite, 25, 20},
    /* 锂 Spodumene 10   */ {OreType::Monazite, 15, 10},
    /* 铀 Pitchblende 11 */ {OreType::Monazite, 20, 10},
};

constexpr CompanionRule CompanionFor(OreType Type) noexcept
{
    return CompanionByOre[static_cast<std::size_t>(Type)];
}

/// 矿脉生成参数（刻意留出的调参点）。
struct OreSettings
{
    std::uint8_t MinVeinsPerChunk = 2;
    std::uint8_t MaxVeinsPerChunk = 6;
    std::uint8_t MinRadiusTiles = 1;
    std::uint8_t MaxRadiusTiles = 3;
    std::int32_t MinReservePerTile = 100;
    std::int32_t MaxReservePerTile = 300;

    // ---- 清单第 4 项：矿脉新特性（默认开；关掉可回到 S2.1 原始矿脉做校验）----
    bool bAllowVeinOverlap = true;   // 矿脉可以重合（同一地块记录多条矿的位掩码）
    bool bGenerateCompanion = true;  // 生成伴生矿（按 CompanionByOre 的现实比例）
    // 矿脉不可抽干（默认开）：采出不减少储量。关掉可回到有限储量，仅用于校验与测试。
    bool bInexhaustibleVeins = true;
};

struct OreVein
{
    OreType Type = OreType::Magnetite;
    Biome CenterBiome = Biome::Plains;
    std::uint32_t VeinId = 0;    // 由 Seed + 区块 + 序号派生，稳定，可作存档键
    std::uint16_t CenterTile = 0;
    std::uint8_t RadiusTiles = 1;
    std::uint16_t TileCount = 0; // == MainTileIndices.size()
    std::int32_t Reserve = 0;    // 主矿储量（矿物品数）；不可抽干时采出不减少，只作富集度（选址优先级）
    bool bInexhaustible = false; // 采出不减少储量（由 OreSettings::bInexhaustibleVeins 决定）

    // ---- 清单第 4 项：伴生矿（按现实比例共生，副产）----
    OreType CompanionType = OreType::Stone; // 伴生矿种（CompanionFor(Type)）
    std::uint16_t CompanionTiles = 0;       // 带伴生矿的地块数（== CompanionTileIndices.size()）
    std::int32_t CompanionReserve = 0;      // 伴生矿总储量（矿物品数），只有主矿未采空时可采
    bool bHasCompanion = false;             // 该矿脉是否生成了伴生矿

    // ---- 地块成员表：重合矿脉时，每条矿脉精确知道自己覆盖哪些地块（区块局部下标）----
    std::vector<std::uint16_t> MainTileIndices;      // 本矿脉占用的全部地块（陆地）
    std::vector<std::uint16_t> CompanionTileIndices; // 其中带伴生矿的地块（MainTileIndices 的子集）

    /// 该地块是否属于本矿脉的主矿范围（区块局部下标，LocalTileIndex 的结果）。
    bool CoversMainTile(std::uint16_t Tile) const noexcept
    {
        for (const std::uint16_t Index : MainTileIndices)
        {
            if (Index == Tile)
            {
                return true;
            }
        }
        return false;
    }

    /// 该地块是否带本矿脉的伴生矿。
    bool HasCompanionTile(std::uint16_t Tile) const noexcept
    {
        for (const std::uint16_t Index : CompanionTileIndices)
        {
            if (Index == Tile)
            {
                return true;
            }
        }
        return false;
    }

    friend bool operator==(const OreVein&, const OreVein&) = default;
};

// ---- R7：地表矿石露头（小矿石）的概率散布 ----
//
// 旧版（清单第 4 项）每条矿脉在半径圆内「均匀随机」放 2~4 个缩小节点，和脉心富集无关。
// R7 改成逐地块掷骰：只在本矿脉覆盖的地块上，
//   概率 = OutcropBaseChance × 离脉心衰减(1.00→0.22) × 值噪声成簇(0.45~1.55) × 矿种稀有度
// 稀有矿（独居石/锂辉石/沥青铀矿）露头更少（×OutcropRareChanceFactor）但更大更明显
//（×OutcropRareScaleFactor，紫色发光材质沿用 ResolveNodeMesh 的 NodeGlowOre）。
//
// 结果只由 (Seed, VeinId, 地块) 决定，和渲染顺序/窗口无关：
// 场景内容（FactorySceneContentView）与验收命令（world.orestat）调用的是同一个函数。

/// 常见矿：脉心地块上有露头的基准概率（实际还要乘衰减/噪声/稀有度）。
inline constexpr float OutcropBaseChance = 0.62f;
/// 稀有矿的概率系数（露头更少）。
inline constexpr float OutcropRareChanceFactor = 0.45f;
/// 稀有矿的尺寸倍率（露头更大 = 更明显）。
inline constexpr float OutcropRareScaleFactor = 1.55f;
/// 常规露头相对矿脉主节点的缩放区间。
inline constexpr float OutcropScaleMin = 0.30f;
inline constexpr float OutcropScaleMax = 0.52f;

/// 一颗露头：落在地块内的哪个位置、多大、朝哪。
struct FACTORYSIM_API OreOutcrop
{
    std::uint16_t LocalTile = 0;  // 区块局部地块下标（LocalTileIndex）
    float OffsetX = 0.0f;         // 地块内偏移，单位地块（±0.35，避免网格感）
    float OffsetY = 0.0f;
    float ScaleMul = 1.0f;        // 相对矿脉主节点缩放的倍率（已含稀有矿强调）
    std::uint32_t Style = 0;      // 朝向/尺寸抖动的稳定哈希
};

/// 一条矿脉的地表露头散布（确定性纯函数，无随机源、无状态）。Out 按地块顺序追加。
void FACTORYSIM_API ScatterVeinOutcrops(const OreVein& Vein, std::uint32_t Seed,
                                        std::vector<OreOutcrop>& Out) noexcept;

/// 矿种稀有度系数：常见矿 1.0，稀有矿 OutcropRareChanceFactor（= 露头更少）。
float FACTORYSIM_API OutcropRarityFactor(OreType Type) noexcept;

/// 矿种显眼程度：常见矿 1.0，稀有矿 OutcropRareScaleFactor（= 露头更大更明显）。
float FACTORYSIM_API OutcropEmphasisScale(OreType Type) noexcept;

struct FACTORYSIM_API ChunkOres
{
    static constexpr std::uint8_t NoOre = 0xFF;

    ChunkCoord Coord{};
    std::vector<OreVein> Veins;
    std::array<std::uint8_t, TilesPerChunk> TileOre{};     // 主矿（第一条占用该地块的矿脉），兼容旧消费方
    std::array<std::uint16_t, TilesPerChunk> TileOreMask{}; // 清单第 4 项：该地块全部矿种位掩码（bit=OreType，12 种需 16 位）

    ChunkOres() noexcept
    {
        TileOre.fill(NoOre);
        TileOreMask.fill(0);
    }

    /// 某个矿种在该地块的位（OreType 0..11 → bit 0..11）。
    static constexpr std::uint16_t OreBit(OreType Type) noexcept
    {
        return static_cast<std::uint16_t>(1u << static_cast<std::uint8_t>(Type));
    }

    bool HasOreAt(std::int32_t LocalX, std::int32_t LocalY) const noexcept;
    bool TryGetOreType(std::int32_t LocalX, std::int32_t LocalY, OreType& OutType) const noexcept;
    /// 清单第 4 项：该地块是否含指定矿种（含伴生/重合矿脉，不只是主矿）。
    bool HasOreType(std::int32_t LocalX, std::int32_t LocalY, OreType Type) const noexcept;
    /// 该地块全部矿种掩码（0 = 无矿）；供渲染小型矿簇/多矿叠加。
    std::uint16_t OreMaskAt(std::int32_t LocalX, std::int32_t LocalY) const noexcept;

    /// 全部矿脉的主矿剩余储量之和（伴生矿不计入，与 S7 的 GetRemainingReserve 口径一致）。
    std::int32_t TotalReserve() const noexcept;
    /// 全部矿脉的伴生矿储量之和（仅统计，不影响主矿耗尽判定）。
    std::int32_t TotalCompanionReserve() const noexcept;

    /// 从矿脉扣主矿储量；返回实际扣掉的数（0..Reserve），不会为负。
    std::int32_t ExtractFromVein(std::size_t VeinIndex, std::int32_t Amount) noexcept;
    /// 从矿脉扣伴生矿储量；返回实际扣掉的数（0..CompanionReserve）。
    /// 调用方负责「主矿未采空」的前置判断（副产语义），这里只做储量数学。
    std::int32_t ExtractCompanionFromVein(std::size_t VeinIndex, std::int32_t Amount) noexcept;

    friend bool operator==(const ChunkOres&, const ChunkOres&) = default;
};

class FACTORYSIM_API OreGenerator
{
public:
    explicit OreGenerator(std::uint32_t Seed) noexcept;
    OreGenerator(std::uint32_t Seed, const OreSettings& InSettings);

    std::uint32_t GetSeed() const noexcept
    {
        return Seed;
    }

    const OreSettings& GetSettings() const noexcept
    {
        return Settings;
    }

    /// 生成矿脉。Terrain 的 Coord 决定区块；世界生成顺序不影响结果。
    void GenerateChunk(const ChunkTerrain& Terrain, ChunkOres& Out) const;
    ChunkOres GenerateChunk(const ChunkTerrain& Terrain) const;

private:
    std::uint32_t Seed = 0;
    OreSettings Settings;
};

} // namespace World::WorldGen
