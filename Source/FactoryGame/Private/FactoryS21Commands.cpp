// world - S21 console commands: world.selfcheck / world.s21stats / world.s21shot.
//
// world.selfcheck [AutoQuit=0] [TimeoutSeconds=30]
//   Waits until the campaign world is actually running (runtime + possessed pawn
//   + terrain + lighting), then runs the 10 S21 preflight checks synchronously.
//   Prints "SELFCHECK: PASS (8/8)" or the failure list; exit code is handled by
//   the caller (-run=SelfCheck commandlet or world.quitdelay). With AutoQuit=1
//   the process exits 0/1 exactly like the commandlet.
//
// world.s21stats
//   One-line status of the same evidence (useful when a check fails).
//
// world.s21shot [AutoQuit=1]
//   3 x 1920x1080 screenshots (lighting / terrain blend / vegetation) into
//   Saved/Screenshots/S21; the packaging docs copy them to game/阶段/assets/S21.
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"

#include "CollisionQueryParams.h"
#include "Components/CapsuleComponent.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

#include "FactoryCharacter.h"
#include "FactoryFixedTerrain.h"
#include "FactoryTerrainMesh.h"
#include "FactoryHUDWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySceneLighting.h"
#include "FactoryTerrainMesh.h"
#include "FactoryWorldView.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"
#include "WorldSelfCheck.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS21, Display, All);

namespace
{

// ---------------------------------------------------------------------------
// shared helpers
// ---------------------------------------------------------------------------

bool S21IsSelfCheckReady(UWorld* World, FString* OutReason)
{
	auto Fail = [OutReason](const TCHAR* Reason)
	{
		if (OutReason != nullptr)
		{
			*OutReason = Reason;
		}
		return false;
	};
	if (World == nullptr)
	{
		return Fail(TEXT("no world"));
	}
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return Fail(TEXT("sim runtime not ready"));
	}
	AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(World->GetFirstPlayerController());
	if (PC == nullptr)
	{
		return Fail(TEXT("no AFactoryPlayerController"));
	}
	AFactoryCharacter* Character = Cast<AFactoryCharacter>(PC->GetPawn());
	if (Character == nullptr)
	{
		return Fail(TEXT("controller has no AFactoryCharacter pawn"));
	}
	AFactoryWorldView* View = nullptr;
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		View = *It;
		break;
	}
	if (View == nullptr || View->GetTerrainTriangleCount() <= 0)
	{
		return Fail(TEXT("terrain mesh not built yet"));
	}
	// S45 v2：自检必须跑在「地形已就绪」的稳定状态上——S44 起开局停在开始界面、世界是暂停的，
	// 地形窗口不会跟随玩家；即使解除暂停，窗口跟随 + 物理场景刷新也要至少一帧。这里等
	// 玩家周围 3×3 的复杂碰撞真的可查询（collisionChunks>=9）再跑检查，超时仍会判 FAIL。
	// 方案 B：固定大地图下 TerrainMesh 恒空（256 块地面全在 UFactoryFixedMapTerrain 上），
	// 「玩家周围 3×3 有复杂碰撞」这条判据改看 GetCollisionBlockCount()（radius0=1 → 期望 9）。
	// 判据强度不变，只是换了持有者；不这样做的话 fixedmap 模式永远卡在这条前置条件上。
	if (GetTerrainFixedMapEnabled() != 0)
	{
		UFactoryFixedMapTerrain* FixedTerrain = View->GetFixedTerrainComponent();
		if (FixedTerrain == nullptr)
		{
			return Fail(TEXT("fixed map terrain component missing"));
		}
		if (FixedTerrain->GetCollisionBlockCount() < 9)
		{
			// 还没建好：用与 WorldSelfCheck 同一条路径同步补建 radius0 这一圈（BuildNow 有 3 s 上限），
			// 然后如实报告仍是 <9，让外层重试（超时才算 FAIL）。
			const FVector BuildLocation = Character->GetActorLocation();
			const int32 BuildTileX = FMath::FloorToInt(BuildLocation.X / 100.0f);
			const int32 BuildTileY = FMath::FloorToInt(BuildLocation.Y / 100.0f);
			View->RebuildTerrain(Sim->GetRuntime().GetTerrain(), View->TerrainTilesPerSide, BuildTileX,
			                     BuildTileY);
			UE_LOG(LogWorldS21, Display,
			       TEXT("[S45][FIXEDMAP] selfcheck: collision blocks=%d/9 after rebuild at tile=(%d,%d)"),
			       FixedTerrain->GetCollisionBlockCount(), BuildTileX, BuildTileY);
			if (FixedTerrain->GetCollisionBlockCount() < 9)
			{
				return Fail(TEXT("fixed map collision blocks not ready (<9)"));
			}
		}
	}
	else if (UFactoryTerrainMeshComponent* NearMesh = View->GetTerrainMeshComponent())
	{
		if (NearMesh->GetCollisionChunkCount() < 9)
		{
			return Fail(TEXT("terrain collision chunks not ready (<9)"));
		}
	}
	else
	{
		return Fail(TEXT("no terrain mesh component"));
	}
	// async cook 完成后物理场景才会响应查询：用与第 7 项相同的向下射线确认「真的能命中」。
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(S21ReadyProbe), false, Character);
		const FVector Start = Character->GetActorLocation() + FVector(0.0f, 0.0f, 100.0f);
		FHitResult Hit;
		if (!World->LineTraceSingleByChannel(Hit, Start, Start - FVector(0.0f, 0.0f, 3000.0f),
		                                     ECC_Visibility, Params))
		{
			return Fail(TEXT("terrain collision not queryable yet (raycast misses)"));
		}
	}
	AFactorySceneLighting* Lighting = nullptr;
	for (TActorIterator<AFactorySceneLighting> It(World); It; ++It)
	{
		Lighting = *It;
		break;
	}
	if (Lighting == nullptr)
	{
		return Fail(TEXT("scene lighting actor not spawned yet"));
	}
	const float Half = Character->GetCapsuleComponent() != nullptr
	                       ? Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()
	                       : 96.0f;
	const int32 TileX = FMath::FloorToInt(Character->GetActorLocation().X / 100.0f);
	const int32 TileY = FMath::FloorToInt(Character->GetActorLocation().Y / 100.0f);
	const float Ground = static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
	const float Feet = Character->GetActorLocation().Z - Half;
	if (Feet < Ground - 200.0f || Feet > Ground + 800.0f)
	{
		return Fail(TEXT("pawn still settling (spawn/teleport in progress)"));
	}
	if (UFactoryHUDWidget* Hud = PC->GetHudWidget())
	{
		Hud->RefreshFromSimulation();
	}
	return true;
}

