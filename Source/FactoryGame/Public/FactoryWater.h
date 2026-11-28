// world - E4: water in the world (ocean / river / lake) as streamed procedural meshes.
//
// Contract
// --------
//   * Geometry is a pure function of (seed, block coordinate): the same seed at the same place
//     always produces byte-identical water. Nothing here is saved into the level and nothing
//     randomises per frame - a re-entry rebuilds the same vertices.
//   * Nothing is spawned per frame. Blocks are built once when the viewer starts to want them,
//     then they live until the viewer leaves: create/destroy = streaming (same contract the
//     terrain and the E2b vegetation already follow).
//   * Ocean  = flat surface at TerrainSettings::SeaLevelCm over 512 m blocks around the viewer
//              (near ring, 64 m tessellation) plus a far ring of 4096 m blocks drawn as 512 m
//              sub-tiles so it can skip exactly the near ring and never overlap it.
//              A block is only built where the terrain actually reaches the sea, so an inland
//              player pays nothing.
//   * River  = 64 m chunks. The channel test is TerrainGenerator::GetFlowAccumulation on the
//              v8 4 m grid (>= 120 cells = tributary, >= 800 = trunk). Each channel cell emits
//              one trapezoid to its downstream neighbour, water Z = SampleHeightCm + 3 cm, so
//              the strip follows the carved valley. Width follows the accumulation.
//   * Lake   = 128 m blocks over the Biome::Lake depressions, one flat surface per lake basin
//              (basin bottom + LakeDepthCm, capped by the basin rim; W7 - see LakeLevelCmFor).
//
// Clearance: rivers sit exactly 3 cm above the sampled ground; the ocean/lake surfaces are flat
// and only cross the terrain at their shoreline, so no coplanar area is ever produced.
//
// Console surface (see FactoryWaterCommands.cpp):
//   world.water.enable 0|1            master switch (perf A/B)
//   world.water.ocean|river|lake 0|1  per-kind switch
//   world.water.stats                 component / triangle / build counters
//   world.water.rebuild               force the wanted set to rebuild now
//   world.e4.run <group> ...          acceptance screenshots (E4 report)
//   world.e4.scan / e4.hash / e4.warm tooling used by the report
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ProceduralMeshComponent.h"
#include "Subsystems/WorldSubsystem.h"
#include "Tickable.h"

#include "FactoryWater.generated.h"

class UMaterialInstanceDynamic;
class UMaterialInterface;

namespace World::WorldGen
{
class TerrainGenerator;
}

/** What a streamed water mesh is. */
enum class EFactoryWaterKind : uint8
{
	OceanNear = 0, // 512 m blocks around the viewer
	OceanFar = 1,  // 4096 m blocks, 512 m sub-tiles, skips the near ring
	River = 2,     // 64 m chunks, 4 m flow-accumulation cells
	Lake = 3,      // 128 m blocks over Biome::Lake depressions
	Count = 4,
};

/** Vertex buffers for one water mesh. UV = world position in METRES (so the material's tiling
 *  parameter is "metres per tile" and two blocks tile seamlessly across their shared edge). */
struct FACTORYGAME_API FFactoryWaterMeshData
{
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	TArray<FVector2D> UV0;
	/** River: R,G = unit downstream direction (0.5 + 0.5*dir) and B = 0; the river material
	 *  drives its ripple Panner from them. Lake / ocean stay white (B = 1, legacy constant flow). */
	TArray<FLinearColor> VertexColors;
	TArray<FProcMeshTangent> Tangents;

	void Reset();
	int32 TriangleCount() const { return Triangles.Num() / 3; }
	void AddTriangle(const FVector& A, const FVector& B, const FVector& C);
	/** A->B->C->D around the quad (either winding; the water materials are two-sided). */
	void AddQuad(const FVector& A, const FVector& B, const FVector& C, const FVector& D);
};

/** One flat surface held by the subsystem (root for every water mesh component). */
UCLASS()
class FACTORYGAME_API AFactoryWaterActor : public AActor
{
	GENERATED_BODY()

public:
	AFactoryWaterActor();
};

/**
 * E4 water streaming subsystem. One per game world; ticked only while enabled.
 */
