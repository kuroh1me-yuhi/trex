// world - C2：放置压平 + 植被摧毁 + 地形网格脏块重建（UE 侧编排）。
// 契约见 FactoryTerrainBuildOps.h。
#include "FactoryTerrainBuildOps.h"

#include <algorithm>
#include <array>

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

#include "FactoryGhostPreview.h"
#include "FactoryPlayerController.h"
#include "FactoryTerrainMesh.h"
#include "FactoryVegetationScatter.h"
#include "FactoryWorldView.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldC2, Display, All);

namespace FactoryC2
{

namespace
{

/** 足迹外过渡圈的混合系数：外圈 = lerp(原高度, 目标, RampLerp)。 */
constexpr float RampLerp = 0.5f;

/** 放置摧毁/压平的截图输出目录（与 W4 的 build/w4 同一约定）。 */
const TCHAR* const C2ShotDir = TEXT("build/c2");

AFactoryWorldView* FindWorldView(UWorld* World)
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

AFactoryVegetationScatter* FindScatter(UWorld* World)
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

/** 5 个采样点的中位数（斜坡上取平均会把机器埋进坡里）。 */
int32 Median5(int32 A, int32 B, int32 C, int32 D, int32 E)
{
	int32 Values[5] = {A, B, C, D, E};
	std::sort(Values, Values + 5);
	return Values[2];
}

/** 地块坐标 → 该地块中心（cm）。 */
FORCEINLINE float TileCenterCm(int32 Tile)
{
	return static_cast<float>(Tile) * static_cast<float>(World::Game::TileSizeCm) +
	       static_cast<float>(World::Game::TileSizeCm) * 0.5f;
}

/** 压平几何（纯地形数学，不碰网格/植被）——放置与确定性自检共用同一条路径。 */
struct FFlattenMath
{
	int32 TargetCm = 0;
	int32 Changed = 0;
	int32 Rejected = 0;
	int32 RampChanged = 0;
	int32 FootprintTiles = 0;
};

FFlattenMath ComputeFlatten(World::WorldGen::TerrainGenerator& Terrain, int32 X0, int32 Y0, int32 X1,
                            int32 Y1)
{
	using World::WorldGen::TerrainEditStore;

	FFlattenMath Result;
	if (X1 < X0)
	{
		std::swap(X0, X1);
	}
	if (Y1 < Y0)
	{
		std::swap(Y0, Y1);
	}
	TerrainEditStore& Store = Terrain.GetMutableTerrainEdits();

	// 1) 目标高度 = 四角 + 中心的中位数。
	const int32 CenterX = (X0 + X1) / 2;
	const int32 CenterY = (Y0 + Y1) / 2;
	const int32 H00 = static_cast<int32>(Terrain.SampleHeightCm(X0, Y0));
	const int32 H10 = static_cast<int32>(Terrain.SampleHeightCm(X1, Y0));
	const int32 H01 = static_cast<int32>(Terrain.SampleHeightCm(X0, Y1));
	const int32 H11 = static_cast<int32>(Terrain.SampleHeightCm(X1, Y1));
	const int32 HC = static_cast<int32>(Terrain.SampleHeightCm(CenterX, CenterY));
	Result.TargetCm = Median5(H00, H10, H01, H11, HC);

	// 2) 外圈过渡：先把原高度采下来（压平之后这块地就是目标高度了，采不到原值）。
	struct FRingTile
	{
		int32 X;
		int32 Y;
		int32 OriginalCm;
	};
	TArray<FRingTile> Ring;
	Ring.Reserve(2 * (X1 - X0 + Y1 - Y0) + 8);
	for (int32 Y = Y0 - 1; Y <= Y1 + 1; ++Y)
	{
		for (int32 X = X0 - 1; X <= X1 + 1; ++X)
		{
			const bool bInside = X >= X0 && X <= X1 && Y >= Y0 && Y <= Y1;
			if (bInside)
			{
				continue;
			}
			Ring.Add(FRingTile{X, Y, static_cast<int32>(Terrain.SampleHeightCm(X, Y))});
		}
	}

	// 3) 足迹压平。
	Result.FootprintTiles = (X1 - X0 + 1) * (Y1 - Y0 + 1);
	std::int32_t Changed = 0;
	std::int32_t Rejected = 0;
	Store.FlattenRect(X0, Y0, X1, Y1, static_cast<std::int16_t>(Result.TargetCm), &Changed,
	                  &Rejected);
	Result.Changed = Changed;
	Result.Rejected = Rejected;

	// 4) 外圈 = lerp(原高度, 目标, 0.5)：把断崖摊成一半高度的斜坡。
	for (const FRingTile& Tile : Ring)
	{
		const int32 Blended = FMath::RoundToInt(
		    FMath::Lerp(static_cast<float>(Tile.OriginalCm), static_cast<float>(Result.TargetCm),
		                RampLerp));
		if (Blended == Tile.OriginalCm)
		{
			continue; // 平地上外圈本来就是目标高度，不必写覆盖
		}
		if (Store.SetTileHeight(Tile.X, Tile.Y, static_cast<std::int16_t>(Blended)))
		{
			++Result.RampChanged;
		}
	}
	return Result;
}

/** 树 HISM 的 LOD0 三角形总数（= 静态网格三角形 × 实例数），报告用。
 *  走 LogStats 里同一套计算（LayerTriangles），不另写一份三角形估算，避免两处数字打架。 */
void CountTreeTriangles(AFactoryVegetationScatter* Scatter, int32& OutInstances, int32& OutTriangles)
{
	OutInstances = -1;
	OutTriangles = -1;
	if (Scatter == nullptr)
	{
		return;
	}
	Scatter->LogStats(TEXT("c2"));
	const int32 TreeLayer = static_cast<int32>(EVegLayer::Trees);
	OutInstances = Scatter->LayerCounts[TreeLayer];
	OutTriangles = Scatter->LayerTriangles[TreeLayer];
}

void C2Shot(const TCHAR* Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / C2ShotDir), true);
	const FString Path = FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / C2ShotDir / (FString(Name) + TEXT(".png")));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldC2, Display, TEXT("[C2SHOT] %s -> %s"), Name, *Path);
}

