// world - S29 高精度模型替换：运行时开关 / 逐资产统计 / 4 组同机位 A/B / L_World 植被 A/B。
//
// world.s29assets [0|1]    高精度植被/岩石 HISM 开关（关 = 回到 S28 写实集；位置/种类仍确定性）
// world.s29stats           逐资产 kind/网格/LOD/三角数/实例数 + 场景内容统计
// world.s29shot [Auto=1]   绿林/松林/沙漠/山地 各一组「S28 写实 vs S29 高精」同机位 1920×1080 截图
// world.s29perf [Target=0] [Frames=600]
//                          在同机位下先量 S28 写实、再量 S29 高精的 L_World 帧时间（植被成本 A/B）
//
// 机位算法照抄 FactoryS28Commands.cpp（同一份代码复制），保证与 S28 截图完全同机位；
// 两处若要改必须同步（报告 §5 R-S29-6 记了这个重复）。
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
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

DEFINE_LOG_CATEGORY_STATIC(LogWorldS29, Display, All);

namespace
{

const TCHAR* const S29ShotDir = TEXT("S29");
constexpr int32 S29ShotTilesPerSide = 256;

AFactoryWorldView* S29FindView(UWorld* World)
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

/** bRealistic / bHighPoly 合成三档：低模 / S28 写实 / S29 高精。 */
void S29ApplyRealism(UWorld* World, bool bRealistic, bool bHighPoly)
{
	AFactoryWorldView* View = S29FindView(World);
	UFactorySceneContentView* Content = View != nullptr ? View->GetSceneContent() : nullptr;
	if (View == nullptr || Content == nullptr)
	{
		UE_LOG(LogWorldS29, Warning, TEXT("[S29] assets: no scene content"));
		return;
	}
	Content->SetRealisticAssetsEnabled(bRealistic);
	Content->SetHighPolyAssetsEnabled(bHighPoly);
	View->RefreshSceneContent(/*bImmediate=*/true);
	UE_LOG(LogWorldS29, Display,
	       TEXT("[S29] realistic=%d highPoly=%d realInstances=%d hpInstances=%d hpAssets=%d meshes=%d "
	            "contentProps=%d"),
	       bRealistic ? 1 : 0, bHighPoly ? 1 : 0, Content->GetRealisticInstanceCount(),
	       Content->GetHighPolyInstanceCount(), Content->GetHighPolyAssetCount(),
	       Content->GetRealisticMeshCount(), Content->GetPropInstanceCount());
}

/** 清单第 1 项：距离 LOD —— world.lod [0|1] [NearTiles] [FarTiles]。 */
void S29ApplyLod(UWorld* World, bool bEnabled, int32 NearTiles, int32 FarTiles)
{
	AFactoryWorldView* View = S29FindView(World);
	UFactorySceneContentView* Content = View != nullptr ? View->GetSceneContent() : nullptr;
	if (View == nullptr || Content == nullptr)
	{
		UE_LOG(LogWorldS29, Warning, TEXT("[LOD] no scene content"));
		return;
	}
	Content->ConfigureDistanceLod(NearTiles, FarTiles);
	Content->SetDistanceLodEnabled(bEnabled);
	View->RefreshSceneContent(/*bImmediate=*/true);
	UE_LOG(LogWorldS29, Display,
	       TEXT("[LOD] enabled=%d near=%dm far=%dm high=%d low=%d"),
	       bEnabled ? 1 : 0, Content->GetLodNearTiles(), Content->GetLodFarTiles(),
	       Content->GetLodHighInstances(), Content->GetLodLowInstances());
}

void S29LogStats(UWorld* World)
{
	AFactoryWorldView* View = S29FindView(World);
	UFactorySceneContentView* Content = View != nullptr ? View->GetSceneContent() : nullptr;
	if (View == nullptr || Content == nullptr)
	{
		UE_LOG(LogWorldS29, Error, TEXT("[S29][STATS] scene content unavailable"));
		return;
	}
	UE_LOG(LogWorldS29, Display,
	       TEXT("[S29][STATS] realEnabled=%d hpEnabled=%d hpAssets=%d hpInstances=%d realInstances=%d "
	            "realMeshes=%d legacyProps=%d nodes=%d terrainMat=%d window=%d"),
	       Content->IsRealisticAssetsEnabled() ? 1 : 0, Content->IsHighPolyAssetsEnabled() ? 1 : 0,
	       Content->GetHighPolyAssetCount(), Content->GetHighPolyInstanceCount(),
	       Content->GetRealisticInstanceCount(), Content->GetRealisticMeshCount(),
	       Content->GetPropInstanceCount(), Content->GetNodeInstanceCount(),
	       View->HasTerrainMeshMaterial() ? 1 : 0, View->TerrainTilesPerSide);
	Content->LogHighPolySummary();
	Content->LogSummary();
}

void S29TakeScreenshot(const FString& Name, bool bShowUI = false)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), S29ShotDir);
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, bShowUI, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS29, Display, TEXT("[S29][SHOT] requested %s"), *Path);
}

