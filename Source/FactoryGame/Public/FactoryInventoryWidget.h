// world - S25 戴森球式物品栏（Tab）：8×5 背包 + 10 格快捷栏。
//
// 模仿《戴森球计划》的物品栏逻辑：
//   - 固定格子网格（背包 40 = 8×5，快捷栏 10），格子只显示图标 + 数量；
//   - 左键拖拽拿起/放下（空格放入、同物品合并、不同物品交换）；
//   - 右键拆半（光标空 → 拿一半；光标有货 → 放一半）；
//   - Shift+左键在快捷栏与背包之间快速移动；
//   - 双击建筑 = 装备为当前建造物（材料/科技 = 选中并提示）；
//   - 数字键 1–0 选快捷栏（由 AFactoryPlayerController 绑定，面板同步高亮）；
//   - 排序按钮（类型→名称→数量，合并同类堆）+ 分类标签（全部/材料/建筑/工具/科技）；
//   - 悬停 tooltip（名称/类别/描述/数量/堆叠上限），拖拽时显示跟随光标的堆。
//
// 面板只做「显示 + 把鼠标事件翻成 FInventory 操作」；所有物品语义在引擎无关的
// FInventory 里，因此 -nullrhi 下的 S7 自测仍能验证同一套规则。
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"

#include "FactoryGame/Core/S7/Inventory.h"
#include "FactoryUIEffects.h"

#include "FactoryInventoryWidget.generated.h"

class UBorder;
class UCanvasPanel;
class UFactorySlotWidget;
class UHorizontalBox;
class UImage;
class UOverlay;
class UTextBlock;
class UVerticalBox;
class UTexture2D;
struct FPointerEvent;

UCLASS()
class FACTORYGAME_API UFactoryInventoryWidget : public UUserWidget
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

	/** 按 FInventory + 建造系统的选择刷新 50 个格子与标签/光标行。 */
	UFUNCTION(BlueprintCallable, Category = "World|Inventory")
	void RefreshAll();

	// ---- 槽位回调（UFactorySlotWidget 调用）----

	void HandleSlotMouseDown(int32 SlotIndex, const FPointerEvent& MouseEvent);
	void HandleSlotMouseUp(int32 SlotIndex);
	bool CanStartDrag() const;
	void OnDragStarted();
	bool HandleSlotDrop(int32 TargetSlot);

	/** 面板层交互语义（无 Slate 的自动化也走这里）。 */
	void HandleSlotClick(int32 SlotIndex, bool bRightClick, bool bShift, bool bCtrl);
	void HandleSlotDoubleClick(int32 SlotIndex);
	void HandleSlotHover(int32 SlotIndex, bool bHovered);

	/** 快捷栏选中格（数字键 1..0 切建造物时同步高亮）。 */
	void SetSelectedHotbar(int32 SlotIndex);
	int32 GetSelectedHotbar() const { return SelectedHotbar; }

	// ---- S25 排序 / 分类 / 自动化查询 ----

	void SetCategoryFilter(World::Game::FInvFilter InFilter);
	World::Game::FInvFilter GetCategoryFilter() const { return CategoryFilter; }
	/** 排序背包 40 格（快捷栏不动），刷新面板并记录一行动作日志。 */
	void SortBackpack();

	/** 当前分类标签下可见（未被筛掉）的背包堆数。 */
	int32 GetVisibleStackCount() const;
	/** 槽位是否被当前分类标签筛掉（非空且不匹配）。 */
	bool IsSlotFilteredOut(int32 SlotIndex) const;
	/** 自动化：拾起 FromSlot 整叠 → 放到 ToSlot（拖拽的同一模型路径）。 */
	bool SimulateDrag(int32 FromSlot, int32 ToSlot);

	/** 只读文本（日志/验收）。 */
	const FString& GetLastActionText() const { return LastActionText; }
	const FString& GetTooltipLine() const { return LastTooltipText; }
	const FString& GetCursorText() const { return LastCursorText; }
	const FString& GetFilterLine() const { return LastFilterText; }
	FString GetStatusLine() const;

	// ---- 无头验收用的只读查询 ----
	int32 GetSlotWidgetCount() const { return SlotWidgets.Num(); }
	UFactorySlotWidget* GetSlotWidget(int32 SlotIndex) const;
	UTexture2D* GetItemIcon(std::uint16_t ItemId) const;

	/** 面板打开时截获鼠标；关闭时完全不参与命中测试。 */
	void SetPanelVisible(bool bVisible);

	bool IsPanelVisible() const { return bPanelVisible; }

