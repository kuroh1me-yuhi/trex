// world - 太空 Phase 2 预写：轨道视图的只读数据模型（S23）。
//
// 这一层把 `SpaceWorld` 的实时状态整理成「HUD 要显示的字段」：
//   节点列表（名称/类型/电力/状态）、链路、在飞航班进度、飞船/货物。
// HUD（UE Slate）只读本模型，不写 SpaceWorld；纯 C++，可被 simtests 直接断言。
//
// 本文件不 include 任何 Unreal 头，也不 include S1 数据表（物品名由 HUD 侧查表）。
#pragma once

#include "FactoryGame/Core/Space/SpaceWorld.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace World::Space
{

/// 节点状态（HUD 文案由表现层按 Key 本地化）。
enum class SpaceNodeStatus : std::uint8_t
{
    Online = 0, // 有电/正常运行
    NoPower = 1,
    Busy = 2,          // 本节点的链接上有航班
    StorageFull = 3,   // 4 种物品满且全在上限
    Completed = 4,     // 巨构完成
    NoPowerSource = 5, // 无电且不是被动节点（预留）
};

[[nodiscard]] const char* SpaceNodeStatusKey(SpaceNodeStatus Status) noexcept;

struct SpaceHudNode
{
    SpaceNodeId Id = InvalidSpaceNodeId;
    NodeKind Kind = NodeKind::OrbitCore;
    const char* KindKey = "orbit_core";
    const char* StatusKey = "online";

    std::int32_t X = 0;
    std::int32_t Y = 0;
    std::int32_t PowerStored = 0;
    std::int32_t PowerCapacity = 0;
    /// 0..100（容量为 0 时按 0）。
    std::int32_t PowerPercent = 0;

    std::uint8_t StorageCount = 0;
    std::array<ItemStack, MaxNodeStorageTypes> Storage{};
    std::int32_t ItemTotal = 0;

    std::int32_t Progress = 0;
    std::int32_t ProgressTarget = 0;
    std::int32_t ProgressPercent = 0;

    /// 供 HUD 直接显示的稳定短标签，例如 "launch_site #0"。
    char Label[40] = {};
};

struct SpaceHudFlight
{
    SpaceLinkId LinkId = InvalidSpaceLinkId;
    SpaceNodeId From = InvalidSpaceNodeId;
    SpaceNodeId To = InvalidSpaceNodeId;
    std::uint16_t CargoItem = InvalidSpaceItemId;
    std::uint16_t CargoCount = 0;
    std::uint16_t Progress = 0;
    std::uint16_t TravelTicks = 0;
    /// 0..100（TravelTicks 为 0 时按 0）。
    std::int32_t ProgressPercent = 0;
};

/// 一条链路（含空闲的）：HUD 用来画线，测试用来断言拓扑。
struct SpaceHudLinkView
{
    SpaceLinkId Id = InvalidSpaceLinkId;
    SpaceNodeId From = InvalidSpaceNodeId;
    SpaceNodeId To = InvalidSpaceNodeId;
    std::uint16_t Capacity = 0;
    std::uint16_t TravelTicks = 0;
    std::uint16_t Progress = 0;
    bool bInFlight = false;
};

struct SpaceHudModel
{
    std::uint64_t Tick = 0;
    std::uint64_t Checksum = 0;
    std::vector<SpaceHudNode> Nodes;
    std::vector<SpaceHudLinkView> Links;
    std::vector<SpaceHudFlight> Flights; // 只在飞航班（飞船/货物）
    std::uint32_t LinkCount = 0;
    std::int32_t TotalPowerStored = 0;
    std::int32_t TotalPowerCapacity = 0;
    std::int32_t TotalStoredItems = 0;
    /// 所有节点里最高的巨构进度百分比（没有巨构时 0）。
    std::int32_t MegastructurePercent = 0;
};

/// 从实时世界构建 HUD 模型。纯读取，不修改 World。
[[nodiscard]] SpaceHudModel BuildSpaceHudModel(const SpaceWorld& World);

/// 模型 → 多行 ASCII 文本（无头验收/日志/测试用）：
///   [orbit] tick=... nodes=... links=... flights=... checksum=...
///   node #0 launch_site power=1000/1000 (100%) status=busy items=0
///     - iron_ore x100
///   flight #0 launch_site#0 -> orbit_core#1 iron_ore x100 40% (4/10)
[[nodiscard]] std::string FormatSpaceHudModel(const SpaceHudModel& Model);

/// 单行状态摘要（`world.orbit` 的一行日志）。
[[nodiscard]] std::string FormatSpaceHudSummary(const SpaceHudModel& Model);

} // namespace World::Space
