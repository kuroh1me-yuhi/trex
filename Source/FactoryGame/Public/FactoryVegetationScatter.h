// world - E2b: biome-driven vegetation scatter (cards 0-400 m, impostors 400 m+).
//
// The E2a report measured plains grass at 0.21-0.35 clusters / 100 m^2. This subsystem brings
// the plain up to 40 clusters / 100 m^2 near the camera and fills the distance with the baked
// cards, then with unlit impostor billboards past 400 m.
//
// Design rules (from the E2b brief):
//   * HISM only, one component per (layer, card type). No actor per plant.
//   * 64 m chunks; instances are regenerated when the camera crosses a chunk boundary, so the
//     window follows the player without a per-frame cost.
//   * Deterministic: every chunk's layout comes from a hash of (seed, chunkX, chunkY, band), so
//     the same seed and the same coordinate always scatter the same way.
//   * Biome driven: TerrainGenerator::SampleBiomeWeights per 1 m tile decides which card type is
//     planted; sand/rock get the dry cards, forest gets ferns and shrubs.
//   * Cards face a random yaw, sit on the sampled ground height, and are scaled +/-20% with two
//     alternating card variants so 200 m of continuous grass does not visibly repeat.
//
//   world.veg.scatter 0|1          enable/disable (perf A/B)
//   world.veg.density <scale>      density multiplier (default 1.0)
//   world.veg.stats                instance / triangle / draw-call counts
//   world.veg.rebuild              force a window rebuild now
//   world.w1.vegbudget <ms>        W2VEGLOAD: per-frame budget of the streamed near band (2.0)
//   world.w1.vegchunks <n>         W2VEGLOAD: vegetation chunks built per frame (2)

//   world.w1.vegslice <n>          W2VEGSLICE: candidates processed per pump (256)

//   world.w1.styleonly 0|1         W2STYLE: stylised vegetation meshes only (1)
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Subsystems/WorldSubsystem.h"
#include "Tickable.h"

#include "FactoryVegetationScatter.generated.h"

class UHierarchicalInstancedStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;

/** One scatter layer: what a chunk plants at a given distance from the camera. */
enum class EVegLayer : uint8
{
	NearGeometry = 0,   // 0-20 m: real PolyHaven grass meshes
	NearCards = 1,      // 0-20 m: baked cards, 8-12 per cluster
	TallForbs = 2,      // 0-15 m: tall forb / fern mix so the near band has ankle height
	MidCards = 3,       // 20-150 m: cards only
	FarCards = 4,       // 150-400 m: big low-density cards
	Impostors = 5,      // 400 m-4 km: unlit yaw impostor billboards
	Props = 6,          // E5: the S52 scanned props (roots / moss / boulders / pebbles)
	Trees = 7,          // E9: Megaplant trees drawn as flat impostor cards (every non-hero tree)
	GroundCover = 8,    // E9: wide low ground-cover mats for the 0-25 m band
	Count = 9
};

/** E5: which scanned-prop family a bucket belongs to (drives density and placement rule). */
enum class EPropBiome : uint8
{
	Forest = 0,   // tree roots, moss patches, deadwood
	Slope = 1,    // boulders, stone clusters, flat slabs - slope weighted
	River = 2,    // stream pebbles, swamp moss - water weighted
	Count = 3
};

/** Fixed bucket table entry: one HISM component per entry. */
struct FVegBucketDef
{
	const TCHAR* MeshPath;
	const TCHAR* MaterialPath;   // material instance applied to the bucket (nullptr = mesh default)
	EVegLayer Layer;
	float WidthCm;
	float HeightCm;
};

class AFactoryVegetationScatter;

/**
 * E9: one Megaplant tree that the near band wants as a real (low-LOD) skeletal mesh.
 * The species index points into the species table in FactoryVegetationScatter.cpp; the
 * transform is already world-space and height-normalised to the species' art-directed size.
 */
struct FMegaTreeRequest
{
	FTransform Transform = FTransform::Identity;
	int32 Species = INDEX_NONE;
	float DistanceCm = 0.0f;
};

