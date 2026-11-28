// world - S27 H 键位帮助浮层。
//
// 游戏 HUD 不再显示任何键位；键位集中到两处：
//   1. 本浮层（H 开关，Esc/点击关闭）—— 分组网格，只读；
//   2. 设置 → 控制页（同一份 FactoryKeys 数据源）。
//
// 视觉沿用 S27「科幻实用主义」：深色半透明底 + 1 px 细线框 + 角落标记 + 青色强调；
// 每个按键是 1 px 线框的「键帽」，右侧是作用，列宽固定对齐。
// 由 AFactoryPlayerController 创建并 AddToViewport(20)，因此可以盖在暂停菜单(10)之上。
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"

#include "FactoryHelpWidget.generated.h"

class UBorder;
class UCanvasPanel;
class UFactorySciFiFrame;
class UHorizontalBox;
class USizeBox;
class UTextBlock;
class UVerticalBox;

UCLASS()
class FACTORYGAME_API UFactoryHelpWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeOnInitialized() override;
	virtual void NativeConstruct() override;
	virtual FReply NativeOnMouseButtonDown(const FGeometry& InGeometry,
	                                       const FPointerEvent& InMouseEvent) override;

	/** 打开/关闭浮层（不负责输入模式，AFactoryPlayerController 统一 SyncInputMode）。 */
	void SetOpen(bool bInOpen);
	bool IsOpen() const { return bOpen; }
	void Toggle() { SetOpen(!bOpen); }

	/** 无 PlayerContext 的世界（-run=SelfCheck）不会跑 NativeOnInitialized，显式建树。 */
	void EnsureLayout();

	/** 只读查询：分组数 / 键位行数（selfcheck 与截图日志证据）。 */
	int32 GetGroupCount() const;
	int32 GetKeyRowCount() const;
	FString GetLayoutLine() const;

	/** 每组一列；返回列数（布局日志）。 */
	int32 GetColumnCount() const { return ColumnCount; }

protected:
	void BuildLayout();
	void AddGroupColumn(class UHorizontalBox* Row, int32 GroupIndex);
	void AddKeyRow(class UVerticalBox* Column, const FString& Key, const FString& Action, int32 RowIndex);
	class AFactoryPlayerController* GetFactoryPC() const;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> Backdrop;

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> RootCanvas;

	UPROPERTY(Transient)
	TObjectPtr<UFactorySciFiFrame> Frame;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> FooterText;

	int32 ColumnCount = 0;
	int32 RowSerial = 0;
	bool bLayoutBuilt = false;
	bool bOpen = false;
};
