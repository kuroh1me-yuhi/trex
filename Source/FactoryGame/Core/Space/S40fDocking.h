// world - S40f：入轨与平台对接的停靠状态（复用 S23 的 SpaceWorld 存档字段）。
//
// 设计约束（见 game/20 与 S40f 任务书）：
//   - **不新造存档字段、不升存档版本**：S23 的 `SpaceNode` 已经有
//     `Progress / ProgressTarget / bCompleted` 三个通用字段。它们只在
//     `RestartArray`（巨构）上被 `TickMegastructure` 使用；空间站核心
//     `OrbitCore` 上的这三格在 S23 里始终是闲置的（AddNode 会把非巨构节点的
//     ProgressTarget 清成 0）。
//   - S40f 把 **OrbitCore 节点当成「太空作业平台」的驻留点**，用它的
//     ProgressTarget=4 表示「对接阶段有 4 格」，Progress 表示当前是第几格：
//       0 Idle（未开始）→ 1 Approach（末级接近）→ 2 Attitude（RCS 姿态微调）
//       → 3 Contact（捕获环接触）→ 4 Locked（锁定，bCompleted=true）。
//   - 写入走 S23 的公开接口 `SpaceWorld::Snapshot()` + `ApplySnapshot()`，
//     因此 v4 存档块（Space 块）无需改格式，S23 的 HUD / `world.spacesave`
//     直接就能把停靠状态一起读出来。
//   - 本文件是纯 C++（不 include 任何 Unreal 头），所以 ctest 的
//     `s40f_test.cpp` 与 UE 侧命令走的是**同一份**代码。
//
// 为什么选 OrbitCore 而不是新增 NodeKind：
//   - 新增 kind 会让旧 v4 存档的 `Kind < NodeKindCount` 校验失效，必须升到
//     存档 v5 并写迁移；而 S40f 只需要「平台 + 对接阶段」，OrbitCore 的
//     三格进度字段正好空闲，复用它们不改变任何既有校验规则。
#pragma once

#include "FactoryGame/Core/Space/SpaceWorld.h"

#include <cstdint>

namespace World::Space::S40f
{

/// 对接阶段总数 = 4（Idle 是「未开始」，不计入进度）。
inline constexpr std::int32_t DockingProgressTarget = 4;

/// 对接阶段。数值与写入 `SpaceNode::Progress` 的值相同。
enum class DockingPhase : std::uint8_t
{
    Idle = 0,
    Approach = 1,
    Attitude = 2,
    Contact = 3,
    Locked = 4,
};

inline constexpr std::uint8_t DockingPhaseCount = 5;

[[nodiscard]] const char* DockingPhaseKey(DockingPhase Phase) noexcept;

/// 该节点是否被 S40f 标记为「对接平台」（ProgressTarget == 4）。
[[nodiscard]] bool IsDockingNode(const SpaceNode& Node) noexcept;

/// 读回对接阶段。节点不存在、或不是 S40f 标记的节点时返回 Idle。
/// `OutError` 只在节点不存在时写入；不是对接节点属于「未开始」，不算错误。
[[nodiscard]] DockingPhase GetDockingPhase(const SpaceWorld& World, SpaceNodeId Node,
                                           const char** OutError = nullptr) noexcept;

/// 写入对接阶段（幂等）。校验通过 `ApplySnapshot` 全量执行：
///   - 节点必须存在且 Kind == OrbitCore（平台驻留点）；
///   - 写入后 ProgressTarget=4，Progress=阶段值，bCompleted=(Locked)。
/// 失败时 **不修改** SpaceWorld，并写入稳定英文错误串。
/// 注意：与 S23 的 ApplySnapshot 一样，这会把待执行命令队列清空；只在
/// 没有排队命令的时候调用（命令层在 docking tick 之后调用，满足该条件）。
[[nodiscard]] bool SetDockingPhase(SpaceWorld& World, SpaceNodeId Node, DockingPhase Phase,
                                   const char** OutError = nullptr) noexcept;

/// 一个便于日志/命令输出的只读快照。
struct DockingStatus
{
    SpaceNodeId Node = InvalidSpaceNodeId;
    DockingPhase Phase = DockingPhase::Idle;
    std::int32_t Progress = 0;
    std::int32_t ProgressTarget = 0;
    bool bCompleted = false;
    bool bDockingNode = false;
};

[[nodiscard]] DockingStatus ReadDockingStatus(const SpaceWorld& World, SpaceNodeId Node) noexcept;

} // namespace World::Space::S40f
