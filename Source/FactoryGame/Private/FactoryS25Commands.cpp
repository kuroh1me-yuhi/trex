// world - S25 戴森球式物品栏验收命令。
//
//   world.s25test [AutoQuit=0]
//     在真实 -game 世界里驱动**同一批 UI 入口**（world.s25test 不是直接调 FInventory）：
//     拖拽交换 / 右键拆半 / Shift 快速移动 / 排序 / 分类筛选 / 数字键 1-0 / 双击装备 /
//     悬停 tooltip / 18 叠存档上限；日志以 [S25][TEST] CHECK name=... 输出。
//
//   world.s25shot [AutoQuit=1]
//     3 张 1920×1080 截图到 Saved/Screenshots/S25：
//       S25_inventory.png      背包全貌（8×5 + 10 快捷栏，图标/数量/选中框）
//       S25_drag_tooltip.png   拖拽中的堆 + 悬停 tooltip
//       S25_hotbar.png         关闭面板后的底部 10 格快捷栏选中
//
//   world.s25inv
//     打印当前面板状态（slots/filter/visible/cursor/action）。
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"

#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "InputKeyEventArgs.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

#include "FactoryGame/Core/S7/BuildSystem.h"
#include "FactoryHUDWidget.h"
#include "FactoryInventoryWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySlotWidget.h"
#include "FactoryUITheme.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS25, Display, All);

namespace
{
AFactoryPlayerController* FindS25PC(UWorld* World)
{
	return World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController()) : nullptr;
}

USimSubsystem* FindS25Sim(UWorld* World)
{
	return World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
}

bool S25CommandsReady(UWorld* World, AFactoryPlayerController*& OutPC, USimSubsystem*& OutSim,
                      UFactoryHUDWidget*& OutHud, UFactoryInventoryWidget*& OutPanel,
                      FString* OutReason)
{
	OutPC = FindS25PC(World);
	OutSim = FindS25Sim(World);
	OutHud = OutPC != nullptr ? OutPC->GetHudWidget() : nullptr;
	OutPanel = OutHud != nullptr ? OutHud->GetInventoryPanel() : nullptr;
	auto Fail = [OutReason](const TCHAR* Reason)
	{
		if (OutReason != nullptr)
		{
			*OutReason = Reason;
		}
		return false;
	};
	if (World == nullptr)
	{
		return Fail(TEXT("no world"));
	}
	if (OutPC == nullptr)
	{
		return Fail(TEXT("no AFactoryPlayerController"));
	}
	if (OutSim == nullptr || !OutSim->IsRuntimeReady())
	{
		return Fail(TEXT("sim runtime not ready"));
	}
	if (OutHud == nullptr)
	{
		return Fail(TEXT("HUD widget not created yet"));
	}
	if (OutPanel == nullptr)
	{
		return Fail(TEXT("inventory panel not created yet"));
	}
	if (OutPanel->GetSlotWidgetCount() <= 0)
	{
		return Fail(TEXT("inventory slots not built yet"));
	}
	return true;
}

void S25InjectKey(APlayerController* PC, const FKey& Key, EInputEvent Event, float Amount = 1.0f)
{
	if (PC == nullptr)
	{
		return;
	}
	FInputKeyEventArgs Args = FInputKeyEventArgs::CreateSimulated(Key, Event, Amount);
	PC->InputKey(Args);
}

void S25InjectKeyTap(APlayerController* PC, const FKey& Key)
{
	S25InjectKey(PC, Key, IE_Pressed);
	S25InjectKey(PC, Key, IE_Released, 0.0f);
}

void S25TakeScreenshot(const FString& FileName)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S25"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, FileName + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS25, Display, TEXT("[S25][SHOT] requested %s"), *Path);
}

/**
 * 演示背包：快捷栏 10 格放建筑/工具，背包放矿石→材料→组件→科技。
 * 留出空槽，截图能同时看到「有物品」和「暗底空格」。
 */
