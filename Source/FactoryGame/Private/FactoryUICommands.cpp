// world - S10.2 UI 验收命令：科技树 / 机器面板 / 点击研究 / 1080p 截图。
//
// 这些命令只驱动 UI（不推进模拟、不写存档），用于窗口化/离屏验收：
//   world.uitree [1|0]          打开/关闭科技树（无参数 = 切换）
//   world.uimachine [X Y]       打开鼠标/玩家附近机器面板；带坐标则指定地块
//   world.uiclick <techKey>     打开科技树并点击该节点（走真实命中→研究路径）
//   world.uishot [Prefix] [AutoQuit]  约 6 秒：科技树→截图→机器面板→截图→HUD→截图→退出
//
// S11 追加（8 台工厂变体 + 全量科技树）：
//   world.s11verify             逐台检查 8 个建造项：DefId/ItemId/kind/锁定→解锁/可跑配方数
//   world.s11shots [Prefix]     两张 1080p 截图：建造栏（T2 机器 + 锁定）+ 科技树（50 节点）
//
// 截图写到 Saved/Screenshots/S10.2/S10.2_<kind>.png（S11 写到 Saved/Screenshots/S11/）。
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/Paths.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "UnrealClient.h"

#include <string>
#include <vector>

#include "FactoryGhostPreview.h"
#include "FactoryHUDWidget.h"
#include "FactoryMachinePanelWidget.h"
#include "FactoryPlayerController.h"
#include "FactoryTechTreeWidget.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldUI, Log, All);

namespace
{
USimSubsystem* FindSimForUI(UWorld* World)
{
	return World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
}

AFactoryPlayerController* FindFactoryPC(UWorld* World)
{
	return World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController()) : nullptr;
}

FString ShotDirectory()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S10.2"));
}

void RequestShot(const FString& Path)
{
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldUI, Display, TEXT("[S10.2] screenshot requested: %s"), *Path);
}

void LogHudState(UFactoryHUDWidget* Hud, const TCHAR* Tag)
{
	if (Hud == nullptr)
	{
		return;
	}
	Hud->RefreshFromSimulation();
	UE_LOG(LogWorldUI, Display,
	       TEXT("[S10.2][%s] hud power=\"%s\" next=\"%s\" guide=\"%s\" hotbar=\"%s\""),
	       Tag, *Hud->GetPowerDisplayLine(), *Hud->GetNextUnlockLine(), *Hud->GetGuideLine(),
	       *Hud->GetHotbarLine());
}

void HandleUITree(const TArray<FString>& Args, UWorld* World)
{
	AFactoryPlayerController* PC = FindFactoryPC(World);
	if (PC == nullptr || PC->GetHudWidget() == nullptr)
	{
		UE_LOG(LogWorldUI, Warning, TEXT("[S10.2] world.uitree: no FactoryPlayerController/HUD"));
		return;
	}
	UFactoryHUDWidget* Hud = PC->GetHudWidget();
	bool bOpen = Hud->IsTechTreeOpen();
	if (Args.Num() > 0)
	{
		const bool bWantOpen = FCString::Atoi(*Args[0]) != 0;
		if (bWantOpen)
		{
			Hud->OpenTechTree();
		}
		else
		{
			Hud->CloseTechTree();
		}
		bOpen = Hud->IsTechTreeOpen();
	}
	else
	{
		bOpen = Hud->ToggleTechTree();
	}
	PC->SyncInputMode();
	Hud->RefreshFromSimulation();
	UE_LOG(LogWorldUI, Display, TEXT("[S10.2] world.uitree open=%d header=%s last=\"%s\""), bOpen ? 1 : 0,
	       Hud->GetTechTree() != nullptr ? *Hud->GetTechTree()->GetHeaderLine() : TEXT("--"),
	       Hud->GetTechTree() != nullptr ? *Hud->GetTechTree()->GetLastActionText() : TEXT("--"));
}

