// world - S40f：入轨与平台对接（实现）。
//
// 场景全部在运行时用 /Engine/BasicShapes 生成，不新增关卡、不 cook：
//   * 星空球     —— 半径 5 km，two-sided + 立方体 HDR 星系贴图（Poly Haven CC0）；
//   * 地球       —— 半径 1.5 km 的球 + 云层壳 + 大气 Fresnel 壳（Solar System Scope
//                    CC BY 4.0 的 8K 白天/云/夜景贴图）；
//   * 空间站     —— 桁架 + 两个居住舱 + 四片太阳翼（ambientCG Metal032 / SolarPanel003）；
//   * 作业平台   —— 3000×2400 桁架箱 + 甲板 + 捕获环 + 三关节机械臂；
//   * 火箭末级   —— 箭体/整流罩/对接探杆/捕获环/四个 RCS 喷口（喷口喷焰用自发光）；
//   * 对接序列   —— Approach → Attitude（RCS 姿态微调）→ Contact → Locked，
//                   锁定瞬间把停靠状态写进 S23 的 SpaceWorld（见 S40fDocking.h），
//                   镜头从「接近视角」切到「第三人称环绕」。
//
// 命令：world.s40f [run|shot|accept|status|reset] [AutoQuit=1]

#include "FactoryS40fCommands.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextRenderActor.h"
#include "Engine/World.h"
#include "FactoryS23Commands.h"
#include "FactoryGame/Core/Space/S40fDocking.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS40f, Log, All);

namespace
{

// ---------------------------------------------------------------------------
// 场景常量（单位 cm；视觉比例：地球半径 1.5 km、站 80 m、星空球 5 km）
// ---------------------------------------------------------------------------

constexpr float S40fOriginZ = 600000.0f;      // 工厂地面上空 6 km，避开地形
constexpr float S40fPlatformX = 8000.0f;      // 平台在 +X 80 m
constexpr float S40fDockRingX = -1260.0f;     // 平台捕获环在平台本地 -X 面
constexpr float S40fRocketNose = 1800.0f;     // 箭体中心 → 探杆尖端
constexpr float S40fPlanetRadius = 150000.0f; // 地球半径 1.5 km
constexpr float S40fStarRadius = 500000.0f;   // 星空球半径 5 km

const TCHAR* const S40fScreenshotSubdir = TEXT("S40f");

} // namespace

// ---------------------------------------------------------------------------
// 装配体（UCLASS 成员函数必须在匿名 namespace 之外定义）
// ---------------------------------------------------------------------------

AS40fAssembly::AS40fAssembly()
{
	PrimaryActorTick.bCanEverTick = false;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Movable);
	RootComponent = Root;
}

UStaticMeshComponent* AS40fAssembly::AddPart(UStaticMesh* Mesh, UMaterialInterface* Material,
                                             const FVector& RelLocation,
                                             const FRotator& RelRotation, const FVector& RelScale)
{
	if (Mesh == nullptr)
	{
		return nullptr;
	}

	UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(this);
	Part->SetMobility(EComponentMobility::Movable);
	Part->SetupAttachment(GetRootComponent());
	Part->RegisterComponent();
	AddInstanceComponent(Part);

	Part->SetStaticMesh(Mesh);
	if (Material != nullptr)
	{
		Part->SetMaterial(0, Material);
	}
	Part->SetRelativeLocationAndRotation(RelLocation, RelRotation);
	Part->SetRelativeScale3D(RelScale);
	Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Part->SetGenerateOverlapEvents(false);
	Part->SetCanEverAffectNavigation(false);
	Part->SetCastShadow(true);
	Parts.Add(Part);
	return Part;
}

void AS40fAssembly::ClearParts()
{
	for (TObjectPtr<UStaticMeshComponent>& Part : Parts)
	{
		if (Part != nullptr)
		{
			Part->DestroyComponent();
		}
	}
	Parts.Reset();
}

namespace
{

// ---------------------------------------------------------------------------
// 场景状态
// ---------------------------------------------------------------------------

struct FS40fAssets
{
	UStaticMesh* Cube = nullptr;
	UStaticMesh* Cylinder = nullptr;
	UStaticMesh* Cone = nullptr;
	UStaticMesh* Sphere = nullptr;

	UMaterialInterface* Stars = nullptr;
	UMaterialInterface* Earth = nullptr;
	UMaterialInterface* Clouds = nullptr;
	UMaterialInterface* Atmosphere = nullptr;
	UMaterialInterface* Metal = nullptr;
	UMaterialInterface* Solar = nullptr;
	UMaterialInterface* White = nullptr;
	UMaterialInterface* Dark = nullptr;
	UMaterialInterface* Emissive = nullptr;
};

struct FS40fScene
{
	TWeakObjectPtr<UWorld> World;
	FS40fAssets Assets;

	AS40fAssembly* Stars = nullptr;
	AS40fAssembly* Earth = nullptr;
	AS40fAssembly* Clouds = nullptr;
	AS40fAssembly* Atmosphere = nullptr;
	AS40fAssembly* Station = nullptr;
	AS40fAssembly* Platform = nullptr;
	AS40fAssembly* Rocket = nullptr;

	ACameraActor* CamApproach = nullptr;
	ACameraActor* CamOrbit = nullptr;
	AActor* PrevViewTarget = nullptr;

	ATextRenderActor* DistanceText = nullptr;
	ATextRenderActor* PlatformLabel = nullptr;
	ATextRenderActor* StationLabel = nullptr;
	ATextRenderActor* PromptText = nullptr;
	ATextRenderActor* SubPromptText = nullptr;

	TArray<AActor*> Spawned;
	TArray<TWeakObjectPtr<UStaticMeshComponent>> Plumes;
	TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> GlowMids;

	FVector Origin = FVector::ZeroVector;
	FVector PlatformCenter = FVector::ZeroVector;
	FVector DockRing = FVector::ZeroVector;
	FVector PlanetCenter = FVector::ZeroVector;
	FVector StationCenter = FVector::ZeroVector;

