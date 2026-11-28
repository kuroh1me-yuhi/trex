// world - S27 科幻框控件实现：细边框 + 角落标记 + 可选标题，一处画、处处复用。
#include "FactorySciFiFrame.h"

#include "FactoryUITheme.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldSciFiFrame, Log, All);

namespace
{
void PlaceCornerPart(UCanvasPanel* Canvas, UBorder* Part, const FAnchors& Anchors,
                     const FVector2D& Alignment, const FVector2D& Size)
{
	if (Canvas == nullptr || Part == nullptr)
	{
		return;
	}
	if (UCanvasPanelSlot* PartSlot = Canvas->AddChildToCanvas(Part))
	{
		PartSlot->SetAnchors(Anchors);
		PartSlot->SetAlignment(Alignment);
		PartSlot->SetPosition(FVector2D::ZeroVector);
		PartSlot->SetSize(Size);
		PartSlot->SetAutoSize(false);
		PartSlot->SetZOrder(3);
	}
}
} // namespace

UFactorySciFiFrame* UFactorySciFiFrame::Create(UObject* Outer, const TCHAR* Name,
                                              const FLinearColor& Accent)
{
	if (Outer == nullptr)
	{
		return nullptr;
	}
	// 与 CreateWidget 同一条构造路径（NewObject + Initialize），但 Outer 是宿主 widget：
	// 无 Player/Slate 的 SelfCheck 世界里也能建出控件，且不依赖 UWorld 上下文。
	UFactorySciFiFrame* Frame = NewObject<UFactorySciFiFrame>(
	    Outer, UFactorySciFiFrame::StaticClass(), Name != nullptr ? FName(Name) : NAME_None, RF_Transient);
	if (Frame == nullptr)
	{
		return nullptr;
	}
	if (!Frame->Initialize())
	{
		return nullptr;
	}
	// 无 PlayerContext 的世界（-run=SelfCheck）不会触发 NativeOnInitialized，
	// 这里补一次显式建树；正常游戏里 NativeOnInitialized 已建过，BuildFrame 会早退。
	if (Frame->GetContentBox() == nullptr)
	{
		Frame->BuildFrame();
	}
	Frame->SetAccentColor(Accent);
	Frame->SetVisibility(ESlateVisibility::HitTestInvisible);
	return Frame;
}

void UFactorySciFiFrame::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	BuildFrame();
}

void UFactorySciFiFrame::NativeConstruct()
{
	Super::NativeConstruct();
	BuildFrame();
	SetAccentColor(AccentColor);
}

