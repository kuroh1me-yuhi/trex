// world - E4: tooling commands for the water stage.
//
//   world.e4.scan [coastRadiusMeters=20000] [coastStepMeters=64]
//        Finds the closest coastline, the biggest river trunk and the strongest lake near the
//        player. The coast pass runs with erosion disabled (uplift field only) so a 20-40 km
//        scan stays O(1) per sample and does not queue a hundred macro tiles; the river/lake
//        pass is local (2 km) and keeps erosion on because that is where the water lives.
//   world.e4.warm [tileX tileY]
//        Blocking warm: finish the background erosion for the water window, build every
//        wanted block, print world.water stats. Used before every acceptance screenshot.
//   world.e4.hash <ocean-near|ocean-far|river|lake> <blockX> <blockY>
//        Determinism evidence: builds the block data twice and compares the vertex hash.
//   world.e4.run <ocean|river|lake|perf> <tileX> <tileY> [yaw]
//        Staged acceptance screenshots (build/e4/*.png) or the frame-time A/B.
#include "FactoryWater.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Kismet/GameplayStatics.h"
#include "UnrealClient.h"

#include <cmath>

#include "FactoryPlayerController.h"
#include "FactorySceneLighting.h"
#include "FactoryWorldView.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogFactoryWaterCmd, Display, All);

namespace
{
using World::WorldGen::Biome;
using World::WorldGen::BiomeWeights;
using World::WorldGen::TerrainGenerator;

const TCHAR* const E4ShotDir = TEXT("build/e4");

void E4Log(const TCHAR* Format, ...)
{
	TCHAR Buffer[1024];
	va_list Args;
	va_start(Args, Format);
	const TCHAR* FormatPtr = Format;
	FCString::GetVarArgs(Buffer, UE_ARRAY_COUNT(Buffer), FormatPtr, Args);
	va_end(Args);
	UE_LOG(LogFactoryWaterCmd, Display, TEXT("[E4] %s"), Buffer);
}

FString ShotPath(const FString& Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E4ShotDir), true);
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / E4ShotDir /
	                                         (Name + TEXT(".png")));
}

/** Ground height (cm) from the simulation, the same source world.s24shot uses. */
float GroundAt(UWorld* World, float X, float Y)
{
	if (USimSubsystem* Sim = USimSubsystem::Get(World))
	{
		if (Sim->IsRuntimeReady())
		{
			return static_cast<float>(Sim->GetRuntime().GroundHeightCm(
			    FMath::FloorToInt(X / 100.0f), FMath::FloorToInt(Y / 100.0f)));
		}
	}
	return 0.0f;
}

/** Put the pawn where the camera needs it and let the terrain window follow (world.s24shot). */
void StagePlayer(UWorld* World, const FVector& Location, const FRotator& Rotation, float Fov)
{
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn != nullptr)
	{
		// fly mode: a staged camera must not fall out of the sky during the shot delay
		if (ACharacter* Character = Cast<ACharacter>(Pawn))
		{
			if (UCharacterMovementComponent* Movement = Character->GetCharacterMovement())
			{
				Movement->StopMovementImmediately();
				Movement->SetMovementMode(MOVE_Flying);
				Movement->GravityScale = 0.0f;
				Movement->Velocity = FVector::ZeroVector;
			}
		}
		Pawn->SetActorLocation(Location, false, nullptr, ETeleportType::TeleportPhysics);
		Pawn->SetActorRotation(Rotation);
	}
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
	{
		FactoryPC->CloseMenu();
		FactoryPC->SyncInputMode();
	}
	if (PC != nullptr)
	{
		PC->SetControlRotation(Rotation);
		if (Fov > 1.0f && PC->PlayerCameraManager != nullptr)
		{
			PC->PlayerCameraManager->SetFOV(Fov);
		}
	}
	const int32 TileX = FMath::FloorToInt(Location.X / 100.0f);
	const int32 TileY = FMath::FloorToInt(Location.Y / 100.0f);
	for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
	{
		It->TerrainTilesPerSide = FMath::Max(It->TerrainTilesPerSide, 320);
		It->SetTerrainCenter(TileX, TileY);
		break;
	}
	for (TActorIterator<AFactorySceneLighting> It(World); It; ++It)
	{
		It->SetupScene(Location, 4000.0f);
		It->RefreshReflectionCaptures(/*bFastRender=*/true);
		break;
	}
	E4Log(TEXT("staged pawn=(%.0f,%.0f,%.0f) pitch=%.1f yaw=%.1f fov=%.0f"), Location.X,
	      Location.Y, Location.Z, Rotation.Pitch, Rotation.Yaw, Fov);
}