	float LastDistanceCm = 0.0f;
	bool bBuilt = false;
	bool bPromptVisible = false;
};

FS40fScene& Scene()
{
	static FS40fScene S;
	return S;
}

// ---------------------------------------------------------------------------
// 资产/几何小工具
// ---------------------------------------------------------------------------

UStaticMesh* LoadBasicShape(const TCHAR* Name)
{
	const FString Path = FString::Printf(TEXT("/Engine/BasicShapes/%s.%s"), Name, Name);
	return LoadObject<UStaticMesh>(nullptr, *Path);
}

UMaterialInterface* LoadMaterial(const TCHAR* Name)
{
	const FString Path = FString::Printf(TEXT("/Game/Art/S40f/Materials/%s.%s"), Name, Name);
	return LoadObject<UMaterialInterface>(nullptr, *Path);
}

// M_S40f_Emissive 只有 Color 向量参数（Multiply 的 float 引脚在 Python 里接不了 Vector，
// 见 Tools/art/make_s40f_space_assets.py），亮度直接烘进颜色。
void SetGlow(UMaterialInstanceDynamic* Mid, const FLinearColor& Color, float Intensity)
{
	if (Mid == nullptr)
	{
		return;
	}
	Mid->SetVectorParameterValue(TEXT("Color"),
	                             FLinearColor(Color.R * Intensity, Color.G * Intensity,
	                                          Color.B * Intensity, 1.0f));
}

AS40fAssembly* SpawnAssembly(FS40fScene& S, const TCHAR* Tag, const FVector& Location,
                             const FRotator& Rotation = FRotator::ZeroRotator)
{
	UWorld* World = S.World.Get();
	if (World == nullptr)
	{
		return nullptr;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AS40fAssembly* Assembly = World->SpawnActor<AS40fAssembly>(
	    AS40fAssembly::StaticClass(), Location, Rotation, Params);
	if (Assembly != nullptr)
	{
		Assembly->Tags.Add(FName(Tag));
		S.Spawned.Add(Assembly);
	}
	return Assembly;
}

void AddBeam(FS40fScene& S, AS40fAssembly* A, const FVector& A0, const FVector& A1, float Thickness,
             UMaterialInterface* Material)
{
	const FVector Delta = A1 - A0;
	const float Length = Delta.Size();
	if (Length < 1.0f || A == nullptr)
	{
		return;
	}
	const FRotator Rot = FRotationMatrix::MakeFromX(Delta).Rotator();
	A->AddPart(S.Assets.Cube, Material, (A0 + A1) * 0.5f, Rot,
	           FVector(Length / 100.0f, Thickness / 100.0f, Thickness / 100.0f));
}

void AddCylinder(FS40fScene& S, AS40fAssembly* A, const FVector& Center, const FVector& Axis,
                 float Radius, float Length, UMaterialInterface* Material)
{
	if (A == nullptr)
	{
		return;
	}
	const FRotator Rot = FRotationMatrix::MakeFromZ(Axis.GetSafeNormal()).Rotator();
	A->AddPart(S.Assets.Cylinder, Material, Center, Rot,
	           FVector(Radius / 50.0f, Radius / 50.0f, Length / 100.0f));
}

void AddCone(FS40fScene& S, AS40fAssembly* A, const FVector& Center, const FVector& Axis,
             float Radius, float Length, UMaterialInterface* Material)
{
	if (A == nullptr)
	{
		return;
	}
	const FRotator Rot = FRotationMatrix::MakeFromZ(Axis.GetSafeNormal()).Rotator();
	A->AddPart(S.Assets.Cone, Material, Center, Rot,
	           FVector(Radius / 50.0f, Radius / 50.0f, Length / 100.0f));
}

void AddSphere(FS40fScene& S, AS40fAssembly* A, const FVector& Center, float Radius,
               UMaterialInterface* Material)
{
	if (A == nullptr)
	{
		return;
	}
	A->AddPart(S.Assets.Sphere, Material, Center, FRotator::ZeroRotator, FVector(Radius / 50.0f));
}

/** 一圈自发光方块（捕获环/信标）。返回动态材质，锁定时可整体变色。 */
TArray<UMaterialInstanceDynamic*> AddEmissiveRing(FS40fScene& S, AS40fAssembly* A,
                                                  const FVector& Center, const FVector& Normal,
                                                  float Radius, int32 Count, float Size,
                                                  float Intensity)
{
	TArray<UMaterialInstanceDynamic*> Mids;
	if (A == nullptr)
	{
		return Mids;
	}

	const FVector N = Normal.GetSafeNormal();
	const FMatrix Basis = FRotationMatrix::MakeFromZ(N);
	const FVector AxisU = Basis.GetScaledAxis(EAxis::X);
	const FVector AxisV = Basis.GetScaledAxis(EAxis::Y);
	const FRotator CubeRot = N.Rotation();

	for (int32 Index = 0; Index < Count; ++Index)
	{
		const float Angle = 2.0f * PI * static_cast<float>(Index) / static_cast<float>(Count);
		const FVector Pos = Center + AxisU * (FMath::Cos(Angle) * Radius) +
		                    AxisV * (FMath::Sin(Angle) * Radius);
		UStaticMeshComponent* Part = A->AddPart(S.Assets.Cube, S.Assets.Emissive, Pos, CubeRot,
		                                        FVector(Size / 100.0f));
		if (Part == nullptr)
		{
			continue;
		}
		UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(S.Assets.Emissive, Part);
		if (Mid != nullptr)
		{
			SetGlow(Mid, FLinearColor(1.0f, 0.55f, 0.12f), Intensity);
			Part->SetMaterial(0, Mid);
			Mids.Add(Mid);
			S.GlowMids.Add(Mid);
		}
	}
	return Mids;
}

void AddTrussBox(FS40fScene& S, AS40fAssembly* A, const FVector& Center, const FVector& HalfSize,
                 float Beam, UMaterialInterface* Material)
{
	const FVector Corners[8] = {
	    Center + FVector(-HalfSize.X, -HalfSize.Y, -HalfSize.Z),
	    Center + FVector(HalfSize.X, -HalfSize.Y, -HalfSize.Z),
	    Center + FVector(HalfSize.X, HalfSize.Y, -HalfSize.Z),
	    Center + FVector(-HalfSize.X, HalfSize.Y, -HalfSize.Z),
	    Center + FVector(-HalfSize.X, -HalfSize.Y, HalfSize.Z),
	    Center + FVector(HalfSize.X, -HalfSize.Y, HalfSize.Z),
	    Center + FVector(HalfSize.X, HalfSize.Y, HalfSize.Z),
	    Center + FVector(-HalfSize.X, HalfSize.Y, HalfSize.Z),
	};
	static const int32 Edges[12][2] = {
	    {0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
	    {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7},
	};
	for (const auto& Edge : Edges)
	{
		AddBeam(S, A, Corners[Edge[0]], Corners[Edge[1]], Beam, Material);
	}

	// 每个侧面一条斜撑，桁架感更强。
	AddBeam(S, A, Corners[0], Corners[6], Beam * 0.7f, Material);
	AddBeam(S, A, Corners[1], Corners[7], Beam * 0.7f, Material);
	AddBeam(S, A, Corners[2], Corners[4], Beam * 0.7f, Material);
	AddBeam(S, A, Corners[3], Corners[5], Beam * 0.7f, Material);
}

ATextRenderActor* SpawnText(FS40fScene& S, const FString& Text, const FVector& Location,
                            float WorldSize, const FColor& Color, bool bHidden)
{
	UWorld* World = S.World.Get();
	if (World == nullptr)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ATextRenderActor* Actor = World->SpawnActor<ATextRenderActor>(
	    ATextRenderActor::StaticClass(), Location, FRotator::ZeroRotator, Params);
	if (Actor == nullptr)
	{
		return nullptr;
	}
	S.Spawned.Add(Actor);

	UTextRenderComponent* Comp = Actor->GetTextRender();
	Comp->SetText(FText::FromString(Text));
	Comp->SetWorldSize(WorldSize);
	Comp->SetTextRenderColor(Color);
	Comp->SetHorizontalAlignment(EHorizTextAligment::EHTA_Center);
	Comp->SetVerticalAlignment(EVerticalTextAligment::EVRTA_TextCenter);
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Comp->SetCastShadow(false);
	Actor->SetActorHiddenInGame(bHidden);

	if (S.CamApproach != nullptr)
	{
		Actor->SetActorRotation(
		    (S.CamApproach->GetActorLocation() - Location).Rotation());
	}
	return Actor;
}

ACameraActor* SpawnCamera(FS40fScene& S, const FVector& Location, const FVector& LookAt, float Fov)
{
	UWorld* World = S.World.Get();
	if (World == nullptr)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACameraActor* Cam = World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), Location,
	                                                    FRotator::ZeroRotator, Params);
	if (Cam == nullptr)
	{
		return nullptr;
	}
	S.Spawned.Add(Cam);

	UCameraComponent* Camera = Cam->GetCameraComponent();
	Camera->SetFieldOfView(Fov);
	Cam->SetActorRotation((LookAt - Location).Rotation());

	FPostProcessSettings& PP = Camera->PostProcessSettings;
	PP.bOverride_AutoExposureMethod = true;
	PP.AutoExposureMethod = EAutoExposureMethod::AEM_Histogram;
	PP.bOverride_AutoExposureMinBrightness = true;
	PP.AutoExposureMinBrightness = 0.6f;
	PP.bOverride_AutoExposureMaxBrightness = true;
	PP.AutoExposureMaxBrightness = 1.6f;
	PP.bOverride_AutoExposureBias = true;
	PP.AutoExposureBias = 0.35f;
	PP.bOverride_BloomIntensity = true;
	PP.BloomIntensity = 1.2f;
	PP.bOverride_MotionBlurAmount = true;
	PP.MotionBlurAmount = 0.0f;
	PP.bOverride_VignetteIntensity = true;
	PP.VignetteIntensity = 0.22f;
	return Cam;
}

void FaceText(ATextRenderActor* Actor, const FVector& CameraLocation)
{
	if (Actor != nullptr)
	{
		Actor->SetActorRotation((CameraLocation - Actor->GetActorLocation()).Rotation());
	}
}

// ---------------------------------------------------------------------------
// 场景构件
// ---------------------------------------------------------------------------

void BuildStation(FS40fScene& S)
{
	AS40fAssembly* A = SpawnAssembly(S, TEXT("S40fStation"), S.StationCenter);
	S.Station = A;
	if (A == nullptr)
	{
		return;
	}

	// 主桁架（沿 Y 4.4 m）+ 中央枢纽
	AddTrussBox(S, A, FVector::ZeroVector, FVector(180.0f, 2200.0f, 180.0f), 38.0f, S.Assets.Metal);
	AddCylinder(S, A, FVector::ZeroVector, FVector(0, 0, 1), 430.0f, 900.0f, S.Assets.White);
	AddCylinder(S, A, FVector::ZeroVector, FVector(0, 0, 1), 470.0f, 120.0f, S.Assets.Dark);

	// 两个居住舱（沿 X），舱口用金属环 + 自发光窗
	for (int32 Side = -1; Side <= 1; Side += 2)
	{
		const float Y = 1500.0f * static_cast<float>(Side);
		AddCylinder(S, A, FVector(0, Y, 0), FVector(1, 0, 0), 320.0f, 1600.0f, S.Assets.White);
		AddCylinder(S, A, FVector(760, Y, 0), FVector(1, 0, 0), 340.0f, 70.0f, S.Assets.Metal);
		AddCylinder(S, A, FVector(-760, Y, 0), FVector(1, 0, 0), 340.0f, 70.0f, S.Assets.Metal);
		for (int32 Window = 0; Window < 3; ++Window)
		{
			AddSphere(S, A, FVector(-420.0f + 420.0f * static_cast<float>(Window), Y - 300.0f, 60.0f),
			          26.0f, S.Assets.Emissive);
		}
	}

	// 太阳翼：桅杆沿 ±Y，两组薄板面向 ±X（PBR 太阳能板贴图）
	for (int32 Side = -1; Side <= 1; Side += 2)
	{
		const float Sign = static_cast<float>(Side);
		AddCylinder(S, A, FVector(0, Sign * 2900.0f, 0), FVector(0, 1, 0), 38.0f, 1500.0f,
		            S.Assets.Metal);
		for (int32 Row = -1; Row <= 1; Row += 2)
		{
			const float Z = 520.0f * static_cast<float>(Row);
			A->AddPart(S.Assets.Cube, S.Assets.Solar, FVector(0, Sign * 3400.0f, Z),
			           FRotator::ZeroRotator, FVector(0.35f, 12.0f, 8.0f));
		}
		// 端头信标
		AddSphere(S, A, FVector(0, Sign * 3700.0f, 0), 34.0f, S.Assets.Emissive);
	}

	// 散热板（金属面，避免大面积白色板过曝在画面顶部形成白色横幅）
	A->AddPart(S.Assets.Cube, S.Assets.Metal, FVector(-520, 0, 760), FRotator(0, 12, 0),
	           FVector(0.4f, 10.0f, 4.0f));
	A->AddPart(S.Assets.Cube, S.Assets.Metal, FVector(-520, 0, -760), FRotator(0, -12, 0),
	           FVector(0.4f, 10.0f, 4.0f));

	// 对接口（面向 -X，停靠平台的补给船）
	AddCylinder(S, A, FVector(-560, 0, 0), FVector(-1, 0, 0), 260.0f, 260.0f, S.Assets.Metal);
	AddEmissiveRing(S, A, FVector(-700, 0, 0), FVector(-1, 0, 0), 240.0f, 10, 40.0f, 5.0f);
}

void BuildPlatform(FS40fScene& S)
{
	AS40fAssembly* A = SpawnAssembly(S, TEXT("S40fPlatform"), S.PlatformCenter);
	S.Platform = A;
	if (A == nullptr)
	{
		return;
	}

	// 主体桁架 2.4 m(X) × 3 m(Y) × 1.2 m(Z)
	AddTrussBox(S, A, FVector::ZeroVector, FVector(1200.0f, 1500.0f, 600.0f), 58.0f,
	            S.Assets.Metal);

	// 甲板（沿 Y 铺板）
	for (int32 Slat = -2; Slat <= 2; ++Slat)
	{
		A->AddPart(S.Assets.Cube, S.Assets.Metal,
		           FVector(0, 620.0f * static_cast<float>(Slat), 640.0f), FRotator::ZeroRotator,
		           FVector(23.0f, 5.4f, 0.5f));
	}

	// 四条着陆腿 + 脚垫
	for (int32 X = -1; X <= 1; X += 2)
	{
		for (int32 Y = -1; Y <= 1; Y += 2)
		{
			const FVector Foot(1100.0f * static_cast<float>(X), 1400.0f * static_cast<float>(Y), 0);
			AddCylinder(S, A, Foot + FVector(0, 0, -300.0f), FVector(0, 0, 1), 85.0f, 1000.0f,
			            S.Assets.Dark);
			A->AddPart(S.Assets.Cube, S.Assets.Dark, Foot + FVector(0, 0, -820.0f),
			           FRotator::ZeroRotator, FVector(2.6f, 2.6f, 0.4f));
		}
	}

	// 捕获环（平台本地 -X 面），16 个自发光块 + 4 片导向瓣
	const FVector RingCenter(S40fDockRingX, 0, 0);
	AddEmissiveRing(S, A, RingCenter, FVector(-1, 0, 0), 250.0f, 16, 55.0f, 6.0f);
	AddCylinder(S, A, RingCenter + FVector(-30, 0, 0), FVector(-1, 0, 0), 300.0f, 80.0f,
	            S.Assets.Dark);
	for (int32 Petal = 0; Petal < 4; ++Petal)
	{
		const float Angle = 2.0f * PI * static_cast<float>(Petal) / 4.0f + PI / 4.0f;
		A->AddPart(S.Assets.Cube, S.Assets.Metal,
		           RingCenter + FVector(-40, FMath::Cos(Angle) * 330.0f,
		                                FMath::Sin(Angle) * 330.0f),
		           FRotator(0, FMath::RadiansToDegrees(Angle), 0), FVector(0.9f, 0.3f, 0.5f));
	}

	// 机械臂：基座 → 大臂 → 小臂 → 三指爪（停在平台左前角，锁定后可探到箭鼻）
	const FVector Base(-1000, -900, 700);
	AddCylinder(S, A, Base, FVector(0, 0, 1), 130.0f, 240.0f, S.Assets.Dark);
	const FVector Joint1(-1350, -620, 980);
	const FVector Joint2(-1520, -180, 620);
	AddBeam(S, A, Base + FVector(0, 0, 120), Joint1, 120.0f, S.Assets.White);
	AddSphere(S, A, Joint1, 110.0f, S.Assets.Dark);
	AddBeam(S, A, Joint1, Joint2, 100.0f, S.Assets.White);
	AddSphere(S, A, Joint2, 90.0f, S.Assets.Dark);
	for (int32 Finger = -1; Finger <= 1; ++Finger)
	{
		const FVector Tip = Joint2 + FVector(-220.0f, 90.0f * static_cast<float>(Finger), 80.0f);
		AddBeam(S, A, Joint2, Tip, 45.0f, S.Assets.Metal);
	}
	AddEmissiveRing(S, A, Joint2 + FVector(-40, 0, 0), FVector(-1, 0, 0), 70.0f, 6, 22.0f, 4.0f);

	// 平台探照灯
	for (int32 Y = -1; Y <= 1; Y += 2)
	{
		AddSphere(S, A, FVector(600, 900.0f * static_cast<float>(Y), 900), 34.0f,
		          S.Assets.Emissive);
	}
}

void BuildRocket(FS40fScene& S)
{
	AS40fAssembly* A = SpawnAssembly(S, TEXT("S40fRocket"), S.Origin);
	S.Rocket = A;
	if (A == nullptr)
	{
		return;
	}

	// 箭体 + 整流罩 + 对接探杆
	AddCylinder(S, A, FVector::ZeroVector, FVector(1, 0, 0), 200.0f, 1400.0f, S.Assets.White);
	AddCone(S, A, FVector(1050, 0, 0), FVector(1, 0, 0), 200.0f, 700.0f, S.Assets.White);
	AddCylinder(S, A, FVector(1550, 0, 0), FVector(1, 0, 0), 52.0f, 500.0f, S.Assets.Metal);

	// 捕获环（探杆根部一圈自发光，锁定变绿）
	AddCylinder(S, A, FVector(1320, 0, 0), FVector(1, 0, 0), 235.0f, 90.0f, S.Assets.Metal);
	AddEmissiveRing(S, A, FVector(1730, 0, 0), FVector(1, 0, 0), 205.0f, 12, 42.0f, 5.0f);

	// 尾喷管
	AddCone(S, A, FVector(-950, 0, 0), FVector(-1, 0, 0), 220.0f, 500.0f, S.Assets.Dark);
	AddCylinder(S, A, FVector(-720, 0, 0), FVector(1, 0, 0), 240.0f, 120.0f, S.Assets.Dark);

	// 四片尾翼（Roll 绕 X 轴分布）
	for (int32 Fin = 0; Fin < 4; ++Fin)
	{
		const float Angle = 45.0f + 90.0f * static_cast<float>(Fin);
		const float Rad = FMath::DegreesToRadians(Angle);
		A->AddPart(S.Assets.Cube, S.Assets.Dark,
		           FVector(-620, FMath::Cos(Rad) * 330.0f, FMath::Sin(Rad) * 330.0f),
		           FRotator(0, 0, Angle), FVector(4.2f, 5.0f, 0.3f));
	}

	// 舷窗（-Y 侧，接近镜头能看见）
	for (int32 Window = 0; Window < 3; ++Window)
	{
		A->AddPart(S.Assets.Cube, S.Assets.Emissive,
		           FVector(-320.0f + 300.0f * static_cast<float>(Window), -178.0f, 40.0f),
		           FRotator::ZeroRotator, FVector(0.9f, 0.35f, 0.6f));
	}

	// RCS：前/后各 4 个喷口，喷焰用自发光锥（Attitude 阶段显示）
	for (int32 Ring = 0; Ring < 2; ++Ring)
	{
		const float X = Ring == 0 ? 520.0f : -600.0f;
		for (int32 Pod = 0; Pod < 4; ++Pod)
		{
			const float Angle = 2.0f * PI * static_cast<float>(Pod) / 4.0f;
			const FVector Out(FMath::Cos(Angle), FMath::Sin(Angle), 0);
			const FVector PodCenter = FVector(X, 0, 0) + Out * 225.0f;
			AddCylinder(S, A, PodCenter, Out, 55.0f, 90.0f, S.Assets.Dark);
			const FVector PlumeCenter = PodCenter + Out * 150.0f;
			UStaticMeshComponent* Plume =
			    A->AddPart(S.Assets.Cone, S.Assets.Emissive, PlumeCenter, Out.Rotation(),
			               FVector(1.1f, 1.1f, 2.0f));
			if (Plume != nullptr)
			{
				UMaterialInstanceDynamic* Mid =
				    UMaterialInstanceDynamic::Create(S.Assets.Emissive, Plume);
				if (Mid != nullptr)
				{
					SetGlow(Mid, FLinearColor(0.4f, 0.75f, 1.0f), 12.0f);
					Plume->SetMaterial(0, Mid);
				}
				Plume->SetVisibility(false);
				S.Plumes.Add(Plume);
			}
		}
	}
}

void BuildEarth(FS40fScene& S)
{
	// 地球本体
	S.Earth = SpawnAssembly(S, TEXT("S40fEarth"), S.PlanetCenter);
	if (S.Earth != nullptr)
	{
		AddSphere(S, S.Earth, FVector::ZeroVector, S40fPlanetRadius, S.Assets.Earth);
	}

	// 云层（比地表大 1.2%）
	S.Clouds = SpawnAssembly(S, TEXT("S40fClouds"), S.PlanetCenter);
	if (S.Clouds != nullptr)
	{
		UStaticMeshComponent* Shell = S.Clouds->AddPart(
		    S.Assets.Sphere, S.Assets.Clouds, FVector::ZeroVector, FRotator::ZeroRotator,
		    FVector(S40fPlanetRadius * 1.012f / 50.0f));
		if (Shell != nullptr)
		{
			Shell->SetCastShadow(false);
		}
	}

	// 大气 Fresnel 壳（比云层再大 3%，附加混合）
	S.Atmosphere = SpawnAssembly(S, TEXT("S40fAtmosphere"), S.PlanetCenter);
	if (S.Atmosphere != nullptr)
	{
		UStaticMeshComponent* Shell = S.Atmosphere->AddPart(
		    S.Assets.Sphere, S.Assets.Atmosphere, FVector::ZeroVector, FRotator::ZeroRotator,
		    FVector(S40fPlanetRadius * 1.045f / 50.0f));
		if (Shell != nullptr)
		{
			Shell->SetCastShadow(false);
		}
	}
}

void BuildStars(FS40fScene& S)
{
	S.Stars = SpawnAssembly(S, TEXT("S40fStars"), S.Origin, FRotator(50.0f, 0.0f, 0.0f));
	if (S.Stars == nullptr)
	{
		return;
	}
	UStaticMeshComponent* Shell =
	    S.Stars->AddPart(S.Assets.Sphere, S.Assets.Stars, FVector::ZeroVector,
	                     FRotator::ZeroRotator, FVector(S40fStarRadius / 50.0f));
	if (Shell != nullptr)
	{
		Shell->SetCastShadow(false);
		Shell->SetReceivesDecals(false);
		Shell->bAffectDistanceFieldLighting = false;
	}
}

void BuildLighting(FS40fScene& S)
{
	UWorld* World = S.World.Get();
	if (World == nullptr)
	{
		return;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	// 太阳：方向从镜头一侧照向地球与空间站；旋转只决定方向，位置无所谓。
	ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(
	    ADirectionalLight::StaticClass(), S.Origin + FVector(0, 0, 5000),
	    FRotator(-18.0f, 28.0f, 0.0f), Params);
	if (Sun != nullptr)
	{
		S.Spawned.Add(Sun);
		ULightComponent* Light = Sun->GetLightComponent();
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetIntensity(5.0f);
		Light->SetLightColor(FLinearColor(1.0f, 0.96f, 0.9f));
		Light->SetCastShadows(true);
	}

	// 地球夜面/火箭背面的冷色补光，避免剪影全黑。
	ADirectionalLight* Fill = World->SpawnActor<ADirectionalLight>(
	    ADirectionalLight::StaticClass(), S.Origin + FVector(0, 0, 5000),
	    FRotator(35.0f, 205.0f, 0.0f), Params);
	if (Fill != nullptr)
	{
		S.Spawned.Add(Fill);
		ULightComponent* Light = Fill->GetLightComponent();
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetIntensity(1.1f);
		Light->SetLightColor(FLinearColor(0.35f, 0.5f, 0.9f));
		Light->SetCastShadows(false);
	}
}

void BuildTexts(FS40fScene& S)
{
	S.DistanceText = SpawnText(S, TEXT("APPROACH  00.0 m"), S.Origin + FVector(0, -600, 700),
	                           74.0f, FColor(120, 235, 255), false);
	S.PlatformLabel = SpawnText(S, TEXT("ORBITAL WORK PLATFORM"),
	                            S.PlatformCenter + FVector(-200, 0, 1080), 62.0f,
	                            FColor(210, 225, 240), false);
	S.StationLabel = SpawnText(S, TEXT("SOLAR STATION"),
	                           S.StationCenter + FVector(0, 0, 1500), 56.0f,
	                           FColor(180, 200, 220), false);
	S.PromptText = SpawnText(S, TEXT("DOCKING COMPLETE"),
	                         S.DockRing + FVector(-1500.0f, 0, 1150.0f), 120.0f,
	                         FColor(90, 255, 140), true);
	S.SubPromptText = SpawnText(S, TEXT("CAPTURE RING LOCKED - PLATFORM SECURED"),
	                            S.DockRing + FVector(-1500.0f, 0, 880.0f), 54.0f,
	                            FColor(160, 255, 200), true);
}

void TeardownScene()
{
	FS40fScene& S = Scene();
	if (UWorld* World = S.World.Get())
	{
		for (AActor* Actor : S.Spawned)
		{
			if (IsValid(Actor))
			{
				Actor->Destroy();
			}
		}
		if (S.PrevViewTarget != nullptr && IsValid(S.PrevViewTarget))
		{
			if (APlayerController* PC = World->GetFirstPlayerController())
			{
				PC->SetViewTarget(S.PrevViewTarget);
			}
		}
	}
	S = FS40fScene();
}

bool BuildScene(UWorld* World, FString& OutError)
{
	TeardownScene();
	FS40fScene& S = Scene();
	S.World = World;
	S.Origin = FVector(0, 0, S40fOriginZ);
	S.PlatformCenter = S.Origin + FVector(S40fPlatformX, 0, 0);
	S.DockRing = S.PlatformCenter + FVector(S40fDockRingX, 0, 0);
	S.PlanetCenter = S.Origin + FVector(300000.0f, -60000.0f, -170000.0f);
	S.StationCenter = S.Origin + FVector(9800.0f, 0, 2900.0f);

	FS40fAssets& A = S.Assets;
	A.Cube = LoadBasicShape(TEXT("Cube"));
	A.Cylinder = LoadBasicShape(TEXT("Cylinder"));
	A.Cone = LoadBasicShape(TEXT("Cone"));
	A.Sphere = LoadBasicShape(TEXT("Sphere"));
	A.Stars = LoadMaterial(TEXT("M_S40f_Stars"));
	A.Earth = LoadMaterial(TEXT("M_S40f_Earth"));
	A.Clouds = LoadMaterial(TEXT("M_S40f_Clouds"));
	A.Atmosphere = LoadMaterial(TEXT("M_S40f_Atmosphere"));
	A.Metal = LoadMaterial(TEXT("M_S40f_Metal"));
	A.Solar = LoadMaterial(TEXT("M_S40f_Solar"));
	A.White = LoadMaterial(TEXT("M_S40f_White"));
	A.Dark = LoadMaterial(TEXT("M_S40f_Dark"));
	A.Emissive = LoadMaterial(TEXT("M_S40f_Emissive"));

	TArray<FString> Missing;
	if (A.Cube == nullptr) Missing.Add(TEXT("Cube"));
	if (A.Cylinder == nullptr) Missing.Add(TEXT("Cylinder"));
	if (A.Cone == nullptr) Missing.Add(TEXT("Cone"));
	if (A.Sphere == nullptr) Missing.Add(TEXT("Sphere"));
	if (A.Stars == nullptr) Missing.Add(TEXT("M_S40f_Stars"));
	if (A.Earth == nullptr) Missing.Add(TEXT("M_S40f_Earth"));
	if (A.Clouds == nullptr) Missing.Add(TEXT("M_S40f_Clouds"));
	if (A.Atmosphere == nullptr) Missing.Add(TEXT("M_S40f_Atmosphere"));
	if (A.Metal == nullptr) Missing.Add(TEXT("M_S40f_Metal"));
	if (A.Solar == nullptr) Missing.Add(TEXT("M_S40f_Solar"));
	if (A.White == nullptr) Missing.Add(TEXT("M_S40f_White"));
	if (A.Dark == nullptr) Missing.Add(TEXT("M_S40f_Dark"));
	if (A.Emissive == nullptr) Missing.Add(TEXT("M_S40f_Emissive"));
	if (Missing.Num() > 0)
	{
		OutError = FString::Printf(TEXT("missing assets: %s"), *FString::Join(Missing, TEXT(",")));
		return false;
	}

	// 镜头先于文字生成（文字要朝向镜头）。
	S.CamApproach = SpawnCamera(S, S.Origin + FVector(-3600, -3100, 1500),
	                            S.Origin + FVector(2600, 0, 350), 55.0f);
	S.CamOrbit = SpawnCamera(S, S.PlatformCenter + FVector(-5200, -4200, 700),
	                         S.PlatformCenter + FVector(-1260, 0, 150), 55.0f);
	if (S.CamApproach == nullptr || S.CamOrbit == nullptr)
	{
		OutError = TEXT("camera spawn failed");
		return false;
	}

	BuildStars(S);
	BuildEarth(S);
	BuildStation(S);
	BuildPlatform(S);
	BuildRocket(S);
	BuildLighting(S);
	BuildTexts(S);

	if (APlayerController* PC = World->GetFirstPlayerController())
	{
		S.PrevViewTarget = PC->GetViewTarget();
	}

	S.bBuilt = true;
	UE_LOG(LogWorldS40f, Display, TEXT("[S40F][BUILD] origin=(%.0f,%.0f,%.0f) actors=%d platform=(%.0f,%.0f,%.0f) dock=(%.0f,%.0f,%.0f) planet_r=%.0f star_r=%.0f"),
	       S.Origin.X, S.Origin.Y, S.Origin.Z, S.Spawned.Num(),
	       S.PlatformCenter.X, S.PlatformCenter.Y, S.PlatformCenter.Z,
	       S.DockRing.X, S.DockRing.Y, S.DockRing.Z,
	       S40fPlanetRadius, S40fStarRadius);
	return true;
}

// ---------------------------------------------------------------------------
// 停靠状态（S23 SpaceWorld，复用 OrbitCore 的三格进度）
// ---------------------------------------------------------------------------

bool WriteDockPhase(UWorld* World, World::Space::S40f::DockingPhase Phase, FString& OutError)
{
	UFactorySpaceSubsystem* Subsystem = World != nullptr
	                                       ? World->GetSubsystem<UFactorySpaceSubsystem>()
	                                       : nullptr;
	if (Subsystem == nullptr)
	{
		OutError = TEXT("UFactorySpaceSubsystem not found");
		return false;
	}
	FString SceneError;
	if (!Subsystem->EnsureScene(&SceneError))
	{
		OutError = FString::Printf(TEXT("space scene not ready: %s"), *SceneError);
		return false;
	}

	World::Space::SpaceWorld& Space = Subsystem->GetSpaceWorldMutable();
	const char* DockError = nullptr;
	if (!World::Space::S40f::SetDockingPhase(Space, Subsystem->GetSceneIds().OrbitCore, Phase,
	                                         &DockError))
	{
		OutError = FString::Printf(TEXT("SetDockingPhase failed: %s"),
		                           DockError != nullptr ? UTF8_TO_TCHAR(DockError)
		                                                : TEXT("unknown"));
		return false;
	}

	const World::Space::S40f::DockingStatus Status =
	    World::Space::S40f::ReadDockingStatus(Space, Subsystem->GetSceneIds().OrbitCore);
	UE_LOG(LogWorldS40f, Display,
	       TEXT("[S40F][DOCK] node=%d phase=%s progress=%d/%d completed=%d checksum=%016llx"),
	       static_cast<int32>(Status.Node), UTF8_TO_TCHAR(World::Space::S40f::DockingPhaseKey(Status.Phase)),
	       Status.Progress, Status.ProgressTarget, Status.bCompleted ? 1 : 0,
	       static_cast<unsigned long long>(Space.Checksum()));
	return true;
}

// ---------------------------------------------------------------------------
// 对接序列
// ---------------------------------------------------------------------------

void SetPlumesVisible(FS40fScene& S, bool bVisible)
{
	for (TWeakObjectPtr<UStaticMeshComponent>& Plume : S.Plumes)
	{
		if (UStaticMeshComponent* Comp = Plume.Get())
		{
			Comp->SetVisibility(bVisible);
		}
	}
}

void UpdateReadouts(FS40fScene& S, const FVector& CameraLocation)
{
	const float DistanceMeters = S.LastDistanceCm / 100.0f;
	if (S.DistanceText != nullptr)
	{
		S.DistanceText->GetTextRender()->SetText(FText::FromString(
		    FString::Printf(TEXT("RANGE  %05.1f m"), DistanceMeters)));
		if (S.Rocket != nullptr)
		{
			S.DistanceText->SetActorLocation(S.Rocket->GetActorLocation() +
			                                 FVector(-200, -760, 760));
		}
	}
	FaceText(S.DistanceText, CameraLocation);
	FaceText(S.PlatformLabel, CameraLocation);
	FaceText(S.StationLabel, CameraLocation);
	FaceText(S.PromptText, CameraLocation);
	FaceText(S.SubPromptText, CameraLocation);
}

void AnimateRocket(FS40fScene& S, double T)
{
	if (S.Rocket == nullptr)
	{
		return;
	}

	const FVector Dock = S.DockRing;
	const FVector Start = S.Origin;
	const FVector RocketFwd(S40fRocketNose, 0, 0);

	const FVector ContactCenter = Dock - FVector(S40fRocketNose + 6.0f, 0, 0);
	const FVector PreDockCenter = Dock - FVector(S40fRocketNose + 130.0f, 0, 0);

	FVector Position = Start;
	FRotator Rotation = FRotator::ZeroRotator;

	if (T < 2.2)
	{
		const float Alpha =
		    FMath::InterpEaseInOut(0.0f, 1.0f, static_cast<float>(T / 2.2), 1.8f);
		Position = FMath::Lerp(Start, PreDockCenter, Alpha);
	}
	else if (T < 3.8)
	{
		const float U = FMath::Clamp(static_cast<float>((T - 2.2) / 1.6), 0.0f, 1.0f);
		Position = FMath::Lerp(PreDockCenter, ContactCenter + FVector(24, 0, 0), U);
		Rotation.Yaw = 4.0f * FMath::Sin(U * PI * 2.0f) * (1.0f - U);
		Rotation.Roll = 2.5f * FMath::Sin(U * PI * 3.0f) * (1.0f - U);
	}
	else if (T < 5.0)
	{
		const float U = FMath::Clamp(static_cast<float>((T - 3.8) / 1.2), 0.0f, 1.0f);
		Position = FMath::Lerp(ContactCenter + FVector(24, 0, 0), ContactCenter, U);
	}
	else
	{
		Position = Dock - FVector(S40fRocketNose, 0, 0);
	}

	S.Rocket->SetActorLocationAndRotation(Position, Rotation);

	const FVector NoseWorld = Position + Rotation.RotateVector(RocketFwd);
	S.LastDistanceCm = FMath::Max(0.0f, static_cast<float>((Dock - NoseWorld).Size()));

	SetPlumesVisible(S, T >= 2.2 && T < 3.9);
}

void AnimateOrbitCamera(FS40fScene& S, double T)
{
	if (S.CamOrbit == nullptr)
	{
		return;
	}
	const float Angle = FMath::DegreesToRadians(205.0f + static_cast<float>(FMath::Max(0.0, T - 5.0)) * 8.0f);
	const FVector LookAt = S.DockRing + FVector(0, 0, 150.0f);
	const FVector Position = S.PlatformCenter + FVector(FMath::Cos(Angle) * 6000.0f,
	                                                    FMath::Sin(Angle) * 6000.0f, 800.0f);
	S.CamOrbit->SetActorLocation(Position);
	S.CamOrbit->SetActorRotation((LookAt - Position).Rotation());
}

void ApplyLockedLook(FS40fScene& S)
{
	if (S.PromptText != nullptr)
	{
		S.PromptText->SetActorHiddenInGame(false);
	}
	if (S.SubPromptText != nullptr)
	{
		S.SubPromptText->SetActorHiddenInGame(false);
	}
	S.bPromptVisible = true;

	for (TWeakObjectPtr<UMaterialInstanceDynamic>& Mid : S.GlowMids)
	{
		if (UMaterialInstanceDynamic* Material = Mid.Get())
		{
			SetGlow(Material, FLinearColor(0.16f, 1.0f, 0.45f), 14.0f);
		}
	}
	if (GEngine != nullptr)
	{
		GEngine->AddOnScreenDebugMessage(-1, 8.0f, FColor::Green,
		                                 TEXT("S40F: DOCKING COMPLETE - PLATFORM SECURED"));
	}
}

// ---------------------------------------------------------------------------
// 截图 / 状态
// ---------------------------------------------------------------------------

void TakeShot(const FString& Name)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"),
	                                         S40fScreenshotSubdir);
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, false, false);
	UE_LOG(LogWorldS40f, Display, TEXT("[S40F][SHOT] requested %s"), *Path);
}