void HandleUIMachine(const TArray<FString>& Args, UWorld* World)
{
	AFactoryPlayerController* PC = FindFactoryPC(World);
	if (PC == nullptr || PC->GetHudWidget() == nullptr)
	{
		UE_LOG(LogWorldUI, Warning, TEXT("[S10.2] world.uimachine: no FactoryPlayerController/HUD"));
		return;
	}
	UFactoryHUDWidget* Hud = PC->GetHudWidget();
	if (Args.Num() >= 2)
	{
		const int32 X = FCString::Atoi(*Args[0]);
		const int32 Y = FCString::Atoi(*Args[1]);
		PC->OpenMachinePanelAt(X, Y);
	}
	else
	{
		PC->ToggleMachinePanel();
	}
	Hud->RefreshFromSimulation();
	UFactoryMachinePanelWidget* Panel = Hud->GetMachinePanel();
	if (Panel == nullptr || !Panel->IsPanelOpen())
	{
		UE_LOG(LogWorldUI, Display, TEXT("[S10.2] world.uimachine: panel closed (no target?)"));
		return;
	}
	UE_LOG(LogWorldUI, Display,
	       TEXT("[S10.2] world.uimachine title=\"%s\" status=\"%s\" power=\"%s\" buffer=\"%s\" recipes=%d last=\"%s\""),
	       *Panel->GetTitleLine(), *Panel->GetStatusLine(), *Panel->GetPowerLine(), *Panel->GetBufferLine(),
	       Panel->GetRecipeRowCount(), *Panel->GetLastActionText());
	for (int32 Index = 0; Index < Panel->GetRecipeRowCount(); ++Index)
	{
		UE_LOG(LogWorldUI, Display, TEXT("[S10.2]   recipe[%d] %s"), Index,
		       *Panel->GetRecipeRowText(Index));
	}
}

void HandleUIClick(const TArray<FString>& Args, UWorld* World)
{
	AFactoryPlayerController* PC = FindFactoryPC(World);
	if (PC == nullptr || PC->GetHudWidget() == nullptr || Args.Num() == 0)
	{
		UE_LOG(LogWorldUI, Warning, TEXT("[S10.2] world.uiclick: need tech key, e.g. world.uiclick stone_processing"));
		return;
	}
	UFactoryHUDWidget* Hud = PC->GetHudWidget();
	UFactoryTechTreeWidget* Tree = Hud->GetTechTree();
	if (Tree == nullptr)
	{
		return;
	}
	if (!Hud->IsTechTreeOpen())
	{
		Hud->OpenTechTree();
		PC->SyncInputMode();
	}
	const FString Key = Args[0];
	Tree->ForceLayoutPrepass();
	const FVector2D Center = Tree->GetNodeScreenCenter(Key);
	const FString StateBefore = Tree->GetNodeStateLabel(Key);
	const bool bClicked = Tree->HandleClickAtScreenPosition(Center);
	Hud->RefreshFromSimulation();
	UE_LOG(LogWorldUI, Display,
	       TEXT("[S10.2] world.uiclick key=%s stateBefore=%s center=(%.1f,%.1f) clicked=%d stateAfter=%s action=\"%s\""),
	       *Key, *StateBefore, Center.X, Center.Y, bClicked ? 1 : 0, *Tree->GetNodeStateLabel(Key),
	       *Tree->GetLastActionText());
}

