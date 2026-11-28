// world - S10.8 场景内容表现层：S2 矿脉节点 + 群系道具（全部 HISM，一次生成、稳态零重建）。
//
// 数据来源（只读，不改任何判定逻辑）：
//   - 矿脉：WorldGen::TerrainGenerator + WorldGen::OreGenerator，与 S7 FOreField::EnsureChunk
//     完全同一条生成路径（同 Seed、同 ChunkTerrain）。节点位置 = 矿脉中心地块，一个矿脉一次。
//   - 储量/耗尽：S7 的 FOreField（FindChunk 只读缓存，不触发生成）；矿脉耗尽 → 隐藏该实例。
//   - 群系：ChunkTerrain::GetDominantBiome，按群系确定性散布 8 种道具（同种子同结果）。
//
// 性能（S10.8 验收：稳态 ≤ 0.5 ms，禁止每帧重建）：
//   - 内容按区块生成并缓存：区块内容只由 (Seed, ChunkCoord) 决定，窗口来回移动也不会变；
//   - Refresh 只在「窗口/世界序号/种子」变化时干活，稳态每帧只有几次整数比较；
//   - 新区块按帧预算摊开（TickPending），不会在走路时一次卡住多个区块；
//   - 机器避让是「呈现期过滤」，不是生成期：先建机器只会让下一次重建少画几个实例。
#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"

#include "FactorySim/Core/World/ChunkCoord.h"

#include <cstdint>
#include <vector>

#include "FactorySceneContentView.generated.h"

class UHierarchicalInstancedStaticMeshComponent;
class UStaticMesh;

namespace World::Game
{
class FSimRuntime;
class FOreField;
} // namespace World::Game

/** 8 种群系道具（下标 = HISM 桶下标，与 /Game/Art/Props 的资产一一对应）。 */
enum class EScenePropKind : std::uint8_t
{
    PineTree = 0,
    FernCluster,
    MushroomCluster,
    AlienTree,
    BoulderCluster,
    CrystalFormation,
    GrassTuft,
    RuinedPillar,
    Count
};

inline constexpr std::int32_t ScenePropKindCount = static_cast<std::int32_t>(EScenePropKind::Count);

/** 一条已生成的矿脉节点（同一矿脉只渲染一次；耗尽后 bVisible=0 并隐藏实例）。 */
struct FSceneNodeRecord
{
	FTransform Transform = FTransform::Identity;
	std::int32_t WorldX = 0;
	std::int32_t WorldY = 0;
	std::int32_t ChunkX = 0;
	std::int32_t ChunkY = 0;
	std::int32_t VeinIndex = 0;
	std::uint32_t VeinId = 0;
	std::int32_t Reserve = 0; // 生成时的储量（日志用；实际耗尽以 FOreField 为准）
	std::uint8_t OreType = 0; // WorldGen::OreType
	std::uint8_t Biome = 0;   // S16：节点所在群系（矿种梯度证据）
	bool bVisible = true;
};

/** 一条已生成的群系道具（只用于统计/取景，道具本身不会消失）。 */
struct FScenePropRecord
{
	FTransform Transform = FTransform::Identity;
	std::int32_t WorldX = 0;
	std::int32_t WorldY = 0;
	std::uint8_t Kind = 0;  // EScenePropKind
	std::uint8_t Biome = 0; // WorldGen::Biome
};

/** S28 精选写实资产（Content/Realistic/s28_realassets.txt）或
 *  S29 高精度资产（Content/Realistic/s29_highpoly.txt）的一行。 */
struct FSceneRealAsset
{
	FString Kind;      // TREE_BROADLEAF / ROCK_BOULDER / TREE_HP1 / PINE_HP / ...
	FString Key;       // island_tree_02 / island_tree_01 / ...
	FString AssetPath; // /Game/Realistic/Env/{S28,S29}/.../SM.SM
	float BaseScale = 1.0f;  // 目标尺寸 / 原生尺寸
	float ZOffsetCm = 0.0f;  // 让包围盒底面贴地（已含 BaseScale）
	bool bHighPoly = false;  // true = S29 高精度集（4 级 LOD、4K 贴图、真 alpha 叶片）
};

