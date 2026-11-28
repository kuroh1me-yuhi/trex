// world - E2a v3: environment studio shots through the PROVEN capture path.
//
// v2 spawned its own ACameraActor and called SetViewTargetWithBlend. In
// `-game -RenderOffscreen` that camera never reaches the renderer - measured: changing the
// camera setup and the card orientation produced byte-identical PNGs (sha256 equal), and
// PlayerCameraManager reported the intro/orbit camera kilometres away from the pawn.
//
// This file therefore copies the mechanism that FactoryWorldView.cpp's `world.s24shot` already
// proves works:
//   1 FactoryPC->CloseMenu() + SyncInputMode()   <- the start menu is what held the camera
//   2 move the PAWN (fly mode, gravity off) + SetControlRotation
//   3 FTimerManager delay, then FScreenshotRequest
// The player camera follows the pawn, so the framing is pawn-relative and the same run gives
// a stationary camera for the wind A/B (two shots at t and t+0.5 s, nothing moves but WPO).
//
//   world.env.e2astudio <cards|wind|terrain|all> [AutoQuit=1]
//     cards   -> card_single.png, card_cluster.png
//     wind    -> wind_a.png, wind_b.png        (same camera, 0.5 s apart, MPC 0 -> 3)
//     terrain -> terrain_4m.png, terrain_30m.png
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/StaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "TimerManager.h"
#include "UnrealClient.h"

#include "FactoryPlayerController.h"
#include "FactoryWindSubsystem.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldStudio, Display, All);

// FactoryEnvironmentSetup.cpp
extern AActor* WorldE2aSpawnTerrainPatch(UWorld* World, const FVector& Origin, float SizeCm,
                                        int32 Steps);

namespace
{

const TCHAR* const StudioMiRoot = TEXT("/Game/Environment/Materials/Instances/");

struct FCardSpec
{
	const TCHAR* Mi;
	float WidthCm;
	float HeightCm;
};

// real world sizes (BAKED_CARDS.md section 2)
const FCardSpec GCards[] = {
    {TEXT("MI_baked_grass_gm01_tall"), 16.6f, 33.2f},
    {TEXT("MI_baked_fern_02_b"), 102.0f, 44.0f},
    {TEXT("MI_baked_grass_gm02_e"), 45.0f, 42.0f},
};

struct FStudio
{
	FString Mode;
	int32 Stage = 0;
	TWeakObjectPtr<UWorld> World;
	TArray<TWeakObjectPtr<AActor>> Actors;
	FVector Anchor = FVector::ZeroVector;   // pawn position the set is built around
	float Yaw = 0.0f;
};

TSharedPtr<FStudio> GStudio;
FTSTicker::FDelegateHandle GStudioTicker;

FString ShotPath(const TCHAR* Name)
{
	return FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / TEXT("build/e2a") / (FString(Name) + TEXT(".png")));
}

void TakeShotNow(const TCHAR* Name)
{
	const FString Path = ShotPath(Name);
	FScreenshotRequest::RequestScreenshot(Path, /*bShowInUI=*/false, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldStudio, Display, TEXT("[E2aSTUDIO] shot %s -> %s"), Name, *Path);
}

/** Ground height under a world XY, from the simulation (1 m tiles). */
float GroundAt(UWorld* World, float X, float Y)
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
}

/**
 * Put the player where a screenshot needs it, exactly like world.s24shot: close the menu (that
 * is what keeps the game camera off the pawn), fly the pawn, set the control rotation.
 */
void StagePlayer(UWorld* World, const FVector& Location, const FRotator& Rotation)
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
		Pawn->SetActorRotation(Rotation);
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
	UE_LOG(LogWorldStudio, Display,
	       TEXT("[E2aSTUDIO] staged pawn=(%.0f,%.0f,%.0f) pitch=%.1f yaw=%.1f"),
	       Location.X, Location.Y, Location.Z, Rotation.Pitch, Rotation.Yaw);
}

AStaticMeshActor* SpawnCard(UWorld* World, const FCardSpec& Spec, const FVector& Location,
                            const FRotator& Rotation, float Cols, float Rows, float Index,
                            FStudio& State)
{
	UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
	const FString Path = FString(StudioMiRoot) + Spec.Mi + TEXT(".") + Spec.Mi;
	UMaterialInterface* Mi = LoadObject<UMaterialInterface>(nullptr, *Path);
	if (Plane == nullptr || Mi == nullptr)
	{
		UE_LOG(LogWorldStudio, Warning, TEXT("[E2aSTUDIO] card %s: mesh/MI missing"), Spec.Mi);
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AStaticMeshActor* Actor =
	    World->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), Location, Rotation, Params);
	if (Actor == nullptr)
	{
		return nullptr;
	}
	UStaticMeshComponent* Comp = Actor->GetStaticMeshComponent();
	Comp->SetMobility(EComponentMobility::Movable);
	Comp->SetStaticMesh(Plane);
	// plane is 100x100 cm; the card must be its real world size
	Comp->SetWorldScale3D(FVector(Spec.WidthCm / 100.0f, Spec.HeightCm / 100.0f, 1.0f));
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	UMaterialInstanceDynamic* Dmi = Comp->CreateDynamicMaterialInstance(0, Mi);
	if (Dmi != nullptr)
	{
		Dmi->SetScalarParameterValue(TEXT("AtlasCols"), Cols);
		Dmi->SetScalarParameterValue(TEXT("AtlasRows"), Rows);
		Dmi->SetScalarParameterValue(TEXT("AtlasIndex"), Index);
		// diagnostic: prove the overrides and the texture bindings actually landed
		UTexture* BaseTex = nullptr;
		UTexture* AlphaTex = nullptr;
		float ReadCols = -1.0f;
		float ReadIndex = -1.0f;
		Dmi->GetTextureParameterValue(TEXT("BaseColorTex"), BaseTex);
		Dmi->GetTextureParameterValue(TEXT("AlphaTex"), AlphaTex);
		Dmi->GetScalarParameterValue(TEXT("AtlasCols"), ReadCols);
		Dmi->GetScalarParameterValue(TEXT("AtlasIndex"), ReadIndex);
		UE_LOG(LogWorldStudio, Display,
		       TEXT("[E2aSTUDIO] card mi=%s size=%.1fx%.1fcm atlas=%.0fx%.0f idx=%.0f | "
		            "readback cols=%.0f idx=%.0f base=%s alpha=%s"),
		       Spec.Mi, Spec.WidthCm, Spec.HeightCm, Cols, Rows, Index, ReadCols, ReadIndex,
		       BaseTex != nullptr ? *BaseTex->GetName() : TEXT("none"),
		       AlphaTex != nullptr ? *AlphaTex->GetName() : TEXT("none"));
	}
	State.Actors.Add(Actor);
	return Actor;
}

void ClearSet(FStudio& State)
{
	for (const TWeakObjectPtr<AActor>& Weak : State.Actors)
	{
		if (Weak.IsValid())
		{
			Weak->Destroy();
		}
	}
	State.Actors.Reset();
}

/** Cards in a fan 2.5-3 m in front of the pawn, every quad facing the pawn. */
void BuildCards(FStudio& State, bool bCluster, bool bWindOnly)
{
	UWorld* World = State.World.Get();
	const FRotator Yaw(0.0f, State.Yaw, 0.0f);
	const FVector Forward = Yaw.Vector();
	const FVector Right = FRotationMatrix(Yaw).GetUnitAxis(EAxis::Y);
	const float Ground = GroundAt(World, State.Anchor.X, State.Anchor.Y);
	if (!bCluster)
	{
		SpawnCard(World, GCards[0], State.Anchor + Forward * 250.0f + FVector(0.0f, 0.0f, Ground + 55.0f - State.Anchor.Z),
		          (-Forward).Rotation() + FRotator(90.0f, 0.0f, 0.0f), 1.0f, 1.0f, 0.0f, State);
		return;
	}
	const int32 Count = bWindOnly ? 6 : 6;
	for (int32 I = 0; I < Count; ++I)
	{
		const FCardSpec& Spec = bWindOnly ? GCards[0] : GCards[I < 4 ? 0 : (I == 4 ? 1 : 2)];
		const float Side = static_cast<float>(I) * 42.0f - (Count - 1) * 21.0f;
		const float Along = 260.0f + (I % 2) * 40.0f;
		const float HeightCm = Spec.HeightCm;
		const FVector Location = State.Anchor + Forward * Along + Right * Side +
		                         FVector(0.0f, 0.0f, Ground + HeightCm * 0.5f - State.Anchor.Z);
		SpawnCard(World, Spec, Location, (-Forward).Rotation() + FRotator(90.0f, 0.0f, 0.0f),
		          2.0f, 2.0f, static_cast<float>(I < 4 ? I : 0), State);
	}
}

void BuildTerrain(FStudio& State, float DistanceCm)
{
	UWorld* World = State.World.Get();
	const FRotator Yaw(0.0f, State.Yaw, 0.0f);
	const FVector Forward = Yaw.Vector();
	const float Ground = GroundAt(World, State.Anchor.X, State.Anchor.Y);
	const float SizeCm = DistanceCm < 600.0f ? 420.0f : 3300.0f;
	FVector Center = State.Anchor + Forward * DistanceCm;
	// the pawn stands ON the rendered surface, while FSimRuntime::GroundHeightCm is up to ~1 m
	// lower here - anchoring the patch on the pawn's feet keeps it above the terrain instead of
	// being buried under it (v3 first attempt was invisible for exactly this reason)
	Center.Z = State.Anchor.Z - 5.0f;
	AActor* Patch = WorldE2aSpawnTerrainPatch(World, Center, SizeCm, DistanceCm < 600.0f ? 28 : 40);
	if (Patch != nullptr)
	{
		State.Actors.Add(Patch);
	}
	UE_LOG(LogWorldStudio, Display, TEXT("[E2aSTUDIO] terrain patch %.0fcm at %.0fcm ahead"),
	       SizeCm, DistanceCm);
}

