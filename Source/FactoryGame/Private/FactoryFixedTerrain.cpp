// world - 固定大地图地形实现（方案 B）。设计说明见 FactoryFixedTerrain.h 顶部注释。
#include "FactoryFixedTerrain.h"

#include "FactoryWorldView.h"
#include "FactorySim/Core/World/ChunkCoord.h"
#include "SimSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Tasks/Task.h"

DEFINE_LOG_CATEGORY_STATIC(LogFactoryFixedTerrain, Log, All);

// ---------------------------------------------------------------------------
// CVar（全部默认可直接跑；0 = 回退旧流送）
// ---------------------------------------------------------------------------

static TAutoConsoleVariable<int32> CVarFixedMapEnabled(
    TEXT("world.terrain.fixedmap"),
    /*DefaultValue=*/1,   // turn 68: automated fixed map is now the default (Landscape path abandoned)
    TEXT("1 = fixed 8.064 km map baked at runtime (no rebase, no streaming window); 0 = legacy streaming (default, unchanged behaviour)."),
    ECVF_Default);

static TAutoConsoleVariable<int32> CVarFixedMapBlocks(
    TEXT("world.terrain.fixedmap.blocks"),
    /*DefaultValue=*/16,
    TEXT("Blocks per side (default 16 -> 16x16 = 256 blocks). Changing this rebuilds the whole map."),
    ECVF_Default);

static TAutoConsoleVariable<int32> CVarFixedMapBlockSize(
    TEXT("world.terrain.fixedmap.blocksize"),
    /*DefaultValue=*/50400,
    TEXT("Block edge in cm (default 50400 = 504 m = 504 one-meter tiles)."),
    ECVF_Default);

static TAutoConsoleVariable<int32> CVarFixedMapLod0(
    TEXT("world.terrain.fixedmap.lod0"),
    /*DefaultValue=*/4,
    TEXT("LOD0 step in meters (default 4 -> 126 quads per block). 504 is only divisible by 4/8/14."),
    ECVF_Default);

static TAutoConsoleVariable<int32> CVarFixedMapLod1(
    TEXT("world.terrain.fixedmap.lod1"),
    /*DefaultValue=*/8,
    TEXT("LOD1 step in meters (default 8 -> 63 quads per block)."),
    ECVF_Default);

static TAutoConsoleVariable<int32> CVarFixedMapLod2(
    TEXT("world.terrain.fixedmap.lod2"),
    /*DefaultValue=*/14,
    TEXT("LOD2 step in meters (default 14 -> 36 quads per block; closest divisor of 504 to 16)."),
    ECVF_Default);

static TAutoConsoleVariable<int32> CVarFixedMapRadius0(
    TEXT("world.terrain.fixedmap.radius0"),
    /*DefaultValue=*/1,
    TEXT("LOD0 Chebyshev radius in blocks (default 1 -> 3x3 blocks at LOD0, with collision)."),
    ECVF_Default);

static TAutoConsoleVariable<int32> CVarFixedMapRadius1(
    TEXT("world.terrain.fixedmap.radius1"),
    /*DefaultValue=*/4,
    TEXT("LOD1 Chebyshev radius in blocks (default 4); everything beyond uses LOD2."),
    ECVF_Default);

static TAutoConsoleVariable<int32> CVarFixedMapCache(
    TEXT("world.terrain.fixedmap.cache"),
    /*DefaultValue=*/1,
    TEXT("1 = cache block meshes under Saved/TerrainCache/ ; 0 = always rebuild."),
    ECVF_Default);

static TAutoConsoleVariable<float> CVarFixedMapBudgetMs(
    TEXT("world.terrain.fixedmap.budgetms"),
    /*DefaultValue=*/4.0f,
    TEXT("Per-frame game-thread budget for uploading terrain blocks (ms, default 4.0)."),
    ECVF_Default);

int32 GetTerrainFixedMapEnabled()
{
	return CVarFixedMapEnabled.GetValueOnGameThread();
}

/**
 * LOD 环锚点（`world.terrain.fixedmap.anchorfollow`，默认 1）。
 *
 * 1 = LOD 环跟随相机所在块（504 m 一跳）：玩家脚下恒有 radius0 的 3×3 高精块 + 复杂碰撞，
 *     这就是需求里的「按到相机距离切换」。
 * 0 = LOD 环钉死在地图中心块（tile (0,0) 所在块，16 块布局下是 (8,8)）：整张地图的 LOD 分布
 *     完全不随玩家变化，适合定点对拍 / 复现性验证；代价是玩家走出几个块后脚下没有碰撞。
 *
 * 两种取值都**不增删块、不做 rebase** —— 256 块从第一帧起恒定驻留，这条 cvar 只决定 LOD 环
 * 分给哪 9 / 81 / 256 块。写进 LOD 分布日志，A/B 时一眼能看出当前是哪一档。
 */
static TAutoConsoleVariable<int32> CVarFixedMapAnchorFollow(
    TEXT("world.terrain.fixedmap.anchorfollow"),
    /*DefaultValue=*/1,
    TEXT("1 = LOD rings follow the camera block (default); 0 = pin the LOD rings at the map centre block"),
    ECVF_Default);

/**
 * 距离可见性剔除（`world.terrain.fixedmap.radius`，单位米，默认 1000，0 = 关）。
 *
 * 为什么需要：256 块精模全开时 drawcalls ≈ 256 + 整图水体，帧时间比旧窗口流送高。
 * 只让相机 R 内的精块可见（SetVisibility(false) 掉外面的），LOD 仍按到锚点的距离切；
 * 视野尽头靠外圈粗 LOD 裙边（`world.terrain.fixedmap.skirt`）补，所以剔完不会「看到空世界」。
 */
static TAutoConsoleVariable<int32> CVarFixedMapViewRadius(
    TEXT("world.terrain.fixedmap.radius"),
    /*DefaultValue=*/1000,
    TEXT("Visible radius in metres around the camera for the fine blocks (0 = keep every block visible)"),
    ECVF_Default);

/**
 * 外圈粗 LOD（地平线裙边，`world.terrain.fixedmap.skirt`，默认 1）。
 *
 * 为什么需要：固定地图到 ±4.032 km 就没了，再往外什么都看不到，地平线会露出天穹下半球
 * 形成一条硬边深灰带。这里在精块之外铺一层 4032 m 的粗块（步长 56 m），铺到 ±(1+Rings)×4.032 km，
 * 让「地面 → 雾 → 天」是连续过渡的。粗块无碰撞、不可点选、不写缓存（几十毫秒重算得起）。
 */
static TAutoConsoleVariable<int32> CVarFixedMapSkirt(
    TEXT("world.terrain.fixedmap.skirt"),
    /*DefaultValue=*/1,
    TEXT("1 = build a coarse LOD skirt outside the 8.064 km map so the horizon has no hard edge; 0 = off"),
    ECVF_Default);

/** 裙边圈数：默认 1 → 4×4 粗格（4032 m/块，中间 2×2 由精块占着）→ 12 块，铺到 ±12.1 km；2 → 6×6 / 32 块 / ±16.1 km。 */
static TAutoConsoleVariable<int32> CVarFixedMapSkirtRings(
    TEXT("world.terrain.fixedmap.skirtrings"),
    /*DefaultValue=*/1,
    TEXT("Coarse skirt rings outside the fine map (1 = 4x4 coarse blocks of 4032 m, out to +-12.1 km; 2 = 6x6, +-16.1 km)"),
    ECVF_Default);

/** 裙边采样步长（米）：必须整除 4032，默认 112（每块 36×36 quads）。56 实测无锐化收益（turn 39：lap/gx/ridge 统计与 112 无差），只多 ~168k 三角形。 */
static TAutoConsoleVariable<int32> CVarFixedMapSkirtStep(
    TEXT("world.terrain.fixedmap.skirtstep"),
    /*DefaultValue=*/112,
    TEXT("Sample step in metres for the coarse skirt blocks (must divide 4032)"),
    ECVF_Default);

/**
 * 中景覆盖层（`world.terrain.fixedmap.cover`，默认 1）。
 *
 * 距离剔除把 radius 外的精块藏起来后，radius → 4.032 km 之间会出现一圈没有地形的空环
 * （以前靠雾遮蔽）。这里把裙边网格中心被挖掉的 2×2 粗块补回来：4032 m 一块，铺在精块
 * 下方 `coveroffset` cm，精块可见处被深度遮挡，精块被剔掉的地方由它接管 —— 中景是连续的
 * 低频地形而不是空环。4 块共 4 个 drawcall，步长 56 m 时 4×10.4k 三角形。
 */
static TAutoConsoleVariable<int32> CVarFixedMapCover(
    TEXT("world.terrain.fixedmap.cover"),
    /*DefaultValue=*/1,
    TEXT("1 = fill the 2x2 central coarse blocks under the fine map so the culled mid-ground ring is not empty"),
    ECVF_Default);

/** 覆盖层采样步长（米，默认 56，必须整除 4032）。 */
static TAutoConsoleVariable<int32> CVarFixedMapCoverStep(
    TEXT("world.terrain.fixedmap.coverstep"),
    /*DefaultValue=*/56,
    TEXT("Sample step in metres for the 4 central cover blocks (must divide 4032)"),
    ECVF_Default);

/** 覆盖层整体下移（cm，默认 -300）：精块四周有 4 m 裙边，-300 让接缝被裙边盖住。 */
static TAutoConsoleVariable<int32> CVarFixedMapCoverOffset(
    TEXT("world.terrain.fixedmap.coveroffset"),
    /*DefaultValue=*/-300,
    TEXT("Z offset in cm for the central cover blocks (negative = below the fine map)"),
    ECVF_Default);