void HandleUIShot(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	AFactoryPlayerController* PC = FindFactoryPC(World);
	USimSubsystem* Sim = FindSimForUI(World);
	if (PC == nullptr || PC->GetHudWidget() == nullptr)
	{
		UE_LOG(LogWorldUI, Warning, TEXT("[S10.2] world.uishot: no HUD"));
		return;
	}
	const FString Prefix = Args.Num() > 0 ? Args[0] : TEXT("S10.2");
	const bool bAutoQuit = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : true;
	const FString Dir = ShotDirectory();
	const FString TechPath = FPaths::Combine(Dir, Prefix + TEXT("_tech.png"));
	const FString MachinePath = FPaths::Combine(Dir, Prefix + TEXT("_machine.png"));
	const FString HudPath = FPaths::Combine(Dir, Prefix + TEXT("_hud.png"));

	TWeakObjectPtr<AFactoryPlayerController> WeakPC(PC);
	TWeakObjectPtr<USimSubsystem> WeakSim(Sim);

	FTimerDelegate OpenTech = FTimerDelegate::CreateLambda([WeakPC, WeakSim]()
	{
		AFactoryPlayerController* P = WeakPC.Get();
		USimSubsystem* S = WeakSim.Get();
		if (P == nullptr || P->GetHudWidget() == nullptr)
		{
			return;
		}
		UFactoryHUDWidget* Hud = P->GetHudWidget();
		Hud->DismissWelcome();
		Hud->OpenTechTree();
		P->SyncInputMode();
		if (UFactoryTechTreeWidget* Tree = Hud->GetTechTree())
		{
			Tree->ForceLayoutPrepass();
			UE_LOG(LogWorldUI, Display, TEXT("[S10.2] shot: tech open header=%s"),
			       *Tree->GetHeaderLine());
		}
		LogHudState(Hud, TEXT("pre-tech"));
		if (S != nullptr)
		{
			UE_LOG(LogWorldUI, Display, TEXT("[S10.2] shot: machines=%d"),
			       S->GetMachineCount());
		}
	});
	FTimerHandle OpenTechTimer; World->GetTimerManager().SetTimer(OpenTechTimer, OpenTech, 0.5f, false);

	// 等 Slate 完成一帧 layout 后再点击：面板刚打开的同帧节点几何是 0。
	FTimerDelegate TechClick = FTimerDelegate::CreateLambda([WeakPC]()
	{
		AFactoryPlayerController* P = WeakPC.Get();
		if (P == nullptr || P->GetHudWidget() == nullptr)
		{
			return;
		}
		UFactoryHUDWidget* Hud = P->GetHudWidget();
		if (UFactoryTechTreeWidget* Tree = Hud->GetTechTree())
		{
			Tree->ForceLayoutPrepass();
			const FVector2D Center = Tree->GetNodeScreenCenter(TEXT("stone_processing"));
			const bool bClicked = Tree->HandleClickAtScreenPosition(Center);
			Hud->RefreshFromSimulation();
			UE_LOG(LogWorldUI, Display,
			       TEXT("[S10.2] shot: tech click stone_processing=%d state=%s center=(%.1f,%.1f) action=\"%s\" header=%s"),
			       bClicked ? 1 : 0, *Tree->GetNodeStateLabel(TEXT("stone_processing")), Center.X,
			       Center.Y, *Tree->GetLastActionText(), *Tree->GetHeaderLine());
		}
	});
	FTimerHandle TechClickTimer; World->GetTimerManager().SetTimer(TechClickTimer, TechClick, 0.95f, false);

	FTimerDelegate TechShot = FTimerDelegate::CreateLambda([TechPath]() { RequestShot(TechPath); });
	FTimerHandle TechShotTimer; World->GetTimerManager().SetTimer(TechShotTimer, TechShot, 1.5f, false);

	FTimerDelegate OpenMachine = FTimerDelegate::CreateLambda([WeakPC, WeakSim]()
	{
		AFactoryPlayerController* P = WeakPC.Get();
		USimSubsystem* S = WeakSim.Get();
		if (P == nullptr || P->GetHudWidget() == nullptr)
		{
			return;
		}
		UFactoryHUDWidget* Hud = P->GetHudWidget();
		Hud->CloseTechTree();
		P->SyncInputMode();
		bool bOpened = false;
		if (S != nullptr)
		{
			if (!bOpened)
			{
				for (const World::Sim::Machine& Machine : S->GetRuntime().GetWorld().Machines())
				{
					if (Machine.bAlive && Machine.IsCrafter())
					{
						bOpened = Hud->OpenMachinePanelForMachine(Machine.Id);
						break;
					}
				}
			}
			UE_LOG(LogWorldUI, Display, TEXT("[S10.2] shot: machine open=%d anchor=(%d,%d)"),
			       bOpened ? 1 : 0, S->GetPlaySpawnTileX(), S->GetPlaySpawnTileY());
		}
		if (UFactoryMachinePanelWidget* Panel = Hud->GetMachinePanel())
		{
			Hud->RefreshFromSimulation();
			UE_LOG(LogWorldUI, Display,
			       TEXT("[S10.2] shot: machine title=\"%s\" status=\"%s\" power=\"%s\" buffer=\"%s\""),
			       *Panel->GetTitleLine(), *Panel->GetStatusLine(), *Panel->GetPowerLine(),
			       *Panel->GetBufferLine());
		}
	});
	FTimerHandle OpenMachineTimer; World->GetTimerManager().SetTimer(OpenMachineTimer, OpenMachine, 2.2f, false);

	// 点第二条配方：证明机器面板的配方行可点、并且真的写到机器上。
	FTimerDelegate MachineRecipeClick = FTimerDelegate::CreateLambda([WeakPC]()
	{
		AFactoryPlayerController* P = WeakPC.Get();
		if (P == nullptr || P->GetHudWidget() == nullptr)
		{
			return;
		}
		UFactoryHUDWidget* Hud = P->GetHudWidget();
		UFactoryMachinePanelWidget* Panel = Hud->GetMachinePanel();
		if (Panel == nullptr || !Panel->IsPanelOpen() || Panel->GetRecipeRowCount() < 2)
		{
			UE_LOG(LogWorldUI, Display, TEXT("[S10.2] shot: machine recipe click skipped rows=%d"),
			       Panel != nullptr ? Panel->GetRecipeRowCount() : 0);
			return;
		}
		const FString Before = Panel->GetRecipeLine();
		const FVector2D Center = Panel->GetRecipeRowCenter(1);
		const bool bClicked = Panel->HandleClickAtScreenPosition(Center);
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldUI, Display,
		       TEXT("[S10.2] shot: machine recipe click row=1 clicked=%d center=(%.1f,%.1f) before=\"%s\" after=\"%s\" action=\"%s\""),
		       bClicked ? 1 : 0, Center.X, Center.Y, *Before, *Panel->GetRecipeLine(),
		       *Panel->GetLastActionText());
		UE_LOG(LogWorldUI, Display, TEXT("[S10.2] shot: machine after recipe status=\"%s\" power=\"%s\" buffer=\"%s\""),
		       *Panel->GetStatusLine(), *Panel->GetPowerLine(), *Panel->GetBufferLine());
	});
	FTimerHandle MachineRecipeClickTimer; World->GetTimerManager().SetTimer(MachineRecipeClickTimer, MachineRecipeClick, 2.6f, false);

	FTimerDelegate MachineShot = FTimerDelegate::CreateLambda([MachinePath]() { RequestShot(MachinePath); });
	FTimerHandle MachineShotTimer; World->GetTimerManager().SetTimer(MachineShotTimer, MachineShot, 3.0f, false);

	FTimerDelegate OpenHud = FTimerDelegate::CreateLambda([WeakPC, WeakSim]()
	{
		AFactoryPlayerController* P = WeakPC.Get();
		USimSubsystem* S = WeakSim.Get();
		if (P == nullptr || P->GetHudWidget() == nullptr)
		{
			return;
		}
		UFactoryHUDWidget* Hud = P->GetHudWidget();
		Hud->CloseMachinePanel();
		P->SyncInputMode();
		P->bFreezeGhostFromMouse = true;
		P->BuildCameraHeightCm = 2600.0f;
		P->EnterBuildCamera();
		if (S != nullptr && P->GetPawn() != nullptr)
		{
			const int32 CenterX = S->GetPlaySpawnTileX() + 8;
			const int32 CenterY = S->GetPlaySpawnTileY() + 1;
			const float Ground = static_cast<float>(S->GetRuntime().GroundHeightCm(CenterX, CenterY));
			P->GetPawn()->SetActorLocation(
			    FVector(CenterX * 100.0f + 50.0f, CenterY * 100.0f + 50.0f, Ground + 300.0f));
		}
		if (P->GetGhostPreview() != nullptr)
		{
			P->GetGhostPreview()->HideGhost();
		}
		Hud->RefreshFromSimulation();
		LogHudState(Hud, TEXT("pre-hud"));
		UE_LOG(LogWorldUI, Display, TEXT("[S10.2] shot: HUD camera=%d buildcam=%d"),
		       P->GetHudWidget() != nullptr ? 1 : 0, P->IsBuildCameraActive() ? 1 : 0);
	});
	FTimerHandle OpenHudTimer; World->GetTimerManager().SetTimer(OpenHudTimer, OpenHud, 3.8f, false);

	FTimerDelegate HudShot = FTimerDelegate::CreateLambda([HudPath]() { RequestShot(HudPath); });
	FTimerHandle HudShotTimer; World->GetTimerManager().SetTimer(HudShotTimer, HudShot, 4.8f, false);

	FTimerDelegate PrintPaths = FTimerDelegate::CreateLambda([TechPath, MachinePath, HudPath]()
	{
		UE_LOG(LogWorldUI, Display, TEXT("[S10.2] shot: files tech=%s machine=%s hud=%s"), *TechPath,
		       *MachinePath, *HudPath);
	});
	FTimerHandle PrintPathsTimer; World->GetTimerManager().SetTimer(PrintPathsTimer, PrintPaths, 5.2f, false);

	if (bAutoQuit)
	{
		FTimerDelegate Quit = FTimerDelegate::CreateLambda([]()
		{
			UE_LOG(LogWorldUI, Display, TEXT("[S10.2] shot: auto quit"));
			GLog->Flush();
			FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.uishot"));
		});
		FTimerHandle QuitTimer; World->GetTimerManager().SetTimer(QuitTimer, Quit, 6.0f, false);
	}

	UE_LOG(LogWorldUI, Display, TEXT("[S10.2] world.uishot: prefix=%s autoQuit=%d dir=%s"), *Prefix,
	       bAutoQuit ? 1 : 0, *Dir);
}

