// world - S16 群系 POI 表现层：9 个手工模板（坠毁探测器/遗迹/阵营营地 各 3）程序化落地。
//
// 数据来源（只读）：
//   - 摆放：WorldGen::PoiGenerator（只读 TerrainGenerator 的高度/群系/坡度采样），
//     与 S2 世界生成同种子；不落盘、不改存档、不改 S2/S3 任何判定；
//   - 模板：WorldGen::PoiTemplates（9 个手工模板，零件相对中心的坐标/朝向/缩放）；
//   - 落地高度：Runtime.GroundHeightCm(地块)（与机器/道具同一口径）。
//
// 性能（与 S10.8 相同的约束）：
//   - 内容按 (Seed, 区块) 生成并缓存（最多 128 区块），窗口来回移动不重复生成；
//   - Refresh 只在「世界序号/种子/窗口」变化时干活，稳态每帧只有几次整数比较；
//   - 新区块按帧摊开（TickPending 每帧最多 1 个区块）；
//   - 全部走 HISM（每个零件种类 1 个桶），POI 只画在窗口内。
//
// 交互（S16 占位奖励）：
//   - 走近（8 m）→ 一次「发现」提示（HUD toast + 日志）；
//   - 按 E / `world.poiloot` → 掉蓝图 / 消耗品 / 终端文本（占位：蓝图→研究包、消耗品→材料，
//     终端文本只弹文本）。looted 状态只在内存里（S16 不写存档）。
#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"

#include "FactorySim/Core/World/PoiGenerator.h"

#include <cstdint>
#include <vector>

#include "FactoryPoiView.generated.h"

class UHierarchicalInstancedStaticMeshComponent;
class UStaticMesh;

namespace World::Game
{
class FSimRuntime;
}

/** 一个 POI 零件（已算好世界变换；只用于重建 HISM 与统计）。 */
struct FPoiPartRecord
{
	FTransform Transform = FTransform::Identity;
	std::uint8_t Kind = 0; // WorldGen::PoiPartKind
	bool bInteractable = false;
};

/** 一个已落地的 POI（模板实例 + 可交互物状态）。 */
struct FPoiRecord
{
	FVector Center = FVector::ZeroVector;
	FVector InteractLocation = FVector::ZeroVector;
	std::int32_t WorldX = 0;
	std::int32_t WorldY = 0;
	std::int32_t ChunkX = 0;
	std::int32_t ChunkY = 0;
	std::int32_t HeightCm = 0;
	std::uint16_t YawDeg = 0;
	std::uint8_t Kind = 0;       // WorldGen::PoiKind
	std::uint8_t TemplateId = 0; // WorldGen::PoiTemplates 下标
	std::uint8_t Biome = 0;      // WorldGen::Biome
	std::uint8_t LootKind = 0;   // WorldGen::PoiLootKind
	std::uint16_t LootItemId = 0;
	std::uint8_t LootCount = 0;
	FString LootText;
	bool bLooted = false;
	bool bDiscovered = false;
	std::vector<FPoiPartRecord> Parts;
};

/** 一个区块的 POI 内容（确定性生成，缓存复用）。 */
struct FPoiChunkContent
{
	World::WorldGen::ChunkCoord Coord{};
	std::vector<FPoiRecord> Pois;
	double GenerationMs = 0.0;
};

/**
 * 世界表现层的「POI」子组件：由 AFactoryWorldView 持有并驱动。
 * 只画进 HISM，不改地形/模拟/存档。
 */
UCLASS(ClassGroup = (World), meta = (BlueprintSpawnableComponent))
class FACTORYGAME_API UFactoryPoiView : public USceneComponent
{
	GENERATED_BODY()

public:
	UFactoryPoiView();

	/** 按地形窗口刷新 POI（bImmediate=true 一次生成完，用于开局/截图/验收）。 */
	bool Refresh(const World::Game::FSimRuntime& Runtime, int32 CenterTileX, int32 CenterTileY,
	             int32 TilesPerSide, bool bImmediate = false);

	/** 分帧生成：最多做一个待生成区块，返回是否生成了新内容。 */
	bool TickPending(const World::Game::FSimRuntime& Runtime);

	/** 丢掉所有缓存与实例（世界重建时用）。 */
	void ClearContent();

	/**
	 * 发现/提示：玩家 8 m 内有未搜刮、未发现过的 POI → 返回提示文本，并把它标记为已发现。
	 * OutLogLine 返回同样的内容（日志用）。返回 true 表示这次是新发现。
	 */
	bool PollDiscovery(const FVector& PlayerLocation, FString& OutPrompt, FString& OutLogLine);

