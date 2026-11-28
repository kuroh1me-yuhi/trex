// world - S14 玩家角色实现。
#include "FactoryCharacter.h"

#include "Animation/AnimSequence.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputCoreTypes.h"
#include "Materials/MaterialInterface.h"
#include "FactoryPlayerController.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldCharacter, Log, All);

namespace
{
/** game/16 §1：落地竖直速度 > 600 cm/s 起算，每 400 cm/s 扣 1 点。 */
constexpr float FallDamageMinSpeed = 600.0f;
constexpr float FallDamagePerPoint = 400.0f;

/** 受伤阈值/单点速度（HUD/日志/验收命令共用）。 */
constexpr float S14WalkSpeed = 400.0f;
constexpr float S14SprintSpeed = 650.0f;
constexpr float S14JumpVelocity = 420.0f;
constexpr float S14AirControl = 0.35f;
constexpr float S14MaxStepHeight = 45.0f;
constexpr float S14WalkableSlopeDegrees = 44.0f;
constexpr float S14CapsuleRadius = 42.0f;
constexpr float S14CapsuleHalfHeight = 96.0f;
} // namespace

AFactoryCharacter::AFactoryCharacter(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer.SetDefaultSubobjectClass<UFactoryCharacterMovement>(
          ACharacter::CharacterMovementComponentName))
{
	PrimaryActorTick.bCanEverTick = true;

	GetCapsuleComponent()->InitCapsuleSize(S14CapsuleRadius, S14CapsuleHalfHeight);
	GetCapsuleComponent()->SetCollisionObjectType(ECC_Pawn);
	GetCapsuleComponent()->SetCollisionResponseToAllChannels(ECR_Block);
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);

	// S18：主角骨骼网格在 BeginPlay 加载；加载前保持隐藏，但组件本身保留阴影能力。
	if (USkeletalMeshComponent* MeshComponent = GetMesh())
	{
		MeshComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		MeshComponent->SetVisibility(false);
		MeshComponent->SetHiddenInGame(true);
		MeshComponent->SetCastShadow(true);
		MeshComponent->SetOwnerNoSee(true);
	}

	// 第一人称：视角跟控制器 Yaw/Pitch，角色本身不随移动方向旋转。
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = true;
	bUseControllerRotationRoll = false;

	UCharacterMovementComponent* Movement = GetCharacterMovement();
	Movement->GravityScale = 1.0f; // 世界重力 -980 cm/s²
	Movement->MaxWalkSpeed = S14WalkSpeed;
	Movement->MaxWalkSpeedCrouched = 200.0f;
	Movement->JumpZVelocity = S14JumpVelocity;
	Movement->JumpOffJumpZFactor = 0.0f; // 关闭二段跳
	Movement->AirControl = S14AirControl;
	Movement->MaxStepHeight = S14MaxStepHeight;
	Movement->SetWalkableFloorAngle(S14WalkableSlopeDegrees);
	Movement->bOrientRotationToMovement = false;
	Movement->bUseControllerDesiredRotation = false;
	Movement->BrakingDecelerationWalking = 2048.0f;
	// 建造模式飞行（SetBuildCameraActive）：飞行速度与行走相同，松开方向键时快速停下。
	Movement->MaxFlySpeed = S14WalkSpeed;
	Movement->BrakingDecelerationFlying = 2048.0f;
	Movement->GroundFriction = 8.0f;
	Movement->MaxAcceleration = 2048.0f;
	Movement->MinAnalogWalkSpeed = 0.0f;
	Movement->bCanWalkOffLedges = true;

	FirstPersonCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FirstPersonCamera"));
	FirstPersonCamera->SetupAttachment(GetCapsuleComponent());
	FirstPersonCamera->SetRelativeLocation(FVector(0.0f, 0.0f, 64.0f)); // 眼睛约在脚底 +160 cm
	FirstPersonCamera->bUsePawnControlRotation = true;
	FirstPersonCamera->SetFieldOfView(90.0f);

	// V 键俯视建造相机：SpringArm 挂在角色上（R-16-2：拆掉飞行 Pawn 后仍可用）。
	BuildBoom = CreateDefaultSubobject<USpringArmComponent>(TEXT("BuildBoom"));
	BuildBoom->SetupAttachment(GetCapsuleComponent());
	BuildBoom->SetUsingAbsoluteLocation(true);
	BuildBoom->SetUsingAbsoluteRotation(true);
	BuildBoom->bDoCollisionTest = false;
	BuildBoom->bInheritPitch = false;
	BuildBoom->bInheritYaw = false;
	BuildBoom->bInheritRoll = false;
	BuildBoom->TargetArmLength = BuildCameraHeightCm;
	BuildBoom->SetRelativeRotation(FRotator(BuildCameraPitch, -90.0f, 0.0f));
	BuildBoom->SetVisibility(false);

	BuildCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("BuildCamera"));
	BuildCamera->SetupAttachment(BuildBoom, USpringArmComponent::SocketName);
	BuildCamera->bUsePawnControlRotation = false;
	BuildCamera->SetFieldOfView(75.0f);
	BuildCamera->SetActive(false);

	// S18：第三人称（C）。V 仍是 S14 的俯视建造相机，两者互不冲突。
	ThirdPersonBoom = CreateDefaultSubobject<USpringArmComponent>(TEXT("ThirdPersonBoom"));
	ThirdPersonBoom->SetupAttachment(GetCapsuleComponent());
	ThirdPersonBoom->TargetArmLength = 520.0f;
	ThirdPersonBoom->SocketOffset = FVector(0.0f, 25.0f, 20.0f);
	ThirdPersonBoom->bUsePawnControlRotation = true;
	ThirdPersonBoom->bDoCollisionTest = true;
	ThirdPersonBoom->bInheritPitch = true;
	ThirdPersonBoom->bInheritYaw = true;
	ThirdPersonBoom->bInheritRoll = true;
	ThirdPersonBoom->SetVisibility(false);

	ThirdPersonCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("ThirdPersonCamera"));
	ThirdPersonCamera->SetupAttachment(ThirdPersonBoom, USpringArmComponent::SocketName);
	ThirdPersonCamera->bUsePawnControlRotation = false;
	ThirdPersonCamera->SetFieldOfView(85.0f);
	ThirdPersonCamera->SetActive(false);
}