void S21TakeScreenshot(const FString& Name)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S21"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS21, Display, TEXT("[S21][SHOT] requested %s"), *Path);
}

bool S21PlacePlayer(UWorld* World, AFactoryPlayerController* PC, AFactoryCharacter* Character, USimSubsystem* Sim,
                 int32 TileX, int32 TileY, float Yaw, float Pitch)
{
	if (World == nullptr || PC == nullptr || Character == nullptr || Sim == nullptr)
	{
		return false;
	}
	// Stream the terrain window around the target BEFORE moving the pawn: otherwise
	// it can spawn into a hole, fall through, and the screenshot shows the underside
	// of the terrain (this happened in the first S21 shot run).
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		It->RebuildTerrain(Sim->GetRuntime().GetTerrain(), It->TerrainTilesPerSide, TileX, TileY);
		break;
	}
	const float Ground = static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
	const float Half = Character->GetCapsuleComponent() != nullptr
	                       ? Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()
	                       : 96.0f;
	// The render mesh uses a smoothed height (up to a few metres away from the sim
	// height on plateaus). Trace down onto the actual collision and stand on that,
	// otherwise the pawn can end up inside the hill and the screenshot shows the
	// underside of the terrain.
	float SurfaceZ = Ground;
	{
		FCollisionQueryParams Params;
		Params.AddIgnoredActor(Character);
		FHitResult Hit;
		const FVector Start(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, Ground + 6000.0f);
		const FVector End(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, Ground - 3000.0f);
		if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params))
		{
			SurfaceZ = Hit.ImpactPoint.Z;
		}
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
	return true;
}