/** 把玩家 pawn 摆到指定位置/朝向（沿用 E2b/W4 的姿势约定：飞行、无重力）。 */
void StagePlayer(UWorld* World, const FVector& Location, const FRotator& Rotation)
{
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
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
		// 验收图：相机就挂在这个 pawn 上，pawn 本体在画面下方/正下方，它的阴影会盖住目标
		// 地面（实测是一大块深色多边形）。截图期间把 pawn 藏起来（阴影一起消失）。
		Pawn->SetActorHiddenInGame(true);
	}
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
	{
		FactoryPC->CloseMenu();
		FactoryPC->SyncInputMode();
		// 验收图里不要幽灵方块（它悬在目标点上，会在压平前后两张图里都糊一块深色）。
		if (AFactoryGhostPreview* Ghost = FactoryPC->GetGhostPreview())
		{
			Ghost->HideGhost();
		}
	}
	if (PC != nullptr)
	{
		PC->SetControlRotation(Rotation);
	}
}

/**
 * 在玩家周围找一块「明显斜坡 + 有植被」的点：5×5 地块高差越大、森林/草原权重越高越优先。
 * 只按高差挑会落在光秃的岩坡上（验收图里没有草/树可摧毁），所以把植被权重折进评分。
 * 返回中心地块与高差（cm）。
 */
bool FindSlopeTile(const World::WorldGen::TerrainGenerator& Terrain, int32 CenterTileX,
                   int32 CenterTileY, int32 RadiusTiles, int32& OutX, int32& OutY, int32& OutRelief)
{
	int32 BestScore = MIN_int32;
	int32 BestRelief = 0;
	int32 BestX = CenterTileX;
	int32 BestY = CenterTileY;
	for (int32 Y = CenterTileY - RadiusTiles; Y <= CenterTileY + RadiusTiles; Y += 3)
	{
		for (int32 X = CenterTileX - RadiusTiles; X <= CenterTileX + RadiusTiles; X += 3)
		{
			int32 MinH = MAX_int32;
			int32 MaxH = MIN_int32;
			for (int32 Dy = -2; Dy <= 2; ++Dy)
			{
				for (int32 Dx = -2; Dx <= 2; ++Dx)
				{
					const int32 H = static_cast<int32>(Terrain.SampleHeightCm(X + Dx, Y + Dy));
					MinH = FMath::Min(MinH, H);
					MaxH = FMath::Max(MaxH, H);
				}
			}
			const int32 Relief = MaxH - MinH;
			if (Relief < 120)
			{
				continue; // 太平了，压平看不出效果
			}
			// 0..255 的群系权重：森林(1) 全额、草原(0) 一半、高山(5) 三成。
			const World::WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(X, Y);
			const int32 VegScore = (static_cast<int32>(Weights.Value[1]) +
			                        static_cast<int32>(Weights.Value[0]) / 2 +
			                        static_cast<int32>(Weights.Value[5]) / 3);
			// 1 m 高差 ≈ 3 点群系权重（255 点）：2.3 m 的裸坡 690 分，2 m 的密林 960 分。
			const int32 Score = Relief * 3 + VegScore;
			if (Score > BestScore)
			{
				BestScore = Score;
				BestRelief = Relief;
				BestX = X;
				BestY = Y;
			}
		}
	}
	OutX = BestX;
	OutY = BestY;
	OutRelief = BestRelief;
	return BestRelief > 0;
}

/**
 * C2 验收选点：在相机附近找一棵「站在斜坡上」的树，返回树的世界坐标与周围高差。
 * 把机器放在树的树干格上，压平 + 摧毁就会同时出现在同一张图里（树被砍掉、地面变平）。
 * 同时统计树脚 3 m 内的扫描道具数（石头一起出现最好）。
 */
