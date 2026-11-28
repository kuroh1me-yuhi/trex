// world - 太空 Phase 2 预写：SpaceWorld ↔ S4 存档 v4 的 Space 块桥接（S23）。
//
// 为什么单独一层：
//   - `FactorySave` 是底层模块，不能依赖 `FactoryGame`（会形成模块循环），
//     所以 `SaveFormat.h` 里的 `SpaceSave/SpaceNodeSave/SpaceLinkSave` 只放值字段；
//   - `FactoryGame` 同时依赖 FactorySave 与 FactorySim，可以在这里做双向转换；
//   - 转换保持「逐字段、无浮点、无随机」：同一 SpaceWorld 两次写出必须逐字节相同。
//
// 本文件不 include 任何 Unreal 头（只 include 两个 Core 头）。
#pragma once

#include "FactoryGame/Core/Space/SpaceWorld.h"
#include "FactorySave/Core/SaveFormat.h"

namespace World::Space
{

/// SpaceWorld → 存档块。读取世界，不修改它。
[[nodiscard]] World::Save::SpaceSave BuildSpaceSave(const SpaceWorld& World);

/// 存档块 → SpaceWorld（走 `SpaceWorld::ApplySnapshot` 的全部校验）。
/// 失败时返回 false 且不改动 World；`OutError` 为稳定英文串。
bool ApplySpaceSave(SpaceWorld& World, const World::Save::SpaceSave& Save,
                    const char** OutError = nullptr);

} // namespace World::Space
