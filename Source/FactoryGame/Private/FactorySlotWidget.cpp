// world - S25 戴森球式物品格控件实现。
#include "FactorySlotWidget.h"

#include "FactoryInventoryWidget.h"
#include "FactoryUITheme.h"

#include "Blueprint/DragDropOperation.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Image.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Engine/Texture2D.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldSlotS25, Log, All);

namespace
{
// 与面板一致的 DSP 深色系（局部常量，避免改共享主题）。
const FLinearColor SlotFrameIdle(0.125f, 0.165f, 0.210f, 0.95f);
const FLinearColor SlotFillIdle(0.042f, 0.055f, 0.075f, 0.96f);
const FLinearColor SlotFrameFilled(0.190f, 0.265f, 0.330f, 0.98f);
const FLinearColor SlotFillFilled(0.070f, 0.090f, 0.120f, 0.96f);
const FLinearColor SlotFrameHover(0.320f, 0.570f, 0.640f, 1.0f);
const FLinearColor SlotFillHover(0.100f, 0.160f, 0.205f, 0.98f);
const FLinearColor SlotFrameSelected(0.100f, 0.820f, 0.950f, 1.0f);
const FLinearColor SlotFillSelected(0.030f, 0.165f, 0.205f, 0.98f);
const FLinearColor SlotFrameFiltered(0.080f, 0.095f, 0.120f, 0.90f);
const FLinearColor SlotFillFiltered(0.022f, 0.028f, 0.036f, 0.94f);
} // namespace

void UFactorySlotWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	// 布局在 SetupSlot 里做：CreateWidget 时还不知道 bHotbar/序号。
}

void UFactorySlotWidget::BuildLayout()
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

	const float SlotSize = bHotbar ? 52.0f : 64.0f;
	const float IconSize = bHotbar ? 38.0f : 46.0f;

	RootSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("SlotSize"));
	if (RootSize == nullptr)
	{
		return;
	}
	RootSize->SetWidthOverride(SlotSize);
	RootSize->SetHeightOverride(SlotSize);
	WidgetTree->RootWidget = RootSize;

	FrameBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("SlotFrame"));
	if (FrameBorder == nullptr)
	{
		return;
	}
	FrameBorder->SetPadding(FMargin(1.5f));
	FrameBorder->SetBrushColor(SlotFrameIdle);
	RootSize->AddChild(FrameBorder);

	FillBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("SlotFill"));
	if (FillBorder == nullptr)
	{
		return;
	}
	FillBorder->SetPadding(FMargin(2.0f));
	FillBorder->SetBrushColor(SlotFillIdle);
	FrameBorder->SetContent(FillBorder);

	UOverlay* Overlay = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass(), TEXT("SlotOverlay"));
	if (Overlay == nullptr)
	{
		return;
	}
	FillBorder->SetContent(Overlay);

	// 图标（有正式贴图时显示）/ 占位首字（没有贴图时显示）。
	USizeBox* IconBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("SlotIconBox"));
	if (IconBox != nullptr)
	{
		IconBox->SetWidthOverride(IconSize);
		IconBox->SetHeightOverride(IconSize);
		IconImage = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass(), TEXT("SlotIcon"));
		if (IconImage != nullptr)
		{
			IconImage->SetVisibility(ESlateVisibility::HitTestInvisible);
			IconImage->SetColorAndOpacity(FLinearColor(1.0f, 1.0f, 1.0f, 1.0f));
			IconBox->AddChild(IconImage);
		}
		if (UOverlaySlot* IconSlot = Overlay->AddChildToOverlay(IconBox))
		{
			IconSlot->SetHorizontalAlignment(HAlign_Center);
			IconSlot->SetVerticalAlignment(VAlign_Center);
		}
	}

	GlyphText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("SlotGlyph"));
	if (GlyphText != nullptr)
	{
		GlyphText->SetFont(FactoryUI::MakeFont(bHotbar ? 16 : 20));
		GlyphText->SetColorAndOpacity(FSlateColor(FLinearColor(0.82f, 0.90f, 1.0f, 0.90f)));
		GlyphText->SetJustification(ETextJustify::Center);
		GlyphText->SetVisibility(ESlateVisibility::HitTestInvisible);
		if (UOverlaySlot* GlyphSlot = Overlay->AddChildToOverlay(GlyphText))
		{
			GlyphSlot->SetHorizontalAlignment(HAlign_Center);
			GlyphSlot->SetVerticalAlignment(VAlign_Center);
		}
	}

	// 数量：右下角（DSP 习惯）。
	CountText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("SlotCount"));
	if (CountText != nullptr)
	{
		CountText->SetFont(FactoryUI::MakeFont(bHotbar ? 11 : 13));
		CountText->SetColorAndOpacity(FSlateColor(FLinearColor(0.98f, 0.99f, 1.0f, 1.0f)));
		CountText->SetJustification(ETextJustify::Right);
		CountText->SetShadowOffset(FVector2D(1.0f, 1.0f));
		CountText->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.95f));
		CountText->SetVisibility(ESlateVisibility::HitTestInvisible);
		if (UOverlaySlot* CountSlot = Overlay->AddChildToOverlay(CountText))
		{
			CountSlot->SetHorizontalAlignment(HAlign_Right);
			CountSlot->SetVerticalAlignment(VAlign_Bottom);
			CountSlot->SetPadding(FMargin(0.0f, 0.0f, 3.0f, 1.0f));
		}
	}

	// 快捷栏序号：左上角 1..9 / 0（数字键 0 = 第 10 格）。
	if (bHotbar)
	{
		KeyText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("SlotKey"));
		if (KeyText != nullptr)
		{
			KeyText->SetFont(FactoryUI::MakeFont(10));
			KeyText->SetColorAndOpacity(FSlateColor(FLinearColor(0.55f, 0.72f, 0.82f, 0.95f)));
			KeyText->SetJustification(ETextJustify::Left);
			KeyText->SetText(FText::FromString(SlotIndex == 9 ? TEXT("0")
			                                                   : FString::FromInt(SlotIndex + 1)));
			KeyText->SetVisibility(ESlateVisibility::HitTestInvisible);
			if (UOverlaySlot* KeySlot = Overlay->AddChildToOverlay(KeyText))
			{
				KeySlot->SetHorizontalAlignment(HAlign_Left);
				KeySlot->SetVerticalAlignment(VAlign_Top);
				KeySlot->SetPadding(FMargin(3.0f, 1.0f, 0.0f, 0.0f));
			}
		}
	}

	bLayoutBuilt = true;
	UpdateFrame();
}

