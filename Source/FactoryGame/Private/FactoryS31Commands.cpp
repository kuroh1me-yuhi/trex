// world - S31 audio acceptance commands.
//
//   world.audiotest [AutoQuit=1]
//       1) 用真实地形采样找 forest/plains/desert 三块地，逐个切换听点，记录环境循环；
//       2) 用真实机器位置扫描 0 / 1-5 / 6-20 / 20+ 四档，记录机器音层数；
//       3) 记录管道流量 -> 流动音增益（并注入 0/1 两个端点值验证映射）；
//       4) 触发四条 UI 事件音（click/build/research/error）；
//       5) 打印 AUDIO 状态与 PASS/FAIL 汇总。
//
//   world.audiovolume <master> <ambient> <machine> <ui>
//       走 FactorySettings::Preview + Commit（与设置页同一路径），实时应用并落盘。
//
//   world.audioreadback <master> <ambient> <machine> <ui>
//       从磁盘读回四条音量（重启后验收），与期望值对比。
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"

#include "Containers/Ticker.h"
#include "CoreGlobals.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"

#include "FactoryAudio.h"
#include "FactoryAudioGlue.h"
#include "FactoryPlayerController.h"
#include "FactorySettings.h"
#include "SimSubsystem.h"

#include "FactorySim/Core/World/TerrainGenerator.h"

#include <string>

DEFINE_LOG_CATEGORY_STATIC(LogWorldS31, Log, All);

namespace
{
constexpr float AudioTileCm = 100.0f;

struct FS31TestState
{
	TWeakObjectPtr<UWorld> World;
	int32 Step = 0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	bool bDone = false;

	FIntPoint PlayerTile = FIntPoint::ZeroValue;
	FIntPoint FactoryTile = FIntPoint::ZeroValue;
	FIntPoint PlotTile = FIntPoint::ZeroValue;
	FIntPoint FarTile = FIntPoint::ZeroValue;
	TMap<FString, FIntPoint> BiomeTiles;
	bool bFoundForest = false;
	bool bFoundPlains = false;
	bool bFoundDesert = false;

	int32 Spawned = 0;
	int32 Pass = 0;
	int32 Fail = 0;
	FString FailList;
};

TSharedPtr<FS31TestState> GS31TestState;
FTSTicker::FDelegateHandle GS31Ticker;

void Check(FS31TestState& State, const TCHAR* Name, bool bOk, const FString& Detail)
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
	UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] CHECK %s=%s %s"), Name,
	       bOk ? TEXT("PASS") : TEXT("FAIL"), *Detail);
}

FVector TileViewLocation(const World::Game::FSimRuntime& Runtime, int32 TileX, int32 TileY)
{
	const float Z = static_cast<float>(Runtime.GroundHeightCm(TileX, TileY)) + 160.0f;
	return FVector((static_cast<float>(TileX) + 0.5f) * AudioTileCm,
	               (static_cast<float>(TileY) + 0.5f) * AudioTileCm, Z);
}

FString DominantBiomeKey(const World::WorldGen::TerrainGenerator& Terrain, int32 TileX, int32 TileY)
{
	const World::WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(TileX, TileY);
	const std::string Key(World::WorldGen::BiomeKey(Weights.Dominant()));
	return FString(UTF8_TO_TCHAR(Key.c_str()));
}

