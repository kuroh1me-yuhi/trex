// world - S28 写实资源接入：运行时开关 / 统计 / 4 组 1080p A/B 截图。
//
// world.s28assets [0|1]   写实植被/岩石/遗迹 HISM 开关（同一 Seed/坐标 → 同位置/同种类）
// world.s28ground [0|1]   MI_GroundTerrain（PBR）↔ MI_GroundTerrainLegacy（S24 顶点色）
// world.s28stats          精选资产/实例/PBR 材质/场景内容统计
// world.s28shot [AutoQuit=1] 森林/平原/沙漠/山地 各 1 组「改前 vs 改后」同机位截图
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

#include "FactoryCharacter.h"
#include "FactoryHUDWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySceneContentView.h"
#include "FactorySceneLighting.h"
#include "FactoryTerrainMesh.h"
#include "FactoryWorldView.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS28, Display, All);

namespace
{

const TCHAR* const S28ShotDir = TEXT("S28");
constexpr int32 S28ShotTilesPerSide = 256;

AFactoryWorldView* S28FindView(UWorld* World)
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

void S28ApplyGroundPBR(UWorld* World, bool bPBR)
{
	AFactoryWorldView* View = S28FindView(World);
	if (View == nullptr)
	{
		UE_LOG(LogWorldS28, Warning, TEXT("[S28] ground: no AFactoryWorldView"));
		return;
	}
	const TCHAR* Path = bPBR ? TEXT("/Game/Art/Materials/MI_GroundTerrain.MI_GroundTerrain")
	                         : TEXT("/Game/Art/Materials/MI_GroundTerrainLegacy.MI_GroundTerrainLegacy");
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, Path);
	if (Material == nullptr)
	{
		UE_LOG(LogWorldS28, Error, TEXT("[S28] ground material missing: %s"), Path);
		return;
	}
	View->SetTerrainMeshMaterial(Material);
	UE_LOG(LogWorldS28, Display, TEXT("[S28] ground PBR=%d material=%s"), bPBR ? 1 : 0, *Material->GetPathName());
}

void S28ApplyRealistic(UWorld* World, bool bRealistic)
{
	AFactoryWorldView* View = S28FindView(World);
	UFactorySceneContentView* Content = View != nullptr ? View->GetSceneContent() : nullptr;
	if (View == nullptr || Content == nullptr)
	{
		UE_LOG(LogWorldS28, Warning, TEXT("[S28] assets: no scene content"));
		return;
	}
	Content->SetRealisticAssetsEnabled(bRealistic);
	View->RefreshSceneContent(/*bImmediate=*/true);
	UE_LOG(LogWorldS28, Display,
	       TEXT("[S28] realistic=%d instances=%d assets=%d meshes=%d contentProps=%d"),
	       bRealistic ? 1 : 0, Content->GetRealisticInstanceCount(), Content->GetRealisticAssetCount(),
	       Content->GetRealisticMeshCount(), Content->GetPropInstanceCount());
}

void S28LogStats(UWorld* World)
{
	AFactoryWorldView* View = S28FindView(World);
	UFactorySceneContentView* Content = View != nullptr ? View->GetSceneContent() : nullptr;
	if (View == nullptr || Content == nullptr)
	{
		UE_LOG(LogWorldS28, Error, TEXT("[S28][STATS] scene content unavailable"));
		return;
	}
	UE_LOG(LogWorldS28, Display,
	       TEXT("[S28][STATS] realEnabled=%d assets=%d meshes=%d realInstances=%d legacyProps=%d "
	            "nodes=%d terrainMat=%d window=%d"),
	       Content->IsRealisticAssetsEnabled() ? 1 : 0, Content->GetRealisticAssetCount(),
	       Content->GetRealisticMeshCount(), Content->GetRealisticInstanceCount(),
	       Content->GetPropInstanceCount(), Content->GetNodeInstanceCount(),
	       View->HasTerrainMeshMaterial() ? 1 : 0, View->TerrainTilesPerSide);
	Content->LogSummary();
}

void S28TakeScreenshot(const FString& Name, bool bShowUI = false)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), S28ShotDir);
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, bShowUI, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS28, Display, TEXT("[S28][SHOT] requested %s"), *Path);
}