bool TickStudio(float)
{
	FStudio* State = GStudio.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		GStudio.Reset();
		return false;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn == nullptr)
	{
		return true;   // wait for the pawn; world.newgame is asynchronous
	}
	static double Gate = 0.0;
	if (FPlatformTime::Seconds() < Gate)
	{
		return true;
	}
	auto Wait = [](double Seconds) { Gate = FPlatformTime::Seconds() + Seconds; };
	const bool bCards = State->Mode == TEXT("cards") || State->Mode == TEXT("all");
	const bool bWind = State->Mode == TEXT("wind") || State->Mode == TEXT("all");
	const bool bTerrain = State->Mode == TEXT("terrain") || State->Mode == TEXT("all");
	UFactoryWindSubsystem* Wind = World->GetSubsystem<UFactoryWindSubsystem>();
	const FRotator Look(0.0f, State->Yaw, 0.0f);
	const FVector Forward = Look.Vector();
	const FVector Eye = State->Anchor + Forward * 0.0f;

	switch (State->Stage)
	{
	case 0:
		// eye-level pose, 1.6 m above the ground ahead of the spawn anchor
		StagePlayer(World, Eye + FVector(0.0f, 0.0f, 60.0f), FRotator(-8.0f, State->Yaw, 0.0f));
		State->Stage = bCards ? 1 : (bWind ? 5 : 7);
		return true;
	case 1:
		ClearSet(*State);
		BuildCards(*State, /*bCluster=*/false, /*bWindOnly=*/false);
		State->Stage = 1;
		Wait(0.6);          // let the quad register and go through one full frame
		State->Stage = 2;
		return true;
	default:
		break;
	}

	// Timer-free sequencing: the ticker advances one stage per tick and each capture stage
	// relies on the pawn/camera having been staged at least one frame earlier.
	switch (State->Stage)
	{
	case 2:
		TakeShotNow(TEXT("card_single"));
		ClearSet(*State);
		BuildCards(*State, /*bCluster=*/true, /*bWindOnly=*/false);
		Wait(0.6);
		State->Stage = 3;
		return true;
	case 3:
		TakeShotNow(TEXT("card_cluster"));
		ClearSet(*State);
		State->Stage = bWind ? 4 : (bTerrain ? 7 : 20);
		return true;
	case 4:
		BuildCards(*State, /*bCluster=*/true, /*bWindOnly=*/true);
		if (Wind != nullptr)
		{
			Wind->SetWind(0.0f, 1.0f, 0.35f, FVector(1.0f, 0.0f, 0.0f));
			UE_LOG(LogWorldStudio, Display, TEXT("[E2aSTUDIO] wind 0: %s"), *Wind->DescribeState());
		}
		State->Stage = 5;
		return true;
	case 5:
		// give the WPO one frame to settle at strength 0, then shoot A
		TakeShotNow(TEXT("wind_a"));
		if (Wind != nullptr)
		{
			Wind->SetWind(3.0f, 1.0f, 0.35f, FVector(1.0f, 0.0f, 0.0f));
			UE_LOG(LogWorldStudio, Display, TEXT("[E2aSTUDIO] wind 3: %s"), *Wind->DescribeState());
		}
		Wait(0.5);
		State->Stage = 6;
		return true;
	case 6:
	{
		// ~0.5 s later, same camera: the only difference in frame is the WPO displacement
		TakeShotNow(TEXT("wind_b"));
		if (Wind != nullptr)
		{
			Wind->SetWind(1.0f, 1.0f, 0.35f, FVector(1.0f, 0.0f, 0.0f));
		}
		ClearSet(*State);
		State->Stage = bTerrain ? 7 : 20;
		return true;
	}
	case 7:
		ClearSet(*State);
		BuildTerrain(*State, 400.0f);
		Wait(0.8);
		State->Stage = 8;
		return true;
	case 8:
		TakeShotNow(TEXT("terrain_4m"));
		ClearSet(*State);
		BuildTerrain(*State, 3000.0f);
		Wait(0.8);
		State->Stage = 9;
		return true;
	case 9:
		TakeShotNow(TEXT("terrain_30m"));
		ClearSet(*State);
		State->Stage = 20;
		return true;
	case 20:
	default:
	{
		UE_LOG(LogWorldStudio, Display, TEXT("[E2aSTUDIO] E2A_STUDIO_DONE mode=%s"), *State->Mode);
		const bool bQuit = true;
		GStudio.Reset();
		if (bQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.env.e2astudio"));
		}
		return false;
	}
	}
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvStudioCommand(
    TEXT("world.env.e2astudio"),
    TEXT("E2a v3: 用 world.s24shot 的成熟通路（关菜单 + 移动 pawn + 设控制器 rotation + 定时截图）"
         "拍环境测试：world.env.e2astudio <cards|wind|terrain|all>，输出 build/e2a/*.png"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        const FString Mode = Args.Num() > 0 ? Args[0].ToLower() : TEXT("all");
	        APlayerController* PC = World->GetFirstPlayerController();
	        if (PC == nullptr || PC->GetPawn() == nullptr)
	        {
		        UE_LOG(LogWorldStudio, Warning, TEXT("[E2aSTUDIO] no pawn yet - run world.newgame first"));
		        return;
	        }
	        // 8 s in: world.newgame is still settling and the menu camera still holds the view
	        TSharedPtr<FStudio> State = MakeShared<FStudio>();
	        State->Mode = Mode;
	        State->World = World;
	        State->Anchor = PC->GetPawn()->GetActorLocation();
	        State->Yaw = PC->GetControlRotation().Yaw;
	        GStudio = State;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            static double StartTime = -1.0;
		            if (StartTime < 0.0)
		            {
			            StartTime = FPlatformTime::Seconds() + 8.0;
		            }
		            if (FPlatformTime::Seconds() < StartTime)
		            {
			            return true;
		            }
		            return TickStudio(Delta);
	            }),
	            0.0f);
	        UE_LOG(LogWorldStudio, Display,
	               TEXT("[E2aSTUDIO] queued mode=%s anchor=(%.0f,%.0f,%.0f) yaw=%.0f"), *Mode,
	               State->Anchor.X, State->Anchor.Y, State->Anchor.Z, State->Yaw);
        }));

// ===========================================================================
// E2b stage 0 - card material gate (v2: engine plane geometry).
//
// v1 built the card as a UProceduralMeshComponent quad. Measured with world.env.e2bdiag: a
// procedural quad never reached the frame, while an AStaticMeshActor with
// /Engine/BasicShapes/Plane at the same spot rendered immediately. So the harness uses the
// plane (which is also the only geometry E2a ever saw on screen) and keeps everything else
// deterministic: real world sizes in cm, exact UV0 0..1, cards planted 3 km above the spawn
// point in front of a neutral backdrop, and the pawn camera (PlayerCameraManager == pawn
// camera, verified in the log).
//
//   world.env.e2bshot <all|cards|wind> [AutoQuit=1]  -> build/e2b/*.png
//     atlas_raw     one tall card at 60 cm, AtlasCols=AtlasRows=1: the whole 2x2 sheet must
//                   appear (four grass cells) - the pure atlas-UV/sampling proof
//     card_probe    1.5 m, taken 3 s after card_single so async shader compilation cannot be
//                   mistaken for a broken material
//     card_single   2.2 m, real 16.6x33.2 cm
//     card_closeup  1.0 m
//     card_cluster  9 cards, 2 yaw variants, AtlasIndex 0..3
//     wind_a/a2/b    same camera, wind 0 / 0 / 3, 0.9 s apart
// ===========================================================================
namespace
{
const TCHAR* const E2bOutDir = TEXT("build/e2b");

/**
 * E2b v2: every piece of debug geometry the gate needs (the neutral backdrop, the raw-atlas
 * preview quad, the scale ladder) may only be spawned after an explicit
 * `world.env.debuggeometry 1`. A normal -game run therefore cannot end up with a checkerboard
 * wall in the world even if a shot command fires by accident.
 */
bool GE2bDebugGeometry = false;

struct FE2bCardDef
{
	const TCHAR* Mi;
	float W;
	float H;
};

// real world sizes, BAKED_CARDS.md section 2 - never scaled here
const FE2bCardDef GE2bCardDefs[] = {
    {TEXT("MI_baked_grass_gm01_tall"), 16.6f, 33.2f},
    {TEXT("MI_baked_grass_gm01_mid"), 23.0f, 22.0f},
    {TEXT("MI_baked_grass_gm01_large"), 34.0f, 15.0f},
    {TEXT("MI_baked_grass_gm02_e"), 45.0f, 42.0f},
    {TEXT("MI_baked_fern_02_b"), 102.0f, 44.0f},
    {TEXT("MI_baked_celandine_01_c"), 26.0f, 18.0f},
    {TEXT("MI_baked_shrub_01_a"), 46.0f, 43.0f},
};

struct FE2bQuad
{
	TWeakObjectPtr<AActor> Actor;
	FString Mi;
	FVector Center = FVector::ZeroVector;
	float W = 0.0f;
	float H = 0.0f;
	int32 Index = 0;
};

struct FE2bRun
{
	int32 Stage = 0;
	TWeakObjectPtr<UWorld> World;
	TArray<FE2bQuad> Quads;
	FVector Eye = FVector::ZeroVector;
	FRotator View = FRotator::ZeroRotator;
	double Next = 0.0;
	double StartAt = 0.0;
	bool bAutoQuit = true;
	int32 Shots = 0;
};

TSharedPtr<FE2bRun> GE2bRun;

FString E2bShotPath(const TCHAR* Name)
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / E2bOutDir /
	                                         (FString(Name) + TEXT(".png")));
}