/** 一个区块的内容（确定性生成，缓存复用）。 */
struct FSceneChunkContent
{
	World::WorldGen::ChunkCoord Coord{};
	std::vector<FSceneNodeRecord> Nodes;
	std::vector<FScenePropRecord> Props;
	int32_t VeinCount = 0; // 生成出的矿脉总数（含被机器挡住的）
	int32_t OutcropCount = 0; // R7：本区块地表矿石露头（小矿石）实例数 = Nodes 里非主节点的条数
	int32_t OutcropTiles = 0; // R7：本区块参与掷骰的矿脉地块数（命中率分母）
	int32_t OutcropHitTiles = 0; // R7：其中至少长出一颗露头的地块数（命中率分子）
	std::uint8_t ChunkBiome = 0; // S16：密度基准群系（区块中心主导群系）
	int32_t DensityTarget = 0;   // S16：本区块的道具目标数
	double GenerationMs = 0.0;
};

/**
 * 世界表现层的「场景内容」子组件：由 AFactoryWorldView 持有并驱动。
 * 只画进 HISM，不改地形、不改模拟、不改 S7 的矿脉数据。
 */
UCLASS(ClassGroup = (World), meta = (BlueprintSpawnableComponent))
class FACTORYGAME_API UFactorySceneContentView : public USceneComponent
{
	GENERATED_BODY()

public:
	UFactorySceneContentView();

	/**
	 * 按地形窗口刷新节点/道具。
	 * bImmediate=true 时把所有待生成区块一次做完（开局同步 / 自测 / 截图）；否则只排队，
	 * 由 TickPending 按帧预算摊开。返回 true 表示这次真的改了 HISM 实例。
	 */
	bool Refresh(const World::Game::FSimRuntime& Runtime, int32 CenterTileX, int32 CenterTileY,
	             int32 TilesPerSide, bool bImmediate = false);

	/** 分帧生成：最多做一个待生成区块（单区块原子），返回是否生成了新内容。 */
	bool TickPending(const World::Game::FSimRuntime& Runtime);

	/**
	 * 机器/传送带集合变了（建造/拆除）：下次 Refresh 只重算「避让过滤」，
	 * 不重新生成区块内容 —— 道具/节点的散布仍由 (Seed, 区块) 决定。
	 */
	void MarkStructureDirty() { bStructureDirty = true; }

	/**
	 * S10.8：矿脉耗尽 → 隐藏该节点实例。只读 FOreField 的缓存（FindChunk，不触发生成）。
	 * 返回本次新隐藏的节点数。
	 */
	int32 PollDepletion(const World::Game::FSimRuntime& Runtime);

	/** 丢掉所有区块缓存与实例（世界重建时用）。 */
	void ClearContent();

	// ---- 计数（日志/验收用）----
	int32 GetNodeInstanceCount() const;
	int32 GetPropInstanceCount() const;
	int32 GetVisibleNodeCount() const;
	int32 GetNodeRecordCount() const;
	int32 GetPropRecordCount() const;
	int32 GetChunkCacheCount() const;
	int32 GetPendingChunkCount() const;
	int32 GetRebuildCount() const { return Rebuilds; }
	int32 GetHiddenNodeCount() const { return HiddenNodes; }
	double GetLastRefreshMs() const { return LastRefreshMs; }
	double GetPeakRefreshMs() const { return PeakRefreshMs; }
	double GetTotalGenerationMs() const { return TotalGenerationMs; }

	/** 逐桶实例数 / 各群系道具数 / 每个节点的矿种与储量（`world.content` 调用）。 */
	void LogSummary() const;

	/**
	 * S10.8 截图取景：在已生成内容里挑一个「有道具（森林还要有矿脉节点）」的焦点。
	 * Mode: 0=forest（松树/蕨/蘑菇 + 矿脉节点），1=desert（巨石/水晶）。
	 */
	bool GetShotFocus(int32 Mode, FVector& OutFocus, FString& OutDetail) const;

