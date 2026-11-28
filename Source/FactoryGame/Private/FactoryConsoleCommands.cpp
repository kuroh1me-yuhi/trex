// world - 控制台命令：S5 的 world.spawn100/step/save/load/stats（S43：自测/压测/演示/试玩预设命令已删）
//
// 这些命令是「无 GUI 验证」入口：可以在编辑器命令行、PIE 控制台执行，
// 也可以写成 UnrealEditor-Cmd -ExecCmds="world.spawn100 100, world.quit"。
#include "HAL/IConsoleManager.h"
#include "Misc/CString.h"

#include "Engine/World.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "FactoryUITheme.h" // S37：纸箱标签复用 UI 的物品图标缓存
#include "TimerManager.h"
#include "UnrealClient.h"
#include "EngineUtils.h"
#include "FactoryGame/Core/S8/T2Demo.h"
#include "FactoryGame/Core/S8/TechSlice.h"
#include "FactoryHUDWidget.h"
#include "FactoryPlayerController.h"
#include "FactoryPowerOverlay.h"
#include "FactoryTerrainBuildOps.h"
#include "FactoryWorldView.h"
#include "FactorySim/Core/Generated/DataTables.h"
#include "FactorySim/Core/World/OreGenerator.h"
#include "SimSubsystem.h"
#include "Engine/GameViewportClient.h"

#include <string>
#include <vector>
#include <algorithm>

DEFINE_LOG_CATEGORY_STATIC(LogWorldConsole, Log, All);

namespace
{

USimSubsystem* FindSim(UWorld* World)
{
	return World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
}

void LogNoSim(const TCHAR* CommandName)
{
	UE_LOG(LogWorldConsole, Warning,
	       TEXT("[S5] %s: no USimSubsystem in this world (is this a game/PIE world?)"), CommandName);
}

/** world.spawn100 [Count] [OriginX] [OriginY] */
void HandleSpawn100(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.spawn100"));
		return;
	}

	const int32 Count = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 100;
	const int32 OriginX = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 0;
	const int32 OriginY = Args.Num() > 2 ? FCString::Atoi(*Args[2]) : 0;

	const int32 Built = Sim->SpawnTestMachines(Count, OriginX, OriginY);
	UE_LOG(LogWorldConsole, Display,
	       TEXT("[S5] world.spawn100: requested=%d built=%d machines=%d belts=%d"), Count, Built,
	       Sim->GetMachineCount(), Sim->GetBeltCount());
}

/** world.step [Steps] */
void HandleStep(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.step"));
		return;
	}
	const int32 Steps = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 10;
	const int32 Ran = Sim->StepSimulation(Steps);
	UE_LOG(LogWorldConsole, Display, TEXT("[S5] world.step: %d steps (tick=%llu)"), Ran,
	       static_cast<unsigned long long>(Sim->GetRuntime().GetWorld().Tick()));
}

/** world.save [Slot] */
void HandleSave(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.save"));
		return;
	}
	const FString Slot = Args.Num() > 0 ? Args[0] : TEXT("S5");
	UE_LOG(LogWorldConsole, Display, TEXT("[S5] world.save: %s"), Sim->SaveGameToSlot(Slot) ? TEXT("ok") : TEXT("failed"));
}

/** world.load [Slot] */
void HandleLoad(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.load"));
		return;
	}
	const FString Slot = Args.Num() > 0 ? Args[0] : TEXT("S5");
	UE_LOG(LogWorldConsole, Display, TEXT("[S5] world.load: %s"), Sim->LoadGameFromSlot(Slot) ? TEXT("ok") : TEXT("failed"));
}

/** world.stats */
void HandleStats(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.stats"));
		return;
	}
	const World::Game::FSimRuntime::FMetrics& Metrics = Sim->GetMetrics();
	UE_LOG(LogWorldConsole, Display,
	       TEXT("[S5] world.stats: tick=%llu machines=%d belts=%d power=%d%% simSteps=%llu ms/step=%.4f"),
	       static_cast<unsigned long long>(Sim->GetRuntime().GetWorld().Tick()), Sim->GetMachineCount(),
	       Sim->GetBeltCount(), Sim->GetPowerSupplyPercent(),
	       static_cast<unsigned long long>(Metrics.TotalSteps), Metrics.SimMsPerStep);
}

/**
 * world.quit：强制退出进程。
 *
 * 为什么需要它：本机 `-ExecCmds="quit"` 在编辑器/游戏模式下都会被引擎的退出流程
 * 吞掉（日志里 Cmd: quit 已执行，进程继续 tick），无头验收会一直挂着。
 * world.quit 先 flush 日志再 RequestExit(true)，给 CI/S6 一个确定的退出点。
 */
void HandleQuit()
{
	UE_LOG(LogWorldConsole, Display, TEXT("[S5] world.quit: flushing log and requesting forced exit"));
	GLog->Flush();
	FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.quit"));
}

/**
 * world.quitdelay [Seconds]：等 N 秒再强制退出（默认 3 秒）。
 *
 * 给「双击启动器」的自动化验收用：窗口化跑几秒让 HUD 真的上屏/显示键位提示，
 * 然后自己退出，脚本才能拿到确定的退出码 0。
 */
void HandleQuitDelay(const TArray<FString>& Args, UWorld* World)
{
	const float Seconds = Args.Num() > 0 ? FMath::Clamp(FCString::Atof(*Args[0]), 0.2f, 120.0f) : 3.0f;
	if (World == nullptr)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S9.5] world.quitdelay: no world"));
		return;
	}
	FTimerHandle Timer;
	const FTimerDelegate Delegate = FTimerDelegate::CreateLambda([]()
	{
		UE_LOG(LogWorldConsole, Display, TEXT("[S9.5] world.quitdelay: flushing log and exiting"));
		GLog->Flush();
		FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.quitdelay"));
	});
	World->GetTimerManager().SetTimer(Timer, Delegate, Seconds, false);
	UE_LOG(LogWorldConsole, Display, TEXT("[S9.5] world.quitdelay: exit in %.1f s"), Seconds);
}

/**
 * world.s12shots [Prefix] [AutoQuit]
 *
 * S12 视觉证据：跑同一套 T2 布局到 360 tick（分流/合流都有物品在动），
 * 1080p 两张 PNG：① 整条 T2 产线 ② 分流器/合流器近景。
 * 写到 Saved/Screenshots/S12/；需要真实 RHI（-RenderOffscreen -ForceRes）。
 */
void HandleS12Shots(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	AFactoryPlayerController* FactoryPC =
	    World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController()) : nullptr;
	if (Sim == nullptr || !Sim->IsRuntimeReady() || FactoryPC == nullptr)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S12] world.s12shots: sim or player controller not ready"));
		return;
	}

	const FString Prefix = Args.Num() > 0 ? Args[0] : TEXT("S12");
	const bool bAutoQuit = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : true;
	// S13.3：第三个参数是日志/目录标签（world.pipeshots 传 S13.3）。
	const FString Tag = Args.Num() > 2 && !Args[2].IsEmpty() ? Args[2] : TEXT("S12");

	Sim->ResetSimulation(20261117);
	World::Game::FT2DemoConfig Config;
	Config.MaxTicks = 360;
	Config.bVisualOnly = true;
	const World::Game::FT2DemoReport Report = World::Game::RunT2Demo(
	    Sim->GetRuntime().GetWorld(), Sim->GetRuntime().GetTerrain(), Sim->GetInventory(),
	    Sim->GetOreField(), Config);
	UE_LOG(LogWorldConsole, Display,
	       TEXT("[%s] shot demo: origin=(%d,%d) splitter=(%d,%d) merger=(%d,%d) tick=%d checksum=%llx"),
	       *Tag,
	       Report.OriginX, Report.OriginY, Report.SplitterX, Report.SplitterY, Report.MergerX,
	       Report.MergerY, Report.Ticks, static_cast<unsigned long long>(Report.Checksum));

	// 截图里让分流/合流显示为「已解锁」，并隐藏电力覆盖层（蓝色连线会挡住实体细节）。
	World::Sim::SimWorld& SimWorld = Sim->GetRuntime().GetWorld();
	SimWorld.MarkTechResearched(World::Data::FindTechId("flow_control"));
	for (TActorIterator<AFactoryPowerOverlay> It(World); It; ++It)
	{
		It->SetActorHiddenInGame(true);
	}
	if (UFactoryHUDWidget* Hud = FactoryPC->GetHudWidget())
	{
		Hud->DismissWelcome();
		Hud->RefreshFromSimulation();
	}

	// 整条产线：相机拉高，镜头中心落在布局中部。
	FactoryPC->bFreezeGhostFromMouse = true;
	FactoryPC->BuildCameraHeightCm = Tag == TEXT("S13.3") ? 2600.0f : 3000.0f;
	const std::int32_t CenterX = Report.OriginX + 10;
	const std::int32_t CenterY = Report.OriginY;
	if (APawn* MyPawn = FactoryPC->GetPawn())
	{
		const float Ground = static_cast<float>(Sim->GetRuntime().GroundHeightCm(CenterX, CenterY));
		MyPawn->SetActorLocation(FVector(CenterX * 100.0f, CenterY * 100.0f, Ground + 520.0f));
	}
	FactoryPC->EnterBuildCamera();
	FactoryPC->SelectBuildIndex(20); // 建造栏 21 = 分流器
	if (Sim->GetBuildSystem() != nullptr)
	{
		Sim->GetBuildSystem()->SetRotation(1);
	}

	const FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), Tag);
	IFileManager::Get().MakeDirectory(*Dir, true);
	const FString LinePath = FPaths::Combine(Dir, Prefix + TEXT("_line.png"));
	const FString FlowPath = FPaths::Combine(Dir, Prefix + TEXT("_flow.png"));

	auto TakeShot = [Tag](const FString& Path, bool bShowUI)
	{
		FScreenshotRequest::RequestScreenshot(Path, bShowUI, /*bAddFilenameSuffix=*/false);
		UE_LOG(LogWorldConsole, Display, TEXT("[%s] shot requested: %s (ui=%d)"), *Tag, *Path,
		       bShowUI ? 1 : 0);
	};

	FTimerHandle LineShotTimer;
	World->GetTimerManager().SetTimer(
	    LineShotTimer,
	    FTimerDelegate::CreateLambda([TakeShot, LinePath]() { TakeShot(LinePath, true); }), 1.4f,
	    false);

	// 近景：镜头降到分流器与合流器之间，关 HUD，两个实体和带上的物品都能看清。
	FTimerHandle ClosePrepTimer;
	World->GetTimerManager().SetTimer(
	    ClosePrepTimer,
	    FTimerDelegate::CreateLambda([FactoryPC, Report, Sim, Tag]()
	    {
		    FactoryPC->BuildCameraHeightCm = Tag == TEXT("S13.3") ? 1150.0f : 2100.0f;
		    if (APawn* MyPawn = FactoryPC->GetPawn())
		    {
			    const std::int32_t CenterTileX = (Report.SplitterX + Report.MergerX) / 2;
			    const std::int32_t CenterTileY = (Report.SplitterY + Report.MergerY) / 2;
			    const float Ground =
			        static_cast<float>(Sim->GetRuntime().GroundHeightCm(CenterTileX, CenterTileY));
			    MyPawn->SetActorLocation(
			        FVector(CenterTileX * 100.0f, CenterTileY * 100.0f, Ground + 360.0f));
		    }
	    }),
	    2.0f, false);
	FTimerHandle FlowShotTimer;
	World->GetTimerManager().SetTimer(
	    FlowShotTimer, FTimerDelegate::CreateLambda([TakeShot, FlowPath]() { TakeShot(FlowPath, false); }),
	    2.8f, false);

	FTimerHandle PrintTimer;
	World->GetTimerManager().SetTimer(
	    PrintTimer,
	    FTimerDelegate::CreateLambda([LinePath, FlowPath, Tag]()
	    {
		    UE_LOG(LogWorldConsole, Display, TEXT("[%s] shot files: line=%s flow=%s"), *Tag,
		           *LinePath, *FlowPath);
	    }),
	    3.4f, false);

	if (bAutoQuit)
	{
		FTimerHandle QuitTimer;
		World->GetTimerManager().SetTimer(
		    QuitTimer,
		    FTimerDelegate::CreateLambda([Tag]()
		    {
			    UE_LOG(LogWorldConsole, Display, TEXT("[%s] shot: auto quit"), *Tag);
			    GLog->Flush();
			    FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.s12shots"));
		    }),
		    4.2f, false);
	}
}

