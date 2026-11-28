// world - S10.8 场景内容表现层实现（资源节点 + 群系道具，全部 HISM）。
#include "FactorySceneContentView.h"

#include "FactoryGame/Core/S7/OreField.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UObject/ConstructorHelpers.h"

#include "FactorySim/Core/World/OreGenerator.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldSceneContent, Display, All);

namespace
{

constexpr float TileCm = static_cast<float>(World::Game::TileSizeCm);

/** 矿种 → /Game/Art/Nodes 资产名（下标 = WorldGen::OreType，12 个）。
 *  清单第 4 项（GTNH 矿种）：褐铁矿沿用磁铁矿网格，天然气/油砂用油苗网格，硫磺/铝土矿用石料网格，
 *  独居石/锂辉石/沥青铀矿用稀有矿网格（仓库里尚无专属网格，属回退）。 */
const TCHAR* const NodeAssetByOre[] = {
    TEXT("SM_Node_IronOre"), TEXT("SM_Node_CopperOre"), TEXT("SM_Node_Coal"),
    TEXT("SM_Node_Stone"),   TEXT("SM_Node_OilSeep"),   TEXT("SM_Node_RareOre"),
    TEXT("SM_Node_IronOre"), TEXT("SM_Node_OilSeep"),   TEXT("SM_Node_Stone"),
    TEXT("SM_Node_Stone"),   TEXT("SM_Node_RareOre"),   TEXT("SM_Node_RareOre"),
};
static_assert(UE_ARRAY_COUNT(NodeAssetByOre) == World::WorldGen::OreTypeCount,
              "S10.8: every OreType needs a node mesh");

/** 道具种类 → /Game/Art/Props 资产名（下标 = EScenePropKind）。 */
const TCHAR* const PropAssetByKind[] = {
    TEXT("SM_Prop_PineTree"),      TEXT("SM_Prop_FernCluster"),
    TEXT("SM_Prop_MushroomCluster"), TEXT("SM_Prop_AlienTree"),
    TEXT("SM_Prop_BoulderCluster"), TEXT("SM_Prop_CrystalFormation"),
    TEXT("SM_Prop_GrassTuft"),     TEXT("SM_Prop_RuinedPillar"),
};
static_assert(UE_ARRAY_COUNT(PropAssetByKind) == ScenePropKindCount, "S10.8: prop kind/asset count");

/** E8：遗迹柱位的低模兜底资产（扫描巨砾）。写实/高模开关被关掉时，这个位以前会画
 *  /Game/Art/Props/SM_Prop_RuinedPillar（白色混凝土柱），现在换成同一颗扫描岩石，
 *  并按 300 cm 归一化 —— 原始 FBX 尺度不定，不能直接当世界尺寸用。 */
const TCHAR* const E8PillarRockAssetPath =
    TEXT("/Game/Environment/Props/forest_american_rock_boulder_stone_large_01/"
         "SM_forest_american_rock_boulder_stone_large_01."
         "SM_forest_american_rock_boulder_stone_large_01");
constexpr float E8PillarRockTargetCm = 300.0f;
/** 归一化系数（ResolvePropMesh 载入后算一次；0 = 还没算）。 */
float GE8PillarRockNormScale = 0.0f;

/**
 * E8 收尾：**低模矿脉节点**换成扫描岩石。
 *
 * 画面里那颗「白灰色多面体石头」不是柱位，而是矿脉节点（`/Game/Art/Nodes/SM_Node_*`）——
 * 它在四种机位里都出现（草地/岸线/起伏都有矿脉），低模、无贴图、出戏。
 * 矿种语义不能丢，所以按矿种给不同的扫描岩石 + 不同体量（2–3 m 档），
 * 并且**只换外观**：`OreType` / 储量 / 交互距离 / 掉落全都不动。
 */
struct FE8ScanLook
{
	const TCHAR* Path = nullptr;
	float TargetCm = 0.0f;
};

#define E8_ROCK(Name)                                                                              \
	TEXT("/Game/Environment/Props/" Name "/SM_" Name ".SM_" Name)
const FE8ScanLook E8NodeLookByOre[World::WorldGen::OreTypeCount] = {
    /*0 IronOre   */ {E8_ROCK("forest_american_rock_boulder_stone_large_02"), 280.0f},
    /*1 CopperOre */ {E8_ROCK("forest_american_rock_boulder_stone_medium_03"), 200.0f},
    /*2 Coal      */ {E8_ROCK("forest_american_rock_boulder_stone_small_05"), 130.0f},
    /*3 Stone     */ {E8_ROCK("forest_american_rock_boulder_stone_large_01"), 300.0f},
    /*4 OilSeep   */ {E8_ROCK("forest_american_rock_flat_stone_large"), 220.0f},
    /*5 RareOre   */ {E8_ROCK("forest_american_rock_cluster_stone_medium"), 190.0f},
    /*6 IronOre   */ {E8_ROCK("forest_american_rock_boulder_stone_large_01"), 260.0f},
    /*7 OilSeep   */ {E8_ROCK("forest_american_rock_flat_stone_medium_02"), 180.0f},
    /*8 Stone     */ {E8_ROCK("forest_american_rock_boulder_stone_medium_02"), 210.0f},
    /*9 Stone     */ {E8_ROCK("forest_american_rock_boulder_stone_medium_03"), 200.0f},
    /*10 RareOre  */ {E8_ROCK("forest_american_rock_cluster_stone_medium"), 170.0f},
    /*11 RareOre  */ {E8_ROCK("forest_american_rock_flat_stone_large"), 200.0f},
};
#undef E8_ROCK

/** 节点归一化系数 / 单位网格底部（cm）：载入时算一次。 */
float GE8NodeNormScale[World::WorldGen::OreTypeCount] = {};
float GE8NodeBottomCm[World::WorldGen::OreTypeCount] = {};
/** E9：归一化后该矿种节点在世界里的自身高度（cm，scale=1），用来算「按自身高度下沉」。 */
float GE9NodeHeightCm[World::WorldGen::OreTypeCount] = {};

/**
 * E9（用户「石头还是没有放进地里，全都平放在表面」）。
 *
 * E8 把矿脉节点换成了扫描岩石，但只做了「包围盒底边贴地」—— 于是 3 m 的巨石**整块**立在
 * 地面上，从侧面看就是「平放在表面」。E9 改成：
 *   * 下沉 = rand(0.50, 0.75) × 该石头自身的世界高度（不是固定 cm），再加 5–10 cm；
 *   * 俯仰/横滚跟随地形法线（上限 38°），斜坡上的石头是「嵌进坡里」而不是立在坡面上；
 *   * 扁平石板（forest_american_rock_flat_stone_*）天然像「贴在地上」，用户点名它最像，
 *     所以矿脉节点里凡是本来用 flat_stone 的矿种，50 % 换成巨石外观（数量 −50 %）。
 */
constexpr float E9RockSinkMinFraction = 0.50f;
constexpr float E9RockSinkMaxFraction = 0.75f;
constexpr float E9RockExtraSinkMinCm = 5.0f;
constexpr float E9RockExtraSinkMaxCm = 10.0f;
constexpr float E9RockNormalAlignMaxDeg = 38.0f;

/**
 * E9：扁平石板（forest_american_rock_flat_stone_*）减量 50 %。
 *
 * 「扁平石板天然平放，它看起来最像贴在地上」—— 用户点名。矿脉节点里本来是 flat_stone 的三
 * 个矿种（油苗 4/7、稀有矿 11）一半概率改用**另一矿种桶里已有的巨石网格**，所以不加桶、不加
 * 资产、不加 draw call，只是把石板换成石头。映射值 = 借用哪个矿种的桶（-1 = 不替换）。
 */
const int32 E9FlatSlabBoulderByOre[World::WorldGen::OreTypeCount] = {
    -1, // 0  IronOre
    -1, // 1  CopperOre
    -1, // 2  Coal
    -1, // 3  Stone
    9,  // 4  OilSeep  (flat_stone_large)     -> Stone 桶的 boulder_stone_medium_03
    1,  // 5  RareOre
    -1, // 6  IronOre
    1,  // 7  OilSeep  (flat_stone_medium_02) -> Copper 桶的 boulder_stone_medium_03
    -1, // 8  Stone
    -1, // 9  Stone
    -1, // 10 RareOre
    5,  // 11 RareOre  (flat_stone_large)     -> RareOre 桶的 cluster_stone_medium
};

/** E9：地形法线（由 1 m 的地形高度差得出），用于石头/石板贴合坡面。 */
FQuat E9TerrainNormalQuat(const World::WorldGen::TerrainGenerator& Terrain, int32 TileX, int32 TileY)
{
	const float Hx = static_cast<float>(Terrain.SampleHeightCm(TileX + 1, TileY) -
	                                    Terrain.SampleHeightCm(TileX - 1, TileY));
	const float Hy = static_cast<float>(Terrain.SampleHeightCm(TileX, TileY + 1) -
	                                    Terrain.SampleHeightCm(TileX, TileY - 1));
	const FVector N = FVector(-Hx, -Hy, 200.0f).GetSafeNormal();
	const float TiltDeg =
	    FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(static_cast<float>(N.Z), 0.0f, 1.0f)));
	FQuat Tilt = FQuat::FindBetweenNormals(FVector::UpVector, N);
	if (TiltDeg > E9RockNormalAlignMaxDeg)
	{
		Tilt = FQuat::Slerp(FQuat::Identity, Tilt,
		                    E9RockNormalAlignMaxDeg / FMath::Max(TiltDeg, 1.0e-3f));
	}
	return Tilt;
}

/** E8 收尾：低模**道具**兜底也换扫描岩石（BoulderCluster 的白岩块同样出戏）。 */
const TCHAR* const E8BoulderClusterRockPath =
    TEXT("/Game/Environment/Props/forest_american_rock_cluster_stone_medium/"
         "SM_forest_american_rock_cluster_stone_medium."
         "SM_forest_american_rock_cluster_stone_medium");
/** W1: 水晶位的自发光材质（青 = 水晶，紫 = 稀有矿 —— 同一族的两个 MI）。 */
const TCHAR* const CrystalGlowCyanMi =
    TEXT("/Game/Environment/Materials/Instances/MI_CrystalGlow_Cyan."
         "MI_CrystalGlow_Cyan");
const TCHAR* const CrystalGlowVioletMi =
    TEXT("/Game/Environment/Materials/Instances/MI_CrystalGlow_Violet."
         "MI_CrystalGlow_Violet");
constexpr float E8BoulderClusterTargetCm = 190.0f;
float GE8BoulderClusterNormScale = 0.0f;

/**
 * E8 evidence switch: 1 = 遗迹柱位仍用旧外观（SM_Prop_RuinedPillar 白色混凝土柱），
 *  0 = E8 的扫描岩石。只用于同一时刻/同一机位的 before/after 取证，不影响散布与清单。 */
static TAutoConsoleVariable<int32> CVarE8LegacyPillars(
    TEXT("world.e8.legacypillars"), 0,
    TEXT("E8: 1 = the old white SM_Prop_RuinedPillar on the pillar slot, 0 = scanned rock (default)"),
    ECVF_Cheat);

/**
 * R7 evidence switch: 1 = 矿脉地表按概率散布小矿石露头（默认），0 = 只留脉心大矿块。
 * 只影响「露头」这一层，脉心节点/矿脉数据/采集规则都不变 —— 同一个二进制、同一个机位
 * 跑两次就能量出露头本身占了多少 draw call / prim / frame_ms。
 */
static TAutoConsoleVariable<int32> CVarR7Outcrops(
    TEXT("world.r7.outcrops"), 1,
    TEXT("R7: 1 = scatter small ore outcrops on vein tiles (default), 0 = vein center node only"),
    ECVF_Cheat);

/** 群系 → 道具种类（确定性权重；海洋不散布道具）。0xFF = 该地块不放。
 *  S16：平原加入少量松树（成片草地 + 零星树），森林以松树为主，沙漠只有巨石/水晶 ——
 *  配合每群系的密度表，三个主群系的「植被密度」在视觉上可辨。 */
/**
 * E9: trees are GONE from this layer.
 *
 * The user asked for the old CC0 trees (island_tree_01/02/03, pine_tree_01, tree_small_02,
 * quiver_tree_01) to be deleted and replaced with the Megaplant library. The replacement lives in
 * FactoryVegetationScatter (AFactoryVegetationScatter's E9 tree pass): trees are SkeletalMeshes,
 * which a HISM cannot draw, and the scatter is the layer that owns distance-banded vegetation.
 *
 * This function therefore no longer produces PineTree/AlienTree at all. Their share of the
 * per-biome budget is moved to the UNDERGROWTH kinds instead of being dropped, so removing the
 * trees does not turn the forest floor bare - which is the mistake that would directly contradict
 * the user's "地表太光秃".
 */
