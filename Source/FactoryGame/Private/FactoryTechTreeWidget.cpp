// world - S10.2 科技树面板实现。
#include "FactoryTechTreeWidget.h"

#include "FactoryHUDWidget.h"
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
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Input/Reply.h"
#include "InputCoreTypes.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"

#include <string>

DEFINE_LOG_CATEGORY_STATIC(LogWorldTechTree, Log, All);

namespace
{
// 1920×1080 设计坐标（UMG DPI 缩放会整体缩放）。
// S11：科技表扩到 50 个节点，三条路线最多 7 列 / 6 行。节点卡片 200×44 单行
// （标题 + 状态并排，四态靠文字与描边颜色区分）；解锁/前置详情放在底部信息栏，悬停显示。
constexpr float LaneTop[3] = {150.0f, 386.0f, 664.0f};
constexpr float NodeLeft = 196.0f;
constexpr float NodeTopOffset = 10.0f;
constexpr float NodeWidth = 200.0f;
constexpr float NodeHeight = 44.0f;
constexpr float NodeColumnStep = 244.0f;
constexpr float NodeRowStep = 48.0f;
constexpr int32 MaxRouteColumns = 7;

int32 RouteIndex(const World::Data::TechDef& Def)
{
	switch (Def.Route)
	{
	case World::Data::TechRoute::Power:
		return 0;
	case World::Data::TechRoute::Logistics:
		return 1;
	case World::Data::TechRoute::Materials:
	default:
		return 2;
	}
}

float NodeX(const int32 Depth)
{
	return NodeLeft + static_cast<float>(Depth) * NodeColumnStep;
}

float NodeY(const int32 Route, const float Row)
{
	return LaneTop[FMath::Clamp(Route, 0, 2)] + NodeTopOffset + Row * NodeRowStep;
}

/** 节点卡片只有一行信息：最多列 2 个解锁内容，避免把卡片撑破。 */
FString ShortUnlocks(std::uint16_t TechId, int32 MaxItems = 2)
{
	const World::Data::TechDef* Def = World::Sim::LookupTech(TechId);
	if (Def == nullptr || Def->UnlockCount == 0)
	{
		return FString();
	}
	FString Text;
	int32 Shown = 0;
	for (std::uint8_t Index = 0; Index < Def->UnlockCount && Shown < MaxItems; ++Index)
	{
		const World::Data::RecipeDef* Recipe = World::Sim::LookupRecipe(Def->Unlocks[Index]);
		if (Recipe == nullptr)
		{
			continue;
		}
		if (Shown > 0)
		{
			Text += TEXT("、");
		}
		Text += UTF8_TO_TCHAR(std::string(Recipe->Name).c_str());
		++Shown;
	}
	if (Def->UnlockCount > static_cast<std::uint8_t>(MaxItems))
	{
		Text += TEXT(" 等");
	}
	return Text;
}

} // namespace

// ---------------------------------------------------------------------------
// UFactoryTechNodeWidget
// ---------------------------------------------------------------------------

void UFactoryTechNodeWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	BuildLayout();
}

void UFactoryTechNodeWidget::BuildLayout()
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

	OuterBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("NodeOuter"));
	if (OuterBorder == nullptr)
	{
		return;
	}
	OuterBorder->SetBrushColor(FactoryUI::ColorPanelEdge);
	OuterBorder->SetPadding(FMargin(FactoryUI::FrameLineThickness));
	OuterBorder->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	WidgetTree->RootWidget = OuterBorder;

	InnerBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("NodeInner"));
	if (InnerBorder != nullptr)
	{
		InnerBorder->SetBrushColor(FactoryUI::ColorCard);
		InnerBorder->SetPadding(FMargin(8.0f, 4.0f));
		OuterBorder->SetContent(InnerBorder);
	}

	// S11：单行卡片（标题 + 状态并排），44px 高、200px 宽，50 个节点同屏。
	UHorizontalBox* Box = WidgetTree->ConstructWidget<UHorizontalBox>(
	    UHorizontalBox::StaticClass(), TEXT("NodeRow"));
	if (Box == nullptr || InnerBorder == nullptr)
	{
		return;
	}
	InnerBorder->SetContent(Box);

	TitleText = FactoryUI::MakeText(WidgetTree, TEXT("NodeTitle"), 14, FactoryUI::ColorText);
	StateText = FactoryUI::MakeText(WidgetTree, TEXT("NodeState"), 10, FactoryUI::ColorAccent);

	if (TitleText != nullptr)
	{
		TitleText->SetAutoWrapText(false);
		if (UHorizontalBoxSlot* TitleSlot = Box->AddChildToHorizontalBox(TitleText))
		{
			TitleSlot->SetPadding(FMargin(0.0f, 0.0f, 6.0f, 0.0f));
			TitleSlot->SetVerticalAlignment(VAlign_Center);
		}
	}
	if (StateText != nullptr)
	{
		StateText->SetAutoWrapText(false);
		if (UHorizontalBoxSlot* StateSlot = Box->AddChildToHorizontalBox(StateText))
		{
			StateSlot->SetPadding(FMargin(0.0f));
			StateSlot->SetVerticalAlignment(VAlign_Center);
		}
	}

	bLayoutBuilt = true;
}

void UFactoryTechNodeWidget::SetupNode(std::uint16_t InTechId, const FString& InKey, bool bInStarter)
{
	TechId = InTechId;
	Key = InKey;
	bStarter = bInStarter;
	BuildLayout();
	SetVisibility(ESlateVisibility::HitTestInvisible);
}

