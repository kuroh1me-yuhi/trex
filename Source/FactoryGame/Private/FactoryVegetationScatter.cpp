// world - E2b: biome-driven vegetation scatter.
// See FactoryVegetationScatter.h for the contract. Runtime-only: no asset is created or saved,
// and every instance is a pure function of (seed, chunk, layer, index), so the same seed at the
// same coordinate always produces the same layout.
#include "FactoryVegetationScatter.h"

#include <array>

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "PhysicsEngine/BodySetup.h"
#include "CollisionQueryParams.h"
#include "InputCoreTypes.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "UnrealClient.h"
#include "FactoryPlayerController.h"
#include "FactoryHUDWidget.h"
#include "FactoryWindSubsystem.h"
#include "FactoryFixedTerrain.h"
#include "FactoryTerrainMesh.h"
#include "FactoryWorldView.h"
#include "FactoryPoiView.h"   // W1: crystals_after frames the POI crystal part
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollection.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "TimerManager.h"   // Z4: world.z4.stats schedules its dump after the veg stream settles
#include "Math/RandomStream.h"

#include "SimRuntime.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldVegGround, Display, All);

/** E6: moss/decal blending. 1 = sink + shrink + follow the terrain normal (default look),
 *  0 = the raw E5 placement, kept only as the A/B switch for build/e6 screenshots. */
static TAutoConsoleVariable<int32> CVarMossBlend(
    TEXT("world.veg.mossblend"),
    1,
    TEXT("E6: 1 = moss ground decals sink/shrink/slope-align (default), 0 = E5 placement (A/B)"),
    ECVF_Cheat);

static bool MossBlendEnabled()
{
	return CVarMossBlend.GetValueOnAnyThread() != 0;
}

/** W4: E / left-click cuts a tree within 6 m; 0 disables the interaction (automation A/B). */
static TAutoConsoleVariable<int32> CVarTreeCutEnabled(
    TEXT("world.trees.remove"), 1,
    TEXT("W4: 1 = E / left-click cuts a tree within 6 m and persists it in the 64 m chunk sidecar"),
    ECVF_Cheat);

DEFINE_LOG_CATEGORY_STATIC(LogWorldVeg, Display, All);

/**
 * 方案 B：固定大地图（8.064 km × 8.064 km，以世界原点为中心）下，植被流送的锚点。
 *
 * 原来每个窗口/排序/距离带都直接读相机位置（`PC->GetPlayerViewPoint`）。固定地图的地面是
 * 256 块恒定驻留的，植被却仍会跟着相机挪窗口 → 走两步树和草在身后消失、前面又长出来。
 * 这里把「玩家位置」的读法收敛成一个 helper：固定模式下返回地图中心（世界原点），
 * 旧行为用 `world.veg.fixedanchor 0` 一条 cvar 切回来。
 *
 * 注意：**只改锚点**，散布密度/权重/带距一律不动 —— 窗口尺寸与配额还是原来那套。
 */
static TAutoConsoleVariable<int32> CVarVegFixedAnchor(
    TEXT("world.veg.fixedanchor"), -1,
    TEXT("-1 = auto (follow world.terrain.fixedmap; default); 1 = always anchor at the map centre; "
         "0 = always follow the camera"),
    ECVF_Default);

/**
 * `world.veg.fixedanchor` 的生效值：-1 = 跟随 `world.terrain.fixedmap`（默认），0 = 始终跟随相机，
 * 1 = 始终钉在地图中心。默认 -1 保证「固定地图关闭」时植被行为与引入这块逻辑之前逐帧一致。
 */
int32 GetVegFixedAnchorMode()
{
	const int32 Value = CVarVegFixedAnchor.GetValueOnGameThread();
	// turn 66：auto 不再跟着 fixedmap 走。固定大地图只是「地形不再流送」，植被窗口若也钉在
	// 地图中心，玩家走出中心 ±160 m 就没有草/树/石头（实测出生点 (488,-821) 已是空地）。
	// 地形数据既然是稳定函数，锚点跟随相机不会造成任何流送副作用 —— 所以 auto = camera。
	return Value >= 0 ? Value : 0;
}

bool IsVegFixedAnchorEnabled()
{
	const bool bFixed = GetVegFixedAnchorMode() != 0;
	// 只打一次：锚点模式直接决定 A/B 时植被是否跟随镜头，值得在日志里留证据，但不该每帧刷。
	static bool bLoggedAnchorMode = false;
	if (!bLoggedAnchorMode)
	{
		bLoggedAnchorMode = true;
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[S45][FIXEDMAP] veg anchor=%s fixedmap=%d world.veg.fixedanchor=%d"),
		       bFixed ? TEXT("map-centre") : TEXT("camera"), GetTerrainFixedMapEnabled(),
		       CVarVegFixedAnchor.GetValueOnGameThread());
	}
	return bFixed;
}

namespace
{
/** 固定锚点模式下，植被观察点 = 世界原点（地图中心）。 */
const FVector& FixedVegAnchorLocation()
{
	static const FVector Anchor(0.0f, 0.0f, 0.0f);
	return Anchor;
}

/**
 * 植被观察点（相机位置）的唯一入口。
 * 固定地图模式返回地图中心；否则返回 `PC->GetPlayerViewPoint` 的相机位置。
 * 传 nullptr 时也回退到地图中心，调用方原有的空指针判断保持不动。
 */
FVector GetScatterAnchorLocation(APlayerController* PC)
{
	if (IsVegFixedAnchorEnabled())
	{
		return FixedVegAnchorLocation();
	}
	if (PC == nullptr)
	{
		return FixedVegAnchorLocation();
	}
	FVector Camera(0.0f);
	FRotator CameraRotation(0.0f);
	PC->GetPlayerViewPoint(Camera, CameraRotation);
	return Camera;
}

/** 64 m chunks, the split the rest of the world content uses. */
constexpr float ChunkSizeCm = 6400.0f;
/** E5: scanned props are drawn to 90 m and culled after that (a 2-3 m detail prop). */
/**
 * C2: 道具的绘制/生成半径 150 m → 100 m。
 *
 * 背景：W4 把树降到 150 m 之后，**道具成了最大的三角来源**（本轮 `world.c2.stats`：
 * 1993 个实例、LOD0 口径 29.9 M，占植被总量 39.1 M 的 76%）。100 m 处一块 2–3 m 的石头
 * 只有几个像素，按面积 (100/150)² ≈ 0.44 折算后道具 LOD0 口径 ≈13 M，总量回到 ≤25 M；
 * 再叠加下面 ApplyInstances 里对道具桶的 `SetForcedLodModel(1)`（扫描资产自带 LOD 时
 * 实际光栅三角形再降一半以上）。150 m 的「道具看得见」规格让位给 1080p RTGI 的 p50 门禁。
 */
constexpr float PropCullCm = 9200.0f;
constexpr int32 ChunkRadius = 63;                  // 63 * 64 m = 4032 m
constexpr float NearRadiusCm = 2000.0f;
constexpr float MidRadiusCm = 15000.0f;
constexpr float FarRadiusCm = 40000.0f;
constexpr float ImpostorNearBandCm = 100000.0f;
/**
 * E3: 4 km again. E2b v5 had to narrow this to 1.5 km because the billboards were placed on a
 * 5x5-tile average of the world data while the far field draws a 32 m LOD mesh; now the
 * placement reads the LOD mesh vertices themselves (FRenderedTerrainSampler), so distance no
 * longer degrades the height. Left at the header's documented 4 km contract.
 */
constexpr float ImpostorRadiusCm = 400000.0f;

const TCHAR* const PlaneMesh = TEXT("/Engine/BasicShapes/Plane.Plane");
const TCHAR* const InstanceRoot = TEXT("/Game/Environment/Materials/Instances/");
const TCHAR* const MaterialRoot = TEXT("/Game/Environment/Materials/");

struct FCardDef
{
	const TCHAR* Mi;
	float WidthCm;
	float HeightCm;
};

// real world sizes, BAKED_CARDS.md section 2 - the scatter never invents a size
const FCardDef GCards[] = {
    {TEXT("MI_baked_grass_gm01_tall"), 16.6f, 33.2f},
    {TEXT("MI_baked_grass_gm01_mid"), 23.0f, 22.0f},
    {TEXT("MI_baked_grass_gm01_large"), 34.0f, 15.0f},
    {TEXT("MI_baked_grass_gm02_e"), 45.0f, 42.0f},
    {TEXT("MI_baked_fern_02_b"), 102.0f, 44.0f},
    {TEXT("MI_baked_celandine_01_c"), 26.0f, 18.0f},
    {TEXT("MI_baked_shrub_01_a"), 46.0f, 43.0f},
};
constexpr int32 GCardCount = UE_ARRAY_COUNT(GCards);

/**
 * W1 转轨（甲方原话「不要用贴图草，用模型」）：几何草主路径。
 *
 * 全部来自项目里已有的 CC0 PolyHaven 网格（S28 的 grass_medium_01 系列，2 个 LOD 链），
 * 不新导入任何资产。一个物种 = 一个 HISM 桶；近带（0-12 m）与中带（12-40 m）**共用同一批
 * 网格、不同桶**，因为「强制 LOD」是组件级属性：近带桶钉 LOD0，中带桶钉 LOD1。
 *
 * 三角数（LOD0）：tall 255 / large 1553 / mid 1172；按下面的权重与密度估算
 *   0-12 m : 452 m^2 x 0.75 株/m^2 = 339 株 -> 约 0.32 M 三角
 *   12-40 m: 4573 m^2 x 0.27 株/m^2 = 1235 株，LOD1 -> 约 0.4 M 三角
 * 合计 < 1 M，远低于 8 M 预算，给「草密一点」留了 8 倍余量。
 */
const TCHAR* const GGeoGrassMeshTall =
    TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Grass_Flowers_Foliage/Meshes/SM_Fol_Grass_Clump_1.SM_Fol_Grass_Clump_1");
const TCHAR* const GGeoGrassMeshLarge =
    TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Grass_Flowers_Foliage/Meshes/SM_Fol_Grass_Clump_2.SM_Fol_Grass_Clump_2");
const TCHAR* const GGeoGrassMeshMid =
    TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Grass_Flowers_Foliage/Meshes/SM_Fol_Grass_Clump_3.SM_Fol_Grass_Clump_3");

/** 7 个几何草桶（GBucketDefs 的前 7 行，顺序必须一致）：湿润 5 + 干旱 2。 */
constexpr int32 GGeoGrassCount = 7;
/**
 * 每个桶的世界高度（cm）：高草 / 大丛 / 中草。
 *
 * R7（甲方"贴地机位下半屏全被荧光绿大尖刺填满 / 单株过大"）：近带（0-15 m）三个物种从
 * 52/61/42 降到 36/40/32 cm，中带（15-120 m）抬到 40/36 —— 这是任务要的"远近不同尺度"：
 * 近处是人膝盖以下的草，远处那层略高，靠角径继续盖住地面，而不是把近景放大成一片三角墙。
 * 实例上再乘 TuftScale（1.00-1.16 的草甸系数 × 0.92-1.06 的单株抖动，见放置段），所以近带
 * 最终 33-49 cm、中带 33-49 cm，**全部**落在验收的"单株 ≤0.5 m"以内；干旱带物种同比例下调
 * （30/26 cm），干旱端本来就矮。
 */
const float GGeoGrassTargetCm[GGeoGrassCount] = {36.0f, 40.0f, 32.0f, 40.0f, 36.0f, 30.0f, 26.0f};   // R7: near 36/40/32, mid 40/36
/** 0 = 0-15 m 近带，1 = 15-40 m 中带（W2：近带 12 → 15 m，见下面的密度表）。 */
const int32 GGeoGrassBand[GGeoGrassCount] = {0, 0, 0, 1, 1, 0, 1};
/** SetForcedLodModel: 1 = LOD0, 2 = LOD1（grass_medium_01 只有 2 级 LOD）。 */
const int32 GGeoGrassForcedLod[GGeoGrassCount] = {1, 1, 1, 2, 2, 1, 2};
/** 桶内混播权重（近带三选一，中带二选一；干旱带各 1 个物种）。 */
const float GGeoGrassWeight[GGeoGrassCount] = {0.40f, 0.35f, 0.25f, 0.55f, 0.45f, 1.0f, 1.0f};
/** 每带的第一个桶下标与物种数。 */
const int32 GGeoGrassBandFirst[2] = {0, 3};
const int32 GGeoGrassBandCount[2] = {3, 2};
/** W2：干旱带（沙漠/火山/高山）的物种桶 —— 同一批网格、更矮的定标、稀疏播撒。 */
constexpr int32 GGeoGrassAridNear = 5;
constexpr int32 GGeoGrassAridMid = 6;

/**
 * W8（甲方「草地上要有花」）: the FLOWER layer.
 *
 * Meshes are the rest of the same StyleHex free pack that already supplies the grass clumps
 * (SM_Fol_Grass_Clump_1..3): four flower clumps plus one plant clump for variety. Every mesh
 * carries its own material (MI_Fol_Foliage_Atlas), so the bucket rows leave the material
 * override at nullptr exactly like the geometry-grass rows.
 *
 * Density (clumps per 100 m^2), blended humid <-> arid with the same dry weights as the grass:
 *   biome                    0-15 m   15-40 m   40-80 m
 *   humid (plains / forest)      30       12    12 x 0.35
 *   arid  (desert / volcano)      8        4     4 x 0.35
 * i.e. an order of magnitude sparser than the grass (500/175), which lands ~1.4 k clumps in the
 * 0-80 m window against ~14 k blades: clearly visible, but not a second meadow.
 *
 * The rows live in EVegLayer::NearGeometry at Card 7..11 (0..6 are the grass species). Reusing
 * that layer is deliberate: no header / enum change, and the flower instances inherit the grass
 * cull bookkeeping, the instance budget and the same chunk rebuild - terrain edits included.
 */
const TCHAR* const GFlowerMeshClump1 =
    TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Grass_Flowers_Foliage/Meshes/SM_Fol_Flower_Clump_1.SM_Fol_Flower_Clump_1");
const TCHAR* const GFlowerMeshClump2 =
    TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Grass_Flowers_Foliage/Meshes/SM_Fol_Flower_Clump_2.SM_Fol_Flower_Clump_2");
const TCHAR* const GFlowerMeshClump3 =
    TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Grass_Flowers_Foliage/Meshes/SM_Fol_Flower_Clump_3.SM_Fol_Flower_Clump_3");
const TCHAR* const GFlowerMeshClump4 =
    TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Grass_Flowers_Foliage/Meshes/SM_Fol_Flower_Clump_4.SM_Fol_Flower_Clump_4");
const TCHAR* const GFlowerMeshPlant1 =
    TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Grass_Flowers_Foliage/Meshes/SM_Fol_Plant_1.SM_Fol_Plant_1");

constexpr int32 GFlowerCount = 5;
/** Art-directed world height in cm (0.42-0.66 m), so a flower sits inside the 1.2-1.75 m grass. */
const float GFlowerTargetCm[GFlowerCount] = {80.0f, 72.0f, 95.0f, 84.0f, 110.0f};   // turn 12: bigger flowers
/** 0 = 0-15 m near band (LOD0), 1 = 15-80 m mid band (LOD1). */
const int32 GFlowerBand[GFlowerCount] = {0, 0, 0, 1, 1};
/** In-band mix: three clumps near, clump 4 + plant clump in the mid band. */
const float GFlowerWeight[GFlowerCount] = {0.40f, 0.45f, 0.15f, 0.75f, 0.25f};
const int32 GFlowerBandFirst[2] = {0, 3};
const int32 GFlowerBandCount[2] = {3, 2};
/** Own cull distance: a 0.5 m clump is sub-pixel well before the grass' 82 m. */
constexpr float GFlowerCullCm = 9000.0f;   // turn 12: 60 m -> 90 m
/** Per 100 m^2 density at the humid / arid ends of the biome blend. */
constexpr float GFlowerNearHumid = 19.0f;      // turn 38: flowers down 75 %
constexpr float GFlowerNearArid = 18.0f;
constexpr float GFlowerMidHumid = 8.0f;        // turn 38: flowers down 75 %
constexpr float GFlowerMidArid = 8.0f;
/** 40-80 m keeps this share (flowers are invisible out there; it keeps the band edge full). */
constexpr float GFlowerFarScale = 0.35f;

/**
 * W2：**群系密度场**（甲方「草地密度不均匀」）。
 *
 * W1 的密度是常量（0-12 m 225 / 12-40 m 27 株/100 m²），跟群系无关。实拍里越出 12 m 就只剩
 * 零星细草（`dist/.../pkg_w1.png`），因为**画面里绝大部分地面在 12-40 m 这一带**，而这一带
 * 只有 27 株/100 m²。W2 改成「按干燥度在干旱端与湿润端之间插值」，并且把中带抬到能看成片的
 * 密度：
 *
 *   群系            0-15 m 株/100 m²   15-40 m 株/100 m²   物种
 *   湿润（平原/森林）        240                 100        三物种 LOD0 / 两物种 LOD1
 *   干旱（沙漠/火山/高山）    110                  70        单一矮草物种（同网格 0.72/0.64 m）
 *
 * 「0-30 m 内 ≥60 株/100 m²」的验收口径按面积加权算：干旱端
 *   (225×110 + 675×70) / 900 = 80 株/100 m² ✔（湿润端 135）
 * 「湿润区维持 200+」看的是玩家眼前 0-15 m（240 ≥ 200）与 `world.veg.measure 20`
 * （20×20 m 盒子基本落在 0-15 m 带里，实测 ~230）。
 *
 * 候选点数量按**湿润端**撒（Count = 240 × 面积），干旱端用接受率把它压到 110/70，
 * 所以同一套 RNG/同一 chunk 仍然确定性，不同群系自然得到不同密度，不需要新散布算法。
 */
/**
 * W8: +25 % geometry grass (400 -> 500 near, 140 -> 175 mid; the arid ends scale with the same
 * factor, 200 -> 250 / 100 -> 125). Candidate density is derived from GGeoGrassNearHumid and the
 * per-band acceptance is clamped to 1.0, so the extra blades are accepted deterministically and
 * the pass stays inside the same instance budget.
 *
 * R7 (lead 反馈"贴地机位下半屏被草填成无缝墙、没有空地"): near 620 -> 520, arid end 310 -> 260.
 * The candidate lattice is derived from the same number, so the ceiling drops with it:
 * ceil(sqrt(520*0.7*40.96)) = 123 -> 123x123 = 15 129 candidates per 64 m chunk = 369/100 m²
 * (was 134x134 = 438). The bigger part of the visible thinning comes from GeoGrassPatchFactor
 * below - it is what turns "one carpet" into clumps and bare ground. The mid band goes UP
 * (169 -> 200, arid 120 -> 140) because the near band lost height: the middle layer now has to
 * cover the ground that the shorter near grass no longer hides.
 */
constexpr float GGeoGrassNearHumid = 520.0f;   // R7: 620 -> 520 (near band, 0-15 m)
constexpr float GGeoGrassNearArid = 260.0f;    // R7: 310 -> 260 (half of the humid target)
constexpr float GGeoGrassMidHumid = 200.0f;    // R7: 169 -> 200 (15-120 m, "中带补一层")
constexpr float GGeoGrassMidArid = 140.0f;     // R7: 120 -> 140
/** 干燥度 ≥ 这个值就换成干旱物种（矮、稀疏）。 */
constexpr float GGeoGrassAridCutoff = 0.55f;
/** 0-15 m / 15-80 m（W4：mid 带从 40 m 拉到 80 m，与 80 m 剔除距离一致）。
 *  W4 又把 mid 拆成两段：15-40 m 保持 W2 的 100 株/100 m²；40-80 m 只留 12 %（LOD1 远景草），
 *  否则 80 m 圈的面积是 40 m 圈的 4 倍，三角会从 4.5 M 直接涨到 18 M。 */
constexpr float GGeoGrassNearBandCm = 1500.0f;
constexpr float GGeoGrassMidBandCm = 12000.0f;   // turn 12: grass band 80 m -> 120 m
constexpr float GGeoGrassMidFullBandCm = 4000.0f;
constexpr float GGeoGrassFarDensityScale = 0.12f;
/** 超过这个距离不再有草（W4：48 → 80 m），HISM 也按这个距离剔除。 */
constexpr float GGeoGrassCullCm = 13000.0f;   // turn 12: 82 m -> 130 m cull

/** 下面两组 cvar 的读取函数（定义在几何草常量之后）。 */
float GrassDensityMul();
float GrassDensityMulMid();

/** 一个地块的几何草目标密度（每 100 m²）。 */
struct FGeoGrassDensity
{
	float Near = GGeoGrassNearHumid;
	float Mid = GGeoGrassMidHumid;
	/** 干燥度 0-1，>= GGeoGrassAridCutoff 时用干旱物种。 */
	float Dry = 0.0f;
	bool bArid = false;
};

FGeoGrassDensity GeoGrassDensityFor(const std::array<uint8, 7>& W)
{
	FGeoGrassDensity Out;
	// Biome 顺序：Plains Forest Desert Volcano Ocean Alpine Lake
	const float Desert = static_cast<float>(W[2]) / 255.0f;
	const float Volcano = static_cast<float>(W[3]) / 255.0f;
	const float Alpine = static_cast<float>(W[5]) / 255.0f;
	const float Dry = FMath::Clamp(Desert + Volcano + 0.6f * Alpine, 0.0f, 1.0f);
	Out.Dry = Dry;
	Out.Near = FMath::Lerp(GGeoGrassNearHumid, GGeoGrassNearArid, Dry) * GrassDensityMul();
	Out.Mid = FMath::Lerp(GGeoGrassMidHumid, GGeoGrassMidArid, Dry) * GrassDensityMulMid();
	Out.bArid = Dry >= GGeoGrassAridCutoff;
	return Out;
}

/**
 * W2: 几何草密度倍率（默认 **1**）—— 密度表本身已经按群系给到「成片」的档位
 * （湿润 0-15 m 240 / 15-40 m 100，干旱 110 / 70 株每 100 m²），所以这里不再需要 W1 的 3 倍。
 * 保留这个开关只为现场 A/B：`world.w1.grassdensity 0.5` 半量、`1.5` 更密。
 */
static TAutoConsoleVariable<float> CVarW1GrassDensity(
    TEXT("world.w1.grassdensity"), 1.0f,
    TEXT("W2: geometry-grass density multiplier on top of the per-biome table "
         "(1 = humid 240/100 at the 0-15 m band, 0.5 = half, 1.5 = denser)"),
    ECVF_Cheat);

/**
 * Geometry grass (W6): candidates are overdrawn by this factor, then thinned by the biome target
 * and by a low-frequency patch factor whose mean is 1.0, so the density stays on the table value.
 */
constexpr float GeoGrassOverdraw = 0.7f;   // turn 40: half the candidates, acceptance compensates

/**
 * Value noise on a ~22 m lattice, 0..1. It modulates acceptance so the meadow gets natural open
 * patches and denser clumps instead of the uniform random cloud the first pass produced.
 */
float GeoGrassPatchNoise01(float X, float Y)
{
	const float Cell = 2200.0f;   // cm per lattice cell (22 m)
	const float FX = X / Cell;
	const float FY = Y / Cell;
	const int32 IX = FMath::FloorToInt(FX);
	const int32 IY = FMath::FloorToInt(FY);
	const float TX = FX - static_cast<float>(IX);
	const float TY = FY - static_cast<float>(IY);
	auto Hash = [](int32 A, int32 B) -> float
	{
		uint32 H = static_cast<uint32>(A) * 374761393u + static_cast<uint32>(B) * 668265263u;
		H = (H ^ (H >> 13u)) * 1274126177u;
		H ^= (H >> 16u);
		return static_cast<float>(H & 0xFFFFu) / 65535.0f;
	};
	const float SX = TX * TX * (3.0f - 2.0f * TX);
	const float SY = TY * TY * (3.0f - 2.0f * TY);
	const float Top = FMath::Lerp(Hash(IX, IY), Hash(IX + 1, IY), SX);
	const float Bottom = FMath::Lerp(Hash(IX, IY + 1), Hash(IX + 1, IY + 1), SX);
	return FMath::Lerp(Top, Bottom, SY);
}

// 前置声明：Z4ValueNoise01 定义在下面 Z4 段（同一匿名 namespace），斑块门要借它的细粒度。
float Z4ValueNoise01(float X, float Y, float WavelengthCm, uint32 Seed);

/**
 * Acceptance multiplier: 0.30 (thin, tufts only) .. 1.80 (dense clump).
 *
 * R7: it used to be 0.6 + 0.8*noise (mean 1.0, min 0.6), which is a *modulation*, not a patch
 * gate - every spot of the meadow stayed covered, so at a ground camera the frame was a seamless
 * green wall (measured: green share 100 %, one horizontal run the full 1600 px, tile-coverage
 * SD 0.0, 0 % empty tiles). The first attempt pushed the low third to 0.05, which went too far
 * the other way: a ground camera parked inside a gap saw a bald lawn (near-detail layer fell to
 * 2 instances, the whole lower half of the frame had no grass at all). So: the floor is now 0.30
 * (thin scatter, ground still readable as grass), the gate runs over a narrower window, and a
 * 5.5 m grain is mixed in so a "clump" is not one 22 m uniform slab.
 */
float GeoGrassPatchFactor(float X, float Y)
{
	const float N = GeoGrassPatchNoise01(X, Y);                                     // 22 m pasture scale
	const float F = Z4ValueNoise01(X + 7711.0f, Y - 3307.0f, 550.0f, 0x5A4C4C39u);  // 5.5 m within-patch grain
	const float Blend = FMath::Clamp(0.72f * N + 0.28f * F, 0.0f, 1.0f);
	// smoothstep(0.26, 0.62, Blend): thin below 0.26, clump above 0.62
	const float T = FMath::Clamp((Blend - 0.26f) / 0.36f, 0.0f, 1.0f);
	const float Gate = T * T * (3.0f - 2.0f * T);
	return 0.30f + 1.50f * Gate;
}

// ---------------------------------------------------------------------------
// Z4: 《塞尔达：旷野之息》观感的四层噪声场 —— 草色块 / 花簇 / 树丛 / 石簇。
//
// 全部是固定 seed 的确定性 value noise，只吃世界坐标：代码里没有一张手摆坐标表，换 seed 或
// 换波长就是换一张地图。四层各自独立（不同 seed），所以花簇不会正好长在树丛边界上、草色块
// 也不会和石簇对齐 —— 那种对齐一眼就能看出是规则图案。
// ---------------------------------------------------------------------------

/** Integer hash -> 0..1. 纯 uint32 运算，跨平台确定（和 GeoGrassPatchNoise01 同一套路）。 */
float Z4Hash01(int32 A, int32 B, uint32 Seed)
{
	uint32 H = static_cast<uint32>(A) * 374761393u + static_cast<uint32>(B) * 668265263u +
	           Seed * 2246822519u;
	H = (H ^ (H >> 13u)) * 1274126177u;
	H ^= (H >> 16u);
	return static_cast<float>(H & 0xFFFFFFu) / 16777215.0f;
}

/** Bilinear smoothstep value noise, 0..1, lattice wavelength in cm. */
float Z4ValueNoise01(float X, float Y, float WavelengthCm, uint32 Seed)
{
	const float Cell = FMath::Max(WavelengthCm, 1.0f);
	const float FX = X / Cell;
	const float FY = Y / Cell;
	const int32 IX = FMath::FloorToInt(FX);
	const int32 IY = FMath::FloorToInt(FY);
	const float TX = FX - static_cast<float>(IX);
	const float TY = FY - static_cast<float>(IY);
	const float SX = TX * TX * (3.0f - 2.0f * TX);
	const float SY = TY * TY * (3.0f - 2.0f * TY);
	const float Top = FMath::Lerp(Z4Hash01(IX, IY, Seed), Z4Hash01(IX + 1, IY, Seed), SX);
	const float Bottom =
	    FMath::Lerp(Z4Hash01(IX, IY + 1, Seed), Z4Hash01(IX + 1, IY + 1, Seed), SX);
	return FMath::Lerp(Top, Bottom, SY);
}

/**
 * Z4/R7 grass tone palette (0 浅黄绿 / 1 中绿 / 2 枯黄).
 *
 * The StyleHex grass master lerps Base Color (root) -> Top Color (tip) over the first 5 m of
 * world Z, so both vectors are set per tone: Top is the blade tint, Base is the same hue at
 * ~45 % brightness (a root that is as bright as the tip reads as plastic).
 *
 * R7: the old top values (#8FBF4A / #5E9E3C / #C8C46A) were already "green enough", but the
 * master multiplies them with the grass atlas, which crushes R/B, so the rendered blade came out
 * at HSV saturation 95.7 % with SD 1.0 - one fluorescent green for the whole screen. The palette
 * below is deliberately *desaturated at the source* (S 37 / 41 / 38 % instead of 62 / 47 / 71 %)
 * and spread over ~35 degrees of hue (75 / 93 / 56) and 12 points of value (72 / 60 / 66 %), so
 * the multiply lands in the low-to-mid 70s instead of the high 90s and neighbouring tufts read as
 * different plants rather than one colour.
 */
const FLinearColor GZ4ToneTop[3] = {
    FLinearColor::FromSRGBColor(FColor(0xA9, 0xB8, 0x73)),   // 0 浅黄绿 (S 37 %, V 72 %)
    FLinearColor::FromSRGBColor(FColor(0x7C, 0x9A, 0x5C)),   // 1 中绿   (S 41 %, V 60 %)
    FLinearColor::FromSRGBColor(FColor(0xA8, 0xA4, 0x68))};  // 2 枯黄   (S 38 %, V 66 %)
const FLinearColor GZ4ToneBase[3] = {
    FLinearColor::FromSRGBColor(FColor(0x4C, 0x53, 0x34)),
    FLinearColor::FromSRGBColor(FColor(0x38, 0x45, 0x29)),
    FLinearColor::FromSRGBColor(FColor(0x4C, 0x4A, 0x2F))};

/**
 * Z4 tree palette: the leaf master takes Color Base (inner crown) and Color Top (outer crown),
 * so three greens come from three parameter pairs - deep spruce, the oak's own fresh green, and a
 * lighter yellow-green for birch / aspen. Linear values; the oak pair is the MI's own default.
 */
// Z8 (lead 反馈"树冠像一坨坨绿色像素块 / 薄荷绿"): the palettes moved down into BotW's deep
// green range (#23461D..#3E7A2E / #2E5B2A..#4F8A3A / #39581F..#6B9B3C) and keep the third pair
// slightly yellow so the sunlit side still reads as fresh growth instead of a flat dark ball.
const FLinearColor GZ4TreeLeafBase[3] = {
    FLinearColor(0.0168f, 0.0612f, 0.0123f, 1.0f),
    FLinearColor(0.0273f, 0.1046f, 0.0232f, 1.0f),
    FLinearColor(0.0409f, 0.0976f, 0.0137f, 1.0f)};
const FLinearColor GZ4TreeLeafTop[3] = {
    FLinearColor(0.0482f, 0.1946f, 0.0273f, 1.0f),
    FLinearColor(0.0782f, 0.2542f, 0.0423f, 1.0f),
    FLinearColor(0.1470f, 0.3278f, 0.0452f, 1.0f)};

/**
 * Z4 草地色调：90 m 大块 + 45 m 次块（都在任务给的 30-120 m 尺度里）定基础色，
 * 森林权重推向深绿、干燥度推向枯黄，最后每株再用 2.4 m 的抖动噪声做**概率**混合 ——
 * 两条色带的交界因此是"渐变的一丛一丛换色"，不是一条硬边。返回 0/1/2。
 */
int32 Z4GrassToneAt(float X, float Y, float Dry, float ForestW)
{
	const float Large = 0.68f * Z4ValueNoise01(X, Y, 9000.0f, 0x5A4C4C31u) +
	                    0.32f * Z4ValueNoise01(X + 4131.0f, Y - 2297.0f, 4500.0f, 0x5A4C4C32u);
	const float Score = FMath::Clamp(Large + 0.22f * ForestW + 0.36f * Dry, 0.0f, 1.0f);
	// R7: the two cross-fades used to sit at 0.42-0.52 / 0.70-0.80, i.e. almost every blade of a
	// normal humid meadow (Score ~0.54) fell inside the first fade and became tone 1 - the log
	// read deepGreen=16273 against yellowGreen=1733, an 88 % single-tone screen. The fades are now
	// wide and centred lower (0.15-0.87 / 0.44-0.99) so a Score of ~0.54 splits roughly
	// 45 % tone 0 / 36 % tone 1 / 19 % tone 2, while Dry=1 still pushes a desert to ~83 % tone 2.
	const float ToDeep = FMath::Clamp((Score - 0.15f) / 0.72f, 0.0f, 1.0f);
	const float ToDry = FMath::Clamp((Score - 0.50f) / 0.50f, 0.0f, 1.0f);
	const float Roll = Z4ValueNoise01(X, Y, 240.0f, 0x5A4C4C33u);
	if (Roll < ToDry)
	{
		return 2;
	}
	return Roll < ToDeep ? 1 : 0;
}

/**
 * Z4 草甸起伏：70 m 大块、均值 1.0（0.45 稀疏空地 .. 1.55 密草甸）。
 *
 * R7: widened from 0.55..1.45 to 0.45..1.55 - the extra swing is what turns the 22 m patch gate
 * into visible clumps-and-gaps at eye level instead of a soft brightness wobble.
 */
float Z4GrassMeadowFactor(float X, float Y)
{
	return 0.45f + 1.10f * Z4ValueNoise01(X, Y, 7000.0f, 0x5A4D4F31u);
}

/**
 * Z4 花簇场：11 m 波长经 domain warp 揉歪，smoothstep 切出 3-15 m 的簇（簇间为 0），
 * 再用 350 m 的"花海带"决定这一带有没有花 —— 所以是成片的花海 + 成片的空草，不是撒盐。
 */
float Z4FlowerClump01(float X, float Y)
{
	const float WarpX = (Z4ValueNoise01(X, Y, 2700.0f, 0xF10A0001u) - 0.5f) * 3600.0f;
	const float WarpY =
	    (Z4ValueNoise01(X + 5171.0f, Y - 2371.0f, 2700.0f, 0xF10A0002u) - 0.5f) * 3600.0f;
	const float Clump = Z4ValueNoise01(X + WarpX, Y + WarpY, 1100.0f, 0xF10A0003u);
	const float Region = Z4ValueNoise01(X, Y, 35000.0f, 0xF10A0004u);
	return FMath::SmoothStep(0.40f, 0.62f, Clump) * (0.25f + 1.10f * Region);
}

/** Z4 花色：一个 11 m 花簇格子一个颜色 -> 0 黄 / 1 白 / 2 蓝（比例约 50/32/18）。 */
int32 Z4FlowerToneAt(float X, float Y)
{
	const int32 CX = FMath::FloorToInt(X / 1100.0f);
	const int32 CY = FMath::FloorToInt(Y / 1100.0f);
	const float H = Z4Hash01(CX, CY, 0xF10A0005u);
	if (H < 0.50f)
	{
		return 0;
	}
	return H < 0.82f ? 1 : 2;
}

/** Z4 树丛：60 m 大块定"林区"，16 m 小噪把丛林边缘打碎；smoothstep 给出稀疏的林缘。 */
float Z4TreeClump01(float X, float Y)
{
	const float Large = Z4ValueNoise01(X, Y, 6000.0f, 0x7A110001u);
	const float Mid = Z4ValueNoise01(X + 991.0f, Y - 311.0f, 1600.0f, 0x7A110002u);
	return FMath::SmoothStep(0.38f, 0.66f, 0.72f * Large + 0.28f * Mid);
}

/** Z4 石簇：26 m 的不均匀场，均值 1.0（0.15 几乎没有 .. 1.85 石堆）。 */
float Z4StoneClumpFactor(float X, float Y)
{
	return 0.15f + 1.70f * Z4ValueNoise01(X, Y, 2600.0f, 0x570E0001u);
}

// ---------------------------------------------------------------------------
// Z4: wind staging.
//
// The StyleHex grass / flower / tree materials all run with "Use Global Settings?" on, so the
// sway the eye sees comes from MPC_Wind_Global_STARTER, not from each material's own scalars, and
// the project's own MPC_Wind (driven by UFactoryWindSubsystem) does not reach them at all. The
// shipped defaults are a light breeze (Intensity 0.35 / Weight 0.75 / Speed 0.6) which from ten
// metres reads as a still photograph, so the vegetation pass stages that collection once to a
// gusty field. Only vegetation is touched - the sky and the water read their own collections.
// ---------------------------------------------------------------------------
float GZ4WindIntensity = 0.95f;
float GZ4WindWeight = 1.0f;
float GZ4WindSpeed = 1.15f;
float GZ4WindSway = 0.05f;

// Z8: 树冠观感的进程级覆盖。命令 `world.z4.leaf` 在 frame 0 执行时植被 actor 可能还没建好，
// 所以命令先写这三个全局量，ApplyInstances 建 MID 时再同步到 actor 成员上。
//
// Z8c 曾把出厂默认压成 "C" 档（contrast 0.00 / base·top x0.30 / sub x0.10）来消"像素沙拉"，
// 代价是树冠整体偏黑。R7 之后用户反馈"树有点黑"，于是改用 "C+" 档：
//   Local Gradient Color Contrast 0.00 -> 0.35：恢复一点叶卡之间的明暗层次，又不回到像素块；
//   Color Base / Color Top x0.30 -> x1.55 / x1.05：把调色板抬回阔叶林正常的绿；
//   Subsurface Color x0.10 -> x0.60：树冠亮度确实有很大一块来自次表面散射/GI。
// 依据：同机位 `world.z4.leaf 0.35 1.55 1.05 0.60` 的 A/B（树冠 V 中位 32.2 -> 52.9，
// V<20% 的暗像素占比 17.7% -> 3.4%），见 build/lead/reports/r7_grass_trees.md §7。
float GZ4LeafContrast = 0.35f;
float GZ4LeafBaseScale = 1.55f;
float GZ4LeafTopScale = 1.05f;
// Z8b: 实测 Color Base/Top 是活参数但响应被压缩（25 倍倍率只换来 ~1.7 倍像素亮度），
// 说明树冠亮度还有相当一部分来自 Subsurface Color / GI。这里给一个乘性缩放，
// 默认 = C+ 档的 0.60；设回 1.0 即"完全不碰 Subsurface Color"。
float GZ4LeafSubsurfaceScale = 0.60f;

namespace Z4Wind
{
UMaterialParameterCollection* GlobalCollection()
{
	static TWeakObjectPtr<UMaterialParameterCollection> Cached;
	if (!Cached.IsValid())
	{
		Cached = LoadObject<UMaterialParameterCollection>(
		    nullptr,
		    TEXT("/Game/StyleHex_Studio/Shared_Resources/Free_Packs/Global_Settings/"
		         "MPC_Wind_Global_STARTER.MPC_Wind_Global_STARTER"));
	}
	return Cached.Get();
}

void Apply(UWorld* World, float Intensity, float Weight, float Speed, float SwayIntensity)
{
	UMaterialParameterCollection* Collection = GlobalCollection();
	if (World == nullptr || Collection == nullptr)
	{
		return;
	}
	UKismetMaterialLibrary::SetScalarParameterValue(World, Collection,
	                                                TEXT("Simple Wind Intensity"), Intensity);
	UKismetMaterialLibrary::SetScalarParameterValue(World, Collection,
	                                                TEXT("Simple Wind Weight"), Weight);
	UKismetMaterialLibrary::SetScalarParameterValue(World, Collection, TEXT("Simple Wind Speed"),
	                                                Speed);
	// "Simple WInd Sway Speed" (capital I) is the collection's own spelling - do not "fix" it,
	// the parameter would silently not resolve.
	UKismetMaterialLibrary::SetScalarParameterValue(World, Collection,
	                                                TEXT("Simple Wind Sway Intensity"),
	                                                SwayIntensity);
}
} // namespace Z4Wind

float GrassDensityMul()
{
	return FMath::Max(CVarW1GrassDensity.GetValueOnGameThread(), 0.0f);
}

/**
 * W1: 12-40 m 中带的独立倍率（默认 1 = 甲方规格的 27 株/100 m^2）。
 *
 * 为什么要拆开：3 倍档把 0-12 m 读成草甸，但 12-40 m 的 3676 株 LOD1 实例也吃掉 2.3 M 三角、
 * 实测 +2.7 ms（`build/w1/perf3.log`），把整层植被增量从 +1.24 ms 顶到 +3.96 ms。玩家看得清的
 * 只有眼前 12 m，所以近带 3 倍、中带按规格 1 倍，增量回到预算内。
 */
static TAutoConsoleVariable<float> CVarW1GrassDensityMid(
    TEXT("world.w1.grassdensitymid"), 1.0f,
    TEXT("W1: geometry-grass density multiplier for the 12-40 m band (1 = 27 per 100 m^2)"),
    ECVF_Cheat);

float GrassDensityMulMid()
{
	return FMath::Max(CVarW1GrassDensityMid.GetValueOnGameThread(), 0.0f);
}

/**
 * W8: flower-clump density multiplier (default 1) - the A/B knob for the whole layer:
 * `world.w1.flowerdensity 0` removes every flower without touching the grass numbers.
 */
static TAutoConsoleVariable<float> CVarW8FlowerDensity(
    TEXT("world.w1.flowerdensity"), 1.0f,
    TEXT("W8: flower clump density multiplier (1 = humid 30/12, arid 8/4 per 100 m^2; "
         "0 = flowers off, 2 = twice as many)"),
    ECVF_Cheat);

float FlowerDensityMul()
{
	return FMath::Max(CVarW8FlowerDensity.GetValueOnGameThread(), 0.0f);
}

/**
 * W8: flower density of one tile - the same dry blend as the grass (desert + volcano +
 * 0.6 x alpine), so flowers thin out exactly where the grass switches to dry species.
 */
FGeoGrassDensity FlowerDensityFor(const std::array<uint8, 7>& W)
{
	FGeoGrassDensity Out;
	const float Desert = static_cast<float>(W[2]) / 255.0f;
	const float Volcano = static_cast<float>(W[3]) / 255.0f;
	const float Alpine = static_cast<float>(W[5]) / 255.0f;
	const float Dry = FMath::Clamp(Desert + Volcano + 0.6f * Alpine, 0.0f, 1.0f);
	const float Mul = FlowerDensityMul();
	Out.Dry = Dry;
	Out.Near = FMath::Lerp(GFlowerNearHumid, GFlowerNearArid, Dry) * Mul;
	Out.Mid = FMath::Lerp(GFlowerMidHumid, GFlowerMidArid, Dry) * Mul;
	Out.bArid = Dry >= GGeoGrassAridCutoff;
	return Out;
}

/**
 * W1: 近带几何草是否投阴影（默认 1）。
 *
 * 实测（`build/w1/perf2.log` vs `perf4.log`）：1 倍档（368 株近带）植被增量 +1.24 ms，
 * 3 倍档近带 1047 株 + 投影后 +2.95 ms —— 增量的大头是**阴影 pass**，不是主通道。
 * 关掉这一项是唯一能把增量压回 ≤2 ms 的开关，用 world.w1.grassshadow 0 现场对比。
 */
static TAutoConsoleVariable<int32> CVarW1GrassShadow(
    TEXT("world.w1.grassshadow"), 1,   // turn 4: vegetation casts shadows by default
    TEXT("W1: 1 = the 0-12 m geometry grass casts shadows, 0 = no shadow pass (default, "
         "keeps the vegetation delta at +1.1 ms instead of +3.0 ms)"),
    ECVF_Cheat);

bool GrassShadowEnabled()
{
	return CVarW1GrassShadow.GetValueOnGameThread() != 0;
}

/**
 * W2VEGLOAD（甲方「加载的时候还很卡 / 不是动态加载」）: the geometry grass + flower window used to be
 * scattered for every chunk of the 5x5 box inside ONE Rebuild() call, so each 64 m boundary
 * crossing paid the whole window again in a single frame and hitched. The window is a queue of
 * chunk coordinates now: the chunk the player stands in is built first, the ring follows
 * nearest-first, and a frame stops after world.w1.vegchunks chunks or world.w1.vegbudget
 * milliseconds - whichever comes first. Both are live knobs so the lead can A/B the hitch
 * against the pop-in.
 */
static TAutoConsoleVariable<float> CVarW2VegBudget(
    TEXT("world.w1.vegbudget"), 2.0f,
    TEXT("W2VEGLOAD: per-frame time budget in ms for the streamed geometry grass / flower "
         "chunks (default 2.0; 0 = no time limit, only world.w1.vegchunks caps the frame)"),
    ECVF_Cheat);

static TAutoConsoleVariable<int32> CVarW2VegChunks(
    TEXT("world.w1.vegchunks"), 1,
    TEXT("W2VEGLOAD: max vegetation chunks (64 m) built per frame (default 2, clamped to >= 1)"),
    ECVF_Cheat);

/**
 * W2VEGSLICE: one 64 m chunk measured ~19-20 ms of work, so world.w1.vegchunks 1 still hitched on
 * every chunk boundary. A chunk is a resumable job now and a pump advances at most this many
 * candidates; 3000 candidates is ~3.6 ms at the measured 1.19 us/candidate, so a 19400-candidate
 * chunk is spread over ~7 frames instead of one. Same knobs as before stay in charge of how many
 * frames a window takes.
 */
static TAutoConsoleVariable<int32> CVarW2VegSlice(
    TEXT("world.w1.vegslice"), 3000,     // turn 39: 19400 candidates / 3000 = ~7 slices per chunk;
                                        // 100000 meant "whole chunk in one pump" (15-33 ms spikes)
    TEXT("W2VEGSLICE: candidates processed per pump (grass + flower placement attempts); one "
         "64 m vegetation chunk is sliced across frames instead of built in one (default 3000, "
         "clamped to >= 1)"),
    ECVF_Cheat);

/** W2VEGLOAD: window radius in 64 m chunks (2 = the same 5x5 box both single-frame passes used). */
constexpr int32 GW2VegChunkRadius = 2;

/** W2VEGLOAD: per-frame millisecond budget (0 = unlimited). */
double VegTimeBudgetMs()
{
	return FMath::Max(static_cast<double>(CVarW2VegBudget.GetValueOnGameThread()), 0.0);
}

/** W2VEGLOAD: chunks per frame, clamped so a 0 in the cvar can never stall the stream. */
int32 VegChunksPerFrame()
{
	return FMath::Max(CVarW2VegChunks.GetValueOnGameThread(), 1);
}

/** W2VEGSLICE: candidates one pump may process, clamped so a 0 cannot stall a job. */
int32 VegSliceCandidates()
{
	return FMath::Max(CVarW2VegSlice.GetValueOnGameThread(), 1);
}

/**
 * W2STYLE（甲方「不符合画风」）: photoreal / dark vegetation assets have appeared next to the
 * stylised sets, and one realistic bush in a StyleHex meadow reads as a different art
 * direction. This whitelist keeps only the stylised sets the world actually uses - the
 * StyleHex FREE_Stylized_* grass / flowers / forest trees, the Mayu stylised grass and the
 * Iceland environment meshes - and every other vegetation bucket is skipped, so its instances
 * are never added and it costs no draw call.
 *
 * Two families pass without a path test, because neither is a vendor grass / flower / tree:
 *   * MeshPath == nullptr -> the project's OWN generated cards (cross card / plane + baked MI);
 *   * EVegLayer::Props    -> the scanned prop family (rocks / moss / tree roots), not vegetation.
 *
 * world.w1.styleonly 0 disables the filter (A/B).
 */
static TAutoConsoleVariable<int32> CVarW2StyleOnly(
    TEXT("world.w1.styleonly"), 1,
    TEXT("W2STYLE: 1 = only stylised vegetation meshes (StyleHex_Studio / StylizedGrassByMayu / "
         "Iceland_Environment / Free_Packs), 0 = every bucket (A/B)"),
    ECVF_Cheat);

bool VegStyleOnly()
{
	return CVarW2StyleOnly.GetValueOnGameThread() != 0;
}

/** W2STYLE: the art-style whitelist - substring match on the bucket's own mesh path. */
bool VegMeshMatchesStyle(const TCHAR* MeshPath)
{
	if (!VegStyleOnly() || MeshPath == nullptr)
	{
		return true;
	}
	static const TCHAR* const Allow[] = {TEXT("StyleHex_Studio"), TEXT("StylizedGrassByMayu"),
	                                     TEXT("Iceland_Environment"), TEXT("Free_Packs")};
	const FString Path(MeshPath);
	for (const TCHAR* Token : Allow)
	{
		if (Path.Contains(Token, ESearchCase::CaseSensitive))
		{
			return true;
		}
	}
	return false;
}

/** W2STYLE: may this bucket be drawn at all? Props and project-generated cards always pass. */
bool VegBucketStyleAllowed(EVegLayer Layer, const TCHAR* MeshPath)
{
	return MeshPath == nullptr || VegMeshMatchesStyle(MeshPath);   // turn 38: no props exemption
}


/**
 * W1: the cross-card mesh (two quads at 90 deg, 4 tris, UV 0-1 per quad, 100x100 units).
 *
 * "十字交叉: 每个近景草丛实例额外生成第二张垂直卡(yaw +90 度), 同桶同材质 -> 视觉体积翻倍
 * (三角 x2, 但实例数不变)". A second HISM instance would have doubled the MEASURED instance
 * count, so the second card is geometry instead: same bucket, same instance, twice the
 * triangles. Built by Tools/art/w1_make_assets.py into Content/Environment/Meshes; a missing
 * asset falls back to the single Plane (see LoadBucketMesh), so an unimported mesh can never
 * blank the grass layer.
 */
const TCHAR* const CrossCardMesh =
    TEXT("/Game/Environment/Meshes/SM_VegCrossCard/StaticMeshes/SM_VegCrossCard."
         "SM_VegCrossCard");

/**
 * W1: art-directed WORLD height (cm) per card species, per layer.
 *
 * E9 scaled the near cards by 0.75-1.25 x 1.5, which left 0.17-0.45 m cards in front of a
 * 1.7 m camera - that is the "太扁" in the user's words: from eye height every card is seen
 * from above, so a 30 cm card is a coloured quad lying on the floor. Each species is now
 * pinned to a world height instead (0 = keep the legacy range for that species):
 *   矮草档 0.35-0.50 m : grass_gm01_large 48 cm, celandine 42 cm
 *   高草档 0.70-0.95 m : grass_gm01_tall 92 cm, grass_gm01_mid 78 cm
 */
const float GNearCardHeightCm[GCardCount] = {92.0f, 78.0f, 48.0f, 0.0f, 0.0f, 42.0f, 0.0f};
/** TallForbs (0-15 m forb / fern mix): 0.58-0.72 m - the step between the two grass bands. */
const float GTllForbHeightCm[GCardCount] = {0.0f, 0.0f, 0.0f, 72.0f, 62.0f, 58.0f, 0.0f};
/** W1 near tall-grass layer (0-12 m): 0.88-1.10 m blades, so the grass stands IN the view. */
const float GNearTallHeightCm[GCardCount] = {110.0f, 104.0f, 96.0f, 100.0f, 92.0f, 88.0f, 0.0f};
/** W1: the 0-12 m tall-grass layer - clusters per 100 m^2 and its own radius. */
constexpr float NearTallGrassDensity = 40.0f;
constexpr float NearTallGrassRadiusCm = 1200.0f;

// ---------------------------------------------------------------------------
// E9: Megaplant trees replace the old CC0 island/pine trees
//
// The old tree set (island_tree_01/02/03, pine_tree_01, tree_small_02, quiver_tree_01) is no
// longer referenced anywhere - not by the manifest, not by ChooseRealAssetIndex, not here.
// The new trees are SkeletalMeshes, which a HISM cannot draw, so they are split by distance:
//   * <= 180 m, at most 60 of the NEAREST ones: a real USkeletalMeshComponent, forced to its
//     LAST skeletal LOD ("平面化": the last LOD of a Megaplant tree is a flat, few-hundred-
//     triangle silhouette, not the 300 k-triangle canopy);
//   * everything else: one flat impostor-card instance in a HISM, i.e. a billboard. No tree in
//     the world is ever drawn as a full 3-D canopy past the hero band.
// ---------------------------------------------------------------------------
constexpr float MegaTreeNearSkeletalCm = 18000.0f;   // W4: kept for the species/stat labels
constexpr int32 MegaTreeSkeletalMax = 0;             // W4: skeletal hero band removed
/**
 * C2: 树的性能修复（W4 遗留：4 个静态树网格只有 LOD0，300 m 内 46 M 三角）。
 *
 * 资产侧 LOD 这一轮不可用：Content/PCG/Trees/*.uasset 不在本会话的写权限内（只读资产），
 * `set_lods` 在 W4 也挂起过。所以走任务书允许的另一条路，并且是**两条一起**：
 *   1. 剔除距离 300 m → 150 m：面积按 r² 缩到 1/4，远处的 LOD0 树不再进光栅；
 *   2. 每 64 m chunk 最多 `MegaTreeMaxPerChunk` 棵：挡住「林区 chunk 一次种 30 棵」的尖峰；
 *   3. 密度重排：0–80 m 0.42/100 m²（行走时看得见树冠），80–150 m 0.10/100 m²（只留林线）。
 * 目标是「总三角 ≤25 M、p50 ≤16.6 ms」；实测数字见报告 §3 与 `world.c2.trees`。
 */
constexpr float MegaTreeNearSkeletalCm2 = 8000.0f; // C2: 0-80 m 全密度带
constexpr float MegaTreeFarEdgeCm = 15000.0f;      // C2: 150 m 剔除（W4 是 300 m）
/** C2: 每个 64 m chunk 的树上限（挡住林区 chunk 的密度尖峰）。 */
constexpr int32 MegaTreeMaxPerChunk = 10;   // turn 6: denser forest

/**
 * R7 (甲方"树调大一点"): one global multiplier on every real tree instance.
 *
 * 1.32 sits inside the 1.25-1.40 brief. It is applied at the *instance* scale on purpose:
 *   - the mesh pivot is the ground (bbox min Z ~ 0), so a uniform scale grows the crown and the
 *     trunk upward from the contact point - the root neither floats nor sinks;
 *   - the trunk collider is authored in MESH space inside the per-mesh BodySetup
 *     (`X/Y = clamp(Size.X*0.03, 35, 60)`, `Z = max(150, Size.Z*0.30)`, centred at Z/2), so the
 *     instance scale scales the world-space box for free - the 1.32x compensation the
 *     `[W5] trunk collision` log prints is automatic and needs no box edit;
 *   - the far impostor rows below get the same 1.32x so the billboard band does not shrink
 *     against the real trees at the LOD hand-over distance.
 */
constexpr float GMegaTreeScaleMul = 1.32f;
float MegaTreeDensityPer100m2(float DistanceCm)
{
	if (DistanceCm <= MegaTreeNearSkeletalCm2)
	{
						return 1.15f;   // turn 33: denser forest
	}
	if (DistanceCm <= MegaTreeFarEdgeCm)
	{
						return 0.32f;
	}
	return 0.0f;
}

/**
 * E9: the species table. Only variants that were measured (Z extent from the loaded skeletal
 * mesh) are listed, and every path is a real asset - a missing one is skipped with a warning
 * instead of silently falling back to another species.
 *
 * European_Beech and Rowan ship ONLY as saplings in this library (2.8 m), so they are not used
 * as canopy trees; Hornbeam / Black_Alder / Norway_Maple carry the mid-size broadleaf band.
 */
struct FMegaTreeSpecies
{
	const TCHAR* Key;
	const TCHAR* MeshPath;
	float HeightCm;     // measured Z extent of the source skeletal mesh
	float ForestWeight;
	float PlainsWeight;
	int32 CardBucket;   // index among the EVegLayer::Trees buckets
};

const FMegaTreeSpecies GMegaTreeSpecies[] = {
    {TEXT("English_Oak"), TEXT("/Game/Megaplant_Library/Tree_English_Oak/Tree_English_Oak_Forest_01/Tree_English_Oak_Forest_01_A"), 1712.0f, 0.20f, 0.22f, 0},
    {TEXT("Silver_Birch"), TEXT("/Game/Megaplant_Library/Tree_Silver_Birch/Tree_Silver_Birch_01/Tree_Silver_Birch_01_A"), 1492.0f, 0.16f, 0.20f, 0},
    {TEXT("Norway_Spruce"), TEXT("/Game/Megaplant_Library/Tree_Norway_Spruce/Tree_Norway_Spruce_01/Tree_Norway_Spruce_01_A"), 2684.0f, 0.09f, 0.06f, 2},
    {TEXT("European_Aspen"), TEXT("/Game/Megaplant_Library/Tree_European_Aspen/Tree_European_Aspen_01/Tree_European_Aspen_01_A"), 1413.0f, 0.12f, 0.16f, 3},
    {TEXT("Hornbeam"), TEXT("/Game/Megaplant_Library/Tree_Hornbeam/Tree_Hornbeam_01/Tree_Hornbeam_01_A"), 1559.0f, 0.14f, 0.14f, 0},
    {TEXT("Black_Alder"), TEXT("/Game/Megaplant_Library/Tree_Black_Alder/Tree_Black_Alder_01/Tree_Black_Alder_01_A"), 1567.0f, 0.10f, 0.06f, 0},
    {TEXT("Baltic_Pine"), TEXT("/Game/Megaplant_Library/Tree_Baltic_Pine/Tree_Baltic_Pine_01/Tree_Baltic_Pine_01_A"), 2569.0f, 0.09f, 0.04f, 1},
    {TEXT("Norway_Maple"), TEXT("/Game/Megaplant_Library/Tree_Norway_Maple/Tree_Norway_Maple_Forest_01/Tree_Norway_Maple_Forest_01_A"), 1223.0f, 0.14f, 0.16f, 0},
};
constexpr int32 GMegaTreeSpeciesCount = UE_ARRAY_COUNT(GMegaTreeSpecies);
/** W4: only these four species have an imported static mesh / HISM bucket. */
constexpr int32 GMegaTreeSpeciesUsed = 4;

/** E9: the card a species falls back to, and the card's own world height (cm). */
const float GMegaTreeCardHeightCm[] = {1450.0f, 2000.0f};
/**
 * W3: the card's own world WIDTH (cm). The island_tree_01 atlas is 2944x768, i.e. four
 * 736x768 views whose alpha silhouette measures 0.944-0.956 (w/h) per view. The quad has to
 * carry that ratio, otherwise the texture is stretched: the old 900x1450 / 620x2000 quads were
 * 0.62 / 0.31, which drew the round canopy as the 2-3x vertically stretched "black spire" the
 * user pointed at. Width = height * 0.952 (the measured silhouette ratio), so
 * 1450 -> 1380 and 2000 -> 1900.
 */
const float GMegaTreeCardWidthCm[] = {1380.0f, 1900.0f};

/** Species index by weight, forest vs plains. */
int32 PickMegaTreeSpecies(uint32 Hash, bool bPlains)
{
	float Total = 0.0f;
	for (int32 Index = 0; Index < GMegaTreeSpeciesUsed; ++Index)
	{
		Total += bPlains ? GMegaTreeSpecies[Index].PlainsWeight
		                 : GMegaTreeSpecies[Index].ForestWeight;
	}
	if (Total <= 0.0f)
	{
		return INDEX_NONE;
	}
	float Roll = (static_cast<float>(Hash & 0xFFFFu) / 65535.0f) * Total;
	for (int32 Index = 0; Index < GMegaTreeSpeciesUsed; ++Index)
	{
		Roll -= bPlains ? GMegaTreeSpecies[Index].PlainsWeight
		                : GMegaTreeSpecies[Index].ForestWeight;
		if (Roll <= 0.0f)
		{
			return Index;
		}
	}
	return GMegaTreeSpeciesUsed - 1;
}


const TCHAR* const ImpostorMaterial =
    TEXT("/Game/Environment/Materials/M_VegCard_Impostor.M_VegCard_Impostor");

/**
 * W3 (user "干旱区草偏黄更自然"): the S28 grass master only exposes texture parameters - no
 * tint/vector parameter - so a MID cannot colour it. M_Grass_Dry is a duplicate of that master
 * with one VectorParameter "DryTint" multiplied into BaseColor; the two arid geometry-grass
 * buckets use it, the wet buckets keep the untouched S28 material.
 */
const TCHAR* const DryGrassMaterial =
    TEXT("/Game/Environment/Materials/M_Grass_Dry.M_Grass_Dry");
/** Hue ~51 deg, brightness x0.9 (the task's dry-grass band is 45-60 deg). */
const FLinearColor DryGrassTint(0.90f, 0.84f, 0.45f, 1.0f);

/**
 * W3: ground textures tile at 8-14 m and are the highest-frequency layer left in the shot, so
 * the 8x default anisotropic filter was the last source of grazing-angle shimmer. 16x is what
 * the ground LOD group supports on this hardware (the E6 report's moire leftover).
 */
void EnsureGroundAnisotropy()
{
	static bool bDone = false;
	if (bDone)
	{
		return;
	}
	bDone = true;
	if (IConsoleVariable* Var =
	        IConsoleManager::Get().FindConsoleVariable(TEXT("r.MaxAnisotropy")))
	{
		const int32 Before = Var->GetInt();
		if (Before < 16)
		{
			Var->Set(16, ECVF_SetByCode);
		}
		UE_LOG(LogWorldVeg, Display, TEXT("[W3] r.MaxAnisotropy %d -> %d"), Before,
		       Var->GetInt());
	}
}

/** One HISM bucket. MeshPath != nullptr -> its own mesh (geometry layer). */
struct FBucketDef
{
	const TCHAR* MeshPath;
	const TCHAR* MiOrMaterial;   // "MI_x"/"M_x" -> Environment/Materials, "mi:x" -> Instances,
	                             // "p:<object path>" -> a scanned prop's own material instance
	EVegLayer Layer;
	int32 Card;                  // index into GCards, -1 for geometry / impostor / prop
	float WidthCm;
	float HeightCm;
	// E5 scanned props only (defaults keep every existing row untouched)
	int8 PropBiome = -1;         // dominant family, for the shadow/stat decisions
	float PropTargetCm = 0.0f;   // art-directed real-world largest dimension
	float PropWeights[3] = {0.0f, 0.0f, 0.0f};   // forest / slope / river participation
	// E6: a flat ground-decal scan (moss patch). Sunk into the surface, shrunk and tilted to
	// the local terrain normal so its rim is buried instead of floating like a sticker.
	bool bGroundDecal = false;
	// E7: a boulder / rubble bucket. Every instance is sunk 30-50 % of its OWN world height
	// along -Z (per instance, from the mesh bounds x this instance's scale) so a stone never
	// sits fully proud of the ground, and a share of the pieces is emitted as 4-8 stone
	// clusters instead of one lonely rock every 10 m.
	bool bStone = false;
	// Z8 (P0 用户反馈「草甸里竖着插了一堆枯枝」): a tree-root scan. The mesh is authored
	// roots-up, so the yaw-only prop rotation stood it on end and a 200 cm root read as a
	// bundle of stakes. Laid on its side (pitch 90) and sunk it reads as fallen deadfall,
	// which is what a root belongs to on an open meadow.
	bool bLayFlat = false;
};

const FBucketDef GBucketDefs[] = {
    // 0-4: W1 几何草（0-12 m 近带 3 桶 LOD0 / 12-40 m 中带 2 桶 LOD1）—— 必须与上面的
    //      GGeoGrassTargetCm / GGeoGrassBand / GGeoGrassForcedLod 同序。
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 0, 0.0f, 0.0f},
    {GGeoGrassMeshLarge, nullptr, EVegLayer::NearGeometry, 1, 0.0f, 0.0f},
    {GGeoGrassMeshMid, nullptr, EVegLayer::NearGeometry, 2, 0.0f, 0.0f},
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 3, 0.0f, 0.0f},
    {GGeoGrassMeshMid, nullptr, EVegLayer::NearGeometry, 4, 0.0f, 0.0f},
    // 5-6: W2 干旱群系物种（同一批网格的矮定标 = 0.72 / 0.64 m）。
    //      `M_S28_grass_medium_01` 只暴露贴图参数（BaseColorTexture/NormalTexture/
    //      MetallicRoughness/…），没有任何 tint/vector 参数，所以「颜色偏黄绿」这一条
    //      不能靠 MID 染色，只能靠「矮 + 稀疏 + 干旱地面色」—— 见报告 §3 遗留 1。
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 5, 0.0f, 0.0f},
    {GGeoGrassMeshMid, nullptr, EVegLayer::NearGeometry, 6, 0.0f, 0.0f},
    // 3-6: cards mixed into the near band
    {nullptr, TEXT("mi:baked_grass_gm01_tall"), EVegLayer::NearCards, 0, 16.6f, 33.2f},
    {nullptr, TEXT("mi:baked_grass_gm01_mid"), EVegLayer::NearCards, 1, 23.0f, 22.0f},
    {nullptr, TEXT("mi:baked_grass_gm01_large"), EVegLayer::NearCards, 2, 34.0f, 15.0f},
    {nullptr, TEXT("mi:baked_celandine_01_c"), EVegLayer::NearCards, 5, 26.0f, 18.0f},
    // 7-9: tall forbs / ferns mixed into the 0-15 m band
    {nullptr, TEXT("mi:baked_grass_gm02_e"), EVegLayer::TallForbs, 3, 45.0f, 42.0f},
    {nullptr, TEXT("mi:baked_fern_02_b"), EVegLayer::TallForbs, 4, 102.0f, 44.0f},
    {nullptr, TEXT("mi:baked_celandine_01_c"), EVegLayer::TallForbs, 5, 26.0f, 18.0f},
    // 10-13: 20-150 m
    {nullptr, TEXT("mi:baked_grass_gm01_tall"), EVegLayer::MidCards, 0, 16.6f, 33.2f},
    {nullptr, TEXT("mi:baked_grass_gm01_mid"), EVegLayer::MidCards, 1, 23.0f, 22.0f},
    {nullptr, TEXT("mi:baked_grass_gm01_large"), EVegLayer::MidCards, 2, 34.0f, 15.0f},
    {nullptr, TEXT("mi:baked_grass_gm02_e"), EVegLayer::MidCards, 3, 45.0f, 42.0f},
    // 14-16: 150-400 m
    {nullptr, TEXT("mi:baked_grass_gm02_e"), EVegLayer::FarCards, 3, 45.0f, 42.0f},
    {nullptr, TEXT("mi:baked_fern_02_b"), EVegLayer::FarCards, 4, 102.0f, 44.0f},
    {nullptr, TEXT("mi:baked_shrub_01_a"), EVegLayer::FarCards, 6, 46.0f, 43.0f},
    // 17: 400 m - 1 km impostor, 18: 1 km - 4 km large canopy impostor
    // R7: 900 -> 1188 and 3000 -> 3960 (= x1.32) so the billboard band matches the taller real
    // trees; HeightCm also drives the impostor's Z placement (Ground + HeightCm*0.5), so the
    // billboards stay on the ground without a second edit.
    {nullptr, nullptr, EVegLayer::Impostors, -1, 1188.0f, 1188.0f},
    {nullptr, nullptr, EVegLayer::Impostors, -1, 3960.0f, 3960.0f},
    // ---- E5: the S52 scanned props, merged to SIX buckets (the lead's round-2 budget).
    //
    // Why six and not thirteen: a HISM component draws exactly one mesh, so every extra prop
    // mesh is an extra draw call, and the first pass measured 12-13 of them active at once
    // against a <= 6-8 budget for the whole layer. The merge keeps one bucket per
    // SIZE CLASS x FAMILY - large stone / medium stone / rubble / tree root / moss patch /
    // deadwood - and the per-instance variety now comes from yaw, +/-25 % scale, +/-12 %
    // non-uniform XY warp and the fact that each family covers several biomes.
    //
    // PropWeights are PER BIOME (forest / slope / river): a bucket participates in every biome
    // whose column is > 0, which is how the rubble bucket serves both the slope and the river
    // bank without a second draw call.
    //
    // E7 (user "石头不要完全漏出地面 / 石头太过零散 / 不要枯树"):
    //   * the deadwood bucket (tree_branch_wood_medium_15) is GONE - it was the "枯木" the user
    //     pointed at, and removing it drops the prop layer from 6 buckets to 5 draw calls;
    //   * the three stone buckets carry bStone = true, which sinks them 30-50 % of their own
    //     height and lets 30 % of the stone pieces form 4-8 piece clusters;
    //   * the FOREST column stone weights are halved, which (after normalisation against the
    //     root / moss weights) is exactly -30 % stone instances in the forest;
    //   * slope / river stone density is cut by GPropDensities below (1.0 -> 0.70, 2.0 -> 1.40).
    //                                                     dominant  target  forest slope river
    {TEXT("/Game/Environment/Props/forest_american_rock_boulder_stone_large_01/SM_forest_american_rock_boulder_stone_large_01"),
     TEXT("p:/Game/Environment/Props/forest_american_rock_boulder_stone_large_01/MI_forest_american_rock_boulder_stone_large_01"),
     EVegLayer::Props, -1, 0.0f, 0.0f, 1, 273.0f, {0.125f, 1.00f, 0.15f}, false, true},
    {TEXT("/Game/Environment/Props/forest_american_rock_boulder_stone_medium_02/SM_forest_american_rock_boulder_stone_medium_02"),
     TEXT("p:/Game/Environment/Props/forest_american_rock_boulder_stone_medium_02/MI_forest_american_rock_boulder_stone_medium_02"),
     EVegLayer::Props, -1, 0.0f, 0.0f, 1, 190.0f, {0.175f, 1.00f, 0.55f}, false, true},
    {TEXT("/Game/Environment/Props/forest_american_rock_boulder_stone_small_05/SM_forest_american_rock_boulder_stone_small_05"),
     TEXT("p:/Game/Environment/Props/forest_american_rock_boulder_stone_small_05/MI_forest_american_rock_boulder_stone_small_05"),
     EVegLayer::Props, -1, 0.0f, 0.0f, 2, 45.0f, {0.05f, 0.55f, 1.00f}, false, true},
    {TEXT("/Game/Environment/Props/forest_american_tree_root_mixed_medium_01/SM_forest_american_tree_root_mixed_medium_01"),
     TEXT("p:/Game/Environment/Props/forest_american_tree_root_mixed_medium_01/MI_forest_american_tree_root_mixed_medium_01"),
     EVegLayer::Props, -1, 0.0f, 0.0f, 0, 200.0f, {0.12f, 0.00f, 0.03f}, false, false, true},
    {TEXT("/Game/Environment/Props/forest_american_ground_mossy_mixed_medium/SM_forest_american_ground_mossy_mixed_medium"),
     TEXT("p:/Game/Environment/Props/forest_american_ground_mossy_mixed_medium/MI_forest_american_ground_mossy_mixed_medium"),
     EVegLayer::Props, -1, 0.0f, 0.0f, 0, 140.0f, {0.30f, 0.00f, 0.08f}, true},
    // ---- W4: Megaplant trees as REAL static meshes (no billboard cards) ----
    //
    // Each species' Forest_01/01_A skeletal mesh was exported to FBX and re-imported as a
    // StaticMesh by Tools/art/w4_graph_trees.py (English_Oak / Silver_Birch / Norway_Spruce /
    // European_Aspen). The four HISM buckets below are the draw path; the PCG graph
    // /Game/PCG/PCG_Trees carries the same four meshes for the procedural layout contract.
    // W4 removed the old impostor-quad buckets entirely: the current tree layer must be 3-D at
    // every distance (client: "树是真正的 3D 模型，远景林线也是模型").
    {TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Forest_Sample/Meshes/Trees/SM_Tree_Broadleaf_1.SM_Tree_Broadleaf_1"), nullptr,
     EVegLayer::Trees, -1, 0.0f, 0.0f},
    {TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Forest_Sample/Meshes/Trees/SM_Tree_Birch_1.SM_Tree_Birch_1"), nullptr,
     EVegLayer::Trees, -1, 0.0f, 0.0f},
    {TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Forest_Sample/Meshes/Trees/SM_Tree_Broadleaf_2.SM_Tree_Broadleaf_2"), nullptr,
     EVegLayer::Trees, -1, 0.0f, 0.0f},
    {TEXT("/Game/StyleHex_Studio/Free_Packs/FREE_Stylized_Forest_Sample/Meshes/Trees/SM_Tree_Birch_2.SM_Tree_Birch_2"), nullptr,
     EVegLayer::Trees, -1, 0.0f, 0.0f},
    // ---- E9: ground cover (user "地表太光秃") ----
    // Wide, low cards that lie over the bare terrain between the grass clumps, 0-25 m only.
    // They reuse the baked shrub/fern card MIs (no new assets), at ~1.0-1.4 m so a seam of soil
    // is covered by a mat instead of showing the ground material. Sized DOWN from the first pass
    // (150x115 / 170x85) because at 1.7 m a card sits at eye height and the camera ends up
    // inside a leaf; 0.8-1.5 m was the brief and the low end is what reads as cover.
    {nullptr, TEXT("mi:baked_shrub_01_a"), EVegLayer::GroundCover, 6, 115.0f, 90.0f},
    {nullptr, TEXT("mi:baked_fern_02_b"), EVegLayer::GroundCover, 4, 130.0f, 70.0f},
    // ---- W8: flowers (「草地上要有花」) - same StyleHex pack, every mesh carries its own
    //      MI_Fol_Foliage_Atlas, so the material override stays nullptr. Cards 7..11 continue
    //      the NearGeometry key space (0..6 = grass species); BucketFor matches the Card key,
    //      so the flower pass addresses these rows without touching the grass rows.
    {GFlowerMeshClump1, nullptr, EVegLayer::NearGeometry, 7, 0.0f, 0.0f},
    {GFlowerMeshClump2, nullptr, EVegLayer::NearGeometry, 8, 0.0f, 0.0f},
    {GFlowerMeshClump3, nullptr, EVegLayer::NearGeometry, 9, 0.0f, 0.0f},
    {GFlowerMeshClump4, nullptr, EVegLayer::NearGeometry, 10, 0.0f, 0.0f},
    {GFlowerMeshPlant1, nullptr, EVegLayer::NearGeometry, 11, 0.0f, 0.0f},
    // ---- Z4: 三色调几何草（物种 0..4 x tone 0..2 = 15 行，index 38..52）----
    //
    // 一个 HISM 桶只有一个材质，而"同一片草原混 3 种色调"要求同一物种能有三种颜色，所以
    // 每个在用的物种复制成三条：Card 仍然写物种键（0..4），因为高度/LOD 表是按 Card 查的
    // （GGeoGrassTargetCm / GGeoGrassForcedLod），而 BucketFor() 先命中原来的 0..6 行、
    // 不会误把基础行返回给 tone 通路 —— tone 桶由 GrassToneBucket() 直接寻址。
    //
    // 干旱物种（Card 5/6）不再单独建行：tone 2（枯黄）就是干旱观感，且它与湿润物种同网格，
    // 差别只有定标高度（38/35 cm -> 42/42 cm）。行数：15（+6 态 draw call，旧 7 行留空）。
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 0, 0.0f, 0.0f},   // 39 tone0
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 0, 0.0f, 0.0f},   // 40 tone1
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 0, 0.0f, 0.0f},   // 41 tone2
    {GGeoGrassMeshLarge, nullptr, EVegLayer::NearGeometry, 1, 0.0f, 0.0f},  // 42
    {GGeoGrassMeshLarge, nullptr, EVegLayer::NearGeometry, 1, 0.0f, 0.0f},  // 43
    {GGeoGrassMeshLarge, nullptr, EVegLayer::NearGeometry, 1, 0.0f, 0.0f},  // 44
    {GGeoGrassMeshMid, nullptr, EVegLayer::NearGeometry, 2, 0.0f, 0.0f},    // 45
    {GGeoGrassMeshMid, nullptr, EVegLayer::NearGeometry, 2, 0.0f, 0.0f},    // 46
    {GGeoGrassMeshMid, nullptr, EVegLayer::NearGeometry, 2, 0.0f, 0.0f},    // 47
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 3, 0.0f, 0.0f},   // 48
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 3, 0.0f, 0.0f},   // 49
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 3, 0.0f, 0.0f},   // 50
    {GGeoGrassMeshMid, nullptr, EVegLayer::NearGeometry, 4, 0.0f, 0.0f},    // 51
    {GGeoGrassMeshMid, nullptr, EVegLayer::NearGeometry, 4, 0.0f, 0.0f},    // 52
    {GGeoGrassMeshMid, nullptr, EVegLayer::NearGeometry, 4, 0.0f, 0.0f},    // 53
    // ---- Z8: 近景细节草（0-6 m 追加层，lead 反馈"眼高 1.7 m 是绿地毯"）----
    // 按 tone 拆 3 行、密度 ~400/100m²。R7 把 tone1 那行换成更细的 Clump_3（1172 三角，Card 2 =
    // 32 cm、LOD0）：三行里有一行是"叶尖更碎"的网格，近景才不会全是同一株 255 三角的粗叶簇。
    // 只用 1/3 行换细网格是算过帐的：6 m 内约 500 株，Clump_3 占 ~28 % 即 +130 k 三角，落在
    // [PERF] 的余量里；三行全换会 +450 k，直接吃掉帧时间。
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 0, 0.0f, 0.0f},   // 54 tone0 (Clump_1)
    {GGeoGrassMeshMid, nullptr, EVegLayer::NearGeometry, 2, 0.0f, 0.0f},    // 55 tone1 (Clump_3)
    {GGeoGrassMeshTall, nullptr, EVegLayer::NearGeometry, 0, 0.0f, 0.0f},   // 56 tone2 (Clump_1)
};
constexpr int32 GBucketCount = UE_ARRAY_COUNT(GBucketDefs);
/** Z4: 第一行三色调草桶（= 上面表里第一个 Z4 tone 行的下标）。 */
constexpr int32 GZ4GrassToneBucketFirst = 39;   // 表尾 38 行是 SM_Fol_Plant_1(花)，三色调草桶从 39 起
/** Z4: 5 个在用物种 x 3 tone。 */
constexpr int32 GZ4GrassToneBucketCount = 15;
/**
 * Z8: 近景细节草（0-6 m）。lead 的原话是"眼高 1.7 m 地面是绿地毯，草只到脚踝"。
 * R7 复核：这条层的尺度和"巨大尖刺"无关 —— 真正的原因是近带主层 52/61 cm × TuftScale 1.38
 * 已经到 84 cm，加上斑块门缺失（整屏 100 % 绿），于是眼高机位看到的就是一排放大三角。R7 把
 * 主层降到 36/40/32 cm 之后，这条 6 m 层仍然保留，但**株高压到 0.92-1.06 抖动 × 0.85-1.15 的
 * 比例缩放**，最高 32*1.06*1.15 = 39 cm，不再越过主层；它的价值是"脚下能数清叶片"的细碎感。
 * 3 行按 tone 拆，索引接在三色调草行之后（54..56），tone 仍用 (Index - 39) % 3 求。
 */
constexpr int32 Z4NearDetailBucketFirst = 54;
constexpr int32 Z4NearDetailBucketCount = 3;
constexpr float Z4NearDetailCm = 600.0f;
constexpr float Z4NearDetailDensity = 400.0f;

/** clusters per 100 m^2 */
const float GLayerDensity[static_cast<int32>(EVegLayer::Count)] = {
    0.0f,    // NearGeometry (W1: the geometry pass below has its own per-band densities)
    420.0f,  // NearCards   (W1 card layer - OFF by default, kept for world.w1.cards 1)
    36.0f,   // TallForbs   (card layer, OFF by default)
    5.0f,    // MidCards    (card layer, OFF by default)
    1.0f,    // FarCards    (card layer, OFF by default)
    0.0f,    // Impostors (per-band densities below)
    0.0f,    // Props (density is per biome, in GPropDensities below)
    0.0f,    // Trees (E9: per-biome density in GMegaTreeDensity, own pass)
    14.0f,   // GroundCover (card layer, OFF by default)
};

/**
 * W1（甲方「不要用贴图草，用模型」）: 卡片草层总开关。
 *
 * 0（默认）= 只画几何草：0-12 m 近带 + 12-40 m 中带，40 m 外没有草。
 * 1 = 回到 W1 第一版的卡片方案（放大 + 十字交叉 + 420 簇/100 m^2），只用于 A/B 取证。
 */
static TAutoConsoleVariable<int32> CVarW1Cards(
    TEXT("world.w1.cards"), 0,
    TEXT("W1: 1 = texture-card grass (legacy/A-B), 0 = geometry grass only (default)"),
    ECVF_Cheat);

bool GrassCardsEnabled()
{
	return CVarW1Cards.GetValueOnGameThread() != 0;
}

/** W1: the card layers this switch owns. Trees / props / impostors are not grass. */
bool IsGrassCardLayer(EVegLayer Layer)
{
	return Layer == EVegLayer::NearCards || Layer == EVegLayer::TallForbs ||
	       Layer == EVegLayer::MidCards || Layer == EVegLayer::FarCards ||
	       Layer == EVegLayer::GroundCover;
}
/** impostor density per 100 m^2: 400 m-1 km dense, 1-4 km silhouette only */
const float GImpostorDensityNear = 0.25f;
const float GImpostorDensityFar = 0.01f;

/**
 * E5: scanned props per 100 m^2 OF THEIR OWN BIOME (forest / slope / river).
 *
 * The lead's acceptance ranges are forest 1.5-3 and slope 0.5-1.5; river has no number, only
 * "along the water weight", so it is set to roughly the forest figure and gated by the river /
 * lake carve diagnostics. The effective density inside a biome is the table value x the biome
 * support (see the placement pass), so world.veg.props has to measure it back - the numbers
 * above are expectations, not claims.
 *
 * E7: slope 1.0 -> 0.70 and river 2.0 -> 1.40 (stone -30 %, measured 0.91-1.39 -> 0.6-1.0).
 * The math is exact: pieces(family) = Count * P(family) and both factors scale with the
 * density, so Count * P(family) = 4.096 * GPropDensities[family] * support, i.e. a 0.70x
 * density is a 0.70x measured density whatever the forest/slope/river mix is.
 */
const float GPropDensities[3] = {
            0.05f, // forest props -- Z4 把 turn 34 关掉的石头散布重新打开（任务 4 要半埋石簇）
            0.10f, // slope        每个 64 m chunk 约 9 个候选，再由 Z4StoneClumpFactor 分档
            0.08f, // river
};

/**
 * E7: how the stone pieces are distributed.
 *
 * "石头太过零散" -> 30 % of the stone PIECES have to sit in clusters of 4-8 inside a 5 m
 * radius; the rest stay single. The cluster piece budget is taken out of the same stone
 * budget as the singles, so clustering does not raise the stone count: the -30 % density
 * cut and "30 % clustered" are both true at the same time.
 */
constexpr float RockClusterPieceShare = 0.42f;   // Z4: 0.30 -> 0.42，石头读起来是簇而不是孤立散点
/**
 * E7: the credit gate is deliberately a little above the 30 % target. A chunk's cluster room
 * is an integer (0.30 x a 60-piece budget = 18), so per-chunk rounding and the last partial
 * cluster always leave a few pieces on the table; measuring 0.21-0.24 with a 0.30 gate is what
 * put this at 0.36. The budget itself stays at RockClusterPieceShare so the stone count does
 * not move - this only pushes the ACHIEVED share back onto 30 %.
 */
constexpr float RockClusterGateShare = 0.36f;
constexpr int32 RockClusterMinPieces = 4;
constexpr int32 RockClusterMaxPieces = 8;
constexpr float RockClusterRadiusCm = 500.0f;
/**
 * E9 (user "石头还是没有放进地里，全都平放在表面"): the bury is 50-75 % of the stone's OWN height
 * plus a fixed 5-10 cm, and the placement now tilts every stone to the local terrain normal, so
 * a stone on a 30 deg bank lies IN the bank instead of floating flat on it. E7 used 30-50 % with
 * no tilt, which is exactly the "flat on the surface" the user still sees.
 */
constexpr float RockSinkMinFraction = 0.65f;   // turn 33: deeper sink, no clipping
constexpr float RockSinkMaxFraction = 0.88f;
/** E9: extra fixed bury on top of the proportional one, so even a 45 cm pebble is half in. */
constexpr float RockExtraSinkMinCm = 15.0f;
constexpr float RockExtraSinkMaxCm = 28.0f;
/** E9: how far a stone's up axis is allowed to follow the slope. */
constexpr float RockNormalAlignMaxDeg = 38.0f;

/**
 * E9 evidence switch: 1 = the E8 look (no Megaplant trees, no ground cover, 150 near cards at
 * 1.0x, 30-50 % rock bury with no terrain tilt). Only for the same-camera before/after shots of
 * world.e9shots; it never runs unless the cvar is set by hand.
 */
static TAutoConsoleVariable<int32> CVarE9Legacy(
    TEXT("world.e9.legacy"), 0,
    TEXT("E9: 1 = pre-E9 vegetation (no Megaplant trees/ground cover, old card density + rock "
         "bury), 0 = E9 (default)"),
    ECVF_Cheat);
/** E9: values the rebuild pass writes from the cvar, read back by ApplyInstances/EmitPropInstance. */
float GE9RockSinkMin = RockSinkMinFraction;
float GE9RockSinkMax = RockSinkMaxFraction;
float GE9RockExtraSinkMin = RockExtraSinkMinCm;
float GE9RockExtraSinkMax = RockExtraSinkMaxCm;
float GE9RockTilt = 1.0f;
float GE9NearCardScale = 1.5f;

/** biome (Plains Forest Desert Volcano Ocean Alpine Lake) -> card weights */
const float GBiomeCards[7][GCardCount] = {
    {0.34f, 0.28f, 0.18f, 0.06f, 0.02f, 0.12f, 0.00f},
    {0.10f, 0.24f, 0.08f, 0.06f, 0.34f, 0.06f, 0.12f},
    {0.05f, 0.10f, 0.34f, 0.20f, 0.01f, 0.30f, 0.00f},
    {0.05f, 0.05f, 0.40f, 0.15f, 0.00f, 0.35f, 0.00f},
    {0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f},
    {0.05f, 0.10f, 0.35f, 0.10f, 0.05f, 0.35f, 0.00f},
    {0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f},
};

uint32 HashChunk(int32 Seed, int32 ChunkX, int32 ChunkY, int32 Layer)
{
	uint32 Hash = static_cast<uint32>(Seed) * 2654435761u;
	Hash ^= static_cast<uint32>(ChunkX) * 2246822519u;
	Hash = (Hash << 13) | (Hash >> 19);
	Hash ^= static_cast<uint32>(ChunkY) * 3266489917u;
	Hash = (Hash << 17) | (Hash >> 15);
	Hash ^= static_cast<uint32>(Layer) * 668265263u;
	Hash ^= Hash >> 15;
	return Hash != 0u ? Hash : 0x9E3779B9u;
}

EVegLayer LayerOfDistance(float DistanceCm)
{
	if (DistanceCm <= NearRadiusCm)
	{
		return EVegLayer::NearCards;
	}
	if (DistanceCm <= MidRadiusCm)
	{
		return EVegLayer::MidCards;
	}
	if (DistanceCm <= FarRadiusCm)
	{
		return EVegLayer::FarCards;
	}
	return EVegLayer::Impostors;
}

/**
 * Card rotation for a world yaw. The quad must end up with its normal horizontal and its
 * texture v = 0 on the TOP edge: FRotationMatrix::MakeFromXZ(X, Z) builds Y = Z x X, so X has to
 * be the negative of the naive right vector or every card renders upside down.
 */
FQuat CardQuat(float YawDeg)
{
	const float Rad = FMath::DegreesToRadians(YawDeg);
	const FVector Normal(FMath::Cos(Rad), FMath::Sin(Rad), 0.0f);
	const FVector Right(FMath::Sin(Rad), -FMath::Cos(Rad), 0.0f);
	return FRotationMatrix::MakeFromXZ(Right, Normal).ToQuat();
}


/**
 * The simulated ground (FSimRuntime::GroundHeightCm) and the rendered terrain mesh do not
 * agree: measured at the spawn, the pawn stands with its feet at 1690 cm while the sim reports
 * 1608 cm, i.e. the render surface is 82 cm higher (E2a saw up to 2 m). Scattering on the sim
 * height buries every plant. This grid traces the real surface and is interpolated per
 * instance. Two tiers: 8 m spacing near the camera, 32 m spacing for the distance bands.
 */
struct FVegHeightGrid
{
	FVector2D Origin = FVector2D::ZeroVector;
	float Spacing = 800.0f;
	int32 Dim = 0;
	TArray<float> Correct;      // worldZ - simZ
	bool bValid = false;

	float At(float X, float Y) const
	{
		if (!bValid || Dim < 2)
		{
			return 0.0f;
		}
		const float Fx = (X - Origin.X) / Spacing;
		const float Fy = (Y - Origin.Y) / Spacing;
		const int32 X0 = FMath::Clamp(FMath::FloorToInt(Fx), 0, Dim - 2);
		const int32 Y0 = FMath::Clamp(FMath::FloorToInt(Fy), 0, Dim - 2);
		const float Tx = FMath::Clamp(Fx - X0, 0.0f, 1.0f);
		const float Ty = FMath::Clamp(Fy - Y0, 0.0f, 1.0f);
		auto Sample = [this](int32 Ix, int32 Iy)
		{ return Correct[Iy * Dim + Ix]; };
		const float A = FMath::Lerp(Sample(X0, Y0), Sample(X0 + 1, Y0), Tx);
		const float B = FMath::Lerp(Sample(X0, Y0 + 1), Sample(X0 + 1, Y0 + 1), Tx);
		return FMath::Lerp(A, B, Ty);
	}
};

/**
 * Ground correction against the RENDERED surface.
 *
 * Two failure modes were measured and are both handled here:
 *   1. the pawn on the grid centre lifted the whole near band (ignored actor);
 *   2. a trace from +50 m hits the FIRST thing under it, i.e. tree canopies and boulders, and
 *      those hits became +300..+800 cm corrections that lifted every plant next to a tree into
 *      the air ("vegetation floating in the sky" in grass_2m.png).
 * So a hit more than 200 cm above the simulated ground is treated as a prop: the trace is
 * repeated from just above the simulated surface, and the result is clamped to +/-200 cm.
 */
float TraceGroundCorrect(UWorld* World, float X, float Y, float SimZ, const AActor* IgnoreActor)
{
	FCollisionQueryParams Params(SCENE_QUERY_STAT(E2bVegGround), /*bTraceComplex=*/true);
	if (IgnoreActor != nullptr)
	{
		Params.AddIgnoredActor(IgnoreActor);
	}
	// Multi trace and keep the first TERRAIN hit: a single trace from +50 m hits tree canopies
	// and boulders first, and using those lifted whole clusters into the air. Only hits whose
	// actor is the world view (which owns the terrain mesh) are the surface we want.
	TArray<FHitResult> Hits;
	World->LineTraceMultiByChannel(Hits, FVector(X, Y, SimZ + 5000.0f), FVector(X, Y, SimZ - 5000.0f),
	                               ECC_Visibility, Params);
	for (const FHitResult& Hit : Hits)
	{
		if (Hit.GetComponent() != nullptr && Hit.GetComponent()->IsA<UFactoryTerrainChunkMesh>())
		{
			return static_cast<float>(Hit.ImpactPoint.Z) - SimZ;
		}
	}
	return 0.0f;
}

/**
 * Far field: there is no collision beyond the built tile window, so a trace cannot answer. The
 * terrain mesh renders a smoothed version of the same heights (E2a measured a ~2 m gaussian
 * pass), so the far bands use a 5x5 tile average of GroundHeightCm - same coordinate system,
 * low-passed like the mesh.
 */
float SmoothedSimHeight(const World::Game::FSimRuntime& Runtime, int32 TileX, int32 TileY)
{
	float Sum = 0.0f;
	for (int32 Dy = -2; Dy <= 2; ++Dy)
	{
		for (int32 Dx = -2; Dx <= 2; ++Dx)
		{
			Sum += static_cast<float>(Runtime.GroundHeightCm(TileX + Dx, TileY + Dy));
		}
	}
	return Sum / 25.0f;
}

/** Best estimate of the visible surface under a point (trace first, smoothed sim as fallback). */
float SurfaceZAt(UWorld* World, const World::Game::FSimRuntime& Runtime, float X, float Y,
                 float SimZ)
{
	const float Correction = TraceGroundCorrect(World, X, Y, SimZ, nullptr);
	if (!FMath::IsNearlyZero(Correction))
	{
		return SimZ + Correction;
	}
	return SmoothedSimHeight(Runtime, FMath::FloorToInt(X / 100.0f), FMath::FloorToInt(Y / 100.0f));
}

/**
 * E3 P0: the surface the RENDERER draws, read out of the terrain chunk meshes.
 *
 * Why traces cannot answer this: the LOD rings upload `bCollision=false` meshes and the near
 * window only keeps complex collision for the 3x3 chunks around the player, so every trace
 * further out misses - E2b measured traced=0/2000 for the 400 m-4 km band no matter which
 * filter/channel/complex flag was used. The impostors were therefore placed on
 * SmoothedSimHeight (a 5x5-tile average of the 1 m world data) while the far field DRAWS a
 * 32 m Catmull-Rom mesh of the same field. On terraced lowland those two surfaces are metres
 * apart wherever a terrace riser sits inside a 32 m cell - exactly the rows of trees hanging
 * in the air in build/e2c/terrain_after.png.
 *
 * This sampler reads the vertex lattices the LOD/near components actually uploaded
 * (UFactoryTerrainChunkMesh -> FProcMeshSection) and evaluates the triangle the rasteriser
 * draws, so placement and measurement share the screen's numbers: same source as the mesh,
 * no ray, no collision. Cost is a copy of the Z values only (1 MB per 250k vertices), taken
 * once per scatter rebuild.
 */
struct FRenderedTerrainSampler
{
	/** One regular vertex lattice copied out of one chunk mesh section. */
	struct FLattice
	{
		float OriginX = 0.0f;
		float OriginY = 0.0f;
		float SpacingX = 0.0f;
		float SpacingY = 0.0f;
		int32 CountX = 0;
		int32 CountY = 0;
		TArray<float> Heights;

		float At(int32 Ix, int32 Iy) const { return Heights[Iy * CountX + Ix]; }
	};

	TArray<FLattice> Lattices;
	int32 MeshCount = 0;
	int32 VertexCount = 0;
	/** Lattices with a >= 16 m cell: the far field (32 m) and the horizon skirt (128 m). */
	int32 CoarseLattices = 0;

	void Reset()
	{
		for (FLattice& Lattice : Lattices)
		{
			Lattice.Heights.Reset();
		}
		Lattices.Reset();
		MeshCount = 0;
		VertexCount = 0;
		CoarseLattices = 0;
	}

	void Build(UWorld* World);
	bool Sample(float X, float Y, float& OutZ) const;
};

void FRenderedTerrainSampler::Build(UWorld* World)
{
	Reset();
	if (World == nullptr)
	{
		return;
	}
	AFactoryWorldView* View = nullptr;
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		View = *It;
		break;
	}
	if (View == nullptr)
	{
		return;
	}
	TArray<UFactoryTerrainChunkMesh*> Meshes;
	View->GetComponents<UFactoryTerrainChunkMesh>(Meshes);
	for (UFactoryTerrainChunkMesh* Mesh : Meshes)
	{
		if (Mesh == nullptr || !Mesh->IsRegistered() || !Mesh->GetVisibleFlag())
		{
			continue;
		}
		const FProcMeshSection* Section = Mesh->GetProcMeshSection(0);
		if (Section == nullptr)
		{
			continue;
		}
		const TArray<FProcMeshVertex>& Verts = Section->ProcVertexBuffer;
		const int32 Total = Verts.Num();
		if (Total < 4)
		{
			continue;
		}
		// Vertices are written in world centimetres by BuildGrid; the component transform is
		// identity in practice, but apply it so a moved view actor cannot desync the sampler.
		const FTransform Xf = Mesh->GetComponentTransform();
		const bool bIdentity = Xf.GetRotation().IsIdentity() &&
		                       Xf.GetTranslation().IsNearlyZero() &&
		                       Xf.GetScale3D().Equals(FVector::OneVector, 0.001);
		auto PosAt = [&Verts, &Xf, bIdentity](int32 Index) -> FVector
		{
			return bIdentity ? Verts[Index].Position : Xf.TransformPosition(Verts[Index].Position);
		};

		// BuildGrid writes X inner / Y outer. A Y-fast lattice is not a terrain mesh: skip it.
		const FVector P0 = PosAt(0);
		const FVector P1 = PosAt(1);
		const float DX = P1.X - P0.X;
		const float DY = P1.Y - P0.Y;
		if (DX <= 1.0f || FMath::Abs(DX) < FMath::Abs(DY))
		{
			continue;
		}
		int32 CountX = 1;
		for (int32 Index = 1; Index < Total; ++Index)
		{
			if (FMath::Abs(PosAt(Index).Y - P0.Y) > 0.75f)
			{
				break;
			}
			++CountX;
		}
		if (CountX < 2)
		{
			continue;
		}
		// Rows follow every CountX vertices. Skirt vertices are appended AFTER the lattice and
		// duplicate an edge vertex's XY, so the loop stops on the first row that does not
		// advance in Y (or does not start at the same X).
		const float RowStep = CountX < Total ? PosAt(CountX).Y - P0.Y : 0.0f;
		if (FMath::Abs(RowStep) < 1.0f)
		{
			continue;
		}
		int32 CountY = 1;
		float LastY = P0.Y;
		for (int32 Row = CountX; Row < Total; Row += CountX)
		{
			const FVector P = PosAt(Row);
			if (FMath::Abs(P.X - P0.X) > 0.75f)
			{
				break;
			}
			if (P.Y - LastY < 0.5f * FMath::Abs(RowStep))
			{
				break;
			}
			LastY = P.Y;
			++CountY;
		}
		if (CountY < 2 || CountX * CountY > Total)
		{
			continue;
		}

		FLattice Lattice;
		Lattice.OriginX = P0.X;
		Lattice.OriginY = P0.Y;
		Lattice.SpacingX = DX;
		Lattice.SpacingY = RowStep;
		Lattice.CountX = CountX;
		Lattice.CountY = CountY;
		Lattice.Heights.SetNumUninitialized(CountX * CountY);
		for (int32 Index = 0; Index < CountX * CountY; ++Index)
		{
			Lattice.Heights[Index] = PosAt(Index).Z;
		}
		VertexCount += CountX * CountY;
		++MeshCount;
		if (FMath::Min(DX, FMath::Abs(RowStep)) >= 1600.0f)
		{
			++CoarseLattices;
		}
		Lattices.Add(MoveTemp(Lattice));
	}
}

bool FRenderedTerrainSampler::Sample(float X, float Y, float& OutZ) const
{
	const FLattice* Best = nullptr;
	float BestSpacing = 0.0f;
	float BestZ = 0.0f;
	for (const FLattice& Lattice : Lattices)
	{
		if (Lattice.CountX < 2 || Lattice.CountY < 2)
		{
			continue;
		}
		const float Fx = (X - Lattice.OriginX) / Lattice.SpacingX;
		const float Fy = (Y - Lattice.OriginY) / Lattice.SpacingY;
		if (Fx < 0.0f || Fy < 0.0f)
		{
			continue;
		}
		const int32 Ix = FMath::FloorToInt(Fx);
		const int32 Iy = FMath::FloorToInt(Fy);
		if (Ix < 0 || Iy < 0 || Ix >= Lattice.CountX - 1 || Iy >= Lattice.CountY - 1)
		{
			continue;
		}
		const float Tx = FMath::Clamp(Fx - static_cast<float>(Ix), 0.0f, 1.0f);
		const float Ty = FMath::Clamp(Fy - static_cast<float>(Iy), 0.0f, 1.0f);
		const float Z00 = Lattice.At(Ix, Iy);
		const float Z10 = Lattice.At(Ix + 1, Iy);
		const float Z01 = Lattice.At(Ix, Iy + 1);
		const float Z11 = Lattice.At(Ix + 1, Iy + 1);
		// BuildGrid splits the quad as (A,B,C) = (00,01,10) and (C,B,D) = (10,01,11):
		// tx+ty <= 1 is the first triangle, the rest the second. Exact, not bilinear.
		const float Z = (Tx + Ty <= 1.0f)
		                    ? Z00 + Tx * (Z10 - Z00) + Ty * (Z01 - Z00)
		                    : Z11 + (1.0f - Tx) * (Z01 - Z11) + (1.0f - Ty) * (Z10 - Z11);
		const float Spacing =
		    FMath::Min(FMath::Abs(Lattice.SpacingX), FMath::Abs(Lattice.SpacingY));
		if (Best == nullptr || Spacing < BestSpacing)
		{
			Best = &Lattice;
			BestSpacing = Spacing;
			BestZ = Z;
		}
	}
	if (Best == nullptr)
	{
		return false;
	}
	OutZ = BestZ;
	return true;
}

void BuildHeightGrid(UWorld* World, float CenterX, float CenterY, float SimZAtCenter, float Spacing,
                     int32 Dim, const AActor* IgnoreActor, FVegHeightGrid& Out)
{
	Out.Origin = FVector2D(CenterX - 0.5f * Spacing * (Dim - 1), CenterY - 0.5f * Spacing * (Dim - 1));
	Out.Spacing = Spacing;
	Out.Dim = Dim;
	Out.Correct.SetNumZeroed(Dim * Dim);
	int32 Hits = 0;
	for (int32 Iy = 0; Iy < Dim; ++Iy)
	{
		for (int32 Ix = 0; Ix < Dim; ++Ix)
		{
			const float X = Out.Origin.X + Ix * Spacing;
			const float Y = Out.Origin.Y + Iy * Spacing;
			const float Correct = TraceGroundCorrect(World, X, Y, SimZAtCenter, IgnoreActor);
			Out.Correct[Iy * Dim + Ix] = Correct;
			if (!FMath::IsNearlyZero(Correct))
			{
				++Hits;
			}
		}
	}
	Out.bValid = true;
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E2bVEG] height grid: spacing=%.0f cm dim=%d hits=%d/%d"),
	       Spacing, Dim, Hits, Dim * Dim);
}

int32 BucketFor(EVegLayer Layer, int32 Card, int32 Ordinal = 0)
{
	int32 Seen = 0;
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		if (GBucketDefs[Index].Layer != Layer)
		{
			continue;
		}
		if (Layer == EVegLayer::NearGeometry)
		{
			// W1: the geometry grass has FIVE buckets (three near-band, two mid-band) and they
			// are addressed by their Card key. Before W1 this returned the first NearGeometry
			// bucket on sight, so every real-mesh clump in the world was one species.
			if (GBucketDefs[Index].Card == Card)
			{
				return Index;
			}
			continue;
		}
		if (Layer == EVegLayer::Impostors || Layer == EVegLayer::Props ||
		    Layer == EVegLayer::Trees || Layer == EVegLayer::GroundCover)
		{
			// E9: trees / ground cover also have one mesh per bucket and no Card index, so they
			// are addressed by their ordinal among the layer's buckets, exactly like props.
			if (Seen == Ordinal)
			{
				return Index;
			}
			++Seen;
			continue;
		}
		if (GBucketDefs[Index].Card == Card)
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

/**
 * Z4: the bucket of one geometry-grass species under one tone.
 *
 * Species 0..4 own the 15 tone rows (species * 3 + tone). The two arid species have no tone row
 * of their own - the dry tone IS the arid look, so 5/6 map onto the same mesh's 2/4 rows (the only
 * visible difference is the target height, 38/35 cm -> 42 cm; see the report).
 */
int32 GrassToneBucket(int32 SpeciesKey, int32 Tone)
{
	if (SpeciesKey < 0 || SpeciesKey >= GGeoGrassCount)
	{
		return INDEX_NONE;
	}
	if (SpeciesKey == GGeoGrassAridNear)
	{
		SpeciesKey = 2;
	}
	else if (SpeciesKey == GGeoGrassAridMid)
	{
		SpeciesKey = 4;
	}
	const int32 Index = GZ4GrassToneBucketFirst + SpeciesKey * 3 + FMath::Clamp(Tone, 0, 2);
	return Index < GBucketCount ? Index : INDEX_NONE;
}

/** Z4: true for the 15 three-tone geometry-grass rows. */
bool IsGrassToneBucket(int32 Index)
{
	return Index >= GZ4GrassToneBucketFirst &&
	       Index < GZ4GrassToneBucketFirst + GZ4GrassToneBucketCount;
}

/** Z8: 0-6 m 细节草桶（54..56），tone 与三色调草桶同一套 MID 调色。 */
bool IsNearDetailBucket(int32 Index)
{
	return Index >= Z4NearDetailBucketFirst &&
	       Index < Z4NearDetailBucketFirst + Z4NearDetailBucketCount;
}

/** Z8: 细节草的桶号（tone 0..2）。 */
int32 NearDetailBucket(int32 Tone)
{
	return Z4NearDetailBucketFirst + FMath::Clamp(Tone, 0, Z4NearDetailBucketCount - 1);
}

/**
 * Z8: 所有"按 tone 上色"的几何草桶共用一条色调公式：三色调行 39..53 与细节草 54..56 都
 * 满足 (Index - GZ4GrassToneBucketFirst) % 3 == tone（54-39=15、55-39=16、56-39=17）。
 */
bool IsToneColoredGrassBucket(int32 Index)
{
	return IsGrassToneBucket(Index) || IsNearDetailBucket(Index);
}

/** E5: the prop buckets of one biome family, as bucket indices into GBucketDefs. */
void PropBucketsOfFamily(int32 Biome, TArray<int32>& Out)
{
	Out.Reset();
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		if (GBucketDefs[Index].Layer == EVegLayer::Props && GBucketDefs[Index].PropBiome == Biome)
		{
			Out.Add(Index);
		}
	}
}

/** E5: how much of each prop family a terrain tile supports, 0..1 per family. */
struct FPropSupport
{
	float Forest = 0.0f;
	float Slope = 0.0f;
	float River = 0.0f;
};

/**
 * E5: the ONE place the prop/terrain relationship is defined, used by both the scatter pass
 * and world.veg.props (which measures the density back). Keeping it in one function is what
 * makes "the measured density" mean the same thing as "the placed density".
 */
FPropSupport ComputePropSupport(const World::WorldGen::TerrainGenerator& Terrain,
                                const World::WorldGen::FTerrainSample& Sample, int32 TileX,
                                int32 TileY)
{
	FPropSupport Out;
	uint16 WeightSum = 0;
	for (int32 Index = 0; Index < 7; ++Index)
	{
		WeightSum = static_cast<uint16>(WeightSum + Sample.Weights.Value[Index]);
	}
	if (WeightSum <= 8)
	{
		return Out;
	}
	const float ForestW = Sample.Weights.Value[1] / 255.0f;
	const float AlpineW = Sample.Weights.Value[5] / 255.0f;
	const float VolcanoW = Sample.Weights.Value[3] / 255.0f;
	const float WaterW = (Sample.Weights.Value[4] + Sample.Weights.Value[6]) / 255.0f;
	const float SlopeT = FMath::Clamp(Sample.SlopeCmPerTile / 110.0f, 0.0f, 1.0f);
	Out.Forest = FMath::Clamp(ForestW * 1.35f, 0.0f, 1.0f);
	// steep ground carries more stone; a flat alpine meadow still keeps its boulders
	Out.Slope = FMath::Clamp((AlpineW + 0.45f * VolcanoW) * 1.6f, 0.0f, 1.0f) *
	            FMath::Clamp(0.25f + 1.15f * SlopeT, 0.0f, 1.0f);
	Out.River = FMath::Clamp(WaterW * 1.8f, 0.0f, 1.0f);
	if (Out.River <= 0.01f)
	{
		// no ocean/lake weight here, but a river channel or a lake basin right next to us is
		// still a bank: 0 < carve < 90 cm means "on the slope of the cut", i.e. the shoreline
		// band, while carve >= 90 cm would be inside the wet bed.
		const World::WorldGen::FTerrainDiagnostics Diag =
		    Terrain.SampleDiagnostics(TileX, TileY);
		const int32 Carve = FMath::Max(Diag.RiverCarveCm, Diag.LakeCarveCm);
		if (Carve > 0 && Carve < 90 && SlopeT < 0.55f)
		{
			Out.River = FMath::Clamp(1.0f - Carve / 90.0f, 0.0f, 1.0f) * 0.85f;
		}
	}
	return Out;
}

/** E5: pick one prop bucket of a family by weight. Returns INDEX_NONE when none is valid. */
int32 PickPropBucket(int32 Biome, FRandomStream& Rng)
{
	// E5 round 2: six buckets, each with a per-biome weight column, so one bucket can serve
	// several families in several biomes (rubble is slope AND river bank) without an extra draw.
	const int32 Column = FMath::Clamp(Biome, 0, static_cast<int32>(EPropBiome::Count) - 1);
	float Total = 0.0f;
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		if (GBucketDefs[Index].Layer == EVegLayer::Props)
		{
			Total += FMath::Max(GBucketDefs[Index].PropWeights[Column], 0.0f);
		}
	}
	if (Total <= 0.0f)
	{
		return INDEX_NONE;
	}
	float Roll = Rng.FRand() * Total;
	int32 Fallback = INDEX_NONE;
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		if (GBucketDefs[Index].Layer != EVegLayer::Props)
		{
			continue;
		}
		const float Weight = FMath::Max(GBucketDefs[Index].PropWeights[Column], 0.0f);
		if (Weight <= 0.0f)
		{
			continue;
		}
		Fallback = Index;
		Roll -= Weight;
		if (Roll <= 0.0f)
		{
			return Index;
		}
	}
	return Fallback;
}

/**
 * E7: the smallest stone bucket a family can use - the shard of a cluster. Returns INDEX_NONE
 * when the family has no stone at all (the caller then keeps the centre's bucket).
 */
int32 PickStoneShardBucket(int32 Biome)
{
	const int32 Column = FMath::Clamp(Biome, 0, static_cast<int32>(EPropBiome::Count) - 1);
	int32 Best = INDEX_NONE;
	float BestSize = TNumericLimits<float>::Max();
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		const FBucketDef& Def = GBucketDefs[Index];
		if (Def.Layer != EVegLayer::Props || !Def.bStone)
		{
			continue;
		}
		if (Def.PropWeights[Column] <= 0.0f || Def.PropTargetCm >= BestSize)
		{
			continue;
		}
		Best = Index;
		BestSize = Def.PropTargetCm;
	}
	return Best;
}

int32 PickCard(const std::array<uint8, 7>& Biome, FRandomStream& Rng,
               const bool* Allowed = nullptr)
{
	float Totals[GCardCount] = {0.0f};
	float Sum = 0.0f;
	for (int32 BiomeIndex = 0; BiomeIndex < 7; ++BiomeIndex)
	{
		const float Weight = static_cast<float>(Biome[BiomeIndex]);
		if (Weight <= 0.0f)
		{
			continue;
		}
		for (int32 Card = 0; Card < GCardCount; ++Card)
		{
			if (Allowed != nullptr && !Allowed[Card])
			{
				continue;
			}
			Totals[Card] += Weight * GBiomeCards[BiomeIndex][Card];
			Sum += Weight * GBiomeCards[BiomeIndex][Card];
		}
	}
	if (Sum <= 0.0f)
	{
		return INDEX_NONE;
	}
	float Roll = Rng.FRand() * Sum;
	for (int32 Card = 0; Card < GCardCount; ++Card)
	{
		Roll -= Totals[Card];
		if (Roll <= 0.0f)
		{
			return Card;
		}
	}
	for (int32 Card = GCardCount - 1; Card >= 0; --Card)
	{
		if (Totals[Card] > 0.0f)
		{
			return Card;
		}
	}
	return INDEX_NONE;
}

UMaterialInterface* LoadBucketMaterial(const FBucketDef& Def)
{
	if (Def.MiOrMaterial == nullptr)
	{
		// geometry layer keeps the mesh's own imported material; only the impostor bucket has
		// no Mi and still needs one
		return Def.MeshPath != nullptr ? nullptr
		                               : LoadObject<UMaterialInterface>(nullptr, ImpostorMaterial);
	}
	const FString Spec(Def.MiOrMaterial);
	if (Spec.StartsWith(TEXT("p:")))
	{
		// E5: a scanned prop carries its own material instance under its own folder
		const FString Full = Spec.RightChop(2);
		const FString Name = Full.RightChop(Full.Find(TEXT("/"), ESearchCase::IgnoreCase,
		                                              ESearchDir::FromEnd) + 1);
		return LoadObject<UMaterialInterface>(nullptr, *(Full + TEXT(".") + Name));
	}
	if (Spec.StartsWith(TEXT("mi:")))
	{
		// table stores "mi:baked_grass_gm01_tall"; the asset is MI_baked_grass_gm01_tall
		const FString Name = FString(TEXT("MI_")) + Spec.RightChop(3);
		return LoadObject<UMaterialInterface>(nullptr,
		                                      *(FString(InstanceRoot) + Name + TEXT(".") + Name));
	}
	const FString Name = Spec;
	return LoadObject<UMaterialInterface>(nullptr,
	                                      *(FString(MaterialRoot) + Name + TEXT(".") + Name));
}

UStaticMesh* LoadBucketMesh(const FBucketDef& Def)
{
	if (Def.MeshPath != nullptr)
	{
		return LoadObject<UStaticMesh>(nullptr, Def.MeshPath);
	}
	// W1: the near card layers (grass / forbs / ground cover) draw the two-quad cross card;
	// the mid / far / impostor / tree cards keep the single plane (a cross card out there is
	// twice the triangles for a silhouette the camera never sees from the side).
	const bool bCross = Def.Layer == EVegLayer::NearCards ||
	                    Def.Layer == EVegLayer::TallForbs ||
	                    Def.Layer == EVegLayer::GroundCover;
	if (bCross)
	{
		if (UStaticMesh* Cross = LoadObject<UStaticMesh>(nullptr, CrossCardMesh))
		{
			return Cross;
		}
	}
	return LoadObject<UStaticMesh>(nullptr, PlaneMesh);
}
} // namespace

// ---------------------------------------------------------------------------
// AFactoryVegetationScatter
// ---------------------------------------------------------------------------
AFactoryVegetationScatter::AFactoryVegetationScatter()
{
	PrimaryActorTick.bCanEverTick = false;
	EnsureGroundAnisotropy();
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Movable);
	SetRootComponent(Root);

	Buckets.Reserve(GBucketCount);
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		const FBucketDef& Def = GBucketDefs[Index];
		const FName Name(*FString::Printf(TEXT("VegBucket_%02d"), Index));
		UHierarchicalInstancedStaticMeshComponent* Bucket =
		    CreateDefaultSubobject<UHierarchicalInstancedStaticMeshComponent>(Name);
		Bucket->SetupAttachment(Root);
		Bucket->SetMobility(EComponentMobility::Movable);
		Bucket->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Bucket->SetGenerateOverlapEvents(false);
		Bucket->SetCanEverAffectNavigation(false);
		// E3: only the sparse 0-20 m PolyHaven grass geometry casts shadows. At 1 500 cards /
		// 100 m^2 the card layers cover the meadow in thousands of hard-edged 2 cm shadows that
		// read as a black speckle field (build/e3/ground_grass_2m.png, E3 before-shot) and cost
		// CSM draw time. Real grass-card shadows are noise at this density, not contact shading.
		// E5: scanned props do cast shadows - a 2-4 m boulder without a contact shadow reads as
		// pasted on. Only the slope family (the 4 stone buckets) casts: the moss patches are
		// flat ground cover and would just add shadow-pass draw calls for a 2 cm lip.
		const bool bCastShadow = Def.Layer == EVegLayer::NearGeometry ||
		                         (Def.Layer == EVegLayer::Props && Def.PropBiome == 1);
		Bucket->SetCastShadow(bCastShadow);
		Bucket->bCastDynamicShadow = bCastShadow;
		Buckets.Add(Bucket);
	}

	// turn 15: the downloaded Iceland mountain meshes get their own far-field buckets.
	// They are ~1 km wide models, so they must NOT go through the scanned-prop system.
	{
		static const TCHAR* MountainMeshes[] = {
		    TEXT("/Game/Iceland_Environment/Static_Meshes/SM_Mountain_01.SM_Mountain_01"),
		    TEXT("/Game/Iceland_Environment/Static_Meshes/SM_Iceland_Eroded_Mountain.SM_Iceland_Eroded_Mountain"),
		    TEXT("/Game/Iceland_Environment/Static_Meshes/SM_Iceland_Crest.SM_Iceland_Crest"),
		    TEXT("/Game/Iceland_Environment/Static_Meshes/SM_Iceland_Plateus_01.SM_Iceland_Plateus_01"),
		};
		static const TCHAR* MountainMats[] = {
		    TEXT("/Game/Iceland_Environment/Materials/MI_Iceland_Mountains_02.MI_Iceland_Mountains_02"),
		    TEXT("/Game/Iceland_Environment/Materials/MI_Iceland_Mountains_01.MI_Iceland_Mountains_01"),
		    TEXT("/Game/Iceland_Environment/Materials/MI_Iceland_Mountains_06.MI_Iceland_Mountains_06"),
		    TEXT("/Game/Iceland_Environment/Materials/MI_Iceland_Mountains_03.MI_Iceland_Mountains_03"),
		};
		for (int32 MountainIndex = 0; MountainIndex < 4; ++MountainIndex)
		{
			const FName MountainName(*FString::Printf(TEXT("MountainBucket_%d"), MountainIndex));
			UHierarchicalInstancedStaticMeshComponent* MountainBucket =
			    CreateDefaultSubobject<UHierarchicalInstancedStaticMeshComponent>(MountainName);
			MountainBucket->SetupAttachment(Root);
			MountainBucket->SetMobility(EComponentMobility::Movable);
			MountainBucket->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			MountainBucket->SetGenerateOverlapEvents(false);
			MountainBucket->SetCastShadow(false);
			MountainBucket->bCastDynamicShadow = false;
			MountainBucket->SetCanEverAffectNavigation(false);
			if (UStaticMesh* MountainMesh = LoadObject<UStaticMesh>(nullptr, MountainMeshes[MountainIndex]))
			{
				MountainBucket->SetStaticMesh(MountainMesh);
				// turn 16: remember where the mesh bottom is, so placement can sit it on the ground
				MountainBottomCm.Add(MountainMesh->GetBoundingBox().Min.Z);
				if (UMaterialInterface* MountainMat = LoadObject<UMaterialInterface>(nullptr, MountainMats[MountainIndex]))
				{
					MountainBucket->SetMaterial(0, MountainMat);
				}
			}
			if (MountainBottomCm.Num() <= MountainIndex) { MountainBottomCm.Add(0.0f); }
			MountainBucket->SetCullDistance(3000000.0f);   // 30 km: always visible
			MountainBuckets.Add(MountainBucket);
		}
	}
}

void AFactoryVegetationScatter::ClearAll()
{
	for (UHierarchicalInstancedStaticMeshComponent* Bucket : Buckets)
	{
		if (Bucket != nullptr)
		{
			Bucket->ClearInstances();
		}
	}
	// E9: the Megaplant skeletal trees are components, not HISM instances, so they need their own
	// hide (pool is kept for reuse).
	for (USkeletalMeshComponent* Comp : MegaTreeComps)
	{
		if (Comp != nullptr)
		{
			Comp->SetVisibility(false);
		}
	}
	MegaTreeSkeletals = 0;
	InstanceCount = 0;
	for (int32 Layer = 0; Layer < static_cast<int32>(EVegLayer::Count); ++Layer)
	{
		LayerCounts[Layer] = 0;
	}
	for (int32 Biome = 0; Biome < static_cast<int32>(EPropBiome::Count); ++Biome)
	{
		PropBiomeCounts[Biome] = 0;
	}
}

void AFactoryVegetationScatter::ApplyInstances(const TArray<FVegScatterInstance>& Instances)
{
	// turn 41 probe: split clear / bucket-config / per-instance so we know where the 24 ms goes.
	const double TApplyStart = FPlatformTime::Seconds();
	ClearAll();
	const double TApplyClear = FPlatformTime::Seconds();

	// Z4: stage the vegetation wind once per rebuild (see Z4Wind). Cheap - four scalar writes into
	// MPC_Wind_Global_STARTER, the collection every StyleHex vegetation material samples.
	Z4Wind::Apply(GetWorld(), GZ4WindIntensity, GZ4WindWeight, GZ4WindSpeed, GZ4WindSway);

	// W2STYLE（甲方「不符合画风」）: resolve the art-style whitelist once per apply. A filtered
	// bucket keeps an empty mesh slot / instance list, so a photoreal or dark vegetation mesh
	// cannot reach the render state and cannot cost a draw call.
	TArray<uint8> BucketAllowed;
	BucketAllowed.Init(1, GBucketCount);
	int32 StyleSkipped = 0;

	TArray<FVector> BucketScale;
	TArray<float> BucketPivotZ;
	TArray<float> BucketSink;   // E6 ground decals: how far the patch is buried (cm)
	TArray<float> BucketHeightCm; // E7 stones: this bucket's world height at instance scale 1
	BucketScale.SetNumZeroed(GBucketCount);
	BucketPivotZ.SetNumZeroed(GBucketCount);
	BucketSink.SetNumZeroed(GBucketCount);
	BucketHeightCm.SetNumZeroed(GBucketCount);
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		const FBucketDef& Def = GBucketDefs[Index];
		UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		BucketScale[Index] = FVector::OneVector;
		if (!VegBucketStyleAllowed(Def.Layer, Def.MeshPath))
		{
			// W2STYLE: not a stylised vegetation mesh - keep the bucket empty (no mesh, no
			// material, no instances); the per-instance loop below drops its instances too.
			BucketAllowed[Index] = 0;
			++StyleSkipped;
			continue;
		}
		if (Bucket == nullptr)
		{
			continue;
		}
		UStaticMesh* Mesh = LoadBucketMesh(Def);
		Bucket->SetStaticMesh(Mesh);
		if (Mesh == nullptr && Def.Card < 0)
		{
			// Packaged builds can drop an asset the cooker never saw (e.g. /Game/PCG was not in
			// DirectoriesToAlwaysCook). Keep the bucket empty instead of dereferencing null.
			UE_LOG(LogWorldVeg, Error, TEXT("[VEG] missing mesh for bucket %d (%s) - skipped"),
			       Index, Def.MeshPath != nullptr ? Def.MeshPath : TEXT("<none>"));
			continue;
		}
		if (Def.Layer == EVegLayer::Props)
		{
			// E5 round 2: a 2-3 m detail prop is drawn to 90 m and culled after that. Applied
			// here (not in the constructor) because the render state is rebuilt right after
			// this point and the cull distance has to survive that rebuild.
			Bucket->SetCullDistance(PropCullCm);
			// C2: 道具是最大三角来源（LOD0 口径 ~15k tris/实例）。扫描资产都有 3 个 LOD，
			// 强制 LOD1（引擎约定：ForcedLodModel = N → LOD N-1，所以这里写 2）让实际光栅
			// 三角形再降一半以上；只有 1 个 LOD 的网格引擎会钳到 LOD0，等于无操作。
			Bucket->SetForcedLodModel(2);
		}
		// E2d: the card layers need two per-instance floats (brightness, hue mix) for the
		// per-instance tint M_VegCard_Master reads. Has to be set before the first
		// AddInstance: the instance data stride is fixed when the render state is built.
		const bool bCardInstance = Def.Card >= 0 && Def.MeshPath == nullptr;
		Bucket->NumCustomDataFloats = bCardInstance ? 2 : 0;
		if (Mesh != nullptr && Def.Layer == EVegLayer::NearGeometry)
		{
			const FBox Box = Mesh->GetBoundingBox();
			const float Height = FMath::Max(static_cast<float>(Box.Max.Z - Box.Min.Z), 1.0f);
			// W8: the flower rows share this layer (same pass, same cull bookkeeping) but their
			// size / LOD / cull distance come from the flower tables - the grass tables are
			// indexed by grass-bucket ordinal and must stay aligned with GBucketDefs[0..6].
			const bool bFlower = Def.Card >= GGeoGrassCount;
			const int32 FlowerIndex =
			    bFlower ? FMath::Clamp(Def.Card - GGeoGrassCount, 0, GFlowerCount - 1) : 0;
			// Z4: the three-tone rows (38..52) repeat the 5 species three times, so the grass
			// tables must be indexed by the row's Card (the species key), not the bucket index.
			const int32 GrassIndex =
			    FMath::Clamp(bFlower ? 0 : Def.Card, 0, GGeoGrassCount - 1);
			const float TargetCm =
			    bFlower ? GFlowerTargetCm[FlowerIndex] : GGeoGrassTargetCm[GrassIndex];
			const float Scale = TargetCm / Height;
			BucketScale[Index] = FVector(Scale, Scale, Scale);
			// W1（甲方「不要用贴图草，用模型」）: 近带桶钉 LOD0，中带桶钉 LOD1 —— 「强制 LOD」
			// 是组件级属性，所以同一张网格必须出现在两个桶里。
			Bucket->SetForcedLodModel(bFlower ? (GFlowerBand[FlowerIndex] == 0 ? 1 : 2)
			                                  : GGeoGrassForcedLod[GrassIndex]);
			// 40 m 外不再有草：交给地形材质（甲方原话），HISM 也按这个距离剔除。
			// W8: 花用自己更近的 60 m 剔除距离（0.5 m 的簇在 40 m 外已经不到一像素）。
			Bucket->SetCullDistance(bFlower ? GFlowerCullCm : GGeoGrassCullCm);
			// 阴影：0-12 m 的近带投阴影（草叶在地面上有落影是「不扁」的关键），中带不投。
			// W8: 花不投阴影 —— 60 m 内 ~1.4 k 簇全进 shadow pass 换不到看得见的落影。
			Bucket->SetCastShadow(!bFlower && GGeoGrassBand[GrassIndex] == 0 && GrassShadowEnabled());
		}
		else if (Mesh != nullptr && Def.Layer == EVegLayer::Props)
		{
			// E5: normalise each scan to its art-directed size, so neither the FBX unit
			// convention nor a bad vendor export can change the world scale. The pivot is
			// moved to the mesh's bottom so a boulder sits ON the sampled surface instead of
			// half-buried (Megascans pivots are base-centred, but that is checked, not assumed).
			const FBox Box = Mesh->GetBoundingBox();
			const FVector Size = Box.Max - Box.Min;
			const float Extent = FMath::Max(static_cast<float>(Size.GetMax()), 1.0f);
			const float Scale = FMath::Max(Def.PropTargetCm, 1.0f) / Extent;
			BucketScale[Index] = FVector(Scale, Scale, Scale);
			BucketPivotZ[Index] = -Box.Min.Z * Scale;
			// E7: the stone bury is computed from the scan's OWN height, not a constant, so a
			// 45 cm pebble and a 2.7 m boulder are buried by the same proportion of themselves.
			BucketHeightCm[Index] = FMath::Max(static_cast<float>(Size.Z) * Scale, 1.0f);
			if (Def.bGroundDecal && MossBlendEnabled())
			{
				// E6 moss blending, sink half: bury ~40 % of the scan's own thickness (2-5 cm),
				// so the rim ends up under the terrain instead of casting a hard edge on it.
				const float Thickness = FMath::Max(static_cast<float>(Size.Z), 1.0f) * Scale;
				BucketSink[Index] = FMath::Clamp(0.40f * Thickness, 2.0f, 5.0f);
			}
			// W4 collision budget: only the two LARGE stone buckets are query-collidable, and
			// only if the scan has simple collision (bUseComplexAsSimpleCollision stays false).
			// 45 cm pebbles, moss mats, grass and all far vegetation remain NoCollision.
			if (Def.bStone && Def.PropTargetCm >= 190.0f && Mesh->GetBodySetup() != nullptr)
			{
				Bucket->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
				Bucket->SetCollisionProfileName(TEXT("BlockAll"));
				Bucket->SetGenerateOverlapEvents(false);
			}
		}
		else if (Def.Layer != EVegLayer::Trees)
		{
			// W1: Z carries the cross card's second quad width. A flat XY plane ignores Z, so
			// this one line makes the SAME bucket size both meshes correctly.
			// The mesh's own unit is normalised to 100 cm too: the engine Plane already is,
			// but a glTF import may arrive at 1 unit (metres) or at 100x that, and neither may
			// be allowed to change the grass size.
			float MeshRef = 100.0f;
			if (Mesh != nullptr)
			{
				const FBox Box = Mesh->GetBoundingBox();
				MeshRef = FMath::Max(FMath::Max(static_cast<float>(Box.Max.X - Box.Min.X),
				                                static_cast<float>(Box.Max.Y - Box.Min.Y)),
				                     1.0f);
			}
			const float Norm = 100.0f / MeshRef;
			BucketScale[Index] = FVector(Def.WidthCm / 100.0f, Def.HeightCm / 100.0f,
			                             Def.WidthCm / 100.0f) * Norm;
		}
		else
		{
			// W4: the imported Megaplant static meshes already carry real-world size (17 m oak,
			// 26.8 m spruce) and their pivot is at the ground, so the bucket scale stays 1 and
			// the per-instance jitter (0.85-1.15) is applied by the tree pass.
			BucketScale[Index] = FVector::OneVector;
			// 300 m cull (client spec). HISM does per-instance LOD selection; the mesh currently
			// has one LOD (the engine's reduction job did not finish in the time box - see report).
			// C2: 剔除距离跟生成半径一起降到 150 m（W4 是 300 m）。HISM 仍然没有 LOD 可选，
			// 所以「远处的树不进光栅」就是这一轮的主要三角削减手段。
			Bucket->SetCullDistance(MegaTreeFarEdgeCm);
			Bucket->SetCastShadow(true);
			Bucket->bCastDynamicShadow = true;
			// W4 collision: give the imported tree a simple trunk box (the FBX static import carries
			// no simple collision). bUseComplexAsSimpleCollision stays false, so the ~100 k-triangle
			// canopy is never used as a query body.
			//
			// W5（甲方「树的碰撞体积太大了」）: the W4 box measured X/Y = 8 % of the mesh footprint,
			// Z = 50 % of the height, and its centre sat at +Z instead of +Z/2 - a 17 m oak became a
			// 1.36 m x 8.5 m wall that started 4.25 m above the ground. A Megaplant trunk measures
			// 3-4 % of the footprint and the first main limbs leave it around 30 % of the height,
			// so the body is now clamp(Size * 0.03, 35, 60) cm across, 0.30 * Size.Z tall, and it
			// stands ON the ground (centre at half height).
			// The box is rewritten (not only added when empty) so a process that already built the
			// W4 box does not keep it; a scan with imported convex/sphere bodies keeps them.
			if (UBodySetup* Body = Mesh->GetBodySetup())
			{
				// 实测（W5 的 world.veg.collision）：English Oak 的 BodySetup 里已经有一个
				// 「整棵树大小」的盒子（313×299×1712 cm，= 网格盒本身），不是 W4 公式写的，
				// 所以只认「空 BodySetup」会漏掉最显眼的那棵树。树层只有 4 张导入扫描、
				// 没有任何人工碰撞，且碰撞体只服务 E/左键砍树射线 —— 所以这里把所有简单
				// 碰撞（盒/凸包/球）统一换成一个树干盒，是安全且幂等的。
				const bool bOnlyOursToTouch = true;
				if (bOnlyOursToTouch)
				{
					const FBox MeshBox = Mesh->GetBoundingBox();
					const FVector Size = MeshBox.GetSize();
					FKBoxElem Trunk;
					Trunk.X = FMath::Clamp(static_cast<float>(Size.X) * 0.03f, 35.0f, 60.0f);
					Trunk.Y = FMath::Clamp(static_cast<float>(Size.Y) * 0.03f, 35.0f, 60.0f);
					Trunk.Z = FMath::Max(150.0f, static_cast<float>(Size.Z) * 0.30f);
					Trunk.Center = FVector(0.0f, 0.0f, Trunk.Z * 0.5f);
					const bool bWasEmpty = Body->AggGeom.BoxElems.Num() == 0;
					const bool bAlreadyRight =
					    !bWasEmpty && Body->AggGeom.BoxElems.Num() == 1 &&
					    Body->AggGeom.ConvexElems.Num() == 0 &&
					    Body->AggGeom.SphereElems.Num() == 0 &&
					    FMath::IsNearlyEqual(Body->AggGeom.BoxElems[0].X, Trunk.X) &&
					    FMath::IsNearlyEqual(Body->AggGeom.BoxElems[0].Y, Trunk.Y) &&
					    FMath::IsNearlyEqual(Body->AggGeom.BoxElems[0].Z, Trunk.Z);
					if (bWasEmpty || !bAlreadyRight)
					{
						Body->AggGeom.BoxElems.Reset();
						Body->AggGeom.ConvexElems.Reset();
						Body->AggGeom.SphereElems.Reset();
						Body->AggGeom.BoxElems.Add(Trunk);
						// 查询必须走简单碰撞：万一这张网格的 trace flag 被导入成
						// UseComplexAsSimple，树干 box 就完全不起作用（改前/改后都保证）
						if (Body->CollisionTraceFlag.GetValue() == ECollisionTraceFlag::CTF_UseComplexAsSimple)
						{
							Body->CollisionTraceFlag = ECollisionTraceFlag::CTF_UseSimpleAndComplex;
						}
						Body->InvalidatePhysicsData();
						Body->CreatePhysicsMeshes();
						UE_LOG(LogWorldVeg, Display,
						       TEXT("[W5] trunk collision %s: meshBox=(%.0f,%.0f,%.0f) ")
						       TEXT("box=(%.0f,%.0f,%.0f) centerZ=%.0f complexAsSimple=%d"),
						       *Mesh->GetName(), Size.X, Size.Y, Size.Z, Trunk.X, Trunk.Y, Trunk.Z,
						       Trunk.Center.Z, (Body->CollisionTraceFlag.GetValue() == ECollisionTraceFlag::CTF_UseComplexAsSimple ? 1 : 0));
					}
				}
			}
			// Collision: only trees are collidable, and only query (no physics). Simple box
			// collision is generated by Tools/art/w4_tree_collision.py; grass / small props /
			// far vegetation all stay NoCollision.
			Bucket->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Bucket->SetCollisionProfileName(TEXT("BlockAll"));
			Bucket->SetGenerateOverlapEvents(false);
			Bucket->SetCanEverAffectNavigation(false);
		}
		UMaterialInterface* Material = LoadBucketMaterial(Def);
		// W3: arid geometry grass -> M_Grass_Dry + DryTint (wet buckets keep the S28 material).
		if (Def.Layer == EVegLayer::NearGeometry && (Def.Card == 5 || Def.Card == 6))
		{
			// W3: M_Grass_Dry carries the dry tint as its DryTint default (the MID vector
			// override did not take on this duplicated master, the default does).
			if (UMaterialInterface* DryBase =
			        LoadObject<UMaterialInterface>(nullptr, DryGrassMaterial))
			{
				Material = DryBase;
			}
			else
			{
				UE_LOG(LogWorldVeg, Warning, TEXT("[W3] M_Grass_Dry missing: %s"),
				       DryGrassMaterial);
			}
		}
		if (Material != nullptr && Def.Card >= 0 &&
		    (Def.Layer == EVegLayer::Impostors || Def.Layer == EVegLayer::Trees))
		{
			// E7 (user "远处林线是绿色树冠"): the baked 4-view island_tree_01 atlas measures
			// olive - median hue 73 deg, only 1.1 % of the foliage pixels inside the healthy
			// 90-130 deg band - so the 400 m-4 km treeline read dry. A per-bucket MID pulls
			// red down / green up, which lands the same atlas at ~105 deg with more
			// saturation; created once and reused by every rebuild (no asset edits, no extra
			// draw call).
			//
			// W1 (user "远处树像黑色尖塔"): the TREE cards get the same treatment on their own
			// MID, and harder - 0.62/1.32/0.66 with a 1.45 boost. Measured cause: the Trees
			// layer was the ONE card layer that never had a tint, so it drew the atlas' raw
			// olive; from 40 m out, through fog and the tonemapper, that reads as a black
			// spire instead of a green canopy. No atlas swap is possible on this machine (the
			// S47 impostor atlases are not in the project or the archive - see the report),
			// so the colour is corrected here instead.
			const bool bTree = Def.Layer == EVegLayer::Trees;
			if (bTree)
			{
				if (TreeMid == nullptr)
				{
					TreeMid = UMaterialInstanceDynamic::Create(Material, this);
				}
			}
			else if (ImpostorMid == nullptr)
			{
				ImpostorMid = UMaterialInstanceDynamic::Create(Material, this);
			}
			UMaterialInstanceDynamic* Mid = bTree ? TreeMid.Get() : ImpostorMid.Get();
			if (Mid != nullptr)
			{
				Mid->SetVectorParameterValue(
				    TEXT("Tint"), bTree ? FLinearColor(0.70f, 1.22f, 0.72f, 1.0f)
				                        : FLinearColor(0.78f, 1.22f, 0.86f, 1.0f));
				Mid->SetScalarParameterValue(TEXT("EmissiveBoost"), bTree ? 1.38f : 1.15f);
				Material = Mid;
			}
		}
		if (Material != nullptr)
		{
			// turn 10: fine outline on the geometry grass (Fresnel->Emissive in the StyleHex grass master)
			UMaterialInterface* OutlineBase = Material;
			if (Def.Layer == EVegLayer::NearGeometry && OutlineBase != nullptr)
			{
				UMaterialInstanceDynamic* OutlineMid = UMaterialInstanceDynamic::Create(OutlineBase, this);
				if (OutlineMid != nullptr)
				{
					OutlineMid->SetScalarParameterValue(TEXT("OutlineStrength"), 0.65f);
					OutlineBase = OutlineMid;
				}
			}
			Bucket->SetMaterial(0, OutlineBase);
		}
		// Z4: three-tone geometry grass. Every tone row is the same mesh with the same
		// MI_Fol_Grass_AlphaCut, and the StyleHex grass master exposes Base Color / Top Color as
		// plain vector parameters - so one MID per row is the whole implementation. Cached: a
		// rebuild must not churn 15 MIDs, and the mesh's own material stays the fallback.
		// Z8: the 0-6 m detail rows (54..56) ride the same formula/tone cache.
		if (IsToneColoredGrassBucket(Index) && Mesh != nullptr)
		{
			const int32 Tone = (Index - GZ4GrassToneBucketFirst) % 3;
			// Prefer the already-applied slot material (the outline MID above): re-parenting the
			// tone MID on it keeps OutlineStrength=0.65 instead of dropping the fine outline.
			UMaterialInterface* ToneSource = Bucket->GetMaterial(0);
			if (ToneSource == nullptr)
			{
				ToneSource = Mesh->GetMaterial(0);
			}
			UMaterialInstanceDynamic* ToneMid =
			    Z4GrassToneMids.IsValidIndex(Index) ? Z4GrassToneMids[Index].Get() : nullptr;
			if (ToneMid == nullptr && ToneSource != nullptr)
			{
				ToneMid = UMaterialInstanceDynamic::Create(ToneSource, this);
				if (Z4GrassToneMids.Num() <= Index)
				{
					Z4GrassToneMids.SetNum(Index + 1);
				}
				Z4GrassToneMids[Index] = ToneMid;
			}
			if (ToneMid != nullptr)
			{
				ToneMid->SetVectorParameterValue(TEXT("Base Color"), GZ4ToneBase[Tone]);
				ToneMid->SetVectorParameterValue(TEXT("Top Color"), GZ4ToneTop[Tone]);
				Bucket->SetMaterial(0, ToneMid);
			}
		}
		// Z4: tree leaf greens. The tree rows are mesh rows (LoadBucketMaterial returns nullptr
		// for them), so the mesh draws with its own leaves + trunk materials; replace only the
		// slots whose material is a leaves material, leaving the trunk and its sway untouched.
		// Three greens keyed off the mesh: broadleaf_1 fresh, broadleaf_2 deep, birch light.
		if (Def.Layer == EVegLayer::Trees && Mesh != nullptr)
		{
			const bool bBirch = Mesh->GetName().Contains(TEXT("Birch"));
			const bool bSecond = Mesh->GetName().Contains(TEXT("_2"));
			const int32 LeafTone = bBirch ? 2 : (bSecond ? 0 : 1);
			// Z8: 命令 world.z4.leaf 可能在本函数之前（frame 0）就跑过了，所以每次建 MID 都把
			// 进程级覆盖同步到成员上，保证画面用的是最新一次的观感参数。
			Z4LeafContrast = GZ4LeafContrast;
			Z4LeafBaseScale = GZ4LeafBaseScale;
			Z4LeafTopScale = GZ4LeafTopScale;
			Z4LeafSubsurfaceScale = GZ4LeafSubsurfaceScale;
			UMaterialInstanceDynamic* LeafMid =
			    Z4TreeLeafMids.IsValidIndex(Index) ? Z4TreeLeafMids[Index].Get() : nullptr;
			const TArray<FStaticMaterial>& Slots = Mesh->GetStaticMaterials();
			for (int32 Slot = 0; Slot < Slots.Num(); ++Slot)
			{
				UMaterialInterface* Base = Slots[Slot].MaterialInterface;
				if (Base == nullptr || !Base->GetName().Contains(TEXT("Leaves")))
				{
					continue;
				}
				if (LeafMid == nullptr)
				{
					LeafMid = UMaterialInstanceDynamic::Create(Base, this);
					if (Z4TreeLeafMids.Num() <= Index)
					{
						Z4TreeLeafMids.SetNum(Index + 1);
						Z4TreeLeafTone.SetNum(Index + 1);
					}
					Z4TreeLeafMids[Index] = LeafMid;
					Z4TreeLeafTone[Index] = static_cast<uint8>(LeafTone);
				}
				if (LeafMid != nullptr)
				{
					// Z8: 压平叶片内部的明暗梯度（0.9 -> 0.3-0.45），把"一坨坨像素沙拉"变成一团
					// 有体积的绿；倍率由 world.z4.leaf 现场调，默认 1.0 = 调色板原值。
					LeafMid->SetScalarParameterValue(TEXT("Local Gradient Color Contrast"), Z4LeafContrast);
					LeafMid->SetVectorParameterValue(TEXT("Color Base"),
					                                 GZ4TreeLeafBase[LeafTone] * Z4LeafBaseScale);
					LeafMid->SetVectorParameterValue(TEXT("Color Top"),
					                                 GZ4TreeLeafTop[LeafTone] * Z4LeafTopScale);
					if (!FMath::IsNearlyEqual(Z4LeafSubsurfaceScale, 1.0f))
					{
						FLinearColor Sub = FLinearColor::White;
						FMaterialParameterInfo SubInfo(TEXT("Subsurface Color"));
						if (LeafMid->GetVectorParameterValue(SubInfo, Sub))
						{
							LeafMid->SetVectorParameterValue(TEXT("Subsurface Color"),
							                                 Sub * Z4LeafSubsurfaceScale);
						}
					}
					Bucket->SetMaterial(Slot, LeafMid);
				}
			}
			// Z8: trunk slots get the new darker instance the lead authorised
			// (/Game/Environment/Materials/Z4/MI_Tree_Trunk_Dark: Use Color Tint = true, deep
			// brown, roughness 0.88). The original MI is untouched, so deleting the new asset
			// silently falls back to the shipped trunk material.
			static TWeakObjectPtr<UMaterialInterface> Z8TrunkDarkCache;
			UMaterialInterface* TrunkDark = Z8TrunkDarkCache.Get();
			if (TrunkDark == nullptr)
			{
				TrunkDark = LoadObject<UMaterialInterface>(
				    nullptr, TEXT("/Game/Environment/Materials/Z4/MI_Tree_Trunk_Dark."
				                  "MI_Tree_Trunk_Dark"));
				Z8TrunkDarkCache = TrunkDark;
			}
			if (TrunkDark != nullptr)
			{
				int32 TrunkSlots = 0;
				for (int32 Slot = 0; Slot < Slots.Num(); ++Slot)
				{
					UMaterialInterface* Base = Slots[Slot].MaterialInterface;
					if (Base != nullptr && Base->GetName().Contains(TEXT("Trunk")))
					{
						Bucket->SetMaterial(Slot, TrunkDark);
						++TrunkSlots;
					}
				}
				if (TrunkSlots > 0)
				{
					UE_LOG(LogWorldVeg, Display,
					       TEXT("[Z4TREES] trunk dark bucket=%02d mesh=%s slots=%d"), Index,
					       *Mesh->GetName(), TrunkSlots);
				}
			}
			// Z8: one line per tree bucket so a shot log proves the leaf MID really reached the
			// mesh slot (the tree rows carry no bucket material, which is why the old "TreeMid"
			// tint branch never fired for them).
			UE_LOG(LogWorldVeg, Display,
			       TEXT("[Z4TREES] leaf mid bucket=%02d mesh=%s tone=%d lods=%d base=(%.3f,%.3f,%.3f) "
			            "top=(%.3f,%.3f,%.3f) applied=%d"),
			       Index, *Mesh->GetName(), LeafTone, Mesh->GetNumLODs(), GZ4TreeLeafBase[LeafTone].R,
			       GZ4TreeLeafBase[LeafTone].G, GZ4TreeLeafBase[LeafTone].B, GZ4TreeLeafTop[LeafTone].R,
			       GZ4TreeLeafTop[LeafTone].G, GZ4TreeLeafTop[LeafTone].B, LeafMid != nullptr ? 1 : 0);
		}
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[E2bVEG] bucket %02d layer=%d mesh=%s material=%s scale=(%.2f,%.2f)"), Index,
		       static_cast<int32>(Def.Layer),
		       Mesh != nullptr ? *Mesh->GetName() : TEXT("NONE"),
		       Material != nullptr ? *Material->GetName() : TEXT("NONE"), BucketScale[Index].X,
		       BucketScale[Index].Y);
		if (Def.Layer == EVegLayer::Props)
		{
			// E5: one line per prop bucket - the scale here is the scan -> world-size
			// normalisation, and pivotZ is the lift that puts the mesh bottom on the ground.
			const FBox Box = Mesh != nullptr ? Mesh->GetBoundingBox() : FBox(ForceInit);
			UE_LOG(LogWorldVeg, Display,
			       TEXT("[E5PROPS] bucket %02d biome=%d mesh=%s extent=%.0f cm target=%.0f cm "
			            "scale=%.3f pivotZ=%.1f material=%s"),
			       Index, static_cast<int32>(Def.PropBiome),
			       Mesh != nullptr ? *Mesh->GetName() : TEXT("NONE"),
			       Mesh != nullptr ? static_cast<float>((Box.Max - Box.Min).GetMax()) : 0.0f,
			       Def.PropTargetCm, BucketScale[Index].X, BucketPivotZ[Index],
			       Material != nullptr ? *Material->GetName() : TEXT("NONE"));
		}
	}
	const double TApplyConfig = FPlatformTime::Seconds();

	// W2STYLE: once per process - the whitelist is a constant, and the lead's A/B only needs
	// the one line. skipped=0 means every vegetation bucket mesh is already stylised.
	static bool GStyleLogged = false;
	if (!GStyleLogged)
	{
		GStyleLogged = true;
		UE_LOG(LogWorldVeg, Display, TEXT("[W2STYLE] skipped=%d styleonly=%d buckets=%d whitelist=%s"),
		       StyleSkipped, VegStyleOnly() ? 1 : 0, GBucketCount,
		       TEXT("StyleHex_Studio|StylizedGrassByMayu|Iceland_Environment|Free_Packs"));
	}

	// E5: per-instance family tags, so world.veg.props can split a SHARED bucket by biome
	// (rubble is both a slope and a river prop; the bucket alone does not say which).
	PropBucketBiomes.Reset();
	PropBucketBiomes.SetNum(GBucketCount);
	for (int32 Biome = 0; Biome < static_cast<int32>(EPropBiome::Count); ++Biome)
	{
		PropBiomeCounts[Biome] = 0;
		PropBiomeTriangles[Biome] = 0;
	}
	TArray<int32> BucketTris;
	BucketTris.SetNumZeroed(GBucketCount);

	// E2d per-instance tint statistics (one line per rebuild)
	float TintMin = 1.0f;
	float TintMax = 1.0f;
	double TintSum = 0.0;
	int32 TintCount = 0;

	// C2: 建筑脚下 / 被放置压平过的矩形里不再种任何植被（草、道具、树都一样）。
	// 建筑占位格来自 sim world，读档后依然有效；ClearedVegRects 覆盖「足迹 + 1 格外圈」。
	SuppressedInstances = 0;
	for (const FVegScatterInstance& Instance : Instances)
	{
		if (!Buckets.IsValidIndex(Instance.Bucket) || Buckets[Instance.Bucket] == nullptr)
		{
			continue;
		}
		if (BucketAllowed[Instance.Bucket] == 0)
		{
			continue;   // W2STYLE: filtered bucket (see VegBucketStyleAllowed)
		}
		const int32 InstanceTileX = FMath::FloorToInt(Instance.Location.X / 100.0f);
		const int32 InstanceTileY = FMath::FloorToInt(Instance.Location.Y / 100.0f);
		if (IsTileOccupiedByBuilding(InstanceTileX, InstanceTileY) ||
		    IsInsideClearedRect(Instance.Location.X, Instance.Location.Y))
		{
			++SuppressedInstances;
			continue;
		}
		// E5: a prop's pivot is lifted to the mesh bottom by BucketPivotZ, scaled by this
		// instance's own scale so a 1.25x boulder still touches the ground.
		FVector Location = Instance.Location;
		if (!FMath::IsNearlyZero(BucketPivotZ[Instance.Bucket]))
		{
			Location.Z += BucketPivotZ[Instance.Bucket] * Instance.Scale.Z;
		}
		if (BucketSink.IsValidIndex(Instance.Bucket) && BucketSink[Instance.Bucket] > 0.0f)
		{
			Location.Z -= BucketSink[Instance.Bucket];
		}
		// E7 (user "石头不要完全漏出地面"): bury every stone by rand(0.30, 0.50) x its OWN world
		// height. The pivot lift above put the mesh bottom exactly on the sampled ground; this
		// push-down then leaves a stone that reads as half-sunk instead of a ball resting on
		// the grass. Height = scan height x bucket normalisation x this instance's Z scale, so
		// a 1.25x boulder is buried deeper in cm than a 0.75x one but by the same proportion.
		if (GBucketDefs[Instance.Bucket].bStone && BucketHeightCm[Instance.Bucket] > 0.0f)
		{
			const int32 Hx = FMath::RoundToInt(Instance.Location.X);
			const int32 Hy = FMath::RoundToInt(Instance.Location.Y);
			const int32 SinkSeed = static_cast<int32>(HashCombine(
			    static_cast<uint32>(GetTypeHash(FIntPoint(Hx, Hy))),
			    static_cast<uint32>(Instance.Bucket) * 2654435761u));
			FRandomStream SinkRng(SinkSeed);
			// E9: 50-75 % of the stone's own height, PLUS 5-10 cm on top of that (user
			// "石头还是没有放进地里" - E7's 30-50 % still left the top half proud on a slope).
			// The fraction is BIASED BY SIZE: a 45 cm pebble at the 75 % end would be invisible, so
			// small stones take the low end of the range and only a 2-3 m boulder gets the 75 %,
			// which is what "half of it showing" looks like from eye height.
			const float OwnHeightCm = BucketHeightCm[Instance.Bucket] * Instance.Scale.Z;
			const float SizeT = FMath::Clamp(OwnHeightCm / 260.0f, 0.0f, 1.0f);
			const float SinkMin = FMath::Lerp(GE9RockSinkMin, GE9RockSinkMin + 0.06f, SizeT);
			const float SinkMax = FMath::Lerp(GE9RockSinkMin + 0.10f, GE9RockSinkMax, SizeT);
			// the extra fixed bury also scales down for small rubble, or a 45 cm stone would lose
			// most of its visible height to 10 cm of it
			const float ExtraT = FMath::Lerp(0.35f, 1.0f, SizeT);
			Location.Z -= SinkRng.FRandRange(SinkMin, SinkMax) * OwnHeightCm +
			              SinkRng.FRandRange(GE9RockExtraSinkMin, GE9RockExtraSinkMax) * ExtraT;
		}
		const FTransform Transform(Instance.Rotation, Location,
		                           Instance.Scale * BucketScale[Instance.Bucket]);
		const int32 NewIndex =
		    Buckets[Instance.Bucket]->AddInstance(Transform, /*bWorldSpace=*/true);
		if (NewIndex == INDEX_NONE)
		{
			continue;
		}
		if (Buckets[Instance.Bucket]->NumCustomDataFloats >= 2)
		{
			// Deterministic per-card variation: hash the instance position, so a rebuild (or a
			// reload of the same save) always paints the same card the same way.
			const int32 Hx = FMath::RoundToInt(Instance.Location.X);
			const int32 Hy = FMath::RoundToInt(Instance.Location.Y);
			FRandomStream Rng(static_cast<int32>(GetTypeHash(FIntPoint(Hx, Hy))));
			const float Brightness = Rng.FRandRange(0.88f, 1.12f);   // +-12 % luminance
			const float HueMix = Rng.FRand();                        // 0 = cool, 1 = warm
			Buckets[Instance.Bucket]->SetCustomDataValue(NewIndex, 0, Brightness, false);
			Buckets[Instance.Bucket]->SetCustomDataValue(NewIndex, 1, HueMix, false);
			TintMin = FMath::Min(TintMin, Brightness);
			TintMax = FMath::Max(TintMax, Brightness);
			TintSum += Brightness;
			++TintCount;
		}
		++InstanceCount;
		const int32 Layer = static_cast<int32>(GBucketDefs[Instance.Bucket].Layer);
		if (LayerCounts[Layer] >= 0)
		{
			++LayerCounts[Layer];
		}
		if (GBucketDefs[Instance.Bucket].Layer == EVegLayer::Props)
		{
			PropBucketBiomes[Instance.Bucket].Add(Instance.PropBiome);
			const int32 Biome = Instance.PropBiome;
			if (Biome >= 0 && Biome < static_cast<int32>(EPropBiome::Count))
			{
				++PropBiomeCounts[Biome];
				if (BucketTris[Instance.Bucket] == 0)
				{
					const UStaticMesh* PropMesh = Buckets[Instance.Bucket]->GetStaticMesh();
					if (PropMesh != nullptr && PropMesh->GetRenderData() != nullptr &&
					    PropMesh->GetRenderData()->LODResources.Num() > 0)
					{
						BucketTris[Instance.Bucket] =
						    PropMesh->GetRenderData()->LODResources[0].IndexBuffer.GetNumIndices() / 3;
					}
				}
				PropBiomeTriangles[Biome] += BucketTris[Instance.Bucket];
			}
		}
	}
	for (UHierarchicalInstancedStaticMeshComponent* Bucket : Buckets)
	{
		if (Bucket != nullptr)
		{
			Bucket->MarkRenderStateDirty();
		}
	}
	const double TApplyAdd = FPlatformTime::Seconds();
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E2bVEG] apply split: clear=%.1f config=%.1f add=%.1f total=%.1f ms "
	            "instances=%d placed=%d buckets=%d"),
	       (TApplyClear - TApplyStart) * 1000.0, (TApplyConfig - TApplyClear) * 1000.0,
	       (TApplyAdd - TApplyConfig) * 1000.0, (TApplyAdd - TApplyStart) * 1000.0,
	       Instances.Num(), InstanceCount, GBucketCount);
	if (TintCount > 0)
	{
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[E2dVEG] per-instance tint: cards=%d brightness min=%.3f mean=%.3f "
		            "max=%.3f (requested +-12%%) customDataFloats=2"),
		       TintCount, TintMin, static_cast<float>(TintSum / TintCount), TintMax);
	}
}

/**
 * E9: the near Megaplant trees, as pooled skeletal mesh components.
 *
 * Every one of them is forced to the LAST skeletal LOD. That is the "平面化" the user asked for:
 * LOD0 of an English Oak is a 300 k-triangle canopy, LOD3 is a few hundred triangles and reads as
 * a flat, matte silhouette - which is exactly the look of the rest of the vegetation (cards) and
 * costs a fraction of the draw time. It also means the component never needs to tick: the pose is
 * the reference pose, so no animation, no skinning update, no bone transform per frame.
 */
/**
 * Z8: rewrite the leaf look of every cached tree MID. The values live on the actor so the next
 * ApplyInstances keeps them, and applying them here means `world.z4.leaf` can A/B the canopy
 * inside one running session instead of paying a rebuild per experiment.
 */
void AFactoryVegetationScatter::Z4ApplyLeafLook(float Contrast, float BaseScale, float TopScale,
                                                float SubsurfaceScale)
{
	Z4LeafContrast = FMath::Clamp(Contrast, 0.0f, 2.0f);
	Z4LeafBaseScale = FMath::Clamp(BaseScale, 0.0f, 8.0f);
	Z4LeafTopScale = FMath::Clamp(TopScale, 0.0f, 8.0f);
	Z4LeafSubsurfaceScale = FMath::Clamp(SubsurfaceScale, 0.0f, 8.0f);
	GZ4LeafContrast = Z4LeafContrast;
	GZ4LeafBaseScale = Z4LeafBaseScale;
	GZ4LeafTopScale = Z4LeafTopScale;
	GZ4LeafSubsurfaceScale = Z4LeafSubsurfaceScale;
	int32 Applied = 0;
	for (int32 Index = 0; Index < Z4TreeLeafMids.Num(); ++Index)
	{
		UMaterialInstanceDynamic* Mid = Z4TreeLeafMids[Index];
		if (Mid == nullptr)
		{
			continue;
		}
		const int32 Tone = Z4TreeLeafTone.IsValidIndex(Index)
		                       ? FMath::Clamp(static_cast<int32>(Z4TreeLeafTone[Index]), 0, 2)
		                       : 1;
		Mid->SetScalarParameterValue(TEXT("Local Gradient Color Contrast"), Z4LeafContrast);
		Mid->SetVectorParameterValue(TEXT("Color Base"), GZ4TreeLeafBase[Tone] * Z4LeafBaseScale);
		Mid->SetVectorParameterValue(TEXT("Color Top"), GZ4TreeLeafTop[Tone] * Z4LeafTopScale);
		if (!FMath::IsNearlyEqual(Z4LeafSubsurfaceScale, 1.0f))
		{
			// 以当前 MID 上的值为基准缩放，这样两个树种原本不同的 Subsurface Color 比例保住。
			FLinearColor Sub = FLinearColor::White;
			FMaterialParameterInfo Info(TEXT("Subsurface Color"));
			if (Mid->GetVectorParameterValue(Info, Sub))
			{
				Mid->SetVectorParameterValue(TEXT("Subsurface Color"), Sub * Z4LeafSubsurfaceScale);
			}
		}
		++Applied;
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[Z4LEAF] applied=%d contrast=%.2f baseScale=%.2f topScale=%.2f subScale=%.2f"),
	       Applied, Z4LeafContrast, Z4LeafBaseScale, Z4LeafTopScale, Z4LeafSubsurfaceScale);
}

void AFactoryVegetationScatter::ApplyMegaTrees(const TArray<FMegaTreeRequest>& Requests)
{
	MegaTreeMeshes.SetNum(GMegaTreeSpeciesCount);
	int32 Placed = 0;
	int32 LastLodForced = -1;
	for (int32 Index = 0; Index < Requests.Num() && Placed < MegaTreeSkeletalMax; ++Index)
	{
		const FMegaTreeRequest& Req = Requests[Index];
		if (Req.Species < 0 || Req.Species >= GMegaTreeSpeciesCount)
		{
			continue;
		}
		if (MegaTreeMeshes[Req.Species] == nullptr)
		{
			USkeletalMesh* Mesh =
			    LoadObject<USkeletalMesh>(nullptr, GMegaTreeSpecies[Req.Species].MeshPath);
			if (Mesh == nullptr)
			{
				UE_LOG(LogWorldVeg, Warning,
				       TEXT("[E9TREES] skeletal mesh missing, species skipped: %s"),
				       GMegaTreeSpecies[Req.Species].MeshPath);
				continue;
			}
			MegaTreeMeshes[Req.Species] = Mesh;
		}
		USkeletalMesh* Mesh = MegaTreeMeshes[Req.Species];
		if (MegaTreeComps.Num() <= Placed)
		{
			USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(this, NAME_None);
			if (Comp == nullptr)
			{
				break;
			}
			Comp->SetupAttachment(GetRootComponent());
			Comp->SetMobility(EComponentMobility::Movable);
			Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Comp->SetGenerateOverlapEvents(false);
			Comp->SetCanEverAffectNavigation(false);
			Comp->RegisterComponent();
			MegaTreeComps.Add(Comp);
		}
		USkeletalMeshComponent* Comp = MegaTreeComps[Placed];
		if (Comp == nullptr)
		{
			continue;
		}
		Comp->SetSkeletalMesh(Mesh, /*bReinitPose=*/false);
		const int32 NumLods = FMath::Max(Comp->GetNumLODs(), 1);
		if (LastLodForced != NumLods)
		{
			LastLodForced = NumLods;
		}
		// SetForcedLOD is 1-based (0 = automatic), so the LAST LOD index is NumLods.
		Comp->SetForcedLOD(NumLods);
		Comp->SetComponentTickEnabled(false);
		Comp->bPauseAnims = true;
		Comp->SetCastShadow(true);
		Comp->bCastDynamicShadow = true;
		Comp->SetVisibility(true);
		Comp->SetWorldLocationAndRotation(Req.Transform.GetLocation(), Req.Transform.GetRotation(),
		                                  /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
		Comp->SetWorldScale3D(Req.Transform.GetScale3D());
		++Placed;
	}
	// park the unused pool slots instead of destroying them
	for (int32 Index = Placed; Index < MegaTreeComps.Num(); ++Index)
	{
		if (MegaTreeComps[Index] != nullptr)
		{
			MegaTreeComps[Index]->SetVisibility(false);
		}
	}
	MegaTreeSkeletals = Placed;
	MegaTreeCards = 0; // written by the scatter pass
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E9TREES] skeletal pool: placed=%d/%d (pool %d) lods=%d forced=last "
	            "(flat/low-LOD, no tick)"),
	       Placed, MegaTreeSkeletalMax, MegaTreeComps.Num(), FMath::Max(LastLodForced, 0));
}

// ---------------------------------------------------------------------------
// W4: removable static trees (64 m chunk sidecar persistence)
//
// Why a sidecar and not the AUR1 chunk diff: `Source/FactorySim/**` is off limits this session,
// and the tree layer is presentation-only (no sim grid cell). The sidecar is keyed by the world
// seed and bucketed by the same 64 m chunk as terrain streaming:
//   Saved/TreeRemovals/<seed>/chunk_<x>_<y>.txt
// Each line is `species x y z`; a chunk is read on demand the first time its trees are generated.
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const TreeWoodName = TEXT("木材");

/** species order matches GMegaTreeSpecies: Oak / Birch / Spruce / Aspen. */
const int32 GTreeWoodPerSpecies[] = {8, 6, 5, 7};

int32 TreeSpeciesForBucket(int32 BucketIndex)
{
	int32 Seen = 0;
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		if (GBucketDefs[Index].Layer != EVegLayer::Trees)
		{
			continue;
		}
		if (Index == BucketIndex)
		{
			return Seen;
		}
		++Seen;
	}
	return INDEX_NONE;
}

FString TreeRemovalChunkPath(const UWorld* World, const FIntPoint& Chunk)
{
	int32 Seed = 0;
	if (const USimSubsystem* Sim = USimSubsystem::Get(World))
	{
		Seed = static_cast<int32>(Sim->GetRuntime().GetSeed());
	}
	return FPaths::ProjectSavedDir() / TEXT("TreeRemovals") / FString::FromInt(Seed) /
	       FString::Printf(TEXT("chunk_%d_%d.txt"), Chunk.X, Chunk.Y);
}
} // namespace

void AFactoryVegetationScatter::EnsureRemovalChunkLoaded(const FIntPoint& Chunk)
{
	if (LoadedRemovalChunks.Contains(Chunk))
	{
		return;
	}
	LoadedRemovalChunks.Add(Chunk);
	const FString Path = TreeRemovalChunkPath(GetWorld(), Chunk);
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		return;
	}
	TArray<FString> Lines;
	Text.ParseIntoArrayLines(Lines, /*bCullEmpty=*/true);
	TArray<FRemovedTree>& Records = RemovedTreesByChunk.FindOrAdd(Chunk);
	for (const FString& Line : Lines)
	{
		TArray<FString> Parts;
		Line.ParseIntoArrayWS(Parts);
		if (Parts.Num() < 4)
		{
			continue;
		}
		FRemovedTree Record;
		Record.Species = FCString::Atoi(*Parts[0]);
		Record.Location = FVector(FCString::Atof(*Parts[1]), FCString::Atof(*Parts[2]),
		                          FCString::Atof(*Parts[3]));
		Records.Add(Record);
		++RemovedTreeCount;
	}
	UE_LOG(LogWorldVeg, Display, TEXT("[W4] tree removal chunk (%d,%d) loaded %d records: %s"),
	       Chunk.X, Chunk.Y, Records.Num(), *Path);
}

bool AFactoryVegetationScatter::IsTreeRemoved(const FIntPoint& Chunk, const FVector& WorldLocation) const
{
	const TArray<FRemovedTree>* Records = RemovedTreesByChunk.Find(Chunk);
	if (Records == nullptr)
	{
		return false;
	}
	for (const FRemovedTree& Record : *Records)
	{
		if (FVector::DistSquared2D(Record.Location, WorldLocation) <= 60.0f * 60.0f)
		{
			return true;
		}
	}
	return false;
}

bool AFactoryVegetationScatter::RecordRemoval(const FIntPoint& Chunk, int32 Species,
                                              const FVector& WorldLocation)
{
	EnsureRemovalChunkLoaded(Chunk);
	TArray<FRemovedTree>& Records = RemovedTreesByChunk.FindOrAdd(Chunk);
	if (Records.Num() >= MaxRemovalsPerChunk)
	{
		UE_LOG(LogWorldVeg, Warning,
		       TEXT("[W4] tree removal chunk (%d,%d) is full (%d records) - delete ignored"),
		       Chunk.X, Chunk.Y, MaxRemovalsPerChunk);
		return false;
	}
	FRemovedTree Record;
	Record.Species = Species;
	Record.Location = WorldLocation;
	Records.Add(Record);
	++RemovedTreeCount;

	const FString Path = TreeRemovalChunkPath(GetWorld(), Chunk);
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
	const FString Line = FString::Printf(TEXT("%d %.1f %.1f %.1f\n"), Species,
	                                     WorldLocation.X, WorldLocation.Y, WorldLocation.Z);
	FFileHelper::SaveStringToFile(Line, *Path, FFileHelper::EEncodingOptions::AutoDetect,
	                              &IFileManager::Get(), EFileWrite::FILEWRITE_Append);
	return true;
}

bool AFactoryVegetationScatter::RemoveTreeInstance(int32 BucketIndex, int32 InstanceIndex,
                                                   int32& OutSpecies, int32& OutWood)
{
	if (!Buckets.IsValidIndex(BucketIndex) || Buckets[BucketIndex] == nullptr)
	{
		return false;
	}
	UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[BucketIndex];
	if (InstanceIndex < 0 || InstanceIndex >= Bucket->GetInstanceCount())
	{
		return false;
	}
	const int32 Species = TreeSpeciesForBucket(BucketIndex);
	if (Species == INDEX_NONE)
	{
		return false;
	}
	FTransform InstanceTransform;
	if (!Bucket->GetInstanceTransform(InstanceIndex, InstanceTransform, /*bWorldSpace=*/true))
	{
		return false;
	}
	const FVector Location = InstanceTransform.GetLocation();
	if (!Bucket->RemoveInstance(InstanceIndex))
	{
		return false;
	}
	const int32 Wood = GTreeWoodPerSpecies[FMath::Clamp(Species, 0, 3)];
	TreeWoodCount += Wood;
	OutSpecies = Species;
	OutWood = Wood;

	const FIntPoint Chunk(FMath::FloorToInt(static_cast<float>(Location.X) / TreeChunkSizeCm),
	                      FMath::FloorToInt(static_cast<float>(Location.Y) / TreeChunkSizeCm));
	RecordRemoval(Chunk, Species, Location);
	// keep the per-layer public counters coherent for the stats line
	if (LayerCounts[static_cast<int32>(EVegLayer::Trees)] > 0)
	{
		--LayerCounts[static_cast<int32>(EVegLayer::Trees)];
	}
	if (InstanceCount > 0)
	{
		--InstanceCount;
	}

	const TCHAR* SpeciesKey =
	    (Species >= 0 && Species < GMegaTreeSpeciesCount) ? GMegaTreeSpecies[Species].Key : TEXT("?");
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[W4] tree removed species=%s bucket=%d instance=%d pos=(%.0f,%.0f,%.0f) wood=+%d "
	            "removedTotal=%d woodTotal=%d"),
	       SpeciesKey, BucketIndex, InstanceIndex, Location.X, Location.Y, Location.Z, Wood,
	       RemovedTreeCount, TreeWoodCount);

	if (UWorld* World = GetWorld())
	{
		if (AFactoryPlayerController* PC =
		        Cast<AFactoryPlayerController>(World->GetFirstPlayerController()))
		{
			if (UFactoryHUDWidget* Hud = PC->GetHudWidget())
			{
				Hud->ShowToast(FString::Printf(TEXT("获得 %s ×%d"), TreeWoodName, Wood), 3.0f);
			}
		}
	}
	return true;
}

bool AFactoryVegetationScatter::RemoveTreeNear(const FVector& WorldLocation, float MaxDistCm,
                                               int32& OutSpecies, int32& OutWood)
{
	int32 BestBucket = INDEX_NONE;
	int32 BestInstance = INDEX_NONE;
	float BestDistSq = MaxDistCm * MaxDistCm;
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		if (GBucketDefs[Index].Layer != EVegLayer::Trees || Buckets[Index] == nullptr)
		{
			continue;
		}
		UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		for (int32 Instance = 0; Instance < Bucket->GetInstanceCount(); ++Instance)
		{
			FTransform InstanceTransform;
			if (!Bucket->GetInstanceTransform(Instance, InstanceTransform, /*bWorldSpace=*/true))
			{
				continue;
			}
			const float DistSq = FVector::DistSquared2D(InstanceTransform.GetLocation(), WorldLocation);
			if (DistSq <= BestDistSq)
			{
				BestDistSq = DistSq;
				BestBucket = Index;
				BestInstance = Instance;
			}
		}
	}
	if (BestBucket == INDEX_NONE)
	{
		return false;
	}
	return RemoveTreeInstance(BestBucket, BestInstance, OutSpecies, OutWood);
}

int32 AFactoryVegetationScatter::GetTreeInstanceCount() const
{
	int32 Total = 0;
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		if (GBucketDefs[Index].Layer == EVegLayer::Trees && Buckets[Index] != nullptr)
		{
			Total += Buckets[Index]->GetInstanceCount();
		}
	}
	return Total;
}

int8 AFactoryVegetationScatter::PropBiomeAt(int32 BucketIndex, int32 InstanceIndex) const{	if (!PropBucketBiomes.IsValidIndex(BucketIndex))
	{
		return -1;
	}
	const TArray<int8>& Tag = PropBucketBiomes[BucketIndex];
	return Tag.IsValidIndex(InstanceIndex) ? Tag[InstanceIndex] : -1;
}

EVegLayer AFactoryVegetationScatter::GetBucketLayer(int32 BucketIndex) const
{
	if (BucketIndex < 0 || BucketIndex >= GBucketCount)
	{
		return EVegLayer::Count;
	}
	return GBucketDefs[BucketIndex].Layer;
}

// ---------------------------------------------------------------------------
// C2：放置建筑时摧毁足迹（含 1 格边）内的植被
//
// 三条路各走各的持久化：
//   * 树   → W4 的 RemoveTreeInstance：HISM RemoveInstance + 64 m chunk sidecar + 木材/toast，
//            重建/读档后不会再长出来；
//   * 草/道具 → HISM RemoveInstances 批量删（O(命中数)，不触发 chunk 重建），并把矩形
//            记进 ClearedVegRects，后续 chunk 重建时 ApplyInstances 会跳过落在里面的实例；
//   * 建筑占位格 → 每次重建由 sim world 的 Machine/Belt/Pipe 重新算（OccupiedTiles），
//            所以读档后「机器脚下的草/石头」也不会回来，不依赖任何额外存档字段。
// ---------------------------------------------------------------------------
namespace
{
/** C2: 植被桶归到「草 / 道具 / 树 / 其它」哪一类（报告用）。 */
void C2CountLayer(EVegLayer Layer, int32 Count, FC2VegDestroyStats& Stats)
{
	switch (Layer)
	{
	case EVegLayer::Props:
		Stats.Props += Count;
		break;
	case EVegLayer::Trees:
		Stats.Trees += Count;
		break;
	case EVegLayer::Impostors:
		Stats.Other += Count;
		break;
	default:
		Stats.Grass += Count;
		break;
	}
}
} // namespace

const TCHAR* FC2VegDestroyStats::Summary() const
{
	// 4 个环形缓冲：同一行日志里可以安全地打印两个统计（不会互相覆盖）。
	static thread_local TCHAR Buffers[4][192];
	static thread_local int32 Slot = 0;
	TCHAR* Buffer = Buffers[Slot];
	Slot = (Slot + 1) & 3;
	FCString::Snprintf(Buffer, 192,
	                   TEXT("grass=%d props=%d trees=%d wood=%d other=%d total=%d"), Grass, Props,
	                   Trees, Wood, Other, Total());
	return Buffer;
}

void AFactoryVegetationScatter::AddClearedRect(float X0, float Y0, float X1, float Y1)
{
	if (X1 < X0)
	{
		Swap(X0, X1);
	}
	if (Y1 < Y0)
	{
		Swap(Y0, Y1);
	}
	// 同一块地反复放置（拆了再建）不要越积越多：包含关系直接吸收。
	for (int32 Index = ClearedVegRects.Num() - 1; Index >= 0; --Index)
	{
		const FVector4& Rect = ClearedVegRects[Index];
		if (Rect.X <= X0 && Rect.Y <= Y0 && Rect.Z >= X1 && Rect.W >= Y1)
		{
			return;
		}
		if (Rect.X >= X0 && Rect.Y >= Y0 && Rect.Z <= X1 && Rect.W <= Y1)
		{
			ClearedVegRects.RemoveAtSwap(Index, EAllowShrinking::No);
		}
	}
	ClearedVegRects.Add(FVector4(X0, Y0, X1, Y1));
	// 硬上限：一局最多记 4096 个矩形（每个 16 B，64 KB 上限）。
	if (ClearedVegRects.Num() > 4096)
	{
		ClearedVegRects.RemoveAt(0, EAllowShrinking::No);
	}
}

bool AFactoryVegetationScatter::IsInsideClearedRect(float X, float Y) const
{
	for (const FVector4& Rect : ClearedVegRects)
	{
		if (X >= Rect.X && X <= Rect.Z && Y >= Rect.Y && Y <= Rect.W)
		{
			return true;
		}
	}
	return false;
}

void AFactoryVegetationScatter::ClearClearedRects()
{
	ClearedVegRects.Reset();
}

void AFactoryVegetationScatter::SetOccupiedTiles(const TSet<FIntPoint>& InTiles)
{
	OccupiedTiles = InTiles;
}

bool AFactoryVegetationScatter::IsTileOccupiedByBuilding(int32 TileX, int32 TileY) const
{
	return OccupiedTiles.Contains(FIntPoint(TileX, TileY));
}

FC2VegDestroyStats AFactoryVegetationScatter::DestroyVegetationInRect(float X0, float Y0, float X1,
                                                                     float Y1)
{
	FC2VegDestroyStats Stats;
	if (X1 < X0)
	{
		Swap(X0, X1);
	}
	if (Y1 < Y0)
	{
		Swap(Y0, Y1);
	}
	AddClearedRect(X0, Y0, X1, Y1);

	const FBox QueryBox(FVector(X0, Y0, -1000000.0f), FVector(X1, Y1, 1000000.0f));
	for (int32 BucketIndex = 0; BucketIndex < Buckets.Num() && BucketIndex < GBucketCount;
	     ++BucketIndex)
	{
		UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[BucketIndex];
		if (Bucket == nullptr || Bucket->GetInstanceCount() == 0)
		{
			continue;
		}
		TArray<int32> Candidates = Bucket->GetInstancesOverlappingBox(QueryBox, /*bInUseWorldSpace=*/true);
		if (Candidates.Num() == 0)
		{
			continue;
		}
		// HISM 的 box 查询是包围盒级别的（实例 AABB 相交即命中），这里按实例原点的
		// XY 再筛一次，保证「脚点在矩形里」才删。
		TArray<int32> Matches;
		Matches.Reserve(Candidates.Num());
		for (int32 InstanceIndex : Candidates)
		{
			FTransform InstanceTransform;
			if (!Bucket->GetInstanceTransform(InstanceIndex, InstanceTransform, /*bWorldSpace=*/true))
			{
				continue;
			}
			const FVector Location = InstanceTransform.GetLocation();
			if (Location.X < X0 || Location.X > X1 || Location.Y < Y0 || Location.Y > Y1)
			{
				continue;
			}
			Matches.Add(InstanceIndex);
		}
		if (Matches.Num() == 0)
		{
			continue;
		}
		// 降序删：无论 HISM 内部是「末位换洞」还是「整体前移」，还没处理的低索引都不受影响。
		Matches.Sort(TGreater<int32>());
		const EVegLayer Layer = GBucketDefs[BucketIndex].Layer;
		if (Layer == EVegLayer::Trees)
		{
			for (int32 InstanceIndex : Matches)
			{
				int32 Species = INDEX_NONE;
				int32 Wood = 0;
				if (RemoveTreeInstance(BucketIndex, InstanceIndex, Species, Wood))
				{
					++Stats.Trees;
					Stats.Wood += Wood;
				}
			}
		}
		else
		{
			// 道具的并行 biome 标签跟着实例一起删，否则 world.veg.props 的统计会错位。
			if (PropBucketBiomes.IsValidIndex(BucketIndex))
			{
				TArray<int8>& Biomes = PropBucketBiomes[BucketIndex];
				for (int32 InstanceIndex : Matches)
				{
					if (Biomes.IsValidIndex(InstanceIndex))
					{
						Biomes.RemoveAt(InstanceIndex, EAllowShrinking::No);
					}
				}
			}
			// Matches 已按降序排好，直接告诉 HISM「不用再排序」。
			Bucket->RemoveInstances(Matches, /*bInstanceArrayAlreadySortedInReverseOrder=*/true);
			C2CountLayer(Layer, Matches.Num(), Stats);
			LayerCounts[static_cast<int32>(Layer)] =
			    FMath::Max(0, LayerCounts[static_cast<int32>(Layer)] - Matches.Num());
			InstanceCount = FMath::Max(0, InstanceCount - Matches.Num());
		}
	}
	return Stats;
}

void AFactoryVegetationScatter::LogStats(const TCHAR* Reason) const
{
	int32 DrawCalls = 0;
	int32 TotalTris = 0;
	for (int32 Layer = 0; Layer < static_cast<int32>(EVegLayer::Count); ++Layer)
	{
		LayerTriangles[Layer] = 0;
		for (int32 Index = 0; Index < GBucketCount; ++Index)
		{
			if (static_cast<int32>(GBucketDefs[Index].Layer) != Layer)
			{
				continue;
			}
			const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
			if (Bucket == nullptr || Bucket->GetInstanceCount() == 0)
			{
				continue;
			}
			++DrawCalls;
			const UStaticMesh* Mesh = Bucket->GetStaticMesh();
			int32 Tris = 0;
			if (Mesh != nullptr && Mesh->GetRenderData() != nullptr &&
			    Mesh->GetRenderData()->LODResources.Num() > 0)
			{
				Tris = Mesh->GetRenderData()->LODResources[0].IndexBuffer.GetNumIndices() / 3;
			}
			LayerTriangles[Layer] += Tris * Bucket->GetInstanceCount();
		}
		TotalTris += LayerTriangles[Layer];
	}
	LastDrawCalls = DrawCalls;
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E2bVEG] stats(%s): instances=%d nearGeo=%d nearCard=%d tallForb=%d mid=%d "
	            "far=%d impostor=%d props=%d tris=%d (geo %d / cards %d / forb %d / mid %d / "
	            "far %d / imp %d / props %d) drawCalls=%d"),
	       Reason != nullptr ? Reason : TEXT("?"), InstanceCount, LayerCounts[0], LayerCounts[1],
	       LayerCounts[2], LayerCounts[3], LayerCounts[4], LayerCounts[5],
	       LayerCounts[static_cast<int32>(EVegLayer::Props)], TotalTris,
	       LayerTriangles[0], LayerTriangles[1], LayerTriangles[2], LayerTriangles[3],
	       LayerTriangles[4], LayerTriangles[5],
	       LayerTriangles[static_cast<int32>(EVegLayer::Props)], DrawCalls);

	// E5: the props get their own line - the acceptance report needs instances, triangles and
	// draw calls split by biome (forest / slope / river), and the total prop draw-call delta
	// is the number of prop buckets that actually hold an instance.
	PropActiveBuckets = 0;
	for (int32 Index = 0; Index < GBucketCount; ++Index)
	{
		if (GBucketDefs[Index].Layer != EVegLayer::Props)
		{
			continue;
		}
		const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		if (Bucket != nullptr && Bucket->GetInstanceCount() > 0)
		{
			++PropActiveBuckets;
		}
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E5PROPS] stats(%s): instances=%d forest=%d slope=%d river=%d tris=(%d/%d/%d) "
	            "buckets=%d activeBuckets=%d propDrawCalls=%d"),
	       Reason != nullptr ? Reason : TEXT("?"),
	       PropBiomeCounts[0] + PropBiomeCounts[2] + PropBiomeCounts[1], PropBiomeCounts[0],
	       PropBiomeCounts[1], PropBiomeCounts[2], PropBiomeTriangles[0], PropBiomeTriangles[1],
	       PropBiomeTriangles[2], static_cast<int32>(EPropBiome::Count), PropActiveBuckets,
	       PropActiveBuckets);
}

// ---------------------------------------------------------------------------
// UFactoryVegetationScatterSubsystem
// ---------------------------------------------------------------------------
int32 UFactoryVegetationScatterSubsystem::BucketCount()
{
	return GBucketCount;
}

float UFactoryVegetationScatterSubsystem::LayerDensity(EVegLayer Layer)
{
	const int32 Index = static_cast<int32>(Layer);
	if (Index < 0 || Index >= static_cast<int32>(EVegLayer::Count))
	{
		return 0.0f;
	}
	return GLayerDensity[Index];
}

void UFactoryVegetationScatterSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E2bVEG] scatter ready: %d buckets, density per 100 m^2 nearGeo=%.2f "
	            "nearCard=%.2f mid=%.2f far=%.2f impostor=%.2f"),
	       GBucketCount, GLayerDensity[0], GLayerDensity[1], GLayerDensity[2], GLayerDensity[3],
	       GLayerDensity[4]);
}

void UFactoryVegetationScatterSubsystem::Deinitialize()
{
	if (Scatter.IsValid())
	{
		Scatter->Destroy();
		Scatter.Reset();
	}
	Super::Deinitialize();
}

bool UFactoryVegetationScatterSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UFactoryVegetationScatterSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UFactoryVegetationScatterSubsystem, STATGROUP_Tickables);
}

void UFactoryVegetationScatterSubsystem::SetEnabled(bool bInEnabled)
{
	if (bEnabled == bInEnabled)
	{
		return;
	}
	bEnabled = bInEnabled;
	if (!bEnabled && Scatter.IsValid())
	{
		Scatter->ClearAll();
		// W2VEGLOAD: the buckets are empty now, so a queued batch must not keep filling them.
		PendingVegChunks.Reset();
		BuiltVegChunks.Reset();
		bVegBatchActive = false;
		UE_LOG(LogWorldVeg, Display, TEXT("[E2bVEG] disabled: buckets cleared"));
	}
	else if (bEnabled)
	{
		LastChunk = FIntPoint(MAX_int32, MAX_int32);
		UE_LOG(LogWorldVeg, Display, TEXT("[E2bVEG] enabled: rebuild on next tick"));
	}
}

void UFactoryVegetationScatterSubsystem::SetDensityScale(float InScale)
{
	DensityScale = FMath::Clamp(InScale, 0.0f, 8.0f);
	LastChunk = FIntPoint(MAX_int32, MAX_int32);
	UE_LOG(LogWorldVeg, Display, TEXT("[E2bVEG] density scale = %.2f"), DensityScale);
}

void UFactoryVegetationScatterSubsystem::LogStats() const
{
	if (Scatter.IsValid())
	{
		Scatter->LogStats(TEXT("console"));
	}
	else
	{
		UE_LOG(LogWorldVeg, Display, TEXT("[E2bVEG] stats: no scatter actor"));
	}
}

namespace
{
/** Defined next to the ground-material table further down; used from Tick for the E3 default. */
bool ApplyGroundMaterial(UWorld* World, bool bMacro);
/** Defined with the E3 ground workflow further down. */
AFactoryWorldView* FindWorldView(UWorld* World);
} // namespace

void UFactoryVegetationScatterSubsystem::Tick(float DeltaTime)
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

	// W4: tree cutting. E or left-click; the ray is 6 m and only the tree HISM buckets have
	// collision (grass / props / far vegetation are NoCollision), so any blocking hit here is a
	// tree. RemoveInstance is O(1); no chunk rebuild is triggered.
	if (Scatter.IsValid() && CVarTreeCutEnabled.GetValueOnGameThread() != 0 &&
	    (PC->WasInputKeyJustPressed(EKeys::E) || PC->WasInputKeyJustPressed(EKeys::LeftMouseButton)))
	{
		FVector ViewLocation(0.0f);
		FRotator ViewRotation(0.0f);
		PC->GetPlayerViewPoint(ViewLocation, ViewRotation);
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(W4TreeCut), /*bTraceComplex=*/false,
		                             PC->GetPawn());
		if (World->LineTraceSingleByChannel(Hit, ViewLocation,
		                                    ViewLocation + ViewRotation.Vector() * 600.0f,
		                                    ECC_Visibility, Params))
		{
			const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
			    Scatter->GetBuckets();
			for (int32 Index = 0; Index < Buckets.Num(); ++Index)
			{
				if (Buckets[Index] == Hit.GetComponent())
				{
					int32 Species = INDEX_NONE;
					int32 Wood = 0;
					Scatter->RemoveTreeInstance(Index, Hit.Item, Species, Wood);
					break;
				}
			}
		}
		else
		{
			// Fallback when the trunk-box query is not ready yet (or the crosshair is on a leaf):
			// pick the nearest tree instance in front of the camera. Same RemoveTreeInstance path.
			int32 Species = INDEX_NONE;
			int32 Wood = 0;
			Scatter->RemoveTreeNear(ViewLocation + ViewRotation.Vector() * 300.0f, 600.0f,
			                        Species, Wood);
		}
	}
	if (!Scatter.IsValid())
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Scatter = World->SpawnActor<AFactoryVegetationScatter>(
		    AFactoryVegetationScatter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator,
		    Params);
		LastChunk = FIntPoint(MAX_int32, MAX_int32);
	}

	// W5（甲方：打包图里天空里有悬空草丛）: the rebuild trigger above is the camera's 64 m chunk,
	// so a terrain EDIT that moved the ground leaves every grass / prop / tree instance where the
	// old surface was - the terrain component rebuilds its chunks, the vegetation never learns.
	// Watch the terrain components' edit-rebuild counters, wait for the pending edit rebuilds to
	// drain, then re-scatter once the surface has settled.
	if (AFactoryWorldView* View = FindWorldView(World))
	{
		int32 Edits = View->GetTerrainEditRebuildCount();
		bool bTerrainBusy = false;
		if (UFactoryTerrainMeshComponent* NearMesh = View->GetTerrainMeshComponent())
		{
			bTerrainBusy = NearMesh->HasPendingEditRebuild();
		}
		if (UFactoryTerrainLodComponent* Lod = View->GetTerrainLodComponent())
		{
			// 中景/远场的编辑重建也计入（该组件没有排队查询接口；近景的排队上面已经看过）
			Edits += Lod->GetEditRebuildCount();
		}
		if (Edits != LastTerrainEditCount)
		{
			LastTerrainEditCount = Edits;
			TerrainEditSettleSeconds = 0.35f;
			bTerrainEditPending = true;
		}
		if (bTerrainEditPending)
		{
			TerrainEditSettleSeconds -= DeltaTime;
			if (TerrainEditSettleSeconds <= 0.0f && !bTerrainBusy)
			{
				bTerrainEditPending = false;
				LastChunk = FIntPoint(MAX_int32, MAX_int32);
				Rebuild(/*bForce=*/true);
				PumpVegChunkQueue();
				UE_LOG(LogWorldVeg, Display,
				       TEXT("[W5] terrain edits settled (%d edit rebuilds): vegetation re-scattered so ")
				       TEXT("nothing follows the old surface"), Edits);
				return;
			}
		}
	}

	// E3: S50 is the open-box terrain look. Applied here (not only on the first scatter rebuild)
	// because a fresh save can sit still for minutes and the player must never see the old
	// Content/Art instance. Idempotent: ApplyGroundMaterial only sets the actor's material slot.
	if (bApplyGround && !bGroundMaterialApplied)
	{
		bGroundMaterialApplied = ApplyGroundMaterial(World, bGroundMacro);
	}

	// 方案 B：固定地图的锚点恒定在 (0,0)，chunk 判定就永远不会变，所以换新世界（world.newgame /
	// 读档）或地形种子变化后必须自己触发一次重算：旧的植被实例还按旧地表高度摆着（陷进地下或
	// 悬空）。触发方式与 W5 地形编辑后重算一致（LastChunk 复位 → 下面的常规 Rebuild 路径）。
	if (IsVegFixedAnchorEnabled())
	{
		uint32 FixedSeed = 0;
		if (AFactoryWorldView* FixedView = FindWorldView(World))
		{
			if (UFactoryFixedMapTerrain* Fixed = FixedView->GetFixedTerrainComponent())
			{
				FixedSeed = Fixed->GetCacheSeed();
			}
		}
		if (FixedSeed != LastFixedMapSeed)
		{
			const uint32 PreviousSeed = LastFixedMapSeed;
			LastFixedMapSeed = FixedSeed;
			LastChunk = FIntPoint(MAX_int32, MAX_int32);
			if (PreviousSeed != 0u)
			{
				UE_LOG(LogWorldVeg, Display,
				       TEXT("[S45][FIXEDMAP] veg: fixed-map seed %u -> %u, re-scatter on the new surface"),
				       PreviousSeed, FixedSeed);
			}
		}
	}

	// 方案 B：流送锚点（固定地图 = 地图中心，否则相机）。见 GetScatterAnchorLocation 注释。
	const FVector CameraLocation = GetScatterAnchorLocation(PC);
	const FIntPoint Chunk(FMath::FloorToInt(CameraLocation.X / ChunkSizeCm),
	                      FMath::FloorToInt(CameraLocation.Y / ChunkSizeCm));
	if (Chunk == LastChunk && LastChunk.X != MAX_int32)
	{
		// W2VEGLOAD: the window has not moved, but a streamed batch may still have chunks
		// waiting - keep draining it instead of idling until the next 64 m boundary.
		if (HasPendingVegChunks())
		{
			PumpVegChunkQueue();
		}
		return;
	}
	Rebuild(/*bForce=*/false);
	// W2VEGLOAD: the player's own chunk goes in this frame; the ring follows over the next
	// frames, nearest-first, inside the per-frame budget.
	PumpVegChunkQueue();
}


namespace
{
const TCHAR* const GroundMacroMi =
    TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_E2a.MI_GroundTerrain_E2a");
/**
 * E3: the terrain instance the mesh uses lives under Content/Art (off limits), so the project
 * default has to be delivered by pointing the terrain mesh at an asset of our own. S50's
 * MI_GroundTerrain_S50 (5 layers: meadow / dry hay / forest litter / slope rock-grass / damp
 * moss) is that default now - "开箱即用" instead of behind world.veg.ground 1.
 */
const TCHAR* const GroundS50Mi =
    TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_S50.MI_GroundTerrain_S50");
const TCHAR* const GroundOriginalMi =
    TEXT("/Game/Art/Materials/MI_GroundTerrain.MI_GroundTerrain");

/**
 * E2b v2: the terrain instance the mesh uses lives under Content/Art (off limits), so the
 * dirt/dry-patch macro variation is delivered by pointing the terrain mesh at the E2b instance
 * of M_GroundTerrain - the E2a duplicate of M_Ground with macro variation, view tiling and a
 * detail normal appended (155 nodes, macro scalar 0.75 / tiles 26 m + 7 m).
 * World view API only; nothing in Content/Art is modified.
 *
 * E3: bMacro=false now selects the S50 5-layer instance (default look); bMacro=true keeps the
 * E2a macro variation. The Content/Art original is only a labelled fallback now.
 */
bool ApplyGroundMaterial(UWorld* World, bool bMacro)
{
	AFactoryWorldView* View = nullptr;
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		View = *It;
		break;
	}
	if (View == nullptr)
	{
		UE_LOG(LogWorldVegGround, Warning, TEXT("[E2bVEG] ground: no AFactoryWorldView"));
		return false;
	}
	const TCHAR* WantedPath = bMacro ? GroundMacroMi : GroundS50Mi;
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, WantedPath);
	if (Material == nullptr && !bMacro)
	{
		UE_LOG(LogWorldVegGround, Warning,
		       TEXT("[E3] S50 ground instance missing (%s) - falling back to Content/Art %s"),
		       GroundS50Mi, GroundOriginalMi);
		Material = LoadObject<UMaterialInterface>(nullptr, GroundOriginalMi);
	}
	if (Material == nullptr)
	{
		UE_LOG(LogWorldVegGround, Error, TEXT("[E2bVEG] ground material missing: %s"), WantedPath);
		return false;
	}
	View->SetTerrainMeshMaterial(Material);
	UE_LOG(LogWorldVegGround, Display, TEXT("[E2bVEG] terrain material -> %s (macro=%d)"),
	       *Material->GetPathName(), bMacro ? 1 : 0);
	return true;
}
} // namespace

void UFactoryVegetationScatterSubsystem::Rebuild(bool bForce)
{
	(void)bForce;
	UWorld* World = GetWorld();
	if (World == nullptr || !Scatter.IsValid())
	{
		return;
	}
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	if (PC == nullptr)
	{
		return;
	}
	// 方案 B：锚点（固定地图 = 地图中心）。窗口/带距/排序全部从它派生。
	const FVector Camera = GetScatterAnchorLocation(PC);
	LastCamera = Camera;
	LastChunk = FIntPoint(FMath::FloorToInt(Camera.X / ChunkSizeCm),
	                      FMath::FloorToInt(Camera.Y / ChunkSizeCm));
	++RebuildCount;

	const double Start = FPlatformTime::Seconds();
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	TArray<FVegScatterInstance> Instances;

	// C2: 建筑占位格（机器足迹 / 传送带 / 管道）每次重建都从 sim world 现算 ——
	// 读档后机器还在，它脚下的植被也就不会回来（不依赖额外存档字段）。
	{
		TSet<FIntPoint> Occupied;
		const World::Sim::SimWorld& SimWorld = Runtime.GetWorld();
		for (const World::Sim::Machine& Machine : SimWorld.Machines())
		{
			if (!Machine.bAlive)
			{
				continue;
			}
			const int32 Width = FMath::Max(1, Machine.EffectiveWidth());
			const int32 Height = FMath::Max(1, Machine.EffectiveHeight());
			for (int32 Dy = 0; Dy < Height; ++Dy)
			{
				for (int32 Dx = 0; Dx < Width; ++Dx)
				{
					Occupied.Add(FIntPoint(Machine.X + Dx, Machine.Y + Dy));
				}
			}
		}
		for (const World::Sim::Belt& Belt : SimWorld.Belts())
		{
			if (Belt.bAlive)
			{
				Occupied.Add(FIntPoint(Belt.X, Belt.Y));
			}
		}
		for (const World::Sim::PipeNode& Pipe : SimWorld.Pipes().Nodes())
		{
			if (Pipe.bAlive)
			{
				Occupied.Add(FIntPoint(Pipe.X, Pipe.Y));
			}
		}
		Scatter->SetOccupiedTiles(Occupied);
		UE_LOG(LogWorldVeg, Display, TEXT("[C2] occupied tiles from sim world: %d"), Occupied.Num());
	}

	// E9 evidence switch (world.e9.legacy): rebuilds the pre-E9 vegetation so the same camera can
	// produce a before/after pair. Never on unless the user sets the cvar.
	const bool bLegacy = CVarE9Legacy.GetValueOnGameThread() != 0;
	GE9RockSinkMin = bLegacy ? 0.30f : RockSinkMinFraction;
	GE9RockSinkMax = bLegacy ? 0.50f : RockSinkMaxFraction;
	GE9RockExtraSinkMin = bLegacy ? 0.0f : RockExtraSinkMinCm;
	GE9RockExtraSinkMax = bLegacy ? 0.0f : RockExtraSinkMaxCm;
	GE9RockTilt = bLegacy ? 0.0f : 1.0f;
	GE9NearCardScale = bLegacy ? 1.0f : 1.5f;
	TArray<FVegScatterInstance> ImpostorInstances;
	const FVector CameraPlanar(Camera.X, Camera.Y, 0.0f);
	float LastImpostorDistanceCm = 0.0f;

	// E3: the surface the LOD/near meshes actually draw. This is the placement height for every
	// layer now; the trace grids below only exist as a fallback for a world with no chunk meshes
	// (they cost 1 200 line traces per rebuild and cannot reach past the 3x3 collision window).
	//
	// The LOD streamer builds its slots across frames, so a scatter rebuild that runs right after
	// a teleport can see holes in the ring and fall back to the old grid interpolation - that is
	// where the last >1 m hover samples came from. Pump the pending slots inside a small budget
	// first so placement reads a complete LOD field.
	if (AFactoryWorldView* View = FindWorldView(World))
	{
		if (UFactoryTerrainLodComponent* Lod = View->GetTerrainLodComponent())
		{
			const int32 Built = Lod->Pump(Runtime.GetTerrain(), 80.0);
			if (Built > 0)
			{
				UE_LOG(LogWorldVeg, Display, TEXT("[E3VEG] LOD pumped %d slot(s) before sampling"), Built);
			}
		}
	}
	FRenderedTerrainSampler Rendered;
	Rendered.Build(World);
	const float SimZAtCamera =
	    static_cast<float>(Runtime.GroundHeightCm(FMath::FloorToInt(Camera.X / 100.0f),
	                                               FMath::FloorToInt(Camera.Y / 100.0f)));
	FVegHeightGrid NearGrid;
	FVegHeightGrid FarGrid;
	const AActor* IgnorePawn = PC->GetPawn();
	const bool bNeedTraceGrids = Rendered.Lattices.Num() == 0;
	if (bNeedTraceGrids)
	{
		BuildHeightGrid(World, Camera.X, Camera.Y, SimZAtCamera, 800.0f, 17, IgnorePawn, NearGrid);
		BuildHeightGrid(World, Camera.X, Camera.Y, SimZAtCamera, 3200.0f, 29, IgnorePawn, FarGrid);
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E3VEG] rendered surface: meshes=%d verts=%d lattices=%d (coarse>=16m %d) "
	            "fallbackTraceGrids=%d"),
	       Rendered.MeshCount, Rendered.VertexCount, Rendered.Lattices.Num(), Rendered.CoarseLattices,
	       bNeedTraceGrids ? 1 : 0);

	auto SampleGround = [&Runtime](int32 TileX, int32 TileY)
	{
		return static_cast<float>(Runtime.GroundHeightCm(TileX, TileY));
	};
	// turn 41: SampleBiomeWeights() costs ~1.2 us and a rebuild calls it ~14 000 times (every
	// impostor-band chunk centre for the treeline test, plus one per candidate). The weights are
	// a pure function of (seed, world-gen version, tile), so memoise them per tile: the first
	// rebuild on a seed fills the map, later chunk crossings are plain hash lookups.
	static TMap<int64, World::WorldGen::BiomeWeights> GBiomeTileCache;
	static uint32 GBiomeCacheSeed = 0;
	static int32 GBiomeCacheVersion = -1;
	static int64 GBiomeCacheHits = 0;
	static int64 GBiomeCacheMisses = 0;
	GBiomeCacheHits = 0;
	GBiomeCacheMisses = 0;
	if (GBiomeCacheSeed != Seed ||
	    GBiomeCacheVersion != static_cast<int32>(World::WorldGen::WorldGenVersion))
	{
		GBiomeTileCache.Reset();
		GBiomeCacheSeed = Seed;
		GBiomeCacheVersion = static_cast<int32>(World::WorldGen::WorldGenVersion);
	}
	auto SampleBiome = [&Terrain](int32 TileX, int32 TileY,
	                             std::array<uint8, 7>& Out) -> bool
	{
		const int64 CacheKey = (static_cast<int64>(TileX) << 32) ^ static_cast<uint32>(TileY);
		const World::WorldGen::BiomeWeights* Weights = GBiomeTileCache.Find(CacheKey);
		if (Weights != nullptr)
		{
			++GBiomeCacheHits;
		}
		if (Weights == nullptr)
		{
			++GBiomeCacheMisses;
			if (GBiomeTileCache.Num() > 200000)
			{
				GBiomeTileCache.Reset();   // defensive cap; a full 8 km map is ~6 400 tiles
			}
			Weights = &GBiomeTileCache.Add(CacheKey, Terrain.SampleBiomeWeights(TileX, TileY));
		}
		uint16 Sum = 0;
		for (int32 Index = 0; Index < 7; ++Index)
		{
			Out[Index] = Weights->Value[Index];
			Sum = static_cast<uint16>(Sum + Out[Index]);
		}
		return Sum > 8;
	};

	// The camera's own chunk first: a capped rebuild must never starve the 0-20 m band.
	TArray<FIntPoint, TInlineAllocator<1>> OrderedChunks;
	OrderedChunks.Add(LastChunk);
	TArray<FIntPoint> OtherChunks;
	OtherChunks.Reserve((2 * ChunkRadius + 1) * (2 * ChunkRadius + 1) - 1);
	for (int32 Cy = LastChunk.Y - ChunkRadius; Cy <= LastChunk.Y + ChunkRadius; ++Cy)
	{
		for (int32 Cx = LastChunk.X - ChunkRadius; Cx <= LastChunk.X + ChunkRadius; ++Cx)
		{
			if (Cx == LastChunk.X && Cy == LastChunk.Y)
			{
				continue;
			}
			OtherChunks.Add(FIntPoint(Cx, Cy));
		}
	}
	OrderedChunks.Append(OtherChunks);
	for (const FIntPoint& Chunk : OrderedChunks)
	{
		{
			const int32 Cx = Chunk.X;
			const int32 Cy = Chunk.Y;
			const FVector ChunkCenter((Cx + 0.5f) * ChunkSizeCm, (Cy + 0.5f) * ChunkSizeCm, 0.0f);
			const float Distance = static_cast<float>(FVector::Dist2D(ChunkCenter, CameraPlanar));
			if (Distance > ImpostorRadiusCm + ChunkSizeCm)
			{
				continue;
			}
			const bool bNearChunk = (Cx == LastChunk.X && Cy == LastChunk.Y);
			const EVegLayer Band = bNearChunk ? EVegLayer::NearCards : LayerOfDistance(Distance);

			if (Band == EVegLayer::Impostors)
			{
				// turn 41: the treeline test runs once per chunk (~14 000 chunks inside the 4 km
				// impostor radius) and the biome weights are a pure function of (seed, tile).
				// A per-tile 0/1/2(unknown) mask turns ~14 000 TMap lookups per rebuild into
				// array reads; the mask fills lazily, so a seed pays its ~7 ms once at startup.
				// Keyed by CHUNK (64 m), not by the 100-unit tile of the sampler: chunk centres
				// span +-4 064 m, i.e. +-64 chunks, so 129 x 129 bytes cover the impostor radius.
				const int32 ForestMaskRadius = FMath::CeilToInt(ImpostorRadiusCm / ChunkSizeCm) + 2;
				const int32 ForestMaskSize = ForestMaskRadius * 2 + 1;
				static TArray<uint8> GForestMask;
				static uint32 GForestMaskSeed = 0;
				static int32 GForestMaskVersion = -1;
				if (GForestMaskSeed != Seed ||
				    GForestMaskVersion != static_cast<int32>(World::WorldGen::WorldGenVersion))
				{
					GForestMask.Init(2, ForestMaskSize * ForestMaskSize);
					GForestMaskSeed = Seed;
					GForestMaskVersion =
					    static_cast<int32>(World::WorldGen::WorldGenVersion);
				}
				const int32 CenterTileX = FMath::FloorToInt(ChunkCenter.X / 100.0f);
				const int32 CenterTileY = FMath::FloorToInt(ChunkCenter.Y / 100.0f);
				const int32 MaskX = Cx + ForestMaskRadius;
				const int32 MaskY = Cy + ForestMaskRadius;
				uint8 HasForest = 0;
				if (MaskX >= 0 && MaskX < ForestMaskSize && MaskY >= 0 && MaskY < ForestMaskSize)
				{
					uint8& Cell = GForestMask[MaskY * ForestMaskSize + MaskX];
					if (Cell == 2)
					{
						std::array<uint8, 7> CenterWeights{};
						Cell = (SampleBiome(CenterTileX, CenterTileY, CenterWeights) &&
						        CenterWeights[1] >= 90)
						           ? 1
						           : 0;
					}
					HasForest = Cell;
				}
				else
				{
					std::array<uint8, 7> CenterWeights{};
					HasForest = (SampleBiome(CenterTileX, CenterTileY, CenterWeights) &&
					             CenterWeights[1] >= 90)
					                ? 1
					                : 0;
				}
				if (HasForest == 0)
				{
					continue;   // treeline only where the forest actually is
				}
			}

			FRandomStream Rng(static_cast<int32>(HashChunk(Seed, Cx, Cy, static_cast<int32>(Band))));
			int32 Jobs = 1;
			EVegLayer Layers[4] = {Band, Band, Band, Band};
			if (bNearChunk)
			{
				Layers[0] = EVegLayer::NearGeometry;
				Layers[1] = EVegLayer::NearCards;
				Layers[2] = EVegLayer::TallForbs;
				// W1: the 4th near job is the tall-grass layer the player looks THROUGH -
				// 0-12 m, 0.9-1.1 m blades, drawn from the existing TallForbs buckets so it
				// costs zero new draw calls.
				Layers[3] = EVegLayer::TallForbs;
				Jobs = 4;
			}
			for (int32 Job = 0; Job < Jobs; ++Job)
			{
				const EVegLayer Layer = Layers[Job];
				const bool bNearTall = Job == 3;
				// W1：卡片层默认关闭（甲方「不要用贴图草，用模型」）；几何草走下面的独立 pass。
				if (IsGrassCardLayer(Layer) && !GrassCardsEnabled())
				{
					continue;
				}
				if (Layer == EVegLayer::NearGeometry && !bLegacy)
				{
					continue; // W1: the geometry pass below owns 0-40 m now
				}
				float Density = GLayerDensity[static_cast<int32>(Layer)] * DensityScale;
				if (bNearTall)
				{
					// W1: the tall-grass job has its own density and its own 12 m radius; it
					// shares the TallForbs buckets, so it adds blades, not draw calls.
					Density = NearTallGrassDensity * DensityScale;
				}
				if (bLegacy && Layer == EVegLayer::NearCards)
				{
					Density = 150.0f * DensityScale; // E8 value, for the before shot
				}
				// density is clusters per 100 m^2 and the chunk is 64x64 m = 4096 m^2, so the
				// divisor is 100 * 10000 (cm^2 per m^2), not 10000 - the first version was 100x
				// too dense and hit the instance cap in the far band.
				int32 Count = FMath::RoundToInt(Density * ChunkSizeCm * ChunkSizeCm / 1000000.0f);
				if (Layer == EVegLayer::Impostors)
				{
					// per-band: dense 400 m-1 km, silhouette only 1-4 km. A density that rounds
					// to zero still places one billboard with that probability, otherwise the
					// 1-4 km ring (11 500 chunks) would be either empty or 11 500 strong.
					const float ImpostorDensity =
					    Distance <= ImpostorNearBandCm ? GImpostorDensityNear : GImpostorDensityFar;
					const float Expected = ImpostorDensity * DensityScale *
					                       (ChunkSizeCm * ChunkSizeCm / 1000000.0f);
					Count = FMath::FloorToInt(Expected);
					if (Rng.FRand() < (Expected - Count))
					{
						++Count;
					}
				}
				for (int32 Index = 0; Index < Count; ++Index)
				{
					if (Instances.Num() >= MaxInstances)
					{
						break;
					}
					const FVector Position((Cx * ChunkSizeCm) + Rng.FRand() * ChunkSizeCm,
					                       (Cy * ChunkSizeCm) + Rng.FRand() * ChunkSizeCm, 0.0f);
					const int32 TileX = FMath::FloorToInt(Position.X / 100.0f);
					const int32 TileY = FMath::FloorToInt(Position.Y / 100.0f);
					// W1: the tall-grass job only exists in the 0-12 m ring the player walks
					// through; outside it the same buckets are fed by the TallForbs job.
					if (bNearTall &&
					    FVector::Dist2D(Position, CameraPlanar) > NearTallGrassRadiusCm)
					{
						continue;
					}
					std::array<uint8, 7> Weights{};
					if (!SampleBiome(TileX, TileY, Weights))
					{
						continue;
					}
					// W1: 225 -> 420. The brief keeps the density boost to <= 30 m; the rest of
					// the 64 m camera chunk keeps a HIGHER floor than E9 did (0.625 -> 0.35
					// skip = ~273/100 m^2 out there instead of 150) because a 2.8x step at the
					// 30 m line is visible as a ring when the player walks. Measured with
					// world.veg.measure: see the report.
					if (Layer == EVegLayer::NearCards && !bLegacy &&
					    FVector::Dist2D(Position, CameraPlanar) > 3000.0f)
					{
						if (Rng.FRand() < 0.35f)
						{
							continue;
						}
					}
					// E3: the rendered surface wins whenever the sampler can answer - it is the
					// exact triangle the far/near mesh draws, at any distance, with no trace.
					const float SimHere = SampleGround(TileX, TileY);
					float RenderedZ = 0.0f;
					const bool bFromMesh = Rendered.Sample(Position.X, Position.Y, RenderedZ);
					const bool bNearPoint =
					    FVector::Dist2D(Position, CameraPlanar) <= 6400.0f;
					float Ground = SimHere;
					if (bFromMesh)
					{
						Ground = RenderedZ;
					}
					else
					{
						Ground = SimHere + (bNearPoint ? NearGrid.At(Position.X, Position.Y)
						                               : FarGrid.At(Position.X, Position.Y));
					}
					if (!bFromMesh &&
					    (Layer == EVegLayer::NearCards || Layer == EVegLayer::TallForbs))
					{
						const float Traced = TraceGroundCorrect(World, Position.X, Position.Y, SimHere,
						                                       IgnorePawn);
						if (!FMath::IsNearlyZero(Traced))
						{
							Ground = SimHere + Traced;
						}
						else
						{
							Ground = SmoothedSimHeight(Runtime, TileX, TileY);
						}
					}

					FVegScatterInstance Instance;
					if (Layer == EVegLayer::NearGeometry)
					{
						const int32 Grass = Rng.RandRange(0, 2);
						Instance.Bucket = BucketFor(EVegLayer::NearGeometry, Grass);
						Instance.Rotation = FQuat(FRotator(0.0f, Rng.FRandRange(0.0f, 360.0f), 0.0f));
						Instance.Scale = FVector::OneVector;
						Instance.Location = FVector(Position.X, Position.Y, Ground);
					}
					else if (Layer == EVegLayer::Impostors)
					{
						// 400 m-4 km: no collision out there, so the height comes from the same
						// TerrainGenerator::SampleHeightCm the S45 far field uses.
						const bool bNearBand = Distance <= ImpostorNearBandCm;
						Instance.Bucket = BucketFor(EVegLayer::Impostors, 0, bNearBand ? 0 : 1);
						if (Instance.Bucket == INDEX_NONE)
						{
							continue;
						}
						const FVector ToCamera = Camera - Position;
						const float Yaw =
						    FMath::RadiansToDegrees(FMath::Atan2(ToCamera.Y, ToCamera.X));
						Instance.Rotation = CardQuat(Yaw);
						Instance.Scale = FVector::OneVector;
						// E3: the billboard's bottom edge sits ON the rendered surface (Ground was
						// resolved from the far-field LOD mesh vertices above, not from a smoothed
						// approximation of the world data - that approximation is what floated).
						const float Height = GBucketDefs[Instance.Bucket].HeightCm;
						Instance.Location = FVector(Position.X, Position.Y, Ground + Height * 0.5f);
						ImpostorInstances.Add(Instance);
						LastImpostorDistanceCm = FMath::Max(LastImpostorDistanceCm, Distance);
						continue;
					}
					else
					{
						// the near band only carries tall/mid/large/celandine buckets, so a forest
						// tile's first pick (fern) would silently drop the cluster and halve the
						// measured density (25.8 vs 36 per 100 m^2). Retry, then fall back to the
						// tall card so density stays at the layered target.
						int32 Bucket = INDEX_NONE;
						for (int32 Attempt = 0; Attempt < 3 && Bucket == INDEX_NONE; ++Attempt)
						{
							const int32 Card = PickCard(Weights, Rng);
							if (Card == INDEX_NONE)
							{
								break;
							}
							Bucket = BucketFor(Layer, Card);
						}
						if (Bucket == INDEX_NONE)
						{
							Bucket = BucketFor(Layer, 0);
						}
						if (Bucket == INDEX_NONE)
						{
							continue;
						}
						Instance.Bucket = Bucket;
						// A cluster is a tuft of 8-12 cards mixed from 2-3 species (the lead's
						// v2 note: 2-4 cards read as scattered dots, not grass). The sub-cards
						// interleave: independent yaw, +/-25% scale, +/-55 cm offsets, and each
						// one re-picks its species from the cluster's species set.
						bool ClusterSpecies[GCardCount] = {false};
						if (Layer == EVegLayer::NearCards)
						{
							const bool TallOnly[GCardCount] = {true, true, true, false, false, true,
							                                   false};
							const int32 SpeciesCount = 2 + Rng.RandRange(0, 1);
							for (int32 Species = 0; Species < SpeciesCount; ++Species)
							{
								const int32 Chosen = PickCard(Weights, Rng, TallOnly);
								if (Chosen != INDEX_NONE)
								{
									ClusterSpecies[Chosen] = true;
								}
							}
						}
						else
						{
							const bool ForbOnly[GCardCount] = {false, false, false, true, true, true,
							                                  false};
							for (int32 Species = 0; Species < 2; ++Species)
							{
								const int32 Chosen = PickCard(Weights, Rng, ForbOnly);
								if (Chosen != INDEX_NONE)
								{
									ClusterSpecies[Chosen] = true;
								}
							}
						}
						const int32 CardsPerCluster =
						    bNearTall ? Rng.RandRange(3, 4)
						              : (Layer == EVegLayer::NearCards ? Rng.RandRange(8, 12)
						                                               : Rng.RandRange(2, 3));
						for (int32 Sub = 0; Sub < CardsPerCluster; ++Sub)
						{
							int32 SubBucket = Instance.Bucket;
							if (Sub > 0)
							{
								for (int32 Try = 0; Try < 4; ++Try)
								{
									const int32 Chosen = PickCard(Weights, Rng);
									if (Chosen != INDEX_NONE && ClusterSpecies[Chosen])
									{
										const int32 Candidate = BucketFor(Layer, Chosen);
										if (Candidate != INDEX_NONE)
										{
											SubBucket = Candidate;
											break;
										}
									}
								}
							}
							Instance.Bucket = SubBucket;
							Instance.Rotation = CardQuat(Rng.FRandRange(0.0f, 360.0f));
							// W1 (user "草怎么这么平"): one art-directed WORLD height per
							// species decides the scale, instead of the 0.75-1.25 x 1.5 range
							// that left the near band at 0.17-0.45 m. Scale = target / the
							// card's own height, so a 16 cm tuft and a 102 cm fern can be told
							// to end up at 0.92 m and 0.62 m respectively.
							// E9's "bigger card" fix is kept as the fallback for the layers
							// that are not in the near band (mid / far keep their old range).
							const int32 Card =
							    FMath::Clamp(GBucketDefs[SubBucket].Card, 0, GCardCount - 1);
							const float Target =
							    bNearTall
							        ? GNearTallHeightCm[Card]
							        : (Layer == EVegLayer::NearCards
							               ? GNearCardHeightCm[Card]
							               : (Layer == EVegLayer::TallForbs
							                      ? GTllForbHeightCm[Card]
							                      : 0.0f));
							const float Scale =
							    Target > 0.0f
							        ? (Target / FMath::Max(GBucketDefs[SubBucket].HeightCm, 1.0f)) *
							              Rng.FRandRange(0.92f, 1.08f)
							        : Rng.FRandRange(0.75f, 1.25f) *
							              (Layer == EVegLayer::NearCards ? GE9NearCardScale : 1.0f);
							// W1: Z scaled too - the cross card's second quad is width-wide in
							// Z and has to follow the first quad, otherwise the two halves of
							// the cross are different sizes.
							Instance.Scale = FVector(Scale, Scale, Scale);
							const float Height = GBucketDefs[SubBucket].HeightCm * Scale;
							// W1: cluster spacing -20 % (55 -> 44 cm). With the density up 1.78x
							// the clusters would otherwise merge into one flat sheet; a tighter
							// tuft is what reads as a tuft.
							const float JitterX = Rng.FRandRange(-44.0f, 44.0f);
							const float JitterY = Rng.FRandRange(-44.0f, 44.0f);
							// E3: the cluster's ground was sampled at the cluster centre, but each
							// sub-card is placed up to 55 cm away. On a terrace riser that offset is
							// worth >1 m of height, which is exactly what the hover gate measured
							// (max 152 cm, worst layer = mid cards). Re-sample the drawn surface at
							// the card's own position.
							const float CardX = Position.X + JitterX;
							const float CardY = Position.Y + JitterY;
							float CardGround = Ground;
							float CardRendered = 0.0f;
							if (Rendered.Sample(CardX, CardY, CardRendered))
							{
								CardGround = CardRendered;
							}
							Instance.Location = FVector(CardX, CardY, CardGround + Height * 0.42f);
							Instances.Add(Instance);
						}
						continue;
					}
					Instances.Add(Instance);
				}
				if (Instances.Num() >= MaxInstances)
				{
					break;
				}
			}
			if (Instances.Num() >= MaxInstances)
			{
				break;
			}
		}
		if (Instances.Num() >= MaxInstances)
		{
			break;
		}
	}

	// -------------------------------------------------------------------------
	// E5: scanned props - forest / slope / river
	//
	// Same 64 m chunk grid, same FRenderedTerrainSampler surface as every other layer, but its
	// own radius (PropRadiusCm) and its own density table, because a 2.7 m boulder is not a
	// grass card: it must not be placed 4 km out, and its density is per biome, not per
	// distance band. Candidate -> biome is resolved from the terrain's own data:
	//   forest  <- SampleTile().Weights[Forest]
	//   slope   <- Weights[Alpine] + 0.45 * Weights[Volcano], times the slope weight
	//   river   <- Weights[Ocean]+Weights[Lake], or the river/lake carve depth near 0
	// so a prop never lands in a biome that does not exist there. Nothing here reads a random
	// seed other than HashChunk(Seed, chunk, 900), which is what makes the layout deterministic.
	// -------------------------------------------------------------------------
	const int32 PropChunkRadius =
	    FMath::CeilToInt(static_cast<float>(PropRadiusCm) / ChunkSizeCm) + 1;
	const float TotalPropDensity = GPropDensities[0] + GPropDensities[1] + GPropDensities[2];
	int32 PropCandidates = 0;
	int32 PropSupportRejected = 0;
	int32 PropLargePlaced = 0;
	int32 PropPlaced = 0;
	int32 PropPlacedByBiome[3] = {0, 0, 0};
	constexpr int32 MaxLargeBoulders = 160;
	// E7: one prop instance, shared by the single stone / cluster / root / moss paths. Same
	// transform rules the E5 pass had (random yaw, +/-25 % uniform scale, +/-12 % XY warp, the
	// E6 moss tilt/shrink), plus an optional scale multiplier that the cluster shards use.
	auto EmitPropInstance = [&](int32 Bucket, int32 Biome, const FVector2D& Pos, float ScaleMul,
	                            FRandomStream& Rng) -> bool
	{
		if (PropPlaced >= MaxPropInstances || Bucket < 0 || Bucket >= GBucketCount ||
		    GBucketDefs[Bucket].Layer != EVegLayer::Props)
		{
			return false;
		}
		const FBucketDef& Def = GBucketDefs[Bucket];
		const int32 Tx = FMath::FloorToInt(Pos.X / 100.0f);
		const int32 Ty = FMath::FloorToInt(Pos.Y / 100.0f);
		float Ground = 0.0f;
		if (!Rendered.Sample(Pos.X, Pos.Y, Ground))
		{
			Ground = static_cast<float>(SampleGround(Tx, Ty));
		}
		FVegScatterInstance Instance;
		Instance.Bucket = Bucket;
		Instance.Rotation = FQuat(FRotator(0.0f, Rng.FRandRange(0.0f, 360.0f), 0.0f));
		const float Uniform = Rng.FRandRange(0.75f, 1.25f) * ScaleMul;
		Instance.Scale = FVector(Uniform * Rng.FRandRange(0.88f, 1.12f),
		                         Uniform * Rng.FRandRange(0.88f, 1.12f), Uniform);
		if (Def.bGroundDecal && MossBlendEnabled())
		{
			// E6 moss blending, placement half: follow the local surface (capped at 24 deg)
			// and shrink, so a 140 cm rug becomes an 87 cm moss patch.
			const float Hx = static_cast<float>(
			    Terrain.SampleHeightCm(Tx + 1, Ty) - Terrain.SampleHeightCm(Tx - 1, Ty));
			const float Hy = static_cast<float>(
			    Terrain.SampleHeightCm(Tx, Ty + 1) - Terrain.SampleHeightCm(Tx, Ty - 1));
			const FVector N = FVector(-Hx, -Hy, 200.0f).GetSafeNormal();
			const float TiltDeg = FMath::RadiansToDegrees(
			    FMath::Acos(FMath::Clamp(static_cast<float>(N.Z), 0.0f, 1.0f)));
			FQuat Tilt = FQuat::FindBetweenNormals(FVector::UpVector, N);
			if (TiltDeg > 24.0f)
			{
				Tilt = FQuat::Slerp(FQuat::Identity, Tilt, 24.0f / FMath::Max(TiltDeg, 1.0e-3f));
			}
			Instance.Rotation = Tilt * Instance.Rotation;
			Instance.Scale *= 0.62f;
		}
		else if (Def.bStone && GE9RockTilt > 0.5f)
		{
			// E9 (user "石头...全都平放在表面"): a stone's up axis follows the local terrain
			// normal, capped at 38 deg, so a boulder on a bank is bedded INTO the bank. Without
			// this the yaw-only rotation left every stone standing straight up out of a slope,
			// which is what read as "floating flat on the surface" from the side.
			const float Hx = static_cast<float>(
			    Terrain.SampleHeightCm(Tx + 1, Ty) - Terrain.SampleHeightCm(Tx - 1, Ty));
			const float Hy = static_cast<float>(
			    Terrain.SampleHeightCm(Tx, Ty + 1) - Terrain.SampleHeightCm(Tx, Ty - 1));
			const FVector N = FVector(-Hx, -Hy, 200.0f).GetSafeNormal();
			const float TiltDeg = FMath::RadiansToDegrees(
			    FMath::Acos(FMath::Clamp(static_cast<float>(N.Z), 0.0f, 1.0f)));
			FQuat Tilt = FQuat::FindBetweenNormals(FVector::UpVector, N);
			if (TiltDeg > RockNormalAlignMaxDeg)
			{
				Tilt = FQuat::Slerp(FQuat::Identity, Tilt,
				                    RockNormalAlignMaxDeg / FMath::Max(TiltDeg, 1.0e-3f));
			}
			Instance.Rotation = Tilt * Instance.Rotation;
		}
		else if (Def.bLayFlat)
		{
			// Z8 P0: a root scan authored roots-up stood on end and read as a bundle of stakes
			// in the meadow. Pitch it onto its side (the mesh's up axis becomes horizontal) and
			// sink it 18 % of its own world height, so what is left are a couple of deadfall
			// limbs lying between the grass tufts.
			const float PitchDeg = 90.0f + Rng.FRandRange(-8.0f, 8.0f);
			Instance.Rotation =
			    FQuat(FRotator(PitchDeg, Rng.FRandRange(0.0f, 360.0f), 0.0f));
			Instance.Location = FVector(Pos.X, Pos.Y, Ground);
			const float OwnHeight = Def.PropTargetCm * Instance.Scale.Z;
			Instance.Location.Z -= OwnHeight * 0.18f;
			Instance.PropBiome = static_cast<int8>(Biome);
			Instances.Add(Instance);
			++PropPlaced;
			if (Biome >= 0 && Biome < 3)
			{
				++PropPlacedByBiome[Biome];
			}
			return true;
		}
		Instance.Location = FVector(Pos.X, Pos.Y, Ground);
		Instance.PropBiome = static_cast<int8>(Biome);
		Instances.Add(Instance);
		++PropPlaced;
		if (Biome >= 0 && Biome < 3)
		{
			++PropPlacedByBiome[Biome];
		}
		return true;
	};

	// E7: cluster bookkeeping. ClusterCredit accumulates RockClusterPieceShare per stone
	// candidate and is paid back by whole clusters, so in the long run ~30 % of the stone
	// pieces sit in clusters no matter how steep the ground is.
	float ClusterCredit = 0.0f;
	/**
	 * E7: every cluster piece beyond the candidate that spawned it is paid back by skipping
	 * later stone candidates. Total stone pieces therefore stay exactly at the density table
	 * value (the -30 % cut), while 30 % of those pieces sit in 4-8 piece clusters. A per-chunk
	 * piece budget was tried first and measured a slope density of 0.49/100 m2 - it under-cut
	 * stones in chunks whose CENTRE has no slope even though their edges do, because the
	 * budget was estimated from the chunk centre.
	 */
	int32 StoneDebt = 0;
	int32 PropClusterCount = 0;
	int32 PropClusterPieces = 0;
	int32 PropRockPieces = 0;
	int32 PropSingles = 0;

	for (int32 Cy = LastChunk.Y - PropChunkRadius; Cy <= LastChunk.Y + PropChunkRadius; ++Cy)
	{
		for (int32 Cx = LastChunk.X - PropChunkRadius; Cx <= LastChunk.X + PropChunkRadius; ++Cx)
		{
			const FVector ChunkCenter((Cx + 0.5f) * ChunkSizeCm, (Cy + 0.5f) * ChunkSizeCm, 0.0f);
			if (FVector::Dist2D(ChunkCenter, CameraPlanar) > PropRadiusCm + ChunkSizeCm * 0.75f)
			{
				continue;
			}
			FRandomStream PropRng(static_cast<int32>(HashChunk(Seed, Cx, Cy, 900)));
			const int32 Count = FMath::RoundToInt(TotalPropDensity * PropDensityScale *
			                                      (ChunkSizeCm * ChunkSizeCm / 1000000.0f));
			int32 LargeInChunk = 0;
			// E7: this chunk's stone piece budget and the part of it that must go into 4-8
			// piece clusters. Clusters are paid out of the same budget as singles, so the
			// -30 % density cut cannot be undone by the clustering.
			for (int32 Index = 0; Index < Count; ++Index)
			{
				if (PropPlaced >= MaxPropInstances)
				{
					break;
				}
				++PropCandidates;
				const FVector Position((Cx * ChunkSizeCm) + PropRng.FRand() * ChunkSizeCm,
				                       (Cy * ChunkSizeCm) + PropRng.FRand() * ChunkSizeCm, 0.0f);
				const int32 TileX = FMath::FloorToInt(Position.X / 100.0f);
				const int32 TileY = FMath::FloorToInt(Position.Y / 100.0f);
				const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(TileX, TileY);
				const FPropSupport Support = ComputePropSupport(Terrain, Sample, TileX, TileY);
				if (Support.Forest <= 0.0f && Support.Slope <= 0.0f && Support.River <= 0.0f)
				{
					++PropSupportRejected;
					continue;
				}
				const float PForest = (GPropDensities[0] / TotalPropDensity) * Support.Forest;
				const float PSlope = (GPropDensities[1] / TotalPropDensity) * Support.Slope;
				const float PRiver = (GPropDensities[2] / TotalPropDensity) * Support.River;
				const float Roll = PropRng.FRand();
				int32 Biome = INDEX_NONE;
				if (Roll < PForest)
				{
					Biome = 0;
				}
				else if (Roll < PForest + PSlope)
				{
					Biome = 1;
				}
				else if (Roll < PForest + PSlope + PRiver)
				{
					Biome = 2;
				}
				if (Biome == INDEX_NONE)
				{
					++PropSupportRejected;
					continue;
				}
				const int32 Bucket = PickPropBucket(Biome, PropRng);
				if (Bucket == INDEX_NONE)
				{
					continue;
				}
				const FBucketDef& Def = GBucketDefs[Bucket];
				// a >4 m stone is a landmark, not scatter: one per chunk and a global cap, so
				// it can never wall off a valley or a path
				if (Def.PropTargetCm > 400.0f)
				{
					if (LargeInChunk >= 1 || PropLargePlaced >= MaxLargeBoulders)
					{
						continue;
					}
					++LargeInChunk;
					++PropLargePlaced;
				}
				const FVector2D Position2D(Position.X, Position.Y);
				if (!Def.bStone)
				{
					// roots / moss patches keep the E5/E6 single-instance rule
					EmitPropInstance(Bucket, Biome, Position2D, 1.0f, PropRng);
					continue;
				}

				// ---- E7 stone: one single, or a 4-8 piece cluster ----
				// Both are paid for from the chunk's stone piece budget, so "30 % of the stones
				// are clustered" and "stone density is 30 % lower" hold at the same time.
				if (StoneDebt > 0)
				{
					// pay back the extra pieces the previous cluster added
					--StoneDebt;
					continue;
				}
				ClusterCredit += RockClusterGateShare;
				const int32 ClusterRoom = MaxPropInstances - PropPlaced;
				if (ClusterCredit >= 1.0f && ClusterRoom >= RockClusterMinPieces)
				{
					// Clusters are biased to steep ground and river banks: a candidate on the
					// flat forest floor passes the roll rarely, one on a 35 deg bank or a
					// shoreline almost always. A rejected candidate keeps its credit, so the
					// 30 % piece share still comes out over the rebuild.
					// Z4: 石块簇的"不均匀"来自一张 26 m 的噪声场（0.15..1.85，均值 1.0）：
					// 有的地段一块石头都没有，有的地段四散成大石堆，而不是每 chunk 均匀铺开。
					const float StoneField = Z4StoneClumpFactor(Position.X, Position.Y);
					const float Bias = FMath::Clamp(
					    (0.35f + 1.10f * Support.Slope + 0.85f * Support.River) * StoneField,
					    0.15f, 1.6f);
					if (PropRng.FRand() < Bias / 1.6f)
					{
						int32 Pieces = PropRng.RandRange(RockClusterMinPieces, RockClusterMaxPieces);
						Pieces = FMath::Min(Pieces, ClusterRoom);
						Pieces = FMath::Min(Pieces, MaxPropInstances - PropPlaced);
						// E7: the 30 % share is enforced against ALL stone pieces placed in this
						// rebuild, not against a per-chunk integer (0.30 x 8 pieces rounds to 2,
						// which cannot hold a 4-piece cluster, and that is what kept the measured
						// share at 0.21-0.26 instead of 0.30).
						const float ClusterAllowance =
						    RockClusterPieceShare *
						    static_cast<float>(PropRockPieces + Pieces);
						if (Pieces >= RockClusterMinPieces &&
						    static_cast<float>(PropClusterPieces + Pieces) <=
						        ClusterAllowance + 0.5f)
						{
							int32 Emitted = 0;
							if (EmitPropInstance(Bucket, Biome, Position2D, 1.0f, PropRng))
							{
								++Emitted;
								// shards: inside 5 m, smaller, 40 % of them fall back to the
								// family's rubble bucket so a cluster is not six clones
								for (int32 Piece = 1; Piece < Pieces; ++Piece)
								{
									const float Ang = PropRng.FRandRange(0.0f, 2.0f * PI);
									const float Radius = 60.0f + FMath::Sqrt(PropRng.FRand()) *
									                                (RockClusterRadiusCm - 60.0f);
									const FVector2D ShardPos(Position2D.X + FMath::Cos(Ang) * Radius,
									                         Position2D.Y + FMath::Sin(Ang) * Radius);
									int32 ShardBucket = Bucket;
									if (PropRng.FRand() < 0.40f)
									{
										const int32 Rubble = PickStoneShardBucket(Biome);
										if (Rubble != INDEX_NONE)
										{
											ShardBucket = Rubble;
										}
									}
									if (EmitPropInstance(ShardBucket, Biome, ShardPos,
									                     PropRng.FRandRange(0.42f, 0.82f), PropRng))
									{
										++Emitted;
									}
								}
							}
							StoneDebt += Emitted - 1;
							PropRockPieces += Emitted;
							PropClusterPieces += Emitted;
							++PropClusterCount;
							ClusterCredit -= static_cast<float>(Emitted);
							if (Emitted > 0)
							{
								continue;
							}
						}
					}
				}
				if (EmitPropInstance(Bucket, Biome, Position2D, 1.0f, PropRng))
				{
					++PropRockPieces;
					++PropSingles;
				}
				continue;
			}
			if (PropPlaced >= MaxPropInstances)
			{
				break;
			}
		}
		if (PropPlaced >= MaxPropInstances)
		{
			break;
		}
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E5PROPS] placement: radius=%.0f m candidates=%d placed=%d (forest %d / slope "
	            "%d / river %d) supportRejected=%d largeBoulders=%d cap=%d"),
	       PropRadiusCm / 100.0f, PropCandidates, PropPlaced, PropPlacedByBiome[0],
	       PropPlacedByBiome[1], PropPlacedByBiome[2], PropSupportRejected, PropLargePlaced,
	       MaxPropInstances);
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E7PROPS] stones: pieces=%d singles=%d clusters=%d clusterPieces=%d "
	            "clusteredShare=%.2f (target %.2f) sink=%.2f-%.2f x own height"),
	       PropRockPieces, PropSingles, PropClusterCount, PropClusterPieces,
	       PropRockPieces > 0 ? static_cast<float>(PropClusterPieces) / PropRockPieces : 0.0f,
	       RockClusterPieceShare, RockSinkMinFraction, RockSinkMaxFraction);

	// -------------------------------------------------------------------------
	// E9: Megaplant trees
	//
	// Replaces the old CC0 tree layer outright. Every tree in the world is generated here, from
	// the terrain's own biome weights, and drawn in exactly one of two ways:
	//   * the 60 NEAREST inside 180 m: a real skeletal mesh component, forced to its LAST
	//     skeletal LOD (flat + cheap). These are the only 3-D trees in the world.
	//   * everything else: one flat impostor quad (billboard) in the Trees HISM.
	// W4: every tree is a REAL static mesh in one of the four species HISM buckets. No cards,
	// no skeletal hero band. Removed trees (64 m chunk sidecar) are skipped here, so a tree that
	// was cut down stays gone across a rebuild / reload.
	// -------------------------------------------------------------------------
	int32 MegaTreeCandidates = 0;
	int32 MegaTreePlaced = 0;
	int32 MegaTreeSkippedRemoved = 0;
	int32 MegaTreeSpeciesSeen[GMegaTreeSpeciesCount] = {};
	const int32 TreeChunkRadius = FMath::CeilToInt(MegaTreeFarEdgeCm / ChunkSizeCm) + 1;
	for (int32 Cy = LastChunk.Y - TreeChunkRadius; bLegacy == false && Cy <= LastChunk.Y + TreeChunkRadius; ++Cy)
	{
		for (int32 Cx = LastChunk.X - TreeChunkRadius; Cx <= LastChunk.X + TreeChunkRadius; ++Cx)
		{
			const FVector ChunkCenter((Cx + 0.5f) * ChunkSizeCm, (Cy + 0.5f) * ChunkSizeCm, 0.0f);
			const float ChunkDistance = static_cast<float>(FVector::Dist2D(ChunkCenter, CameraPlanar));
			if (ChunkDistance > MegaTreeFarEdgeCm + ChunkSizeCm * 0.75f)
			{
				continue;
			}
			FRandomStream TreeRng(static_cast<int32>(HashChunk(Seed, Cx, Cy, 0x54524545))); // 'TREE'
			const float BandDensity = MegaTreeDensityPer100m2(ChunkDistance);
			const float Expected = BandDensity * DensityScale *
			                       (ChunkSizeCm * ChunkSizeCm / 1000000.0f);
			int32 Count = FMath::FloorToInt(Expected);
			if (TreeRng.FRand() < (Expected - Count))
			{
				++Count;
			}
			// C2: 每 chunk 树数上限（林区 chunk 的 Expected 可以到 6–13 棵）。
			Count = FMath::Min(Count, MegaTreeMaxPerChunk);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				++MegaTreeCandidates;
				const FVector Position((Cx * ChunkSizeCm) + TreeRng.FRand() * ChunkSizeCm,
				                       (Cy * ChunkSizeCm) + TreeRng.FRand() * ChunkSizeCm, 0.0f);
				const int32 TileX = FMath::FloorToInt(Position.X / 100.0f);
				const int32 TileY = FMath::FloorToInt(Position.Y / 100.0f);
				std::array<uint8, 7> Weights{};
				if (!SampleBiome(TileX, TileY, Weights))
				{
					continue;
				}
				const float ForestW = Weights[1] / 255.0f;
				const float PlainsW = Weights[0] / 255.0f;
				const float AlpineW = Weights[5] / 255.0f;
				// Z4: 树成丛 —— 60 m clump 场（+16 m 碎边）给出"林区 / 林窗"，群系权重决定这块林区
				// 是不是真长树：森林 1.0、平原 0.55、高山 0.25。smoothstep 让丛林边缘稀疏、中间密，
				// 林窗（Clump 低处）整片留给草甸 —— 这就是「树丛 + 林窗」，不是均匀撒树。
				const float Clump = Z4TreeClump01(Position.X, Position.Y);
				const float Stand = FMath::SmoothStep(0.26f, 0.62f, Clump);
				const float Participation = FMath::Clamp(
				    (ForestW * 1.0f + PlainsW * 0.55f + AlpineW * 0.25f) * Stand * 1.15f, 0.0f, 1.0f);
				// a threshold, not a probability: a 3 % forest speck in the desert must not grow
				// a lone 26 m spruce in the sand
				if (Participation < 0.06f)
				{
					continue;
				}
				if (TreeRng.FRand() > Participation)
				{
					continue;
				}
				// Z4: 陡坡不种树（>35° = 70 cm/格，和草的减密阈值同一个数）
				if (Terrain.SampleTile(TileX, TileY).SlopeCmPerTile > 70)
				{
					continue;
				}
				// Z4: 45 m 的"小林班"混进物种哈希 —— 同一丛树里树种偏一致，林班之间才换树种，
				// 否则两种树逐棵交替，远看还是一片噪点。
				const uint32 CopseHash = HashCombine(
				    static_cast<uint32>(FMath::FloorToInt(Position.X / 4500.0f) * 73856093),
				    static_cast<uint32>(FMath::FloorToInt(Position.Y / 4500.0f) * 19349663));
				const uint32 SpeciesHash = HashCombine(
				    HashCombine(HashCombine(static_cast<uint32>(TileX), static_cast<uint32>(TileY)),
				                static_cast<uint32>(Index) * 2654435761u + 0x4D454741u),
				    CopseHash);
				const int32 Species = PickMegaTreeSpecies(SpeciesHash, PlainsW > ForestW);
				if (Species == INDEX_NONE)
				{
					continue;
				}
				++MegaTreeSpeciesSeen[Species];
				float Ground = static_cast<float>(SampleGround(TileX, TileY));
				float RenderedZ = 0.0f;
				if (Rendered.Sample(Position.X, Position.Y, RenderedZ))
				{
					Ground = RenderedZ;
				}
				const float Distance = static_cast<float>(FVector::Dist2D(Position, CameraPlanar));
				const FMegaTreeSpecies& Def = GMegaTreeSpecies[Species];
				const int32 TreeBucket = BucketFor(EVegLayer::Trees, 0, Species);
				if (TreeBucket == INDEX_NONE)
				{
					continue;
				}
				// W4 deletion sidecar: 64 m chunk, loaded on demand. Skip a position that was
				// already cut in this world seed. Tolerance 60 cm on X/Y (see IsTreeRemoved).
				const FIntPoint TreeChunk(
				    FMath::FloorToInt(static_cast<float>(Position.X) /
				                      AFactoryVegetationScatter::TreeChunkSizeCm),
				    FMath::FloorToInt(static_cast<float>(Position.Y) /
				                      AFactoryVegetationScatter::TreeChunkSizeCm));
				Scatter->EnsureRemovalChunkLoaded(TreeChunk);
				if (Scatter->IsTreeRemoved(TreeChunk, FVector(Position.X, Position.Y, Ground)))
				{
					++MegaTreeSkippedRemoved;
					continue;
				}
				const float Jitter = TreeRng.FRandRange(0.85f, 1.15f) * GMegaTreeScaleMul;
				FVegScatterInstance Tree;
				Tree.Bucket = TreeBucket;
				Tree.Rotation = FQuat(FRotator(0.0f, TreeRng.FRandRange(0.0f, 360.0f), 0.0f));
				Tree.Scale = FVector(Jitter, Jitter, Jitter);   // R7: includes the 1.32x tree scale
				// The FBX/Megaplant pivot is at the ground (bbox min Z ≈ 0), so the instance
				// goes exactly on the sampled terrain height.
				Tree.Location = FVector(Position.X, Position.Y, Ground);
				Instances.Add(Tree);
				++MegaTreePlaced;
			}
			if (MegaTreePlaced >= MaxInstances)
			{
				break;
			}
		}
		if (MegaTreePlaced >= MaxInstances)
		{
			break;
		}
	}
	// W4: hide the old skeletal-tree pool (kept for A/B, never used by the release path).
	Scatter->ApplyMegaTrees(TArray<FMegaTreeRequest>());
	Scatter->MegaTreeSkeletals = 0;
	Scatter->MegaTreeCards = MegaTreePlaced;
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[W4TREES] candidates=%d placed=%d skippedRemoved=%d far=%.0f m cull=%.0f m "
	            "cap/chunk=%d graph=/Game/PCG/PCG_Trees species=%d/%d used"),
	       MegaTreeCandidates, MegaTreePlaced, MegaTreeSkippedRemoved,
	       MegaTreeFarEdgeCm / 100.0f, MegaTreeFarEdgeCm / 100.0f, MegaTreeMaxPerChunk,
	       [&MegaTreeSpeciesSeen]()
	       {
		       int32 Used = 0;
		       for (int32 Count : MegaTreeSpeciesSeen)
		       {
			       Used += Count > 0 ? 1 : 0;
		       }
		       return Used;
	       }(),
	       GMegaTreeSpeciesCount);
	for (int32 Index = 0; Index < GMegaTreeSpeciesCount; ++Index)
	{
		UE_LOG(LogWorldVeg, Display, TEXT("[W4TREES]   %s: %d trees (%s)"), GMegaTreeSpecies[Index].Key,
		       MegaTreeSpeciesSeen[Index], GMegaTreeSpecies[Index].MeshPath);
	}

	// -------------------------------------------------------------------------
	// W1 / W2 / W8: the GEOMETRY GRASS and FLOWER passes no longer run in this function.
	//
	// W2VEGLOAD（甲方「加载的时候还很卡 / 不是动态加载」）: they used to scatter the whole 5x5 chunk
	// window right here, so every 64 m boundary crossing rebuilt 25 chunks of grass + flowers in
	// one frame. They are the streamed queue now - QueueVegWindow() + PumpVegChunkQueue(), right
	// after this function: the chunk the player stands in is built in the frame Rebuild() runs,
	// the ring follows at most world.w1.vegchunks chunks / world.w1.vegbudget ms per frame.
	//
	// Same RNG streams ('G2GR' / 'FLWR'), same candidate grid, same biome density field, same
	// acceptance maths and the same art-directed heights, so a chunk's layout is identical to
	// the single-frame version - it is only spread over frames instead of one hitch.
	// -------------------------------------------------------------------------

	// -------------------------------------------------------------------------
	// turn 15: far-field mountain models (downloaded Iceland pack).
	// One instance per 2 km cell of a 5x5 grid around the camera; the grid is rebuilt only
	// when the camera crosses a cell, so it costs nothing per chunk rebuild.
	if (false && !bLegacy && Scatter->GetMountainBuckets().Num() > 0)   // turn 33: mesh mountains off (see-through artefacts); the terrain peaks are the mountains
	{
		const FIntPoint MountainCell(FMath::FloorToInt(CameraPlanar.X / 200000.0f),
		                             FMath::FloorToInt(CameraPlanar.Y / 200000.0f));
		if (MountainCell != Scatter->GetLastMountainCell())
		{
			Scatter->GetLastMountainCell() = MountainCell;
			for (UHierarchicalInstancedStaticMeshComponent* MountainBucket : Scatter->GetMountainBuckets())
			{
				if (MountainBucket != nullptr)
				{
					MountainBucket->ClearInstances();
				}
			}
			int32 MountainsPlaced = 0;
			for (int32 CellY = -2; CellY <= 2; ++CellY)
			{
				for (int32 CellX = -2; CellX <= 2; ++CellX)
				{
					const int32 GridX = MountainCell.X + CellX;
					const int32 GridY = MountainCell.Y + CellY;
					FRandomStream MountainRng(static_cast<int32>(HashChunk(Seed, GridX, GridY, 0x4D544E52))); // 'MTNR'
					const double WorldX = (GridX + 0.5) * 200000.0;
					const double WorldY = (GridY + 0.5) * 200000.0;
					const int32 TileX = FMath::FloorToInt(WorldX / 100.0);
					const int32 TileY = FMath::FloorToInt(WorldY / 100.0);
					std::array<uint8, 7> MountainWeights{};
					if (!SampleBiome(TileX, TileY, MountainWeights))
					{
						continue;
					}
					// mountains prefer the alpine / high provinces but a few appear everywhere
					const float AlpineW = MountainWeights[static_cast<int32>(World::WorldGen::Biome::Alpine)] / 255.0f;
					const float PlaceChance = FMath::Clamp(0.25f + AlpineW * 1.5f, 0.0f, 0.95f);
					if (MountainRng.FRand() > PlaceChance)
					{
						continue;
					}
					const int32 BucketIndex = MountainRng.RandRange(0, Scatter->GetMountainBuckets().Num() - 1);
					if (Scatter->GetMountainBuckets()[BucketIndex] == nullptr)
					{
						continue;
					}
					const float GroundZ = static_cast<float>(SampleGround(TileX, TileY));
					const float MountainScale = MountainRng.FRandRange(0.45f, 0.85f);
					const FRotator MountainRot(0.0f, MountainRng.FRandRange(0.0f, 360.0f), 0.0f);
					// pivot sits at the mesh centre: sink by half the scaled height so the base meets the ground
					const float MountainBaseZ = Scatter->GetMountainBottomCm().IsValidIndex(BucketIndex)
					                                   ? Scatter->GetMountainBottomCm()[BucketIndex] * MountainScale
					                                   : 0.0f;
					const FTransform MountainTransform(MountainRot, FVector(WorldX, WorldY, GroundZ - MountainBaseZ),
					                                     FVector(MountainScale));
					Scatter->GetMountainBuckets()[BucketIndex]->AddInstance(MountainTransform, /*bWorldSpace=*/true);
					++MountainsPlaced;
				}
			}
			UE_LOG(LogWorldVeg, Display,
			       TEXT("[W9MTN] mountains placed=%d cell=(%d,%d) buckets=%d (2 km grid, 10 km ring)"),
			       MountainsPlaced, MountainCell.X, MountainCell.Y, Scatter->GetMountainBuckets().Num());
		}
	}

	// -------------------------------------------------------------------------
	// E9 ground cover (user "地表太光秃"): wide, low cards that lie over the bare ground in the
	// 0-25 m ring, where the player actually looks at the terrain material between grass clumps.
	// Same determinism as everything else: hash of (seed, chunk, index).
	//
	// W1 (user "草怎么这么平"): the 0.9-1.4 m mats read as a FLAT TILED COLOUR PATCH, not as
	// cover, for two reasons and both are fixed here:
	//   * 115-130 cm wide at 42 % height is a rug that the camera looks straight down onto ->
	//     now 0.50-0.80 m, i.e. closer to the grass cards than to the ground;
	//   * every instance was tilted into the surface, so there was no vertical element at all
	//     -> 60 % of the instances now STAND UP (vertical card, bottom just under the surface)
	//     and only the remaining 40 % still lie flat and hug the slope.
	// The band is 0-18 m (was 0-25 m) and the density is 14/100 m^2 (was 9), so the ring the
	// player stands in is covered at the same cost while the far half of the old band - where a
	// 1 m card is 4-8 pixels tall - is dropped.
	// -------------------------------------------------------------------------
	constexpr float GroundCoverRadiusCm = 1800.0f;
	constexpr float GroundCoverUprightShare = 0.60f;
	const int32 CoverChunkRadius = FMath::CeilToInt(GroundCoverRadiusCm / ChunkSizeCm) + 1;
	int32 GroundCoverPlaced = 0;
	for (int32 Cy = LastChunk.Y - CoverChunkRadius;
	     bLegacy == false && GrassCardsEnabled() == true && Cy <= LastChunk.Y + CoverChunkRadius; ++Cy)
	{
		for (int32 Cx = LastChunk.X - CoverChunkRadius; Cx <= LastChunk.X + CoverChunkRadius; ++Cx)
		{
			const FVector ChunkCenter((Cx + 0.5f) * ChunkSizeCm, (Cy + 0.5f) * ChunkSizeCm, 0.0f);
			if (FVector::Dist2D(ChunkCenter, CameraPlanar) > GroundCoverRadiusCm + ChunkSizeCm * 0.75f)
			{
				continue;
			}
			FRandomStream CoverRng(static_cast<int32>(HashChunk(Seed, Cx, Cy, 0x434F5645))); // 'COVE'
			const float Expected = GLayerDensity[static_cast<int32>(EVegLayer::GroundCover)] *
			                       DensityScale * (ChunkSizeCm * ChunkSizeCm / 1000000.0f);
			int32 Count = FMath::FloorToInt(Expected);
			if (CoverRng.FRand() < (Expected - Count))
			{
				++Count;
			}
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const FVector Position((Cx * ChunkSizeCm) + CoverRng.FRand() * ChunkSizeCm,
				                       (Cy * ChunkSizeCm) + CoverRng.FRand() * ChunkSizeCm, 0.0f);
				if (FVector::Dist2D(Position, CameraPlanar) > GroundCoverRadiusCm)
				{
					continue;
				}
				// E9: never inside the player's lap. A 1.2 m mat placed 60 cm from the eye fills
				// the whole frame (the first rocks shot was shot THROUGH a leaf because of it).
				if (FVector::Dist2D(Position, CameraPlanar) < 250.0f)
				{
					continue;
				}
				const int32 TileX = FMath::FloorToInt(Position.X / 100.0f);
				const int32 TileY = FMath::FloorToInt(Position.Y / 100.0f);
				std::array<uint8, 7> Weights{};
				if (!SampleBiome(TileX, TileY, Weights))
				{
					continue;
				}
				const float WaterW = (Weights[4] + Weights[6]) / 255.0f;
				if (WaterW > 0.35f)
				{
					continue;
				}
				float Ground = static_cast<float>(SampleGround(TileX, TileY));
				float RenderedZ = 0.0f;
				if (Rendered.Sample(Position.X, Position.Y, RenderedZ))
				{
					Ground = RenderedZ;
				}
				const int32 Ordinal = (CoverRng.RandRange(0, 1));
				const int32 Bucket = BucketFor(EVegLayer::GroundCover, 0, Ordinal);
				if (Bucket == INDEX_NONE)
				{
					continue;
				}
				const FBucketDef& Def = GBucketDefs[Bucket];
				// W1: art-directed world height 0.50-0.80 m for every mat, whatever the source
				// card's own size is (the two buckets are 90 and 70 cm tall).
				const float TargetCm = CoverRng.FRandRange(50.0f, 80.0f);
				const float Scale = TargetCm / FMath::Max(Def.HeightCm, 1.0f);
				FVegScatterInstance Cover;
				Cover.Bucket = Bucket;
				// W1: 60 % stand up, 40 % still lie back into the terrain. A standing card is
				// what gives the mat a vertical silhouette from eye height; the lying ones keep
				// the "cover" look and hide the seam on slopes.
				const bool bUpright = CoverRng.FRand() < GroundCoverUprightShare;
				// lie slighty back towards the terrain so the mat hugs the ground instead of
				// standing up like a billboard; yaw stays random so the seam never repeats
				const float Hx = static_cast<float>(
				    Terrain.SampleHeightCm(TileX + 1, TileY) - Terrain.SampleHeightCm(TileX - 1, TileY));
				const float Hy = static_cast<float>(
				    Terrain.SampleHeightCm(TileX, TileY + 1) - Terrain.SampleHeightCm(TileX, TileY - 1));
				const FVector N = FVector(-Hx, -Hy, 200.0f).GetSafeNormal();
				const float TiltDeg = FMath::RadiansToDegrees(
				    FMath::Acos(FMath::Clamp(static_cast<float>(N.Z), 0.0f, 1.0f)));
				FQuat Tilt = FQuat::FindBetweenNormals(FVector::UpVector, N);
				if (TiltDeg > 18.0f)
				{
					Tilt = FQuat::Slerp(FQuat::Identity, Tilt, 18.0f / FMath::Max(TiltDeg, 1.0e-3f));
				}
				Cover.Rotation = Tilt * CardQuat(CoverRng.FRandRange(0.0f, 360.0f));
				Cover.Scale = FVector(Scale, Scale, Scale);
				if (bUpright)
				{
					// W1: a standing mat - vertical card, random yaw, a +/-8 deg lean so a
					// field of them does not look like a fence, centre at 45 % of its height
					// so the bottom edge is just under the surface.
					const FQuat Lean = FQuat(FVector::ForwardVector,
					                         FMath::DegreesToRadians(CoverRng.FRandRange(-8.0f, 8.0f)));
					Cover.Rotation =
					    Lean * CardQuat(CoverRng.FRandRange(0.0f, 360.0f));
					Cover.Location = FVector(Position.X, Position.Y,
					                         Ground + TargetCm * 0.45f);
				}
				else
				{
					// 42 % of the height above the ground: the bottom 8 % is buried, which is
					// what makes a mat read as ground cover instead of a floating card
					Cover.Location = FVector(Position.X, Position.Y,
					                         Ground + TargetCm * 0.42f);
				}
				Instances.Add(Cover);
				++GroundCoverPlaced;
			}
		}
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E9GROUND] ground cover placed=%d within %.0f m (density %.1f /100 m^2)"),
	       GroundCoverPlaced, GroundCoverRadiusCm / 100.0f,
	       GLayerDensity[static_cast<int32>(EVegLayer::GroundCover)]);

	const double TRbGen = FPlatformTime::Seconds();
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[W2VEG] biome cache: hits=%lld misses=%lld entries=%d seed=%u"),
	       GBiomeCacheHits, GBiomeCacheMisses, GBiomeTileCache.Num(), GBiomeCacheSeed);
	Instances.Append(ImpostorInstances);
	Scatter->ApplyInstances(Instances);
	const double TRbApply = FPlatformTime::Seconds();
	// W2VEGLOAD: the near band (geometry grass + flowers) is streamed now, not built here.
	// ApplyInstances() above just cleared every bucket, so the chunks that left the window are
	// already gone (immediate, and cheap); QueueVegWindow() only replans the queue for the new
	// window and the pump fills it within world.w1.vegchunks / world.w1.vegbudget per frame.
	QueueVegWindow(LastChunk);
	const double TRbQueue = FPlatformTime::Seconds();
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E2bVEG] rebuild split: gen=%.1f apply=%.1f queue=%.1f total=%.1f ms"),
	       (TRbGen - Start) * 1000.0, (TRbApply - TRbGen) * 1000.0,
	       (TRbQueue - TRbApply) * 1000.0, (TRbQueue - Start) * 1000.0);
	LastRebuildSeconds = FPlatformTime::Seconds() - Start;
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E2bVEG] rebuild #%d at (%.0f,%.0f) chunk=(%d,%d): %d instances (impostors %d, "
	            "farthest %.0f m) in %.1f ms densityScale=%.2f capped=%d"),
	       RebuildCount, Camera.X, Camera.Y, LastChunk.X, LastChunk.Y, Instances.Num(),
	       ImpostorInstances.Num(), LastImpostorDistanceCm / 100.0f,
	       LastRebuildSeconds * 1000.0, DensityScale, Instances.Num() >= MaxInstances ? 1 : 0);
	Scatter->LogStats(TEXT("rebuild"));
	if (bApplyGround && RebuildCount == 1)
	{
		ApplyGroundMaterial(World, bGroundMacro);
	}

}
// ---------------------------------------------------------------------------
// W2VEGLOAD: incremental, budgeted near-vegetation streaming
//
// The two window loops that used to sit in Rebuild() (geometry grass 'G2GR', flowers 'FLWR')
// were already per-chunk by construction: every chunk seeds its own FRandomStream from
// HashChunk(Seed, chunkX, chunkY, tag) and never reads a neighbour's state, so a chunk can be
// built in any frame, in any order, and still land on the exact same blades. What was missing
// was the queue: this block adds it - a chunk list drained within a per-frame budget and
// appended straight into the NearGeometry HISM buckets, instead of one Instances array and one
// ApplyInstances() for the whole window on the frame the player crossed a chunk boundary.
// ---------------------------------------------------------------------------
namespace
{
/**
 * W2VEGLOAD: append one streamed instance to its near-geometry HISM bucket (world space).
 *
 * Same transform contract ApplyInstances() uses for that layer: the bucket's own normalisation
 * (art-directed target height / mesh height) times the instance's jitter, and the same C2
 * suppression (building footprint / cleared rectangle) - a streamed append must not be a way
 * around either. Returns false when the instance was suppressed or the bucket is unusable.
 */
bool AddStreamedNearInstance(AFactoryVegetationScatter& Scatter, const FVegScatterInstance& Instance)
{
	const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	    Scatter.GetBuckets();
	if (!Buckets.IsValidIndex(Instance.Bucket) || Buckets[Instance.Bucket] == nullptr)
	{
		return false;
	}
	const FBucketDef& Def = GBucketDefs[Instance.Bucket];
	if (Def.Layer != EVegLayer::NearGeometry)
	{
		return false;
	}
	// C2: 建筑脚下 / 被压平的矩形里不种回来（和 ApplyInstances 同一条规则）。
	if (Scatter.IsTileOccupiedByBuilding(FMath::FloorToInt(Instance.Location.X / 100.0f),
	                                    FMath::FloorToInt(Instance.Location.Y / 100.0f)) ||
	    Scatter.IsInsideClearedRect(Instance.Location.X, Instance.Location.Y))
	{
		++Scatter.SuppressedInstances;
		return false;
	}
	UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Instance.Bucket];
	// ApplyInstances() assigns the bucket's mesh; a null here means the row was filtered by
	// world.w1.styleonly or the asset is not cooked, so there is nothing to append to.
	const UStaticMesh* Mesh = Bucket->GetStaticMesh();
	if (Mesh == nullptr)
	{
		return false;
	}
	const FBox Box = Mesh->GetBoundingBox();
	const float MeshHeight = FMath::Max(static_cast<float>(Box.Max.Z - Box.Min.Z), 1.0f);
	const bool bFlower = Def.Card >= GGeoGrassCount;
	const float TargetCm =
	    bFlower ? GFlowerTargetCm[FMath::Clamp(Def.Card - GGeoGrassCount, 0, GFlowerCount - 1)]
	            : GGeoGrassTargetCm[FMath::Clamp(Def.Card, 0, GGeoGrassCount - 1)];
	const float Norm = TargetCm / MeshHeight;
	const FTransform Transform(Instance.Rotation, Instance.Location,
	                           Instance.Scale * FVector(Norm, Norm, Norm));
	if (Bucket->AddInstance(Transform, /*bWorldSpace=*/true) == INDEX_NONE)
	{
		return false;
	}
	++Scatter.InstanceCount;
	++Scatter.LayerCounts[static_cast<int32>(EVegLayer::NearGeometry)];
	return true;
}


/**
 * W2VEGSLICE: start the incremental job for ONE 64 m chunk.
 *
 * This is the per-chunk-once half of the old BuildVegChunk(): the band + one chunk margin test,
 * the candidate grid of both layers and the two deterministic RNG streams. The streams are
 * seeded HERE, once per chunk, and they belong to the job - a slice never re-seeds and never
 * re-derives a candidate, so resuming at any candidate index continues the exact same sequence.
 * Chunk tags are unchanged: 'G2GR' for grass, 'FLWR' for flowers.
 */
void BeginVegChunkJob(FVegChunkJob& Job, const FIntPoint& Chunk, const FVector& CameraPlanar,
					  int32 Seed)
{
	Job.Reset();
	const int32 Cx = Chunk.X;
	const int32 Cy = Chunk.Y;
	const FVector ChunkCenter((Cx + 0.5f) * ChunkSizeCm, (Cy + 0.5f) * ChunkSizeCm, 0.0f);
	if (FVector::Dist2D(ChunkCenter, CameraPlanar) > GGeoGrassMidBandCm + ChunkSizeCm)
	{
		return;   // outside the band + one chunk margin: the old loops skipped this chunk too
	}

	// ---- geometry grass (the 'G2GR' stream) ----
	const float MaxNearDensity = FMath::Max(GGeoGrassNearHumid * GrassDensityMul(), 1.0f);
	const float CandidateDensity = MaxNearDensity * GeoGrassOverdraw;
	Job.GrassGridSide = FMath::Max(
		1, FMath::CeilToInt(FMath::Sqrt(CandidateDensity * (ChunkSizeCm * ChunkSizeCm / 1000000.0f))));
	Job.GrassCount = Job.GrassGridSide * Job.GrassGridSide;
	Job.GrassCellCm = ChunkSizeCm / static_cast<float>(Job.GrassGridSide);
	Job.GrassCandidateDensity = CandidateDensity;
	Job.GrassRngSeed = static_cast<int32>(HashChunk(Seed, Cx, Cy, 0x47324752));   // 'G2GR'

	// ---- flowers (the 'FLWR' stream) ----
	const float MaxFlowerDensity = FMath::Max(GFlowerNearHumid * FlowerDensityMul(), 1.0f);
	// Z4: flowers need a denser candidate lattice than grass. A 3-15 m clump wants roughly one
	// flower per m2 inside it, and the clump mask throws ~80 % of the lattice away as gaps; with
	// the grass 0.7 the cluster interiors stayed at "one flower every 2 m", which is exactly the
	// even salt-and-pepper the brief rules out. Cost is unchanged (candidates, not instances).
	constexpr float Z4FlowerCandidateOverdraw = 1.8f;
	const float FlowerCandidateDensity = MaxFlowerDensity * Z4FlowerCandidateOverdraw;
	Job.FlowerGridSide = FMath::Max(
		1, FMath::CeilToInt(FMath::Sqrt(FlowerCandidateDensity * (ChunkSizeCm * ChunkSizeCm / 1000000.0f))));
	Job.FlowerCount = Job.FlowerGridSide * Job.FlowerGridSide;
	Job.FlowerCellCm = ChunkSizeCm / static_cast<float>(Job.FlowerGridSide);
	Job.FlowerCandidateDensity = FlowerCandidateDensity;
	Job.FlowerRngSeed = static_cast<int32>(HashChunk(Seed, Cx, Cy, 0x464C5752));   // 'FLWR'

	Job.Chunk = Chunk;
	Job.CameraPlanar = CameraPlanar;
	Job.CandidateIndex = 0;
	Job.CandidatesDone = 0;
	Job.bFlowerPhase = false;
	Job.Slices = 0;
	Job.StartSeconds = FPlatformTime::Seconds();
	Job.bActive = true;
}

/**
 * W2VEGSLICE: the live RNG streams of ONE slice. Constructed from the job's saved seeds and
 * written back in the destructor, so every early return of the slice keeps the stream state
 * (Initialize(seed) / GetCurrentSeed() are an exact round-trip of the uint32 Seed).
 */
struct FVegJobRngScope
{
	explicit FVegJobRngScope(FVegChunkJob& InJob)
		: Job(InJob)
		, Grass(InJob.GrassRngSeed)
		, Flower(InJob.FlowerRngSeed)
	{
	}

	~FVegJobRngScope()
	{
		Job.GrassRngSeed = Grass.GetCurrentSeed();
		Job.FlowerRngSeed = Flower.GetCurrentSeed();
	}

	FVegChunkJob& Job;
	FRandomStream Grass;
	FRandomStream Flower;
};

/**
 * W2VEGSLICE: advance the active job by at most MaxCandidates placement attempts.
 *
 * The candidate order, the RNG draw order and the per-candidate maths are the ones the old
 * single-pass BuildVegChunk() ran, verbatim. The loop only stops between two candidates and
 * resumes from Job.CandidateIndex with the streams untouched, so where a slice boundary falls
 * cannot change a single draw. Returns true when the job has no candidate left (all processed,
 * or the instance cap stopped it); the caller then commits Job.Pending.
 *
 * PrevInstanceCount is the bucket count of the batch before this job (nothing of this job is in
 * a bucket yet), so the cap stop index depends only on the job's own progress.
 * Job.CameraPlanar is the one camera position the whole chunk tests against, so the band a
 * candidate falls in cannot drift between the slices of a moving frame.
 */
bool AdvanceVegChunkJob(FVegChunkJob& Job, int32 MaxCandidates,
						const FRenderedTerrainSampler& Rendered,
						const World::Game::FSimRuntime& Runtime,
						const World::WorldGen::TerrainGenerator& Terrain, int32 PrevInstanceCount,
						int32 InstanceCap, FW2VegStreamStats& Out)
{
	if (!Job.bActive)
	{
		return true;
	}
	++Job.Slices;
	// The streams live for exactly this slice; the destructor stores their state in the job.
	FVegJobRngScope Rng(Job);
	// 地面高度 / 群系权重：与 Rebuild() 里那两个 lambda 完全一致（同一份地形数据）。
	auto SampleGround = [&Runtime](int32 TileX, int32 TileY)
	{ return static_cast<float>(Runtime.GroundHeightCm(TileX, TileY)); };
	auto SampleBiome = [&Terrain](int32 TileX, int32 TileY, std::array<uint8, 7>& Weights) -> bool
	{
		const World::WorldGen::BiomeWeights Sampled = Terrain.SampleBiomeWeights(TileX, TileY);
		uint16 Sum = 0;
		for (int32 Index = 0; Index < 7; ++Index)
		{
			Weights[Index] = Sampled.Value[Index];
			Sum = static_cast<uint16>(Sum + Weights[Index]);
		}
		return Sum > 8;
	};
	// Z4: slope of this chunk on a 9x9 lattice (8 m spacing, one terrain sample per node, 81 in
	// total), read back bilinearly per candidate. This keeps "35 deg and steeper loses its grass"
	// nearly free: four height samples per candidate would cost more than the whole chunk.
	auto Z4SlopeAt = [&Terrain, &Job](float X, float Y) -> float
	{
		constexpr int32 Nodes = 9;
		constexpr float StepCm = 800.0f;
		const float OriginX = static_cast<float>(Job.Chunk.X) * ChunkSizeCm;
		const float OriginY = static_cast<float>(Job.Chunk.Y) * ChunkSizeCm;
		if (!Job.bZ4SlopeReady)
		{
			for (int32 Ny = 0; Ny < Nodes; ++Ny)
			{
				for (int32 Nx = 0; Nx < Nodes; ++Nx)
				{
					const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(
					    FMath::FloorToInt((OriginX + Nx * StepCm) / 100.0f),
					    FMath::FloorToInt((OriginY + Ny * StepCm) / 100.0f));
					Job.Z4SlopeCmPerTile[Ny * Nodes + Nx] =
					    static_cast<float>(Sample.SlopeCmPerTile);
				}
			}
			Job.bZ4SlopeReady = true;
		}
		const float FX = FMath::Clamp((X - OriginX) / StepCm, 0.0f, static_cast<float>(Nodes - 1));
		const float FY = FMath::Clamp((Y - OriginY) / StepCm, 0.0f, static_cast<float>(Nodes - 1));
		const int32 IX = FMath::Min(FMath::FloorToInt(FX), Nodes - 2);
		const int32 IY = FMath::Min(FMath::FloorToInt(FY), Nodes - 2);
		const float TX = FX - static_cast<float>(IX);
		const float TY = FY - static_cast<float>(IY);
		const float* Grid = Job.Z4SlopeCmPerTile;
		const float Top = FMath::Lerp(Grid[IY * Nodes + IX], Grid[IY * Nodes + IX + 1], TX);
		const float Bottom =
		    FMath::Lerp(Grid[(IY + 1) * Nodes + IX], Grid[(IY + 1) * Nodes + IX + 1], TX);
		return FMath::Lerp(Top, Bottom, TY);
	};
	const int32 Cx = Job.Chunk.X;
	const int32 Cy = Job.Chunk.Y;
	// One camera position for the whole chunk (see FVegChunkJob::CameraPlanar).
	const FVector CameraPlanar = Job.CameraPlanar;

	int32 Processed = 0;
	while (Processed < MaxCandidates)
	{
		if (!Job.bFlowerPhase)
		{
			if (Job.CandidateIndex >= Job.GrassCount)
			{
				// Grass pass drained: switch to the flower pass, whose candidate numbering starts
				// at 0 again - exactly what the old second loop did. Costs no candidate.
				Job.bFlowerPhase = true;
				Job.CandidateIndex = 0;
				continue;
			}
		}
		else if (Job.CandidateIndex >= Job.FlowerCount)
		{
			Job.bActive = false;
			return true;
		}
		// Instance cap: the old "break at the top of the iteration". This job's instances are not
		// in a bucket yet, so Pending is counted as an upper bound; the stop index still depends
		// only on the job's own progress, never on where a slice boundary landed.
		if (PrevInstanceCount + Job.Pending.Num() >= InstanceCap)
		{
			Job.bActive = false;
			return true;
		}
		const int32 Index = Job.CandidateIndex;
		if (!Job.bFlowerPhase)
		{
			// 1:1 原来草候选的那段；只有 continue 变成了 return（这一株没种）。
			[&]()
			{
				const FVector Position(
					(Cx * ChunkSizeCm) + (static_cast<float>(Index % Job.GrassGridSide) + Rng.Grass.FRandRange(-0.45f, 1.45f)) * Job.GrassCellCm,
					(Cy * ChunkSizeCm) + (static_cast<float>(Index / Job.GrassGridSide) + Rng.Grass.FRandRange(-0.45f, 1.45f)) * Job.GrassCellCm, 0.0f);
				const float Dist = static_cast<float>(FVector::Dist2D(Position, CameraPlanar));
				if (Dist > GGeoGrassMidBandCm)
				{
					return;
				}
				const int32 Band = Dist <= GGeoGrassNearBandCm ? 0 : 1;
				const int32 TileX = FMath::FloorToInt(Position.X / 100.0f);
				const int32 TileY = FMath::FloorToInt(Position.Y / 100.0f);
				std::array<uint8, 7> Weights{};
				if (!SampleBiome(TileX, TileY, Weights))
				{
					return;
				}
				// no grass in water / bare rock: Ocean 4 + Lake 6 weights
				if ((Weights[4] + Weights[6]) / 255.0f > 0.35f)
				{
					return;
				}
				const FGeoGrassDensity Density = GeoGrassDensityFor(Weights);
				// W4: 40-120 m 只保留 12 %，草量/三角与 W2 的 40 m 档基本持平。
				const float MidScale = Dist <= GGeoGrassMidFullBandCm ? 1.0f : GGeoGrassFarDensityScale;
				const float TargetDensity = Band == 0 ? Density.Near : Density.Mid * MidScale;
				// Z4: 草甸起伏（70 m 尺度）叠在已有的 12 m 斑块噪声上：前者是成片的密草地/稀草地，
				// 后者是草丛内部的疏密，两种尺度一起才不像"贴了一张噪声图"。
				const float Meadow = Z4GrassMeadowFactor(Position.X, Position.Y);
				// 接受率 = 该地块目标密度 / 候选密度（夹在 0-1，避免中带 > 近带时爆量）
				const float Patch = GeoGrassPatchFactor(Position.X, Position.Y);
				const float Accept =
				    FMath::Clamp(TargetDensity * Patch * Meadow / Job.GrassCandidateDensity, 0.0f, 1.0f);
				if (Rng.Grass.FRand() > Accept)
				{
					return;
				}
				// Z4: 坡度 >35°（70 cm/格）开始减草，45° 以上只剩 15 %：陡坡露土，而不是把草皮
				// 糊在山壁上。坡度取 8 m 网格双线性插值（每 chunk 81 次地形采样）。
				const float SlopeCmPerTile = Z4SlopeAt(Position.X, Position.Y);
				const float Steep = FMath::Clamp((SlopeCmPerTile - 70.0f) / 30.0f, 0.0f, 1.0f);
				if (Steep > 0.0f && Rng.Grass.FRand() < Steep * 0.85f)
				{
					return;
				}
				float Ground = SampleGround(TileX, TileY);
				float RenderedZ = 0.0f;
				if (Rendered.Sample(Position.X, Position.Y, RenderedZ))
				{
					Ground = RenderedZ;
				}
				// 物种选择：干旱带固定单物种（矮），湿润带按权重混播
				int32 SpeciesKey = INDEX_NONE;
				if (Density.bArid)
				{
					SpeciesKey = Band == 0 ? GGeoGrassAridNear : GGeoGrassAridMid;
					++Out.GrassArid;
				}
				else
				{
					float Roll = Rng.Grass.FRand();
					float Sum = 0.0f;
					int32 Local = 0;
					for (int32 S = 0; S < GGeoGrassBandCount[Band]; ++S)
					{
						Sum += GGeoGrassWeight[GGeoGrassBandFirst[Band] + S];
					}
					Roll *= FMath::Max(Sum, 1.0e-3f);
					for (int32 S = 0; S < GGeoGrassBandCount[Band]; ++S)
					{
						Roll -= GGeoGrassWeight[GGeoGrassBandFirst[Band] + S];
						if (Roll <= 0.0f)
						{
							Local = S;
							break;
						}
						Local = S;
					}
					SpeciesKey = GGeoGrassBandFirst[Band] + Local;
				}
				// Z4: 三色调 —— 90 m 色带 + 群系/干燥度偏置，交界处按 2.4 m 抖动噪声做概率换色，
				// 所以两块色区之间是"一步一步换过去"，不是一条硬边。
				const float ForestW = (Weights[1] + 0.5f * Weights[5]) / 255.0f;
				const float AridW = (Weights[2] + Weights[3]) / 255.0f;
				const float ToneDry =
				    FMath::Clamp(Density.bArid ? 0.85f : AridW * 0.75f, 0.0f, 1.0f);
				const int32 Tone = Z4GrassToneAt(Position.X, Position.Y, ToneDry, ForestW);
				const int32 Bucket = GrassToneBucket(SpeciesKey, Tone);
				if (Bucket == INDEX_NONE)
				{
					return;
				}
				++Out.GrassTone[FMath::Clamp(Tone, 0, 2)];
				// turn 32 killed the shape scale, but the old pass still consumed one RNG value per
				// accepted candidate for it - kept so this stream stays bit-identical to the layout the
				// single-frame build produced (determinism + the density A/B against older logs).
				// R7: the value is now *used* again, but only as a +-7 % per-plant size jitter (0.92-1.06)
				// instead of the old 0.62-1.55 wildcard, which is what kept every tuft inside the
				// <=0.5 m near-field budget while stopping the meadow from looking stamped out.
				const float ShapeRoll = Rng.Grass.FRandRange(0.62f, 1.55f);
				const float ShapeJitter =
				    FMath::Lerp(0.92f, 1.06f, (ShapeRoll - 0.62f) / (1.55f - 0.62f));
				FVegScatterInstance Grass;
				Grass.Bucket = Bucket;
				Grass.Rotation = FQuat(FRotator(0.0f, 0.0f, 0.0f));   // turn 32: no random orientation
				// Z4: 草甸越密，草簇越高越宽。R7: 1.10-1.38 -> 1.00-1.16 —— 桶高已经从 52/61/42 降到
				// 36/40/32，再乘 1.38 会把近景又推回 50 cm 以上；1.16 封顶后单株最高 40*1.16*1.06 = 49 cm。
				const float MeadowNorm = FMath::Clamp((Meadow - 0.45f) / 1.10f, 0.0f, 1.0f);
				const float TuftScale = (1.00f + 0.16f * MeadowNorm) * ShapeJitter;
				Grass.Scale = FVector(TuftScale, TuftScale, TuftScale);
				// Z4: 近水芦苇 —— 湖/海权重 2 % 以上（35 % 那道闸已把真正的水面挡掉）就是一条挺高的
				// 芦苇带。同一张草网格用 Z 向拉伸，Instance.Scale 是桶归一化之外的额外倍率。
				const float WaterW = (Weights[4] + Weights[6]) / 255.0f;
				if (!Density.bArid && WaterW > 0.02f)
				{
					Grass.Scale = FVector(0.82f, 0.82f, 1.40f + 0.40f * Rng.Grass.FRand());
					++Out.Reeds;
				}
				// 2 cm sink: the mesh pivot is on the base, and a floating clump is exactly the
				// "flat card on the floor" look this pass replaces
				Grass.Location = FVector(Position.X, Position.Y, Ground - 2.0f);
				Job.AddPending(Grass, /*bFlower=*/false, /*bNearBand=*/Band == 0);
				// Z8 (lead: "眼高 1.7 m 地面是绿地毯"): 6 m 以内再叠一层细节草 —— 同一条候选流、
				// 同一片草甸/斑块噪声，但换一条密度（400/100m²）、强制 LOD0、窄而高的叶簇，于是
				// 脚下从"贴地草皮"变成能数清叶片的草。6 m 外这条分支直接跳过，远处带零增量。
				if (Dist <= Z4NearDetailCm)
				{
					const float DetailAccept = FMath::Clamp(
					    Z4NearDetailDensity * Patch * Meadow / Job.GrassCandidateDensity, 0.0f, 1.0f);
					if (Rng.Grass.FRand() <= DetailAccept)
					{
						FVegScatterInstance Detail;
						Detail.Bucket = NearDetailBucket(Tone);
						Detail.Rotation =
						    FQuat(FRotator(0.0f, Rng.Grass.FRandRange(0.0f, 360.0f), 0.0f));
						// R7: 0.86-1.04 / 0.90-1.10 -> 0.72-1.06 / 0.88-1.14。同一张网格靠比例拉开
						// "窄高的一撮"和"矮宽的一丛"，不算三角就能读出形状差异（原来三行比例几乎一样，
						// 眼高看过去像同一株复制粘贴）。
						const float BladeXY = Rng.Grass.FRandRange(0.72f, 1.06f);
						Detail.Scale = FVector(BladeXY, BladeXY, Rng.Grass.FRandRange(0.88f, 1.14f));
						Detail.Location = FVector(Position.X, Position.Y, Ground - 2.0f);
						Job.AddPending(Detail, /*bFlower=*/false, /*bNearBand=*/true);
						++Out.NearDetail;
					}
				}
			}();
		}
		else
		{
			// 1:1 原来花候选的那段；同样只有 continue 变成了 return。
			[&]()
			{
				const FVector Position(
					(Cx * ChunkSizeCm) + (static_cast<float>(Index % Job.FlowerGridSide) + Rng.Flower.FRandRange(-0.45f, 1.45f)) * Job.FlowerCellCm,
					(Cy * ChunkSizeCm) + (static_cast<float>(Index / Job.FlowerGridSide) + Rng.Flower.FRandRange(-0.45f, 1.45f)) * Job.FlowerCellCm, 0.0f);
				const float Dist = static_cast<float>(FVector::Dist2D(Position, CameraPlanar));
				if (Dist > GGeoGrassMidBandCm)
				{
					return;
				}
				const int32 Band = Dist <= GGeoGrassNearBandCm ? 0 : 1;
				const int32 TileX = FMath::FloorToInt(Position.X / 100.0f);
				const int32 TileY = FMath::FloorToInt(Position.Y / 100.0f);
				std::array<uint8, 7> Weights{};
				if (!SampleBiome(TileX, TileY, Weights))
				{
					return;
				}
				// no flowers in water / bare rock either - the grass pass' 0.35 cut-off
				if ((Weights[4] + Weights[6]) / 255.0f > 0.35f)
				{
					return;
				}
				const FGeoGrassDensity Density = FlowerDensityFor(Weights);
				const float MidScale = Dist <= GGeoGrassMidFullBandCm ? 1.0f : GFlowerFarScale;
				const float TargetDensity = Band == 0 ? Density.Near : Density.Mid * MidScale;
				// Z4: 花成簇 —— 11 m clump 场（domain warp 揉歪后 smoothstep 切出 3-15 m 的簇）决定
				// 这一格接不接受：簇外只留 4 % 漏网株，簇心接近 100 %。再叠一条 350 m 的"花海带"，
				// 于是有的地带整片野花，有的地带只有草 —— 这正是「禁止均匀撒盐」要的样子。
				const float Clump = Z4FlowerClump01(Position.X, Position.Y);
				const float ClumpAccept = FMath::Clamp(0.04f + 2.45f * Clump, 0.0f, 1.0f);
				const float Accept = FMath::Clamp(
				    TargetDensity * ClumpAccept / Job.FlowerCandidateDensity, 0.0f, 1.0f);
				if (Rng.Flower.FRand() > Accept)
				{
					return;
				}
				if (Density.bArid)
				{
					++Out.FlowerArid;
				}
				// Z4: 花色按 11 m 花簇格子定（一簇一色），颜色直接决定用哪一种花网格：
				// clump1 黄 / clump2 白 / clump3 蓝 ⇒ bucket = GGeoGrassCount + tone（7 / 8 / 9）。
				const int32 Tone = Z4FlowerToneAt(Position.X, Position.Y);
				const int32 Bucket = BucketFor(EVegLayer::NearGeometry, GGeoGrassCount + Tone);
				if (Bucket == INDEX_NONE)
				{
					return;
				}
				float Ground = SampleGround(TileX, TileY);
				float RenderedZ = 0.0f;
				if (Rendered.Sample(Position.X, Position.Y, RenderedZ))
				{
					Ground = RenderedZ;
				}
				FVegScatterInstance Flower;
				Flower.Bucket = Bucket;
				++Out.FlowerTone[FMath::Clamp(Tone, 0, 2)];
				const FQuat Lean = FQuat(FVector::ForwardVector, FMath::DegreesToRadians(Rng.Flower.FRandRange(-8.0f, 8.0f)));
				Flower.Rotation = Lean * FQuat(FRotator(0.0f, Rng.Flower.FRandRange(0.0f, 360.0f), 0.0f));
				const float ScaleJitter = Rng.Flower.FRandRange(0.80f, 1.30f);
				Flower.Scale = FVector(ScaleJitter, ScaleJitter, ScaleJitter);
				// 1 cm sink: the bucket scale puts the mesh pivot on the sampled surface, and a
				// flower floating 2-3 cm reads worse than a grass clump doing the same.
				Flower.Location = FVector(Position.X, Position.Y, Ground - 1.0f);
				Job.AddPending(Flower, /*bFlower=*/true, /*bNearBand=*/Band == 0);
			}();
		}
		++Job.CandidateIndex;
		++Job.CandidatesDone;
		++Processed;
	}
	return false;
}

/**
 * W2VEGSLICE: commit a finished job. The pending instances are added in candidate order (grass
 * pass, then flower pass) - the order the single-pass build appended them, so the buckets end up
 * holding the same instances in the same order. Returns how many were actually added.
 */
int32 CommitVegChunkJob(FVegChunkJob& Job, AFactoryVegetationScatter& Scatter, FW2VegStreamStats& Out)
{
	int32 Added = 0;
	for (const FVegChunkPendingInstance& Entry : Job.Pending)
	{
		if (!AddStreamedNearInstance(Scatter, Entry.Instance))
		{
			continue;
		}
		++Added;
		if (Entry.bFlower)
		{
			++Out.Flowers;
			if (Entry.bNearBand)
			{
				++Out.FlowerNear;
			}
			else
			{
				++Out.FlowerMid;
			}
		}
		else
		{
			++Out.Grass;
			if (Entry.bNearBand)
			{
				++Out.GrassNear;
			}
			else
			{
				++Out.GrassMid;
			}
		}
	}
	Job.Pending.Reset();
	return Added;
}

} // namespace

void UFactoryVegetationScatterSubsystem::QueueVegWindow(const FIntPoint& Center)
{
	// W2VEGLOAD: a window that moves while the previous batch is still draining gets its own
	// [W2VEGLOAD] line first, so a half-built window is never silent in the log.
	if (bVegBatchActive && (VegBatchBuilt > 0 || PendingVegChunks.Num() > 0 || VegJob.bActive))
	{
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[W2VEGLOAD] queued=%d built=%d ms=%.2f (window moved before the batch "
		            "finished; the remaining %d chunk(s) are dropped)"),
		       VegBatchQueued, VegBatchBuilt, VegBatchMs, PendingVegChunks.Num());
	}
	PendingVegChunks.Reset();
	BuiltVegChunks.Reset();
	VegBatchStats = FW2VegStreamStats();
	VegBatchQueued = 0;
	VegBatchBuilt = 0;
	VegBatchMs = 0.0;
	bVegBatchActive = false;
	// W2VEGSLICE: the window is replanned, so the half-built chunk job dies with it (its
	// instances were never committed; the chunk is rebuilt from candidate 0 if it is still
	// in the new window, and that rebuild is bit-identical because the streams are per chunk).
	VegJob.Reset();
	bVegSurfaceDirty = true;

	UWorld* World = GetWorld();
	if (World == nullptr || !Scatter.IsValid())
	{
		return;
	}
	// 方案 B：锚点（固定地图 = 地图中心）。队列的「近到远」排序与带距过滤都按它算。
	const FVector Camera = GetScatterAnchorLocation(World->GetFirstPlayerController());
	const FVector CameraPlanar(Camera.X, Camera.Y, 0.0f);

	// The same 5x5 box and the same "band + one chunk" distance cut the two single-frame
	// loops used, so the queued work is exactly the work the old window did.
	for (int32 Cy = Center.Y - GW2VegChunkRadius; Cy <= Center.Y + GW2VegChunkRadius; ++Cy)
	{
		for (int32 Cx = Center.X - GW2VegChunkRadius; Cx <= Center.X + GW2VegChunkRadius; ++Cx)
		{
			const FVector ChunkCenter((Cx + 0.5f) * ChunkSizeCm, (Cy + 0.5f) * ChunkSizeCm, 0.0f);
			if (FVector::Dist2D(ChunkCenter, CameraPlanar) > GGeoGrassMidBandCm + ChunkSizeCm)
			{
				continue;
			}
			PendingVegChunks.Add(FIntPoint(Cx, Cy));
		}
	}
	// Nearest-first by chunk centre, then pin the player's own chunk to the front: standing on
	// a chunk corner makes a diagonal neighbour's centre closer than the own chunk's, and the
	// own chunk must still be the first thing built.
	PendingVegChunks.Sort([&CameraPlanar](const FIntPoint& A, const FIntPoint& B)
	{
		const FVector CenterA((A.X + 0.5f) * ChunkSizeCm, (A.Y + 0.5f) * ChunkSizeCm, 0.0f);
		const FVector CenterB((B.X + 0.5f) * ChunkSizeCm, (B.Y + 0.5f) * ChunkSizeCm, 0.0f);
		return FVector::Dist2D(CenterA, CameraPlanar) < FVector::Dist2D(CenterB, CameraPlanar);
	});
	const int32 Own = PendingVegChunks.IndexOfByKey(Center);
	if (Own != INDEX_NONE)
	{
		PendingVegChunks.RemoveAt(Own);
		PendingVegChunks.Insert(Center, 0);
	}
	VegBatchQueued = PendingVegChunks.Num();
	bVegBatchActive = VegBatchQueued > 0;
}

int32 UFactoryVegetationScatterSubsystem::PumpVegChunkQueue()
{
	// W2VEGSLICE: a job left mid-slice keeps the pump alive even when the queue is empty.
	if (PendingVegChunks.Num() == 0 && !VegJob.bActive)
	{
		return 0;
	}
	UWorld* World = GetWorld();
	if (World == nullptr || !Scatter.IsValid())
	{
		return 0;
	}
	// E9 evidence switch: the legacy rebuild draws the pre-E9 card layers, there is no geometry
	// grass to stream, so the queue is dropped instead of half-built.
	if (CVarE9Legacy.GetValueOnGameThread() != 0)
	{
		PendingVegChunks.Reset();
		VegJob.Reset();
		bVegBatchActive = false;
		return 0;
	}
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return 0;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	if (PC == nullptr || PC->GetPawn() == nullptr)
	{
		return 0;
	}
	// 方案 B：与 QueueVegWindow / Rebuild 用同一个锚点，否则固定地图下两处会各按各的中心排队。
	const FVector Camera = GetScatterAnchorLocation(PC);
	const FVector CameraPlanar(Camera.X, Camera.Y, 0.0f);
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();

	// W2VEGLOAD: FRenderedTerrainSampler::Build() copies every visible terrain vertex (1 MB per
	// 250 k vertices) - a once-per-rebuild cost, and far more than the budget this pump is
	// trying to hold. It is built once when a batch starts (QueueVegWindow sets the dirty bit)
	// and reused while the batch drains.
	static FRenderedTerrainSampler CachedSurface;
	static TWeakObjectPtr<UWorld> CachedSurfaceWorld;
	if (bVegSurfaceDirty || !CachedSurfaceWorld.IsValid() || CachedSurfaceWorld.Get() != World)
	{
		CachedSurface.Build(World);
		CachedSurfaceWorld = World;
		bVegSurfaceDirty = false;
	}

	// W2VEGSLICE: the chunk itself is sliced now. One 64 m chunk (~19-20 ms) is advanced
	// world.w1.vegslice candidates at a time, and the frame stops as soon as world.w1.vegbudget ms
	// are gone - between two slices, not between two chunks - so the hitch that survived
	// world.w1.vegchunks 1 is spread over the following frames.
	const int32 SliceCandidates = VegSliceCandidates();
	const double BudgetMs = VegTimeBudgetMs();
	const int32 ChunkBudget = VegChunksPerFrame();
	const double Start = FPlatformTime::Seconds();
	int32 Built = 0;
	bool bDidWork = false;
	while (true)
	{
		if (!VegJob.bActive && PendingVegChunks.Num() == 0)
		{
			break;
		}
		if (Built >= ChunkBudget)
		{
			break;
		}
		// The first slice of a pump always runs (bDidWork), so a wildly small budget slows the
		// stream down instead of stalling it.
		if (bDidWork && BudgetMs > 0.0 && (FPlatformTime::Seconds() - Start) * 1000.0 >= BudgetMs)
		{
			break;
		}
		if (!VegJob.bActive)
		{
			const FIntPoint Chunk = PendingVegChunks[0];
			PendingVegChunks.RemoveAt(0);
			BeginVegChunkJob(VegJob, Chunk, CameraPlanar, Seed);
			if (!VegJob.bActive)
			{
				// Outside the band + one chunk margin: the old loops skipped this chunk too, but the
				// queue still has to move past it.
				BuiltVegChunks.Add(Chunk);
				++Built;
				++VegBatchBuilt;
				bDidWork = true;
				continue;
			}
		}
		bDidWork = true;
		const bool bFinished = AdvanceVegChunkJob(VegJob, SliceCandidates, CachedSurface, Runtime,
		                                          Terrain, Scatter->InstanceCount, MaxInstances,
		                                          VegBatchStats);
		if (!bFinished)
		{
			continue;   // slice cut: the job resumes with the same streams on a later pump
		}
		// W2VEGSLICE: the chunk is complete -> commit its instances, then log once per finished job.
		const FIntPoint DoneChunk = VegJob.Chunk;
		const int32 JobCandidates = VegJob.CandidatesDone;
		const int32 JobSlices = VegJob.Slices;
		const double JobMs = (FPlatformTime::Seconds() - VegJob.StartSeconds) * 1000.0;
		const int32 Committed = CommitVegChunkJob(VegJob, *Scatter.Get(), VegBatchStats);
		UE_LOG(LogWorldVeg, Display,
			   TEXT("[W2VEGSLICE] chunk=(%d,%d) candidates=%d built=%d ms=%.2f (slices %d)"),
			   DoneChunk.X, DoneChunk.Y, JobCandidates, Committed, JobMs, JobSlices);
		VegJob.Reset();
		BuiltVegChunks.Add(DoneChunk);
		++Built;
		++VegBatchBuilt;
		if (Scatter->InstanceCount >= MaxInstances)
		{
			PendingVegChunks.Reset();   // instance cap: the batch is finished, not suspended
			break;
		}
	}
	VegBatchMs += (FPlatformTime::Seconds() - Start) * 1000.0;

	if (PendingVegChunks.Num() > 0 || VegJob.bActive)
	{
		return Built;   // more to do next frame
	}

	// W2VEGLOAD: one line per finished batch; the two per-pass lines are the ones the
	// single-frame build printed (same tags / format), now carrying the batch totals.
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[W2GRASS] geometry grass placed=%d (near 0-%.0f m %d, mid %.0f-%.0f m %d, arid %d) "
	            "targets humid %.0f/%.0f arid %.0f/%.0f per 100 m^2 species=%d cull=%.0f m cards=%d "
	            "streamedChunks=%d"),
	       VegBatchStats.Grass, GGeoGrassNearBandCm / 100.0f, VegBatchStats.GrassNear,
	       GGeoGrassNearBandCm / 100.0f, GGeoGrassMidBandCm / 100.0f, VegBatchStats.GrassMid,
	       VegBatchStats.GrassArid, GGeoGrassNearHumid, GGeoGrassMidHumid, GGeoGrassNearArid,
	       GGeoGrassMidArid, GGeoGrassCount, GGeoGrassCullCm / 100.0f,
	       GrassCardsEnabled() ? 1 : 0, BuiltVegChunks.Num());
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[W8FLOWER] flowers placed=%d (near 0-%.0f m %d, mid %.0f-%.0f m %d, arid %d) "
	            "targets humid %.0f/%.0f arid %.0f/%.0f per 100 m^2 buckets=%d densityMul=%.2f "
	            "cull=%.0f m"),
	       VegBatchStats.Flowers, GGeoGrassNearBandCm / 100.0f, VegBatchStats.FlowerNear,
	       GGeoGrassNearBandCm / 100.0f, GGeoGrassMidBandCm / 100.0f, VegBatchStats.FlowerMid,
	       VegBatchStats.FlowerArid, GFlowerNearHumid, GFlowerMidHumid, GFlowerNearArid,
	       GFlowerMidArid, GFlowerCount, FlowerDensityMul(), GFlowerCullCm / 100.0f);
	// Z4: 三色调 / 花色计数：一簇一色，所以这三行数字应当明显偏斜（不是 1:1:1），
	// 否则说明噪声尺度退化成了均匀分布。
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[Z4GRASS] tones yellowGreen=%d deepGreen=%d dry=%d reeds=%d nearDetail=%d "
	            "(tone rows %d..%d, detail rows %d..%d)"),
	       VegBatchStats.GrassTone[0], VegBatchStats.GrassTone[1], VegBatchStats.GrassTone[2],
	       VegBatchStats.Reeds, VegBatchStats.NearDetail, GZ4GrassToneBucketFirst,
	       GZ4GrassToneBucketFirst + GZ4GrassToneBucketCount - 1, Z4NearDetailBucketFirst,
	       Z4NearDetailBucketFirst + Z4NearDetailBucketCount - 1);
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[Z4FLOWER] tones yellow=%d white=%d blue=%d clumps medDiameterTarget=3-15 m"),
	       VegBatchStats.FlowerTone[0], VegBatchStats.FlowerTone[1], VegBatchStats.FlowerTone[2]);
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[W2VEGLOAD] queued=%d built=%d ms=%.2f (budget %.2f ms / %d chunk(s) per frame)"),
	       VegBatchQueued, VegBatchBuilt, VegBatchMs, BudgetMs, ChunkBudget);
	bVegBatchActive = false;
	return Built;
}


// ---------------------------------------------------------------------------
// console commands
// ---------------------------------------------------------------------------
namespace
{
UFactoryVegetationScatterSubsystem* VegFromWorld(UWorld* World)
{
	return World != nullptr ? World->GetSubsystem<UFactoryVegetationScatterSubsystem>() : nullptr;
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegScatterCommand(
    TEXT("world.veg.scatter"),
    TEXT("E2b: vegetation scatter on/off (perf A/B). world.veg.scatter <0|1>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World))
	        {
		        Veg->SetEnabled(Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0);
	        }
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldVegDensityCommand(
    TEXT("world.veg.density"),
    TEXT("E2b: scatter density multiplier. world.veg.density <scale>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World); Veg && Args.Num() > 0)
	        {
		        Veg->SetDensityScale(FCString::Atof(*Args[0]));
	        }
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldVegStatsCommand(
    TEXT("world.veg.stats"),
    TEXT("E2b: print scatter instance / triangle / draw call counts"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World))
	        {
		        Veg->LogStats();
	        }
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldVegRebuildCommand(
    TEXT("world.veg.rebuild"),
    TEXT("E2b: rebuild the scatter window now"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World))
	        {
		        Veg->Rebuild(/*bForce=*/true);
	        }
        }));

/**
 * W5：树的碰撞体取证。打印每个树的 HISM 桶实际生效的简单碰撞盒（cm）、实例数、碰撞 profile
 * 和 bUseComplexAsSimpleCollision，改前/改后各跑一次就是「碰撞盒前后尺寸」的证据。
 */
static FAutoConsoleCommandWithWorldAndArgs GWorldVegCollisionCommand(
    TEXT("world.veg.collision"),
    TEXT("W5: print every collidable bucket's simple-collision box in cm"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        AFactoryVegetationScatter* Scatter = nullptr;
	        for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	        {
		        Scatter = *It;
		        break;
	        }
	        if (Scatter == nullptr)
	        {
		        UE_LOG(LogWorldVeg, Display, TEXT("[W5] collision: no scatter actor"));
		        return;
	        }
	        int32 Printed = 0;
	        int32 Collidable = 0;
	        const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	            Scatter->GetBuckets();
	        for (int32 Index = 0; Index < Buckets.Num(); ++Index)
	        {
		        UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		        if (Bucket == nullptr || Bucket->GetStaticMesh() == nullptr)
		        {
			        continue;
		        }
		        const bool bQuery = Bucket->GetCollisionEnabled() != ECollisionEnabled::NoCollision;
		        if (!bQuery)
		        {
			        continue;
		        }
		        ++Collidable;
		        UBodySetup* Body = Bucket->GetStaticMesh()->GetBodySetup();
		        const FBox MeshBox = Bucket->GetStaticMesh()->GetBoundingBox();
		        if (Body == nullptr || Body->AggGeom.BoxElems.Num() == 0)
		        {
			        UE_LOG(LogWorldVeg, Display,
			               TEXT("[W5] collision bucket %d layer=%d mesh=%s instances=%d NO-BOX"),
			               Index, static_cast<int32>(Scatter->GetBucketLayer(Index)),
			               *Bucket->GetStaticMesh()->GetName(), Bucket->GetInstanceCount());
			        continue;
		        }
		        for (const FKBoxElem& Box : Body->AggGeom.BoxElems)
		        {
			        ++Printed;
			        UE_LOG(LogWorldVeg, Display,
			               TEXT("[W5] collision bucket %d layer=%d mesh=%s instances=%d ")
			               TEXT("meshBox=(%.0f,%.0f,%.0f) box=(%.0f,%.0f,%.0f) centerZ=%.0f ")
			               TEXT("profile=%s complexAsSimple=%d"),
			               Index, static_cast<int32>(Scatter->GetBucketLayer(Index)),
			               *Bucket->GetStaticMesh()->GetName(), Bucket->GetInstanceCount(),
			               static_cast<float>(MeshBox.GetSize().X),
			               static_cast<float>(MeshBox.GetSize().Y),
			               static_cast<float>(MeshBox.GetSize().Z), Box.X, Box.Y, Box.Z,
			               Box.Center.Z,
			               *Bucket->GetCollisionProfileName().ToString(),
			               (Body->CollisionTraceFlag.GetValue() == ECollisionTraceFlag::CTF_UseComplexAsSimple ? 1 : 0));
		        }
	        }
	        UE_LOG(LogWorldVeg, Display,
	               TEXT("[W5] collision: collidableBuckets=%d boxes=%d"), Collidable, Printed);
        }));


void AFactoryVegetationScatter::CountInstancesInBox(const FVector& Center, float HalfCm,
                                                    int32* OutCounts) const
{
	for (int32 Layer = 0; Layer < static_cast<int32>(EVegLayer::Count); ++Layer)
	{
		OutCounts[Layer] = 0;
	}
	for (int32 Index = 0; Index < Buckets.Num(); ++Index)
	{
		const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		if (Bucket == nullptr)
		{
			continue;
		}
		const int32 Layer = static_cast<int32>(GBucketDefs[Index].Layer);
		const int32 Num = Bucket->GetInstanceCount();
		for (int32 InstanceIndex = 0; InstanceIndex < Num; ++InstanceIndex)
		{
			FTransform Transform;
			if (!Bucket->GetInstanceTransform(InstanceIndex, Transform, /*bWorldSpace=*/true))
			{
				continue;
			}
			const FVector Location = Transform.GetLocation();
			if (FMath::Abs(Location.X - Center.X) <= HalfCm &&
			    FMath::Abs(Location.Y - Center.Y) <= HalfCm)
			{
				++OutCounts[Layer];
			}
		}
	}
}

// ---------------------------------------------------------------------------
// world.veg.measure <boxMeters> : density per 100 m^2 actually present in the buckets
// ---------------------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GWorldVegMeasureCommand(
    TEXT("world.veg.measure"),
    TEXT("E2b: 统计玩家周围 N x N m 盒子里的实例数并按 100 m^2 折算 world.veg.measure <boxMeters>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        APlayerController* PC = World->GetFirstPlayerController();
	        APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	        if (Pawn == nullptr)
	        {
		        UE_LOG(LogWorldVeg, Warning, TEXT("[E2bVEG] measure: no pawn"));
		        return;
	        }
	        AFactoryVegetationScatter* Actor = nullptr;
	        for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	        {
		        Actor = *It;
		        break;
	        }
	        if (Actor == nullptr)
	        {
		        UE_LOG(LogWorldVeg, Warning, TEXT("[E2bVEG] measure: no scatter actor"));
		        return;
	        }
	        const float BoxMeters = Args.Num() > 0 ? FMath::Max(1.0f, FCString::Atof(*Args[0])) : 20.0f;
	        const FVector Center = Pawn->GetActorLocation();
	        int32 Counts[static_cast<int32>(EVegLayer::Count)] = {0, 0, 0, 0, 0};
	        Actor->CountInstancesInBox(Center, BoxMeters * 50.0f, Counts);
	        const float AreaM2 = BoxMeters * BoxMeters;
	        int32 Total = 0;
	        for (int32 Layer = 0; Layer < static_cast<int32>(EVegLayer::Count); ++Layer)
	        {
		        Total += Counts[Layer];
	        }
	        UE_LOG(LogWorldVeg, Display,
		               TEXT("[E2bVEG] measure %.0fx%.0f m at (%.0f,%.0f): total=%d (geo %d / nearCard "
		                    "%d / mid %d / far %d / imp %d) = %.2f clusters per 100 m^2"),
		               BoxMeters, BoxMeters, Center.X, Center.Y, Total, Counts[0], Counts[1],
		               Counts[2], Counts[3], Counts[4], 100.0f * Total / AreaM2);
        }));

// ---------------------------------------------------------------------------
// E5: world.veg.props - measure the scanned-prop layer back (density per biome + draw calls)
// ---------------------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GWorldVegPropsCommand(
    TEXT("world.veg.props"),
    TEXT("E5: 扫描道具层 world.veg.props [stats|<boxMeters>] | density <scale> | radius <m>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World);
	        if (Veg == nullptr)
	        {
		        UE_LOG(LogWorldVeg, Warning, TEXT("[E5PROPS] no scatter subsystem"));
		        return;
	        }
	        if (Args.Num() >= 2 && Args[0].Equals(TEXT("density"), ESearchCase::IgnoreCase))
	        {
		        Veg->PropDensityScale = FMath::Max(0.0f, FCString::Atof(*Args[1]));
		        Veg->Rebuild(true);
		        UE_LOG(LogWorldVeg, Display, TEXT("[E5PROPS] prop density scale = %.2f"),
		               Veg->PropDensityScale);
		        return;
	        }
	        if (Args.Num() >= 2 && Args[0].Equals(TEXT("radius"), ESearchCase::IgnoreCase))
	        {
		        Veg->PropRadiusCm = FMath::Clamp(FCString::Atof(*Args[1]) * 100.0f, 5000.0f,
		                                         100000.0f);
		        Veg->Rebuild(true);
		        UE_LOG(LogWorldVeg, Display, TEXT("[E5PROPS] prop radius = %.0f m"),
		               Veg->PropRadiusCm / 100.0f);
		        return;
	        }
	        AFactoryVegetationScatter* Actor = nullptr;
	        for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	        {
		        Actor = *It;
		        break;
	        }
	        USimSubsystem* Sim = USimSubsystem::Get(World);
	        APlayerController* PC = World->GetFirstPlayerController();
	        if (Actor == nullptr || Sim == nullptr || PC == nullptr)
	        {
		        UE_LOG(LogWorldVeg, Warning,
		               TEXT("[E5PROPS] measure: actor=%d sim=%d pc=%d"), Actor != nullptr,
		               Sim != nullptr, PC != nullptr);
		        return;
	        }
	        FVector Camera(0.0f);
	        FRotator CameraRotation(0.0f);
	        PC->GetPlayerViewPoint(Camera, CameraRotation);
	        float BoxMeters = 64.0f;
	        if (Args.Num() > 0 && Args[0].IsNumeric())
	        {
		        BoxMeters = FMath::Clamp(FCString::Atof(*Args[0]), 8.0f, 400.0f);
	        }
	        const float HalfCm = BoxMeters * 50.0f;
	        int32 CountByBiome[3] = {0, 0, 0};
	        int32 ActiveBuckets[3] = {0, 0, 0};
	        int32 NearBuckets[3] = {0, 0, 0};
	        const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	            Actor->GetBuckets();
	        for (int32 Index = 0; Index < Buckets.Num(); ++Index)
	        {
		        const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		        if (Bucket == nullptr || GBucketDefs[Index].Layer != EVegLayer::Props)
		        {
			        continue;
		        }
		        const int32 Biome = GBucketDefs[Index].PropBiome;
		        if (Biome < 0 || Biome >= static_cast<int32>(EPropBiome::Count))
		        {
			        continue;
		        }
		        const int32 Num = Bucket->GetInstanceCount();
		        if (Num > 0)
		        {
			        ++ActiveBuckets[Biome];
			        FTransform First;
			        const bool bHasFirst =
			            Bucket->GetInstanceTransform(0, First, /*bWorldSpace=*/true);
			        const FVector L0 = bHasFirst ? First.GetLocation() : FVector::ZeroVector;
			        UE_LOG(LogWorldVeg, Display,
			               TEXT("[E5PROPS] bucket %02d biome=%d count=%d first=(%.0f,%.0f,%.0f) "
			                    "camZ=%.0f mesh=%s"),
			               Index, Biome, Num, L0.X, L0.Y, L0.Z, Camera.Z,
			               Bucket->GetStaticMesh() != nullptr
			                   ? *Bucket->GetStaticMesh()->GetName()
			                   : TEXT("NONE"));
		        }
		        bool bNear = false;
		        for (int32 InstanceIndex = 0; InstanceIndex < Num; ++InstanceIndex)
		        {
			        FTransform Transform;
			        if (!Bucket->GetInstanceTransform(InstanceIndex, Transform, /*bWorldSpace=*/true))
			        {
				        continue;
			        }
			        const FVector Location = Transform.GetLocation();
			        // round 2: the bucket no longer implies the family (rubble serves slope AND
			        // river), so the per-instance tag decides which biome gets the count
			        const int32 Family = Actor->PropBiomeAt(Index, InstanceIndex);
			        if (Family >= 0 && Family < static_cast<int32>(EPropBiome::Count) &&
			            FMath::Abs(Location.X - Camera.X) <= HalfCm &&
			            FMath::Abs(Location.Y - Camera.Y) <= HalfCm)
			        {
				        ++CountByBiome[Family];
			        }
			        if (!bNear && FVector::Dist2D(Location, Camera) <= Veg->PropRadiusCm)
			        {
				        bNear = true;
			        }
		        }
		        if (bNear)
		        {
			        ++NearBuckets[Biome];
		        }
	        }
	        // biome area inside the same box, using the exact support function the scatter uses,
	        // so "density in the forest" is measured against the forest area that is really there
	        const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	        const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	        const float Step = 400.0f;                       // 4 m sample grid
	        const float SampleAreaM2 = (Step / 100.0f) * (Step / 100.0f);
	        float AreaByBiome[3] = {0.0f, 0.0f, 0.0f};
	        int32 Samples = 0;
	        for (float X = Camera.X - HalfCm; X <= Camera.X + HalfCm; X += Step)
	        {
		        for (float Y = Camera.Y - HalfCm; Y <= Camera.Y + HalfCm; Y += Step)
		        {
			        const int32 TileX = FMath::FloorToInt(X / 100.0f);
			        const int32 TileY = FMath::FloorToInt(Y / 100.0f);
			        const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(TileX, TileY);
			        const FPropSupport Support = ComputePropSupport(Terrain, Sample, TileX, TileY);
			        AreaByBiome[0] += SampleAreaM2 * Support.Forest;
			        AreaByBiome[1] += SampleAreaM2 * Support.Slope;
			        AreaByBiome[2] += SampleAreaM2 * Support.River;
			        ++Samples;
		        }
	        }
	        const TCHAR* const Names[3] = {TEXT("forest"), TEXT("slope"), TEXT("river")};
	        for (int32 Biome = 0; Biome < 3; ++Biome)
	        {
		        const float Density = AreaByBiome[Biome] > 1.0f
		                                  ? 100.0f * CountByBiome[Biome] / AreaByBiome[Biome]
		                                  : 0.0f;
		        UE_LOG(LogWorldVeg, Display,
		               TEXT("[E5PROPS] measure %.0fx%.0f m at (%.0f,%.0f) %-6s: instances=%d "
		                    "area=%.0f m2 density=%.2f /100 m2 buckets(active=%d near=%d)"),
		               BoxMeters, BoxMeters, Camera.X, Camera.Y, Names[Biome],
		               CountByBiome[Biome], AreaByBiome[Biome], Density, ActiveBuckets[Biome],
		               NearBuckets[Biome]);
	        }
	        UE_LOG(LogWorldVeg, Display,
	               TEXT("[E5PROPS] measure: samples=%d propDrawCalls(active)=%d "
	                    "propDrawCalls(inRadius)=%d budget=%d radius=%.0f m densityScale=%.2f"),
	               Samples, ActiveBuckets[0] + ActiveBuckets[1] + ActiveBuckets[2],
	               NearBuckets[0] + NearBuckets[1] + NearBuckets[2], Veg->MaxPropInstances,
	               Veg->PropRadiusCm / 100.0f, Veg->PropDensityScale);
        }));

// ---------------------------------------------------------------------------
// world.veg.shots : coverage screenshots (near / mid / far / wide) + frame-time A/B
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const E2bVegShotDir = TEXT("build/e2b");

struct FVegShotRun
{
	int32 Stage = 0;
	TWeakObjectPtr<UWorld> World;
	double Next = 0.0;
	double StartAt = 0.0;
	bool bAutoQuit = true;
	FVector Anchor = FVector::ZeroVector;
	float Yaw = 0.0f;
	FVector EyeHome = FVector::ZeroVector;
	// frame-time sampler
	double Accum = 0.0;
	int32 Frames = 0;
	double Worst = 0.0;
	double TrimAccum = 0.0;
	int32 TrimFrames = 0;
	FString Label;
};

TSharedPtr<FVegShotRun> GVegShot;

void VegStagePlayer(UWorld* World, const FVector& Location, const FRotator& Rotation)
{
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn != nullptr)
	{
		if (ACharacter* Character = Cast<ACharacter>(Pawn))
		{
			if (UCharacterMovementComponent* Movement = Character->GetCharacterMovement())
			{
				Movement->StopMovementImmediately();
				Movement->SetMovementMode(MOVE_Flying);
				Movement->GravityScale = 0.0f;
				Movement->Velocity = FVector::ZeroVector;
			}
		}
		Pawn->SetActorLocation(Location, false, nullptr, ETeleportType::TeleportPhysics);
		Pawn->SetActorRotation(FRotator(0.0f, Rotation.Yaw, 0.0f));
	}
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
	{
		FactoryPC->CloseMenu();
		FactoryPC->SyncInputMode();
	}
	if (PC != nullptr)
	{
		PC->SetControlRotation(Rotation);
	}
}

void VegShot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E2bVegShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / E2bVegShotDir /
	                                                       (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[E2bVEG] shot %s -> %s"), Name, *Path);
}

bool TickVegShots(float DeltaTime)
{
	FVegShotRun* Run = GVegShot.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GVegShot.Reset();
		return false;
	}
	// frame-time accumulator: runs every tick between shots
	if (!Run->Label.IsEmpty())
	{
		Run->Accum += DeltaTime;
		++Run->Frames;
		Run->Worst = FMath::Max(Run->Worst, static_cast<double>(DeltaTime));
		if (DeltaTime < 0.05f)   // ignore the single hitch a state/camera change causes
		{
			Run->TrimAccum += DeltaTime;
			++Run->TrimFrames;
		}
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	auto ReportTimes = [Run]()
	{
		if (Run->Frames > 0)
		{
			UE_LOG(LogWorldVeg, Display,
			       TEXT("[E2bVEG] frame time %s: frames=%d avg=%.2f ms trimmed=%.2f ms "
			            "(kept %d) worst=%.2f ms"),
			       *Run->Label, Run->Frames, 1000.0 * Run->Accum / Run->Frames,
			       1000.0 * (Run->TrimFrames > 0 ? Run->TrimAccum / Run->TrimFrames : 0.0),
			       Run->TrimFrames, 1000.0 * Run->Worst);
		}
		Run->Accum = 0.0;
		Run->Frames = 0;
		Run->Worst = 0.0;
		Run->TrimAccum = 0.0;
		Run->TrimFrames = 0;
	};
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (PC == nullptr || Pawn == nullptr)
	{
		Run->Next = Now + 0.25;
		return true;
	}
	UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World);
	auto Ground = [World](float X, float Y)
	{
		if (USimSubsystem* Sim = USimSubsystem::Get(World))
		{
			if (Sim->IsRuntimeReady())
			{
				return static_cast<float>(
				    Sim->GetRuntime().GroundHeightCm(FMath::FloorToInt(X / 100.0f),
				                                     FMath::FloorToInt(Y / 100.0f)));
			}
		}
		return 0.0f;
	};

	switch (Run->Stage)
	{
	case 0:
	{
		Run->Anchor = Pawn->GetActorLocation();
		Run->Yaw = PC->GetControlRotation().Yaw;
		Run->EyeHome = FVector(Run->Anchor.X, Run->Anchor.Y,
		                       Ground(Run->Anchor.X, Run->Anchor.Y) + 170.0f);
		VegStagePlayer(World, Run->EyeHome, FRotator(-18.0f, Run->Yaw, 0.0f));
		if (Veg != nullptr)
		{
			Veg->SetEnabled(true);
		}
		Run->Label = TEXT("warmup");
		Run->Next = Now + 2.5;
		Run->Stage = 1;
		return true;
	}
	case 1:
		ReportTimes();
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("world.veg.measure 20"));
			GEngine->Exec(World, TEXT("world.veg.measure 5"));
		}
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[E2bVEG] diag: pawn=(%.0f,%.0f,%.0f) simGround(pawn)=%.0f"),
		       Pawn->GetActorLocation().X, Pawn->GetActorLocation().Y, Pawn->GetActorLocation().Z,
		       Ground(Pawn->GetActorLocation().X, Pawn->GetActorLocation().Y));
		Run->Label = TEXT("grass_2m");
		VegStagePlayer(World, Run->EyeHome, FRotator(-40.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 2.0;
		Run->Stage = 2;
		return true;
	case 2:
		ReportTimes();
		VegShot(TEXT("grass_2m"));
		Run->Label = TEXT("grass_10m");
		VegStagePlayer(World, Run->EyeHome, FRotator(-10.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 1.2;
		Run->Stage = 3;
		return true;
	case 3:
		ReportTimes();
		VegShot(TEXT("grass_10m"));
		Run->Label = TEXT("grass_30m");
		// 15 m up and almost level: the 400 m-4 km impostor treeline only exists near the
		// horizon, and from eye level on a dune the near hill hides it.
		// 120 m up: a dune blocks the horizon from eye level, the impostor treeline lives at
		// 400 m-4 km and only reads from above the local relief.
		VegStagePlayer(World, Run->EyeHome, FRotator(-3.2f, Run->Yaw, 0.0f));
		Run->Next = Now + 1.2;
		Run->Stage = 4;
		return true;
	case 4:
		ReportTimes();
		VegShot(TEXT("grass_30m"));
		Run->Label = TEXT("wide_on");
		VegStagePlayer(World, Run->EyeHome + FVector(0.0f, 0.0f, 900.0f),
		               FRotator(-24.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 2.5;
		Run->Stage = 6;
		return true;
	case 5:
		ReportTimes();
		VegShot(TEXT("veg_wide2"));
		if (Veg != nullptr)
		{
			Veg->LogStats();
			Veg->SetEnabled(false);
		}
		Run->Label = TEXT("wide_off");
		Run->Next = Now + 2.5;
		Run->Stage = 7;
		return true;
	case 6:
		ReportTimes();
		VegShot(TEXT("veg_wide2_off"));
		if (Veg != nullptr)
		{
			Veg->SetEnabled(true);
		}
		Run->Label = TEXT("measure");
		Run->Next = Now + 1.5;
		Run->Stage = 8;
		return true;
	case 7:
		ReportTimes();
		Run->Label.Empty();
		UE_LOG(LogWorldVeg, Display, TEXT("[E2bVEG] E2B_VEG_SHOTS_DONE"));
		Run->Next = Now + 1.0;
		Run->Stage = 9;
		return true;
	default:
	{
		const bool bQuit = Run->bAutoQuit;
		GVegShot.Reset();
		if (bQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.veg.shots"));
		}
		return false;
	}
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegShotsCommand(
    TEXT("world.veg.shots"),
    TEXT("E2b: 植被覆盖截图 veg_near/mid/far/wide + 帧时间 A/B（散射 开/关） world.veg.shots [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FVegShotRun> Run = MakeShared<FVegShotRun>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;
	        GVegShot = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GVegShot.IsValid())
		            {
			            return false;
		            }
		            if (FPlatformTime::Seconds() < GVegShot->StartAt)
		            {
			            return true;
		            }
		            return TickVegShots(Delta);
	            }),
	            0.0f);
        }));

// world.veg.ground <0|1> : terrain macro variation (dirt / dry patches) on or off
static FAutoConsoleCommandWithWorldAndArgs GWorldVegGroundCommand(
    TEXT("world.veg.ground"),
    TEXT("E2b v2: 地形 macro variation（土斑/枯草斑）开关 world.veg.ground <0|1>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World);
	        const bool bOn = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        if (Veg != nullptr)
	        {
		        Veg->bGroundMacro = bOn;
	        }
	        if (World != nullptr)
	        {
		        ApplyGroundMaterial(World, bOn);
	        }
        }));

// ---------------------------------------------------------------------------
// E2b v3 ground workflow: rollback proof + tunable macro variation + slope check
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const GroundMacroMiPath =
    TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_E2a.MI_GroundTerrain_E2a");
const TCHAR* const GroundOriginalMiPath =
    TEXT("/Game/Art/Materials/MI_GroundTerrain.MI_GroundTerrain");

AFactoryWorldView* FindWorldView(UWorld* World)
{
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

void ApplyTerrainMaterial(UWorld* World, UMaterialInterface* Material, const TCHAR* Why)
{
	AFactoryWorldView* View = World != nullptr ? FindWorldView(World) : nullptr;
	if (View == nullptr || Material == nullptr)
	{
		UE_LOG(LogWorldVegGround, Warning, TEXT("[E2bVEG] ground: cannot apply (%s)"), Why);
		return;
	}
	View->SetTerrainMeshMaterial(Material);
	UE_LOG(LogWorldVegGround, Display, TEXT("[E2bVEG] terrain material -> %s (%s)"),
	       *Material->GetPathName(), Why);
}

struct FGroundShot
{
	int32 Stage = 0;
	TWeakObjectPtr<UWorld> World;
	double Next = 0.0;
	double StartAt = 0.0;
	bool bAutoQuit = true;
	FVector Eye = FVector::ZeroVector;
	float Yaw = 0.0f;
	FVector Found = FVector::ZeroVector;
	float ForestWeight = 0.0f;
};

TSharedPtr<FGroundShot> GGroundShot;

void GroundStagePlayer(UWorld* World, const FVector& Location, const FRotator& Rotation)
{
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn != nullptr)
	{
		Pawn->SetActorLocation(Location, false, nullptr, ETeleportType::TeleportPhysics);
		Pawn->SetActorRotation(FRotator(0.0f, Rotation.Yaw, 0.0f));
	}
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
	{
		FactoryPC->CloseMenu();
		FactoryPC->SyncInputMode();
	}
	if (PC != nullptr)
	{
		PC->SetControlRotation(Rotation);
	}
}

void GroundShot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E2bVegShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / E2bVegShotDir /
	                                                       (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[E2bVEG] shot %s -> %s"), Name, *Path);
}

/** three poses: flat ground ~20 m, the near slope, and a 200 m wide view */
void GroundPoses(UWorld* World, FGroundShot& Run, FVector& OutFlat, FVector& OutSlope,
                 FVector& OutWide)
{
	const FVector Forward = FRotator(0.0f, Run.Yaw, 0.0f).Vector();
	OutFlat = Run.Eye;
	OutSlope = Run.Eye;
	OutWide = Run.Eye + FVector(0.0f, 0.0f, 4000.0f);
	(void)Forward;
	(void)World;
}

bool TickGroundShots(float DeltaTime)
{
	FGroundShot* Run = GGroundShot.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GGroundShot.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (PC == nullptr || Pawn == nullptr)
	{
		Run->Next = Now + 0.25;
		return true;
	}
	UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World);
	if (Veg != nullptr)
	{
		Veg->bApplyGround = false;   // the shot command drives the ground explicitly
	}

	FVector Flat(0.0f);
	FVector Slope(0.0f);
	FVector Wide(0.0f);
	GroundPoses(World, *Run, Flat, Slope, Wide);

	switch (Run->Stage)
	{
	case 0:
	{
		const FVector Anchor = Pawn->GetActorLocation();
		float GroundZ = 0.0f;
		if (USimSubsystem* Sim = USimSubsystem::Get(World))
		{
			if (Sim->IsRuntimeReady())
			{
				GroundZ = static_cast<float>(Sim->GetRuntime().GroundHeightCm(
				    FMath::FloorToInt(Anchor.X / 100.0f), FMath::FloorToInt(Anchor.Y / 100.0f)));
			}
		}
		Run->Yaw = PC->GetControlRotation().Yaw;
		Run->Eye = FVector(Anchor.X, Anchor.Y, GroundZ + 170.0f);
		// ROLLBACK: back to the shipped M_Ground instance
		UMaterialInterface* Original =
		    LoadObject<UMaterialInterface>(nullptr, GroundOriginalMiPath);
		ApplyTerrainMaterial(World, Original, TEXT("rollback to MI_GroundTerrain"));
		Run->Next = Now + 1.5;
		Run->Stage = 1;
		return true;
	}
	case 1:
		GroundStagePlayer(World, Flat, FRotator(-8.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 1.0;
		Run->Stage = 2;
		return true;
	case 2:
		GroundShot(TEXT("ground_flat"));
		GroundStagePlayer(World, Slope, FRotator(-16.0f, Run->Yaw + 180.0f, 0.0f));
		Run->Next = Now + 1.0;
		Run->Stage = 3;
		return true;
	case 3:
		GroundShot(TEXT("ground_slope"));
		GroundStagePlayer(World, Wide, FRotator(-14.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 1.2;
		Run->Stage = 4;
		return true;
	case 4:
		GroundShot(TEXT("ground_wide"));
		// now the macro-variation instance, with whatever parameters are baked in
		ApplyTerrainMaterial(World, LoadObject<UMaterialInterface>(nullptr, GroundMacroMiPath),
		                     TEXT("macro variation on"));
		Run->Next = Now + 1.5;
		Run->Stage = 6;
		return true;
	case 5:
		GroundStagePlayer(World, Flat, FRotator(-8.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 1.0;
		Run->Stage = 7;
		return true;
	case 6:
		GroundShot(TEXT("ground2_flat"));
		GroundStagePlayer(World, Slope, FRotator(-16.0f, Run->Yaw + 180.0f, 0.0f));
		Run->Next = Now + 1.0;
		Run->Stage = 8;
		return true;
	case 7:
		GroundShot(TEXT("ground2_slope"));
		GroundStagePlayer(World, Wide, FRotator(-14.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 1.2;
		Run->Stage = 9;
		return true;
	case 8:
		GroundShot(TEXT("ground2_wide"));
		UE_LOG(LogWorldVeg, Display, TEXT("[E2bVEG] E2B_GROUND_SHOTS_DONE"));
		Run->Next = Now + 1.0;
		Run->Stage = 10;
		return true;
	default:
	{
		const bool bQuit = Run->bAutoQuit;
		GGroundShot.Reset();
		if (bQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.veg.groundshots"));
		}
		return false;
	}
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegGroundShotsCommand(
    TEXT("world.veg.groundshots"),
    TEXT("E2b v3: 地面条纹验收（回退材质 3 张 + macro 材质 3 张）world.veg.groundshots [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FGroundShot> Run = MakeShared<FGroundShot>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;
	        GGroundShot = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GGroundShot.IsValid())
		            {
		                return false;
		            }
		            if (FPlatformTime::Seconds() < GGroundShot->StartAt)
		            {
			            return true;
		            }
		            return TickGroundShots(Delta);
	            }),
	            0.0f);
        }));

// world.veg.groundtune <strength> <tileCm> <tile2Cm> <viewTiling> <detailNormal>
// Applies a runtime MID on top of MI_GroundTerrain_E2a so parameter sets can be judged without
// re-saving the asset. viewTiling <= 0 disables the view-tiling term.
static FAutoConsoleCommandWithWorldAndArgs GWorldVegGroundTuneCommand(
    TEXT("world.veg.groundtune"),
    TEXT("E2b v3: 试地面 macro 参数 world.veg.groundtune <strength> <tileCm> <tile2Cm> <viewTiling> <detailNormal>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr || Args.Num() < 5)
	        {
		        return;
	        }
	        UMaterialInterface* Parent =
	            LoadObject<UMaterialInterface>(nullptr, GroundMacroMiPath);
	        if (Parent == nullptr)
	        {
		        return;
	        }
	        UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(
	            Parent, World->GetWorldSettings());
	        const float Strength = FCString::Atof(*Args[0]);
	        const float Tile = FCString::Atof(*Args[1]);
	        const float Tile2 = FCString::Atof(*Args[2]);
	        const float ViewTiling = FCString::Atof(*Args[3]);
	        const float Detail = FCString::Atof(*Args[4]);
	        Mid->SetScalarParameterValue(TEXT("EnableMacroVariation"), 1.0f);
	        Mid->SetScalarParameterValue(TEXT("MacroVariationStrength"), Strength);
	        Mid->SetScalarParameterValue(TEXT("MacroTileCm"), Tile);
	        Mid->SetScalarParameterValue(TEXT("MacroTileCm2"), Tile2);
	        Mid->SetScalarParameterValue(TEXT("EnableViewTiling"), ViewTiling > 0.0f ? 1.0f : 0.0f);
	        Mid->SetScalarParameterValue(TEXT("ViewTilingStrength"), FMath::Max(ViewTiling, 0.0f));
	        Mid->SetScalarParameterValue(TEXT("EnableDetailNormal"), Detail > 0.0f ? 1.0f : 0.0f);
	        Mid->SetScalarParameterValue(TEXT("DetailNormalStrength"), FMath::Max(Detail, 0.0f));
	        ApplyTerrainMaterial(World, Mid, TEXT("groundtune MID"));
	        UE_LOG(LogWorldVegGround, Display,
	               TEXT("[E2bVEG] groundtune strength=%.2f tiles=%.0f/%.0f view=%.2f detail=%.2f"),
	               Strength, Tile, Tile2, ViewTiling, Detail);
        }));

// ---------------------------------------------------------------------------
// world.veg.forestshot : find a real forest patch within 2 km and photograph its treeline
// ---------------------------------------------------------------------------
namespace
{
struct FForestShot
{
	int32 Stage = 0;
	TWeakObjectPtr<UWorld> World;
	double Next = 0.0;
	double StartAt = 0.0;
	bool bAutoQuit = true;
	FVector Camera = FVector::ZeroVector;
	FRotator Look = FRotator::ZeroRotator;
	float Weight = 0.0f;
	FVector Forest = FVector::ZeroVector;
};

TSharedPtr<FForestShot> GForestShot;

bool TickForestShot(float DeltaTime)
{
	FForestShot* Run = GForestShot.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GForestShot.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (PC == nullptr || Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		Run->Next = Now + 0.25;
		return true;
	}
	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	switch (Run->Stage)
	{
	case 0:
	{
		// polar search for the nearest chunk-sized patch that is properly forest
		const FVector Anchor = Pawn->GetActorLocation();
		float Best = 1e9f;
		bool bFound = false;
		for (float Radius = 60000.0f; Radius <= 200000.0f && !bFound; Radius += 10000.0f)
		{
			for (float Angle = 0.0f; Angle < 360.0f; Angle += 12.0f)
			{
				const float Rad = FMath::DegreesToRadians(Angle);
				const FVector Probe =
				    Anchor + FVector(FMath::Cos(Rad), FMath::Sin(Rad), 0.0f) * Radius;
				const World::WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(
				    FMath::FloorToInt(Probe.X / 100.0f), FMath::FloorToInt(Probe.Y / 100.0f));
				if (Weights.Value[1] >= 60 && Radius < Best)
				{
					Best = Radius;
					Run->Forest = Probe;
					Run->Weight = static_cast<float>(Weights.Value[1]);
					bFound = true;
				}
			}
		}
		if (!bFound)
		{
			UE_LOG(LogWorldVeg, Warning, TEXT("[E2bVEG] forestshot: no forest within 2 km"));
			Run->Stage = 10;
			Run->Next = Now + 0.1;
			return true;
		}
		const FVector Back = (Anchor - Run->Forest).GetSafeNormal2D();
		Run->Camera = Run->Forest - Back * 60000.0f;   // stand 600 m in front of the patch
		const float CameraGround = static_cast<float>(
		    Terrain.SampleHeightCm(FMath::FloorToInt(Run->Camera.X / 100.0f),
		                           FMath::FloorToInt(Run->Camera.Y / 100.0f)));
		Run->Camera.Z = CameraGround + 4000.0f;        // 40 m up so the treeline reads as a band
		Run->Look = (Run->Forest + FVector(0.0f, 0.0f, CameraGround) - Run->Camera).Rotation();
		Run->Look.Pitch = -3.0f;
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[E2bVEG] forestshot: forest at (%.0f,%.0f) weight=%.0f, camera at "
		            "(%.0f,%.0f,%.0f) yaw=%.0f"),
		       Run->Forest.X, Run->Forest.Y, Run->Weight, Run->Camera.X, Run->Camera.Y,
		       Run->Camera.Z, Run->Look.Yaw);
		Run->Next = Now + 0.5;
		Run->Stage = 1;
		return true;
	}
	case 1:
	{
		GroundStagePlayer(World, Run->Camera, Run->Look);
		if (UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World))
		{
			Veg->Rebuild(/*bForce=*/true);
		}
		Run->Next = Now + 2.5;
		Run->Stage = 2;
		return true;
	}
	case 2:
		GroundShot(TEXT("veg_far3"));
		Run->Next = Now + 1.0;
		Run->Stage = 3;
		return true;
	default:
	{
		const bool bQuit = Run->bAutoQuit;
		GForestShot.Reset();
		if (bQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.veg.forestshot"));
		}
		return false;
	}
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegForestShotCommand(
    TEXT("world.veg.forestshot"),
    TEXT("E2b v3: 找 2 km 内森林群系并拍 impostor 林线 veg_far3.png world.veg.forestshot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FForestShot> Run = MakeShared<FForestShot>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;
	        GForestShot = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GForestShot.IsValid())
		            {
		                return false;
		            }
		            if (FPlatformTime::Seconds() < GForestShot->StartAt)
		            {
			            return true;
		            }
		            return TickForestShot(Delta);
	            }),
	            0.0f);
        }));

// ---------------------------------------------------------------------------
// E2b v4: world.veg.hovercheck / world.veg.hovershots
// Measures |card bottom - visible surface| over a random sample of the scattered instances.
// Gate from the review: p95 <= 30 cm, max <= 100 cm.
// ---------------------------------------------------------------------------
namespace
{
struct FHoverStats
{
	int32 Samples = 0;
	float Min = 0.0f;
	float Mean = 0.0f;
	float P95 = 0.0f;
	float Max = 0.0f;
	float WorstX = 0.0f;
	float WorstY = 0.0f;
	/** Resolved against real rendered geometry: LOD/near mesh vertices, or a real trace hit. */
	int32 RenderedSurface = 0;
	int32 MeshSurface = 0;
	int32 RaySurface = 0;
	/** No mesh and no collision out there: not evidence, reported separately. */
	int32 Unresolved = 0;
	int32 ImpostorSamples = 0;
	int32 WorstLayer = -1;
	float ImpostorP95 = 0.0f;
	float ImpostorMax = 0.0f;
};

/**
 * E3: measure |card bottom - RENDERED surface|.
 *
 * E2b v4/v5 could not measure this: the trace path returned traced=0..2 of 2000 because the LOD
 * rings have no collision and the near window keeps it to 3x3 chunks. The gate "traced >= 1500"
 * was therefore unreachable. The check now resolves against FRenderedTerrainSampler (the same
 * vertices the placement uses), falls back to a trace only where no mesh exists, and counts
 * those categories separately so the sample size that IS evidence is explicit.
 */
void CollectHoverStats(UWorld* World, int32 Wanted, FHoverStats& Out)
{
	USimSubsystem* Sim = USimSubsystem::Get(World);
	AFactoryVegetationScatter* Actor = nullptr;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		Actor = *It;
		break;
	}
	if (Sim == nullptr || !Sim->IsRuntimeReady() || Actor == nullptr)
	{
		return;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	FRenderedTerrainSampler Rendered;
	Rendered.Build(World);

	TArray<float> Deltas;
	TArray<float> ImpostorDeltas;
	Deltas.Reserve(Wanted);
	const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets = Actor->GetBuckets();
	const int32 Total = Actor->InstanceCount;
	const int32 Stride = FMath::Max(1, Total / FMath::Max(1, Wanted));
	int32 Seen = 0;
	int32 DebugLines = 0;
	for (int32 Index = 0; Index < Buckets.Num(); ++Index)
	{
		const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		if (Bucket == nullptr)
		{
			continue;
		}
		const int32 Layer = static_cast<int32>(GBucketDefs[Index].Layer);
		if (Layer == static_cast<int32>(EVegLayer::NearGeometry))
		{
			continue;   // imported grass meshes carry their own pivot, not a 100 cm card
		}
		const int32 Num = Bucket->GetInstanceCount();
		for (int32 InstanceIndex = 0; InstanceIndex < Num; ++InstanceIndex, ++Seen)
		{
			if (Deltas.Num() + Out.Unresolved >= Wanted)
			{
				break;
			}
			if (Stride > 1 && (Seen % Stride) != 0)
			{
				continue;
			}
			FTransform Transform;
			if (!Bucket->GetInstanceTransform(InstanceIndex, Transform, /*bWorldSpace=*/true))
			{
				continue;
			}
			const FVector Location = Transform.GetLocation();
			const float CardHeightCm = 100.0f * static_cast<float>(Transform.GetScale3D().Y);
			const float Bottom = Location.Z - CardHeightCm * 0.5f;
			const int32 TileX = FMath::FloorToInt(Location.X / 100.0f);
			const int32 TileY = FMath::FloorToInt(Location.Y / 100.0f);

			float Surface = 0.0f;
			const TCHAR* Source = TEXT("mesh");
			if (!Rendered.Sample(Location.X, Location.Y, Surface))
			{
				const float SimZ = static_cast<float>(Runtime.GroundHeightCm(TileX, TileY));
				const float Correction = TraceGroundCorrect(World, Location.X, Location.Y, SimZ, nullptr);
				if (!FMath::IsNearlyZero(Correction))
				{
					Surface = SimZ + Correction;
					Source = TEXT("ray");
					++Out.RaySurface;
				}
				else
				{
					// No mesh lattice and no collision: this sample cannot testify. Counted as
					// unresolved instead of being folded into the distribution (E2b's mistake).
					++Out.Unresolved;
					continue;
				}
			}
			else
			{
				++Out.MeshSurface;
			}
			++Out.RenderedSurface;

			const float Delta = FMath::Abs(Bottom - Surface);
			if (DebugLines < 6)
			{
				++DebugLines;
				UE_LOG(LogWorldVeg, Display,
				       TEXT("[E3HOVER] dbg layer=%d bucket=%d loc=(%.0f,%.0f,%.0f) card=%.1f "
				            "bottom=%.1f surface=%.1f(%s) delta=%.1f"),
				       Layer, Index, Location.X, Location.Y, Location.Z, CardHeightCm, Bottom,
				       Surface, Source, Delta);
			}
			Deltas.Add(Delta);
			if (Layer == static_cast<int32>(EVegLayer::Impostors))
			{
				++Out.ImpostorSamples;
				ImpostorDeltas.Add(Delta);
			}
			if (Delta > Out.Max)
			{
				Out.Max = Delta;
				Out.WorstX = Location.X;
				Out.WorstY = Location.Y;
				Out.WorstLayer = Layer;
			}
		}
	}
	if (Deltas.Num() == 0)
	{
		return;
	}
	Deltas.Sort();
	Out.Samples = Deltas.Num();
	Out.Min = Deltas[0];
	Out.P95 = Deltas[FMath::Clamp(FMath::FloorToInt(Deltas.Num() * 0.95f), 0, Deltas.Num() - 1)];
	double Sum = 0.0;
	for (float Value : Deltas)
	{
		Sum += Value;
	}
	Out.Mean = static_cast<float>(Sum / Deltas.Num());
	if (ImpostorDeltas.Num() > 0)
	{
		ImpostorDeltas.Sort();
		Out.ImpostorP95 = ImpostorDeltas[FMath::Clamp(FMath::FloorToInt(ImpostorDeltas.Num() * 0.95f), 0,
		                                              ImpostorDeltas.Num() - 1)];
		Out.ImpostorMax = ImpostorDeltas.Last();
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E3HOVER] samples=%d |bottom-surface| min=%.1f cm mean=%.1f p95=%.1f max=%.1f cm "
	            "(worst layer=%d at (%.0f,%.0f))"),
	       Out.Samples, Out.Min, Out.Mean, Out.P95, Out.Max, Out.WorstLayer, Out.WorstX, Out.WorstY);
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E3HOVER] rendered=%d (mesh=%d ray=%d) unresolved=%d | impostors: samples=%d "
	            "p95=%.1f max=%.1f cm -> %s"),
	       Out.RenderedSurface, Out.MeshSurface, Out.RaySurface, Out.Unresolved,
	       Out.ImpostorSamples, Out.ImpostorP95, Out.ImpostorMax,
	       (Out.P95 <= 30.0f && Out.Max <= 100.0f && Out.RenderedSurface >= 1500) ? TEXT("PASS")
	                                                                             : TEXT("FAIL"));
}

bool GHoverShotDone = false;

bool TickHoverShots(float)
{
	if (GHoverShotDone)
	{
		return false;
	}
	return true;
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegHoverCheckCommand(
    TEXT("world.veg.hovercheck"),
    TEXT("E3: 抽 N 个实例测 |卡底-渲染地表|（LOD/近景网格顶点，非碰撞）world.veg.hovercheck [samples=4000]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        const int32 Wanted = Args.Num() > 0 ? FMath::Clamp(FCString::Atoi(*Args[0]), 10, 60000) : 4000;
	        FHoverStats Stats;
	        CollectHoverStats(World, Wanted, Stats);
	        if (Stats.Samples == 0)
	        {
		        UE_LOG(LogWorldVeg, Warning, TEXT("[E3HOVER] no scatter instances to sample"));
	        }
        }));

namespace
{
struct FHoverShot
{
	int32 Stage = 0;
	TWeakObjectPtr<UWorld> World;
	double Next = 0.0;
	double StartAt = 0.0;
	bool bAutoQuit = true;
	FVector Eye = FVector::ZeroVector;
	float Yaw = 0.0f;
};

TSharedPtr<FHoverShot> GHoverShot;

bool TickHoverShot(float)
{
	FHoverShot* Run = GHoverShot.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GHoverShot.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (PC == nullptr || Pawn == nullptr)
	{
		Run->Next = Now + 0.25;
		return true;
	}
	switch (Run->Stage)
	{
	case 0:
	{
		const FVector Anchor = Pawn->GetActorLocation();
		float GroundZ = 0.0f;
		if (USimSubsystem* Sim = USimSubsystem::Get(World))
		{
			if (Sim->IsRuntimeReady())
			{
				GroundZ = static_cast<float>(Sim->GetRuntime().GroundHeightCm(
				    FMath::FloorToInt(Anchor.X / 100.0f), FMath::FloorToInt(Anchor.Y / 100.0f)));
			}
		}
		Run->Yaw = PC->GetControlRotation().Yaw;
		Run->Eye = FVector(Anchor.X, Anchor.Y, GroundZ + 170.0f);
		FHoverStats Stats;
		CollectHoverStats(World, 2000, Stats);
		Run->Next = Now + 1.0;
		Run->Stage = 1;
		return true;
	}
	case 1:
		GroundStagePlayer(World, Run->Eye, FRotator(-40.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 1.0;
		Run->Stage = 2;
		return true;
	case 2:
		GroundShot(TEXT("hover_2m"));
		GroundStagePlayer(World, Run->Eye + FVector(0.0f, 0.0f, 300.0f),
		                  FRotator(-18.0f, Run->Yaw + 180.0f, 0.0f));
		Run->Next = Now + 1.2;
		Run->Stage = 3;
		return true;
	case 3:
		GroundShot(TEXT("hover_hill"));
		GroundStagePlayer(World, Run->Eye + FVector(0.0f, 0.0f, 4000.0f),
		                  FRotator(-2.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 1.4;
		Run->Stage = 4;
		return true;
	case 4:
		GroundShot(TEXT("hover_far"));
		UE_LOG(LogWorldVeg, Display, TEXT("[E2bVEG] E2B_HOVER_SHOTS_DONE"));
		Run->Next = Now + 1.0;
		Run->Stage = 6;
		return true;
	default:
	{
		const bool bQuit = Run->bAutoQuit;
		GHoverShot.Reset();
		if (bQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.veg.hovershots"));
		}
		return false;
	}
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegHoverShotsCommand(
    TEXT("world.veg.hovershots"),
    TEXT("E2b v4: 飘空验收 hover_2m / hover_hill / hover_far + hovercheck 数字 world.veg.hovershots [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FHoverShot> Run = MakeShared<FHoverShot>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;
	        GHoverShot = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GHoverShot.IsValid())
		            {
		                return false;
		            }
		            if (FPlatformTime::Seconds() < GHoverShot->StartAt)
		            {
			            return true;
		            }
		            return TickHoverShot(Delta);
	            }),
	            0.0f);
        }));

// ---------------------------------------------------------------------------
// E5: world.veg.propsshots - acceptance evidence for the scanned-prop layer
//
// Three biome poses (forest / slope / river) shot TWICE at the same camera - with the prop
// layer at density 0 ("before", what the world looked like without the S52 scans) and at
// density 1 ("after") - plus a 2-4 m boulder closeup and a frame-time A/B over the same
// window, so the report numbers come from the same frames the images do.
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const E5ShotDir = TEXT("build/e5");

struct FPropShotRun
{
	TWeakObjectPtr<UWorld> World;
	bool bAutoQuit = true;
	int32 Stage = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	FVector Forest = FVector::ZeroVector;
	FVector Slope = FVector::ZeroVector;
	FVector River = FVector::ZeroVector;
	/** E5 round 3: yaw per pose, taken from the terrain gradient (look downhill / along bank). */
	float ForestYaw = 35.0f;
	float SlopeYaw = 35.0f;
	float RiverYaw = 35.0f;
	/** E5 round 4: eye + rotation when the pose frames a real prop instance. */
	FVector SlopeEye = FVector::ZeroVector;
	FVector RiverEye = FVector::ZeroVector;
	FRotator SlopeRot = FRotator::ZeroRotator;
	FRotator RiverRot = FRotator::ZeroRotator;
	FVector Closeup = FVector::ZeroVector;
	FRotator CloseupRot = FRotator::ZeroRotator;
	FString Label;
	double Accum = 0.0;
	double TrimAccum = 0.0;
	double Worst = 0.0;
	int32 Frames = 0;
	int32 TrimFrames = 0;
};

TSharedPtr<FPropShotRun> GPropShot;

void PropShot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E5ShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / E5ShotDir / (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[E5PROPS] shot %s -> %s"), Name, *Path);
}

void PropShotTimes(FPropShotRun* Run)
{
	if (Run->Frames > 0)
	{
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[E5PROPS] frame time %s: frames=%d avg=%.2f ms trimmed=%.2f ms (kept %d) "
		            "worst=%.2f ms"),
		       *Run->Label, Run->Frames, 1000.0 * Run->Accum / Run->Frames,
		       1000.0 * (Run->TrimFrames > 0 ? Run->TrimAccum / Run->TrimFrames : 0.0),
		       Run->TrimFrames, 1000.0 * Run->Worst);
	}
	Run->Accum = 0.0;
	Run->TrimAccum = 0.0;
	Run->Worst = 0.0;
	Run->Frames = 0;
	Run->TrimFrames = 0;
}

/**
 * Eye position + look direction for a ground spot.
 *
 * Round 1 put the camera at simHeight + 220 cm and pointed it at -12 deg; on the slope pose
 * that is INSIDE the hill (the sim surface and the rendered surface disagree by up to 2 m and
 * samples say nothing about a 3 m rise between the eye and the horizon), which is why
 * props_slope.png came out black. This version resolves the RENDERED surface at the spot,
 * stands the camera 1.7 m above it, and then refuses to accept a view whose 30 m forward ray
 * hits terrain: each rejection lifts the eye 2 m (and finally steps back) before giving up.
 */
void PropStageAt(UWorld* World, const FVector& GroundPoint, FRotator Rotation,
                 APlayerController* PC, float EyeHeightCm = 170.0f)
{
	float GroundZ = GroundPoint.Z;
	if (USimSubsystem* Sim = USimSubsystem::Get(World))
	{
		if (Sim->IsRuntimeReady())
		{
			const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
			const float SimZ = static_cast<float>(
			    Runtime.GroundHeightCm(FMath::FloorToInt(GroundPoint.X / 100.0f),
			                           FMath::FloorToInt(GroundPoint.Y / 100.0f)));
			GroundZ = SurfaceZAt(World, Runtime, GroundPoint.X, GroundPoint.Y, SimZ);
		}
	}
	FVector Forward = Rotation.Vector();
	FVector Eye(GroundPoint.X, GroundPoint.Y, GroundZ + EyeHeightCm);
	int32 Attempt = 0;
	for (; Attempt < 5; ++Attempt)
	{
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(E5PropShot), false);
		const bool bBlocked =
		    World->LineTraceSingleByChannel(Hit, Eye, Eye + Forward * 4000.0f, ECC_Visibility, Params);
		if (!bBlocked)
		{
			break;
		}
		// the ground or a prop is in the way: lift and retry, aiming slightly further down so
		// the raised eye still frames ground instead of sky
		Eye.Z += 300.0f;
		Rotation.Pitch = FMath::Clamp(Rotation.Pitch - 4.0f, -50.0f, 0.0f);
		Forward = Rotation.Vector();
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[E5PROPS] staging: 30 m forward ray blocked at (%.0f,%.0f,%.0f) - lifting "
		            "eye to %.0f cm (attempt %d)"),
		       Hit.ImpactPoint.X, Hit.ImpactPoint.Y, Hit.ImpactPoint.Z, Eye.Z, Attempt + 1);
	}
	UE_LOG(LogWorldVeg, Display, TEXT("[E5PROPS] staging: eye=(%.0f,%.0f,%.0f) pitch=%.1f (clear=%d)"),
	       Eye.X, Eye.Y, Eye.Z, Rotation.Pitch, Attempt < 3 ? 1 : 0);
	VegStagePlayer(World, Eye, Rotation);
	if (PC != nullptr)
	{
		PC->SetControlRotation(Rotation);
	}
}

/**
 * Find one ground point per prop family around the player: the spot with the highest support
 * for that family, so the screenshot cannot accidentally frame a meadow that has no props.
 */
void PropShotLocate(UWorld* World, FPropShotRun* Run)
{
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	const FVector Anchor = Pawn != nullptr ? Pawn->GetActorLocation() : FVector::ZeroVector;
	float Best[3] = {-1.0f, -1.0f, -1.0f};
	FVector BestAt[3] = {Anchor, Anchor, Anchor};
	const float RadiusCm = 600000.0f;      // 6 km search
	const float StepCm = 32000.0f;         // 320 m grid
	for (float X = Anchor.X - RadiusCm; X <= Anchor.X + RadiusCm; X += StepCm)
	{
		for (float Y = Anchor.Y - RadiusCm; Y <= Anchor.Y + RadiusCm; Y += StepCm)
		{
			const int32 TileX = FMath::FloorToInt(X / 100.0f);
			const int32 TileY = FMath::FloorToInt(Y / 100.0f);
			const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(TileX, TileY);
			const FPropSupport Support = ComputePropSupport(Terrain, Sample, TileX, TileY);
			const float SlopeT = FMath::Clamp(Sample.SlopeCmPerTile / 110.0f, 0.0f, 1.0f);
			// forest wants support and gentle ground; slope wants support and steep ground;
			// river wants support and a low, flat spot (a bank, not a cliff)
			const float Scores[3] = {
			    Support.Forest * (1.0f - 0.6f * SlopeT),
			    Support.Slope * (0.35f + 0.65f * SlopeT),
			    Support.River * (1.0f - 0.5f * SlopeT)};
			for (int32 Biome = 0; Biome < 3; ++Biome)
			{
				if (Scores[Biome] > Best[Biome])
				{
					Best[Biome] = Scores[Biome];
					BestAt[Biome] = FVector(X, Y, static_cast<float>(Sample.HeightCm));
				}
			}
		}
	}
	// E5 round 3: the camera direction comes from the terrain gradient at the pose, so the
	// slope is framed falling away from the lens and the bank is framed running along the lens.
	auto DownhillYaw = [&Terrain](const FVector& At, float FallbackYaw)
	{
		const int32 Tx = FMath::FloorToInt(At.X / 100.0f);
		const int32 Ty = FMath::FloorToInt(At.Y / 100.0f);
		const float Hx = static_cast<float>(Terrain.SampleHeightCm(Tx + 3, Ty) -
		                                    Terrain.SampleHeightCm(Tx - 3, Ty));
		const float Hy = static_cast<float>(Terrain.SampleHeightCm(Tx, Ty + 3) -
		                                    Terrain.SampleHeightCm(Tx, Ty - 3));
		if (FMath::Abs(Hx) + FMath::Abs(Hy) < 30.0f)
		{
			return FallbackYaw;   // flat: the gradient says nothing, keep the fixed yaw
		}
		return FMath::RadiansToDegrees(FMath::Atan2(-Hy, -Hx));
	};
	Run->Forest = BestAt[0];
	Run->Slope = BestAt[1];
	Run->River = BestAt[2];
	Run->ForestYaw = 35.0f;
	Run->SlopeYaw = DownhillYaw(Run->Slope, 35.0f);
	Run->RiverYaw = DownhillYaw(Run->River, 35.0f);
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E5PROPS] poses: forest=(%.0f,%.0f,%.0f) score=%.2f  slope=(%.0f,%.0f,%.0f) "
	            "score=%.2f  river=(%.0f,%.0f,%.0f) score=%.2f"),
	       Run->Forest.X, Run->Forest.Y, Run->Forest.Z, Best[0], Run->Slope.X, Run->Slope.Y,
	       Run->Slope.Z, Best[1], Run->River.X, Run->River.Y, Run->River.Z, Best[2]);
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E5PROPS] pose yaw: forest=%.0f slope=%.0f river=%.0f"), Run->ForestYaw,
	       Run->SlopeYaw, Run->RiverYaw);
}

/** Aim the closeup camera at the nearest instance of a >2.5 m scanned boulder. */
/**
 * E5 round 4: put the camera a fixed distance from a real instance of `Biome`, looking at it.
 *
 * The nearest instance is used, so the pose follows the scatter instead of second-guessing the
 * terrain. Yaw around the prop is taken from a per-family constant so the three poses do not
 * all look from the same side.
 */
bool PropShotFrameFamily(UWorld* World, FPropShotRun* Run, int32 Biome, float DistanceCm,
                         float HeightCm, FVector& OutEye, FRotator& OutRotation, APawn* Pawn)
{
	AFactoryVegetationScatter* Actor = nullptr;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		Actor = *It;
		break;
	}
	if (Actor == nullptr || Pawn == nullptr)
	{
		return false;
	}
	const FVector Anchor = Pawn->GetActorLocation();
	const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	    Actor->GetBuckets();
	float BestDistance = FLT_MAX;
	FVector BestLocation = FVector::ZeroVector;
	float BestSize = 0.0f;
	for (int32 Index = 0; Index < Buckets.Num(); ++Index)
	{
		const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		if (Bucket == nullptr || GBucketDefs[Index].Layer != EVegLayer::Props)
		{
			continue;
		}
		for (int32 InstanceIndex = 0; InstanceIndex < Bucket->GetInstanceCount(); ++InstanceIndex)
		{
			if (Actor->PropBiomeAt(Index, InstanceIndex) != Biome)
			{
				continue;
			}
			FTransform Transform;
			if (!Bucket->GetInstanceTransform(InstanceIndex, Transform, /*bWorldSpace=*/true))
			{
				continue;
			}
			const FVector Location = Transform.GetLocation();
			const float Distance = static_cast<float>(FVector::Dist2D(Location, Anchor));
			if (Distance < BestDistance)
			{
				BestDistance = Distance;
				BestLocation = Location;
				BestSize = GBucketDefs[Index].PropTargetCm;
			}
		}
	}
	if (BestDistance >= FLT_MAX)
	{
		return false;
	}
	// E5 round 5: try bearings in 45 deg steps and keep the first one whose line of sight from
	// the eye to the prop is clear. Round 4 used a single fixed bearing, so in canyons the eye
	// landed inside the opposite wall and the prop was hidden behind it even though the camera
	// was "pointing at it".
	const FVector Target = BestLocation + FVector(0.0f, 0.0f, BestSize * 0.25f);
	const float BaseBearing = 35.0f + 110.0f * static_cast<float>(Biome);
	bool bFound = false;
	for (int32 Step = 0; Step < 8 && !bFound; ++Step)
	{
		const float BearingDeg = BaseBearing + 45.0f * static_cast<float>(Step);
		const float Rad = FMath::DegreesToRadians(BearingDeg);
		const FVector Flat(FMath::Cos(Rad), FMath::Sin(Rad), 0.0f);
		const FVector Candidate = BestLocation + Flat * DistanceCm + FVector(0.0f, 0.0f, HeightCm);
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(E5PropFrame), false);
		const bool bBlocked = World->LineTraceSingleByChannel(
		    Hit, Candidate, Target, ECC_Visibility, Params);
		if (!bBlocked)
		{
			OutEye = Candidate;
			bFound = true;
			UE_LOG(LogWorldVeg, Display,
			       TEXT("[E5PROPS] framing biome=%d: bearing=%.0f deg clear"), Biome, BearingDeg);
		}
	}
	if (!bFound)
	{
		// every bearing is blocked: lift the first one until the sight line clears
		const float Rad = FMath::DegreesToRadians(BaseBearing);
		const FVector Flat(FMath::Cos(Rad), FMath::Sin(Rad), 0.0f);
		OutEye = BestLocation + Flat * DistanceCm + FVector(0.0f, 0.0f, HeightCm);
		for (int32 Lift = 0; Lift < 6; ++Lift)
		{
			FHitResult Hit;
			FCollisionQueryParams Params(SCENE_QUERY_STAT(E5PropFrame), false);
			if (!World->LineTraceSingleByChannel(Hit, OutEye, Target, ECC_Visibility, Params))
			{
				break;
			}
			OutEye.Z += 400.0f;
		}
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[E5PROPS] framing biome=%d: all bearings blocked, lifted to Z=%.0f"), Biome,
		       OutEye.Z);
	}
	OutRotation = (Target - OutEye).Rotation();
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E5PROPS] framing biome=%d: prop size=%.0f cm at (%.0f,%.0f,%.0f) eye=(%.0f,%.0f,"
	            "%.0f) distance=%.0f cm"),
	       Biome, BestSize, BestLocation.X, BestLocation.Y, BestLocation.Z, OutEye.X, OutEye.Y,
	       OutEye.Z, BestDistance);
	return true;
}

bool PropShotFindCloseup(UWorld* World, FPropShotRun* Run, APlayerController* PC, APawn* Pawn)
{
	AFactoryVegetationScatter* Actor = nullptr;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		Actor = *It;
		break;
	}
	if (Actor == nullptr || Pawn == nullptr)
	{
		return false;
	}
	const FVector Anchor = Pawn->GetActorLocation();
	const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	    Actor->GetBuckets();
	float BestDistance = FLT_MAX;
	FVector BestLocation = FVector::ZeroVector;
	float BestSize = 0.0f;
	for (int32 Index = 0; Index < Buckets.Num(); ++Index)
	{
		const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		if (Bucket == nullptr || GBucketDefs[Index].Layer != EVegLayer::Props)
		{
			continue;
		}
		if (GBucketDefs[Index].PropBiome != 1 || GBucketDefs[Index].PropTargetCm < 250.0f)
		{
			continue;
		}
		for (int32 InstanceIndex = 0; InstanceIndex < Bucket->GetInstanceCount(); ++InstanceIndex)
		{
			FTransform Transform;
			if (!Bucket->GetInstanceTransform(InstanceIndex, Transform, /*bWorldSpace=*/true))
			{
				continue;
			}
			const FVector Location = Transform.GetLocation();
			const float Distance = static_cast<float>(FVector::Dist2D(Location, Anchor));
			if (Distance < BestDistance)
			{
				BestDistance = Distance;
				BestLocation = Location;
				BestSize = GBucketDefs[Index].PropTargetCm;
			}
		}
	}
	if (BestDistance >= FLT_MAX)
	{
		return false;
	}
	const float EyeDistance = FMath::Max(BestSize * 1.35f, 260.0f);
	const FVector Eye(BestLocation.X - EyeDistance * 0.7f, BestLocation.Y - EyeDistance * 0.7f,
	                  BestLocation.Z + BestSize * 0.55f + 60.0f);
	Run->Closeup = Eye;
	Run->CloseupRot = (BestLocation + FVector(0.0f, 0.0f, BestSize * 0.25f) - Eye).Rotation();
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E5PROPS] closeup: boulder size=%.0f cm at (%.0f,%.0f,%.0f) distance=%.0f cm"),
	       BestSize, BestLocation.X, BestLocation.Y, BestLocation.Z, BestDistance);
	return true;
}

bool TickPropShots(float DeltaTime)
{
	FPropShotRun* Run = GPropShot.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GPropShot.Reset();
		return false;
	}
	if (!Run->Label.IsEmpty())
	{
		Run->Accum += DeltaTime;
		++Run->Frames;
		Run->Worst = FMath::Max(Run->Worst, static_cast<double>(DeltaTime));
		if (DeltaTime < 0.05f)
		{
			Run->TrimAccum += DeltaTime;
			++Run->TrimFrames;
		}
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (PC == nullptr || Pawn == nullptr)
	{
		Run->Next = Now + 0.25;
		return true;
	}
	UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World);
	if (Veg == nullptr)
	{
		GPropShot.Reset();
		return false;
	}
	auto SetDensity = [World, Veg](float Scale)
	{
		Veg->PropDensityScale = Scale;
		GEngine->Exec(World, TEXT("world.veg.rebuild"));
	};

	switch (Run->Stage)
	{
	case 0:
		PropShotLocate(World, Run);
		Veg->SetEnabled(true);
		Veg->PropDensityScale = 1.0f;
		PropStageAt(World, Run->Forest, FRotator(-16.0f, Run->ForestYaw, 0.0f), PC, 170.0f);
		GEngine->Exec(World, TEXT("world.veg.rebuild"));
		Run->Label = TEXT("warmup");
		Run->Next = Now + 3.0;
		Run->Stage = 1;
		return true;
	case 1:
		PropShotTimes(Run);
		Run->Label = TEXT("props_on_forest");
		Run->Next = Now + 3.0;
		Run->Stage = 2;
		return true;
	case 2:
		PropShotTimes(Run);
		GEngine->Exec(World, TEXT("world.veg.props 64"));
		PropShot(TEXT("props_forest"));
		SetDensity(0.0f);
		Run->Label = TEXT("props_off_forest");
		Run->Next = Now + 2.5;
		Run->Stage = 3;
		return true;
	case 3:
		PropShotTimes(Run);
		PropShot(TEXT("props_forest_before"));
		SetDensity(1.0f);
		// move to the slope area FIRST, rebuild there, and only then look for a slope prop
		PropStageAt(World, Run->Slope, FRotator(-20.0f, Run->SlopeYaw, 0.0f), PC, 350.0f);
		Run->Label.Empty();
		Run->Next = Now + 2.2;
		Run->Stage = 4;
		return true;
	case 4:
		GEngine->Exec(World, TEXT("world.veg.rebuild"));
		if (PropShotFrameFamily(World, Run, 1, 1100.0f, 320.0f, Run->SlopeEye, Run->SlopeRot,
		                        Pawn))
		{
			// NO obstruction retry here: the framed prop IS the thing in front of the lens, so
			// the 40 m ray always "hits" and round 4 lifted the camera 15 m + pitched 20 deg
			// off target (props_slope.png became a canyon panorama).
			VegStagePlayer(World, Run->SlopeEye, Run->SlopeRot);
			PC->SetControlRotation(Run->SlopeRot);
		}
		Run->Next = Now + 1.6;
		Run->Stage = 6;
		return true;
	case 5:
		GEngine->Exec(World, TEXT("world.veg.props 64"));
		PropShot(TEXT("props_slope"));
		SetDensity(0.0f);
		Run->Next = Now + 1.8;
		Run->Stage = 7;
		return true;
	case 6:
		PropShot(TEXT("props_slope_before"));
		SetDensity(1.0f);
		// same recipe for the river bank: arrive, rebuild, then frame a real pebble/moss instance
		PropStageAt(World, Run->River, FRotator(-26.0f, Run->RiverYaw, 0.0f), PC, 450.0f);
		Run->Next = Now + 2.2;
		Run->Stage = 8;
		return true;
	case 7:
		GEngine->Exec(World, TEXT("world.veg.rebuild"));
		if (PropShotFrameFamily(World, Run, 2, 850.0f, 260.0f, Run->RiverEye, Run->RiverRot,
		                        Pawn))
		{
			VegStagePlayer(World, Run->RiverEye, Run->RiverRot);
			PC->SetControlRotation(Run->RiverRot);
		}
		Run->Next = Now + 1.6;
		Run->Stage = 9;
		return true;
	case 8:
		GEngine->Exec(World, TEXT("world.veg.props 64"));
		PropShot(TEXT("props_river"));
		SetDensity(0.0f);
		Run->Next = Now + 1.8;
		Run->Stage = 10;
		return true;
	case 9:
		PropShot(TEXT("props_river_before"));
		SetDensity(1.0f);
		Veg->PropDensityScale = 1.0f;
		GEngine->Exec(World, TEXT("world.veg.rebuild"));
		Run->Next = Now + 2.0;
		Run->Stage = 11;
		return true;
	case 10:
		if (!PropShotFindCloseup(World, Run, PC, Pawn))
		{
			UE_LOG(LogWorldVeg, Warning, TEXT("[E5PROPS] no boulder instance for the closeup"));
			GPropShot.Reset();
			if (Run->bAutoQuit)
			{
				FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.veg.propsshots"));
			}
			return false;
		}
		VegStagePlayer(World, Run->Closeup, Run->CloseupRot);
		PC->SetControlRotation(Run->CloseupRot);
		Run->Next = Now + 2.5;
		Run->Stage = 12;
		return true;
	case 11:
		GEngine->Exec(World, TEXT("world.veg.props 64"));
		PropShot(TEXT("props_closeup"));
		GEngine->Exec(World, TEXT("world.veg.stats"));
		Run->Next = Now + 2.0;
		Run->Stage = 13;
		return true;
	default:
		break;
	}
	GPropShot.Reset();
	if (Run->bAutoQuit)
	{
		UE_LOG(LogWorldVeg, Display, TEXT("[E5PROPS] propsshots done"));
		FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.veg.propsshots"));
	}
	return false;
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegPropsShotsCommand(
    TEXT("world.veg.propsshots"),
    TEXT("E5: 扫描道具验收截图（森林/山坡/河岸 before+after、巨石特写、帧时间 A/B）"
         " world.veg.propsshots [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FPropShotRun> Run = MakeShared<FPropShotRun>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 6.0;
	        GPropShot = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GPropShot.IsValid())
		            {
			            return false;
		            }
		            if (FPlatformTime::Seconds() < GPropShot->StartAt)
		            {
			            return true;
		            }
		            return TickPropShots(Delta);
	            }),
	            0.0f);
        }));

// ---------------------------------------------------------------------------
// E6: world.veg.e6shots - before/after evidence for the E6 ground-material fix.
//
// One run, one fixed camera per pose. Each pose is shot twice from the SAME frame:
//   * desert + slope pose: the pre-E6 material snapshot MI_GroundTerrain_S50_E6Before vs the
//     shipped E6 MI_GroundTerrain_S50 (no asset is rebuilt between the two frames);
//   * moss pose: world.veg.mossblend 0 (raw E5 placement) vs 1 (sunk / shrunk / slope-aligned).
// Frame time is sampled over the desert pose with both materials, same window length, so the
// GPU cost of the extra layers + triplanar projection is measured on the same pixels.
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const E6ShotDir = TEXT("build/e6");
const TCHAR* const E6BeforeMiPath =
    TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_S50_E6Before."
         "MI_GroundTerrain_S50_E6Before");
const TCHAR* const E6AfterMiPath =
    TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_S50.MI_GroundTerrain_S50");

struct FE6Run
{
	TWeakObjectPtr<UWorld> World;
	bool bAutoQuit = true;
	int32 Stage = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	bool bHasDesert = false;
	bool bHasSlope = false;
	bool bHasMoss = false;
	FVector Anchor = FVector::ZeroVector;
	FVector Desert = FVector::ZeroVector;
	FVector Slope = FVector::ZeroVector;
	float DesertYaw = 35.0f;
	float SlopeYaw = 35.0f;
	FVector MossEye = FVector::ZeroVector;
	FRotator MossRot = FRotator::ZeroRotator;
	FVector SlopeEye = FVector::ZeroVector;
	FRotator SlopeRot = FRotator::ZeroRotator;
	int32 MossBucketIndex = INDEX_NONE;
	FString Label;
	double Accum = 0.0;
	double TrimAccum = 0.0;
	double Worst = 0.0;
	int32 Frames = 0;
	int32 TrimFrames = 0;
};

TSharedPtr<FE6Run> GE6Run;

void E6Shot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E6ShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / E6ShotDir / (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[E6] shot %s -> %s"), Name, *Path);
}

void E6Times(FE6Run* Run)
{
	if (Run->Frames > 0)
	{
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[E6] frametime %s: frames=%d avg=%.2f ms trimmed=%.2f ms (kept %d) "
		            "worst=%.2f ms"),
		       *Run->Label, Run->Frames, 1000.0 * Run->Accum / Run->Frames,
		       1000.0 * (Run->TrimFrames > 0 ? Run->TrimAccum / Run->TrimFrames : 0.0),
		       Run->TrimFrames, 1000.0 * Run->Worst);
	}
	Run->Accum = 0.0;
	Run->TrimAccum = 0.0;
	Run->Worst = 0.0;
	Run->Frames = 0;
	Run->TrimFrames = 0;
}

void E6ApplyGround(UWorld* World, const TCHAR* Path, const TCHAR* Why)
{
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, Path);
	AFactoryWorldView* View = FindWorldView(World);
	if (Material == nullptr || View == nullptr)
	{
		UE_LOG(LogWorldVeg, Warning, TEXT("[E6] ground apply failed (%s): mat=%d view=%d"), Why,
		       Material != nullptr ? 1 : 0, View != nullptr ? 1 : 0);
		return;
	}
	View->SetTerrainMeshMaterial(Material);
	UE_LOG(LogWorldVeg, Display, TEXT("[E6] ground -> %s (%s)"), *Material->GetPathName(), Why);
}

/** Yaw that looks down the local gradient (the face falls away from the lens). */
float E6DownhillYaw(const World::WorldGen::TerrainGenerator& Terrain, int32 Tx, int32 Ty,
                    float Fallback)
{
	const float Hx =
	    static_cast<float>(Terrain.SampleHeightCm(Tx + 3, Ty) - Terrain.SampleHeightCm(Tx - 3, Ty));
	const float Hy =
	    static_cast<float>(Terrain.SampleHeightCm(Tx, Ty + 3) - Terrain.SampleHeightCm(Tx, Ty - 3));
	if (FMath::Abs(Hx) + FMath::Abs(Hy) < 30.0f)
	{
		return Fallback;
	}
	return FMath::RadiansToDegrees(FMath::Atan2(-Hy, -Hx));
}

/**
 * Pick one desert/arid focal point (flat, low, so the old wet band is exercised), one arid
 * slope in the 30-45 deg class, and the nearest moss ground decal.
 */
bool E6Locate(UWorld* World, FE6Run* Run)
{
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	const FVector Anchor = Pawn != nullptr ? Pawn->GetActorLocation() : FVector::ZeroVector;
	Run->Anchor = Anchor;

	float BestFlat = -1.0f;
	float BestSlope = -1.0f;
	FVector FlatAt = Anchor;
	FVector SlopeAt = Anchor;
	int32 FlatTx = 0, FlatTy = 0;
	const float RadiusCm = 1200000.0f;   // 12 km: the arid region can be far from spawn
	const float StepCm = 32000.0f;
	for (float X = Anchor.X - RadiusCm; X <= Anchor.X + RadiusCm; X += StepCm)
	{
		for (float Y = Anchor.Y - RadiusCm; Y <= Anchor.Y + RadiusCm; Y += StepCm)
		{
			const int32 Tx = FMath::FloorToInt(X / 100.0f);
			const int32 Ty = FMath::FloorToInt(Y / 100.0f);
			const World::WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(Tx, Ty);
			const float Desert =
			    static_cast<float>(Weights[World::WorldGen::Biome::Desert]) / 255.0f;
			const float Alpine =
			    static_cast<float>(Weights[World::WorldGen::Biome::Alpine]) / 255.0f;
			// E6: the panel must be shot ON arid ground, not on the grassy plain at its edge
			// (that plain is legitimately green and made every earlier pose a no-op).
			const float Arid = FMath::Max(Desert, Alpine * 0.85f);
			if (Arid < 0.32f)
			{
				continue;
			}
			const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(Tx, Ty);
			const float SlopeT = FMath::Clamp(Sample.SlopeCmPerTile / 110.0f, 0.0f, 1.0f);
			const float LowT = FMath::Clamp(1.0f - Sample.HeightCm / 1500.0f, 0.0f, 1.0f);
			const float FlatScore = Arid * (1.0f - 0.85f * SlopeT) * (0.55f + 0.45f * LowT);
			const float SlopeScore = Arid * SlopeT;
			if (FlatScore > BestFlat)
			{
				BestFlat = FlatScore;
				FlatAt = FVector(X, Y, static_cast<float>(Sample.HeightCm));
				FlatTx = Tx;
				FlatTy = Ty;
			}
			if (SlopeScore > BestSlope && SlopeT > 0.25f && SlopeT < 0.85f)
			{
				BestSlope = SlopeScore;
				SlopeAt = FVector(X, Y, static_cast<float>(Sample.HeightCm));
			}
		}
	}
	Run->bHasDesert = BestFlat > 0.0f && BestFlat > 0.12f;
	Run->bHasSlope = BestSlope > 0.0f;
	// E6: a slope shot is only readable in the same light as the desert panels, so re-search
	// for a 30-45 deg face within 600 m of the desert point and prefer that pose.
	if (Run->bHasDesert)
	{
		float BestNear = -1.0f;
		FVector NearAt = SlopeAt;
		for (float X = FlatAt.X - 30000.0f; X <= FlatAt.X + 30000.0f; X += 2000.0f)
		{
			for (float Y = FlatAt.Y - 30000.0f; Y <= FlatAt.Y + 30000.0f; Y += 2000.0f)
			{
				const int32 Tx = FMath::FloorToInt(X / 100.0f);
				const int32 Ty = FMath::FloorToInt(Y / 100.0f);
				const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(Tx, Ty);
				const float SlopeT = FMath::Clamp(Sample.SlopeCmPerTile / 110.0f, 0.0f, 1.0f);
				if (SlopeT < 0.28f || SlopeT > 0.85f)
				{
					continue;
				}
				const World::WorldGen::BiomeWeights SlopeWeights =
				    Terrain.SampleBiomeWeights(Tx, Ty);
				const float SlopeArid =
				    FMath::Max(static_cast<float>(
				                   SlopeWeights[World::WorldGen::Biome::Desert]) / 255.0f,
				               static_cast<float>(
				                   SlopeWeights[World::WorldGen::Biome::Alpine]) / 255.0f * 0.85f);
				if (SlopeArid < 0.25f)
				{
					continue;
				}
				const float Score = SlopeT * (1.0f - 0.3f * FMath::Abs(SlopeT - 0.5f));
				if (Score > BestNear)
				{
					BestNear = Score;
					NearAt = FVector(X, Y, static_cast<float>(Sample.HeightCm));
				}
			}
		}
		if (BestNear > 0.0f)
		{
			SlopeAt = NearAt;
			BestSlope = BestNear;
			Run->bHasSlope = true;
		}
	}
	if (!Run->bHasDesert && Run->bHasSlope)
	{
		// no flat arid basin in range: shoot the arid slope point as the ground pose anyway,
		// the before/after material comparison is what the desert panel is for.
		UE_LOG(LogWorldVeg, Warning,
		       TEXT("[E6] no flat arid basin in 12 km - using the slope point as ground pose"));
		Run->Desert = Run->Slope;
		Run->DesertYaw = Run->SlopeYaw;
		Run->bHasDesert = true;
	}
	Run->Desert = FlatAt;
	Run->Slope = SlopeAt;
	Run->DesertYaw = E6DownhillYaw(Terrain, FlatTx, FlatTy, 35.0f);
	const int32 SlopeTx = FMath::FloorToInt(SlopeAt.X / 100.0f);
	const int32 SlopeTy = FMath::FloorToInt(SlopeAt.Y / 100.0f);
	Run->SlopeYaw = E6DownhillYaw(Terrain, SlopeTx, SlopeTy, 35.0f);
	// E6 slope close-up: stand 12 m DOWNHILL of the chosen 30-45 deg point and look back up at
	// the face, so the face fills the frame instead of being a thin band along the horizon.
	{
		const float Hx = static_cast<float>(Terrain.SampleHeightCm(SlopeTx + 2, SlopeTy) -
		                                    Terrain.SampleHeightCm(SlopeTx - 2, SlopeTy));
		const float Hy = static_cast<float>(Terrain.SampleHeightCm(SlopeTx, SlopeTy + 2) -
		                                    Terrain.SampleHeightCm(SlopeTx, SlopeTy - 2));
		FVector Uphill(Hx, Hy, 0.0f);
		Uphill = Uphill.GetSafeNormal();
		if (Uphill.IsNearlyZero())
		{
			Uphill = FRotator(0.0f, Run->SlopeYaw, 0.0f).Vector();
		}
		const FVector EyeXY = SlopeAt - Uphill * 1200.0f;
		float GroundZ = static_cast<float>(Terrain.SampleHeightCm(
		    FMath::FloorToInt(EyeXY.X / 100.0f), FMath::FloorToInt(EyeXY.Y / 100.0f)));
		if (const USimSubsystem* SimLocal = USimSubsystem::Get(World))
		{
			if (SimLocal->IsRuntimeReady())
			{
				GroundZ = SurfaceZAt(World, SimLocal->GetRuntime(), EyeXY.X, EyeXY.Y, GroundZ);
			}
		}
		Run->SlopeEye = FVector(EyeXY.X, EyeXY.Y, GroundZ + 300.0f);
		Run->SlopeRot = (SlopeAt + FVector(0.0f, 0.0f, 150.0f) - Run->SlopeEye).Rotation();
	}

	// moss ground decal: nearest instance of a bGroundDecal bucket
	float BestDist = FLT_MAX;
	FVector MossAt = FVector::ZeroVector;
	AFactoryVegetationScatter* Actor = nullptr;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		Actor = *It;
		break;
	}
	if (Actor != nullptr)
	{
		const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
		    Actor->GetBuckets();
		for (int32 Index = 0; Index < Buckets.Num() && Index < GBucketCount; ++Index)
		{
			const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
			if (Bucket == nullptr || GBucketDefs[Index].Layer != EVegLayer::Props ||
			    !GBucketDefs[Index].bGroundDecal)
			{
				continue;
			}
			for (int32 InstanceIndex = 0; InstanceIndex < Bucket->GetInstanceCount();
			     ++InstanceIndex)
			{
				FTransform Transform;
				if (!Bucket->GetInstanceTransform(InstanceIndex, Transform,
				                                  /*bWorldSpace=*/true))
				{
					continue;
				}
				const FVector At = Transform.GetLocation();
				const float Dist = static_cast<float>(FVector::Dist2D(At, Anchor));
				const float DistDesert = static_cast<float>(FVector::Dist2D(At, FlatAt));
				// take the patch CLOSEST TO THE DESERT POSE: that area is the sunlit one, and a
				// moss panel shot under a forest canopy cannot show its rim (the first attempts
				// were all shadow). Dist is only the tie-breaker.
				const float Score = DistDesert * 1000.0f + Dist;
				if (Score < BestDist)
				{
					BestDist = Score;
					MossAt = At;
					Run->MossBucketIndex = Index;
				}
			}
		}
	}
	if (BestDist < FLT_MAX)
	{
		Run->bHasMoss = true;
		// Look at the patch from the side the player stands on (that ground is known clear,
		// the first attempt aimed through a tree-root prop and framed the root instead).
		FVector Dir(Anchor.X - MossAt.X, Anchor.Y - MossAt.Y, 0.0f);
		Dir = Dir.GetSafeNormal();
		if (Dir.IsNearlyZero())
		{
			Dir = FVector(-0.7071, -0.7071, 0.0);
		}
		// pick the first of 8 approach directions whose sight line to the patch is clear:
		// moss grows under trees, and a trunk 40 cm from the lens is not evidence
		const FVector Target = MossAt + FVector(0.0f, 0.0f, 15.0f);
		FVector BestEye = MossAt + Dir * 240.0 + FVector(0.0f, 0.0f, 235.0f);
		for (int32 Attempt = 0; Attempt < 8; ++Attempt)
		{
			const float Angle = FMath::DegreesToRadians(static_cast<float>(Attempt) * 45.0f);
			const FVector Candidate(FMath::Cos(Angle) * Dir.X - FMath::Sin(Angle) * Dir.Y,
			                       FMath::Sin(Angle) * Dir.X + FMath::Cos(Angle) * Dir.Y, 0.0f);
			const FVector Eye = MossAt + Candidate * 240.0 + FVector(0.0f, 0.0f, 235.0f);
			FHitResult Hit;
			FCollisionQueryParams Params(SCENE_QUERY_STAT(E6Moss), false);
			const float Length = static_cast<float>(FVector::Dist(Eye, Target));
			const bool bBlocked = World->LineTraceSingleByChannel(Hit, Eye, Target,
			                                                      ECC_Visibility, Params);
			if (!bBlocked || Hit.Distance > Length - 70.0f)
			{
				BestEye = Eye;
				break;
			}
		}
		Run->MossEye = BestEye;
		Run->MossRot = (Target - Run->MossEye).Rotation();
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E6] poses: desert=(%.0f,%.0f,%.0f) score=%.2f yaw=%.0f  slope=(%.0f,%.0f,%.0f) "
	            "score=%.2f yaw=%.0f  moss=(%.0f,%.0f,%.0f) pick=%.0f"),
	       Run->Desert.X, Run->Desert.Y, Run->Desert.Z, BestFlat, Run->DesertYaw, Run->Slope.X,
	       Run->Slope.Y, Run->Slope.Z, BestSlope, Run->SlopeYaw, MossAt.X, MossAt.Y, MossAt.Z,
	       BestDist < FLT_MAX ? BestDist : -1.0f);
	return Run->bHasDesert;
}

/**
 * E6 moss panel: hide every OTHER scanned-prop bucket while the moss close-up is shot. Other
 * props (a boulder, a root) can lie between the lens and the patch, and a patch that is not
 * identifiable is not evidence. The terrain, the vegetation cards and the moss stay visible.
 */
void E6IsolateMoss(UWorld* World, int32 MossBucket, bool bIsolate)
{
	AFactoryVegetationScatter* Actor = nullptr;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		Actor = *It;
		break;
	}
	if (Actor == nullptr)
	{
		return;
	}
	const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	    Actor->GetBuckets();
	for (int32 Index = 0; Index < Buckets.Num() && Index < GBucketCount; ++Index)
	{
		if (Buckets[Index] == nullptr || GBucketDefs[Index].Layer != EVegLayer::Props)
		{
			continue;
		}
		const bool bVisible = !bIsolate || Index == MossBucket;
		Buckets[Index]->SetVisibility(bVisible, /*bPropagateToChildren=*/true);
	}
	UE_LOG(LogWorldVeg, Display, TEXT("[E6] moss isolation %s (bucket %d)"),
	       bIsolate ? TEXT("on") : TEXT("off"), MossBucket);
}

bool TickE6Shots(float DeltaTime)
{
	FE6Run* Run = GE6Run.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GE6Run.Reset();
		return false;
	}
	if (!Run->Label.IsEmpty())
	{
		Run->Accum += DeltaTime;
		++Run->Frames;
		Run->Worst = FMath::Max(Run->Worst, static_cast<double>(DeltaTime));
		if (DeltaTime < 0.05f)
		{
			Run->TrimAccum += DeltaTime;
			++Run->TrimFrames;
		}
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (PC == nullptr || Pawn == nullptr)
	{
		Run->Next = Now + 0.25;
		return true;
	}
	UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World);
	if (Veg != nullptr)
	{
		Veg->bApplyGround = false;   // this command drives the terrain material explicitly
	}

	auto MoveTo = [World, PC](const FVector& Where, const FRotator& Rotation, float EyeHeightCm)
	{
		PropStageAt(World, Where, Rotation, PC, EyeHeightCm);
		if (PC != nullptr)
		{
			PC->SetControlRotation(Rotation);
		}
	};
	auto SetMossBlend = [World](bool bOn)
	{
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("world.veg.mossblend"));
		if (Var != nullptr)
		{
			Var->Set(bOn ? 1 : 0, ECVF_SetByCode);
		}
		GEngine->Exec(World, TEXT("world.veg.rebuild"));
	};

	switch (Run->Stage)
	{
	case 0:
		if (!E6Locate(World, Run))
		{
			UE_LOG(LogWorldVeg, Warning,
			       TEXT("[E6] no arid focal point found - aborting the shot run"));
			GE6Run.Reset();
			if (Run->bAutoQuit)
			{
				FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.veg.e6shots"));
			}
			return false;
		}
		E6ApplyGround(World, E6BeforeMiPath, TEXT("before snapshot"));
		MoveTo(Run->Desert, FRotator(-8.0f, Run->DesertYaw, 0.0f), 170.0f);
		Run->Label = TEXT("warmup");
		Run->Next = Now + 3.5;
		Run->Stage = 1;
		return true;
	case 1:
		Run->Label = TEXT("desert_before");
		E6Shot(TEXT("e6_desert_before"));
		Run->Next = Now + 2.6;
		Run->Stage = 2;
		return true;
	case 2:
		E6Times(Run);
		E6ApplyGround(World, E6AfterMiPath, TEXT("E6 material"));
		Run->Next = Now + 1.8;
		Run->Stage = 3;
		return true;
	case 3:
		Run->Label = TEXT("desert_after");
		E6Shot(TEXT("e6_desert_after"));
		Run->Next = Now + 2.6;
		Run->Stage = 4;
		return true;
	case 4:
		E6Times(Run);
		// still the E6 material: shoot the slope BEFORE switching back, so the two slope
		// panels only differ by the material. A 0.4 s flush stage follows every shot before
		// the camera / material changes: the screenshot is captured on the next frame, and
		// teleporting in the same tick used to put the wrong view into the PNG.
		VegStagePlayer(World, Run->SlopeEye, Run->SlopeRot);
		PC->SetControlRotation(Run->SlopeRot);
		Run->Next = Now + 2.0;
		Run->Stage = 6;
		return true;
	case 5:
		VegStagePlayer(World, Run->SlopeEye, Run->SlopeRot);
		PC->SetControlRotation(Run->SlopeRot);
		E6Shot(TEXT("e6_slope_after"));
		Run->Next = Now + 0.4;
		Run->Stage = 7;
		return true;
	case 6:
		E6ApplyGround(World, E6BeforeMiPath, TEXT("before snapshot"));
		Run->Next = Now + 1.6;
		Run->Stage = 8;
		return true;
	case 7:
		VegStagePlayer(World, Run->SlopeEye, Run->SlopeRot);
		PC->SetControlRotation(Run->SlopeRot);
		E6Shot(TEXT("e6_slope_before"));
		Run->Next = Now + 0.4;
		Run->Stage = 9;
		return true;
	case 8:
		if (!Run->bHasMoss)
		{
			UE_LOG(LogWorldVeg, Warning, TEXT("[E6] no moss decal instance in range"));
			Run->Next = Now + 0.2;
			Run->Stage = 13;
			return true;
		}
		SetMossBlend(false);
		E6IsolateMoss(World, Run->MossBucketIndex, true);
		VegStagePlayer(World, Run->MossEye, Run->MossRot);
		PC->SetControlRotation(Run->MossRot);
		Run->Next = Now + 2.2;
		Run->Stage = 10;
		return true;
	case 9:
		E6Shot(TEXT("e6_moss_before"));
		Run->Next = Now + 0.4;
		Run->Stage = 11;
		return true;
	case 10:
		SetMossBlend(true);
		E6IsolateMoss(World, Run->MossBucketIndex, true);
		VegStagePlayer(World, Run->MossEye, Run->MossRot);
		PC->SetControlRotation(Run->MossRot);
		Run->Next = Now + 2.2;
		Run->Stage = 12;
		return true;
	case 11:
		E6Shot(TEXT("e6_moss_after"));
		E6IsolateMoss(World, Run->MossBucketIndex, false);
		Run->Next = Now + 0.4;
		Run->Stage = 13;
		return true;
	case 12:
		// reverse order frame-time check: apply E6 first on a settled camera, then the old one,
		// so the first window of the run cannot flatter either material with streaming work
		MoveTo(Run->Desert, FRotator(-8.0f, Run->DesertYaw, 0.0f), 170.0f);
		E6ApplyGround(World, E6AfterMiPath, TEXT("E6 material (reverse-order timing)"));
		Run->Next = Now + 3.0;
		Run->Stage = 13;
		return true;
	case 13:
		Run->Label = TEXT("desert_after2");
		E6Shot(TEXT("e6_desert_after2"));
		Run->Next = Now + 2.6;
		Run->Stage = 14;
		return true;
	case 14:
		E6Times(Run);
		E6ApplyGround(World, E6BeforeMiPath, TEXT("before snapshot (reverse-order timing)"));
		Run->Next = Now + 1.8;
		Run->Stage = 15;
		return true;
	case 15:
		Run->Label = TEXT("desert_before2");
		E6Shot(TEXT("e6_desert_before2"));
		Run->Next = Now + 2.6;
		Run->Stage = 16;
		return true;
	case 16:
		E6Times(Run);
		GEngine->Exec(World, TEXT("world.veg.stats"));
		Run->Next = Now + 0.4;
		Run->Stage = 17;
		return true;
	default:
		break;
	}
	GE6Run.Reset();
	if (Run->bAutoQuit)
	{
		UE_LOG(LogWorldVeg, Display, TEXT("[E6] e6shots done"));
		FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.veg.e6shots"));
	}
	return false;
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegE6ShotsCommand(
    TEXT("world.veg.e6shots"),
    TEXT("E6: terrain material + moss decal A/B evidence into build/e6 (same camera per pose)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FE6Run> Run = MakeShared<FE6Run>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 6.0;
	        GE6Run = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GE6Run.IsValid())
		            {
			            return false;
		            }
		            if (FPlatformTime::Seconds() < GE6Run->StartAt)
		            {
			            return true;
		            }
		            return TickE6Shots(Delta);
	            }),
	            0.0f);
        }));

// ---------------------------------------------------------------------------
// E7: world.e7shots - evidence for "石头半埋 + 聚簇" and "绿树加密 + 无枯树".
//
// One run, five poses, all found at runtime (never a guessed tile):
//   rocks_buried.png : a real stone instance framed from 4 m, eye 1.3 m - the burial and its
//                      contact shadow are the subject.
//   rocks_cluster.png: the densest stone cluster within the prop radius, framed from 12 m,
//                      eye 3.2 m - reads as 4-8 stones in one place instead of a lone rock.
//   trees_forest.png : inside the best forest patch found within 6 km, eye level.
//   trees_far.png    : same spot, eye 40 m, looking level - the 400 m-4 km impostor treeline.
//   trees_dense.png  : the plains/forest transition with the highest plains x forest weight,
//                      30 m from the tree line, so the extra trees read against open grass.
// Frame time is sampled over two 3 s windows at the forest pose, same camera, so the report
// numbers come from the same frames the images do.
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const E7ShotDir = TEXT("build/e7");

struct FE7Run
{
	TWeakObjectPtr<UWorld> World;
	bool bAutoQuit = true;
	int32 Stage = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	FPropShotRun Props;
	FVector Plains = FVector::ZeroVector;
	float PlainsYaw = 35.0f;
	FVector RockEye = FVector::ZeroVector;
	FRotator RockRot = FRotator::ZeroRotator;
	FVector ClusterEye = FVector::ZeroVector;
	FRotator ClusterRot = FRotator::ZeroRotator;
	FVector ForestEye = FVector::ZeroVector;
	FRotator ForestRot = FRotator::ZeroRotator;
	FString Label;
	double Accum = 0.0;
	double TrimAccum = 0.0;
	double Worst = 0.0;
	int32 Frames = 0;
	int32 TrimFrames = 0;
};

TSharedPtr<FE7Run> GE7Run;

void E7Shot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E7ShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / E7ShotDir / (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[E7] shot %s -> %s"), Name, *Path);
}

void E7Times(FE7Run* Run)
{
	if (Run->Frames > 0)
	{
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[E7] frametime %s: frames=%d avg=%.2f ms trimmed=%.2f ms (kept %d) "
		            "worst=%.2f ms"),
		       *Run->Label, Run->Frames, 1000.0 * Run->Accum / Run->Frames,
		       1000.0 * (Run->TrimFrames > 0 ? Run->TrimAccum / Run->TrimFrames : 0.0),
		       Run->TrimFrames, 1000.0 * Run->Worst);
	}
	Run->Accum = 0.0;
	Run->TrimAccum = 0.0;
	Run->Worst = 0.0;
	Run->Frames = 0;
	Run->TrimFrames = 0;
}

/**
 * The densest stone cluster near the anchor: the stone with the most neighbours inside 5 m.
 * Returns the centre, the piece count and the widest spread, so the log states the number the
 * image is supposed to show.
 */
bool E7FindCluster(UWorld* World, const FVector& Anchor, FVector& OutCenter, int32& OutPieces,
                   float& OutSpreadCm, float& OutMaxSize)
{
	AFactoryVegetationScatter* Actor = nullptr;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		Actor = *It;
		break;
	}
	if (Actor == nullptr)
	{
		return false;
	}
	const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	    Actor->GetBuckets();
	struct FE7Stone
	{
		FVector Loc = FVector::ZeroVector;
		float Size = 0.0f;
	};
	TArray<FE7Stone> Stones;
	for (int32 Index = 0; Index < Buckets.Num(); ++Index)
	{
		const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		if (Bucket == nullptr || GBucketDefs[Index].Layer != EVegLayer::Props ||
		    !GBucketDefs[Index].bStone)
		{
			continue;
		}
		for (int32 InstanceIndex = 0; InstanceIndex < Bucket->GetInstanceCount(); ++InstanceIndex)
		{
			FTransform Transform;
			if (Bucket->GetInstanceTransform(InstanceIndex, Transform, /*bWorldSpace=*/true))
			{
				const FVector Location = Transform.GetLocation();
				if (FVector::Dist2D(Location, Anchor) <= 15000.0f)
				{
					FE7Stone Stone;
					Stone.Loc = Location;
					Stone.Size = GBucketDefs[Index].PropTargetCm *
					             FMath::Max(Transform.GetScale3D().Z, 0.01f);
					Stones.Add(Stone);
				}
			}
		}
	}
	// Score = pieces x "is at least one of them readable" so the shot cannot land on a dozen
	// 45 cm pebbles hidden in the grass: a cluster with a >= 1.2 m stone is worth 3x.
	int32 BestScore = 0;
	int32 BestIndex = INDEX_NONE;
	for (int32 A = 0; A < Stones.Num(); ++A)
	{
		int32 Count = 1;
		float MaxSize = Stones[A].Size;
		for (int32 B = 0; B < Stones.Num(); ++B)
		{
			if (A != B &&
			    FVector::Dist2D(Stones[A].Loc, Stones[B].Loc) <= RockClusterRadiusCm)
			{
				++Count;
				MaxSize = FMath::Max(MaxSize, Stones[B].Size);
			}
		}
		const int32 Score = Count * (MaxSize >= 120.0f ? 3 : 1);
		if (Score > BestScore)
		{
			BestScore = Score;
			BestIndex = A;
		}
	}
	if (BestIndex == INDEX_NONE)
	{
		return false;
	}
	OutCenter = Stones[BestIndex].Loc;
	OutMaxSize = Stones[BestIndex].Size;
	OutPieces = 1;
	OutSpreadCm = 0.0f;
	for (int32 B = 0; B < Stones.Num(); ++B)
	{
		if (B == BestIndex ||
		    FVector::Dist2D(Stones[BestIndex].Loc, Stones[B].Loc) > RockClusterRadiusCm)
		{
			continue;
		}
		++OutPieces;
		OutMaxSize = FMath::Max(OutMaxSize, Stones[B].Size);
		OutSpreadCm = FMath::Max(OutSpreadCm,
		                         static_cast<float>(FVector::Dist2D(Stones[BestIndex].Loc, Stones[B].Loc)));
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E7] cluster found: %d pieces (max stone %.0f cm) within %.0f cm at "
	            "(%.0f,%.0f,%.0f) spread=%.0f cm (of %d stones in 150 m)"),
	       OutPieces, OutMaxSize, RockClusterRadiusCm, OutCenter.X, OutCenter.Y, OutCenter.Z,
	       OutSpreadCm, Stones.Num());
	return true;
}

/**
 * E7: aim at the nearest stone of at least MinSizeCm from a given bearing. Two bearings are
 * shot and the better one is kept, because one of them is always backlit (the first pass
 * framed a boulder in full shadow and it read as a black hole, not as a half-buried stone).
 */
bool E7FrameStone(UWorld* World, const FVector& Anchor, float MinSizeCm, float BearingDeg,
                  float DistanceMul, FVector& OutEye, FRotator& OutRot)
{
	AFactoryVegetationScatter* Actor = nullptr;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		Actor = *It;
		break;
	}
	if (Actor == nullptr)
	{
		return false;
	}
	const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	    Actor->GetBuckets();
	float BestDistance = FLT_MAX;
	FVector BestLocation = FVector::ZeroVector;
	float BestSize = 0.0f;
	for (int32 Index = 0; Index < Buckets.Num(); ++Index)
	{
		const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
		if (Bucket == nullptr || GBucketDefs[Index].Layer != EVegLayer::Props ||
		    !GBucketDefs[Index].bStone || GBucketDefs[Index].PropTargetCm < MinSizeCm)
		{
			continue;
		}
		for (int32 InstanceIndex = 0; InstanceIndex < Bucket->GetInstanceCount(); ++InstanceIndex)
		{
			FTransform Transform;
			if (!Bucket->GetInstanceTransform(InstanceIndex, Transform, /*bWorldSpace=*/true))
			{
				continue;
			}
			const FVector Location = Transform.GetLocation();
			const float Distance = static_cast<float>(FVector::Dist2D(Location, Anchor));
			if (Distance < BestDistance && Distance < 6000.0f)
			{
				BestDistance = Distance;
				BestLocation = Location;
				BestSize = GBucketDefs[Index].PropTargetCm * Transform.GetScale3D().Z;
			}
		}
	}
	if (BestDistance >= FLT_MAX)
	{
		return false;
	}
	const float Rad = FMath::DegreesToRadians(BearingDeg);
	const FVector Flat(FMath::Cos(Rad), FMath::Sin(Rad), 0.0f);
	const float Distance = BestSize * DistanceMul + 160.0f;
	OutEye = BestLocation + Flat * Distance + FVector(0.0f, 0.0f, BestSize * 0.55f + 70.0f);
	const FVector Target = BestLocation + FVector(0.0f, 0.0f, BestSize * 0.20f);
	OutRot = (Target - OutEye).Rotation();
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E7] stone frame: size=%.0f cm at (%.0f,%.0f,%.0f) bearing=%.0f eye=(%.0f,%.0f,"
	            "%.0f)"),
	       BestSize, BestLocation.X, BestLocation.Y, BestLocation.Z, BearingDeg, OutEye.X,
	       OutEye.Y, OutEye.Z);
	return true;
}

/**
 * The plains/forest transition with the highest plains x forest weight inside 2.5 km: open
 * grass in the foreground, the forest edge 30 m away, so trees_dense.png reads as "more trees"
 * against a meadow instead of a green wall.
 */
void E7FindPlainsEdge(const World::WorldGen::TerrainGenerator& Terrain, const FVector& Anchor,
                      FVector& OutPoint, float& OutYaw)
{
	float Best = -1.0f;
	OutPoint = Anchor;
	OutYaw = 35.0f;
	const float RadiusCm = 250000.0f;
	const float StepCm = 16000.0f;
	for (float X = Anchor.X - RadiusCm; X <= Anchor.X + RadiusCm; X += StepCm)
	{
		for (float Y = Anchor.Y - RadiusCm; Y <= Anchor.Y + RadiusCm; Y += StepCm)
		{
			const int32 TileX = FMath::FloorToInt(X / 100.0f);
			const int32 TileY = FMath::FloorToInt(Y / 100.0f);
			const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(TileX, TileY);
			const float PlainsW = Sample.Weights.Value[0] / 255.0f;
			const float ForestW = Sample.Weights.Value[1] / 255.0f;
			const float WaterW = (Sample.Weights.Value[4] + Sample.Weights.Value[6]) / 255.0f;
			if (WaterW > 0.25f || Sample.HeightCm < 400)
			{
				continue;
			}
			const float Score = PlainsW * ForestW * (1.0f - FMath::Clamp(
			                                           Sample.SlopeCmPerTile / 110.0f, 0.0f, 1.0f));
			if (Score > Best)
			{
				Best = Score;
				OutPoint = FVector(X, Y, static_cast<float>(Sample.HeightCm));
			}
		}
	}
	// aim at the forest edge: gradient of the forest weight
	const int32 Tx = FMath::FloorToInt(OutPoint.X / 100.0f);
	const int32 Ty = FMath::FloorToInt(OutPoint.Y / 100.0f);
	const float Fx = (Terrain.SampleTile(Tx + 2, Ty).Weights.Value[1] -
	                  Terrain.SampleTile(Tx - 2, Ty).Weights.Value[1]) /
	                 255.0f;
	const float Fy = (Terrain.SampleTile(Tx, Ty + 2).Weights.Value[1] -
	                  Terrain.SampleTile(Tx, Ty - 2).Weights.Value[1]) /
	                 255.0f;
	if (FMath::Abs(Fx) + FMath::Abs(Fy) > 0.01f)
	{
		OutYaw = FMath::RadiansToDegrees(FMath::Atan2(Fy, Fx));
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E7] plains edge: (%.0f,%.0f,%.0f) score=%.3f yaw=%.0f"), OutPoint.X,
	       OutPoint.Y, OutPoint.Z, Best, OutYaw);
}

bool TickE7Shots(float DeltaTime)
{
	FE7Run* Run = GE7Run.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GE7Run.Reset();
		return false;
	}
	if (!Run->Label.IsEmpty())
	{
		Run->Accum += DeltaTime;
		++Run->Frames;
		Run->Worst = FMath::Max(Run->Worst, static_cast<double>(DeltaTime));
		if (DeltaTime < 0.05f)
		{
			Run->TrimAccum += DeltaTime;
			++Run->TrimFrames;
		}
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = USimSubsystem::Get(World);
	UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World);
	if (PC == nullptr || Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady() ||
	    Veg == nullptr)
	{
		Run->Next = Now + 0.25;
		return true;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();

	switch (Run->Stage)
	{
	case 0:
	{
		PropShotLocate(World, &Run->Props);
		E7FindPlainsEdge(Terrain, Pawn->GetActorLocation(), Run->Plains, Run->PlainsYaw);
		Veg->SetEnabled(true);
		Veg->PropDensityScale = 1.0f;
		PropStageAt(World, Run->Props.Slope, FRotator(-18.0f, Run->Props.SlopeYaw, 0.0f), PC,
		            250.0f);
		GEngine->Exec(World, TEXT("world.veg.rebuild"));
		Run->Label = TEXT("warmup");
		Run->Next = Now + 4.0;
		Run->Stage = 1;
		return true;
	}
	case 1:
		E7Times(Run);
		GEngine->Exec(World, TEXT("world.veg.props 400"));
		if (E7FrameStone(World, Pawn->GetActorLocation(), 120.0f, 35.0f, 1.55f, Run->RockEye,
		                 Run->RockRot))
		{
			VegStagePlayer(World, Run->RockEye, Run->RockRot);
			PC->SetControlRotation(Run->RockRot);
		}
		Run->Next = Now + 2.0;
		Run->Stage = 2;
		return true;
	case 2:
		E7Shot(TEXT("rocks_buried"));
		if (E7FrameStone(World, Pawn->GetActorLocation(), 120.0f, 215.0f, 1.55f, Run->RockEye,
		                 Run->RockRot))
		{
			VegStagePlayer(World, Run->RockEye, Run->RockRot);
			PC->SetControlRotation(Run->RockRot);
		}
		Run->Next = Now + 2.0;
		Run->Stage = 3;
		return true;
	case 3:
		E7Shot(TEXT("rocks_buried_b"));
	{
		// Move NEAR the cluster first: crossing a chunk boundary regenerates the prop window,
		// so a cluster found from 150 m away no longer exists after the teleport. Arrive, let
		// the scatter rebuild, then look for a cluster around the new position.
		FVector Center = FVector::ZeroVector;
		int32 Pieces = 0;
		float Spread = 0.0f;
		float MaxSize = 0.0f;
		if (E7FindCluster(World, Pawn->GetActorLocation(), Center, Pieces, Spread, MaxSize))
		{
			// stand 20 m off so the next search sees the same neighbourhood
			const FVector Stand(Center.X + 2000.0f, Center.Y + 2000.0f, Center.Z + 200.0f);
			VegStagePlayer(World, Stand, FRotator(-8.0f, 0.0f, 0.0f));
		}
	}
		Run->Next = Now + 3.0;
		Run->Stage = 4;
		return true;
	case 4:
	{
		FVector Center = FVector::ZeroVector;
		int32 Pieces = 0;
		float Spread = 0.0f;
		float MaxSize = 0.0f;
		if (E7FindCluster(World, Pawn->GetActorLocation(), Center, Pieces, Spread, MaxSize))
		{
			// E7: stand only ~5-6 m from the cluster (not 13 m): moving the pawn more than a
			// few metres can cross a 64 m chunk boundary, which rebuilds the prop window and
			// moves every stone, so a cluster found before the move no longer exists when the
			// frame is taken. 5 m keeps the same chunk almost always, and the 5 m cluster still
			// fits in frame from ~3 m eye height with a -30 deg pitch.
			const float Distance = MaxSize * 1.2f + 240.0f;
			const FVector Eye(Center.X - Distance * 0.72f, Center.Y - Distance * 0.72f,
			                  Center.Z + MaxSize * 0.55f + 210.0f);
			Run->ClusterEye = Eye;
			Run->ClusterRot = (Center - Eye).Rotation();
			VegStagePlayer(World, Eye, Run->ClusterRot);
			PC->SetControlRotation(Run->ClusterRot);
		}
	}
		Run->Next = Now + 2.2;
		Run->Stage = 5;
		return true;
	case 5:
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[E7] cluster shot: pawn=(%.0f,%.0f,%.0f) rot=(pitch %.1f yaw %.1f)"),
		       Pawn->GetActorLocation().X, Pawn->GetActorLocation().Y,
		       Pawn->GetActorLocation().Z, PC->GetControlRotation().Pitch,
		       PC->GetControlRotation().Yaw);
		E7Shot(TEXT("rocks_cluster"));
		PropStageAt(World, Run->Props.Forest, FRotator(-6.0f, Run->Props.ForestYaw, 0.0f), PC,
		            170.0f);
		Run->Next = Now + 4.0;
		Run->Stage = 6;
		return true;
	case 6:
		E7Times(Run);
		E7Shot(TEXT("trees_forest"));
		Run->Label = TEXT("forest_eye");
		Run->Next = Now + 3.0;
		Run->Stage = 7;
		return true;
	case 7:
		E7Times(Run);
	{
		// 40 m up, looking level: the 400 m-4 km impostor treeline
		FVector Eye = Run->Props.Forest;
		if (USimSubsystem* HeightSim = Sim)
		{
			const FVector2D Flat(Run->Props.Forest.X, Run->Props.Forest.Y);
			const float SimZ = static_cast<float>(
			    Runtime.GroundHeightCm(FMath::FloorToInt(Flat.X / 100.0f),
			                           FMath::FloorToInt(Flat.Y / 100.0f)));
			Eye.Z = SurfaceZAt(World, Runtime, Flat.X, Flat.Y, SimZ) + 4000.0f;
		}
		const FRotator Rot(0.0f, Run->Props.ForestYaw, 0.0f);
		VegStagePlayer(World, Eye, Rot);
		PC->SetControlRotation(Rot);
		Run->Next = Now + 2.6;
		Run->Stage = 8;
		return true;
	}
	case 8:
		E7Shot(TEXT("trees_far"));
		PropStageAt(World, Run->Plains, FRotator(-4.0f, Run->PlainsYaw, 0.0f), PC, 170.0f);
		Run->Next = Now + 4.0;
		Run->Stage = 9;
		return true;
	case 9:
		E7Shot(TEXT("trees_dense"));
		Run->Label = TEXT("forest_eye_for_timing");
		Run->Next = Now + 2.0;
		Run->Stage = 10;
		return true;
	case 10:
		// settle window (streaming / shader warm-up) before any number is taken
		E7Times(Run);
		PropStageAt(World, Run->Props.Forest, FRotator(-6.0f, Run->Props.ForestYaw, 0.0f), PC,
		            170.0f);
		Run->Next = Now + 4.0;
		Run->Stage = 11;
		return true;
	case 11:
		// same camera, legacy dead-tree selection ON -> the "before" half of the evidence pair.
		// The selection is re-evaluated only when the scene content buckets rebuild, so the
		// realistic set is toggled off/on to force one rebuild with the legacy cvar set.
		E7Times(Run);
		GEngine->Exec(World, TEXT("world.e7.deadtrees 1"));
		GEngine->Exec(World, TEXT("world.s28assets 0"));
		Run->Next = Now + 2.5;
		Run->Stage = 12;
		return true;
	case 12:
		GEngine->Exec(World, TEXT("world.s28assets 1"));
		Run->Next = Now + 3.0;
		Run->Stage = 13;
		return true;
	case 13:
		E7Shot(TEXT("trees_before_dead"));
		GEngine->Exec(World, TEXT("world.e7.deadtrees 0"));
		GEngine->Exec(World, TEXT("world.s28assets 0"));
		Run->Next = Now + 2.5;
		Run->Stage = 14;
		return true;
	case 14:
		GEngine->Exec(World, TEXT("world.s28assets 1"));
		Run->Next = Now + 3.0;
		Run->Stage = 15;
		return true;
	case 15:
		E7Times(Run);
		E7Shot(TEXT("trees_after_green"));
		Run->Label = TEXT("trees_on_green");
		Run->Next = Now + 3.0;
		Run->Stage = 16;
		return true;
	case 16:
		E7Times(Run);
		GEngine->Exec(World, TEXT("world.veg.stats"));
		GEngine->Exec(World, TEXT("world.veg.props 400"));
		Run->Next = Now + 0.5;
		Run->Stage = 17;
		return true;
	default:
		break;
	}
	GE7Run.Reset();
	if (Run->bAutoQuit)
	{
		UE_LOG(LogWorldVeg, Display, TEXT("[E7] e7shots done"));
		FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.e7shots"));
	}
	return false;
}
} // namespace

// ---------------------------------------------------------------------------
// E9: world.e9shots - evidence for the six user complaints.
//
// One run, six poses found at runtime, each with a same-camera "before" whenever the E9 change is
// a value (density / scale / bury) rather than an asset:
//   ground_dense.png      : forest floor from 1.7 m looking down - grass card count + size and
//                           the new ground-cover mats (before: world.e9.legacy 1, same camera)
//   e9_trees_near.png     : the Megaplant hero trees (<= 60 skeletal, last LOD)
//   e9_trees_mid.png      : 140 m back - every tree here is a flat impostor card
//   rocks_buried_v2.png   : a real stone from ~4 m, eye 1.55 m - 50-75 % bury + slope tilt
//   e9_lod_boundary.png   : a tree line across the LOD switch distance (dithered transitions)
//   e9_wind_a/b.png       : two frames 0.5 s apart for the wind-speed check
// plus a 60 s frame-time histogram at the forest pose (p50/p95/p99/max, >33 ms, >100 ms), with
// the PSO / streaming warmup as its own separately-labelled window.
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const E9ShotDir = TEXT("build/e9");

struct FE9Run
{
	TWeakObjectPtr<UWorld> World;
	bool bAutoQuit = true;
	bool bLegacy = false;
	int32 Stage = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	FString Label;
	double WindowStart = 0.0;
	TArray<float> Samples;       // frame times, ms
	TArray<float> WarmupSamples; // first 6 s, labelled separately (PSO / streaming)
	FVector Forest = FVector::ZeroVector;
	FVector ForestEye = FVector::ZeroVector;
	FRotator ForestRot = FRotator::ZeroRotator;
	FVector MidEye = FVector::ZeroVector;
	FRotator MidRot = FRotator::ZeroRotator;
	FVector RockEye = FVector::ZeroVector;
	FRotator RockRot = FRotator::ZeroRotator;
	float ForestYaw = 0.0f;
};

TSharedPtr<FE9Run> GE9Run;

void E9Shot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E9ShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / E9ShotDir / (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[E9] shot %s"), *Path);
}

/** p50/p95/p99/max + the long-frame counts, from the raw ms samples. */
void E9Histogram(const TCHAR* Label, TArray<float> Samples)
{
	const int32 LongFrameMs = 33;
	const int32 HitchMs = 100;
	if (Samples.Num() == 0)
	{
		return;
	}
	Samples.Sort();
	auto Pct = [&Samples](float P) -> float
	{
		const int32 Index =
		    FMath::Clamp(FMath::FloorToInt(P * static_cast<float>(Samples.Num() - 1)), 0,
		                 Samples.Num() - 1);
		return Samples[Index];
	};
	int32 Over33 = 0;
	int32 Over100 = 0;
	for (const float Ms : Samples)
	{
		Over33 += Ms > LongFrameMs ? 1 : 0;
		Over100 += Ms > HitchMs ? 1 : 0;
	}
	double Sum = 0.0;
	for (const float Ms : Samples)
	{
		Sum += Ms;
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E9PERF] %s: frames=%d avg=%.2f p50=%.2f p95=%.2f p99=%.2f max=%.2f "
	            ">(%d ms)=%d >100ms=%d"),
	       Label, Samples.Num(), Sum / Samples.Num(), Pct(0.50f), Pct(0.95f), Pct(0.99f),
	       Samples.Last(), LongFrameMs, Over33, Over100);
}

/**
 * The forestiest tile within 2 km of the anchor: what the vegetation layers actually plant, so
 * the hero trees and the grass read against a real forest instead of a meadow edge.
 */
void E9FindForest(const World::WorldGen::TerrainGenerator& Terrain, const FVector& Anchor,
                  FVector& OutPoint, float& OutYaw)
{
	float Best = -1.0f;
	OutPoint = Anchor;
	OutYaw = 30.0f;
	const float RadiusCm = 200000.0f;
	const float StepCm = 14000.0f;
	for (float X = Anchor.X - RadiusCm; X <= Anchor.X + RadiusCm; X += StepCm)
	{
		for (float Y = Anchor.Y - RadiusCm; Y <= Anchor.Y + RadiusCm; Y += StepCm)
		{
			const int32 TileX = FMath::FloorToInt(X / 100.0f);
			const int32 TileY = FMath::FloorToInt(Y / 100.0f);
			const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(TileX, TileY);
			const float ForestW = Sample.Weights.Value[1] / 255.0f;
			const float WaterW = (Sample.Weights.Value[4] + Sample.Weights.Value[6]) / 255.0f;
			if (WaterW > 0.20f || Sample.HeightCm < 300)
			{
				continue;
			}
			const float Score = ForestW *
			                    (1.0f - FMath::Clamp(Sample.SlopeCmPerTile / 130.0f, 0.0f, 1.0f));
			if (Score > Best)
			{
				Best = Score;
				OutPoint = FVector(X, Y, static_cast<float>(Sample.HeightCm));
			}
		}
	}
	UE_LOG(LogWorldVeg, Display, TEXT("[E9] forest pose: (%.0f,%.0f,%.0f) forestWeight=%.2f"),
	       OutPoint.X, OutPoint.Y, OutPoint.Z, Best);
}

/**
 * E9: frame the best stone for the burial shot.
 *
 * Picks the largest stone instance within 80 m whose ground is nearly flat (so the 50-75 % bury
 * is readable, not hidden by a bank), then puts the eye 3.8 m away at 1.9 m: low enough that the
 * burial line is below the horizon, high enough to look OVER the 0.9-1.4 m ground-cover band.
 */
bool E9FrameStone(UWorld* World, const FVector& Anchor, const World::WorldGen::TerrainGenerator& Terrain,
                  FVector& OutEye, FRotator& OutRot, float& OutHeightCm)
{
	AFactoryVegetationScatter* Actor = nullptr;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		Actor = *It;
		break;
	}
	if (Actor == nullptr)
	{
		return false;
	}
	const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	    Actor->GetBuckets();
	FVector Best = FVector::ZeroVector;
	float BestSize = 0.0f;
	int32 Candidates = 0;
	int32 SlopeRejected = 0;
	for (const UHierarchicalInstancedStaticMeshComponent* Bucket : Buckets)
	{
		if (Bucket == nullptr || Bucket->GetInstanceCount() == 0)
		{
			continue;
		}
		// only the stone buckets: their mesh is a 1.5-3 m scanned boulder
		const UStaticMesh* Mesh = Bucket->GetStaticMesh();
		if (Mesh == nullptr)
		{
			continue;
		}
		const FBox Box = Mesh->GetBoundingBox();
		const float HeightCm = static_cast<float>(Box.Max.Z - Box.Min.Z);
		if (HeightCm < 100.0f || HeightCm > 420.0f)
		{
			continue; // moss mats / rubble / tree cards / impostor planes are not the subject
		}
		const int32 Count = FMath::Min(Bucket->GetInstanceCount(), 600);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			FTransform Instance;
			if (!Bucket->GetInstanceTransform(Index, Instance, /*bWorldSpace=*/true))
			{
				continue;
			}
			const FVector Location = Instance.GetLocation();
			if (FVector::Dist2D(Location, Anchor) > 30000.0f)
			{
				continue;
			}
			++Candidates;
			const int32 Tx = FMath::FloorToInt(Location.X / 100.0f);
			const int32 Ty = FMath::FloorToInt(Location.Y / 100.0f);
			const World::WorldGen::FTerrainSample Sample = Terrain.SampleTile(Tx, Ty);
			if (Sample.SlopeCmPerTile > 45.0f)
			{
				++SlopeRejected;
				continue; // a bank would hide the burial line
			}
			const float Size = HeightCm * static_cast<float>(Instance.GetScale3D().Z);
			if (Size > BestSize)
			{
				BestSize = Size;
				Best = Location;
			}
		}
	}
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E9] stone candidates=%d slopeRejected=%d best=%.0f cm"), Candidates,
	       SlopeRejected, BestSize);
	if (BestSize <= 0.0f)
	{
		return false;
	}
	const float BearingDeg = 215.0f;
	const FVector Flat(FMath::Cos(FMath::DegreesToRadians(BearingDeg)),
	                   FMath::Sin(FMath::DegreesToRadians(BearingDeg)), 0.0f);
	const FVector Target = Best + FVector(0.0f, 0.0f, BestSize * 0.16f);
	OutEye = Best + Flat * 340.0f + FVector(0.0f, 0.0f, BestSize * 0.30f + 75.0f);
	OutEye.Z = FMath::Max(OutEye.Z, Target.Z + 110.0f);
	OutRot = (Target - OutEye).Rotation();
	OutHeightCm = BestSize;
	UE_LOG(LogWorldVeg, Display,
	       TEXT("[E9] stone frame: size=%.0f cm at (%.0f,%.0f,%.0f) eye=(%.0f,%.0f,%.0f) "
	            "pitch=%.1f"),
	       BestSize, Best.X, Best.Y, Best.Z, OutEye.X, OutEye.Y, OutEye.Z, OutRot.Pitch);
	return true;
}

bool TickE9Shots(float DeltaTime)
{
	FE9Run* Run = GE9Run.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GE9Run.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	// 60 s sustained window; the first 6 s of it are reported separately as the warmup window.
	if (!Run->Label.IsEmpty())
	{
		const float Ms = DeltaTime * 1000.0f;
		if (Now - Run->StartAt < 6.0)
		{
			Run->WarmupSamples.Add(Ms);
		}
		else
		{
			Run->Samples.Add(Ms);
		}
	}
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = USimSubsystem::Get(World);
	UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World);
	if (PC == nullptr || Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady() ||
	    Veg == nullptr)
	{
		Run->Next = Now + 0.25;
		return true;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	const FString LegacyArg = Run->bLegacy ? TEXT("1") : TEXT("0");
	auto SetLegacy = [World](bool bLegacyOn)
	{
		GEngine->Exec(World, *FString::Printf(TEXT("world.e9.legacy %d"), bLegacyOn ? 1 : 0));
	};
	auto Rebuild = [World]() { GEngine->Exec(World, TEXT("world.veg.rebuild")); };

	switch (Run->Stage)
	{
	case 0:
	{
		Veg->SetEnabled(true);
		Veg->SetDensityScale(1.0f);
		E9FindForest(Terrain, Pawn->GetActorLocation(), Run->Forest, Run->ForestYaw);
		Run->ForestEye = Run->Forest + FVector(0.0f, 0.0f, 170.0f);
		Run->ForestRot = FRotator(-6.0f, Run->ForestYaw, 0.0f);
		// 140 m back along the same yaw: everything here is a tree card, no skeleton
		const FVector Back = FRotator(0.0f, Run->ForestYaw, 0.0f).Vector() * -14000.0f;
		Run->MidEye = Run->Forest + Back + FVector(0.0f, 0.0f, 1200.0f);
		Run->MidRot = FRotator(-3.0f, Run->ForestYaw, 0.0f);
		SetLegacy(false);
		VegStagePlayer(World, Run->ForestEye, Run->ForestRot);
		PC->SetControlRotation(Run->ForestRot);
		Rebuild();
		// E9: the pose teleport is hundreds of km, so the first ~20 s are streaming (texture
		// pools, landscape chunks, DDC). They are NOT part of the sustained window - they get
		// their own "settle" label so the 60 s histogram is a steady-state measurement.
		Run->Label = TEXT("settle_25s (streaming, excluded)");
		Run->StartAt = Now;
		Run->Next = Now + 25.0;
		Run->Stage = 1;
		return true;
	}
	case 1:
		E9Histogram(TEXT("settle_25s (streaming, excluded)"), Run->Samples);
		Run->Samples.Reset();
		Run->WarmupSamples.Reset();
		Run->Label = TEXT("sustained_60s");
		Run->StartAt = Now;
		Run->Next = Now + 60.0;
		Run->Stage = 100;
		UE_LOG(LogWorldVeg, Display, TEXT("[E9] 60 s frame-time window starts (legacy=%s)"),
		       *LegacyArg);
		return true;
	case 100:
		E9Histogram(TEXT("warmup_6s (PSO/streaming, excluded)"), Run->WarmupSamples);
		E9Histogram(TEXT("sustained_60s 1080p RTGI"), Run->Samples);
		Run->Samples.Reset();
		Run->WarmupSamples.Reset();
		Run->Label.Reset();
		// wind frames: the camera has just moved, so wait for TSR/exposure to converge BEFORE the
		// pair - otherwise the pair is dominated by the tonemapper settling, not by the sway.
		VegStagePlayer(World, Run->ForestEye, FRotator(-12.0f, Run->ForestYaw + 20.0f, 0.0f));
		PC->SetControlRotation(FRotator(-12.0f, Run->ForestYaw + 20.0f, 0.0f));
		Run->Next = Now + 5.0;
		Run->Stage = 2;
		return true;
	case 2:
		E9Shot(TEXT("e9_wind_a"));
		Run->Next = Now + 0.5;
		Run->Stage = 3;
		return true;
	case 3:
		E9Shot(TEXT("e9_wind_b"));
		VegStagePlayer(World, Run->ForestEye, Run->ForestRot);
		PC->SetControlRotation(Run->ForestRot);
		Run->Next = Now + 1.5;
		Run->Stage = 4;
		return true;
	case 4:
		E9Shot(TEXT("e9_trees_near"));
		Run->Next = Now + 1.5;
		Run->Stage = 5;
		return true;
	case 5:
		// ground: look down at the floor 2 m in front
		VegStagePlayer(World, Run->ForestEye, FRotator(-34.0f, Run->ForestYaw + 15.0f, 0.0f));
		PC->SetControlRotation(FRotator(-34.0f, Run->ForestYaw + 15.0f, 0.0f));
		Run->Next = Now + 1.5;
		Run->Stage = 6;
		return true;
	case 6:
		E9Shot(TEXT("ground_dense"));
		Run->Next = Now + 1.0;
		Run->Stage = 7;
		return true;
	case 7:
	{
		// same camera, legacy vegetation -> ground_dense_before
		SetLegacy(true);
		Rebuild();
		Run->Next = Now + 4.0;
		Run->Stage = 8;
		return true;
	}
	case 8:
		E9Shot(TEXT("ground_dense_before"));
		SetLegacy(false);
		Rebuild();
		Run->Next = Now + 4.0;
		Run->Stage = 9;
		return true;
	case 9:
	{
		// trees from 140 m: the whole frame is impostor cards
		VegStagePlayer(World, Run->MidEye, Run->MidRot);
		PC->SetControlRotation(Run->MidRot);
		Run->Next = Now + 1.5;
		Run->Stage = 10;
		return true;
	}
	case 10:
		E9Shot(TEXT("e9_trees_mid"));
		Run->Next = Now + 1.0;
		Run->Stage = 11;
		return true;
	case 11:
	{
		// stones: the largest flat-ground stone within 80 m, eye 3.8 m away at ~1.9 m
		float StoneCm = 0.0f;
		if (E9FrameStone(World, Run->Forest, Terrain, Run->RockEye, Run->RockRot, StoneCm))
		{
			VegStagePlayer(World, Run->RockEye, Run->RockRot);
			PC->SetControlRotation(Run->RockRot);
		}
		Run->Next = Now + 3.0;
		Run->Stage = 12;
		return true;
	}
	case 12:
		E9Shot(TEXT("rocks_buried_v2"));
		Run->Next = Now + 1.0;
		Run->Stage = 13;
		return true;
	case 13:
	{
		// LOD boundary: stand 70 m back from the tree line and look along it, so the switch
		// distance (and its dithered blend) is in the middle of the frame
		const FVector Edge = Run->Forest -
		                     FRotator(0.0f, Run->ForestYaw, 0.0f).Vector() * 7000.0f +
		                     FVector(0.0f, 0.0f, 900.0f);
		VegStagePlayer(World, Edge, FRotator(-8.0f, Run->ForestYaw, 0.0f));
		PC->SetControlRotation(FRotator(-8.0f, Run->ForestYaw, 0.0f));
		Run->Next = Now + 1.5;
		Run->Stage = 14;
		return true;
	}
	case 14:
		E9Shot(TEXT("e9_lod_boundary"));
		Run->Next = Now + 1.0;
		Run->Stage = 15;
		return true;
	default:
		UE_LOG(LogWorldVeg, Display, TEXT("[E9] e9shots done"));
		GE9Run.Reset();
		if (Run->bAutoQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.e9shots"));
		}
		return false;
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegE9ShotsCommand(
    TEXT("world.e9shots"),
    TEXT("E9: trees/ground/rocks/LOD/wind evidence + a 60 s frame-time histogram into build/e9."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FE9Run> Run = MakeShared<FE9Run>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 6.0;
	        GE9Run = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GE9Run.IsValid())
		            {
			            return false;
		            }
		            if (FPlatformTime::Seconds() < GE9Run->StartAt)
		            {
			            return true;
		            }
		            return TickE9Shots(Delta);
	            }),
	            0.0f);
        }));

/**
 * E9: world.e9perf - attribute the frame-time tail.
 *
 * Three 60 s windows at the SAME camera, in one process, so the numbers are directly comparable:
 *   A "e9"      : the E9 vegetation (Megaplant trees + ground cover + 1.5x cards)
 *   B "novis"   : world.veg.scatter 0 - no vegetation at all, i.e. terrain + props only
 *   C "legacy"  : world.e9.legacy 1 - the pre-E9 vegetation
 * A tail that shows up in all three is engine-side (GC / streaming / Lumen), not E9's vegetation.
 */
namespace
{
struct FE9PerfRun
{
	TWeakObjectPtr<UWorld> World;
	bool bAutoQuit = true;
	int32 Stage = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	FString Label;
	TArray<float> Samples;
	FVector Eye = FVector::ZeroVector;
	FRotator Rot = FRotator::ZeroRotator;
};

TSharedPtr<FE9PerfRun> GE9PerfRun;

bool TickE9Perf(float DeltaTime)
{
	FE9PerfRun* Run = GE9PerfRun.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GE9PerfRun.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (!Run->Label.IsEmpty() && Now >= Run->StartAt)
	{
		Run->Samples.Add(DeltaTime * 1000.0f);
	}
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = USimSubsystem::Get(World);
	UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World);
	if (PC == nullptr || Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady() || Veg == nullptr)
	{
		Run->Next = Now + 0.25;
		return true;
	}
	auto StartWindow = [Run, Now](const TCHAR* Name)
	{
		Run->Label = Name;
		Run->Samples.Reset();
		Run->StartAt = Now;
		Run->Next = Now + 60.0;
		UE_LOG(LogWorldVeg, Display, TEXT("[E9PERF] window %s starts"), Name);
	};
	switch (Run->Stage)
	{
	case 0:
	{
		FVector Forest = FVector::ZeroVector;
		float Yaw = 0.0f;
		E9FindForest(Sim->GetRuntime().GetTerrain(), Pawn->GetActorLocation(), Forest, Yaw);
		Run->Eye = Forest + FVector(0.0f, 0.0f, 170.0f);
		Run->Rot = FRotator(-6.0f, Yaw, 0.0f);
		Veg->SetEnabled(true);
		VegStagePlayer(World, Run->Eye, Run->Rot);
		PC->SetControlRotation(Run->Rot);
		GEngine->Exec(World, TEXT("world.e9.legacy 0"));
		GEngine->Exec(World, TEXT("world.veg.rebuild"));
		Run->Label.Reset();
		Run->Next = Now + 20.0; // settle: streaming of the new location, excluded
		Run->Stage = 1;
		return true;
	}
	case 1:
		StartWindow(TEXT("A_e9"));
		Run->Stage = 2;
		return true;
	case 2:
		E9Histogram(TEXT("A_e9 (Megaplant trees + ground cover + 1.5x cards)"), Run->Samples);
		GEngine->Exec(World, TEXT("world.veg.scatter 0"));
		StartWindow(TEXT("B_novis"));
		Run->Stage = 3;
		return true;
	case 3:
		E9Histogram(TEXT("B_novis (vegetation off)"), Run->Samples);
		GEngine->Exec(World, TEXT("world.veg.scatter 1"));
		GEngine->Exec(World, TEXT("world.e9.legacy 1"));
		GEngine->Exec(World, TEXT("world.veg.rebuild"));
		Run->Label.Reset();
		Run->Next = Now + 20.0;
		Run->Stage = 4;
		return true;
	case 4:
		StartWindow(TEXT("C_legacy"));
		Run->Stage = 5;
		return true;
	case 5:
		E9Histogram(TEXT("C_legacy (pre-E9 vegetation)"), Run->Samples);
		GE9PerfRun.Reset();
		if (Run->bAutoQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.e9perf"));
		}
		return false;
	default:
		return false;
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegE9PerfCommand(
    TEXT("world.e9perf"),
    TEXT("E9: three 60 s frame-time windows (E9 / vegetation off / pre-E9) for the perf report."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FE9PerfRun> Run = MakeShared<FE9PerfRun>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        GE9PerfRun = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GE9PerfRun.IsValid())
		            {
			            return false;
		            }
		            return TickE9Perf(Delta);
	            }),
	            0.0f);
        }));

/**
 * E9: world.e9wind - print what the wind actually resolves to at runtime.
 *
 * The sway a player sees is Time x MPC_Wind.Speed x MI.WindFreq, so neither the asset value nor
 * the collection value alone is the answer: this reads BOTH (the collection from the subsystem
 * that owns it, the per-card WindFreq from the loaded material instance) and prints the product.
 */
static FAutoConsoleCommandWithWorldAndArgs GWorldVegE9WindCommand(
    TEXT("world.e9wind"),
    TEXT("E9: print MPC_Wind Speed/Gust and the effective sway Hz of every vegetation card."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        UFactoryWindSubsystem* Wind = World->GetSubsystem<UFactoryWindSubsystem>();
	        const float Speed = Wind != nullptr ? Wind->GetWindSpeed() : -1.0f;
	        const float Strength = Wind != nullptr ? Wind->GetWindStrength() : -1.0f;
	        const float Gust = Wind != nullptr ? Wind->GetWindGust() : -1.0f;
	        UE_LOG(LogWorldVeg, Display,
	               TEXT("[E9WIND] MPC_Wind: Speed=%.2f Strength=%.2f Gust=%.2f (effective Hz = "
	                    "WindFreq x Speed)"),
	               Speed, Strength, Gust);
	        const TCHAR* const Cards[] = {
	            TEXT("MI_baked_grass_gm01_tall"), TEXT("MI_baked_grass_gm01_mid"),
	            TEXT("MI_baked_grass_gm01_large"), TEXT("MI_baked_grass_gm02_e"),
	            TEXT("MI_baked_celandine_01_c"), TEXT("MI_baked_fern_02_b"),
	            TEXT("MI_baked_shrub_01_a")};
	        for (const TCHAR* Name : Cards)
	        {
		        const FString Path = FString::Printf(
		            TEXT("/Game/Environment/Materials/Instances/%s.%s"), Name, Name);
		        UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr, *Path);
		        float Freq = -1.0f;
		        if (Mat != nullptr)
		        {
			        Mat->GetScalarParameterValue(FName(TEXT("WindFreq")), Freq);
			        float Amp = -1.0f;
			        Mat->GetScalarParameterValue(FName(TEXT("WindStrength")), Amp);
			        UE_LOG(LogWorldVeg, Display,
			               TEXT("[E9WIND] %s: WindFreq=%.2f WindStrength(amplitude)=%.2f -> "
			                    "%.2f Hz"),
			               Name, Freq, Amp, Freq * Speed);
		        }
		        else
		        {
			        UE_LOG(LogWorldVeg, Warning, TEXT("[E9WIND] missing %s"), *Path);
		        }
	        }
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldVegE7ShotsCommand(
    TEXT("world.e7shots"),
    TEXT("E7: rock burial/cluster + green tree density evidence into build/e7."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FE7Run> Run = MakeShared<FE7Run>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 6.0;
	        GE7Run = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GE7Run.IsValid())
		            {
			            return false;
		            }
		            if (FPlatformTime::Seconds() < GE7Run->StartAt)
		            {
			            return true;
		            }
		            return TickE7Shots(Delta);
	            }),
	            0.0f);
        }));

// ---------------------------------------------------------------------------
// W1: world.w1shots - the four acceptance frames of 阶段 W1.
//
//   grass_2m_v2.png   : eye height 1.7 m, pitch -22 deg - must show STANDING blades and the
//                       three height steps (0.35-0.5 / 0.7-0.95 / 0.9-1.1 m), not a colour mat
//   grass_10m_v2.png  : same eye, pitch -10 deg - the density change
//   grass_30m_v2.png  : same eye, pitch -3.2 deg - the 0-30 m band
//   crystals_after.png: the nearest S16 POI crystal part (the slot that used to be the white
//                       SM_Node_CrystalGeode) from 3.5 m
//   trees_far_v2.png  : the 40-400 m billboard band - must be a GREEN canopy, not a black spire
//
// plus world.veg.measure 20 / 5 and, in the same run, nothing else: the frame-time A/B is
// world.e9perf (same camera, vegetation on / off / legacy), which already exists.
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const W1ShotDir = TEXT("build/w1");

struct FW1Run
{
	TWeakObjectPtr<UWorld> World;
	bool bAutoQuit = true;
	int32 Stage = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	FVector Forest = FVector::ZeroVector;
	FVector Eye = FVector::ZeroVector;
	float Yaw = 30.0f;
	FVector CrystalWorld = FVector::ZeroVector;
	FVector PoiCenter = FVector::ZeroVector;
	bool bHasCrystal = false;
	FString CrystalSource;
};

TSharedPtr<FW1Run> GW1Run;

void W1Shot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / W1ShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / W1ShotDir / (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[W1] shot %s"), *Path);
}

bool TickW1Shots(float DeltaTime)
{
	FW1Run* Run = GW1Run.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GW1Run.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (PC == nullptr || Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		Run->Next = Now + 0.25;
		return true;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();

	switch (Run->Stage)
	{
	case 0:
	{
		// ---- crystal first: the POI window is the one loaded around the spawn point, and
		// we teleport away for the grass/tree poses below ----
		AFactoryWorldView* View = nullptr;
		for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
		{
			View = *It;
			break;
		}
		UFactoryPoiView* PoiView = View != nullptr ? View->GetPoiView() : nullptr;
		if (PoiView != nullptr)
		{
			// POIs are ~1 per 200 m (the S16 spec: >= 3 inside a 200 m radius) and only 4 of
			// the 9 templates carry a Crystal part, so the FIRST nearby POI is usually a probe
			// or a ruined wall. Ask the generator for a few candidates from two different
			// search origins, then force-generate each candidate's chunk (bImmediate) until one
			// of them has a crystal part - the part transform is only in the record after its
			// chunk content exists.
			const int32 TileX = FMath::FloorToInt(Pawn->GetActorLocation().X / 100.0f);
			const int32 TileY = FMath::FloorToInt(Pawn->GetActorLocation().Y / 100.0f);
			const World::WorldGen::PoiKind Kinds[3] = {World::WorldGen::PoiKind::CrashedProbe,
			                                           World::WorldGen::PoiKind::Ruins,
			                                           World::WorldGen::PoiKind::FactionCamp};
			const int32 Origins[2][2] = {{0, 0}, {60, 60}};
			TArray<FVector> Candidates;
			TArray<FIntPoint> CandidateTiles;
			for (int32 O = 0; O < 2; ++O)
			{
				for (const World::WorldGen::PoiKind Kind : Kinds)
				{
					World::WorldGen::Poi Found;
					if (!PoiView->FindNearestPoi(Runtime, Kind, TileX + Origins[O][0],
					                             TileY + Origins[O][1], 80, Found))
					{
						continue;
					}
					Candidates.Add(FVector(Found.CenterTileX * 100.0f + 50.0f,
					                       Found.CenterTileY * 100.0f + 50.0f,
					                       static_cast<float>(Found.HeightCm)));
					CandidateTiles.Add(FIntPoint(Found.CenterTileX, Found.CenterTileY));
				}
			}
			int32 TriedPois = 0;
			for (int32 C = 0; C < Candidates.Num() && !Run->bHasCrystal; ++C)
			{
				++TriedPois;
				PoiView->Refresh(Runtime, CandidateTiles[C].X, CandidateTiles[C].Y, 64,
				                 /*bImmediate=*/true);
				float BestDist = 4000.0f;
				int32 CrystalPartsSeen = 0;
				for (const FPoiRecord* Record : PoiView->CollectWindowPois())
				{
					if (Record == nullptr)
					{
						continue;
					}
					for (const FPoiPartRecord& Part : Record->Parts)
					{
						if (Part.Kind !=
						    static_cast<std::uint8_t>(World::WorldGen::PoiPartKind::Crystal))
						{
							continue;
						}
						++CrystalPartsSeen;
						const FVector Pos = Part.Transform.GetLocation();
						const float Dist = static_cast<float>(FVector::Dist2D(Pos, Candidates[C]));
						if (Dist < BestDist)
						{
							BestDist = Dist;
							Run->CrystalWorld = Pos;
							Run->PoiCenter = Candidates[C];
							Run->bHasCrystal = true;
						}
					}
				}
				UE_LOG(LogWorldVeg, Display,
				       TEXT("[W1] crystal: candidate %d at (%.0f,%.0f) crystalParts=%d %s"),
				       C, Candidates[C].X, Candidates[C].Y, CrystalPartsSeen,
				       Run->bHasCrystal ? TEXT("MATCH") : TEXT("no crystal"));
			}
			UE_LOG(LogWorldVeg, Display,
			       TEXT("[W1] crystal: candidates=%d tried=%d hasCrystal=%d at (%.0f,%.0f,%.0f)"),
			       Candidates.Num(), TriedPois, Run->bHasCrystal ? 1 : 0, Run->CrystalWorld.X,
			       Run->CrystalWorld.Y, Run->CrystalWorld.Z);
		}
		if (Run->bHasCrystal)
		{
			// 3.2 m away, eye 0.9 m above the part origin: the crystal is ~1.1 m tall, so it
			// fills the lower third and the grass behind it is still visible
			const FVector EyePos(Run->CrystalWorld.X, Run->CrystalWorld.Y - 320.0f,
			                     Run->CrystalWorld.Z + 90.0f);
			VegStagePlayer(World, EyePos, FRotator(-10.0f, 90.0f, 0.0f));
		}
		// ---- forest pose for the three grass frames + the tree frame ----
		float ForestYaw = 30.0f;
		E9FindForest(Terrain, Pawn->GetActorLocation(), Run->Forest, ForestYaw);
		Run->Yaw = ForestYaw;
		Run->Eye = FVector(Run->Forest.X, Run->Forest.Y,
		                   static_cast<float>(Terrain.SampleHeightCm(
		                       FMath::FloorToInt(Run->Forest.X / 100.0f),
		                       FMath::FloorToInt(Run->Forest.Y / 100.0f))) +
		                       170.0f);
		UE_LOG(LogWorldVeg, Display, TEXT("[W1] forest pose (%.0f,%.0f) yaw=%.0f"),
		       Run->Forest.X, Run->Forest.Y, Run->Yaw);
		Run->Next = Now + 6.0;
		Run->Stage = 1;
		return true;
	}
	case 1:
		W1Shot(TEXT("crystals_after"));
		Run->Next = Now + 1.5;
		Run->Stage = 2;
		return true;
	case 2:
		VegStagePlayer(World, Run->Eye, FRotator(-22.0f, Run->Yaw, 0.0f));
		PC->SetControlRotation(FRotator(-22.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 3.0;
		Run->Stage = 3;
		return true;
	case 3:
		W1Shot(TEXT("grass_2m_v2"));
		Run->Next = Now + 1.5;
		Run->Stage = 4;
		return true;
	case 4:
		PC->SetControlRotation(FRotator(-10.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 2.0;
		Run->Stage = 5;
		return true;
	case 5:
		W1Shot(TEXT("grass_10m_v2"));
		Run->Next = Now + 1.5;
		Run->Stage = 6;
		return true;
	case 6:
		PC->SetControlRotation(FRotator(-3.2f, Run->Yaw, 0.0f));
		Run->Next = Now + 2.0;
		Run->Stage = 7;
		return true;
	case 7:
		W1Shot(TEXT("grass_30m_v2"));
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("world.veg.measure 20"));
			GEngine->Exec(World, TEXT("world.veg.measure 5"));
			GEngine->Exec(World, TEXT("world.veg.stats"));
		}
		Run->Next = Now + 2.0;
		Run->Stage = 8;
		return true;
	case 8:
	{
		// 120 m back from the treeline, 10 m up, looking level: the 40-400 m billboard band.
		const FRotator Level(0.0f, Run->Yaw, 0.0f);
		const FVector Back = Level.Vector() * -12000.0f + FVector(0.0f, 0.0f, 900.0f);
		const FVector TreeEye = FVector(Run->Forest.X, Run->Forest.Y,
		                                static_cast<float>(Terrain.SampleHeightCm(
		                                    FMath::FloorToInt(Run->Forest.X / 100.0f),
		                                    FMath::FloorToInt(Run->Forest.Y / 100.0f)))) +
		                       900.0f;
		VegStagePlayer(World, TreeEye + Back, FRotator(-4.0f, Run->Yaw, 0.0f));
		PC->SetControlRotation(FRotator(-4.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 4.0;
		Run->Stage = 9;
		return true;
	}
	case 9:
		W1Shot(TEXT("trees_far_v2"));
		Run->Next = Now + 2.0;
		Run->Stage = 10;
		return true;
	default:
		UE_LOG(LogWorldVeg, Display, TEXT("[W1] w1shots done"));
		GW1Run.Reset();
		if (Run->bAutoQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.w1shots"));
		}
		return false;
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegW1ShotsCommand(
    TEXT("world.w1shots"),
    TEXT("W1: grass height/density, crystal and far-tree acceptance shots + world.veg.measure into build/w1."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FW1Run> Run = MakeShared<FW1Run>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;
	        GW1Run = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GW1Run.IsValid())
		            {
			            return false;
		            }
		            if (FPlatformTime::Seconds() < GW1Run->StartAt)
		            {
			            return true;
		            }
		            return TickW1Shots(Delta);
	            }),
	            0.0f);
        }));

// ---------------------------------------------------------------------------
// W2: world.w2grass - 5 个群系各一张 2 m 眼高图 + 实测株数/100 m²
//
// 甲方验收（W2 任务 3）：除沙漠/火山/水面外，任何陆地群系 0-30 m 内至少 60 株/100 m²，
// 湿润区维持 200+；5 个不同群系各拍一张 2 m 眼高图，每张都能看到成片草。
//
// 做法：
//   1. 在 64 m 网格上扫 SampleBiomeWeights，找每个目标群系的**第一块纯陆地块**
//      （Ocean+Lake <= 35 %），并把它的实际权重打进日志（报告里要写清这块地纯不纯）。
//   2. 把 pawn 放到地表 +200 cm（2 m 眼高），pitch -12 度。
//   3. 等 4 s（LOD 环 + 植被 rebuild），拍 grass_<biome>_2m.png，
//      用 CountInstancesInBox 量 20x20 m 与 30x30 m 两个盒子按 100 m² 折算。
//   4. 5 群系走完自动退出（参数 0 = 不退出）。
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const W2ShotDir = TEXT("build/w2");

struct FW2GrassRun
{
	TWeakObjectPtr<UWorld> World;
	bool bAutoQuit = true;
	int32 Stage = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	TArray<int32> Biomes;
	TArray<FVector> Spots;
};

TSharedPtr<FW2GrassRun> GW2Grass;

const TCHAR* W2BiomeName(int32 Biome)
{
	static const TCHAR* const Names[7] = {TEXT("plains"), TEXT("forest"), TEXT("desert"),
	                                      TEXT("volcano"), TEXT("ocean"), TEXT("alpine"),
	                                      TEXT("lake")};
	return (Biome >= 0 && Biome < 7) ? Names[Biome] : TEXT("unknown");
}

void W2Shot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / W2ShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / W2ShotDir / (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[W2] shot %s"), *Path);
}

/** 找一块该群系的陆地：从当前位置往外按 800 m 环扫；先要「纯」地块（权重 >= 150）。 */
bool FindBiomeSpotIn(const World::WorldGen::TerrainGenerator& Terrain, int32 Biome, int32 FromTileX,
                     int32 FromTileY, int32 MinDominantWeight, FVector& OutSpot)
{
	for (int32 Ring = 0; Ring < 200; ++Ring)
	{
		for (int32 DY = -Ring; DY <= Ring; ++DY)
		{
			for (int32 DX = -Ring; DX <= Ring; ++DX)
			{
				if (FMath::Max(FMath::Abs(DX), FMath::Abs(DY)) != Ring)
				{
					continue;   // ring shell only
				}
				const int32 TileX = FromTileX + DX * 8;
				const int32 TileY = FromTileY + DY * 8;
				const World::WorldGen::BiomeWeights W = Terrain.SampleBiomeWeights(TileX, TileY);
				if (static_cast<int32>(W.Dominant()) != Biome)
				{
					continue;
				}
				if (static_cast<int32>(W[static_cast<World::WorldGen::Biome>(Biome)]) <
				    MinDominantWeight)
				{
					continue;
				}
				if ((W[World::WorldGen::Biome::Ocean] + W[World::WorldGen::Biome::Lake]) / 255.0f >
				    0.35f)
				{
					continue;
				}
				const float Z = static_cast<float>(Terrain.SampleHeightCm(TileX, TileY));
				OutSpot = FVector(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, Z);
				UE_LOG(LogWorldVeg, Display,
				       TEXT("[W2BIOME] %-8s at (%.0f,%.0f) z=%.0f weights P=%d F=%d D=%d V=%d O=%d "
				            "A=%d L=%d"),
				       W2BiomeName(Biome), OutSpot.X, OutSpot.Y, Z,
				       static_cast<int32>(W[World::WorldGen::Biome::Plains]),
				       static_cast<int32>(W[World::WorldGen::Biome::Forest]),
				       static_cast<int32>(W[World::WorldGen::Biome::Desert]),
				       static_cast<int32>(W[World::WorldGen::Biome::Volcano]),
				       static_cast<int32>(W[World::WorldGen::Biome::Ocean]),
				       static_cast<int32>(W[World::WorldGen::Biome::Alpine]),
				       static_cast<int32>(W[World::WorldGen::Biome::Lake]));
				return true;
			}
		}
	}
	return false;
}

/** 先要纯地块（主导权重 >= 150），找不到再退回「任何主导地块」。 */
bool FindBiomeSpot(const World::WorldGen::TerrainGenerator& Terrain, int32 Biome, int32 FromTileX,
                   int32 FromTileY, FVector& OutSpot)
{
	return FindBiomeSpotIn(Terrain, Biome, FromTileX, FromTileY, 150, OutSpot) ||
	       FindBiomeSpotIn(Terrain, Biome, FromTileX, FromTileY, 0, OutSpot);
}

void W2MeasureAndLog(AFactoryVegetationScatter* Actor, const FVector& Center, const TCHAR* Tag)
{
	if (Actor == nullptr)
	{
		return;
	}
	int32 Counts[static_cast<int32>(EVegLayer::Count)] = {0};
	const float Boxes[2] = {20.0f, 30.0f};
	for (int32 B = 0; B < 2; ++B)
	{
		Actor->CountInstancesInBox(Center, Boxes[B] * 50.0f, Counts);
		int32 Total = 0;
		for (int32 Layer = 0; Layer < static_cast<int32>(EVegLayer::Count); ++Layer)
		{
			Total += Counts[Layer];
		}
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[W2DENSITY] %-8s box=%.0fx%.0f m at (%.0f,%.0f): geo=%d total=%d -> %.1f per "
		            "100 m^2"),
		       Tag, Boxes[B], Boxes[B], Center.X, Center.Y, Counts[0], Total,
		       100.0f * Total / (Boxes[B] * Boxes[B]));
	}
}

bool TickW2Grass(float DeltaTime)
{
	FW2GrassRun* Run = GW2Grass.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GW2Grass.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (PC == nullptr || Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		Run->Next = Now + 0.25;
		return true;
	}
	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	AFactoryVegetationScatter* Actor = nullptr;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		Actor = *It;
		break;
	}

	// 每个群系两个阶段（Stage = 2*i 摆机位 / 2*i+1 重建+量+拍）。
	// **必须分两帧**：`PC->GetPlayerViewPoint` 读的是 camera manager 上一帧的机位，
	// 传送后同一帧里 rebuild 会把草种在**上一个机位**周围（W2 第二版就是这样量出 0 的）。
	const int32 Index = Run->Stage / 2;
	const bool bShoot = (Run->Stage % 2) == 1;
	if (Index >= Run->Biomes.Num())
	{
		UE_LOG(LogWorldVeg, Display, TEXT("[W2] w2grass done (%d biomes)"), Index);
		GW2Grass.Reset();
		if (Run->bAutoQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.w2grass"));
		}
		return false;
	}
	const int32 Biome = Run->Biomes[Index];
	const FRotator Look(-12.0f, 25.0f * static_cast<float>(Biome + 1), 0.0f);
	if (!Run->Spots.IsValidIndex(Index))
	{
		const int32 TileX = FMath::FloorToInt(Pawn->GetActorLocation().X / 100.0f);
		const int32 TileY = FMath::FloorToInt(Pawn->GetActorLocation().Y / 100.0f);
		FVector Spot(0.0f);
		if (!FindBiomeSpot(Terrain, Biome, TileX, TileY, Spot))
		{
			UE_LOG(LogWorldVeg, Warning, TEXT("[W2] biome %s not found in range"),
			       W2BiomeName(Biome));
			Run->Spots.Add(FVector::ZeroVector);
			++Run->Stage;
			Run->Next = Now + 0.1;
			return true;
		}
		Run->Spots.Add(Spot);
	}
	const FVector Eye = Run->Spots[Index] + FVector(0.0f, 0.0f, 200.0f);
	if (!bShoot)
	{
		// 2 m 眼高、贴地、开飞行（VegStagePlayer 是 E5 以来所有取景图共用的落位函数）
		VegStagePlayer(World, Eye, Look);
		++Run->Stage;
		Run->Next = Now + 1.5;   // 让 camera manager 追上新机位
		return true;
	}
	GEngine->Exec(World, TEXT("world.veg.rebuild"));
	AFactoryVegetationScatter* VegActor = nullptr;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		VegActor = *It;
		break;
	}
	W2MeasureAndLog(VegActor, Eye, W2BiomeName(Biome));
	const FString Name = FString::Printf(TEXT("grass_%s_2m"), W2BiomeName(Biome));
	W2Shot(*Name);
	++Run->Stage;
	Run->Next = Now + 2.0;
	return true;
}

// ---- world.w2poi：同一机位的 POI 零件 before/after -------------------------
struct FW2PoiRun
{
	TWeakObjectPtr<UWorld> World;
	FString Tag;
	int32 Stage = 0;
	double Next = 0.0;
	double StartAt = 0.0;
};

TSharedPtr<FW2PoiRun> GW2Poi;

bool TickW2Poi(float DeltaTime)
{
	FW2PoiRun* Run = GW2Poi.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GW2Poi.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = USimSubsystem::Get(World);
	AFactoryWorldView* View = nullptr;
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		View = *It;
		break;
	}
	if (PC == nullptr || Pawn == nullptr || View == nullptr || Sim == nullptr ||
	    !Sim->IsRuntimeReady())
	{
		Run->Next = Now + 0.25;
		return true;
	}
	if (Run->Stage == 1)
	{
		// 落地后**必须再刷一次 POI 窗口**：POI 视图只流式加载玩家周围的窗口，传送前那次
		// Refresh 刷的是旧位置，于是镜头对着一个「没生成零件」的空地块（W2 第三版就是这样
		// 拍出两张只有沙丘的图）。这里等相机就位后重刷 + 等 2 s 再拍。
		View->RefreshPoi(/*bImmediate=*/true);
		UE_LOG(LogWorldVeg, Display, TEXT("[W2POI] refreshed POI window at the new eye"));
		Run->Stage = 2;
		Run->Next = Now + 2.5;
		return true;
	}
	if (Run->Stage == 0)
	{
		View->RefreshPoi(/*bImmediate=*/true);
		UFactoryPoiView* PoiView = View->GetPoiView();
		FVector Best(0.0f);
		bool bFound = false;
		if (PoiView != nullptr)
		{
			const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
			const int32 TileX = FMath::FloorToInt(Pawn->GetActorLocation().X / 100.0f);
			const int32 TileY = FMath::FloorToInt(Pawn->GetActorLocation().Y / 100.0f);
			const World::WorldGen::PoiKind Kinds[3] = {World::WorldGen::PoiKind::CrashedProbe,
			                                           World::WorldGen::PoiKind::Ruins,
			                                           World::WorldGen::PoiKind::FactionCamp};
			float BestDist = 1.0e9f;
			for (const World::WorldGen::PoiKind Kind : Kinds)
			{
				World::WorldGen::Poi Found;
				if (PoiView->FindNearestPoi(Runtime, Kind, TileX, TileY, 60, Found))
				{
					const FVector Center(Found.CenterTileX * 100.0f + 50.0f,
					                     Found.CenterTileY * 100.0f + 50.0f,
					                     static_cast<float>(Found.HeightCm));
					const float Dist =
					    static_cast<float>(FVector::Dist2D(Center, Pawn->GetActorLocation()));
					if (Dist < BestDist)
					{
						BestDist = Dist;
						Best = Center;
						bFound = true;
					}
				}
			}
		}
		// 机位：POI 中心 8.5 m 外、眼高 1.7 m，pitch -8 度看向中心上方 1.2 m
		// （固定不变，before/after 必为同机位）
		const FVector Eye(Best.X - 600.0f, Best.Y - 600.0f, Best.Z + 170.0f);
		VegStagePlayer(World, Eye, FRotator(-8.0f, 45.0f, 0.0f));
		const FVector ToCenter = (Best + FVector(0.0f, 0.0f, 120.0f)) - Eye;
		PC->SetControlRotation(FRotator(-8.0f, ToCenter.Rotation().Yaw, 0.0f));
		UE_LOG(LogWorldVeg, Display, TEXT("[W2POI] eye=(%.0f,%.0f,%.0f) poi=(%.0f,%.0f,%.0f) found=%d"),
		       Eye.X, Eye.Y, Eye.Z, Best.X, Best.Y, Best.Z, bFound ? 1 : 0);
		Run->Stage = 1;
		Run->Next = Now + 3.0;
		return true;
	}
	W2Shot(*FString::Printf(TEXT("poi_parts_%s"), *Run->Tag));
	// 截图是**异步**写的：请求完立刻退出会让 png 根本没落盘（W2 第一版就是这样丢了两张图）。
	Run->Stage = 3;
	Run->Next = Now + 3.0;
	return true;
}

bool TickW2PoiDone()
{
	if (!GW2Poi.IsValid())
	{
		return false;
	}
	GW2Poi.Reset();
	FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.w2poi"));
	return false;
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldW2GrassCommand(
    TEXT("world.w2grass"),
    TEXT("W2: one 2 m-eye screenshot + measured grass density per biome (plains/forest/desert/"
         "volcano/alpine) into build/w2. Usage: world.w2grass [autoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FW2GrassRun> Run = MakeShared<FW2GrassRun>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;
	        Run->Biomes = {0, 1, 2, 3, 5};
	        Run->Stage = 0;
	        GW2Grass = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GW2Grass.IsValid())
		            {
			            return false;
		            }
		            if (FPlatformTime::Seconds() < GW2Grass->StartAt)
		            {
			            return true;
		            }
		            return TickW2Grass(Delta);
	            }),
	            0.0f);
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldW2PoiCommand(
    TEXT("world.w2poi"),
    TEXT("W2: same camera on the nearest POI, writes build/w2/poi_parts_<tag>.png. "
         "Usage: world.w2.legacyparts 1|0 then world.w2poi before|after"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FW2PoiRun> Run = MakeShared<FW2PoiRun>();
	        Run->World = World;
	        Run->Tag = Args.Num() > 0 ? Args[0] : TEXT("shot");
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;
	        GW2Poi = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GW2Poi.IsValid())
		            {
			            return false;
		            }
		            if (FPlatformTime::Seconds() < GW2Poi->StartAt)
		            {
			            return true;
		            }
		            if (GW2Poi.IsValid() && GW2Poi->Stage == 3)
		            {
			            if (FPlatformTime::Seconds() < GW2Poi->Next)
			            {
				            return true;
			            }
			            return TickW2PoiDone();
		            }
		            return TickW2Poi(Delta);
	            }),
	            0.0f);
        }));

// ---------------------------------------------------------------------------
// W1 转轨：world.w1geo - 几何草的三张验收图（0-12 m / 12-40 m / 40 m 外无草）
//
//   grass_geo_2m.png  : 眼高 1.7 m，pitch -22 度 - 必须能看出草叶几何与三个物种的层次
//   grass_geo_10m.png : 同眼高，pitch -10 度 - 12 m 内的几何草密度
//   grass_geo_30m.png : 同眼高，pitch -3.2 度 - 30 m 内全是几何草，40 m 外没有草卡色块
//
// 同一进程里还会跑 world.veg.measure 20 / 5 与 world.veg.stats，数字进报告。
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const W1GeoShotDir = TEXT("build/w1");

struct FW1GeoRun
{
	TWeakObjectPtr<UWorld> World;
	bool bAutoQuit = true;
	int32 Stage = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	FVector Eye = FVector::ZeroVector;
	float Yaw = 30.0f;
};

TSharedPtr<FW1GeoRun> GW1GeoRun;

void W1GeoShot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / W1GeoShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / W1GeoShotDir / (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[W1GEO] shot %s"), *Path);
}

bool TickW1GeoShots(float DeltaTime)
{
	FW1GeoRun* Run = GW1GeoRun.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GW1GeoRun.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (PC == nullptr || Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		Run->Next = Now + 0.25;
		return true;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();

	switch (Run->Stage)
	{
	case 0:
	{
		float ForestYaw = 30.0f;
		E9FindForest(Terrain, Pawn->GetActorLocation(), Run->Eye, ForestYaw);
		Run->Yaw = ForestYaw;
		Run->Eye.Z = static_cast<float>(Terrain.SampleHeightCm(
		                 FMath::FloorToInt(Run->Eye.X / 100.0f),
		                 FMath::FloorToInt(Run->Eye.Y / 100.0f))) +
		             170.0f;
		// pitch -22: the player's own eye line, looking at the grass 2-4 m away
		VegStagePlayer(World, Run->Eye, FRotator(-22.0f, Run->Yaw, 0.0f));
		PC->SetControlRotation(FRotator(-22.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 6.0;
		Run->Stage = 1;
		return true;
	}
	case 1:
		W1GeoShot(TEXT("grass_geo_2m"));
		Run->Next = Now + 1.5;
		Run->Stage = 2;
		return true;
	case 2:
		PC->SetControlRotation(FRotator(-10.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 2.5;
		Run->Stage = 3;
		return true;
	case 3:
		W1GeoShot(TEXT("grass_geo_10m"));
		Run->Next = Now + 1.5;
		Run->Stage = 4;
		return true;
	case 4:
		PC->SetControlRotation(FRotator(-3.2f, Run->Yaw, 0.0f));
		Run->Next = Now + 2.5;
		Run->Stage = 5;
		return true;
	case 5:
		W1GeoShot(TEXT("grass_geo_30m"));
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("world.veg.measure 20"));
			GEngine->Exec(World, TEXT("world.veg.measure 5"));
			GEngine->Exec(World, TEXT("world.veg.stats"));
			// ---- density ladder: same camera, 1x (the literal spec) and 6x, so the report can
			// show what "密集" costs in instances / triangles (default is 3x) ----
			GEngine->Exec(World, TEXT("world.w1.grassdensity 1"));
			GEngine->Exec(World, TEXT("world.veg.rebuild"));
		}
		PC->SetControlRotation(FRotator(-22.0f, Run->Yaw, 0.0f));
		Run->Next = Now + 5.0;
		Run->Stage = 6;
		return true;
	case 6:
		// re-issue the pose: the pawn drifts while the world streams right after a rebuild
		VegStagePlayer(World, Run->Eye, FRotator(-22.0f, Run->Yaw, 0.0f));
		PC->SetControlRotation(FRotator(-22.0f, Run->Yaw, 0.0f));
		W1GeoShot(TEXT("grass_geo_2m_d1"));
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("world.veg.stats"));
			GEngine->Exec(World, TEXT("world.w1.grassdensity 6"));
			GEngine->Exec(World, TEXT("world.veg.rebuild"));
		}
		Run->Next = Now + 5.0;
		Run->Stage = 7;
		return true;
	case 7:
		VegStagePlayer(World, Run->Eye, FRotator(-22.0f, Run->Yaw, 0.0f));
		PC->SetControlRotation(FRotator(-22.0f, Run->Yaw, 0.0f));
		W1GeoShot(TEXT("grass_geo_2m_d6"));
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("world.veg.stats"));
			GEngine->Exec(World, TEXT("world.w1.grassdensity 3"));
			GEngine->Exec(World, TEXT("world.veg.rebuild"));
		}
		Run->Next = Now + 3.0;
		Run->Stage = 8;
		return true;
	default:
		UE_LOG(LogWorldVeg, Display, TEXT("[W1GEO] done"));
		GW1GeoRun.Reset();
		if (Run->bAutoQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.w1geo"));
		}
		return false;
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldVegW1GeoCommand(
    TEXT("world.w1geo"),
    TEXT("W1 geometry-grass acceptance shots (0-12 m / 12-40 m / >40 m no cards) into build/w1."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FW1GeoRun> Run = MakeShared<FW1GeoRun>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;
	        GW1GeoRun = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GW1GeoRun.IsValid())
		            {
			            return false;
		            }
		            if (FPlatformTime::Seconds() < GW1GeoRun->StartAt)
		            {
			            return true;
		            }
		            return TickW1GeoShots(Delta);
	            }),
	            0.0f);
        }));

// ---------------------------------------------------------------------------
// W3: ground-pattern isolation + acceptance shots.
//
// One process, one camera, N material variants, one PNG per (eye height, variant).
// Every frame is the SAME pose, so the only variable between shots is the material
// instance - that is what makes the tile-repeat A/B readable.
//
//   world.w3shot <prefix> <tileX> <tileY> <yaw> <eyes> <variants> [autoQuit]
//     eyes     : "200:-10+1000:-12+5000:-20"   eye height cm : pitch deg
//     variants : "base=+nonormal=/Game/Environment/Materials/Instances/MI_W3_NoNormal"
//                (empty path = the shipped MI_GroundTerrain_S50)
//   world.w3grade  : the three W3 acceptance poses (ground_2m/10m/50m) at tile -224,574
// ---------------------------------------------------------------------------
namespace
{
const TCHAR* const W3ShotDir = TEXT("build/w3");
const TCHAR* const W3DefaultGroundMi =
    TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_S50."
         "MI_GroundTerrain_S50");

struct FW3Eye
{
	float HeightCm = 170.0f;
	float Pitch = -8.0f;
	FString Label;
};

struct FW3Variant
{
	FString Label;
	FString MaterialPath;
};

struct FW3ShotRun
{
	TWeakObjectPtr<UWorld> World;
	FVector Ground = FVector::ZeroVector;
	float Yaw = 35.0f;
	TArray<FW3Eye> Eyes;
	TArray<FW3Variant> Variants;
	FString Prefix;
	int32 EyeIndex = 0;
	int32 VariantIndex = 0;
	int32 Stage = 0;
	bool bApplied = false;
	bool bAutoQuit = true;
	double Next = 0.0;
	double StartAt = 0.0;
};

TSharedPtr<FW3ShotRun> GW3Run;

void W3Shot(const FString& Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / W3ShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / W3ShotDir / (Name + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[W3] shot %s -> %s"), *Name, *Path);
}

FString W3EyeLabel(float HeightCm)
{
	const float Meters = HeightCm / 100.0f;
	if (FMath::IsNearlyEqual(Meters, FMath::RoundToFloat(Meters), 0.01f))
	{
		return FString::Printf(TEXT("%gm"), FMath::RoundToFloat(Meters));
	}
	return FString::Printf(TEXT("%.1fm"), Meters);
}

float W3GroundZ(UWorld* World, const FVector& At)
{
	float Z = At.Z;
	if (USimSubsystem* Sim = USimSubsystem::Get(World))
	{
		if (Sim->IsRuntimeReady())
		{
			const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
			const float SimZ = static_cast<float>(
			    Runtime.GroundHeightCm(FMath::FloorToInt(At.X / 100.0f),
			                           FMath::FloorToInt(At.Y / 100.0f)));
			Z = SurfaceZAt(World, Runtime, At.X, At.Y, SimZ);
		}
	}
	return Z;
}

/** W3 grass-colour A/B: -1 off, 0 = wet (DryTint 1,1,1), 1 = dry (DryGrassTint). */
int32 GW3GrassTintMode = -1;

/** Paint every geometry-grass bucket with M_Grass_Dry + the selected DryTint. */
int32 W3PaintGrass(UWorld* World, int32 Mode)
{
	if (World == nullptr || Mode < 0)
	{
		return 0;
	}
	const TCHAR* Path = Mode == 0
	                        ? TEXT("/Game/Realistic/Materials/S28/M_S28_grass_medium_01."
	                               "M_S28_grass_medium_01")
	                        : (Mode == 2
	                               ? TEXT("/Game/Environment/Materials/Instances/"
	                                      "MI_CrystalGlow_Cyan.MI_CrystalGlow_Cyan")
	                               : DryGrassMaterial);
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, Path);
	if (Material == nullptr)
	{
		UE_LOG(LogWorldVeg, Warning, TEXT("[W3] grass A/B: material missing %s"), Path);
		return 0;
	}
	int32 Painted = 0;
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
		    It->GetBuckets();
		for (int32 Index = 0; Index < Buckets.Num() && Index < GBucketCount; ++Index)
		{
			if (Buckets[Index] == nullptr || GBucketDefs[Index].Layer != EVegLayer::NearGeometry)
			{
				continue;
			}
			Buckets[Index]->SetMaterial(0, Material);
			++Painted;
		}
	}
	UE_LOG(LogWorldVeg, Display, TEXT("[W3] grass A/B: %s (%s) on %d geometry buckets"),
	       Mode == 0 ? TEXT("wet") : (Mode == 2 ? TEXT("cyan") : TEXT("dry")),
	       *Material->GetName(), Painted);
	return Painted;
}

/**
 * W3: place the eye exactly HeightCm above the rendered surface.
 *
 * PropStageAt (E5) lifts the eye when its 40 m forward ray hits anything - which is always
 * on a shot that looks DOWN at the ground, so the "2 m" grass frames were silently shot from
 * 17 m up (log: eye=6263 pitch=-38). A ground A/B needs the exact pose, so this path does no
 * collision lift; the pose comes from the command line.
 */
void W3StageExact(UWorld* World, const FVector& Ground, float Pitch, float Yaw, float HeightCm,
                  APlayerController* PC)
{
	const float GroundZ = W3GroundZ(World, Ground);
	const FVector Eye(Ground.X, Ground.Y, GroundZ + HeightCm);
	const FRotator Rotation(Pitch, Yaw, 0.0f);
	VegStagePlayer(World, Eye, Rotation);
	if (PC != nullptr)
	{
		PC->SetControlRotation(Rotation);
	}
	UE_LOG(LogWorldVeg, Display, TEXT("[W3] stage exact eye=(%.0f,%.0f,%.0f) height=%.0f"),
	       Eye.X, Eye.Y, Eye.Z, HeightCm);
}

void W3ApplyGround(UWorld* World, const FString& Path)
{
	AFactoryWorldView* View = FindWorldView(World);
	if (View == nullptr)
	{
		UE_LOG(LogWorldVeg, Warning, TEXT("[W3] shot: world view missing"));
		return;
	}
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(
	    nullptr, Path.IsEmpty() ? W3DefaultGroundMi : *Path);
	if (Material == nullptr)
	{
		UE_LOG(LogWorldVeg, Warning, TEXT("[W3] material missing: %s"),
		       Path.IsEmpty() ? W3DefaultGroundMi : *Path);
		return;
	}
	View->SetTerrainMeshMaterial(Material);
	UE_LOG(LogWorldVeg, Display, TEXT("[W3] ground -> %s"), *Material->GetPathName());
}

bool TickW3Shots(float /*DeltaTime*/)
{
	FW3ShotRun* Run = GW3Run.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr || Run->Eyes.Num() == 0 || Run->Variants.Num() == 0)
	{
		GW3Run.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	if (PC == nullptr || PC->GetPawn() == nullptr)
	{
		Run->Next = Now + 0.25;
		return true;
	}
	switch (Run->Stage)
	{
	case 0:
	{
		if (UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World))
		{
			Veg->bApplyGround = false;
		}
		const FW3Eye& Eye = Run->Eyes[Run->EyeIndex];
		W3StageExact(World, Run->Ground, Eye.Pitch, Run->Yaw, Eye.HeightCm, PC);
		// the scatter/vista windows stream around the PLAYER, so a teleport needs a rebuild
		// before the shot or the frame shows the previous biome's vegetation (W2 lesson)
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("world.veg.rebuild"));
		}
		UE_LOG(LogWorldVeg, Display,
		       TEXT("[W3] stage eye=%s pitch=%.1f yaw=%.1f ground=(%.0f,%.0f,%.0f)"), *Eye.Label,
		       Eye.Pitch, Run->Yaw, Run->Ground.X, Run->Ground.Y, Run->Ground.Z);
		Run->Next = Now + 4.0;
		Run->Stage = 1;
		return true;
	}
	case 1:
	{
		// reposition (cheap, keeps the terrain LOD window honest) and swap the material
		const FW3Eye& Eye = Run->Eyes[Run->EyeIndex];
		const FW3Variant& Variant = Run->Variants[Run->VariantIndex];
		W3StageExact(World, Run->Ground, Eye.Pitch, Run->Yaw, Eye.HeightCm, PC);
		W3ApplyGround(World, Variant.MaterialPath);
		if (Run->VariantIndex == 0 && GEngine != nullptr)
		{
			// second rebuild, after the terrain LOD window has settled around the new pose:
			// the first one (stage 0) ran before the rendered surface for that tile existed
			GEngine->Exec(World, TEXT("world.veg.rebuild"));
			Run->Next = Now + 3.2;
		}
		else
		{
			Run->Next = Now + 1.4;
		}
		Run->Stage = 2;
		return true;
	}
	case 2:
	{
		const FW3Eye& Eye = Run->Eyes[Run->EyeIndex];
		const FW3Variant& Variant = Run->Variants[Run->VariantIndex];
		const bool bSingleVariant = Run->Variants.Num() == 1;
		// grass-colour A/B: painted at the last moment, AFTER the rebuild, so a rebuild that
		// re-applies bucket materials cannot overwrite the DryTint MID
		W3PaintGrass(World, GW3GrassTintMode);
		FString Name = bSingleVariant
		                   ? FString::Printf(TEXT("%s_%s"), *Run->Prefix, *Eye.Label)
		                   : FString::Printf(TEXT("%s_%s_%s"), *Run->Prefix, *Eye.Label,
		                                     *Variant.Label);
		W3Shot(Name);
		++Run->VariantIndex;
		if (Run->VariantIndex >= Run->Variants.Num())
		{
			Run->VariantIndex = 0;
			++Run->EyeIndex;
		}
		if (Run->EyeIndex >= Run->Eyes.Num())
		{
			UE_LOG(LogWorldVeg, Display, TEXT("[W3] done (%d eyes)"), Run->Eyes.Num());
			// hold the process alive long enough for the last async screenshot write
			Run->Stage = 3;
			Run->Next = Now + 2.5;
			return true;
		}
		Run->Stage = 0;
		Run->Next = Now + 1.6;
		return true;
	}
	case 3:
		GW3Run.Reset();
		if (Run->bAutoQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.w3shot"));
		}
		return false;
	default:
		break;
	}
	GW3Run.Reset();
	return false;
}

void W3Start(UWorld* World, const TArray<FString>& Args)
{
	if (World == nullptr || Args.Num() < 6)
	{
		UE_LOG(LogWorldVeg, Warning,
		       TEXT("[W3] usage: world.w3shot <prefix> <tileX> <tileY> <yaw> <eyes> "
		            "<variants> [autoQuit]"));
		return;
	}
	TSharedPtr<FW3ShotRun> Run = MakeShared<FW3ShotRun>();
	Run->World = World;
	Run->Prefix = Args[0];
	const int32 TileX = FCString::Atoi(*Args[1]);
	const int32 TileY = FCString::Atoi(*Args[2]);
	Run->Ground = FVector((TileX + 0.5f) * 100.0f, (TileY + 0.5f) * 100.0f, 0.0f);
	Run->Yaw = FCString::Atof(*Args[3]);

	TArray<FString> EyeTokens;
	Args[4].ParseIntoArray(EyeTokens, TEXT("+"), true);
	for (const FString& Token : EyeTokens)
	{
		FString HeightText = Token;
		FString PitchText = TEXT("-8");
		Token.Split(TEXT(":"), &HeightText, &PitchText);
		FW3Eye Eye;
		Eye.HeightCm = FCString::Atof(*HeightText);
		Eye.Pitch = FCString::Atof(*PitchText);
		Eye.Label = W3EyeLabel(Eye.HeightCm);
		Run->Eyes.Add(Eye);
	}

	TArray<FString> VariantTokens;
	Args[5].ParseIntoArray(VariantTokens, TEXT("+"), true);
	for (const FString& Token : VariantTokens)
	{
		FW3Variant Variant;
		FString Label = Token;
		FString Path;
		Token.Split(TEXT("="), &Label, &Path);
		Variant.Label = Label.IsEmpty() ? FString(TEXT("v")) : Label;
		Variant.MaterialPath = Path;
		Run->Variants.Add(Variant);
	}
	if (Run->Variants.Num() == 0)
	{
		Run->Variants.Add(FW3Variant{TEXT("base"), TEXT("")});
	}
	Run->bAutoQuit = Args.Num() < 7 || FCString::Atoi(*Args[6]) != 0;
	Run->StartAt = FPlatformTime::Seconds() + 8.0;
	Run->Ground.Z = W3GroundZ(World, Run->Ground);
	GW3Run = Run;
	FTSTicker::GetCoreTicker().AddTicker(
	    FTickerDelegate::CreateLambda([](float Delta) -> bool
	    {
		    if (!GW3Run.IsValid())
		    {
			    return false;
		    }
		    if (FPlatformTime::Seconds() < GW3Run->StartAt)
		    {
			    return true;
		    }
		    return TickW3Shots(Delta);
	    }),
	    0.0f);
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldW3ShotCommand(
    TEXT("world.w3shot"),
    TEXT("W3: same-camera ground material A/B and acceptance shots into build/w3. "
         "Usage: world.w3shot <prefix> <tileX> <tileY> <yaw> <eyes> <variants> [autoQuit]; "
         "eyes='200:-10+5000:-20', variants='base=+white=/Game/.../MI_W3_White'"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World) { W3Start(World, Args); }));

// ---------------------------------------------------------------------------
// W3: world.w3grass <wet|dry> - debug switch that paints EVERY geometry-grass bucket
// with the same M_Grass_Dry material, only changing DryTint. That is the honest A/B for the
// dry-grass colour: identical geometry, identical light, one vector parameter apart.
// The shipped behaviour (arid buckets dry, humid buckets untouched S28) is what
// AFactoryVegetationScatter does on its own; this command only exists for the evidence frame.
// ---------------------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GWorldW3GrassCommand(
    TEXT("world.w3grass"),
    TEXT("W3: force all geometry grass to M_Grass_Dry with DryTint=wet(1,1,1) or "
         "dry(0.90,0.84,0.45) for the dry/wet colour A/B. Usage: world.w3grass wet|dry"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        const bool bDry = Args.Num() > 0 && Args[0].Equals(TEXT("dry"),
	                                                           ESearchCase::IgnoreCase);
	        const bool bCyan = Args.Num() > 0 && Args[0].Equals(TEXT("cyan"),
	                                                            ESearchCase::IgnoreCase);
	        GW3GrassTintMode = bCyan ? 2 : (bDry ? 1 : 0);
	        // also painted from the shot tick (this call usually precedes the newgame actor)
	        W3PaintGrass(World, GW3GrassTintMode);
        }));

// ---------------------------------------------------------------------------
// W4: tree removal automation
//   world.trees.removeat <x> <y>  : cut the nearest tree to a world XY (within 5 m)
//   world.trees.removedcount      : print tree instances / removed / wood / sidecar chunk count
// Both find the live AFactoryVegetationScatter actor, so they work on a fresh -ExecCmds run.
// ---------------------------------------------------------------------------
namespace
{
AFactoryVegetationScatter* FindTreeScatter(UWorld* World)
{
	if (World == nullptr)
	{
		return nullptr;
	}
	for (TActorIterator<AFactoryVegetationScatter> It(World); It; ++It)
	{
		return *It;
	}
	return nullptr;
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldTreesRemoveAt(
    TEXT("world.trees.removeat"),
    TEXT("W4: cut the nearest tree to world (x,y) cm. Usage: world.trees.removeat <x> <y>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (Args.Num() < 2 || World == nullptr)
	        {
		        UE_LOG(LogWorldVeg, Warning, TEXT("[W4] usage: world.trees.removeat <x> <y>"));
		        return;
	        }
	        AFactoryVegetationScatter* Scatter = FindTreeScatter(World);
	        if (Scatter == nullptr)
	        {
		        UE_LOG(LogWorldVeg, Warning, TEXT("[W4] trees.removeat: no scatter actor"));
		        return;
	        }
	        const FVector Target(FCString::Atof(*Args[0]), FCString::Atof(*Args[1]), 0.0f);
	        int32 Species = INDEX_NONE;
	        int32 Wood = 0;
	        if (Scatter->RemoveTreeNear(Target, 500.0f, Species, Wood))
	        {
		        UE_LOG(LogWorldVeg, Display,
		               TEXT("[W4] trees.removeat %.0f,%.0f -> species=%d wood=+%d remaining=%d"),
		               Target.X, Target.Y, Species, Wood, Scatter->GetTreeInstanceCount());
	        }
	        else
	        {
		        UE_LOG(LogWorldVeg, Warning,
		               TEXT("[W4] trees.removeat %.0f,%.0f: no tree within 5 m"), Target.X, Target.Y);
	        }
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldTreesRemovedCount(    TEXT("world.trees.removedcount"),
    TEXT("W4: print tree instance count, removed count, wood total and loaded sidecar chunks"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        AFactoryVegetationScatter* Scatter = FindTreeScatter(World);
	        if (Scatter == nullptr)
	        {
		        UE_LOG(LogWorldVeg, Warning, TEXT("[W4] trees.removedcount: no scatter actor"));
		        return;
	        }
	        UE_LOG(LogWorldVeg, Display,
	               TEXT("[W4] trees: instances=%d removed=%d wood=%d sidecarChunks=%d"),
	               Scatter->GetTreeInstanceCount(), Scatter->GetRemovedTreeCount(),
	               Scatter->GetTreeWoodCount(),
	               Scatter->RemovedTreesByChunk.Num());
        }));

// ---------------------------------------------------------------------------
// W4: tree evidence frames - one process, same camera before/after a cut, plus the
// 2 m near shot and the 300 m tree-line shot.
//   world.w4trees [autoQuit=1]
// ---------------------------------------------------------------------------
namespace
{
struct FW4TreeShotRun
{
	TWeakObjectPtr<UWorld> World;
	FVector Forest = FVector::ZeroVector;
	FVector Eye = FVector::ZeroVector;
	float Yaw = 30.0f;
	int32 Stage = 0;
	double Next = 0.0;
	bool bAutoQuit = true;
};
TSharedPtr<FW4TreeShotRun> GW4TreeShots;

void W4TreeShot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / TEXT("build/w4")), true);
	const FString Path = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / TEXT("build/w4") / (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldVeg, Display, TEXT("[W4TREESHOT] %s"), *Path);
}

bool TickW4TreeShots(float DeltaTime)
{
	FW4TreeShotRun* Run = GW4TreeShots.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GW4TreeShots.Reset();
		return false;
	}
	if (FPlatformTime::Seconds() < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (PC == nullptr || Pawn == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		Run->Next = FPlatformTime::Seconds() + 0.25;
		return true;
	}
	AFactoryVegetationScatter* Scatter = FindTreeScatter(World);
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	switch (Run->Stage)
	{
	case 0:
		E9FindForest(Runtime.GetTerrain(), Pawn->GetActorLocation(), Run->Forest, Run->Yaw);
		Run->Eye = Run->Forest + FVector(0.0f, 0.0f, 170.0f);
		VegStagePlayer(World, Run->Eye, FRotator(-6.0f, Run->Yaw, 0.0f));
		PC->SetControlRotation(FRotator(-6.0f, Run->Yaw, 0.0f));
		if (UFactoryVegetationScatterSubsystem* Veg = VegFromWorld(World))
		{
			Veg->SetDensityScale(1.0f);
			Veg->Rebuild(/*bForce=*/true);
		}
		Run->Next = FPlatformTime::Seconds() + 12.0;
		Run->Stage = 1;
		return true;
	case 1:
		W4TreeShot(TEXT("trees_pcg_2m"));
		Run->Next = FPlatformTime::Seconds() + 2.5;
		Run->Stage = 2;
		return true;
	case 2:
		W4TreeShot(TEXT("tree_delete_before"));
		if (Scatter != nullptr)
		{
			const FVector Forward = PC->GetControlRotation().Vector();
			int32 Species = INDEX_NONE;
			int32 Wood = 0;
			bool bCut = Scatter->RemoveTreeNear(Run->Eye + Forward * 900.0f, 2500.0f, Species, Wood);
			if (!bCut)
			{
				bCut = Scatter->RemoveTreeNear(Run->Eye + Forward * 1500.0f, 4000.0f, Species, Wood);
			}
			UE_LOG(LogWorldVeg, Display,
			       TEXT("[W4TREESHOT] cut=%d species=%d wood=+%d remaining=%d"),
			       bCut ? 1 : 0, Species, Wood, Scatter->GetTreeInstanceCount());
		}
		Run->Next = FPlatformTime::Seconds() + 2.5;
		Run->Stage = 3;
		return true;
	case 3:
		W4TreeShot(TEXT("tree_delete_after"));
		VegStagePlayer(World, Run->Forest + FVector(0.0f, 0.0f, 2500.0f),
		               FRotator(-10.0f, Run->Yaw, 0.0f));
		PC->SetControlRotation(FRotator(-10.0f, Run->Yaw, 0.0f));
		Run->Next = FPlatformTime::Seconds() + 5.0;
		Run->Stage = 4;
		return true;
	case 4:
		W4TreeShot(TEXT("trees_pcg_far"));
		if (Scatter != nullptr)
		{
			UE_LOG(LogWorldVeg, Display,
			       TEXT("[W4TREESHOT] final instances=%d removed=%d wood=%d chunks=%d"),
			       Scatter->GetTreeInstanceCount(), Scatter->GetRemovedTreeCount(),
			       Scatter->GetTreeWoodCount(), Scatter->RemovedTreesByChunk.Num());
		}
		Run->Next = FPlatformTime::Seconds() + 2.0;
		Run->Stage = 5;
		return true;
	case 5:
		GW4TreeShots.Reset();
		if (Run->bAutoQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.w4trees"));
		}
		return false;
	default:
		GW4TreeShots.Reset();
		return false;
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldW4TreeShots(
    TEXT("world.w4trees"),
    TEXT("W4: tree evidence shots (trees_pcg_2m / tree_delete_before / tree_delete_after / "
         "trees_pcg_far) into build/w4. Usage: world.w4trees [autoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        TSharedPtr<FW4TreeShotRun> Run = MakeShared<FW4TreeShotRun>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        GW4TreeShots = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GW4TreeShots.IsValid())
		            {
			            return false;
		            }
		            return TickW4TreeShots(Delta);
	            }),
	            0.0f);
        }));
// ---------------------------------------------------------------------------
// Z4: 验收命令
//   world.z4.wind  <intensity> <weight> <speed> [sway]  植被风（MPC_Wind_Global_STARTER）
//   world.z4.stats                                     花簇径 / 树近邻间距 / 各桶实例数
//   world.z4.leaf  <contrast> <baseScale> <topScale> [sub] 树冠观感（压平叶片梯度/压 subsurface）
// ---------------------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GWorldZ4LeafCommand(
    TEXT("world.z4.leaf"),
    TEXT("Z8: tree canopy look - rewrite the leaf MIDs' Local Gradient Color Contrast plus the "
         "base/top colour multipliers. Usage: world.z4.leaf <contrast> <baseScale> <topScale> "
         "[subsurfaceScale], e.g. 0.35 1.55 1.05 (flatter, lighter canopy), 0.9 1 1 (palette "
         "defaults) or 0.30 1.10 0.70 0.25 (kill the pale subsurface term)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        AFactoryVegetationScatter* Scatter = FindTreeScatter(World);
	        const float Contrast = Args.Num() > 0 ? FCString::Atof(*Args[0]) : 0.35f;
	        const float BaseScale = Args.Num() > 1 ? FCString::Atof(*Args[1]) : 1.55f;
	        const float TopScale = Args.Num() > 2 ? FCString::Atof(*Args[2]) : 1.05f;
	        const float SubScale = Args.Num() > 3 ? FCString::Atof(*Args[3]) : 1.0f;
	        // 进程级覆盖：即使此刻 actor 还没建好，之后创建 MID 时也会用到这组值。
	        GZ4LeafContrast = FMath::Clamp(Contrast, 0.0f, 2.0f);
	        GZ4LeafBaseScale = FMath::Clamp(BaseScale, 0.0f, 8.0f);
	        GZ4LeafTopScale = FMath::Clamp(TopScale, 0.0f, 8.0f);
	        GZ4LeafSubsurfaceScale = FMath::Clamp(SubScale, 0.0f, 8.0f);
	        if (Scatter == nullptr)
	        {
		        UE_LOG(LogWorldVeg, Display,
		               TEXT("[Z4LEAF] scatter not spawned yet - staged contrast=%.2f base=%.2f "
		                    "top=%.2f sub=%.2f for the next ApplyInstances"),
		               GZ4LeafContrast, GZ4LeafBaseScale, GZ4LeafTopScale, GZ4LeafSubsurfaceScale);
		        return;
	        }
	        Scatter->Z4ApplyLeafLook(GZ4LeafContrast, GZ4LeafBaseScale, GZ4LeafTopScale,
	                                 GZ4LeafSubsurfaceScale);
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldZ4WindCommand(
    TEXT("world.z4.wind"),
    TEXT("Z4: stage MPC_Wind_Global_STARTER for the vegetation materials. Usage: world.z4.wind "
         "<intensity> <weight> <speed> [swayIntensity] - defaults 0.95 1.0 1.15 0.05"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (Args.Num() >= 1)
	        {
		        GZ4WindIntensity = FCString::Atof(*Args[0]);
	        }
	        if (Args.Num() >= 2)
	        {
		        GZ4WindWeight = FCString::Atof(*Args[1]);
	        }
	        if (Args.Num() >= 3)
	        {
		        GZ4WindSpeed = FCString::Atof(*Args[2]);
	        }
	        if (Args.Num() >= 4)
	        {
		        GZ4WindSway = FCString::Atof(*Args[3]);
	        }
	        Z4Wind::Apply(World, GZ4WindIntensity, GZ4WindWeight, GZ4WindSpeed, GZ4WindSway);
	        UE_LOG(LogWorldVeg, Display,
	               TEXT("[Z4WIND] MPC_Wind_Global_STARTER intensity=%.2f weight=%.2f speed=%.2f "
	                    "sway=%.3f"),
	               GZ4WindIntensity, GZ4WindWeight, GZ4WindSpeed, GZ4WindSway);
        }));

namespace
{
/** One connected blob of flower instances (4 m cell flood fill = one clump). */
struct FZ4ClumpStats
{
	FBox2D Bounds = FBox2D(ForceInit);
	int32 Count = 0;
};

/** Connect flower points whose 4 m cells touch (8-neighbourhood), so one blob = one clump. */
void Z4BuildClumps(const TArray<FVector2D>& Points, float CellCm, TArray<FZ4ClumpStats>& Out)
{
	constexpr float Cell = 400.0f;
	TMap<FIntPoint, TArray<int32>> CellPoints;
	CellPoints.Reserve(Points.Num());
	for (int32 Index = 0; Index < Points.Num(); ++Index)
	{
		const FIntPoint CellKey(FMath::FloorToInt(Points[Index].X / Cell),
		                        FMath::FloorToInt(Points[Index].Y / Cell));
		CellPoints.FindOrAdd(CellKey).Add(Index);
	}
	TMap<FIntPoint, int32> Visited;
	for (const TPair<FIntPoint, TArray<int32>>& Seed : CellPoints)
	{
		if (Visited.Contains(Seed.Key))
		{
			continue;
		}
		FZ4ClumpStats Clump;
		TArray<FIntPoint> Stack;
		Stack.Add(Seed.Key);
		Visited.Add(Seed.Key, 1);
		while (Stack.Num() > 0)
		{
			const FIntPoint CellKey = Stack.Pop();
			for (const int32 PointIndex : CellPoints[CellKey])
			{
				Clump.Bounds += Points[PointIndex];
				++Clump.Count;
			}
			for (int32 OffsetY = -1; OffsetY <= 1; ++OffsetY)
			{
				for (int32 OffsetX = -1; OffsetX <= 1; ++OffsetX)
				{
					const FIntPoint Next(CellKey.X + OffsetX, CellKey.Y + OffsetY);
					if (!CellPoints.Contains(Next) || Visited.Contains(Next))
					{
						continue;
					}
					Visited.Add(Next, 1);
					Stack.Add(Next);
				}
			}
		}
		Out.Add(Clump);
	}
	(void)CellCm;
}

float Z4Median(TArray<float>& Values)
{
	if (Values.Num() == 0)
	{
		return 0.0f;
	}
	Values.Sort();
	return Values[Values.Num() / 2];
}

float Z4Percentile(TArray<float>& Sorted, float Fraction)
{
	if (Sorted.Num() == 0)
	{
		return 0.0f;
	}
	const int32 Index = FMath::Clamp(FMath::FloorToInt(Fraction * (Sorted.Num() - 1)), 0,
	                                 Sorted.Num() - 1);
	return Sorted[Index];
}
} // namespace

/** Z4 evidence dump; split out of the console command so the command can defer it. */
static void Z4LogVegStats(UWorld* World)
{
	AFactoryVegetationScatter* Scatter = FindTreeScatter(World);
	        if (Scatter == nullptr)
	        {
		        UE_LOG(LogWorldVeg, Display, TEXT("[Z4STATS] no AFactoryVegetationScatter in world"));
		        return;
	        }
	        const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	            Scatter->GetBuckets();
	        TArray<FVector2D> Flowers;
	        TArray<FVector2D> Trees;
	        int32 TotalInstances = 0;
	        int32 ActiveBuckets = 0;
	        int32 GrassToneInstances[3] = {0, 0, 0};
	        TArray<int32> BucketCounts;
	        BucketCounts.Init(0, Buckets.Num());
	        for (int32 BucketIndex = 0; BucketIndex < Buckets.Num(); ++BucketIndex)
	        {
		        UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[BucketIndex].Get();
		        if (Bucket == nullptr)
		        {
			        continue;
		        }
		        const int32 Count = Bucket->GetInstanceCount();
		        BucketCounts[BucketIndex] = Count;
		        if (Count == 0)
		        {
			        continue;
		        }
		        ++ActiveBuckets;
		        TotalInstances += Count;
		        const FBucketDef& Def = GBucketDefs[BucketIndex];
		        const bool bFlowerBucket =
		            Def.Layer == EVegLayer::NearGeometry && Def.Card >= GGeoGrassCount;
		        const bool bTreeBucket = Def.Layer == EVegLayer::Trees;
		        if (IsGrassToneBucket(BucketIndex))
		        {
			        GrassToneInstances[(BucketIndex - GZ4GrassToneBucketFirst) % 3] += Count;
		        }
		        if (!bFlowerBucket && !bTreeBucket)
		        {
			        continue;
		        }
		        for (int32 Instance = 0; Instance < Count; ++Instance)
		        {
			        FTransform Transform;
			        if (!Bucket->GetInstanceTransform(Instance, Transform, /*bWorldSpace=*/true))
			        {
				        continue;
			        }
			        const FVector Location = Transform.GetLocation();
			        if (bFlowerBucket)
			        {
				        Flowers.Add(FVector2D(Location.X, Location.Y));
			        }
			        else
			        {
				        Trees.Add(FVector2D(Location.X, Location.Y));
			        }
		        }
	        }
	        UE_LOG(LogWorldVeg, Display,
	               TEXT("[Z4STATS] buckets=%d instances=%d activeBuckets=%d grassToneRows=%d "
	                    "tones yg=%d dg=%d dry=%d"),
	               Buckets.Num(), TotalInstances, ActiveBuckets, GZ4GrassToneBucketCount,
	               GrassToneInstances[0], GrassToneInstances[1], GrassToneInstances[2]);

	        // Z4: per-layer instance / triangle totals. The rebuild-time "[E2bVEG] stats" line is
	        // printed at frame 2, long before the ground stream has queued in; an acceptance table
	        // read from there under-reports the vegetation, so measure it again once it is settled.
	        // MSVC refuses a scoped enum value directly as the array bound in this TU, so
	        // materialise it into a local constant first (still tied to EVegLayer::Count).
	        constexpr int32 Z4LayerCount = static_cast<int32>(EVegLayer::Count);
	        int32 LayerInstances[Z4LayerCount] = {};
	        std::int64_t LayerTris[Z4LayerCount] = {};
	        int32 LayerBuckets[Z4LayerCount] = {};
	        for (int32 BucketIndex = 0;
	             BucketIndex < Buckets.Num() && BucketIndex < static_cast<int32>(GBucketCount);
	             ++BucketIndex)
	        {
		        if (BucketCounts.IsValidIndex(BucketIndex) == false || BucketCounts[BucketIndex] == 0)
		        {
			        continue;
		        }
		        const FBucketDef& Def = GBucketDefs[BucketIndex];
		        const int32 Layer = FMath::Clamp(static_cast<int32>(Def.Layer), 0,
		                                        static_cast<int32>(EVegLayer::Count) - 1);
		        LayerInstances[Layer] += BucketCounts[BucketIndex];
		        ++LayerBuckets[Layer];
		        if (UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[BucketIndex].Get())
		        {
			        if (UStaticMesh* Mesh = Bucket->GetStaticMesh())
			        {
				        if (Mesh->GetRenderData() != nullptr &&
				            Mesh->GetRenderData()->LODResources.Num() > 0)
				        {
					        const std::int64_t TrisPerInstance =
					            Mesh->GetRenderData()->LODResources[0].IndexBuffer.GetNumIndices() / 3;
					        LayerTris[Layer] += TrisPerInstance * BucketCounts[BucketIndex];
				        }
			        }
		        }
	        }
	        UE_LOG(LogWorldVeg, Display,
	               TEXT("[Z4STATS] layers nearGeo=%d/%lld tris nearCard=%d/%lld tallForb=%d/%lld "
	                    "mid=%d/%lld far=%d/%lld impostor=%d/%lld props=%d/%lld trees=%d/%lld "
	                    "groundCover=%d/%lld"),
	               LayerInstances[0], LayerTris[0], LayerInstances[1], LayerTris[1],
	               LayerInstances[2], LayerTris[2], LayerInstances[3], LayerTris[3],
	               LayerInstances[4], LayerTris[4], LayerInstances[5], LayerTris[5],
	               LayerInstances[6], LayerTris[6], LayerInstances[7], LayerTris[7],
	               LayerInstances[8], LayerTris[8]);

	        // ---- flower clumps ----
	        TArray<FZ4ClumpStats> Clumps;
	        Z4BuildClumps(Flowers, 400.0f, Clumps);
	        TArray<float> Diameters;
	        for (const FZ4ClumpStats& Clump : Clumps)
	        {
		        if (Clump.Count < 3)
		        {
			        continue;   // a 1-2 plant "clump" is noise, not a clump
		        }
		        const FVector2D Size = Clump.Bounds.GetSize();
		        Diameters.Add(FVector2D(Size.X, Size.Y).Size() * 0.5f / 100.0f);
	        }
	        const float ClumpMedian = Z4Median(Diameters);
	        const float ClumpP90 = Z4Percentile(Diameters, 0.90f);
	        const float ClumpMax = Diameters.Num() > 0 ? Diameters.Last() : 0.0f;
	        UE_LOG(LogWorldVeg, Display,
	               TEXT("[Z4STATS] flowers n=%d clusters=%d (>=3 plants) medianDiameter=%.1f m "
	                    "p90=%.1f m max=%.1f m target=3-15 m"),
	               Flowers.Num(), Diameters.Num(), ClumpMedian, ClumpP90, ClumpMax);

	        // ---- tree nearest neighbour spacing ----
	        TArray<float> Nearest;
	        float Density = 0.0f;
	        if (Trees.Num() > 1)
	        {
		        for (int32 A = 0; A < Trees.Num(); ++A)
		        {
			        float Best = TNumericLimits<float>::Max();
			        for (int32 B = 0; B < Trees.Num(); ++B)
			        {
				        if (A == B)
				        {
					        continue;
				        }
				        Best = FMath::Min(Best, static_cast<float>((Trees[A] - Trees[B]).Size()));
			        }
			        Nearest.Add(Best / 100.0f);
		        }
		        // "uniform with the same density" reference: E[NN] = 1 / (2 sqrt(lambda))
		        Density = Trees.Num() / (3.14159265f * 15000.0f * 15000.0f / 10000.0f);
	        }
	        TArray<float> SortedNearest = Nearest;
	        SortedNearest.Sort();
	        const float NearestMedian = Z4Median(Nearest);
	        UE_LOG(LogWorldVeg, Display,
	               TEXT("[Z4STATS] trees n=%d nearestNeighbour median=%.1f m p10=%.1f m p90=%.1f m "
	                    "(uniform@same density would be %.1f m)"),
	               Trees.Num(), NearestMedian, Z4Percentile(SortedNearest, 0.10f),
	               Z4Percentile(SortedNearest, 0.90f),
	               Density > 0.0f ? 0.5f / FMath::Sqrt(Density) : 0.0f);
}

static FAutoConsoleCommandWithWorldAndArgs GWorldZ4StatsCommand(
    TEXT("world.z4.stats"),
    TEXT("Z4: vegetation evidence - flower clump diameter distribution, tree nearest-neighbour "
         "spacing, per-bucket instance / draw-call counts."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const float Delay = Args.Num() > 0 ? FCString::Atof(*Args[0]) : 0.0f;
            if (Delay <= 0.0f || World == nullptr)
            {
                Z4LogVegStats(World);
                return;
            }
            // Screenshot runs execute ExecCmds at frame 0, i.e. before the veg chunk jobs have
            // streamed in - the delay lets the same process take the stats at a settled frame.
            FTimerHandle Handle;
            World->GetTimerManager().SetTimer(
                Handle, FTimerDelegate::CreateLambda([World]() { Z4LogVegStats(World); }), Delay,
                false);
            UE_LOG(LogWorldVeg, Display, TEXT("[Z4STATS] scheduled in %.1f s"), Delay);
        }));