// 展示管环的一格（方向约定：0=+Y 1=+X 2=-Y 3=-X）。
struct FS35RingTile
{
	std::int32_t X = 0;
	std::int32_t Y = 0;
	std::uint8_t Direction = 1;
};

/** 5×5 外圈 16 格，顺时针一圈；闭环才能让塞进去的物品一直循环、每格恒满。 */
std::vector<FS35RingTile> MakeS35RingTiles(std::int32_t OriginX, std::int32_t OriginY,
                                           std::int32_t Side)
{
	std::vector<FS35RingTile> Tiles;
	for (std::int32_t X = 0; X < Side; ++X)
	{
		Tiles.push_back(FS35RingTile{OriginX + X, OriginY, 1});
	}
	for (std::int32_t Y = 1; Y < Side; ++Y)
	{
		Tiles.push_back(FS35RingTile{OriginX + Side - 1, OriginY + Y, 0});
	}
	for (std::int32_t X = Side - 2; X >= 0; --X)
	{
		Tiles.push_back(FS35RingTile{OriginX + X, OriginY + Side - 1, 3});
	}
	for (std::int32_t Y = Side - 2; Y >= 1; --Y)
	{
		Tiles.push_back(FS35RingTile{OriginX, OriginY + Y, 2});
	}
	return Tiles;
}

/**
 * world.s35shots [Prefix=S35] [AutoQuit=1]
 *
 * S35 视觉证据：透明塑料管壁 + 管内纸箱。跑同一套 T2 布局到 900 tick（管道里都有货），
 * 从管轴方向拍三张 1080p PNG：
 *   ① S35_01_pipe_boxes        顺管轴看，纸箱在管壁里排成一串
 *   ② S35_02_pipe_icon_close   极近景，箱面物品图标可辨认
 *   ③ S35_03_line_overview     整条产线远景（带 HUD）
 *   ⑥⑦ S38 管壁近景（真实塑料 PBR 的反光/微划痕）
 * 写到 Saved/Screenshots/S35/；需要真实 RHI（-RenderOffscreen -ForceRes）。
 */