void S21LogStats(UWorld* World)
{
	if (World == nullptr)
	{
		UE_LOG(LogWorldS21, Display, TEXT("[S21][STATS] world=null"));
		return;
	}
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(World->GetFirstPlayerController());
	AFactoryCharacter* Character = PC != nullptr ? Cast<AFactoryCharacter>(PC->GetPawn()) : nullptr;
	AFactoryWorldView* View = nullptr;
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		View = *It;
		break;
	}
	AFactorySceneLighting* Lighting = nullptr;
	for (TActorIterator<AFactorySceneLighting> It(World); It; ++It)
	{
		Lighting = *It;
		break;
	}
	const int32 TileX = Character != nullptr ? FMath::FloorToInt(Character->GetActorLocation().X / 100.0f) : 0;
	const int32 TileY = Character != nullptr ? FMath::FloorToInt(Character->GetActorLocation().Y / 100.0f) : 0;
	UE_LOG(LogWorldS21, Display,
	       TEXT("[S21][STATS] sim=%d machines=%d pipes=%d power=%d%% itemInstances=%d "
	            "terrainTri=%d lighting=%d hdri=%s input=%s cursor=%d"),
	       Sim != nullptr && Sim->IsRuntimeReady() ? 1 : 0,
	       Sim != nullptr ? Sim->GetMachineCount() : -1, Sim != nullptr ? Sim->GetPipeCount() : -1,
	       Sim != nullptr ? Sim->GetPowerSupplyPercent() : -1,
	       View != nullptr ? View->GetBeltItemInstanceCount() : -1,
	       View != nullptr ? View->GetTerrainTriangleCount() : -1, Lighting != nullptr ? 1 : 0,
	       Lighting != nullptr ? *Lighting->GetHdriDescription() : TEXT("none"),
	       PC != nullptr ? *PC->GetInputModeName() : TEXT("?"), PC != nullptr && PC->IsInputCursorVisible() ? 1 : 0);
	if (Character != nullptr)
	{
		UE_LOG(LogWorldS21, Display, TEXT("[S21][STATS] pawn tile=(%d,%d) loc=(%.0f,%.0f,%.0f)"),
		       TileX, TileY, Character->GetActorLocation().X, Character->GetActorLocation().Y,
		       Character->GetActorLocation().Z);
	}
}

// ---------------------------------------------------------------------------
// world.selfcheck
// ---------------------------------------------------------------------------
struct FS21SelfCheckState
{
	TWeakObjectPtr<UWorld> World;
	bool bAutoQuit = false;
	double StartSeconds = 0.0;
	double DeadlineSeconds = 0.0;
	double NextWaitLogSeconds = 0.0;
	bool bDone = false;
	bool bFailedToStart = false;
};

TSharedPtr<FS21SelfCheckState> GSelfCheckState;
FTSTicker::FDelegateHandle GSelfCheckTicker;

bool S21TickSelfCheck(float DeltaSeconds)
{
	FS21SelfCheckState* State = GSelfCheckState.Get();
	if (State == nullptr || State->bDone)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	const double Now = FPlatformTime::Seconds();

	FString Reason;
	if (!S21IsSelfCheckReady(World, &Reason))
	{
		if (Now < State->DeadlineSeconds)
		{
			if (Now >= State->NextWaitLogSeconds)
			{
				State->NextWaitLogSeconds = Now + 2.0;
				UE_LOG(LogWorldS21, Display, TEXT("[S21][SELFCHECK] waiting: %s"), *Reason);
			}
			return true;
		}
		State->bDone = true;
		UE_LOG(LogWorldS21, Error,
		       TEXT("[S21][SELFCHECK] SELFCHECK: FAIL (0/8) prerequisites not ready after %.0fs: %s"),
		       Now - State->StartSeconds, *Reason);
		GSelfCheckState.Reset();
		if (State->bAutoQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 1, TEXT("world.selfcheck"));
		}
		return false;
	}

	const World::Game::FSelfCheckReport Report = World::Game::RunWorldSelfCheck(World);
	World::Game::LogWorldSelfCheck(Report);
	State->bDone = true;
	GSelfCheckState.Reset();
	if (State->bAutoQuit)
	{
		FPlatformMisc::RequestExitWithStatus(true, Report.bPass ? 0 : 1, TEXT("world.selfcheck"));
	}
	return false;
}

