// world - S10.2 中文 HUD 实现（S27 科幻实用主义重排：去键位长文、去重复状态块、统一 1 px 科幻框）。
#include "FactoryHUDWidget.h"

#include "FactoryGame/Core/S8/Combat.h"
#include "FactoryGame/Core/S8/Research.h"
#include "FactoryGame/Core/S8/TechSlice.h"
#include "FactoryInventoryWidget.h"
#include "FactoryMachinePanelWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySciFiFrame.h"
#include "FactoryTechTreeWidget.h"
#include "FactoryUIEffects.h"
#include "FactoryUITheme.h"
#include "SimSubsystem.h"
#include "WorldClockSubsystem.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/Texture2D.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldHud, Log, All);

void UFactoryHUDWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	BuildLayout();
	// S51：布局（含 CreateSubPanels）完成后再挂全屏特效层，保证它是 RootCanvas 最后一个子项。
	EnsureFxLayer();
}

void UFactoryHUDWidget::NativeConstruct()
{
	Super::NativeConstruct();
	BuildLayout();
	EnsureFxLayer();
	// S51：HUD 出现时放一次开机像素揭开（Off 档 PlayBoot 内部直接返回）。
	if (!bFxBootPlayed && FxLayer != nullptr)
	{
		bFxBootPlayed = true;
		FxLayer->PlayBoot(0.9f);
	}
	RefreshFromSimulation();
}

UTextBlock* UFactoryHUDWidget::AddLine(UVerticalBox* Box, UTextBlock* Text, float Top, float Bottom)
{
	if (Box == nullptr || Text == nullptr)
	{
		return nullptr;
	}
	Text->SetAutoWrapText(false);
	if (UVerticalBoxSlot* PanelSlot = Box->AddChildToVerticalBox(Text))
	{
		PanelSlot->SetPadding(FMargin(0.0f, Top, 0.0f, Bottom));
	}
	return Text;
}

void UFactoryHUDWidget::BuildLayout()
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

	RootCanvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("RootCanvas"));
	if (RootCanvas == nullptr)
	{
		UE_LOG(LogWorldHud, Warning, TEXT("[S10.2] HUD: failed to create root canvas"));
		return;
	}
	WidgetTree->RootWidget = RootCanvas;

	BuildGoalFrame();
	BuildToastFrame();
	BuildBuildFrame();
	BuildBuildPaletteFrame();
	BuildHotbar();
	BuildCrosshair();
	BuildInteractionHint();
	CreateSubPanels();

	// S51：构建完成后一次性绑定动画辅助（值成员，只绑一次）。
	if (ToastText != nullptr)
	{
		ToastTypewriter.Bind(ToastText, 46.0f);
	}
	bLayoutBuilt = true;
	UE_LOG(LogWorldHud, Display,
	       TEXT("[S27] HUD built minimal (status/goal/toast/build+build-mode-only palette/hotbar/%d-slot inventory/"
	            "tech tree/machine panel; key text removed)"),
	       InventoryPanel != nullptr ? InventoryPanel->GetSlotWidgetCount() : 0);
}

// ---------------------------------------------------------------------------
// S51：全屏特效层（挂在 RootCanvas 最上层，自身只做 Slate 自绘，不挡输入）
// ---------------------------------------------------------------------------
void UFactoryHUDWidget::EnsureFxLayer()
{
	if (FxLayer != nullptr || RootCanvas == nullptr)
	{
		return;
	}
	// 不用 CreateWidget：无 Player 环境（无头预检/截图）也要能建。
	FxLayer = UFactoryUIEffectLayer::Create(this, TEXT("HudFxLayer"));
	if (FxLayer == nullptr)
	{
		UE_LOG(LogWorldHud, Warning, TEXT("[S51] HUD: failed to create UI effect layer"));
		return;
	}
	// 全屏铺满、ZOrder 9000（高于面板 55 / toast 100），最后加保证在所有面板之上；
	// HitTestInvisible 已由 Create 设好，不抢输入。
	if (UCanvasPanelSlot* FxSlot = RootCanvas->AddChildToCanvas(FxLayer))
	{
		FxSlot->SetAnchors(FAnchors(0.0f, 0.0f, 1.0f, 1.0f));
		FxSlot->SetOffsets(FMargin(0.0f));
		FxSlot->SetAutoSize(false);
		FxSlot->SetZOrder(9000);
	}
}

// ---------------------------------------------------------------------------
// 右上：目标一行（U 折叠）+ 引导小字
// ---------------------------------------------------------------------------
void UFactoryHUDWidget::BuildGoalFrame()
{
	GoalFrame = UFactorySciFiFrame::Create(this, TEXT("GoalFrame"), FactoryUI::ColorAccent);
	if (GoalFrame == nullptr)
	{
		return;
	}
	GoalFrame->SetContentPadding(FMargin(10.0f, 6.0f));
GoalFrame->SetTitle(TEXT("目标   ·   G O A L"), FactoryUI::FontMicro);
	if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(GoalFrame))
	{
		PanelSlot->SetAnchors(FAnchors(1.0f, 0.0f));
		PanelSlot->SetAlignment(FVector2D(1.0f, 0.0f));
		PanelSlot->SetPosition(FVector2D(-24.0f, 20.0f));
		PanelSlot->SetAutoSize(true);
		PanelSlot->SetZOrder(10);
	}
	GoalFrame->SetFrameSizeOverride(560.0f, 0.0f);

	UVerticalBox* Box = GoalFrame->GetContentBox();
	if (Box == nullptr)
	{
		return;
	}
	NextTechText = FactoryUI::MakeText(WidgetTree, TEXT("NextTech"), FactoryUI::FontSmall,
	                                   FactoryUI::ColorDim);
	AddLine(Box, NextTechText, 0.0f, 0.0f);
	GuideText = FactoryUI::MakeText(WidgetTree, TEXT("GuideText"), FactoryUI::FontMicro,
	                                FactoryUI::ColorFaint);
	AddLine(Box, GuideText, 1.0f, 0.0f);
}

// ---------------------------------------------------------------------------
// 顶部中央：toast（单行）
// ---------------------------------------------------------------------------
void UFactoryHUDWidget::BuildToastFrame()
{
	ToastFrame = UFactorySciFiFrame::Create(this, TEXT("ToastFrame"), FactoryUI::ColorAccent);
	if (ToastFrame == nullptr)
	{
		return;
	}
	ToastFrame->SetContentPadding(FMargin(12.0f, 5.0f));
	if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(ToastFrame))
	{
		PanelSlot->SetAnchors(FAnchors(0.5f, 0.0f));
		PanelSlot->SetAlignment(FVector2D(0.5f, 0.0f));
		PanelSlot->SetPosition(FVector2D(0.0f, 16.0f));
		PanelSlot->SetAutoSize(true);
		PanelSlot->SetZOrder(100);
	}
	UVerticalBox* Box = ToastFrame->GetContentBox();
	if (Box == nullptr)
	{
		return;
	}
	ToastText = FactoryUI::MakeText(WidgetTree, TEXT("ToastText"), FactoryUI::FontBody,
	                                FLinearColor(1.0f, 0.88f, 0.55f, 1.0f));
	if (ToastText != nullptr)
	{
		ToastText->SetJustification(ETextJustify::Center);
		AddLine(Box, ToastText, 0.0f, 0.0f);
	}
	ToastFrame->SetVisibility(ESlateVisibility::Collapsed);
}