namespace
{
/**
 * 缓存格式版本：改 BuildGrid 参数、顶点布局、或下面指纹里的 cvar 语义时 +1，旧缓存自动作废。
 * v2（turn 39）：指纹加入 TerrainGeneratorCodeVersion + sizeof(TerrainSettings)，v1 目录整体弃用。
 */
constexpr uint32 FixedMapCacheVersion = 2;

/** 缓存文件头 magic（4 字节，不写 '\0'）。 */
constexpr ANSICHAR FixedMapCacheMagic[4] = {'F', 'T', 'B', '1'};

/** 缓存里允许的最大顶点/三角形数（防损坏文件把内存撑爆；127²+裙边远小于这些值）。 */
constexpr int32 FixedMapMaxCachedVertices = 300000;
constexpr int32 FixedMapMaxCachedTriangles = 600000;

/** 一块同时在飞的 worker 任务上限：与 UFactoryTerrainMeshComponent 的流水线同量级。 */
int32 GetMaxInflightJobs()
{
	static const int32 Cached = FMath::Clamp(FPlatformMisc::NumberOfCoresIncludingHyperthreads() / 2, 1, 4);
	return Cached;
}

/** 整数 floor 除法（负坐标要向下取整，C++ 的 / 是向零截断）。 */
int32 FloorDivInt(int32 Value, int32 Divisor)
{
	if (Divisor <= 0)
	{
		return 0;
	}
	if (Value >= 0)
	{
		return Value / Divisor;
	}
	return -(((-Value) + Divisor - 1) / Divisor);
}

uint32 MixHash(uint32 Hash, uint32 Value)
{
	Hash ^= Value;
	Hash *= 16777619u; // FNV-1a 32
	return Hash;
}

/** 缓存目录：Saved/TerrainCache/seed_<Seed>/blocks_<N>/ —— 换 seed 或换块数天然隔离。 */
FString MakeCacheDir(uint32 Seed, int32 BlocksPerSide)
{
	const FString Root = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("TerrainCache"));
	return FPaths::Combine(Root, FString::Printf(TEXT("v%u"), FixedMapCacheVersion),
	                       FString::Printf(TEXT("gen%d"), static_cast<int32>(World::WorldGen::WorldGenVersion)),
	                       FString::Printf(TEXT("seed_%u"), Seed),
	                       FString::Printf(TEXT("blocks_%d"), BlocksPerSide));
}

/**
 * 把一块的网格数据写成二进制缓存。
 * 注意：这里跑在 worker 线程上（一块 ~1 MB，写盘 1–3 ms，放 GT 会直接吃掉一帧预算）。
 */
bool WriteBlockCache(const FString& Path, FFactoryTerrainMeshBuilder::FBuildParams Params,
                     uint32 Fingerprint, uint32 Seed, FFactoryTerrainMeshData& Data)
{
	if (Path.IsEmpty() || Data.Vertices.Num() == 0 || Data.Triangles.Num() == 0)
	{
		return false;
	}

	TArray<uint8> Bytes;
	FMemoryWriter Writer(Bytes, /*bIsPersistent=*/true);
	ANSICHAR Magic[4] = {'F', 'T', 'B', '1'};
	Writer.Serialize(Magic, 4);

	uint32 CacheVersion = FixedMapCacheVersion;
	uint32 GenVersion = static_cast<uint32>(World::WorldGen::WorldGenVersion);
	Writer << CacheVersion << GenVersion << Fingerprint << Seed;
	Writer << Params.StartTileX << Params.StartTileY << Params.SizeTiles << Params.SizeTilesY;
	Writer << Params.StepTiles;
	Writer << Params.Subdiv;
	Writer << Params.bCatmullRom << Params.bClampRisers << Params.bRiserLod;

	int32 VertexCount = Data.Vertices.Num();
	int32 TriangleCount = Data.Triangles.Num();
	Writer << VertexCount << TriangleCount;

	// 逐元素写：TArray 的 operator<< 会把元素当 const 传下去，而 FVector/FVector2D 的
	// FArchive operator<< 只接非 const 引用（引擎里没有 const 重载），直接把 TArray 交给
	// Writer 会编译失败（C2679）。这里用局部非 const 拷贝，读写两端口径一致。
	for (const FVector& Vertex : Data.Vertices)
	{
		FVector Copy = Vertex;
		Writer << Copy;
	}
	for (int32 Index : Data.Triangles)
	{
		int32 Copy = Index;
		Writer << Copy;
	}
	for (const FVector& Normal : Data.Normals)
	{
		FVector Copy = Normal;
		Writer << Copy;
	}
	for (const FVector2D& UV : Data.UV0)
	{
		FVector2D Copy = UV;
		Writer << Copy;
	}
	for (const FLinearColor& Color : Data.VertexColors)
	{
		FLinearColor Copy = Color;
		Writer << Copy;
	}
	// FProcMeshTangent 没有稳定的序列化保证（引擎里改过一次），手工写两个字段最稳。
	int32 TangentCount = Data.Tangents.Num();
	Writer << TangentCount;
	for (const FProcMeshTangent& Tangent : Data.Tangents)
	{
		// 同上：operator<< 只接非 const 引用，const 迭代变量必须拷一份。
		FVector TangentX = Tangent.TangentX;
		bool bFlipTangentY = Tangent.bFlipTangentY;
		Writer << TangentX << bFlipTangentY;
	}

	if (Writer.IsError())
	{
		return false;
	}

	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), /*Tree=*/true);
	return FFileHelper::SaveArrayToFile(Bytes, *Path);
}

/** 读缓存；任何一项对不上（magic/版本/指纹/起点/步长/计数）都返回 false → 调用方直接重算。 */
bool ReadBlockCache(const FString& Path, const FFactoryTerrainMeshBuilder::FBuildParams& Params,
                    uint32 Fingerprint, FFactoryTerrainMeshData& Out)
{
	if (Path.IsEmpty() || !FPaths::FileExists(Path))
	{
		return false;
	}
	TArray<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *Path) || Bytes.Num() < 64)
	{
		return false;
	}

	FMemoryReader Reader(Bytes, /*bIsPersistent=*/true);
	ANSICHAR Magic[4] = {0, 0, 0, 0};
	Reader.Serialize(Magic, 4);
	if (FMemory::Memcmp(Magic, FixedMapCacheMagic, 4) != 0)
	{
		return false;
	}

	uint32 CacheVersion = 0;
	uint32 GenVersion = 0;
	uint32 StoredFingerprint = 0;
	uint32 Seed = 0;
	int32 StartTileX = 0;
	int32 StartTileY = 0;
	int32 SizeTiles = 0;
	int32 SizeTilesY = 0;
	int32 StepTiles = 0;
	int32 Subdiv = 0;
	bool bCatmullRom = false;
	bool bClampRisers = false;
	bool bRiserLod = false;
	int32 VertexCount = 0;
	int32 TriangleCount = 0;
	Reader << CacheVersion << GenVersion << StoredFingerprint << Seed;
	Reader << StartTileX << StartTileY << SizeTiles << SizeTilesY << StepTiles << Subdiv;
	Reader << bCatmullRom << bClampRisers << bRiserLod;
	Reader << VertexCount << TriangleCount;
	if (Reader.IsError())
	{
		return false;
	}

	// 逐项校验：版本 / 世界生成版本 / 参数指纹 / 几何范围。
	if (CacheVersion != FixedMapCacheVersion || GenVersion != static_cast<uint32>(World::WorldGen::WorldGenVersion) ||
	    StoredFingerprint != Fingerprint)
	{
		return false;
	}
	if (StartTileX != Params.StartTileX || StartTileY != Params.StartTileY ||
	    SizeTiles != Params.SizeTiles || SizeTilesY != Params.SizeTilesY ||
	    StepTiles != Params.StepTiles || Subdiv != Params.Subdiv)
	{
		return false;
	}
	if (VertexCount <= 0 || VertexCount > FixedMapMaxCachedVertices || TriangleCount <= 0 ||
	    TriangleCount > FixedMapMaxCachedTriangles)
	{
		return false;
	}

	Out.Reset();
	Out.Vertices.SetNumUninitialized(VertexCount);
	Out.Triangles.SetNumUninitialized(TriangleCount);
	// 逐元素读（与写端口径一致，原因见 WriteBlockCache）。
	for (FVector& Vertex : Out.Vertices)
	{
		FVector Value;
		Reader << Value;
		Vertex = Value;
	}
	for (int32& Index : Out.Triangles)
	{
		int32 Value = 0;
		Reader << Value;
		Index = Value;
	}
	Out.Normals.SetNumUninitialized(VertexCount);
	for (FVector& Normal : Out.Normals)
	{
		FVector Value;
		Reader << Value;
		Normal = Value;
	}
	Out.UV0.SetNumUninitialized(VertexCount);
	for (FVector2D& UV : Out.UV0)
	{
		FVector2D Value;
		Reader << Value;
		UV = Value;
	}
	Out.VertexColors.SetNumUninitialized(VertexCount);
	for (FLinearColor& Color : Out.VertexColors)
	{
		FLinearColor Value;
		Reader << Value;
		Color = Value;
	}
	int32 TangentCount = 0;
	Reader << TangentCount;
	if (Reader.IsError() || TangentCount < 0 || TangentCount > FixedMapMaxCachedVertices)
	{
		Out.Reset();
		return false;
	}
	Out.Tangents.SetNumUninitialized(TangentCount);
	for (int32 Index = 0; Index < TangentCount; ++Index)
	{
		Reader << Out.Tangents[Index].TangentX << Out.Tangents[Index].bFlipTangentY;
	}
	if (Reader.IsError() || Out.Normals.Num() != VertexCount || Out.UV0.Num() != VertexCount ||
	    Out.VertexColors.Num() != VertexCount || Out.Tangents.Num() != VertexCount)
	{
		// 缓冲区被截断/损坏：清干净当作 miss（绝不能让半个网格进渲染）。
		Out.Reset();
		return false;
	}
	return true;
}

/** 从世界里找到固定地图组件（控制台命令用）。 */
UFactoryFixedMapTerrain* FindFixedTerrain(UWorld* World)
{
	if (World == nullptr)
	{
		return nullptr;
	}
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		return It->GetFixedTerrainComponent();
	}
	return nullptr;
}

