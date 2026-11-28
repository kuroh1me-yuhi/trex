// world - S13.1 free-model trial: place the three imported CC0 glTF models in
// front of the player and capture evidence screenshots.
//
// Asset source: Kenney Factory Kit 3.0 (CC0 1.0), imported from
// Art/Imported/Free/KenneyFactoryKit/*.glb via UE Interchange into
// /Game/Imported/Free/Kenney/. See game/阶段/S13.1 免费模型试用 完成报告.md.
//
// Commands:
//   world.freemodels [DistanceCm=700]
//   world.freemodelshot [Prefix=S13.1_FreeModels] [DistanceCm=700] [AutoQuit=1]
//
// The models are plain decorative AStaticMeshActors: they do not touch the
// simulation, belts, power grid or save data. 1000-machine scenes are therefore
// unaffected in sim cost; the only cost is 3 draw calls / ~700 triangles.
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "CollisionQueryParams.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Camera/PlayerCameraManager.h"
#include "EngineUtils.h"
#include "Misc/Paths.h"
#include "Misc/CString.h"
#include "GameFramework/Pawn.h"
#include "TimerManager.h"
#include "UnrealClient.h"
#include "Blueprint/UserWidget.h"

#include "FactoryHUDWidget.h"
#include "FactoryPlayerController.h"
#include "FactoryPowerOverlay.h"
#include "FactoryWorldView.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogFreeModels, Log, All);

namespace
{

constexpr int32 S131ModelCount = 3;
constexpr float S131TileSizeCm = 100.0f;
constexpr float S131MinDistanceCm = 300.0f;
constexpr float S131MaxDistanceCm = 1000.0f;

struct FS131ModelDef
{
	const TCHAR* Label;
	const TCHAR* MeshPath;
	float ExpectedHeightCm;
};

// Imported by build/s13.1/import_free_models.py. Paths include the Interchange
// per-source subfolder because the importer keeps the glTF file stem as a group.
const FS131ModelDef GS131ModelDefs[S131ModelCount] = {
    {TEXT("machine"),
     TEXT("/Game/Imported/Free/Kenney/machine/StaticMeshes/SM_Kenney_Machine.SM_Kenney_Machine"),
     129.98f},
    {TEXT("conveyor-long"),
     TEXT("/Game/Imported/Free/Kenney/conveyor-long/StaticMeshes/SM_Kenney_ConveyorLong.SM_Kenney_ConveyorLong"),
     40.0f},
    {TEXT("scanner-high"),
     TEXT("/Game/Imported/Free/Kenney/scanner-high/StaticMeshes/SM_Kenney_ScannerHigh.SM_Kenney_ScannerHigh"),
     177.4f},
};

const FName GS131ActorTag(TEXT("S13.1.FreeModel"));

void S131DestroyPlaced(UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	TArray<AActor*> Old;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		if (It->ActorHasTag(GS131ActorTag))
		{
			Old.Add(*It);
		}
	}
	for (AActor* Actor : Old)
	{
		Actor->Destroy();
	}
	if (Old.Num() > 0)
	{
		UE_LOG(LogFreeModels, Display, TEXT("[S13.1] cleared %d previously placed free-model actor(s)"),
		       Old.Num());
	}
}

/** Terrain height in cm for a world-space XY; simulation height is authoritative. */
float S131GroundZ(UWorld* World, USimSubsystem* Sim, const FVector& XY, bool& bOutFromSim)
{
	bOutFromSim = false;
	if (Sim != nullptr && Sim->IsRuntimeReady())
	{
		const int32 TileX = FMath::FloorToInt(XY.X / S131TileSizeCm);
		const int32 TileY = FMath::FloorToInt(XY.Y / S131TileSizeCm);
		bOutFromSim = true;
		return static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
	}

	// Fallback for early game startup: a downward trace against world static.
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(S131FreeModelGround), false);
	const FVector Start(XY.X, XY.Y, 20000.0f);
	const FVector End(XY.X, XY.Y, -20000.0f);
	if (World != nullptr && World->LineTraceSingleByChannel(Hit, Start, End, ECC_WorldStatic, Params))
	{
		return static_cast<float>(Hit.ImpactPoint.Z);
	}
	return 0.0f;
}

/**
 * Place one row of 3 models centred DistanceCm in front of the pawn.
 * Returns the number of actors spawned; OutCenter/OutGroundZ are used by the
 * screenshot camera so the framing follows the actual terrain.
 */