void UFactoryTechNodeWidget::ApplyState(EFactoryTechNodeState InState, const FString& InTitle,
                                        const FString& InInfo, const FString& InStateLabel)
{
	State = InState;
	if (!bLayoutBuilt)
	{
		BuildLayout();
	}
	if (TitleText != nullptr)
	{
		TitleText->SetText(FText::FromString(InTitle));
	}
	if (InfoText != nullptr)
	{
		InfoText->SetText(FText::FromString(InInfo));
	}
	// 卡片只有两行（标题 + 状态）：信息行只用于悬停详情，不上卡片。
	InfoLine = InInfo;
	if (StateText != nullptr)
	{
		StateText->SetText(FText::FromString(InStateLabel));
		switch (InState)
		{
		case EFactoryTechNodeState::Unlocked:
			StateText->SetColorAndOpacity(FSlateColor(FactoryUI::ColorTitlePlate));
			break;
		case EFactoryTechNodeState::Available:
			StateText->SetColorAndOpacity(FSlateColor(FactoryUI::ColorText));
			break;
		case EFactoryTechNodeState::Researching:
			StateText->SetColorAndOpacity(FSlateColor(FactoryUI::ColorAmber));
			break;
		case EFactoryTechNodeState::Locked:
		default:
			StateText->SetColorAndOpacity(FSlateColor(FactoryUI::ColorFaint));
			break;
		}
	}
	UpdateColors();
}

void UFactoryTechNodeWidget::SetHovered(bool bInHovered)
{
	bHovered = bInHovered;
	UpdateColors();
}

void UFactoryTechNodeWidget::UpdateColors()
{
	if (OuterBorder == nullptr || InnerBorder == nullptr)
	{
		return;
	}
	FLinearColor Edge = FactoryUI::ColorFaint;
	FLinearColor Fill = FLinearColor(0.012f, 0.016f, 0.020f, 0.96f);
	switch (State)
	{
	case EFactoryTechNodeState::Unlocked:
		Edge = FactoryUI::ColorTitlePlate;
		Fill = FLinearColor(0.085f, 0.120f, 0.018f, 0.97f);
		break;
	case EFactoryTechNodeState::Available:
		Edge = FLinearColor(0.92f, 0.94f, 1.00f, 0.95f);
		Fill = FLinearColor(0.020f, 0.028f, 0.034f, 0.97f);
		break;
	case EFactoryTechNodeState::Researching:
		Edge = FactoryUI::ColorAmber;
		Fill = FLinearColor(0.120f, 0.090f, 0.030f, 0.97f);
		break;
	case EFactoryTechNodeState::Locked:
	default:
		Edge = FLinearColor(0.20f, 0.23f, 0.28f, 0.95f);
		break;
	}
	if (bHovered)
	{
		Edge = FLinearColor(
		    FMath::Min(1.0f, Edge.R + 0.25f), FMath::Min(1.0f, Edge.G + 0.25f),
		    FMath::Min(1.0f, Edge.B + 0.25f), 1.0f);
		Fill = FLinearColor(Fill.R + 0.02f, Fill.G + 0.03f, Fill.B + 0.04f, Fill.A);
	}
	OuterBorder->SetBrushColor(Edge);
	InnerBorder->SetBrushColor(Fill);
}

// ---------------------------------------------------------------------------
// UFactoryTechTreeWidget
// ---------------------------------------------------------------------------

void UFactoryTechTreeWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	BuildLayout();
}

void UFactoryTechTreeWidget::NativeConstruct()
{
	Super::NativeConstruct();
	BuildLayout();
	RefreshFromSimulation();
}

void UFactoryTechTreeWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	// S51 打开特效：boot-in / 标题故障 / 像素揭开计时（辅助内部自己判 Off 档）。
	TickOpenFx(InDeltaTime);
	if (!bOpen)
	{
		return;
	}
	RefreshAccumulator += InDeltaTime;
	if (RefreshAccumulator >= 0.25f)
	{
		RefreshAccumulator = 0.0f;
		RefreshFromSimulation();
	}
}