bool FindTreeSpotNear(UWorld* World, const World::WorldGen::TerrainGenerator& Terrain,
                      const World::Game::FBuildSystem* Builder,
                      const World::Game::FBuildDef* Def, const FVector& Camera, float MaxDistCm,
                      FVector& OutTree, int32& OutX, int32& OutY, int32& OutRelief,
                      int32& OutPropsNear)
{
	AFactoryVegetationScatter* Scatter = FindScatter(World);
	if (Scatter == nullptr || Builder == nullptr || Def == nullptr)
	{
		return false;
	}
	const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
	    Scatter->GetBuckets();
	int32 BestScore = MIN_int32;
	FVector BestTree = FVector::ZeroVector;
	int32 BestRelief = 0;
	int32 BestProps = 0;
	for (int32 BucketIndex = 0; BucketIndex < Buckets.Num(); ++BucketIndex)
	{
		UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[BucketIndex];
		if (Bucket == nullptr || Bucket->GetInstanceCount() == 0 ||
		    Scatter->GetBucketLayer(BucketIndex) != EVegLayer::Trees)
		{
			continue;
		}
		for (int32 Instance = 0; Instance < Bucket->GetInstanceCount(); ++Instance)
		{
			FTransform InstanceTransform;
			if (!Bucket->GetInstanceTransform(Instance, InstanceTransform, /*bWorldSpace=*/true))
			{
				continue;
			}
			const FVector Location = InstanceTransform.GetLocation();
			const float Distance = static_cast<float>(FVector::Dist2D(Location, Camera));
			if (Distance > MaxDistCm)
			{
				continue;
			}
			const int32 TileX = FMath::FloorToInt(Location.X / 100.0f);
			const int32 TileY = FMath::FloorToInt(Location.Y / 100.0f);
			// 验收要「明显斜坡」：量 10×10 m 的高差（±5 格），不是 5×5 —— 3×3 足迹的台面
			// 在 10 m 尺度上有 2 m 落差才看得出来，5 m 尺度的小起伏拍出来仍然像平地。
			int32 MinH = MAX_int32;
			int32 MaxH = MIN_int32;
			for (int32 Dy = -5; Dy <= 5; ++Dy)
			{
				for (int32 Dx = -5; Dx <= 5; ++Dx)
				{
					const int32 H = static_cast<int32>(Terrain.SampleHeightCm(TileX + Dx, TileY + Dy));
					MinH = FMath::Min(MinH, H);
					MaxH = FMath::Max(MaxH, H);
				}
			}
			const int32 Relief = MaxH - MinH;
			if (Relief < 180)
			{
				continue; // 太平了，压平/过渡看不出来
			}
			// 树干格必须在 3×3 足迹里，但原点可以偏（树干在足迹的角/边也行）。
			// 用建造系统自己的幽灵校验挑一个真的能建的原点 —— 「海里/占位」的树直接跳过，
			// 否则压平会落到别处，验收图里就看不到树被摧毁。
			int32 OriginX = TileX - 1;
			int32 OriginY = TileY - 1;
			bool bHasOrigin = false;
			for (int32 OffsetY = -2; OffsetY <= 0 && !bHasOrigin; ++OffsetY)
			{
				for (int32 OffsetX = -2; OffsetX <= 0 && !bHasOrigin; ++OffsetX)
				{
					const World::Game::FGhostState Ghost =
					    Builder->ValidateWith(TileX + OffsetX, TileY + OffsetY, 0, Def);
					if (Ghost.bValid)
					{
						OriginX = TileX + OffsetX;
						OriginY = TileY + OffsetY;
						bHasOrigin = true;
					}
				}
			}
			if (!bHasOrigin)
			{
				continue; // 这棵树周围没有合法落点（海里/矿脉/被占）
			}
			int32 Counts[static_cast<int32>(EVegLayer::Count)] = {};
			Scatter->CountInstancesInBox(Location, 320.0f, Counts);
			const int32 Props = Counts[static_cast<int32>(EVegLayer::Props)];
			// 高差优先，其次石头多、最后近（同样的坡先选近的）。
			const int32 Score = Relief * 2 + Props * 40 + FMath::RoundToInt((MaxDistCm - Distance) * 0.05f);
			if (Score > BestScore)
			{
				BestScore = Score;
				BestTree = Location;
				BestRelief = Relief;
				BestProps = Props;
				OutX = OriginX;
				OutY = OriginY;
			}
		}
	}
	OutTree = BestTree;
	OutRelief = BestRelief;
	OutPropsNear = BestProps;
	return BestScore > MIN_int32;
}

/** 验收用的建造项：组装机（3×3，5 个采样点正好在角和中心）。 */
const World::Game::FBuildDef* FindAssemblerDef()
{
	const std::array<World::Game::FBuildDef, World::Game::BuildDefCount>& Defs =
	    World::Game::GetBuildDefs();
	for (const World::Game::FBuildDef& Def : Defs)
	{
		if (FCStringAnsi::Strstr(Def.Key, "assembler") != nullptr &&
		    Def.DefId != World::Data::InvalidId)
		{
			return &Def;
		}
	}
	return &Defs[0];
}

/** 用当前选择的建造项在 (X,Y) 试着落成（不扣材料，仅验收用）。OutFlatten 是落成后的压平结果。 */
bool PlaceTestMachine(UWorld* World, USimSubsystem* Sim, int32 X, int32 Y,
                      FPlacementFlattenResult& OutFlatten)
{
	World::Game::FBuildSystem* Builder = Sim->GetBuildSystem();
	if (Builder == nullptr)
	{
		return false;
	}
	// 组装机（3×3）最能说明「足迹压平」：5 个采样点分布在 3×3 的角和中心。
	const World::Game::FBuildDef* Chosen = FindAssemblerDef();
	const World::Game::FBuildOutcome Outcome =
	    Builder->BuildWith(X, Y, 0, Chosen, /*bConsumeCosts=*/false);
	UE_LOG(LogWorldC2, Display, TEXT("[C2TEST] place %s at (%d,%d): ok=%d size=%dx%d err=%s"),
	       UTF8_TO_TCHAR(Chosen->Key), X, Y, Outcome.bOk ? 1 : 0, Outcome.Width, Outcome.Height,
	       UTF8_TO_TCHAR(Outcome.Error.c_str()));
	if (!Outcome.bOk)
	{
		return false;
	}
	OutFlatten = HandleBuildOutcome(World, Sim, Outcome);
	// 立刻同步实体：机器的渲染高度必须是压平后的高度（不等下一帧）。
	if (AFactoryWorldView* View = FindWorldView(World))
	{
		View->SyncEntitiesIfChanged(Sim->GetRuntime());
	}
	return true;
}

} // namespace

FString FPlacementFlattenResult::Describe() const
{
	return FString::Printf(
	    TEXT("rect=(%d,%d,%d,%d) target=%d changed=%d rejected=%d ramp=%d veg(grass=%d props=%d "
	         "trees=%d wood=%d) chunks(near=%d lod=%d) ms(flatten=%.2f veg=%.2f total=%.2f)"),
	    X0, Y0, Width, Height, TargetCm, Changed, Rejected, RampChanged, GrassDestroyed,
	    PropsDestroyed, TreesDestroyed, WoodGained, DirtyNearChunks, DirtyLodSlots, FlattenMs, VegMs,
	    TotalMs);
}

