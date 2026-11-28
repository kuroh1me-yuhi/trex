// world - E2a: temporary environment showcase + screenshot evidence.
//
// world.env.e2ashots [AutoQuit=1]   spawn a throwaway test set next to the player, take
//                                   cards_t0 / cards_t1 one second apart (proves the WPO wind
//                                   is actually animating), then a close-up of the terrain
//                                   patch's 3-layer blend, then optionally quit.
// world.env.e2ashowcase             spawn the same set and leave it in the world (no shots).
// world.env.e2astats                log what the set contains + the MPC wind state.
// world.env.e2aclear                destroy the spawned set again.
//
// Everything here is runtime-only: no asset is created or modified, nothing is saved into
// the level. The terrain patch is a transient UProceduralMeshComponent whose vertex colours
// follow the shipping terrain contract (R = plains grass, G = sand, B = forest, rock =
// implicit 1-(R+G+B)) so MI_GroundTerrain_E2a can be judged on real weights.
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/Paths.h"
#include "PixelFormat.h"
#include "ProceduralMeshComponent.h"
#include "UnrealClient.h"

#include "FactoryWindSubsystem.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldEnvSetup, Display, All);

namespace
{

const TCHAR* const E2aShotDir = TEXT("build/e2a");
const TCHAR* const E2aMiRoot = TEXT("/Game/Environment/Materials/Instances/");

// (material instance name, card world width cm, card world height cm) - BAKED_CARDS.md
struct FCardSpec
{
	const TCHAR* Material;
	float WidthCm;
	float HeightCm;
	int32 Count;
};

const FCardSpec GCards[] = {
    {TEXT("MI_baked_grass_gm01_tall"), 16.6f, 33.2f, 5},
    {TEXT("MI_baked_grass_gm01_mid"), 23.0f, 22.0f, 4},
    {TEXT("MI_baked_grass_gm02_e"), 45.0f, 42.0f, 3},
    {TEXT("MI_baked_fern_02_b"), 102.0f, 44.0f, 3},
    {TEXT("MI_baked_celandine_01_c"), 26.0f, 18.0f, 3},
    {TEXT("MI_baked_shrub_01_a"), 46.0f, 43.0f, 2},
};

const TCHAR* const GVegMeshes[] = {
    TEXT("/Game/Environment/Vegetation/shrub_03/shrub_03_4k/StaticMeshes/shrub_03_a.shrub_03_a"),
    TEXT("/Game/Environment/Vegetation/shrub_03/shrub_03_4k/StaticMeshes/shrub_03_b.shrub_03_b"),
    TEXT("/Game/Environment/Vegetation/shrub_04/shrub_04_4k/StaticMeshes/shrub_04_4k.shrub_04_4k"),
    TEXT("/Game/Environment/Vegetation/tree_stump_01/tree_stump_01_4k/StaticMeshes/tree_stump_01_4k.tree_stump_01_4k"),
};

const TCHAR* const GRockMeshes[] = {
    TEXT("/Game/Realistic/Env/S29/namaqualand_boulder_02/namaqualand_boulder_02_4k/StaticMeshes/namaqualand_boulder_02.namaqualand_boulder_02"),
    TEXT("/Game/Realistic/Env/S29/namaqualand_boulder_03/namaqualand_boulder_03_4k/StaticMeshes/namaqualand_boulder_03.namaqualand_boulder_03"),
    TEXT("/Game/Realistic/Env/S28/boulder_01/boulder_01.boulder_01"),
    TEXT("/Game/Realistic/Env/S28/rock_moss_set_01/rock_moss_set_01_2k/StaticMeshes/rock_moss_set_01_rock01.rock_moss_set_01_rock01"),
};

/** Everything world.env.e2ashots/e2aclear created, so it can all be destroyed again. */
struct FEnvironmentShowcase
{
	TArray<TWeakObjectPtr<AActor>> Actors;
	TWeakObjectPtr<ACameraActor> Camera;
	TWeakObjectPtr<AActor> TerrainPatch;
	FVector Center = FVector::ZeroVector;
	FVector TerrainCenter = FVector::ZeroVector;
	int32 Cards = 0;
	int32 Meshes = 0;
	int32 Rocks = 0;
	FString TerrainMaterial;
	bool bBuilt = false;
};

TSharedPtr<FEnvironmentShowcase> GShowcase;
FTSTicker::FDelegateHandle GShotTicker;

UMaterialInstanceConstant* LoadMi(const FString& Name)
{
	const FString Path = FString(E2aMiRoot) + Name + TEXT(".") + Name;
	UMaterialInstanceConstant* Mi = LoadObject<UMaterialInstanceConstant>(nullptr, *Path);
	if (Mi == nullptr)
	{
		UE_LOG(LogWorldEnvSetup, Warning, TEXT("[E2aENV] material instance missing: %s"), *Path);
	}
	return Mi;
}

UStaticMesh* LoadMesh(const TCHAR* Path)
{
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, Path);
	if (Mesh == nullptr)
	{
		UE_LOG(LogWorldEnvSetup, Warning, TEXT("[E2aENV] mesh missing: %s"), Path);
	}
	return Mesh;
}

/**
 * 包体裁剪：下面 4 个巨石只存在于 /Game/Realistic/Env/{S28,S29}，这两个目录已经从
 * DirectoriesToAlwaysCook 移除（不进包，装包后 LoadObject 必然返回 nullptr）。
 * 默认 0 = 整族跳过（不加载、不刷警告）；编辑器里要恢复 E2a 展台的写实巨石：
 *   world.env.e2aphotorealrocks 1
 */
