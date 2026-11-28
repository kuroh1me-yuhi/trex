// world - S14 验收命令：角色物理 / 坠落伤害 / 死亡自动读档 / 自动存档 / 状态机。
//
// 这些命令只做「驱动 + 读状态 + 打日志」，不改 Core/Sim 判定，也不改存档格式：
//   world.s14test [AutoSaveSeconds=30] [AutoQuit=1] [Shots=0]
//       在干净 S7 世界跑一整条 S14 验收链：站立不沉 → 跳跃 → 45 cm 台阶 →
//       44° 斜坡 → 地形/机器/管道碰撞 → 10 m 坠落掉血 → 暂停/恢复 →
//       20 m 坠落死亡 → GameOver → 自动读 Auto → 30 s 自动存档 → MainMenu→Playing。
//   world.s14quit
//       走 RequestQuit 的退出路径（日志里能看到退出时写 Auto）。
//   world.s14stats
//       打印当前状态机/角色/自动存档状态（调试用）。
//
// 日志前缀 [S14][TEST]；脚本 grep "RESULT: PASS/FAIL"。
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "Misc/CString.h"
#include "Misc/Paths.h"

#include "Camera/PlayerCameraManager.h"
#include "CollisionQueryParams.h"
#include "CollisionShape.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "TimerManager.h"
#include "UnrealClient.h"

#include "FactoryCharacter.h"
#include "FactoryGameFlow.h"
#include "FactoryHUDWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySaveSlots.h"
#include "FactorySim/Core/Generated/DataTables.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS14, Log, All);

