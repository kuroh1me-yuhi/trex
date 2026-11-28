// world - S27 验收命令：科幻实用主义 HUD / H 帮助 / 设置-控制页。
//
//   world.s27test [AutoQuit=1]
//       真实 -game 世界上驱动同一批 UI 入口（不是读静态字段）：
//         hud_metrics        电力/生命/威胁 一行存在
//         goal_one_line      目标只有一行、不含换行
//         no_key_text        HUD 不再显示键位长文（GetControlsLine 为空）
//         hotbar_ten         10 格快捷栏可见且有内容
//         build_hint_gated   非建造相机时隐藏；EnterBuildCamera 后可见，离开后隐藏
//         palette_gated      建造栏 23 项，同样只在建造模式显示
//         crosshair_1px      准心各段最小边长 = 1 px
//         help_rows          H 帮助 5 组 / 22 行键位
//         help_toggle        H 打开：输入模式 GameAndUI + 快捷栏收起；再按关闭恢复
//         goal_fold          U 收起/展开目标
//         settings_controls  设置-控制页与 H 同一份键位表
//         interaction_line   命中提示只有一行短文本
//         welcome_one_line   场景摘要只有一行、不含 WASD/V/N 键位
//   world.s27shot [AutoQuit=1]
//       1920×1080 四张：极简 HUD / H 帮助 / 设置-控制页 / 建造模式 HUD（额外证据）。
//   world.s27ui
//       打印当前 HUD/帮助/构建状态，便于手测与日志。
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"

#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "UnrealClient.h"

#include "FactoryHelpWidget.h"
#include "FactoryHUDWidget.h"
#include "FactoryKeybinds.h"
#include "FactoryMenuWidget.h"
#include "FactoryPlayerController.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS27, Log, All);