/** 把玩家放到 (TileX,TileY)，相机朝向 Yaw/Pitch；先重建地形窗口，再落到碰撞面。 */
bool S28PlacePlayer(UWorld* World, AFactoryPlayerController* PC, AFactoryCharacter* Character, USimSubsystem* Sim,
                    int32 TileX, int32 TileY, float Yaw, float Pitch)
{
	if (World == nullptr || PC == nullptr || Character == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	AFactoryWorldView* View = S28FindView(World);
	if (View != nullptr)
	{
		View->TerrainTilesPerSide = FMath::Max(View->TerrainTilesPerSide, S28ShotTilesPerSide);
		View->RebuildTerrain(Sim->GetRuntime().GetTerrain(), View->TerrainTilesPerSide, TileX, TileY);
	}
	const float Ground = static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
	const float Half = Character->GetCapsuleComponent() != nullptr
	                       ? Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()
	                       : 96.0f;
	float SurfaceZ = Ground;
	FCollisionQueryParams Params;
	Params.AddIgnoredActor(Character);
	FHitResult Hit;
	const FVector Start(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, Ground + 8000.0f);
	const FVector End(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, Ground - 4000.0f);
	if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params))
	{
		SurfaceZ = Hit.ImpactPoint.Z;
	}
	const FVector Location(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, SurfaceZ + Half + 10.0f);
	Character->SetActorLocation(Location, false, nullptr, ETeleportType::TeleportPhysics);
	if (Character->GetCharacterMovement() != nullptr)
	{
		Character->GetCharacterMovement()->StopMovementImmediately();
	}
	PC->SetControlRotation(FRotator(Pitch, Yaw, 0.0f));
	PC->ResetPendingLook();
	PC->UpdateCameraManager(0.016f);
	UE_LOG(LogWorldS28, Display, TEXT("[S28][CAM] tile=(%d,%d) loc=(%.0f,%.0f,%.0f) yaw=%.1f pitch=%.1f"),
	       TileX, TileY, Location.X, Location.Y, Location.Z, Yaw, Pitch);
	return true;
}

bool S28FindBiome(USimSubsystem* Sim, int32 CenterX, int32 CenterY, int32 Radius,
                  World::WorldGen::Biome Wanted, int32& OutX, int32& OutY)
{
	OutX = CenterX;
	OutY = CenterY;
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	bool bFound = false;
	float Best = -1.0e9f;
	for (int32 DY = -Radius; DY <= Radius; DY += 8)
	{
		for (int32 DX = -Radius; DX <= Radius; DX += 8)
		{
			const int32 X = CenterX + DX;
			const int32 Y = CenterY + DY;
			const World::WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(X, Y);
			if (Weights[World::WorldGen::Biome::Ocean] > 90)
			{
				continue;
			}
			// 只取海平面以上的取景点：低于 3 m 的树/草会落进水里（第一次 S28 截图就是这样）。
			if (Terrain.SampleHeightCm(X, Y) < 300)
			{
				continue;
			}
			float Score = static_cast<float>(Weights[Wanted]) - static_cast<float>(Weights[World::WorldGen::Biome::Ocean]) * 1.6f;
			if (Wanted == World::WorldGen::Biome::Plains)
			{
				Score -= static_cast<float>(Weights[World::WorldGen::Biome::Forest]) * 0.45f;
			}
			if (Score < 60.0f)
			{
				continue;
			}
			// 距离惩罚，优先离出生点近的取景点（减少流式加载等待）。
			Score -= FMath::Sqrt(static_cast<float>(DX * DX + DY * DY)) * 0.05f;
			if (!bFound || Score > Best)
			{
				bFound = true;
				Best = Score;
				OutX = X;
				OutY = Y;
			}
		}
	}
	return bFound;
}

bool S28FindMountain(USimSubsystem* Sim, int32 CenterX, int32 CenterY, int32 Radius, int32& OutX, int32& OutY)
{
	OutX = CenterX;
	OutY = CenterY;
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	int32 BestHeight = -1000000;
	for (int32 DY = -Radius; DY <= Radius; DY += 8)
	{
		for (int32 DX = -Radius; DX <= Radius; DX += 8)
		{
			const int32 X = CenterX + DX;
			const int32 Y = CenterY + DY;
			if (Terrain.SampleBiomeWeights(X, Y)[World::WorldGen::Biome::Ocean] > 90)
			{
				continue;
			}
			const int32 Height = Terrain.SampleHeightCm(X, Y);
			if (Height > BestHeight)
			{
				BestHeight = Height;
				OutX = X;
				OutY = Y;
			}
		}
	}
	UE_LOG(LogWorldS28, Display, TEXT("[S28][FIND] mountain tile=(%d,%d) height=%d"), OutX, OutY, BestHeight);
	return BestHeight > 4000;
}