void UFactoryTechTreeWidget::BuildLayout()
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

	RootBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("TechRoot"));
	if (RootBorder == nullptr)
	{
		return;
	}
	RootBorder->SetBrushColor(FactoryUI::ColorPanelFillSolid);
	RootBorder->SetPadding(FMargin(0.0f));
	RootBorder->SetVisibility(ESlateVisibility::Visible);
	WidgetTree->RootWidget = RootBorder;

	NodeCanvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(),
	                                                       TEXT("TechCanvas"));
	if (NodeCanvas == nullptr)
	{
		return;
	}
	RootBorder->SetContent(NodeCanvas);
	// S27：全屏科技树四角 1 px 角标，与 HUD/帮助/设置同一套科幻框语言。
	UFactorySciFiFrame::AddCornerMarksToCanvas(WidgetTree, NodeCanvas, FactoryUI::ColorAccent, 18.0f,
	                                           TEXT("TechCorner"));

	auto AddText = [this](const TCHAR* Name, int32 FontSize, const FLinearColor& Color,
	                      const FString& Initial, const FVector2D& Position, const FVector2D& Size,
	                      ETextJustify::Type Justify = ETextJustify::Left) -> UTextBlock*
	{
		UTextBlock* Text = FactoryUI::MakeText(WidgetTree, Name, FontSize, Color);
		if (Text == nullptr)
		{
			return nullptr;
		}
		Text->SetText(FText::FromString(Initial));
		Text->SetJustification(Justify);
		if (Size.X > 0.0f)
		{
			Text->SetAutoWrapText(true);
			Text->SetWrapTextAt(Size.X);
		}
		if (UCanvasPanelSlot* PanelSlot = NodeCanvas->AddChildToCanvas(Text))
		{
			PanelSlot->SetAnchors(FAnchors(0.0f, 0.0f, 0.0f, 0.0f));
			PanelSlot->SetPosition(Position);
			if (Size.X > 0.0f || Size.Y > 0.0f)
			{
				PanelSlot->SetSize(Size);
				PanelSlot->SetAutoSize(false);
			}
			else
			{
				PanelSlot->SetAutoSize(true);
			}
			PanelSlot->SetZOrder(5);
		}
		return Text;
	};

	TitleText = AddText(TEXT("TechTitle"), 34, FactoryUI::ColorTitleInk, TEXT("科技树  TECHNOLOGY"),
	                    FVector2D(48.0f, 20.0f), FVector2D::ZeroVector);
	if (TitleText != nullptr)
	{
		// S51b：页头标题牌 —— 高饱和亮绿底 + 近黑重字。
		TitleText->SetFont(FactoryUI::MakeHeavyFont(34));
		TitleText->SetShadowOffset(FVector2D::ZeroVector);
		TitleText->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		UBorder* TitlePlate = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),
		                                                         TEXT("TechTitlePlate"));
		if (TitlePlate != nullptr && NodeCanvas->RemoveChild(TitleText))
		{
			TitlePlate->SetBrushColor(FactoryUI::ColorTitlePlate);
			TitlePlate->SetPadding(FMargin(12.0f, 1.0f, 12.0f, 3.0f));
			TitlePlate->SetHorizontalAlignment(HAlign_Left);
			TitlePlate->SetVerticalAlignment(VAlign_Center);
			TitlePlate->SetVisibility(ESlateVisibility::HitTestInvisible);
			TitlePlate->SetContent(TitleText);
			if (UCanvasPanelSlot* PlateSlot = NodeCanvas->AddChildToCanvas(TitlePlate))
			{
				PlateSlot->SetAnchors(FAnchors(0.0f, 0.0f));
				PlateSlot->SetPosition(FVector2D(36.0f, 14.0f));
				PlateSlot->SetAutoSize(true);
				PlateSlot->SetZOrder(6);
			}
		}
	}
	SubtitleText = AddText(
	    TEXT("TechSubtitle"), 15, FactoryUI::ColorDim,
	    TEXT("三条路线：电力 / 物流 / 材料　·　绿色 = 已解锁　青色 = 可研究　黄色 = 研究中　灰色 = 锁定"),
	    FVector2D(48.0f, 78.0f), FVector2D(1400.0f, 26.0f));
	PointsText = AddText(TEXT("TechPoints"), 17, FactoryUI::ColorText, TEXT("研究点 0"),
	                     FVector2D(48.0f, 108.0f), FVector2D(1200.0f, 26.0f));
	AddText(TEXT("TechClose"), 15, FactoryUI::ColorDim, TEXT("N / Esc 关闭"), FVector2D(1600.0f, 34.0f),
	        FVector2D(272.0f, 24.0f), ETextJustify::Right);

	// 三条路线的标题 + 分隔线。
	static const TCHAR* RouteTitles[3] = {TEXT("电力\nPOWER"), TEXT("物流\nLOGISTICS"),
	                                      TEXT("材料\nMATERIALS")};
	for (int32 Route = 0; Route < 3; ++Route)
	{
		UTextBlock* Header = AddText(
		    *FString::Printf(TEXT("RouteHeader%d"), Route), 23, FactoryUI::TechRouteColor(Route),
		    RouteTitles[Route], FVector2D(48.0f, LaneTop[Route] + 4.0f), FVector2D(150.0f, 70.0f));
		if (Header != nullptr)
		{
			RouteHeaders.Add(Header);
		}
		if (Route > 0)
		{
			UBorder* Separator = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(),
			                                                          *FString::Printf(
			                                                              TEXT("LaneLine%d"), Route));
			if (Separator != nullptr)
			{
				Separator->SetBrushColor(FLinearColor(0.10f, 0.20f, 0.26f, 0.55f));
				Separator->SetVisibility(ESlateVisibility::HitTestInvisible);
				if (UCanvasPanelSlot* PanelSlot = NodeCanvas->AddChildToCanvas(Separator))
				{
					PanelSlot->SetAnchors(FAnchors(0.0f, 0.0f, 0.0f, 0.0f));
					PanelSlot->SetPosition(FVector2D(48.0f, LaneTop[Route] - 18.0f));
					PanelSlot->SetSize(FVector2D(1824.0f, 1.0f));
					PanelSlot->SetAutoSize(false);
					PanelSlot->SetZOrder(1);
				}
			}
		}
	}

	InfoText = AddText(TEXT("TechInfo"), 15, FactoryUI::ColorText,
	                   TEXT("把鼠标移到节点查看前置与解锁；点击青色节点开始研究。"),
	                   FVector2D(48.0f, 966.0f), FVector2D(1700.0f, 26.0f));
	HintText = AddText(
	    TEXT("TechHint"), 14, FactoryUI::ColorDim,
	    TEXT("研究点由研究所消耗「研究包」产出（每周期 +10）。科技解锁是建造与配方选择的唯一门槛；"
	         "分流器/合流器在 S11 只登记为可建造，行为暂时按传送带直通。"),
	    FVector2D(48.0f, 1000.0f), FVector2D(1824.0f, 26.0f));

	BuildNodeMetas();
	BuildNodeGeometry();
	BuildEdges();

	// S51：绑定打开特效用的根控件与标题（只动渲染属性，不改布局）。
	BindOpenFx();

	bLayoutBuilt = true;
	LastInfoLine = TEXT("把鼠标移到节点查看前置与解锁；点击青色节点开始研究。");
	UE_LOG(LogWorldTechTree, Display, TEXT("[S11] tech tree built: %d nodes (tech table %d)"),
	       NodeMetas.Num(), static_cast<int32>(World::Data::Techs.size()));
}