/** 把玩家放到 (TileX,TileY)，相机朝向 Yaw/Pitch；先重建地形窗口，再落到碰撞面。 */
bool S29PlacePlayer(UWorld* World, AFactoryPlayerController* PC, AFactoryCharacter* Character, USimSubsystem* Sim,
                    int32 TileX, int32 TileY, float Yaw, float Pitch)
{
	if (World == nullptr || PC == nullptr || Character == nullptr || Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	AFactoryWorldView* View = S29FindView(World);
	if (View != nullptr)
	{
		View->TerrainTilesPerSide = FMath::Max(View->TerrainTilesPerSide, S29ShotTilesPerSide);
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
	UE_LOG(LogWorldS29, Display, TEXT("[S29][CAM] tile=(%d,%d) loc=(%.0f,%.0f,%.0f) yaw=%.1f pitch=%.1f"),
	       TileX, TileY, Location.X, Location.Y, Location.Z, Yaw, Pitch);
	return true;
}

bool S29FindBiome(USimSubsystem* Sim, int32 CenterX, int32 CenterY, int32 Radius,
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
			// 只取海平面以上的取景点：低于 3 m 的树/草会落进水里（S28 第一次截图就是这样）。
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

bool S29FindMountain(USimSubsystem* Sim, int32 CenterX, int32 CenterY, int32 Radius, int32& OutX, int32& OutY)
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
	UE_LOG(LogWorldS29, Display, TEXT("[S29][FIND] mountain tile=(%d,%d) height=%d"), OutX, OutY, BestHeight);
	return BestHeight > 4000;
}

/** 松林取景：森林权重够高、且地面在 30 m（松线）以上、50 m 雪线以下 —— 正好是 S29 放 PINE_HP 的高度带。 */
bool S29FindPineForest(USimSubsystem* Sim, int32 CenterX, int32 CenterY, int32 Radius, int32& OutX, int32& OutY)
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
			const int32 Height = Terrain.SampleHeightCm(X, Y);
			if (Height < 3000 || Height > 5000)
			{
				continue;
			}
			const float Forest = static_cast<float>(Weights[World::WorldGen::Biome::Forest]);
			if (Forest < 45.0f)
			{
				continue;
			}
			float Score = Forest - FMath::Abs(static_cast<float>(Height) - 3800.0f) * 0.02f;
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
	UE_LOG(LogWorldS29, Display, TEXT("[S29][FIND] pine forest tile=(%d,%d) score=%.1f found=%d"), OutX, OutY,
	       Best, bFound ? 1 : 0);
	return bFound;
}

/** 在目标周围找一块海平面以上、高度接近目标的站位（避免相机落进水里/悬崖）。 */
bool S29FindStand(USimSubsystem* Sim, int32 TargetX, int32 TargetY, float PreferredDistance,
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

struct FS29ShotTarget
{
	FString Name;
	int32 TargetX = 0;
	int32 TargetY = 0;
	int32 StandX = 0;
	int32 StandY = 0;
	float Yaw = 0.0f;
	float Pitch = 0.0f;
	float CameraHeight = 1200.0f;
	bool bFramePeak = false;
};

struct FS29ShotState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<ACameraActor> Camera;
	bool bAutoQuit = true;
	int32 Step = 0;
	int32 TargetIndex = 0;
	double NextStepSeconds = 0.0;
	TArray<FS29ShotTarget> Targets;
};

TSharedPtr<FS29ShotState> GS29ShotState;
FTSTicker::FDelegateHandle GS29ShotTicker;

void S29BuildTargets(FS29ShotState& State, USimSubsystem* Sim)
{
	FS29ShotTarget Forest;
	Forest.Name = TEXT("forest");
	Forest.TargetX = Sim->GetPlaySpawnTileX();
	Forest.TargetY = Sim->GetPlaySpawnTileY();
	if (!S29FindBiome(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 640, World::WorldGen::Biome::Forest,
	                  Forest.TargetX, Forest.TargetY))
	{
		Forest.TargetX = Sim->GetPlaySpawnTileX() + 140;
		Forest.TargetY = Sim->GetPlaySpawnTileY() + 60;
	}
	Forest.StandX = Forest.TargetX - 34;
	Forest.StandY = Forest.TargetY - 34;
	S29FindStand(Sim, Forest.TargetX, Forest.TargetY, 50.0f, 90.0f, Forest.StandX, Forest.StandY);
	Forest.Pitch = -10.0f;
	Forest.CameraHeight = 2200.0f;

	FS29ShotTarget Pine;
	Pine.Name = TEXT("pine");
	Pine.TargetX = Sim->GetPlaySpawnTileX();
	Pine.TargetY = Sim->GetPlaySpawnTileY();
	if (!S29FindPineForest(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 700, Pine.TargetX, Pine.TargetY))
	{
		// 找不到 30–50 m 的森林带就退到最高峰（峰顶一定在松线以上）
		S29FindMountain(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 700, Pine.TargetX, Pine.TargetY);
	}
	Pine.StandX = Pine.TargetX - 40;
	Pine.StandY = Pine.TargetY - 40;
	S29FindStand(Sim, Pine.TargetX, Pine.TargetY, 45.0f, 80.0f, Pine.StandX, Pine.StandY);
	Pine.Pitch = -12.0f;
	Pine.CameraHeight = 1600.0f;

	FS29ShotTarget Desert;
	Desert.Name = TEXT("desert");
	Desert.TargetX = Sim->GetPlaySpawnTileX();
	Desert.TargetY = Sim->GetPlaySpawnTileY();
	if (!S29FindBiome(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 900, World::WorldGen::Biome::Desert,
	                  Desert.TargetX, Desert.TargetY))
	{
		Desert.TargetX = Sim->GetPlaySpawnTileX() + 500;
		Desert.TargetY = Sim->GetPlaySpawnTileY() - 420;
	}
	Desert.StandX = Desert.TargetX - 30;
	Desert.StandY = Desert.TargetY - 30;
	S29FindStand(Sim, Desert.TargetX, Desert.TargetY, 30.0f, 60.0f, Desert.StandX, Desert.StandY);
	Desert.Pitch = -8.0f;
	Desert.CameraHeight = 1200.0f;

	FS29ShotTarget Mountain;
	Mountain.Name = TEXT("mountain");
	Mountain.TargetX = Sim->GetPlaySpawnTileX();
	Mountain.TargetY = Sim->GetPlaySpawnTileY();
	S29FindMountain(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 700, Mountain.TargetX, Mountain.TargetY);
	Mountain.StandX = Mountain.TargetX - 130;
	Mountain.StandY = Mountain.TargetY - 130;
	S29FindStand(Sim, Mountain.TargetX, Mountain.TargetY, 130.0f, 180.0f, Mountain.StandX, Mountain.StandY);
	Mountain.Pitch = 4.0f;
	Mountain.CameraHeight = 3000.0f;
	Mountain.bFramePeak = true;

	State.Targets = {Forest, Pine, Desert, Mountain};
	for (FS29ShotTarget& Target : State.Targets)
	{
		Target.Yaw = FMath::RadiansToDegrees(
		    FMath::Atan2(static_cast<float>(Target.TargetY - Target.StandY),
		                 static_cast<float>(Target.TargetX - Target.StandX)));
		UE_LOG(LogWorldS29, Display,
		       TEXT("[S29][TARGET] %s target=(%d,%d) stand=(%d,%d) yaw=%.1f pitch=%.1f h=%.0f"),
		       *Target.Name, Target.TargetX, Target.TargetY, Target.StandX, Target.StandY, Target.Yaw,
		       Target.Pitch, Target.CameraHeight);
	}
}

/** 运行时相机：机位固定在地形上方，S28/S29 两张图不会因为玩家下落/碰撞而漂移。 */
bool S29AimCamera(UWorld* World, TWeakObjectPtr<ACameraActor>& CameraRef, USimSubsystem* Sim,
                  const FS29ShotTarget& Target)
{
	if (World == nullptr || Sim == nullptr)
	{
		return false;
	}
	ACameraActor* Camera = CameraRef.Get();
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
		CameraRef = Camera;
	}
	const float StandGround = static_cast<float>(Sim->GetRuntime().GroundHeightCm(Target.StandX, Target.StandY));
	const float TargetGround = static_cast<float>(Sim->GetRuntime().GroundHeightCm(Target.TargetX, Target.TargetY));
	const FVector Location(Target.StandX * 100.0f + 50.0f, Target.StandY * 100.0f + 50.0f,
	                       StandGround + Target.CameraHeight);
	const float DX = static_cast<float>(Target.TargetX - Target.StandX) * 100.0f;
	const float DY = static_cast<float>(Target.TargetY - Target.StandY) * 100.0f;
	const float Distance = FMath::Max(100.0f, FMath::Sqrt(DX * DX + DY * DY));
	float Pitch = Target.Pitch;
	if (Target.bFramePeak)
	{
		Pitch = FMath::RadiansToDegrees(FMath::Atan2(TargetGround - Location.Z, Distance));
	}
	Camera->SetActorLocationAndRotation(Location, FRotator(Pitch, Target.Yaw, 0.0f));
	if (APlayerController* PC = World->GetFirstPlayerController())
	{
		PC->SetViewTargetWithBlend(Camera, 0.0f);
	}
	UE_LOG(LogWorldS29, Display,
	       TEXT("[S29][CAM] %s loc=(%.0f,%.0f,%.0f) yaw=%.1f pitch=%.1f standGround=%.0f targetGround=%.0f"),
	       *Target.Name, Location.X, Location.Y, Location.Z, Target.Yaw, Pitch, StandGround, TargetGround);
	return true;
}

