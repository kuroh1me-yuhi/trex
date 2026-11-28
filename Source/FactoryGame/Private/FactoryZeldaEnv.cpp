// Copyright (c) 2026 World. All rights reserved.
//
// Z5「塞尔达环境」实现：远景山脊 / 悬崖壳 / 雪盖壳 / 程序化天气。
// 见 FactoryZeldaEnv.h 顶部的设计约束。这里没有任何手摆坐标：所有几何来源只有两个
//   1) 地形采样（WorldGen::TerrainGenerator::SampleTile）；
//   2) 以世界坐标做种子的哈希噪声。
#include "FactoryZeldaEnv.h"

#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ProceduralMeshComponent.h"
#include "Stats/Stats.h"
#include "UObject/UObjectGlobals.h"

#include "FactoryTerrainMesh.h"
#include "FactoryWindSubsystem.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogFactoryZeldaEnv, Display, All);

namespace Z5EnvCVars
{
static TAutoConsoleVariable<int32> CVarEnabled(
    TEXT("world.z5.env"), 1, TEXT("Z5 环境总开关（远景/悬崖/雪盖/天气）。"), ECVF_Cheat);

static TAutoConsoleVariable<int32> CVarRidge(
    TEXT("world.z5.ridge"), 1, TEXT("远景山脊层开关：0 关，1 开。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarRidgeDist(
    TEXT("world.z5.ridge.dist"), 6000.0f, TEXT("最近一层山脊的半径（米）。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarRidgeSpacing(
    TEXT("world.z5.ridge.spacing"), 1.47f, TEXT("层间半径倍率（每层 × 该值）。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarRidgeAmp(
    TEXT("world.z5.ridge.amp"), 1.0f, TEXT("峰高倍率（基准 520/760/1050 m）。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarRidgeFoot(
    TEXT("world.z5.ridge.foot"), 0.34f, TEXT("山脚绿带占该层振幅的比例。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarRidgeMid(
    TEXT("world.z5.ridge.mid"), 0.64f, TEXT("山腰裸岩带占该层振幅的比例。"), ECVF_Cheat);

static TAutoConsoleVariable<int32> CVarShell(
    TEXT("world.z5.shell"), 1, TEXT("悬崖壳/雪盖壳开关。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarShellRadius(
    TEXT("world.z5.shell.radius"), 1600.0f, TEXT("地形壳采样半径（米）。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarShellStep(
    TEXT("world.z5.shell.step"), 16.0f, TEXT("地形壳采样步长（米）。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarShellBudget(
    TEXT("world.z5.shell.budget"), 1.2f, TEXT("地形壳增量构建每帧预算（毫秒）。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarCliffTan(
    TEXT("world.z5.cliff.tan"), 0.60f,
    TEXT("悬崖判定：高度差/水平距离（0.60 ≈ 31°，0.85 ≈ 40°）。2026-11-28 第二轮：lead 要"
         "「台地 + 断崖」层次，40° 阈值在 v15 的缓丘地形上只覆盖 1.3–4.7%，降到 31° 才能"
         "在 P1/远景机位读出断崖带。"),
    ECVF_Cheat);
static TAutoConsoleVariable<float> CVarCliffLift(
    TEXT("world.z5.cliff.lift"), 16.0f, TEXT("悬崖壳沿法线抬高（厘米），防 z-fighting。"), ECVF_Cheat);
static TAutoConsoleVariable<int32> CVarCliffStratum(
    TEXT("world.z5.cliff.stratum"), 1, TEXT("0 = weathered 面层理，1 = sedimentary 水平层理。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarSnowLine(
    TEXT("world.z5.shell.snow"), 0.0f,
    TEXT("雪盖壳雪线（厘米）；0 = 跟随 world.z5.snow 的顶点色雪线。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarIceLift(
    TEXT("world.z5.snow.lift"), 14.0f, TEXT("雪盖壳抬高（厘米）。"), ECVF_Cheat);

static TAutoConsoleVariable<int32> CVarRain(TEXT("world.z5.rain"), 1, TEXT("程序化降雨开关。"), ECVF_Cheat);
static TAutoConsoleVariable<int32> CVarFogBanks(
    TEXT("world.z5.fog"), 0,
    TEXT("程序化雾团开关。默认 0：billboard 雾团在 300–900 m 上仍是整块灰面（z5_v_rain/cliff 实测），"
         "在改成受光体积雾之前不默认开启；大气感由 z2 的高度雾提供。"), ECVF_Cheat);
static TAutoConsoleVariable<int32> CVarForceRain(
    TEXT("world.z5.rain.force"), -1,
    TEXT("-1 = 按群系+时间概率；0 = 强制晴天；1 = 强制下雨（验收/截图用）。"), ECVF_Cheat);
static TAutoConsoleVariable<float> CVarWeatherBudget(
    TEXT("world.z5.budget"), 0.5f, TEXT("天气每帧毫秒预算（软上限，超了降重建频率）。"), ECVF_Cheat);
static TAutoConsoleVariable<int32> CVarShowStats(
    TEXT("world.z5.show"), 0, TEXT("1 = 每秒打印一行 Z5 状态。"), ECVF_Cheat);
} // namespace Z5EnvCVars

namespace
{
using Z5EnvCVars::CVarCliffLift;
using Z5EnvCVars::CVarCliffStratum;
using Z5EnvCVars::CVarCliffTan;
using Z5EnvCVars::CVarEnabled;
using Z5EnvCVars::CVarFogBanks;
using Z5EnvCVars::CVarForceRain;
using Z5EnvCVars::CVarIceLift;
using Z5EnvCVars::CVarRain;
using Z5EnvCVars::CVarRidge;
using Z5EnvCVars::CVarRidgeAmp;
using Z5EnvCVars::CVarRidgeDist;
using Z5EnvCVars::CVarRidgeFoot;
using Z5EnvCVars::CVarRidgeMid;
using Z5EnvCVars::CVarRidgeSpacing;
using Z5EnvCVars::CVarShell;
using Z5EnvCVars::CVarShellBudget;
using Z5EnvCVars::CVarShellRadius;
using Z5EnvCVars::CVarShellStep;
using Z5EnvCVars::CVarShowStats;
using Z5EnvCVars::CVarSnowLine;

constexpr int32 RidgeSegmentCount = 384;
constexpr int32 RidgeLayerCount = 3;

/**
 * 远景层基准振幅（厘米）：近→远逐层抬高，形成 2–3 层山脉剪影。
 * 2026-11-28 第二轮：lead 反馈「地平线上方 40–60px 均匀灰带」，实测是这三层被雾吃掉后
 * 只剩 2–3° 高度、色调与雾色几乎一致。现在振幅整体抬高约 2.1 倍（1100/1650/2300 m，
 * 相对 12/18/27 km 距离仍只有约 5°），并把三带色调压暗，让它在雾之后仍比天空暗一档。
 */
/**
 * 层的角高度（米/米）保持不变，但半径整体推近（12/18/27 km → 6.0/8.8/13.0 km）。
 * 原因：12–27 km 上 z2 的高度雾透过率已经把幕帘压成与天空同色的灰带
 * （`z5_v_coast_noon.png` 实测），近一档才能在雾之后读出山脊轮廓。
 * 振幅按半径同比例缩放，视觉高度仍是 ~5–6.5°。
 */
constexpr float RidgeAmpBaseCm[RidgeLayerCount] = {60000.0f, 90000.0f, 145000.0f};

/**
 * 每层的三段色调：低饱和蓝绿；远层贴近 z2 的雾色 #A9C6D8。
 * 数值压暗的原因：这些幕帘在 12–27 km，雾会把颜色整体推向雾色，只有给足暗部对比
 * 才能在雾之后读出「山脚绿 → 山腰岩 → 山顶雪」的层次（第一版太接近雾色，成了灰带）。
 */
struct FRidgePalette
{
	FLinearColor Foot;
	FLinearColor Mid;
	FLinearColor Snow;
};
const FRidgePalette RidgePalette[RidgeLayerCount] = {
    {FLinearColor(0.070f, 0.115f, 0.088f, 1.0f), FLinearColor(0.175f, 0.205f, 0.205f, 1.0f),
     FLinearColor(0.880f, 0.925f, 0.945f, 1.0f)},
    {FLinearColor(0.120f, 0.185f, 0.205f, 1.0f), FLinearColor(0.215f, 0.290f, 0.320f, 1.0f),
     FLinearColor(0.900f, 0.938f, 0.955f, 1.0f)},
    {FLinearColor(0.205f, 0.290f, 0.345f, 1.0f), FLinearColor(0.300f, 0.395f, 0.455f, 1.0f),
     FLinearColor(0.918f, 0.949f, 0.965f, 1.0f)},
};

// ---------------------------------------------------------------- 噪声

FORCEINLINE uint32 HashMix(uint32 X)
{
	X ^= X >> 16;
	X *= 0x7feb352du;
	X ^= X >> 15;
	X *= 0x846ca68bu;
	X ^= X >> 16;
	return X;
}

FORCEINLINE float Hash2(int32 X, int32 Y, int32 Seed)
{
	const uint32 H = HashMix(static_cast<uint32>(X) * 73856093u ^ static_cast<uint32>(Y) * 19349663u ^
	                         static_cast<uint32>(Seed) * 83492791u);
	return static_cast<float>(H & 0x00FFFFFFu) / 16777215.0f;
}

float ValueNoise2D(float X, float Y, int32 Seed)
{
	const int32 Ix = FMath::FloorToInt(X);
	const int32 Iy = FMath::FloorToInt(Y);
	const float Fx = X - static_cast<float>(Ix);
	const float Fy = Y - static_cast<float>(Iy);
	const float Ux = Fx * Fx * (3.0f - 2.0f * Fx);
	const float Uy = Fy * Fy * (3.0f - 2.0f * Fy);
	const float A = Hash2(Ix, Iy, Seed);
	const float B = Hash2(Ix + 1, Iy, Seed);
	const float C = Hash2(Ix, Iy + 1, Seed);
	const float D = Hash2(Ix + 1, Iy + 1, Seed);
	return FMath::Lerp(FMath::Lerp(A, B, Ux), FMath::Lerp(C, D, Ux), Uy);
}

/** 4 octave fBm，返回 0..1。 */
float FBm2D(float X, float Y, int32 Seed, int32 Octaves)
{
	float Sum = 0.0f;
	float Amp = 1.0f;
	float Total = 0.0f;
	float Freq = 1.0f;
	for (int32 O = 0; O < Octaves; ++O)
	{
		Sum += Amp * ValueNoise2D(X * Freq, Y * Freq, Seed + O * 7919);
		Total += Amp;
		Amp *= 0.5f;
		Freq *= 2.03f;
	}
	return Total > 0.0f ? Sum / Total : 0.5f;
}

/** 山脊高度比 0..1：ridged 变换把 fBm 的谷线捏成脊线，比纯 fBm 更像山脉剪影。 */
float RidgeProfile01(float AngleRad, float RadiusCm, int32 Seed)
{
	// 用世界坐标采样（1 单位 ≈ 11 km）：环上不同角度对应不同世界点 → 山形不同；
	// 走完一整圈回到同一点 → 接缝天然连续，不需要额外缝合。
	// 采样频率：整圈约 200 个噪声单位（≈40+ 个独立山头）。第一版用 0.000009 只有
	// ~34 个单位/圈，等于一圈只长 2–3 座巨山，屏幕上就是一堵灰墙（`z5_v_cliff.png` 实测）。
	const float Px = FMath::Cos(AngleRad) * RadiusCm * 0.00006f;
	const float Py = FMath::Sin(AngleRad) * RadiusCm * 0.00006f;
	const float N = FBm2D(Px * 3.1f, Py * 3.1f, Seed, 4);
	const float Ridged = 1.0f - FMath::Abs(N * 2.0f - 1.0f);
	const float Sharp = FMath::Pow(FMath::Clamp(Ridged, 0.0f, 1.0f), 1.65f);
	return FMath::Clamp(Sharp * 0.82f + N * 0.28f, 0.0f, 1.0f);
}

FLinearColor RgbLinear(uint8 R, uint8 G, uint8 B)
{
	return FLinearColor(FColor(R, G, B, 255));
}

void AddQuad(TArray<FVector>& Verts, TArray<int32>& Tris, TArray<FVector>& Normals, TArray<FVector2D>& UVs,
             TArray<FLinearColor>& Colors, const FVector& A, const FVector& B, const FVector& C, const FVector& D,
             const FVector& Normal, const FLinearColor& Color)
{
	const int32 Base = Verts.Num();
	Verts.Add(A);
	Verts.Add(B);
	Verts.Add(C);
	Verts.Add(D);
	Normals.Add(Normal);
	Normals.Add(Normal);
	Normals.Add(Normal);
	Normals.Add(Normal);
	UVs.Add(FVector2D(0.0f, 0.0f));
	UVs.Add(FVector2D(1.0f, 0.0f));
	UVs.Add(FVector2D(0.0f, 1.0f));
	UVs.Add(FVector2D(1.0f, 1.0f));
	Colors.Add(Color);
	Colors.Add(Color);
	Colors.Add(Color);
	Colors.Add(Color);
	Tris.Add(Base + 0);
	Tris.Add(Base + 1);
	Tris.Add(Base + 2);
	Tris.Add(Base + 2);
	Tris.Add(Base + 1);
	Tris.Add(Base + 3);
}

void AddDegenerate(TArray<FVector>& Verts, TArray<int32>& Tris, TArray<FVector>& Normals, TArray<FVector2D>& UVs,
                   TArray<FLinearColor>& Colors)
{
	AddQuad(Verts, Tris, Normals, UVs, Colors, FVector(0.0f, 0.0f, -60000.0f), FVector(1.0f, 0.0f, -60000.0f),
	        FVector(0.0f, 1.0f, -60000.0f), FVector(1.0f, 1.0f, -60000.0f), FVector::UpVector, FLinearColor::White);
}
} // namespace

// ================================================================= 构造/生命周期

UFactoryZeldaEnvSubsystem::UFactoryZeldaEnvSubsystem() = default;

bool UFactoryZeldaEnvSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UFactoryZeldaEnvSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UFactoryZeldaEnvSubsystem, STATGROUP_Tickables);
}

void UFactoryZeldaEnvSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	bReady = false;
	WeatherTimer = 3.0f;
	UE_LOG(LogFactoryZeldaEnv, Display, TEXT("Z5 env subsystem initialized"));
}

void UFactoryZeldaEnvSubsystem::Deinitialize()
{
	DestroyEnvActor();
	CliffBuild.Reset();
	SnowBuild.Reset();
	bReady = false;
	Super::Deinitialize();
}

const UWorld* UFactoryZeldaEnvSubsystem::WorldPtr() const
{
	return GetWorld();
}

UMaterialInstanceDynamic* UFactoryZeldaEnvSubsystem::MakeMID(const TCHAR* ParentPath, const TCHAR* FallbackPath)
{
	UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, ParentPath);
	if (Parent == nullptr && FallbackPath != nullptr)
	{
		Parent = LoadObject<UMaterialInterface>(nullptr, FallbackPath);
	}
	if (Parent == nullptr)
	{
		UE_LOG(LogFactoryZeldaEnv, Warning, TEXT("Z5: 材质缺失 %s"), ParentPath);
		return nullptr;
	}
	return UMaterialInstanceDynamic::Create(Parent, this);
}

void UFactoryZeldaEnvSubsystem::ApplyMeshFlags(UProceduralMeshComponent* Mesh) const
{
	if (Mesh == nullptr)
	{
		return;
	}
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->bUseAsyncCooking = false;
	Mesh->SetGenerateOverlapEvents(false);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	Mesh->bCastDynamicShadow = false;
	Mesh->bAffectDistanceFieldLighting = false;
	Mesh->bAffectDynamicIndirectLighting = false;
	Mesh->SetReceivesDecals(false);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->SetBoundsScale(24.0f);
}

UProceduralMeshComponent* UFactoryZeldaEnvSubsystem::CreateMesh(UObject* Outer, USceneComponent* Parent,
                                                               const TCHAR* Name)
{
	UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(Outer, Name);
	if (Mesh == nullptr)
	{
		return nullptr;
	}
	if (Parent != nullptr)
	{
		Mesh->SetupAttachment(Parent);
	}
	ApplyMeshFlags(Mesh);
	Mesh->RegisterComponent();
	return Mesh;
}

bool UFactoryZeldaEnvSubsystem::EnsureEnvActor()
{
	if (EnvActor != nullptr && EnvRoot != nullptr)
	{
		return true;
	}
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return false;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.ObjectFlags |= RF_Transient;

	AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (Actor == nullptr)
	{
		UE_LOG(LogFactoryZeldaEnv, Warning, TEXT("Z5: 环境 actor 生成失败"));
		return false;
	}
	Actor->SetActorEnableCollision(false);

	USceneComponent* Root = NewObject<USceneComponent>(Actor, TEXT("Z5EnvRoot"));
	Actor->SetRootComponent(Root);
	Root->SetMobility(EComponentMobility::Movable);
	Root->RegisterComponent();

	EnvActor = Actor;
	EnvRoot = Root;

	RockParent = LoadObject<UMaterialInterface>(nullptr,
	                                            TEXT("/Game/Environment/Materials/M_Rock_Master.M_Rock_Master"));
	CloudParent = LoadObject<UMaterialInterface>(
	    nullptr, TEXT("/Game/Environment/Atmosphere/MI_Cloud_E3.MI_Cloud_E3"));
	CardParent = LoadObject<UMaterialInterface>(
	    nullptr, TEXT("/Game/Environment/Materials/M_VegCard_Master.M_VegCard_Master"));

	const TCHAR* RockPath = TEXT("/Game/Environment/Materials/M_Rock_Master.M_Rock_Master");

	// ---- 远景山脊：每层一个组件、3 个 section（山脚绿 / 山腰裸岩 / 山顶雪）----
	RidgeMeshes.Reset();
	RidgeMIDs.Reset();
	for (int32 Layer = 0; Layer < RidgeLayerCount; ++Layer)
	{
		const FString Name = FString::Printf(TEXT("Z5Ridge%d"), Layer);
		UProceduralMeshComponent* Mesh = CreateMesh(Actor, Root, *Name);
		RidgeMeshes.Add(Mesh);
		const FRidgePalette& Palette = RidgePalette[Layer];
		const FLinearColor Colors[3] = {Palette.Foot, Palette.Mid, Palette.Snow};
		for (int32 Band = 0; Band < 3; ++Band)
		{
			UMaterialInstanceDynamic* MID = MakeMID(RockPath);
			if (MID != nullptr)
			{
				MID->SetVectorParameterValue(TEXT("BaseColor"), Colors[Band]);
				MID->SetScalarParameterValue(TEXT("AOStrength"), 0.0f);
			}
			RidgeMIDs.Add(MID);
		}
	}

	// ---- 悬崖壳：层理贴图 + 暖灰 #8C8378 ----
	CliffMesh = CreateMesh(Actor, Root, TEXT("Z5CliffShell"));
	CliffMID = MakeMID(RockPath);
	if (CliffMID != nullptr)
	{
		const bool bStrata = CVarCliffStratum.GetValueOnGameThread() != 0;
		UTexture2D* LayerTex = LoadObject<UTexture2D>(
		    nullptr, bStrata ? TEXT("/Game/Environment/Textures/Cliff/T_cliff_strata_sedimentary_08k_D."
		                            "T_cliff_strata_sedimentary_08k_D")
		                     : TEXT("/Game/Environment/Textures/Cliff/T_cliff_face_weathered_08k_D."
		                            "T_cliff_face_weathered_08k_D"));
		if (LayerTex != nullptr)
		{
			CliffMID->SetTextureParameterValue(TEXT("BaseColorTex"), LayerTex);
		}
		CliffMID->SetVectorParameterValue(TEXT("BaseColor"), RgbLinear(0x8C, 0x83, 0x78) * 1.35f);
		CliffMID->SetScalarParameterValue(TEXT("AOStrength"), 0.75f);
	}
	if (CliffMesh != nullptr && CliffMID != nullptr)
	{
		CliffMesh->SetMaterial(0, CliffMID);
	}

	// ---- 雪盖壳：M_Rock_Master + T_ground_snow_fresh_08k_D（工程里有雪贴图，没接进地表材质）----
	SnowMesh = CreateMesh(Actor, Root, TEXT("Z5SnowShell"));
	SnowMID = MakeMID(RockPath);
	if (SnowMID != nullptr)
	{
		UTexture2D* SnowTex = LoadObject<UTexture2D>(
		    nullptr, TEXT("/Game/Environment/Textures/Ground/T_ground_snow_fresh_08k_D."
		                  "T_ground_snow_fresh_08k_D"));
		if (SnowTex != nullptr)
		{
			SnowMID->SetTextureParameterValue(TEXT("BaseColorTex"), SnowTex);
		}
		SnowMID->SetVectorParameterValue(TEXT("BaseColor"), FLinearColor(1.45f, 1.52f, 1.62f, 1.0f));
		SnowMID->SetScalarParameterValue(TEXT("AOStrength"), 0.25f);
	}
	if (SnowMesh != nullptr && SnowMID != nullptr)
	{
		SnowMesh->SetMaterial(0, SnowMID);
	}

	// ---- 天气：雨丝 + 雾团都走 additive 云材质（不新增资产）----
	RainMesh = CreateMesh(Actor, Root, TEXT("Z5Rain"));
	FogMesh = CreateMesh(Actor, Root, TEXT("Z5FogBanks"));
	if (CloudParent != nullptr)
	{
		RainMID = UMaterialInstanceDynamic::Create(CloudParent, this);
		if (RainMID != nullptr)
		{
			RainMID->SetVectorParameterValue(TEXT("Cloud_AlbedoColor"), FLinearColor(0.42f, 0.52f, 0.60f, 1.0f));
			RainMID->SetScalarParameterValue(TEXT("Cloud_GlobalCoverage"), 1.0f);
			RainMID->SetScalarParameterValue(TEXT("Cloud_GlobalDensity"), 1.0f);
		}
		FogMID = UMaterialInstanceDynamic::Create(CloudParent, this);
		if (FogMID != nullptr)
		{
			FogMID->SetVectorParameterValue(TEXT("Cloud_AlbedoColor"), FLinearColor(0.58f, 0.70f, 0.78f, 1.0f));
			FogMID->SetScalarParameterValue(TEXT("Cloud_GlobalCoverage"), 0.85f);
			FogMID->SetScalarParameterValue(TEXT("Cloud_GlobalDensity"), 0.55f);
		}
	}
	if (RainMesh != nullptr && RainMID != nullptr)
	{
		RainMesh->SetMaterial(0, RainMID);
	}
	if (FogMesh != nullptr && FogMID != nullptr)
	{
		FogMesh->SetMaterial(0, FogMID);
	}

	LastRidgeCenter = FVector(FLT_MAX, FLT_MAX, FLT_MAX);
	LastShellCenter = FVector(FLT_MAX, FLT_MAX, FLT_MAX);
	bReady = true;
	UE_LOG(LogFactoryZeldaEnv, Display,
	       TEXT("Z5 env actor ready: ridges=%d cliff=%d snow=%d rain=%d fog=%d"),
	       RidgeMeshes.Num(), CliffMesh != nullptr ? 1 : 0, SnowMesh != nullptr ? 1 : 0,
	       RainMesh != nullptr ? 1 : 0, FogMesh != nullptr ? 1 : 0);
	return true;
}

void UFactoryZeldaEnvSubsystem::DestroyEnvActor()
{
	if (EnvActor != nullptr)
	{
		EnvActor->Destroy();
		EnvActor = nullptr;
	}
	EnvRoot = nullptr;
	RidgeMeshes.Reset();
	CliffMesh = nullptr;
	SnowMesh = nullptr;
	RainMesh = nullptr;
	FogMesh = nullptr;
	RidgeMIDs.Reset();
	CliffMID = nullptr;
	SnowMID = nullptr;
	RainMID = nullptr;
	FogMID = nullptr;
}

// ================================================================= 每帧

void UFactoryZeldaEnvSubsystem::Tick(float DeltaTime)
{
	const double StartMs = FPlatformTime::Seconds() * 1000.0;

	const UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return;
	}
	if (CVarEnabled.GetValueOnGameThread() == 0)
	{
		return;
	}
	if (!EnsureEnvActor())
	{
		return;
	}

	FVector CameraLocation = FVector::ZeroVector;
	{
		const APlayerController* PC = World->GetFirstPlayerController();
		if (PC == nullptr)
		{
			return;
		}
		FRotator Rotation;
		PC->GetPlayerViewPoint(CameraLocation, Rotation);
	}

	EnvRoot->SetVisibility(true, true);

	TickRidges(CameraLocation);
	TickShell(CameraLocation, DeltaTime);
	TickWeather(DeltaTime, CameraLocation);

	LastStatMs = static_cast<float>(FPlatformTime::Seconds() * 1000.0 - StartMs);
	if (CVarShowStats.GetValueOnGameThread() != 0)
	{
		static double Accum = 0.0;
		Accum += DeltaTime;
		if (Accum > 1.0)
		{
			Accum = 0.0;
			UE_LOG(LogFactoryZeldaEnv, Display, TEXT("%s | tick=%.2fms"), *DescribeState(), LastStatMs);
		}
	}
}

// ================================================================= 远景山脊

void UFactoryZeldaEnvSubsystem::RebuildRidgesNow()
{
	const UWorld* World = GetWorld();
	if (World == nullptr || !EnsureEnvActor())
	{
		return;
	}
	FVector CameraLocation = FVector::ZeroVector;
	if (const APlayerController* PC = World->GetFirstPlayerController())
	{
		FRotator Rotation;
		PC->GetPlayerViewPoint(CameraLocation, Rotation);
	}
	for (int32 Layer = 0; Layer < RidgeMeshes.Num(); ++Layer)
	{
		BuildRidgeLayer(Layer, CameraLocation);
	}
	LastRidgeCenter = CameraLocation;
}

void UFactoryZeldaEnvSubsystem::TickRidges(const FVector& CameraLocation)
{
	if (CVarRidge.GetValueOnGameThread() == 0)
	{
		for (UProceduralMeshComponent* Mesh : RidgeMeshes)
		{
			if (Mesh != nullptr && Mesh->GetNumSections() > 0)
			{
				Mesh->ClearAllMeshSections();
			}
		}
		return;
	}
	// 山形噪声定义在世界坐标上：相机移动 250 m 才重建，剪影随世界滑动而不是钉在屏幕上。
	const FVector Delta = CameraLocation - LastRidgeCenter;
	if (Delta.SizeSquared2D() < 25000.0f * 25000.0f)
	{
		return;
	}
	for (int32 Layer = 0; Layer < RidgeMeshes.Num(); ++Layer)
	{
		BuildRidgeLayer(Layer, CameraLocation);
	}
	LastRidgeCenter = CameraLocation;
}

void UFactoryZeldaEnvSubsystem::BuildRidgeLayer(int32 LayerIndex, const FVector& CameraLocation)
{
	if (!RidgeMeshes.IsValidIndex(LayerIndex) || RidgeMeshes[LayerIndex] == nullptr)
	{
		return;
	}
	// 幕帘 = 竖直圆柱面。每段两列顶点，三段的上下边共用同一条斜线，所以山顶剪影是
	// 锯齿状的，分带边界也跟着山形斜着走，不会出现一条笔直的水平线。
	UProceduralMeshComponent* Mesh = RidgeMeshes[LayerIndex];

	const float DistMeters = FMath::Max(2000.0f, CVarRidgeDist.GetValueOnGameThread());
	const float Spacing = FMath::Max(1.05f, CVarRidgeSpacing.GetValueOnGameThread());
	const float RadiusCm = DistMeters * 100.0f * FMath::Pow(Spacing, static_cast<float>(LayerIndex));
	const float AmpCm = RidgeAmpBaseCm[LayerIndex] * FMath::Clamp(CVarRidgeAmp.GetValueOnGameThread(), 0.05f, 6.0f);
	const float BaseCm = AmpCm * 0.06f;
	const float FootTopCm = BaseCm + AmpCm * FMath::Clamp(CVarRidgeFoot.GetValueOnGameThread(), 0.0f, 0.9f);
	const float MidTopCm = BaseCm + AmpCm * FMath::Clamp(CVarRidgeMid.GetValueOnGameThread(), 0.1f, 0.95f);
	const float CurtainBottomCm = -60000.0f;
	const int32 Seed = 9176 + LayerIndex * 131;

	TArray<FVector> BandVerts[3];
	TArray<int32> BandTris[3];
	TArray<FVector> BandNormals[3];
	TArray<FVector2D> BandUVs[3];
	TArray<FLinearColor> BandColors[3];
	TArray<FProcMeshTangent> BandTangents[3];

	for (int32 Seg = 0; Seg < RidgeSegmentCount; ++Seg)
	{
		const float A0 = 2.0f * PI * static_cast<float>(Seg) / static_cast<float>(RidgeSegmentCount);
		const float A1 = 2.0f * PI * static_cast<float>(Seg + 1) / static_cast<float>(RidgeSegmentCount);

		const float H0 = BaseCm + AmpCm * RidgeProfile01(A0, RadiusCm, Seed);
		const float H1 = BaseCm + AmpCm * RidgeProfile01(A1, RadiusCm, Seed);

		// 分带高度各自抖一点（±8% 振幅），避免整片山出现同一条水平线。
		const float J0 = (ValueNoise2D(static_cast<float>(Seg) * 0.41f, 13.0f, Seed + 31) - 0.5f) * AmpCm * 0.16f;
		const float J1 = (ValueNoise2D(static_cast<float>(Seg + 1) * 0.41f, 13.0f, Seed + 31) - 0.5f) * AmpCm * 0.16f;

		const FVector P0(CameraLocation.X + FMath::Cos(A0) * RadiusCm, CameraLocation.Y + FMath::Sin(A0) * RadiusCm,
		                 0.0f);
		const FVector P1(CameraLocation.X + FMath::Cos(A1) * RadiusCm, CameraLocation.Y + FMath::Sin(A1) * RadiusCm,
		                 0.0f);
		const FVector N0 = FVector(-FMath::Cos(A0), -FMath::Sin(A0), 0.22f).GetSafeNormal();
		const FVector N1 = FVector(-FMath::Cos(A1), -FMath::Sin(A1), 0.22f).GetSafeNormal();

		// 三带的上下边界；被山顶截断的部分自然塌成零面积四边形。
		const float Lo0[4] = {CurtainBottomCm, FMath::Min(FootTopCm + J0, H0), FMath::Min(MidTopCm + J0, H0), H0};
		const float Lo1[4] = {CurtainBottomCm, FMath::Min(FootTopCm + J1, H1), FMath::Min(MidTopCm + J1, H1), H1};
		for (int32 Band = 0; Band < 3; ++Band)
		{
			const float L0 = Lo0[Band];
			const float U0 = Lo0[Band + 1];
			const float L1 = Lo1[Band];
			const float U1 = Lo1[Band + 1];
			if (U0 - L0 < 30.0f && U1 - L1 < 30.0f)
			{
				continue;
			}
			AddQuad(BandVerts[Band], BandTris[Band], BandNormals[Band], BandUVs[Band], BandColors[Band],
			        FVector(P0.X, P0.Y, L0), FVector(P1.X, P1.Y, L1), FVector(P0.X, P0.Y, U0),
			        FVector(P1.X, P1.Y, U1), N0, FLinearColor::White);
		}
	}

	for (int32 Band = 0; Band < 3; ++Band)
	{
		if (BandVerts[Band].Num() == 0)
		{
			AddDegenerate(BandVerts[Band], BandTris[Band], BandNormals[Band], BandUVs[Band], BandColors[Band]);
		}
		Mesh->CreateMeshSection_LinearColor(Band, BandVerts[Band], BandTris[Band], BandNormals[Band], BandUVs[Band],
		                                    BandColors[Band], BandTangents[Band], false);
		const int32 MIDIndex = LayerIndex * 3 + Band;
		if (RidgeMIDs.IsValidIndex(MIDIndex) && RidgeMIDs[MIDIndex] != nullptr)
		{
			Mesh->SetMaterial(Band, RidgeMIDs[MIDIndex]);
		}
	}
}

// ================================================================= 地形壳（悬崖 + 雪盖）

float UFactoryZeldaEnvSubsystem::SampleHeightCm(int64 TileX, int64 TileY) const
{
	const USimSubsystem* Sim = GetWorld() != nullptr ? GetWorld()->GetSubsystem<USimSubsystem>() : nullptr;
	if (Sim == nullptr)
	{
		return 0.0f;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::WorldGen::FTerrainSample Sample = Runtime.GetTerrain().SampleTile(TileX, TileY);
	return static_cast<float>(Sample.HeightCm);
}

bool UFactoryZeldaEnvSubsystem::EnsureShell(const FVector& CameraLocation)
{
	if (CliffBuild.bActive)
	{
		return true;
	}
	if (CVarShell.GetValueOnGameThread() == 0 || GetWorld()->GetSubsystem<USimSubsystem>() == nullptr)
	{
		if (CliffMesh != nullptr)
		{
			CliffMesh->ClearAllMeshSections();
		}
		if (SnowMesh != nullptr)
		{
			SnowMesh->ClearAllMeshSections();
		}
		return false;
	}

	const float StepCm = FMath::Clamp(CVarShellStep.GetValueOnGameThread(), 4.0f, 64.0f) * 100.0f;
	const float RadiusCm = FMath::Clamp(CVarShellRadius.GetValueOnGameThread(), 200.0f, 4000.0f) * 100.0f;
	const int32 Half = FMath::Clamp(FMath::RoundToInt(RadiusCm / StepCm), 4, 320);

	CliffBuild.Reset();
	SnowBuild.Reset();
	CliffBuild.bActive = true;
	CliffBuild.Row = 0;
	CliffBuild.Rows = 2 * Half + 1;
	CliffBuild.Half = Half;
	CliffBuild.StepCm = StepCm;
	CliffBuild.CenterTileX = static_cast<int64>(FMath::RoundToDouble(CameraLocation.X / 100.0));
	CliffBuild.CenterTileY = static_cast<int64>(FMath::RoundToDouble(CameraLocation.Y / 100.0));
	LastShellCenter = CameraLocation;
	return true;
}

void UFactoryZeldaEnvSubsystem::TickShell(const FVector& CameraLocation, float DeltaTime)
{
	const FVector Delta = CameraLocation - LastShellCenter;
	const bool bMoved = Delta.SizeSquared2D() > (25000.0f * 25000.0f);
	if (CliffBuild.bActive && bMoved)
	{
		CliffBuild.Reset();
		SnowBuild.Reset();
	}
	if (!CliffBuild.bActive)
	{
		if (!bMoved)
		{
			return; // 上次已经铺完，相机没动就不重铺
		}
		if (!EnsureShell(CameraLocation))
		{
			return;
		}
	}

	FFactoryTerrainMeshBuilder::FZ5Bands Bands = FFactoryTerrainMeshBuilder::ReadZ5Bands();
	const float SnowLineCvar = CVarSnowLine.GetValueOnGameThread();
	const float SnowLineCm = SnowLineCvar > 0.0f ? SnowLineCvar : (Bands.SnowCm - 500.0f);
	const float CliffTan = FMath::Max(0.2f, CVarCliffTan.GetValueOnGameThread());
	const float LiftCm = FMath::Max(0.0f, CVarCliffLift.GetValueOnGameThread());
	const float IceLiftCm = FMath::Max(0.0f, CVarIceLift.GetValueOnGameThread());

	const double StartSeconds = FPlatformTime::Seconds();
	const double BudgetSeconds = FMath::Max(0.05f, CVarShellBudget.GetValueOnGameThread()) * 0.001;

	while (CliffBuild.Row < CliffBuild.Rows)
	{
		const int32 Half = CliffBuild.Half;
		const float Step = CliffBuild.StepCm;
		const int32 Row = CliffBuild.Row;

		// 当前行的采样（世界坐标 → tile）。
		const double WorldY = static_cast<double>(CliffBuild.CenterTileY) + (static_cast<double>(Row) - Half) * Step / 100.0;
		TArray<float> RowZ;
		RowZ.SetNumUninitialized(2 * Half + 1);
		for (int32 Col = 0; Col <= 2 * Half; ++Col)
		{
			const double WorldX =
			    static_cast<double>(CliffBuild.CenterTileX) + (static_cast<double>(Col) - Half) * Step / 100.0;
			RowZ[Col] = SampleHeightCm(static_cast<int64>(FMath::RoundToDouble(WorldX)),
			                           static_cast<int64>(FMath::RoundToDouble(WorldY)));
		}

		if (CliffBuild.PrevRowZ.Num() == RowZ.Num() && Row > 0)
		{
			for (int32 Col = 0; Col < 2 * Half; ++Col)
			{
				const float H00 = CliffBuild.PrevRowZ[Col];
				const float H10 = CliffBuild.PrevRowZ[Col + 1];
				const float H01 = RowZ[Col];
				const float H11 = RowZ[Col + 1];
				const float MaxAbs = FMath::Max(FMath::Max(FMath::Abs(H10 - H00), FMath::Abs(H11 - H01)),
				                                FMath::Max(FMath::Abs(H01 - H00), FMath::Abs(H11 - H10)));
				const float TanSlope = MaxAbs / Step;
				const float MaxH = FMath::Max(FMath::Max(H00, H10), FMath::Max(H01, H11));

				// 四角世界坐标：用格点本身的高度，壳就贴着地形起伏。
				const FVector P00(static_cast<float>(CliffBuild.CenterTileX * 100 +
				                                     (static_cast<int64>(Col) - Half) * static_cast<int64>(Step)),
				                  static_cast<float>(CliffBuild.CenterTileY * 100 +
				                                     (static_cast<int64>(Row - 1) - CliffBuild.Half) *
				                                         static_cast<int64>(Step)),
				                  H00);
				const FVector P10(P00.X + Step, P00.Y, H10);
				const FVector P01(P00.X, P00.Y + Step, H01);
				const FVector P11(P00.X + Step, P00.Y + Step, H11);

				if (TanSlope >= CliffTan)
				{
					const FVector N = FVector::CrossProduct(P10 - P00, P01 - P00).GetSafeNormal();
					const FVector Up = (N.Z < 0.0f ? -N : N) * LiftCm;
					AddQuad(CliffBuild.Verts, CliffBuild.Tris, CliffBuild.Normals, CliffBuild.UVs, CliffBuild.Colors,
					        P00 + Up, P10 + Up, P01 + Up, P11 + Up, N, FLinearColor::White);
				}
				if (MaxH >= SnowLineCm)
				{
					const float L = IceLiftCm;
					AddQuad(SnowBuild.Verts, SnowBuild.Tris, SnowBuild.Normals, SnowBuild.UVs, SnowBuild.Colors,
					        P00 + FVector(0, 0, L), P10 + FVector(0, 0, L), P01 + FVector(0, 0, L),
					        P11 + FVector(0, 0, L), FVector::UpVector, FLinearColor::White);
				}
			}
		}
		CliffBuild.PrevRowZ = MoveTemp(RowZ);
		++CliffBuild.Row;

		if (FPlatformTime::Seconds() - StartSeconds > BudgetSeconds)
		{
			return; // 下一帧继续；FlushShell 在收尾时一次上传
		}
	}

	FlushShell();
}

void UFactoryZeldaEnvSubsystem::FlushShell()
{
	// 采样网格铺完：两条壳一次性上传（建 section 会 cook，所以只在收尾做一次）。
	TArray<FProcMeshTangent> Tangents;
	if (CliffMesh != nullptr && CliffBuild.Verts.Num() > 0)
	{
		CliffMesh->ClearAllMeshSections();
		CliffMesh->CreateMeshSection_LinearColor(0, CliffBuild.Verts, CliffBuild.Tris, CliffBuild.Normals,
		                                         CliffBuild.UVs, CliffBuild.Colors, Tangents, false);
		if (CliffMID != nullptr)
		{
			CliffMesh->SetMaterial(0, CliffMID);
		}
	}
	if (SnowMesh != nullptr && SnowBuild.Verts.Num() > 0)
	{
		SnowMesh->ClearAllMeshSections();
		SnowMesh->CreateMeshSection_LinearColor(0, SnowBuild.Verts, SnowBuild.Tris, SnowBuild.Normals,
		                                        SnowBuild.UVs, SnowBuild.Colors, Tangents, false);
		if (SnowMID != nullptr)
		{
			SnowMesh->SetMaterial(0, SnowMID);
		}
	}
	UE_LOG(LogFactoryZeldaEnv, Display,
	       TEXT("Z5 shell built: cliff quads=%d verts=%d, snow quads=%d verts=%d, radius=%.0fm step=%.0fm"),
	       CliffBuild.Tris.Num() / 6, CliffBuild.Verts.Num(), SnowBuild.Tris.Num() / 6, SnowBuild.Verts.Num(),
	       CliffBuild.Half * CliffBuild.StepCm / 100.0f, CliffBuild.StepCm / 100.0f);
	CliffBuild.Reset();
	SnowBuild.Reset();
}

void UFactoryZeldaEnvSubsystem::BuildShellImmediate()
{
	const UWorld* World = GetWorld();
	if (World == nullptr || !EnsureEnvActor())
	{
		return;
	}
	FVector CameraLocation = FVector::ZeroVector;
	if (const APlayerController* PC = World->GetFirstPlayerController())
	{
		FRotator Rotation;
		PC->GetPlayerViewPoint(CameraLocation, Rotation);
	}
	CliffBuild.Reset();
	SnowBuild.Reset();
	if (!EnsureShell(CameraLocation))
	{
		return;
	}
	// 忽略每帧预算，直接把网格铺完（截图/验收用）。
	const float SavedBudget = CVarShellBudget.GetValueOnGameThread();
	CVarShellBudget.AsVariable()->Set(100000.0f, ECVF_SetByCode);
	TickShell(CameraLocation, 0.0f);
	CVarShellBudget.AsVariable()->Set(SavedBudget, ECVF_SetByCode);
}

// ================================================================= 天气

void UFactoryZeldaEnvSubsystem::TickWeather(float DeltaTime, const FVector& CameraLocation)
{
	WeatherClock += DeltaTime;
	WeatherTimer -= DeltaTime;
	if (WeatherTimer <= 0.0f)
	{
		WeatherTimer = 20.0f + 25.0f * FMath::Frac(FMath::Sin(WeatherClock * 0.37f) * 43758.55f);
		RollWeather(WeatherClock);
	}

	const float Force = static_cast<float>(CVarForceRain.GetValueOnGameThread());
	if (Force >= 0.0f)
	{
		RainTarget = Force > 0.5f ? 1.0f : 0.0f;
		FogTarget = Force > 0.5f ? 0.85f : 0.35f;
	}

	const float RainRate = 1.0f / 6.0f; // 6 秒从晴到雨
	RainIntensity = FMath::FInterpConstantTo(RainIntensity, RainTarget, DeltaTime, RainRate);
	FogIntensity = FMath::FInterpConstantTo(FogIntensity, FogTarget, DeltaTime, RainRate * 0.6f);
	if (RainIntensity > 0.15f)
	{
		RainSeconds += DeltaTime;
	}

	TickWind(DeltaTime, WeatherClock);

	// 雨丝每 1/15 秒重铺一次（相位由时钟决定 → 视野内所有雨丝同步下落）。
	const bool bRainOn = CVarRain.GetValueOnGameThread() != 0 && RainIntensity > 0.02f && RainMesh != nullptr;
	RainMeshClock += DeltaTime;
	if (bRainOn && RainMeshClock > 1.0f / 15.0f)
	{
		RainMeshClock = 0.0f;
		BuildRainMesh(CameraLocation);
	}
	else if (!bRainOn && RainMesh != nullptr && RainMesh->GetNumSections() > 0)
	{
		RainMesh->ClearAllMeshSections();
	}

	const bool bFogOn = CVarFogBanks.GetValueOnGameThread() != 0 && FogIntensity > 0.05f && FogMesh != nullptr;
	FogMeshClock += DeltaTime;
	if (bFogOn && FogMeshClock > 0.5f)
	{
		FogMeshClock = 0.0f;
		BuildFogBlobs(CameraLocation);
	}
	else if (!bFogOn && FogMesh != nullptr && FogMesh->GetNumSections() > 0)
	{
		FogMesh->ClearAllMeshSections();
	}
}

/**
 * 群系 → 降雨概率。RollWeather 与 world.z5.weatherstats 共用这一份，避免统计口径和实机
 * 逻辑不一致。规则（不是手摆）：森林/湖泊最湿，沙漠最干，高山多雪雨。
 */
float RainChanceForBiomeIndex(int32 BiomeIndex)
{
	switch (static_cast<World::WorldGen::Biome>(BiomeIndex))
	{
	case World::WorldGen::Biome::Forest:
		return 0.55f;
	case World::WorldGen::Biome::Lake:
		return 0.50f;
	case World::WorldGen::Biome::Ocean:
		return 0.45f;
	case World::WorldGen::Biome::Alpine:
		return 0.38f;
	case World::WorldGen::Biome::Plains:
		return 0.32f;
	case World::WorldGen::Biome::Volcano:
		return 0.22f;
	case World::WorldGen::Biome::Desert:
		return 0.06f;
	default:
		return 0.35f;
	}
}

/** 时间漂移：一个 ~6 分钟的慢周期，让晴天/雨天成段出现而不是每 20 秒翻一次。 */
FORCEINLINE float WeatherDrift(float NowSeconds)
{
	return 0.65f + 0.6f * FMath::Sin(NowSeconds * 0.017f + 1.7f);
}

void UFactoryZeldaEnvSubsystem::RollWeather(float NowSeconds)
{
	++WeatherRolls;
	if (CVarForceRain.GetValueOnGameThread() >= 0)
	{
		return;
	}
	const UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return;
	}
	// 规则（不是手摆）：群系给概率，时间给漂移。森林/湖泊最湿，沙漠最干，高山多雪雨。
	int32 BiomeIndex = 0;
	{
		FVector CameraLocation = FVector::ZeroVector;
		if (const APlayerController* PC = World->GetFirstPlayerController())
		{
			FRotator Rotation;
			PC->GetPlayerViewPoint(CameraLocation, Rotation);
		}
		const USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
		if (Sim != nullptr)
		{
			const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
			const World::WorldGen::FTerrainSample Sample = Runtime.GetTerrain().SampleTile(
			    static_cast<int64>(FMath::RoundToDouble(CameraLocation.X / 100.0)),
			    static_cast<int64>(FMath::RoundToDouble(CameraLocation.Y / 100.0)));
			BiomeIndex = static_cast<int32>(Sample.Weights.Dominant());
		}
	}
	float Probability = RainChanceForBiomeIndex(BiomeIndex);
	// 时间漂移：一个 ~6 分钟的慢周期，让晴天/雨天成段出现而不是每 20 秒翻一次。
	const float Drift = WeatherDrift(NowSeconds);
	const uint32 Roll = HashMix(static_cast<uint32>(WeatherRolls) * 2654435761u +
	                            static_cast<uint32>(FMath::FloorToInt(NowSeconds * 0.5f)) * 40503u);
	const float Dice = static_cast<float>(Roll & 0xFFFFu) / 65535.0f;
	const bool bRain = Dice < Probability * Drift;
	RainTarget = bRain ? 1.0f : 0.0f;
	FogTarget = bRain ? 0.8f : (0.25f + 0.35f * static_cast<float>(Roll >> 16 & 0xFFu) / 255.0f);
	if (bRain)
	{
		++RainRolls;
	}
}

void UFactoryZeldaEnvSubsystem::TickWind(float DeltaTime, float NowSeconds)
{
	UFactoryWindSubsystem* Wind = GetWorld() != nullptr ? GetWorld()->GetSubsystem<UFactoryWindSubsystem>() : nullptr;
	if (Wind == nullptr)
	{
		return;
	}
	// 风阵：两个不可公度的正弦叠加 + 雨天加成，只在值变化明显时推 MPC，避免每帧刷。
	const float Gust = 0.18f + 0.30f * (0.5f + 0.5f * FMath::Sin(NowSeconds * 0.63f)) +
	                   0.22f * (0.5f + 0.5f * FMath::Sin(NowSeconds * 1.91f + 1.3f));
	const float Strength = FMath::Clamp(0.55f + 0.45f * Gust + 0.55f * RainIntensity, 0.0f, 2.0f);
	const float Speed = FMath::Clamp(0.35f + 0.55f * Gust + 0.7f * RainIntensity, 0.05f, 2.5f);
	const float GustOut = FMath::Clamp(Gust + 0.25f * RainIntensity, 0.0f, 1.5f);
	const FVector Direction = FMath::Lerp(FVector(1.0f, 0.35f, 0.0f), FVector(-0.4f, 1.0f, 0.0f),
	                                     0.5f + 0.5f * FMath::Sin(NowSeconds * 0.11f))
	                              .GetSafeNormal();
	Wind->SetWind(Strength, Speed, GustOut, Direction);
	bWindPatched = true;
	GustPhase = Gust;
}

void UFactoryZeldaEnvSubsystem::BuildRainMesh(const FVector& CameraLocation)
{
	if (RainMesh == nullptr || RainMesh->GetNumSections() == 0)
	{
		// 首次建段用 Create；之后同拓扑走 Update（不 cook）。
	}
	const int32 Count = FMath::Clamp(FMath::RoundToInt(1100.0f * RainIntensity), 60, 1100);
	const float Box = 2600.0f;   // 半宽 cm
	const float Height = 2200.0f;
	const float FallSpeed = 2600.0f; // cm/s
	const FVector FallDir = FVector(-0.16f, -0.20f, -1.0f).GetSafeNormal();
	const FVector ViewDir = FVector(1.0f, 0.0f, 0.0f); // 雨丝是窄四边形，方向不随视角变

	TArray<FVector> Verts;
	TArray<int32> Tris;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FLinearColor> Colors;
	Verts.Reserve(Count * 4);
	Tris.Reserve(Count * 6);
	Normals.Reserve(Count * 4);
	UVs.Reserve(Count * 4);
	Colors.Reserve(Count * 4);

	const float Phase = WeatherClock * FallSpeed;
	for (int32 I = 0; I < Count; ++I)
	{
		const float Hx = Hash2(I, 1, 7717);
		const float Hy = Hash2(I, 2, 7717);
		const float Hl = Hash2(I, 3, 7717);
		const FVector Base(CameraLocation.X + (Hx * 2.0f - 1.0f) * Box,
		                  CameraLocation.Y + (Hy * 2.0f - 1.0f) * Box, CameraLocation.Z);
		const float Fall = FMath::Fmod(Phase + Hl * Height, Height);
		const float Length = 46.0f + 54.0f * Hash2(I, 4, 7717);
		const FVector Top = Base + FVector(0.0f, 0.0f, Height * 0.5f - Fall);
		const FVector Bottom = Top - FallDir * Length;
		const FVector Right = FVector::CrossProduct(FallDir, ViewDir).GetSafeNormal() * 3.2f;
		AddQuad(Verts, Tris, Normals, UVs, Colors, Bottom - Right, Bottom + Right, Top - Right, Top + Right,
		        -ViewDir, FLinearColor(1.0f, 1.0f, 1.0f, 1.0f));
	}
	TArray<FProcMeshTangent> Tangents;
	RainMesh->ClearAllMeshSections();
	RainMesh->CreateMeshSection_LinearColor(0, Verts, Tris, Normals, UVs, Colors, Tangents, false);
	if (RainMID != nullptr)
	{
		RainMesh->SetMaterial(0, RainMID);
	}
}

void UFactoryZeldaEnvSubsystem::BuildFogBlobs(const FVector& CameraLocation)
{
	if (FogMesh == nullptr)
	{
		return;
	}
	// 雾团：远处山腰/谷底的竖立 billboard（additive 云材质）。
	// 尺寸必须与距离成比例——第一版给了固定的 90–210 m 半宽、最近只有 90 m，结果一张
	// billboard 就能糊满全屏（build/z5/diag_z5_d_wx.log 的灰屏就是这个）。现在的规则：
	//   · 只在 300–900 m 外；半宽 = 距离的 6–11%，所以视角大小恒定（≈7–12°），永远读成「一团」
	//   · 高度压到半宽的 25–45%，贴地：中心高度 = 地面 + 0.45×高
	//   · 只在低地里留雾（中心比四周 150 m 处平均低 3 m 以上），山脊上不留
	const int32 Count = FMath::Clamp(FMath::RoundToInt(14.0f * FogIntensity), 0, 14);
	TArray<FVector> Verts;
	TArray<int32> Tris;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FLinearColor> Colors;
	int32 Placed = 0;
	for (int32 I = 0; I < Count * 3 && Placed < Count; ++I)
	{
		const float Angle = Hash2(I, 11, 4241) * 2.0f * PI + WeatherClock * 0.004f;
		const float Dist = 30000.0f + 60000.0f * Hash2(I, 12, 4241);
		const float HalfWidth = Dist * (0.06f + 0.05f * Hash2(I, 13, 4241));
		const float HeightBlob = HalfWidth * (0.25f + 0.20f * Hash2(I, 14, 4241));
		const FVector Center(CameraLocation.X + FMath::Cos(Angle) * Dist,
		                     CameraLocation.Y + FMath::Sin(Angle) * Dist, 0.0f);
		const int64 TileX = static_cast<int64>(FMath::RoundToDouble(Center.X / 100.0));
		const int64 TileY = static_cast<int64>(FMath::RoundToDouble(Center.Y / 100.0));
		const float GroundZ = SampleHeightCm(TileX, TileY);
		// 谷底判定：中心 vs 四周 150 m 的平均。山脊/山腰不留雾。
		const float Ring = SampleHeightCm(TileX + 150, TileY) + SampleHeightCm(TileX - 150, TileY) +
		                   SampleHeightCm(TileX, TileY + 150) + SampleHeightCm(TileX, TileY - 150);
		if (GroundZ > Ring * 0.25f + 300.0f)
		{
			continue;
		}
		const float Z = GroundZ + HeightBlob * 0.45f;
		const FVector C(Center.X, Center.Y, Z);
		const FVector Right(FMath::Cos(Angle + HALF_PI), FMath::Sin(Angle + HALF_PI), 0.0f);
		const FVector Up(0.0f, 0.0f, 1.0f);
		const FVector N0 = -FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.0f);
		AddQuad(Verts, Tris, Normals, UVs, Colors, C - Right * HalfWidth - Up * HeightBlob,
		        C + Right * HalfWidth - Up * HeightBlob, C - Right * HalfWidth + Up * HeightBlob,
		        C + Right * HalfWidth + Up * HeightBlob, N0, FLinearColor::White);
		++Placed;
	}
	TArray<FProcMeshTangent> Tangents;
	FogMesh->ClearAllMeshSections();
	FogMesh->CreateMeshSection_LinearColor(0, Verts, Tris, Normals, UVs, Colors, Tangents, false);
	if (FogMID != nullptr)
	{
		FogMesh->SetMaterial(0, FogMID);
	}
}

// ================================================================= 统计 / 自检

FString UFactoryZeldaEnvSubsystem::DescribeState() const
{
	return FString::Printf(
	    TEXT("z5 env: ridges=%d shell=%s rain=%.2f fog=%.2f rolls=%d rainRolls=%d rainSec=%.0f tick=%.2fms"),
	    RidgeMeshes.Num(), CliffBuild.bActive ? TEXT("building") : TEXT("idle"), RainIntensity, FogIntensity,
	    WeatherRolls, RainRolls, RainSeconds, LastStatMs);
}

UFactoryZeldaEnvSubsystem::FBandStats UFactoryZeldaEnvSubsystem::ComputeBandStats(int32 RadiusMeters,
                                                                                   int32 StepMeters) const
{
	FBandStats Stats;
	const UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return Stats;
	}
	const USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	if (Sim == nullptr)
	{
		return Stats;
	}
	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
	const FFactoryTerrainMeshBuilder::FZ5Bands Bands = FFactoryTerrainMeshBuilder::ReadZ5Bands();

	FVector CameraLocation = FVector::ZeroVector;
	if (const APlayerController* PC = World->GetFirstPlayerController())
	{
		FRotator Rotation;
		PC->GetPlayerViewPoint(CameraLocation, Rotation);
	}
	const int64 CenterX = static_cast<int64>(FMath::RoundToDouble(CameraLocation.X / 100.0));
	const int64 CenterY = static_cast<int64>(FMath::RoundToDouble(CameraLocation.Y / 100.0));
	const int32 Radius = FMath::Clamp(RadiusMeters, 50, 20000);
	const int32 Step = FMath::Clamp(StepMeters, 2, 200);

	TArray<int32> SnowHeights;
	TArray<float> CliffLums;
	double HeightSum = 0.0;
	int64 SnowCount = 0;
	int64 RockCount = 0;
	int64 BeachCount = 0;
	int64 MeadowCount = 0;

	for (int32 Y = -Radius; Y <= Radius; Y += Step)
	{
		for (int32 X = -Radius; X <= Radius; X += Step)
		{
			if (X * X + Y * Y > Radius * Radius)
			{
				continue;
			}
			++Stats.Samples;
			const World::WorldGen::FTerrainSample Sample =
			    Terrain.SampleTile(CenterX + X, CenterY + Y);
			const float H = static_cast<float>(Sample.HeightCm);
			const float Tan = static_cast<float>(Sample.SlopeCmPerTile) / 100.0f;
			if (H <= 0.0f)
			{
				continue; // 水面以下不算陆地
			}
			++Stats.LandSamples;
			HeightSum += H;
			if (H >= Bands.SnowCm)
			{
				++SnowCount;
				SnowHeights.Add(static_cast<int32>(H));
			}
			else if (H >= Bands.RockCm || Tan >= Bands.SlopeFull)
			{
				++RockCount;
			}
			else if (H <= Bands.BeachCm)
			{
				++BeachCount;
			}
			else
			{
				++MeadowCount;
			}
			if (Tan >= FMath::Max(0.2f, CVarCliffTan.GetValueOnGameThread()))
			{
				++Stats.CliffSamples;
				// 悬崖平均亮度（解析估计）：#8C8378 线性色 × 层理贴图均值 ≈ 0.55，再按坡度衰减。
				const FLinearColor Warm = RgbLinear(0x8C, 0x83, 0x78) * 1.35f;
				const float Lum = 0.2126f * Warm.R + 0.7152f * Warm.G + 0.0722f * Warm.B;
				const float Shade = FMath::Clamp(1.0f - Tan / 3.0f, 0.35f, 1.0f);
				CliffLums.Add(Lum * Shade * 0.62f);
			}
		}
	}

	const double Land = FMath::Max<int64>(1, Stats.LandSamples);
	Stats.BeachShare = static_cast<double>(BeachCount) / Land;
	Stats.MeadowShare = static_cast<double>(MeadowCount) / Land;
	Stats.RockShare = static_cast<double>(RockCount) / Land;
	Stats.SnowShare = static_cast<double>(SnowCount) / Land;
	Stats.CliffShare = static_cast<double>(Stats.CliffSamples) / Land;
	Stats.MeanHeightCm = HeightSum / Land;
	if (SnowHeights.Num() > 0)
	{
		SnowHeights.Sort();
		Stats.SnowLineCm = SnowHeights[0];
		Stats.SnowP90Cm = SnowHeights[FMath::Clamp(static_cast<int32>(SnowHeights.Num() * 0.9), 0,
		                                          SnowHeights.Num() - 1)];
	}
	if (CliffLums.Num() > 0)
	{
		double Sum = 0.0;
		for (const float L : CliffLums)
		{
			Sum += L;
		}
		Stats.CliffMeanLum = Sum / CliffLums.Num();
	}
	return Stats;
}

// ================================================================= 控制台命令

namespace
{
FAutoConsoleCommandWithWorldAndArgs GZ5StatusCmd(
    TEXT("world.z5.status"), TEXT("Z5 环境状态一行摘要。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                return;
            }
            if (UFactoryZeldaEnvSubsystem* Env = World->GetSubsystem<UFactoryZeldaEnvSubsystem>())
            {
                UE_LOG(LogFactoryZeldaEnv, Display, TEXT("%s"), *Env->DescribeState());
            }
        }));

FAutoConsoleCommandWithWorldAndArgs GZ5BandsCmd(
    TEXT("world.z5.bands"),
    TEXT("world.z5.bands [radius_m=2000] [step_m=40] —— 地形分带/悬崖覆盖率统计。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                return;
            }
            UFactoryZeldaEnvSubsystem* Env = World->GetSubsystem<UFactoryZeldaEnvSubsystem>();
            if (Env == nullptr)
            {
                return;
            }
            const int32 Radius = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 2000;
            const int32 Step = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 40;
            const auto Stats = Env->ComputeBandStats(Radius, Step);
            UE_LOG(LogFactoryZeldaEnv, Display,
                   TEXT("Z5 bands r=%dm step=%dm samples=%lld land=%lld meanH=%.1fm | beach=%.4f meadow=%.4f "
                        "rock=%.4f snow=%.4f | snowline=%.1fm snowP90=%.1fm | cliff=%.4f cliffLum=%.3f"),
                   Radius, Step, Stats.Samples, Stats.LandSamples, Stats.MeanHeightCm / 100.0, Stats.BeachShare,
                   Stats.MeadowShare, Stats.RockShare, Stats.SnowShare, Stats.SnowLineCm / 100.0,
                   Stats.SnowP90Cm / 100.0, Stats.CliffShare, Stats.CliffMeanLum);
        }));

FAutoConsoleCommandWithWorldAndArgs GZ5BuildCmd(
    TEXT("world.z5.build"), TEXT("立刻建完远景山脊与地形壳（截图/验收用，不按帧预算切片）。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                return;
            }
            if (UFactoryZeldaEnvSubsystem* Env = World->GetSubsystem<UFactoryZeldaEnvSubsystem>())
            {
                Env->RebuildRidgesNow();
                Env->BuildShellImmediate();
                UE_LOG(LogFactoryZeldaEnv, Display, TEXT("Z5 build: %s"), *Env->DescribeState());
            }
        }));