// ---------------------------------------------------------------------------
// 左下：建造提示（仅建造模式/拆除模式）
// ---------------------------------------------------------------------------
void UFactoryHUDWidget::BuildBuildFrame()
{
	BuildFrame = UFactorySciFiFrame::Create(this, TEXT("BuildFrame"), FactoryUI::ColorAmber);
	if (BuildFrame == nullptr)
	{
		return;
	}
	BuildFrame->SetTitle(TEXT("建造   ·   B U I L D"), FactoryUI::FontMicro);
	BuildFrame->SetContentPadding(FMargin(10.0f, 6.0f));
	if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(BuildFrame))
	{
		PanelSlot->SetAnchors(FAnchors(0.0f, 1.0f));
		PanelSlot->SetAlignment(FVector2D(0.0f, 1.0f));
		PanelSlot->SetPosition(FVector2D(24.0f, -88.0f));
		PanelSlot->SetAutoSize(true);
		PanelSlot->SetZOrder(11);
	}
	BuildFrame->SetFrameSizeOverride(760.0f, 0.0f);
	BuildFrame->SetVisibility(ESlateVisibility::Collapsed);

	UVerticalBox* Box = BuildFrame->GetContentBox();
	if (Box == nullptr)
	{
		return;
	}
	BuildText = FactoryUI::MakeText(WidgetTree, TEXT("BuildText"), FactoryUI::FontSmall,
	                                FLinearColor(0.55f, 0.85f, 1.0f, 1.0f));
	GhostText = FactoryUI::MakeText(WidgetTree, TEXT("GhostText"), FactoryUI::FontMicro,
	                                FactoryUI::ColorDim);
	MachineHintText = FactoryUI::MakeText(WidgetTree, TEXT("MachineHintText"), FactoryUI::FontMicro,
	                                      FactoryUI::ColorAmber);
	AddLine(Box, BuildText, 0.0f, 1.0f);
	AddLine(Box, GhostText, 0.0f, 1.0f);
	AddLine(Box, MachineHintText, 0.0f, 0.0f);
	if (MachineHintText != nullptr)
	{
		MachineHintText->SetVisibility(ESlateVisibility::Collapsed);
	}
}

// ---------------------------------------------------------------------------
// 右下：建造栏（仅建造模式；2 列 × 23 项）
// ---------------------------------------------------------------------------
void UFactoryHUDWidget::BuildBuildPaletteFrame()
{
	BuildPaletteFrame = UFactorySciFiFrame::Create(this, TEXT("BuildPaletteFrame"),
	                                               FactoryUI::ColorAccent);
	if (BuildPaletteFrame == nullptr)
	{
		return;
	}
	BuildPaletteFrame->SetContentPadding(FMargin(8.0f, 6.0f));
	if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(BuildPaletteFrame))
	{
		PanelSlot->SetAnchors(FAnchors(1.0f, 1.0f));
		PanelSlot->SetAlignment(FVector2D(1.0f, 1.0f));
		PanelSlot->SetPosition(FVector2D(-24.0f, -84.0f));
		PanelSlot->SetAutoSize(true);
		PanelSlot->SetZOrder(12);
	}
	BuildPaletteFrame->SetFrameSizeOverride(392.0f, 0.0f);
	BuildPaletteFrame->SetVisibility(ESlateVisibility::Collapsed);

	UVerticalBox* Box = BuildPaletteFrame->GetContentBox();
	if (Box == nullptr)
	{
		return;
	}
	BuildPaletteTitle = FactoryUI::MakeText(WidgetTree, TEXT("BuildPaletteTitle"), FactoryUI::FontMicro,
	                                        FactoryUI::ColorTitleInk);
	if (BuildPaletteTitle != nullptr)
	{
		BuildPaletteTitle->SetText(FText::FromString(TEXT("建造栏   B U I L D")));
		BuildPaletteTitle->SetFont(FactoryUI::MakeHeavyFont(FactoryUI::FontMicro));
		BuildPaletteTitle->SetShadowOffset(FVector2D::ZeroVector);
		BuildPaletteTitle->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		// S51b：建造栏标题也统一成亮绿实底 + 黑字字幕条。
		UBorder* PaletteTitlePlate = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("BuildPaletteTitlePlate"));
		if (PaletteTitlePlate != nullptr)
		{
			PaletteTitlePlate->SetBrushColor(FactoryUI::ColorTitlePlate);
			PaletteTitlePlate->SetPadding(FMargin(5.0f, 1.0f, 5.0f, 2.0f));
			PaletteTitlePlate->SetHorizontalAlignment(HAlign_Left);
			PaletteTitlePlate->SetVerticalAlignment(VAlign_Center);
			PaletteTitlePlate->SetVisibility(ESlateVisibility::HitTestInvisible);
			PaletteTitlePlate->SetContent(BuildPaletteTitle);
			if (UVerticalBoxSlot* TitleSlot = Box->AddChildToVerticalBox(PaletteTitlePlate))
			{
				TitleSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 3.0f));
			}
		}
	}
	// 清单 8/9/10：分类/子类/尺寸筛选提示行。
	BuildFilterText = FactoryUI::MakeText(WidgetTree, TEXT("BuildFilterText"), FactoryUI::FontMicro,
	                                      FactoryUI::ColorDim);
	if (BuildFilterText != nullptr)
	{
		BuildFilterText->SetText(FText::FromString(TEXT("筛选：全部   [滚轮 切换分类]")));
		AddLine(Box, BuildFilterText, 0.0f, 3.0f);
	}
	BuildBuildPalette(Box, nullptr);
}

