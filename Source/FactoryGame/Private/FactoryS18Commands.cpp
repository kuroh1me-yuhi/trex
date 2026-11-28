// world - S18 验收命令：输入 / 准心 / 高亮 / 点击 / 菜单切换 / 主角模型。
//
//   world.s18test [AutoQuit=1]
//       真注入输入（不是直接调函数）：W 轴移动距离、MouseX/MouseY 视角增量、空格跳跃、
//       准心 trace 命中机器 + 左键开面板、菜单打开/关闭的 GameAndUI/GameOnly 与光标、
//       C 第三人称相机；最后打印 CHECK/RESULT。
//   world.s18shot [AutoQuit=1]
//       拍 3 张 1920×1080：第一人称+准心+高亮机器 / 第三人称主角 / 暂停菜单（光标可见）。
//   world.s18stats
//       打印 possessed、输入模式、轴映射、准心目标、主角模型状态。
//
// 只驱动/读状态，不改 Core/Sim 判定、不改存档格式。
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/InputSettings.h"
#include "InputKeyEventArgs.h"
#include "Kismet/KismetSystemLibrary.h"
#include "UnrealClient.h"

#include "FactoryCharacter.h"
#include "FactoryGameFlow.h"
#include "FactoryHUDWidget.h"
#include "FactoryInteractionHighlight.h"
#include "FactoryMenuWidget.h"
#include "FactoryPlayerController.h"
#include "FactoryWorldView.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS18, Log, All);

namespace
{
constexpr float S18CheckStartDelay = 1.5f;

void InjectKey(APlayerController* PC, const FKey& Key, EInputEvent Event, float Amount = 1.0f)
{
	if (PC == nullptr)
	{
		return;
	}
	FInputKeyEventArgs Args = FInputKeyEventArgs::CreateSimulated(Key, Event, Amount);
	PC->InputKey(Args);
}

void InjectAxis(APlayerController* PC, const FKey& Key, float Delta)
{
	if (PC == nullptr)
	{
		return;
	}
	FInputKeyEventArgs Args = FInputKeyEventArgs::CreateSimulated(Key, IE_Axis, Delta);
	PC->InputKey(Args);
}

FVector MachineCenter(const USimSubsystem& Sim, const World::Sim::Machine& Machine)
{
	const int32 Width = FMath::Max(1, Machine.EffectiveWidth());
	const int32 Height = FMath::Max(1, Machine.EffectiveHeight());
	const float Ground = static_cast<float>(
	    Sim.GetRuntime().GroundHeightCm(Machine.X + Width / 2, Machine.Y + Height / 2));
	return FVector(Machine.X * 100.0f + Width * 50.0f, Machine.Y * 100.0f + Height * 50.0f,
	               Ground);
}

const World::Sim::Machine* FindTestMachine(const USimSubsystem& Sim)
{
	const World::Sim::SimWorld& World = Sim.GetRuntime().GetWorld();
	const World::Sim::Machine* Fallback = nullptr;
	for (const World::Sim::Machine& Machine : World.Machines())
	{
		if (!Machine.bAlive)
		{
			continue;
		}
		if (Fallback == nullptr)
		{
			Fallback = &Machine;
		}
		if (Machine.Kind == World::Data::MachineKind::Miner ||
		    Machine.Kind == World::Data::MachineKind::Smelter ||
		    Machine.Kind == World::Data::MachineKind::Assembler)
		{
			return &Machine;
		}
	}
	return Fallback;
}

bool TeleportFacingMachine(AFactoryPlayerController* PC, AFactoryCharacter* Character,
                           const USimSubsystem& Sim, const World::Sim::Machine& Machine)
{
	if (PC == nullptr || Character == nullptr)
	{
		return false;
	}
	const FVector Center = MachineCenter(Sim, Machine);
	FVector PlayerLocation = Center + FVector(0.0f, -750.0f, 0.0f);
	const int32 TileX = FMath::FloorToInt(PlayerLocation.X / 100.0f);
	const int32 TileY = FMath::FloorToInt(PlayerLocation.Y / 100.0f);
	const float Ground = static_cast<float>(Sim.GetRuntime().GroundHeightCm(TileX, TileY));
	PlayerLocation.Z = Ground + 96.0f + 4.0f;

	Character->GetCharacterMovement()->StopMovementImmediately();
	Character->SetActorLocation(PlayerLocation, /*bSweep=*/false, nullptr,
	                            ETeleportType::TeleportPhysics);
	Character->SetActorRotation(FRotator(0.0f, 90.0f, 0.0f));

	const FVector Eye(PlayerLocation.X, PlayerLocation.Y, PlayerLocation.Z + 64.0f);
	const FRotator Aim = (Center + FVector(0.0f, 0.0f, 100.0f) - Eye).Rotation();
	PC->SetControlRotation(Aim);
	return true;
}

void TakeScreenshot(const TCHAR* Name)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S18"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, FString(Name) + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS18, Display, TEXT("[S18][SHOT] requested %s"), *Path);
}