FPlacementFlattenResult ApplyPlacementFlatten(UWorld* World, USimSubsystem* Sim, int32 X, int32 Y,
                                              int32 Width, int32 Height)
{
	FPlacementFlattenResult Result;
	if (World == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return Result;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	Width = FMath::Max(1, Width);
	Height = FMath::Max(1, Height);
	Result.X0 = X;
	Result.Y0 = Y;
	Result.Width = Width;
	Result.Height = Height;
	Result.X1 = X + Width - 1;
	Result.Y1 = Y + Height - 1;

	// ---- 1/2/3：压平 + 外圈过渡（写进 TerrainEditStore 覆盖层，进存档）----
	World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrainMutable();
	const FFlattenMath Math = ComputeFlatten(Terrain, Result.X0, Result.Y0, Result.X1, Result.Y1);
	Result.TargetCm = Math.TargetCm;
	Result.Changed = Math.Changed;
	Result.Rejected = Math.Rejected;
	Result.RampChanged = Math.RampChanged;
	Result.bApplied = true;
	Result.FlattenMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;

	UE_LOG(LogWorldC2, Display,
	       TEXT("[C2] flatten rect=(%d,%d,%d,%d) target=%d changed=%d rejected=%d ramp=%d"),
	       Result.X0, Result.Y0, Result.Width, Result.Height, Result.TargetCm, Result.Changed,
	       Result.Rejected, Result.RampChanged);

	const double VegStartSeconds = FPlatformTime::Seconds();
	// ---- 4：摧毁足迹（含 1 格边）内的草/道具/树 ----
	if (AFactoryVegetationScatter* Scatter = FindScatter(World))
	{
		// 地块闭区间 → cm 闭区间：覆盖 (X0-1) .. (X1+1) 整格。
		const float Cm0X = static_cast<float>(Result.X0 - 1) * World::Game::TileSizeCm;
		const float Cm0Y = static_cast<float>(Result.Y0 - 1) * World::Game::TileSizeCm;
		const float Cm1X = static_cast<float>(Result.X1 + 2) * World::Game::TileSizeCm - 0.01f;
		const float Cm1Y = static_cast<float>(Result.Y1 + 2) * World::Game::TileSizeCm - 0.01f;
		const FC2VegDestroyStats Veg = Scatter->DestroyVegetationInRect(Cm0X, Cm0Y, Cm1X, Cm1Y);
		Result.GrassDestroyed = Veg.Grass;
		Result.PropsDestroyed = Veg.Props;
		Result.TreesDestroyed = Veg.Trees;
		Result.WoodGained = Veg.Wood;
		UE_LOG(LogWorldC2, Display, TEXT("[C2] placement destroyed %s"), Veg.Summary());
	}
	Result.VegMs = (FPlatformTime::Seconds() - VegStartSeconds) * 1000.0;

	// ---- 5：通知地形网格：只重建叠在编辑矩形上的块 ----
	if (AFactoryWorldView* View = FindWorldView(World))
	{
		const int32 NearQueued = View->NotifyTerrainTilesEdited(
		    Result.X0 - 1, Result.Y0 - 1, Result.X1 + 1, Result.Y1 + 1, &Result.DirtyLodSlots);
		Result.DirtyNearChunks = NearQueued;
	}
	Result.TotalMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	UE_LOG(LogWorldC2, Display,
	       TEXT("[C2] placement ms flatten=%.2f veg=%.2f total=%.2f nearQueued=%d"),
	       Result.FlattenMs, Result.VegMs, Result.TotalMs, Result.DirtyNearChunks);
	return Result;
}

FPlacementFlattenResult HandleBuildOutcome(UWorld* World, USimSubsystem* Sim,
                                           const World::Game::FBuildOutcome& Outcome)
{
	if (!Outcome.bOk)
	{
		return FPlacementFlattenResult();
	}
	return ApplyPlacementFlatten(World, Sim, Outcome.X, Outcome.Y, Outcome.Width, Outcome.Height);
}

// ---------------------------------------------------------------------------
// 控制台命令：world.c2.stats / world.c2.flat / world.c2check
// ---------------------------------------------------------------------------
namespace
{

void C2LogStats(UWorld* World)
{
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogWorldC2, Warning, TEXT("[C2] stats: no runtime"));
		return;
	}
	const World::WorldGen::TerrainEditStore& Edits = Sim->GetRuntime().GetTerrain().GetTerrainEdits();
	UE_LOG(LogWorldC2, Display,
	       TEXT("[C2] edits epoch=%llu editedTiles=%d editedChunks=%d rejected=%lld streaming=%d"),
	       static_cast<unsigned long long>(Edits.GetEditEpoch()), Edits.EditedTileCount(),
	       Edits.EditedChunkCount(), static_cast<long long>(Edits.GetRejectedCount()),
	       Edits.IsStreamingEnabled() ? 1 : 0);

	AFactoryWorldView* View = FindWorldView(World);
	if (View != nullptr)
	{
		UE_LOG(LogWorldC2, Display,
		       TEXT("[C2] mesh edits: nearRebuilds=%d lastTotalMs=%.2f lodEditSlots=%d "
		            "nearTris=%d lodTris=%d"),
		       View->GetTerrainEditRebuildCount(), View->GetLastTerrainEditRebuildMs(),
		       View->GetTerrainLodComponent() != nullptr
		           ? View->GetTerrainLodComponent()->GetEditRebuildCount()
		           : 0,
		       View->GetTerrainMeshComponent() != nullptr
		           ? View->GetTerrainMeshComponent()->GetTriangleCount()
		           : 0,
		       View->GetTerrainLodComponent() != nullptr
		           ? View->GetTerrainLodComponent()->GetTriangleCount()
		           : 0);
	}

	AFactoryVegetationScatter* Scatter = FindScatter(World);
	int32 TreeInstances = 0;
	int32 TreeTris = 0;
	CountTreeTriangles(Scatter, TreeInstances, TreeTris);
	UE_LOG(LogWorldC2, Display,
	       TEXT("[C2] trees instances=%d lod0Tris=%d (%.1f M) clearedRects=%d suppressed=%d"),
	       TreeInstances, TreeTris, static_cast<double>(TreeTris) / 1000000.0,
	       Scatter != nullptr ? Scatter->GetClearedRectCount() : 0,
	       Scatter != nullptr ? Scatter->GetSuppressedInstanceCount() : 0);
	if (Scatter != nullptr)
	{
		// 每个有实例的桶一行：LOD 数 / 实例 / LOD0 三角形（道具强制 LOD1 的依据）。
		const TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>>& Buckets =
		    Scatter->GetBuckets();
		int32 Lod1Buckets = 0;
		int32 Lod1Instances = 0;
		for (int32 Index = 0; Index < Buckets.Num(); ++Index)
		{
			const UHierarchicalInstancedStaticMeshComponent* Bucket = Buckets[Index];
			if (Bucket == nullptr || Bucket->GetInstanceCount() == 0)
			{
				continue;
			}
			const UStaticMesh* Mesh = Bucket->GetStaticMesh();
			const int32 Lods = Mesh != nullptr ? Mesh->GetNumLODs() : 0;
			int32 Lod0Tris = 0;
			if (Mesh != nullptr && Mesh->GetRenderData() != nullptr &&
			    Mesh->GetRenderData()->LODResources.Num() > 0)
			{
				Lod0Tris = Mesh->GetRenderData()->LODResources[0].IndexBuffer.GetNumIndices() / 3;
			}
			const bool bHasLod1 = Lods > 1;
			Lod1Buckets += bHasLod1 ? 1 : 0;
			Lod1Instances += bHasLod1 ? Bucket->GetInstanceCount() : 0;
			UE_LOG(LogWorldC2, Display,
			       TEXT("[C2] bucket %02d mesh=%s lods=%d inst=%d lod0Tris=%d forcedLod=%d"),
			       Index, Mesh != nullptr ? *Mesh->GetName() : TEXT("NONE"), Lods,
			       Bucket->GetInstanceCount(), Lod0Tris, Bucket->ForcedLodModel);
		}
		UE_LOG(LogWorldC2, Display,
		       TEXT("[C2] buckets with LOD>1: %d carrying %d instances (props forced to LOD1)"),
		       Lod1Buckets, Lod1Instances);
		Scatter->LogStats(TEXT("c2"));
	}
}

