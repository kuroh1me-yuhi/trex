// world - S16 群系 POI 表现层实现（9 个手工模板 → HISM；交互/奖励占位）。
#include "FactoryPoiView.h"

#include "FactoryGame/Core/S7/Inventory.h"
#include "FactoryWorldView.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInterface.h"

#include "FactorySim/Core/World/PoiGenerator.h"
#include "FactorySim/Core/World/TerrainGenerator.h"

#include <string>

DEFINE_LOG_CATEGORY_STATIC(LogWorldPoi, Display, All);

namespace
{

constexpr float PoiTileCm = static_cast<float>(World::Game::TileSizeCm);

/** 发现提示距离（8 m，和 S14 的交互距离上限一致）。 */
constexpr float PoiDiscoveryRangeCm = 800.0f;
/** 搜刮距离（6 m，站在可交互零件旁边）。 */
constexpr float PoiLootRangeCm = 600.0f;

/** 零件种类 → 资产路径（下标 = WorldGen::PoiPartKind，12 个）。 */
// turn 46: the client keeps asking for no stones - gate the rock POI parts.
// Z5: 远古遗迹要求地上真的有断柱/拱门，所以默认值从 0 改成 1；`world.poi.rocks 0` 仍可回旧观感。
static TAutoConsoleVariable<int32> CVarPoiRocks(
    TEXT("world.poi.rocks"), 1,
    TEXT("turn 46: 0 = no stone POI parts (Pillar/Boulder/Crate/Turret), 1 = keep them (Z5 default)."),
    ECVF_Cheat);

// Z5: 石构叠加（断柱/拱门/支石）。只加外观石块，不改 PartKind、不改交互。
static TAutoConsoleVariable<int32> CVarZ5Ruins(
    TEXT("world.z5.ruins"), 1,
    TEXT("Z5: 1 = compose ruin fragments around Pillar/Panel/Hull parts, 0 = plain parts."),
    ECVF_Cheat);

const TCHAR* const PartAssetByKind[] = {
    TEXT("/Game/Imported/Free/Kenney/scanner-high/StaticMeshes/SM_Kenney_ScannerHigh.SM_Kenney_ScannerHigh"),
    TEXT("/Game/Art/Machines/SM_Wall.SM_Wall"),
    TEXT("/Game/Art/Nodes/SM_Node_ScrapHeap.SM_Node_ScrapHeap"),
    TEXT("/Game/Art/Nodes/SM_Node_CrystalGeode.SM_Node_CrystalGeode"),
    TEXT("/Game/Art/Props/SM_Prop_RuinedPillar.SM_Prop_RuinedPillar"),
    TEXT("/Game/Art/Nodes/SM_Node_AncientCache.SM_Node_AncientCache"),
    TEXT("/Game/Art/Props/SM_Prop_BoulderCluster.SM_Prop_BoulderCluster"),
    TEXT("/Game/Art/Machines/SM_Chest.SM_Chest"),
    TEXT("/Game/Art/Machines/SM_GunTurret.SM_GunTurret"),
    TEXT("/Game/Art/Machines/SM_PowerPole.SM_PowerPole"),
    TEXT("/Game/Art/Machines/SM_StorageTank.SM_StorageTank"),
    TEXT("/Game/Art/Machines/SM_Generator.SM_Generator"),
};
static_assert(UE_ARRAY_COUNT(PartAssetByKind) == World::WorldGen::PoiPartKindCount,
              "S16: every PoiPartKind needs a mesh asset");

/**
 * E8：POI 零件的**外观替换表**（只换 mesh + 缩放，PartKind / 交互距离 / 掉落内容都不改）。
 *
 *   - Pillar（4）：原来是 /Game/Art/Props/SM_Prop_RuinedPillar —— 用户点名「画面里最刺眼的
 *     白色/灰色石柱，像现代混凝土柱」。现在换成 E5 导入的扫描巨砾（真实岩石扫描件），
 *     按包围盒最长边归一化到 300 cm，再乘模板里的 ScalePercent(120-170%)，
 *     落到 3.6-5.1 m 的「立石」体量 —— 环形柱阵还是环形柱阵，但看起来是风化露岩。
 *   - Boulder（6）：原来是低模 SM_Prop_BoulderCluster（同一批白色低模石头），
 *     换成扫描中砾，180 cm。
 *
 * 资产本体保留，只做「不再引用」（不删资产，符合 E8 的写权限约定）。
 */
struct FE8PartLook
{
	const TCHAR* Path = nullptr;
	float TargetCm = 0.0f;
};

/**
 * W2：**白模清零**（甲方「POI 还有白模」= `crystals_after.png` 左侧那个巨大的白色/木纹结构）。
 *
 * 打法是 E8/W1 的延续，但一次做满：12 个零件位**全部**指向 E5 导入的扫描件，不再有任何
 * `/Game/Art/**` 低模或 Kenney 免费包（Kenney scanner 只有 240 三角 + 一张 colormap，
 * 在扫描岩石旁边就是一块白板）。每人一位，按包围盒最长边归一化到该位的**世界尺寸**，
 * 放置时用 `-Min.Z * scale` 抬到包围盒最低点落地（`GE8PartBottomCm`，E8 已有）。
 *
 * 语义不变：`PartKind` 决定掉落/交互距离/发现提示，这里只换 mesh + 目标尺寸。
 * 资产本体一个都不删，只「不再引用」；`world.w2.legacyparts 1` 可现场回到旧外观做 A/B。
 *
 *   Hull      → boulder_stone_large_02  420 cm  （船体/外壳 = 最大的一块风化露岩）
 *   Panel     → flat_stone_medium_02    320 cm  （壁板 = 扁平石板，天然像「板」）
 *   Scrap     → branch_wood_medium_15   240 cm  （废料 = 断枝/木料堆）
 *   Cache     → tree_root_mixed_small_01 240 cm （地窖口 = 盘根错节的树根）
 *   Crate     → boulder_small_05        100 cm  （箱子 = 一枚及膝的小石）
 *   Turret    → rock_cluster_stone_medium 150 cm （炮座 = 岩簇底座）
 *   PowerPole → boulder_stone_large_02  460 cm  （电杆 = 立起来的巨石，高度比照旧 475 cm）
 *   Tank      → boulder_stone_medium_02 240 cm  （储罐 = 圆鼓巨石）
 *   Generator → flat_stone_large        300 cm  （机座 = 大地台石板）
 *
 * Crystal(3) / Pillar(4) / Boulder(6) 保持 W1/E8 的选择（扫描岩簇 + 青自发光 / 扫描巨砾）。
 */
const FE8PartLook E8PartLookByKind[World::WorldGen::PoiPartKindCount] = {
    /*Hull*/
    {TEXT("/Game/Environment/Props/forest_american_rock_boulder_stone_large_02/"
          "SM_forest_american_rock_boulder_stone_large_02."
          "SM_forest_american_rock_boulder_stone_large_02"),
     420.0f},
    /*Panel*/
    {TEXT("/Game/Environment/Props/forest_american_rock_flat_stone_medium_02/"
          "SM_forest_american_rock_flat_stone_medium_02."
          "SM_forest_american_rock_flat_stone_medium_02"),
     320.0f},
    /*Scrap*/
    {TEXT("/Game/Environment/Props/forest_american_tree_branch_wood_medium_15/"
          "SM_forest_american_tree_branch_wood_medium_15."
          "SM_forest_american_tree_branch_wood_medium_15"),
     240.0f},
    /*Crystal*/
    // W1（用户「满地白色尖刺」）: 这一位以前是 /Game/Art/Nodes/SM_Node_CrystalGeode ——
    // 一个**无贴图的白色低模水晶**，每个 POI 都插一个（80-90 % 缩放 → 1.5-2 m），
    // 在草地上就是一根根白刺。现在换成 E5 导入的**深色扫描岩石簇**（岩脉底座）+
    // 一个压暗的青色自发光材质（MI_CrystalGlow_Cyan，见 ResolvePartMesh），
    // 所以「水晶」这个玩法提示还在（青色在阴影里自己会亮），但画面上不再有白模。
    {TEXT("/Game/Environment/Props/forest_american_rock_cluster_stone_medium/"
          "SM_forest_american_rock_cluster_stone_medium."
          "SM_forest_american_rock_cluster_stone_medium"),
     110.0f},
    /*Pillar*/
    {TEXT("/Game/Environment/Props/forest_american_rock_boulder_stone_large_01/"
          "SM_forest_american_rock_boulder_stone_large_01."
          "SM_forest_american_rock_boulder_stone_large_01"),
     300.0f},
    /*Cache*/
    {TEXT("/Game/Environment/Props/forest_american_tree_root_mixed_small_01/"
          "SM_forest_american_tree_root_mixed_small_01."
          "SM_forest_american_tree_root_mixed_small_01"),
     240.0f},
    /*Boulder*/
    {TEXT("/Game/Environment/Props/forest_american_rock_boulder_stone_medium_02/"
          "SM_forest_american_rock_boulder_stone_medium_02."
          "SM_forest_american_rock_boulder_stone_medium_02"),
     180.0f},
    /*Crate*/
    {TEXT("/Game/Environment/Props/forest_american_rock_boulder_stone_small_05/"
          "SM_forest_american_rock_boulder_stone_small_05."
          "SM_forest_american_rock_boulder_stone_small_05"),
     100.0f},
    /*Turret*/
    {TEXT("/Game/Environment/Props/forest_american_rock_cluster_stone_medium/"
          "SM_forest_american_rock_cluster_stone_medium."
          "SM_forest_american_rock_cluster_stone_medium"),
     150.0f},
    /*PowerPole*/
    {TEXT("/Game/Environment/Props/forest_american_rock_boulder_stone_large_02/"
          "SM_forest_american_rock_boulder_stone_large_02."
          "SM_forest_american_rock_boulder_stone_large_02"),
     460.0f},
    /*Tank*/
    {TEXT("/Game/Environment/Props/forest_american_rock_boulder_stone_medium_02/"
          "SM_forest_american_rock_boulder_stone_medium_02."
          "SM_forest_american_rock_boulder_stone_medium_02"),
     240.0f},
    /*Generator*/
    {TEXT("/Game/Environment/Props/forest_american_rock_flat_stone_large/"
          "SM_forest_american_rock_flat_stone_large."
          "SM_forest_american_rock_flat_stone_large"),
     300.0f},
};

/**
 * W1: 水晶零件的自发光材质（青 = 水晶；紫 = 稀有矿，见 FactorySceneContentView 的同名 MI）。
 * 压暗的底色 + 自发光，让晶体在阴影里也可辨认，同时**没有白模**。
 *
 * W2 **修正**（用户「灰色光面石头」）：这个材质本身就是那颗灰石头的根因。
 * `M_CrystalGlow` 没有任何贴图参数，BaseColor = `GemColor × 0.06`，GemColor=(0.06,0.60,0.68)
 * 时反照率是 (0.004, 0.036, 0.041) —— 反照率≈0、粗糙度取母材质默认的**镜面**物体，
 * 在阴天的亮天空下就是一块**灰色高光团**：既没有岩石纹理，也没有苔藓色。
 * 现在水晶/稀有矿位改用「扫描岩石自己的贴图 + 矿物色」的 MI（见 W2CrystalRockMi*），
 * 自发光档降级为 cvar 开关（`world.w2.crystalglow 1` 才用旧的发光材质）。
 */
const TCHAR* const CrystalGlowCyanMi =
    TEXT("/Game/Environment/Materials/Instances/MI_CrystalGlow_Cyan."
         "MI_CrystalGlow_Cyan");
/** W2: 岩石纹理 + 矿物色（青 / 紫）—— 灰石头的修复版材质。 */
const TCHAR* const W2CrystalRockCyanMi =
    TEXT("/Game/Environment/Materials/Instances/MI_CrystalRock_Cyan."
         "MI_CrystalRock_Cyan");
const TCHAR* const W2CrystalRockVioletMi =
    TEXT("/Game/Environment/Materials/Instances/MI_CrystalRock_Violet."
         "MI_CrystalRock_Violet");

/** W2 取证开关：1 = 12 个零件位回到旧的低模/白模（before 图用），0 = 扫描件（默认）。 */
static TAutoConsoleVariable<int32> CVarW2LegacyParts(
    TEXT("world.w2.legacyparts"), 0,
    TEXT("W2: 1 = the old low-poly / Kenney part meshes (before shot), 0 = scanned props"),
    ECVF_Cheat);
/** W2: 1 = 水晶位用旧的平色自发光材质（灰光面），0 = 岩石纹理 + 矿物色（默认）。 */
static TAutoConsoleVariable<int32> CVarW2CrystalGlow(
    TEXT("world.w2.crystalglow"), 0,
    TEXT("W2: 1 = the old flat GemColor*0.06 glow material on the crystal slot, 0 = textured rock"),
    ECVF_Cheat);

/** 扫描件的归一化系数 / 底部高度（单位网格，cm）：载入时算一次。 */
float GE8PartNormScale[World::WorldGen::PoiPartKindCount] = {};
float GE8PartBottomCm[World::WorldGen::PoiPartKindCount] = {};

FString Utf8ToFString(std::string_view View)
{
	return FString(UTF8_TO_TCHAR(std::string(View).c_str()));
}

const TCHAR* PoiKindName(std::uint8_t Kind)
{
	static const TCHAR* const Keys[] = {TEXT("probe"), TEXT("ruins"), TEXT("camp")};
	return Kind < UE_ARRAY_COUNT(Keys) ? Keys[Kind] : TEXT("unknown");
}

const TCHAR* LootKindName(std::uint8_t Kind)
{
	static const TCHAR* const Keys[] = {TEXT("blueprint"), TEXT("consumable"), TEXT("terminal")};
	return Kind < UE_ARRAY_COUNT(Keys) ? Keys[Kind] : TEXT("unknown");
}

const TCHAR* PoiBiomeKeyName(std::uint8_t Biome)
{
	static const TCHAR* const Keys[] = {TEXT("plains"), TEXT("forest"), TEXT("desert"), TEXT("volcano"),
	                                    TEXT("ocean"), TEXT("alpine"), TEXT("lake")};
	return Biome < UE_ARRAY_COUNT(Keys) ? Keys[Biome] : TEXT("unknown");
}

/** 世界地块 → 世界厘米坐标（地块中心）。 */
FVector TileCenterCm(std::int32_t WorldX, std::int32_t WorldY, std::int32_t HeightCm)
{
	return FVector(static_cast<float>(WorldX) * PoiTileCm + PoiTileCm * 0.5f,
	               static_cast<float>(WorldY) * PoiTileCm + PoiTileCm * 0.5f,
	               static_cast<float>(HeightCm));
}

FVector QuantizeTile(const FVector& Location)
{
	return FVector(FMath::FloorToFloat(Location.X / PoiTileCm), FMath::FloorToFloat(Location.Y / PoiTileCm), 0.0f);
}

} // namespace