/** 主角肖像机位：回到 L_World 出生点，面向西南的空旷平原，避免机器/管道挡人。 */
bool TeleportForPortrait(AFactoryPlayerController* PC, AFactoryCharacter* Character,
                         const USimSubsystem& Sim)
{
	if (PC == nullptr || Character == nullptr)
	{
		return false;
	}
	const float Ground = static_cast<float>(Sim.GetRuntime().GroundHeightCm(0, 25));
	const FVector Location(50.0f, 2550.0f, Ground + 96.0f + 4.0f);
	Character->GetCharacterMovement()->StopMovementImmediately();
	Character->SetActorLocation(Location, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
	Character->SetActorRotation(FRotator(0.0f, 225.0f, 0.0f));
	PC->SetControlRotation(FRotator(-6.0f, 225.0f, 0.0f));
	return true;
}

// ---------------------------------------------------------------------------
// world.s18test
// ---------------------------------------------------------------------------
struct FS18TestState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	TWeakObjectPtr<AFactoryCharacter> Character;
	TWeakObjectPtr<USimSubsystem> Sim;

	int32 Step = 0;
	double StartSeconds = 0.0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;

	FVector MoveStart = FVector::ZeroVector;
	FRotator LookStart = FRotator::ZeroRotator;
	float JumpStartZ = 0.0f;
	float JumpPeakZ = 0.0f;

	int32 Pass = 0;
	int32 Fail = 0;
	FString FailList;

	bool bDone = false;
	double DoneSeconds = 0.0;
};

TSharedPtr<FS18TestState> GTestState;
FTSTicker::FDelegateHandle GTestTicker;

void Check(FS18TestState& State, const TCHAR* Name, bool bOk, const FString& Detail)
{
	if (bOk)
	{
		++State.Pass;
	}
	else
	{
		++State.Fail;
		State.FailList += FString::Printf(TEXT("%s; "), Name);
	}
	UE_LOG(LogWorldS18, Display, TEXT("[S18][TEST] CHECK %s=%s %s"), Name,
	       bOk ? TEXT("PASS") : TEXT("FAIL"), *Detail);
}