bool TickS29Shot(float DeltaSeconds)
{
	FS29ShotState* State = GS29ShotState.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		GS29ShotState.Reset();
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
	AFactoryWorldView* View = S29FindView(World);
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
		S29BuildTargets(*State, Sim);
		if (State->Targets.Num() == 0)
		{
			GS29ShotState.Reset();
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
		GS29ShotState.Reset();
		if (bQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.s29shot"));
		}
		return false;
	}
	const FS29ShotTarget& Target = State->Targets[State->TargetIndex];

	switch (State->Step)
	{
	case 0:
	{
		// 改前：S28 写实集（同 Seed/同密度/同地表材质，只把资产换成 S28）。
		S29ApplyRealism(World, /*bRealistic=*/true, /*bHighPoly=*/false);
		S29PlacePlayer(World, PC, Character, Sim, Target.StandX, Target.StandY, Target.Yaw, Target.Pitch);
		S29AimCamera(World, State->Camera, Sim, Target);
		View->RefreshSceneContent(/*bImmediate=*/true);
		State->NextStepSeconds = Now + 5.0;
		++State->Step;
		return true;
	}
	case 1:
		S29TakeScreenshot(FString::Printf(TEXT("S29_%02d_%s_s28"), State->TargetIndex + 1, *Target.Name));
		State->NextStepSeconds = Now + 1.2;
		++State->Step;
		return true;
	case 2:
		// 改后：S29 高精度集（4 级 LOD、4K、真 alpha 叶片）。机位/种子/地表材质一行没动。
		S29ApplyRealism(World, /*bRealistic=*/true, /*bHighPoly=*/true);
		View->RefreshSceneContent(/*bImmediate=*/true);
		// 4K 贴图 + 千万面网格：多给一点流式加载时间，否则会拍到半张模糊贴图。
		State->NextStepSeconds = Now + 6.0;
		++State->Step;
		return true;
	case 3:
		S29TakeScreenshot(FString::Printf(TEXT("S29_%02d_%s_s29"), State->TargetIndex + 1, *Target.Name));
		State->NextStepSeconds = Now + 1.0;
		++State->Step;
		return true;
	default:
		++State->TargetIndex;
		State->Step = 0;
		return true;
	}
}