namespace
{
constexpr float S14CapsuleHalfHeight = 96.0f;
constexpr float S14CapsuleRadius = 42.0f;

USimSubsystem* FindSim(UWorld* World)
{
	return World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
}

void TakeShot(const TCHAR* Name)
{
	const FString Directory =
	    FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S14"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, FString(Name) + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS14, Display, TEXT("[S14][TEST] screenshot requested: %s"), *Path);
}

AStaticMeshActor* SpawnTestBlock(UWorld* World, const FVector& Center, const FVector& SizeCm,
                                 const FRotator& Rotation = FRotator::ZeroRotator)
{
	UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (Cube == nullptr)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AStaticMeshActor* Block = World->SpawnActor<AStaticMeshActor>(
	    AStaticMeshActor::StaticClass(), FTransform(Rotation, Center), Params);
	if (Block == nullptr)
	{
		return nullptr;
	}
	Block->SetMobility(EComponentMobility::Movable);
	if (UStaticMeshComponent* Mesh = Block->GetStaticMeshComponent())
	{
		Mesh->SetStaticMesh(Cube);
		Mesh->SetMobility(EComponentMobility::Movable);
		Mesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Mesh->SetCollisionProfileName(TEXT("BlockAll"));
	}
	Block->SetActorScale3D(SizeCm / 100.0f);
	Block->SetActorLocationAndRotation(Center, Rotation);
	UE_LOG(LogWorldS14, Display,
	       TEXT("[S14][TEST] test block spawned: center=(%.0f,%.0f,%.0f) size=(%.0f,%.0f,%.0f) rot=(%.1f,%.1f,%.1f)"),
	       Center.X, Center.Y, Center.Z, SizeCm.X, SizeCm.Y, SizeCm.Z, Rotation.Pitch,
	       Rotation.Yaw, Rotation.Roll);
	return Block;
}

void TeleportCharacter(AFactoryCharacter* Character, const FVector& Location, float Yaw = 0.0f)
{
	if (Character == nullptr)
	{
		return;
	}
	Character->GetCharacterMovement()->StopMovementImmediately();
	Character->SetActorLocation(Location, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
	Character->SetActorRotation(FRotator(0.0f, Yaw, 0.0f));
	if (AController* Controller = Character->GetController())
	{
		Controller->SetControlRotation(FRotator(0.0f, Yaw, 0.0f));
	}
	Character->GetCharacterMovement()->SetMovementMode(MOVE_Falling);
}

struct FS14TestState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	TWeakObjectPtr<AFactoryCharacter> Character;
	TWeakObjectPtr<USimSubsystem> Sim;
	TWeakObjectPtr<UFactoryGameFlow> Flow;

	double StartSeconds = 0.0;
	float AutoSaveSeconds = 30.0f;
	bool bAutoQuit = true;
	bool bShots = false;

	int32 Pass = 0;
	int32 Fail = 0;
	FString FailList;

	float StandGroundZ = 0.0f;
	float StandZ0 = 0.0f;
	float JumpBaseZ = 0.0f;
	float JumpPeakZ = 0.0f;
	bool bJumpAirborne = false;
	bool bJumpChecked = false;
	bool bDriveForward = false;

	FVector PadCenter = FVector::ZeroVector;
	float PadTopZ = 0.0f;
	float StepTopZ = 0.0f;
	int32 HealthBeforeFall = 1;
	bool bStepReached = false;
	bool bSlopeReached = false;
	float SlopeSampleDegrees = 0.0f;
	bool bFallObserved = false;
	int32 FallDamageObserved = 0;
	float FallImpactObserved = 0.0f;

	bool bGameOverShot = false;
	bool bAutoSaveSeen = false;
	bool bAutoSaveShot = false;
	double AutoSaveSeenAt = 0.0;
	double GameOverSeenAt = -1.0;
	double MenuSeenAt = -1.0;
	bool bMenuShot = false;
	int32 InitialAutoSaveCount = 0;
	double AutoSaveWaitDeadline = 0.0;

	bool bPauseChecked = false;
	bool bDeathChecked = false;
	bool bMenuChecked = false;
	bool bFinished = false;
	int32 Stage = 0;
};

void AddCheck(FS14TestState& State, const TCHAR* Name, bool bOk, const FString& Detail)
{
	if (bOk)
	{
		++State.Pass;
	}
	else
	{
		++State.Fail;
		State.FailList += FString::Printf(TEXT("%s;"), Name);
	}
	UE_LOG(LogWorldS14, Display, TEXT("[S14][TEST] CHECK %s=%s %s"), Name,
	       bOk ? TEXT("PASS") : TEXT("FAIL"), *Detail);
}

/** 生成一条验收链里用到的平台/台阶/斜坡；高度按 40 m × 12 m 范围内的最高地形取。 */
void SpawnTestGeometry(FS14TestState& State)
{
	UWorld* World = State.World.Get();
	USimSubsystem* Sim = State.Sim.Get();
	if (World == nullptr || Sim == nullptr)
	{
		return;
	}

	float MinGround = TNumericLimits<float>::Max();
	float MaxGround = TNumericLimits<float>::Lowest();
	for (int32 TileX = 0; TileX <= 40; TileX += 2)
	{
		for (int32 TileY = -6; TileY <= 6; TileY += 2)
		{
			const float Ground =
			    static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
			MinGround = FMath::Min(MinGround, Ground);
			MaxGround = FMath::Max(MaxGround, Ground);
		}
	}
	State.PadTopZ = MaxGround + 80.0f;
	State.PadCenter = FVector(2000.0f, 0.0f, State.PadTopZ - 50.0f);
	UE_LOG(LogWorldS14, Display,
	       TEXT("[S14][TEST] pad: terrainRange=[%.0f..%.0f] padTop=%.0f center=(%.0f,%.0f)"),
	       MinGround, MaxGround, State.PadTopZ, State.PadCenter.X, State.PadCenter.Y);

	// 40 m × 12 m × 1 m 平地（顶面 = PadTopZ；覆盖 10 m/20 m 坠落与台阶/斜坡）。
	SpawnTestBlock(World, State.PadCenter, FVector(4000.0f, 1200.0f, 100.0f));

	// 45 cm 台阶（5 m × 5 m，顶面 = PadTopZ + 45）。
	State.StepTopZ = State.PadTopZ + 45.0f;
	SpawnTestBlock(World,
	               FVector(State.PadCenter.X + 600.0f, 0.0f, State.StepTopZ - 22.5f),
	               FVector(500.0f, 500.0f, 45.0f));

	// 44° 斜坡（6 m 长 × 2 m 宽 × 40 cm 厚），沿 +X 上升。
	const float RampRadians = FMath::DegreesToRadians(44.0f);
	const float RampCenterX = State.PadCenter.X + 1300.0f + 300.0f * FMath::Cos(RampRadians);
	const float RampCenterZ = State.PadTopZ + 300.0f * FMath::Sin(RampRadians) - 10.0f;
	SpawnTestBlock(World, FVector(RampCenterX, 0.0f, RampCenterZ), FVector(600.0f, 200.0f, 40.0f),
	               FRotator(44.0f, 0.0f, 0.0f));
}

bool RunS14TestTick(FS14TestState& State)
{
	UWorld* World = State.World.Get();
	AFactoryPlayerController* PC = State.PC.Get();
	AFactoryCharacter* Character = State.Character.Get();
	USimSubsystem* Sim = State.Sim.Get();
	UFactoryGameFlow* Flow = State.Flow.Get();
	if (World == nullptr || PC == nullptr || Character == nullptr || Sim == nullptr || Flow == nullptr)
	{
		UE_LOG(LogWorldS14, Error, TEXT("[S14][TEST] lost world/PC/character/sim/flow - abort"));
		return false;
	}

	const double Now = FPlatformTime::Seconds();
	const double Elapsed = Now - State.StartSeconds;

	// 测试用「持续前进」：LaunchCharacter 的初速度会被地面摩擦迅速吃掉，
	// 台阶/斜坡必须像玩家按 W 一样每帧给输入。
	if (State.bDriveForward)
	{
		Character->AddMovementInput(FVector(1.0f, 0.0f, 0.0f), 1.0f);
	}

	// GameOver 黑屏窗口截图（在 0.5 s 自动读档之前；等 0.25 s 让相机淡出到黑）。
	if (Flow->GetState() == EFactoryGameState::GameOver)
	{
		if (State.GameOverSeenAt < 0.0)
		{
			State.GameOverSeenAt = Now;
		}
		if (!State.bGameOverShot && State.bShots && Now - State.GameOverSeenAt > 0.25)
		{
			TakeShot(TEXT("06_gameover"));
			State.bGameOverShot = true;
		}
	}

	// 自动存档出现后截图（toast 由 USimSubsystem 弹，等 0.3 s 再截）。
	if (State.bAutoSaveSeen && !State.bAutoSaveShot && State.bShots && Now - State.AutoSaveSeenAt > 0.3)
	{
		TakeShot(TEXT("07_autosave"));
		State.bAutoSaveShot = true;
	}

	// 主菜单停留 0.4 s 后截图（让菜单布局与淡入完成），然后再继续开新局。
	if (Flow->GetState() == EFactoryGameState::MainMenu && !State.bMenuShot && State.bShots &&
	    State.MenuSeenAt > 0.0 && Now - State.MenuSeenAt > 0.4)
	{
		TakeShot(TEXT("08_mainmenu"));
		State.bMenuShot = true;
	}

	auto CheckStand = [&]()
	{
		// S26：v3 地形更陡、网格（S24 sigma 2 m + Catmull-Rom）与 SampleHeightCm 的差值在
		// 起伏地面上可到 1 m 以上；站立自检固定用 (0,0) 时「脚底 Z ≈ 采样高度 + 半高」不再成立。
		// 改为在出生点附近挑一块最平的 3×3 地块作为锚点：自检仍然比较「脚底 = 地面 + 半高」，
		// 只是把锚点从写死坐标换成确定性的平地选择（不改物理/网格代码）。
		const std::int32_t StartX = FMath::FloorToInt(Character->GetActorLocation().X / 100.0f);
		const std::int32_t StartY = FMath::FloorToInt(Character->GetActorLocation().Y / 100.0f);
		std::int32_t BestX = StartX;
		std::int32_t BestY = StartY;
		std::int32_t BestRelief = MAX_int32;
		for (std::int32_t DY = -12; DY <= 12; DY += 2)
		{
			for (std::int32_t DX = -12; DX <= 12; DX += 2)
			{
				const std::int32_t X = StartX + DX;
				const std::int32_t Y = StartY + DY;
				const std::int32_t Center = Sim->GetRuntime().GroundHeightCm(X, Y);
				// 5×5 窗口（覆盖 S24 网格 sigma 2 m 的低通半径）里的最大高差。
				std::int32_t Relief = 0;
				for (std::int32_t WY = -2; WY <= 2; ++WY)
				{
					for (std::int32_t WX = -2; WX <= 2; ++WX)
					{
						Relief = FMath::Max(
						    Relief, FMath::Abs(Sim->GetRuntime().GroundHeightCm(X + WX, Y + WY) - Center));
					}
				}
				if (Relief < BestRelief)
				{
					BestRelief = Relief;
					BestX = X;
					BestY = Y;
				}
			}
		}
		const float Ground = static_cast<float>(Sim->GetRuntime().GroundHeightCm(BestX, BestY));
		State.StandGroundZ = Ground;
		TeleportCharacter(
		    Character, FVector(BestX * 100.0f + 50.0f, BestY * 100.0f + 50.0f,
		                       Ground + S14CapsuleHalfHeight + 20.0f));
		UE_LOG(LogWorldS14, Display,
		       TEXT("[S14][TEST] stand: ground=%.0f tile=(%d,%d) relief=%d spawn z=%.0f"), Ground,
		       BestX, BestY, BestRelief, Character->GetActorLocation().Z);
	};

	switch (State.Stage)
	{
	case 0:
		if (Elapsed >= 0.5)
		{
			CheckStand();
			State.Stage = 1;
			State.StartSeconds = Now;
		}
		break;

	case 1:
		if (Elapsed >= 0.6)
		{
			State.StandZ0 = Character->GetActorLocation().Z;
			State.Stage = 2;
			State.StartSeconds = Now;
		}
		break;

	case 2:
		if (Elapsed >= 0.6)
		{
			const float Z = Character->GetActorLocation().Z;
			const float Sink = State.StandZ0 - Z;
			const bool bOnGround = Character->GetCharacterMovement()->IsMovingOnGround();
			// S26：以**实际碰撞面**为准。S24 网格对 1 m 控制点做 sigma 2 m 高斯低通 +
			// Catmull-Rom，起伏地面上「网格面」与 `SampleHeightCm` 可差 1 m 以上；站立自检关心的是
			// 「脚底贴在碰撞面上、没有下沉」，所以从脚底上方向下打一条射线取真实地面 Z。
			float SurfaceZ = State.StandGroundZ;
			{
				const FVector Feet = Character->GetActorLocation();
				FHitResult Hit;
				FCollisionQueryParams Params(SCENE_QUERY_STAT(S14StandGround), false, Character);
				if (Character->GetWorld() != nullptr &&
				    Character->GetWorld()->LineTraceSingleByChannel(
				        Hit, FVector(Feet.X, Feet.Y, Feet.Z + 300.0f),
				        FVector(Feet.X, Feet.Y, Feet.Z - 800.0f), ECC_WorldStatic, Params))
				{
					SurfaceZ = Hit.ImpactPoint.Z;
				}
			}
			AddCheck(State, TEXT("stand_no_sink"),
			         Sink < 3.0f && bOnGround &&
			             FMath::Abs(Z - (SurfaceZ + S14CapsuleHalfHeight)) < 12.0f,
			         FString::Printf(TEXT("sink=%.1f z=%.1f surface=%.1f sample=%.1f walking=%d"),
			                         Sink, Z, SurfaceZ, State.StandGroundZ, bOnGround ? 1 : 0));
			if (State.bShots)
			{
				PC->SetControlRotation(FRotator(-8.0f, 0.0f, 0.0f));
				TakeShot(TEXT("01_stand"));
			}
			// 跳跃
			State.JumpBaseZ = Z;
			State.JumpPeakZ = Z;
			State.bJumpAirborne = true;
			Character->Jump();
			State.Stage = 3;
			State.StartSeconds = Now;
		}
		break;

	case 3:
		if (State.bJumpAirborne && !Character->GetCharacterMovement()->IsMovingOnGround())
		{
			State.JumpPeakZ = FMath::Max(State.JumpPeakZ, Character->GetActorLocation().Z);
		}
		if (State.bJumpAirborne && Elapsed >= 0.2 &&
		    Character->GetCharacterMovement()->IsMovingOnGround())
		{
			const float Delta = State.JumpPeakZ - State.JumpBaseZ;
			AddCheck(State, TEXT("jump_apex"), Delta > 50.0f,
			         FString::Printf(TEXT("apexDelta=%.1f cm (jumpZ=420)"), Delta));
			State.bJumpAirborne = false;
			State.bJumpChecked = true;
			State.StartSeconds = Now;
		}
		if (State.bJumpChecked && Elapsed >= 0.6)
		{
			const bool bLanded = Character->GetCharacterMovement()->IsMovingOnGround();
			AddCheck(State, TEXT("jump_land"), bLanded,
			         FString::Printf(TEXT("walking=%d z=%.1f"), bLanded ? 1 : 0,
			                         Character->GetActorLocation().Z));
			SpawnTestGeometry(State);
			TeleportCharacter(Character,
			                  FVector(State.PadCenter.X - 600.0f, 0.0f,
			                          State.PadTopZ + S14CapsuleHalfHeight + 10.0f));
			State.Stage = 4;
			State.StartSeconds = Now;
		}
		break;

	case 4:
		if (Elapsed >= 0.7)
		{
			// 45 cm 台阶：像玩家按 W 一样持续向 +X 走。
			TeleportCharacter(Character,
			                  FVector(State.PadCenter.X - 100.0f, 0.0f,
			                          State.PadTopZ + S14CapsuleHalfHeight + 5.0f));
			State.bDriveForward = true;
			State.Stage = 5;
			State.StartSeconds = Now;
		}
		break;

	case 5:
		if (State.bDriveForward)
		{
			// 一旦站上 45 cm 台阶就停（继续走会从台阶另一头掉下去）。
			const float Z = Character->GetActorLocation().Z;
			if (Z >= State.StepTopZ + S14CapsuleHalfHeight - 8.0f || Elapsed > 2.5)
			{
				State.bDriveForward = false;
				State.bStepReached = true;
				State.StartSeconds = Now;
			}
		}
		else if (Elapsed >= 0.3)
		{
			const float Z = Character->GetActorLocation().Z;
			const bool bOnStep = Z >= State.StepTopZ + S14CapsuleHalfHeight - 12.0f;
			AddCheck(State, TEXT("step_45cm"), bOnStep,
			         FString::Printf(TEXT("z=%.1f x=%.1f stepTop=%.1f expected>=%.1f"), Z,
			                         Character->GetActorLocation().X, State.StepTopZ,
			                         State.StepTopZ + S14CapsuleHalfHeight - 12.0f));
			if (State.bShots)
			{
				PC->SetControlRotation(FRotator(-12.0f, 0.0f, 0.0f));
				TakeShot(TEXT("02_step45"));
			}
			// 44° 斜坡：从坡底沿 +X 上坡。
			TeleportCharacter(Character,
			                  FVector(State.PadCenter.X + 950.0f, 0.0f,
			                          State.PadTopZ + S14CapsuleHalfHeight + 5.0f));
			State.bDriveForward = true;
			State.bStepReached = false;
			State.bSlopeReached = false;
			State.Stage = 6;
			State.StartSeconds = Now;
		}
		break;

	case 6:
		if (State.bDriveForward)
		{
			const float Z = Character->GetActorLocation().Z;
			// 在斜坡上爬升 1.2 m（>=60 cm 要求的 2 倍）再停，确保不是只跨过坡脚。
			if (Z > State.PadTopZ + S14CapsuleHalfHeight + 120.0f || Elapsed > 2.5)
			{
				const FVector Normal =
				    Character->GetCharacterMovement()->CurrentFloor.HitResult.ImpactNormal;
				State.SlopeSampleDegrees =
				    FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Normal.Z, -1.0f, 1.0f)));
				State.bDriveForward = false;
				State.bSlopeReached = true;
				State.StartSeconds = Now;
			}
		}
		else if (Elapsed >= 0.25)
		{
			const float Z = Character->GetActorLocation().Z;
			const float Gain = Z - (State.PadTopZ + S14CapsuleHalfHeight);
			const FVector Normal =
			    Character->GetCharacterMovement()->CurrentFloor.HitResult.ImpactNormal;
			const float SlopeDegrees =
			    FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Normal.Z, -1.0f, 1.0f)));
			const float ReportedSlope = State.SlopeSampleDegrees > 1.0f ? State.SlopeSampleDegrees
			                                                           : SlopeDegrees;
			const bool bClimbed = Gain > 60.0f;
			const bool bSlopeMatches = ReportedSlope > 40.0f && ReportedSlope < 46.0f;
			AddCheck(State, TEXT("slope_44deg"), bClimbed && bSlopeMatches,
			         FString::Printf(TEXT("zGain=%.1f x=%.1f floorSlope=%.1f walkableAngle=%.1f"),
			                         Gain, Character->GetActorLocation().X, ReportedSlope,
			                         Character->GetCharacterMovement()->GetWalkableFloorAngle()));
			if (State.bShots)
			{
				PC->SetControlRotation(FRotator(-10.0f, 0.0f, 0.0f));
				TakeShot(TEXT("03_slope44"));
			}
			State.Stage = 7;
			State.StartSeconds = Now;
		}
		break;

	case 7:
		if (Elapsed >= 0.2)
		{
			// 碰撞：地形 / 机器 / 管道。用 CapsuleSweep（和角色同一形状）而不是视觉判断。
			const World::Data::MachineDef* WallDef = World::Data::FindMachineDef(std::string_view("wall"));
			const World::Data::MachineDef* PipeDef = World::Data::FindMachineDef(std::string_view("pipe_t1"));
			if (WallDef != nullptr)
			{
				Sim->GetRuntime().Enqueue(
				    World::Sim::SimCommand::BuildMachine(60, 40, WallDef->Id, 0));
			}
			if (PipeDef != nullptr)
			{
				Sim->GetRuntime().Enqueue(World::Sim::SimCommand::BuildPipe(60, 42, PipeDef->Id, 0));
			}
			Sim->StepSimulation(1);
			State.Stage = 8;
			State.StartSeconds = Now;
		}
		break;

	case 8:
		if (Elapsed >= 0.5)
		{
			FCollisionQueryParams Params(SCENE_QUERY_STAT(S14Test), false);
			Params.AddIgnoredActor(Character);
			const FCollisionShape Capsule =
			    FCollisionShape::MakeCapsule(S14CapsuleRadius, S14CapsuleHalfHeight);

			const float OriginGround =
			    static_cast<float>(Sim->GetRuntime().GroundHeightCm(0, 0));
			FHitResult TerrainHit;
			const bool bTerrain = World->SweepSingleByChannel(
			    TerrainHit, FVector(50.0f, 50.0f, OriginGround + 500.0f),
			    FVector(50.0f, 50.0f, OriginGround - 500.0f), FQuat::Identity, ECC_Pawn, Capsule,
			    Params);

			const float WallGround =
			    static_cast<float>(Sim->GetRuntime().GroundHeightCm(60, 40));
			FHitResult WallHit;
			const bool bWall = World->SweepSingleByChannel(
			    WallHit, FVector(5900.0f, 4050.0f, WallGround + S14CapsuleHalfHeight),
			    FVector(6200.0f, 4050.0f, WallGround + S14CapsuleHalfHeight), FQuat::Identity,
			    ECC_Pawn, Capsule, Params);

			const float PipeGround =
			    static_cast<float>(Sim->GetRuntime().GroundHeightCm(60, 42));
			FHitResult PipeHit;
			const bool bPipe = World->SweepSingleByChannel(
			    PipeHit, FVector(5900.0f, 4250.0f, PipeGround + S14CapsuleHalfHeight),
			    FVector(6200.0f, 4250.0f, PipeGround + S14CapsuleHalfHeight), FQuat::Identity,
			    ECC_Pawn, Capsule, Params);

			AddCheck(State, TEXT("collision_terrain"), bTerrain,
			         FString::Printf(TEXT("hit=%d actor=%s"), bTerrain ? 1 : 0,
			                         *GetNameSafe(TerrainHit.GetActor())));
			AddCheck(State, TEXT("collision_machine"), bWall,
			         FString::Printf(TEXT("hit=%d actor=%s"), bWall ? 1 : 0,
			                         *GetNameSafe(WallHit.GetActor())));
			AddCheck(State, TEXT("collision_pipe"), bPipe,
			         FString::Printf(TEXT("hit=%d actor=%s"), bPipe ? 1 : 0,
			                         *GetNameSafe(PipeHit.GetActor())));

			// 交互距离 ≤8 m：玩家脚下格子可交互，20 m 外不可交互。
			const int32 PlayerTileX =
			    FMath::FloorToInt(Character->GetActorLocation().X / 100.0f);
			const int32 PlayerTileY =
			    FMath::FloorToInt(Character->GetActorLocation().Y / 100.0f);
			const bool bNear = PC->IsWithinInteractionRange(PlayerTileX, PlayerTileY);
			const bool bFar = PC->IsWithinInteractionRange(PlayerTileX + 20, PlayerTileY);
			AddCheck(State, TEXT("interaction_range_8m"), bNear && !bFar,
			         FString::Printf(TEXT("near(0m)=%d far(20m)=%d limit=%.0fm"), bNear ? 1 : 0,
			                         bFar ? 1 : 0, PC->InteractionRangeCm / 100.0f));
			if (State.bShots)
			{
				TakeShot(TEXT("04_colliders"));
			}
			State.Stage = 9;
			State.StartSeconds = Now;
		}
		break;

	case 9:
		if (Elapsed >= 0.4)
		{
			// S52：生命上限改为 1 —— 10 m 坠落（impact ≈ 1400 cm/s、2 点伤害）会直接致死，
			// 因此这一段验证的是「坠落伤害 → 死亡 → 自动读档」，而不是扣血后继续游玩。
			Sim->GetSurvival().SetFromSaved(1, 100);
			Sim->SyncSurvivalToPlayer();
			State.HealthBeforeFall = Sim->GetSurvival().GetHealth();
			// 暂停 / 恢复的检查放在死亡之前做（死了以后流程会被 GameOver 接管）。
			Flow->RequestPause(TEXT("s14test pause"));
			const bool bPaused = UGameplayStatics::IsGamePaused(World);
			AddCheck(State, TEXT("flow_pause"), bPaused && Flow->GetState() == EFactoryGameState::Paused,
			         FString::Printf(TEXT("state=%s pausedWorld=%d"), *Flow->GetStateName(), bPaused ? 1 : 0));
			Flow->RequestResume(TEXT("s14test resume"));
			const bool bResumed = !UGameplayStatics::IsGamePaused(World) &&
			                      Flow->GetState() == EFactoryGameState::Playing;
			AddCheck(State, TEXT("flow_resume"), bResumed,
			         FString::Printf(TEXT("state=%s pausedWorld=%d"), *Flow->GetStateName(),
			                         UGameplayStatics::IsGamePaused(World) ? 1 : 0));
			State.bPauseChecked = true;
			Character->ResetFallTracking();
			State.bFallObserved = false;
			State.FallDamageObserved = 0;
			State.FallImpactObserved = 0.0f;
			TeleportCharacter(Character,
			                  FVector(State.PadCenter.X - 600.0f, 0.0f,
			                          State.PadTopZ + 1000.0f + S14CapsuleHalfHeight));
			UE_LOG(LogWorldS14, Display,
			       TEXT("[S14][TEST] 10 m fall: startZ=%.1f padTop=%.1f hpBefore=%d"),
			       Character->GetActorLocation().Z, State.PadTopZ, State.HealthBeforeFall);
			State.Stage = 10;
			State.StartSeconds = Now;
		}
		break;

	case 10:
		if (!State.bFallObserved && Character->GetLastFallDamage() > 0)
		{
			State.bFallObserved = true;
			State.FallDamageObserved = Character->GetLastFallDamage();
			State.FallImpactObserved = Character->GetLastLandedSpeed();
			State.StartSeconds = Now;
			UE_LOG(LogWorldS14, Display,
			       TEXT("[S14][TEST] 10 m landed: impact=%.0f damage=%d state=%s"),
			       State.FallImpactObserved, State.FallDamageObserved, *Flow->GetStateName());
		}
		if (State.bFallObserved && Elapsed >= 0.3)
		{
			const int32 HealthAfter = Sim->GetSurvival().GetHealth();
			const int32 ExpectedDamage = State.FallImpactObserved > 600.0f
			                                 ? FMath::FloorToInt((State.FallImpactObserved - 600.0f) / 400.0f)
			                                 : 0;
			bool bSawGameOverNow = Flow->GetState() == EFactoryGameState::GameOver;
			for (const FString& Line : Flow->GetTransitions())
			{
				if (Line.Contains(TEXT("-> GameOver")))
				{
					bSawGameOverNow = true;
				}
			}
			// 1 HP：伤害必须等于公式值，且落地即死（生命归零 + 进了 GameOver）。
			AddCheck(State, TEXT("fall_10m_lethal"),
			         State.FallDamageObserved > 0 && State.FallDamageObserved == ExpectedDamage &&
			             HealthAfter == 0 && bSawGameOverNow,
			         FString::Printf(TEXT("impact=%.0f damage=%d hp=%d->%d expected=%d state=%s"),
			                         State.FallImpactObserved, State.FallDamageObserved,
			                         State.HealthBeforeFall, HealthAfter, ExpectedDamage,
			                         *Flow->GetStateName()));
			if (State.bShots)
			{
				PC->SetControlRotation(FRotator(-6.0f, 0.0f, 0.0f));
				TakeShot(TEXT("05_fall_damage"));
			}
			State.bDeathChecked = State.bDeathChecked || bSawGameOverNow;
			State.Stage = 12;
			State.StartSeconds = Now;
		}
		break;

	case 11:
		// S52：暂停/恢复检查已挪到 case 9 的坠落之前；1 HP 下坠落直接进 GameOver，
		// 这一档保留为空，避免旧检查在死亡后误报。
		State.Stage = 12;
		State.StartSeconds = Now;
		break;

	case 12:
		if (Flow->GetState() == EFactoryGameState::GameOver)
		{
			State.bDeathChecked = true;
		}
		if (Elapsed >= 4.0)
		{
			const bool bPlaying = Flow->GetState() == EFactoryGameState::Playing;
			bool bSawGameOver = false;
			for (const FString& Line : Flow->GetTransitions())
			{
				if (Line.Contains(TEXT("-> GameOver")))
				{
					bSawGameOver = true;
				}
			}
			AddCheck(State, TEXT("death_autoload"), bPlaying && bSawGameOver && State.bDeathChecked,
			         FString::Printf(TEXT("state=%s sawGameOver=%d hp=%d attempts=%d"),
			                         *Flow->GetStateName(), bSawGameOver ? 1 : 0,
			                         Sim->GetSurvival().GetHealth(), Flow->GetGameOverLoadAttempts()));
			State.Stage = 13;
			State.StartSeconds = Now;
			State.AutoSaveWaitDeadline = Now + 45.0;
			UE_LOG(LogWorldS14, Display,
			       TEXT("[S14][TEST] sim metrics after death: pumps=%llu totalSteps=%llu tick=%llu "
			            "autosaveIn=%.1fs"),
			       static_cast<unsigned long long>(Sim->GetMetrics().Pumps),
			       static_cast<unsigned long long>(Sim->GetMetrics().TotalSteps),
			       static_cast<unsigned long long>(Sim->GetRuntime().GetWorld().Tick()),
			       Flow->GetSecondsUntilAutoSave());
		}
		break;

	case 13:
		if (!State.bAutoSaveSeen)
		{
			// AutoSaveCount 包含开局那次；出现第二次 = 定时自动存档真的发生了。
			if (Flow->GetAutoSaveCount() > State.InitialAutoSaveCount &&
			    !Sim->IsBackgroundSaveInFlight())
			{
				State.bAutoSaveSeen = true;
				State.AutoSaveSeenAt = Now;
				const FFactorySaveSlotInfo Info = FactorySaveSlots::ScanSlot(TEXT("Auto"));
				AddCheck(State, TEXT("autosave_interval"), Info.bAvailable,
				         FString::Printf(TEXT("saveCount=%d interval=%.0fs tick=%llu bytes=%llu"),
				                         Flow->GetAutoSaveCount(),
				                         Flow->GetAutoSaveIntervalSeconds(),
				                         static_cast<unsigned long long>(Info.Tick),
				                         static_cast<unsigned long long>(Info.FileBytes)));
				if (UFactoryHUDWidget* HUD = PC->GetHudWidget())
				{
					HUD->ShowToast(TEXT("自动存档已写入 Auto（30 s 验收测试）"), 6.0f);
				}
			}
			else if (Now > State.AutoSaveWaitDeadline)
			{
				AddCheck(State, TEXT("autosave_interval"), false,
				         FString::Printf(TEXT("timeout after %.0fs saveCount=%d inFlight=%d"),
				                         Flow->GetAutoSaveIntervalSeconds(),
				                         Flow->GetAutoSaveCount(),
				                         Sim->IsBackgroundSaveInFlight() ? 1 : 0));
				State.bAutoSaveSeen = true;
				State.AutoSaveSeenAt = Now;
			}
		}
		if (State.bAutoSaveSeen && Now - State.AutoSaveSeenAt >= 0.8)
		{
			// MainMenu → Playing 也要走统一入口（先停在主菜单截图，再开新局）。
			Flow->RequestMainMenu(TEXT("s14test main menu"));
			State.MenuSeenAt = Now;
			State.Stage = 15;
			State.StartSeconds = Now;
		}
		break;

	case 15:
		if (Elapsed >= 0.6)
		{
			const bool bMenu = Flow->GetState() == EFactoryGameState::MainMenu;
			const bool bStarted =
			    Flow->StartSession(EFactorySessionKind::Default, TEXT("s14test menu start"));
			const bool bPlaying = Flow->GetState() == EFactoryGameState::Playing;
			AddCheck(State, TEXT("flow_mainmenu_playing"), bMenu && bStarted && bPlaying,
			         FString::Printf(TEXT("menu=%d start=%d state=%s"), bMenu ? 1 : 0,
			                         bStarted ? 1 : 0, *Flow->GetStateName()));
			State.bMenuChecked = true;
			State.Stage = 16;
			State.StartSeconds = Now;
		}
		break;

	case 16:
		if (Elapsed >= 0.8)
		{
			// 状态机日志：Boot/Playing/Paused/GameOver/Loading/MainMenu 全部出现。
			bool bSawBoot = false;
			bool bSawPlaying = false;
			bool bSawPaused = false;
			bool bSawGameOver = false;
			bool bSawLoading = false;
			bool bSawMenu = false;
			for (const FString& Line : Flow->GetTransitions())
			{
				bSawBoot |= Line.Contains(TEXT("-> Boot"));
				bSawPlaying |= Line.Contains(TEXT("-> Playing"));
				bSawPaused |= Line.Contains(TEXT("-> Paused"));
				bSawGameOver |= Line.Contains(TEXT("-> GameOver"));
				bSawLoading |= Line.Contains(TEXT("-> Loading"));
				bSawMenu |= Line.Contains(TEXT("-> MainMenu"));
			}
			AddCheck(State, TEXT("flow_states_all"),
			         bSawBoot && bSawPlaying && bSawPaused && bSawGameOver && bSawLoading && bSawMenu,
			         FString::Printf(TEXT("boot=%d playing=%d paused=%d gameover=%d loading=%d mainmenu=%d transitions=%d"),
			                         bSawBoot ? 1 : 0, bSawPlaying ? 1 : 0, bSawPaused ? 1 : 0,
			                         bSawGameOver ? 1 : 0, bSawLoading ? 1 : 0, bSawMenu ? 1 : 0,
			                         Flow->GetTransitionCount()));

			const bool bPass = State.Fail == 0;
			UE_LOG(LogWorldS14, Display,
			       TEXT("[S14][TEST] summary: checks=%d pass=%d fail=%d failList=\"%s\" autosaves=%d "
			            "profile=%s"),
			       State.Pass + State.Fail, State.Pass, State.Fail, *State.FailList,
			       Flow->GetAutoSaveCount(), *Flow->GetStateName());
			for (const FString& Line : Flow->GetTransitions())
			{
				UE_LOG(LogWorldS14, Display, TEXT("[S14][TEST] transition %s"), *Line);
			}
			UE_LOG(LogWorldS14, Display, TEXT("[S14][TEST] RESULT: %s"),
			       bPass ? TEXT("PASS") : TEXT("FAIL"));
			State.bFinished = true;
			if (State.bAutoQuit)
			{
				GLog->Flush();
				FPlatformMisc::RequestExit(true, TEXT("world.s14test"));
			}
			return false;
		}
		break;
	}

	return true;
}

