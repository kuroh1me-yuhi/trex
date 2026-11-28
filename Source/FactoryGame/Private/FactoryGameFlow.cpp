// world - S14 游戏状态机实现。
#include "FactoryGameFlow.h"

#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Stats/Stats.h"

#include "FactoryCharacter.h"
#include "FactoryHUDWidget.h"
#include "FactoryLoadingScreen.h"
#include "FactoryPlayerController.h"
#include "FactorySaveSlots.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldFlow, Log, All);

namespace
{
constexpr int32 MaxTransitionLog = 64;

FString StateName(EFactoryGameState State)
{
	switch (State)
	{
	case EFactoryGameState::Boot:
		return TEXT("Boot");
	case EFactoryGameState::MainMenu:
		return TEXT("MainMenu");
	case EFactoryGameState::Playing:
		return TEXT("Playing");
	case EFactoryGameState::Paused:
		return TEXT("Paused");
	case EFactoryGameState::GameOver:
		return TEXT("GameOver");
	case EFactoryGameState::Loading:
		return TEXT("Loading");
	default:
		return TEXT("Unknown");
	}
}
} // namespace

bool UFactoryGameFlow::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UFactoryGameFlow::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	State = EFactoryGameState::Boot;
	LastTransitionLine = TEXT("[S14][FLOW] (init) -> Boot");
	Transitions.Add(LastTransitionLine);
	UE_LOG(LogWorldFlow, Display, TEXT("[S14][FLOW] state machine initialized: Boot"));
}

void UFactoryGameFlow::Deinitialize()
{
	SaveOnExit(TEXT("world deinitialize"));
	Super::Deinitialize();
}

TStatId UFactoryGameFlow::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UFactoryGameFlow, STATGROUP_Tickables);
}

UFactoryGameFlow* UFactoryGameFlow::Get(const UObject* WorldContextObject)
{
	if (WorldContextObject == nullptr || GEngine == nullptr)
	{
		return nullptr;
	}
	const UWorld* World =
	    GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull);
	return World != nullptr ? World->GetSubsystem<UFactoryGameFlow>() : nullptr;
}

AFactoryPlayerController* UFactoryGameFlow::GetPC() const
{
	UWorld* World = GetWorld();
	return World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController()) : nullptr;
}

USimSubsystem* UFactoryGameFlow::GetSim() const
{
	UWorld* World = GetWorld();
	return World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
}

FString UFactoryGameFlow::GetStateName() const
{
	return StateName(State);
}

bool UFactoryGameFlow::IsSessionActive() const
{
	return bSessionActive;
}

void UFactoryGameFlow::SetAutoSaveIntervalSeconds(float Seconds)
{
	AutoSaveIntervalSeconds = FMath::Clamp(Seconds, 1.0f, 3600.0f);
	UE_LOG(LogWorldFlow, Display, TEXT("[S14][AUTOSAVE] interval set to %.1f s (game time)"),
	       AutoSaveIntervalSeconds);
}

double UFactoryGameFlow::GetSecondsUntilAutoSave() const
{
	if (State != EFactoryGameState::Playing)
	{
		return -1.0;
	}
	return FMath::Max(0.0, static_cast<double>(AutoSaveIntervalSeconds) -
	                           (GameTimeSeconds - LastAutoSaveGameTime));
}

void UFactoryGameFlow::SetState(EFactoryGameState NewState, const FString& Reason)
{
	if (State == NewState)
	{
		return;
	}
	const EFactoryGameState OldState = State;
	State = NewState;
	StateElapsedSeconds = 0.0f;

	const USimSubsystem* Sim = GetSim();
	const std::uint64_t TickNow =
	    Sim != nullptr && Sim->IsRuntimeReady()
	        ? static_cast<std::uint64_t>(Sim->GetRuntime().GetWorld().Tick())
	        : 0ull;
	LastTransitionLine = FString::Printf(TEXT("[S14][FLOW] %s -> %s reason=%s tick=%llu"),
	                                     *StateName(OldState), *StateName(NewState), *Reason,
	                                     static_cast<unsigned long long>(TickNow));
	Transitions.Add(LastTransitionLine);
	if (Transitions.Num() > MaxTransitionLog)
	{
		Transitions.RemoveAt(0, Transitions.Num() - MaxTransitionLog);
	}
	UE_LOG(LogWorldFlow, Display, TEXT("%s"), *LastTransitionLine);

	ApplyStateSideEffects(OldState);
}

