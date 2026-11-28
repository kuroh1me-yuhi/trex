// world - 固定大地图地形（方案 B）：放弃手动 Landscape，运行时烘焙一张 8.064 km × 8.064 km 的
// 程序化分块网格，然后把「流式窗口 / 重锚（rebase）」整套逻辑关掉。
//
// 为什么这样做（决策背景）：
//   - 手动 Landscape 需要编辑器里手工雕刻/导入，和 TerrainGenerator（噪声 + 群系 + 河湖）两条真值
//     源打架：存档、机器落地高度、植被贴地都按 SampleHeightCm 算，Landscape 却按手工资产算。
//   - 所以改为「地图有多大就一次算多大」：16×16 = 256 块，每块 504 m（50400 cm）= 8064 m 见方，
//     以原点为中心（±4032 m）。地块是 1 m 一格，所以一块 = 504×504 格。
//   - 不再按玩家位置增删地块（StreamWindow / TerrainLod 的 rebase 全部跳过），玩家走多远看到的
//     都是同一张地图；代价是显存/三角形上限固定，靠 3 级 LOD 摊掉。
//
// 为什么是 4 / 8 / 14 m 三级步长（而不是 4/8/16）：
//   504 不能被 16 整除（504 / 16 = 31.5），BuildGrid 里 QuadsX = SizeTiles / StepTiles 是整数除法，
//   除不尽就会在块边缘丢掉半格 → 块与块之间出现一格宽度的高度差裂缝。
//   504 = 4 × 126 = 8 × 63 = 14 × 36，14 是「能整除 504 且最接近 4×（16）」的步长，所以三级定为
//   4 / 8 / 14 m。每块顶点数 127² / 64² / 37²，都远小于 UFactoryTerrainChunkMesh 的 6 万顶点上限。
//
// 为什么复用 UFactoryTerrainChunkMesh（而不是新造一个类的组件）：
//   - 地形 raycast 自检、玩家落地、植被贴地采样（FRenderedTerrainSampler::Build）都是按
//     IsA<UFactoryTerrainChunkMesh>() 或者 GetComponents<UFactoryTerrainChunkMesh>() 过滤的；
//     新类会直接掉出这些采样集合，表现为「草悬空 / 落地点偏 / 自检报没有地形」。
//   - BuildFromData 已经是「worker 算 + GT 只 upload」的现成接口，正好是我们需要的形状。
#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "FactorySim/Core/World/TerrainGenerator.h"
#include "FactoryTerrainMesh.h"

#include <atomic>

#include "FactoryFixedTerrain.generated.h"

class UMaterialInterface;

/**
 * 固定地图总开关（`world.terrain.fixedmap`，默认 0 = 关闭，旧流送行为逐帧不变）。
 * 0 = 退回旧的按玩家位置流送（StreamWindow + TerrainLod），留给 A/B 与回退用。
 */
FACTORYGAME_API int32 GetTerrainFixedMapEnabled();

/** 一块的 LOD / 碰撞状态（纯值结构，不进反射：256 份，每帧要遍历两次）。 */
struct FFactoryFixedBlockState
{
	int32 BlockX = 0;
	int32 BlockY = 0;
	/** 已经上传到网格里的步长（m，= StepTiles）；0 = 还没生成过。 */
	int32 Step = 0;
	/** 当前应该用的步长（按 Chebyshev 半径算出来的目标 LOD）。 */
	int32 WantedStep = 0;
	bool bCollision = false;
	bool bWantedCollision = false;
	/** 已经在 Pending 队列里（防止重复入队）。 */
	bool bQueued = false;
	/** 当前网格组件的可见性（距离剔除结果；缓存起来避免每帧重复 SetVisibility）。 */
	bool bVisible = false;
	int32 Triangles = 0;
};

/**
 * 一块的 worker 构建任务。
 * 结构与 UFactoryTerrainMeshComponent::FNearBuildJob 同款（那边已验证）：任务持有
 * TerrainGenerator 的**值拷贝**，worker 只读它；GT 只读 bDone==1 之后的 Data。
 */
struct FFactoryFixedBlockJob
{
	FFactoryFixedBlockJob() : Terrain(0u) {}

