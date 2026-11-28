// world - S51 UI 特效内核实现：全屏覆盖层 + 文字故障 / 打字机 / 面板开机。
//
// 全部使用确定性伪随机（LCG）与固定时间基，截图可复现；不使用 FMath::Rand，
// 也不依赖 UMG 动画资产或 Tick 之外的任何系统。Off 档直接短路，减少动效档
// 只保留静态纹理与最短淡入（见 FactoryUI::Fx::Intensity）。
#include "FactoryUIEffects.h"

#include "FactoryUITheme.h"

#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Components/TextBlock.h"
#include "Components/Widget.h"
#include "Misc/ConfigCacheIni.h"
#include "Rendering/DrawElements.h"
#include "UObject/Package.h"
#include "Styling/CoreStyle.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldUIFx, Log, All);

namespace
{
const TCHAR* kFxConfigSection = TEXT("/Script/FactoryGame.UIFx");

/** 进程内单例：首次访问时从 GameUserSettings.ini 读，改档立即写回。 */
struct FFxState
{
	FactoryUI::EUIFxLevel Level = FactoryUI::EUIFxLevel::Standard;
	bool bReduceMotion = false;
	bool bLoaded = false;
};

FFxState& State()
{
	static FFxState S;
	if (!S.bLoaded)
	{
		S.bLoaded = true;
		int32 RawLevel = static_cast<int32>(FactoryUI::EUIFxLevel::Standard);
		if (GConfig != nullptr)
		{
			GConfig->GetInt(kFxConfigSection, TEXT("Level"), RawLevel, GGameUserSettingsIni);
			GConfig->GetBool(kFxConfigSection, TEXT("ReduceMotion"), S.bReduceMotion,
			                 GGameUserSettingsIni);
		}
		S.Level = static_cast<FactoryUI::EUIFxLevel>(FMath::Clamp(RawLevel, 0, 3));
	}
	return S;
}

void Persist()
{
	if (GConfig == nullptr)
	{
		return;
	}
	const FFxState& S = State();
	GConfig->SetInt(kFxConfigSection, TEXT("Level"), static_cast<int32>(S.Level), GGameUserSettingsIni);
	GConfig->SetBool(kFxConfigSection, TEXT("ReduceMotion"), S.bReduceMotion, GGameUserSettingsIni);
	GConfig->Flush(false, GGameUserSettingsIni);
}

/** 屏幕边缘的遥测刻度：顶部小竖线，长度随索引变化（不做动画）。 */
const FLinearColor FxCyan = FactoryUI::ColorAccent;
const FLinearColor FxAmber = FactoryUI::ColorAmber;
const FLinearColor FxRed = FactoryUI::ColorRed;

float EaseOutCubic(float T)
{
	const float Inv = 1.f - FMath::Clamp(T, 0.f, 1.f);
	return 1.f - Inv * Inv * Inv;
}

float EaseInOutCubic(float T)
{
	T = FMath::Clamp(T, 0.f, 1.f);
	return T < 0.5f ? 4.f * T * T * T : 1.f - FMath::Pow(-2.f * T + 2.f, 3.f) * 0.5f;
}

FLinearColor WithAlpha(FLinearColor Color, float Alpha)
{
	Color.A = FMath::Clamp(Alpha, 0.f, 1.f);
	return Color;
}

/** 存活的特效层（弱引用；NativeDestruct 里移除）。 */
TArray<TWeakObjectPtr<UFactoryUIEffectLayer>>& LiveLayers()
{
	static TArray<TWeakObjectPtr<UFactoryUIEffectLayer>> Layers;
	return Layers;
}
} // namespace

// ---------------------------------------------------------------------------
// FactoryUI::Fx —— 档位 / 减少动效 / 确定性随机
// ---------------------------------------------------------------------------