void UFactoryGameFlow::ApplyStateSideEffects(EFactoryGameState OldState)
{
	AFactoryPlayerController* PC = GetPC();
	USimSubsystem* Sim = GetSim();

	switch (State)
	{
	case EFactoryGameState::Playing:
		if (Sim != nullptr)
		{
			Sim->SetSimTickPaused(false);
		}
		UGameplayStatics::SetGamePaused(this, false);
		SetPlayerInputBlocked(false);
		if (PC != nullptr)
		{
			if (PC->IsMenuOpen())
			{
				PC->CloseMenu();
			}
			PC->SyncInputMode();
			if (PC->GetHudWidget() != nullptr)
			{
				PC->GetHudWidget()->RefreshFromSimulation();
			}
			if (AFactoryCharacter* Character = Cast<AFactoryCharacter>(PC->GetPawn()))
			{
				Character->ResetFallTracking();
			}
		}
		SetCameraFade(1.0f, 0.0f, 0.35f, false);
		break;

	case EFactoryGameState::Paused:
		UGameplayStatics::SetGamePaused(this, true);
		if (PC != nullptr)
		{
			PC->OpenPauseMenu();
			PC->SyncInputMode();
		}
		break;

	case EFactoryGameState::MainMenu:
		UGameplayStatics::SetGamePaused(this, true);
		if (PC != nullptr)
		{
			PC->OpenMainMenu();
			PC->SyncInputMode();
		}
		// GameOver 的黑屏可能还停着：回主菜单时淡入，菜单必须可见（截图/操作都需要）。
		SetCameraFade(1.0f, 0.0f, 0.2f, false);
		break;

	case EFactoryGameState::GameOver:
		if (Sim != nullptr)
		{
			Sim->SetSimTickPaused(true);
		}
		SetPlayerInputBlocked(true);
		if (PC != nullptr)
		{
			PC->SyncInputMode();
			if (PC->GetHudWidget() != nullptr)
			{
				PC->GetHudWidget()->RefreshFromSimulation();
			}
		}
		SetCameraFade(0.0f, 1.0f, 0.2f, true);
		ShowToast(TEXT("生命耗尽 · GameOver：0.5 秒后自动读取 Auto 槽"), 8.0f);
		break;

	case EFactoryGameState::Loading:
		if (Sim != nullptr)
		{
			Sim->SetSimTickPaused(true);
		}
		ShowToast(TEXT("读取中…"), 2.0f);
		break;

	case EFactoryGameState::Boot:
	default:
		break;
	}
	(void)OldState;
}

void UFactoryGameFlow::BeginBoot()
{
	if (State != EFactoryGameState::Boot || bBootPending)
	{
		return;
	}
	bBootPending = true;
	bAutoSaveEnabled = !FParse::Param(FCommandLine::Get(), TEXT("perf"));
	if (!bAutoSaveEnabled)
	{
		UE_LOG(LogWorldFlow, Display, TEXT("[S14][AUTOSAVE] disabled (-perf)"));
	}
	UE_LOG(LogWorldFlow, Display, TEXT("[S14][FLOW] boot requested"));
}