// ---- world.s29perf：L_World 植被成本 A/B（先 S28 集，再 S29 集，同机位）----
struct FS29PerfState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<ACameraActor> Camera;
	bool bAutoQuit = true;
	int32 TargetIndex = 0;
	int32 Mode = 0;   // 0 = S28 写实集；1 = S29 高精集
	int32 Frames = 600;
	int32 Warmup = 120;
	int32 Phase = 0;  // 0 摆机位/切档, 1 等稳定, 2 采样
	int32 Collected = 0;
	double LastFrameSeconds = 0.0;
	double NextPhaseSeconds = 0.0;
	TArray<double> FrameMs;
	TArray<FS29ShotTarget> Targets;
};

TSharedPtr<FS29PerfState> GS29PerfState;
FTSTicker::FDelegateHandle GS29PerfTicker;

void S29LogFrameStats(const TArray<double>& Samples, int32 Mode)
{
	if (Samples.Num() == 0)
	{
		UE_LOG(LogWorldS29, Error, TEXT("[S29][PERF] no samples"));
		return;
	}
	double Sum = 0.0;
	for (const double Value : Samples)
	{
		Sum += Value;
	}
	TArray<double> Sorted = Samples;
	Sorted.Sort();
	const double Avg = Sum / static_cast<double>(Samples.Num());
	const int32 P95Index = FMath::Clamp(static_cast<int32>(Sorted.Num() * 0.95), 0, Sorted.Num() - 1);
	UE_LOG(LogWorldS29, Display,
	       TEXT("[S29][PERF] mode=%d samples=%d avg_frame_ms=%.3f fps=%.2f p50_ms=%.3f p95_ms=%.3f"),
	       Mode, Samples.Num(), Avg, Avg > 0.0 ? 1000.0 / Avg : 0.0, Sorted[Sorted.Num() / 2], Sorted[P95Index]);
}

