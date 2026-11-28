// world - S10.1 视觉基调实现（相机/光照/雾/反射/后处理）。
//
// S30 提亮定稿（world.look 可实时改）：
//   sun 12.5 lux / pitch -13 / yaw -38 / 4100K；冷色补光 1.6 lux（无阴影）；
//   HDRI sky 0.68；height fog 0.014；exposure bias 10.0 EV（手动曝光）；bloom 0.9；
//   AO 0.95；contrast 1.08；saturation 1.12。设置页「亮度 / 曝光补偿」滑条即时生效。
// 验收证据：game/阶段/S30 建造物品栏冲突与亮度 完成报告.md。
#include "FactorySceneLighting.h"

#include "FactoryTerrainMesh.h" // S45：world.terrain.lod（远景平板在 LOD 地形铺开后让位）

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/HeterogeneousVolumeComponent.h"   // turn 18: World_Edge horizon
#include "Components/SkyLightComponent.h"
#include "Components/SphereReflectionCaptureComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Containers/Ticker.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureCube.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FactoryAudioGlue.h"
#include "FactorySim/Core/World/ChunkCoord.h"
#include "FactorySim/Core/World/TerrainGenerator.h"
#include "FactoryHUDWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySettings.h"
#include "FactoryTerrainMesh.h"
#include "FactoryWorldView.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "DynamicRHI.h"
#include "RHIFeatureLevel.h"
#include "RHIGlobals.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CString.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "SimSubsystem.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"
#include "UnrealClient.h"
#include "WorldClockSubsystem.h"

