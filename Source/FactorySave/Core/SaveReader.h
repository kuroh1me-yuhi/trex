// world - AUR1 存档读取（S4）。
//
// LoadFile：
//   读字节 → 校验头/块 CRC → 解析块 →（v1 时）向上迁移 → 用 S3 ApplySnapshot 验证
//   → 返回 SaveGame。
// LoadWithBackup：
//   主文件 → bak1 → bak2 → bak3 依次尝试；任何一份通过就返回，并报告用了哪一份。
//   主文件 CRC 损坏不会崩溃，也不会把坏内容交给调用者。
//
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySave/Core/SaveFormat.h"

#include <cstdint>
#include <filesystem>
#include <string>

#include "FactorySave/Core/FactorySaveApi.h"

namespace World::Save
{

class FACTORYSAVE_API SaveReader
{
public:
    /// 读取并解析一个存档；失败不修改 OutGame，错误写 OutError。
    /// OutReport 可空；成功时包含源版本/文件大小/块统计。
    static bool LoadFile(const std::filesystem::path& Path,
                         SaveGame& OutGame,
                         std::string* OutError = nullptr,
                         SaveLoadReport* OutReport = nullptr);

    /// 按 main → bak1 → bak2 → bak3 顺序回退。报告里 bUsedBackup/BackupIndex 说明来源。
    static bool LoadWithBackup(const std::filesystem::path& MainPath,
                               SaveGame& OutGame,
                               SaveLoadReport* OutReport = nullptr);

    /// 只读文件头（不解析块），给 UI/列表用。
    static bool ReadHeader(const std::filesystem::path& Path,
                           SaveFileInfo& OutInfo,
                           std::string* OutError = nullptr);

    /// 校验 magic/版本/每块 CRC/End/尾部（不做语义解析），供写档前轮转判断旧文件是否完好。
    static bool VerifyFile(const std::filesystem::path& Path, std::string* OutError = nullptr);
};

} // namespace World::Save
