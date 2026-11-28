// world - S27 H 键位帮助浮层实现（分组网格 + 1 px 科幻框）。
#include "FactoryHelpWidget.h"

#include "FactoryKeybinds.h"
#include "FactoryPlayerController.h"
#include "FactorySciFiFrame.h"
#include "FactoryUITheme.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Input/Reply.h"
#include "InputCoreTypes.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldHelp, Log, All);

namespace
{
constexpr float HelpColumnWidth = 320.0f;
constexpr float HelpRowHeight = 26.0f;
constexpr float HelpKeyChipWidth = 92.0f;
}

void UFactoryHelpWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	BuildLayout();
}

void UFactoryHelpWidget::NativeConstruct()
{
	Super::NativeConstruct();
	BuildLayout();
	SetVisibility(bOpen ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
}

void UFactoryHelpWidget::BuildLayout()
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

	// 全屏压暗底：点击任意处关闭（与 H/Esc 同一条关闭路径）。
	Backdrop = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("HelpBackdrop"));
	if (Backdrop == nullptr)
	{
		return;
	}
	Backdrop->SetBrushColor(FLinearColor(0.003f, 0.006f, 0.010f, 0.93f));
	Backdrop->SetPadding(FMargin(0.0f));
	Backdrop->SetVisibility(ESlateVisibility::Visible);
	WidgetTree->RootWidget = Backdrop;

	RootCanvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("HelpCanvas"));
	if (RootCanvas == nullptr)
	{
		return;
	}
	Backdrop->SetContent(RootCanvas);

	Frame = UFactorySciFiFrame::Create(this, TEXT("HelpFrame"), FactoryUI::ColorTitlePlate);
	if (Frame == nullptr)
	{
		UE_LOG(LogWorldHelp, Error, TEXT("[S27] help frame creation failed"));
		return;
	}
	if (UCanvasPanelSlot* FrameSlot = RootCanvas->AddChildToCanvas(Frame))
	{
		FrameSlot->SetAnchors(FAnchors(0.5f, 0.5f));
		FrameSlot->SetAlignment(FVector2D(0.5f, 0.5f));
		FrameSlot->SetAutoSize(true);
		FrameSlot->SetZOrder(2);
	}
	Frame->SetTitle(TEXT("键位   ·   C O N T R O L S"), FactoryUI::FontHeader);
	Frame->SetContentPadding(FMargin(16.0f, 12.0f));
	Frame->SetFrameSizeOverride(1720.0f, 0.0f);

	UVerticalBox* Content = Frame->GetContentBox();
	if (Content == nullptr)
	{
		return;
	}

	{
		USizeBox* LineBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("HelpLine"));
		if (LineBox != nullptr)
		{
			LineBox->SetHeightOverride(FactoryUI::FrameLineThickness);
			UBorder* Line = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("HelpLineFill"));
			if (Line != nullptr)
			{
				Line->SetBrushColor(FactoryUI::ColorPanelEdgeDim);
				Line->SetVisibility(ESlateVisibility::HitTestInvisible);
				LineBox->AddChild(Line);
			}
			if (UVerticalBoxSlot* LineSlot = Content->AddChildToVerticalBox(LineBox))
			{
				LineSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 8.0f));
			}
		}
	}

	UHorizontalBox* Columns = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(),
	                                                                    TEXT("HelpColumns"));
	if (Columns == nullptr)
	{
		return;
	}
	ColumnCount = FactoryKeys::GetGroups().Num();
	for (int32 GroupIndex = 0; GroupIndex < ColumnCount; ++GroupIndex)
	{
		AddGroupColumn(Columns, GroupIndex);
	}
	if (UVerticalBoxSlot* ColumnsSlot = Content->AddChildToVerticalBox(Columns))
	{
		ColumnsSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 8.0f));
	}


	bLayoutBuilt = true;
	SetVisibility(ESlateVisibility::Collapsed);
	UE_LOG(LogWorldHelp, Display, TEXT("[S27] help built: %s"), *GetLayoutLine());
}

