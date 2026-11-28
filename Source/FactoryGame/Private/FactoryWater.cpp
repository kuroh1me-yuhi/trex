// world - E4: water (ocean / river / lake) as streamed procedural meshes. See FactoryWater.h.
//
// Everything in this file is a pure function of (seed, block coordinate):
//   * terrain heights come from the same WorldGen::TerrainGenerator the terrain mesh renders;
//   * the river layout comes from the v8 4 m flow-accumulation grid;
//   * no per-frame randomisation, no state carried between builds.
// Blocks are built once and live until the viewer leaves (add/remove = streaming).
#include "FactoryWater.h"
#include "FactoryFixedTerrain.h"

#include <algorithm>
#include <cmath>

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

#include "SimRuntime.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogFactoryWater, Display, All);

namespace
{
using World::WorldGen::Biome;
using World::WorldGen::BiomeWeights;
using World::WorldGen::TerrainGenerator;
using World::WorldGen::TerrainSettings;

/** Erosion macro tile edge (cm). TerrainGenerator v6 builds these in the background. */
constexpr double MacroCellCm = 204800.0;

/** Block / chunk edges (cm). */
constexpr double OceanNearCellCm = 51200.0; // 512 m
constexpr double OceanFarCellCm = 409600.0; // 4096 m
constexpr double OceanFarTileCm = 51200.0;  // far blocks are drawn as 512 m sub-tiles
constexpr int32 OceanFarTiles = 8;          // 4096 / 512
constexpr double RiverChunkCm = 6400.0;     // 64 m
constexpr double LakeBlockCm = 12800.0;     // 128 m
constexpr double FlowCellCm = 400.0;        // v8 4 m flow grid

/** Near ocean tessellation (cm): 8x8 quads over a 512 m block. */
constexpr double OceanTessCm = 6400.0;

/**
 * E4 seam overlap (cm). Every block is generated from its own grid key, so two neighbours used
 * to share exactly one edge; the shoreline test behind that edge samples the 1 m terrain grid,
 * so the two sides can disagree by a hairline and read as a crack ("water 会出现缺失").
 * Every Build*() therefore draws its block WaterBlockOverlapCm larger on EVERY side: adjacent
 * blocks share a 1 m strip (50 cm each) instead of touching edge to edge.
 * Tunable: 0 = the old abutted blocks, 100 = a 2 m shared strip.
 */
constexpr double WaterBlockOverlapCm = 42.0;   // turn 46: overlap the shore so no seam shows

/**
 * E8：水面抬升，让水线**淹没岸线** 15 cm（任务：10-20 cm）。
 *
 * 水面原来正好压在海平面基准上，与地形交界是一条 0 厚度的硬切线（「水面贴在地上」的
 * 缝隙感）。抬 15 cm 后水线沿岸爬上滩面 15 cm，岸上的沙/草被水面切进去一点点，
 * 配合材质里的浅水渐变 + 岸边泡沫带，交界处才会读成「沙滩入水」而不是「玻璃片插在土里」。
 *
 * 只改这两个几何常量，SeaLevelCm 数据本身不动（其它系统读的还是同一个海平面基准）。
 */
constexpr double E8ShoreSubmergeCm = 15.0;
/** 湖泊抬升同理（湖本来就比基准高 LakeLiftCm，这里再多 10 cm 淹没湖岸）。 */
constexpr double E8LakeShoreSubmergeCm = 10.0;

/** A river cell needs this much upstream area to carry water: 120 cells = 1900 m^2. */
constexpr std::int32_t TrunkAccumCells = 800;
constexpr std::int32_t TributaryAccumCells = 120;
constexpr std::int32_t MaxAccumForWidth = 20000;

/** Ocean blocks count as "sea" when any probe reaches sea level + this (cm). */
constexpr std::int32_t SeaProbeSlackCm = 200;

double CellOf(EFactoryWaterKind Kind)
{
	switch (Kind)
	{
	case EFactoryWaterKind::OceanNear:
		return OceanNearCellCm;
	case EFactoryWaterKind::OceanFar:
		return OceanFarCellCm;
	case EFactoryWaterKind::River:
		return RiverChunkCm;
	default:
		return LakeBlockCm;
	}
}

const TerrainGenerator* TerrainFor(UWorld* World)
{
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return nullptr;
	}
	return &Sim->GetRuntime().GetTerrain();
}

/** World position (cm) -> 1 m tile index. */
int32 TileOf(double Cm)
{
	return static_cast<int32>(std::floor(Cm / 100.0));
}

// ---------------------------------------------------------------------------
// 方案 B：固定大地图（8.064 km × 8.064 km，以世界原点为中心）。
//
// 水体本来是「跟着相机流送」的：ViewCell 一变就 RefreshWanted，窗口外的块 DestroyStale。
// 固定地图的地面是 256 块恒定驻留的，水面再跟着相机跑就会出现「走两步水没了」——所以把
// 观察点钉死在地图中心 (0,0,0)，半径一次扩到覆盖整张地图；之后 ViewCell 恒定，队列只在
// 第一帧（LastViewCell = MAX_int32）建一次，不会重建也不会 churn。
// `world.water.fixedanchor 0` 回到旧的相机锚点行为（真要走远看水就切回去）。
// ---------------------------------------------------------------------------
static TAutoConsoleVariable<int32> CVarWaterFixedAnchor(
    TEXT("world.water.fixedanchor"), -1,
    TEXT("-1 = auto (follow world.terrain.fixedmap; default); 1 = always anchor at the map centre; "
         "0 = always follow the camera"),
    ECVF_Default);

/**
 * 固定锚点模式下每种水体块的驻留上限。0 = 不限（真的覆盖整张地图）。
 * 为什么要有上限：river 块只有 64 m，覆盖 ±4032 m 需要半径 63（实心圆 ≈ 12.7k 块），
 * 那是几十万三角面 + 几秒到十几秒的 GT 建造时间。4096 块折回去大约是半径 35（±2240 m），
 * 「地图中段有河」和「加载时间可控」之间比较平衡。想要整图河流就自己调到 0。
 */
static TAutoConsoleVariable<int32> CVarWaterFixedAnchorMaxBlocks(
    TEXT("world.water.fixedanchor.maxblocks"), 4096,
    TEXT("Cap on resident cells per water kind in fixed-anchor mode: 0 = unlimited (whole map)"),
    ECVF_Default);
/**
 * `world.water.fixedanchor` 的生效值：-1 = 跟随 `world.terrain.fixedmap`（默认；固定地图关闭时水体
 * 仍按相机流送，与引入这块逻辑之前一致），0 = 始终跟随相机，1 = 始终钉在地图中心。
 */
bool IsWaterFixedAnchorEnabled()
{
	const int32 Value = CVarWaterFixedAnchor.GetValueOnGameThread();
	// turn 67：auto 不再跟着 fixedmap 走。整图驻留的水体（166 块 ≈ 1.2k drawcalls）是固定地图默认
	// 开启后最大的性能开销；固定地形本身不流送，水体按相机流送不会造成任何「地形重算」副作用，
	// 所以 auto = camera，整图水用 `world.water.fixedanchor 1` 显式打开。
	const bool bFixed = Value >= 0 ? Value != 0 : 0;
	// 只打一次：锚点模式决定水体是否跟随镜头，留一条可 grep 的证据即可。
	static bool bLoggedAnchorMode = false;
	if (!bLoggedAnchorMode)
	{
		bLoggedAnchorMode = true;
		UE_LOG(LogFactoryWater, Display,
		       TEXT("[S45][FIXEDMAP] water anchor=%s fixedmap=%d world.water.fixedanchor=%d maxblocks=%d"),
		       bFixed ? TEXT("map-centre") : TEXT("camera"), GetTerrainFixedMapEnabled(),
		       CVarWaterFixedAnchor.GetValueOnGameThread(),
		       CVarWaterFixedAnchorMaxBlocks.GetValueOnGameThread());
	}
	return bFixed;
}

/** 固定地图半边长（cm）：16 块 × 50400 cm / 2 = 403200（±4.032 km）。 */
constexpr double FixedMapHalfExtentCm = 403200.0;

/** 固定锚点模式下，水体观察点 = 世界原点（地图中心）。 */
const FVector& FixedWaterAnchorLocation()
{
	static const FVector Anchor(0.0, 0.0, 0.0);
	return Anchor;
}

/**
 * 覆盖整张固定地图所需的半径 = ceil(HalfExtent / Cell) + 1（+1 兜住边界那一格），
 * 再按 `world.water.fixedanchor.maxblocks` 折回。用闭式近似而不是真去数格：
 * 圆形窗口块数 ≈ π(r+0.5)²，方形窗口 = (2r+1)²；这里只是保护上限，差一两块无所谓。
 */
int32 FixedAnchorRadiusForCell(double CellCm, bool bCircular)
{
	const int32 Wanted = static_cast<int32>(std::ceil(FixedMapHalfExtentCm / CellCm)) + 1;
	const int32 Cap = CVarWaterFixedAnchorMaxBlocks.GetValueOnGameThread();
	if (Cap <= 0)
	{
		return Wanted;
	}
	if (bCircular)
	{
		constexpr double Pi = 3.14159265358979323846;
		const int32 MaxRadius = static_cast<int32>(std::floor(std::sqrt(Cap / Pi) - 0.5));
		return FMath::Clamp(MaxRadius, 1, Wanted);
	}
	const int32 MaxRadius = static_cast<int32>((std::sqrt(static_cast<double>(Cap)) - 1.0) / 2.0);
	return FMath::Clamp(MaxRadius, 1, Wanted);
}

/**
 * E4 river flow direction A/B (world.water.flowdir). 1 = river vertex colours carry the local
 * downstream direction (R,G, B = 0) for the river material; 0 = legacy white vertices.
 * Read when a river block is built: change it, then run world.water.rebuild.
 */
static TAutoConsoleVariable<int32> CVarWaterRiverFlowDir(
    TEXT("world.water.flowdir"), 1,
    TEXT("E4 river flow: 1 = vertex colours carry the downstream direction (R,G) with B=0; 0 = legacy constant flow"),
    ECVF_Default);

/** Width (cm) of the river water strip for one cell, from the v8 accumulation (cells of 16 m^2). */
double RiverWidthCm(std::int32_t Accum)
{
	if (Accum >= TrunkAccumCells)
	{
		const double T = std::clamp(
		    std::log(static_cast<double>(Accum) / TrunkAccumCells) /
		        std::log(static_cast<double>(MaxAccumForWidth) / TrunkAccumCells),
		    0.0, 1.0);
		return 100.0 * (8.0 + 6.0 * T); // trunk 8..14 m
	}
	if (Accum <= 0)
	{
		return 0.0;
	}
	const double T = std::clamp(
	    std::log(static_cast<double>(Accum) / TributaryAccumCells) /
	        std::log(static_cast<double>(TrunkAccumCells) / TributaryAccumCells),
	    0.0, 1.0);
	return 100.0 * (3.0 + 3.0 * T); // tributary 3..6 m
}

/** Sutherland-Hodgman: clip one cell quad (per-corner heights) against h <= Level, at Z=Level. */
void AddLakeCell(FFactoryWaterMeshData& Out, double X0, double Y0, double X1, double Y1,
                 double Level, const double CornerH[4])
{
	const double CX[4] = {X0, X1, X1, X0};
	const double CY[4] = {Y0, Y0, Y1, Y1};
	double PX[8];
	double PY[8];
	int32 Count = 0;
	for (int32 I = 0; I < 4; ++I)
	{
		const int32 J = (I + 1) % 4;
		const bool bInA = CornerH[I] <= Level;
		const bool bInB = CornerH[J] <= Level;
		if (bInA)
		{
			PX[Count] = CX[I];
			PY[Count] = CY[I];
			++Count;
		}
		if (bInA != bInB)
		{
			const double Denom = CornerH[J] - CornerH[I];
			if (std::abs(Denom) > 1.0e-6)
			{
				const double T = (Level - CornerH[I]) / Denom;
				PX[Count] = CX[I] + (CX[J] - CX[I]) * T;
				PY[Count] = CY[I] + (CY[J] - CY[I]) * T;
				++Count;
			}
		}
	}
	if (Count < 3)
	{
		return;
	}
	// fan triangulation around vertex 0: the clipped polygon is convex
	for (int32 I = 1; I + 1 < Count; ++I)
	{
		Out.AddTriangle(FVector(PX[0], PY[0], Level), FVector(PX[I], PY[I], Level),
		                FVector(PX[I + 1], PY[I + 1], Level));
	}
}
} // namespace

