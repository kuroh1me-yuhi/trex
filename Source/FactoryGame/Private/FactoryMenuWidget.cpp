// world - S10.4 菜单实现。主菜单/暂停菜单/设置三页共用一个全屏 UUserWidget。
// S13.2：暂停菜单新增「存档」「读档」两个子面板（3 手动槽 + 1 自动槽，二次点击确认）。
#include "FactoryMenuWidget.h"

#include "FactoryGameFlow.h"
#include "FactoryAsciiGlobe.h"
#include "FactoryAudio.h"
#include "FactoryHUDWidget.h"
#include "FactoryKeybinds.h"
#include "FactoryMenuBackdropWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySaveSlots.h"
#include "FactorySceneLighting.h"
#include "FactorySciFiFrame.h"
#include "FactorySettings.h"
#include "FactoryUIEffects.h"
#include "FactoryUITheme.h"
#include "SimSubsystem.h"


#include "Components/Image.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Containers/Ticker.h"
#include "GameFramework/GameUserSettings.h"
#include "Input/Reply.h"
#include "InputCoreTypes.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/DateTime.h"
#include "Styling/CoreStyle.h"


DEFINE_LOG_CATEGORY_STATIC(LogWorldMenu, Log, All);

namespace
{
constexpr float DesignWidth = 1920.0f;
constexpr float DesignHeight = 1080.0f;

const FLinearColor OverlayColor(0.010f, 0.020f, 0.030f, 0.94f);
const FLinearColor ButtonColor(0.008f, 0.012f, 0.016f, 0.96f);
const FLinearColor ButtonSelected(0.035f, 0.150f, 0.190f, 0.98f);
const FLinearColor ButtonEdge(0.10f, 0.30f, 0.38f, 0.90f);
// S44 开始界面：标题页背后是已生成的种子世界，压暗但看得见（其它页仍是近乎不透明的遮罩）。
const FLinearColor TitleScrimColor(0.010f, 0.018f, 0.028f, 0.62f);
const FLinearColor SeedCardColor(0.016f, 0.028f, 0.040f, 0.90f);
} // namespace

namespace
{
/** S44：最新存档槽（进度 tick 最大，并列取写入更晚的）；返回空串表示没有可用存档。 */
FString FindLatestSaveSlotId()
{
	FString BestSlot;
	int64 BestTick = -1;
	FDateTime BestSavedAt = FDateTime::MinValue();
	for (const FFactorySaveSlotInfo& Info : FactorySaveSlots::ScanAll())
	{
		if (!Info.bAvailable)
		{
			continue;
		}
		const bool bBetter = Info.Tick > BestTick ||
		                     (Info.Tick == BestTick && Info.SavedAtUtc > BestSavedAt);
		if (bBetter)
		{
			BestSlot = Info.SlotId;
			BestTick = Info.Tick;
			BestSavedAt = Info.SavedAtUtc;
		}
	}
	return BestSlot;
}
} // namespace

void UFactoryMenuWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	BuildLayout();
}

void UFactoryMenuWidget::NativeConstruct()
{
	Super::NativeConstruct();
	BuildLayout();
	RefreshSettings();
	// S44：开始界面的种子输入需要键盘焦点（与 FactoryHelpWidget 同一做法）。
	SetIsFocusable(true);
	SetVisibility(ESlateVisibility::Collapsed);
}

void UFactoryMenuWidget::BuildLayout()
{
	if (bLayoutBuilt || WidgetTree == nullptr)
	{
		return;
	}
	if (WidgetTree->RootWidget != nullptr)
	{
		bLayoutBuilt = true;
		return;
	}

	RootBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("MenuRoot"));
	if (RootBorder == nullptr)
	{
		return;
	}
	RootBorder->SetBrushColor(OverlayColor);
	RootBorder->SetPadding(FMargin(0.0f));
	RootBorder->SetVisibility(ESlateVisibility::Visible);
	WidgetTree->RootWidget = RootBorder;

	RootCanvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("MenuCanvas"));
	if (RootCanvas == nullptr)
	{
		return;
	}
	RootBorder->SetContent(RootCanvas);

	auto MakeScreen = [this](const TCHAR* Name) -> UCanvasPanel*
	{
		UCanvasPanel* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), Name);
		if (Canvas == nullptr)
		{
			return nullptr;
		}
		Canvas->SetVisibility(ESlateVisibility::Collapsed);
		if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(Canvas))
		{
			PanelSlot->SetAnchors(FAnchors(0.0f, 0.0f, 1.0f, 1.0f));
			PanelSlot->SetOffsets(FMargin(0.0f));
			PanelSlot->SetAutoSize(false);
			PanelSlot->SetZOrder(1);
		}
		return Canvas;
	};

	MainCanvas = MakeScreen(TEXT("MenuMainScreen"));
	PauseCanvas = MakeScreen(TEXT("MenuPauseScreen"));
	SettingsCanvas = MakeScreen(TEXT("MenuSettingsScreen"));
	SaveCanvas = MakeScreen(TEXT("MenuSaveScreen"));
	LoadCanvas = MakeScreen(TEXT("MenuLoadScreen"));
	if (MainCanvas == nullptr || PauseCanvas == nullptr || SettingsCanvas == nullptr || SaveCanvas == nullptr ||
	    LoadCanvas == nullptr)
	{
		UE_LOG(LogWorldMenu, Error, TEXT("[S10.4] failed to create menu screen canvases"));
		return;
	}

	BuildMainScreen();
	BuildPauseScreen();
	BuildSettingsScreen();
	BuildSaveScreen();
	BuildLoadScreen();

	// ---- S51 UI 特效层 ----
	// 全屏特效层（已停用绘制）：铺满 RootCanvas，ZOrder 9000 在 0.62 遮罩与所有页面之上。
	// 只画不接输入（HitTestInvisible），别让特效层抢掉菜单的鼠标命中。
	FxLayer = UFactoryUIEffectLayer::Create(this, TEXT("MenuFxLayer"));
	if (FxLayer != nullptr)
	{
		FxLayer->SetVisibility(ESlateVisibility::HitTestInvisible);
		if (UCanvasPanelSlot* FxSlot = RootCanvas->AddChildToCanvas(FxLayer))
		{
			FxSlot->SetAnchors(FAnchors(0.0f, 0.0f, 1.0f, 1.0f));
			FxSlot->SetOffsets(FMargin(0.0f));
			FxSlot->SetAutoSize(false);
			FxSlot->SetZOrder(9000);
		}
	}

	// S18：软件指针（硬件光标不进截图）。跟随 NativeOnMouseMove；截图命令可显式放位置。
	CursorMarker = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("MenuCursorMarker"));
	if (CursorMarker != nullptr)
	{
		CursorMarker->SetBrushColor(FLinearColor(0.10f, 0.95f, 1.0f, 0.95f));
		CursorMarker->SetPadding(FMargin(0.0f));
		CursorMarker->SetVisibility(ESlateVisibility::Collapsed);
		CursorMarkerSlot = RootCanvas->AddChildToCanvas(CursorMarker);
		if (CursorMarkerSlot != nullptr)
		{
			CursorMarkerSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			CursorMarkerSlot->SetPosition(FVector2D(960.0f, 540.0f));
			CursorMarkerSlot->SetSize(FVector2D(18.0f, 18.0f));
			CursorMarkerSlot->SetAutoSize(false);
			CursorMarkerSlot->SetZOrder(200);
		}
	}

	bLayoutBuilt = true;
	UE_LOG(LogWorldMenu, Display, TEXT("[S10.4] menu layout built: %d buttons"), Buttons.Num());
}

void UFactoryMenuWidget::BuildMainScreen()
{
	// S44 开始界面（标题页）：世界由种子生成 —— 开机先到这里，选种子开始新世界，或继续存档。
	const float Left = 140.0f;
	const float ButtonWidth = 470.0f;
	UVerticalBox* TitlePlateBox = nullptr;

	auto AddBar = [this](const TCHAR* Name, const FVector2D& Position, const FVector2D& Size,
	                     const FLinearColor& Color, int32 ZOrder) -> UBorder*
	{
		if (WidgetTree == nullptr || MainCanvas == nullptr)
		{
			return nullptr;
		}
		UBorder* Bar = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), Name);
		if (Bar == nullptr)
		{
			return nullptr;
		}
		Bar->SetBrush(*FCoreStyle::Get().GetBrush("WhiteBrush"));
		Bar->SetBrushColor(Color);
		Bar->SetPadding(FMargin(0.0f));
		Bar->SetVisibility(ESlateVisibility::HitTestInvisible);
		if (UCanvasPanelSlot* BarSlot = MainCanvas->AddChildToCanvas(Bar))
		{
			BarSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			BarSlot->SetPosition(Position);
			BarSlot->SetSize(Size);
			BarSlot->SetAutoSize(false);
			BarSlot->SetZOrder(ZOrder);
		}
		return Bar;
	};

	// S51i：主菜单背景 = 图形写实层（自绘控件 UFactoryMenuBackdropWidget，见 FactoryMenuBackdropWidget.h）。
	// 群青底 + 点阵半色调 + 像素圆环 + 克莱因蓝不规则大圆 + 荧光绿/黄点缀 + 快速流动的大写英文（很淡，藏在动效里）。
	// 整层放在本页画布最底（ZOrder 0）；标题与按钮压在它上面。
	{
		constexpr float BackdropW = 1920.0f;
		constexpr float BackdropH = 1080.0f;
		if (UFactoryMenuBackdropWidget* Backdrop = UFactoryMenuBackdropWidget::Create(this, TEXT("MenuBackdropFx")))
		{
			if (UCanvasPanelSlot* BackdropSlot = MainCanvas->AddChildToCanvas(Backdrop))
			{
				BackdropSlot->SetAnchors(FAnchors(0.0f, 0.0f));
				BackdropSlot->SetPosition(FVector2D(0.0f, 0.0f));
				BackdropSlot->SetSize(FVector2D(BackdropW, BackdropH));
				BackdropSlot->SetAutoSize(false);
				BackdropSlot->SetZOrder(0);
			}
		}
		// 顶边荧光绿硬线 + 右缘洋红竖条（Marathon 式硬色块，纯图形，不含文字）。
		AddBar(TEXT("MenuTopLimeRule"), FVector2D(0.0f, 0.0f), FVector2D(BackdropW, 6.0f),
		       FactoryUI::ColorTitlePlate, 1);
		AddBar(TEXT("MenuRightMagentaRule"), FVector2D(BackdropW - 10.0f, 0.0f), FVector2D(10.0f, BackdropH),
		       FLinearColor(1.0f, 0.06f, 0.42f, 0.90f), 1);
	}

	// ---- 标题区 ----
	AddBar(TEXT("MenuStartTitleRule"), FVector2D(Left, 116.0f), FVector2D(132.0f, 4.0f), FactoryUI::ColorTitlePlate, 4);
	// S51b：Marathon 参考的标题牌 —— 黑色重字大写压在高饱和亮绿条上。
	// 巨字仍是 TitleText（故障/色散内核直接改它的渲染变换与阴影），外面包一层色块。
	TitleText = AddText(EFactoryMenuScreen::Main, TEXT("PROJECT NULL"), FVector2D(Left, 176.0f),
	                    FVector2D(1200.0f, 200.0f), 110, FactoryUI::ColorTitleInk, ETextJustify::Left);
	if (TitleText != nullptr)
	{
		TitleText->SetFont(FactoryUI::MakeHeavyFont(110));
		TitleText->SetShadowOffset(FVector2D::ZeroVector);
		TitleText->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		// S51h：印刷套色错位 —— 荧光绿标题牌后面压一块洋红偏移底（Marathon 海报的套色感）。
		if (UBorder* TitleShadow = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),
		                                                              TEXT("MainTitleShadow")))
		{
			TitleShadow->SetBrushColor(FLinearColor(1.0f, 0.06f, 0.42f, 0.92f));
			TitleShadow->SetVisibility(ESlateVisibility::HitTestInvisible);
			if (UCanvasPanelSlot* ShadowSlot = MainCanvas->AddChildToCanvas(TitleShadow))
			{
				ShadowSlot->SetAnchors(FAnchors(0.0f, 0.0f));
				ShadowSlot->SetPosition(FVector2D(Left - 16.0f + 22.0f, 176.0f + 22.0f));
				ShadowSlot->SetSize(FVector2D(1080.0f, 260.0f));
				ShadowSlot->SetAutoSize(false);
				ShadowSlot->SetZOrder(1);
			}
		}
		UBorder* TitlePlate = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),
		                                                         TEXT("MainTitlePlate"));
		if (TitlePlate != nullptr)
		{
			TitlePlate->SetBrushColor(FactoryUI::ColorTitlePlate);
			TitlePlate->SetPadding(FMargin(16.0f, 0.0f, 16.0f, 0.0f));
			TitlePlate->SetHorizontalAlignment(HAlign_Left);
			TitlePlate->SetVerticalAlignment(VAlign_Center);
			TitlePlate->SetVisibility(ESlateVisibility::HitTestInvisible);
			if (MainCanvas->RemoveChild(TitleText))
			{
				TitlePlateBox = WidgetTree->ConstructWidget<UVerticalBox>(
				    UVerticalBox::StaticClass(), TEXT("MainTitlePlateBox"));
				if (TitlePlateBox != nullptr)
				{
					TitlePlateBox->AddChildToVerticalBox(TitleText);
					TitlePlate->SetContent(TitlePlateBox);
				}
				if (UCanvasPanelSlot* PlateSlot = MainCanvas->AddChildToCanvas(TitlePlate))
				{
					PlateSlot->SetAnchors(FAnchors(0.0f, 0.0f));
					PlateSlot->SetPosition(FVector2D(Left - 16.0f, 176.0f));
					PlateSlot->SetAutoSize(true);
					PlateSlot->SetZOrder(2);
				}
			}
		}
	}

	// ---- 左列：开始 / 继续 / 设置 / 键位 / 退出 ----
	AddButton(EFactoryMenuScreen::Main, TEXT("main.new"), TEXT("开始游戏"), FVector2D(Left, 536.0f),
	          FVector2D(ButtonWidth, 68.0f), 26);
	AddButton(EFactoryMenuScreen::Main, TEXT("main.settings"), TEXT("设置"), FVector2D(Left, 618.0f),
	          FVector2D(ButtonWidth, 56.0f), 22);
	AddButton(EFactoryMenuScreen::Main, TEXT("main.help"), TEXT("键位帮助"), FVector2D(Left, 688.0f),
	          FVector2D(ButtonWidth, 56.0f), 22);
	AddButton(EFactoryMenuScreen::Main, TEXT("main.quit"), TEXT("退出"), FVector2D(Left, 758.0f),
	          FVector2D(ButtonWidth, 56.0f), 22);

}

// ---- S51 开机自检块（设计稿 06_main_menu.png 左上角）----
// 位置：避开 156 号巨字「world」（墨迹到 x≈560）与右侧 ASCII 地球（x>=1120），落在中间空带。
void UFactoryMenuWidget::BuildBootSelfCheck()
{
	if (MainCanvas == nullptr)
	{
		return;
	}
	constexpr float BootLabelX = 620.0f;
	constexpr float BootTextX = 682.0f;
	constexpr float BootTop = 22.0f;
	constexpr float BootLineStep = 21.0f;
	constexpr int32 BootLineCount = 6;

	AddText(EFactoryMenuScreen::Main, TEXT("BOOT // 开机自检 · 0.9.2"), FVector2D(BootLabelX, BootTop),
	        FVector2D(460.0f, 18.0f), 11, FactoryUI::ColorAccent, ETextJustify::Left);

	for (int32 Index = 0; Index < BootLineCount; ++Index)
	{
		const float LineY = BootTop + 24.0f + static_cast<float>(Index) * BootLineStep;
		// 标签列：[ OK ] 绿 / [WARN] 琥珀 / [ -- ] 灰蓝（与设计稿一致）。
		FString Tag = TEXT("[ -- ]");
		FLinearColor TagColor = FactoryUI::ColorFaint;
		if (Index == 3)
		{
			Tag = TEXT("[WARN]");
			TagColor = FactoryUI::ColorAmber;
		}
		else if (Index != 5)
		{
			Tag = TEXT("[ OK ]");
			TagColor = FactoryUI::ColorGreen;
		}
		AddText(EFactoryMenuScreen::Main, Tag, FVector2D(BootLabelX, LineY), FVector2D(62.0f, 18.0f), 12,
		        TagColor, ETextJustify::Left);

		// 内容列：初始占位，打开主菜单时再逐行打出来。
		UTextBlock* LineText = AddText(EFactoryMenuScreen::Main, TEXT("· · ·"),
		                               FVector2D(BootTextX, LineY), FVector2D(400.0f, 18.0f), 12,
		                               FactoryUI::ColorDim, ETextJustify::Left);
		BootLineTexts.Add(LineText);
		FFactoryUITypewriter Writer;
		if (LineText != nullptr)
		{
			// 90 cps：一行 20 来字约 0.25s 打完；减少动效档内核自己再快 2.2 倍。
			Writer.Bind(LineText, 90.0f);
		}
		BootLineWriters.Add(Writer);
		BootLineStrings.Add(FString());
		BootLineDelays.Add(0.0f);
	}
}