UFactoryPoiView::UFactoryPoiView()
{
	PrimaryComponentTick.bCanEverTick = false;

	const int32 PartCount = static_cast<int32>(World::WorldGen::PoiPartKindCount);
	PartBuckets.Reserve(PartCount);
	PartBucketMeshes.Reserve(PartCount);
	PartBucketMeshTried.Reserve(PartCount);
	for (int32 Index = 0; Index < PartCount; ++Index)
	{
		PartBuckets.Add(CreateBucket(*FString::Printf(TEXT("PoiPartBucket_%d"), Index)));
		PartBucketMeshes.Add(nullptr);
		PartBucketMeshTried.Add(false);
	}
}

UHierarchicalInstancedStaticMeshComponent* UFactoryPoiView::CreateBucket(const TCHAR* Name)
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

UStaticMesh* UFactoryPoiView::ResolvePartMesh(int32 PartKind)
{
	if (!PartBucketMeshes.IsValidIndex(PartKind))
	{
		return nullptr;
	}
	if (PartBucketMeshes[PartKind] != nullptr)
	{
		return PartBucketMeshes[PartKind];
	}
	if (PartBucketMeshTried.IsValidIndex(PartKind) && PartBucketMeshTried[PartKind])
	{
		return nullptr;
	}
	PartBucketMeshTried[PartKind] = true;

	if (PartKind < 0 || PartKind >= static_cast<int32>(UE_ARRAY_COUNT(PartAssetByKind)))
	{
		return nullptr;
	}
	const FE8PartLook& Look = E8PartLookByKind[PartKind];
	// W2: 取证开关 —— 1 时整表回到旧的低模/白模（PartAssetByKind），只用于 before 图。
	const bool bLegacyParts = CVarW2LegacyParts.GetValueOnGameThread() != 0;
	const bool bUseScan = Look.Path != nullptr && !bLegacyParts;
	const FString Path = bUseScan ? FString(Look.Path) : FString(PartAssetByKind[PartKind]);
	UStaticMesh* Loaded = LoadObject<UStaticMesh>(nullptr, *Path);
	if (Loaded == nullptr)
	{
		UE_LOG(LogWorldPoi, Warning, TEXT("[S16] poi part mesh missing: %s"), *Path);
		return nullptr;
	}
	if (bUseScan)
	{
		// E8：扫描件的 FBX 原始尺度不可信 —— 按包围盒最长边归一化，并记下底部高度，
		// 放置时用 -Min.Z*scale 抬到地面上（Megascans 的 pivot 是「查出来」的，不是假设的）。
		const FBox Box = Loaded->GetBoundingBox();
		const float Extent = FMath::Max(1.0f, static_cast<float>((Box.Max - Box.Min).GetMax()));
		GE8PartNormScale[PartKind] = Look.TargetCm / Extent;
		GE8PartBottomCm[PartKind] = static_cast<float>(Box.Min.Z);
		UE_LOG(LogWorldPoi, Display,
		       TEXT("[E8] poi part %d -> scanned rock %s (extent=%.1fcm norm=%.4f bottom=%.1fcm)"),
		       PartKind, *Path, Extent, GE8PartNormScale[PartKind], GE8PartBottomCm[PartKind]);
	}
	PartBucketMeshes[PartKind] = Loaded;
	++LoadedPoiMeshes;
	if (PartBuckets.IsValidIndex(PartKind) && PartBuckets[PartKind] != nullptr)
	{
		PartBuckets[PartKind]->SetStaticMesh(Loaded);
		if (PartKind == static_cast<int32>(World::WorldGen::PoiPartKind::Crystal) && bUseScan)
		{
			// W2（用户「灰色光面石头」）：W1 这里是 MI_CrystalGlow_Cyan —— 一个**没有任何
			// 贴图参数**的平色材质（BaseColor = GemColor × 0.06 ≈ 反照率 0.03）。反照率近 0 +
			// 母材质默认粗糙度 = 一块灰色镜面，岩石纹理和苔藓色全被它盖掉，就是用户指的
			// 「灰石头」。现在改挂 **岩石纹理 + 矿物色** 的 MI（父级仍是扫描件自己的 MI，
			// 只把 BaseColor/Normal/ORM/Height 四张图换成同色系矿物扫描的），
			// 旧行为留 `world.w2.crystalglow 1` 做 A/B。
			const bool bLegacyGlow = CVarW2CrystalGlow.GetValueOnGameThread() != 0;
			const TCHAR* WantMi = bLegacyGlow ? CrystalGlowCyanMi : W2CrystalRockCyanMi;
			UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr, WantMi);
			if (Mat == nullptr && !bLegacyGlow)
			{
				// 新 MI 没导入时退回扫描件自带材质（岩石纹理 + 苔藓），**绝不**退回平色发光件。
				Mat = nullptr;
			}
			if (Mat != nullptr)
			{
				PartBuckets[PartKind]->SetMaterial(0, Mat);
			}
		}
	}
	UE_LOG(LogWorldPoi, Display, TEXT("[S16] poi part mesh loaded (%s): %s"),
	       *FString(UTF8_TO_TCHAR(std::string(World::WorldGen::PoiPartKindKey(
	                                  static_cast<World::WorldGen::PoiPartKind>(PartKind)))
	                                 .c_str())),
	       *Path);
	return Loaded;
}