// ===========================================================================
// FFactoryWaterMeshData
// ===========================================================================
void FFactoryWaterMeshData::Reset()
{
	Vertices.Reset();
	Triangles.Reset();
	Normals.Reset();
	UV0.Reset();
	VertexColors.Reset();
	Tangents.Reset();
}

void FFactoryWaterMeshData::AddTriangle(const FVector& A, const FVector& B, const FVector& C)
{
	const int32 Base = Vertices.Num();
	FVector Normal = FVector::CrossProduct(B - A, C - A).GetSafeNormal();
	if (Normal.IsNearlyZero() || Normal.Z < 0.0f)
	{
		Normal = FVector(0.0f, 0.0f, 1.0f);
	}
	const FVector Corners[3] = {A, B, C};
	for (const FVector& P : Corners)
	{
		Vertices.Add(P);
		Normals.Add(Normal);
		UV0.Add(FVector2D(P.X / 100.0, P.Y / 100.0)); // 1 UV unit = 1 m
		VertexColors.Add(FLinearColor(1.0f, 1.0f, 1.0f, 1.0f));
		Tangents.Add(FProcMeshTangent(1.0f, 0.0f, 0.0f));
	}
	Triangles.Add(Base);
	Triangles.Add(Base + 1);
	Triangles.Add(Base + 2);
}

void FFactoryWaterMeshData::AddQuad(const FVector& A, const FVector& B, const FVector& C,
                                    const FVector& D)
{
	AddTriangle(A, B, C);
	AddTriangle(A, C, D);
}

// ===========================================================================
// AFactoryWaterActor
// ===========================================================================
AFactoryWaterActor::AFactoryWaterActor()
{
	PrimaryActorTick.bCanEverTick = false;
	USceneComponent* RootComponentPtr = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponentPtr->SetMobility(EComponentMobility::Movable);
	SetRootComponent(RootComponentPtr);
}

// ===========================================================================
// UFactoryWaterSubsystem - lifecycle
// ===========================================================================
void UFactoryWaterSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	UE_LOG(LogFactoryWater, Display,
	       TEXT("[E4WATER] subsystem ready: oceanNearR=%d oceanFarR=%d riverR=%d lakeR=%d "
	            "budget=%.1fms"),
	       OceanNearRadius, OceanFarRadius, RiverRadius, LakeRadius, BuildBudgetMsPerTick);
}

void UFactoryWaterSubsystem::Deinitialize()
{
	ClearAll();
	OceanMaterial = nullptr;
	RiverMaterial = nullptr;
	LakeMaterial = nullptr;
	Super::Deinitialize();
}

bool UFactoryWaterSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UFactoryWaterSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UFactoryWaterSubsystem, STATGROUP_Tickables);
}

const TCHAR* UFactoryWaterSubsystem::KindName(EFactoryWaterKind Kind)
{
	switch (Kind)
	{
	case EFactoryWaterKind::OceanNear:
		return TEXT("ocean-near");
	case EFactoryWaterKind::OceanFar:
		return TEXT("ocean-far");
	case EFactoryWaterKind::River:
		return TEXT("river");
	case EFactoryWaterKind::Lake:
		return TEXT("lake");
	default:
		return TEXT("?");
	}
}

// ===========================================================================
// UFactoryWaterSubsystem - switches
// ===========================================================================
void UFactoryWaterSubsystem::SetEnabled(bool bInEnabled)
{
	if (bEnabled == bInEnabled)
	{
		return;
	}
	bEnabled = bInEnabled;
	if (!bEnabled)
	{
		ClearAll();
	}
	else
	{
		bPendingRebuild = true;
	}
	UE_LOG(LogFactoryWater, Display, TEXT("[E4WATER] enabled=%d"), bEnabled ? 1 : 0);
}

void UFactoryWaterSubsystem::SetKindEnabled(EFactoryWaterKind Kind, bool bInEnabled)
{
	const int32 Index = static_cast<int32>(Kind);
	if (Index < 0 || Index >= static_cast<int32>(EFactoryWaterKind::Count))
	{
		return;
	}
	if (bKindEnabled[Index] == bInEnabled)
	{
		return;
	}
	bKindEnabled[Index] = bInEnabled;
	if (!bInEnabled)
	{
		DestroyStale(Kind, TSet<FIntPoint>());
		Wanted[Index].Reset();
		Built[Index].Reset();
	}
	LakeLevelCacheCm.Reset();  // 开关/地形动过，下次重建重新定水位
	bPendingRebuild = true;
	UE_LOG(LogFactoryWater, Display, TEXT("[E4WATER] %s enabled=%d"), KindName(Kind),
	       bInEnabled ? 1 : 0);
}

bool UFactoryWaterSubsystem::IsKindEnabled(EFactoryWaterKind Kind) const
{
	const int32 Index = static_cast<int32>(Kind);
	return Index >= 0 && Index < static_cast<int32>(EFactoryWaterKind::Count) &&
	       bKindEnabled[Index];
}

void UFactoryWaterSubsystem::RequestRebuild()
{
	LakeLevelCacheCm.Reset();  // 地形改过（挖/填）或世界重置后水位要重算
	bPendingRebuild = true;
}

// ===========================================================================
// UFactoryWaterSubsystem - terrain residency
// ===========================================================================
bool UFactoryWaterSubsystem::IsMacroResident(double XCm, double YCm) const
{
	const TerrainGenerator* Terrain = TerrainFor(GetWorld());
	if (Terrain == nullptr)
	{
		return false;
	}
	return Terrain->IsErosionTileResident(static_cast<int32>(std::floor(XCm / MacroCellCm)),
	                                      static_cast<int32>(std::floor(YCm / MacroCellCm)));
}

bool UFactoryWaterSubsystem::EnsureMacroRange(double MinXCm, double MinYCm, double MaxXCm,
                                              double MaxYCm) const
{
	const TerrainGenerator* Terrain = TerrainFor(GetWorld());
	if (Terrain == nullptr)
	{
		return false;
	}
	const int32 X0 = static_cast<int32>(std::floor(MinXCm / MacroCellCm));
	const int32 Y0 = static_cast<int32>(std::floor(MinYCm / MacroCellCm));
	const int32 X1 = static_cast<int32>(std::floor(MaxXCm / MacroCellCm));
	const int32 Y1 = static_cast<int32>(std::floor(MaxYCm / MacroCellCm));
	bool bAll = true;
	for (int32 Y = Y0; Y <= Y1 && bAll; ++Y)
	{
		for (int32 X = X0; X <= X1; ++X)
		{
			if (!Terrain->IsErosionTileResident(X, Y))
			{
				bAll = false;
				break;
			}
		}
	}
	if (!bAll)
	{
		// queue the missing macro tiles; the caller defers the block until they are resident
		Terrain->PrefetchAround((X0 + X1) / 2, (Y0 + Y1) / 2,
		                        std::max(X1 - X0, Y1 - Y0) / 2 + 1);
	}
	return bAll;
}

// ===========================================================================
// UFactoryWaterSubsystem - tick / streaming
// ===========================================================================
void UFactoryWaterSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	UWorld* World = GetWorld();
	if (World == nullptr || !bEnabled)
	{
		return;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	if (PC == nullptr || PC->GetPawn() == nullptr)
	{
		return;
	}
	FVector CameraLocation(0.0f);
	FRotator CameraRotation(0.0f);
	PC->GetPlayerViewPoint(CameraLocation, CameraRotation);

	// 方案 B：固定地图下水体锚定地图中心（见本文件里 CVar 那段注释）。
	// ViewCell 因此恒定 → 只在第一帧重建一次（LastViewCell 初值是 MAX_int32，所以第一帧一定
	// 会进 RefreshWanted，不会出现「水面永远不建」）。玩家移动不再触发 DestroyStale/Enqueue。
	const bool bFixedAnchor = IsWaterFixedAnchorEnabled();
	const FVector ViewerLocation = bFixedAnchor ? FixedWaterAnchorLocation() : CameraLocation;

	const FIntPoint ViewCell(FMath::FloorToInt(ViewerLocation.X / OceanNearCellCm),
	                         FMath::FloorToInt(ViewerLocation.Y / OceanNearCellCm));
	const bool bRebuildNow = bPendingRebuild || ViewCell != LastViewCell;
	if (bRebuildNow)
	{
		LastViewCell = ViewCell;
		bPendingRebuild = false;
		RefreshWanted(ViewerLocation);
	}
	TickFlowGrid(ViewerLocation);
	// S49e: the official 4 m grid is the real channel network. As soon as its macro tile is
	// resident, drop the fallback strips once and rebuild them from the official data. This is
	// the only fallback->official transition; afterwards BuildRiver uses GetFlowAccumulation.
	{
		const bool bOfficialNow = IsMacroResident(ViewerLocation.X, ViewerLocation.Y);
		if (bOfficialNow != bOfficialFlowReady)
		{
			bOfficialFlowReady = bOfficialNow;
			UE_LOG(LogFactoryWater, Display,
			       TEXT("[E4WATER] official flow grid %s at (%.0f,%.0f)"),
			       bOfficialNow ? TEXT("online") : TEXT("lost"), ViewerLocation.X,
			       ViewerLocation.Y);
			if (bOfficialNow)
			{
				RebuildRiverWindow();
			}
		}
	}
	const double Start = FPlatformTime::Seconds();
	ProcessQueue(BuildBudgetMsPerTick);
	LastFrameBuildMs = (FPlatformTime::Seconds() - Start) * 1000.0;
	if (bRebuildNow)
	{
		// one Display line per rebuild: a hole on screen can be matched against a missing block
		UE_LOG(LogFactoryWater, Display,
			TEXT("[E4WATER] blocks oceanNear=%d oceanFar=%d lake=%d river=%d pending=%d"),
			Components[static_cast<int32>(EFactoryWaterKind::OceanNear)].Num(),
			Components[static_cast<int32>(EFactoryWaterKind::OceanFar)].Num(),
			Components[static_cast<int32>(EFactoryWaterKind::Lake)].Num(),
			Components[static_cast<int32>(EFactoryWaterKind::River)].Num(), Queue.Num());
	}
}

void UFactoryWaterSubsystem::Enqueue(EFactoryWaterKind Kind, const FIntPoint& Key)
{
	const int32 Index = static_cast<int32>(Kind);
	if (Built[Index].Contains(Key) || Components[Index].Contains(Key) || Pending[Index].Contains(Key))
	{
		return;
	}
	FWaterJob Job;
	Job.Kind = Kind;
	Job.Key = Key;
	Queue.Add(Job);
	Pending[Index].Add(Key);
}