/** 玩家当前地块坐标（命令用；没有玩家就用地图中心）。 */
void GetViewerTile(UWorld* World, int32& OutTileX, int32& OutTileY)
{
	OutTileX = 0;
	OutTileY = 0;
	if (World == nullptr)
	{
		return;
	}
	const APlayerController* PC = World->GetFirstPlayerController();
	const APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn != nullptr)
	{
		const FVector Location = Pawn->GetActorLocation();
		OutTileX = FMath::FloorToInt(Location.X / static_cast<float>(World::Game::TileSizeCm));
		OutTileY = FMath::FloorToInt(Location.Y / static_cast<float>(World::Game::TileSizeCm));
	}
}

void HandleFixedStats(const TArray<FString>& Args, UWorld* World)
{
	(void)Args;
	UFactoryFixedMapTerrain* Fixed = FindFixedTerrain(World);
	if (Fixed == nullptr)
	{
		UE_LOG(LogFactoryFixedTerrain, Warning, TEXT("[S45][FIXEDMAP] stats: world view / fixed terrain not found"));
		return;
	}
	Fixed->LogStats();
}

void HandleFixedRebuild(const TArray<FString>& Args, UWorld* World)
{
	(void)Args;
	UFactoryFixedMapTerrain* Fixed = FindFixedTerrain(World);
	USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
	if (Fixed == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogFactoryFixedTerrain, Warning,
		       TEXT("[S45][FIXEDMAP] rebuild: fixed terrain / sim runtime not ready"));
		return;
	}
	int32 TileX = 0;
	int32 TileY = 0;
	GetViewerTile(World, TileX, TileY);
	Fixed->InvalidateAll();
	Fixed->Update(Sim->GetRuntime().GetTerrain(), TileX, TileY, /*bImmediate=*/true);
	UE_LOG(LogFactoryFixedTerrain, Display,
	       TEXT("[S45][FIXEDMAP] rebuild: invalidated + requeued %d blocks around tile (%d,%d)"),
	       Fixed->GetBlockCount(), TileX, TileY);
}