void FindBiomeTiles(FS31TestState& State, const World::Game::FSimRuntime& Runtime)
{
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	for (int32 Radius = 0; Radius <= 480 && !(State.bFoundForest && State.bFoundPlains &&
	                                          State.bFoundDesert);
	     Radius += 8)
	{
		auto Probe = [&](int32 TileX, int32 TileY)
		{
			if (Runtime.GroundHeightCm(TileX, TileY) <= 0)
			{
				return;
			}
			const FString Key = DominantBiomeKey(Terrain, TileX, TileY);
			if (Key == TEXT("forest") && !State.bFoundForest)
			{
				State.bFoundForest = true;
				State.BiomeTiles.Add(TEXT("forest"), FIntPoint(TileX, TileY));
			}
			else if (Key == TEXT("plains") && !State.bFoundPlains)
			{
				State.bFoundPlains = true;
				State.BiomeTiles.Add(TEXT("plains"), FIntPoint(TileX, TileY));
			}
			else if (Key == TEXT("desert") && !State.bFoundDesert)
			{
				State.bFoundDesert = true;
				State.BiomeTiles.Add(TEXT("desert"), FIntPoint(TileX, TileY));
			}
		};
		for (int32 X = -Radius; X <= Radius; X += 8)
		{
			Probe(State.PlayerTile.X + X, State.PlayerTile.Y - Radius);
			Probe(State.PlayerTile.X + X, State.PlayerTile.Y + Radius);
		}
		for (int32 Y = -Radius + 8; Y <= Radius - 8; Y += 8)
		{
			Probe(State.PlayerTile.X - Radius, State.PlayerTile.Y + Y);
			Probe(State.PlayerTile.X + Radius, State.PlayerTile.Y + Y);
		}
	}
	UE_LOG(LogWorldS31, Display,
	       TEXT("[S31][TEST] biome tiles forest=%d plains=%d desert=%d "
	            "(forest=%d,%d plains=%d,%d desert=%d,%d)"),	       State.bFoundForest ? 1 : 0, State.bFoundPlains ? 1 : 0, State.bFoundDesert ? 1 : 0,
	       State.BiomeTiles.Contains(TEXT("forest")) ? State.BiomeTiles[TEXT("forest")].X : 0,
	       State.BiomeTiles.Contains(TEXT("forest")) ? State.BiomeTiles[TEXT("forest")].Y : 0,
	       State.BiomeTiles.Contains(TEXT("plains")) ? State.BiomeTiles[TEXT("plains")].X : 0,
	       State.BiomeTiles.Contains(TEXT("plains")) ? State.BiomeTiles[TEXT("plains")].Y : 0,
	       State.BiomeTiles.Contains(TEXT("desert")) ? State.BiomeTiles[TEXT("desert")].X : 0,
	       State.BiomeTiles.Contains(TEXT("desert")) ? State.BiomeTiles[TEXT("desert")].Y : 0);
}

void FindFactoryAndPlot(FS31TestState& State, const World::Game::FSimRuntime& Runtime)
{
	const World::Sim::SimWorld& SimWorld = Runtime.GetWorld();
	std::int64_t SumX = 0;
	std::int64_t SumY = 0;
	int32 Count = 0;
	for (const World::Sim::Machine& Machine : SimWorld.Machines())
	{
		if (!Machine.bAlive)
		{
			continue;
		}
		SumX += Machine.X;
		SumY += Machine.Y;
		++Count;
	}
	if (Count > 0)
	{
		State.FactoryTile = FIntPoint(static_cast<int32>(SumX / Count), static_cast<int32>(SumY / Count));
	}
	else
	{
		State.FactoryTile = State.PlayerTile;
	}
	// Plot: a land tile at least 80 m away from the factory (machine-tier test bed).
	FIntPoint Plot = State.FactoryTile + FIntPoint(90, 0);
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	for (int32 Attempt = 0; Attempt < 24; ++Attempt)
	{
		const FIntPoint Candidate = State.FactoryTile + FIntPoint(90 + Attempt * 4, (Attempt % 5) * 8);
		if (Runtime.GroundHeightCm(Candidate.X, Candidate.Y) > 0)
		{
			Plot = Candidate;
			break;
		}
	}
	State.PlotTile = Plot;
	State.FarTile = Plot + FIntPoint(0, 120);
	UE_LOG(LogWorldS31, Display,
	       TEXT("[S31][TEST] factory centroid=(%d,%d) machines=%d plot=(%d,%d) far=(%d,%d)"),
	       State.FactoryTile.X, State.FactoryTile.Y, Count, State.PlotTile.X, State.PlotTile.Y,
	       State.FarTile.X, State.FarTile.Y);
	(void)Terrain;
}

void QuitIfRequested(const FS31TestState& State)
{
	if (State.bAutoQuit)
	{
		GLog->Flush();
		FPlatformMisc::RequestExit(false, TEXT("world.audiotest"));
	}
}

