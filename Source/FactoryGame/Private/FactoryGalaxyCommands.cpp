// world - SG1 随机星系：world.galaxy 控制台命令实现（UE 接线）。见 Public/FactoryGalaxyCommands.h。
//
// 命令：
//   world.galaxy                       打开星图（没有星图时用默认 seed 1 / 24 星系）
//   world.galaxy gen <seed> [count]    生成新星图并打开
//   world.galaxy map                   打开当前星图
//   world.galaxy close                 关闭星图，还原主 HUD 与输入模式
//   world.galaxy log [n]               把前 n 个星系的文本摘要打到日志（默认 12）
//   world.galaxy route <from> <to>     日志打印两个星系间的最短航线；星图开着且 from 为家时同步选中 to
//   world.galaxy select <id>           星图开着时选中该星系，右侧详情面板跟着换
//   world.galaxy hover <id>            强制悬浮该星系（无头截图里没有鼠标，用 -1 取消）
//   world.galaxy check                 三组固定参数：同参数两次生成校验和一致、连通、家在 0、航线字段合法
//   world.galaxy shot [name] [AutoQuit=1]  打开星图，约 1.5 s 后截图到 Saved/Screenshots/SG1/<name>.png
#include "FactoryGalaxyCommands.h"

#include "FactoryGalaxyMapWidget.h"
#include "FactoryHUDWidget.h"
#include "FactoryLoadingScreen.h"
#include "FactoryPlayerController.h"

#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "InputCoreTypes.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

#include <cstdint>
#include <string>

DEFINE_LOG_CATEGORY_STATIC(LogWorldGalaxy, Display, All);

// ---------------------------------------------------------------------------
// 子系统
// ---------------------------------------------------------------------------

void UFactoryGalaxySubsystem::GenerateCurrent(const World::Space::GalaxyConfig& InConfig)
{
	Config = InConfig;
	Map = World::Space::GenerateGalaxy(Config);
	bHasMap = true;
}

void UFactoryGalaxySubsystem::EnsureCurrent()
{
	if (!bHasMap)
	{
		GenerateCurrent(World::Space::GalaxyConfig{});
	}
}