UCLASS()
class FACTORYGAME_API UFactoryWaterSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual bool IsTickable() const override { return bEnabled; }
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	// ---- switches -------------------------------------------------------------
	void SetEnabled(bool bInEnabled);
	bool IsEnabled() const { return bEnabled; }
	void SetKindEnabled(EFactoryWaterKind Kind, bool bInEnabled);
	bool IsKindEnabled(EFactoryWaterKind Kind) const;

	// ---- tooling --------------------------------------------------------------
	/** Block until every wanted mesh for this viewer position is built (screenshots, tests). */
	int32 BuildAllNow(const FVector& ViewerLocation, float BudgetMs = 30000.0f);
	/** Prefetch the terrain macro tiles the water needs; bBlocking also builds them inline. */
	void WarmTerrain(const FVector& ViewerLocation, bool bBlocking);
	/** Force the wanted set to be recomputed (world.water.rebuild). */
	void RequestRebuild();
	void LogStats() const;
	/** Deterministic hash of one block's generated vertices (world.e4.hash). */
	uint64 HashBlock(EFactoryWaterKind Kind, const FIntPoint& Key);
	/** Human readable terrain/water diagnostic for one world position (world.e4.probe). */
	FString DiagnoseLocation(const FVector& Location) const;
	/** Build one block's mesh data without touching any component (hash/HashBlock helper). */
	bool BuildMeshData(EFactoryWaterKind Kind, const FIntPoint& Key, const FVector& ViewerLocation,
	                   FFactoryWaterMeshData& Out) const;

	int32 NumComponents(EFactoryWaterKind Kind) const;
	int32 NumTriangles(EFactoryWaterKind Kind) const;
	int32 NumWanted(EFactoryWaterKind Kind) const;
	int32 NumPending() const { return Queue.Num(); }

	static const TCHAR* KindName(EFactoryWaterKind Kind);

	// ---- tunables (console-facing, all deterministic) -------------------------
	bool bEnabled = true;
	// W7: 海面恢复出厂即有。turn 40 为了遮住「近处海面切进山体」把两种海块都关了，代价是整张
	// 世界没有海（z3 三机位日志恒为 oceanNear=0 oceanFar=0）；E8 的干 quad 剔除 + 海岸淹没
	// 已经解决了当时的穿模，所以这里不再默认关海。
	bool bKindEnabled[static_cast<int32>(EFactoryWaterKind::Count)] = {true, true, true, true};
	/** Ocean near ring radius in 512 m blocks (2 => 5x5 = 2.56 km; turn 39: 4 -> 2). */
	int32 OceanNearRadius = 2;
	/** Ocean far ring radius in 4096 m blocks (2 => 5x5 = 20.5 km; turn 39: 3 -> 2). */
	int32 OceanFarRadius = 2;
	/** River chunks radius in 64 m chunks (4 => 576 m; turn 39: 6 -> 4). */
	int32 RiverRadius = 3;   // turn 42: 4 -> 3, -28 drawcalls (567-573 at the ref shot)
	/** Lake blocks radius in 128 m blocks (4 => 1.15 km). */
	int32 LakeRadius = 5;
	/** Water surface above the sea level datum (cm); 0 = exactly SeaLevelCm. */
	float OceanLiftCm = 0.0f;
	/** River surface clearance above the sampled ground (cm) - the 3 cm z-fighting rule. */
	float RiverClearanceCm = 3.0f;
	/**
	 * Lake surface above the lowest cell of the depression (cm). 10 cm keeps the sheet inside
	 * the small bowls the sampled height field actually has; with 50 cm it spilled over flat
	 * ground and read as plates lying on the grass (see the E4 report).
	 */
	float LakeLiftCm = 8.0f;   // turn 46: sit a little higher on the shore
	/** Per-tick build budget (ms); blocks are built in this order. */
	float BuildBudgetMsPerTick = 6.0f;   // turn 37: drain the water queue faster
	/** Component / triangle counters for world.water.stats / the report. */
	double LastFrameBuildMs = 0.0;
	int32 Builds = 0;
	int32 Destroys = 0;
	int32 DeferredBlocks = 0;
	/** River chunks laid out from the official 4 m grid vs from the D8 fallback field. */
	mutable int32 OfficialFlowChunks = 0;
	mutable int32 FallbackFlowChunks = 0;

