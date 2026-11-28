// world - S51 UI 特效内核（「遥测粗野 / Marathon」动效层）。
//
// 设计稿 game/22 UI 原创设计.md 定的语言：遥测刻度、故障切片、开机扫描、
// 转场 wipe、打字机 toast、面板 boot-in。所有效果都是纯 Slate 自绘 + 属性动画，
// 不需要 UMG 动画资产，也不改任何既有面板的布局与文本。
// 注：全屏横向扫描线 / 滚动扫描带 / 开场色卡闪屏 / 暗角，以及其余全屏特效（角标刻度、
// 数据条码、噪点、警报脉冲与撕裂、开机扫描、转场 wipe）均已按需求移除；特效层保留空壳接口。
//
// 三个层级：
//   1) UFactoryUIEffectLayer  —— 全屏覆盖层（NativePaint）。挂在 HUD / 菜单的根 Canvas 上，
//      ZOrder 拉到最上、Visibility=HitTestInvisible，不挡输入。
//   2) FFactoryUIGlitchText   —— 给任意 UTextBlock 加故障色散/字符替换（宿主每帧 Tick）。
//   3) FFactoryUITypewriter   —— 逐字显示 + 光标（toast / 开机自检行）。
//      FFactoryUIBootIn       —— 控件淡入 + 轻微上移（面板打开）。
//
// 统一开关：FactoryUI::Fx::GetLevel()（Off/Restrained/Standard/Aggressive）与
// ReduceMotion。所有动画辅助在 Tick 里自己检查 Off（直接复位到静默态），宿主不必重复判断。
//
// 用法（HUD）：
//   FxLayer = UFactoryUIEffectLayer::Create(this, TEXT("HudFxLayer"));
//   if (UCanvasPanelSlot* FxSlot = RootCanvas->AddChildToCanvas(FxLayer)) {
//       FxSlot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
//       FxSlot->SetOffsets(FMargin(0.f)); FxSlot->SetZOrder(9000);
//   }
//   FxLayer->NotifyAlert(); FxLayer->PlayBoot(); FxLayer->PlayWipe();
//
// 全局广播（控制台/任意系统触发所有存活层）：UFactoryUIEffectLayer::AlertAll() 等。
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Styling/SlateColor.h"
#include "Layout/Geometry.h"
#include "Rendering/DrawElements.h"

#include "FactoryUIEffects.generated.h"

class UTextBlock;
class UWidget;

/** S51：UI 特效档位。Off 关闭全部覆盖层与动效；默认 Standard。 */
namespace FactoryUI
{
enum class EUIFxLevel : uint8
{
	Off = 0,
	Restrained = 1,
	Standard = 2,
	Aggressive = 3,
};

namespace Fx
{
	/** 当前档位（进程内单例；首次访问从 GameUserSettings.ini 读）。 */
	FACTORYGAME_API EUIFxLevel GetLevel();
	/** 设置档位；bSave=true 时写 ini。返回是否发生变化。 */
	FACTORYGAME_API bool SetLevel(EUIFxLevel Level, bool bSave = true);
	/** 循环切换（Delta 一般为 +1 / -1），返回新档位。 */
	FACTORYGAME_API EUIFxLevel CycleLevel(int32 Delta = 1);

	/** 「减少动效」：关掉噪点/角色抖动，只保留最短的淡入与静态纹理。 */
	FACTORYGAME_API bool ReduceMotion();
	FACTORYGAME_API void SetReduceMotion(bool bInReduce, bool bSave = true);

	/** 「关」/「克制」/「标准」/「激进」。 */
	FACTORYGAME_API FString LevelLabel(EUIFxLevel Level);
	/** 一行现状："level=标准 reduce=关 intensity=1.00"（控制台/验收日志用）。 */
	FACTORYGAME_API FString SummaryLine();

	/** 0（关）–1（标准）–1.25（激进）；减少动效时乘 0.35。 */
	FACTORYGAME_API float Intensity();

	/** 确定性 LCG：截图与自动验收要可复现，不要用 FMath::Rand。 */
	FACTORYGAME_API uint32 HashStep(uint32& State);
	FACTORYGAME_API float Rand01(uint32& State);
	FACTORYGAME_API int32 RandRange(uint32& State, int32 Min, int32 Max);

	/** 平滑脉冲 0–1（Hz 次/秒），给「产线心跳」这类呼吸用。 */
	FACTORYGAME_API float Pulse(float TimeSeconds, float Hz);

