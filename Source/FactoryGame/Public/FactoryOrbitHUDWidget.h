// world - S23 太空 Phase 2 预写：轨道视图 HUD（2D，不要求 3D 轨道场景）。
//
// 职责（game/20 第 4 节）：
//   - 只读 `World::Space::SpaceHudModel`：节点列表（名称/类型/电力/状态）、链路、
//     在飞航班进度、飞船/货物；
//   - 键位：M 打开/关闭（由 `UFactorySpaceSubsystem` 轮询），鼠标左键点节点看详情；
//   - 发射台/装货面板（L 或命令切换）：地面缓冲 / 发射台库存 / 装载/发射状态；
//   - 纯 Slate 自绘（无 UMG 资产依赖），1920×1080 下布局稳定，便于截图验收。
//
// 不改任何既有 HUD 文件：本 widget 是独立的一层，打开时把主 HUD 暂时隐藏。
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"

#include "FactoryGame/Core/Space/SpaceHudModel.h"

#include "FactoryOrbitHUDWidget.generated.h"

/** 一行 HUD 文本（颜色随状态变化）。纯 C++ 结构，不进反射。 */
struct FOrbitHudLine
{
	FString Text;
	FLinearColor Color = FLinearColor::White;
};

UCLASS()
class FACTORYGAME_API UFactoryOrbitHUDWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeOnInitialized() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
	                          const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
	                          int32 LayerId, const FWidgetStyle& InWidgetStyle,
	                          bool bParentEnabled) const override;
	virtual FReply NativeOnMouseButtonDown(const FGeometry& InGeometry,
	                                       const FPointerEvent& InMouseEvent) override;

	// ---- 开关 ----
	void SetOrbitVisible(bool bVisible);
	bool IsOrbitOpen() const { return bOpen; }
	void ToggleOrbit();

	// ---- 面板 / 选择 ----
	void SetLaunchPanelVisible(bool bVisible);
	bool IsLaunchPanelVisible() const { return bLaunchPanel; }
	void SelectNode(int32 NodeId);
	int32 GetSelectedNode() const { return SelectedNode; }

	// ---- 验收/日志（无头也能读）----
	void RefreshModel();
	int32 GetLastNodeCount() const { return static_cast<int32>(Model.Nodes.size()); }
	int32 GetLastLinkCount() const { return static_cast<int32>(Model.LinkCount); }
	int32 GetLastFlightCount() const { return static_cast<int32>(Model.Flights.size()); }
	const FString& GetLastStatusLine() const { return StatusLine; }
	FString BuildLogLines() const;
	int32 HitTestNode(const FVector2D& LocalPosition) const;

private:
	void RebuildLines();
	void UpdateStatusLine();
	void ComputeNodePositions(const FVector2D& LocalSize) const;

	World::Space::SpaceHudModel Model;
	TArray<FOrbitHudLine> NodeLines;
	TArray<FOrbitHudLine> FlightLines;
	TArray<FOrbitHudLine> DetailLines;
	TArray<FOrbitHudLine> LaunchLines;
	mutable TArray<FVector2D> NodePositions;
	mutable FVector2D CachedLocalSize = FVector2D::ZeroVector;
	int32 SelectedNode = INDEX_NONE;
	FString StatusLine;
	bool bOpen = false;
	bool bLaunchPanel = false;
};
