// world - SG1 星系图鉴：程序化「星系照片」烘焙（运行时 transient 纹理，不依赖 Content 资产）。
//
// 为什么程序化：星图完全由种子决定（seed -> 星系 / 恒星 / 行星 / 星云 全部随机），
// 静态图片无法为任意种子提供逐系统配图；这里按系统数据实时烘一张 RGBA 图，
// 同种子同图，且不需要往 Content 里加资产（打包不会漏 cook）。
//
// 只用 Engine 的 UTexture2D::CreateTransient；纹理为 RF_Transient，生命周期由 widget
// 的 UPROPERTY 数组持有（widget 销毁后随 GC 回收）。
#pragma once

#include "CoreMinimal.h"

#include "FactoryGame/Core/Space/SpaceGalaxy.h"

class UTexture2D;

namespace World::GalaxyArt
{

/// 一张星系照片的画幅。
enum class EGalaxyShot : uint8
{
	/// 正方形圆形特写：恒星 + 凌星行星，圆外全透明（星图上的圆形照片）。
	Cameo,
	/// 横幅全景：恒星 + 主行星 + 星云，用于详情面板抬头图。
	Hero,
};

/// 烘焙一张系统照片。Cameo 建议 128×128，Hero 建议 512×240；失败返回 nullptr。
UTexture2D* BakeSystemShot(const Space::GalaxySystem& System, const Space::GalaxyNebula* HostedNebula,
                           EGalaxyShot Shot, int32 Width, int32 Height, uint32 Salt);

/// 单颗行星的圆形小图（详情面板天体行），圆外透明。
UTexture2D* BakePlanetChip(const Space::GalaxyPlanet& Planet, int32 Size, uint32 Salt);

/// 全屏星野背景（含渐晕），整张不透明。
UTexture2D* BakeStarfield(int32 Width, int32 Height, uint32 Seed);

} // namespace World::GalaxyArt