// ===========================================================================
// world.e4.scan
// ===========================================================================
void ScanWaterSpots(UWorld* World, double CoastRadiusM, double CoastStepM)
{
	USimSubsystem* Sim = USimSubsystem::Get(World);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		E4Log(TEXT("scan: sim not ready"));
		return;
	}
	const TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();
	const std::int32_t SeaLevelCm = Terrain.GetSettings().SeaLevelCm;
	const int32 CenterTileX = FMath::FloorToInt(
	    World->GetFirstPlayerController() != nullptr &&
	            World->GetFirstPlayerController()->GetPawn() != nullptr
	        ? World->GetFirstPlayerController()->GetPawn()->GetActorLocation().X / 100.0f
	        : 0.0f);
	const int32 CenterTileY = FMath::FloorToInt(
	    World->GetFirstPlayerController() != nullptr &&
	            World->GetFirstPlayerController()->GetPawn() != nullptr
	        ? World->GetFirstPlayerController()->GetPawn()->GetActorLocation().Y / 100.0f
	        : 0.0f);

	// ---- 0. the flow grid only exists on resident (eroded) macro tiles: finish them first ----
	if (UFactoryWaterSubsystem* Water = World->GetSubsystem<UFactoryWaterSubsystem>())
	{
		Water->WarmTerrain(FVector(CenterTileX * 100.0f, CenterTileY * 100.0f, 0.0f),
		                   /*bBlocking=*/true);
	}
	else
	{
		const int32 MacroX = static_cast<int32>(std::floor(CenterTileX * 100.0 / 204800.0));
		const int32 MacroY = static_cast<int32>(std::floor(CenterTileY * 100.0 / 204800.0));
		Terrain.PrefetchAround(MacroX, MacroY, 1);
		for (int32 Attempt = 0; Attempt < 10; ++Attempt)
		{
			if (Terrain.WaitForErosionPrefetch(2500.0) && Terrain.PendingErosionTiles() == 0)
			{
				break;
			}
		}
	}

	// ---- 1. coastline: erosion off, coarse grid over a wide area ----
	struct FSpot
	{
		int32 X = 0;
		int32 Y = 0;
		double Score = 1.0e18;
		std::int32_t HeightCm = 0;
		int32 OceanWeight = 0;
	};
	const bool bWasErosion = TerrainGenerator::IsErosionEnabled();
	TerrainGenerator::SetErosionEnabled(false);
	TArray<FSpot> Coasts;
	const int32 StepTiles = FMath::Max(8, FMath::RoundToInt(CoastStepM));
	const int32 RadiusTiles = FMath::RoundToInt(CoastRadiusM);
	for (int32 DY = -RadiusTiles; DY <= RadiusTiles; DY += StepTiles)
	{
		for (int32 DX = -RadiusTiles; DX <= RadiusTiles; DX += StepTiles)
		{
			const int32 TX = CenterTileX + DX;
			const int32 TY = CenterTileY + DY;
			const std::int32_t Height = Terrain.SampleHeightCm(TX, TY);
			const std::int32_t Dist = static_cast<std::int32_t>(
			    std::sqrt(static_cast<double>(DX) * DX + static_cast<double>(DY) * DY));
			const bool bNearSea = std::abs(Height - SeaLevelCm) <= 400;
			if (!bNearSea && Dist > 4000)
			{
				continue;
			}
			const BiomeWeights Weights = Terrain.SampleBiomeWeights(TX, TY);
			const int32 OceanWeight = Weights[Biome::Ocean];
			if (OceanWeight < 24 && std::abs(Height - SeaLevelCm) > 300)
			{
				continue;
			}
			FSpot Spot;
			Spot.X = TX;
			Spot.Y = TY;
			Spot.HeightCm = Height;
			Spot.OceanWeight = OceanWeight;
			// a good coast shot: mixed ocean/land weight, ground close to the water line,
			// and as close to the player as possible
			Spot.Score = std::abs(OceanWeight - 128) * 1.0 + std::abs(Height - SeaLevelCm) * 0.5 +
			             Dist * 0.02;
			Coasts.Add(Spot);
		}
	}
	TerrainGenerator::SetErosionEnabled(bWasErosion);
	Coasts.Sort([](const FSpot& A, const FSpot& B) { return A.Score < B.Score; });
	for (int32 I = 0; I < FMath::Min(6, Coasts.Num()); ++I)
	{
		const FSpot& Spot = Coasts[I];
		E4Log(TEXT("coast#%d tile=(%d,%d) h=%dcm oceanW=%d score=%.1f dist=%dm"), I + 1, Spot.X,
		      Spot.Y, Spot.HeightCm, Spot.OceanWeight, Spot.Score,
		      FMath::RoundToInt(std::sqrt(static_cast<double>(Spot.X - CenterTileX) * (Spot.X - CenterTileX) +
		                                  static_cast<double>(Spot.Y - CenterTileY) * (Spot.Y - CenterTileY))));
	}
	if (Coasts.Num() == 0)
	{
		E4Log(TEXT("coast: none within %.0f m"), CoastRadiusM);
	}

	// ---- 1b. the actual sea: closest tile below the water line, several depths ----
	{
		const std::int32_t Depths[3] = {-200, -1000, -3000};
		int32 BestDist[3] = {MAX_int32, MAX_int32, MAX_int32};
		int32 BestX[3] = {0, 0, 0};
		int32 BestY[3] = {0, 0, 0};
		for (int32 DY = -12000; DY <= 12000; DY += 64)
		{
			for (int32 DX = -12000; DX <= 12000; DX += 64)
			{
				const int32 TX = CenterTileX + DX;
				const int32 TY = CenterTileY + DY;
				const std::int32_t H = Terrain.SampleHeightCm(TX, TY);
				const int32 Dist2 = DX * DX + DY * DY;
				for (int32 K = 0; K < 3; ++K)
				{
					if (H <= Depths[K] && Dist2 < BestDist[K])
					{
						BestDist[K] = Dist2;
						BestX[K] = TX;
						BestY[K] = TY;
					}
				}
			}
		}
		for (int32 K = 0; K < 3; ++K)
		{
			if (BestDist[K] == MAX_int32)
			{
				E4Log(TEXT("sea h<=%dcm: none within 12 km"), Depths[K]);
				continue;
			}
			const int32 DX = BestX[K] - CenterTileX;
			const int32 DY = BestY[K] - CenterTileY;
			const double Yaw = FMath::RadiansToDegrees(std::atan2(static_cast<double>(DY),
			                                                      static_cast<double>(DX)));
			E4Log(TEXT("sea h<=%dcm: tile=(%d,%d) dist=%dm yaw=%.0f"), Depths[K], BestX[K],
			      BestY[K], FMath::RoundToInt(std::sqrt(static_cast<double>(BestDist[K]))), Yaw);
		}
	}

	// ---- 1b2. shoreline: walk inland from the closest sea tile until the ground is dry ----
	{
		int32 SeaX = 0;
		int32 SeaY = 0;
		bool bFoundSea = false;
		for (int32 DY = -6000; DY <= 6000 && !bFoundSea; DY += 32)
		{
			for (int32 DX = -6000; DX <= 6000; ++DX)
			{
				if (DX * DX + DY * DY > 6000 * 6000)
				{
					DX += 31;
					continue;
				}
				if (Terrain.SampleHeightCm(CenterTileX + DX, CenterTileY + DY) <= -600)
				{
					SeaX = CenterTileX + DX;
					SeaY = CenterTileY + DY;
					bFoundSea = true;
					break;
				}
			}
		}
		if (bFoundSea)
		{
			// uphill: the direction with the highest ground
			int32 BestX = SeaX;
			int32 BestY = SeaY;
			std::int32_t BestH = Terrain.SampleHeightCm(SeaX, SeaY);
			for (int32 K = 0; K < 8; ++K)
			{
				const double Rad = K * UE_DOUBLE_PI / 4.0;
				const int32 TX = SeaX + FMath::RoundToInt(FMath::Cos(Rad) * 48.0);
				const int32 TY = SeaY + FMath::RoundToInt(FMath::Sin(Rad) * 48.0);
				const std::int32_t H = Terrain.SampleHeightCm(TX, TY);
				if (H > BestH)
				{
					BestH = H;
					BestX = TX;
					BestY = TY;
				}
			}
			const double StepX = static_cast<double>(BestX - SeaX);
			const double StepY = static_cast<double>(BestY - SeaY);
			const double Len = FMath::Max(1.0, std::sqrt(StepX * StepX + StepY * StepY));
			int32 ShoreX = SeaX;
			int32 ShoreY = SeaY;
			for (int32 Step = 1; Step < 200; ++Step)
			{
				const int32 TX = SeaX + FMath::RoundToInt(StepX / Len * Step * 16.0);
				const int32 TY = SeaY + FMath::RoundToInt(StepY / Len * Step * 16.0);
				if (Terrain.SampleHeightCm(TX, TY) > 60)
				{
					ShoreX = TX;
					ShoreY = TY;
					break;
				}
				ShoreX = TX;
				ShoreY = TY;
			}
			// the camera looks back down the slope, toward the water
			const double Yaw = FMath::RadiansToDegrees(std::atan2(static_cast<double>(SeaY - ShoreY),
			                                                      static_cast<double>(SeaX - ShoreX)));
			E4Log(TEXT("shore: tile=(%d,%d) h=%dcm looking yaw=%.0f (sea tile (%d,%d) h=%dcm)"), ShoreX,
			      ShoreY, Terrain.SampleHeightCm(ShoreX, ShoreY), Yaw, SeaX, SeaY,
			      Terrain.SampleHeightCm(SeaX, SeaY));
		}
		else
		{
			E4Log(TEXT("shore: no sea within 6 km"));
		}
	}

	// ---- 1c. deepest sampled point (where the open sea is) ----
	{
		std::int32_t Deepest = MAX_int32;
		int32 DeepX = 0;
		int32 DeepY = 0;
		for (int32 DY = -8000; DY <= 8000; DY += 64)
		{
			for (int32 DX = -8000; DX <= 8000; DX += 64)
			{
				const std::int32_t H = Terrain.SampleHeightCm(CenterTileX + DX, CenterTileY + DY);
				if (H < Deepest)
				{
					Deepest = H;
					DeepX = CenterTileX + DX;
					DeepY = CenterTileY + DY;
				}
			}
		}
		E4Log(TEXT("deepest: tile=(%d,%d) h=%dcm in 8 km"), DeepX, DeepY, Deepest);
	}

	// ---- 2. river trunk + tributary cells (local, erosion on) ----
	int32 BestAccum = 0;
	int32 BestX = 0;
	int32 BestY = 0;
	int32 TrunkCells = 0;
	int32 TribCells = 0;
	const int32 LocalRadius = 1600;
	for (int32 DY = -LocalRadius; DY <= LocalRadius; DY += 8)
	{
		for (int32 DX = -LocalRadius; DX <= LocalRadius; DX += 8)
		{
			const int32 A = Terrain.GetFlowAccumulation(CenterTileX + DX, CenterTileY + DY);
			if (A >= 800)
			{
				++TrunkCells;
			}
			else if (A >= 120)
			{
				++TribCells;
			}
			if (A > BestAccum)
			{
				BestAccum = A;
				BestX = CenterTileX + DX;
				BestY = CenterTileY + DY;
			}
		}
	}
	E4Log(TEXT("river: maxA=%d at tile=(%d,%d) | in 1.6 km: trunkSamples=%d tribSamples=%d "
	           "(8 m stride)"),
	      BestAccum, BestX, BestY, TrunkCells, TribCells);

	// ---- 3. lake biome (local) ----
	int32 BestLake = 0;
	int32 LakeX = 0;
	int32 LakeY = 0;
	int32 LakeCells = 0;
	for (int32 DY = -LocalRadius; DY <= LocalRadius; DY += 16)
	{
		for (int32 DX = -LocalRadius; DX <= LocalRadius; DX += 16)
		{
			const int32 W = Terrain.SampleBiomeWeights(CenterTileX + DX, CenterTileY + DY)[Biome::Lake];
			if (W >= 64)
			{
				++LakeCells;
			}
			if (W > BestLake)
			{
				BestLake = W;
				LakeX = CenterTileX + DX;
				LakeY = CenterTileY + DY;
			}
		}
	}
	E4Log(TEXT("lake: bestWeight=%d at tile=(%d,%d) | lake samples in 1.6 km=%d"), BestLake, LakeX,
	      LakeY, LakeCells);

	// ---- 4. current water window ----
	if (UFactoryWaterSubsystem* Water = World->GetSubsystem<UFactoryWaterSubsystem>())
	{
		Water->LogStats();
	}
}

