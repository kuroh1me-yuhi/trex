// world - S49b 河流侵蚀地形 v6：宏块侵蚀内核（引擎无关，仅 Core）。
//
// 这一层只做「给定抬升场 → 侵蚀后的高程场」的物理计算，不依赖任何地形生成策略，
// 也不 include 任何 Unreal 头文件（game/12 分阶段执行计划.md 第 1 节规则 7）。
//
// 算法（Cordonnier et al. 2016 的经典「抬升 + stream power」组合；隐式解用
// Braun & Willett 2013 的 O(n) 线性化方案，n = 1 时每格一次除法即可）：
//
//   1. 宏块：每个宏块 InteriorCells×InteriorCells 网格（默认 512² = 2 km @ 4 m/格），
//      四周再各留 HaloCells 格光晕（默认 128 格 = 512 m），共 768² 格参与计算。
//      光晕的意义：宏块内部的河道/分水岭只依赖 512 m 内的上下文，跨块才能无缝。
//   2. 抬升场 U 由调用方给出（cm，海平面以上的绝对高程），本层不掺噪声。
//   3. 每次迭代：
//        a. priority-flood（单调桶队列 + 固定 FIFO 顺序）填洼，同时得到
//           「由低到高」的出队顺序 receiver（每个格子的最陡下降邻居）；
//        b. 按出队顺序反向累加汇流面积 A（单位：格子数，含自身）；
//        c. 隐式 stream power：H ← (H + U·dt + C·H_down) / (1 + C)，
//           C = K·A^m·dt/dx（n = 1 时这就是精确的隐式线性解）；
//        d. 每 HillslopeInterval 次迭代做一遍小步山坡扩散（creep），压掉针状尖峰。
//   4. 迭代结束后再跑一次汇流，按 A 阈值刻出**显式河道**（河床随 A 单调下降，
//      不会制造新的洼地），得到 FTerrainDiagnostics 里的河道刻蚀量与河网指标。
//   5. 细节层：固定 RNG（hash(seed,tile,drop)）的液滴侵蚀补小沟壑，只在宏块内部
//      活动（不碰光晕），因此不会破坏「光晕边缘残差 → 0」的接缝性质。
//
// 确定性：
//   * 纯函数：同 (params, seed, tileX, tileY, uplift) 逐位同结果；
//   * 所有遍历顺序固定（桶队列 FIFO、方向数组固定、无并行加和）；
//   * 抬升场是整数 cm，内部用 float32，同一次构建内逐位可复现；
//   * 网格边界全部固定（不侵蚀、不抬升），残差在宏块外缘→0，跨块交叉淡化只淡残差。
//
// 尺度：1 格 = 4 m（CellCm = 400）。河道宽度 1–3 格（4–12 m），山脉起伏 30–200 m，
// 世界尺度 2 km 宏块；游戏里按宏块预取（见 S49b 报告「预取建议」）。
#pragma once

#include <cstdint>
#include <vector>

namespace World::WorldGen::Erosion
{

inline constexpr std::int32_t Q16One = 65536;

inline constexpr std::int32_t DefaultCellCm = 400;       // 4 m/格
inline constexpr std::int32_t DefaultInteriorCells = 512; // 2 km 宏块
inline constexpr std::int32_t DefaultHaloCells = 256;     // 1 km 光晕（跨块残差一致性）
inline constexpr std::int32_t DefaultIterations = 150;
/// 接缝交叉淡化带宽（格）：256 m / 4 m = 64。
inline constexpr std::int32_t DefaultFadeCells = 128;     // 512 m 残差淡化带

/// 一个宏块的生成参数。默认值就是交付的 v6 世界；改任何默认值都会改变同一 Seed 的地形。
struct FErosionParams
{
    std::int32_t CellCm = DefaultCellCm;
    std::int32_t InteriorCells = DefaultInteriorCells;
    std::int32_t HaloCells = DefaultHaloCells;
    /// 跨块交叉淡化带宽（格），内部夹到 1..HaloCells-1。
    std::int32_t FadeCells = DefaultFadeCells;
    /// 求解末尾的「边界开流」迭代次数：主循环里边界格钉在初始抬升场（干净基准面），
    /// 最后这 20 次把边界改成开放出口（只抬升、不下切、也不钉高程），让河谷一路
    /// 延伸到宏块边界，消除「固定出流口」造成的边界河道稀疏。
    std::int32_t OpenBoundaryIterations = 20;