private:
	struct FWaterJob
	{
		EFactoryWaterKind Kind = EFactoryWaterKind::OceanNear;
		FIntPoint Key = FIntPoint::ZeroValue;
	};

	/**
	 * River flow field.
	 *
	 * The v8 contract wants TerrainGenerator::GetFlowAccumulation (4 m cells, 1 cell = 16 m2).
	 * That data lives in the erosion macro-tile cache, which in this build is (a) pinned to the
	 * first seed the prefetch worker ever saw and (b) far too small for the LOD ring, so the
	 * official query returns 0 for most of the world. The fallback keeps the rivers deterministic
	 * and independent of that cache: sample the height field on an 8 m grid over a 4 km window,
	 * run a D8 accumulation over it (64 m2 per cell), and express the result in the same 16 m2
	 * "cells" unit so the same 120 / 800 thresholds apply. Where the official grid *is* resident
	 * its value wins, so the strip sits on the carved channel whenever that data exists.
	 */
	struct FFlowGrid
	{
		bool bValid = false;
		bool bFilling = false;
		/** Grid centre in cm (the window follows the viewer). */
		FVector2D Center = FVector2D::ZeroVector;
		/** Origin (lower left) in cm. */
		double OriginXCm = 0.0;
		double OriginYCm = 0.0;
		/** Cells per side and cell size (cm). */
		int32 Cells = 0;
		double CellCm = 800.0;
		int32 FillRow = 0;
		TArray<std::int16_t> HeightsCm;
		TArray<float> AccumM2;

		void Reset();
	};

	/** Drop the river strips and re-queue them (flow field changed / official grid came online). */
	void RebuildRiverWindow();
	void TickFlowGrid(const FVector& ViewerLocation);
	void StartFlowGrid(const FVector& ViewerLocation);
	void FinishFlowGrid();
	/** Accumulation in 16 m2 cells at a world position; official grid first, D8 fallback second. */
	std::int32_t FlowCellsAt(const World::WorldGen::TerrainGenerator& Terrain, double XCm,
	                         double YCm) const;

	/** Create/apply one block. Returns false when the terrain is not resident yet (retry). */
	bool BuildBlock(EFactoryWaterKind Kind, const FIntPoint& Key);
	void RefreshWanted(const FVector& ViewerLocation);
	void Enqueue(EFactoryWaterKind Kind, const FIntPoint& Key);
	void DestroyStale(EFactoryWaterKind Kind, const TSet<FIntPoint>& Keep);
	void ClearAll();
	void ProcessQueue(float BudgetMs);
	UProceduralMeshComponent* CreateComponent(EFactoryWaterKind Kind, const FIntPoint& Key,
	                                          const FVector& Location);
	UMaterialInterface* GetMaterial(EFactoryWaterKind Kind);

	bool BuildOceanNear(const FIntPoint& Key, FFactoryWaterMeshData& Out) const;
	bool BuildOceanFar(const FIntPoint& Key, FFactoryWaterMeshData& Out) const;
	bool BuildRiver(const FIntPoint& Key, FFactoryWaterMeshData& Out) const;
	bool BuildLake(const FIntPoint& Key, FFactoryWaterMeshData& Out) const;

	/**
	 * W7 湖面高度：一条湖只用一个水位（按湖盆定，缓存到 1024 m 水位格）。
	 *
	 * 旧做法取「本 128 m 块里湖掩码格的最低点 + 18 cm」，于是一条跨块的湖每个块各算一个水位
	 * （在坡地上能差几米），而且只淹得到本块最低点上方 18 cm —— z3 实测 97 个湖块里 5 块有
	 * 几何、全场 89 个三角，水贴着等高线摊成 4 m 宽的细带。现在水位取「湖盆最低点 + 刻地深度，
	 * 再用湖盆外沿（溢流口）夹住」，同一湖盆的块共享同一条水线，水面填满盆底而不是骑着一条
	 * 等高线。
	 */
	float LakeLevelCmFor(const World::WorldGen::TerrainGenerator& Terrain, double XCm,
	                     double YCm) const;
	/** Lake level cache: one entry per 1024 m level cell (key = cell index). */
	mutable TMap<FIntPoint, float> LakeLevelCacheCm;

	/** True when every macro tile that covers [MinCm,MaxCm] is resident (else prefetch+defer). */
	bool EnsureMacroRange(double MinXCm, double MinYCm, double MaxXCm, double MaxYCm) const;
	bool IsMacroResident(double XCm, double YCm) const;

	TWeakObjectPtr<AFactoryWaterActor> Root;
	TWeakObjectPtr<UWorld> CachedWorld;
	UMaterialInterface* OceanMaterial = nullptr;
	UMaterialInterface* RiverMaterial = nullptr;
	UMaterialInstanceDynamic* LakeMaterial = nullptr;

	TMap<FIntPoint, TObjectPtr<UProceduralMeshComponent>> Components[static_cast<int32>(
	    EFactoryWaterKind::Count)];
	/** Blocks currently wanted by the streaming window. */
	TSet<FIntPoint> Wanted[static_cast<int32>(EFactoryWaterKind::Count)];
	/** Blocks already processed (with or without geometry) - keeps them out of the queue. */
	TSet<FIntPoint> Built[static_cast<int32>(EFactoryWaterKind::Count)];
	/** Blocks queued but not built yet. */
	TSet<FIntPoint> Pending[static_cast<int32>(EFactoryWaterKind::Count)];
	TArray<FWaterJob> Queue;
	FFlowGrid FlowGrid;
	/** S49e: GetFlowAccumulation is authoritative once the player's macro tile is resident. */
	bool bOfficialFlowReady = false;
	FIntPoint LastViewCell = FIntPoint(MAX_int32, MAX_int32);
	bool bPendingRebuild = false;
	bool bLoggedMaterialWarning = false;
};