void UFactorySlotWidget::SetupSlot(int32 InSlotIndex, UFactoryInventoryWidget* InOwner, bool bInHotbar)
{
	SlotIndex = InSlotIndex;
	OwnerPanel = InOwner;
	bHotbar = bInHotbar;
	BuildLayout();
}

void UFactorySlotWidget::RefreshVisual(std::uint16_t ItemId, const FString& ItemName, int32 Count,
                                       bool bInSelected, bool bInEmpty, bool bInFiltered)
{
	bSelected = bInSelected;
	bEmpty = bInEmpty;
	bFiltered = bInFiltered;
	if (!bLayoutBuilt)
	{
		BuildLayout();
	}

	const bool bShowItem = !bEmpty && !bFiltered && Count > 0;
	UTexture2D* Icon = bShowItem && OwnerPanel != nullptr ? OwnerPanel->GetItemIcon(ItemId) : nullptr;
	if (IconImage != nullptr)
	{
		if (Icon != nullptr)
		{
			IconImage->SetBrushFromTexture(Icon, /*bMatchSize=*/false);
			IconImage->SetVisibility(ESlateVisibility::HitTestInvisible);
		}
		else
		{
			IconImage->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	if (GlyphText != nullptr)
	{
		if (bShowItem && Icon == nullptr)
		{
			const FString Glyph = ItemName.IsEmpty() ? FString(TEXT("?")) : ItemName.Left(1);
			GlyphText->SetText(FText::FromString(Glyph));
			GlyphText->SetVisibility(ESlateVisibility::HitTestInvisible);
		}
		else
		{
			GlyphText->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	if (CountText != nullptr)
	{
		if (bShowItem)
		{
			CountText->SetText(FText::AsNumber(Count));
			CountText->SetColorAndOpacity(FSlateColor(Count > 1
			                                             ? FLinearColor(0.98f, 0.99f, 1.0f, 1.0f)
			                                             : FLinearColor(0.78f, 0.86f, 0.92f, 1.0f)));
			CountText->SetVisibility(ESlateVisibility::HitTestInvisible);
		}
		else
		{
			CountText->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	if (KeyText != nullptr)
	{
		KeyText->SetText(FText::FromString(SlotIndex == 9 ? TEXT("0")
		                                                  : FString::FromInt(SlotIndex + 1)));
		KeyText->SetColorAndOpacity(FSlateColor(
		    bSelected ? FLinearColor(0.10f, 0.88f, 1.0f, 1.0f)
		              : FLinearColor(0.50f, 0.66f, 0.76f, 0.95f)));
	}
	UpdateFrame();
}

void UFactorySlotWidget::SetHovered(bool bInHovered)
{
	bHovered = bInHovered;
	UpdateFrame();
}

void UFactorySlotWidget::UpdateFrame()
{
	if (FrameBorder == nullptr || FillBorder == nullptr)
	{
		return;
	}
	FLinearColor Frame = bEmpty ? SlotFrameIdle : SlotFrameFilled;
	FLinearColor Fill = bEmpty ? SlotFillIdle : SlotFillFilled;
	if (bFiltered)
	{
		Frame = SlotFrameFiltered;
		Fill = SlotFillFiltered;
	}
	if (bHovered && !bFiltered)
	{
		Frame = SlotFrameHover;
		Fill = SlotFillHover;
	}
	if (bSelected)
	{
		Frame = SlotFrameSelected;
		Fill = SlotFillSelected;
	}
	FrameBorder->SetBrushColor(Frame);
	FillBorder->SetBrushColor(Fill);
}

FReply UFactorySlotWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry,
                                                   const FPointerEvent& InMouseEvent)
{
	if (OwnerPanel == nullptr)
	{
		return FReply::Unhandled();
	}
	OwnerPanel->HandleSlotMouseDown(SlotIndex, InMouseEvent);
	// Handled 才会让 Slate 捕获鼠标并继续识别拖拽（NativeOnDragDetected）。
	return FReply::Handled();
}

FReply UFactorySlotWidget::NativeOnMouseButtonUp(const FGeometry& InGeometry,
                                                 const FPointerEvent& InMouseEvent)
{
	if (OwnerPanel != nullptr)
	{
		OwnerPanel->HandleSlotMouseUp(SlotIndex);
		return FReply::Handled();
	}
	return FReply::Unhandled();
}

FReply UFactorySlotWidget::NativeOnMouseButtonDoubleClick(const FGeometry& InGeometry,
                                                          const FPointerEvent& InMouseEvent)
{
	if (OwnerPanel == nullptr)
	{
		return FReply::Unhandled();
	}
	// 面板内部还有 0.35s 时间窗兜底（Slate 有时先发 Down 再发 DoubleClick）。
	OwnerPanel->HandleSlotDoubleClick(SlotIndex);
	return FReply::Handled();
}

void UFactorySlotWidget::NativeOnMouseEnter(const FGeometry& InGeometry,
                                            const FPointerEvent& InMouseEvent)
{
	Super::NativeOnMouseEnter(InGeometry, InMouseEvent);
	SetHovered(true);
	if (OwnerPanel != nullptr)
	{
		OwnerPanel->HandleSlotHover(SlotIndex, true);
	}
}

void UFactorySlotWidget::NativeOnMouseLeave(const FPointerEvent& InMouseEvent)
{
	Super::NativeOnMouseLeave(InMouseEvent);
	SetHovered(false);
	if (OwnerPanel != nullptr)
	{
		OwnerPanel->HandleSlotHover(SlotIndex, false);
	}
}

void UFactorySlotWidget::NativeOnDragDetected(const FGeometry& InGeometry,
                                              const FPointerEvent& InMouseEvent,
                                              UDragDropOperation*& OutOperation)
{
	if (OwnerPanel == nullptr || !OwnerPanel->CanStartDrag())
	{
		return;
	}
	UDragDropOperation* Operation = NewObject<UDragDropOperation>(this);
	if (Operation == nullptr)
	{
		return;
	}
	Operation->Pivot = EDragPivot::MouseDown;
	OutOperation = Operation;
	OwnerPanel->OnDragStarted();
	UE_LOG(LogWorldSlotS25, Verbose, TEXT("[S25] drag started from slot %d"), SlotIndex);
}

bool UFactorySlotWidget::NativeOnDrop(const FGeometry& InGeometry,
                                      const FDragDropEvent& InDragDropEvent,
                                      UDragDropOperation* InOperation)
{
	if (OwnerPanel == nullptr)
	{
		return false;
	}
	return OwnerPanel->HandleSlotDrop(SlotIndex);
}
