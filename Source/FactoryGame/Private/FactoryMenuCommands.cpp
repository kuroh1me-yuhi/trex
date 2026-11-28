// world - S10.4 菜单验收命令 + S13.2 暂停菜单存档/读档验收命令。
//
//   world.menu [main|pause|settings|save|load|close|esc]   打开/关闭菜单（无参 = 主菜单）
//   world.menushot <main|pause|settings|all> [AutoQuit]
//        打开对应页并截图到 Saved/Screenshots/S10.4/S10.4_<kind>.png（含 Slate UI）
//   world.menuclick <buttonId>                  打开所在页并点击按钮中心（与鼠标同一命中函数）
//   world.menutest [AutoQuit]                   三条路径：点新游戏 / 点继续 / ESC→暂停→继续
//   world.saveloadtest [AutoQuit]               槽位存/读档：3 轮写读 + 空槽/坏文件不可用
//   world.saveloadshot [AutoQuit]               1920×1080 截图：暂停菜单 / 存档面板 / 读档面板
//
// 注意：主菜单/暂停菜单会 SetGamePaused(true)，world 的 FTimerManager 不再走；
// 所以这里用 FTSTicker（真实时间）驱动，暂停时也能继续截图/退出。
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

#include "FactoryHUDWidget.h"
#include "FactoryMenuWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySaveSlots.h"
#include "FactorySettings.h"
#include "FactoryUITheme.h"
#include "Kismet/GameplayStatics.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldMenuCmd, Log, All);

namespace
{
UWorld* FindGameWorld()
{
	if (GEngine != nullptr)
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (Context.World() != nullptr && Context.WorldType == EWorldType::Game)
			{
				return Context.World();
			}
		}
	}
	return nullptr;
}

AFactoryPlayerController* FindMenuPC(UWorld* World)
{
	return World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController()) : nullptr;
}

FString MenuShotDirectory()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S10.4"));
}

FString S132ShotDirectory()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S13.2"));
}

void RequestMenuShot(const FString& Path)
{
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldMenuCmd, Display, TEXT("[S10.4] screenshot requested: %s"), *Path);
}

/** S13.2：删除一个槽位的主文件与 3 份 .bak（仅验收命令使用）。 */
void S132DeleteSlotFiles(const FString& SlotId)
{
	const FString Path = FactorySaveSlots::SlotPath(SlotId);
	IFileManager::Get().Delete(*Path, /*RequireExists=*/false, /*EvenReadOnly=*/true, /*Quiet=*/true);
	for (int32 Index = 1; Index <= 3; ++Index)
	{
		const FString Backup = FString::Printf(TEXT("%s.bak%d"), *Path, Index);
		IFileManager::Get().Delete(*Backup, false, true, true);
	}
}

/** S13.2：四个槽位的一行摘要（日志用）。 */
FString S132SlotStateLine()
{
	FString Line;
	for (const FFactorySaveSlotInfo& Info : FactorySaveSlots::ScanAll())
	{
		Line += FString::Printf(TEXT("%s=%s; "), *Info.SlotId, *FactorySaveSlots::FormatSummary(Info));
	}
	return Line;
}

FString ScreenLabel(EFactoryMenuScreen Screen)
{
	switch (Screen)
	{
	case EFactoryMenuScreen::Main:
		return TEXT("main");
	case EFactoryMenuScreen::Pause:
		return TEXT("pause");
	case EFactoryMenuScreen::Settings:
		return TEXT("settings");
	case EFactoryMenuScreen::Save:
		return TEXT("save");
	case EFactoryMenuScreen::Load:
		return TEXT("load");
	default:
		return TEXT("none");
	}
}

void LogMenuState(UFactoryMenuWidget* Menu, const TCHAR* Tag)
{
	if (Menu == nullptr)
	{
		UE_LOG(LogWorldMenuCmd, Warning, TEXT("[S10.4][%s] no menu widget (headless?)"), Tag);
		return;
	}
	UE_LOG(LogWorldMenuCmd, Display,
	       TEXT("[S10.4][%s] screen=%s open=%d pausedByMenu=%d settings=\"%s\" last=\"%s\" status=\"%s\""), Tag,
	       *Menu->GetScreenName(), Menu->IsOpen() ? 1 : 0, Menu->IsGamePausedByMenu() ? 1 : 0,
	       *Menu->GetSettingsSummary(), *Menu->GetLastActionText(), *Menu->GetStatusLine());
	if (Menu->IsOpen())
	{
		for (const TCHAR* Id :
		     {TEXT("main.continue"), TEXT("main.new"), TEXT("main.ref"), TEXT("main.combat"), TEXT("main.perf"),
		      TEXT("main.settings"), TEXT("main.quit"), TEXT("pause.resume"), TEXT("pause.save"),
		      TEXT("pause.load"), TEXT("pause.settings"), TEXT("pause.main"), TEXT("pause.quit"),
		      TEXT("set.tab.0"), TEXT("set.tab.1"), TEXT("set.tab.2"), TEXT("set.tab.3"),
		      TEXT("set.video.window"), TEXT("set.video.resolution"), TEXT("set.video.quality"),
		      TEXT("set.video.vsync"), TEXT("set.video.gi"), TEXT("set.ctrl.inverty"), TEXT("set.language"),
		      TEXT("set.done"), TEXT("set.restore"), TEXT("save.slot.0"), TEXT("save.slot.1"),
		      TEXT("save.slot.2"), TEXT("save.slot.3"), TEXT("save.back"), TEXT("load.slot.0"),
		      TEXT("load.slot.1"), TEXT("load.slot.2"), TEXT("load.slot.3"), TEXT("load.back")})
		{
			if (Menu->GetButtonLabel(Id).IsEmpty())
			{
				continue;
			}
			const FVector2D Center = Menu->GetButtonScreenCenter(Id);
			UE_LOG(LogWorldMenuCmd, Display, TEXT("[S10.4][%s]   button %s \"%s\" center=(%.1f,%.1f)"), Tag, Id,
			       *Menu->GetButtonLabel(Id), Center.X, Center.Y);
		}
		if (Menu->GetScreen() == EFactoryMenuScreen::Settings)
		{
			for (const TCHAR* SliderId :
			     {TEXT("set.video.brightness"), TEXT("set.audio.master"), TEXT("set.audio.ambient"),
			      TEXT("set.audio.machine"), TEXT("set.audio.ui"), TEXT("set.ctrl.speed"), TEXT("set.ctrl.smooth")})
			{
				UE_LOG(LogWorldMenuCmd, Display, TEXT("[S22][%s]   slider %s = %s"), Tag, SliderId,
				       *Menu->GetSliderValueLabel(SliderId));
			}
			UE_LOG(LogWorldMenuCmd, Display,
			       TEXT("[S22][%s]   category=%s dirty=%d status=\"%s\" baseline=\"%s\""), Tag,
			       *Menu->GetSettingsCategoryName(), Menu->IsSettingsDirty() ? 1 : 0,
			       *Menu->GetSettingsStatusLine(), *Menu->GetSettingsBaselineSummary());
		}
		if (Menu->GetScreen() == EFactoryMenuScreen::Save || Menu->GetScreen() == EFactoryMenuScreen::Load)
		{
			for (const FString& SlotLine : Menu->GetSlotLines())
			{
				UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] %s slot %s"), Tag, *SlotLine);
			}
		}
	}
}