namespace FactoryUI
{
namespace Fx
{
EUIFxLevel GetLevel()
{
	return State().Level;
}

bool SetLevel(EUIFxLevel Level, bool bSave)
{
	const EUIFxLevel Clamped =
	    static_cast<EUIFxLevel>(FMath::Clamp(static_cast<int32>(Level), 0, 3));
	FFxState& S = State();
	const bool bChanged = S.Level != Clamped;
	S.Level = Clamped;
	if (bSave)
	{
		Persist();
	}
	UE_LOG(LogWorldUIFx, Display, TEXT("[S51] uifx level -> %s (%d)"), *LevelLabel(Clamped),
	       static_cast<int32>(Clamped));
	return bChanged;
}

EUIFxLevel CycleLevel(int32 Delta)
{
	const int32 Next =
	    (static_cast<int32>(GetLevel()) + Delta + 4) % 4;
	SetLevel(static_cast<EUIFxLevel>(Next));
	return GetLevel();
}

bool ReduceMotion()
{
	return State().bReduceMotion;
}

void SetReduceMotion(bool bInReduce, bool bSave)
{
	FFxState& S = State();
	S.bReduceMotion = bInReduce;
	if (bSave)
	{
		Persist();
	}
	UE_LOG(LogWorldUIFx, Display, TEXT("[S51] uifx reduceMotion -> %s"),
	       bInReduce ? TEXT("on") : TEXT("off"));
}

FString LevelLabel(EUIFxLevel Level)
{
	switch (Level)
	{
	case EUIFxLevel::Off:
		return TEXT("关");
	case EUIFxLevel::Restrained:
		return TEXT("克制");
	case EUIFxLevel::Standard:
		return TEXT("标准");
	case EUIFxLevel::Aggressive:
		return TEXT("激进");
	}
	return TEXT("标准");
}

FString SummaryLine()
{
	return FString::Printf(TEXT("level=%s(%d) reduce=%s intensity=%.2f"),
	                       *LevelLabel(GetLevel()), static_cast<int32>(GetLevel()),
	                       ReduceMotion() ? TEXT("on") : TEXT("off"),
	                       static_cast<double>(Intensity()));
}

float Intensity()
{
	float Value = 1.f;
	switch (GetLevel())
	{
	case EUIFxLevel::Off:
		Value = 0.f;
		break;
	case EUIFxLevel::Restrained:
		Value = 0.45f;
		break;
	case EUIFxLevel::Standard:
		Value = 1.f;
		break;
	case EUIFxLevel::Aggressive:
		Value = 1.25f;
		break;
	}
	if (ReduceMotion() && Value > 0.f)
	{
		Value *= 0.35f;
	}
	return Value;
}

uint32 HashStep(uint32& Seed)
{
	Seed = Seed * 1664525u + 1013904223u;
	return Seed;
}

float Rand01(uint32& Seed)
{
	return static_cast<float>(HashStep(Seed) >> 8) / 16777216.0f;
}

int32 RandRange(uint32& Seed, int32 Min, int32 Max)
{
	if (Max <= Min)
	{
		return Min;
	}
	const int32 Span = Max - Min + 1;
	return Min + static_cast<int32>(Rand01(Seed) * static_cast<float>(Span)) % Span;
}

float Pulse(float TimeSeconds, float Hz)
{
	return 0.5f - 0.5f * FMath::Cos(TimeSeconds * Hz * 6.2831853f);
}
} // namespace Fx
} // namespace FactoryUI

// ---------------------------------------------------------------------------
// UFactoryUIEffectLayer
// ---------------------------------------------------------------------------

UFactoryUIEffectLayer* UFactoryUIEffectLayer::Create(UObject* Outer, const TCHAR* Name)
{
	UFactoryUIEffectLayer* Layer =
	    NewObject<UFactoryUIEffectLayer>(Outer != nullptr ? Outer : GetTransientPackage(),
	                                     StaticClass(), FName(Name), RF_Transient);
	if (Layer == nullptr)
	{
		return nullptr;
	}
	if (Layer->WidgetTree == nullptr)
	{
		Layer->WidgetTree = NewObject<UWidgetTree>(Layer, TEXT("WidgetTree"));
	}
	Layer->Initialize();
	Layer->SetVisibility(ESlateVisibility::HitTestInvisible);
	return Layer;
}