void HandleC2Stats(const TArray<FString>& Args, UWorld* World)
{
	(void)Args;
	C2LogStats(World);
}

/** world.c2.flat <X> <Y> [W=3] [H=3]：不建造，只压平一块矩形（调试/截图用）。 */
void HandleC2Flat(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogWorldC2, Warning, TEXT("[C2] flat: no runtime"));
		return;
	}
	if (Args.Num() < 2)
	{
		UE_LOG(LogWorldC2, Warning, TEXT("[C2] usage: world.c2.flat <X> <Y> [W=3] [H=3]"));
		return;
	}
	const int32 X = FCString::Atoi(*Args[0]);
	const int32 Y = FCString::Atoi(*Args[1]);
	const int32 W = Args.Num() > 2 ? FMath::Max(1, FCString::Atoi(*Args[2])) : 3;
	const int32 H = Args.Num() > 3 ? FMath::Max(1, FCString::Atoi(*Args[3])) : 3;
	const FPlacementFlattenResult Result = ApplyPlacementFlatten(World, Sim, X, Y, W, H);
	UE_LOG(LogWorldC2, Display, TEXT("[C2] flat: %s"), *Result.Describe());
}

/**
 * world.c2check：确定性 + 压平/过渡正确性自检（不改变世界状态）。
 *   1. 复制两份 TerrainGenerator，对同一矩形跑同一个 ComputeFlatten，比较编辑结果逐格一致；
 *   2. 足迹内每格 SampleHeightCm == target（被拒的格单独报）；
 *   3. 外圈过渡格严格落在 (target, 原高度) 之间（是斜坡不是断崖）。
 */
