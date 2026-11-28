// world - S31 audio glue implementation.
#include "FactoryAudioGlue.h"

#include "FactoryAudio.h"
#include "FactorySettings.h"
#include "SimSubsystem.h"

#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"

#include "FactorySim/Core/World/TerrainGenerator.h"

#include <cstdint>
#include <string>

namespace
{
constexpr float MachineSpacingCm = 100.0f;
constexpr float MachineRadiusCm = 4000.0f;

bool GTestViewValid = false;
FVector GTestViewLocation = FVector::ZeroVector;
int32 GTestViewTileX = 0;
int32 GTestViewTileY = 0;
int32 GLastNearbyMachines = 0;

TWeakObjectPtr<UWorld> GLastWorld;
double GLastSampleSeconds = -1.0;

FVector MachineLocation(const World::Game::FSimRuntime& Runtime, const World::Sim::Machine& Machine)
{
	const float X = (static_cast<float>(Machine.X) + Machine.EffectiveWidth() * 0.5f) * MachineSpacingCm;
	const float Y = (static_cast<float>(Machine.Y) + Machine.EffectiveHeight() * 0.5f) * MachineSpacingCm;
	const float Z = static_cast<float>(Runtime.GroundHeightCm(Machine.X, Machine.Y)) + 50.0f;
	return FVector(X, Y, Z);
}

int32 GroundZ(const World::Game::FSimRuntime& Runtime, int32 TileX, int32 TileY)
{
	return Runtime.GroundHeightCm(TileX, TileY);
}

FString BiomeKeyString(const World::WorldGen::TerrainGenerator& Terrain, int32 TileX, int32 TileY)
{
	const World::WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(TileX, TileY);
	const std::string Key(World::WorldGen::BiomeKey(Weights.Dominant()));
	return FString(UTF8_TO_TCHAR(Key.c_str()));
}
} // namespace

namespace WorldAudio
{
void SetTestView(const FVector& Location, int32 TileX, int32 TileY)
{
	GTestViewValid = true;
	GTestViewLocation = Location;
	GTestViewTileX = TileX;
	GTestViewTileY = TileY;
	// Force the next sample through even if it was just sampled.
	GLastSampleSeconds = -1.0;
}

void ClearTestView()
{
	GTestViewValid = false;
	GLastSampleSeconds = -1.0;
}

bool HasTestView()
{
	return GTestViewValid;
}

int32 GetLastNearbyMachines()
{
	return GLastNearbyMachines;
}

FVector GetListenerLocation(UWorld* World)
{
	if (GTestViewValid)
	{
		return GTestViewLocation;
	}
	if (World != nullptr)
	{
		if (const APlayerController* PC = World->GetFirstPlayerController())
		{
			if (const APawn* Pawn = PC->GetPawn())
			{
				return Pawn->GetActorLocation();
			}
		}
	}
	return FVector::ZeroVector;
}

void Tick(UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}

	// 10 Hz is plenty for slow ambience/layer changes and keeps the per-frame
	// machine scan (1,000 machines worst case) out of the render thread budget.
	const double Now = World->GetTimeSeconds();
	if (!GTestViewValid && GLastWorld.Get() == World && GLastSampleSeconds >= 0.0 &&
	    Now - GLastSampleSeconds < 0.1)
	{
		return;
	}
	GLastWorld = World;
	GLastSampleSeconds = Now;

	FVector Listener;
	int32 TileX = 0;
	int32 TileY = 0;
	if (GTestViewValid)
	{
		Listener = GTestViewLocation;
		TileX = GTestViewTileX;
		TileY = GTestViewTileY;
	}
	else
	{
		const APlayerController* PC = World->GetFirstPlayerController();
		const APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
		if (Pawn == nullptr)
		{
			return;
		}
		Listener = Pawn->GetActorLocation();
		TileX = FMath::FloorToInt(Listener.X / MachineSpacingCm);
		TileY = FMath::FloorToInt(Listener.Y / MachineSpacingCm);
	}

	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::Sim::SimWorld& SimWorld = Runtime.GetWorld();

	// --- biome (sampled from the real terrain weights at the player tile) ----
	FString Biome = TEXT("plains");
	if (Runtime.IsInitialized())
	{
		Biome = BiomeKeyString(Runtime.GetTerrain(), TileX, TileY);
	}

	// --- nearby machines (alive, 2D distance within 40 m) --------------------
	int32 Nearby = 0;
	float BestDistance = FLT_MAX;
	FVector BestLocation = Listener;
	for (const World::Sim::Machine& Machine : SimWorld.Machines())
	{
		if (!Machine.bAlive)
		{
			continue;
		}
		const FVector Location = MachineLocation(Runtime, Machine);
		const float Distance = FVector::Dist2D(Listener, Location);
		if (Distance <= MachineRadiusCm)
		{
			++Nearby;
			if (Distance < BestDistance)
			{
				BestDistance = Distance;
				BestLocation = Location;
			}
		}
	}
	GLastNearbyMachines = Nearby;

	// --- pipe flow (integer fill ratio of the alive node capacity; the network
	// already knows a pump holds 8 and a joint 4, so ask it instead of assuming).
	float PipeFlow = 0.0f;
	FVector BestPipeLocation = Listener;
	float BestPipeDistance = FLT_MAX;
	for (const World::Sim::PipeNode& Node : SimWorld.Pipes().Nodes())
	{
		if (!Node.bAlive)
		{
			continue;
		}
		const FVector Location(static_cast<float>(Node.X) * MachineSpacingCm + 50.0f,
		                       static_cast<float>(Node.Y) * MachineSpacingCm + 50.0f,
		                       static_cast<float>(GroundZ(Runtime, Node.X, Node.Y)) + 30.0f);
		const float Distance = FVector::Dist2D(Listener, Location);
		if (Distance < BestPipeDistance)
		{
			BestPipeDistance = Distance;
			BestPipeLocation = Location;
		}
	}
	const World::Sim::SimStats& Stats = SimWorld.GetStats();
	const std::uint32_t PipeCapacity = SimWorld.Pipes().TotalCapacity();
	if (PipeCapacity > 0)
	{
		PipeFlow = FMath::Clamp(static_cast<float>(Stats.PipeItemCount) /
		                            static_cast<float>(PipeCapacity),
		                        0.0f, 1.0f);
	}

	const FFactorySettingsData& Settings = FactorySettings::Get();

	FFactoryAudioFrame Frame;
	Frame.Biome = Biome;
	Frame.NearbyMachines = Nearby;
	Frame.NearestMachineLocation = BestLocation;
	Frame.NearestMachineDistanceCm = BestDistance == FLT_MAX ? 0.0f : BestDistance;
	Frame.PipeFlow01 = PipeFlow;
	Frame.NearestPipeLocation = BestPipeLocation;
	Frame.NearestPipeDistanceCm = BestPipeDistance == FLT_MAX ? 0.0f : BestPipeDistance;
	Frame.ListenerLocation = Listener;
	Frame.MasterVolume = Settings.MasterVolume;
	Frame.AmbientVolume = Settings.AmbientVolume;
	Frame.MachineVolume = Settings.MachineVolume;
	Frame.UIVolume = Settings.UIVolume;

	FactoryAudio::SubmitFrame(World, Frame);
}
} // namespace WorldAudio