void HandleS35Shots(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	AFactoryPlayerController* FactoryPC =
	    World != nullptr ? Cast<AFactoryPlayerController>(World->GetFirstPlayerController()) : nullptr;
	if (Sim == nullptr || !Sim->IsRuntimeReady() || FactoryPC == nullptr)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S35] world.s35shots: sim or player controller not ready"));
		return;
	}

	const FString Prefix = Args.Num() > 0 ? Args[0] : TEXT("S35");
	const bool bAutoQuit = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : true;

	Sim->ResetSimulation(20261117);
	World::Game::FT2DemoConfig Config;
	Config.MaxTicks = 900;
	Config.bVisualOnly = true;
	const World::Game::FT2DemoReport Report =
	    World::Game::RunT2Demo(Sim->GetRuntime().GetWorld(), Sim->GetRuntime().GetTerrain(),
	                           Sim->GetInventory(), Sim->GetOreField(), Config);
	UE_LOG(LogWorldConsole, Display,
	       TEXT("[S35] shot demo: origin=(%d,%d) splitter=(%d,%d) merger=(%d,%d) tick=%d checksum=%llx"),
	       Report.OriginX, Report.OriginY, Report.SplitterX, Report.SplitterY, Report.MergerX,
	       Report.MergerY, Report.Ticks, static_cast<unsigned long long>(Report.Checksum));

	for (TActorIterator<AFactoryPowerOverlay> It(World); It; ++It)
	{
		It->SetActorHiddenInGame(true);
	}
	if (UFactoryHUDWidget* Hud = FactoryPC->GetHudWidget())
	{
		Hud->DismissWelcome();
		Hud->RefreshFromSimulation();
	}

	// 选一根「有货、两端都接到别的管、不是泵」的直管当主角：接口处有 0.30 m 接头方块，
	// 中段才能从侧面看到纸箱；Y 轴向（Rotation&3==0）便于顺着管轴拍。
	const std::vector<World::Sim::PipeNode>& Nodes = Sim->GetRuntime().GetWorld().Pipes().Nodes();
	auto IsAliveAt = [&Nodes](std::int32_t X, std::int32_t Y) -> bool
	{
		for (const World::Sim::PipeNode& Node : Nodes)
		{
			if (Node.bAlive && Node.X == X && Node.Y == Y)
			{
				return true;
			}
		}
		return false;
	};

	const float TileSize = static_cast<float>(World::Game::TileSizeCm);
	bool bFound = false;
	World::Sim::PipeNode Best{};
	std::int32_t BestScore = -1;
	for (const World::Sim::PipeNode& Node : Nodes)
	{
		if (!Node.bAlive || Node.Count == 0 || Node.ItemId == World::Data::InvalidId)
		{
			continue;
		}
		if (Node.Kind == World::Sim::PipeNodeKind::Pump)
		{
			continue;
		}
		std::int32_t Degree = 0;
		if (IsAliveAt(Node.X, Node.Y + 1)) { ++Degree; }
		if (IsAliveAt(Node.X + 1, Node.Y)) { ++Degree; }
		if (IsAliveAt(Node.X, Node.Y - 1)) { ++Degree; }
		if (IsAliveAt(Node.X - 1, Node.Y)) { ++Degree; }
		if (Degree != 2)
		{
			continue;
		}
		// 越靠近分流器/合流器之间的中段越好；Y 轴向再加分。
		const std::int32_t MidX = (Report.SplitterX + Report.MergerX) / 2;
		const std::int32_t MidY = (Report.SplitterY + Report.MergerY) / 2;
		std::int32_t Score = 1000 - (FMath::Abs(Node.X - MidX) + FMath::Abs(Node.Y - MidY)) * 10;
		if ((Node.Rotation & 3) == 0)
		{
			Score += 200;
		}
		if (Score > BestScore)
		{
			BestScore = Score;
			Best = Node;
			bFound = true;
		}
	}

	AFactoryWorldView* View = nullptr;
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		View = *It;
		break;
	}
	const FVector LineCenter((Report.OriginX + 10) * TileSize, Report.OriginY * TileSize,
	                         static_cast<float>(Sim->GetRuntime().GroundHeightCm(Report.OriginX + 10,
	                                                                               Report.OriginY)));
	if (!bFound)
	{
		// T2 产线的管道只在转运那一两 tick 里装着件，抓不到也不影响交付：
		// 纸箱近景由下面自建的「展示管环」保证（每格 4 件、8 种物品轮换）。
		UE_LOG(LogWorldConsole, Warning,
		       TEXT("[S35] world.s35shots: no T2 pipe node had items at tick %d (line overview only)"),
		       Report.Ticks);
	}
	const FVector PipeCenter =
	    bFound ? FVector(Best.X * TileSize + TileSize * 0.5f, Best.Y * TileSize + TileSize * 0.5f,
	                     static_cast<float>(Sim->GetRuntime().GroundHeightCm(Best.X, Best.Y)) + 24.0f)
	           : LineCenter;

	// ---- 展示管：闭环 16 格，每格塞 4 件、8 种物品轮换 ----
	// 只用既有的 SimCommand::BuildPipe / SeedPipeItem：
	// 不改 sim 规则、不写存档，只在这个视觉演示的临时世界状态里摆出可拍的证据。
	static const TCHAR* const ShowcaseItemKeys[] = {
	    TEXT("iron_plate"),      TEXT("iron_gear"),   TEXT("copper_plate"),
	    TEXT("steel_plate"),     TEXT("electric_motor"), TEXT("circuit_board"),
	    TEXT("advanced_circuit"), TEXT("coal")};
	constexpr std::int32_t ShowcaseSide = 5;
	const std::uint16_t PipeDefId = World::Data::FindMachineId("pipe_t1");
	World::Sim::SimWorld& SimWorldRef = Sim->GetRuntime().GetWorld();
	std::vector<FS35RingTile> ShowcaseTiles;
	bool bShowcaseBuilt = false;
	const FIntPoint ShowcaseOrigins[] = {FIntPoint(Report.OriginX + 2, Report.OriginY + 8),
	                                     FIntPoint(Report.OriginX + 12, Report.OriginY + 8),
	                                     FIntPoint(Report.OriginX + 2, Report.OriginY + 16),
	                                     FIntPoint(Report.OriginX + 2, Report.OriginY - 8),
	                                     FIntPoint(Report.OriginX + 2, Report.OriginY - 16)};
	for (const FIntPoint& Origin : ShowcaseOrigins)
	{
		const std::int32_t OriginX = Origin.X;
		const std::int32_t OriginY = Origin.Y;
		const std::vector<FS35RingTile> Tiles = MakeS35RingTiles(OriginX, OriginY, ShowcaseSide);
		// 整块 5×5（含环内）都要是空地：不能压在机器/管道上，海水上也不能建。
		bool bFree = true;
		for (std::int32_t DX = 0; DX < ShowcaseSide && bFree; ++DX)
		{
			for (std::int32_t DY = 0; DY < ShowcaseSide; ++DY)
			{
				const std::int32_t TX = OriginX + DX;
				const std::int32_t TY = OriginY + DY;
				const World::WorldGen::TerrainArchetype Archetype =
				    Sim->GetRuntime().GetTerrain().SampleArchetype(TX, TY);
				if (Archetype == World::WorldGen::TerrainArchetype::Ocean ||
				    SimWorldRef.FindMachineAt(TX, TY) != nullptr ||
				    SimWorldRef.FindPipeAt(TX, TY) != nullptr)
				{
					bFree = false;
					break;
				}
			}
		}
		if (!bFree)
		{
			continue;
		}

		for (const FS35RingTile& Tile : Tiles)
		{
			SimWorldRef.Enqueue(
			    World::Sim::SimCommand::BuildPipe(Tile.X, Tile.Y, PipeDefId, Tile.Direction));
		}
		Sim->GetRuntime().StepFixed(1);
		for (std::size_t Index = 0; Index < Tiles.size(); ++Index)
		{
			const std::uint16_t ItemId = World::Data::FindItemId(TCHAR_TO_UTF8(
			    ShowcaseItemKeys[Index % UE_ARRAY_COUNT(ShowcaseItemKeys)]));
			if (ItemId == World::Data::InvalidId)
			{
				continue;
			}
			SimWorldRef.Enqueue(
			    World::Sim::SimCommand::SeedPipeItem(Tiles[Index].X, Tiles[Index].Y, ItemId, 4));
		}
		Sim->GetRuntime().StepFixed(1);

		std::int32_t Built = 0;
		for (const FS35RingTile& Tile : Tiles)
		{
			if (SimWorldRef.FindPipeAt(Tile.X, Tile.Y) != nullptr)
			{
				++Built;
			}
		}
		ShowcaseTiles = Tiles;
		bShowcaseBuilt = Built > 0;
		UE_LOG(LogWorldConsole, Display,
		       TEXT("[S35] showcase ring: origin=(%d,%d) built=%d/%d itemKinds=%d"), OriginX, OriginY,
		       Built, static_cast<int32>(Tiles.size()),
		       static_cast<int>(UE_ARRAY_COUNT(ShowcaseItemKeys)));
		if (bShowcaseBuilt)
		{
			break;
		}
	}

	// 西南角那一格当近景主角（南边直管段，方向 +X），环中心用于全景机位。
	FVector FocusCenter = LineCenter;
	FVector ShowcaseCenter = LineCenter;
	FVector ShowcaseFocus = LineCenter;
	if (bShowcaseBuilt && ShowcaseTiles.size() > 2)
	{
		const FS35RingTile& FocusTile = ShowcaseTiles[2];
		const float FocusGround = static_cast<float>(
		    Sim->GetRuntime().GroundHeightCm(FocusTile.X, FocusTile.Y));
		FocusCenter = FVector(FocusTile.X * TileSize + TileSize * 0.5f,
		                      FocusTile.Y * TileSize + TileSize * 0.5f, FocusGround + 24.0f);
		const FS35RingTile& RingOriginTile = ShowcaseTiles[0];
		ShowcaseCenter =
		    FVector((RingOriginTile.X + 2) * TileSize + TileSize * 0.5f,
		            (RingOriginTile.Y + 2) * TileSize + TileSize * 0.5f,
		            static_cast<float>(Sim->GetRuntime().GroundHeightCm(RingOriginTile.X + 2,
	                                                              RingOriginTile.Y + 2)));
		ShowcaseFocus = FocusCenter;
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACameraActor* Camera =
	    World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, SpawnParams);
	if (Camera == nullptr)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S35] world.s35shots: failed to spawn shot camera"));
		return;
	}

	const FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S35"));
	IFileManager::Get().MakeDirectory(*Dir, true);
	const FString PipePath = FPaths::Combine(Dir, Prefix + TEXT("_01_pipe_boxes.png"));
	const FString IconPath = FPaths::Combine(Dir, Prefix + TEXT("_02_pipe_icon_close.png"));
	const FString LinePath = FPaths::Combine(Dir, Prefix + TEXT("_03_line_overview.png"));
	const FString RingPath = FPaths::Combine(Dir, Prefix + TEXT("_04_pipe_ring.png"));

	UE_LOG(LogWorldConsole, Display,
	       TEXT("[S35] shot focus: t2node=(%d,%d) item=%u count=%d showcase=(%.0f,%.0f,%.0f) "
	            "boxes=%d"),
	       Best.X, Best.Y, static_cast<std::uint32_t>(Best.ItemId),
	       bFound ? static_cast<int32>(Best.Count) : 0, ShowcaseFocus.X, ShowcaseFocus.Y,
	       ShowcaseFocus.Z, View != nullptr ? View->GetPipeItemInstanceCount() : -1);

	auto AimShot = [World, Camera](const FVector& Location, const FVector& Target, float Fov,
	                               const FString& Path, bool bShowUI, const TCHAR* Label)
	{
		const FRotator Rotation = (Target - Location).Rotation();
		Camera->SetActorLocationAndRotation(Location, Rotation, /*bSweep=*/false, nullptr,
		                                   ETeleportType::TeleportPhysics);
		Camera->GetCameraComponent()->SetFieldOfView(Fov);
		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			PC->SetViewTargetWithBlend(Camera, 0.0f);
		}
		FScreenshotRequest::RequestScreenshot(Path, bShowUI, /*bAddFilenameSuffix=*/false);
		UE_LOG(LogWorldConsole, Display, TEXT("[S35] shot %s: %s (loc=%.0f,%.0f,%.0f)"), Label,
		       *Path, Location.X, Location.Y, Location.Z);
	};

	// ① 斜 45° 看整排：站在展示环南边管段的西南侧、高 1.3 m，纸箱在管壁里排成一串。
	FTimerHandle PipeShotTimer;
	World->GetTimerManager().SetTimer(
	    PipeShotTimer,
	    FTimerDelegate::CreateLambda(
	        [AimShot, ShowcaseFocus, PipePath]()
	        {
		        AimShot(ShowcaseFocus + FVector(-190.0f, 150.0f, 95.0f),
		                ShowcaseFocus + FVector(160.0f, 0.0f, 0.0f), 70.0f, PipePath, false,
		                TEXT("pipe_boxes"));
	        }),
	    1.0f, false);

	// ② 极近景：离箱面约 0.45 m，32×32 物品图标占屏约 300 px，肉眼可辨认。
	FTimerHandle IconShotTimer;
	World->GetTimerManager().SetTimer(
	    IconShotTimer,
	    FTimerDelegate::CreateLambda(
	        [AimShot, ShowcaseFocus, IconPath]()
	        {
		        AimShot(ShowcaseFocus + FVector(-55.0f, 105.0f, 42.0f), ShowcaseFocus, 55.0f, IconPath,
		                false, TEXT("icon_close"));
	        }),
	    1.6f, false);

	// ③ 展示环全景：整圈管道里都装着不同物品的纸箱。
	FTimerHandle RingShotTimer;
	World->GetTimerManager().SetTimer(
	    RingShotTimer,
	    FTimerDelegate::CreateLambda(
	        [AimShot, ShowcaseCenter, RingPath, bShowcaseBuilt]()
	        {
		        if (!bShowcaseBuilt)
		        {
			        return; // 展示环没建成时不拍空镜头
		        }
		        AimShot(ShowcaseCenter + FVector(0.0f, -700.0f, 900.0f), ShowcaseCenter, 65.0f,
		                RingPath, false, TEXT("ring_overview"));
	        }),
	    2.2f, false);

	// ④ 整条 T2 产线远景（带 HUD）。
	FTimerHandle LineShotTimer;
	World->GetTimerManager().SetTimer(
	    LineShotTimer,
	    FTimerDelegate::CreateLambda(
	        [AimShot, LineCenter, LinePath]()
	        {
		        AimShot(LineCenter + FVector(0.0f, 1500.0f, 1600.0f), LineCenter, 75.0f, LinePath,
		                true, TEXT("line_overview"));
	        }),
	    3.0f, false);

	// ⑤ S37：纸箱材质特写。管壁是半透明乳白塑料，隔着管壁永远看不清纸板纹理与标签，
	// 所以在展示环上空单独摆 3 个 11cm 纸箱（同一材质、同一条 GetItemIcon 管线）拍微距，
	// 只用于证明纸板 PBR 与印刷标签的上机效果；不动桶/HISM/间距/上限任何机制。
	const FString MacroPath = FPaths::Combine(Dir, Prefix + TEXT("_05_box_macro.png"));
	{
		static const TCHAR* const MacroIconKeys[] = {TEXT("iron_plate"), TEXT("iron_gear"),
		                                             TEXT("circuit_board")};
		UMaterialInterface* BoxMaterial = LoadObject<UMaterialInterface>(
		    nullptr, TEXT("/Game/Art/Materials/M_PipeItemBox.M_PipeItemBox"));
		UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		if (BoxMaterial != nullptr && CubeMesh != nullptr)
		{
			// 环心上方 1.5 m：四周没有管壁遮挡，背景是天空与地形。
			const FVector MacroAnchor = ShowcaseFocus + FVector(0.0f, 0.0f, 150.0f);
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(MacroIconKeys); ++Index)
			{
				const std::uint16_t ItemId =
				    World::Data::FindItemId(TCHAR_TO_UTF8(MacroIconKeys[Index]));
				if (ItemId == World::Data::InvalidId)
				{
					continue;
				}
				AStaticMeshActor* Box =
				    World->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(),
				                                        MacroAnchor + FVector((Index - 1) * 16.0f, 0.0f, 0.0f),
				                                        FRotator(0.0f, Index == 0 ? 0.0f : (Index == 1 ? 16.0f : -20.0f), 0.0f),
				                                        SpawnParams);
				if (Box == nullptr)
				{
					continue;
				}
				UStaticMeshComponent* Comp = Box->GetStaticMeshComponent();
				Comp->SetMobility(EComponentMobility::Movable);
				Comp->SetStaticMesh(CubeMesh);
				Box->SetActorScale3D(FVector(0.11f)); // 与管内纸箱同一尺寸（11 cm）
				Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(BoxMaterial, Box);
				if (UTexture2D* Icon = FactoryUI::GetItemIcon(ItemId))
				{
					Mid->SetTextureParameterValue(TEXT("ItemIcon"), Icon);
				}
				Comp->SetMaterial(0, Mid);
#if WITH_EDITOR
				Box->SetActorLabel(FString::Printf(TEXT("S37BoxMacro_%d"), Index));
#endif
			}
		}
	}
	FTimerHandle MacroShotTimer;
	World->GetTimerManager().SetTimer(
	    MacroShotTimer,
	    FTimerDelegate::CreateLambda(
	        [AimShot, MacroPath, ShowcaseFocus]()
	        {
		        AimShot(ShowcaseFocus + FVector(-8.0f, -52.0f, 158.0f),
		                ShowcaseFocus + FVector(0.0f, 0.0f, 150.0f), 45.0f, MacroPath, false,
		                TEXT("box_macro"));
	        }),
	    3.6f, false);

	// ⑥⑦ S38：管壁近景。S35 的管道材质是「手绘条纹 + 纯色」，看不出真实塑料；S38 换成
	// ambientCG Plastic001 的 Color/Normal/Roughness，并让 Normal/Roughness 沿管轴（UV.V）
	// 以不同速度滚动。展示环里每格都塞了 4 个纸箱，隔着半透明管壁拍不出「管壁本身的反光
	// 与微划痕」，所以沿用 ⑤ 纸箱微距的做法：3.9 s 时在环心上空单独摆一段 1 m 的管道
	// （Cylinder，与管道 HISM 同尺寸 0.24/0.24/1.02 → 直径 24 cm、长 102 cm，套
	// MI_PipePlastic），管里放一个 11 cm 纸箱，只用于证明材质上机效果；不动桶/HISM/
	// 间距/上限任何机制，前 5 张图在这之前拍完，不会被这个道具挡住。
	const FString WallMacroPath = FPaths::Combine(Dir, Prefix + TEXT("_06_pipe_wall_macro.png"));
	const FString WallGlintPath = FPaths::Combine(Dir, Prefix + TEXT("_07_pipe_wall_glint.png"));
	FTimerHandle WallPropTimer;
	World->GetTimerManager().SetTimer(
	    WallPropTimer,
	    FTimerDelegate::CreateLambda(
	        [World, ShowcaseFocus, SpawnParams]()
	        {
		        UMaterialInterface* PipeMaterial = LoadObject<UMaterialInterface>(
		            nullptr, TEXT("/Game/Art/Materials/MI_PipePlastic.MI_PipePlastic"));
		        UStaticMesh* CylinderMesh =
		            LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
		        if (PipeMaterial == nullptr || CylinderMesh == nullptr)
		        {
			        UE_LOG(LogWorldConsole, Warning,
			               TEXT("[S38] pipe wall prop skipped: material=%d mesh=%d"),
			               PipeMaterial != nullptr ? 1 : 0, CylinderMesh != nullptr ? 1 : 0);
			        return;
		        }
		        const FVector PropCenter = ShowcaseFocus + FVector(0.0f, 400.0f, 150.0f);
		        // 圆柱局部 +Z 转到 +X：与管道 HISM 的「Along」同一构造方式。
		        const FRotator AlongX =
		            FRotationMatrix::MakeFromZ(FVector(1.0f, 0.0f, 0.0f)).Rotator();
		        AStaticMeshActor* PipeProp = World->SpawnActor<AStaticMeshActor>(
		            AStaticMeshActor::StaticClass(), PropCenter, AlongX, SpawnParams);
		        if (PipeProp != nullptr)
		        {
			        UStaticMeshComponent* Comp = PipeProp->GetStaticMeshComponent();
			        Comp->SetMobility(EComponentMobility::Movable);
			        Comp->SetStaticMesh(CylinderMesh);
			        Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			        Comp->SetMaterial(0, PipeMaterial);
			        PipeProp->SetActorScale3D(FVector(0.24f, 0.24f, 1.02f));
#if WITH_EDITOR
			        PipeProp->SetActorLabel(TEXT("S38PipeWallMacro"));
#endif
		        }
		        // 管里那个 11 cm 纸箱：与 ⑤ 同一材质 + 同一 GetItemIcon 管线。
		        UMaterialInterface* BoxMaterial = LoadObject<UMaterialInterface>(
		            nullptr, TEXT("/Game/Art/Materials/M_PipeItemBox.M_PipeItemBox"));
		        UStaticMesh* CubeMesh =
		            LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		        if (BoxMaterial != nullptr && CubeMesh != nullptr)
		        {
			        AStaticMeshActor* InBox = World->SpawnActor<AStaticMeshActor>(
			            AStaticMeshActor::StaticClass(), PropCenter,
			            FRotator(0.0f, 18.0f, 0.0f), SpawnParams);
			        if (InBox != nullptr)
			        {
				        UStaticMeshComponent* Comp = InBox->GetStaticMeshComponent();
				        Comp->SetMobility(EComponentMobility::Movable);
				        Comp->SetStaticMesh(CubeMesh);
				        Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				        InBox->SetActorScale3D(FVector(0.11f));
				        UMaterialInstanceDynamic* Mid =
				            UMaterialInstanceDynamic::Create(BoxMaterial, InBox);
				        const std::uint16_t ItemId = World::Data::FindItemId(TCHAR_TO_UTF8("iron_gear"));
				        if (UTexture2D* Icon = FactoryUI::GetItemIcon(ItemId))
				        {
					        Mid->SetTextureParameterValue(TEXT("ItemIcon"), Icon);
				        }
				        Comp->SetMaterial(0, Mid);
#if WITH_EDITOR
				        InBox->SetActorLabel(TEXT("S38PipeWallBox"));
#endif
			        }
		        }
		        UE_LOG(LogWorldConsole, Display,
		               TEXT("[S38] pipe wall prop: center=(%.0f,%.0f,%.0f) pipe=%d"), PropCenter.X,
		               PropCenter.Y, PropCenter.Z, PipeProp != nullptr ? 1 : 0);
	        }),
	    3.9f, false);

	// ⑥ 从下往上贴壁 ~60 cm：天空当背景，管壁的塑料高光与微划痕最清楚。
	FTimerHandle WallMacroTimer;
	World->GetTimerManager().SetTimer(
	    WallMacroTimer,
	    FTimerDelegate::CreateLambda(
	        [AimShot, ShowcaseFocus, WallMacroPath]()
	        {
		        const FVector PropCenter = ShowcaseFocus + FVector(0.0f, 400.0f, 150.0f);
		        AimShot(PropCenter + FVector(-10.0f, -120.0f, -50.0f),
		                PropCenter + FVector(0.0f, 0.0f, 0.0f), 45.0f, WallMacroPath, false,
		                TEXT("pipe_wall_macro"));
	        }),
	    4.2f, false);

	// ⑦ 另一侧俯视 45°：管壁的粗糙度变化 + 管内纸箱同时入画。
	FTimerHandle WallGlintTimer;
	World->GetTimerManager().SetTimer(
	    WallGlintTimer,
	    FTimerDelegate::CreateLambda(
	        [AimShot, ShowcaseFocus, WallGlintPath]()
	        {
		        const FVector PropCenter = ShowcaseFocus + FVector(0.0f, 400.0f, 150.0f);
		        AimShot(PropCenter + FVector(-80.0f, -38.0f, 16.0f),
		                PropCenter + FVector(70.0f, 6.0f, 2.0f), 45.0f, WallGlintPath, false,
		                TEXT("pipe_wall_glint"));
	        }),
	    4.6f, false);

	FTimerHandle PrintTimer;
	World->GetTimerManager().SetTimer(
	    PrintTimer,
	    FTimerDelegate::CreateLambda([PipePath, IconPath, RingPath, LinePath, WallMacroPath,
	                                  WallGlintPath]()
	    {
		    UE_LOG(LogWorldConsole, Display,
		           TEXT("[S35] shot files: pipe=%s icon=%s ring=%s line=%s wall=%s glint=%s"),
		           *PipePath, *IconPath, *RingPath, *LinePath, *WallMacroPath, *WallGlintPath);
	    }),
	    4.6f, false);

	if (bAutoQuit)
	{
		FTimerHandle QuitTimer;
		World->GetTimerManager().SetTimer(
		    QuitTimer,
		    FTimerDelegate::CreateLambda([]()
		    {
			    UE_LOG(LogWorldConsole, Display, TEXT("[S35] shot: auto quit"));
			    GLog->Flush();
			    FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.s35shots"));
		    }),
		    5.8f, false);
	}
}