static TAutoConsoleVariable<int32> CVarEnvPhotorealRocks(
	TEXT("world.env.e2aphotorealrocks"), 0,
	TEXT("E2a showcase: 1 = place the S28/S29 photoreal boulders (no longer cooked into "
	     "the package), 0 = skip that prop family."),
	ECVF_Cheat);

/** 缺资产只报一次（每子系统一条 Warning），之后静默。 */
static bool GPhotorealRocksWarned = false;

UStaticMesh* LoadPhotorealRock(const TCHAR* Path)
{
	if (CVarEnvPhotorealRocks.GetValueOnGameThread() == 0)
	{
		return nullptr;   // 该族默认关闭：包体里本来就没有这些网格
	}
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, Path);
	if (Mesh == nullptr && !GPhotorealRocksWarned)
	{
		GPhotorealRocksWarned = true;
		UE_LOG(LogWorldEnvSetup, Warning,
		       TEXT("[ASSET] missing %s - asset not cooked (photoreal packs removed); "
		            "the E2a photoreal boulder family is skipped"),
		       Path);
	}
	return Mesh;
}

/** Ground height from the simulation itself (same source the camera/pawns use, 1 m tiles). */
float GroundZ(UWorld* World, const FVector& At)
{
	if (USimSubsystem* Sim = USimSubsystem::Get(World))
	{
		if (Sim->IsRuntimeReady())
		{
			const std::int32_t TileX = FMath::FloorToInt(At.X / 100.0f);
			const std::int32_t TileY = FMath::FloorToInt(At.Y / 100.0f);
			return static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
		}
	}
	return At.Z;
}

/** A camera only wins over the pawn when the controller stops auto-managing its target. */
void TakeOverView(APlayerController* PC, ACameraActor* Camera)
{
	if (PC == nullptr || Camera == nullptr)
	{
		return;
	}
	PC->bAutoManageActiveCameraTarget = false;
	PC->SetViewTargetWithBlend(Camera, 0.0f);
}

AStaticMeshActor* SpawnMeshActor(UWorld* World, UStaticMesh* Mesh, const FVector& Location,
                                 const FRotator& Rotation, const FVector& Scale,
                                 UMaterialInterface* Material)
{
	if (Mesh == nullptr)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(
	    AStaticMeshActor::StaticClass(), Location, Rotation, Params);
	if (Actor == nullptr)
	{
		return nullptr;
	}
	UStaticMeshComponent* MeshComp = Actor->GetStaticMeshComponent();
	MeshComp->SetMobility(EComponentMobility::Movable);
	MeshComp->SetStaticMesh(Mesh);
	MeshComp->SetWorldScale3D(Scale);
	if (Material != nullptr)
	{
		MeshComp->SetMaterial(0, Material);
	}
	MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	return Actor;
}

/**
 * Terrain patch: a 4 m bumpy grid whose vertex colours follow the shipping contract, so the
 * terrain material shows grass -> dirt/rock -> snow on real weights instead of a flat colour.
 */