void UFactoryGameFlow::ApplyBoot()
{
	if (!bBootPending)
	{
		return;
	}

	// S52：开机加载界面还在播时先不切状态（标题页/游戏等它播完再出现）。
	// 每帧回到这里一次，播完自然往下走；-noloadingscreen / cvar 关掉时这里恒为 false。
	if (UFactoryLoadingScreen::IsAnyActive())
	{
		return;
	}

	bBootPending = false;

	// S44：默认开机进开始界面（标题页：世界种子 / 开始新世界 / 继续 / 设置 / 退出）。
	// -menu 保持旧语义；-nomenu（以及 -s5 / -perf 这类自测入口）仍直接进游戏。
	const bool bSkipStartScreen = FParse::Param(FCommandLine::Get(), TEXT("nomenu")) ||
	                              FParse::Param(FCommandLine::Get(), TEXT("s5")) ||
	                              FParse::Param(FCommandLine::Get(), TEXT("perf"));
	if (FParse::Param(FCommandLine::Get(), TEXT("menu")) || !bSkipStartScreen)
	{
		// 注意：RequestMainMenu 在 Boot 态会提前返回（它只负责运行期切回主菜单），
		// 所以开机进标题页要直接走状态切换，由 MainMenu 的副作用打开菜单 widget。
		SetState(EFactoryGameState::MainMenu, TEXT("boot start screen"));
	}
	else
	{
		bSessionActive = true;
		if (const USimSubsystem* Sim = GetSim())
		{
			LastAutoSaveTick = Sim->GetRuntime().GetWorld().Tick();
		}
		SetState(EFactoryGameState::Playing, TEXT("boot"));
	}
}

bool UFactoryGameFlow::StartSession(EFactorySessionKind Kind, const FString& Reason, int32 Seed)
{
	USimSubsystem* Sim = GetSim();
	if (Sim == nullptr)
	{
		LastError = TEXT("StartSession: no USimSubsystem");
		UE_LOG(LogWorldFlow, Error, TEXT("[S14][FLOW] %s"), *LastError);
		return false;
	}

	const FString Detail = FString::Printf(TEXT("%s kind=%d"), *Reason, static_cast<int32>(Kind));
	SetState(EFactoryGameState::Loading, Detail);
	Sim->SetSimTickPaused(true);

	switch (Kind)
	{
	case EFactorySessionKind::NewGame:
		// 清单第 2 项：「新游戏」= 干净开局，地图不自动摆放建筑，玩家自己统一摆放。
		// S44：Seed>0 用开始界面（标题页）上显示的种子，0 = 随机抽一个。
		Sim->StartNewWorld(Seed);
		Sim->StartPlaySession();
		break;
	case EFactorySessionKind::Default:
	default:
		break;
	}

	Sim->SetSimTickPaused(false);
	bSessionActive = true;
	bGameOverAutoLoadAttempted = false;
	bGameOverLoadFailed = false;
	LastError.Reset();
	LastAutoSaveTick = Sim->GetRuntime().GetWorld().Tick();
	GameTimeSeconds = 0.0;
	LastAutoSaveGameTime = 0.0;
	SetState(EFactoryGameState::Playing, Detail);
	RequestInitialAutoSave();
	return true;
}

void UFactoryGameFlow::RequestInitialAutoSave()
{
	USimSubsystem* Sim = GetSim();
	if (Sim == nullptr || !bAutoSaveEnabled)
	{
		return;
	}
	const bool bOk = Sim->SaveGameToSlot(TEXT("Auto"));
	const std::uint64_t TickNow = Sim->GetRuntime().GetWorld().Tick();
	LastAutoSaveTick = TickNow;
	if (bOk)
	{
		++AutoSaveCount;
		const FFactorySaveSlotInfo Info = FactorySaveSlots::ScanSlot(TEXT("Auto"));
		UE_LOG(LogWorldFlow, Display,
		       TEXT("[S14][AUTOSAVE] initial session save ok tick=%llu bytes=%llu path=%s"),
		       static_cast<unsigned long long>(TickNow),
		       static_cast<unsigned long long>(Info.FileBytes), *Info.Path);
	}
	else
	{
		++AutoSaveFailCount;
		UE_LOG(LogWorldFlow, Warning, TEXT("[S14][AUTOSAVE] initial session save FAILED"));
	}
}

void UFactoryGameFlow::RequestMainMenu(const FString& Reason)
{
	if (State == EFactoryGameState::Boot || State == EFactoryGameState::MainMenu)
	{
		return;
	}
	SetState(EFactoryGameState::MainMenu, Reason);
}