std::uint8_t ChoosePropKind(World::WorldGen::Biome Biome, std::uint32_t Hash) noexcept
{
	const std::uint32_t Roll = Hash % 100u;
	switch (Biome)
	{
	case World::WorldGen::Biome::Forest:
		// E9: was PineTree 22 / AlienTree 33 / Fern 22 / Mushroom 15 / Pillar 8.
		// The 55 % tree share is now undergrowth: ferns + mushrooms + grass tufts.
		if (Roll < 42u)
		{
			return static_cast<std::uint8_t>(EScenePropKind::FernCluster);
		}
		if (Roll < 68u)
		{
			return static_cast<std::uint8_t>(EScenePropKind::MushroomCluster);
		}
		if (Roll < 92u)
		{
			return static_cast<std::uint8_t>(EScenePropKind::GrassTuft);
		}
		return static_cast<std::uint8_t>(EScenePropKind::RuinedPillar);
	case World::WorldGen::Biome::Desert:
		return Roll < 70u ? static_cast<std::uint8_t>(EScenePropKind::BoulderCluster)
		                  : static_cast<std::uint8_t>(EScenePropKind::CrystalFormation);
	case World::WorldGen::Biome::Volcano:
		return Roll < 55u ? static_cast<std::uint8_t>(EScenePropKind::BoulderCluster)
		                  : static_cast<std::uint8_t>(EScenePropKind::CrystalFormation);
	case World::WorldGen::Biome::Alpine:
		// 高山露岩：巨石/水晶，与火山类似（稀疏岩石，无树木）。
		return Roll < 70u ? static_cast<std::uint8_t>(EScenePropKind::BoulderCluster)
		                  : static_cast<std::uint8_t>(EScenePropKind::CrystalFormation);
	case World::WorldGen::Biome::Plains:
		// E9: was AlienTree 25 / Fern 10 / Mushroom 6 / Grass 44 / Pillar 15.
		// 开阔草地 + 灌木/蕨/蘑菇 + 少量遗迹露岩；树在 Megaplant 层。
		if (Roll < 20u)
		{
			return static_cast<std::uint8_t>(EScenePropKind::FernCluster);
		}
		if (Roll < 32u)
		{
			return static_cast<std::uint8_t>(EScenePropKind::MushroomCluster);
		}
		if (Roll < 85u)
		{
			return static_cast<std::uint8_t>(EScenePropKind::GrassTuft);
		}
		return static_cast<std::uint8_t>(EScenePropKind::RuinedPillar);
	default:
		return 0xFFu; // 海洋/湖泊等水体：不放道具
	}
}

/** S28 植被密度：每 64×64 m 区块道具数区间（由区块中心的群系权重线性混合）。
 *  S21 的森林 24–36 / 平原 10–18 / 沙漠 4–8 / 火山 3–6 在写实树木尺寸下仍偏稀，
 *  S28 提到森林 60–90 / 平原 22–36 / 沙漠 6–10 / 火山 4–8；仍是数据表 + 确定性
 *  哈希（同 Seed、同区块、同序号 → 同位置/同种类），没有新散布算法。 */
void PropDensityForBiome(World::WorldGen::Biome Biome, int32& OutMin, int32& OutMax) noexcept
{
	switch (Biome)
	{
	case World::WorldGen::Biome::Forest:
		// E7: 60-90 -> 120-135 (阔叶树密度翻倍, 用户 "绿叶树有点少"; 上限从 180 收到 135,
		// 因为 1080p RTGI 下森林机位 trimmed 帧时间 16.35-16.68 ms 贴着 16.6 ms 门禁)
		OutMin = 120;
		OutMax = 135;
		return;
	case World::WorldGen::Biome::Plains:
		// E7: 22-36 -> 45-70 (翻倍)
		OutMin = 45;
		OutMax = 70;
		return;
	case World::WorldGen::Biome::Desert:
		OutMin = 6;
		OutMax = 10;
		return;
	case World::WorldGen::Biome::Volcano:
		OutMin = 4;
		OutMax = 8;
		return;
	case World::WorldGen::Biome::Alpine:
		// 高山露岩：稀疏岩石，密度与火山相仿。
		OutMin = 4;
		OutMax = 9;
		return;
	case World::WorldGen::Biome::Ocean:
	case World::WorldGen::Biome::Lake:
	default:
		OutMin = 0;
		OutMax = 0;
		return;
	}
}

const TCHAR* OreKeyName(std::uint8_t OreType)
{
	// 与 WorldGen::OreTypeKey 一一对应（这里用 TCHAR 表，避免 string_view→TCHAR 的转换）。
	static const TCHAR* const Keys[] = {TEXT("magnetite"), TEXT("chalcopyrite"), TEXT("coal"),
	                                    TEXT("stone"), TEXT("oilsands"), TEXT("monazite"),
	                                    TEXT("limonite"), TEXT("natural_gas"), TEXT("sulfur"),
	                                    TEXT("bauxite"), TEXT("spodumene"), TEXT("pitchblende")};
	if (OreType >= UE_ARRAY_COUNT(Keys))
	{
		return TEXT("unknown");
	}
	return Keys[OreType];
}

const TCHAR* BiomeKeyName(std::uint8_t Biome)
{
	static const TCHAR* const Keys[] = {TEXT("plains"), TEXT("forest"), TEXT("desert"),
	                                    TEXT("volcano"), TEXT("ocean"), TEXT("alpine"),
	                                    TEXT("lake")};
	if (Biome >= UE_ARRAY_COUNT(Keys))
	{
		return TEXT("unknown");
	}
	return Keys[Biome];
}

const TCHAR* PropKindName(int32 Kind)
{
	if (Kind < 0 || Kind >= ScenePropKindCount)
	{
		return TEXT("unknown");
	}
	return PropAssetByKind[Kind];
}

bool IsForestProp(int32 Kind)
{
	return Kind == static_cast<int32>(EScenePropKind::PineTree) ||
	       Kind == static_cast<int32>(EScenePropKind::FernCluster) ||
	       Kind == static_cast<int32>(EScenePropKind::MushroomCluster) ||
	       Kind == static_cast<int32>(EScenePropKind::AlienTree);
}

bool IsDesertProp(int32 Kind)
{
	return Kind == static_cast<int32>(EScenePropKind::BoulderCluster) ||
	       Kind == static_cast<int32>(EScenePropKind::CrystalFormation);
}

/** 平原取景：草丛 / 森林树（松/蕨/蘑菇/异星树）/ 遗迹柱 —— 平原上直接长树。 */
bool IsPlainsProp(int32 Kind)
{
	return Kind == static_cast<int32>(EScenePropKind::GrassTuft) ||
	       Kind == static_cast<int32>(EScenePropKind::RuinedPillar) ||
	       IsForestProp(Kind);
}

/** 地块 → 64 位 key（机器/传送带占位集合用，负坐标安全）。 */
std::uint64_t TileKey(std::int32_t X, std::int32_t Y) noexcept
{
	return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(X)) << 32) |
	       static_cast<std::uint64_t>(static_cast<std::uint32_t>(Y));
}

} // namespace

UFactorySceneContentView::UFactorySceneContentView()
{
	PrimaryComponentTick.bCanEverTick = false;

	const int32 NodeCount = static_cast<int32>(World::WorldGen::OreTypeCount);
	NodeBuckets.Reserve(NodeCount);
	NodeBucketMeshes.Reserve(NodeCount);
	NodeBucketMeshTried.Reserve(NodeCount);
	for (int32 Index = 0; Index < NodeCount; ++Index)
	{
		NodeBuckets.Add(CreateBucket(*FString::Printf(TEXT("SceneNodeBucket_%d"), Index)));
		NodeBucketMeshes.Add(nullptr);
		NodeBucketMeshTried.Add(false);
	}

	PropBuckets.Reserve(ScenePropKindCount);
	PropBucketMeshes.Reserve(ScenePropKindCount);
	PropBucketMeshTried.Reserve(ScenePropKindCount);
	for (int32 Index = 0; Index < ScenePropKindCount; ++Index)
	{
		PropBuckets.Add(CreateBucket(*FString::Printf(TEXT("ScenePropBucket_%d"), Index)));
		PropBucketMeshes.Add(nullptr);
		PropBucketMeshTried.Add(false);
	}

	// S28/S29：16 个 S28 写实桶 + 16 个 S29 高精桶（下标与两份清单的行一一对应）。
	constexpr int32 RealBucketCapacity = 32;
	RealisticBuckets.Reserve(RealBucketCapacity);
	RealisticBucketMeshes.Reserve(RealBucketCapacity);
	RealMeshTried.Reserve(RealBucketCapacity);
	for (int32 Index = 0; Index < RealBucketCapacity; ++Index)
	{
		RealisticBuckets.Add(CreateBucket(*FString::Printf(TEXT("SceneRealBucket_%d"), Index)));
		RealisticBucketMeshes.Add(nullptr);
		RealMeshTried.Add(false);
	}
}

UHierarchicalInstancedStaticMeshComponent* UFactorySceneContentView::CreateBucket(const TCHAR* Name)
{
	UHierarchicalInstancedStaticMeshComponent* Bucket =
	    CreateDefaultSubobject<UHierarchicalInstancedStaticMeshComponent>(Name);
	Bucket->SetupAttachment(this);
	Bucket->SetMobility(EComponentMobility::Movable);
	Bucket->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Bucket->SetGenerateOverlapEvents(false);
	Bucket->SetCastShadow(true);
	return Bucket;
}

UStaticMesh* UFactorySceneContentView::ResolveNodeMesh(int32 OreType)
{
	if (!NodeBucketMeshes.IsValidIndex(OreType))
	{
		return nullptr;
	}
	if (NodeBucketMeshes[OreType] != nullptr)
	{
		return NodeBucketMeshes[OreType];
	}
	if (NodeBucketMeshTried.IsValidIndex(OreType) && NodeBucketMeshTried[OreType])
	{
		return nullptr;
	}
	NodeBucketMeshTried[OreType] = true;

	if (OreType >= static_cast<int32>(UE_ARRAY_COUNT(NodeAssetByOre)))
	{
		return nullptr;
	}
	const TCHAR* Asset = NodeAssetByOre[OreType];
	FString Path = FString::Printf(TEXT("/Game/Art/Nodes/%s.%s"), Asset, Asset);
	const FE8ScanLook& Look = E8NodeLookByOre[OreType];
	if (Look.Path != nullptr)
	{
		// E8 收尾：矿脉节点不再画低模白模石头，换成扫描岩石（体量按矿种 130-300 cm）。
		Path = Look.Path;
	}
	UStaticMesh* Loaded = LoadObject<UStaticMesh>(nullptr, *Path);
	if (Loaded == nullptr)
	{
		UE_LOG(LogWorldSceneContent, Warning, TEXT("[S10.8] node mesh missing: %s"), *Path);
		return nullptr;
	}
	if (Look.Path != nullptr)
	{
		const FBox Box = Loaded->GetBoundingBox();
		const float Extent = FMath::Max(1.0f, static_cast<float>((Box.Max - Box.Min).GetMax()));
		GE8NodeNormScale[OreType] = Look.TargetCm / Extent;
		GE8NodeBottomCm[OreType] = static_cast<float>(Box.Min.Z);
		GE9NodeHeightCm[OreType] =
		    FMath::Max(1.0f, static_cast<float>(Box.Max.Z - Box.Min.Z) * GE8NodeNormScale[OreType]);
		UE_LOG(LogWorldSceneContent, Display,
		       TEXT("[E8] ore node %d -> scanned rock %s (extent=%.1fcm norm=%.4f bottom=%.1fcm)"),
		       OreType, *Path, Extent, GE8NodeNormScale[OreType], GE8NodeBottomCm[OreType]);
	}
	NodeBucketMeshes[OreType] = Loaded;
	++LoadedContentMeshes;
	if (NodeBuckets.IsValidIndex(OreType) && NodeBuckets[OreType] != nullptr)
	{
		NodeBuckets[OreType]->SetStaticMesh(Loaded);
		// W1（用户「矿种辨识保留」）: 稀有矿（OreType 5/10/11 = RareOre，见 NodeAssetByOre）
		// 的扫描岩石加一层**紫色**自发光 —— 形状/体量仍然是 E8 的分档岩石，颜色只做矿种提示。
		// 青色留给水晶（MI_CrystalGlow_Cyan，POI 水晶零件 + CrystalFormation 道具）。
		const TCHAR* NodeGlowOre[] = {TEXT("MONAZITE"), TEXT("SPODUMENE"), TEXT("URANINITE")};
		if (OreType == 5 || OreType == 10 || OreType == 11)
		{
			UMaterialInterface* Glow = LoadObject<UMaterialInterface>(nullptr, CrystalGlowVioletMi);
			if (Glow != nullptr)
			{
				NodeBuckets[OreType]->SetMaterial(0, Glow);
				UE_LOG(LogWorldSceneContent, Display,
				       TEXT("[W1CRYSTAL] rare ore node %d (%s) -> violet glow (no white low-poly)"),
				       OreType, NodeGlowOre[OreType == 5 ? 0 : (OreType == 10 ? 1 : 2)]);
			}
		}
	}
	UE_LOG(LogWorldSceneContent, Display, TEXT("[S10.8] node mesh loaded: %s"), *Path);
	return Loaded;
}