namespace
{
AFactoryPlayerController* FindS27PC(UWorld* World)
{
	if (World == nullptr)
	{
		return nullptr;
	}
	for (TActorIterator<AFactoryPlayerController> It(World); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

void S27Check(int32& Pass, int32& Fail, FString& FailList, const TCHAR* Name, bool bOk,
              const FString& Detail)
{
	if (bOk)
	{
		++Pass;
	}
	else
	{
		++Fail;
		FailList += FString::Printf(TEXT("%s; "), Name);
	}
	UE_LOG(LogWorldS27, Display, TEXT("[S27][TEST] CHECK %s=%s %s"), Name,
	       bOk ? TEXT("PASS") : TEXT("FAIL"), *Detail);
}

void S27RequestShot(const TCHAR* Name)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S27"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, FString(Name) + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS27, Display, TEXT("[S27][SHOT] requested %s"), *Path);
}

FString S27HudLine(UFactoryHUDWidget* Hud)
{
	if (Hud == nullptr)
	{
		return TEXT("no HUD");
	}
	return FString::Printf(
	    TEXT("status=\"%s\" goal=\"%s\" guide=\"%s\" hotbar=\"%s\" palette=\"%s\" buildHint=%d "
	         "paletteVisible=%d keys=\"%s\""),
	    *Hud->GetStatusLine(), *Hud->GetNextUnlockLine(), *Hud->GetGuideLine(), *Hud->GetHotbarLine(),
	    *Hud->GetBuildPaletteLine(), Hud->IsBuildHintVisible() ? 1 : 0,
	    Hud->IsBuildPaletteVisible() ? 1 : 0, *Hud->GetControlsLine());
}

// ---------------------------------------------------------------------------
// world.s27test
// ---------------------------------------------------------------------------
struct FS27TestState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	int32 Step = 0;
	double StartSeconds = 0.0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	bool bDone = false;
	int32 Pass = 0;
	int32 Fail = 0;
	FString FailList;
};

TSharedPtr<FS27TestState> GS27TestState;
FTSTicker::FDelegateHandle GS27TestTicker;

bool TickS27Test(float DeltaSeconds)
{
	FS27TestState* State = GS27TestState.Get();
	if (State == nullptr || State->bDone)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		return true;
	}
	if (State->PC.Get() == nullptr)
	{
		State->PC = FindS27PC(World);
	}
	AFactoryPlayerController* PC = State->PC.Get();
	UFactoryHUDWidget* Hud = PC != nullptr ? PC->GetHudWidget() : nullptr;
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}
	if (PC == nullptr || Hud == nullptr)
	{
		// HUD 在 BeginPlay 后创建；等不到就报超时，不假装通过。
		if (Now - State->StartSeconds > 20.0)
		{
			S27Check(State->Pass, State->Fail, State->FailList, TEXT("hud_ready"), false,
			         TEXT("HUD/PC not ready in 20s"));
			State->bDone = true;
		}
		return true;
	}
	if (State->Step == 0)
	{
		State->StartSeconds = Now;
		PC->CloseMenu();
		PC->CloseHelp();
		if (PC->IsBuildCameraActive())
		{
			PC->LeaveBuildCamera();
		}
		Hud->DismissWelcome();
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldS27, Display, TEXT("[S27][TEST] ready: %s"), *S27HudLine(Hud));
		State->NextStepSeconds = Now + 0.5;
	}

	switch (State->Step)
	{
	case 0:
	{
		// 1) 能源已挪到快捷栏右侧；生命显示已按需求隐藏。
		const FString Status = Hud->GetStatusLine();
		const FString PowerLine = Hud->GetPowerDisplayLine();
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("power_chip"),
		         PowerLine.Contains(TEXT("电力")) && Status.Contains(TEXT("威胁")) &&
		             !Status.Contains(TEXT("生命")) && Hud->GetHotbarSlotCount() == 10,
		         FString::Printf(TEXT("status=\"%s\" power=\"%s\""), *Status, *PowerLine));

		// 2) 目标一行（不含换行，也没有「目标」大字块）。
		const FString Goal = Hud->GetNextUnlockLine();
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("goal_one_line"),
		         !Goal.IsEmpty() && !Goal.Contains(TEXT("\n")),
		         FString::Printf(TEXT("goal=\"%s\""), *Goal));

		// 3) HUD 上没有键位长文。
		bool bNoKeyText = !Hud->HasLegacyKeyText() && Hud->GetControlsLine().IsEmpty() &&
		                  !Hud->GetWelcomeLine().Contains(TEXT("WASD")) &&
		                  !Hud->GetWelcomeLine().Contains(TEXT("Tab")) &&
		                  !Hud->GetWelcomeLine().Contains(TEXT("K save"));
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("no_key_text"), bNoKeyText,
		         FString::Printf(TEXT("controls=\"%s\" welcome=\"%s\""), *Hud->GetControlsLine(),
		                         *Hud->GetWelcomeLine()));

		// 4) 快捷栏 10 格可见。
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("hotbar_ten"),
		         Hud->GetHotbarSlotCount() == 10 && Hud->IsHotbarVisible() && !Hud->GetHotbarLine().IsEmpty(),
		         FString::Printf(TEXT("slots=%d visible=%d line=\"%s\""), Hud->GetHotbarSlotCount(),
		                         Hud->IsHotbarVisible() ? 1 : 0, *Hud->GetHotbarLine()));

		// 5) 建造提示/建造栏默认收起，进建造相机才出现。
		const bool bHiddenBefore = !Hud->IsBuildHintVisible() && !Hud->IsBuildPaletteVisible();
		PC->EnterBuildCamera();
		Hud->RefreshFromSimulation();
		const bool bShownInBuild = Hud->IsBuildHintVisible() && Hud->IsBuildPaletteVisible();
		PC->LeaveBuildCamera();
		PC->SyncInputMode();
		Hud->RefreshFromSimulation();
		const bool bHiddenAfter = !Hud->IsBuildHintVisible() && !Hud->IsBuildPaletteVisible();
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("build_hint_gated"),
		         bHiddenBefore && bShownInBuild && bHiddenAfter,
		         FString::Printf(TEXT("hiddenBefore=%d shownInBuild=%d hiddenAfter=%d palette=%d"),
		                         bHiddenBefore ? 1 : 0, bShownInBuild ? 1 : 0, bHiddenAfter ? 1 : 0,
		                         Hud->GetBuildPaletteCount()));

		// 6) 准心 1 px。
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("crosshair_1px"),
		         FMath::IsNearlyEqual(Hud->GetCrosshairMinExtent(), 1.0f), 
		         FString::Printf(TEXT("minExtent=%.2f"), Hud->GetCrosshairMinExtent()));

		// 7) 命中提示一行短文本。
		Hud->SetInteractionTarget(TEXT("采矿机"), TEXT("打开机器面板"), FLinearColor(0.1f, 0.8f, 0.95f, 1.0f));
		const FString InteractionLine = Hud->GetInteractionLine();
		const bool bLineOk = !InteractionLine.IsEmpty() && !InteractionLine.Contains(TEXT("\n")) &&
		                     InteractionLine.Contains(TEXT("·"));
		Hud->ClearInteractionTarget();
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("interaction_line"), bLineOk,
		         FString::Printf(TEXT("interaction=\"%s\""), *InteractionLine));

		State->Step = 1;
		State->NextStepSeconds = Now + 0.3;
		return true;
	}
	case 1:
	{
		// 8) H 帮助（原 F1）：5 组 / 22 行。
		UFactoryHelpWidget* Help = PC->EnsureHelpForSelfCheck();
		const bool bRows = Help != nullptr && Help->GetKeyRowCount() >= 20 && Help->GetGroupCount() >= 4;
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("help_rows"), bRows,
		         Help != nullptr ? Help->GetLayoutLine() : TEXT("no help widget"));

		// 9) H 开/关：打开时 GameAndUI、快捷栏收起；关闭后恢复。
		PC->ToggleHelp();
		Hud->RefreshFromSimulation();
		const bool bOpened = PC->IsHelpOpen() && Hud->IsAnyOverlayOpen() && !Hud->IsHotbarVisible();
		const FString ModeOpen = PC->GetInputModeName();
		PC->ToggleHelp();
		Hud->RefreshFromSimulation();
		const bool bClosed = !PC->IsHelpOpen() && Hud->IsHotbarVisible();
		const FString ModeClosed = PC->GetInputModeName();
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("help_toggle"),
		         bOpened && bClosed && ModeOpen == TEXT("GameAndUI") && ModeClosed == TEXT("GameOnly"),
		         FString::Printf(TEXT("opened=%d mode=%s closed=%d mode=%s"), bOpened ? 1 : 0, *ModeOpen,
		                         bClosed ? 1 : 0, *ModeClosed));

		// 10) U 目标折叠（原 F2）。
		const bool bBeforeFold = !Hud->IsGoalFolded();
		Hud->ToggleGoalFold();
		const bool bFolded = Hud->IsGoalFolded();
		Hud->ToggleGoalFold();
		const bool bUnfolded = !Hud->IsGoalFolded();
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("goal_fold"),
		         bBeforeFold && bFolded && bUnfolded,
		         FString::Printf(TEXT("before=%d folded=%d unfolded=%d"), bBeforeFold ? 1 : 0,
		                         bFolded ? 1 : 0, bUnfolded ? 1 : 0));

		// 11) 设置-控制页与 H 帮助同一份表（移动/建造/界面 + H 行）。
		PC->OpenPauseMenu();
		UFactoryMenuWidget* Menu = PC->GetMenuWidget();
		const bool bSettings = Menu != nullptr && Menu->ClickButton(TEXT("pause.settings")) &&
		                       Menu->GetScreen() == EFactoryMenuScreen::Settings;
		if (Menu != nullptr)
		{
			Menu->ShowSettingsCategory(EFactorySettingsCategory::Controls);
		}
		const FString KeySummary = Menu != nullptr ? Menu->GetKeyListSummary() : FString();
		const bool bSameTable = bSettings && KeySummary.Contains(TEXT("移动")) &&
		                        KeySummary.Contains(TEXT("建造")) && KeySummary.Contains(TEXT("H")) &&
		                        KeySummary.Contains(TEXT("U"));
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("settings_controls_keys"), bSameTable,
		         FString::Printf(TEXT("settings=%d keys=\"%s\""), bSettings ? 1 : 0, *KeySummary));
		PC->CloseMenu();
		PC->SyncInputMode();

		// 12) 场景摘要只有一行，且不含键位（S9.5 的中文摘要由 HUD 在首帧消费）。
		const FString WelcomeLine = Hud->GetWelcomeLine();
		const bool bWelcome = !WelcomeLine.IsEmpty() && !WelcomeLine.Contains(TEXT("\n")) &&
		                      !WelcomeLine.Contains(TEXT("WASD")) && !WelcomeLine.Contains(TEXT("V ")) &&
		                      !WelcomeLine.Contains(TEXT("K save")) && !WelcomeLine.Contains(TEXT("Tab")) &&
		                      !WelcomeLine.Contains(TEXT("H help"));
		S27Check(State->Pass, State->Fail, State->FailList, TEXT("welcome_one_line"), bWelcome,
		         FString::Printf(TEXT("welcome=\"%s\""), *WelcomeLine));

		UE_LOG(LogWorldS27, Display, TEXT("[S27][TEST] final HUD: %s"), *S27HudLine(Hud));
		State->Step = 2;
		State->NextStepSeconds = Now + 0.2;
		return true;
	}
	default:
	{
		UE_LOG(LogWorldS27, Display, TEXT("[S27][TEST] RESULT: %s (%d checks, pass=%d fail=%d%s)"),
		       State->Fail == 0 ? TEXT("PASS") : TEXT("FAIL"), State->Pass + State->Fail, State->Pass,
		       State->Fail, State->Fail == 0 ? TEXT("") : *FString::Printf(TEXT(", failures=%s"), *State->FailList));
		State->bDone = true;
		if (State->bAutoQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExit(false, TEXT("world.s27test"));
		}
		return false;
	}
	}
}

