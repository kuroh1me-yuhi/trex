// world - S25 戴森球式物品栏实现。
//
// 面板分三层：
//   - 顶部标题/容量 + 分类标签（全部/材料/建筑/工具/科技）+ 排序按钮；
//   - 中间 8×5 背包网格（40 格）；下面 10 格快捷栏（1..9 / 0）；
//   - 浮动层：悬停 tooltip + 拖拽时跟随光标的堆卡片。
//
// 所有物品语义都在 FInventory（引擎无关）。本文件只负责 UMG 布局、命中测试、
// 图标加载与把鼠标事件翻译成 FInventory 调用；自动化命令 world.s25test 直接
// 调用同一批 HandleSlot* / SortBackpack / SetCategoryFilter 入口。
#include "FactoryInventoryWidget.h"

#include "FactorySlotWidget.h"
#include "FactorySciFiFrame.h"
#include "FactoryUIEffects.h"
#include "FactoryUITheme.h"
#include "SimSubsystem.h"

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
#include "Components/Spacer.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/Texture2D.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformTime.h"
#include "Input/Reply.h"
#include "InputCoreTypes.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldInventoryS25, Log, All);

namespace
{
constexpr int32 GridColumns = 8;
constexpr int32 GridRows = 5;

// DSP 深色半透明面板 + 青色强调（S27：颜色/线宽统一走 FactoryUI token）。
const FLinearColor PanelBg = FactoryUI::ColorPanelFillSolid;
const FLinearColor PanelEdge = FactoryUI::ColorPanelEdge;
const FLinearColor HeaderBg(0.020f, 0.040f, 0.058f, 0.96f);
const FLinearColor TabIdleBg(0.030f, 0.050f, 0.068f, 0.92f);
const FLinearColor TabActiveBg(0.035f, 0.150f, 0.190f, 0.96f);
const FLinearColor TabIdleText(0.66f, 0.74f, 0.82f, 1.0f);
const FLinearColor TabActiveText(0.92f, 0.99f, 1.0f, 1.0f);
const FLinearColor SortBg(0.120f, 0.085f, 0.035f, 0.96f);
const FLinearColor SortTextColor(1.00f, 0.80f, 0.34f, 1.0f);

FString FilterName(World::Game::FInvFilter Filter)
{
	switch (Filter)
	{
	case World::Game::FInvFilter::Material:
		return TEXT("材料");
	case World::Game::FInvFilter::Building:
		return TEXT("建筑");
	case World::Game::FInvFilter::Tool:
		return TEXT("工具");
	case World::Game::FInvFilter::Tech:
		return TEXT("科技");
	default:
		return TEXT("全部");
	}
}

FString ItemCategoryName(World::Data::ItemCategory Category)
{
	switch (Category)
	{
	case World::Data::ItemCategory::Ore:
		return TEXT("矿物");
	case World::Data::ItemCategory::Ingot:
		return TEXT("锭");
	case World::Data::ItemCategory::Material:
		return TEXT("材料");
	case World::Data::ItemCategory::Part:
		return TEXT("零件");
	case World::Data::ItemCategory::Component:
		return TEXT("组件");
	case World::Data::ItemCategory::Fuel:
		return TEXT("燃料");
	case World::Data::ItemCategory::Fluid:
		return TEXT("流体");
	case World::Data::ItemCategory::Research:
		return TEXT("科技");
	case World::Data::ItemCategory::Building:
		return TEXT("建筑");
	default:
		return TEXT("物品");
	}
}

FString ItemCategoryDescription(World::Data::ItemCategory Category)
{
	switch (Category)
	{
	case World::Data::ItemCategory::Ore:
		return TEXT("天然矿物，可熔炼、燃烧或进料。");
	case World::Data::ItemCategory::Ingot:
		return TEXT("冶炼产物，多数配方的基础输入。");
	case World::Data::ItemCategory::Material:
		return TEXT("基础材料，用于建造与制造。");
	case World::Data::ItemCategory::Part:
		return TEXT("零件，用于组装与建造。");
	case World::Data::ItemCategory::Component:
		return TEXT("组件，用于高级制造。");
	case World::Data::ItemCategory::Fuel:
		return TEXT("燃料，可供给发电机燃烧。");
	case World::Data::ItemCategory::Fluid:
		return TEXT("流体，可入储罐/管道储运。");
	case World::Data::ItemCategory::Research:
		return TEXT("研究包，研究所科技消耗品。");
	case World::Data::ItemCategory::Building:
		return TEXT("可建造设施：双击装备，左键放置。");
	default:
		return TEXT("物品。");
	}
}

} // namespace

void UFactoryInventoryWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	BuildLayout();
}

void UFactoryInventoryWidget::NativeConstruct()
{
	Super::NativeConstruct();
	BuildLayout();
	RefreshAll();
}

void UFactoryInventoryWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	// S51 打开特效：boot-in / 标题故障 / 像素揭开计时（辅助内部自己判 Off 档）。
	TickOpenFx(InDeltaTime);
	if (bPanelVisible)
	{
		// 浮动层需要每帧跟随鼠标；网格数据由 HUD 的 RefreshAll 驱动。
		RefreshDragCard();
	}
}

UTextBlock* UFactoryInventoryWidget::MakeLabel(const TCHAR* Name, int32 FontSize,
                                               const FLinearColor& Color)
{
	return FactoryUI::MakeText(WidgetTree, Name, FontSize, Color);
}

