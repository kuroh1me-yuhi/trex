// S52：开机加载界面 —— 巨字压在倾斜平面上滑动（参考《Marathon》Alpha 开场 BV1sv5ozdEQf t≈54.8s）。
//
// 全部绘制都在 NativePaint 里按时间算出来，没有贴图资产、没有 UMG 层级：
//   1) 电蓝竖渐变底（整屏）；
//   2) 「舰体表面」平面：透视技术线 / 刻度 / 定位块（平面坐标，随镜头滑动产生视差）；
//   3) 巨幅白色大字 PROJECT NULL：逐字形仿射投影到平面上，斜体靠平面内 shear；
//   4) 黄黑危险条纹牌（屏幕坐标仿射，从左侧滑入）+ 绿色 BOOT SEQUENCE 标签；
//   5) HUD：letterbox / 微缩状态文本 / LOADING + 分段进度条 / 四角角标 / 扫描线 / 暗角。
#include "FactoryLoadingScreen.h"

#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Math/TransformCalculus2D.h"
#include "Misc/Paths.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "UnrealClient.h"

#include "FactoryUITheme.h"

DEFINE_LOG_CATEGORY_STATIC(LogFactoryLoadingScreen, Log, All);

namespace
{
	// 设计坐标系（1920×1080）；绘制时按实际几何等比缩放并居中。
	constexpr float DesignW = 1920.0f;
	constexpr float DesignH = 1080.0f;

	// 调色板（sRGB/255，与原型 tmp_vid/proto_loading.py 同步）。
	const FLinearColor CLBlueHi(0.133f, 0.204f, 0.988f, 1.0f);
	const FLinearColor CLBlueMid(0.047f, 0.078f, 0.910f, 1.0f);
	const FLinearColor CLBlueLo(0.008f, 0.031f, 0.620f, 1.0f);
	const FLinearColor CLLine(0.518f, 0.675f, 1.000f, 1.0f);
	const FLinearColor CLInk(0.914f, 0.902f, 0.875f, 1.0f);
	const FLinearColor CLYellow(1.000f, 0.808f, 0.063f, 1.0f);
	const FLinearColor CLBlack(0.020f, 0.024f, 0.039f, 1.0f);
	const FLinearColor CLGreen(0.361f, 0.957f, 0.455f, 1.0f);
	const FLinearColor CLLime(0.780f, 1.000f, 0.161f, 1.0f);

	/** S52：开机加载界面总开关（0 = 完全不出现；-noloadingscreen 同效）。 */
	TAutoConsoleVariable<int32> CVarLoadingScreenEnabled(
	    TEXT("world.LoadingScreen.Enabled"), 1,
	    TEXT("S52 开机加载界面开关：0 关闭，1 开启（默认）。"), ECVF_Default);

	/** S52：调色板校验开关（画一组已知色块，用来核对 Slate 出屏后的实际颜色）。 */
	TAutoConsoleVariable<int32> CVarLoadingScreenSwatch(
	    TEXT("world.LoadingScreen.Swatch"), 0, TEXT("S52 调色板校验：1 = 在左上角画已知色块。"), ECVF_Default);

	FLinearColor WithA(const FLinearColor& C, float A)
	{
		return FLinearColor(C.R, C.G, C.B, C.A * FMath::Clamp(A, 0.0f, 1.0f));
	}

	float Saturate01(float V)
	{
		return FMath::Clamp(V, 0.0f, 1.0f);
	}

	/** 0→1 的平滑起落（入场/淡出用）。 */
	float SmoothStep01(float V)
	{
		const float X = Saturate01(V);
		return X * X * (3.0f - 2.0f * X);
	}

	/** 字号缓存：Slate 字体信息构造很轻，但每帧上千个字形还是缓存一下。 */
	FSlateFontInfo GetFont(int32 Size)
	{
		static TMap<int32, FSlateFontInfo> Cache;
		const int32 Key = FMath::Clamp(Size, 6, 512);
		if (const FSlateFontInfo* Found = Cache.Find(Key))
		{
			return *Found;
		}
		return Cache.Add(Key, FactoryUI::MakeFont(Key));
	}

	const TSharedPtr<FSlateFontMeasure>* GetFontMeasure()
	{
		static TSharedPtr<FSlateFontMeasure> Measure;
		static bool bFetched = false;
		if (!bFetched)
		{
			bFetched = true;
			if (FSlateApplication::IsInitialized())
			{
				if (FSlateRenderer* Renderer = FSlateApplication::Get().GetRenderer())
				{
					Measure = Renderer->GetFontMeasureService();
				}
			}
		}
		return &Measure;
	}

	FVector2D MeasureGlyph(TCHAR Ch, int32 Size)
	{
		static TMap<uint64, FVector2D> Cache;
		const int32 Clamped = FMath::Clamp(Size, 6, 512);
		const uint64 Key = (static_cast<uint64>(static_cast<uint32>(Ch)) << 16) | static_cast<uint32>(Clamped);
		if (const FVector2D* Found = Cache.Find(Key))
		{
			return *Found;
		}

		FVector2D Result(0.0, 0.0);
		const TSharedPtr<FSlateFontMeasure>* Measure = GetFontMeasure();
		if (Measure != nullptr && Measure->IsValid())
		{
			FString One;
			One.AppendChar(Ch);
			Result = (*Measure)->Measure(One, GetFont(Clamped), 1.0f);
		}
		if (Result.Y <= 0.0)
		{
			Result.Y = static_cast<double>(Clamped) * 1.36;
		}
		if (Result.X <= 0.0)
		{
			Result.X = (Ch == TEXT(' ')) ? static_cast<double>(Clamped) * 0.30 : static_cast<double>(Clamped) * 0.58;
		}
		Cache.Add(Key, Result);
		return Result;
	}

	FVector2D MeasureString(const FString& Text, int32 Size)
	{
		const int32 Clamped = FMath::Clamp(Size, 6, 512);
		if (Text.IsEmpty())
		{
			return FVector2D(0.0, static_cast<double>(Clamped) * 1.36);
		}
		FVector2D Total(0.0, 0.0);
		for (int32 Index = 0; Index < Text.Len(); ++Index)
		{
			const FVector2D One = MeasureGlyph(Text[Index], Clamped);
			Total.X += One.X;
			Total.Y = FMath::Max(Total.Y, One.Y);
		}
		return Total;
	}

