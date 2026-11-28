// world - S45 标题页 ASCII 地球：字符画生成（UI 表现层，不进 Core）。
//
// 用法：每帧 RenderFrame(自转角) 得到一段 Columns×Rows 的等宽文本，塞进标题页的 TextBlock。
// 只产出字符串，不碰 UMG。
#pragma once

#include "CoreMinimal.h"

namespace FactoryAsciiGlobe
{
/** 画布列数 / 行数。等宽字符宽高约 1:2，所以横向半径取纵向的 2 倍即为正圆。 */
inline constexpr int32 Columns = 56;
inline constexpr int32 Rows = 28;

/** 自转角（弧度）→ 一帧字符画：Rows 行、以 \n 分隔、末行不带换行。 */
FACTORYGAME_API FString RenderFrame(float AngleRad);
} // namespace FactoryAsciiGlobe