// ---------------------------------------------------------------------------
// 底部中：10 格快捷栏（数字 1..9 / 0，与 S25 背包 0..9 对齐）
// ---------------------------------------------------------------------------
void UFactoryHUDWidget::BuildHotbar()
{
	HotbarRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(),
	                                                        TEXT("HotbarRow"));
	if (HotbarRow == nullptr)
	{
		return;
	}
	if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(HotbarRow))
	{
		PanelSlot->SetAnchors(FAnchors(0.5f, 1.0f));
		PanelSlot->SetAlignment(FVector2D(0.5f, 1.0f));
		PanelSlot->SetPosition(FVector2D(0.0f, -14.0f));
		PanelSlot->SetAutoSize(true);
		PanelSlot->SetZOrder(8);
	}
	HotbarRow->SetVisibility(ESlateVisibility::SelfHitTestInvisible);

	for (int32 Index = 0; Index < World::Game::InventoryHotbarSlots; ++Index)
	{
		// S52：快捷栏不再写「物品名×数量」，每格改成一张图案卡：
		// 物品图标居中、数量右下角、数字键序号左上角。
		USizeBox* SlotSize = WidgetTree->ConstructWidget<USizeBox>(
		    USizeBox::StaticClass(), *FString::Printf(TEXT("HotbarSlot%d"), Index));
		if (SlotSize == nullptr)
		{
			continue;
		}
		SlotSize->SetWidthOverride(52.0f);
		SlotSize->SetHeightOverride(52.0f);

		UBorder* Edge = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), *FString::Printf(TEXT("HotbarEdge%d"), Index));
		if (Edge == nullptr)
		{
			continue;
		}
		Edge->SetBrushColor(FactoryUI::ColorPanelEdgeDim);
		Edge->SetPadding(FMargin(1.5f));
		Edge->SetVisibility(ESlateVisibility::HitTestInvisible);

		UBorder* Fill = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), *FString::Printf(TEXT("HotbarFill%d"), Index));
		if (Fill == nullptr)
		{
			continue;
		}
		Fill->SetBrushColor(FactoryUI::ColorCellFill);
		Fill->SetPadding(FMargin(2.0f));
		Fill->SetVisibility(ESlateVisibility::HitTestInvisible);
		Edge->SetContent(Fill);

		UOverlay* Overlay = WidgetTree->ConstructWidget<UOverlay>(
		    UOverlay::StaticClass(), *FString::Printf(TEXT("HotbarOverlay%d"), Index));
		if (Overlay == nullptr)
		{
			continue;
		}
		Fill->SetContent(Overlay);

		USizeBox* IconBox = WidgetTree->ConstructWidget<USizeBox>(
		    USizeBox::StaticClass(), *FString::Printf(TEXT("HotbarIconBox%d"), Index));
		UImage* Icon = nullptr;
		if (IconBox != nullptr)
		{
			IconBox->SetWidthOverride(38.0f);
			IconBox->SetHeightOverride(38.0f);
			Icon = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass(),
			                                          *FString::Printf(TEXT("HotbarIcon%d"), Index));
			if (Icon != nullptr)
			{
				Icon->SetVisibility(ESlateVisibility::Collapsed);
				IconBox->AddChild(Icon);
			}
			if (UOverlaySlot* IconSlot = Overlay->AddChildToOverlay(IconBox))
			{
				IconSlot->SetHorizontalAlignment(HAlign_Center);
				IconSlot->SetVerticalAlignment(VAlign_Center);
			}
		}

		UTextBlock* Glyph = FactoryUI::MakeText(
		    WidgetTree, *FString::Printf(TEXT("HotbarGlyph%d"), Index), 16, FactoryUI::ColorText);
		if (Glyph != nullptr)
		{
			Glyph->SetJustification(ETextJustify::Center);
			Glyph->SetVisibility(ESlateVisibility::Collapsed);
			if (UOverlaySlot* GlyphSlot = Overlay->AddChildToOverlay(Glyph))
			{
				GlyphSlot->SetHorizontalAlignment(HAlign_Center);
				GlyphSlot->SetVerticalAlignment(VAlign_Center);
			}
		}

		UTextBlock* Key = FactoryUI::MakeText(
		    WidgetTree, *FString::Printf(TEXT("HotbarKey%d"), Index), 10, FactoryUI::ColorFaint);
		if (Key != nullptr)
		{
			Key->SetText(FText::FromString(Index == 9 ? TEXT("0") : FString::FromInt(Index + 1)));
			if (UOverlaySlot* KeySlot = Overlay->AddChildToOverlay(Key))
			{
				KeySlot->SetHorizontalAlignment(HAlign_Left);
				KeySlot->SetVerticalAlignment(VAlign_Top);
				KeySlot->SetPadding(FMargin(3.0f, 1.0f, 0.0f, 0.0f));
			}
		}

		UTextBlock* Count = FactoryUI::MakeText(
		    WidgetTree, *FString::Printf(TEXT("HotbarCount%d"), Index), 11, FactoryUI::ColorText);
		if (Count != nullptr)
		{
			Count->SetJustification(ETextJustify::Right);
			Count->SetShadowOffset(FVector2D(1.0f, 1.0f));
			Count->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.95f));
			Count->SetVisibility(ESlateVisibility::Collapsed);
			if (UOverlaySlot* CountSlot = Overlay->AddChildToOverlay(Count))
			{
				CountSlot->SetHorizontalAlignment(HAlign_Right);
				CountSlot->SetVerticalAlignment(VAlign_Bottom);
				CountSlot->SetPadding(FMargin(0.0f, 0.0f, 3.0f, 1.0f));
			}
		}

		SlotSize->AddChild(Edge);
		if (UHorizontalBoxSlot* BoxSlot = HotbarRow->AddChildToHorizontalBox(SlotSize))
		{
			BoxSlot->SetPadding(FMargin(2.0f));
		}
		HotbarBorders.Add(Edge);
		HotbarIcons.Add(Icon);
		HotbarGlyphs.Add(Glyph);
		HotbarKeys.Add(Key);
		HotbarCounts.Add(Count);
	}

	// S52：能源格 —— 快捷栏右侧一格里显示电力百分比（原左上角状态带已删除）。
	USizeBox* PowerSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(),
	                                                            TEXT("HotbarPowerSize"));
	if (PowerSize != nullptr)
	{
		PowerSize->SetWidthOverride(96.0f);
		PowerSize->SetHeightOverride(52.0f);
		UBorder* PowerEdge = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),
	                                                          TEXT("HotbarPowerEdge"));
		if (PowerEdge != nullptr)
		{
			PowerEdge->SetBrushColor(FactoryUI::ColorPanelEdgeDim);
			PowerEdge->SetPadding(FMargin(1.5f));
			PowerEdge->SetVisibility(ESlateVisibility::HitTestInvisible);
			UBorder* PowerFill = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),
		                                                              TEXT("HotbarPowerFill"));
			if (PowerFill != nullptr)
			{
				PowerFill->SetBrushColor(FactoryUI::ColorCellFill);
				PowerFill->SetPadding(FMargin(7.0f, 3.0f, 5.0f, 3.0f));
				PowerFill->SetVisibility(ESlateVisibility::HitTestInvisible);
				UVerticalBox* PowerBox = WidgetTree->ConstructWidget<UVerticalBox>(
				    UVerticalBox::StaticClass(), TEXT("HotbarPowerBox"));
				if (PowerBox != nullptr)
				{
					UTextBlock* PowerLabel = FactoryUI::MakeText(WidgetTree, TEXT("HotbarPowerLabel"),
					                                            FactoryUI::FontMicro,
					                                            FactoryUI::ColorFaint);
					if (PowerLabel != nullptr)
					{
						PowerLabel->SetText(FText::FromString(TEXT("能源")));
						PowerBox->AddChildToVerticalBox(PowerLabel);
					}
					PowerChipText = FactoryUI::MakeText(WidgetTree, TEXT("HotbarPowerValue"),
					                                   FactoryUI::FontBody, FactoryUI::ColorGreen);
					if (PowerChipText != nullptr)
					{
						PowerChipText->SetText(FText::FromString(TEXT("100%")));
						PowerChipText->SetJustification(ETextJustify::Left);
						PowerBox->AddChildToVerticalBox(PowerChipText);
					}
					PowerFill->SetContent(PowerBox);
				}
				PowerEdge->SetContent(PowerFill);
			}
			PowerSize->AddChild(PowerEdge);
			HotbarRow->AddChildToHorizontalBox(PowerSize);
		}
	}
}

