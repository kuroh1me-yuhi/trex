// S51i：主菜单背景 —— 图形写实层的自绘实现（说明见 FactoryMenuBackdropWidget.h）。
#include "FactoryMenuBackdropWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "FactoryUIEffects.h"
#include "FactoryUITheme.h"
#include "HAL/PlatformTime.h"
#include "Math/UnrealMathUtility.h"
#include "Styling/CoreStyle.h"

namespace
{
	// 设计坐标系（1920×1080）；绘制时按实际几何尺寸归一。
	constexpr float DesignW = 1920.0f;
	constexpr float DesignH = 1080.0f;
	constexpr float TwoPi = 6.2831853f;

	// 竖向渐变底：深群青 → 近黑。
	const FLinearColor NavyTop(0.010f, 0.022f, 0.082f, 1.0f);
	const FLinearColor NavyBottom(0.002f, 0.004f, 0.018f, 1.0f);

	// 快速流动的大写英文：很淡，藏在圆环与色块之间（绘制时 alpha 再乘 TickerAlpha）。
	const FLinearColor TickerLime(0.78f, 1.00f, 0.16f, 0.20f);
	const FLinearColor TickerViolet(0.56f, 0.64f, 1.00f, 0.26f);

	FLinearColor WithAlpha(const FLinearColor& C, float A)
	{
		return FLinearColor(C.R, C.G, C.B, A);
	}

	/** 一个像素块：设计坐标 → 当前几何。 */
	void PaintBox(FSlateWindowElementList& Out, uint32 Layer, const FGeometry& Geo, const FSlateBrush* Brush,
	              float X, float Y, float W, float H, const FLinearColor& Color, const FVector2D& Scale)
	{
		if (W <= 0.0f || H <= 0.0f || Color.A <= 0.0f)
		{
			return;
		}
		FSlateDrawElement::MakeBox(
		    Out, Layer,
		    Geo.ToPaintGeometry(FVector2D(W * Scale.X, H * Scale.Y),
		                        FSlateLayoutTransform(FVector2D(X * Scale.X, Y * Scale.Y))),
		    Brush, ESlateDrawEffect::None, Color);
	}

	void PaintText(FSlateWindowElementList& Out, uint32 Layer, const FGeometry& Geo, const FString& Text,
	               const FSlateFontInfo& Font, float X, float Y, float W, float H, const FLinearColor& Color,
	               const FVector2D& Scale)
	{
		FSlateDrawElement::MakeText(
		    Out, Layer,
		    Geo.ToPaintGeometry(FVector2D(W * Scale.X, H * Scale.Y),
		                        FSlateLayoutTransform(FVector2D(X * Scale.X, Y * Scale.Y))),
		    Text, Font, ESlateDrawEffect::None, Color);
	}

	/** 不规则圆：三个低频谐波叠加，边缘起伏但整体仍是圆。Morph=0 即正圆。 */
	float BlobRadiusAt(float Theta, float R, float Morph, float Phase)
	{
		const float Wobble = 0.55f * FMath::Sin(3.0f * Theta + Phase)
		                   + 0.30f * FMath::Sin(5.0f * Theta - 1.7f * Phase + 1.1f)
		                   + 0.15f * FMath::Sin(9.0f * Theta + 0.6f * Phase + 2.3f);
		return R * (1.0f + Morph * Wobble);
	}