static FAutoConsoleCommandWithWorldAndArgs GS35ShotsCommand(
    TEXT("world.s35shots"),
    TEXT("S35: translucent pipe + in-pipe cardboard box screenshots (1080p, Saved/Screenshots/S35). "
         "Usage: world.s35shots [Prefix=S35] [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS35Shots));

/** world.ore：矿脉统计 + 原点附近最近的采矿点。 */
void HandleOre(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.ore"));
		return;
	}
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.ore: %s"),
	       UTF8_TO_TCHAR(Sim->GetOreField().FormatSummary().c_str()));
	// R7：可选 world.ore <CenterTileX> <CenterTileY>（默认原点），用来把近景机位对准某条矿脉。
	const int32 CenterTileX = Args.Num() >= 2 ? FCString::Atoi(*Args[0]) : 0;
	const int32 CenterTileY = Args.Num() >= 2 ? FCString::Atoi(*Args[1]) : 0;
	const World::Game::FOreSpot Spot = Sim->GetOreField().FindMinerSpot(CenterTileX, CenterTileY, 3);
	if (Spot.bFound)
	{
		UE_LOG(LogWorldConsole, Display,
		       TEXT("[S7] world.ore: near (%d,%d) spot=(%d,%d) type=%s oreTiles=%d reserve=%d"),
		       CenterTileX, CenterTileY, Spot.X, Spot.Y,
		       UTF8_TO_TCHAR(std::string(World::WorldGen::OreTypeKey(Spot.Type)).c_str()), Spot.OreTiles,
		       Spot.Reserve);
		// R7：矿种仍然只进开发者日志；玩家在准星上看得到的只有下面这一行（信号强弱）。
		const FString PromptName = FactoryUI::OreSurveyName(Spot.Reserve);
		const FString PromptHint = FactoryUI::OreSurveyHint();
		UE_LOG(LogWorldConsole, Display,
		       TEXT("[R7] world.ore: hud prompt name=\"%s\" hint=\"%s\""), *PromptName, *PromptHint);
	}
	else
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S7] world.ore: no vein found near (%d,%d)"),
		       CenterTileX, CenterTileY);
	}

	// R7：把搜索中心 1 个区块内的矿脉逐条列出来（含露头数），近景取景与数字对照都用它。
	const World::Game::FOreField& Ore = Sim->GetOreField();
	const World::WorldGen::ChunkCoord CenterChunk =
	    World::WorldGen::WorldTileToChunk(CenterTileX, CenterTileY);
	const std::uint32_t Seed = Ore.GetSeed();
	int32 Printed = 0;
	for (int32 ChunkY = -1; ChunkY <= 1 && Printed < 8; ++ChunkY)
	{
		for (int32 ChunkX = -1; ChunkX <= 1 && Printed < 8; ++ChunkX)
		{
			const World::WorldGen::ChunkCoord Coord{CenterChunk.X + ChunkX, CenterChunk.Y + ChunkY};
			const World::WorldGen::ChunkOres* Chunk = Ore.EnsureChunk(Coord);
			if (Chunk == nullptr)
			{
				continue;
			}
			for (const World::WorldGen::OreVein& Vein : Chunk->Veins)
			{
				if (Printed >= 8)
				{
					break;
				}
				const int32 VeinX = Coord.X * World::WorldGen::ChunkSizeTiles +
				                    static_cast<int32>(World::WorldGen::LocalTileX(Vein.CenterTile));
				const int32 VeinY = Coord.Y * World::WorldGen::ChunkSizeTiles +
				                    static_cast<int32>(World::WorldGen::LocalTileY(Vein.CenterTile));
				std::vector<World::WorldGen::OreOutcrop> Outcrops;
				World::WorldGen::ScatterVeinOutcrops(Vein, Seed, Outcrops);
				UE_LOG(LogWorldConsole, Display,
				       TEXT("[R7] vein %d center=(%d,%d) type=%s radius=%d tiles=%d reserve=%d "
				            "outcrops=%d"),
				       Printed, VeinX, VeinY,
				       UTF8_TO_TCHAR(std::string(World::WorldGen::OreTypeKey(Vein.Type)).c_str()),
				       Vein.RadiusTiles, static_cast<int32>(Vein.MainTileIndices.size()),
				       static_cast<int32>(Vein.Reserve),
				       static_cast<int32>(Outcrops.size()));
				++Printed;
			}
		}
	}
}