// ---------------------------------------------------------------------------
// 中央：1 px 准心
// ---------------------------------------------------------------------------
void UFactoryHUDWidget::BuildCrosshair()
{
	CrosshairCanvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(),
	                                                           TEXT("CrosshairCanvas"));
	if (CrosshairCanvas == nullptr)
	{
		return;
	}
	if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(CrosshairCanvas))
	{
		PanelSlot->SetAnchors(FAnchors(0.5f, 0.5f));
		PanelSlot->SetAlignment(FVector2D(0.5f, 0.5f));
		PanelSlot->SetPosition(FVector2D(0.0f, 0.0f));
		PanelSlot->SetSize(FVector2D(44.0f, 44.0f));
		PanelSlot->SetAutoSize(false);
		PanelSlot->SetZOrder(80);
	}
	CrosshairCanvas->SetVisibility(ESlateVisibility::HitTestInvisible);

	CrosshairThickness = 0.0f;
	int32 PartIndex = 0;
	auto AddPart = [this, &PartIndex](float X, float Y, float Width, float Height)
	{
		const float Extent = FMath::Min(Width, Height);
		CrosshairThickness =
		    CrosshairThickness <= 0.0f ? Extent : FMath::Min(CrosshairThickness, Extent);

		// 1 px 黑底（右下偏 1 px）保证亮天空/白机器上也看得清，但不加粗、不发光。
		UBorder* Shadow = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), *FString::Printf(TEXT("CrosshairShadow%d"), PartIndex));
		if (Shadow == nullptr)
		{
			return;
		}
		Shadow->SetBrushColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.70f));
		Shadow->SetPadding(FMargin(0.0f));
		Shadow->SetVisibility(ESlateVisibility::HitTestInvisible);
		if (UCanvasPanelSlot* ShadowSlot = CrosshairCanvas->AddChildToCanvas(Shadow))
		{
			ShadowSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			ShadowSlot->SetPosition(FVector2D(X + 1.0f, Y + 1.0f));
			ShadowSlot->SetSize(FVector2D(Width, Height));
			ShadowSlot->SetAutoSize(false);
			ShadowSlot->SetZOrder(0);
		}

		UBorder* Part = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), *FString::Printf(TEXT("CrosshairPart%d"), PartIndex++));
		if (Part == nullptr)
		{
			return;
		}
		Part->SetBrushColor(FLinearColor(0.92f, 0.98f, 1.0f, 0.95f));
		Part->SetPadding(FMargin(0.0f));
		Part->SetVisibility(ESlateVisibility::HitTestInvisible);
		if (UCanvasPanelSlot* PartSlot = CrosshairCanvas->AddChildToCanvas(Part))
		{
			PartSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			PartSlot->SetPosition(FVector2D(X, Y));
			PartSlot->SetSize(FVector2D(Width, Height));
			PartSlot->SetAutoSize(false);
			PartSlot->SetZOrder(1);
		}
		CrosshairParts.Add(Part);
	};
	// 44×44：四条 7 px 的 1 px 线 + 中心 1 px 点，间隙 3 px。
	AddPart(21.0f, 3.0f, 1.0f, 7.0f);
	AddPart(21.0f, 34.0f, 1.0f, 7.0f);
	AddPart(3.0f, 21.0f, 7.0f, 1.0f);
	AddPart(34.0f, 21.0f, 7.0f, 1.0f);
	AddPart(21.0f, 21.0f, 1.0f, 1.0f);
}

// ---------------------------------------------------------------------------
// 中央：一行交互提示（无卡片底）
// ---------------------------------------------------------------------------
void UFactoryHUDWidget::BuildInteractionHint()
{
	InteractionBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(),
	                                                       TEXT("InteractionBox"));
	if (InteractionBox == nullptr)
	{
		return;
	}
	InteractionBox->SetWidthOverride(860.0f);
	if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(InteractionBox))
	{
		PanelSlot->SetAnchors(FAnchors(0.5f, 0.5f));
		PanelSlot->SetAlignment(FVector2D(0.5f, 0.0f));
		PanelSlot->SetPosition(FVector2D(0.0f, 30.0f));
		PanelSlot->SetAutoSize(true);
		PanelSlot->SetZOrder(70);
	}
	InteractionText = FactoryUI::MakeText(WidgetTree, TEXT("InteractionText"), FactoryUI::FontSmall,
	                                      FLinearColor(0.92f, 0.98f, 1.0f, 1.0f));
	if (InteractionText != nullptr)
	{
		InteractionText->SetJustification(ETextJustify::Center);
		InteractionText->SetAutoWrapText(false);
		InteractionBox->AddChild(InteractionText);
	}
	InteractionBox->SetVisibility(ESlateVisibility::Collapsed);
}

// ---------------------------------------------------------------------------
// 面板：物品栏 / 科技树 / 机器面板（沿用各自布局，只换外层风格 token）
// ---------------------------------------------------------------------------
void UFactoryHUDWidget::CreateSubPanels()
{
	UWorld* OwnerWorld = GetWorld();
	InventoryPanel = OwnerWorld != nullptr
	                     ? CreateWidget<UFactoryInventoryWidget>(OwnerWorld,
	                                                            UFactoryInventoryWidget::StaticClass())
	                     : nullptr;
	if (InventoryPanel != nullptr)
	{
		if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(InventoryPanel))
		{
			PanelSlot->SetAnchors(FAnchors(0.5f, 0.5f));
			PanelSlot->SetAlignment(FVector2D(0.5f, 0.5f));
			PanelSlot->SetPosition(FVector2D(0.0f, 0.0f));
			PanelSlot->SetAutoSize(true);
			PanelSlot->SetZOrder(30);
		}
		InventoryPanel->SetPanelVisible(false);
	}

	TechTreePanel = OwnerWorld != nullptr
	                    ? CreateWidget<UFactoryTechTreeWidget>(OwnerWorld,
	                                                           UFactoryTechTreeWidget::StaticClass())
	                    : nullptr;
	if (TechTreePanel != nullptr)
	{
		TechTreePanel->SetOwnerHud(this);
		if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(TechTreePanel))
		{
			PanelSlot->SetAnchors(FAnchors(0.0f, 0.0f, 1.0f, 1.0f));
			PanelSlot->SetOffsets(FMargin(0.0f));
			PanelSlot->SetAutoSize(false);
			PanelSlot->SetZOrder(50);
		}
		TechTreePanel->SetOpen(false);
	}

	MachinePanel = OwnerWorld != nullptr
	                   ? CreateWidget<UFactoryMachinePanelWidget>(OwnerWorld,
	                                                              UFactoryMachinePanelWidget::StaticClass())
	                   : nullptr;
	if (MachinePanel != nullptr)
	{
		MachinePanel->SetOwnerHud(this);
		if (UCanvasPanelSlot* PanelSlot = RootCanvas->AddChildToCanvas(MachinePanel))
		{
			PanelSlot->SetAnchors(FAnchors(0.5f, 0.5f));
			PanelSlot->SetAlignment(FVector2D(0.5f, 0.5f));
			PanelSlot->SetPosition(FVector2D(0.0f, 0.0f));
			PanelSlot->SetSize(FVector2D(940.0f, 700.0f));
			PanelSlot->SetAutoSize(false);
			PanelSlot->SetZOrder(55);
		}
		MachinePanel->ClosePanel();
	}
}

void UFactoryHUDWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	RefreshFromSimulation();

	// S51：动画辅助每帧推进（Off 档它们在 Tick 里自行复位，这里不额外分配内存）。
	ToastTypewriter.Tick(InDeltaTime);

	// 首次进入摘要：消费 S9.5 的英文 hint（保留日志给自动验收），显示一行中文场景摘要。
	if (!bWelcomeHintConsumed)
	{
		UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
		USimSubsystem* Sim = USimSubsystem::Get(Context);
		FString Hint;
		if (Sim != nullptr && Sim->ConsumeWelcomeHint(Hint))
		{
			bWelcomeHintConsumed = true;
			UE_LOG(LogWorldHud, Display, TEXT("[S9.5] welcome: %s"), *Hint);
			FString ChineseWelcome;
			BuildWelcomeText(Sim, ChineseWelcome);
			ShowWelcome(ChineseWelcome, 6.0f);
		}
	}

	if (ToastRemainingSeconds > 0.0f)
	{
		ToastRemainingSeconds -= InDeltaTime;
		if (ToastRemainingSeconds <= 0.0f)
		{
			LastToastLine.Reset();
			ToastTypewriter.Reset();
			if (ToastFrame != nullptr)
			{
				ToastFrame->SetVisibility(ESlateVisibility::Collapsed);
			}
		}
	}

	if (WelcomeRemainingSeconds > 0.0f)
	{
		WelcomeRemainingSeconds -= InDeltaTime;
	}
}

