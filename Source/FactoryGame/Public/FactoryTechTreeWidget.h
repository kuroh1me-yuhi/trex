// world - S10.2 科技树面板（N 开关）：三条路线 DAG、节点四态、点击研究。
//
// 数据全部来自 S1 的 TechDef + S8 的 TechSlice：
//   - S11 起**展示 tech.json 的全部节点**（50 个），不再写死 13 个；
//   - 列 = 该路线内出现过的全局深度（按升序压缩成 0..n-1 列），行 = 同列内按 Id 顺序；
//   - 前置关系用 TechDef::Prerequisites 画连线（正交折线，UBorder 2px）；
//   - 状态：已解锁（绿）/ 可研究（青）/ 研究中（黄）/ 锁定（灰）；
//   - 点击节点调用 USimSubsystem::StartResearchByKey（S8 的唯一研究入口）。
//
// 面板是全屏 Canvas 绝对布局，按 1920×1080 设计；UMG 的 DPI 缩放会整体缩放。
// 鼠标命中在 NativeOnMouseButtonDown 里按节点缓存几何做，节点本身不接收输入，
// 这样无头测试也能用 HandleClickAtScreenPosition 走同一条“点击→研究”路径。
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "FactoryUIEffects.h"

#include "FactoryTechTreeWidget.generated.h"

class UBorder;
class UCanvasPanel;
class UFactoryHUDWidget;
class UFactoryTechTreeWidget;
class UTextBlock;

UENUM()
enum class EFactoryTechNodeState : uint8
{
	Unlocked = 0,
	Available = 1,
	Researching = 2,
	Locked = 3,
};

/** 单个科技节点卡片（可独立刷新三态）。 */
UCLASS()
class FACTORYGAME_API UFactoryTechNodeWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	void SetupNode(std::uint16_t InTechId, const FString& InKey, bool bInStarter);
	void ApplyState(EFactoryTechNodeState InState, const FString& InTitle, const FString& InInfo,
	                const FString& InStateLabel);
	void SetHovered(bool bInHovered);

	std::uint16_t GetTechId() const { return TechId; }
	const FString& GetKey() const { return Key; }
	bool IsStarter() const { return bStarter; }
	EFactoryTechNodeState GetState() const { return State; }
	/** 卡片上的第二行（明细）：悬停/截图日志用，不上屏。 */
	const FString& GetInfoLine() const { return InfoLine; }

protected:
	virtual void NativeOnInitialized() override;
	void BuildLayout();
	void UpdateColors();

	UPROPERTY(Transient)
	TObjectPtr<UBorder> OuterBorder;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> InnerBorder;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> TitleText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> InfoText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> StateText;

	std::uint16_t TechId = 0;
	FString Key;
	FString InfoLine;
	bool bStarter = false;
	bool bHovered = false;
	bool bLayoutBuilt = false;
	EFactoryTechNodeState State = EFactoryTechNodeState::Locked;
};