int32 UFactoryPoiView::GetPartInstanceCount(int32 PartKind) const
{
	if (!PartBuckets.IsValidIndex(PartKind) || PartBuckets[PartKind] == nullptr)
	{
		return -1;
	}
	return PartBuckets[PartKind]->GetInstanceCount();
}

void UFactoryPoiView::ClearContent()
{
	ChunkCache.clear();
	PendingChunks.clear();
	for (const TObjectPtr<UHierarchicalInstancedStaticMeshComponent>& Bucket : PartBuckets)
	{
		if (Bucket != nullptr)
		{
			Bucket->ClearInstances();
		}
	}
	WindowSerial = 0;
	WindowSeed = 0;
	WindowCenterTileX = 0;
	WindowCenterTileY = 0;
	WindowTilesPerSide = -1;
}

const FPoiChunkContent* UFactoryPoiView::FindChunkContent(const World::WorldGen::ChunkCoord& Coord) const
{
	for (const FPoiChunkContent& Chunk : ChunkCache)
	{
		if (Chunk.Coord == Coord)
		{
			return &Chunk;
		}
	}
	return nullptr;
}

bool UFactoryPoiView::IsTileInWindow(std::int32_t WorldX, std::int32_t WorldY) const
{
	if (WindowTilesPerSide <= 0)
	{
		return false;
	}
	const int32 Half = WindowTilesPerSide / 2;
	return WorldX >= WindowCenterTileX - Half && WorldX < WindowCenterTileX - Half + WindowTilesPerSide &&
	       WorldY >= WindowCenterTileY - Half && WorldY < WindowCenterTileY - Half + WindowTilesPerSide;
}

namespace
{
/** Z5 远古石构：把「零件」叠成「遗迹」。
 *
 *  不换网格、不换材质、不动 PartKind 与交互：同一个 PartKind 继续进同一个 HISM bucket，
 *  只是按「零件自己的世界变换 + 脚下地形规则 + 世界坐标哈希」再补几块同款石头：
 *    Pillar（断柱）→ 2 段收分柱鼓 + 1 段倒地柱鼓
 *    Panel（石板） → 三石拱门（2 立石 + 1 横石）；邻水只剩倒石
 *    Hull（巨石）  → 2 块支石（megalith 的塞石）
 *  规则只用三种地形量：坡度（中心差分）、海拔（是否潮线附近）、纯哈希随机数。
 *  没有任何坐标常量表：所有位置都由主件变换 + 地形 + 哈希推出来。
 */
struct FZ5RuinParams
{
	float MaxSlopeTan = 0.55f; // 斜坡上叠起来的石头会悬空
	float TideCm = 450.0f;     // 低于此海拔算潮线附近：拱门横石已被水冲掉
};

float Z5HashFrac(std::uint32_t Seed, std::uint32_t Key)
{
	std::uint32_t H = Seed * 2654435761u + Key * 2246822519u;
	H ^= H >> 15;
	H *= 2246822519u;
	H ^= H >> 13;
	H *= 3266489917u;
	H ^= H >> 16;
	return static_cast<float>(H & 0xFFFFFFu) / 16777216.0f;
}

void Z5AppendRuinFragments(const World::Game::FSimRuntime& Runtime, std::vector<FPoiPartRecord>& Parts,
                           int32 KindIndex, const FVector& BaseLocation, float BaseGroundZ, float PartScale,
                           std::uint32_t Seed)
{
	const FZ5RuinParams Rule;
	const auto GroundAt = [&Runtime](float X, float Y)
	{
		return static_cast<float>(Runtime.GroundHeightCm(FMath::FloorToInt(X / PoiTileCm),
		                                                 FMath::FloorToInt(Y / PoiTileCm)));
	};
	const auto Push = [&Parts](int32 Kind, const FVector& Location, const FRotator& Rotation, float Scale)
	{
		FPoiPartRecord Frag;
		Frag.Kind = static_cast<std::uint8_t>(Kind);
		Frag.bInteractable = false;
		Frag.Transform = FTransform(Rotation, Location, FVector(Scale));
		Parts.push_back(Frag);
	};

	const float TargetCm = E8PartLookByKind[KindIndex].TargetCm;
	const float BottomCm = GE8PartBottomCm[KindIndex];
	const float PartSizeCm = TargetCm * PartScale;

	// 规则 1：坡度。陡坡只留主件，不再叠（叠上去的柱子会悬空）。
	const float Span = FMath::Max(400.0f, PartSizeCm * 1.2f);
	const float Dx = GroundAt(BaseLocation.X + Span, BaseLocation.Y) - GroundAt(BaseLocation.X - Span, BaseLocation.Y);
	const float Dy = GroundAt(BaseLocation.X, BaseLocation.Y + Span) - GroundAt(BaseLocation.X, BaseLocation.Y - Span);
	if (FMath::Sqrt(Dx * Dx + Dy * Dy) / (2.0f * Span) > Rule.MaxSlopeTan)
	{
		return;
	}
	// 规则 2：海拔。潮线附近 = 被水冲散，拱门立不住。
	const bool bTide = BaseGroundZ < Rule.TideCm;

	if (KindIndex == static_cast<int32>(World::WorldGen::PoiPartKind::Pillar))
	{
		// 断柱：主件是柱基，往上 2 段收分柱鼓（每段歪 0–7°，像被地震震过），旁边倒 1 段柱鼓。
		float StackTop = BaseGroundZ + TargetCm * PartScale * 0.62f;
		for (int32 Index = 0; Index < 2; ++Index)
		{
			const float Frac = (Index == 0 ? 0.58f : 0.44f) * (0.9f + 0.2f * Z5HashFrac(Seed, 10u + Index));
			const float FragScale = PartScale * Frac;
			const float JX = (Z5HashFrac(Seed, 20u + Index) - 0.5f) * PartSizeCm * 0.16f;
			const float JY = (Z5HashFrac(Seed, 30u + Index) - 0.5f) * PartSizeCm * 0.16f;
			const float Ground = GroundAt(BaseLocation.X + JX, BaseLocation.Y + JY);
			const float Base = FMath::Max(Ground, StackTop);
			const float Tilt = (Z5HashFrac(Seed, 40u + Index) - 0.5f) * 14.0f;
			Push(KindIndex, FVector(BaseLocation.X + JX, BaseLocation.Y + JY, Base - BottomCm * FragScale),
			     FRotator(Tilt, 360.0f * Z5HashFrac(Seed, 50u + Index), 0.0f), FragScale);
			StackTop = Base + TargetCm * FragScale * 0.62f * 0.9f;
		}
		const float FallScale = PartScale * 0.5f;
		const float FallAngle = 6.2831853f * Z5HashFrac(Seed, 60u);
		const float FallDist = PartSizeCm * (0.6f + 0.5f * Z5HashFrac(Seed, 61u));
		const FVector FallPos(BaseLocation.X + FMath::Cos(FallAngle) * FallDist,
		                      BaseLocation.Y + FMath::Sin(FallAngle) * FallDist, 0.0f);
		const float FallGround = GroundAt(FallPos.X, FallPos.Y);
		Push(KindIndex, FVector(FallPos.X, FallPos.Y, FallGround + TargetCm * FallScale * 0.3f),
		     FRotator(80.0f + 12.0f * Z5HashFrac(Seed, 62u), 360.0f * Z5HashFrac(Seed, 63u), 90.0f), FallScale);
	}
	else if (KindIndex == static_cast<int32>(World::WorldGen::PoiPartKind::Panel))
	{
		// 三石拱门：两块立石 + 一块横石（横石长度直接按两柱间距算，不写死尺寸）。
		const float AxisRad = 3.14159265f * Z5HashFrac(Seed, 70u);
		const float AxisDeg = FMath::RadiansToDegrees(AxisRad);
		const float HalfSpan = PartSizeCm * (0.40f + 0.10f * Z5HashFrac(Seed, 71u));
		const float PostScale = PartScale * (0.50f + 0.08f * Z5HashFrac(Seed, 72u));
		float PostTop = 0.0f;
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			const FVector PostPos(BaseLocation.X + FMath::Cos(AxisRad) * HalfSpan * Side,
			                      BaseLocation.Y + FMath::Sin(AxisRad) * HalfSpan * Side, 0.0f);
			const float Ground = GroundAt(PostPos.X, PostPos.Y);
			const float Z = Ground - BottomCm * PostScale;
			Push(KindIndex, FVector(PostPos.X, PostPos.Y, Z), FRotator(-90.0f, AxisDeg, 0.0f), PostScale);
			PostTop = FMath::Max(PostTop, Z + TargetCm * PostScale * 0.62f);
		}
		if (!bTide)
		{
			const float LintelScale = (2.0f * HalfSpan + PartSizeCm * 0.35f) / TargetCm;
			const float Ground = GroundAt(BaseLocation.X, BaseLocation.Y);
			const float Z =
			    FMath::Max(PostTop - TargetCm * LintelScale * 0.12f, Ground + TargetCm * LintelScale * 0.35f) -
			    BottomCm * LintelScale;
			Push(KindIndex, FVector(BaseLocation.X, BaseLocation.Y, Z), FRotator(0.0f, AxisDeg, 0.0f), LintelScale);
		}
	}
	else if (KindIndex == static_cast<int32>(World::WorldGen::PoiPartKind::Hull))
	{
		// 巨石：两块支石压住基座两侧。
		for (int32 Index = 0; Index < 2; ++Index)
		{
			const float Angle = 3.14159265f * (static_cast<float>(Index) + Z5HashFrac(Seed, 80u + Index));
			const float FragScale = PartScale * (0.34f + 0.10f * Z5HashFrac(Seed, 82u + Index));
			const float Dist = PartSizeCm * (0.52f + 0.20f * Z5HashFrac(Seed, 84u + Index));
			const FVector Pos(BaseLocation.X + FMath::Cos(Angle) * Dist,
			                  BaseLocation.Y + FMath::Sin(Angle) * Dist, 0.0f);
			const float Ground = GroundAt(Pos.X, Pos.Y);
			Push(KindIndex, FVector(Pos.X, Pos.Y, Ground - BottomCm * FragScale),
			     FRotator(0.0f, 360.0f * Z5HashFrac(Seed, 86u + Index), 0.0f), FragScale);
		}
	}
}
} // namespace