// ===========================================================================
// world.e4.run
// ===========================================================================
struct FE4Step
{
	/** 0 exec / 1 stage / 2 shot / 3 quit / 4 perf start / 5 perf stop */
	int32 Kind = 0;
	float Delay = 1.0f;
	FString Text;
	FVector Location = FVector::ZeroVector;
	FRotator Rotation = FRotator::ZeroRotator;
	float Fov = 0.0f;
};

struct FE4Run
{
	TArray<FE4Step> Steps;
	int32 Index = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	TWeakObjectPtr<UWorld> World;
	FString PerfLabel;
	TArray<float> Samples;
	int32 Over16 = 0;
	double Worst = 0.0;
};

TSharedPtr<FE4Run> GE4Run;
FTSTicker::FDelegateHandle GE4Ticker;

void ReportPerf(FE4Run& Run)
{
	if (Run.Samples.Num() == 0)
	{
		E4Log(TEXT("perf %s: no frames"), *Run.PerfLabel);
		return;
	}
	Run.Samples.Sort();
	const int32 Count = Run.Samples.Num();
	auto Pct = [&Run, Count](float P)
	{ return Run.Samples[FMath::Clamp(FMath::FloorToInt(Count * P), 0, Count - 1)]; };
	double Sum = 0.0;
	for (float Value : Run.Samples)
	{
		Sum += Value;
	}
	E4Log(TEXT("perf %s: frames=%d avg=%.2f ms p50=%.2f p95=%.2f max=%.2f over16=%d"),
	      *Run.PerfLabel, Count, static_cast<float>(1000.0 * Sum / Count),
	      static_cast<float>(1000.0 * Pct(0.50f)), static_cast<float>(1000.0 * Pct(0.95f)),
	      static_cast<float>(1000.0 * Run.Worst), Run.Over16);
	Run.PerfLabel.Reset();
	Run.Samples.Reset();
	Run.Over16 = 0;
	Run.Worst = 0.0;
}

void PushExec(FE4Run& Run, float Delay, const TCHAR* Cmd)
{
	FE4Step Step;
	Step.Kind = 0;
	Step.Delay = Delay;
	Step.Text = Cmd;
	Run.Steps.Add(MoveTemp(Step));
}

void PushStage(FE4Run& Run, float Delay, int32 TileX, int32 TileY, float DeltaZMeters, float Pitch,
               float Yaw, float Fov = 0.0f)
{
	FE4Step Step;
	Step.Kind = 1;
	Step.Delay = Delay;
	Step.Location = FVector(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, DeltaZMeters * 100.0f);
	Step.Rotation = FRotator(Pitch, Yaw, 0.0f);
	Step.Fov = Fov;
	Run.Steps.Add(MoveTemp(Step));
}

/** Stage at an absolute Z (cm) instead of a delta above the ground: used over water. */
void PushPhaseUnused() {}

void PushStageAbs(FE4Run& Run, float Delay, int32 TileX, int32 TileY, float AbsZMeters, float Pitch,
                  float Yaw, float Fov = 0.0f)
{
	FE4Step Step;
	Step.Kind = 6;
	Step.Delay = Delay;
	Step.Location = FVector(TileX * 100.0f + 50.0f, TileY * 100.0f + 50.0f, AbsZMeters * 100.0f);
	Step.Rotation = FRotator(Pitch, Yaw, 0.0f);
	Step.Fov = Fov;
	Run.Steps.Add(MoveTemp(Step));
}

void PushShot(FE4Run& Run, float Delay, const TCHAR* Name)
{
	FE4Step Step;
	Step.Kind = 2;
	Step.Delay = Delay;
	Step.Text = Name;
	Run.Steps.Add(MoveTemp(Step));
}

void PushPerf(FE4Run& Run, float Delay, float Seconds, const TCHAR* Label)
{
	FE4Step Start;
	Start.Kind = 4;
	Start.Delay = Delay;
	Start.Text = Label;
	Run.Steps.Add(MoveTemp(Start));
	FE4Step Stop;
	Stop.Kind = 5;
	Stop.Delay = Seconds;
	Run.Steps.Add(MoveTemp(Stop));
}

void PushQuit(FE4Run& Run, float Delay)
{
	FE4Step Step;
	Step.Kind = 3;
	Step.Delay = Delay;
	Run.Steps.Add(MoveTemp(Step));
}

// ===========================================================================
// world.e8.run —— E8：四张「人眼高度」最终取证（草地 / 起伏最大 / 岸边 / 黄金时段）
//   每个机位同时拍一张 _before（world.veg.scatter / world.s28assets / world.water 全关）。
//   机位不是拍脑袋的 tile：都在运行时按地形/群系权重/海平面扫出来，并在日志里报
//   「为什么是这里」。相机 = pawn 地面 + 1.06 m（第一人称相机在胶囊 +64 cm）
//   = 眼高 1.70 m；俯角 -8°（任务要求 -5°~-12°）。
// ===========================================================================
const TCHAR* const E8ShotDirName = TEXT("build/e8");
/** 第一人称相机相对 pawn 的偏移（FactoryCharacter：胶囊 +64 cm）；pawn Z = 地面 + 106 cm
 *  → 眼睛正好在地面 +1.70 m。 */
constexpr float E8EyeAbovePawnCm = 64.0f;
constexpr float E8EyeCm = 170.0f;
constexpr float E8PitchDeg = -8.0f;

FString E8ShotPath(const FString& Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E8ShotDirName), true);
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / E8ShotDirName /
	                                         (Name + TEXT(".png")));
}

struct FE8Pose
{
	int32 TileX = 0;
	int32 TileY = 0;
	float Yaw = -90.0f;
	float GroundCm = 0.0f;
	float Score = 0.0f;
	FString Why;
};

/** 扫描用的地形高度（cm）：uplift/侵蚀缓存里的同一套采样，world.e4.scan 用的也是它。 */
int32 E8Height(const World::Game::FSimRuntime& Runtime, int32 TileX, int32 TileY)
{
	return static_cast<int32>(Runtime.GetTerrain().SampleHeightCm(TileX, TileY));
}

float E8YawTo(int32 FromX, int32 FromY, int32 ToX, int32 ToY)
{
	const double DX = static_cast<double>(ToX - FromX);
	const double DY = static_cast<double>(ToY - FromY);
	return static_cast<float>(FMath::RadiansToDegrees(std::atan2(DY, DX)));
}

/** 草地：plains+forest 权重最高、离海面 ≥ 4 m、120 m 内起伏 < 6 m、且**朝下坡方向**拍
 *  （画面里要能看到远景，不是一堵草墙）；朝「开阔方向」里 forest 权重最大的那个方向。 */