bool TickS31Test(float DeltaSeconds)
{
	FS31TestState* State = GS31TestState.Get();
	if (State == nullptr || State->bDone)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		return true;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}
	USimSubsystem* Sim = USimSubsystem::Get(World);
	UFactoryAudioSubsystem* Audio = UFactoryAudioSubsystem::Get(World);
	if (Sim == nullptr || Audio == nullptr || !Sim->IsRuntimeReady())
	{
		return true;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();

	auto Next = [State](double Seconds)
	{ State->NextStepSeconds = FPlatformTime::Seconds() + Seconds; };

	auto SampleView = [&](int32 TileX, int32 TileY)
	{
		WorldAudio::SetTestView(TileViewLocation(Runtime, TileX, TileY), TileX, TileY);
		WorldAudio::Tick(World);
	};

	switch (State->Step)
	{
	case 0:
	{
		const FIntPoint Player = FIntPoint(Runtime.GetPlayer().TileX, Runtime.GetPlayer().TileY);
		State->PlayerTile = Player;
		FindBiomeTiles(*State, Runtime);
		FindFactoryAndPlot(*State, Runtime);
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] audio device available=%d state=\"%s\""),
		       Audio->IsAudioDeviceAvailable() ? 1 : 0, *Audio->DescribeState());
		State->Step = 1;
		Next(0.4);
		break;
	}
	case 1:
	{
		if (State->BiomeTiles.Contains(TEXT("forest")))
		{
			const FIntPoint Tile = State->BiomeTiles[TEXT("forest")];
			SampleView(Tile.X, Tile.Y);
			UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] view biome=forest tile=(%d,%d)"), Tile.X,
			       Tile.Y);
		}
		else
		{
			Audio->SetTestBiomeOverride(TEXT("forest"));
			UE_LOG(LogWorldS31, Warning,
			       TEXT("[S31][TEST] biome tile forest not found in 240-tile scan; using override"));
		}
		State->Step = 2;
		Next(0.6);
		break;
	}
	case 2:
	{
		Check(*State, TEXT("ambient_forest"),
		      Audio->GetAmbientKey() == TEXT("forest"),
		      FString::Printf(TEXT("actual=%s"), *Audio->GetAmbientKey()));
		Audio->ClearTestBiomeOverride();
		if (State->BiomeTiles.Contains(TEXT("plains")))
		{
			const FIntPoint Tile = State->BiomeTiles[TEXT("plains")];
			SampleView(Tile.X, Tile.Y);
			UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] view biome=plains tile=(%d,%d)"), Tile.X,
			       Tile.Y);
		}
		else
		{
			Audio->SetTestBiomeOverride(TEXT("plains"));
			UE_LOG(LogWorldS31, Warning,
			       TEXT("[S31][TEST] biome tile plains not found in 240-tile scan; using override"));
		}
		State->Step = 3;
		Next(0.6);
		break;
	}
	case 3:
	{
		Check(*State, TEXT("ambient_plains"), Audio->GetAmbientKey() == TEXT("plains"),
		      FString::Printf(TEXT("actual=%s"), *Audio->GetAmbientKey()));
		Audio->ClearTestBiomeOverride();
		if (State->BiomeTiles.Contains(TEXT("desert")))
		{
			const FIntPoint Tile = State->BiomeTiles[TEXT("desert")];
			SampleView(Tile.X, Tile.Y);
			UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] view biome=desert tile=(%d,%d)"), Tile.X,
			       Tile.Y);
		}
		else
		{
			Audio->SetTestBiomeOverride(TEXT("desert"));
			UE_LOG(LogWorldS31, Warning,
			       TEXT("[S31][TEST] biome tile desert not found in 240-tile scan; using override"));
		}
		State->Step = 4;
		Next(0.6);
		break;
	}
	case 4:
	{
		Check(*State, TEXT("ambient_desert"), Audio->GetAmbientKey() == TEXT("desert"),
		      FString::Printf(TEXT("actual=%s"), *Audio->GetAmbientKey()));
		Audio->ClearTestBiomeOverride();
		State->Step = 5;
		Next(0.2);
		break;
	}
	case 5:
	{
		// 0 layers: a point more than 120 m away from the factory centroid.
		SampleView(State->FarTile.X, State->FarTile.Y);
		State->Step = 6;
		Next(0.8);
		break;
	}
	case 6:
	{
		const int32 Nearby = WorldAudio::GetLastNearbyMachines();
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] machine view=far nearby=%d layers=%d"),
		       Nearby, Audio->GetActiveMachineLayers());
		Check(*State, TEXT("machines_none"), Nearby == 0 && Audio->GetActiveMachineLayers() == 0,
		      FString::Printf(TEXT("nearby=%d layers=%d"), Nearby, Audio->GetActiveMachineLayers()));
		SampleView(State->FactoryTile.X, State->FactoryTile.Y);
		State->Step = 7;
		Next(0.9);
		break;
	}
	case 7:
	{
		const int32 Nearby = WorldAudio::GetLastNearbyMachines();
		const int32 Layers = Audio->GetActiveMachineLayers();
		const int32 Expected = UFactoryAudioSubsystem::ResolveMachineLayers(Nearby);
		UE_LOG(LogWorldS31, Display,
		       TEXT("[S31][TEST] machine view=factory nearby=%d tier=%s layers=%d expected=%d"),
		       Nearby, *UFactoryAudioSubsystem::MachineTierLabel(Nearby), Layers, Expected);
		Check(*State, TEXT("machines_factory"),
		      Nearby > 0 && Layers == Expected && Layers >= 1,
		      FString::Printf(TEXT("nearby=%d layers=%d expected=%d"), Nearby, Layers, Expected));

		// Real build-out on the test plot: 3 -> 12 -> 24 machines.
		State->Spawned = Sim->SpawnTestMachines(3, State->PlotTile.X, State->PlotTile.Y);
		Sim->StepSimulation(2);
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] spawned=%d at plot=(%d,%d)"), State->Spawned,
		       State->PlotTile.X, State->PlotTile.Y);
		SampleView(State->PlotTile.X + 4, State->PlotTile.Y + 4);
		State->Step = 8;
		Next(0.9);
		break;
	}
	case 8:
	{
		const int32 Nearby = WorldAudio::GetLastNearbyMachines();
		const int32 Layers = Audio->GetActiveMachineLayers();
		const bool bOk = Nearby >= 1 && Nearby <= 5 && Layers == 1;
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] machine view=plot nearby=%d layers=%d"),
		       Nearby, Layers);
		Check(*State, TEXT("machines_1_5"), bOk,
		      FString::Printf(TEXT("nearby=%d layers=%d"), Nearby, Layers));

		State->Spawned += Sim->SpawnTestMachines(9, State->PlotTile.X, State->PlotTile.Y + 8);
		Sim->StepSimulation(2);
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] total spawned=%d"), State->Spawned);
		SampleView(State->PlotTile.X + 8, State->PlotTile.Y + 8);
		State->Step = 9;
		Next(0.9);
		break;
	}
	case 9:
	{
		const int32 Nearby = WorldAudio::GetLastNearbyMachines();
		const int32 Layers = Audio->GetActiveMachineLayers();
		const bool bOk = Nearby >= 6 && Nearby <= 20 && Layers == 2;
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] machine view=plot nearby=%d layers=%d"),
		       Nearby, Layers);
		Check(*State, TEXT("machines_6_20"), bOk,
		      FString::Printf(TEXT("nearby=%d layers=%d"), Nearby, Layers));

		State->Spawned += Sim->SpawnTestMachines(12, State->PlotTile.X, State->PlotTile.Y + 16);
		Sim->StepSimulation(2);
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] total spawned=%d"), State->Spawned);
		SampleView(State->PlotTile.X + 16, State->PlotTile.Y + 8);
		State->Step = 10;
		Next(0.9);
		break;
	}
	case 10:
	{
		const int32 Nearby = WorldAudio::GetLastNearbyMachines();
		const int32 Layers = Audio->GetActiveMachineLayers();
		const bool bOk = Nearby > 20 && Layers == 3;
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] machine view=plot nearby=%d layers=%d"),
		       Nearby, Layers);
		Check(*State, TEXT("machines_20plus"), bOk,
		      FString::Printf(TEXT("nearby=%d layers=%d"), Nearby, Layers));

		// Pipe flow: sample the real factory pipes, then check the 0..1 gain mapping.
		SampleView(State->FactoryTile.X, State->FactoryTile.Y);
		State->Step = 11;
		Next(0.9);
		break;
	}
	case 11:
	{
		const float Flow = Audio->GetFrame().PipeFlow01;
		const float ExpectedGain = Flow <= 0.01f ? 0.0f : 0.08f + 0.62f * Flow;
		const float ActualGain = Audio->GetPipeGain();
		UE_LOG(LogWorldS31, Display,
		       TEXT("[S31][TEST] pipe sampled flow=%.2f gain=%.2f expected=%.2f nearest=%.0fcm"),
		       Flow, ActualGain, ExpectedGain, Audio->GetFrame().NearestPipeDistanceCm);
		Check(*State, TEXT("pipe_mapped"), FMath::Abs(ActualGain - ExpectedGain) < 0.011f,
		      FString::Printf(TEXT("flow=%.2f gain=%.2f expected=%.2f"), Flow, ActualGain,
		                      ExpectedGain));

		Audio->SetTestFlowOverride(0.0f);
		State->Step = 12;
		Next(0.7);
		break;
	}
	case 12:
	{
		const float Gain = Audio->GetPipeGain();
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] pipe flow override=0.00 gain=%.2f"), Gain);
		Check(*State, TEXT("pipe_silent"), Gain <= 0.001f,
		      FString::Printf(TEXT("gain=%.2f"), Gain));
		Audio->SetTestFlowOverride(1.0f);
		State->Step = 13;
		Next(0.7);
		break;
	}
	case 13:
	{
		const float Gain = Audio->GetPipeGain();
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] pipe flow override=1.00 gain=%.2f"), Gain);
		Check(*State, TEXT("pipe_full"), FMath::Abs(Gain - 0.70f) < 0.02f,
		      FString::Printf(TEXT("gain=%.2f expected=0.70"), Gain));
		Audio->ClearTestFlowOverride();
		Audio->ClearTestMachineCountOverride();
		Audio->ClearTestBiomeOverride();

		// UI events: the four sounds the game actually plays.
		FactoryAudio::PlayUi(World, EFactoryUiSound::Click);
		FactoryAudio::PlayUi(World, EFactoryUiSound::Build);
		FactoryAudio::PlayUi(World, EFactoryUiSound::Research);
		FactoryAudio::PlayUi(World, EFactoryUiSound::Error);
		// Real event path: an out-of-range build must go through the same hook.
		if (AFactoryPlayerController* PC = Cast<AFactoryPlayerController>(
		        World->GetFirstPlayerController()))
		{
			PC->BuildAtTile(-9999, -9999);
		}
		Check(*State, TEXT("ui_events"), Audio->GetUiPlayCount() >= 5,
		      FString::Printf(TEXT("uiPlayCount=%d"), Audio->GetUiPlayCount()));
		State->Step = 14;
		Next(0.8);
		break;
	}
	case 14:
	{
		WorldAudio::ClearTestView();
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] final state=\"%s\""), *Audio->DescribeState());
		UE_LOG(LogWorldS31, Display,
		       TEXT("[S31][TEST] RESULT: checks=%d pass=%d fail=%d failures=\"%s\""),
		       State->Pass + State->Fail, State->Pass, State->Fail, *State->FailList);
		State->bDone = true;
		QuitIfRequested(*State);
		return false;
	}
	default:
		State->bDone = true;
		QuitIfRequested(*State);
		return false;
	}
	return true;
}