/**
 * world.orestat：R7 地表矿石露头（小矿石）统计。
 *
 * 逐区块重放 WorldGen::ScatterVeinOutcrops（与 FactorySceneContentView 生成时同一函数、
 * 同一 Seed），统计：矿脉数、参与掷骰的矿地块数、至少长出一颗露头的地块数（命中率）、
 * 露头总数、每脉均值、每 km² 密度、按矿种/储量分档的分布。开发者命令，允许打真名。
 *
 * Usage: world.orestat [半径区块=3]  → 7x7=49 区块 ≈ 0.20 km²
 */
void HandleOreStat(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.orestat"));
		return;
	}
	const World::Game::FOreField& Ore = Sim->GetOreField();
	if (!Ore.IsInitialized())
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[R7] world.orestat: ore field not initialized"));
		return;
	}
	const int32 RadiusChunks = Args.Num() > 0 ? FMath::Clamp(FCString::Atoi(*Args[0]), 1, 8) : 3;
	const std::uint32_t Seed = Ore.GetSeed();

	struct FOreStatRow
	{
		int32_t Veins = 0;
		int32_t Tiles = 0;
		int32_t HitTiles = 0;
		int32_t Outcrops = 0;
		std::int64_t Reserve = 0;
	};
	FOreStatRow Rows[12];
	FOreStatRow Total;
	std::vector<std::int32_t> Reserves;
	std::vector<int32_t> OutcropsPerVein;
	int32_t Chunks = 0;
	int32_t WeakVeins = 0;
	int32_t MidVeins = 0;
	int32_t StrongVeins = 0;

	for (int32_t Cy = -RadiusChunks; Cy <= RadiusChunks; ++Cy)
	{
		for (int32_t Cx = -RadiusChunks; Cx <= RadiusChunks; ++Cx)
		{
			const World::WorldGen::ChunkOres* Chunk =
			    Ore.EnsureChunk(World::WorldGen::ChunkCoord{Cx, Cy});
			if (Chunk == nullptr)
			{
				continue;
			}
			++Chunks;
			for (const World::WorldGen::OreVein& Vein : Chunk->Veins)
			{
				std::vector<World::WorldGen::OreOutcrop> Outcrops;
				World::WorldGen::ScatterVeinOutcrops(Vein, Seed, Outcrops);

				int32_t HitTiles = 0;
				std::uint16_t LastTile = 0xFFFFu;
				for (const World::WorldGen::OreOutcrop& Outcrop : Outcrops)
				{
					if (Outcrop.LocalTile != LastTile)
					{
						LastTile = Outcrop.LocalTile;
						++HitTiles;
					}
				}
				const int32_t Tiles = static_cast<int32_t>(Vein.MainTileIndices.size());
				const int32_t Count = static_cast<int32_t>(Outcrops.size());
				const int32_t Type = FMath::Clamp(static_cast<int32_t>(Vein.Type), 0, 11);

				FOreStatRow& Row = Rows[Type];
				Row.Veins += 1;
				Row.Tiles += Tiles;
				Row.HitTiles += HitTiles;
				Row.Outcrops += Count;
				Row.Reserve += Vein.Reserve;

				Total.Veins += 1;
				Total.Tiles += Tiles;
				Total.HitTiles += HitTiles;
				Total.Outcrops += Count;
				Total.Reserve += Vein.Reserve;

				Reserves.push_back(static_cast<std::int32_t>(Vein.Reserve));
				OutcropsPerVein.push_back(Count);
				if (Vein.Reserve >= 4000)
				{
					++StrongVeins;
				}
				else if (Vein.Reserve >= 1800)
				{
					++MidVeins;
				}
				else
				{
					++WeakVeins;
				}
			}
		}
	}

	const double AreaKm2 = static_cast<double>(Chunks) * World::WorldGen::ChunkSizeMeters *
	                       World::WorldGen::ChunkSizeMeters / 1000000.0;
	const double HitRate = Total.Tiles > 0 ? 100.0 * Total.HitTiles / Total.Tiles : 0.0;
	const double PerVein = Total.Veins > 0 ? static_cast<double>(Total.Outcrops) / Total.Veins : 0.0;
	const double PerKm2 = AreaKm2 > 0.0 ? static_cast<double>(Total.Outcrops) / AreaKm2 : 0.0;
	const double VeinsPerKm2 = AreaKm2 > 0.0 ? static_cast<double>(Total.Veins) / AreaKm2 : 0.0;

	UE_LOG(LogWorldConsole, Display,
	       TEXT("[R7] orestat: chunks=%d area=%.4f km2 seed=%u"), Chunks, AreaKm2, Seed);
	UE_LOG(LogWorldConsole, Display,
	       TEXT("[R7] orestat: veins=%d (%.1f/km2) veinTiles=%d hitTiles=%d hitRate=%.1f%% "
	            "outcrops=%d perVein=%.2f perKm2=%.1f"),
	       Total.Veins, VeinsPerKm2, Total.Tiles, Total.HitTiles, HitRate, Total.Outcrops, PerVein,
	       PerKm2);

	if (!Reserves.empty())
	{
		std::sort(Reserves.begin(), Reserves.end());
		std::sort(OutcropsPerVein.begin(), OutcropsPerVein.end());
		const auto Pick = [&Reserves](double Frac)
		{
			const std::size_t Index =
			    static_cast<std::size_t>(Frac * static_cast<double>(Reserves.size() - 1));
			return Reserves[Index];
		};
		const auto PickPerVein = [&OutcropsPerVein](double Frac)
		{
			const std::size_t Index =
			    static_cast<std::size_t>(Frac * static_cast<double>(OutcropsPerVein.size() - 1));
			return OutcropsPerVein[Index];
		};
		UE_LOG(LogWorldConsole, Display,
		       TEXT("[R7] orestat: reserve min=%d p25=%d p50=%d p75=%d max=%d | "
		            "signal weak=%d mid=%d strong=%d"),
		       Reserves.front(), Pick(0.25), Pick(0.50), Pick(0.75), Reserves.back(), WeakVeins, MidVeins,
		       StrongVeins);
		UE_LOG(LogWorldConsole, Display,
		       TEXT("[R7] orestat: outcrops/vein min=%d p25=%d p50=%d p75=%d max=%d"),
		       OutcropsPerVein.front(), PickPerVein(0.25), PickPerVein(0.50), PickPerVein(0.75),
		       OutcropsPerVein.back());
	}

	for (int32_t Type = 0; Type < 12; ++Type)
	{
		const FOreStatRow& Row = Rows[Type];
		if (Row.Veins == 0)
		{
			continue;
		}
		UE_LOG(LogWorldConsole, Display,
		       TEXT("[R7] orestat: %-14s veins=%3d tiles=%4d hit=%5.1f%% outcrops=%4d perVein=%.2f"),
		       UTF8_TO_TCHAR(std::string(World::WorldGen::OreTypeKey(
		                         static_cast<World::WorldGen::OreType>(Type))).c_str()),
		       Row.Veins, Row.Tiles, Row.Tiles > 0 ? 100.0 * Row.HitTiles / Row.Tiles : 0.0,
		       Row.Outcrops, Row.Veins > 0 ? static_cast<double>(Row.Outcrops) / Row.Veins : 0.0);
	}
}

