// world - S39/S39b acceptance command: third-person evidence shots of the S39 protagonist.
//
//   world.s39shot [AutoQuit=1]
//       3 x 1920x1080 screenshots into Saved/Screenshots/S39/, one per locomotion
//       state, each framed so both legs and both shoes are inside the frame:
//         S39_01_front_idle.png  - front view, Idle
//         S39_02_side_walk.png   - left profile, Walk band (200 cm/s)
//         S39_03_back_run.png    - back view, Run band (400 cm/s)
//
// The pawn yaw is pinned (bUseControllerRotationYaw=false) and only the control
// rotation moves, so the visible side is decided by (camera yaw - pawn yaw):
// +180 front, +90 profile, +0 back. The movement key is then chosen so the pawn
// still translates along its own facing (a real walk cycle, not a strafe slide).
//
// Read-only w.r.t. Core/Sim; no save-format changes.

#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"

#include "Components/SkeletalMeshComponent.h"
#include "Containers/Ticker.h"
#include "DrawDebugHelpers.h"
#include "Engine/SkeletalMesh.h"
#include "CollisionQueryParams.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputCoreTypes.h"
#include "InputKeyEventArgs.h"
#include "UnrealClient.h"

#include "FactoryCharacter.h"
#include "FactoryGameFlow.h"
#include "FactoryHUDWidget.h"
#include "FactoryPlayerController.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS39, Log, All);

namespace
{
constexpr float PawnYaw = 30.0f;
constexpr float CameraPitch = -1.0f;
constexpr float ShotArmLength = 290.0f;
// Offset from the pawn facing to the idle camera. 180 is dead front; 150 keeps the
// shot readable as a front view while separating the two legs of the authored stance.
constexpr float IdleCameraOffset = 150.0f;
constexpr float WalkBandSpeed = 200.0f; // cm/s, inside the Walk band (< RunSpeedThreshold 300)

void InjectKey(APlayerController* PC, const FKey& Key, EInputEvent Event, float Amount = 1.0f)
{
	if (PC == nullptr)
	{
		return;
	}
	FInputKeyEventArgs Args = FInputKeyEventArgs::CreateSimulated(Key, Event, Amount);
	PC->InputKey(Args);
}

void TakeScreenshot(const TCHAR* Name)
{
	const FString Directory =
	    FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S39"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, FString(Name) + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/false, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS39, Display, TEXT("[S39][SHOT] requested %s"), *Path);
}

USpringArmComponent* FindThirdPersonBoom(AFactoryCharacter* Character)
{
	if (Character == nullptr)
	{
		return nullptr;
	}
	TArray<UActorComponent*> Components;
	Character->GetComponents(USpringArmComponent::StaticClass(), Components);
	for (UActorComponent* Component : Components)
	{
		USpringArmComponent* Boom = Cast<USpringArmComponent>(Component);
		if (Boom != nullptr && Boom->GetFName() == TEXT("ThirdPersonBoom"))
		{
			return Boom;
		}
	}
	return nullptr;
}

/** Portrait spot: open plain near the L_World spawn, away from machines and pipes. */
bool TeleportForPortrait(AFactoryPlayerController* PC, AFactoryCharacter* Character,
                         USimSubsystem& Sim)
{
	if (PC == nullptr || Character == nullptr)
	{
		return false;
	}
	const float Ground = static_cast<float>(Sim.GetRuntime().GroundHeightCm(0, 25));
	// S39b: the sim's tile height is a coarse spline sample and can sit 40+ cm below the
	// rendered/collidable terrain mesh, which buried the capsule (and the legs) in the
	// hillside. Place the pawn on the real surface instead: trace straight down.
	float SurfaceZ = Ground;
	if (UWorld* World = PC->GetWorld())
	{
		FHitResult GroundHit;
		FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(S39bPortraitGround), false, Character);
		const FVector TraceStart(50.0f, 2550.0f, Ground + 1500.0f);
		const FVector TraceEnd(50.0f, 2550.0f, Ground - 1500.0f);
		if (World->LineTraceSingleByChannel(GroundHit, TraceStart, TraceEnd, ECC_WorldStatic,
		                                    QueryParams))
		{
			SurfaceZ = static_cast<float>(GroundHit.ImpactPoint.Z);
		}
	}
	UE_LOG(LogWorldS39, Display,
	       TEXT("[S39][SHOT] portrait ground: sim=%.1f surface=%.1f delta=%.1f"), Ground,
	       SurfaceZ, SurfaceZ - Ground);
	const FVector Location(50.0f, 2550.0f, SurfaceZ + 96.0f + 4.0f);
	Character->GetCharacterMovement()->StopMovementImmediately();
	Character->SetActorLocation(Location, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
	// Pin the pawn so the camera alone decides which side of the body is shown.
	// bUseControllerRotationYaw would snap the pawn back to the camera yaw, so
	// release it for this evidence session only.
	Character->bUseControllerRotationYaw = false;
	Character->SetActorRotation(FRotator(0.0f, PawnYaw, 0.0f));
	PC->SetControlRotation(FRotator(CameraPitch, PawnYaw + IdleCameraOffset, 0.0f));
	return true;
}
} // namespace

