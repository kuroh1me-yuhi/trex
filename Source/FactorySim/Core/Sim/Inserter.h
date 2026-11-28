// world - 机械臂（S3，引擎无关）。
//
// 规则：
//   - 机械臂是 Kind == Inserter 的 Machine（1×1），自身占一格，耗电 5 kW；
//   - 朝向 Rotation 决定取放方向：目标 = 本格 + 方向，源 = 本格 - 方向（伸手 1 格）；
//   - 固定 0.5 s 一个动作（Data InserterTicksPerSwing = 5 tick）：
//       Phase 0 待取 → 抓到 1 件后 Phase 1 送向目标（5 tick）→ 放入成功 Phase 2 空手返回（5 tick）→ Phase 0；
//     所以满速吞吐是 1 件/秒（一取一放共 10 tick）；
//   - 源/目标可以是：传送带（带头取 / 带尾放）、箱子、机器输入/输出、发电机燃料口、研究所研究包口；
//   - 没有电（SupplyPercent == 0）时冻结在当前相位，手里的东西不会掉。
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include <cstdint>

#include "FactorySim/Core/FactorySimApi.h"

namespace World::Sim
{

/// 机械臂朝向 → 地块增量（0=N(+Y) 1=E(+X) 2=S(-Y) 3=W(-X)）。
FACTORYSIM_API void InserterDirectionDelta(std::uint8_t Rotation, std::int32_t& OutDeltaX,
                            std::int32_t& OutDeltaY) noexcept;

} // namespace World::Sim