	/** 按时间重算逐行的像素 run（缓存 0.125 s，约 8 Hz 变形）。 */
	void RefreshPixelBlob(FactoryMenuBackdrop::FPixelBlob& Blob, double Now)
	{
		if (Blob.BuiltAt >= 0.0 && Now - Blob.BuiltAt < 0.125)
		{
			return;
		}
		Blob.BuiltAt = Now;
		Blob.Rows.Reset();

		const float Cell = Blob.Cell;
		const float R = Blob.Radius;
		const float Phase = static_cast<float>(Now) * Blob.Speed + Blob.Seed;
		const int32 Steps = FMath::CeilToInt(2.0f * R / Cell);
		const float Left0 = Blob.Center.X - R;
		const float Top0 = Blob.Center.Y - R;

		for (int32 Row = 0; Row < Steps; ++Row)
		{
			const float CellY = Top0 + (static_cast<float>(Row) + 0.5f) * Cell;
			const float Dy = CellY - Blob.Center.Y;
			FactoryMenuBackdrop::FPixelRow& OutRow = Blob.Rows.AddDefaulted_GetRef();
			OutRow.Y = Top0 + static_cast<float>(Row) * Cell;

			bool bInRun = false;
			float RunX0 = 0.0f;
			for (int32 Col = 0; Col < Steps; ++Col)
			{
				const float CellX = Left0 + (static_cast<float>(Col) + 0.5f) * Cell;
				const float Dx = CellX - Blob.Center.X;
				const float Dist = FMath::Sqrt(Dx * Dx + Dy * Dy);
				const bool bInside = Dist <= BlobRadiusAt(FMath::Atan2(Dy, Dx), R, Blob.Morph, Phase);
				const float EdgeX = Left0 + static_cast<float>(Col) * Cell;
				if (bInside && !bInRun)
				{
					bInRun = true;
					RunX0 = EdgeX;
				}
				else if (!bInside && bInRun)
				{
					bInRun = false;
					FactoryMenuBackdrop::FPixelRun& Run = OutRow.Runs.AddDefaulted_GetRef();
					Run.X0 = RunX0;
					Run.X1 = EdgeX;
				}
			}
			if (bInRun)
			{
				FactoryMenuBackdrop::FPixelRun& Run = OutRow.Runs.AddDefaulted_GetRef();
				Run.X0 = RunX0;
				Run.X1 = Left0 + static_cast<float>(Steps) * Cell;
			}
		}
	}

	void PaintPixelBlob(FSlateWindowElementList& Out, uint32 Layer, const FGeometry& Geo, const FSlateBrush* Brush,
	                    const FactoryMenuBackdrop::FPixelBlob& Blob, const FLinearColor& Color, const FVector2D& Scale)
	{
		for (const FactoryMenuBackdrop::FPixelRow& Row : Blob.Rows)
		{
			for (const FactoryMenuBackdrop::FPixelRun& Run : Row.Runs)
			{
				PaintBox(Out, Layer, Geo, Brush, Run.X0, Row.Y, Run.X1 - Run.X0, Blob.Cell + 0.6f, Color, Scale);
			}
		}
	}

	/** 像素圆环：按格子画；On/Off 为一周期内亮/灭的格数；Shift 以格为单位逐格步进旋转。 */
	void PaintPixelRing(FSlateWindowElementList& Out, uint32 Layer, const FGeometry& Geo, const FSlateBrush* Brush,
	                    const FVector2D& Center, float Radius, float Cell, int32 On, int32 Off, int32 Shift,
	                    const FLinearColor& Color, const FVector2D& Scale)
	{
		const int32 Count = FMath::Max(16, FMath::FloorToInt(TwoPi * Radius / Cell));
		const int32 Period = FMath::Max(1, On + Off);
		for (int32 K = 0; K < Count; ++K)
		{
			const int32 Phase = (((K + Shift) % Period) + Period) % Period;
			if (Phase >= On)
			{
				continue;
			}
			const float Theta = TwoPi * static_cast<float>(K) / static_cast<float>(Count);
			const float PX = Center.X + Radius * FMath::Cos(Theta);
			const float PY = Center.Y + Radius * FMath::Sin(Theta);
			PaintBox(Out, Layer, Geo, Brush, PX - Cell * 0.5f, PY - Cell * 0.5f, Cell, Cell, Color, Scale);
		}
	}

