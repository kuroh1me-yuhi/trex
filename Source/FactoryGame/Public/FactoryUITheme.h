// world - S10.2 中文 UI 主题：字体、颜色、数据名字与提示文案。
//
// 字体走 S10.2 的导入命令let（-run=FactoryFontImport）生成的运行时 UFont 资产：
//   /Game/UI/Fonts/NotoSansSC-Regular_Font
// 它是 Noto Sans SC（SIL OFL 1.1）的 OTF，内联在 UFontFace 里，不依赖系统字体。
// 资产缺失时回退到 Slate 默认字体（英文仍可读，中文会缺字），并在日志里警告一次。
//
// 本文件只做「名字/文案」映射，不改变任何模拟数据；所有中文都直接取自
// DataTables.h 里已有的 Name 字段，避免 UI 再维护一份翻译表。
#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"

#include "FactorySim/Core/Sim/SimWorld.h"

class UFont;
class UTextBlock;
class UTexture2D;
class UWidgetTree;
class UBorder;
class UCanvasPanel;

namespace FactoryUI
{

// 工业深色 + 青色强调（game/07 §2 的 UI 方向）。
//
// S27「科幻实用主义」：所有面板/HUD 统一走下面这组 token ——
//   深色半透明底 + 1 px 细线框 + 青色强调（琥珀只用于提醒/警告），
//   不使用大圆角、不叠发光描边；角落标记由 UFactorySciFiFrame 一处绘制。
inline const FLinearColor ColorBg(0.004f, 0.007f, 0.010f, 0.92f);
inline const FLinearColor ColorBgSolid(0.006f, 0.009f, 0.013f, 0.97f);
inline const FLinearColor ColorCard(0.008f, 0.012f, 0.017f, 0.94f);
inline const FLinearColor ColorCardLight(0.016f, 0.024f, 0.032f, 0.95f);
inline const FLinearColor ColorEdge(0.30f, 0.36f, 0.42f, 0.85f);
inline const FLinearColor ColorAccent(0.78f, 1.00f, 0.16f, 1.0f);
inline const FLinearColor ColorText(0.90f, 0.94f, 1.00f, 1.0f);
inline const FLinearColor ColorDim(0.58f, 0.66f, 0.76f, 1.0f);
inline const FLinearColor ColorFaint(0.38f, 0.44f, 0.52f, 1.0f);
inline const FLinearColor ColorGreen(0.35f, 0.90f, 0.55f, 1.0f);
inline const FLinearColor ColorAmber(1.00f, 0.76f, 0.26f, 1.0f);
inline const FLinearColor ColorRed(1.00f, 0.36f, 0.32f, 1.0f);
inline const FLinearColor ColorPower(1.00f, 0.64f, 0.22f, 1.0f);
inline const FLinearColor ColorLogistics(0.30f, 0.90f, 0.70f, 1.0f);
inline const FLinearColor ColorMaterials(0.58f, 0.68f, 1.00f, 1.0f);

// ---- S51b 标题牌（Marathon 参考）----
// 高饱和亮绿底 + 近黑重字：标题不再靠描边/发光，而是「黑色大写压在高饱和色块上」。
// 用于主菜单巨字、面板标题条、设置/科技树页头。
inline const FLinearColor ColorTitlePlate(0.78f, 1.00f, 0.16f, 1.0f);
inline const FLinearColor ColorTitleInk(0.012f, 0.028f, 0.038f, 1.0f);

// ---- S51i 主菜单图形写实配色：群青 / 克莱因蓝 + 黄（荧光绿沿用 ColorTitlePlate）----
inline const FLinearColor ColorKleinBlue(0.00f, 0.18f, 0.66f, 1.0f);
inline const FLinearColor ColorUltramarine(0.10f, 0.22f, 0.82f, 1.0f);
inline const FLinearColor ColorSignalYellow(1.00f, 0.84f, 0.08f, 1.0f);

// ---- S27 科幻实用主义 token（面板/HUD/帮助/设置共用一套）----
/** 面板底：深色半透明（HUD 用 0.90，需要遮挡时用 Solid）。 */
inline const FLinearColor ColorPanelFill(0.008f, 0.012f, 0.016f, 0.93f);
inline const FLinearColor ColorPanelFillSolid(0.006f, 0.009f, 0.013f, 0.97f);
/** 1 px 细线框（主/次）。 */
inline const FLinearColor ColorPanelEdge(0.34f, 0.40f, 0.46f, 0.80f);
inline const FLinearColor ColorPanelEdgeDim(0.20f, 0.24f, 0.28f, 0.70f);
/** 格子/行底（常/选中）。 */
inline const FLinearColor ColorCellFill(0.010f, 0.015f, 0.020f, 0.95f);
inline const FLinearColor ColorCellFillActive(0.110f, 0.150f, 0.010f, 0.98f);
/** 等宽表格里交替行的极淡底色（信息密度高又不糊）。 */
inline const FLinearColor ColorRowAlt(0.012f, 0.018f, 0.024f, 0.60f);

/** 细线框像素宽度（S27 统一 1 px；不要逐面板手写）。 */
inline constexpr float FrameLineThickness = 1.0f;
/** 科幻框角落标记长度（px）。 */
inline constexpr float FrameCornerLength = 9.0f;

/** 字号层级（1080p 设计；HUD 用 Micro/Small，面板标题用 Header）。 */
inline constexpr int32 FontMicro = 10;
inline constexpr int32 FontSmall = 12;
inline constexpr int32 FontBody = 14;
inline constexpr int32 FontTitle = 16;
inline constexpr int32 FontHeader = 20;

/**
 * 固定宽度数字串（等宽字段的替代方案）：右对齐补空格，让一列数字对齐。
 * 工程里只有 Noto Sans SC 一个字体资产（没有等宽字体），所以用定宽字段 + 右对齐网格，
 * 不额外引字体；见 S27 报告「已知限制」。
 */
FACTORYGAME_API FString PadNumber(int32 Value, int32 Width);
/** 千分位/固定宽度浮点百分比："100" / " 42"。 */
FACTORYGAME_API FString PadPercent(int32 Percent, int32 Width = 4);

/**
 * 去掉括号内的说明文字（中英文括号都算）。返回空串时调用方自行决定回退。
 * 只用于玩家可见文案，不要把路径/命令参数传进来。
 */
FACTORYGAME_API FString StripParenthetical(const FString& Text);

/** 载入一次中文字体；返回 nullptr 表示资产缺失（调用方回退默认字体）。 */
FACTORYGAME_API UFont* GetChineseFont();

/** 统一字体的 FSlateFontInfo；Size 是像素（1080p 下 14–24 可读）。 */
FACTORYGAME_API FSlateFontInfo MakeFont(int32 Size);

/** 标题牌用的「重字」：同色描边 + 零偏移阴影，把 Regular 字重压成立牌上的粗体。 */
FACTORYGAME_API FSlateFontInfo MakeHeavyFont(int32 Size);

/** 高饱和标题条：外框填 ColorTitlePlate，内含 ColorTitleInk 的重字标题。 */
FACTORYGAME_API UBorder* MakeTitlePlate(UWidgetTree* Tree, const FString& Text, int32 FontSize,
                                        const FLinearColor& PlateColor);

/** 把画布上已有的 TextBlock 收进高饱和标题条（保持位置/尺寸，文字居中并改成黑字）。 */
FACTORYGAME_API UBorder* WrapCanvasTitle(UWidgetTree* Tree, UCanvasPanel* Canvas, UTextBlock* Text,
                                         const FVector2D& Position, const FVector2D& Size, int32 ZOrder);

/** 建一个带中文字体/描边/颜色的 TextBlock（默认 "--"）。 */
FACTORYGAME_API UTextBlock* MakeText(UWidgetTree* Tree, const TCHAR* Name, int32 FontSize,
                                     const FLinearColor& Color);

/** 数据表名字（全部来自 DataTables.h，UTF-8）。 */
FACTORYGAME_API FString ItemName(std::uint16_t ItemId);

/**
 * 物品图标纹理 `/Game/Art/Icons/T_Icon_<key>`（`_2` 变体回退基础名；缓存，缺失返回 nullptr）。
 * S25 起由物品栏 UI 使用；S35 的管内纸箱复用它（同一份静态缓存，不再复制一份加载逻辑）。
 */
FACTORYGAME_API UTexture2D* GetItemIcon(std::uint16_t ItemId);
FACTORYGAME_API FString RecipeName(std::uint16_t RecipeId);
FACTORYGAME_API FString MachineName(std::uint16_t DefId);
FACTORYGAME_API FString TechName(std::uint16_t TechId);
FACTORYGAME_API FString TechKeyName(const FString& Key);
FACTORYGAME_API FString TechRouteName(int32 RouteIndex);
FACTORYGAME_API FLinearColor TechRouteColor(int32 RouteIndex);

/** "解锁：电路板、高级电路"；没有解锁返回空串。 */
FACTORYGAME_API FString TechUnlocks(std::uint16_t TechId);
/** "需要：金属加工、炼钢"；没有前置返回空串。 */
FACTORYGAME_API FString TechPrerequisites(std::uint16_t TechId);
/** 哪一项科技会解锁这个配方（没有返回 InvalidId）。 */
FACTORYGAME_API std::uint16_t FindTechUnlockingRecipe(std::uint16_t RecipeId);

/** 机器停机原因（中文）与一行修复提示。 */
FACTORYGAME_API FString MachineStatusText(World::Sim::MachineStatus Status);
FACTORYGAME_API FString MachineStatusHint(const World::Sim::Machine& Machine);
FACTORYGAME_API FLinearColor MachineStatusColor(World::Sim::MachineStatus Status);

/** 建造/幽灵的英文原因 → 中文（未知原因原样返回）。 */
FACTORYGAME_API FString TranslateBuildReason(const FString& Reason);
/** "iron_plate x10, stone x10" → "铁板×10、石料×10"。 */
FACTORYGAME_API FString TranslateItemList(const FString& Text);

/** 电网警告英文 → 中文。 */
FACTORYGAME_API FString LocalizePowerWarning(const FString& Warning);
/** SimSubsystem 的英文 toast → 中文；未知文本原样返回（S8 自测仍用原文）。 */
FACTORYGAME_API FString LocalizeToast(const FString& Text);

/** HUD「下一解锁」两行：当前研究/下一项 + 解锁内容。 */
FACTORYGAME_API FString FormatNextTechLine(const World::Sim::SimWorld& World);
/** "研究点 35 · 已解锁 5/10"。 */
FACTORYGAME_API FString FormatTechProgressLine(const World::Sim::SimWorld& World);
/** 一组最多 N 个物品堆的显示："铁矿石 ×2、煤 ×1"；空返回 "（空）"。 */
FACTORYGAME_API FString FormatItemStacks(const World::Sim::ItemStack* Stacks, int32 Count,
                                          bool bEmptyAsDash = true);

// ---- R7 矿脉勘探文案：扫描不再直接报矿种 ----
// 储量分档依据：OreVein.Reserve = 地块数 × 每地块 100..300（OreGenerator.cpp:240-241、:322）。
// 半径 1..3 → 5..29 个地块 → Reserve ≈ 500..8700，中位数约 2600。
// 阈值 4000/1800 取实测分布的上四分位与中位（见 world.orestat 与 build/lead/reports/r7_ore.md）。
inline const TCHAR* NodeSignalText(int32 Reserve)
{
	if (Reserve >= 4000)
	{
		return TEXT("强");
	}
	if (Reserve >= 1800)
	{
		return TEXT("中");
	}
	return TEXT("弱");
}

/** 准星扫描到矿脉时的标题：只给信号强弱，不给矿种名、不给矿种图标。 */
inline FString OreSurveyName(int32 Reserve)
{
	return FString::Printf(TEXT("矿脉信号：%s"), NodeSignalText(Reserve));
}

/** 准星提示：告诉玩家「下一步怎么鉴定」，而不是答案。 */
inline FString OreSurveyHint()
{
	return TEXT("未知矿石 · 用采矿机取样分析");
}

/** 机器面板里尚未鉴定时的矿种栏文本。 */
inline FString OreUnknownName()
{
	return TEXT("未知矿石");
}

} // namespace FactoryUI