void UFactoryGameFlow::RequestPause(const FString& Reason)
{
	if (State != EFactoryGameState::Playing)
	{
		return;
	}
	SetState(EFactoryGameState::Paused, Reason);
}

void UFactoryGameFlow::RequestResume(const FString& Reason)
{
	if (State != EFactoryGameState::Paused)
	{
		return;
	}
	SetState(EFactoryGameState::Playing, Reason);
}

void UFactoryGameFlow::RequestGameOver(const FString& Reason)
{
	if (State != EFactoryGameState::Playing)
	{
		return;
	}
	bGameOverAutoLoadAttempted = false;
	bGameOverLoadFailed = false;
	LastError.Reset();
	SetState(EFactoryGameState::GameOver, Reason);
}

bool UFactoryGameFlow::RequestLoadSlot(const FString& SlotId, const FString& Reason,
                                       FString* OutMessage)
{
	USimSubsystem* Sim = GetSim();
	if (Sim == nullptr)
	{
		const FString Text = TEXT("读取失败：模拟子系统不可用");
		LastError = Text;
		if (OutMessage != nullptr)
		{
			*OutMessage = Text;
		}
		return false;
	}

	const EFactoryGameState PreviousState = State;
	const FString Detail = FString::Printf(TEXT("%s slot=%s"), *Reason, *SlotId);
	SetState(EFactoryGameState::Loading, Detail);
	Sim->SetSimTickPaused(true);

	const bool bOk = Sim->LoadGameFromSlot(SlotId);
	const std::uint64_t TickNow = Sim->GetRuntime().GetWorld().Tick();

	if (bOk)
	{
		Sim->SetSimTickPaused(false);
		bSessionActive = true;
		bGameOverAutoLoadAttempted = false;
		bGameOverLoadFailed = false;
		LastAutoSaveTick = TickNow;
		GameTimeSeconds = 0.0;
		LastAutoSaveGameTime = 0.0;
		LastError.Reset();
		SetState(EFactoryGameState::Playing, FString::Printf(TEXT("%s loaded tick=%llu"), *Detail,
		                                                     static_cast<unsigned long long>(TickNow)));
		const FString Text = FString::Printf(TEXT("已读取 %s（tick %llu）"),
		                                     *FactorySaveSlots::DisplayName(SlotId),
		                                     static_cast<unsigned long long>(TickNow));
		if (OutMessage != nullptr)
		{
			*OutMessage = Text;
		}
		ShowToast(Text, 5.0f);
		return true;
	}

	// 读档失败：不崩、不回默认值；回到进入 Loading 前的状态并显示原因。
	Sim->SetSimTickPaused(false);
	LastError = FString::Printf(TEXT("无法读取存档：%s 不可用（文件缺失或损坏）"),
	                            *FactorySaveSlots::DisplayName(SlotId));
	UE_LOG(LogWorldFlow, Error, TEXT("[S14][FLOW] load failed: slot=%s prev=%s crash=0"),
	       *SlotId, *StateName(PreviousState));
	if (PreviousState == EFactoryGameState::GameOver)
	{
		bGameOverLoadFailed = true;
		SetState(EFactoryGameState::GameOver, TEXT("auto load failed"));
		SetCameraFade(1.0f, 0.45f, 0.25f, true);
		ShowToast(TEXT("无法读取自动存档（Auto 槽缺失或损坏）· 返回主菜单"), 12.0f);
	}
	else
	{
		SetState(PreviousState, TEXT("load failed, stay"));
		ShowToast(LastError, 8.0f);
	}
	if (OutMessage != nullptr)
	{
		*OutMessage = LastError;
	}
	return false;
}

void UFactoryGameFlow::RequestQuit(const FString& Reason)
{
	SaveOnExit(TEXT("quit request"));
	UE_LOG(LogWorldFlow, Display, TEXT("[S14][FLOW] quit: reason=%s"), *Reason);
	if (AFactoryPlayerController* PC = GetPC())
	{
		UKismetSystemLibrary::QuitGame(GetWorld(), PC, EQuitPreference::Quit, false);
	}
	else
	{
		FPlatformMisc::RequestExit(false, TEXT("world.flow.quit"));
	}
}