void E2bShot(const TCHAR* Name)
{
	if (FE2bRun* Run = GE2bRun.Get())
	{
		++Run->Shots;
	}
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E2bOutDir), true);
	const FString Path = E2bShotPath(Name);
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/false, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldStudio, Display, TEXT("[E2bSHOT] shot %s -> %s"), Name, *Path);
}

struct FE2bBasis
{
	FVector CamF = FVector::ForwardVector;
	FVector CamR = FVector::RightVector;
};

FE2bBasis E2bBasisOf(const FRotator& View)
{
	FE2bBasis Basis;
	Basis.CamF = View.Vector();
	Basis.CamR = FRotationMatrix(View).GetUnitAxis(EAxis::Y);
	return Basis;
}

/**
 * One foliage quad: /Engine/BasicShapes/Plane (100x100 cm, UV0 0..1), scaled to the card's
 * real size. The plane's +Z is aimed at the lens; a 180 deg roll puts texture v = 0 on the top
 * edge, which is where the baked atlas keeps the leaf tips.
 */
AActor* E2bSpawnCard(UWorld* World, FE2bRun& Run, const FString& MiName, float W, float H,
                     float DistCm, float SideCm, float UpCm, float YawDeg, float Cols, float Rows,
                     float Index)
{
	if (!GE2bDebugGeometry)
	{
		UE_LOG(LogWorldStudio, Warning,
		       TEXT("[E2bSHOT] refused to spawn debug card %s: run world.env.debuggeometry 1 first"),
		       *MiName);
		return nullptr;
	}
	static const FString MiRoot = TEXT("/Game/Environment/Materials/Instances/");
	UMaterialInterface* Mi = LoadObject<UMaterialInterface>(nullptr, *(MiRoot + MiName + TEXT(".") + MiName));
	UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
	if (Mi == nullptr || Plane == nullptr)
	{
		UE_LOG(LogWorldStudio, Warning, TEXT("[E2bSHOT] card %s: MI=%d plane=%d"), *MiName,
		       Mi != nullptr ? 1 : 0, Plane != nullptr ? 1 : 0);
		return nullptr;
	}
	const FE2bBasis Basis = E2bBasisOf(Run.View);
	const FVector Up = FVector::UpVector;
	FVector Right = FRotator(0.0f, YawDeg, 0.0f).RotateVector(Basis.CamR);
	Right.Z = 0.0f;
	if (!Right.Normalize())
	{
		Right = Basis.CamR;
	}
	const FVector Center = Run.Eye + Basis.CamF * DistCm + Basis.CamR * SideCm + Up * UpCm;
	// Face the lens. NOTE: do NOT add a roll here - roll rotates about the actor's forward
	// axis, which turns the quad away from the camera (measured: with +180 roll even the
	// engine default material vanished, because the plane showed its back face).
	// This basis already puts local +Y along world-down, i.e. texture v = 0 on the top edge.
	const FRotator Rot = FRotationMatrix::MakeFromXZ(Right, -Basis.CamF).Rotator();

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(),
	                                                             Center, Rot, Params);
	if (Actor == nullptr)
	{
		return nullptr;
	}
	UStaticMeshComponent* Comp = Actor->GetStaticMeshComponent();
	Comp->SetMobility(EComponentMobility::Movable);
	Comp->SetStaticMesh(Plane);
	Comp->SetWorldScale3D(FVector(W / 100.0f, H / 100.0f, 1.0f));
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Comp->SetCastShadow(false);
	Comp->SetReceivesDecals(false);
	UMaterialInstanceDynamic* Dmi = Comp->CreateDynamicMaterialInstance(0, Mi);
	UMaterialInterface* Applied = Mi;
	if (Dmi != nullptr)
	{
		Dmi->SetScalarParameterValue(TEXT("AtlasCols"), Cols);
		Dmi->SetScalarParameterValue(TEXT("AtlasRows"), Rows);
		Dmi->SetScalarParameterValue(TEXT("AtlasIndex"), Index);
		Applied = Dmi;
	}
	else
	{
		Comp->SetMaterial(0, Mi);
	}
	UE_LOG(LogWorldStudio, Display, TEXT("[E2bSHOT] card %s applied material=%s (dmi=%d)"),
	       *MiName, Applied != nullptr ? *Applied->GetPathName() : TEXT("none"),
	       Dmi != nullptr ? 1 : 0);

	FE2bQuad Quad;
	Quad.Actor = Actor;
	Quad.Mi = MiName;
	Quad.Center = Center;
	Quad.W = W;
	Quad.H = H;
	Quad.Index = FMath::RoundToInt(Index);
	Run.Quads.Add(Quad);

	// projected screen bbox right now, so the wind region comes from the renderer's own math
	APlayerController* PC = World->GetFirstPlayerController();
	FVector2D Min(1e9f, 1e9f);
	FVector2D Max(-1e9f, -1e9f);
	bool bOnScreen = PC != nullptr;
	for (int32 CornerI = 0; CornerI < 4 && bOnScreen; ++CornerI)
	{
		const FVector Corner = Center + Right * ((CornerI & 1) ? W * 0.5f : -W * 0.5f) +
		                       Up * ((CornerI & 2) ? H * 0.5f : -H * 0.5f);
		FVector2D Screen(0.0f, 0.0f);
		bOnScreen = PC->ProjectWorldLocationToScreen(Corner, Screen, false);
		Min.X = FMath::Min(Min.X, Screen.X);
		Min.Y = FMath::Min(Min.Y, Screen.Y);
		Max.X = FMath::Max(Max.X, Screen.X);
		Max.Y = FMath::Max(Max.Y, Screen.Y);
	}
	UE_LOG(LogWorldStudio, Display,
	       TEXT("[E2bCARD] mi=%s index=%d w=%.1fcm h=%.1fcm dist=%.0fcm side=%.0fcm yaw=%.0f "
	            "center=(%.1f,%.1f,%.1f) rotPitch=%.0f rotYaw=%.0f rotRoll=%.0f "
	            "screen=%s(%.0f,%.0f)-(%.0f,%.0f)"),
	       *MiName, Quad.Index, W, H, DistCm, SideCm, YawDeg, Center.X, Center.Y, Center.Z,
	       Rot.Pitch, Rot.Yaw, Rot.Roll, bOnScreen ? TEXT("on") : TEXT("off"), Min.X, Min.Y, Max.X,
	       Max.Y);
	return Actor;
}

void E2bSpawnBackdrop(UWorld* World, FE2bRun& Run, float DistCm, float W, float H)
{
	if (!GE2bDebugGeometry)
	{
		return;
	}
	UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
	if (Plane == nullptr)
	{
		return;
	}
	const FE2bBasis Basis = E2bBasisOf(Run.View);
	const FRotator Facing =
	    FRotationMatrix::MakeFromXZ(Basis.CamR, -Basis.CamF).Rotator();
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(
	    AStaticMeshActor::StaticClass(), Run.Eye + Basis.CamF * DistCm, Facing, Params);
	if (Actor == nullptr)
	{
		return;
	}
	UStaticMeshComponent* Comp = Actor->GetStaticMeshComponent();
	Comp->SetMobility(EComponentMobility::Movable);
	Comp->SetStaticMesh(Plane);
	Comp->SetWorldScale3D(FVector(W / 100.0f, H / 100.0f, 1.0f));
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Comp->SetCastShadow(false);
	UMaterialInterface* Def = LoadObject<UMaterialInterface>(
	    nullptr, TEXT("/Engine/EngineMaterials/DefaultMaterial.DefaultMaterial"));
	if (Def != nullptr)
	{
		Comp->SetMaterial(0, Def);
	}
	FE2bQuad Quad;
	Quad.Actor = Actor;
	Quad.Mi = TEXT("backdrop");
	Quad.Center = Run.Eye + Basis.CamF * DistCm;
	Run.Quads.Add(Quad);
	UE_LOG(LogWorldStudio, Display, TEXT("[E2bSHOT] backdrop %.0fx%.0f cm at %.0f cm"),
	       W, H, DistCm);
}

void E2bClear(FE2bRun& Run)
{
	for (const FE2bQuad& Quad : Run.Quads)
	{
		if (Quad.Actor.IsValid())
		{
			Quad.Actor->Destroy();
		}
	}
	Run.Quads.Reset();
}

void E2bLogCamera(const TCHAR* Tag, const FVector& Eye, const FRotator& View)
{
	APlayerController* PC = GE2bRun.IsValid() ? GE2bRun->World.Get() != nullptr
	                                               ? GE2bRun->World->GetFirstPlayerController()
	                                               : nullptr
	                                        : nullptr;
	const FVector Pcm = PC != nullptr && PC->PlayerCameraManager != nullptr
	                        ? PC->PlayerCameraManager->GetCameraLocation()
	                        : FVector::ZeroVector;
	UE_LOG(LogWorldStudio, Display,
	       TEXT("[E2bSHOT] cam %s eye=(%.1f,%.1f,%.1f) pitch=%.0f yaw=%.0f pcm=(%.1f,%.1f,%.1f)"),
	       Tag, Eye.X, Eye.Y, Eye.Z, View.Pitch, View.Yaw, Pcm.X, Pcm.Y, Pcm.Z);
}

void E2bBuildRawAtlas(UWorld* World, FE2bRun& Run)
{
	E2bSpawnBackdrop(World, Run, 300.0f, 160.0f, 110.0f);
	E2bSpawnCard(World, Run, GE2bCardDefs[0].Mi, GE2bCardDefs[0].W, GE2bCardDefs[0].H, 62.0f, 0.0f,
	             0.0f, 0.0f, 1.0f, 1.0f, 0.0f);
}