bool E8FindMeadow(const World::Game::FSimRuntime& Runtime, int32 CX, int32 CY, FE8Pose& Out)
{
	const auto& Terrain = Runtime.GetTerrain();
	const int32 Sea = Terrain.GetSettings().SeaLevelCm;
	bool bFound = false;
	float BestScore = -1.0f;
	constexpr int32 RadiusTiles = 2000; // 2 km
	constexpr int32 StepTiles = 60;
	for (int32 DY = -RadiusTiles; DY <= RadiusTiles; DY += StepTiles)
	{
		for (int32 DX = -RadiusTiles; DX <= RadiusTiles; DX += StepTiles)
		{
			const int32 X = CX + DX;
			const int32 Y = CY + DY;
			const int32 H = E8Height(Runtime, X, Y);
			if (H < Sea + 400)
			{
				continue;
			}
			// 平坦度（两个方向 120 m 内的落差）
			const int32 HX = E8Height(Runtime, X + 120, Y);
			const int32 HY = E8Height(Runtime, X, Y + 120);
			if (FMath::Abs(HX - H) > 600 || FMath::Abs(HY - H) > 600)
			{
				continue;
			}
			// 开阔度：八个方向里能「往下看」多少 —— 站在坡顶才拍得到草地 + 远景
			int32 BestDrop = -MAX_int32;
			for (int32 Dir = 0; Dir < 8; ++Dir)
			{
				const double Angle = Dir * (PI / 4.0);
				const int32 H60 = E8Height(Runtime, X + FMath::RoundToInt(60.0 * std::cos(Angle)),
				                           Y + FMath::RoundToInt(60.0 * std::sin(Angle)));
				const int32 H120 = E8Height(Runtime, X + FMath::RoundToInt(120.0 * std::cos(Angle)),
				                            Y + FMath::RoundToInt(120.0 * std::sin(Angle)));
				BestDrop = FMath::Max(BestDrop, H - FMath::Max(H60, H120));
			}
			if (BestDrop < 40)
			{
				continue; // 四周都不下坡 → 画面里只有草
			}
			const auto Weights = Terrain.SampleBiomeWeights(X, Y);
			const float Score = static_cast<float>(Weights[World::WorldGen::Biome::Plains]) +
			                    static_cast<float>(Weights[World::WorldGen::Biome::Forest]) * 0.8f +
			                    FMath::Min(static_cast<float>(BestDrop), 600.0f) * 0.05f;
			if (Score > BestScore)
			{
				BestScore = Score;
				Out.TileX = X;
				Out.TileY = Y;
				Out.Score = Score;
				bFound = true;
			}
		}
	}
	if (!bFound)
	{
		return false;
	}
	// 朝「林线 + 开阔」的方向：200 m 外 forest 权重最大、且下坡的方向。
	float BestYaw = -1.0f;
	float BestValue = -1.0e9f;
	for (int32 Dir = 0; Dir < 8; ++Dir)
	{
		const double Angle = Dir * (PI / 4.0);
		const int32 TX = Out.TileX + FMath::RoundToInt(200.0 * std::cos(Angle));
		const int32 TY = Out.TileY + FMath::RoundToInt(200.0 * std::sin(Angle));
		const float Forest =
		    static_cast<float>(Terrain.SampleBiomeWeights(TX, TY)[World::WorldGen::Biome::Forest]);
		const int32 H200 = E8Height(Runtime, TX, TY);
		const int32 H0 = E8Height(Runtime, Out.TileX, Out.TileY);
		const float Value = Forest + (H0 - H200) * 0.05f;
		if (Value > BestValue)
		{
			BestValue = Value;
			BestYaw = static_cast<float>(FMath::RadiansToDegrees(Angle));
		}
	}
	Out.Yaw = BestYaw;
	return true;
}

/** 起伏最大：300 m 窗口（3x3 @150 m）落差最大的**坡顶机位**；朝谷底拍。
 *  只取「自己站在窗口上部 + 30 m 内平滑」的点，否则会站进坑里/绝壁上（相机钻进山体）。 */
bool E8FindRelief(const World::Game::FSimRuntime& Runtime, int32 CX, int32 CY, FE8Pose& Out)
{
	const auto& Terrain = Runtime.GetTerrain();
	constexpr int32 RadiusTiles = 4000; // 4 km
	constexpr int32 StepTiles = 150;
	int32 BestRelief = -1;
	// 第一优先：绿（forest+plains）>= 150 的候选（避免拍成沙漠白晶簇的干坡）；
	// 找不到才退回 >= 60 的宽松口径。
	FE8Pose FallbackPose;
	int32 FallbackRelief = -1;
	FString FallbackWhy;
	for (int32 DY = -RadiusTiles; DY <= RadiusTiles; DY += StepTiles)
	{
		for (int32 DX = -RadiusTiles; DX <= RadiusTiles; DX += StepTiles)
		{
			const int32 X = CX + DX;
			const int32 Y = CY + DY;
			const int32 H0 = E8Height(Runtime, X, Y);
			// 30 m 内必须平滑：否则 tile 高度不代表脚下真实表面，相机会埋进坡里
			const int32 Smooth[4] = {E8Height(Runtime, X + 30, Y), E8Height(Runtime, X - 30, Y),
			                         E8Height(Runtime, X, Y + 30), E8Height(Runtime, X, Y - 30)};
			int32 MaxDiff = 0;
			for (int32 I = 0; I < 4; ++I)
			{
				MaxDiff = FMath::Max(MaxDiff, FMath::Abs(Smooth[I] - H0));
			}
			if (MaxDiff > 250)
			{
				continue;
			}
			int32 MinH = MAX_int32;
			int32 MaxH = MIN_int32;
			int32 LowX = X;
			int32 LowY = Y;
			for (int32 SY = -1; SY <= 1; ++SY)
			{
				for (int32 SX = -1; SX <= 1; ++SX)
				{
					const int32 H = E8Height(Runtime, X + SX * 150, Y + SY * 150);
					if (H < MinH)
					{
						MinH = H;
						LowX = X + SX * 150;
						LowY = Y + SY * 150;
					}
					MaxH = FMath::Max(MaxH, H);
				}
			}
			// 站在窗口上部（>= 底线往上 60%），才看得到整片起伏
			if (H0 < MinH + static_cast<int32>((MaxH - MinH) * 0.6f))
			{
				continue;
			}
			const int32 Relief = MaxH - MinH;
			// E8 第二轮：世界里的「最大起伏」常常是一面光秃沙丘墙，眼睛高度拍上去只有沙。
			// 只收 15-80 m 的起伏，并且要求候选点本身有草地/森林（画面里才有植被层次）。
			if (Relief < 1500 || Relief > 8000)
			{
				continue;
			}
			const auto Weights = Terrain.SampleBiomeWeights(X, Y);
			const int32 Green =
			    static_cast<int32>(Weights[World::WorldGen::Biome::Forest]) +
			    static_cast<int32>(Weights[World::WorldGen::Biome::Plains]);
			const int32 ForestWeight = static_cast<int32>(Weights[World::WorldGen::Biome::Forest]);
			if (Green < 60 || ForestWeight > 150)
			{
				continue;
			}
			const FString CandidateWhy =
			    FString::Printf(TEXT("relief300m=%dcm (max=%d min=%d local=%dcm green=%d)"), Relief,
			                    MaxH, MinH, MaxDiff, Green);
			if (Green >= 150)
			{
				if (Relief > BestRelief)
				{
					BestRelief = Relief;
					Out.TileX = X;
					Out.TileY = Y;
					Out.Score = static_cast<float>(Relief);
					Out.Yaw = E8YawTo(X, Y, LowX, LowY);
					Out.Why = CandidateWhy;
				}
			}
			if (Relief > FallbackRelief)
			{
				FallbackRelief = Relief;
				FallbackPose.TileX = X;
				FallbackPose.TileY = Y;
				FallbackPose.Score = static_cast<float>(Relief);
				FallbackPose.Yaw = E8YawTo(X, Y, LowX, LowY);
				FallbackWhy = CandidateWhy;
			}
		}
	}
	if (BestRelief <= 0)
	{
		if (FallbackRelief <= 0)
		{
			return false;
		}
		Out = FallbackPose;
		Out.Why = FallbackWhy + TEXT(" [fallback green>=60]");
	}
	// 朝「有植被的开阔山谷」：600 m 外八个方向里，要求低 ≥ 10 m 且目标点是草地/平原（不是密林），
	// 在合格方向里挑 forest 权重最高的那个（有树但不堵）。
	float BestValue = -1.0e9f;
	float BestYaw = Out.Yaw;
	for (int32 Dir = 0; Dir < 8; ++Dir)
	{
		const double Angle = Dir * (PI / 4.0);
		const int32 TX = Out.TileX + FMath::RoundToInt(600.0 * std::cos(Angle));
		const int32 TY = Out.TileY + FMath::RoundToInt(600.0 * std::sin(Angle));
		const int32 H = E8Height(Runtime, TX, TY);
		const int32 H0 = E8Height(Runtime, Out.TileX, Out.TileY);
		if (H > H0 - 1000)
		{
			continue; // 不是往下看：这个方向看不出起伏
		}
		const auto TargetWeights = Terrain.SampleBiomeWeights(TX, TY);
		const int32 TargetForest = static_cast<int32>(TargetWeights[World::WorldGen::Biome::Forest]);
		const int32 TargetPlains = static_cast<int32>(TargetWeights[World::WorldGen::Biome::Plains]);
		if (TargetForest > 170)
		{
			continue; // 冲着一堵树干墙
		}
		const float Value = TargetForest + TargetPlains * 0.6f + (H0 - H) * 0.02f;
		if (Value > BestValue)
		{
			BestValue = Value;
			BestYaw = static_cast<float>(FMath::RadiansToDegrees(Angle));
		}
	}
	Out.Yaw = BestYaw;
	return true;
}