void AFactoryCharacter::BeginPlay()
{
	Super::BeginPlay();

	LastLandedSpeed = 0.0f;
	LastFallDamage = 0;
	PeakFallSpeed = 0.0f;

	// S18：先加载主角模型，再决定相机/可见性（失败时保持 S14 的无网格观感）。
	LoadProtagonistMesh();
	UpdateCameraActivation();

	if (const UCharacterMovementComponent* Movement = GetCharacterMovement())
	{
		UE_LOG(LogWorldCharacter, Display,
		       TEXT("[S14][PAWN] character ready: gravity=%.0f walk=%.0f sprint=%.0f jump=%.0f "
		            "airControl=%.2f step=%.0f slope=%.0f capsule=%.0f/%.0f"),
		       Movement->GetGravityZ(), WalkSpeed, SprintSpeed, Movement->JumpZVelocity,
		       Movement->AirControl, Movement->MaxStepHeight, Movement->GetWalkableFloorAngle(),
		       GetCapsuleComponent()->GetScaledCapsuleRadius(),
		       GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
	}

	UE_LOG(LogWorldCharacter, Display, TEXT("[S18][CHAR] %s"), *GetProtagonistStatusLine());
	if (USkeletalMeshComponent* MeshComponent = GetMesh())
	{
		const FBoxSphereBounds WorldBounds = MeshComponent->Bounds;
		UE_LOG(LogWorldCharacter, Display,
		       TEXT("[S18][CHAR] world mesh bounds extent=(%.1f,%.1f,%.1f) compScale=(%.2f,%.2f,%.2f) "
		            "compLoc=%s actorLoc=%s"),
		       WorldBounds.BoxExtent.X, WorldBounds.BoxExtent.Y, WorldBounds.BoxExtent.Z,
		       MeshComponent->GetComponentScale().X, MeshComponent->GetComponentScale().Y,
		       MeshComponent->GetComponentScale().Z, *MeshComponent->GetRelativeLocation().ToString(),
		       *GetActorLocation().ToString());
	}
}

void AFactoryCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (const UCharacterMovementComponent* Movement = GetCharacterMovement())
	{
		if (Movement->IsFalling())
		{
			PeakFallSpeed = FMath::Max(PeakFallSpeed, FMath::Max(0.0f, -Movement->Velocity.Z));
		}
	}

	UpdateProtagonistAnimation(DeltaSeconds);
}

void AFactoryCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	if (PlayerInputComponent == nullptr)
	{
		return;
	}
	// 引擎 BaseInput.ini 已有 MoveForward/MoveRight/Turn/LookUp/Jump 映射；
	// 不依赖 DefaultInput.ini，玩家控制器另绑 V/R/X/E/Q/F/T/N/G 等建造/交互键。
	PlayerInputComponent->BindAxis(TEXT("MoveForward"), this, &AFactoryCharacter::MoveForward);
	PlayerInputComponent->BindAxis(TEXT("MoveRight"), this, &AFactoryCharacter::MoveRight);
	PlayerInputComponent->BindAxis(TEXT("Turn"), this, &AFactoryCharacter::Turn);
	PlayerInputComponent->BindAxis(TEXT("LookUp"), this, &AFactoryCharacter::LookUp);
	PlayerInputComponent->BindAction(TEXT("Jump"), IE_Pressed, this, &AFactoryCharacter::StartJump);
	PlayerInputComponent->BindAction(TEXT("Jump"), IE_Released, this, &AFactoryCharacter::StopJump);
	PlayerInputComponent->BindKey(EKeys::LeftShift, IE_Pressed, this, &AFactoryCharacter::SprintPressed);
	PlayerInputComponent->BindKey(EKeys::LeftShift, IE_Released, this, &AFactoryCharacter::SprintReleased);
}

void AFactoryCharacter::MoveForward(float Value)
{
	if (Controller == nullptr || FMath::IsNearlyZero(Value))
	{
		return;
	}
	const FRotator YawRotation(0.0f, Controller->GetControlRotation().Yaw, 0.0f);
	AddMovementInput(FRotationMatrix(YawRotation).GetUnitAxis(EAxis::X), Value);
}

void AFactoryCharacter::MoveRight(float Value)
{
	if (Controller == nullptr || FMath::IsNearlyZero(Value))
	{
		return;
	}
	const FRotator YawRotation(0.0f, Controller->GetControlRotation().Yaw, 0.0f);
	AddMovementInput(FRotationMatrix(YawRotation).GetUnitAxis(EAxis::Y), Value);
}

void AFactoryCharacter::Turn(float Value)
{
	// S19：视角速度/平滑由玩家控制器统一处理（灵敏度乘在最终 delta、按 dt 平滑）。
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(Controller))
	{
		FactoryPC->AddLookInput(Value, 0.0f);
		return;
	}
	AddControllerYawInput(Value);
}

void AFactoryCharacter::LookUp(float Value)
{
	// S19：同上，俯仰也走控制器管线。
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(Controller))
	{
		FactoryPC->AddLookInput(0.0f, Value);
		return;
	}
	AddControllerPitchInput(Value);
}

void AFactoryCharacter::StartJump()
{
	if (CanJump())
	{
		PeakFallSpeed = 0.0f;
		Jump();
	}
}

void AFactoryCharacter::StopJump()
{
	StopJumping();
}

void AFactoryCharacter::SprintPressed()
{
	SetSprint(true);
}

void AFactoryCharacter::SprintReleased()
{
	SetSprint(false);
}

void AFactoryCharacter::SetSprint(bool bEnabled)
{
	if (bSprinting == bEnabled)
	{
		return;
	}
	bSprinting = bEnabled;
	ApplySprintSpeed();
}