/** 在目标周围找一块海平面以上、高度接近目标的站位（避免相机落进水里/悬崖）。 */
bool S28FindStand(USimSubsystem* Sim, int32 TargetX, int32 TargetY, float PreferredDistance,
                  float MaxDistance, int32& OutX, int32& OutY)
{
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	const int32 TargetHeight = Terrain.SampleHeightCm(TargetX, TargetY);
	bool bFound = false;
	float Best = -1.0e9f;
	for (float Radius = PreferredDistance * 0.65f; Radius <= MaxDistance; Radius += 6.0f)
	{
		for (int32 Angle = 0; Angle < 360; Angle += 15)
		{
			const float Rad = FMath::DegreesToRadians(static_cast<float>(Angle));
			const int32 X = TargetX + FMath::RoundToInt(FMath::Cos(Rad) * Radius);
			const int32 Y = TargetY + FMath::RoundToInt(FMath::Sin(Rad) * Radius);
			const int32 Height = Terrain.SampleHeightCm(X, Y);
			if (Height < 300)
			{
				continue;
			}
			const float HeightPenalty = FMath::Abs(static_cast<float>(Height - TargetHeight)) * 0.35f;
			const float RadiusPenalty = FMath::Abs(Radius - PreferredDistance) * 0.8f;
			const float Score = -HeightPenalty - RadiusPenalty;
			if (!bFound || Score > Best)
			{
				bFound = true;
				Best = Score;
				OutX = X;
				OutY = Y;
			}
		}
	}
	return bFound;
}

struct FS28ShotTarget
{
	FString Name;
	int32 TargetX = 0;
	int32 TargetY = 0;
	int32 StandX = 0;
	int32 StandY = 0;
	float Yaw = 0.0f;
	float Pitch = 0.0f;
};

struct FS28ShotState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<ACameraActor> Camera;
	bool bAutoQuit = true;
	int32 Step = 0;
	int32 TargetIndex = 0;
	double NextStepSeconds = 0.0;
	TArray<FS28ShotTarget> Targets;
};

TSharedPtr<FS28ShotState> GS28ShotState;
FTSTicker::FDelegateHandle GS28ShotTicker;

void S28BuildTargets(FS28ShotState& State, USimSubsystem* Sim)
{
	FS28ShotTarget Forest;
	Forest.Name = TEXT("forest");
	Forest.TargetX = Sim->GetPlaySpawnTileX();
	Forest.TargetY = Sim->GetPlaySpawnTileY();
	if (!S28FindBiome(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 640, World::WorldGen::Biome::Forest,
	                  Forest.TargetX, Forest.TargetY))
	{
		Forest.TargetX = Sim->GetPlaySpawnTileX() + 140;
		Forest.TargetY = Sim->GetPlaySpawnTileY() + 60;
	}
	Forest.StandX = Forest.TargetX - 34;
	Forest.StandY = Forest.TargetY - 34;
	S28FindStand(Sim, Forest.TargetX, Forest.TargetY, 50.0f, 90.0f, Forest.StandX, Forest.StandY);
	Forest.Pitch = -10.0f;

	FS28ShotTarget Plains;
	Plains.Name = TEXT("plains");
	Plains.TargetX = Sim->GetPlaySpawnTileX();
	Plains.TargetY = Sim->GetPlaySpawnTileY();
	if (!S28FindBiome(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 640, World::WorldGen::Biome::Plains,
	                  Plains.TargetX, Plains.TargetY))
	{
		Plains.TargetX = Sim->GetPlaySpawnTileX() - 180;
		Plains.TargetY = Sim->GetPlaySpawnTileY() + 120;
	}
	Plains.StandX = Plains.TargetX - 30;
	Plains.StandY = Plains.TargetY - 30;
	S28FindStand(Sim, Plains.TargetX, Plains.TargetY, 30.0f, 60.0f, Plains.StandX, Plains.StandY);
	Plains.Pitch = -8.0f;

	FS28ShotTarget Desert;
	Desert.Name = TEXT("desert");
	Desert.TargetX = Sim->GetPlaySpawnTileX();
	Desert.TargetY = Sim->GetPlaySpawnTileY();
	if (!S28FindBiome(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 900, World::WorldGen::Biome::Desert,
	                  Desert.TargetX, Desert.TargetY))
	{
		Desert.TargetX = Sim->GetPlaySpawnTileX() + 500;
		Desert.TargetY = Sim->GetPlaySpawnTileY() - 420;
	}
	Desert.StandX = Desert.TargetX - 30;
	Desert.StandY = Desert.TargetY - 30;
	S28FindStand(Sim, Desert.TargetX, Desert.TargetY, 30.0f, 60.0f, Desert.StandX, Desert.StandY);
	Desert.Pitch = -8.0f;

	FS28ShotTarget Mountain;
	Mountain.Name = TEXT("mountain");
	Mountain.TargetX = Sim->GetPlaySpawnTileX();
	Mountain.TargetY = Sim->GetPlaySpawnTileY();
	S28FindMountain(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 700, Mountain.TargetX, Mountain.TargetY);
	Mountain.StandX = Mountain.TargetX - 130;
	Mountain.StandY = Mountain.TargetY - 130;
	S28FindStand(Sim, Mountain.TargetX, Mountain.TargetY, 130.0f, 180.0f, Mountain.StandX, Mountain.StandY);
	Mountain.Pitch = 4.0f;

	State.Targets = {Forest, Plains, Desert, Mountain};
	for (FS28ShotTarget& Target : State.Targets)
	{
		Target.Yaw = FMath::RadiansToDegrees(
		    FMath::Atan2(static_cast<float>(Target.TargetY - Target.StandY),
		                 static_cast<float>(Target.TargetX - Target.StandX)));
		UE_LOG(LogWorldS28, Display,
		       TEXT("[S28][TARGET] %s target=(%d,%d) stand=(%d,%d) yaw=%.1f pitch=%.1f"),
		       *Target.Name, Target.TargetX, Target.TargetY, Target.StandX, Target.StandY, Target.Yaw,
		       Target.Pitch);
	}
}