void HandleC2Check(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogWorldC2, Warning, TEXT("[C2CHECK] no runtime"));
		return;
	}
	const World::WorldGen::TerrainGenerator& Live = Sim->GetRuntime().GetTerrain();
	int32 TileX = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 0;
	int32 TileY = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 0;
	if (Args.Num() < 2)
	{
		int32 Relief = 0;
		FindSlopeTile(Live, TileX, TileY, 120, TileX, TileY, Relief);
	}
	const int32 Width = Args.Num() > 2 ? FMath::Max(1, FCString::Atoi(*Args[2])) : 3;
	const int32 Height = Args.Num() > 3 ? FMath::Max(1, FCString::Atoi(*Args[3])) : 3;

	World::WorldGen::TerrainGenerator CopyA = Live;
	World::WorldGen::TerrainGenerator CopyB = Live;
	const FFlattenMath MathA = ComputeFlatten(CopyA, TileX, TileY, TileX + Width - 1, TileY + Height - 1);
	const FFlattenMath MathB = ComputeFlatten(CopyB, TileX, TileY, TileX + Width - 1, TileY + Height - 1);

	// 1) 确定性：两份拷贝的编辑结果逐格一致（覆盖层可见结果，跨 chunk 也成立）
	int32 SameOk = 0;
	int32 SameBad = 0;
	for (int32 Y = TileY - 1; Y <= TileY + Height; ++Y)
	{
		for (int32 X = TileX - 1; X <= TileX + Width; ++X)
		{
			if (CopyA.SampleHeightCm(X, Y) == CopyB.SampleHeightCm(X, Y))
			{
				++SameOk;
			}
			else
			{
				++SameBad;
			}
		}
	}
	const bool bSameEdits = SameBad == 0 &&
	                        CopyA.GetTerrainEdits().EditedTileCount() ==
	                            CopyB.GetTerrainEdits().EditedTileCount() &&
	                        MathA.TargetCm == MathB.TargetCm;
	const bool bSameCounts = MathA.Changed == MathB.Changed && MathA.RampChanged == MathB.RampChanged;

	// 2) 足迹平整：每格都等于 target（被拒的格会保留原高度）
	int32 FlatOk = 0;
	int32 FlatBad = 0;
	for (int32 Y = TileY; Y < TileY + Height; ++Y)
	{
		for (int32 X = TileX; X < TileX + Width; ++X)
		{
			if (static_cast<int32>(CopyA.SampleHeightCm(X, Y)) == MathA.TargetCm)
			{
				++FlatOk;
			}
			else
			{
				++FlatBad;
			}
		}
	}
	// 3) 过渡圈：要么等于目标（平地），要么严格在目标与原高度之间
	int32 RampOk = 0;
	int32 RampBad = 0;
	for (int32 Y = TileY - 1; Y <= TileY + Height; ++Y)
	{
		for (int32 X = TileX - 1; X <= TileX + Width; ++X)
		{
			const bool bInside = X >= TileX && X < TileX + Width && Y >= TileY && Y < TileY + Height;
			if (bInside)
			{
				continue;
			}
			const int32 Original = static_cast<int32>(Live.SampleHeightCm(X, Y));
			const int32 After = static_cast<int32>(CopyA.SampleHeightCm(X, Y));
			const int32 Lo = FMath::Min(Original, MathA.TargetCm);
			const int32 Hi = FMath::Max(Original, MathA.TargetCm);
			if (After >= Lo && After <= Hi)
			{
				++RampOk;
			}
			else
			{
				++RampBad;
			}
		}
	}

	const bool bPass = bSameEdits && bSameCounts && FlatBad == 0 && RampBad == 0 &&
	                   MathA.TargetCm != 0 && MathA.Changed > 0;
	UE_LOG(LogWorldC2, Display,
	       TEXT("[C2CHECK] %s tiles=(%d,%d) size=%dx%d target=%d changed=%d ramp=%d "
	            "deterministic=%d sameCounts=%d same=%d/%d flat=%d/%d ramp=%d/%d"),
	       bPass ? TEXT("PASS") : TEXT("FAIL"), TileX, TileY, Width, Height, MathA.TargetCm,
	       MathA.Changed, MathA.RampChanged, bSameEdits ? 1 : 0, bSameCounts ? 1 : 0, SameOk,
	       SameOk + SameBad, FlatOk, FlatOk + FlatBad, RampOk, RampOk + RampBad);
}

// ---------------------------------------------------------------------------
// world.c2test：放置压平验收（同机位 before / after / 存档重进 三张图）
// ---------------------------------------------------------------------------
struct FC2TestRun
{
	TWeakObjectPtr<UWorld> World;
	int32 Stage = 0;
	double Next = 0.0;
	bool bAutoQuit = true;
	int32 TileX = 0;
	int32 TileY = 0;
	int32 ReliefCm = 0;
	FVector Focus = FVector::ZeroVector;
	FVector Eye = FVector::ZeroVector;
	FRotator Look = FRotator::ZeroRotator;
	FPlacementFlattenResult Flatten;
	int32 FootprintW = 0;
	int32 FootprintH = 0;
	int32 EditEpochBeforeSave = 0;
};
TSharedPtr<FC2TestRun> GC2Test;

void C2TestStage(const FC2TestRun& Run, const TCHAR* Name)
{
	UE_LOG(LogWorldC2, Display, TEXT("[C2TEST] stage=%d %s"), Run.Stage, Name);
}