void UFactoryWaterSubsystem::RefreshWanted(const FVector& ViewerLocation)
{
	if (GetWorld() == nullptr)
	{
		return;
	}

	// 方案 B：固定地图把观察点换成地图中心，半径一次覆盖整图（受 maxblocks 上限约束）。
	// 其余逻辑（Keep / DestroyStale / Enqueue）一个字不改，所以两种锚点走的是同一套流送。
	const bool bFixedAnchor = IsWaterFixedAnchorEnabled();
	const FVector AnchorLocation = bFixedAnchor ? FixedWaterAnchorLocation() : ViewerLocation;
	const int32 NearRadius =
	    bFixedAnchor ? FixedAnchorRadiusForCell(OceanNearCellCm, /*bCircular=*/true) : OceanNearRadius;
	const int32 FarRadius =
	    bFixedAnchor ? FixedAnchorRadiusForCell(OceanFarCellCm, /*bCircular=*/false) : OceanFarRadius;
	const int32 RiverRadiusUse =
	    bFixedAnchor ? FixedAnchorRadiusForCell(RiverChunkCm, /*bCircular=*/true) : RiverRadius;
	const int32 LakeRadiusUse =
	    bFixedAnchor ? FixedAnchorRadiusForCell(LakeBlockCm, /*bCircular=*/true) : LakeRadius;

	// ---- ocean near: 512 m blocks around the viewer ----
	if (IsKindEnabled(EFactoryWaterKind::OceanNear))
	{
		const int32 CellX = FMath::FloorToInt(AnchorLocation.X / OceanNearCellCm);
		const int32 CellY = FMath::FloorToInt(AnchorLocation.Y / OceanNearCellCm);
		TSet<FIntPoint> Keep;
		const float RadiusSq = (NearRadius + 0.5f) * (NearRadius + 0.5f);
		for (int32 DY = -NearRadius; DY <= NearRadius; ++DY)
		{
			for (int32 DX = -NearRadius; DX <= NearRadius; ++DX)
			{
				if (DX * DX + DY * DY > RadiusSq)
				{
					continue;
				}
				Keep.Add(FIntPoint(CellX + DX, CellY + DY));
			}
		}
		const EFactoryWaterKind Kind = EFactoryWaterKind::OceanNear;
		const int32 Index = static_cast<int32>(Kind);
		Wanted[Index] = Keep;
		DestroyStale(Kind, Keep);
		for (const FIntPoint& Key : Keep)
		{
			Enqueue(Kind, Key);
		}
	}

	// ---- ocean far: 4096 m blocks; sub-tiles that sit in the near ring are skipped ----
	if (IsKindEnabled(EFactoryWaterKind::OceanFar))
	{
		const int32 CellX = FMath::FloorToInt(AnchorLocation.X / OceanFarCellCm);
		const int32 CellY = FMath::FloorToInt(AnchorLocation.Y / OceanFarCellCm);
		TSet<FIntPoint> Keep;
		for (int32 DY = -FarRadius; DY <= FarRadius; ++DY)
		{
			for (int32 DX = -FarRadius; DX <= FarRadius; ++DX)
			{
				Keep.Add(FIntPoint(CellX + DX, CellY + DY));
			}
		}
		const EFactoryWaterKind Kind = EFactoryWaterKind::OceanFar;
		const int32 Index = static_cast<int32>(Kind);
		Wanted[Index] = Keep;
		DestroyStale(Kind, Keep);
		for (const FIntPoint& Key : Keep)
		{
			Enqueue(Kind, Key);
		}
	}

	// ---- river: 64 m chunks ----
	if (IsKindEnabled(EFactoryWaterKind::River))
	{
		const int32 CellX = FMath::FloorToInt(AnchorLocation.X / RiverChunkCm);
		const int32 CellY = FMath::FloorToInt(AnchorLocation.Y / RiverChunkCm);
		TSet<FIntPoint> Keep;
		const float RadiusSq = (RiverRadiusUse + 0.5f) * (RiverRadiusUse + 0.5f);
		for (int32 DY = -RiverRadiusUse; DY <= RiverRadiusUse; ++DY)
		{
			for (int32 DX = -RiverRadiusUse; DX <= RiverRadiusUse; ++DX)
			{
				if (DX * DX + DY * DY > RadiusSq)
				{
					continue;
				}
				Keep.Add(FIntPoint(CellX + DX, CellY + DY));
			}
		}
		const EFactoryWaterKind Kind = EFactoryWaterKind::River;
		const int32 Index = static_cast<int32>(Kind);
		Wanted[Index] = Keep;
		DestroyStale(Kind, Keep);
		if (FlowGrid.bValid || bOfficialFlowReady)
		{
			for (const FIntPoint& Key : Keep)
			{
				Enqueue(Kind, Key);
			}
		}
	}

	// ---- lake: 128 m blocks ----
	if (IsKindEnabled(EFactoryWaterKind::Lake))
	{
		const int32 CellX = FMath::FloorToInt(AnchorLocation.X / LakeBlockCm);
		const int32 CellY = FMath::FloorToInt(AnchorLocation.Y / LakeBlockCm);
		TSet<FIntPoint> Keep;
		const float RadiusSq = (LakeRadiusUse + 0.5f) * (LakeRadiusUse + 0.5f);
		for (int32 DY = -LakeRadiusUse; DY <= LakeRadiusUse; ++DY)
		{
			for (int32 DX = -LakeRadiusUse; DX <= LakeRadiusUse; ++DX)
			{
				if (DX * DX + DY * DY > RadiusSq)
				{
					continue;
				}
				Keep.Add(FIntPoint(CellX + DX, CellY + DY));
			}
		}
		const EFactoryWaterKind Kind = EFactoryWaterKind::Lake;
		const int32 Index = static_cast<int32>(Kind);
		Wanted[Index] = Keep;
		DestroyStale(Kind, Keep);
		for (const FIntPoint& Key : Keep)
		{
			Enqueue(Kind, Key);
		}
	}
}

void UFactoryWaterSubsystem::DestroyStale(EFactoryWaterKind Kind, const TSet<FIntPoint>& Keep)
{
	const int32 Index = static_cast<int32>(Kind);
	// geometry that left the window
	TArray<FIntPoint> Stale;
	for (const TPair<FIntPoint, TObjectPtr<UProceduralMeshComponent>>& Pair : Components[Index])
	{
		if (!Keep.Contains(Pair.Key))
		{
			Stale.Add(Pair.Key);
		}
	}
	for (const FIntPoint& Key : Stale)
	{
		// W7: drop the map entry *before* destroying the component, so the registry never holds a
		// pointer to an object that is being torn down while a later CreateComponent re-adds the
		// same key in this tick (E4WATER crash: TMap::Add read through a stale TObjectPtr).
		UProceduralMeshComponent* Doomed = nullptr;
		if (const TObjectPtr<UProceduralMeshComponent>* Found = Components[Index].Find(Key))
		{
			Doomed = Found->Get();
		}
		Components[Index].Remove(Key);
		Built[Index].Remove(Key);
		Pending[Index].Remove(Key);
		if (Doomed != nullptr)
		{
			Doomed->DestroyComponent();
			++Destroys;
		}
	}
	// "already processed" bookkeeping that left the window (so it rebuilds on re-entry)
	TArray<FIntPoint> Forget;
	for (const FIntPoint& Key : Built[Index])
	{
		if (!Keep.Contains(Key))
		{
			Forget.Add(Key);
		}
	}
	for (const FIntPoint& Key : Forget)
	{
		Built[Index].Remove(Key);
	}
	for (const FIntPoint& Key : Forget)
	{
		Pending[Index].Remove(Key);
	}
}

void UFactoryWaterSubsystem::ClearAll()
{
	for (int32 Kind = 0; Kind < static_cast<int32>(EFactoryWaterKind::Count); ++Kind)
	{
		// W7: take the pointers out of the registry first, then destroy them - never leave the
		// maps holding objects we are tearing down (same stale-pointer crash as DestroyStale).
		TArray<UProceduralMeshComponent*> DoomedComps;
		DoomedComps.Reserve(Components[Kind].Num());
		for (const TPair<FIntPoint, TObjectPtr<UProceduralMeshComponent>>& Pair : Components[Kind])
		{
			if (UProceduralMeshComponent* Comp = Pair.Value.Get())
			{
				DoomedComps.Add(Comp);
			}
		}
		Components[Kind].Reset();
		Wanted[Kind].Reset();
		Built[Kind].Reset();
		Pending[Kind].Reset();
		for (UProceduralMeshComponent* Comp : DoomedComps)
		{
			if (IsValid(Comp))
			{
				Comp->DestroyComponent();
			}
		}
	}
	Queue.Reset();
	LakeLevelCacheCm.Reset();
	if (Root.IsValid())
	{
		Root->Destroy();
		Root.Reset();
	}
	LastViewCell = FIntPoint(MAX_int32, MAX_int32);
}

void UFactoryWaterSubsystem::ProcessQueue(float BudgetMs)
{
	if (Queue.Num() == 0)
	{
		return;
	}
	const double Deadline =
	    FPlatformTime::Seconds() + std::max(0.25, static_cast<double>(BudgetMs)) / 1000.0;
	TArray<FWaterJob> Retry;
	int32 BuiltThisTick = 0;
	while (Queue.Num() > 0 && BuiltThisTick < 8)
	{
		// turn 39: 预算判在「开工前」而不是「建完之后」。旧写法最坏一帧 = 预算 + 一整个块
		// （CreateMeshSection 含同步碰撞 cook），那正是流送期可见的 +10~20 ms 尖峰。
		if (BuiltThisTick > 0 && FPlatformTime::Seconds() >= Deadline)
		{
			break;
		}
		const FWaterJob Job = Queue[0];
		Queue.RemoveAt(0, 1, EAllowShrinking::No);
		if (!IsKindEnabled(Job.Kind))
		{
			Pending[static_cast<int32>(Job.Kind)].Remove(Job.Key);
			continue;
		}
		if (!BuildBlock(Job.Kind, Job.Key))
		{
			++DeferredBlocks;
			Retry.Add(Job);
			if (Retry.Num() >= 6)
			{
				break; // do not let unbuildable blocks starve the queue
			}
			continue;
		}
		++BuiltThisTick;
		if (FPlatformTime::Seconds() >= Deadline)
		{
			break;
		}
	}
	for (const FWaterJob& Job : Retry)
	{
		Queue.Add(Job); // still pending; the block retries once its terrain is resident
	}
}

bool UFactoryWaterSubsystem::BuildBlock(EFactoryWaterKind Kind, const FIntPoint& Key)
{
	const int32 Index = static_cast<int32>(Kind);
	if (Index < 0 || Index >= static_cast<int32>(EFactoryWaterKind::Count))
	{
		UE_LOG(LogFactoryWater, Error, TEXT("[E4WATER] dropped build job with bad kind %d"), Index);
		return true; // swallow it: a bogus job must never churn the queue or touch a registry
	}
	// turn 46: a block baked while its erosion macro tiles are still queued samples the raw
	// (un-eroded) height field - lakes lose their basin AND the lake mask itself, and the dry
	// result is then remembered as built, so the puddle never comes back. Defer instead;
	// EnsureMacroRange also queues the missing tiles.
	if (Kind == EFactoryWaterKind::Lake || Kind == EFactoryWaterKind::River)
	{
		const double CellCm = CellOf(Kind);
		const double BX0 = Key.X * CellCm;
		const double BY0 = Key.Y * CellCm;
		if (!EnsureMacroRange(BX0, BY0, BX0 + CellCm, BY0 + CellCm))
		{
			return false;
		}
	}
	FFactoryWaterMeshData Data;
	if (!BuildMeshData(Kind, Key, FVector::ZeroVector, Data))
	{
		return false; // terrain not resident yet - keep it pending
	}
	Built[Index].Add(Key);
	Pending[Index].Remove(Key);

	if (Data.Triangles.Num() == 0)
	{
		// build-then-swap: a rebuild may find this block dry now (the river moved off this
		// chunk). Drop the section the previous bake left behind, otherwise the stale sheet
		// keeps drawing here. The (now empty) component itself is kept, never recreated.
		if (UProceduralMeshComponent* DryComp = Components[Index].FindRef(Key))
		{
			DryComp->ClearAllMeshSections();
		}
		return true; // pure land block / dry chunk: remembered as built, no component
	}

	const double Cell = CellOf(Kind);
	const double X0 = Key.X * Cell;
	const double Y0 = Key.Y * Cell;
	// local coordinates around the block centre keep float precision high far from the origin
	const FVector Origin(X0 + Cell * 0.5, Y0 + Cell * 0.5, 0.0);
	for (FVector& V : Data.Vertices)
	{
		V -= Origin;
	}

	UProceduralMeshComponent* Comp = Components[Index].FindRef(Key);
	if (Comp == nullptr)
	{
		Comp = CreateComponent(Kind, Key, Origin);
	}
	if (Comp == nullptr)
	{
		return true;
	}
	Comp->ClearAllMeshSections();
	Comp->CreateMeshSection_LinearColor(0, Data.Vertices, Data.Triangles, Data.Normals, Data.UV0,
	                                    Data.VertexColors, Data.Tangents,
	                                    /*bCreateCollision=*/true);   // turn 28: water surface collision
	++Builds;
	return true;
}