bool TickS29Perf(float DeltaSeconds)
{
	FS29PerfState* State = GS29PerfState.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		GS29PerfState.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(World->GetFirstPlayerController());
	AFactoryCharacter* Character = PC != nullptr ? Cast<AFactoryCharacter>(PC->GetPawn()) : nullptr;
	AFactoryWorldView* View = S29FindView(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady() || PC == nullptr || Character == nullptr || View == nullptr)
	{
		State->NextPhaseSeconds = Now + 0.5;
		return true;
	}
	if (State->Targets.Num() == 0)
	{
		FS29ShotState Temp;
		S29BuildTargets(Temp, Sim);
		State->Targets = Temp.Targets;
		State->TargetIndex = FMath::Clamp(State->TargetIndex, 0, FMath::Max(0, State->Targets.Num() - 1));
		State->NextPhaseSeconds = Now + 1.0;
		return true;
	}
	if (!State->Targets.IsValidIndex(State->TargetIndex))
	{
		GS29PerfState.Reset();
		return false;
	}
	const FS29ShotTarget& Target = State->Targets[State->TargetIndex];

	if (State->Phase == 0)
	{
		UGameplayStatics::SetGamePaused(World, false);
		PC->CloseMenu();
		PC->SyncInputMode();
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("t.MaxFPS 0"));
			GEngine->Exec(World, TEXT("r.VSync 0"));
		}
		S29ApplyRealism(World, /*bRealistic=*/true, /*bHighPoly=*/State->Mode == 1);
		S29PlacePlayer(World, PC, Character, Sim, Target.StandX, Target.StandY, Target.Yaw, Target.Pitch);
		S29AimCamera(World, State->Camera, Sim, Target);
		View->RefreshSceneContent(/*bImmediate=*/true);
		State->FrameMs.Reset();
		State->Collected = 0;
		State->Phase = 1;
		State->NextPhaseSeconds = Now + 3.0;
		UE_LOG(LogWorldS29, Display, TEXT("[S29][PERF] mode=%d target=%s camera armed"), State->Mode,
		       *Target.Name);
		return true;
	}
	if (State->Phase == 1)
	{
		if (Now >= State->NextPhaseSeconds)
		{
			State->Phase = 2;
			State->LastFrameSeconds = 0.0;
			UE_LOG(LogWorldS29, Display, TEXT("[S29][PERF] mode=%d sampling %d frames (warmup %d)"),
			       State->Mode, State->Frames, State->Warmup);
		}
		return true;
	}
	// Phase 2: 采样
	if (State->LastFrameSeconds > 0.0)
	{
		const double Ms = (Now - State->LastFrameSeconds) * 1000.0;
		if (Ms > 0.0 && Ms < 1000.0)
		{
			State->FrameMs.Add(Ms);
		}
	}
	State->LastFrameSeconds = Now;
	if (State->FrameMs.Num() < State->Warmup + State->Frames)
	{
		return true;
	}
	TArray<double> Measured;
	for (int32 Index = State->Warmup; Index < State->FrameMs.Num(); ++Index)
	{
		Measured.Add(State->FrameMs[Index]);
	}
	S29LogFrameStats(Measured, State->Mode);
	if (State->Mode == 0)
	{
		State->Mode = 1;
		State->Phase = 0;
		State->NextPhaseSeconds = Now + 1.0;
		return true;
	}
	const bool bQuit = State->bAutoQuit;
	if (ACameraActor* Camera = State->Camera.Get())
	{
		Camera->Destroy();
	}
	GS29PerfState.Reset();
	if (bQuit)
	{
		FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.s29perf"));
	}
	return false;
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GS29AssetsCommand(
    TEXT("world.s29assets"),
    TEXT("S29: toggle the high-poly (4-LOD, 4K, real-alpha) vegetation/rock set. Usage: world.s29assets [0|1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bEnabled = Args.Num() == 0 || Args[0] != TEXT("0");
            S29ApplyRealism(World, /*bRealistic=*/true, bEnabled);
        }));