/** 全屏科技树面板。 */
UCLASS()
class FACTORYGAME_API UFactoryTechTreeWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeOnInitialized() override;
	virtual void NativeConstruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

	/** S51：标题扫描线已移除；面板像素揭开仍在 Slate 层自绘（不新增控件、不改槽位与布局）。 */
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
	                          const FSlateRect& MyCullingRect,
	                          FSlateWindowElementList& OutDrawElements, int32 LayerId,
	                          const FWidgetStyle& InWidgetStyle,
	                          bool bParentEnabled) const override;

	virtual FReply NativeOnMouseButtonDown(const FGeometry& InGeometry,
	                                       const FPointerEvent& InMouseEvent) override;
	virtual FReply NativeOnMouseMove(const FGeometry& InGeometry,
	                                 const FPointerEvent& InMouseEvent) override;
	virtual void NativeOnMouseLeave(const FPointerEvent& InMouseEvent) override;

	void SetOwnerHud(UFactoryHUDWidget* InOwnerHud) { OwnerHud = InOwnerHud; }

	bool IsOpen() const { return bOpen; }
	void SetOpen(bool bInOpen);
	void RefreshFromSimulation();

	/** 点击→研究（面板鼠标路径与无头验收共用）。 */
	bool HandleClickAtScreenPosition(const FVector2D& ScreenPosition);

	/** 按科技 key 直接研究（控制台/自测用；仍走 S8 接口）。 */
	bool TryStartResearchByKey(const FString& Key, FString& OutMessage);

	/** 节点在屏幕上的中心（截图/自测点击用）。 */
	FVector2D GetNodeScreenCenter(const FString& Key) const;

	int32 GetNodeCount() const { return NodeMetas.Num(); }
	int32 CountNodesOfState(EFactoryTechNodeState InState) const;
	FString GetNodeStateLabel(const FString& Key) const;
	FString GetNodeInfoLabel(const FString& Key) const;
	UFactoryTechNodeWidget* GetNodeWidget(const FString& Key) const;

	const FString& GetLastActionText() const { return LastActionText; }
	const FString& GetInfoLine() const { return LastInfoLine; }
	FString GetHeaderLine() const;
	int32 GetHoveredIndex() const { return HoveredIndex; }

protected:
	void BuildLayout();
	void BuildNodeGeometry();
	void BuildEdges();
	void RefreshNodeVisuals();
	void RefreshHeader();

	// ---- S51 打开特效（boot-in / 标题故障）----
	/** BuildLayout 末尾：绑定 boot-in 根控件与标题故障源，并打开常态故障。 */
	void BindOpenFx();
	/** 打开入口（SetOpen 刷新之后）：播 boot-in + 触发标题故障 + 重扫一条线。 */
	void PlayOpenFx();
	/** NativeTick：推进 boot-in / 标题故障 / 像素揭开计时。 */
	void TickOpenFx(float InDeltaTime);
	/** 关闭入口：立即收尾，下次打开不会从半透明或半条线开始。 */
	void StopOpenFx();
	bool TryStartResearch(std::uint16_t TechId, FString& OutMessage);
	void SetInfoLine(const FString& Text);
	void UpdateHoveredNode(const FVector2D& ScreenPosition);
	int32 FindMetaIndexByKey(const FString& Key) const;
	int32 FindNodeIndexAt(const FVector2D& ScreenPosition) const;

	/** S11：按科技表算 路线/列/行（列 = 该路线内全局深度的压缩序号）。 */
	void BuildNodeMetas();

	struct FTechNodeMeta
	{
		FString Key;
		std::uint16_t TechId = 0;
		int32 Route = 0;
		int32 Depth = 0;
		float Row = 0.0f;
		bool bStarter = false;
	};

	UPROPERTY(Transient)
	TObjectPtr<UBorder> RootBorder;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> NodeCanvas;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> TitleText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> SubtitleText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> PointsText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> InfoText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> HintText;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UFactoryTechNodeWidget>> NodeWidgets;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextBlock>> RouteHeaders;

	TArray<FTechNodeMeta> NodeMetas;

	TObjectPtr<UFactoryHUDWidget> OwnerHud;

	FString LastActionText;
	FString LastInfoLine;
	int32 HoveredIndex = -1;
	float RefreshAccumulator = 0.0f;
	bool bOpen = false;
	bool bLayoutBuilt = false;
	bool bGeometryBuilt = false;

	// ---- S51 打开特效状态（纯表现层，不参与反射/存档）----
	/** 打开时对全屏面板外框做淡入 + 轻微上移（只动 RenderOpacity/Translation）。 */
	FFactoryUIBootIn BootIn;
	/** 标题故障；Bind 到 TitleText（标题是静态串，RefreshHeader 不动它）。 */
	FFactoryUIGlitchText TitleGlitch;
	/** 标题扫描线已移除；像素揭开仍按 0.42s 计时（<0 = 未播放）。 */
	float PixelRevealElapsed = -1.0f;
};