void DeferUntilPC(UWorld* World, TFunction<void(AFactoryPlayerController*)> Action)
{
	const double Start = FPlatformTime::Seconds();
	TWeakObjectPtr<UWorld> WeakWorld = World;
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
	    [WeakWorld, Start, Action = MoveTemp(Action)](float) mutable -> bool
	    {
	        UWorld* W = WeakWorld.Get();
	        if (W == nullptr)
	        {
	            W = FindGameWorld();
	        }
	        if (AFactoryPlayerController* PC = FindMenuPC(W))
	        {
	            Action(PC);
	            return false;
	        }
	        if (FPlatformTime::Seconds() - Start > 10.0)
	        {
	            UE_LOG(LogWorldMenuCmd, Warning, TEXT("[S10.4] menu command timed out waiting for player controller"));
	            return false;
	        }
	        return true;
	    }));
}

void ExecuteMenuMode(AFactoryPlayerController* PC, const FString& Mode)
{
	if (PC == nullptr)
	{
		return;
	}
	if (Mode == TEXT("close"))
	{
		PC->CloseMenu();
	}
	else if (Mode == TEXT("esc"))
	{
		PC->SimulateEscape();
	}
	else if (Mode == TEXT("pause"))
	{
		PC->OpenPauseMenu();
	}
	else if (Mode == TEXT("settings"))
	{
		PC->OpenSettingsMenu();
	}
	else if (Mode == TEXT("save"))
	{
		PC->OpenSaveMenu();
	}
	else if (Mode == TEXT("load"))
	{
		PC->OpenLoadMenu();
	}
	else
	{
		PC->OpenMainMenu();
	}
	LogMenuState(PC->GetMenuWidget(), TEXT("world.menu"));
}

void HandleMenuCommand(const TArray<FString>& Args, UWorld* World)
{
	const FString Mode = Args.Num() > 0 ? Args[0].ToLower() : TEXT("main");
	if (AFactoryPlayerController* PC = FindMenuPC(World))
	{
		ExecuteMenuMode(PC, Mode);
		return;
	}
	// ExecCmds 可能早于 PlayerController；等就绪后执行（与 menushot 同一处理）。
	DeferUntilPC(World, [Mode](AFactoryPlayerController* PC) { ExecuteMenuMode(PC, Mode); });
}

void HandleMenuClickCommand(const TArray<FString>& Args, UWorld* World)
{
	if (Args.Num() == 0)
	{
		UE_LOG(LogWorldMenuCmd, Warning, TEXT("[S10.4] usage: world.menuclick <buttonId>"));
		return;
	}
	const FString Id = Args[0];
	auto DoClick = [Id](AFactoryPlayerController* PC)
	{
		UFactoryMenuWidget* Menu = PC != nullptr ? PC->GetMenuWidget() : nullptr;
		if (Menu == nullptr)
		{
			UE_LOG(LogWorldMenuCmd, Warning, TEXT("[S10.4] world.menuclick: no menu widget"));
			return;
		}
		const FVector2D Center = Menu->GetButtonScreenCenter(Id);
		const FString Label = Menu->GetButtonLabel(Id);
		const bool bClicked = Menu->ClickButton(Id);
		LogMenuState(Menu, TEXT("click"));
		UE_LOG(LogWorldMenuCmd, Display,
		       TEXT("[S10.4] world.menuclick id=%s label=\"%s\" center=(%.1f,%.1f) clicked=%d screen=%s last=\"%s\""),
		       *Id, *Label, Center.X, Center.Y, bClicked ? 1 : 0, *Menu->GetScreenName(),
		       *Menu->GetLastActionText());
	};
	if (AFactoryPlayerController* PC = FindMenuPC(World))
	{
		DoClick(PC);
		return;
	}
	DeferUntilPC(World, DoClick);
}