void AFactoryCharacter::ApplySprintSpeed()
{
	if (UCharacterMovementComponent* Movement = GetCharacterMovement())
	{
		const float Target = bSprinting ? SprintSpeed : WalkSpeed;
		Movement->MaxWalkSpeed = Target * FMath::Max(0.1f, SurvivalSpeedMultiplier);
	}
}

void AFactoryCharacter::SetSurvivalSpeedMultiplier(float Multiplier)
{
	SurvivalSpeedMultiplier = FMath::Clamp(Multiplier, 0.1f, 2.0f);
	ApplySprintSpeed();
}

void AFactoryCharacter::SetBuildCameraActive(bool bActive)
{
	if (bBuildCameraActive == bActive)
	{
		return;
	}
	bBuildCameraActive = bActive;
	if (BuildBoom != nullptr)
	{
		BuildBoom->SetVisibility(bActive);
	}
	// 建造模式：角色改为飞行并关闭胶囊碰撞。否则放置机器时，机器阻挡体与角色胶囊重叠，
	// CharacterMovement 会把角色推开，而俯视相机每帧跟随角色 XY，画面就跟着跳。
	if (UCharacterMovementComponent* Movement = GetCharacterMovement())
	{
		Movement->StopMovementImmediately();
		if (bActive)
		{
			GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Movement->SetMovementMode(MOVE_Flying);
		}
		else
		{
			GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Movement->SetMovementMode(MOVE_Falling);
		}
	}
	UpdateCameraActivation();
	UE_LOG(LogWorldCharacter, Display, TEXT("[S14][CAMERA] build camera %s"),
	       bActive ? TEXT("ON") : TEXT("OFF"));
}

void AFactoryCharacter::UpdateBuildCamera(const FVector& FocusXY, float GroundZ, float HeightCm)
{
	if (BuildBoom == nullptr)
	{
		return;
	}
	BuildCameraHeightCm = FMath::Clamp(HeightCm, 200.0f, 8000.0f);
	BuildBoom->SetUsingAbsoluteLocation(true);
	BuildBoom->SetUsingAbsoluteRotation(true);
	BuildBoom->SetWorldLocation(FVector(FocusXY.X, FocusXY.Y, GroundZ + BuildCameraHeightCm));
	BuildBoom->SetWorldRotation(FRotator(BuildCameraPitch, -90.0f, 0.0f));
	BuildBoom->TargetArmLength = BuildCameraHeightCm;
}

// ---------------------------------------------------------------------------
// S18：主角模型 / 第三人称
// ---------------------------------------------------------------------------

