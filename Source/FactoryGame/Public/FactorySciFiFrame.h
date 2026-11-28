// world - S27「科幻实用主义」共用科幻框控件。
//
// 所有 HUD 卡 / 帮助页 / 设置面板 / 物品栏标题区都复用这一个小部件，禁止逐面板手写边框：
//   - 深色半透明底（FactoryUI::ColorPanelFill）；
//   - 1 px 细线框（FactoryUI::FrameLineThickness），无大圆角、无发光描边；
//   - 4 个角落标记（L 形 1 px 线），颜色 = 强调色（默认青色，警告可用琥珀）；
//   - 可选标题行（小字、窄体数字/等宽风格），内容区是一个 UVerticalBox。
//
// 用法（C++）：
//   UFactorySciFiFrame* Frame = UFactorySciFiFrame::Create(UWorld*, TEXT("StatusFrame"), Accent);
//   Canvas->AddChildToCanvas(Frame);            // 或者挂到 overlay
//   Frame->SetTitle(TEXT("工厂 · PLANT"));
//   Frame->GetContentBox()->AddChildToVerticalBox(...);
//
// 注意：UUserWidget 的 WidgetTree 必须在 NativeOnInitialized 里建（与 HUD/背包/科技树一致），
// 所以本控件只通过 CreateWidget 创建；不要在别的 WidgetTree 里 ConstructWidget 后直接使用。
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"

#include "FactorySciFiFrame.generated.h"

class UBorder;
class UCanvasPanel;
class UHorizontalBox;
class UTextBlock;
class UVerticalBox;
class UWidgetTree;

UCLASS()
class FACTORYGAME_API UFactorySciFiFrame : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeOnInitialized() override;
	virtual void NativeConstruct() override;

	/**
	 * 创建并初始化一个科幻框（Outer 一般是宿主 UUserWidget；不 AddToViewport，
	 * 由调用方挂进自己的 Canvas）。不用 CreateWidget/UWorld 是为了在
	 * `-run=SelfCheck` 的无 Slate/无 Player 世界里也能建出真实控件（S21 预检用）。
	 */
	static UFactorySciFiFrame* Create(UObject* Outer, const TCHAR* Name,
	                                  const FLinearColor& Accent = FLinearColor(0.10f, 0.80f, 0.95f, 1.0f));

	/** 内容区（调用方往里加行）。 */
	UVerticalBox* GetContentBox() const { return ContentBox; }

	/** 可选标题（小字 + 上下细线）；传空串折叠标题行。 */
	void SetTitle(const FString& Title, int32 FontSize = 11);
	UTextBlock* GetTitleText() const { return TitleText; }

	/** 强调色（边框 + 角落标记 + 标题）；琥珀可用于警告/选中。 */
	void SetAccentColor(const FLinearColor& Accent);
	FLinearColor GetAccentColor() const { return AccentColor; }

	/** 内边距（默认 10,7）。 */
	void SetContentPadding(const FMargin& Padding);

	/** 是否画角落标记（默认画；迷你格子可关）。 */
	void SetCornerMarksVisible(bool bVisible);
	bool AreCornerMarksVisible() const { return bCornerMarksVisible; }

	/** 1 px 细线框颜色（默认 FactoryUI::ColorPanelEdge）。 */
	void SetEdgeColor(const FLinearColor& Color);

	/** 底色（默认 FactoryUI::ColorPanelFill）。 */
	void SetFillColor(const FLinearColor& Color);

	/** 外层给一个固定宽/高（auto-size 时不需要）。 */
	void SetFrameSizeOverride(float Width, float Height);

	/** S27 共用：往一个已有 Canvas 画 4 个角落标记（物品栏/科技树这类不整体换框的面板复用）。 */
	static void AddCornerMarksToCanvas(UWidgetTree* Tree, UCanvasPanel* Canvas,
	                                   const FLinearColor& Accent, float Length = 9.0f,
	                                   const TCHAR* NamePrefix = TEXT("CornerMark"));

	/** S27 共用：在 Canvas 的某个绝对矩形（面板）四角画 1 px L 形标记。 */
	static void AddCornerMarksAtRect(UWidgetTree* Tree, UCanvasPanel* Canvas, const FVector2D& Position,
	                                 const FVector2D& Size, const FLinearColor& Accent,
	                                 float Length = 9.0f, const TCHAR* NamePrefix = TEXT("RectCorner"));

protected:
	void BuildFrame();
	void RebuildCorners();

	UPROPERTY(Transient)
	TObjectPtr<UCanvasPanel> RootCanvas;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> EdgeBorder;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> FillBorder;

	UPROPERTY(Transient)
	TObjectPtr<UVerticalBox> RootBox;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> TitleText;

	UPROPERTY(Transient)
	TObjectPtr<UBorder> TitlePlate;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UBorder>> CornerBorders;

	UPROPERTY(Transient)
	TArray<TObjectPtr<class UCanvasPanelSlot>> CornerSlots;

	UPROPERTY(Transient)
	TObjectPtr<UVerticalBox> ContentBox;

	FLinearColor AccentColor = FLinearColor(0.10f, 0.80f, 0.95f, 1.0f);
	FLinearColor EdgeColor = FLinearColor(0.34f, 0.40f, 0.46f, 0.80f);
	FLinearColor FillColor = FLinearColor(0.006f, 0.010f, 0.014f, 0.96f);
	FMargin ContentPadding = FMargin(10.0f, 7.0f);
	float CornerLength = 9.0f;
	bool bCornerMarksVisible = true;
	bool bLayoutBuilt = false;
};