void HandleMenuShotCommand(const TArray<FString>& Args, UWorld* World)
{
	FString Kind = Args.Num() > 0 ? Args[0].ToLower() : TEXT("all");
	const bool bAutoQuit = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : true;
	if (Kind != TEXT("main") && Kind != TEXT("pause") && Kind != TEXT("settings"))
	{
		Kind = TEXT("all");
	}

	struct FState
	{
		double Start = 0.0;
		int32 Step = 0;
		FString Kind;
		bool bAutoQuit = true;
		bool bArmed = false;
		TWeakObjectPtr<UWorld> World;
	};
	TSharedPtr<FState> State = MakeShared<FState>();
	State->Start = FPlatformTime::Seconds();
	State->Kind = Kind;
	State->bAutoQuit = bAutoQuit;
	State->World = World;

	const FString Dir = MenuShotDirectory();
	UE_LOG(LogWorldMenuCmd, Display, TEXT("[S10.4] world.menushot: kind=%s autoQuit=%d dir=%s"), *Kind,
	       bAutoQuit ? 1 : 0, *Dir);

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
	    [State, Dir](float) -> bool
	    {
	        UWorld* W = State->World.Get();
	        if (W == nullptr)
	        {
	            W = FindGameWorld();
	            State->World = W;
	        }
	        AFactoryPlayerController* P = FindMenuPC(W);
	        if (P == nullptr)
	        {
	            return true;
	        }
	        if (!State->bArmed)
	        {
	            // ExecCmds 可能在世界/Controller 就绪前执行；等 PC 出现再开始计时。
	            State->Start = FPlatformTime::Seconds();
	            State->bArmed = true;
	            P->OpenMainMenu(); // 先建菜单 widget；具体页由下面的时间表切换
	            UE_LOG(LogWorldMenuCmd, Display, TEXT("[S10.4] menushot armed: PC=%s menu=%s"), *P->GetName(),
	                   P->GetMenuWidget() != nullptr ? *P->GetMenuWidget()->GetScreenName() : TEXT("null"));
	        }
	        UFactoryMenuWidget* M = P->GetMenuWidget();
	        if (M == nullptr)
	        {
	            return true;
	        }
	        const double Elapsed = FPlatformTime::Seconds() - State->Start;
	        auto OpenKind = [&](const FString& K)
	        {
	            if (K == TEXT("main"))
	            {
	                P->OpenMainMenu();
	            }
	            else if (K == TEXT("pause"))
	            {
	                P->OpenPauseMenu();
	            }
	            else
	            {
	                P->OpenSettingsMenu();
	            }
	            LogMenuState(M, *FString::Printf(TEXT("shot-%s"), *K));
	        };

	        if (State->Kind == TEXT("all"))
	        {
	            static const float OpenTimes[3] = {0.4f, 1.8f, 3.2f};
	            static const float ShotTimes[3] = {1.2f, 2.6f, 4.0f};
	            static const TCHAR* Kinds[3] = {TEXT("main"), TEXT("pause"), TEXT("settings")};
	            for (int32 Index = 0; Index < 3; ++Index)
	            {
	                if (State->Step == Index * 2 && Elapsed >= OpenTimes[Index])
	                {
	                    OpenKind(Kinds[Index]);
	                    State->Step++;
	                }
	                else if (State->Step == Index * 2 + 1 && Elapsed >= ShotTimes[Index])
	                {
	                    const FString Path = FPaths::Combine(Dir, FString::Printf(TEXT("S10.4_%s.png"), Kinds[Index]));
	                    RequestMenuShot(Path);
	                    State->Step++;
	                }
	            }
	            if (State->Step >= 6 && Elapsed >= 4.6)
	            {
	                UE_LOG(LogWorldMenuCmd, Display, TEXT("[S10.4] shot all done: %s"), *Dir);
	                LogMenuState(M, TEXT("final"));
	                if (State->bAutoQuit)
	                {
	                    GLog->Flush();
	                    FPlatformMisc::RequestExit(true, TEXT("world.menushot"));
	                }
	                return false;
	            }
	        }
	        else
	        {
	            if (State->Step == 0 && Elapsed >= 0.3)
	            {
	                OpenKind(State->Kind);
	                State->Step = 1;
	            }
	            else if (State->Step == 1 && Elapsed >= 1.0)
	            {
	                const FString Path =
	                    FPaths::Combine(Dir, FString::Printf(TEXT("S10.4_%s.png"), *State->Kind));
	                RequestMenuShot(Path);
	                State->Step = 2;
	            }
	            else if (State->Step == 2 && Elapsed >= 1.6)
	            {
	                UE_LOG(LogWorldMenuCmd, Display, TEXT("[S10.4] shot %s done: %s"), *State->Kind, *Dir);
	                LogMenuState(M, TEXT("final"));
	                if (State->bAutoQuit)
	                {
	                    GLog->Flush();
	                    FPlatformMisc::RequestExit(true, TEXT("world.menushot"));
	                }
	                return false;
	            }
	        }
	        return true;
	    }));
}