// ---------------------------------------------------------------------------
// S11 内容与科技扩展：8 台工厂变体 + 全量科技树的验收命令
//   world.s11verify            逐台检查 8 个建造项（DefId/ItemId/kind/锁定→解锁/可跑配方）
//   world.s11shots [Prefix]    两张 1080p 截图：建造栏（含 T2 机器与锁定）+ 科技树（50 节点）
// ---------------------------------------------------------------------------

struct FS11MachineCheck
{
	const char* Key;
	const char* TechKey;
};

// 8 台工厂变体 → 解锁它的科技节点（splitter/merger 共用 flow_control）。
const FS11MachineCheck GS11Machines[] = {
    {"assembler_2", "advanced_automation"},
    {"furnace_2", "advanced_smelting"},
    {"crusher_2", "industrial_crushing"},
    {"storage_tank_2", "bulk_fluid_storage"},
    {"chemical_plant_2", "chemical_processing"},
    {"refinery", "refining"},
    {"splitter", "flow_control"},
    {"merger", "flow_control"},
};

void HandleS11Verify(const TArray<FString>& Args, UWorld* World)
{
	(void)Args;
	USimSubsystem* Sim = FindSimForUI(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady() || Sim->GetBuildSystem() == nullptr)
	{
		UE_LOG(LogWorldUI, Warning, TEXT("[S11] world.s11verify: sim not ready"));
		return;
	}
	World::Sim::SimWorld& SimWorld = Sim->GetRuntime().GetWorld();
	const auto& Defs = World::Game::GetBuildDefs();

	int32 Found = 0;
	int32 LockedBefore = 0;
	int32 UnlockedBefore = 0;
	int32 UnlockedAfter = 0;
	int32 Errors = 0;

	// 第一遍：全部只看不改（8 台都应该是「可建但被科技锁定」）。
	struct FS11Resolved
	{
		const char* Key;
		const char* TechKey;
		const World::Game::FBuildDef* Def;
		int32 Index;
	};
	std::vector<FS11Resolved> Resolved;
	for (const FS11MachineCheck& Check : GS11Machines)
	{
		int32 DefIndex = INDEX_NONE;
		const World::Game::FBuildDef* Def = nullptr;
		for (int32 Index = 0; Index < World::Game::BuildDefCount; ++Index)
		{
			if (Defs[static_cast<std::size_t>(Index)].Key != nullptr &&
			    std::string(Defs[static_cast<std::size_t>(Index)].Key) == Check.Key)
			{
				DefIndex = Index;
				Def = &Defs[static_cast<std::size_t>(Index)];
				break;
			}
		}
		if (Def == nullptr || Def->DefId == World::Data::InvalidId ||
		    Def->ItemId == World::Data::InvalidId)
		{
			UE_LOG(LogWorldUI, Error, TEXT("[S11] builddef MISSING for %s"), UTF8_TO_TCHAR(Check.Key));
			++Errors;
			continue;
		}
		++Found;
		Resolved.push_back(FS11Resolved{Check.Key, Check.TechKey, Def, DefIndex});

		const World::Data::MachineDef* MachineDef = World::Sim::LookupMachine(Def->DefId);
		const bool bLockedBefore = !World::Game::IsBuildItemUnlocked(SimWorld, Def->ItemId);
		if (bLockedBefore)
		{
			++LockedBefore;
		}
		else
		{
			++UnlockedBefore;
		}

		// 该机器能跑的配方数（stations 里出现这台机器的 DefId）。
		int32 RecipeCount = 0;
		for (const World::Data::RecipeDef& Recipe : World::Data::Recipes)
		{
			for (std::uint8_t Slot = 0; Slot < Recipe.StationCount; ++Slot)
			{
				if (Recipe.Stations[Slot] == Def->DefId)
				{
					++RecipeCount;
					break;
				}
			}
		}

		UE_LOG(LogWorldUI, Display,
		       TEXT("[S11] builddef[%d/%d] %s def=%u item=%u kind=%d belt=%d size=%dx%d "
		            "recipes=%d locked=%d reason=\"%s\""),
		       DefIndex + 1, static_cast<int32>(World::Game::BuildDefCount), UTF8_TO_TCHAR(Check.Key),
		       static_cast<unsigned>(Def->DefId), static_cast<unsigned>(Def->ItemId),
		       MachineDef != nullptr ? static_cast<int32>(MachineDef->Kind) : -1,
		       Def->bBelt ? 1 : 0, MachineDef != nullptr ? MachineDef->Width : 0,
		       MachineDef != nullptr ? MachineDef->Height : 0, RecipeCount, bLockedBefore ? 1 : 0,
		       UTF8_TO_TCHAR(World::Game::BuildLockReason(SimWorld, Def->ItemId).c_str()));
	}

	// 第二遍：逐个研究它的解锁节点，然后必须变成可建（科技门是唯一门槛）。
	for (const FS11Resolved& Entry : Resolved)
	{
		const std::uint16_t TechId =
		    World::Data::FindTechId(std::string(Entry.TechKey));
		if (TechId == World::Data::InvalidId)
		{
			UE_LOG(LogWorldUI, Error, TEXT("[S11] tech MISSING for %s"), UTF8_TO_TCHAR(Entry.TechKey));
			++Errors;
			continue;
		}
		SimWorld.MarkTechResearched(TechId);
		if (World::Game::IsBuildItemUnlocked(SimWorld, Entry.Def->ItemId))
		{
			++UnlockedAfter;
		}
		else
		{
			UE_LOG(LogWorldUI, Error, TEXT("[S11] %s still locked after %s"),
			       UTF8_TO_TCHAR(Entry.Key), UTF8_TO_TCHAR(Entry.TechKey));
			++Errors;
		}
	}
	UE_LOG(LogWorldUI, Display,
	       TEXT("[S11] verify: machines=%d/8 lockedBefore=%d unlockedBefore=%d "
	            "unlockedAfterResearch=%d errors=%d techs=%d recipes=%d"),
	       Found, LockedBefore, UnlockedBefore, UnlockedAfter, Errors,
	       static_cast<int32>(World::Data::Techs.size()),
	       static_cast<int32>(World::Data::Recipes.size()));

	// 科技树节点数（HUD 存在时）。
	AFactoryPlayerController* PC = FindFactoryPC(World);
	UFactoryHUDWidget* Hud = PC != nullptr ? PC->GetHudWidget() : nullptr;
	if (Hud != nullptr && Hud->GetTechTree() != nullptr)
	{
		UFactoryTechTreeWidget* Tree = Hud->GetTechTree();
		UE_LOG(LogWorldUI, Display, TEXT("[S11] tech tree header: %s"), *Tree->GetHeaderLine());
		UE_LOG(LogWorldUI, Display, TEXT("[S11] tech tree node0=%s state0=%s"),
		       *Tree->GetNodeInfoLabel(TEXT("stone_processing")),
		       *Tree->GetNodeStateLabel(TEXT("stone_processing")));
	}
	if (Hud != nullptr)
	{
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldUI, Display, TEXT("[S11] build palette: %s"), *Hud->GetBuildPaletteLine());
	}
}