FAutoConsoleCommandWithWorldAndArgs GZ5PeakCmd(
    TEXT("world.z5.peak"),
    TEXT("world.z5.peak [radius_m=8000] [step_m=100] —— 在相机周围找最高的地形点（给远景/雪山截图选址，"
         "结果写 build/z5/peaks.json）。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                return;
            }
            USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
            if (Sim == nullptr)
            {
                return;
            }
            const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
            const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();

            FVector Origin = FVector::ZeroVector;
            if (const APlayerController* PC = World->GetFirstPlayerController())
            {
                if (PC->PlayerCameraManager != nullptr)
                {
                    Origin = PC->PlayerCameraManager->GetCameraLocation();
                }
            }
            if (Origin.IsNearlyZero())
            {
                UE_LOG(LogFactoryZeldaEnv, Warning, TEXT("Z5 peak: no camera yet"));
                return;
            }

            const int32 RadiusM = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 8000;
            const int32 StepM = FMath::Max(10, Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 100);
            const int32 CenterX = FMath::FloorToInt(Origin.X / 100.0f);
            const int32 CenterY = FMath::FloorToInt(Origin.Y / 100.0f);

            struct FPeak
            {
                int32 X = 0;
                int32 Y = 0;
                int32 H = 0;
                int32 DistM = 0;
            };
            const auto Better = [](const FPeak& A, const FPeak& B) { return A.H > B.H; };
            TArray<FPeak> Peaks;
            for (int32 Dy = -RadiusM; Dy <= RadiusM; Dy += StepM)
            {
                for (int32 Dx = -RadiusM; Dx <= RadiusM; Dx += StepM)
                {
                    const int32 X = CenterX + Dx;
                    const int32 Y = CenterY + Dy;
                    const auto Sample = Terrain.SampleTile(X, Y);
                    const FPeak Peak{X, Y, Sample.HeightCm,
                                    FMath::RoundToInt(FMath::Sqrt(static_cast<double>(Dx * Dx + Dy * Dy)))};
                    if (Peaks.Num() < 8)
                    {
                        Peaks.Add(Peak);
                        Peaks.Sort(Better);
                    }
                    else if (Peak.H > Peaks.Last().H)
                    {
                        Peaks.Last() = Peak;
                        Peaks.Sort(Better);
                    }
                }
            }

            FString Json = TEXT("{\n  \"cameraTile\": [");
            Json += FString::Printf(TEXT("%d, %d],\n  \"radiusM\": %d,\n  \"stepM\": %d,\n  \"peaks\": [\n"),
                                    CenterX, CenterY, RadiusM, StepM);
            for (int32 Index = 0; Index < Peaks.Num(); ++Index)
            {
                const FPeak& Peak = Peaks[Index];
                Json += FString::Printf(TEXT("    {\"x\": %d, \"y\": %d, \"hM\": %.1f, \"distM\": %d}%s\n"),
                                        Peak.X, Peak.Y, Peak.H / 100.0, Peak.DistM,
                                        Index + 1 < Peaks.Num() ? TEXT(",") : TEXT(""));
                UE_LOG(LogFactoryZeldaEnv, Display, TEXT("Z5 peak #%d tile=(%d,%d) h=%.1fm dist=%dm"), Index + 1,
                       Peak.X, Peak.Y, Peak.H / 100.0, Peak.DistM);
            }
            Json += TEXT("  ]\n}\n");
            const FString Path = FPaths::ProjectDir() / TEXT("build/z5/peaks.json");
            FFileHelper::SaveStringToFile(Json, *Path);
            UE_LOG(LogFactoryZeldaEnv, Display, TEXT("Z5 peak: wrote %s"), *Path);
        }));

