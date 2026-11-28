// world - 程序化地形生成（v5 台地化低地 / 去波浪化，引擎无关）。
//
// 输入 Seed + 区块坐标，输出 64×64 高度图（厘米，0 = 海平面）与 7 群系权重。
//
// S2.1 起高度不是一张 fBm：每个群系对应一个「地形原型（archetype）」，每格按群系权重
// 混合原型高度，再叠加河流/湖泊/台地等全局特征。
//
// v5（WorldGenVersion = 5，S49「去波浪化」）在 v4 之上重做**低地基面**：
//   A. 大陆 fBm 只用来判海/陆（海岸线逐位不变），不再直接当海拔——v4 里它把
//      0..38 m 的连续正弦状起伏铺满整张地图，是「沙地/波浪」观感的主因；
//   B. 低地基面改成「大尺度域扭曲 + 台地（阶地）」：台地踏面内高度**严格常量**，
//      台阶之间 smoothstep 过渡（TerrainShaping::TerraceQ16）；台地化把低频能量
//      从「连续起伏」搬到「台阶 + 平坦踏面」，自相关不再在 100–400 m 留下周期次峰；
//   C. 低地上只叠三种低幅度分量：3–8 m 微起伏（±9 cm）、16–32 m 缓波（±1.5 m）、
//      60–120 m 缓波（±0.6 m）——坡度都远低于 5°，却能避免「塑料平」；
//   D. 山体新增 crag（高频 ridged，山脚被 blend² 抑制）：山地更嶙峋，
//      坡度 p99 相对 v4 明显上扬；
//   E. 河谷/湖泊/海岸/悬崖带/沙漠-火山台阶的既有代码路径全部保留（只是基面换了）。
// v4 的地形表现（下面 1–7 条仍然成立）：
//   1. domain warp：fBm 基础高度用两层低频噪声扭曲坐标（大尺度 96 m、细节 20 m），
//      山体走向不再是各向同性的「圆形包」；
//   2. ridged multifractal 山脉：5 层 ridged 噪声 + 逐层权重衰减（尖峰/山脊），
//      用 512 m 的「造山省」掩膜与平原/丘陵平滑混合；
//   3. 近似水力侵蚀：9 点中尺度 relief 窗口上做 3 次「坡度限制 + 谷底沉积」迭代，
//      残差加到山体高度（山坡沟壑、山脚冲积扇）；另有坡度门控的 3 m 细沟；
//   4. 河谷：河道沿「最低势能线」扭曲（用中尺度 relief 梯度把河道推进谷底），
//      河床/河岸有宽度渐变（平缓处更宽），床深 2–5 m；
//   5. 海岸线：连续 falloff（smoothstep，9 m 过渡）+ 海平面 ±2 m 滩地压平，没有硬边；
//   6. 悬崖带：坡度超过阈值的山体按 4 m 陡坎量化（配合 S24 网格平滑仍可读）；
//   7. 群系：温度（含海拔降温）/湿度/高度 → 7 群系权重 + 7 个气候带
//      （苔原/寒温带/温带/干旱/热带/高山/海洋，边界可辨）。
//
// 要求：
//   - 完全确定性：同 Seed 同坐标永远得到同一结果；不读时钟、不用 std::random_device；
//   - 无全局状态：所有中间量都在一次调用内，多个 Generator 可并存；
//   - 跨平台一致：噪声用整数/定点实现，坐标由世界地块坐标直接算出，区块间无接缝。
//
// 高度单位是厘米（std::int16_t，约 -327..327 m）；默认参数生成约 -34..+78 m。
// 群系权重是 0..255 的 7 元组，每格权重之和恒为 255；Dominant() 取最大项。
//
// 存档兼容：`WorldGenVersion = 5` 表示台地化低地的「去波浪化」地形。任何改变默认
// 地形参数的提交都必须提升该版本；S4 存档头写入同一常量（SaveFormat.h 有 static_assert）。
// 读入旧档（v1..v4）时由 FactorySave 的地表重建迁移处理（提示「地表将重建」，
// 机器/管道按坐标重投影、新地表为水体/越界的条目丢弃并提示）。
#pragma once