	/** 节点/道具资产是否加载成功（0 = 仍在用占位或资产缺失）。 */
	int32 GetLoadedContentMeshes() const { return LoadedContentMeshes; }

	// ---- S28 写实资源接入 ---------------------------------------------------
	/** 开关写实植被/岩石/遗迹（默认开；关闭时回到 S10.8/S21 低模桶，用于同机位 A/B）。 */
	void SetRealisticAssetsEnabled(bool bEnabled);
	bool IsRealisticAssetsEnabled() const { return bRealisticAssets && RealAssets.Num() > 0; }

	/** 精选写实资产条目（s28_realassets.txt）与已加载网格数。 */
	int32 GetRealisticAssetCount() const { return RealAssets.Num(); }
	int32 GetRealisticMeshCount() const { return LoadedRealMeshes; }
	int32 GetRealisticInstanceCount() const { return RealisticInstances; }
	const TArray<FSceneRealAsset>& GetRealisticAssets() const { return RealAssets; }

	// ---- S29 高精度模型替换 -------------------------------------------------
	/**
	 * S29 三态：低模（S10.8）→ S28 写实 → S29 高精。
	 * SetRealisticAssetsEnabled(false) = 低模；再 SetHighPolyAssetsEnabled(true) = 高精。
	 * 高精只换"绿树/松树/岩石/灌木草"，遗迹与沙漠箭袋树仍用 S28 资产。
	 */
	void SetHighPolyAssetsEnabled(bool bEnabled);
	bool IsHighPolyAssetsEnabled() const { return bHighPolyAssets && HighPolyAssetCount > 0; }
	int32 GetHighPolyAssetCount() const { return HighPolyAssetCount; }
	int32 GetHighPolyInstanceCount() const { return HighPolyInstances; }
	/** S29：逐资产打印 kind/网格/LOD 数/三角数/实例数（world.s29stats 调用）。 */
	void LogHighPolySummary() const;

	// ---- 清单第 1 项：距离 LOD 过渡（近处高模、远处低模，中间带按哈希抖动平滑）----
	/** 开启/关闭距离 LOD（关闭时回到「整场高模 / 整场低模」的旧行为，便于 A/B）。 */
	void SetDistanceLodEnabled(bool bEnabled);
	bool IsDistanceLodEnabled() const { return bDistanceLod; }
	int32 GetLodHighInstances() const { return LodHighInstances; }
	int32 GetLodLowInstances() const { return LodLowInstances; }
	/** LodNearTiles/LodFarTiles：过渡带起止距离（单位 1 m 地块）。不传则只查询。 */
	void ConfigureDistanceLod(int32 NearTiles, int32 FarTiles);
	int32 GetLodNearTiles() const { return LodNearTiles; }
	int32 GetLodFarTiles() const { return LodFarTiles; }

protected:
	UHierarchicalInstancedStaticMeshComponent* CreateBucket(const TCHAR* Name);

	/** 单桶网格懒加载：/Game/Art/{Nodes,Props}/<Asset>.<Asset>。失败只尝试一次。 */
	UStaticMesh* ResolveNodeMesh(int32 OreType);
	UStaticMesh* ResolvePropMesh(int32 Kind);

	/** 生成一个区块的内容（TerrainGenerator + OreGenerator，与 S7 OreField 同一路径）。 */
	bool GenerateChunkContent(const World::Game::FSimRuntime& Runtime,
	                          World::WorldGen::ChunkCoord Coord);

	/** 重算「窗口内要显示哪些区块」；返回是否有变化。 */
	bool UpdateWindowChunks(int32 CenterTileX, int32 CenterTileY, int32 TilesPerSide);

	/** 按当前窗口 + 机器避让重建 6 个节点桶 / 8 个道具桶 / 16 个写实桶。 */
	void RebuildBuckets(const World::Game::FSimRuntime& Runtime);