/** 运行时相机：机位固定在地形上方，A/B 两张图不会因为玩家下落/碰撞而漂移。 */
bool S28AimCamera(UWorld* World, FS28ShotState& State, USimSubsystem* Sim, const FS28ShotTarget& Target,
                  bool bMountain)
{
	if (World == nullptr || Sim == nullptr)
	{
		return false;
	}
	ACameraActor* Camera = State.Camera.Get();
	if (Camera == nullptr)
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Camera = World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, SpawnParams);
		if (Camera == nullptr)
		{
			return false;
		}
		Camera->GetCameraComponent()->SetFieldOfView(90.0f);
		Camera->GetCameraComponent()->SetConstraintAspectRatio(false);
		State.Camera = Camera;
	}
	const float StandGround = static_cast<float>(Sim->GetRuntime().GroundHeightCm(Target.StandX, Target.StandY));
	const float TargetGround = static_cast<float>(Sim->GetRuntime().GroundHeightCm(Target.TargetX, Target.TargetY));
	const bool bForest = Target.Name == TEXT("forest");
	const float Height = bMountain ? 3000.0f : (bForest ? 2200.0f : 1200.0f);
	const FVector Location(Target.StandX * 100.0f + 50.0f, Target.StandY * 100.0f + 50.0f, StandGround + Height);
	const float DX = static_cast<float>(Target.TargetX - Target.StandX) * 100.0f;
	const float DY = static_cast<float>(Target.TargetY - Target.StandY) * 100.0f;
	const float Distance = FMath::Max(100.0f, FMath::Sqrt(DX * DX + DY * DY));
	float Pitch = Target.Pitch;
	if (bMountain)
	{
		Pitch = FMath::RadiansToDegrees(FMath::Atan2(TargetGround - Location.Z, Distance));
	}
	Camera->SetActorLocationAndRotation(Location, FRotator(Pitch, Target.Yaw, 0.0f));
	if (APlayerController* PC = World->GetFirstPlayerController())
	{
		PC->SetViewTargetWithBlend(Camera, 0.0f);
	}
	UE_LOG(LogWorldS28, Display,
	       TEXT("[S28][CAM] %s loc=(%.0f,%.0f,%.0f) yaw=%.1f pitch=%.1f standGround=%.0f targetGround=%.0f"),
	       *Target.Name, Location.X, Location.Y, Location.Z, Target.Yaw, Pitch, StandGround, TargetGround);
	return true;
}