	/** 绘制上下文：一次 Paint 内不变的东西。 */
	struct FMetrics
	{
		FSlateWindowElementList* Out = nullptr;
		const FGeometry* Geo = nullptr;
		const FSlateBrush* White = nullptr;
		float U = 1.0f;             // 设计 px → 本地 px
		FVector2D Offset = FVector2D::ZeroVector;

		FVector2D ToLocal(const FVector2D& Design) const { return Offset + Design * U; }
	};

	inline FPaintGeometry BoxGeometry(const FMetrics& M, float X, float Y, float W, float H)
	{
		return M.Geo->ToPaintGeometry(FVector2f(static_cast<float>(W * M.U), static_cast<float>(H * M.U)),
		                              FSlateLayoutTransform(FVector2f(static_cast<float>(X * M.U + M.Offset.X),
		                                                             static_cast<float>(Y * M.U + M.Offset.Y))));
	}

	void PaintBox(const FMetrics& M, uint32 Layer, float X, float Y, float W, float H, const FLinearColor& Color)
	{
		if (W <= 0.0f || H <= 0.0f || Color.A <= 0.002f || M.White == nullptr)
		{
			return;
		}
		FSlateDrawElement::MakeBox(*M.Out, Layer, BoxGeometry(M, X, Y, W, H), M.White, ESlateDrawEffect::None, Color);
	}

	void PaintLine(const FMetrics& M, uint32 Layer, const FVector2D& A, const FVector2D& B, const FLinearColor& Color,
	               float Thickness = 1.0f)
	{
		if (Color.A <= 0.002f || Thickness * M.U < 0.25f)
		{
			return;
		}
		TArray<FVector2f> Points;
		Points.Reserve(2);
		Points.Add(FVector2f(static_cast<float>(A.X * M.U + M.Offset.X), static_cast<float>(A.Y * M.U + M.Offset.Y)));
		Points.Add(FVector2f(static_cast<float>(B.X * M.U + M.Offset.X), static_cast<float>(B.Y * M.U + M.Offset.Y)));
		FSlateDrawElement::MakeLines(*M.Out, Layer, M.Geo->ToPaintGeometry(), Points, ESlateDrawEffect::None, Color, true,
		                             FMath::Max(1.0f, Thickness * M.U));
	}

	/** 屏幕坐标文本（HUD 用）：按本地像素对齐，保证清晰。 */
	void PaintScreenText(const FMetrics& M, uint32 Layer, const FString& Text, int32 Size, const FVector2D& DesignPos,
	                     const FLinearColor& Color, int32 Align = 0 /*0=左 1=中 2=右*/)
	{
		if (Text.IsEmpty() || Color.A <= 0.002f)
		{
			return;
		}
		const int32 Px = FMath::Clamp(FMath::RoundToInt(Size * M.U), 6, 200);
		const FVector2D Meas = MeasureString(Text, Px);
		FVector2D Pos = M.ToLocal(DesignPos);
		if (Align == 1)
		{
			Pos.X -= Meas.X * 0.5;
		}
		else if (Align == 2)
		{
			Pos.X -= Meas.X;
		}
		FSlateDrawElement::MakeText(
		    *M.Out, Layer,
		    M.Geo->ToPaintGeometry(FVector2f(static_cast<float>(Meas.X + 4.0), static_cast<float>(Meas.Y)),
		                           FSlateLayoutTransform(FVector2f(static_cast<float>(Pos.X), static_cast<float>(Pos.Y)))),
		    Text, GetFont(Px), ESlateDrawEffect::None, Color);
	}

	/**
	 * 任意仿射的文本：文本本地像素 (i,j) → 设计坐标 A + AxisX*i + AxisY*j。
	 * 透视／旋转／斜体全部靠这里表达（逐字形调用）。
	 */
	void PaintAffineText(const FMetrics& M, uint32 Layer, const FString& Text, int32 Size, const FVector2D& A,
	                     const FVector2D& AxisX, const FVector2D& AxisY, const FLinearColor& Color)
	{
		if (Text.IsEmpty() || Color.A <= 0.002f)
		{
			return;
		}
		const int32 Px = FMath::Clamp(Size, 6, 512);
		const FVector2D Meas = MeasureString(Text, Px);
		if (Meas.X <= 0.0 || Meas.Y <= 0.0)
		{
			return;
		}

		const FVector2D Origin = M.ToLocal(A);
		const FVector2D AX = AxisX * M.U;
		const FVector2D AY = AxisY * M.U;

		const FMatrix2x2 Matrix(static_cast<float>(AX.X), static_cast<float>(AY.X), static_cast<float>(AX.Y),
		                        static_cast<float>(AY.Y));
		const FSlateRenderTransform RenderTransform(Matrix, FVector2f(static_cast<float>(Origin.X), static_cast<float>(Origin.Y)));

		FSlateDrawElement::MakeText(
		    *M.Out, Layer,
		    M.Geo->ToPaintGeometry(FVector2f(static_cast<float>(Meas.X), static_cast<float>(Meas.Y)),
		                           FSlateLayoutTransform(FVector2f(0.0f, 0.0f)), RenderTransform, FVector2f(0.0f, 0.0f)),
		    Text, GetFont(Px), ESlateDrawEffect::None, Color);
	}

	/** 单点相机：fwd=+X，right=+Y，up=+Z，外加 roll 与焦距。 */
	struct FCamera
	{
		FVector Eye = FVector::ZeroVector;
		double Focal = 1213.0;
		float Roll = 0.0f;

		bool Project(const FVector& Point, FVector2D& Out) const
		{
			const FVector D = Point - Eye;
			const double Depth = D.X;
			if (Depth < 14.0)
			{
				return false;
			}
			const double SinR = FMath::Sin(Roll);
			const double CosR = FMath::Cos(Roll);
			const double CX = D.Y * CosR - D.Z * SinR;
			const double CY = D.Y * SinR + D.Z * CosR;
			Out.X = DesignW * 0.5 + CX / Depth * Focal;
			Out.Y = DesignH * 0.5 - CY / Depth * Focal;
			return true;
		}
	};

	/** 平面上的一张局部坐标系（原点 + 两条基向量），用于把 (u,v) 映射到世界。 */
	struct FPlaneFrame
	{
		FVector Origin = FVector::ZeroVector;
		FVector AxisU = FVector(1.0, 0.0, 0.0);
		FVector AxisV = FVector(0.0, 0.0, 1.0);

		FVector At(double U, double V) const { return Origin + AxisU * U + AxisV * V; }
	};

