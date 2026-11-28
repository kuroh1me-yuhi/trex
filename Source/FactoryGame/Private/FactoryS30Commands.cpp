// world - S30 验收命令：建造/物品栏互斥状态机 + 场景亮度。
//
//   world.s30test [AutoQuit=1]
//       在真实 -game 世界上用真实按键注入（V/Tab/Esc/H）驱动五态状态机：
//         state_*       每次切换后 state / InputMode / 光标 / 可见面板数都正确
//         build_tab     建造中 Tab = 退出建造并开背包（不叠加）
//         tab_build     背包中 V  = 关背包并进建造（不叠加）
//         help_menu     H 从暂停菜单打开：菜单隐藏、帮助单独可见；Esc 回菜单
//         switch_20     连续 20 轮 V→Tab→Esc，无面板叠加、迁移数 = 60
//       RESULT: PASS/FAIL + 每项证据。
//   world.s30shot [AutoQuit=1]
//       1920×1080：建造模式 / 背包 / 冲突切换后的正确状态 / 提亮后的出生点机位
//       + 3 张曝光对比（9.0 / 10.0 / 11.0 EV，同机位）。
//   world.s30ui
//       打印一行 UI 状态快照（手测/日志）。
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"

#include "Containers/Ticker.h"
#include "CoreGlobals.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "InputCoreTypes.h"
#include "UnrealClient.h"

#include "FactoryHUDWidget.h"
#include "FactoryMenuWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySceneLighting.h"
#include "FactorySettings.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS30, Log, All);