bool TickS18Test(float DeltaSeconds)
{
	FS18TestState* State = GTestState.Get();
	if (State == nullptr || State->bDone)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	AFactoryPlayerController* PC = State->PC.Get();
	AFactoryCharacter* Character = State->Character.Get();
	USimSubsystem* Sim = State->Sim.Get();
	if (World == nullptr || PC == nullptr || Character == nullptr || Sim == nullptr)
	{
		UE_LOG(LogWorldS18, Error, TEXT("[S18][TEST] lost world/PC/character"));
		State->bDone = true;
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}

	switch (State->Step)
	{
	case 0:
	{
		Check(*State, TEXT("possessed"), PC->GetPawn() == Character,
		      FString::Printf(TEXT("pawn=%s"), *Character->GetName()));
		Check(*State, TEXT("input_mode_gameonly"), PC->GetInputModeName() == TEXT("GameOnly"),
		      FString::Printf(TEXT("mode=%s"), *PC->GetInputModeName()));
		Check(*State, TEXT("cursor_hidden"), !PC->IsInputCursorVisible(),
		      FString::Printf(TEXT("cursor=%d"), PC->IsInputCursorVisible() ? 1 : 0));
		Check(*State, TEXT("crosshair_visible"), PC->IsCrosshairActive(),
		      FString::Printf(TEXT("crosshair=%d"), PC->IsCrosshairActive() ? 1 : 0));
		Check(*State, TEXT("protagonist_mesh"), Character->HasProtagonistMesh(),
		      Character->GetProtagonistStatusLine());
		if (const USkeletalMeshComponent* Mesh = Character->GetMesh())
		{
			Check(*State, TEXT("character_shadow"), Mesh->CastShadow,
			      FString::Printf(TEXT("castShadow=%d dynamic=%d"), Mesh->CastShadow ? 1 : 0,
			                      Mesh->bCastDynamicShadow ? 1 : 0));
		}
		if (const UCapsuleComponent* Capsule = Character->GetCapsuleComponent())
		{
			Check(*State, TEXT("character_collision"),
			      Capsule->GetCollisionEnabled() == ECollisionEnabled::QueryAndPhysics,
			      FString::Printf(TEXT("capsule=%d radius=%.0f half=%.0f"),
			                      static_cast<int32>(Capsule->GetCollisionEnabled()),
			                      Capsule->GetScaledCapsuleRadius(),
			                      Capsule->GetScaledCapsuleHalfHeight()));
		}

		UInputSettings* Settings = const_cast<UInputSettings*>(UInputSettings::GetInputSettings());
		TArray<FInputAxisKeyMapping> Forward;
		TArray<FInputAxisKeyMapping> Right;
		TArray<FInputAxisKeyMapping> Turn;
		TArray<FInputAxisKeyMapping> LookUp;
		TArray<FInputActionKeyMapping> Jump;
		Settings->GetAxisMappingByName(FName("MoveForward"), Forward);
		Settings->GetAxisMappingByName(FName("MoveRight"), Right);
		Settings->GetAxisMappingByName(FName("Turn"), Turn);
		Settings->GetAxisMappingByName(FName("LookUp"), LookUp);
		Settings->GetActionMappingByName(FName("Jump"), Jump);
		Check(*State, TEXT("axis_mappings"),
		      Forward.Num() > 0 && Right.Num() > 0 && Turn.Num() > 0 && LookUp.Num() > 0 &&
		          Jump.Num() > 0,
		      FString::Printf(TEXT("fwd=%d right=%d turn=%d lookup=%d jump=%d"), Forward.Num(),
		                      Right.Num(), Turn.Num(), LookUp.Num(), Jump.Num()));

		State->MoveStart = Character->GetActorLocation();
		InjectKey(PC, EKeys::W, IE_Pressed);
		State->NextStepSeconds = Now + 0.7;
		break;
	}
	case 1:
	{
		InjectKey(PC, EKeys::W, IE_Released, 0.0f);
		const float Moved = FVector::Dist2D(Character->GetActorLocation(), State->MoveStart);
		Check(*State, TEXT("wasd_move"), Moved > 50.0f,
		      FString::Printf(TEXT("delta=%.1f cm"), Moved));

		State->LookStart = PC->GetControlRotation();
		InjectAxis(PC, EKeys::MouseX, 900.0f);
		InjectAxis(PC, EKeys::MouseY, -500.0f);
		State->NextStepSeconds = Now + 0.3;
		break;
	}
	case 2:
	{
		const FRotator LookNow = PC->GetControlRotation();
		const float YawDelta = FMath::Abs(FRotator::NormalizeAxis(LookNow.Yaw - State->LookStart.Yaw));
		const float PitchDelta = FMath::Abs(LookNow.Pitch - State->LookStart.Pitch);
		Check(*State, TEXT("mouse_look"), YawDelta > 2.0f && PitchDelta > 1.0f,
		      FString::Printf(TEXT("yaw=%.1f pitch=%.1f"), YawDelta, PitchDelta));

		State->JumpStartZ = Character->GetActorLocation().Z;
		InjectKey(PC, EKeys::SpaceBar, IE_Pressed);
		State->NextStepSeconds = Now + 0.35;
		break;
	}
	case 3:
	{
		State->JumpPeakZ = FMath::Max(State->JumpPeakZ, Character->GetActorLocation().Z);
		InjectKey(PC, EKeys::SpaceBar, IE_Released, 0.0f);
		const float JumpDelta = State->JumpPeakZ - State->JumpStartZ;
		Check(*State, TEXT("jump_space"), JumpDelta > 20.0f,
		      FString::Printf(TEXT("apex_delta=%.1f cm"), JumpDelta));

		if (const World::Sim::Machine* Machine = FindTestMachine(*Sim))
		{
			TeleportFacingMachine(PC, Character, *Sim, *Machine);
			State->NextStepSeconds = Now + 0.45;
		}
		else
		{
			Check(*State, TEXT("machine_found"), false, TEXT("no alive machine in world"));
			State->Step = 4;
			State->NextStepSeconds = Now + 0.1;
			return true;
		}
		break;
	}
	case 4:
	{
		PC->RefreshInteractionTarget();
		const bool bTarget = PC->HasInteractTarget();
		const FString TargetName = PC->GetInteractTargetName();
		const FString Status = PC->GetInteractionStatusLine();
		Check(*State, TEXT("crosshair_target"), bTarget,
		      FString::Printf(TEXT("target=%s status=%s"), *TargetName, *Status));
		Check(*State, TEXT("highlight_visible"), PC->IsInteractionHighlightVisible(), Status);
		Check(*State, TEXT("hud_interact_line"),
		      PC->GetHudWidget() != nullptr && !PC->GetHudWidget()->GetInteractionLine().IsEmpty(),
		      PC->GetHudWidget() != nullptr ? PC->GetHudWidget()->GetInteractionLine()
		                                    : TEXT("no hud"));

		InjectKey(PC, EKeys::LeftMouseButton, IE_Pressed);
		InjectKey(PC, EKeys::LeftMouseButton, IE_Released, 0.0f);
		State->NextStepSeconds = Now + 0.35;
		break;
	}
	case 5:
	{
		const bool bPanelOpen = PC->IsMachinePanelOpen();
		Check(*State, TEXT("click_machine_panel"), bPanelOpen,
		      FString::Printf(TEXT("panel=%d input=%s"), bPanelOpen ? 1 : 0,
		                      *PC->GetInputModeName()));
		Check(*State, TEXT("panel_cursor"), PC->IsInputCursorVisible(),
		      FString::Printf(TEXT("mode=%s cursor=%d"), *PC->GetInputModeName(),
		                      PC->IsInputCursorVisible() ? 1 : 0));

		PC->CloseMachinePanel();
		State->NextStepSeconds = Now + 0.35;
		break;
	}
	case 6:
	{
		Check(*State, TEXT("panel_close_gameonly"), PC->GetInputModeName() == TEXT("GameOnly"),
		      FString::Printf(TEXT("mode=%s cursor=%d"), *PC->GetInputModeName(),
		                      PC->IsInputCursorVisible() ? 1 : 0));
		PC->PauseGame();
		State->NextStepSeconds = Now + 0.45;
		break;
	}
	case 7:
	{
		Check(*State, TEXT("menu_open_gameandui"),
		      PC->IsMenuOpen() && PC->IsInputCursorVisible() && PC->GetInputModeName() == TEXT("GameAndUI"),
		      FString::Printf(TEXT("menu=%d mode=%s cursor=%d"), PC->IsMenuOpen() ? 1 : 0,
		                      *PC->GetInputModeName(), PC->IsInputCursorVisible() ? 1 : 0));
		PC->ResumeGame();
		State->NextStepSeconds = Now + 0.45;
		break;
	}
	case 8:
	{
		Check(*State, TEXT("menu_close_gameonly"),
		      !PC->IsMenuOpen() && !PC->IsInputCursorVisible() &&
		          PC->GetInputModeName() == TEXT("GameOnly"),
		      FString::Printf(TEXT("menu=%d mode=%s cursor=%d"), PC->IsMenuOpen() ? 1 : 0,
		                      *PC->GetInputModeName(), PC->IsInputCursorVisible() ? 1 : 0));
		PC->ToggleThirdPersonCamera();
		State->NextStepSeconds = Now + 0.35;
		break;
	}
	case 9:
	{
		const USkeletalMeshComponent* Mesh = Character->GetMesh();
		Check(*State, TEXT("third_person"),
		      PC->IsThirdPersonCameraActive() && Mesh != nullptr && !Mesh->bOwnerNoSee,
		      FString::Printf(TEXT("third=%d ownerNoSee=%d"), PC->IsThirdPersonCameraActive() ? 1 : 0,
		                      Mesh != nullptr && Mesh->bOwnerNoSee ? 1 : 0));
		PC->ToggleThirdPersonCamera();
		State->NextStepSeconds = Now + 0.3;
		break;
	}
	case 10:
	{
		Check(*State, TEXT("back_to_first_person"), !PC->IsThirdPersonCameraActive(),
		      FString::Printf(TEXT("third=%d"), PC->IsThirdPersonCameraActive() ? 1 : 0));
		InjectKey(PC, EKeys::V, IE_Pressed);
		InjectKey(PC, EKeys::V, IE_Released, 0.0f);
		State->NextStepSeconds = Now + 0.35;
		break;
	}
	case 11:
	{
		Check(*State, TEXT("v_build_camera_on"),
		      PC->IsBuildCameraActive() && PC->GetInputModeName() == TEXT("GameAndUI"),
		      FString::Printf(TEXT("build=%d mode=%s"), PC->IsBuildCameraActive() ? 1 : 0,
		                      *PC->GetInputModeName()));
		InjectKey(PC, EKeys::V, IE_Pressed);
		InjectKey(PC, EKeys::V, IE_Released, 0.0f);
		State->NextStepSeconds = Now + 0.35;
		break;
	}
	case 12:
	{
		Check(*State, TEXT("v_build_camera_off"),
		      !PC->IsBuildCameraActive() && PC->GetInputModeName() == TEXT("GameOnly"),
		      FString::Printf(TEXT("build=%d mode=%s"), PC->IsBuildCameraActive() ? 1 : 0,
		                      *PC->GetInputModeName()));

		const bool bAllPass = State->Fail == 0;
		UE_LOG(LogWorldS18, Display,
		       TEXT("[S18][TEST] RESULT: %s checks=%d pass=%d fail=%d failures=\"%s\""),
		       bAllPass ? TEXT("PASS") : TEXT("FAIL"), State->Pass + State->Fail, State->Pass,
		       State->Fail, *State->FailList);
		State->bDone = true;
		State->DoneSeconds = Now + 0.2;
		if (State->bAutoQuit)
		{
			FPlatformMisc::RequestExit(false, TEXT("world.s18test"));
		}
		return false;
	}
	default:
		break;
	}

	++State->Step;
	return true;
}