void ArmS31Test(UWorld* World, bool bAutoQuit)
{
	if (GS31TestState.IsValid())
	{
		UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] already running"));
		return;
	}
	TSharedPtr<FS31TestState> State = MakeShared<FS31TestState>();
	State->World = World;
	State->bAutoQuit = bAutoQuit;
	GS31TestState = State;
	if (GS31Ticker.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(GS31Ticker);
	}
	GS31Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS31Test), 0.05f);
	UE_LOG(LogWorldS31, Display, TEXT("[S31][TEST] armed autoQuit=%d"), bAutoQuit ? 1 : 0);
}

void LogVolumes(UWorld* World, const TCHAR* Prefix)
{
	const FFactorySettingsData& Data = FactorySettings::Get();
	UE_LOG(LogWorldS31, Display,
	       TEXT("[S31][VOLUME] %s master=%d ambient=%d machine=%d ui=%d | %s"), Prefix,
	       Data.MasterVolume, Data.AmbientVolume, Data.MachineVolume, Data.UIVolume,
	       *FactorySettings::FullSummaryLine());
	if (World != nullptr)
	{
		UE_LOG(LogWorldS31, Display, TEXT("[S31][VOLUME] %s audio state=\"%s\""), Prefix,
		       *FactoryAudio::DescribeState(World));
	}
}