// ---- S51：主菜单刚出现时的一次性演出 ----
void UFactoryMenuWidget::StartMainMenuEffects()
{
	// 1) 开机揭开：0.9s（Off 档内核直接跳过，不会留下任何东西）。
	if (FxLayer != nullptr)
	{
		FxLayer->PlayBoot(0.9f);
	}

	// 2) 巨字标题：常态 6s 一次极轻故障，刚进主菜单再明显来一下（不重设标题文本）。
	if (TitleText != nullptr)
	{
		TitleGlitch.Reset();
		TitleGlitch.Bind(TitleText);
		TitleGlitch.SetIdleGlitch(6.0f, 0.30f);
		TitleGlitch.Trigger(1.0f, 0.5f);
	}

	// 3) 副标题打字机：每次切到主菜单都从头打全文。
	if (SubtitleText != nullptr && !SubtitleFullText.IsEmpty())
	{
		SubtitleWriter.Bind(SubtitleText);
		SubtitleWriter.Start(SubtitleFullText);
	}

	// 4) 开机自检块：内容行每次打开都重算（分辨率/存档/电网是真值），然后逐行错峰打字。
	if (BootLineTexts.Num() == 0)
	{
		return;
	}

	// 显示驱动：取当前分辨率与帧率上限（没设上限 = 不限帧，按设计稿标称 60 Hz 显示）。
	const UGameUserSettings* GameUserSettings = UGameUserSettings::GetGameUserSettings();
	FIntPoint ScreenRes = GameUserSettings != nullptr ? GameUserSettings->GetScreenResolution()
	                                                 : FIntPoint(1920, 1080);
	if (ScreenRes.X <= 0 || ScreenRes.Y <= 0)
	{
		ScreenRes = FIntPoint(1920, 1080);
	}
	const float FrameRateLimit = GameUserSettings != nullptr ? GameUserSettings->GetFrameRateLimit() : 0.0f;
	const FString FrameRateText = FrameRateLimit >= 20.0f
		? FString::Printf(TEXT("%.0f Hz"), FrameRateLimit)
		: FString(TEXT("60 Hz"));

	// 电网模块：拿得到 Sim 就报真实机器数与供电率，拿不到就说没进世界（不编数字）。
	FString GridLine = TEXT("电网模块 · 未进入世界");
	if (const USimSubsystem* Sim = USimSubsystem::Get(this))
	{
		const int32 MachineCount = Sim->GetMachineCount();
		const int32 PowerPercent = Sim->GetPowerSupplyPercent();
		GridLine = MachineCount > 0
			? FString::Printf(TEXT("电网模块 · %d 台机器 · 供电 %d%%"), MachineCount, PowerPercent)
			: FString(TEXT("电网模块 · 空载 · 供电 100%"));
	}

	// 存档索引：真实扫描结果（手动 3 + 自动 1 槽）。
	int32 ExistingSlotCount = 0;
	for (const FFactorySaveSlotInfo& Info : FactorySaveSlots::ScanAll())
	{
		if (Info.bExists)
		{
			++ExistingSlotCount;
		}
	}
	const FString LatestSlotId = FindLatestSaveSlotId();
	const FString SlotLine = LatestSlotId.IsEmpty()
		? FString::Printf(TEXT("存档索引 · %d 条 · 无存档"), ExistingSlotCount)
		: FString::Printf(TEXT("存档索引 · %d 条 · 最近 %s"), ExistingSlotCount,
		                  *FactorySaveSlots::DisplayName(LatestSlotId));

	TArray<FString> Lines;
	Lines.Add(FString::Printf(TEXT("显示驱动 · %d×%d · %s"), ScreenRes.X, ScreenRes.Y, *FrameRateText));
	Lines.Add(GridLine);
	Lines.Add(SlotLine);
	Lines.Add(TEXT("旧版键位表 · 已迁移到 FactoryKeybinds"));
	Lines.Add(TEXT("科技星图 · 解锁进度见科技页"));
	Lines.Add(TEXT("开发者模块 · 已收起（按 ~ 展开）"));

	// Off 档：完全静默 —— 不逐字、不延时，直接把全文铺上。
	const bool bSilent = FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off;
	// 减少动效档：错峰从 0.08s 压到 0.03s（整块 0.3s 内出完）。
	const bool bFast = FactoryUI::Fx::ReduceMotion();
	const float Stagger = bFast ? 0.03f : 0.08f;

	for (int32 Index = 0; Index < BootLineTexts.Num(); ++Index)
	{
		UTextBlock* LineText = BootLineTexts[Index];
		const FString LineText2 = Lines.IsValidIndex(Index) ? Lines[Index] : FString();
		BootLineStrings[Index] = LineText2;
		BootLineDelays[Index] = 0.0f;
		BootLineWriters[Index].Reset();
		if (LineText == nullptr)
		{
			continue;
		}
		if (bSilent)
		{
			LineText->SetText(FText::FromString(LineText2));
			continue;
		}
		// 先清空，等自己的延迟到点再开始逐字（避免上一轮的全文闪一下）。
		LineText->SetText(FText::GetEmpty());
		BootLineDelays[Index] = static_cast<float>(Index) * Stagger;
	}
	bBootTyping = !bSilent;
}

// ---- S51：开机自检的逐行打字机（delay > 0 排队，== 0 立刻开始，< 0 已在打）----
void UFactoryMenuWidget::TickBootSelfCheck(float DeltaSeconds)
{
	if (!bBootTyping)
	{
		return;
	}
	bool bAllSettled = true;
	for (int32 Index = 0; Index < BootLineWriters.Num(); ++Index)
	{
		if (!BootLineDelays.IsValidIndex(Index) || !BootLineStrings.IsValidIndex(Index))
		{
			continue;
		}
		float& Delay = BootLineDelays[Index];
		FFactoryUITypewriter& Writer = BootLineWriters[Index];
		if (Delay > 0.0f)
		{
			// 还在错峰排队。低帧率下 dt 可能直接跨过 delay，必须夹到 0 让它落到下面的启动分支，
			// 否则这一行会被永久跳过（曾导致自检块只有第一行有字）。
			bAllSettled = false;
			Delay -= DeltaSeconds;
			if (Delay > 0.0f)
			{
				continue;
			}
			Delay = 0.0f;
		}
		if (Delay >= 0.0f)
		{
			// 到点：从这一刻开始逐字（Delay = -1 表示已启动）。
			Delay = -1.0f;
			bAllSettled = false;
			Writer.Start(BootLineStrings[Index]);
		}
		// 启动当帧就推进一次，帧率极低时也能一行行出字。
		Writer.Tick(DeltaSeconds);
		if (Writer.IsRunning())
		{
			bAllSettled = false;
		}
	}
	if (bAllSettled)
	{
		bBootTyping = false;
	}
}

// ---- S51：菜单内换页（直接换页；转场 wipe 已按需求移除）----
void UFactoryMenuWidget::RequestScreen(EFactoryMenuScreen Screen, bool bWipe)
{
	if (Screen == EFactoryMenuScreen::None)
	{
		return;
	}
	// 首次打开：控件默认是 Collapsed，NativeTick 不会跑，首开必须立刻 ShowScreen。
	if (CurrentScreen == EFactoryMenuScreen::None)
	{
		PendingScreen = EFactoryMenuScreen::None;
		PendingScreenDelay = 0.0f;
		ShowScreen(Screen);
		return;
	}
	// 全屏特效（转场 wipe）已移除：一律直接换页，不再等 0.22s。
	PendingScreen = EFactoryMenuScreen::None;
	PendingScreenDelay = 0.0f;
	ShowScreen(Screen);
}

void UFactoryMenuWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	TickGlobe(InDeltaTime);

	// S51：延迟换页倒计时（保留机制；当前没有转场会设置 PendingScreen）。
	if (PendingScreen != EFactoryMenuScreen::None)
	{
		PendingScreenDelay -= InDeltaTime;
		if (PendingScreenDelay <= 0.0f)
		{
			const EFactoryMenuScreen TargetScreen = PendingScreen;
			PendingScreen = EFactoryMenuScreen::None;
			PendingScreenDelay = 0.0f;
			ShowScreen(TargetScreen);
		}
	}

	// S51：新增动画统一在这里推进。标题故障只在主菜单可见时推进（别的页面 MainCanvas 已折叠）。
	if (CurrentScreen == EFactoryMenuScreen::Main)
	{
		TitleGlitch.Tick(InDeltaTime);
	}
	SubtitleWriter.Tick(InDeltaTime);
	HoverGlitch.Tick(InDeltaTime);
	TickBootSelfCheck(InDeltaTime);
}

void UFactoryMenuWidget::TickGlobe(float DeltaSeconds)
{
	// 只在标题页转动：其它页时地球所在的 MainCanvas 已折叠，不必重绘。
	// 自转约 0.35 rad/s（约 18 秒一圈）；字符画限制在 15 fps 重绘，省 UMG 排版开销。
	constexpr float SpinRadPerSec = 0.35f;
	constexpr float FrameSeconds = 1.0f / 15.0f;
	if (GlobeText == nullptr || CurrentScreen != EFactoryMenuScreen::Main)
	{
		return;
	}
	GlobeAngleRad = FMath::Fmod(GlobeAngleRad + SpinRadPerSec * DeltaSeconds, UE_TWO_PI);
	GlobeFrameClock += DeltaSeconds;
	if (GlobeFrameClock < FrameSeconds)
	{
		return;
	}
	GlobeFrameClock = 0.0f;
	GlobeText->SetText(FText::FromString(FactoryAsciiGlobe::RenderFrame(GlobeAngleRad)));
}

void UFactoryMenuWidget::BuildPauseScreen()
{
	UTextBlock* PauseTitle = AddText(EFactoryMenuScreen::Pause, TEXT("已 暂 停   ·   P A U S E D"), FVector2D(0.0f, 150.0f), FVector2D(DesignWidth, 80.0f), 46,
	        FactoryUI::ColorTitleInk);
	if (PauseTitle != nullptr)
	{
		PauseTitle->SetFont(FactoryUI::MakeHeavyFont(46));
		FactoryUI::WrapCanvasTitle(WidgetTree, PauseCanvas, PauseTitle, FVector2D(0.0f, 150.0f),
		                           FVector2D(DesignWidth, 80.0f), 1);
	}
	
	const float Top = 320.0f;
	const float Height = 64.0f;
	const float Gap = 16.0f;
	const FVector2D Size(600.0f, Height);
	const float X = (DesignWidth - Size.X) * 0.5f;
	AddButton(EFactoryMenuScreen::Pause, TEXT("pause.resume"), TEXT("继续"), FVector2D(X, Top), Size);
	// S13.2：暂停菜单不再只是 K/L 的快捷方式，两个入口分别打开槽位面板。
	AddButton(EFactoryMenuScreen::Pause, TEXT("pause.save"), TEXT("存档（选择槽位）"), FVector2D(X, Top + (Height + Gap)), Size);
	AddButton(EFactoryMenuScreen::Pause, TEXT("pause.load"), TEXT("读档（选择槽位）"), FVector2D(X, Top + 2.0f * (Height + Gap)), Size);
	AddButton(EFactoryMenuScreen::Pause, TEXT("pause.settings"), TEXT("设置"), FVector2D(X, Top + 3.0f * (Height + Gap)), Size);
	// S27：键位帮助浮层（与 H 同一入口），可盖在暂停菜单上看。
	AddButton(EFactoryMenuScreen::Pause, TEXT("pause.help"), TEXT("键位帮助"),
	          FVector2D(X, Top + 4.0f * (Height + Gap)), Size);
	AddButton(EFactoryMenuScreen::Pause, TEXT("pause.main"), TEXT("回主菜单"), FVector2D(X, Top + 5.0f * (Height + Gap)), Size);
	AddButton(EFactoryMenuScreen::Pause, TEXT("pause.quit"), TEXT("退出"), FVector2D(X, Top + 6.0f * (Height + Gap)), Size);

	}

void UFactoryMenuWidget::BuildSaveScreen()
{
	BuildSlotScreen(EFactoryMenuScreen::Save, /*bLoadScreen=*/false);
}

void UFactoryMenuWidget::BuildLoadScreen()
{
	BuildSlotScreen(EFactoryMenuScreen::Load, /*bLoadScreen=*/true);
}

void UFactoryMenuWidget::BuildSlotScreen(EFactoryMenuScreen Screen, bool bLoadScreen)
{
	const TCHAR* Prefix = bLoadScreen ? TEXT("load") : TEXT("save");
	const FString Title = bLoadScreen ? TEXT("读 档   ·   L O A D") : TEXT("存 档   ·   S A V E");

	UTextBlock* ScreenTitle = AddText(Screen, Title, FVector2D(0.0f, 72.0f), FVector2D(DesignWidth, 72.0f), 46, FactoryUI::ColorTitleInk);
	if (ScreenTitle != nullptr)
	{
		ScreenTitle->SetFont(FactoryUI::MakeHeavyFont(46));
		FactoryUI::WrapCanvasTitle(WidgetTree, bLoadScreen ? LoadCanvas : SaveCanvas, ScreenTitle,
		                           FVector2D(0.0f, 72.0f), FVector2D(DesignWidth, 72.0f), 1);
	}
	
	UBorder* Panel = WidgetTree->ConstructWidget<UBorder>(
	    UBorder::StaticClass(), bLoadScreen ? TEXT("LoadPanel") : TEXT("SavePanel"));
	if (Panel != nullptr)
	{
		Panel->SetBrushColor(FLinearColor(0.006f, 0.009f, 0.013f, 0.97f));
		Panel->SetPadding(FMargin(0.0f));
		Panel->SetVisibility(ESlateVisibility::HitTestInvisible);
		UCanvasPanel* Canvas = bLoadScreen ? LoadCanvas : SaveCanvas;
		if (UCanvasPanelSlot* PanelSlot = Canvas->AddChildToCanvas(Panel))
		{
			PanelSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			PanelSlot->SetPosition(FVector2D(300.0f, 238.0f));
			PanelSlot->SetSize(FVector2D(1320.0f, 620.0f));
			PanelSlot->SetAutoSize(false);
			PanelSlot->SetZOrder(0);
		}
	}

	const float RowX = 340.0f;
	const float RowTop = 262.0f;
	const float RowHeight = 92.0f;
	const float RowGap = 18.0f;
	const FVector2D RowSize(1240.0f, RowHeight);
	for (int32 Index = 0; Index < FactorySaveSlots::NumSlots; ++Index)
	{
		const FString ButtonId = FString::Printf(TEXT("%s.slot.%d"), Prefix, Index);
		const FString Label = bLoadScreen ? TEXT("（读档槽位）") : TEXT("（存档槽位）");
		AddButton(Screen, *ButtonId, Label, FVector2D(RowX, RowTop + Index * (RowHeight + RowGap)), RowSize, 20);
	}

	UTextBlock* StatusText =
	    AddText(Screen, TEXT("—"), FVector2D(320.0f, 720.0f), FVector2D(1280.0f, 28.0f), 17,
	            FactoryUI::ColorText, ETextJustify::Left);
	if (bLoadScreen)
	{
		LoadStatusText = StatusText;
	}
	else
	{
		SaveStatusText = StatusText;
	}

	AddButton(Screen, *FString::Printf(TEXT("%s.back"), Prefix), TEXT("返回暂停菜单"),
	          FVector2D((DesignWidth - 600.0f) * 0.5f, 852.0f), FVector2D(600.0f, 60.0f), 22);
}


