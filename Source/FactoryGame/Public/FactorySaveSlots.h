// world - S13.2 暂停菜单存档/读档：槽位定义与扫描。
//
// 本文件只做「槽位 → 文件 + 文件头元数据」的读取，供暂停菜单的存档/读档子面板
// 显示时间戳/游戏时长/tick/文件大小；写盘/读盘仍然调用 S5 已有的
// USimSubsystem::SaveGameToSlot / LoadGameFromSlot（S4 的 SaveWriter/SaveReader），
// **不修改 S4 存档格式**，也不复制任何存档算法。
//
// 槽位命名（3 手动 + 1 自动）：
//   Manual1 / Manual2 / Manual3 → Saved/SaveGames/Manual1.aur1 ...（手动）
//   Auto                        → Saved/SaveGames/Auto.aur1（开局自动写入）
// 路径由 USimSubsystem::SaveSlotPath(SlotId) 统一生成，与 world.save/world.load 一致。
//
// 损坏/缺失槽位只返回 bAvailable=false + 不可用原因，绝不抛异常；
// 读档动作本身也由 S4 的 CRC 校验兜底，坏文件不会进入模拟器。
#pragma once

#include "CoreMinimal.h"

/** 一个存读档槽位的只读元数据。 */
struct FFactorySaveSlotInfo
{
	/** 槽名（Manual1..Manual3 / Auto），也是文件名主体。 */
	FString SlotId;
	/** 中文显示名（手动槽 1 / 自动槽）。 */
	FString DisplayName;
	/** 绝对路径 Saved/SaveGames/<SlotId>.aur1。 */
	FString Path;

	/** 文件是否存在。 */
	bool bExists = false;
	/** 是否存在且文件头/块 CRC 通过（可安全读取/覆盖）。 */
	bool bAvailable = false;
	/** bAvailable=false 时的原因：空槽 / 文件头损坏 / 文件内容损坏。 */
	FString UnavailableReason;

	/** 文件头里的 tick（游戏步数，10 tick = 1 秒）。 */
	int64 Tick = 0;
	/** 文件头里的游戏时长（秒，写入时由 tick 计算）。 */
	int64 PlaytimeSeconds = 0;
	/** 文件字节数。 */
	int64 FileBytes = 0;
	/** 文件修改时间（UTC；显示时转本地时区）。 */
	FDateTime SavedAtUtc;

	bool bIsAutoSlot = false;
};

/**
 * S13.2 槽位工具。所有函数都不在失败路径上抛异常，也不修改玩家存档。
 * 扫描会做文件头 + 每块 CRC 校验（存档很小，菜单打开/刷新时开销可忽略）。
 */
namespace FactorySaveSlots
{
	/** 手动槽数量（固定 3）。 */
	constexpr int32 NumManualSlots = 3;

	/** 槽位总数（3 手动 + 1 自动）。 */
	constexpr int32 NumSlots = NumManualSlots + 1;

	/** Manual1 / Manual2 / Manual3 / Auto —— 顺序即 UI 从上到下。 */
	const TArray<FString>& SlotIds();

	/** "Manual1" → "手动槽 1"；"Auto" → "自动槽"；未知槽名原样返回。 */
	FString DisplayName(const FString& SlotId);

	bool IsAutoSlot(const FString& SlotId);

	/** 槽位序号（0..3）→ 槽名；越界返回第一个槽。 */
	FString SlotIdFromIndex(int32 Index);

	/** 槽名 → 序号（0..3）；未知返回 INDEX_NONE。 */
	int32 SlotIndex(const FString& SlotId);

	/** Saved/SaveGames/<SlotId>.aur1（复用 USimSubsystem::SaveSlotPath）。 */
	FString SlotPath(const FString& SlotId);

	/** 扫描一个槽位：缺失/损坏都返回 bAvailable=false，不崩溃。 */
	FFactorySaveSlotInfo ScanSlot(const FString& SlotId);

	/** 按 UI 顺序扫描全部槽位。 */
	TArray<FFactorySaveSlotInfo> ScanAll();

	/** UTC 文件时间 → 本地 "2026-11-17 02:31"；无效时间返回 "—"。 */
	FString FormatTimestamp(const FDateTime& UtcTime);

	/** 秒 → "00:12:34"。 */
	FString FormatPlaytime(int64 Seconds);

	/** 字节 → "3.0 KB" / "1.2 MB"。 */
	FString FormatBytes(int64 Bytes);

	/** "手动槽 1 · 2026-11-17 02:31 · 时长 00:12:34 · tick 7452 · 3.0 KB"。 */
	FString FormatSummary(const FFactorySaveSlotInfo& Info);
} // namespace FactorySaveSlots