// ---------------------------------------------------------------------------
// world.s21shot
// ---------------------------------------------------------------------------
struct FS21ShotState
{
	TWeakObjectPtr<UWorld> World;
	bool bAutoQuit = true;
	int32 Step = 0;
	double NextStepSeconds = 0.0;
};

TSharedPtr<FS21ShotState> GS21ShotState;
FTSTicker::FDelegateHandle GS21ShotTicker;

/** Picks a tile near TileX/TileY where two biome weights mix and the ground slopes. */
bool S21FindBiomeTransition(USimSubsystem* Sim, int32 CentreX, int32 CentreY, int32 MaxRadius,
                         int32& OutX, int32& OutY, float& OutScore)
{
	OutScore = 0.0f;
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	bool bFound = false;
	float Best = -1.0e9f;
	for (int32 DY = -MaxRadius; DY <= MaxRadius; DY += 4)
	{
		for (int32 DX = -MaxRadius; DX <= MaxRadius; DX += 4)
		{
			const int32 X = CentreX + DX;
			const int32 Y = CentreY + DY;
			const World::WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(X, Y);
			// Ignore ocean tiles: the terrain surface there is under water.
			if (Weights[World::WorldGen::Biome::Ocean] > 90)
			{
				continue;
			}
			const float Grass = Weights[World::WorldGen::Biome::Plains];
			const float Forest = Weights[World::WorldGen::Biome::Forest];
			const float Desert = Weights[World::WorldGen::Biome::Desert];
			// "mix" = second largest of the three surface biomes; a transition has > 45.
			float BestA = -1.0f;
			float BestB = -1.0f;
			for (float W : {Grass, Forest, Desert})
			{
				if (W > BestA)
				{
					BestB = BestA;
					BestA = W;
				}
				else if (W > BestB)
				{
					BestB = W;
				}
			}
			if (BestB < 45.0f)
			{
				continue;
			}
			const int32 H0 = Terrain.SampleHeightCm(X, Y);
			const int32 HX = Terrain.SampleHeightCm(X + 2, Y);
			const int32 HY = Terrain.SampleHeightCm(X, Y + 2);
			const int32 Slope = FMath::Max(FMath::Abs(HX - H0), FMath::Abs(HY - H0));
			if (Slope < 60)
			{
				continue;
			}
			const float Dist = FMath::Sqrt(static_cast<float>(DX * DX + DY * DY));
			const float Score = BestB + Slope * 0.5f - Dist * 0.12f;
			if (!bFound || Score > Best)
			{
				bFound = true;
				Best = Score;
				OutX = X;
				OutY = Y;
				OutScore = Score;
			}
		}
	}
	return bFound;
}

/** Picks the strongest forest tile near the player (for the vegetation screenshot). */
bool S21FindForestTile(USimSubsystem* Sim, int32 CentreX, int32 CentreY, int32 MaxRadius, int32& OutX,
                    int32& OutY)
{
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return false;
	}
	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	bool bFound = false;
	float Best = -1.0f;
	for (int32 DY = -MaxRadius; DY <= MaxRadius; DY += 5)
	{
		for (int32 DX = -MaxRadius; DX <= MaxRadius; DX += 5)
		{
			const World::WorldGen::BiomeWeights Weights =
			    Terrain.SampleBiomeWeights(CentreX + DX, CentreY + DY);
			const float Forest = Weights[World::WorldGen::Biome::Forest];
			const float Ocean = Weights[World::WorldGen::Biome::Ocean];
			const float Score = Forest - Ocean * 1.5f;
			if (Forest > 80.0f && (!bFound || Score > Best))
			{
				bFound = true;
				Best = Score;
				OutX = CentreX + DX;
				OutY = CentreY + DY;
			}
		}
	}
	return bFound;
}