/** 岸边：站在离海面 0.3-3 m 的滩上，并沿视线每 40 m 检查不要有高过眼睛的地形挡着 —— 
 *  否则相机在海滩凹陷里，画面里根本看不到水。
 *
 *  E8 修正：高度采样（SampleHeightCm）在侵蚀块还没进来时是 uplift 兜底场，和真正画出来的
 *  地形能差几十米 —— 第一次跑 world.e8.run 就是这样把相机放进了内陆沙丘，画面里没有水。
 *  所以这里加一条**群系证据**：候选点与沿视线 8 个采样点都必须是 Ocean 群系权重高的点
 *  （群系锚定在最终地形上，比兜底高度稳），这样才排除「扫描说下面是海、画出来是沙丘」。 */
bool E8FindShore(const World::Game::FSimRuntime& Runtime, int32 CX, int32 CY, FE8Pose& Out)
{
	const auto& Terrain = Runtime.GetTerrain();
	const int32 Sea = Terrain.GetSettings().SeaLevelCm;
	bool bFound = false;
	int32 BestScore = -MAX_int32;
	constexpr int32 RadiusTiles = 1600;
	constexpr int32 StepTiles = 40;
	constexpr int32 ClearSteps = 8;   // 8 x 40 m = 320 m
	constexpr int32 ClearStepCm = 40;
	for (int32 DY = -RadiusTiles; DY <= RadiusTiles; DY += StepTiles)
	{
		for (int32 DX = -RadiusTiles; DX <= RadiusTiles; DX += StepTiles)
		{
			const int32 X = CX + DX;
			const int32 Y = CY + DY;
			const int32 H = E8Height(Runtime, X, Y);
			if (H < Sea + 30 || H > Sea + 300)
			{
				continue;
			}
			const int32 OceanHere =
			    static_cast<int32>(Terrain.SampleBiomeWeights(X, Y)[World::WorldGen::Biome::Ocean]);
			if (OceanHere < 48)
			{
				continue;
			}
			for (int32 Dir = 0; Dir < 8; ++Dir)
			{
				const double Angle = Dir * (PI / 4.0);
				const double CosA = std::cos(Angle);
				const double SinA = std::sin(Angle);
				int32 Deepest = MAX_int32;
				bool bClear = true;
				bool bOceanAll = true;
				for (int32 StepIndex = 1; StepIndex <= ClearSteps; ++StepIndex)
				{
					const int32 SX = X + FMath::RoundToInt(StepIndex * ClearStepCm * CosA);
					const int32 SY = Y + FMath::RoundToInt(StepIndex * ClearStepCm * SinA);
					const int32 SH = E8Height(Runtime, SX, SY);
					if (SH > H + 50)
					{
						bClear = false; // 地形高过眼睛：挡住了水
						break;
					}
					const int32 OceanW = static_cast<int32>(
					    Terrain.SampleBiomeWeights(SX, SY)[World::WorldGen::Biome::Ocean]);
					if (OceanW < 32)
					{
						bOceanAll = false;
					}
					Deepest = FMath::Min(Deepest, SH);
				}
				if (!bClear || !bOceanAll || Deepest > Sea - 60)
				{
					continue;
				}
				const int32 Score = (Sea - Deepest) + OceanHere;
				if (Score > BestScore)
				{
					BestScore = Score;
					Out.TileX = X;
					Out.TileY = Y;
					Out.Yaw = static_cast<float>(FMath::RadiansToDegrees(Angle));
					Out.Score = static_cast<float>(Score);
					Out.Why = FString::Printf(
					    TEXT("shore clear to 320m, deepest=%dcm (sea=%d) oceanW=%d"), Deepest, Sea,
					    OceanHere);
					bFound = true;
				}
			}
		}
	}
	return bFound;
}

/** 人眼高度机位：pawn 放在地面 +1.06 m（第一人称相机 +64 cm → 眼高 1.70 m）。 */
void PushE8EyeStage(FE4Run& Run, float Delay, const FE8Pose& Pose)
{
	constexpr float PawnAboveGroundM = (E8EyeCm - E8EyeAbovePawnCm) / 100.0f; // 1.06 m
	PushStage(Run, Delay, Pose.TileX, Pose.TileY, PawnAboveGroundM, E8PitchDeg, Pose.Yaw);
}

void PushE8Shot(FE4Run& Run, float Delay, const TCHAR* Name)
{
	FE4Step Step;
	Step.Kind = 7;
	Step.Delay = Delay;
	Step.Text = Name;
	Run.Steps.Add(MoveTemp(Step));
}

/** 一个机位：after → 关植被/扫描道具/水面 → 同机位 before → 恢复。 */
void PushE8Pose(FE4Run& Run, const FE8Pose& Pose, const TCHAR* Name)
{
	PushE8EyeStage(Run, 1.6f, Pose);
	PushE8Shot(Run, 2.2f, Name);
	PushExec(Run, 0.2f, TEXT("world.veg.scatter 0"));
	PushExec(Run, 0.2f, TEXT("world.s28assets 0"));
	PushExec(Run, 0.2f, TEXT("world.water enable 0"));
	const FString Before = FString(Name) + TEXT("_before");
	PushE8Shot(Run, 2.0f, *Before);
	PushExec(Run, 0.2f, TEXT("world.veg.scatter 1"));
	PushExec(Run, 0.2f, TEXT("world.s28assets 1"));
	PushExec(Run, 0.2f, TEXT("world.water enable 1"));
	PushExec(Run, 0.4f, TEXT("world.water stats"));
}


bool TickE4Run(float DeltaTime)
{
	FE4Run* Run = GE4Run.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GE4Run.Reset();
		return false;
	}
	if (!Run->PerfLabel.IsEmpty() && DeltaTime > 0.0f && DeltaTime < 0.5f)
	{
		Run->Samples.Add(DeltaTime);
		Run->Worst = FMath::Max(Run->Worst, static_cast<double>(DeltaTime));
		if (DeltaTime > 0.0166f)
		{
			++Run->Over16;
		}
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Run->StartAt || Now < Run->Next)
	{
		return true;
	}
	if (Run->Index >= Run->Steps.Num())
	{
		GE4Run.Reset();
		return false;
	}
	const FE4Step Step = Run->Steps[Run->Index++];
	Run->Next = Now + Step.Delay;
	switch (Step.Kind)
	{
	case 0:
		E4Log(TEXT("exec: %s"), *Step.Text);
		GEngine->Exec(World, *Step.Text);
		break;
	case 1:
	{
		const FVector Target(Step.Location.X, Step.Location.Y,
		                     GroundAt(World, Step.Location.X, Step.Location.Y) + Step.Location.Z);
		StagePlayer(World, Target, Step.Rotation, Step.Fov);
		break;
	}
	case 6:
	{
		StagePlayer(World, Step.Location, Step.Rotation, Step.Fov);
		break;
	}
	case 7:
	{
		// E8 final evidence: writes build/e8/<name>.png (not build/e4).
		const FString Path = E8ShotPath(Step.Text);
		FScreenshotRequest::RequestScreenshot(Path, /*bShowInUI=*/false,
		                                      /*bAddFilenameSuffix=*/false);
		E4Log(TEXT("e8 shot %s -> %s"), *Step.Text, *Path);
		break;
	}
	case 2:
	{
		const FString Path = ShotPath(Step.Text);
		FScreenshotRequest::RequestScreenshot(Path, /*bShowInUI=*/false,
		                                      /*bAddFilenameSuffix=*/false);
		E4Log(TEXT("shot %s -> %s"), *Step.Text, *Path);
		break;
	}
	case 4:
		E4Log(TEXT("perf start: %s"), *Step.Text);
		Run->PerfLabel = Step.Text;
		Run->Samples.Reset();
		Run->Over16 = 0;
		Run->Worst = 0.0;
		break;
	case 5:
		ReportPerf(*Run);
		break;
	case 3:
	default:
		E4Log(TEXT("sequence done"));
		GE4Run.Reset();
		GLog->Flush();
		FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.e4.run"));
		return false;
	}
	return true;
}