void AFactoryCharacter::LoadProtagonistMesh()
{
	USkeletalMeshComponent* MeshComponent = GetMesh();
	if (MeshComponent == nullptr)
	{
		ProtagonistStatusLine = TEXT("mesh component missing");
		return;
	}

	// S39d: Tripo retopo mesh (44,314 tris) rigged in Blender against a 20-bone UE
	// Mannequin-named skeleton; the four locomotion clips are authored on the same
	// Blender armature and imported as AnimSequences onto that skeleton.
	// Assets live under /Game/Character/Player/S39/ (S39d import).
	USkeletalMesh* MeshAsset = LoadObject<USkeletalMesh>(
	    nullptr, TEXT("/Game/Character/Player/S39/char_apose_rigged_ue.char_apose_rigged_ue"));
	IdleAnimation = LoadObject<UAnimSequence>(
	    nullptr, TEXT("/Game/Character/Player/S39/AnimsS39d/S39_Idle.S39_Idle"));
	WalkAnimation = LoadObject<UAnimSequence>(
	    nullptr, TEXT("/Game/Character/Player/S39/AnimsS39d/S39_Walk.S39_Walk"));
	RunAnimation = LoadObject<UAnimSequence>(
	    nullptr, TEXT("/Game/Character/Player/S39/AnimsS39d/S39_Run.S39_Run"));
	JumpAnimation = LoadObject<UAnimSequence>(
	    nullptr, TEXT("/Game/Character/Player/S39/AnimsS39d/S39_Jump.S39_Jump"));

	if (MeshAsset == nullptr)
	{
		ProtagonistStatusLine = TEXT("mesh load FAILED (S39 asset missing) - capsule view only");
		UE_LOG(LogWorldCharacter, Warning, TEXT("[S18][CHAR] %s"), *ProtagonistStatusLine);
		return;
	}

	MeshComponent->SetSkeletalMeshAsset(MeshAsset);
	// 模型原点在脚底；胶囊半高 96 cm，所以网格下移到胶囊底部。
	MeshComponent->SetRelativeLocation(FVector(0.0f, 0.0f, -S14CapsuleHalfHeight));
	// 源模型正面朝 +Y；UE 角色朝 +X，所以绕 Z 转 -90°。
	MeshComponent->SetRelativeRotation(FRotator(0.0f, -90.0f, 0.0f));
	// S39 已按 180 cm 导入，不再缩放。
	MeshComponent->SetRelativeScale3D(FVector(1.0f));
	MeshComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	MeshComponent->SetGenerateOverlapEvents(false);
	MeshComponent->SetCastShadow(true);
	MeshComponent->bCastDynamicShadow = true;
	MeshComponent->SetVisibility(true, true);
	MeshComponent->SetHiddenInGame(false);

	if (UMaterialInterface* CharacterMaterial = LoadObject<UMaterialInterface>(
	        nullptr, TEXT("/Game/Character/Player/S39/MI_S39.MI_S39")))
	{
		MeshComponent->SetMaterial(0, CharacterMaterial);
	}
	else if (UMaterialInterface* FallbackMaterial = LoadObject<UMaterialInterface>(
	             nullptr, TEXT("/Game/Character/Player/S39/M_S39.M_S39")))
	{
		MeshComponent->SetMaterial(0, FallbackMaterial);
	}

	if (USkeletalMesh* LoadedMesh = MeshComponent->GetSkeletalMeshAsset())
	{
		const FBoxSphereBounds ImportedBounds = LoadedMesh->GetImportedBounds();
		const int32 BoneCount = LoadedMesh->GetSkeleton() != nullptr
		                            ? LoadedMesh->GetSkeleton()->GetReferenceSkeleton().GetNum()
		                            : 0;
		ProtagonistStatusLine = FString::Printf(
		    TEXT("model=S39d_Tripo_APose mesh=%s lods=%d scale=1.00 eye=160cm "
		         "anim_idle=%s anim_walk=%s anim_run=%s anim_jump=%s source_tris=44314 bones=%d "
		         "imported_extent=(%.1f,%.1f,%.1f)"),
		    *LoadedMesh->GetName(), LoadedMesh->GetLODNum(),
		    IdleAnimation != nullptr ? TEXT("yes") : TEXT("no"),
		    WalkAnimation != nullptr ? TEXT("yes") : TEXT("no"),
		    RunAnimation != nullptr ? TEXT("yes") : TEXT("no"),
		    JumpAnimation != nullptr ? TEXT("yes") : TEXT("no"), BoneCount,
		    ImportedBounds.BoxExtent.X, ImportedBounds.BoxExtent.Y, ImportedBounds.BoxExtent.Z);
	}

	MeshComponent->SetOwnerNoSee(!bThirdPersonActive);
	if (IdleAnimation != nullptr)
	{
		MeshComponent->PlayAnimation(IdleAnimation, /*bLooping=*/true);
		CurrentAnimation = IdleAnimation;
		bJumpAnimationPlaying = false;
		MotionStateName = TEXT("Idle");
	}
}