bool TickS28Shot(float DeltaSeconds)
{
	FS28ShotState* State = GS28ShotState.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		GS28ShotState.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(World->GetFirstPlayerController());
	AFactoryCharacter* Character = PC != nullptr ? Cast<AFactoryCharacter>(PC->GetPawn()) : nullptr;
	AFactoryWorldView* View = S28FindView(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady() || PC == nullptr || Character == nullptr || View == nullptr)
	{
		State->NextStepSeconds = Now + 0.5;
		return true;
	}
	UGameplayStatics::SetGamePaused(World, false);
	PC->CloseMenu();
	PC->SyncInputMode();
	if (UFactoryHUDWidget* Hud = PC->GetHudWidget())
	{
		Hud->RefreshFromSimulation();
	}
	if (State->Targets.Num() == 0)
	{
		S28BuildTargets(*State, Sim);
		if (State->Targets.Num() == 0)
		{
			GS28ShotState.Reset();
			return false;
		}
		State->NextStepSeconds = Now + 1.0;
		return true;
	}
	if (!State->Targets.IsValidIndex(State->TargetIndex))
	{
		const bool bQuit = State->bAutoQuit;
		if (ACameraActor* Camera = State->Camera.Get())
		{
			Camera->Destroy();
		}
		GS28ShotState.Reset();
		if (bQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.s28shot"));
		}
		return false;
	}
	const FS28ShotTarget& Target = State->Targets[State->TargetIndex];

	switch (State->Step)
	{
	case 0:
	{
		// 改前：S21/S24 低模道具 + S24 顶点色地表。
		S28ApplyRealistic(World, false);
		S28ApplyGroundPBR(World, false);
		S28PlacePlayer(World, PC, Character, Sim, Target.StandX, Target.StandY, Target.Yaw, Target.Pitch);
		const bool bMountain = Target.Name == TEXT("mountain");
		S28AimCamera(World, *State, Sim, Target, bMountain);
		View->RefreshSceneContent(/*bImmediate=*/true);
		State->NextStepSeconds = Now + 5.0;
		++State->Step;
		return true;
	}
	case 1:
		S28TakeScreenshot(FString::Printf(TEXT("S28_%02d_%s_before"), State->TargetIndex + 1, *Target.Name));
		State->NextStepSeconds = Now + 1.2;
		++State->Step;
		return true;
	case 2:
		// 改后：写实 HISM + 多层 PBR 地表（同机位、同 Seed、同窗口）。
		S28ApplyRealistic(World, true);
		S28ApplyGroundPBR(World, true);
		View->RefreshSceneContent(/*bImmediate=*/true);
		State->NextStepSeconds = Now + 2.6;
		++State->Step;
		return true;
	case 3:
		S28TakeScreenshot(FString::Printf(TEXT("S28_%02d_%s_after"), State->TargetIndex + 1, *Target.Name));
		State->NextStepSeconds = Now + 1.0;
		++State->Step;
		return true;
	default:
		++State->TargetIndex;
		State->Step = 0;
		// 下一组重新摆机位；目标循环到最后会走上面的越界分支退出。
		return true;
	}
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GS28AssetsCommand(
    TEXT("world.s28assets"),
    TEXT("S28: toggle curated realistic vegetation/rocks/ruins HISM. Usage: world.s28assets [0|1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bEnabled = Args.Num() == 0 || Args[0] != TEXT("0");
            S28ApplyRealistic(World, bEnabled);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS28GroundCommand(
    TEXT("world.s28ground"),
    TEXT("S28: toggle terrain material MI_GroundTerrain (PBR) / MI_GroundTerrainLegacy. Usage: world.s28ground [0|1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bPBR = Args.Num() == 0 || Args[0] != TEXT("0");
            S28ApplyGroundPBR(World, bPBR);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS28StatsCommand(
    TEXT("world.s28stats"),
    TEXT("S28: print curated realistic asset/instance counts and the active terrain material."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World) { S28LogStats(World); }));

static FAutoConsoleCommandWithWorldAndArgs GS28ShotCommand(
    TEXT("world.s28shot"),
    TEXT("S28: 4 x (before/after) 1920x1080 screenshots (forest/plains/desert/mountain). "
         "Usage: world.s28shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                UE_LOG(LogWorldS28, Error, TEXT("[S28][SHOT] no world"));
                return;
            }
            if (GS28ShotState.IsValid())
            {
                UE_LOG(LogWorldS28, Display, TEXT("[S28][SHOT] already running"));
                return;
            }
            TSharedPtr<FS28ShotState> State = MakeShared<FS28ShotState>();
            State->World = World;
            State->bAutoQuit = Args.Num() == 0 || Args[0] != TEXT("0");
            State->NextStepSeconds = FPlatformTime::Seconds() + 1.5;
            GS28ShotState = State;
            if (GS28ShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS28ShotTicker);
            }
            GS28ShotTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS28Shot), 0.05f);
            UE_LOG(LogWorldS28, Display, TEXT("[S28][SHOT] armed autoQuit=%d"), State->bAutoQuit ? 1 : 0);
        }));