int32 S131PlaceModels(UWorld* World, float DistanceCm, FVector& OutCenter, float& OutGroundZ)
{
	OutCenter = FVector::ZeroVector;
	OutGroundZ = 0.0f;
	if (World == nullptr)
	{
		return 0;
	}

	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();

	FVector PawnLocation = FVector::ZeroVector;
	FRotator PawnRotation = FRotator::ZeroRotator;
	if (Pawn != nullptr)
	{
		PawnLocation = Pawn->GetActorLocation();
		PawnRotation = Pawn->GetActorRotation();
	}
	else
	{
		// No pawn yet (e.g. very early -ExecCmds): anchor at the world view.
		for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
		{
			PawnLocation = It->GetActorLocation();
			break;
		}
	}

	FVector Forward = PawnRotation.Vector();
	Forward.Z = 0.0f;
	if (!Forward.Normalize())
	{
		Forward = FVector::ForwardVector;
	}
	const FVector Right(-Forward.Y, Forward.X, 0.0f);

	const float ClampedDistance = FMath::Clamp(DistanceCm, S131MinDistanceCm, S131MaxDistanceCm);
	const FVector RowCenter = PawnLocation + Forward * ClampedDistance;
	const int32 CenterTileX = FMath::FloorToInt(RowCenter.X / S131TileSizeCm);
	const int32 CenterTileY = FMath::FloorToInt(RowCenter.Y / S131TileSizeCm);
	// Align each model to a tile centre: -2 m, 0 m, +2 m along the row.
	const int32 TileOffsets[S131ModelCount] = {-2, 0, 2};
	const float YawOffsets[S131ModelCount] = {180.0f, 90.0f, 180.0f};

	OutCenter = FVector((CenterTileX + 0.5f) * S131TileSizeCm,
	                    (CenterTileY + 0.5f) * S131TileSizeCm, 0.0f);
	bool bCenterFromSim = false;
	OutGroundZ = S131GroundZ(World, Sim, OutCenter, bCenterFromSim);
	OutCenter.Z = OutGroundZ;

	int32 Spawned = 0;
	int32 TotalTris = 0;
	for (int32 Index = 0; Index < S131ModelCount; ++Index)
	{
		const FS131ModelDef& Def = GS131ModelDefs[Index];
		UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, Def.MeshPath);
		if (Mesh == nullptr)
		{
			UE_LOG(LogFreeModels, Error,
			       TEXT("[S13.1] model %s: failed to load StaticMesh %s (was the asset imported?)"),
			       Def.Label, Def.MeshPath);
			continue;
		}

		const int32 TileX = FMath::FloorToInt(
		    (OutCenter.X + Right.X * TileOffsets[Index] * S131TileSizeCm) / S131TileSizeCm);
		const int32 TileY = FMath::FloorToInt(
		    (OutCenter.Y + Right.Y * TileOffsets[Index] * S131TileSizeCm) / S131TileSizeCm);
		const FVector TileCenter((TileX + 0.5f) * S131TileSizeCm,
		                         (TileY + 0.5f) * S131TileSizeCm, 0.0f);
		bool bFromSim = false;
		const float GroundZ = S131GroundZ(World, Sim, TileCenter, bFromSim);

		const FBoxSphereBounds Bounds = Mesh->GetBounds();
		const float PivotBottomZ = Bounds.Origin.Z - Bounds.BoxExtent.Z;
		const float SizeX = Bounds.BoxExtent.X * 2.0f;
		const float SizeY = Bounds.BoxExtent.Y * 2.0f;
		const float SizeZ = Bounds.BoxExtent.Z * 2.0f;

		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(
		    AStaticMeshActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		if (Actor == nullptr)
		{
			UE_LOG(LogFreeModels, Error, TEXT("[S13.1] model %s: SpawnActor failed"), Def.Label);
			continue;
		}
		Actor->Tags.Add(GS131ActorTag);

		UStaticMeshComponent* Component = Actor->GetStaticMeshComponent();
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetStaticMesh(Mesh);
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCastShadow(true);

		const FRotator Rotation(0.0f, PawnRotation.Yaw + YawOffsets[Index], 0.0f);
		const FVector Location(TileCenter.X, TileCenter.Y,
		                       GroundZ - PivotBottomZ + 3.0f /*cm clearance*/);
		Actor->SetActorLocationAndRotation(Location, Rotation, /*bSweep=*/false, nullptr,
		                                   ETeleportType::TeleportPhysics);

		const int32 Tris = static_cast<int32>(Mesh->GetNumTriangles(0));
		const int32 Verts = static_cast<int32>(Mesh->GetNumVertices(0));
		TotalTris += Tris;
		++Spawned;

		const UMaterialInterface* Material = Component->GetMaterial(0);
		UE_LOG(LogFreeModels, Display,
		       TEXT("[S13.1] model %s: asset=%s tris=%d verts=%d size_cm=(%.1f,%.1f,%.1f) "
		            "expected_h=%.1f material=%s loc=(%.1f,%.1f,%.1f) rot_yaw=%.1f ground=%s"),
		       Def.Label, Def.MeshPath, Tris, Verts, SizeX, SizeY, SizeZ, Def.ExpectedHeightCm,
		       Material != nullptr ? *Material->GetPathName() : TEXT("<none>"), Location.X, Location.Y,
		       Location.Z, Rotation.Yaw, bFromSim ? TEXT("sim") : TEXT("trace"));
	}

	UE_LOG(LogFreeModels, Display,
	       TEXT("[S13.1] freemodels: player=(%.0f,%.0f,%.0f) forward=(%.2f,%.2f) "
	            "distance=%.0fcm row_center=(%.1f,%.1f) spawned=%d/%d tris=%d RESULT=%s"),
	       PawnLocation.X, PawnLocation.Y, PawnLocation.Z, Forward.X, Forward.Y, ClampedDistance,
	       OutCenter.X, OutCenter.Y, Spawned, S131ModelCount, TotalTris,
	       Spawned == S131ModelCount ? TEXT("PASS") : TEXT("FAIL"));
	return Spawned;
}