FString CurrentPhaseKey()
{
	FS40fScene& S = Scene();
	if (UWorld* World = S.World.Get())
	{
		if (UFactorySpaceSubsystem* Subsystem = World->GetSubsystem<UFactorySpaceSubsystem>())
		{
			const World::Space::S40f::DockingStatus Status =
			    World::Space::S40f::ReadDockingStatus(Subsystem->GetSpaceWorld(),
			                                          Subsystem->GetSceneIds().OrbitCore);
			return UTF8_TO_TCHAR(World::Space::S40f::DockingPhaseKey(Status.Phase));
		}
	}
	return TEXT("unknown");
}

struct FS40fRun
{
	TWeakObjectPtr<UWorld> World;
	FString Mode = TEXT("run");
	bool bAutoQuit = true;
	bool bCameraReady = false;
	bool bFailed = false;
	bool bShot1 = false;
	bool bShot2 = false;
	int32 Step = 0;
	double StartSeconds = 0.0;
	double SequenceStart = 0.0;
};

TSharedPtr<FS40fRun> GRun;
FTSTicker::FDelegateHandle GRunTicker;

bool TickRun(float DeltaSeconds)
{
	(void)DeltaSeconds;
	if (!GRun.IsValid())
	{
		return false;
	}
	UWorld* World = GRun->World.Get();
	FS40fScene& S = Scene();
	if (World == nullptr || !S.bBuilt)
	{
		GRun.Reset();
		return false;
	}

	const double Now = FPlatformTime::Seconds();

	if (!GRun->bCameraReady)
	{
		APlayerController* PC = World->GetFirstPlayerController();
		if (PC == nullptr || GEngine == nullptr || GEngine->GameViewport == nullptr)
		{
			if (Now - GRun->StartSeconds > 25.0)
			{
				UE_LOG(LogWorldS40f, Error, TEXT("[S40F][RUN] no player controller/viewport"));
				GRun.Reset();
				return false;
			}
			return true;
		}
		PC->SetViewTarget(S.CamApproach);
		GRun->SequenceStart = Now;
		GRun->bCameraReady = true;

		FString Error;
		if (!WriteDockPhase(World, World::Space::S40f::DockingPhase::Approach, Error))
		{
			GRun->bFailed = true;
			UE_LOG(LogWorldS40f, Error, TEXT("[S40F][DOCK] approach write failed: %s"), *Error);
		}
		UE_LOG(LogWorldS40f, Display,
		       TEXT("[S40F][RUN] camera=approach mode=%s range_m=%.1f phase=%s"),
		       *GRun->Mode, S.LastDistanceCm / 100.0f, *CurrentPhaseKey());
		return true;
	}

	const double T = Now - GRun->SequenceStart;
	AnimateRocket(S, T);

	const FVector ActiveCamera =
	    (T >= 5.0 && S.CamOrbit != nullptr) ? S.CamOrbit->GetActorLocation()
	                                        : S.CamApproach->GetActorLocation();
	UpdateReadouts(S, ActiveCamera);

	// 截图 1：接近中的火箭（地球弧面为背景）
	if (!GRun->bShot1 && T >= 1.3 && GRun->Mode != TEXT("accept"))
	{
		GRun->bShot1 = true;
		TakeShot(TEXT("S40F_01_rocket_approach"));
		UE_LOG(LogWorldS40f, Display,
		       TEXT("[S40F][SHOT] 01 approach range_m=%.1f phase=%s t=%.1fs"),
		       S.LastDistanceCm / 100.0f, *CurrentPhaseKey(), T);
	}

	if (GRun->Step == 0 && T >= 2.2)
	{
		GRun->Step = 1;
		FString Error;
		if (!WriteDockPhase(World, World::Space::S40f::DockingPhase::Attitude, Error))
		{
			GRun->bFailed = true;
			UE_LOG(LogWorldS40f, Error, TEXT("[S40F][DOCK] attitude write failed: %s"), *Error);
		}
		UE_LOG(LogWorldS40f, Display,
		       TEXT("[S40F][PHASE] attitude range_m=%.1f phase=%s elapsed_s=%.1f"),
		       S.LastDistanceCm / 100.0f, *CurrentPhaseKey(), T);
	}

	if (GRun->Step == 1 && T >= 3.8)
	{
		GRun->Step = 2;
		FString Error;
		if (!WriteDockPhase(World, World::Space::S40f::DockingPhase::Contact, Error))
		{
			GRun->bFailed = true;
			UE_LOG(LogWorldS40f, Error, TEXT("[S40F][DOCK] contact write failed: %s"), *Error);
		}
		UE_LOG(LogWorldS40f, Display,
		       TEXT("[S40F][PHASE] contact range_m=%.1f phase=%s elapsed_s=%.1f"),
		       S.LastDistanceCm / 100.0f, *CurrentPhaseKey(), T);
	}

	if (GRun->Step == 2 && T >= 5.0)
	{
		GRun->Step = 3;
		FString Error;
		if (!WriteDockPhase(World, World::Space::S40f::DockingPhase::Locked, Error))
		{
			GRun->bFailed = true;
			UE_LOG(LogWorldS40f, Error, TEXT("[S40F][DOCK] locked write failed: %s"), *Error);
		}
		ApplyLockedLook(S);
		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			PC->SetViewTarget(S.CamOrbit);
		}
		UE_LOG(LogWorldS40f, Display,
		       TEXT("[S40F][PHASE] locked range_m=%.1f phase=%s elapsed_s=%.1f camera=orbit"),
		       S.LastDistanceCm / 100.0f, *CurrentPhaseKey(), T);
	}

	if (!GRun->bShot2 && T >= 6.4 && GRun->Mode != TEXT("accept"))
	{
		GRun->bShot2 = true;
		TakeShot(TEXT("S40F_02_docked_platform"));
		UE_LOG(LogWorldS40f, Display,
		       TEXT("[S40F][SHOT] 02 locked range_m=%.1f phase=%s t=%.1fs"),
		       S.LastDistanceCm / 100.0f, *CurrentPhaseKey(), T);
	}

	if (GRun->Step == 3 && T >= 7.4)
	{
		GRun->Step = 4;
		const bool bDocked = CurrentPhaseKey() == TEXT("locked");
		UE_LOG(LogWorldS40f, Display,
		       TEXT("[S40F][ACCEPT] scene=built docking=%s range_m=%.1f elapsed_s=%.1f "
		            "shots=%d%d failed=%d"),
		       bDocked ? TEXT("locked") : *CurrentPhaseKey(), S.LastDistanceCm / 100.0f, T,
		       GRun->bShot1 ? 1 : 0, GRun->bShot2 ? 1 : 0, GRun->bFailed ? 1 : 0);

		const bool bOk = bDocked && !GRun->bFailed;
		const bool bQuit = GRun->bAutoQuit && (GRun->Mode == TEXT("shot") ||
		                                       GRun->Mode == TEXT("accept"));
		GRun.Reset();
		if (GRunTicker.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(GRunTicker);
			GRunTicker.Reset();
		}
		if (bQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExitWithStatus(true, bOk ? 0 : 2, TEXT("world.s40f"));
		}
		return false;
	}

	return true;
}