/** One scattered plant, resolved before it is written into a HISM bucket. */
struct FVegScatterInstance
{
	FVector Location = FVector::ZeroVector;
	FQuat Rotation = FQuat::Identity;
	FVector Scale = FVector::OneVector;
	int32 Bucket = INDEX_NONE;
	/** E5: which prop family this instance belongs to (-1 = not a scanned prop). */
	int8 PropBiome = -1;
};

/**
 * C2: 放置建筑时摧毁的植被统计（草 / 道具 / 树 + 木材）。
 * 树走 W4 的 RemoveTreeInstance（sidecar 持久化），草/道具直接 RemoveInstances，
 * 并把矩形记进 ClearedVegRects，后续 chunk 重建不会种回来。
 */
struct FC2VegDestroyStats
{
	int32 Grass = 0;   // 几何草 / 草卡 / 高草 / 地面覆盖
	int32 Props = 0;   // 扫描道具（石头、苔藓、树根…）
	int32 Trees = 0;   // 4 个静态树 HISM
	int32 Wood = 0;    // 树掉落的木材（进背包另开任务）
	int32 Other = 0;   // 远景 impostor 等
	int32 Total() const { return Grass + Props + Trees + Other; }
	const TCHAR* Summary() const;
};

UCLASS()
class FACTORYGAME_API AFactoryVegetationScatter : public AActor
{
	GENERATED_BODY()

public:
	AFactoryVegetationScatter();

	/** Replace every bucket's instances in one go. */
	void ApplyInstances(const TArray<FVegScatterInstance>& Instances);

	/**
	 * E9: place the near Megaplant trees as skeletal mesh components (at most
	 * MegaTreeSkeletalMax, sorted by distance by the caller). Forces the LAST skeletal LOD on
	 * every one of them: the user asked for the new trees to be "flatter", and the last LOD of a
	 * Megaplant tree is a few hundred triangles - a flat, cheap silhouette instead of a full
	 * 300 k-triangle canopy. Components are pooled and reused across rebuilds.
	 */
	void ApplyMegaTrees(const TArray<FMegaTreeRequest>& Requests);

	/** Wipe the buckets (world.veg.scatter 0). */
	void ClearAll();

	/** Log instance / triangle / draw-call counts for the report. */
	void LogStats(const TCHAR* Reason) const;

	/** Count instances whose XY falls inside a box, per layer (OutCounts has Count slots). */
	void CountInstancesInBox(const FVector& Center, float HalfCm, int32* OutCounts) const;

	// ---- C2: 放置建筑时摧毁足迹内的植被 ----
	/**
	 * 清掉世界 XY 矩形（cm，闭区间）内的全部植被实例。
	 * 树走 W4 的 RemoveTreeInstance（sidecar + 木材 + toast），
	 * 草/道具走 HISM 的 RemoveInstances（一次批量，不触发 chunk 重建）。
	 */
	FC2VegDestroyStats DestroyVegetationInRect(float X0, float Y0, float X1, float Y1);

	/** 记一个「被建筑压平/清空」的矩形；ApplyInstances 会跳过落在这里的实例。 */
	void AddClearedRect(float X0, float Y0, float X1, float Y1);
	bool IsInsideClearedRect(float X, float Y) const;
	/** 清空全部矩形（换世界/读档时用；建筑占位格本身仍然过滤）。 */
	void ClearClearedRects();
	int32 GetClearedRectCount() const { return ClearedVegRects.Num(); }

	/** 建筑占位格（来自 sim world 的 Machine/Belt/Pipe）；rebuild 时统一过滤掉植被。 */
	void SetOccupiedTiles(const TSet<FIntPoint>& InTiles);
	bool IsTileOccupiedByBuilding(int32 TileX, int32 TileY) const;
	/** 上一次 ApplyInstances 因为「建筑占位/已清空矩形」被跳过的实例数。 */
	int32 GetSuppressedInstanceCount() const { return SuppressedInstances; }