void UFactoryInventoryWidget::BuildLayout()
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

	RootOverlay = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass(), TEXT("InventoryRoot"));
	if (RootOverlay == nullptr)
	{
		return;
	}
	WidgetTree->RootWidget = RootOverlay;

	PanelBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("InventoryPanel"));
	if (PanelBorder == nullptr)
	{
		return;
	}
	PanelBorder->SetBrushColor(PanelBg);
	PanelBorder->SetPadding(FMargin(16.0f, 12.0f));
	if (UOverlaySlot* PanelSlot = RootOverlay->AddChildToOverlay(PanelBorder))
	{
		PanelSlot->SetHorizontalAlignment(HAlign_Center);
		PanelSlot->SetVerticalAlignment(VAlign_Center);
	}

	// 细边框：外层 1 px 描边（S27 统一线宽），内层铺底色。
	UCanvasPanel* FrameCanvas = WidgetTree->ConstructWidget<UCanvasPanel>(
	    UCanvasPanel::StaticClass(), TEXT("InventoryFrameCanvas"));
	if (FrameCanvas == nullptr)
	{
		return;
	}
	PanelBorder->SetContent(FrameCanvas);
	UBorder* Edge = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("InventoryEdge"));
	if (Edge == nullptr)
	{
		return;
	}
	Edge->SetBrushColor(PanelEdge);
	Edge->SetPadding(FMargin(FactoryUI::FrameLineThickness));
	Edge->SetVisibility(ESlateVisibility::HitTestInvisible);
	if (UCanvasPanelSlot* EdgeSlot = FrameCanvas->AddChildToCanvas(Edge))
	{
		EdgeSlot->SetAnchors(FAnchors(0.0f, 0.0f, 1.0f, 1.0f));
		EdgeSlot->SetOffsets(FMargin(0.0f));
		EdgeSlot->SetAutoSize(false);
	}
	UBorder* Inner = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("InventoryInner"));
	if (Inner == nullptr)
	{
		return;
	}
	Inner->SetBrushColor(PanelBg);
	Inner->SetPadding(FMargin(14.0f, 10.0f));
	// S30：FrameCanvas 是绘制角标/1 px 描边的画布，本身不参与尺寸推导（Canvas 的
	// 锚定子项没有 DesiredSize）。内容 Inner 必须作为 AutoSize 画布子项，才能把
	// 背包的期望尺寸传给 PanelBorder；否则 S27 的 FrameCanvas 会让面板在 1080p
	// 下按视口比例放大并偏移（背包被裁到屏幕外）。
	// S27：角落标记与 HUD/设置同一套观感（4 个 L 形 1 px 线，不动布局）。
	UFactorySciFiFrame::AddCornerMarksToCanvas(WidgetTree, FrameCanvas, FactoryUI::ColorAccent, 10.0f,
	                                           TEXT("InventoryCorner"));

	RootBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("InventoryBox"));
	if (RootBox == nullptr)
	{
		return;
	}
	Inner->SetContent(RootBox);
	if (UCanvasPanelSlot* InnerSlot = FrameCanvas->AddChildToCanvas(Inner))
	{
		InnerSlot->SetAnchors(FAnchors(0.0f, 0.0f));
		InnerSlot->SetPosition(FVector2D(0.0f, 0.0f));
		InnerSlot->SetAutoSize(true);
		InnerSlot->SetZOrder(1);
	}

	// ---- 标题 + 容量（两行，避免长中文串挤在标题右侧） ----
	// S51b：标题牌 —— 高饱和亮绿底 + 近黑重字，和主菜单/设置页同一套标题语言。
	TitleText = MakeLabel(TEXT("InventoryTitle"), 19, FactoryUI::ColorTitleInk);
	if (TitleText != nullptr)
	{
		TitleText->SetText(FText::FromString(TEXT("物品栏  ·  INVENTORY")));
		TitleText->SetFont(FactoryUI::MakeHeavyFont(19));
		TitleText->SetShadowOffset(FVector2D::ZeroVector);
		TitleText->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		UBorder* TitlePlate = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),
		                                                         TEXT("InventoryTitlePlate"));
		if (TitlePlate != nullptr)
		{
			TitlePlate->SetBrushColor(FactoryUI::ColorTitlePlate);
			TitlePlate->SetPadding(FMargin(9.0f, 1.0f, 9.0f, 2.0f));
			TitlePlate->SetHorizontalAlignment(HAlign_Left);
			TitlePlate->SetVerticalAlignment(VAlign_Center);
			TitlePlate->SetVisibility(ESlateVisibility::HitTestInvisible);
			TitlePlate->SetContent(TitleText);
			if (UVerticalBoxSlot* TitleSlot = RootBox->AddChildToVerticalBox(TitlePlate))
			{
				TitleSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 0.0f));
			}
		}
	}
	CapacityText = MakeLabel(TEXT("InventoryCapacity"), 11, FactoryUI::ColorDim);
	if (CapacityText != nullptr)
	{
		CapacityText->SetText(FText::FromString(TEXT("快捷栏 10 · 背包 40")));
		if (UVerticalBoxSlot* CapSlot = RootBox->AddChildToVerticalBox(CapacityText))
		{
			CapSlot->SetPadding(FMargin(1.0f, 0.0f, 0.0f, 6.0f));
		}
	}

	// ---- 分类标签 + 排序 ----
	BuildTabs(RootBox);

	FilterText = MakeLabel(TEXT("InventoryFilter"), 11, FactoryUI::ColorDim);
	if (FilterText != nullptr)
	{
		if (UVerticalBoxSlot* WidgetSlot = RootBox->AddChildToVerticalBox(FilterText))
		{
			WidgetSlot->SetPadding(FMargin(1.0f, 4.0f, 0.0f, 4.0f));
		}
	}

	// ---- 8×5 背包 ----
	BuildGrid(RootBox);

	// ---- 分隔线 ----
	{
		USizeBox* LineBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("InventoryLine"));
		if (LineBox != nullptr)
		{
			LineBox->SetHeightOverride(1.0f);
			UBorder* Line = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("InventoryLineFill"));
			if (Line != nullptr)
			{
				Line->SetBrushColor(FLinearColor(0.08f, 0.22f, 0.28f, 0.85f));
				Line->SetVisibility(ESlateVisibility::HitTestInvisible);
				LineBox->AddChild(Line);
			}
			if (UVerticalBoxSlot* WidgetSlot = RootBox->AddChildToVerticalBox(LineBox))
			{
				WidgetSlot->SetPadding(FMargin(0.0f, 8.0f, 0.0f, 6.0f));
			}
		}
	}

	// ---- 快捷栏 ----
	{
		UTextBlock* HotbarLabel = MakeLabel(TEXT("InventoryHotbarLabel"), 11, FactoryUI::ColorDim);
		if (HotbarLabel != nullptr)
		{
			HotbarLabel->SetText(FText::FromString(TEXT("快捷栏 1–0（数字键选择 / 双击装备）")));
			if (UVerticalBoxSlot* WidgetSlot = RootBox->AddChildToVerticalBox(HotbarLabel))
			{
				WidgetSlot->SetPadding(FMargin(1.0f, 0.0f, 0.0f, 3.0f));
			}
		}
	}
	BuildHotbar(RootBox);

	// ---- 底部状态 ----
	CursorText = MakeLabel(TEXT("InventoryCursor"), 12, FactoryUI::ColorAmber);
	if (CursorText != nullptr)
	{
		if (UVerticalBoxSlot* WidgetSlot = RootBox->AddChildToVerticalBox(CursorText))
		{
			WidgetSlot->SetPadding(FMargin(1.0f, 8.0f, 0.0f, 0.0f));
		}
	}
	ActionText = MakeLabel(TEXT("InventoryAction"), 11, FLinearColor(0.62f, 0.78f, 0.88f, 1.0f));
	if (ActionText != nullptr)
	{
		if (UVerticalBoxSlot* WidgetSlot = RootBox->AddChildToVerticalBox(ActionText))
		{
			WidgetSlot->SetPadding(FMargin(1.0f, 2.0f, 0.0f, 0.0f));
		}
	}
	HintText = MakeLabel(TEXT("InventoryHint"), 10, FactoryUI::ColorFaint);
	if (HintText != nullptr)
	{
		HintText->SetText(FText::FromString(
		    TEXT("暂停菜单可看键位帮助 · 拖拽 / 右键拆半 / 快速移动 / 点击空白排序")));
		if (UVerticalBoxSlot* WidgetSlot = RootBox->AddChildToVerticalBox(HintText))
		{
			WidgetSlot->SetPadding(FMargin(1.0f, 2.0f, 0.0f, 0.0f));
		}
	}

	// ---- 浮动层（tooltip + 拖拽卡片）----
	BuildFloatingLayer(RootOverlay);

	// S51：绑定打开特效用的根控件与标题（只动渲染属性，不改布局）。
	BindOpenFx();

	LastActionText = TEXT("就绪");
	bLayoutBuilt = true;
	SetPanelVisible(false);
	UE_LOG(LogWorldInventoryS25, Display, TEXT("[S25] inventory panel built (%d slots)"),
	       SlotWidgets.Num());
}