void UFactoryTechTreeWidget::BuildNodeMetas()
{
	NodeMetas.Reset();
	const int32 TechCount = static_cast<int32>(World::Data::Techs.size());
	if (TechCount <= 0)
	{
		return;
	}

	// 全局深度：生成头保证科技按拓扑序编号（前置 Id < 当前 Id），一趟扫描即可。
	TArray<int32> Depth;
	Depth.SetNumZeroed(TechCount);
	for (int32 Index = 0; Index < TechCount; ++Index)
	{
		const World::Data::TechDef& Def = World::Data::Techs[Index];
		int32 Best = 0;
		for (std::uint8_t PrereqIndex = 0; PrereqIndex < Def.PrerequisiteCount; ++PrereqIndex)
		{
			const std::uint16_t Prereq = Def.Prerequisites[PrereqIndex];
			if (Prereq < static_cast<std::uint16_t>(TechCount))
			{
				Best = FMath::Max(Best, Depth[Prereq] + 1);
			}
		}
		Depth[Index] = Best;
	}

	for (int32 Route = 0; Route < 3; ++Route)
	{
		// 该路线出现过的全局深度 → 列号（升序压缩，避免 endgame 节点在电力线上留下空列）。
		TArray<int32> Columns;
		for (int32 Index = 0; Index < TechCount; ++Index)
		{
			if (RouteIndex(World::Data::Techs[Index]) == Route)
			{
				Columns.Add(Depth[Index]);
			}
		}
		Columns.Sort();
		for (int32 Index = Columns.Num() - 1; Index > 0; --Index)
		{
			if (Columns[Index] == Columns[Index - 1])
			{
				Columns.RemoveAt(Index);
			}
		}

		TMap<int32, int32> ColumnOf;
		for (int32 Index = 0; Index < Columns.Num(); ++Index)
		{
			ColumnOf.Add(Columns[Index], FMath::Min(Index, MaxRouteColumns - 1));
		}
		TMap<int32, int32> NextRow;
		for (int32 Index = 0; Index < TechCount; ++Index)
		{
			const World::Data::TechDef& Def = World::Data::Techs[Index];
			if (RouteIndex(Def) != Route)
			{
				continue;
			}
			const int32* Found = ColumnOf.Find(Depth[Index]);
			const int32 Column = Found != nullptr ? *Found : 0;
			int32& Row = NextRow.FindOrAdd(Column);
			FTechNodeMeta Meta;
			Meta.Key = UTF8_TO_TCHAR(std::string(Def.Key).c_str());
			Meta.TechId = Def.Id;
			Meta.Route = Route;
			Meta.Depth = Column;
			Meta.Row = static_cast<float>(Row);
			Meta.bStarter = World::Game::IsP1StarterTech(Def.Id);
			++Row;
			NodeMetas.Add(Meta);
		}
	}
}

void UFactoryTechTreeWidget::BuildNodeGeometry()
{
	if (NodeCanvas == nullptr || bGeometryBuilt)
	{
		return;
	}
	NodeWidgets.Reset();
	if (NodeMetas.Num() == 0)
	{
		BuildNodeMetas();
	}

	for (const FTechNodeMeta& Meta : NodeMetas)
	{
		if (Meta.TechId == World::Data::InvalidId)
		{
			UE_LOG(LogWorldTechTree, Warning, TEXT("[S11] tech key not in data: %s"), *Meta.Key);
			continue;
		}

		UFactoryTechNodeWidget* Node =
		    CreateWidget<UFactoryTechNodeWidget>(this, UFactoryTechNodeWidget::StaticClass());
		if (Node == nullptr)
		{
			continue;
		}
		Node->SetupNode(Meta.TechId, Meta.Key, Meta.bStarter);
		Node->ApplyState(EFactoryTechNodeState::Locked, FactoryUI::TechName(Meta.TechId), TEXT("--"),
		                 TEXT("锁定"));
		NodeWidgets.Add(Node);

		if (UCanvasPanelSlot* PanelSlot = NodeCanvas->AddChildToCanvas(Node))
		{
			PanelSlot->SetAnchors(FAnchors(0.0f, 0.0f, 0.0f, 0.0f));
			PanelSlot->SetPosition(FVector2D(NodeX(Meta.Depth), NodeY(Meta.Route, Meta.Row)));
			PanelSlot->SetSize(FVector2D(NodeWidth, NodeHeight));
			PanelSlot->SetAutoSize(false);
			PanelSlot->SetZOrder(10);
		}
	}
	bGeometryBuilt = true;
}