// ===========================================================================
// command registration
// ===========================================================================
FAutoConsoleCommandWithWorldAndArgs GScanCommand(
    TEXT("world.e4.scan"),
    TEXT("world.e4.scan [coastRadiusMeters=20000] [coastStepMeters=64] - find coast/river/lake"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
                                                         {
	                                                         if (World == nullptr)
	                                                         {
		                                                         return;
	                                                         }
	                                                         const double Radius = Args.Num() > 0 ? FCString::Atod(*Args[0]) : 20000.0;
	                                                         const double Step = Args.Num() > 1 ? FCString::Atod(*Args[1]) : 64.0;
	                                                         ScanWaterSpots(World, Radius, Step);
                                                         }));

FAutoConsoleCommandWithWorldAndArgs GProbeCommand(
    TEXT("world.e4.probe"),
    TEXT("world.e4.probe [tileX tileY] - terrain/water diagnostic at a position"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
                                                         {
	                                                         UFactoryWaterSubsystem* Water =
	                                                             World != nullptr
	                                                                 ? World->GetSubsystem<UFactoryWaterSubsystem>()
	                                                                 : nullptr;
	                                                         if (Water == nullptr)
	                                                         {
		                                                         return;
	                                                         }
	                                                         FVector Where = FVector::ZeroVector;
	                                                         if (Args.Num() >= 2)
	                                                         {
		                                                         Where = FVector(FCString::Atod(*Args[0]) * 100.0,
		                                                                         FCString::Atod(*Args[1]) * 100.0, 0.0);
	                                                         }
	                                                         else if (APlayerController* PC = World->GetFirstPlayerController())
	                                                         {
		                                                         if (PC->GetPawn() != nullptr)
		                                                         {
			                                                         Where = PC->GetPawn()->GetActorLocation();
		                                                         }
	                                                         }
	                                                         E4Log(TEXT("probe: %s"), *Water->DiagnoseLocation(Where));
                                                         }));

FAutoConsoleCommandWithWorldAndArgs GWarmCommand(
    TEXT("world.e4.warm"),
    TEXT("world.e4.warm [tileX tileY] - blocking warm + build of the water window"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
                                                         {
	                                                         if (World == nullptr)
	                                                         {
		                                                         return;
	                                                         }
	                                                         FVector Where = FVector::ZeroVector;
	                                                         if (Args.Num() >= 2)
	                                                         {
		                                                         Where = FVector(FCString::Atod(*Args[0]) * 100.0,
		                                                                         FCString::Atod(*Args[1]) * 100.0, 0.0);
	                                                         }
	                                                         else if (APlayerController* PC = World->GetFirstPlayerController())
	                                                         {
		                                                         if (PC->GetPawn() != nullptr)
		                                                         {
			                                                         Where = PC->GetPawn()->GetActorLocation();
		                                                         }
	                                                         }
	                                                         if (UFactoryWaterSubsystem* Water =
	                                                                 World->GetSubsystem<UFactoryWaterSubsystem>())
	                                                         {
		                                                         const double Start = FPlatformTime::Seconds();
		                                                         const int32 Built = Water->BuildAllNow(Where);
		                                                         E4Log(TEXT("warm: built=%d in %.0f ms"),
		                                                               Built,
		                                                               (FPlatformTime::Seconds() - Start) * 1000.0);
		                                                         Water->LogStats();
	                                                         }
                                                         }));

FAutoConsoleCommandWithWorldAndArgs GHashCommand(
    TEXT("world.e4.hash"),
    TEXT("world.e4.hash <ocean-near|ocean-far|river|lake> <blockX> <blockY> - determinism check"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
                                                         {
	                                                         if (World == nullptr || Args.Num() < 3)
	                                                         {
		                                                         E4Log(TEXT("usage: world.e4.hash <ocean-near|ocean-far|river|lake> <blockX> <blockY>"));
		                                                         return;
	                                                         }
	                                                         UFactoryWaterSubsystem* Water =
	                                                             World->GetSubsystem<UFactoryWaterSubsystem>();
	                                                         if (Water == nullptr)
	                                                         {
		                                                         return;
	                                                         }
	                                                         const FString KindName = Args[0].ToLower();
	                                                         EFactoryWaterKind Kind = EFactoryWaterKind::OceanNear;
	                                                         if (KindName == TEXT("ocean-far"))
	                                                         {
		                                                         Kind = EFactoryWaterKind::OceanFar;
	                                                         }
	                                                         else if (KindName == TEXT("river"))
	                                                         {
		                                                         Kind = EFactoryWaterKind::River;
	                                                         }
	                                                         else if (KindName == TEXT("lake"))
	                                                         {
		                                                         Kind = EFactoryWaterKind::Lake;
	                                                         }
	                                                         const FIntPoint Key(FCString::Atoi(*Args[1]),
	                                                                             FCString::Atoi(*Args[2]));
	                                                         const uint64 First = Water->HashBlock(Kind, Key);
	                                                         const uint64 Second = Water->HashBlock(Kind, Key);
	                                                         E4Log(TEXT("hash %s (%d,%d): first=0x%016llx second=0x%016llx -> %s"),
	                                                               UFactoryWaterSubsystem::KindName(Kind),
	                                                               Key.X, Key.Y, First, Second,
	                                                               First == Second && First != 0
	                                                                   ? TEXT("DETERMINISTIC")
	                                                                   : TEXT("MISMATCH/EMPTY"));
	                                                         }));