void UFactorySciFiFrame::BuildFrame()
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

	USizeBox* FrameSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("FrameSize"));
	if (FrameSize == nullptr)
	{
		return;
	}
	WidgetTree->RootWidget = FrameSize;

	// Overlay（不是 CanvasPanel）作为尺寸来源：CanvasPanel 的 desired size 恒为 0，
	// 会让外层「自动高度 + 底对齐」的槽把卡片摆到屏幕外；Overlay 取子项最大值，
	// 高度 = 内容高度，底部锚点才能真正贴住底边。
	UOverlay* FrameOverlay = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass(), TEXT("FrameOverlay"));
	if (FrameOverlay == nullptr)
	{
		return;
	}
	FrameSize->AddChild(FrameOverlay);

	// 外层 1 px 线框（只用颜色，不叠发光描边）。
	EdgeBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("FrameEdge"));
	if (EdgeBorder == nullptr)
	{
		return;
	}
	EdgeBorder->SetBrushColor(EdgeColor);
	EdgeBorder->SetPadding(FMargin(FactoryUI::FrameLineThickness));
	EdgeBorder->SetVisibility(ESlateVisibility::HitTestInvisible);
	if (UOverlaySlot* EdgeSlot = FrameOverlay->AddChildToOverlay(EdgeBorder))
	{
		EdgeSlot->SetHorizontalAlignment(HAlign_Fill);
		EdgeSlot->SetVerticalAlignment(VAlign_Fill);
	}

	// 角落标记单独一层 Canvas（fill），不影响 Overlay 的 desired size。
	RootCanvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("FrameCornerCanvas"));
	if (RootCanvas == nullptr)
	{
		return;
	}
	RootCanvas->SetVisibility(ESlateVisibility::HitTestInvisible);
	if (UOverlaySlot* CornerSlot = FrameOverlay->AddChildToOverlay(RootCanvas))
	{
		CornerSlot->SetHorizontalAlignment(HAlign_Fill);
		CornerSlot->SetVerticalAlignment(VAlign_Fill);
	}

	FillBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("FrameFill"));
	if (FillBorder == nullptr)
	{
		return;
	}
	FillBorder->SetBrushColor(FillColor);
	FillBorder->SetPadding(ContentPadding);
	FillBorder->SetVisibility(ESlateVisibility::HitTestInvisible);
	EdgeBorder->SetContent(FillBorder);

	RootBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("FrameBox"));
	if (RootBox == nullptr)
	{
		return;
	}
	FillBorder->SetContent(RootBox);

	TitleText = FactoryUI::MakeText(WidgetTree, TEXT("FrameTitle"), 11, FactoryUI::ColorTitleInk);
	if (TitleText != nullptr)
	{
		TitleText->SetVisibility(ESlateVisibility::Collapsed);
		TitleText->SetShadowOffset(FVector2D::ZeroVector);
		TitleText->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
	}
	// S51b：所有科幻框的标题统一走「高饱和亮绿实底 + 黑色重字」字幕条。
	TitlePlate = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("FrameTitlePlate"));
	if (TitlePlate != nullptr && TitleText != nullptr)
	{
		TitlePlate->SetBrushColor(FactoryUI::ColorTitlePlate);
		TitlePlate->SetPadding(FMargin(6.0f, 1.0f, 6.0f, 2.0f));
		TitlePlate->SetHorizontalAlignment(HAlign_Left);
		TitlePlate->SetVerticalAlignment(VAlign_Center);
		TitlePlate->SetVisibility(ESlateVisibility::Collapsed);
		TitlePlate->SetContent(TitleText);
		if (UVerticalBoxSlot* TitleSlot = RootBox->AddChildToVerticalBox(TitlePlate))
		{
			TitleSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 3.0f));
		}
	}

	ContentBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("FrameContent"));
	if (ContentBox != nullptr)
	{
		RootBox->AddChildToVerticalBox(ContentBox);
	}

	// 四个角各两条 1 px 线（L 形）；颜色随强调色走。
	CornerBorders.Reset();
	CornerSlots.Reset();
	bLayoutBuilt = true;
	RebuildCorners();
	UE_LOG(LogWorldSciFiFrame, Verbose, TEXT("[S27] sci-fi frame built (%s)"), *GetName());
}

void UFactorySciFiFrame::RebuildCorners()
{
	if (RootCanvas == nullptr || WidgetTree == nullptr)
	{
		return;
	}
	for (UBorder* Existing : CornerBorders)
	{
		if (Existing != nullptr)
		{
			Existing->RemoveFromParent();
		}
	}
	CornerBorders.Reset();
	CornerSlots.Reset();
	if (!bCornerMarksVisible)
	{
		return;
	}

	const float Length = CornerLength;
	const float Thick = FactoryUI::FrameLineThickness;
	// 4 角 × 2 段 = 8 条线；锚点/对齐决定朝内画的 L 形。
	const FAnchors Anchors[4] = {FAnchors(0.0f, 0.0f), FAnchors(1.0f, 0.0f), FAnchors(0.0f, 1.0f),
	                             FAnchors(1.0f, 1.0f)};
	const FVector2D Alignments[4] = {FVector2D(0.0f, 0.0f), FVector2D(1.0f, 0.0f), FVector2D(0.0f, 1.0f),
	                                 FVector2D(1.0f, 1.0f)};
	int32 Index = 0;
	for (int32 Corner = 0; Corner < 4; ++Corner)
	{
		UBorder* Horizontal = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), *FString::Printf(TEXT("FrameCornerH%d"), Index));
		UBorder* Vertical = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), *FString::Printf(TEXT("FrameCornerV%d"), Index));
		++Index;
		if (Horizontal == nullptr || Vertical == nullptr)
		{
			continue;
		}
		UBorder* Parts[2] = {Horizontal, Vertical};
		for (UBorder* Part : Parts)
		{
			Part->SetBrushColor(AccentColor);
			Part->SetPadding(FMargin(0.0f));
			Part->SetVisibility(ESlateVisibility::HitTestInvisible);
		}
		PlaceCornerPart(RootCanvas, Horizontal, Anchors[Corner], Alignments[Corner],
		                FVector2D(Length, Thick));
		PlaceCornerPart(RootCanvas, Vertical, Anchors[Corner], Alignments[Corner],
		                FVector2D(Thick, Length));
		CornerBorders.Add(Horizontal);
		CornerBorders.Add(Vertical);
	}
}