void UFactoryHUDWidget::RefreshFromSimulation()
{
	if (!bLayoutBuilt)
	{
		BuildLayout();
	}

	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;

	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}

	const World::Game::FHudState State = Sim->GetRuntime().BuildHudState();
	AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(GetOwningPlayer());
	const World::Game::FPlayerSurvival& Survival = Sim->GetSurvival();
	const World::Game::FCombatModel& Combat = Sim->GetCombat();

	// ---- 能源 / 威胁：电力挪到快捷栏右侧；生命显示已按需求隐藏 ----
	const bool bPowerOk = State.PowerSupplyPercent >= 100;
	LastPowerDisplayLine = FString::Printf(TEXT("电力 %d%%   （%d / %d kW）"), State.PowerSupplyPercent,
	                                       State.PowerGenerationKw, State.PowerLoadKw);
	if (PowerChipText != nullptr)
	{
		PowerChipText->SetText(FText::FromString(FactoryUI::PadPercent(State.PowerSupplyPercent, 5)));
		PowerChipText->SetColorAndOpacity(FSlateColor(bPowerOk ? FactoryUI::ColorGreen : FactoryUI::ColorRed));
	}
	const bool bHealthOk = State.Health > 0;
	const int32 ThreatCount = Combat.GetAliveCount();
	LastStatusLine = FString::Printf(TEXT("电力 %d%% · 威胁 %d"), State.PowerSupplyPercent, ThreatCount);

	// ---- S51：警报 / 警告（全屏极淡色 + 撕裂带；只在「刚进入异常」那一帧触发一次）----
	const bool bPowerCritical = State.PowerSupplyPercent < 25;
	const bool bHealthCritical = !bHealthOk;
	// 环境威胁全场同时存活上限是 2（Combat.h S10.5），到 2 就算「威胁高」。
	const bool bThreatCritical = ThreatCount >= 2;
	if (FxLayer != nullptr)
	{
		FxLayer->SetWarning(bPowerCritical || bHealthCritical);
		if (!bFxAlertStateInit)
		{
			// 首帧只记基线：读档/切场景回来不该补弹一次历史警报。
			bFxAlertStateInit = true;
		}
		else if (bPowerCritical && !bFxPowerCriticalPrev)
		{
			FxLayer->NotifyAlert(FactoryUI::ColorRed, 1.2f);
		}
		else if (bHealthCritical && !bFxHealthCriticalPrev)
		{
			FxLayer->NotifyAlert(FactoryUI::ColorRed, 1.2f);
		}
		else if (bThreatCritical && !bFxThreatCriticalPrev)
		{
			FxLayer->NotifyAlert(FactoryUI::ColorAmber, 1.2f);
		}
		bFxPowerCriticalPrev = bPowerCritical;
		bFxHealthCriticalPrev = bHealthCritical;
		bFxThreatCriticalPrev = bThreatCritical;
	}

	// ---- 英文内部行保留（S8 自测）----
	LastShieldLine = FString::Printf(
	    TEXT("SHIELD %d / %d   %s"), Survival.GetPower(), World::Game::FPlayerSurvival::MaxPower,
	    Survival.IsSlowed() ? TEXT("SLOWED - RECHARGE NEAR A POWERED SUPPLY TOWER")
	                        : (Survival.HasShield() ? TEXT("OK") : TEXT("DOWN")));
	LastTechLine = UTF8_TO_TCHAR(World::Game::FormatTechStatus(Sim->GetRuntime().GetWorld()).c_str());
	LastCombatLine = UTF8_TO_TCHAR(Combat.FormatSummary(Sim->GetRuntime().GetWorld()).c_str());

	// ---- 提醒行：供电警告 / 护盾破裂（只有异常时出现）----
	const World::Game::FPowerOverlayData& PowerData = Sim->GetPowerModel().GetData();
	LastWarningLine = PowerData.NodeCount > 0 ? UTF8_TO_TCHAR(PowerData.Warning.c_str()) : FString();
	// ---- 目标一行（U 折叠）+ 引导小字（不带键位）----
	LastNextUnlockLine = FactoryUI::FormatNextTechLine(Sim->GetRuntime().GetWorld());
	if (NextTechText != nullptr)
	{
		NextTechText->SetText(FText::FromString(FString::Printf(TEXT("目标 · %s"), *LastNextUnlockLine)));
	}
	UpdateGuide();

	FString SimToast;
	if (Sim->ConsumeToast(SimToast))
	{
		ShowToast(SimToast, 4.5f);
	}
	// S51：打字机进行中不覆盖（ShowToast 起、NativeTick 推进，这里每帧重写会把文字跳回全文）。
	if (ToastRemainingSeconds > 0.0f && ToastText != nullptr && !ToastTypewriter.IsRunning())
	{
		ToastText->SetText(FText::FromString(LastToastLine));
	}

	RefreshBuildLines();
	RefreshBuildPalette();
	RefreshHotbar();

	if (InventoryPanel != nullptr && InventoryPanel->IsPanelVisible())
	{
		InventoryPanel->RefreshAll();
	}

	// ---- 可见性：建造提示/建造栏只在建造模式出现；快捷栏在面板打开时收起 ----
	const bool bOverlay = IsAnyOverlayOpen();
	const bool bBuildMode = PC != nullptr && (PC->IsBuildCameraActive() || PC->IsDemolishMode());
	if (BuildFrame != nullptr)
	{
		BuildFrame->SetVisibility(!bOverlay && bBuildMode ? ESlateVisibility::SelfHitTestInvisible
		                                                  : ESlateVisibility::Collapsed);
	}
	if (BuildPaletteFrame != nullptr)
	{
		BuildPaletteFrame->SetVisibility(!bOverlay && bBuildMode ? ESlateVisibility::SelfHitTestInvisible
		                                                         : ESlateVisibility::Collapsed);
	}
	if (HotbarRow != nullptr)
	{
		HotbarRow->SetVisibility(bOverlay ? ESlateVisibility::Collapsed
		                                  : ESlateVisibility::SelfHitTestInvisible);
	}
	if (GoalFrame != nullptr)
	{
		GoalFrame->SetVisibility(bGoalFolded ? ESlateVisibility::Collapsed
		                                     : ESlateVisibility::HitTestInvisible);
	}
}

void UFactoryHUDWidget::BuildBuildPalette(UVerticalBox* ParentBox, UBorder* ParentInner)
{
	(void)ParentInner;
	if (ParentBox == nullptr || WidgetTree == nullptr)
	{
		return;
	}
	BuildChipBorders.Reset();
	BuildChipTexts.Reset();

	const int32 DefCount = World::Game::BuildDefCount;
	const int32 Columns = 2;
	for (int32 Index = 0; Index < DefCount; Index += Columns)
	{
		UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(
		    UHorizontalBox::StaticClass(), *FString::Printf(TEXT("BuildPaletteRow%d"), Index));
		if (Row == nullptr)
		{
			continue;
		}
		for (int32 Column = 0; Column < Columns; ++Column)
		{
			const int32 SlotIndex = Index + Column;
			USizeBox* ChipSize = WidgetTree->ConstructWidget<USizeBox>(
			    USizeBox::StaticClass(), *FString::Printf(TEXT("BuildChipSize%d"), SlotIndex));
			if (ChipSize == nullptr)
			{
				continue;
			}
			ChipSize->SetWidthOverride(184.0f);
			ChipSize->SetHeightOverride(20.0f);
			UBorder* ChipEdge = WidgetTree->ConstructWidget<UBorder>(
			    UBorder::StaticClass(), *FString::Printf(TEXT("BuildChip%d"), SlotIndex));
			if (ChipEdge == nullptr)
			{
				continue;
			}
			ChipEdge->SetBrushColor(FactoryUI::ColorPanelEdgeDim);
			ChipEdge->SetPadding(FMargin(FactoryUI::FrameLineThickness));
			ChipEdge->SetVisibility(ESlateVisibility::HitTestInvisible);
			UBorder* ChipFill = WidgetTree->ConstructWidget<UBorder>(
			    UBorder::StaticClass(), *FString::Printf(TEXT("BuildChipFill%d"), SlotIndex));
			if (ChipFill == nullptr)
			{
				continue;
			}
			ChipFill->SetBrushColor(FactoryUI::ColorCellFill);
			ChipFill->SetPadding(FMargin(5.0f, 0.0f));
			ChipFill->SetVisibility(ESlateVisibility::HitTestInvisible);
			ChipEdge->SetContent(ChipFill);
			UTextBlock* Text = FactoryUI::MakeText(
			    WidgetTree, *FString::Printf(TEXT("BuildChipText%d"), SlotIndex), FactoryUI::FontMicro,
			    FactoryUI::ColorText);
			if (Text != nullptr)
			{
				Text->SetAutoWrapText(false);
				ChipFill->SetContent(Text);
			}
			ChipSize->AddChild(ChipEdge);
			if (UHorizontalBoxSlot* BoxSlot = Row->AddChildToHorizontalBox(ChipSize))
			{
				BoxSlot->SetPadding(FMargin(1.0f));
			}
			BuildChipBorders.Add(ChipEdge);
			BuildChipTexts.Add(Text);
		}
		if (UVerticalBoxSlot* BoxSlot = ParentBox->AddChildToVerticalBox(Row))
		{
			BoxSlot->SetPadding(FMargin(0.0f));
		}
	}
	UE_LOG(LogWorldHud, Display, TEXT("[S11] build palette built (%d chips)"), BuildChipTexts.Num());
}