namespace
{

UFactoryGalaxySubsystem* GalaxySubsystem(UWorld* InWorld)
{
	return InWorld != nullptr ? InWorld->GetSubsystem<UFactoryGalaxySubsystem>() : nullptr;
}

/// 打开星图：隐藏主 HUD、显示星图、切换到「游戏 + UI」输入（与 world.orbit 同一套做法）。
bool OpenGalaxyView(UWorld* InWorld, int32 SelectSystem)
{
	UFactoryGalaxySubsystem* Sub = GalaxySubsystem(InWorld);
	APlayerController* PC = InWorld != nullptr ? InWorld->GetFirstPlayerController() : nullptr;
	if (Sub == nullptr || PC == nullptr)
	{
		UE_LOG(LogWorldGalaxy, Warning, TEXT("[GALAXY][VIEW] no world or player controller"));
		return false;
	}
	Sub->EnsureCurrent();

	if (Sub->MapWidget == nullptr)
	{
		Sub->MapWidget = CreateWidget<UFactoryGalaxyMapWidget>(PC, UFactoryGalaxyMapWidget::StaticClass());
		if (Sub->MapWidget != nullptr)
		{
			Sub->MapWidget->AddToViewport(91);
		}
	}
	if (Sub->MapWidget == nullptr)
	{
		UE_LOG(LogWorldGalaxy, Error, TEXT("[GALAXY][VIEW] failed to create map widget"));
		return false;
	}

	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
	{
		if (UFactoryHUDWidget* Hud = FactoryPC->GetHudWidget())
		{
			Hud->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	Sub->MapWidget->SetMap(Sub->GetMap());
	if (SelectSystem >= 0)
	{
		Sub->MapWidget->SelectSystem(SelectSystem);
	}
	Sub->MapWidget->SetGalaxyVisible(true);

	PC->bShowMouseCursor = true;
	FInputModeGameAndUI InputMode;
	InputMode.SetHideCursorDuringCapture(false);
	InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	PC->SetInputMode(InputMode);

	UE_LOG(LogWorldGalaxy, Display, TEXT("[GALAXY][VIEW] opened %s"), *Sub->MapWidget->GetStatusLine());
	return true;
}

/// 关闭星图：隐藏星图、还原主 HUD 与输入模式（与 CloseOrbitView 同口径）。
void CloseGalaxyView(UWorld* InWorld)
{
	UFactoryGalaxySubsystem* Sub = GalaxySubsystem(InWorld);
	if (Sub != nullptr && Sub->MapWidget != nullptr)
	{
		Sub->MapWidget->SetGalaxyVisible(false);
	}
	APlayerController* PC = InWorld != nullptr ? InWorld->GetFirstPlayerController() : nullptr;
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
	{
		if (UFactoryHUDWidget* Hud = FactoryPC->GetHudWidget())
		{
			Hud->SetVisibility(ESlateVisibility::Visible);
		}
		FactoryPC->SyncInputMode();
	}
	else if (PC != nullptr)
	{
		PC->bShowMouseCursor = false;
		PC->SetInputMode(FInputModeGameOnly());
	}
	UE_LOG(LogWorldGalaxy, Display, TEXT("[GALAXY][VIEW] closed"));
}

/// 把 Core 的文本摘要逐行打到日志。
void LogGalaxyText(const std::string& Text)
{
	const FString Converted(UTF8_TO_TCHAR(Text.c_str()));
	TArray<FString> Lines;
	Converted.ParseIntoArrayLines(Lines, true);
	for (const FString& Line : Lines)
	{
		UE_LOG(LogWorldGalaxy, Display, TEXT("[GALAXY] %s"), *Line);
	}
}

/// 截图：Saved/Screenshots/SG1/<name>.png。
void TakeGalaxyShot(const FString& Name)
{
	const FString Directory =
		FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("SG1"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldGalaxy, Display, TEXT("[GALAXY][SHOT] requested %s"), *Path);
}

/// 等加载界面收掉后截图；需要时再等 1.5 s 退出（给截图留出渲染帧）。
void ScheduleGalaxyShot(UFactoryGalaxyMapWidget* View, const FString& Name, bool bAutoQuit)
{
	const double Start = FPlatformTime::Seconds();
	TWeakObjectPtr<UFactoryGalaxyMapWidget> WeakView(View);
	FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateLambda(
			[WeakView, Name, bAutoQuit, Start](float) -> bool
			{
				const double Elapsed = FPlatformTime::Seconds() - Start;
				if (Elapsed < 1.5)
				{
					return true;
				}
				// 无头跑的时候加载界面可能还在播，截到的是 55% 的 LOADING 页而不是星图。
				// 等它自然结束（最多 40 s），超时后强行跳过，保证一定有一帧干净的星图。
				if (UFactoryLoadingScreen::IsAnyActive())
				{
					if (Elapsed < 40.0)
					{
						return true;
					}
					UFactoryLoadingScreen::SkipAll();
					UE_LOG(LogWorldGalaxy, Warning,
						   TEXT("[GALAXY][SHOT] loading screen still active after %.1fs, skipped"), Elapsed);
				}
				// 点击链路的验收：用「照片中心点 → 命中测试」证明鼠标点在照片上能命中它自己。
				if (UFactoryGalaxyMapWidget* Painted = WeakView.Get())
				{
					const int32 SelectProbe = Painted->ProbeHitTest(Painted->GetSelectedSystem());
					const int32 HoverProbe = Painted->ProbeHitTest(Painted->GetForcedHover());
					UE_LOG(LogWorldGalaxy, Display,
						   TEXT("[GALAXY][HIT] select #%d probe=%d hover #%d probe=%d"),
						   Painted->GetSelectedSystem(), SelectProbe, Painted->GetForcedHover(), HoverProbe);
				}
				TakeGalaxyShot(Name);
				if (bAutoQuit)
				{
					const double QuitStart = FPlatformTime::Seconds();
					FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
						[QuitStart](float) -> bool
						{
							if (FPlatformTime::Seconds() - QuitStart < 1.5)
							{
								return true;
							}
							FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.galaxy shot"));
							return false;
						}));
				}
				return false;
			}),
		0.0f);
}