UStaticMesh* UFactorySceneContentView::ResolvePropMesh(int32 Kind)
{
	if (!PropBucketMeshes.IsValidIndex(Kind))
	{
		return nullptr;
	}
	if (PropBucketMeshes[Kind] != nullptr)
	{
		return PropBucketMeshes[Kind];
	}
	if (PropBucketMeshTried.IsValidIndex(Kind) && PropBucketMeshTried[Kind])
	{
		return nullptr;
	}
	PropBucketMeshTried[Kind] = true;

	if (Kind < 0 || Kind >= static_cast<int32>(UE_ARRAY_COUNT(PropAssetByKind)))
	{
		return nullptr;
	}
	const TCHAR* Asset = PropAssetByKind[Kind];
	FString Path = FString::Printf(TEXT("/Game/Art/Props/%s.%s"), Asset, Asset);
	const bool bE8PillarSlot = Kind == static_cast<int32>(EScenePropKind::RuinedPillar) &&
	                           CVarE8LegacyPillars.GetValueOnGameThread() == 0;
	// E8 收尾：低模巨石道具（BoulderCluster 的白岩块）也换成扫描岩簇。
	const bool bE8BoulderSlot = Kind == static_cast<int32>(EScenePropKind::BoulderCluster);
	if (bE8PillarSlot)
	{
		// E8：这一位不引用 SM_Prop_RuinedPillar（资产本体保留，只做「不再引用」）。
		Path = E8PillarRockAssetPath;
	}
	else if (bE8BoulderSlot)
	{
		Path = E8BoulderClusterRockPath;
	}
	UStaticMesh* Loaded = LoadObject<UStaticMesh>(nullptr, *Path);
	if (Loaded == nullptr)
	{
		UE_LOG(LogWorldSceneContent, Warning, TEXT("[S10.8] prop mesh missing: %s"), *Path);
		return nullptr;
	}
	if (bE8PillarSlot)
	{
		// 扫描 FBX 的原始尺度不可信 —— 按包围盒最长边归一化到 300 cm，和植被层的做法一致。
		const FBox Box = Loaded->GetBoundingBox();
		const float Extent = FMath::Max(1.0f, static_cast<float>((Box.Max - Box.Min).GetMax()));
		GE8PillarRockNormScale = E8PillarRockTargetCm / Extent;
		UE_LOG(LogWorldSceneContent, Display,
		       TEXT("[E8] pillar slot -> scanned rock %s (norm=%.4f, extent=%.1fcm)"),
		       *Path, GE8PillarRockNormScale, Extent);
	}
	else if (bE8BoulderSlot)
	{
		const FBox Box = Loaded->GetBoundingBox();
		const float Extent = FMath::Max(1.0f, static_cast<float>((Box.Max - Box.Min).GetMax()));
		GE8BoulderClusterNormScale = E8BoulderClusterTargetCm / Extent;
		UE_LOG(LogWorldSceneContent, Display,
		       TEXT("[E8] boulder-cluster slot -> scanned rock %s (norm=%.4f, extent=%.1fcm)"),
		       *Path, GE8BoulderClusterNormScale, Extent);
	}
	PropBucketMeshes[Kind] = Loaded;
	++LoadedContentMeshes;
	if (PropBuckets.IsValidIndex(Kind) && PropBuckets[Kind] != nullptr)
	{
		PropBuckets[Kind]->SetStaticMesh(Loaded);
		if (Kind == static_cast<int32>(EScenePropKind::CrystalFormation))
		{
			// W1: 水晶位的**唯一**视觉标记是这套压暗自发光材质（青 = 水晶、紫 = 稀有矿），
			// 网格本身是扫描岩簇 —— 没有白模、没有新增 draw call（同一个 bucket）。
			UMaterialInterface* Glow = LoadObject<UMaterialInterface>(nullptr, CrystalGlowCyanMi);
			if (Glow != nullptr)
			{
				PropBuckets[Kind]->SetMaterial(0, Glow);
			}
		}
	}
	UE_LOG(LogWorldSceneContent, Display, TEXT("[S10.8] prop mesh loaded: %s"), *Path);
	return Loaded;
}

void UFactorySceneContentView::LoadRealAssets()
{
	if (bRealAssetManifestLoaded)
	{
		return;
	}
	bRealAssetManifestLoaded = true;
	RealAssets.Reset();
	HighPolyAssetCount = 0;

	// 两份清单格式相同（kind|key|asset|base_scale|z_offset|... 后面的列只用于报告），
	// 共用一套桶：S28 行 bHighPoly=0，S29 行 bHighPoly=1。
	auto LoadManifest = [this](const TCHAR* RelativeName, bool bHighPoly)
	{
		const FString Path = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Realistic"), RelativeName);
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			UE_LOG(LogWorldSceneContent, Warning,
			       TEXT("[S29] real asset manifest missing: %s (falling back to the lower-detail set)"),
			       *Path);
			return;
		}
		int32 Rows = 0;
		TArray<FString> Lines;
		Text.ParseIntoArrayLines(Lines);
		for (const FString& RawLine : Lines)
		{
			const FString Line = RawLine.TrimStartAndEnd();
			if (Line.IsEmpty() || Line.StartsWith(TEXT("#")))
			{
				continue;
			}
			TArray<FString> Fields;
			Line.ParseIntoArray(Fields, TEXT("|"), false);
			if (Fields.Num() < 5 || !Fields[2].StartsWith(TEXT("/Game/")))
			{
				continue;
			}
			if (RealAssets.Num() >= RealisticBuckets.Num())
			{
				UE_LOG(LogWorldSceneContent, Warning,
				       TEXT("[S29] manifest %s has more than %d rows in total; extra rows ignored"), RelativeName,
				       RealisticBuckets.Num());
				break;
			}
			FSceneRealAsset Asset;
			Asset.Kind = Fields[0].TrimStartAndEnd();
			Asset.Key = Fields[1].TrimStartAndEnd();
			Asset.AssetPath = Fields[2].TrimStartAndEnd();
			Asset.BaseScale = FCString::Atof(*Fields[3]);
			Asset.ZOffsetCm = FCString::Atof(*Fields[4]);
			Asset.bHighPoly = bHighPoly;
			if (Asset.BaseScale <= 0.0001f)
			{
				Asset.BaseScale = 1.0f;
			}
			RealAssets.Add(Asset);
			++Rows;
		}
		if (bHighPoly)
		{
			HighPolyAssetCount += Rows;
		}
		UE_LOG(LogWorldSceneContent, Display, TEXT("[S29] manifest %s -> %d rows (highPoly=%d)"),
		       RelativeName, Rows, bHighPoly ? 1 : 0);
	};

	LoadManifest(TEXT("s28_realassets.txt"), /*bHighPoly=*/false);
	LoadManifest(TEXT("s29_highpoly.txt"), /*bHighPoly=*/true);

	UE_LOG(LogWorldSceneContent, Display,
	       TEXT("[S29] real assets loaded: %d total (S28=%d, S29 high-poly=%d)"), RealAssets.Num(),
	       RealAssets.Num() - HighPolyAssetCount, HighPolyAssetCount);
	for (const FSceneRealAsset& Asset : RealAssets)
	{
		UE_LOG(LogWorldSceneContent, Display,
		       TEXT("[S29] asset kind=%s key=%s hp=%d scale=%.4f z=%.2f mesh=%s"), *Asset.Kind, *Asset.Key,
		       Asset.bHighPoly ? 1 : 0, Asset.BaseScale, Asset.ZOffsetCm, *Asset.AssetPath);
	}
}

int32 UFactorySceneContentView::ChooseRealAssetIndex(int32 PropKind, std::uint32_t Hash,
                                                     float ElevationCm, float DistanceTiles) const
{
	// E9: ElevationCm is kept in the signature because the height rules that used it (pine line,
	// snow line) belonged to the deleted tree set; the remaining bands are distance based.
	(void)ElevationCm;
	if (RealAssets.Num() == 0)
	{
		return -1;
	}

	// ---- 清单第 1 项：距离 LOD 过渡 ----
	// 全局 bHighPolyAssets 是「用户/命令选的画质档」，不再是「是否用高模」的唯一判据：
	//   * 低模档（bHighPolyAssets=false）：整场走 S28 低模（旧行为）。
	//   * 高模档 + bDistanceLod：近处 S29 高模、远处 S28 低模，中间带按哈希抖动平滑过渡。
	//   * 高模档 + !bDistanceLod：整场高模（旧行为，A/B 对照）。
	// 抖动用道具坐标哈希的一个独立位，保证同一 Seed 同一道具结果固定、不会逐帧闪烁。
	bool bWantHighPoly = bHighPolyAssets && HighPolyAssetCount > 0;
	if (bWantHighPoly && bDistanceLod)
	{
		const float Blend = (LodFarTiles > LodNearTiles)
		                        ? FMath::Clamp((DistanceTiles - static_cast<float>(LodNearTiles)) /
		                                           static_cast<float>(LodFarTiles - LodNearTiles),
		                                       0.0f, 1.0f)
		                        : 0.0f;
		// Blend=0（近）必高模；Blend=1（远）必低模；中间按哈希阈值随机降级，避免硬切边。
		const float Dither = static_cast<float>(Hash & 0xFFFFu) / 65535.0f;
		bWantHighPoly = Dither >= Blend;
	}
	// 只在指定集合（S28 / S29）里按 kind 精确取，避免 GRASS 前缀把 GRASS_HP1 也算进来。
	auto PickKindBand = [this, Hash](const TCHAR* Kind, bool bHighPoly) -> int32
	{
		int32 Count = 0;
		for (const FSceneRealAsset& Asset : RealAssets)
		{
			if (Asset.bHighPoly == bHighPoly && Asset.Kind == Kind)
			{
				++Count;
			}
		}
		if (Count == 0)
		{
			return -1;
		}
		int32 Pick = static_cast<int32>(Hash % static_cast<std::uint32_t>(Count));
		for (int32 Index = 0; Index < RealAssets.Num(); ++Index)
		{
			if (RealAssets[Index].bHighPoly == bHighPoly && RealAssets[Index].Kind == Kind)
			{
				if (Pick-- == 0)
				{
					return Index;
				}
			}
		}
		return -1;
	};
	// W2（甲方「场景道具还有白模」）: 高精集里没有这个 Kind 的行时，**退回同一 Kind 的低模集**，
	// 而不是返回 -1 让 ResolvePropMesh 掉回 /Game/Art/Props/SM_Prop_*（白模）。
	// 实测触发点：高山的 CrystalFormation 走 `PickKind("ROCK_MOSS3", true)`，高精集没有
	// ROCK_MOSS3 这一行 -> -1 -> 画 SM_Prop_CrystalFormation（就是 alpine 图里那根白色四棱尖刺）。
	auto PickKind = [&PickKindBand](const TCHAR* Kind, bool bHighPoly) -> int32
	{
		const int32 Hit = PickKindBand(Kind, bHighPoly);
		return (Hit < 0 && bHighPoly) ? PickKindBand(Kind, false) : Hit;
	};

	auto KindHasPrefix = [](const FString& Kind, const TCHAR* Prefix)
	{
		const FString Wanted(Prefix);
		return Kind == Wanted || Kind.StartsWith(Wanted + TEXT("_"));
	};
	// S28 遗留缺陷：S28 用精确名 PickKind("GRASS") / PickKind("FERN")，但清单里的 kind 是
	// GRASS_A / FERN_A，所以草丛/蕨类/蘑菇在 S28 从未被写实资产替换过（S28 日志 meshes=6–10 就是这个原因）。
	// S29 用前缀匹配修掉；S28 集跟着恢复（报告 §4 已记录）。
	auto PickKindPrefix = [this, Hash, &KindHasPrefix](const TCHAR* Prefix, bool bHighPoly) -> int32
	{
		int32 Count = 0;
		for (const FSceneRealAsset& Asset : RealAssets)
		{
			if (Asset.bHighPoly == bHighPoly && KindHasPrefix(Asset.Kind, Prefix))
			{
				++Count;
			}
		}
		if (Count == 0)
		{
			return -1;
		}
		int32 Pick = static_cast<int32>(Hash % static_cast<std::uint32_t>(Count));
		for (int32 Index = 0; Index < RealAssets.Num(); ++Index)
		{
			if (RealAssets[Index].bHighPoly == bHighPoly && KindHasPrefix(RealAssets[Index].Kind, Prefix))
			{
				if (Pick-- == 0)
				{
					return Index;
				}
			}
		}
		return -1;
	};

	const std::uint32_t Roll = Hash % 100u;
	// 用"生效"判断（含距离 LOD 决议）而不是裸开关：S29 清单缺失时 bWantHighPoly=false 退回 S28 集。
	if (bWantHighPoly)
	{
		// E9: the pine line / snow line rule belonged to the old tree set and is gone with it.
		// (Rock, fern, grass and shrub rules below are unchanged.)
		switch (static_cast<EScenePropKind>(PropKind))
		{
		case EScenePropKind::PineTree:
		case EScenePropKind::AlienTree:
			// E9: the old CC0 trees (island_tree_01/02/03, pine_tree_01, tree_small_02,
			// quiver_tree_01) are gone from this layer. Trees are Megaplant SkeletalMeshes and
			// are placed by AFactoryVegetationScatter's E9 tree pass (60 near skeletal trees +
			// flat impostor cards for the rest). Returning -2 here means "this layer draws
			// nothing", which keeps the very last fallback (the low-poly /Game/Art/Props
			// SM_Prop_PineTree) out of the world as well.
			return -2;
		case EScenePropKind::FernCluster:
			return PickKind(TEXT("SHRUB_HP"), true);
		case EScenePropKind::MushroomCluster:
			return PickKind(TEXT("FLOWER_HP"), true);
		case EScenePropKind::GrassTuft:
			return Roll < 50u ? PickKind(TEXT("GRASS_HP1"), true) : PickKind(TEXT("GRASS_HP2"), true);
		case EScenePropKind::BoulderCluster:
			if (Roll < 30u)
			{
				return PickKind(TEXT("ROCK_HP1"), true);
			}
			if (Roll < 55u)
			{
				return PickKind(TEXT("ROCK_HP2"), true);
			}
			return Roll < 80u ? PickKind(TEXT("ROCK_HP3"), true) : PickKind(TEXT("ROCK_HP4"), true);
		case EScenePropKind::RuinedPillar:
			// E8：「野外遗迹柱」这一位不再画 SM_Prop_RuinedPillar —— 用户点名它是画面里
			// 最刺眼的东西（一排排白色/灰色混凝土柱，和写实环境冲突）。RUIN_WALL_* /
			// RUIN_TOWER 在本轮清单里已经不存在（s28_realassets.txt 无 RUIN_* 条目），
			// 所以老代码一直回落到低模白柱。现在这个位换成扫描巨砾（S29 高模档，260-360 cm），
			// 玩法/散布/掉落都不动，只换外观：看起来是风化露岩，而不是人造柱。
			if (CVarE8LegacyPillars.GetValueOnGameThread() != 0)
			{
				return -1; // E8 evidence only: 老外观（低模桶 → SM_Prop_RuinedPillar）
			}
			if (Roll < 40u)
			{
				return PickKind(TEXT("ROCK_HP3"), true); // namaqualand_boulder_06, 360 cm
			}
			if (Roll < 70u)
			{
				return PickKind(TEXT("ROCK_HP2"), true); // namaqualand_boulder_05, 320 cm
			}
			return Roll < 85u ? PickKind(TEXT("ROCK_HP1"), true)  // 260 cm
			                  : PickKind(TEXT("ROCK_HP4"), true); // 300 cm
		case EScenePropKind::CrystalFormation:
			// W1（用户「在草地上非常刺眼的白色尖刺」）: 这一位以前 `return -1`，于是沙漠/火山/
			// 高山三个群系一直画 /Game/Art/Props/SM_Prop_CrystalFormation —— 一个无贴图的白模
			// 晶体。现在换成扫描**岩石簇**（深色）当底座，材质在 ResolvePropMesh 里换成压暗的
			// 青色自发光 MI_CrystalGlow_Cyan，所以「这里有水晶」的提示还在，白模没了。
			return PickKind(TEXT("ROCK_MOSS3"), true); // rock_moss_set_01_rock03, 140 cm
		default:
			return -1;
		}
	}

	switch (static_cast<EScenePropKind>(PropKind))
	{
	case EScenePropKind::PineTree:
	case EScenePropKind::AlienTree:
		// E9: no tree is drawn by this layer at ANY distance band - the low-poly band included.
		// The distant trees are the scatter's flat impostor cards (one HISM), not these meshes.
		return -2;
	case EScenePropKind::FernCluster:
		return PickKindPrefix(TEXT("FERN"), false);
	case EScenePropKind::MushroomCluster:
		return PickKindPrefix(TEXT("GRASS"), false);
	case EScenePropKind::GrassTuft:
		return PickKindPrefix(TEXT("GRASS"), false);
	case EScenePropKind::BoulderCluster:
		if (Roll < 45u)
		{
			return PickKind(TEXT("ROCK_BOULDER"), false);
		}
		if (Roll < 70u)
		{
			return PickKind(TEXT("ROCK_MOSS1"), false);
		}
		if (Roll < 85u)
		{
			return PickKind(TEXT("ROCK_MOSS2"), false);
		}
		return PickKind(TEXT("ROCK_MOSS3"), false);
	case EScenePropKind::RuinedPillar:
		// E8：远档（160 m+）同样换扫描岩石（S28 低模档的三种苔石 + 巨石），不再回落到白柱。
		if (CVarE8LegacyPillars.GetValueOnGameThread() != 0)
		{
			return -1; // E8 evidence only: 老外观
		}
		if (Roll < 40u)
		{
			return PickKind(TEXT("ROCK_BOULDER"), false); // boulder_01, 320 cm
		}
		if (Roll < 70u)
		{
			return PickKind(TEXT("ROCK_MOSS3"), false); // 140 cm
		}
		return Roll < 85u ? PickKind(TEXT("ROCK_MOSS1"), false)  // 160 cm
		                  : PickKind(TEXT("ROCK_MOSS2"), false); // 200 cm
	case EScenePropKind::CrystalFormation:
		// W1: 远档（160 m+）也换扫描岩石簇，不再回落到白色低模晶体（同近档理由）。
		return PickKind(TEXT("ROCK_MOSS3"), false); // rock_moss_set_01_rock03, 140 cm
	default:
		return -1;
	}
}