void UFactoryUIEffectLayer::NativeOnInitialized()
{
	Super::NativeOnInitialized();

	if (WidgetTree == nullptr)
	{
		WidgetTree = NewObject<UWidgetTree>(this, TEXT("WidgetTree"));
	}
	if (WidgetTree != nullptr && WidgetTree->RootWidget == nullptr)
	{
		// 透明的根 Canvas 只为让本控件有可绘制的 Slate 本体；实际内容全在 NativePaint。
		UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(
		    UCanvasPanel::StaticClass(), TEXT("FxRootCanvas"));
		WidgetTree->RootWidget = Root;
	}
	SetVisibility(ESlateVisibility::HitTestInvisible);
	LiveLayers().AddUnique(this);
}

void UFactoryUIEffectLayer::NativeDestruct()
{
	LiveLayers().RemoveAll(
	    [this](const TWeakObjectPtr<UFactoryUIEffectLayer>& Entry) { return Entry.Get() == this; });
	Super::NativeDestruct();
}

FactoryUI::EUIFxLevel UFactoryUIEffectLayer::GetLevel() const
{
	return FactoryUI::Fx::GetLevel();
}

void UFactoryUIEffectLayer::SetWarning(bool bInWarning)
{
	bWarning = bInWarning;
}

void UFactoryUIEffectLayer::NotifyAlert(const FLinearColor& Color, float Duration)
{
	if (FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		return;
	}
	AlertColor = Color;
	AlertDuration = FMath::Max(0.2f, Duration);
	AlertElapsed = 0.f;
}

void UFactoryUIEffectLayer::PlayBoot(float Duration)
{
	if (FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		return;
	}
	BootDuration = FMath::Max(0.2f, Duration);
	BootElapsed = 0.f;
}

void UFactoryUIEffectLayer::PlayWipe(float Duration)
{
	if (FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		return;
	}
	WipeDuration = FMath::Max(0.2f, Duration);
	WipeElapsed = 0.f;
}

void UFactoryUIEffectLayer::CancelWipe()
{
	// 直接把 wipe 置为「未播放」，不画任何残留黑幕。
	WipeElapsed = -1.f;
	WipeDuration = 0.f;
}

void UFactoryUIEffectLayer::PlayBurst(const FVector2D& AbsPos, const FVector2D& AbsSize, const FLinearColor& Color, float Duration)
{
	if (FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		return;
	}
	BurstAbsPos = AbsPos;
	BurstAbsSize = AbsSize;
	BurstColor = Color;
	BurstDuration = FactoryUI::Fx::ReduceMotion() ? Duration * 0.5f : Duration;
	BurstElapsed = 0.f;
}

void UFactoryUIEffectLayer::BurstAllAt(const FVector2D& AbsPos, const FVector2D& AbsSize, const FLinearColor& Color, float Duration)
{
	for (const TWeakObjectPtr<UFactoryUIEffectLayer>& Entry : LiveLayers())
	{
		if (UFactoryUIEffectLayer* Layer = Entry.Get())
		{
			Layer->PlayBurst(AbsPos, AbsSize, Color, Duration);
		}
	}
}

float UFactoryUIEffectLayer::GetWipeProgress() const
{
	if (WipeElapsed < 0.f || WipeDuration <= 0.f)
	{
		return 0.f;
	}
	return FMath::Clamp(WipeElapsed / WipeDuration, 0.f, 1.f);
}

bool UFactoryUIEffectLayer::IsWipePlaying() const
{
	return WipeElapsed >= 0.f && WipeElapsed < WipeDuration;
}