void HandleS11Shots(const TArray<FString>& Args, UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	AFactoryPlayerController* PC = FindFactoryPC(World);
	USimSubsystem* Sim = FindSimForUI(World);
	if (PC == nullptr || PC->GetHudWidget() == nullptr)
	{
		UE_LOG(LogWorldUI, Warning, TEXT("[S11] world.s11shots: no HUD"));
		return;
	}
	const FString Prefix = Args.Num() > 0 ? Args[0] : TEXT("S11");
	const bool bAutoQuit = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : true;
	const FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S11"));
	const FString BuildPath = FPaths::Combine(Dir, Prefix + TEXT("_buildbar.png"));
	const FString TechPath = FPaths::Combine(Dir, Prefix + TEXT("_techtree.png"));

	TWeakObjectPtr<AFactoryPlayerController> WeakPC(PC);
	TWeakObjectPtr<USimSubsystem> WeakSim(Sim);

	// 0.6 s：造出「已解锁 + 未解锁」混合状态，并选中仍锁定的 T2 组装机 II。
	FTimerDelegate Prep = FTimerDelegate::CreateLambda([WeakPC, WeakSim]()
	{
		AFactoryPlayerController* P = WeakPC.Get();
		USimSubsystem* S = WeakSim.Get();
		if (P == nullptr || P->GetHudWidget() == nullptr || S == nullptr || !S->IsRuntimeReady())
		{
			return;
		}
		UFactoryHUDWidget* Hud = P->GetHudWidget();
		Hud->DismissWelcome();
		World::Sim::SimWorld& SimWorld = S->GetRuntime().GetWorld();
		static const char* UnlockKeys[] = {"stone_processing", "metalworking", "circuitry",
		                                   "belt_2", "defense_basics", "flow_control"};
		for (const char* Key : UnlockKeys)
		{
			SimWorld.MarkTechResearched(World::Data::FindTechId(std::string(Key)));
		}
		if (World::Game::FBuildSystem* Builder = S->GetBuildSystem())
		{
			Builder->SelectBuildingItem(World::Data::FindItemId("assembler_2"));
		}
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldUI, Display,
		       TEXT("[S11] shot buildbar: build=\"%s\" ghost=\"%s\" palette=\"%s\""),
		       *Hud->GetBuildLine(), *Hud->GetGhostLine(), *Hud->GetBuildPaletteLine());
	});
	FTimerHandle PrepTimer;
	World->GetTimerManager().SetTimer(PrepTimer, Prep, 0.6f, false);

	FTimerDelegate BuildShot = FTimerDelegate::CreateLambda([BuildPath]() { RequestShot(BuildPath); });
	FTimerHandle BuildShotTimer;
	World->GetTimerManager().SetTimer(BuildShotTimer, BuildShot, 1.4f, false);

	// 1.8 s：打开科技树（全部 50 节点）+ 起一个研究，让四态同屏。
	FTimerDelegate OpenTech = FTimerDelegate::CreateLambda([WeakPC]()
	{
		AFactoryPlayerController* P = WeakPC.Get();
		if (P == nullptr || P->GetHudWidget() == nullptr)
		{
			return;
		}
		UFactoryHUDWidget* Hud = P->GetHudWidget();
		Hud->OpenTechTree();
		P->SyncInputMode();
		if (UFactoryTechTreeWidget* Tree = Hud->GetTechTree())
		{
			Tree->ForceLayoutPrepass();
			// 起一个可研究节点，让截图里四态同屏（绿/青/黄/灰）。
			static const char* Candidates[] = {"inserter_arms", "ore_beneficiation",
			                                   "belt_optimization", "grid_layout"};
			for (const char* Candidate : Candidates)
			{
				FString Message;
				if (Tree->TryStartResearchByKey(UTF8_TO_TCHAR(Candidate), Message))
				{
					break;
				}
			}
			Hud->RefreshFromSimulation();
			UE_LOG(LogWorldUI, Display, TEXT("[S11] shot techtree: header=%s action=\"%s\""),
			       *Tree->GetHeaderLine(), *Tree->GetLastActionText());
		}
	});
	FTimerHandle OpenTechTimer;
	World->GetTimerManager().SetTimer(OpenTechTimer, OpenTech, 1.8f, false);

	FTimerDelegate TechShot = FTimerDelegate::CreateLambda([TechPath]() { RequestShot(TechPath); });
	FTimerHandle TechShotTimer;
	World->GetTimerManager().SetTimer(TechShotTimer, TechShot, 2.6f, false);

	FTimerDelegate PrintPaths = FTimerDelegate::CreateLambda([BuildPath, TechPath]()
	{
		UE_LOG(LogWorldUI, Display, TEXT("[S11] shot: files buildbar=%s techtree=%s"), *BuildPath,
		       *TechPath);
	});
	FTimerHandle PrintPathsTimer;
	World->GetTimerManager().SetTimer(PrintPathsTimer, PrintPaths, 3.4f, false);

	if (bAutoQuit)
	{
		FTimerDelegate Quit = FTimerDelegate::CreateLambda([]()
		{
			UE_LOG(LogWorldUI, Display, TEXT("[S11] shot: auto quit"));
			GLog->Flush();
			FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.s11shots"));
		});
		FTimerHandle QuitTimer;
		World->GetTimerManager().SetTimer(QuitTimer, Quit, 4.2f, false);
	}

	UE_LOG(LogWorldUI, Display, TEXT("[S11] world.s11shots: prefix=%s autoQuit=%d dir=%s"), *Prefix,
	       bAutoQuit ? 1 : 0, *Dir);
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GUITreeCommand(
    TEXT("world.uitree"),
    TEXT("S10.2: open/close the tech tree. Usage: world.uitree [1|0] (no arg = toggle)"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleUITree));