void UFactoryHUDWidget::RefreshBuildPalette()
{
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady() || Sim->GetBuildSystem() == nullptr)
	{
		return;
	}
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
	const World::Game::FBuildSystem* Builder = Sim->GetBuildSystem();
	const auto& Defs = World::Game::GetBuildDefs();
	const bool bGateEnabled = Sim->IsTechGateEnabled();
	const int32 Selected = Builder->GetSelectedIndex();
	const int32 DefCount = World::Game::BuildDefCount;
	// 清单 8/9/10：只显示当前筛选下的建造项；chip 序号保留绝对建造下标（数字键含义不变）。
	const World::Game::EBuildFilter Filter = Builder->GetBuildFilter();
	const std::vector<int32_t> Visible = Builder->VisibleBuildIndices();

	if (BuildFilterText != nullptr)
	{
		BuildFilterText->SetText(FText::FromString(FString::Printf(
		    TEXT("筛选：%s   %d/%d 项   [滚轮 切换分类]"),
		    UTF8_TO_TCHAR(World::Game::BuildFilterName(Filter)),
		    static_cast<int32>(Visible.size()), DefCount)));
	}

	int32 Locked = 0;
	int32 Unlocked = 0;
	FString SelectedText;
	for (int32 ChipIndex = 0; ChipIndex < BuildChipTexts.Num() && ChipIndex < static_cast<int32>(Visible.size()); ++ChipIndex)
	{
		const int32 Index = Visible[static_cast<std::size_t>(ChipIndex)];
		const World::Game::FBuildDef& Def = Defs[static_cast<std::size_t>(Index)];
		const bool bLocked = bGateEnabled && !World::Game::IsBuildItemUnlocked(World, Def.ItemId);
		const bool bSelected = Index == Selected;
		const FString Name = FactoryUI::ItemName(Def.ItemId);
		FString Text = FString::Printf(TEXT("%s %s"), *FactoryUI::PadNumber(Index + 1, 2), *Name);
		if (bLocked)
		{
			Text += TEXT(" · 锁");
			++Locked;
		}
		else
		{
			++Unlocked;
		}
		if (bSelected)
		{
			SelectedText = Name;
			Text += TEXT(" ›");
		}
		if (BuildChipTexts[ChipIndex] != nullptr)
		{
			BuildChipTexts[ChipIndex]->SetText(FText::FromString(Text));
			BuildChipTexts[ChipIndex]->SetColorAndOpacity(FSlateColor(
			    bLocked ? FactoryUI::ColorFaint
			            : (bSelected ? FactoryUI::ColorAccent : FactoryUI::ColorDim)));
		}
		if (BuildChipBorders.IsValidIndex(ChipIndex) && BuildChipBorders[ChipIndex] != nullptr)
		{
			BuildChipBorders[ChipIndex]->SetBrushColor(
			    bSelected ? FactoryUI::ColorAccent
			              : (bLocked ? FactoryUI::ColorPanelEdgeDim : FactoryUI::ColorPanelEdge));
		}
	}
	// 空出未使用的 chip（筛选后条目变少）。
	for (int32 ChipIndex = static_cast<int32>(Visible.size()); ChipIndex < BuildChipTexts.Num(); ++ChipIndex)
	{
		if (BuildChipTexts[ChipIndex] != nullptr)
		{
			BuildChipTexts[ChipIndex]->SetText(FText::GetEmpty());
		}
		if (BuildChipBorders.IsValidIndex(ChipIndex) && BuildChipBorders[ChipIndex] != nullptr)
		{
			BuildChipBorders[ChipIndex]->SetBrushColor(FactoryUI::ColorPanelEdgeDim);
		}
	}
	if (BuildPaletteTitle != nullptr)
	{
		BuildPaletteTitle->SetText(FText::FromString(FString::Printf(
		    TEXT("建造栏   B U I L D   %d/%d · 锁定 %d"), Selected + 1, static_cast<int32>(DefCount), Locked)));
	}
	LastBuildPaletteLine = FString::Printf(
	    TEXT("palette=%d unlocked=%d locked=%d selected=%d:%s"), BuildChipTexts.Num(), Unlocked, Locked,
	    Selected + 1, SelectedText.IsEmpty() ? TEXT("--") : *SelectedText);
}

int32 UFactoryHUDWidget::GetBuildPaletteLockedCount() const
{
	UObject* Context = GetOwningPlayer() != nullptr
	                       ? static_cast<UObject*>(GetOwningPlayer())
	                       : const_cast<UFactoryHUDWidget*>(this);
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady() || !Sim->IsTechGateEnabled())
	{
		return 0;
	}
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
	const auto& Defs = World::Game::GetBuildDefs();
	int32 Locked = 0;
	for (int32 Index = 0; Index < static_cast<int32>(Defs.size()); ++Index)
	{
		if (!World::Game::IsBuildItemUnlocked(World, Defs[static_cast<std::size_t>(Index)].ItemId))
		{
			++Locked;
		}
	}
	return Locked;
}

void UFactoryHUDWidget::RefreshBuildLines()
{
	AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(GetOwningPlayer());
	if (PC == nullptr)
	{
		return;
	}
	LastBuildLine = PC->GetBuildStatusText();
	LastGhostLine = PC->GetGhostStatusText();
	if (BuildText != nullptr)
	{
		BuildText->SetText(FText::FromString(PC->GetBuildStatusTextCN()));
	}
	if (GhostText != nullptr)
	{
		GhostText->SetText(FText::FromString(PC->GetGhostStatusTextCN()));
	}
	if (MachineHintText != nullptr)
	{
		const FString Hint = PC->GetMachineHintTextCN();
		MachineHintText->SetText(FText::FromString(Hint));
		MachineHintText->SetVisibility(Hint.IsEmpty() ? ESlateVisibility::Collapsed
		                                              : ESlateVisibility::HitTestInvisible);
	}
}