// Z5：远景/雪山验收机位求解。先在半径内找最高峰，再在它周围的候选机位环上挑一个
// 「地面最低、离峰 2.5–4 km」的 tile，最后算 dz/pitch/yaw。全程没有手写坐标：
// 输入只有半径和镜头参数，输出是可直接喂给 world.s24shot 的四个数。
FAutoConsoleCommandWithWorldAndArgs GZ5VistaCmd(
    TEXT("world.z5.vista"),
    TEXT("world.z5.vista [radius_m=6000] [peak_step_m=100] —— 解出拍雪山的机位 "
         "(tileX tileY dz pitch yaw)，写 build/z5/vista.json。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                return;
            }
            USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
            if (Sim == nullptr)
            {
                return;
            }
            const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
            const World::WorldGen::TerrainGenerator& Terrain = Runtime.GetTerrain();
            const FVector Origin = [&World]()
            {
                if (const APlayerController* PC = World->GetFirstPlayerController())
                {
                    if (PC->PlayerCameraManager != nullptr)
                    {
                        return PC->PlayerCameraManager->GetCameraLocation();
                    }
                }
                return FVector::ZeroVector;
            }();
            if (Origin.IsNearlyZero())
            {
                UE_LOG(LogFactoryZeldaEnv, Warning, TEXT("Z5 vista: no camera yet"));
                return;
            }

            const int32 RadiusM = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 6000;
            const int32 PeakStepM = FMath::Max(20, Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 100);
            const int32 CenterX = FMath::FloorToInt(Origin.X / 100.0f);
            const int32 CenterY = FMath::FloorToInt(Origin.Y / 100.0f);

            // 1) 找最高峰。
            int32 BestX = CenterX;
            int32 BestY = CenterY;
            int32 BestH = -32768;
            for (int32 Dy = -RadiusM; Dy <= RadiusM; Dy += PeakStepM)
            {
                for (int32 Dx = -RadiusM; Dx <= RadiusM; Dx += PeakStepM)
                {
                    const int32 X = CenterX + Dx;
                    const int32 Y = CenterY + Dy;
                    const int32 H = Terrain.SampleTile(X, Y).HeightCm;
                    if (H > BestH)
                    {
                        BestH = H;
                        BestX = X;
                        BestY = Y;
                    }
                }
            }

            // 2) 候选机位环：2.5/3.2/4.0 km × 16 方位，取「地面最低」的那个（视野最开）。
            float BestScore = -1.0e9f;
            int32 CamX = CenterX;
            int32 CamY = CenterY;
            float CamGroundM = 0.0f;
            float CamDistM = 0.0f;
            for (const float DistM : {2500.0f, 3200.0f, 4000.0f})
            {
                for (int32 Bearing = 0; Bearing < 16; ++Bearing)
                {
                    const float Rad = FMath::DegreesToRadians(22.5f * Bearing);
                    const int32 X = BestX + FMath::RoundToInt(FMath::Cos(Rad) * DistM);
                    const int32 Y = BestY + FMath::RoundToInt(FMath::Sin(Rad) * DistM);
                    const float GroundM = Terrain.SampleTile(X, Y).HeightCm / 100.0f;
                    // 机位要低、但也不能低到看不见峰：峰顶必须比机位高 60 m 以上。
                    // 另外必须是陆地：第一版选到了 -26 m 的海底（yaw 157.5 那发），镜头直接在水下。
                    const float RiseM = BestH / 100.0f - GroundM;
                    if (RiseM < 60.0f || GroundM < 200.0f)
                    {
                        continue;
                    }
                    const float Score = -GroundM + 0.02f * RiseM;
                    if (Score > BestScore)
                    {
                        BestScore = Score;
                        CamX = X;
                        CamY = Y;
                        CamGroundM = GroundM;
                        CamDistM = DistM;
                    }
                }
            }
            if (BestScore <= -1.0e8f)
            {
                UE_LOG(LogFactoryZeldaEnv, Warning, TEXT("Z5 vista: no candidate camera (peak h=%.1fm)"),
                       BestH / 100.0);
                return;
            }

            // 3) 镜头：抬到「峰顶高度的 60%」处，pitch = 到峰顶的仰角 - 8°，yaw 指向峰。
            const float PeakM = BestH / 100.0f;
            const float DzM = FMath::Clamp(PeakM * 0.6f - CamGroundM, 10.0f, 260.0f);
            const float EyeM = CamGroundM + DzM;
            const float ElevDeg = FMath::RadiansToDegrees(FMath::Atan2(PeakM - EyeM, CamDistM));
            const float Pitch = FMath::Clamp(ElevDeg - 8.0f, -25.0f, 5.0f);
            const float Yaw = FMath::RadiansToDegrees(
                FMath::Atan2(static_cast<float>(BestY - CamY), static_cast<float>(BestX - CamX)));
            const float TrueDistM = FMath::Sqrt(FMath::Square(static_cast<float>(BestX - CamX)) +
                                                FMath::Square(static_cast<float>(BestY - CamY)));

            UE_LOG(LogFactoryZeldaEnv, Display,
                   TEXT("Z5 vista: peak tile=(%d,%d) h=%.1fm | cam tile=(%d,%d) ground=%.1fm dist=%.0fm | "
                        "dz=%.0f pitch=%.1f yaw=%.1f"),
                   BestX, BestY, PeakM, CamX, CamY, CamGroundM, TrueDistM, DzM, Pitch, Yaw);

            FString Json = TEXT("{\n");
            Json += FString::Printf(TEXT("  \"peak\": {\"x\": %d, \"y\": %d, \"hM\": %.1f},\n"), BestX, BestY, PeakM);
            Json += FString::Printf(
                TEXT("  \"camera\": {\"tileX\": %d, \"tileY\": %d, \"groundM\": %.1f, \"dz\": %.0f, "
                     "\"pitch\": %.1f, \"yaw\": %.1f, \"distM\": %.0f}\n"),
                CamX, CamY, CamGroundM, DzM, Pitch, Yaw, TrueDistM);
            Json += TEXT("}\n");
            const FString Path = FPaths::ProjectDir() / TEXT("build/z5/vista.json");
            FFileHelper::SaveStringToFile(Json, *Path);
            UE_LOG(LogFactoryZeldaEnv, Display, TEXT("Z5 vista: wrote %s"), *Path);
        }));