void E2bBuildSingle(UWorld* World, FE2bRun& Run, float DistCm, int32 DefIndex = 0)
{
	const FE2bCardDef& Def = GE2bCardDefs[FMath::Clamp(DefIndex, 0, 6)];
	E2bSpawnBackdrop(World, Run, DistCm * 2.2f, 500.0f, 340.0f);
	E2bSpawnCard(World, Run, Def.Mi, Def.W, Def.H, DistCm, 0.0f, -10.0f, 0.0f, 2.0f, 2.0f, 0.0f);
}

void E2bBuildCluster(UWorld* World, FE2bRun& Run)
{
	E2bSpawnBackdrop(World, Run, 620.0f, 900.0f, 600.0f);
	struct FItem
	{
		int32 Def;
		float Dist;
		float Side;
		float Yaw;
		int32 Index;
	};
	const FItem Items[] = {
	    {0, 220.0f, -120.0f, -25.0f, 0}, {0, 220.0f, -60.0f, 15.0f, 1},
	    {1, 220.0f, 0.0f, -15.0f, 2},    {1, 220.0f, 60.0f, 25.0f, 3},
	    {2, 240.0f, 120.0f, 0.0f, 0},    {3, 260.0f, -80.0f, -20.0f, 1},
	    {3, 260.0f, 80.0f, 20.0f, 2},    {4, 300.0f, 0.0f, 0.0f, 0},
	    {6, 300.0f, -170.0f, 10.0f, 3},
	};
	for (const FItem& Item : Items)
	{
		const FE2bCardDef& Def = GE2bCardDefs[FMath::Clamp(Item.Def, 0, 6)];
		const float UpCm = -70.0f + Def.H * 0.5f;
		E2bSpawnCard(World, Run, Def.Mi, Def.W, Def.H, Item.Dist, Item.Side, UpCm, Item.Yaw, 2.0f,
		             2.0f, static_cast<float>(Item.Index));
	}
}

bool TickE2b(float)
{
	FE2bRun* Run = GE2bRun.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GE2bRun.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->Next)
	{
		return true;
	}
	APlayerController* PC = World->GetFirstPlayerController();

	switch (Run->Stage)
	{
	case 0:
	{
		APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
		if (Pawn == nullptr)
		{
			Run->Next = Now + 0.25;
			return true;
		}
		const float Yaw = PC->GetControlRotation().Yaw;
		const FVector Anchor = Pawn->GetActorLocation();
		// Ground-level staging (the setup in which E2a's cards were on screen at all): eye
		// 160 cm above the simulated ground, cards planted 2-3 m ahead. A 3 km staging was
		// tried first for a clean sky background and nothing we spawned reached the frame
		// there, so the proven altitude is used.
		const FVector Stage(Anchor.X, Anchor.Y, GroundAt(World, Anchor.X, Anchor.Y) + 160.0f);
		StagePlayer(World, Stage, FRotator(0.0f, Yaw, 0.0f));
		UE_LOG(LogWorldStudio, Display,
		       TEXT("[E2bSHOT] staged at ground+160cm (%.0f,%.0f,%.0f) yaw=%.0f"), Stage.X, Stage.Y,
		       Stage.Z, Yaw);
		Run->Next = Now + 1.5;
		Run->Stage = 1;
		return true;
	}
	case 1:
	{
		if (PC == nullptr)
		{
			Run->Next = Now + 0.25;
			return true;
		}
		FVector Loc(0.0f);
		FRotator Rot(0.0f);
		PC->GetPlayerViewPoint(Loc, Rot);
		Run->Eye = Loc;
		Run->View = Rot;
		E2bLogCamera(TEXT("stage1"), Loc, Rot);
		E2bClear(*Run);
		E2bBuildRawAtlas(World, *Run);
		Run->Next = Now + 1.5;
		Run->Stage = 2;
		return true;
	}
	case 2:
		E2bLogCamera(TEXT("atlas_raw"), Run->Eye, Run->View);
		E2bShot(TEXT("atlas_raw"));
		E2bClear(*Run);
		E2bBuildSingle(World, *Run, 220.0f, 3);   // gm02_e, 45x42 cm
		Run->Next = Now + 1.5;
		Run->Stage = 3;
		return true;
	case 3:
		E2bLogCamera(TEXT("card_single"), Run->Eye, Run->View);
		E2bShot(TEXT("card_single"));
		Run->Next = Now + 3.0;
		Run->Stage = 4;
		return true;
	case 4:
		// 3 s later, same set: a shader still compiling would have finished by now
		E2bLogCamera(TEXT("card_probe"), Run->Eye, Run->View);
		E2bShot(TEXT("card_probe"));
		E2bClear(*Run);
		E2bBuildSingle(World, *Run, 150.0f, 4);   // fern_02_b, 102x44 cm
		Run->Next = Now + 1.5;
		Run->Stage = 5;
		return true;
	case 5:
		E2bLogCamera(TEXT("card_closeup"), Run->Eye, Run->View);
		E2bShot(TEXT("card_closeup"));
		E2bClear(*Run);
		E2bBuildCluster(World, *Run);
		Run->Next = Now + 1.5;
		Run->Stage = 6;
		return true;
	case 6:
		E2bLogCamera(TEXT("card_cluster"), Run->Eye, Run->View);
		E2bShot(TEXT("card_cluster"));
		Run->Next = Now + 1.2;
		Run->Stage = 7;
		return true;
	case 7:
		// wind command and screenshot must never share a frame: FScreenshotRequest captures at
		// the end of the tick, so a value written in the same tick leaks into the image
		// (measured: wind_a2 captured strength 3 instead of 0).
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("world.env.wind 0 1 0.35"));
		}
		Run->Next = Now + 1.2;
		Run->Stage = 8;
		return true;
	case 8:
		E2bLogCamera(TEXT("wind_a"), Run->Eye, Run->View);
		E2bShot(TEXT("wind_a"));
		Run->Next = Now + 0.9;
		Run->Stage = 9;
		return true;
	case 9:
		E2bLogCamera(TEXT("wind_a2"), Run->Eye, Run->View);
		E2bShot(TEXT("wind_a2"));
		Run->Next = Now + 0.9;
		Run->Stage = 10;
		return true;
	case 10:
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("world.env.wind 3 1 0.35"));
		}
		Run->Next = Now + 1.2;
		Run->Stage = 11;
		return true;
	case 11:
		E2bLogCamera(TEXT("wind_b"), Run->Eye, Run->View);
		E2bShot(TEXT("wind_b"));
		Run->Next = Now + 0.9;
		Run->Stage = 12;
		return true;
	case 12:
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, TEXT("world.env.wind 1 1 0.35"));
		}
		UE_LOG(LogWorldStudio, Display, TEXT("[E2bSHOT] E2B_SHOTS_DONE shots=%d"), Run->Shots);
		Run->Next = Now + 0.8;
		Run->Stage = 13;
		return true;
	default:
	{
		E2bClear(*Run);
		const bool bQuit = Run->bAutoQuit;
		GE2bRun.Reset();
		if (bQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.env.e2bshot"));
		}
		return false;
	}
	}
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvE2bShotCommand(
    TEXT("world.env.e2bshot"),
    TEXT("E2b stage 0: 卡片材质门禁截图（3 km 高空、Engine Plane 几何、真实世界尺寸）→ "
         "build/e2b/*.png；world.env.e2bshot <all|cards|wind> [AutoQuit=1]。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FE2bRun> Run = MakeShared<FE2bRun>();
	        Run->bAutoQuit = Args.Num() < 2 || FCString::Atoi(*Args[1]) != 0;
	        Run->World = World;
	        GE2bRun = Run;
	        UE_LOG(LogWorldStudio, Display, TEXT("[E2bSHOT] queued autoquit=%d args=%d"),
	               Run->bAutoQuit ? 1 : 0, Args.Num());
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) -> bool
	            {
		            if (!GE2bRun.IsValid())
		            {
			            return false;
		            }
		            if (GE2bRun->StartAt <= 0.0)
		            {
			            GE2bRun->StartAt = FPlatformTime::Seconds() + 8.0;
		            }
		            if (FPlatformTime::Seconds() < GE2bRun->StartAt)
		            {
			            return true;
		            }
		            return TickE2b(Delta);
	            }),
	            0.0f);
        }));

// ===========================================================================
// E2b: material probe. Four cards in a row, same distance, four different parameter
// states, plus the plane mesh's actual UV0 range. One image answers:
//   * does the plane carry a real 0..1 UV0 (else every sample is one texel)
//   * does the opacity path close (AlphaScale = 1000 -> saturate -> 1 -> solid rectangle)
//   * does AtlasCols=1 show the whole 2x2 sheet
//   world.env.e2bprobe [AutoQuit=1]  -> build/e2b/probe.png
// ===========================================================================
namespace
{
AStaticMeshActor* E2bRawPlane(UWorld* World, const FVector& Center, const FRotator& Rot,
                              float ScaleX, float ScaleY, UMaterialInterface* Material,
                              const TCHAR* MeshPath = TEXT("/Engine/BasicShapes/Plane.Plane"))
{
	if (!GE2bDebugGeometry)
	{
		return nullptr;
	}
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, MeshPath);
	if (Mesh == nullptr)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AStaticMeshActor* Actor =
	    World->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), Center, Rot, Params);
	if (Actor == nullptr)
	{
		return nullptr;
	}
	UStaticMeshComponent* Comp = Actor->GetStaticMeshComponent();
	Comp->SetMobility(EComponentMobility::Movable);
	Comp->SetStaticMesh(Mesh);
	Comp->SetWorldScale3D(FVector(ScaleX, ScaleY, 1.0f));
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Comp->SetCastShadow(false);
	UMaterialInterface* Use = Material;
	UMaterialInstanceDynamic* Dmi = nullptr;
	if (Material != nullptr)
	{
		Dmi = Comp->CreateDynamicMaterialInstance(0, Material);
		if (Dmi != nullptr)
		{
			Dmi->SetScalarParameterValue(TEXT("DebugOpaque"), 1.0f);
			Use = Dmi;
		}
		else
		{
			Comp->SetMaterial(0, Material);
		}
	}
	UE_LOG(LogWorldStudio, Display,
	       TEXT("[E2bPROBE] raw plane at (%.0f,%.0f,%.0f) rot=(%.0f,%.0f,%.0f) scale=(%.3f,%.3f) "
	            "mat=%s dmi=%d"),
	       Center.X, Center.Y, Center.Z, Rot.Pitch, Rot.Yaw, Rot.Roll, ScaleX, ScaleY,
	       Use != nullptr ? *Use->GetName() : TEXT("engine default"), Dmi != nullptr ? 1 : 0);
	return Actor;
}