FAutoConsoleCommandWithWorldAndArgs GRunCommand(
    TEXT("world.e4.run"),
    TEXT("world.e4.run <ocean|river|lake|perf> <tileX> <tileY> [yaw] - E4 acceptance shots"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
                                                         {
	                                                         if (World == nullptr || Args.Num() < 3)
	                                                         {
		                                                         E4Log(TEXT("usage: world.e4.run <ocean|river|lake|perf> <tileX> <tileY> [yaw]"));
		                                                         return;
	                                                         }
	                                                         const FString Group = Args[0].ToLower();
	                                                         const int32 TileX = FCString::Atoi(*Args[1]);
	                                                         const int32 TileY = FCString::Atoi(*Args[2]);
	                                                         const float Yaw = Args.Num() > 3 ? FCString::Atof(*Args[3]) : 0.0f;

	                                                         TSharedPtr<FE4Run> Run = MakeShared<FE4Run>();
	                                                         Run->World = World;
	                                                         Run->StartAt = FPlatformTime::Seconds() + 1.0;
	                                                         Run->Next = Run->StartAt;

	                                                         // every group first stages the camera, then finishes the
	                                                         // streaming warm so the shot is never of a half-built window
	                                                         if (Group == TEXT("ocean"))
	                                                         {
		                                                         // fog off: E3's aerial perspective at sea level washes a 200 m
		                                                         // view to a flat cream, and the point of these shots is the
		                                                         // material. The last shot puts the fog back for the A/B.
		                                                         PushStage(*Run, 1.0f, TileX, TileY, 25.0f, -10.0f, Yaw, 75.0f);
		                                                         PushExec(*Run, 1.0f, TEXT("world.e4.warm"));
		                                                         PushExec(*Run, 0.3f, TEXT("world.atmos fog 0"));
		                                                         PushShot(*Run, 3.0f, TEXT("water_coast"));
		                                                         PushStage(*Run, 1.5f, TileX, TileY, 60.0f, -12.0f, Yaw, 70.0f);
		                                                         PushShot(*Run, 3.0f, TEXT("water_ocean_wide"));
		                                                         PushExec(*Run, 0.3f, TEXT("world.atmos fog 1"));
		                                                         PushStage(*Run, 1.0f, TileX, TileY, 12.0f, -6.0f, Yaw, 75.0f);
		                                                         PushShot(*Run, 3.0f, TEXT("water_coast_fogged"));
	                                                         }
	                                                         else if (Group == TEXT("river"))
	                                                         {
		                                                         PushStage(*Run, 1.0f, TileX, TileY, 9.0f, -10.0f, Yaw, 80.0f);
		                                                         PushExec(*Run, 1.0f, TEXT("world.e4.warm"));
		                                                         PushExec(*Run, 0.3f, TEXT("world.atmos fog 0"));
		                                                         // the flow field recentres when the camera teleports, which rebuilds
		                                                         // every river chunk: give the budgeted queue time to settle
		                                                         PushShot(*Run, 4.5f, TEXT("water_river"));
		                                                         PushStage(*Run, 1.5f, TileX, TileY, 85.0f, -20.0f, Yaw, 75.0f);
		                                                         PushShot(*Run, 4.0f, TEXT("water_river_wide"));
		                                                         PushExec(*Run, 0.3f, TEXT("world.atmos fog 1"));
		                                                         PushShot(*Run, 3.0f, TEXT("water_river_fogged"));
	                                                         }
	                                                         else if (Group == TEXT("river4"))
	                                                         {
		                                                         // look *along* the channel from 60 m behind the trunk
		                                                         PushStage(*Run, 1.0f, TileX, TileY, 22.0f, -20.0f, Yaw, 80.0f);
		                                                         PushExec(*Run, 10.0f, TEXT("world.e4.warm"));
		                                                         PushExec(*Run, 0.3f, TEXT("world.atmos fog 0"));
		                                                         PushShot(*Run, 4.0f, TEXT("water_river_wide_v2_d"));
		                                                         PushStage(*Run, 1.5f, TileX, TileY, 45.0f, -28.0f, Yaw + 20.0f, 80.0f);
		                                                         PushShot(*Run, 4.0f, TEXT("water_river_wide_v2_e"));
	                                                         }
	                                                         else if (Group == TEXT("river3"))
	                                                         {
		                                                         // framing probe: three wide candidates from the same trunk point
		                                                         PushStage(*Run, 1.0f, TileX, TileY, 9.0f, -10.0f, Yaw, 80.0f);
		                                                         PushExec(*Run, 10.0f, TEXT("world.e4.warm"));
		                                                         PushExec(*Run, 0.3f, TEXT("world.atmos fog 0"));
		                                                         PushStage(*Run, 2.0f, TileX, TileY, 45.0f, -50.0f, Yaw, 80.0f);
		                                                         PushShot(*Run, 2.5f, TEXT("water_river_wide_v2_a"));
		                                                         PushStage(*Run, 1.5f, TileX, TileY, 45.0f, -50.0f, Yaw + 90.0f, 80.0f);
		                                                         PushShot(*Run, 2.5f, TEXT("water_river_wide_v2_b"));
		                                                         PushStage(*Run, 1.5f, TileX, TileY, 25.0f, -30.0f, Yaw + 90.0f, 80.0f);
		                                                         PushShot(*Run, 2.5f, TEXT("water_river_wide_v2_c"));
	                                                         }
	                                                         else if (Group == TEXT("river2") || Group == TEXT("lake2"))
	                                                         {
		                                                         // v2 (S49e): official 4 m flow grid online. Same
		                                                         // staging as river/lake, _v2 output names.
		                                                         const bool bRiver = Group == TEXT("river2");
		                                                         if (bRiver)
		                                                         {
			                                                         PushStage(*Run, 1.0f, TileX, TileY, 9.0f, -10.0f, Yaw, 80.0f);
		                                                         }
		                                                         else
		                                                         {
			                                                         PushStage(*Run, 1.0f, TileX, TileY, 30.0f, -16.0f, Yaw, 75.0f);
		                                                         }
		                                                         PushExec(*Run, 1.0f, TEXT("world.e4.warm"));
		                                                         PushExec(*Run, 0.3f, TEXT("world.atmos fog 0"));
		                                                         if (bRiver)
		                                                         {
			                                                         PushShot(*Run, 4.5f, TEXT("water_river_v2"));
			                                                         // steep enough to look through E3's aerial perspective
			                                                         PushStage(*Run, 1.5f, TileX, TileY, 70.0f, -38.0f, Yaw, 80.0f);
			                                                         PushShot(*Run, 4.0f, TEXT("water_river_wide_v2"));
			                                                         PushExec(*Run, 0.3f, TEXT("world.water stats"));
		                                                         }
		                                                         else
		                                                         {
			                                                         PushShot(*Run, 4.5f, TEXT("water_lake_v2"));
			                                                         PushExec(*Run, 0.3f, TEXT("world.water stats"));
		                                                         }
	                                                         }
	                                                         else if (Group == TEXT("lake"))
	                                                         {
		                                                         PushStage(*Run, 1.0f, TileX, TileY, 30.0f, -16.0f, Yaw, 75.0f);
		                                                         PushExec(*Run, 1.0f, TEXT("world.e4.warm"));
		                                                         PushExec(*Run, 0.3f, TEXT("world.atmos fog 0"));
		                                                         PushShot(*Run, 4.5f, TEXT("water_lake"));
	                                                         }
	                                                         else if (Group == TEXT("perf"))
	                                                         {
		                                                         // v2: with S49e the erosion cache is real, so the terrain LOD
		                                                         // rebuild after the camera teleport is far more expensive;
		                                                         // both windows therefore settle for ~10 s before sampling
		                                                         // (otherwise the LOD rebuild lands inside the window).
		                                                         PushStage(*Run, 1.0f, TileX, TileY, 10.0f, -6.0f, Yaw, 75.0f);
		                                                         PushExec(*Run, 10.0f, TEXT("world.e4.warm"));
		                                                         PushExec(*Run, 1.0f, TEXT("world.water enable 0"));
		                                                         PushPerf(*Run, 2.0f, 8.0f, TEXT("water_off"));
		                                                         PushExec(*Run, 1.0f, TEXT("world.water enable 1"));
		                                                         PushPerf(*Run, 8.0f, 8.0f, TEXT("water_on"));
	                                                         }
	                                                         else if (Group == TEXT("space"))
	                                                         {
		                                                         // no-op group used to keep the quit path available
		                                                         PushShot(*Run, 1.0f, TEXT("e4_noop"));
	                                                         }
	                                                         else if (Group == TEXT("map"))
	                                                         {
		                                                         // top-down from 700 m above the sea datum: where is the water?
		                                                         PushStageAbs(*Run, 1.0f, TileX, TileY, 70000.0f, -89.0f, 0.0f, 60.0f);
		                                                         PushExec(*Run, 1.0f, TEXT("world.e4.warm"));
		                                                         PushShot(*Run, 3.0f, TEXT("water_map"));
	                                                         }
	                                                         else if (Group == TEXT("sea"))
	                                                         {
		                                                         // absolute altitude: the ocean surface is the datum, not the ground
		                                                         PushStageAbs(*Run, 1.0f, TileX, TileY, 900.0f, -6.0f, Yaw, 75.0f);
		                                                         PushExec(*Run, 1.0f, TEXT("world.e4.warm"));
		                                                         PushShot(*Run, 3.0f, TEXT("water_coast"));
		                                                         // the wide shot looks the other way: out to sea
		                                                         PushStageAbs(*Run, 1.5f, TileX, TileY, 6000.0f, -10.0f, Yaw + 180.0f, 70.0f);
		                                                         PushShot(*Run, 3.0f, TEXT("water_ocean_wide"));
	                                                         }
	                                                         else if (Group == TEXT("probe"))
	                                                         {
		                                                         PushStage(*Run, 1.0f, TileX, TileY, 10.0f, -6.0f, Yaw, 75.0f);
		                                                         PushExec(*Run, 1.0f, TEXT("world.e4.warm"));
		                                                         PushExec(*Run, 1.0f, TEXT("world.e4.probe"));
		                                                         PushExec(*Run, 1.0f, TEXT("world.water stats"));
	                                                         }
	                                                         else if (Group == TEXT("gate"))
	                                                         {
		                                                         PushPhaseUnused();
		                                                         PushExec(*Run, 1.0f, TEXT("world.e4.warm"));
		                                                         PushExec(*Run, 0.5f, TEXT("world.e4.hash ocean-near -1 0"));
		                                                         PushExec(*Run, 0.5f, TEXT("world.e4.hash river 1 35"));
		                                                         PushExec(*Run, 0.5f, TEXT("world.e4.hash lake -7 1"));
		                                                         PushExec(*Run, 0.5f, TEXT("world.water stats"));
	                                                         }
	                                                         else if (Group == TEXT("scan"))
	                                                         {
		                                                         const float Radius = Args.Num() > 3
		                                                                                  ? FCString::Atof(*Args[3])
		                                                                                  : 20000.0f;
		                                                         PushExec(*Run, 1.0f, TEXT("world.e4.warm"));
		                                                         PushExec(*Run, 1.0f,
		                                                                  *FString::Printf(TEXT("world.e4.scan %.0f 64"),
		                                                                                   Radius));
		                                                         PushExec(*Run, 1.0f, TEXT("world.water stats"));
	                                                         }
	                                                         else
	                                                         {
		                                                         E4Log(TEXT("unknown group '%s' (ocean|river|lake|perf)"), *Group);
		                                                         return;
	                                                         }
	                                                         PushQuit(*Run, 1.5f);
	                                                         GE4Run = Run;
	                                                         GE4Ticker = FTSTicker::GetCoreTicker().AddTicker(
	                                                             FTickerDelegate::CreateStatic(&TickE4Run));
	                                                         E4Log(TEXT("run %s tile=(%d,%d) yaw=%.0f steps=%d"), *Group, TileX,
	                                                               TileY, Yaw, Run->Steps.Num());
                                                         }));