	/** 粗估宽度（大写拉丁约 0.68em、空格约 0.30em）：只用于循环滚动，不做精确排版。 */
	float EstimateTickerWidth(const FString& Unit, float FontPx)
	{
		float Width = 0.0f;
		for (int32 I = 0; I < Unit.Len(); ++I)
		{
			Width += (Unit[I] == TEXT(' ')) ? 0.30f * FontPx : 0.68f * FontPx;
		}
		return Width;
	}
}

UFactoryMenuBackdropWidget* UFactoryMenuBackdropWidget::Create(UObject* Outer, const TCHAR* Name)
{
	UFactoryMenuBackdropWidget* Backdrop = NewObject<UFactoryMenuBackdropWidget>(
	    Outer != nullptr ? Outer : GetTransientPackage(), StaticClass(), FName(Name), RF_Transient);
	if (Backdrop == nullptr)
	{
		return nullptr;
	}
	if (Backdrop->WidgetTree == nullptr)
	{
		Backdrop->WidgetTree = NewObject<UWidgetTree>(Backdrop, TEXT("WidgetTree"));
	}
	Backdrop->Initialize();
	Backdrop->SetVisibility(ESlateVisibility::HitTestInvisible);
	return Backdrop;
}

void UFactoryMenuBackdropWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();

	if (WidgetTree == nullptr)
	{
		WidgetTree = NewObject<UWidgetTree>(this, TEXT("WidgetTree"));
	}
	if (WidgetTree != nullptr && WidgetTree->RootWidget == nullptr)
	{
		// 透明根画布只为让本控件有 Slate 本体；内容全在 NativePaint。
		WidgetTree->RootWidget = WidgetTree->ConstructWidget<UCanvasPanel>(
		    UCanvasPanel::StaticClass(), TEXT("BackdropRootCanvas"));
	}
	SetVisibility(ESlateVisibility::HitTestInvisible);

	StartTime = FPlatformTime::Seconds();
	TickerFontA = FactoryUI::MakeHeavyFont(232);
	TickerFontB = FactoryUI::MakeHeavyFont(150);

	// 形状参数（设计坐标）：克莱因蓝大圆在右上，荧光绿团块在右下，黄点与群青小团点缀。
	KleinBlob.Center = FVector2D(1500.0f, 360.0f);
	KleinBlob.Radius = 430.0f;
	KleinBlob.Cell = 8.0f;
	KleinBlob.Morph = 0.075f;
	KleinBlob.Speed = 0.30f;
	KleinBlob.Seed = 0.0f;

	InnerBlob.Center = FVector2D(1426.0f, 292.0f);
	InnerBlob.Radius = 236.0f;
	InnerBlob.Cell = 6.0f;
	InnerBlob.Morph = 0.12f;
	InnerBlob.Speed = -0.45f;
	InnerBlob.Seed = 1.7f;

	UltramarineBlob.Center = FVector2D(1148.0f, 764.0f);
	UltramarineBlob.Radius = 72.0f;
	UltramarineBlob.Cell = 4.0f;
	UltramarineBlob.Morph = 0.16f;
	UltramarineBlob.Speed = 0.80f;
	UltramarineBlob.Seed = 0.4f;

	LimeBlob.Center = FVector2D(1690.0f, 826.0f);
	LimeBlob.Radius = 156.0f;
	LimeBlob.Cell = 6.0f;
	LimeBlob.Morph = 0.10f;
	LimeBlob.Speed = 0.55f;
	LimeBlob.Seed = 3.1f;

	YellowDot.Center = FVector2D(1268.0f, 150.0f);
	YellowDot.Radius = 20.0f;
	YellowDot.Cell = 3.0f;
	YellowDot.Morph = 0.0f;

	YellowDotSmall.Center = FVector2D(1838.0f, 606.0f);
	YellowDotSmall.Radius = 10.0f;
	YellowDotSmall.Cell = 2.0f;
	YellowDotSmall.Morph = 0.0f;
}

void UFactoryMenuBackdropWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	// 空跑：只为让本控件进入每帧 Tick/Paint（与 UFactoryUIEffectLayer 同一套路）。
	Super::NativeTick(MyGeometry, InDeltaTime);
}