bool TickC2Test(float DeltaTime)
{
	FC2TestRun* Run = GC2Test.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GC2Test.Reset();
		return false;
	}
	if (FPlatformTime::Seconds() < Run->Next)
	{
		return true;
	}
	USimSubsystem* Sim = USimSubsystem::Get(World);
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Sim == nullptr || !Sim->IsRuntimeReady() || PC == nullptr || Pawn == nullptr)
	{
		Run->Next = FPlatformTime::Seconds() + 0.25;
		return true;
	}
	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();

	switch (Run->Stage)
	{
	case 0:
	{
		// 1) 在玩家周围 120 m 内找一块明显斜坡，把玩家摆到能看清它的位置。
		const FVector PawnLocation = Pawn->GetActorLocation();
		const int32 CenterTileX = FMath::FloorToInt(PawnLocation.X / World::Game::TileSizeCm);
		const int32 CenterTileY = FMath::FloorToInt(PawnLocation.Y / World::Game::TileSizeCm);
		int32 BestX = CenterTileX;
		int32 BestY = CenterTileY;
		int32 BestRelief = 0;
		FindSlopeTile(Terrain, CenterTileX, CenterTileY, 200, BestX, BestY, BestRelief);
		Run->TileX = BestX;
		Run->TileY = BestY;
		Run->ReliefCm = BestRelief;
		const float Ground =
		    static_cast<float>(Terrain.SampleHeightCm(Run->TileX + 1, Run->TileY + 1));
		Run->Focus = FVector(TileCenterCm(Run->TileX + 1), TileCenterCm(Run->TileY + 1), Ground + 90.0f);
		Run->Eye = Run->Focus + FVector(760.0f, -760.0f, 560.0f);
		Run->Look = (Run->Focus - Run->Eye).Rotation();
		StagePlayer(World, Run->Eye, Run->Look);
		if (UFactoryVegetationScatterSubsystem* Veg = World->GetSubsystem<UFactoryVegetationScatterSubsystem>())
		{
			Veg->SetDensityScale(1.0f);
			Veg->Rebuild(/*bForce=*/true);
		}
		UE_LOG(LogWorldC2, Display,
		       TEXT("[C2TEST] slope tile=(%d,%d) relief=%d cm ground=%.0f eye=(%.0f,%.0f,%.0f)"),
		       Run->TileX, Run->TileY, Run->ReliefCm, Ground, Run->Eye.X, Run->Eye.Y, Run->Eye.Z);
		Run->Next = FPlatformTime::Seconds() + 14.0;
		Run->Stage = 10; // 0b：植被建好之后再挑「斜坡上的树」，见 case 10
		return true;
	}
	case 10:
	{
		// 1b) 植被已经按这块地形建好：在 120 m 内挑一棵站在斜坡上的树，
		// 把机器放到树干格上 —— 同一张图里既有「压平」也有「树/草消失」。
		FVector Tree = FVector::ZeroVector;
		int32 TreeRelief = 0;
		int32 PropsNear = 0;
		const World::Game::FBuildDef* AssemblerDef = FindAssemblerDef();
		if (FindTreeSpotNear(World, Terrain, Sim->GetBuildSystem(), AssemblerDef, Run->Focus,
		                     12000.0f, Tree, Run->TileX, Run->TileY, TreeRelief, PropsNear))
		{
			Run->ReliefCm = TreeRelief;
			Run->Focus = FVector(Tree.X, Tree.Y, Tree.Z + 120.0f);
			Run->Eye = Run->Focus + FVector(800.0f, -800.0f, 600.0f);
			Run->Look = (Run->Focus - Run->Eye).Rotation();
			StagePlayer(World, Run->Eye, Run->Look);
			UE_LOG(LogWorldC2, Display,
			       TEXT("[C2TEST] tree spot tree=(%.0f,%.0f,%.0f) relief=%d propsNear=%d "
			            "footprint=(%d,%d)"),
			       Tree.X, Tree.Y, Tree.Z, TreeRelief, PropsNear, Run->TileX, Run->TileY);
			Run->Next = FPlatformTime::Seconds() + 6.0;
		}
		else
		{
			UE_LOG(LogWorldC2, Display,
			       TEXT("[C2TEST] no buildable tree on a slope within 120 m - keeping the slope spot"));
			Run->Next = FPlatformTime::Seconds() + 1.0;
		}
		Run->Stage = 1;
		return true;
	}
	case 1:
		C2TestStage(*Run, TEXT("before shot"));
		C2Shot(TEXT("flatten_before"));
		Run->Next = FPlatformTime::Seconds() + 2.5;
		Run->Stage = 2;
		return true;
	case 2:
	{
		// 2) 真正落成一台 3×3 组装机：压平 + 摧毁植被 + 只重建受影响区块。
		int32 PlacedX = Run->TileX;
		int32 PlacedY = Run->TileY;
		FPlacementFlattenResult Placed;
		bool bPlaced = PlaceTestMachine(World, Sim, PlacedX, PlacedY, Placed);
		if (!bPlaced)
		{
			// 斜坡点不一定可建（矿脉/海/占位）：在附近 8 格内再试。
			for (int32 Dy = -8; Dy <= 8 && !bPlaced; Dy += 4)
			{
				for (int32 Dx = -8; Dx <= 8 && !bPlaced; Dx += 4)
				{
					if (Dx == 0 && Dy == 0)
					{
						continue;
					}
					PlacedX = Run->TileX + Dx;
					PlacedY = Run->TileY + Dy;
					bPlaced = PlaceTestMachine(World, Sim, PlacedX, PlacedY, Placed);
				}
			}
		}
		if (!bPlaced)
		{
			UE_LOG(LogWorldC2, Error, TEXT("[C2TEST] could not place a test machine near (%d,%d)"),
			       Run->TileX, Run->TileY);
			Run->Stage = 8;
			Run->Next = FPlatformTime::Seconds() + 0.5;
			return true;
		}
		Run->Flatten = Placed;
		Run->FootprintW = Run->Flatten.Width;
		Run->FootprintH = Run->Flatten.Height;
		UE_LOG(LogWorldC2, Display, TEXT("[C2TEST] placed=%d,%d flatten=[%s]"), PlacedX, PlacedY,
		       *Run->Flatten.Describe());
		// 3) 同机位重摆一次：机器中心变了，相机跟着机器走，前后两张图机位一致。
		Run->Focus = FVector(TileCenterCm(PlacedX + 1), TileCenterCm(PlacedY + 1),
		                     Run->Flatten.TargetCm + 90.0f);
		Run->Eye = Run->Focus + FVector(760.0f, -760.0f, 560.0f);
		Run->Look = (Run->Focus - Run->Eye).Rotation();
		StagePlayer(World, Run->Eye, Run->Look);
		Run->Next = FPlatformTime::Seconds() + 3.0;
		Run->Stage = 3;
		return true;
	}
	case 3:
		C2TestStage(*Run, TEXT("after shot"));
		C2Shot(TEXT("flatten_after"));
		if (AFactoryWorldView* View = FindWorldView(World))
		{
			UE_LOG(LogWorldC2, Display,
			       TEXT("[C2TEST] rebuild: nearRebuilds=%d lastTotalMs=%.2f peakMs=%.2f"),
			       View->GetTerrainEditRebuildCount(), View->GetLastTerrainEditRebuildMs(),
			       View->GetTerrainMeshComponent() != nullptr
			           ? View->GetTerrainMeshComponent()->GetPeakEditRebuildMs()
			           : 0.0);
		}
		Run->Next = FPlatformTime::Seconds() + 1.0;
		Run->Stage = 30; // 30 = 高空总览（第 4 张图，展示整块台面 + 四周过渡）
		return true;
	case 30:
	{
		// 从更高更远的位置再看一眼同一块地：压平台面的轮廓和 1 格外扩的过渡圈在这里最清楚。
		const FVector WideEye = Run->Focus + FVector(1500.0f, -1500.0f, 1700.0f);
		const FRotator WideLook = (Run->Focus - WideEye).Rotation();
		StagePlayer(World, WideEye, WideLook);
		C2Shot(TEXT("flatten_after_wide"));
		// 恢复近景机位，后面读档重进还要用它做同机位对比。
		StagePlayer(World, Run->Eye, Run->Look);
		Run->Next = FPlatformTime::Seconds() + 1.0;
		Run->Stage = 4;
		return true;
	}
	case 4:
		Run->EditEpochBeforeSave =
		    static_cast<int32>(Terrain.GetTerrainEdits().GetEditEpoch());
		UE_LOG(LogWorldC2, Display, TEXT("[C2TEST] save slot=C2Flatten epoch=%d ok=%d"),
		       Run->EditEpochBeforeSave, Sim->SaveGameToSlot(TEXT("C2Flatten")) ? 1 : 0);
		Run->Next = FPlatformTime::Seconds() + 1.0;
		Run->Stage = 5;
		return true;
	case 5:
		UE_LOG(LogWorldC2, Display, TEXT("[C2TEST] load slot=C2Flatten ok=%d"),
		       Sim->LoadGameFromSlot(TEXT("C2Flatten")) ? 1 : 0);
		Run->Next = FPlatformTime::Seconds() + 7.0;
		Run->Stage = 6;
		return true;
	case 6:
	{
		// 4) 读档后同机位：压平必须还在（覆盖层进存档）。
		const World::WorldGen::TerrainGenerator& Loaded = Sim->GetRuntime().GetTerrain();
		const int32 SampleX = Run->Flatten.X0;
		const int32 SampleY = Run->Flatten.Y0;
		const bool bStillEdited = Loaded.GetTerrainEdits().IsTileEdited(SampleX, SampleY);
		const int32 LoadedHeight = static_cast<int32>(Loaded.SampleHeightCm(SampleX, SampleY));
		UE_LOG(LogWorldC2, Display,
		       TEXT("[C2TEST] reload: tile=(%d,%d) edited=%d height=%d target=%d epoch=%llu"),
		       SampleX, SampleY, bStillEdited ? 1 : 0, LoadedHeight, Run->Flatten.TargetCm,
		       static_cast<unsigned long long>(Loaded.GetTerrainEdits().GetEditEpoch()));
		StagePlayer(World, Run->Eye, Run->Look);
		// 读档后强制重建一次植被：证明两件事 —— 被砍的树不会回来（sidecar），
		// 机器脚下的草/石头也不会回来（OccupiedTiles 每次重建从 sim world 现算）。
		if (UFactoryVegetationScatterSubsystem* Veg =
		        World->GetSubsystem<UFactoryVegetationScatterSubsystem>())
		{
			Veg->Rebuild(/*bForce=*/true);
		}
		if (AFactoryVegetationScatter* Scatter = FindScatter(World))
		{
			UE_LOG(LogWorldC2, Display, TEXT("[C2TEST] veg rebuilt after load: suppressed=%d"),
			       Scatter->GetSuppressedInstanceCount());
		}
		Run->Next = FPlatformTime::Seconds() + 4.0;
		Run->Stage = 7;
		return true;
	}
	case 7:
		C2TestStage(*Run, TEXT("save/reload shot"));
		C2Shot(TEXT("flatten_save_reload"));
		Run->Next = FPlatformTime::Seconds() + 2.0;
		Run->Stage = 8;
		return true;
	case 8:
		// 5) 统计（编辑覆盖层 / 脏块重建 / 树三角），然后交给 world.terrain.perf 采样 1080p 帧时间。
		C2LogStats(World);
		Run->Next = FPlatformTime::Seconds() + 1.0;
		Run->Stage = 9;
		return true;
	case 9:
	{
		UE_LOG(LogWorldC2, Display, TEXT("[C2TEST] starting 1080p frame-time sampling (world.terrain.perf)"));
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("world.terrain.perf 2 6 1"));
		}
		GC2Test.Reset();
		return false;
	}
	default:
		GC2Test.Reset();
		return false;
	}
}

} // namespace

} // namespace FactoryC2