void UFactoryTechTreeWidget::BuildEdges()
{
	if (NodeCanvas == nullptr)
	{
		return;
	}

	auto AddLine = [this](const TCHAR* Name, float X, float Y, float Width, float Height,
	                      const FLinearColor& Color)
	{
		UBorder* Line = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), FName(Name));
		if (Line == nullptr)
		{
			return;
		}
		Line->SetBrushColor(Color);
		Line->SetVisibility(ESlateVisibility::HitTestInvisible);
		if (UCanvasPanelSlot* PanelSlot = NodeCanvas->AddChildToCanvas(Line))
		{
			PanelSlot->SetAnchors(FAnchors(0.0f, 0.0f, 0.0f, 0.0f));
			PanelSlot->SetPosition(FVector2D(X, Y));
			PanelSlot->SetSize(FVector2D(FMath::Max(1.0f, Width), FMath::Max(1.0f, Height)));
			PanelSlot->SetAutoSize(false);
			PanelSlot->SetZOrder(0);
		}
	};

	int32 LineIndex = 0;
	for (int32 TargetIndex = 0; TargetIndex < NodeMetas.Num(); ++TargetIndex)
	{
		const FTechNodeMeta& Target = NodeMetas[TargetIndex];
		const World::Data::TechDef* TargetDef = World::Sim::LookupTech(Target.TechId);
		if (TargetDef == nullptr)
		{
			continue;
		}
		for (std::uint8_t PrereqIndex = 0; PrereqIndex < TargetDef->PrerequisiteCount; ++PrereqIndex)
		{
			const std::uint16_t PrereqId = TargetDef->Prerequisites[PrereqIndex];
			int32 SourceIndex = INDEX_NONE;
			for (int32 Candidate = 0; Candidate < NodeMetas.Num(); ++Candidate)
			{
				if (NodeMetas[Candidate].TechId == PrereqId)
				{
					SourceIndex = Candidate;
					break;
				}
			}
			if (SourceIndex == INDEX_NONE)
			{
				continue;
			}
			const FTechNodeMeta& Source = NodeMetas[SourceIndex];
			const float StartX = NodeX(Source.Depth) + NodeWidth;
			const float StartY = NodeY(Source.Route, Source.Row) + NodeHeight * 0.5f;
			const float EndX = NodeX(Target.Depth);
			const float EndY = NodeY(Target.Route, Target.Row) + NodeHeight * 0.5f;
			FLinearColor Color = FactoryUI::TechRouteColor(Target.Route);
			Color.A = 0.55f;

			if (FMath::Abs(StartY - EndY) < 1.0f)
			{
				AddLine(*FString::Printf(TEXT("EdgeH%d"), LineIndex++), StartX, StartY - 1.0f,
				        EndX - StartX, 2.0f, Color);
			}
			else
			{
				const float MidX = (StartX + EndX) * 0.5f + static_cast<float>(LineIndex % 3) * 6.0f;
				AddLine(*FString::Printf(TEXT("EdgeH%d"), LineIndex++), StartX, StartY - 1.0f,
				        MidX - StartX, 2.0f, Color);
				AddLine(*FString::Printf(TEXT("EdgeV%d"), LineIndex++), MidX - 1.0f,
				        FMath::Min(StartY, EndY), 2.0f, FMath::Abs(EndY - StartY), Color);
				AddLine(*FString::Printf(TEXT("EdgeH%d"), LineIndex++), MidX, EndY - 1.0f,
				        EndX - MidX, 2.0f, Color);
			}
		}
	}
}

void UFactoryTechTreeWidget::RefreshFromSimulation()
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
	RefreshNodeVisuals();
	RefreshHeader();
}

void UFactoryTechTreeWidget::RefreshHeader()
{
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
	if (PointsText != nullptr)
	{
		PointsText->SetText(FText::FromString(FactoryUI::FormatTechProgressLine(World)));
	}
	if (SubtitleText != nullptr)
	{
		SubtitleText->SetText(FText::FromString(FString::Printf(
		    TEXT("节点 %d 个（全表）　可研究 %d · 研究中 %d · 已解锁 %d · 锁定 %d　·　"
		         "荧光绿边 = 已解锁　白边 = 可研究　琥珀边 = 研究中　灰边 = 锁定"),
		    NodeMetas.Num(), CountNodesOfState(EFactoryTechNodeState::Available),
		    CountNodesOfState(EFactoryTechNodeState::Researching),
		    CountNodesOfState(EFactoryTechNodeState::Unlocked),
		    CountNodesOfState(EFactoryTechNodeState::Locked))));
	}
}

void UFactoryTechTreeWidget::RefreshNodeVisuals()
{
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
	const World::Sim::TechState& Tech = World.GetTech();

	for (int32 Index = 0; Index < NodeMetas.Num() && Index < NodeWidgets.Num(); ++Index)
	{
		const FTechNodeMeta& Meta = NodeMetas[Index];
		UFactoryTechNodeWidget* Node = NodeWidgets[Index];
		if (Node == nullptr)
		{
			continue;
		}
		const FString Title = FactoryUI::TechName(Meta.TechId);
		const FString Unlocks = ShortUnlocks(Meta.TechId);
		const World::Data::TechDef* Def = World::Sim::LookupTech(Meta.TechId);
		const uint32 Cost = Def != nullptr ? Def->Cost : 0;

		EFactoryTechNodeState State = EFactoryTechNodeState::Locked;
		FString Info;
		FString Label;
		if (Tech.IsResearched(Meta.TechId))
		{
			State = EFactoryTechNodeState::Unlocked;
			Label = Meta.bStarter ? TEXT("起始") : TEXT("已解锁");
			Info = Unlocks.IsEmpty() ? TEXT("已解锁") : FString::Printf(TEXT("已解锁：%s"), *Unlocks);
			if (Meta.bStarter)
			{
				Info = Unlocks.IsEmpty() ? TEXT("起始知识 · 已解锁")
				                         : FString::Printf(TEXT("起始知识 · 已解锁：%s"), *Unlocks);
			}
		}
		else if (Tech.CurrentTech == Meta.TechId)
		{
			State = EFactoryTechNodeState::Researching;
			Label = FString::Printf(TEXT("研究中 %u/%u"), Tech.Points, Cost);
			Info = Unlocks.IsEmpty()
			           ? TEXT("研究点达到成本后自动完成")
			           : FString::Printf(TEXT("完成后解锁：%s"), *Unlocks);
		}
		else if (Tech.CanStart(Meta.TechId))
		{
			State = EFactoryTechNodeState::Available;
			Label = FString::Printf(TEXT("可研究 %u"), Cost);
			Info = Unlocks.IsEmpty() ? TEXT("点击开始研究") : FString::Printf(TEXT("解锁：%s"), *Unlocks);
		}
		else
		{
			State = EFactoryTechNodeState::Locked;
			Label = TEXT("锁定");
			const FString Prereqs = FactoryUI::TechPrerequisites(Meta.TechId);
			Info = Prereqs.IsEmpty() ? TEXT("未满足条件") : FString::Printf(TEXT("前置：%s"), *Prereqs);
		}
		Node->ApplyState(State, Title, Info, Label);
	}
}