void UFactoryHelpWidget::AddGroupColumn(UHorizontalBox* Row, int32 GroupIndex)
{
	if (Row == nullptr || WidgetTree == nullptr || !FactoryKeys::GetGroups().IsValidIndex(GroupIndex))
	{
		return;
	}
	const FactoryKeys::FKeyGroup& Group = FactoryKeys::GetGroups()[GroupIndex];

	USizeBox* ColumnSize = WidgetTree->ConstructWidget<USizeBox>(
	    USizeBox::StaticClass(), *FString::Printf(TEXT("HelpColSize%d"), GroupIndex));
	if (ColumnSize == nullptr)
	{
		return;
	}
	ColumnSize->SetWidthOverride(HelpColumnWidth);

	UVerticalBox* Column = WidgetTree->ConstructWidget<UVerticalBox>(
	    UVerticalBox::StaticClass(), *FString::Printf(TEXT("HelpCol%d"), GroupIndex));
	if (Column == nullptr)
	{
		return;
	}
	ColumnSize->AddChild(Column);

	UTextBlock* Header = FactoryUI::MakeText(
	    WidgetTree, *FString::Printf(TEXT("HelpGroup%d"), GroupIndex), FactoryUI::FontBody,
	    FactoryUI::ColorTitlePlate);
	if (Header != nullptr)
	{
		Header->SetText(FText::FromString(FactoryUI::StripParenthetical(FString::Printf(TEXT("%s  ·  %s"), *Group.Title, *Group.Hint))));
		if (UVerticalBoxSlot* HeaderSlot = Column->AddChildToVerticalBox(Header))
		{
			HeaderSlot->SetPadding(FMargin(2.0f, 0.0f, 0.0f, 4.0f));
		}
	}
	for (int32 RowIndex = 0; RowIndex < Group.Rows.Num(); ++RowIndex)
	{
		AddKeyRow(Column, Group.Rows[RowIndex].Key, Group.Rows[RowIndex].Action, RowIndex);
	}

	if (UHorizontalBoxSlot* ColumnSlot = Row->AddChildToHorizontalBox(ColumnSize))
	{
		ColumnSlot->SetPadding(FMargin(0.0f, 0.0f, 10.0f, 0.0f));
	}
}

