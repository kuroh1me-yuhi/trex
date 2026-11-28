// world - S23 轨道视图 HUD 实现（纯 Slate 自绘，2D）。
#include "FactoryOrbitHUDWidget.h"

#include "FactoryS23Commands.h"
#include "FactoryUITheme.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldSpaceHud, Display, All);

namespace
{

const FLinearColor OrbitBg(0.003f, 0.005f, 0.008f, 0.985f);
const FLinearColor OrbitPanel(0.010f, 0.014f, 0.019f, 0.95f);
// S51h：图形化的荧光绿页眉色（图表面板顶边），与标题牌同一套色。
const FLinearColor OrbitLime(0.78f, 1.00f, 0.16f, 1.0f);
const FLinearColor OrbitGrid(0.10f, 0.26f, 0.34f, 0.35f);
const FLinearColor OrbitEdge(0.14f, 0.42f, 0.52f, 0.95f);
const FLinearColor OrbitNodeFill(0.055f, 0.090f, 0.125f, 0.98f);
const FLinearColor OrbitFlight(1.00f, 0.72f, 0.22f, 1.0f);

FString NodeKindLabel(World::Space::NodeKind Kind)
{
	switch (Kind)
	{
	case World::Space::NodeKind::OrbitCore:
		return TEXT("轨道核心");
	case World::Space::NodeKind::Asteroid:
		return TEXT("小行星");
	case World::Space::NodeKind::ElevatorTop:
		return TEXT("电梯顶站");
	case World::Space::NodeKind::LaunchSite:
		return TEXT("发射场");
	case World::Space::NodeKind::SolarSatellite:
		return TEXT("太阳能卫星");
	case World::Space::NodeKind::DronePort:
		return TEXT("无人机港");
	case World::Space::NodeKind::RestartArray:
		return TEXT("重启阵列");
	}
	return TEXT("未知节点");
}

FLinearColor NodeKindColor(World::Space::NodeKind Kind)
{
	switch (Kind)
	{
	case World::Space::NodeKind::OrbitCore:
		return FLinearColor(0.30f, 0.80f, 1.00f, 1.0f);
	case World::Space::NodeKind::Asteroid:
		return FLinearColor(0.85f, 0.72f, 0.45f, 1.0f);
	case World::Space::NodeKind::LaunchSite:
		return FLinearColor(0.40f, 1.00f, 0.66f, 1.0f);
	case World::Space::NodeKind::SolarSatellite:
		return FLinearColor(1.00f, 0.84f, 0.35f, 1.0f);
	case World::Space::NodeKind::DronePort:
		return FLinearColor(0.55f, 0.95f, 0.85f, 1.0f);
	case World::Space::NodeKind::RestartArray:
		return FLinearColor(0.80f, 0.55f, 1.00f, 1.0f);
	default:
		break;
	}
	return FLinearColor(0.70f, 0.75f, 0.80f, 1.0f);
}

FString NodeStatusLabel(const char* Key)
{
	const FString Status = Key != nullptr ? FString(ANSI_TO_TCHAR(Key)) : FString();
	if (Status == TEXT("online"))
	{
		return TEXT("运行中");
	}
	if (Status == TEXT("no_power"))
	{
		return TEXT("缺电");
	}
	if (Status == TEXT("no_power_source"))
	{
		return TEXT("无电源");
	}
	if (Status == TEXT("busy"))
	{
		return TEXT("运输中");
	}
	if (Status == TEXT("storage_full"))
	{
		return TEXT("库存满");
	}
	if (Status == TEXT("completed"))
	{
		return TEXT("已完成");
	}
	return Status.IsEmpty() ? TEXT("未知") : Status;
}

FLinearColor NodeStatusColor(const char* Key)
{
	const FString Status = Key != nullptr ? FString(ANSI_TO_TCHAR(Key)) : FString();
	if (Status == TEXT("online"))
	{
		return FLinearColor(0.40f, 1.00f, 0.66f, 1.0f);
	}
	if (Status == TEXT("busy"))
	{
		return FLinearColor(0.35f, 0.85f, 1.00f, 1.0f);
	}
	if (Status == TEXT("completed"))
	{
		return FLinearColor(0.80f, 0.60f, 1.00f, 1.0f);
	}
	if (Status == TEXT("no_power") || Status == TEXT("no_power_source"))
	{
		return FLinearColor(1.00f, 0.42f, 0.34f, 1.0f);
	}
	if (Status == TEXT("storage_full"))
	{
		return FLinearColor(1.00f, 0.76f, 0.26f, 1.0f);
	}
	return FLinearColor(0.70f, 0.75f, 0.80f, 1.0f);
}

} // namespace

void UFactoryOrbitHUDWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	SetVisibility(ESlateVisibility::Collapsed);
	if (WidgetTree == nullptr)
	{
		return;
	}
	if (WidgetTree->RootWidget == nullptr)
	{
		UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(
		    UCanvasPanel::StaticClass(), TEXT("OrbitRoot"));
		if (Root != nullptr)
		{
			WidgetTree->RootWidget = Root;
			// 全屏背板：既给 HUD 一个不透明的底，也接住鼠标点击（气泡到本 widget）。
			UBorder* Backdrop =
			    WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("OrbitBackdrop"));
			if (Backdrop != nullptr)
			{
				Backdrop->SetBrushColor(OrbitBg);
				Backdrop->SetVisibility(ESlateVisibility::Visible);
				if (UCanvasPanelSlot* PanelSlot = Root->AddChildToCanvas(Backdrop))
				{
					PanelSlot->SetAnchors(FAnchors(0.0f, 0.0f, 1.0f, 1.0f));
					PanelSlot->SetOffsets(FMargin(0.0f));
					PanelSlot->SetZOrder(0);
				}
			}
		}
	}
	RefreshModel();
}

void UFactoryOrbitHUDWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	if (!bOpen)
	{
		return;
	}
	(void)MyGeometry;
	(void)InDeltaTime;
	RefreshModel();
}

void UFactoryOrbitHUDWidget::RefreshModel()
{
	UFactorySpaceSubsystem* Subsystem = UFactorySpaceSubsystem::Get(this);
	if (Subsystem == nullptr || !Subsystem->IsSceneReady())
	{
		Model = World::Space::SpaceHudModel{};
	}
	else
	{
		Model = Subsystem->BuildHudModel();
	}
	if (SelectedNode >= static_cast<int32>(Model.Nodes.size()))
	{
		SelectedNode = INDEX_NONE;
	}
	RebuildLines();
	UpdateStatusLine();
}