	/** 平面折线：沿 (U0,V0)→(U1,V1) 采样并逐段投影（投影失败的段丢弃）。 */
	void PaintPlanePolyline(const FMetrics& M, uint32 Layer, const FCamera& Cam, const FPlaneFrame& Frame, double U0,
	                        double V0, double U1, double V1, int32 Steps, const FLinearColor& Color, float Thickness)
	{
		if (Color.A <= 0.002f)
		{
			return;
		}
		TArray<FVector2f> Points;
		Points.Reserve(Steps + 1);
		const int32 SafeSteps = FMath::Clamp(Steps, 1, 64);
		for (int32 Index = 0; Index <= SafeSteps; ++Index)
		{
			const double Alpha = static_cast<double>(Index) / static_cast<double>(SafeSteps);
			const FVector World = Frame.At(FMath::Lerp(U0, U1, Alpha), FMath::Lerp(V0, V1, Alpha));
			FVector2D Screen;
			if (!Cam.Project(World, Screen))
			{
				if (Points.Num() >= 2)
				{
					FSlateDrawElement::MakeLines(*M.Out, Layer, M.Geo->ToPaintGeometry(), Points, ESlateDrawEffect::None,
					                             Color, true, FMath::Max(1.0f, Thickness * M.U));
				}
				Points.Reset();
				continue;
			}
			Points.Add(FVector2f(static_cast<float>(Screen.X * M.U + M.Offset.X),
			                     static_cast<float>(Screen.Y * M.U + M.Offset.Y)));
		}
		if (Points.Num() >= 2)
		{
			FSlateDrawElement::MakeLines(*M.Out, Layer, M.Geo->ToPaintGeometry(), Points, ESlateDrawEffect::None, Color, true,
			                             FMath::Max(1.0f, Thickness * M.U));
		}
	}

	/**
	 * 平面上的文字：逐字形投影成仿射四边形再画。
	 * GlyphHeight 是字盒高度（平面单位），Skew 是平面内 shear（斜体）。
	 */
	void PaintPlaneText(const FMetrics& M, uint32 Layer, const FCamera& Cam, const FPlaneFrame& Frame, const FString& Text,
	                    double U, double V, float GlyphHeight, float Skew, const FLinearColor& Color, float Tracking = 0.0f)
	{
		if (Text.IsEmpty() || Color.A <= 0.002f || GlyphHeight <= 1.0f)
		{
			return;
		}

		const float ReferenceSize = 100.0f;
		const double RefHeight = MeasureGlyph(TEXT('H'), FMath::RoundToInt(ReferenceSize)).Y;
		if (RefHeight <= 0.0)
		{
			return;
		}
		const double PlaneUnitsPerPixel = static_cast<double>(GlyphHeight) / RefHeight;

		FVector2D CornerA;
		FVector2D CornerB;
		FVector2D CornerC;
		double Cursor = U;
		const int32 MaxGlyphs = FMath::Min(Text.Len(), 400);

		for (int32 Index = 0; Index < MaxGlyphs; ++Index)
		{
			const TCHAR Ch = Text[Index];
			const double Advance = MeasureGlyph(Ch, FMath::RoundToInt(ReferenceSize)).X * PlaneUnitsPerPixel;
			if (Ch != TEXT(' '))
			{
				const double TopV = V;
				const double BottomV = V + GlyphHeight;
				const FVector WorldA = Frame.At(Cursor + Skew * TopV, TopV);
				const FVector WorldB = Frame.At(Cursor + Advance + Skew * TopV, TopV);
				const FVector WorldC = Frame.At(Cursor + Skew * BottomV, BottomV);
				if (Cam.Project(WorldA, CornerA) && Cam.Project(WorldB, CornerB) && Cam.Project(WorldC, CornerC))
				{
					const double ProjectedHeight = FVector2D::Distance(CornerC, CornerA);
					if (ProjectedHeight > 3.0)
					{
						const int32 Px = FMath::Clamp(FMath::RoundToInt(ProjectedHeight / 4.0) * 4, 8, 512);
						const FVector2D Meas = MeasureGlyph(Ch, Px);
						const double BoxW = FMath::Max(Meas.X, 1.0);
						const double BoxH = FMath::Max(Meas.Y, 1.0);
						const FVector2D AxisX = (CornerB - CornerA) / BoxW;
						const FVector2D AxisY = (CornerC - CornerA) / BoxH;
						FString One;
						One.AppendChar(Ch);
						PaintAffineText(M, Layer, One, Px, CornerA, AxisX, AxisY, Color);
					}
				}
			}
			Cursor += Advance + Tracking;
		}
	}

	/** Liang–Barsky：把线段裁到矩形内。 */
	bool ClipSegment(double& X0, double& Y0, double& X1, double& Y1, double XMin, double YMin, double XMax, double YMax)
	{
		double T0 = 0.0;
		double T1 = 1.0;
		const double DX = X1 - X0;
		const double DY = Y1 - Y0;
		const double P[4] = {-DX, DX, -DY, DY};
		const double Q[4] = {X0 - XMin, XMax - X0, Y0 - YMin, YMax - Y0};
		for (int32 Index = 0; Index < 4; ++Index)
		{
			if (FMath::IsNearlyZero(P[Index]))
			{
				if (Q[Index] < 0.0)
				{
					return false;
				}
				continue;
			}
			const double Ratio = Q[Index] / P[Index];
			if (P[Index] < 0.0)
			{
				if (Ratio > T1)
				{
					return false;
				}
				T0 = FMath::Max(T0, Ratio);
			}
			else
			{
				if (Ratio < T0)
				{
					return false;
				}
				T1 = FMath::Min(T1, Ratio);
			}
		}
		if (T1 <= T0)
		{
			return false;
		}
		const double NX0 = X0 + T0 * DX;
		const double NY0 = Y0 + T0 * DY;
		X1 = X0 + T1 * DX;
		Y1 = Y0 + T1 * DY;
		X0 = NX0;
		Y0 = NY0;
		return true;
	}

	/** 屏幕坐标的仿射牌（危险条纹牌）：中心 + 旋转，本地 (x,y) → 设计坐标。 */
	struct FPlate2D
	{
		FVector2D Center = FVector2D::ZeroVector;
		float Angle = 0.0f;

		FVector2D Transform(double X, double Y) const
		{
			const double SinA = FMath::Sin(Angle);
			const double CosA = FMath::Cos(Angle);
			return FVector2D(Center.X + X * CosA - Y * SinA, Center.Y + X * SinA + Y * CosA);
		}

		FVector2D Direction(double X, double Y) const
		{
			const double SinA = FMath::Sin(Angle);
			const double CosA = FMath::Cos(Angle);
			return FVector2D(X * CosA - Y * SinA, X * SinA + Y * CosA);
		}
	};