// ---------------------------------------------------------------------------
// world.galaxy check：固定三组参数的自检（同参数两次生成 → 校验和一致；连通；家在 0；航线字段合法）
// ---------------------------------------------------------------------------

struct FGalaxyCheckCase
{
	uint32 Seed;
	int32 Count;
};

int32 RunGalaxyCheck()
{
	const FGalaxyCheckCase Cases[] = {{42u, 24}, {1234u, 64}, {7u, 1}};
	int32 Failed = 0;
	for (const FGalaxyCheckCase& Entry : Cases)
	{
		World::Space::GalaxyConfig Config;
		Config.Seed = Entry.Seed;
		Config.SystemCount = Entry.Count;
		const World::Space::GalaxyMap First = World::Space::GenerateGalaxy(Config);
		const World::Space::GalaxyMap Second = World::Space::GenerateGalaxy(Config);

		const bool bDeterministic = First.Checksum() == Second.Checksum();
		const bool bConnected = World::Space::IsGalaxyConnected(First);
		const bool bHome = !First.Systems.empty() && First.Systems[0].bHome && First.HomeId == 0;
		const bool bCountOk = !First.Systems.empty() &&
							  First.Systems.size() <= static_cast<std::size_t>(Entry.Count);
		bool bLanesOk = true;
		for (const World::Space::GalaxyLane& Lane : First.Lanes)
		{
			if (!(Lane.A < Lane.B) || static_cast<int32>(Lane.TravelTicks) < World::Space::GalaxyLaneMinTicks)
			{
				bLanesOk = false;
			}
		}

		// v2 天体配额：白矮星 / 中子星 / 黑洞 分别在 8 / 16 / 24 个系统起必定出现。
		bool bHasWhiteDwarf = false;
		bool bHasNeutron = false;
		bool bHasBlackHole = false;
		for (const World::Space::GalaxySystem& Sys : First.Systems)
		{
			bHasWhiteDwarf = bHasWhiteDwarf || Sys.Star == World::Space::GalaxyStarClass::WhiteDwarf;
			bHasNeutron = bHasNeutron || Sys.Star == World::Space::GalaxyStarClass::NeutronStar;
			bHasBlackHole = bHasBlackHole || Sys.Star == World::Space::GalaxyStarClass::BlackHole;
		}
		const int32 Placed = static_cast<int32>(First.Systems.size());
		const bool bRemnantsOk = (Placed < 8 || bHasWhiteDwarf) && (Placed < 16 || bHasNeutron) &&
								 (Placed < 24 || bHasBlackHole);
		const bool bNebulaeOk = First.Nebulae.size() == static_cast<std::size_t>(Config.NebulaCount);

		const bool bOk = bDeterministic && bConnected && bHome && bCountOk && bLanesOk && bRemnantsOk && bNebulaeOk;
		if (!bOk)
		{
			++Failed;
		}
		UE_LOG(LogWorldGalaxy, Display,
			   TEXT("[GALAXY][CHECK] seed=%u req=%d systems=%d lanes=%d nebulae=%d deterministic=%d connected=%d home=%d lanes_ok=%d remnants_ok=%d checksum=%016llx -> %s"),
			   static_cast<unsigned int>(Entry.Seed), Entry.Count, Placed,
			   static_cast<int32>(First.Lanes.size()), static_cast<int32>(First.Nebulae.size()),
			   bDeterministic ? 1 : 0, bConnected ? 1 : 0, bHome ? 1 : 0, bLanesOk ? 1 : 0,
			   bRemnantsOk ? 1 : 0, static_cast<unsigned long long>(First.Checksum()),
			   bOk ? TEXT("PASS") : TEXT("FAIL"));
	}
	UE_LOG(LogWorldGalaxy, Display, TEXT("[GALAXY][CHECK] %s (%d failed of %d)"),
		   Failed == 0 ? TEXT("PASS") : TEXT("FAIL"), Failed, static_cast<int32>(UE_ARRAY_COUNT(Cases)));
	return Failed;
}

} // namespace