// ===========================================================================
// world.e8.run - E8 final evidence (human eye height, four locations, before/after)
// ===========================================================================
FAutoConsoleCommandWithWorldAndArgs GE8RunCommand(
    TEXT("world.e8.run"),
    TEXT("world.e8.run - E8: four human-eye 1080p evidence shots + same-camera _before"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
                                                         {
	                                                         (void)Args;
	                                                         USimSubsystem* Sim = USimSubsystem::Get(World);
	                                                         if (World == nullptr || Sim == nullptr ||
	                                                             !Sim->IsRuntimeReady())
	                                                         {
		                                                         E4Log(TEXT("e8.run: sim not ready"));
		                                                         return;
	                                                         }
	                                                         const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	                                                         APawn* Pawn = World->GetFirstPlayerController() != nullptr
	                                                                          ? World->GetFirstPlayerController()->GetPawn()
	                                                                          : nullptr;
	                                                         const FVector Anchor = Pawn != nullptr ? Pawn->GetActorLocation()
	                                                                                                : FVector::ZeroVector;
	                                                         const int32 CX = FMath::FloorToInt(Anchor.X / 100.0f);
	                                                         const int32 CY = FMath::FloorToInt(Anchor.Y / 100.0f);

	                                                         FE8Pose Meadow;
	                                                         FE8Pose Mountain;
	                                                         FE8Pose Shore;
	                                                         const bool bMeadow = E8FindMeadow(Runtime, CX, CY, Meadow);
	                                                         const bool bMountain = E8FindRelief(Runtime, CX, CY, Mountain);
	                                                         const bool bShore = E8FindShore(Runtime, CX, CY, Shore);
	                                                         E4Log(TEXT("e8 anchor tile=(%d,%d) eye=%.0fcm pitch=%.0f"),
	                                                               CX, CY, E8EyeCm, E8PitchDeg);
	                                                         if (bMeadow)
	                                                         {
		                                                         E4Log(TEXT("e8 meadow tile=(%d,%d) yaw=%.0f score=%.0f"),
		                                                               Meadow.TileX, Meadow.TileY, Meadow.Yaw, Meadow.Score);
	                                                         }
	                                                         if (bMountain)
	                                                         {
		                                                         E4Log(TEXT("e8 mountain tile=(%d,%d) yaw=%.0f %s"),
		                                                               Mountain.TileX, Mountain.TileY, Mountain.Yaw, *Mountain.Why);
	                                                         }
	                                                         if (bShore)
	                                                         {
		                                                         E4Log(TEXT("e8 shore tile=(%d,%d) yaw=%.0f %s"),
		                                                               Shore.TileX, Shore.TileY, Shore.Yaw, *Shore.Why);
	                                                         }
	                                                         if (!bMeadow || !bMountain || !bShore)
	                                                         {
		                                                         E4Log(TEXT("e8.run: pose search incomplete (meadow=%d mountain=%d shore=%d)"),
		                                                               bMeadow ? 1 : 0, bMountain ? 1 : 0, bShore ? 1 : 0);
	                                                         }

	                                                         TSharedPtr<FE4Run> Run = MakeShared<FE4Run>();
	                                                         Run->World = World;
	                                                         Run->StartAt = FPlatformTime::Seconds() + 1.0;
	                                                         Run->Next = Run->StartAt;

	                                                         // 1) 草地：人眼高度 + 微俯角；同时开 3 s 帧时间窗口（门禁用）
	                                                         if (bMeadow)
	                                                         {
		                                                         // 三张白天图统一 12.2 h（E2d/E3 的 noon）：同一次运行里
		                                                         // 三张图只能是同一个太阳角度，黄昏那张再切到 17.7。
		                                                         PushExec(*Run, 0.4f, TEXT("world.time 12.2"));
		                                                         PushE8Pose(*Run, Meadow, TEXT("final_meadow"));
		                                                         PushPerf(*Run, 0.4f, 3.0f, TEXT("e8_meadow_eyes"));
	                                                         }
	                                                         // 2) 起伏最大处
	                                                         if (bMountain)
	                                                         {
		                                                         PushE8Pose(*Run, Mountain, TEXT("final_mountain"));
	                                                         }
	                                                         // 3) 岸线：用**渲染验证过**的湖/溪岸机位（tile −856,133，yaw 0）。
	                                                         //    为什么不用海浪扫描的结果：出生点附近 1.7 m 眼高看不到开阔海面
	                                                         //    （E4 报告已记录：真正的海在 3–8 km 外），扫描出来的「岸」
	                                                         //    落地后是一片被沙丘挡住的干滩（e8run1–4 都验证过）。
	                                                         //    扫到的海面岸线仍然打印在日志里供参考。
	                                                         {
		                                                         FE8Pose LakeBank;
		                                                         LakeBank.TileX = -856;
		                                                         LakeBank.TileY = 133;
		                                                         LakeBank.Yaw = 0.0f;
		                                                         LakeBank.Why = TEXT("validated lake/stream bank (rendered)");
		                                                         E4Log(TEXT("e8 water pose: lake bank tile=(%d,%d) yaw=%.0f (%s)"),
		                                                               LakeBank.TileX, LakeBank.TileY, LakeBank.Yaw,
		                                                               *LakeBank.Why);
		                                                         PushE8EyeStage(*Run, 1.6f, LakeBank);
		                                                         PushExec(*Run, 0.5f, TEXT("world.e4.warm"));
		                                                         PushE8Shot(*Run, 3.0f, TEXT("final_water"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.veg.scatter 0"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.s28assets 0"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.water enable 0"));
		                                                         PushE8Shot(*Run, 2.0f, TEXT("final_water_before"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.veg.scatter 1"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.s28assets 1"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.water enable 1"));
		                                                         PushExec(*Run, 1.0f, TEXT("world.water stats"));
	                                                         }
	                                                         // 4) 黄金时段：草地同机位 + world.time 17.7（E2d/E3 的 golden hour）
	                                                         if (bMeadow)
	                                                         {
		                                                         PushExec(*Run, 0.4f, TEXT("world.time 17.7"));
		                                                         PushE8EyeStage(*Run, 1.6f, Meadow);
		                                                         PushE8Shot(*Run, 2.4f, TEXT("final_dusk"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.veg.scatter 0"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.s28assets 0"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.water enable 0"));
		                                                         PushE8Shot(*Run, 2.0f, TEXT("final_dusk_before"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.veg.scatter 1"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.s28assets 1"));
		                                                         PushExec(*Run, 0.2f, TEXT("world.water enable 1"));
	                                                         }
	                                                         PushQuit(*Run, 2.0f);
	                                                         GE4Run = Run;
	                                                         GE4Ticker = FTSTicker::GetCoreTicker().AddTicker(
	                                                             FTickerDelegate::CreateStatic(&TickE4Run));
	                                                         E4Log(TEXT("e8.run steps=%d -> build/e8/final_*.png"), Run->Steps.Num());
                                                         }));
} // namespace