void E2bProbeBuild(UWorld* World, FE2bRun& Run)
{
	const FE2bBasis Basis = E2bBasisOf(Run.View);
	const FVector Up = FVector::UpVector;
	const FRotator Facing = FRotationMatrix::MakeFromXZ(Basis.CamR, -Basis.CamF).Rotator();

	// A: minimal Sine -> WPO material. If this plane does not move between the three shots,
	// world position offset is not reaching the renderer at all.
	UMaterialInterface* WpoProbe = LoadObject<UMaterialInterface>(
	    nullptr, TEXT("/Game/Environment/Materials/M_E2bWPOProbe.M_E2bWPOProbe"));
	// B: the card MI, same size, driven by MPC_Wind at strength 300 so any WPO shows up.
	UMaterialInterface* CardMi = LoadObject<UMaterialInterface>(
	    nullptr, TEXT("/Game/Environment/Materials/Instances/MI_baked_grass_gm01_tall."
	                  "MI_baked_grass_gm01_tall"));

	AStaticMeshActor* ProbeActor =
	    E2bRawPlane(World, Run.Eye + Basis.CamF * 500.0f + Basis.CamR * -250.0f + Up * 40.0f,
	                Facing, 3.0f, 2.0f, WpoProbe);
	AStaticMeshActor* CardActor =
	    E2bRawPlane(World, Run.Eye + Basis.CamF * 500.0f + Basis.CamR * 250.0f + Up * 40.0f,
	                Facing, 2.0f, 2.0f, CardMi);
	if (CardActor != nullptr)
	{
		if (UStaticMeshComponent* Comp = CardActor->GetStaticMeshComponent())
		{
			UE_LOG(LogWorldStudio, Display,
			       TEXT("[E2bPROBE] card comp evalWPO=%d wpoDisableDistance=%d "
			            "mobility=%d overridematerials=%d"),
			       Comp->bEvaluateWorldPositionOffset ? 1 : 0,
			       static_cast<int32>(Comp->WorldPositionOffsetDisableDistance),
			       static_cast<int32>(Comp->Mobility), Comp->OverrideMaterials.Num());
		}
	}
	if (GEngine != nullptr)
	{
		GEngine->Exec(World, TEXT("world.env.wind 300 1 0.35"));
	}
	UE_LOG(LogWorldStudio, Display, TEXT("[E2bPROBE] wpoProbe=%d cardMi=%d"),
	       ProbeActor != nullptr ? 1 : 0, CardActor != nullptr ? 1 : 0);
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvE2bProbeCommand(
    TEXT("world.env.e2bprobe"),
    TEXT("E2b: 材质探针（4 张卡 4 组参数 + Plane UV0 实测）→ build/e2b/probe.png。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        TSharedPtr<FE2bRun> Run = MakeShared<FE2bRun>();
	        Run->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Run->World = World;
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;
	        GE2bRun = Run;
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float) -> bool
	            {
		            FE2bRun* State = GE2bRun.Get();
		            if (State == nullptr)
		            {
			            return false;
		            }
		            UWorld* W = State->World.Get();
		            if (W == nullptr)
		            {
			            GE2bRun.Reset();
			            return false;
		            }
		            const double Now = FPlatformTime::Seconds();
		            if (Now < State->Next)
		            {
			            return true;
		            }
		            APlayerController* PC = W->GetFirstPlayerController();
		            APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
		            if (PC == nullptr || Pawn == nullptr)
		            {
			            State->Next = Now + 0.25;
			            return true;
		            }
		            switch (State->Stage)
		            {
		            case 0:
			            StagePlayer(W, Pawn->GetActorLocation() + FVector(0.0f, 0.0f, 300000.0f),
			                        FRotator(0.0f, PC->GetControlRotation().Yaw, 0.0f));
			            State->Next = Now + 1.5;
			            State->Stage = 1;
			            return true;
		            case 1:
		            {
			            FVector Loc(0.0f);
			            FRotator Rot(0.0f);
			            PC->GetPlayerViewPoint(Loc, Rot);
			            State->Eye = Loc;
			            State->View = Rot;
			            E2bLogCamera(TEXT("probe"), Loc, Rot);
			            E2bProbeBuild(W, *State);
			            State->Next = Now + 3.0;
			            State->Stage = 2;
			            return true;
		            }
		            case 2:
			            E2bShot(TEXT("wpo_0"));
			            State->Next = Now + 0.5;
			            State->Stage = 6;
			            return true;
		            case 6:
			            E2bShot(TEXT("wpo_1"));
			            State->Next = Now + 0.5;
			            State->Stage = 7;
			            return true;
		            case 7:
			            E2bShot(TEXT("wpo_2"));
			            State->Next = Now + 1.0;
			            State->Stage = 3;
			            return true;
		            default:
		            {
			            E2bClear(*State);
			            const bool bQuit = State->bAutoQuit;
			            GE2bRun.Reset();
			            if (bQuit)
			            {
				            FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.env.e2bprobe"));
			            }
			            return false;
		            }
		            }
	            }),
	            0.0f);
        }));

// world.env.debuggeometry <0|1> - the only way to allow E2b debug geometry in a session.
static FAutoConsoleCommandWithWorldAndArgs GWorldEnvDebugGeometryCommand(
    TEXT("world.env.debuggeometry"),
    TEXT("E2b: 允许/禁止门禁用调试几何（棋盘背景、图集预览面）。默认 0，正常 -game 运行不会出现。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        GE2bDebugGeometry = Args.Num() > 0 && FCString::Atoi(*Args[0]) != 0;
	        UE_LOG(LogWorldStudio, Display, TEXT("[E2bSHOT] debug geometry = %s"),
	               GE2bDebugGeometry ? TEXT("ALLOWED") : TEXT("off"));
        }));


// ===========================================================================
// E3: acceptance-shot driver.  world.e3.run <group> [args...]
//
// One process per group, through the proven capture path (StagePlayer + FScreenshotRequest,
// see the file header). Files land in E:\\gameset\\build\\e3\\.
//
//   world.e3.run grass <tileX> <tileY> [yaw=35]   ground_grass_2m / _30m / _wide
//   world.e3.run hover <tileX> <tileY> [yaw=35]   hover_far.png + world.veg.hovercheck numbers
//   world.e3.run hoveronly                        hovercheck numbers only (no shot)
//   world.e3.run sky   <tileX> <tileY> [yaw=35]   sky_clouds_noon / sky_nocloud_noon / sky_clouds_golden
//   world.e3.run tod   <tileX> <tileY> [yaw=35]   timeofday_{dawn,noon,golden,dusk,night}
//   world.e3.run fx    <tileX> <tileY> [yaw=35]   shadows_150m / lut_off / lut_on / fog_off_noon / fog_on_noon
//   world.e3.run perf  <tileX> <tileY> [secs=8]   frame-time accumulation ([E3PERF] lines)
//
// The caller passes world.newgame <seed> and world.timepause 1 in -ExecCmds; the driver waits
// 8 s before its first step so the world, terrain and scatter exist.
//
// Camera Z is a DELTA above the simulated ground (resolved when the step runs), the same
// convention the E2b/E2c scripts used.
// ===========================================================================
#include "EngineUtils.h"
#include "FactorySceneLighting.h"
#include "FactoryWorldView.h"

namespace
{
const TCHAR* const E3ShotDirName = TEXT("build/e3");

FString E3ShotPath(const FString& Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E3ShotDirName), true);
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / E3ShotDirName /
	                                         (Name + TEXT(".png")));
}

void E3LogV(const TCHAR* Format, ...)
{
	TCHAR Buffer[1024];
	va_list Args;
	va_start(Args, Format);
	const TCHAR* FormatPtr = Format;
	FCString::GetVarArgs(Buffer, UE_ARRAY_COUNT(Buffer), FormatPtr, Args);
	va_end(Args);
	UE_LOG(LogWorldStudio, Display, TEXT("[E3] %s"), Buffer);
}

struct FE3Step
{
	/** 0 exec / 1 stage camera (Location.Z = delta above ground) / 2 shot / 3 quit / 4 perf+ / 5 perf- */
	int32 Kind = 0;
	float Delay = 1.0f;
	FString Text;
	FVector Location = FVector::ZeroVector;
	FRotator Rotation = FRotator::ZeroRotator;
	float Fov = 0.0f;
};

struct FE3Run
{
	TArray<FE3Step> Steps;
	int32 Index = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	bool bQuitOnFinish = true;
	TWeakObjectPtr<UWorld> World;