	/** TerrainGenerator 只有纯值 Settings、没有默认构造，所以这里显式给 seed 0 再整体覆盖。 */
	World::WorldGen::TerrainGenerator Terrain;
	FFactoryTerrainMeshBuilder::FBuildParams Params;
	TSharedPtr<FFactoryTerrainMeshData> Data;
	FString CachePath;
	uint32 Fingerprint = 0;
	uint32 Seed = 0;
	int32 FlatIndex = 0;
	int32 BlockX = 0;
	int32 BlockY = 0;
	int32 StepTiles = 0;
	bool bCollision = false;
	bool bCacheEnabled = false;
	/** 缓存文件存在（不一定能读出来：版本/指纹不匹配时 ReadBlockCache 返回 false）。 */
	bool bCacheFilePresent = false;
	bool bCacheHit = false;
	bool bCacheWritten = false;
	/** InvalidateAll / 布局变化时递增；upload 时对不上就丢弃（避免旧 LOD 盖在新状态上）。 */
	int32 Generation = 0;
	double BuildMs = 0.0;
	double CacheMs = 0.0;
	std::atomic<int32> bDone{0};
};

/**
 * 固定大地图地形：持有 16×16 份 UFactoryTerrainChunkMesh（**懒创建**：某块第一次需要时才建组件）。
 *
 * 生命周期：AFactoryWorldView 在构造函数里 CreateDefaultSubobject 并 SetupAttachment(SceneRoot)，
 * BeginPlay 里把地形材质灌进来；之后每帧由 AFactoryWorldView::Tick 调 WantsRestream / Update，
 * 每帧调 Pump 收 worker 结果（upload 在 GT、按 budgetms 限流）。
 *
 * 组件 transform 必须保持 identity：BuildGrid 写出来的顶点就是**世界厘米**，这也是旧近景区块与
 * FRenderedTerrainSampler 的既有约定。
 */
UCLASS(ClassGroup = (World), meta = (BlueprintSpawnableComponent))
class FACTORYGAME_API UFactoryFixedMapTerrain : public USceneComponent
{
	GENERATED_BODY()

public:
	UFactoryFixedMapTerrain();

	/**
	 * 建状态表（不建 256 个组件 —— 见懒创建）。
	 * @param Owner   组件宿主（一般是 AFactoryWorldView）；nullptr 时用 GetOwner()。
	 * @param Material 地形材质（可空，之后 SetTerrainMaterial 也能补）。
	 */
	void Initialize(AActor* Owner, UMaterialInterface* Material);

	void SetTerrainMaterial(UMaterialInterface* Material);
	UMaterialInterface* GetTerrainMaterial() const { return TerrainMaterial; }

	/**
	 * 重算每块的**目标** LOD / 碰撞并入队（不在这里 upload：GT 时间要留给 Pump）。
	 * @param bImmediate true = 忽略 budgetms，尽量一次把能做完的都 upload（启动/瞬移用）。
	 */
	void Update(const World::WorldGen::TerrainGenerator& Terrain, int32 CenterTileX, int32 CenterTileY,
	            bool bImmediate);

	/**
	 * 推进流水线：先补满在飞 worker（最多 4 个），再在预算内把已完成的任务 upload 到 GT。
	 * @param BudgetMs < 0 时取 `world.terrain.fixedmap.budgetms`。
	 * @return 本次 upload 的块数（>0 说明地形这一帧有变化）。
	 */
	int32 Pump(const World::WorldGen::TerrainGenerator& Terrain, double BudgetMs = -1.0);

	/**
	 * 需不需要重算 LOD 表（玩家换了 block，或者还没建过）。
	 * @param bOutImmediate true = 首帧，调用方可以传 bImmediate=true 一次建满。
	 */
	bool WantsRestream(int32 CenterTileX, int32 CenterTileY, bool& bOutImmediate);

	/**
	 * 距离可见性剔除（`world.terrain.fixedmap.radius`，默认 2000 m，0 = 全可见）。
	 * 只留相机半径内的精块可见，LOD 仍按到锚点的距离切；远景由外圈粗 LOD 裙边负责。
	 * 有碰撞的那一圈永远可见（否则玩家会踩在空气上）。每帧由 WorldView 的 fixed 分支调用。
	 */
	void UpdateVisibility(const FVector& CameraLocationCm);

	/** 丢掉所有已建网格并重新排队（地形编辑压平后 / 换图后 / 控制台命令用）。 */
	void InvalidateAll();

	/** 删除当前 seed 的缓存目录，返回删掉的字节数。 */
	int64 ClearCache();