void HandleS14Test(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	AFactoryPlayerController* PC =
	    World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController()) : nullptr;
	AFactoryCharacter* Character = PC != nullptr ? Cast<AFactoryCharacter>(PC->GetPawn()) : nullptr;
	UFactoryGameFlow* Flow = World != nullptr ? UFactoryGameFlow::Get(World) : nullptr;
	if (Sim == nullptr || PC == nullptr || Character == nullptr || Flow == nullptr)
	{
		UE_LOG(LogWorldS14, Error,
		       TEXT("[S14][TEST] RESULT: FAIL (sim=%d pc=%d character=%d flow=%d)"),
		       Sim != nullptr ? 1 : 0, PC != nullptr ? 1 : 0, Character != nullptr ? 1 : 0,
		       Flow != nullptr ? 1 : 0);
		return;
	}

	TSharedPtr<FS14TestState> State = MakeShared<FS14TestState>();
	State->World = World;
	State->PC = PC;
	State->Character = Character;
	State->Sim = Sim;
	State->Flow = Flow;
	State->AutoSaveSeconds = Args.Num() > 0 ? FMath::Clamp(FCString::Atof(*Args[0]), 1.0f, 3600.0f) : 30.0f;
	State->bAutoQuit = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : true;
	State->bShots = Args.Num() > 2 ? FCString::Atoi(*Args[2]) != 0 : false;
	State->StartSeconds = FPlatformTime::Seconds();

	// 干净 S7 世界 + 起始物资；然后由状态机进入 Playing 并写一次 Auto（死亡读档的基线）。
	Sim->StartS7Session();
	Flow->StartSession(EFactorySessionKind::Default, TEXT("s14test baseline"));
	Flow->SetAutoSaveIntervalSeconds(State->AutoSaveSeconds);
	State->InitialAutoSaveCount = Flow->GetAutoSaveCount();

	UE_LOG(LogWorldS14, Display,
	       TEXT("[S14][TEST] start: autoSaveInterval=%.0fs autosaveCount=%d shots=%d pawn=%s "
	            "simPaused=%d gamePaused=%d worldTick=%llu"),
	       State->AutoSaveSeconds, State->InitialAutoSaveCount, State->bShots ? 1 : 0,
	       *Character->GetClass()->GetName(), Sim->IsSimTickPaused() ? 1 : 0,
	       UGameplayStatics::IsGamePaused(World) ? 1 : 0,
	       static_cast<unsigned long long>(Sim->GetRuntime().GetWorld().Tick()));
	UE_LOG(LogWorldS14, Display,
	       TEXT("[S14][TEST] sim metrics start: pumps=%llu totalSteps=%llu map=%s"),
	       static_cast<unsigned long long>(Sim->GetMetrics().Pumps),
	       static_cast<unsigned long long>(Sim->GetMetrics().TotalSteps), *World->GetMapName());

	FTSTicker::GetCoreTicker().AddTicker(
	    FTickerDelegate::CreateLambda(
	        [State](float) -> bool
	        {
		        if (State->bFinished)
		        {
			        return false;
		        }
		        return RunS14TestTick(*State);
	        }),
	    0.0f);
}