void UFactoryInventoryWidget::BuildTabs(UVerticalBox* Parent)
{
	if (WidgetTree == nullptr || Parent == nullptr)
	{
		return;
	}
	TabsRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("InventoryTabs"));
	if (TabsRow == nullptr)
	{
		return;
	}

	static const TCHAR* TabNames[] = {TEXT("全部"), TEXT("材料"), TEXT("建筑"), TEXT("工具"), TEXT("科技")};
	for (int32 Index = 0; Index < 5; ++Index)
	{
		UBorder* Tab = WidgetTree->ConstructWidget<UBorder>(
		    UBorder::StaticClass(), *FString::Printf(TEXT("InventoryTab%d"), Index));
		if (Tab == nullptr)
		{
			continue;
		}
		Tab->SetBrushColor(TabIdleBg);
		Tab->SetPadding(FMargin(12.0f, 4.0f));
		UTextBlock* Text = MakeLabel(*FString::Printf(TEXT("InventoryTabText%d"), Index), 12,
		                             TabIdleText);
		if (Text != nullptr)
		{
			Text->SetText(FText::FromString(TabNames[Index]));
			Tab->SetContent(Text);
		}
		if (UHorizontalBoxSlot* WidgetSlot = TabsRow->AddChildToHorizontalBox(Tab))
		{
			WidgetSlot->SetPadding(FMargin(0.0f, 0.0f, 5.0f, 0.0f));
		}
		TabBorders.Add(Tab);
		TabTexts.Add(Text);
	}

	USpacer* Spacer = WidgetTree->ConstructWidget<USpacer>(USpacer::StaticClass(), TEXT("TabSpacer"));
	if (Spacer != nullptr)
	{
		if (UHorizontalBoxSlot* WidgetSlot = TabsRow->AddChildToHorizontalBox(Spacer))
		{
			WidgetSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		}
	}

	SortButton = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("InventorySort"));
	if (SortButton != nullptr)
	{
		SortButton->SetBrushColor(SortBg);
		SortButton->SetPadding(FMargin(12.0f, 4.0f));
		SortText = MakeLabel(TEXT("InventorySortText"), 12, SortTextColor);
		if (SortText != nullptr)
		{
			SortText->SetText(FText::FromString(TEXT("排序 ⇅")));
			SortButton->SetContent(SortText);
		}
		if (UHorizontalBoxSlot* WidgetSlot = TabsRow->AddChildToHorizontalBox(SortButton))
		{
			WidgetSlot->SetVerticalAlignment(VAlign_Center);
		}
	}

	if (UVerticalBoxSlot* RowSlot = Parent->AddChildToVerticalBox(TabsRow))
	{
		RowSlot->SetPadding(FMargin(0.0f, 2.0f, 0.0f, 0.0f));
	}
}

void UFactoryInventoryWidget::BuildGrid(UVerticalBox* Parent)
{
	if (WidgetTree == nullptr || Parent == nullptr)
	{
		return;
	}
	GridBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("InventoryGrid"));
	if (GridBox == nullptr)
	{
		return;
	}
	if (UVerticalBoxSlot* GridSlot = Parent->AddChildToVerticalBox(GridBox))
	{
		GridSlot->SetPadding(FMargin(0.0f));
	}

	for (int32 Row = 0; Row < GridRows; ++Row)
	{
		UHorizontalBox* RowBox = WidgetTree->ConstructWidget<UHorizontalBox>(
		    UHorizontalBox::StaticClass(), *FString::Printf(TEXT("InventoryRow%d"), Row));
		if (RowBox == nullptr)
		{
			continue;
		}
		for (int32 Column = 0; Column < GridColumns; ++Column)
		{
			const int32 SlotIndex =
			    World::Game::InventoryHotbarSlots + Row * GridColumns + Column;
			UFactorySlotWidget* SlotWidget = MakeGridSlot(RowBox, SlotIndex);
			if (SlotWidget == nullptr)
			{
				continue;
			}
			if (UHorizontalBoxSlot* BoxSlot = RowBox->AddChildToHorizontalBox(SlotWidget))
			{
				BoxSlot->SetPadding(FMargin(2.0f));
			}
		}
		if (UVerticalBoxSlot* RowSlot = GridBox->AddChildToVerticalBox(RowBox))
		{
			RowSlot->SetPadding(FMargin(0.0f));
		}
	}
}

void UFactoryInventoryWidget::BuildHotbar(UVerticalBox* Parent)
{
	if (WidgetTree == nullptr || Parent == nullptr)
	{
		return;
	}
	HotbarRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(),
	                                                         TEXT("InventoryHotbar"));
	if (HotbarRow == nullptr)
	{
		return;
	}
	for (int32 Index = 0; Index < World::Game::InventoryHotbarSlots; ++Index)
	{
		UFactorySlotWidget* SlotWidget = MakeHotbarSlot(HotbarRow, Index);
		if (SlotWidget == nullptr)
		{
			continue;
		}
		if (UHorizontalBoxSlot* BoxSlot = HotbarRow->AddChildToHorizontalBox(SlotWidget))
		{
			BoxSlot->SetPadding(FMargin(2.0f));
		}
	}
	if (UVerticalBoxSlot* RowSlot = Parent->AddChildToVerticalBox(HotbarRow))
	{
		RowSlot->SetPadding(FMargin(0.0f));
	}
}