void UFactoryUIEffectLayer::AlertAll(const FLinearColor& Color, float Duration)
{
	for (const TWeakObjectPtr<UFactoryUIEffectLayer>& Entry : LiveLayers())
	{
		if (UFactoryUIEffectLayer* Layer = Entry.Get())
		{
			Layer->NotifyAlert(Color, Duration);
		}
	}
}

void UFactoryUIEffectLayer::BootAll(float Duration)
{
	for (const TWeakObjectPtr<UFactoryUIEffectLayer>& Entry : LiveLayers())
	{
		if (UFactoryUIEffectLayer* Layer = Entry.Get())
		{
			Layer->PlayBoot(Duration);
		}
	}
}

void UFactoryUIEffectLayer::WipeAll(float Duration)
{
	for (const TWeakObjectPtr<UFactoryUIEffectLayer>& Entry : LiveLayers())
	{
		if (UFactoryUIEffectLayer* Layer = Entry.Get())
		{
			Layer->PlayWipe(Duration);
		}
	}
}

void UFactoryUIEffectLayer::CancelWipeAll()
{
	for (const TWeakObjectPtr<UFactoryUIEffectLayer>& Entry : LiveLayers())
	{
		if (UFactoryUIEffectLayer* Layer = Entry.Get())
		{
			Layer->CancelWipe();
		}
	}
}

int32 UFactoryUIEffectLayer::GetLiveLayerCount()
{
	LiveLayers().RemoveAll(
	    [](const TWeakObjectPtr<UFactoryUIEffectLayer>& Entry) { return !Entry.IsValid(); });
	return LiveLayers().Num();
}

void UFactoryUIEffectLayer::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	// S51h2：悬停爆散计时。
	if (BurstElapsed >= 0.f)
	{
		BurstElapsed += InDeltaTime;
		if (BurstElapsed >= BurstDuration)
		{
			BurstElapsed = -1.f;
		}
	}
	Super::NativeTick(MyGeometry, InDeltaTime);
}

int32 UFactoryUIEffectLayer::NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
                                         const FSlateRect& MyCullingRect,
                                         FSlateWindowElementList& OutDrawElements, int32 LayerId,
                                         const FWidgetStyle& InWidgetStyle,
                                         bool bParentEnabled) const
{
	const int32 BaseLayer =
	    Super::NativePaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements, LayerId,
	                       InWidgetStyle, bParentEnabled);

	// 按需求：游戏界面的全屏特殊效果（角标刻度 / 数据条码 / 噪点 / 警报脉冲与撕裂 /
	// 开机像素揭开 / 转场 wipe）已全部移除；特效层保留为空壳，调用方无需改。
	return BaseLayer;
}

// ---------------------------------------------------------------------------
// FFactoryUIGlitchText
// ---------------------------------------------------------------------------

void FFactoryUIGlitchText::Bind(UTextBlock* InText, uint32 InSeed)
{
	Text = InText;
	Seed = InSeed != 0u ? InSeed : 1u;
	bCaptured = false;
	bActive = false;
	Elapsed = 0.f;
	Duration = 0.f;
	// 绑定时立刻抓一次；之后不在故障期时持续跟踪宿主改写的文本。
	if (Text.IsValid())
	{
		CaptureSource();
	}
}

void FFactoryUIGlitchText::CaptureSource()
{
	UTextBlock* T = Text.Get();
	if (T == nullptr)
	{
		return;
	}
	Source = T->GetText().ToString();
	SourceColor = T->GetColorAndOpacity();
	SourceShadowOffset = T->GetShadowOffset();
	SourceShadowColor = T->GetShadowColorAndOpacity();
	bCaptured = true;
}

void FFactoryUIGlitchText::ApplyRestore()
{
	UTextBlock* T = Text.Get();
	if (T == nullptr || !bCaptured)
	{
		return;
	}
	T->SetText(FText::FromString(Source));
	T->SetColorAndOpacity(SourceColor);
	T->SetShadowOffset(SourceShadowOffset);
	T->SetShadowColorAndOpacity(SourceShadowColor);
	T->SetRenderTranslation(FVector2D::ZeroVector);
	T->SetRenderOpacity(1.f);
}