#include "FactorySim/Core/World/ChunkCoord.h"
#include "FactorySim/Core/World/TerrainEditStore.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::WorldGen
{

namespace Erosion
{
struct FErosionTile;
}

/// 世界生成算法版本。1 = S2 单一 fBm；2 = S2.1 原型分层；3 = S26 域扭曲/山脊/侵蚀；
/// 4 = 七群系（上调森林覆盖率；新增高山 Alpine / 湖泊 Lake 两个群系）；
/// 5 = S49 去波浪化（低地台地化基面 + 微起伏 + 山岩 crag，见文件头）；
/// 6 = S49b 河流侵蚀（构造抬升 + 隐式 stream power + 山坡扩散 + 液滴细节，见文件头）；
/// 7 = S49c 台地自然化（分级立面 + 层理步长调制 + 硬岩平顶 + 立面风化细节，见文件头）。
/// 8 = S49d 去台地化自然坡（当前默认世界 ErodedV6）；
/// 9 = C1 地形可编辑（**生成数据与 v8 逐位一致**，只新增「编辑覆盖层」：运行时把一格/一片
///     矩形压平到指定高度，覆盖层进存档。见 TerrainEditStore.h 与 SaveFormat.h 的
///     TerrainEdits 块）。
/// 15 = Z1「塞尔达式地貌分布」：低频+域扭曲大陆轮廓（含半岛/海湾/离岸群岛）、
///      ridged 条状山脊 + 雪线、放大到 ~900 m 的气候格与噪声扰动的群系边界、
///      湖泊带、加权 POI 摆放。生成数据整体改变（v14 存档需要重建地表）。
/// 注意：`WorldGenVersion` 是**文件头里的地表数据版本**。v9 不改生成算法，所以
/// `SaveFormat::NeedsTerrainRebuild` 用 `CurrentTerrainDataVersion`（Z1 = 15）判定：低于它的档
/// 读入时重建地表。
/// 存档头的 WorldGenVersion 必须与本值一致（Source/FactorySave/Core/SaveFormat.h）。
inline constexpr std::uint32_t WorldGenVersion = 15;   // Z1: zelda-style land distribution
inline constexpr std::string_view WorldGenVersionName = "zelda-land-v15";

/// 地形生成器「代码 + 默认参数」版本。只影响派生缓存（Saved/TerrainCache）的有效性，
/// 不参与任何高度计算，也不触发存档地表重建（那是 WorldGenVersion 的职责）。
/// 改 TerrainGenerator.h/.cpp、TerrainErosion.h 里任何会改变输出高度的东西，或改
/// TerrainSettings 的任何默认值，都必须 +1。
inline constexpr std::uint32_t TerrainGeneratorCodeVersion = 3;

/// 生成算法选择（S49d v8：默认 = ErodedV6 机制）。ErodedV6 是默认世界；ModernV3（v5 台地化低地）保留用于 A/B 对照与
/// 迁移回归（逐位复现 v5 世界数据）；LegacyV2 只用于 A/B 控制实验与迁移回归
/// （逐位复现 v2 世界数据），不在运行时使用。
enum class TerrainAlgorithm : std::uint8_t
{
    LegacyV2 = 2,
    ModernV3 = 3,
    ErodedV6 = 6,
};

/// 群系顺序固定，存档/测试都依赖这个顺序。v4 追加 Alpine/Lake，原 5 项索引保持不变。
enum class Biome : std::uint8_t
{
    Plains = 0,
    Forest = 1,
    Desert = 2,
    Volcano = 3,
    Ocean = 4,
    Alpine = 5, // 高山：高海拔露岩（独立于火山，山峰不再只靠火山群系承载）
    Lake = 6,   // 湖泊：陆地上由湖泊洼地形成的静水
};

inline constexpr std::size_t BiomeCount = 7;

/// 气候带。与群系正交：群系权重是渲染/存档契约（7 元组），气候带是
/// 温度/湿度/高度的连续分类结果，用来让「苔原—寒温带—温带—干旱/热带—高山—海洋」
/// 的边界在数据上可辨。苔原落在平原群的冷端（低平、冻融阶地），是气候带而非群系。
/// v4 的 Alpine 群系与 Alpine 气候带同源（造山省掩膜 + 海拔），但不是同一套枚举。
enum class ClimateZone : std::uint8_t
{
    Tundra = 0,    // 苔原：冷、低平、冻融阶地
    Boreal = 1,    // 寒温带：冷湿针叶林
    Temperate = 2, // 温带：草原/阔叶林
    Arid = 3,      // 干旱：热、干
    Tropical = 4,  // 热带：热、湿
    Alpine = 5,    // 高山：海拔高、坡度大
    Ocean = 6,     // 海洋
};

inline constexpr std::size_t ClimateZoneCount = 7;

constexpr std::size_t ClimateZoneIndex(ClimateZone Value) noexcept
{
    return static_cast<std::size_t>(Value);
}

constexpr bool IsLandClimate(ClimateZone Value) noexcept
{
    return Value != ClimateZone::Ocean;
}

constexpr std::string_view ClimateZoneKey(ClimateZone Value) noexcept
{
    switch (Value)
    {
    case ClimateZone::Tundra:
        return "tundra";
    case ClimateZone::Boreal:
        return "boreal";
    case ClimateZone::Temperate:
        return "temperate";
    case ClimateZone::Arid:
        return "arid";
    case ClimateZone::Tropical:
        return "tropical";
    case ClimateZone::Alpine:
        return "alpine";
    case ClimateZone::Ocean:
        return "ocean";
    }
    return "unknown";
}

constexpr std::string_view ClimateZoneDisplayName(ClimateZone Value) noexcept
{
    switch (Value)
    {
    case ClimateZone::Tundra:
        return "苔原";
    case ClimateZone::Boreal:
        return "寒温带";
    case ClimateZone::Temperate:
        return "温带";
    case ClimateZone::Arid:
        return "干旱";
    case ClimateZone::Tropical:
        return "热带";
    case ClimateZone::Alpine:
        return "高山";
    case ClimateZone::Ocean:
        return "海洋";
    }
    return "未知";
}

constexpr std::size_t BiomeIndex(Biome Value) noexcept
{
    return static_cast<std::size_t>(Value);
}

constexpr std::string_view BiomeKey(Biome Value) noexcept
{
    switch (Value)
    {
    case Biome::Plains:
        return "plains";
    case Biome::Forest:
        return "forest";
    case Biome::Desert:
        return "desert";
    case Biome::Volcano:
        return "volcano";
    case Biome::Ocean:
        return "ocean";
    case Biome::Alpine:
        return "alpine";
    case Biome::Lake:
        return "lake";
    }
    return "unknown";
}

constexpr std::string_view BiomeDisplayName(Biome Value) noexcept
{
    switch (Value)
    {
    case Biome::Plains:
        return "平原";
    case Biome::Forest:
        return "森林";
    case Biome::Desert:
        return "沙漠";
    case Biome::Volcano:
        return "火山";
    case Biome::Ocean:
        return "海洋";
    case Biome::Alpine:
        return "高山";
    case Biome::Lake:
        return "湖泊";
    }
    return "未知";
}

/// 水体群系（海洋与湖泊）都不能生成矿脉/建筑。
constexpr bool IsLandBiome(Biome Value) noexcept
{
    return Value != Biome::Ocean && Value != Biome::Lake;
}

/// 地形原型：每个群系对应一种「地貌风格」，高度按权重混合。
/// 顺序与 Biome 一致（直接做下标转换），因此 ArchetypeId 与群系覆盖可对照。
enum class TerrainArchetype : std::uint8_t
{
    Plains = 0,  // 低缓丘陵 + 浅湖泊
    Forest = 1,  // 起伏丘陵 + 小脊线
    Desert = 2,  // ridged 沙丘 + 量化台地
    Volcano = 3, // 高陡山脊 + 火山锥/火山口盆地（最高约 78 m）
    Ocean = 4,   // 海盆 + 大陆架过渡
    Alpine = 5,  // 高山：高海拔露岩山脊
    Lake = 6,    // 湖泊：内陆静水盆地
};

inline constexpr std::size_t ArchetypeCount = BiomeCount;

constexpr std::size_t ArchetypeIndex(TerrainArchetype Value) noexcept
{
    return static_cast<std::size_t>(Value);
}

constexpr std::string_view ArchetypeKey(TerrainArchetype Value) noexcept
{
    return BiomeKey(static_cast<Biome>(Value));
}

constexpr std::string_view ArchetypeDisplayName(TerrainArchetype Value) noexcept
{
    return BiomeDisplayName(static_cast<Biome>(Value));
}

/// 5 群系权重，每格之和恒为 255。顺序与 Biome 枚举一致。
struct BiomeWeights
{
    std::array<std::uint8_t, BiomeCount> Value{};

    constexpr std::uint8_t operator[](Biome Index) const noexcept
    {
        return Value[BiomeIndex(Index)];
    }

    constexpr std::uint8_t& operator[](Biome Index) noexcept
    {
        return Value[BiomeIndex(Index)];
    }

    constexpr std::uint16_t Sum() const noexcept
    {
        std::uint16_t Total = 0;
        for (std::size_t Index = 0; Index < BiomeCount; ++Index)
        {
            Total = static_cast<std::uint16_t>(Total + Value[Index]);
        }
        return Total;
    }

    /// 最大权重的群系；并列时按枚举顺序取第一个。
    constexpr Biome Dominant() const noexcept
    {
        std::size_t Best = 0;
        for (std::size_t Index = 1; Index < BiomeCount; ++Index)
        {
            if (Value[Index] > Value[Best])
            {
                Best = Index;
            }
        }
        return static_cast<Biome>(Best);
    }

    friend constexpr bool operator==(const BiomeWeights&, const BiomeWeights&) = default;
};

/// 温度/湿度/干旱度/气候带（S26）。Q16 = 0..65536。
struct FClimate
{
    std::int32_t TemperatureQ16 = 0;
    std::int32_t MoistureQ16 = 0;
    std::int32_t AridityQ16 = 0;
    ClimateZone Zone = ClimateZone::Temperate;

    friend constexpr bool operator==(const FClimate&, const FClimate&) = default;
};

/// 地形参数。默认值就是 S26 交付的世界；改任何默认值都会改变同一 Seed 的世界，
/// 因此必须同时提升 WorldGenVersion（S4 存档头会记录）。
/// 新增字段若默认值逐位等于 S26 的硬编码常量（见下方群系造型参数），世界不变，
/// 无需提升版本。
struct TerrainSettings
{
    std::uint32_t Seed = 0;

    /// 默认仍是 ModernV3（v5 台地化低地）：UE 侧的 v6 异步预取集成尚未验收，
    /// 先保证默认世界不卡顿。ErodedV6（河流侵蚀）已完整实现，按设置/A-B 开启。
    TerrainAlgorithm Algorithm = TerrainAlgorithm::ErodedV6;

    std::int32_t SeaLevelCm = 1000;   // turn 35: sea near the plains base so lakes/seas are visible
    std::int32_t BaseHeightCm = 1200;
    std::int32_t ContinentAmplitudeCm = 2000;   // turn 45: flatter plains
    std::int32_t DetailAmplitudeCm = 380;       // turn 45: less bumpiness

    std::int32_t ContinentCellCm = 25600; // 大陆噪声格 256 m
    std::int32_t DetailCellCm = 3200;     // 细节噪声格 32 m
    std::int32_t ClimateCellCm = 22400;   // 温度/湿度 224 m
    std::int32_t VolcanoCellCm = 64000;   // 火山省 640 m，单层噪声保证是稀有高值区
    std::int32_t OceanFadeCm = 300;       // LegacyV2 的海岸过渡带（v3 用 CoastFadeCm）

    // 气候对比度：把 fBm 的中心值向两端拉开。1.0 = 原样，默认 2.8 让冷热/干湿更分明。
    std::int32_t ClimateContrastQ16 = 183501; // 2.8

    std::uint8_t ContinentOctaves = 3;
    std::uint8_t DetailOctaves = 3;
    std::uint8_t ClimateOctaves = 2;

    // ---- S2.1 地形原型参数（LegacyV2 用；v3 仍复用其中的峰顶/台阶/湖泊）----
    std::int32_t HillCellCm = 4800;        // 丘陵 48 m
    std::int32_t RidgeCellCm = 3200;       // 山脊/沙丘 32 m（LegacyV2）
    std::int32_t DuneCellCm = 2600;        // 沙丘 26 m（ridged，方向拉长）
    std::int32_t SlowCellCm = 51200;       // 区域缓变 512 m（v3 兼作造山省掩膜）
    std::int32_t PlateauCellCm = 19200;    // 台地掩膜 192 m
    std::int32_t RiverCellCm = 18000;      // 河流脊线网络 180 m
    std::int32_t RiverDepthCm = 360;       // LegacyV2 河谷最大深度 3.6 m
    std::int32_t RiverHalfWidthQ16 = 4200; // LegacyV2 河谷半宽阈值（Q16，约 3–4 格）
    std::int32_t LakeCellCm = 9600;        // 湖泊洼地 96 m
    std::int32_t LakeDepthCm = 280;        // 浅湖最大深度 2.8 m
    std::int32_t DesertTerraceStepCm = 500;  // 沙漠台地台阶 5 m（4–6 m 区间）
    std::int32_t VolcanoTerraceStepCm = 600; // 火山台地台阶 6 m（4–6 m 区间）
    std::int32_t VolcanoPeakCm = 40000;         // turn 46: 400 m peaks

    // ---- S26 v3 参数（改任意一项都会改变世界，必须提升 WorldGenVersion）----
    // 1) domain warp：大尺度扭曲山体走向，小尺度打碎「圆形包」。
    std::int32_t WarpCellCm = 36000;      // 扭曲噪声 360 m
    std::int32_t WarpAmplitudeCm = 9600;  // 扭曲幅度 96 m
    std::int32_t WarpDetailQ16 = 13107;   // 细节（丘陵/山脊）用 0.2 倍扭曲 ≈ 19 m
    std::uint8_t WarpOctaves = 1;

    // 2) ridged multifractal 山脉：尖峰/山脊，与平原/丘陵平滑混合。
    std::int32_t MountainCellCm = 2600;      // v5：山脊基频 26 m（脊线更密、更陡）
    std::uint8_t MountainOctaves = 4;        // 4 层 → 30/15/7.5/3.75 m
    std::int32_t MountainAmplitudeCm = 27000;   // turn 46: taller high mountains
    std::int32_t MountainOnsetQ16 = 43254;   // v5：造山省阈值 0.66（山体更集中，低地才有大面积平地）
    std::int32_t MountainRampQ16 = 3277;     // v5：0.66 → 0.71 过渡（山坡窄而陡）
    std::int32_t MountainSharpQ16 = 57672;   // v5：每层 ridge 平方锐化 0.88（更尖）
    /// 山脉混合下限。v4 = 9830（0.15，让山脚到处都有 30/15/7.5/3.75 m 的山地噪声）。
    /// v5 降到 1966（0.03）：那 15% 的「山地噪声底」在整张地图上都有 200 cm/格量级的
    /// 起伏，会把刚做平的台地踏面重新揉皱 —— 这是「低地仍然像波浪」的真凶。
    std::int32_t MountainFloorQ16 = 0;

    // 3) 近似水力侵蚀：3 次「坡度限制 + 谷底沉积」迭代。
    std::int32_t ErosionCellCm = 500;       // 中尺度 relief 5 m（曲率足够大，坡度限制才会起作用）
    std::uint8_t ErosionIterations = 3;     // 迭代次数（2..3）
    std::int32_t ErosionSlopeLimitCm = 45;  // 单次迭代允许的坡度（cm/格；超过即侵蚀）
    std::int32_t ErosionDepositCm = 30;     // 谷底沉积上限（cm）
    std::int32_t ErosionStrengthQ16 = 39322; // 侵蚀残差强度 0.6
    std::int32_t GullyCellCm = 320;         // 细沟 3.2 m
    std::int32_t GullyDepthCm = 220;        // 细沟深度上限 2.2 m
    std::int32_t GullySlopeOnsetQ16 = 13107; // 归一化坡度 0.20 起出现细沟

    // 4) 河谷：宽度渐变 + 沿最低势能线偏移。
    std::int32_t RiverBedHalfWidthQ16 = 22938; // 谷底半宽 0.35（占河道场阈值）
    std::int32_t RiverBankWidthQ16 = 6554;     // v5：河岸渐变 0.10（v4 是 0.40 —— 太宽，等于给半个地图挖浅坑）
    std::int32_t RiverValleyDepthCm = 520;     // 最深（基岩峡谷）5.2 m
    std::int32_t RiverWidenQ16 = 7864;         // v5：平缓河段加宽 0.12
    std::int32_t RiverPushCm = 420;            // 沿坡度把河道推进谷底的偏移（cm/格）

    // 5) 海岸：连续 falloff + 滩地。
    std::int32_t CoastFadeCm = 900;    // 海平面 ±9 m 连续过渡
    std::int32_t BeachRangeCm = 220;   // 海平面 ±2.2 m 滩地压平
    std::int32_t BeachFlattenQ16 = 32768; // 滩地压平 0.5

    /// 坡度归一化尺度（cm/格）：SlopeQ16 = clamp(slope / 这个值)。细沟/河宽/悬崖共用。
    std::int32_t SlopeNormalizeCmPerTile = 400;

    // 6) 悬崖带：坡度阈值处 4 m 陡坎。
    std::int32_t CliffStepCm = 400;
    std::int32_t CliffSlopeOnsetCmPerTile = 70;  // v5: 0.7 m/格 起（山体更早进入台阶）
    std::int32_t CliffSlopeRampCmPerTile = 110;  // v5: 到 1.8 m/格 完全量化
    std::int32_t CliffStrengthQ16 = 58982;       // v5：0.90（山体台阶更完整，p99 更陡）

    // ---- 群系造型参数：平原 / 森林 / 高山（S26 硬编码常量提升为可调）----
    // 这些值以前是 cpp 里的硬编码常量；现在提升为可调参数。默认值逐位等于 S26 常量，
    // 所以「只加参数、不改默认值」时同一 Seed 的世界完全不变，无需提升 WorldGenVersion。
    // 一旦改了其中任何一项，按文件头部约定提升 WorldGenVersion。
    // 平原：基础分值 + 冷区（苔原落在平原群冷端）增益。
    std::int32_t PlainsBaseScoreQ16 = 26214;  // 0.40，原 PlainsScore
    std::int32_t PlainsColdGainQ16 = 16384;   // 0.25，原 ColdPlainsGainQ16
    // 森林：湿度增益 + 高温抑制（温度越高，森林分值越低）。
    // v4：ForestGain 由 1.20 上调到 1.50，让森林在世界中更常见（覆盖率提高）。
    std::int32_t ForestGainQ16 = 98304;        // 1.50，原 S26 为 78643 (1.20)
    std::int32_t ForestHeatDampingQ16 = 39322; // 0.60，原 ForestHeatDamping
    /// v5：沙漠增益从 cpp 里的硬编码常量提升为可调参数（默认 1.40，与 v4 相同）。
    /// 去波浪化把 v4 里「大陆 fBm 的高地降温」拿掉了，热区变宽，需要它来重新平衡覆盖率。
    std::int32_t DesertGainQ16 = 104858;       // 1.60（v5：山地并入气候海拔后需要上调）
    // 高山：高海拔露岩（以火山群系承载岩石外观）+ 高山气候带判定阈值。
    std::int32_t AlpineRockGainQ16 = 52429;        // 0.80，原 AlpineRockGainQ16
    std::int32_t AlpineOnsetQ16 = 36000;           // 原 BuildClimate 的 Altitude > 0.55
    std::int32_t AlpineMountainMaskQ16 = 25000;    // 原 BuildClimate 的造山省掩膜 > 0.38
    /// v5：火山群系「高海拔露岩」得分用的**山体增量**归一化尺度（cm）。
    /// v4 直接拿大陆场海拔当岩石度；v5 改成「山体增量（MountainCm+CragCm）/ 本值」，
    /// 这样岩石度只在真正的山上出现，低地平原不会因为大陆场整体偏高就被判成露岩。
    std::int32_t AlpineRockFullCm = 8000;
    /// v5：气候「海拔」里计入山体增量的比例（Q16，1.0 = 全算）。
    /// 山体增量算进海拔是物理正确的（山顶更冷），但它会把「热干」的低纬度山脚也判凉，
    /// 从而压缩沙漠；这个系数就是「山地降温强度」的调节阀（0 = 只看低地台地）。
    std::int32_t ClimateMountainScaleQ16 = 32768;
    // ---- v4 新群系参数：高山 Alpine / 湖泊 Lake ----
    // Alpine：以造山省掩膜（与高山气候带同源）判定，超过 AlpineBiomeOnset 后按
    // (mask-onset)² 增长，并排除火山省，得分独立成群。
    std::int32_t AlpineGainQ16 = 98304;        // 1.50 高山群系峰值得分
    std::int32_t AlpineBiomeOnsetQ16 = 39322;  // 0.60 造山省掩膜起始阈值
    // Lake：湖泊噪声场越低，静水得分越高（与既有湖泊凹陷同一噪声，保持一致）。
    std::int32_t LakeGainQ16 = 98304;          // 1.50 湖泊群系峰值得分

    // ---- S49 v5 参数：去波浪化（低地台地化基面 + 微起伏 + 山岩 crag）----
    // 这一组是 v5 与 v4 的差别所在：v4 把「大陆 fBm（256 m 格，±26 m）」直接当海拔，
    // 于是整张地图被铺成连续的正弦状起伏（自相关在 100–400 m 出现 ~0.42 的次峰）。
    // v5 让大陆 fBm 只负责判海/陆，海拔改由下面这组参数生成。
    //
    // 低地大尺度域扭曲：把台地噪声的格点周期揉碎（2 层，幅度 140 m）。
    std::int32_t LowWarpCellCm = 52000;
    std::int32_t LowWarpAmplitudeCm = 8000;      // turn 45: flatter lowland
    // 低地基面：台地（台阶）场。台阶落差 = LowlandAmplitudeCm / LowlandSteps = 4 m。
    std::int32_t LowlandCellCm = 46000;   // 基面噪声格 460 m
    std::int32_t LowlandBaseCm = 1000;    // 最低一台的绝对高度（海平面以上 10 m）
    std::int32_t LowlandAmplitudeCm = 2400; // 全部台阶合计落差 24 m
    std::uint8_t LowlandSteps = 6;
    /// 基面与海岸咬合的坡带：大陆场从 0（海岸线）升到 InlandRampCm 时，
    /// 低地基面从海平面抬到完整台地高度。只有几十米宽，踏面在内陆仍然严格平。
    std::int32_t InlandRampCm = 800;
    /// 台面占每一级的比例（Q16）：v5 是 61440（0.9375，立面只占 6.25% 的高程空间 →
    /// 立面塌成单格跳变）；v7 在下面的 S49c 参数段重新定义为 52429（0.80，立面摊成缓坡）。
    // LowlandTreadQ16 的声明见 S49c v7 参数段。
    // 微起伏：3–8 m 尺度的细颗粒。R7b：16 -> 100 cm（约 ±56 cm），草皮底下的小波澜。
    std::int32_t MicroCellCm = 800;
    std::int32_t MicroAmplitudeCm = 100;
    // 缓波：16–32 m 与 64–128 m 两档，低地通用。R7b：28/34 -> 380/620 cm，
    // 低地从「整片平」变成看得出来的缓丘（约 ±2.1 m / ±3.5 m，峰值坡度 ~7°/4°）。
    std::int32_t SwellCellCm = 3200;
    std::int32_t SwellAmplitudeCm = 380;   // turn 46: gentler shore; R7b: real undulation
    std::int32_t SwellLongCellCm = 9600;
    std::int32_t SwellLongAmplitudeCm = 620;
    // Z1：v6 专用中尺度「缓丘」（640 m 格 / ±2.6 m）。v8 的低地起伏最长的只有 96 m
    // （SwellLongCellCm），在 Z1 的大平原上会在 ACF 上读成 96 m 的织布纹
    // （s49b/s49c 的 prominence 0.52–0.58）。v6 改用这一档拉长的缓丘：既是 Zelda 式
    // 起伏，也把值噪声格点周期挪出 100–400 m 的检查带。v3 仍读 SwellLong*。
    std::int32_t RollCellCm = 64000;
    std::int32_t RollAmplitudeCm = 260;
    // 森林丘陵：v4 用 48 m 格 ±12.5 m 的 fBm（波浪来源之一）；v5 砍到 ±7 m。
    std::int32_t HillsAmplitudeCm = 140;        // turn 45: fewer small hills
    // 山岩 crag：高频 ridged（9 m 格，2 层），按山体 blend² 门控 → 山更嶙峋、山脚不动。
    std::int32_t CragCellCm = 600;
    std::int32_t CragDepthCm = 950;
    std::int32_t CragSharpQ16 = 39322;

    // ---- S49c v7 参数：台地自然化（Colorado Plateau 式风化岩层台地）----
    // v5 的台地是「等高同心环」：每一级的高度是全局常量、立面只有 15% 的高程空间，
    // 于是相邻两个 1 m 地块之间出现 400–600 cm 的落差（76–80°），近看就是 Minecraft
    // 方块台阶。v7 把三个维度拆开分别处理：
    //   1. 立面：GradeStairCm 把立面摊到 (1-Tread) 的**高程空间**上，坡度降到 35–55°；
    //   2. 层理：台阶高度被一个 260 m 低频场调制（4–12 m），台面高低错落、边界不再同心；
    //   3. 硬岩：层理场的上饱和区是「厚层硬岩」，那里台阶恒为基准厚度、台面严格平
    //      （= 真台地的平顶），其余区域是软岩半量化（台面带缓倾斜）——这才像风化岩层。
    /// 台面占每一级的比例（Q16）。v5 = 61440（0.9375，立面只占 6.25% 高程空间 → 单格跳变）。
    /// v7 默认 52429（0.80）：立面占 20% 高程空间，空间上摊成 8–15 m 宽的陡坡（≈45–65°）。
    std::int32_t LowlandTreadQ16 = 52429;
    /// 层理场（260 m，2 阶）：同时驱动台阶高度调制与硬岩门控。
    std::int32_t TerraceStrataCellCm = 26000;
    /// 台阶高度调制幅度（Q16）：0.55 → 台阶在 0.45..1.55 倍基准之间变化，夹在 Min/Max 内。
    std::int32_t TerraceStepModAmpQ16 = 36045;
    std::int32_t TerraceStepMinCm = 350;  // 最小台阶 3.5 m
    std::int32_t TerraceStepMaxCm = 1150; // 最大台阶 11.5 m（对应 4–12 m 的层厚区间）
    /// 硬岩门控：层理场（单位化 0..1）超过 Onset（默认 0.55）之后，在 Ramp 内升到「完全硬岩」。
    /// 硬岩区：台阶 = 基准厚度（层厚恒定）、台面严格平；软岩区：台阶被调制、台面缓倾。
    std::int32_t TerraceHardOnsetQ16 = 29491; // 0.45
    std::int32_t TerraceHardRampQ16 = 13107;  // 0.20 → 0.84 之后完全硬岩
    /// 台级相位扭曲（cm，单位 = 一个台阶高度的 Q16 比例）：让台面边界不再与绝对高程对齐。
    /// 用低地大尺度扭曲场（520 m）驱动，幅度取 ±半个台阶，不改变低地整体高度分布。
    std::int32_t TerraceWarpHalfStepQ16 = 32768; // ±0.5 台阶
    /// 立面风化细节：立面带（GradeStairCm 的 4·s·(1-s)）上叠 ridged 细沟，深度上限 cm。
    /// 复用既有的 3.2 m ridged 细沟场（不新增噪声采样）。
    std::int32_t TerraceRiserDepthCm = 40;
    /// 沙漠/火山台地（5–6 m 台阶）与山体悬崖（4 m 陡坎）的分级踏面比例：
    /// 0.75 → 立面占 1/4 高程空间，5 m 台阶摊到 10–20 m 宽的坡上（≈25–45°）。
    std::int32_t TerraceStairTreadQ16 = 49152;
    /// 台阶量化强度（Q16）：1.0 = 完整台地（踏面严格平）；与「陡坡回退」门控相乘，
    /// 山体区域自动不做台地化。
    std::int32_t TerraceStairStrengthQ16 = 65536;
    /// 软岩区的台阶强度（Q16）：硬岩区用上面的满强度（踏面严格平），软岩区用这个
    /// 部分强度（踏面保留 50% 原地形坡度 → 不是逐位常量）。两者的面积比由硬岩门控
    /// 决定，邻居逐位相等占比因此落在 8–15% 的自然区间，而不是「全平」或「全不平」。
    std::int32_t TerraceStairSoftStrengthQ16 = 52429;

    // ---- S49b v6：构造抬升 + stream power 侵蚀（见 TerrainErosion.h 的算法说明）----
    // 只影响 ErodedV6；ModernV3 / LegacyV2 完全不受影响（A/B 对照可逐位复现）。
    // 宏块：InteriorCells² 格，格宽 CellCm，四周各 HaloCells 格光晕（1 km → 1024² 格）。
    std::int32_t StreamCellCm = 400;            // 4 m/格
    std::int32_t StreamInteriorCells = 512;     // 2 km 宏块
    // S49d v8 实测：光晕/淡化带**不要**为省时间缩小 —— 256 格 → 192 格会让平坦区从
    // 27.8% 掉到 24.3%、ACF 100–400 m 次峰从 0.385 涨到 0.490（边界钉住抬升场的范围
    // 变小，内部解被边界约束带偏）。单块 1.7 s 的成本由异步预取承担（见报告 §6）。
    std::int32_t StreamHaloCells = 256;         // 1 km 光晕（跨块残差一致性）
    std::int32_t StreamFadeCells = 128;         // 跨块残差淡化带 512 m（须 < Halo-1）
    // S49d v8: 迭代次数保持 150（降到 120 会把 ACF 的 100–400 m 次峰推过 0.4 的门）。
    std::int32_t StreamIterations = 150;        // stream power 迭代次数
    std::int32_t StreamOpenBoundaryIters = 20;  // 末尾「边界开流」迭代（消除边界河道稀疏）
    std::int32_t StreamFlowInterval = 8;        // 汇流/填洼重排间隔（块内拓扑固定）
    std::int32_t StreamUpliftScaleQ16 = 32768;  // 整轮抬升 = 抬升场 × 0.5
    std::int32_t StreamKQ16 = 19661;            // K = 0.30
    std::int32_t StreamMQ16 = 32768;            // m = 0.5（n = 1，隐式线性解）
    std::int32_t StreamChannelInitArea = 2000;  // 河道起始面积（格）
    std::int32_t StreamFlowJitterCm = 15;       // 汇流抖动（16 m 微起伏，打散网格状假水系）
    std::int32_t StreamHillslopeInterval = 1;
    std::int32_t StreamHillslopeStrengthQ16 = 6554;   // 0.10
    std::int32_t StreamHillslopeSlopeCapQ16 = 65536;  // 45° 以上按阈值山坡处理
    std::int32_t StreamHillslopeSlopeFloorQ16 = 1311;
    std::int32_t StreamDroplets = 24000;
    std::int32_t StreamDropletSteps = 48;
    std::int32_t StreamDropletErodeQ16 = 5243;
    std::int32_t StreamDropletDepositQ16 = 13107;
    // S49d v8: 支流从 120 格（1 900 m2）起头、干流 8000 格满深度，下切 420 cm。
    // v6 的 240/12000/280 只在很短的一段上达到阈值，top-2% 排水图是碎片；
    // 加深 + 提前起头才能让「支流汇入干流」的树枝结构在 hillshade 上读出来。
    std::int32_t StreamChannelAreaStart = 120;   // 显式河道：汇流面积阈值（格）
    std::int32_t StreamChannelAreaFull = 8000;
    std::int32_t StreamChannelDepthCm = 420;
    std::int32_t StreamChannelSmoothPasses = 2;
    std::int32_t StreamOceanSkipUpliftCm = 40;
    // S49e：32 → 96。E4 的 8 km LOD 环（2048 m/块）需要约 64 块常驻，32 块时构建完就被
    // 换出 —— IsErosionTileResident 永远是假、GetFlowAccumulation 永远拿到 0（缓存抖动）。
    // 单块 v8 存储 = 770² × (2+1+2+1) B ≈ 3.6 MB，96 块 ≈ 340 MB；如果显存/内存吃紧，
    // 64 块（≈ 228 MB）是下限（64 恰等于环大小，没有余量）。
    std::int32_t StreamCacheTiles = 96;          // LRU 宏块数（96 × ~3.6 MB ≈ 340 MB）

    // v6 抬升场（构造抬升 U）：全局解析函数，跨宏块逐位一致（抬升承载主地貌）。
    // 4 m 网格上不允许 < 16 m 的基频，所以山脊基频取 520 m、细节 120 m。
    std::int32_t UpliftLowCellCm = 260000;      // Z1: 2.6 km 缓坡（原来 620 m 一片小丘）
    std::int32_t UpliftLowBaseCm = 700;
    std::int32_t UpliftLowAmplitudeCm = 3200;
    std::int32_t UpliftRidgeCellCm = 210000;   // Z1: 2.1 km 山脊基频 → 成条山系
    std::uint8_t UpliftRidgeOctaves = 4;
    std::int32_t UpliftRidgeSharpQ16 = 43000;  // Z1: 0.66，脊线更锐
    std::int32_t UpliftMountainBaseCm = 2200;
    // S49d v8: 7.0 → 8.6 m。无过冲采样把 p99 压低了 8–12°（过冲尖峰本来就是假陡），
    // 用抬升场的山脊幅度补回来，p99 才落在 40–60° 的目标区间。
    std::int32_t UpliftMountainAmplitudeCm = 60000;  // Z1: 600 m 山脊（侵蚀后仍能越过雪线）
    std::int32_t UpliftDetailCellCm = 90000;     // Z1: 900 m 中尺度细节
    std::int32_t UpliftDetailAmplitudeCm = 700;
    /// v6 群系偏置（Q16，1.0 = 与 v5 同一套评分）：v6 的高度/坡度分布与 v5 不同，
    /// 沙漠与高山需要各自的增益才能落在「世界分布合理」的回归门内。
    std::int32_t StreamDesertGainQ16 = 144179;   // 2.2
    /// Z1：v6 森林增益（只抬 v6 的 Forest 评分，v3 的 ForestGainQ16 不动）。
    std::int32_t StreamForestGainQ16 = 65536;    // 1.0
    std::int32_t StreamAlpineGainQ16 = 524288;   // 8.0
    /// v6 岩石度/造山掩膜用的坡度归一（cm/m）：mask = clamp((slope-Onset)/Ramp)。
    std::int32_t StreamMountainSlopeOnsetCm = 40;
    std::int32_t StreamMountainSlopeRampCm = 150;

    // ---- S49d v8: de-terracing (natural eroded slopes) ----
    // Targets: bit-identical +X neighbour <= 3%, slope p99 in 40..60 deg, area > 75 deg
    // <= 3%, flat (<5 deg) 25..40%, dendritic valleys visible in the hillshade.
    // These knobs replace the v5/v7 terrace primitives on the DEFAULT path: the v8 world
    // contains no TerraceQ16 / GradeStairCm / QuantizeDownCm at all.
    /// Talus (scree-slope) relaxation: 4 m-grid slopes steeper than the talus angle are
    /// ground down into debris slopes. 50 deg is the physical upper bound of a scree
    /// slope; it removes the near-vertical channel walls / ridge faces that pushed the
    /// v6 p99 tail to 68-78 deg. 0 = off (back to v6 behaviour).
    std::int32_t StreamTalusEnable = 1;
    std::int32_t StreamTalusAngleDeg = 55;
    std::int32_t StreamTalusStrengthQ16 = 49152; // 0.75 move per pass
    std::int32_t StreamTalusPasses = 4;
    /// Explicit channel incision skips cells that priority-flood had to fill: a filled
    /// depression is a lake bed, not a river. v6 carved the whole filled basin (huge
    /// contributing area, no real channel) which showed up at 1 m as isolated triangular
    /// pits instead of a dendritic network.
    std::int32_t StreamChannelDepressionMaskCm = 60;
    /// Export the final 4 m flow-accumulation grid into FErosionTile::FlowLogQ4 so the
    /// sampling side can test 'is this a channel?' on the 4 m grid (GetFlowAccumulation).
    std::int32_t StreamFlowExport = 1;
    /// Lowland fine grain: 2.2 m cell, +-10 cm, only on gentle ground (< GrainGateCm).
    /// 1 cm quantisation + bicubic interpolation leaves bit-identical plateaus on very
    /// gentle ground (v6 measured 3.0-4.2%); this pushes it under 3% without touching
    /// the flat-area metric (10 cm / 2.2 m ~= 2.6 deg) and without adding noise to slopes.
    std::int32_t StreamGrainCellCm = 220;
    // S49d: 默认 0（关闭）。实测 ±8..18 cm / 2.2 m 的细颗粒虽然能压低「邻居逐位相等」，
    // 但 value-noise 的格点结构在 hillshade 上会读成织布/格纹（比台地更假），所以默认关掉；
    // 需要时（例如给 1 m 反推 D8 的工具做抖动）把幅度调到 6..10 即可。
    std::int32_t StreamGrainAmplitudeCm = 0;
    std::int32_t StreamGrainGateCm = 16; // gate: no grain above 16 cm/m (9 deg)

    // ---- Z1 (v15) 塞尔达式地貌分布：**只作用于 ErodedV6 路径** ----
    // v3(ModernV3)/v2(LegacyV2) 继续读上面的 Continent*/Climate*/Lake*/Slow* 字段，
    // v15 一律用下面这批 Land*/Z1* 字段，保证 A/B 对照与迁移回归逐位不变。
    std::int32_t LandCellCm = 140000;          // 大陆主轮廓 1.4 km（3 层 → 1.4/0.7/0.35 km）
    std::uint8_t LandOctaves = 3;
    std::int32_t LandBaseHeightCm = 380;       // 海岸基准 3.8 m（与幅度一起决定海洋占比）
    std::int32_t LandAmplitudeCm = 2800;       // ±28 m 陆地宏观起伏（山脉由抬升场叠加）
    std::int32_t LandWarpCellCm = 240000;      // 大陆域扭曲 2.4 km
    std::int32_t LandWarpAmplitudeCm = 110000; // 扭曲 ±1.1 km：轮廓不再是噪声圆斑
    std::int32_t CoastDetailCellCm = 42000;    // 海岸细节 420 m（半岛/海湾）
    std::int32_t CoastRaggedCellCm = 9000;     // ridged 锯齿 90 m（海岸线曲折度）
    std::int32_t IslandCellCm = 52000;         // 离岸群岛 520 m
    std::int32_t IslandOnsetQ16 = 47186;       // 0.72 起成岛
    std::int32_t IslandGainQ16 = 8192;         // 岛群最多贡献 0.125 个大陆单位
    std::int32_t UpliftProvinceCellCm = 320000; // 造山省 3.2 km（成条山系，不再处处小山包）
    std::int32_t UpliftProvinceOnsetQ16 = 38011; // 0.58 起造山（v3 的 MountainOnsetQ16 不动）
    std::int32_t UpliftProvinceRampQ16 = 7864;   // 0.12 过渡
    std::int32_t MountainStretch = 3;          // Y 方向 3 倍频 → 山脊沿 X 拉长成条
    std::int32_t SnowLineCm = 15000;           // 雪线 150 m：以上 Alpine 权重直接抬升
    std::int32_t SnowFadeCm = 5000;            // 雪线过渡 50 m
    std::int32_t BiomeEdgeWarpCellCm = 160000; // 群系边界扰动 1.6 km
    std::int32_t BiomeEdgeWarpCm = 16000;      // 扰动 ±160 m（禁止硬切直线）
    std::int32_t ClimateCellLandCm = 90000;    // v6 气候格 900 m（成片气候区）
    std::int32_t LakeCellLandCm = 32000;       // v6 湖泊带 320 m
    // 出生地大陆架（程序化安全区，不是手摆坐标）：原点附近的陆地底线抬到 Shape>=Floor，
    // 并把造山掩膜压掉，保证每颗种子都有一块可建造的滨海平原。
    // 取 max 而不是相加 —— 噪声高于 Floor 的地方完全保留自然形态，只有「本该是海」的地方被抬成陆。
    std::int32_t SpawnCoreCm = 150000;         // 核心 1.5 km（覆盖锚点搜索框 ±1280 m）
    std::int32_t SpawnFadeCm = 260000;         // 2.6 km 外完全失效
    std::int32_t SpawnLandFloorQ16 = 16384;    // 0.25 → 海岸基准上 +7 m
    std::int32_t SpawnJitterCellCm = 90000;    // 平台边界用 900 m 低频噪声打碎（不要规则圆边）
};

/// 单地块完整地形采样（S26 扩充气候带）。
/// HeightCm / Weights 与 GenerateChunk 中同一地块完全一致；SlopeCmPerTile 是
/// 该地块与 +X / +Y 邻格的高度差欧氏长度（厘米/地块），用于坡度材质/碰撞。
struct FTerrainSample
{
    std::int16_t HeightCm = 0;
    BiomeWeights Weights{};
    std::int32_t SlopeCmPerTile = 0;
    TerrainArchetype ArchetypeId = TerrainArchetype::Plains;
    FClimate Climate{};

    friend constexpr bool operator==(const FTerrainSample& Left, const FTerrainSample& Right) = default;
};

/// 生成过程中的特征强度（诊断用，S49）。
///
/// 只给测试/工具读：地形采样结果不依赖这些字段，存档也不写它们。
/// 用途是把「河道刻蚀 / 山体混合 / 台地场」这些中间量直接暴露出来，让
/// 「河网不退化」「台地踏面占比」「山体嶙峋度」可以做成可执行断言，
/// 而不是从最终高度图上反推（反推会把河道和台阶立面混在一起）。
struct FTerrainDiagnostics
{
    /// 河道刻掉的深度（cm，>= 0；0 = 不在河道里）。
    std::int32_t RiverCarveCm = 0;
    /// 湖泊凹陷深度（cm，>= 0）。
    std::int32_t LakeCarveCm = 0;
    /// 山体混合权重 0..65536。
    std::int32_t MountainBlendQ16 = 0;
    /// 低地台地场 0..65536（v5）：整块地图上「踏面段」的分布用它统计。
    std::int32_t LowlandTerraceQ16 = 0;
    /// 山岩 crag 增量（cm，>= 0）。
    std::int32_t CragCm = 0;
    /// S49b v6：侵蚀残差 H_eroded − Uplift（cm，可为负；v5 路径恒 0）。
    std::int32_t ErosionResidualCm = 0;
    /// S49b v6：河道汇流强度 0..65536（显式河道刻蚀深度归一化；v5 路径恒 0）。
    std::int32_t ChannelStrengthQ16 = 0;

    friend constexpr bool operator==(const FTerrainDiagnostics&, const FTerrainDiagnostics&) = default;
};

/// 一个区块的完整地形：高度 + 每格群系权重 + 每格主导原型 + 气候带。约 36 KB。
struct ChunkTerrain
{
    ChunkCoord Coord{};
    std::array<std::int16_t, TilesPerChunk> HeightsCm{};
    std::array<BiomeWeights, TilesPerChunk> Weights{};
    std::array<std::uint8_t, TilesPerChunk> ArchetypeIds{}; // TerrainArchetype 的 0..4
    std::array<std::uint8_t, TilesPerChunk> ClimateIds{};   // ClimateZone 的 0..6

    /// 非法局部坐标返回 0 / 空权重 / Plains，不抛异常。
    std::int16_t GetHeight(std::uint8_t LocalX, std::uint8_t LocalY) const noexcept;
    BiomeWeights GetWeights(std::uint8_t LocalX, std::uint8_t LocalY) const noexcept;
    Biome GetDominantBiome(std::uint8_t LocalX, std::uint8_t LocalY) const noexcept;
    TerrainArchetype GetArchetype(std::uint8_t LocalX, std::uint8_t LocalY) const noexcept;
    ClimateZone GetClimateZone(std::uint8_t LocalX, std::uint8_t LocalY) const noexcept;
};

/// S49b：v6 宏块 LRU 缓存统计（诊断/测试用）。
struct FErosionCacheStats
{
    std::int32_t Capacity = 0;
    std::int32_t Resident = 0;
    std::int64_t Builds = 0;
    std::int64_t Evictions = 0;
    std::int64_t Hits = 0;
    std::int64_t Misses = 0;
    double TotalBuildMilliseconds = 0.0;
    double LastBuildMilliseconds = 0.0;
    double MaxBuildMilliseconds = 0.0;
};

class FACTORYSIM_API TerrainGenerator
{
public:
    explicit TerrainGenerator(std::uint32_t Seed) noexcept;
    explicit TerrainGenerator(const TerrainSettings& InSettings) noexcept;

    std::uint32_t GetSeed() const noexcept
    {
        return Settings.Seed;
    }

    const TerrainSettings& GetSettings() const noexcept
    {
        return Settings;
    }

    /// 生成整块地形，写入 Out（复用 Out 的存储，不分配）。
    void GenerateChunk(ChunkCoord Coord, ChunkTerrain& Out) const;

    /// 便利重载；返回大对象，建议性能敏感路径用上面的版本。
    ChunkTerrain GenerateChunk(ChunkCoord Coord) const;

    /// 单地块采样（全局地块坐标，int64 防止区块坐标乘 64 溢出）。
    /// 结果与 GenerateChunk 中同一地块完全一致，可用于区块接缝/碰撞查询。
    std::int16_t SampleHeightCm(std::int64_t WorldTileX, std::int64_t WorldTileY) const;
    BiomeWeights SampleBiomeWeights(std::int64_t WorldTileX, std::int64_t WorldTileY) const;

    /// S26：只取气候带（温度/湿度/干旱度/带）。代价与 SamplHeightCm 同级。
    FClimate SampleClimate(std::int64_t WorldTileX, std::int64_t WorldTileY) const;

    /// S2.1：一次拿到高度 + 群系权重 + 坡度 + 主导原型 + 气候。
    /// 坡度用 +X/+Y 前向差分（会再评估 2 个邻格），比 SampleHeightCm 慢约 3 倍；
    /// 批量生成区块请用 GenerateChunk（不做坡度）。结果同样与区块生成逐位一致。
    FTerrainSample SampleTile(std::int64_t WorldTileX, std::int64_t WorldTileY) const;

    /// 只取主导原型（比 SampleTile 便宜，不做坡度）。
    TerrainArchetype SampleArchetype(std::int64_t WorldTileX, std::int64_t WorldTileY) const;

    /// S49：取生成过程中的特征强度（诊断用，不影响采样结果）。
    /// LegacyV2 路径没有 v5 特征，返回全 0；v6 路径填 ErosionResidualCm / ChannelStrengthQ16
    /// （RiverCarveCm = 显式河道刻蚀深度）。
    FTerrainDiagnostics SampleDiagnostics(std::int64_t WorldTileX, std::int64_t WorldTileY) const;

    /// S49b：v6 构造抬升场（cm，海平面以上，未经侵蚀）。全局解析函数，与宏块缓存无关。
    std::int32_t SampleUpliftCm(std::int64_t WorldTileX, std::int64_t WorldTileY) const;

    /// S49d v8: edge length of one flow-accumulation cell (cm). 1 cell = 4 m x 4 m = 16 m2.
    static constexpr std::int32_t FlowGridCellCm = 400;

    /// S49d v8: 4 m flow accumulation in CELLS (1 cell = 16 m2). This is the 'is this a
    /// channel?' interface on the 4 m grid: pass 1 m world tile coordinates, get the number
    /// of upstream cells draining through this 4 m cell (bilinear in the log-encoded grid).
    /// Typical thresholds: A >= 800 cells (13 000 m2) = trunk river, A >= 120 cells
    /// (1 900 m2) = tributary. Returns 0 for the terrace path (ModernV3/LegacyV2).
    /// On a cache miss in blocking mode (tests/offline) this builds the macro tile (~1.8 s);
    /// in the game (non-blocking) the tile is queued and this returns 0 for that frame.
    /// WarmupAround(spawn, 1) makes the 3x3 around spawn resident, after which this returns
    /// non-zero for those tiles (S49e: prefetch now honours the *task's* seed, so a new game
    /// no longer silently drops the queue).
    std::int32_t GetFlowAccumulation(std::int64_t WorldTileX, std::int64_t WorldTileY) const;

    /// S49d v8: floating-point version of the same interface (no rounding).
    double SampleFlowAccumulation(std::int64_t WorldTileX, std::int64_t WorldTileY) const;

    /// S49b：v6 宏块缓存统计。
    FErosionCacheStats GetErosionCacheStats() const noexcept;

    /// S49b：v6 宏块是否已驻留（O(1)）。
    bool IsErosionTileResident(std::int32_t TileX, std::int32_t TileY) const;

    /// S49b：异步预取（Background，2 条工作线程）。宏块坐标 = 世界 cm / 2048 m。
    /// 玩家跨宏块/初始化时调用；重复调用会自动去重。
    void PrefetchAround(std::int32_t TileX, std::int32_t TileY, std::int32_t RadiusMacro) const;

    /// S49b：同步预热（进游戏前用）：在 RadiusMacro 方形范围里逐块构建，
    /// BudgetMs 超时即停止（返回 true 表示全部完成）。BudgetMs <= 0 表示不设上限。
    bool WarmupAround(
        std::int32_t TileX, std::int32_t TileY, std::int32_t RadiusMacro, double BudgetMs) const;

    /// S49b：等待异步预取队列清空（队列 + 正在构建都为 0），超时返回 false。
    /// S49e：与 PendingErosionTiles 同口径，worker 未取到任务时不会假完成。
    bool WaitForErosionPrefetch(double TimeoutMs) const;

    /// turn 42：只等「某一块」宏块驻留（暂停 2 ms 轮询）。出生点预热只需脚下这一块：
    /// 旧 WarmupAround(spawn, 1, 30 s) 会同步建完 3x3（9 块 x ~3.1 s ≈ 28 s 单帧冻结）。
    bool WaitForErosionTile(std::int32_t TileX, std::int32_t TileY, double TimeoutMs) const;

    /// turn 42：单块预取。bFront=true 插到队首（出生点等待用），并且先把「上一个世界的
    /// seed」留下的旧任务清掉——宏块是 (seed,x,y) 的纯函数，旧任务只会挡住要等的那块。
    void PrefetchTile(std::int32_t TileX, std::int32_t TileY, bool bFront) const;

    /// S49b：待构建宏块数（**异步队列里还没开始的 + 正在构建的**，两者相加）。
    /// S49e：旧实现只数「正在构建」，worker 没取到任务时会提前归零 → 等待方以为建完了。
    std::int32_t PendingErosionTiles() const;

    /// S49b：v6 是否启用侵蚀（false = 只用抬升场 U，O(1)；给 cvar `world.terrain.erosion 0` 用）。
    static void SetErosionEnabled(bool bEnabled) noexcept;
    static bool IsErosionEnabled() noexcept;

    /// S49b：阻塞模式（默认 false = 游戏线程永不阻塞）。
    /// 测试/离线工具必须打开：缓存未命中时同步构建，保证逐位可复现的完整地形。
    static void SetErosionBlocking(bool bBlocking) noexcept;
    static bool IsErosionBlocking() noexcept;

    /// S49b：清空宏块缓存（只影响性能，不影响任何采样结果）。
    void ClearErosionCache() const noexcept;

    // ---------------------------------------------------------------------
    // C1：地形编辑覆盖层（存储结构见 TerrainEditStore.h）
    // ---------------------------------------------------------------------
    // 编辑是**覆盖层**：SampleHeightCm / SampleTile / GenerateChunk 先查覆盖表，
    // 命中就返回覆盖高度，未命中走原生成路径（无编辑时逐位同 v8）。
    // 编辑**不会**让侵蚀宏块缓存失效或重算：覆盖层是「生成结果的最后一层替换」，
    // 不是「换个生成输入」。所以放置建筑不会触发 1.8 s 的宏块重建。
    //
    // 线程：写入应在游戏线程（与 BuildSystem 同线程）；读取是 const，与其它采样一样。
    // 群系权重/气候/主导原型**不受编辑影响**（压平只改高度）：放置校验请用
    // `SampleHeightCm` + `IsTileEdited`，不要期望压平后的格子在群系上变成别的类型。

    /// 编辑层的只读视图（存档导出、脏块扫描、批量网格重建用）。
    const TerrainEditStore& GetTerrainEdits() const noexcept
    {
        return Edits;
    }

    /// 编辑层的**可变**入口（流送生命周期 + 存档接口很多，逐条转发只会增加维护成本）。
    /// 线程：与其它编辑接口一样，只能在游戏线程调用；不要在采样线程里改。
    TerrainEditStore& GetMutableTerrainEdits() const noexcept
    {
        return Edits;
    }

    /// C1b：把持久化后端接上（启动读档后调用一次；nullptr = 关闭流送，全部常驻）。
    void SetTerrainEditStorage(ITerrainEditChunkStorage* Storage) const noexcept
    {
        Edits.SetChunkStorage(Storage);
    }

    /// C1b：确保一个 chunk 的编辑已驻留（驻留的块只刷新访问 tick）。
    bool EnsureChunkEditsLoaded(ChunkCoord Coord) const
    {
        return Edits.EnsureChunkLoaded(Coord);
    }

    /// C1b：卸载一个 chunk 的编辑（先写回脏数据）。
    bool UnloadChunkEdits(ChunkCoord Coord) const
    {
        return Edits.UnloadChunk(Coord);
    }

    /// C1b：卸载窗口外的块（玩家跨块时调）。
    std::int32_t UnloadChunkEditsAround(ChunkCoord Center, std::int32_t RadiusChunks) const
    {
        return Edits.UnloadAround(Center, RadiusChunks);
    }

    /// C1b：这一块的编辑是否驻留（关闭流送时恒为 true）。
    bool IsChunkEditsLoaded(ChunkCoord Coord) const noexcept
    {
        return Edits.IsChunkLoaded(Coord);
    }

    /// C1b：脏块列表（已加载且未写回）。
    std::vector<ChunkCoord> GetDirtyEditChunks() const
    {
        return Edits.GetDirtyChunks();
    }

    /// C1b：命中编辑覆盖后，这一格的高度**一定**是覆盖值；没编辑才走生成。
    /// （`IsTileEdited` 对未加载的 chunk 恒为 false，见 TerrainEditStore 的流式语义。）

    /// 把一格设为绝对高度（cm）。返回是否真的发生变化。
    bool SetTileHeightCm(std::int32_t WorldTileX, std::int32_t WorldTileY,
                         std::int16_t HeightCm) const;

    /// 清除一格的编辑（恢复程序化高度）。返回是否真的清掉了东西。
    bool ClearTileHeightCm(std::int32_t WorldTileX, std::int32_t WorldTileY) const;

    /// 一步压平一片矩形（闭区间，允许逆序/负坐标，可跨 chunk）。
    /// OutChanged = 真实变化格数，OutRejected = 因 chunk 上限没写进去的格数。
    /// 返回「全部格都写成功」（= OutRejected == 0）。
    bool FlattenTerrainRect(std::int32_t X0, std::int32_t Y0, std::int32_t X1, std::int32_t Y1,
                            std::int16_t TargetCm, std::int32_t* OutChanged = nullptr,
                            std::int32_t* OutRejected = nullptr) const;

    /// 读档导入：替换一个 chunk 的全部编辑（编辑必须按 Tile 严格升序）。
    bool ImportChunkEdits(ChunkCoord Coord, std::span<const TerrainEdit> InEdits,
                          std::string* OutError = nullptr) const;

    /// 清空全部编辑（换世界/读旧档时用）。
    void ClearTerrainEdits() const noexcept;

    /// 这一格是否被编辑覆盖。
    bool IsTileEdited(std::int32_t WorldTileX, std::int32_t WorldTileY) const noexcept;

    /// 一个 chunk 的编辑版本号（0 = 从未编辑）。UE 侧缓存旧值：值不同就重建该 chunk 网格。
    std::uint64_t GetEditedChunkVersion(ChunkCoord Coord) const noexcept;

private:
    void EvaluateTile(
        std::int64_t WorldTileX,
        std::int64_t WorldTileY,
        std::int16_t& OutHeightCm,
        BiomeWeights& OutWeights,
        TerrainArchetype* OutArchetype = nullptr,
        FClimate* OutClimate = nullptr) const;

    /// 只算高度与主导原型；GenerateChunk 用它一次写两个数组。
    void EvaluateTile(
        std::int64_t WorldTileX,
        std::int64_t WorldTileY,
        std::int16_t& OutHeightCm,
        TerrainArchetype* OutArchetype) const;

    /// v3 生成路径；LegacyV2 时由 EvaluateTile 转发到 EvaluateTileLegacyV2。
    void EvaluateTileModern(
        std::int64_t WorldTileX,
        std::int64_t WorldTileY,
        std::int16_t& OutHeightCm,
        BiomeWeights& OutWeights,
        TerrainArchetype* OutArchetype,
        FClimate* OutClimate,
        FTerrainDiagnostics* OutDiagnostics = nullptr) const;

    /// 逐位复现 S2.1 v2 世界数据（A/B 控制实验 + v2 迁移回归用，运行时不再使用）。
    void EvaluateTileLegacyV2(
        std::int64_t WorldTileX,
        std::int64_t WorldTileY,
        std::int16_t& OutHeightCm,
        BiomeWeights& OutWeights,
        TerrainArchetype* OutArchetype,
        FClimate* OutClimate) const;

    /// S49b：v6 生成路径（构造抬升 → 宏块侵蚀 → 采样 → 群系/气候）。
    void EvaluateTileErodedV6(
        std::int64_t WorldTileX,
        std::int64_t WorldTileY,
        std::int16_t& OutHeightCm,
        BiomeWeights& OutWeights,
        TerrainArchetype* OutArchetype,
        FClimate* OutClimate,
        FTerrainDiagnostics* OutDiagnostics = nullptr) const;

    /// S49b：取宏块（LRU 查找；未命中时按 ErosionBlocking 决定「同步构建」还是「入队返回空」）。
    std::shared_ptr<const Erosion::FErosionTile> AcquireErosionTile(
        std::int32_t TileX, std::int32_t TileY) const;

    /// S49b：惰性创建/绑定进程级宏块缓存。
    void EnsureErosionState() const;

    /// S49b：同步构建一个宏块（预热/测试/工作线程用）。
    std::shared_ptr<const Erosion::FErosionTile> DoBuildErosionTile(
        std::int32_t TileX, std::int32_t TileY) const;

    /// S49b：宏块抬升场（cm，行主序，MacroCells² 个）。
    void FillUpliftField(std::int32_t TileX, std::int32_t TileY, std::int32_t* OutUpliftCm) const;

    /// C1：查编辑覆盖。命中写 OutHeightCm 返回 true；没有覆盖（或坐标超出 int32）
    /// 返回 false 并保持 OutHeightCm 不动。热路径：无编辑时只读一个 int32。
    bool TrySampleEditHeight(std::int64_t WorldTileX, std::int64_t WorldTileY,
                             std::int16_t& OutHeightCm) const noexcept;

    TerrainSettings Settings;

    /// C1：地形编辑覆盖层。`mutable` 是为了让编辑接口保持 const（与 ClearErosionCache /
    /// PrefetchAround 同一风格：逻辑上的世界状态变化，不改变「这是哪个地形」的语义）。
    /// 拷贝 Generator 会**复制**编辑层（值语义）；侵蚀宏块缓存仍然是共享的。
    mutable TerrainEditStore Edits;

    struct FErosionState;

    /// S49b：宏块缓存（惰性创建；拷贝 Generator 时共享同一份缓存）。
    mutable std::shared_ptr<FErosionState> ErosionState;
};

} // namespace World::WorldGen
