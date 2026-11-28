// world - 太空 Phase 2 预写：演示场景 + 小行星采矿结算（S23）。
//
// 这两块是「地面 → 轨道」流程的可复现骨架：
//   - `BuildSpaceDemoScene`：确定性搭出 6 个节点 + 3 条链接（发射场/轨道核心/
//     太阳能卫星/无人机港/小行星/重启阵列），供 HUD、命令、测试、截图共用；
//   - `MineAsteroid`：宿主侧的小行星矿机结算（每 tick 扣电、产矿、写进小行星节点），
//     产出不凭空增加：电力与库存都有上限，断电/满仓就停。
//
// 所有物品 Id 都由宿主注入（本层不 include S1 数据表）；不 include 任何 UE 头。
#pragma once

#include "FactoryGame/Core/Space/SpaceWorld.h"

#include <cstdint>

namespace World::Space
{

/// 演示场景需要的物品 Id（Invalid 表示该项不参与：例如测试可不要求燃料）。
/// 火箭燃料不在这里：它属于世界规则，从 `SpaceWorld::Config().RocketFuelItem` 读。
struct SpaceSceneConfig
{
    std::uint16_t FrameItem = InvalidSpaceItemId;

    /// 发射台初始燃料（有 RocketFuelItem 时生效）。
    std::int32_t InitialFuel = 20;
    /// 重启阵列初始巨构件（有 FrameItem 时生效）。
    std::int32_t InitialFrames = 30;

    /// 发射台 → 轨道核心 的链接参数：capacity / travel ticks（60 tick = 6 s @10 Hz）。
    std::uint16_t LaunchCapacity = 200;
    std::uint16_t LaunchTravelTicks = 60;
    /// 无人机港 → 轨道核心 的链接参数。
    std::uint16_t DroneCapacity = 20;
    std::uint16_t DroneTravelTicks = 10;

    /// 发射台/无人机港/小行星的电力缓冲容量；太阳能卫星按 6 块板、轨道 3 发电。
    std::int32_t NodePowerCapacity = 1000;
    std::int32_t SolarPowerCapacity = 5000;
    std::uint16_t SolarPanels = 6;
    std::uint16_t SolarOrbit = 3;
};

/// 固定 Id 顺序：0 发射场 / 1 轨道核心 / 2 太阳能卫星 / 3 无人机港 / 4 小行星 / 5 重启阵列。
struct SpaceDemoScene
{
    bool bValid = false;
    SpaceNodeId LaunchSite = InvalidSpaceNodeId;
    SpaceNodeId OrbitCore = InvalidSpaceNodeId;
    SpaceNodeId Solar = InvalidSpaceNodeId;
    SpaceNodeId DronePort = InvalidSpaceNodeId;
    SpaceNodeId Asteroid = InvalidSpaceNodeId;
    SpaceNodeId Megastructure = InvalidSpaceNodeId;
};

/// 清空并搭建演示场景；失败返回 false 并写 OutError（英文）。
/// 内部会跑 3 个 tick（节点 / 链接 / 电力），因此 TicketCount 会变成 3。
bool BuildSpaceDemoScene(SpaceWorld& World, const SpaceSceneConfig& Config,
                         SpaceDemoScene& OutScene, const char** OutError = nullptr);

struct AsteroidMiningConfig
{
    std::uint16_t PrimaryItem = InvalidSpaceItemId;   // 例：titanium_ore
    std::uint16_t SecondaryItem = InvalidSpaceItemId; // 例：rare_ore
    std::int32_t PowerPerTick = 5;
    std::int32_t PrimaryPerTick = 4;
    /// 每 N tick 额外产出 1 件副产物（0 = 不产）。
    std::int32_t SecondaryEveryTicks = 5;
    std::int32_t MaxTicks = 300;
};

struct AsteroidMiningReport
{
    bool bOk = false;
    const char* Error = "";
    SpaceNodeId Node = InvalidSpaceNodeId;
    std::int32_t Ticks = 0;
    std::int32_t PrimaryProduced = 0;
    std::int32_t SecondaryProduced = 0;
    std::int32_t PowerConsumed = 0;
    std::int32_t PrimaryStored = 0;
    std::int32_t SecondaryStored = 0;
    std::int32_t PowerRemaining = 0;
    /// 停止原因：""（跑满）/ "no_power" / "storage_full"。
    const char* StopReason = "";
    std::uint64_t ChecksumBefore = 0;
    std::uint64_t ChecksumAfter = 0;
};

/// 小行星采矿：每个 tick 扣 PowerPerTick 电、产 PrimaryPerTick 主产物；
/// 每 SecondaryEveryTicks 个 tick 额外产 1 件副产物。每个结算 tick 也推进 `SpaceWorld::Tick`。
AsteroidMiningReport MineAsteroid(SpaceWorld& World, SpaceNodeId Asteroid,
                                  const AsteroidMiningConfig& Config);

} // namespace World::Space