void FFactoryUIGlitchText::SetEnabled(bool bInEnabled)
{
	bEnabled = bInEnabled;
	if (!bEnabled)
	{
		Reset();
	}
}

void FFactoryUIGlitchText::SetIdleGlitch(float InInterval, float InStrength)
{
	IdleInterval = FMath::Max(0.f, InInterval);
	IdleClock = 0.f;
	if (IdleInterval > 0.f)
	{
		IdleStrength = FMath::Clamp(InStrength, 0.f, 1.f);
	}
}

void FFactoryUIGlitchText::Trigger(float InStrength, float InDuration)
{
	if (!bEnabled || !Text.IsValid() ||
	    FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		return;
	}
	if (!bCaptured)
	{
		CaptureSource();
	}
	const bool bReduce = FactoryUI::Fx::ReduceMotion();
	const float LevelScale =
	    FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Restrained ? 0.4f : 1.f;
	Strength = FMath::Clamp(InStrength * LevelScale * (bReduce ? 0.5f : 1.f), 0.f, 1.f);
	Duration = FMath::Max(0.08f, InDuration * (bReduce ? 0.5f : 1.f));
	Elapsed = 0.f;
	PhaseClock = 0.f;
	bActive = true;
}

void FFactoryUIGlitchText::Reset()
{
	if (bCaptured)
	{
		ApplyRestore();
	}
	bActive = false;
	Elapsed = 0.f;
	Strength = 0.f;
	Duration = 0.f;
}

void FFactoryUIGlitchText::Tick(float DeltaSeconds)
{
	UTextBlock* T = Text.Get();
	if (T == nullptr)
	{
		return;
	}
	if (!bEnabled || FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		if (bActive)
		{
			Reset();
		}
		return;
	}
	if (!bCaptured)
	{
		CaptureSource();
	}

	const float Dt = FMath::Clamp(DeltaSeconds, 0.f, 0.1f);

	if (!bActive && IdleInterval > 0.f)
	{
		IdleClock += Dt;
		if (IdleClock >= IdleInterval)
		{
			IdleClock = 0.f;
			Trigger(IdleStrength, 0.26f);
		}
	}

	if (!bActive)
	{
		// 宿主每帧可能在改写文本（HUD 状态行），静默期保持 Source 同步。
		const FString Live = T->GetText().ToString();
		if (Live != Source)
		{
			CaptureSource();
		}
		return;
	}

	Elapsed += Dt;
	PhaseClock += Dt;
	if (Elapsed >= Duration)
	{
		Reset();
		return;
	}

	const float Fade = 1.f - FMath::Clamp(Elapsed / Duration, 0.f, 1.f);
	const float Amp = Strength * Fade;
	const uint32 Phase = static_cast<uint32>(PhaseClock * 22.f);
	uint32 R = Seed ^ (Phase * 2654435761u);

	// 位移抖动（1–3 px）
	const float Dx = (FactoryUI::Fx::Rand01(R) * 2.f - 1.f) * (1.f + 3.f * Amp);
	const float Dy = (FactoryUI::Fx::Rand01(R) * 2.f - 1.f) * (1.f + 1.5f * Amp);
	T->SetRenderTranslation(FVector2D(Dx, Dy));

	// 色散：洋红阴影 + 青色高光交替
	const float Off = 1.0f + 2.6f * Amp;
	T->SetShadowOffset(FVector2D(Off, -Off * 0.35f));
	T->SetShadowColorAndOpacity(FLinearColor(1.f, 0.15f, 0.55f, 0.85f * Fade));
	if ((Phase % 5) == 0)
	{
		T->SetColorAndOpacity(FSlateColor(FLinearColor(0.65f, 0.95f, 1.f, 1.f)));
	}
	else
	{
		T->SetColorAndOpacity(SourceColor);
	}

	// 字符替换：每帧替换少量字符，形成「数据在跳」的感觉。
	if (Amp > 0.18f && Source.Len() > 0)
	{
		static const TCHAR* Glyphs = TEXT("#%&*+=<>|01");
		const int32 GlyphCount = 11;
		FString Out = Source;
		const int32 Count = FMath::Clamp(Source.Len() / 14, 1, 5);
		for (int32 I = 0; I < Count; ++I)
		{
			const int32 Index = FactoryUI::Fx::RandRange(R, 0, Out.Len() - 1);
			if (Out[Index] == TCHAR(' ') || Out[Index] == TCHAR('\n'))
			{
				continue;
			}
			Out[Index] = Glyphs[FactoryUI::Fx::RandRange(R, 0, GlyphCount - 1)];
		}
		if (Out != Source)
		{
			T->SetText(FText::FromString(Out));
		}
	}
	else
	{
		T->SetText(FText::FromString(Source));
	}
}