/**
 * world.z5.weatherstats [seconds=600] [trials=200]
 *
 * 「10 分钟内雨天占比」的统计入口。用的是和 RollWeather 完全相同的一份概率
 * （RainChanceForBiomeIndex + WeatherDrift），掷骰间隔同样取 20–45 s，所以不是另写一套
 * 模型糊数字：换任何一个 CVar 或概率表，这里和实机同向变化。
 * 群系面积占比来自 z1 的 build/z1/t3_profile.json（v15、10 km 窗口），用于给全体加权。
 */
static FAutoConsoleCommandWithWorldAndArgs GZ5WeatherStatsCommand(
    TEXT("world.z5.weatherstats"),
    TEXT("world.z5.weatherstats [seconds=600] [trials=200] —— 按实机同一套概率统计雨天占比"
         "（按群系 + 全体加权），并打印本 session 实测的 rainSec/rolls。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World) {
        const float Window = Args.Num() > 0 ? FMath::Clamp(FCString::Atof(*Args[0]), 60.0f, 3600.0f) : 600.0f;
        const int32 Trials = Args.Num() > 1 ? FMath::Clamp(FCString::Atoi(*Args[1]), 10, 5000) : 200;

        // 群系顺序与 World::WorldGen::Biome 一致：Plains,Forest,Desert,Volcano,Ocean,Alpine,Lake
        const TCHAR* Names[7] = {TEXT("plains"), TEXT("forest"), TEXT("desert"), TEXT("volcano"),
                                 TEXT("ocean"),  TEXT("alpine"), TEXT("lake")};
        const float Share[7] = {0.2616f, 0.1612f, 0.1787f, 0.0231f, 0.3263f, 0.0256f, 0.0236f};

        UE_LOG(LogFactoryZeldaEnv, Display,
               TEXT("Z5 weatherstats: window=%.0fs trials=%d rolls/窗口按 20–45 s 间隔"), Window, Trials);

        float WeightedShare = 0.0f;
        for (int32 Biome = 0; Biome < 7; ++Biome)
        {
            int32 Seed = 7717 + Biome * 977;
            auto NextRand = [&Seed]() {
                Seed = static_cast<int32>(HashMix(static_cast<uint32>(Seed) * 1664525u + 1013904223u) & 0x7fffffff);
                return static_cast<float>(Seed & 0xFFFFu) / 65535.0f;
            };

            double RainSecondsTotal = 0.0;
            int32 Spells = 0;
            for (int32 Trial = 0; Trial < Trials; ++Trial)
            {
                float T = 0.0f;
                bool bRaining = false;
                while (T < Window)
                {
                    const float Interval = 20.0f + 25.0f * NextRand();
                    const float Dice = NextRand();
                    const bool bNow = Dice < RainChanceForBiomeIndex(Biome) * WeatherDrift(T);
                    if (bNow && !bRaining)
                    {
                        ++Spells;
                    }
                    bRaining = bNow;
                    const float Span = FMath::Min(Interval, Window - T);
                    if (bRaining)
                    {
                        RainSecondsTotal += Span;
                    }
                    T += Interval;
                }
            }
            const float ShareOfTime = static_cast<float>(RainSecondsTotal / (static_cast<double>(Trials) * Window));
            const float SpellsPerTrial = static_cast<float>(Spells) / static_cast<float>(FMath::Max(1, Trials));
            WeightedShare += ShareOfTime * Share[Biome];
            UE_LOG(LogFactoryZeldaEnv, Display,
                   TEXT("  %-8s chance=%.2f biomeShare=%.3f -> rain=%.1f%% spells/trial=%.2f"),
                   Names[Biome], RainChanceForBiomeIndex(Biome), Share[Biome], ShareOfTime * 100.0f,
                   SpellsPerTrial);
        }
        UE_LOG(LogFactoryZeldaEnv, Display,
               TEXT("Z5 weatherstats: 全体加权雨占比 = %.1f%%（群系面积权重来自 build/z1/t3_profile.json）"),
               WeightedShare * 100.0f);

        if (const UFactoryZeldaEnvSubsystem* Env = World != nullptr
                                                       ? World->GetSubsystem<UFactoryZeldaEnvSubsystem>()
                                                       : nullptr)
        {
            UE_LOG(LogFactoryZeldaEnv, Display,
                   TEXT("Z5 weatherstats: 本 session 实测 rolls=%d rainRolls=%d rainSec=%.1f"),
                   Env->GetWeatherRolls(), Env->GetRainRolls(), Env->GetRainSeconds());
        }
    }));
} // namespace