bool UFactoryPoiView::GenerateChunkContent(const World::Game::FSimRuntime& Runtime,
                                           World::WorldGen::ChunkCoord Coord)
{
	if (FindChunkContent(Coord) != nullptr)
	{
		return false;
	}
	const double StartSeconds = FPlatformTime::Seconds();

	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	const std::uint32_t Seed = Terrain.GetSeed();
	const World::WorldGen::PoiGenerator Generator(Seed);

	World::WorldGen::PoiChunk Generated;
	Generator.GenerateChunk(Terrain, Coord, Generated);

	FPoiChunkContent Content;
	Content.Coord = Coord;
	Content.Pois.reserve(Generated.Pois.size());

	for (const World::WorldGen::Poi& Source : Generated.Pois)
	{
		const World::WorldGen::PoiTemplate& Template = World::WorldGen::PoiTemplateAt(Source.TemplateId);

		FPoiRecord Record;
		Record.WorldX = Source.CenterTileX;
		Record.WorldY = Source.CenterTileY;
		Record.ChunkX = Coord.X;
		Record.ChunkY = Coord.Y;
		Record.HeightCm = Source.HeightCm;
		Record.YawDeg = Source.YawDeg;
		Record.Kind = static_cast<std::uint8_t>(Source.Kind);
		Record.TemplateId = Source.TemplateId;
		Record.Biome = static_cast<std::uint8_t>(Source.Biome);
		Record.LootKind = static_cast<std::uint8_t>(Source.LootKind);
		Record.LootItemId = Source.LootItemId;
		Record.LootCount = Source.LootCount;
		Record.LootText = Utf8ToFString(Template.LootText);
		Record.Center = TileCenterCm(Record.WorldX, Record.WorldY, Record.HeightCm);

		const float YawRad = FMath::DegreesToRadians(static_cast<float>(Source.YawDeg));
		const float CosYaw = FMath::Cos(YawRad);
		const float SinYaw = FMath::Sin(YawRad);
		Record.Parts.reserve(Template.PartCount);
		for (int32 PartIndex = 0; PartIndex < Template.PartCount; ++PartIndex)
		{
			const World::WorldGen::PoiPart& Part = Template.Parts[static_cast<std::size_t>(PartIndex)];
			// turn 46: skip every stone part
			if (CVarPoiRocks.GetValueOnGameThread() == 0)
			{
				const int32 RockKind = static_cast<int32>(Part.Kind);
				if (RockKind == static_cast<int32>(World::WorldGen::PoiPartKind::Pillar) ||
				    RockKind == static_cast<int32>(World::WorldGen::PoiPartKind::Boulder) ||
				    RockKind == static_cast<int32>(World::WorldGen::PoiPartKind::Crate) ||
				    RockKind == static_cast<int32>(World::WorldGen::PoiPartKind::Turret))
				{
					continue;
				}
			}
			// 零件按 POI 朝向绕 Z 旋转；每个零件自己取脚下地形高度（斜坡上也踩地）。
			const float OffsetX = static_cast<float>(Part.OffsetXCm);
			const float OffsetY = static_cast<float>(Part.OffsetYCm);
			const float RotatedX = OffsetX * CosYaw - OffsetY * SinYaw;
			const float RotatedY = OffsetX * SinYaw + OffsetY * CosYaw;
			const FVector Location = Record.Center + FVector(RotatedX, RotatedY, static_cast<float>(Part.OffsetZCm));
			const std::int32_t PartTileX = FMath::FloorToInt(Location.X / PoiTileCm);
			const std::int32_t PartTileY = FMath::FloorToInt(Location.Y / PoiTileCm);
			const float GroundZ = static_cast<float>(Runtime.GroundHeightCm(PartTileX, PartTileY));

			FPoiPartRecord PartRecord;
			PartRecord.Kind = static_cast<std::uint8_t>(Part.Kind);
			PartRecord.bInteractable = Part.bInteractable;
			// E8：被替换成扫描件的零件（Pillar / Boulder）要乘归一化系数，并按底部高度落地，
			// 否则要么是原始 FBX 尺度，要么半截埋在土里。
			float PartScale = static_cast<float>(Part.ScalePercent) / 100.0f;
			float PartLiftCm = 0.0f;
			const int32 PartKindIndex = static_cast<int32>(Part.Kind);
			if (PartKindIndex >= 0 && PartKindIndex < static_cast<int32>(UE_ARRAY_COUNT(GE8PartNormScale)) &&
			    GE8PartNormScale[PartKindIndex] > 0.0f)
			{
				PartScale *= GE8PartNormScale[PartKindIndex];
				PartLiftCm = -GE8PartBottomCm[PartKindIndex] * PartScale;
			}
			PartRecord.Transform = FTransform(
			    FRotator(static_cast<float>(Part.PitchDeg), static_cast<float>(Part.YawDeg) +
			                                                  static_cast<float>(Source.YawDeg),
			             static_cast<float>(Part.RollDeg)),
			    FVector(Location.X, Location.Y,
			            GroundZ + static_cast<float>(Part.OffsetZCm) + PartLiftCm),
			    FVector(PartScale));
			Record.Parts.push_back(PartRecord);

			// Z5：把零件叠成「远古石构」——断柱/拱门/支石。交互件本身不动（仍是原地那个
			// PartRecord），补出来的石块一律 bInteractable=false，只影响外观。
			if (CVarZ5Ruins.GetValueOnGameThread() != 0)
			{
				const std::uint32_t HashSeed = static_cast<std::uint32_t>(Record.WorldX) * 73856093u ^
				                               static_cast<std::uint32_t>(Record.WorldY) * 19349663u ^
				                               static_cast<std::uint32_t>(PartIndex) * 83492791u;
				Z5AppendRuinFragments(Runtime, Record.Parts, PartKindIndex, Location, GroundZ, PartScale,
				                      HashSeed);
			}

			if (Part.bInteractable)
			{
				Record.InteractLocation = FVector(Location.X, Location.Y, GroundZ + 100.0f);
			}
		}
		if (Record.InteractLocation.IsZero())
		{
			Record.InteractLocation = Record.Center + FVector(0.0f, 0.0f, 100.0f);
		}

		Content.Pois.push_back(std::move(Record));
	}

	Content.GenerationMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	TotalGenerationMs += Content.GenerationMs;
	ChunkCache.push_back(std::move(Content));
	if (ChunkCache.size() > 128)
	{
		ChunkCache.erase(ChunkCache.begin());
	}

	const FPoiChunkContent& Stored = ChunkCache.back();
	UE_LOG(LogWorldPoi, Verbose, TEXT("[S16] poi chunk (%d,%d): pois=%d %.2f ms"), Coord.X, Coord.Y,
	       static_cast<int32>(Stored.Pois.size()), Stored.GenerationMs);
	return true;
}

bool UFactoryPoiView::UpdateWindowChunks(int32 CenterTileX, int32 CenterTileY, int32 TilesPerSide)
{
	WindowCenterTileX = CenterTileX;
	WindowCenterTileY = CenterTileY;
	WindowTilesPerSide = FMath::Clamp(TilesPerSide, 0, 512);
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

bool UFactoryPoiView::Refresh(const World::Game::FSimRuntime& Runtime, int32 CenterTileX,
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
		ClearContent();
		WindowSerial = Serial;
		WindowSeed = Seed;
		bWindowChanged = true;
	}
	if (CenterTileX != WindowCenterTileX || CenterTileY != WindowCenterTileY ||
	    FMath::Clamp(TilesPerSide, 0, 512) != WindowTilesPerSide || bWindowChanged)
	{
		UpdateWindowChunks(CenterTileX, CenterTileY, TilesPerSide);
		bWindowChanged = true;
	}
	const bool bImmediateWork = bImmediate && !PendingChunks.empty();
	if (!bWindowChanged && !bImmediateWork)
	{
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
	++Rebuilds;
	LastRefreshMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	PeakRefreshMs = FMath::Max(PeakRefreshMs, LastRefreshMs);
	return true;
}

bool UFactoryPoiView::TickPending(const World::Game::FSimRuntime& Runtime)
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
		return false;
	}
	RebuildBuckets(Runtime);
	++Rebuilds;
	LastRefreshMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	PeakRefreshMs = FMath::Max(PeakRefreshMs, LastRefreshMs);
	return true;
}