UProceduralMeshComponent* UFactoryWaterSubsystem::CreateComponent(EFactoryWaterKind Kind,
                                                                 const FIntPoint& Key,
                                                                 const FVector& Location)
{
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return nullptr;
	}

	if (!Root.IsValid())
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Root = World->SpawnActor<AFactoryWaterActor>(AFactoryWaterActor::StaticClass(),
		                                             FVector::ZeroVector, FRotator::ZeroRotator,
		                                             Params);
		if (!Root.IsValid())
		{
			UE_LOG(LogFactoryWater, Error, TEXT("[E4WATER] could not spawn the water root actor"));
			return nullptr;
		}
	}
	UProceduralMeshComponent* Comp = NewObject<UProceduralMeshComponent>(Root.Get());
	if (Comp == nullptr)
	{
		return nullptr;
	}
	Comp->SetMobility(EComponentMobility::Movable);
	Comp->bUseAsyncCooking = false;
	Comp->SetGenerateOverlapEvents(false);
	Comp->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);   // turn 28: water surface collision
	Comp->SetCastShadow(false);
	Comp->bCastDynamicShadow = false;
	Comp->bAffectDistanceFieldLighting = false;
	Comp->bAffectDynamicIndirectLighting = false;
	Comp->SetReceivesDecals(false);
	Comp->SetCanEverAffectNavigation(false);
	Comp->TranslucencySortPriority = 0;
	Comp->RegisterComponent();
	Comp->AttachToComponent(Root->GetRootComponent(),
	                        FAttachmentTransformRules::KeepWorldTransform);
	Comp->SetWorldLocation(Location);
	Comp->SetMaterial(0, GetMaterial(Kind));
	const int32 KindIndex = static_cast<int32>(Kind);
	if (KindIndex < 0 || KindIndex >= static_cast<int32>(EFactoryWaterKind::Count))
	{
		// W7 guard: an out-of-range kind used to index past the per-kind registries (the E4WATER
		// access-violation crash read 0xffffffffffffffff through one). Log and skip instead.
		UE_LOG(LogFactoryWater, Error,
		       TEXT("[E4WATER] bad water kind %d for block (%d,%d) - component not registered"),
		       KindIndex, Key.X, Key.Y);
		return Comp;
	}
	Components[KindIndex].Add(Key, Comp);
	return Comp;
}

UMaterialInterface* UFactoryWaterSubsystem::GetMaterial(EFactoryWaterKind Kind)
{
	if (OceanMaterial == nullptr || RiverMaterial == nullptr)
	{
		// turn 35: a bright stylised water material (the old one rendered almost black)
		const TCHAR* const StylizedWaterPath =
				TEXT("/Game/Environment/Water/M_Water_Stylized.M_Water_Stylized");
		OceanMaterial = LoadObject<UMaterialInterface>(nullptr, StylizedWaterPath);
		if (OceanMaterial == nullptr)
		{
			OceanMaterial = LoadObject<UMaterialInterface>(
			    nullptr, TEXT("/Game/Environment/Water/M_Water_Ocean.M_Water_Ocean"));
		}
		RiverMaterial = LoadObject<UMaterialInterface>(nullptr, StylizedWaterPath);
		if (RiverMaterial == nullptr)
		{
			RiverMaterial = LoadObject<UMaterialInterface>(
			    nullptr, TEXT("/Game/Environment/Water/M_Water_River.M_Water_River"));
		}
		if ((OceanMaterial == nullptr || RiverMaterial == nullptr) && !bLoggedMaterialWarning)
		{
			bLoggedMaterialWarning = true;
			UE_LOG(LogFactoryWater, Error,
			       TEXT("[E4WATER] water material missing (ocean=%s river=%s) - check "
			            "/Game/Environment/Water"),
			       OceanMaterial != nullptr ? TEXT("ok") : TEXT("MISSING"),
			       RiverMaterial != nullptr ? TEXT("ok") : TEXT("MISSING"));
		}
	}
	if (Kind == EFactoryWaterKind::Lake)
	{
		if (LakeMaterial == nullptr && RiverMaterial != nullptr)
		{
			// turn 29: packaged builds can end up with a material that is not a loaded asset;
			// creating a MID from it crashes inside UMaterialInstance::SetParentInternal.
			if (RiverMaterial != nullptr && RiverMaterial->IsAsset() && RiverMaterial->IsValidLowLevel())
			{
				LakeMaterial = UMaterialInstanceDynamic::Create(RiverMaterial, this);
			}
			if (LakeMaterial != nullptr)
			{
				// calm standing water: slower flow, slightly more opaque, no foam
				LakeMaterial->SetScalarParameterValue(TEXT("FlowSpeedScale"), 0.25f);
				LakeMaterial->SetScalarParameterValue(TEXT("OpacityBase"), 0.88f);
				LakeMaterial->SetScalarParameterValue(TEXT("FoamStrength"), 0.0f);
				LakeMaterial->SetScalarParameterValue(TEXT("NormalStrength"), 0.55f);
			}
		}
		return LakeMaterial != nullptr ? LakeMaterial : RiverMaterial;
	}
	return (Kind == EFactoryWaterKind::OceanNear || Kind == EFactoryWaterKind::OceanFar)
	           ? OceanMaterial
	           : RiverMaterial;
}

// ===========================================================================
// UFactoryWaterSubsystem - river flow field (D8 fallback over the height field)
// ===========================================================================
void UFactoryWaterSubsystem::FFlowGrid::Reset()
{
	bValid = false;
	bFilling = false;
	FillRow = 0;
	HeightsCm.Reset();
	AccumM2.Reset();
}

void UFactoryWaterSubsystem::StartFlowGrid(const FVector& ViewerLocation)
{
	constexpr double WindowCm = 409600.0; // 4 km
	constexpr double CellCm = 800.0;      // 8 m cells
	FlowGrid.Reset();
	FlowGrid.Cells = static_cast<int32>(WindowCm / CellCm);
	FlowGrid.CellCm = CellCm;
	FlowGrid.Center = FVector2D(ViewerLocation.X, ViewerLocation.Y);
	FlowGrid.OriginXCm = std::floor((ViewerLocation.X - WindowCm * 0.5) / CellCm) * CellCm;
	FlowGrid.OriginYCm = std::floor((ViewerLocation.Y - WindowCm * 0.5) / CellCm) * CellCm;
	const int32 N = FlowGrid.Cells * FlowGrid.Cells;
	FlowGrid.HeightsCm.SetNumUninitialized(N);
	FlowGrid.AccumM2.SetNumUninitialized(N);
	FlowGrid.FillRow = 0;
	FlowGrid.bFilling = true;
	UE_LOG(LogFactoryWater, Display,
	       TEXT("[E4WATER] flow grid: %dx%d cells of %.0fcm, origin (%.0f,%.0f)"), FlowGrid.Cells,
	       FlowGrid.Cells, CellCm, FlowGrid.OriginXCm, FlowGrid.OriginYCm);
}

void UFactoryWaterSubsystem::TickFlowGrid(const FVector& ViewerLocation)
{
	if (FlowGrid.bFilling)
	{
		const TerrainGenerator* Terrain = TerrainFor(GetWorld());
		if (Terrain == nullptr)
		{
			return;
		}
		// fill a band of rows per tick: 512 x 8 = 4096 samples ~ 4 ms, ready in ~1 s
		constexpr int32 RowsPerTick = 8;
		const int32 End = FMath::Min(FlowGrid.Cells, FlowGrid.FillRow + RowsPerTick);
		for (int32 Row = FlowGrid.FillRow; Row < End; ++Row)
		{
			const double YCm = FlowGrid.OriginYCm + (Row + 0.5) * FlowGrid.CellCm;
			const int32 TileY = TileOf(YCm);
			std::int16_t* RowPtr = &FlowGrid.HeightsCm[Row * FlowGrid.Cells];
			for (int32 Col = 0; Col < FlowGrid.Cells; ++Col)
			{
				const double XCm = FlowGrid.OriginXCm + (Col + 0.5) * FlowGrid.CellCm;
				RowPtr[Col] = Terrain->SampleHeightCm(TileOf(XCm), TileY);
			}
		}
		FlowGrid.FillRow = End;
		if (FlowGrid.FillRow >= FlowGrid.Cells)
		{
			FinishFlowGrid();
		}
		return;
	}
	if (!FlowGrid.bValid)
	{
		// once the official grid covers the player the fallback field is not needed: do not
		// spend 4 ms/tick on sampling it (it stays as the safety net if the cache loses the tile)
		if (!bOfficialFlowReady)
		{
			StartFlowGrid(ViewerLocation);
		}
		return;
	}
	const double DX = ViewerLocation.X - FlowGrid.Center.X;
	const double DY = ViewerLocation.Y - FlowGrid.Center.Y;
	if (!bOfficialFlowReady && DX * DX + DY * DY > 102400.0 * 102400.0)
	{
		StartFlowGrid(ViewerLocation); // window recentres every 1 km of travel
	}
}

void UFactoryWaterSubsystem::RebuildRiverWindow()
{
	// the river strips are laid out from a flow field, so they are rebuilt whenever the field
	// that produced them changes (fallback grid finished, or the official grid came online)
	//
	// E4 build-then-swap: the old strips STAY ON SCREEN while their replacements are built.
	// This used to call DestroyStale(River, {}) first, i.e. every river component was
	// destroyed before a single new strip existed; with the 2.5 ms / 8 block budget that
	// emptied the whole river for tens of ticks every 1 km of travel (the reported hole).
	// Now only the bookkeeping is dropped and the wanted keys go straight back on the queue:
	// BuildBlock() reuses each key's component and swaps its mesh section in place, so a
	// strip is replaced, never removed.
	const EFactoryWaterKind RiverKind = EFactoryWaterKind::River;
	const int32 Index = static_cast<int32>(RiverKind);
	Queue.RemoveAll(
		[](const FWaterJob& Job) { return Job.Kind == EFactoryWaterKind::River; });
	Built[Index].Reset();
	Pending[Index].Reset();
	for (const FIntPoint& Key : Wanted[Index])
	{
		FWaterJob Job;
		Job.Kind = RiverKind;
		Job.Key = Key;
		Queue.Add(Job);
		Pending[Index].Add(Key);
	}
	bPendingRebuild = true;
}