	/** E5: which prop family instance N of a prop bucket belongs to (-1 = not a prop). */
	int8 PropBiomeAt(int32 BucketIndex, int32 InstanceIndex) const;

	/** E5: per-biome scanned-prop instance counts of the last ApplyInstances. */
	int32 PropBiomeCounts[static_cast<int32>(EPropBiome::Count)] = {0, 0, 0};
	/** E5: triangles contributed by the scanned props, per biome. */
	mutable int32 PropBiomeTriangles[static_cast<int32>(EPropBiome::Count)] = {0, 0, 0};
	/** E5: prop buckets that received at least one instance (= prop draw calls in the table). */
	mutable int32 PropActiveBuckets = 0;
	/** E5: prop buckets with an instance within PropDrawRadiusCm of the camera. */
	mutable int32 PropNearBuckets = 0;

	/** E9: Megaplant skeletal trees actually placed by the last rebuild (cap 60). */
	int32 MegaTreeSkeletals = 0;
	/** E9: tree impostor cards written by the last rebuild. */
	int32 MegaTreeCards = 0;

	// ---- W4: 可删除的静态树（64 m chunk 分桶的 sidecar 持久化）----
	/** One removed tree: world position (pivot at ground) + species bucket index. */
	struct FRemovedTree
	{
		FVector Location = FVector::ZeroVector;
		int32 Species = 0;
	};

	/**
	 * 按 64 m chunk 分桶的删除记录。第一次生成某个 chunk 的树时按需读
	 * `Saved/TreeRemovals/<seed>/chunk_<x>_<y>.txt`，之后驻留内存。
	 * 文件格式是每行 `species x y z`（不引 Json 模块；报告里说明）。
	 */
	TMap<FIntPoint, TArray<FRemovedTree>> RemovedTreesByChunk;
	TSet<FIntPoint> LoadedRemovalChunks;
	/** 已删除树数 / 累计木材数（HUD toast + 报告用）。 */
	int32 RemovedTreeCount = 0;
	int32 TreeWoodCount = 0;

	/** 该 chunk 的 sidecar 是否已读进内存。 */
	void EnsureRemovalChunkLoaded(const FIntPoint& Chunk);
	/** 该位置是否在删除记录里（XY 容差 60 cm）。 */
	bool IsTreeRemoved(const FIntPoint& Chunk, const FVector& WorldLocation) const;
	/** 记一条删除并立即写回该 chunk 的 sidecar；返回 false = 本 chunk 记录已满。 */
	bool RecordRemoval(const FIntPoint& Chunk, int32 Species, const FVector& WorldLocation);
	/** 把世界坐标最近的树实例删掉（<= MaxDistCm）；成功时 Out* 带物种/木材。 */
	bool RemoveTreeNear(const FVector& WorldLocation, float MaxDistCm, int32& OutSpecies,
	                    int32& OutWood);
	/** 交互入口：准星射线命中的 HISM 组件 + 实例索引。 */
	bool RemoveTreeInstance(int32 BucketIndex, int32 InstanceIndex, int32& OutSpecies,
	                        int32& OutWood);
	/** 当前树实例总数（4 个静态树 HISM 桶）。 */
	int32 GetTreeInstanceCount() const;
	int32 GetRemovedTreeCount() const { return RemovedTreeCount; }
	int32 GetTreeWoodCount() const { return TreeWoodCount; }
	/** 64 m chunk size (cm) — 与地形编辑 chunk 流式系统同一粒度。 */
	static constexpr float TreeChunkSizeCm = 6400.0f;
	/** Per-chunk removal cap (sidecar safety). */
	static constexpr int32 MaxRemovalsPerChunk = 4096;

	int32 NumBuckets() const { return Buckets.Num(); }
	/** C2: 某个 HISM 桶属于哪一层（GBucketDefs 是 .cpp 内部的；验收选点用）。 */
	EVegLayer GetBucketLayer(int32 BucketIndex) const;

	const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& GetBuckets() const
	{
		return Buckets;
	}