	/** frame-time accumulation (perf group) */
	FString PerfLabel;
	double Accum = 0.0;
	double TrimAccum = 0.0;
	int32 TrimFrames = 0;
	double Worst = 0.0;
	int32 Over16 = 0;
	TArray<float> Samples;
};

TSharedPtr<FE3Run> GE3Run;
FTSTicker::FDelegateHandle GE3Ticker;

void E3ReportPerf(FE3Run& Run)
{
	if (Run.Samples.Num() == 0)
	{
		E3LogV(TEXT("perf %s: no frames"), *Run.PerfLabel);
		return;
	}
	Run.Samples.Sort();
	const int32 Count = Run.Samples.Num();
	auto Pct = [&Run, Count](float P)
	{ return Run.Samples[FMath::Clamp(FMath::FloorToInt(Count * P), 0, Count - 1)]; };
	double Sum = 0.0;
	for (float Value : Run.Samples)
	{
		Sum += Value;
	}
	// p50/p95 were printed in SECONDS in the first E3 pass (0.01 = 10 ms) - convert like the rest.
	E3LogV(TEXT("perf %s: frames=%d avg=%.2f ms p50=%.2f p95=%.2f max=%.2f over16=%d trimmed=%.2f"),
	       *Run.PerfLabel, Count, static_cast<float>(1000.0 * Sum / Count),
	       static_cast<float>(1000.0 * Pct(0.50f)), static_cast<float>(1000.0 * Pct(0.95f)),
	       static_cast<float>(1000.0 * Run.Worst), Run.Over16,
	       static_cast<float>(1000.0 * Run.TrimAccum / FMath::Max(1, Run.TrimFrames)));
	Run.PerfLabel.Reset();
	Run.Accum = 0.0;
	Run.TrimAccum = 0.0;
	Run.TrimFrames = 0;
	Run.Worst = 0.0;
	Run.Over16 = 0;
	Run.Samples.Reset();
}

/** Put the camera somewhere and make the terrain window follow (same steps as world.s24shot). */
void E3StageCamera(UWorld* World, const FVector& Location, const FRotator& Rotation, float Fov)
{
	StagePlayer(World, Location, Rotation);
	if (APlayerController* PC = World->GetFirstPlayerController())
	{
		if (Fov > 1.0f && PC->PlayerCameraManager != nullptr)
		{
			PC->PlayerCameraManager->SetFOV(Fov);
		}
	}
	const int32 TileX = FMath::FloorToInt(Location.X / 100.0f);
	const int32 TileY = FMath::FloorToInt(Location.Y / 100.0f);
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		It->TerrainTilesPerSide = FMath::Max(It->TerrainTilesPerSide, 320);
		It->SetTerrainCenter(TileX, TileY);
		break;
	}
	for (TActorIterator<AFactorySceneLighting> It(World); It; ++It)
	{
		It->SetupScene(Location, 4000.0f);
		It->RefreshReflectionCaptures(/*bFastRender=*/true);
		break;
	}
}

void E3PushExec(FE3Run& Run, float Delay, const TCHAR* Cmd)
{
	FE3Step Step;
	Step.Kind = 0;
	Step.Delay = Delay;
	Step.Text = Cmd;
	Run.Steps.Add(MoveTemp(Step));
}

void E3PushStage(FE3Run& Run, float Delay, int32 TileX, int32 TileY, float DeltaZMeters,
                 float Pitch, float Yaw, float Fov = 0.0f)
{
	FE3Step Step;
	Step.Kind = 1;
	Step.Delay = Delay;
	Step.Location = FVector(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, DeltaZMeters * 100.0f);
	Step.Rotation = FRotator(Pitch, Yaw, 0.0f);
	Step.Fov = Fov;
	Run.Steps.Add(MoveTemp(Step));
}

void E3PushShot(FE3Run& Run, float Delay, const TCHAR* Name)
{
	FE3Step Step;
	Step.Kind = 2;
	Step.Delay = Delay;
	Step.Text = Name;
	Run.Steps.Add(MoveTemp(Step));
}

void E3PushPerf(FE3Run& Run, float Delay, const TCHAR* Label)
{
	FE3Step Step;
	Step.Kind = 4;
	Step.Delay = Delay;
	Step.Text = Label;
	Run.Steps.Add(MoveTemp(Step));
	FE3Step Stop;
	Stop.Kind = 5;
	Stop.Delay = 8.0f;
	Run.Steps.Add(MoveTemp(Stop));
}

void E3PushQuit(FE3Run& Run, float Delay)
{
	FE3Step Step;
	Step.Kind = 3;
	Step.Delay = Delay;
	Run.Steps.Add(MoveTemp(Step));
}