// ---------------------------------------------------------------------------
// FFactoryUITypewriter
// ---------------------------------------------------------------------------

void FFactoryUITypewriter::Bind(UTextBlock* InText, float InCharsPerSecond, const FString& InCursor)
{
	Text = InText;
	CharsPerSecond = FMath::Max(4.f, InCharsPerSecond);
	Cursor = InCursor;
	bRunning = false;
	Elapsed = 0.f;
	VisibleChars = 0;
	FullText.Reset();
}

void FFactoryUITypewriter::Start(const FString& InFullText)
{
	if (!Text.IsValid())
	{
		return;
	}
	FullText = InFullText.IsEmpty() ? Text->GetText().ToString() : InFullText;
	if (FullText.IsEmpty())
	{
		return;
	}
	if (FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		Complete();
		return;
	}
	Elapsed = 0.f;
	VisibleChars = 0;
	bRunning = true;
	Text->SetText(FText::FromString(Cursor));
}

void FFactoryUITypewriter::StartCurrent()
{
	if (Text.IsValid())
	{
		Start(Text->GetText().ToString());
	}
}

void FFactoryUITypewriter::Tick(float DeltaSeconds)
{
	if (!bRunning || !Text.IsValid())
	{
		return;
	}
	if (FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		Complete();
		return;
	}

	// 低帧率（无头截图/卡顿）下也要按真实时间推进：0.25s 上限既能吸收单帧卡顿，
	// 又不至于像 0.1 那样把 5fps 的逐字速度砍半（截图里只会露出两三个字）。
	Elapsed += FMath::Clamp(DeltaSeconds, 0.f, 0.25f);
	const float Speed = CharsPerSecond * (FactoryUI::Fx::ReduceMotion() ? 2.2f : 1.f);
	const int32 Target =
	    FMath::Clamp(static_cast<int32>(Elapsed * Speed), 0, FullText.Len());
	if (Target >= FullText.Len())
	{
		Complete();
		return;
	}

	const bool bBlink = FMath::Fmod(Elapsed, 0.8f) < 0.5f;
	if (Target != VisibleChars || bBlink != bCursorVisible)
	{
		VisibleChars = Target;
		bCursorVisible = bBlink;
		FString Shown = FullText.Left(VisibleChars);
		if (bBlink)
		{
			Shown += Cursor;
		}
		Text->SetText(FText::FromString(Shown));
	}
}

void FFactoryUITypewriter::Complete()
{
	VisibleChars = FullText.Len();
	bRunning = false;
	if (UTextBlock* T = Text.Get())
	{
		T->SetText(FText::FromString(FullText));
	}
}

void FFactoryUITypewriter::Reset()
{
	bRunning = false;
	Elapsed = 0.f;
	VisibleChars = FullText.Len();
	if (UTextBlock* T = Text.Get(); T != nullptr && !FullText.IsEmpty())
	{
		T->SetText(FText::FromString(FullText));
	}
}