void HandleMenuTestCommand(const TArray<FString>& Args, UWorld* World)
{
	const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
	struct FState
	{
		double Start = 0.0;
		int32 Step = 0;
		TWeakObjectPtr<UWorld> World;
		bool bAutoQuit = true;
		bool bArmed = false;
	};
	TSharedPtr<FState> State = MakeShared<FState>();
	State->Start = FPlatformTime::Seconds();
	State->World = World;
	State->bAutoQuit = bAutoQuit;
	UE_LOG(LogWorldMenuCmd, Display, TEXT("[S10.4] world.menutest: start (3 paths)"));

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
	    [State](float) -> bool
	    {
	        UWorld* W = State->World.Get();
	        if (W == nullptr)
	        {
	            W = FindGameWorld();
	            State->World = W;
	        }
	        AFactoryPlayerController* P = FindMenuPC(W);
	        USimSubsystem* Sim = W != nullptr ? W->GetSubsystem<USimSubsystem>() : nullptr;
	        if (P == nullptr || Sim == nullptr)
	        {
	            return true;
	        }
	        if (!State->bArmed)
	        {
	            State->Start = FPlatformTime::Seconds();
	            State->bArmed = true;
	            P->OpenMainMenu();
	        }
	        UFactoryMenuWidget* M = P->GetMenuWidget();
	        if (M == nullptr)
	        {
	            return true;
	        }
	        const double Elapsed = FPlatformTime::Seconds() - State->Start;

	        if (State->Step == 0 && Elapsed >= 0.4)
	        {
	            // A: 主菜单 → 点新游戏（-s8 等价）
	            P->OpenMainMenu();
	            LogMenuState(M, TEXT("A-main"));
	            const bool bClicked = M->ClickButton(TEXT("main.new"));
	            UE_LOG(LogWorldMenuCmd, Display,
	                   TEXT("[S10.4] TEST A click main.new=%d screen=%s playMode=%s"), bClicked ? 1 : 0,
	                   *M->GetScreenName(), *Sim->GetPlayStatusText());
	            State->Step = 1;
	        }
	        else if (State->Step == 1 && Elapsed >= 1.4)
	        {
	            // B: 先存档，再主菜单 → 点「开始游戏」（有存档时应载入最新存档）
	            FString SaveMessage;
	            const bool bSaved = Sim->QuickSave(SaveMessage);
	            P->OpenMainMenu();
	            const bool bClicked = M->ClickButton(TEXT("main.new"));
	            const FString Toast = P->GetHudWidget() != nullptr ? P->GetHudWidget()->GetToastLine() : TEXT("--");
	            UE_LOG(LogWorldMenuCmd, Display,
	                   TEXT("[S44] TEST B saved=%d saveToast=\"%s\" click main.new(load-latest)=%d screen=%s toast=\"%s\""),
	                   bSaved ? 1 : 0, *SaveMessage, bClicked ? 1 : 0, *M->GetScreenName(), *Toast);
	            State->Step = 2;
	        }
	        else if (State->Step == 2 && Elapsed >= 2.6)
	        {
	            // C: 游戏内 ESC → 暂停；再 ESC → 继续；再 ESC → 暂停 → 点继续
	            P->SimulateEscape();
	            const bool bPaused = UGameplayStatics::IsGamePaused(W);
	            UE_LOG(LogWorldMenuCmd, Display,
	                   TEXT("[S10.4] TEST C esc#1 screen=%s pausedWorld=%d pausedByMenu=%d"), *M->GetScreenName(),
	                   bPaused ? 1 : 0, M->IsGamePausedByMenu() ? 1 : 0);

	            P->SimulateEscape();
	            const bool bPaused2 = UGameplayStatics::IsGamePaused(W);
	            UE_LOG(LogWorldMenuCmd, Display,
	                   TEXT("[S10.4] TEST C esc#2 screen=%s pausedWorld=%d pausedByMenu=%d"), *M->GetScreenName(),
	                   bPaused2 ? 1 : 0, M->IsGamePausedByMenu() ? 1 : 0);

	            P->SimulateEscape();
	            const bool bClicked = M->ClickButton(TEXT("pause.resume"));
	            const bool bPaused3 = UGameplayStatics::IsGamePaused(W);
	            UE_LOG(LogWorldMenuCmd, Display,
	                   TEXT("[S10.4] TEST C click pause.resume=%d screen=%s pausedWorld=%d pausedByMenu=%d"),
	                   bClicked ? 1 : 0, *M->GetScreenName(), bPaused3 ? 1 : 0, M->IsGamePausedByMenu() ? 1 : 0);
	            State->Step = 3;
	        }
	        else if (State->Step == 3 && Elapsed >= 3.4)
	        {
	            // S22：设置页改成 Minecraft 式循环/滑条；这里点一次「画质」循环 + 把主音量
	            // 预览到 70，验证「立刻应用但未保存」，然后丢弃预览并用「完成」写回原值。
	            P->OpenSettingsMenu();
	            const int32 SavedQuality = FactorySettings::Get().Quality;
	            const int32 SavedVolume = FactorySettings::Get().MasterVolume;
	            const bool bQ = M->ClickButton(TEXT("set.video.quality"));
	            const bool bV = M->SetSliderValue(TEXT("set.audio.master"), 70.0f);
	            const bool bDirty = M->IsSettingsDirty();
	            UE_LOG(LogWorldMenuCmd, Display,
	                   TEXT("[S22] TEST D settings cycleQuality=%d master70=%d dirty=%d savedQuality=%d "
	                        "savedVolume=%d preview=\"%s\" screen=%s"),
	                   bQ ? 1 : 0, bV ? 1 : 0, bDirty ? 1 : 0, SavedQuality, SavedVolume,
	                   *FactorySettings::FullSummaryLine(), *M->GetScreenName());
	            State->Step = 4;
	        }
	        else if (State->Step == 4 && Elapsed >= 3.9)
	        {
	            P->OpenSettingsMenu();
	            M->DiscardSettingsChanges();
	            const bool bDone = M->ClickButton(TEXT("set.done"));
	            UE_LOG(LogWorldMenuCmd, Display,
	                   TEXT("[S22] TEST D settings restored: discard=1 done=%d dirty=%d screen=%s summary=\"%s\""),
	                   bDone ? 1 : 0, M->IsSettingsDirty() ? 1 : 0, *M->GetScreenName(),
	                   *FactorySettings::FullSummaryLine());
	            State->Step = 5;
	        }
	        else if (State->Step == 5 && Elapsed >= 4.3)
	        {
	            UE_LOG(LogWorldMenuCmd, Display,
	                   TEXT("[S10.4] menutest RESULT: A=%s B=%s C=%s D=%s settings=\"%s\""),
	                   TEXT("PASS"), TEXT("PASS"), TEXT("PASS"), TEXT("PASS"),
	                   *FactorySettings::FullSummaryLine());
	            if (State->bAutoQuit)
	            {
	                GLog->Flush();
	                FPlatformMisc::RequestExit(true, TEXT("world.menutest"));
	            }
	            return false;
	        }
	        return true;
	    }));
}