	/** 任意仿射的实心矩形（本地单位盒 1×1 + 矩阵，语义同 PaintAffineText）。 */
	void PaintAffineBox(const FMetrics& M, uint32 Layer, const FVector2D& Origin, const FVector2D& AxisX, const FVector2D& AxisY,
	                    const FLinearColor& Color)
	{
		if (Color.A <= 0.002f || M.White == nullptr)
		{
			return;
		}
		const FVector2D Local = M.ToLocal(Origin);
		const FVector2D AX = AxisX * M.U;
		const FVector2D AY = AxisY * M.U;
		const FMatrix2x2 Matrix(static_cast<float>(AX.X), static_cast<float>(AY.X), static_cast<float>(AX.Y),
		                        static_cast<float>(AY.Y));
		const FSlateRenderTransform RenderTransform(Matrix,
		                                            FVector2f(static_cast<float>(Local.X), static_cast<float>(Local.Y)));
		FSlateDrawElement::MakeBox(
		    *M.Out, Layer,
		    M.Geo->ToPaintGeometry(FVector2f(1.0f, 1.0f), FSlateLayoutTransform(FVector2f(0.0f, 0.0f)), RenderTransform,
		                           FVector2f(0.0f, 0.0f)),
		    M.White, ESlateDrawEffect::None, Color);
	}

	/** 平移到牌的本地坐标、并保持 1:1 像素比例的仿射盒。 */
	void PaintPlateBox(const FMetrics& M, uint32 Layer, const FPlate2D& Plate, double X, double Y, double W, double H,
	                   const FLinearColor& Color)
	{
		if (W <= 0.0 || H <= 0.0 || Color.A <= 0.002f)
		{
			return;
		}
		const FVector2D Origin = Plate.Transform(X, Y);
		const FVector2D Ex = Plate.Direction(1.0, 0.0);
		const FVector2D Ey = Plate.Direction(0.0, 1.0);
		PaintAffineBox(M, Layer, Origin, Ex * W, Ey * H, Color);
	}

	/** 牌上用线画的形状（条纹 / 边框 / 三角）：端点走牌变换，线宽不变。 */
	void PaintPlateLine(const FMetrics& M, uint32 Layer, const FPlate2D& Plate, double X0, double Y0, double X1, double Y1,
	                    const FLinearColor& Color, float Thickness)
	{
		PaintLine(M, Layer, Plate.Transform(X0, Y0), Plate.Transform(X1, Y1), Color, Thickness);
	}
}

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------

TArray<TWeakObjectPtr<UFactoryLoadingScreen>> UFactoryLoadingScreen::Live;

UFactoryLoadingScreen* UFactoryLoadingScreen::SpawnForWorld(UWorld* World, float InDuration)
{
	if (World == nullptr || !FSlateApplication::IsInitialized())
	{
		return nullptr;
	}
	if (CVarLoadingScreenEnabled.GetValueOnGameThread() == 0)
	{
		UE_LOG(LogFactoryLoadingScreen, Display, TEXT("[S52] loading screen disabled by world.LoadingScreen.Enabled"));
		return nullptr;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	if (PC == nullptr || !PC->IsLocalController())
	{
		return nullptr;
	}
	if (IsAnyActive())
	{
		return nullptr;
	}

	UFactoryLoadingScreen* Screen = CreateWidget<UFactoryLoadingScreen>(PC, UFactoryLoadingScreen::StaticClass());
	if (Screen == nullptr)
	{
		return nullptr;
	}
	Screen->Duration = FMath::Clamp(InDuration, 0.4f, 30.0f);
	Screen->AddToViewport(8000);
	Live.Add(Screen);
	UE_LOG(LogFactoryLoadingScreen, Display, TEXT("[S52] loading screen up (dur=%.2fs)"), Screen->Duration);
	return Screen;
}

bool UFactoryLoadingScreen::IsAnyActive()
{
	bool bAny = false;
	for (const TWeakObjectPtr<UFactoryLoadingScreen>& Entry : Live)
	{
		if (Entry.IsValid() && !Entry->bFinished)
		{
			bAny = true;
			break;
		}
	}
	return bAny;
}

void UFactoryLoadingScreen::SkipAll()
{
	for (const TWeakObjectPtr<UFactoryLoadingScreen>& Entry : Live)
	{
		if (Entry.IsValid())
		{
			Entry->RequestSkip();
		}
	}
}

void UFactoryLoadingScreen::CancelAll()
{
	// 先取副本再清空：Finish() → RemoveFromParent() → NativeDestruct() 会就地修改 Live，
	// 直接 ranged-for 遍历 Live 会触发「Array has changed during ranged-for iteration」。
	TArray<TWeakObjectPtr<UFactoryLoadingScreen>> Pending = Live;
	Live.Reset();
	for (const TWeakObjectPtr<UFactoryLoadingScreen>& Entry : Pending)
	{
		if (Entry.IsValid())
		{
			Entry->Finish();
		}
	}
}

float UFactoryLoadingScreen::GetProgress() const
{
	const float Total = FMath::Max(Duration, 0.2f);
	const float Raw = FMath::Clamp(Elapsed / Total, 0.0f, 1.0f);
	return SmoothStep01(Raw);
}

void UFactoryLoadingScreen::Finish()
{
	if (bFinished)
	{
		return;
	}
	bFinished = true;
	RemoveFromParent();
	UE_LOG(LogFactoryLoadingScreen, Display, TEXT("[S52] loading screen removed"));
}

void UFactoryLoadingScreen::NativeOnInitialized()
{
	Super::NativeOnInitialized();

	if (WidgetTree == nullptr)
	{
		WidgetTree = NewObject<UWidgetTree>(this, TEXT("WidgetTree"));
	}
	if (WidgetTree != nullptr && WidgetTree->RootWidget == nullptr)
	{
		// 透明根画布只为让本控件有 Slate 本体；内容全在 NativePaint。
		WidgetTree->RootWidget =
		    WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("LoadingRootCanvas"));
	}

	SetVisibility(ESlateVisibility::HitTestInvisible);
	SetRenderOpacity(1.0f);
}

void UFactoryLoadingScreen::NativeDestruct()
{
	Live.RemoveAll([this](const TWeakObjectPtr<UFactoryLoadingScreen>& Entry)
	               { return !Entry.IsValid() || Entry.Get() == this; });
	Super::NativeDestruct();
}