	/** turn 15: far-field mountain buckets (downloaded Iceland meshes). */
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& GetMountainBuckets() { return MountainBuckets; }
	/** turn 16: per-bucket mesh bottom (Min.Z) so a scaled mountain base meets the ground. */
	TArray<float> MountainBottomCm;
	TArray<float>& GetMountainBottomCm() { return MountainBottomCm; }
	/** turn 15: last 2 km cell the mountain grid was built for. */
	FIntPoint& GetLastMountainCell() { return LastMountainCell; }

private:
	UPROPERTY()
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> Buckets;

	/** turn 15: far-field mountain models (downloaded Iceland meshes), one HISM per mesh. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> MountainBuckets;

	/** turn 15: last 2 km cell the mountain grid was built for (0-cost guard). */
	FIntPoint LastMountainCell = FIntPoint(MAX_int32, MAX_int32);

	/**
	 * E9: pooled skeletal-tree components (at most 60). Reused across rebuilds so a chunk
	 * boundary crossing moves a tree instead of creating a new component every time.
	 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<class USkeletalMeshComponent>> MegaTreeComps;
	/** E9: per-species mesh cache, indexed by the species table in the .cpp. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<class USkeletalMesh>> MegaTreeMeshes;

	/**
	 * E7: the impostor billboards share M_VegCard_Impostor, whose baked atlas is olive
	 * (median hue 73 deg) so the 400 m-4 km treeline reads dry. One dynamic instance carries
	 * the healthy-green Tint / EmissiveBoost for both impostor buckets - created once, reused
	 * by every rebuild, so it costs zero assets and zero extra draw calls.
	 */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> ImpostorMid;

	/**
	 * W1: the same trick for the Megaplant TREE cards. The Trees layer never got the E7 tint,
	 * which is why the 40-180 m billboards read as black spires against the sky: the atlas is
	 * an unlit emissive sample, and at that distance the untinted olive (hue 73 deg, and dark
	 * once fog/tonemap take their share) has nothing left in the green band. Its own MID, so
	 * the forest floor impostors keep their own tint.
	 */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> TreeMid;

	/**
	 * Z4: the 15 tone buckets (5 grass species x 3 tones) are the same meshes with the same
	 * MI_Fol_Grass_AlphaCut - the StyleHex grass master exposes Base Color / Top Color as plain
	 * vector parameters, so a tone is one MID per bucket, created once here and reused by every
	 * rebuild. Indexed by bucket index (38..52); empty slots elsewhere.
	 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> Z4GrassToneMids;

	/**
	 * Z4: one leaf MID per tree bucket (Color Base / Color Top), so the forest has 2-3 distinct
	 * greens instead of one. Created from the mesh's own leaves material, assigned to every
	 * material slot whose name contains "Leaves" (the trunk keeps its own material).
	 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> Z4TreeLeafMids;

	/** Z8: 与 Z4TreeLeafMids 同索引的 tone（0 深绿 / 1 橡树绿 / 2 桦树黄绿）。 */
	UPROPERTY(Transient)
	TArray<uint8> Z4TreeLeafTone;

	/**
	 * Z8: 树叶观感覆盖（lead 反馈"树冠像一坨坨绿色像素块"）。
	 * 叶片母材质自带 `Local Gradient Color Contrast`（0.9）—— 相邻叶卡的明暗差太大，远看就是
	 * 高对比的像素沙拉；把它压到 0.3-0.45 再稍微提亮基色，树冠才会读成一团有体积的绿。
	 * 这里存成成员是为了让 `world.z4.leaf` 能在不重建的前提下现场调参做 A/B。
	 */
	float Z4LeafContrast = 0.00f; // Z8c: lead 选定的 C 档，压掉叶卡明暗反差（=像素沙拉根因）
	float Z4LeafBaseScale = 0.30f;
	float Z4LeafTopScale = 0.30f;
	/** Z8b: Subsurface Color 乘性缩放，C 档 = 0.10；设回 1.0 即完全不碰。 */
	float Z4LeafSubsurfaceScale = 0.10f;

public:
	/** Z8: 重写所有已树叶 MID 的对比度/亮度（world.z4.leaf 调用）。 */
	void Z4ApplyLeafLook(float Contrast, float BaseScale, float TopScale,
	                     float SubsurfaceScale = 1.0f);

public:
	/** Total instances written by the last ApplyInstances. */
	int32 InstanceCount = 0;
	/** E5: per-instance family tag, parallel to each prop bucket's HISM instance order. */
	TArray<TArray<int8>> PropBucketBiomes;