void UFactoryPoiView::RebuildBuckets(const World::Game::FSimRuntime& Runtime)
{
	TArray<TArray<FTransform>> PartTransforms;
	PartTransforms.SetNum(PartBuckets.Num());

	const std::uint32_t Seed = Runtime.GetTerrain().GetSeed();
	(void)Seed;
	const World::Sim::SimWorld& World = Runtime.GetWorld();
	int32 Instances = 0;

	for (const FPoiChunkContent& Chunk : ChunkCache)
	{
		for (const FPoiRecord& Poi : Chunk.Pois)
		{
			if (!IsTileInWindow(Poi.WorldX, Poi.WorldY))
			{
				continue;
			}
			for (const FPoiPartRecord& Part : Poi.Parts)
			{
				// 已搜刮的 POI 不再画可交互零件（视觉上「空了」）。
				if (Part.bInteractable && Poi.bLooted)
				{
					continue;
				}
				// 玩家在 POI 上盖了机器/管道：不画穿模的零件（呈现期过滤，不改布局）。
				const std::int32_t PartTileX = FMath::FloorToInt(Part.Transform.GetLocation().X / PoiTileCm);
				const std::int32_t PartTileY = FMath::FloorToInt(Part.Transform.GetLocation().Y / PoiTileCm);
				if (World.FindMachineAt(PartTileX, PartTileY) != nullptr ||
				    World.FindPipeAt(PartTileX, PartTileY) != nullptr)
				{
					continue;
				}
				if (!PartTransforms.IsValidIndex(static_cast<int32>(Part.Kind)))
				{
					continue;
				}
				PartTransforms[static_cast<int32>(Part.Kind)].Add(Part.Transform);
				++Instances;
			}
		}
	}

	for (int32 Index = 0; Index < PartBuckets.Num(); ++Index)
	{
		UHierarchicalInstancedStaticMeshComponent* Bucket = PartBuckets[Index].Get();
		if (Bucket == nullptr)
		{
			continue;
		}
		if (PartTransforms[Index].Num() > 0 && ResolvePartMesh(Index) == nullptr)
		{
			continue;
		}
		Bucket->ClearInstances();
		if (PartTransforms[Index].Num() > 0)
		{
			Bucket->AddInstances(PartTransforms[Index], /*bShouldReturnIndices=*/false, /*bWorldSpace=*/true);
		}
	}
	UE_LOG(LogWorldPoi, Verbose, TEXT("[S16] poi buckets: instances=%d chunks=%d pending=%d"),
	       Instances, static_cast<int32>(ChunkCache.size()), static_cast<int32>(PendingChunks.size()));
}

bool UFactoryPoiView::FindNearestInteractable(const FVector& PlayerLocation, float RangeCm,
                                              FPoiRecord*& OutRecord, std::size_t* OutIndex)
{
	OutRecord = nullptr;
	float BestDistanceSq = RangeCm * RangeCm;
	for (FPoiChunkContent& Chunk : ChunkCache)
	{
		for (std::size_t Index = 0; Index < Chunk.Pois.size(); ++Index)
		{
			FPoiRecord& Poi = Chunk.Pois[Index];
			if (Poi.bLooted)
			{
				continue;
			}
			const float DeltaX = Poi.InteractLocation.X - PlayerLocation.X;
			const float DeltaY = Poi.InteractLocation.Y - PlayerLocation.Y;
			const float DistanceSq = DeltaX * DeltaX + DeltaY * DeltaY;
			if (DistanceSq <= BestDistanceSq)
			{
				BestDistanceSq = DistanceSq;
				OutRecord = &Poi;
				if (OutIndex != nullptr)
				{
					*OutIndex = Index;
				}
			}
		}
	}
	return OutRecord != nullptr;
}

bool UFactoryPoiView::PollDiscovery(const FVector& PlayerLocation, FString& OutPrompt, FString& OutLogLine)
{
	FPoiRecord* Nearest = nullptr;
	if (!FindNearestInteractable(PlayerLocation, PoiDiscoveryRangeCm, Nearest))
	{
		return false;
	}
	if (Nearest->bDiscovered)
	{
		return false;
	}
	Nearest->bDiscovered = true;
	const World::WorldGen::PoiTemplate& Template = World::WorldGen::PoiTemplateAt(Nearest->TemplateId);
	const float DistanceCm =
	    FVector2D::Distance(FVector2D(PlayerLocation.X, PlayerLocation.Y),
	                        FVector2D(Nearest->InteractLocation.X, Nearest->InteractLocation.Y));
	OutPrompt = FString::Printf(TEXT("发现：%s（E 搜寻）"), *Utf8ToFString(Template.DisplayName));
	OutLogLine = FString::Printf(TEXT("[S16] poi discover kind=%s template=%s tile=(%d,%d) dist=%.1fm"),
	                             PoiKindName(Nearest->Kind),
	                             *Utf8ToFString(Template.Key), Nearest->WorldX, Nearest->WorldY,
	                             static_cast<double>(DistanceCm) / 100.0);
	return true;
}

bool UFactoryPoiView::TryLootNearest(const FVector& PlayerLocation, float RangeCm, FString& OutToast,
                                     std::uint16_t& OutItemId, std::int32_t& OutItemCount,
                                     FString& OutLogLine)
{
	FPoiRecord* Nearest = nullptr;
	if (!FindNearestInteractable(PlayerLocation, RangeCm, Nearest))
	{
		OutToast = TEXT("附近没有可搜寻的 POI（6 m 内）");
		return false;
	}
	const World::WorldGen::PoiTemplate& Template = World::WorldGen::PoiTemplateAt(Nearest->TemplateId);
	Nearest->bLooted = true;

	OutItemId = Nearest->LootItemId;
	OutItemCount = static_cast<std::int32_t>(Nearest->LootCount);
	const World::WorldGen::PoiLootKind LootKind =
	    static_cast<World::WorldGen::PoiLootKind>(Nearest->LootKind);
	switch (LootKind)
	{
	case World::WorldGen::PoiLootKind::Blueprint:
		OutToast = FString::Printf(TEXT("已回收「%s」：%s ×%d（占位蓝图）"),
		                           *Utf8ToFString(Template.DisplayName), *Nearest->LootText, OutItemCount);
		break;
	case World::WorldGen::PoiLootKind::Consumable:
		OutToast = FString::Printf(TEXT("搜到消耗品 ×%d（占位）：%s"), OutItemCount, *Nearest->LootText);
		break;
	case World::WorldGen::PoiLootKind::TerminalText:
		OutToast = Nearest->LootText;
		OutItemId = World::Data::InvalidId;
		OutItemCount = 0;
		break;
	}

	RebuildBucketsOwned(); // 可交互零件隐藏
	OutLogLine = FString::Printf(
	    TEXT("[S16] poi loot kind=%s template=%s tile=(%d,%d) lootKind=%s item=%u count=%d looted=%d/%d"),
	    PoiKindName(Nearest->Kind), *Utf8ToFString(Template.Key), Nearest->WorldX, Nearest->WorldY,
	    LootKindName(Nearest->LootKind), static_cast<unsigned>(OutItemId), OutItemCount, GetLootedCount(),
	    GetPoiCount());
	return true;
}

void UFactoryPoiView::RebuildBucketsOwned()
{
	// 搜刮只改「哪些实例要画」，直接重画一次（实例只有几十个，不走整块缓存重建）。
	const UWorld* World = GetWorld();
	const USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	RebuildBuckets(Sim->GetRuntime());
}

bool UFactoryPoiView::FindNearestPoi(const World::Game::FSimRuntime& Runtime,
                                     World::WorldGen::PoiKind Kind, int32 CenterTileX, int32 CenterTileY,
                                     int32 RadiusChunks, World::WorldGen::Poi& OutPoi) const
{
	const World::WorldGen::PoiGenerator Generator(Runtime.GetTerrain().GetSeed());
	const std::int32_t RadiusTiles = FMath::Max(64, RadiusChunks * World::WorldGen::ChunkSizeTiles);
	const std::vector<World::WorldGen::Poi> Pois =
	    Generator.QueryRadius(Runtime.GetTerrain(), CenterTileX, CenterTileY, RadiusTiles);
	bool bFound = false;
	double BestDistanceSq = 1.0e30;
	for (const World::WorldGen::Poi& Candidate : Pois)
	{
		if (Candidate.Kind != Kind)
		{
			continue;
		}
		const double DeltaX = static_cast<double>(Candidate.CenterTileX - CenterTileX);
		const double DeltaY = static_cast<double>(Candidate.CenterTileY - CenterTileY);
		const double DistanceSq = DeltaX * DeltaX + DeltaY * DeltaY;
		if (DistanceSq < BestDistanceSq)
		{
			BestDistanceSq = DistanceSq;
			OutPoi = Candidate;
			bFound = true;
		}
	}
	return bFound;
}