void UFactoryInventoryWidget::BuildFloatingLayer(UOverlay* Parent)
{
	if (WidgetTree == nullptr || Parent == nullptr)
	{
		return;
	}
	FloatingCanvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(),
	                                                           TEXT("InventoryFloat"));
	if (FloatingCanvas == nullptr)
	{
		return;
	}
	FloatingCanvas->SetVisibility(ESlateVisibility::HitTestInvisible);
	if (UOverlaySlot* CanvasSlot = Parent->AddChildToOverlay(FloatingCanvas))
	{
		CanvasSlot->SetHorizontalAlignment(HAlign_Fill);
		CanvasSlot->SetVerticalAlignment(VAlign_Fill);
	}

	TooltipBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("InventoryTooltip"));
	if (TooltipBorder != nullptr)
	{
		TooltipBorder->SetBrushColor(FLinearColor(0.006f, 0.009f, 0.013f, 0.985f));
		TooltipBorder->SetPadding(FMargin(9.0f, 6.0f));
		TooltipBorder->SetVisibility(ESlateVisibility::Collapsed);
		UVerticalBox* Box = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(),
		                                                             TEXT("InventoryTooltipBox"));
		if (Box != nullptr)
		{
			TooltipTitle = MakeLabel(TEXT("InventoryTooltipTitle"), 14, FactoryUI::ColorAccent);
			if (TooltipTitle != nullptr)
			{
				Box->AddChildToVerticalBox(TooltipTitle);
			}
			TooltipBody = MakeLabel(TEXT("InventoryTooltipBody"), 11, FactoryUI::ColorText);
			if (TooltipBody != nullptr)
			{
				Box->AddChildToVerticalBox(TooltipBody);
			}
			TooltipBorder->SetContent(Box);
		}
		if (UCanvasPanelSlot* WidgetSlot = FloatingCanvas->AddChildToCanvas(TooltipBorder))
		{
			WidgetSlot->SetAutoSize(true);
			WidgetSlot->SetZOrder(50);
		}
	}

	DragCard = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("InventoryDragCard"));
	if (DragCard != nullptr)
	{
		DragCard->SetBrushColor(FLinearColor(0.020f, 0.060f, 0.082f, 0.97f));
		DragCard->SetPadding(FMargin(6.0f, 4.0f));
		DragCard->SetVisibility(ESlateVisibility::Collapsed);
		UHorizontalBox* Box = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(),
		                                                                 TEXT("InventoryDragBox"));
		if (Box != nullptr)
		{
			USizeBox* IconBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(),
			                                                         TEXT("InventoryDragIconBox"));
			if (IconBox != nullptr)
			{
				IconBox->SetWidthOverride(28.0f);
				IconBox->SetHeightOverride(28.0f);
				DragIcon = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass(), TEXT("InventoryDragIcon"));
				if (DragIcon != nullptr)
				{
					DragIcon->SetVisibility(ESlateVisibility::HitTestInvisible);
					IconBox->AddChild(DragIcon);
				}
				Box->AddChildToHorizontalBox(IconBox);
			}
			DragText = MakeLabel(TEXT("InventoryDragText"), 13, FactoryUI::ColorText);
			if (DragText != nullptr)
			{
				if (UHorizontalBoxSlot* TextSlot = Box->AddChildToHorizontalBox(DragText))
				{
					TextSlot->SetVerticalAlignment(VAlign_Center);
					TextSlot->SetPadding(FMargin(6.0f, 0.0f, 0.0f, 0.0f));
				}
			}
			DragCard->SetContent(Box);
		}
		if (UCanvasPanelSlot* WidgetSlot = FloatingCanvas->AddChildToCanvas(DragCard))
		{
			WidgetSlot->SetAutoSize(true);
			WidgetSlot->SetZOrder(60);
		}
	}
}

UFactorySlotWidget* UFactoryInventoryWidget::MakeSlot(int32 SlotIndex, bool bHotbar)
{
	if (WidgetTree == nullptr)
	{
		return nullptr;
	}
	UFactorySlotWidget* NewSlot = CreateWidget<UFactorySlotWidget>(this, UFactorySlotWidget::StaticClass());
	if (NewSlot == nullptr)
	{
		return nullptr;
	}
	NewSlot->SetupSlot(SlotIndex, this, bHotbar);
	SlotWidgets.SetNum(World::Game::InventoryTotalSlots);
	SlotWidgets[SlotIndex] = NewSlot;
	return NewSlot;
}

UFactorySlotWidget* UFactoryInventoryWidget::MakeGridSlot(UHorizontalBox* Parent, int32 SlotIndex)
{
	(void)Parent;
	return MakeSlot(SlotIndex, /*bHotbar=*/false);
}

UFactorySlotWidget* UFactoryInventoryWidget::MakeHotbarSlot(UHorizontalBox* Parent, int32 SlotIndex)
{
	(void)Parent;
	return MakeSlot(SlotIndex, /*bHotbar=*/true);
}

void UFactoryInventoryWidget::UpdateTabVisuals()
{
	for (int32 Index = 0; Index < TabBorders.Num(); ++Index)
	{
		const bool bActive = static_cast<int32>(CategoryFilter) == Index;
		if (TabBorders[Index] != nullptr)
		{
			TabBorders[Index]->SetBrushColor(bActive ? TabActiveBg : TabIdleBg);
		}
		if (TabTexts.IsValidIndex(Index) && TabTexts[Index] != nullptr)
		{
			TabTexts[Index]->SetColorAndOpacity(
			    FSlateColor(bActive ? TabActiveText : TabIdleText));
		}
	}
}

World::Game::FInventory* UFactoryInventoryWidget::GetInventory() const
{
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : nullptr;
	USimSubsystem* Sim = USimSubsystem::Get(Context != nullptr ? Context : this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return nullptr;
	}
	return &Sim->GetInventory();
}

UTexture2D* UFactoryInventoryWidget::GetItemIcon(std::uint16_t ItemId) const
{
	// S35：加载/缓存搬到 FactoryUI::GetItemIcon，物品栏与管内纸箱共用同一份缓存。
	return FactoryUI::GetItemIcon(ItemId);
}

void UFactoryInventoryWidget::RefreshAll()
{
	if (!bLayoutBuilt)
	{
		BuildLayout();
	}
	World::Game::FInventory* Inventory = GetInventory();

	for (int32 SlotIndex = 0; SlotIndex < SlotWidgets.Num(); ++SlotIndex)
	{
		UFactorySlotWidget* Widget = SlotWidgets[SlotIndex];
		if (Widget == nullptr)
		{
			continue;
		}
		std::uint16_t ItemId = World::Data::InvalidId;
		int32 Count = 0;
		FString Name;
		bool bEmpty = true;
		if (Inventory != nullptr && Inventory->IsValidSlot(SlotIndex))
		{
			const World::Game::FInvSlot& SlotData = Inventory->GetSlot(SlotIndex);
			if (!SlotData.IsEmpty())
			{
				ItemId = SlotData.ItemId;
				Count = static_cast<int32>(SlotData.Count);
				Name = FactoryUI::ItemName(ItemId);
				bEmpty = false;
			}
		}
		const bool bFiltered =
		    !bEmpty && !World::Game::FInventory::MatchesFilter(ItemId, CategoryFilter);
		const bool bSelected = SlotIndex < World::Game::InventoryHotbarSlots &&
		                       SlotIndex == SelectedHotbar;
		Widget->RefreshVisual(ItemId, Name, Count, bSelected, bEmpty, bFiltered);
	}

	RefreshCursorText();
	RefreshFilterLine();
	UpdateTabVisuals();
	RefreshTooltip();
	RefreshDragCard();

	if (CapacityText != nullptr)
	{
		FString Capacity = TEXT("快捷栏 10 · 背包 40");
		if (Inventory != nullptr && Inventory->UnpersistedStackCount() > 0)
		{
			Capacity += FString::Printf(TEXT(" · 存档上限 18 叠（超出 %d 叠不保存）"),
			                            Inventory->UnpersistedStackCount());
			CapacityText->SetColorAndOpacity(FSlateColor(FactoryUI::ColorAmber));
		}
		else
		{
			CapacityText->SetColorAndOpacity(FSlateColor(FactoryUI::ColorDim));
		}
		CapacityText->SetText(FText::FromString(Capacity));
	}
}