void PrintStatus()
{
	FS40fScene& S = Scene();
	FString Error;
	FString Line = FString::Printf(
	    TEXT("[S40F][STATUS] scene=%s range_m=%.1f phase=%s docking_node=1 progress="),
	    S.bBuilt ? TEXT("built") : TEXT("not-built"), S.LastDistanceCm / 100.0f,
	    *CurrentPhaseKey());
	if (UWorld* World = S.World.Get())
	{
		if (UFactorySpaceSubsystem* Subsystem = World->GetSubsystem<UFactorySpaceSubsystem>())
		{
			const World::Space::S40f::DockingStatus Status =
			    World::Space::S40f::ReadDockingStatus(Subsystem->GetSpaceWorld(),
			                                          Subsystem->GetSceneIds().OrbitCore);
			Line += FString::Printf(TEXT("%d/%d completed=%d checksum=%016llx"),
			                        Status.Progress, Status.ProgressTarget,
			                        Status.bCompleted ? 1 : 0,
			                        static_cast<unsigned long long>(
			                            Subsystem->GetSpaceWorld().Checksum()));
		}
	}
	UE_LOG(LogWorldS40f, Display, TEXT("%s"), *Line);
	if (GEngine != nullptr)
	{
		GEngine->AddOnScreenDebugMessage(-1, 6.0f, FColor::Cyan, Line);
	}
}