/**
 * world.s14failtest [AutoQuit=1]：死亡 + Auto 槽不可用 → 停在 GameOver 并提示，不崩。
 * 做法：先由状态机写一份 Auto，把 Auto 改名藏起来，再把生命设 0；
 * 0.5 s 后状态机自动读档失败，应保持 GameOver；最后恢复 Auto 文件。
 */
void HandleS14FailTest(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	UFactoryGameFlow* Flow = World != nullptr ? UFactoryGameFlow::Get(World) : nullptr;
	if (Sim == nullptr || Flow == nullptr)
	{
		UE_LOG(LogWorldS14, Error, TEXT("[S14][TEST] failtest RESULT: FAIL (sim/flow missing)"));
		return;
	}
	const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
	const FString AutoPath = FactorySaveSlots::SlotPath(TEXT("Auto"));
	const FString BackupPath = AutoPath + TEXT(".s14bak");

	Sim->StartS7Session();
	Flow->StartSession(EFactorySessionKind::Default, TEXT("s14failtest baseline"));
	const bool bHadAuto = IFileManager::Get().FileExists(*AutoPath);
	if (bHadAuto)
	{
		IFileManager::Get().Delete(*BackupPath, false, true, true);
		IFileManager::Get().Copy(*BackupPath, *AutoPath);
		IFileManager::Get().Delete(*AutoPath, false, true, true);
	}
	UE_LOG(LogWorldS14, Display,
	       TEXT("[S14][TEST] failtest: Auto hidden (had=%d) -> kill player, expect GameOver stays"),
	       bHadAuto ? 1 : 0);
	Sim->GetSurvival().SetFromSaved(0, 100);
	Sim->SyncSurvivalToPlayer();

	TSharedPtr<int32> Step = MakeShared<int32>(0);
	TSharedPtr<double> Start = MakeShared<double>(FPlatformTime::Seconds());
	FTSTicker::GetCoreTicker().AddTicker(
	    FTickerDelegate::CreateLambda(
	        [Sim, Flow, Step, Start, AutoPath, BackupPath, bAutoQuit](float) -> bool
	        {
		        const double Elapsed = FPlatformTime::Seconds() - *Start;
		        if (*Step == 0 && Elapsed >= 1.8)
		        {
			        *Step = 1;
			        const bool bGameOver = Flow->GetState() == EFactoryGameState::GameOver;
			        const bool bFailed = Flow->IsGameOverLoadFailed();
			        const bool bHasError = !Flow->GetLastError().IsEmpty();
			        const bool bPass = bGameOver && bFailed && bHasError;
			        UE_LOG(LogWorldS14, Display,
			               TEXT("[S14][TEST] failtest CHECK state=%s loadFailed=%d lastError=\"%s\" "
			                    "crash=0 CHECK=%s"),
			               *Flow->GetStateName(), bFailed ? 1 : 0, *Flow->GetLastError(),
			               bPass ? TEXT("PASS") : TEXT("FAIL"));
			        // 恢复 Auto 文件（先删掉可能被写出的空档）。
			        IFileManager::Get().Delete(*AutoPath, false, true, true);
			        if (IFileManager::Get().FileExists(*BackupPath))
			        {
				        IFileManager::Get().Move(*AutoPath, *BackupPath, true, true, true, true);
			        }
			        UE_LOG(LogWorldS14, Display, TEXT("[S14][TEST] failtest RESULT: %s"),
			               bPass ? TEXT("PASS") : TEXT("FAIL"));
			        if (bAutoQuit)
			        {
				        GLog->Flush();
				        FPlatformMisc::RequestExit(true, TEXT("world.s14failtest"));
			        }
			        return false;
		        }
		        return true;
	        }),
	    0.0f);
}