void UFactoryMenuWidget::BuildSettingsScreen()
{
	// S22：Minecraft 式「选项」总页面 —— 顶部四个分类标签，下面是行式列表
	// （label + 控件）。四个分类各自一个全屏 Canvas，切分类只切显示，不保存。
	// S51b：设置页页头牌 —— 通栏高饱和亮绿底 + 居中近黑重字（Marathon 参考）。
	UTextBlock* SettingsTitle = AddText(EFactoryMenuScreen::Settings, TEXT("选 项   ·   O P T I O N S"),
	                                    FVector2D(0.0f, 54.0f), FVector2D(DesignWidth, 64.0f), 44,
	                                    FactoryUI::ColorTitleInk);
	if (SettingsTitle != nullptr)
	{
		SettingsTitle->SetFont(FactoryUI::MakeHeavyFont(44));
		SettingsTitle->SetShadowOffset(FVector2D::ZeroVector);
		SettingsTitle->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		UBorder* SettingsTitlePlate = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), TEXT("SettingsTitlePlate"));
		if (SettingsTitlePlate != nullptr && SettingsCanvas->RemoveChild(SettingsTitle))
		{
			SettingsTitlePlate->SetBrushColor(FactoryUI::ColorTitlePlate);
			// S51h2：同 WrapCanvasTitle —— 底部留白把 44 号字上提，避免下缘越出亮绿页头。
			SettingsTitlePlate->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 22.0f));
			SettingsTitlePlate->SetHorizontalAlignment(HAlign_Center);
			SettingsTitlePlate->SetVerticalAlignment(VAlign_Center);
			SettingsTitlePlate->SetVisibility(ESlateVisibility::HitTestInvisible);
			SettingsTitlePlate->SetContent(SettingsTitle);
			if (UCanvasPanelSlot* PlateSlot = SettingsCanvas->AddChildToCanvas(SettingsTitlePlate))
			{
				PlateSlot->SetAnchors(FAnchors(0.0f, 0.0f));
				PlateSlot->SetPosition(FVector2D(0.0f, 24.0f));
				PlateSlot->SetSize(FVector2D(DesignWidth, 72.0f));
				PlateSlot->SetAutoSize(false);
				PlateSlot->SetZOrder(4);
			}
		}
	}
	
	// 面板底（S27：1 px 细线框 + 深色半透明，与 HUD/背包同一套 token）
	UBorder* PanelOuter = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("SettingsPanelEdge"));
	if (PanelOuter != nullptr)
	{
		PanelOuter->SetBrushColor(FactoryUI::ColorPanelEdge);
		PanelOuter->SetPadding(FMargin(FactoryUI::FrameLineThickness));
		PanelOuter->SetVisibility(ESlateVisibility::HitTestInvisible);
		UBorder* Panel = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("SettingsPanel"));
		if (Panel != nullptr)
		{
			Panel->SetBrushColor(FactoryUI::ColorPanelFillSolid);
			Panel->SetPadding(FMargin(0.0f));
			Panel->SetVisibility(ESlateVisibility::HitTestInvisible);
			PanelOuter->SetContent(Panel);
		}
		if (UCanvasPanelSlot* PanelSlot = SettingsCanvas->AddChildToCanvas(PanelOuter))
		{
			PanelSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			PanelSlot->SetPosition(FVector2D(280.0f, 212.0f));
			PanelSlot->SetSize(FVector2D(1360.0f, 628.0f));
			PanelSlot->SetAutoSize(false);
			PanelSlot->SetZOrder(0);
		}
		UFactorySciFiFrame::AddCornerMarksAtRect(WidgetTree, SettingsCanvas, FVector2D(280.0f, 212.0f),
		                                         FVector2D(1360.0f, 628.0f), FactoryUI::ColorAccent, 12.0f,
		                                         TEXT("SettingsCorner"));
	}

	// 分类的行 Canvas（挂在 SettingsCanvas 下；ZOrder=1 盖在面板上）。S51 追加第五类「界面」。
	static const TCHAR* CategoryCanvasNames[5] = {TEXT("SettingsRowsVideo"), TEXT("SettingsRowsAudio"),
	                                              TEXT("SettingsRowsControls"), TEXT("SettingsRowsLanguage"),
	                                              TEXT("SettingsRowsUI")};
	SettingsCategoryCanvases.Reset();
	for (int32 Index = 0; Index < 5; ++Index)
	{
		UCanvasPanel* Rows = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(),
		                                                              CategoryCanvasNames[Index]);
		if (Rows == nullptr)
		{
			continue;
		}
		Rows->SetVisibility(ESlateVisibility::Collapsed);
		if (UCanvasPanelSlot* RowsSlot = SettingsCanvas->AddChildToCanvas(Rows))
		{
			RowsSlot->SetAnchors(FAnchors(0.0f, 0.0f, 1.0f, 1.0f));
			RowsSlot->SetOffsets(FMargin(0.0f));
			RowsSlot->SetAutoSize(false);
			RowsSlot->SetZOrder(1);
		}
		SettingsCategoryCanvases.Add(Rows);
	}

	// 分类标签（Minecraft 的 Video/Audio/Controls/Language，S51 追加「界面」）
	static const TCHAR* TabLabels[5] = {TEXT("视频"), TEXT("音频"), TEXT("控制"), TEXT("语言"), TEXT("界面")};
	const float TabWidth = 220.0f;
	const float TabGap = 16.0f;
	const float TabStart = (DesignWidth - (TabWidth * 5.0f + TabGap * 4.0f)) * 0.5f;
	for (int32 Index = 0; Index < 5; ++Index)
	{
		const FString Id = FString::Printf(TEXT("set.tab.%d"), Index);
		AddButton(EFactoryMenuScreen::Settings, *Id, TabLabels[Index],
		          FVector2D(TabStart + Index * (TabWidth + TabGap), 148.0f), FVector2D(TabWidth, 52.0f), 20);
	}

	// 行内容：按分类分别构建（label 在左，控件在右）
	SettingsEdit = FactorySettings::Get();
	bBuildingSettingsRows = true;
	BuildCategory = static_cast<int32>(EFactorySettingsCategory::Video);
	BuildVideoRows();
	BuildCategory = static_cast<int32>(EFactorySettingsCategory::Audio);
	BuildAudioRows();
	BuildCategory = static_cast<int32>(EFactorySettingsCategory::Controls);
	BuildControlsRows();
	BuildCategory = static_cast<int32>(EFactorySettingsCategory::Language);
	BuildLanguageRows();
	// S51：「界面」分类 —— UI 特效档位 / 减少动效（视频页 7 行已满、状态块占到 y=806，放不下这两行）。
	BuildCategory = static_cast<int32>(EFactorySettingsCategory::UI);
	BuildUIRows();
	bBuildingSettingsRows = false;
	BuildCategory = INDEX_NONE;

	// 状态行 + 摘要 + 保存位置（S33：视频页多了「光照」一行，整块下移到第 7 行按钮下方，
	// 仍在面板底 y=840 以内，避免和「光照」行/旧提示互相压字）。
	
	SettingsStatusText = AddText(EFactoryMenuScreen::Settings, TEXT("已保存"), FVector2D(320.0f, 750.0f),
	                             FVector2D(1280.0f, 26.0f), 16, FactoryUI::ColorDim, ETextJustify::Left);

	// 完成 / 恢复默认（只重置当前分类）
	AddButton(EFactoryMenuScreen::Settings, TEXT("set.done"), TEXT("完成（保存并返回）"),
	          FVector2D(470.0f, 860.0f), FVector2D(460.0f, 62.0f), 22);
	AddButton(EFactoryMenuScreen::Settings, TEXT("set.restore"), TEXT("恢复默认（当前分类）"),
	          FVector2D(990.0f, 860.0f), FVector2D(460.0f, 62.0f), 22);
	}

// ---------------------------------------------------------------------------
// S22：四个分类的行式列表
// ---------------------------------------------------------------------------

namespace
{
constexpr float SettingsRowLabelX = 352.0f;
constexpr float SettingsRowControlX = 1010.0f;
constexpr float SettingsRowValueX = 1452.0f;
constexpr float SettingsRowTop = 260.0f;
// S33：视频页从 6 行变 7 行（新增「光照」档位）。行距 82 → 74，让第 7 行
// （y=704）仍然停在状态行（y=742）之上，面板内不重叠。
constexpr float SettingsRowStep = 74.0f;
constexpr float SettingsTrackX = 1058.0f;
constexpr float SettingsTrackWidth = 360.0f;

FVector2D RowPosition(float RowOffset)
{
	return FVector2D(SettingsRowLabelX, SettingsRowTop + RowOffset * SettingsRowStep);
}
} // namespace

void UFactoryMenuWidget::BuildVideoRows()
{
	auto AddRowLabel = [this](const TCHAR* Text, int32 Row)
	{
		AddText(EFactoryMenuScreen::Settings, Text, RowPosition(static_cast<float>(Row)),
		        FVector2D(620.0f, 40.0f), 22, FactoryUI::ColorText, ETextJustify::Left);
	};
	auto AddCycle = [this](const TCHAR* Id, const FString& Label, int32 Row, float Width)
	{
		AddButton(EFactoryMenuScreen::Settings, Id, FString::Printf(TEXT("%s  >"), *Label),
		          FVector2D(SettingsRowControlX, SettingsRowTop + Row * SettingsRowStep - 13.0f),
		          FVector2D(Width, 50.0f), 20);
	};

	AddRowLabel(TEXT("窗口模式"), 0);
	AddCycle(TEXT("set.video.window"), FactorySettings::WindowModeLabel(SettingsEdit.WindowMode), 0, 240.0f);
	
	AddRowLabel(TEXT("分辨率"), 1);
	AddCycle(TEXT("set.video.resolution"), FactorySettings::ResolutionLabel(SettingsEdit.ResolutionIndex), 1, 240.0f);
	
	AddRowLabel(TEXT("画质"), 2);
	AddCycle(TEXT("set.video.quality"), FactorySettings::QualityLabel(SettingsEdit.Quality), 2, 240.0f);
	
	AddRowLabel(TEXT("亮度"), 3);
	AddSlider(EFactoryMenuScreen::Settings, BrightnessSliderId, 0.0f, 100.0f, 1.0f,
	          FVector2D(SettingsTrackX, SettingsRowTop + 3.0f * SettingsRowStep + 16.0f),
	          FVector2D(SettingsTrackWidth, 14.0f),
	          FVector2D(SettingsRowValueX, SettingsRowTop + 3.0f * SettingsRowStep + 2.0f),
	          FVector2D(140.0f, 36.0f));
	
	// S30：曝光补偿滑条。与亮度分开：亮度是 tonemapper gamma，曝光是场景后处理的 EV。
	AddRowLabel(TEXT("曝光补偿"), 4);
	AddSlider(EFactoryMenuScreen::Settings, ExposureSliderId, 0.0f, 100.0f, 1.0f,
	          FVector2D(SettingsTrackX, SettingsRowTop + 4.0f * SettingsRowStep + 16.0f),
	          FVector2D(SettingsTrackWidth, 14.0f),
	          FVector2D(SettingsRowValueX, SettingsRowTop + 4.0f * SettingsRowStep + 2.0f),
	          FVector2D(140.0f, 36.0f));
	
	AddRowLabel(TEXT("垂直同步"), 5);
	AddCycle(TEXT("set.video.vsync"), FactorySettings::OnOffLabel(SettingsEdit.VSync), 5, 240.0f);
	
	// S33：光照档位（关 / Lumen / RTGI）。循环切换通过 FactorySettings::Preview 即时改
	// r.DynamicGlobalIlluminationMethod / r.ReflectionMethod / r.Lumen.HardwareRayTracing /
	// r.Shadow.Virtual.Enable；GPU 不支持硬件光追时运行时回退 Lumen 并弹 toast，
	// 按钮这里始终显示「请求」档位（持久化值）。
	AddRowLabel(TEXT("光照"), 6);
	AddCycle(TEXT("set.video.gi"), FactorySettings::GIModeLabel(SettingsEdit.GIMode), 6, 300.0f);
	}

void UFactoryMenuWidget::BuildAudioRows()
{
	auto AddRowLabel = [this](const TCHAR* Text, int32 Row)
	{
		AddText(EFactoryMenuScreen::Settings, Text, RowPosition(static_cast<float>(Row)),
		        FVector2D(620.0f, 40.0f), 22, FactoryUI::ColorText, ETextJustify::Left);
	};
	auto AddVolumeSlider = [this](const TCHAR* Id, int32 Row)
	{
		AddSlider(EFactoryMenuScreen::Settings, Id, 0.0f, 100.0f, 1.0f,
		          FVector2D(SettingsTrackX, SettingsRowTop + Row * SettingsRowStep + 16.0f),
		          FVector2D(SettingsTrackWidth, 14.0f),
		          FVector2D(SettingsRowValueX, SettingsRowTop + Row * SettingsRowStep + 2.0f),
		          FVector2D(140.0f, 36.0f));
	};

	AddRowLabel(TEXT("主音量"), 0);
	AddVolumeSlider(MasterVolumeSliderId, 0);
	AddRowLabel(TEXT("环境音"), 1);
	AddVolumeSlider(AmbientVolumeSliderId, 1);
	AddRowLabel(TEXT("机器音"), 2);
	AddVolumeSlider(MachineVolumeSliderId, 2);
	AddRowLabel(TEXT("UI 音"), 3);
	AddVolumeSlider(UIVolumeSliderId, 3);

		}

void UFactoryMenuWidget::BuildControlsRows()
{
	auto AddRowLabel = [this](const TCHAR* Text, int32 Row)
	{
		AddText(EFactoryMenuScreen::Settings, Text, RowPosition(static_cast<float>(Row)),
		        FVector2D(620.0f, 40.0f), 22, FactoryUI::ColorText, ETextJustify::Left);
	};

	AddRowLabel(TEXT("鼠标灵敏度"), 0);
	AddSlider(EFactoryMenuScreen::Settings, LookSpeedSliderId, FactorySettings::LookSpeedMin,
	          FactorySettings::LookSpeedMax, FactorySettings::LookSpeedStep,
	          FVector2D(SettingsTrackX, SettingsRowTop + 16.0f), FVector2D(SettingsTrackWidth, 14.0f),
	          FVector2D(SettingsRowValueX, SettingsRowTop + 2.0f), FVector2D(140.0f, 36.0f));
	
	AddRowLabel(TEXT("视角平滑"), 1);
	AddSlider(EFactoryMenuScreen::Settings, LookSmoothingSliderId,
	          static_cast<float>(FactorySettings::LookSmoothingMin),
	          static_cast<float>(FactorySettings::LookSmoothingMax), 1.0f,
	          FVector2D(SettingsTrackX, SettingsRowTop + SettingsRowStep + 16.0f),
	          FVector2D(SettingsTrackWidth, 14.0f),
	          FVector2D(SettingsRowValueX, SettingsRowTop + SettingsRowStep + 2.0f),
	          FVector2D(140.0f, 36.0f));
	
	AddRowLabel(TEXT("反转 Y"), 2);
	AddButton(EFactoryMenuScreen::Settings, TEXT("set.ctrl.inverty"),
	          FString::Printf(TEXT("%s  >"), *FactorySettings::OnOffLabel(SettingsEdit.InvertY)),
	          FVector2D(SettingsRowControlX, SettingsRowTop + 2.0f * SettingsRowStep - 13.0f),
	          FVector2D(240.0f, 50.0f), 20);
	
	// ---- S27：键位网格（与 H 帮助同一份 FactoryKeys 表；只读） ----
	AddText(EFactoryMenuScreen::Settings, TEXT("键位 · 与 H 帮助同一份表（只读）"),
	        FVector2D(SettingsRowLabelX, 478.0f), FVector2D(900.0f, 26.0f), 16,
	        FactoryUI::ColorAccent, ETextJustify::Left);

	UCanvasPanel* KeyCanvas = GetSettingsRowCanvas();
	int32 KeyChipSerial = 0;
	auto AddKeyChip = [this, KeyCanvas, &KeyChipSerial](const FString& Key, const FVector2D& Position,
	                                                    const FVector2D& ChipSize)
	{
		if (KeyCanvas == nullptr || WidgetTree == nullptr)
		{
			return;
		}
		const int32 Serial = KeyChipSerial++;
		UBorder* Edge = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), *FString::Printf(TEXT("KeyChipEdge%d"), Serial));
		if (Edge == nullptr)
		{
			return;
		}
		Edge->SetBrushColor(FactoryUI::ColorPanelEdgeDim);
		Edge->SetPadding(FMargin(FactoryUI::FrameLineThickness));
		Edge->SetVisibility(ESlateVisibility::HitTestInvisible);
		UBorder* Fill = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), *FString::Printf(TEXT("KeyChipFill%d"), Serial));
		if (Fill != nullptr)
		{
			Fill->SetBrushColor(FactoryUI::ColorCellFill);
			Fill->SetPadding(FMargin(2.0f, 0.0f));
			UTextBlock* Label = FactoryUI::MakeText(
			    WidgetTree, *FString::Printf(TEXT("KeyChipText%d"), Serial), FactoryUI::FontMicro,
			    FactoryUI::ColorAccent);
			if (Label != nullptr)
			{
				Label->SetText(FText::FromString(Key));
				Label->SetJustification(ETextJustify::Center);
				Label->SetAutoWrapText(false);
				Fill->SetContent(Label);
			}
			Edge->SetContent(Fill);
		}
		if (UCanvasPanelSlot* ChipSlot = KeyCanvas->AddChildToCanvas(Edge))
		{
			ChipSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			ChipSlot->SetPosition(Position);
			ChipSlot->SetSize(ChipSize);
			ChipSlot->SetAutoSize(false);
			ChipSlot->SetZOrder(2);
		}
	};

	const TArray<FactoryKeys::FKeyGroup>& KeyGroups = FactoryKeys::GetGroups();
	constexpr int32 KeyColumns = 4;
	constexpr float KeyColumnWidth = 326.0f;
	constexpr float KeyGridX = 340.0f;
	constexpr float KeyGridTop = 512.0f;
	float ColumnY[KeyColumns] = {KeyGridTop, KeyGridTop, KeyGridTop, KeyGridTop};
	const float KeyChipWidth = 88.0f;
	const float KeyRowStep = 23.0f;
	for (int32 GroupIndex = 0; GroupIndex < KeyGroups.Num(); ++GroupIndex)
	{
		const int32 Column = GroupIndex % KeyColumns;
		const float X = KeyGridX + Column * KeyColumnWidth;
		float Y = ColumnY[Column];
		const FactoryKeys::FKeyGroup& Group = KeyGroups[GroupIndex];
		AddText(EFactoryMenuScreen::Settings,
		        FString::Printf(TEXT("%s  ·  %s"), *Group.Title, *Group.Hint),
		        FVector2D(X, Y), FVector2D(300.0f, 20.0f), 12, FactoryUI::ColorAccent,
		        ETextJustify::Left);
		Y += 21.0f;
		for (const FactoryKeys::FKeyRow& Row : Group.Rows)
		{
			AddKeyChip(Row.Key, FVector2D(X, Y), FVector2D(KeyChipWidth, 20.0f));
			AddText(EFactoryMenuScreen::Settings, Row.Action,
			        FVector2D(X + KeyChipWidth + 8.0f, Y), FVector2D(KeyColumnWidth - KeyChipWidth - 18.0f, 20.0f),
			        11, FactoryUI::ColorDim, ETextJustify::Left);
			Y += KeyRowStep;
		}
		ColumnY[Column] = Y + 8.0f;
	}
	}

void UFactoryMenuWidget::BuildLanguageRows()
{
	AddText(EFactoryMenuScreen::Settings, TEXT("语言"), RowPosition(0.0f), FVector2D(620.0f, 40.0f), 22,
	        FactoryUI::ColorText, ETextJustify::Left);
	AddButton(EFactoryMenuScreen::Settings, TEXT("set.language"),
	          FString::Printf(TEXT("%s  >"), *FactorySettings::LanguageLabel(SettingsEdit.Language)),
	          FVector2D(SettingsRowControlX, SettingsRowTop - 13.0f), FVector2D(300.0f, 50.0f), 20);
			}