// W6 吉卜力画面修复：Flat 档调色 / 暗角的可调入口（默认值 = 交付值，A/B 用控制台即可）。
//   world.look.flat.soft      PP_Flat 色阶混合比例（W5 = 0.55；0.25 = 只留轻微色阶，地面不再出台阶）
//   world.look.flat.steps     PP_Flat 色阶数（W5 = 12；24 = 台阶间距减半）
//   world.look.flat.vignette  Flat 档暗角强度（按需求默认 0 = 关闭；W6 曾用 0.20）
static TAutoConsoleVariable<float> CVarLookFlatPosterizeSoft(
        TEXT("world.look.flat.soft"), 0.18f,
    TEXT("W6: PP_Flat posterize blend amount (0 = off, 1 = full). W5 used 0.55."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookFlatPosterizeSteps(
    TEXT("world.look.flat.steps"), 24.0f,
    TEXT("W6: PP_Flat posterize step count (2-64). W5 used 12."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookFlatVignette(
    TEXT("world.look.flat.vignette"), 0.0f,
    TEXT("W6: Flat look vignette intensity (default 0 = off per request; was 0.20)."),
    ECVF_Default);

// W7 vivid / 去灰 / 去黄 + 体积云：world.look.* 任一项改动后，Tick 会在下一帧自动重刷（无需再发 preset）。
//   sat / contrast / bloom / lut / fogscale / gain.r|g|b / gamma / lift：Flat 颜色、雾、泛光、LUT、高光增益
//   suntemp / suntemp.low：正午 / 地平线光源色温（K）；6000 = 中性日光，地平线 4300 不再偏黄橙
//   clouds.volumetric / coverage / density / bottom / height / scale / shadow：体积云层与地面云影
static TAutoConsoleVariable<float> CVarLookSat(
    TEXT("world.look.sat"), 1.18f,   // turn 55 v2: greens need more punch
    TEXT("W7: Flat colour saturation (W6 = 1.06)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookContrast(
    TEXT("world.look.contrast"), 1.07f,   // turn 55 v2
    TEXT("W7: Flat colour contrast (W6 = 0.98)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookBloom(
    TEXT("world.look.bloom"), 0.70f,
    TEXT("W7: Flat bloom intensity (W6 = 0.95)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookLut(
    TEXT("world.look.lut"), 0.35f,
    TEXT("W7: Flat LUT intensity (W6 = 0.85; 0 = no LUT)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookFogScale(
    TEXT("world.look.fogscale"), 1.10f,   // turn 55: turn 51's 1.55 hazed the whole frame white
    TEXT("W7: Flat fog density multiplier (W6 = 1.02)."),
    ECVF_Default);
/*
 * R7（2026-11-28）：高度雾密度的**绝对值**覆盖，方便同一份二进制里扫密度（不用每次重编译）。
 * <0 = 关掉覆盖，仍用 DayFogDensity / NightFogDensity 的昼夜插值（默认行为）。
 *
 * 为什么需要它：world.look.fogscale 在运行时只对 0 有效（1.6 / 2.4 与默认 1.10 的截图逐像素相同，
 * 见 build/lead/hz_a16 / hz_a24），所以「加厚空气透视」只能走这个专用 cvar 或改默认值。
 */
static TAutoConsoleVariable<float> CVarFogDensityOverride(
    TEXT("world.fog.density"), -1.0f,
    TEXT("R7: absolute height-fog density override (1/cm); <0 = day/night DayFogDensity blend."),
    ECVF_Default);
/*
 * R7（2026-11-28）：SkyAtmosphere 加给高度雾的 ambient 项倍数。
 * HeightFogCommon.ush:189-195 里雾的散射除了 FogInscatteringColor 还**加**一项
 *   SkyAmbient = SkyAtmosphereAmbientContributionColorScale * SkyAtmosphereHeightFogContribution * SkyLightColor
 * 这一项不随雾密度衰减，是「把雾拉亮到天穹亮度」的唯一旋钮。1.0 = factory 默认 (1,1,1.06)。
 * A/B：默认 0.00035 密度下 300 行亮 121/197（0.61），见 build/lead/reports/r7_horizon.md。
 */
static TAutoConsoleVariable<float> CVarFogAmbientScale(
    TEXT("world.fog.ambient"), 1.0f,
    TEXT("R7: multiplier for the SkyAtmosphere ambient term of the height-fog inscattering (1 = (1,1,1.06))."),
    ECVF_Default);
/*
 * R7（2026-11-28）：高度雾的**层深**（FogHeightFalloff）。
 * 0.35 时雾在离层底 25 m 处只剩 ~0.2% 密度，相机在 25 m 高看到的地平线几乎没有雾，
 * 于是「远景亮、中景暗」的台阶全靠地形本身的材质差，雾帮不上忙。
 * 调小 = 层更厚，相机落进雾里，中景被拉向散射色。1.0 = 旧默认 0.35。
 */
static TAutoConsoleVariable<float> CVarFogFalloff(
    TEXT("world.fog.falloff"), 0.35f,
    TEXT("R7: height-fog FogHeightFalloff (layer depth; smaller = thicker layer, camera sits deeper)."),
    ECVF_Default);
/*
 * R7（2026-11-28）：SkyAtmosphere 的空气透视（aerial perspective）距离倍数。
 * 这是唯一「只影响远处、不影响近景」的雾项：它按视线穿过的真实大气厚度累加，
 * 高度雾做不到（高度雾是均匀层，压暗地平线时把近景一起糊了）。
 * 1.6 = 旧默认（FactorySceneLighting.cpp ApplyAtmosphere 里写死）。
 */
static TAutoConsoleVariable<float> CVarSkyApScale(
    TEXT("world.fog.ap"), 1.6f,
    TEXT("R7: SkyAtmosphere AerialPespectiveViewDistanceScale (1.6 = engine/factory default)."),
    ECVF_Default);
/*
 * R7（2026-11-28）：高度雾的**起算距离**（StartDistance，cm）。
 * 这是唯一能「只糊远处、不糊近景」的雾旋钮：雾从该距离之后才开始累积，
 * 相机附近（< StartDistance）保持通透。高度雾是均匀层，压暗地平线时必然把近景一起糊，
 * 只有把起算距离推到 2-4 个 block 之外，才能做到「地平线亮带 + 近景干净」。
 * 0 = 旧默认（从相机开始累积）。
 */
static TAutoConsoleVariable<float> CVarFogStart(
    TEXT("world.fog.start"), 0.0f,
    TEXT("R7: height-fog StartDistance in cm; fog only accumulates beyond this distance from the camera."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookGainR(
    TEXT("world.look.gain.r"), 0.99f,
    TEXT("W7: Flat highlight gain R (W6 = 1.035)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookGainG(
    TEXT("world.look.gain.g"), 1.00f,
    TEXT("W7: Flat highlight gain G (W6 = 1.005)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookGainB(
    TEXT("world.look.gain.b"), 1.03f,
    TEXT("W7: Flat highlight gain B (W6 = 0.955)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookGamma(
    TEXT("world.look.gamma"), 1.00f,
    TEXT("W7: Flat per-channel gamma (1 = identity; W6 = 0.98)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookLift(
    TEXT("world.look.lift"), 0.55f,   // turn 55 v2: cool blue shadows
    TEXT("W7: multiplier on GhibliShadowLift (1 = 0.010/0.012/0.026)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookSunK(
    TEXT("world.look.suntemp"), 5600.0f,
    TEXT("W7: noon sun colour temperature K (W6 = 6200 TOD / 4650 static)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookSunLowK(
    TEXT("world.look.suntemp.low"), 4300.0f,
    TEXT("W7: horizon sun colour temperature K (W6 = 3200)."),
    ECVF_Default);
static TAutoConsoleVariable<int32> CVarLookCloudsVolumetric(
    TEXT("world.look.clouds.volumetric"), 1,
    TEXT("W7: 1 = volumetric cloud layer on, 0 = off (bare sky)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookCloudCoverage(
    TEXT("world.look.clouds.coverage"), 0.35f,   // turn 55 v2: volumetric clouds are the distant thin layer only; the painted dome owns the sky
    TEXT("W7: cloud coverage 0..1 (W6 = 0.50)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookCloudDensity(
    TEXT("world.look.clouds.density"), 0.015f,   // turn 49: half density
    TEXT("W7: Cloud_GlobalDensity (W6 = 0.025)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookCloudBottomKm(
    TEXT("world.look.clouds.bottom"), 1.5f,
    TEXT("W7: cloud layer bottom altitude km."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookCloudHeightKm(
    TEXT("world.look.clouds.height"), 3.2f,
    TEXT("W7: cloud layer thickness km (W6 = 4.5)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookCloudScale(
    TEXT("world.look.clouds.scale"), 150.0f,   // turn 47: much bigger cloud bodies
    TEXT("W7: MI_Cloud_E3 Layout_CloudGlobalScale (256 = as baked). turn 9 = 128: "
         "70 stretched one S48 pattern feature over the whole sky (sheets), 256 = the "
         "authored tiling; sweep 90/128/200 to A/B feature size."),
    ECVF_Default);
static TAutoConsoleVariable<int32> CVarLookCloudShadow(
    TEXT("world.look.clouds.shadow"), 0,
    TEXT("W7: 1 = clouds cast shadows on the ground (sun cloud shadow map, GPU cost)."),
    ECVF_Default);

// turn 20: downloaded World_Edge sparse-volume haze ring (heavy on VRAM: off by default)
static TAutoConsoleVariable<int32> CVarLookWorldEdge(
    TEXT("world.look.worldedge"), 0,
    TEXT("turn 20: 1 = spawn 4 heterogeneous-volume haze blocks around the world edge."),
    ECVF_Cheat);

// turn 9: 云团形状。引擎 m_SimpleVolumetricCloud 的 Noise1/2_Coordinates 是
// (X, Y, Z, W) = 每个噪声八度的缩放 XYZ + 偏置 W：
//   水平 X/Y 越大  -> 云团越小越多（分得开 = 圆润）
//   垂直 Z   越大  -> 同一片云随高度变化越快，正好把云切成水平片层
// E3 烘焙值 Noise1 = (4.17, 4.44, 9.09)：Z 是 X/Y 的两倍，这是「横向条带」的直接来源。
static TAutoConsoleVariable<float> CVarLookCloudNoise1XY(
    TEXT("world.look.clouds.noise1.xy"), 7.0f,
    TEXT("turn 9: Noise1_Coordinates X=Y (shape octave horizontal zoom; bigger = more, "
         "smaller puffs). Baked 4.17/4.44."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookCloudNoise1Z(
    TEXT("world.look.clouds.noise1.z"), 4.6f,
    TEXT("turn 9: Noise1_Coordinates Z (shape vertical zoom). Keep <= xy, otherwise the "
         "base shape becomes horizontal sheets. Baked 9.09."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookCloudNoise2XY(
    TEXT("world.look.clouds.noise2.xy"), 60.0f,
    TEXT("turn 9: Noise2_Coordinates X=Y (erosion / detail octave; high = cauliflower "
         "edges). Baked 60/60."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookCloudNoise2Z(
    TEXT("world.look.clouds.noise2.z"), 42.0f,
    TEXT("turn 9: Noise2_Coordinates Z (detail vertical zoom). Baked 75 > xy added a second "
         "layer of horizontal banding on top of the shape."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookCloudNoise1Bias(
    TEXT("world.look.clouds.noise1.bias"), 7.0f,
    TEXT("turn 9: Noise1_Coordinates W (shape octave bias; higher = fatter, more solid "
         "cores). Baked 7.0."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookCloudNoise2Bias(
    TEXT("world.look.clouds.noise2.bias"), -6.0f,
    TEXT("turn 9: Noise2_Coordinates W (erosion bias; more negative = stronger erosion / "
         "more broken edges). Baked -6.0."),
    ECVF_Default);
// turn 9: 天空渐变（M_SkyGradient 的 SkyZenithColor / SkyHorizonColor）→ 每通道一个 cvar，
// 运行时直接推给已有的 SkyGradientMaterial MID，不用重编材质、不用重建。默认 = 材质默认值。
static TAutoConsoleVariable<float> CVarLookSkyZenithR(
    TEXT("world.look.sky.zenith.r"), 0.027f,   // turn 55: Zelda zenith #2E7BD6
    TEXT("turn 9: M_SkyGradient SkyZenithColor R (material default 0.09)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookSkyZenithG(
    TEXT("world.look.sky.zenith.g"), 0.198f,
    TEXT("turn 9: M_SkyGradient SkyZenithColor G."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookSkyZenithB(
    TEXT("world.look.sky.zenith.b"), 0.671f,
    TEXT("turn 9: M_SkyGradient SkyZenithColor B."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookSkyHorizonR(
    TEXT("world.look.sky.horizon.r"), 0.514f,   // turn 55: Zelda horizon #BEE3F5
    TEXT("turn 9: M_SkyGradient SkyHorizonColor R (material default 0.55)."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookSkyHorizonG(
    TEXT("world.look.sky.horizon.g"), 0.768f,
    TEXT("turn 9: M_SkyGradient SkyHorizonColor G."),
    ECVF_Default);
static TAutoConsoleVariable<float> CVarLookSkyHorizonB(
    TEXT("world.look.sky.horizon.b"), 0.913f,
    TEXT("turn 9: M_SkyGradient SkyHorizonColor B."),
    ECVF_Default);

// turn 42: slow drift of the painted sky dome (degrees per second, 0 = static).
static TAutoConsoleVariable<float> CVarLookSkyDrift(
    TEXT("world.look.sky.drift"), 0.35f,
    TEXT("turn 42: painted sky dome yaw drift in deg/s."),
    ECVF_Cheat);

DEFINE_LOG_CATEGORY_STATIC(LogSceneLighting, Log, All);

namespace
{
constexpr float TileSizeCm = static_cast<float>(World::WorldGen::TileSizeCm);

/** 运行时反射球数量：工厂主区 + 两侧，覆盖参考工厂与新手局出生点。 */
constexpr int32 ReflectionCaptureCount = 3;

/** 远景地面板高度：略高于模板地板（Z=-0.5）、略低于地形柱底面（Z=0），两边都不 z-fighting。 */
constexpr float FarGroundZ = 1.0f;

/** S10.1 一轮场景焦点：机器包围盒中心（没有机器时用玩家所在格）。 */
struct FSceneFocus
{
	FVector Center = FVector::ZeroVector;
	float SpanCm = 2000.0f;
	int32 MachineCount = 0;
};

FSceneFocus ComputeSceneFocus(UWorld* World)
{
	FSceneFocus Focus;
	USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		Focus.Center = FVector(0.0f, 0.0f, 100.0f);
		return Focus;
	}

	const World::Game::FSimRuntime& Runtime = Sim->GetRuntime();
	const World::Sim::SimWorld& SimWorld = Runtime.GetWorld();

	int32 MinX = TNumericLimits<int32>::Max();
	int32 MaxX = TNumericLimits<int32>::Lowest();
	int32 MinY = TNumericLimits<int32>::Max();
	int32 MaxY = TNumericLimits<int32>::Lowest();
	for (const World::Sim::Machine& Machine : SimWorld.Machines())
	{
		if (!Machine.bAlive)
		{
			continue;
		}
		const int32 Width = FMath::Max(1, Machine.EffectiveWidth());
		const int32 Height = FMath::Max(1, Machine.EffectiveHeight());
		MinX = FMath::Min(MinX, static_cast<int32>(Machine.X));
		MaxX = FMath::Max(MaxX, static_cast<int32>(Machine.X) + Width);
		MinY = FMath::Min(MinY, static_cast<int32>(Machine.Y));
		MaxY = FMath::Max(MaxY, static_cast<int32>(Machine.Y) + Height);
		++Focus.MachineCount;
	}

	if (Focus.MachineCount > 0)
	{
		const double CenterTileX = (MinX + MaxX) * 0.5;
		const double CenterTileY = (MinY + MaxY) * 0.5;
		Focus.Center = FVector(static_cast<float>(CenterTileX * TileSizeCm),
		                       static_cast<float>(CenterTileY * TileSizeCm), 0.0f);
		Focus.SpanCm = FMath::Max(static_cast<float>(MaxX - MinX), static_cast<float>(MaxY - MinY)) *
		               TileSizeCm;
	}
	else
	{
		// 干净世界（-s8）：用玩家所在格；没有 Pawn 时退回世界原点。
		FVector PlayerLocation = FVector::ZeroVector;
		bool bHasPlayer = false;
		if (const APlayerController* PC = World->GetFirstPlayerController())
		{
			if (const APawn* Pawn = PC->GetPawn())
			{
				PlayerLocation = Pawn->GetActorLocation();
				bHasPlayer = true;
			}
		}
		Focus.Center = bHasPlayer ? PlayerLocation : FVector(0.0f, 0.0f, 0.0f);
		Focus.SpanCm = 2400.0f;
	}

	const int32 TileX = FMath::FloorToInt(Focus.Center.X / TileSizeCm);
	const int32 TileY = FMath::FloorToInt(Focus.Center.Y / TileSizeCm);
	Focus.Center.Z = static_cast<float>(Runtime.GroundHeightCm(TileX, TileY)) + 100.0f;
	Focus.SpanCm = FMath::Clamp(Focus.SpanCm, 1200.0f, 12000.0f);
	return Focus;
}

/** 运行时反射球开关：UE 5.8 默认只画烘焙捕获，运行时捕获要显式打开（DefaultEngine.ini 也写了一份）。 */
void EnsureRuntimeReflectionCaptures()
{
	if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ReflectionCapture.Runtime")))
	{
		if (CVar->GetInt() < 1)
		{
			CVar->Set(1, ECVF_SetByProjectSetting);
			UE_LOG(LogSceneLighting, Display,
			       TEXT("[S10.1] r.ReflectionCapture.Runtime forced to 1 (runtime sphere captures)"));
		}
	}
}

bool IsRuntimeReflectionCaptureEnabled()
{
	const IConsoleVariable* CVar =
	    IConsoleManager::Get().FindConsoleVariable(TEXT("r.ReflectionCapture.Runtime"));
	return CVar != nullptr && CVar->GetInt() >= 1;
}

// ---------------------------------------------------------------------------
// S33：三档光照（Off / Lumen / RTGI）的运行时切换。
//
// 为什么把切换放在这里：AFactorySceneLighting 是本工程唯一的光照/后处理 Actor，
// 三档改的都是渲染 cvar（GI/反射/光追/虚拟阴影），与太阳/天空光/雾无关；设置页、
// world.look、S33 验收命令都调同一个 FactoryGI::ApplyTier，保证「UI 和命令同一条路径」。
// ---------------------------------------------------------------------------

int32 GIGetCVar(const TCHAR* Name, int32 Fallback)
{
	if (const IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		return Variable->GetInt();
	}
	return Fallback;
}

void GISetCVar(const TCHAR* Name, int32 Value)
{
	if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		// 同值不写：r.Shadow.Virtual.Enable / r.Lumen.HardwareRayTracing 的值变化会触发
		// 「重建组件渲染状态 / 重建 Lumen proxy」的 delegate，启动时没必要抖一次。
		if (Variable->GetInt() != Value)
		{
			// 必须是 ECVF_SetByCode：这几个 cvar 在 DefaultEngine.ini 的
			// [/Script/Engine.RendererSettings] 里，启动时由 ConsoleManager 以
			// ECVF_SetByProjectSetting（优先级高于 GameSetting）写入；用 GameSetting 改会被
			// 优先级规则静默拒绝（NewPri >= OldPri），三档切换就会「日志改了、画面没变」。
			Variable->Set(Value, ECVF_SetByCode);
		}
	}
}

bool IsD3D12RHI()
{
	return GDynamicRHI != nullptr && FString(GDynamicRHI->GetName()).Contains(TEXT("D3D12"));
}

FString GIRHIName()
{
	return GDynamicRHI != nullptr ? FString(GDynamicRHI->GetName()) : FString(TEXT("null"));
}

FString GIFeatureLevelName()
{
	switch (GMaxRHIFeatureLevel)
	{
	case ERHIFeatureLevel::ES3_1:
		return TEXT("ES3_1");
	case ERHIFeatureLevel::SM5:
		return TEXT("SM5");
	case ERHIFeatureLevel::SM6:
		return TEXT("SM6");
	default:
		return TEXT("other");
	}
}

} // namespace

namespace FactoryGI
{
namespace
{
int32 GActiveTier = -1;
int32 GRequestedTier = -1;
FString GFallbackReason;

int32 GIGetCVarLocal(const TCHAR* Name, int32 Fallback)
{
	return GIGetCVar(Name, Fallback);
}
} // namespace

FString TierName(int32 Tier)
{
	switch (Tier)
	{
	case Off:
		return TEXT("关");
	case Lumen:
		return TEXT("Lumen");
	case RTGI:
		return TEXT("RTGI");
	default:
		return FString::Printf(TEXT("未知(%d)"), Tier);
	}
}

FString TierDescription(int32 Tier)
{
	switch (Tier)
	{
	case Off:
		return TEXT("关 · S30 HDRI 直光 + CSM + SSR");
	case Lumen:
		return TEXT("Lumen · 软件光追 GI/反射 + 虚拟阴影");
	case RTGI:
		return TEXT("RTGI · 硬件光追（DXR）GI/反射 + 虚拟阴影");
	default:
		return TEXT("未知档位");
	}
}

FString GetHardwareRayTracingBlocker()
{
	if (!IsD3D12RHI())
	{
		return FString::Printf(TEXT("RHI=%s（硬件光追需要 D3D12）"), *GIRHIName());
	}
	if (GMaxRHIFeatureLevel < ERHIFeatureLevel::SM6)
	{
		return FString::Printf(TEXT("特性等级=%s（需要 SM6 / PCD3D_SM6）"), *GIFeatureLevelName());
	}
	if (!GRHISupportsRayTracing)
	{
		return TEXT("GPU/驱动不支持 DXR（GRHISupportsRayTracing=0）");
	}
	if (!GRHISupportsRayTracingShaders)
	{
		return TEXT("DXR 光追着色器不可用（GRHISupportsRayTracingShaders=0）");
	}
	if (GIGetCVarLocal(TEXT("r.RayTracing"), 0) < 1)
	{
		return TEXT("r.RayTracing=0（ReadOnly 项目设置：改 DefaultEngine.ini 后重启生效）");
	}
	return FString();
}

bool IsHardwareRayTracingAvailable()
{
	return GetHardwareRayTracingBlocker().IsEmpty();
}

bool IsLumenAvailable()
{
	const bool bSM5 = GMaxRHIFeatureLevel >= ERHIFeatureLevel::SM5;
	const bool bDistanceFields = GIGetCVarLocal(TEXT("r.GenerateMeshDistanceFields"), 0) >= 1;
	return bSM5 && bDistanceFields;
}

FString GetAvailabilityLine()
{
	const int64 VramMb = static_cast<int64>(GRHIGlobals.GpuInfo.DedicatedVideoMemory / (1024ull * 1024ull));
	return FString::Printf(
	    TEXT("rhi=%s feature=%s sm6=%d adapter='%s' driver=%s vram=%lldMB rhiRT=%d rhiRTShaders=%d "
	         "projectRT=%d df=%d lumen=%d hwrt=%d"),
	    *GIRHIName(), *GIFeatureLevelName(), GMaxRHIFeatureLevel >= ERHIFeatureLevel::SM6 ? 1 : 0,
	    *GRHIAdapterName, *GRHIAdapterUserDriverVersion, static_cast<long long>(VramMb),
	    GRHISupportsRayTracing ? 1 : 0, GRHISupportsRayTracingShaders ? 1 : 0,
	    GIGetCVarLocal(TEXT("r.RayTracing"), 0) >= 1 ? 1 : 0,
	    GIGetCVarLocal(TEXT("r.GenerateMeshDistanceFields"), 0) >= 1 ? 1 : 0, IsLumenAvailable() ? 1 : 0,
	    IsHardwareRayTracingAvailable() ? 1 : 0);
}

FString GetCVarLine()
{
	return FString::Printf(TEXT("gi=%d refl=%d hwrt=%d vsm=%d rt=%d df=%d"),
	                       GIGetCVarLocal(TEXT("r.DynamicGlobalIlluminationMethod"), -1),
	                       GIGetCVarLocal(TEXT("r.ReflectionMethod"), -1),
	                       GIGetCVarLocal(TEXT("r.Lumen.HardwareRayTracing"), -1),
	                       GIGetCVarLocal(TEXT("r.Shadow.Virtual.Enable"), -1),
	                       GIGetCVarLocal(TEXT("r.RayTracing"), -1),
	                       GIGetCVarLocal(TEXT("r.GenerateMeshDistanceFields"), -1));
}

int32 GetActiveTier()
{
	return GActiveTier;
}

int32 GetRequestedTier()
{
	return GRequestedTier;
}

bool IsFallbackActive()
{
	return !GFallbackReason.IsEmpty();
}

const FString& GetFallbackReason()
{
	return GFallbackReason;
}

int32 ApplyTier(int32 RequestedTier, UWorld* World, bool bNotify, FString* OutDetail)
{
	const int32 Requested = FMath::Clamp(RequestedTier, static_cast<int32>(Off),
	                                     static_cast<int32>(TierCount) - 1);
	int32 Effective = Requested;
	FString Blocker;

	if (Requested == RTGI && !IsHardwareRayTracingAvailable())
	{
		Blocker = GetHardwareRayTracingBlocker();
		Effective = Lumen;
	}
	if (Effective == Lumen && !IsLumenAvailable())
	{
		Blocker += Blocker.IsEmpty() ? TEXT("") : TEXT("; ");
		Blocker += FString::Printf(TEXT("Lumen 不可用（feature=%s df=%d）"), *GIFeatureLevelName(),
		                           GIGetCVarLocal(TEXT("r.GenerateMeshDistanceFields"), 0));
		Effective = Off;
	}

	// 档位 → cvar（三档的 GI/反射/光追/虚拟阴影组合）。
	int32 GIMethod = 0;
	int32 ReflectionMethod = 2;
	int32 HardwareRayTracing = 0;
	int32 VirtualShadowMaps = 0;
	switch (Effective)
	{
	case Off:
		GIMethod = 0;          // None
		ReflectionMethod = 2;  // SSR（S30 的旧观感）
		HardwareRayTracing = 0;
		VirtualShadowMaps = 0; // 回到 2 级 CSM
		break;
	case Lumen:
		GIMethod = 1;          // Lumen
		ReflectionMethod = 1;  // Lumen reflections（软件光追 / surface cache）
		HardwareRayTracing = 0;
		VirtualShadowMaps = 1;
		break;
	case RTGI:
	default:
		GIMethod = 1;
		ReflectionMethod = 1;
		HardwareRayTracing = 1; // Lumen 的 DXR 光追 GI/反射
		VirtualShadowMaps = 1;
		break;
	}

	GISetCVar(TEXT("r.DynamicGlobalIlluminationMethod"), GIMethod);
	GISetCVar(TEXT("r.ReflectionMethod"), ReflectionMethod);
	GISetCVar(TEXT("r.Lumen.HardwareRayTracing"), HardwareRayTracing);
	GISetCVar(TEXT("r.Shadow.Virtual.Enable"), VirtualShadowMaps);

	const bool bChanged = GActiveTier != Effective || GRequestedTier != Requested;
	GRequestedTier = Requested;
	GActiveTier = Effective;
	GFallbackReason = Blocker;

	const FString Detail = FString::Printf(
	    TEXT("requested=%s(%d) active=%s(%d) changed=%d cvars[gi=%d refl=%d hwrt=%d vsm=%d] "
	         "fallback='%s'"),
	    *TierName(Requested), Requested, *TierName(Effective), Effective, bChanged ? 1 : 0, GIMethod,
	    ReflectionMethod, HardwareRayTracing, VirtualShadowMaps, *Blocker);
	if (OutDetail != nullptr)
	{
		*OutDetail = Detail;
	}
	if (bChanged)
	{
		// 注意：UE_LOG 的 verbosity 必须是编译期 token，不能写三元表达式。
		if (Blocker.IsEmpty())
		{
			UE_LOG(LogSceneLighting, Display, TEXT("[S33] GI tier: %s"), *Detail);
		}
		else
		{
			UE_LOG(LogSceneLighting, Warning, TEXT("[S33] GI tier: %s"), *Detail);
			UE_LOG(LogSceneLighting, Warning, TEXT("[S33] GI fallback reason: %s"), *Blocker);
		}
	}

	// HUD/日志提示：GPU/驱动不支持 RTGI 时必须让玩家看到「已回退」。
	if (bNotify && World != nullptr && (bChanged || !Blocker.IsEmpty()))
	{
		FString Toast;
		if (!Blocker.IsEmpty() && Effective != Requested)
		{
			Toast = FString::Printf(TEXT("光照：%s 不可用（%s），已回退 %s"), *TierName(Requested),
			                        *Blocker, *TierName(Effective));
		}
		else
		{
			Toast = FString::Printf(TEXT("光照：%s（%s）"), *TierName(Effective),
			                        *TierDescription(Effective));
		}
		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
			{
				if (UFactoryHUDWidget* HUD = FactoryPC->GetHudWidget())
				{
					HUD->ShowToast(Toast, 6.0f);
				}
			}
		}
		UE_LOG(LogSceneLighting, Display, TEXT("[S33] HUD toast: %s"), *Toast);
	}
	return Effective;
}
} // namespace FactoryGI

AFactorySceneLighting::AFactorySceneLighting()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;

	// S21: CC0 Poly Haven dusk sky imported by Tools/art/import_s21_hdri.py as a
	// long-lat UTextureCube (S21's own /Game/Art/Lighting area, NOT Content/Realistic).
	HdriAssetPath = TEXT("/Game/Art/Lighting/HDRI/T_Sky_Dusk.T_Sky_Dusk");

	// turn 55 (P0 package fix): pull the painted cumulus dome material in as a CDO hard reference.
	// The cooker only follows UObject references, never hard-coded path strings, so without this
	// the packaged build has no /Game/Environment/Atmosphere/M_SkyCumulus and the dome renders as
	// nothing. The runtime material is still a MID created from this base (never saved to the map).
	{
		static ConstructorHelpers::FObjectFinder<UMaterialInterface> CloudDomeFinder(
		    TEXT("/Game/Environment/Atmosphere/M_SkyCumulus.M_SkyCumulus"));
		if (CloudDomeFinder.Succeeded())
		{
			CloudDomeBaseMaterial = CloudDomeFinder.Object;
		}
		else
		{
			UE_LOG(LogSceneLighting, Warning,
			       TEXT("[E3][SKY] CDO could not reference /Game/Environment/Atmosphere/M_SkyCumulus "
			            "- packaged builds will have no sky dome"));
		}
	}

	// turn 55 (P0 package fix): the flat look material + its LUT are also loaded by path at
	// runtime, so the cooker skipped them too. Hold a serialized reference to each.
	{
		static ConstructorHelpers::FObjectFinder<UObject> FlatPPFinder(
		    TEXT("/Game/Environment/PostProcess/PP_Flat.PP_Flat"));
		static ConstructorHelpers::FObjectFinder<UObject> FlatLutFinder(
		    TEXT("/Game/Environment/Textures/Atmosphere/LUT/T_LUT_E3_Flat.T_LUT_E3_Flat"));
		if (FlatPPFinder.Succeeded())
		{
			SkyCookOnlyAssets.Add(FlatPPFinder.Object);
		}
		if (FlatLutFinder.Succeeded())
		{
			SkyCookOnlyAssets.Add(FlatLutFinder.Object);
		}
	}

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	RootComponent = SceneRoot;

	// ---- 太阳：黄昏侧逆光。移动方向光 + CSM（2 级），不开虚拟阴影 ----
	SunLight = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("SunLight"));
	SunLight->SetupAttachment(SceneRoot);
	SunLight->SetMobility(EComponentMobility::Movable);
	SunLight->SetAtmosphereSunLight(true);
	SunLight->SetAtmosphereSunLightIndex(0);
	// 两盏方向光（太阳 + 补光）必须有明确的主次，否则编辑器会刷屏
	// "Multiple directional lights are competing..."。昼夜切换时在 ApplyTimeOfDay 里互换。
	SunLight->SetForwardShadingPriority(1);
	SunLight->SetCastShadows(true);
	SunLight->bCastVolumetricShadow = false;
	SunLight->bCastCloudShadows = false;

	// ---- S30：冷色补光。黄昏时背光面/低洼地形会黑成一片；一盏无阴影的弱冷光
	//      让轮廓和地形坡度保持可读（不改变主太阳方向/阴影，不参与大气太阳盘）。 ----
	FillLight = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("FillLight"));
	FillLight->SetupAttachment(SceneRoot);
	FillLight->SetMobility(EComponentMobility::Movable);
	FillLight->SetAtmosphereSunLight(false);
	FillLight->SetForwardShadingPriority(0);
	FillLight->SetCastShadows(false);
	FillLight->bCastVolumetricShadow = false;
	FillLight->bCastCloudShadows = false;

	// ---- 大气：天空颜色 + 太阳盘 + 高度雾的天空贡献 ----
	SkyAtmosphere = CreateDefaultSubobject<USkyAtmosphereComponent>(TEXT("SkyAtmosphere"));
	SkyAtmosphere->SetupAttachment(SceneRoot);
	SkyAtmosphere->SetMobility(EComponentMobility::Movable);
	// turn 4: readable sky gradient (deep blue zenith -> warmer horizon)
	// SkyAtmosphere->SetRayleighScatteringScale(1.65f);   // turn 4: disabled (turned the sky crimson)
	// SkyAtmosphere->SetMieScatteringScale(0.55f);   // turn 4: disabled (turned the sky crimson)
	// SkyAtmosphere->SetMieAnisotropy(0.78f);   // turn 4: disabled (turned the sky crimson)
	// SkyAtmosphere->SetHeightFogContribution(0.85f);   // turn 4: disabled (turned the sky crimson)

	// ---- 天空光：实时捕获场景（金属靠它拿到环境反射）----
	SkyLight = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyLight"));
	SkyLight->SetupAttachment(SceneRoot);
	SkyLight->SetMobility(EComponentMobility::Movable);

	// ---- 高度雾：把 48×48 格地形外面糊成空气透视，远处不再是一圈虚空 ----
	HeightFog = CreateDefaultSubobject<UExponentialHeightFogComponent>(TEXT("HeightFog"));
	HeightFog->SetupAttachment(SceneRoot);
	HeightFog->SetMobility(EComponentMobility::Movable);

	// ---- 后处理：Bloom / AO / 色调映射 / 对比度 / 手动曝光 ----
	PostProcess = CreateDefaultSubobject<UPostProcessComponent>(TEXT("PostProcess"));
	PostProcess->SetupAttachment(SceneRoot);
	PostProcess->bUnbound = true;
	PostProcess->BlendWeight = 1.0f;
	PostProcess->Priority = 1.0f;

	// ---- 关键区域反射球：运行时捕获（bRuntimeCapture），一次性渲染，稳态零开销 ----
	// S10.7：反射捕获组件默认 Mobility=Static，挂到可移动的 SceneRoot 会被引擎拒绝
	// （"AttachTo ... is static ... Aborting"），且移动捕获球也会被警告拒绝。
	// 运行时捕获必须是 Movable；在 SetupAttachment 之前设置，避免注册时再被判为静态。
	for (int32 Index = 0; Index < ReflectionCaptureCount; ++Index)
	{
		USphereReflectionCaptureComponent* Capture = CreateDefaultSubobject<USphereReflectionCaptureComponent>(
		    *FString::Printf(TEXT("ReflectionCapture_%d"), Index));
		Capture->SetMobility(EComponentMobility::Movable);
		Capture->SetupAttachment(SceneRoot);
		Capture->bRuntimeCapture = true;
		Capture->Brightness = 1.0f;
		Capture->InfluenceRadius = 2600.0f;
		ReflectionCaptures.Add(Capture);
	}

	// ---- 远景地面板：地形只有 48×48 格（48 m），外面用一块大平板补到地平线 ----
	FarGround = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("FarGround"));
	FarGround->SetupAttachment(SceneRoot);
	FarGround->SetMobility(EComponentMobility::Movable);
	FarGround->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FarGround->SetGenerateOverlapEvents(false);
	FarGround->SetCastShadow(false);
	if (UStaticMesh* PlaneMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane")))
	{
		FarGround->SetStaticMesh(PlaneMesh);
		// 100 uu 的 Plane × 8000 = 8 km 见方：边缘远在雾里，地平线上看不到板子尽头。
		FarGround->SetRelativeScale3D(FVector(8000.0f, 8000.0f, 1.0f));
	}

	// ---- E3：体积云层。默认 2.6 km 底 / 6.5 km 厚，参数由 MI_Cloud_E3 + 本类字段驱动 ----
	VolumetricCloud = CreateDefaultSubobject<UVolumetricCloudComponent>(TEXT("VolumetricCloud"));
	VolumetricCloud->SetupAttachment(SceneRoot);
	VolumetricCloud->SetMobility(EComponentMobility::Movable);
	VolumetricCloud->SetLayerBottomAltitude(CloudBottomAltitudeKm);
	VolumetricCloud->SetLayerHeight(CloudLayerHeightKm);
	VolumetricCloud->SetTracingMaxDistance(120.0f);
	VolumetricCloud->SetTracingStartMaxDistance(350.0f);
	VolumetricCloud->SetPlanetRadius(6360.0f);
	VolumetricCloud->SetSkyLightCloudBottomOcclusion(0.25f);

	// ---- E3：HDRI 天球（bIsSky 材质，不受 aerial perspective 影响；球体只当朝向用） ----
	SkyDome = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("SkyDome"));
	SkyDome->SetupAttachment(SceneRoot);
	SkyDome->SetMobility(EComponentMobility::Movable);
	SkyDome->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SkyDome->SetGenerateOverlapEvents(false);
	SkyDome->SetCastShadow(false);
	SkyDome->SetReceivesDecals(false);
	SkyDome->bCastDynamicShadow = false;
	// turn 55 (P0 package): the dome mesh itself must be a CDO-referenced asset too. A bare
	// LoadObject() of /Engine/BasicShapes/Sphere is invisible to the cooker, so in a packaged
	// build the dome had no mesh and could not draw a single pixel. ConstructorHelpers makes it
	// a real CDO dependency.
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SkyDomeSphereFinder(
	    TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	if (SkyDomeSphereFinder.Succeeded())
	{
		SkyDome->SetStaticMesh(SkyDomeSphereFinder.Object);
		// 100 cm 球体 × 40000 = 40 km 半径；bIsSky 材质把它画在远平面上，尺寸只保证包住玩家。
		SkyDome->SetRelativeScale3D(FVector(100000.0f, 100000.0f, 100000.0f));   // turn 52: 1 m sphere x100000 = 100 km radius (inside the 200 km far plane, covers high aerial cameras too)
		// turn 52: a 20 km dome is culled by distance/bounds unless we opt out
		SkyDome->SetCullDistance(0.0f);
		SkyDome->SetBoundsScale(1000.0f);   // turn 53: a 20 km dome must never be bounds-culled
		SkyDome->bNeverDistanceCull = true;
		// turn 53: render state that has to hold whichever code path touched the dome last
		SkyDome->SetRenderInMainPass(true);
		SkyDome->SetHiddenInSceneCapture(false);
		SkyDome->bUseAsOccluder = false;
		SkyDome->SetCanEverAffectNavigation(false);
		SkyDome->SetCastShadow(false);
	}
	SkyDome->SetVisibility(false);   // 有 HDRI 且 bElevationSky 时才亮

	// turn 55 (P0 package fix): park the painted-dome MASTER material on the dome component's
	// default material slot. OverrideMaterials is an engine-reflected UPROPERTY of a subobject
	// that is serialized into this class's CDO, so the cooker follows it and M_SkyCumulus (plus
	// the cumulus/star textures it references) ends up in the package. A C++-only LoadObject()
	// path string is invisible to the cooker - that is why the packaged build used to have no
	// sky at all. At runtime ApplyPaintedDomeRenderState() still swaps in a fresh MID.
	if (CloudDomeBaseMaterial != nullptr)
	{
		SkyDome->SetMaterial(0, CloudDomeBaseMaterial);
	}
}

void AFactorySceneLighting::BeginPlay()
{
	Super::BeginPlay();

	if (FParse::Param(FCommandLine::Get(), TEXT("nofx")))
	{
		// -nofx：只给 A/B 性能测量用（完全退回 S9.5 的观感）。
		SetActorTickEnabled(false);
		bSetupDone = false;
		UE_LOG(LogSceneLighting, Display, TEXT("[S10.1] -nofx: scene lighting disabled"));
		return;
	}

	EnsureRuntimeReflectionCaptures();
	bReflectionRuntimeAllowed = IsRuntimeReflectionCaptureEnabled();

	// S10.7：本项目是完全动态光照（可移动太阳 + 实时 SkyLight + 运行时反射球，没有烘焙
	// Lightmap/反射捕获）。UE 5.8 仍把「没有 MapBuildData 的运行时反射球」计入
	// UWorld::NumUnbuiltReflectionCaptures，于是屏幕上会常驻
	// "REFLECTION CAPTURES NEED TO BE REBUILT (3 unbuilt)"。对完全动态场景这个状态是
	// 恒定的、无法通过重建消除；把 WorldSettings 标成「不使用预计算光照」后，
	// UWorld::SetMapNeedsLightingFullyRebuilt 不再把这个计数器同步给 HUD（也符合本项目
	// 的渲染策略：solar/SkyLight/反射球全部运行时生成）。这只是运行时标记，不写回地图。
	if (UWorld* World = GetWorld())
	{
		if (AWorldSettings* WorldSettings = World->GetWorldSettings())
		{
			WorldSettings->bForceNoPrecomputedLighting = true;
			UE_LOG(LogSceneLighting, Display,
			       TEXT("[S10.7] lighting: fully dynamic scene - force no precomputed lighting "
			            "(runtime reflection captures are not 'unbuilt' baked data)"));
		}
	}

	if (UMaterialInterface* Ground = LoadObject<UMaterialInterface>(
	        nullptr, TEXT("/Game/Art/Materials/MI_Ground.MI_Ground")))
	{
		SetGroundMaterial(Ground);
	}
	else
	{
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[S10.1] ground material missing: /Game/Art/Materials/MI_Ground (far ground stays default)"));
	}

	DisableDuplicateSceneLighting();
	// S21: load the CC0 HDRI cubemap (if configured) before applying sky light so
	// the same frame already uses it; on failure we fall back to S10.1 realtime capture.
	LoadConfiguredHdri();
	// S33：三档光照。DefaultEngine.ini 的项目默认已经是 RTGI；这里再按持久化的
	// 「光照」设置（GIMode）应用一次，GPU 不支持硬件光追时自动回退 Lumen（并写日志）。
	UE_LOG(LogSceneLighting, Display, TEXT("[S33] GI capabilities: %s"), *FactoryGI::GetAvailabilityLine());
	FactoryGI::ApplyTier(FactorySettings::Get().GIMode, GetWorld(), /*bNotify=*/false);
	// S30：持久化的曝光滑条优先于类默认值（设置可能在光照 Actor 创建前就已 Apply）。
	ExposureBias = FactorySettings::ExposureEV(FactorySettings::Get().Exposure);
	ApplySunSettings();
	ApplyFillLightSettings();
	ApplyAtmosphereSettings();
	ApplySkyLightSettings();
	ApplyFogSettings();
	ApplyPostProcessSettings();
	// E3：体积云 / 体积雾 / LUT / 天球（需要在 SkyLight 与后处理都套完之后）
	ApplyAtmosphereExtensions();

	// W4：Flat 常驻。LookPreset 的类默认值已经是 Flat，但 LUT / PP_Flat / 54 张 _Flat 材质
	// 变体只有走一次 SetLookPreset() 才会真正挂上，所以这里无条件 Apply 一次：
	//   · 第一次调用会先把「当前写实数值」存成基线（bPresetBaselineCaptured），之后切回
	//     Realistic 仍能精确还原；
	//   · 之后 4 拍补扫会把开局后才 spawn 的地形/植被/道具材质槽也换成 _Flat；
	//   · 发布路径不再调用 Realistic，只有 world.Look.DevPresetSwitch 1 才开放开发对照档。
	SetLookPreset(EFactoryLookPreset::Flat);
	UE_LOG(LogSceneLighting, Display,
	       TEXT("[W4] look locked to flat (boot apply; realistic only via world.Look.DevPresetSwitch 1)"));

	const FSceneFocus Focus = ComputeSceneFocus(GetWorld());
	SetupScene(Focus.Center, Focus.SpanCm);

	// Phase 2：昼夜交替。时钟可能是先于本 Actor 建好的（WorldSubsystem），
	// 这里先套一次当前时刻，避免首帧闪回静态黄昏。
	if (const UWorldClockSubsystem* Clock = UWorldClockSubsystem::Get(this))
	{
		ApplyTimeOfDay(Clock->GetTimeOfDayHours());
	}

	// 场景是程序化搭的：机器可能在第一次捕获之后才生成，头几秒多刷两次。
	AutoRefreshesLeft = 3;
	AutoRefreshCountdown = 0.5f;

	UE_LOG(LogSceneLighting, Display, TEXT("[S10.1] lighting: %s (focus=(%.0f,%.0f,%.0f) span=%.0fcm)"),
	       *DescribeLighting(), SceneFocus.X, SceneFocus.Y, SceneFocus.Z, SceneSpanCm);
}

namespace
{
float E2dGroundAt(UWorld* World, float X, float Y);   // R7: defined in this file's anonymous namespace
}

void AFactorySceneLighting::Tick(float DeltaSeconds)
{
	// R7（2026-11-28）：高度雾的「层底 Z」必须跟着**相机脚下的地面**走。
	// 原来只在 SetupScene 里用出生点 Focus 放一次，出生点随机 -> 雾层相对相机的偏移随开局变化，
	// 同一机位实测地平线 y=300 有 74 / 129 / 211 三档（build/lead/reports/r7_horizon.md）。
	// 现在每帧按 GroundAt(相机 XY) 放层底；高度衰减只写进 FogAltitudeFade，
	// 密度/不透明度的唯一写入点留在 UpdateLighting，杜绝同帧双写竞态。
	if (HeightFog != nullptr)
	{
		FVector ViewLoc = SceneFocus;
		if (const APlayerController* FogPC = GetWorld() != nullptr ? GetWorld()->GetFirstPlayerController() : nullptr)
		{
			if (FogPC->PlayerCameraManager != nullptr)
			{
				ViewLoc = FogPC->PlayerCameraManager->GetCameraLocation();
			}
		}
		const float GroundZ = E2dGroundAt(GetWorld(), ViewLoc.X, ViewLoc.Y);
		HeightFog->SetWorldLocation(FVector(0.0f, 0.0f, GroundZ - 100.0f));
		const float ViewAltKm = FMath::Max(0.0f, (ViewLoc.Z - GroundZ) * 0.00001f);   // cm above ground -> km
		const float ViewT = FMath::Clamp(ViewAltKm / 1.5f, 0.0f, 1.0f);
		FogAltitudeFade = FMath::Lerp(1.0f, 0.18f, ViewT);
	}
	Super::Tick(DeltaSeconds);

	if (!bSetupDone)
	{
		return;
	}

	// turn 42: the painted cloud dome drifts slowly, so the sky is never frozen.
	if (SkyDome != nullptr && SkyDome->IsVisible())
	{
		const float DriftDegPerSec = CVarLookSkyDrift.GetValueOnGameThread();
		if (DriftDegPerSec != 0.0f)
		{
			SkyDome->AddLocalRotation(FRotator(0.0f, DriftDegPerSec * DeltaSeconds, 0.0f));
		}
	}

	// W7：world.look.* 有改动（或首次）→ 重刷状态量 + 全量 ReapplyLook；昼夜层下一帧按新值重算。
	if (LookCVarsChanged())
	{
		ApplyLookCVarState();
		ReapplyLook();
		UE_LOG(LogSceneLighting, Display, TEXT("[W7] world.look CVars applied: %s"), *DescribeLookPreset());
	}

	// Phase 2：每帧从时钟读一次时刻（时钟在 TG_PrePhysics 先 Tick，值已是最新）。
	if (bDayNightCycle)
	{
		if (const UWorldClockSubsystem* Clock = UWorldClockSubsystem::Get(this))
		{
			ApplyTimeOfDay(Clock->GetTimeOfDayHours());
		}
	}

	if (AutoRefreshesLeft > 0)
	{
		AutoRefreshCountdown -= DeltaSeconds;
		if (AutoRefreshCountdown <= 0.0f)
		{
			--AutoRefreshesLeft;
			AutoRefreshCountdown = 1.0f + AutoRefreshesLeft * 0.75f;
			RefreshReflectionCaptures(/*bFastRender=*/true);
		}
	}

	// S10.7：运行时反射球注册/首轮捕获完成后打一条稳态日志。unbuilt=0 表示渲染器不再
	// 认为捕获需要重建（屏幕上就不会出现 "REFLECTION CAPTURES NEED TO BE REBUILT"）。
	if (!bReflectionStatusLogged && GetWorld() != nullptr && GetWorld()->GetTimeSeconds() >= 2.0f)
	{
		bReflectionStatusLogged = true;
#if !UE_BUILD_SHIPPING || WITH_EDITOR
		const int32 Unbuilt = static_cast<int32>(GetWorld()->NumUnbuiltReflectionCaptures);
#else
		const int32 Unbuilt = 0;
#endif
		UE_LOG(LogSceneLighting, Display,
		       TEXT("[S10.7] reflection captures: runtime=%d spheres=%d unbuilt=%d refreshes=%d"),
		       bReflectionRuntimeAllowed ? 1 : 0, GetActiveReflectionCaptureCount(), Unbuilt,
		       ReflectionRefreshes);
	}

	// 远景地面板跟着玩家走；Z 固定在地形底面以下（地形柱底面恒为 Z=0），
	// 这样它永远不会穿过高度较低的地块。
	if (FarGround != nullptr && FarGround->GetStaticMesh() != nullptr)
	{
		FVector Follow = SceneFocus;
		if (const UWorld* World = GetWorld())
		{
			if (const APlayerController* PC = World->GetFirstPlayerController())
			{
				if (const APawn* Pawn = PC->GetPawn())
				{
					Follow = Pawn->GetActorLocation();
				}
			}
		}
		FarGround->SetWorldLocation(FVector(Follow.X, Follow.Y, FarGroundZ));
	}

	// S31: runtime audio mount point. The lighting actor is spawned by the game mode
	// for every play map, so its Tick is the single place where the scene already
	// samples the player/factory each frame. WorldAudio::Tick only reads the sim
	// (biome weights, nearby machines, pipe fill) and submits an audio frame.
	WorldAudio::Tick(GetWorld());
}

void AFactorySceneLighting::SetupScene(const FVector& Focus, float SpanCm)
{
	SceneFocus = Focus;
	SceneSpanCm = FMath::Clamp(SpanCm, 1200.0f, 12000.0f);

	// 雾层位置由 Tick 每帧按「相机脚下的地面」重放（R7）；这里只做一次初始落位，
	// 不再写密度/不透明度 —— 那两个属性的唯一写入点是 UpdateLighting，避免初始化竞态。
	if (HeightFog != nullptr)
	{
		HeightFog->SetWorldLocation(FVector(0.0f, 0.0f, Focus.Z - 100.0f));
	}
	SetActorLocation(FVector(0.0f, 0.0f, 0.0f));

	PlaceReflectionCaptures(SceneFocus, SceneSpanCm);
	UpdateFarGround(SceneFocus);

	bSetupDone = true;
}

void AFactorySceneLighting::PlaceReflectionCaptures(const FVector& Focus, float SpanCm)
{
	const float Radius = FMath::Clamp(SpanCm * 0.85f, 1600.0f, 6000.0f);
	for (int32 Index = 0; Index < ReflectionCaptures.Num(); ++Index)
	{
		USphereReflectionCaptureComponent* Capture = ReflectionCaptures[Index];
		if (Capture == nullptr)
		{
			continue;
		}
		const float AngleDeg = 90.0f + Index * 120.0f;
		const float AngleRad = FMath::DegreesToRadians(AngleDeg);
		const FVector Offset(FMath::Cos(AngleRad), FMath::Sin(AngleRad), 0.0f);
		Capture->SetWorldLocation(Focus + Offset * Radius + FVector(0.0f, 0.0f, 260.0f));
		Capture->InfluenceRadius = Radius * 1.75f;
		Capture->bRuntimeCapture = true;
		// S10.7：组件注册（BeginPlay 时已经注册）之后再请求一次捕获；CaptureScene 在 5.8
		// 的 API 是 RefreshCapture(bFastRender)，这里等首帧渲染让 capture 生效。
		Capture->MarkDirtyForRecapture();
		Capture->RefreshCapture(/*bFastRender=*/true, /*bSmoothBlend=*/false);
	}
}

void AFactorySceneLighting::RefreshReflectionCaptures(bool bFastRender)
{
	bool bAny = false;
	for (USphereReflectionCaptureComponent* Capture : ReflectionCaptures)
	{
		if (Capture == nullptr)
		{
			continue;
		}
		Capture->RefreshCapture(bFastRender, /*bSmoothBlend=*/false);
		bAny = true;
	}
	if (bAny)
	{
		++ReflectionRefreshes;
	}
}

void AFactorySceneLighting::UpdateFarGround(const FVector& Focus)
{
	if (FarGround == nullptr || FarGround->GetStaticMesh() == nullptr)
	{
		return;
	}
	// S45：世界「没有距离限制」后，8 km 远景平板由真正的地形网格（中景 LOD 环 + 远场 32 m
	// 地形 + 16 km 地平线裙环）替换。平板留着只会在地形之外露出「一块没有起伏的板子」，
	// 所以 LOD 场打开时直接隐藏；`world.terrain.lod 0` 时仍保留它作为 S24 的回退地平线。
	const bool bLodFieldOn = GetTerrainLodFieldEnabled() != 0;
	if (FarGround->IsVisible() == bLodFieldOn)
	{
		FarGround->SetVisibility(!bLodFieldOn, /*bPropagateToChildren=*/true);
		bFarGroundSuppressed = bLodFieldOn;
		if (!bLodFieldOn)
		{
			UE_LOG(LogSceneLighting, Display,
			       TEXT("[S45] far ground plane restored (terrain LOD field disabled)"));
		}
	}
	if (bLodFieldOn)
	{
		// 隐藏时仍然跟随，避免关掉 LOD 后第一帧出现在旧位置。
		FarGround->SetWorldLocation(FVector(Focus.X, Focus.Y, FarGroundZ));
		return;
	}
	if (GroundMaterial != nullptr && FarGround->GetMaterial(0) != ResolveGroundMaterial())
	{
		FarGround->SetMaterial(0, ResolveGroundMaterial());
	}
	FarGround->SetWorldLocation(FVector(Focus.X, Focus.Y, FarGroundZ));
}

int32 AFactorySceneLighting::GetActiveReflectionCaptureCount() const
{
	int32 Count = 0;
	for (const USphereReflectionCaptureComponent* Capture : ReflectionCaptures)
	{
		if (Capture != nullptr && Capture->bRuntimeCapture)
		{
			++Count;
		}
	}
	return Count;
}

bool AFactorySceneLighting::FrameCameraOnScene(float DistanceScale, float HeightScale, float FovDegrees)
{
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return false;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn == nullptr)
	{
		return false;
	}
	// 场景是程序化后建的：BeginPlay 时机器还没生成，SceneFocus/SceneSpanCm 可能还是默认值。
	// 截图/命令调用时重新取一次机器包围盒，并让雾/反射球跟到工厂新位置。
	const FSceneFocus Focus = ComputeSceneFocus(World);
	if (Focus.MachineCount > 0)
	{
		SetupScene(Focus.Center, Focus.SpanCm);
	}
	const float Span = FMath::Max(SceneSpanCm, 1200.0f);
	const float Distance = FMath::Clamp(Span * DistanceScale, 900.0f, 12000.0f);
	const float Height = FMath::Clamp(Span * HeightScale, 240.0f, 4200.0f);
	const FVector CameraLocation = SceneFocus + FVector(0.0f, -Distance, Height);
	const FVector LookAt = SceneFocus + FVector(0.0f, 0.0f, 80.0f);
	const FRotator LookRotation = (LookAt - CameraLocation).Rotation();
	Pawn->SetActorLocation(CameraLocation, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
	Pawn->SetActorRotation(LookRotation);
	PC->SetControlRotation(LookRotation);
	if (FovDegrees > 1.0f)
	{
		if (UCameraComponent* CameraComponent = Pawn->FindComponentByClass<UCameraComponent>())
		{
			CameraComponent->SetFieldOfView(FovDegrees);
		}
	}
	UE_LOG(LogSceneLighting, Display,
	       TEXT("[S33] camera framed: machines=%d focus=(%.0f,%.0f,%.0f) span=%.0f distance=%.0f height=%.0f "
	            "fov=%.0f cam=(%.0f,%.0f,%.0f) pitch=%.1f"),
	       Focus.MachineCount, SceneFocus.X, SceneFocus.Y, SceneFocus.Z, Span, Distance, Height, FovDegrees,
	       CameraLocation.X, CameraLocation.Y, CameraLocation.Z, LookRotation.Pitch);
	return true;
}

bool AFactorySceneLighting::GetSceneCameraTransform(FVector& OutLocation, FRotator& OutRotation,
                                                   float DistanceScale, float HeightScale,
                                                   float YawOffsetDegrees)
{
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return false;
	}
	// 只计算机位，不动 Pawn：验收截图用独立 ACameraActor，避免瞬移到空中摔死玩家。
	const FSceneFocus Focus = ComputeSceneFocus(World);
	if (Focus.MachineCount > 0)
	{
		SetupScene(Focus.Center, Focus.SpanCm);
	}
	const float Span = FMath::Max(SceneSpanCm, 1200.0f);
	const float Distance = FMath::Clamp(Span * DistanceScale, 900.0f, 12000.0f);
	const float Height = FMath::Clamp(Span * HeightScale, 240.0f, 4200.0f);
	const float YawRad = FMath::DegreesToRadians(YawOffsetDegrees);
	OutLocation = SceneFocus + FVector(FMath::Sin(YawRad) * Distance, -FMath::Cos(YawRad) * Distance,
	                                   Height);
	const FVector LookAt = SceneFocus + FVector(0.0f, 0.0f, 80.0f);
	OutRotation = (LookAt - OutLocation).Rotation();
	return true;
}

FString AFactorySceneLighting::DescribeLighting() const
{
	const IConsoleVariable* CVar =
	    IConsoleManager::Get().FindConsoleVariable(TEXT("r.ReflectionCapture.Runtime"));
	return FString::Printf(
	    TEXT("sun=%.1f/lux dir=(%.0f,%.0f) temp=%.0fK csm=%d fill=%.2f exp=%.2f fog=%.4f sky=%.2f "
	         "hdriSky=%.2f rtCapture(cvar=%d,spheres=%d) dupesOff=%d refreshes=%d "
	         "gi=%s(active=%d req=%d fallback=%d) %s"),
	    SunLight != nullptr ? SunLight->Intensity : 0.0f,
	    SunLight != nullptr ? SunLight->GetComponentRotation().Pitch : 0.0f,
	    SunLight != nullptr ? SunLight->GetComponentRotation().Yaw : 0.0f,
	    bUseSunTemperature ? SunTemperature : 0.0f,
	    SunLight != nullptr ? SunLight->DynamicShadowCascades : 0,
	    FillLight != nullptr ? FillLight->Intensity : 0.0f, ExposureBias,
	    HeightFog != nullptr ? HeightFog->FogDensity : 0.0f,
	    SkyLight != nullptr ? SkyLight->Intensity : 0.0f, HdriSkyIntensity,
	    CVar != nullptr ? CVar->GetInt() : -1,
	    GetActiveReflectionCaptureCount(), DisabledDuplicateLights, ReflectionRefreshes,
	    *FactoryGI::TierName(FactoryGI::GetActiveTier()), FactoryGI::GetActiveTier(),
	    FactoryGI::GetRequestedTier(), FactoryGI::IsFallbackActive() ? 1 : 0,
	    *FactoryGI::GetCVarLine());
}

void AFactorySceneLighting::DisableDuplicateSceneLighting()
{
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return;
	}

	DisabledDuplicateLights = 0;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Other = *It;
		if (Other == nullptr || Other == this)
		{
			continue;
		}

		// 地图模板自带一套（DirectionalLight_0 / SkyAtmosphere_0 / SkyLight_0 / ExponentialHeightFog_0），
		// AFactoryWorldView 又自带一盏太阳 + 一盏补光：全部关掉，只留本 Actor 这一套。
		bool bTouched = false;
		if (UDirectionalLightComponent* Directional = Other->FindComponentByClass<UDirectionalLightComponent>())
		{
			Directional->SetVisibility(false);
			Directional->SetIntensity(0.0f);
			Directional->SetCastShadows(false);
			bTouched = true;
		}
		if (USkyLightComponent* OtherSkyLight = Other->FindComponentByClass<USkyLightComponent>())
		{
			OtherSkyLight->SetRealTimeCapture(false);
			OtherSkyLight->SetIntensity(0.0f);
			OtherSkyLight->SetVisibility(false);
			bTouched = true;
		}
		if (USkyAtmosphereComponent* OtherAtmosphere = Other->FindComponentByClass<USkyAtmosphereComponent>())
		{
			OtherAtmosphere->SetVisibility(false);
			bTouched = true;
		}
		if (UExponentialHeightFogComponent* OtherFog = Other->FindComponentByClass<UExponentialHeightFogComponent>())
		{
			OtherFog->SetVisibility(false);
			bTouched = true;
		}
		if (UVolumetricCloudComponent* Cloud = Other->FindComponentByClass<UVolumetricCloudComponent>())
		{
			// 体积云是模板自带的，1080p 一遍 CloudView 就吃掉 0.2~0.4 ms，本阶段预算不要它。
			Cloud->SetVisibility(false);
			bTouched = true;
		}
		if (UStaticMeshComponent* MeshComponent = Other->FindComponentByClass<UStaticMeshComponent>())
		{
			const UStaticMesh* Mesh = MeshComponent->GetStaticMesh();
			const FString MeshPath = Mesh != nullptr ? Mesh->GetPathName() : FString();
			if (MeshPath.Contains(TEXT("SM_SkySphere")))
			{
				// 引擎模板的巨型天空球（默认材质 = 世界网格），会在地平线上画一圈白格子。
				MeshComponent->SetVisibility(false);
				bTouched = true;
			}
			else if (MeshPath.Contains(TEXT("Template_Map_Floor")) && GroundMaterial != nullptr)
			{
				// 模板自带的大地板：换成地面材质，远景不再是白格子。
				MeshComponent->SetMaterial(0, GroundMaterial);
				MeshComponent->SetCastShadow(false);
				bTouched = true;
			}
		}
		if (bTouched)
		{
			++DisabledDuplicateLights;
		}
	}

	UE_LOG(LogSceneLighting, Display, TEXT("[S10.1] scene lighting took over: %d duplicate light actor(s) off"),
	       DisabledDuplicateLights);
}

void AFactorySceneLighting::ApplySunSettings()
{
	if (SunLight == nullptr)
	{
		return;
	}
	SunLight->SetWorldRotation(FRotator(SunPitch, SunYaw, 0.0f));
	SunLight->SetIntensity(SunIntensity);
	// S21: physical sun temperature (3800 K dusk) instead of a hand-picked colour.
	SunLight->SetUseTemperature(bUseSunTemperature);
	if (bUseSunTemperature)
	{
		SunLight->SetTemperature(SunTemperature);
	}
	else
	{
		SunLight->SetLightColor(SunColor);
	}
	SunLight->SetAtmosphereSunLight(true);
	SunLight->SetAtmosphereSunLightIndex(0);
	SunLight->SetForwardShadingPriority(1);
	SunLight->SetDynamicShadowDistanceMovableLight(ShadowDistanceCm);
	SunLight->SetDynamicShadowCascades(ShadowCascades);
	SunLight->SetCascadeDistributionExponent(1.6f);
	SunLight->SetCascadeTransitionFraction(0.08f);
	SunLight->SetShadowDistanceFadeoutFraction(0.15f);
	SunLight->ShadowResolutionScale = ShadowResolutionScale;
	// W5 吉卜力：阴影软化。1.4° 的手电筒硬边是写实工业场景的选择；吉卜力要的是
	// 「暖光从侧面漫过来」的柔边，3.2° 的太阳张角把 CSM 的 PCF 伞面直接拉宽，
	// 不需要加阴影分辨率（帧时间不变，甚至更省）。
	SunLight->SetLightSourceAngle(GhibliSunSourceAngleDeg);
	if (IConsoleVariable* Vsm = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Shadow.Virtual.Enable")))
	{
		// VSM + 3.2° 张角 = 带半影的软阴影（吉卜力阴影边缘要有过渡，不能是一刀切）。
		Vsm->Set(1, ECVF_SetByGameSetting);
	}
}

void AFactorySceneLighting::ApplyFillLightSettings()
{
	if (FillLight == nullptr)
	{
		return;
	}
	FillLight->SetVisibility(bUseFillLight);
	FillLight->SetIntensity(bUseFillLight ? FillLightIntensity : 0.0f);
	FillLight->SetWorldRotation(FRotator(FillLightPitch, FillLightYaw, 0.0f));
	FillLight->SetLightColor(FillLightColor);
	FillLight->SetAtmosphereSunLight(false);
	FillLight->SetForwardShadingPriority(0);
	FillLight->SetCastShadows(false);
}

void AFactorySceneLighting::ApplyAtmosphereSettings()
{
	if (SkyAtmosphere == nullptr)
	{
		return;
	}
	SkyAtmosphere->SetVisibility(true);
	// Rayleigh/Mie 保持引擎默认（= 模板地图 SkyAtmosphere actor 的默认值），只加一点空气透视。
	SkyAtmosphere->MultiScatteringFactor = 1.0f;
	SkyAtmosphere->AerialPespectiveViewDistanceScale = 1.6f;
	SkyAtmosphere->SetWorldLocation(FVector(0.0f, 0.0f, -6000.0f));
}

void AFactorySceneLighting::ApplySkyLightSettings()
{
	if (SkyLight == nullptr)
	{
		return;
	}
	SkyLight->SetVisibility(true);
	SkyLight->SetIntensity(SkyLightIntensity);
	// W5 吉卜力：「暖光 + 冷影」的标志性配色。太阳是 4650 K 的暖白，天光压成偏蓝的
	// 环境色，阴影面因此带上蓝紫，而受光面保持奶油色 —— 两者的色温差就是验收指标
	// 「高光与阴影色温差 >= 800 K」。
	SkyLight->SetLightColor(GhibliSkyLightTint);
	SkyLight->SkyDistanceThreshold = 150000.0f;
	SkyLight->bLowerHemisphereIsBlack = false;
	SkyLight->LowerHemisphereColor = FLinearColor(0.05f, 0.065f, 0.09f);

	// S21: a configured HDRI wins (写实远景天空 + 环境光); SkyAtmosphere stays as the
	// atmosphere layer. Without one we keep S10.1's realtime scene capture.
	if (HdriCubemap != nullptr)
	{
		SkyLight->SetRealTimeCapture(false);
		SkyLight->SourceType = ESkyLightSourceType::SLS_SpecifiedCubemap;
		SkyLight->SetCubemap(HdriCubemap);
		SkyLight->SourceCubemapAngle = HdriCubemapAngle;
		SkyLight->CubemapResolution = 256;
		// The HDRI is physically much brighter than the captured twilight sky, so it
		// uses its own intensity (default 0.55) instead of the S10.1 2.2.
		SkyLight->SetIntensity(HdriSkyIntensity);
		UE_LOG(LogSceneLighting, Display, TEXT("[S21] SkyLight source = HDRI cubemap (%s) intensity=%.2f"),
		       *HdriAssetPath, HdriSkyIntensity);
	}
	else
	{
		SkyLight->SourceType = ESkyLightSourceType::SLS_CapturedScene;
		SkyLight->SetRealTimeCapture(true);
		SkyLight->CubemapResolution = 128;
	}
	SkyLight->SetCaptureIsDirty();
}

void AFactorySceneLighting::SetHdriCubemap(UTextureCube* Cubemap)
{
	HdriCubemap = Cubemap;
	ApplySkyLightSettings();
}

bool AFactorySceneLighting::LoadConfiguredHdri()
{
	if (HdriAssetPath.IsEmpty())
	{
		HdriCubemap = nullptr;
		return false;
	}
	UTextureCube* Loaded = LoadObject<UTextureCube>(nullptr, *HdriAssetPath);
	if (Loaded == nullptr)
	{
		HdriCubemap = nullptr;
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[S21] HDRI missing: %s (fallback to realtime SkyLight capture)"), *HdriAssetPath);
		return false;
	}
	HdriCubemap = Loaded;
	UE_LOG(LogSceneLighting, Display, TEXT("[S21] HDRI loaded: %s"), *HdriAssetPath);
	return true;
}

FString AFactorySceneLighting::GetHdriDescription() const
{
	if (!IsHdriConfigured())
	{
		return TEXT("not-configured (realtime capture)");
	}
	return FString::Printf(TEXT("%s loaded=%d"), *HdriAssetPath, HdriCubemap != nullptr ? 1 : 0);
}

void AFactorySceneLighting::ApplyFogSettings()
{
	if (HeightFog == nullptr)
	{
		return;
	}
	HeightFog->SetVisibility(true);
	HeightFog->SetFogDensity(FogDensity);
	HeightFog->SetFogHeightFalloff(FMath::Max(0.001f, CVarFogFalloff.GetValueOnGameThread()));
	HeightFog->SetFogInscatteringColor(FogInscatteringColor);
	HeightFog->SetDirectionalInscatteringColor(FogDirectionalColor);
	// turn 55: 8.0 配上 1.2 的体积雾后，黄金时段镜头正对 5° 太阳时整幅被 in-scattering
	// 冲成一片奶白（只在朝太阳的方向发生，正午看不出来）。收到 24 让光晕收在太阳附近。
	HeightFog->SetDirectionalInscatteringExponent(24.0f);
	HeightFog->SetDirectionalInscatteringStartDistance(2500.0f);
	HeightFog->SetStartDistance(0.0f);
	HeightFog->SetFogMaxOpacity(0.92f);
	HeightFog->SetVolumetricFog(false);
	HeightFog->SetSkyAtmosphereAmbientContributionColorScale(FLinearColor(1.0f, 1.0f, 1.06f, 1.0f));
}

void AFactorySceneLighting::ApplyPostProcessSettings()
{
	if (PostProcess == nullptr)
	{
		return;
	}
	FPostProcessSettings& S = PostProcess->Settings;

	// 曝光：手动（固定），否则黄昏场景会被自动曝光抬成灰白色，画面基调就跑掉了。
	S.bOverride_AutoExposureMethod = true;
	S.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
	S.bOverride_AutoExposureBias = true;
	S.AutoExposureBias = ExposureBias;

	// Bloom：青色灯条/太阳盘发光全靠它（数量级：MI_Accent 自发光 18）。
	S.bOverride_BloomIntensity = true;
	S.BloomIntensity = BloomIntensity;
	S.bOverride_BloomThreshold = true;
	S.BloomThreshold = 0.6f;

	// 环境光遮蔽：机器贴地/箱体交界的接触阴影，工业场景的可读性主要靠它。
	S.bOverride_AmbientOcclusionIntensity = true;
	S.AmbientOcclusionIntensity = AOIntensity;
	S.bOverride_AmbientOcclusionRadius = true;
	S.AmbientOcclusionRadius = 55.0f;
	S.bOverride_AmbientOcclusionPower = true;
	S.AmbientOcclusionPower = 2.0f;
	S.bOverride_AmbientOcclusionBias = true;
	S.AmbientOcclusionBias = 3.0f;
	S.bOverride_AmbientOcclusionFadeDistance = true;
	S.AmbientOcclusionFadeDistance = 40000.0f;
	S.bOverride_AmbientOcclusionMipBlend = true;
	S.AmbientOcclusionMipBlend = 0.6f;

	// 色调映射 / 对比度 / 饱和度：黄昏工业风的「冷暗部 + 暖高光」。
	S.bOverride_ToneCurveAmount = true;
	S.ToneCurveAmount = 1.0f;
	S.bOverride_ColorContrast = true;
	S.ColorContrast = FVector4(ColorContrast, ColorContrast, ColorContrast * 1.04f, 1.0f);
	S.bOverride_ColorSaturation = true;
	S.ColorSaturation = FVector4(ColorSaturation, ColorSaturation * 0.99f, ColorSaturation * 1.05f, 1.0f);
	S.bOverride_ColorGain = true;
	S.ColorGain = FVector4(0.99f, 1.0f, 1.04f, 1.0f);

	// W5 吉卜力（只在 Flat 档；realistic 保持 W4 的原值做同机位 A/B）：
	//   · ColorOffset：抬黑。直接给蓝紫偏移，阴影不会被压成纯黑（验收 p1 >= 0.04），
	//     同时把暗部往冷色推 —— 吉卜力的阴影是蓝紫的，不是灰的。
	//   · ColorGain：高光偏奶油（暖），和冷暗部形成色温对比。
	//   · ColorGamma：<1 抬中暗调，画面更「透气」。
	if (LookPreset == EFactoryLookPreset::Flat)
	{
		S.bOverride_ColorOffset = true;
		const float LiftK = CVarLookLift.GetValueOnGameThread();
		S.ColorOffset = FVector4(GhibliShadowLift.R * LiftK, GhibliShadowLift.G * LiftK, GhibliShadowLift.B * LiftK, 0.0f);
		S.bOverride_ColorGain = true;
		S.ColorGain = FVector4(GhibliHighlightGain.R, GhibliHighlightGain.G,
		                       GhibliHighlightGain.B, 1.0f);
		S.bOverride_ColorGamma = true;
		const float GammaK = CVarLookGamma.GetValueOnGameThread();
		S.ColorGamma = FVector4(GammaK, GammaK, GammaK, 1.0f);
	}
	else
	{
		S.bOverride_ColorOffset = false;
		S.bOverride_ColorGamma = false;
	}

	S.bOverride_VignetteIntensity = true;
	// 按需求关闭屏幕暗角（曾：Flat 档 0.20 / 写实档 0.32）。
	S.VignetteIntensity = 0.f;
	S.bOverride_MotionBlurAmount = true;
	S.MotionBlurAmount = 0.0f;
	// W6：胶片颗粒 / 色差显式归零（引擎默认已是 0；防止场景里的 PP 体积或资产把它打开）。
	S.bOverride_FilmGrainIntensity = true;
	S.FilmGrainIntensity = 0.0f;
	S.bOverride_SceneFringeIntensity = true;
	S.SceneFringeIntensity = 0.0f;

	// W0：Flat 档的全屏后处理（Day 4 的 PP_Flat）。资产没建就跳过，只在日志里告警一次，
	// 不影响写实档 —— 建好资产、重启编辑器后这条自动生效，不用再改代码。
	if (FlatPostProcessMID == nullptr && !bFlatPostProcessWarned)
	{
		const TCHAR* FlatPPPath = TEXT("/Game/Environment/PostProcess/PP_Flat.PP_Flat");
		if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, FlatPPPath))
		{
			FlatPostProcessMID = UMaterialInstanceDynamic::Create(Base, this);
			UE_LOG(LogSceneLighting, Display, TEXT("[W0] PP_Flat loaded: %s"), FlatPPPath);
		}
		else
		{
			bFlatPostProcessWarned = true;
			UE_LOG(LogSceneLighting, Warning,
			       TEXT("[W0] missing %s - Flat 档暂不做全屏平面化后处理（建好资产即生效）"), FlatPPPath);
		}
	}
	if (FlatPostProcessMID != nullptr)
	{
		// EffectStrength 是 PP_Flat 里的标量参数：1 = 全量平面化，0 = 关。
		const float FlatStrength = (LookPreset == EFactoryLookPreset::Flat) ? 1.0f : 0.0f;
		FlatPostProcessMID->SetScalarParameterValue(TEXT("EffectStrength"), FlatStrength);
		// W6：色阶只留轻微混合（Soft 0.25、24 级），地面渐变不再出现 12 级硬台阶。
		// 参数名 Soft / Steps 与 Tools/art/w5_build_assets.py 里 PP_Flat 的标量一致。
		FlatPostProcessMID->SetScalarParameterValue(
		    TEXT("Soft"), FMath::Clamp(CVarLookFlatPosterizeSoft.GetValueOnGameThread(), 0.0f, 1.0f));
		FlatPostProcessMID->SetScalarParameterValue(
		    TEXT("Steps"), FMath::Clamp(CVarLookFlatPosterizeSteps.GetValueOnGameThread(), 2.0f, 64.0f));
		PostProcess->AddOrUpdateBlendable(FlatPostProcessMID, 1.0f);
	}
}

// ---------------------------------------------------------------------------
// E3 大气写实化：体积云 / 体积雾 / 时段 HDRI 天空 / 调色 LUT
//
// 数据流（全部走 cvar + 组件字段，没有烘焙资产）：
//   MI_Cloud_E3   ← UVolumetricCloudComponent.Material     （云：引擎 m_SimpleVolumetricCloud
//                                                            的实例，S48 三张 mask 接在
//                                                            pattern / mask / height 三个槽）
//   T_Sky_E3_*    ← SkyLight（SLS_SpecifiedCubemap 光源）+ HDRI 天球（bIsSky unlit 材质）
//   T_LUT_E3_*    ← PostProcessSettings.ColorGradingLUT
// ---------------------------------------------------------------------------
namespace
{
// turn 34: 1 = keep the VolumetricCloud on the engine's own procedural cloud material
// (no MI_Cloud_E3, no pattern textures) - the easy, purely computed cloud path.
static TAutoConsoleVariable<int32> CVarLookCloudEngineMaterial(
    TEXT("world.look.clouds.engine"), 0,   // turn 50: MI_Cloud_E3 again (the engine material ignored our params)
    TEXT("turn 34: 1 = engine procedural cloud material, 0 = the S48 MI_Cloud_E3 cloud."),
    ECVF_Cheat);

// turn 43: the engine Volumetrics plugin's painted volumetric cloud material.
static TAutoConsoleVariable<int32> CVarLookCloudPlugin(
    TEXT("world.look.clouds.plugin"), 0,   // turn 48: the plugin MI is a volume-actor material, it does not render on VolumetricCloud
    TEXT("turn 43: 1 = Volumetrics plugin PaintClouds volumetric material, 0 = MI_Cloud_E3."),
    ECVF_Cheat);

const TCHAR* const E3CloudDomeMaterialPath =
    TEXT("/Game/Environment/Atmosphere/M_SkyCumulus.M_SkyCumulus");

const TCHAR* const E3CloudMaterialPath =
    TEXT("/Game/Environment/Atmosphere/MI_Cloud_E3.MI_Cloud_E3");
const TCHAR* const E3SkyDomeMaterialPath =
    TEXT("/Game/Environment/Atmosphere/M_SkyDome_HDRI.M_SkyDome_HDRI");

// turn 5: gradient sky dome (visible sky when no HDRI cubemap is active)
const TCHAR* const E3SkyGradientMaterialPath =
    TEXT("/Game/Environment/Atmosphere/M_SkyGradient.M_SkyGradient");

// turn 16: 0 = gradient dome, 1 = the downloaded GoodSky base material
static TAutoConsoleVariable<int32> CVarLookSkyGoodSky(
    TEXT("world.look.sky.goodsky"), 0,
    TEXT("turn 16: 1 = use the downloaded GoodSky material on the sky dome."),
    ECVF_Cheat);

// turn 38: the downloaded GoodSkyV3 blueprint sky (stylised dome + its own clouds).
// When it is on, the volumetric cloud component and our gradient dome both step aside.
static TAutoConsoleVariable<int32> CVarLookSkyGoodSkyBP(
    TEXT("world.look.sky.goodskybp"), 0,
    TEXT("turn 38: 1 = spawn BP_GoodSkyV3 as the sky; 0 = the built-in gradient/volumetric sky."),
    ECVF_Cheat);

// turn 40: 1 = keep our volumetric cloud layer above the GoodSky dome (tunable),
// 0 = the blueprint owns the whole sky.
static TAutoConsoleVariable<int32> CVarLookSkyKeepClouds(
    TEXT("world.look.sky.keepclouds"), 1,
    TEXT("turn 40: 1 = volumetric clouds stay on above the GoodSky dome; 0 = GoodSky only."),
    ECVF_Cheat);

// turn 41: 1 = the painted cumulus sky dome is the visible sky (its clouds always show).
static TAutoConsoleVariable<int32> CVarLookSkyCloudDome(
    TEXT("world.look.sky.clouddome"), 0,   // turn 51: the dome mesh never renders on this project
    TEXT("turn 41: 1 = painted cumulus sky dome, 0 = the old gradient dome."),
    ECVF_Cheat);

// turn 53: ONE switch that owns the cloud decision.
//   0 = volumetric clouds only   (legacy: gradient dome + MI_Cloud_E3, the grainy path)
//   1 = painted cumulus dome only (default; the volumetric layer is switched off -> grain-free)
//   2 = both                     (painted dome as the backdrop, volumetric clouds on top)
// world.look.sky.clouddome=1 still forces the painted dome on top of any mode (legacy switch).
static TAutoConsoleVariable<int32> CVarLookSkyMode(
    TEXT("world.look.sky.mode"), 1,
    TEXT("turn 53: 0 = volumetric clouds only, 1 = painted cumulus dome only (volumetric off), "
         "2 = both."),
    ECVF_Cheat);

int32 E3SkyMode()
{
	return FMath::Clamp(CVarLookSkyMode.GetValueOnGameThread(), 0, 2);
}

bool E3WantsPaintedDome()
{
	return E3SkyMode() != 0 || CVarLookSkyCloudDome.GetValueOnGameThread() != 0;
}
static const TCHAR* const GoodSkyDomeMaterialPath =

    TEXT("/Game/GoodSkyV3/Resources/Materials/M_GoodSky_Base.M_GoodSky_Base");

/** /Game/Environment/Textures/Atmosphere/Sky/T_Sky_E3_<slug> */
FString SkyAssetPath(const TCHAR* Slug)
{
	return FString::Printf(TEXT("/Game/Environment/Textures/Atmosphere/Sky/T_Sky_E3_%s.T_Sky_E3_%s"),
	                       Slug, Slug);
}

FString LutAssetPath(const FString& Preset)
{
	const FString Name = FString::Printf(TEXT("T_LUT_E3_%s"), *Preset);
	return FString::Printf(TEXT("/Game/Environment/Textures/Atmosphere/LUT/%s.%s"), *Name, *Name);
}

/**
 * 太阳高度角 + 上/下午 → 一张天空 HDRI 的短名。返回单一 slug：同一时刻只可能命中一张。
 * 10 张进表；overcast / storm 只在 world.atmos sky <name> 强制指定时使用。
 */
const TCHAR* PickSkySlug(float Elevation, float Hours)
{
	const bool bAfternoon = Hours >= 12.0f;
	if (Elevation >= 50.0f)
	{
		return TEXT("noon");
	}
	if (Elevation >= 12.0f)
	{
		return bAfternoon ? TEXT("afternoon") : TEXT("morning");
	}
	if (Elevation >= 3.0f)
	{
		return bAfternoon ? TEXT("golden") : TEXT("sunrise");
	}
	if (Elevation >= -1.0f)
	{
		return bAfternoon ? TEXT("sunset") : TEXT("sunrise");
	}
	if (Elevation >= -10.0f)
	{
		return bAfternoon ? TEXT("twilight") : TEXT("predawn");
	}
	if (Elevation >= -30.0f)
	{
		// E2d：−25.2° 是「有月光」与「纯星空」的分界，原值 −25 把月亮刚出来的那半小时
		// 直接切进 starry（没有月光档）。−30 让 moonlit 覆盖到 −30°。
		return TEXT("moonlit");
	}
	return TEXT("starry");
}
} // namespace

void AFactorySceneLighting::ApplyAtmosphereExtensions()
{
	// turn 38: the downloaded GoodSkyV3 sky blueprint owns the sky and its clouds.
	// turn 53: the painted cumulus dome is resolved and re-asserted FIRST, so nothing later in
	// this function (GoodSky blueprint, cloud layer, fog, LUT) can leave it hidden.
	ApplySkyDomeParameters();
	const bool bPaintedSkyWanted = E3WantsPaintedDome();
	const int32 SkyMode = E3SkyMode();
	static TWeakObjectPtr<AActor> GGoodSkyActor;
	// 包体裁剪防御：类加载失败后不再每次调用都 LoadObject，且只报一条 [ASSET] 警告；
	// 渐变天球继续当可见天空（既有回落，不动它）。
	static bool GGoodSkyBlueprintMissing = false;
	static bool GGoodSkyBlueprintWarned = false;
	if (CVarLookSkyGoodSkyBP.GetValueOnGameThread() != 0)
	{
		const bool bHave = GGoodSkyActor.IsValid();
		if (!bHave && !GGoodSkyBlueprintMissing)
		{
			if (UClass* GoodSkyClass = LoadObject<UClass>(
			        nullptr, TEXT("/Game/GoodSkyV3/Blueprints/BP_GoodSkyV3.BP_GoodSkyV3_C")))
			{
				FActorSpawnParameters SkyParams;
				SkyParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				GGoodSkyActor = GetWorld()->SpawnActor<AActor>(GoodSkyClass, FVector::ZeroVector,
				                                               FRotator::ZeroRotator, SkyParams);
				UE_LOG(LogSceneLighting, Display, TEXT("[E3][SKY] GoodSkyV3 blueprint spawned=%d"),
				       GGoodSkyActor.IsValid() ? 1 : 0);
			}
			else
			{
				GGoodSkyBlueprintMissing = true;
				if (!GGoodSkyBlueprintWarned)
				{
					GGoodSkyBlueprintWarned = true;
					UE_LOG(LogSceneLighting, Warning,
					       TEXT("[ASSET] missing %s - asset not cooked (photoreal packs removed); "
					            "the built-in gradient dome stays the visible sky"),
					       TEXT("/Game/GoodSkyV3/Blueprints/BP_GoodSkyV3.BP_GoodSkyV3_C"));
				}
			}
		}
		if (GGoodSkyActor.IsValid())
		{
			// turn 53: the painted dome wins; only the legacy path yields to the GoodSky blueprint.
			if (SkyDome != nullptr && !bPaintedSkyWanted)
			{
				SkyDome->SetVisibility(false);
			}
			if (VolumetricCloud != nullptr)
			{
				VolumetricCloud->SetVisibility(CVarLookSkyKeepClouds.GetValueOnGameThread() != 0);   // turn 40: our clouds stay on top of GoodSky
			}
		}
	}
	// turn 20: World_Edge haze ring - four sparse volumes parked far outside the play area
	if (CVarLookWorldEdge.GetValueOnGameThread() != 0 && !bWorldEdgeSpawned)
	{
		bWorldEdgeSpawned = true;
		UMaterialInterface* EdgeMat = LoadObject<UMaterialInterface>(
		    nullptr, TEXT("/Game/World_Edge/Material/MI_SparseVolumeMaterial_Inst_1.MI_SparseVolumeMaterial_Inst_1"));
		for (int32 EdgeIndex = 0; EdgeIndex < 4; ++EdgeIndex)
		{
			const float EdgeAngle = static_cast<float>(EdgeIndex) * 90.0f * PI / 180.0f;
			const float EdgeRadius = 900000.0f;   // 9 km out, outside the play area
			const FVector EdgeLocation(FMath::Cos(EdgeAngle) * EdgeRadius,
			                           FMath::Sin(EdgeAngle) * EdgeRadius, 15000.0f);
			FActorSpawnParameters EdgeParams;
			EdgeParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AHeterogeneousVolume* EdgeVolume = GetWorld()->SpawnActor<AHeterogeneousVolume>(
			    AHeterogeneousVolume::StaticClass(), EdgeLocation, FRotator::ZeroRotator, EdgeParams);
			if (EdgeVolume == nullptr)
			{
				continue;
			}
			EdgeVolume->SetActorScale3D(FVector(600.0f, 600.0f, 120.0f));   // safe size, far out
			if (UHeterogeneousVolumeComponent* EdgeComp =
			        EdgeVolume->FindComponentByClass<UHeterogeneousVolumeComponent>())
			{
				if (EdgeMat != nullptr)
				{
					EdgeComp->SetMaterial(0, EdgeMat);
				}
			}
			UE_LOG(LogSceneLighting, Display, TEXT("[E3][EDGE] heterogeneous volume %d at %.0f m"),
			       EdgeIndex, EdgeRadius / 100.0f);
		}
	}
	// ---- 1. 体积云 ----
	// W7：world.look.clouds.volumetric 0 = 整层云关闭（r.VolumetricCloud 同步关），用于 A/B。
	// turn 53: world.look.sky.mode 1 = the painted dome is the only cloud layer (no volumetric
	// grain). If the painted material is missing, the volumetric clouds stay on so the sky is not
	// left empty - that fallback is logged in ApplySkyDomeParameters().
	bool bCloudOn = bCloudEnabled && CVarLookCloudsVolumetric.GetValueOnGameThread() != 0;
	if (SkyMode == 1 && bPaintedSkyWanted && CloudDomeMaterial != nullptr)
	{
		bCloudOn = false;
	}
	if (VolumetricCloud != nullptr)
	{
		if (IConsoleVariable* CloudCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VolumetricCloud")))
		{
			CloudCVar->Set(bCloudOn ? 1 : 0, ECVF_SetByCode);
		}
		VolumetricCloud->SetVisibility(bCloudOn);
		// W7：地面云影（太阳的 cloud shadow map，有 GPU 成本）；bCloudOn 关时一起关。
		if (SunLight != nullptr)
		{
			const bool bWantCloudShadow = bCloudOn && CVarLookCloudShadow.GetValueOnGameThread() != 0;
			if (SunLight->bCastCloudShadows != bWantCloudShadow)
			{
				SunLight->bCastCloudShadows = bWantCloudShadow;
				SunLight->MarkRenderStateDirty();
			}
		}
		if (bCloudOn)
		{
			if (CloudMaterial == nullptr)
			{
				// turn 35: 1 = the engine's own procedural volumetric cloud material (3D noise computed
				// in the shader, no pattern textures); 0 = the S48 MI_Cloud_E3 cloud.
				const bool bEngineCloud = CVarLookCloudEngineMaterial.GetValueOnGameThread() != 0;
				// turn 43: three cloud materials, picked by cvar.
				const TCHAR* CloudPath = E3CloudMaterialPath;
				if (CVarLookCloudEngineMaterial.GetValueOnGameThread() != 0)
				{
					CloudPath = TEXT("/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud.m_SimpleVolumetricCloud");
				}
				else if (CVarLookCloudPlugin.GetValueOnGameThread() != 0)
				{
					CloudPath = TEXT("/Volumetrics/Content/Sky/Materials/MI_VolumetricCloud_02_Profiles_PaintClouds_Morning.MI_VolumetricCloud_02_Profiles_PaintClouds_Morning");
				}
				if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, CloudPath))
				{
					CloudMaterial = UMaterialInstanceDynamic::Create(Base, this);
					UE_LOG(LogSceneLighting, Display, TEXT("[E3][CLOUD] material %s"), CloudPath);
				}
				else if (!bAtmosphereWarned)
				{
					bAtmosphereWarned = true;
					UE_LOG(LogSceneLighting, Warning,
					       TEXT("[E3][CLOUD] missing %s - clouds stay on the engine default material"),
					       CloudPath);
				}
			}
			if (CloudMaterial != nullptr)
			{
				// turn 9：覆盖/密度决定「有没有云、云实不实」，Noise1/2_Coordinates 决定「云团多大、
				// 竖着长还是横着摊」。W 是烘焙进 MI_Cloud_E3 的偏置（Noise1 = 7.0，Noise2 = -6.0），
				// 这里原样保留，只改 XYZ。
				const float Noise1XY = FMath::Max(0.1f, CVarLookCloudNoise1XY.GetValueOnGameThread());
				const float Noise1Z = FMath::Max(0.1f, CVarLookCloudNoise1Z.GetValueOnGameThread());
				const float Noise2XY = FMath::Max(0.1f, CVarLookCloudNoise2XY.GetValueOnGameThread());
				const float Noise2Z = FMath::Max(0.1f, CVarLookCloudNoise2Z.GetValueOnGameThread());
				CloudMaterial->SetScalarParameterValue(TEXT("Cloud_GlobalCoverage"), CloudCoverage);
				CloudMaterial->SetScalarParameterValue(TEXT("Cloud_GlobalDensity"), CloudGlobalDensity);
				CloudMaterial->SetScalarParameterValue(TEXT("Layout_CloudGlobalScale"),
				                                         CVarLookCloudScale.GetValueOnGameThread());
				CloudMaterial->SetVectorParameterValue(
					TEXT("Noise1_Coordinates"),
					FLinearColor(Noise1XY, Noise1XY, Noise1Z, CVarLookCloudNoise1Bias.GetValueOnGameThread()));
				CloudMaterial->SetVectorParameterValue(
					TEXT("Noise2_Coordinates"),
					FLinearColor(Noise2XY, Noise2XY, Noise2Z, CVarLookCloudNoise2Bias.GetValueOnGameThread()));
				CloudMaterial->SetVectorParameterValue(
				    TEXT("Layout_GlobalTexturePlacement"),
				    FLinearColor(CloudWindOffset.X, CloudWindOffset.Y, 0.0f, 0.0f));
				VolumetricCloud->SetMaterial(CloudMaterial);
			}
			VolumetricCloud->SetLayerBottomAltitude(CloudBottomAltitudeKm);
			VolumetricCloud->SetLayerHeight(CloudLayerHeightKm);
		}
	}

	// ---- 2. 体积雾（高度雾 + 体积散射分量）：远景空气透视 ----
	if (HeightFog != nullptr)
	{
		if (IConsoleVariable* FogCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VolumetricFog")))
		{
			FogCVar->Set(bVolumetricFogEnabled ? 1 : 0, ECVF_SetByCode);
		}
		HeightFog->SetVolumetricFog(bVolumetricFogEnabled);
		HeightFog->SetVolumetricFogScatteringDistribution(0.32f);
		HeightFog->SetVolumetricFogExtinctionScale(VolumetricFogExtinction);
		// 同上：twilight 时把体积雾减半，避免低角度太阳把整片雾打亮成白墙。
		// Twilight = exp(-(elev/9)^2) 只在 ±9° 内非零，正午/深夜都不受影响。

		HeightFog->SetVolumetricFogAlbedo(FColor(196, 210, 232));
		HeightFog->SetVolumetricFogEmissive(FLinearColor(0.0f, 0.0f, 0.0f));
		HeightFog->SetVolumetricFogDistance(VolumetricFogDistanceKm * 100000.0f);
		HeightFog->SetVolumetricFogStartDistance(0.0f);
		HeightFog->SetVolumetricFogNearFadeInDistance(0.0f);
	}

	// ---- 3. 调色 LUT ----
	if (PostProcess != nullptr)
	{
		FPostProcessSettings& S = PostProcess->Settings;
		if (bLutEnabled)
		{
			if (LutTexture == nullptr)
			{
				LoadLutPreset(LutPreset);
			}
			S.bOverride_ColorGradingLUT = true;
			S.ColorGradingLUT = LutTexture;
			S.bOverride_ColorGradingIntensity = true;
			// W7：Flat 档 LUT 强度 = world.look.lut（降低奶油/黄绿偏色）；其它档仍用 LutIntensity。
			S.ColorGradingIntensity = LutTexture != nullptr
			    ? ((LookPreset == EFactoryLookPreset::Flat) ? CVarLookLut.GetValueOnGameThread() : LutIntensity)
			    : 0.0f;
		}
		else
		{
			S.bOverride_ColorGradingLUT = true;
			S.ColorGradingLUT = nullptr;
			S.bOverride_ColorGradingIntensity = true;
			S.ColorGradingIntensity = 0.0f;
		}
	}

	ApplySkyDomeParameters();
}

bool AFactorySceneLighting::LoadLutPreset(const FString& Preset)
{
	const FString Path = LutAssetPath(Preset);
	UTexture* Loaded = LoadObject<UTexture>(nullptr, *Path);
	if (Loaded == nullptr)
	{
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[E3][LUT] missing %s (run Tools/art/import_e3_atmosphere.py)"), *Path);
		return false;
	}
	LutTexture = Loaded;
	UE_LOG(LogSceneLighting, Display, TEXT("[E3][LUT] %s intensity=%.2f"), *Path, LutIntensity);
	return true;
}

void AFactorySceneLighting::ApplySkyDomeParameters()
{
	// turn 55 (P0 package): the packaged build never printed the [E3][SKY] cloud-dome line, so log
	// the entry state once - it tells us whether the CVar, the component or the material is the one
	// that is missing in a cooked build (an editor-only success is not evidence).
	if (!bSkyDomeEntryLogged)
	{
		bSkyDomeEntryLogged = true;
		UE_LOG(LogSceneLighting, Display,
		       TEXT("[E3][SKY] dome enter: comp=%s mesh=%s skyMode=%d clouddomeCVar=%d paintedWanted=%d "
		            "baseMat=%s mid=%s"),
		       SkyDome != nullptr ? TEXT("valid") : TEXT("null"),
		       (SkyDome != nullptr && SkyDome->GetStaticMesh() != nullptr) ? TEXT("valid") : TEXT("null"),
		       E3SkyMode(), CVarLookSkyCloudDome.GetValueOnGameThread(),
		       E3WantsPaintedDome() ? 1 : 0,
		       CloudDomeBaseMaterial != nullptr ? TEXT("valid") : TEXT("null"),
		       CloudDomeMaterial != nullptr ? TEXT("valid") : TEXT("null"));
	}
	if (SkyDome == nullptr)
	{
		return;
	}

	// turn 41: painted cumulus dome. The volumetric cloud layer never shows overhead (a thin
	// slab only reads as a horizon band), so the visible sky is a painted cumulus panorama.
	// ---- turn 53: ONE authoritative decision for the painted cumulus dome ----
	// world.look.sky.mode: 0 = volumetric only, 1 = painted dome only (default), 2 = both.
	// Everything this branch needs is re-asserted on EVERY call, so neither the constructor's
	// SetVisibility(false), nor the GoodSky blueprint, nor the cloud layer can keep it hidden.
	if (E3WantsPaintedDome())
	{
		if (CloudDomeMaterial == nullptr)
		{
			// turn 55 (P0 package fix): prefer the CDO hard reference (cooked), fall back to the
			// path for editor-time recovery. Never load the material out of the level package.
			UMaterialInterface* DomeBase = CloudDomeBaseMaterial;
			if (DomeBase == nullptr)
			{
				DomeBase = LoadObject<UMaterialInterface>(nullptr, E3CloudDomeMaterialPath);
				if (DomeBase != nullptr)
				{
					CloudDomeBaseMaterial = DomeBase;
				}
			}
			if (DomeBase != nullptr)
			{
				CloudDomeMaterial = UMaterialInstanceDynamic::Create(DomeBase, this);
				AuditPaintedDomeMaterial(DomeBase, E3CloudDomeMaterialPath);
			}
			else if (!bAtmosphereWarned)
			{
				bAtmosphereWarned = true;
				UE_LOG(LogSceneLighting, Warning,
				       TEXT("[E3][SKY] missing cloud dome material %s - the gradient dome stays the "
				            "visible sky and the volumetric clouds stay on"),
				       E3CloudDomeMaterialPath);
			}
		}
		if (CloudDomeMaterial != nullptr)
		{
			const float DomeRadiusM = ApplyPaintedDomeRenderState();
			// Unlit + two-sided are material properties (C++ cannot flip them without recompiling the
			// shader), so AuditPaintedDomeMaterial() logs them once and warns when it is single-sided.
			// turn 55: M_SkyCumulus was rebuilt as a procedural gradient + 3-layer cumulus mask, so
			// the palette has to be pushed from here - nothing is baked into the plate any more,
			// and NightFactor is what finally lets the sky get dark.
			const float SkyNight = FMath::Clamp(LastAppliedNightFactor, 0.0f, 1.0f);
			CloudDomeMaterial->SetVectorParameterValue(
			    TEXT("HorizonFadeColor"),
			    FMath::Lerp(DayFogColor, NightFogColor, SkyNight));
			CloudDomeMaterial->SetScalarParameterValue(TEXT("HorizonFadeStart"), PaintedDomeFadeStart);
			CloudDomeMaterial->SetScalarParameterValue(TEXT("HorizonFadeEnd"), PaintedDomeFadeEnd);
			CloudDomeMaterial->SetScalarParameterValue(TEXT("SkyYaw"), SkyDomeYaw);
			CloudDomeMaterial->SetScalarParameterValue(TEXT("NightFactor"), SkyNight);
			// turn 55: the dome is unlit, so it cannot answer the sun by itself.  Dim it while the sun
			// is low (golden hour / twilight) - otherwise the sky outruns the ground and the frame
			// reads as washed-out white (the "奶白" defect).
			const float SkyGainT = FMath::Clamp((LastAppliedSunElevationDeg - 2.0f) / 22.0f, 0.0f, 1.0f);
			CloudDomeMaterial->SetScalarParameterValue(TEXT("SkyDayGain"),
			                                           FMath::Lerp(0.47f, 1.0f, SkyGainT));
			CloudDomeMaterial->SetVectorParameterValue(
			    TEXT("SkyZenithColor"),
			    FLinearColor(FMath::Max(0.0f, CVarLookSkyZenithR.GetValueOnGameThread()),
			                 FMath::Max(0.0f, CVarLookSkyZenithG.GetValueOnGameThread()),
			                 FMath::Max(0.0f, CVarLookSkyZenithB.GetValueOnGameThread()),
			                 1.0f));
			CloudDomeMaterial->SetVectorParameterValue(
			    TEXT("SkyHorizonColor"),
			    FLinearColor(FMath::Max(0.0f, CVarLookSkyHorizonR.GetValueOnGameThread()),
			                 FMath::Max(0.0f, CVarLookSkyHorizonG.GetValueOnGameThread()),
			                 FMath::Max(0.0f, CVarLookSkyHorizonB.GetValueOnGameThread()),
			                 1.0f));
			SkyDome->SetVisibility(true);
			LogPaintedDomeState(E3SkyMode(), DomeRadiusM);
			return;   // <- nothing after this point may hide the painted dome
		}
	}

	// turn 5: no HDRI -> the gradient dome is the visible sky
	if (true)   // turn 5: gradient dome is the visible sky (HDRI keeps feeding the SkyLight)
	{
		if (SkyGradientMaterial == nullptr)
		{
			const bool bGoodSky = CVarLookSkyGoodSky.GetValueOnGameThread() != 0;
			const TCHAR* DomePath = bGoodSky ? GoodSkyDomeMaterialPath : E3SkyGradientMaterialPath;
			if (UMaterialInterface* GradientBase = LoadObject<UMaterialInterface>(nullptr, DomePath))
			{
				SkyGradientMaterial = UMaterialInstanceDynamic::Create(GradientBase, this);
				// viewed from inside: a negative X scale flips the winding for single-sided sky materials
				SkyDome->SetRelativeScale3D(bGoodSky ? FVector(-100000.0f, 100000.0f, 100000.0f) : FVector(100000.0f, 100000.0f, 100000.0f));
				SkyDome->SetMaterial(0, SkyGradientMaterial);
				UE_LOG(LogSceneLighting, Display, TEXT("[E3][SKY] gradient dome material %s"), E3SkyGradientMaterialPath);
			}
		}
		if (SkyGradientMaterial != nullptr)
		{
			// turn 9：天顶 / 地平线渐变颜色走 world.look.sky.*（推给已存在的 MID，可见性逻辑
			// 保持不变：渐变天球仍是可见天空）。
			SkyGradientMaterial->SetVectorParameterValue(
			    TEXT("SkyZenithColor"),
			    FLinearColor(FMath::Max(0.0f, CVarLookSkyZenithR.GetValueOnGameThread()),
			                 FMath::Max(0.0f, CVarLookSkyZenithG.GetValueOnGameThread()),
			                 FMath::Max(0.0f, CVarLookSkyZenithB.GetValueOnGameThread()), 1.0f));
			SkyGradientMaterial->SetVectorParameterValue(
			    TEXT("SkyHorizonColor"),
			    FLinearColor(FMath::Max(0.0f, CVarLookSkyHorizonR.GetValueOnGameThread()),
			                 FMath::Max(0.0f, CVarLookSkyHorizonG.GetValueOnGameThread()),
			                 FMath::Max(0.0f, CVarLookSkyHorizonB.GetValueOnGameThread()), 1.0f));
			SkyDome->SetVisibility(true);
			return;
		}
	}
	if (SkyDomeMaterial == nullptr)
	{
		UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, E3SkyDomeMaterialPath);
		if (Base == nullptr)
		{
			if (!bAtmosphereWarned)
			{
				bAtmosphereWarned = true;
				UE_LOG(LogSceneLighting, Warning,
				       TEXT("[E3][SKY] missing sky dome material %s (run "
				            "Tools/art/make_e3_sky_material.py); the procedural SkyAtmosphere "
				            "stays as the visible sky"),
				       E3SkyDomeMaterialPath);
			}
			SkyDome->SetVisibility(false);
			return;
		}
		SkyDomeMaterial = UMaterialInstanceDynamic::Create(Base, this);
		SkyDome->SetMaterial(0, SkyDomeMaterial);
	}
	SkyDomeMaterial->SetScalarParameterValue(TEXT("SkyIntensity"), SkyDomeIntensity);
	SkyDomeMaterial->SetScalarParameterValue(TEXT("SkyYaw"), SkyDomeYaw);
	if (HdriCubemap != nullptr)
	{
		SkyDomeMaterial->SetTextureParameterValue(TEXT("SkyCubemap"), HdriCubemap);
	}
	// E3：默认关。bIsSky 天球在 5.8 上没有把 HDRI 合成进画面（domeint 0.15 与 0.5 逐像素同亮度），
	// 保留代码 + world.atmos dome 1 供排查；天空由 SkyAtmosphere + 体积雾/云承担。
	SkyDome->SetVisibility(bShowSkyDome && HdriCubemap != nullptr);
}

float AFactorySceneLighting::ApplyPaintedDomeRenderState()
{
	// A 20 km dome is exactly the kind of primitive that gets culled: distance cull, bounds cull,
	// occlusion and scene captures are the four suspects for "material loads in the editor but the
	// dome never shows in game". Re-assert all of them on every apply instead of trusting the
	// constructor state that later SetVisibility/SetMaterial calls may have overwritten.
	const float RadiusM = 20000.0f;   // encloses the 8 km far-ground plate and the play area
	if (UStaticMesh* Mesh = SkyDome->GetStaticMesh())
	{
		const float MeshRadiusCm = FMath::Max(1.0f, Mesh->GetBounds().SphereRadius);
		// positive uniform scale: the painted material is audited for two-sidedness above; a
		// negative scale would mirror the equirect projection and move the painted sun.
		const float DomeScale = (RadiusM * 100.0f) / MeshRadiusCm;
		SkyDome->SetRelativeScale3D(FVector(DomeScale, DomeScale, DomeScale));
	}
	SkyDome->SetBoundsScale(1000.0f);
	SkyDome->bNeverDistanceCull = true;
	SkyDome->SetCullDistance(0.0f);
	SkyDome->bHiddenInSceneCapture = false;
	SkyDome->SetRenderInMainPass(true);
	SkyDome->bUseAsOccluder = false;
	SkyDome->SetCastShadow(false);
	SkyDome->bCastDynamicShadow = false;
	SkyDome->SetReceivesDecals(false);
	SkyDome->SetCanEverAffectNavigation(false);
	SkyDome->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	if (CloudDomeMaterial != nullptr && SkyDome->GetMaterial(0) != CloudDomeMaterial.Get())
	{
		// turn 53: re-attach on every apply. The old code only filled this slot while creating the
		// MID, so any later SetMaterial on the component silently won the argument.
		SkyDome->SetMaterial(0, CloudDomeMaterial);
	}
	if (!SkyDome->IsVisible())
	{
		SkyDome->SetVisibility(true);
	}
	return RadiusM;
}

void AFactorySceneLighting::AuditPaintedDomeMaterial(UMaterialInterface* Base, const TCHAR* Path)
{
	if (Base == nullptr)
	{
		return;
	}
	const bool bTwoSided = Base->IsTwoSided();
	bCloudDomeTwoSided = bTwoSided;
	UE_LOG(LogSceneLighting, Display,
	       TEXT("[E3][SKY] cloud dome material %s two_sided=%d blend=%d (0=opaque 1=masked "
	            "2=translucent) - expected: unlit + two_sided + surface"),
	       Path, bTwoSided ? 1 : 0, static_cast<int32>(Base->GetBlendMode()));
	if (!bTwoSided)
	{
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[E3][SKY] %s is SINGLE-SIDED: the camera sits inside the 20 km dome, so every "
		            "triangle is a back face and the dome is invisible. Tick Two Sided on the material "
		            "(Tools/make_e3_sky_cumulus_dome.py) - until then the gradient dome "
		            "stays the visible sky."),
		       Path);
	}
}

void AFactorySceneLighting::LogPaintedDomeState(int32 SkyMode, float RadiusM)
{
	const bool bVisible = SkyDome != nullptr && SkyDome->IsVisible();
	const int32 LogKey = SkyMode * 100000 + (bVisible ? 10000 : 0) +
	                     (bCloudDomeTwoSided ? 1000 : 0) + FMath::RoundToInt(RadiusM / 100.0f);
	if (LogKey == LastSkyDomeLogKey)
	{
		return;
	}
	LastSkyDomeLogKey = LogKey;
	UE_LOG(LogSceneLighting, Display,
	       TEXT("[E3][SKY] cloud dome visible=%d material=%s radiusM=%.0f mode=%d two_sided=%d "
	            "fade=%.2f..%.2f"),
	       bVisible ? 1 : 0, E3CloudDomeMaterialPath, RadiusM, SkyMode, bCloudDomeTwoSided ? 1 : 0,
	       PaintedDomeFadeStart, PaintedDomeFadeEnd);
}

void AFactorySceneLighting::UpdateSkyForTimeOfDay(float Elevation, float Hours)
{
	if (!bElevationSky)
	{
		ApplySkyDomeParameters();
		return;
	}
	const TCHAR* Slug = PickSkySlug(Elevation, Hours);
	if (CurrentSkyName.Equals(Slug, ESearchCase::IgnoreCase) && HdriCubemap != nullptr)
	{
		ApplySkyDomeParameters();
		return;
	}
	const FString Path = SkyAssetPath(Slug);
	UTextureCube* Loaded = LoadObject<UTextureCube>(nullptr, *Path);
	if (Loaded == nullptr)
	{
		if (!bAtmosphereWarned)
		{
			bAtmosphereWarned = true;
			UE_LOG(LogSceneLighting, Warning,
			       TEXT("[E3][SKY] missing %s (run Tools/art/import_e3_atmosphere.py); "
			            "SkyLight keeps the previous source"),
			       *Path);
		}
		return;
	}
	HdriAssetPath = Path;
	CurrentSkyName = Slug;
	++SkySwitchCount;
	SetHdriCubemap(Loaded);   // SkyLight source + capture dirty
	ApplySkyDomeParameters();
	UE_LOG(LogSceneLighting, Display,
	       TEXT("[E3][SKY] slot=%s elev=%.1fdeg hour=%.2f -> %s (switch #%d)"), Slug, Elevation, Hours,
	       *Path, SkySwitchCount);
}

// W7：world.look.* → 状态量。云参数两种档位都用；颜色/雾/色温/高光增益只在 Flat 档写入（realistic 保持原值）。
// 只能在 SetLookPreset 存好写实基线之后调用，否则基线会被这里的 Flat 数值污染。
void AFactorySceneLighting::ApplyLookCVarState()
{
	CloudCoverage = FMath::Clamp(CVarLookCloudCoverage.GetValueOnGameThread(), 0.0f, 1.0f);
	CloudGlobalDensity = FMath::Max(0.0f, CVarLookCloudDensity.GetValueOnGameThread());
	CloudBottomAltitudeKm = FMath::Max(0.5f, CVarLookCloudBottomKm.GetValueOnGameThread());
	CloudLayerHeightKm = FMath::Max(0.5f, CVarLookCloudHeightKm.GetValueOnGameThread());
	if (LookPreset != EFactoryLookPreset::Flat)
	{
		return;
	}
	ColorSaturation = FMath::Max(0.0f, CVarLookSat.GetValueOnGameThread());
	ColorContrast = FMath::Max(0.0f, CVarLookContrast.GetValueOnGameThread());
	BloomIntensity = FMath::Max(0.0f, CVarLookBloom.GetValueOnGameThread());
	FogDensity = PresetSavedFogDensity * FMath::Max(0.0f, CVarLookFogScale.GetValueOnGameThread());
	SunTemperature = FMath::Clamp(CVarLookSunK.GetValueOnGameThread(), 1000.0f, 15000.0f);
	GhibliHighlightGain = FLinearColor(CVarLookGainR.GetValueOnGameThread(), CVarLookGainG.GetValueOnGameThread(),
	                                   CVarLookGainB.GetValueOnGameThread());
}

bool AFactorySceneLighting::LookCVarsChanged()
{
	const float Now[LookCVarCount] = {
		CVarLookSat.GetValueOnGameThread(),
		CVarLookContrast.GetValueOnGameThread(),
		CVarLookBloom.GetValueOnGameThread(),
		CVarLookLut.GetValueOnGameThread(),
		CVarLookFogScale.GetValueOnGameThread(),
		CVarLookGainR.GetValueOnGameThread(),
		CVarLookGainG.GetValueOnGameThread(),
		CVarLookGainB.GetValueOnGameThread(),
		CVarLookGamma.GetValueOnGameThread(),
		CVarLookLift.GetValueOnGameThread(),
		CVarLookSunK.GetValueOnGameThread(),
		CVarLookSunLowK.GetValueOnGameThread(),
		static_cast<float>(CVarLookCloudsVolumetric.GetValueOnGameThread()),
		CVarLookCloudCoverage.GetValueOnGameThread(),
		CVarLookCloudDensity.GetValueOnGameThread(),
		CVarLookCloudBottomKm.GetValueOnGameThread(),
		CVarLookCloudHeightKm.GetValueOnGameThread(),
		CVarLookCloudScale.GetValueOnGameThread(),
		static_cast<float>(CVarLookCloudShadow.GetValueOnGameThread()),
		CVarLookCloudNoise1XY.GetValueOnGameThread(),
		CVarLookCloudNoise1Z.GetValueOnGameThread(),
		CVarLookCloudNoise2XY.GetValueOnGameThread(),
		CVarLookCloudNoise2Z.GetValueOnGameThread(),
		CVarLookCloudNoise1Bias.GetValueOnGameThread(),
		CVarLookCloudNoise2Bias.GetValueOnGameThread(),
		CVarLookSkyZenithR.GetValueOnGameThread(),
		CVarLookSkyZenithG.GetValueOnGameThread(),
		CVarLookSkyZenithB.GetValueOnGameThread(),
		CVarLookSkyHorizonR.GetValueOnGameThread(),
		CVarLookSkyHorizonG.GetValueOnGameThread(),
		CVarLookSkyHorizonB.GetValueOnGameThread(),
		static_cast<float>(CVarLookSkyMode.GetValueOnGameThread()),
		static_cast<float>(CVarLookSkyCloudDome.GetValueOnGameThread()),
	};
	bool bSame = bLookCVarSnapshotValid;
	for (int32 Index = 0; bSame && Index < LookCVarCount; ++Index)
	{
		bSame = (Now[Index] == LookCVarSnapshot[Index]);
	}
	if (bSame)
	{
		return false;
	}
	for (int32 Index = 0; Index < LookCVarCount; ++Index)
	{
		LookCVarSnapshot[Index] = Now[Index];
	}
	bLookCVarSnapshotValid = true;
	return true;
}

void AFactorySceneLighting::SetCloudEnabled(bool bEnabled)
{
	bCloudEnabled = bEnabled;
	ApplyAtmosphereExtensions();
}

void AFactorySceneLighting::SetCloudCoverage(float Coverage)
{
	CloudCoverage = FMath::Clamp(Coverage, 0.0f, 1.0f);
	ApplyAtmosphereExtensions();
}

void AFactorySceneLighting::SetCloudAltitudeKm(float BottomKm, float LayerHeightKm)
{
	CloudBottomAltitudeKm = FMath::Max(0.5f, BottomKm);
	CloudLayerHeightKm = FMath::Max(0.5f, LayerHeightKm);
	ApplyAtmosphereExtensions();
}

void AFactorySceneLighting::SetCloudWindOffset(float X, float Y)
{
	CloudWindOffset = FVector2D(X, Y);
	ApplyAtmosphereExtensions();
}

void AFactorySceneLighting::SetVolumetricFogEnabled(bool bEnabled)
{
	bVolumetricFogEnabled = bEnabled;
	ApplyAtmosphereExtensions();
}

void AFactorySceneLighting::SetLutEnabled(bool bEnabled)
{
	bLutEnabled = bEnabled;
	ApplyAtmosphereExtensions();
}

void AFactorySceneLighting::SetLutPreset(const FString& Preset)
{
	LutPreset = Preset;
	LutTexture = nullptr;
	ApplyAtmosphereExtensions();
}

void AFactorySceneLighting::SetSkyAuto(bool bAuto)
{
	bElevationSky = bAuto;
	if (!bAuto)
	{
		CurrentSkyName.Reset();
	}
	ApplyTimeOfDay(LastAppliedHours >= 0.0f ? LastAppliedHours : 12.0f);
	ApplyAtmosphereExtensions();
}

void AFactorySceneLighting::ForceSky(const FString& Slug)
{
	if (Slug.IsEmpty() || Slug.Equals(TEXT("auto"), ESearchCase::IgnoreCase))
	{
		bElevationSky = true;
		CurrentSkyName.Reset();
		ApplyTimeOfDay(LastAppliedHours >= 0.0f ? LastAppliedHours : 12.0f);
		return;
	}
	const FString Path = SkyAssetPath(*Slug);
	UTextureCube* Loaded = LoadObject<UTextureCube>(nullptr, *Path);
	if (Loaded == nullptr)
	{
		UE_LOG(LogSceneLighting, Warning, TEXT("[E3][SKY] ForceSky: missing %s"), *Path);
		return;
	}
	bElevationSky = false;
	HdriAssetPath = Path;
	CurrentSkyName = Slug;
	++SkySwitchCount;
	SetHdriCubemap(Loaded);
	ApplySkyDomeParameters();
	UE_LOG(LogSceneLighting, Display, TEXT("[E3][SKY] forced %s"), *Path);
}

FString AFactorySceneLighting::DescribeAtmosphere() const
{
	const float LUTIntensity =
	    PostProcess != nullptr ? PostProcess->Settings.ColorGradingIntensity : 0.0f;
	return FString::Printf(
	    TEXT("clouds=%d coverage=%.2f density=%.4f layer=%.1f-%.1fkm wind=(%.1f,%.1f) | "
	         "volfog=%d ext=%.2f dist=%.0fkm | sky=%s auto=%d dome=%.3f yaw=%.0f | "
	         "lut=%d(%s) %.2f | dome=%d | cascades=%d dist=%.0fm"),
	    bCloudEnabled ? 1 : 0, CloudCoverage, CloudGlobalDensity, CloudBottomAltitudeKm,
	    CloudBottomAltitudeKm + CloudLayerHeightKm, CloudWindOffset.X, CloudWindOffset.Y,
	    bVolumetricFogEnabled ? 1 : 0, VolumetricFogExtinction, VolumetricFogDistanceKm,
	    CurrentSkyName.IsEmpty() ? TEXT("-") : *CurrentSkyName, bElevationSky ? 1 : 0,
	    SkyDomeIntensity, SkyDomeYaw, bLutEnabled ? 1 : 0, *LutPreset, LUTIntensity,
	    bShowSkyDome ? 1 : 0, ShadowCascades, ShadowDistanceCm / 100.0f);
}

// ---------------------------------------------------------------------------
// Phase 2：昼夜交替。所有曲线都以「太阳高度角」为自变量（而不是钟点），
// 这样日出/日落附近的变化慢、正午快，雾/天空/曝光在 24 小时里连续无跳变。
// ---------------------------------------------------------------------------
void AFactorySceneLighting::ApplyTimeOfDay(float Hours)
{
	if (!bDayNightCycle)
	{
		return;
	}

	float Wrapped = FMath::Fmod(Hours, 24.0f);
	if (Wrapped < 0.0f)
	{
		Wrapped += 24.0f;
	}

	// 20 分钟/天时每帧约 0.0003 小时；跳过无变化的帧，避免每帧重写雾/后处理。
	constexpr float MinHourDelta = 0.0002f;
	if (LastAppliedHours >= 0.0f && FMath::Abs(Wrapped - LastAppliedHours) < MinHourDelta)
	{
		return;
	}
	const float PreviousHours = LastAppliedHours;

	float MaxElevation = 62.0f;
	if (const UWorldClockSubsystem* Clock = UWorldClockSubsystem::Get(this))
	{
		MaxElevation = Clock->MaxSunElevationDegrees;
	}
	const float Elevation = UWorldClockSubsystem::ComputeSunElevationDegrees(Wrapped, MaxElevation);
	const float Night = UWorldClockSubsystem::ComputeNightFactor(Elevation);
	const float Twilight = FMath::Exp(-FMath::Square(Elevation / 9.0f));
	const float HourAngle = (Wrapped - 12.0f) * 15.0f;

	// ---- 太阳：12:00 在正上方（pitch=-Max），6:00/18:00 贴地平线 ----
	// 低角度时强度按 sin(elev) 衰减，但 13° 以上就回到 S30 定稿的 12.5，保持原亮度。
	const float SunScale = Elevation > 0.0f
	                           ? FMath::Clamp(FMath::Sin(FMath::DegreesToRadians(Elevation)) * 4.0f + 0.25f,
	                                          0.0f, 1.0f)
	                           : 0.0f;
	if (SunLight != nullptr)
	{
		SunLight->SetWorldRotation(FRotator(-Elevation, SunYaw + HourAngle, 0.0f));
		SunLight->SetIntensity(SunIntensity * SunScale);
		const float Warmth = FMath::Clamp(Elevation / 55.0f, 0.0f, 1.0f);
		if (bUseSunTemperature)
		{
			// E2d：色温曲线不变（地平线 3200K → 正午 6200K），但按 SunTempSaturation 去饱和。
			// 3200K 的物理光是 (1.00, 0.62, 0.36) 这种橙，直接当光源色 + 暖雾 + 暖天空
			// 三层叠起来就成了「整片红棕」。这里把光源色往自身亮度插值：色相仍在，饱和度降下来。
			// W7：Flat 档色温 = 地平线 world.look.suntemp.low → 正午 world.look.suntemp（中性日光）；其它档原值。
			const float TempK = (LookPreset == EFactoryLookPreset::Flat)
			    ? FMath::Lerp(CVarLookSunLowK.GetValueOnGameThread(), SunTemperature, Warmth)
			    : FMath::Lerp(3200.0f, 6200.0f, Warmth);
			FLinearColor WarmColor = FLinearColor::MakeFromColorTemperature(TempK);
			const float WarmLum = WarmColor.GetLuminance();
			const FLinearColor Neutral(WarmLum, WarmLum, WarmLum, 1.0f);
			SunLight->SetUseTemperature(false);
			SunLight->SetLightColor(FMath::Lerp(Neutral, WarmColor,
			                                    FMath::Clamp(SunTempSaturation, 0.0f, 1.0f)));
		}
		else
		{
			SunLight->SetUseTemperature(false);
			SunLight->SetLightColor(FMath::Lerp(FLinearColor(1.0f, 0.52f, 0.30f),
			                                    FLinearColor(1.0f, 0.97f, 0.92f), Warmth));
		}
		LastSunIntensity = SunIntensity * SunScale;
	}

	// ---- 补光：白天是 S30 的冷色补光，夜里转成高角度冷月光 ----
	if (FillLight != nullptr)
	{
		FillLight->SetVisibility(bUseFillLight);
		// 方向光主次：白天太阳优先，夜里月光优先。两者始终不同优先级，
		// 既消除编辑器告警，也保证半透明/体积雾选中的是当前主光。
		const bool bSunDominant = SunScale > 0.01f;
		SunLight->SetForwardShadingPriority(bSunDominant ? 1 : 0);
		FillLight->SetForwardShadingPriority(bSunDominant ? 0 : 1);
		// turn 55: 0.2 -> 1.4.  (0.6 still left golden ground at 0.32 on the hilly seed)  At golden hour the sun is only ~5 deg up, so the diffuse ground is
		// lit almost entirely by this bounce term - without the extra push the near field went
		// dark while the (unlit) sky stayed bright, and the frame range blew past the acceptance
		// window (天/中/地亮度差 < 0.15).
		FillLight->SetIntensity(FMath::Lerp(FillLightIntensity * (1.0f + 1.4f * Twilight),
		                                    MoonLightIntensity, Night));
		FillLight->SetWorldRotation(FRotator(FMath::Lerp(FillLightPitch, -46.0f, Night),
		                                     FillLightYaw + 180.0f * Night, 0.0f));
		FillLight->SetLightColor(FMath::Lerp(FillLightColor, MoonLightColor, Night));
	}

	// ---- 天空光：HDRI 环境光随昼夜衰减；可见天空由 SkyAtmosphere 跟着太阳自动变暗 ----
	if (SkyLight != nullptr)
	{
		const float BaseSky = HdriCubemap != nullptr ? HdriSkyIntensity : SkyLightIntensity;
		const float SkyScale = FMath::Lerp(1.1f, NightSkyLightScale, Night);
		SkyLight->SetIntensity(BaseSky * SkyScale);
		LastSkyIntensity = BaseSky * SkyScale;
	}

	// ---- 雾：白天偏蓝灰、黄昏暖橙、夜里深蓝且更厚 ----
	if (HeightFog != nullptr)
	{
		// W7：Flat 档雾倍数 = world.look.fogscale（远景不发灰）；其它档 1.0。
		const float FogLookScale = (LookPreset == EFactoryLookPreset::Flat) ? CVarLookFogScale.GetValueOnGameThread() : 1.0f;
		const float Density =
		    FMath::Lerp(DayFogDensity, NightFogDensity, Night) * (1.0f + 0.1f * Twilight) * FogLookScale;
		// R7：world.fog.density >= 0 时用它覆盖（同一份二进制扫密度；<0 保持昼夜插值）。
		const float DensityOverride = CVarFogDensityOverride.GetValueOnGameThread();
		const float BaseDensity = DensityOverride >= 0.0f ? DensityOverride : Density;
		// R7：高度衰减由 Tick 算进 FogAltitudeFade；密度/不透明度这一帧只在这里写一次。
		const float AppliedDensity = BaseDensity * FogAltitudeFade;
		checkf(AppliedDensity >= 0.0f, TEXT("R7: fog density must be non-negative, got %.6f"), AppliedDensity);
		HeightFog->SetFogDensity(AppliedDensity);
		const float Falloff = CVarFogFalloff.GetValueOnGameThread();
		checkf(Falloff > 0.0f, TEXT("R7: fog height falloff must be positive, got %.5f"), Falloff);
		HeightFog->SetFogHeightFalloff(FMath::Max(0.001f, Falloff));
		const float FadeT = FMath::Clamp((1.0f - FogAltitudeFade) / 0.82f, 0.0f, 1.0f);
		HeightFog->SetFogMaxOpacity(FMath::Lerp(0.92f, 0.35f, FadeT));
		{
			const float FogStartCm = FMath::Max(0.0f, CVarFogStart.GetValueOnGameThread());
			checkf(FogStartCm >= 0.0f, TEXT("R7: fog start distance must be non-negative, got %.2f"), FogStartCm);
			HeightFog->SetStartDistance(FogStartCm);
		}
		if (SkyAtmosphere != nullptr)
		{
			const float ApScale = FMath::Max(0.0f, CVarSkyApScale.GetValueOnGameThread());
			checkf(ApScale >= 0.0f, TEXT("R7: aerial-perspective scale must be non-negative, got %.4f"), ApScale);
			SkyAtmosphere->AerialPespectiveViewDistanceScale = ApScale;
		}
		FLinearColor FogColor = FMath::Lerp(DayFogColor, NightFogColor, Night);
		// E2d：twilight 权重从写死的 0.85 降到 TwilightFogWeight（默认 0.45）。
		// 0.85 时黄金时段 73 % 的雾色是 (0.17,0.105,0.085) 这种红棕，远景整片发红。
		FogColor = FMath::Lerp(FogColor, TwilightFogColor, Twilight * TwilightFogWeight);
		HeightFog->SetFogInscatteringColor(FogColor);
		// R7：地平线暗带的另一半在「雾散射色比天穹暗」。这里按 world.fog.ambient 放大
		// SkyAtmosphere ambient 项（只提亮雾的散射，不改密度、不改地形光照）。
		const float FogAmbientScale = FMath::Max(0.0f, CVarFogAmbientScale.GetValueOnGameThread());
		checkf(FogAmbientScale >= 0.0f, TEXT("R7: fog ambient scale must be non-negative, got %.4f"), FogAmbientScale);
		HeightFog->SetSkyAtmosphereAmbientContributionColorScale(
		    FLinearColor(1.0f * FogAmbientScale, 1.0f * FogAmbientScale, 1.06f * FogAmbientScale, 1.0f));

		// turn 55: 原来的 DirColor 白天写死暖橙 (1.0,0.82,0.62)，于是正午远山前面那条空气
		// 透视带是暖灰色 —— 在蓝天底下读起来像烟霾（画面里那条横带）。改成「太阳高 = 冷蓝、
		// 太阳低 = 暖橙」：正午是空气，黄金时段才发暖。
		const float CoolWarm = FMath::Clamp((Elevation - 2.0f) / 40.0f, 0.0f, 1.0f);
		FLinearColor DirColor = FMath::Lerp(FLinearColor(1.00f, 0.82f, 0.62f),
		                                    FLinearColor(0.78f, 0.86f, 1.00f), CoolWarm);
		DirColor = FMath::Lerp(DirColor, FLinearColor(0.20f, 0.30f, 0.55f), Night);
		DirColor = FMath::Lerp(DirColor, FLinearColor(1.0f, 0.58f, 0.34f),
		                       Twilight * TwilightDirWeight);
		HeightFog->SetDirectionalInscatteringColor(DirColor);
		// turn 55: 体积雾反照率按昼夜插值（SetupScene 里写死的是白天的 (196,210,232)）。
		// 不做这一步时，月光会把整片体积雾点亮：night 地面 0.43 / mid 0.41，
		// noon-night 地面差只剩 0.19（要求 >0.40）。
		{
			const FLinearColor FogAlbedo = FMath::Lerp(FLinearColor(0.769f, 0.824f, 0.910f),
			                                          FLinearColor(VolumetricFogAlbedoNightR, VolumetricFogAlbedoNightG,
			                                                       VolumetricFogAlbedoNightB),
			                                          Night);
			// turn 55: 低角度太阳把整片体积雾打亮成白墙（黄金时段实测整幅奶白、mid 0.77）。
			// Twilight 只在 ±9° 内非零，正午/深夜的密度不受影响。
			const float FogExt = VolumetricFogExtinction * (1.0f - 0.55f * Twilight);
			// 只在值真的变了才 push —— 每帧写 volume fog 参数会让历史帧失效，
			// perf 的 after_atmosphere_again 档实测 p50 36 ms（相当于每帧重建体积雾）。
			auto PushVolumeFog = [this](const FLinearColor& Alb, float Ext)
			{
				if (FMath::IsNearlyEqual(Alb.R, LastVolumetricFogAlbedoR, 1e-4f) &&
				    FMath::IsNearlyEqual(Alb.G, LastVolumetricFogAlbedoG, 1e-4f) &&
				    FMath::IsNearlyEqual(Alb.B, LastVolumetricFogAlbedoB, 1e-4f) &&
				    FMath::IsNearlyEqual(Ext, LastVolumetricFogExtinction, 1e-4f))
				{
					return;
				}
				LastVolumetricFogAlbedoR = Alb.R;
				LastVolumetricFogAlbedoG = Alb.G;
				LastVolumetricFogAlbedoB = Alb.B;
				LastVolumetricFogExtinction = Ext;
				HeightFog->SetVolumetricFogAlbedo(Alb.ToFColor(true));
				HeightFog->SetVolumetricFogExtinctionScale(Ext);
			};
			PushVolumeFog(FogAlbedo, FogExt);
		}
		LastFogDensity = Density;
	}

	// ---- 曝光 / 饱和度 / 对比度：E2d 黄金时段调色 ----
	// 手动曝光是固定的，而 5° 太阳只有正午 sin(5°)/sin(62°) = 8.7 % 的照度，
	// 于是黄金时段整帧线性亮度只有 0.02（正午 0.29）。这里按 twilight 权重补曝光，
	// 同时把饱和度压下来（0.85 → ≤0.55），避免「补亮 = 更橙」。
	//
	// E2d 第二版：补偿必须只作用在「太阳还在地平线上」的黄金时段。日落之后场景由天空光
	// 主导，NightExposureBoostEV 本来就在抬曝光，再叠一层 twilight 补偿会把黄昏冲成白雾
	// （实测：dusk 地面中位亮度 0.16 → 0.62，整帧发白）。GoldenWeight 在 +1.5° 以上为 1、
	// -1.5° 以下收在 0.25（留一点暮光亮），黄昏回到 E3 的量级。
	if (PostProcess != nullptr)
	{
		FPostProcessSettings& S = PostProcess->Settings;
		const float DayScale = FMath::Clamp((Elevation - 2.0f) / 50.0f, 0.0f, 1.0f);
		// E2d：-0.5 → -0.1 EV。正午地面中位亮度实测 0.29（目标 0.35-0.5）。
		const float DayExposureTrim = -0.1f * DayScale;
		// E2d 第二版：地平线以下不再补曝光（原下限 0.25 在黄昏仍 +0.24 EV），改为压暗。
		const float GoldenWeight = FMath::Clamp(Elevation / 3.0f + 0.5f, 0.0f, 1.0f);
		const float BelowHorizon = 1.0f - GoldenWeight;
		const float TwilightExposure = TwilightExposureEV * Twilight * GoldenWeight;
		const float DuskExposure = DuskExposureEV * Twilight * BelowHorizon;
		S.bOverride_AutoExposureBias = true;
		S.AutoExposureBias = ExposureBias + DayExposureTrim + TwilightExposure + DuskExposure +
		                     NightExposureBoostEV * Night * Night;

		const float TwilightSat = FMath::Clamp(Twilight * GoldenWeight, 0.0f, 1.0f);
		const float SatScale = FMath::Lerp(1.0f, FMath::Clamp(TwilightSaturation, 0.0f, 2.0f),
		                                   TwilightSat);
		const float ContrastScale = FMath::Lerp(1.0f, FMath::Clamp(TwilightContrast, 0.2f, 2.0f),
		                                        TwilightSat);
		const float Sat = ColorSaturation * SatScale;
		const float Contrast = ColorContrast * ContrastScale;
		S.bOverride_ColorSaturation = true;
		S.ColorSaturation = FVector4(Sat, Sat * 0.99f, Sat * 1.05f, 1.0f);
		S.bOverride_ColorContrast = true;
		S.ColorContrast = FVector4(Contrast, Contrast, Contrast * 1.04f, 1.0f);
		const FLinearColor TintGain = FMath::Lerp(FLinearColor::White, TwilightColorGain, TwilightSat);
		S.bOverride_ColorGain = true;
		// W7：Flat 档高光增益 = world.look.gain.*（中性偏冷）；其它档保持原 0.99 / 1.00 / 1.04。
		const FLinearColor BaseGain = (LookPreset == EFactoryLookPreset::Flat)
		    ? GhibliHighlightGain : FLinearColor(0.99f, 1.0f, 1.04f);
		S.ColorGain = FVector4(BaseGain.R * TintGain.R, BaseGain.G * TintGain.G, BaseGain.B * TintGain.B, 1.0f);
		LastAppliedTwilightExposure = TwilightExposure + DuskExposure;
		LastAppliedTwilight = Twilight;
	}

	// 手动跳时刻（world.time / 读档）时重渲运行时反射球：否则金属面上还是上一时刻的天空。
	if (bSetupDone && PreviousHours >= 0.0f && FMath::Abs(Wrapped - PreviousHours) > 0.5f)
	{
		RefreshReflectionCaptures(/*bFastRender=*/true);
	}

	LastAppliedHours = Wrapped;
	LastAppliedNightFactor = Night;
	// turn 55: the dome drives its own "low sun = darker sky" from this (it is unlit).
	LastAppliedSunElevationDeg = Elevation;

	// E3：12 张全天时段 HDRI 按「太阳高度角 + 上/下午」选一张（同一时刻只有一个 cubemap）
	UpdateSkyForTimeOfDay(Elevation, Wrapped);
	const FString Phase = UWorldClockSubsystem::ComputePhaseName(Wrapped);
	if (!Phase.Equals(LastPhaseName))
	{
		LastPhaseName = Phase;
		UE_LOG(LogSceneLighting, Display,
		       TEXT("[DAYNIGHT] %s hour=%05.2f elev=%.1fdeg sun=%.2f sky=%.2f fog=%.4f"),
		       *Phase, Wrapped, Elevation, LastSunIntensity, LastSkyIntensity, LastFogDensity);
	}
}

void AFactorySceneLighting::SetDayNightCycle(bool bEnabled)
{
	if (bDayNightCycle == bEnabled)
	{
		return;
	}
	bDayNightCycle = bEnabled;
	LastAppliedHours = -1.0f;

	if (!bEnabled)
	{
		// 回到 S30 的静态黄昏观感（world.look 之后仍可手动调）。
		ReapplyLook();
	}
	else if (const UWorldClockSubsystem* Clock = UWorldClockSubsystem::Get(this))
	{
		ApplyTimeOfDay(Clock->GetTimeOfDayHours());
	}
	UE_LOG(LogSceneLighting, Display, TEXT("[DAYNIGHT] day/night cycle %s"),
	       bEnabled ? TEXT("on") : TEXT("off"));
}

FString AFactorySceneLighting::DescribeTimeOfDay() const
{
	const float Exposure =
	    PostProcess != nullptr ? PostProcess->Settings.AutoExposureBias : ExposureBias;
	return FString::Printf(
	    TEXT("cycle=%s hour=%05.2f phase=%s night=%.2f sun=%.2f sky=%.2f fog=%.4f exposure=%.2f "
	         "twilight=%.2f tw_ev=%+.2f"),
	    bDayNightCycle ? TEXT("on") : TEXT("off"), LastAppliedHours < 0.0f ? 0.0f : LastAppliedHours,
	    *LastPhaseName, LastAppliedNightFactor, LastSunIntensity, LastSkyIntensity, LastFogDensity,
	    Exposure, LastAppliedTwilight, LastAppliedTwilightExposure);
}

void AFactorySceneLighting::ReapplyLook()
{
	// 静态参数被重刷后，昼夜层下一帧必须重新套用（否则曝光/雾会停在旧曲线值）。
	LastAppliedHours = -1.0f;
	ApplySunSettings();
	ApplyFillLightSettings();
	ApplyAtmosphereSettings();
	ApplySkyLightSettings();
	ApplyFogSettings();
	ApplyPostProcessSettings();
	ApplyAtmosphereExtensions();
	if (HeightFog != nullptr)
	{
		HeightFog->SetWorldLocation(FVector(0.0f, 0.0f, SceneFocus.Z - 100.0f));
	}
}

void AFactorySceneLighting::SetGroundMaterial(UMaterialInterface* Material)
{
	GroundMaterial = Material;
	if (FarGround != nullptr && GroundMaterial != nullptr)
	{
		FarGround->SetMaterial(0, ResolveGroundMaterial());
	}
}

// ---------------------------------------------------------------------------
// W0：Flat 档的材质变体切换
//
// 四类母材质（地面 / 植被 / 水 / 道具）各加了 FlatAmount 标量，配套 _Flat 实例把它打成 1：
//   断细节法线（法线 lerp 到 (0,0,1)）+ Roughness +0.15 + 母色 6 档 posterize，
//   植株的 WPO 风场一列节点都不碰（MPC_Wind 照旧驱动顶点）。
//
// 切换方式刻意做成「换指针」而不是「改参数」：
//   · 世界里同一母材质挂着几十个不同贴图/染色的 MI，改参数只能改到每一颗，代价随实例数增长；
//   · 每个 MI 都有同名 _Flat 兄弟（同包 + 后缀 _Flat，父级仍是原 MI），换过去贴图/染色不变，
//     只是把 FlatAmount 打成 1 —— 所以不需要运行时建 MID，也不需要重编译 shader；
//   · 切回 realistic 就是把原指针换回去，原材质一个像素都没被改过（FlatAmount=0 恒等）。
// 扫描只做一次（开局后材质槽稳定），之后每次切档只是对这几十条记录 SetMaterial。
// ---------------------------------------------------------------------------
namespace
{
/** 四个母材质 → 教程指定的 _Flat 实例（其余 MI 按「同包 + 同名_Flat」找）。 */
struct FNamedFlatVariant
{
	const TCHAR* Master;
	const TCHAR* Flat;
};

const FNamedFlatVariant GNamedFlatVariants[] = {
    {TEXT("/Game/Environment/Materials/M_GroundTerrain_S50"),
     TEXT("/Game/Environment/Materials/Instances/MI_GroundTerrain_Flat.MI_GroundTerrain_Flat")},
    {TEXT("/Game/Environment/Materials/M_VegCard_Master"),
     TEXT("/Game/Environment/Materials/Instances/MI_VegCard_Flat.MI_VegCard_Flat")},
    {TEXT("/Game/Environment/Water/M_Water_Ocean"),
     TEXT("/Game/Environment/Water/MI_Water_Flat.MI_Water_Flat")},
    {TEXT("/Game/Environment/Props/M_Prop_Master"),
     TEXT("/Game/Environment/Props/MI_Prop_Flat.MI_Prop_Flat")},
};
} // namespace

UMaterialInterface* AFactorySceneLighting::FindFlatMaterialVariant(UMaterialInterface* Base)
{
	if (Base == nullptr)
	{
		return nullptr;
	}
	// 已经是 _Flat 实例就别再套一层。
	if (Base->GetName().EndsWith(TEXT("_Flat")))
	{
		return nullptr;
	}

	const FString BasePackage = Base->GetOutermost()->GetName();
	const FString BaseName = Base->GetName();
	const FString CacheKey = BasePackage + TEXT("/") + BaseName;
	if (const TObjectPtr<UMaterialInterface>* Hit = FlatMaterialVariantCache.Find(CacheKey))
	{
		return Hit->Get();
	}

	UMaterialInterface* Found = nullptr;
	// 1) 四个母材质按教程命名找实例
	for (const FNamedFlatVariant& Named : GNamedFlatVariants)
	{
		if (BasePackage == FString(Named.Master))
		{
			Found = LoadObject<UMaterialInterface>(nullptr, Named.Flat);
			break;
		}
	}
	// 2) 其余按「同包 + 同名_Flat」找兄弟实例
	if (Found == nullptr)
	{
		const FString Candidate =
		    FString::Printf(TEXT("%s/%s_Flat.%s_Flat"), *BasePackage, *BaseName, *BaseName);
		Found = LoadObject<UMaterialInterface>(nullptr, *Candidate);
	}
	FlatMaterialVariantCache.Add(CacheKey, Found);
	return Found;
}

UMaterialInterface* AFactorySceneLighting::ResolveGroundMaterial()
{
	if (LookPreset == EFactoryLookPreset::Flat)
	{
		if (UMaterialInterface* Flat = FindFlatMaterialVariant(GroundMaterial))
		{
			return Flat;
		}
	}
	return GroundMaterial;
}

void AFactorySceneLighting::RefreshFlatMaterialSwaps(bool bMerge)
{
	const double StartSeconds = FPlatformTime::Seconds();
	if (bMerge)
	{
		// 补扫：保留已经换过的那批记录（那些槽上现在挂的是 _Flat 实例，扫是扫不出来的），
		// 只把被销毁的组件剔掉。
		FlatMaterialSwaps.RemoveAll([](const FFlatMaterialSwap& Entry)
		                            { return !Entry.Component.IsValid(); });
	}
	else
	{
		FlatMaterialSwaps.Reset();
	}

	auto AlreadyTracked = [this](UPrimitiveComponent* Primitive, int32 Slot)
	{
		for (const FFlatMaterialSwap& Entry : FlatMaterialSwaps)
		{
			if (Entry.Component.Get() == Primitive && Entry.Slot == Slot)
			{
				return true;
			}
		}
		return false;
	};

	int32 SlotCount = 0;
	int32 Swappable = 0;
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Actor = *It;
			if (Actor == nullptr)
			{
				continue;
			}
			TArray<UPrimitiveComponent*> Primitives;
			Actor->GetComponents<UPrimitiveComponent>(Primitives);
			for (UPrimitiveComponent* Primitive : Primitives)
			{
				if (Primitive == nullptr)
				{
					continue;
				}
				const int32 NumSlots = Primitive->GetNumMaterials();
				for (int32 Slot = 0; Slot < NumSlots; ++Slot)
				{
					UMaterialInterface* Base = Primitive->GetMaterial(Slot);
					if (Base == nullptr)
					{
						continue;
					}
					++SlotCount;
					if (AlreadyTracked(Primitive, Slot))
					{
						continue;
					}
					UMaterialInterface* Flat = FindFlatMaterialVariant(Base);
					if (Flat == nullptr || Flat == Base)
					{
						continue;
					}
					FFlatMaterialSwap Entry;
					Entry.Component = Primitive;
					Entry.Slot = Slot;
					Entry.Base = Base;
					Entry.Flat = Flat;
					FlatMaterialSwaps.Add(Entry);
					++Swappable;
				}
			}
		}
	}

	bFlatMaterialSwapsCollected = true;
	UE_LOG(LogSceneLighting, Display,
	       TEXT("[W0] flat swap scan%s: %d material slots, +%d new, %d tracked, %d cached variants (%.2f ms)"),
	       bMerge ? TEXT("(merge)") : TEXT(""), SlotCount, Swappable, FlatMaterialSwaps.Num(),
	       FlatMaterialVariantCache.Num(), (FPlatformTime::Seconds() - StartSeconds) * 1000.0);
}

void AFactorySceneLighting::ApplyFlatSwapsNow(bool bFlat)
{
	const double StartSeconds = FPlatformTime::Seconds();
	int32 Applied = 0;
	for (const FFlatMaterialSwap& Entry : FlatMaterialSwaps)
	{
		UPrimitiveComponent* Primitive = Entry.Component.Get();
		UMaterialInterface* Wanted = bFlat ? Entry.Flat.Get() : Entry.Base.Get();
		if (Primitive == nullptr || Wanted == nullptr)
		{
			continue;
		}
		if (Primitive->GetMaterial(Entry.Slot) == Wanted)
		{
			continue;
		}
		Primitive->SetMaterial(Entry.Slot, Wanted);
		++Applied;
	}

	UE_LOG(LogSceneLighting, Display, TEXT("[W0] flat material swap -> %s: %d/%d slots (%.2f ms)"),
	       bFlat ? TEXT("flat") : TEXT("realistic"), Applied, FlatMaterialSwaps.Num(),
	       (FPlatformTime::Seconds() - StartSeconds) * 1000.0);
}

void AFactorySceneLighting::ScheduleFlatSwapRetry()
{
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return;
	}
	World->GetTimerManager().ClearTimer(FlatSwapRetryHandle);
	FlatSwapRetryCount = 0;
	// 1.5 s 一拍，最多 4 拍：开局切档时地形/植被/道具是之后几秒才 spawn 出来的，
	// 第一趟只能扫到个位数的可换槽；补扫到槽数不再增长或者拍数用完为止。
	World->GetTimerManager().SetTimer(
	    FlatSwapRetryHandle, FTimerDelegate::CreateUObject(this, &AFactorySceneLighting::TickFlatSwapRetry),
	    1.5f, /*bLoop=*/true);
}

void AFactorySceneLighting::TickFlatSwapRetry()
{
	++FlatSwapRetryCount;
	UWorld* World = GetWorld();
	if (LookPreset != EFactoryLookPreset::Flat || FlatSwapRetryCount > 4)
	{
		if (World != nullptr)
		{
			World->GetTimerManager().ClearTimer(FlatSwapRetryHandle);
		}
		return;
	}
	const int32 Before = FlatMaterialSwaps.Num();
	RefreshFlatMaterialSwaps(/*bMerge=*/true);
	ApplyFlatSwapsNow(true);
	const int32 After = FlatMaterialSwaps.Num();
	UE_LOG(LogSceneLighting, Display, TEXT("[W0] flat swap retry %d/%d: %d -> %d tracked slots"),
	       FlatSwapRetryCount, 4, Before, After);
	if (After == Before && FlatSwapRetryCount >= 2 && World != nullptr)
	{
		// 两拍都没有新槽了，世界内容已经稳定，收工。
		World->GetTimerManager().ClearTimer(FlatSwapRetryHandle);
	}
}

void AFactorySceneLighting::ApplyFlatMaterialSwaps(bool bFlat)
{
	if (bFlat)
	{
		// 进 Flat 时重扫。开局那次切档往往发生在世界内容生成之前（只扫到几百个材质槽、
		// 命中 1 个），缓存里会漏掉之后生成的植被/地形/道具组件；重扫一次 ~10–50 ms，
		// 换档是配置级操作，不是每帧操作，这个代价可以接受。
		RefreshFlatMaterialSwaps();
		ApplyFlatSwapsNow(true);
		ScheduleFlatSwapRetry();
		return;
	}
	if (!bFlatMaterialSwapsCollected)
	{
		// 回写实档不重扫：这一趟要的是「上次被换成 _Flat 的槽换回原指针」，
		// 重扫时那些槽上挂的是 _Flat 实例，按命名规则反而找不到 Flat 兄弟。
		RefreshFlatMaterialSwaps();
	}
	// 切回写实档：停掉补扫，把这一趟换过的槽全部换回原材质。
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(FlatSwapRetryHandle);
	}
	ApplyFlatSwapsNow(false);
}

// ---------------------------------------------------------------------------
// W0：Flat 平面化档（Day 2 = 开关 + 快照 + 恢复；Day 3 起在此追加 LUT / PP_Flat）
// ---------------------------------------------------------------------------

const TCHAR* AFactorySceneLighting::GetLookPresetName() const
{
	return LookPreset == EFactoryLookPreset::Flat ? TEXT("flat") : TEXT("realistic");
}

FString AFactorySceneLighting::DescribeLookPreset() const
{
	return FString::Printf(
		TEXT("preset=%s locked=flat sat=%.2f contrast=%.2f bloom=%.2f ao=%.2f fog=%.4f"),
		GetLookPresetName(), ColorSaturation, ColorContrast, BloomIntensity, AOIntensity, FogDensity);
}

void AFactorySceneLighting::SetLookPreset(EFactoryLookPreset InPreset)
{
	// 首次切档前存写实基线；只存一次，避免来回切换把 Flat 的数值写成新基线。
	if (!bPresetBaselineCaptured)
	{
		PresetSavedColorSaturation = ColorSaturation;
		PresetSavedColorContrast = ColorContrast;
		PresetSavedBloomIntensity = BloomIntensity;
		PresetSavedAOIntensity = AOIntensity;
		PresetSavedFogDensity = FogDensity;
		if (!LutPreset.Equals(TEXT("Flat"), ESearchCase::IgnoreCase))
		{
			PresetSavedLutPreset = LutPreset;
		}
		bPresetBaselineCaptured = true;
	}

	LookPreset = InPreset;

	if (LookPreset == EFactoryLookPreset::Flat)
	{
		ApplyLookCVarState();   // W7：Flat 数值改由 world.look.* 决定（写实基线已在上方存好，不会被这里污染）
		AOIntensity = FlatAOIntensity;

		// Day 3 的 LUT 一旦导入（T_LUT_E3_Flat）就自动接管；没导入则沿用当前 LUT，
		// 免得把调色直接打断成 identity。
		const TCHAR* FlatLut = TEXT("/Game/Environment/Textures/Atmosphere/LUT/T_LUT_E3_Flat.T_LUT_E3_Flat");
		if (LoadObject<UTexture2D>(nullptr, FlatLut) != nullptr)
		{
			SetLutPreset(TEXT("Flat"));
		}
	}
	else
	{
		ColorSaturation = PresetSavedColorSaturation;
		ColorContrast = PresetSavedColorContrast;
		BloomIntensity = PresetSavedBloomIntensity;
		AOIntensity = PresetSavedAOIntensity;
		FogDensity = PresetSavedFogDensity;

		if (LutPreset.Equals(TEXT("Flat"), ESearchCase::IgnoreCase))
		{
			SetLutPreset(PresetSavedLutPreset);
		}
	}

	// 只重刷「档位真正改到的通道」：雾 + 后处理标量。
	//
	// 这里刻意不走 ReapplyLook() 的全量重刷 —— 它会调 ApplySkyLightSettings()，
	// 而后者末尾有 SkyLight->SetCaptureIsDirty()（一次 cubemap 重捕获），还会重写
	// r.VolumetricCloud / r.VolumetricFog 两个 CVar 并重绑云材质。Flat 档一项都不需要，
	// 却是切换瞬间卡顿的来源。砍掉后切档只剩两次标量赋值式的重刷。
	const double ApplyStart = FPlatformTime::Seconds();
	ApplyFogSettings();
	ApplyPostProcessSettings();
	// 材质变体：地面/植被/水/道具换成 _Flat 实例（切回时换回原指针）。
	ApplyFlatMaterialSwaps(LookPreset == EFactoryLookPreset::Flat);
	const double ApplyMs = (FPlatformTime::Seconds() - ApplyStart) * 1000.0;

	// 与 ReapplyLook() 一致：让昼夜层下一帧重新套用，避免曝光/雾停在旧曲线。
	LastAppliedHours = -1.0f;

	UE_LOG(LogSceneLighting, Display, TEXT("[W0] world.look preset=%s (apply %.3f ms)"),
	       GetLookPresetName(), ApplyMs);
	UE_LOG(LogSceneLighting, Display, TEXT("[W0] %s"), *DescribeLookPreset());
}

// ---------------------------------------------------------------------------
// S10.1 调参 / 截图入口（放在光照文件里，避免和 UI 窗口抢 FactoryConsoleCommands.cpp）
// ---------------------------------------------------------------------------

namespace
{

/**
 * W4：发布路径只有 Flat。`world.look preset realistic` 仍保留，但默认值 0 时会被拒绝 ——
 * 它只是给美术/QA 做同机位对照用的隐藏开发入口，不出现在 world.look 帮助文本里。
 * 用 `world.Look.DevPresetSwitch 1` 打开（ECVF_Cheat，打包版不会显示/生效）。
 */
TAutoConsoleVariable<int32> CVarLookDevPresetSwitch(
    TEXT("world.Look.DevPresetSwitch"), 0,
    TEXT("W4 dev-only: 1 allows 'world.look preset realistic' (release path is always flat)."),
    ECVF_Cheat);

AFactorySceneLighting* FindSceneLighting(UWorld* World)
{
	if (World == nullptr)
	{
		return nullptr;
	}
	for (TActorIterator<AFactorySceneLighting> It(World); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

void LogLook(AFactorySceneLighting* Lighting)
{
	if (Lighting == nullptr)
	{
		UE_LOG(LogSceneLighting, Warning, TEXT("[S10.1] world.look: no AFactorySceneLighting (is -nofx on?)"));
		return;
	}
	UE_LOG(LogSceneLighting, Display,
	       TEXT("[S10.1] world.look: sun_pitch=%.1f sun_yaw=%.1f sun=%.2f temp=%.0f color=(%.2f,%.2f,%.2f) "
	            "sky=%.2f hdri_sky=%.2f fill=%.2f fog=%.4f exposure=%.2f bloom=%.2f ao=%.2f "
	            "contrast=%.2f sat=%.2f shadow_dist=%.0f cascades=%d"),
	       Lighting->SunPitch, Lighting->SunYaw, Lighting->SunIntensity, Lighting->SunTemperature,
	       Lighting->SunColor.R, Lighting->SunColor.G, Lighting->SunColor.B, Lighting->SkyLightIntensity,
	       Lighting->HdriSkyIntensity, Lighting->FillLightIntensity, Lighting->FogDensity,
	       Lighting->ExposureBias, Lighting->BloomIntensity, Lighting->AOIntensity, Lighting->ColorContrast,
	       Lighting->ColorSaturation, Lighting->ShadowDistanceCm, Lighting->ShadowCascades);
	UE_LOG(LogSceneLighting, Display, TEXT("[W0] %s"), *Lighting->DescribeLookPreset());
	UE_LOG(LogSceneLighting, Display, TEXT("[S10.1] %s"), *Lighting->DescribeLighting());
}

/** world.look [key] [value]：打印 / 实时修改 S10.1 观感参数（不用重编译）。 */
void HandleLook(const TArray<FString>& Args, UWorld* World)
{
	AFactorySceneLighting* Lighting = FindSceneLighting(World);
	if (Lighting == nullptr)
	{
		LogLook(Lighting);
		return;
	}
	if (Args.Num() < 2)
	{
		LogLook(Lighting);
		return;
	}

	const FString Key = Args[0].ToLower();

	// W4：preset 只剩一个发布档位（flat）。realistic 是隐藏开发入口，默认拒绝；
	// world.Look.DevPresetSwitch 1 才放行，帮助文本与 UI 都不再列出它。
	if (Key == TEXT("preset"))
	{
		const FString Want = Args[1].ToLower();
		if (Want == TEXT("flat"))
		{
			Lighting->SetLookPreset(EFactoryLookPreset::Flat);
		}
		else if (Want == TEXT("realistic") || Want == TEXT("real"))
		{
			if (CVarLookDevPresetSwitch.GetValueOnGameThread() == 0)
			{
				UE_LOG(LogSceneLighting, Warning,
				       TEXT("[W4] world.look preset realistic: blocked (release look is flat; "
				            "dev-only via world.Look.DevPresetSwitch 1)"));
				return;
			}
			Lighting->SetLookPreset(EFactoryLookPreset::Realistic);
		}
		else
		{
			UE_LOG(LogSceneLighting, Warning,
			       TEXT("[W4] world.look preset: unknown value '%s' (release look is flat)"), *Want);
			return;
		}
		LogLook(Lighting);
		return;
	}

	const float Value = FCString::Atof(*Args[1]);
	if (Key == TEXT("sun_pitch"))
	{
		Lighting->SunPitch = Value;
	}
	else if (Key == TEXT("sun_yaw"))
	{
		Lighting->SunYaw = Value;
	}
	else if (Key == TEXT("sun"))
	{
		Lighting->SunIntensity = Value;
	}
	else if (Key == TEXT("sun_temp"))
	{
		Lighting->bUseSunTemperature = true;
		Lighting->SunTemperature = Value;
	}
	else if (Key == TEXT("sky"))
	{
		Lighting->SkyLightIntensity = Value;
	}
	else if (Key == TEXT("hdri_sky"))
	{
		Lighting->HdriSkyIntensity = Value;
	}
	else if (Key == TEXT("fill"))
	{
		Lighting->bUseFillLight = Value > 0.0f;
		Lighting->FillLightIntensity = Value;
	}
	else if (Key == TEXT("fog"))
	{
		Lighting->FogDensity = Value;
	}
	else if (Key == TEXT("exposure"))
	{
		Lighting->ExposureBias = Value;
	}
	else if (Key == TEXT("bloom"))
	{
		Lighting->BloomIntensity = Value;
	}
	else if (Key == TEXT("ao"))
	{
		Lighting->AOIntensity = Value;
	}
	else if (Key == TEXT("contrast"))
	{
		Lighting->ColorContrast = Value;
	}
	else if (Key == TEXT("sat"))
	{
		Lighting->ColorSaturation = Value;
	}
	else if (Key == TEXT("twilight_ev"))
	{
		Lighting->TwilightExposureEV = Value;
	}
	else if (Key == TEXT("twilight_sat"))
	{
		Lighting->TwilightSaturation = Value;
	}
	else if (Key == TEXT("twilight_contrast"))
	{
		Lighting->TwilightContrast = Value;
	}
	else if (Key == TEXT("twilight_fog"))
	{
		Lighting->TwilightFogWeight = Value;
	}
	else if (Key == TEXT("twilight_dir"))
	{
		Lighting->TwilightDirWeight = Value;
	}
	else if (Key == TEXT("sun_temp_sat"))
	{
		Lighting->SunTempSaturation = Value;
	}
	else if (Key == TEXT("shadow_dist"))
	{
		Lighting->ShadowDistanceCm = Value;
	}
	else if (Key == TEXT("cascades"))
	{
		Lighting->ShadowCascades = FMath::Clamp(FMath::RoundToInt(Value), 1, 4);
	}
	else if (Key == TEXT("gi"))
	{
		// S33：0 = 关（S30 HDRI 直光）/ 1 = Lumen / 2 = RTGI（HWRT，不可用自动回退）。
		FactoryGI::ApplyTier(FMath::RoundToInt(Value), World, /*bNotify=*/true);
	}
	else if (Key == TEXT("refresh"))
	{
		Lighting->RefreshReflectionCaptures(/*bFastRender=*/Value >= 1.0f);
	}
	else
	{
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[S10.1] world.look: unknown key '%s' (sun_pitch|sun_yaw|sun|sun_temp|sky|hdri_sky|fill|"
		            "fog|exposure|bloom|ao|contrast|sat|twilight_ev|twilight_sat|twilight_contrast|"
		            "twilight_fog|twilight_dir|sun_temp_sat|shadow_dist|cascades|gi|refresh)"),
		       *Key);
		return;
	}
	Lighting->ReapplyLook();
	LogLook(Lighting);
}

/**
 * 把玩家相机摆到「工厂斜前方」的取景点（world.vshot / world.looksweep 共用）。
 * 返回 false 表示没有 Pawn（无头/异常），此时相机保持原样。
 */
bool FramePlayCamera(UWorld* World)
{
	if (World == nullptr)
	{
		return false;
	}
	const FSceneFocus Focus = ComputeSceneFocus(World);
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn == nullptr)
	{
		return false;
	}
	// 构图：有工厂时给「工厂斜前方 3/4」，空世界（-s8）时给低机位地平线（天空/雾占画面上半）。
	FVector CameraLocation;
	FVector LookAt;
	if (Focus.MachineCount > 0)
	{
		const float Distance = FMath::Clamp(Focus.SpanCm * 1.05f, 1500.0f, 9000.0f);
		const float Height = FMath::Clamp(Focus.SpanCm * 0.34f, 520.0f, 3600.0f);
		CameraLocation = Focus.Center + FVector(0.0f, -Distance, Height);
		LookAt = Focus.Center + FVector(0.0f, 0.0f, 60.0f);
	}
	else
	{
		const float Distance = FMath::Clamp(Focus.SpanCm * 1.15f, 1800.0f, 9000.0f);
		const float Height = FMath::Clamp(Focus.SpanCm * 0.18f, 420.0f, 1800.0f);
		CameraLocation = Focus.Center + FVector(0.0f, -Distance, Height);
		// 看向地平线上方一点：天空 + 雾 + 远景地面一起入画。
		LookAt = Focus.Center + FVector(0.0f, Distance * 1.6f, Height * 2.4f);
	}
	const FRotator LookRotation = (LookAt - CameraLocation).Rotation();
	Pawn->SetActorLocation(CameraLocation, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
	Pawn->SetActorRotation(LookRotation);
	PC->SetControlRotation(LookRotation);
	UE_LOG(LogSceneLighting, Display,
	       TEXT("[S10.1] camera framed: focus=(%.0f,%.0f,%.0f) span=%.0f cam=(%.0f,%.0f,%.0f) pitch=%.1f"),
	       Focus.Center.X, Focus.Center.Y, Focus.Center.Z, Focus.SpanCm, CameraLocation.X,
	       CameraLocation.Y, CameraLocation.Z, LookRotation.Pitch);
	return true;
}

/**
 * world.vshot <Name> [Delay] [AutoQuit] [ShowHud]
 *
 * S10.1 视觉验收截图：把玩家相机摆到「工厂斜前方 45°」的取景点上（不跑 S7 demo，
 * 所以 -p1ref / -s8 都可直接用），延迟 Delay 秒截 1920×1080 PNG 到 Saved/Screenshots/S10.1/。
 */
void HandleVisualShot(const TArray<FString>& Args, UWorld* World)
{
	const FString Name = Args.Num() > 0 ? Args[0] : TEXT("s10_shot");
	const float Delay = Args.Num() > 1 ? FCString::Atof(*Args[1]) : 2.5f;
	const bool bAutoQuit = Args.Num() > 2 ? FCString::Atoi(*Args[2]) != 0 : true;
	const bool bShowHud = Args.Num() > 3 ? FCString::Atoi(*Args[3]) != 0 : false;

	if (World == nullptr)
	{
		return;
	}
	if (!FramePlayCamera(World))
	{
		UE_LOG(LogSceneLighting, Warning, TEXT("[S10.1] world.vshot: no player pawn, shooting from current view"));
	}

	const FString Directory =
	    FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S10.1"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));

	FTimerHandle ShotTimer;
	World->GetTimerManager().SetTimer(
	    ShotTimer,
	    FTimerDelegate::CreateLambda([Path, bShowHud]()
	    {
		    FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/bShowHud,
		                                          /*bAddFilenameSuffix=*/false);
		    UE_LOG(LogSceneLighting, Display, TEXT("[S10.1] world.vshot: screenshot requested %s"), *Path);
	    }),
	    Delay, false);

	if (bAutoQuit)
	{
		FTimerHandle QuitTimer;
		World->GetTimerManager().SetTimer(
		    QuitTimer,
		    FTimerDelegate::CreateLambda([]()
		    {
			    UE_LOG(LogSceneLighting, Display, TEXT("[S10.1] world.vshot: auto quit"));
			    GLog->Flush();
			    FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.vshot"));
		    }),
		    Delay + 3.0f, false);
	}

	UE_LOG(LogSceneLighting, Display, TEXT("[S10.1] world.vshot: name=%s delay=%.1f hud=%d path=%s"), *Name,
	       Delay, bShowHud ? 1 : 0, *Path);
}

// ---------------------------------------------------------------------------
// S2.1 地形截图：先找原型地块（world.findarchetype），再把相机摆到该地块上方
// （world.vshotat）。常规可视地形只有 48×48 格；vshotat 会额外铺一块 512×512 格
// 的「照片地形」HISM（同一 MI_Ground 材质、同一高度采样、比 WorldView 低 2 cm 防
// z-fighting），否则 25 m 机位看到的是 48 m 岛外的远景地板，分辨不出地貌。
// ---------------------------------------------------------------------------

/** 照片地形边长（格 = m）；512 格把边缘推到 256 m，低机位下由高度雾完全盖住。 */
constexpr int32 S21PhotoTiles = 512;

const TCHAR* ArchKeyText(World::WorldGen::TerrainArchetype Archetype)
{
	switch (Archetype)
	{
	case World::WorldGen::TerrainArchetype::Plains:
		return TEXT("plains");
	case World::WorldGen::TerrainArchetype::Forest:
		return TEXT("forest");
	case World::WorldGen::TerrainArchetype::Desert:
		return TEXT("desert");
	case World::WorldGen::TerrainArchetype::Volcano:
		return TEXT("volcano");
	case World::WorldGen::TerrainArchetype::Ocean:
		return TEXT("ocean");
	case World::WorldGen::TerrainArchetype::Alpine:
		return TEXT("alpine");
	case World::WorldGen::TerrainArchetype::Lake:
		return TEXT("lake");
	}
	return TEXT("unknown");
}

bool ParseArchetypeKey(const FString& Text, World::WorldGen::TerrainArchetype& Out)
{
	const FString Key = Text.ToLower();
	static const TCHAR* Keys[] = {TEXT("plains"), TEXT("forest"), TEXT("desert"), TEXT("volcano"),
	                              TEXT("ocean"), TEXT("alpine"), TEXT("lake")};
	// 只遍历实际存在的 key 数量，避免 ArchetypeCount 增长时数组越界。
	const int32 KeyCount = static_cast<int32>(UE_ARRAY_COUNT(Keys));
	for (int32 Index = 0; Index < KeyCount; ++Index)
	{
		if (Key == Keys[Index])
		{
			Out = static_cast<World::WorldGen::TerrainArchetype>(Index);
			return true;
		}
	}
	return false;
}

/** 销毁上一次 vshotat 铺的照片地形（同一次运行多次截图时不叠加）。 */
void DestroyPhotoTerrain(UWorld* World)
{
	if (World == nullptr)
	{
		return;
	}
	TArray<AActor*> Old;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		if (It->ActorHasTag(TEXT("S2.1PhotoTerrain")))
		{
			Old.Add(*It);
		}
	}
	for (AActor* Actor : Old)
	{
		Actor->Destroy();
	}
}

/**
 * 在目标地块周围铺一块 S21PhotoTiles × S21PhotoTiles 的摄影地形。
 *
 * S12.5：从「262144 个 1 m Cube HISM」换成**平滑高度场网格**（每个 128×128 m 一块、
 * 2 顶点/米、共 16 块、每块 1 个 UProceduralMeshComponent）。与 WorldView 的地形网格
 * 用同一个 FFactoryTerrainMeshBuilder、同一份高度采样与 smooth normal，整体 Z 下移 2 cm
 * 让常规地形盖在上面（与 S2.1 的旧约定一致），避免 z-fighting。
 * 三角形 512×512×12 ≈ 315 万 → 约 13.9 万。
 */
void SpawnPhotoTerrain(UWorld* World, const World::WorldGen::TerrainGenerator& Terrain,
                       int32 CenterTileX, int32 CenterTileY, bool bCastShadows)
{
	if (World == nullptr)
	{
		return;
	}
	UMaterialInterface* Ground = LoadObject<UMaterialInterface>(
	    nullptr, TEXT("/Game/Art/Materials/MI_GroundTerrain.MI_GroundTerrain"));
	if (Ground == nullptr)
	{
		Ground = LoadObject<UMaterialInterface>(
		    nullptr, TEXT("/Game/Art/Materials/MI_Ground.MI_Ground"));
	}
	if (Ground == nullptr)
	{
		UE_LOG(LogSceneLighting, Warning, TEXT("[S12.5] vshotat: terrain material missing"));
	}

	DestroyPhotoTerrain(World);

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AActor* PhotoActor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
	if (PhotoActor == nullptr)
	{
		return;
	}
	PhotoActor->Tags.Add(TEXT("S2.1PhotoTerrain"));

	USceneComponent* PhotoRoot = NewObject<USceneComponent>(PhotoActor, TEXT("S2.1PhotoTerrainRoot"));
	PhotoRoot->SetMobility(EComponentMobility::Movable);
	PhotoRoot->SetWorldLocation(FVector::ZeroVector);
	PhotoActor->SetRootComponent(PhotoRoot);
	PhotoActor->AddInstanceComponent(PhotoRoot);
	PhotoRoot->RegisterComponent();

	// 512 m 见方分 4×4 块，每块 128 m；2 顶点/米（广角截图足够平滑，三角形只有 1 m 方案的 1/4）。
	constexpr int32 BlocksPerSide = 4;
	constexpr int32 BlockTiles = S21PhotoTiles / BlocksPerSide;
	constexpr int32 PhotoStepTiles = 2;
	const int32 Half = S21PhotoTiles / 2;

	int32 BlockCount = 0;
	int32 TotalTriangles = 0;
	for (int32 BlockY = 0; BlockY < BlocksPerSide; ++BlockY)
	{
		for (int32 BlockX = 0; BlockX < BlocksPerSide; ++BlockX)
		{
			UFactoryTerrainChunkMesh* Mesh = NewObject<UFactoryTerrainChunkMesh>(PhotoActor);
			if (Mesh == nullptr)
			{
				continue;
			}
			Mesh->SetupAttachment(PhotoRoot);
			Mesh->SetMobility(EComponentMobility::Movable);
			Mesh->RegisterComponent();
			Mesh->BuildRegion(Terrain, CenterTileX - Half + BlockX * BlockTiles,
			                  CenterTileY - Half + BlockY * BlockTiles, BlockTiles, PhotoStepTiles,
			                  /*bCollision=*/false, /*ZOffsetCm=*/-2.0f);
			Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Mesh->SetCastShadow(bCastShadows);
			if (Ground != nullptr)
			{
				Mesh->SetMaterial(0, Ground);
			}
			++BlockCount;
			TotalTriangles += Mesh->GetTriangleCount();
		}
	}

	UE_LOG(LogSceneLighting, Display,
	       TEXT("[S12.5] vshotat: photo terrain %dx%d tiles as %d mesh blocks step=%d tris=%d "
	            "material=%s centered (%d,%d)"),
	       S21PhotoTiles, S21PhotoTiles, BlockCount, PhotoStepTiles, TotalTriangles,
	       Ground != nullptr ? *Ground->GetName() : TEXT("none"), CenterTileX, CenterTileY);
}

/**
 * 可选的截图水面：S2.1 只生成地形高度场，还没有水面板；为了让人看出河/湖，
 * vshotat 可以按绝对高度铺一块引擎 WaterMaterial 平面（仅截图用，随进程退出）。
 * WaterZ 为地形高度（米，同 SampleHeightCm/100）；不传则不铺。
 */
void SpawnWaterPlane(UWorld* World, int32 CenterTileX, int32 CenterTileY, float WaterZ)
{
	TArray<AActor*> Old;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		if (It->ActorHasTag(TEXT("S2.1Water")))
		{
			Old.Add(*It);
		}
	}
	for (AActor* Actor : Old)
	{
		Actor->Destroy();
	}
	UStaticMesh* PlaneMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
	UMaterialInterface* WaterMaterial = LoadObject<UMaterialInterface>(
	    nullptr, TEXT("/Engine/EngineMaterials/WaterMaterial.DefaultWaterMaterial"));
	if (PlaneMesh == nullptr || WaterMaterial == nullptr)
	{
		UE_LOG(LogSceneLighting, Warning, TEXT("[S2.1] vshotat: water helper assets missing"));
		return;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AActor* WaterActor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
	if (WaterActor == nullptr)
	{
		return;
	}
	WaterActor->Tags.Add(TEXT("S2.1Water"));

	UStaticMeshComponent* Water = NewObject<UStaticMeshComponent>(WaterActor, TEXT("S2.1WaterPlane"));
	Water->SetMobility(EComponentMobility::Movable);
	Water->SetStaticMesh(PlaneMesh);
	Water->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Water->SetGenerateOverlapEvents(false);
	Water->SetCastShadow(false);
	WaterActor->SetRootComponent(Water);
	WaterActor->AddInstanceComponent(Water);
	Water->RegisterComponent();
	Water->SetMaterial(0, WaterMaterial);
	// BasicShapes/Plane 边长 100 cm；缩放到 S21PhotoTiles 米。
	Water->SetWorldLocation(FVector(CenterTileX * 100.0f + 50.0f, CenterTileY * 100.0f + 50.0f,
	                                WaterZ * 100.0f));
	Water->SetWorldScale3D(FVector(static_cast<float>(S21PhotoTiles), static_cast<float>(S21PhotoTiles),
	                               1.0f));
	UE_LOG(LogSceneLighting, Display, TEXT("[S2.1] vshotat: water plane at Z=%.2fm (screenshot aid)"),
	       WaterZ);
}

/**
 * world.findarchetype <plains|forest|desert|volcano|ocean|alpine|lake> [chunks] [samples]
 *
 * 在原点周围 chunks×chunks 个区块里按 8 格网格扫主导原型，每个区块取该原型权重
 * 最高的地块作为候选；再在区块内做 64×64 全分辨率细化。输出形如：
 *   candidate tile=-980,-1024 weight=0.76 height=50.0m biome=desert chunk=(-16,-17)
 * 默认 96×96 区块（6144 m 见方）、打印 8 个候选；chunks/samples 会被夹到合理范围。
 */
void HandleFindArchetype(const TArray<FString>& Args, UWorld* World)
{
	if (Args.Num() < 1)
	{
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[S2.1] world.findarchetype <plains|forest|desert|volcano|ocean|alpine|lake> [chunks] [samples]"));
		return;
	}
	World::WorldGen::TerrainArchetype Target = World::WorldGen::TerrainArchetype::Plains;
	if (!ParseArchetypeKey(Args[0], Target))
	{
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[S2.1] findarchetype: unknown archetype '%s' (plains|forest|desert|volcano|ocean|alpine|lake)"),
		       *Args[0]);
		return;
	}
	const int32 Chunks = Args.Num() > 1 ? FMath::Clamp(FCString::Atoi(*Args[1]), 1, 256) : 96;
	const int32 MaxCandidates = Args.Num() > 2 ? FMath::Clamp(FCString::Atoi(*Args[2]), 1, 64) : 8;

	USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		UE_LOG(LogSceneLighting, Warning, TEXT("[S2.1] findarchetype: simulation is not ready"));
		return;
	}
	const World::WorldGen::TerrainGenerator& Terrain = Sim->GetRuntime().GetTerrain();

	const int32 ChunksPerSide = Chunks;
	const int32 StartChunk = -ChunksPerSide / 2;
	const int32 EndChunk = StartChunk + ChunksPerSide;
	const int32 TileStep = ChunksPerSide >= 64 ? 8 : (ChunksPerSide >= 24 ? 4 : 2);
	const int32 DedupeChunks = FMath::Max(2, ChunksPerSide / 12);
	const double StartSeconds = FPlatformTime::Seconds();

	struct FCandidate
	{
		int32 ChunkX = 0;
		int32 ChunkY = 0;
		int32 TileX = 0;
		int32 TileY = 0;
		int32 HeightCm = 0;
		int32 Weight = 0;
	};

	TArray<FCandidate> Candidates;
	Candidates.Reserve(ChunksPerSide * ChunksPerSide);
	std::int64_t SampleCount = 0;
	std::int64_t DominantCounts[World::WorldGen::BiomeCount] = {};

	for (int32 ChunkY = StartChunk; ChunkY < EndChunk; ++ChunkY)
	{
		for (int32 ChunkX = StartChunk; ChunkX < EndChunk; ++ChunkX)
		{
			int32 BestWeight = -1;
			int32 BestX = 0;
			int32 BestY = 0;
			for (int32 LocalY = 0; LocalY < World::WorldGen::ChunkSizeTiles; LocalY += TileStep)
			{
				for (int32 LocalX = 0; LocalX < World::WorldGen::ChunkSizeTiles; LocalX += TileStep)
				{
					const int32 X = ChunkX * World::WorldGen::ChunkSizeTiles + LocalX;
					const int32 Y = ChunkY * World::WorldGen::ChunkSizeTiles + LocalY;
					const World::WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(X, Y);
					++SampleCount;
					++DominantCounts[static_cast<std::size_t>(Weights.Dominant())];
					const int32 Weight = Weights[static_cast<World::WorldGen::Biome>(Target)];
					if (Weight > BestWeight)
					{
						BestWeight = Weight;
						BestX = X;
						BestY = Y;
					}
				}
			}
			if (BestWeight > 0)
			{
				FCandidate Candidate;
				Candidate.ChunkX = ChunkX;
				Candidate.ChunkY = ChunkY;
				Candidate.TileX = BestX;
				Candidate.TileY = BestY;
				Candidate.Weight = BestWeight;
				Candidates.Add(Candidate);
			}
		}
	}

	Candidates.Sort([](const FCandidate& A, const FCandidate& B)
	                {
		                if (A.Weight != B.Weight)
		                {
			                return A.Weight > B.Weight;
		                }
		                return A.TileY != B.TileY ? A.TileY < B.TileY : A.TileX < B.TileX;
	                });

	TArray<FCandidate> Accepted;
	int32 Printed = 0;
	for (const FCandidate& Candidate : Candidates)
	{
		if (Printed >= MaxCandidates)
		{
			break;
		}
		bool bTooNear = false;
		for (const FCandidate& Other : Accepted)
		{
			if (FMath::Max(FMath::Abs(Other.ChunkX - Candidate.ChunkX),
			               FMath::Abs(Other.ChunkY - Candidate.ChunkY)) < DedupeChunks)
			{
				bTooNear = true;
				break;
			}
		}
		if (bTooNear)
		{
			continue;
		}

		// 区块内全分辨率细化：粗网格可能差 8 格，候选坐标要能直接喂给 vshotat。
		int32 BestWeight = -1;
		int32 BestX = Candidate.TileX;
		int32 BestY = Candidate.TileY;
		for (int32 LocalY = 0; LocalY < World::WorldGen::ChunkSizeTiles; ++LocalY)
		{
			for (int32 LocalX = 0; LocalX < World::WorldGen::ChunkSizeTiles; ++LocalX)
			{
				const int32 X = Candidate.ChunkX * World::WorldGen::ChunkSizeTiles + LocalX;
				const int32 Y = Candidate.ChunkY * World::WorldGen::ChunkSizeTiles + LocalY;
				const World::WorldGen::BiomeWeights Weights = Terrain.SampleBiomeWeights(X, Y);
				const int32 Weight = Weights[static_cast<World::WorldGen::Biome>(Target)];
				if (Weight > BestWeight)
				{
					BestWeight = Weight;
					BestX = X;
					BestY = Y;
				}
			}
		}
		const int32 HeightCm = static_cast<int32>(Terrain.SampleHeightCm(BestX, BestY));

		FCandidate Refined = Candidate;
		Refined.TileX = BestX;
		Refined.TileY = BestY;
		Refined.HeightCm = HeightCm;
		Refined.Weight = BestWeight;
		Accepted.Add(Refined);

		UE_LOG(LogSceneLighting, Display,
		       TEXT("[S2.1] candidate tile=%d,%d weight=%.2f height=%.1fm biome=%s chunk=(%d,%d)"),
		       Refined.TileX, Refined.TileY, static_cast<float>(Refined.Weight) / 255.0f,
		       static_cast<float>(Refined.HeightCm) / 100.0f, ArchKeyText(Target), Refined.ChunkX,
		       Refined.ChunkY);
		++Printed;
	}

	const double ElapsedMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	FString Coverage;
	for (std::size_t Index = 0; Index < World::WorldGen::BiomeCount; ++Index)
	{
		const double Percent =
		    SampleCount > 0 ? 100.0 * static_cast<double>(DominantCounts[Index]) / SampleCount : 0.0;
		Coverage += FString::Printf(TEXT("%s%s=%.1f%%"), Index == 0 ? TEXT("") : TEXT(" "),
		                            ArchKeyText(static_cast<World::WorldGen::TerrainArchetype>(Index)),
		                            Percent);
	}
	UE_LOG(LogSceneLighting, Display,
	       TEXT("[S2.1] findarchetype %s: seed=%u scan=%dx%d chunks tile_step=%d samples=%lld "
	            "candidates=%d (%d printed) %.0f ms dominant[%s]"),
	       ArchKeyText(Target), Terrain.GetSeed(), ChunksPerSide, ChunksPerSide, TileStep,
	       static_cast<long long>(SampleCount), Candidates.Num(), Printed, ElapsedMs, *Coverage);
	if (Printed == 0)
	{
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[S2.1] findarchetype %s: no dominant tile inside the scanned region"), ArchKeyText(Target));
	}
}

/**
 * world.vshotat <tileX> <tileY> <Name> [DeltaZ] [Pitch] [Yaw] [Delay] [AutoQuit] [ShowHud]
 *                 [PhotoShadows] [WaterZ]
 *
 * 把玩家/相机移到指定地块中心上方：Z = terrain 高度 + DeltaZ（默认 25 m），
 * Pitch 默认 -25°，Yaw 默认 35°（UE 约定：Yaw 0 = +X，正向转向 +Y）。
 * 延时 Delay 秒后截 1920×1080 PNG 到 Saved/Screenshots/S2.1/<Name>.png，
 * 然后自动退出（与 world.vshot 的自动化风格一致）。
 * 为了看清地形，截图前会铺一块 512×512 格摄影地形（SpawnPhotoTerrain）。
 * PhotoShadows=0 关闭照片地形的投影（平地河床用）；WaterZ 为可选截图水面高度
 * （米，仅用于把已生成的河床/湖盆显现出来，不是游戏内水系统）。
 */
void HandleVisualShotAt(const TArray<FString>& Args, UWorld* World)
{
	if (Args.Num() < 3)
	{
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[S2.1] world.vshotat <tileX> <tileY> <Name> [DeltaZ] [Pitch] [Yaw] [Delay] "
		            "[AutoQuit] [ShowHud] [PhotoShadows] [WaterZ]"));
		return;
	}
	if (World == nullptr)
	{
		return;
	}
	const int32 TileX = FCString::Atoi(*Args[0]);
	const int32 TileY = FCString::Atoi(*Args[1]);
	const FString Name = Args[2];
	const float DeltaZ = Args.Num() > 3 ? FCString::Atof(*Args[3]) : 25.0f;
	const float Pitch = Args.Num() > 4 ? FCString::Atof(*Args[4]) : -25.0f;
	const float Yaw = Args.Num() > 5 ? FCString::Atof(*Args[5]) : 35.0f;
	const float Delay = Args.Num() > 6 ? FCString::Atof(*Args[6]) : 3.0f;
	const bool bAutoQuit = Args.Num() > 7 ? FCString::Atoi(*Args[7]) != 0 : true;
	const bool bShowHud = Args.Num() > 8 ? FCString::Atoi(*Args[8]) != 0 : false;
	const bool bPhotoShadows = Args.Num() > 9 ? FCString::Atoi(*Args[9]) != 0 : true;
	const float WaterZ = Args.Num() > 10 ? FCString::Atof(*Args[10]) : -100000.0f;

	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	const bool bRuntimeReady = Sim != nullptr && Sim->IsRuntimeReady();
	const int32 GroundHeightCm =
	    bRuntimeReady ? Sim->GetRuntime().GroundHeightCm(TileX, TileY) : 0;
	const float TileSize = static_cast<float>(World::WorldGen::TileSizeCm);
	const FVector CameraLocation(TileX * TileSize + TileSize * 0.5f,
	                             TileY * TileSize + TileSize * 0.5f,
	                             static_cast<float>(GroundHeightCm) + DeltaZ * 100.0f);
	const FRotator CameraRotation(Pitch, Yaw, 0.0f);

	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn != nullptr)
	{
		Pawn->SetActorLocation(CameraLocation, /*bSweep=*/false, nullptr,
		                       ETeleportType::TeleportPhysics);
		Pawn->SetActorRotation(CameraRotation);
		PC->SetControlRotation(CameraRotation);
	}
	else
	{
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[S2.1] vshotat: no player pawn, shooting from current view"));
	}

	if (bRuntimeReady)
	{
		SpawnPhotoTerrain(World, Sim->GetRuntime().GetTerrain(), TileX, TileY, bPhotoShadows);
		if (WaterZ > -1000.0f)
		{
			SpawnWaterPlane(World, TileX, TileY, WaterZ);
		}
		// 干净世界（-s8/-s7，无机器）里 WorldView 只有 48×48 地形；隐藏它，
		// 让 512×512 照片地形成为唯一地形，避免两套 HISM 在同一表面重叠。
		if (Sim->GetMachineCount() == 0)
		{
			for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
			{
				It->SetActorHiddenInGame(true);
			}
		}
		// 雾/远景地板/反射球跟着新场景走，否则还是出生点那套高度基准。
		if (AFactorySceneLighting* Lighting = FindSceneLighting(World))
		{
			Lighting->SetupScene(CameraLocation, 4000.0f);
			Lighting->RefreshReflectionCaptures(/*bFastRender=*/true);
		}
	}

	const FString Directory =
	    FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S2.1"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, Name + TEXT(".png"));

	FTimerHandle ShotTimer;
	World->GetTimerManager().SetTimer(
	    ShotTimer,
	    FTimerDelegate::CreateLambda([Path, bShowHud]()
	    {
		    FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/bShowHud,
		                                          /*bAddFilenameSuffix=*/false);
		    UE_LOG(LogSceneLighting, Display, TEXT("[S2.1] vshotat: screenshot requested %s"), *Path);
	    }),
	    Delay, false);

	if (bAutoQuit)
	{
		FTimerHandle QuitTimer;
		World->GetTimerManager().SetTimer(
		    QuitTimer,
		    FTimerDelegate::CreateLambda([]()
		    {
			    UE_LOG(LogSceneLighting, Display, TEXT("[S2.1] vshotat: auto quit"));
			    GLog->Flush();
			    FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.vshotat"));
		    }),
		    Delay + 3.0f, false);
	}

	UE_LOG(LogSceneLighting, Display,
	       TEXT("[S2.1] vshotat: name=%s tile=(%d,%d) ground=%.1fm deltaZ=%.1fm cam=(%.0f,%.0f,%.0f) "
	            "pitch=%.1f yaw=%.1f delay=%.1f hud=%d shadows=%d waterZ=%.1f path=%s"),
	       *Name, TileX, TileY, static_cast<float>(GroundHeightCm) / 100.0f, DeltaZ, CameraLocation.X,
	       CameraLocation.Y, CameraLocation.Z, Pitch, Yaw, Delay, bShowHud ? 1 : 0,
	       bPhotoShadows ? 1 : 0, WaterZ, *Path);
}

FAutoConsoleCommandWithWorldAndArgs GFindArchetypeCommand(
    TEXT("world.findarchetype"),
    TEXT("S2.1: scan chunks for a dominant terrain archetype and print screenshot candidates. "
         "Usage: world.findarchetype <plains|forest|desert|volcano|ocean|alpine|lake> [chunks] [samples]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleFindArchetype));

FAutoConsoleCommandWithWorldAndArgs GVisualShotAtCommand(
    TEXT("world.vshotat"),
    TEXT("S2.1: teleport the play camera above a tile and save a 1920x1080 PNG with a 512x512m "
         "photo terrain. Usage: world.vshotat <tileX> <tileY> <Name> [DeltaZ] [Pitch] [Yaw] "
         "[Delay] [AutoQuit] [ShowHud] [PhotoShadows] [WaterZ]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleVisualShotAt));

FAutoConsoleCommandWithWorldAndArgs GLookCommand(
    TEXT("world.look"),
    TEXT("S10.1/S30: print or tune the scene look. Usage: world.look "
         "[sun_pitch|sun_yaw|sun|sun_temp|sky|hdri_sky|fill|fog|exposure|bloom|ao|contrast|sat|"
         "shadow_dist|cascades|refresh] [value]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleLook));

/**
 * world.looksweep <key> <v1:v2:...> [StartSec] [StepSec]
 *
 * 调参用：一次运行里依次套 N 组参数并各截一张图，省掉 N 次启动。
 * 例：world.looksweep exposure 4:7:10:13 3 3
 */
void HandleLookSweep(const TArray<FString>& Args, UWorld* World)
{
	if (Args.Num() < 2 || World == nullptr)
	{
		UE_LOG(LogSceneLighting, Warning, TEXT("[S10.1] world.looksweep <key> <v1:v2:...> [StartSec] [StepSec]"));
		return;
	}
	const FString Key = Args[0];
	TArray<FString> Values;
	Args[1].ParseIntoArray(Values, TEXT(":"), /*bCullEmpty=*/true);
	if (Values.Num() == 0)
	{
		return;
	}
	const float StartSec = Args.Num() > 2 ? FCString::Atof(*Args[2]) : 3.0f;
	const float StepSec = Args.Num() > 3 ? FCString::Atof(*Args[3]) : 3.0f;

	// 先摆好相机，扫参数时画面构图保持一致。
	FramePlayCamera(World);

	const FString Directory =
	    FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S10.1"));
	IFileManager::Get().MakeDirectory(*Directory, true);

	for (int32 Index = 0; Index < Values.Num(); ++Index)
	{
		const FString Value = Values[Index];
		const FString Path =
		    FPaths::Combine(Directory, FString::Printf(TEXT("sweep_%s_%s.png"), *Key, *Value));
		FTimerHandle Timer;
		World->GetTimerManager().SetTimer(
		    Timer,
		    FTimerDelegate::CreateLambda([World, Key, Value, Path]()
		    {
			    TArray<FString> LookArgs;
			    LookArgs.Add(Key);
			    LookArgs.Add(Value);
			    HandleLook(LookArgs, World);
			    FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/false, /*bAddFilenameSuffix=*/false);
			    UE_LOG(LogSceneLighting, Display, TEXT("[S10.1] looksweep: %s=%s -> %s"), *Key, *Value, *Path);
		    }),
		    StartSec + Index * StepSec, false);
	}

	FTimerHandle QuitTimer;
	World->GetTimerManager().SetTimer(
	    QuitTimer,
	    FTimerDelegate::CreateLambda([]()
	    {
		    GLog->Flush();
		    FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.looksweep"));
	    }),
	    StartSec + Values.Num() * StepSec + 2.0f, false);
	UE_LOG(LogSceneLighting, Display, TEXT("[S10.1] looksweep: key=%s values=%d start=%.1f step=%.1f"),
	       *Key, Values.Num(), StartSec, StepSec);
}

FAutoConsoleCommandWithWorldAndArgs GVisualShotCommand(
    TEXT("world.vshot"),
    TEXT("S10.1: frame the play camera on the factory and save a 1920x1080 PNG. "
         "Usage: world.vshot <Name> [Delay] [AutoQuit] [ShowHud]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleVisualShot));

FAutoConsoleCommandWithWorldAndArgs GLookSweepCommand(
    TEXT("world.looksweep"),
    TEXT("S10.1: apply N values of one look key and screenshot each. "
         "Usage: world.looksweep <key> <v1:v2:...> [StartSec] [StepSec]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleLookSweep));

// ---------------------------------------------------------------------------
// world.atmos <key> [values...] —— E3 大气调参/验收（体积云 / 体积雾 / 时段 HDRI / LUT）
//   clouds 0|1         体积云开关（r.VolumetricCloud + 组件可见性）
//   coverage <0..1>    云量（MI_Cloud_E3 的 Cloud_GlobalCoverage）
//   density <v>        云密度（Cloud_GlobalDensity，默认 0.012）
//   bottom <km> <km>   层底标高 + 层厚（默认 2.6 / 6.5 km）
//   wind <x> <y>       风偏（km，写进材质的 Layout_GlobalTexturePlacement）
//   fog 0|1            体积雾开关（r.VolumetricFog + 高度雾的体积散射）
//   fogext <v>         体积雾消光倍数
//   fogdist <km>       体积雾可见距离
//   lut 0|1 / lutint <v> / lutpreset <TealOrange|Neutral>
//   sky <slug|auto>    强制某张天空 HDRI（auto = 回到按太阳高度角切换）
//   auto 0|1           天空是否按太阳高度角自动切换
//   yaw <deg>          天球绕 Z 旋转（对齐 HDRI 里的太阳）
//   domeint <v>        天球亮度倍数（手动 +10EV 曝光下物理天空很亮，默认 0.02）
//   info               打印当前大气参数
void HandleAtmos(const TArray<FString>& Args, UWorld* World)
{
	AFactorySceneLighting* Lighting = FindSceneLighting(World);
	if (Lighting == nullptr)
	{
		UE_LOG(LogSceneLighting, Warning, TEXT("[E3][ATMOS] no scene lighting actor"));
		return;
	}
	if (Args.Num() == 0)
	{
		UE_LOG(LogSceneLighting, Display, TEXT("[E3][ATMOS] %s"), *Lighting->DescribeAtmosphere());
		return;
	}
	const FString Key = Args[0].ToLower();
	const float A = Args.Num() > 1 ? FCString::Atof(*Args[1]) : 0.0f;
	const float B = Args.Num() > 2 ? FCString::Atof(*Args[2]) : 0.0f;
	if (Key == TEXT("clouds"))
	{
		Lighting->SetCloudEnabled(A != 0.0f);
	}
	else if (Key == TEXT("coverage"))
	{
		Lighting->SetCloudCoverage(A);
	}
	else if (Key == TEXT("density"))
	{
		Lighting->CloudGlobalDensity = A;
		Lighting->ApplyAtmosphereExtensions();
	}
	else if (Key == TEXT("bottom"))
	{
		Lighting->SetCloudAltitudeKm(A, B > 0.5f ? B : Lighting->CloudLayerHeightKm);
	}
	else if (Key == TEXT("wind"))
	{
		Lighting->SetCloudWindOffset(A, B);
	}
	else if (Key == TEXT("fog"))
	{
		Lighting->SetVolumetricFogEnabled(A != 0.0f);
	}
	else if (Key == TEXT("fogext"))
	{
		Lighting->VolumetricFogExtinction = A;
		Lighting->ApplyAtmosphereExtensions();
	}
	else if (Key == TEXT("fogdist"))
	{
		Lighting->VolumetricFogDistanceKm = A;
		Lighting->ApplyAtmosphereExtensions();
	}
	else if (Key == TEXT("lut"))
	{
		Lighting->SetLutEnabled(A != 0.0f);
	}
	else if (Key == TEXT("lutint"))
	{
		Lighting->LutIntensity = FMath::Clamp(A, 0.0f, 1.0f);
		Lighting->ApplyAtmosphereExtensions();
	}
	else if (Key == TEXT("lutpreset") && Args.Num() > 1)
	{
		Lighting->SetLutPreset(Args[1]);
	}
	else if (Key == TEXT("sky") && Args.Num() > 1)
	{
		Lighting->ForceSky(Args[1].ToLower());
	}
	else if (Key == TEXT("auto"))
	{
		Lighting->SetSkyAuto(A != 0.0f);
	}
	else if (Key == TEXT("yaw"))
	{
		Lighting->SkyDomeYaw = A;
		Lighting->ApplyAtmosphereExtensions();
	}
	else if (Key == TEXT("domeint"))
	{
		Lighting->SkyDomeIntensity = A;
		Lighting->ApplyAtmosphereExtensions();
	}
	else if (Key == TEXT("dome"))
	{
		Lighting->bShowSkyDome = A != 0.0f;
		Lighting->ApplyAtmosphereExtensions();
	}
	else
	{
		UE_LOG(LogSceneLighting, Warning,
		       TEXT("[E3][ATMOS] unknown key '%s' "
		            "(clouds|coverage|density|bottom|wind|fog|fogext|fogdist|lut|lutint|lutpreset|"
		            "sky|auto|yaw|dome|domeint|info)"),
		       *Key);
		return;
	}
	UE_LOG(LogSceneLighting, Display, TEXT("[E3][ATMOS] %s -> %s"), *Key,
	       *Lighting->DescribeAtmosphere());
}

FAutoConsoleCommandWithWorldAndArgs GAtmosCommand(
    TEXT("world.atmos"),
    TEXT("E3: 大气调参 world.atmos <clouds|coverage|density|bottom|wind|fog|fogext|fogdist|lut|"
         "lutint|lutpreset|sky|auto|yaw|dome|domeint|info> [values...]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleAtmos));

} // namespace

// ===========================================================================
// E2d：植被卡片光照 / 时段调色验收截图驱动  world.e2d.run <group> ...
//
// build/e3/ 里的图是**改造前**的对照，E2d 的图必须落到 build/e2d/，否则 before/after 会被
// 下一次运行覆盖。这里和 world.e3.run（FactoryEnvironmentStudio.cpp）走同一条截图通路
// （StagePlayer + FScreenshotRequest），只是把「同一机位 + 同一时刻 + 植被开/关」放进同一次
// 进程，这样 Tools/art/_e3_color_stats.py 与卡片遮罩统计能直接比对。
//
//   world.e2d.run grass <tileX> <tileY> [yaw=35]
//       e2d_grass_{2m,10m,30m} + 同机位 *_noveg（world.veg.scatter 0），12.2 h
//   world.e2d.run tod <tileX> <tileY> [yaw=35]
//       e2d_tod_{noon 12.4, golden 17.7, dusk 18.4, night 19.6}，35 m / pitch -6（= E3 tod 机位）
//   world.e2d.run perf <tileX> <tileY> [secs=8]
//       同一机位帧时间窗口（[E2d] perf 行）
// ===========================================================================
namespace
{
const TCHAR* const E2dShotDirName = TEXT("build/e2d");

FString E2dShotPath(const FString& Name)
{
	IFileManager::Get().MakeDirectory(*(FPaths::ProjectDir() / E2dShotDirName), true);
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / E2dShotDirName /
	                                         (Name + TEXT(".png")));
}

void E2dLogV(const TCHAR* Format, ...)
{
	TCHAR Buffer[1024];
	va_list Args;
	va_start(Args, Format);
	const TCHAR* FormatPtr = Format;
	FCString::GetVarArgs(Buffer, UE_ARRAY_COUNT(Buffer), FormatPtr, Args);
	va_end(Args);
	UE_LOG(LogSceneLighting, Display, TEXT("[E2d] %s"), Buffer);
}

/** 模拟地面高度（world.s24shot / world.e3.run 用的是同一个来源）。 */
float E2dGroundAt(UWorld* World, float X, float Y)
{
	if (USimSubsystem* Sim = USimSubsystem::Get(World))
	{
		if (Sim->IsRuntimeReady())
		{
			return static_cast<float>(
			    Sim->GetRuntime().GroundHeightCm(FMath::FloorToInt(X / 100.0f),
			                                     FMath::FloorToInt(Y / 100.0f)));
		}
	}
	return 0.0f;
}

/** 与 world.s24shot 相同的机位铺设：飞行模式、关菜单、地形窗口跟随、反射球重渲。 */
void E2dStageCamera(UWorld* World, const FVector& Location, const FRotator& Rotation, float Fov)
{
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn != nullptr)
	{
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
		Pawn->SetActorLocation(Location, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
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
	const int32 TileX = FMath::FloorToInt(Location.X / TileSizeCm);
	const int32 TileY = FMath::FloorToInt(Location.Y / TileSizeCm);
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
}

struct FE2dStep
{
	/** 0 exec / 1 stage camera (Location.Z = delta above ground) / 2 shot / 3 quit / 4 perf+ / 5 perf- */
	int32 Kind = 0;
	float Delay = 1.0f;
	FString Text;
	FVector Location = FVector::ZeroVector;
	FRotator Rotation = FRotator::ZeroRotator;
	float Fov = 0.0f;
};

struct FE2dRun
{
	TArray<FE2dStep> Steps;
	int32 Index = 0;
	double Next = 0.0;
	double StartAt = 0.0;
	TWeakObjectPtr<UWorld> World;

	FString PerfLabel;
	double PerfAccum = 0.0;
	int32 PerfFrames = 0;
	double PerfWorst = 0.0;
	int32 PerfOver16 = 0;
	TArray<float> PerfSamples;
};

TSharedPtr<FE2dRun> GE2dRun;
FTSTicker::FDelegateHandle GE2dTicker;

void E2dPushExec(FE2dRun& Run, float Delay, const TCHAR* Cmd)
{
	FE2dStep Step;
	Step.Kind = 0;
	Step.Delay = Delay;
	Step.Text = Cmd;
	Run.Steps.Add(MoveTemp(Step));
}

void E2dPushStage(FE2dRun& Run, float Delay, int32 TileX, int32 TileY, float DeltaZMeters,
                  float Pitch, float Yaw, float Fov = 0.0f)
{
	FE2dStep Step;
	Step.Kind = 1;
	Step.Delay = Delay;
	Step.Location = FVector(TileX * TileSizeCm + TileSizeCm * 0.5f,
	                        TileY * TileSizeCm + TileSizeCm * 0.5f, DeltaZMeters * 100.0f);
	Step.Rotation = FRotator(Pitch, Yaw, 0.0f);
	Step.Fov = Fov;
	Run.Steps.Add(MoveTemp(Step));
}

void E2dPushShot(FE2dRun& Run, float Delay, const TCHAR* Name)
{
	FE2dStep Step;
	Step.Kind = 2;
	Step.Delay = Delay;
	Step.Text = Name;
	Run.Steps.Add(MoveTemp(Step));
}

void E2dPushPerf(FE2dRun& Run, float StartDelay, float WindowSeconds, const TCHAR* Label)
{
	FE2dStep Start;
	Start.Kind = 4;
	Start.Delay = StartDelay;
	Start.Text = Label;
	Run.Steps.Add(MoveTemp(Start));
	FE2dStep Stop;
	Stop.Kind = 5;
	Stop.Delay = WindowSeconds;
	Stop.Text = Label;
	Run.Steps.Add(MoveTemp(Stop));
}

void E2dPushQuit(FE2dRun& Run, float Delay)
{
	FE2dStep Step;
	Step.Kind = 3;
	Step.Delay = Delay;
	Run.Steps.Add(MoveTemp(Step));
}

bool TickE2dRun(float DeltaTime)
{
	FE2dRun* Run = GE2dRun.Get();
	if (Run == nullptr)
	{
		return false;
	}
	UWorld* World = Run->World.Get();
	if (World == nullptr)
	{
		GE2dRun.Reset();
		return false;
	}
	if (!Run->PerfLabel.IsEmpty() && DeltaTime < 0.5f)
	{
		Run->PerfAccum += DeltaTime;
		++Run->PerfFrames;
		Run->PerfWorst = FMath::Max(Run->PerfWorst, static_cast<double>(DeltaTime));
		Run->PerfSamples.Add(DeltaTime);
		if (DeltaTime > 0.0166f)
		{
			++Run->PerfOver16;
		}
	}

	const double Now = FPlatformTime::Seconds();
	if (Now < Run->StartAt)
	{
		return true;
	}
	if (Run->Index >= Run->Steps.Num())
	{
		GE2dRun.Reset();
		return false;
	}
	if (Now < Run->Next)
	{
		return true;
	}
	const FE2dStep& Step = Run->Steps[Run->Index++];
	Run->Next = Now + Step.Delay;
	switch (Step.Kind)
	{
	case 0:
		E2dLogV(TEXT("exec: %s"), *Step.Text);
		if (GEngine != nullptr)
		{
			GEngine->Exec(World, *Step.Text);
		}
		break;
	case 1:
	{
		const FVector Target(Step.Location.X, Step.Location.Y,
		                     E2dGroundAt(World, Step.Location.X, Step.Location.Y) +
		                         Step.Location.Z);
		E2dLogV(TEXT("stage: (%.0f,%.0f,%.0f) pitch=%.1f yaw=%.1f"), Target.X, Target.Y,
		        Target.Z, Step.Rotation.Pitch, Step.Rotation.Yaw);
		E2dStageCamera(World, Target, Step.Rotation, Step.Fov);
		break;
	}
	case 2:
	{
		const FString Path = E2dShotPath(Step.Text);
		FScreenshotRequest::RequestScreenshot(Path, /*bShowInUI=*/false,
		                                      /*bAddFilenameSuffix=*/false);
		E2dLogV(TEXT("shot %s -> %s"), *Step.Text, *Path);
		break;
	}
	case 3:
	{
		E2dLogV(TEXT("sequence done"));
		GE2dRun.Reset();
		GLog->Flush();
		FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.e2d.run"));
		return false;
	}
	case 4:
		E2dLogV(TEXT("perf start %s"), *Step.Text);
		Run->PerfLabel = Step.Text;
		Run->PerfAccum = 0.0;
		Run->PerfFrames = 0;
		Run->PerfWorst = 0.0;
		Run->PerfOver16 = 0;
		Run->PerfSamples.Reset();
		break;
	case 5:
	{
		if (Run->PerfFrames > 0)
		{
			TArray<float> Sorted = Run->PerfSamples;
			Sorted.Sort();
			auto Pct = [&Sorted](float P)
			{
				const int32 N = Sorted.Num();
				return Sorted[FMath::Clamp(FMath::FloorToInt(N * P), 0, N - 1)];
			};
			E2dLogV(TEXT("perf %s: frames=%d avg=%.2f p50=%.2f p95=%.2f max=%.2f over16=%d"),
			        *Run->PerfLabel, Run->PerfFrames,
			        static_cast<float>(1000.0 * Run->PerfAccum / Run->PerfFrames),
			        static_cast<float>(1000.0 * Pct(0.50f)),
			        static_cast<float>(1000.0 * Pct(0.95f)),
			        static_cast<float>(1000.0 * Run->PerfWorst), Run->PerfOver16);
		}
		Run->PerfLabel.Reset();
		break;
	}
	default:
		break;
	}
	return true;
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GE2dRunCommand(
    TEXT("world.e2d.run"),
    TEXT("E2d: acceptance shots. world.e2d.run <grass|tod|perf> <tileX> <tileY> [yaw|secs]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (World == nullptr || Args.Num() < 3)
	        {
		        UE_LOG(LogSceneLighting, Warning,
		               TEXT("[E2d] world.e2d.run <grass|tod|perf> <tileX> <tileY> [yaw|secs]"));
		        return;
	        }
	        const FString Group = Args[0].ToLower();
	        const int32 TileX = FCString::Atoi(*Args[1]);
	        const int32 TileY = FCString::Atoi(*Args[2]);
	        const float Arg3 = Args.Num() > 3 ? FCString::Atof(*Args[3]) : 35.0f;
	        const float Yaw = Args.Num() > 3 ? Arg3 : 35.0f;

	        TSharedPtr<FE2dRun> Run = MakeShared<FE2dRun>();
	        Run->World = World;
	        Run->StartAt = FPlatformTime::Seconds() + 8.0;

	        if (Group == TEXT("grass"))
	        {
		        E2dPushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E2dPushExec(*Run, 1.0f, TEXT("world.time 12.2"));
		        struct FPairShot
		        {
			        float DeltaZ;
			        float Pitch;
			        const TCHAR* Name;
		        };
		        const FPairShot Pairs[] = {
		            {2.0f, -8.0f, TEXT("e2d_grass_2m")},
		            {10.0f, -20.0f, TEXT("e2d_grass_10m")},
		            {30.0f, -25.0f, TEXT("e2d_grass_30m")},
		        };
		        for (const FPairShot& Pair : Pairs)
		        {
			        E2dPushStage(*Run, 1.0f, TileX, TileY, Pair.DeltaZ, Pair.Pitch, Yaw);
			        E2dPushExec(*Run, 5.0f, TEXT("world.veg.rebuild"));
			        E2dPushShot(*Run, 2.5f, Pair.Name);
			        E2dPushExec(*Run, 2.0f, TEXT("world.veg.scatter 0"));
			        const FString OffName = FString(Pair.Name) + TEXT("_noveg");
			        E2dPushShot(*Run, 2.0f, *OffName);
			        E2dPushExec(*Run, 1.0f, TEXT("world.veg.scatter 1"));
		        }
		        E2dPushQuit(*Run, 1.0f);
	        }
	        else if (Group == TEXT("tod"))
	        {
		        E2dPushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        struct FHourShot
		        {
			        const TCHAR* Name;
			        float Hour;
		        };
		        // 19.9 h = 太阳高度 -29.7deg：刚好落在新阈值 -30 的 moonlit 一侧（旧阈值 -25 会是
		        // starry）。20.8 h 已经是 -41.7deg，按设计就该是星空，所以取阈值对应时刻。
		        const FHourShot Shots[] = {
		            {TEXT("e2d_tod_noon"), 12.4f},
		            {TEXT("e2d_tod_golden"), 17.7f},
		            {TEXT("e2d_tod_dusk"), 18.4f},
		            {TEXT("e2d_tod_night"), 19.6f},
		            {TEXT("e2d_tod_night199"), 19.9f},
		        };
		        for (const FHourShot& Shot : Shots)
		        {
			        E2dPushExec(*Run, 1.0f, *FString::Printf(TEXT("world.time %.2f"), Shot.Hour));
			        E2dPushStage(*Run, 1.0f, TileX, TileY, 35.0f, -6.0f, Yaw);
			        E2dPushShot(*Run, 5.0f, Shot.Name);
		        }
		        // E2d perf：同一进程里再取一段 1080p RTGI 帧时间（warmup 6 s + 采样 4 s +
		        // ProfileGPU 一次，GPU 分解落到日志里）。
		        E2dPushExec(*Run, 1.0f, TEXT("world.time 12.4"));
		        E2dPushStage(*Run, 1.0f, TileX, TileY, 35.0f, -12.0f, Yaw);
		        E2dPushExec(*Run, 6.0f, TEXT("world.veg.rebuild"));
		        E2dPushExec(*Run, 6.0f, TEXT("world.timepause 1"));
		        E2dPushPerf(*Run, 4.0f, 0.5f, TEXT("tod_noon_1080p_rtgi"));
		        E2dPushExec(*Run, 1.0f, TEXT("ProfileGPU"));
		        E2dPushQuit(*Run, 4.0f);
	        }
	        else if (Group == TEXT("perf"))
	        {
		        E2dPushExec(*Run, 1.0f, TEXT("world.timepause 1"));
		        E2dPushExec(*Run, 1.0f, TEXT("world.time 12.2"));
		        E2dPushStage(*Run, 1.0f, TileX, TileY, 35.0f, -12.0f, Yaw);
		        E2dPushExec(*Run, 6.0f, TEXT("world.veg.rebuild"));
		        E2dPushPerf(*Run, FMath::Clamp(Arg3, 2.0f, 20.0f), 0.5f, TEXT("noon_1080p_rtgi"));
		        E2dPushExec(*Run, 1.0f, TEXT("ProfileGPU"));
		        E2dPushQuit(*Run, 4.0f);
	        }
	        else
	        {
		        UE_LOG(LogSceneLighting, Warning, TEXT("[E2d] unknown group %s"), *Group);
		        return;
	        }

	        GE2dRun = Run;
	        if (!GE2dTicker.IsValid())
	        {
		        GE2dTicker = FTSTicker::GetCoreTicker().AddTicker(
		            FTickerDelegate::CreateLambda(
		                [](float Delta) -> bool
		                {
			                if (!GE2dRun.IsValid())
			                {
				                GE2dTicker.Reset();
				                return false;
			                }
			                return TickE2dRun(Delta);
		                }),
		            0.0f);
	        }
	        UE_LOG(LogSceneLighting, Display, TEXT("[E2d] run %s: %d steps, starts in 8 s"), *Group,
	               Run->Steps.Num());
        }));