static FAutoConsoleCommandWithWorldAndArgs GUIMachineCommand(
    TEXT("world.uimachine"),
    TEXT("S10.2: open the machine panel at cursor/nearest, or at tile X Y. Usage: world.uimachine [X Y]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleUIMachine));

static FAutoConsoleCommandWithWorldAndArgs GUIClickCommand(
    TEXT("world.uiclick"),
    TEXT("S10.2: open the tech tree and click a node. Usage: world.uiclick <techKey>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleUIClick));

static FAutoConsoleCommandWithWorldAndArgs GUIShotCommand(
    TEXT("world.uishot"),
    TEXT("S10.2: 1080p UI screenshots (tech/machine/HUD) then quit. Usage: world.uishot [Prefix] [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleUIShot));

static FAutoConsoleCommandWithWorldAndArgs GS11VerifyCommand(
    TEXT("world.s11verify"),
    TEXT("S11: verify the 8 new factory builds (def/item/tech lock/unlock/recipes) and the tech tree node count."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS11Verify));

static FAutoConsoleCommandWithWorldAndArgs GS11ShotsCommand(
    TEXT("world.s11shots"),
    TEXT("S11: 1080p screenshots (build bar with T2 machines + full tech tree) then quit. Usage: world.s11shots [Prefix] [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS11Shots));