	/** Instances per layer for the report. */
	int32 LayerCounts[static_cast<int32>(EVegLayer::Count)] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
	/** Triangles per layer (instance count x mesh triangles), filled by LogStats. */
	mutable int32 LayerTriangles[static_cast<int32>(EVegLayer::Count)] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
	mutable int32 LastDrawCalls = 0;

	// ---- C2: 放置建筑后不再种回来的两类屏蔽 ----
	/** 被建筑清空的矩形（世界 cm，闭区间）：X0,Y0,X1,Y1。 */
	TArray<FVector4> ClearedVegRects;
	/** 建筑占位格（sim world）：每格 1 m。 */
	TSet<FIntPoint> OccupiedTiles;
	/** 上一次 ApplyInstances 被屏蔽掉的实例数（草/道具/树一起）。 */
	int32 SuppressedInstances = 0;
};

/**
 * W2VEGLOAD: what one streamed vegetation batch placed. These are the numbers the
 * [W2GRASS] / [W8FLOWER] lines print, accumulated over the chunks of one window batch.
 */
struct FW2VegStreamStats
{
	int32 Grass = 0;
	int32 GrassNear = 0;
	int32 GrassMid = 0;
	int32 GrassArid = 0;
	int32 Flowers = 0;
	int32 FlowerNear = 0;
	int32 FlowerMid = 0;
	int32 FlowerArid = 0;
	/** Z4: 三色调分布（0 黄绿 / 1 深绿 / 2 枯黄）与近水芦苇数，供 [Z4GRASS] 行验收。 */
	int32 GrassTone[3] = {0, 0, 0};
	int32 FlowerTone[3] = {0, 0, 0};
	int32 Reeds = 0;
	/** Z8: 0-6 m 近景细节草实例数（lead 反馈"眼高是绿地毯"后追加的那一层）。 */
	int32 NearDetail = 0;
};

/**
 * W2VEGSLICE: one candidate instance the job has already resolved but not yet written into its
 * HISM bucket. bFlower / bNearBand are the only two things the old in-loop stats needed.
 */
struct FVegChunkPendingInstance
{
	FVegScatterInstance Instance;
	bool bFlower = false;
	bool bNearBand = false;
};

/**
 * W2VEGSLICE: the resumable state of ONE 64 m vegetation chunk.
 *
 * One chunk measured ~19-20 ms of work, so building a whole chunk in the frame the queue reached
 * it hitched even with world.w1.vegchunks 1. A chunk is a job now: the candidate grids and the
 * two RNG stream seeds are fixed once per chunk (never per slice), and a pump advances
 * at most world.w1.vegslice candidates before the frame gives the rest back.
 *
 * Determinism: the stream state and the candidate counter live here, so a job resumed on a later frame
 * continues the exact draw sequence the single-pass build consumed - where a slice boundary falls
 * cannot change one candidate. The resolved instances are buffered in candidate order and
 * committed to the HISM buckets only when the job completes.
 *
 * Plain struct on purpose: not a USTRUCT, no reflection, no UHT involvement.
 */