// ---------------------------------------------------------------------------
// FFactoryUIBootIn
// ---------------------------------------------------------------------------

void FFactoryUIBootIn::Bind(UWidget* InWidget, float InDuration, float InSlidePixels)
{
	Widget = InWidget;
	Duration = FMath::Max(0.05f, InDuration);
	SlidePixels = FMath::Max(0.f, InSlidePixels);
	Elapsed = 0.f;
	Delay = 0.f;
	bPlaying = false;
}

void FFactoryUIBootIn::Play(float InDelay)
{
	UWidget* Target = Widget.Get();
	if (Target == nullptr)
	{
		return;
	}
	if (FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		FinishNow();
		return;
	}
	if (FactoryUI::Fx::ReduceMotion())
	{
		Duration = FMath::Min(Duration, 0.16f);
		SlidePixels *= 0.4f;
	}
	Elapsed = 0.f;
	Delay = FMath::Max(0.f, InDelay);
	bPlaying = Delay <= 0.f;
	if (bPlaying)
	{
		Target->SetRenderOpacity(0.f);
		Target->SetRenderTranslation(FVector2D(0.f, SlidePixels));
	}
}

void FFactoryUIBootIn::Tick(float DeltaSeconds)
{
	if (!bPlaying && Delay <= 0.f)
	{
		return;
	}
	UWidget* Target = Widget.Get();
	if (Target == nullptr)
	{
		bPlaying = false;
		Delay = 0.f;
		return;
	}
	if (FactoryUI::Fx::GetLevel() == FactoryUI::EUIFxLevel::Off)
	{
		FinishNow();
		return;
	}

	const float Dt = FMath::Clamp(DeltaSeconds, 0.f, 0.1f);
	if (Delay > 0.f)
	{
		Delay -= Dt;
		if (Delay > 0.f)
		{
			return;
		}
		Target->SetRenderOpacity(0.f);
		Target->SetRenderTranslation(FVector2D(0.f, SlidePixels));
	}
	if (!bPlaying)
	{
		bPlaying = true;
	}

	Elapsed += Dt;
	const float T = FMath::Clamp(Elapsed / Duration, 0.f, 1.f);
	const float Ease = EaseOutCubic(T);
	Target->SetRenderOpacity(Ease);
	Target->SetRenderTranslation(FVector2D(0.f, (1.f - Ease) * SlidePixels));
	if (T >= 1.f)
	{
		FinishNow();
	}
}

void FFactoryUIBootIn::FinishNow()
{
	bPlaying = false;
	Delay = 0.f;
	Elapsed = 0.f;
	if (UWidget* Target = Widget.Get())
	{
		Target->SetRenderOpacity(1.f);
		Target->SetRenderTranslation(FVector2D::ZeroVector);
	}
}

// ---------------------------------------------------------------------------
// S51h：像素扩散内核（图形写实主义的动效语言）
// ---------------------------------------------------------------------------
namespace
{
	// 每个格子有一个固定的哈希噪声（同一 Seed 下不随帧变化），决定它在哪一刻被覆盖。
	float PixelCellNoise(uint32 Seed, int32 Col, int32 Row)
	{
		uint32 H = Seed ^ (static_cast<uint32>(Col) * 0x9E3779B1u) ^ (static_cast<uint32>(Row) * 0x85EBCA77u);
		H ^= H >> 15;
		H *= 0x2C1B3C6Du;
		H ^= H >> 12;
		H *= 0x297A2D39u;
		H ^= H >> 15;
		return static_cast<float>(H & 0x00FFFFFFu) / 16777216.0f;
	}
}