int32 UFactoryMenuBackdropWidget::NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
                                              const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
                                              int32 LayerId, const FWidgetStyle& InWidgetStyle,
                                              bool bParentEnabled) const
{
	const double Now = FPlatformTime::Seconds() - StartTime;
	const bool bFxOff = FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off;
	// 特效关闭：静态一帧（不动、文字不流动）；减少动效：整体慢到 35%。
	const float MotionScale = FactoryUI::Fx::ReduceMotion() ? 0.35f : 1.0f;
	const double Clock = bFxOff ? 0.0 : Now * MotionScale;
	const float T = static_cast<float>(Clock);
	const float TickerAlpha = bFxOff ? 0.0f : 1.0f;
	const FVector2D Scale(AllottedGeometry.GetLocalSize().X / DesignW, AllottedGeometry.GetLocalSize().Y / DesignH);
	const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
	const uint32 LBase = static_cast<uint32>(LayerId);

	// 形状缓存随时间刷新（不规则圆缓慢变形）；特效关闭时只算一次。
	RefreshPixelBlob(KleinBlob, Clock);
	RefreshPixelBlob(InnerBlob, Clock);
	RefreshPixelBlob(UltramarineBlob, Clock);
	RefreshPixelBlob(LimeBlob, Clock);
	RefreshPixelBlob(YellowDot, Clock);
	RefreshPixelBlob(YellowDotSmall, Clock);

	// L0：竖向渐变底（深群青 → 近黑）。
	constexpr int32 Bands = 16;
	for (int32 B = 0; B < Bands; ++B)
	{
		const float Tn = static_cast<float>(B) / static_cast<float>(Bands - 1);
		const FLinearColor C(FMath::Lerp(NavyTop.R, NavyBottom.R, Tn), FMath::Lerp(NavyTop.G, NavyBottom.G, Tn),
		                     FMath::Lerp(NavyTop.B, NavyBottom.B, Tn), 1.0f);
		PaintBox(OutDrawElements, LBase, AllottedGeometry, White, 0.0f,
		         DesignH * static_cast<float>(B) / static_cast<float>(Bands), DesignW,
		         DesignH / static_cast<float>(Bands) + 1.0f, C, Scale);
	}

	// L1：点阵半色调（越靠近荧光绿团块，点越大越亮；每 11 个点混入一个荧光绿点，并随时间闪烁）。
	const uint32 LHalftone = LBase + 1;
	const FVector2D HalftoneCenter = LimeBlob.Center;
	constexpr float Pitch = 18.0f;
	for (int32 Iy = 0; Iy * Pitch < 430.0f; ++Iy)
	{
		for (int32 Ix = 0; Ix * Pitch < 930.0f; ++Ix)
		{
			const float Gx = 980.0f + static_cast<float>(Ix) * Pitch;
			const float Gy = 640.0f + static_cast<float>(Iy) * Pitch;
			const float Dx = Gx - HalftoneCenter.X;
			const float Dy = Gy - HalftoneCenter.Y;
			const float D = FMath::Sqrt(Dx * Dx + Dy * Dy);
			float F = FMath::Clamp(1.0f - D / 640.0f, 0.0f, 1.0f);
			F = F * F * (0.78f + 0.22f * FMath::Sin(T * 1.8f + Gx * 0.045f + Gy * 0.031f));
			const float S = 1.5f + 5.0f * F;
			if (S < 1.6f)
			{
				continue;
			}
			const bool bLime = ((Ix + Iy) % 11) == 0;
			const FLinearColor DotColor = bLime
			    ? FLinearColor(0.78f, 1.00f, 0.16f, 0.25f + 0.55f * F)
			    : FLinearColor(1.00f, 1.00f, 1.00f, 0.10f + 0.28f * F);
			PaintBox(OutDrawElements, LHalftone, AllottedGeometry, White, Gx - S * 0.5f, Gy - S * 0.5f, S, S,
			         DotColor, Scale);
		}
	}

	// L2：像素圆环（荧光绿步进旋转 + 白色点线环反向转），然后是快速流动的大写英文。
	// 英文与圆环同层、画在圆环之后，但 alpha 很低，像藏在动效里。
	const uint32 LRing = LBase + 2;
	PaintPixelRing(OutDrawElements, LRing, AllottedGeometry, White, KleinBlob.Center, 478.0f, 8.0f, 3, 2,
	               FMath::FloorToInt(T * 5.0f), FLinearColor(0.78f, 1.00f, 0.16f, 0.80f), Scale);
	PaintPixelRing(OutDrawElements, LRing, AllottedGeometry, White, KleinBlob.Center, 528.0f, 8.0f, 1, 3,
	               -FMath::FloorToInt(T * 3.0f), FLinearColor(1.00f, 1.00f, 1.00f, 0.26f), Scale);

	const FString UnitA = TEXT("NULL   SEED   FACTORY   AUTOMATION   ");
	const FString UnitB = TEXT("PROJECT   ORBIT   LOGISTICS   SIGNAL   ");
	const float WidthA = EstimateTickerWidth(UnitA, 232.0f);
	const float WidthB = EstimateTickerWidth(UnitB, 150.0f);
	const float OffsetA = FMath::Fmod(T * 760.0f, WidthA);
	const float OffsetB = FMath::Fmod(T * 520.0f, WidthB);
	const int32 CopiesA = FMath::CeilToInt(DesignW / WidthA) + 2;
	const int32 CopiesB = FMath::CeilToInt(DesignW / WidthB) + 2;
	const FLinearColor InkA = WithAlpha(TickerLime, TickerLime.A * TickerAlpha);
	const FLinearColor InkB = WithAlpha(TickerViolet, TickerViolet.A * TickerAlpha);
	for (int32 K = -1; K < CopiesA; ++K)
	{
		// 底行：大写粗体，向左快速流动。
		PaintText(OutDrawElements, LRing, AllottedGeometry, UnitA, TickerFontA,
		          static_cast<float>(K) * WidthA - OffsetA, 780.0f, WidthA + 8.0f, 290.0f, InkA, Scale);
	}
	for (int32 K = -1; K < CopiesB; ++K)
	{
		// 顶行：大写粗体，向右快速流动。
		PaintText(OutDrawElements, LRing, AllottedGeometry, UnitB, TickerFontB,
		          static_cast<float>(K) * WidthB + OffsetB - WidthB, 36.0f, WidthB + 8.0f, 200.0f, InkB, Scale);
	}

	// L3–L7：克莱因蓝大圆与群青内圆（不规则圆形）、群青小团、荧光绿团块、黄色圆点。
	PaintPixelBlob(OutDrawElements, LBase + 3, AllottedGeometry, White, KleinBlob,
	               WithAlpha(FactoryUI::ColorKleinBlue, 0.95f), Scale);
	PaintPixelBlob(OutDrawElements, LBase + 4, AllottedGeometry, White, InnerBlob,
	               WithAlpha(FactoryUI::ColorUltramarine, 0.55f), Scale);
	PaintPixelBlob(OutDrawElements, LBase + 5, AllottedGeometry, White, UltramarineBlob,
	               WithAlpha(FactoryUI::ColorUltramarine, 0.85f), Scale);
	PaintPixelBlob(OutDrawElements, LBase + 6, AllottedGeometry, White, LimeBlob,
	               WithAlpha(FactoryUI::ColorTitlePlate, 0.96f), Scale);
	PaintPixelBlob(OutDrawElements, LBase + 7, AllottedGeometry, White, YellowDot,
	               WithAlpha(FactoryUI::ColorSignalYellow, 1.00f), Scale);
	PaintPixelBlob(OutDrawElements, LBase + 7, AllottedGeometry, White, YellowDotSmall,
	               WithAlpha(FactoryUI::ColorSignalYellow, 0.90f), Scale);

	return LayerId + 8;
}