	// S51h 像素扩散：把 LocalSize 切成 CellSize 方格，每格有固定哈希阈值；Cover∈[0,1] 越大覆盖的格子越多，
	// 覆盖前沿的格子只亮中心一个 Edge 色小方块。Cover≥0.995 时整块盖满。
	FACTORYGAME_API void PaintPixelDissolve(FSlateWindowElementList& OutDrawElements, int32 Layer,
	                                        const FGeometry& AllottedGeometry, const FVector2D& LocalSize,
	                                        float Cover, const FLinearColor& Ink, const FLinearColor& Edge,
	                                        float CellSize, uint32 Seed);
	// 面板打开时的像素揭开：Elapsed<0 不画；0..Duration 内暗色格子逐个熄灭（Off 档不画）。
	FACTORYGAME_API void PaintPanelPixelReveal(FSlateWindowElementList& OutDrawElements, int32 Layer,
	                                           const FGeometry& AllottedGeometry, float Elapsed, float Duration);
} // namespace Fx
} // namespace FactoryUI

/**
 * S51 全屏特效层。按需求已停用全部屏幕特效：NativePaint 不再绘制任何内容，
 * 只保留 PlayBoot / PlayWipe / NotifyAlert 等空壳接口供 HUD / 菜单调用。
 *
 * 挂在 HUD 根 Canvas 上时建议 ZOrder 9000（高于所有面板），并让它是 RootCanvas 的最后一个子项；
 * 菜单里同理挂在 RootCanvas 上（主菜单的 0.62 遮罩之上）。
 */
UCLASS()
class FACTORYGAME_API UFactoryUIEffectLayer : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeOnInitialized() override;
	virtual void NativeDestruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
	                          const FSlateRect& MyCullingRect,
	                          FSlateWindowElementList& OutDrawElements, int32 LayerId,
	                          const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;

	/**
	 * 创建并初始化（Outer 一般是宿主 UUserWidget）。不 AddToViewport；
	 * 不依赖 Player/Slate 也能建（无头预检安全）。
	 */
	static UFactoryUIEffectLayer* Create(UObject* Outer, const TCHAR* Name = TEXT("UIFxLayer"));

	/** 当前全局档位（层本身不持有独立档位，改 set 立即对所有层生效）。 */
	FactoryUI::EUIFxLevel GetLevel() const;

	/** 警报脉冲：全屏淡色 + 若干撕裂带，Duration 秒内衰减。 */
	void NotifyAlert(const FLinearColor& Color, float Duration = 1.1f);
	/** 开机扫描：一条亮线从上到下扫过，带 60 px 余辉。 */
	void PlayBoot(float Duration = 0.9f);
	/** 转场 wipe：黑色从左向右盖住（约 45% 时整屏最黑），宿主在最黑处切界面。 */
	void PlayWipe(float Duration = 0.5f);
	/** 立即中止 wipe（截图/过场被跳过时用，不残留黑幕）。 */
	void CancelWipe();

	/** S51h2：悬停爆散——按钮矩形（绝对坐标）四边向外飞出一簇荧光像素粒子，默认 0.30 s。 */
	void PlayBurst(const FVector2D& AbsPos, const FVector2D& AbsSize, const FLinearColor& Color, float Duration = 0.30f);

	/** wipe 进度 0–1（未播放时返回 0）；宿主可用它在最黑处切屏。 */
	float GetWipeProgress() const;
	bool IsWipePlaying() const;
	bool IsBooting() const { return BootElapsed >= 0.f && BootElapsed < BootDuration; }
	bool IsAlerting() const { return AlertElapsed >= 0.f && AlertElapsed < AlertDuration; }

	/** 警报是否处于激活状态（宿主可据此让其它 UI 一起变色，例如警告边框）。 */
	void SetWarning(bool bInWarning);
	bool IsWarning() const { return bWarning; }

	// ---- 全局广播：对当前所有存活的特效层同时触发（控制台 / 声音系统 / 战斗系统）----
	static void AlertAll(const FLinearColor& Color = FLinearColor(1.0f, 0.24f, 0.50f, 1.0f),
	                     float Duration = 1.1f);
	static void BootAll(float Duration = 0.9f);
	static void WipeAll(float Duration = 0.5f);
	/** 广播：立即中止所有层上的 wipe。 */
	static void CancelWipeAll();
	/** 广播：在所有层上按绝对矩形播一次悬停爆散（菜单按钮 hover 用）。 */
	static void BurstAllAt(const FVector2D& AbsPos, const FVector2D& AbsSize, const FLinearColor& Color, float Duration = 0.30f);
	static int32 GetLiveLayerCount();