void UFactoryGameFlow::SaveOnExit(const TCHAR* Reason)
{
	if (bExitSaveDone)
	{
		return;
	}
	bExitSaveDone = true;

	if (!bAutoSaveEnabled)
	{
		UE_LOG(LogWorldFlow, Display, TEXT("[S14][AUTOSAVE] exit save skipped (%s, -perf)"), Reason);
		return;
	}
	if (State == EFactoryGameState::Boot || State == EFactoryGameState::MainMenu)
	{
		UE_LOG(LogWorldFlow, Display, TEXT("[S14][AUTOSAVE] exit save skipped (%s, state=%s)"), Reason,
		       *GetStateName());
		return;
	}
	USimSubsystem* Sim = GetSim();
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogWorldFlow, Warning, TEXT("[S14][AUTOSAVE] exit save skipped (%s, runtime not ready)"),
		       Reason);
		return;
	}
	if (Sim->IsPlayerDead())
	{
		// 关键：死亡状态绝不能覆盖 Auto，否则下次开局/读档会读到死档。
		UE_LOG(LogWorldFlow, Warning,
		       TEXT("[S14][AUTOSAVE] exit save skipped (%s, player is dead - keep Auto readable)"),
		       Reason);
		return;
	}

	Sim->FlushBackgroundSave();
	const bool bOk = Sim->SaveGameToSlot(TEXT("Auto"));
	const std::uint64_t TickNow = Sim->GetRuntime().GetWorld().Tick();
	if (bOk)
	{
		++AutoSaveCount;
	}
	else
	{
		++AutoSaveFailCount;
	}
	UE_LOG(LogWorldFlow, Display,
	       TEXT("[S14][AUTOSAVE] exit save: reason=%s ok=%d tick=%llu path=%s"),
	       Reason, bOk ? 1 : 0, static_cast<unsigned long long>(TickNow),
	       *FactorySaveSlots::SlotPath(TEXT("Auto")));
}

void UFactoryGameFlow::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	StateElapsedSeconds += DeltaTime;

	if (State == EFactoryGameState::Boot)
	{
		if (bBootPending)
		{
			ApplyBoot();
		}
		return;
	}

	if (State == EFactoryGameState::Playing)
	{
		TickPlaying();
	}
	else if (State == EFactoryGameState::GameOver)
	{
		TickGameOver();
	}
}

void UFactoryGameFlow::TickPlaying()
{
	USimSubsystem* Sim = GetSim();
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}

	// 死亡：由模拟层置一次事件；也兜底检查 IsDead（读档/测试直接扣血时事件可能已消费）。
	if (Sim->IsPlayerDead() || Sim->ConsumePlayerDeathEvent())
	{
		RequestGameOver(Sim->IsPlayerDead() ? TEXT("survival health=0") : TEXT("death event"));
		return;
	}

	// S14：自动存档计时用「Playing 状态累积的游戏内时间」。
	// Flow 在暂停时根本不 Tick（UTickableWorldSubsystem 默认不在暂停时走），
	// 因此暂停/GameOver/Loading 天然不计时，符合 game/16 §3。
	GameTimeSeconds += GetWorld() != nullptr ? GetWorld()->GetDeltaSeconds() : 0.0;

	if (!bAutoSaveEnabled || Sim->IsBackgroundSaveInFlight())
	{
		return;
	}
	if (GameTimeSeconds - LastAutoSaveGameTime < static_cast<double>(AutoSaveIntervalSeconds))
	{
		return;
	}

	FString Message;
	if (Sim->RequestBackgroundAutoSave(Message))
	{
		++AutoSaveCount;
		LastAutoSaveGameTime = GameTimeSeconds;
		LastAutoSaveTick = Sim->GetRuntime().GetWorld().Tick();
		UE_LOG(LogWorldFlow, Display,
		       TEXT("[S14][AUTOSAVE] scheduled: interval=%.0f s gameTime=%.1fs tick=%llu %s"),
		       AutoSaveIntervalSeconds, GameTimeSeconds,
		       static_cast<unsigned long long>(LastAutoSaveTick), *Message);
		ShowToast(FString::Printf(TEXT("自动存档 %s"), *Message), 3.0f);
	}
	else
	{
		++AutoSaveFailCount;
		UE_LOG(LogWorldFlow, Warning, TEXT("[S14][AUTOSAVE] schedule failed: %s"), *Message);
	}
}