struct FVegChunkJob
{
	/** 64 m chunk this job builds. */
	FIntPoint Chunk = FIntPoint(MAX_int32, MAX_int32);
	/**
	 * Camera position the chunk was planned with. Every candidate of this chunk tests
	 * its distance against THIS one position (the single-frame build used one frame's
	 * camera too), so a moving player cannot make the layout depend on frame timing.
	 */
	FVector CameraPlanar = FVector::ZeroVector;
	bool bActive = false;
	/** false = the grass ('G2GR') pass, true = the flower ('FLWR') pass. */
	bool bFlowerPhase = false;
	/** Next candidate of the current phase (0 .. GrassCount-1 / FlowerCount-1). */
	int32 CandidateIndex = 0;
	/** Candidates actually processed by this job (the candidates= column of [W2VEGSLICE]). */
	int32 CandidatesDone = 0;
	int32 GrassCount = 0;
	int32 GrassGridSide = 1;
	int32 FlowerCount = 0;
	int32 FlowerGridSide = 1;
	float GrassCellCm = 1.0f;
	float FlowerCellCm = 1.0f;
	float GrassCandidateDensity = 1.0f;
	float FlowerCandidateDensity = 1.0f;
	/**
	 * Z4: slope grid of this chunk (cm per 1 m tile, central difference), 9x9 nodes on an 8 m
	 * lattice. The grass pass needs "35 deg and steeper loses its grass", but a candidate sits
	 * every ~0.5 m, so sampling four terrain heights per candidate would dominate the job;
	 * 81 samples per chunk + bilinear lookup is free by comparison.
	 */
	bool bZ4SlopeReady = false;
	float Z4SlopeCmPerTile[81] = {};
	/**
	 * Deterministic stream state of the two passes: the current seed of the grass
	 * ('G2GR') and the flower ('FLWR') stream. The engine RNG type stays in the .cpp -
	 * FRandomStream::GetCurrentSeed()/Initialize() round-trip this seed bit-exactly, so a
	 * slice resumes the stream exactly where the previous slice stopped it.
	 */
	int32 GrassRngSeed = 0;
	int32 FlowerRngSeed = 0;
	/** Resolved instances, in candidate order, until the job completes. */
	TArray<FVegChunkPendingInstance> Pending;
	/** Pumps that advanced this job (the slices column of [W2VEGSLICE]). */
	int32 Slices = 0;
	double StartSeconds = 0.0;

	/** Buffer one resolved instance. */
	void AddPending(const FVegScatterInstance& In, bool bInFlower, bool bInNearBand)
	{
		FVegChunkPendingInstance& Entry = Pending.AddDefaulted_GetRef();
		Entry.Instance = In;
		Entry.bFlower = bInFlower;
		Entry.bNearBand = bInNearBand;
	}

	/** Drop everything; the pending buffer keeps its capacity for the next chunk. */
	void Reset()
	{
		Chunk = FIntPoint(MAX_int32, MAX_int32);
		CameraPlanar = FVector::ZeroVector;
		bActive = false;
		bFlowerPhase = false;
		CandidateIndex = 0;
		CandidatesDone = 0;
		GrassCount = 0;
		GrassGridSide = 1;
		FlowerCount = 0;
		FlowerGridSide = 1;
		GrassCellCm = 1.0f;
		FlowerCellCm = 1.0f;
		GrassCandidateDensity = 1.0f;
		FlowerCandidateDensity = 1.0f;
		bZ4SlopeReady = false;
		GrassRngSeed = 0;
		FlowerRngSeed = 0;
		Pending.Reset();
		Slices = 0;
		StartSeconds = 0.0;
	}
};