// ---------------------------------------------------------------------------
// 控制台命令
// ---------------------------------------------------------------------------

static FAutoConsoleCommandWithWorldAndArgs GWorldGalaxyCommand(
	TEXT("world.galaxy"),
	TEXT("SG1: deterministic random galaxy map. Usage: world.galaxy [gen <seed> [count] | map | "
		 "close | log [n] | route <from> <to> | select <id> | hover <id> | check | shot [name] [AutoQuit=1]]"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* InWorld)
		{
			if (InWorld == nullptr)
			{
				UE_LOG(LogWorldGalaxy, Error, TEXT("[GALAXY] no world"));
				return;
			}
			const FString Mode = Args.Num() >= 1 ? Args[0].ToLower() : TEXT("map");

			if (Mode == TEXT("check"))
			{
				RunGalaxyCheck();
				return;
			}
			if (Mode == TEXT("close"))
			{
				CloseGalaxyView(InWorld);
				return;
			}

			UFactoryGalaxySubsystem* Sub = GalaxySubsystem(InWorld);
			if (Sub == nullptr)
			{
				UE_LOG(LogWorldGalaxy, Error, TEXT("[GALAXY] subsystem unavailable"));
				return;
			}

			if (Mode == TEXT("gen"))
			{
				if (Args.Num() < 2)
				{
					UE_LOG(LogWorldGalaxy, Error, TEXT("[GALAXY] usage: world.galaxy gen <seed> [count]"));
					return;
				}
				World::Space::GalaxyConfig Config;
				Config.Seed = static_cast<uint32>(FCString::Atoi64(*Args[1]));
				if (Args.Num() >= 3)
				{
					Config.SystemCount = FCString::Atoi(*Args[2]);
				}
				Sub->GenerateCurrent(Config);
				const World::Space::GalaxyMap& Map = Sub->GetMap();
				UE_LOG(LogWorldGalaxy, Display,
					   TEXT("[GALAXY][GEN] seed=%u requested=%d systems=%d lanes=%d checksum=%016llx"),
					   static_cast<unsigned int>(Map.Seed), Config.SystemCount,
					   static_cast<int32>(Map.Systems.size()), static_cast<int32>(Map.Lanes.size()),
					   static_cast<unsigned long long>(Map.Checksum()));
				OpenGalaxyView(InWorld, -1);
				return;
			}

			if (Mode == TEXT("log"))
			{
				Sub->EnsureCurrent();
				const int32 Count = Args.Num() >= 2 ? FCString::Atoi(*Args[1]) : 12;
				LogGalaxyText(World::Space::FormatGalaxyText(Sub->GetMap(), Count));
				return;
			}

			if (Mode == TEXT("route"))
			{
				Sub->EnsureCurrent();
				if (Args.Num() < 3)
				{
					UE_LOG(LogWorldGalaxy, Error, TEXT("[GALAXY] usage: world.galaxy route <from> <to>"));
					return;
				}
				const World::Space::GalaxyMap& Map = Sub->GetMap();
				const int32 From = FCString::Atoi(*Args[1]);
				const int32 To = FCString::Atoi(*Args[2]);
				const int32 Count = static_cast<int32>(Map.Systems.size());
				if (From < 0 || From >= Count || To < 0 || To >= Count)
				{
					UE_LOG(LogWorldGalaxy, Error, TEXT("[GALAXY][ROUTE] ids must be in 0..%d"), Count - 1);
					return;
				}
				const World::Space::GalaxyRoute Route = World::Space::FindGalaxyRoute(
					Map, static_cast<std::uint16_t>(From), static_cast<std::uint16_t>(To));
				FString PathText;
				for (std::uint16_t Id : Route.Path)
				{
					if (!PathText.IsEmpty())
					{
						PathText += TEXT(" -> ");
					}
					PathText += FString::Printf(TEXT("#%d"), static_cast<int32>(Id));
				}
				const int32 Hops =
					Route.bFound && !Route.Path.empty() ? static_cast<int32>(Route.Path.size()) - 1 : -1;
				UE_LOG(LogWorldGalaxy, Display,
					   TEXT("[GALAXY][ROUTE] %d -> %d found=%d hops=%d ticks=%d path=%s"), From, To,
					   Route.bFound ? 1 : 0, Hops, Route.TravelTicks, *PathText);
				if (Sub->MapWidget != nullptr && Sub->MapWidget->IsGalaxyOpen() &&
					From == static_cast<int32>(Map.HomeId))
				{
					Sub->MapWidget->SelectSystem(To);
				}
				return;
			}

			if (Mode == TEXT("select") || Mode == TEXT("hover"))
			{
				Sub->EnsureCurrent();
				const int32 Count = static_cast<int32>(Sub->GetMap().Systems.size());
				if (Args.Num() < 2)
				{
					UE_LOG(LogWorldGalaxy, Error, TEXT("[GALAXY] usage: world.galaxy %s <id>"), *Mode);
					return;
				}
				const int32 Id = FCString::Atoi(*Args[1]);
				if (Id < 0 || Id >= Count)
				{
					UE_LOG(LogWorldGalaxy, Error, TEXT("[GALAXY][%s] ids must be in 0..%d"),
						   *Mode.ToUpper(), Count - 1);
					return;
				}
				if (Sub->MapWidget == nullptr || !Sub->MapWidget->IsGalaxyOpen())
				{
					OpenGalaxyView(InWorld, -1);
				}
				if (Sub->MapWidget == nullptr)
				{
					UE_LOG(LogWorldGalaxy, Error, TEXT("[GALAXY][%s] map widget unavailable"), *Mode.ToUpper());
					return;
				}
				if (Mode == TEXT("hover"))
				{
					// 无头运行时没有真实鼠标事件，用强制悬浮把名牌画出来。
					Sub->MapWidget->SetForcedHover(Id);
					UE_LOG(LogWorldGalaxy, Display, TEXT("[GALAXY][HOVER] %d"), Id);
				}
				else
				{
					Sub->MapWidget->SelectSystem(Id);
					UE_LOG(LogWorldGalaxy, Display, TEXT("[GALAXY][SELECT] %s"),
						   *Sub->MapWidget->GetStatusLine());
				}
				return;
			}

			if (Mode == TEXT("shot"))
			{
				const FString Name = Args.Num() >= 2 ? Args[1] : FString(TEXT("galaxy_map"));
				const bool bAutoQuit = Args.Num() < 3 || Args[2] != TEXT("0");
				if (Sub->MapWidget == nullptr || !Sub->MapWidget->IsGalaxyOpen())
				{
					OpenGalaxyView(InWorld, -1);
				}
				ScheduleGalaxyShot(Sub->MapWidget, Name, bAutoQuit);
				return;
			}

			if (Mode == TEXT("map") || Mode.IsEmpty())
			{
				OpenGalaxyView(InWorld, -1);
				return;
			}

			UE_LOG(LogWorldGalaxy, Warning,
				   TEXT("[GALAXY] unknown mode '%s'. Usage: world.galaxy [gen <seed> [count] | map | close | log [n] | route <from> <to> | select <id> | hover <id> | check | shot [name] [AutoQuit=1]]"),
				   *Mode);
		}));