int32 UFactoryTechTreeWidget::CountNodesOfState(EFactoryTechNodeState InState) const
{
	int32 Count = 0;
	for (const TObjectPtr<UFactoryTechNodeWidget>& Node : NodeWidgets)
	{
		if (Node != nullptr && Node->GetState() == InState)
		{
			++Count;
		}
	}
	return Count;
}

FString UFactoryTechTreeWidget::GetNodeStateLabel(const FString& Key) const
{
	const int32 Index = FindMetaIndexByKey(Key);
	if (Index == INDEX_NONE || !NodeWidgets.IsValidIndex(Index) || NodeWidgets[Index] == nullptr)
	{
		return TEXT("unknown");
	}
	switch (NodeWidgets[Index]->GetState())
	{
	case EFactoryTechNodeState::Unlocked:
		return TEXT("已解锁");
	case EFactoryTechNodeState::Available:
		return TEXT("可研究");
	case EFactoryTechNodeState::Researching:
		return TEXT("研究中");
	case EFactoryTechNodeState::Locked:
	default:
		return TEXT("锁定");
	}
}

FString UFactoryTechTreeWidget::GetNodeInfoLabel(const FString& Key) const
{
	const int32 Index = FindMetaIndexByKey(Key);
	if (Index == INDEX_NONE || !NodeWidgets.IsValidIndex(Index) || NodeWidgets[Index] == nullptr)
	{
		return FString();
	}
	if (UFactoryTechNodeWidget* Node = NodeWidgets[Index])
	{
		// S11：卡片只有标题 + 状态，明细（解锁/前置）用节点自己缓存的信息行。
		return Node->GetInfoLine().IsEmpty()
		           ? FString::Printf(TEXT("%s（%s）"), *FactoryUI::TechName(Node->GetTechId()),
		                             *GetNodeStateLabel(Key))
		           : Node->GetInfoLine();
	}
	return FString();
}

FString UFactoryTechTreeWidget::GetHeaderLine() const
{
	return FString::Printf(TEXT("nodes=%d unlocked=%d available=%d researching=%d locked=%d"),
	                       NodeMetas.Num(), CountNodesOfState(EFactoryTechNodeState::Unlocked),
	                       CountNodesOfState(EFactoryTechNodeState::Available),
	                       CountNodesOfState(EFactoryTechNodeState::Researching),
	                       CountNodesOfState(EFactoryTechNodeState::Locked));
}