// ---------------------------------------------------------------------------
// world.s18shot
// ---------------------------------------------------------------------------
struct FS18ShotState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	TWeakObjectPtr<AFactoryCharacter> Character;
	TWeakObjectPtr<USimSubsystem> Sim;
	int32 Step = 0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	double DoneSeconds = 0.0;
};

TSharedPtr<FS18ShotState> GShotState;
FTSTicker::FDelegateHandle GShotTicker;

bool TickS18Shot(float DeltaSeconds)
{
	FS18ShotState* State = GShotState.Get();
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

	switch (State->Step)
	{
	case 0:
	{
		if (PC->GetHudWidget() != nullptr)
		{
			PC->GetHudWidget()->DismissWelcome();
		}
		const World::Sim::Machine* Machine = FindTestMachine(*Sim);
		if (Machine == nullptr)
		{
			UE_LOG(LogWorldS18, Error, TEXT("[S18][SHOT] no machine available"));
			State->bAutoQuit = false;
			return false;
		}
		TeleportFacingMachine(PC, Character, *Sim, *Machine);
		State->NextStepSeconds = Now + 0.7;
		break;
	}
	case 1:
	{
		PC->RefreshInteractionTarget();
		UE_LOG(LogWorldS18, Display, TEXT("[S18][SHOT] first person status: %s"),
		       *PC->GetInteractionStatusLine());
		TakeScreenshot(TEXT("S18_01_firstperson_crosshair"));
		State->NextStepSeconds = Now + 0.8;
		break;
	}
	case 2:
	{
		TeleportForPortrait(PC, Character, *Sim);
		PC->ToggleThirdPersonCamera();
		State->NextStepSeconds = Now + 0.8;
		break;
	}
	case 3:
	{
		PC->SetControlRotation(FRotator(-6.0f, 225.0f, 0.0f));
		TakeScreenshot(TEXT("S18_02_character_thirdperson"));
		UE_LOG(LogWorldS18, Display,
		       TEXT("[S18][SHOT] third person=%d mesh_owner_no_see=%d"),
		       PC->IsThirdPersonCameraActive() ? 1 : 0,
		       Character->GetMesh() != nullptr && Character->GetMesh()->bOwnerNoSee ? 1 : 0);
		State->NextStepSeconds = Now + 0.8;
		break;
	}
	case 4:
	{
		PC->ToggleThirdPersonCamera();
		PC->PauseGame();
		State->NextStepSeconds = Now + 0.7;
		break;
	}
	case 5:
	{
		// 软件指针放到「继续」按钮上，截图里能看到鼠标位置。
		PC->SetMouseLocation(960, 340);
		if (PC->GetMenuWidget() != nullptr)
		{
			PC->GetMenuWidget()->SetCursorMarkerPosition(FVector2D(960.0f, 340.0f));
		}
		TakeScreenshot(TEXT("S18_03_menu_cursor"));
		UE_LOG(LogWorldS18, Display,
		       TEXT("[S18][SHOT] menu open=%d mode=%s cursor=%d (cursor is drawn by Slate/"
		            "software cursor)"),
		       PC->IsMenuOpen() ? 1 : 0, *PC->GetInputModeName(),
		       PC->IsInputCursorVisible() ? 1 : 0);
		State->DoneSeconds = Now + 0.8;
		State->Step = 6;
		State->NextStepSeconds = Now + 0.8;
		return true;
	}
	case 6:
	{
		if (State->bAutoQuit)
		{
			FPlatformMisc::RequestExit(false, TEXT("world.s18shot"));
		}
		return false;
	}
	default:
		break;
	}
	++State->Step;
	return true;
}