void FillS25DemoInventory(USimSubsystem* Sim)
{
	if (Sim == nullptr)
	{
		return;
	}
	World::Game::FInventory& Inventory = Sim->GetInventory();
	Inventory.Clear();

	auto Put = [&Inventory](int32 Slot, const char* ItemKey, int32 Count)
	{
		const std::uint16_t ItemId = World::Data::FindItemId(std::string(ItemKey));
		if (ItemId != World::Data::InvalidId && !Inventory.SetSlot(Slot, ItemId, static_cast<std::uint16_t>(Count)))
		{
			UE_LOG(LogWorldS25, Warning, TEXT("[S25] demo inventory SetSlot(%d, %s, %d) failed"),
			       Slot, UTF8_TO_TCHAR(ItemKey), Count);
		}
	};

	// 快捷栏 0..9：建筑与工具（数字键 1..9 / 0）。
	Put(0, "miner", 5);
	Put(1, "furnace", 5);
	Put(2, "assembler", 3);
	Put(3, "chest", 8);
	Put(4, "belt_t1", 100);
	Put(5, "inserter", 20);
	Put(6, "power_pole", 15);
	Put(7, "generator", 2);
	Put(8, "gun_turret", 4);
	Put(9, "lab", 2);

	// 背包 10..：矿石 → 锭/板 → 零件/组件 → 燃料/科技/稀有。
	Put(10, "magnetite_ore", 50);
	Put(11, "chalcopyrite_ore", 50);
	Put(12, "coal", 50);
	Put(13, "stone", 50);
	Put(14, "iron_ingot", 100);
	Put(15, "copper_ingot", 74);
	Put(16, "steel_ingot", 60);
	Put(17, "iron_plate", 100);
	Put(18, "copper_plate", 88);
	Put(19, "steel_plate", 45);
	Put(20, "stone_brick", 100);
	Put(21, "iron_gear", 64);
	Put(22, "copper_cable", 96);
	Put(23, "circuit_board", 42);
	Put(24, "advanced_circuit", 18);
	Put(25, "electric_motor", 12);
	Put(26, "solid_fuel", 30);
	Put(27, "water", 100);
	Put(28, "steam", 60);
	Put(29, "research_pack", 40);
	Put(30, "monazite_ore", 50);
	Put(31, "rare_crystal", 25);
	Put(32, "titanium_ore", 50);
	Put(33, "helium3", 40);
	// 34..49 留空。
}

// ---------------------------------------------------------------------------
// world.s25test
// ---------------------------------------------------------------------------

struct FS25TestState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	TWeakObjectPtr<USimSubsystem> Sim;
	double StartSeconds = 0.0;
	double NextStepSeconds = 0.0;
	int32 Step = 0;
	bool bAutoQuit = false;
	bool bDone = false;
	int32 Pass = 0;
	int32 Fail = 0;
	FString FailList;
};

TSharedPtr<FS25TestState> GS25TestState;
FTSTicker::FDelegateHandle GS25TestTicker;

void CheckS25(FS25TestState& State, const TCHAR* Name, bool bOk, const FString& Detail)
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
	UE_LOG(LogWorldS25, Display, TEXT("[S25][TEST] CHECK %s=%s %s"), Name,
	       bOk ? TEXT("PASS") : TEXT("FAIL"), *Detail);
}