// S51：「界面」分类 —— UI 特效档位 / 减少动效。两项都不进 FFactorySettingsData，
// 改了就立刻生效并自己持久化（FactoryUI::Fx::SetLevel/SetReduceMotion 内部写盘），
// 所以不参与「完成/未保存」的状态机，RefreshSettingsControlLabels 里再刷一遍文案即可。
void UFactoryMenuWidget::BuildUIRows()
{
	auto AddRowLabel = [this](const FString& Text, int32 Row) -> void
	{
		AddText(EFactoryMenuScreen::Settings, Text, RowPosition(Row), FVector2D(620.0f, 40.0f), 22,
		        FactoryUI::ColorText, ETextJustify::Left);
	};
	auto AddCycle = [this](const TCHAR* Id, const FString& Label, int32 Row, float Width) -> void
	{
		AddButton(EFactoryMenuScreen::Settings, Id, FString::Printf(TEXT("%s  >"), *Label),
		          FVector2D(SettingsRowControlX, SettingsRowTop + Row * SettingsRowStep - 13.0f),
		          FVector2D(Width, 50.0f), 20);
	};

	// 第 0 行：UI 特效（0–3 档：关闭 / 克制 / 标准 / 激进）
	AddRowLabel(TEXT("UI 特效"), 0);
	AddCycle(TEXT("set.ui.fxlevel"),
	         FactoryUI::Fx::LevelLabel(FactoryUI::Fx::GetLevel()), 0, 300.0f);
	
	// 第 1 行：减少动效（0/1）
	AddRowLabel(TEXT("减少动效"), 1);
	AddCycle(TEXT("set.ui.reduce"),
	         FactorySettings::OnOffLabel(FactoryUI::Fx::ReduceMotion() ? 1 : 0), 1, 240.0f);
	
	// 说明：这两项与 GameUserSettings 无关，改完立刻写盘，没有未保存态。
	
	// S51：照设计稿 07_pause_settings.png 补一个 PREVIEW 块 —— 当前档位下的标题常态长什么样。
		if (UTextBlock* PreviewTitle = AddText(EFactoryMenuScreen::Settings, TEXT("重启宇宙 PROJECT NULL"),
	                                       FVector2D(SettingsRowLabelX, 498.0f), FVector2D(900.0f, 56.0f), 34,
	                                       FactoryUI::ColorTitlePlate, ETextJustify::Left))
	{
		// 洋红向右偏移的硬阴影 = 设计稿里巨字的青/洋红 RGB 色散（静态预览，不额外开销）。
		PreviewTitle->SetShadowOffset(FVector2D(2.5f, 0.0f));
		PreviewTitle->SetShadowColorAndOpacity(FLinearColor(1.0f, 0.24f, 0.55f, 0.55f));
	}
	}

void UFactoryMenuWidget::ApplySettingsCategoryVisibility()
{
	for (int32 Index = 0; Index < SettingsCategoryCanvases.Num(); ++Index)
	{
		if (SettingsCategoryCanvases[Index] != nullptr)
		{
			SettingsCategoryCanvases[Index]->SetVisibility(
			    Index == static_cast<int32>(CurrentCategory) ? ESlateVisibility::Visible
			                                                  : ESlateVisibility::Collapsed);
		}
	}
}

void UFactoryMenuWidget::ShowSettingsCategory(EFactorySettingsCategory Category)
{
	CurrentCategory = Category;
	ApplySettingsCategoryVisibility();
	RefreshSettings();
	UE_LOG(LogWorldMenu, Display, TEXT("[S22] settings category -> %s"), *GetSettingsCategoryName());
}

UCanvasPanel* UFactoryMenuWidget::GetSettingsRowCanvas() const
{
	if (bBuildingSettingsRows && SettingsCategoryCanvases.IsValidIndex(BuildCategory))
	{
		return SettingsCategoryCanvases[BuildCategory].Get();
	}
	return SettingsCanvas;
}

// ---------------------------------------------------------------------------
// S22：选项页滑条（亮度 / 四条音量 / 鼠标灵敏度 / 视角平滑）—— 复用 S19 控件
// ---------------------------------------------------------------------------

const TCHAR* UFactoryMenuWidget::LookSpeedSliderId = TEXT("set.ctrl.speed");
const TCHAR* UFactoryMenuWidget::LookSmoothingSliderId = TEXT("set.ctrl.smooth");
const TCHAR* UFactoryMenuWidget::BrightnessSliderId = TEXT("set.video.brightness");
const TCHAR* UFactoryMenuWidget::ExposureSliderId = TEXT("set.video.exposure");
const TCHAR* UFactoryMenuWidget::MasterVolumeSliderId = TEXT("set.audio.master");
const TCHAR* UFactoryMenuWidget::AmbientVolumeSliderId = TEXT("set.audio.ambient");
const TCHAR* UFactoryMenuWidget::MachineVolumeSliderId = TEXT("set.audio.machine");
const TCHAR* UFactoryMenuWidget::UIVolumeSliderId = TEXT("set.audio.ui");

void UFactoryMenuWidget::AddSlider(EFactoryMenuScreen Screen, const TCHAR* Id, float Min, float Max, float Step,
                                   const FVector2D& TrackPosition, const FVector2D& TrackSize,
                                   const FVector2D& ValuePosition, const FVector2D& ValueSize)
{
	UCanvasPanel* Canvas = Screen == EFactoryMenuScreen::Settings ? GetSettingsRowCanvas() : nullptr;
	if (Canvas == nullptr || WidgetTree == nullptr)
	{
		return;
	}

	FMenuSliderMeta Meta;
	Meta.Id = Id;
	Meta.Min = Min;
	Meta.Max = FMath::Max(Max, Min + 1.0e-3f);
	Meta.Step = FMath::Max(Step, 1.0e-3f);
	Meta.TrackPosition = TrackPosition;
	Meta.TrackSize = TrackSize;
	Meta.Screen = Screen;
	Meta.Category = bBuildingSettingsRows ? BuildCategory : INDEX_NONE;

	// 轨道底
	Meta.Track = WidgetTree->ConstructWidget<UBorder>(
	    UBorder::StaticClass(), *FString::Printf(TEXT("SliderTrack_%s"), *Meta.Id.Replace(TEXT("."), TEXT("_"))));
	if (Meta.Track != nullptr)
	{
		Meta.Track->SetBrushColor(FLinearColor(0.030f, 0.040f, 0.050f, 1.0f));
		Meta.Track->SetPadding(FMargin(0.0f));
		Meta.Track->SetVisibility(ESlateVisibility::HitTestInvisible);
		if (UCanvasPanelSlot* TrackSlot = Canvas->AddChildToCanvas(Meta.Track))
		{
			TrackSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			TrackSlot->SetPosition(TrackPosition);
			TrackSlot->SetSize(TrackSize);
			TrackSlot->SetAutoSize(false);
			TrackSlot->SetZOrder(2);
		}
	}

	// 已填充部分（左→右）
	Meta.Fill = WidgetTree->ConstructWidget<UBorder>(
	    UBorder::StaticClass(), *FString::Printf(TEXT("SliderFill_%s"), *Meta.Id.Replace(TEXT("."), TEXT("_"))));
	if (Meta.Fill != nullptr)
	{
		Meta.Fill->SetBrushColor(FactoryUI::ColorTitlePlate);
		Meta.Fill->SetPadding(FMargin(0.0f));
		Meta.Fill->SetVisibility(ESlateVisibility::HitTestInvisible);
		Meta.FillSlot = Canvas->AddChildToCanvas(Meta.Fill);
		if (Meta.FillSlot != nullptr)
		{
			Meta.FillSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			Meta.FillSlot->SetPosition(TrackPosition);
			Meta.FillSlot->SetSize(FVector2D(TrackSize.X * 0.33f, TrackSize.Y));
			Meta.FillSlot->SetAutoSize(false);
			Meta.FillSlot->SetZOrder(3);
		}
	}

	// 把手
	Meta.Handle = WidgetTree->ConstructWidget<UBorder>(
	    UBorder::StaticClass(), *FString::Printf(TEXT("SliderHandle_%s"), *Meta.Id.Replace(TEXT("."), TEXT("_"))));
	if (Meta.Handle != nullptr)
	{
		Meta.Handle->SetBrushColor(FLinearColor(0.78f, 1.00f, 0.16f, 1.0f));
		Meta.Handle->SetPadding(FMargin(0.0f));
		Meta.Handle->SetVisibility(ESlateVisibility::HitTestInvisible);
		Meta.HandleSlot = Canvas->AddChildToCanvas(Meta.Handle);
		if (Meta.HandleSlot != nullptr)
		{
			Meta.HandleSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			Meta.HandleSlot->SetPosition(FVector2D(TrackPosition.X - 7.0f, TrackPosition.Y - 6.0f));
			Meta.HandleSlot->SetSize(FVector2D(14.0f, TrackSize.Y + 12.0f));
			Meta.HandleSlot->SetAutoSize(false);
			Meta.HandleSlot->SetZOrder(4);
		}
	}

	// 数值
	Meta.ValueText = AddText(Screen, TEXT("—"), ValuePosition, ValueSize, 24, FactoryUI::ColorText,
	                         ETextJustify::Left);

	Sliders.Add(Meta);
}

void UFactoryMenuWidget::RefreshSliders()
{
	for (FMenuSliderMeta& Slider : Sliders)
	{
		const float Value = GetSliderValue(Slider.Id);
		const float Ratio = FMath::Clamp((Value - Slider.Min) / FMath::Max(1.0e-3f, Slider.Max - Slider.Min),
		                                 0.0f, 1.0f);
		if (Slider.FillSlot != nullptr)
		{
			Slider.FillSlot->SetSize(FVector2D(FMath::Max(2.0f, Slider.TrackSize.X * Ratio), Slider.TrackSize.Y));
		}
		if (Slider.HandleSlot != nullptr)
		{
			Slider.HandleSlot->SetPosition(
			    FVector2D(Slider.TrackPosition.X + Slider.TrackSize.X * Ratio - 7.0f,
			              Slider.TrackPosition.Y - 6.0f));
		}
		if (Slider.ValueText != nullptr)
		{
			Slider.ValueText->SetText(FText::FromString(GetSliderValueLabel(Slider.Id)));
		}
	}
}

int32 UFactoryMenuWidget::FindSliderIndex(const FString& SliderId) const
{
	for (int32 Index = 0; Index < Sliders.Num(); ++Index)
	{
		if (Sliders[Index].Id.Equals(SliderId, ESearchCase::IgnoreCase))
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

bool UFactoryMenuWidget::SetSliderValue(const FString& SliderId, float Value)
{
	const int32 Index = FindSliderIndex(SliderId);
	if (!Sliders.IsValidIndex(Index))
	{
		return false;
	}
	const FMenuSliderMeta& Slider = Sliders[Index];
	const float Raw = FMath::Clamp(Value, Slider.Min, Slider.Max);
	const float Quantized = FMath::Clamp(FMath::RoundToFloat((Raw - Slider.Min) / Slider.Step) * Slider.Step + Slider.Min,
	                                    Slider.Min, Slider.Max);
	// S22：滑条改的是「编辑值」，立刻预览到运行时，但只有完成/Esc 才写 ini。
	SettingsEdit = FactorySettings::Get();
	const float Previous = GetSliderValue(Slider.Id);
	if (FMath::IsNearlyEqual(Previous, Quantized, 1.0e-4f))
	{
		return true;
	}
	if (Slider.Id.Equals(LookSpeedSliderId, ESearchCase::IgnoreCase))
	{
		SettingsEdit.LookSpeed = FactorySettings::QuantizeLookSpeed(Quantized);
		SettingsEdit.MouseSensitivity =
		    FMath::Clamp(FMath::RoundToInt(SettingsEdit.LookSpeed * 100.0f), 25, 200);
	}
	else if (Slider.Id.Equals(LookSmoothingSliderId, ESearchCase::IgnoreCase))
	{
		SettingsEdit.LookSmoothing = FMath::Clamp(FMath::RoundToInt(Quantized), FactorySettings::LookSmoothingMin,
		                                          FactorySettings::LookSmoothingMax);
	}
	else if (Slider.Id.Equals(BrightnessSliderId, ESearchCase::IgnoreCase))
	{
		SettingsEdit.Brightness = FMath::Clamp(FMath::RoundToInt(Quantized), 0, 100);
	}
	else if (Slider.Id.Equals(ExposureSliderId, ESearchCase::IgnoreCase))
	{
		SettingsEdit.Exposure = FMath::Clamp(FMath::RoundToInt(Quantized), 0, 100);
	}
	else if (Slider.Id.Equals(MasterVolumeSliderId, ESearchCase::IgnoreCase))
	{
		SettingsEdit.MasterVolume = FMath::Clamp(FMath::RoundToInt(Quantized), 0, 100);
	}
	else if (Slider.Id.Equals(AmbientVolumeSliderId, ESearchCase::IgnoreCase))
	{
		SettingsEdit.AmbientVolume = FMath::Clamp(FMath::RoundToInt(Quantized), 0, 100);
	}
	else if (Slider.Id.Equals(MachineVolumeSliderId, ESearchCase::IgnoreCase))
	{
		SettingsEdit.MachineVolume = FMath::Clamp(FMath::RoundToInt(Quantized), 0, 100);
	}
	else if (Slider.Id.Equals(UIVolumeSliderId, ESearchCase::IgnoreCase))
	{
		SettingsEdit.UIVolume = FMath::Clamp(FMath::RoundToInt(Quantized), 0, 100);
	}
	else
	{
		return false;
	}

	PreviewSettingsEdit(FString::Printf(TEXT("slider %s"), *Slider.Id));
	UE_LOG(LogWorldMenu, Display, TEXT("[S22] slider %s -> %s (value=%.2f) dirty=1"), *Slider.Id,
	       *GetSliderValueLabel(Slider.Id), GetSliderValue(Slider.Id));
	return true;
}

float UFactoryMenuWidget::GetSliderValue(const FString& SliderId) const
{
	const FFactorySettingsData& Data = FactorySettings::Get();
	if (SliderId.Equals(LookSpeedSliderId, ESearchCase::IgnoreCase))
	{
		return Data.LookSpeed;
	}
	if (SliderId.Equals(LookSmoothingSliderId, ESearchCase::IgnoreCase))
	{
		return static_cast<float>(Data.LookSmoothing);
	}
	if (SliderId.Equals(BrightnessSliderId, ESearchCase::IgnoreCase))
	{
		return static_cast<float>(Data.Brightness);
	}
	if (SliderId.Equals(ExposureSliderId, ESearchCase::IgnoreCase))
	{
		return static_cast<float>(Data.Exposure);
	}
	if (SliderId.Equals(MasterVolumeSliderId, ESearchCase::IgnoreCase))
	{
		return static_cast<float>(Data.MasterVolume);
	}
	if (SliderId.Equals(AmbientVolumeSliderId, ESearchCase::IgnoreCase))
	{
		return static_cast<float>(Data.AmbientVolume);
	}
	if (SliderId.Equals(MachineVolumeSliderId, ESearchCase::IgnoreCase))
	{
		return static_cast<float>(Data.MachineVolume);
	}
	if (SliderId.Equals(UIVolumeSliderId, ESearchCase::IgnoreCase))
	{
		return static_cast<float>(Data.UIVolume);
	}
	return 0.0f;
}

FString UFactoryMenuWidget::GetSliderValueLabel(const FString& SliderId) const
{
	const FFactorySettingsData& Data = FactorySettings::Get();
	if (SliderId.Equals(LookSpeedSliderId, ESearchCase::IgnoreCase))
	{
		return FactorySettings::LookSpeedLabel(Data.LookSpeed);
	}
	if (SliderId.Equals(LookSmoothingSliderId, ESearchCase::IgnoreCase))
	{
		return FactorySettings::LookSmoothingLabel(Data.LookSmoothing);
	}
	if (SliderId.Equals(BrightnessSliderId, ESearchCase::IgnoreCase))
	{
		return FactorySettings::PercentLabel(Data.Brightness);
	}
	if (SliderId.Equals(ExposureSliderId, ESearchCase::IgnoreCase))
	{
		return FactorySettings::ExposureLabel(Data.Exposure);
	}
	if (SliderId.Equals(MasterVolumeSliderId, ESearchCase::IgnoreCase))
	{
		return FactorySettings::PercentLabel(Data.MasterVolume);
	}
	if (SliderId.Equals(AmbientVolumeSliderId, ESearchCase::IgnoreCase))
	{
		return FactorySettings::PercentLabel(Data.AmbientVolume);
	}
	if (SliderId.Equals(MachineVolumeSliderId, ESearchCase::IgnoreCase))
	{
		return FactorySettings::PercentLabel(Data.MachineVolume);
	}
	if (SliderId.Equals(UIVolumeSliderId, ESearchCase::IgnoreCase))
	{
		return FactorySettings::PercentLabel(Data.UIVolume);
	}
	return TEXT("—");
}

FVector2D UFactoryMenuWidget::GetSliderScreenPoint(const FString& SliderId, float Ratio) const
{
	const int32 Index = FindSliderIndex(SliderId);
	if (!Sliders.IsValidIndex(Index))
	{
		return FVector2D::ZeroVector;
	}
	const FMenuSliderMeta& Slider = Sliders[Index];
	const FVector2D Design(Slider.TrackPosition.X + Slider.TrackSize.X * FMath::Clamp(Ratio, 0.0f, 1.0f),
	                       Slider.TrackPosition.Y + Slider.TrackSize.Y * 0.5f);
	const_cast<UFactoryMenuWidget*>(this)->ForceLayoutPrepass();
	const FGeometry& Panel = GetCachedGeometry();
	if (Panel.GetLocalSize().X > 1.0f)
	{
		return Panel.LocalToAbsolute(Design);
	}
	return Design;
}

bool UFactoryMenuWidget::HandleSliderPress(const FVector2D& ScreenPosition)
{
	if (CurrentScreen != EFactoryMenuScreen::Settings)
	{
		return false;
	}
	FVector2D Local = ScreenPosition;
	const_cast<UFactoryMenuWidget*>(this)->ForceLayoutPrepass();
	const FGeometry& Panel = GetCachedGeometry();
	if (Panel.GetLocalSize().X > 1.0f)
	{
		Local = Panel.AbsoluteToLocal(ScreenPosition);
	}
	for (int32 Index = 0; Index < Sliders.Num(); ++Index)
	{
		const FMenuSliderMeta& Slider = Sliders[Index];
		if (Slider.Screen != CurrentScreen)
		{
			continue;
		}
		// S22：只命中当前分类的滑条（隐藏分类的滑条不参与鼠标命中）。
		if (Slider.Category != INDEX_NONE && Slider.Category != static_cast<int32>(CurrentCategory))
		{
			continue;
		}
		// 轨道横向各放宽 8 px、纵向放宽 16 px，鼠标好抓。
		const bool bInside =
		    Local.X >= Slider.TrackPosition.X - 8.0f &&
		    Local.X <= Slider.TrackPosition.X + Slider.TrackSize.X + 4.0f &&
		    Local.Y >= Slider.TrackPosition.Y - 16.0f &&
		    Local.Y <= Slider.TrackPosition.Y + Slider.TrackSize.Y + 16.0f;
		if (!bInside)
		{
			continue;
		}
		DraggingSlider = Index;
		ApplySliderFromScreenX(Index, ScreenPosition.X);
		return true;
	}
	return false;
}

void UFactoryMenuWidget::HandleSliderDrag(const FVector2D& ScreenPosition)
{
	if (DraggingSlider < 0)
	{
		return;
	}
	ApplySliderFromScreenX(DraggingSlider, ScreenPosition.X);
}

void UFactoryMenuWidget::EndSliderDrag()
{
	DraggingSlider = -1;
}

void UFactoryMenuWidget::ApplySliderFromScreenX(int32 SliderIndex, float ScreenX)
{
	if (!Sliders.IsValidIndex(SliderIndex))
	{
		return;
	}
	const FMenuSliderMeta& Slider = Sliders[SliderIndex];
	FVector2D Local(ScreenX, Slider.TrackPosition.Y + Slider.TrackSize.Y * 0.5f);
	const_cast<UFactoryMenuWidget*>(this)->ForceLayoutPrepass();
	const FGeometry& Panel = GetCachedGeometry();
	if (Panel.GetLocalSize().X > 1.0f)
	{
		Local = Panel.AbsoluteToLocal(FVector2D(ScreenX, Slider.TrackPosition.Y + Slider.TrackSize.Y * 0.5f));
	}
	const float Ratio =
	    FMath::Clamp((Local.X - Slider.TrackPosition.X) / FMath::Max(1.0f, Slider.TrackSize.X), 0.0f, 1.0f);
	SetSliderValue(Slider.Id, Slider.Min + Ratio * (Slider.Max - Slider.Min));
}

void UFactoryMenuWidget::AddButton(EFactoryMenuScreen Screen, const TCHAR* Id, const FString& Label,
                                   const FVector2D& Position, const FVector2D& Size, int32 FontSize)
{
	UCanvasPanel* Canvas = nullptr;
	switch (Screen)
	{
	case EFactoryMenuScreen::Main:
		Canvas = MainCanvas;
		break;
	case EFactoryMenuScreen::Pause:
		Canvas = PauseCanvas;
		break;
	case EFactoryMenuScreen::Settings:
		// S22：构建分类行时挂到对应分类 Canvas；标签/完成/恢复默认仍挂 SettingsCanvas。
		Canvas = bBuildingSettingsRows ? GetSettingsRowCanvas() : SettingsCanvas.Get();
		break;
	case EFactoryMenuScreen::Save:
		Canvas = SaveCanvas;
		break;
	case EFactoryMenuScreen::Load:
		Canvas = LoadCanvas;
		break;
	default:
		return;
	}
	if (Canvas == nullptr || WidgetTree == nullptr)
	{
		return;
	}

	FMenuButtonMeta Meta;
	Meta.Id = Id;
	Meta.Label = Label;
	Meta.Position = Position;
	Meta.Size = Size;
	Meta.Screen = Screen;
	Meta.FontSize = FontSize;
	Meta.Category = (Screen == EFactoryMenuScreen::Settings && bBuildingSettingsRows) ? BuildCategory
	                                                                                : INDEX_NONE;
	Meta.bChoice = Meta.Id.StartsWith(TEXT("set.")) && !Meta.Id.Equals(TEXT("set.back"));

	// S51c：主菜单 / 暂停页走「编号行 + 英文」的 Marathon 式标签按钮；其它页保持原样。
	const bool bHeroRow = (Screen == EFactoryMenuScreen::Main || Screen == EFactoryMenuScreen::Pause);
	int32 HeroNumber = 0;
	if (bHeroRow)
	{
		for (const FMenuButtonMeta& Existing : Buttons)
		{
			if (Existing.Screen == Screen)
			{
				++HeroNumber;
			}
		}
		++HeroNumber;
	}

	Meta.Border = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),
	                                                   *FString::Printf(TEXT("Btn_%s"), *Meta.Id.Replace(TEXT("."), TEXT("_"))));
	if (Meta.Border != nullptr)
	{
		// S27：外层 1 px 细线框 + 内层深色底（不再用大块实心按钮）。
		Meta.Edge = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(),
		    *FString::Printf(TEXT("BtnEdge_%s"), *Meta.Id.Replace(TEXT("."), TEXT("_"))));
		if (Meta.Edge != nullptr)
		{
			Meta.Edge->SetBrushColor(FactoryUI::ColorPanelEdgeDim);
			Meta.Edge->SetPadding(FMargin(FactoryUI::FrameLineThickness));
			Meta.Edge->SetVisibility(ESlateVisibility::HitTestInvisible);
			if (UCanvasPanelSlot* EdgeSlot = Canvas->AddChildToCanvas(Meta.Edge))
			{
				EdgeSlot->SetAnchors(FAnchors(0.0f, 0.0f));
				EdgeSlot->SetPosition(Position);
				EdgeSlot->SetSize(Size);
				EdgeSlot->SetAutoSize(false);
				EdgeSlot->SetZOrder(3);
			}
		}
		Meta.Border->SetBrushColor(ButtonColor);
		Meta.Border->SetPadding(bHeroRow ? FMargin(72.0f, 7.0f, 176.0f, 7.0f) : FMargin(14.0f, 7.0f));
		Meta.Border->SetVisibility(ESlateVisibility::HitTestInvisible);
		if (Meta.Edge != nullptr)
		{
			Meta.Edge->SetContent(Meta.Border);
		}
		Meta.Text = FactoryUI::MakeText(WidgetTree, *FString::Printf(TEXT("BtnText_%s"), *Meta.Id.Replace(TEXT("."), TEXT("_"))),
		                                FontSize, FactoryUI::ColorText);
		if (Meta.Text != nullptr)
		{
			const FString CleanLabel = FactoryUI::StripParenthetical(Label);
			Meta.Text->SetText(FText::FromString(CleanLabel.IsEmpty() ? Label : CleanLabel));
			Meta.Text->SetAutoWrapText(false);
			if (bHeroRow)
			{
				Meta.Text->SetFont(FactoryUI::MakeHeavyFont(FontSize));
				Meta.Text->SetColorAndOpacity(FSlateColor(FactoryUI::ColorText));
				Meta.Text->SetJustification(ETextJustify::Left);
			}
			else
			{
				Meta.Text->SetJustification(ETextJustify::Center);
			}
			Meta.Border->SetContent(Meta.Text);
		}

		if (bHeroRow && Meta.Text != nullptr)
		{
			// 编号（01/02…）与右侧英文小字：两块独立文字挂在按钮画布上，
			// 不参与命中（点击仍由 FindButtonAt 按 Position/Size 算）。
			const FString NumberText = FString::Printf(TEXT("%02d"), HeroNumber);
			Meta.IndexText = FactoryUI::MakeText(
			    WidgetTree, *FString::Printf(TEXT("BtnNum_%s"), *Meta.Id.Replace(TEXT("."), TEXT("_"))),
			    13, FactoryUI::ColorAmber);
			auto PlaceDecor = [&](UTextBlock* Block, const FVector2D& Offset, const FVector2D& DecorSize,
			                      ETextJustify::Type Justify)
			{
				if (Block == nullptr)
				{
					return;
				}
				Block->SetJustification(Justify);
				Block->SetVisibility(ESlateVisibility::HitTestInvisible);
				if (UCanvasPanelSlot* Slot = Canvas->AddChildToCanvas(Block))
				{
					Slot->SetAnchors(FAnchors(0.0f, 0.0f));
					Slot->SetPosition(Position + Offset);
					Slot->SetSize(DecorSize);
					Slot->SetAutoSize(false);
					Slot->SetZOrder(4);
				}
			};

			if (Meta.IndexText != nullptr)
			{
				Meta.IndexText->SetText(FText::FromString(NumberText));
				PlaceDecor(Meta.IndexText, FVector2D(22.0f, (Size.Y - 20.0f) * 0.5f),
				           FVector2D(40.0f, 20.0f), ETextJustify::Left);
			}
		}
		if (Meta.Edge == nullptr)
		{
			if (UCanvasPanelSlot* ButtonSlot = Canvas->AddChildToCanvas(Meta.Border))
			{
				ButtonSlot->SetAnchors(FAnchors(0.0f, 0.0f));
				ButtonSlot->SetPosition(Position);
				ButtonSlot->SetSize(Size);
				ButtonSlot->SetAutoSize(false);
				ButtonSlot->SetZOrder(3);
			}
		}
	}
	Buttons.Add(Meta);
}