	int32 GetBlockCount() const { return Blocks.Num(); }
	int32 GetBuiltCount() const;
	int32 GetTriangleCount() const;
	/** 当前可见（未被半径剔除）的块数 / 全部块数 —— 心跳与 A/B 用。 */
	int32 GetVisibleBlockCount() const;
	/** 外圈粗 LOD 已铺 / 应铺块数。 */
	int32 GetSkirtBuiltCount() const { return SkirtNextIndex; }
	int32 GetSkirtIndexCount() const;
	/** 外圈粗 LOD 环块数（不含中心 4 块覆盖层）。 */
	int32 GetSkirtRingCount() const;

	/**
	 * 带碰撞的块数 —— 也就是「玩家脚下真正有碰撞」的块数量。
	 * 旧模式（近景 chunk 窗口）用 `TerrainMesh->GetCollisionChunkCount() >= 9` 做自检判据，
	 * 固定地图下 TerrainMesh 恒空，所以自检要改看这里（radius0 = 1 → 期望 9）。
	 */
	int32 GetCollisionBlockCount() const;

	/**
	 * 同步把「有碰撞的那一圈」（radius0 内的块）建完 —— 只在 bImmediate（启动首帧 / 瞬移）时调用。
	 * 为什么允许阻塞 GT：旧 StreamWindow 在 bImmediate 时就是同步建 3×3 近景区块的，否则玩家
	 * 会先落到没有碰撞的空处（穿地）。这里沿用同样的取舍，但**有硬上限** MaxWaitMs，宁可少建
	 * 一块也不让主线程真的卡死。
	 * @return 完成后的 GetCollisionBlockCount()。
	 */
	int32 BuildNow(const World::WorldGen::TerrainGenerator& Terrain, double MaxWaitMs = 3000.0);

	/**
	 * 在调用线程上同步建一块（缓存命中就只读盘），用于 BuildNow 的「必须现在就存在」路径。
	 * 走 worker 的 StartJob 在这里不适用：首帧时 Tick 还没开始，Pump 不会被调度，
	 * 只靠 worker 会把「有碰撞的 3×3」拖到几秒之后（自检因此在前置条件上卡满 60 s）。
	 */
	void BuildBlockImmediate(const World::WorldGen::TerrainGenerator& Terrain, int32 FlatIndex);
	int32 GetCacheHits() const { return CacheHits; }
	int32 GetCacheMisses() const { return CacheMisses; }
	/** 当前缓存目录用的种子（换新世界/新种子后变化，植被窗口靠它触发重算）。 */
	uint32 GetCacheSeed() const { return CachedSeed; }
	double GetLastBuildMs() const { return LastBuildMs; }
	double GetPeakBuildMs() const { return PeakBuildMs; }
	double GetLastPumpMs() const { return LastPumpMs; }
	int32 GetPendingCount() const { return Pending.Num(); }
	int32 GetInflightCount() const { return Jobs.Num(); }
	int32 GetAnchorBlockX() const { return AnchorBlockX; }
	int32 GetAnchorBlockY() const { return AnchorBlockY; }
	int32 GetBlocksPerSide() const { return BlocksPerSide; }
	int32 GetBlockTiles() const { return BlockTiles; }
	int32 GetLodStep(int32 Level) const;
	/** 已建好的块里落在某一级 LOD（0/1/2）的数量 —— 进度心跳 / stats 的 LOD 分布。 */
	int32 GetLodCount(int32 Level) const;
	double GetBudgetMs() const { return PumpBudgetMs; }
	bool IsPrimed() const { return bPrimed; }
	/** Initialize() 是否跑过 —— WorldView 用它给「运行时打开 fixedmap」补一次懒初始化。 */
	bool IsInitialized() const { return bInitialized; }

	void LogStats() const;

protected:
	/** 读 CVar → 缓存字段；返回布局（块数/块边长）是否变了（变了要重建状态表）。 */
	bool ReadSettings();
	void ResolveSettings();
	void EnsureInitialized();
	void RebuildStateTables();

	/** 地块坐标 → 块索引（带地图中心偏移，负数按 floor 取整）。 */
	int32 BlockIndexOfTile(int32 TileX) const;
	int32 ClampBlock(int32 Index) const;

	int32 WantedStepForBlock(int32 BlockX, int32 BlockY) const;
	bool WantedCollisionForBlock(int32 BlockX, int32 BlockY) const;

	void RecomputeWanted();
	void SortPending();

	void StartJob(const World::WorldGen::TerrainGenerator& Terrain, int32 FlatIndex);
	void UploadJob(const TSharedPtr<FFactoryFixedBlockJob>& Job);