void UFactorySciFiFrame::SetAccentColor(const FLinearColor& Accent)
{
	AccentColor = Accent;
	// S51b：标题字固定为牌面黑字，不跟强调色走（强调色只影响边框/角标）。
	for (UBorder* Part : CornerBorders)
	{
		if (Part != nullptr)
		{
			Part->SetBrushColor(AccentColor);
		}
	}
}

void UFactorySciFiFrame::SetTitle(const FString& Title, int32 FontSize)
{
	if (TitleText == nullptr)
	{
		return;
	}
	if (Title.IsEmpty())
	{
		TitleText->SetVisibility(ESlateVisibility::Collapsed);
		if (TitlePlate != nullptr)
		{
			TitlePlate->SetVisibility(ESlateVisibility::Collapsed);
		}
		return;
	}
	TitleText->SetFont(FactoryUI::MakeHeavyFont(FontSize));
	TitleText->SetColorAndOpacity(FSlateColor(FactoryUI::ColorTitleInk));
	TitleText->SetShadowOffset(FVector2D::ZeroVector);
	TitleText->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
	TitleText->SetText(FText::FromString(Title));
	TitleText->SetVisibility(ESlateVisibility::HitTestInvisible);
	if (TitlePlate != nullptr)
	{
		const float PadX = FMath::Max(5.0f, static_cast<float>(FontSize) * 0.42f);
		TitlePlate->SetPadding(FMargin(PadX, 1.0f, PadX, 2.0f));
		TitlePlate->SetVisibility(ESlateVisibility::HitTestInvisible);
	}
}

void UFactorySciFiFrame::SetContentPadding(const FMargin& InPadding)
{
	ContentPadding = InPadding;
	if (FillBorder != nullptr)
	{
		FillBorder->SetPadding(ContentPadding);
	}
}

void UFactorySciFiFrame::SetCornerMarksVisible(bool bVisible)
{
	if (bCornerMarksVisible == bVisible)
	{
		return;
	}
	bCornerMarksVisible = bVisible;
	RebuildCorners();
}

void UFactorySciFiFrame::SetEdgeColor(const FLinearColor& Color)
{
	EdgeColor = Color;
	if (EdgeBorder != nullptr)
	{
		EdgeBorder->SetBrushColor(EdgeColor);
	}
}

void UFactorySciFiFrame::SetFillColor(const FLinearColor& Color)
{
	FillColor = Color;
	if (FillBorder != nullptr)
	{
		FillBorder->SetBrushColor(FillColor);
	}
}

void UFactorySciFiFrame::SetFrameSizeOverride(float Width, float Height)
{
	USizeBox* FrameSize = Cast<USizeBox>(WidgetTree != nullptr ? WidgetTree->RootWidget : nullptr);
	if (FrameSize == nullptr)
	{
		return;
	}
	if (Width > 0.0f)
	{
		FrameSize->SetWidthOverride(Width);
	}
	else
	{
		FrameSize->ClearWidthOverride();
	}
	if (Height > 0.0f)
	{
		FrameSize->SetHeightOverride(Height);
	}
	else
	{
		// 0 会真的把高度压成 0（bOverride_HeightOverride=true），必须清掉覆盖。
		FrameSize->ClearHeightOverride();
	}
}