namespace
{
AFactoryPlayerController* FindS30PC(UWorld* World)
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

void S30InjectKey(APlayerController* PC, const FKey& Key)
{
	if (PC == nullptr)
	{
		return;
	}
	FInputKeyEventArgs Pressed = FInputKeyEventArgs::CreateSimulated(Key, IE_Pressed, 1.0f);
	PC->InputKey(Pressed);
	FInputKeyEventArgs Released = FInputKeyEventArgs::CreateSimulated(Key, IE_Released, 0.0f);
	PC->InputKey(Released);
}

void S30Check(int32& Pass, int32& Fail, FString& FailList, const TCHAR* Name, bool bOk,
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
	UE_LOG(LogWorldS30, Display, TEXT("[S30][TEST] CHECK %s=%s %s"), Name,
	       bOk ? TEXT("PASS") : TEXT("FAIL"), *Detail);
}

const TCHAR* S30StateName(EFactoryUIState State)
{
	switch (State)
	{
	case EFactoryUIState::BuildMode:
		return TEXT("BuildMode");
	case EFactoryUIState::Inventory:
		return TEXT("Inventory");
	case EFactoryUIState::Menu:
		return TEXT("Menu");
	case EFactoryUIState::Help:
		return TEXT("Help");
	case EFactoryUIState::Gameplay:
	default:
		return TEXT("Gameplay");
	}
}

/** 五态一致性断言：状态名、GameOnly/GameAndUI、光标、可见面板数、建造相机构建。 */
bool S30AssertState(AFactoryPlayerController* PC, EFactoryUIState Expected, const TCHAR* Tag)
{
	if (PC == nullptr)
	{
		UE_LOG(LogWorldS30, Error, TEXT("[S30][TEST] %s: PC null"), Tag);
		return false;
	}
	const bool bUiState = PC->GetUIState() == Expected;
	const bool bGameplay = Expected == EFactoryUIState::Gameplay;
	const bool bMode = PC->GetInputModeName() == (bGameplay ? TEXT("GameOnly") : TEXT("GameAndUI"));
	const bool bCursor = PC->IsInputCursorVisible() == !bGameplay;
	const int32 Panels = PC->CountVisibleUIPanels();
	const bool bPanels = Panels <= 1 &&
	                     (Expected == EFactoryUIState::Gameplay || Expected == EFactoryUIState::BuildMode
	                          ? Panels == 0
	                          : Panels == 1);
	const bool bBuild = (Expected == EFactoryUIState::BuildMode) == PC->IsBuildCameraActive();
	const bool bOk = bUiState && bMode && bCursor && bPanels && bBuild;
	UE_LOG(LogWorldS30, Display,
	       TEXT("[S30][TEST] %s state=%s expect=%s mode=%s cursor=%d panels=%d build=%d => %s | %s"),
	       Tag, *PC->GetUIStateName(), S30StateName(Expected),
	       *PC->GetInputModeName(), PC->IsInputCursorVisible() ? 1 : 0, Panels,
	       PC->IsBuildCameraActive() ? 1 : 0, bOk ? TEXT("PASS") : TEXT("FAIL"),
	       *PC->GetUIStateSnapshot());
	return bOk;
}

void S30ResetUI(AFactoryPlayerController* PC)
{
	if (PC == nullptr)
	{
		return;
	}
	if (PC->IsMenuOpen())
	{
		PC->CloseMenu();
	}
	PC->CloseHelp();
	if (PC->IsBuildCameraActive())
	{
		PC->LeaveBuildCamera();
	}
	if (UFactoryHUDWidget* Hud = PC->GetHudWidget())
	{
		Hud->SetInventoryOpen(false);
		Hud->CloseTechTree();
		Hud->CloseMachinePanel();
	}
	PC->SyncInputMode();
}

AFactorySceneLighting* FindS30Lighting(UWorld* World);


// ---------------------------------------------------------------------------
// world.s30test
// ---------------------------------------------------------------------------
enum class ES30ActionKind : uint8
{
	Reset,
	InjectV,
	InjectTab,
	InjectEsc,
	InjectF1,
	OpenPauseMenu,
	CheckRounds,
};

struct FS30Action
{
	ES30ActionKind Kind = ES30ActionKind::Reset;
	EFactoryUIState Expected = EFactoryUIState::Gameplay;
	const TCHAR* Tag = TEXT("");
	/** H 从菜单打开：额外验证菜单仍在但被隐藏、仅 1 个面板。 */
	bool bCheckMenuHidden = false;
	/** 20 轮连续切换：轮次/阶段（0=V,1=Tab,2=Esc）。 */
	int32 RoundIndex = INDEX_NONE;
	int32 RoundPhase = INDEX_NONE;
};

struct FS30TestState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	TArray<FS30Action> Actions;
	int32 ActionIndex = 0;
	int32 FirstRoundActionIndex = INDEX_NONE;
	int32 TransitionBaseline = 0;
	bool bRoundBaselineSet = false;
	bool bHasPending = false;
	bool bPendingCheckMenuHidden = false;
	EFactoryUIState PendingExpected = EFactoryUIState::Gameplay;
	FString PendingTag;
	double PendingCheckSeconds = 0.0;
	double StartSeconds = 0.0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	bool bDone = false;
	int32 Pass = 0;
	int32 Fail = 0;
	FString FailList;
	int32 Rounds = 0;
	bool bCurrentRoundOk = false;
	bool bActionsBuilt = false;
};

FString S30LightingLine(const AFactorySceneLighting* Lighting)
{
	return Lighting != nullptr
	           ? FString::Printf(TEXT("exp=%.2fEV sun=%.1f fill=%.2f hdriSky=%.2f"), Lighting->ExposureBias,
	                             Lighting->SunIntensity, Lighting->FillLightIntensity, Lighting->HdriSkyIntensity)
	           : FString(TEXT("none"));
}