	/** 单块可见性（带缓存）：只在结果变化时调 SetVisibility。 */
	void ApplyBlockVisibility(int32 FlatIndex);
	/** 外圈粗 LOD：清空 + 重置待铺游标（随布局一起重建）。 */
	void RebuildSkirtTables();
	/** 每帧最多铺 MaxBlocks 块外圈粗 LOD（BuildGrid 是纯 CPU，放 GT 但按块限流）。 */
	void PumpSkirt(const World::WorldGen::TerrainGenerator& Terrain, int32 MaxBlocks);
	UFactoryTerrainChunkMesh* EnsureSkirtMesh(int32 SkirtIndex);
	/** 线性索引 → 外圈粗格坐标（跳过中心 2×2：那里已经是 504 m 精块）。 */
	bool SkirtBlockCoord(int32 SkirtIndex, int32& OutX, int32& OutY) const;

	/** 懒创建：只有真的要 upload 这一块时才 NewObject + RegisterComponent。 */
	UFactoryTerrainChunkMesh* EnsureBlockMesh(int32 FlatIndex);

	FFactoryTerrainMeshBuilder::FBuildParams MakeParams(const FFactoryFixedBlockState& State, int32 Step,
	                                                    int32& OutStartTileX, int32& OutStartTileY) const;

	FString MakeCachePath(int32 BlockX, int32 BlockY, int32 Step, uint32 Seed) const;
	uint32 ComputeFingerprint(const FFactoryTerrainMeshBuilder::FBuildParams& Params) const;

private:
	/** 每块的网格组件（懒创建；索引 = BlockY * BlocksPerSide + BlockX）。 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UFactoryTerrainChunkMesh>> BlockMeshes;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> TerrainMaterial;

	TArray<FFactoryFixedBlockState> Blocks;
	/** 待生成的块（FlatIndex），按到锚点的 Chebyshev 距离排序 —— 先建玩家脚下。 */
	TArray<int32> Pending;
	TArray<TSharedPtr<FFactoryFixedBlockJob>> Jobs;

	/** 外圈粗 LOD（地平线裙边）的网格组件；不进 Blocks 状态表，永远可见、无碰撞、不写缓存。 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UFactoryTerrainChunkMesh>> SkirtMeshes;
	int32 SkirtRings = 3;
	int32 SkirtGrid = 8;
	int32 SkirtTiles = 4032;
	int32 SkirtOriginTile = -16128;
	int32 SkirtStepTiles = 56;
	int32 SkirtNextIndex = 0;
	bool bSkirtEnabled = true;
	double LastSkirtMs = 0.0;
	/** 中景覆盖层：裙边网格中心 2×2 粗块，铺在精块下方填掉剔除后的空环。 */
	bool bCoverEnabled = true;
	int32 CoverStepTiles = 56;
	/** 覆盖层 Z 偏移（cm，负数 = 精块下面）。 */
	int32 CoverOffsetCm = -300;

	/** 距离剔除：半径（cm，0 = 关）、上一帧相机位置。 */
	int32 ViewRadiusCm = 200000;
	FVector ViewCenterCm = FVector::ZeroVector;
	bool bHasViewCenter = false;

	TWeakObjectPtr<AActor> OwnerActor;

	/** 布局参数（CVar 快照，ResolveSettings 里更新）。 */
	int32 BlocksPerSide = 16;
	int32 BlockTiles = 504;
	int32 HalfTiles = 4032;
	int32 LodSteps[3] = {4, 8, 14};
	int32 Radius0 = 1;
	int32 Radius1 = 4;
	double PumpBudgetMs = 4.0;
	bool bCacheEnabled = true;

	/** 当前锚点（玩家所在块）。 */
	int32 AnchorBlockX = 0;
	int32 AnchorBlockY = 0;

	uint32 CachedSeed = 0;
	int32 LayoutGeneration = 0;
	bool bInitialized = false;
	bool bPrimed = false;
	bool bSettingsDirty = true;

	int32 CacheHits = 0;
	int32 CacheMisses = 0;
	/** 缓存文件在但读不出来（版本/指纹/截断/权限）→ 已降级重新生成的块数。 */
	int32 CacheFallbacks = 0;
	/** 重新生成后写盘失败的块数（不影响渲染，下次 rebuild 再试）。 */
	int32 CacheWriteFailures = 0;
	double LastBuildMs = 0.0;
	double PeakBuildMs = 0.0;
	double LastPumpMs = 0.0;
	int32 UploadCount = 0;
	int32 LastPumpUploads = 0;
};
