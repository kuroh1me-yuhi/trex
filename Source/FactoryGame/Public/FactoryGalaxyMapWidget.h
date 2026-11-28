// world - SG1 随机星系地图 HUD（2D，纯 Slate 自绘，不依赖 UMG 资产）。
//
// 职责：
//   - 只读 `World::Space::GalaxyMap`（Core，确定性整数数据）；本 widget 不生成星图；
//   - 左：星图圆盘 + 全部航线 + 每个星系一张圆形「照片」（恒星特写 + 凌星行星，
//     由 FactoryGalaxyPortrait 按系统数据实时烘焙）；悬浮浮出名牌，选中加亮框；
//   - 右：所选星系的横幅照片 + 恒星 / 行星（带行星小图）/ 小行星带 / 矿体 / 航线，
//     以及「家 → 所选」的跳数与路径；
//   - 鼠标左键点星系选中；关闭用命令 `world.galaxy close`（不抢主 HUD 的键位）。
//
// 打开/关闭由 FactoryGalaxyCommands.cpp 负责（隐藏主 HUD、切换输入模式），本文件不碰它们。
#pragma once

#include "CoreMinimal.h"

#include "Blueprint/UserWidget.h"
#include "Styling/SlateBrush.h"

#include "FactoryGame/Core/Space/SpaceGalaxy.h"

#include "FactoryGalaxyMapWidget.generated.h"

class UTexture2D;

/// 每个星系在星图上的排版：中心（本地像素）+ 圆形照片半径。
struct FGalaxyMapSpot
{
	FVector2D Position = FVector2D::ZeroVector;
	float Radius = 14.0f;
};

UCLASS()
class FACTORYGAME_API UFactoryGalaxyMapWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void NativeOnInitialized() override;
	virtual int32 NativePaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
	                          const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
	                          int32 LayerId, const FWidgetStyle& InWidgetStyle,
	                          bool bParentEnabled) const override;
	virtual FReply NativeOnMouseButtonDown(const FGeometry& InGeometry,
	                                       const FPointerEvent& InMouseEvent) override;
	virtual FReply NativeOnMouseMove(const FGeometry& InGeometry,
	                                 const FPointerEvent& InMouseEvent) override;
	virtual void NativeOnMouseLeave(const FPointerEvent& InMouseEvent) override;

	// ---- 开关 / 数据 ----
	void SetGalaxyVisible(bool bVisible);
	bool IsGalaxyOpen() const { return bOpen; }
	/// 载入新星图；选中家星系并重算路线，同时重烘全部星系照片（同校验和则不重烘）。
	void SetMap(const World::Space::GalaxyMap& InMap);
	/// 选中系统 Id（越界则清空选择）；同时重算「家 → 所选」路线并重烘详情图。
	void SelectSystem(int32 SystemId);
	int32 GetSelectedSystem() const { return SelectedSystem; }
	/// 悬浮高亮系统 Id（-1 = 无）；只影响绘制。
	void SetHoveredSystem(int32 SystemId);
	int32 GetHoveredSystem() const { return HoveredSystem; }
	/// 强制悬浮（控制台 QA 用：headless 截图时没有真实鼠标事件）。-1 取消。
	void SetForcedHover(int32 SystemId);
	int32 GetForcedHover() const { return ForcedHoverSystem; }
	int32 GetSystemCount() const { return static_cast<int32>(Map.Systems.size()); }
	int32 GetLaneCount() const { return static_cast<int32>(Map.Lanes.size()); }
	int32 GetRouteTicks() const { return Route.TravelTicks; }
	const FString& GetStatusLine() const { return StatusLine; }
	/// 命中测试（本地坐标）：返回圆形照片半径内最近的系统 Id，没有则 INDEX_NONE。
	int32 HitTestSystem(const FVector2D& LocalPosition) const;
	/// 验收探针：拿某个星系照片的中心点跑一次命中测试，返回它自己（用来验证点击链路）。
	int32 ProbeHitTest(int32 SystemIndex) const;

private:
	void RebuildRoute();
	void RebuildStatus();
	void RebuildBackdrop();
	void RebuildSystemPhotos();
	void RebuildSelectionArt();
	/// 按当前本地尺寸重算每个星系的位置与照片半径（照片半径 = 最近邻间距的 42%）。
	void ComputeSpots(const FVector2D& LocalSize) const;
	/// 实际要画成「悬浮态」的系统：强制悬浮优先于鼠标悬浮。
	int32 EffectiveHover() const { return ForcedHoverSystem >= 0 ? ForcedHoverSystem : HoveredSystem; }

	World::Space::GalaxyMap Map;
	World::Space::GalaxyRoute Route;
	uint64 MapChecksum = 0;
	uint64 PhotoChecksum = 0;
	int32 PhotoSystemCount = 0;
	mutable TArray<FGalaxyMapSpot> Spots;
	mutable FVector2D CachedLocalSize = FVector2D::ZeroVector;
	int32 SelectedSystem = INDEX_NONE;
	int32 HoveredSystem = INDEX_NONE;
	int32 ForcedHoverSystem = INDEX_NONE;
	int32 SelectionArtSystem = INDEX_NONE;
	FString StatusLine;
	bool bOpen = false;

	// ---- 运行时烘焙的图片：widget 用 UPROPERTY 持有，销毁后随 GC 回收 ----
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> BackdropTexture;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTexture2D>> SystemTextures;

	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> HeroTexture;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTexture2D>> PlanetTextures;

	mutable FSlateBrush BackdropBrush;
	mutable TArray<FSlateBrush> SystemBrushes;
	mutable FSlateBrush HeroBrush;
	mutable TArray<FSlateBrush> PlanetBrushes;
};