/** 曝光滑条走 S22 Preview 路径（= 真拖动），验证同帧改到场景后处理，再恢复原值。 */
void S30RunExposureChecks(FS30TestState& State, AFactoryPlayerController* PC, UWorld* World)
{
	AFactorySceneLighting* Lighting = FindS30Lighting(World);
	const FFactorySettingsData Saved = FactorySettings::Get();
	FFactorySettingsData Edit = Saved;
	Edit.Exposure = 75;
	FactorySettings::Preview(Edit, PC);
	const float ExpectedEV = FactorySettings::ExposureEV(75);
	const bool bLive = Lighting != nullptr &&
	                   FMath::IsNearlyEqual(Lighting->ExposureBias, ExpectedEV, 0.01f) &&
	                   FactorySettings::Get().Exposure == 75;
	S30Check(State.Pass, State.Fail, State.FailList, TEXT("exposure_slider_live"), bLive,
	         FString::Printf(TEXT("lighting=%s expectedEV=%.2f setting=%d"), *S30LightingLine(Lighting),
	                         ExpectedEV, FactorySettings::Get().Exposure));
	FactorySettings::Preview(Saved, PC);
	const bool bRestored =
	    Lighting != nullptr &&
	    FMath::IsNearlyEqual(Lighting->ExposureBias, FactorySettings::ExposureEV(Saved.Exposure), 0.01f);
	S30Check(State.Pass, State.Fail, State.FailList, TEXT("exposure_slider_restore"), bRestored,
	         FString::Printf(TEXT("lighting=%s saved=%d"), *S30LightingLine(Lighting), Saved.Exposure));
}

TSharedPtr<FS30TestState> GS30TestState;
FTSTicker::FDelegateHandle GS30TestTicker;

void S30BuildActions(FS30TestState& State)
{
	auto Add = [&State](ES30ActionKind Kind, EFactoryUIState Expected, const TCHAR* Tag)
	{
		FS30Action Action;
		Action.Kind = Kind;
		Action.Expected = Expected;
		Action.Tag = Tag;
		State.Actions.Add(Action);
	};
	Add(ES30ActionKind::Reset, EFactoryUIState::Gameplay, TEXT("restart_clean"));
	Add(ES30ActionKind::InjectV, EFactoryUIState::BuildMode, TEXT("state_v_open"));
	Add(ES30ActionKind::InjectV, EFactoryUIState::Gameplay, TEXT("state_v_close"));
	Add(ES30ActionKind::InjectTab, EFactoryUIState::Inventory, TEXT("state_tab_open"));
	Add(ES30ActionKind::InjectTab, EFactoryUIState::Gameplay, TEXT("state_tab_close"));
	// 建造中 Tab：必须退出建造 + 只开背包，不允许叠加。
	Add(ES30ActionKind::InjectV, EFactoryUIState::BuildMode, TEXT("build_before_tab"));
	Add(ES30ActionKind::InjectTab, EFactoryUIState::Inventory, TEXT("build_then_tab"));
	Add(ES30ActionKind::InjectEsc, EFactoryUIState::Gameplay, TEXT("esc_inventory"));
	// 背包中 V：必须关背包再进建造，不允许叠加。
	Add(ES30ActionKind::InjectTab, EFactoryUIState::Inventory, TEXT("tab_before_v"));
	Add(ES30ActionKind::InjectV, EFactoryUIState::BuildMode, TEXT("inventory_then_v"));
	Add(ES30ActionKind::InjectEsc, EFactoryUIState::Gameplay, TEXT("esc_build"));
	Add(ES30ActionKind::InjectF1, EFactoryUIState::Help, TEXT("state_help_open"));
	Add(ES30ActionKind::InjectF1, EFactoryUIState::Gameplay, TEXT("state_help_close"));
	Add(ES30ActionKind::OpenPauseMenu, EFactoryUIState::Menu, TEXT("state_menu_open"));
	{
		FS30Action HelpOverMenu;
		HelpOverMenu.Kind = ES30ActionKind::InjectF1;
		HelpOverMenu.Expected = EFactoryUIState::Help;
		HelpOverMenu.Tag = TEXT("help_over_menu");
		HelpOverMenu.bCheckMenuHidden = true;
		State.Actions.Add(HelpOverMenu);
	}
	Add(ES30ActionKind::InjectEsc, EFactoryUIState::Menu, TEXT("esc_help_back_to_menu"));
	Add(ES30ActionKind::InjectEsc, EFactoryUIState::Gameplay, TEXT("esc_menu_resume"));

	State.FirstRoundActionIndex = State.Actions.Num();
	for (int32 Round = 0; Round < 20; ++Round)
	{
		FS30Action V;
		V.Kind = ES30ActionKind::InjectV;
		V.Expected = EFactoryUIState::BuildMode;
		V.Tag = TEXT("round_v");
		V.RoundIndex = Round;
		V.RoundPhase = 0;
		State.Actions.Add(V);
		FS30Action Tab;
		Tab.Kind = ES30ActionKind::InjectTab;
		Tab.Expected = EFactoryUIState::Inventory;
		Tab.Tag = TEXT("round_tab");
		Tab.RoundIndex = Round;
		Tab.RoundPhase = 1;
		State.Actions.Add(Tab);
		FS30Action Esc;
		Esc.Kind = ES30ActionKind::InjectEsc;
		Esc.Expected = EFactoryUIState::Gameplay;
		Esc.Tag = TEXT("round_esc");
		Esc.RoundIndex = Round;
		Esc.RoundPhase = 2;
		State.Actions.Add(Esc);
	}
	Add(ES30ActionKind::CheckRounds, EFactoryUIState::Gameplay, TEXT("switch_20_rounds"));
	State.bActionsBuilt = true;
}