void StartRun(const TArray<FString>& Args, UWorld* World)
{
	const FString Mode = Args.Num() >= 1 ? Args[0].ToLower() : TEXT("run");
	if (Mode != TEXT("run") && Mode != TEXT("shot") && Mode != TEXT("accept"))
	{
		UE_LOG(LogWorldS40f, Warning,
		       TEXT("[S40F] unknown mode '%s' (use run|shot|accept|status|reset)"), *Mode);
		return;
	}

	FString Error;
	if (!BuildScene(World, Error))
	{
		UE_LOG(LogWorldS40f, Error, TEXT("[S40F][BUILD] failed: %s"), *Error);
		return;
	}

	TSharedPtr<FS40fRun> Run = MakeShared<FS40fRun>();
	Run->World = World;
	Run->Mode = Mode;
	Run->bAutoQuit = Args.Num() < 2 || Args[1] != TEXT("0");
	Run->StartSeconds = FPlatformTime::Seconds();
	GRun = Run;

	if (GRunTicker.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(GRunTicker);
	}
	GRunTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickRun), 0.05f);
	UE_LOG(LogWorldS40f, Display, TEXT("[S40F][RUN] armed mode=%s autoQuit=%d"), *Mode,
	       Run->bAutoQuit ? 1 : 0);
}

} // namespace

// ---------------------------------------------------------------------------
// world.s40f
// ---------------------------------------------------------------------------

static FAutoConsoleCommandWithWorldAndArgs GWorldS40fCommand(
    TEXT("world.s40f"),
    TEXT("S40f: build the orbital work-platform scene, run the docking sequence and print "
         "range/docking state/elapsed time. Usage: world.s40f [run|shot|accept|status|reset] "
         "[AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                UE_LOG(LogWorldS40f, Error, TEXT("[S40F] no world"));
                return;
            }
            const FString Mode = Args.Num() >= 1 ? Args[0].ToLower() : TEXT("run");
            if (Mode == TEXT("status"))
            {
                PrintStatus();
                return;
            }
            if (Mode == TEXT("reset"))
            {
                TeardownScene();
                UE_LOG(LogWorldS40f, Display, TEXT("[S40F][RESET] scene torn down"));
                return;
            }
            StartRun(Args, World);
        }));
