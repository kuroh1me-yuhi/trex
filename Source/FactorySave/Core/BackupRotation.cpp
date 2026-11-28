// world - 存档原子写与备份轮转实现（S4）
#include "FactorySave/Core/BackupRotation.h"

#include "FactorySave/Core/SaveFormat.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace World::Save
{

namespace
{

void SetBackupError(std::string* OutError, std::string Message)
{
    if (OutError != nullptr)
    {
        *OutError = std::move(Message);
    }
}

bool WriteBytesToFile(const std::filesystem::path& Path, std::span<const std::uint8_t> Bytes,
                      std::string* OutError)
{
#ifdef _WIN32
    std::FILE* File = _wfopen(Path.wstring().c_str(), L"wb");
#else
    std::FILE* File = std::fopen(Path.string().c_str(), "wb");
#endif
    if (File == nullptr)
    {
        SetBackupError(OutError, "cannot open temp save for write: " + std::string(std::strerror(errno)));
        return false;
    }

    bool bOk = true;
    if (!Bytes.empty())
    {
        const std::size_t Written = std::fwrite(Bytes.data(), 1, Bytes.size(), File);
        if (Written != Bytes.size())
        {
            SetBackupError(OutError, "short write to temp save");
            bOk = false;
        }
    }
    if (bOk && std::fflush(File) != 0)
    {
        SetBackupError(OutError, "flush failed for temp save");
        bOk = false;
    }
    if (bOk)
    {
#ifdef _WIN32
        if (_commit(_fileno(File)) != 0)
        {
            SetBackupError(OutError, "commit failed for temp save");
            bOk = false;
        }
#else
        if (fsync(fileno(File)) != 0)
        {
            SetBackupError(OutError, "fsync failed for temp save");
            bOk = false;
        }
#endif
    }
    if (std::fclose(File) != 0 && bOk)
    {
        SetBackupError(OutError, "close failed for temp save");
        bOk = false;
    }
    return bOk;
}

bool RenameFile(const std::filesystem::path& From, const std::filesystem::path& To,
                std::string* OutError)
{
    std::error_code Error;
    std::filesystem::rename(From, To, Error);
    if (Error)
    {
        SetBackupError(OutError, "rename failed: " + From.string() + " -> " + To.string() + ": " +
                               Error.message());
        return false;
    }
    return true;
}

bool RemoveFileIfExists(const std::filesystem::path& Path, std::string* OutError)
{
    std::error_code Error;
    const bool bRemoved = std::filesystem::remove(Path, Error);
    if (Error)
    {
        SetBackupError(OutError, "remove failed: " + Path.string() + ": " + Error.message());
        return false;
    }
    if (!bRemoved)
    {
        std::error_code ExistsError;
        const bool bExists = std::filesystem::exists(Path, ExistsError);
        if (ExistsError)
        {
            SetBackupError(OutError, "cannot inspect file after remove: " + ExistsError.message());
            return false;
        }
        if (bExists)
        {
            SetBackupError(OutError, "remove failed: " + Path.string());
            return false;
        }
    }
    return true;
}

/// ?main 轮转?bak1..bakN：先腾空 bakN，再逐个后移，最?main ?bak1
bool RotateBackups(const std::filesystem::path& MainPath, std::uint32_t BackupCount,
                   BackupRotationResult& Result, std::string* OutError)
{
    if (BackupCount == 0)
    {
        return true;
    }

    if (!RemoveFileIfExists(BackupPath(MainPath, BackupCount), OutError))
    {
        return false;
    }

    for (std::uint32_t Index = BackupCount; Index > 1; --Index)
    {
        const std::filesystem::path From = BackupPath(MainPath, Index - 1);
        const std::filesystem::path To = BackupPath(MainPath, Index);
        std::error_code Error;
        const bool bExists = std::filesystem::exists(From, Error);
        if (Error)
        {
            SetBackupError(OutError, "cannot inspect backup: " + From.string() + ": " + Error.message());
            return false;
        }
        if (!bExists)
        {
            continue;
        }
        if (!RenameFile(From, To, OutError))
        {
            return false;
        }
        ++Result.Rotated;
    }

    // Count == 1 时没有后移步骤，先删掉旧 bak1，避?Windows ?rename 不覆盖目标
if (BackupCount == 1 && !RemoveFileIfExists(BackupPath(MainPath, 1), OutError))
    {
        return false;
    }

    std::error_code Error;
    if (!std::filesystem::exists(MainPath, Error))
    {
        return true;
    }
    if (Error)
    {
        SetBackupError(OutError, "cannot inspect main save: " + Error.message());
        return false;
    }
    if (!RenameFile(MainPath, BackupPath(MainPath, 1), OutError))
    {
        return false;
    }
    ++Result.Rotated;
    return true;
}

} // namespace

std::filesystem::path BackupPath(const std::filesystem::path& MainPath, std::uint32_t Index)
{
    std::filesystem::path Result = MainPath;
    Result += ".bak" + std::to_string(Index);
    return Result;
}

std::vector<std::filesystem::path> BackupCandidates(const std::filesystem::path& MainPath)
{
    std::vector<std::filesystem::path> Candidates;
    Candidates.reserve(DefaultBackupCount + 1u);
    Candidates.push_back(MainPath);
    for (std::uint32_t Index = 1; Index <= DefaultBackupCount; ++Index)
    {
        Candidates.push_back(BackupPath(MainPath, Index));
    }
    return Candidates;
}

bool AtomicReplaceFile(const std::filesystem::path& TempPath,
                       const std::filesystem::path& DestPath,
                       std::string* OutError)
{
    if (!std::filesystem::exists(TempPath))
    {
        SetBackupError(OutError, "atomic replace source does not exist: " + TempPath.string());
        return false;
    }

#ifdef _WIN32
    if (MoveFileExW(TempPath.wstring().c_str(), DestPath.wstring().c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0)
    {
        SetBackupError(OutError, "MoveFileEx failed with error " +
                               std::to_string(static_cast<unsigned long>(GetLastError())));
        return false;
    }
    return true;
#else
    std::error_code Error;
    std::filesystem::rename(TempPath, DestPath, Error);
    if (Error)
    {
        SetBackupError(OutError, "atomic rename failed: " + Error.message());
        return false;
    }
    return true;
#endif
}

bool WriteFileWithRotation(const std::filesystem::path& MainPath,
                           std::span<const std::uint8_t> Bytes,
                           const BackupRotationOptions& Options,
                           BackupVerifyFn Verify,
                           BackupRotationResult* OutResult,
                           std::string* OutError)
{
    BackupRotationResult Result;

    if (MainPath.empty())
    {
        SetBackupError(OutError, "save path is empty");
        return false;
    }
    if (Bytes.empty())
    {
        SetBackupError(OutError, "refusing to write an empty save file");
        return false;
    }
    if (Bytes.size() > MaxSaveFileBytes)
    {
        SetBackupError(OutError, "save file exceeds maximum size");
        return false;
    }
    if (Options.BackupCount > DefaultBackupCount)
    {
        SetBackupError(OutError, "only up to 3 automatic backups are supported");
        return false;
    }

    std::error_code Error;
    const std::filesystem::path Parent = MainPath.parent_path();
    if (!Parent.empty())
    {
        std::filesystem::create_directories(Parent, Error);
        if (Error)
        {
            SetBackupError(OutError, "cannot create save directory: " + Error.message());
            return false;
        }
    }

    if (std::filesystem::exists(MainPath, Error) && !std::filesystem::is_regular_file(MainPath, Error))
    {
        SetBackupError(OutError, "save path exists but is not a regular file: " + MainPath.string());
        return false;
    }

    std::filesystem::path TempPath = MainPath;
    TempPath += ".tmp";
    if (!RemoveFileIfExists(TempPath, OutError))
    {
        return false;
    }

    if (!WriteBytesToFile(TempPath, Bytes, OutError))
    {
        std::error_code Ignored;
        std::filesystem::remove(TempPath, Ignored);
        return false;
    }

    if (Options.bRotate && Options.BackupCount > 0 && std::filesystem::exists(MainPath, Error))
    {
        if (Error)
        {
            SetBackupError(OutError, "cannot inspect main save: " + Error.message());
            std::error_code Ignored;
            std::filesystem::remove(TempPath, Ignored);
            return false;
        }

        bool bSkip = false;
        if (Options.bVerifyBeforeRotate && Verify != nullptr)
        {
            std::string VerifyError;
            Result.bExistingVerified = Verify(MainPath, &VerifyError);
            if (!Result.bExistingVerified)
            {
                Result.bSkippedRotation = true;
                bSkip = true;
            }
        }

        if (!bSkip && !RotateBackups(MainPath, Options.BackupCount, Result, OutError))
        {
            std::error_code Ignored;
            std::filesystem::remove(TempPath, Ignored);
            return false;
        }
    }

    if (!AtomicReplaceFile(TempPath, MainPath, OutError))
    {
        // 如果主文件已经轮转成 bak1，而替换失败，尽量把它恢复回来
const std::filesystem::path FirstBackup = BackupPath(MainPath, 1);
        std::error_code ExistsError;
        if (!std::filesystem::exists(MainPath, ExistsError) &&
            std::filesystem::exists(FirstBackup, ExistsError))
        {
            std::string IgnoredError;
            RenameFile(FirstBackup, MainPath, &IgnoredError);
        }
        std::error_code Ignored;
        std::filesystem::remove(TempPath, Ignored);
        return false;
    }

    if (OutResult != nullptr)
    {
        *OutResult = Result;
    }
    return true;
}

} // namespace World::Save