void UFactoryHelpWidget::AddKeyRow(UVerticalBox* Column, const FString& Key, const FString& Action,
                                   int32 RowIndex)
{
	if (Column == nullptr || WidgetTree == nullptr)
	{
		return;
	}
	const int32 Serial = RowSerial++;
	USizeBox* RowSize = WidgetTree->ConstructWidget<USizeBox>(
	    USizeBox::StaticClass(), *FString::Printf(TEXT("HelpRowSize%d"), Serial));
	if (RowSize == nullptr)
	{
		return;
	}
	RowSize->SetHeightOverride(HelpRowHeight);

	UBorder* RowBg = WidgetTree->ConstructWidget<UBorder>(
	    UBorder::StaticClass(), *FString::Printf(TEXT("HelpRowBg%d"), Serial));
	if (RowBg == nullptr)
	{
		return;
	}
	RowBg->SetBrushColor(RowIndex % 2 == 0 ? FactoryUI::ColorRowAlt : FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
	RowBg->SetPadding(FMargin(4.0f, 2.0f));
	RowBg->SetVisibility(ESlateVisibility::HitTestInvisible);
	RowSize->AddChild(RowBg);

	UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(
	    UHorizontalBox::StaticClass(), *FString::Printf(TEXT("HelpRow%d"), Serial));
	if (Row == nullptr)
	{
		return;
	}
	RowBg->SetContent(Row);

	USizeBox* ChipSize = WidgetTree->ConstructWidget<USizeBox>(
	    USizeBox::StaticClass(), *FString::Printf(TEXT("HelpChipSize%d"), Serial));
	if (ChipSize != nullptr)
	{
		ChipSize->SetWidthOverride(HelpKeyChipWidth);
		UBorder* Chip = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), *FString::Printf(TEXT("HelpChip%d"), Serial));
		if (Chip != nullptr)
		{
			Chip->SetBrushColor(FLinearColor(0.010f, 0.014f, 0.019f, 0.95f));
			Chip->SetPadding(FMargin(1.0f));
			UBorder* ChipInner = WidgetTree->ConstructWidget<UBorder>(
			    UBorder::StaticClass(), *FString::Printf(TEXT("HelpChipInner%d"), Serial));
			if (ChipInner != nullptr)
			{
				ChipInner->SetBrushColor(FactoryUI::ColorPanelFillSolid);
				ChipInner->SetPadding(FMargin(4.0f, 0.0f));
				UTextBlock* KeyText = FactoryUI::MakeText(
				    WidgetTree, *FString::Printf(TEXT("HelpKey%d"), Serial), FactoryUI::FontSmall,
				    FactoryUI::ColorTitlePlate);
				if (KeyText != nullptr)
				{
					KeyText->SetText(FText::FromString(Key));
					KeyText->SetJustification(ETextJustify::Center);
					ChipInner->SetContent(KeyText);
				}
				Chip->SetContent(ChipInner);
			}
			ChipSize->AddChild(Chip);
		}
		if (UHorizontalBoxSlot* ChipSlot = Row->AddChildToHorizontalBox(ChipSize))
		{
			ChipSlot->SetPadding(FMargin(0.0f, 0.0f, 8.0f, 0.0f));
		}
	}

	UTextBlock* ActionText = FactoryUI::MakeText(
	    WidgetTree, *FString::Printf(TEXT("HelpAction%d"), Serial), FactoryUI::FontSmall,
	    FactoryUI::ColorText);
	if (ActionText != nullptr)
	{
		const FString CleanAction = FactoryUI::StripParenthetical(Action);
		ActionText->SetText(FText::FromString(CleanAction.IsEmpty() ? Action : CleanAction));
		ActionText->SetJustification(ETextJustify::Left);
		Row->AddChildToHorizontalBox(ActionText);
	}

	Column->AddChildToVerticalBox(RowSize);
}

void UFactoryHelpWidget::EnsureLayout()
{
	BuildLayout();
}

void UFactoryHelpWidget::SetOpen(bool bInOpen)
{
	bOpen = bInOpen;
	SetVisibility(bOpen ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	if (bOpen)
	{
		SetKeyboardFocus();
	}
	UE_LOG(LogWorldHelp, Display, TEXT("[S27] help %s (%s)"), bOpen ? TEXT("opened") : TEXT("closed"),
	       *GetLayoutLine());
}

int32 UFactoryHelpWidget::GetGroupCount() const
{
	return FactoryKeys::GetGroups().Num();
}

int32 UFactoryHelpWidget::GetKeyRowCount() const
{
	return FactoryKeys::GetTotalRowCount();
}

FString UFactoryHelpWidget::GetLayoutLine() const
{
	return FString::Printf(TEXT("groups=%d rows=%d columns=%d %s"), GetGroupCount(), GetKeyRowCount(),
	                       ColumnCount, *FactoryKeys::FormatSummary());
}

AFactoryPlayerController* UFactoryHelpWidget::GetFactoryPC() const
{
	return Cast<AFactoryPlayerController>(GetOwningPlayer());
}

FReply UFactoryHelpWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry,
                                                   const FPointerEvent& InMouseEvent)
{
	if (bOpen && InMouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		if (AFactoryPlayerController* PC = GetFactoryPC())
		{
			PC->CloseHelp();
		}
		else
		{
			SetOpen(false);
		}
		return FReply::Handled();
	}
	return FReply::Handled();
}