int32 UFactoryTechTreeWidget::FindMetaIndexByKey(const FString& Key) const
{
	for (int32 Index = 0; Index < NodeMetas.Num(); ++Index)
	{
		if (NodeMetas[Index].Key.Equals(Key, ESearchCase::IgnoreCase))
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

UFactoryTechNodeWidget* UFactoryTechTreeWidget::GetNodeWidget(const FString& Key) const
{
	const int32 Index = FindMetaIndexByKey(Key);
	return NodeWidgets.IsValidIndex(Index) ? NodeWidgets[Index].Get() : nullptr;
}

FVector2D UFactoryTechTreeWidget::GetNodeScreenCenter(const FString& Key) const
{
	const int32 Index = FindMetaIndexByKey(Key);
	if (!NodeMetas.IsValidIndex(Index))
	{
		return FVector2D::ZeroVector;
	}
	const FTechNodeMeta& Meta = NodeMetas[Index];
	const FVector2D DesignCenter(NodeX(Meta.Depth) + NodeWidth * 0.5f,
	                             NodeY(Meta.Route, Meta.Row) + NodeHeight * 0.5f);

	const_cast<UFactoryTechTreeWidget*>(this)->ForceLayoutPrepass();
	const FGeometry& Panel = GetCachedGeometry();
	if (Panel.GetLocalSize().X > 1.0f)
	{
		return Panel.LocalToAbsolute(DesignCenter);
	}
	// 面板还没完成 Slate layout 的极端情况下至少返回设计坐标（1920×1080，DPI 1）。
	return DesignCenter;
}

int32 UFactoryTechTreeWidget::FindNodeIndexAt(const FVector2D& ScreenPosition) const
{
	// 优先用面板几何 + 设计坐标做命中：节点自身在面板刚打开那一帧可能是 0 尺寸。
	const_cast<UFactoryTechTreeWidget*>(this)->ForceLayoutPrepass();
	const FGeometry& Panel = GetCachedGeometry();
	if (Panel.GetLocalSize().X > 1.0f)
	{
		const FVector2D Local = Panel.AbsoluteToLocal(ScreenPosition);
		for (int32 Index = 0; Index < NodeMetas.Num(); ++Index)
		{
			const FTechNodeMeta& Meta = NodeMetas[Index];
			const FVector2D TopLeft(NodeX(Meta.Depth), NodeY(Meta.Route, Meta.Row));
			if (Local.X >= TopLeft.X && Local.X <= TopLeft.X + NodeWidth && Local.Y >= TopLeft.Y &&
			    Local.Y <= TopLeft.Y + NodeHeight)
			{
				return Index;
			}
		}
	}
	for (int32 Index = 0; Index < NodeWidgets.Num(); ++Index)
	{
		UFactoryTechNodeWidget* Node = NodeWidgets[Index];
		if (Node == nullptr)
		{
			continue;
		}
		Node->ForceLayoutPrepass();
		if (Node->GetCachedGeometry().IsUnderLocation(ScreenPosition))
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

void UFactoryTechTreeWidget::SetInfoLine(const FString& Text)
{
	LastInfoLine = Text;
	if (InfoText != nullptr)
	{
		InfoText->SetText(FText::FromString(Text));
	}
}

void UFactoryTechTreeWidget::UpdateHoveredNode(const FVector2D& ScreenPosition)
{
	const int32 Index = FindNodeIndexAt(ScreenPosition);
	if (Index == HoveredIndex)
	{
		return;
	}
	if (NodeWidgets.IsValidIndex(HoveredIndex) && NodeWidgets[HoveredIndex] != nullptr)
	{
		NodeWidgets[HoveredIndex]->SetHovered(false);
	}
	HoveredIndex = Index;
	if (NodeWidgets.IsValidIndex(HoveredIndex) && NodeWidgets[HoveredIndex] != nullptr)
	{
		UFactoryTechNodeWidget* Node = NodeWidgets[HoveredIndex];
		Node->SetHovered(true);
		const FString Name = FactoryUI::TechName(Node->GetTechId());
		const FString State = GetNodeStateLabel(NodeMetas[HoveredIndex].Key);
		const FString Unlocks = FactoryUI::TechUnlocks(Node->GetTechId());
		const FString Prereqs = FactoryUI::TechPrerequisites(Node->GetTechId());
		FString Detail;
		if (Node->GetState() == EFactoryTechNodeState::Available)
		{
			Detail = Unlocks.IsEmpty()
			             ? TEXT("点击开始研究。")
			             : FString::Printf(TEXT("点击开始研究；完成后解锁：%s。"), *Unlocks);
		}
		else if (Node->GetState() == EFactoryTechNodeState::Locked)
		{
			Detail = FString::Printf(TEXT("需要先研究：%s。"), Prereqs.IsEmpty() ? TEXT("前置科技") : *Prereqs);
		}
		else if (Node->GetState() == EFactoryTechNodeState::Researching)
		{
			Detail = TEXT("正在研究；研究点由研究所持续产出，达到成本后自动完成。");
		}
		else
		{
			Detail = Unlocks.IsEmpty() ? TEXT("已解锁。") : FString::Printf(TEXT("已解锁：%s。"), *Unlocks);
		}
		SetInfoLine(FString::Printf(TEXT("%s · %s　%s"), *Name, *State, *Detail));
	}
	else
	{
		SetInfoLine(TEXT("把鼠标移到节点查看前置与解锁；点击青色节点开始研究。"));
	}
}

void UFactoryTechTreeWidget::SetOpen(bool bInOpen)
{
	bOpen = bInOpen;
	SetVisibility(bOpen ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	if (bOpen)
	{
		RefreshFromSimulation();
		ForceLayoutPrepass();
		SetInfoLine(TEXT("把鼠标移到节点查看前置与解锁；点击青色节点开始研究。"));
		// S51：刷新完节点与标题带再播打开特效（boot-in / 标题故障）。
		PlayOpenFx();
	}
	else
	{
		// S51：关闭立即收尾；悬停复位与原来行为一致。
		StopOpenFx();
		if (NodeWidgets.IsValidIndex(HoveredIndex) && NodeWidgets[HoveredIndex] != nullptr)
		{
			NodeWidgets[HoveredIndex]->SetHovered(false);
			HoveredIndex = -1;
		}
	}
}

bool UFactoryTechTreeWidget::HandleClickAtScreenPosition(const FVector2D& ScreenPosition)
{
	if (!bOpen)
	{
		return false;
	}
	ForceLayoutPrepass();
	const int32 Index = FindNodeIndexAt(ScreenPosition);
	if (Index == INDEX_NONE)
	{
		return false;
	}
	UFactoryTechNodeWidget* Node = NodeWidgets[Index];
	if (Node == nullptr)
	{
		return false;
	}
	const FString Key = NodeMetas[Index].Key;
	const EFactoryTechNodeState State = Node->GetState();
	if (State == EFactoryTechNodeState::Available)
	{
		FString Message;
		const bool bOk = TryStartResearch(Node->GetTechId(), Message);
		SetInfoLine(Message);
		return true;
	}
	if (State == EFactoryTechNodeState::Researching)
	{
		SetInfoLine(FString::Printf(TEXT("「%s」正在研究中，等研究点达到成本。"),
		                            *FactoryUI::TechName(Node->GetTechId())));
	}
	else if (State == EFactoryTechNodeState::Locked)
	{
		const FString Prereqs = FactoryUI::TechPrerequisites(Node->GetTechId());
		SetInfoLine(FString::Printf(TEXT("「%s」尚未解锁：需要先研究 %s。"),
		                            *FactoryUI::TechName(Node->GetTechId()),
		                            Prereqs.IsEmpty() ? TEXT("前置科技") : *Prereqs));
	}
	else
	{
		const FString Unlocks = FactoryUI::TechUnlocks(Node->GetTechId());
		SetInfoLine(FString::Printf(TEXT("「%s」已解锁%s。"), *FactoryUI::TechName(Node->GetTechId()),
		                            Unlocks.IsEmpty() ? TEXT("") : *FString::Printf(TEXT("：%s"), *Unlocks)));
	}
	UE_LOG(LogWorldTechTree, Display, TEXT("[S10.2] tech node clicked: %s state=%d"), *Key,
	       static_cast<int32>(State));
	return true;
}

bool UFactoryTechTreeWidget::TryStartResearch(std::uint16_t TechId, FString& OutMessage)
{
	UObject* Context = GetOwningPlayer() != nullptr ? static_cast<UObject*>(GetOwningPlayer()) : this;
	USimSubsystem* Sim = USimSubsystem::Get(Context);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		OutMessage = TEXT("研究失败：模拟未就绪");
		LastActionText = OutMessage;
		return false;
	}
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
	const FString Key = UTF8_TO_TCHAR(std::string(World::Sim::LookupTech(TechId)->Key).c_str());
	if (World.GetTech().IsResearched(TechId))
	{
		OutMessage = FString::Printf(TEXT("「%s」已经解锁"), *FactoryUI::TechName(TechId));
		LastActionText = OutMessage;
		return false;
	}
	if (World.GetTech().CurrentTech != World::Data::InvalidId && World.GetTech().CurrentTech != TechId)
	{
		OutMessage = TEXT("已有另一项研究在进行中，先等它完成");
		LastActionText = OutMessage;
		return false;
	}
	if (!World.GetTech().CanStart(TechId))
	{
		OutMessage = FString::Printf(TEXT("前置科技未完成：%s"), *FactoryUI::TechPrerequisites(TechId));
		LastActionText = OutMessage;
		return false;
	}

	FString SimMessage;
	if (!Sim->StartResearchByKey(Key, SimMessage))
	{
		OutMessage = FactoryUI::LocalizeToast(FString(TEXT("RESEARCH: ")) + SimMessage);
		LastActionText = OutMessage;
		UE_LOG(LogWorldTechTree, Warning, TEXT("[S10.2] research rejected: %s"), *OutMessage);
		return false;
	}
	const World::Data::TechDef* Def = World::Sim::LookupTech(TechId);
	OutMessage = FString::Printf(TEXT("已开始研究「%s」（%u 点）"), *FactoryUI::TechName(TechId),
	                             Def != nullptr ? Def->Cost : 0);
	LastActionText = OutMessage;
	LastInfoLine = OutMessage;
	UE_LOG(LogWorldTechTree, Display, TEXT("[S10.2] research started via tech panel: %s"),
	       *OutMessage);
	RefreshFromSimulation();
	return true;
}

bool UFactoryTechTreeWidget::TryStartResearchByKey(const FString& Key, FString& OutMessage)
{
	const int32 Index = FindMetaIndexByKey(Key);
	if (Index == INDEX_NONE || !NodeMetas.IsValidIndex(Index))
	{
		OutMessage = FString::Printf(TEXT("未知科技：%s"), *Key);
		LastActionText = OutMessage;
		return false;
	}
	return TryStartResearch(NodeMetas[Index].TechId, OutMessage);
}

FReply UFactoryTechTreeWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry,
                                                       const FPointerEvent& InMouseEvent)
{
	if (InMouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		HandleClickAtScreenPosition(InMouseEvent.GetScreenSpacePosition());
	}
	return FReply::Handled();
}

FReply UFactoryTechTreeWidget::NativeOnMouseMove(const FGeometry& InGeometry,
                                                 const FPointerEvent& InMouseEvent)
{
	UpdateHoveredNode(InMouseEvent.GetScreenSpacePosition());
	return FReply::Handled();
}

void UFactoryTechTreeWidget::NativeOnMouseLeave(const FPointerEvent& InMouseEvent)
{
	Super::NativeOnMouseLeave(InMouseEvent);
	if (NodeWidgets.IsValidIndex(HoveredIndex) && NodeWidgets[HoveredIndex] != nullptr)
	{
		NodeWidgets[HoveredIndex]->SetHovered(false);
	}
	HoveredIndex = -1;
	SetInfoLine(TEXT("把鼠标移到节点查看前置与解锁；点击青色节点开始研究。"));
}

// ---------------------------------------------------------------------------
// S51 面板打开特效：boot-in / 标题故障
//   只动渲染属性或 Slate 自绘，不改任何控件的大小、槽位与 SetVisibility 逻辑。
// ---------------------------------------------------------------------------
void UFactoryTechTreeWidget::BindOpenFx()
{
	// boot-in 绑全屏面板外框 RootBorder（HUD 按 anchors 0..1 铺满）。
	BootIn.Bind(RootBorder, 0.32f, 10.0f);
	BootIn.FinishNow();
	// 标题故障绑标题文本（静态串，RefreshHeader 只改副标题/点数，Source 稳定）。
	TitleGlitch.Bind(TitleText);
	TitleGlitch.SetIdleGlitch(8.f, 0.22f);
}

void UFactoryTechTreeWidget::PlayOpenFx()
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

void UFactoryTechTreeWidget::TickOpenFx(float InDeltaTime)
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

void UFactoryTechTreeWidget::StopOpenFx()
{
	// 关闭瞬间收尾：下次打开一定从「全不透明 + 无位移」开始。
	BootIn.FinishNow();
	TitleGlitch.Reset();
}

int32 UFactoryTechTreeWidget::NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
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