UTextBlock* UFactoryMenuWidget::AddText(EFactoryMenuScreen Screen, const FString& Text, const FVector2D& Position,
                                       const FVector2D& Size, int32 FontSize, const FLinearColor& Color,
                                       ETextJustify::Type Justify)
{
	static int32 TextCounter = 0;
	UCanvasPanel* Canvas = nullptr;
	switch (Screen)
	{
	case EFactoryMenuScreen::Main:
		Canvas = MainCanvas;
		break;
	case EFactoryMenuScreen::Pause:
		Canvas = PauseCanvas;
		break;
	case EFactoryMenuScreen::Settings:
		Canvas = bBuildingSettingsRows ? GetSettingsRowCanvas() : SettingsCanvas.Get();
		break;
	case EFactoryMenuScreen::Save:
		Canvas = SaveCanvas;
		break;
	case EFactoryMenuScreen::Load:
		Canvas = LoadCanvas;
		break;
	default:
		return nullptr;
	}
	if (Canvas == nullptr || WidgetTree == nullptr)
	{
		return nullptr;
	}
	UTextBlock* Block = FactoryUI::MakeText(
	    WidgetTree, *FString::Printf(TEXT("MenuText_%d"), TextCounter++), FontSize, Color);
	if (Block == nullptr)
	{
		return nullptr;
	}
	// 玩家可见文案统一去掉括号里的说明（「完成（保存并返回）」→「完成」）。
	const FString CleanText = FactoryUI::StripParenthetical(Text);
	Block->SetText(FText::FromString(CleanText.IsEmpty() ? Text : CleanText));
	Block->SetJustification(Justify);
	Block->SetAutoWrapText(false);
	Block->SetVisibility(ESlateVisibility::HitTestInvisible);
	if (UCanvasPanelSlot* TextSlot = Canvas->AddChildToCanvas(Block))
	{
		TextSlot->SetAnchors(FAnchors(0.0f, 0.0f));
		TextSlot->SetPosition(Position);
		TextSlot->SetSize(Size);
		TextSlot->SetAutoSize(false);
		TextSlot->SetZOrder(2);
	}
	return Block;
}

FString UFactoryMenuWidget::GetScreenName() const
{
	switch (CurrentScreen)
	{
	case EFactoryMenuScreen::Main:
		return TEXT("main");
	case EFactoryMenuScreen::Pause:
		return TEXT("pause");
	case EFactoryMenuScreen::Settings:
		return TEXT("settings");
	case EFactoryMenuScreen::Save:
		return TEXT("save");
	case EFactoryMenuScreen::Load:
		return TEXT("load");
	default:
		return TEXT("none");
	}
}

void UFactoryMenuWidget::ShowScreen(EFactoryMenuScreen Screen)
{
	// S51：记下换页前是谁，用来判断「是不是刚切进主菜单」（决定要不要重播主菜单演出）。
	const EFactoryMenuScreen PreviousScreen = CurrentScreen;
	if (!bLayoutBuilt)
	{
		BuildLayout();
	}
	if (CurrentScreen == EFactoryMenuScreen::None)
	{
		SetVisibility(ESlateVisibility::Visible);
	}
	CurrentScreen = Screen;
	if (RootBorder != nullptr)
	{
		RootBorder->SetBrushColor(Screen == EFactoryMenuScreen::Main ? TitleScrimColor : OverlayColor);
	}
	// S44：标题页是「开始界面」，不是暂停面板 —— HUD 收起，露出干净的世界背景；
	// 暂停/设置/存读档仍按 S10.4 约定保留 HUD。关菜单时恢复 HUD 原来的可见性。
	if (AFactoryPlayerController* MenuPC = GetFactoryPC())
	{
		if (UFactoryHUDWidget* Hud = MenuPC->GetHudWidget())
		{
			if (Screen == EFactoryMenuScreen::Main)
			{
				if (!bHudHiddenByMenu)
				{
					SavedHudVisibility = Hud->GetVisibility();
					bHudHiddenByMenu = true;
				}
				Hud->SetVisibility(ESlateVisibility::Collapsed);
			}
			else if (bHudHiddenByMenu)
			{
				Hud->SetVisibility(SavedHudVisibility);
				bHudHiddenByMenu = false;
			}
		}
	}
	// S44：标题页用自己的世界镜头（抬高 + 缓慢环视）；其它页/关菜单还原第一人称。
	if (Screen == EFactoryMenuScreen::Main)
	{
		ApplyStartCamera();
	}
	else
	{
		RestoreStartCamera();
	}
	if (MainCanvas != nullptr)
	{
		MainCanvas->SetVisibility(Screen == EFactoryMenuScreen::Main ? ESlateVisibility::Visible
		                                                            : ESlateVisibility::Collapsed);
	}
	if (PauseCanvas != nullptr)
	{
		PauseCanvas->SetVisibility(Screen == EFactoryMenuScreen::Pause ? ESlateVisibility::Visible
		                                                              : ESlateVisibility::Collapsed);
	}
	if (SettingsCanvas != nullptr)
	{
		SettingsCanvas->SetVisibility(Screen == EFactoryMenuScreen::Settings ? ESlateVisibility::Visible
		                                                                    : ESlateVisibility::Collapsed);
	}
	if (SaveCanvas != nullptr)
	{
		SaveCanvas->SetVisibility(Screen == EFactoryMenuScreen::Save ? ESlateVisibility::Visible
		                                                              : ESlateVisibility::Collapsed);
	}
	if (LoadCanvas != nullptr)
	{
		LoadCanvas->SetVisibility(Screen == EFactoryMenuScreen::Load ? ESlateVisibility::Visible
		                                                              : ESlateVisibility::Collapsed);
	}
	// S13.2：换页即清掉「再点一次确认」，避免上一页的待确认状态带到下一页。
	ClearSlotConfirmation();
	SetMenuPause(true);
	RefreshSettings();
	if (CursorMarker != nullptr)
	{
		CursorMarker->SetVisibility(Screen != EFactoryMenuScreen::None
		                                ? ESlateVisibility::HitTestInvisible
		                                : ESlateVisibility::Collapsed);
	}
	if (Screen == EFactoryMenuScreen::Save || Screen == EFactoryMenuScreen::Load)
	{
		RefreshSlotRows();
	}
	// S51c：主菜单/暂停页默认选中第一行，键盘/离屏截图都能看到琥珀高亮；
	// 鼠标移入后由 NativeOnMouseMove 的命中结果接管。
	if (Screen == EFactoryMenuScreen::Main || Screen == EFactoryMenuScreen::Pause)
	{
		for (int32 Index = 0; Index < Buttons.Num(); ++Index)
		{
			if (Buttons[Index].Screen == Screen && Buttons[Index].Border != nullptr)
			{
				HoveredIndex = Index;
				break;
			}
		}
	}
	UpdateButtonColors();
	if (AFactoryPlayerController* PC = GetFactoryPC())
	{
		PC->SyncInputMode();
	}
	LastNavLine = FString::Printf(TEXT("screen=%s paused=%d"), *GetScreenName(), bPausedGame ? 1 : 0);
	UE_LOG(LogWorldMenu, Display, TEXT("[S10.4] menu open: %s"), *LastNavLine);

	// S51：每次真正切进主菜单才重播一次演出（页面之间来回切不会重复重播 ——
	// 副标题打字机/开机自检/标题故障都靠这个「上一屏不是 Main」判断去重）。
	if (Screen == EFactoryMenuScreen::Main && PreviousScreen != EFactoryMenuScreen::Main)
	{
		StartMainMenuEffects();
	}
	else if (PreviousScreen == EFactoryMenuScreen::None && FxLayer != nullptr)
	{
		// 从「关着」直接开到暂停/设置页（游戏内 Pause）：只来一下开机揭开，不重播主菜单那套演出。
		FxLayer->PlayBoot(0.9f);
	}
}

void UFactoryMenuWidget::OpenMainMenu()
{
	// S51：回主菜单直接换页（转场 wipe 已移除）。
	RequestScreen(EFactoryMenuScreen::Main);
}

void UFactoryMenuWidget::OpenPauseMenu()
{
	ShowScreen(EFactoryMenuScreen::Pause);
}

void UFactoryMenuWidget::OpenSettings(EFactoryMenuScreen ReturnScreen)
{
	SettingsReturnScreen = ReturnScreen == EFactoryMenuScreen::None ? EFactoryMenuScreen::Main : ReturnScreen;

	// S22（Minecraft 语义）：打开设置 = 从磁盘读回已保存值并应用，丢弃上次未保存的
	// 临时预览；baseline 记已保存值，defaults 记「恢复默认」的 factory defaults。
	FactorySettings::LoadSavedAndApply(this);
	SettingsBaseline = FactorySettings::Get();
	SettingsDefaults = FactorySettings::Defaults();
	SettingsEdit = SettingsBaseline;
	bSettingsDirty = false;
	CurrentCategory = EFactorySettingsCategory::Video;

	// S51：主菜单 → 设置走 wipe 转场（真正的 ShowScreen 在 0.22s 后的 NativeTick 里）。
	RequestScreen(EFactoryMenuScreen::Settings);
	ApplySettingsCategoryVisibility();
	RefreshSettings();
	UE_LOG(LogWorldMenu, Display,
	       TEXT("[S22] settings open: category=%s dirty=0 baseline=\"%s\" defaults=\"%s\""),
	       *GetSettingsCategoryName(), *GetSettingsBaselineSummary(), *GetSettingsDefaultsSummary());
}