AActor* SpawnTerrainPatch(UWorld* World, const FVector& Origin, const FString& MaterialPath,
                          float SizeCm = 420.0f, int32 Steps = 28)
{
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), Origin, FRotator::ZeroRotator,
	                                          Params);
	if (Actor == nullptr)
	{
		return nullptr;
	}
	UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(Actor);
	Actor->SetRootComponent(Mesh);
	Mesh->RegisterComponent();
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	const float PeakCm = SizeCm * 0.38f;
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FLinearColor> Colors;
	TArray<FProcMeshTangent> Tangents;
	Vertices.Reserve((Steps + 1) * (Steps + 1));

	for (int32 Iy = 0; Iy <= Steps; ++Iy)
	{
		for (int32 Ix = 0; Ix <= Steps; ++Ix)
		{
			const float U = static_cast<float>(Ix) / Steps;
			const float V = static_cast<float>(Iy) / Steps;
			const float X = (U - 0.5f) * SizeCm;
			const float Y = (V - 0.5f) * SizeCm;
			// one smooth mound plus a little roughness so slopes exist
			const float Mound = FMath::Cos((U - 0.5f) * PI) * FMath::Cos((V - 0.5f) * PI);
			const float Bumps = 0.18f * FMath::Sin(U * 21.0f) * FMath::Cos(V * 17.0f);
			const float Z = FMath::Max(0.0f, Mound * PeakCm + Bumps * PeakCm * 0.5f);
			Vertices.Add(FVector(X, Y, Z));
			// M_Ground/M_GroundTerrain derive their tiling from UV0 in world-tile units (the
			// terrain builder writes UV0 = WorldTile + 0.5) and multiply it by GrassUVScale
			// (0.0033). A 0..1 patch UV therefore sampled a 1-pixel strip and rendered as
			// stripes, so the patch carries the same UV convention as the shipping terrain.
			UVs.Add(FVector2D((Origin.X + X) / 100.0f, (Origin.Y + Y) / 100.0f));
			Tangents.Add(FProcMeshTangent(1.0f, 0.0f, 0.0f));
			// analytic surface normal: dZ/dX and dZ/dY of the mound + bump field. A zero-length
			// normal array (what the first pass sent) makes every tangent-space sample garbage.
			{
				const float dMound = -PeakCm * PI * FMath::Sin((U - 0.5f) * PI) *
				                     FMath::Cos((V - 0.5f) * PI);
				const float dBumps = 0.09f * PeakCm * 21.0f * FMath::Cos(U * 21.0f) *
				                     FMath::Cos(V * 17.0f);
				const float dZdx = (dMound + dBumps) / SizeCm;
				const float dMoundY = -PeakCm * PI * FMath::Cos((U - 0.5f) * PI) *
				                      FMath::Sin((V - 0.5f) * PI);
				const float dBumpsY = -0.09f * PeakCm * 17.0f * FMath::Sin(U * 21.0f) *
				                      FMath::Sin(V * 17.0f);
				const float dZdy = (dMoundY + dBumpsY) / SizeCm;
				FVector N(-dZdx, -dZdy, 1.0f);
				N.Normalize();
				Normals.Add(N);
			}

			// slope from the analytic derivative of the mound: steep -> rock
			const float SlopeX = FMath::Sin((U - 0.5f) * PI) * FMath::Cos((V - 0.5f) * PI);
			const float SlopeY = FMath::Cos((U - 0.5f) * PI) * FMath::Sin((V - 0.5f) * PI);
			const float Slope = FMath::Clamp(FMath::Sqrt(SlopeX * SlopeX + SlopeY * SlopeY), 0.0f, 1.0f);
			const float Height01 = FMath::Clamp(Z / PeakCm, 0.0f, 1.0f);

			// R = plains grass, G = sand, B = forest green, rock = 1-(R+G+B)
			float Grass = FMath::Clamp(0.85f - 0.55f * Slope, 0.0f, 1.0f);
			float Sand = FMath::Clamp(0.55f * FMath::Sin(V * PI * 1.35f), 0.0f, 0.55f);
			float Forest = FMath::Clamp(0.40f * (1.0f - Slope) * (V < 0.5f ? 1.0f : 0.45f), 0.0f, 0.5f);
			float Rock = FMath::Clamp(0.15f + 0.95f * Slope, 0.0f, 1.0f);
			const float Sum = FMath::Max(Grass + Sand + Forest + Rock, 0.0001f);
			Grass /= Sum;
			Sand /= Sum;
			Forest /= Sum;
			Rock /= Sum;
			Colors.Add(FLinearColor(Grass, Sand, Forest, Height01));
		}
	}
	for (int32 Iy = 0; Iy < Steps; ++Iy)
	{
		for (int32 Ix = 0; Ix < Steps; ++Ix)
		{
			const int32 A = Iy * (Steps + 1) + Ix;
			const int32 B = A + 1;
			const int32 C = A + (Steps + 1);
			const int32 D = C + 1;
			Triangles.Append({A, B, C, B, D, C});
		}
	}
	UE_LOG(LogWorldEnvSetup, Display,
	       TEXT("[E2aENV] terrain patch verts=%d normals=%d uv0 world-tile origin=(%.0f,%.0f)"),
	       Vertices.Num(), Normals.Num(), Origin.X / 100.0f, Origin.Y / 100.0f);
	Mesh->CreateMeshSection_LinearColor(0, Vertices, Triangles, Normals, UVs, Colors, Tangents,
	                                   /*bCreateCollision=*/false);
	Mesh->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, *MaterialPath));
	UE_LOG(LogWorldEnvSetup, Display,
	       TEXT("[E2aENV] terrain patch %dx%d verts, material=%s colors=R grass G sand B forest A height"),
	       Steps + 1, Steps + 1, *MaterialPath);
	return Actor;
}

void ClearShowcase()
{
	if (!GShowcase.IsValid())
	{
		return;
	}
	if (UWorld* World = GEngine != nullptr ? GEngine->GetWorldContexts()[0].World() : nullptr)
	{
		for (const TWeakObjectPtr<AActor>& Actor : GShowcase->Actors)
		{
			if (Actor.IsValid())
			{
				Actor->Destroy();
			}
		}
		if (GShowcase->Camera.IsValid())
		{
			GShowcase->Camera->Destroy();
		}
	}
	GShowcase.Reset();
}