struct FS39ShotState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	TWeakObjectPtr<AFactoryCharacter> Character;
	TWeakObjectPtr<USimSubsystem> Sim;
	int32 Step = 0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	// While true the shot keeps the survival shield at zero, which is the game's own
	// Walk-band slowdown (0.5x -> MaxWalkSpeed 200 cm/s).
	bool bWalkPhase = false;
	// Forensic overlay: paint the CPU-skinned vertex cloud and the leg bone chains.
	bool bDebugSkin = false;
	bool bBoomAdjusted = false;
	float SavedArmLength = 0.0f;
	// Evidence bookkeeping: every required state must be observed once.
	bool bSeenIdle = false;
	bool bSeenWalk = false;
	bool bSeenRun = false;
};

TSharedPtr<FS39ShotState> GShotState;
FTSTicker::FDelegateHandle GShotTicker;

namespace
{
void LogBones(AFactoryCharacter* Character, const TCHAR* Tag)
{
	USkeletalMeshComponent* Mesh = Character != nullptr ? Character->GetMesh() : nullptr;
	if (Mesh == nullptr)
	{
		return;
	}
	const FTransform Comp = Mesh->GetComponentTransform();
	const FVector Pelvis = Mesh->GetBoneLocation(TEXT("pelvis"));
	const FVector Head = Mesh->GetBoneLocation(TEXT("head"));
	const FVector FootL = Mesh->GetBoneLocation(TEXT("foot_l"));
	const FVector FootR = Mesh->GetBoneLocation(TEXT("foot_r"));
	UE_LOG(LogWorldS39, Display,
	       TEXT("[S39][SHOT] %s comp_loc=%s rot=%s pelvis=%s head=%s foot_l=%s foot_r=%s "
	            "bounds_o=%s bounds_e=%s"),
	       Tag, *Comp.GetLocation().ToString(), *Comp.Rotator().ToString(), *Pelvis.ToString(),
	       *Head.ToString(), *FootL.ToString(), *FootR.ToString(), *Mesh->Bounds.Origin.ToString(),
	       *Mesh->Bounds.BoxExtent.ToString());
}

// S39b: dump what UE actually imported, so a bad bind pose can be told apart from bad
// skin weights.  Logs (a) the reference-skeleton bind pose next to the current bone
// positions in component space and (b) the CPU-skinned vertex bounds, which is what the
// renderer draws.
void LogBindAndSkin(USkeletalMeshComponent* Mesh, const TCHAR* Tag, bool bDrawDebug = false)
{
	USkeletalMesh* Asset = Mesh != nullptr ? Mesh->GetSkeletalMeshAsset() : nullptr;
	if (Asset == nullptr)
	{
		return;
	}
	const FReferenceSkeleton& Ref = Asset->GetRefSkeleton();
	const TArray<FTransform>& RefPose = Ref.GetRefBonePose();
	const FTransform Comp = Mesh->GetComponentTransform();
	UE_LOG(LogWorldS39, Display,
	       TEXT("[S39][BIND] %s asset=%s skel=%s bones=%d refbones=%d comp_scale=%s"),
	       Tag, *Asset->GetPathName(), *GetNameSafe(Asset->GetSkeleton()), Mesh->GetNumBones(),
	       RefPose.Num(), *Comp.GetScale3D().ToString());

	static const TCHAR* const BoneNames[] = {TEXT("pelvis"), TEXT("head"), TEXT("thigh_l"),
	                                         TEXT("calf_l"), TEXT("foot_l"), TEXT("thigh_r"),
	                                         TEXT("calf_r"), TEXT("foot_r")};
	UE_LOG(LogWorldS39, Display,
	       TEXT("[S39][BIND] %s bone0=%s bind0_local=%s refpose0=%s"), Tag,
	       *Ref.GetBoneName(0).ToString(), *RefPose[0].GetTranslation().ToString(),
	       *Mesh->GetRefPosePosition(0).ToString());
	for (const TCHAR* Name : BoneNames)
	{
		const int32 Index = Ref.FindBoneIndex(FName(Name));
		if (Index == INDEX_NONE)
		{
			continue;
		}
		const FVector RefPos = RefPose[Index].GetTranslation();
		const FVector RefComp = Mesh->GetRefPosePosition(Index);
		const FVector CurPos = Comp.InverseTransformPosition(Mesh->GetBoneLocation(FName(Name)));
		UE_LOG(LogWorldS39, Display,
		       TEXT("[S39][BIND] bone=%s idx=%d par=%d bind_local=%s bind_comp=%s cur_comp=%s"),
		       Name, Index, Ref.GetParentIndex(Index), *RefPos.ToString(), *RefComp.ToString(),
		       *CurPos.ToString());
	}

	FSkeletalMeshRenderData* RenderData = Asset->GetResourceForRendering();
	if (RenderData == nullptr || RenderData->LODRenderData.Num() == 0)
	{
		return;
	}
	FSkeletalMeshLODRenderData& LOD = RenderData->LODRenderData[0];
	FSkinWeightVertexBuffer* SkinWeights = LOD.GetSkinWeightVertexBuffer();
	if (SkinWeights == nullptr)
	{
		return;
	}
	TArray<FVector3f> Skinned;
	TArray<FMatrix44f> Cache;
	Mesh->GetCurrentRefToLocalMatrices(Cache, 0);
	USkinnedMeshComponent::ComputeSkinnedPositions(Mesh, Skinned, Cache, LOD, *SkinWeights);
	double MinZ = TNumericLimits<double>::Max();
	double MaxZ = -TNumericLimits<double>::Max();
	int32 Below20 = 0;
	for (const FVector3f& P : Skinned)
	{
		MinZ = FMath::Min<double>(MinZ, P.Z);
		MaxZ = FMath::Max<double>(MaxZ, P.Z);
		Below20 += P.Z < 20.0f ? 1 : 0;
	}
	UE_LOG(LogWorldS39, Display,
	       TEXT("[S39][SKIN] %s verts=%d skinned_z=%.1f..%.1f below20cm=%d"), Tag, Skinned.Num(),
	       MinZ, MaxZ, Below20);

	// S39b: paint the CPU-skinned cloud and the leg bone chain on top of the shaded mesh.
	// A screenshot then shows whether the rendered silhouette matches the skinning data
	// (green = skinned vertices, red/cyan = left/right leg bones).
	if (bDrawDebug)
	if (UWorld* World = Mesh->GetWorld())
	{
		const FTransform CompXf = Mesh->GetComponentTransform();
		for (int32 Index = 0; Index < Skinned.Num(); Index += 37)
		{
			DrawDebugPoint(World, CompXf.TransformPosition(FVector(Skinned[Index])), 4.0f,
			               FColor::Green, false, 40.0f);
		}
		static const TCHAR* LeftChain[] = {TEXT("pelvis"), TEXT("thigh_l"), TEXT("calf_l"), TEXT("foot_l")};
		static const TCHAR* RightChain[] = {TEXT("pelvis"), TEXT("thigh_r"), TEXT("calf_r"), TEXT("foot_r")};
		auto DrawChain = [World, Mesh](const TCHAR** Names, int32 Count, FColor Color)
		{
			FVector Prev = FVector::ZeroVector;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const FVector Cur = Mesh->GetBoneLocation(Names[Index], EBoneSpaces::WorldSpace);
				if (Index > 0)
				{
					DrawDebugLine(World, Prev, Cur, Color, false, 40.0f, 0, 3.0f);
				}
				DrawDebugPoint(World, Cur, 9.0f, Color, false, 40.0f);
				Prev = Cur;
			}
		};
		DrawChain(LeftChain, UE_ARRAY_COUNT(LeftChain), FColor::Red);
		DrawChain(RightChain, UE_ARRAY_COUNT(RightChain), FColor::Cyan);
		UE_LOG(LogWorldS39, Display, TEXT("[S39][SKIN] %s debug cloud drawn"), Tag);
	}
}