void UFactoryInventoryWidget::RefreshCursorText()
{
	World::Game::FInventory* Inventory = GetInventory();
	FString Text = TEXT("光标：空");
	if (Inventory != nullptr && Inventory->HasCursor())
	{
		const World::Game::FInvSlot& CursorStack = Inventory->GetCursorStack();
		Text = FString::Printf(TEXT("光标：%s ×%d（左键放下 · 右键放一半）"),
		                       *FactoryUI::ItemName(CursorStack.ItemId),
		                       static_cast<int32>(CursorStack.Count));
	}
	LastCursorText = Text;
	if (CursorText != nullptr)
	{
		CursorText->SetText(FText::FromString(Text));
		CursorText->SetColorAndOpacity(FSlateColor(
		    Inventory != nullptr && Inventory->HasCursor() ? FactoryUI::ColorAmber
		                                                   : FactoryUI::ColorDim));
	}
}

void UFactoryInventoryWidget::RefreshFilterLine()
{
	World::Game::FInventory* Inventory = GetInventory();
	const int32 Visible = GetVisibleStackCount();
	const int32 Total = Inventory != nullptr
	                        ? Inventory->CountMatching(World::Game::FInvFilter::All, true)
	                        : 0;
	LastFilterText = FString::Printf(TEXT("标签：%s · 背包命中 %d / %d 堆"),
	                                 *FilterName(CategoryFilter), Visible, Total);
	if (FilterText != nullptr)
	{
		FilterText->SetText(FText::FromString(LastFilterText));
	}
}

void UFactoryInventoryWidget::RefreshTooltip()
{
	if (TooltipBorder == nullptr || HoveredSlot == INDEX_NONE)
	{
		if (TooltipBorder != nullptr)
		{
			TooltipBorder->SetVisibility(ESlateVisibility::Collapsed);
		}
		LastTooltipText.Reset();
		return;
	}
	World::Game::FInventory* Inventory = GetInventory();
	if (Inventory == nullptr || !Inventory->IsValidSlot(HoveredSlot))
	{
		TooltipBorder->SetVisibility(ESlateVisibility::Collapsed);
		return;
	}
	const World::Game::FInvSlot& SlotData = Inventory->GetSlot(HoveredSlot);
	if (SlotData.IsEmpty() || !World::Game::FInventory::MatchesFilter(SlotData.ItemId, CategoryFilter))
	{
		TooltipBorder->SetVisibility(ESlateVisibility::Collapsed);
		LastTooltipText.Reset();
		return;
	}
	const World::Data::ItemDef* Def = World::Sim::LookupItem(SlotData.ItemId);
	if (Def == nullptr)
	{
		TooltipBorder->SetVisibility(ESlateVisibility::Collapsed);
		return;
	}
	const FString Name = FactoryUI::ItemName(SlotData.ItemId);
	const FString Category = ItemCategoryName(Def->Category);
	const FString Description = ItemCategoryDescription(Def->Category);
	const int32 Stack = static_cast<int32>(World::Game::FInventory::StackSizeOf(SlotData.ItemId));
	FString Body = FString::Printf(TEXT("%s · 堆叠上限 %d\n%s"), *Category, Stack, *Description);
	Body += FString::Printf(TEXT("\n当前数量 %d / %d"), static_cast<int32>(SlotData.Count), Stack);
	if (Def->FuelValue > 0)
	{
		Body += FString::Printf(TEXT(" · 燃料值 %d"), Def->FuelValue);
	}
	if (TooltipTitle != nullptr)
	{
		TooltipTitle->SetText(FText::FromString(Name));
	}
	if (TooltipBody != nullptr)
	{
		TooltipBody->SetText(FText::FromString(Body));
	}
	LastTooltipText = FString::Printf(TEXT("%s | %s"), *Name, *Body.Replace(TEXT("\n"), TEXT(" / ")));
	TooltipBorder->SetVisibility(ESlateVisibility::HitTestInvisible);

	// 放到悬停格右上方；右侧不够时翻到左侧。
	UFactorySlotWidget* SlotWidget = GetSlotWidget(HoveredSlot);
	UCanvasPanelSlot* CanvasSlot = TooltipBorder != nullptr
	                                   ? Cast<UCanvasPanelSlot>(TooltipBorder->Slot)
	                                   : nullptr;
	if (SlotWidget != nullptr && CanvasSlot != nullptr)
	{
		const FGeometry PanelGeometry = GetCachedGeometry();
		const FGeometry SlotGeometry = SlotWidget->GetCachedGeometry();
		if (PanelGeometry.GetLocalSize().X > 1.0f && SlotGeometry.GetLocalSize().X > 1.0f)
		{
			const FVector2D Local = PanelGeometry.AbsoluteToLocal(SlotGeometry.GetAbsolutePosition());
			const FVector2D PanelSize = PanelGeometry.GetLocalSize();
			float X = Local.X + 72.0f;
			float Y = Local.Y - 10.0f;
			if (X + 260.0f > PanelSize.X)
			{
				X = FMath::Max(4.0f, Local.X - 256.0f);
			}
			Y = FMath::Clamp(Y, 4.0f, FMath::Max(4.0f, PanelSize.Y - 120.0f));
			CanvasSlot->SetPosition(FVector2D(X, Y));
		}
	}
}

