// S52：开机加载界面 —— 巨字压在倾斜平面上滑动（参考《Marathon》Alpha 开场 BV1sv5ozdEQf t≈54.8s）。
//
// 全屏、纯 Slate 自绘、不用任何贴图资产，设计坐标 1920×1080。
// 画面：倾斜的「舰体表面」平面（渐变电蓝 + 透视技术线/刻度/定位块）从镜头前滑过，
// 巨幅白色大字 PROJECT NULL 直接印在平面坐标里，逐字形仿射投影，随平面滑动并被画框裁切；
// 叠加黄黑危险条纹牌（绿色 BOOT SEQUENCE 标签）与屏幕坐标 HUD（LOADING + 分段进度条）。
#pragma once

#include "Blueprint/UserWidget.h"
#include "CoreMinimal.h"

#include "FactoryLoadingScreen.generated.h"

class UWorld;

/**
 * 开机加载界面（加载/开场覆盖层）。
 *
 * 生命周期：SpawnForWorld() 建好后自己 AddToViewport(ZOrder 8000)，播满 Duration 后
 * 淡出并 RemoveFromParent。期间 HitTestInvisible，不拦鼠标/键盘。
 *
 * 用法：
 *   UFactoryLoadingScreen::SpawnForWorld(GetWorld(), 3.2f);
 *   if (UFactoryLoadingScreen::IsAnyActive()) { /* 推迟标题页 *\/ }
 */
UCLASS()
class FACTORYGAME_API UFactoryLoadingScreen : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeOnInitialized() override;
	virtual void NativeDestruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
	                          FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle,
	                          bool bParentEnabled) const override;

	/** 新建一个加载界面并挂到视口（ZOrder 8000）。已经有一个在播时返回 nullptr。 */
	static UFactoryLoadingScreen* SpawnForWorld(UWorld* World, float InDuration = 3.2f);

	/** 当前是否有加载界面还在播（UFactoryGameFlow 用它把标题页推迟到播完）。 */
	static bool IsAnyActive();

	/** 让所有在播的加载界面立刻跳到结尾（快速淡出后移除）。 */
	static void SkipAll();

	/** 立刻销毁所有加载界面（换关/读档清场用）。 */
	static void CancelAll();

	void SetDuration(float InSeconds) { Duration = FMath::Max(0.2f, InSeconds); }
	void RequestSkip() { bSkipRequested = true; }
	bool IsFinished() const { return bFinished; }
	float GetProgress() const;
	float GetElapsed() const { return Elapsed; }
	float GetDuration() const { return Duration; }

protected:
	/** 主序列时长（秒）；播满后淡出并自毁。 */
	UPROPERTY(EditAnywhere, Category = "LoadingScreen")
	float Duration = 3.2f;

private:
	void Finish();

	/** 已经播了多久（秒，真实时间；暂停中也在走）。 */
	float Elapsed = 0.f;
	bool bFinished = false;
	bool bSkipRequested = false;

	/** 在播的实例（弱引用，原生存放，不进 GC 图）。 */
	static TArray<TWeakObjectPtr<UFactoryLoadingScreen>> Live;
};