void UFactoryOrbitHUDWidget::RebuildLines()
{
	NodeLines.Reset();
	FlightLines.Reset();
	DetailLines.Reset();
	LaunchLines.Reset();

	UFactorySpaceSubsystem* Subsystem = UFactorySpaceSubsystem::Get(this);

	for (const World::Space::SpaceHudNode& Node : Model.Nodes)
	{
		FOrbitHudLine Line;
		Line.Text = FString::Printf(TEXT("%s #%d   %d%%   %s"),
		                            *NodeKindLabel(Node.Kind), static_cast<int32>(Node.Id),
		                            Node.PowerPercent, *NodeStatusLabel(Node.StatusKey));
		Line.Color = NodeStatusColor(Node.StatusKey);
		NodeLines.Add(Line);
	}
	if (NodeLines.Num() == 0)
	{
		NodeLines.Add(FOrbitHudLine{TEXT("（暂无节点：world.orbit 建场景）"),
		                            FLinearColor(0.58f, 0.66f, 0.76f, 1.0f)});
	}

	for (const World::Space::SpaceHudFlight& Flight : Model.Flights)
	{
		const FString Cargo = FactoryUI::ItemName(Flight.CargoItem);
		FString FromLabel = TEXT("节点");
		FString ToLabel = TEXT("节点");
		for (const World::Space::SpaceHudNode& Node : Model.Nodes)
		{
			if (Node.Id == Flight.From)
			{
				FromLabel = NodeKindLabel(Node.Kind);
			}
			if (Node.Id == Flight.To)
			{
				ToLabel = NodeKindLabel(Node.Kind);
			}
		}
		FOrbitHudLine Line;
		Line.Text = FString::Printf(TEXT("%s → %s  %s×%d  %d%% (%d/%d)"), *FromLabel, *ToLabel,
		                            *Cargo, static_cast<int32>(Flight.CargoCount),
		                            Flight.ProgressPercent, static_cast<int32>(Flight.Progress),
		                            static_cast<int32>(Flight.TravelTicks));
		Line.Color = OrbitFlight;
		FlightLines.Add(Line);
	}
	if (FlightLines.Num() == 0)
	{
		FlightLines.Add(FOrbitHudLine{TEXT("（暂无在飞航班）"),
		                              FLinearColor(0.58f, 0.66f, 0.76f, 1.0f)});
	}

	// 详情面板
	if (SelectedNode >= 0 && SelectedNode < static_cast<int32>(Model.Nodes.size()))
	{
		const World::Space::SpaceHudNode& Node = Model.Nodes[SelectedNode];
		DetailLines.Add(FOrbitHudLine{
		    FString::Printf(TEXT("%s #%d"), *NodeKindLabel(Node.Kind), static_cast<int32>(Node.Id)),
		    NodeKindColor(Node.Kind)});
		DetailLines.Add(FOrbitHudLine{
		    FString::Printf(TEXT("类型：%s"),
		                    *FString(ANSI_TO_TCHAR(Node.KindKey))),
		    FLinearColor(0.58f, 0.66f, 0.76f, 1.0f)});
		DetailLines.Add(FOrbitHudLine{
		    FString::Printf(TEXT("电力：%d / %d（%d%%）"), Node.PowerStored, Node.PowerCapacity,
		                    Node.PowerPercent),
		    FLinearColor(1.00f, 0.64f, 0.22f, 1.0f)});
		DetailLines.Add(FOrbitHudLine{
		    FString::Printf(TEXT("状态：%s"), *NodeStatusLabel(Node.StatusKey)),
		    NodeStatusColor(Node.StatusKey)});
		DetailLines.Add(FOrbitHudLine{
		    FString::Printf(TEXT("坐标：(%d, %d)  物品：%d"), Node.X, Node.Y, Node.ItemTotal),
		    FLinearColor(0.58f, 0.66f, 0.76f, 1.0f)});
		for (uint8 Index = 0; Index < Node.StorageCount; ++Index)
		{
			DetailLines.Add(FOrbitHudLine{
			    FString::Printf(TEXT("  %s ×%d"),
			                    *FactoryUI::ItemName(Node.Storage[Index].ItemId),
			                    static_cast<int32>(Node.Storage[Index].Count)),
			    FLinearColor(0.90f, 0.94f, 1.00f, 1.0f)});
		}
		if (Node.ProgressTarget > 0)
		{
			DetailLines.Add(FOrbitHudLine{
			    FString::Printf(TEXT("巨构进度：%d%%（%d/%d）"), Node.ProgressPercent,
			                    Node.Progress, Node.ProgressTarget),
			    FLinearColor(0.80f, 0.60f, 1.00f, 1.0f)});
		}
	}
	else
	{
		DetailLines.Add(FOrbitHudLine{TEXT("鼠标左键点击左侧节点"), FLinearColor(0.58f, 0.66f, 0.76f, 1.0f)});
		DetailLines.Add(FOrbitHudLine{TEXT("查看电力/库存/航班"), FLinearColor(0.58f, 0.66f, 0.76f, 1.0f)});
	}

	// 发射台/装货面板
	if (Subsystem != nullptr)
	{
		const World::Space::SpaceCargoLink& Cargo = Subsystem->GetCargoLink();
		const World::Space::SpaceGroundStock& Ground = Cargo.GetGroundStock();
		LaunchLines.Add(FOrbitHudLine{TEXT("地面缓冲（发射台装货区）"),
		                              FLinearColor(0.10f, 0.80f, 0.95f, 1.0f)});
		if (Ground.Count == 0)
		{
			LaunchLines.Add(FOrbitHudLine{TEXT("  （空）· F 装货 / world.launch add <item> <n>"),
			                              FLinearColor(0.58f, 0.66f, 0.76f, 1.0f)});
		}
		for (uint8 Index = 0; Index < Ground.Count; ++Index)
		{
			LaunchLines.Add(FOrbitHudLine{
			    FString::Printf(TEXT("  %s ×%d"),
			                    *FactoryUI::ItemName(Ground.Slots[Index].ItemId),
			                    static_cast<int32>(Ground.Slots[Index].Count)),
			    FLinearColor(0.90f, 0.94f, 1.00f, 1.0f)});
		}
		if (Subsystem->IsSceneReady())
		{
			const World::Space::SpaceDemoScene& Ids = Subsystem->GetSceneIds();
			const World::Space::SpaceNode* Pad =
			    Subsystem->GetSpaceWorld().FindNode(Ids.LaunchSite);
			LaunchLines.Add(FOrbitHudLine{TEXT("发射台库存"), FLinearColor(0.10f, 0.80f, 0.95f, 1.0f)});
			if (Pad != nullptr)
			{
				const std::uint16_t FuelItem = Subsystem->GetSpaceWorld().Config().RocketFuelItem;
				const int32 FuelCount =
				    FuelItem != World::Space::InvalidSpaceItemId ? Pad->CountItem(FuelItem) : 0;
				LaunchLines.Add(FOrbitHudLine{
				    FString::Printf(TEXT("  电力 %d / %d   燃料 %d"), Pad->PowerStored,
				                    Pad->PowerCapacity, FuelCount),
				    FLinearColor(1.00f, 0.64f, 0.22f, 1.0f)});
				for (uint8 Index = 0; Index < Pad->StorageCount; ++Index)
				{
					LaunchLines.Add(FOrbitHudLine{
					    FString::Printf(TEXT("  %s ×%d"),
					                    *FactoryUI::ItemName(Pad->Storage[Index].ItemId),
					                    static_cast<int32>(Pad->Storage[Index].Count)),
					    FLinearColor(0.90f, 0.94f, 1.00f, 1.0f)});
				}
			}
			const World::Space::SpaceNode* Asteroid =
			    Subsystem->GetSpaceWorld().FindNode(Ids.Asteroid);
			if (Asteroid != nullptr)
			{
				LaunchLines.Add(FOrbitHudLine{
				    FString::Printf(TEXT("小行星产出：%d 件   电力 %d"), Asteroid->StorageCount > 0
				                                                              ? Asteroid->Storage[0].Count
				                                                              : 0,
				                    Asteroid->PowerStored),
				    FLinearColor(0.85f, 0.72f, 0.45f, 1.0f)});
			}
		}
		LaunchLines.Add(FOrbitHudLine{
		    TEXT("F 装货 100 铁矿石 · G 发射 · H 小行星采矿 50 tick · L 关闭面板"),
		    FLinearColor(0.58f, 0.66f, 0.76f, 1.0f)});
	}
}