void FactoryUI::Fx::PaintPixelDissolve(FSlateWindowElementList& OutDrawElements, int32 Layer,
                                       const FGeometry& AllottedGeometry, const FVector2D& LocalSize,
                                       float Cover, const FLinearColor& Ink, const FLinearColor& Edge,
                                       float CellSize, uint32 Seed)
{
	const float W = static_cast<float>(LocalSize.X);
	const float H = static_cast<float>(LocalSize.Y);
	if (W <= 1.f || H <= 1.f || Cover <= 0.002f || Ink.A <= 0.001f)
	{
		return;
	}
	const FSlateBrush* WhiteBrush = FCoreStyle::Get().GetBrush("WhiteBrush");
	if (Cover >= 0.995f)
	{
		FSlateDrawElement::MakeBox(OutDrawElements, static_cast<uint32>(FMath::Max(0, Layer)),
		                           AllottedGeometry.ToPaintGeometry(LocalSize, FSlateLayoutTransform(FVector2D::ZeroVector)),
		                           WhiteBrush, ESlateDrawEffect::None, Ink);
		return;
	}
	const float Cell = FMath::Max(6.0f, CellSize);
	const int32 Cols = FMath::CeilToInt(W / Cell);
	const int32 Rows = FMath::CeilToInt(H / Cell);
	const float Front = 0.07f; // 前沿宽度（阈值单位）
	const float Dot = Cell * 0.34f;
	for (int32 Row = 0; Row < Rows; ++Row)
	{
		for (int32 Col = 0; Col < Cols; ++Col)
		{
			// 阈值 = 哈希 0.3 + 左上→右下偏置 0.7：前沿以斜向推进，哈希只让边缘参差。
			const float Bias = 0.5f * (static_cast<float>(Col) / FMath::Max(1, Cols) +
			                           static_cast<float>(Row) / FMath::Max(1, Rows));
			const float Threshold = 0.3f * PixelCellNoise(Seed, Col, Row) + 0.7f * Bias;
			if (Cover < Threshold)
			{
				continue;
			}
			const FVector2D Pos(static_cast<double>(Col) * Cell, static_cast<double>(Row) * Cell);
			if (Cover >= Threshold + Front)
			{
				FSlateDrawElement::MakeBox(OutDrawElements, static_cast<uint32>(FMath::Max(0, Layer)),
				                           AllottedGeometry.ToPaintGeometry(FVector2D(Cell + 0.5, Cell + 0.5), FSlateLayoutTransform(Pos)),
				                           WhiteBrush, ESlateDrawEffect::None, Ink);
			}
			else
			{
				// 前沿：只亮格子中心的一个小方块，像素正在扩散。
				const FVector2D DotPos = Pos + FVector2D(Cell - Dot, Cell - Dot) * 0.5;
				FSlateDrawElement::MakeBox(OutDrawElements, static_cast<uint32>(FMath::Max(0, Layer)),
				                           AllottedGeometry.ToPaintGeometry(FVector2D(Dot, Dot), FSlateLayoutTransform(DotPos)),
				                           WhiteBrush, ESlateDrawEffect::None, Edge);
			}
		}
	}
}

void FactoryUI::Fx::PaintPanelPixelReveal(FSlateWindowElementList& OutDrawElements, int32 Layer,
                                          const FGeometry& AllottedGeometry, float Elapsed, float Duration)
{
	if (Elapsed < 0.f || Duration <= 0.f || GetLevel() == EUIFxLevel::Off)
	{
		return;
	}
	const float T = FMath::Clamp(Elapsed / Duration, 0.f, 1.f);
	const float Cover = (1.f - T) * (1.f - T) * (1.f - T); // 1 → 0，ease-out
	// 面板 = 暗色格子逐格熄灭，前沿是青色像素。
	PaintPixelDissolve(OutDrawElements, Layer, AllottedGeometry, AllottedGeometry.GetLocalSize(), Cover,
	                   FLinearColor(0.010f, 0.016f, 0.022f, 0.96f),
	                   WithAlpha(FxCyan, 0.9f), 14.f, 0x51a7u);
}