// S39b: list every skeletal mesh in the world, so the mesh we probe can be matched with
// the mesh the camera actually looks at.
void LogSkeletalMeshes(UWorld* World, USkeletalMeshComponent* Self)
{
	if (World == nullptr)
	{
		return;
	}
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Actor = *It;
		TArray<USkeletalMeshComponent*> Comps;
		Actor->GetComponents<USkeletalMeshComponent>(Comps);
		for (USkeletalMeshComponent* Comp : Comps)
		{
			USkeletalMesh* Asset = Comp->GetSkeletalMeshAsset();
			UE_LOG(LogWorldS39, Display,
			       TEXT("[S39][MESH] actor=%s comp=%s asset=%s visible=%d self=%d loc=%s"),
			       *Actor->GetName(), *Comp->GetName(),
			       Asset != nullptr ? *Asset->GetPathName() : TEXT("none"),
			       Comp->IsVisible() ? 1 : 0, Comp == Self ? 1 : 0,
			       *Comp->GetComponentLocation().ToString());
		}
	}
}
} // namespace

bool TickS39Shot(float DeltaSeconds)
{
	FS39ShotState* State = GShotState.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	AFactoryPlayerController* PC = State->PC.Get();
	AFactoryCharacter* Character = State->Character.Get();
	USimSubsystem* Sim = State->Sim.Get();
	if (World == nullptr || PC == nullptr || Character == nullptr || Sim == nullptr)
	{
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	USkeletalMeshComponent* Mesh = Character->GetMesh();

	// S39b: FactoryPlayerController re-applies the survival speed multiplier every tick
	// (FactoryPlayerController.cpp:2663 -> FactoryCharacter::ApplySprintSpeed), so a direct
	// MaxWalkSpeed clamp is overwritten. The game's own shield-break slowdown
	// (FPlayerSurvival::IsSlowed -> GetSpeedMultiplier() 0.5 -> MaxWalkSpeed 200) is the
	// supported way into the Walk band; keep the shield at zero while the walk shot runs.
	if (State->bWalkPhase && Sim->GetSurvival().GetPower() > 0)
	{
		Sim->GetSurvival().ApplyHit(Sim->GetSurvival().GetPower());
	}

	switch (State->Step)
	{
	case 0:
	{
		if (PC->GetHudWidget() != nullptr)
		{
			PC->GetHudWidget()->DismissWelcome();
		}
		TeleportForPortrait(PC, Character, *Sim);
		if (!PC->IsThirdPersonCameraActive())
		{
			PC->ToggleThirdPersonCamera();
		}
		if (USpringArmComponent* Boom = FindThirdPersonBoom(Character))
		{
			State->SavedArmLength = Boom->TargetArmLength;
			Boom->TargetArmLength = ShotArmLength;
			State->bBoomAdjusted = true;
		}
		UE_LOG(LogWorldS39, Display, TEXT("[S39][SHOT] %s"),
		       *Character->GetProtagonistStatusLine());
		State->NextStepSeconds = Now + 0.9;
		break;
	}
	case 1:
	{
		// Bind pose first, so "bind pose is wrong" stays separable from "the
		// retargeted animation is wrong". PlayAnimation(nullptr) clears the clip
		// only once the register tick has run, hence the separate step below.
		if (Mesh != nullptr)
		{
			Mesh->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			Mesh->PlayAnimation(nullptr, /*bLooping=*/false);
		}
		State->NextStepSeconds = Now + 0.8;
		break;
	}
	case 2:
	{
		// Bind-pose evidence: step 1 cleared the clip and a tick has run, so what the
		// renderer drew at that moment is the reference pose.
		if (Mesh != nullptr)
		{
			LogBindAndSkin(Mesh, TEXT("bind"), State->bDebugSkin);
			if (UAnimSequence* IdleAnim = LoadObject<UAnimSequence>(
			        nullptr, TEXT("/Game/Character/Player/S39/AnimsS39d/S39_Idle.S39_Idle")))
			{
				Mesh->PlayAnimation(IdleAnim, /*bLooping=*/true);
			}
		}
		State->NextStepSeconds = Now + 1.2;
		break;
	}
	case 3:
	{
		State->bSeenIdle = Character->GetMotionStateName() == TEXT("Idle");
		UE_LOG(LogWorldS39, Display,
		       TEXT("[S39][SHOT] idle: third_person=%d state=%s speed=%.0f"),
		       PC->IsThirdPersonCameraActive() ? 1 : 0, *Character->GetMotionStateName(),
		       Character->GetVelocity().Size2D());
		LogBones(Character, TEXT("idle"));
		if (Mesh != nullptr)
		{
			LogBindAndSkin(Mesh, TEXT("idle"), State->bDebugSkin);
			LogSkeletalMeshes(Character->GetWorld(), Mesh);
		}
		TakeScreenshot(TEXT("S39_01_front_idle"));
		State->NextStepSeconds = Now + 0.9;
		break;
	}
	case 4:
	{
		// Left profile: camera 90 deg off the pawn, and 'A' happens to translate
		// along the pawn facing, so the walk cycle runs forward while we see it
		// side-on. The Walk band needs MaxWalkSpeed < 300 cm/s; a direct clamp is
		// overwritten every tick by the player controller, so use the game's own
		// shield-break slowdown (FPlayerSurvival::IsSlowed -> multiplier 0.5).
		State->bWalkPhase = true;
		if (Sim->GetSurvival().GetPower() > 0)
		{
			Sim->GetSurvival().ApplyHit(Sim->GetSurvival().GetPower());
		}
		UE_LOG(LogWorldS39, Display,
		       TEXT("[S39][SHOT] walk band armed: power=%d multiplier=%.2f maxspeed=%.0f"),
		       Sim->GetSurvival().GetPower(), Sim->GetSurvival().GetSpeedMultiplier(),
		       Movement != nullptr ? Movement->MaxWalkSpeed : -1.0f);
		PC->SetControlRotation(FRotator(CameraPitch, PawnYaw + 90.0f, 0.0f));
		InjectKey(PC, EKeys::A, IE_Pressed);
		State->NextStepSeconds = Now + 1.5;
		break;
	}
	case 5:
	{
		State->bSeenWalk = Character->GetMotionStateName() == TEXT("Walk");
		UE_LOG(LogWorldS39, Display,
		       TEXT("[S39][SHOT] walk: state=%s speed=%.0f walk_anim_rate=%.2f"),
		       *Character->GetMotionStateName(), Character->GetVelocity().Size2D(),
		       Mesh != nullptr ? Mesh->GetPlayRate() : -1.0f);
		LogBones(Character, TEXT("walk"));
		TakeScreenshot(TEXT("S39_02_side_walk"));
		State->NextStepSeconds = Now + 0.9;
		break;
	}
	case 6:
	{
		// Back view, 28 deg off the pawn axis: dead-behind the suitcase plate on
		// her back hides the far leg, so orbit the camera slightly to keep both
		// legs readable while staying a "back" shot. 'W' translates along the
		// pawn facing, full speed puts the pawn in the Run band. Restore the
		// shield so the speed multiplier returns to 1.0 (400 cm/s).
		InjectKey(PC, EKeys::A, IE_Released);
		State->bWalkPhase = false;
		Sim->GetSurvival().SetFromSaved(static_cast<std::uint8_t>(Sim->GetSurvival().GetHealth()), 100);
		UE_LOG(LogWorldS39, Display,
		       TEXT("[S39][SHOT] shield restored: power=%d multiplier=%.2f"),
		       Sim->GetSurvival().GetPower(), Sim->GetSurvival().GetSpeedMultiplier());
		PC->SetControlRotation(FRotator(CameraPitch, PawnYaw + 28.0f, 0.0f));
		InjectKey(PC, EKeys::W, IE_Pressed);
		State->NextStepSeconds = Now + 1.6;
		break;
	}
	case 7:
	{
		State->bSeenRun = Character->GetMotionStateName() == TEXT("Run");
		UE_LOG(LogWorldS39, Display,
		       TEXT("[S39][SHOT] run: state=%s speed=%.0f run_anim_rate=%.2f"),
		       *Character->GetMotionStateName(), Character->GetVelocity().Size2D(),
		       Mesh != nullptr ? Mesh->GetPlayRate() : -1.0f);
		LogBones(Character, TEXT("run"));
		TakeScreenshot(TEXT("S39_03_back_run"));
		State->NextStepSeconds = Now + 0.9;
		break;
	}
	case 8:
	{
		// Done: release every injected key, restore the boom and the shield, and report.
		InjectKey(PC, EKeys::W, IE_Released);
		if (State->bWalkPhase)
		{
			Character->SetSurvivalSpeedMultiplier(1.0f);
			State->bWalkPhase = false;
		}
		if (State->bBoomAdjusted)
		{
			if (USpringArmComponent* Boom = FindThirdPersonBoom(Character))
			{
				Boom->TargetArmLength = State->SavedArmLength;
			}
		}
		const bool bPass = State->bSeenIdle && State->bSeenWalk && State->bSeenRun;
		UE_LOG(LogWorldS39, Display,
		       TEXT("[S39][SHOT] %s idle=%d walk=%d run=%d shots=3 dir=Screenshots/S39"),
		       bPass ? TEXT("PASS") : TEXT("FAIL"), State->bSeenIdle ? 1 : 0,
		       State->bSeenWalk ? 1 : 0, State->bSeenRun ? 1 : 0);
		if (!bPass)
		{
			UE_LOG(LogWorldS39, Warning,
			       TEXT("[S39][SHOT] evidence incomplete, final state=%s"),
			       *Character->GetMotionStateName());
		}
		State->NextStepSeconds = Now + 0.6;
		break;
	}
	case 9:
	{
		if (State->bAutoQuit)
		{
			FPlatformMisc::RequestExit(false, TEXT("world.s39shot"));
		}
		return false;
	}
	default:
		break;
	}

	++State->Step;
	return true;
}

static FAutoConsoleCommandWithWorldAndArgs GS39ShotCommand(
    TEXT("world.s39shot"),
    TEXT("S39 protagonist evidence shots (front idle / side walk / back run). ")
    TEXT("Usage: world.s39shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (GShotState.IsValid() || GShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GShotTicker);
                GShotTicker.Reset();
                GShotState.Reset();
            }
            if (World == nullptr)
            {
                UE_LOG(LogWorldS39, Error, TEXT("[S39][SHOT] no world"));
                return;
            }
            APlayerController* BasePC = World->GetFirstPlayerController();
            AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(BasePC);
            AFactoryCharacter* Character =
                PC != nullptr ? Cast<AFactoryCharacter>(PC->GetPawn()) : nullptr;
            USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
            if (PC == nullptr || Character == nullptr || Sim == nullptr)
            {
                UE_LOG(LogWorldS39, Error,
                       TEXT("[S39][SHOT] missing actor: pc=%d character=%d sim=%d"),
                       PC != nullptr, Character != nullptr, Sim != nullptr);
                return;
            }
            TSharedPtr<FS39ShotState> State = MakeShared<FS39ShotState>();
            State->World = World;
            State->PC = PC;
            State->Character = Character;
            State->Sim = Sim;
            State->bAutoQuit = Args.Num() == 0 || Args[0] != TEXT("0");
// S39b: second optional argument enables the debug skin overlay (green CPU-skinned
// vertex cloud + leg bone chains); the acceptance gallery runs without it.
State->bDebugSkin = Args.Num() > 1 && Args[1] != TEXT("0");
            GShotState = State;
            GShotTicker =
                FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS39Shot),
                                                     /*InDelay=*/0.0f);
            UE_LOG(LogWorldS39, Display, TEXT("[S39][SHOT] armed autoQuit=%d debugSkin=%d"),
                   State->bAutoQuit ? 1 : 0, State->bDebugSkin ? 1 : 0);
        }));