void AFactoryCharacter::UpdateProtagonistAnimation(float DeltaSeconds)
{
	USkeletalMeshComponent* MeshComponent = GetMesh();
	if (MeshComponent == nullptr || MeshComponent->GetSkeletalMeshAsset() == nullptr)
	{
		return;
	}
	const UCharacterMovementComponent* Movement = GetCharacterMovement();
	if (Movement == nullptr)
	{
		return;
	}

	const bool bFalling = Movement->IsFalling();
	const float GroundSpeed = Movement->Velocity.Size2D();

	if (bFalling && JumpAnimation != nullptr)
	{
		if (!bJumpAnimationPlaying)
		{
			MeshComponent->PlayAnimation(JumpAnimation, /*bLooping=*/false);
			CurrentAnimation = JumpAnimation;
			bJumpAnimationPlaying = true;
			MotionStateName = TEXT("Jump");
			UE_LOG(LogWorldCharacter, Display, TEXT("[S18][ANIM] state=%s speed=%.0f anim=Jump"),
			       *MotionStateName, GroundSpeed);
		}
		return;
	}

	if (!bFalling)
	{
		bJumpAnimationPlaying = false;
	}

	// S39: three-band locomotion state machine (Idle < 10 <= Walk < 300 <= Run),
	// then pick the clip for the current band and scale its play rate by speed.
	const TCHAR* NewState = TEXT("Idle");
	UAnimSequence* Desired = IdleAnimation;
	if (GroundSpeed >= RunSpeedThreshold && RunAnimation != nullptr)
	{
		NewState = TEXT("Run");
		Desired = RunAnimation;
	}
	else if (GroundSpeed >= IdleSpeedThreshold && WalkAnimation != nullptr)
	{
		NewState = TEXT("Walk");
		Desired = WalkAnimation;
	}
	if (Desired == nullptr)
	{
		return;
	}
	const bool bStateChanged = MotionStateName != NewState;
	MotionStateName = NewState;
	if (CurrentAnimation != Desired)
	{
		MeshComponent->PlayAnimation(Desired, /*bLooping=*/true);
		CurrentAnimation = Desired;
	}
	if (Desired == RunAnimation)
	{
		// 400 cm/s 走速≈0.85；650 冲刺≈1.05，脚步不飘。
		MeshComponent->SetPlayRate(FMath::Clamp(GroundSpeed / 620.0f, 0.85f, 1.30f));
	}
	else if (Desired == WalkAnimation)
	{
		MeshComponent->SetPlayRate(FMath::Clamp(GroundSpeed / 260.0f, 0.75f, 1.45f));
	}
	else
	{
		MeshComponent->SetPlayRate(1.0f);
	}
	if (bStateChanged)
	{
		UE_LOG(LogWorldCharacter, Display, TEXT("[S18][ANIM] state=%s speed=%.0f anim=%s"),
		       *MotionStateName, GroundSpeed, *Desired->GetName());
	}
	(void)DeltaSeconds;
}

FString AFactoryCharacter::GetMotionStateName() const
{
	return MotionStateName;
}

void AFactoryCharacter::SetThirdPersonActive(bool bActive)
{
	if (bThirdPersonActive == bActive)
	{
		return;
	}
	bThirdPersonActive = bActive;
	UpdateCameraActivation();
	if (USkeletalMeshComponent* MeshComponent = GetMesh())
	{
		// 第一人称隐藏自己的身体，避免头部挡视野；第三人称/建造相机下显示。
		MeshComponent->SetOwnerNoSee(!bActive);
	}
	UE_LOG(LogWorldCharacter, Display, TEXT("[S18][CAMERA] third person %s"),
	       bActive ? TEXT("ON (C)") : TEXT("OFF"));
	if (bActive && ThirdPersonCamera != nullptr)
	{
		const FVector CameraLocation = ThirdPersonCamera->GetComponentLocation();
		UE_LOG(LogWorldCharacter, Display,
		       TEXT("[S18][CAMERA] third person camera=%s character=%s arm=%.0f distance=%.0f"),
		       *CameraLocation.ToString(), *GetActorLocation().ToString(),
		       ThirdPersonBoom != nullptr ? ThirdPersonBoom->TargetArmLength : -1.0f,
		       FVector::Dist(CameraLocation, GetActorLocation()));
	}
}