void UFactoryMenuWidget::SelectSettingsCategory(int32 CategoryIndex)
{
	// S51 验收/截图：不点按钮，直接切分类（0 视频 / 1 音频 / 2 控制 / 3 语言 / 4 界面）。
	CurrentCategory = static_cast<EFactorySettingsCategory>(FMath::Clamp(CategoryIndex, 0, 4));
	ApplySettingsCategoryVisibility();
	RefreshSettings();
	UE_LOG(LogWorldMenu, Display, TEXT("[S51] settings category -> %s"), *GetSettingsCategoryName());
}

void UFactoryMenuWidget::OpenSaveMenu()
{
	// S51：暂停 → 存档子面板走 wipe 转场。
	RequestScreen(EFactoryMenuScreen::Save);
	SetStatusLine(TEXT("选择槽位保存：空槽直接写入，已有存档需要再点一次确认覆盖。"));
	RefreshSlotRows();
	UE_LOG(LogWorldMenu, Display, TEXT("[S13.2] save panel open: slots=%d"), FactorySaveSlots::NumSlots);
}

void UFactoryMenuWidget::OpenLoadMenu()
{
	// S51：暂停 → 读档子面板走 wipe 转场。
	RequestScreen(EFactoryMenuScreen::Load);
	SetStatusLine(TEXT("选择槽位读取：再点一次确认；损坏/缺失槽会显示「不可用」，不会加载。"));
	RefreshSlotRows();
	UE_LOG(LogWorldMenu, Display, TEXT("[S13.2] load panel open: slots=%d"), FactorySaveSlots::NumSlots);
}

void UFactoryMenuWidget::BackToPauseMenu()
{
	if (!IsSlotSubScreen())
	{
		return;
	}
	const FString From = GetScreenName();
	ClearSlotConfirmation();
	// S51：存/读档 → 暂停菜单走 wipe 转场。
	RequestScreen(EFactoryMenuScreen::Pause);
	SetStatusLine(TEXT("已返回暂停菜单。"));
	UE_LOG(LogWorldMenu, Display, TEXT("[S13.2] back to pause menu (from=%s)"), *From);
}

void UFactoryMenuWidget::SetMenuPause(bool bPause)
{
	bPausedGame = bPause;
	if (UGameplayStatics::IsGamePaused(this) == bPause)
	{
		return;
	}
	UGameplayStatics::SetGamePaused(this, bPause);
	UE_LOG(LogWorldMenu, Display, TEXT("[S10.4] SetGamePaused(%d)"), bPause ? 1 : 0);
}

void UFactoryMenuWidget::BackFromSettings()
{
	ConfirmSettingsAndBack();
}

void UFactoryMenuWidget::ConfirmSettingsAndBack()
{
	if (CurrentScreen != EFactoryMenuScreen::Settings)
	{
		return;
	}
	// Minecraft：Done / Esc 都保存并返回上一级；没有取消/还原。
	FactorySettings::Commit(this);
	bSettingsDirty = false;
	const EFactoryMenuScreen Back = SettingsReturnScreen;
	const FString Saved = FactorySettings::FullSummaryLine();
	LastActionText = FString::Printf(TEXT("设置已保存（完成/Esc）-> %s"), *Saved);
	// S51：设置页 → 上一级走 wipe 转场（set.done / set.back / Esc 都到这里）。
	RequestScreen(Back);
	UE_LOG(LogWorldMenu, Display, TEXT("[S22] settings DONE (save+close): back=%s saved=\"%s\""),
	       *GetScreenName(), *Saved);
}

void UFactoryMenuWidget::ApplyCategoryDefaults(EFactorySettingsCategory Category)
{
	switch (Category)
	{
	case EFactorySettingsCategory::Video:
		SettingsEdit.WindowMode = SettingsDefaults.WindowMode;
		SettingsEdit.ResolutionIndex = SettingsDefaults.ResolutionIndex;
		SettingsEdit.Quality = SettingsDefaults.Quality;
		SettingsEdit.Brightness = SettingsDefaults.Brightness;
		SettingsEdit.Exposure = SettingsDefaults.Exposure;
		SettingsEdit.GIMode = SettingsDefaults.GIMode;
		SettingsEdit.VSync = SettingsDefaults.VSync;
		break;
	case EFactorySettingsCategory::Audio:
		SettingsEdit.MasterVolume = SettingsDefaults.MasterVolume;
		SettingsEdit.AmbientVolume = SettingsDefaults.AmbientVolume;
		SettingsEdit.MachineVolume = SettingsDefaults.MachineVolume;
		SettingsEdit.UIVolume = SettingsDefaults.UIVolume;
		break;
	case EFactorySettingsCategory::Controls:
		SettingsEdit.LookSpeed = SettingsDefaults.LookSpeed;
		SettingsEdit.LookSmoothing = SettingsDefaults.LookSmoothing;
		SettingsEdit.InvertY = SettingsDefaults.InvertY;
		SettingsEdit.MouseSensitivity =
		    FMath::Clamp(FMath::RoundToInt(SettingsEdit.LookSpeed * 100.0f), 25, 200);
		break;
	case EFactorySettingsCategory::Language:
		SettingsEdit.Language = SettingsDefaults.Language;
		break;
	case EFactorySettingsCategory::UI:
		// S51：「界面」两类不写 FFactorySettingsData，恢复默认不动特效档位（没有 factory default 一说）。
		break;
	}
}

void UFactoryMenuWidget::RestoreCurrentCategoryDefaults()
{
	ApplyCategoryDefaults(CurrentCategory);
	PreviewSettingsEdit(TEXT("restore current category defaults"));
	LastActionText = FString::Printf(TEXT("恢复默认（%s）—— 未保存，完成/Esc 才写入"),
	                                 *GetSettingsCategoryName());
	UE_LOG(LogWorldMenu, Display, TEXT("[S22] restore defaults (%s) previewed (not saved): %s"),
	       *GetSettingsCategoryName(), *FactorySettings::FullSummaryLine());
}

void UFactoryMenuWidget::DiscardSettingsChanges()
{
	SettingsEdit = SettingsBaseline;
	bSettingsDirty = false;
	FactorySettings::Preview(SettingsEdit, this);
	SettingsStatusLine = TEXT("已丢弃未保存改动（内部/验收用；UI 没有取消按钮）");
	RefreshSettings();
	UE_LOG(LogWorldMenu, Display, TEXT("[S22] discard unsaved changes -> baseline=\"%s\""),
	       *GetSettingsBaselineSummary());
}

void UFactoryMenuWidget::PreviewSettingsEdit(const FString& Reason)
{
	FactorySettings::Preview(SettingsEdit, this);
	bSettingsDirty = true;
	RefreshSettings();
	UE_LOG(LogWorldMenu, Display, TEXT("[S22] edit preview (%s): dirty=1 status=\"%s\""), *Reason,
	       *SettingsStatusLine);
}

void UFactoryMenuWidget::RefreshSettingsControlLabels()
{
	// 循环/开关按钮的 label 永远显示「当前值」；点击后由 ExecuteAction 改值并刷新。
	SetButtonLabel(TEXT("set.video.window"),
	               FString::Printf(TEXT("%s  >"), *FactorySettings::WindowModeLabel(SettingsEdit.WindowMode)));
	SetButtonLabel(TEXT("set.video.resolution"),
	               FString::Printf(TEXT("%s  >"), *FactorySettings::ResolutionLabel(SettingsEdit.ResolutionIndex)));
	SetButtonLabel(TEXT("set.video.quality"),
	               FString::Printf(TEXT("%s  >"), *FactorySettings::QualityLabel(SettingsEdit.Quality)));
	SetButtonLabel(TEXT("set.video.vsync"),
	               FString::Printf(TEXT("%s  >"), *FactorySettings::OnOffLabel(SettingsEdit.VSync)));
	SetButtonLabel(TEXT("set.video.gi"),
	               FString::Printf(TEXT("%s  >"), *FactorySettings::GIModeLabel(SettingsEdit.GIMode)));
	SetButtonLabel(TEXT("set.ctrl.inverty"),
	               FString::Printf(TEXT("%s  >"), *FactorySettings::OnOffLabel(SettingsEdit.InvertY)));
	SetButtonLabel(TEXT("set.language"),
	               FString::Printf(TEXT("%s  >"), *FactorySettings::LanguageLabel(SettingsEdit.Language)));
	// S51：「界面」两行跟 FactoryUI::Fx 的全局状态走（即时生效，不经过 SettingsEdit）。
	SetButtonLabel(TEXT("set.ui.fxlevel"),
	               FString::Printf(TEXT("%s  >"), *FactoryUI::Fx::LevelLabel(FactoryUI::Fx::GetLevel())));
	SetButtonLabel(TEXT("set.ui.reduce"),
	               FString::Printf(TEXT("%s  >"), *FactorySettings::OnOffLabel(FactoryUI::Fx::ReduceMotion() ? 1 : 0)));
}

void UFactoryMenuWidget::RefreshSettingsStatus()
{
	if (bSettingsDirty)
	{
		SettingsStatusLine = TEXT("● 未保存的更改 —— 点「完成」保存并返回（没有取消）");
	}
	else
	{
		SettingsStatusLine = TEXT("已保存 —— 与 GameUserSettings.ini 一致");
	}
	if (SettingsStatusText != nullptr)
	{
		SettingsStatusText->SetText(FText::FromString(FactoryUI::StripParenthetical(SettingsStatusLine)));
		SettingsStatusText->SetColorAndOpacity(FSlateColor(bSettingsDirty ? FactoryUI::ColorAmber
		                                                                : FactoryUI::ColorDim));
	}
}

FString UFactoryMenuWidget::GetSettingsCategoryName() const
{
	switch (CurrentCategory)
	{
	case EFactorySettingsCategory::Video:
		return TEXT("video");
	case EFactorySettingsCategory::Audio:
		return TEXT("audio");
	case EFactorySettingsCategory::Controls:
		return TEXT("controls");
	case EFactorySettingsCategory::Language:
		return TEXT("language");
	case EFactorySettingsCategory::UI:
		return TEXT("ui");
	default:
		return TEXT("video");
	}
}

FString UFactoryMenuWidget::GetSettingsBaselineSummary() const
{
	return FactorySettings::FormatFullLine(SettingsBaseline);
}

FString UFactoryMenuWidget::GetSettingsDefaultsSummary() const
{
	return FactorySettings::FormatFullLine(SettingsDefaults);
}

FString UFactoryMenuWidget::GetSettingsEditSummary() const
{
	return FactorySettings::FullSummaryLine();
}

FString UFactoryMenuWidget::GetKeyListSummary() const
{
	// S27：与 H 帮助同一份 FactoryKeys 表（不再各写一份长文）。
	return FactoryKeys::FormatFlatLine();
}

void UFactoryMenuWidget::CloseMenus()
{
	CurrentScreen = EFactoryMenuScreen::None;
	HoveredIndex = -1;
	PendingSlotButtonId.Reset();
	// S51：关菜单时丢掉还没落地的转场换页，否则关掉 0.22s 后又把菜单弹回来。
	PendingScreen = EFactoryMenuScreen::None;
	PendingScreenDelay = 0.0f;
	RestoreStartCamera();
	if (bHudHiddenByMenu)
	{
		if (AFactoryPlayerController* MenuPC = GetFactoryPC())
		{
			if (UFactoryHUDWidget* Hud = MenuPC->GetHudWidget())
			{
				Hud->SetVisibility(SavedHudVisibility);
			}
		}
		bHudHiddenByMenu = false;
	}
	SetMenuPause(false);
	SetVisibility(ESlateVisibility::Collapsed);
	if (AFactoryPlayerController* PC = GetFactoryPC())
	{
		PC->SyncInputMode();
	}
	LastNavLine = TEXT("screen=none paused=0");
	UE_LOG(LogWorldMenu, Display, TEXT("[S10.4] menu closed (%s)"), *LastActionText);
}

AFactoryPlayerController* UFactoryMenuWidget::GetFactoryPC() const
{
	return Cast<AFactoryPlayerController>(GetOwningPlayer());
}

bool UFactoryMenuWidget::FindButtonAt(const FVector2D& ScreenPosition, int32& OutIndex) const
{
	OutIndex = INDEX_NONE;
	if (!bLayoutBuilt)
	{
		return false;
	}
	FVector2D Local = ScreenPosition;
	const_cast<UFactoryMenuWidget*>(this)->ForceLayoutPrepass();
	const FGeometry& Panel = GetCachedGeometry();
	if (Panel.GetLocalSize().X > 1.0f)
	{
		Local = Panel.AbsoluteToLocal(ScreenPosition);
	}
	for (int32 Index = 0; Index < Buttons.Num(); ++Index)
	{
		const FMenuButtonMeta& Meta = Buttons[Index];
		if (Meta.Screen != CurrentScreen)
		{
			continue;
		}
		// S22：设置页只命中当前分类的行控件；标签/完成/恢复默认 Category=-1 始终可点。
		if (CurrentScreen == EFactoryMenuScreen::Settings && Meta.Category != INDEX_NONE &&
		    Meta.Category != static_cast<int32>(CurrentCategory))
		{
			continue;
		}
		if (Local.X >= Meta.Position.X && Local.X <= Meta.Position.X + Meta.Size.X && Local.Y >= Meta.Position.Y &&
		    Local.Y <= Meta.Position.Y + Meta.Size.Y)
		{
			OutIndex = Index;
			return true;
		}
	}
	return false;
}

FVector2D UFactoryMenuWidget::GetButtonScreenCenter(const FString& ButtonId) const
{
	const int32 Index = FindButtonIndex(ButtonId);
	if (!Buttons.IsValidIndex(Index))
	{
		return FVector2D::ZeroVector;
	}
	const FMenuButtonMeta& Meta = Buttons[Index];
	const FVector2D DesignCenter = Meta.Position + Meta.Size * 0.5f;
	const_cast<UFactoryMenuWidget*>(this)->ForceLayoutPrepass();
	const FGeometry& Panel = GetCachedGeometry();
	if (Panel.GetLocalSize().X > 1.0f)
	{
		return Panel.LocalToAbsolute(DesignCenter);
	}
	return DesignCenter;
}