bool BuildShowcase(UWorld* World, const FVector& Anchor)
{
	ClearShowcase();
	TSharedPtr<FEnvironmentShowcase> Set = MakeShared<FEnvironmentShowcase>();
	// The set is planted 8 m in front of the player, on the ground under THAT point (the
	// simulated ground height is the only reliable surface query), and shot from 2.5 m up so the
	// character itself is outside the frame. The generated world's near terrain is built
	// asynchronously, so the ground under the set is re-queried, never assumed from the pawn.
	const FRotator LookRotation(0.0f, 0.0f, 0.0f);
	// NOTE: PController->GetPlayerViewPoint() is NOT usable here - right after world.newgame it
	// still reports the intro/orbit camera (measured 95 m away, 3473 cm up, while the pawn stood
	// at -10350,66150,1908). That is why several earlier attempts framed dunes and sky. The
	// pawn's own transform is the only trustworthy anchor in this headless -game run.
	FVector ViewLocation = Anchor;
	FRotator ViewRotation = FRotator(0.0f, 0.0f, 0.0f);
	if (const APlayerController* PC = World->GetFirstPlayerController())
	{
		ViewRotation = FRotator(0.0f, PC->GetControlRotation().Yaw, 0.0f);
		ViewLocation = Anchor + FVector(0.0f, 0.0f, 60.0f);
	}
	FVector Forward = ViewRotation.Vector();
	Forward.Z = 0.0;
	Forward.Normalize();
	if (Forward.IsNearlyZero())
	{
		Forward = LookRotation.Vector();
	}
	// 2.5 m ahead of the pawn: close enough that the ground under the set is the ground the
	// pawn is standing on (the only surface height that matches the rendered terrain here).
	const FVector SetRight = FRotationMatrix(FRotator(0.0f, Forward.Rotation().Yaw, 0.0f))
	                            .GetUnitAxis(EAxis::Y);
	// Offset the set 4.5 m to the side so the T-posed player pawn is out of frame while the
	// camera keeps the framing that worked (behind the set, 1.75 m up).
	const FVector Target = Anchor + Forward * 250.0f + SetRight * 450.0f;
	// the pawn stands on the rendered surface, so its feet are the only height that matches
	// what the camera will actually see (GroundHeightCm is up to 2 m lower here)
	const float TargetGround = Anchor.Z - 55.0f;
	UE_LOG(LogWorldEnvSetup, Display, TEXT("[E2aENV] ground: sim=%.0f feet=%.0f"),
	       GroundZ(World, Target), TargetGround);
	// Ground reference = the pawn's feet (Anchor.Z - 55), clamped with the simulated ground.
	// The rendered near-window terrain surface disagrees with FSimRuntime::GroundHeightCm by up
	// to ~2 m here (measured: cards at sim ground + 45 cm were buried; the camera at +2.7 m was
	// inside the dune), while the pawn itself stands on the real surface. This set exists to
	// judge MATERIALS AND WIND, not ground placement.
	const FVector Center(Target.X, Target.Y, TargetGround);
	Set->Center = Center;
	const FVector Right = FRotationMatrix(FRotator(0.0f, Forward.Rotation().Yaw, 0.0f))
	                          .GetUnitAxis(EAxis::Y);
	auto Place = [&](float AlongCm, float SideCm, float UpCm)
	{
		return Center + Forward * AlongCm + Right * SideCm + FVector(0.0f, 0.0f, UpCm);
	};
	// 4.8 m behind the set and 1.75 m above ITS ground: a ~13 deg downward look, and the player
	// pawn (8 m further back) stays outside the frame.
	// 4.8 m behind the set, 1.75 m above its ground: the framing that worked (run: the player is
	// 2.3 m further back, so it stays behind the lens), aimed down at the card band.
	// Close to the card band (1.9 m): at 6 m the small cards drop below the 0.4 alpha clip
	// after mip reduction and effectively vanish - a real finding, recorded for E2b, but it
	// makes a 6 m hero shot useless as evidence.
	// The player's own view is the one camera in this project that is guaranteed to frame the
	// world correctly (a spawned camera kept ending up inside dunes), so the card shots use it
	// and no ACameraActor is spawned for them.
	// Beside the set, not behind it: directly behind puts the T-posed player pawn in front of
	// the lens (measured), which hides everything worth photographing.
	const FVector CameraLocation = Place(-380.0f, 0.0f, 150.0f);
	const FRotator CameraRotation = (Center + FVector(0.0f, 0.0f, 50.0f) - CameraLocation).Rotation();
	UE_LOG(LogWorldEnvSetup, Display,
	       TEXT("[E2aENV] placement: pawnZ=%.0f targetGroundZ=%.0f camera=(%.0f,%.0f,%.0f) "
	            "pitch=%.1f"),
	       Anchor.Z, TargetGround, CameraLocation.X, CameraLocation.Y, CameraLocation.Z,
	       CameraRotation.Pitch);

	// ---- cards: engine plane (100x100 cm, UV 0..1) stood upright, two rows facing the camera
	// face the camera: the plane's +Z normal is turned 90 deg up, then yawed at the lens
	const FRotator Upright(90.0f, CameraRotation.Yaw + 180.0f, 0.0f);
	int32 CardIndex = 0;
	for (const FCardSpec& Spec : GCards)
	{
		UMaterialInstanceConstant* Mi = LoadMi(Spec.Material);
		UStaticMesh* Plane = LoadMesh(TEXT("/Engine/BasicShapes/Plane.Plane"));
		if (Mi == nullptr || Plane == nullptr)
		{
			continue;
		}
		for (int32 I = 0; I < Spec.Count; ++I)
		{
			const bool bBackRow = (CardIndex % 2) == 1;
			const float Along = bBackRow ? 190.0f : 100.0f;
			const float Side = static_cast<float>((CardIndex / 2) % 6) * 120.0f - 300.0f;
			const FVector Location = Place(Along, Side, Spec.HeightCm * 3.0f * 0.5f);
			// 5x the real world size: a 17-102 cm card is a few pixels at this distance, and the
			// point of the shot is to read the material (atlas cell, alpha cut, tint, wind
			// deformation). The MI parameters are untouched, only the test quad is enlarged.
			constexpr float DebugCardScale = 3.0f;
			if (AStaticMeshActor* Actor = SpawnMeshActor(
			        World, Plane, Location, Upright,
			        FVector(Spec.WidthCm * DebugCardScale / 100.0f,
			                Spec.HeightCm * DebugCardScale / 100.0f, 1.0f), Mi))
			{
				Set->Actors.Add(Actor);
				++Set->Cards;
			}
			++CardIndex;
		}
	}

	// ---- shrubs / trees: staged glTF assets scaled to a readable height
	int32 MeshIndex = 0;
	const float VegHeights[4] = {130.0f, 110.0f, 95.0f, 85.0f};
	for (const TCHAR* Path : GVegMeshes)
	{
		UStaticMesh* Mesh = LoadMesh(Path);
		if (Mesh == nullptr)
		{
			continue;
		}
		const FBox Box = Mesh->GetBoundingBox();
		const FVector Size = Box.Max - Box.Min;
		const float TargetHeightCm = VegHeights[FMath::Min(MeshIndex, 3)];
		const float Uniform = Size.Z > 1.0f ? TargetHeightCm / Size.Z : 1.0f;
		const FVector Scale(Uniform, Uniform, Uniform);
		const FVector Location = Place(330.0f + 60.0f * MeshIndex,
		                               (MeshIndex - 1.5f) * 230.0f, 0.0f);
		FVector Placed = Location;
		Placed.Z -= Box.Min.Z * Scale.Z;
		if (AStaticMeshActor* Actor = SpawnMeshActor(
		        World, Mesh, Placed, FRotator(0.0f, static_cast<float>(MeshIndex) * 63.0f, 0.0f),
		        Scale, nullptr))
		{
			Set->Actors.Add(Actor);
			++Set->Meshes;
			UE_LOG(LogWorldEnvSetup, Display,
			       TEXT("[E2aENV] veg %s nativeZ=%.0f cm scale=%.2f -> %.0f cm"),
			       *FString(Path).RightChop(FString(Path).Find(TEXT("/StaticMeshes/")) + 14),
			       Size.Z, Uniform, TargetHeightCm);
		}
		++MeshIndex;
	}

	// ---- rocks: existing S28/S29 meshes (read-only reuse)
	//
	// E5: halved. The scanned S52 boulders now carry the stone story in the world scatter
	// (FactoryVegetationScatter Props layer, slope family), so the four low-poly stand-ins of
	// this showcase keep only every second slot - same density rule, half the count, so the
	// two sets can be judged side by side instead of stacked. Nothing here is deleted: the
	// meshes are still the S28/S29 set, only 2 of the 4 placement slots are used.
	int32 RockIndex = 0;
	int32 RockPlaced = 0;
	for (const TCHAR* Path : GRockMeshes)
	{
		const bool bKeep = (RockIndex % 2) == 0;      // E5: 4 -> 2 low-poly boulders
		if (!bKeep)
		{
			++RockIndex;
			continue;
		}
		UStaticMesh* Mesh = LoadPhotorealRock(Path);   // CVar 0 = skip (not cooked in the package)
		if (Mesh == nullptr)
		{
			continue;
		}
		const FBox Box = Mesh->GetBoundingBox();
		const FVector Size = Box.Max - Box.Min;
		const float Uniform = Size.GetMax() > 1.0f ? 120.0f / Size.GetMax() : 1.0f;
		const FVector Scale(Uniform, Uniform, Uniform);
		const FVector Location = Place(320.0f + 50.0f * RockPlaced,
		                               static_cast<float>((RockPlaced % 2 == 0) ? -1 : 1) * 290.0f,
		                               0.0f);
		FVector Placed = Location;
		Placed.Z -= Box.Min.Z * Scale.Z;
		if (AStaticMeshActor* Actor = SpawnMeshActor(
		        World, Mesh, Placed, FRotator(0.0f, static_cast<float>(RockIndex) * 91.0f, 0.0f),
		        Scale, nullptr))
		{
			Set->Actors.Add(Actor);
			++Set->Rocks;
			++RockPlaced;
		}
		++RockIndex;
	}
	UE_LOG(LogWorldEnvSetup, Display,
	       TEXT("[E5ENV] low-poly boulders: %d of %d slots kept (world.env.e2aphotorealrocks=%d; "
	            "the S28/S29 meshes are no longer cooked into the package)"),
	       RockPlaced, UE_ARRAY_COUNT(GRockMeshes), CVarEnvPhotorealRocks.GetValueOnGameThread());

	// ---- terrain patch: the 3-layer blend has to be judged on real vertex-colour weights
	const FString TerrainMaterial = TEXT(
	    "/Game/Environment/Materials/Instances/MI_GroundTerrain_E2a.MI_GroundTerrain_E2a");
	const FVector TerraceCenter = Place(300.0f, 30.0f, -60.0f);
	if (AActor* Patch = SpawnTerrainPatch(World, TerraceCenter, TerrainMaterial))
	{
		Patch->SetActorRotation(FRotator(0.0f, CameraRotation.Yaw, 0.0f));
		Set->Actors.Add(Patch);
		Set->TerrainPatch = Patch;
		Set->TerrainCenter = TerraceCenter;
		Set->TerrainMaterial = TerrainMaterial;
	}

	// ---- camera
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACameraActor* Camera =
	    World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), CameraLocation, CameraRotation,
	                                    Params);
	if (Camera != nullptr)
	{
		Camera->GetCameraComponent()->SetFieldOfView(45.0f);
		TakeOverView(World->GetFirstPlayerController(), Camera);
		Set->Camera = Camera;
	}

	// diagnostic: what is actually close to the lens (an object filling the frame is otherwise
	// hard to attribute from a screenshot alone)
	for (const TWeakObjectPtr<AActor>& Weak : Set->Actors)
	{
		if (!Weak.IsValid())
		{
			continue;
		}
		FVector Origin, Extent;
		Weak->GetActorBounds(false, Origin, Extent);
		const float Dist = static_cast<float>((Origin - CameraLocation).Size());
		if (Dist < 400.0f)
		{
			UE_LOG(LogWorldEnvSetup, Display,
			       TEXT("[E2aENV] near actor %s at %.0f cm (extent %.0f,%.0f,%.0f)"),
			       *Weak->GetName(), Dist, Extent.X, Extent.Y, Extent.Z);
		}
	}
	Set->bBuilt = true;
	GShowcase = Set;
	UE_LOG(LogWorldEnvSetup, Display,
	       TEXT("[E2aENV] showcase built: cards=%d veg=%d rocks=%d terrain=%d"),
	       Set->Cards, Set->Meshes, Set->Rocks, Set->TerrainPatch.IsValid() ? 1 : 0);
	return true;
}