void RunS25Checks(UWorld* World, AFactoryPlayerController* PC, USimSubsystem* Sim,
                  UFactoryHUDWidget* Hud, UFactoryInventoryWidget* Panel, FS25TestState& State)
{
	(void)World;
	World::Game::FInventory& Inventory = Sim->GetInventory();
	Panel->SetCategoryFilter(World::Game::FInvFilter::All);
	Panel->SetPanelVisible(true);
	PC->SyncInputMode();
	Panel->ForceLayoutPrepass();
	Hud->RefreshFromSimulation();

	// ---- 0. 面板结构 ----
	CheckS25(State, TEXT("panel_slots"), Panel->GetSlotWidgetCount() == World::Game::InventoryTotalSlots,
	         FString::Printf(TEXT("slots=%d expected=%d"), Panel->GetSlotWidgetCount(),
	                         World::Game::InventoryTotalSlots));
	CheckS25(State, TEXT("hotbar_10"), World::Game::InventoryHotbarSlots == 10,
	         FString::Printf(TEXT("hotbar=%d backpack=%d"), World::Game::InventoryHotbarSlots,
	                         World::Game::InventoryBackpackSlots));

	// ---- 1. 拖拽交换（左键拿起 → 放到不同物品格） ----
	Inventory.Clear();
	Inventory.SetSlot(10, World::Data::FindItemId("magnetite_ore"), 50);
	Inventory.SetSlot(11, World::Data::FindItemId("chalcopyrite_ore"), 37);
	Panel->RefreshAll();
	const bool bDrag = Panel->SimulateDrag(10, 11);
	const bool bSwapped = Inventory.GetSlot(10).ItemId == World::Data::FindItemId("chalcopyrite_ore") &&
	                      Inventory.GetSlot(10).Count == 37 &&
	                      Inventory.GetSlot(11).ItemId == World::Data::FindItemId("magnetite_ore") &&
	                      Inventory.GetSlot(11).Count == 50;
	CheckS25(State, TEXT("drag_swap"), bDrag && bSwapped,
	         FString::Printf(TEXT("slot10=%s x%d slot11=%s x%d"),
	                         *FactoryUI::ItemName(Inventory.GetSlot(10).ItemId),
	                         Inventory.GetSlot(10).Count,
	                         *FactoryUI::ItemName(Inventory.GetSlot(11).ItemId),
	                         Inventory.GetSlot(11).Count));

	// ---- 2. 右键拆半 ----
	Inventory.Clear();
	Inventory.SetSlot(12, World::Data::FindItemId("iron_plate"), 41);
	Panel->RefreshAll();
	Panel->HandleSlotClick(12, /*bRightClick=*/true, false, false);
	const bool bSplit = Inventory.GetCursorStack().Count == 21 && Inventory.GetSlot(12).Count == 20;
	CheckS25(State, TEXT("right_split"), bSplit,
	         FString::Printf(TEXT("cursor=%d slot=%d"), Inventory.GetCursorStack().Count,
	                         Inventory.GetSlot(12).Count));
	// 光标有货时右键 = 放下一半（向上取整）。
	Panel->HandleSlotClick(12, /*bRightClick=*/true, false, false);
	const bool bHalfBack = Inventory.GetSlot(12).Count == 31 && Inventory.GetCursorStack().Count == 10;
	CheckS25(State, TEXT("right_place_half"), bHalfBack,
	         FString::Printf(TEXT("cursor=%d slot=%d"), Inventory.GetCursorStack().Count,
	                         Inventory.GetSlot(12).Count));
	Inventory.ReturnCursorToInventory();

	// ---- 3. Shift 快速移动：快捷栏 → 背包 ----
	Inventory.Clear();
	Inventory.SetSlot(0, World::Data::FindItemId("chest"), 4);
	Panel->RefreshAll();
	Panel->HandleSlotClick(0, /*bRightClick=*/false, /*bShift=*/true, false);
	const bool bQuickOut = Inventory.GetSlot(0).IsEmpty() &&
	                       Inventory.GetSlot(World::Game::InventoryHotbarSlots).ItemId ==
	                           World::Data::FindItemId("chest");
	CheckS25(State, TEXT("shift_quick_move"), bQuickOut,
	         FString::Printf(TEXT("hotbar0=%s backpack10=%s x%d"),
	                         Inventory.GetSlot(0).IsEmpty() ? TEXT("empty") : TEXT("not-empty"),
	                         *FactoryUI::ItemName(Inventory.GetSlot(10).ItemId),
	                         Inventory.GetSlot(World::Game::InventoryHotbarSlots).Count));

	// ---- 4. 排序：类型→名称→数量（合并同类堆） ----
	Inventory.Clear();
	Inventory.SetSlot(10, World::Data::FindItemId("coal"), 50);
	Inventory.SetSlot(11, World::Data::FindItemId("assembler"), 3);
	Inventory.SetSlot(12, World::Data::FindItemId("iron_plate"), 40);
	Inventory.SetSlot(13, World::Data::FindItemId("circuit_board"), 20);
	Inventory.SetSlot(14, World::Data::FindItemId("iron_plate"), 30);
	Panel->RefreshAll();
	const int32 PlatesBefore = Inventory.CountOf(World::Data::FindItemId("iron_plate"));
	Panel->SortBackpack();
	// 合并后 iron_plate = 70（40+30）→ 一格 70；矿石在材料前，建筑排最后。
	const int32 PlatesAfter = Inventory.CountOf(World::Data::FindItemId("iron_plate"));
	const bool bMerged = PlatesBefore == 70 && PlatesAfter == 70 &&
	                     Inventory.GetSlot(10).ItemId == World::Data::FindItemId("coal") &&
	                     Inventory.GetSlot(11).ItemId == World::Data::FindItemId("iron_plate") &&
	                     Inventory.GetSlot(11).Count == 70 &&
	                     Inventory.GetSlot(13).ItemId == World::Data::FindItemId("assembler");
	CheckS25(State, TEXT("sort_backpack"), bMerged,
	         FString::Printf(TEXT("slot10=%s slot11=%s x%d slot12=%s slot13=%s plates=%d/%d"),
	                         *FactoryUI::ItemName(Inventory.GetSlot(10).ItemId),
	                         *FactoryUI::ItemName(Inventory.GetSlot(11).ItemId),
	                         Inventory.GetSlot(11).Count,
	                         *FactoryUI::ItemName(Inventory.GetSlot(12).ItemId),
	                         *FactoryUI::ItemName(Inventory.GetSlot(13).ItemId), PlatesBefore,
	                         PlatesAfter));

	// ---- 5. 分类筛选（建筑标签只显示建筑；材料格变暗且点击无效） ----
	Panel->SetCategoryFilter(World::Game::FInvFilter::Building);
	const int32 BuildingStacks = Panel->GetVisibleStackCount();
	const bool bMaterialFiltered = Panel->IsSlotFilteredOut(10); // coal
	const int32 CoalBefore = static_cast<int32>(Inventory.GetSlot(10).Count);
	Panel->HandleSlotClick(10, /*bRightClick=*/false, false, false); // 被筛掉 → 不拿
	const bool bFilteredClickIgnored = !Inventory.HasCursor() &&
	                                   Inventory.GetSlot(10).Count == CoalBefore;
	CheckS25(State, TEXT("filter_building"), BuildingStacks == 1 && bMaterialFiltered &&
	                                              bFilteredClickIgnored,
	         FString::Printf(TEXT("visible=%d expected=1 filteredSlot10=%d clickIgnored=%d"),
	                         BuildingStacks, bMaterialFiltered ? 1 : 0,
	                         bFilteredClickIgnored ? 1 : 0));
	Panel->SetCategoryFilter(World::Game::FInvFilter::Material);
	const int32 MaterialStacks = Panel->GetVisibleStackCount();
	CheckS25(State, TEXT("filter_material"), MaterialStacks == 3,
	         FString::Printf(TEXT("visible=%d expected=3 (coal/plate/circuit)"), MaterialStacks));
	Panel->SetCategoryFilter(World::Game::FInvFilter::All);

	// ---- 6. 数字键 1-0 选快捷栏（真实按键注入） ----
	S25InjectKeyTap(PC, EKeys::Four);
	PC->PlayerTick(1.0f / 60.0f);
	const bool bKey4 = Panel->GetSelectedHotbar() == 3;
	S25InjectKeyTap(PC, EKeys::Zero);
	PC->PlayerTick(1.0f / 60.0f);
	const bool bKey0 = Panel->GetSelectedHotbar() == 9;
	CheckS25(State, TEXT("number_keys"), bKey4 && bKey0,
	         FString::Printf(TEXT("key4=%d key0=%d selected=%d"), bKey4 ? 1 : 0,
	                         bKey0 ? 1 : 0, Panel->GetSelectedHotbar()));

	// ---- 7. 双击装备（建筑 → 当前建造物） ----
	if (World::Game::FBuildSystem* Builder = Sim->GetBuildSystem())
	{
		Inventory.Clear();
		Inventory.SetSlot(2, World::Data::FindItemId("assembler"), 3);
		Panel->RefreshAll();
		Panel->HandleSlotDoubleClick(2);
		const World::Game::FBuildDef* Def = Builder->GetSelectedDef();
		const bool bEquipped = Def != nullptr && std::string(Def->Key) == "assembler" &&
		                       Panel->GetLastActionText().Contains(TEXT("双击装备"));
		CheckS25(State, TEXT("double_click_equip"), bEquipped,
		         FString::Printf(TEXT("selectedDef=%s action=\"%s\""),
		                         Def != nullptr ? UTF8_TO_TCHAR(Def->Key) : TEXT("none"),
		                         *Panel->GetLastActionText()));
	}

	// ---- 8. 悬停 tooltip ----
	Inventory.Clear();
	Inventory.SetSlot(10, World::Data::FindItemId("iron_plate"), 100);
	Panel->RefreshAll();
	Panel->HandleSlotHover(10, true);
	const FString Tooltip = Panel->GetTooltipLine();
	const bool bTooltip = Tooltip.Contains(TEXT("铁板")) && Tooltip.Contains(TEXT("堆叠上限"));
	CheckS25(State, TEXT("hover_tooltip"), bTooltip,
	         FString::Printf(TEXT("tooltip=\"%s\""), *Tooltip));
	Panel->HandleSlotHover(10, false);

	// ---- 9. AUR1 存档上限：内存 50 格，写档最多 18 叠 ----
	Inventory.Clear();
	for (int32 Index = 0; Index < 20; ++Index)
	{
		Inventory.SetSlot(World::Game::InventoryHotbarSlots + Index,
		                  World::Data::FindItemId("iron_plate"), 10);
	}
	// 同类物品会叠在同一格？SetSlot 直接覆盖，这里用 20 种不同物品更真实：
	Inventory.Clear();
	static const char* UniqueKeys[] = {
	    "magnetite_ore", "chalcopyrite_ore", "coal", "stone", "monazite_ore", "oilsands",
	    "iron_ingot", "copper_ingot", "steel_ingot", "iron_plate", "copper_plate",
	    "steel_plate", "stone_brick", "rare_crystal", "iron_gear", "copper_cable",
	    "circuit_board", "advanced_circuit", "electric_motor", "solid_fuel"};
	for (int32 Index = 0; Index < 20; ++Index)
	{
		Inventory.SetSlot(World::Game::InventoryHotbarSlots + Index,
		                  World::Data::FindItemId(UniqueKeys[Index]), 10);
	}
	Sim->GetRuntime().SyncPlayerFromInventory();
	const int32 Used = Inventory.UsedSlotCount();
	const int32 Persisted = static_cast<int32>(Sim->GetRuntime().GetPlayer().SlotCount);
	const bool bSaveCap = Used == 20 && Persisted == 18 && Inventory.UnpersistedStackCount() == 2;
	CheckS25(State, TEXT("save_cap_18"), bSaveCap,
	         FString::Printf(TEXT("used=%d persisted=%d unpersisted=%d"), Used, Persisted,
	                         Inventory.UnpersistedStackCount()));

	// 清理光标/面板状态。
	if (Inventory.HasCursor())
	{
		Inventory.ReturnCursorToInventory();
	}
	Panel->SetCategoryFilter(World::Game::FInvFilter::All);
	Panel->SetSelectedHotbar(0);
	Panel->RefreshAll();
	Hud->RefreshFromSimulation();

	UE_LOG(LogWorldS25, Display, TEXT("[S25][TEST] %s"), *Panel->GetStatusLine());
	if (State.Fail == 0)
	{
		UE_LOG(LogWorldS25, Display, TEXT("[S25][TEST] RESULT: PASS (%d checks)"), State.Pass);
	}
	else
	{
		UE_LOG(LogWorldS25, Error, TEXT("[S25][TEST] RESULT: FAIL (%d/%d) failed=[%s]"),
		       State.Fail, State.Pass + State.Fail, *State.FailList);
	}
}