void HandleFixedFlush(const TArray<FString>& Args, UWorld* World)
{
	(void)Args;
	UFactoryFixedMapTerrain* Fixed = FindFixedTerrain(World);
	if (Fixed == nullptr)
	{
		UE_LOG(LogFactoryFixedTerrain, Warning, TEXT("[S45][FIXEDMAP] flush: fixed terrain not found"));
		return;
	}
	const int64 Bytes = Fixed->ClearCache();
	Fixed->InvalidateAll();
	UE_LOG(LogFactoryFixedTerrain, Display, TEXT("[S45][FIXEDMAP] flush: removed %.1f KB of cache"),
	       static_cast<double>(Bytes) / 1024.0);
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GFixedMapStatsCommand(
    TEXT("world.terrain.fixedmap.stats"),
    TEXT("Print fixed-map terrain stats (blocks / built / triangles / cache / build ms / queue)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleFixedStats));

static FAutoConsoleCommandWithWorldAndArgs GFixedMapRebuildCommand(
    TEXT("world.terrain.fixedmap.rebuild"),
    TEXT("Invalidate and rebuild the fixed-map terrain (non-blocking; uploads still use the budget)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleFixedRebuild));

static FAutoConsoleCommandWithWorldAndArgs GFixedMapFlushCommand(
    TEXT("world.terrain.fixedmap.flush"),
    TEXT("Delete the Saved/TerrainCache folder of the current seed and rebuild."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleFixedFlush));

// ---------------------------------------------------------------------------
// UFactoryFixedMapTerrain
// ---------------------------------------------------------------------------

UFactoryFixedMapTerrain::UFactoryFixedMapTerrain()
{
	PrimaryComponentTick.bCanEverTick = false;
	// 子组件是运行时 NewObject 出来的 ProceduralMesh，父级必须是 Movable（Static 父级挂动态子组件会告警）。
	SetMobility(EComponentMobility::Movable);
	bAutoActivate = false;
}

// ---- 初始化 / 设置 ---------------------------------------------------------

void UFactoryFixedMapTerrain::Initialize(AActor* Owner, UMaterialInterface* Material)
{
	OwnerActor = Owner != nullptr ? Owner : GetOwner();
	EnsureInitialized();
	if (Material != nullptr)
	{
		SetTerrainMaterial(Material);
	}
	UE_LOG(LogFactoryFixedTerrain, Display,
	       TEXT("[S45][FIXEDMAP] init: %dx%d blocks x %d m = %.3f km per side, lod %d/%d/%d m "
	            "(%d/%d/%d quads per block), cache=%d, anchorfollow=%d"),
	       BlocksPerSide, BlocksPerSide, BlockTiles, (BlocksPerSide * BlockTiles) / 1000.0, LodSteps[0],
	       LodSteps[1], LodSteps[2], BlockTiles / LodSteps[0], BlockTiles / LodSteps[1], BlockTiles / LodSteps[2],
	       bCacheEnabled ? 1 : 0, CVarFixedMapAnchorFollow.GetValueOnGameThread());
}

void UFactoryFixedMapTerrain::SetTerrainMaterial(UMaterialInterface* Material)
{
	TerrainMaterial = Material;
	if (Material == nullptr)
	{
		return;
	}
	for (const TObjectPtr<UFactoryTerrainChunkMesh>& Mesh : BlockMeshes)
	{
		if (Mesh != nullptr)
		{
			Mesh->SetMaterial(0, Material);
		}
	}
}

void UFactoryFixedMapTerrain::EnsureInitialized()
{
	if (bInitialized)
	{
		return;
	}
	bInitialized = true;
	ReadSettings();
	RebuildStateTables();
}

bool UFactoryFixedMapTerrain::ReadSettings()
{
	// CVar 只在这里读一次（缓存进字段），避免每帧每块都走 IConsoleManager。
	const int32 NewBlocks = FMath::Clamp(CVarFixedMapBlocks.GetValueOnGameThread(), 1, 64);
	const int32 NewBlockCm = FMath::Clamp(CVarFixedMapBlockSize.GetValueOnGameThread(), 100, 200000);
	const int32 NewBlockTiles = FMath::Max(1, NewBlockCm / World::Game::TileSizeCm);
	const int32 NewRadius0 = FMath::Max(0, CVarFixedMapRadius0.GetValueOnGameThread());
	const int32 NewRadius1 = FMath::Max(NewRadius0, CVarFixedMapRadius1.GetValueOnGameThread());

	// 步长必须整除块边长（否则 BuildGrid 的整数除法会在块边留一格缝），越界直接夹回。
	auto MakeStep = [NewBlockTiles](int32 Wanted)
	{
		const int32 Step = FMath::Clamp(Wanted, 1, 128);
		if (NewBlockTiles % Step == 0)
		{
			return Step;
		}
		// 退化到「最接近且能整除」的步长（正常配置不会走到这里，除非有人乱改 cvar）。
		int32 Best = 1;
		for (int32 Candidate = 1; Candidate <= FMath::Min(NewBlockTiles, 128); ++Candidate)
		{
			if (NewBlockTiles % Candidate == 0 && FMath::Abs(Candidate - Step) < FMath::Abs(Best - Step))
			{
				Best = Candidate;
			}
		}
		return Best;
	};

	const int32 NewLod0 = MakeStep(CVarFixedMapLod0.GetValueOnGameThread());
	const int32 NewLod1 = MakeStep(CVarFixedMapLod1.GetValueOnGameThread());
	const int32 NewLod2 = MakeStep(CVarFixedMapLod2.GetValueOnGameThread());

	bool bLayoutChanged = (NewBlocks != BlocksPerSide) || (NewBlockTiles != BlockTiles);
	BlocksPerSide = NewBlocks;
	BlockTiles = NewBlockTiles;
	HalfTiles = (BlocksPerSide * BlockTiles) / 2; // 偶数块 → 地图以原点为中心，±(Blocks*BlockTiles/2) m
	LodSteps[0] = NewLod0;
	LodSteps[1] = NewLod1;
	LodSteps[2] = NewLod2;
	Radius0 = NewRadius0;
	Radius1 = NewRadius1;
	PumpBudgetMs = FMath::Clamp(CVarFixedMapBudgetMs.GetValueOnGameThread(), 0.25f, 64.0f);
	bCacheEnabled = CVarFixedMapCache.GetValueOnGameThread() != 0;

	// 距离剔除半径（米 → cm）：只决定可见性，不参与 LOD / 生成，改它不需要重建任何网格。
	ViewRadiusCm = FMath::Max(0, CVarFixedMapViewRadius.GetValueOnGameThread()) * 100;

	// 外圈粗 LOD：参数变了要重铺（很便宜：60 块 × ~1 ms），所以直接并进 bLayoutChanged。
	const int32 NewSkirtRings = FMath::Clamp(CVarFixedMapSkirtRings.GetValueOnGameThread(), 1, 8);
	const bool bNewSkirtEnabled = CVarFixedMapSkirt.GetValueOnGameThread() != 0;
	if (bNewSkirtEnabled != bSkirtEnabled || NewSkirtRings != SkirtRings)
	{
		bLayoutChanged = true;
	}
	bSkirtEnabled = bNewSkirtEnabled;
	SkirtRings = NewSkirtRings;
	SkirtGrid = 2 + 2 * SkirtRings;
	// 粗块边长 = 精图半边长（4032 m）：中间 2×2 粗块正好等于整张精图，所以可以挖掉不留重叠。
	SkirtTiles = FMath::Max(1, HalfTiles);
	SkirtOriginTile = -(SkirtGrid * SkirtTiles) / 2;
	{
		const int32 WantedStep = FMath::Clamp(CVarFixedMapSkirtStep.GetValueOnGameThread(), 4, 512);
		int32 Best = 1;
		for (int32 Candidate = 1; Candidate <= FMath::Min(SkirtTiles, 512); ++Candidate)
		{
			if (SkirtTiles % Candidate == 0 &&
			    FMath::Abs(Candidate - WantedStep) < FMath::Abs(Best - WantedStep))
			{
				Best = Candidate;
			}
		}
		SkirtStepTiles = Best;
	}


	// 中景覆盖层：4 块，几毫秒重铺；参数变化并进 bLayoutChanged 一起重建。
	const bool NewCoverEnabled = CVarFixedMapCover.GetValueOnGameThread() != 0;
	const int32 NewCoverOffsetCm = FMath::Clamp(CVarFixedMapCoverOffset.GetValueOnGameThread(), -5000, 5000);
	if (NewCoverEnabled != bCoverEnabled || NewCoverOffsetCm != CoverOffsetCm)
	{
		bLayoutChanged = true;
	}
	bCoverEnabled = NewCoverEnabled;
	CoverOffsetCm = NewCoverOffsetCm;
	{
		const int32 WantedStep = FMath::Clamp(CVarFixedMapCoverStep.GetValueOnGameThread(), 4, 512);
		int32 Best = 1;
		for (int32 Candidate = 1; Candidate <= FMath::Min(SkirtTiles, 512); ++Candidate)
		{
			if (SkirtTiles % Candidate == 0 &&
			    FMath::Abs(Candidate - WantedStep) < FMath::Abs(Best - WantedStep))
			{
				Best = Candidate;
			}
		}
		if (Best != CoverStepTiles)
		{
			CoverStepTiles = Best;
			bLayoutChanged = true;
		}
	}

	bSettingsDirty = false;
	return bLayoutChanged;
}

void UFactoryFixedMapTerrain::ResolveSettings()
{
	if (!bInitialized)
	{
		EnsureInitialized();
		return;
	}
	if (ReadSettings())
	{
		RebuildStateTables();
	}
}

void UFactoryFixedMapTerrain::RebuildStateTables()
{
	for (TObjectPtr<UFactoryTerrainChunkMesh>& Mesh : BlockMeshes)
	{
		if (Mesh != nullptr)
		{
			Mesh->ClearAllMeshSections();
			Mesh->DestroyComponent();
		}
	}
	BlockMeshes.Reset();
	Blocks.Reset();
	Pending.Reset();
	// 在飞任务不 join：它们持有自己的 TSharedPtr，跑完自然释放；Generation 对不上就不会被 upload。
	Jobs.Reset();
	++LayoutGeneration;

	const int32 Total = BlocksPerSide * BlocksPerSide;
	Blocks.SetNum(Total);
	BlockMeshes.SetNum(Total);
	for (int32 Index = 0; Index < Total; ++Index)
	{
		Blocks[Index].BlockX = Index % BlocksPerSide;
		Blocks[Index].BlockY = Index / BlocksPerSide;
	}
	// 外圈粗 LOD 跟布局一起重建（网格清空，等 Pump 按预算重铺）。
	RebuildSkirtTables();
	bPrimed = false;
	// -1 保证下一次 WantsRestream 一定认为「锚点变了」→ 立刻重排一遍。
	AnchorBlockX = -1;
	AnchorBlockY = -1;
}

void UFactoryFixedMapTerrain::InvalidateAll()
{
	for (FFactoryFixedBlockState& State : Blocks)
	{
		State.Step = 0;
		State.Triangles = 0;
		State.bCollision = false;
		State.bQueued = false;
	}
	for (const TObjectPtr<UFactoryTerrainChunkMesh>& Mesh : BlockMeshes)
	{
		if (Mesh != nullptr)
		{
			Mesh->ClearAllMeshSections();
			Mesh->SetVisibility(false, true);
		}
	}
	Pending.Reset();
	Jobs.Reset();
	++LayoutGeneration;
	bPrimed = false;
	AnchorBlockX = -1;
	AnchorBlockY = -1;
}

// ---- 坐标 / LOD -----------------------------------------------------------

int32 UFactoryFixedMapTerrain::ClampBlock(int32 Index) const
{
	return FMath::Clamp(Index, 0, FMath::Max(0, BlocksPerSide - 1));
}

int32 UFactoryFixedMapTerrain::BlockIndexOfTile(int32 TileX) const
{
	// 地图以原点为中心：先平移到「左下角为 0」，再按块边长取整（负数必须 floor）。
	return ClampBlock(FloorDivInt(TileX + HalfTiles, BlockTiles));
}

int32 UFactoryFixedMapTerrain::GetLodStep(int32 Level) const
{
	return LodSteps[FMath::Clamp(Level, 0, 2)];
}

int32 UFactoryFixedMapTerrain::WantedStepForBlock(int32 BlockX, int32 BlockY) const
{
	// Chebyshev 半径：方块状的 LOD 环（与旧 TerrainMesh 的碰撞半径语义一致，玩家转向时刻度不跳）。
	const int32 Distance = FMath::Max(FMath::Abs(BlockX - AnchorBlockX), FMath::Abs(BlockY - AnchorBlockY));
	if (Distance <= Radius0)
	{
		return LodSteps[0];
	}
	if (Distance <= Radius1)
	{
		return LodSteps[1];
	}
	return LodSteps[2];
}

bool UFactoryFixedMapTerrain::WantedCollisionForBlock(int32 BlockX, int32 BlockY) const
{
	// 只有玩家脚下 radius0 的块开复杂碰撞：504 m 的 trimesh 每块 3 万多三角形，全开会把
	// Chaos 的 broadphase 撑爆；远处玩家也踩不到。
	const int32 Distance = FMath::Max(FMath::Abs(BlockX - AnchorBlockX), FMath::Abs(BlockY - AnchorBlockY));
	return Distance <= Radius0;
}

// ---- 更新 / 流水线 ---------------------------------------------------------

bool UFactoryFixedMapTerrain::WantsRestream(int32 CenterTileX, int32 CenterTileY, bool& bOutImmediate)
{
	bOutImmediate = false;
	if (GetTerrainFixedMapEnabled() == 0)
	{
		return false;
	}
	ResolveSettings();
	if (!bPrimed)
	{
		// 首帧：整张地图都还没有地面，一次性入队（upload 仍按预算，不会卡住加载）。
		bOutImmediate = true;
		return true;
	}
	const int32 NewAnchorX = BlockIndexOfTile(CenterTileX);
	const int32 NewAnchorY = BlockIndexOfTile(CenterTileY);
	return NewAnchorX != AnchorBlockX || NewAnchorY != AnchorBlockY;
}

void UFactoryFixedMapTerrain::Update(const World::WorldGen::TerrainGenerator& Terrain, int32 CenterTileX,
                                     int32 CenterTileY, bool bImmediate)
{
	if (GetTerrainFixedMapEnabled() == 0)
	{
		return;
	}
	ResolveSettings();

	// 换 seed（读档/重开世界）→ 旧网格与缓存全部作废。
	if (CachedSeed != Terrain.GetSeed())
	{
		CachedSeed = Terrain.GetSeed();
		InvalidateAll();
		// 缓存目录路径只在这里打一次（每块都打会把日志刷爆；路径本身含 v/gen/seed/blocks 四段）。
		UE_LOG(LogFactoryFixedTerrain, Display,
		       TEXT("[S45][FIXEDMAP] cache: seed=%u dir=%s format=v%u"),
		       CachedSeed, *MakeCacheDir(CachedSeed, BlocksPerSide), FixedMapCacheVersion);
	}

	// 锚点：默认跟随相机所在块（504 m 一跳）；`world.terrain.fixedmap.anchorfollow 0` 时钉死在地图
	// 中心块（tile (0,0) 所在块）。两种取值都不增删块、不做 rebase —— 只决定 LOD 环分给哪些块。
	const int32 PrevAnchorX = AnchorBlockX;
	const int32 PrevAnchorY = AnchorBlockY;
	if (CVarFixedMapAnchorFollow.GetValueOnGameThread() != 0)
	{
		AnchorBlockX = BlockIndexOfTile(CenterTileX);
		AnchorBlockY = BlockIndexOfTile(CenterTileY);
	}
	else
	{
		AnchorBlockX = BlockIndexOfTile(0);
		AnchorBlockY = BlockIndexOfTile(0);
	}
	bPrimed = true;

	if (PrevAnchorX != AnchorBlockX || PrevAnchorY != AnchorBlockY)
	{
		UE_LOG(LogFactoryFixedTerrain, Display,
		       TEXT("[S45][FIXEDMAP] anchor block=(%d,%d) follow=%d radius0=%d radius1=%d"),
		       AnchorBlockX, AnchorBlockY, CVarFixedMapAnchorFollow.GetValueOnGameThread(), Radius0, Radius1);
	}

	RecomputeWanted();
	SortPending();

	if (bImmediate)
	{
		// 不阻塞其余块：把在飞名额打满 + 忽略预算把已完成的全部 upload（其余交给 Tick 的 Pump）；
		// 但「有碰撞的 3×3」必须当场建完，否则玩家会落到没有碰撞的空地上（沿用旧 StreamWindow
		// 在 bImmediate 时同步建近景的取舍，代价是首帧/瞬移那一帧多花几十毫秒）。
		Pump(Terrain, 1.0e9);
		BuildNow(Terrain);
	}
}

void UFactoryFixedMapTerrain::RecomputeWanted()
{
	for (int32 Index = 0; Index < Blocks.Num(); ++Index)
	{
		FFactoryFixedBlockState& State = Blocks[Index];
		State.WantedStep = WantedStepForBlock(State.BlockX, State.BlockY);
		State.bWantedCollision = WantedCollisionForBlock(State.BlockX, State.BlockY);
		const bool bNeeds = State.Step != State.WantedStep || State.bCollision != State.bWantedCollision;
		if (bNeeds && !State.bQueued)
		{
			State.bQueued = true;
			Pending.Add(Index);
		}
	}
}

void UFactoryFixedMapTerrain::SortPending()
{
	// 先建玩家脚下的块：中心那一批没地面会直接看到「空地图 + 掉出世界」。
	const int32 AnchorX = AnchorBlockX;
	const int32 AnchorY = AnchorBlockY;
	Pending.Sort([this, AnchorX, AnchorY](int32 Left, int32 Right)
	{
		const FFactoryFixedBlockState& A = Blocks[Left];
		const FFactoryFixedBlockState& B = Blocks[Right];
		const int32 DistA = FMath::Max(FMath::Abs(A.BlockX - AnchorX), FMath::Abs(A.BlockY - AnchorY));
		const int32 DistB = FMath::Max(FMath::Abs(B.BlockX - AnchorX), FMath::Abs(B.BlockY - AnchorY));
		return DistA < DistB;
	});
}

FFactoryTerrainMeshBuilder::FBuildParams UFactoryFixedMapTerrain::MakeParams(
    const FFactoryFixedBlockState& State, int32 Step, int32& OutStartTileX, int32& OutStartTileY) const
{
	FFactoryTerrainMeshBuilder::FBuildParams Params;
	OutStartTileX = State.BlockX * BlockTiles - HalfTiles;
	OutStartTileY = State.BlockY * BlockTiles - HalfTiles;
	Params.StartTileX = OutStartTileX;
	Params.StartTileY = OutStartTileY;
	Params.SizeTiles = BlockTiles;
	Params.SizeTilesY = BlockTiles;
	Params.StepTiles = Step;
	Params.Subdiv = 1;
	Params.bCatmullRom = true;
	Params.ZOffsetCm = 0.0f;
	// 与旧近景区块同一套表现层平滑（S24：sigma 0.8 m）；`world.terrain.sigma` 仍可在 BuildGrid
	// 内部覆盖，指纹里也带了它，改完缓存自动作废。
	Params.SmoothingSigmaMeters = 0.8f;
	// 四边全加裙边：块与块、LOD 与 LOD 之间的离散高度差（cm～m 级）会被竖直裙边封住，
	// 否则从远处看能看到一圈「透光缝」。400 cm 足够盖住 14 m 步长的最大偏差。
	Params.SkirtSides = static_cast<int32>(ETerrainSkirtSide::All);
	Params.SkirtDepthCm = 400.0f;
	Params.bClampRisers = true;
	// 固定 LOD：不许 BuildGrid 自己再按立面降密（那会让同一块在相邻帧反复换步长）。
	Params.bRiserLod = false;
	return Params;
}

FString UFactoryFixedMapTerrain::MakeCachePath(int32 BlockX, int32 BlockY, int32 Step, uint32 Seed) const
{
	const FString Dir = MakeCacheDir(Seed, BlocksPerSide);
	// 文件名带块坐标 + WorldGenVersion + 缓存格式版本：换世界生成算法/格式时，旧文件即使还在目录里
	// 也不可能被误读（指纹还会二次校验；这里只是让「哪些缓存属于哪一版」在资源管理器里就能看出来）。
	return FPaths::Combine(
	    Dir, FString::Printf(TEXT("block_%d_%d_lod%d_gen%d_v%u.bin"), BlockX, BlockY, Step,
	                         static_cast<int32>(World::WorldGen::WorldGenVersion), FixedMapCacheVersion));
}

uint32 UFactoryFixedMapTerrain::ComputeFingerprint(
    const FFactoryTerrainMeshBuilder::FBuildParams& Params) const
{
	uint32 Hash = 2166136261u;
	Hash = MixHash(Hash, FixedMapCacheVersion);
	Hash = MixHash(Hash, static_cast<uint32>(World::WorldGen::WorldGenVersion));
	// 生成器代码版本：改了 TerrainGenerator.cpp 却忘记 bump WorldGenVersion 时，靠这行把旧块
	// 判成 miss（重算并覆盖），绝不会把旧块喂给新流送。sizeof 是 TerrainSettings 的布局自动守卫。
	Hash = MixHash(Hash, World::WorldGen::TerrainGeneratorCodeVersion);
	Hash = MixHash(Hash, static_cast<uint32>(sizeof(World::WorldGen::TerrainSettings)));
	Hash = MixHash(Hash, static_cast<uint32>(Params.StartTileX));
	Hash = MixHash(Hash, static_cast<uint32>(Params.StartTileY));
	Hash = MixHash(Hash, static_cast<uint32>(Params.SizeTiles));
	Hash = MixHash(Hash, static_cast<uint32>(Params.SizeTilesY));
	Hash = MixHash(Hash, static_cast<uint32>(Params.StepTiles));
	Hash = MixHash(Hash, static_cast<uint32>(Params.Subdiv));
	Hash = MixHash(Hash, Params.bCatmullRom ? 1u : 0u);
	Hash = MixHash(Hash, Params.bClampRisers ? 1u : 0u);
	Hash = MixHash(Hash, Params.bRiserLod ? 1u : 0u);
	Hash = MixHash(Hash, static_cast<uint32>(FMath::RoundToInt(Params.ZOffsetCm * 100.0f) + 1000000));
	Hash = MixHash(Hash, static_cast<uint32>(FMath::RoundToInt(Params.SmoothingSigmaMeters * 100.0f)));
	Hash = MixHash(Hash, static_cast<uint32>(Params.SkirtSides));
	Hash = MixHash(Hash, static_cast<uint32>(FMath::RoundToInt(Params.SkirtDepthCm)));

	// 影响外观的 cvar：改了任何一个旧缓存都必须作废，否则「调了 cvar 地形没变」这种误报极难查。
	static const TCHAR* const Covariates[] = {
	    TEXT("world.terrain.noiseamp"),  TEXT("world.terrain.noisesmooth"), TEXT("world.terrain.detail"),
	    TEXT("world.terrain.sigma"),     TEXT("world.terrain.riserclamp"),  TEXT("world.terrain.riserlod")};
	for (const TCHAR* Name : Covariates)
	{
		if (const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			Hash = MixHash(Hash, static_cast<uint32>(GetTypeHash(Var->GetString())));
		}
	}
	return Hash;
}

void UFactoryFixedMapTerrain::StartJob(const World::WorldGen::TerrainGenerator& Terrain, int32 FlatIndex)
{
	if (!Blocks.IsValidIndex(FlatIndex))
	{
		return;
	}
	const FFactoryFixedBlockState& State = Blocks[FlatIndex];
	const int32 Step = FMath::Clamp(State.WantedStep, 1, BlockTiles);

	int32 StartTileX = 0;
	int32 StartTileY = 0;
	FFactoryTerrainMeshBuilder::FBuildParams Params = MakeParams(State, Step, StartTileX, StartTileY);

	TSharedRef<FFactoryFixedBlockJob> Job = MakeShared<FFactoryFixedBlockJob>();
	// 拷贝（TerrainGenerator 只含纯值 Settings，worker 拿到的是独立副本）—— 与
	// UFactoryTerrainMeshComponent::StartChunkJob 完全一致的做法：绝不把引用/指针带进 worker。
	Job->Terrain = Terrain;
	Job->Params = Params;
	Job->Data = MakeShared<FFactoryTerrainMeshData>();
	Job->FlatIndex = FlatIndex;
	Job->BlockX = State.BlockX;
	Job->BlockY = State.BlockY;
	Job->StepTiles = Step;
	Job->bCollision = State.bWantedCollision;
	Job->Generation = LayoutGeneration;
	Job->Seed = Terrain.GetSeed();
	Job->Fingerprint = ComputeFingerprint(Params);
	Job->bCacheEnabled = bCacheEnabled;
	if (bCacheEnabled)
	{
		Job->CachePath = MakeCachePath(State.BlockX, State.BlockY, Step, Job->Seed);
	}

	Jobs.Add(Job);

	// 用 UE::Tasks（与既有 StartChunkJob 一致）：没有 TFuture 生命周期/析构语义的坑，
	// 也不需要 GT 侧 join —— 完成与否只靠 bDone 原子量。
	UE::Tasks::Launch(
	    UE_SOURCE_LOCATION,
	    [Job]()
	    {
	        const double TaskStart = FPlatformTime::Seconds();
	        bool bHit = false;
	        // 文件存在 ≠ 能读：版本/指纹不匹配、截断、权限问题都会让 ReadBlockCache 返回 false。
	        // 这里只记下「曾经尝试读」，让 GT 侧能区分「真 miss」与「缓存坏了已降级重新生成」。
	        const bool bCacheFilePresent =
	            Job->bCacheEnabled && !Job->CachePath.IsEmpty() && FPaths::FileExists(Job->CachePath);
	        if (bCacheFilePresent)
	        {
	            const double CacheStart = FPlatformTime::Seconds();
	            bHit = ReadBlockCache(Job->CachePath, Job->Params, Job->Fingerprint, *Job->Data);
	            Job->CacheMs = (FPlatformTime::Seconds() - CacheStart) * 1000.0;
	        }
	        Job->bCacheFilePresent = bCacheFilePresent;
	        if (!bHit)
	        {
	            const double BuildStart = FPlatformTime::Seconds();
	            FFactoryTerrainMeshBuilder::BuildGrid(Job->Terrain, Job->Params, *Job->Data);
	            Job->BuildMs = (FPlatformTime::Seconds() - BuildStart) * 1000.0;
	            // 缓存写盘也放 worker：一块 ~1 MB，写盘 1–3 ms，放 GT 直接吃掉一帧预算。
	            if (Job->bCacheEnabled && !Job->CachePath.IsEmpty() && Job->Data->TriangleCount() > 0)
	            {
	                Job->bCacheWritten =
	                    WriteBlockCache(Job->CachePath, Job->Params, Job->Fingerprint, Job->Seed, *Job->Data);
	                Job->CacheMs = (FPlatformTime::Seconds() - TaskStart) * 1000.0 - Job->BuildMs;
	            }
	        }
	        Job->bCacheHit = bHit;
	        Job->bDone.store(1);
	    },
	    UE::Tasks::ETaskPriority::BackgroundNormal);
}

int32 UFactoryFixedMapTerrain::Pump(const World::WorldGen::TerrainGenerator& Terrain, double BudgetMs)
{
	if (!bInitialized || GetTerrainFixedMapEnabled() == 0)
	{
		return 0;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	const double Budget = BudgetMs >= 0.0 ? BudgetMs : PumpBudgetMs;
	const int32 MaxInflight = GetMaxInflightJobs();

	// 1) 先把在飞名额打满（worker 侧成本，不占 GT 预算）。
	while (Pending.Num() > 0 && Jobs.Num() < MaxInflight)
	{
		const int32 FlatIndex = Pending[0];
		Pending.RemoveAt(0);
		if (!Blocks.IsValidIndex(FlatIndex))
		{
			continue;
		}
		FFactoryFixedBlockState& State = Blocks[FlatIndex];
		// 排队期间目标可能又变了（玩家走了一块）→ 已经不缺这块就直接跳过，别白算。
		if (State.Step == State.WantedStep && State.bCollision == State.bWantedCollision)
		{
			State.bQueued = false;
			continue;
		}
		StartJob(Terrain, FlatIndex);
	}

	// 2) 在预算内把已完成的任务 upload 到 GT（CreateMeshSection 拷顶点 buffer 是真开销）。
	int32 Uploads = 0;
	for (int32 Index = Jobs.Num() - 1; Index >= 0; --Index)
	{
		const TSharedPtr<FFactoryFixedBlockJob> Job = Jobs[Index];
		if (!Job.IsValid() || Job->bDone.load() == 0)
		{
			continue;
		}
		UploadJob(Job);
		Jobs.RemoveAtSwap(Index);
		++Uploads;
		if ((FPlatformTime::Seconds() - StartSeconds) * 1000.0 >= Budget)
		{
			break;
		}
	}

	// 3) 刚才 upload 掉的空位再补一批，保持流水线不空转。
	while (Pending.Num() > 0 && Jobs.Num() < MaxInflight)
	{
		const int32 FlatIndex = Pending[0];
		Pending.RemoveAt(0);
		if (!Blocks.IsValidIndex(FlatIndex))
		{
			continue;
		}
		FFactoryFixedBlockState& State = Blocks[FlatIndex];
		if (State.Step == State.WantedStep && State.bCollision == State.bWantedCollision)
		{
			State.bQueued = false;
			continue;
		}
		StartJob(Terrain, FlatIndex);
	}

	// 4) 外圈粗 LOD：每帧最多铺 2 块（60 块 ≈ 半秒铺满），只在裙边开着时走。
	if (bSkirtEnabled && bInitialized && SkirtNextIndex < GetSkirtIndexCount())
	{
		PumpSkirt(Terrain, 2);
	}

	LastPumpMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	LastPumpUploads = Uploads;

	// 进度心跳：每 2 秒一行，用来判断「烘焙是否真的在推进」而不是只看 stats 的某一帧。
	// 日志成本可以忽略（一行 / 2 s），但能省掉反复起进程猜 built 数的时间。
	static double LastHeartbeatSeconds = 0.0;
	if (LastHeartbeatSeconds == 0.0 || FPlatformTime::Seconds() - LastHeartbeatSeconds >= 2.0)
	{
		LastHeartbeatSeconds = FPlatformTime::Seconds();
		UE_LOG(LogFactoryFixedTerrain, Display,
		       TEXT("[S45][FIXEDMAP] progress built=%d/%d pending=%d inflight=%d uploads_last=%d tris=%d "
		            "cache(hit=%d miss=%d fallback=%d writefail=%d) lod=%d/%d/%d collision=%d "
		            "build_last=%.1fms build_peak=%.1fms pump_last=%.2fms"),
		       GetBuiltCount(), GetBlockCount(), GetPendingCount(), GetInflightCount(), Uploads,
		       GetTriangleCount(), CacheHits, CacheMisses, CacheFallbacks, CacheWriteFailures,
		       GetLodCount(0), GetLodCount(1), GetLodCount(2), GetCollisionBlockCount(), LastBuildMs,
		       PeakBuildMs, LastPumpMs);
	}

	return Uploads;
}

UFactoryTerrainChunkMesh* UFactoryFixedMapTerrain::EnsureBlockMesh(int32 FlatIndex)
{
	if (!BlockMeshes.IsValidIndex(FlatIndex))
	{
		return nullptr;
	}
	if (BlockMeshes[FlatIndex] != nullptr)
	{
		return BlockMeshes[FlatIndex];
	}

	// 懒创建：只有真的要 upload 这一块时才建组件。开局就建 256 个 ProceduralMeshComponent
	// 会白白多 256 个 render state / 场景代理，而前几秒里真正有数据的只有中心那几块。
	AActor* Owner = OwnerActor.IsValid() ? OwnerActor.Get() : GetOwner();
	UFactoryTerrainChunkMesh* Mesh =
	    NewObject<UFactoryTerrainChunkMesh>(Owner != nullptr ? static_cast<UObject*>(Owner) : this);
	if (Mesh == nullptr)
	{
		return nullptr;
	}
	Mesh->SetupAttachment(this);
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->RegisterComponent();
	// BuildGrid 写出来的顶点就是世界厘米，所以组件 transform 必须保持 identity
	// （父链：AFactoryWorldView(原点) → SceneRoot(原点) → 本组件(原点)）。
	Mesh->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator, /*bSweep=*/false,
	                                     /*OutSweepHitResult=*/nullptr, ETeleportType::None);
	Mesh->SetVisibility(false, true);
	BlockMeshes[FlatIndex] = Mesh;
	return Mesh;
}

void UFactoryFixedMapTerrain::UploadJob(const TSharedPtr<FFactoryFixedBlockJob>& Job)
{
	if (!Job.IsValid())
	{
		return;
	}
	// 布局变过（换块数 / InvalidateAll）→ 这份数据已经没用了。
	if (Job->Generation != LayoutGeneration || !Blocks.IsValidIndex(Job->FlatIndex))
	{
		return;
	}
	FFactoryFixedBlockState& State = Blocks[Job->FlatIndex];
	UFactoryTerrainChunkMesh* Mesh = EnsureBlockMesh(Job->FlatIndex);
	if (Mesh == nullptr)
	{
		State.bQueued = false;
		return;
	}

	if (Job->bCacheHit)
	{
		++CacheHits;
	}
	else
	{
		++CacheMisses;
		// 缓存读写失败一律降级为「这次重新生成 + 下次再写」，绝不升级成错误：文件坏了就重建。
		if (Job->bCacheFilePresent)
		{
			++CacheFallbacks;
			if (CacheFallbacks == 1 && !Job->CachePath.IsEmpty())
			{
				UE_LOG(LogFactoryFixedTerrain, Warning,
				       TEXT("[S45][FIXEDMAP] cache: %s unreadable/stale -> regenerated"),
				       *FPaths::GetCleanFilename(Job->CachePath));
			}
		}
		if (Job->bCacheEnabled && !Job->bCacheWritten && Job->Data->TriangleCount() > 0)
		{
			++CacheWriteFailures;
			if (CacheWriteFailures == 1 && !Job->CachePath.IsEmpty())
			{
				UE_LOG(LogFactoryFixedTerrain, Warning,
				       TEXT("[S45][FIXEDMAP] cache: write failed for %s -> mesh kept, retry later"),
				       *FPaths::GetCleanFilename(Job->CachePath));
			}
		}
	}

	// BuildFromData 内部会 clear section + CreateMeshSection_LinearColor，并把自己设成不可见，
	// 所以这里必须补一次 SetVisibility(true)（既有 UploadChunkJob 同款）。
	Mesh->BuildFromData(*Job->Data, Job->bCollision);
	Mesh->SetVisibility(true, true);
	if (TerrainMaterial != nullptr)
	{
		Mesh->SetMaterial(0, TerrainMaterial);
	}

	State.Step = Job->StepTiles;
	State.bCollision = Job->bCollision;
	State.Triangles = Mesh->GetTriangleCount();
	State.bQueued = false;
	// 新上传的块默认是可见的，但可能已经超出剔除半径（远处补建的块）→ 立刻按当前相机位置裁决一次。
	ApplyBlockVisibility(Job->FlatIndex);

	LastBuildMs = Job->BuildMs;
	PeakBuildMs = FMath::Max(PeakBuildMs, Job->BuildMs);
	++UploadCount;

	// 自愈：任务起飞之后目标又变过（玩家走了一块 / 碰撞半径变了）→ 立刻重新排队，
	// 否则这块会永远停在旧 LOD 上（因为 RecomputeWanted 只在 Update 里跑）。
	if (State.Step != State.WantedStep || State.bCollision != State.bWantedCollision)
	{
		State.bQueued = true;
		Pending.Add(Job->FlatIndex);
		SortPending();
	}
}

// ---- 统计 -----------------------------------------------------------------

int32 UFactoryFixedMapTerrain::GetBuiltCount() const
{
	int32 Count = 0;
	for (const FFactoryFixedBlockState& State : Blocks)
	{
		if (State.Step != 0)
		{
			++Count;
		}
	}
	return Count;
}

int32 UFactoryFixedMapTerrain::GetTriangleCount() const
{
	int32 Count = 0;
	for (const FFactoryFixedBlockState& State : Blocks)
	{
		Count += State.Triangles;
	}
	return Count;
}

int32 UFactoryFixedMapTerrain::GetCollisionBlockCount() const
{
	int32 Count = 0;
	for (const FFactoryFixedBlockState& State : Blocks)
	{
		// Step != 0 = 这块已经有网格（没建过的块不可能有碰撞体）。
		if (State.bCollision && State.Step != 0)
		{
			++Count;
		}
	}
	return Count;
}

int32 UFactoryFixedMapTerrain::GetLodCount(int32 Level) const
{
	// 已建好的块里落在某一级 LOD 的数量：built=256 全在 LOD2 与全在 LOD0 是两种完全不同的状态，
	// 只报 built 总数看不出 LOD 分布（心跳 / stats 靠它做 A/B 与回归证据）。
	const int32 Step = GetLodStep(Level);
	int32 Count = 0;
	for (const FFactoryFixedBlockState& State : Blocks)
	{
		if (State.Step != 0 && State.Step == Step)
		{
			++Count;
		}
	}
	return Count;
}

void UFactoryFixedMapTerrain::BuildBlockImmediate(const World::WorldGen::TerrainGenerator& Terrain, int32 FlatIndex)
{
	if (!Blocks.IsValidIndex(FlatIndex))
	{
		return;
	}
	const FFactoryFixedBlockState& State = Blocks[FlatIndex];
	const int32 Step = FMath::Clamp(State.WantedStep, 1, BlockTiles);

	int32 StartTileX = 0;
	int32 StartTileY = 0;
	FFactoryTerrainMeshBuilder::FBuildParams Params = MakeParams(State, Step, StartTileX, StartTileY);

	TSharedRef<FFactoryFixedBlockJob> Job = MakeShared<FFactoryFixedBlockJob>();
	Job->Terrain = Terrain;
	Job->Params = Params;
	Job->Data = MakeShared<FFactoryTerrainMeshData>();
	Job->FlatIndex = FlatIndex;
	Job->BlockX = State.BlockX;
	Job->BlockY = State.BlockY;
	Job->StepTiles = Step;
	Job->bCollision = State.bWantedCollision;
	Job->Generation = LayoutGeneration;
	Job->Seed = Terrain.GetSeed();
	Job->Fingerprint = ComputeFingerprint(Params);
	Job->bCacheEnabled = bCacheEnabled;
	if (bCacheEnabled)
	{
		Job->CachePath = MakeCachePath(State.BlockX, State.BlockY, Step, Job->Seed);
	}

	// 与 worker 路径完全同序：先试缓存、没有再 BuildGrid、最后写缓存。
	bool bHit = false;
	// 与 worker 路径同样的记账：缓存文件在但读不出来 → 降级重新生成（并在 stats 里单独计数）。
	const bool bCacheFilePresent =
	    Job->bCacheEnabled && !Job->CachePath.IsEmpty() && FPaths::FileExists(Job->CachePath);
	if (bCacheFilePresent)
	{
		bHit = ReadBlockCache(Job->CachePath, Job->Params, Job->Fingerprint, *Job->Data);
	}
	Job->bCacheFilePresent = bCacheFilePresent;
	if (!bHit)
	{
		const double BuildStart = FPlatformTime::Seconds();
		FFactoryTerrainMeshBuilder::BuildGrid(Job->Terrain, Job->Params, *Job->Data);
		Job->BuildMs = (FPlatformTime::Seconds() - BuildStart) * 1000.0;
		if (Job->bCacheEnabled && !Job->CachePath.IsEmpty() && Job->Data->TriangleCount() > 0)
		{
			WriteBlockCache(Job->CachePath, Job->Params, Job->Fingerprint, Job->Seed, *Job->Data);
		}
	}
	Job->bCacheHit = bHit;
	Job->bDone.store(1);

	UploadJob(Job);
}

int32 UFactoryFixedMapTerrain::BuildNow(const World::WorldGen::TerrainGenerator& Terrain, double MaxWaitMs)
{
	if (!bPrimed)
	{
		return GetCollisionBlockCount();
	}

	const double StartSeconds = FPlatformTime::Seconds();
	int32 BuiltHere = 0;
	// 只等「半径0 的 3×3」：那 9 块是玩家会立刻踩上去的。其余 247 块交给 Tick 的预算慢慢建。
	// 这里直接在 GT 上建（不走 worker）：首帧时 Tick/Pump 还没开始调度，只排队的话 9 块要等
	// 好几秒才 upload，而自检/读档会在同一帧冻结世界 —— 必须「返回时就已经存在」。
	for (int32 Index = 0; Index < Blocks.Num(); ++Index)
	{
		FFactoryFixedBlockState& State = Blocks[Index];
		if (!State.bWantedCollision)
		{
			continue;
		}
		if (State.Step == State.WantedStep && State.bCollision != State.bWantedCollision)
		{
			// 网格已经有了，只是要补/去碰撞体：重建一次（同一步长，走缓存几乎零成本）。
			State.Step = 0;
		}
		if (State.Step == State.WantedStep && State.bCollision == State.bWantedCollision)
		{
			continue;
		}
		// 该块可能正在 worker 里算同一个目标（Step 还没回来），直接同步建会重复；先等它一帧。
		if (State.bQueued && State.Step == 0 && State.bCollision == State.bWantedCollision)
		{
			continue;
		}
		BuildBlockImmediate(Terrain, Index);
		++BuiltHere;

		if (MaxWaitMs > 0.0 && (FPlatformTime::Seconds() - StartSeconds) * 1000.0 > MaxWaitMs)
		{
			UE_LOG(LogFactoryFixedTerrain, Warning,
			       TEXT("[S45][FIXEDMAP] BuildNow hit the %.0f ms cap with %d/%d collision block(s) ready "),
			       MaxWaitMs, GetCollisionBlockCount(), (Radius0 * 2 + 1) * (Radius0 * 2 + 1));
			break;
		}
	}
	UE_LOG(LogFactoryFixedTerrain, Display,
	       TEXT("[S45][FIXEDMAP] BuildNow: built=%d collisionBlocks=%d elapsed=%.0f ms"), BuiltHere,
	       GetCollisionBlockCount(), (FPlatformTime::Seconds() - StartSeconds) * 1000.0);
	return GetCollisionBlockCount();
}

int64 UFactoryFixedMapTerrain::ClearCache()
{
	IFileManager& FileManager = IFileManager::Get();
	const FString Dir = MakeCacheDir(CachedSeed, BlocksPerSide);
	if (!FileManager.DirectoryExists(*Dir))
	{
		return 0;
	}
	TArray<FString> Files;
	FileManager.FindFiles(Files, *(FPaths::Combine(Dir, TEXT("*.bin"))), /*Files=*/true,
	                      /*Directories=*/false);
	int64 Bytes = 0;
	for (const FString& File : Files)
	{
		const FString Full = FPaths::Combine(Dir, File);
		Bytes += FMath::Max<int64>(0, FileManager.FileSize(*Full));
		FileManager.Delete(*Full, /*RequireExists=*/false, /*EvenReadOnly=*/true);
	}
	return Bytes;
}

void UFactoryFixedMapTerrain::LogStats() const
{
	UE_LOG(LogFactoryFixedTerrain, Display,
	       TEXT("[S45][FIXEDMAP] view radius=%dm visible=%d/%d skirt=%d/%d last_skirt=%.1fms"),
	       ViewRadiusCm / 100, GetVisibleBlockCount(), GetBlockCount(), SkirtNextIndex,
	       GetSkirtIndexCount(), LastSkirtMs);
	const int32 Total = Blocks.Num();
	const int32 Built = GetBuiltCount();
	UE_LOG(LogFactoryFixedTerrain, Display,
	       TEXT("[S45][FIXEDMAP] blocks=%dx%d (%.3f km/side) block=%d m lod=%d/%d/%d radius=%d/%d "
	            "built=%d/%d tris=%d anchor=(%d,%d) follow=%d pending=%d inflight=%d"),
	       BlocksPerSide, BlocksPerSide, static_cast<double>(BlocksPerSide * BlockTiles) / 1000.0, BlockTiles,
	       LodSteps[0], LodSteps[1], LodSteps[2], Radius0, Radius1, Built, Total, GetTriangleCount(),
	       AnchorBlockX, AnchorBlockY, CVarFixedMapAnchorFollow.GetValueOnGameThread(), Pending.Num(),
	       Jobs.Num());
	// 自检口径：已上传块的包围盒 Z 范围 + 实际材质。固定地图和近景网格共用同一套材质，
	// 一旦材质没接上（默认白模）或高度源不对，这两项能直接看出来。
	double MinZM = 0.0;
	double MaxZM = 0.0;
	bool bHasBounds = false;
	for (const TObjectPtr<UFactoryTerrainChunkMesh>& Mesh : BlockMeshes)
	{
		if (Mesh == nullptr || !Mesh->IsVisible() || Mesh->GetNumSections() <= 0)
		{
			continue;
		}
		const FBoxSphereBounds BlockBounds = Mesh->Bounds;
		const double LowM = (BlockBounds.Origin.Z - BlockBounds.BoxExtent.Z) / 100.0;
		const double HighM = (BlockBounds.Origin.Z + BlockBounds.BoxExtent.Z) / 100.0;
		MinZM = bHasBounds ? FMath::Min(MinZM, LowM) : LowM;
		MaxZM = bHasBounds ? FMath::Max(MaxZM, HighM) : HighM;
		bHasBounds = true;
	}
	UE_LOG(LogFactoryFixedTerrain, Display,
	       TEXT("[S45][FIXEDMAP] lod built=%d/%d/%d collision=%d | cache=%d hits=%d misses=%d fallback=%d "
	            "writefail=%d | build last=%.1f ms peak=%.1f ms | pump last=%.2f ms uploads=%d | "
	            "z=%.1f..%.1f m material=%s"),
	       GetLodCount(0), GetLodCount(1), GetLodCount(2), GetCollisionBlockCount(), bCacheEnabled ? 1 : 0,
	       CacheHits, CacheMisses, CacheFallbacks, CacheWriteFailures, LastBuildMs, PeakBuildMs, LastPumpMs,
	       UploadCount, MinZM, MaxZM,
	       TerrainMaterial != nullptr ? *TerrainMaterial->GetPathName() : TEXT("none"));
}


// ---- 距离剔除 + 外圈粗 LOD（地平线裙边）----------------------------------------

int32 UFactoryFixedMapTerrain::GetVisibleBlockCount() const
{
	int32 Count = 0;
	for (const FFactoryFixedBlockState& State : Blocks)
	{
		if (State.bVisible)
		{
			++Count;
		}
	}
	return Count;
}

int32 UFactoryFixedMapTerrain::GetSkirtRingCount() const
{
	if (!bSkirtEnabled)
	{
		return 0;
	}
	const int32 Grid = 2 + 2 * FMath::Max(1, SkirtRings);
	// 中间 2×2 粗块正好盖住整张精图（±4032 m）→ 从环里挖掉；覆盖层按需补回来。
	return FMath::Max(0, Grid * Grid - 4);
}

int32 UFactoryFixedMapTerrain::GetSkirtIndexCount() const
{
	return GetSkirtRingCount() + (bCoverEnabled ? 4 : 0);
}

bool UFactoryFixedMapTerrain::SkirtBlockCoord(int32 SkirtIndex, int32& OutX, int32& OutY) const
{
	const int32 Grid = 2 + 2 * FMath::Max(1, SkirtRings);
	int32 Seen = 0;
	for (int32 Iy = 0; Iy < Grid; ++Iy)
	{
		const bool bCentralY = (Iy == SkirtRings || Iy == SkirtRings + 1);
		for (int32 Ix = 0; Ix < Grid; ++Ix)
		{
			const bool bCentralX = (Ix == SkirtRings || Ix == SkirtRings + 1);
			if (bCentralX && bCentralY)
			{
				continue;
			}
			if (Seen == SkirtIndex)
			{
				OutX = Ix;
				OutY = Iy;
				return true;
			}
			++Seen;
		}
	}
	if (!bCoverEnabled)
	{
		return false;
	}
	// 环块之后固定 4 块覆盖层：先 Iy 再 Ix，正好是裙边网格的中心 2×2。
	const int32 CoverIndex = SkirtIndex - GetSkirtRingCount();
	if (CoverIndex < 0 || CoverIndex >= 4)
	{
		return false;
	}
	OutX = SkirtRings + (CoverIndex % 2);
	OutY = SkirtRings + (CoverIndex / 2);
	return true;
}

UFactoryTerrainChunkMesh* UFactoryFixedMapTerrain::EnsureSkirtMesh(int32 SkirtIndex)
{
	if (!SkirtMeshes.IsValidIndex(SkirtIndex))
	{
		return nullptr;
	}
	if (SkirtMeshes[SkirtIndex] != nullptr)
	{
		return SkirtMeshes[SkirtIndex];
	}
	AActor* Owner = OwnerActor.IsValid() ? OwnerActor.Get() : GetOwner();
	UFactoryTerrainChunkMesh* Mesh =
	    NewObject<UFactoryTerrainChunkMesh>(Owner != nullptr ? static_cast<UObject*>(Owner) : this);
	if (Mesh == nullptr)
	{
		return nullptr;
	}
	Mesh->SetupAttachment(this);
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->RegisterComponent();
	// 与精块同一套约定：BuildGrid 顶点就是世界厘米，组件 transform 保持 identity。
	Mesh->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator, /*bSweep=*/false,
	                                     /*OutSweepHitResult=*/nullptr, ETeleportType::None);
	Mesh->SetVisibility(false, true);
	SkirtMeshes[SkirtIndex] = Mesh;
	return Mesh;
}

void UFactoryFixedMapTerrain::RebuildSkirtTables()
{
	for (TObjectPtr<UFactoryTerrainChunkMesh>& Mesh : SkirtMeshes)
	{
		if (Mesh != nullptr)
		{
			Mesh->ClearAllMeshSections();
			Mesh->DestroyComponent();
		}
	}
	SkirtMeshes.Reset();
	SkirtNextIndex = 0;
	SkirtMeshes.SetNum(GetSkirtIndexCount());
}

void UFactoryFixedMapTerrain::PumpSkirt(const World::WorldGen::TerrainGenerator& Terrain, int32 MaxBlocks)
{
	const int32 Count = GetSkirtIndexCount();
	if (Count <= 0 || SkirtNextIndex >= Count)
	{
		return;
	}
	const int32 RingCount = GetSkirtRingCount();
	const double StartSeconds = FPlatformTime::Seconds();
	int32 Built = 0;
	while (SkirtNextIndex < Count && Built < FMath::Max(1, MaxBlocks))
	{
		int32 BlockX = 0;
		int32 BlockY = 0;
		if (!SkirtBlockCoord(SkirtNextIndex, BlockX, BlockY))
		{
			break;
		}
		const bool bCoverBlock = SkirtNextIndex >= RingCount;
		UFactoryTerrainChunkMesh* Mesh = EnsureSkirtMesh(SkirtNextIndex);
		if (Mesh == nullptr)
		{
			break;
		}
		FFactoryTerrainMeshBuilder::FBuildParams Params;
		Params.StartTileX = SkirtOriginTile + BlockX * SkirtTiles;
		Params.StartTileY = SkirtOriginTile + BlockY * SkirtTiles;
		Params.SizeTiles = SkirtTiles;
		Params.SizeTilesY = SkirtTiles;
		Params.StepTiles = bCoverBlock ? CoverStepTiles : SkirtStepTiles;
		Params.Subdiv = 1;
		Params.bCatmullRom = true;
		// 覆盖层整体下沉：精块表面赢得深度测试；精块被剔除后由它接管中景。
		Params.ZOffsetCm = bCoverBlock ? static_cast<float>(CoverOffsetCm) : 0.0f;
		Params.SmoothingSigmaMeters = 0.8f;
		Params.SkirtSides = bCoverBlock ? 0 : static_cast<int32>(ETerrainSkirtSide::All);
		Params.SkirtDepthCm = bCoverBlock ? 0.0f : 400.0f;
		Params.bClampRisers = true;
		Params.bRiserLod = false;
		FFactoryTerrainMeshData Data;
		FFactoryTerrainMeshBuilder::BuildGrid(Terrain, Params, Data);
		Mesh->BuildFromData(Data, /*bCollision=*/false);
		Mesh->SetVisibility(true, true);
		if (TerrainMaterial != nullptr)
		{
			Mesh->SetMaterial(0, TerrainMaterial);
		}
		++SkirtNextIndex;
		++Built;
	}
	const double BatchMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	LastSkirtMs = BatchMs;
	if (Built > 0 && SkirtNextIndex >= Count)
	{
		UE_LOG(LogFactoryFixedTerrain, Display,
		       TEXT("[S45][FIXEDMAP] skirt: grid=%d blocks=%d step=%dm span=%.1fkm last_batch=%.1fms"),
		       SkirtGrid, RingCount, SkirtStepTiles,
		       static_cast<double>(SkirtGrid * SkirtTiles * World::Game::TileSizeCm) / 100000.0, BatchMs);
		if (bCoverEnabled)
		{
			UE_LOG(LogFactoryFixedTerrain, Display,
			       TEXT("[S45][FIXEDMAP] cover: blocks=4 step=%dm offset=%dcm span=%.3fkm"),
			       CoverStepTiles, CoverOffsetCm,
			       static_cast<double>(2 * SkirtTiles * World::Game::TileSizeCm) / 100000.0);
		}
	}
}

void UFactoryFixedMapTerrain::ApplyBlockVisibility(int32 FlatIndex)
{
	if (!Blocks.IsValidIndex(FlatIndex) || !BlockMeshes.IsValidIndex(FlatIndex))
	{
		return;
	}
	UFactoryTerrainChunkMesh* Mesh = BlockMeshes[FlatIndex];
	if (Mesh == nullptr)
	{
		return;
	}
	FFactoryFixedBlockState& State = Blocks[FlatIndex];
	bool bShouldBeVisible = true;
	if (ViewRadiusCm > 0 && bHasViewCenter)
	{
		const double TileCm = static_cast<double>(World::Game::TileSizeCm);
		const double HalfCm = static_cast<double>(BlockTiles) * TileCm * 0.5;
		const double CenterX = static_cast<double>(State.BlockX * BlockTiles - HalfTiles) * TileCm + HalfCm;
		const double CenterY = static_cast<double>(State.BlockY * BlockTiles - HalfTiles) * TileCm + HalfCm;
		// 到块的 AABB 距离（不是中心距离）：站在块边上时块角不会被误剔。
		const double Dx = FMath::Max(0.0, FMath::Abs(ViewCenterCm.X - CenterX) - HalfCm);
		const double Dy = FMath::Max(0.0, FMath::Abs(ViewCenterCm.Y - CenterY) - HalfCm);
		bShouldBeVisible = (FMath::Sqrt(Dx * Dx + Dy * Dy) <= static_cast<double>(ViewRadiusCm)) ||
		                   State.bCollision; // 脚下那一圈永远可见：踩在空气上比多几个 drawcall 糟
	}
	if (State.bVisible != bShouldBeVisible)
	{
		State.bVisible = bShouldBeVisible;
		Mesh->SetVisibility(bShouldBeVisible, true);
	}
}

void UFactoryFixedMapTerrain::UpdateVisibility(const FVector& CameraLocationCm)
{
	if (!bInitialized)
	{
		return;
	}
	ViewCenterCm = CameraLocationCm;
	bHasViewCenter = true;
	for (int32 Index = 0; Index < Blocks.Num(); ++Index)
	{
		ApplyBlockVisibility(Index);
	}
	// A/B 遥测：可见块数变化时打一行（只在变化时打，不刷屏）。剔除没生效时这行永远不出现。
	static int32 LastVisibleLogged = -1;
	const int32 VisibleNow = GetVisibleBlockCount();
	if (VisibleNow != LastVisibleLogged)
	{
		LastVisibleLogged = VisibleNow;
		UE_LOG(LogFactoryFixedTerrain, Display,
		       TEXT("[S45][FIXEDMAP] view: center=(%.0f,%.0f) radius_cm=%d visible=%d/%d"),
		       CameraLocationCm.X, CameraLocationCm.Y, ViewRadiusCm, VisibleNow, Blocks.Num());
	}
}