void AimCamera(UWorld* World, const FVector& Location, const FVector& Target, float Fov)
{
	if (!GShowcase.IsValid() || !GShowcase->Camera.IsValid())
	{
		return;
	}
	ACameraActor* Camera = GShowcase->Camera.Get();
	Camera->SetActorLocationAndRotation(Location, (Target - Location).Rotation(), false, nullptr,
	                                   ETeleportType::TeleportPhysics);
	Camera->GetCameraComponent()->SetFieldOfView(Fov);
	TakeOverView(World->GetFirstPlayerController(), Camera);
}

FString ShotPath(const TCHAR* Name)
{
	// explicit .png, like FactoryS29Commands: bAddFilenameSuffix=false then writes this exact file
	return FPaths::ConvertRelativePathToFull(
	    FPaths::ProjectDir() / E2aShotDir / (FString(Name) + TEXT(".png")));
}

void TakeShot(const TCHAR* Name, const TCHAR* Label)
{
	const FString Path = ShotPath(Name);
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/false, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldEnvSetup, Display, TEXT("[E2aENV] shot %s -> %s"), Label, *Path);
}

struct FShotSequence
{
	/** -1 = waiting for the player pawn (world.newgame is asynchronous), then 0..3 = capture. */
	int32 Stage = -1;
	double NextTime = 0.0;
	double Deadline = 0.0;
	bool bAutoQuit = false;
	TWeakObjectPtr<UWorld> World;
};