static FAutoConsoleCommandWithWorldAndArgs GLodCommand(
    TEXT("world.lod"),
    TEXT("LOD transition: near camera high-poly, far low-poly, dithered band between. "
         "Usage: world.lod [0|1] [NearTiles=48] [FarTiles=160]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bEnabled = Args.Num() == 0 || Args[0] != TEXT("0");
            const int32 Near = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 48;
            const int32 Far = Args.Num() > 2 ? FCString::Atoi(*Args[2]) : 160;
            S29ApplyLod(World, bEnabled, Near, Far);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS29StatsCommand(
    TEXT("world.s29stats"),
    TEXT("S29: per-asset high-poly stats (kind/mesh/LOD/triangles/instances) plus the content summary."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World) { S29LogStats(World); }));

static FAutoConsoleCommandWithWorldAndArgs GS29ShotCommand(
    TEXT("world.s29shot"),
    TEXT("S29: 4 x (S28 set vs S29 set) 1920x1080 same-camera screenshots (forest/pine/desert/mountain). "
         "Usage: world.s29shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                UE_LOG(LogWorldS29, Error, TEXT("[S29][SHOT] no world"));
                return;
            }
            if (GS29ShotState.IsValid())
            {
                UE_LOG(LogWorldS29, Display, TEXT("[S29][SHOT] already running"));
                return;
            }
            TSharedPtr<FS29ShotState> State = MakeShared<FS29ShotState>();
            State->World = World;
            State->bAutoQuit = Args.Num() == 0 || Args[0] != TEXT("0");
            State->NextStepSeconds = FPlatformTime::Seconds() + 1.5;
            GS29ShotState = State;
            if (GS29ShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS29ShotTicker);
            }
            GS29ShotTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS29Shot), 0.05f);
            UE_LOG(LogWorldS29, Display, TEXT("[S29][SHOT] armed autoQuit=%d"), State->bAutoQuit ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS29PerfCommand(
    TEXT("world.s29perf"),
    TEXT("S29: L_World vegetation cost A/B at one fixed camera (S28 set then S29 set). "
         "Usage: world.s29perf [TargetIndex=0] [Frames=600] [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                UE_LOG(LogWorldS29, Error, TEXT("[S29][PERF] no world"));
                return;
            }
            if (GS29PerfState.IsValid())
            {
                UE_LOG(LogWorldS29, Display, TEXT("[S29][PERF] already running"));
                return;
            }
            TSharedPtr<FS29PerfState> State = MakeShared<FS29PerfState>();
            State->World = World;
            State->TargetIndex = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 0;
            State->Frames = Args.Num() > 1 ? FMath::Max(60, FCString::Atoi(*Args[1])) : 600;
            State->bAutoQuit = Args.Num() <= 2 || Args[2] != TEXT("0");
            State->NextPhaseSeconds = FPlatformTime::Seconds() + 1.5;
            GS29PerfState = State;
            if (GS29PerfTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS29PerfTicker);
            }
            GS29PerfTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS29Perf), 0.0f);
            UE_LOG(LogWorldS29, Display, TEXT("[S29][PERF] armed target=%d frames=%d autoQuit=%d"),
                   State->TargetIndex, State->Frames, State->bAutoQuit ? 1 : 0);
        }));