bool UFactoryPoiView::RunAcceptanceTest(const World::Game::FSimRuntime& Runtime, int32 Directions,
                                        float WalkMeters, float EncounterMeters,
                                        FString& OutSummary) const
{
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	const World::WorldGen::PoiGenerator Generator(Terrain.GetSeed());
	const std::int32_t QueryRadiusTiles =
	    FMath::CeilToInt((WalkMeters + EncounterMeters) * 100.0f / static_cast<float>(World::WorldGen::CmPerMeter));
	const std::vector<World::WorldGen::Poi> Pois = Generator.QueryRadius(Terrain, 0, 0, QueryRadiusTiles);

	const int32 Count = FMath::Clamp(Directions, 4, 360);
	const double WalkCm = static_cast<double>(WalkMeters) * 100.0;
	const double EncounterCm = static_cast<double>(EncounterMeters) * 100.0;
	int32 Worst = 1 << 30;
	int32 WorstDirection = -1;
	int32 Total = 0;
	int32 FailedDirections = 0;
	for (int32 Direction = 0; Direction < Count; ++Direction)
	{
		const double Angle = 2.0 * 3.14159265358979323846 * static_cast<double>(Direction) /
		                     static_cast<double>(Count);
		const double EndX = FMath::Cos(Angle) * WalkCm;
		const double EndY = FMath::Sin(Angle) * WalkCm;
		const double LengthSq = EndX * EndX + EndY * EndY;
		int32 Hits = 0;
		for (const World::WorldGen::Poi& Candidate : Pois)
		{
			const double PointX = static_cast<double>(Candidate.CenterTileX) * World::WorldGen::CmPerMeter;
			const double PointY = static_cast<double>(Candidate.CenterTileY) * World::WorldGen::CmPerMeter;
			const double T = (PointX * EndX + PointY * EndY) / LengthSq;
			if (T < 0.0 || T > 1.0)
			{
				continue;
			}
			const double ClosestX = EndX * T;
			const double ClosestY = EndY * T;
			const double Distance = FMath::Sqrt(
			    (PointX - ClosestX) * (PointX - ClosestX) + (PointY - ClosestY) * (PointY - ClosestY));
			if (Distance <= EncounterCm)
			{
				++Hits;
			}
		}
		Total += Hits;
		if (Hits < Worst)
		{
			Worst = Hits;
			WorstDirection = Direction;
		}
		if (Hits < 3)
		{
			++FailedDirections;
		}
	}

	// 额外校验：不在出生点 200 m 内、只在主群系陆地上。
	int SpawnViolations = 0;
	int BiomeViolations = 0;
	for (const World::WorldGen::Poi& Candidate : Pois)
	{
		const double DistanceCm = FMath::Sqrt(FMath::Square(static_cast<double>(Candidate.CenterTileX) * 100.0) +
		                                     FMath::Square(static_cast<double>(Candidate.CenterTileY) * 100.0));
		SpawnViolations += DistanceCm < 20000.0 ? 1 : 0;
		BiomeViolations += (Candidate.Biome == World::WorldGen::Biome::Plains ||
		                    Candidate.Biome == World::WorldGen::Biome::Forest ||
		                    Candidate.Biome == World::WorldGen::Biome::Desert)
		                       ? 0
		                       : 1;
	}

	const bool bPass = FailedDirections == 0 && SpawnViolations == 0 && BiomeViolations == 0;
	OutSummary = FString::Printf(
	    TEXT("[S16] poitest: %s dirs=%d walk=%.0fm encounter=%.0fm worst=%d (dir=%d) avg=%.2f "
	         "pois=%d spawnViolations=%d biomeViolations=%d"),
	    bPass ? TEXT("PASS") : TEXT("FAIL"), Count, WalkMeters, EncounterMeters, Worst, WorstDirection,
	    static_cast<double>(Total) / Count, static_cast<int32>(Pois.size()), SpawnViolations,
	    BiomeViolations);
	return bPass;
}

int32 UFactoryPoiView::GetPoiInstanceCount() const
{
	int32 Count = 0;
	for (const TObjectPtr<UHierarchicalInstancedStaticMeshComponent>& Bucket : PartBuckets)
	{
		if (Bucket != nullptr)
		{
			Count += Bucket->GetInstanceCount();
		}
	}
	return Count;
}

int32 UFactoryPoiView::GetPoiCount() const
{
	int32 Count = 0;
	for (const FPoiChunkContent& Chunk : ChunkCache)
	{
		Count += static_cast<int32>(Chunk.Pois.size());
	}
	return Count;
}

int32 UFactoryPoiView::GetVisiblePoiCount() const
{
	int32 Count = 0;
	for (const FPoiChunkContent& Chunk : ChunkCache)
	{
		for (const FPoiRecord& Poi : Chunk.Pois)
		{
			if (IsTileInWindow(Poi.WorldX, Poi.WorldY))
			{
				++Count;
			}
		}
	}
	return Count;
}

int32 UFactoryPoiView::GetChunkCacheCount() const
{
	return static_cast<int32>(ChunkCache.size());
}

int32 UFactoryPoiView::GetPendingChunkCount() const
{
	return static_cast<int32>(PendingChunks.size());
}

int32 UFactoryPoiView::GetLootedCount() const
{
	int32 Count = 0;
	for (const FPoiChunkContent& Chunk : ChunkCache)
	{
		for (const FPoiRecord& Poi : Chunk.Pois)
		{
			Count += Poi.bLooted ? 1 : 0;
		}
	}
	return Count;
}

std::vector<const FPoiRecord*> UFactoryPoiView::CollectWindowPois() const
{
	std::vector<const FPoiRecord*> Result;
	for (const FPoiChunkContent& Chunk : ChunkCache)
	{
		for (const FPoiRecord& Poi : Chunk.Pois)
		{
			if (IsTileInWindow(Poi.WorldX, Poi.WorldY))
			{
				Result.push_back(&Poi);
			}
		}
	}
	return Result;
}

void UFactoryPoiView::LogSummary() const
{
	int32 BucketCount = 0;
	FString BucketText;
	for (int32 Index = 0; Index < PartBuckets.Num(); ++Index)
	{
		const int32 Instances = PartBuckets[Index] != nullptr ? PartBuckets[Index]->GetInstanceCount() : 0;
		if (Instances > 0)
		{
			++BucketCount;
			BucketText += FString::Printf(TEXT(" %s=%d"),
			                              *FString(UTF8_TO_TCHAR(std::string(World::WorldGen::PoiPartKindKey(
			                                                         static_cast<World::WorldGen::PoiPartKind>(Index)))
			                                                        .c_str())),
			                              Instances);
		}
	}

	int32 KindCounts[3] = {0, 0, 0};
	int32 TemplateCounts[World::WorldGen::PoiTemplateCount] = {};
	int32 BiomeCounts[World::WorldGen::BiomeCount] = {};
	for (const FPoiChunkContent& Chunk : ChunkCache)
	{
		for (const FPoiRecord& Poi : Chunk.Pois)
		{
			KindCounts[FMath::Clamp(static_cast<int32>(Poi.Kind), 0, 2)] += 1;
			if (Poi.TemplateId < World::WorldGen::PoiTemplateCount)
			{
				++TemplateCounts[Poi.TemplateId];
			}
			if (Poi.Biome < World::WorldGen::BiomeCount)
			{
				++BiomeCounts[Poi.Biome];
			}
		}
	}

	UE_LOG(LogWorldPoi, Display,
	       TEXT("[S16] poi summary: window=(%d,%d) side=%d chunks=%d pending=%d cachedPois=%d "
	            "visiblePois=%d instances=%d (buckets=%d)%s looted=%d rebuilds=%d last_ms=%.2f "
	            "peak_ms=%.2f meshes=%d"),
	       WindowCenterTileX, WindowCenterTileY, WindowTilesPerSide, GetChunkCacheCount(),
	       GetPendingChunkCount(), GetPoiCount(), GetVisiblePoiCount(), GetPoiInstanceCount(), BucketCount,
	       *BucketText, GetLootedCount(), Rebuilds, LastRefreshMs, PeakRefreshMs, LoadedPoiMeshes);

	UE_LOG(LogWorldPoi, Display,
	       TEXT("[S16] poi kinds: probe=%d ruins=%d camp=%d | biomes plains=%d forest=%d desert=%d "
	            "volcano=%d ocean=%d alpine=%d lake=%d"),
	       KindCounts[0], KindCounts[1], KindCounts[2], BiomeCounts[0], BiomeCounts[1], BiomeCounts[2],
	       BiomeCounts[3], BiomeCounts[4], BiomeCounts[5], BiomeCounts[6]);

	// 逐模板（9 个手工模板都用上才算「≥9 处」验收）。
	FString TemplateText;
	for (int32 Index = 0; Index < static_cast<int32>(World::WorldGen::PoiTemplateCount); ++Index)
	{
		if (TemplateCounts[Index] > 0)
		{
			TemplateText += FString::Printf(
			    TEXT(" %s=%d"),
			    *FString(UTF8_TO_TCHAR(std::string(World::WorldGen::PoiTemplates[static_cast<std::size_t>(Index)].Key)
			                              .c_str())),
			    TemplateCounts[Index]);
		}
	}
	UE_LOG(LogWorldPoi, Display, TEXT("[S16] poi templates:%s"), *TemplateText);

	// 逐 POI 明细：窗口内的全部 + 最近 5 个（按到窗口中心的地块距离）。
	int32 Printed = 0;
	for (const FPoiChunkContent& Chunk : ChunkCache)
	{
		for (const FPoiRecord& Poi : Chunk.Pois)
		{
			const bool bInWindow = IsTileInWindow(Poi.WorldX, Poi.WorldY);
			if (!bInWindow)
			{
				continue;
			}
			const World::WorldGen::PoiTemplate& Template =
			    World::WorldGen::PoiTemplateAt(Poi.TemplateId);
			UE_LOG(LogWorldPoi, Display,
			       TEXT("[S16] poi %s template=%s tile=(%d,%d) chunk=(%d,%d) biome=%s yaw=%u "
			            "loot=%s item=%u count=%d discovered=%d looted=%d parts=%d"),
			       PoiKindName(Poi.Kind), *Utf8ToFString(Template.Key), Poi.WorldX, Poi.WorldY, Poi.ChunkX,
			       Poi.ChunkY, PoiBiomeKeyName(Poi.Biome), static_cast<unsigned>(Poi.YawDeg),
			       LootKindName(Poi.LootKind), static_cast<unsigned>(Poi.LootItemId), Poi.LootCount,
			       Poi.bDiscovered ? 1 : 0, Poi.bLooted ? 1 : 0,
			       static_cast<int32>(Poi.Parts.size()));
			++Printed;
		}
	}
	UE_LOG(LogWorldPoi, Display, TEXT("[S16] poi in-window=%d printed=%d"), GetVisiblePoiCount(), Printed);
}

// ============================================================================
// 控制台命令（world.poi / world.poitest / world.poiloot）
// ============================================================================
namespace
{

AFactoryWorldView* FindPoiWorldView(UWorld* World)
{
	if (World == nullptr)
	{
		return nullptr;
	}
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

const TCHAR* PoiKindKeyName(std::uint8_t Kind)
{
	static const TCHAR* const Keys[] = {TEXT("probe"), TEXT("ruins"), TEXT("camp")};
	return Kind < UE_ARRAY_COUNT(Keys) ? Keys[Kind] : TEXT("unknown");
}

/** world.poi：窗口/缓存/实例/模板/群系 + 逐 POI 明细。 */
void HandlePoiCommand(const TArray<FString>&, UWorld* World)
{
	AFactoryWorldView* View = FindPoiWorldView(World);
	if (View == nullptr || World == nullptr)
	{
		UE_LOG(LogWorldPoi, Warning, TEXT("[S16] world.poi: no AFactoryWorldView in world"));
		return;
	}
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogWorldPoi, Warning, TEXT("[S16] world.poi: simulation is not ready"));
		return;
	}
	View->RefreshPoi(/*bImmediate=*/true);
	if (UFactoryPoiView* PoiView = View->GetPoiView())
	{
		PoiView->LogSummary();
	}