void UFactoryGameFlow::TickGameOver()
{
	if (bGameOverLoadFailed || bGameOverAutoLoadAttempted)
	{
		return;
	}
	if (StateElapsedSeconds < GameOverBlackSeconds)
	{
		return;
	}
	TryAutoLoadAfterDeath();
}

void UFactoryGameFlow::TryAutoLoadAfterDeath()
{
	bGameOverAutoLoadAttempted = true;
	++GameOverLoadAttempts;

	USimSubsystem* Sim = GetSim();
	if (Sim == nullptr)
	{
		bGameOverLoadFailed = true;
		LastError = TEXT("无法读取存档：模拟子系统不可用");
		ShowToast(LastError, 12.0f);
		return;
	}

	// 先扫槽：缺失/坏文件直接提示，不把坏档送进 SaveReader（扫描本身只读）。
	const FFactorySaveSlotInfo Info = FactorySaveSlots::ScanSlot(TEXT("Auto"));
	UE_LOG(LogWorldFlow, Display,
	       TEXT("[S14][FLOW] gameover auto load: slot=Auto exists=%d available=%d reason=%s tick=%llu"),
	       Info.bExists ? 1 : 0, Info.bAvailable ? 1 : 0, *Info.UnavailableReason,
	       static_cast<unsigned long long>(Info.Tick));
	if (!Info.bAvailable)
	{
		bGameOverLoadFailed = true;
		LastError = FString::Printf(TEXT("无法读取自动存档（Auto 槽%s）"),
		                            Info.bExists ? TEXT("损坏") : TEXT("不存在"));
		SetCameraFade(1.0f, 0.45f, 0.25f, true);
		ShowToast(FString::Printf(TEXT("%s · 返回主菜单"), *LastError), 12.0f);
		UE_LOG(LogWorldFlow, Error,
		       TEXT("[S14][FLOW] gameover auto load failed: reason=%s crash=0 state stays GameOver"),
		       *LastError);
		return;
	}

	FString Message;
	if (RequestLoadSlot(TEXT("Auto"), TEXT("gameover auto load"), &Message))
	{
		ShowToast(FString::Printf(TEXT("%s · 已回到最近自动存档"), *Message), 6.0f);
	}
	else
	{
		bGameOverLoadFailed = true;
		UE_LOG(LogWorldFlow, Error,
		       TEXT("[S14][FLOW] gameover auto load failed: %s · crash=0 state stays GameOver"),
		       *Message);
	}
}

void UFactoryGameFlow::SetPlayerInputBlocked(bool bBlocked) const
{
	AFactoryPlayerController* PC = GetPC();
	if (PC == nullptr)
	{
		return;
	}
	PC->SetIgnoreMoveInput(bBlocked);
	PC->SetIgnoreLookInput(bBlocked);
	if (APawn* Pawn = PC->GetPawn())
	{
		if (bBlocked)
		{
			Pawn->DisableInput(PC);
		}
		else
		{
			Pawn->EnableInput(PC);
		}
	}
}

void UFactoryGameFlow::ShowToast(const FString& Text, float Seconds) const
{
	if (AFactoryPlayerController* PC = GetPC())
	{
		if (UFactoryHUDWidget* HUD = PC->GetHudWidget())
		{
			HUD->ShowToast(Text, Seconds);
		}
	}
}

void UFactoryGameFlow::SetCameraFade(float From, float To, float Duration, bool bHold) const
{
	if (AFactoryPlayerController* PC = GetPC())
	{
		if (PC->PlayerCameraManager != nullptr)
		{
			PC->PlayerCameraManager->StartCameraFade(From, To, Duration, FLinearColor::Black, false,
			                                         bHold);
		}
	}
}