/** world.power：供电可视化摘要（节点/供电塔/断电）。 */
void HandlePower(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.power"));
		return;
	}
	Sim->RefreshPowerOverlay();
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.power: %s"),
	       UTF8_TO_TCHAR(Sim->GetPowerModel().FormatSummary().c_str()));
}

/** world.inv：打印 18 格背包与光标堆。 */
void HandleInventory(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.inv"));
		return;
	}
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.inv: %s"),
	       UTF8_TO_TCHAR(Sim->GetInventory().FormatSummary().c_str()));
}

/** world.give <item_key> [count]：给物品（调试/手动试玩补料）。 */
void HandleGive(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.give"));
		return;
	}
	if (Args.Num() < 1)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S7] world.give: usage: world.give <item_key> [count]"));
		return;
	}
	const std::string Key(TCHAR_TO_UTF8(*Args[0]));
	const std::uint16_t ItemId = World::Data::FindItemId(Key);
	if (ItemId == World::Data::InvalidId)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S7] world.give: unknown item '%s'"), *Args[0]);
		return;
	}
	const int32 Count = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 10;
	const int32 Added = Sim->GetInventory().AddItem(ItemId, Count);
	Sim->GetRuntime().SyncPlayerFromInventory();
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.give: %s x%d (added=%d) inventory=%s"), *Args[0],
	       Count, Added, UTF8_TO_TCHAR(Sim->GetInventory().FormatSummary().c_str()));
}

/** world.select <index 1..8>：选择建造物。 */
void HandleSelect(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		LogNoSim(TEXT("world.select"));
		return;
	}
	const int32 Index = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 1;
	Sim->GetBuildSystem()->SelectIndex(Index - 1);
	const World::Game::FBuildDef* Def = Sim->GetBuildSystem()->GetSelectedDef();
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.select: [%d/%d] %s rot=%d"), Index,
	       World::Game::BuildDefCount, Def != nullptr ? UTF8_TO_TCHAR(Def->Key) : TEXT("none"),
	       static_cast<int32>(Sim->GetBuildSystem()->GetRotation()));
}

/** world.rotate：旋转当前建造物。 */
void HandleRotate(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		LogNoSim(TEXT("world.rotate"));
		return;
	}
	Sim->GetBuildSystem()->Rotate();
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.rotate: rot=%d"),
	       static_cast<int32>(Sim->GetBuildSystem()->GetRotation()));
}

/** world.ghost <X> <Y>：在指定地块跑一次幽灵校验并打印原因。 */
void HandleGhost(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		LogNoSim(TEXT("world.ghost"));
		return;
	}
	if (Args.Num() < 2)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S7] world.ghost: usage: world.ghost <X> <Y>"));
		return;
	}
	const int32 X = FCString::Atoi(*Args[0]);
	const int32 Y = FCString::Atoi(*Args[1]);
	const World::Game::FGhostState Ghost = Sim->GetBuildSystem()->UpdateGhost(X, Y);
	UE_LOG(LogWorldConsole, Display,
	       TEXT("[S7] world.ghost (%d,%d): valid=%d issue=%s reason=\"%s\" missing=\"%s\" size=%dx%d"),
	       X, Y, Ghost.bValid ? 1 : 0, UTF8_TO_TCHAR(World::Game::BuildIssueKey(Ghost.Issue)),
	       UTF8_TO_TCHAR(Ghost.Reason.c_str()), UTF8_TO_TCHAR(Ghost.MissingText.c_str()), Ghost.Width,
	       Ghost.Height);
}

/** world.build <X> <Y>：在指定地块建造当前选择（扣材料）。 */
void HandleBuild(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		LogNoSim(TEXT("world.build"));
		return;
	}
	if (Args.Num() < 2)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S7] world.build: usage: world.build <X> <Y>"));
		return;
	}
	const World::Game::FBuildOutcome Outcome =
	    Sim->GetBuildSystem()->BuildAt(FCString::Atoi(*Args[0]), FCString::Atoi(*Args[1]));
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.build: %s"),
	       UTF8_TO_TCHAR(Sim->GetBuildSystem()->GetLastActionText().c_str()));
	if (Outcome.bOk)
	{
		// C2：和控制台建造共用同一条放置后处理（压平 + 植被摧毁 + 脏块重建）。
		const FactoryC2::FPlacementFlattenResult TerrainResult =
		    FactoryC2::HandleBuildOutcome(World, Sim, Outcome);
		UE_LOG(LogWorldConsole, Display, TEXT("[C2] world.build terrain: %s"),
		       *TerrainResult.Describe());
	}
}

/** world.demolish <X> <Y>：拆一格（机器整台 / 传送带一格）。 */
void HandleDemolish(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		LogNoSim(TEXT("world.demolish"));
		return;
	}
	if (Args.Num() < 2)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S7] world.demolish: usage: world.demolish <X> <Y>"));
		return;
	}
	Sim->GetBuildSystem()->DemolishAt(FCString::Atoi(*Args[0]), FCString::Atoi(*Args[1]));
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.demolish: %s"),
	       UTF8_TO_TCHAR(Sim->GetBuildSystem()->GetLastActionText().c_str()));
}

/** world.demolishrect <X0> <Y0> <X1> <Y1>：框选批量拆除。 */
void HandleDemolishRect(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		LogNoSim(TEXT("world.demolishrect"));
		return;
	}
	if (Args.Num() < 4)
	{
		UE_LOG(LogWorldConsole, Warning,
		       TEXT("[S7] world.demolishrect: usage: world.demolishrect <X0> <Y0> <X1> <Y1>"));
		return;
	}
	Sim->GetBuildSystem()->DemolishRect(FCString::Atoi(*Args[0]), FCString::Atoi(*Args[1]),
	                                    FCString::Atoi(*Args[2]), FCString::Atoi(*Args[3]));
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.demolishrect: %s"),
	       UTF8_TO_TCHAR(Sim->GetBuildSystem()->GetLastActionText().c_str()));
}

/**
 * world.feed <X> <Y> <item_key> [count]
 *
 * E 交互的控制台等价物：从背包拿物品放进目标机器（发电机燃料、熔炉原料、箱子存货）。
 * 与玩家按 E 走同一条 FBuildSystem::FeedFromInventory 路径（会扣背包、失败退回）。
 */
void HandleFeed(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		LogNoSim(TEXT("world.feed"));
		return;
	}
	if (Args.Num() < 3)
	{
		UE_LOG(LogWorldConsole, Warning,
		       TEXT("[S7] world.feed: usage: world.feed <X> <Y> <item_key> [count]"));
		return;
	}
	const std::uint16_t ItemId = World::Data::FindItemId(std::string(TCHAR_TO_UTF8(*Args[2])));
	if (ItemId == World::Data::InvalidId)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S7] world.feed: unknown item '%s'"), *Args[2]);
		return;
	}
	const int32 Count = Args.Num() > 3 ? FCString::Atoi(*Args[3]) : 10;
	std::string Error;
	const int32 Moved = Sim->GetBuildSystem()->FeedFromInventory(
	    FCString::Atoi(*Args[0]), FCString::Atoi(*Args[1]), ItemId, Count, &Error);
	Sim->GetRuntime().SyncPlayerFromInventory();
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.feed: moved=%d err=\"%s\" inventory=%s"), Moved,
	       UTF8_TO_TCHAR(Error.c_str()), UTF8_TO_TCHAR(Sim->GetInventory().FormatSummary().c_str()));
}

/** world.machine <X> <Y>：打印该格机器的状态/配方/供电/缓冲（建造面板的雏形）。 */void HandleMachine(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.machine"));
		return;
	}
	if (Args.Num() < 2)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S7] world.machine: usage: world.machine <X> <Y>"));
		return;
	}
	const int32 X = FCString::Atoi(*Args[0]);
	const int32 Y = FCString::Atoi(*Args[1]);
	const World::Sim::Machine* Machine = Sim->GetRuntime().GetWorld().FindMachineAt(X, Y);
	if (Machine == nullptr)
	{
		UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.machine (%d,%d): empty"), X, Y);
		return;
	}
	const World::Data::MachineDef* Def = World::Sim::LookupMachine(Machine->DefId);
	UE_LOG(LogWorldConsole, Display,
	       TEXT("[S7] world.machine (%d,%d): def=%s status=%s power=%d%% recipe=%s progress=%d/%d "
	            "supply=%d%%"),
	       X, Y, Def != nullptr ? UTF8_TO_TCHAR(std::string(Def->Key).c_str()) : TEXT("?"),
	       UTF8_TO_TCHAR(World::Sim::MachineStatusKey(Machine->Status)),
	       static_cast<int32>(Machine->SupplyPercent),
	       Machine->RecipeId != World::Data::InvalidId && World::Sim::LookupRecipe(Machine->RecipeId) != nullptr
	           ? UTF8_TO_TCHAR(std::string(World::Sim::LookupRecipe(Machine->RecipeId)->Key).c_str())
	           : TEXT("none"),
	       Machine->Progress, Machine->Duration, static_cast<int32>(Machine->SupplyPercent));
}

/**
 * world.shot [Name] [DelaySeconds] [AutoQuit]
 *
 * 视觉证据：把玩家挪到产线上方、进建造相机、选一个建造物并打开背包，
 * 延迟 DelaySeconds 后截 1920×1080 PNG（含 HUD/幽灵/电网），再自动退出。
 * 需要真实 RHI（-game -RenderOffscreen -ForceRes），-nullrhi 下只能验证不崩。
 */