    /// 迭代次数（100–200）。150 次在 768² 上约 1.2 s（Release）。
    std::int32_t Iterations = DefaultIterations;

    /// 汇流/填洼的重排间隔（次迭代）。每次迭代都重排 priority-flood 是 O(N·8) 且随机
    /// 访存，占了 70% 的时间；改成每 FlowInterval 次迭代重排一次（拓扑在块内固定，
    /// 隐式解仍然按同一拓扑从下游往上游算，物理上等价于「时间步分块」），
    /// 40 ms → 5 ms/迭代。Interval = 1 即逐次重排（对照实验用）。
    std::int32_t FlowInterval = 8;

    /// 整轮抬升的总量 = 抬升场 × UpliftScaleQ16（Q16）。0.5 表示「150 次迭代累计
    /// 抬升 = 抬升场的一半」，配合 stream power 让地形在抬升与侵蚀之间取得平衡。
    std::int32_t UpliftScaleQ16 = 32768;

    /// stream power 系数 K（Q16）与指数 m（Q16）。n = 1（隐式线性解）。
    std::int32_t StreamPowerKQ16 = 13107;  // 0.20
    std::int32_t StreamPowerMQ16 = 32768;  // m = 0.5
    /// 河道起始面积（格子数）：A 低于它的格子只抬升、不做河流下切（物理上对应
    /// 「河道起始面积」，工程上避免把 4 m 网格上的每一格都刻成 1 格宽的沟）。
    std::int32_t StreamChannelInitArea = 400;

    /// 汇流抖动（cm）：在**汇流方向**上叠加一层 16 m 尺度的确定性微起伏（0 = 关闭）。
    /// 作用：填洼后的平地上，priority-flood 的 ε 阶梯会让水流沿行/列走直线，
    /// 刻出一张「经纬网格状」的假水系。叠加 10–20 cm 的微起伏后，流向由地形而不是
    /// 网格决定，河道自然蜿蜒。抖动只进汇流计算，不进最终高程（所以不影响地形形态）。
    std::int32_t FlowJitterCm = 15;

    /// 山坡扩散：每 Interval 次迭代做一次，Strength 是邻域均值混合比例（Q16）。
    /// 阈值山坡：坡度超过 SlopeCapQ16（Q16，1.0 = 45°）的部分扩散压到 SlopeFloorQ16，
    /// 让陡崖/山脊保持锋利 —— 这是「河道刻蚀 vs 山坡蠕移」的经典分工。
    std::int32_t HillslopeInterval = 1;
    std::int32_t HillslopeStrengthQ16 = 13107; // 0.20
    std::int32_t HillslopeSlopeCapQ16 = 65536; // 1.0 cm/cm = 45°
    std::int32_t HillslopeSlopeFloorQ16 = 1311; // 2% 残量（陡坡也有极小的平滑）

    /// 液滴侵蚀：滴数、每滴最大步数、单步最大侵蚀/沉积（cm，Q16 定点）。
    std::int32_t Droplets = 24000;
    std::int32_t DropletSteps = 48;
    std::int32_t DropletErodeQ16 = 5243;   // 0.08 cm/步 上限（按坡度加权）
    std::int32_t DropletDepositQ16 = 13107; // 0.20

