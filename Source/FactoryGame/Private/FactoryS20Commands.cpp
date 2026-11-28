// world - S20.1 写实资源样本命令�?//
//   world.realistic [place|clear|hdri <0|1>|stats]
//       place（默认）：在 L_World 出生点南侧搭一个「写实样本展台」：
//           8 �?Poly Haven 环境模型 + 4 个道�?+ 3 �?PBR 材质 + 1 个发光面�?+
//           1 �?Quaternius 动画人形；同时把 SkyLight 换成导入�?8K 黄昏 HDRI（TextureCube），
//           并把太阳调成低角度暖光。所�?Actor �?"S20Realistic" tag，clear 可一键回收�?//       clear：销毁样�?Actor、恢复原来的太阳/天光/雾�?//       hdri <0|1>�? = 关掉 HDRI（回到原 SkyAtmosphere 实时天光），1 = 黄昏 HDRI�?//   world.s20stats [frames]
//       采样 N 帧（默认 180），打印 FPS / 帧时�?p50·p95 / GPU ms / 显存 / 样本三角形数�?//   world.realisticshot <env|mat|hdri|char> <Name> [Delay] [AutoQuit]
//       把相机摆到对应机位，延迟后写 Saved/Screenshots/S20.1/<Name>.png�?//
// 只驱�?读状态：不改 Core/Sim 判定、不改存档、不改地形；样本全部是运行时 Actor�?#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimationAsset.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Engine/GameViewportClient.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/SkeletalMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/TextureCube.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UnrealClient.h"

#include "FactorySceneLighting.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS20, Log, All);