void UFactoryWaterSubsystem::FinishFlowGrid()
{
	const int32 Cells = FlowGrid.Cells;
	const int32 N = Cells * Cells;
	// area per cell in m^2 (8 m cells -> 64 m^2); the brief's thresholds are in 16 m^2 cells
	const float CellAreaM2 = static_cast<float>(FlowGrid.CellCm * FlowGrid.CellCm / 10000.0);
	for (int32 I = 0; I < N; ++I)
	{
		FlowGrid.AccumM2[I] = CellAreaM2;
	}
	// 3x3 box filter before the D8 pass: the 1 cm quantised height field is full of exact
	// plateaus, and a D8 network dies on every one of them (that is what fragmented the first
	// river pass into specks). A float smoothed surface makes the descent unambiguous.
	TArray<float> Smooth;
	Smooth.SetNumUninitialized(N);
	for (int32 Y = 0; Y < Cells; ++Y)
	{
		for (int32 X = 0; X < Cells; ++X)
		{
			float Sum = 0.0f;
			int32 Count = 0;
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					const int32 NX = X + DX;
					const int32 NY = Y + DY;
					if (NX < 0 || NY < 0 || NX >= Cells || NY >= Cells)
					{
						continue;
					}
					Sum += static_cast<float>(FlowGrid.HeightsCm[NY * Cells + NX]);
					++Count;
				}
			}
			Smooth[Y * Cells + X] = Sum / FMath::Max(1, Count);
		}
	}
	TArray<int32> Order;
	Order.SetNumUninitialized(N);
	for (int32 I = 0; I < N; ++I)
	{
		Order[I] = I;
	}
	const TArray<float>& H = Smooth;
	Order.Sort([&H](int32 A, int32 B) { return H[A] > H[B]; });

	static const int32 DXs[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
	static const int32 DYs[8] = {-1, -1, -1, 0, 0, 1, 1, 1};
	for (const int32 Index : Order)
	{
		const int32 CX = Index % Cells;
		const int32 CY = Index / Cells;
		int32 Best = -1;
		std::int64_t BestScore = 0;
		for (int32 K = 0; K < 8; ++K)
		{
			const int32 NX = CX + DXs[K];
			const int32 NY = CY + DYs[K];
			if (NX < 0 || NY < 0 || NX >= Cells || NY >= Cells)
			{
				continue;
			}
			const int32 Neighbour = NY * Cells + NX;
			const float Drop = H[Index] - H[Neighbour];
			if (Drop <= 0.02f)
			{
				continue;
			}
			const bool bDiagonal = DXs[K] != 0 && DYs[K] != 0;
			const std::int64_t Score =
			    static_cast<std::int64_t>(Drop * 1000.0f) * 1000 / (bDiagonal ? 1414 : 1000);
			if (Score > BestScore)
			{
				BestScore = Score;
				Best = Neighbour;
			}
		}
		if (Best >= 0)
		{
			FlowGrid.AccumM2[Best] += FlowGrid.AccumM2[Index];
		}
	}
	FlowGrid.bFilling = false;
	FlowGrid.bValid = true;
	RebuildRiverWindow();
	// how many cells pass the brief's river thresholds (evidence for the report)
	int32 Tributary = 0;
	int32 Trunk = 0;
	for (int32 I = 0; I < N; ++I)
	{
		const float Cells16 = FlowGrid.AccumM2[I] / 16.0f;
		if (Cells16 >= TrunkAccumCells)
		{
			++Trunk;
		}
		else if (Cells16 >= TributaryAccumCells)
		{
			++Tributary;
		}
	}
	UE_LOG(LogFactoryWater, Display,
	       TEXT("[E4WATER] flow grid ready: trunkCells=%d tributaryCells=%d of %d (8 m D8, 4 km)"),
	       Trunk, Tributary, N);
}

std::int32_t UFactoryWaterSubsystem::FlowCellsAt(const TerrainGenerator& Terrain, double XCm,
                                                 double YCm) const
{
	// 1. the v8 contract: the erosion grid's own 4 m accumulation (16 m^2 cells)
	const std::int32_t Official = Terrain.GetFlowAccumulation(TileOf(XCm), TileOf(YCm));
	if (Official > 0)
	{
		return Official;
	}
	// 2. fallback: the self-sampled 8 m D8 grid, converted to the same unit
	if (!FlowGrid.bValid || FlowGrid.Cells <= 0)
	{
		return 0;
	}
	const int32 Col = static_cast<int32>(std::floor((XCm - FlowGrid.OriginXCm) / FlowGrid.CellCm));
	const int32 Row = static_cast<int32>(std::floor((YCm - FlowGrid.OriginYCm) / FlowGrid.CellCm));
	if (Col < 0 || Row < 0 || Col >= FlowGrid.Cells || Row >= FlowGrid.Cells)
	{
		return 0;
	}
	const float M2 = FlowGrid.AccumM2[Row * FlowGrid.Cells + Col];
	return static_cast<std::int32_t>(M2 / 16.0f);
}

// ===========================================================================
// UFactoryWaterSubsystem - per-block build
// ===========================================================================
bool UFactoryWaterSubsystem::BuildMeshData(EFactoryWaterKind Kind, const FIntPoint& Key,
                                           const FVector& ViewerLocation,
                                           FFactoryWaterMeshData& Out) const
{
	(void)ViewerLocation;
	switch (Kind)
	{
	case EFactoryWaterKind::OceanNear:
		return BuildOceanNear(Key, Out);
	case EFactoryWaterKind::OceanFar:
		return BuildOceanFar(Key, Out);
	case EFactoryWaterKind::River:
		return BuildRiver(Key, Out);
	case EFactoryWaterKind::Lake:
		return BuildLake(Key, Out);
	default:
		return false;
	}
}

bool UFactoryWaterSubsystem::BuildOceanNear(const FIntPoint& Key,
                                            FFactoryWaterMeshData& Out) const
{
	const TerrainGenerator* Terrain = TerrainFor(GetWorld());
	if (Terrain == nullptr)
	{
		return false;
	}
	const double X0 = Key.X * OceanNearCellCm;
	const double Y0 = Key.Y * OceanNearCellCm;
	const std::int32_t SeaLevelCm = Terrain->GetSettings().SeaLevelCm;
	const double Level = static_cast<double>(SeaLevelCm) + OceanLiftCm + E8ShoreSubmergeCm;

	// Heights are read straight from the generator (uplift fallback until the erosion tile is
	// resident), exactly like the terrain mesh does, so the shoreline matches what is drawn.
	bool bSea = false;
	for (int32 IY = 0; IY < 5 && !bSea; ++IY)
	{
		for (int32 IX = 0; IX < 5; ++IX)
		{
			const double X = X0 + (IX + 0.5) * OceanNearCellCm / 5.0;
			const double Y = Y0 + (IY + 0.5) * OceanNearCellCm / 5.0;
			if (Terrain->SampleHeightCm(TileOf(X), TileOf(Y)) <= SeaLevelCm + SeaProbeSlackCm)
			{
				bSea = true;
				break;
			}
		}
	}
	if (!bSea)
	{
		return true; // inland block: terrain is above the sea everywhere, nothing to draw
	}

	const int32 Steps = static_cast<int32>(OceanNearCellCm / OceanTessCm); // 8
	// E4 seam overlap: the same 8x8 grid is spread over the block PLUS WaterBlockOverlapCm on
	// every side, so this block and its neighbour share a strip instead of one edge.
	const double Step = (OceanNearCellCm + 2.0 * WaterBlockOverlapCm) / Steps;
	const double GridX0 = X0 - WaterBlockOverlapCm;
	const double GridY0 = Y0 - WaterBlockOverlapCm;
	// E8：干四边剔除。以前一个 512 m 区块只要有一个探测点在海平面附近，整块 8×8 都铺水 ——
	// 山坡上的那部分水面被地形挡住看不见，但它在斜坡上留下一条平切边（用户「水面切进山体」）。
	// 现在逐块查四角 + 中心的地形高度：全部高出水面 2.5 m 以上的直接不铺。
	constexpr double E8DryQuadMarginCm = 250.0;
	int32 DryQuads = 0;
	for (int32 IY = 0; IY < Steps; ++IY)
	{
		for (int32 IX = 0; IX < Steps; ++IX)
		{
			const double XA = GridX0 + IX * Step;
			const double YA = GridY0 + IY * Step;
			const double XB = XA + Step;
			const double YB = YA + Step;
			const double ProbeH[5] = {
			    static_cast<double>(Terrain->SampleHeightCm(TileOf(XA), TileOf(YA))),
			    static_cast<double>(Terrain->SampleHeightCm(TileOf(XB), TileOf(YA))),
			    static_cast<double>(Terrain->SampleHeightCm(TileOf(XB), TileOf(YB))),
			    static_cast<double>(Terrain->SampleHeightCm(TileOf(XA), TileOf(YB))),
			    static_cast<double>(Terrain->SampleHeightCm(TileOf((XA + XB) * 0.5),
			                                                TileOf((YA + YB) * 0.5)))};
			bool bDry = true;
			for (int32 P = 0; P < 5; ++P)
			{
				if (ProbeH[P] <= Level + E8DryQuadMarginCm)
				{
					bDry = false;
					break;
				}
			}
			if (bDry)
			{
				++DryQuads;
				continue;
			}
			Out.AddQuad(FVector(XA, YA, Level), FVector(XB, YA, Level), FVector(XB, YB, Level),
			            FVector(XA, YB, Level));
		}
	}
	(void)DryQuads;
	return true;
}

bool UFactoryWaterSubsystem::BuildOceanFar(const FIntPoint& Key, FFactoryWaterMeshData& Out) const
{
	const TerrainGenerator* Terrain = TerrainFor(GetWorld());
	if (Terrain == nullptr)
	{
		return false;
	}
	const double X0 = Key.X * OceanFarCellCm;
	const double Y0 = Key.Y * OceanFarCellCm;
	const std::int32_t SeaLevelCm = Terrain->GetSettings().SeaLevelCm;
	const double Level = static_cast<double>(SeaLevelCm) + OceanLiftCm + E8ShoreSubmergeCm;

	// Far blocks never block on terrain: they are a horizon filler, so they use whatever the
	// streaming cache already has (the near ring and the terrain LOD keep it warm).
	bool bSea = false;
	for (int32 IY = 0; IY < 3 && !bSea; ++IY)
	{
		for (int32 IX = 0; IX < 3; ++IX)
		{
			const double X = X0 + (IX + 0.5) * OceanFarCellCm / 3.0;
			const double Y = Y0 + (IY + 0.5) * OceanFarCellCm / 3.0;
			if (Terrain->SampleHeightCm(TileOf(X), TileOf(Y)) <= SeaLevelCm + SeaProbeSlackCm)
			{
				bSea = true;
			}
		}
	}
	if (!bSea)
	{
		return true;
	}

	const TSet<FIntPoint>& NearWanted = Wanted[static_cast<int32>(EFactoryWaterKind::OceanNear)];
	for (int32 IY = 0; IY < OceanFarTiles; ++IY)
	{
		for (int32 IX = 0; IX < OceanFarTiles; ++IX)
		{
			// E4 seam overlap: TileX/TileY stay the exact 512 m origin (the near-ring skip key is
			// taken from them below); the drawn quad is WaterBlockOverlapCm larger on every side.
			const double TileX = X0 + IX * OceanFarTileCm;
			const double TileY = Y0 + IY * OceanFarTileCm;
			const double XA = TileX;
			const double YA = TileY;
			const FIntPoint TileKey(FMath::FloorToInt(XA / OceanNearCellCm),
			                        FMath::FloorToInt(YA / OceanNearCellCm));
			if (NearWanted.Contains(TileKey))
			{
				continue; // the 512 m near ring already draws this water
			}
			const double XB = XA + OceanFarTileCm;
			const double YB = YA + OceanFarTileCm;
			const double DrawXA = XA - WaterBlockOverlapCm;
			const double DrawYA = YA - WaterBlockOverlapCm;
			const double DrawXB = XB + WaterBlockOverlapCm;
			const double DrawYB = YB + WaterBlockOverlapCm;
			// corners + centre: a tile that touches water anywhere is drawn, land hides the rest
			const double ProbeX[5] = {XA, XB, XB, XA, (XA + XB) * 0.5};
			const double ProbeY[5] = {YA, YA, YB, YB, (YA + YB) * 0.5};
			bool bTileSea = false;
			for (int32 I = 0; I < 5 && !bTileSea; ++I)
			{
				if (Terrain->SampleHeightCm(TileOf(ProbeX[I]), TileOf(ProbeY[I])) <=
				    SeaLevelCm + SeaProbeSlackCm)
				{
					bTileSea = true;
				}
			}
			if (!bTileSea)
			{
				continue;
			}
			Out.AddQuad(FVector(DrawXA, DrawYA, Level), FVector(DrawXB, DrawYA, Level),
			            FVector(DrawXB, DrawYB, Level), FVector(DrawXA, DrawYB, Level));
		}
	}
	return true;
}