using namespace FactoryC2;

static FAutoConsoleCommandWithWorldAndArgs GC2StatsCommand(
    TEXT("world.c2.stats"),
    TEXT("C2: 地形编辑 / 脏块重建 / 树三角 统计。Usage: world.c2.stats"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&FactoryC2::HandleC2Stats));

static FAutoConsoleCommandWithWorldAndArgs GC2FlatCommand(
    TEXT("world.c2.flat"),
    TEXT("C2: 只压平一块矩形（不建造）。Usage: world.c2.flat <X> <Y> [W=3] [H=3]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&FactoryC2::HandleC2Flat));

static FAutoConsoleCommandWithWorldAndArgs GC2CheckCommand(
    TEXT("world.c2check"),
    TEXT("C2: 压平/过渡/确定性自检（不改世界）。Usage: world.c2check [X] [Y] [W] [H]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&FactoryC2::HandleC2Check));

static FAutoConsoleCommandWithWorldAndArgs GC2TestCommand(
    TEXT("world.c2test"),
    TEXT("C2: 放置压平验收（flatten_before / flatten_after / flatten_save_reload + 日志）。"
         "Usage: world.c2test [autoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        TSharedPtr<FC2TestRun> Run = MakeShared<FC2TestRun>();
	        Run->World = World;
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        GC2Test = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GC2Test.IsValid())
		            {
			            return false;
		            }
		            return FactoryC2::TickC2Test(Delta);
	            }),
	            0.0f);
        }));