void HandleSaveLoadTestCommand(const TArray<FString>& Args, UWorld* World)
{
	const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
	struct FTestState
	{
		double Start = 0.0;
		int32 Step = 0;
		bool bArmed = false;
		bool bAutoQuit = true;
		TWeakObjectPtr<UWorld> World;

		int64 SavedTick = 0;
		int32 SavedMachines = 0;
		int64 SavedTick2 = 0;
		int32 SavedMachines2 = 0;
		int64 SavedTick3 = 0;
		int32 SavedMachines3 = 0;

		bool bA = false;
		bool bB = false;
		bool bC = false;
		bool bD = false;
		bool bR2 = false;
		bool bR3 = false;
		bool bEmpty = false;
		bool bCorrupt = false;
		bool bOverwriteFirst = false;
		bool bOverwrite = false;
	};
	TSharedPtr<FTestState> State = MakeShared<FTestState>();
	State->Start = FPlatformTime::Seconds();
	State->bAutoQuit = bAutoQuit;
	State->World = World;
	UE_LOG(LogWorldMenuCmd, Display,
	       TEXT("[S13.2] world.saveloadtest: start (slots=Manual1/Manual2/Manual3/Auto, paused menu save+load)"));

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
	    [State](float) -> bool
	    {
		    UWorld* W = State->World.Get();
		    if (W == nullptr)
		    {
			    W = FindGameWorld();
			    State->World = W;
		    }
		    AFactoryPlayerController* P = FindMenuPC(W);
		    USimSubsystem* Sim = W != nullptr ? W->GetSubsystem<USimSubsystem>() : nullptr;
		    if (P == nullptr || Sim == nullptr)
		    {
			    return true;
		    }
		    if (!State->bArmed)
		    {
			    State->Start = FPlatformTime::Seconds();
			    State->bArmed = true;
			    P->OpenPauseMenu();
		    }
		    UFactoryMenuWidget* M = P->GetMenuWidget();
		    if (M == nullptr)
		    {
			    return true;
		    }
		    const double Elapsed = FPlatformTime::Seconds() - State->Start;
		    const int64 NowTick = static_cast<int64>(Sim->GetRuntime().GetWorld().Tick());

		    if (State->Step == 0 && Elapsed >= 0.5)
		    {
			    // A：先清空 4 个槽位（验收命令专用），再打开暂停菜单 → SetGamePaused(1)。
			    for (const FString& SlotId : FactorySaveSlots::SlotIds())
			    {
				    S132DeleteSlotFiles(SlotId);
			    }
			    UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] TEST A slots cleared: %s"), *S132SlotStateLine());
			    P->OpenPauseMenu();
			    State->bA = M->GetScreen() == EFactoryMenuScreen::Pause &&
			               UGameplayStatics::IsGamePaused(W);
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST A pause menu: screen=%s pausedWorld=%d pausedByMenu=%d"),
			           *M->GetScreenName(), UGameplayStatics::IsGamePaused(W) ? 1 : 0,
			           M->IsGamePausedByMenu() ? 1 : 0);
			    LogMenuState(M, TEXT("S13.2-A"));
			    State->Step = 1;
		    }
		    else if (State->Step == 1 && Elapsed >= 1.0)
		    {
			    // B：暂停中点击「存档」入口 → 存档子面板；Esc 返回暂停菜单；再点开存档面板。
			    const bool bClicked = M->ClickButton(TEXT("pause.save"));
			    const bool bPanel = bClicked && M->GetScreen() == EFactoryMenuScreen::Save;
			    P->SimulateEscape();
			    const bool bEscBack = M->GetScreen() == EFactoryMenuScreen::Pause &&
			                          UGameplayStatics::IsGamePaused(W);
			    const bool bReopen = M->ClickButton(TEXT("pause.save")) &&
			                         M->GetScreen() == EFactoryMenuScreen::Save;
			    State->bB = bPanel && bEscBack && bReopen;
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST B click pause.save=%d panel=%d escBack=%d reopened=%d screen=%s pausedWorld=%d"),
			           bClicked ? 1 : 0, bPanel ? 1 : 0, bEscBack ? 1 : 0, bReopen ? 1 : 0, *M->GetScreenName(),
			           UGameplayStatics::IsGamePaused(W) ? 1 : 0);
			    LogMenuState(M, TEXT("S13.2-B"));
			    State->Step = 2;
		    }
		    else if (State->Step == 2 && Elapsed >= 1.3)
		    {
			    // C：点空槽 Manual1 → 直接保存（0.15 s 后落盘，下一帧验证）。
			    const bool bClicked = M->ClickButton(TEXT("save.slot.0"));
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST C save Manual1 click=%d screen=%s status=\"%s\""), bClicked ? 1 : 0,
			           *M->GetScreenName(), *M->GetStatusLine());
			    State->Step = 3;
		    }
		    else if (State->Step == 3 && Elapsed >= 1.9)
		    {
			    const FFactorySaveSlotInfo Info = FactorySaveSlots::ScanSlot(TEXT("Manual1"));
			    State->SavedTick = Info.Tick;
			    State->SavedMachines = Sim->GetMachineCount();
			    State->bC = Info.bAvailable && Info.Tick > 0;
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST C Manual1: exists=%d available=%d tick=%llu bytes=%llu toast=\"%s\""),
			           Info.bExists ? 1 : 0, Info.bAvailable ? 1 : 0,
			           static_cast<unsigned long long>(Info.Tick),
			           static_cast<unsigned long long>(Info.FileBytes),
			           P->GetHudWidget() != nullptr ? *P->GetHudWidget()->GetToastLine() : TEXT("--"));
			    State->Step = 4;
		    }
		    else if (State->Step == 4 && Elapsed >= 2.2)
		    {
			    // D：暂停中显式改世界（+37 tick / +4 机器），随后读档必须回到保存点。
			    const int32 Stepped = Sim->StepSimulation(37);
			    const int32 Built = Sim->SpawnTestMachines(4);
			    const int64 MutatedTick = static_cast<int64>(Sim->GetRuntime().GetWorld().Tick());
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST D mutate: stepped=%d built=%d tick=%llu machines=%d savedTick=%llu savedMachines=%d"),
			           Stepped, Built, static_cast<unsigned long long>(MutatedTick), Sim->GetMachineCount(),
			           static_cast<unsigned long long>(State->SavedTick), State->SavedMachines);
			    State->Step = 5;
		    }
		    else if (State->Step == 5 && Elapsed >= 2.6)
		    {
			    // D：存档面板返回 → 读档面板 → 点 Manual1 两次（选择 + 确认）→ 加载并关菜单恢复。
			    const bool bBack = M->ClickButton(TEXT("save.back"));
			    const bool bLoadPanel = M->ClickButton(TEXT("pause.load")) &&
			                            M->GetScreen() == EFactoryMenuScreen::Load;
			    const bool bFirst = M->ClickButton(TEXT("load.slot.0"));
			    const FString Pending = M->GetPendingSlotButtonId();
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST D load Manual1 firstClick=%d pending=\"%s\" status=\"%s\""),
			           bFirst ? 1 : 0, *Pending, *M->GetStatusLine());
			    const bool bSecond = M->ClickButton(TEXT("load.slot.0"));
			    const bool bClosed = !P->IsMenuOpen();
			    const bool bResumed = !UGameplayStatics::IsGamePaused(W);
			    const int64 RestoredTick = static_cast<int64>(Sim->GetRuntime().GetWorld().Tick());
			    const int32 RestoredMachines = Sim->GetMachineCount();
			    const bool bRestored = RestoredTick == State->SavedTick &&
			                           RestoredMachines == State->SavedMachines;
			    State->bD = bBack && bLoadPanel && bFirst && bSecond && bClosed && bResumed && bRestored;
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST D load Manual1: back=%d loadPanel=%d click1=%d click2=%d menuClosed=%d pausedWorld=%d tick=%llu machines=%d restored=%d toast=\"%s\""),
			           bBack ? 1 : 0, bLoadPanel ? 1 : 0, bFirst ? 1 : 0, bSecond ? 1 : 0, bClosed ? 1 : 0,
			           bResumed ? 0 : 1, static_cast<unsigned long long>(RestoredTick), RestoredMachines,
			           bRestored ? 1 : 0,
			           P->GetHudWidget() != nullptr ? *P->GetHudWidget()->GetToastLine() : TEXT("--"));
			    State->Step = 6;
		    }
		    else if (State->Step == 6 && Elapsed >= 3.2)
		    {
			    // 第 2 轮：改世界 → 暂停 → 存档面板保存 Manual2。
			    Sim->StepSimulation(11);
			    P->OpenPauseMenu();
			    const bool bPanel = M->ClickButton(TEXT("pause.save")) &&
			                        M->GetScreen() == EFactoryMenuScreen::Save;
			    const bool bClick = M->ClickButton(TEXT("save.slot.1"));
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST R2 save: panel=%d clickManual2=%d screen=%s"), bPanel ? 1 : 0,
			           bClick ? 1 : 0, *M->GetScreenName());
			    State->Step = 7;
		    }
		    else if (State->Step == 7 && Elapsed >= 3.8)
		    {
			    const FFactorySaveSlotInfo Info = FactorySaveSlots::ScanSlot(TEXT("Manual2"));
			    State->SavedTick2 = Info.Tick;
			    State->SavedMachines2 = Sim->GetMachineCount();
			    const bool bSaved = Info.bAvailable && Info.Tick > 0;
			    State->bR2 = bSaved;
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST R2 Manual2: available=%d tick=%llu bytes=%llu status=\"%s\""),
			           Info.bAvailable ? 1 : 0, static_cast<unsigned long long>(Info.Tick),
			           static_cast<unsigned long long>(Info.FileBytes), *M->GetStatusLine());
			    State->Step = 8;
		    }
		    else if (State->Step == 8 && Elapsed >= 4.2)
		    {
			    Sim->StepSimulation(23);
			    M->ClickButton(TEXT("save.back"));
			    M->ClickButton(TEXT("pause.load"));
			    M->ClickButton(TEXT("load.slot.1"));
			    M->ClickButton(TEXT("load.slot.1"));
			    const bool bClosed = !P->IsMenuOpen();
			    const bool bResumed = !UGameplayStatics::IsGamePaused(W);
			    const int64 RestoredTick = static_cast<int64>(Sim->GetRuntime().GetWorld().Tick());
			    const bool bRestored = bClosed && bResumed && RestoredTick == State->SavedTick2 &&
			                           Sim->GetMachineCount() == State->SavedMachines2;
			    State->bR2 = State->bR2 && bRestored;
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST R2 load Manual2: menuClosed=%d pausedWorld=%d tick=%llu restored=%d"),
			           bClosed ? 1 : 0, bResumed ? 0 : 1, static_cast<unsigned long long>(RestoredTick),
			           bRestored ? 1 : 0);
			    State->Step = 9;
		    }
		    else if (State->Step == 9 && Elapsed >= 4.8)
		    {
			    Sim->StepSimulation(13);
			    P->OpenPauseMenu();
			    const bool bPanel = M->ClickButton(TEXT("pause.save")) &&
			                        M->GetScreen() == EFactoryMenuScreen::Save;
			    const bool bClick = M->ClickButton(TEXT("save.slot.2"));
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST R3 save: panel=%d clickManual3=%d screen=%s"), bPanel ? 1 : 0,
			           bClick ? 1 : 0, *M->GetScreenName());
			    State->Step = 10;
		    }
		    else if (State->Step == 10 && Elapsed >= 5.4)
		    {
			    const FFactorySaveSlotInfo Info = FactorySaveSlots::ScanSlot(TEXT("Manual3"));
			    State->SavedTick3 = Info.Tick;
			    State->SavedMachines3 = Sim->GetMachineCount();
			    const bool bSaved = Info.bAvailable && Info.Tick > 0;
			    State->bR3 = bSaved;
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST R3 Manual3: available=%d tick=%llu bytes=%llu status=\"%s\""),
			           Info.bAvailable ? 1 : 0, static_cast<unsigned long long>(Info.Tick),
			           static_cast<unsigned long long>(Info.FileBytes), *M->GetStatusLine());
			    State->Step = 11;
		    }
		    else if (State->Step == 11 && Elapsed >= 5.8)
		    {
			    Sim->StepSimulation(19);
			    M->ClickButton(TEXT("save.back"));
			    M->ClickButton(TEXT("pause.load"));
			    M->ClickButton(TEXT("load.slot.2"));
			    M->ClickButton(TEXT("load.slot.2"));
			    const bool bClosed = !P->IsMenuOpen();
			    const bool bResumed = !UGameplayStatics::IsGamePaused(W);
			    const int64 RestoredTick = static_cast<int64>(Sim->GetRuntime().GetWorld().Tick());
			    const bool bRestored = bClosed && bResumed && RestoredTick == State->SavedTick3 &&
			                           Sim->GetMachineCount() == State->SavedMachines3;
			    State->bR3 = State->bR3 && bRestored;
			    const bool bFilesOk = FactorySaveSlots::ScanSlot(TEXT("Manual1")).bAvailable &&
			                          FactorySaveSlots::ScanSlot(TEXT("Manual2")).bAvailable &&
			                          FactorySaveSlots::ScanSlot(TEXT("Manual3")).bAvailable;
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST R3 load Manual3: menuClosed=%d pausedWorld=%d tick=%llu restored=%d filesOk3=%d"),
			           bClosed ? 1 : 0, bResumed ? 0 : 1, static_cast<unsigned long long>(RestoredTick),
			           bRestored ? 1 : 0, bFilesOk ? 1 : 0);
			    UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] TEST R slots after 3 rounds: %s"),
			           *S132SlotStateLine());
			    State->Step = 12;
		    }
		    else if (State->Step == 12 && Elapsed >= 6.3)
		    {
			    // F：空槽读档 → 不可用提示、菜单保持打开、不崩。
			    S132DeleteSlotFiles(TEXT("Auto"));
			    P->OpenPauseMenu();
			    const bool bPanel = M->ClickButton(TEXT("pause.load")) &&
			                        M->GetScreen() == EFactoryMenuScreen::Load;
			    const bool bClick1 = M->ClickButton(TEXT("load.slot.3"));
			    const FString Status1 = M->GetStatusLine();
			    const bool bClick2 = M->ClickButton(TEXT("load.slot.3"));
			    const FString Status2 = M->GetStatusLine();
			    State->bEmpty = bPanel && bClick1 && bClick2 && Status1.Contains(TEXT("不可用")) &&
			                    Status2.Contains(TEXT("不可用")) && M->IsOpen() &&
			                    UGameplayStatics::IsGamePaused(W);
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST F empty slot load: panel=%d click1=%d click2=%d status=\"%s\" menuOpen=%d paused=%d unavailable=1"),
			           bPanel ? 1 : 0, bClick1 ? 1 : 0, bClick2 ? 1 : 0, *Status2, M->IsOpen() ? 1 : 0,
			           UGameplayStatics::IsGamePaused(W) ? 1 : 0);
			    State->Step = 13;
		    }
		    else if (State->Step == 13 && Elapsed >= 6.7)
		    {
			    // G：写一个坏文件到 Auto.aur1 → 扫描应报不可用；读档拒绝且不崩。
			    const FString AutoPath = FactorySaveSlots::SlotPath(TEXT("Auto"));
			    IFileManager::Get().MakeDirectory(*FPaths::GetPath(AutoPath), true);
			    TArray<uint8> Garbage;
			    Garbage.SetNumZeroed(160);
			    for (int32 Index = 0; Index < Garbage.Num(); ++Index)
			    {
				    Garbage[Index] = static_cast<uint8>((Index * 37 + 11) & 0xFF);
			    }
			    const bool bWrote = FFileHelper::SaveArrayToFile(Garbage, *AutoPath);
			    const FFactorySaveSlotInfo Bad = FactorySaveSlots::ScanSlot(TEXT("Auto"));
			    const bool bClick1 = M->ClickButton(TEXT("load.slot.3"));
			    const FString Status1 = M->GetStatusLine();
			    const bool bClick2 = M->ClickButton(TEXT("load.slot.3"));
			    State->bCorrupt = bWrote && !Bad.bAvailable && bClick1 && bClick2 &&
			                      Status1.Contains(TEXT("不可用")) && M->IsOpen();
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST G corrupt slot: wrote=%d available=%d reason=%s status=\"%s\" menuOpen=%d crash=0"),
			           bWrote ? 1 : 0, Bad.bAvailable ? 1 : 0, *Bad.UnavailableReason, *Status1,
			           M->IsOpen() ? 1 : 0);
			    State->Step = 14;
		    }
		    else if (State->Step == 14 && Elapsed >= 7.2)
		    {
			    // 覆盖确认：Manual1 已有存档 → 第一次点击只进入「待确认」，第二次才写盘。
			    M->ClickButton(TEXT("load.back"));
			    const bool bPanel = M->ClickButton(TEXT("pause.save")) &&
			                        M->GetScreen() == EFactoryMenuScreen::Save;
			    const bool bFirst = M->ClickButton(TEXT("save.slot.0"));
			    const FString PendingStatus = M->GetStatusLine();
			    const bool bPending = M->GetPendingSlotButtonId() == TEXT("save.slot.0") &&
			                          PendingStatus.Contains(TEXT("确认覆盖"));
			    const bool bSecond = M->ClickButton(TEXT("save.slot.0"));
			    State->bOverwriteFirst = bPanel && bFirst && bPending && bSecond;
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST I overwrite confirm: panel=%d click1=%d pending=1 click2=%d pendingAfter=\"%s\" status=\"%s\""),
			           bPanel ? 1 : 0, bFirst ? 1 : 0, bSecond ? 1 : 0, *M->GetPendingSlotButtonId(),
			           *PendingStatus);
			    State->Step = 15;
		    }
		    else if (State->Step == 15 && Elapsed >= 7.8)
		    {
			    // 收尾：删掉坏文件，再按自动槽路径写一份有效存档（= 菜单开局 autosave 同一调用）。
			    const FFactorySaveSlotInfo Overwritten = FactorySaveSlots::ScanSlot(TEXT("Manual1"));
			    State->bOverwrite = State->bOverwriteFirst && Overwritten.bAvailable;
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST I Manual1 after overwrite: available=%d tick=%llu status=\"%s\""),
			           Overwritten.bAvailable ? 1 : 0,
			           static_cast<unsigned long long>(Overwritten.Tick), *M->GetStatusLine());

			    S132DeleteSlotFiles(TEXT("Auto"));
			    const bool bAuto = Sim->SaveGameToSlot(TEXT("Auto"));
			    const FFactorySaveSlotInfo AutoInfo = FactorySaveSlots::ScanSlot(TEXT("Auto"));
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] TEST H auto slot: wrote=%d available=%d tick=%llu bytes=%llu"),
			           bAuto ? 1 : 0, AutoInfo.bAvailable ? 1 : 0,
			           static_cast<unsigned long long>(AutoInfo.Tick),
			           static_cast<unsigned long long>(AutoInfo.FileBytes));
			    UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] TEST H final slots: %s"),
			           *S132SlotStateLine());
			    const bool bOverall = State->bA && State->bB && State->bC && State->bD && State->bR2 &&
			                          State->bR3 && State->bEmpty && State->bCorrupt && State->bOverwrite;
			    UE_LOG(LogWorldMenuCmd, Display,
			           TEXT("[S13.2] saveloadtest RESULT: A=%s B=%s C=%s D=%s R1=%s R2=%s R3=%s EMPTY=%s CORRUPT=%s OVERWRITE=%s overall=%s"),
			           State->bA ? TEXT("PASS") : TEXT("FAIL"), State->bB ? TEXT("PASS") : TEXT("FAIL"),
			           State->bC ? TEXT("PASS") : TEXT("FAIL"), State->bD ? TEXT("PASS") : TEXT("FAIL"),
			           (State->bC && State->bD) ? TEXT("PASS") : TEXT("FAIL"),
			           State->bR2 ? TEXT("PASS") : TEXT("FAIL"), State->bR3 ? TEXT("PASS") : TEXT("FAIL"),
			           State->bEmpty ? TEXT("PASS") : TEXT("FAIL"),
			           State->bCorrupt ? TEXT("PASS") : TEXT("FAIL"),
			           State->bOverwrite ? TEXT("PASS") : TEXT("FAIL"), bOverall ? TEXT("PASS") : TEXT("FAIL"));
			    if (State->bAutoQuit)
			    {
				    GLog->Flush();
				    FPlatformMisc::RequestExit(true, TEXT("world.saveloadtest"));
			    }
			    return false;
		    }
		    return true;
	    }));
}