void UFactoryHUDWidget::RefreshHotbar()
{
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	const World::Game::FInventory& Inventory = Sim->GetInventory();
	const int32 Selected = InventoryPanel != nullptr ? InventoryPanel->GetSelectedHotbar() : 0;
	FString Summary;
	for (int32 Index = 0; Index < HotbarBorders.Num(); ++Index)
	{
		if (!Inventory.IsValidSlot(Index))
		{
			continue;
		}
		const World::Game::FInvSlot& Data = Inventory.GetSlot(Index);
		const FString KeyLabel = Index == 9 ? FString(TEXT("0")) : FString::FromInt(Index + 1);
		const bool bEmpty = Data.IsEmpty();
		const FString Name = bEmpty ? FString() : FactoryUI::ItemName(Data.ItemId);
		UTexture2D* IconTexture = bEmpty ? nullptr : FactoryUI::GetItemIcon(Data.ItemId);
		if (HotbarIcons.IsValidIndex(Index) && HotbarIcons[Index] != nullptr)
		{
			if (IconTexture != nullptr)
			{
				HotbarIcons[Index]->SetBrushFromTexture(IconTexture, /*bMatchSize=*/false);
				HotbarIcons[Index]->SetVisibility(ESlateVisibility::HitTestInvisible);
			}
			else
			{
				HotbarIcons[Index]->SetVisibility(ESlateVisibility::Collapsed);
			}
		}
		if (HotbarGlyphs.IsValidIndex(Index) && HotbarGlyphs[Index] != nullptr)
		{
			const bool bGlyph = !bEmpty && IconTexture == nullptr;
			if (bGlyph)
			{
				HotbarGlyphs[Index]->SetText(FText::FromString(Name.Left(1)));
			}
			HotbarGlyphs[Index]->SetVisibility(bGlyph ? ESlateVisibility::HitTestInvisible
			                                          : ESlateVisibility::Collapsed);
		}
		if (HotbarCounts.IsValidIndex(Index) && HotbarCounts[Index] != nullptr)
		{
			const bool bCount = !bEmpty && Data.Count > 1;
			if (bCount)
			{
				HotbarCounts[Index]->SetText(FText::AsNumber(static_cast<int32>(Data.Count)));
			}
			HotbarCounts[Index]->SetVisibility(bCount ? ESlateVisibility::HitTestInvisible
			                                          : ESlateVisibility::Collapsed);
		}
		if (HotbarKeys.IsValidIndex(Index) && HotbarKeys[Index] != nullptr)
		{
			HotbarKeys[Index]->SetColorAndOpacity(FSlateColor(
			    Index == Selected ? FactoryUI::ColorAccent
			                      : (bEmpty ? FactoryUI::ColorFaint : FactoryUI::ColorText)));
		}
		if (HotbarBorders.IsValidIndex(Index) && HotbarBorders[Index] != nullptr)
		{
			HotbarBorders[Index]->SetBrushColor(Index == Selected ? FactoryUI::ColorAccent
			                                                      : FactoryUI::ColorPanelEdgeDim);
		}
		if (!bEmpty)
		{
			if (!Summary.IsEmpty())
			{
				Summary += TEXT(" · ");
			}
			Summary += FString::Printf(TEXT("%s:%s×%u"), *KeyLabel, *Name,
			                           static_cast<unsigned>(Data.Count));
		}
	}
	LastHotbarLine = Summary.IsEmpty() ? TEXT("快捷栏：空") : Summary;
}

void UFactoryHUDWidget::UpdateGuide()
{
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(GetOwningPlayer());
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
	if (PC != nullptr && PC->IsBuildCameraActive())
	{
		bGuideBuildCameraDone = true;
	}
	if (Sim->GetMachineCount() > 0)
	{
		bGuideMachineDone = true;
	}
	if (World.GetTech().CurrentTech != World::Data::InvalidId ||
	    World::Game::CountResearchedP1Techs(World) > World::Game::P1StarterTechCount)
	{
		bGuideResearchDone = true;
	}

	int32 NewStep = 0;
	if (!bGuideBuildCameraDone)
	{
		NewStep = 0;
	}
	else if (!bGuideMachineDone)
	{
		NewStep = 1;
	}
	else if (!bGuideTechOpened)
	{
		NewStep = 2;
	}
	else if (!bGuideResearchDone)
	{
		NewStep = 3;
	}
	else
	{
		NewStep = 4;
	}

	// S27：引导只写「做什么」，不写键位（键位只在 H 帮助 / 设置-控制页）。
	static const TCHAR* StepTexts[5] = {
	    TEXT("进入俯视建造视角"),
	    TEXT("选择建筑并放到地面"),
	    TEXT("打开科技树"),
	    TEXT("选择一项科技开始研究"),
	    TEXT("引导完成")};

	const bool bAdvanced = bGuideInitialized && NewStep > GuideStep;
	if (!bGuideInitialized)
	{
		bGuideInitialized = true;
	}
	GuideStep = NewStep;
	LastGuideLine = StepTexts[FMath::Clamp(GuideStep, 0, 4)];
	if (bAdvanced)
	{
		if (NewStep >= 4)
		{
			ShowToast(TEXT("新手引导完成"), 5.0f);
		}
		else
		{
			ShowToast(FString::Printf(TEXT("目标完成 · 下一步：%s"), *LastGuideLine), 4.0f);
		}
	}
	if (GuideText != nullptr)
	{
		if (GuideStep >= 4)
		{
			GuideText->SetText(FText::FromString(TEXT("引导完成")));
			GuideText->SetColorAndOpacity(FSlateColor(FactoryUI::ColorGreen));
		}
		else
		{
			GuideText->SetText(
			    FText::FromString(FString::Printf(TEXT("引导 %d/4 · %s"), GuideStep + 1, *LastGuideLine)));
			GuideText->SetColorAndOpacity(FSlateColor(FactoryUI::ColorFaint));
		}
	}
}

void UFactoryHUDWidget::BuildWelcomeText(class USimSubsystem* Sim, FString& OutText) const
{
	// S27：一行场景摘要，不带键位、不带多段长文。
	FString Intro;
	if (Sim != nullptr)
	{
		Intro = TEXT("新手开局 · 先采铁矿 → 熔炉 → 组装机");
	}
	OutText = Intro;
}

void UFactoryHUDWidget::ShowToast(const FString& Text, float Seconds)
{
	const FString Display = FactoryUI::LocalizeToast(Text);
	LastToastLine = Display;
	ToastRemainingSeconds = FMath::Max(1.0f, Seconds);
	if (ToastText != nullptr)
	{
		ToastText->SetText(FText::FromString(Display));
		// S51：ToastFrame 是 AutoSize，逐字出现时框会跟着字数忽宽忽窄。先按全文估一个
		// 最小宽度（Body=14：中文 1 字宽、ASCII 约 0.62），让打字过程中框保持稳定。
		float EstimatedWidth = 0.0f;
		for (int32 CharIndex = 0; CharIndex < Display.Len(); ++CharIndex)
		{
			const TCHAR Ch = Display[CharIndex];
			EstimatedWidth += (Ch >= 0x2E80) ? static_cast<float>(FactoryUI::FontBody)
			                                 : static_cast<float>(FactoryUI::FontBody) * 0.62f;
		}
		ToastText->SetMinDesiredWidth(EstimatedWidth + 6.0f);
	}
	// S51：逐字揭示（Off 档 Start 内部直接显示全文，不会残留光标）。
	ToastTypewriter.Start(Display);
	if (ToastFrame != nullptr)
	{
		ToastFrame->SetVisibility(ESlateVisibility::HitTestInvisible);
	}
	UE_LOG(LogWorldHud, Display, TEXT("[S10.2] toast: %s"), *Display);
}