UCLASS()
class FACTORYGAME_API UFactoryVegetationScatterSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual bool IsTickable() const override { return bEnabled; }
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** Number of buckets in the scatter actor's table. */
	static int32 BucketCount();
	/** Density in clusters / 100 m^2 for a layer. */
	static float LayerDensity(EVegLayer Layer);

	void SetEnabled(bool bInEnabled);
	void SetDensityScale(float InScale);
	void Rebuild(bool bForce);
	void LogStats() const;

	// ---- W2VEGLOAD: incremental, budgeted near-vegetation streaming ----
	/**
	 * (Re)plan the 64 m chunk window for a camera chunk: the player's own chunk first, then the
	 * ring nearest-first. Chunks that left the window are dropped from the queue immediately -
	 * their instances were already removed by the ApplyInstances() that precedes this call.
	 */
	void QueueVegWindow(const FIntPoint& Center);
	/**
	 * Build the queued chunks within world.w1.vegchunks / world.w1.vegbudget; returns how many
	 * chunks were built this call. Safe to call every frame (a no-op with an empty queue).
	 */
	int32 PumpVegChunkQueue();

	/** True while the window still has work: queued chunks, or one chunk mid-slice. */
	bool HasPendingVegChunks() const { return PendingVegChunks.Num() > 0 || VegJob.bActive; }

	/** 64 m chunks whose geometry grass + flowers are still waiting (priority order). */
	TArray<FIntPoint> PendingVegChunks;
	/** Chunks already streamed into the near buckets of the current window batch. */
	TSet<FIntPoint> BuiltVegChunks;
	/** [W2GRASS] / [W8FLOWER] counters of the batch being drained. */
	FW2VegStreamStats VegBatchStats;
	/** [W2VEGLOAD] batch counters: queued at plan time, built so far, milliseconds spent. */
	int32 VegBatchQueued = 0;
	int32 VegBatchBuilt = 0;
	double VegBatchMs = 0.0;
	bool bVegBatchActive = false;
	/** The rendered-surface sampler has to be rebuilt on the next pump (set per batch). */
	bool bVegSurfaceDirty = true;

	/**
	 * W2VEGSLICE: the chunk job being sliced across frames (world.w1.vegslice candidates per pump).
	 * Only one chunk is in flight at a time; QueueVegWindow() drops it together with the window.
	 */
	FVegChunkJob VegJob;

	bool bEnabled = true;
	/** E2b v2: point the terrain at the S50 instance (macro variation) on the first rebuild. */
	bool bApplyGround = true;
	/** E2b v3: OFF by default until the world-projected macro noise stops striping slopes. */
	bool bGroundMacro = false;
	/** E3: the default terrain material has been pushed to the world view (once). */
	bool bGroundMaterialApplied = false;
	float DensityScale = 1.0f;
	/** E5: scanned-prop density multiplier (world.veg.props density <scale>). */
	float PropDensityScale = 1.0f;
	/** E5: hard cap for the scanned props across all three biomes. */
	int32 MaxPropInstances = 12000;
	/**
	 * E5: props only exist inside this radius, and the prop buckets are culled at the same
	 * distance (round 2: 90 m). A 2-3 m detail prop has no business at 300 m - the first pass
	 * kept 6 600 of them alive and measured 130 M triangles.
	 * C2: 150 m -> 90 m（道具是树的 LOD 修完之后最大的三角来源，见 .cpp 的 PropCullCm；
	 * 90 m 也是 E5 原始规格，W4 抬到 150 m 后三角超标）。
	 */
	float PropRadiusCm = 9000.0f;
	/** E5: instances placed by the last rebuild, per biome (0 forest / 1 slope / 2 river). */
	int32 PropInstancesByBiome[static_cast<int32>(EPropBiome::Count)] = {0, 0, 0};
	/** Seed the scatter layout. */
	int32 Seed = 20261122;
	/** Hard cap so a bad density cannot melt the GPU. */
	int32 MaxInstances = 165000;

private:
	TWeakObjectPtr<AFactoryVegetationScatter> Scatter;
	FIntPoint LastChunk = FIntPoint(MAX_int32, MAX_int32);
	FVector LastCamera = FVector(FLT_MAX, FLT_MAX, FLT_MAX);
	double LastRebuildSeconds = 0.0;
	int32 RebuildCount = 0;

	/**
	 * W5 草悬空：地形组件「编辑触发重建」的累计计数（近景 + LOD）。它一变就说明地面几何被
	 * 改过，旧实例已经悬空；等 TerrainEditSettleSeconds 内不再有新重建（且没有排队中的编辑块）
	 * 再重建一次散射。
	 */
	int32 LastTerrainEditCount = 0;
	/** 方案 B：固定地图当前种子。换新世界后旧植被仍按旧地表高度摆着，靠它触发一次重算。 */
	uint32 LastFixedMapSeed = 0;
	float TerrainEditSettleSeconds = 0.0f;
	bool bTerrainEditPending = false;
};
