// world - S21 headless self check commandlet (-run=SelfCheck).
#include "SelfCheckCommandlet.h"

#include "FactorySim/Core/World/SeededAnchor.h"

#include "WorldSelfCheck.h"

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"

#include "FactoryCharacter.h"
#include "FactoryPlayerController.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldSelfCheckCmdlet, Display, All);

namespace
{
int32 GS21CommandletWorldCounter = 0;

/**
 * Creates a transient EWorldType::Game world through a standalone UGameInstance
 * so world subsystems (USimSubsystem), the configured GameMode (Clean start)
 * and the scene actors all exist exactly like in a real -game process.
 */
UWorld* CreateStandaloneGameWorld(UGameInstance*& OutGameInstance)
{
	OutGameInstance = nullptr;
	const FString PackageName =
	    FString::Printf(TEXT("/Temp/S21SelfCheckWorld_%d"), ++GS21CommandletWorldCounter);
	UPackage* Package = CreatePackage(*PackageName);
	if (Package == nullptr)
	{
		return nullptr;
	}
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	if (GameInstance == nullptr)
	{
		return nullptr;
	}
	GameInstance->InitializeStandalone(FName(*PackageName), Package);
	UWorld* World = GameInstance->GetWorld();
	if (World == nullptr)
	{
		return nullptr;
	}
	OutGameInstance = GameInstance;
	return World;
}

AFactoryCharacter* SpawnSelfCheckPlayer(UWorld* World, const FVector& SpawnLocation)
{
	UGameInstance* GameInstance = World->GetGameInstance();
	if (GameInstance == nullptr)
	{
		UE_LOG(LogWorldSelfCheckCmdlet, Error, TEXT("[S21][SELFCHECK] no game instance"));
		return nullptr;
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	// Deferred spawn so the local-controller flag/input are in place before BeginPlay.
	AFactoryPlayerController* PC = World->SpawnActorDeferred<AFactoryPlayerController>(
	    AFactoryPlayerController::StaticClass(), FTransform::Identity, nullptr, nullptr,
	    ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (PC == nullptr)
	{
		UE_LOG(LogWorldSelfCheckCmdlet, Error, TEXT("[S21][SELFCHECK] failed to spawn player controller"));
		return nullptr;
	}
	PC->SetAsLocalPlayerController();
	PC->InitInputSystem();
	PC->SpawnPlayerCameraManager();
	PC->FinishSpawning(FTransform::Identity);

	AFactoryCharacter* Character =
	    World->SpawnActor<AFactoryCharacter>(AFactoryCharacter::StaticClass(), FTransform(SpawnLocation),
	                                         SpawnParams);
	if (Character == nullptr)
	{
		UE_LOG(LogWorldSelfCheckCmdlet, Error, TEXT("[S21][SELFCHECK] failed to spawn character"));
		return nullptr;
	}
	PC->Possess(Character);
	PC->SetViewTarget(Character);
	// Without a ULocalPlayer, PawnClientRestart never runs, so the character's
	// Turn/LookUp/MoveForward BindAxis calls would be missing. Bind them onto the
	// controller's input component explicitly: this is exactly the same function a
	// real local player runs, so check 4 still tests the real input path.
	if (PC->InputComponent != nullptr)
	{
		Character->SetupPlayerInputComponent(PC->InputComponent);
	}
	UE_LOG(LogWorldSelfCheckCmdlet, Display,
	       TEXT("[S21][SELFCHECK] headless player: pc=%s pawn=%s local=%d playerInput=%d cameraMgr=%d"),
	       *PC->GetName(), *Character->GetName(), PC->IsLocalController() ? 1 : 0,
	       PC->PlayerInput != nullptr ? 1 : 0, PC->PlayerCameraManager != nullptr ? 1 : 0);
	return Character;
}

} // namespace

USelfCheckCommandlet::USelfCheckCommandlet(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer)
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
	ShowErrorCount = true;
	UseCommandletResultAsExitCode = true;
}

int32 USelfCheckCommandlet::Main(const FString& Params)
{
	UE_LOG(LogWorldSelfCheckCmdlet, Display, TEXT("[S21][SELFCHECK] -run=SelfCheck starting (params='%s')"),
	       *Params);

	UGameInstance* GameInstance = nullptr;
	UWorld* World = CreateStandaloneGameWorld(GameInstance);
	if (World == nullptr)
	{
		UE_LOG(LogWorldSelfCheckCmdlet, Error,
		       TEXT("[S21][SELFCHECK] SELFCHECK: FAIL (0/8) could not create a standalone game world"));
		return 1;
	}

	World->SetGameMode(FURL());
	if (World->GetAuthGameMode() == nullptr)
	{
		UE_LOG(LogWorldSelfCheckCmdlet, Error,
		       TEXT("[S21][SELFCHECK] SELFCHECK: FAIL (0/8) no game mode (GlobalDefaultGameMode?)"));
		World->DestroyWorld(false);
		return 1;
	}
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();

	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogWorldSelfCheckCmdlet, Error, TEXT("[S21][SELFCHECK] sim runtime not initialized"));
	}

	// Spawn the player on the seeded anchor (S43：PlaySetup 已删；无锚点时回落 kSeededFallbackTileX/Y)。
	int32 PlayerTileX = World::Game::kSeededFallbackTileX;
	int32 PlayerTileY = World::Game::kSeededFallbackTileY;
	if (Sim != nullptr)
	{
		Sim->GetSpawnAnchorTile(PlayerTileX, PlayerTileY); // S42: seeded anchor
	}
	float GroundZ = 0.0f;
	if (Sim != nullptr && Sim->IsRuntimeReady())
	{
		GroundZ = static_cast<float>(Sim->GetRuntime().GroundHeightCm(PlayerTileX, PlayerTileY));
	}
	const FVector SpawnLocation(PlayerTileX * 100.0f + 50.0f, PlayerTileY * 100.0f + 50.0f, GroundZ + 300.0f);
	if (SpawnSelfCheckPlayer(World, SpawnLocation) == nullptr)
	{
		UE_LOG(LogWorldSelfCheckCmdlet, Error, TEXT("[S21][SELFCHECK] SELFCHECK: FAIL (0/8) no player"));
		World->DestroyWorld(false);
		return 1;
	}

	// Let the world run: terrain chunks stream, SimSubsystem teleports the pawn to
	// the spawn and the reflection captures do their first refresh.
	UGameplayStatics::SetGamePaused(World, false);
	constexpr float StepSeconds = 1.0f / 30.0f;
	for (int32 Step = 0; Step < 75; ++Step)
	{
		World->Tick(LEVELTICK_All, StepSeconds);
	}

	UE_LOG(LogWorldSelfCheckCmdlet, Display,
	       TEXT("[S21][SELFCHECK] world after warmup: t=%.2fs actors=%d sim=%d"),
	       World->GetTimeSeconds(), World->GetActorCount(), Sim != nullptr && Sim->IsRuntimeReady() ? 1 : 0);

	const World::Game::FSelfCheckReport Report = World::Game::RunWorldSelfCheck(World);
	World::Game::LogWorldSelfCheck(Report);

	World->DestroyWorld(false);
	UE_LOG(LogWorldSelfCheckCmdlet, Display, TEXT("[S21][SELFCHECK] commandlet exit code = %d"),
	       Report.bPass ? 0 : 1);
	return Report.bPass ? 0 : 1;
}
