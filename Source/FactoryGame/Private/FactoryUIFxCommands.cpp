// world - S51 UI 特效验收命令。
//
//   world.uifx [set 0-3 | cycle | reduce 0/1 | alert [r g b] | boot | wipe | status]
//   world.uifxshot [Prefix] [AutoQuit]
//
// uifxshot 用核心 Ticker 跑一条固定时间线（不受暂停影响），依次截：
//   01 主菜单（全屏特效已关闭：只有静态界面）
//   02 转场 wipe（已停用：等同主菜单）
//   03 设置页（打字机自检行 + UI 特效档位行）
//   04 HUD（toast 打字机）
//   05 背包（面板 boot-in 完成态）
//   06 科技树（节点常态）
// 图片写到 Saved/Screenshots/S51/，日志在 Saved/Logs。
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/Paths.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "UnrealClient.h"
#include "Containers/Ticker.h"

#include "FactoryHUDWidget.h"
#include "FactoryMenuWidget.h"
#include "FactoryPlayerController.h"
#include "FactoryUIEffects.h"
#include "FactoryUITheme.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldUIFxCmd, Log, All);

namespace
{
AFactoryPlayerController* FindFxPC(UWorld* World)
{
	return World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController()) : nullptr;
}

UWorld* FindFxGameWorld()
{
	if (GEngine == nullptr)
	{
		return nullptr;
	}
	for (const FWorldContext& Context : GEngine->GetWorldContexts())
	{
		UWorld* World = Context.World();
		if (World != nullptr && World->WorldType == EWorldType::Game && World->HasBegunPlay())
		{
			return World;
		}
	}
	return nullptr;
}

FString S51ShotDirectory()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S51"));
}

void RequestFxShot(const FString& Path)
{
	UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] shot -> %s"), *Path);
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
}

void HandleUIFxCommand(const TArray<FString>& Args, UWorld* World)
{
	(void)World;
	const FString Sub = Args.Num() > 0 ? Args[0].ToLower() : TEXT("status");

	if (Sub == TEXT("status") || Args.Num() == 0)
	{
		UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] %s layers=%d"),
		       *FactoryUI::Fx::SummaryLine(), UFactoryUIEffectLayer::GetLiveLayerCount());
		return;
	}
	if (Sub == TEXT("set") && Args.Num() >= 2)
	{
		const int32 Value = FMath::Clamp(FCString::Atoi(*Args[1]), 0, 3);
		FactoryUI::Fx::SetLevel(static_cast<FactoryUI::EUIFxLevel>(Value));
		UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] %s"), *FactoryUI::Fx::SummaryLine());
		return;
	}
	if (Sub == TEXT("cycle"))
	{
		FactoryUI::Fx::CycleLevel(Args.Num() >= 2 ? FCString::Atoi(*Args[1]) : 1);
		UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] %s"), *FactoryUI::Fx::SummaryLine());
		return;
	}
	if (Sub == TEXT("reduce") && Args.Num() >= 2)
	{
		FactoryUI::Fx::SetReduceMotion(FCString::Atoi(*Args[1]) != 0);
		UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] %s"), *FactoryUI::Fx::SummaryLine());
		return;
	}
	if (Sub == TEXT("alert"))
	{
		FLinearColor Color(1.0f, 0.24f, 0.50f, 1.0f);
		if (Args.Num() >= 4)
		{
			Color = FLinearColor(FCString::Atof(*Args[1]), FCString::Atof(*Args[2]),
			                     FCString::Atof(*Args[3]), 1.0f);
		}
		UFactoryUIEffectLayer::AlertAll(Color, 1.4f);
		UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] alert broadcast (layers=%d)"),
		       UFactoryUIEffectLayer::GetLiveLayerCount());
		return;
	}
	if (Sub == TEXT("boot"))
	{
		UFactoryUIEffectLayer::BootAll(0.9f);
		return;
	}
	if (Sub == TEXT("wipe"))
	{
		UFactoryUIEffectLayer::WipeAll(0.55f);
		return;
	}
	UE_LOG(LogWorldUIFxCmd, Warning,
	       TEXT("[S51] world.uifx: unknown '%s' (set N | cycle | reduce 0/1 | alert [r g b] | boot | wipe | status)"),
	       *Sub);
}

