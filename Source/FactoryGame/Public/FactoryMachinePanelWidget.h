// world - S10.2 机器面板（G / 点击机器）：配方选择、输入/输出缓冲、停机原因、电力状态。
//
// 数据只读 S3 快照（SimWorld::FindMachine + Machine 的 Status/SupplyPercent/
// Progress/Input/Output/Storage）与 S8 战斗数据（炮塔开火次数）；
// 改配方走 S7 的 FBuildSystem::SetRecipeAt（S8 的科技门仍然生效）。
//
// 面板是半透明卡片，点击配方行切换；无头测试用 HandleClickAtScreenPosition
// 走与鼠标相同的命中路径。G / Esc 关闭。
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "FactoryUIEffects.h"

#include "FactoryMachinePanelWidget.generated.h"

class UBorder;
class UFactoryHUDWidget;
class UProgressBar;
class USizeBox;
class UTextBlock;
class UVerticalBox;

namespace World::Sim
{
struct Machine;
class SimWorld;
}

UCLASS()
class FACTORYGAME_API UFactoryMachinePanelWidget : public UUserWidget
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
	virtual FReply NativeOnMouseButtonUp(const FGeometry& InGeometry,
	                                     const FPointerEvent& InMouseEvent) override;

	void SetOwnerHud(UFactoryHUDWidget* InOwnerHud) { OwnerHud = InOwnerHud; }

	/** 打开指定机器（EntityId）；机器不存在返回 false。 */
	bool OpenForMachine(std::uint32_t EntityId);
	bool OpenForTile(std::int32_t X, std::int32_t Y);

	void ClosePanel();
	bool IsPanelOpen() const { return bPanelOpen; }

	/** 面板当前显示的是机器接口（MachinePort 管道端点，不是机器）时，显示流量/缓冲。 */
	bool IsPipeMode() const { return bPipeMode; }
	std::int32_t GetPipeTileX() const { return PipeTileX; }
	std::int32_t GetPipeTileY() const { return PipeTileY; }

	void RefreshFromSimulation();

	/** 点击配方行（鼠标路径与无头验收共用）。 */
	bool HandleClickAtScreenPosition(const FVector2D& ScreenPosition);

	FVector2D GetRecipeRowCenter(int32 RowIndex) const;

	// ---- 无头验收 / 截图只读查询 ----
	std::uint32_t GetMachineId() const { return MachineId; }
	int32 GetRecipeRowCount() const { return RecipeIds.Num(); }
	const FString& GetTitleLine() const { return LastTitleLine; }
	const FString& GetStatusLine() const { return LastStatusLine; }
	const FString& GetPowerLine() const { return LastPowerLine; }
	const FString& GetBufferLine() const { return LastBufferLine; }
	const FString& GetRecipeLine() const { return LastRecipeLine; }
	const FString& GetLastActionText() const { return LastActionText; }
	FString GetRecipeRowText(int32 RowIndex) const;

protected:
	void BuildLayout();
	void BuildRecipeRow(int32 RowIndex);
	void EnsureRecipeRowCount(int32 Count);
	void UpdateRecipeRowStyles();
	void RefreshRecipeRows(const World::Sim::Machine& Machine, const World::Sim::SimWorld& World);
	/** 机器接口面板（MachinePort 端点的流量/缓冲/上下游）。 */
	void RefreshPipePanel(const World::Sim::SimWorld& World);
	void SetPanelVisible(bool bVisible);
	bool SelectRecipeRow(int32 RowIndex);
	void SetActionText(const FString& Text);
	/** R7：矿种是否已「取样分析」确认（采矿机已产出该矿，或玩家背包里已有）。 */
	bool IsMinerOreIdentified(const World::Sim::Machine& Machine) const;

	// ---- S51 打开特效（boot-in / 标题故障）----
	/** BuildLayout 末尾：绑定 boot-in 根控件与标题故障源，并打开常态故障。 */
	void BindOpenFx();
	/** 打开入口（内容刷新之后）：播 boot-in + 触发标题故障 + 重扫一条线。 */
	void PlayOpenFx();
	/** NativeTick：推进 boot-in / 标题故障 / 像素揭开计时。 */
	void TickOpenFx(float InDeltaTime);
	/** 关闭入口：立即收尾，下次打开不会从半透明或半条线开始。 */
	void StopOpenFx();

	UPROPERTY(Transient)
	TObjectPtr<UBorder> RootBorder;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> TitleText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> StatusText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> HintText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> PowerText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> ProgressText;

	UPROPERTY(Transient)
	TObjectPtr<UProgressBar> ProgressBar;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> RecipeHeaderText;

	UPROPERTY(Transient)
	TObjectPtr<UVerticalBox> RecipeBox;

	UPROPERTY(Transient)
	TArray<TObjectPtr<USizeBox>> RecipeRowBoxes;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UBorder>> RecipeRowBorders;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextBlock>> RecipeRowTexts;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> InputText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> OutputText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> FooterText;

	TArray<std::uint16_t> RecipeIds;
	TArray<bool> RecipeUnlocked;

	TObjectPtr<UFactoryHUDWidget> OwnerHud;

	FString LastTitleLine;
	FString LastStatusLine;
	FString LastPowerLine;
	FString LastBufferLine;
	FString LastRecipeLine;
	FString LastActionText;

	std::uint32_t MachineId = 0xFFFFFFFFu;
	std::uint16_t CurrentRecipeId = 0xFFFFu;
	/** 机器接口面板模式（仅点击 MachinePort 管道端点打开；显示流量而不是配方）。 */
	bool bPipeMode = false;
	std::int32_t PipeTileX = 0;
	std::int32_t PipeTileY = 0;
	int32 HoveredRow = -1;
	float RefreshAccumulator = 0.0f;
	bool bPanelOpen = false;
	bool bLayoutBuilt = false;

	// ---- S51 打开特效状态（纯表现层，不参与反射/存档）----
	/** 打开时对面板外框做淡入 + 轻微上移（只动 RenderOpacity/Translation）。 */
	FFactoryUIBootIn BootIn;
	/** 标题故障；Bind 到 TitleText（标题文本由 RefreshFromSimulation 每 0.2s 刷新）。 */
	FFactoryUIGlitchText TitleGlitch;
	/** 标题扫描线已移除；像素揭开仍按 0.42s 计时（<0 = 未播放）。 */
	float PixelRevealElapsed = -1.0f;

	// ---- 清单第 6 项：窗口自由拖动（按住面板空白处拖动）----
	bool bDraggingPanel = false;
	FVector2D DragStartMouse = FVector2D::ZeroVector;
	FVector2D DragStartSlotPos = FVector2D::ZeroVector;
};