void HandleShot(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC);
	const FString Name = Args.Num() > 0 ? Args[0] : TEXT("s7_shot");
	const float Delay = Args.Num() > 1 ? FCString::Atof(*Args[1]) : 1.5f;

	if (FactoryPC != nullptr)
	{
		// S43：演示已删（RunS7Demo）；取景锚点 = 当前种子世界的玩家出生点（SeededAnchor）。
		const bool bShotOk = Sim != nullptr;
		const int32 OriginX = Sim != nullptr ? Sim->GetPlaySpawnTileX() : 0;
		const int32 OriginY = Sim != nullptr ? Sim->GetPlaySpawnTileY() : 0;
		if (bShotOk)
		{
			// 相机压低一点，17 格长的产线能占满画面。
			FactoryPC->bFreezeGhostFromMouse = true;
			// S7.5：可选第 4 个参数覆盖相机高度（默认 3400 = 全景；美术截图用 1000~1400）。
			const float CameraHeightCm =
			    Args.Num() > 3 ? FMath::Clamp(FCString::Atof(*Args[3]), 200.0f, 8000.0f) : 3400.0f;
			FactoryPC->BuildCameraHeightCm = CameraHeightCm;
			if (APawn* MyPawn = FactoryPC->GetPawn())
			{
				const float CenterX = (OriginX + 8) * 100.0f;
				const float CenterY = (OriginY + 1) * 100.0f;
				const float Ground =
				    static_cast<float>(Sim->GetRuntime().GroundHeightCm(OriginX + 8, OriginY + 1));
				MyPawn->SetActorLocation(FVector(CenterX, CenterY, Ground + CameraHeightCm * 0.18f));
			}
			FactoryPC->EnterBuildCamera();
			// 选熔炉（第 2 格）会让快捷栏高亮同步，截图里能看出「选中了哪个建造物」。
			FactoryPC->SelectBuildIndex(1);
			if (Sim != nullptr && Sim->GetBuildSystem() != nullptr)
			{
				Sim->GetBuildSystem()->SetRotation(0);
			}
			// 幽灵放在产线上方一块空地：绿色 = 可建造。
			FactoryPC->UpdateGhostForTile(OriginX + 13, OriginY + 6);
			UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.shot: ghost frozen at (%d,%d)"), OriginX + 13,
			       OriginY + 6);
		}
	}

	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S7"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString LinePath = FPaths::Combine(Directory, Name + TEXT("_line.png"));
	const FString UiPath = FPaths::Combine(Directory, Name + TEXT("_ui.png"));

	if (World != nullptr)
	{
		auto TakeShot = [](const FString& Path)
		{
			FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
			UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.shot: screenshot requested %s"), *Path);
		};

		FTimerHandle LineTimer;
		World->GetTimerManager().SetTimer(
		    LineTimer, FTimerDelegate::CreateLambda([TakeShot, LinePath]() { TakeShot(LinePath); }), Delay,
		    false);

		TWeakObjectPtr<AFactoryPlayerController> WeakPC(FactoryPC);
		FTimerHandle InventoryTimer;
		World->GetTimerManager().SetTimer(
		    InventoryTimer,
		    FTimerDelegate::CreateLambda([WeakPC]()
		    {
			    if (AFactoryPlayerController* PC = WeakPC.Get())
			    {
				    if (!PC->IsInventoryOpen())
				    {
					    PC->ToggleInventory();
				    }
			    }
		    }),
		    Delay + 0.8f, false);

		FTimerHandle UiTimer;
		World->GetTimerManager().SetTimer(
		    UiTimer, FTimerDelegate::CreateLambda([TakeShot, UiPath]() { TakeShot(UiPath); }), Delay + 1.6f,
		    false);

		const bool bAutoQuit = Args.Num() > 2 ? FCString::Atoi(*Args[2]) != 0 : true;
		if (bAutoQuit)
		{
			FTimerHandle QuitTimer;
			FTimerDelegate QuitDelegate = FTimerDelegate::CreateLambda([]()
			{
				UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.shot: auto quit"));
				GLog->Flush();
				FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.shot"));
			});
			World->GetTimerManager().SetTimer(QuitTimer, QuitDelegate, Delay + 3.5f, false);
		}
	}
	UE_LOG(LogWorldConsole, Display, TEXT("[S7] world.shot: name=%s delay=%.1f line=%s ui=%s"), *Name,
	       Delay, *LinePath, *UiPath);
}

// ---------------------------------------------------------------------------
// S8：P1 内容闭环（科技 / 研究 / 敌人 / 炮塔 / 护盾 / 存档 UI）
// ---------------------------------------------------------------------------

/** world.playmode：当前可玩入口（模式/机器数/炮塔/波次/出生点）。 */
void HandlePlayMode(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.playmode"));
		return;
	}
	UE_LOG(LogWorldConsole, Display, TEXT("[S9.5] world.playmode: %s"), *Sim->GetPlayStatusText());
}

/**
 * world.help：列出四个双击入口、运行时切换命令与键位。
 * 每行都带 [S9.5] 前缀，脚本可以 grep。
 */
void HandleHelp(const TArray<FString>& Args, UWorld* World)
{
	static const TCHAR* Lines[] = {
	    TEXT("playable entry: 新游戏（种子随机世界的 Clean 开局）；world.seed [seed] / world.newgame [seed]"),
	    TEXT("no player weapon (玩家无武器): defense = gun turrets + walls, powered by the grid (防御靠炮塔)"),
	    TEXT("keys: WASD move | V build camera | 1-8 build | R rotate | X demolish | E inventory"),
	    TEXT("keys: RMB interact/feed | Q drop item | F cycle recipe | T research | K save | L load | Esc close"),
	    TEXT("console: world.playmode | world.stats | world.tech | world.combat | world.turret | "
	         "world.shield | world.inv | world.ore | world.power | world.quit"),
	};
	for (const TCHAR* Line : Lines)
	{
		UE_LOG(LogWorldConsole, Display, TEXT("[S9.5] help %s"), Line);
	}
}

/** world.tech：P1 科技切片状态与 10 个节点清单。 */
void HandleTech(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.tech"));
		return;
	}
	UE_LOG(LogWorldConsole, Display, TEXT("[S8] world.tech: %s"),
	       UTF8_TO_TCHAR(World::Game::FormatTechStatus(Sim->GetRuntime().GetWorld()).c_str()));
	const FString List =
	    UTF8_TO_TCHAR(World::Game::FormatTechList(Sim->GetRuntime().GetWorld()).c_str());
	TArray<FString> Lines;
	List.ParseIntoArrayLines(Lines);
	for (const FString& Line : Lines)
	{
		UE_LOG(LogWorldConsole, Display, TEXT("[S8] tech %s"), *Line);
	}
}

/** world.research [next|tech_key]：开始一个 P1 科技。 */
void HandleResearch(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.research"));
		return;
	}
	FString Message;
	bool bOk = false;
	if (Args.Num() == 0 || Args[0].Equals(TEXT("next"), ESearchCase::IgnoreCase))
	{
		bOk = Sim->StartResearchNext(Message);
	}
	else
	{
		bOk = Sim->StartResearchByKey(Args[0], Message);
	}
	UE_LOG(LogWorldConsole, Display, TEXT("[S8] world.research: %s (%s)"), *Message,
	       bOk ? TEXT("ok") : TEXT("rejected"));
}

/** world.enemy [Count=6] [X=12] [Y=12] [Spread=4]：生成敌人。 */
void HandleEnemy(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.enemy"));
		return;
	}
	const int32 Count = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 6;
	const int32 X = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 12;
	const int32 Y = Args.Num() > 2 ? FCString::Atoi(*Args[2]) : 12;
	const int32 Spread = Args.Num() > 3 ? FCString::Atoi(*Args[3]) : 4;
	const int32 Spawned = Sim->SpawnEnemies(Count, X, Y, Spread);
	UE_LOG(LogWorldConsole, Display, TEXT("[S8] world.enemy: spawned=%d %s"), Spawned,
	       UTF8_TO_TCHAR(Sim->GetCombat().FormatSummary(Sim->GetRuntime().GetWorld()).c_str()));
}

/** world.combat：敌人/击杀/炮塔开火摘要。 */
void HandleCombat(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.combat"));
		return;
	}
	UE_LOG(LogWorldConsole, Display, TEXT("[S8] world.combat: %s"),
	       UTF8_TO_TCHAR(Sim->GetCombat().FormatSummary(Sim->GetRuntime().GetWorld()).c_str()));
}

/** world.turret：每座炮塔的供电/开火数。 */
void HandleTurret(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.turret"));
		return;
	}
	const std::vector<World::Game::FCombatTurretState> States =
	    Sim->GetCombat().BuildTurretStates(Sim->GetRuntime().GetWorld());
	UE_LOG(LogWorldConsole, Display, TEXT("[S8] world.turret: %d turret(s)"),
	       static_cast<int32>(States.size()));
	for (const World::Game::FCombatTurretState& State : States)
	{
		UE_LOG(LogWorldConsole, Display,
		       TEXT("[S8] turret entity=%u at (%d,%d) powered=%d supply=%d shots=%d range=%d mm"),
		       static_cast<unsigned>(State.Id), State.X, State.Y, State.bPowered ? 1 : 0,
		       static_cast<int32>(State.SupplyPercent), State.Shots, State.RangeMilli);
	}
}

/** world.shield：玩家护盾/生命/减速状态。 */
void HandleShield(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.shield"));
		return;
	}
	const World::Game::FPlayerSurvival& Survival = Sim->GetSurvival();
	UE_LOG(LogWorldConsole, Display, TEXT("[S8] world.shield: %s"),
	       UTF8_TO_TCHAR(Survival.FormatSummary().c_str()));
}

/** world.damage [Hits=1]：对玩家模拟敌人攻击（验收护盾/减速/掉血）。 */
void HandleDamage(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.damage"));
		return;
	}
	const int32 Hits = Args.Num() > 0 ? FMath::Clamp(FCString::Atoi(*Args[0]), 1, 20) : 1;
	bool bBroke = false;
	for (int32 Index = 0; Index < Hits; ++Index)
	{
		if (Sim->GetSurvival().ApplyHit(1))
		{
			bBroke = true;
		}
	}
	Sim->SyncSurvivalToPlayer();
	UE_LOG(LogWorldConsole, Display, TEXT("[S8] world.damage: hits=%d brokeShield=%d %s"), Hits,
	       bBroke ? 1 : 0, UTF8_TO_TCHAR(Sim->GetSurvival().FormatSummary().c_str()));
}