bool TickS21Shot(float DeltaSeconds)
{
	FS21ShotState* State = GS21ShotState.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		GS21ShotState.Reset();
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
	if (Sim == nullptr || !Sim->IsRuntimeReady() || PC == nullptr || Character == nullptr)
	{
		State->NextStepSeconds = Now + 0.5;
		return true;
	}
	// Make sure the world is in game mode with a hidden cursor/crosshair.
	UGameplayStatics::SetGamePaused(World, false);
	PC->CloseMenu();
	PC->SyncInputMode();
	if (UFactoryHUDWidget* Hud = PC->GetHudWidget())
	{
		Hud->RefreshFromSimulation();
	}

	switch (State->Step)
	{
	case 0:
	{
		// 1) realistic lighting: stand ~20 m south of the starter factory, looking at
		//    it with the dusk sun/sky in frame (HDRI environment + atmosphere sky).
		const int32 ViewX = Sim->GetPlaySpawnTileX();
		const int32 ViewY = Sim->GetPlaySpawnTileY() - 20;
		const float Yaw = FMath::RadiansToDegrees(
		    FMath::Atan2(static_cast<float>(Sim->GetPlaySpawnTileY() - ViewY), static_cast<float>(Sim->GetPlaySpawnTileX() - ViewX)));
		if (UFactoryHUDWidget* Hud = PC->GetHudWidget())
		{
			Hud->DismissWelcome();
		}
		S21PlacePlayer(World, PC, Character, Sim, ViewX, ViewY, Yaw, 4.0f);
		State->NextStepSeconds = Now + 4.6;
		++State->Step;
		return true;
	}
	case 1:
		S21TakeScreenshot(TEXT("S21_01_realistic_lighting"));
		++State->Step;
		State->NextStepSeconds = Now + 1.2;
		return true;
	case 2:
	{
		// 2) terrain material blend: stand on a biome/slope transition.
		int32 TX = Sim->GetPlaySpawnTileX();
		int32 TY = Sim->GetPlaySpawnTileY();
		float Score = 0.0f;
		const bool bFound = S21FindBiomeTransition(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 260, TX, TY, Score);
		if (bFound)
		{
			const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
			const int32 H0 = Terrain.SampleHeightCm(TX, TY);
			// Stand on a nearby high point and look down at the transition, so the
			// screenshot shows the colour/height gradient instead of a close-up wall.
			int32 StandX = TX;
			int32 StandY = TY;
			int32 BestH = H0;
			for (int32 DY = -56; DY <= 56; DY += 4)
			{
				for (int32 DX = -56; DX <= 56; DX += 4)
				{
					const int32 DistTiles = FMath::Max(FMath::Abs(DX), FMath::Abs(DY));
					if (DistTiles < 12 || DistTiles > 56)
					{
						continue;
					}
					const int32 CandidateX = TX + DX;
					const int32 CandidateY = TY + DY;
					const int32 CandidateH = Terrain.SampleHeightCm(CandidateX, CandidateY);
					if (CandidateH > BestH)
					{
						BestH = CandidateH;
						StandX = CandidateX;
						StandY = CandidateY;
					}
				}
			}
			if (BestH < H0 + 150)
			{
				// No real vantage nearby: stand 25 m south-west and look at the target.
				StandX = TX - 20;
				StandY = TY - 20;
			}
			const float Yaw = FMath::RadiansToDegrees(
			    FMath::Atan2(static_cast<float>(TY - StandY), static_cast<float>(TX - StandX)));
			S21PlacePlayer(World, PC, Character, Sim, StandX, StandY, Yaw, -10.0f);
			UE_LOG(LogWorldS21, Display,
			       TEXT("[S21][SHOT] terrain transition target=(%d,%d) stand=(%d,%d) dh=%d score=%.1f"), TX,
			       TY, StandX, StandY, BestH - H0, Score);
		}
		State->NextStepSeconds = Now + 2.2;
		++State->Step;
		return true;
	}
	case 3:
		S21TakeScreenshot(TEXT("S21_02_terrain_blend"));
		++State->Step;
		State->NextStepSeconds = Now + 1.2;
		return true;
	case 4:
	{
		// 3) vegetation/props: stand in forest and look into it.
		int32 FX = Sim->GetPlaySpawnTileX();
		int32 FY = Sim->GetPlaySpawnTileY();
		if (S21FindForestTile(Sim, Sim->GetPlaySpawnTileX(), Sim->GetPlaySpawnTileY(), 300, FX, FY))
		{
			// Stand ~25 m away from the forest anchor and look at it.
			const int32 StandX = FX - 25;
			const int32 StandY = FY - 25;
			S21PlacePlayer(World, PC, Character, Sim, StandX, StandY, 45.0f, -6.0f);
			UE_LOG(LogWorldS21, Display, TEXT("[S21][SHOT] forest tile=(%d,%d)"), FX, FY);
		}
		State->NextStepSeconds = Now + 2.2;
		++State->Step;
		return true;
	}
	case 5:
		S21TakeScreenshot(TEXT("S21_03_vegetation_props"));
		++State->Step;
		State->NextStepSeconds = Now + 1.0;
		return true;
	default:
		break;
	}

	State->bAutoQuit = State->bAutoQuit;
	GS21ShotState.Reset();
	if (State->bAutoQuit)
	{
		FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.s21shot"));
	}
	return false;
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GSelfCheckCommand(
    TEXT("world.selfcheck"),
    TEXT("S21: run the 10 preflight self checks (input/pawn/mode/camera/ray/HUD/render/terrain/save/factory). "
         "Usage: world.selfcheck [AutoQuit=0] [TimeoutSeconds=30]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                UE_LOG(LogWorldS21, Error, TEXT("[S21][SELFCHECK] SELFCHECK: FAIL (0/8) no world"));
                return;
            }
            if (GSelfCheckState.IsValid())
            {
                UE_LOG(LogWorldS21, Display, TEXT("[S21][SELFCHECK] already running"));
                return;
            }
            // S45 v2：S44 起 -game 会停在开始界面（SetGamePaused(1)），自检原本在这种暂停状态里
            // 跑：地形窗口不跟随玩家、物理场景不刷新。先退出开始界面再等 readiness。
            if (AFactoryPlayerController* ArmingPC =
                    Cast<AFactoryPlayerController>(World->GetFirstPlayerController()))
            {
                ArmingPC->CloseMenu();
                ArmingPC->SyncInputMode();
            }
            TSharedPtr<FS21SelfCheckState> State = MakeShared<FS21SelfCheckState>();
            State->World = World;
            State->bAutoQuit = Args.Num() >= 1 && Args[0] != TEXT("0");
            State->StartSeconds = FPlatformTime::Seconds();
            const double Timeout = Args.Num() >= 2 ? FMath::Max(5.0, FCString::Atod(*Args[1])) : 30.0;
            State->DeadlineSeconds = State->StartSeconds + Timeout;
            State->NextWaitLogSeconds = State->StartSeconds + 1.0;
            GSelfCheckState = State;
            if (GSelfCheckTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GSelfCheckTicker);
            }
            GSelfCheckTicker = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateStatic(&S21TickSelfCheck), 0.1f);
            UE_LOG(LogWorldS21, Display, TEXT("[S21][SELFCHECK] armed (autoQuit=%d timeout=%.0fs)"),
                   State->bAutoQuit ? 1 : 0, Timeout);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS21StatsCommand(
    TEXT("world.s21stats"),
    TEXT("S21: print runtime evidence used by world.selfcheck."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World) { S21LogStats(World); }));

static FAutoConsoleCommandWithWorldAndArgs GS21ShotCommand(
    TEXT("world.s21shot"),
    TEXT("S21: capture 3 x 1920x1080 screenshots (lighting / terrain blend / vegetation). "
         "Usage: world.s21shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                UE_LOG(LogWorldS21, Error, TEXT("[S21][SHOT] no world"));
                return;
            }
            TSharedPtr<FS21ShotState> State = MakeShared<FS21ShotState>();
            State->World = World;
            State->bAutoQuit = Args.Num() == 0 || Args[0] != TEXT("0");
            State->NextStepSeconds = FPlatformTime::Seconds() + 1.5;
            // S21: vegetation only draws inside the scene-content window (default 48 m).
            // Screenshots need a wider window, like the existing world.vshot entries.
            for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
            {
                It->TerrainTilesPerSide = FMath::Max(It->TerrainTilesPerSide, 160);
                break;
            }
            GS21ShotState = State;
            if (GS21ShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS21ShotTicker);
            }
            GS21ShotTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS21Shot), 0.05f);
            UE_LOG(LogWorldS21, Display, TEXT("[S21][SHOT] armed autoQuit=%d"), State->bAutoQuit ? 1 : 0);
        }));