bool TickS30Test(float DeltaSeconds)
{
	FS30TestState* State = GS30TestState.Get();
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
		State->PC = FindS30PC(World);
	}
	AFactoryPlayerController* PC = State->PC.Get();
	const double Now = FPlatformTime::Seconds();
	if (PC == nullptr || PC->GetHudWidget() == nullptr)
	{
		if (Now - State->StartSeconds > 20.0)
		{
			S30Check(State->Pass, State->Fail, State->FailList, TEXT("ui_ready"), false,
			         TEXT("PC/HUD not ready in 20s"));
			State->bDone = true;
			if (State->bAutoQuit)
			{
				FPlatformMisc::RequestExitWithStatus(true, 1, TEXT("world.s30test"));
			}
		}
		return true;
	}
	if (State->StartSeconds <= 0.0)
	{
		State->StartSeconds = Now;
	}

	// 真实按键在下一帧才由 PlayerInput 分发，所以动作与断言分两个 ticker tick。
	if (State->bHasPending)
	{
		if (Now < State->PendingCheckSeconds)
		{
			return true;
		}
		const FS30Action& Action = State->Actions[State->ActionIndex];
		const bool bOk = S30AssertState(PC, State->PendingExpected, *State->PendingTag);
		if (Action.bCheckMenuHidden)
		{
			const bool bMenuStillOpen = PC->IsMenuOpen();
			const bool bMenuHidden = PC->GetMenuWidget() != nullptr &&
			                         PC->GetMenuWidget()->GetVisibility() == ESlateVisibility::Collapsed;
			S30Check(State->Pass, State->Fail, State->FailList, TEXT("help_over_menu_single_panel"),
			         bOk && bMenuStillOpen && bMenuHidden && PC->CountVisibleUIPanels() == 1,
			         FString::Printf(TEXT("menuOpen=%d menuHidden=%d panels=%d"),
			                         bMenuStillOpen ? 1 : 0, bMenuHidden ? 1 : 0,
			                         PC->CountVisibleUIPanels()));
		}
		if (Action.RoundIndex != INDEX_NONE)
		{
			if (Action.RoundPhase == 0)
			{
				State->bCurrentRoundOk = bOk;
			}
			else
			{
				State->bCurrentRoundOk = State->bCurrentRoundOk && bOk;
			}
			if (Action.RoundPhase == 2)
			{
				S30Check(State->Pass, State->Fail, State->FailList, TEXT("switch_round"),
				         State->bCurrentRoundOk,
				         FString::Printf(TEXT("round=%d panels=%d state=%s transitions=%d"),
				                         Action.RoundIndex, PC->CountVisibleUIPanels(),
				                         *PC->GetUIStateName(), PC->GetUIStateTransitionCount()));
				if (State->bCurrentRoundOk)
				{
					++State->Rounds;
				}
			}
		}
		else
		{
			S30Check(State->Pass, State->Fail, State->FailList, *State->PendingTag, bOk,
			         PC->GetUIStateSnapshot());
		}
		State->bHasPending = false;
		++State->ActionIndex;
		State->NextStepSeconds = Now + 0.08;
		return true;
	}

	if (Now < State->NextStepSeconds)
	{
		return true;
	}
	if (!State->bActionsBuilt)
	{
		S30BuildActions(*State);
	}
	if (!State->Actions.IsValidIndex(State->ActionIndex))
	{
		UE_LOG(LogWorldS30, Display, TEXT("[S30][TEST] final: %s"), *PC->GetUIStateSnapshot());
		UE_LOG(LogWorldS30, Display, TEXT("[S30][TEST] RESULT: %s (%d checks, pass=%d fail=%d%s)"),
		       State->Fail == 0 ? TEXT("PASS") : TEXT("FAIL"), State->Pass + State->Fail, State->Pass,
		       State->Fail,
		       State->Fail == 0 ? TEXT("") : *FString::Printf(TEXT(", failures=%s"), *State->FailList));
		State->bDone = true;
		if (State->bAutoQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExitWithStatus(true, State->Fail == 0 ? 0 : 1,
			                                    TEXT("world.s30test"));
		}
		return false;
	}

	if (State->ActionIndex == State->FirstRoundActionIndex && !State->bRoundBaselineSet)
	{
		State->TransitionBaseline = PC->GetUIStateTransitionCount();
		State->bRoundBaselineSet = true;
	}

	const FS30Action& Action = State->Actions[State->ActionIndex];
	switch (Action.Kind)
	{
	case ES30ActionKind::Reset:
		S30ResetUI(PC);
		S30RunExposureChecks(*State, PC, World);
		break;
	case ES30ActionKind::InjectV:
		S30InjectKey(PC, EKeys::V);
		break;
	case ES30ActionKind::InjectTab:
		S30InjectKey(PC, EKeys::Tab);
		break;
	case ES30ActionKind::InjectEsc:
		S30InjectKey(PC, EKeys::Escape);
		break;
	case ES30ActionKind::InjectF1:
		S30InjectKey(PC, EKeys::H);  // 键位改造：帮助键由 F1 改为 H
		break;
	case ES30ActionKind::OpenPauseMenu:
		PC->OpenPauseMenu();
		break;
	case ES30ActionKind::CheckRounds:
	{
		const int32 Transitions = PC->GetUIStateTransitionCount() - State->TransitionBaseline;
		S30Check(State->Pass, State->Fail, State->FailList, TEXT("switch_20_rounds"), State->Rounds == 20,
		         FString::Printf(TEXT("rounds=%d (expect 20)"), State->Rounds));
		S30Check(State->Pass, State->Fail, State->FailList, TEXT("switch_20_transitions"),
		         Transitions == 60,
		         FString::Printf(TEXT("transitions=%d (expect 60; no extra Gameplay<->panel hops)"),
		                         Transitions));
		++State->ActionIndex;
		State->NextStepSeconds = Now + 0.1;
		return true;
	}
	default:
		break;
	}

	State->bHasPending = true;
	State->bPendingCheckMenuHidden = Action.bCheckMenuHidden;
	State->PendingExpected = Action.Expected;
	State->PendingTag = Action.Tag;
	State->PendingCheckSeconds = Now + 0.18;
	return true;
}