bool TickS25Test(float DeltaSeconds)
{
	(void)DeltaSeconds;
	FS25TestState* State = GS25TestState.Get();
	if (State == nullptr || State->bDone)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	AFactoryPlayerController* PC = nullptr;
	USimSubsystem* Sim = nullptr;
	UFactoryHUDWidget* Hud = nullptr;
	UFactoryInventoryWidget* Panel = nullptr;
	FString Reason;
	if (!S25CommandsReady(World, PC, Sim, Hud, Panel, &Reason))
	{
		if (FPlatformTime::Seconds() - State->StartSeconds > 20.0)
		{
			UE_LOG(LogWorldS25, Error, TEXT("[S25][TEST] not ready: %s"), *Reason);
			State->bDone = true;
			if (State->bAutoQuit)
			{
				FPlatformMisc::RequestExit(true, TEXT("world.s25test"));
			}
			return false;
		}
		return true;
	}
	if (FPlatformTime::Seconds() < State->NextStepSeconds)
	{
		return true;
	}

	// 等待 Slate 完成一帧布局，再驱动面板。
	State->World = World;
	State->PC = PC;
	State->Sim = Sim;
	Hud->DismissWelcome();
	FillS25DemoInventory(Sim);
	if (!Hud->IsInventoryOpen())
	{
		Hud->ToggleInventory();
	}
	PC->SyncInputMode();
	RunS25Checks(World, PC, Sim, Hud, Panel, *State);
	State->bDone = true;
	if (State->bAutoQuit)
	{
		FPlatformMisc::RequestExit(State->Fail == 0 ? false : true, TEXT("world.s25test"));
	}
	return false;
}