/** world.s14quit：走 RequestQuit（先写一次 Auto，再 QuitGame）。 */void HandleS14Quit(const TArray<FString>& Args, UWorld* World)
{
	UFactoryGameFlow* Flow = World != nullptr ? UFactoryGameFlow::Get(World) : nullptr;
	if (Flow == nullptr)
	{
		UE_LOG(LogWorldS14, Warning, TEXT("[S14][TEST] world.s14quit: no game flow"));
		return;
	}
	UE_LOG(LogWorldS14, Display, TEXT("[S14][TEST] world.s14quit: state=%s -> RequestQuit"),
	       *Flow->GetStateName());
	Flow->RequestQuit(TEXT("world.s14quit"));
}

/** world.s14stats：状态机 / 角色 / 自动存档一行摘要。 */
void HandleS14Stats(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	AFactoryPlayerController* PC =
	    World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController()) : nullptr;
	AFactoryCharacter* Character = PC != nullptr ? Cast<AFactoryCharacter>(PC->GetPawn()) : nullptr;
	UFactoryGameFlow* Flow = World != nullptr ? UFactoryGameFlow::Get(World) : nullptr;
	if (Flow == nullptr)
	{
		UE_LOG(LogWorldS14, Warning, TEXT("[S14][TEST] world.s14stats: no game flow"));
		return;
	}
	const FVector Location = Character != nullptr ? Character->GetActorLocation() : FVector::ZeroVector;
	const int32 AutoCompletions = Sim != nullptr ? Sim->GetBackgroundSaveCompletions() : 0;
	UE_LOG(LogWorldS14, Display,
	       TEXT("[S14][TEST] world.s14stats: state=%s session=%d autoSaves=%d autoFail=%d "
	            "autoInterval=%.0fs nextIn=%.1fs bgCompletions=%d location=(%.0f,%.0f,%.0f) "
	            "walkSpeed=%.0f sprint=%d jumpZ=%.0f step=%.0f slope=%.0f"),
	       *Flow->GetStateName(), Flow->IsSessionActive() ? 1 : 0, Flow->GetAutoSaveCount(),
	       Flow->GetAutoSaveFailCount(), Flow->GetAutoSaveIntervalSeconds(),
	       Flow->GetSecondsUntilAutoSave(), AutoCompletions, Location.X, Location.Y, Location.Z,
	       Character != nullptr ? Character->GetCharacterMovement()->MaxWalkSpeed : 0.0f,
	       Character != nullptr && Character->IsSprinting() ? 1 : 0,
	       Character != nullptr ? Character->GetCharacterMovement()->JumpZVelocity : 0.0f,
	       Character != nullptr ? Character->GetCharacterMovement()->MaxStepHeight : 0.0f,
	       Character != nullptr ? Character->GetCharacterMovement()->GetWalkableFloorAngle() : 0.0f);
}

static FAutoConsoleCommandWithWorldAndArgs GS14TestCommand(
    TEXT("world.s14test"),
    TEXT("S14: character physics / fall damage / death auto-load / autosave / state machine. "
         "Usage: world.s14test [AutoSaveSeconds=30] [AutoQuit=1] [Shots=0]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS14Test));

static FAutoConsoleCommandWithWorldAndArgs GS14QuitCommand(
    TEXT("world.s14quit"), TEXT("S14: request quit through the game flow (writes Auto once)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS14Quit));

static FAutoConsoleCommandWithWorldAndArgs GS14FailTestCommand(
    TEXT("world.s14failtest"),
    TEXT("S14: death with an unavailable Auto slot must stay in GameOver (no crash). "
         "Usage: world.s14failtest [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS14FailTest));

static FAutoConsoleCommandWithWorldAndArgs GS14StatsCommand(
    TEXT("world.s14stats"), TEXT("S14: log state machine / character / autosave status."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS14Stats));
} // namespace
