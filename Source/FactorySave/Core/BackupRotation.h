// world - 存档原子写与三份备份轮转（S4）。
//
// 写主文件的顺序：
//   1. 字节先写到 <main>.tmp 并 flush/fsync；
//   2. 旧主文件（如果存在且验证通过）轮转：main → bak1，bak1 → bak2，bak2 → bak3；
//   3. tmp 原子替换 main（Windows 用 MoveFileExW(REPLACE_EXISTING|WRITE_THROUGH)）。
//
// 任何一步失败都不会用半个文件覆盖主文件；最坏情况下主文件已被轮转成 bak1，
// 读档的 SaveReader::LoadWithBackup 会按 main → bak1 → bak2 → bak3 顺序回退。
//
// 本文件不 include 任何 Unreal 头文件；Windows API 只用文件系统原语。
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace World::Save
{

inline constexpr std::uint32_t DefaultBackupCount = 3;

/// 验证回调（通常是 SaveReader::VerifyFile）：返回 false 时本轮不轮转，保留旧备份。
using BackupVerifyFn = bool (*)(const std::filesystem::path& Path, std::string* OutError);

struct BackupRotationOptions
{
    std::uint32_t BackupCount = DefaultBackupCount;
    bool bRotate = true;
    bool bVerifyBeforeRotate = true;
};

struct BackupRotationResult
{
    std::uint32_t Rotated = 0;
    bool bSkippedRotation = false;
    bool bExistingVerified = false;
};

/// main.aur1 → main.aur1.bak1 / .bak2 / .bak3
std::filesystem::path BackupPath(const std::filesystem::path& MainPath, std::uint32_t Index);

/// 读档候选顺序：主文件、bak1、bak2、bak3。
std::vector<std::filesystem::path> BackupCandidates(const std::filesystem::path& MainPath);

/// 原子替换单个文件（TempPath 必须已存在）。Windows 上覆盖已有目标。
bool AtomicReplaceFile(const std::filesystem::path& TempPath,
                       const std::filesystem::path& DestPath,
                       std::string* OutError = nullptr);

/// 写字节 +（可选）轮转旧主文件 + 原子替换。
bool WriteFileWithRotation(const std::filesystem::path& MainPath,
                           std::span<const std::uint8_t> Bytes,
                           const BackupRotationOptions& Options,
                           BackupVerifyFn Verify,
                           BackupRotationResult* OutResult = nullptr,
                           std::string* OutError = nullptr);

} // namespace World::Save