int32 UFactoryMenuWidget::FindButtonIndex(const FString& ButtonId) const
{
	for (int32 Index = 0; Index < Buttons.Num(); ++Index)
	{
		if (Buttons[Index].Id.Equals(ButtonId, ESearchCase::IgnoreCase))
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

FString UFactoryMenuWidget::GetButtonLabel(const FString& ButtonId) const
{
	const int32 Index = FindButtonIndex(ButtonId);
	return Buttons.IsValidIndex(Index) ? Buttons[Index].Label : FString();
}

bool UFactoryMenuWidget::HandleClickAtScreenPosition(const FVector2D& ScreenPosition)
{
	if (!IsOpen())
	{
		return false;
	}
	int32 Index = INDEX_NONE;
	if (!FindButtonAt(ScreenPosition, Index) || !Buttons.IsValidIndex(Index))
	{
		return false;
	}
	const FString Id = Buttons[Index].Id;
	ExecuteAction(Id);
	return true;
}

bool UFactoryMenuWidget::ClickButton(const FString& ButtonId)
{
	const int32 Index = FindButtonIndex(ButtonId);
	if (!Buttons.IsValidIndex(Index))
	{
		UE_LOG(LogWorldMenu, Warning, TEXT("[S10.4] click unknown button: %s"), *ButtonId);
		return false;
	}
	const EFactoryMenuScreen Screen = Buttons[Index].Screen;
	if (CurrentScreen != Screen)
	{
		switch (Screen)
		{
		case EFactoryMenuScreen::Main:
			OpenMainMenu();
			break;
		case EFactoryMenuScreen::Pause:
			OpenPauseMenu();
			break;
		case EFactoryMenuScreen::Settings:
			OpenSettings(CurrentScreen == EFactoryMenuScreen::Pause ? EFactoryMenuScreen::Pause
			                                                       : EFactoryMenuScreen::Main);
			break;
		case EFactoryMenuScreen::Save:
			OpenSaveMenu();
			break;
		case EFactoryMenuScreen::Load:
			OpenLoadMenu();
			break;
		default:
			return false;
		}
	}
	// S22：验收命令按 id 点设置页任意分类的控件时，先切到该分类（与手点同一条路径）。
	if (CurrentScreen == EFactoryMenuScreen::Settings && Buttons[Index].Category != INDEX_NONE &&
	    Buttons[Index].Category != static_cast<int32>(CurrentCategory))
	{
		ShowSettingsCategory(static_cast<EFactorySettingsCategory>(Buttons[Index].Category));
	}
	const FVector2D Center = GetButtonScreenCenter(ButtonId);
	UE_LOG(LogWorldMenu, Display, TEXT("[S10.4] click button=%s label=\"%s\" center=(%.1f,%.1f)"), *ButtonId,
	       *Buttons[Index].Label, Center.X, Center.Y);
	return HandleClickAtScreenPosition(Center);
}

void UFactoryMenuWidget::ExecuteAction(const FString& ButtonId)
{
	AFactoryPlayerController* PC = GetFactoryPC();
	USimSubsystem* Sim = USimSubsystem::Get(this);
	FString HudToast;
	FString Detail;

	UE_LOG(LogWorldMenu, Display, TEXT("[S10.4] menu action: %s"), *ButtonId);
	LastActionText = FString::Printf(TEXT("action=%s"), *ButtonId);
	FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Click); // S31: every menu/UI button click

	if (ButtonId == TEXT("main.new"))
	{
		if (PC != nullptr)
		{
			// S44：开始游戏 —— 有存档就载入最新存档；没有存档就用随机种子新建世界。
			const FString LatestSlot = FindLatestSaveSlotId();
			if (!LatestSlot.IsEmpty())
			{
				FString LoadMessage;
				const bool bLoaded = PC->LoadSaveSlotFromUI(LatestSlot, LoadMessage);
				HudToast = PC->GetHudWidget() != nullptr ? PC->GetHudWidget()->GetToastLine() : LoadMessage;
				Detail = FString::Printf(TEXT("开始游戏：载入最新存档 %s（%s）toast=\"%s\""),
				                         *FactorySaveSlots::DisplayName(LatestSlot), *LoadMessage, *HudToast);
			}
			else
			{
				StartNewWorldWithSeed(0);
				Detail = FString::Printf(TEXT("开始游戏：无存档 → 随机种子新世界 · %s"),
				                         Sim != nullptr ? *Sim->GetPlayStatusText() : TEXT("no sim"));
			}
		}
	}
	else if (ButtonId == TEXT("main.settings"))
	{
		OpenSettings(EFactoryMenuScreen::Main);
		Detail = TEXT("打开设置（返回=主菜单）");
	}
	// S27：主菜单/暂停菜单的键位帮助入口（与 H 同一浮层；浮层 Z=20 可盖住菜单）。
	else if (ButtonId == TEXT("main.help") || ButtonId == TEXT("pause.help"))
	{
		Detail = TEXT("键位帮助浮层（H / Esc / 点击关闭）");
		if (PC != nullptr)
		{
			PC->ToggleHelp();
		}
	}
	else if (ButtonId == TEXT("main.quit") || ButtonId == TEXT("pause.quit"))
	{
		Detail = TEXT("退出游戏（先写一次 Auto）");
		UE_LOG(LogWorldMenu, Display, TEXT("[S10.4] quit requested via flow"));
		if (PC != nullptr)
		{
			PC->QuitGameWithAutoSave();
		}
	}
	else if (ButtonId == TEXT("pause.resume"))
	{
		Detail = TEXT("继续游戏：状态机 resume");
		if (PC != nullptr)
		{
			PC->ResumeGame();
		}
	}
	else if (ButtonId == TEXT("pause.save"))
	{
		// S13.2：不再直接 QuickSave（K 等价），打开 4 槽位存档面板。
		OpenSaveMenu();
		Detail = TEXT("打开存档面板：3 手动槽 + 1 自动槽（空槽直存/已有槽二次确认）");
	}
	else if (ButtonId == TEXT("pause.load"))
	{
		// S13.2：不再直接 QuickLoad（L 等价），打开 4 槽位读档面板。
		OpenLoadMenu();
		Detail = TEXT("打开读档面板：3 手动槽 + 1 自动槽（二次点击确认读取）");
	}
	else if (ButtonId.StartsWith(TEXT("save.slot.")) || ButtonId.StartsWith(TEXT("load.slot.")))
	{
		const bool bLoad = ButtonId.StartsWith(TEXT("load."));
		const int32 SlotIndexValue = FCString::Atoi(*ButtonId.RightChop(10));
		HandleSlotClick(bLoad, SlotIndexValue);
	}
	else if (ButtonId == TEXT("save.back") || ButtonId == TEXT("load.back"))
	{
		const bool bWasLoad = ButtonId.StartsWith(TEXT("load."));
		BackToPauseMenu();
		Detail = FString::Printf(TEXT("%s面板返回暂停菜单"), bWasLoad ? TEXT("读档") : TEXT("存档"));
	}
	else if (ButtonId == TEXT("pause.settings"))
	{
		OpenSettings(EFactoryMenuScreen::Pause);
		Detail = TEXT("打开设置（返回=暂停菜单）");
	}
	else if (ButtonId == TEXT("pause.main"))
	{
		Detail = TEXT("回主菜单（经状态机，仍暂停）");
		if (PC != nullptr)
		{
			PC->ReturnToMainMenu();
		}
	}
	else if (ButtonId.StartsWith(TEXT("set.tab.")))
	{
		const int32 Tab = FMath::Clamp(FCString::Atoi(*ButtonId.RightChop(8)), 0, 4);
		ShowSettingsCategory(static_cast<EFactorySettingsCategory>(Tab));
		Detail = FString::Printf(TEXT("设置分类 -> %s"), *GetSettingsCategoryName());
	}
	else if (ButtonId == TEXT("set.done"))
	{
		// 完成 = 保存并返回（与 Esc 完全同一条路径）。
		ConfirmSettingsAndBack();
	}
	else if (ButtonId == TEXT("set.back"))
	{
		// 兼容旧 id：S22 起「返回」也等于 Done，没有取消。
		ConfirmSettingsAndBack();
	}
	else if (ButtonId == TEXT("set.restore"))
	{
		RestoreCurrentCategoryDefaults();
		Detail = FString::Printf(TEXT("恢复默认（%s）预览，未保存"), *GetSettingsCategoryName());
	}
	else if (ButtonId == TEXT("set.video.window"))
	{
		SettingsEdit = FactorySettings::Get();
		SettingsEdit.WindowMode = SettingsEdit.WindowMode == 1 ? 0 : 1;
		PreviewSettingsEdit(TEXT("cycle window mode"));
		Detail = FString::Printf(TEXT("窗口模式 -> %s"), *FactorySettings::WindowModeLabel(SettingsEdit.WindowMode));
	}
	else if (ButtonId == TEXT("set.video.resolution"))
	{
		SettingsEdit = FactorySettings::Get();
		SettingsEdit.ResolutionIndex = (SettingsEdit.ResolutionIndex + 1) % 3;
		PreviewSettingsEdit(TEXT("cycle resolution"));
		Detail = FString::Printf(TEXT("分辨率 -> %s"), *FactorySettings::ResolutionLabel(SettingsEdit.ResolutionIndex));
	}
	else if (ButtonId == TEXT("set.video.quality"))
	{
		SettingsEdit = FactorySettings::Get();
		SettingsEdit.Quality = (SettingsEdit.Quality + 1) % 3;
		PreviewSettingsEdit(TEXT("cycle quality"));
		Detail = FString::Printf(TEXT("画质 -> %s"), *FactorySettings::QualityLabel(SettingsEdit.Quality));
	}
	else if (ButtonId == TEXT("set.video.vsync"))
	{
		SettingsEdit = FactorySettings::Get();
		SettingsEdit.VSync = SettingsEdit.VSync != 0 ? 0 : 1;
		PreviewSettingsEdit(TEXT("toggle vsync"));
		Detail = FString::Printf(TEXT("垂直同步 -> %s"), *FactorySettings::OnOffLabel(SettingsEdit.VSync));
	}
	else if (ButtonId == TEXT("set.video.gi"))
	{
		// S33：关 → Lumen → RTGI → 关 循环。预览即改 cvar；回退发生在 ApplyTier。
		SettingsEdit = FactorySettings::Get();
		SettingsEdit.GIMode = (SettingsEdit.GIMode + 1) % 3;
		PreviewSettingsEdit(TEXT("cycle lighting tier"));
		Detail = FString::Printf(TEXT("光照 -> %s（请求；实际 %s%s）"), *FactorySettings::GIModeLabel(SettingsEdit.GIMode),
		                         *FactoryGI::TierName(FactoryGI::GetActiveTier()),
		                         FactoryGI::IsFallbackActive() ? TEXT("，已回退") : TEXT(""));
	}
	else if (ButtonId == TEXT("set.ctrl.inverty"))
	{
		SettingsEdit = FactorySettings::Get();
		SettingsEdit.InvertY = SettingsEdit.InvertY != 0 ? 0 : 1;
		PreviewSettingsEdit(TEXT("toggle invert Y"));
		Detail = FString::Printf(TEXT("反转 Y -> %s"), *FactorySettings::OnOffLabel(SettingsEdit.InvertY));
	}
	else if (ButtonId == TEXT("set.language"))
	{
		SettingsEdit = FactorySettings::Get();
		SettingsEdit.Language = SettingsEdit.Language == 1 ? 0 : 1;
		PreviewSettingsEdit(TEXT("cycle language"));
		Detail = FString::Printf(TEXT("语言 -> %s"), *FactorySettings::LanguageLabel(SettingsEdit.Language));
	}
	// S51：「界面」两行 —— 即时生效 + 自动持久化，不进 SettingsEdit，也不标未保存。
	else if (ButtonId == TEXT("set.ui.fxlevel"))
	{
		const FactoryUI::EUIFxLevel Current = FactoryUI::Fx::GetLevel();
		const FactoryUI::EUIFxLevel Next =
			static_cast<FactoryUI::EUIFxLevel>((static_cast<int32>(Current) + 1) % 4);
		FactoryUI::Fx::SetLevel(Next);
		Detail = FString::Printf(TEXT("UI 特效档位 -> %s（即时生效并已保存）"), *FactoryUI::Fx::LevelLabel(Next));
	}
	else if (ButtonId == TEXT("set.ui.reduce"))
	{
		const bool bReduce = FactoryUI::Fx::ReduceMotion();
		FactoryUI::Fx::SetReduceMotion(!bReduce);
		Detail = FString::Printf(TEXT("减少动效 -> %s（即时生效并已保存）"),
		                         *FactorySettings::OnOffLabel(!bReduce ? 1 : 0));
	}
	else
	{
		Detail = FString::Printf(TEXT("未知按钮 %s"), *ButtonId);
	}

	if (!Detail.IsEmpty())
	{
		LastActionText = Detail;
		UE_LOG(LogWorldMenu, Display, TEXT("[S10.4] %s"), *Detail);
	}
	// S13.2：槽位/存读档动作自己负责 toast 与 HUD 刷新，避免覆盖「已保存/已读取」提示。
	const bool bSlotAction = ButtonId.StartsWith(TEXT("save.")) || ButtonId.StartsWith(TEXT("load."));
	if (PC != nullptr && PC->GetHudWidget() != nullptr && !bSlotAction && ButtonId != TEXT("main.continue") &&
	    ButtonId != TEXT("pause.save") && ButtonId != TEXT("pause.load"))
	{
		PC->GetHudWidget()->RefreshFromSimulation();
	}
	RefreshSettings();
	UpdateButtonColors();
}

FString UFactoryMenuWidget::SlotButtonId(bool bLoadScreen, int32 SlotIndex) const
{
	return FString::Printf(TEXT("%s.slot.%d"), bLoadScreen ? TEXT("load") : TEXT("save"), SlotIndex);
}

void UFactoryMenuWidget::ShowHudToast(const FString& Text, float Seconds) const
{
	if (AFactoryPlayerController* PC = GetFactoryPC())
	{
		if (UFactoryHUDWidget* HUD = PC->GetHudWidget())
		{
			HUD->ShowToast(Text, Seconds);
		}
	}
}

void UFactoryMenuWidget::SetStatusLine(const FString& Text)
{
	StatusLine = Text;
	if (SaveStatusText != nullptr)
	{
		SaveStatusText->SetText(FText::FromString(FactoryUI::StripParenthetical(Text)));
	}
	if (LoadStatusText != nullptr)
	{
		LoadStatusText->SetText(FText::FromString(FactoryUI::StripParenthetical(Text)));
	}
}

void UFactoryMenuWidget::SetButtonLabel(const FString& ButtonId, const FString& Label)
{
	const int32 Index = FindButtonIndex(ButtonId);
	if (!Buttons.IsValidIndex(Index))
	{
		return;
	}
	Buttons[Index].Label = Label;
	if (Buttons[Index].Text != nullptr)
	{
		const FString CleanLabel = FactoryUI::StripParenthetical(Label);
		Buttons[Index].Text->SetText(FText::FromString(CleanLabel.IsEmpty() ? Label : CleanLabel));
	}
}

void UFactoryMenuWidget::ClearSlotConfirmation()
{
	if (PendingSlotButtonId.IsEmpty())
	{
		return;
	}
	PendingSlotButtonId.Reset();
	RefreshSlotRows();
}

void UFactoryMenuWidget::RefreshSlotRows()
{
	const bool bLoad = CurrentScreen == EFactoryMenuScreen::Load;
	const TArray<FFactorySaveSlotInfo> Slots = FactorySaveSlots::ScanAll();
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		const FFactorySaveSlotInfo& Info = Slots[Index];
		const FString ButtonId = SlotButtonId(bLoad, Index);
		FString Label = FactorySaveSlots::FormatSummary(Info);
		if (bLoad)
		{
			if (!Info.bAvailable)
			{
				Label += Info.bExists ? TEXT(" · 不可读取") : TEXT(" · 无存档");
			}
			else if (PendingSlotButtonId == ButtonId)
			{
				Label += TEXT("　再点一次确认读取");
			}
			else
			{
				Label += TEXT("　点击读取");
			}
		}
		else if (PendingSlotButtonId == ButtonId)
		{
			Label += TEXT("　再点一次确认覆盖");
		}
		else if (Info.bExists)
		{
			Label += TEXT("　点击覆盖（需确认）");
		}
		else
		{
			Label += TEXT("　点击保存");
		}
		SetButtonLabel(ButtonId, Label);
	}
}

void UFactoryMenuWidget::HandleSlotClick(bool bLoadScreen, int32 SlotIndex)
{
	const FString SlotId = FactorySaveSlots::SlotIdFromIndex(SlotIndex);
	const FString ButtonId = SlotButtonId(bLoadScreen, SlotIndex);
	const FFactorySaveSlotInfo Info = FactorySaveSlots::ScanSlot(SlotId);
	const FString Display = FactorySaveSlots::DisplayName(SlotId);
	const FString Reason = Info.bExists ? Info.UnavailableReason : FString(TEXT("空槽"));

	UE_LOG(LogWorldMenu, Display,
	       TEXT("[S13.2] slot click: id=%s exists=%d available=%d reason=%s pendingBefore=\"%s\""), *ButtonId,
	       Info.bExists ? 1 : 0, Info.bAvailable ? 1 : 0, *Reason, *PendingSlotButtonId);

	if (bLoadScreen)
	{
		if (!Info.bAvailable)
		{
			// 空槽 / 坏文件：只提示不可用，绝不调用 LoadGameFromSlot，菜单保持打开。
			const FString Text = FString::Printf(TEXT("%s 不可用（%s）：未读取，菜单保持打开"), *Display, *Reason);
			PendingSlotButtonId.Reset();
			SetStatusLine(Text);
			ShowHudToast(Text, 4.0f);
			RefreshSlotRows();
			LastActionText = Text;
			UE_LOG(LogWorldMenu, Warning,
			       TEXT("[S13.2] load refused: slot=%s available=0 reason=%s menuStaysOpen=1 crash=0"), *SlotId,
			       *Reason);
			return;
		}
		if (PendingSlotButtonId != ButtonId)
		{
			PendingSlotButtonId = ButtonId;
			const FString Text =
			    FString::Printf(TEXT("已选择 %s（tick %llu）—— 再点一次确认读取"), *Display,
			                    static_cast<unsigned long long>(Info.Tick));
			SetStatusLine(Text);
			ShowHudToast(Text, 3.0f);
			RefreshSlotRows();
			LastActionText = Text;
			UE_LOG(LogWorldMenu, Display,
			       TEXT("[S13.2] load pending: slot=%s tick=%llu pressAgainToLoad=1"), *SlotId,
			       static_cast<unsigned long long>(Info.Tick));
			return;
		}
		PendingSlotButtonId.Reset();
		LoadFromSlot(SlotId);
		return;
	}

	// 存档：空槽一次点击直接写；已有文件（含损坏文件）要再点一次确认覆盖。
	if (bSaveInProgress)
	{
		const FString Text = TEXT("正在保存上一份存档，请稍候……");
		SetStatusLine(Text);
		ShowHudToast(Text, 2.0f);
		return;
	}
	if (Info.bExists && PendingSlotButtonId != ButtonId)
	{
		PendingSlotButtonId = ButtonId;
		const FString Text =
		    FString::Printf(TEXT("已选择 %s（已有存档）—— 再点一次确认覆盖"), *Display);
		SetStatusLine(Text);
		ShowHudToast(Text, 3.0f);
		RefreshSlotRows();
		LastActionText = Text;
		UE_LOG(LogWorldMenu, Display, TEXT("[S13.2] save pending overwrite: slot=%s pressAgainToSave=1"), *SlotId);
		return;
	}
	PendingSlotButtonId.Reset();
	BeginSaveToSlot(SlotId);
}

void UFactoryMenuWidget::BeginSaveToSlot(const FString& SlotId)
{
	const FString Display = FactorySaveSlots::DisplayName(SlotId);
	bSaveInProgress = true;
	PendingSaveSlotId = SlotId;

	const FString Text = FString::Printf(TEXT("正在保存到 %s …（%s）"), *Display, *FactorySaveSlots::SlotPath(SlotId));
	SetStatusLine(Text);
	ShowHudToast(FString::Printf(TEXT("保存中… %s"), *Display), 2.0f);
	RefreshSlotRows();
	UE_LOG(LogWorldMenu, Display, TEXT("[S13.2] save begin: slot=%s path=%s paused=%d"), *SlotId,
	       *FactorySaveSlots::SlotPath(SlotId), UGameplayStatics::IsGamePaused(this) ? 1 : 0);

	// 下一帧再落盘，让「保存中…」toast 真的显示一帧；暂停时 FTSTicker 仍然走真实时间。
	TWeakObjectPtr<UFactoryMenuWidget> WeakThis(this);
	const FString SlotCopy = SlotId;
	FTSTicker::GetCoreTicker().AddTicker(
	    FTickerDelegate::CreateLambda(
	        [WeakThis, SlotCopy](float) -> bool
	        {
		        if (UFactoryMenuWidget* Self = WeakThis.Get())
		        {
			        Self->FinishSaveToSlot(SlotCopy);
		        }
		        return false;
	        }),
	    0.15f);
}