void UFactorySciFiFrame::AddCornerMarksToCanvas(UWidgetTree* Tree, UCanvasPanel* Canvas,
                                                const FLinearColor& Accent, float Length,
                                                const TCHAR* NamePrefix)
{
	if (Tree == nullptr || Canvas == nullptr)
	{
		return;
	}
	const float Thick = FactoryUI::FrameLineThickness;
	const FAnchors Anchors[4] = {FAnchors(0.0f, 0.0f), FAnchors(1.0f, 0.0f), FAnchors(0.0f, 1.0f),
	                             FAnchors(1.0f, 1.0f)};
	const FVector2D Alignments[4] = {FVector2D(0.0f, 0.0f), FVector2D(1.0f, 0.0f), FVector2D(0.0f, 1.0f),
	                                 FVector2D(1.0f, 1.0f)};
	for (int32 Corner = 0; Corner < 4; ++Corner)
	{
		for (int32 Segment = 0; Segment < 2; ++Segment)
		{
			UBorder* Part = Tree->ConstructWidget<UBorder>(
			    UBorder::StaticClass(),
			    *FString::Printf(TEXT("%s%d_%d"), NamePrefix != nullptr ? NamePrefix : TEXT("CornerMark"),
			                     Corner, Segment));
			if (Part == nullptr)
			{
				continue;
			}
			Part->SetBrushColor(Accent);
			Part->SetPadding(FMargin(0.0f));
			Part->SetVisibility(ESlateVisibility::HitTestInvisible);
			const FVector2D Size = Segment == 0 ? FVector2D(Length, Thick) : FVector2D(Thick, Length);
			PlaceCornerPart(Canvas, Part, Anchors[Corner], Alignments[Corner], Size);
		}
	}
}

void UFactorySciFiFrame::AddCornerMarksAtRect(UWidgetTree* Tree, UCanvasPanel* Canvas,
                                              const FVector2D& Position, const FVector2D& Size,
                                              const FLinearColor& Accent, float Length,
                                              const TCHAR* NamePrefix)
{
	if (Tree == nullptr || Canvas == nullptr)
	{
		return;
	}
	const float Thick = FactoryUI::FrameLineThickness;
	// 8 条线：4 角 × (横,竖)；坐标是设计像素的绝对矩形。
	const FVector2D Segments[8] = {
	    FVector2D(Position.X, Position.Y),
	    FVector2D(Position.X, Position.Y),
	    FVector2D(Position.X + Size.X - Length, Position.Y),
	    FVector2D(Position.X + Size.X - Thick, Position.Y),
	    FVector2D(Position.X, Position.Y + Size.Y - Thick),
	    FVector2D(Position.X, Position.Y + Size.Y - Length),
	    FVector2D(Position.X + Size.X - Length, Position.Y + Size.Y - Thick),
	    FVector2D(Position.X + Size.X - Thick, Position.Y + Size.Y - Length)};
	for (int32 Index = 0; Index < 8; ++Index)
	{
		UBorder* Part = Tree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(),
		    *FString::Printf(TEXT("%s%d"), NamePrefix != nullptr ? NamePrefix : TEXT("RectCorner"), Index));
		if (Part == nullptr)
		{
			continue;
		}
		Part->SetBrushColor(Accent);
		Part->SetPadding(FMargin(0.0f));
		Part->SetVisibility(ESlateVisibility::HitTestInvisible);
		const bool bHorizontal = Index % 2 == 0;
		if (UCanvasPanelSlot* PartSlot = Canvas->AddChildToCanvas(Part))
		{
			PartSlot->SetAnchors(FAnchors(0.0f, 0.0f));
			PartSlot->SetPosition(Segments[Index]);
			PartSlot->SetSize(bHorizontal ? FVector2D(Length, Thick) : FVector2D(Thick, Length));
			PartSlot->SetAutoSize(false);
			PartSlot->SetZOrder(3);
		}
	}
}