/** world.quicksave / world.quickload：K / L 的控制台等价物。 */
void HandleQuickSave(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.quicksave"));
		return;
	}
	FString Message;
	UE_LOG(LogWorldConsole, Display, TEXT("[S8] world.quicksave: %s"),
	       Sim->QuickSave(Message) ? *Message : TEXT("failed"));
}

void HandleQuickLoad(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr)
	{
		LogNoSim(TEXT("world.quickload"));
		return;
	}
	FString Message;
	UE_LOG(LogWorldConsole, Display, TEXT("[S8] world.quickload: %s"),
	       Sim->QuickLoad(Message) ? *Message : TEXT("failed"));
}

/** world.recipe <X> <Y> <recipe_key>：设置机器配方（无鼠标时用）。 */
void HandleRecipe(const TArray<FString>& Args, UWorld* World)
{
	USimSubsystem* Sim = FindSim(World);
	if (Sim == nullptr || Sim->GetBuildSystem() == nullptr)
	{
		LogNoSim(TEXT("world.recipe"));
		return;
	}
	if (Args.Num() < 3)
	{
		UE_LOG(LogWorldConsole, Warning,
		       TEXT("[S8] world.recipe: usage: world.recipe <X> <Y> <recipe_key>"));
		return;
	}
	const std::uint16_t RecipeId =
	    World::Data::FindRecipeId(std::string(TCHAR_TO_UTF8(*Args[2])));
	if (RecipeId == World::Data::InvalidId)
	{
		UE_LOG(LogWorldConsole, Warning, TEXT("[S8] world.recipe: unknown recipe '%s'"), *Args[2]);
		return;
	}
	std::string Error;
	const bool bOk = Sim->GetBuildSystem()->SetRecipeAt(
	    FCString::Atoi(*Args[0]), FCString::Atoi(*Args[1]), RecipeId, &Error);
	UE_LOG(LogWorldConsole, Display, TEXT("[S8] world.recipe: %s err=\"%s\""),
	       bOk ? TEXT("ok") : TEXT("failed"), UTF8_TO_TCHAR(Error.c_str()));
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GSpawn100Command(
    TEXT("world.spawn100"),
    TEXT("Spawn N test machines (default 100) plus a belt line into the running simulation. "
         "Usage: world.spawn100 [Count] [OriginX] [OriginY]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleSpawn100));

static FAutoConsoleCommandWithWorldAndArgs GStepCommand(
    TEXT("world.step"), TEXT("Run N fixed simulation steps (100 ms each). Usage: world.step [Steps]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleStep));

static FAutoConsoleCommandWithWorldAndArgs GSaveCommand(
    TEXT("world.save"), TEXT("Save the simulation to Saved/SaveGames/<Slot>.aur1. Usage: world.save [Slot]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleSave));

static FAutoConsoleCommandWithWorldAndArgs GLoadCommand(
    TEXT("world.load"), TEXT("Load Saved/SaveGames/<Slot>.aur1 (falls back to backups). Usage: world.load [Slot]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleLoad));

static FAutoConsoleCommandWithWorldAndArgs GStatsCommand(
    TEXT("world.stats"), TEXT("Log simulation metrics (tick/machines/belts/power/step time)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleStats));

static FAutoConsoleCommand GQuitCommand(
    TEXT("world.quit"),
    TEXT("Flush logs and force-exit the process (deterministic headless shutdown)."),
    FConsoleCommandDelegate::CreateStatic(&HandleQuit));

static FAutoConsoleCommandWithWorldAndArgs GQuitDelayCommand(
    TEXT("world.quitdelay"),
    TEXT("S9.5: flush logs and force-exit after N seconds (default 3). "
         "Usage: world.quitdelay [Seconds] - lets a windowed run show the HUD, then exit 0."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleQuitDelay));

static FAutoConsoleCommandWithWorldAndArgs GS12ShotsCommand(
    TEXT("world.s12shots"),
    TEXT("S12: 1080p screenshots (T2 line + splitter/merger close-up) then quit. "
         "Usage: world.s12shots [Prefix] [AutoQuit] [Tag]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS12Shots));

/** S13.3：同一套 T2 布局（现在全是管道）的两张截图，目录/日志标签 = S13.3。 */
static FAutoConsoleCommandWithWorldAndArgs GPipeShotsCommand(
    TEXT("world.pipeshots"),
    TEXT("S13.3: pipe screenshots (whole line + flow close-up). "
         "Usage: world.pipeshots [Prefix=S13.3] [AutoQuit=1] [Tag=S13.3]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS12Shots));

static FAutoConsoleCommandWithWorldAndArgs GPlayModeCommand(
    TEXT("world.playmode"),
    TEXT("S9.5/S10.5: log the active playmode (machines/turrets/threat or wave/player spawn)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandlePlayMode));

static FAutoConsoleCommandWithWorldAndArgs GHelpCommand(
    TEXT("world.help"),
    TEXT("S9.5: log the playable entries, runtime switch command and key bindings."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleHelp));

static FAutoConsoleCommandWithWorldAndArgs GTechCommand(
    TEXT("world.tech"), TEXT("S8: log the P1 tech slice status and the 10-node list."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTech));

static FAutoConsoleCommandWithWorldAndArgs GResearchCommand(
    TEXT("world.research"),
    TEXT("S8: start a P1 tech. Usage: world.research [next|tech_key]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleResearch));

static FAutoConsoleCommandWithWorldAndArgs GEnemyCommand(
    TEXT("world.enemy"),
    TEXT("S8: spawn enemies. Usage: world.enemy [Count=6] [X=12] [Y=12] [Spread=4]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleEnemy));

static FAutoConsoleCommandWithWorldAndArgs GCombatCommand(
    TEXT("world.combat"), TEXT("S8: log enemies/kills/turret shots."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleCombat));

static FAutoConsoleCommandWithWorldAndArgs GTurretCommand(
    TEXT("world.turret"), TEXT("S8: log every turret's power state and shot count."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTurret));

static FAutoConsoleCommandWithWorldAndArgs GShieldCommand(
    TEXT("world.shield"), TEXT("S8: log player shield/health/slow state."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleShield));

static FAutoConsoleCommandWithWorldAndArgs GDamageCommand(
    TEXT("world.damage"), TEXT("S8: apply N enemy hits to the player. Usage: world.damage [Hits=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleDamage));

static FAutoConsoleCommandWithWorldAndArgs GQuickSaveCommand(
    TEXT("world.quicksave"), TEXT("S8: quick save to Saved/SaveGames/Quick.aur1 (same as K)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleQuickSave));

static FAutoConsoleCommandWithWorldAndArgs GQuickLoadCommand(
    TEXT("world.quickload"), TEXT("S8: quick load Saved/SaveGames/Quick.aur1 (same as L)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleQuickLoad));

static FAutoConsoleCommandWithWorldAndArgs GRecipeCommand(
    TEXT("world.recipe"),
    TEXT("S8: set a machine recipe. Usage: world.recipe <X> <Y> <recipe_key>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleRecipe));

static FAutoConsoleCommandWithWorldAndArgs GOreCommand(
    TEXT("world.ore"),
    TEXT("S7/R7: log ore field stats, nearest miner spot, R7 HUD prompt text and nearby veins. "
         "Usage: world.ore [CenterTileX=0] [CenterTileY=0]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleOre));

static FAutoConsoleCommandWithWorldAndArgs GOreStatCommand(
    TEXT("world.orestat"),
    TEXT("R7: log surface ore outcrop scatter stats (hit rate / per-vein / per-km2). "
         "Usage: world.orestat [RadiusChunks=3]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleOreStat));

static FAutoConsoleCommandWithWorldAndArgs GPowerCommand(
    TEXT("world.power"), TEXT("S7: log the power overlay summary (nodes/components/wires/unpowered)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandlePower));

static FAutoConsoleCommandWithWorldAndArgs GInvCommand(
    TEXT("world.inv"), TEXT("S7: log the 18-slot inventory."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleInventory));

static FAutoConsoleCommandWithWorldAndArgs GGiveCommand(
    TEXT("world.give"), TEXT("S7: add items. Usage: world.give <item_key> [count=10]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleGive));

static FAutoConsoleCommandWithWorldAndArgs GSelectCommand(
    TEXT("world.select"), TEXT("S7: select build def by 1-based index. Usage: world.select <1..8>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleSelect));

static FAutoConsoleCommandWithWorldAndArgs GRotateCommand(
    TEXT("world.rotate"), TEXT("S7: rotate the selected build def (0..3)."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleRotate));

static FAutoConsoleCommandWithWorldAndArgs GGhostCommand(
    TEXT("world.ghost"), TEXT("S7: validate a ghost at a tile. Usage: world.ghost <X> <Y>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleGhost));

static FAutoConsoleCommandWithWorldAndArgs GBuildCommand(
    TEXT("world.build"), TEXT("S7: build the selected def at a tile. Usage: world.build <X> <Y>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleBuild));

static FAutoConsoleCommandWithWorldAndArgs GDemolishCommand(
    TEXT("world.demolish"), TEXT("S7: demolish a tile. Usage: world.demolish <X> <Y>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleDemolish));

static FAutoConsoleCommandWithWorldAndArgs GDemolishRectCommand(
    TEXT("world.demolishrect"),
    TEXT("S7: box-select demolish. Usage: world.demolishrect <X0> <Y0> <X1> <Y1>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleDemolishRect));

static FAutoConsoleCommandWithWorldAndArgs GMachineCommand(
    TEXT("world.machine"), TEXT("S7: log a machine's status. Usage: world.machine <X> <Y>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleMachine));

static FAutoConsoleCommandWithWorldAndArgs GFeedCommand(
    TEXT("world.feed"),
    TEXT("S7: move items from the inventory into a machine (same path as the E key). "
         "Usage: world.feed <X> <Y> <item_key> [count=10]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleFeed));

static FAutoConsoleCommandWithWorldAndArgs GShotCommand(
    TEXT("world.shot"),
    TEXT("S7: visual evidence - frame the demo line in the build camera, open the inventory and "
         "save a 1920x1080 PNG with HUD/ghost/power overlay. Usage: world.shot [Name] [Delay] [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleShot));
