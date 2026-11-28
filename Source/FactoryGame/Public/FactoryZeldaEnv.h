// Copyright (c) 2026 World. All rights reserved.
//
// Z5「塞尔达环境」：远景山脊 / 悬崖壳 / 雪盖壳 / 程序化天气。
//
// 设计约束（见 Z5 报告）：
//  * 地形区块的材质绑定在 FactoryWorldView.cpp（不属本会话边界），因此这里不碰地形
//    组件，全部用自建 UProceduralMeshComponent 叠上去；地形本身只改顶点色分带
//    （FFactoryTerrainMeshBuilder::MakeVertexColor）。
//  * 不新建 .uasset：所有材质都是既有母材的运行时 MID（M_Rock_Master / MI_Cloud_E3 /
//    M_VegCard_Master）。这样不会和 z3 的资产线冲突。
//  * 所有几何都由地形采样 + 哈希噪声生成，没有任何手摆坐标。

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "FactoryZeldaEnv.generated.h"

class AActor;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UProceduralMeshComponent;
class USceneComponent;

/** 一层远景山脊的生成参数（全部是标量，几何由噪声决定）。 */
struct FZ5RidgeLayer
{
	float RadiusCm = 1200000.0f;   // 环半径
	float AmplitudeCm = 90000.0f;  // 峰高振幅
	float BaseZCm = 0.0f;          // 山脚基准
	FLinearColor FootColor = FLinearColor::Black;
	FLinearColor MidColor = FLinearColor::Black;
	FLinearColor SnowColor = FLinearColor::Black;
	float MidFrac = 0.52f;         // 山腰分带（占该段峰高的比例）
	float SnowFrac = 0.74f;        // 雪线分带
	int32 Seed = 0;
};

/** 地形壳（悬崖 / 雪盖）的增量构建设备状态。 */
struct FZ5ShellBuild
{
	bool bActive = false;
	int32 Row = 0;
	int32 Rows = 0;
	int32 Half = 0;
	int64 CenterTileX = 0;
	int64 CenterTileY = 0;
	float StepCm = 0.0f;
	TArray<FVector> Verts;
	TArray<int32> Tris;
	TArray<FVector> Normals;   // 复用为「面法线的顶点拷贝」，省一次分配
	TArray<FVector2D> UVs;
	TArray<FLinearColor> Colors;
	TArray<float> PrevRowZ;

	void Reset()
	{
		bActive = false;
		Row = 0;
		Verts.Reset();
		Tris.Reset();
		Normals.Reset();
		UVs.Reset();
		Colors.Reset();
		PrevRowZ.Reset();
	}
};

/**
 * Z5 环境子系统：世界启动时自建一个 AActor（4 个 ProcedureMesh 组件）+ 材质 MID，
 * 每帧只做「相机跟随 + 天气推进 + 增量构建」，没有外部注册点。
 */
UCLASS()
class UFactoryZeldaEnvSubsystem final : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	UFactoryZeldaEnvSubsystem();

	// USubsystem
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	// FTickableGameObject / UTickableWorldSubsystem
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickable() const override { return bReady; }

	/** 强制一次性建完地形壳（截图命令用：不按帧预算切片）。 */
	void BuildShellImmediate();

	/** 重建远景山脊（相机移动超过阈值时由 Tick 调用）。 */
	void RebuildRidgesNow();

	/** 天气状态摘要（world.z5.status 用）。 */
	FString DescribeState() const;

	/** world.z5.weatherstats 用：本 session 实测的掷骰/降雨计数。 */
	int32 GetWeatherRolls() const { return WeatherRolls; }
	int32 GetRainRolls() const { return RainRolls; }
	double GetRainSeconds() const { return RainSeconds; }

	// ---- 只给控制台命令用的统计入口 ----
	struct FBandStats
	{
		int64 Samples = 0;
		int64 LandSamples = 0;
		double BeachShare = 0.0;
		double MeadowShare = 0.0;
		double RockShare = 0.0;
		double SnowShare = 0.0;
		double SnowLineCm = 0.0;      // 最高雪带的下沿（露头雪线）
		double SnowP90Cm = 0.0;       // 雪带高度 P90
		int64 CliffSamples = 0;
		double CliffShare = 0.0;      // 悬崖 / 陆地
		double CliffMeanLum = 0.0;    // 悬崖平均亮度（用暖灰+岩层调色板估算，0..1）
		double MeanHeightCm = 0.0;
	};
	FBandStats ComputeBandStats(int32 RadiusMeters, int32 StepMeters) const;

private:
	// 生命周期小工具
	bool EnsureEnvActor();
	void DestroyEnvActor();
	UMaterialInstanceDynamic* MakeMID(const TCHAR* ParentPath, const TCHAR* FallbackPath = nullptr);
	void ApplyMeshFlags(UProceduralMeshComponent* Mesh) const;
	UProceduralMeshComponent* CreateMesh(UObject* Outer, USceneComponent* Parent, const TCHAR* Name);

	// 远景
	void TickRidges(const FVector& CameraLocation);
	void BuildRidgeLayer(int32 LayerIndex, const FVector& CameraLocation);

	// 地形壳（悬崖 + 雪盖）
	void TickShell(const FVector& CameraLocation, float DeltaTime);
	bool EnsureShell(const FVector& CameraLocation);
	void FlushShell();

	// 天气
	void TickWeather(float DeltaTime, const FVector& CameraLocation);
	void RollWeather(float NowSeconds);
	void BuildRainMesh(const FVector& CameraLocation);
	void BuildFogBlobs(const FVector& CameraLocation);
	void TickWind(float DeltaTime, float NowSeconds);

	float SampleHeightCm(int64 TileX, int64 TileY) const;
	const class UWorld* WorldPtr() const;

private:
	UPROPERTY(Transient) TObjectPtr<AActor> EnvActor;
	UPROPERTY(Transient) TObjectPtr<USceneComponent> EnvRoot;
	UPROPERTY(Transient) TArray<TObjectPtr<UProceduralMeshComponent>> RidgeMeshes; // 每层一个，3 个 section
	UPROPERTY(Transient) TObjectPtr<UProceduralMeshComponent> CliffMesh;
	UPROPERTY(Transient) TObjectPtr<UProceduralMeshComponent> SnowMesh;
	UPROPERTY(Transient) TObjectPtr<UProceduralMeshComponent> RainMesh;
	UPROPERTY(Transient) TObjectPtr<UProceduralMeshComponent> FogMesh;

	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> RidgeMIDs; // 每层 3 个：foot/mid/snow
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> CliffMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> SnowMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> RainMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> FogMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RockParent;
	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> CardParent;
	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> CloudParent;

	FVector LastRidgeCenter = FVector(FLT_MAX, FLT_MAX, FLT_MAX);
	FVector LastShellCenter = FVector(FLT_MAX, FLT_MAX, FLT_MAX);
	FZ5ShellBuild CliffBuild;
	FZ5ShellBuild SnowBuild;

	// 天气
	float WeatherClock = 0.0f;
	float WeatherTimer = 0.0f;
	float RainIntensity = 0.0f;   // 当前 0..1（平滑后）
	float RainTarget = 0.0f;      // 规则给出的目标
	float FogIntensity = 0.0f;
	float FogTarget = 0.0f;
	float GustPhase = 0.0f;
	int32 WeatherRolls = 0;
	int32 RainRolls = 0;
	double RainSeconds = 0.0;
	bool bWindPatched = false;

	float LastStatMs = 0.0f;
	float RainMeshClock = 0.0f;
	float FogMeshClock = 0.0f;
	bool bReady = false;
};