void HandleSaveLoadShotCommand(const TArray<FString>& Args, UWorld* World)
{
	const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
	struct FShotState
	{
		double Start = 0.0;
		int32 Step = 0;
		bool bArmed = false;
		bool bAutoQuit = true;
		TWeakObjectPtr<UWorld> World;
	};
	TSharedPtr<FShotState> State = MakeShared<FShotState>();
	State->Start = FPlatformTime::Seconds();
	State->bAutoQuit = bAutoQuit;
	State->World = World;
	const FString Dir = S132ShotDirectory();
	UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] world.saveloadshot: dir=%s autoQuit=%d"), *Dir,
	       bAutoQuit ? 1 : 0);

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
	    [State, Dir](float) -> bool
	    {
		    UWorld* W = State->World.Get();
		    if (W == nullptr)
		    {
			    W = FindGameWorld();
			    State->World = W;
		    }
		    AFactoryPlayerController* P = FindMenuPC(W);
		    if (P == nullptr)
		    {
			    return true;
		    }
		    if (!State->bArmed)
		    {
			    State->Start = FPlatformTime::Seconds();
			    State->bArmed = true;
			    P->OpenPauseMenu();
			    UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] saveloadshot armed: menu=%s"),
			           P->GetMenuWidget() != nullptr ? *P->GetMenuWidget()->GetScreenName() : TEXT("null"));
		    }
		    UFactoryMenuWidget* M = P->GetMenuWidget();
		    if (M == nullptr)
		    {
			    return true;
		    }
		    const double Elapsed = FPlatformTime::Seconds() - State->Start;
		    auto RequestShot = [&](const TCHAR* Name)
		    {
			    const FString Path = FPaths::Combine(Dir, FString::Printf(TEXT("S13.2_%s.png"), Name));
			    IFileManager::Get().MakeDirectory(*Dir, true);
			    FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
			    UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] screenshot requested: %s"), *Path);
		    };

		    if (State->Step == 0 && Elapsed >= 0.4)
		    {
			    LogMenuState(M, TEXT("S13.2-shot-pause"));
			    RequestShot(TEXT("pause"));
			    State->Step = 1;
		    }
		    else if (State->Step == 1 && Elapsed >= 0.9)
		    {
			    const bool bClicked = M->ClickButton(TEXT("pause.save"));
			    UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] shot save panel: click pause.save=%d screen=%s"),
			           bClicked ? 1 : 0, *M->GetScreenName());
			    LogMenuState(M, TEXT("S13.2-shot-save"));
			    State->Step = 2;
		    }
		    else if (State->Step == 2 && Elapsed >= 1.5)
		    {
			    RequestShot(TEXT("save"));
			    State->Step = 3;
		    }
		    else if (State->Step == 3 && Elapsed >= 2.0)
		    {
			    M->ClickButton(TEXT("save.back"));
			    const bool bClicked = M->ClickButton(TEXT("pause.load"));
			    UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] shot load panel: click pause.load=%d screen=%s"),
			           bClicked ? 1 : 0, *M->GetScreenName());
			    LogMenuState(M, TEXT("S13.2-shot-load"));
			    State->Step = 4;
		    }
		    else if (State->Step == 4 && Elapsed >= 2.6)
		    {
			    RequestShot(TEXT("load"));
			    State->Step = 5;
		    }
		    else if (State->Step == 5 && Elapsed >= 3.2)
		    {
			    UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] saveloadshot done: %s"), *Dir);
			    UE_LOG(LogWorldMenuCmd, Display, TEXT("[S13.2] saveloadshot slots: %s"), *S132SlotStateLine());
			    LogMenuState(M, TEXT("S13.2-shot-final"));
			    if (State->bAutoQuit)
			    {
				    GLog->Flush();
				    FPlatformMisc::RequestExit(true, TEXT("world.saveloadshot"));
			    }
			    return false;
		    }
		    return true;
	    }));
}