TSharedPtr<FShotSequence> GShots;

bool TickShotSequence(float)
{
	FShotSequence* Seq = GShots.Get();
	if (Seq == nullptr)
	{
		return false;
	}
	UWorld* World = Seq->World.Get();
	if (World == nullptr)
	{
		GShots.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < Seq->NextTime)
	{
		return true;
	}
	switch (Seq->Stage)
	{
	case -1:
	{
		APlayerController* PC = World->GetFirstPlayerController();
		if (PC == nullptr || PC->GetPawn() == nullptr)
		{
			if (Now > Seq->Deadline)
			{
				UE_LOG(LogWorldEnvSetup, Warning,
				       TEXT("[E2aENV] shots: no pawn after 30 s, aborting (did world.newgame run?)"));
				GShots.Reset();
				if (Seq->bAutoQuit)
				{
					FPlatformMisc::RequestExitWithStatus(true, 1, TEXT("world.env.e2ashots"));
				}
				return false;
			}
			Seq->NextTime = Now + 0.25;
			return true;
		}
		BuildShowcase(World, PC->GetPawn()->GetActorLocation());
		Seq->Stage = 0;
		Seq->NextTime = Now + 2.0;
		return true;
	}
	case 0:
		if (!GShowcase.IsValid() || !GShowcase->bBuilt)
		{
			UE_LOG(LogWorldEnvSetup, Warning, TEXT("[E2aENV] shots: showcase not built, aborting"));
			GShots.Reset();
			return false;
		}
		UE_LOG(LogWorldEnvSetup, Display, TEXT("[E2aENV] capture stage 0: cards t0"));
		TakeShot(TEXT("cards_t0"), TEXT("cards t0"));
		Seq->Stage = 1;
		Seq->NextTime = Now + 1.0;
		return true;
	case 1:
		UE_LOG(LogWorldEnvSetup, Display, TEXT("[E2aENV] capture stage 1: cards t1 (+1.0 s)"));
		TakeShot(TEXT("cards_t1"), TEXT("cards t1"));
		// Wind A/B: the 1 s pair above also picks up the day/night drift, so geometry-only proof
		// comes from two frames taken 0.4 s apart with the wind forced to 0 and then to 3.
		if (UFactoryWindSubsystem* Wind = World->GetSubsystem<UFactoryWindSubsystem>())
		{
			Wind->SetWind(0.0f, Wind->GetWindSpeed(), Wind->GetWindGust(), Wind->GetWindDirection());
		}
		Seq->Stage = 4;
		Seq->NextTime = Now + 0.35;
		return true;
	case 4:
		TakeShot(TEXT("cards_wind_off"), TEXT("cards wind strength 0"));
		if (UFactoryWindSubsystem* Wind = World->GetSubsystem<UFactoryWindSubsystem>())
		{
			// 30x: a card's real sway is 2-6 cm, which is below pixel resolution at this range.
			// The A/B is a functional test of the WPO path, not a look test.
			Wind->SetWind(30.0f, Wind->GetWindSpeed(), Wind->GetWindGust(),
			              Wind->GetWindDirection());
		}
		Seq->Stage = 5;
		Seq->NextTime = Now + 0.8;
		return true;
	case 5:
		TakeShot(TEXT("cards_wind_on"), TEXT("cards wind strength 30"));
		if (UFactoryWindSubsystem* Wind = World->GetSubsystem<UFactoryWindSubsystem>())
		{
			Wind->SetWind(1.0f, Wind->GetWindSpeed(), Wind->GetWindGust(), Wind->GetWindDirection());
		}
		Seq->Stage = 6;
		Seq->NextTime = Now + 0.5;
		return true;
	case 6:
		// Separate stage: a camera change in the same tick as a shot request leaks into the
		// captured frame (measured: wind_on was polluted by this), so aim first, shoot later.
		if (GShowcase.IsValid())
		{
			const FVector Center = GShowcase->TerrainCenter;
			AimCamera(World, Center + FVector(-150.0f, -190.0f, 245.0f),
			          Center + FVector(0.0f, 0.0f, 25.0f), 55.0f);
		}
		Seq->Stage = 2;
		Seq->NextTime = Now + 1.2;
		return true;
	case 2:
		UE_LOG(LogWorldEnvSetup, Display, TEXT("[E2aENV] capture stage 2: terrain layers"));
		TakeShot(TEXT("terrain_layers"), TEXT("terrain 3-layer close-up"));
		Seq->Stage = 3;
		Seq->NextTime = Now + 0.8;
		return true;
	default:
		UE_LOG(LogWorldEnvSetup, Display, TEXT("[E2aENV] E2A_SHOTS_DONE"));
		GShots.Reset();
		if (Seq->bAutoQuit)
		{
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.env.e2ashots"));
		}
		return false;
	}
}

} // namespace