private:
	float TimeSeconds = 0.f;
	bool bWarning = false;

	float AlertElapsed = -1.f;
	float AlertDuration = 0.f;
	FLinearColor AlertColor = FLinearColor(1.0f, 0.24f, 0.50f, 1.0f);

	float BootElapsed = -1.f;
	float BootDuration = 0.f;

	float WipeElapsed = -1.f;
	float WipeDuration = 0.f;

	FVector2D BurstAbsPos = FVector2D::ZeroVector;
	FVector2D BurstAbsSize = FVector2D::ZeroVector;
	FLinearColor BurstColor = FLinearColor(0.78f, 1.00f, 0.16f, 1.0f);
	float BurstElapsed = -1.f;
	float BurstDuration = 0.30f;

	uint32 NoiseSeed = 0x51f00d1u;
	uint32 SliceSeed = 0x0badf00du;
};

/**
 * S51 文字故障：轻微位移 + 青/洋红双色阴影（做色散）+ 偶发字符替换。
 * 不改字号、不改布局；结束后逐项还原（含宿主设置的颜色/阴影）。
 *
 * 宿主每帧调用 Tick(DeltaSeconds)；Off 档自动复位，减少动效档只做一次极短闪。
 */
struct FFactoryUIGlitchText
{
	void Bind(UTextBlock* InText, uint32 InSeed = 0x9e3779b9u);
	bool IsBound() const { return Text.IsValid(); }
	UTextBlock* GetText() const { return Text.Get(); }

	void SetEnabled(bool bInEnabled);
	bool IsEnabled() const { return bEnabled; }

	/** 一次性故障（强度 0–1；时长秒）。 */
	void Trigger(float InStrength = 0.8f, float InDuration = 0.38f);
	/** 常态轻微抖动：每隔 Interval 秒自动触发一次（0 = 关闭）。 */
	void SetIdleGlitch(float InInterval, float InStrength = 0.30f);
	bool IsGlitching() const { return bActive; }

	void Tick(float DeltaSeconds);
	void Reset();

private:
	void CaptureSource();
	void ApplyRestore();

	TWeakObjectPtr<UTextBlock> Text;
	FString Source;
	FSlateColor SourceColor = FSlateColor(FLinearColor::White);
	FVector2D SourceShadowOffset = FVector2D::ZeroVector;
	FLinearColor SourceShadowColor = FLinearColor(0.f, 0.f, 0.f, 0.f);

	float Elapsed = 0.f;
	float Duration = 0.f;
	float Strength = 0.f;
	float IdleInterval = 0.f;
	float IdleStrength = 0.30f;
	float IdleClock = 0.f;
	float PhaseClock = 0.f;

	bool bEnabled = true;
	bool bActive = false;
	bool bCaptured = false;
	uint32 Seed = 1u;
};

/**
 * S51 打字机：逐字揭示 + 闪烁光标（"_"）。Bind 后调 Start(全文) 开始；
 * 已在显示同一段文字时不会重播。Off 档直接显示全文，减少动效档加速。
 */
struct FFactoryUITypewriter
{
	void Bind(UTextBlock* InText, float InCharsPerSecond = 46.f, const FString& InCursor = TEXT("_"));
	bool IsBound() const { return Text.IsValid(); }
	UTextBlock* GetText() const { return Text.Get(); }

	/** 开始逐字显示（全文）；FullText 为空时用控件当前文本。 */
	void Start(const FString& InFullText);
	/** 用控件当前文本作为全文开始。 */
	void StartCurrent();
	void Tick(float DeltaSeconds);
	/** 立即显示全文（截图/自动验收用）。 */
	void Complete();
	/** 复位到全文状态（不隐藏）。 */
	void Reset();
	bool IsRunning() const { return bRunning; }
	const FString& GetFullText() const { return FullText; }

private:
	TWeakObjectPtr<UTextBlock> Text;
	FString FullText;
	FString Cursor = TEXT("_");
	float CharsPerSecond = 46.f;
	float Elapsed = 0.f;
	int32 VisibleChars = 0;
	bool bRunning = false;
	bool bCursorVisible = true;
};

/**
 * S51 面板开机：透明度 0→1 + 向上位移 Slide→0（可选 0.985→1 缩放）。
 * 对 UUserWidget / UBorder / UVerticalBox 这类任意 UWidget 都可用。
 */
struct FFactoryUIBootIn
{
	void Bind(UWidget* InWidget, float InDuration = 0.32f, float InSlidePixels = 10.f);
	bool IsBound() const { return Widget.IsValid(); }
	UWidget* GetWidget() const { return Widget.Get(); }

	void Play(float InDelay = 0.f);
	void Tick(float DeltaSeconds);
	void FinishNow();
	bool IsPlaying() const { return bPlaying || Delay > 0.f; }

private:
	TWeakObjectPtr<UWidget> Widget;
	float Elapsed = 0.f;
	float Duration = 0.32f;
	float SlidePixels = 10.f;
	float Delay = 0.f;
	bool bPlaying = false;
};
