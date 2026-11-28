// world - S12 T2 产线闭环演示（引擎无关，`world.t2demo` / CTest 共用）。
//
// 一条固定布局的闭环：
//   钢锭 + 煤 → 精炼厂（150% 速度）→ 精炼钢板
//   → 管道 → 分流器（1 进 3 出，轮询）→ 两台组装机 II（200% 速度）
//      → 电动机量产 / 电路量产（先进电路）
//   → 两条输出管道 → 合流器（3 进 1 出，公平轮询）→ 箱子
//   分流器第三个出口把多余的钢板送进侧箱（证明 1→3 的第三个出口真的在工作）。
//
// 布局固定、喂料固定、10 Hz 固定步；同种子 + 同 tick = 逐位相同的产出与校验和。
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactoryGame/Core/S7/Inventory.h"
#include "FactoryGame/Core/S7/OreField.h"
#include "FactorySim/Core/Sim/SimWorld.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <cstdint>
#include <string>
#include <vector>

namespace World::Game
{

struct FT2DemoConfig
{
    std::int32_t MaxTicks = 1600;
    /// 截图/调试用：只跑到 MaxTicks 就停，跳过产出断言（布局与喂料仍完全一致）。
    bool bVisualOnly = false;
    /// 不指定时按地形寻找一块全陆地矩形（相对布局不变，只是整体平移）。
    bool bUseFixedOrigin = false;
    std::int32_t OriginX = 0;
    std::int32_t OriginY = 0;
    /// S13.3 控制实验：true = 用旧传送带布局（物流模型对照组），false = 管道（默认）。
    /// 两种模式的机器侧产出必须完全一致，只有校验和/物流模型不同。
    bool bLegacyBelts = false;
};

struct FT2DemoReport
{
    bool bOk = false;
    std::string Error;
    std::vector<std::string> Log;

    std::int32_t OriginX = 0;
    std::int32_t OriginY = 0;
    std::int32_t Ticks = 0;

    std::int32_t RefinedSteelPlates = 0; // 精炼厂产出的钢板总数
    std::int32_t OverflowSteelPlates = 0; // 分流器第三出口（侧箱）里的钢板
    std::int32_t ElectricMotors = 0;      // 合流后箱里的电动机
    std::int32_t AdvancedCircuits = 0;    // 合流后箱里的先进电路
    std::int32_t ItemsProduced = 0;       // SimStats.ItemsProduced（钢板 + 电机 + 电路）
    std::int32_t BuildRejected = 0;
    bool bLegacyBelts = false; // 本次跑的是传送带对照组
    std::uint64_t Checksum = 0;

    // 布局锚点（截图命令用）
    std::int32_t SplitterX = 0;
    std::int32_t SplitterY = 0;
    std::int32_t MergerX = 0;
    std::int32_t MergerY = 0;
};

/// 跑 T2 产线演示。World/Terrain 必须是同一个新种子（调用方负责 Reset）。
FT2DemoReport RunT2Demo(Sim::SimWorld& World, const WorldGen::TerrainGenerator& Terrain,
                        FInventory& Inventory, FOreField& Ore, const FT2DemoConfig& Config);

} // namespace World::Game