// Exported for FactoryEnvironmentStudio.cpp: the patch builder is file-local, but the studio
// shots need the exact same geometry/vertex-colour contract.
AActor* WorldE2aSpawnTerrainPatch(UWorld* World, const FVector& Origin, float SizeCm, int32 Steps)
{
	return SpawnTerrainPatch(
	    World, Origin,
	    TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_E2a.MI_GroundTerrain_E2a"),
	    SizeCm, Steps);
}

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvShowcaseCommand(
    TEXT("world.env.e2ashowcase"),
    TEXT("E2a: 在玩家身边临时摆一组环境测试实例（卡片/灌木/树桩/岩石/地形补丁），不放镜头。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        APlayerController* PC = World->GetFirstPlayerController();
	        const FVector Anchor = PC != nullptr && PC->GetPawn() != nullptr
	                                   ? PC->GetPawn()->GetActorLocation()
	                                   : FVector::ZeroVector;
	        BuildShowcase(World, Anchor);
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvShotsCommand(
    TEXT("world.env.e2ashots"),
    TEXT("E2a: 摆测试实例 + 截图 build/e2a/cards_t0.png、cards_t1.png（间隔 1 s）、"
         "terrain_layers.png；world.env.e2ashots [AutoQuit=1]。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        APlayerController* PC = World->GetFirstPlayerController();
	        const FVector Anchor = PC != nullptr && PC->GetPawn() != nullptr
	                                   ? PC->GetPawn()->GetActorLocation()
	                                   : FVector::ZeroVector;
	        TSharedPtr<FShotSequence> Seq = MakeShared<FShotSequence>();
	        Seq->World = World;
	        Seq->bAutoQuit = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	        Seq->Deadline = FPlatformTime::Seconds() + 30.0;
	        Seq->NextTime = FPlatformTime::Seconds() + 0.5;
	        UE_LOG(LogWorldEnvSetup, Display,
	               TEXT("[E2aENV] shots queued (anchor=%s autoquit=%d)"),
	               *Anchor.ToString(), Seq->bAutoQuit ? 1 : 0);
	        GShots = Seq;
	        if (GShotTicker.IsValid())
	        {
		        FTSTicker::GetCoreTicker().RemoveTicker(GShotTicker);
	        }
	        GShotTicker = FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([](float Delta) { return TickShotSequence(Delta); }), 0.0f);
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvStatsCommand(
    TEXT("world.env.e2astats"),
    TEXT("E2a: 打印测试实例与 MPC_Wind 状态。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        const FString Wind = World != nullptr && World->GetSubsystem<UFactoryWindSubsystem>() != nullptr
	                                 ? World->GetSubsystem<UFactoryWindSubsystem>()->DescribeState()
	                                 : TEXT("no wind subsystem");
	        if (!GShowcase.IsValid())
	        {
		        UE_LOG(LogWorldEnvSetup, Display, TEXT("[E2aENV] stats: no showcase; wind %s"), *Wind);
		        return;
	        }
	        UE_LOG(LogWorldEnvSetup, Display,
	               TEXT("[E2aENV] stats: cards=%d veg=%d rocks=%d actors=%d terrain=%d mat=%s; wind %s"),
	               GShowcase->Cards, GShowcase->Meshes, GShowcase->Rocks, GShowcase->Actors.Num(),
	               GShowcase->TerrainPatch.IsValid() ? 1 : 0, *GShowcase->TerrainMaterial, *Wind);
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvClearCommand(
    TEXT("world.env.e2aclear"),
    TEXT("E2a: 销毁 world.env.e2ashowcase 摆出来的临时实例。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        ClearShowcase();
	        UE_LOG(LogWorldEnvSetup, Display, TEXT("[E2aENV] showcase cleared"));
        }));

// world.env.e2apatch
// Terrain-material evidence without the generated world in the way: one 4.2 m procedural
// patch (shipping vertex-colour weights) is spawned 25 m above the pawn with a camera
// 3.2 m from it. The patch is the only thing in frame, so the grass/dirt-rock/snow blend
// and the detail normal can actually be judged.
static FAutoConsoleCommandWithWorldAndArgs GWorldEnvPatchCommand(
    TEXT("world.env.e2apatch"),
    TEXT("E2a: 单独摆一块地形补丁（MI_GroundTerrain_E2a）并拍 build/e2a/terrain_layers.png。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr)
	        {
		        return;
	        }
	        ClearShowcase();
	        TSharedPtr<FEnvironmentShowcase> Set = MakeShared<FEnvironmentShowcase>();
	        APlayerController* PC = World->GetFirstPlayerController();
	        const FVector Anchor = PC != nullptr && PC->GetPawn() != nullptr
	                                   ? PC->GetPawn()->GetActorLocation()
	                                   : FVector::ZeroVector;
	        const FRotator Yaw(0.0f, PC != nullptr ? PC->GetControlRotation().Yaw : 0.0f, 0.0f);
	        const FVector PatchCenter = Anchor + Yaw.Vector() * 400.0f + FVector(0.0f, 0.0f, 2500.0f);
	        const FString Material =
	            TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_E2a.MI_GroundTerrain_E2a");
	        AActor* Patch = SpawnTerrainPatch(World, PatchCenter, Material);
	        if (Patch == nullptr)
	        {
		        UE_LOG(LogWorldEnvSetup, Warning, TEXT("[E2aENV] e2apatch: patch spawn failed"));
		        return;
	        }
	        Set->Actors.Add(Patch);
	        Set->TerrainPatch = Patch;
	        Set->TerrainCenter = PatchCenter;
	        Set->TerrainMaterial = Material;

	        FActorSpawnParameters Params;
	        Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	        const FVector CameraLocation = PatchCenter + FVector(-250.0f, -200.0f, 190.0f);
	        ACameraActor* Camera = World->SpawnActor<ACameraActor>(
	            ACameraActor::StaticClass(), CameraLocation,
	            (PatchCenter + FVector(0.0f, 0.0f, 40.0f) - CameraLocation).Rotation(), Params);
	        if (Camera == nullptr)
	        {
		        return;
	        }
	        Camera->GetCameraComponent()->SetFieldOfView(52.0f);
	        Set->Camera = Camera;
	        TakeOverView(PC, Camera);
	        Set->bBuilt = true;
	        GShowcase = Set;
	        UE_LOG(LogWorldEnvSetup, Display,
	               TEXT("[E2aENV] patch showcase at (%.0f,%.0f,%.0f) mat=%s"),
	               PatchCenter.X, PatchCenter.Y, PatchCenter.Z, *Material);
	        // capture on a later frame: a shot requested in the same tick as a camera change
	        // captures the previous view (measured with cards_wind_on earlier).
	        TSharedPtr<double> Deadline = MakeShared<double>(FPlatformTime::Seconds() + 1.0);
	        TSharedPtr<bool> Done = MakeShared<bool>(false);
	        TSharedPtr<bool> Captured = MakeShared<bool>(false);
	        FTSTicker::GetCoreTicker().AddTicker(
	            FTickerDelegate::CreateLambda([Deadline, Done, Captured](float)
	            {
		            if (*Done)
		            {
			            if (!*Captured)
			            {
				            *Captured = true;
				            return true;
			            }
			            FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.env.e2apatch"));
			            return false;
		            }
		            if (FPlatformTime::Seconds() < *Deadline)
		            {
			            return true;
		            }
		            *Done = true;
		            TakeShot(TEXT("terrain_layers"), TEXT("terrain 3-layer close-up"));
		            UE_LOG(LogWorldEnvSetup, Display, TEXT("[E2aENV] E2A_PATCH_DONE"));
		            // exit one frame later: RequestExit in the same tick drops the pending screenshot
		            *Deadline = FPlatformTime::Seconds() + 0.6;
		            return true;
	            }), 0.0f);
        }));


// ---------------------------------------------------------------------------
// E2b stage 0: force a real texture derived-data rebuild after Python changed
// MipGenSettings.
//
// Python can write the property but not rebuild the platform data: that lives in
// UTexture2D::UpdateResourceWithParams(), which has no scripting exposure. Setting
// TMGS_NO_MIPMAPS -> TMGS_SIMPLE_AVERAGE therefore left every card texture at exactly one
// mip (measured: the .uasset grew by 8 bytes). This command runs the engine's own forced
// rebuild and prints the real mip count before/after, so "mips are on" is a number and not
// a property dump.
//
//   world.env.e2btexbuild [PathFilter=/Game/Environment/Cards]
// ---------------------------------------------------------------------------
static FAutoConsoleCommandWithWorldAndArgs GWorldEnvTexBuildCommand(
    TEXT("world.env.e2btexbuild"),
    TEXT("E2b: 强制重建贴图派生数据（mip）并打印真实 mip 数。"
         "world.env.e2btexbuild [Path=/Game/Environment/Cards]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        const FString Root = Args.Num() > 0 ? Args[0] : TEXT("/Game/Environment/Cards");
	        FAssetRegistryModule& Registry =
	            FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry");
	        TArray<FAssetData> Assets;
	        Registry.Get().GetAssetsByPath(FName(*Root), Assets, /*bRecursive=*/false);
	        int32 Rebuilt = 0;
	        int32 Total = 0;
	        for (const FAssetData& Data : Assets)
	        {
		        UTexture2D* Texture = Cast<UTexture2D>(Data.GetAsset());
		        if (Texture == nullptr)
		        {
			        continue;
		        }
		        ++Total;
		        const FTexturePlatformData* BeforePd = Texture->GetPlatformData();
		        const int32 Before = BeforePd != nullptr ? BeforePd->Mips.Num() : -1;
		        const EPixelFormat Format = BeforePd != nullptr ? BeforePd->PixelFormat : PF_Unknown;
		        Texture->UpdateResourceWithParams(
		            static_cast<UTexture::EUpdateResourceFlags>(
		                static_cast<uint32>(UTexture::EUpdateResourceFlags::ForceRebuild) |
		                static_cast<uint32>(UTexture::EUpdateResourceFlags::Synchronous)));
		        // UE 5.8: UTexture2D no longer exposes BlockOnAnyAsyncBuild(); the
		        // Synchronous flag above already waits for the rebuild on this thread.
		        const FTexturePlatformData* AfterPd = Texture->GetPlatformData();
		        const int32 After = AfterPd != nullptr ? AfterPd->Mips.Num() : -1;
		        const EPixelFormat AfterFormat =
		            AfterPd != nullptr ? AfterPd->PixelFormat : PF_Unknown;
		        if (After != Before)
		        {
			        ++Rebuilt;
		        }
		        Texture->GetOutermost()->MarkPackageDirty();
		        UE_LOG(LogWorldEnvSetup, Display,
		               TEXT("[E2bTEX] %s %dx%d mips %d -> %d format %s -> %s group=%d"),
		               *Texture->GetName(), Texture->GetSizeX(), Texture->GetSizeY(), Before, After,
		               GPixelFormats[Format].Name, GPixelFormats[AfterFormat].Name,
		               static_cast<int32>(Texture->LODGroup.GetValue()));
	        }
	        UE_LOG(LogWorldEnvSetup, Display,
	               TEXT("[E2bTEX] E2B_TEXBUILD_DONE total=%d rebuilt=%d root=%s"), Total, Rebuilt,
	               *Root);
        }));