UStaticMesh* UFactorySceneContentView::ResolveRealMesh(int32 Index)
{
	if (!RealisticBuckets.IsValidIndex(Index) || !RealAssets.IsValidIndex(Index))
	{
		return nullptr;
	}
	if (RealisticBucketMeshes[Index] != nullptr)
	{
		return RealisticBucketMeshes[Index];
	}
	if (RealMeshTried[Index])
	{
		return nullptr;
	}
	RealMeshTried[Index] = true;
	UStaticMesh* Loaded = LoadObject<UStaticMesh>(nullptr, *RealAssets[Index].AssetPath);
	if (Loaded == nullptr)
	{
		// 包体裁剪：/Game/Realistic/{Env/S28,Env/S29,...} 已从 DirectoriesToAlwaysCook 移除，
		// 而 Tools/make-package.ps1 仍把 s28/s29 清单当松文件塞进包，所以这里必然走到。
		// 只报一条总警告，之后静默跳过；调用方一律回落到低模，不改变控制流。
		if (!bRealAssetMissingWarned)
		{
			bRealAssetMissingWarned = true;
			UE_LOG(LogWorldSceneContent, Warning,
			       TEXT("[ASSET] missing %s - asset not cooked (photoreal packs removed); "
			            "realistic meshes fall back to the low-detail set, no further warnings"),
			*RealAssets[Index].AssetPath);
		}
		return nullptr;
	}
	RealisticBucketMeshes[Index] = Loaded;
	++LoadedRealMeshes;
	UHierarchicalInstancedStaticMeshComponent* Bucket = RealisticBuckets[Index];
	if (Bucket != nullptr)
	{
		Bucket->SetStaticMesh(Loaded);
		const FString& Kind = RealAssets[Index].Kind;
		if (Kind.Contains(TEXT("GRASS")) || Kind.Contains(TEXT("FERN")) || Kind.Contains(TEXT("SHRUB")) ||
		    Kind.Contains(TEXT("FLOWER")))
		{
			Bucket->SetCastShadow(false);
			Bucket->SetCullDistances(0, 15000);
		}
		else if (Kind.Contains(TEXT("TREE")) || Kind.Contains(TEXT("PINE")))
		{
			Bucket->SetCastShadow(true);
			Bucket->SetCullDistances(0, 40000);
		}
		else
		{
			Bucket->SetCastShadow(true);
			Bucket->SetCullDistances(0, 30000);
		}
	}
	UE_LOG(LogWorldSceneContent, Display, TEXT("[S28] real mesh loaded: %s (%s)"), *RealAssets[Index].AssetPath,
	       *RealAssets[Index].Kind);
	return Loaded;
}

void UFactorySceneContentView::SetRealisticAssetsEnabled(bool bEnabled)
{
	bool bChanged = false;
	if (!bEnabled && bHighPolyAssets)
	{
		// 低模 = 两套写实集都关（否则 S29 集会把"低模"档又顶回高精度）
		bHighPolyAssets = false;
		bChanged = true;
	}
	if (bRealisticAssets != bEnabled)
	{
		bRealisticAssets = bEnabled;
		bChanged = true;
		UE_LOG(LogWorldSceneContent, Display, TEXT("[S28] realistic assets %s (assets=%d)"),
		       bEnabled ? TEXT("ON") : TEXT("OFF"), RealAssets.Num());
	}
	if (bChanged)
	{
		bStructureDirty = true;
	}
}

void UFactorySceneContentView::SetHighPolyAssetsEnabled(bool bEnabled)
{
	if (bHighPolyAssets == bEnabled)
	{
		return;
	}
	bHighPolyAssets = bEnabled;
	if (bEnabled)
	{
		bRealisticAssets = true; // 高精档必须有写实基准
	}
	bStructureDirty = true;
	UE_LOG(LogWorldSceneContent, Display,
	       TEXT("[S29] high-poly assets %s (S29 rows=%d, S28 rows=%d)"), bEnabled ? TEXT("ON") : TEXT("OFF"),
	       HighPolyAssetCount, RealAssets.Num() - HighPolyAssetCount);
}

void UFactorySceneContentView::SetDistanceLodEnabled(bool bEnabled)
{
	if (bDistanceLod == bEnabled)
	{
		return;
	}
	bDistanceLod = bEnabled;
	bStructureDirty = true;
	UE_LOG(LogWorldSceneContent, Display, TEXT("[LOD] distance LOD %s (near=%dm far=%dm)"),
	       bEnabled ? TEXT("ON") : TEXT("OFF"), LodNearTiles, LodFarTiles);
}

void UFactorySceneContentView::ConfigureDistanceLod(int32 NearTiles, int32 FarTiles)
{
	LodNearTiles = FMath::Clamp(NearTiles, 0, 100000);
	LodFarTiles = FMath::Clamp(FMath::Max(FarTiles, LodNearTiles + 1), 1, 100000);
	bStructureDirty = true;
	UE_LOG(LogWorldSceneContent, Display, TEXT("[LOD] thresholds near=%dm far=%dm"),
	       LodNearTiles, LodFarTiles);
}

void UFactorySceneContentView::LogHighPolySummary() const
{
	int32 TotalInstances = 0;
	int32 LoadedMeshes = 0;
	for (int32 Index = 0; Index < RealAssets.Num(); ++Index)
	{
		const FSceneRealAsset& Asset = RealAssets[Index];
		if (!Asset.bHighPoly)
		{
			continue;
		}
		const UStaticMesh* Mesh =
		    RealisticBucketMeshes.IsValidIndex(Index) ? RealisticBucketMeshes[Index].Get() : nullptr;
		int32 Lods = 0;
		FString Tris;
		if (Mesh != nullptr)
		{
			++LoadedMeshes;
			Lods = Mesh->GetNumLODs();
			for (int32 Lod = 0; Lod < Lods; ++Lod)
			{
				Tris += FString::Printf(TEXT("%s%d"), Lod == 0 ? TEXT("") : TEXT(","),
				                        Mesh->GetNumTriangles(Lod));
			}
		}
		const int32 Instances = RealisticBuckets.IsValidIndex(Index) && RealisticBuckets[Index] != nullptr
		                            ? RealisticBuckets[Index]->GetInstanceCount()
		                            : 0;
		TotalInstances += Instances;
		UE_LOG(LogWorldSceneContent, Display,
		       TEXT("[S29][ASSET] kind=%s key=%s lods=%d tris=[%s] instances=%d mesh=%s"), *Asset.Kind,
		       *Asset.Key, Lods, *Tris, Instances, *Asset.AssetPath);
	}
	UE_LOG(LogWorldSceneContent, Display, TEXT("[S29][ASSET] enabled=%d rows=%d meshes=%d instances=%d"),
	       bHighPolyAssets ? 1 : 0, HighPolyAssetCount, LoadedMeshes, TotalInstances);
}

void UFactorySceneContentView::ClearContent()
{
	ChunkCache.clear();
	PendingChunks.clear();
	for (const TObjectPtr<UHierarchicalInstancedStaticMeshComponent>& Bucket : NodeBuckets)
	{
		if (Bucket != nullptr)
		{
			Bucket->ClearInstances();
		}
	}
	for (const TObjectPtr<UHierarchicalInstancedStaticMeshComponent>& Bucket : PropBuckets)
	{
		if (Bucket != nullptr)
		{
			Bucket->ClearInstances();
		}
	}
	for (const TObjectPtr<UHierarchicalInstancedStaticMeshComponent>& Bucket : RealisticBuckets)
	{
		if (Bucket != nullptr)
		{
			Bucket->ClearInstances();
		}
	}
	RealisticInstances = 0;
	WindowSerial = 0;
	WindowSeed = 0;
	WindowCenterTileX = 0;
	WindowCenterTileY = 0;
	WindowTilesPerSide = -1; // -1 = 还没有窗口（Refresh 一定会重建）
	HiddenNodes = 0;
}

const FSceneChunkContent* UFactorySceneContentView::FindChunkContent(
    const World::WorldGen::ChunkCoord& Coord) const
{
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		if (Chunk.Coord == Coord)
		{
			return &Chunk;
		}
	}
	return nullptr;
}

bool UFactorySceneContentView::IsTileInWindow(std::int32_t WorldX, std::int32_t WorldY) const
{
	if (WindowTilesPerSide <= 0)
	{
		return false;
	}
	const int32 Half = WindowTilesPerSide / 2;
	return WorldX >= WindowCenterTileX - Half && WorldX < WindowCenterTileX - Half + WindowTilesPerSide &&
	       WorldY >= WindowCenterTileY - Half && WorldY < WindowCenterTileY - Half + WindowTilesPerSide;
}