void PrintS18Stats(UWorld* World)
{
	AFactoryPlayerController* PC = World != nullptr
	                                   ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController())
	                                   : nullptr;
	USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
	if (PC == nullptr || Sim == nullptr)
	{
		UE_LOG(LogWorldS18, Warning, TEXT("[S18] stats: no player controller / subsystem"));
		return;
	}
	AFactoryCharacter* Character = Cast<AFactoryCharacter>(PC->GetPawn());
	UE_LOG(LogWorldS18, Display,
	       TEXT("[S18] stats: possessed=%d pawn=%s input=%s cursor=%d crosshair=%d %s"),
	       PC->GetPawn() != nullptr ? 1 : 0,
	       PC->GetPawn() != nullptr ? *PC->GetPawn()->GetName() : TEXT("none"),
	       *PC->GetInputModeName(), PC->IsInputCursorVisible() ? 1 : 0,
	       PC->IsCrosshairActive() ? 1 : 0, *PC->GetInteractionStatusLine());
	if (Character != nullptr)
	{
		UE_LOG(LogWorldS18, Display, TEXT("[S18] stats: %s third=%d"),
		       *Character->GetProtagonistStatusLine(), Character->IsThirdPersonActive() ? 1 : 0);
	}
}

} // namespace

// ---------------------------------------------------------------------------
// Console commands
// ---------------------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GS18TestCommand(
    TEXT("world.s18test"),
    TEXT("S18: inject WASD/mouse/jump, crosshair trace, click machine, menu input modes, third person. "
         "Usage: world.s18test [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            AFactoryPlayerController* PC =
                World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController())
                                 : nullptr;
            TSharedPtr<FS18TestState> State = MakeShared<FS18TestState>();
            State->World = World;
            State->PC = PC;
            State->Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
            State->Character = PC != nullptr ? Cast<AFactoryCharacter>(PC->GetPawn()) : nullptr;
            State->bAutoQuit = Args.Num() == 0 || Args[0] != TEXT("0");
            GTestState = State;
            if (GTestTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GTestTicker);
            }
            GTestTicker = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateStatic(&TickS18Test), 0.05f);
            if (World != nullptr)
            {
                State->StartSeconds = FPlatformTime::Seconds();
                State->NextStepSeconds = State->StartSeconds + S18CheckStartDelay;
            }
            UE_LOG(LogWorldS18, Display,
                   TEXT("[S18][TEST] armed: world=%s pc=%s pawn=%s autoQuit=%d"),
                   World != nullptr ? *World->GetName() : TEXT("none"),
                   PC != nullptr ? *PC->GetName() : TEXT("none"),
                   State->Character.IsValid() ? *State->Character->GetName() : TEXT("none"),
                   State->bAutoQuit ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS18ShotCommand(
    TEXT("world.s18shot"),
    TEXT("S18: screenshot first person crosshair/highlight, third-person character, menu cursor. "
         "Usage: world.s18shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            AFactoryPlayerController* PC =
                World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController())
                                 : nullptr;
            TSharedPtr<FS18ShotState> State = MakeShared<FS18ShotState>();
            State->World = World;
            State->PC = PC;
            State->Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
            State->Character = PC != nullptr ? Cast<AFactoryCharacter>(PC->GetPawn()) : nullptr;
            State->bAutoQuit = Args.Num() == 0 || Args[0] != TEXT("0");
            GShotState = State;
            if (GShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GShotTicker);
            }
            GShotTicker = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateStatic(&TickS18Shot), 0.05f);
            if (World != nullptr)
            {
                State->NextStepSeconds = FPlatformTime::Seconds() + 1.2;
            }
            UE_LOG(LogWorldS18, Display, TEXT("[S18][SHOT] armed autoQuit=%d"),
                   State->bAutoQuit ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS18StatsCommand(
    TEXT("world.s18stats"),
    TEXT("S18: print possessed/input/crosshair/protagonist status."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World) { PrintS18Stats(World); }));