	// S16：无论玩家站在哪，都按种子扫一块 1.8 km 范围，给「9 模板 / 3 类 / 3 群系」的可回归证据。
	const World::WorldGen::PoiGenerator Generator(Sim->GetRuntime().GetTerrain().GetSeed());
	int32 CenterTileX = 0;
	int32 CenterTileY = 0;
	if (const APlayerController* PC = World->GetFirstPlayerController())
	{
		if (const APawn* Pawn = PC->GetPawn())
		{
			CenterTileX = FMath::FloorToInt(Pawn->GetActorLocation().X / 100.0f);
			CenterTileY = FMath::FloorToInt(Pawn->GetActorLocation().Y / 100.0f);
		}
	}
	const std::vector<World::WorldGen::Poi> Scan =
	    Generator.QueryRadius(Sim->GetRuntime().GetTerrain(), CenterTileX, CenterTileY, 1800);
	int32 KindCounts[3] = {0, 0, 0};
	int32 TemplateCounts[World::WorldGen::PoiTemplateCount] = {};
	int32 BiomeCounts[World::WorldGen::BiomeCount] = {};
	int32 LootCounts[3] = {0, 0, 0};
	double NearestDistance = 1.0e30;
	World::WorldGen::Poi Nearest;
	for (const World::WorldGen::Poi& Candidate : Scan)
	{
		KindCounts[FMath::Clamp(static_cast<int32>(Candidate.Kind), 0, 2)] += 1;
		if (Candidate.TemplateId < World::WorldGen::PoiTemplateCount)
		{
			++TemplateCounts[Candidate.TemplateId];
		}
		if (static_cast<std::size_t>(Candidate.Biome) < World::WorldGen::BiomeCount)
		{
			++BiomeCounts[static_cast<std::size_t>(Candidate.Biome)];
		}
		LootCounts[FMath::Clamp(static_cast<int32>(Candidate.LootKind), 0, 2)] += 1;
		const double Distance = FVector2D::Distance(
		    FVector2D(static_cast<float>(Candidate.CenterTileX), static_cast<float>(Candidate.CenterTileY)),
		    FVector2D(static_cast<float>(CenterTileX), static_cast<float>(CenterTileY)));
		if (Distance < NearestDistance)
		{
			NearestDistance = Distance;
			Nearest = Candidate;
		}
	}
	UE_LOG(LogWorldPoi, Display,
	       TEXT("[S16] poi scan (1.8km around tile (%d,%d)): total=%d probe=%d ruins=%d camp=%d | "
	            "biomes plains=%d forest=%d desert=%d volcano=%d ocean=%d alpine=%d lake=%d | loot blueprint=%d "
	            "consumable=%d terminal=%d | nearest=%s template=%s tile=(%d,%d) dist=%.1fm"),
	       CenterTileX, CenterTileY, static_cast<int32>(Scan.size()), KindCounts[0], KindCounts[1],
	       KindCounts[2], BiomeCounts[0], BiomeCounts[1], BiomeCounts[2], BiomeCounts[3], BiomeCounts[4],
	       BiomeCounts[5], BiomeCounts[6], LootCounts[0], LootCounts[1], LootCounts[2],
	       PoiKindName(static_cast<std::uint8_t>(Nearest.Kind)),
	       *FString(UTF8_TO_TCHAR(
	           std::string(World::WorldGen::PoiTemplateAt(Nearest.TemplateId).Key).c_str())),
	       Nearest.CenterTileX, Nearest.CenterTileY, NearestDistance);
	FString TemplateList;
	for (int32 Index = 0; Index < static_cast<int32>(World::WorldGen::PoiTemplateCount); ++Index)
	{
		TemplateList += FString::Printf(
		    TEXT(" %s=%d"),
		    *FString(UTF8_TO_TCHAR(
		        std::string(World::WorldGen::PoiTemplates[static_cast<std::size_t>(Index)].Key).c_str())),
		    TemplateCounts[Index]);
	}
	UE_LOG(LogWorldPoi, Display, TEXT("[S16] poi scan templates:%s"), *TemplateList);

	// S16 矿种梯度证据：每 4 区块取样，统计「群系 × 矿种」的矿脉数（只读 S2 生成，不落盘）。
	{
		const World::WorldGen::OreGenerator OreGenerator(Sim->GetRuntime().GetTerrain().GetSeed());
		int32 OreGrid[World::WorldGen::BiomeCount][World::WorldGen::OreTypeCount] = {};
		int32 OreTotal[World::WorldGen::BiomeCount] = {0, 0, 0, 0, 0};
		int32 SampledChunks = 0;
		for (int32 ChunkY = -12; ChunkY <= 12; ChunkY += 4)
		{
			for (int32 ChunkX = -12; ChunkX <= 12; ChunkX += 4)
			{
				const World::WorldGen::ChunkTerrain TerrainChunk =
				    Sim->GetRuntime().GetTerrain().GenerateChunk(
				        World::WorldGen::ChunkCoord{ChunkX, ChunkY});
				const World::WorldGen::ChunkOres Ores = OreGenerator.GenerateChunk(TerrainChunk);
				for (const World::WorldGen::OreVein& Vein : Ores.Veins)
				{
					const std::size_t BiomeIndex = World::WorldGen::BiomeIndex(Vein.CenterBiome);
					if (BiomeIndex < World::WorldGen::BiomeCount)
					{
						++OreGrid[BiomeIndex][static_cast<std::size_t>(Vein.Type)];
						++OreTotal[BiomeIndex];
					}
				}
				++SampledChunks;
			}
		}
		for (int32 BiomeIndex = 0; BiomeIndex < static_cast<int32>(World::WorldGen::BiomeCount); ++BiomeIndex)
		{
			UE_LOG(LogWorldPoi, Display,
			       TEXT("[S16] ore gradient (%d chunks): %s veins=%d iron=%d copper=%d coal=%d stone=%d "
			            "oil=%d rare=%d"),
			       SampledChunks, PoiBiomeKeyName(static_cast<std::uint8_t>(BiomeIndex)),
			       OreTotal[BiomeIndex], OreGrid[BiomeIndex][0], OreGrid[BiomeIndex][1],
			       OreGrid[BiomeIndex][2], OreGrid[BiomeIndex][3], OreGrid[BiomeIndex][4],
			       OreGrid[BiomeIndex][5]);
		}
	}
}

/**
 * world.poitest [Directions=32] [WalkMeters=2000] [EncounterMeters=200]
 * 2 km 任意方向验收（用核心 PoiGenerator，不受当前窗口限制）。
 */
void HandlePoiTest(const TArray<FString>& Args, UWorld* World)
{
	AFactoryWorldView* View = FindPoiWorldView(World);
	if (View == nullptr || World == nullptr)
	{
		UE_LOG(LogWorldPoi, Warning, TEXT("[S16] world.poitest: no AFactoryWorldView in world"));
		return;
	}
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogWorldPoi, Warning, TEXT("[S16] world.poitest: simulation is not ready"));
		return;
	}
	const int32 Directions = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 32;
	const float WalkMeters = Args.Num() > 1 ? FCString::Atof(*Args[1]) : 2000.0f;
	const float EncounterMeters = Args.Num() > 2 ? FCString::Atof(*Args[2]) : 200.0f;

	UFactoryPoiView* PoiView = View->GetPoiView();
	FString Summary;
	const bool bPass = PoiView != nullptr &&
	                   PoiView->RunAcceptanceTest(Sim->GetRuntime(), Directions, WalkMeters,
	                                              EncounterMeters, Summary);
	UE_LOG(LogWorldPoi, Display, TEXT("%s"), *Summary);
	UE_LOG(LogWorldPoi, Display, TEXT("[S16] poitest: RESULT %s"), bPass ? TEXT("PASS") : TEXT("FAIL"));
}

/**
 * world.poiloot <probe|ruins|camp|nearest> [RadiusChunks=20]
 * 把玩家传送到最近一个指定类别的 POI 旁边（2 m），刷新窗口后按 E 的逻辑搜刮。
 */