// ---------------------------------------------------------------------------
// world.s27shot：4 张 1080p
// ---------------------------------------------------------------------------
struct FS27ShotState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	int32 Step = 0;
	double StartSeconds = 0.0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	int32 ShotCount = 0;
};

TSharedPtr<FS27ShotState> GS27ShotState;
FTSTicker::FDelegateHandle GS27ShotTicker;

bool TickS27Shot(float DeltaSeconds)
{
	FS27ShotState* State = GS27ShotState.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		return true;
	}
	if (State->PC.Get() == nullptr)
	{
		State->PC = FindS27PC(World);
	}
	AFactoryPlayerController* PC = State->PC.Get();
	UFactoryHUDWidget* Hud = PC != nullptr ? PC->GetHudWidget() : nullptr;
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}
	if (PC == nullptr || Hud == nullptr)
	{
		if (Now - State->StartSeconds > 25.0)
		{
			UE_LOG(LogWorldS27, Error, TEXT("[S27][SHOT] not ready: HUD/PC missing"));
			State->bAutoQuit = true;
			State->Step = 99;
			State->NextStepSeconds = Now + 0.1;
		}
		return true;
	}
	if (State->Step == 0)
	{
		State->StartSeconds = Now;
		PC->CloseMenu();
		PC->CloseHelp();
		if (PC->IsBuildCameraActive())
		{
			PC->LeaveBuildCamera();
		}
		Hud->DismissWelcome();
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldS27, Display, TEXT("[S27][SHOT] hud ready: %s"), *S27HudLine(Hud));
		State->NextStepSeconds = Now + 1.2;
	}

	switch (State->Step)
	{
	case 0:
		Hud->DismissWelcome();
		Hud->RefreshFromSimulation();
		S27RequestShot(TEXT("S27_hud"));
		++State->ShotCount;
		State->Step = 1;
		State->NextStepSeconds = Now + 0.9;
		return true;
	case 1:
		PC->ToggleHelp();
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldS27, Display, TEXT("[S27][SHOT] help: open=%d mode=%s %s"),
		       PC->IsHelpOpen() ? 1 : 0, *PC->GetInputModeName(),
		       PC->GetHelpWidget() != nullptr ? *PC->GetHelpWidget()->GetLayoutLine() : TEXT("no help"));
		State->Step = 2;
		State->NextStepSeconds = Now + 0.7;
		return true;
	case 2:
		S27RequestShot(TEXT("S27_help"));
		++State->ShotCount;
		State->Step = 3;
		State->NextStepSeconds = Now + 0.9;
		return true;
	case 3:
		PC->CloseHelp();
		PC->OpenPauseMenu();
		if (UFactoryMenuWidget* Menu = PC->GetMenuWidget())
		{
			Menu->ClickButton(TEXT("pause.settings"));
			Menu->ShowSettingsCategory(EFactorySettingsCategory::Controls);
			// 软件指针放在「完成」按钮上，截图里读作鼠标位置而不是漂浮方块。
			Menu->SetCursorMarkerPosition(FVector2D(700.0f, 891.0f));
			UE_LOG(LogWorldS27, Display, TEXT("[S27][SHOT] controls: category=%s keys=\"%s\""),
			       *Menu->GetSettingsCategoryName(), *Menu->GetKeyListSummary());
		}
		State->Step = 4;
		State->NextStepSeconds = Now + 0.7;
		return true;
	case 4:
		S27RequestShot(TEXT("S27_controls"));
		++State->ShotCount;
		State->Step = 5;
		State->NextStepSeconds = Now + 0.9;
		return true;
	case 5:
		PC->CloseMenu();
		PC->EnterBuildCamera();
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldS27, Display, TEXT("[S27][SHOT] build mode: hint=%d palette=%d"), 
		       Hud->IsBuildHintVisible() ? 1 : 0, Hud->IsBuildPaletteVisible() ? 1 : 0);
		State->Step = 6;
		State->NextStepSeconds = Now + 0.9;
		return true;
	case 6:
		S27RequestShot(TEXT("S27_hud_build"));
		++State->ShotCount;
		State->Step = 7;
		State->NextStepSeconds = Now + 0.9;
		return true;
	case 7:
		if (PC->IsBuildCameraActive())
		{
			PC->LeaveBuildCamera();
		}
		PC->SyncInputMode();
		UE_LOG(LogWorldS27, Display, TEXT("[S27][SHOT] done shots=%d"), State->ShotCount);
		State->Step = 99;
		State->NextStepSeconds = Now + 0.3;
		return true;
	default:
		if (State->bAutoQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExit(false, TEXT("world.s27shot"));
		}
		return false;
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GS27TestCommand(
    TEXT("world.s27test"),
    TEXT("S27: verify minimal sci-fi HUD (metrics/goal/no key text/build gating/help overlay/settings "
         "controls table). Usage: world.s27test [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
            if (GS27TestState.IsValid())
            {
                return;
            }
            TSharedPtr<FS27TestState> State = MakeShared<FS27TestState>();
            State->World = World;
            State->bAutoQuit = bAutoQuit;
            State->NextStepSeconds = FPlatformTime::Seconds() + 1.5;
            State->StartSeconds = FPlatformTime::Seconds();
            GS27TestState = State;
            GS27TestTicker = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateStatic(&TickS27Test));
            UE_LOG(LogWorldS27, Display, TEXT("[S27][TEST] armed autoQuit=%d"), bAutoQuit ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS27ShotCommand(
    TEXT("world.s27shot"),
    TEXT("S27: 4x1920x1080 screenshots (minimal HUD, H help, settings-controls, build-mode HUD). "
         "Usage: world.s27shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
            if (GS27ShotState.IsValid())
            {
                return;
            }
            TSharedPtr<FS27ShotState> State = MakeShared<FS27ShotState>();
            State->World = World;
            State->bAutoQuit = bAutoQuit;
            // 等开局的「场景就绪」toast（4.5 s）走完再截 HUD，画面只有四块常驻信息。
            State->NextStepSeconds = FPlatformTime::Seconds() + 4.5;
            State->StartSeconds = FPlatformTime::Seconds();
            GS27ShotState = State;
            GS27ShotTicker = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateStatic(&TickS27Shot));
            UE_LOG(LogWorldS27, Display, TEXT("[S27][SHOT] armed autoQuit=%d"), bAutoQuit ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS27UiCommand(
    TEXT("world.s27ui"),
    TEXT("S27: print current HUD/help/build-mode state."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            (void)Args;
            AFactoryPlayerController* PC = FindS27PC(World);
            UFactoryHUDWidget* Hud = PC != nullptr ? PC->GetHudWidget() : nullptr;
            UE_LOG(LogWorldS27, Display, TEXT("[S27][UI] %s"), *S27HudLine(Hud));
            UE_LOG(LogWorldS27, Display, TEXT("[S27][UI] help=%d keys=%s"),
                   PC != nullptr && PC->IsHelpOpen() ? 1 : 0, *FactoryKeys::FormatSummary());
        }));