bool UFactoryWaterSubsystem::BuildRiver(const FIntPoint& Key, FFactoryWaterMeshData& Out) const
{
	const TerrainGenerator* Terrain = TerrainFor(GetWorld());
	if (Terrain == nullptr)
	{
		return false;
	}
	const bool bFlowDirData = CVarWaterRiverFlowDir.GetValueOnAnyThread() != 0;
	const double X0 = Key.X * RiverChunkCm;
	const double Y0 = Key.Y * RiverChunkCm;
	const int32 Cells = static_cast<int32>(RiverChunkCm / FlowCellCm); // 16 cells of 4 m
	const int32 Side = Cells + 2;                                      // one cell of apron
	// One residency test for the whole chunk: the official 4 m grid is used when its macro tile
	// is in the erosion cache, otherwise the self-sampled D8 field fills in (never mixed per
	// cell). S49e makes the official grid reliable, so a miss now asks for the tile instead of
	// silently living on the fallback for the rest of the session.
	const double ChunkXMid = X0 + RiverChunkCm * 0.5;
	const double ChunkYMid = Y0 + RiverChunkCm * 0.5;
	const bool bOfficial = IsMacroResident(ChunkXMid, ChunkYMid);
	if (!bOfficial)
	{
		Terrain->PrefetchAround(static_cast<int32>(std::floor(ChunkXMid / MacroCellCm)),
		                        static_cast<int32>(std::floor(ChunkYMid / MacroCellCm)), 0);
	}
	TArray<std::int32_t> Grid;
	Grid.SetNumZeroed(Side * Side);
	for (int32 IY = -1; IY <= Cells; ++IY)
	{
		for (int32 IX = -1; IX <= Cells; ++IX)
		{
			const double CmX = X0 + IX * FlowCellCm + FlowCellCm * 0.5;
			const double CmY = Y0 + IY * FlowCellCm + FlowCellCm * 0.5;
			Grid[(IY + 1) * Side + (IX + 1)] =
			    bOfficial ? Terrain->GetFlowAccumulation(TileOf(CmX), TileOf(CmY))
			              : FlowCellsAt(*Terrain, CmX, CmY);
		}
	}
	if (bOfficial)
	{
		++OfficialFlowChunks;
	}
	else
	{
		++FallbackFlowChunks;
	}
	auto GridAt = [&Grid, Side, Cells](int32 IX, int32 IY) -> std::int32_t
	{
		if (IX < -1 || IY < -1 || IX > Cells || IY > Cells)
		{
			return 0;
		}
		return Grid[(IY + 1) * Side + (IX + 1)];
	};

	for (int32 IY = 0; IY < Cells; ++IY)
	{
		for (int32 IX = 0; IX < Cells; ++IX)
		{
			const std::int32_t Accum = GridAt(IX, IY);
			if (Accum < TributaryAccumCells)
			{
				continue;
			}
			// downstream neighbour = the 8-neighbour with the largest accumulation
			std::int32_t BestAccum = Accum;
			int32 BestDX = 0;
			int32 BestDY = 0;
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					if (DX == 0 && DY == 0)
					{
						continue;
					}
					const std::int32_t Neighbour = GridAt(IX + DX, IY + DY);
					if (Neighbour > BestAccum)
					{
						BestAccum = Neighbour;
						BestDX = DX;
						BestDY = DY;
					}
				}
			}
			if (BestDX == 0 && BestDY == 0)
			{
				continue; // local maximum of the accumulation: no downstream link here
			}
			const double CX = X0 + IX * FlowCellCm + FlowCellCm * 0.5;
			const double CY = Y0 + IY * FlowCellCm + FlowCellCm * 0.5;
			const double NX = CX + BestDX * FlowCellCm;
			const double NY = CY + BestDY * FlowCellCm;
			const double DirX = NX - CX;
			const double DirY = NY - CY;
			const double Len = std::max(1.0, std::sqrt(DirX * DirX + DirY * DirY));
			const double PerpX = -DirY / Len;
			const double PerpY = DirX / Len;

			// E4 seam overlap: the strip is drawn WaterBlockOverlapCm longer at both ends and half
			// that wider on each side, so a strip that stops on a 64 m chunk border (every chunk
			// samples its own flow grid, and official / fallback data can differ per chunk) still
			// overlaps the neighbour water instead of leaving a wedge.
			const double HalfA = RiverWidthCm(Accum) * 0.5 + WaterBlockOverlapCm * 0.5;
			const double HalfB = RiverWidthCm(BestAccum) * 0.5 + WaterBlockOverlapCm * 0.5;
			const double HA =
			    static_cast<double>(Terrain->SampleHeightCm(TileOf(CX), TileOf(CY)));
			const double HB =
			    static_cast<double>(Terrain->SampleHeightCm(TileOf(NX), TileOf(NY)));
			const double ZA = HA + RiverClearanceCm;
			const double ZB = HB + RiverClearanceCm;

			// flat across the width; an edge that would hang in the air is pulled down onto the
			// bank (never more than 1 m) so no water sheet floats above the ground
			auto EdgeZ = [Terrain](double CentreZ, double AtX, double AtY)
			{
				const double Ground =
				    static_cast<double>(Terrain->SampleHeightCm(TileOf(AtX), TileOf(AtY)));
				return FMath::Max(CentreZ - 100.0, FMath::Min(CentreZ, Ground + 1.0));
			};

			// extend the trapezoid by the overlap along the flow so the next chunk's strip meets it
			const double UnitX = DirX / Len;
			const double UnitY = DirY / Len;
			const double AX = CX - UnitX * WaterBlockOverlapCm;
			const double AY = CY - UnitY * WaterBlockOverlapCm;
			const double BX = NX + UnitX * WaterBlockOverlapCm;
			const double BY = NY + UnitY * WaterBlockOverlapCm;

			const double ZA0 = EdgeZ(ZA, AX - PerpX * HalfA, AY - PerpY * HalfA);
			const double ZA1 = EdgeZ(ZA, AX + PerpX * HalfA, AY + PerpY * HalfA);
			const double ZB0 = EdgeZ(ZB, BX - PerpX * HalfB, BY - PerpY * HalfB);
			const double ZB1 = EdgeZ(ZB, BX + PerpX * HalfB, BY + PerpY * HalfB);

			const int32 FirstVertex = Out.VertexColors.Num();
			Out.AddQuad(FVector(AX - PerpX * HalfA, AY - PerpY * HalfA, ZA0),
			            FVector(AX + PerpX * HalfA, AY + PerpY * HalfA, ZA1),
			            FVector(BX + PerpX * HalfB, BY + PerpY * HalfB, ZB1),
			            FVector(BX - PerpX * HalfB, BY - PerpY * HalfB, ZB0));
			if (bFlowDirData)
			{
				// R,G = unit downstream direction mapped to 0..1; B = 0 makes M_Water_River drive its
				// ripple Panner from R,G (lake / ocean stay white, B = 1 = the legacy constant flow).
				const FLinearColor FlowColour(0.5f + 0.5f * static_cast<float>(DirX / Len),
					0.5f + 0.5f * static_cast<float>(DirY / Len), 0.0f, 1.0f);
				for (int32 V = FirstVertex; V < Out.VertexColors.Num(); ++V)
				{
					Out.VertexColors[V] = FlowColour;
				}
			}
		}
	}
	return true;
}

// ---------------------------------------------------------------------------
// W7 湖面高度：一条湖一条水线（湖盆判定 + 溢流口夹住，缓存到 1024 m 水位格）
// ---------------------------------------------------------------------------
float UFactoryWaterSubsystem::LakeLevelCmFor(const TerrainGenerator& Terrain, double XCm,
                                             double YCm) const
{
	constexpr double LevelCellCm = 102400.0;  // 1024 m level cell
	constexpr int32 GridCells = 33;           // 32 m pitch across the cell
	constexpr double GridPitchCm = LevelCellCm / (GridCells - 1);

	const FIntPoint Cell(FMath::FloorToInt(XCm / LevelCellCm), FMath::FloorToInt(YCm / LevelCellCm));
	if (const float* Cached = LakeLevelCacheCm.Find(Cell))
	{
		return *Cached;
	}

	const double OriginX = Cell.X * LevelCellCm;
	const double OriginY = Cell.Y * LevelCellCm;
	const int32 Count = GridCells * GridCells;
	TArray<int32> Heights;
	Heights.SetNumUninitialized(Count);
	TArray<uint8> Mask;
	Mask.SetNumZeroed(Count);
	for (int32 J = 0; J < GridCells; ++J)
	{
		for (int32 I = 0; I < GridCells; ++I)
		{
			const double X = OriginX + I * GridPitchCm;
			const double Y = OriginY + J * GridPitchCm;
			const int32 Index = J * GridCells + I;
			Heights[Index] = static_cast<int32>(Terrain.SampleHeightCm(TileOf(X), TileOf(Y)));
			Mask[Index] = Terrain.SampleBiomeWeights(TileOf(X), TileOf(Y))[Biome::Lake] >= 64 ? 1 : 0;
		}
	}

	// 从离「本块中心」最近的湖格起洪泛，只认这一条湖盆：同一条湖的相邻块会选中同一个连通
	// 分量，隔壁湖的最低点借不过来。
	const int32 QueryI = FMath::Clamp(FMath::RoundToInt((XCm - OriginX) / GridPitchCm), 0,
	                                  GridCells - 1);
	const int32 QueryJ = FMath::Clamp(FMath::RoundToInt((YCm - OriginY) / GridPitchCm), 0,
	                                  GridCells - 1);
	int32 SeedI = -1;
	int32 SeedJ = -1;
	int32 BestDist = MAX_int32;
	for (int32 J = 0; J < GridCells; ++J)
	{
		for (int32 I = 0; I < GridCells; ++I)
		{
			if (Mask[J * GridCells + I] == 0)
			{
				continue;
			}
			const int32 Dist = (I - QueryI) * (I - QueryI) + (J - QueryJ) * (J - QueryJ);
			if (Dist < BestDist)
			{
				BestDist = Dist;
				SeedI = I;
				SeedJ = J;
			}
		}
	}
	if (SeedI < 0)
	{
		const float NoLake = -1.0e7f;  // 这一格里没有湖掩码：块里也就不该画水
		LakeLevelCacheCm.Add(Cell, NoLake);
		return NoLake;
	}

	static const int32 DX[4] = {1, -1, 0, 0};
	static const int32 DY[4] = {0, 0, 1, -1};
	TArray<uint8> Visited;
	Visited.SetNumZeroed(Count);
	TArray<int32> Stack;
	Stack.Add(SeedJ * GridCells + SeedI);
	Visited[SeedJ * GridCells + SeedI] = 1;
	int32 BasinMinCm = MAX_int32;
	int32 RimCm = MAX_int32;
	while (Stack.Num() > 0)
	{
		const int32 Index = Stack.Pop();
		const int32 I = Index % GridCells;
		const int32 J = Index / GridCells;
		BasinMinCm = FMath::Min(BasinMinCm, Heights[Index]);
		for (int32 Dir = 0; Dir < 4; ++Dir)
		{
			const int32 NI = I + DX[Dir];
			const int32 NJ = J + DY[Dir];
			if (NI < 0 || NJ < 0 || NI >= GridCells || NJ >= GridCells)
			{
				RimCm = FMath::Min(RimCm, Heights[Index]);  // 湖漫出窗口：保守按外沿夹住
				continue;
			}
			const int32 NIndex = NJ * GridCells + NI;
			if (Mask[NIndex] == 0)
			{
				RimCm = FMath::Min(RimCm, Heights[Index]);  // 湖掩码外沿 = 溢流口高度
				continue;
			}
			if (Visited[NIndex] != 0)
			{
				continue;
			}
			Visited[NIndex] = 1;
			Stack.Add(NIndex);
		}
	}
	if (BasinMinCm == MAX_int32)
	{
		const float NoLake = -1.0e7f;
		LakeLevelCacheCm.Add(Cell, NoLake);
		return NoLake;
	}

	// 满盆：湖底被刻深 LakeDepthCm，所以「盆底 + LakeDepthCm」就是未刻地的基面（天然水面）；
	// 再用外沿夹住，免得水漫出洼地变成「草地上的平板」（E4 踩过的坑）。
	const double FillCm = static_cast<double>(BasinMinCm) + Terrain.GetSettings().LakeDepthCm;
	const double BrimCm = RimCm == MAX_int32 ? FillCm : FMath::Min(FillCm, static_cast<double>(RimCm));
	const float LevelCm = static_cast<float>(BrimCm + LakeLiftCm + E8LakeShoreSubmergeCm);
	LakeLevelCacheCm.Add(Cell, LevelCm);
	return LevelCm;
}