	/** S28/S29：第一次重建时读 Content/Realistic/{s28_realassets,s29_highpoly}.txt。 */
	void LoadRealAssets();
	/**
	 * 返回道具应使用的写实资产下标（同一 Seed/坐标结果固定）；-1 = 保留低模，-2 = 隐藏。
	 * ElevationCm = 道具所在地面高度，S29 用它把高海拔换成松树、雪线以上不放树（R-S28-3）。
	 * DistanceTiles = 道具到内容窗口中心（相机所在区块）的平面距离，单位=地块(1 m)，
	 * 用于距离 LOD（近处选高模 S29 集、远处选低模 S28 集）。
	 */
	int32 ChooseRealAssetIndex(int32 PropKind, std::uint32_t Hash, float ElevationCm,
	                           float DistanceTiles) const;
	UStaticMesh* ResolveRealMesh(int32 Index);

	/** 机器/传送带占位集合（避开已建区域；只建窗口附近的，代价与机器总数无关）。 */
	void BuildOccupiedTiles(const World::Game::FSimRuntime& Runtime,
	                        TSet<std::uint64_t>& OutMachineNear2, TSet<std::uint64_t>& OutMachineNear1,
	                        TSet<std::uint64_t>& OutBeltNear1) const;

	bool IsTileInWindow(std::int32_t WorldX, std::int32_t WorldY) const;
	const FSceneChunkContent* FindChunkContent(const World::WorldGen::ChunkCoord& Coord) const;

	/** 6 个节点桶（下标 = WorldGen::OreType）+ 8 个道具桶（下标 = EScenePropKind）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|Content")
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> NodeBuckets;

	UPROPERTY(VisibleAnywhere, Category = "World|Content")
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> PropBuckets;

	/** S28/S29：写实资产桶（32 个；下标与 RealAssets 一致，未使用的桶留空）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|Content")
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> RealisticBuckets;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMesh>> RealisticBucketMeshes;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMesh>> NodeBucketMeshes;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMesh>> PropBucketMeshes;

	TArray<bool> NodeBucketMeshTried;
	TArray<bool> PropBucketMeshTried;

	std::vector<FSceneChunkContent> ChunkCache;
	std::vector<World::WorldGen::ChunkCoord> PendingChunks;

	// ---- 当前窗口 ----
	std::uint32_t WindowSerial = 0;
	std::uint32_t WindowSeed = 0;
	int32 WindowCenterTileX = 0;
	int32 WindowCenterTileY = 0;
	int32 WindowTilesPerSide = 0;

	// ---- S28/S29 写实/高精度资产 ----
	TArray<FSceneRealAsset> RealAssets;
	TArray<bool> RealMeshTried;
	bool bRealAssetManifestLoaded = false;

	/**
	 * 包体裁剪：/Game/Realistic/Env/{S28,S29} 已从 cook 列表移除，但 s28/s29 清单仍随包
	 * （Tools/make-package.ps1 的松文件），所以写实网格必然加载失败。第一次失败只报一条
	 * [ASSET] Warning，之后静默跳过；每个桶的 RealMeshTried 保证不会重复 LoadObject。
	 */
	bool bRealAssetMissingWarned = false;
	bool bRealisticAssets = true;
	/** 默认走高精集（S29 是当前交付状态）；清单缺失时 IsHighPolyAssetsEnabled() 自动退回 S28。 */
	bool bHighPolyAssets = true;
	int32 HighPolyAssetCount = 0;
	int32 HighPolyInstances = 0;

	// ---- 清单第 1 项：距离 LOD 状态 ----
	bool bDistanceLod = true;       // 默认开：近高模/远低模
	int32 LodNearTiles = 48;        // <= 48 m 强制高模
	int32 LodFarTiles = 160;        // >= 160 m 强制低模；之间按哈希抖动过渡
	int32 LodHighInstances = 0;     // 本帧实际高模实例数
	int32 LodLowInstances = 0;      // 本帧实际低模实例数

	// ---- 统计 ----
	int32 Rebuilds = 0;
	int32 HiddenNodes = 0;
	int32 LoadedContentMeshes = 0;
	int32 LoadedRealMeshes = 0;
	int32 RealisticInstances = 0;
	bool bStructureDirty = false;
	double LastRefreshMs = 0.0;
	double PeakRefreshMs = 0.0;
	double TotalGenerationMs = 0.0;
};
