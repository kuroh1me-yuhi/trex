// world - AUR1 存档写入（S4）。
//
// SaveWriter::WriteFile：
//   1. 校验 SaveGame（调用 S3 SimWorld::ApplySnapshot 做一次完整快照校验）；
//   2. 把 S3 快照 + S2 区块差分 + 玩家/元数据序列化为块；
//   3. 原子写 tmp 并轮转三份备份（见 BackupRotation.h）。
//
// 写入的永远是 CurrentSaveVersion（当前 v2）；v1 只用于迁移测试/旧档读取。
// 本文件不 include 任何 Unreal 头文件。
#pragma once

#include "FactorySave/Core/SaveFormat.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "FactorySave/Core/FactorySaveApi.h"

namespace World::Save
{

class FACTORYSAVE_API SaveWriter
{
public:
    /// 序列化成完整文件字节；不接触文件系统。OutStats 可空。
    static bool Serialize(const SaveGame& Game,
                          const SaveWriteOptions& Options,
                          std::vector<std::uint8_t>& OutBytes,
                          std::string* OutError = nullptr,
                          SaveIoResult* OutStats = nullptr);

    /// 校验 SaveGame 是否可以写出；成功返回 true，失败写英文错误。
    static bool Validate(const SaveGame& Game, std::string* OutError = nullptr);

    /// 原子写主文件并按选项轮转备份。返回统计与错误（bOk 为 false 时 Error 非空）。
    static SaveIoResult WriteFile(const std::filesystem::path& Path,
                                  const SaveGame& Game,
                                  const SaveWriteOptions& Options = SaveWriteOptions{});
};

} // namespace World::Save