void UFactoryLoadingScreen::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);

	if (bFinished)
	{
		return;
	}

	Elapsed += FMath::Clamp(InDeltaTime, 0.0f, 0.25f);

	if (bSkipRequested && Elapsed < Duration)
	{
		// 跳过：0.35 s 内快进到结尾，再走正常淡出。
		Elapsed = FMath::Min(Duration, Elapsed + 1.0f / 0.35f * FMath::Max(InDeltaTime, 1.0f / 120.0f));
	}

	if (Elapsed >= Duration + 0.55f)
	{
		Finish();
	}
}

// ---------------------------------------------------------------------------
// 绘制
// ---------------------------------------------------------------------------

int32 UFactoryLoadingScreen::NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
                                         const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
                                         int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	const int32 BaseLayer = Super::NativePaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements, LayerId, InWidgetStyle,
	                                          bParentEnabled);

	const FVector2D LocalSize = AllottedGeometry.GetLocalSize();
	if (LocalSize.X < 8.0 || LocalSize.Y < 8.0)
	{
		return BaseLayer;
	}

	FMetrics M;
	M.Out = &OutDrawElements;
	M.Geo = &AllottedGeometry;
	M.White = FCoreStyle::Get().GetBrush("WhiteBrush");
	M.U = static_cast<float>(FMath::Min(LocalSize.X / DesignW, LocalSize.Y / DesignH));
	M.Offset = FVector2D((LocalSize.X - DesignW * M.U) * 0.5, (LocalSize.Y - DesignH * M.U) * 0.5);

	const float Now = Elapsed;
	const float Total = FMath::Max(Duration, 0.2f);
	const float Timeline = FMath::Min(Now, Total + 1.0f);

	// 元素级入场 + 结尾整体淡出。
	const float FadeOut = Saturate01((Duration + 0.5f - Now) / 0.5f);
	const float ABg = SmoothStep01(Timeline / 0.25f) * FadeOut;
	const float AType = SmoothStep01((Timeline - 0.12f) / 0.55f) * FadeOut;
	const float AHud = SmoothStep01((Timeline - 0.30f) / 0.45f) * FadeOut;
	const float APlate = SmoothStep01((Timeline - 0.42f) / 0.48f) * FadeOut;

	const uint32 LBackground = static_cast<uint32>(BaseLayer) + 1;
	const uint32 LGrid = LBackground + 1;
	const uint32 LType = LGrid + 1;
	const uint32 LPlate = LType + 1;
	const uint32 LHud = LPlate + 1;
	const uint32 LFx = LHud + 1;

	// 0) 不透明黑底：淡出结束时画面仍是黑的，不会露出背后的世界。
	PaintBox(M, BaseLayer, 0.0f, 0.0f, DesignW, DesignH, FLinearColor(0.0f, 0.0f, 0.0f, 1.0f));

	// 1) 电蓝竖渐变底。
	{
		const float LocalH = DesignH * M.U;
		const float LocalW = DesignW * M.U;
		TArray<FSlateGradientStop> Stops;
		Stops.Reserve(4);
		Stops.Emplace(FVector2f(0.0f, 0.0f), WithA(CLBlueMid, ABg));
		Stops.Emplace(FVector2f(0.0f, LocalH * 0.42f), WithA(CLBlueHi, ABg));
		Stops.Emplace(FVector2f(0.0f, LocalH * 0.78f), WithA(CLBlueMid, ABg));
		Stops.Emplace(FVector2f(0.0f, LocalH), WithA(CLBlueLo, ABg));
		FSlateDrawElement::MakeGradient(*M.Out, LBackground,
		                                M.Geo->ToPaintGeometry(FVector2f(LocalW, LocalH),
		                                                       FSlateLayoutTransform(FVector2f(static_cast<float>(M.Offset.X),
		                                                                                       static_cast<float>(M.Offset.Y)))),
		                                Stops, EOrientation::Orient_Vertical, ESlateDrawEffect::None);
	}

	// 场景：相机 + 平面（时间轴驱动，与原型参数一致）。
	FCamera Cam;
	{
		Cam.Eye = FVector(34.0 * Timeline, -8.0 * Timeline, -5.0 * Timeline);
		Cam.Focal = static_cast<double>(DesignH) * 0.5 / FMath::Tan(FMath::DegreesToRadians(24.0f));
		Cam.Roll = FMath::DegreesToRadians(-4.0f + 0.9f * FMath::Sin(0.65f * Timeline));
	}

	FPlaneFrame Hull;
	{
		const FVector AxisU = FVector(0.10, 0.955, 0.28).GetSafeNormal();
		FVector AxisV(0.55, -0.08, -0.83);
		AxisV = (AxisV - AxisU * FVector::DotProduct(AxisV, AxisU)).GetSafeNormal();
		Hull.Origin = FVector(760.0, -120.0, 30.0);
		Hull.AxisU = AxisU;
		Hull.AxisV = AxisV;
	}

	const double Slide = -430.0 * static_cast<double>(Timeline);

	// 2) 舰体表面上的技术线：沿 U 的长线 + 沿 V 的短线（透视、随镜头滑过）。
	if (AType > 0.01f)
	{
		for (int32 Index = -13; Index <= 9; ++Index)
		{
			const double V = Index * 420.0;
			const float Fade = 1.0f - Saturate01((FMath::Abs(static_cast<float>(Index)) - 6.0f) / 8.0f);
			PaintPlanePolyline(M, LGrid, Cam, Hull, -9500.0, V, 9500.0, V, 32, WithA(CLLine, 0.26f * Fade * AType), 1.3f);
		}
		for (int32 Index = -11; Index <= 11; ++Index)
		{
			const double U = Index * 900.0;
			PaintPlanePolyline(M, LGrid, Cam, Hull, U, -5200.0, U, 5200.0, 26, WithA(CLLine, 0.14f * AType), 1.0f);
		}

		// 刻度：在几条 U 线上挂短 tick。
		for (int32 Index = -8; Index <= 8; ++Index)
		{
			const double U = Index * 900.0 + 260.0;
			for (int32 Row = -4; Row <= 4; ++Row)
			{
				const double V = Row * 420.0;
				PaintPlanePolyline(M, LGrid, Cam, Hull, U, V, U, V + 74.0, 2, WithA(CLLine, 0.42f * AType), 1.6f);
				PaintPlanePolyline(M, LGrid, Cam, Hull, U - 40.0, V, U + 40.0, V, 2, WithA(CLLine, 0.42f * AType), 1.6f);
			}
		}

		// 平面上的微型标注（透视缩小，远处几乎不可读，近处清晰）。
		const FString Labels[6] = {TEXT("0x2F // HULL SEG 09"), TEXT("GRID 7.21 / 4.09"), TEXT("TOL 0.04"),
		                           TEXT("NULL ARRAY // BAY 3"), TEXT("SEED 0x00A4"), TEXT("LOAD PATH C")};
		for (int32 Index = 0; Index < 6; ++Index)
		{
			const double U = 700.0 + Index * 1450.0;
			const double V = -260.0 + (Index % 3) * 900.0;
			PaintPlaneText(M, LGrid, Cam, Hull, Labels[Index], U, V, 30.0f, 0.10f, WithA(CLInk, 0.42f * AType), 5.0f);
		}
	}

	// 3) 巨幅字：PROJECT NULL 印在平面上（4 组重复），随平面滑动。
	if (AType > 0.01f)
	{
		const FString Giant = TEXT("PROJECT NULL   ");
		for (int32 Repeat = -1; Repeat <= 2; ++Repeat)
		{
			const double U0 = -1500.0 + Slide + Repeat * 1820.0;
			PaintPlaneText(M, LType, Cam, Hull, Giant, U0, -120.0, 241.0f, 0.12f, WithA(CLInk, AType));
		}
		// 上方小一号的副行（两层字压出深度）。
		const FString DeckLine = TEXT("ORBIT LOGISTICS // HULL 09 // PROJECT NULL // ");
		PaintPlaneText(M, LGrid, Cam, Hull, DeckLine, -3300.0 + Slide * 0.62, -330.0, 49.0f, 0.12f,
		               WithA(CLInk, 0.5f * AType), 6.0f);
	}

	// 4) 黄黑危险条纹牌（屏幕坐标仿射，从左侧滑入）。
	if (APlate > 0.01f)
	{
		const float SlideIn = SmoothStep01((Timeline - 0.42f) / 0.55f);
		const double PlateW = 640.0;
		const double PlateH = 250.0;
		FPlate2D Plate;
		Plate.Angle = FMath::DegreesToRadians(-13.0f);
		Plate.Center = FVector2D(150.0 + 470.0 * SlideIn - 40.0 * FMath::Sin(0.5f * Timeline), 430.0);

		// 黑底
		PaintPlateBox(M, LPlate, Plate, 0.0, 0.0, PlateW, PlateH, WithA(CLBlack, 0.94f * APlate));

		// 黄黑斜条：在牌子本地坐标里裁到条纹带内。
		const double BandTop = 104.0;
		const double BandBottom = PlateH;
		const double StepX = 66.0;
		const double Slant = 190.0;
		const float StripeWidth = 30.0f;
		for (int32 Index = -4; Index < 16; ++Index)
		{
			double X0 = Index * StepX;
			double Y0 = BandBottom;
			double X1 = X0 + Slant;
			double Y1 = BandTop;
			if (!ClipSegment(X0, Y0, X1, Y1, 0.0, BandTop, PlateW, BandBottom))
			{
				continue;
			}
			PaintPlateLine(M, LPlate, Plate, X0, Y0, X1, Y1, WithA(CLYellow, APlate), StripeWidth);
		}

		// 上沿细线 + 左侧绿标签
		PaintPlateLine(M, LPlate, Plate, 0.0, BandTop, PlateW, BandTop, WithA(CLYellow, 0.9f * APlate), 2.0f);
		PaintPlateLine(M, LPlate, Plate, 1.0, 1.0, PlateW - 1.0, 1.0, WithA(CLGreen, 0.35f * APlate), 1.0f);

		// 绿色三角警示
		{
			const FVector2D P0 = Plate.Transform(30.0, 74.0);
			const FVector2D P1 = Plate.Transform(56.0, 34.0);
			const FVector2D P2 = Plate.Transform(82.0, 74.0);
			PaintLine(M, LPlate, P0, P1, WithA(CLGreen, APlate), 2.2f);
			PaintLine(M, LPlate, P1, P2, WithA(CLGreen, APlate), 2.2f);
			PaintLine(M, LPlate, P2, P0, WithA(CLGreen, APlate), 2.2f);
		}

		// 牌上的字（跟着牌子旋转）
		PaintAffineText(M, LPlate, TEXT("BOOT SEQUENCE"), 27, Plate.Transform(100.0, 26.0), Plate.Direction(1.0, 0.0),
		                Plate.Direction(0.0, 1.0), WithA(CLGreen, APlate));
		PaintAffineText(M, LPlate, TEXT("STRUCTURE / NULL-09"), 20, Plate.Transform(100.0, 62.0), Plate.Direction(1.0, 0.0),
		                Plate.Direction(0.0, 1.0), WithA(CLGreen, 0.78f * APlate));
		PaintAffineText(M, LPlate, TEXT("01.19   4.09"), 19, Plate.Transform(430.0, 46.0), Plate.Direction(1.0, 0.0),
		                Plate.Direction(0.0, 1.0), WithA(CLInk, 0.85f * APlate));
	}

	// 5) HUD（屏幕坐标）。
	if (AHud > 0.01f)
	{
		// letterbox
		PaintBox(M, LHud, 0.0f, 0.0f, DesignW, 34.0f, FLinearColor(0.0f, 0.0f, 0.0f, AHud));
		PaintBox(M, LHud, 0.0f, DesignH - 34.0f, DesignW, 34.0f, FLinearColor(0.0f, 0.0f, 0.0f, AHud));

		// 四角角标
		const float Corner = 78.0f;
		const float Margin = 68.0f;
		const FLinearColor MarkColor = WithA(CLInk, 0.55f * AHud);
		PaintLine(M, LHud, FVector2D(Margin, Margin), FVector2D(Margin + Corner, Margin), MarkColor, 1.4f);
		PaintLine(M, LHud, FVector2D(Margin, Margin), FVector2D(Margin, Margin + Corner), MarkColor, 1.4f);
		PaintLine(M, LHud, FVector2D(DesignW - Margin, Margin), FVector2D(DesignW - Margin - Corner, Margin), MarkColor, 1.4f);
		PaintLine(M, LHud, FVector2D(DesignW - Margin, Margin), FVector2D(DesignW - Margin, Margin + Corner), MarkColor, 1.4f);
		PaintLine(M, LHud, FVector2D(Margin, DesignH - Margin), FVector2D(Margin + Corner, DesignH - Margin), MarkColor, 1.4f);
		PaintLine(M, LHud, FVector2D(Margin, DesignH - Margin), FVector2D(Margin, DesignH - Margin - Corner), MarkColor, 1.4f);
		PaintLine(M, LHud, FVector2D(DesignW - Margin, DesignH - Margin), FVector2D(DesignW - Margin - Corner, DesignH - Margin),
		          MarkColor, 1.4f);
		PaintLine(M, LHud, FVector2D(DesignW - Margin, DesignH - Margin), FVector2D(DesignW - Margin, DesignH - Margin - Corner),
		          MarkColor, 1.4f);

		// 左上微缩状态块
		const float TextX = 118.0f;
		float TextY = 96.0f;
		const FLinearColor MicroColor = WithA(CLInk, 0.72f * AHud);
		PaintScreenText(M, LHud, TEXT("SYS 0x00A4   LINK OK"), 21, FVector2D(TextX, TextY), MicroColor);
		TextY += 30.0f;
		PaintScreenText(M, LHud, TEXT("BUILD 0.5.2  STABLE"), 21, FVector2D(TextX, TextY), WithA(CLInk, 0.5f * AHud));
		TextY += 30.0f;
		PaintScreenText(M, LHud, TEXT("LOCKS 04 / 04"), 21, FVector2D(TextX, TextY), MicroColor);
		TextY += 30.0f;
		PaintScreenText(M, LHud, TEXT("PWR 0.98  12.4 kV"), 21, FVector2D(TextX, TextY), WithA(CLInk, 0.5f * AHud));

		// 竖直细分隔线
		PaintLine(M, LHud, FVector2D(86.0, 86.0), FVector2D(86.0, 210.0), WithA(CLInk, 0.35f * AHud), 1.2f);

		// 左下：LOADING + 分段进度条 + 百分比
		const float BarX = 120.0f;
		const float BarY = 936.0f;
		const float BarW = 620.0f;
		const float BarH = 14.0f;
		PaintScreenText(M, LHud, TEXT("LOADING"), 38, FVector2D(BarX, BarY - 62.0f), WithA(CLInk, AHud));
		PaintScreenText(M, LHud, TEXT("// 世界生成"), 24, FVector2D(BarX + 186.0f, BarY - 48.0f), WithA(CLInk, 0.62f * AHud));

		PaintBox(M, LHud, BarX, BarY, BarW, BarH, WithA(CLBlueLo, 0.55f * AHud));
		const float Progress = GetProgress();
		const int32 Segments = 40;
		const float SegmentW = BarW / static_cast<float>(Segments);
		for (int32 Index = 0; Index < Segments; ++Index)
		{
			const float Fraction = (Index + 0.5f) / static_cast<float>(Segments);
			const bool bFilled = Fraction <= Progress;
			const FLinearColor SegmentColor =
			    bFilled ? WithA(CLLime, AHud) : WithA(CLLine, 0.18f * AHud);
			PaintBox(M, LHud, BarX + Index * SegmentW + 1.0f, BarY + 2.0f, SegmentW - 2.0f, BarH - 4.0f, SegmentColor);
		}
		PaintLine(M, LHud, FVector2D(BarX, BarY - 4.0f), FVector2D(BarX + BarW, BarY - 4.0f), WithA(CLInk, 0.35f * AHud), 1.0f);

		PaintScreenText(M, LHud, FString::Printf(TEXT("%d%%"), FMath::RoundToInt(Progress * 100.0f)), 32,
		                FVector2D(BarX + BarW + 34.0f, BarY - 24.0f), WithA(CLInk, AHud));

		// 分散的十字准星，制造仪表感
		auto PaintCross = [&M, LHud, AHud](const FVector2D& Center, float Arm, float Alpha)
		{
			const FLinearColor Color = WithA(CLInk, Alpha * AHud);
			PaintLine(M, LHud, Center - FVector2D(Arm, 0.0), Center + FVector2D(Arm, 0.0), Color, 1.2f);
			PaintLine(M, LHud, Center - FVector2D(0.0, Arm), Center + FVector2D(0.0, Arm), Color, 1.2f);
		};
		PaintCross(FVector2D(1268.0, 842.0), 22.0f, 0.45f);
		PaintCross(FVector2D(1554.0, 292.0), 15.0f, 0.3f);

		// 右上角：世界名（弱化）
		PaintScreenText(M, LHud, TEXT("PROJECT NULL // ORBIT LOGISTICS"), 20, FVector2D(DesignW - 118.0, 96.0),
		                WithA(CLInk, 0.4f * AHud), 2);
	}

	// 6) 扫描线 + 暗角（最后统一压一层）。
	{
		const float AlphaLines = 0.075f * ABg;
		for (int32 Y = 0; Y < static_cast<int32>(DesignH); Y += 12)
		{
			PaintBox(M, LFx, 0.0f, static_cast<float>(Y), DesignW, 1.6f, FLinearColor(0.0f, 0.0f, 0.0f, AlphaLines));
		}
	}

	// 暗角：四边渐变压暗。
	{
		auto PaintVignette = [&M, LFx](const FVector2D& Pos, const FVector2D& Size, float EdgeAlpha, EOrientation Orientation,
		                               bool bFlip)
		{
			const float LocalW = static_cast<float>(Size.X * M.U);
			const float LocalH = static_cast<float>(Size.Y * M.U);
			const FLinearColor Near(0.0f, 0.0f, 0.0f, EdgeAlpha);
			const FLinearColor Far(0.0f, 0.0f, 0.0f, 0.0f);
			const FLinearColor A0 = bFlip ? Far : Near;
			const FLinearColor A1 = bFlip ? Near : Far;
			TArray<FSlateGradientStop> Stops;
			if (Orientation == EOrientation::Orient_Vertical)
			{
				Stops.Emplace(FVector2f(0.0f, 0.0f), A0);
				Stops.Emplace(FVector2f(0.0f, LocalH), A1);
			}
			else
			{
				Stops.Emplace(FVector2f(0.0f, 0.0f), A0);
				Stops.Emplace(FVector2f(LocalW, 0.0f), A1);
			}
			FSlateDrawElement::MakeGradient(
			    *M.Out, LFx,
			    M.Geo->ToPaintGeometry(FVector2f(LocalW, LocalH),
			                           FSlateLayoutTransform(FVector2f(static_cast<float>(Pos.X * M.U + M.Offset.X),
			                                                           static_cast<float>(Pos.Y * M.U + M.Offset.Y)))),
			    Stops, Orientation, ESlateDrawEffect::None);
		};
		PaintVignette(FVector2D(0.0, 0.0), FVector2D(DesignW, 260.0), 0.34f * FadeOut, EOrientation::Orient_Vertical, false);
		PaintVignette(FVector2D(0.0, DesignH - 300.0), FVector2D(DesignW, 300.0), 0.42f * FadeOut, EOrientation::Orient_Vertical, true);
		PaintVignette(FVector2D(0.0, 0.0), FVector2D(300.0, DesignH), 0.30f * FadeOut, EOrientation::Orient_Horizontal, false);
		PaintVignette(FVector2D(DesignW - 300.0, 0.0), FVector2D(300.0, DesignH), 0.30f * FadeOut, EOrientation::Orient_Horizontal, true);
	}

	// 调色板校验：world.LoadingScreen.Swatch 1 时在左上角画一组已知色块。
	if (CVarLoadingScreenSwatch.GetValueOnGameThread() != 0)
	{
		const FLinearColor Swatches[] = {
		    FLinearColor(1.0f, 1.0f, 1.0f, 1.0f),      // 0 纯白
		    FLinearColor(1.0f, 0.0f, 0.0f, 1.0f),      // 1 纯红
		    FLinearColor(0.0f, 1.0f, 0.0f, 1.0f),      // 2 纯绿
		    FLinearColor(0.0f, 0.0f, 1.0f, 1.0f),      // 3 纯蓝
		    CLBlueHi,                                  // 4
		    CLInk,                                     // 5
		    CLYellow,                                  // 6
		    CLLime,                                    // 7
		    FLinearColor(1.0f, 1.0f, 1.0f, 0.5f),      // 8 白 50%
		    FLinearColor(0.0f, 0.0f, 0.0f, 0.5f),      // 9 黑 50%
		};
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Swatches); ++Index)
		{
			PaintBox(M, LFx, static_cast<float>(Index * 120), 0.0f, 118.0f, 118.0f, Swatches[Index]);
		}
	}

	return static_cast<int32>(LFx);
}