void UFactoryMenuWidget::FinishSaveToSlot(const FString& SlotId)
{
	bSaveInProgress = false;
	PendingSaveSlotId.Reset();

	AFactoryPlayerController* PC = GetFactoryPC();
	USimSubsystem* Sim = USimSubsystem::Get(PC != nullptr ? static_cast<UObject*>(PC) : static_cast<UObject*>(this));
	const FString Display = FactorySaveSlots::DisplayName(SlotId);
	const bool bWrote = Sim != nullptr && Sim->SaveGameToSlot(SlotId);
	const FFactorySaveSlotInfo Info = FactorySaveSlots::ScanSlot(SlotId);

	FString Text;
	if (bWrote && Info.bAvailable)
	{
		Text = FString::Printf(TEXT("已保存 %s（%s · tick %llu · %s）"), *Display,
		                       *FactorySaveSlots::FormatTimestamp(Info.SavedAtUtc),
		                       static_cast<unsigned long long>(Info.Tick),
		                       *FactorySaveSlots::FormatBytes(Info.FileBytes));
	}
	else if (bWrote)
	{
		Text = FString::Printf(TEXT("已保存 %s，但文件校验未通过（%s）"), *Display, *Info.UnavailableReason);
	}
	else
	{
		Text = FString::Printf(TEXT("保存失败：%s（%s）"), *Display, *FactorySaveSlots::SlotPath(SlotId));
	}

	SetStatusLine(Text);
	ShowHudToast(Text, 4.0f);
	LastActionText = Text;
	RefreshSlotRows();
	UE_LOG(LogWorldMenu, Display,
	       TEXT("[S13.2] save end: slot=%s wrote=%d verified=%d tick=%llu bytes=%llu status=\"%s\""), *SlotId,
	       bWrote ? 1 : 0, Info.bAvailable ? 1 : 0, static_cast<unsigned long long>(Info.Tick),
	       static_cast<unsigned long long>(Info.FileBytes), *Text);
}

void UFactoryMenuWidget::LoadFromSlot(const FString& SlotId)
{
	AFactoryPlayerController* PC = GetFactoryPC();
	USimSubsystem* Sim = USimSubsystem::Get(this);
	const FString Display = FactorySaveSlots::DisplayName(SlotId);
	const FString Path = FactorySaveSlots::SlotPath(SlotId);

	FString LoadMessage;
	// S14：读档统一走状态机（Loading → 读 S4 → Playing），菜单不直接改世界/暂停状态。
	const bool bOk = PC != nullptr && PC->LoadSaveSlotFromUI(SlotId, LoadMessage);
	if (bOk)
	{
		const std::uint64_t RestoredTick = Sim != nullptr ? Sim->GetRuntime().GetWorld().Tick() : 0;
		const int32 Machines = Sim != nullptr ? Sim->GetMachineCount() : 0;
		const FString Text = FString::Printf(TEXT("已读取 %s（tick %llu · 机器 %d）"), *Display,
		                                     static_cast<unsigned long long>(RestoredTick), Machines);
		SetStatusLine(Text);
		LastActionText = Text;
		ShowHudToast(Text, 5.0f);
		UE_LOG(LogWorldMenu, Display,
		       TEXT("[S14] load ok: slot=%s path=%s tick=%llu machines=%d flow=Playing"),
		       *SlotId, *Path, static_cast<unsigned long long>(RestoredTick), Machines);
	}
	else
	{
		const FString Text = FString::Printf(TEXT("读取失败：%s（%s）"), *Display,
		                                     LoadMessage.IsEmpty() ? TEXT("文件缺失或损坏") : *LoadMessage);
		SetStatusLine(Text);
		LastActionText = Text;
		ShowHudToast(Text, 5.0f);
		RefreshSlotRows();
		UE_LOG(LogWorldMenu, Error, TEXT("[S14] load failed: slot=%s path=%s menuStaysOpen=1 crash=0"),
		       *SlotId, *Path);
	}
}

void UFactoryMenuWidget::AutoSaveCurrentSession(const TCHAR* Reason)
{
	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr)
	{
		return;
	}
	const bool bOk = Sim->SaveGameToSlot(TEXT("Auto"));
	const FFactorySaveSlotInfo Info = FactorySaveSlots::ScanSlot(TEXT("Auto"));
	if (bOk)
	{
		const FString Text = FString::Printf(TEXT("已写入自动槽（%s · tick %llu · %s）"), Reason,
		                                     static_cast<unsigned long long>(Info.Tick),
		                                     *FactorySaveSlots::FormatBytes(Info.FileBytes));
		ShowHudToast(Text, 3.0f);
		UE_LOG(LogWorldMenu, Display, TEXT("[S13.2] autosave: reason=%s ok=1 tick=%llu bytes=%llu path=%s"),
		       Reason, static_cast<unsigned long long>(Info.Tick),
		       static_cast<unsigned long long>(Info.FileBytes), *Info.Path);
	}
	else
	{
		UE_LOG(LogWorldMenu, Warning, TEXT("[S13.2] autosave: reason=%s ok=0 path=%s"), Reason,
		       *FactorySaveSlots::SlotPath(TEXT("Auto")));
	}
}

TArray<FString> UFactoryMenuWidget::GetSlotLines() const
{
	TArray<FString> Lines;
	const bool bLoad = CurrentScreen == EFactoryMenuScreen::Load;
	const TArray<FFactorySaveSlotInfo> Slots = FactorySaveSlots::ScanAll();
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		const FString ButtonId = SlotButtonId(bLoad, Index);
		FString Line = FString::Printf(TEXT("%s: %s"), *ButtonId, *FactorySaveSlots::FormatSummary(Slots[Index]));
		if (PendingSlotButtonId == ButtonId)
		{
			Line += TEXT(" [待确认]");
		}
		Lines.Add(Line);
	}
	return Lines;
}

void UFactoryMenuWidget::RefreshSettings()
{
	// S22：滑条数值、循环/开关按钮 label、状态行（未保存/已保存）、摘要行一起刷新。
	RefreshSliders();
	RefreshSettingsControlLabels();
	RefreshSettingsStatus();
	UpdateButtonColors();
}

void UFactoryMenuWidget::UpdateButtonColors()
{
	for (int32 Index = 0; Index < Buttons.Num(); ++Index)
	{
		FMenuButtonMeta& Meta = Buttons[Index];
		if (Meta.Border == nullptr)
		{
			continue;
		}

		// S51c：主菜单/暂停页 = 高饱和琥珀实色「选中行」，黑字压在上面；
		// 未选中行保持深底色 + 细边，编号用琥珀色。
		const bool bHeroRow = (Meta.Screen == EFactoryMenuScreen::Main || Meta.Screen == EFactoryMenuScreen::Pause);
		if (bHeroRow)
		{
			const bool bActive = (Index == HoveredIndex);
			// S51h：选中色统一为标题的荧光绿（只保留「绿 + 黑 + 洋红」三色系统，琥珀只留给 WARN）。
			Meta.Border->SetBrushColor(bActive ? FactoryUI::ColorTitlePlate : FactoryUI::ColorPanelFill);
			if (Meta.Edge != nullptr)
			{
				Meta.Edge->SetBrushColor(bActive ? FactoryUI::ColorTitlePlate : FactoryUI::ColorPanelEdgeDim);
			}
			if (Meta.Text != nullptr)
			{
				Meta.Text->SetColorAndOpacity(FSlateColor(bActive ? FactoryUI::ColorTitleInk : FactoryUI::ColorText));
			}
			if (Meta.IndexText != nullptr)
			{
				Meta.IndexText->SetColorAndOpacity(
				    FSlateColor(bActive ? FactoryUI::ColorTitleInk : FactoryUI::ColorTitlePlate));
			}
			if (Meta.EnglishText != nullptr)
			{
				Meta.EnglishText->SetColorAndOpacity(
				    FSlateColor(bActive ? FLinearColor(0.02f, 0.03f, 0.04f, 0.78f) : FactoryUI::ColorFaint));
			}
			continue;
		}
		bool bSelected = false;
		if (Meta.Id.StartsWith(TEXT("set.tab.")))
		{
			bSelected = FCString::Atoi(*Meta.Id.RightChop(8)) == static_cast<int32>(CurrentCategory);
		}
		else if (Meta.Id.StartsWith(TEXT("save.slot.")) || Meta.Id.StartsWith(TEXT("load.slot.")))
		{
			// S13.2：待确认的槽位高亮，和设置页选项同一视觉语言。
			bSelected = !PendingSlotButtonId.IsEmpty() && Meta.Id == PendingSlotButtonId;
		}
		// S51h：选中统一为荧光绿实底 + 黑字（和标题牌同色）；悬停 = 深底 + 绿细边。
		FLinearColor Color = bSelected ? FactoryUI::ColorTitlePlate : ButtonColor;
		if (Index == HoveredIndex && !bSelected)
		{
			Color = FLinearColor(0.050f, 0.085f, 0.110f, 0.98f);
		}
		Meta.Border->SetBrushColor(Color);
		if (Meta.Edge != nullptr)
		{
			Meta.Edge->SetBrushColor(bSelected || Index == HoveredIndex ? FactoryUI::ColorTitlePlate
			                                                           : FactoryUI::ColorPanelEdgeDim);
		}
		if (Meta.Text != nullptr)
		{
			Meta.Text->SetColorAndOpacity(FSlateColor(bSelected ? FactoryUI::ColorTitleInk : FactoryUI::ColorText));
		}
	}
}

FReply UFactoryMenuWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	if (InMouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		// S19：设置页滑条优先（按下即开始拖动并立刻生效）。
		if (HandleSliderPress(InMouseEvent.GetScreenSpacePosition()))
		{
			SetCursorMarkerPosition(InMouseEvent.GetScreenSpacePosition());
			FReply Reply = FReply::Handled();
			if (GetCachedWidget().IsValid())
			{
				Reply = Reply.CaptureMouse(GetCachedWidget().ToSharedRef());
			}
			return Reply;
		}
		HandleClickAtScreenPosition(InMouseEvent.GetScreenSpacePosition());
		return FReply::Handled();
	}
	return FReply::Handled();
}

FReply UFactoryMenuWidget::NativeOnMouseButtonUp(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	if (InMouseEvent.GetEffectingButton() == EKeys::LeftMouseButton && DraggingSlider >= 0)
	{
		// 松手前再落一次值（拖到轨道外也能收到）。
		HandleSliderDrag(InMouseEvent.GetScreenSpacePosition());
		EndSliderDrag();
		UE_LOG(LogWorldMenu, Display, TEXT("[S22] slider drag end: speed=%s smoothing=%s dirty=%d"),
		       *FactorySettings::LookSpeedLabel(FactorySettings::Get().LookSpeed),
		       *FactorySettings::LookSmoothingLabel(FactorySettings::Get().LookSmoothing),
		       bSettingsDirty ? 1 : 0);
		if (GetCachedWidget().IsValid())
		{
			return FReply::Handled().ReleaseMouseCapture();
		}
	}
	return FReply::Handled();
}

FReply UFactoryMenuWidget::NativeOnMouseMove(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	// S19：拖动中实时改值（拖动即变）。
	HandleSliderDrag(InMouseEvent.GetScreenSpacePosition());
	int32 Index = INDEX_NONE;
	FindButtonAt(InMouseEvent.GetScreenSpacePosition(), Index);
	if (Index != HoveredIndex)
	{
		HoveredIndex = Index;
		UpdateButtonColors();
		// S51h2：悬停爆散（FX 层：荧光粒子从按钮边缘散开）。
		if (Buttons.IsValidIndex(Index) && Buttons[Index].Border != nullptr)
		{
			const FGeometry& ButtonGeometry = Buttons[Index].Border->GetCachedGeometry();
			UFactoryUIEffectLayer::BurstAllAt(ButtonGeometry.GetAbsolutePosition(), ButtonGeometry.GetAbsoluteSize(),
			                                  FactoryUI::ColorTitlePlate, 0.30f);
		}
		// S51：悬停进入按钮时给它的标签来一下 0.18s 轻故障（这套按钮不是 UButton，
		// 没有 OnHovered 事件，悬停命中是这里自己算的 —— 所以接在命中变化处）。
		// 复用同一个实例：先 Reset 还原上一个按钮的颜色/阴影，再 Bind 到新按钮。
		HoverGlitch.Reset();
		if (Buttons.IsValidIndex(Index) && Buttons[Index].Text != nullptr)
		{
			HoverGlitch.Bind(Buttons[Index].Text);
			HoverGlitch.Trigger(0.55f, 0.18f);
		}
	}
	SetCursorMarkerPosition(InMouseEvent.GetScreenSpacePosition());
	return FReply::Handled();
}

void UFactoryMenuWidget::SetCursorMarkerPosition(const FVector2D& ScreenPosition)
{
	if (CursorMarkerSlot == nullptr || CursorMarker == nullptr)
	{
		return;
	}
	const FVector2D Local = GetCachedGeometry().AbsoluteToLocal(ScreenPosition);
	CursorMarkerSlot->SetPosition(Local - FVector2D(9.0f, 9.0f));
	CursorMarker->SetVisibility(ESlateVisibility::HitTestInvisible);
}

void UFactoryMenuWidget::NativeOnMouseLeave(const FPointerEvent& InMouseEvent)
{
	Super::NativeOnMouseLeave(InMouseEvent);
	if (HoveredIndex != -1)
	{
		HoveredIndex = -1;
		UpdateButtonColors();
	}
}

FString UFactoryMenuWidget::GetSettingsSummary() const
{
	return FactorySettings::FullSummaryLine();
}

// ===================================================================================
// S44 开始界面（标题页）：开始游戏（有存档载入最新 / 无存档随机新建）与标题机位
// ===================================================================================

void UFactoryMenuWidget::StartNewWorldWithSeed(int32 Seed)
{
	AFactoryPlayerController* PC = GetFactoryPC();
	if (PC == nullptr)
	{
		UE_LOG(LogWorldMenu, Error, TEXT("[S44] start new world: no player controller"));
		return;
	}
	UE_LOG(LogWorldMenu, Display, TEXT("[S44] start new world: seed=%d"), Seed);
	PC->StartGameSession(EFactorySessionKind::NewGame, Seed);
}

void UFactoryMenuWidget::ApplyStartCamera()
{
	if (StartCamera != nullptr)
	{
		return;
	}
	AFactoryPlayerController* PC = GetFactoryPC();
	UWorld* World = GetWorld();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (PC == nullptr || World == nullptr || Pawn == nullptr)
	{
		UE_LOG(LogWorldMenu, Display, TEXT("[S44] start camera: skipped (no pawn/pc)"));
		return;
	}
	// 标题机位：出生点后上方 9 m、绕出生点缓慢环视，能看见地形与 POI 轮廓。
	StartCameraCenter = Pawn->GetActorLocation() + FVector(0.0f, 0.0f, 200.0f);
	StartCameraAngleDeg = FRotator::NormalizeAxis(PC->GetControlRotation().Yaw) + 20.0f;
	// 机位：出生点外 19 m、高 16 m 的环绕镜头；逐个 45° 试角度，跳过被树/地形挡住视线的方向。
	constexpr float RadiusCm = 1900.0f;
	constexpr float HeightCm = 1600.0f;
	auto MakeLocation = [this](float AngleDeg) -> FVector
	{
		const float Rad = FMath::DegreesToRadians(AngleDeg);
		return StartCameraCenter +
		       FVector(-FMath::Cos(Rad) * RadiusCm, -FMath::Sin(Rad) * RadiusCm, HeightCm);
	};
	FVector Location = MakeLocation(StartCameraAngleDeg);
	for (int32 Attempt = 0; Attempt < 8; ++Attempt)
	{
		StartCameraAngleDeg = FMath::Fmod(StartCameraAngleDeg + 45.0f, 360.0f);
		Location = MakeLocation(StartCameraAngleDeg);
		FHitResult Hit;
		FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(S44StartCamera), /*bTraceComplex=*/false, Pawn);
		if (!World->LineTraceSingleByChannel(Hit, Location, StartCameraCenter, ECC_Visibility, QueryParams))
		{
			break;
		}
	}
	// 画面按「看向地平线」取景（俯仰 -12°），地形落在下三分之一，天空留出标题呼吸区。
	const FRotator Rotation = FRotator(-12.0f, (StartCameraCenter - Location).Rotation().Yaw, 0.0f);

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AActor* Camera = World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), Location, Rotation, SpawnParams);
	if (Camera == nullptr)
	{
		UE_LOG(LogWorldMenu, Warning, TEXT("[S44] start camera: spawn failed"));
		return;
	}
#if WITH_EDITOR
	// 仅编辑器里有 actor label；Game target（打包）没有这个 API。
	Camera->SetActorLabel(TEXT("S44_StartCamera"));
#endif
	StartCamera = Camera;
	PC->SetViewTargetWithBlend(Camera, 0.5f);

	TWeakObjectPtr<UFactoryMenuWidget> WeakThis(this);
	StartCameraTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
	    [WeakThis](float DeltaSeconds) -> bool
	    {
	        UFactoryMenuWidget* Self = WeakThis.Get();
	        if (Self == nullptr || Self->StartCamera == nullptr || !Self->IsOpen())
	        {
	            return false;
	        }
	        Self->StartCameraAngleDeg = FMath::Fmod(Self->StartCameraAngleDeg + 1.6f * DeltaSeconds, 360.0f);
	        const float Rad = FMath::DegreesToRadians(Self->StartCameraAngleDeg);
	        constexpr float RadiusCm = 1900.0f;
	        constexpr float HeightCm = 1600.0f;
	        const FVector Location = Self->StartCameraCenter +
	                                 FVector(-FMath::Cos(Rad) * RadiusCm, -FMath::Sin(Rad) * RadiusCm, HeightCm);
	        const FRotator Rotation = FRotator(-12.0f, (Self->StartCameraCenter - Location).Rotation().Yaw, 0.0f);
	        Self->StartCamera->SetActorLocationAndRotation(Location, Rotation);
	        return true;
	    }));
	UE_LOG(LogWorldMenu, Display, TEXT("[S44] start camera: spawned at (%.0f,%.0f,%.0f) angle=%.1f"), Location.X,
	       Location.Y, Location.Z, StartCameraAngleDeg);
}

void UFactoryMenuWidget::RestoreStartCamera()
{
	if (StartCameraTicker.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(StartCameraTicker);
		StartCameraTicker.Reset();
	}
	if (StartCamera == nullptr)
	{
		return;
	}
	if (AFactoryPlayerController* PC = GetFactoryPC())
	{
		if (APawn* Pawn = PC->GetPawn())
		{
			PC->SetViewTargetWithBlend(Pawn, 0.3f);
		}
	}
	StartCamera->Destroy();
	StartCamera = nullptr;
	UE_LOG(LogWorldMenu, Display, TEXT("[S44] start camera: restored first person"));
}