// ---------------------------------------------------------------------------
// world.s25shot
// ---------------------------------------------------------------------------

struct FS25ShotState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	TWeakObjectPtr<USimSubsystem> Sim;
	int32 Step = 0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
};

TSharedPtr<FS25ShotState> GS25ShotState;
FTSTicker::FDelegateHandle GS25ShotTicker;

bool TickS25Shot(float DeltaSeconds)
{
	(void)DeltaSeconds;
	FS25ShotState* State = GS25ShotState.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	AFactoryPlayerController* PC = nullptr;
	USimSubsystem* Sim = nullptr;
	UFactoryHUDWidget* Hud = nullptr;
	UFactoryInventoryWidget* Panel = nullptr;
	FString Reason;
	if (!S25CommandsReady(World, PC, Sim, Hud, Panel, &Reason))
	{
		if (FPlatformTime::Seconds() > State->NextStepSeconds + 20.0)
		{
			UE_LOG(LogWorldS25, Error, TEXT("[S25][SHOT] not ready: %s"), *Reason);
			return false;
		}
		return true;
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
		Hud->DismissWelcome();
		FillS25DemoInventory(Sim);
		if (!Hud->IsInventoryOpen())
		{
			Hud->ToggleInventory();
		}
		PC->SyncInputMode();
		Panel->SetCategoryFilter(World::Game::FInvFilter::All);
		Panel->SortBackpack();
		Panel->SetSelectedHotbar(2);
		Panel->HandleSlotHover(14, false);
		Panel->ForceLayoutPrepass();
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldS25, Display, TEXT("[S25][SHOT] panel open: %s"), *Panel->GetStatusLine());
		State->NextStepSeconds = Now + 0.8;
		break;
	}
	case 1:
	{
		S25TakeScreenshot(TEXT("S25_inventory"));
		State->NextStepSeconds = Now + 0.7;
		break;
	}
	case 2:
	{
		// 拖拽：拿起铁板整叠，同时悬停铜矿显示 tooltip + 跟随光标的堆卡片。
		Panel->HandleSlotClick(17, /*bRightClick=*/false, false, false);
		Panel->HandleSlotHover(11, true);
		Panel->ForceLayoutPrepass();
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldS25, Display, TEXT("[S25][SHOT] drag: cursor=\"%s\" tooltip=\"%s\""),
		       *Panel->GetCursorText(), *Panel->GetTooltipLine());
		State->NextStepSeconds = Now + 0.5;
		break;
	}
	case 3:
	{
		S25TakeScreenshot(TEXT("S25_drag_tooltip"));
		State->NextStepSeconds = Now + 0.6;
		break;
	}
	case 4:
	{
		// 收尾：把光标放回、关闭面板、数字键 6 选第 6 格（0 基 5），截 HUD 快捷栏。
		if (Sim->GetInventory().HasCursor())
		{
			Sim->GetInventory().ReturnCursorToInventory();
		}
		Panel->HandleSlotHover(11, false);
		Panel->SetPanelVisible(false);
		PC->SyncInputMode();
		S25InjectKeyTap(PC, EKeys::Six);
		PC->PlayerTick(1.0f / 60.0f);
		Hud->RefreshFromSimulation();
		UE_LOG(LogWorldS25, Display,
		       TEXT("[S25][SHOT] hotbar: selected=%d hotbarLine=\"%s\" hotbarVisible=%d"),
		       Panel->GetSelectedHotbar(), *Hud->GetHotbarLine(),
		       Hud->IsHotbarVisible() ? 1 : 0);
		State->NextStepSeconds = Now + 0.7;
		break;
	}
	case 5:
	{
		S25TakeScreenshot(TEXT("S25_hotbar"));
		State->NextStepSeconds = Now + 0.8;
		break;
	}
	case 6:
	{
		if (State->bAutoQuit)
		{
			UE_LOG(LogWorldS25, Display, TEXT("[S25][SHOT] auto quit"));
			GLog->Flush();
			FPlatformMisc::RequestExit(true, TEXT("world.s25shot"));
		}
		return false;
	}
	default:
		break;
	}
	++State->Step;
	return true;
}