void UFactoryInventoryWidget::RefreshDragCard()
{
	if (DragCard == nullptr)
	{
		return;
	}
	World::Game::FInventory* Inventory = GetInventory();
	if (Inventory == nullptr || !Inventory->HasCursor())
	{
		DragCard->SetVisibility(ESlateVisibility::Collapsed);
		return;
	}
	const World::Game::FInvSlot& CursorStack = Inventory->GetCursorStack();
	const FString Name = FactoryUI::ItemName(CursorStack.ItemId);
	if (DragText != nullptr)
	{
		DragText->SetText(FText::FromString(
		    FString::Printf(TEXT("%s ×%d"), *Name, static_cast<int32>(CursorStack.Count))));
	}
	if (DragIcon != nullptr)
	{
		if (UTexture2D* Icon = GetItemIcon(CursorStack.ItemId))
		{
			DragIcon->SetBrushFromTexture(Icon, /*bMatchSize=*/false);
			DragIcon->SetVisibility(ESlateVisibility::HitTestInvisible);
		}
		else
		{
			DragIcon->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	DragCard->SetVisibility(ESlateVisibility::HitTestInvisible);

	UCanvasPanelSlot* CanvasSlot = Cast<UCanvasPanelSlot>(DragCard->Slot);
	if (CanvasSlot == nullptr)
	{
		return;
	}
	FVector2D Position(40.0f, 40.0f);
	if (FSlateApplication::IsInitialized())
	{
		const FVector2D CursorScreen = FSlateApplication::Get().GetCursorPos();
		const FVector2D Local = GetCachedGeometry().AbsoluteToLocal(CursorScreen);
		const FVector2D PanelSize = GetCachedGeometry().GetLocalSize();
		if (Local.X >= 0.0f && Local.Y >= 0.0f && Local.X <= PanelSize.X && Local.Y <= PanelSize.Y)
		{
			Position = Local + FVector2D(14.0f, 10.0f);
		}
		else if (HoveredSlot != INDEX_NONE && GetSlotWidget(HoveredSlot) != nullptr)
		{
			// 离屏截图没有真实鼠标坐标：把拖拽卡片放在面板内左下角（面板外会被裁掉）。
			const FVector2D PanelLocalSize = GetCachedGeometry().GetLocalSize();
			Position = FVector2D(26.0f, FMath::Max(26.0f, PanelLocalSize.Y - 230.0f));
		}
	}
	CanvasSlot->SetPosition(Position);
}

void UFactoryInventoryWidget::SetAction(const FString& Text)
{
	LastActionText = Text;
	if (ActionText != nullptr)
	{
		ActionText->SetText(FText::FromString(Text));
	}
}

void UFactoryInventoryWidget::SetSelectedHotbar(int32 SlotIndex)
{
	SelectedHotbar = FMath::Clamp(SlotIndex, 0, World::Game::InventoryHotbarSlots - 1);
	if (bPanelVisible)
	{
		RefreshAll();
	}
}

UFactorySlotWidget* UFactoryInventoryWidget::GetSlotWidget(int32 SlotIndex) const
{
	return SlotWidgets.IsValidIndex(SlotIndex) ? SlotWidgets[SlotIndex] : nullptr;
}

void UFactoryInventoryWidget::SetPanelVisible(bool bVisible)
{
	World::Game::FInventory* Inventory = GetInventory();
	if (!bVisible && Inventory != nullptr && Inventory->HasCursor())
	{
		const int32 Returned = Inventory->ReturnCursorToInventory();
		SetAction(FString::Printf(TEXT("关闭面板：光标上的物品已放回背包（%d 件）"), Returned));
	}
	if (!bVisible)
	{
		DragSourceSlot = INDEX_NONE;
	}
	bPanelVisible = bVisible;
	SetVisibility(bVisible ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	if (bVisible)
	{
		RefreshAll();
		// S51：先刷新内容，再播打开特效（否则故障会抓到空标题）。
		PlayOpenFx();
	}
	else
	{
		StopOpenFx();
	}
}

void UFactoryInventoryWidget::HandleSlotMouseDown(int32 SlotIndex, const FPointerEvent& MouseEvent)
{
	const bool bRight = MouseEvent.GetEffectingButton() == EKeys::RightMouseButton;
	const bool bShift = MouseEvent.IsShiftDown();
	const bool bCtrl = MouseEvent.IsControlDown();

	// 双击识别：同一格 0.35s 内第二次左键按下（第一次已把整叠拿到光标上）。
	if (!bRight && !bShift && !bCtrl)
	{
		const double Now = FPlatformTime::Seconds();
		if (SlotIndex == LastLeftClickSlot && Now - LastLeftClickSeconds <= 0.35)
		{
			LastLeftClickSlot = INDEX_NONE;
			LastLeftClickSeconds = -100.0;
			HandleSlotDoubleClick(SlotIndex);
			return;
		}
		LastLeftClickSlot = SlotIndex;
		LastLeftClickSeconds = Now;
	}
	HandleSlotClick(SlotIndex, bRight, bShift, bCtrl);
}

void UFactoryInventoryWidget::HandleSlotClick(int32 SlotIndex, bool bRightClick, bool bShift,
                                              bool bCtrl)
{
	(void)bCtrl; // Ctrl+点击空白排序（见 NativeOnMouseButtonDown）；格内暂不扩展多选。
	World::Game::FInventory* Inventory = GetInventory();
	if (Inventory == nullptr || !Inventory->IsValidSlot(SlotIndex))
	{
		return;
	}
	if (IsSlotFilteredOut(SlotIndex))
	{
		SetAction(TEXT("该格被分类标签隐藏：先切回「全部」"));
		return;
	}

	if (bShift && !bRightClick)
	{
		const World::Game::FInvResult Result = Inventory->QuickMove(SlotIndex);
		const bool bToBackpack = World::Game::FInventory::IsHotbarSlot(SlotIndex);
		DragSourceSlot = INDEX_NONE;
		SetAction(FString::Printf(TEXT("快速移动：%s %d 件（%s）"),
		                          bToBackpack ? TEXT("快捷栏→背包") : TEXT("背包→快捷栏"),
		                          Result.Moved, UTF8_TO_TCHAR(Result.Reason)));
		UE_LOG(LogWorldInventoryS25, Display, TEXT("[S25] quick move slot=%d moved=%d reason=%s"),
		       SlotIndex, Result.Moved, UTF8_TO_TCHAR(Result.Reason));
		RefreshAll();
		return;
	}

	World::Game::FInvResult Result;
	if (bRightClick)
	{
		DragSourceSlot = INDEX_NONE;
		if (Inventory->HasCursor())
		{
			Result = Inventory->PlaceCursorHalf(SlotIndex);
			SetAction(FString::Printf(TEXT("右键放下一半：%d 件（%s）"), Result.Moved,
			                          UTF8_TO_TCHAR(Result.Reason)));
		}
		else
		{
			Result = Inventory->PickUpHalf(SlotIndex);
			SetAction(FString::Printf(TEXT("右键拆半：拿起 %d 件（%s）"), Result.Moved,
			                          UTF8_TO_TCHAR(Result.Reason)));
		}
	}
	else
	{
		if (Inventory->HasCursor())
		{
			Result = Inventory->PlaceCursor(SlotIndex, /*bOne=*/false);
			DragSourceSlot = INDEX_NONE;
			SetAction(FString::Printf(TEXT("放下：%d 件（%s）"), Result.Moved,
			                          UTF8_TO_TCHAR(Result.Reason)));
		}
		else
		{
			Result = Inventory->PickUpAll(SlotIndex);
			if (Result.bOk)
			{
				DragSourceSlot = SlotIndex;
			}
			SetAction(FString::Printf(TEXT("拿起：%d 件（%s）"), Result.Moved,
			                          UTF8_TO_TCHAR(Result.Reason)));
		}
	}
	UE_LOG(LogWorldInventoryS25, Verbose, TEXT("[S25] click slot=%d right=%d shift=%d ok=%d moved=%d"),
	       SlotIndex, bRightClick ? 1 : 0, bShift ? 1 : 0, Result.bOk ? 1 : 0, Result.Moved);
	RefreshAll();
	OnDragStarted();
}

void UFactoryInventoryWidget::HandleSlotDoubleClick(int32 SlotIndex)
{
	World::Game::FInventory* Inventory = GetInventory();
	if (Inventory == nullptr || !Inventory->IsValidSlot(SlotIndex))
	{
		return;
	}
	if (IsSlotFilteredOut(SlotIndex))
	{
		SetAction(TEXT("该格被分类标签隐藏：先切回「全部」"));
		return;
	}
	// 第一次左键已把整叠拿到光标；双击时以光标堆（或格子本身）为准。
	World::Game::FInvSlot Subject = Inventory->GetSlot(SlotIndex);
	if (Inventory->HasCursor())
	{
		Subject = Inventory->GetCursorStack();
	}
	if (Subject.IsEmpty())
	{
		return;
	}

	USimSubsystem* Sim = USimSubsystem::Get(this);
	World::Game::FBuildSystem* Builder = Sim != nullptr ? Sim->GetBuildSystem() : nullptr;
	const FString Name = FactoryUI::ItemName(Subject.ItemId);
	std::uint16_t DefId = World::Data::InvalidId;
	if (Builder != nullptr && World::Game::FBuildSystem::IsBuildableItem(Subject.ItemId, &DefId))
	{
		const bool bSelected = Builder->SelectBuildingItem(Subject.ItemId);
		if (SlotIndex < World::Game::InventoryHotbarSlots)
		{
			SelectedHotbar = SlotIndex;
		}
		if (Inventory->HasCursor())
		{
			Inventory->ReturnCursorToInventory();
		}
		SetAction(FString::Printf(TEXT("双击装备：%s（%s；左键放置）"), *Name,
		                          bSelected ? TEXT("已选中建造物") : TEXT("科技未解锁/不可建")));
		UE_LOG(LogWorldInventoryS25, Display, TEXT("[S25] double click equip slot=%d item=%s selected=%d"),
		       SlotIndex, *Name, bSelected ? 1 : 0);
	}
	else
	{
		if (Inventory->HasCursor())
		{
			Inventory->ReturnCursorToInventory();
		}
		SetAction(FString::Printf(TEXT("双击选中：%s（材料/科技，不能装备）"), *Name));
		UE_LOG(LogWorldInventoryS25, Display, TEXT("[S25] double click select slot=%d item=%s"),
		       SlotIndex, *Name);
	}
	DragSourceSlot = INDEX_NONE;
	RefreshAll();
}

void UFactoryInventoryWidget::HandleSlotHover(int32 SlotIndex, bool bHovered)
{
	if (bHovered)
	{
		HoveredSlot = SlotIndex;
	}
	else if (HoveredSlot == SlotIndex)
	{
		HoveredSlot = INDEX_NONE;
	}
	RefreshTooltip();
}

bool UFactoryInventoryWidget::CanStartDrag() const
{
	World::Game::FInventory* Inventory = GetInventory();
	return Inventory != nullptr && Inventory->HasCursor();
}

void UFactoryInventoryWidget::OnDragStarted()
{
	if (bPanelVisible)
	{
		RefreshCursorText();
		RefreshDragCard();
	}
}

bool UFactoryInventoryWidget::HandleSlotDrop(int32 TargetSlot)
{
	World::Game::FInventory* Inventory = GetInventory();
	if (Inventory == nullptr || !Inventory->HasCursor())
	{
		return false;
	}
	const int32 Source = DragSourceSlot;
	World::Game::FInvResult Result = Inventory->PlaceCursor(TargetSlot, /*bOne=*/false);
	// 拖到不同物品格：PlaceCursor 把旧目标换到光标上；再把光标放回空的源格，
	// 完成「干净交换」（否则旧目标会一直挂在鼠标上）。
	if (Source != INDEX_NONE && Source != TargetSlot && Inventory->HasCursor())
	{
		Inventory->PlaceCursor(Source, /*bOne=*/false);
	}
	DragSourceSlot = INDEX_NONE;
	SetAction(FString::Printf(TEXT("拖拽放下：%d 件（%s）"), Result.Moved,
	                          UTF8_TO_TCHAR(Result.Reason)));
	RefreshAll();
	return Result.bOk;
}

void UFactoryInventoryWidget::HandleSlotMouseUp(int32 SlotIndex)
{
	(void)SlotIndex;
	// 物品在按下时已经进了光标；抬手只是结束一次点击，不需要额外状态。
}

void UFactoryInventoryWidget::SetCategoryFilter(World::Game::FInvFilter InFilter)
{
	CategoryFilter = InFilter;
	DragSourceSlot = INDEX_NONE;
	const int32 Visible = GetVisibleStackCount();
	SetAction(FString::Printf(TEXT("分类标签：%s（背包命中 %d 堆）"), *FilterName(CategoryFilter),
	                          Visible));
	UE_LOG(LogWorldInventoryS25, Display, TEXT("[S25] filter=%s visible=%d"),
	       *FilterName(CategoryFilter), Visible);
	RefreshAll();
}

void UFactoryInventoryWidget::SortBackpack()
{
	World::Game::FInventory* Inventory = GetInventory();
	if (Inventory == nullptr)
	{
		return;
	}
	const int32 Stacks = Inventory->SortBackpack();
	DragSourceSlot = INDEX_NONE;
	SetAction(FString::Printf(TEXT("排序完成：类型→名称→数量，背包 %d 堆"), Stacks));
	UE_LOG(LogWorldInventoryS25, Display, TEXT("[S25] sort backpack stacks=%d"), Stacks);
	RefreshAll();
}

int32 UFactoryInventoryWidget::GetVisibleStackCount() const
{
	World::Game::FInventory* Inventory = GetInventory();
	if (Inventory == nullptr)
	{
		return 0;
	}
	return Inventory->CountMatching(CategoryFilter, /*bBackpackOnly=*/true);
}

bool UFactoryInventoryWidget::IsSlotFilteredOut(int32 SlotIndex) const
{
	if (!World::Game::FInventory::IsBackpackSlot(SlotIndex))
	{
		return false;
	}
	World::Game::FInventory* Inventory = GetInventory();
	if (Inventory == nullptr || !Inventory->IsValidSlot(SlotIndex))
	{
		return false;
	}
	const World::Game::FInvSlot& SlotData = Inventory->GetSlot(SlotIndex);
	return !SlotData.IsEmpty() &&
	       !World::Game::FInventory::MatchesFilter(SlotData.ItemId, CategoryFilter);
}

bool UFactoryInventoryWidget::SimulateDrag(int32 FromSlot, int32 ToSlot)
{
	World::Game::FInventory* Inventory = GetInventory();
	if (Inventory == nullptr || !Inventory->IsValidSlot(FromSlot) ||
	    !Inventory->IsValidSlot(ToSlot))
	{
		return false;
	}
	if (Inventory->HasCursor())
	{
		Inventory->ReturnCursorToInventory();
	}
	// 与真实左键拖拽同一条路径：按下 From（拿整叠）→ 松在 To（放下/交换）。
	HandleSlotClick(FromSlot, /*bRightClick=*/false, /*bShift=*/false, /*bCtrl=*/false);
	if (!Inventory->HasCursor())
	{
		return false;
	}
	const bool bOk = HandleSlotDrop(ToSlot);
	UE_LOG(LogWorldInventoryS25, Display,
	       TEXT("[S25] simulate drag %d -> %d ok=%d"), FromSlot, ToSlot, bOk ? 1 : 0);
	return bOk;
}

FString UFactoryInventoryWidget::GetStatusLine() const
{
	World::Game::FInventory* Inventory = GetInventory();
	return FString::Printf(TEXT("slots=%d hotbar=%d filter=%s visible=%d used=%d cursor=%s action=\"%s\""),
	                       SlotWidgets.Num(), World::Game::InventoryHotbarSlots,
	                       *FilterName(CategoryFilter), GetVisibleStackCount(),
	                       Inventory != nullptr ? Inventory->UsedSlotCount() : 0,
	                       Inventory != nullptr && Inventory->HasCursor() ? TEXT("yes") : TEXT("no"),
	                       *LastActionText);
}

FReply UFactoryInventoryWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry,
                                                        const FPointerEvent& InMouseEvent)
{
	if (InMouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		const FVector2D ScreenPosition = InMouseEvent.GetScreenSpacePosition();
		for (int32 Index = 0; Index < TabBorders.Num(); ++Index)
		{
			if (TabBorders[Index] != nullptr &&
			    TabBorders[Index]->GetCachedGeometry().IsUnderLocation(ScreenPosition))
			{
				SetCategoryFilter(static_cast<World::Game::FInvFilter>(Index));
				return FReply::Handled();
			}
		}
		if (SortButton != nullptr &&
		    SortButton->GetCachedGeometry().IsUnderLocation(ScreenPosition))
		{
			SortBackpack();
			return FReply::Handled();
		}
		if (PanelBorder != nullptr &&
		    PanelBorder->GetCachedGeometry().IsUnderLocation(ScreenPosition))
		{
			// 清单第 6 项：按住面板空白处拖动，移动 CanvasSlot 的位置。
			// 分类标签/排序按钮/格子已在上面拦截，不会走到这里，避免劫持物品拖拽。
			if (UCanvasPanelSlot* PanelSlot = Cast<UCanvasPanelSlot>(Slot))
			{
				bDraggingPanel = true;
				DragStartMouse = InMouseEvent.GetScreenSpacePosition();
				DragStartSlotPos = PanelSlot->GetPosition();
			}
			if (InMouseEvent.IsControlDown())
			{
				SortBackpack();
			}
			// 面板打开时吃掉背景点击，避免同时触发世界左键。
			return FReply::Handled();
		}
	}
	return Super::NativeOnMouseButtonDown(InGeometry, InMouseEvent);
}

FReply UFactoryInventoryWidget::NativeOnMouseMove(const FGeometry& InGeometry,
                                                  const FPointerEvent& InMouseEvent)
{
	if (bDraggingPanel)
	{
		if (UCanvasPanelSlot* PanelSlot = Cast<UCanvasPanelSlot>(Slot))
		{
			const FVector2D Delta = InMouseEvent.GetScreenSpacePosition() - DragStartMouse;
			PanelSlot->SetPosition(DragStartSlotPos + Delta);
		}
		return FReply::Handled();
	}
	return Super::NativeOnMouseMove(InGeometry, InMouseEvent);
}

FReply UFactoryInventoryWidget::NativeOnMouseButtonUp(const FGeometry& InGeometry,
                                                      const FPointerEvent& InMouseEvent)
{
	if (bDraggingPanel)
	{
		bDraggingPanel = false;
		return FReply::Handled();
	}
	return Super::NativeOnMouseButtonUp(InGeometry, InMouseEvent);
}

// ---------------------------------------------------------------------------
// S51 面板打开特效：boot-in / 标题故障
//   只动渲染属性或 Slate 自绘，不改任何控件的大小、槽位与 SetVisibility 逻辑。
// ---------------------------------------------------------------------------
void UFactoryInventoryWidget::BindOpenFx()
{
	// boot-in 绑最外层面板外框（HUD 把它挂在根 Canvas 的中央，AutoSize）。
	BootIn.Bind(PanelBorder, 0.32f, 10.0f);
	BootIn.FinishNow();
	// 标题故障绑标题文本（静态串，宿主不每帧重设，故障源稳定）。
	TitleGlitch.Bind(TitleText);
	TitleGlitch.SetIdleGlitch(8.f, 0.22f);
}

void UFactoryInventoryWidget::PlayOpenFx()
{
	if (FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		// Off 档：全部静默（boot-in 直接落到终态、不故障、不画像素揭开）。
		BootIn.FinishNow();
		TitleGlitch.Reset();
		return;
	}
	BootIn.Play();
	// 打开瞬间重抓一次标题源（文本不变，但颜色/阴影可能被其它系统改过）。
	TitleGlitch.Bind(TitleText);
	TitleGlitch.Trigger(0.7f, 0.35f);
	PixelRevealElapsed = 0.f;
}

void UFactoryInventoryWidget::TickOpenFx(float InDeltaTime)
{
	// 两个辅助内部已判断 Off 档；像素揭开在 NativePaint 里再判一次。
	BootIn.Tick(InDeltaTime);
	TitleGlitch.Tick(InDeltaTime);
	if (PixelRevealElapsed >= 0.f)
	{
		PixelRevealElapsed += InDeltaTime;
		if (PixelRevealElapsed >= 0.42f)
		{
			PixelRevealElapsed = -1.f;
		}
	}
}

void UFactoryInventoryWidget::StopOpenFx()
{
	// 关闭瞬间收尾：下次打开一定从「全不透明 + 无位移」开始。
	BootIn.FinishNow();
	TitleGlitch.Reset();
}

int32 UFactoryInventoryWidget::NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
                                           const FSlateRect& MyCullingRect,
                                           FSlateWindowElementList& OutDrawElements, int32 LayerId,
                                           const FWidgetStyle& InWidgetStyle,
                                           bool bParentEnabled) const
{
	// 先让 Super 画完 WidgetTree 根控件；本面板的自绘内容因此叠在面板底色之上。
	const int32 BaseLayer = Super::NativePaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements,
	                                           LayerId, InWidgetStyle, bParentEnabled);

	// S51：面板像素揭开（标题扫描线已移除）。
	FactoryUI::Fx::PaintPanelPixelReveal(OutDrawElements, BaseLayer + 1, AllottedGeometry, PixelRevealElapsed, 0.42f);
	return BaseLayer;
}
