// world - S27 共用键位表：H 帮助浮层与「设置 → 控制」页读同一份数据。
//
// 之前键位在 HUD 右侧、设置页、欢迎卡各写一份长文，改键后容易不一致；S27 起：
//   - 游戏 HUD 不再显示任何键位；
//   - H 帮助（UFactoryHelpWidget）按分组网格列出；
//   - 设置 → 控制（UFactoryMenuWidget::BuildControlsRows）用同一份分组表；
//   - world.s27test / world.s27shot 用 GetTotalRowCount()/FormatSummary() 做验收。
#pragma once

#include "CoreMinimal.h"

namespace FactoryKeys
{

/** 一行键位：按键 + 作用。 */
struct FKeyRow
{
	FString Key;
	FString Action;
};

/** 一组键位（移动 / 建造 / 交互 / 界面 / 存档）。 */
struct FKeyGroup
{
	FString Title;
	FString Hint;
	TArray<FKeyRow> Rows;
};

/** 全量分组（静态构建一次，只读）。 */
FACTORYGAME_API const TArray<FKeyGroup>& GetGroups();

/** 键位总行数（帮助页/验收用）。 */
FACTORYGAME_API int32 GetTotalRowCount();

/** 单行摘要：`移动:4 建造:6 ...`（日志用）。 */
FACTORYGAME_API FString FormatSummary();

/** 全部键位压成一行（帮助页状态行/截图日志用）。 */
FACTORYGAME_API FString FormatFlatLine();

/** 某个按键是否出现在表里（例如检查 HUD 不再显示键位时反向校验）。 */
FACTORYGAME_API bool ContainsKey(const FString& Key);

} // namespace FactoryKeys
