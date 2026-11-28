// world - AUR1 存档版本迁移（S4；S13.3 扩到 v3；S23 扩到 v4）。
//
// 策略：只允许向上逐级迁移。当前写出的版本是 v4；v1 是 S4 之前的原型格式，v2 是
// S4–S12（只有 Belt 块），v3 是 S13.3–S21（管道）。读档时在内存中升级到 v4，不重写原文件。
//
// v1 → v2 的差异（也是本文件的迁移内容）：
//   1. 文件头：v1 没有 SimApiVersion / WorldGenVersion / SaveFlags；迁移填 SimApiVersion=1、
//      WorldGenVersion=0（未知，区块差分按旧生成算法，S5 需要时重建地形）；
//   2. 世界块：v1 没有 CommandsApplied / CommandsRejected，迁移补 0；
//   3. 机器记录：v1 没有 SwingProgress / FuelActive，迁移补 0（下一 tick 会重新计算燃料）；
//   4. 玩家记录：v1 没有 Health / Power / 子格坐标 / 朝向 / Flags，
//      迁移按新档默认值补：生命 3、电量 100、其余 0；
//   5. 区块：v1 存完整 64×64 地块数组，v2 存 TileDiff 的 RLE；读档时已转成 TileDiff。
//
// v2 → v3 的差异（S13.3）：
//   1. 新增 PipeNetwork 块；World 块多一个 PipeTransfers 统计；SimApiVersion 1 → 2；
//   2. 旧 Belt 块里的每一格按 tier 映射成等效管道节点（pipe_t1/2/3，方向/件数保留），
//      然后清空 Belt 数组——运行期不再有传送带实体。
//
// v3 → v4 的差异（S23）：
//   1. 新增 Space 块（太空节点/链接/航班进度/库存/巨构进度）；
//   2. 迁移占位：v3 旧档没有太空内容，读入后太空层为空（API 版本 0），
//      由 S23.2 接真实太空存档时再决定是否补默认场景。
//
// WriteLegacyV1File 只用于回归测试/迁移工具，不用于正常存档。
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySave/Core/SaveFormat.h"

#include <cstdint>
#include <filesystem>
#include <string>

namespace World::Save::Migration
{

/// 从 FromVersion 升级到 ToVersion；From > To 返回 false（不支持降级）。
bool Migrate(SaveGame& Game, std::uint16_t FromVersion, std::uint16_t ToVersion,
             std::string* OutError = nullptr);

/// v1 → v2 的内存迁移。成功时 Game.Info.bMigrated = true。
bool UpgradeV1ToV2(SaveGame& Game, std::string* OutError = nullptr);

/// v2 → v3 的内存迁移（S13.3）：旧 Belt 块按 tier 映射成等效管道，SimApiVersion 升 2。
bool UpgradeV2ToV3(SaveGame& Game, std::string* OutError = nullptr);

/// v3 → v4 的内存迁移（S23）：只推进版本并把太空层留空（迁移占位）。
bool UpgradeV3ToV4(SaveGame& Game, std::string* OutError = nullptr);

/// v4 → v5 的内存迁移（C1 地形可编辑）：只推进版本，地形编辑层保持为空
/// （「旧档没有地形编辑」是正确语义，不是数据丢失）。
bool UpgradeV4ToV5(SaveGame& Game, std::string* OutError = nullptr);

/// 把当前 SaveGame 写成 v1 格式（无数据字典、直接 S1 ID、完整区块数组、旧玩家/机器记录）。
/// 仅用于迁移回归测试；要求当前 DataSchemaVersion == 1。
bool WriteLegacyV1File(const std::filesystem::path& Path, const SaveGame& Game,
                       std::string* OutError = nullptr);

const char* VersionDescription(std::uint16_t Version) noexcept;

} // namespace World::Save::Migration