bool UFactorySceneContentView::GenerateChunkContent(const World::Game::FSimRuntime& Runtime,
                                                    World::WorldGen::ChunkCoord Coord)
{
	if (FindChunkContent(Coord) != nullptr)
	{
		return false;
	}
	const double StartSeconds = FPlatformTime::Seconds();

	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	const std::uint32_t Seed = Terrain.GetSeed();
	// ChunkTerrain 只用来喂 OreGenerator（与 S7 FOreField::EnsureChunk 完全同一条路径）；
	// 单格高度/群系走 TerrainGenerator 的公开采样接口（ChunkTerrain 的成员函数不导出）。
	const World::WorldGen::ChunkTerrain TerrainChunk = Terrain.GenerateChunk(Coord);
	World::WorldGen::OreGenerator OreGenerator(Seed);
	World::WorldGen::ChunkOres Ores;
	OreGenerator.GenerateChunk(TerrainChunk, Ores);

	FSceneChunkContent Content;
	Content.Coord = Coord;
	Content.VeinCount = static_cast<int32>(Ores.Veins.size());
	// ---- 资源节点：一个矿脉一条记录，位置 = 矿脉中心地块（与 S7 FindMinerSpot 用同一份数据）----
	Content.Nodes.reserve(Ores.Veins.size());
	for (std::size_t Index = 0; Index < Ores.Veins.size(); ++Index)
	{
		const World::WorldGen::OreVein& Vein = Ores.Veins[Index];
		const std::int32_t LocalX = static_cast<std::int32_t>(Vein.CenterTile % World::WorldGen::ChunkSizeTiles);
		const std::int32_t LocalY = static_cast<std::int32_t>(Vein.CenterTile / World::WorldGen::ChunkSizeTiles);

		FSceneNodeRecord Record;
		Record.WorldX = Coord.X * World::WorldGen::ChunkSizeTiles + LocalX;
		Record.WorldY = Coord.Y * World::WorldGen::ChunkSizeTiles + LocalY;
		Record.ChunkX = Coord.X;
		Record.ChunkY = Coord.Y;
		Record.VeinIndex = static_cast<std::int32_t>(Index);
		Record.VeinId = Vein.VeinId;
		Record.Reserve = Vein.Reserve;
		Record.OreType = static_cast<std::uint8_t>(Vein.Type);
		Record.Biome =
		    static_cast<std::uint8_t>(Terrain.SampleBiomeWeights(Record.WorldX, Record.WorldY).Dominant());
		Record.bVisible = Vein.Reserve > 0;

		const float Height = FMath::Max(
		    20.0f, static_cast<float>(Terrain.SampleHeightCm(Record.WorldX, Record.WorldY)));
		const std::uint32_t Style = World::WorldGen::HashCombine(Vein.VeinId, 0x5354594Cu); // 'STYL'
		const float Scale = 1.05f + static_cast<float>(Style % 1000u) / 1000.0f * 0.50f;
		const float Yaw = static_cast<float>((Style / 1000u) % 3600u) / 10.0f;
		Record.Transform = FTransform(
		    FRotator(0.0f, Yaw, 0.0f),
		    FVector(Record.WorldX * TileCm + TileCm * 0.5f, Record.WorldY * TileCm + TileCm * 0.5f, Height),
		    FVector(Scale));
		Content.Nodes.push_back(Record);

		// ---- R7：地表矿石露头（小矿石）按概率散布 ----
		// 旧版是「半径圆内均匀 2~4 个缩小版节点」：与脉心富集无关、与矿种稀有度无关，
		// 而且会落到矿脉圆内但并非矿的地块上。现在改为逐「本矿脉主矿地块」掷骰
		// （WorldGen::ScatterVeinOutcrops，见 OreGenerator.cpp）：
		//   概率 = 0.62 × 离脉心衰减(1.00→0.22) × 值噪声成簇(0.45~1.55) × 矿种稀有度
		// 稀有矿（独居石/锂辉石/沥青铀矿）更少（×0.45）但更大（×1.55），并沿用
		// ResolveNodeMesh 已有的紫色发光材质 → 「稀有但更显眼」。
		// 一颗露头 = 一条 FSceneNodeRecord，复用现有 12 个矿种 HISM 桶（不新增 Actor、
		// 不新增 draw call）；与主节点共用 VeinId，矿采空时一起隐藏。
		// 取证开关 world.r7.outcrops 0 关掉这一层，同机位跑两次即得露头的 dc/prim/frame 代价。
		std::vector<World::WorldGen::OreOutcrop> Outcrops;
		if (CVarR7Outcrops.GetValueOnGameThread() != 0)
		{
			World::WorldGen::ScatterVeinOutcrops(Vein, Seed, Outcrops);
			Content.OutcropTiles += static_cast<int32>(Vein.MainTileIndices.size());
		}
		std::uint16_t LastHitTile = 0xFFFFu;
		for (const World::WorldGen::OreOutcrop& Outcrop : Outcrops)
		{
			const std::int32_t OutLocalX =
			    static_cast<std::int32_t>(Outcrop.LocalTile % World::WorldGen::ChunkSizeTiles);
			const std::int32_t OutLocalY =
			    static_cast<std::int32_t>(Outcrop.LocalTile / World::WorldGen::ChunkSizeTiles);
			const std::int32_t OutWorldX = Coord.X * World::WorldGen::ChunkSizeTiles + OutLocalX;
			const std::int32_t OutWorldY = Coord.Y * World::WorldGen::ChunkSizeTiles + OutLocalY;

			if (Outcrop.LocalTile != LastHitTile)
			{
				LastHitTile = Outcrop.LocalTile;
				++Content.OutcropHitTiles;
			}

			FSceneNodeRecord Small = Record; // 继承 VeinIndex/VeinId/OreType/Biome/bVisible
			Small.WorldX = OutWorldX;
			Small.WorldY = OutWorldY;
			const float SmallScale = Scale * Outcrop.ScaleMul;
			const float SmallYaw = static_cast<float>((Outcrop.Style >> 8) % 3600u) / 10.0f;
			const float SmallHeight = FMath::Max(
			    20.0f, static_cast<float>(Terrain.SampleHeightCm(OutWorldX, OutWorldY)));
			Small.Transform = FTransform(
			    FRotator(0.0f, SmallYaw, 0.0f),
			    FVector((static_cast<float>(OutWorldX) + 0.5f + Outcrop.OffsetX) * TileCm,
			            (static_cast<float>(OutWorldY) + 0.5f + Outcrop.OffsetY) * TileCm, SmallHeight),
			    FVector(SmallScale));
			Content.Nodes.push_back(Small);
			++Content.OutcropCount;
		}
	}

	// ---- 群系道具：数量由区块中心的主导群系决定（S16 植被密度），位置/种类/缩放/朝向
	//      全部由 (Seed, 区块, 序号) 决定；每个道具按自己所在地块的群系选种类，
	//      所以群系过渡带会自然出现「两种群系道具混生」的生态交错带。 ----
	const std::int32_t ChunkCenterLocal = World::WorldGen::ChunkSizeTiles / 2;
	const World::WorldGen::BiomeWeights ChunkWeights =
	    Terrain.SampleBiomeWeights(Coord.X * World::WorldGen::ChunkSizeTiles + ChunkCenterLocal,
	                               Coord.Y * World::WorldGen::ChunkSizeTiles + ChunkCenterLocal);
	const World::WorldGen::Biome ChunkBiome = ChunkWeights.Dominant();
	// S21: blend density by all 5 biome weights instead of a hard Dominant() switch.
	// Transition chunks now get a smooth density ramp (and both prop kinds still mix
	// per tile in ChoosePropKind), so forest edges stop popping at 64 m borders.
	float WeightedMin = 0.0f;
	float WeightedMax = 0.0f;
	float WeightSum = 0.0f;
	for (std::size_t BiomeIndex = 0; BiomeIndex < World::WorldGen::BiomeCount; ++BiomeIndex)
	{
		int32 LocalMin = 0;
		int32 LocalMax = 0;
		PropDensityForBiome(static_cast<World::WorldGen::Biome>(BiomeIndex), LocalMin, LocalMax);
		const float Weight = static_cast<float>(ChunkWeights[static_cast<World::WorldGen::Biome>(BiomeIndex)]);
		WeightedMin += Weight * static_cast<float>(LocalMin);
		WeightedMax += Weight * static_cast<float>(LocalMax);
		WeightSum += Weight;
	}
	if (WeightSum <= 0.0f)
	{
		WeightSum = 255.0f;
	}
	int32 MinProps = FMath::RoundToInt(WeightedMin / WeightSum);
	int32 MaxProps = FMath::RoundToInt(WeightedMax / WeightSum);
	if (MaxProps < MinProps)
	{
		MaxProps = MinProps;
	}
	const std::uint32_t PropHash = World::WorldGen::HashChunkCoord(Coord, Seed ^ 0x50524F50u); // 'PROP'
	const std::uint32_t CountHash = World::WorldGen::HashCombine(PropHash, 0x434F554Eu);        // 'COUN'
	const int32 PropCount =
	    MaxProps > 0 ? MinProps + static_cast<int32>(CountHash % static_cast<std::uint32_t>(MaxProps - MinProps + 1))
	                 : 0;
	Content.ChunkBiome = static_cast<std::uint8_t>(ChunkBiome);
	Content.DensityTarget = PropCount;
	Content.Props.reserve(static_cast<std::size_t>(PropCount));
	TArray<std::uint16_t> UsedTiles;
	UsedTiles.Reserve(PropCount);
	// S28：每区块最多尝试 Count*3 次（森林密度提高后上界从 80 提到 600）。
	const int32 AttemptCount = FMath::Clamp(PropCount * 3, 8, 600);
	for (int32 Index = 0; Index < AttemptCount && static_cast<int32>(Content.Props.size()) < PropCount;
	     ++Index)
	{
		std::uint32_t AttemptHash =
		    World::WorldGen::HashCombine(PropHash, static_cast<std::uint32_t>(Index) * 2654435761u + 0x494E4458u);
		for (int32 Attempt = 0; Attempt < 8; ++Attempt)
		{
			AttemptHash =
			    World::WorldGen::HashCombine(AttemptHash, static_cast<std::uint32_t>(Attempt) + 1u);
			const std::int32_t LocalX = static_cast<std::int32_t>(AttemptHash % 64u);
			const std::int32_t LocalY = static_cast<std::int32_t>((AttemptHash / 64u) % 64u);
			const std::uint16_t TileIndex =
			    World::WorldGen::LocalTileIndex(LocalX, LocalY);
			const std::int32_t WorldX = Coord.X * World::WorldGen::ChunkSizeTiles + LocalX;
			const std::int32_t WorldY = Coord.Y * World::WorldGen::ChunkSizeTiles + LocalY;
			if (UsedTiles.Contains(TileIndex))
			{
				continue;
			}
			const World::WorldGen::Biome Biome =
			    Terrain.SampleBiomeWeights(WorldX, WorldY).Dominant();
			const std::uint8_t Kind =
			    ChoosePropKind(Biome, World::WorldGen::HashCombine(AttemptHash, 0x4B494E44u));
			if (Kind == 0xFFu)
			{
				continue; // 海洋地块：这一轮换个位置
			}

			// 不要骑在矿脉节点上（矿脉半径 1–3 格，中心 1 格内必让）。
			bool bTooNearNode = false;
			for (const FSceneNodeRecord& Node : Content.Nodes)
			{
				if (FMath::Abs(Node.WorldX - WorldX) <= 1 && FMath::Abs(Node.WorldY - WorldY) <= 1)
				{
					bTooNearNode = true;
					break;
				}
			}
			if (bTooNearNode)
			{
				continue;
			}

			const float Height = FMath::Max(
			    20.0f, static_cast<float>(Terrain.SampleHeightCm(WorldX, WorldY)));
			const std::uint32_t Style = World::WorldGen::HashCombine(AttemptHash, 0x5354594Cu);
			const float Scale = 0.85f + static_cast<float>(Style % 1000u) / 1000.0f * 0.45f;
			const float Yaw = static_cast<float>((Style / 1000u) % 3600u) / 10.0f;

			FScenePropRecord Prop;
			Prop.WorldX = WorldX;
			Prop.WorldY = WorldY;
			Prop.Kind = Kind;
			Prop.Biome = static_cast<std::uint8_t>(Biome);
			Prop.Transform = FTransform(
			    FRotator(0.0f, Yaw, 0.0f),
			    FVector(WorldX * TileCm + TileCm * 0.5f, WorldY * TileCm + TileCm * 0.5f, Height),
			    FVector(Scale));
			Content.Props.push_back(Prop);
			UsedTiles.Add(TileIndex);
			break;
		}
	}

	Content.GenerationMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	TotalGenerationMs += Content.GenerationMs;
	ChunkCache.push_back(std::move(Content));

	// 缓存上限：走路来回走不该把内存吃光（512 区块 ≈ 几十 MB 的临时记录，这里只要 128）。
	constexpr std::size_t MaxCachedChunks = 128;
	if (ChunkCache.size() > MaxCachedChunks)
	{
		ChunkCache.erase(ChunkCache.begin());
	}

	const FSceneChunkContent& Stored = ChunkCache.back();
	UE_LOG(LogWorldSceneContent, Display,
	       TEXT("[S10.8] content chunk (%d,%d): veins=%d nodes=%d outcrops=%d tiles=%d hit=%d props=%d/%d "
	            "biome=%s %.2f ms"),
	       Coord.X, Coord.Y, Stored.VeinCount, static_cast<int32>(Stored.Nodes.size()),
	       Stored.OutcropCount, Stored.OutcropTiles, Stored.OutcropHitTiles,
	       static_cast<int32>(Stored.Props.size()), PropCount, BiomeKeyName(static_cast<std::uint8_t>(ChunkBiome)),
	       Stored.GenerationMs);
	return true;
}

bool UFactorySceneContentView::UpdateWindowChunks(int32 CenterTileX, int32 CenterTileY, int32 TilesPerSide)
{
	WindowCenterTileX = CenterTileX;
	WindowCenterTileY = CenterTileY;
	WindowTilesPerSide = FMath::Clamp(TilesPerSide, 0, 256);
	PendingChunks.clear();
	if (WindowTilesPerSide <= 0)
	{
		return true;
	}

	const int32 Half = WindowTilesPerSide / 2;
	const int32 MinTileX = CenterTileX - Half;
	const int32 MinTileY = CenterTileY - Half;
	const int32 MaxTileX = MinTileX + WindowTilesPerSide - 1;
	const int32 MaxTileY = MinTileY + WindowTilesPerSide - 1;
	const World::WorldGen::ChunkCoord MinChunk = World::WorldGen::WorldTileToChunk(MinTileX, MinTileY);
	const World::WorldGen::ChunkCoord MaxChunk = World::WorldGen::WorldTileToChunk(MaxTileX, MaxTileY);

	for (int32 ChunkY = MinChunk.Y; ChunkY <= MaxChunk.Y; ++ChunkY)
	{
		for (int32 ChunkX = MinChunk.X; ChunkX <= MaxChunk.X; ++ChunkX)
		{
			const World::WorldGen::ChunkCoord Coord{ChunkX, ChunkY};
			if (FindChunkContent(Coord) == nullptr)
			{
				PendingChunks.push_back(Coord);
			}
		}
	}
	return true;
}