/** 固定时间线的特效验收截图（核心 Ticker，不受 Pause 影响）。 */
void HandleUIFxShotCommand(const TArray<FString>& Args, UWorld* World)
{
	const FString Prefix = Args.Num() > 0 ? Args[0] : TEXT("S51");
	const bool bAutoQuit = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : true;
	const FString Dir = S51ShotDirectory();

	struct FState
	{
		double Start = 0.0;
		int32 Step = 0;
		bool bArmed = false;
		bool bAutoQuit = true;
		// 已请求、但文件还没落地的截图：等它出现再推进时间线，避免低帧率下
		// 「请求截图」和下一步（例如 CancelWipe）挤进同一帧，把要拍的东西提前撤掉。
		FString WaitFile;
		TWeakObjectPtr<UWorld> World;
	};
	TSharedPtr<FState> State = MakeShared<FState>();
	State->bAutoQuit = bAutoQuit;
	State->World = World;
	UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] world.uifxshot: prefix=%s autoQuit=%d %s"), *Prefix,
	       bAutoQuit ? 1 : 0, *FactoryUI::Fx::SummaryLine());

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
	    [State, Dir, Prefix](float) -> bool
	    {
	        UWorld* W = State->World.Get();
	        if (W == nullptr)
	        {
	            W = FindFxGameWorld();
	            State->World = W;
	        }
	        AFactoryPlayerController* P = FindFxPC(W);
	        if (P == nullptr)
	        {
	            return true;
	        }
	        if (!State->bArmed)
	        {
	            State->bArmed = true;
	            State->Start = FPlatformTime::Seconds();
	            State->Step = 0;
	            P->OpenMainMenu();
	            UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] shot timeline armed"));
	            return true;
	        }

	        const double Elapsed = FPlatformTime::Seconds() - State->Start;
	        // 上一张截图还没写盘：先等它，保证每次过渡都发生在「照片已经拍下」之后。
	        if (!State->WaitFile.IsEmpty())
	        {
	            if (FPaths::FileExists(State->WaitFile))
	            {
	                State->WaitFile.Empty();
	            }
	            else
	            {
	                return true;
	            }
	        }
	        UFactoryHUDWidget* Hud = P->GetHudWidget();
	        const FString Base = FPaths::Combine(Dir, Prefix);

	        const auto Fire = [&Base, &State](const TCHAR* Kind)
	        {
	            const FString Path = Base + TEXT("_") + Kind + TEXT(".png");
	            State->WaitFile = Path;
	            RequestFxShot(Path);
	        };

	        switch (State->Step)
	        {
	        case 0:
	            if (Elapsed >= 0.22)
	            {
	                // 开场色卡闪屏已移除：不再拍 00_intro，直接等主菜单演出长好。
	                State->Step = 1;
	            }
	            break;
	        case 1:
	            if (Elapsed >= 3.20)
	            {
	                Fire(TEXT("01_menu"));
	                State->Step = 20;
	            }
	            break;
	        case 20:
	            if (Elapsed >= 3.40)
	            {
	                // S51h2：悬停爆散验收——在「开始游戏」按钮矩形上播一次爆散，0.12 s 后截 01b_burst。
	                UFactoryUIEffectLayer::BurstAllAt(FVector2D(117.0f, 446.0f), FVector2D(391.0f, 56.0f),
	                                                  FactoryUI::ColorTitlePlate, 0.30f);
	                State->Step = 21;
	            }
	            break;
	        case 21:
	            if (Elapsed >= 3.52)
	            {
	                Fire(TEXT("01b_burst"));
	                State->Step = 2;
	            }
	            break;
	        case 2:
	            if (Elapsed >= 3.90)
	            {
	                UFactoryUIEffectLayer::WipeAll(2.40f);
	                State->Step = 3;
	            }
	            break;
	        case 3:
	            if (Elapsed >= 4.55)
	            {
	                Fire(TEXT("02_wipe"));
	                State->Step = 4;
	            }
	            break;
	        case 4:
	            if (Elapsed >= 6.00)
	            {
	                UFactoryUIEffectLayer::CancelWipeAll();
	                P->OpenSettingsMenu();
	                // 设置页第 5 个分类「界面」才有 UI 特效/减少动效两行，截图直接切过去。
	                if (UFactoryMenuWidget* Menu = P->GetMenuWidget())
	                {
	                    Menu->SelectSettingsCategory(4);
	                }
	                State->Step = 5;
	            }
	            break;
	        case 5:
	            if (Elapsed >= 8.00)
	            {
	                Fire(TEXT("03_settings"));
	                State->Step = 6;
	            }
	            break;
	        case 6:
	            if (Elapsed >= 8.60)
	            {
	                P->CloseMenu();
	                State->Step = 7;
	            }
	            break;
	        case 7:
	            if (Elapsed >= 11.20)
	            {
	                if (Hud != nullptr)
	                {
	                    Hud->DismissWelcome();
	                    Hud->ShowToast(TEXT("产线 SC-07 电力波动 · 已自动限流"), 4.f);
	                }
	                UFactoryUIEffectLayer::AlertAll(FLinearColor(1.0f, 0.24f, 0.50f, 1.0f), 1.8f);
	                State->Step = 8;
	            }
	            break;
	        case 8:
	            if (Elapsed >= 11.70)
	            {
	                Fire(TEXT("04_hud"));
	                State->Step = 9;
	            }
	            break;
	        case 9:
	            if (Elapsed >= 12.00)
	            {
	                if (Hud != nullptr)
	                {
	                    Hud->SetInventoryOpen(true);
	                    P->SyncInputMode();
	                }
	                State->Step = 10;
	            }
	            break;
	        case 10:
	            if (Elapsed >= 14.00)
	            {
	                Fire(TEXT("05_inventory"));
	                State->Step = 11;
	            }
	            break;
	        case 11:
	            if (Elapsed >= 14.40)
	            {
	                if (Hud != nullptr)
	                {
	                    Hud->SetInventoryOpen(false);
	                    Hud->OpenTechTree();
	                    P->SyncInputMode();
	                }
	                State->Step = 12;
	            }
	            break;
	        case 12:
	            if (Elapsed >= 16.40)
	            {
	                Fire(TEXT("06_tech"));
	                State->Step = 13;
	            }
	            break;
	        case 13:
	            if (Elapsed >= 17.40)
	            {
	                UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] uifxshot done: %s"), *Dir);
	                GLog->Flush();
	                if (State->bAutoQuit)
	                {
	                    FPlatformMisc::RequestExit(true, TEXT("world.uifxshot"));
	                }
	                return false;
	            }
	            break;
	        default:
	            return false;
	        }
	        return true;
	    }));
}
void HandleUIFxShotWideCommand(const TArray<FString>& Args, UWorld* World)
{
	(void)World;
	const bool bAutoQuit = Args.Num() < 2 || Args[1] != TEXT("0");
	const FString Dir = S51ShotDirectory();
	struct FWideState
	{
		int32 Step = 0;
		double Elapsed = 0.0;
		double MenuSeenAt = -1.0; // 主菜单首次可见的时刻（等开机演出稳定）
		bool bAutoQuit = true;
		FString Dir;
	};
	TSharedPtr<FWideState> State = MakeShared<FWideState>();
	State->bAutoQuit = bAutoQuit;
	State->Dir = Dir;
	UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] uifxshot2 start: %s autoQuit=%d"), *Dir, bAutoQuit ? 1 : 0);

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([State](float DeltaTime) -> bool
	{
		State->Elapsed += DeltaTime;
		UWorld* World = FindFxGameWorld();
		AFactoryPlayerController* PC = FindFxPC(World);
		if (PC == nullptr)
		{
			return true;
		}
		auto Fire = [&State](const TCHAR* Name)
		{
			RequestFxShot(FPaths::Combine(State->Dir, FString::Printf(TEXT("S51_%s.png"), Name)));
		};
		switch (State->Step)
		{
			case 0:
				if (PC->IsMenuOpen())
				{
					if (State->MenuSeenAt < 0.0)
					{
						State->MenuSeenAt = State->Elapsed;
					}
					// 开场色卡闪屏已移除：仍等主菜单开机揭开/标题故障稳定再开存档页，避免拍到转场中途。
					if (State->Elapsed - State->MenuSeenAt >= 2.20)
					{
						PC->OpenSaveMenu();
						State->Step = 1;
						State->Elapsed = 0.0;
					}
				}
				break;
			case 1:
				if (State->Elapsed >= 1.40) { Fire(TEXT("07_save")); State->Step = 2; State->Elapsed = 0.0; }
				break;
			case 2:
				if (State->Elapsed >= 0.50) { PC->CloseMenu(); PC->OpenPauseMenu(); State->Step = 3; State->Elapsed = 0.0; }
				break;
			case 3:
				if (State->Elapsed >= 1.20) { Fire(TEXT("08_pause")); State->Step = 4; State->Elapsed = 0.0; }
				break;
			case 4:
				if (State->Elapsed >= 0.50) { PC->CloseMenu(); PC->ToggleHelp(); State->Step = 5; State->Elapsed = 0.0; }
				break;
			case 5:
				if (State->Elapsed >= 1.00) { Fire(TEXT("09_help")); State->Step = 6; State->Elapsed = 0.0; }
				break;
			case 6:
				if (State->Elapsed >= 0.50) { PC->CloseHelp(); PC->ConsoleCommand(TEXT("world.galaxy map"), false); State->Step = 7; State->Elapsed = 0.0; }
				break;
			case 7:
				if (State->Elapsed >= 2.00) { Fire(TEXT("10_galaxy")); State->Step = 8; State->Elapsed = 0.0; }
				break;
			case 8:
				if (State->Elapsed >= 0.60) { PC->ConsoleCommand(TEXT("world.galaxy close"), false); State->Step = 9; State->Elapsed = 0.0; }
				break;
			case 9:
				if (State->Elapsed >= 0.50) { PC->ConsoleCommand(TEXT("world.orbit"), false); State->Step = 10; State->Elapsed = 0.0; }
				break;
			case 10:
				if (State->Elapsed >= 2.30) { Fire(TEXT("11_orbit")); State->Step = 11; State->Elapsed = 0.0; }
				break;
			case 11:
				if (State->Elapsed >= 0.60) { PC->ConsoleCommand(TEXT("world.orbit close"), false); State->Step = 12; State->Elapsed = 0.0; }
				break;
			case 12:
				if (State->Elapsed >= 0.80)
				{
					UE_LOG(LogWorldUIFxCmd, Display, TEXT("[S51] uifxshot2 done: %s"), *State->Dir);
					GLog->Flush();
					if (State->bAutoQuit)
					{
						FPlatformMisc::RequestExit(true, TEXT("world.uifxshot2"));
					}
					return false;
				}
				break;
			default:
				return false;
		}
		return true;
	}));
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GUIFxCommand(
    TEXT("world.uifx"),
    TEXT("S51: UI effect level / reduce-motion / one-shot effects. Usage: world.uifx [set 0-3 | cycle [d] | reduce 0/1 | alert [r g b] | boot | wipe | status]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleUIFxCommand));

static FAutoConsoleCommandWithWorldAndArgs GUIFxShotCommand(
    TEXT("world.uifxshot"),
    TEXT("S51: 6-shot UI effect acceptance run (menu/wipe/settings/HUD/inventory/tech). Usage: world.uifxshot [Prefix] [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleUIFxShotCommand));

static FAutoConsoleCommandWithWorldAndArgs GUIFxShotWideCommand(
    TEXT("world.uifxshot2"),
    TEXT("S51: wide title-plate acceptance run (save/pause/help/galaxy/orbit). Usage: world.uifxshot2 [Prefix] [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleUIFxShotWideCommand));