namespace
{
const TCHAR* S20ManifestRel = TEXT("Realistic/s20_samples.txt");
const TCHAR* S20Tag = TEXT("S20Realistic");
const FVector S20Anchor(50.0f, 500.0f, 0.0f);
void ApplyHdri(const FString& HdriPath);

struct FS20Manifest
{
	TMultiMap<FString, FString> Env;
	TMultiMap<FString, FString> Props;
	TArray<FString> Materials;
	FString Hdri;
	FString CharMesh;
	FString CharAnim;
	int32 Lines = 0;
};

struct FS20Placement
{
	const TCHAR* Key;
	float X;
	float Y;
	float Yaw;
	float Scale;
};

// 展台布局（相对出生点�?Y 是相机方向；单位 cm）�
const FS20Placement S20EnvPlacements[] = {
	{ TEXT("island_tree_02"), -430.0f, -860.0f, 12.0f, 1.0f },
	{ TEXT("quiver_tree_01"), 470.0f, -1050.0f, -22.0f, 0.9f },
	{ TEXT("boulder_01"), -260.0f, -470.0f, 35.0f, 1.0f },
	{ TEXT("rock_moss_set_01"), 250.0f, -410.0f, -40.0f, 1.0f },
	{ TEXT("dead_tree_trunk_02"), 640.0f, -680.0f, 8.0f, 1.0f },
	// S48: the modular_fort_01 castle ruin was removed from the showcase (user
	// request: no castle-looking structures in the environment).
	{ TEXT("grass_medium_01"), -180.0f, -300.0f, 0.0f, 1.0f },
	{ TEXT("fern_02"), 110.0f, -350.0f, 20.0f, 1.0f },
};

const FS20Placement S20PropPlacements[] = {
	{ TEXT("barrel_03"), -520.0f, -300.0f, 15.0f, 1.0f },
	{ TEXT("wooden_crate_01"), -600.0f, -430.0f, -10.0f, 1.0f },
	// S48: the large castle door prop was removed (same user request as above).
};

struct FS20State
{
	TArray<TWeakObjectPtr<AActor>> Spawned;
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactorySceneLighting> Lighting;
	TWeakObjectPtr<USkyLightComponent> SkyLight;
	TWeakObjectPtr<UDirectionalLightComponent> SunLight;
	TWeakObjectPtr<USkyAtmosphereComponent> Atmosphere;
	TWeakObjectPtr<ACameraActor> ShotCamera;
	TWeakObjectPtr<AStaticMeshActor> SkyDome;
	bool bHdriApplied = false;
	float SavedSunIntensity = 0.0f;
	FLinearColor SavedSunColor = FLinearColor::White;
	float SavedSunPitch = 0.0f;
	float SavedSunYaw = 0.0f;
	float SavedSkyIntensity = 0.0f;
	float SavedFogDensity = 0.0f;
	float SavedExposureBias = 0.0f;
	int32 PlacedMeshActors = 0;
	int32 SampleTriangles = 0;
	int32 MaterialPanels = 0;
	float ShowcaseZ = 0.0f;
};

FS20State GS20;

FString StripObjectPath(const FString& Path)
{
	FString Package = Path;
	int32 Dot = INDEX_NONE;
	if (Path.FindLastChar(TEXT('.'), Dot))
	{
		Package = Path.Left(Dot);
	}
	return Package;
}

/**
 * 包体裁剪：/Game/Realistic 下的写实样本不再进 cook 列表（S20.1 展台只在编辑器里做 A/B），
 * 但 s20_samples.txt 仍随包。缺资产时只报一条 [ASSET] 警告，之后静默返回 nullptr；
 * 所有调用点本来就有空值分支（SpawnMaterialPanel / ApplyHdri / SpawnKeyedModels）。
 */
static bool GS20RealisticMissingWarned = false;

UObject* LoadAsset(const FString& Path)
{
	if (Path.IsEmpty())
	{
		return nullptr;
	}
	UObject* Loaded = LoadObject<UObject>(nullptr, *StripObjectPath(Path));
	if (Loaded == nullptr && Path.StartsWith(TEXT("/Game/Realistic/")) && !GS20RealisticMissingWarned)
	{
		GS20RealisticMissingWarned = true;
		UE_LOG(LogWorldS20, Warning,
		       TEXT("[ASSET] missing %s - asset not cooked (photoreal packs removed); "
		            "the S20.1 realistic showcase skips the rest silently"),
		       *Path);
	}
	return Loaded;
}

bool LoadManifest(FS20Manifest& Out)
{
	const FString Path = FPaths::Combine(FPaths::ProjectContentDir(), S20ManifestRel);
	TArray<FString> Lines;
	if (!FFileHelper::LoadFileToStringArray(Lines, *Path))
	{
		UE_LOG(LogWorldS20, Warning, TEXT("[S20.1] missing %s (run Tools/art/import_realistic_samples.py)"), *Path);
		return false;
	}
	for (const FString& Raw : Lines)
	{
		FString Line = Raw.TrimStartAndEnd();
		if (Line.IsEmpty() || Line.StartsWith(TEXT("#")))
		{
			continue;
		}
		TArray<FString> Parts;
		Line.ParseIntoArray(Parts, TEXT("|"), false);
		if (Parts.Num() < 3)
		{
			continue;
		}
		Out.Lines++;
		if (Parts[0] == TEXT("ENV"))
		{
			Out.Env.Add(Parts[1], Parts[2]);
		}
		else if (Parts[0] == TEXT("PROP"))
		{
			Out.Props.Add(Parts[1], Parts[2]);
		}
		else if (Parts[0] == TEXT("MAT"))
		{
			Out.Materials.Add(Parts[2]);
		}
		else if (Parts[0] == TEXT("HDRI"))
		{
			Out.Hdri = Parts[2];
		}
		else if (Parts[0] == TEXT("CHAR") && Parts.Num() >= 4)
		{
			Out.CharMesh = Parts[2];
			Out.CharAnim = Parts[3];
		}
	}
	UE_LOG(LogWorldS20, Display, TEXT("[S20.1] manifest %s lines=%d env=%d props=%d mats=%d hdri=%s"),
	       *Path, Out.Lines, Out.Env.Num(), Out.Props.Num(), Out.Materials.Num(),
	       Out.Hdri.IsEmpty() ? TEXT("none") : TEXT("yes"));
	return true;
}

float GroundZ(const FVector& Location)
{
	USimSubsystem* Sim = GS20.World.IsValid() ? GS20.World->GetSubsystem<USimSubsystem>() : nullptr;
	if (Sim == nullptr)
	{
		return 0.0f;
	}
	const int32 TileX = FMath::FloorToInt(Location.X / 100.0f);
	const int32 TileY = FMath::FloorToInt(Location.Y / 100.0f);
	return static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
}

AStaticMeshActor* SpawnMesh(UStaticMesh* Mesh, const FVector& Location, const FRotator& Rotation, float Scale)
{
	if (Mesh == nullptr || !GS20.World.IsValid())
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AStaticMeshActor* Actor = GS20.World->SpawnActor<AStaticMeshActor>(
		AStaticMeshActor::StaticClass(), FTransform(Rotation, Location), Params);
	if (Actor == nullptr)
	{
		return nullptr;
	}
	UStaticMeshComponent* Component = Actor->GetStaticMeshComponent();
	Component->SetMobility(EComponentMobility::Movable);
	Component->SetStaticMesh(Mesh);
	Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Component->SetCastShadow(true);
	Actor->SetActorScale3D(FVector(Scale));
	Actor->Tags.Add(S20Tag);
	GS20.Spawned.Add(Actor);
	GS20.PlacedMeshActors++;
	GS20.SampleTriangles += Mesh->GetNumTriangles(0);
	return Actor;
}

void SpawnKeyedModels(const FS20Manifest& Manifest, const TCHAR* Kind, const FS20Placement& Placement)
{
	const FString Key(Placement.Key);
	TArray<FString> Paths;
	if (FString(Kind) == TEXT("ENV"))
	{
		Manifest.Env.MultiFind(Key, Paths);
	}
	else
	{
		Manifest.Props.MultiFind(Key, Paths);
	}
	if (Paths.Num() == 0)
	{
		UE_LOG(LogWorldS20, Warning, TEXT("[S20.1] no imported asset for key %s"), *Key);
		return;
	}
	const FVector Base(S20Anchor.X + Placement.X, S20Anchor.Y + Placement.Y, 0.0f);
	const float Z = GS20.ShowcaseZ;
	const FVector Location(Base.X, Base.Y, Z);
	int32 MeshIndex = 0;
	for (const FString& Path : Paths)
	{
		UStaticMesh* Mesh = Cast<UStaticMesh>(LoadAsset(Path));
		if (Mesh == nullptr)
		{
			// 包体裁剪：写实样本缺资产时 LoadAsset 已经报过一条总警告，这里不再刷屏。
			if (!Path.StartsWith(TEXT("/Game/Realistic/")))
			{
				UE_LOG(LogWorldS20, Warning, TEXT("[S20.1] cannot load %s"), *Path);
			}
			continue;
		}
		// 同一 glTF 的多�?mesh 共用原始 pivot：放在同一 transform 上就是原模型�
		SpawnMesh(Mesh, Location, FRotator(0.0f, Placement.Yaw, 0.0f), Placement.Scale);
		++MeshIndex;
	}
	UE_LOG(LogWorldS20, Display, TEXT("[S20.1] place %s key=%s meshes=%d loc=(%.0f,%.0f,%.0f)"),
	       Kind, *Key, MeshIndex, Location.X, Location.Y, Location.Z);
}

AStaticMeshActor* SpawnMaterialPanel(UMaterialInterface* Material, const FVector& Offset, float Scale, float Yaw)
{
	UStaticMesh* Cube = Cast<UStaticMesh>(LoadObject<UObject>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
	if (Cube == nullptr || Material == nullptr)
	{
		return nullptr;
	}
	const FVector Base(S20Anchor.X + Offset.X, S20Anchor.Y + Offset.Y, 0.0f);
	AStaticMeshActor* Actor = SpawnMesh(Cube, FVector(Base.X, Base.Y, GS20.ShowcaseZ + 60.0f),
	                                    FRotator(0.0f, Yaw, 0.0f), Scale);
	if (Actor != nullptr)
	{
		Actor->GetStaticMeshComponent()->SetMaterial(0, Material);
		GS20.MaterialPanels++;
	}
	return Actor;
}

void PlaceSamples()
{
	if (GS20.PlacedMeshActors > 0)
	{
		UE_LOG(LogWorldS20, Display, TEXT("[S20.1] samples already placed (%d actors)"), GS20.PlacedMeshActors);
		return;
	}
	FS20Manifest Manifest;
	if (!LoadManifest(Manifest))
	{
		return;
	}

	// 写实展台地面：36 m 混凝土平台。样本统一站在平台上，不再依赖低模地形/水面高度。
	GS20.ShowcaseZ = GroundZ(S20Anchor) + 20.0f;
	{
		UStaticMesh* Cube = Cast<UStaticMesh>(LoadObject<UObject>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
		UMaterialInterface* Concrete = Cast<UMaterialInterface>(
			LoadAsset(TEXT("/Game/Realistic/Materials/M_Realistic_Concrete049.M_Realistic_Concrete049")));
		AStaticMeshActor* Platform = SpawnMesh(
			Cube, FVector(S20Anchor.X, S20Anchor.Y - 500.0f, GS20.ShowcaseZ - 10.0f), FRotator::ZeroRotator, 1.0f);
		if (Platform != nullptr)
		{
			Platform->SetActorScale3D(FVector(36.0f, 36.0f, 0.2f));
			if (Concrete != nullptr)
			{
				Platform->GetStaticMeshComponent()->SetMaterial(0, Concrete);
			}
		}
	}
	for (const FS20Placement& Placement : S20EnvPlacements)
	{
		SpawnKeyedModels(Manifest, TEXT("ENV"), Placement);
	}
	for (const FS20Placement& Placement : S20PropPlacements)
	{
		SpawnKeyedModels(Manifest, TEXT("PROP"), Placement);
	}

	// 材质展台�? �?60cm 立方体，一�?3 �?PBR + 1 块发光面板�
	const float MatX[] = { -270.0f, -90.0f, 90.0f, 270.0f };
	const TCHAR* MatNames[] = { TEXT("M_Realistic_Concrete049"), TEXT("M_Realistic_Metal064"),
		                        TEXT("M_Realistic_Facade001"), TEXT("M_Realistic_EmissivePanel") };
	for (int32 Index = 0; Index < 4; ++Index)
	{
		const FString Path = FString::Printf(TEXT("/Game/Realistic/Materials/%s"), MatNames[Index]);
		UMaterialInterface* Material = Cast<UMaterialInterface>(LoadAsset(Path));
		SpawnMaterialPanel(Material, FVector(MatX[Index], -300.0f, 0.0f), 1.2f, 0.0f);
	}

	// 动画人形：站在道具旁边，循环�?Walk（证明导入的是真动画，不是静态摆件）�
	USkeletalMesh* CharMesh = Cast<USkeletalMesh>(LoadAsset(Manifest.CharMesh));
	UAnimSequence* Walk = Cast<UAnimSequence>(LoadAsset(Manifest.CharAnim));
	if (CharMesh != nullptr)
	{
		const FVector Base(S20Anchor.X + 250.0f, S20Anchor.Y - 500.0f, 0.0f);
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		ASkeletalMeshActor* Actor = GS20.World->SpawnActor<ASkeletalMeshActor>(
			ASkeletalMeshActor::StaticClass(),
			FTransform(FRotator(0.0f, 90.0f, 0.0f), FVector(Base.X, Base.Y, GS20.ShowcaseZ)), Params);
		if (Actor != nullptr)
		{
			USkeletalMeshComponent* Component = Actor->GetSkeletalMeshComponent();
			Component->SetMobility(EComponentMobility::Movable);
			Component->SetSkeletalMeshAsset(CharMesh);
			Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Component->SetCastShadow(true);
			// Quaternius GLB 源是分米级：按包围盒把身高归一�?180 cm，避�?18 m 巨人�
			const FBoxSphereBounds CharBounds = CharMesh->GetBounds();
			const float CharHeight = CharBounds.BoxExtent.Z * 2.0f;
			const float CharScale = CharHeight > 1.0f ? 180.0f / CharHeight : 1.0f;
			Actor->SetActorScale3D(FVector(CharScale));
			if (Walk != nullptr)
			{
				Component->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				Component->PlayAnimation(Walk, /*bLooping=*/true);
			}
			Actor->Tags.Add(S20Tag);
			GS20.Spawned.Add(Actor);
			UE_LOG(LogWorldS20, Display, TEXT("[S20.1] character placed mesh=%s height=%.1fcm scale=%.3f walk=%d"),
			       *CharMesh->GetName(), CharHeight, CharScale, Walk != nullptr ? 1 : 0);
		}
	}

	// 把玩家挪到展台后方，�?L_World 的地形流式窗口覆盖样本区（S17 工厂留在 120 m 外）�
	if (APlayerController* PC = GS20.World.IsValid() ? GS20.World->GetFirstPlayerController() : nullptr)
	{
		if (APawn* Pawn = PC->GetPawn())
		{
			const FVector PlayerLocation(S20Anchor.X, S20Anchor.Y + 2200.0f, GroundZ(S20Anchor) + 120.0f);
			Pawn->SetActorLocation(PlayerLocation, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
			Pawn->SetActorRotation(FRotator(0.0f, -90.0f, 0.0f));
			PC->SetControlRotation(FRotator(0.0f, -90.0f, 0.0f));
			UE_LOG(LogWorldS20, Display, TEXT("[S20.1] player moved to showcase (%.0f,%.0f,%.0f)"),
			       PlayerLocation.X, PlayerLocation.Y, PlayerLocation.Z);
		}
	}
	ApplyHdri(Manifest.Hdri);
	UE_LOG(LogWorldS20, Display,
	       TEXT("[S20.1] realistic samples placed actors=%d meshActors=%d tris=%d matPanels=%d hdri=%d char=%d"),
	       GS20.Spawned.Num(), GS20.PlacedMeshActors, GS20.SampleTriangles, GS20.MaterialPanels,
	       GS20.bHdriApplied ? 1 : 0, CharMesh != nullptr ? 1 : 0);
}

void SpawnSkyDome(UTextureCube* Cube)
{
	UMaterialInterface* SkyMaterial = Cast<UMaterialInterface>(
		LoadAsset(TEXT("/Game/Realistic/HDRI/M_HDRI_Sky.M_HDRI_Sky")));
	UStaticMesh* Sphere = Cast<UStaticMesh>(LoadObject<UObject>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")));
	if (SkyMaterial == nullptr || Sphere == nullptr)
	{
		UE_LOG(LogWorldS20, Warning, TEXT("[S20.1] sky dome material/sphere missing (sky_material=%d sphere=%d)"),
		       SkyMaterial != nullptr ? 1 : 0, Sphere != nullptr ? 1 : 0);
		return;
	}
	if (GS20.SkyDome.IsValid())
	{
		GS20.SkyDome->Destroy();
		GS20.SkyDome = nullptr;
	}
	const FVector Center(S20Anchor.X, S20Anchor.Y, GroundZ(S20Anchor) + 150.0f);
	AStaticMeshActor* Dome = SpawnMesh(Sphere, Center, FRotator::ZeroRotator, 400.0f);
	if (Dome == nullptr)
	{
		return;
	}
	UMaterialInstanceDynamic* Dynamic = UMaterialInstanceDynamic::Create(SkyMaterial, Dome);
	if (Dynamic != nullptr)
	{
		Dynamic->SetTextureParameterValue(TEXT("HDRI"), Cube);
		Dome->GetStaticMeshComponent()->SetMaterial(0, Dynamic);
	}
	Dome->GetStaticMeshComponent()->SetCastShadow(false);
	Dome->GetStaticMeshComponent()->SetReceivesDecals(false);
	GS20.SkyDome = Dome;
	UE_LOG(LogWorldS20, Display, TEXT("[S20.1] sky dome spawned radius=20000cm material=%s"),
	       *SkyMaterial->GetPathName());
}

void ApplyHdri(const FString& HdriPath)
{
	if (GS20.Lighting == nullptr)
	{
		GS20.Lighting = nullptr;
		for (TActorIterator<AFactorySceneLighting> It(GS20.World.Get()); It; ++It)
		{
			GS20.Lighting = *It;
			break;
		}
	}
	AFactorySceneLighting* Lighting = GS20.Lighting.Get();
	if (Lighting == nullptr)
	{
		UE_LOG(LogWorldS20, Warning, TEXT("[S20.1] no AFactorySceneLighting in world"));
		return;
	}
	if (GS20.SkyLight == nullptr)
	{
		GS20.SkyLight = Lighting->FindComponentByClass<USkyLightComponent>();
		GS20.SunLight = Lighting->FindComponentByClass<UDirectionalLightComponent>();
		GS20.Atmosphere = Lighting->FindComponentByClass<USkyAtmosphereComponent>();
	}
	USkyLightComponent* Sky = GS20.SkyLight.Get();
	UDirectionalLightComponent* Sun = GS20.SunLight.Get();
	if (Sky == nullptr || Sun == nullptr)
	{
		UE_LOG(LogWorldS20, Warning, TEXT("[S20.1] lighting actor has no skylight/sun"));
		return;
	}
	UTextureCube* Cube = Cast<UTextureCube>(LoadAsset(HdriPath));
	if (Cube == nullptr)
	{
		// 包体裁剪：8K 黄昏 HDRI 在 /Game/Realistic/HDRI 下，已不在 cook 列表里。
		if (!HdriPath.StartsWith(TEXT("/Game/Realistic/")))
		{
			UE_LOG(LogWorldS20, Warning, TEXT("[S20.1] cannot load HDRI cube %s"), *HdriPath);
		}
		return;
	}
	if (!GS20.bHdriApplied)
	{
		GS20.SavedSunIntensity = Lighting->SunIntensity;
		GS20.SavedSunColor = Lighting->SunColor;
		GS20.SavedSunPitch = Lighting->SunPitch;
		GS20.SavedSunYaw = Lighting->SunYaw;
		GS20.SavedSkyIntensity = Lighting->SkyLightIntensity;
		GS20.SavedFogDensity = Lighting->FogDensity;
		GS20.SavedExposureBias = Lighting->ExposureBias;
	}
	// 黄昏 HDRI：低角度暖阳 + 弱环�?+ 低曝�?+ 薄雾，让天空�?岩石/树叶的对比出来�?	Lighting->SunPitch = -6.0f;
	Lighting->SunYaw = -32.0f;
	Lighting->SunIntensity = 4.5f;
	Lighting->SunColor = FLinearColor(1.0f, 0.58f, 0.36f);
	Lighting->SkyLightIntensity = 2.2f;
	Lighting->FogDensity = 0.008f;
	Lighting->ExposureBias = 9.5f;
	Lighting->ReapplyLook();
	Sky->SetRealTimeCapture(false);
	Sky->SourceType = ESkyLightSourceType::SLS_SpecifiedCubemap;
	Sky->SetCubemap(Cube);
	Sky->SetIntensity(2.2f);
	GS20.bHdriApplied = true;
	SpawnSkyDome(Cube);
	UE_LOG(LogWorldS20, Display,
	       TEXT("[S20.1] hdri applied cube=%s sun=4.5 pitch=-6 yaw=-32 sky=2.2 exposure=9.5 fog=0.008 dome=%d"),
	       *HdriPath, GS20.SkyDome.IsValid() ? 1 : 0);
}

void ClearHdri()
{
	AFactorySceneLighting* Lighting = GS20.Lighting.Get();
	USkyLightComponent* Sky = GS20.SkyLight.Get();
	if (Lighting == nullptr || Sky == nullptr || !GS20.bHdriApplied)
	{
		return;
	}
	if (GS20.SkyDome.IsValid())
	{
		GS20.SkyDome->Destroy();
		GS20.SkyDome = nullptr;
	}
	Lighting->SunPitch = GS20.SavedSunPitch;
	Lighting->SunYaw = GS20.SavedSunYaw;
	Lighting->SunIntensity = GS20.SavedSunIntensity;
	Lighting->SunColor = GS20.SavedSunColor;
	Lighting->SkyLightIntensity = GS20.SavedSkyIntensity;
	Lighting->FogDensity = GS20.SavedFogDensity;
	Lighting->ExposureBias = GS20.SavedExposureBias;
	Sky->SetCubemap(nullptr);
	Sky->SourceType = ESkyLightSourceType::SLS_CapturedScene;
	Lighting->ReapplyLook();
	GS20.bHdriApplied = false;
	UE_LOG(LogWorldS20, Display, TEXT("[S20.1] hdri cleared (restored sun/sky/fog/exposure)"));
}

void ClearSamples()
{
	for (const TWeakObjectPtr<AActor>& Actor : GS20.Spawned)
	{
		if (Actor.IsValid())
		{
			Actor->Destroy();
		}
	}
	GS20.Spawned.Reset();
	GS20.PlacedMeshActors = 0;
	GS20.SampleTriangles = 0;
	GS20.MaterialPanels = 0;
	GS20.ShowcaseZ = 0.0f;
	if (GS20.ShotCamera.IsValid())
	{
		GS20.ShotCamera->Destroy();
		GS20.ShotCamera = nullptr;
	}
	ClearHdri();
	UE_LOG(LogWorldS20, Display, TEXT("[S20.1] realistic samples cleared"));
}

FVector ShowcaseCenter()
{
	return FVector(S20Anchor.X, S20Anchor.Y - 750.0f, GroundZ(S20Anchor) + 120.0f);
}

ACameraActor* GetShotCamera()
{
	if (GS20.ShotCamera.IsValid())
	{
		return GS20.ShotCamera.Get();
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	GS20.ShotCamera = GS20.World->SpawnActor<ACameraActor>(
		ACameraActor::StaticClass(), FTransform::Identity, Params);
	return GS20.ShotCamera.Get();
}

bool PositionShotCamera(const FString& Mode, FVector& OutLocation, FRotator& OutRotation)
{
	const float Ground = GS20.ShowcaseZ;
	if (Mode == TEXT("env"))
	{
		OutLocation = FVector(S20Anchor.X, S20Anchor.Y + 1200.0f, Ground + 420.0f);
		OutRotation = (FVector(S20Anchor.X, S20Anchor.Y - 500.0f, Ground + 120.0f) - OutLocation).Rotation();
		return true;
	}
	if (Mode == TEXT("mat"))
	{
		OutLocation = FVector(S20Anchor.X, S20Anchor.Y + 160.0f, Ground + 155.0f);
		OutRotation = (FVector(S20Anchor.X, S20Anchor.Y - 300.0f, Ground + 70.0f) - OutLocation).Rotation();
		return true;
	}
	if (Mode == TEXT("hdri"))
	{
		OutLocation = FVector(S20Anchor.X, S20Anchor.Y + 900.0f, Ground + 300.0f);
		OutRotation = FRotator(12.0f, -90.0f, 0.0f);
		return true;
	}
	if (Mode == TEXT("char"))
	{
		OutLocation = FVector(S20Anchor.X, S20Anchor.Y + 300.0f, Ground + 200.0f);
		OutRotation = (FVector(S20Anchor.X + 250.0f, S20Anchor.Y - 500.0f, Ground + 90.0f) - OutLocation).Rotation();
		return true;
	}
	return false;
}

void RequestShotCamera(const FString& Mode)
{
	FVector Location;
	FRotator Rotation;
	if (!PositionShotCamera(Mode, Location, Rotation))
	{
		UE_LOG(LogWorldS20, Warning, TEXT("[S20.1] unknown shot mode %s"), *Mode);
		return;
	}
	ACameraActor* Camera = GetShotCamera();
	if (Camera == nullptr)
	{
		return;
	}
	Camera->SetActorLocationAndRotation(Location, Rotation);
	Camera->GetCameraComponent()->SetFieldOfView(Mode == TEXT("mat") ? 70.0f : 75.0f);
	if (APlayerController* PC = GS20.World.IsValid() ? GS20.World->GetFirstPlayerController() : nullptr)
	{
		PC->SetViewTargetWithBlend(Camera, 0.0f);
	}
	UE_LOG(LogWorldS20, Display, TEXT("[S20.1] shot camera mode=%s loc=(%.0f,%.0f,%.0f) pitch=%.1f yaw=%.1f"),
	       *Mode, Location.X, Location.Y, Location.Z, Rotation.Pitch, Rotation.Yaw);
}

// ---------------------------------------------------------------------------
// 帧采样：world.s20stats
// ---------------------------------------------------------------------------
struct FS20StatsState
{
	TWeakObjectPtr<UWorld> World;
	int32 TargetFrames = 180;
	int32 Frames = 0;
	TArray<float> FrameMs;
	TArray<float> GpuMs;
	uint64 StartVram = 0;
	uint64 EndVram = 0;
	bool bDone = false;
};

TSharedPtr<FS20StatsState> GStats;
FTSTicker::FDelegateHandle GStatsTicker;

float Percentile(TArray<float> Values, float P)
{
	if (Values.Num() == 0)
	{
		return 0.0f;
	}
	Values.Sort();
	const int32 Index = FMath::Clamp(FMath::FloorToInt(P * (Values.Num() - 1)), 0, Values.Num() - 1);
	return Values[Index];
}

bool TickS20Stats(float DeltaSeconds)
{
	FS20StatsState* State = GStats.Get();
	if (State == nullptr || State->bDone)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		return false;
	}
	const FStatUnitData* Stat = nullptr;
	if (UGameViewportClient* Viewport = World->GetGameViewport())
	{
		Stat = Viewport->GetStatUnitData();
	}
	if (Stat == nullptr || Stat->FrameTime <= 0.0f)
	{
		return true;
	}
	if (State->Frames == 0)
	{
		State->StartVram = Stat->GPUMemoryUsage[0];
	}
	State->FrameMs.Add(Stat->RawFrameTime > 0.0f ? Stat->RawFrameTime : Stat->FrameTime);
	State->GpuMs.Add(Stat->GPUFrameTime[0]);
	State->EndVram = Stat->GPUMemoryUsage[0];
	++State->Frames;
	if (State->Frames < State->TargetFrames)
	{
		return true;
	}
	float Sum = 0.0f;
	for (const float Value : State->FrameMs)
	{
		Sum += Value;
	}
	const double AvgMs = State->FrameMs.Num() > 0 ? Sum / State->FrameMs.Num() : 0.0;
	const double Fps = AvgMs > 0.0 ? 1000.0 / AvgMs : 0.0;
	const float P50 = Percentile(State->FrameMs, 0.50f);
	const float P95 = Percentile(State->FrameMs, 0.95f);
	float GpuSum = 0.0f;
	for (const float Value : State->GpuMs)
	{
		GpuSum += Value;
	}
	const double AvgGpu = State->GpuMs.Num() > 0 ? GpuSum / State->GpuMs.Num() : 0.0;
	UE_LOG(LogWorldS20, Display,
	       TEXT("[S20.1][STATS] frames=%d fps=%.2f frame_ms=%.2f p50=%.2f p95=%.2f gpu_ms=%.2f "
	            "vram_start_mb=%.1f vram_end_mb=%.1f samples=%d sample_tris=%d materials=%d hdri=%d"),
	       State->Frames, Fps, AvgMs, P50, P95, AvgGpu,
	       State->StartVram / (1024.0 * 1024.0), State->EndVram / (1024.0 * 1024.0),
	       GS20.Spawned.Num(), GS20.SampleTriangles, GS20.MaterialPanels, GS20.bHdriApplied ? 1 : 0);
	State->bDone = true;
	return false;
}

// ---------------------------------------------------------------------------
// 截图：world.realisticshot
// ---------------------------------------------------------------------------
struct FS20ShotState
{
	TWeakObjectPtr<UWorld> World;
	FString Mode;
	FString Name;
	int32 Step = 0;
	double NextSeconds = 0.0;
	bool bAutoQuit = true;
};

TSharedPtr<FS20ShotState> GShot;
FTSTicker::FDelegateHandle GS20ShotTicker;

void TakeScreenshot(const FString& Name)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S20.1"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/false, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS20, Display, TEXT("[S20.1][SHOT] requested %s"), *Path);
}

bool TickS20Shot(float DeltaSeconds)
{
	FS20ShotState* State = GShot.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextSeconds)
	{
		return true;
	}
	if (State->Step == 0)
	{
		RequestShotCamera(State->Mode);
		State->Step = 1;
		State->NextSeconds = Now + (State->Mode == TEXT("hdri") ? 1.5 : 1.0);
		return true;
	}
	if (State->Step == 1)
	{
		TakeScreenshot(State->Name);
		State->Step = 2;
		State->NextSeconds = Now + 1.2;
		return true;
	}
	if (State->bAutoQuit)
	{
		FPlatformMisc::RequestExit(false, TEXT("world.realisticshot"));
	}
	return false;
}

// ---------------------------------------------------------------------------
// 命令注册
// ---------------------------------------------------------------------------
void PrintStatus()
{
	UE_LOG(LogWorldS20, Display,
	       TEXT("[S20.1] status: actors=%d meshActors=%d tris=%d matPanels=%d hdri=%d world=%s"),
	       GS20.Spawned.Num(), GS20.PlacedMeshActors, GS20.SampleTriangles, GS20.MaterialPanels,
	       GS20.bHdriApplied ? 1 : 0, GS20.World.IsValid() ? *GS20.World->GetName() : TEXT("none"));
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GS20RealisticCommand(
    TEXT("world.realistic"),
    TEXT("S20.1: place realistic env/prop/material/HDRI/character samples and switch light. "
         "Usage: world.realistic [place|clear|hdri <0|1>|stats]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                return;
            }
            if (!GS20.World.IsValid() || GS20.World.Get() != World)
            {
                GS20 = FS20State();
                GS20.World = World;
            }
            const FString Mode = Args.Num() > 0 ? Args[0].ToLower() : TEXT("place");
            if (Mode == TEXT("clear"))
            {
                ClearSamples();
            }
            else if (Mode == TEXT("hdri"))
            {
                const int32 Value = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 1;
                if (Value <= 0)
                {
                    ClearHdri();
                }
                else
                {
                    FS20Manifest Manifest;
                    if (LoadManifest(Manifest))
                    {
                        ApplyHdri(Manifest.Hdri);
                    }
                }
            }
            else if (Mode == TEXT("aim"))
            {
                RequestShotCamera(Args.Num() > 1 ? Args[1].ToLower() : TEXT("env"));
            }
            else if (Mode == TEXT("stats"))
            {
                PrintStatus();
            }
            else
            {
                PlaceSamples();
            }
        }));

static FAutoConsoleCommandWithWorldAndArgs GS20StatsCommand(
    TEXT("world.s20stats"),
    TEXT("S20.1: sample FPS/frame/GPU/VRAM for N frames (default 180). Usage: world.s20stats [frames]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                return;
            }
            if (!GS20.World.IsValid() || GS20.World.Get() != World)
            {
                GS20 = FS20State();
                GS20.World = World;
            }
            TSharedPtr<FS20StatsState> State = MakeShared<FS20StatsState>();
            State->World = World;
            State->TargetFrames = Args.Num() > 0 ? FMath::Clamp(FCString::Atoi(*Args[0]), 30, 3600) : 180;
            GStats = State;
            if (GStatsTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GStatsTicker);
            }
            GStatsTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS20Stats), 0.0f);
            UE_LOG(LogWorldS20, Display, TEXT("[S20.1][STATS] armed frames=%d"), State->TargetFrames);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS20ShotCommand(
    TEXT("world.realisticshot"),
    TEXT("S20.1: screenshot realistic sample (env|mat|hdri|char). "
         "Usage: world.realisticshot <mode> <Name> [Delay] [AutoQuit]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                return;
            }
            if (!GS20.World.IsValid() || GS20.World.Get() != World)
            {
                GS20 = FS20State();
                GS20.World = World;
            }
            TSharedPtr<FS20ShotState> State = MakeShared<FS20ShotState>();
            State->World = World;
            State->Mode = Args.Num() > 0 ? Args[0].ToLower() : TEXT("env");
            State->Name = Args.Num() > 1 ? Args[1] : TEXT("S20.1_shot");
            const double Delay = Args.Num() > 2 ? FCString::Atod(*Args[2]) : 1.0;
            State->bAutoQuit = Args.Num() <= 3 || Args[3] != TEXT("0");
            State->NextSeconds = FPlatformTime::Seconds() + Delay;
            GShot = State;
            if (GS20ShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS20ShotTicker);
            }
            GS20ShotTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS20Shot), 0.05f);
            UE_LOG(LogWorldS20, Display, TEXT("[S20.1][SHOT] armed mode=%s name=%s delay=%.1f autoQuit=%d"),
                   *State->Mode, *State->Name, Delay, State->bAutoQuit ? 1 : 0);
        }));
