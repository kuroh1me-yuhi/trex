// S51i：主菜单背景 —— 图形写实层（纯 Slate 自绘，不依赖贴图资产，不含文字）。
//
// 组成（设计坐标 1920×1080）：
//   - 竖向渐变的深群青底（近黑），不再透出 3D 世界；
//   - 点阵半色调：靠近荧光绿团块处的点更大更亮，每 11 个点混入一个荧光绿点，并随时间闪烁；
//   - 像素圆环：荧光绿（3 亮 2 灭，逐格旋转）+ 白色点线环（反向转，低透明度）；
//   - 克莱因蓝大圆 + 群青内圆：不规则圆形，边缘随时间缓慢起伏；
//   - 荧光绿像素团块、黄色圆点、群青小团点缀；
//   - 顶行 / 底行超大粗体英文快速流动（透明度很低，藏在圆环与色块之下）。
// 整层是一个控件，放在主菜单画布最底（ZOrder 0）；标题与按钮压在它上面。
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Fonts/SlateFontInfo.h"
#include "Layout/Geometry.h"
#include "Rendering/DrawElements.h"
#include "FactoryMenuBackdropWidget.generated.h"

namespace FactoryMenuBackdrop
{
	/** 像素形状的一段水平实心 run（设计坐标）。 */
	struct FPixelRun
	{
		float X0 = 0.0f;
		float X1 = 0.0f;
	};

	/** 一行像素：顶边 Y + 若干 run。 */
	struct FPixelRow
	{
		float Y = 0.0f;
		TArray<FPixelRun> Runs;
	};

	/** 像素圆（不规则圆）的缓存：按时间重算（约 8 Hz）；Morph=0 即正圆。 */
	struct FPixelBlob
	{
		FVector2D Center = FVector2D::ZeroVector;
		float Radius = 1.0f;
		float Cell = 6.0f;
		float Morph = 0.0f;
		float Speed = 0.0f;
		float Seed = 0.0f;
		double BuiltAt = -1.0;
		TArray<FPixelRow> Rows;
	};
}

UCLASS()
class FACTORYGAME_API UFactoryMenuBackdropWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 在 Outer 下创建（与 UFactoryUIEffectLayer::Create 同一套路：自带 WidgetTree + 透明根画布）。 */
	static UFactoryMenuBackdropWidget* Create(UObject* Outer, const TCHAR* Name = TEXT("MenuBackdropFx"));

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
	                          const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
	                          int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;

private:
	double StartTime = 0.0;

	mutable FactoryMenuBackdrop::FPixelBlob KleinBlob;
	mutable FactoryMenuBackdrop::FPixelBlob InnerBlob;
	mutable FactoryMenuBackdrop::FPixelBlob UltramarineBlob;
	mutable FactoryMenuBackdrop::FPixelBlob LimeBlob;
	mutable FactoryMenuBackdrop::FPixelBlob YellowDot;
	mutable FactoryMenuBackdrop::FPixelBlob YellowDotSmall;

	mutable FSlateFontInfo TickerFontA;
	mutable FSlateFontInfo TickerFontB;
};