bool UFactorySceneContentView::Refresh(const World::Game::FSimRuntime& Runtime, int32 CenterTileX,
                                       int32 CenterTileY, int32 TilesPerSide, bool bImmediate)
{
	if (!Runtime.IsInitialized())
	{
		return false;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	const std::uint32_t Serial = Runtime.GetWorldSerial();
	const std::uint32_t Seed = Runtime.GetTerrain().GetSeed();

	bool bWindowChanged = false;
	if (Serial != WindowSerial || Seed != WindowSeed)
	{
		// 世界重建/读档/换种子：旧内容全部作废（矿脉储量也回到满值）。
		ClearContent();
		WindowSerial = Serial;
		WindowSeed = Seed;
		bWindowChanged = true;
	}
	if (CenterTileX != WindowCenterTileX || CenterTileY != WindowCenterTileY ||
	    FMath::Clamp(TilesPerSide, 0, 256) != WindowTilesPerSide || bWindowChanged)
	{
		UpdateWindowChunks(CenterTileX, CenterTileY, TilesPerSide);
		bWindowChanged = true;
	}

	// 结构变了（机器被建/拆）：只重算避让过滤，不重新生成区块。
	const bool bStructureChanged = bStructureDirty;
	bStructureDirty = false;
	const bool bImmediateWork = bImmediate && !PendingChunks.empty();
	if (!bWindowChanged && !bStructureChanged && !bImmediateWork)
	{
		// 稳态：窗口没动，只可能还有没生成完的区块（由 TickPending 按预算摊开）。
		return false;
	}

	if (bImmediate)
	{
		while (!PendingChunks.empty())
		{
			const World::WorldGen::ChunkCoord Coord = PendingChunks.back();
			PendingChunks.pop_back();
			GenerateChunkContent(Runtime, Coord);
		}
	}

	RebuildBuckets(Runtime);
	Rebuilds++;
	LastRefreshMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	PeakRefreshMs = FMath::Max(PeakRefreshMs, LastRefreshMs);
	return true;
}

bool UFactorySceneContentView::TickPending(const World::Game::FSimRuntime& Runtime)
{
	if (PendingChunks.empty())
	{
		return false;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	const World::WorldGen::ChunkCoord Coord = PendingChunks.back();
	PendingChunks.pop_back();
	if (!GenerateChunkContent(Runtime, Coord))
	{
		return false; // 已经在缓存里（窗口抖动），下帧继续
	}
	RebuildBuckets(Runtime);
	++Rebuilds;
	LastRefreshMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	PeakRefreshMs = FMath::Max(PeakRefreshMs, LastRefreshMs);
	return true;
}

void UFactorySceneContentView::BuildOccupiedTiles(
    const World::Game::FSimRuntime& Runtime, TSet<std::uint64_t>& OutMachineNear2,
    TSet<std::uint64_t>& OutMachineNear1, TSet<std::uint64_t>& OutBeltNear1) const
{
	if (WindowTilesPerSide <= 0)
	{
		return;
	}
	const int32 Half = WindowTilesPerSide / 2;
	const int32 MinX = WindowCenterTileX - Half - 8;
	const int32 MinY = WindowCenterTileY - Half - 8;
	const int32 MaxX = WindowCenterTileX - Half + WindowTilesPerSide + 8;
	const int32 MaxY = WindowCenterTileY - Half + WindowTilesPerSide + 8;

	for (const World::Sim::Machine& Machine : Runtime.GetWorld().Machines())
	{
		if (!Machine.bAlive)
		{
			continue;
		}
		const int32 Width = FMath::Max(1, Machine.EffectiveWidth());
		const int32 Height = FMath::Max(1, Machine.EffectiveHeight());
		if (Machine.X + Width + 2 < MinX || Machine.X - 2 > MaxX || Machine.Y + Height + 2 < MinY ||
		    Machine.Y - 2 > MaxY)
		{
			continue;
		}
		for (int32 Y = Machine.Y - 1; Y <= Machine.Y + Height; ++Y)
		{
			for (int32 X = Machine.X - 1; X <= Machine.X + Width; ++X)
			{
				OutMachineNear1.Add(TileKey(X, Y));
			}
		}
		for (int32 Y = Machine.Y - 2; Y <= Machine.Y + Height + 1; ++Y)
		{
			for (int32 X = Machine.X - 2; X <= Machine.X + Width + 1; ++X)
			{
				OutMachineNear2.Add(TileKey(X, Y));
			}
		}
	}

	for (const World::Sim::Belt& Belt : Runtime.GetWorld().Belts())
	{
		if (!Belt.bAlive)
		{
			continue;
		}
		if (Belt.X + 1 < MinX || Belt.X - 1 > MaxX || Belt.Y + 1 < MinY || Belt.Y - 1 > MaxY)
		{
			continue;
		}
		for (int32 DeltaY = -1; DeltaY <= 1; ++DeltaY)
		{
			for (int32 DeltaX = -1; DeltaX <= 1; ++DeltaX)
			{
				OutBeltNear1.Add(TileKey(Belt.X + DeltaX, Belt.Y + DeltaY));
			}
		}
	}
}

void UFactorySceneContentView::RebuildBuckets(const World::Game::FSimRuntime& Runtime)
{
	LoadRealAssets();
	TSet<std::uint64_t> MachineNear2;
	TSet<std::uint64_t> MachineNear1;
	TSet<std::uint64_t> BeltNear1;
	BuildOccupiedTiles(Runtime, MachineNear2, MachineNear1, BeltNear1);

	TArray<TArray<FTransform>> NodeTransforms;
	NodeTransforms.SetNum(NodeBuckets.Num());
	TArray<TArray<FTransform>> PropTransforms;
	PropTransforms.SetNum(PropBuckets.Num());
	TArray<TArray<FTransform>> RealTransforms;
	RealTransforms.SetNum(RealisticBuckets.Num());

	const bool bUseRealAssets = IsRealisticAssetsEnabled();
	const bool bUseHighPoly = IsHighPolyAssetsEnabled();
	const std::uint32_t Seed = Runtime.GetTerrain().GetSeed();
	int32 NodeInstances = 0;
	int32 PropInstances = 0;
	// E8 evidence: how many props landed on the "ruined pillar" slot, and what they became.
	int32 E8PillarSlotProps = 0;
	int32 E8PillarSlotNear = 0;
	int32 E8PillarSlotFar = 0;
	int32 E8PillarSlotFallback = 0;
	int32 E8PillarSlotHidden = 0;
	RealisticInstances = 0;
	HighPolyInstances = 0;
	LodHighInstances = 0;
	LodLowInstances = 0;
	const float CenterTileXF = static_cast<float>(WindowCenterTileX);
	const float CenterTileYF = static_cast<float>(WindowCenterTileY);
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		for (const FSceneNodeRecord& Node : Chunk.Nodes)
		{
			if (!Node.bVisible || !IsTileInWindow(Node.WorldX, Node.WorldY))
			{
				continue;
			}
			// 采矿机/建筑压在矿脉上时不再画岩石（建造后由结构变更触发重建）。
			if (MachineNear1.Contains(TileKey(Node.WorldX, Node.WorldY)))
			{
				continue;
			}
			if (Node.OreType < static_cast<std::uint8_t>(NodeTransforms.Num()))
			{
				int32 OreIndex = static_cast<int32>(Node.OreType);
				// E9: 50 % of the flat-slab nodes are drawn as a boulder instead (the user pointed
				// at the flat slabs as the thing that "lies on the surface"). Routing them into
				// another ore type's bucket costs no extra bucket and no extra asset.
				if (OreIndex >= 0 && OreIndex < static_cast<int32>(UE_ARRAY_COUNT(E9FlatSlabBoulderByOre)))
				{
					const int32 BoulderedOre = E9FlatSlabBoulderByOre[OreIndex];
					if (BoulderedOre >= 0 && BoulderedOre < static_cast<int32>(NodeTransforms.Num()))
					{
						const std::uint32_t Flip = World::WorldGen::HashCombine(
						    World::WorldGen::HashCombine(static_cast<std::uint32_t>(Node.WorldX),
						                                 static_cast<std::uint32_t>(Node.WorldY)),
						    0x4539464Cu); // 'E9FL'
						if ((Flip & 1u) == 0u)
						{
							if (GE8NodeNormScale[BoulderedOre] <= 0.0f)
							{
								ResolveNodeMesh(BoulderedOre);
							}
							if (GE8NodeNormScale[BoulderedOre] > 0.0f)
							{
								OreIndex = BoulderedOre;
							}
						}
					}
				}
				FTransform NodeTransform = Node.Transform;
				// E8 收尾：节点现在是扫描岩石，按包围盒归一化 + 底部落地（原始 FBX 尺度不可信）。
				if (OreIndex >= 0 && OreIndex < static_cast<int32>(UE_ARRAY_COUNT(GE8NodeNormScale)) &&
				    GE8NodeNormScale[OreIndex] > 0.0f)
				{
					const float Norm = GE8NodeNormScale[OreIndex];
					const float ScaleZ = NodeTransform.GetScale3D().Z;
					const FVector Scaled = NodeTransform.GetScale3D() * Norm;
					FVector Location = NodeTransform.GetLocation();
					Location.Z -= GE8NodeBottomCm[OreIndex] * Norm * ScaleZ;
					// E9 (user "石头还是没有放进地里，全都平放在表面"): bury 50-75 % of the rock's
					// OWN height plus a fixed 5-10 cm, and tilt it onto the terrain normal, so
					// the rock is bedded in the ground instead of resting on it.
					const int32 SinkSeed = static_cast<int32>(HashCombine(
					    static_cast<std::uint32_t>(GetTypeHash(FIntPoint(Node.WorldX, Node.WorldY))),
					    0x4539524Bu)); // 'E9RK'
					FRandomStream RockRng(SinkSeed);
					const float RockHeightCm = GE9NodeHeightCm[OreIndex] * ScaleZ;
					Location.Z -=
					    RockRng.FRandRange(E9RockSinkMinFraction, E9RockSinkMaxFraction) *
					        RockHeightCm +
					    RockRng.FRandRange(E9RockExtraSinkMinCm, E9RockExtraSinkMaxCm);
					const FQuat Tilt = E9TerrainNormalQuat(Runtime.GetTerrain(), Node.WorldX, Node.WorldY);
					NodeTransform =
					    FTransform(Tilt * NodeTransform.GetRotation(), Location, Scaled);
				}
				NodeTransforms[OreIndex].Add(NodeTransform);
				++NodeInstances;
			}
		}
		for (const FScenePropRecord& Prop : Chunk.Props)
		{
			if (!IsTileInWindow(Prop.WorldX, Prop.WorldY))
			{
				continue;
			}
			// 机器/传送带 ±2 格避让：生成期不删记录，呈现期统一过滤（S10.8 原规则）。
			if (MachineNear2.Contains(TileKey(Prop.WorldX, Prop.WorldY)) ||
			    BeltNear1.Contains(TileKey(Prop.WorldX, Prop.WorldY)))
			{
				continue;
			}
			if (bUseRealAssets || bUseHighPoly)
			{
				const std::uint32_t Hash = World::WorldGen::HashCombine(
				    World::WorldGen::HashCombine(static_cast<std::uint32_t>(Prop.WorldX),
				                                 static_cast<std::uint32_t>(Prop.WorldY)),
				    Seed ^ 0x53323852u); // 'S28R'（S29 沿用同一个 salt：同 Seed 同坐标 → 同一个道具换皮）
				// 地面高度 = 道具记录的 Z（S16 放置时已贴地），S29 用它做松林/雪线规则。
				// 距离 = 道具到窗口中心（相机所在区块）的平面地块距离，用于近高模/远低模 LOD。
				const float DistanceTiles = FMath::Sqrt(
				    FMath::Square(static_cast<float>(Prop.WorldX) - CenterTileXF) +
				    FMath::Square(static_cast<float>(Prop.WorldY) - CenterTileYF));
				const int32 RealIndex = ChooseRealAssetIndex(static_cast<int32>(Prop.Kind), Hash,
				                                            Prop.Transform.GetLocation().Z, DistanceTiles);
				if (static_cast<int32>(Prop.Kind) == static_cast<int32>(EScenePropKind::RuinedPillar))
				{
					++E8PillarSlotProps;
					if (RealIndex == -2)
					{
						++E8PillarSlotHidden;
					}
					else if (RealTransforms.IsValidIndex(RealIndex))
					{
						++(RealAssets[RealIndex].bHighPoly ? E8PillarSlotNear : E8PillarSlotFar);
					}
					else
					{
						++E8PillarSlotFallback;
					}
				}
				if (RealIndex == -2)
				{
					continue; // 高精档显式隐藏（雪线以上的树）
				}
				if (RealTransforms.IsValidIndex(RealIndex) && ResolveRealMesh(RealIndex) != nullptr)
				{
					const FSceneRealAsset& Asset = RealAssets[RealIndex];
					const FTransform& Source = Prop.Transform;
					const FVector RecordScale = Source.GetScale3D();
					FVector Location = Source.GetLocation();
					Location.Z += Asset.ZOffsetCm * RecordScale.Z;
					FVector InstanceScale = RecordScale * Asset.BaseScale;
					FQuat InstanceRotation = Source.GetRotation();
					// E9: the scanned rocks of this layer (boulder clusters and the rocks that
					// took over the ruined-pillar slot) get the same bury as the ore nodes -
					// 50-75 % of their own height plus 5-10 cm, tilted to the terrain normal.
					const int32 KindInt = static_cast<int32>(Prop.Kind);
					if (KindInt == static_cast<int32>(EScenePropKind::BoulderCluster) ||
					    KindInt == static_cast<int32>(EScenePropKind::RuinedPillar))
					{
						UStaticMesh* RockMesh = ResolveRealMesh(RealIndex);
						if (RockMesh != nullptr)
						{
							const FBox RockBox = RockMesh->GetBoundingBox();
							const float RockHeightCm = FMath::Max(
							    1.0f, static_cast<float>(RockBox.Max.Z - RockBox.Min.Z) *
							              Asset.BaseScale * RecordScale.Z);
							const int32 RockSeed = static_cast<int32>(HashCombine(
							    static_cast<std::uint32_t>(
							        GetTypeHash(FIntPoint(Prop.WorldX, Prop.WorldY))),
							    0x4539524Bu));
							FRandomStream RockRng(RockSeed);
							Location.Z -=
							    RockRng.FRandRange(E9RockSinkMinFraction, E9RockSinkMaxFraction) *
							        RockHeightCm +
							    RockRng.FRandRange(E9RockExtraSinkMinCm, E9RockExtraSinkMaxCm);
							InstanceRotation =
							    E9TerrainNormalQuat(Runtime.GetTerrain(), Prop.WorldX, Prop.WorldY) *
							    InstanceRotation;
						}
					}
					const FTransform Instance(InstanceRotation, Location, InstanceScale);
					RealTransforms[RealIndex].Add(Instance);
					if (Asset.bHighPoly)
					{
						++HighPolyInstances;
						++LodHighInstances;
					}
					else
					{
						++RealisticInstances;
						++LodLowInstances;
					}
					continue;
				}
				// 资产缺失/该种类不替换（水晶）：回落到 S10.8 低模桶。
			}
			if (Prop.Kind < static_cast<std::uint8_t>(PropTransforms.Num()))
			{
				const int32 PropKindInt = static_cast<int32>(Prop.Kind);
				FTransform FallbackTransform = Prop.Transform;
				if (PropKindInt == static_cast<int32>(EScenePropKind::RuinedPillar) &&
				    GE8PillarRockNormScale > 0.0f)
				{
					// E8：低模兜底桶里这一位是扫描巨砾，把 FBX 原始尺度归一化到 300 cm。
					FallbackTransform.SetScale3D(FallbackTransform.GetScale3D() *
					                             GE8PillarRockNormScale);
				}
				else if (PropKindInt == static_cast<int32>(EScenePropKind::BoulderCluster) &&
				         GE8BoulderClusterNormScale > 0.0f)
				{
					FallbackTransform.SetScale3D(FallbackTransform.GetScale3D() *
					                             GE8BoulderClusterNormScale);
				}
				if ((PropKindInt == static_cast<int32>(EScenePropKind::RuinedPillar) &&
				     GE8PillarRockNormScale > 0.0f) ||
				    (PropKindInt == static_cast<int32>(EScenePropKind::BoulderCluster) &&
				     GE8BoulderClusterNormScale > 0.0f))
				{
					// E9: same bury rule as the ore nodes and the S28/S29 rocks.
					const float TargetCm = PropKindInt == static_cast<int32>(EScenePropKind::RuinedPillar)
					                           ? E8PillarRockTargetCm
					                           : E8BoulderClusterTargetCm;
					const float RockHeightCm =
					    FMath::Max(1.0f, TargetCm * 0.70f * FallbackTransform.GetScale3D().Z);
					const int32 RockSeed = static_cast<int32>(HashCombine(
					    static_cast<std::uint32_t>(
					        GetTypeHash(FIntPoint(Prop.WorldX, Prop.WorldY))),
					    0x4539524Bu));
					FRandomStream RockRng(RockSeed);
					FVector RockLocation = FallbackTransform.GetLocation();
					RockLocation.Z -=
					    RockRng.FRandRange(E9RockSinkMinFraction, E9RockSinkMaxFraction) *
					        RockHeightCm +
					    RockRng.FRandRange(E9RockExtraSinkMinCm, E9RockExtraSinkMaxCm);
					FallbackTransform = FTransform(
					    E9TerrainNormalQuat(Runtime.GetTerrain(), Prop.WorldX, Prop.WorldY) *
					        FallbackTransform.GetRotation(),
					    RockLocation, FallbackTransform.GetScale3D());
				}
				PropTransforms[PropKindInt].Add(FallbackTransform);
				++PropInstances;
			}
		}
	}

	auto ApplyBucket = [](UHierarchicalInstancedStaticMeshComponent* Bucket, const TArray<FTransform>& Transforms)
	{
		if (Bucket == nullptr)
		{
			return;
		}
		Bucket->ClearInstances();
		if (Transforms.Num() > 0)
		{
			Bucket->AddInstances(Transforms, /*bShouldReturnIndices=*/false, /*bWorldSpace=*/true);
		}
	};

	for (int32 Index = 0; Index < NodeBuckets.Num(); ++Index)
	{
		if (NodeTransforms[Index].Num() > 0 && ResolveNodeMesh(Index) == nullptr)
		{
			continue;
		}
		ApplyBucket(NodeBuckets[Index].Get(), NodeTransforms[Index]);
	}
	for (int32 Index = 0; Index < PropBuckets.Num(); ++Index)
	{
		if (PropTransforms[Index].Num() > 0 && ResolvePropMesh(Index) == nullptr)
		{
			continue;
		}
		ApplyBucket(PropBuckets[Index].Get(), PropTransforms[Index]);
	}
	for (int32 Index = 0; Index < RealisticBuckets.Num(); ++Index)
	{
		if (RealTransforms[Index].Num() > 0 && ResolveRealMesh(Index) == nullptr)
		{
			continue;
		}
		ApplyBucket(RealisticBuckets[Index].Get(), RealTransforms[Index]);
	}

	UE_LOG(LogWorldSceneContent, Verbose,
	       TEXT("[S10.8] content buckets rebuilt: chunks=%d nodes=%d props=%d real=%d pending=%d"),
	       static_cast<int32>(ChunkCache.size()), NodeInstances, PropInstances, RealisticInstances,
	       static_cast<int32>(PendingChunks.size()));
	if (E8PillarSlotProps > 0)
	{
		UE_LOG(LogWorldSceneContent, Display,
		       TEXT("[E8] pillar slot: props=%d -> scanned rock near=%d far=%d, hidden=%d, legacy/"
		            "fallback=%d (legacyCvar=%d)"),
		       E8PillarSlotProps, E8PillarSlotNear, E8PillarSlotFar, E8PillarSlotHidden,
		       E8PillarSlotFallback, CVarE8LegacyPillars.GetValueOnGameThread());
	}
}

int32 UFactorySceneContentView::PollDepletion(const World::Game::FSimRuntime& Runtime)
{
	if (ChunkCache.empty())
	{
		return 0;
	}
	const UWorld* World = GetWorld();
	const USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return 0;
	}
	const World::Game::FOreField& OreField = Sim->GetOreField();

	int32 NewlyHidden = 0;
	for (FSceneChunkContent& Chunk : ChunkCache)
	{
		if (Chunk.Nodes.empty())
		{
			continue;
		}
		// FindChunk 只查缓存，不会触发生成；没缓存说明这个区块还没被采过，储量一定是满的。
		const World::WorldGen::ChunkOres* Ores = OreField.FindChunk(Chunk.Coord);
		if (Ores == nullptr)
		{
			continue;
		}
		for (FSceneNodeRecord& Node : Chunk.Nodes)
		{
			if (!Node.bVisible)
			{
				continue;
			}
			std::int32_t Reserve = -1;
			if (Node.VeinIndex >= 0 && Node.VeinIndex < static_cast<std::int32_t>(Ores->Veins.size()) &&
			    Ores->Veins[static_cast<std::size_t>(Node.VeinIndex)].VeinId == Node.VeinId)
			{
				Reserve = Ores->Veins[static_cast<std::size_t>(Node.VeinIndex)].Reserve;
			}
			else
			{
				for (const World::WorldGen::OreVein& Vein : Ores->Veins)
				{
					if (Vein.VeinId == Node.VeinId)
					{
						Reserve = Vein.Reserve;
						break;
					}
				}
			}
			if (Reserve == 0)
			{
				Node.bVisible = false;
				++NewlyHidden;
			}
		}
	}

	if (NewlyHidden > 0)
	{
		HiddenNodes += NewlyHidden;
		RebuildBuckets(Runtime);
		UE_LOG(LogWorldSceneContent, Display,
		       TEXT("[S10.8] content depleted: newlyHidden=%d hiddenTotal=%d visibleNodes=%d "
		            "nodeInstances=%d"),
		       NewlyHidden, HiddenNodes, GetVisibleNodeCount(), GetNodeInstanceCount());
	}
	return NewlyHidden;
}

