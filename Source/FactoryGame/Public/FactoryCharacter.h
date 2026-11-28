// world - S14 玩家角色：ACharacter + UCharacterMovementComponent。
//
// 取代 S5 起使用的飞行 ADefaultPawn：
//   - 重力 -980、走速 400 / 冲刺(Shift) 650、跳跃初速 420、空中控制 0.35；
//   - 台阶 45 cm、可行走斜坡 44°、胶囊半径 42 / 半高 96；
//   - 第一人称相机 + V 键俯视建造相机（SpringArm，跟随玩家 XY、Z 锁地面高度）；
//   - 落地竖直速度由 UFactoryCharacterMovement::ProcessLanded 记录，供坠落伤害使用。
//
// 本类只负责「玩家怎么动 / 相机怎么摆」；生命/电量仍然是 S8 的 FPlayerSurvival
// （伤害通过 USimSubsystem::ApplyFallDamage 走现有模型，不在这里改生命规则）。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"

#include "FactoryCharacter.generated.h"

class UCameraComponent;
class USpringArmComponent;
class UAnimSequence;
class UFactoryCharacterMovement;
class USkeletalMeshComponent;

UCLASS()
class FACTORYGAME_API AFactoryCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	AFactoryCharacter(const FObjectInitializer& ObjectInitializer);

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void Landed(const FHitResult& Hit) override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

	// ---- 相机 ----

	/** V：第一人称 ↔ 俯视建造相机（SpringArm 挂在角色身上）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	void SetBuildCameraActive(bool bActive);

	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	bool IsBuildCameraActive() const { return bBuildCameraActive; }

	/** 建造相机每帧跟随：只给 XY 与离地高度，Z 由地形决定（与 S7 行为一致）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	void UpdateBuildCamera(const FVector& FocusXY, float GroundZ, float HeightCm);

	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	UCameraComponent* GetFirstPersonCamera() const { return FirstPersonCamera; }

	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	UCameraComponent* GetBuildCameraComponent() const { return BuildCamera; }

	// ---- S18 主角模型 / 第三人称 ----

	/** S18：第三人称相机（C 键；V 仍是俯视建造相机）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	void SetThirdPersonActive(bool bActive);

	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	bool IsThirdPersonActive() const { return bThirdPersonActive; }

	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	UCameraComponent* GetThirdPersonCamera() const { return ThirdPersonCamera; }

	/** S18：Kenney CC0 主角骨骼网格是否加载成功（HUD/验收日志）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	bool HasProtagonistMesh() const;

	/** S18：一行模型/动画状态（日志/验收命令用）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	FString GetProtagonistStatusLine() const;

	/** S39: locomotion state driven by ground speed / falling. */
	UFUNCTION(BlueprintCallable, Category = "World|Camera")
	FString GetMotionStateName() const;

	// ---- 移动 ----

	UFUNCTION(BlueprintCallable, Category = "World|Movement")
	void SetSprint(bool bEnabled);

	UFUNCTION(BlueprintCallable, Category = "World|Movement")
	bool IsSprinting() const { return bSprinting; }

	UFUNCTION(BlueprintCallable, Category = "World|Movement")
	float GetWalkSpeed() const { return WalkSpeed; }

	UFUNCTION(BlueprintCallable, Category = "World|Movement")
	float GetSprintSpeed() const { return SprintSpeed; }

	// ---- 坠落伤害查询（验收命令/日志用） ----

	/** 最近一次落地的竖直速度（cm/s，正数 = 向下）。 */
	float GetLastLandedSpeed() const { return LastLandedSpeed; }

	/** 最近一次落地实际扣除的生命点数（0 = 未超过阈值）。 */
	int32 GetLastFallDamage() const { return LastFallDamage; }

	/** 本次下落过程记录到的最大竖直速度（cm/s）。 */
	float GetPeakFallSpeed() const { return PeakFallSpeed; }

	/** 测试用：清空坠落记录。 */
	UFUNCTION(BlueprintCallable, Category = "World|Movement")
	void ResetFallTracking();

	/** S8 生存：护盾归零后移动速度 ×0.5（由 PlayerController 每帧同步）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Movement")
	void SetSurvivalSpeedMultiplier(float Multiplier);

protected:
	void MoveForward(float Value);
	void MoveRight(float Value);
	void Turn(float Value);
	void LookUp(float Value);
	void StartJump();
	void StopJump();
	void SprintPressed();
	void SprintReleased();
	void ApplySprintSpeed();

	/** S18：加载 Kenney CC0 主角网格 + idle/run/jump 动画（失败只告警，不崩）。 */
	void LoadProtagonistMesh();
	void UpdateProtagonistAnimation(float DeltaSeconds);
	void UpdateCameraActivation();

	UPROPERTY(VisibleAnywhere, Category = "World|Camera")
	TObjectPtr<UCameraComponent> FirstPersonCamera;

	/** V 建造相机：挂在胶囊上，绝对旋转/绝对位置，TargetArmLength = 离地高度。 */
	UPROPERTY(VisibleAnywhere, Category = "World|Camera")
	TObjectPtr<USpringArmComponent> BuildBoom;

	UPROPERTY(VisibleAnywhere, Category = "World|Camera")
	TObjectPtr<UCameraComponent> BuildCamera;

	/** S18：第三人称 SpringArm（C 键切换，V 仍优先进入建造相机）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|Camera")
	TObjectPtr<USpringArmComponent> ThirdPersonBoom;

	UPROPERTY(VisibleAnywhere, Category = "World|Camera")
	TObjectPtr<UCameraComponent> ThirdPersonCamera;

	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> IdleAnimation;

	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> RunAnimation;

	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> WalkAnimation;

	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> JumpAnimation;

	/** 当前播放的动画（切换时才调用 PlayAnimation，避免每帧重置）。 */
	UPROPERTY(Transient)
	TObjectPtr<UAnimSequence> CurrentAnimation;

	bool bThirdPersonActive = false;
	bool bJumpAnimationPlaying = false;
	FString ProtagonistStatusLine;

	/** S39: locomotion band thresholds in cm/s (Idle < 10 <= Walk < 300 <= Run). */
	UPROPERTY(EditDefaultsOnly, Category = "World|Movement")
	float IdleSpeedThreshold = 10.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Movement")
	float RunSpeedThreshold = 300.0f;

	/** S39: current locomotion state, Idle / Walk / Run / Jump. */
	FString MotionStateName = TEXT("Idle");

	/** 走速 / 冲刺（game/16 §1）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Movement")
	float WalkSpeed = 400.0f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Movement")
	float SprintSpeed = 650.0f;

	/** 建造相机高度（厘米）；PlayerController 会按命令/截图需要覆盖。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Camera")
	float BuildCameraHeightCm = 4000.0f;

	/** 建造相机俯角（-89 = 正下方）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Camera")
	float BuildCameraPitch = -89.0f;

	bool bSprinting = false;
	bool bBuildCameraActive = false;
	float SurvivalSpeedMultiplier = 1.0f;
	float LastLandedSpeed = 0.0f;
	int32 LastFallDamage = 0;
	float PeakFallSpeed = 0.0f;
};

/**
 * S14：记录落地竖直速度。
 *
 * UCharacterMovementComponent::ProcessLanded() 会先调 CharacterOwner->Landed() 再清速度，
 * 因此在 Super 之前读取 -Velocity.Z 是实际撞击速度；Landed 里只能拿到 0。
 */
UCLASS()
class FACTORYGAME_API UFactoryCharacterMovement : public UCharacterMovementComponent
{
	GENERATED_BODY()

public:
	virtual void ProcessLanded(const FHitResult& Hit, float remainingTime, int32 Iterations) override;

	float GetLastLandedSpeed() const { return LastLandedSpeed; }
	void ResetLastLandedSpeed() { LastLandedSpeed = 0.0f; }

protected:
	float LastLandedSpeed = 0.0f;
};