void PrintS25Status(UWorld* World)
{
	AFactoryPlayerController* PC = FindS25PC(World);
	USimSubsystem* Sim = FindS25Sim(World);
	UFactoryHUDWidget* Hud = PC != nullptr ? PC->GetHudWidget() : nullptr;
	UFactoryInventoryWidget* Panel = Hud != nullptr ? Hud->GetInventoryPanel() : nullptr;
	if (PC == nullptr || Sim == nullptr || Panel == nullptr)
	{
		UE_LOG(LogWorldS25, Warning, TEXT("[S25] stats: no controller/sim/panel"));
		return;
	}
	UE_LOG(LogWorldS25, Display, TEXT("[S25] stats: open=%d %s"),
	       Panel->IsPanelVisible() ? 1 : 0, *Panel->GetStatusLine());
	UE_LOG(LogWorldS25, Display, TEXT("[S25] stats: tooltip=\"%s\" filter=\"%s\""),
	       *Panel->GetTooltipLine(), *Panel->GetFilterLine());
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GS25TestCommand(
    TEXT("world.s25test"),
    TEXT("S25: drive real inventory handlers (drag swap/right split/shift/sort/filter/number keys/"
         "double click/tooltip/save cap). Usage: world.s25test [AutoQuit=0]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            AFactoryPlayerController* PC = FindS25PC(World);
            TSharedPtr<FS25TestState> State = MakeShared<FS25TestState>();
            State->World = World;
            State->PC = PC;
            State->Sim = FindS25Sim(World);
            State->bAutoQuit = Args.Num() > 0 && Args[0] != TEXT("0");
            State->StartSeconds = FPlatformTime::Seconds();
            State->NextStepSeconds = State->StartSeconds + 1.2;
            GS25TestState = State;
            if (GS25TestTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS25TestTicker);
            }
            GS25TestTicker = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateStatic(&TickS25Test), 0.05f);
            UE_LOG(LogWorldS25, Display, TEXT("[S25][TEST] armed autoQuit=%d"),
                   State->bAutoQuit ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS25ShotCommand(
    TEXT("world.s25shot"),
    TEXT("S25: 3x 1920x1080 screenshots (inventory / drag+tooltip / hotbar). "
         "Usage: world.s25shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            AFactoryPlayerController* PC = FindS25PC(World);
            TSharedPtr<FS25ShotState> State = MakeShared<FS25ShotState>();
            State->World = World;
            State->PC = PC;
            State->Sim = FindS25Sim(World);
            State->bAutoQuit = Args.Num() == 0 || Args[0] != TEXT("0");
            State->NextStepSeconds = FPlatformTime::Seconds() + 1.5;
            GS25ShotState = State;
            if (GS25ShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS25ShotTicker);
            }
            GS25ShotTicker = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateStatic(&TickS25Shot), 0.05f);
            UE_LOG(LogWorldS25, Display, TEXT("[S25][SHOT] armed autoQuit=%d"),
                   State->bAutoQuit ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS25StatusCommand(
    TEXT("world.s25inv"),
    TEXT("S25: print inventory panel status."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            (void)Args;
            PrintS25Status(World);
        }));