int32 UFactorySceneContentView::GetNodeInstanceCount() const
{
	int32 Count = 0;
	for (const TObjectPtr<UHierarchicalInstancedStaticMeshComponent>& Bucket : NodeBuckets)
	{
		if (Bucket != nullptr)
		{
			Count += Bucket->GetInstanceCount();
		}
	}
	return Count;
}

int32 UFactorySceneContentView::GetPropInstanceCount() const
{
	int32 Count = 0;
	for (const TObjectPtr<UHierarchicalInstancedStaticMeshComponent>& Bucket : PropBuckets)
	{
		if (Bucket != nullptr)
		{
			Count += Bucket->GetInstanceCount();
		}
	}
	return Count;
}

int32 UFactorySceneContentView::GetVisibleNodeCount() const
{
	int32 Count = 0;
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		for (const FSceneNodeRecord& Node : Chunk.Nodes)
		{
			if (Node.bVisible && IsTileInWindow(Node.WorldX, Node.WorldY))
			{
				++Count;
			}
		}
	}
	return Count;
}

int32 UFactorySceneContentView::GetNodeRecordCount() const
{
	int32 Count = 0;
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		Count += static_cast<int32>(Chunk.Nodes.size());
	}
	return Count;
}

int32 UFactorySceneContentView::GetPropRecordCount() const
{
	int32 Count = 0;
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		Count += static_cast<int32>(Chunk.Props.size());
	}
	return Count;
}

int32 UFactorySceneContentView::GetChunkCacheCount() const
{
	return static_cast<int32>(ChunkCache.size());
}

int32 UFactorySceneContentView::GetPendingChunkCount() const
{
	return static_cast<int32>(PendingChunks.size());
}