    /// 显式河道：汇流面积（格子数）超过 Start 开始刻，到 Full 达到满深度。
    std::int32_t ChannelAreaStart = 96;   // 96 格 × 16 m² = 1536 m² 起出现细沟
    std::int32_t ChannelAreaFull = 6144; // 满深度（≈ 10 万 m² 的干流）
    std::int32_t ChannelDepthCm = 260;   // 河道刻蚀总深度上限
    /// 刻蚀后做几遍轻度平滑，把 1 格宽的槽 soften 成 V 形河谷（0 = 不平滑）。
    std::int32_t ChannelSmoothPasses = 2;

    /// 宏块抬升场低于这个值（cm）时认为是纯海域，直接返回全 0 残差，跳过迭代。
    std::int32_t OceanSkipUpliftCm = 40;

    // ---- S49d v8：去台地化的三个机制（默认全开；0 = 退回 v6 行为）----
    //
    /// 塌落（talus）松弛：迭代结束后把「超过塌落角」的局部坡度削平 —— 超陡格把多余
    /// 的岩屑搬到下坡邻格。这是「坡度 p99 落在 40–60°、没有 >75° 立壁」的保证：
    /// stream power 只按流量下切，山脊/峡谷壁会留下接近垂直的立壁（v6 的 p99 尾巴）。
    /// 只在坡度超过 TalusAngleDeg 的地方起作用，平缓山坡完全不受影响。
    std::int32_t TalusEnable = 1;
    std::int32_t TalusAngleDeg = 50;       // 塌落角（度）
    std::int32_t TalusStrengthQ16 = 49152; // 每遍搬运比例 0.75
    std::int32_t TalusPasses = 4;
    /// 显式河道刻蚀的洼地遮罩（cm）：填洼后比真实高程高出这个值的格子属于「被填平的
    /// 湖盆/洼地」，那里汇流面积巨大但没有真的河道 —— v6 在这些格子上整片下切，
    /// 于是 1 m 采样看到的是一个一个三角形深坑，而不是树枝状水系。v8 直接跳过它们。
    std::int32_t ChannelDepressionMaskCm = 60;
    /// 汇流栅格导出（1 = 存进 FErosionTile::FlowLogQ4，供 4 m 河道接口/排水图使用）。
    std::int32_t FlowExport = 1;
};

/// 一个宏块侵蚀结果里「采样区」的存储范围：
///   内部区（Interior）+ 两侧各 (FadeCells+1) 格，正好覆盖跨块淡化时需要的邻块区间。
struct FStoredLayout
{
    std::int32_t MacroCells = 0;   // 参与计算的整块边长（Interior + 2·Halo）
    std::int32_t StoredOrigin = 0; // 存储区在宏块网格里的起始格
    std::int32_t StoredCells = 0;  // 存储区边长
    std::int32_t InteriorOrigin = 0; // 内部区起始格（= HaloCells）
    std::int32_t InteriorCells = 0;
    std::int32_t FadeCells = 0;
    std::int32_t CellCm = 0;
    std::int32_t MacroSizeCm = 0;  // InteriorCells · CellCm
};

FStoredLayout MakeLayout(const FErosionParams& Params) noexcept;

/// 宏块侵蚀结果。内存：StoredCells² × 3 字节（默认 642² × 3 ≈ 1.2 MB）。
struct FErosionTile
{
    std::int32_t TileX = 0;
    std::int32_t TileY = 0;
    FStoredLayout Layout{};

    /// H_eroded − Uplift（cm，int16）。宏块外缘（光晕边）恒为 0。
    std::vector<std::int16_t> ResidualCm;
    /// 显式河道刻蚀深度（cm，0..255，0 = 不在河道里）。诊断/河网指标用。
    std::vector<std::uint8_t> ChannelCm;
    /// 侵蚀后地形的坡度（cm / 1 m 地块，0..65535）：中心差分，4 m 网格上的真实坡度，
    /// 群系权重（山体掩膜/岩石度）与 LOD 选点用它，避免每格再算一次梯度。
    std::vector<std::uint16_t> SlopeCmPerTile;
    /// S49d v8：4 m 汇流面积栅格（对数编码）。存的是 log2(汇流格数)·8，255 = 2^31.9；
    /// 0 = 没有汇流数据（宏块缺失 / 海域跳过 / FlowExport=0）；有数据的格子恒 >= 1。
/// 用一字节而不是 4 字节是内存考虑：
    /// 32 个宏块缓存 +0.6 MB/块；解码后的相对误差 ≤ 9%，足够「top 2% 是不是河道」的判定。
    std::vector<std::uint8_t> FlowLogQ4;

