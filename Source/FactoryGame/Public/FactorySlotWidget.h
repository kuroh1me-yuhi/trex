// world - S25 戴森球式物品格控件（背包 40 格 + 快捷栏 10 格共用）。
//
// 视觉：深色方格 + 细边框；物品图标居中、数量右下角、快捷栏序号左上角；
//       空/筛选隐藏=暗底；悬停=亮框；选中（快捷栏当前格）=青色框。
// 交互（语义在 FInventory / UFactoryInventoryWidget 里）：
//   左键  = 拿起整格 / 放下（同物品合并、不同物品交换）
//   右键  = 拿一半 / 放一半
//   Shift+左键 = 在快捷栏与背包之间快速移动
//   拖拽  = 按下拿起 → 拖到目标格 → 松开放下
//   双击  = 面板层用时间窗识别（见 UFactoryInventoryWidget::HandleSlotMouseDown）
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"

#include "FactorySlotWidget.generated.h"

class UBorder;
class UFactoryInventoryWidget;
class UImage;
class USizeBox;
class UTextBlock;

UCLASS()
class FACTORYGAME_API UFactorySlotWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 绑定槽位与所属面板（面板在 NativeOnInitialized 之后调用）。 */
	void SetupSlot(int32 InSlotIndex, UFactoryInventoryWidget* InOwner, bool bInHotbar);

	int32 GetSlotIndex() const { return SlotIndex; }
	bool IsHotbarSlot() const { return bHotbar; }
	bool IsVisualEmpty() const { return bEmpty; }

	/**
	 * 刷新显示。
	 * @param ItemId    物品 id（用于图标）
	 * @param ItemName  物品中文名（缺失图标时用首字作占位）
	 * @param Count     堆叠数量
	 * @param bSelected 快捷栏选中
	 * @param bInEmpty  真空槽
	 * @param bFiltered 被分类标签筛掉（显示为暗底、不显示图标）
	 */
	void RefreshVisual(std::uint16_t ItemId, const FString& ItemName, int32 Count, bool bSelected,
	                   bool bInEmpty, bool bFiltered);

	void SetHovered(bool bHovered);

	// ---- 鼠标/拖拽（转发给面板）----
	virtual FReply NativeOnMouseButtonDown(const FGeometry& InGeometry,
	                                       const FPointerEvent& InMouseEvent) override;
	virtual FReply NativeOnMouseButtonUp(const FGeometry& InGeometry,
	                                     const FPointerEvent& InMouseEvent) override;
	virtual FReply NativeOnMouseButtonDoubleClick(const FGeometry& InGeometry,
	                                              const FPointerEvent& InMouseEvent) override;
	virtual void NativeOnMouseEnter(const FGeometry& InGeometry,
	                                const FPointerEvent& InMouseEvent) override;
	virtual void NativeOnMouseLeave(const FPointerEvent& InMouseEvent) override;
	virtual void NativeOnDragDetected(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent,
	                                  UDragDropOperation*& OutOperation) override;
	virtual bool NativeOnDrop(const FGeometry& InGeometry, const FDragDropEvent& InDragDropEvent,
	                          UDragDropOperation* InOperation) override;

protected:
	virtual void NativeOnInitialized() override;

	void BuildLayout();
	void UpdateFrame();

	UPROPERTY(Transient)
	TObjectPtr<USizeBox> RootSize;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> FrameBorder;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> FillBorder;

	UPROPERTY(Transient)
	TObjectPtr<UImage> IconImage;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> GlyphText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> CountText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> KeyText;

	TObjectPtr<UFactoryInventoryWidget> OwnerPanel;

	int32 SlotIndex = INDEX_NONE;
	bool bHotbar = false;
	bool bSelected = false;
	bool bEmpty = true;
	bool bFiltered = false;
	bool bHovered = false;
	bool bLayoutBuilt = false;
};