void UFactoryOrbitHUDWidget::UpdateStatusLine()
{
	StatusLine = FString::Printf(
	    TEXT("open=%d nodes=%d links=%d flights=%d tick=%llu checksum=%016llx selected=%d"), bOpen ? 1 : 0,
	    static_cast<int32>(Model.Nodes.size()), static_cast<int32>(Model.LinkCount),
	    static_cast<int32>(Model.Flights.size()), static_cast<unsigned long long>(Model.Tick),
	    static_cast<unsigned long long>(Model.Checksum), SelectedNode);
}

void UFactoryOrbitHUDWidget::SetOrbitVisible(bool bVisible)
{
	bOpen = bVisible;
	SetVisibility(bVisible ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	if (bVisible)
	{
		RefreshModel();
		UE_LOG(LogWorldSpaceHud, Display, TEXT("[S23][ORBIT] %s"), *StatusLine);
	}
	else
	{
		UE_LOG(LogWorldSpaceHud, Display, TEXT("[S23][ORBIT] closed"));
	}
}

void UFactoryOrbitHUDWidget::ToggleOrbit()
{
	SetOrbitVisible(!bOpen);
}

void UFactoryOrbitHUDWidget::SetLaunchPanelVisible(bool bVisible)
{
	bLaunchPanel = bVisible;
	RebuildLines();
	UE_LOG(LogWorldSpaceHud, Display, TEXT("[S23][ORBIT] launch panel %s"),
	       bVisible ? TEXT("open") : TEXT("closed"));
}

void UFactoryOrbitHUDWidget::SelectNode(int32 NodeId)
{
	if (NodeId < 0 || NodeId >= static_cast<int32>(Model.Nodes.size()))
	{
		SelectedNode = INDEX_NONE;
	}
	else
	{
		SelectedNode = NodeId;
	}
	RebuildLines();
	UpdateStatusLine();
	UE_LOG(LogWorldSpaceHud, Display, TEXT("[S23][ORBIT] select=%d (%s)"), SelectedNode,
	       *StatusLine);
}

FString UFactoryOrbitHUDWidget::BuildLogLines() const
{
	FString Text = FString::Printf(TEXT("[S23][ORBIT] %s\n"), *StatusLine);
	for (const FOrbitHudLine& Line : NodeLines)
	{
		Text += FString::Printf(TEXT("  %s\n"), *Line.Text);
	}
	for (const FOrbitHudLine& Line : FlightLines)
	{
		Text += FString::Printf(TEXT("  %s\n"), *Line.Text);
	}
	return Text;
}

void UFactoryOrbitHUDWidget::ComputeNodePositions(const FVector2D& LocalSize) const
{
	/*
	 * 轨道网格坐标 → 屏幕坐标：
	 *   图区 = [0.26W, 0.78W] × [0.15H, 0.70H]，留 70 px 边距；
	 *   Y 轴翻转（轨道 +Y 朝上，屏幕 +Y 朝下）；
	 *   等比例缩放，节点不会因为坐标跨度不同被拉扁。
	 */
	const float Left = static_cast<float>(LocalSize.X) * 0.26f;
	const float Right = static_cast<float>(LocalSize.X) * 0.78f;
	const float Top = static_cast<float>(LocalSize.Y) * 0.15f;
	const float Bottom = static_cast<float>(LocalSize.Y) * 0.70f;
	NodePositions.SetNumZeroed(static_cast<int32>(Model.Nodes.size()));
	if (Model.Nodes.empty() || LocalSize.X < 200.0 || LocalSize.Y < 200.0)
	{
		return;
	}

	std::int32_t MinX = Model.Nodes.front().X;
	std::int32_t MaxX = MinX;
	std::int32_t MinY = Model.Nodes.front().Y;
	std::int32_t MaxY = MinY;
	for (const World::Space::SpaceHudNode& Node : Model.Nodes)
	{
		MinX = FMath::Min(MinX, Node.X);
		MaxX = FMath::Max(MaxX, Node.X);
		MinY = FMath::Min(MinY, Node.Y);
		MaxY = FMath::Max(MaxY, Node.Y);
	}
	const float SpanX = static_cast<float>(FMath::Max(1, MaxX - MinX));
	const float SpanY = static_cast<float>(FMath::Max(1, MaxY - MinY));
	const float ScaleX = (Right - Left - 200.0f) / SpanX;
	const float ScaleY = (Bottom - Top - 130.0f) / SpanY;
	const float Scale = FMath::Max(24.0f, FMath::Min(ScaleX, ScaleY));
	const float CenterX = (Left + Right) * 0.5f;
	const float CenterY = (Top + Bottom) * 0.5f;
	const float WorldCenterX = static_cast<float>(MinX + MaxX) * 0.5f;
	const float WorldCenterY = static_cast<float>(MinY + MaxY) * 0.5f;

	for (int32 Index = 0; Index < static_cast<int32>(Model.Nodes.size()); ++Index)
	{
		const World::Space::SpaceHudNode& Node = Model.Nodes[Index];
		const float X = CenterX + (static_cast<float>(Node.X) - WorldCenterX) * Scale;
		const float Y = CenterY - (static_cast<float>(Node.Y) - WorldCenterY) * Scale;
		const float MinScreenX = Left + 85.0f;
		const float MaxScreenX = FMath::Max(MinScreenX, Right - 85.0f);
		const float MinScreenY = Top + 60.0f;
		const float MaxScreenY = FMath::Max(MinScreenY, Bottom - 60.0f);
		NodePositions[Index] =
		    FVector2D(FMath::Clamp(X, MinScreenX, MaxScreenX),
		              FMath::Clamp(Y, MinScreenY, MaxScreenY));
	}
}

int32 UFactoryOrbitHUDWidget::HitTestNode(const FVector2D& LocalPosition) const
{
	ComputeNodePositions(CachedLocalSize.X >= 200.0 ? CachedLocalSize : FVector2D(1920.0, 1080.0));
	for (int32 Index = 0; Index < NodePositions.Num(); ++Index)
	{
		if (FVector2D::Distance(NodePositions[Index], LocalPosition) <= 64.0)
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

FReply UFactoryOrbitHUDWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry,
                                                       const FPointerEvent& InMouseEvent)
{
	if (!bOpen)
	{
		return FReply::Unhandled();
	}
	if (InMouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		CachedLocalSize = InGeometry.GetLocalSize();
		const FVector2D Local = InGeometry.AbsoluteToLocal(InMouseEvent.GetScreenSpacePosition());
		const int32 Hit = HitTestNode(Local);
		if (Hit != INDEX_NONE)
		{
			SelectNode(Hit);
		}
		return FReply::Handled();
	}
	return Super::NativeOnMouseButtonDown(InGeometry, InMouseEvent);
}

int32 UFactoryOrbitHUDWidget::NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
                                          const FSlateRect& MyCullingRect,
                                          FSlateWindowElementList& OutDrawElements, int32 LayerId,
                                          const FWidgetStyle& InWidgetStyle,
                                          bool bParentEnabled) const
{
	(void)Args;
	(void)MyCullingRect;
	(void)InWidgetStyle;
	(void)bParentEnabled;
	if (!bOpen)
	{
		return LayerId;
	}

	const FVector2D LocalSize = AllottedGeometry.GetLocalSize();
	CachedLocalSize = LocalSize;
	ComputeNodePositions(LocalSize);
	const FSlateBrush* WhiteBrush = FCoreStyle::Get().GetBrush("WhiteBrush");

	const auto MakeGeometry = [&AllottedGeometry](const FVector2D& Position, const FVector2D& Size)
	{
		return AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform(Position));
	};
	const auto DrawBox = [&OutDrawElements, &MakeGeometry, WhiteBrush, &LayerId](
	                         const FVector2D& Position, const FVector2D& Size,
	                         const FLinearColor& Color, int32 ExtraLayer = 0)
	{
		FSlateDrawElement::MakeBox(OutDrawElements,
		                           static_cast<uint32>(FMath::Max(0, LayerId + ExtraLayer)),
		                           MakeGeometry(Position, Size), WhiteBrush, ESlateDrawEffect::None,
		                           Color);
	};
	const auto DrawLine = [&OutDrawElements, &AllottedGeometry, &LayerId](
	                          const FVector2D& From, const FVector2D& To,
	                          const FLinearColor& Color, float Thickness, int32 ExtraLayer = 0)
	{
		TArray<FVector2D> Points;
		Points.Add(From);
		Points.Add(To);
		FSlateDrawElement::MakeLines(OutDrawElements,
		                             static_cast<uint32>(FMath::Max(0, LayerId + ExtraLayer)),
		                             AllottedGeometry.ToPaintGeometry(), Points,
		                             ESlateDrawEffect::None, Color, true, Thickness);
	};
	const auto DrawText = [&OutDrawElements, &AllottedGeometry, &LayerId](
	                          const FString& Text, const FVector2D& Position, int32 FontSize,
	                          const FLinearColor& Color, int32 ExtraLayer = 0, bool bHeavy = false)
	{
		if (Text.IsEmpty())
		{
			return;
		}
		const FSlateFontInfo Font = bHeavy ? FactoryUI::MakeHeavyFont(FontSize) : FactoryUI::MakeFont(FontSize);
		// 中文字宽 ≈ 1.0×字号（ASCII 约 0.6×），按 1.0 估宽避免中文被裁掉。
		const float Width = FMath::Max(24.0f, Text.Len() * FontSize * 1.0f);
		const float Height = FontSize * 1.95f;
		FSlateDrawElement::MakeText(
		    OutDrawElements, static_cast<uint32>(FMath::Max(0, LayerId + ExtraLayer)),
		    AllottedGeometry.ToPaintGeometry(FVector2D(Width, Height),
		                                     FSlateLayoutTransform(Position)),
		    Text, Font, ESlateDrawEffect::None, Color);
	};

	const float W = static_cast<float>(LocalSize.X);
	const float H = static_cast<float>(LocalSize.Y);
	const FLinearColor Dim(0.58f, 0.66f, 0.76f, 1.0f);

	// S51b：和主菜单/面板标题统一的「亮绿实底 + 黑色重字」标题牌。
	const auto DrawTitlePlate = [&DrawBox, &DrawText](const FString& Text, const FVector2D& Position,
	                                                  int32 FontSize, int32 ExtraLayer)
	{
		if (Text.IsEmpty())
		{
			return;
		}
		float TextWidth = 0.0f;
		for (int32 Index = 0; Index < Text.Len(); ++Index)
		{
			const TCHAR Ch = Text[Index];
			TextWidth += (Ch >= 0x2E80) ? static_cast<float>(FontSize) : static_cast<float>(FontSize) * 0.62f;
		}
		const float PadX = static_cast<float>(FontSize) * 0.42f;
		const float Height = static_cast<float>(FontSize) * 1.45f;
		DrawBox(FVector2D(Position.X - PadX, Position.Y - FontSize * 0.18f),
		        FVector2D(TextWidth + PadX * 2.0f, FontSize * 1.7f + 4.0f), FactoryUI::ColorTitlePlate, ExtraLayer);
		// S51h2：CJK 字形在牌里偏低，字上提 0.26em 让上下留白对称。
		DrawText(Text, FVector2D(Position.X, Position.Y - FontSize * 0.26f), FontSize, FactoryUI::ColorTitleInk,
		         ExtraLayer + 1, FontSize >= 26);
	};
	const FLinearColor Accent(0.10f, 0.80f, 0.95f, 1.0f);

	// ---- 背板（Slate 自绘一层，保证截图里不是透明底）----
	DrawBox(FVector2D(0.0, 0.0), LocalSize, OrbitBg, 0);

	// ---- 标题 ----
	DrawTitlePlate(TEXT("轨道视图   O R B I T   V I E W"), FVector2D(W * 0.02f, H * 0.018f), 30, 2);
	DrawText(FString::Printf(TEXT("tick %llu   ·   校验和 %016llx"),
	                         static_cast<unsigned long long>(Model.Tick),
	                         static_cast<unsigned long long>(Model.Checksum)),
	         FVector2D(W * 0.02f + 580.0f, H * 0.026f), 16, Dim, 2);
	DrawText(TEXT("M 关闭 · 鼠标点节点看详情 · L 发射台面板 · F 装货 · G 发射 · H 小行星采矿"),
	         FVector2D(W * 0.02f, H * 0.062f), 16, FLinearColor(0.70f, 0.80f, 0.88f, 1.0f), 2);

	// ---- 左：节点列表 ----
	const float ListX = W * 0.02f;
	const float ListY = H * 0.105f;
	const float ListW = W * 0.215f;
	const float ListH = H * 0.56f;
	DrawBox(FVector2D(ListX, ListY), FVector2D(ListW, ListH), OrbitPanel, 2);
	DrawTitlePlate(TEXT("节点列表   N O D E S"), FVector2D(ListX + 18.0f, ListY + 12.0f), 20, 3);
	for (int32 Index = 0; Index < NodeLines.Num(); ++Index)
	{
		const float LineY = ListY + 52.0f + static_cast<float>(Index) * 34.0f;
		if (Index < static_cast<int32>(Model.Nodes.size()))
		{
			const World::Space::SpaceHudNode& Node = Model.Nodes[Index];
			DrawBox(FVector2D(ListX + 18.0f, LineY + 8.0f), FVector2D(12.0, 12.0),
			        NodeKindColor(Node.Kind), 3);
			if (Index == SelectedNode)
			{
				DrawLine(FVector2D(ListX + 8.0f, LineY + 2.0f),
				         FVector2D(ListX + ListW - 8.0f, LineY + 2.0f), Accent, 2.0f, 3);
			}
		}
		DrawText(NodeLines[Index].Text, FVector2D(ListX + 40.0f, LineY), 16,
		         NodeLines[Index].Color, 3);
	}
	DrawText(FString::Printf(TEXT("链路 %d 条 · 在飞 %d 班"), static_cast<int32>(Model.LinkCount),
	                         static_cast<int32>(Model.Flights.size())),
	         FVector2D(ListX + 18.0f, ListY + ListH - 34.0f), 14, Dim, 3);

	// ---- 中：轨道图（网格 + 链路 + 节点 + 航班）----
	const float GraphX = W * 0.255f;
	const float GraphY = H * 0.105f;
	const float GraphW = W * 0.53f;
	const float GraphH = H * 0.615f;
	DrawBox(FVector2D(GraphX, GraphY), FVector2D(GraphW, GraphH), OrbitPanel, 2);
	DrawBox(FVector2D(GraphX, GraphY), FVector2D(GraphW, 3.0f), OrbitLime, 3);
	for (int32 Grid = 1; Grid < 8; ++Grid)
	{
		const float GX = GraphX + GraphW * static_cast<float>(Grid) / 8.0f;
		DrawLine(FVector2D(GX, GraphY + 8.0f), FVector2D(GX, GraphY + GraphH - 8.0f), OrbitGrid,
		         1.0f, 3);
	}
	for (int32 Grid = 1; Grid < 6; ++Grid)
	{
		const float GY = GraphY + GraphH * static_cast<float>(Grid) / 6.0f;
		DrawLine(FVector2D(GraphX + 8.0f, GY), FVector2D(GraphX + GraphW - 8.0f, GY), OrbitGrid,
		         1.0f, 3);
	}
	DrawText(TEXT("轨道网格（链路 / 节点 / 在飞航班）"), FVector2D(GraphX + 16.0f, GraphY + 10.0f),
	         15, Dim, 4);

	// 链路
	for (const World::Space::SpaceHudLinkView& Link : Model.Links)
	{
		if (static_cast<int32>(Link.From) >= NodePositions.Num() ||
		    static_cast<int32>(Link.To) >= NodePositions.Num())
		{
			continue;
		}
		const FVector2D A = NodePositions[Link.From];
		const FVector2D B = NodePositions[Link.To];
		const FLinearColor Color = Link.bInFlight ? OrbitFlight : OrbitEdge;
		DrawLine(A, B, Color, Link.bInFlight ? 3.5f : 2.0f, 4);
		// 链路中点标签：容量/飞行时间
		DrawText(FString::Printf(TEXT("%d/%dt"), static_cast<int32>(Link.Capacity),
		                         static_cast<int32>(Link.TravelTicks)),
		         FVector2D((A.X + B.X) * 0.5f - 20.0f, (A.Y + B.Y) * 0.5f - 22.0f), 12,
		         Link.bInFlight ? OrbitFlight : Dim, 5);
	}

	// 节点
	for (int32 Index = 0; Index < static_cast<int32>(Model.Nodes.size()); ++Index)
	{
		const World::Space::SpaceHudNode& Node = Model.Nodes[Index];
		const FVector2D Center = NodePositions[Index];
		const FVector2D Size(156.0, 68.0);
		const FVector2D TopLeft(Center.X - Size.X * 0.5, Center.Y - Size.Y * 0.5);
		const bool bSelected = Index == SelectedNode;
		const FLinearColor Edge = bSelected ? Accent : NodeKindColor(Node.Kind);
		DrawBox(TopLeft, Size, Edge, 5);
		DrawBox(FVector2D(TopLeft.X + 3.0, TopLeft.Y + 3.0), FVector2D(Size.X - 6.0, Size.Y - 6.0),
		        OrbitNodeFill, 6);
		DrawText(FString::Printf(TEXT("%s #%d"), *NodeKindLabel(Node.Kind), Index),
		         FVector2D(TopLeft.X + 10.0, TopLeft.Y + 6.0), 15, Edge, 7);
		DrawText(FString::Printf(TEXT("电力 %d%%  %s"), Node.PowerPercent,
		                         *NodeStatusLabel(Node.StatusKey)),
		         FVector2D(TopLeft.X + 10.0, TopLeft.Y + 30.0), 13,
		         NodeStatusColor(Node.StatusKey), 7);
		// 电力条
		DrawBox(FVector2D(TopLeft.X + 8.0, TopLeft.Y + Size.Y - 11.0), FVector2D(Size.X - 16.0, 5.0),
		        FLinearColor(0.10f, 0.14f, 0.18f, 1.0f), 7);
		const float PowerWidth = (Size.X - 16.0) * static_cast<float>(Node.PowerPercent) / 100.0f;
		if (PowerWidth > 0.0f)
		{
			DrawBox(FVector2D(TopLeft.X + 8.0, TopLeft.Y + Size.Y - 11.0),
			        FVector2D(PowerWidth, 5.0), FLinearColor(1.00f, 0.64f, 0.22f, 1.0f), 8);
		}
	}

	// 在飞航班：链路插值点（飞船）+ 进度文字
	for (const World::Space::SpaceHudFlight& Flight : Model.Flights)
	{
		if (static_cast<int32>(Flight.From) >= NodePositions.Num() ||
		    static_cast<int32>(Flight.To) >= NodePositions.Num())
		{
			continue;
		}
		const FVector2D A = NodePositions[Flight.From];
		const FVector2D B = NodePositions[Flight.To];
		const float Alpha = Flight.TravelTicks > 0
		                        ? static_cast<float>(Flight.Progress) /
		                              static_cast<float>(Flight.TravelTicks)
		                        : 0.0f;
		const FVector2D Ship = A + (B - A) * FMath::Clamp(Alpha, 0.0f, 1.0f);
		DrawBox(FVector2D(Ship.X - 11.0, Ship.Y - 11.0), FVector2D(22.0, 22.0), OrbitFlight, 9);
		DrawBox(FVector2D(Ship.X - 6.0, Ship.Y - 6.0), FVector2D(12.0, 12.0),
		        FLinearColor(1.0f, 1.0f, 1.0f, 0.95f), 10);
		DrawText(FString::Printf(TEXT("%s×%d  %d%%"), *FactoryUI::ItemName(Flight.CargoItem),
		                         static_cast<int32>(Flight.CargoCount), Flight.ProgressPercent),
		         FVector2D(Ship.X - 40.0, Ship.Y + 18.0), 13, OrbitFlight, 10);
	}

	// ---- 右：详情 ----
	const float DetailX = W * 0.80f;
	const float DetailY = H * 0.105f;
	const float DetailW = W * 0.18f;
	DrawBox(FVector2D(DetailX, DetailY), FVector2D(DetailW, H * 0.56f), OrbitPanel, 2);
	DrawTitlePlate(TEXT("节点详情   D E T A I L"), FVector2D(DetailX + 18.0f, DetailY + 12.0f), 20, 3);
	for (int32 Index = 0; Index < DetailLines.Num(); ++Index)
	{
		DrawText(DetailLines[Index].Text,
		         FVector2D(DetailX + 18.0f, DetailY + 54.0f + static_cast<float>(Index) * 28.0f), 14,
		         DetailLines[Index].Color, 3);
	}

	// ---- 底部：在飞航班 / 发射台面板 ----
	const float BottomX = W * 0.02f;
	const float BottomY = H * 0.755f;
	const float BottomW = W * 0.96f;
	const float BottomH = H * 0.215f;
	DrawBox(FVector2D(BottomX, BottomY), FVector2D(BottomW, BottomH),
	        bLaunchPanel ? FLinearColor(0.030f, 0.075f, 0.095f, 0.96f) : OrbitPanel, 2);
	if (bLaunchPanel)
	{
		DrawTitlePlate(TEXT("发射台 / 装货   L A U N C H"), FVector2D(BottomX + 20.0f, BottomY + 10.0f), 20, 3);
		// 左列：地面缓冲；右列：发射台库存 + 小行星产出。
		int32 SplitIndex = LaunchLines.Num();
		for (int32 Index = 0; Index < LaunchLines.Num(); ++Index)
		{
			if (LaunchLines[Index].Text.StartsWith(TEXT("发射台库存")))
			{
				SplitIndex = Index;
				break;
			}
		}
		for (int32 Index = 0; Index < SplitIndex; ++Index)
		{
			DrawText(LaunchLines[Index].Text,
			         FVector2D(BottomX + 24.0f, BottomY + 46.0f + static_cast<float>(Index) * 26.0f), 15,
			         LaunchLines[Index].Color, 3);
		}
		for (int32 Index = SplitIndex; Index < LaunchLines.Num(); ++Index)
		{
			DrawText(LaunchLines[Index].Text,
			         FVector2D(BottomX + BottomW * 0.42f,
			                   BottomY + 46.0f + static_cast<float>(Index - SplitIndex) * 26.0f),
			         15, LaunchLines[Index].Color, 3);
		}
	}
	else
	{
		DrawTitlePlate(TEXT("在飞航班   F L I G H T S"), FVector2D(BottomX + 20.0f, BottomY + 10.0f), 20, 3);
		for (int32 Index = 0; Index < FlightLines.Num(); ++Index)
		{
			DrawText(FlightLines[Index].Text,
			         FVector2D(BottomX + 24.0f, BottomY + 48.0f + static_cast<float>(Index) * 30.0f), 16,
			         FlightLines[Index].Color, 3);
		}
		DrawText(TEXT("L 打开发射台面板"), FVector2D(BottomX + BottomW - 220.0f, BottomY + 14.0f), 14,
		         Dim, 3);
	}
	return LayerId + 12;
}