/** Put the pawn (first-person camera) at a fixed vantage point and look at Target. */
void S131PlaceCamera(UWorld* World, const FVector& Location, const FVector& Target, float FovDegrees)
{
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	if (PC == nullptr)
	{
		return;
	}
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
	{
		FactoryPC->LeaveBuildCamera();
	}
	if (PC->PlayerCameraManager != nullptr)
	{
		PC->PlayerCameraManager->SetFOV(FovDegrees);
	}
	APawn* Pawn = PC->GetPawn();
	const FRotator LookRotation = (Target - Location).Rotation();
	if (Pawn != nullptr)
	{
		Pawn->SetActorLocation(Location, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
		Pawn->SetActorRotation(LookRotation);
	}
	PC->SetControlRotation(LookRotation);
}

/** Diagnostic used by the evidence logs: what the player camera actually sees. */
void S131LogCamera(UWorld* World, const TCHAR* Stage)
{
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	if (PC == nullptr)
	{
		return;
	}
	APawn* Pawn = PC->GetPawn();
	const FVector CameraLocation =
	    PC->PlayerCameraManager != nullptr ? PC->PlayerCameraManager->GetCameraLocation()
	                                      : FVector::ZeroVector;
	const FRotator CameraRotation =
	    PC->PlayerCameraManager != nullptr ? PC->PlayerCameraManager->GetCameraRotation()
	                                      : FRotator::ZeroRotator;
	const float Fov = PC->PlayerCameraManager != nullptr ? PC->PlayerCameraManager->GetFOVAngle() : 0.0f;
	AActor* ViewTarget = PC->GetViewTarget();
	UE_LOG(LogFreeModels, Display,
	       TEXT("[S13.1] camera %s: loc=(%.0f,%.0f,%.0f) rot=(pitch=%.1f,yaw=%.1f) fov=%.1f "
	            "view_target=%s pawn=(%.0f,%.0f,%.0f) pawn_yaw=%.1f"),
	       Stage, CameraLocation.X, CameraLocation.Y, CameraLocation.Z, CameraRotation.Pitch,
	       CameraRotation.Yaw, Fov, ViewTarget != nullptr ? *ViewTarget->GetName() : TEXT("<none>"),
	       Pawn != nullptr ? Pawn->GetActorLocation().X : 0.0f,
	       Pawn != nullptr ? Pawn->GetActorLocation().Y : 0.0f,
	       Pawn != nullptr ? Pawn->GetActorLocation().Z : 0.0f,
	       Pawn != nullptr ? Pawn->GetActorRotation().Yaw : 0.0f);
}

void S131HideGameplayUi(UWorld* World)
{
	for (TActorIterator<AFactoryPowerOverlay> It(World); It; ++It)
	{
		It->SetActorHiddenInGame(true);
	}
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC);
	if (FactoryPC != nullptr)
	{
		FactoryPC->bFreezeGhostFromMouse = true;
		if (UFactoryHUDWidget* Hud = FactoryPC->GetHudWidget())
		{
			Hud->DismissWelcome();
			Hud->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
}

void S131RequestShot(const FString& Path, bool bShowUi)
{
	FScreenshotRequest::RequestScreenshot(Path, bShowUi, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogFreeModels, Display, TEXT("[S13.1] screenshot requested: %s (ui=%d)"), *Path,
	       bShowUi ? 1 : 0);
}

/** Place the row, frame two 1920x1080 evidence shots and optionally quit. */
void S131Shot(UWorld* World, const FString& Prefix, float DistanceCm, bool bAutoQuit,
              int32 RetriesLeft = 1)
{
	if (World == nullptr)
	{
		return;
	}
	S131DestroyPlaced(World);
	FVector Center = FVector::ZeroVector;
	float GroundZ = 0.0f;
	const int32 Spawned = S131PlaceModels(World, DistanceCm, Center, GroundZ);
	if (Spawned == 0)
	{
		if (RetriesLeft <= 0)
		{
			UE_LOG(LogFreeModels, Error,
			       TEXT("[S13.1] freemodelshot: no model spawned after retry; screenshots skipped"));
			return;
		}
		// The simulation/terrain can still be initialising on the first frame.
		FTimerHandle RetryHandle;
		World->GetTimerManager().SetTimer(
		    RetryHandle,
		    FTimerDelegate::CreateLambda([World, Prefix, DistanceCm, bAutoQuit, RetriesLeft]()
		    {
			    S131Shot(World, Prefix, DistanceCm, bAutoQuit, RetriesLeft - 1);
		    }),
		    0.8f, false);
		UE_LOG(LogFreeModels, Warning,
		       TEXT("[S13.1] freemodelshot: no model spawned yet, retrying in 0.8 s"));
		return;
	}

	S131HideGameplayUi(World);
	const FString Directory =
	    FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S13.1"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString WidePath = FPaths::Combine(Directory, Prefix + TEXT("_wide.png"));
	const FString ClosePath = FPaths::Combine(Directory, Prefix + TEXT("_close.png"));

	// Wide: 3/4 view from the player side, 3.0 m above the row.
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	FVector Forward = Pawn != nullptr ? Pawn->GetActorForwardVector() : FVector::ForwardVector;
	Forward.Z = 0.0f;
	if (!Forward.Normalize())
	{
		Forward = FVector::ForwardVector;
	}
	const FVector Right(-Forward.Y, Forward.X, 0.0f);
	FVector WideCam = Center - Forward * 650.0f + Right * 180.0f;
	FVector CloseCam = Center - Forward * 420.0f + Right * (-40.0f);

	// The start area is hilly: using the row's ground for the camera Z can put
	// the camera inside a nearby hill. Sample the ground under each camera too.
	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	bool bWideGroundFromSim = false;
	bool bCloseGroundFromSim = false;
	const float WideGroundZ = S131GroundZ(World, Sim, WideCam, bWideGroundFromSim);
	const float CloseGroundZ = S131GroundZ(World, Sim, CloseCam, bCloseGroundFromSim);
	WideCam.Z = WideGroundZ + 300.0f;
	CloseCam.Z = CloseGroundZ + 160.0f;
	const FVector WideTarget = Center + FVector(0.0f, 0.0f, 75.0f);
	const FVector CloseTarget = Center + Right * (-50.0f) + FVector(0.0f, 0.0f, 70.0f);

	FTimerHandle WidePrepHandle;
	World->GetTimerManager().SetTimer(
	    WidePrepHandle,
	    FTimerDelegate::CreateLambda([World, WideCam, WideTarget]()
	    {
		    S131HideGameplayUi(World);
		    S131PlaceCamera(World, WideCam, WideTarget, 60.0f);
		    S131LogCamera(World, TEXT("wide_prep"));
	    }),
	    0.4f, false);
	FTimerHandle WideShotHandle;
	World->GetTimerManager().SetTimer(
	    WideShotHandle,
	    FTimerDelegate::CreateLambda([World, WidePath]()
	    {
		    S131LogCamera(World, TEXT("wide_shot"));
		    S131RequestShot(WidePath, false);
	    }),
	    1.0f, false);

	FTimerHandle ClosePrepHandle;
	World->GetTimerManager().SetTimer(
	    ClosePrepHandle,
	    FTimerDelegate::CreateLambda([World, CloseCam, CloseTarget]()
	    {
		    S131HideGameplayUi(World);
		    S131PlaceCamera(World, CloseCam, CloseTarget, 55.0f);
		    S131LogCamera(World, TEXT("close_prep"));
	    }),
	    1.7f, false);
	FTimerHandle CloseShotHandle;
	World->GetTimerManager().SetTimer(
	    CloseShotHandle,
	    FTimerDelegate::CreateLambda([World, ClosePath]()
	    {
		    S131LogCamera(World, TEXT("close_shot"));
		    S131RequestShot(ClosePath, false);
	    }),
	    2.3f, false);

	FTimerHandle ReportHandle;
	World->GetTimerManager().SetTimer(
	    ReportHandle,
	    FTimerDelegate::CreateLambda([WidePath, ClosePath]()
	    {
		    UE_LOG(LogFreeModels, Display, TEXT("[S13.1] shot files: wide=%s close=%s"), *WidePath,
		           *ClosePath);
	    }),
	    2.9f, false);

	if (bAutoQuit)
	{
		FTimerHandle QuitHandle;
		World->GetTimerManager().SetTimer(
		    QuitHandle,
		    FTimerDelegate::CreateLambda([]()
		    {
			    UE_LOG(LogFreeModels, Display, TEXT("[S13.1] freemodelshot: auto quit"));
			    GLog->Flush();
			    FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.freemodelshot"));
		    }),
		    3.8f, false);
	}

	UE_LOG(LogFreeModels, Display,
	       TEXT("[S13.1] freemodelshot: prefix=%s distance=%.0f dir=%s spawned=%d "
	            "row_ground=%.0f wide_ground=%.0f(%s) close_ground=%.0f(%s) "
	            "wide_cam=(%.0f,%.0f,%.0f) close_cam=(%.0f,%.0f,%.0f)"),
	       *Prefix, DistanceCm, *Directory, Spawned, GroundZ, WideGroundZ,
	       bWideGroundFromSim ? TEXT("sim") : TEXT("trace"), CloseGroundZ,
	       bCloseGroundFromSim ? TEXT("sim") : TEXT("trace"), WideCam.X, WideCam.Y, WideCam.Z,
	       CloseCam.X, CloseCam.Y, CloseCam.Z);
}

void HandleS131FreeModels(const TArray<FString>& Args, UWorld* World)
{
	const float DistanceCm = Args.Num() > 0 ? FCString::Atof(*Args[0]) : 700.0f;
	S131DestroyPlaced(World);
	FVector Center = FVector::ZeroVector;
	float GroundZ = 0.0f;
	S131PlaceModels(World, DistanceCm, Center, GroundZ);
}

void HandleS131FreeModelShot(const TArray<FString>& Args, UWorld* World)
{
	const FString Prefix = Args.Num() > 0 ? Args[0] : TEXT("S13.1_FreeModels");
	const float DistanceCm = Args.Num() > 1 ? FCString::Atof(*Args[1]) : 700.0f;
	const bool bAutoQuit = Args.Num() > 2 ? FCString::Atoi(*Args[2]) != 0 : true;
	S131Shot(World, Prefix, DistanceCm, bAutoQuit);
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GS131FreeModelsCommand(
    TEXT("world.freemodels"),
    TEXT("S13.1: place the 3 imported CC0 Kenney models 3-10 m in front of the player. "
         "Usage: world.freemodels [DistanceCm=700]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS131FreeModels));

static FAutoConsoleCommandWithWorldAndArgs GS131FreeModelShotCommand(
    TEXT("world.freemodelshot"),
    TEXT("S13.1: place the free models and save 1920x1080 wide/close evidence shots to "
         "Saved/Screenshots/S13.1. Usage: world.freemodelshot [Prefix=S13.1_FreeModels] "
         "[DistanceCm=700] [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS131FreeModelShot));