    std::int32_t MinResidualCm = 0;
    std::int32_t MaxResidualCm = 0;
    /// S49d v8：本块最大汇流面积（格；1 格 = 4 m × 4 m = 16 m²）。
    std::int32_t MaxFlowCells = 0;
    std::int32_t ChannelCells = 0;
    std::int32_t DepressionCells = 0; // 最终仍有明显洼地的格子（湖盆候选）
    std::int32_t Iterations = 0;
    bool bSkippedOcean = false;
    double BuildMilliseconds = 0.0;
};

/// 生成一块宏块。UpliftCm 是 MakeLayout().MacroCells² 的抬升场（cm，行主序）。
/// 返回 false 表示参数非法（尺寸不一致等），此时 Out 内容无意义。
bool BuildTile(const FErosionParams& Params, std::uint32_t Seed, std::int32_t TileX, std::int32_t TileY,
               const std::int32_t* UpliftCm, FErosionTile& Out);

/// 采样：世界 cm 坐标 → 残差（用 tile 自己的双线性插值；坐标必须在 tile 的存储区内，
/// 否则夹到边缘）。调用方负责选对 tile 并做跨块加权。
float SampleResidual(const FErosionTile& Tile, double WorldXcm, double WorldYcm) noexcept;

/// 采样：世界 cm 坐标 → 河道刻蚀深度（cm，双线性，0..255）。
float SampleChannel(const FErosionTile& Tile, double WorldXcm, double WorldYcm) noexcept;

/// 采样：世界 cm 坐标 → 侵蚀后坡度（cm / 1 m 地块，双线性）。
float SampleSlopeCmPerTile(const FErosionTile& Tile, double WorldXcm, double WorldYcm) noexcept;

/// S49d v8：采样 4 m 汇流面积（单位：格；1 格 = CellCm² = 16 m²）。双线性于对数编码，
/// 返回解码后的线性面积。海域/无数据返回 0。
///
/// 这是「按 4 m 判河道」的接口：采样侧用 A ≥ 阈值（例如 A ≥ 800 格 ≈ 1.3 万 m²）判干流，
/// 而不是从 1 m 高度图反推 D8（1 m 高度受 1 cm 量化与插值影响，反推出来的 D8 是碎屑）。
float SampleFlowAccumulation(const FErosionTile& Tile, double WorldXcm, double WorldYcm) noexcept;

/// S49d v8：log2 面积编码/解码（Q4 定点，8 步/倍频）。
std::uint8_t EncodeFlowLogQ4(double AreaCells) noexcept;
double DecodeFlowLogQ4(std::uint8_t Encoded) noexcept;

/// 采样：宏块内 4 m 网格上的残差梯度（cm/cm，中心差分，不跨块混合）。
void SampleResidualGradient(
    const FErosionTile& Tile, double WorldXcm, double WorldYcm, float& OutGx, float& OutGy) noexcept;

/// 世界坐标 → 宏块坐标（FloorDiv 语义，负坐标正确）。
std::int32_t TileIndexFromCm(double WorldCm, const FStoredLayout& Layout) noexcept;

/// 采样区内的局部格坐标（可为小数）。
void LocalGridPosition(double WorldXcm, double WorldYcm, std::int32_t TileX, std::int32_t TileY,
                       const FStoredLayout& Layout, double& OutGridX, double& OutGridY) noexcept;

} // namespace World::WorldGen::Erosion