void AFactoryCharacter::UpdateCameraActivation()
{
	if (FirstPersonCamera != nullptr)
	{
		FirstPersonCamera->SetActive(!bBuildCameraActive && !bThirdPersonActive);
	}
	if (BuildCamera != nullptr)
	{
		BuildCamera->SetActive(bBuildCameraActive);
	}
	if (ThirdPersonCamera != nullptr)
	{
		ThirdPersonCamera->SetActive(!bBuildCameraActive && bThirdPersonActive);
	}
	if (ThirdPersonBoom != nullptr)
	{
		ThirdPersonBoom->SetVisibility(!bBuildCameraActive && bThirdPersonActive);
	}
	if (USkeletalMeshComponent* MeshComponent = GetMesh())
	{
		if (MeshComponent->GetSkeletalMeshAsset() != nullptr)
		{
			MeshComponent->SetOwnerNoSee(!bBuildCameraActive && !bThirdPersonActive);
		}
	}
}

bool AFactoryCharacter::HasProtagonistMesh() const
{
	const USkeletalMeshComponent* MeshComponent = GetMesh();
	return MeshComponent != nullptr && MeshComponent->GetSkeletalMeshAsset() != nullptr;
}

FString AFactoryCharacter::GetProtagonistStatusLine() const
{
	return ProtagonistStatusLine;
}

void AFactoryCharacter::Landed(const FHitResult& Hit)
{
	Super::Landed(Hit);

	const UFactoryCharacterMovement* Movement =
	    Cast<UFactoryCharacterMovement>(GetCharacterMovement());
	const float ImpactSpeed =
	    Movement != nullptr ? Movement->GetLastLandedSpeed() : FMath::Max(0.0f, -GetVelocity().Z);
	LastLandedSpeed = ImpactSpeed;

	const float Excess = ImpactSpeed - FallDamageMinSpeed;
	const int32 Damage = Excess > 0.0f ? FMath::FloorToInt(Excess / FallDamagePerPoint) : 0;
	LastFallDamage = Damage;

	if (Damage > 0)
	{
		if (USimSubsystem* Sim = USimSubsystem::Get(this))
		{
			Sim->ApplyFallDamage(Damage, ImpactSpeed);
		}
		UE_LOG(LogWorldCharacter, Warning,
		       TEXT("[S14][FALL] impact=%.0f cm/s damage=%d hp=%d"),
		       ImpactSpeed, Damage,
		       USimSubsystem::Get(this) != nullptr
		           ? USimSubsystem::Get(this)->GetSurvival().GetHealth()
		           : -1);
	}
	else
	{
		UE_LOG(LogWorldCharacter, Display,
		       TEXT("[S14][FALL] impact=%.0f cm/s below first damage band (threshold %.0f, per point %.0f)"),
		       ImpactSpeed, FallDamageMinSpeed, FallDamagePerPoint);
	}

	if (UFactoryCharacterMovement* MutableMovement =
	        Cast<UFactoryCharacterMovement>(GetCharacterMovement()))
	{
		MutableMovement->ResetLastLandedSpeed();
	}
}

void AFactoryCharacter::ResetFallTracking()
{
	LastLandedSpeed = 0.0f;
	LastFallDamage = 0;
	PeakFallSpeed = 0.0f;
	if (UFactoryCharacterMovement* Movement = Cast<UFactoryCharacterMovement>(GetCharacterMovement()))
	{
		Movement->ResetLastLandedSpeed();
	}
}

// ---------------------------------------------------------------------------
// UFactoryCharacterMovement
// ---------------------------------------------------------------------------

void UFactoryCharacterMovement::ProcessLanded(const FHitResult& Hit, float remainingTime, int32 Iterations)
{
	// 必须在 Super 之前取：Super -> CharacterOwner->Landed() 之后速度会被落地逻辑清零。
	LastLandedSpeed = FMath::Max(0.0f, -Velocity.Z);
	Super::ProcessLanded(Hit, remainingTime, Iterations);
}