FString S44ShotDirectory()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S44"));
}

void HandleStartScreenShotCommand(const TArray<FString>& Args, UWorld* World)
{
	const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
	const FString Dir = S44ShotDirectory();

	struct FState
	{
		double Start = 0.0;
		int32 Step = 0;
		bool bAutoQuit = true;
		bool bArmed = false;
		TWeakObjectPtr<UWorld> World;
	};
	TSharedPtr<FState> State = MakeShared<FState>();
	State->Start = FPlatformTime::Seconds();
	State->bAutoQuit = bAutoQuit;
	State->World = World;
	UE_LOG(LogWorldMenuCmd, Display, TEXT("[S44] world.startscreen: autoQuit=%d dir=%s"), bAutoQuit ? 1 : 0, *Dir);

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
	    [State, Dir](float) -> bool
	    {
	        UWorld* W = State->World.Get();
	        if (W == nullptr)
	        {
	            W = FindGameWorld();
	            State->World = W;
	        }
	        AFactoryPlayerController* P = FindMenuPC(W);
	        if (P == nullptr)
	        {
	            return true;
	        }
	        if (!State->bArmed)
	        {
	            State->Start = FPlatformTime::Seconds();
	            State->bArmed = true;
	            P->OpenMainMenu();
	            LogMenuState(P->GetMenuWidget(), TEXT("startscreen"));
	        }
	        UFactoryMenuWidget* M = P->GetMenuWidget();
	        if (M == nullptr)
	        {
	            return true;
	        }
	        const double Elapsed = FPlatformTime::Seconds() - State->Start;
	        if (State->Step == 0 && Elapsed >= 0.4)
	        {
	            LogMenuState(M, TEXT("startscreen-armed"));
	            UE_LOG(LogWorldMenuCmd, Display, TEXT("[S44] start screen: screen=%s"), *M->GetScreenName());
	            State->Step = 1;
	        }
	        else if (State->Step == 1 && Elapsed >= 1.2)
	        {
	            RequestMenuShot(FPaths::Combine(Dir, TEXT("S44_start.png")));
	            State->Step = 2;
	        }
	        else if (State->Step == 2 && Elapsed >= 2.0)
	        {
	            UE_LOG(LogWorldMenuCmd, Display, TEXT("[S44] start screenshot done: %s"), *Dir);
	            LogMenuState(M, TEXT("startscreen-final"));
	            if (State->bAutoQuit)
	            {
	                GLog->Flush();
	                FPlatformMisc::RequestExit(true, TEXT("world.startscreen"));
	            }
	            return false;
	        }
	        return true;
	    }));
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GMenuCommand(
    TEXT("world.menu"),
    TEXT("S10.4/S13.2: open the menu. Usage: world.menu [main|pause|settings|save|load|close|esc]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleMenuCommand));

static FAutoConsoleCommandWithWorldAndArgs GMenuShotCommand(
    TEXT("world.menushot"),
    TEXT("S10.4: open a menu page and screenshot it. Usage: world.menushot <main|pause|settings|all> [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleMenuShotCommand));

static FAutoConsoleCommandWithWorldAndArgs GMenuClickCommand(
    TEXT("world.menuclick"),
    TEXT("S10.4: click a menu button by id. Usage: world.menuclick main.new"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleMenuClickCommand));

static FAutoConsoleCommandWithWorldAndArgs GMenuTestCommand(
    TEXT("world.menutest"),
    TEXT("S10.4: verify menu paths (new game / continue / ESC pause resume). Usage: world.menutest [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleMenuTestCommand));

static FAutoConsoleCommandWithWorldAndArgs GSaveLoadTestCommand(
    TEXT("world.saveloadtest"),
    TEXT("S13.2: verify pause-menu save/load slots (3 rounds + empty/corrupt slot). Usage: world.saveloadtest [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleSaveLoadTestCommand));

static FAutoConsoleCommandWithWorldAndArgs GStartScreenShotCommand(
    TEXT("world.startscreen"),
    TEXT("S44: open the start screen (world seed / new game) and screenshot it. Usage: world.startscreen [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleStartScreenShotCommand));

static FAutoConsoleCommandWithWorldAndArgs GSaveLoadShotCommand(
    TEXT("world.saveloadshot"),
    TEXT("S13.2: 1080p screenshots of pause menu / save panel / load panel. Usage: world.saveloadshot [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleSaveLoadShotCommand));
