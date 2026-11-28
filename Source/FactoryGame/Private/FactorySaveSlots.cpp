// world - S13.2 暂停菜单存档/读档：槽位扫描实现。
//
// 只读：文件是否存在 / 文件头（tick/时长/大小）/ 每块 CRC；写盘读盘仍走
// USimSubsystem::SaveGameToSlot / LoadGameFromSlot，S4 存档格式与实现不动。
#include "FactorySaveSlots.h"

#include "FactorySave/Core/SaveReader.h"
#include "HAL/FileManager.h"
#include "SimSubsystem.h"

#include <string>

DEFINE_LOG_CATEGORY_STATIC(LogWorldSaveSlots, Log, All);

namespace
{
/** S13.2：槽名固定，避免菜单、命令、日志各写一份字面量。 */
const TCHAR* const S132ManualSlotNames[] = {TEXT("Manual1"), TEXT("Manual2"), TEXT("Manual3")};
const TCHAR* const S132AutoSlotName = TEXT("Auto");

/** FString → std::filesystem::path：与 FSimRuntime::SaveToFile 同一转换方式。 */
std::filesystem::path S132ToFilesystemPath(const FString& Path)
{
	return std::filesystem::path(std::string(TCHAR_TO_UTF8(*Path)));
}
} // namespace

const TArray<FString>& FactorySaveSlots::SlotIds()
{
	static const TArray<FString> Ids = []()
	{
		TArray<FString> Result;
		Result.Reserve(NumSlots);
		for (int32 Index = 0; Index < NumManualSlots; ++Index)
		{
			Result.Add(FString(S132ManualSlotNames[Index]));
		}
		Result.Add(FString(S132AutoSlotName));
		return Result;
	}();
	return Ids;
}

FString FactorySaveSlots::DisplayName(const FString& SlotId)
{
	for (int32 Index = 0; Index < NumManualSlots; ++Index)
	{
		if (SlotId.Equals(S132ManualSlotNames[Index], ESearchCase::IgnoreCase))
		{
			return FString::Printf(TEXT("手动槽 %d"), Index + 1);
		}
	}
	if (SlotId.Equals(S132AutoSlotName, ESearchCase::IgnoreCase))
	{
		return TEXT("自动槽");
	}
	return SlotId;
}

bool FactorySaveSlots::IsAutoSlot(const FString& SlotId)
{
	return SlotId.Equals(S132AutoSlotName, ESearchCase::IgnoreCase);
}

FString FactorySaveSlots::SlotIdFromIndex(int32 Index)
{
	const TArray<FString>& Ids = SlotIds();
	if (!Ids.IsValidIndex(Index))
	{
		return Ids.Num() > 0 ? Ids[0] : FString(TEXT("Manual1"));
	}
	return Ids[Index];
}