	/** 最近的可交互 POI（未搜刮、距离 <= RangeCm）；没有返回 false。 */
	bool FindNearestInteractable(const FVector& PlayerLocation, float RangeCm, FPoiRecord*& OutRecord,
	                             std::size_t* OutIndex = nullptr);

	/**
	 * 搜刮玩家附近 6 m 内最近的 POI：返回奖励文本/物品/数量，并把该 POI 标记为 looted。
	 * 物品由调用方（USimSubsystem/背包）发放；终端文本只弹文本。
	 */
	bool TryLootNearest(const FVector& PlayerLocation, float RangeCm, FString& OutToast,
	                    std::uint16_t& OutItemId, std::int32_t& OutItemCount, FString& OutLogLine);

	/** 以地块为中心、RadiusChunks（区块）内找最近的一个指定类别 POI（用生成器，不受窗口限制）。 */
	bool FindNearestPoi(const World::Game::FSimRuntime& Runtime, World::WorldGen::PoiKind Kind,
	                    int32 CenterTileX, int32 CenterTileY, int32 RadiusChunks,
	                    World::WorldGen::Poi& OutPoi) const;

	/**
	 * 2 km 验收（32 方向）：任意方向走 WalkM 米、200 m 遭遇半径内 >= 3 个 POI。
	 * OutSummary 返回一行结果（日志/报告用）。不依赖当前窗口。
	 */
	bool RunAcceptanceTest(const World::Game::FSimRuntime& Runtime, int32 Directions, float WalkMeters,
	                       float EncounterMeters, FString& OutSummary) const;

	/** 打印窗口/缓存/实例/各类别/各模板/最近 POI/搜刮状态的统计（world.poi 调用）。 */
	void LogSummary() const;

	// ---- 计数（日志/验收用）----
	int32 GetPoiInstanceCount() const;
	int32 GetPoiCount() const;
	int32 GetVisiblePoiCount() const;
	int32 GetChunkCacheCount() const;
	int32 GetPendingChunkCount() const;
	int32 GetLootedCount() const;
	int32 GetLoadedPoiMeshes() const { return LoadedPoiMeshes; }
	/** W2: 当前某个零件位的 HISM 实例数（-1 = 越界 / 未建桶）。取证用。 */
	int32 GetPartInstanceCount(int32 PartKind) const;
	int32 GetRebuildCount() const { return Rebuilds; }
	double GetLastRefreshMs() const { return LastRefreshMs; }
	double GetPeakRefreshMs() const { return PeakRefreshMs; }
	double GetTotalGenerationMs() const { return TotalGenerationMs; }
	const std::vector<FPoiChunkContent>& GetChunkCache() const { return ChunkCache; }

	/** 当前窗口里的 POI 记录（截图/取景用）。 */
	std::vector<const FPoiRecord*> CollectWindowPois() const;

protected:
	UHierarchicalInstancedStaticMeshComponent* CreateBucket(const TCHAR* Name);

	/** 零件网格懒加载：/Game/Art/{Nodes,Props,Machines}/...；失败只尝试一次。 */
	UStaticMesh* ResolvePartMesh(int32 PartKind);

	bool GenerateChunkContent(const World::Game::FSimRuntime& Runtime,
	                          World::WorldGen::ChunkCoord Coord);
	bool UpdateWindowChunks(int32 CenterTileX, int32 CenterTileY, int32 TilesPerSide);
	void RebuildBuckets(const World::Game::FSimRuntime& Runtime);
	/** 搜刮后只重画实例（拿 USimSubsystem 里的 Runtime）。 */
	void RebuildBucketsOwned();

	bool IsTileInWindow(std::int32_t WorldX, std::int32_t WorldY) const;
	const FPoiChunkContent* FindChunkContent(const World::WorldGen::ChunkCoord& Coord) const;

	/** 每个零件种类一个 HISM 桶（下标 = WorldGen::PoiPartKind）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|POI")
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> PartBuckets;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMesh>> PartBucketMeshes;

	TArray<bool> PartBucketMeshTried;

	std::vector<FPoiChunkContent> ChunkCache;
	std::vector<World::WorldGen::ChunkCoord> PendingChunks;

	// ---- 当前窗口 ----
	std::uint32_t WindowSerial = 0;
	std::uint32_t WindowSeed = 0;
	int32 WindowCenterTileX = 0;
	int32 WindowCenterTileY = 0;
	int32 WindowTilesPerSide = 0;

	// ---- 统计 ----
	int32 Rebuilds = 0;
	int32 LoadedPoiMeshes = 0;
	double LastRefreshMs = 0.0;
	double PeakRefreshMs = 0.0;
	double TotalGenerationMs = 0.0;
};