// ---------------------------------------------------------------------------
// 验收命令
// ---------------------------------------------------------------------------

namespace
{
	FString LoadingShotDirectory()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S52")));
	}

	UWorld* FindLoadingWorld()
	{
		if (GEngine != nullptr)
		{
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				if (Context.WorldType == EWorldType::Game || Context.WorldType == EWorldType::PIE)
				{
					if (Context.World() != nullptr && Context.World()->GetFirstPlayerController() != nullptr)
					{
						return Context.World();
					}
				}
			}
		}
		return nullptr;
	}

	/** world.loadingshot [Seconds=2.6] [Shot=1] [AutoQuit=1] */
	void HandleLoadingShotCommand(const TArray<FString>& Args, UWorld* World)
	{
		const float ShotAt = Args.Num() > 0 ? FCString::Atof(*Args[0]) : 2.6f;
		const bool bShot = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : true;
		const bool bAutoQuit = Args.Num() > 2 ? FCString::Atoi(*Args[2]) != 0 : true;

		UWorld* Target = World != nullptr ? World : FindLoadingWorld();
		if (Target == nullptr)
		{
			UE_LOG(LogFactoryLoadingScreen, Warning, TEXT("[S52] world.loadingshot: 找不到游戏世界"));
			return;
		}

		// 强制重启一个足够长的实例，保证截图时刻画面在播。
		UFactoryLoadingScreen::CancelAll();
		UFactoryLoadingScreen* Screen = UFactoryLoadingScreen::SpawnForWorld(Target, ShotAt + 2.0f);
		if (Screen == nullptr)
		{
			UE_LOG(LogFactoryLoadingScreen, Warning, TEXT("[S52] world.loadingshot: 加载界面创建失败（Slate/PC 未就绪）"));
			return;
		}

		struct FState
		{
			double Start = 0.0;
			bool bShot = true;
			bool bAutoQuit = true;
			float ShotAt = 2.6f;
			FString Dir;
			TWeakObjectPtr<UWorld> World;
		};
		TSharedPtr<FState> State = MakeShared<FState>();
		State->Start = FPlatformTime::Seconds();
		State->bShot = bShot;
		State->bAutoQuit = bAutoQuit;
		State->ShotAt = ShotAt;
		State->Dir = LoadingShotDirectory();
		State->World = Target;

		UE_LOG(LogFactoryLoadingScreen, Display, TEXT("[S52] world.loadingshot: shotAt=%.2f shot=%d autoQuit=%d dir=%s"), ShotAt,
		       bShot ? 1 : 0, bAutoQuit ? 1 : 0, *State->Dir);

		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
		    [State](float) -> bool
		    {
		        UWorld* W = State->World.Get();
		        if (W == nullptr)
		        {
		            W = FindLoadingWorld();
		            State->World = W;
		        }
		        if (W == nullptr)
		        {
		            return true;
		        }

		        const double Elapsed = FPlatformTime::Seconds() - State->Start;
		        if (State->bShot && Elapsed >= State->ShotAt)
		        {
		            IFileManager::Get().MakeDirectory(*State->Dir, true);
		            const FString Path = FPaths::Combine(
		                State->Dir, FString::Printf(TEXT("S52_loading_%02d.png"), FMath::RoundToInt(State->ShotAt)));
		            FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
		            UE_LOG(LogFactoryLoadingScreen, Display, TEXT("[S52] screenshot requested: %s"), *Path);
		            State->bShot = false;
		        }
		        if (Elapsed >= State->ShotAt + 0.9)
		        {
		            UE_LOG(LogFactoryLoadingScreen, Display, TEXT("[S52] world.loadingshot done"));
		            if (State->bAutoQuit)
		            {
		                GLog->Flush();
		                FPlatformMisc::RequestExit(true, TEXT("world.loadingshot"));
		            }
		            return false;
		        }
		        return true;
		    }));
	}

	void HandleLoadingSkipCommand(const TArray<FString>& Args, UWorld* World)
	{
		(void)Args;
		(void)World;
		UFactoryLoadingScreen::SkipAll();
	}

	FAutoConsoleCommandWithWorldAndArgs GLoadingShotCommand(
	    TEXT("world.loadingshot"),
	    TEXT("S52 验图：world.loadingshot [Seconds=2.6] [Shot=1] [AutoQuit=1] —— 播加载界面并在指定秒截图到 Saved/Screenshots/S52/。"),
	    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleLoadingShotCommand));

	FAutoConsoleCommandWithWorldAndArgs GLoadingSkipCommand(
	    TEXT("world.loadingskip"), TEXT("S52：跳过当前加载界面（快速淡出）。"),
	    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleLoadingSkipCommand));
}