int32 FactorySaveSlots::SlotIndex(const FString& SlotId)
{
	const TArray<FString>& Ids = SlotIds();
	for (int32 Index = 0; Index < Ids.Num(); ++Index)
	{
		if (Ids[Index].Equals(SlotId, ESearchCase::IgnoreCase))
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

FString FactorySaveSlots::SlotPath(const FString& SlotId)
{
	// 与 world.save/world.load、K/L 的 Quick.aur1 同一条路径规则（Saved/SaveGames）。
	return USimSubsystem::SaveSlotPath(SlotId);
}

FFactorySaveSlotInfo FactorySaveSlots::ScanSlot(const FString& SlotId)
{
	FFactorySaveSlotInfo Info;
	Info.SlotId = SlotId;
	Info.DisplayName = DisplayName(SlotId);
	Info.bIsAutoSlot = IsAutoSlot(SlotId);
	Info.Path = SlotPath(SlotId);
	Info.bExists = IFileManager::Get().FileExists(*Info.Path);

	if (!Info.bExists)
	{
		Info.UnavailableReason = TEXT("空槽");
		UE_LOG(LogWorldSaveSlots, Verbose, TEXT("[S13.2] slot %s: empty (%s)"), *Info.DisplayName, *Info.Path);
		return Info;
	}

	Info.SavedAtUtc = IFileManager::Get().GetTimeStamp(*Info.Path);

	World::Save::SaveFileInfo FileInfo;
	std::string Error;
	const std::filesystem::path Path = S132ToFilesystemPath(Info.Path);
	if (!World::Save::SaveReader::ReadHeader(Path, FileInfo, &Error))
	{
		Info.UnavailableReason = TEXT("文件头损坏");
		UE_LOG(LogWorldSaveSlots, Warning, TEXT("[S13.2] slot %s: header unreadable (%s)"), *Info.DisplayName,
		       UTF8_TO_TCHAR(Error.c_str()));
		return Info;
	}
	if (!World::Save::SaveReader::VerifyFile(Path, &Error))
	{
		Info.UnavailableReason = TEXT("文件内容损坏");
		UE_LOG(LogWorldSaveSlots, Warning, TEXT("[S13.2] slot %s: CRC verify failed (%s)"), *Info.DisplayName,
		       UTF8_TO_TCHAR(Error.c_str()));
		return Info;
	}

	Info.bAvailable = true;
	Info.Tick = static_cast<int64>(FileInfo.Tick);
	Info.PlaytimeSeconds = static_cast<int64>(FileInfo.PlaytimeSeconds);
	Info.FileBytes = static_cast<int64>(FileInfo.FileBytes);
	UE_LOG(LogWorldSaveSlots, Verbose,
	       TEXT("[S13.2] slot %s: ok tick=%llu playtime=%llus bytes=%llu path=%s"),
	       *Info.DisplayName, static_cast<unsigned long long>(Info.Tick),
	       static_cast<unsigned long long>(Info.PlaytimeSeconds),
	       static_cast<unsigned long long>(Info.FileBytes), *Info.Path);
	return Info;
}

TArray<FFactorySaveSlotInfo> FactorySaveSlots::ScanAll()
{
	TArray<FFactorySaveSlotInfo> Result;
	const TArray<FString>& Ids = SlotIds();
	Result.Reserve(Ids.Num());
	for (const FString& Id : Ids)
	{
		Result.Add(ScanSlot(Id));
	}
	return Result;
}

FString FactorySaveSlots::FormatTimestamp(const FDateTime& UtcTime)
{
	if (UtcTime.GetTicks() == 0)
	{
		return TEXT("—");
	}
	// S13.2：文件修改时间是 UTC；菜单显示本地时间。Core 的 FDateTime 没有直接的
	// Utc→Local API，这里用「本地现在 - UTC 现在」的时区偏移换算（分钟级显示足够）。
	const FTimespan LocalOffset = FDateTime::Now() - FDateTime::UtcNow();
	const FDateTime LocalTime = UtcTime + LocalOffset;
	return LocalTime.ToString(TEXT("%Y-%m-%d %H:%M"));
}

FString FactorySaveSlots::FormatPlaytime(int64 Seconds)
{
	const int64 Clamped = FMath::Max<int64>(0, Seconds);
	const int64 Hours = Clamped / 3600;
	const int64 Minutes = (Clamped % 3600) / 60;
	const int64 Remain = Clamped % 60;
	return FString::Printf(TEXT("%02llu:%02llu:%02llu"), static_cast<unsigned long long>(Hours),
	                       static_cast<unsigned long long>(Minutes), static_cast<unsigned long long>(Remain));
}

FString FactorySaveSlots::FormatBytes(int64 Bytes)
{
	const int64 Clamped = FMath::Max<int64>(0, Bytes);
	if (Clamped < 1024)
	{
		return FString::Printf(TEXT("%llu B"), static_cast<unsigned long long>(Clamped));
	}
	if (Clamped < 1024 * 1024)
	{
		return FString::Printf(TEXT("%.1f KB"), static_cast<double>(Clamped) / 1024.0);
	}
	return FString::Printf(TEXT("%.1f MB"), static_cast<double>(Clamped) / (1024.0 * 1024.0));
}

FString FactorySaveSlots::FormatSummary(const FFactorySaveSlotInfo& Info)
{
	if (!Info.bExists)
	{
		return FString::Printf(TEXT("%s · 空槽"), *Info.DisplayName);
	}
	if (!Info.bAvailable)
	{
		return FString::Printf(TEXT("%s · 不可用（%s）"), *Info.DisplayName, *Info.UnavailableReason);
	}
	return FString::Printf(TEXT("%s · %s · 时长 %s · tick %llu · %s"), *Info.DisplayName,
	                       *FormatTimestamp(Info.SavedAtUtc), *FormatPlaytime(Info.PlaytimeSeconds),
	                       static_cast<unsigned long long>(Info.Tick), *FormatBytes(Info.FileBytes));
}