void HandlePoiLoot(const TArray<FString>& Args, UWorld* World)
{
	AFactoryWorldView* View = FindPoiWorldView(World);
	if (View == nullptr || World == nullptr)
	{
		UE_LOG(LogWorldPoi, Warning, TEXT("[S16] world.poiloot: no AFactoryWorldView in world"));
		return;
	}
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogWorldPoi, Warning, TEXT("[S16] world.poiloot: simulation is not ready"));
		return;
	}
	UFactoryPoiView* PoiView = View->GetPoiView();
	if (PoiView == nullptr)
	{
		UE_LOG(LogWorldPoi, Warning, TEXT("[S16] world.poiloot: no POI view"));
		return;
	}

	FString KindArg = Args.Num() > 0 ? Args[0].ToLower() : TEXT("nearest");
	World::WorldGen::PoiKind Kind = World::WorldGen::PoiKind::CrashedProbe;
	bool bAnyKind = KindArg == TEXT("nearest");
	if (KindArg == TEXT("probe") || KindArg == TEXT("crashedprobe"))
	{
		Kind = World::WorldGen::PoiKind::CrashedProbe;
	}
	else if (KindArg == TEXT("ruins"))
	{
		Kind = World::WorldGen::PoiKind::Ruins;
	}
	else if (KindArg == TEXT("camp"))
	{
		Kind = World::WorldGen::PoiKind::FactionCamp;
	}
	const int32 RadiusChunks = Args.Num() > 1 ? FMath::Max(4, FCString::Atoi(*Args[1])) : 20;

	World::WorldGen::Poi Target;
	const int32 PlayerTileX = FMath::FloorToInt(
	    World->GetFirstPlayerController() != nullptr && World->GetFirstPlayerController()->GetPawn() != nullptr
	        ? World->GetFirstPlayerController()->GetPawn()->GetActorLocation().X / 100.0f
	        : 0.0f);
	const int32 PlayerTileY = FMath::FloorToInt(
	    World->GetFirstPlayerController() != nullptr && World->GetFirstPlayerController()->GetPawn() != nullptr
	        ? World->GetFirstPlayerController()->GetPawn()->GetActorLocation().Y / 100.0f
	        : 0.0f);
	if (bAnyKind)
	{
		// nearest：在 3 个类别里各找一个，再取最近的（任何一个可搜刮的都行）。
		bool bFound = false;
		double BestDistance = 1.0e30;
		for (std::uint8_t KindIndex = 0; KindIndex < 3; ++KindIndex)
		{
			World::WorldGen::Poi Candidate;
			if (PoiView->FindNearestPoi(Sim->GetRuntime(),
			                            static_cast<World::WorldGen::PoiKind>(KindIndex), PlayerTileX,
			                            PlayerTileY, RadiusChunks, Candidate))
			{
				const double Distance = FVector2D::Distance(
				    FVector2D(static_cast<float>(Candidate.CenterTileX), static_cast<float>(Candidate.CenterTileY)),
				    FVector2D(static_cast<float>(PlayerTileX), static_cast<float>(PlayerTileY)));
				if (Distance < BestDistance)
				{
					BestDistance = Distance;
					Target = Candidate;
					bFound = true;
				}
			}
		}
		if (!bFound)
		{
			UE_LOG(LogWorldPoi, Warning, TEXT("[S16] world.poiloot: no POI within %d chunks"), RadiusChunks);
			return;
		}
	}
	else if (!PoiView->FindNearestPoi(Sim->GetRuntime(), Kind, PlayerTileX, PlayerTileY, RadiusChunks,
	                                  Target))
	{
		UE_LOG(LogWorldPoi, Warning, TEXT("[S16] world.poiloot: no %s within %d chunks"), *KindArg,
		       RadiusChunks);
		return;
	}

	// 玩家站到可交互零件的 2 m 外，窗口切过去并立即生成。
	const World::WorldGen::PoiTemplate& Template = World::WorldGen::PoiTemplateAt(Target.TemplateId);
	float InteractX = static_cast<float>(Target.CenterTileX) * 100.0f + 50.0f;
	float InteractY = static_cast<float>(Target.CenterTileY) * 100.0f + 50.0f;
	for (int32 PartIndex = 0; PartIndex < Template.PartCount; ++PartIndex)
	{
		const World::WorldGen::PoiPart& Part = Template.Parts[static_cast<std::size_t>(PartIndex)];
		if (Part.bInteractable)
		{
			const float YawRad = FMath::DegreesToRadians(static_cast<float>(Target.YawDeg));
			InteractX += static_cast<float>(Part.OffsetXCm) * FMath::Cos(YawRad) -
			             static_cast<float>(Part.OffsetYCm) * FMath::Sin(YawRad);
			InteractY += static_cast<float>(Part.OffsetXCm) * FMath::Sin(YawRad) +
			             static_cast<float>(Part.OffsetYCm) * FMath::Cos(YawRad);
			break;
		}
	}
	const float GroundZ = Sim->GetRuntime().GroundHeightCm(
	    FMath::FloorToInt(InteractX / 100.0f), FMath::FloorToInt(InteractY / 100.0f));
	const FVector PlayerLocation(InteractX + 200.0f, InteractY, static_cast<float>(GroundZ) + 120.0f);
	if (APlayerController* PC = World->GetFirstPlayerController())
	{
		if (APawn* Pawn = PC->GetPawn())
		{
			Pawn->SetActorLocation(PlayerLocation, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
			PC->SetControlRotation((FVector(InteractX, InteractY, static_cast<float>(GroundZ) + 100.0f) -
			                        PlayerLocation)
			                           .Rotation());
		}
	}

	View->SetTerrainCenter(Target.CenterTileX, Target.CenterTileY);
	View->RefreshPoi(/*bImmediate=*/true);
	FString Toast;
	FString LogLine;
	std::uint16_t ItemId = World::Data::InvalidId;
	std::int32_t ItemCount = 0;
	const bool bLooted = View->TryLootNearestPoi(PlayerLocation, Toast, ItemId, ItemCount, LogLine);
	UE_LOG(LogWorldPoi, Display, TEXT("%s"), *LogLine);
	if (bLooted)
	{
		UE_LOG(LogWorldPoi, Display, TEXT("[S16] poiloot: kind=%s template=%s tile=(%d,%d) toast=%s"),
		       PoiKindKeyName(static_cast<std::uint8_t>(Target.Kind)), *FString(UTF8_TO_TCHAR(std::string(
		                                                                             Template.Key)
		                                                                                .c_str())),
		       Target.CenterTileX, Target.CenterTileY, *Toast);
	}
	else
	{
		UE_LOG(LogWorldPoi, Warning, TEXT("[S16] poiloot: failed (%s)"), *Toast);
	}
}

/**
 * W2：**零件位 → 资产** 对照表的运行期取证（报告 §1 的表格就是这份日志）。
 *
 * 对 12 个 `PoiPartKind` 逐个强制解析（不看窗口缓存），打印：零件名 / 资产路径 / 三角数 /
 * 世界尺寸 / 归一化系数 / 底部偏移 / 材质 / 是否贴图（`BaseColor` 等参数非空）。
 * 同时统计当前窗口里每个零件位的实例数，所以「换了资产但没有实例」也会被看见。
 */
void HandleW2PoiParts(const TArray<FString>&, UWorld* World)
{
	UFactoryPoiView* View = nullptr;
	if (World != nullptr)
	{
		for (TActorIterator<AActor> It(World); View == nullptr && It; ++It)
		{
			View = It->FindComponentByClass<UFactoryPoiView>();
		}
	}
	UE_LOG(LogWorldPoi, Display,
	       TEXT("[W2POIPARTS] === poi part -> asset table (legacyparts=%d crystalglow=%d) ==="),
	       CVarW2LegacyParts.GetValueOnGameThread(), CVarW2CrystalGlow.GetValueOnGameThread());
	for (int32 Kind = 0; Kind < static_cast<int32>(World::WorldGen::PoiPartKindCount); ++Kind)
	{
		const FE8PartLook& Look = E8PartLookByKind[Kind];
		const bool bLegacy = CVarW2LegacyParts.GetValueOnGameThread() != 0;
		const TCHAR* Path = (Look.Path != nullptr && !bLegacy) ? Look.Path : PartAssetByKind[Kind];
		UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, Path);
		FString MeshName(TEXT("MISSING"));
		int32 Tris = -1;
		FVector Size(0.0f);
		FString MatName(TEXT("NONE"));
		int32 TexParams = 0;
		if (Mesh != nullptr)
		{
			MeshName = Mesh->GetName();
			Tris = static_cast<int32>(Mesh->GetNumTriangles(0));
			const FBox Box = Mesh->GetBoundingBox();
			Size = Box.Max - Box.Min;
			if (Mesh->GetStaticMaterials().Num() > 0)
			{
				if (UMaterialInterface* Mat = Mesh->GetMaterial(0))
				{
					MatName = Mat->GetName();
					// 贴图参数计数 = 「不是白模」的硬证据（M_Prop_Master 一系有 4 张）。
					TArray<FMaterialParameterInfo> Infos;
					TArray<FGuid> Ids;
					Mat->GetAllTextureParameterInfo(Infos, Ids);
					for (const FMaterialParameterInfo& Info : Infos)
					{
						UTexture* Tex = nullptr;
						if (Mat->GetTextureParameterValue(Info, Tex, false) && Tex != nullptr)
						{
							++TexParams;
						}
					}
				}
			}
		}
		const int32 Instances =
		    (View != nullptr && View->GetPartInstanceCount(Kind) >= 0) ? View->GetPartInstanceCount(Kind) : -1;
		UE_LOG(LogWorldPoi, Display,
		       TEXT("[W2POIPARTS] %2d %-16s -> %-52s tris=%-6d size=(%.0f,%.0f,%.0f)cm norm=%.4f "
		            "bottom=%.1fcm mat=%s texParams=%d instances=%d"),
		       Kind, UTF8_TO_TCHAR(std::string(World::WorldGen::PoiPartKindKey(
		                                        static_cast<World::WorldGen::PoiPartKind>(Kind)))
		                               .c_str()),
		       *MeshName, Tris, Size.X, Size.Y, Size.Z, GE8PartNormScale[Kind],
		       GE8PartBottomCm[Kind], *MatName, TexParams, Instances);
	}
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GW2PoiPartsCommand(
    TEXT("world.w2.poiparts"),
    TEXT("W2: log the 12 POI part slots (kind -> asset, tris, size, material, texture params)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleW2PoiParts));

static FAutoConsoleCommandWithWorldAndArgs GPoiCommand(
    TEXT("world.poi"),
    TEXT("S16: print POI window/cache/instances, the 9 hand-made templates, biomes and per-POI detail."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandlePoiCommand));

static FAutoConsoleCommandWithWorldAndArgs GPoiTestCommand(
    TEXT("world.poitest"),
    TEXT("S16: acceptance test - walking 2 km in any of N directions must meet >=3 POIs. "
         "Usage: world.poitest [Directions=32] [WalkMeters=2000] [EncounterMeters=200]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandlePoiTest));

static FAutoConsoleCommandWithWorldAndArgs GPoiLootCommand(
    TEXT("world.poiloot"),
    TEXT("S16: teleport to the nearest POI of a kind and loot it (placeholder rewards). "
         "Usage: world.poiloot <probe|ruins|camp|nearest> [RadiusChunks=20]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandlePoiLoot));