bool TickE3Run(float DeltaTime)
{
	FE3Run* Run = GE3Run.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GE3Run.Reset();
		return false;
	}
	if (!Run->PerfLabel.IsEmpty() && DeltaTime < 0.5f)
	{
		Run->Accum += DeltaTime;
		Run->Samples.Add(DeltaTime);
		Run->Worst = FMath::Max(Run->Worst, static_cast<double>(DeltaTime));
		if (DeltaTime > 0.0166f)
		{
			++Run->Over16;
		}
		if (DeltaTime < 0.05f)
		{
			Run->TrimAccum += DeltaTime;
			++Run->TrimFrames;
		}
	}

	const double Now = FPlatformTime::Seconds();
	if (Now < Run->StartAt)
	{
		return true;
	}
	if (Run->Index >= Run->Steps.Num())
	{
		GE3Run.Reset();
		return false;
	}
	if (Now < Run->Next)
	{
		return true;
	}
	const FE3Step& Step = Run->Steps[Run->Index++];
	Run->Next = Now + Step.Delay;
	switch (Step.Kind)
	{
	case 0:
		E3LogV(TEXT("exec: %s"), *Step.Text);
		GEngine->Exec(World, *Step.Text);
		break;
	case 1:
	{
		const FVector Target(Step.Location.X, Step.Location.Y,
		                     GroundAt(World, Step.Location.X, Step.Location.Y) + Step.Location.Z);
		E3LogV(TEXT("stage: (%.0f,%.0f,%.0f) pitch=%.1f yaw=%.1f fov=%.0f"), Target.X, Target.Y,
		       Target.Z, Step.Rotation.Pitch, Step.Rotation.Yaw, Step.Fov);
		E3StageCamera(World, Target, Step.Rotation, Step.Fov);
		break;
	}
	case 2:
	{
		const FString Path = E3ShotPath(Step.Text);
		FScreenshotRequest::RequestScreenshot(Path, /*bShowInUI=*/false,
		                                      /*bAddFilenameSuffix=*/false);
		E3LogV(TEXT("shot %s -> %s"), *Step.Text, *Path);
		break;
	}
	case 3:
	{
		E3LogV(TEXT("sequence done"));
		const bool bQuit = Run->bQuitOnFinish;
		GE3Run.Reset();
		if (bQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.e3.run"));
		}
		return false;
	}
	case 4:
		E3LogV(TEXT("perf start: %s"), *Step.Text);
		Run->PerfLabel = Step.Text;
		Run->Samples.Reset();
		Run->Accum = 0.0;
		Run->TrimAccum = 0.0;
		Run->TrimFrames = 0;
		Run->Worst = 0.0;
		Run->Over16 = 0;
		break;
	case 5:
		E3ReportPerf(*Run);
		break;
	default:
		break;
	}
	return true;
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GE3RunCommand(
    TEXT("world.e3.run"),
    TEXT("E3: acceptance shots. world.e3.run <grass|hover|hoveronly|sky|tod|fx|perf> <tileX> <tileY> [yaw|secs]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr || Args.Num() == 0)
	        {
		        UE_LOG(LogWorldStudio, Warning, TEXT("[E3] world.e3.run <group> <tileX> <tileY> [yaw]"));
		        return;
	        }
	        const FString Group = Args[0].ToLower();
	        const int32 TileX = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 0;
	        const int32 TileY = Args.Num() > 2 ? FCString::Atoi(*Args[2]) : 0;
	        const float Yaw = Args.Num() > 3 ? FCString::Atof(*Args[3]) : 35.0f;

	        TSharedPtr<FE3Run> Run = MakeShared<FE3Run>();
	        Run->World = World;
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;

	        if (Group == TEXT("grass"))
	        {
		        // 2 m: ground texture reads as grass + soil patches; 30 m: layering; 120 m: biome.
		        // Noon light (12.2 h): a low sun leaves every grass card back-lit and the meadow in
		        // tree shadow, which reads as "black dots" instead of grass.
		        E3PushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 12.2"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 2.0f, -8.0f, Yaw);
		        E3PushExec(*Run, 6.0f, TEXT("world.veg.rebuild"));
		        E3PushShot(*Run, 2.0f, TEXT("ground_grass_2m"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 30.0f, -25.0f, Yaw);
		        E3PushExec(*Run, 3.5f, TEXT("world.veg.rebuild"));
		        E3PushShot(*Run, 2.0f, TEXT("ground_grass_30m"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 120.0f, -40.0f, Yaw);
		        E3PushExec(*Run, 3.5f, TEXT("world.veg.rebuild"));
		        E3PushShot(*Run, 2.0f, TEXT("ground_grass_wide"));
		        E3PushExec(*Run, 1.0f, TEXT("world.selfcheck 1 40"));
	        }
	        else if (Group == TEXT("hover"))
	        {
		        // E2b's hover_far framing (40 m up, 2 deg down): the trees the lead saw floating.
		        E3PushStage(*Run, 1.0f, TileX, TileY, 40.0f, 2.0f, Yaw);
		        E3PushExec(*Run, 6.0f, TEXT("world.veg.rebuild"));
		        E3PushShot(*Run, 2.0f, TEXT("hover_far"));
		        E3PushExec(*Run, 1.0f, TEXT("world.veg.hovercheck 4000"));
		        E3PushQuit(*Run, 4.0f);
	        }
	        else if (Group == TEXT("hoveronly"))
	        {
		        E3PushStage(*Run, 1.0f, TileX, TileY, 40.0f, 2.0f, Yaw);
		        E3PushExec(*Run, 8.0f, TEXT("world.veg.rebuild"));
		        E3PushExec(*Run, 2.0f, TEXT("world.veg.hovercheck 4000"));
		        E3PushExec(*Run, 1.0f, TEXT("world.veg.stats"));
		        E3PushQuit(*Run, 4.0f);
	        }
	        else if (Group == TEXT("sky"))
	        {
		        E3PushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 12.4"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 60.0f, 4.0f, Yaw);
		        E3PushExec(*Run, 6.0f, TEXT("world.veg.rebuild"));
		        E3PushShot(*Run, 3.0f, TEXT("sky_clouds_noon"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos clouds 0"));
		        E3PushShot(*Run, 3.0f, TEXT("sky_nocloud_noon"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos clouds 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 17.7"));
		        E3PushShot(*Run, 3.0f, TEXT("sky_clouds_golden"));
		        E3PushQuit(*Run, 1.0f);
	        }
	        else if (Group == TEXT("tod"))
	        {
		        E3PushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        // 太阳高度角（MaxSunElevation=62°）：5.5h=-8.1° 6.3h=+4.9° 12.4h=+61.7°
		        // 17.7h=+5.0° 18.4h=-6.5° 19.6h=-19.2° 21.5h=-44°。取 5 档 + 1 张星空补图。
		        struct FHourShot { const TCHAR* Name; float Hour; };
		        const FHourShot Shots[] = {
		            {TEXT("timeofday_dawn"), 5.5f},    // 黎明：predawn（-8.1°，太阳未出）
		            {TEXT("timeofday_noon"), 12.4f},   // 正午：noon（61.7°）
		            {TEXT("timeofday_golden"), 17.7f}, // 黄金：golden（+5.0°，暖低角）
		            {TEXT("timeofday_dusk"), 18.4f},   // 暮光：twilight（-6.5°）
		            {TEXT("timeofday_night"), 19.6f},  // 夜：moonlit（-19.2°）
		            {TEXT("timeofday_night_starry"), 21.5f}, // 深夜：starry（-44°）
		        };
		        for (const FHourShot& Shot : Shots)
		        {
			        E3PushExec(*Run, 1.0f, *FString::Printf(TEXT("world.time %.2f"), Shot.Hour));
			        E3PushStage(*Run, 1.0f, TileX, TileY, 35.0f, -6.0f, Yaw);
			        E3PushShot(*Run, 4.5f, Shot.Name);
		        }
		        E3PushQuit(*Run, 1.0f);
	        }
	        else if (Group == TEXT("e2c"))
	        {
		        // Exact E2c framing (tile 428,-763 / 30 m / pitch -25 / yaw 35 / FOV 90) so the new
		        // render can be diffed against build/e2c/terrain_after.png one-for-one.
		        E3PushExec(*Run, 1.0f, TEXT("world.time 15.0"));
		        E3PushStage(*Run, 1.0f, 428, -763, 30.0f, -25.0f, 35.0f, 90.0f);
		        E3PushExec(*Run, 6.0f, TEXT("world.veg.rebuild"));
		        E3PushShot(*Run, 2.5f, TEXT("terrain_after_e3"));
		        E3PushQuit(*Run, 1.0f);
	        }
	        else if (Group == TEXT("diag"))
	        {
		        // one-run isolation of the E3 atmosphere layers: sky dome / LUT / clouds / fog
		        E3PushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 12.4"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos lut 0"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos clouds 0"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos domeint 0"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 60.0f, 4.0f, Yaw);
		        E3PushShot(*Run, 5.0f, TEXT("diag_plain"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos domeint 0.02"));
		        E3PushShot(*Run, 2.0f, TEXT("diag_dome002"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos domeint 0.4"));
		        E3PushShot(*Run, 2.0f, TEXT("diag_dome04"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos domeint 1.0"));
		        E3PushShot(*Run, 2.0f, TEXT("diag_dome10"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos lut 1"));
		        E3PushShot(*Run, 2.0f, TEXT("diag_lut"));
		        E3PushQuit(*Run, 1.0f);
	        }
	        else if (Group == TEXT("diag2"))
	        {
		        // same isolation, second pass: no dome at all / dome at 0.15 / noon clouds on
		        E3PushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 12.4"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos clouds 0"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos auto 0"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 60.0f, 4.0f, Yaw);
		        E3PushShot(*Run, 5.0f, TEXT("diag_nodome"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos auto 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos domeint 0.15"));
		        E3PushShot(*Run, 2.5f, TEXT("diag_dome015"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos domeint 0.5"));
		        E3PushShot(*Run, 2.5f, TEXT("diag_dome05"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos domeint 0.15"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos clouds 1"));
		        E3PushShot(*Run, 2.5f, TEXT("diag_clouds015"));
		        E3PushQuit(*Run, 1.0f);
	        }
	        else if (Group == TEXT("sky2"))
	        {
		        // cloud parameter sweep at noon (same camera): altitude / coverage / density
		        E3PushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 12.4"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 60.0f, 4.0f, Yaw);
		        E3PushShot(*Run, 6.0f, TEXT("sky_v_a_high_thin"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos bottom 1.6 4.5"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos coverage 0.65"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos density 0.025"));
		        E3PushShot(*Run, 2.5f, TEXT("sky_v_b_mid"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos bottom 1.1 3.2"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos coverage 0.75"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos density 0.04"));
		        E3PushShot(*Run, 2.5f, TEXT("sky_v_c_low_dense"));
		        E3PushQuit(*Run, 1.0f);
	        }
	        else if (Group == TEXT("fx2"))
	        {
		        // FX acceptance, second pass: fog density A/B at noon + long shadows at a low sun.
		        E3PushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 12.4"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 110.0f, -32.0f, Yaw);
		        E3PushExec(*Run, 5.0f, TEXT("world.look fog 0.007"));
		        E3PushShot(*Run, 2.0f, TEXT("fog_on_noon"));
		        E3PushExec(*Run, 1.0f, TEXT("world.look fog 0.0"));
		        E3PushShot(*Run, 2.0f, TEXT("fog_off_noon"));
		        E3PushExec(*Run, 1.0f, TEXT("world.look fog 0.007"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos lut 0"));
		        E3PushShot(*Run, 2.0f, TEXT("lut_off"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos lut 1"));
		        E3PushShot(*Run, 2.0f, TEXT("lut_on"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 16.6"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 60.0f, -18.0f, Yaw);
		        E3PushShot(*Run, 4.5f, TEXT("shadows_150m"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 12.0f, -6.0f, Yaw);
		        E3PushShot(*Run, 4.5f, TEXT("shadows_ground"));
		        E3PushQuit(*Run, 1.0f);
	        }
	        else if (Group == TEXT("fx3"))
	        {
		        // Volumetric-fog A/B (the on/off that actually changes the image is the volumetric
		        // pass, not the height-fog density: see fog_on_noon vs fog_off_noon diff < 2% px).
		        E3PushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.look fog 0.008"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 12.4"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 110.0f, -32.0f, Yaw);
		        E3PushExec(*Run, 5.0f, TEXT("world.atmos fog 0"));
		        E3PushShot(*Run, 2.5f, TEXT("fog_noon_volumetric_off"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos fog 1"));
		        E3PushShot(*Run, 2.5f, TEXT("fog_noon_volumetric_on"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 17.7"));
		        E3PushExec(*Run, 1.0f, TEXT("world.look fog 0.016"));
		        E3PushShot(*Run, 4.5f, TEXT("fog_dusk_on"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos fog 0"));
		        E3PushShot(*Run, 2.5f, TEXT("fog_dusk_off"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos fog 1"));
		        E3PushQuit(*Run, 1.0f);
	        }
	        else if (Group == TEXT("fx"))
	        {
		        E3PushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 15.0"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 110.0f, -32.0f, Yaw);
		        E3PushExec(*Run, 5.0f, TEXT("world.veg.rebuild"));
		        E3PushShot(*Run, 2.0f, TEXT("shadows_150m"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos lut 0"));
		        E3PushShot(*Run, 2.0f, TEXT("lut_off"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos lut 1"));
		        E3PushShot(*Run, 2.0f, TEXT("lut_on"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos fog 0"));
		        E3PushShot(*Run, 2.0f, TEXT("fog_off_noon"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos fog 1"));
		        E3PushShot(*Run, 2.0f, TEXT("fog_on_noon"));
		        E3PushQuit(*Run, 1.0f);
	        }
	        else if (Group == TEXT("perf"))
	        {
		        // E3 perf protocol: same camera, one run, two windows.
		        //   after  = volumetric clouds + volumetric fog + 12-slot HDRI sky active
		        //   before = both atmosphere passes off (r.VolumetricCloud 0 / r.VolumetricFog 0)
		        E3PushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.time 12.4"));
		        E3PushStage(*Run, 1.0f, TileX, TileY, 40.0f, -12.0f, Yaw);
		        E3PushExec(*Run, 6.0f, TEXT("world.veg.rebuild"));
		        E3PushPerf(*Run, 3.0f, TEXT("after_atmosphere"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos clouds 0"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos fog 0"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos domeint 0"));
		        E3PushPerf(*Run, 3.0f, TEXT("before_atmosphere"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos clouds 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos fog 1"));
		        E3PushExec(*Run, 1.0f, TEXT("world.atmos domeint 0.15"));
		        E3PushPerf(*Run, 3.0f, TEXT("after_atmosphere_again"));
		        E3PushQuit(*Run, 1.0f);
	        }
	        else
	        {
		        UE_LOG(LogWorldStudio, Warning, TEXT("[E3] unknown group %s"), *Group);
		        return;
	        }

	        GE3Run = Run;
	        if (!GE3Ticker.IsValid())
	        {
		        GE3Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
		            [](float Delta) -> bool
		            {
			            if (!GE3Run.IsValid())
			            {
				            GE3Ticker.Reset();
				            return false;
			            }
			            return TickE3Run(Delta);
		            }),
		            0.0f);
	        }
	        UE_LOG(LogWorldStudio, Display, TEXT("[E3] run %s: %d steps, starts in 8 s"), *Group,
	               Run->Steps.Num());
        }));

// world.e3.findbiome <plains|forest> [weight>=180] [radiusMeters=4000]
// Scans SampleBiomeWeights on a 32 m lattice around the spawn and prints the strongest grass
// (plains) / forest tiles, so the E3 ground shots are taken on grass and not in the desert.
static FAutoConsoleCommandWithWorldAndArgs GE3FindBiomeCommand(
    TEXT("world.e3.findbiome"),
    TEXT("E3: 群系采样找草地/森林坐标 world.e3.findbiome <plains|forest> [weight=180] [radiusMeters=4000]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        USimSubsystem* Sim = World != nullptr ? USimSubsystem::Get(World) : nullptr;
	        if (Sim == nullptr || !Sim->IsRuntimeReady())
	        {
		        UE_LOG(LogWorldStudio, Warning, TEXT("[E3] findbiome: simulation not ready"));
		        return;
	        }
	        const FString Kind = Args.Num() > 0 ? Args[0].ToLower() : TEXT("plains");
	        const int32 Threshold = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 180;
	        const int32 RadiusMeters = Args.Num() > 2 ? FCString::Atoi(*Args[2]) : 4000;
	        const bool bForest = Kind.StartsWith(TEXT("forest"));
	        const bool bMixed = Kind.StartsWith(TEXT("mixed"));
	        const int32 Wanted = bForest ? 1 : 0;   // Biome::Forest = 1, Biome::Plains = 0
	        const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	        const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	        int32 CenterX = 0;
	        int32 CenterY = 0;
	        if (APlayerController* PC = World->GetFirstPlayerController())
	        {
		        if (APawn* Pawn = PC->GetPawn())
		        {
			        CenterX = FMath::FloorToInt(Pawn->GetActorLocation().X / 100.0f);
			        CenterY = FMath::FloorToInt(Pawn->GetActorLocation().Y / 100.0f);
		        }
	        }
	        UE_LOG(LogWorldStudio, Display, TEXT("[E3BIOME] centre tile=(%d,%d)"), CenterX, CenterY);

	        struct FHit
	        {
		        int32 TileX = 0;
		        int32 TileY = 0;
		        int32 Weight = 0;
		        int32 HeightCm = 0;
		        FString Weights;
	        };
	        TArray<FHit> Hits;
	        for (int32 TileY = CenterY - RadiusMeters; TileY <= CenterY + RadiusMeters; TileY += 32)
	        {
		        for (int32 TileX = CenterX - RadiusMeters; TileX <= CenterX + RadiusMeters; TileX += 32)
		        {
			        const World::WorldGen::BiomeWeights Weights =
			            Terrain.SampleBiomeWeights(TileX, TileY);
			        const int32 Value = static_cast<int32>(Weights.Value[Wanted]);
			        const int32 Plains = static_cast<int32>(Weights.Value[0]);
			        const int32 Forest = static_cast<int32>(Weights.Value[1]);
			        if (bMixed)
			        {
				        if (Plains < Threshold || Forest < Threshold)
				        {
					        continue;
				        }
			        }
			        else if (Value < Threshold)
			        {
				        continue;
			        }
			        FHit Hit;
			        Hit.TileX = TileX;
			        Hit.TileY = TileY;
			        Hit.Weight = bMixed ? FMath::Min(Plains, Forest) : Value;
			        Hit.HeightCm = Terrain.SampleHeightCm(TileX, TileY);
			        Hit.Weights = FString::Printf(TEXT("%d/%d/%d/%d/%d/%d/%d"), Weights.Value[0],
			                                      Weights.Value[1], Weights.Value[2], Weights.Value[3],
			                                      Weights.Value[4], Weights.Value[5], Weights.Value[6]);
			        Hits.Add(MoveTemp(Hit));
		        }
	        }
	        Hits.Sort([](const FHit& A, const FHit& B) { return A.Weight > B.Weight; });
	        UE_LOG(LogWorldStudio, Display,
	               TEXT("[E3BIOME] %s weight>=%d radius=%dm hits=%d (plains/forest/desert/volcano/"
	                    "ocean/alpine/lake)"),
	               *Kind, Threshold, RadiusMeters, Hits.Num());
	        TArray<FIntPoint> Chosen;
	        for (const FHit& Hit : Hits)
	        {
		        bool bTooClose = false;
		        for (const FIntPoint& Other : Chosen)
		        {
			        if (FMath::Abs(Other.X - Hit.TileX) < 500 && FMath::Abs(Other.Y - Hit.TileY) < 500)
			        {
				        bTooClose = true;
				        break;
			        }
		        }
		        if (bTooClose)
		        {
			        continue;
		        }
		        Chosen.Add(FIntPoint(Hit.TileX, Hit.TileY));
		        UE_LOG(LogWorldStudio, Display,
		               TEXT("[E3BIOME] #%d tile=(%d,%d) weight=%d ground=%.1fm all=%s"),
		               Chosen.Num(), Hit.TileX, Hit.TileY, Hit.Weight,
		               static_cast<float>(Hit.HeightCm) / 100.0f, *Hit.Weights);
		        if (Chosen.Num() >= 8)
		        {
			        break;
		        }
	        }
	        if (Hits.Num() == 0)
	        {
		        UE_LOG(LogWorldStudio, Warning, TEXT("[E3BIOME] no tile with %s weight >= %d"),
		               *Kind, Threshold);
	        }
        }));

// world.e3.findlayer [plainsMin=180] [radiusMeters=3000]
// Grass tile with the most forest influence: plains >= plainsMin (a real grass biome) sorted by
// the forest weight, so the S50 material shows meadow + litter layering in one frame.
static FAutoConsoleCommandWithWorldAndArgs GE3FindLayerCommand(
    TEXT("world.e3.findlayer"),
    TEXT("E3: 草地点（plains>=180，按 forest 权重排序，取层次最丰富）world.e3.findlayer [plainsMin=180] [radius=3000]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        USimSubsystem* Sim = World != nullptr ? USimSubsystem::Get(World) : nullptr;
	        if (Sim == nullptr || !Sim->IsRuntimeReady())
	        {
		        return;
	        }
	        const int32 PlainsMin = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 180;
	        const int32 RadiusMeters = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 3000;
	        const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	        const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	        int32 CenterX = 0;
	        int32 CenterY = 0;
	        if (APlayerController* PC = World->GetFirstPlayerController())
	        {
		        if (APawn* Pawn = PC->GetPawn())
		        {
			        CenterX = FMath::FloorToInt(Pawn->GetActorLocation().X / 100.0f);
			        CenterY = FMath::FloorToInt(Pawn->GetActorLocation().Y / 100.0f);
		        }
	        }
	        struct FHit
	        {
		        int32 TileX = 0;
		        int32 TileY = 0;
		        int32 Plains = 0;
		        int32 Forest = 0;
		        int32 HeightCm = 0;
	        };
	        TArray<FHit> Hits;
	        for (int32 TileY = CenterY - RadiusMeters; TileY <= CenterY + RadiusMeters; TileY += 24)
	        {
		        for (int32 TileX = CenterX - RadiusMeters; TileX <= CenterX + RadiusMeters; TileX += 24)
		        {
			        const World::WorldGen::BiomeWeights Weights =
			            Terrain.SampleBiomeWeights(TileX, TileY);
			        const int32 Plains = static_cast<int32>(Weights.Value[0]);
			        if (Plains < PlainsMin)
			        {
				        continue;
			        }
			        FHit Hit;
			        Hit.TileX = TileX;
			        Hit.TileY = TileY;
			        Hit.Plains = Plains;
			        Hit.Forest = static_cast<int32>(Weights.Value[1]);
			        Hit.HeightCm = Terrain.SampleHeightCm(TileX, TileY);
			        Hits.Add(MoveTemp(Hit));
		        }
	        }
	        Hits.Sort([](const FHit& A, const FHit& B) { return A.Forest > B.Forest; });
	        UE_LOG(LogWorldStudio, Display, TEXT("[E3LAYER] plains>=%d radius=%dm hits=%d"), PlainsMin,
	               RadiusMeters, Hits.Num());
	        int32 Printed = 0;
	        TArray<FIntPoint> Chosen;
	        for (const FHit& Hit : Hits)
	        {
		        bool bTooClose = false;
		        for (const FIntPoint& Other : Chosen)
		        {
			        if (FMath::Abs(Other.X - Hit.TileX) < 400 && FMath::Abs(Other.Y - Hit.TileY) < 400)
			        {
				        bTooClose = true;
				        break;
			        }
		        }
		        if (bTooClose)
		        {
			        continue;
		        }
		        Chosen.Add(FIntPoint(Hit.TileX, Hit.TileY));
		        UE_LOG(LogWorldStudio, Display,
		               TEXT("[E3LAYER] #%d tile=(%d,%d) plains=%d forest=%d ground=%.1fm"), ++Printed,
		               Hit.TileX, Hit.TileY, Hit.Plains, Hit.Forest,
		               static_cast<float>(Hit.HeightCm) / 100.0f);
		        if (Printed >= 8)
		        {
			        break;
		        }
	        }
        }));
