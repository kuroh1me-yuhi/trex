// world - C2：放置建筑时压平地形 + 摧毁范围内植被/道具 + 地形网格脏块重建。
//
// 甲方原话：「放置机器或建筑时地形变为水平，树、草、石头等被摧毁」。
// 核心层（Source/FactorySim/**）已经定稿并提供：
//   - TerrainEditStore::FlattenRect / SetTileHeight / GetEditedChunkVersion / ListChunksEditedSince
//   - TerrainGenerator::GetMutableTerrainEdits（本文件通过 FSimRuntime::GetTerrainMutable 拿到）
// 本文件只做 UE 侧的**放置流程编排**：
//
//   1. 目标高度 = 足迹四角 + 中心共 5 个采样点的**中位数**（不是平均值：斜坡上取平均会把
//      机器埋进坡里，中位数保证「有一半地面在机器脚下」）；
//   2. FlattenRect 把足迹 W×H 全部写成目标高度；
//   3. 足迹外 1 格做过渡：高度 = lerp(原高度, 目标高度, 0.5)，避免断崖；
//   4. 摧毁足迹（含 1 格边）内的植被：草/道具走 HISM 批量删除 + 清空矩形记录，
//      树走 W4 的 RemoveTreeInstance（64 m chunk sidecar + 木材）；
//   5. 通知地形网格：只重建「叠在编辑矩形上的已驻留区块」（近景 + 中景 LOD 槽块），
//      并给出「放置 → 新网格可见」的耗时。
//
// 放置成功（真正落成，不是幽灵）后调用 ApplyPlacementFlatten；两个入口：
//   - 玩家路径：AFactoryPlayerController::BuildAtTile 成功后；
//   - 控制台路径：world.build 成功后（自动化/回归用）。
#pragma once

#include "CoreMinimal.h"

#include "FactoryGame/Core/S7/BuildSystem.h"

class USimSubsystem;
class UWorld;

namespace FactoryC2
{

/** 一次放置的压平/摧毁/重建结果（日志、selfcheck、报告都用这一份）。 */
struct FPlacementFlattenResult
{
	bool bApplied = false;
	/** 足迹（地块，闭区间；含旋转）。 */
	int32 X0 = 0;
	int32 Y0 = 0;
	int32 X1 = 0;
	int32 Y1 = 0;
	int32 Width = 0;
	int32 Height = 0;
	/** 目标高度（cm，压平后足迹内每格都是这个值）。 */
	int32 TargetCm = 0;
	int32 Changed = 0;      // FlattenRect 真实改写的格数
	int32 Rejected = 0;     // 超 chunk 上限被拒的格数
	int32 RampChanged = 0;  // 外圈过渡格数

	int32 GrassDestroyed = 0;
	int32 PropsDestroyed = 0;
	int32 TreesDestroyed = 0;
	int32 WoodGained = 0;

	int32 DirtyNearChunks = 0; // 近景排进重建队列的区块数
	int32 DirtyLodSlots = 0;   // 中景 LOD 排进重建队列的槽块数

	double FlattenMs = 0.0;
	double VegMs = 0.0;
	double TotalMs = 0.0;

	FString Describe() const;
};

/**
 * 压平一次放置的足迹并摧毁范围内植被。
 * @param Width/Height 落成后的足迹（含旋转；传送带/管道 1×1）。<=0 时按 1 处理。
 * @return bApplied=false 表示运行时没准备好（无 Sim/无地形），其它字段无意义。
 */
FPlacementFlattenResult ApplyPlacementFlatten(UWorld* World, USimSubsystem* Sim, int32 X, int32 Y,
                                              int32 Width, int32 Height);

/** 建造结果落地后的统一入口：成功才压平，并打 [C2] 日志。返回结果（失败时 bApplied=false）。 */
FPlacementFlattenResult HandleBuildOutcome(UWorld* World, USimSubsystem* Sim,
                                           const World::Game::FBuildOutcome& Outcome);

} // namespace FactoryC2