protected:
	void BuildLayout();
	void BuildTabs(class UVerticalBox* Parent);
	void BuildGrid(class UVerticalBox* Parent);
	void BuildHotbar(class UVerticalBox* Parent);
	void BuildFloatingLayer(class UOverlay* Parent);

	void RefreshCursorText();
	void RefreshFilterLine();
	void RefreshTooltip();
	void RefreshDragCard();
	void SetAction(const FString& Text);
	void UpdateTabVisuals();

	// ---- S51 打开特效（boot-in / 标题故障）----
	/** BuildLayout 末尾：绑定 boot-in 根控件与标题故障源，并打开常态故障。 */
	void BindOpenFx();
	/** 打开入口（内容刷新之后）：播 boot-in + 触发标题故障 + 重扫一条线。 */
	void PlayOpenFx();
	/** NativeTick：推进 boot-in / 标题故障 / 像素揭开计时。 */
	void TickOpenFx(float InDeltaTime);
	/** 关闭入口：立即收尾，下次打开不会从半透明或半条线开始。 */
	void StopOpenFx();

	World::Game::FInventory* GetInventory() const;
	UFactorySlotWidget* MakeSlot(int32 SlotIndex, bool bHotbar);
	UFactorySlotWidget* MakeGridSlot(class UHorizontalBox* Parent, int32 SlotIndex);
	UFactorySlotWidget* MakeHotbarSlot(class UHorizontalBox* Parent, int32 SlotIndex);
	UTextBlock* MakeLabel(const TCHAR* Name, int32 FontSize, const FLinearColor& Color);

	virtual FReply NativeOnMouseButtonDown(const FGeometry& InGeometry,
	                                       const FPointerEvent& InMouseEvent) override;
	virtual FReply NativeOnMouseMove(const FGeometry& InGeometry,
	                                 const FPointerEvent& InMouseEvent) override;
	virtual FReply NativeOnMouseButtonUp(const FGeometry& InGeometry,
	                                     const FPointerEvent& InMouseEvent) override;

	UPROPERTY(Transient)
	TObjectPtr<UOverlay> RootOverlay;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> PanelBorder;

	UPROPERTY(Transient)
	TObjectPtr<UVerticalBox> RootBox;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> TitleText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> CapacityText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> CursorText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> FilterText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> ActionText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> HintText;

	UPROPERTY(Transient)
	TObjectPtr<UHorizontalBox> TabsRow;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UBorder>> TabBorders;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextBlock>> TabTexts;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> SortButton;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> SortText;

	UPROPERTY(Transient)
	TObjectPtr<UVerticalBox> GridBox;

	UPROPERTY(Transient)
	TObjectPtr<UHorizontalBox> HotbarRow;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UFactorySlotWidget>> SlotWidgets;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> FloatingCanvas;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> TooltipBorder;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> TooltipTitle;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> TooltipBody;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> DragCard;

	UPROPERTY(Transient)
	TObjectPtr<UImage> DragIcon;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> DragText;

	World::Game::FInvFilter CategoryFilter = World::Game::FInvFilter::All;
	FString LastActionText;
	FString LastTooltipText;
	FString LastCursorText;
	FString LastFilterText;
	int32 SelectedHotbar = 0;
	int32 HoveredSlot = INDEX_NONE;
	/** 左键拿起时的源格；拖拽放到不同物品格时用来完成「干净交换」。 */
	int32 DragSourceSlot = INDEX_NONE;
	double LastLeftClickSeconds = -100.0;
	int32 LastLeftClickSlot = INDEX_NONE;
	bool bPanelVisible = false;
	bool bLayoutBuilt = false;

	// ---- S51 打开特效状态（纯表现层，不参与反射/存档）----
	/** 打开时对面板外框做淡入 + 轻微上移（只动 RenderOpacity/Translation）。 */
	FFactoryUIBootIn BootIn;
	/** 标题故障（字符替换 + 阴影色散）；Bind 到 TitleText。 */
	FFactoryUIGlitchText TitleGlitch;
	/** 标题扫描线已移除；像素揭开仍按 0.42s 计时（<0 = 未播放）。 */
	float PixelRevealElapsed = -1.0f;

	// ---- 清单第 6 项：窗口自由拖动（按住面板空白处拖动）----
	bool bDraggingPanel = false;
	FVector2D DragStartMouse = FVector2D::ZeroVector;
	FVector2D DragStartSlotPos = FVector2D::ZeroVector;
};