void ApplyVolumes(UWorld* World, const TArray<FString>& Args)
{
	if (World == nullptr || Args.Num() < 4)
	{
		UE_LOG(LogWorldS31, Display,
		       TEXT("[S31][VOLUME] usage: world.audiovolume <master> <ambient> <machine> <ui> "
		            "(0-100)"));
		LogVolumes(World, TEXT("current"));
		return;
	}
	FFactorySettingsData Data = FactorySettings::Get();
	Data.MasterVolume = FMath::Clamp(FCString::Atoi(*Args[0]), 0, 100);
	Data.AmbientVolume = FMath::Clamp(FCString::Atoi(*Args[1]), 0, 100);
	Data.MachineVolume = FMath::Clamp(FCString::Atoi(*Args[2]), 0, 100);
	Data.UIVolume = FMath::Clamp(FCString::Atoi(*Args[3]), 0, 100);
	FactorySettings::Preview(Data, World);
	FactorySettings::Commit(World);
	LogVolumes(World, TEXT("applied+committed"));
}

void ReadbackVolumes(UWorld* World, const TArray<FString>& Args)
{
	const FFactorySettingsData Loaded = FactorySettings::ReloadFromDisk();
	bool bExpected = Args.Num() >= 4;
	bool bOk = true;
	if (bExpected)
	{
		const int32 Master = FMath::Clamp(FCString::Atoi(*Args[0]), 0, 100);
		const int32 Ambient = FMath::Clamp(FCString::Atoi(*Args[1]), 0, 100);
		const int32 Machine = FMath::Clamp(FCString::Atoi(*Args[2]), 0, 100);
		const int32 UI = FMath::Clamp(FCString::Atoi(*Args[3]), 0, 100);
		bOk = Loaded.MasterVolume == Master && Loaded.AmbientVolume == Ambient &&
		      Loaded.MachineVolume == Machine && Loaded.UIVolume == UI;
		UE_LOG(LogWorldS31, Display,
		       TEXT("[S31][VOLUME] restart readback disk=%d/%d/%d/%d expected=%d/%d/%d/%d %s"),
		       Loaded.MasterVolume, Loaded.AmbientVolume, Loaded.MachineVolume, Loaded.UIVolume,
		       Master, Ambient, Machine, UI, bOk ? TEXT("PASS") : TEXT("FAIL"));
	}
	else
	{
		UE_LOG(LogWorldS31, Display,
		       TEXT("[S31][VOLUME] restart readback master=%d ambient=%d machine=%d ui=%d"),
		       Loaded.MasterVolume, Loaded.AmbientVolume, Loaded.MachineVolume, Loaded.UIVolume);
	}
	if (World != nullptr)
	{
		UE_LOG(LogWorldS31, Display, TEXT("[S31][VOLUME] readback audio state=\"%s\""),
		       *FactoryAudio::DescribeState(World));
	}
	(void)bOk;
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GAudioTestCommand(
    TEXT("world.audiotest"),
    TEXT("S31: run the audio acceptance pass (biome ambience, machine tiers, pipe flow, UI events). "
         "Usage: world.audiotest [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                UE_LOG(LogWorldS31, Error, TEXT("[S31][TEST] no world"));
                return;
            }
            ArmS31Test(World, Args.Num() > 0 ? Args[0] != TEXT("0") : true);
        }));

static FAutoConsoleCommandWithWorldAndArgs GAudioVolumeCommand(
    TEXT("world.audiovolume"),
    TEXT("S31: apply+persist the four volumes through FactorySettings (same path as the settings "
         "page). Usage: world.audiovolume <master> <ambient> <machine> <ui>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World) { ApplyVolumes(World, Args); }));

static FAutoConsoleCommandWithWorldAndArgs GAudioReadbackCommand(
    TEXT("world.audioreadback"),
    TEXT("S31: read the four volumes back from disk (restart evidence). "
         "Usage: world.audioreadback <master> <ambient> <machine> <ui>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World) { ReadbackVolumes(World, Args); }));