void UFactorySceneContentView::LogSummary() const
{
	int32 NodeBucketCount = 0;
	FString NodeBucketsText;
	for (int32 Index = 0; Index < NodeBuckets.Num(); ++Index)
	{
		const int32 BucketInstances = NodeBuckets[Index] != nullptr ? NodeBuckets[Index]->GetInstanceCount() : 0;
		if (BucketInstances > 0)
		{
			++NodeBucketCount;
			NodeBucketsText += FString::Printf(TEXT(" %s=%d"), OreKeyName(static_cast<std::uint8_t>(Index)),
			                                   BucketInstances);
		}
	}
	int32 PropBucketCount = 0;
	FString PropBucketsText;
	for (int32 Index = 0; Index < PropBuckets.Num(); ++Index)
	{
		const int32 BucketInstances = PropBuckets[Index] != nullptr ? PropBuckets[Index]->GetInstanceCount() : 0;
		if (BucketInstances > 0)
		{
			++PropBucketCount;
			PropBucketsText +=
			    FString::Printf(TEXT(" %s=%d"), PropKindName(Index), BucketInstances);
		}
	}

	UE_LOG(LogWorldSceneContent, Display,
	       TEXT("[S10.8] content summary: window=(%d,%d) side=%d chunks=%d pending=%d nodes=%d "
	            "(buckets=%d)%s props=%d (buckets=%d)%s hidden=%d rebuilds=%d last_ms=%.3f peak_ms=%.3f "
	            "gen_total_ms=%.1f meshes=%d | S28 real=%d/%d assets=%d meshes=%d enabled=%d "
	            "| S29 hp=%d hpAssets=%d enabled=%d | LOD on=%d near=%dm far=%dm high=%d low=%d"),
	       WindowCenterTileX, WindowCenterTileY, WindowTilesPerSide, GetChunkCacheCount(),
	       GetPendingChunkCount(), GetNodeInstanceCount(), NodeBucketCount, *NodeBucketsText,
	       GetPropInstanceCount(), PropBucketCount, *PropBucketsText, HiddenNodes, Rebuilds, LastRefreshMs,
	       PeakRefreshMs, TotalGenerationMs, LoadedContentMeshes, GetRealisticInstanceCount(),
	       RealisticBuckets.Num(), RealAssets.Num(), LoadedRealMeshes, IsRealisticAssetsEnabled() ? 1 : 0,
	       GetHighPolyInstanceCount(), GetHighPolyAssetCount(), IsHighPolyAssetsEnabled() ? 1 : 0,
	       bDistanceLod ? 1 : 0, LodNearTiles, LodFarTiles, LodHighInstances, LodLowInstances);

	// 逐节点明细（矿种 / 地块 / 区块 / 矿脉序号 / 储量）——验收时对着 S2 矿脉位置看。
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		for (const FSceneNodeRecord& Node : Chunk.Nodes)
		{
			UE_LOG(LogWorldSceneContent, Display,
			       TEXT("[S10.8] node ore=%s tile=(%d,%d) chunk=(%d,%d) vein=%d id=%u reserve=%d "
			                    "inWindow=%d visible=%d scale=%.2f yaw=%.1f"),
			       OreKeyName(Node.OreType), Node.WorldX, Node.WorldY, Node.ChunkX, Node.ChunkY,
			       Node.VeinIndex, Node.VeinId, Node.Reserve, IsTileInWindow(Node.WorldX, Node.WorldY) ? 1 : 0,
			       Node.bVisible ? 1 : 0, static_cast<float>(Node.Transform.GetScale3D().X),
			       static_cast<float>(Node.Transform.Rotator().Yaw));
		}
	}

	// 道具按群系统计（同种子同结果的可回归证据）。
	int32 PropByBiome[World::WorldGen::BiomeCount] = {};
	int32 PropByKind[ScenePropKindCount] = {0, 0, 0, 0, 0, 0, 0, 0};
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		for (const FScenePropRecord& Prop : Chunk.Props)
		{
			if (Prop.Biome < World::WorldGen::BiomeCount)
			{
				++PropByBiome[Prop.Biome];
			}
			if (Prop.Kind < ScenePropKindCount)
			{
				++PropByKind[Prop.Kind];
			}
		}
	}
	FString BiomeText;
	for (int32 Index = 0; Index < static_cast<int32>(World::WorldGen::BiomeCount); ++Index)
	{
		BiomeText += FString::Printf(TEXT("%s%s=%d"), Index == 0 ? TEXT("") : TEXT(" "),
		                             BiomeKeyName(static_cast<std::uint8_t>(Index)), PropByBiome[Index]);
	}
	UE_LOG(LogWorldSceneContent, Display, TEXT("[S10.8] props by biome: %s"), *BiomeText);

	// S16 矿种梯度：节点按「群系 × 矿种」统计（矿种由 S2 的 OreWeightsByBiome 决定，
	// 所以这张矩阵就是「矿种梯度」的可回归证据：平原铁/铜多、森林稀有矿多、沙漠石油多）。
	int32 OreByBiome[World::WorldGen::BiomeCount][World::WorldGen::OreTypeCount] = {};
	int32 NodesByBiome[World::WorldGen::BiomeCount] = {};
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		for (const FSceneNodeRecord& Node : Chunk.Nodes)
		{
			if (Node.Biome < World::WorldGen::BiomeCount && Node.OreType < World::WorldGen::OreTypeCount)
			{
				++OreByBiome[Node.Biome][Node.OreType];
				++NodesByBiome[Node.Biome];
			}
		}
	}
	for (int32 BiomeIndex = 0; BiomeIndex < static_cast<int32>(World::WorldGen::BiomeCount); ++BiomeIndex)
	{
		UE_LOG(LogWorldSceneContent, Display,
		       TEXT("[S16] ore gradient: %s nodes=%d iron=%d copper=%d coal=%d stone=%d oil=%d rare=%d"),
		       BiomeKeyName(static_cast<std::uint8_t>(BiomeIndex)), NodesByBiome[BiomeIndex],
		       OreByBiome[BiomeIndex][0], OreByBiome[BiomeIndex][1], OreByBiome[BiomeIndex][2],
		       OreByBiome[BiomeIndex][3], OreByBiome[BiomeIndex][4], OreByBiome[BiomeIndex][5]);
	}

	// S16 植被密度：每个群系的「道具数 / 区块」统计，验证森林 > 平原 > 沙漠 > 火山。
	int32 ChunksByBiome[World::WorldGen::BiomeCount] = {};
	int32 PropsByBiomeChunk[World::WorldGen::BiomeCount] = {};
	int32 TargetsByBiome[World::WorldGen::BiomeCount] = {};
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		if (Chunk.ChunkBiome < World::WorldGen::BiomeCount)
		{
			++ChunksByBiome[Chunk.ChunkBiome];
			PropsByBiomeChunk[Chunk.ChunkBiome] += static_cast<int32>(Chunk.Props.size());
			TargetsByBiome[Chunk.ChunkBiome] += Chunk.DensityTarget;
		}
	}
	for (int32 BiomeIndex = 0; BiomeIndex < static_cast<int32>(World::WorldGen::BiomeCount); ++BiomeIndex)
	{
		if (ChunksByBiome[BiomeIndex] <= 0)
		{
			continue;
		}
		const double ChunkCount = static_cast<double>(ChunksByBiome[BiomeIndex]);
		UE_LOG(LogWorldSceneContent, Display,
		       TEXT("[S16] vegetation density: %s chunks=%d props/chunk=%.2f target/chunk=%.2f"),
		       BiomeKeyName(static_cast<std::uint8_t>(BiomeIndex)), ChunksByBiome[BiomeIndex],
		       static_cast<double>(PropsByBiomeChunk[BiomeIndex]) / ChunkCount,
		       static_cast<double>(TargetsByBiome[BiomeIndex]) / ChunkCount);
	}

	// 道具明细（位置/种类/群系/缩放/朝向）——「同种子同结果」与截图取景的原始证据。
	// z/ground 是硬校验：道具必须踩在当前地形高度上（差 > 20 cm 就是落位 bug）。
	const USimSubsystem* HeightSim = GetWorld() != nullptr ? GetWorld()->GetSubsystem<USimSubsystem>() : nullptr;
	int32 HeightChecked = 0;
	int32 HeightMismatched = 0;
	float MaxDeltaCm = 0.0f;
	int32 WorstX = 0;
	int32 WorstY = 0;
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		for (const FScenePropRecord& Prop : Chunk.Props)
		{
			float GroundZ = 0.0f;
			if (HeightSim != nullptr && HeightSim->IsRuntimeReady())
			{
				GroundZ = static_cast<float>(HeightSim->GetRuntime().GroundHeightCm(Prop.WorldX, Prop.WorldY));
				const float Delta = FMath::Abs(static_cast<float>(Prop.Transform.GetLocation().Z) - GroundZ);
				++HeightChecked;
				if (Delta > 20.0f)
				{
					++HeightMismatched;
					if (Delta > MaxDeltaCm)
					{
						MaxDeltaCm = Delta;
						WorstX = Prop.WorldX;
						WorstY = Prop.WorldY;
					}
				}
			}
			UE_LOG(LogWorldSceneContent, Display,
			       TEXT("[S10.8] prop kind=%s tile=(%d,%d) biome=%s inWindow=%d z=%.0f ground=%.0f "
			            "scale=%.2f yaw=%.1f"),
			       PropKindName(Prop.Kind), Prop.WorldX, Prop.WorldY,
			       BiomeKeyName(Prop.Biome), IsTileInWindow(Prop.WorldX, Prop.WorldY) ? 1 : 0,
			       static_cast<float>(Prop.Transform.GetLocation().Z), GroundZ,
			       static_cast<float>(Prop.Transform.GetScale3D().X),
			       static_cast<float>(Prop.Transform.Rotator().Yaw));
		}
	}
	UE_LOG(LogWorldSceneContent, Display,
	       TEXT("[S10.8] prop height check: checked=%d mismatched=%d maxDelta=%.0fcm worst=(%d,%d)"),
	       HeightChecked, HeightMismatched, MaxDeltaCm, WorstX, WorstY);

	// 与 S7 的矿脉查询交叉校验：节点位置上的矿种必须与 FOreField 一致。
	const UWorld* World = GetWorld();
	const USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogWorldSceneContent, Display,
		       TEXT("[S10.8] oreField check: unavailable (no USimSubsystem in this world)"));
		return;
	}
	const World::Game::FOreField& OreField = Sim->GetOreField();
	int32 Checked = 0;
	int32 Matched = 0;
	int32 Mismatched = 0;
	int32 ReserveMismatch = 0;
	for (const FSceneChunkContent& Chunk : ChunkCache)
	{
		for (const FSceneNodeRecord& Node : Chunk.Nodes)
		{
			World::WorldGen::OreType FieldType = World::WorldGen::OreType::Magnetite;
			std::int32_t FieldReserve = 0;
			if (!OreField.TryGetOreAt(Node.WorldX, Node.WorldY, FieldType, &FieldReserve))
			{
				++Mismatched;
				continue;
			}
			++Checked;
			if (static_cast<std::uint8_t>(FieldType) == Node.OreType)
			{
				++Matched;
			}
			else
			{
				++Mismatched;
			}
			if (FieldReserve != Node.Reserve)
			{
				++ReserveMismatch; // 被采过：储量会变，不算错
			}
		}
	}
	UE_LOG(LogWorldSceneContent, Display,
	       TEXT("[S10.8] oreField check: nodes=%d checked=%d matched=%d mismatched=%d "
	            "reserveChanged=%d chunks=%d"),
	       GetNodeRecordCount(), Checked, Matched, Mismatched, ReserveMismatch,
	       OreField.GetCachedChunkCount());
}

bool UFactorySceneContentView::GetShotFocus(int32 Mode, FVector& OutFocus, FString& OutDetail) const
{
	const bool bForest = Mode == 0;
	// 道具很稀（每区块 3–6 个 ≈ 1 个 / 800 m²），森林取景以「矿脉节点 + 周围道具」为中心，
	// 沙漠取景以「巨石/水晶成组」为中心；两者都给近距离机位（7–15 m），不然画面全是地形。
	const float DesertRadius = 2000.0f; // 巨石/水晶成组半径 20 m
	const float DesertRadiusSq = DesertRadius * DesertRadius;

	bool bFound = false;
	float BestScore = -1.0f;
	FVector BestLocation = FVector::ZeroVector;
	FString BestDetail;

	if (Mode == 2)
	{
		// S16 平原：找「草丛/松树/遗迹柱」成组最密的一处（开阔草原 + 零星树）。
		static const float PlainsRadii[2] = {1300.0f, 2000.0f};
		for (const float Radius : PlainsRadii)
		{
			const float RadiusSq = Radius * Radius;
			int32 BestPropsNear = -1;
			for (const FSceneChunkContent& Chunk : ChunkCache)
			{
				for (const FScenePropRecord& Prop : Chunk.Props)
				{
					if (!IsPlainsProp(Prop.Kind) || !IsTileInWindow(Prop.WorldX, Prop.WorldY))
					{
						continue;
					}
					const FVector PropLocation = Prop.Transform.GetLocation();
					int32 PropsNear = 0;
					bool bKindSeen[ScenePropKindCount] = {};
					FVector PropsSum = PropLocation;
					FString FirstPropName;
					for (const FSceneChunkContent& OtherChunk : ChunkCache)
					{
						for (const FScenePropRecord& Other : OtherChunk.Props)
						{
							if (!IsPlainsProp(Other.Kind))
							{
								continue;
							}
							if (FVector::DistSquared2D(PropLocation, Other.Transform.GetLocation()) <= RadiusSq)
							{
								++PropsNear;
								if (Other.Kind < ScenePropKindCount)
								{
									bKindSeen[Other.Kind] = true;
								}
								PropsSum += Other.Transform.GetLocation();
								if (FirstPropName.IsEmpty())
								{
									FirstPropName = PropKindName(Other.Kind);
								}
							}
						}
					}
					int32 DistinctKinds = 0;
					for (int32 KindIndex = 0; KindIndex < ScenePropKindCount; ++KindIndex)
					{
						DistinctKinds += bKindSeen[KindIndex] ? 1 : 0;
					}
					const float Score = static_cast<float>(PropsNear) * 100.0f +
					                    static_cast<float>(FMath::Min(DistinctKinds, 3)) * 30.0f;
					if (Score > BestScore)
					{
						BestScore = Score;
						BestLocation = PropsSum / static_cast<float>(PropsNear);
						BestLocation.Z = PropLocation.Z;
						BestDetail = FString::Printf(TEXT("plains prop=%s tile=(%d,%d) propsNear%.0fm=%d kinds=%d"),
						                             PropKindName(Prop.Kind), Prop.WorldX, Prop.WorldY,
						                             Radius / 100.0f, PropsNear, DistinctKinds);
						bFound = true;
					}
					BestPropsNear = FMath::Max(BestPropsNear, PropsNear);
				}
			}
			if (BestPropsNear >= 1)
			{
				break;
			}
		}
	}
	else if (bForest)
	{
		// 森林：找「附近森林道具最多」的矿脉节点（一张图要同时看到树/蕨/蘑菇 + 矿脉节点）。
		// 先按 13 m 找真正的「同框」组合；整个窗口都没有才放宽到 20 m。
		static const float ForestRadii[2] = {1300.0f, 2000.0f};
		for (const float Radius : ForestRadii)
		{
			const float RadiusSq = Radius * Radius;
			int32 BestPropsNear = -1;
			for (const FSceneChunkContent& Chunk : ChunkCache)
			{
				for (const FSceneNodeRecord& Node : Chunk.Nodes)
				{
					if (!Node.bVisible || !IsTileInWindow(Node.WorldX, Node.WorldY))
					{
						continue;
					}
					const FVector NodeLocation = Node.Transform.GetLocation();
					int32 PropsNear = 0;
					bool bKindSeen[ScenePropKindCount] = {};
					FVector PropsSum = FVector::ZeroVector;
					FString FirstPropName;
					for (const FSceneChunkContent& OtherChunk : ChunkCache)
					{
						for (const FScenePropRecord& Prop : OtherChunk.Props)
						{
							if (!IsForestProp(Prop.Kind))
							{
								continue;
							}
							if (FVector::DistSquared2D(NodeLocation, Prop.Transform.GetLocation()) <= RadiusSq)
							{
								++PropsNear;
								if (Prop.Kind < ScenePropKindCount)
								{
									bKindSeen[Prop.Kind] = true;
								}
								PropsSum += Prop.Transform.GetLocation();
								if (FirstPropName.IsEmpty())
								{
									FirstPropName = PropKindName(Prop.Kind);
								}
							}
						}
					}
					int32 DistinctKinds = 0;
					for (int32 KindIndex = 0; KindIndex < ScenePropKindCount; ++KindIndex)
					{
						DistinctKinds += bKindSeen[KindIndex] ? 1 : 0;
					}
					const float Score = static_cast<float>(PropsNear) * 100.0f +
					                    static_cast<float>(FMath::Min(DistinctKinds, 3)) * 30.0f;
					if (Score > BestScore)
					{
						BestScore = Score;
						BestLocation = PropsNear > 0
						                   ? (NodeLocation * 0.45f +
						                      PropsSum / static_cast<float>(PropsNear) * 0.55f)
						                   : NodeLocation;
						BestDetail = FString::Printf(
						    TEXT("forest node=%s tile=(%d,%d) propsNear%.0fm=%d kinds=%d first=%s"),
						    OreKeyName(Node.OreType), Node.WorldX, Node.WorldY, Radius / 100.0f, PropsNear,
						    DistinctKinds, FirstPropName.IsEmpty() ? TEXT("none") : *FirstPropName);
						bFound = true;
					}
					BestPropsNear = FMath::Max(BestPropsNear, PropsNear);
				}
			}
			if (BestPropsNear >= 1)
			{
				break;
			}
		}
	}
	else
	{
		// 沙漠：找「巨石/水晶成组」最密的一个（台地由地形本体呈现）。
		for (const FSceneChunkContent& Chunk : ChunkCache)
		{
			for (const FScenePropRecord& Prop : Chunk.Props)
			{
				if (!IsDesertProp(Prop.Kind) || !IsTileInWindow(Prop.WorldX, Prop.WorldY))
				{
					continue;
				}
				const FVector PropLocation = Prop.Transform.GetLocation();
				int32 PropsNear = 0;
				FVector PropsSum = PropLocation;
				for (const FSceneChunkContent& OtherChunk : ChunkCache)
				{
					for (const FScenePropRecord& Other : OtherChunk.Props)
					{
						if (&Other == &Prop || !IsDesertProp(Other.Kind))
						{
							continue;
						}
						if (FVector::DistSquared2D(PropLocation, Other.Transform.GetLocation()) <= DesertRadiusSq)
						{
							++PropsNear;
							PropsSum += Other.Transform.GetLocation();
						}
					}
				}
				const float Score = static_cast<float>(PropsNear) * 100.0f;
				if (Score > BestScore)
				{
					BestScore = Score;
					BestLocation = PropsSum / static_cast<float>(PropsNear + 1);
					BestDetail = FString::Printf(TEXT("desert prop=%s tile=(%d,%d) propsNear20m=%d"),
					                             PropKindName(Prop.Kind), Prop.WorldX, Prop.WorldY, PropsNear);
					bFound = true;
				}
			}
		}
	}

	if (!bFound)
	{
		OutDetail = TEXT("no matching prop/node in window");
		return false;
	}
	OutFocus = BestLocation + FVector(0.0f, 0.0f, 150.0f);
	OutDetail = BestDetail;
	return true;
}