void UFactoryHUDWidget::ShowWelcome(const FString& Text, float Seconds)
{
	LastWelcomeLine = Text;
	WelcomeRemainingSeconds = FMath::Max(1.0f, Seconds);
	UE_LOG(LogWorldHud, Display, TEXT("[S27] welcome(zh one-line): %s"),
	       *Text.Replace(TEXT("\n"), TEXT(" | ")));
}

void UFactoryHUDWidget::DismissWelcome()
{
	WelcomeRemainingSeconds = 0.0f;
}

void UFactoryHUDWidget::OpenTechTree()
{
	if (TechTreePanel == nullptr)
	{
		return;
	}
	if (IsInventoryOpen())
	{
		ToggleInventory();
	}
	CloseMachinePanel();
	TechTreePanel->SetOpen(true);
	bGuideTechOpened = true;
	UpdateGuide();
	UE_LOG(LogWorldHud, Display, TEXT("[S10.2] tech tree opened"));
}

void UFactoryHUDWidget::CloseTechTree()
{
	if (TechTreePanel != nullptr)
	{
		TechTreePanel->SetOpen(false);
	}
}

bool UFactoryHUDWidget::ToggleTechTree()
{
	if (TechTreePanel == nullptr)
	{
		return false;
	}
	if (TechTreePanel->IsOpen())
	{
		CloseTechTree();
		return false;
	}
	OpenTechTree();
	return true;
}

bool UFactoryHUDWidget::IsTechTreeOpen() const
{
	return TechTreePanel != nullptr && TechTreePanel->IsOpen();
}

bool UFactoryHUDWidget::OpenMachinePanelForTile(int32 X, int32 Y)
{
	if (MachinePanel == nullptr)
	{
		return false;
	}
	if (IsInventoryOpen())
	{
		ToggleInventory();
	}
	CloseTechTree();
	const bool bOk = MachinePanel->OpenForTile(X, Y);
	if (bOk)
	{
		UE_LOG(LogWorldHud, Display, TEXT("[S10.2] machine panel tile (%d,%d) -> %s"), X, Y,
		       *MachinePanel->GetTitleLine());
	}
	return bOk;
}

bool UFactoryHUDWidget::OpenMachinePanelForMachine(std::uint32_t EntityId)
{
	if (MachinePanel == nullptr)
	{
		return false;
	}
	if (IsInventoryOpen())
	{
		ToggleInventory();
	}
	CloseTechTree();
	return MachinePanel->OpenForMachine(EntityId);
}

void UFactoryHUDWidget::CloseMachinePanel()
{
	if (MachinePanel != nullptr)
	{
		MachinePanel->ClosePanel();
	}
}

bool UFactoryHUDWidget::IsMachinePanelOpen() const
{
	return MachinePanel != nullptr && MachinePanel->IsPanelOpen();
}

bool UFactoryHUDWidget::IsAnyOverlayOpen() const
{
	bool bHelpOpen = false;
	if (AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(GetOwningPlayer()))
	{
		bHelpOpen = PC->IsHelpOpen();
	}
	return IsInventoryOpen() || IsTechTreeOpen() || IsMachinePanelOpen() || bHelpOpen;
}

void UFactoryHUDWidget::ToggleGoalFold()
{
	bGoalFolded = !bGoalFolded;
	if (GoalFrame != nullptr)
	{
		GoalFrame->SetVisibility(bGoalFolded ? ESlateVisibility::Collapsed
		                                     : ESlateVisibility::HitTestInvisible);
	}
	UE_LOG(LogWorldHud, Display, TEXT("[S27] goal %s"), bGoalFolded ? TEXT("folded") : TEXT("expanded"));
}

// ---------------------------------------------------------------------------
// S18 准心 / 交互提示（S27：交互提示只有一行文本，无卡片底）
// ---------------------------------------------------------------------------

void UFactoryHUDWidget::SetInteractionTarget(const FString& Name, const FString& Hint,
                                             const FLinearColor& Color)
{
	CrosshairColor = Color;
	for (UBorder* Part : CrosshairParts)
	{
		if (Part != nullptr)
		{
			Part->SetBrushColor(Color);
		}
	}
	LastInteractionLine = Hint.IsEmpty() ? Name : FString::Printf(TEXT("%s　·　%s"), *Name, *Hint);
	if (InteractionText != nullptr)
	{
		InteractionText->SetText(FText::FromString(LastInteractionLine));
		InteractionText->SetColorAndOpacity(FSlateColor(Color));
	}
	if (InteractionBox != nullptr)
	{
		InteractionBox->SetVisibility(ESlateVisibility::HitTestInvisible);
	}
}

void UFactoryHUDWidget::ClearInteractionTarget()
{
	LastInteractionLine.Reset();
	if (InteractionText != nullptr)
	{
		InteractionText->SetText(FText::GetEmpty());
	}
	if (InteractionBox != nullptr)
	{
		InteractionBox->SetVisibility(ESlateVisibility::Collapsed);
	}
	for (UBorder* Part : CrosshairParts)
	{
		if (Part != nullptr)
		{
			Part->SetBrushColor(FLinearColor(0.92f, 0.98f, 1.0f, 0.95f));
		}
	}
	CrosshairColor = FLinearColor::White;
}

void UFactoryHUDWidget::SetCrosshairVisible(bool bVisible)
{
	bCrosshairVisible = bVisible;
	if (CrosshairCanvas != nullptr)
	{
		CrosshairCanvas->SetVisibility(bVisible ? ESlateVisibility::HitTestInvisible
		                                        : ESlateVisibility::Collapsed);
	}
	if (!bVisible && InteractionBox != nullptr)
	{
		InteractionBox->SetVisibility(ESlateVisibility::Collapsed);
	}
}

bool UFactoryHUDWidget::ToggleInventory()
{
	const bool bNewVisible = !IsInventoryOpen();
	return SetInventoryOpen(bNewVisible);
}

bool UFactoryHUDWidget::SetInventoryOpen(bool bOpen)
{
	if (InventoryPanel == nullptr)
	{
		return false;
	}
	if (bOpen)
	{
		CloseTechTree();
		CloseMachinePanel();
	}
	if (InventoryPanel->IsPanelVisible() == bOpen)
	{
		return bOpen;
	}
	InventoryPanel->SetPanelVisible(bOpen);
	UE_LOG(LogWorldHud, Display, TEXT("[S25] inventory %s"),
	       bOpen ? TEXT("opened") : TEXT("closed"));
	return bOpen;
}

bool UFactoryHUDWidget::IsInventoryOpen() const
{
	return InventoryPanel != nullptr && InventoryPanel->IsPanelVisible();
}

int32 UFactoryHUDWidget::GetInventorySlotCount() const
{
	return InventoryPanel != nullptr ? InventoryPanel->GetSlotWidgetCount() : 0;
}

bool UFactoryHUDWidget::IsHotbarVisible() const
{
	return HotbarRow != nullptr && HotbarRow->GetVisibility() == ESlateVisibility::SelfHitTestInvisible;
}

bool UFactoryHUDWidget::IsBuildHintVisible() const
{
	if (BuildFrame == nullptr)
	{
		return false;
	}
	const ESlateVisibility Vis = BuildFrame->GetVisibility();
	return Vis != ESlateVisibility::Collapsed && Vis != ESlateVisibility::Hidden;
}

bool UFactoryHUDWidget::IsBuildPaletteVisible() const
{
	if (BuildPaletteFrame == nullptr)
	{
		return false;
	}
	const ESlateVisibility Vis = BuildPaletteFrame->GetVisibility();
	return Vis != ESlateVisibility::Collapsed && Vis != ESlateVisibility::Hidden;
}

float UFactoryHUDWidget::GetCrosshairMinExtent() const
{
	return CrosshairThickness;
}