bool UFactoryWaterSubsystem::BuildLake(const FIntPoint& Key, FFactoryWaterMeshData& Out) const
{
	const TerrainGenerator* Terrain = TerrainFor(GetWorld());
	if (Terrain == nullptr)
	{
		return false;
	}
	const double X0 = Key.X * LakeBlockCm;
	const double Y0 = Key.Y * LakeBlockCm;
	// cheap reject first: 3x3 probes for the lake biome so most blocks cost 9 samples
	bool bProbe = false;
	for (int32 IY = 0; IY < 3 && !bProbe; ++IY)
	{
		for (int32 IX = 0; IX < 3; ++IX)
		{
			const double X = X0 + (IX + 0.5) * LakeBlockCm / 3.0;
			const double Y = Y0 + (IY + 0.5) * LakeBlockCm / 3.0;
			if (Terrain->SampleBiomeWeights(TileOf(X), TileOf(Y))[Biome::Lake] >= 32)
			{
				bProbe = true;
				break;
			}
		}
	}
	if (!bProbe)
	{
		return true;
	}

	const int32 Cells = static_cast<int32>(LakeBlockCm / FlowCellCm); // 32 cells of 4 m
	// E4 seam overlap: the 32x32 cells are spread over the block plus WaterBlockOverlapCm on
	// every side (cells stay square), so a lake straddling a block edge is drawn twice on a
	// 1 m strip instead of as two abutting halves.
	const double LakeCellCm = (LakeBlockCm + 2.0 * WaterBlockOverlapCm) / Cells;
	const double GridX0 = X0 - WaterBlockOverlapCm;
	const double GridY0 = Y0 - WaterBlockOverlapCm;
	bool bLake = false;
	TArray<std::uint8_t> IsLake;
	IsLake.SetNumZeroed(Cells * Cells);
	for (int32 IY = 0; IY < Cells; ++IY)
	{
		for (int32 IX = 0; IX < Cells; ++IX)
		{
			const double X = GridX0 + IX * LakeCellCm + LakeCellCm * 0.5;
			const double Y = GridY0 + IY * LakeCellCm + LakeCellCm * 0.5;
			if (Terrain->SampleBiomeWeights(TileOf(X), TileOf(Y))[Biome::Lake] >= 64)
			{
				IsLake[IY * Cells + IX] = 1;
				bLake = true;
			}
		}
	}
	if (!bLake)
	{
		return true;
	}

	// W7: 水位按湖盆定（同一湖盆的所有 128 m 块共用一条水线），逐格对着岸线裁剪，
	// 水面填满盆底而不是骑着最低点那条等高线。见 LakeLevelCmFor 的注释。
	const double Level = LakeLevelCmFor(*Terrain, X0 + LakeBlockCm * 0.5, Y0 + LakeBlockCm * 0.5);
	if (Level < -1.0e6 || Level > 1.0e9)
	{
		return true;  // 这一格里没有湖盆（LakeLevelCmFor 用 -1e7 表示「没湖」）
	}
	for (int32 IY = 0; IY < Cells; ++IY)
	{
		for (int32 IX = 0; IX < Cells; ++IX)
		{
			if (IsLake[IY * Cells + IX] == 0)
			{
				continue;
			}
			const double XA = GridX0 + IX * LakeCellCm;
			const double YA = GridY0 + IY * LakeCellCm;
			const double XB = XA + LakeCellCm;
			const double YB = YA + LakeCellCm;
			const double CornerH[4] = {
			    static_cast<double>(Terrain->SampleHeightCm(TileOf(XA), TileOf(YA))),
			    static_cast<double>(Terrain->SampleHeightCm(TileOf(XB), TileOf(YA))),
			    static_cast<double>(Terrain->SampleHeightCm(TileOf(XB), TileOf(YB))),
			    static_cast<double>(Terrain->SampleHeightCm(TileOf(XA), TileOf(YB)))};
			AddLakeCell(Out, XA, YA, XB, YB, Level, CornerH);
		}
	}
	return true;
}

// ===========================================================================
// UFactoryWaterSubsystem - tooling
// ===========================================================================
int32 UFactoryWaterSubsystem::BuildAllNow(const FVector& ViewerLocation, float BudgetMs)
{
	if (!bEnabled)
	{
		return 0;
	}
	// 方案 B：固定地图下水体锚定地图中心（与 Tick 里同一个判据），否则 tooling 会在相机处
	// 建一批马上被 DestroyStale 掉的块，而地图中心仍然没有水。
	const bool bFixedAnchor = IsWaterFixedAnchorEnabled();
	const FVector AnchorLocation = bFixedAnchor ? FixedWaterAnchorLocation() : ViewerLocation;
	// Tooling path: wait (bounded) for the official erosion tiles first, so the rivers below are
	// laid out from the real 4 m grid instead of the fallback field.
	WarmTerrain(AnchorLocation, /*bBlocking=*/true);
	{
		const bool bOfficialNow = IsMacroResident(AnchorLocation.X, AnchorLocation.Y);
		if (bOfficialNow != bOfficialFlowReady)
		{
			bOfficialFlowReady = bOfficialNow;
			UE_LOG(LogFactoryWater, Display, TEXT("[E4WATER] official flow grid %s (warm)"),
			       bOfficialNow ? TEXT("online") : TEXT("lost"));
			if (bOfficialNow)
			{
				RebuildRiverWindow();
			}
		}
	}
	// the rivers are laid out from the flow field: finish it before anything is built
	{
		int32 Guard = 0;
		while (!bOfficialFlowReady && (FlowGrid.bFilling || !FlowGrid.bValid) && Guard++ < 300)
		{
			TickFlowGrid(AnchorLocation);
		}
	}
	LastViewCell = FIntPoint(MAX_int32, MAX_int32);
	RefreshWanted(AnchorLocation);
	const double Deadline =
	    FPlatformTime::Seconds() + std::max(1.0, static_cast<double>(BudgetMs)) / 1000.0;
	int32 BuiltCount = 0;
	int32 Deferred = 0;
	for (int32 Pass = 0; Pass < 4; ++Pass)
	{
		TArray<FWaterJob> Jobs = Queue;
		Queue.Reset();
		if (Jobs.Num() == 0)
		{
			break;
		}
		Deferred = 0;
		for (int32 JobIndex = 0; JobIndex < Jobs.Num(); ++JobIndex)
		{
			const FWaterJob& Job = Jobs[JobIndex];
			const bool bOutOfTime = FPlatformTime::Seconds() >= Deadline;
			if (bOutOfTime)
			{
				// turn 46: the jobs after this one used to be dropped from Queue while still sitting
				// in Pending, and Enqueue skips anything in Pending - they were lost for the session.
				for (int32 Rest = JobIndex; Rest < Jobs.Num(); ++Rest)
				{
					Queue.Add(Jobs[Rest]);
				}
				break;
			}
			if (!IsKindEnabled(Job.Kind))
			{
				continue;
			}
			if (BuildBlock(Job.Kind, Job.Key))
			{
				++BuiltCount;
			}
			else
			{
				++Deferred;
				Queue.Add(Job);
			}
		}
		if (Deferred == 0)
		{
			break;
		}
		// keep prefetching, but never block again: one bounded wait is enough for a warm
		WarmTerrain(AnchorLocation, /*bBlocking=*/false);
	}
	UE_LOG(LogFactoryWater, Display,
	       TEXT("[E4WATER] warm: built=%d pending=%d deferred=%d viewer=(%.0f,%.0f)"), BuiltCount,
	       Queue.Num(), Deferred, AnchorLocation.X, AnchorLocation.Y);
	return BuiltCount;
}

void UFactoryWaterSubsystem::WarmTerrain(const FVector& ViewerLocation, bool bBlocking)
{
	const TerrainGenerator* Terrain = TerrainFor(GetWorld());
	if (Terrain == nullptr)
	{
		return;
	}
	const int32 MacroX = static_cast<int32>(std::floor(ViewerLocation.X / MacroCellCm));
	const int32 MacroY = static_cast<int32>(std::floor(ViewerLocation.Y / MacroCellCm));
	// S49e: the prefetch worker rebuilds its Builder per task, so a plain PrefetchAround is
	// enough and residency is authoritative - no "sample once to wake the cache" trick any more.
	Terrain->PrefetchAround(MacroX, MacroY, 2); // background: covers the near ocean ring too
	if (!bBlocking)
	{
		return;
	}
	// Offline tooling only (world.e4.warm). The 8 km LOD ring floods the prefetch queue with ~64
	// macro tiles, so waiting for the queue would take minutes; instead build only the 1-4 macro
	// tiles that the 832 m river window actually touches, inline (~2 s each).
	const double Start = FPlatformTime::Seconds();
	constexpr double WindowCm = 96000.0;
	TArray<FIntPoint> Needed;
	for (const double SX : {-WindowCm, WindowCm})
	{
		for (const double SY : {-WindowCm, WindowCm})
		{
			const FIntPoint Macro(
			    static_cast<int32>(std::floor((ViewerLocation.X + SX) / MacroCellCm)),
			    static_cast<int32>(std::floor((ViewerLocation.Y + SY) / MacroCellCm)));
			Needed.AddUnique(Macro);
		}
	}
	int32 BuiltTiles = 0;
	for (const FIntPoint& Macro : Needed)
	{
		if (!Terrain->IsErosionTileResident(Macro.X, Macro.Y))
		{
			Terrain->WarmupAround(Macro.X, Macro.Y, 0, 60000.0);
			++BuiltTiles;
		}
	}
	int32 Resident = 0;
	for (const FIntPoint& Macro : Needed)
	{
		Resident += Terrain->IsErosionTileResident(Macro.X, Macro.Y) ? 1 : 0;
	}
	UE_LOG(LogFactoryWater, Display,
	       TEXT("[E4WATER] warm terrain: needed=%d built=%d resident=%d in %.1f s (macro %d,%d)"),
	       Needed.Num(), BuiltTiles, Resident, FPlatformTime::Seconds() - Start, MacroX, MacroY);
}