// ---------------------------------------------------------------------------
// world.s30shot
// ---------------------------------------------------------------------------
struct FS30ShotState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	int32 Step = 0;
	int32 ShotCount = 0;
	double StartSeconds = 0.0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	bool bPrepared = false;
	int32 ExposureIndex = 0;
};

TSharedPtr<FS30ShotState> GS30ShotState;
FTSTicker::FDelegateHandle GS30ShotTicker;

const float S30ExposureVariants[3] = {9.0f, 10.0f, 11.0f};

void S30TakeScreenshot(const FString& Name)
{
	const FString Directory =
	    FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S30"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS30, Display, TEXT("[S30][SHOT] requested %s"), *Path);
}

AFactorySceneLighting* FindS30Lighting(UWorld* World)
{
	if (World == nullptr)
	{
		return nullptr;
	}
	for (TActorIterator<AFactorySceneLighting> It(World); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

bool TickS30Shot(float DeltaSeconds)
{
	FS30ShotState* State = GS30ShotState.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		GS30ShotState.Reset();
		return false;
	}
	if (State->PC.Get() == nullptr)
	{
		State->PC = FindS30PC(World);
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
			UE_LOG(LogWorldS30, Error, TEXT("[S30][SHOT] not ready: PC/HUD missing"));
			State->Step = 99;
			State->NextStepSeconds = Now + 0.1;
		}
		return true;
	}
	if (!State->bPrepared)
	{
		State->StartSeconds = Now;
		S30ResetUI(PC);
		Hud->DismissWelcome();
		Hud->RefreshFromSimulation();
		State->bPrepared = true;
		UE_LOG(LogWorldS30, Display, TEXT("[S30][SHOT] ready: %s"), *PC->GetUIStateSnapshot());
		// 等开局的「场景就绪」/欢迎提示走完（S27 的截图注释同样要求），保证与 S28pkg 同机位时
		// 只有 HUD 常驻信息，没有启动 toast。
		State->NextStepSeconds = Now + 5.2;
		return true;
	}

	switch (State->Step)
	{
	case 0:
		// 1) 提亮后的默认场景（与 S28pkg 的 S27_hud 同机位：出生点第一人称）。
		S30TakeScreenshot(TEXT("S30_04_bright_scene"));
		++State->ShotCount;
		State->Step = 1;
		State->NextStepSeconds = Now + 1.0;
		return true;
	case 1:
		PC->EnterBuildCamera();
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldS30, Display, TEXT("[S30][SHOT] build: state=%s"), *PC->GetUIStateSnapshot());
		State->Step = 2;
		// 进入建造会触发一次引导 toast；等它走完再拍，截图只保留建造提示/建造栏/HUD。
		State->NextStepSeconds = Now + 4.5;
		return true;
	case 2:
		S30TakeScreenshot(TEXT("S30_01_build"));
		++State->ShotCount;
		State->Step = 3;
		State->NextStepSeconds = Now + 0.9;
		return true;
	case 3:
		// 建造中按 Tab：退出建造并开背包（冲突路径 1）。
		PC->ToggleInventory();
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldS30, Display, TEXT("[S30][SHOT] inventory: state=%s"), *PC->GetUIStateSnapshot());
		State->Step = 4;
		State->NextStepSeconds = Now + 0.9;
		return true;
	case 4:
		S30TakeScreenshot(TEXT("S30_02_inventory"));
		++State->ShotCount;
		State->Step = 5;
		State->NextStepSeconds = Now + 0.7;
		return true;
	case 5:
		// 背包中按 V（关背包进建造），再按 Tab（退建造开背包）：连续冲突切换后的正确状态。
		PC->ToggleBuildCamera();
		PC->ToggleInventory();
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldS30, Display, TEXT("[S30][SHOT] conflict_after: state=%s"),
		       *PC->GetUIStateSnapshot());
		State->Step = 6;
		State->NextStepSeconds = Now + 0.6;
		return true;
	case 6:
		S30TakeScreenshot(TEXT("S30_03_conflict_after"));
		++State->ShotCount;
		State->Step = 7;
		State->NextStepSeconds = Now + 0.8;
		return true;
	case 7:
	{
		// 曝光对比：同机位、同光照，仅改 ExposureBias。
		S30ResetUI(PC);
		State->ExposureIndex = 0;
		State->Step = 8;
		State->NextStepSeconds = Now + 0.8;
		return true;
	}
	case 8:
	{
		if (State->ExposureIndex >= 3)
		{
			UE_LOG(LogWorldS30, Display, TEXT("[S30][SHOT] done shots=%d"), State->ShotCount);
			State->Step = 99;
			State->NextStepSeconds = Now + 0.3;
			return true;
		}
		AFactorySceneLighting* Lighting = FindS30Lighting(World);
		if (Lighting == nullptr)
		{
			UE_LOG(LogWorldS30, Warning, TEXT("[S30][SHOT] no scene lighting for exposure sweep"));
			State->Step = 99;
			State->NextStepSeconds = Now + 0.3;
			return true;
		}
		Lighting->ExposureBias = S30ExposureVariants[State->ExposureIndex];
		Lighting->ReapplyLook();
		UE_LOG(LogWorldS30, Display, TEXT("[S30][SHOT] exposure EV=%.1f"),
		       S30ExposureVariants[State->ExposureIndex]);
		State->Step = 9;
		State->NextStepSeconds = Now + 0.8;
		return true;
	}
	case 9:
	{
		S30TakeScreenshot(FString::Printf(TEXT("S30_exp_%s"), State->ExposureIndex == 0
		                                                          ? TEXT("A_9EV")
		                                                          : (State->ExposureIndex == 1
		                                                                 ? TEXT("B_10EV")
		                                                                 : TEXT("C_11EV"))));
		++State->ShotCount;
		++State->ExposureIndex;
		State->Step = 8;
		State->NextStepSeconds = Now + 0.9;
		return true;
	}
	default:
		if (State->bAutoQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.s30shot"));
		}
		return false;
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GS30TestCommand(
    TEXT("world.s30test"),
    TEXT("S30: verify the five-state UI machine (V/Tab/Esc/H, no overlapping panels, input mode) "
         "and 20 conflict-switch rounds. Usage: world.s30test [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr || GS30TestState.IsValid())
	        {
		        return;
	        }
	        TSharedPtr<FS30TestState> State = MakeShared<FS30TestState>();
	        State->World = World;
	        State->bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
	        GS30TestState = State;
	        if (GS30TestTicker.IsValid())
	        {
		        FTSTicker::GetCoreTicker().RemoveTicker(GS30TestTicker);
	        }
	        GS30TestTicker =
	            FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS30Test), 0.1f);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS30ShotCommand(
    TEXT("world.s30shot"),
    TEXT("S30: 4 x 1080p UI/brightness screenshots + 3 exposure comparison shots. "
         "Usage: world.s30shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr || GS30ShotState.IsValid())
	        {
		        return;
	        }
	        TSharedPtr<FS30ShotState> State = MakeShared<FS30ShotState>();
	        State->World = World;
	        State->bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
	        GS30ShotState = State;
	        if (GS30ShotTicker.IsValid())
	        {
		        FTSTicker::GetCoreTicker().RemoveTicker(GS30ShotTicker);
	        }
	        GS30ShotTicker =
	            FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS30Shot), 0.05f);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS30UiCommand(
    TEXT("world.s30ui"),
    TEXT("S30: print the current UI state machine snapshot."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        const AFactoryPlayerController* PC = FindS30PC(World);
	        if (PC == nullptr)
	        {
		        UE_LOG(LogWorldS30, Warning, TEXT("[S30] world.s30ui: no AFactoryPlayerController"));
		        return;
	        }
	        UE_LOG(LogWorldS30, Display, TEXT("[S30] %s"), *PC->GetUIStateSnapshot());
        }));