void UFactoryWaterSubsystem::LogStats() const
{
	int32 TotalComps = 0;
	int32 TotalTris = 0;
	for (int32 Kind = 0; Kind < static_cast<int32>(EFactoryWaterKind::Count); ++Kind)
	{
		const int32 Tris = NumTriangles(static_cast<EFactoryWaterKind>(Kind));
		const int32 Visible = Components[Kind].Num();
		TotalComps += Visible;
		TotalTris += Tris;
		UE_LOG(LogFactoryWater, Display, TEXT("[E4WATER] %-10s components=%d (wanted=%d) tris=%d"),
		       KindName(static_cast<EFactoryWaterKind>(Kind)), Visible, Wanted[Kind].Num(), Tris);
	}
	UE_LOG(LogFactoryWater, Display,
	       TEXT("[E4WATER] total components=%d tris=%d builds=%d destroys=%d deferred=%d pending=%d "
	            "lastBuild=%.2f ms flowGrid=%d riverChunks official=%d fallback=%d enabled=%d"),
	       TotalComps, TotalTris, Builds, Destroys, DeferredBlocks, Queue.Num(), LastFrameBuildMs,
	       FlowGrid.bValid ? 1 : 0, OfficialFlowChunks, FallbackFlowChunks, bEnabled ? 1 : 0);
}

int32 UFactoryWaterSubsystem::NumComponents(EFactoryWaterKind Kind) const
{
	return Components[static_cast<int32>(Kind)].Num();
}

int32 UFactoryWaterSubsystem::NumTriangles(EFactoryWaterKind Kind) const
{
	int32 Tris = 0;
	for (const TPair<FIntPoint, TObjectPtr<UProceduralMeshComponent>>& Pair :
	     Components[static_cast<int32>(Kind)])
	{
		if (Pair.Value != nullptr && Pair.Value->GetProcMeshSection(0) != nullptr)
		{
			Tris += Pair.Value->GetProcMeshSection(0)->ProcIndexBuffer.Num() / 3;
		}
	}
	return Tris;
}

int32 UFactoryWaterSubsystem::NumWanted(EFactoryWaterKind Kind) const
{
	return Wanted[static_cast<int32>(Kind)].Num();
}

FString UFactoryWaterSubsystem::DiagnoseLocation(const FVector& Location) const
{
	const TerrainGenerator* Terrain = TerrainFor(GetWorld());
	if (Terrain == nullptr)
	{
		return TEXT("terrain not ready");
	}
	const std::int32_t SeaLevelCm = Terrain->GetSettings().SeaLevelCm;
	FString Out = FString::Printf(TEXT("seaLevel=%dcm lift=%.1f loc=(%.0f,%.0f) "), SeaLevelCm,
	                              OceanLiftCm, Location.X, Location.Y);
	// one sample first: it initialises the generator's erosion state so the residency test and
	// the flow grid below see the real cache (a fresh instance reports "not resident" blindly).
	const std::int32_t SelfHeight =
	    Terrain->SampleHeightCm(TileOf(Location.X), TileOf(Location.Y));
	// macro residency in the +-2 neighbourhood
	const int32 MacroX = static_cast<int32>(std::floor(Location.X / MacroCellCm));
	const int32 MacroY = static_cast<int32>(std::floor(Location.Y / MacroCellCm));
	int32 Resident = 0;
	for (int32 DY = -2; DY <= 2; ++DY)
	{
		for (int32 DX = -2; DX <= 2; ++DX)
		{
			Resident += Terrain->IsErosionTileResident(MacroX + DX, MacroY + DY) ? 1 : 0;
		}
	}
	Out += FString::Printf(TEXT("macroResident=%d/25 "), Resident);
	// where are the resident macro tiles, if any?
	{
		const TerrainSettings& S = Terrain->GetSettings();
		FString Found;
		int32 FoundCount = 0;
		int32 FirstX = 0;
		int32 FirstY = 0;
		for (int32 DY = -100; DY <= 100; ++DY)
		{
			for (int32 DX = -100; DX <= 100; ++DX)
			{
				if (Terrain->IsErosionTileResident(MacroX + DX, MacroY + DY))
				{
					if (FoundCount < 6)
					{
						Found += FString::Printf(TEXT("(%d,%d)"), MacroX + DX, MacroY + DY);
					}
					if (FoundCount == 0)
					{
						FirstX = MacroX + DX;
						FirstY = MacroY + DY;
					}
					++FoundCount;
				}
			}
		}
		Out += FString::Printf(TEXT("macroSize=%dcm seed=%u found=%d %s first=(%d,%d) "),
		                       S.StreamInteriorCells * S.StreamCellCm, Terrain->GetSeed(),
		                       FoundCount, *Found, FirstX, FirstY);
	}
	// the near ocean block that contains the location
	const FIntPoint OceanKey(FMath::FloorToInt(Location.X / OceanNearCellCm),
	                         FMath::FloorToInt(Location.Y / OceanNearCellCm));
	const double X0 = OceanKey.X * OceanNearCellCm;
	const double Y0 = OceanKey.Y * OceanNearCellCm;
	FString Probes;
	std::int32_t MinHeight = MAX_int32;
	for (int32 IY = 0; IY < 5; ++IY)
	{
		for (int32 IX = 0; IX < 5; ++IX)
		{
			const double X = X0 + (IX + 0.5) * OceanNearCellCm / 5.0;
			const double Y = Y0 + (IY + 0.5) * OceanNearCellCm / 5.0;
			const std::int32_t H = Terrain->SampleHeightCm(TileOf(X), TileOf(Y));
			MinHeight = FMath::Min(MinHeight, H);
			Probes += FString::Printf(TEXT("%d "), H);
		}
	}
	Out += FString::Printf(TEXT("| oceanBlock=(%d,%d) probeMin=%d bSea=%d probes=[%s]"), OceanKey.X,
	                       OceanKey.Y, MinHeight,
	                       MinHeight <= SeaLevelCm + SeaProbeSlackCm ? 1 : 0, *Probes);
	// flow accumulation at three scales around the point
	const int32 TileX = TileOf(Location.X);
	const int32 TileY = TileOf(Location.Y);
	std::int32_t MaxAccum = 0;
	for (int32 DY = -16; DY <= 16; DY += 4)
	{
		for (int32 DX = -16; DX <= 16; DX += 4)
		{
			MaxAccum = FMath::Max(MaxAccum, Terrain->GetFlowAccumulation(TileX + DX, TileY + DY));
		}
	}
	// 8 directions at 200 / 600 m: which way is the water? (camera yaw for the coast shot)
	{
		FString Ring;
		double BestLow = 1.0e9;
		int32 BestYaw = 0;
		for (int32 K = 0; K < 8; ++K)
		{
			const double Rad = K * UE_DOUBLE_PI / 4.0;
			const double DirX = FMath::Cos(Rad);
			const double DirY = FMath::Sin(Rad);
			std::int32_t Low = MAX_int32;
			for (const double Dist : {20000.0, 60000.0, 120000.0})
			{
				Low = FMath::Min(Low, static_cast<std::int32_t>(
				                          Terrain->SampleHeightCm(
				                              TileOf(Location.X + DirX * Dist),
				                              TileOf(Location.Y + DirY * Dist))));
			}
			if (Low < BestLow)
			{
				BestLow = Low;
				BestYaw = K * 45;
			}
			Ring += FString::Printf(TEXT("%d:%d "), K * 45, Low);
		}
		Out += FString::Printf(TEXT("| ring[min@200/600/1200m] yaw%d->lowest=%d [%s] "),
		                       BestYaw, static_cast<int32>(BestLow), *Ring);
	}
	const BiomeWeights Weights = Terrain->SampleBiomeWeights(TileX, TileY);
	const World::WorldGen::FErosionCacheStats Stats = Terrain->GetErosionCacheStats();
	Out += FString::Printf(
	    TEXT(" | flow@self=%d flow@max64m=%d | height=%dcm lakeW=%d oceanW=%d | erosion=%d "
	         "resident=%d/%d builds=%lld pending=%d blocking=%d"),
	    Terrain->GetFlowAccumulation(TileX, TileY), MaxAccum, SelfHeight, Weights[Biome::Lake],
	    Weights[Biome::Ocean], TerrainGenerator::IsErosionEnabled() ? 1 : 0, Stats.Resident,
	    Stats.Capacity, static_cast<long long>(Stats.Builds), Terrain->PendingErosionTiles(),
	    TerrainGenerator::IsErosionBlocking() ? 1 : 0);
	return Out;
}

uint64 UFactoryWaterSubsystem::HashBlock(EFactoryWaterKind Kind, const FIntPoint& Key)
{
	FFactoryWaterMeshData Data;
	if (!BuildMeshData(Kind, Key, FVector::ZeroVector, Data))
	{
		return 0;
	}
	uint64 Hash = 1469598103934665603ull;
	auto Mix = [&Hash](uint64 Value)
	{
		Hash ^= Value;
		Hash *= 1099511628211ull;
	};
	Mix(static_cast<uint64>(Data.Vertices.Num()));
	for (const FVector& V : Data.Vertices)
	{
		// 1 mm quantisation: the same vertex must produce the same integer
		Mix(static_cast<uint64>(static_cast<int64>(FMath::RoundToDouble(V.X * 10.0))));
		Mix(static_cast<uint64>(static_cast<int64>(FMath::RoundToDouble(V.Y * 10.0))));
		Mix(static_cast<uint64>(static_cast<int64>(FMath::RoundToDouble(V.Z * 10.0))));
	}
	return Hash;
}

// ===========================================================================
// world.water
// ===========================================================================
static FAutoConsoleCommandWithWorldAndArgs GWaterCommand(
    TEXT("world.water"),
    TEXT("world.water <enable|ocean|river|lake> <0|1> | stats | rebuild | radius <near> <far> <river>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        UFactoryWaterSubsystem* Water =
	            World != nullptr ? World->GetSubsystem<UFactoryWaterSubsystem>() : nullptr;
	        if (Water == nullptr)
	        {
		        UE_LOG(LogFactoryWater, Warning, TEXT("[E4WATER] no subsystem in this world"));
		        return;
	        }
	        const FString Op = Args.Num() > 0 ? Args[0].ToLower() : TEXT("stats");
	        const bool bOn = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : true;
	        if (Op == TEXT("stats"))
	        {
		        Water->LogStats();
	        }
	        else if (Op == TEXT("rebuild"))
	        {
		        Water->RequestRebuild();
		        UE_LOG(LogFactoryWater, Display, TEXT("[E4WATER] rebuild requested"));
	        }
	        else if (Op == TEXT("enable"))
	        {
		        Water->SetEnabled(bOn);
	        }
	        else if (Op == TEXT("ocean"))
	        {
		        Water->SetKindEnabled(EFactoryWaterKind::OceanNear, bOn);
		        Water->SetKindEnabled(EFactoryWaterKind::OceanFar, bOn);
	        }
	        else if (Op == TEXT("river"))
	        {
		        Water->SetKindEnabled(EFactoryWaterKind::River, bOn);
	        }
	        else if (Op == TEXT("lake"))
	        {
		        Water->SetKindEnabled(EFactoryWaterKind::Lake, bOn);
	        }
	        else if (Op == TEXT("radius"))
	        {
		        Water->OceanNearRadius =
		            Args.Num() > 1 ? FMath::Max(0, FCString::Atoi(*Args[1])) : Water->OceanNearRadius;
		        Water->OceanFarRadius =
		            Args.Num() > 2 ? FMath::Max(0, FCString::Atoi(*Args[2])) : Water->OceanFarRadius;
		        Water->RiverRadius =
		            Args.Num() > 3 ? FMath::Max(0, FCString::Atoi(*Args[3])) : Water->RiverRadius;
		        Water->RequestRebuild();
		        UE_LOG(LogFactoryWater, Display,
		               TEXT("[E4WATER] radii oceanNear=%d oceanFar=%d river=%d"),
		               Water->OceanNearRadius, Water->OceanFarRadius, Water->RiverRadius);
	        }
	        else
	        {
		        UE_LOG(LogFactoryWater, Warning,
		               TEXT("[E4WATER] usage: world.water <enable|ocean|river|lake> <0|1> | stats | "
		                    "rebuild | radius <near> <far> <river>"));
	        }
        }),
    ECVF_Cheat);
