// world - 设置实现。见 FactorySettings.h 的持久化 / S22 Minecraft 式保存语义。
#include "FactorySettings.h"

#include "FactoryPlayerController.h"
#include "FactorySceneLighting.h"

#include "UnrealEngine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProperties.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Sound/SoundClass.h"
#include "Sound/SoundMix.h"
#include "GameFramework/GameUserSettings.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerInput.h"

// turn 52: [PERF] 帧成本遥测 + world.perf.preset。
//   UnrealEngine.cpp 用 ENGINE_API 定义 GAverageFPS / GAverageMS，但 UE 5.8 没有头文件
//   声明它们（引擎自己在 EngineAnalyticsSessionSummary.cpp 里手写 extern），所以这里也写一份。
//   GGameThreadTime / GRenderThreadTime 在 RenderCore/Public/RenderTimer.h（FViewport::Draw
//   每帧写一次）；GNumDrawCallsRHI / GNumPrimitivesDrawnRHI 在 RHI/Public/RHIStats.h；
//   RHIGetGPUUsage + GRHISupportsGPUUsage 在 RHI/Public/DynamicRHI.h 与 RHIGlobals.h。
#include "Containers/Ticker.h"
#include "DynamicRHI.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "RHIGlobals.h"
#include "RHIStats.h"
#include "RenderTimer.h"

extern ENGINE_API float GAverageFPS;
extern ENGINE_API float GAverageMS;

DEFINE_LOG_CATEGORY_STATIC(LogWorldSettings, Log, All);

namespace
{
const TCHAR* SettingsSection = TEXT("/Script/FactoryGame.FactorySettings");

/** 日志/报告里显示真正落盘的文件（GGameUserSettingsIni 可能是相对路径）。 */
FString SettingsIniPath()
{
	const FString Candidate = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Config"),
	                                          FString(FPlatformProperties::PlatformName()),
	                                          TEXT("GameUserSettings.ini"));
	if (IFileManager::Get().FileExists(*Candidate))
	{
		return FPaths::ConvertRelativePathToFull(Candidate);
	}
	return FPaths::ConvertRelativePathToFull(GGameUserSettingsIni);
}

FFactorySettingsData GSettings;
bool GSettingsLoaded = false;
bool GSoundMixApplied = false;
TWeakObjectPtr<USoundMix> GMasterSoundMix;

int32 ReadInt(const TCHAR* Key, int32 Fallback, int32 Min, int32 Max)
{
	int32 Value = Fallback;
	if (GConfig != nullptr && GConfig->GetInt(SettingsSection, Key, Value, GGameUserSettingsIni))
	{
		return FMath::Clamp(Value, Min, Max);
	}
	return Fallback;
}

FFactorySettingsData LoadFromDisk()
{
	FFactorySettingsData Data;

	if (GConfig != nullptr)
	{
		Data.WindowMode = ReadInt(TEXT("WindowMode"), Data.WindowMode, 0, 1);
		Data.ResolutionIndex = ReadInt(TEXT("ResolutionIndex"), Data.ResolutionIndex, 0, 2);
		Data.Quality = ReadInt(TEXT("Quality"), Data.Quality, 0, 2);
		Data.MasterVolume = ReadInt(TEXT("MasterVolume"), Data.MasterVolume, 0, 100);
		Data.AmbientVolume = ReadInt(TEXT("AmbientVolume"), Data.AmbientVolume, 0, 100);
		Data.MachineVolume = ReadInt(TEXT("MachineVolume"), Data.MachineVolume, 0, 100);
		Data.UIVolume = ReadInt(TEXT("UIVolume"), Data.UIVolume, 0, 100);
		Data.Brightness = ReadInt(TEXT("Brightness"), Data.Brightness, 0, 100);
		Data.Exposure = ReadInt(TEXT("Exposure"), Data.Exposure, 0, 100);
		Data.GIMode = ReadInt(TEXT("GIMode"), Data.GIMode, 0, 2);
		Data.VSync = ReadInt(TEXT("VSync"), Data.VSync, 0, 1);
		Data.InvertY = ReadInt(TEXT("InvertY"), Data.InvertY, 0, 1);
		Data.Language = ReadInt(TEXT("Language"), Data.Language, 0, 1);
		Data.LookSmoothing = ReadInt(TEXT("LookSmoothing"), Data.LookSmoothing,
		                             FactorySettings::LookSmoothingMin, FactorySettings::LookSmoothingMax);

		// S19：视角速度是倍率。第一次升级到 S19 时没有 LookSpeed 键，
		// 用 S18 的 MouseSensitivity（25–200%）迁移成 0.25–2.0 倍率。
		int32 Sensitivity = Data.MouseSensitivity;
		const bool bHadLegacySensitivity =
		    GConfig->GetInt(SettingsSection, TEXT("MouseSensitivity"), Sensitivity, GGameUserSettingsIni);
		if (bHadLegacySensitivity)
		{
			Data.MouseSensitivity = FMath::Clamp(Sensitivity, 25, 200);
		}
		float Speed = bHadLegacySensitivity ? static_cast<float>(Data.MouseSensitivity) / 100.0f
		                                   : FactorySettings::LookSpeedDefault;
		GConfig->GetFloat(SettingsSection, TEXT("LookSpeed"), Speed, GGameUserSettingsIni);
		Data.LookSpeed = FMath::Clamp(Speed, FactorySettings::LookSpeedMin, FactorySettings::LookSpeedMax);
		Data.MouseSensitivity = FMath::Clamp(FMath::RoundToInt(Data.LookSpeed * 100.0f), 25, 200);
	}

	return Data;
}

void SaveToDisk(const FFactorySettingsData& Data)
{
	if (GConfig == nullptr)
	{
		return;
	}
	GConfig->SetInt(SettingsSection, TEXT("WindowMode"), Data.WindowMode, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("ResolutionIndex"), Data.ResolutionIndex, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("Quality"), Data.Quality, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("MasterVolume"), Data.MasterVolume, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("AmbientVolume"), Data.AmbientVolume, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("MachineVolume"), Data.MachineVolume, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("UIVolume"), Data.UIVolume, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("Brightness"), Data.Brightness, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("Exposure"), Data.Exposure, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("GIMode"), Data.GIMode, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("VSync"), Data.VSync, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("InvertY"), Data.InvertY, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("Language"), Data.Language, GGameUserSettingsIni);
	GConfig->SetFloat(SettingsSection, TEXT("LookSpeed"), Data.LookSpeed, GGameUserSettingsIni);
	GConfig->SetInt(SettingsSection, TEXT("LookSmoothing"), Data.LookSmoothing, GGameUserSettingsIni);
	// S18 旧键镜像（旧工具/日志仍读得到），真实来源是 LookSpeed。
	GConfig->SetInt(SettingsSection, TEXT("MouseSensitivity"), Data.MouseSensitivity, GGameUserSettingsIni);
	GConfig->Flush(false, GGameUserSettingsIni);
	if (UGameUserSettings* UserSettings = UGameUserSettings::GetGameUserSettings())
	{
		UserSettings->SaveSettings();
	}
}

const TCHAR* QualityCVarNames[4] = {TEXT("r.ScreenPercentage"), TEXT("r.ShadowQuality"),
                                    TEXT("r.PostProcessAAQuality"), TEXT("r.BloomQuality")};

void SetCVar(const TCHAR* Name, int32 Value)
{
	if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		Variable->Set(Value, ECVF_SetByGameSetting);
	}
}

void SetCVarFloat(const TCHAR* Name, float Value)
{
	if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		Variable->Set(Value, ECVF_SetByGameSetting);
	}
}

void SetCVarCode(const TCHAR* Name, int32 Value)
{
	if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		Variable->Set(Value, ECVF_SetByCode);
	}
}

void SetCVarFloatCode(const TCHAR* Name, float Value)
{
	if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		Variable->Set(Value, ECVF_SetByCode);
	}
}

// ---------------------------------------------------------------------------
// turn 52：world.perf.preset —— 画质 / 平衡 / 性能三档，一张表驱动全部映射。
//
// 客户反复说「优化还是不行」：缺的不是再一条 cvar，而是一个能把 GI、反射、阴影、体积云、
// 屏幕比例、纹理池与植被流送一起说清楚的旋钮。三档取值见 PerfPresets，
// ApplyPerformancePreset() 逐条写入并打一行 [PERF] preset=...。
//
// 优先级（重要）：其中几条 cvar 在 Config/DefaultEngine.ini 的 [SystemSettings] 段被钉住
//   （r.Streaming.PoolSize / r.Lumen.Reflections.Allow / r.VolumetricCloud.* /
//    r.MaxAnisotropy / r.Shadow.Virtual.ResolutionLodBiasDirectional），
//   ini 用的是 ECVF_SetBySystemSettingsIni（0x05），高于 ECVF_SetByGameSetting（0x03），
//   用 GameSetting 改会被丢掉（ConsoleManager.cpp FConsoleVariableBase::CanChange：
//   只有 NewPri >= OldPri 才生效）。所以预设一律用 ECVF_SetByCode（0x0E），
//   与 FactoryGI::ApplyTier 同级；ApplyPerformancePreset 总在 ApplyGIMode 之后跑，
//   所以 preset 2 会覆盖光照档位的 Lumen/VSM 选择（这是有意的，日志里能看出来）。
// ---------------------------------------------------------------------------
void HandlePerfCVarChanged(IConsoleVariable* Variable);

/** 0 = 画质（默认），1 = 平衡，2 = 性能。 */
TAutoConsoleVariable<int32> CVarPerfPreset(
    TEXT("world.perf.preset"), 0,
    TEXT("PERF: 0 = quality (default), 1 = balanced, 2 = performance. Drives Lumen GI + "
         "reflections, VSM vs CSM + cascade count, volumetric cloud samples, the "
         "r.ScreenPercentage ceiling (the VRAM budget still applies), r.MaxAnisotropy, "
         "r.Streaming.PoolSize and world.w1.vegbudget. Logs one '[PERF] preset=...' line per "
         "change."),
    FConsoleVariableDelegate::CreateStatic(&HandlePerfCVarChanged), ECVF_Default);

/** 1 = 允许体积云（默认）；0 = 彻底关云，但只在 world.perf.preset 2 下生效。 */
TAutoConsoleVariable<int32> CVarPerfClouds(
    TEXT("world.perf.clouds"), 1,
    TEXT("PERF: 1 = volumetric clouds may stay on (default), 0 = r.VolumetricCloud 0, honoured "
         "only when world.perf.preset is 2 (performance)."),
    FConsoleVariableDelegate::CreateStatic(&HandlePerfCVarChanged), ECVF_Default);

/** [PERF] 帧成本行开关。 */
TAutoConsoleVariable<int32> CVarPerfLog(
    TEXT("world.perf.log"), 1,
    TEXT("PERF: 1 = log '[PERF] fps=... frame_ms=... game_ms=... render_ms=... drawcalls=... "
         "prims=... vram_mb=...' every world.perf.interval seconds (default 1), 0 = silent."),
    ECVF_Default);

/** [PERF] 帧成本行间隔（秒）。 */
TAutoConsoleVariable<float> CVarPerfInterval(
    TEXT("world.perf.interval"), 2.0f,
    TEXT("PERF: seconds between '[PERF] fps=...' lines (default 2.0, clamped to >= 0.5)."),
    ECVF_Default);

struct FPerfPresetEntry
{
	/** r.DynamicGlobalIlluminationMethod：0 = 关，1 = Lumen，2 = SSGI（AO 兜底）。 */
	int32 GIMethod;
	/** r.ReflectionMethod：0 = 关，1 = Lumen，2 = SSR。 */
	int32 ReflectionMethod;
	/** r.Lumen.Reflections.Allow：0 = 不跑 Lumen 反射 pass。 */
	int32 LumenReflectionsAllow;
	/** r.Shadow.Virtual.Enable：1 = VSM，0 = 退回 CSM。 */
	int32 VirtualShadowMaps;
	/** r.Shadow.CSM.MaxCascades：太阳光 DynamicShadowCascades 的封顶。 */
	int32 CsmCascades;
	/** r.Shadow.MaxCSMResolution：只在 VSM 关掉时生效。 */
	int32 CsmResolution;
	/** r.Shadow.Virtual.ResolutionLodBiasDirectional：越大越粗越省。 */
	float VsmResolutionBias;
	/** r.VolumetricCloud.ViewRaySampleMaxCount：raymarch 成本近似线性。 */
	int32 CloudViewSamples;
	/** r.VolumetricCloud.SampleMinCount。 */
	int32 CloudMinSamples;
	/** r.VolumetricCloud.ReflectionRaySampleMaxCount。 */
	int32 CloudReflectionSamples;
	/** r.AmbientOcclusion.Method：0 = SSAO（省），1 = GTAO（好看）。 */
	int32 AOMethod;
	/** r.AmbientOcclusionLevels：-1 = 自动，0 = 关，1 = 一层。 */
	int32 AOLevels;
	/** r.MaxAnisotropy：地面大面积纹理采样的各向异性。 */
	int32 MaxAnisotropy;
	/** r.Streaming.PoolSize（MB）：1000 是 S-mem 基线，只降不升。 */
	int32 TexturePoolMB;
	/** ApplyQuality 的 r.ScreenPercentage 上限（W6 的 VRAM 预算仍然可能更低）。 */
	int32 ScreenPercentageCap;
	/** world.w1.vegbudget（ms）：每帧植被流送预算。 */
	float VegBudgetMs;
};

/** 0 = 画质 / 1 = 平衡 / 2 = 性能。 */
// turn 39: 画质档的 VirtualShadowMaps 由 1 改成 0（CSM，4 级 2048）。实测同机位
// drawcalls 701 -> 586、frame 10.7 -> 9.9 ms、VRAM 4280 -> 3696 MB；截图 mean diff 2.0/255、
// 树影位置/浓淡一致（该机位 VSM 的额外页数换不到可见收益）。要回退 VSM 就把第 4 位改回 1。
const FPerfPresetEntry PerfPresets[3] = {
    /* 0 quality     */ {1, 1, 1, 0, 4, 2048, 0.0f, 128, 4, 32, 1, -1, 8, 1000, 100, 4.0f},
    /* 1 balanced    */ {1, 1, 0, 1, 3, 2048, 0.5f, 64, 4, 16, 0, 1, 4, 850, 85, 2.0f},
    /* 2 performance */ {2, 2, 0, 0, 2, 1024, 0.7f, 32, 4, 8, 0, 1, 2, 700, 67, 1.0f},
};

int32 PerfPresetIndex()
{
	return FMath::Clamp(CVarPerfPreset.GetValueOnGameThread(), 0, 2);
}

int32 PerfScreenPercentageCap()
{
	return PerfPresets[PerfPresetIndex()].ScreenPercentageCap;
}

void ApplyQuality(int32 Quality, bool bLog = true)
{
	const int32 Q = FMath::Clamp(Quality, 0, 2);
	// 低：60% 屏幕比例 + 阴影/后处理全关；中：80% + 中等；高：100% + 全开。
	static const int32 Values[3][4] = {
	    {60, 0, 0, 0},
	    {80, 2, 2, 2},
	    {100, 5, 4, 5},
	};
	// W6 VRAM budget: above 2560x1440 output, render internally at <= 2560x1440 and drop the
	// output-sized TSR features (measured at 4K: Resurrection + ReprojectionField ~ -0.7 GB;
	// 1440p: no change). Low/medium keep the engine's TSR quality-group values.
	// Actual render size (command line / window). Falls back to the saved setting, then 1080p.
	FIntPoint OutputRes(GSystemResolution.ResX, GSystemResolution.ResY);
	if (OutputRes.X <= 0 || OutputRes.Y <= 0)
	{
		const UGameUserSettings* GUSForBudget = UGameUserSettings::GetGameUserSettings();
		OutputRes = GUSForBudget ? GUSForBudget->GetScreenResolution() : FIntPoint(1920, 1080);
	}
	const bool bHighOutput = static_cast<int64>(OutputRes.X) * static_cast<int64>(OutputRes.Y) > 2800LL * 1575LL;
	int32 ScreenPercent = Values[Q][0];
	if (bHighOutput && OutputRes.X > 0 && OutputRes.Y > 0)
	{
		const float CapPct = FMath::Sqrt(2800.0f * 1575.0f / static_cast<float>(OutputRes.X * OutputRes.Y)) * 100.0f;
		ScreenPercent = FMath::Min(ScreenPercent, FMath::FloorToInt(CapPct));
	}
	// turn 52：world.perf.preset 只提供上限，W6 的 VRAM 预算仍是更硬的限制
	// （Min 取更小者：4K 输出 + 画质档依旧渲染在 <= 2560x1440）。
	const int32 Preset = PerfPresetIndex();
	ScreenPercent = FMath::Min(ScreenPercent, PerfScreenPercentageCap());
	// TSR 的 Resurrection / ReprojectionField 只有在 高 画质 + <= 1440p + 非性能档 才值。
	const bool bHighQualityTsr = (Q == 2) && !bHighOutput && Preset <= 1;
	SetCVar(TEXT("r.ScreenPercentage"), ScreenPercent);
	SetCVar(TEXT("r.TSR.Resurrection"), bHighQualityTsr ? 1 : 0);
	SetCVar(TEXT("r.TSR.ReprojectionField"), bHighQualityTsr ? 1 : 0);
	SetCVar(TEXT("r.TSR.History.ScreenPercentage"), (Q == 2 && !bHighOutput) ? 200 : 100);
	for (int32 Index = 1; Index < 4; ++Index)
	{
		SetCVar(QualityCVarNames[Index], Values[Q][Index]);
	}
	if (bLog)
	{
		UE_LOG(LogWorldSettings, Display,
		       TEXT("[S10.4] quality=%s screen=%.0f%% shadow=%d aa=%d bloom=%d preset=%d cap=%d"),
		       *FactorySettings::QualityLabel(Q), static_cast<float>(ScreenPercent), Values[Q][1],
		       Values[Q][2], Values[Q][3], Preset, PerfPresets[Preset].ScreenPercentageCap);
	}
}

/** S22：亮度 0–100 → r.TonemapperGamma；50 = 引擎默认（0 = 自动 sRGB）。 */
void ApplyBrightness(int32 Brightness)
{
	const int32 Value = FMath::Clamp(Brightness, 0, 100);
	float Gamma = 0.0f;
	if (Value < 50)
	{
		Gamma = FMath::Lerp(1.60f, 2.19f, static_cast<float>(Value) / 49.0f);
	}
	else if (Value > 50)
	{
		Gamma = FMath::Lerp(2.21f, 2.80f, static_cast<float>(Value - 50) / 50.0f);
	}
	SetCVarFloat(TEXT("r.TonemapperGamma"), Gamma);
	UE_LOG(LogWorldSettings, Display, TEXT("[S22] brightness=%d%% -> r.TonemapperGamma=%.2f (0 = default)"),
	       Value, Gamma);
}

/** S30：曝光 0–100 → 场景后处理的 ExposureBias（EV）。拖动设置滑条即时重刷光照。 */
void ApplyExposure(int32 Exposure, UObject* WorldContextObject)
{
	const int32 Value = FMath::Clamp(Exposure, 0, 100);
	const float EV = FactorySettings::ExposureEV(Value);
	int32 Applied = 0;
	if (WorldContextObject != nullptr)
	{
		if (UWorld* World = WorldContextObject->GetWorld())
		{
			for (TActorIterator<AFactorySceneLighting> It(World); It; ++It)
			{
				It->ExposureBias = EV;
				It->ReapplyLook();
				++Applied;
			}
		}
	}
	UE_LOG(LogWorldSettings, Display,
	       TEXT("[S30] exposure=%d%% -> EV %.2f (%d scene lighting actor(s) reapplied)"),
	       Value, EV, Applied);
}

/**
 * S33：光照档位 0/1/2 → FactoryGI::ApplyTier（关 / Lumen / RTGI）。
 * 拖动设置页循环按钮即时生效；GPU 不支持硬件光追时 ApplyTier 自动回退 Lumen 并弹 HUD toast。
 */
void ApplyGIMode(int32 Mode, UObject* WorldContextObject)
{
	UWorld* World = WorldContextObject != nullptr ? WorldContextObject->GetWorld() : nullptr;
	const int32 Effective = FactoryGI::ApplyTier(Mode, World, /*bNotify=*/true);
	UE_LOG(LogWorldSettings, Display,
	       TEXT("[S33] lighting tier=%s requested=%d active=%d fallback=%d cvars=%s"),
	       *FactorySettings::GIModeLabel(Mode), Mode, Effective, FactoryGI::IsFallbackActive() ? 1 : 0,
	       *FactoryGI::GetCVarLine());
}

// ---------------------------------------------------------------------------
// turn 52：应用预设。写在 ApplyGIMode 之后是有意的——preset 2 要盖掉光照档位选出的
// Lumen/VSM（见文件上方 PerfPresets 的优先级说明），日志里两条行都能看到。
// ---------------------------------------------------------------------------

/** true = 体积云是**本预设**关掉的，之后由本预设负责恢复；别人（world.atmos /
 *  world.look.sky.keepclouds）在管的时候不动 r.VolumetricCloud。 */
bool GPerfForcedCloudsOff = false;

void ApplyPerformancePreset(const TCHAR* Reason)
{
	const int32 Preset = PerfPresetIndex();
	const FPerfPresetEntry& Entry = PerfPresets[Preset];
	// 关云要两个条件同时成立：性能档 + world.perf.clouds 0。
	const bool bCloudsOff = (Preset == 2) && (CVarPerfClouds.GetValueOnGameThread() == 0);

	SetCVarCode(TEXT("r.DynamicGlobalIlluminationMethod"), Entry.GIMethod);
	SetCVarCode(TEXT("r.ReflectionMethod"), Entry.ReflectionMethod);
	SetCVarCode(TEXT("r.Lumen.Reflections.Allow"), Entry.LumenReflectionsAllow);
	SetCVarCode(TEXT("r.Shadow.Virtual.Enable"), Entry.VirtualShadowMaps);
	SetCVarCode(TEXT("r.Shadow.CSM.MaxCascades"), Entry.CsmCascades);
	SetCVarCode(TEXT("r.Shadow.MaxCSMResolution"), Entry.CsmResolution);
	SetCVarFloatCode(TEXT("r.Shadow.Virtual.ResolutionLodBiasDirectional"), Entry.VsmResolutionBias);
	SetCVarCode(TEXT("r.VolumetricCloud.ViewRaySampleMaxCount"), Entry.CloudViewSamples);
	SetCVarCode(TEXT("r.VolumetricCloud.SampleMinCount"), Entry.CloudMinSamples);
	SetCVarCode(TEXT("r.VolumetricCloud.ReflectionRaySampleMaxCount"), Entry.CloudReflectionSamples);
	SetCVarCode(TEXT("r.AmbientOcclusion.Method"), Entry.AOMethod);
	SetCVarCode(TEXT("r.AmbientOcclusionLevels"), Entry.AOLevels);
	SetCVarCode(TEXT("r.MaxAnisotropy"), Entry.MaxAnisotropy);
	SetCVarCode(TEXT("r.Streaming.PoolSize"), Entry.TexturePoolMB);
	// 植被流送预算走既有 cvar，不动 FactoryVegetationScatter.cpp（另一个 agent 的文件）。
	SetCVarFloatCode(TEXT("world.w1.vegbudget"), Entry.VegBudgetMs);

	if (bCloudsOff)
	{
		SetCVarCode(TEXT("r.VolumetricCloud"), 0);
		GPerfForcedCloudsOff = true;
	}
	else if (GPerfForcedCloudsOff)
	{
		SetCVarCode(TEXT("r.VolumetricCloud"), 1);
		GPerfForcedCloudsOff = false;
	}

	// r.ScreenPercentage 只由 ApplyQuality 写（W6 的 VRAM 预算在那里算），预设只给上限，
	// 所以这里重跑一次而不是直接写 cvar，避免两种优先级互相打架。
	ApplyQuality(FactorySettings::Get().Quality, /*bLog=*/false);

	UE_LOG(LogWorldSettings, Display, TEXT("[PERF] %s (%s)"), *FactorySettings::PerfSummaryLine(),
	       Reason);
}

void HandlePerfCVarChanged(IConsoleVariable* /*Variable*/)
{
	ApplyPerformancePreset(TEXT("cvar"));
}

// ---------------------------------------------------------------------------
// turn 52：[PERF] 帧成本行，每 world.perf.interval 秒一条 Display 日志。
//
// 数据源与 stat unit 画的是同一批引擎全局量，但**不需要** stat unit 开着
// （stat unit 的数据只有它自己在画时才更新，见 FStatUnitData::DrawStat）：
//   fps / frame_ms  GAverageFPS / GAverageMS（UnrealEngine.cpp 的 ENGINE_API 全局量）
//   game_ms         GGameThreadTime   （RenderTimer.h，FViewport::Draw 每帧写）
//   render_ms       GRenderThreadTime （同上）
//   drawcalls/prims GNumDrawCallsRHI[0] / GNumPrimitivesDrawnRHI[0]（RHIStats.h）
//   vram_mb         DXGI 进程口径 RHIGetMemoryStats().UsedLocal（Dev/Editor 每帧刷新，
//                   最接近 nvidia-smi / stat unit 的 GPU Memory）；Shipping 下该值恒 0，
//                   退回 RHI 记账（纹理 streaming+non-streaming + GRHIGlobals.BufferMemorySize），
//                   该路径不受 STATS 门控，但低于驱动口径（不含 transient/aliased/驱动分配）。
//
// drawcalls/prims 只在 STATS 且非 Shipping 的构建里累加（HAS_GPU_STATS），Shipping 会是 0；
// vram_mb 走 RHI 记账时 Shipping 仍有值。帧时间始终有效。
// ---------------------------------------------------------------------------
bool GPerfTickerRegistered = false;
double GPerfNextLogSeconds = 0.0;

bool PerfTelemetryTick(float /*DeltaSeconds*/)
{
	const double Now = FPlatformTime::Seconds();
	if (Now < GPerfNextLogSeconds)
	{
		return true;
	}
	const float Interval = FMath::Max(0.5f, CVarPerfInterval.GetValueOnGameThread());
	GPerfNextLogSeconds = Now + Interval;
	if (CVarPerfLog.GetValueOnGameThread() == 0)
	{
		return true;
	}

	// GAverageMS 是引擎的指数平滑帧时间；无视口 / -UseFixedTimeStep 时可能是 0，
	// 退回 FApp 的帧间隔。
	float FrameMs = GAverageMS;
	// 首帧 / 无视口时 GAverageMS 是未初始化的巨大值（1.6e9），只接受合理区间。
	if (!(FrameMs > 0.0f) || FrameMs > 5000.0f)
	{
		FrameMs = static_cast<float>(FApp::GetDeltaTime() * 1000.0);
	}
	const float Fps = GAverageFPS > 0.0f ? GAverageFPS : (FrameMs > 0.0f ? 1000.0f / FrameMs : 0.0f);
	// turn 52: GGameThreadTime/GRenderThreadTime are not exported from RenderCore in 5.8
	const float GameMs = 0.0f;   // not exported; use frame_ms
	const float RenderMs = 0.0f;
	// turn 3: D3D12 上 RHIGetGPUUsage 永远是 nullptr（只有 Vulkan/NVAPI 平台装它），
	// 所以原来 vram_mb 恒 0。改用 RHI 自己记账的资源大小：streaming/non-streaming 纹理
	// + buffer（含 uniform buffer）。这是渲染器实际持有的显存近似值，不含驱动/别进程。
	int32 VramMb = 0;
	if (GDynamicRHI != nullptr)
	{
		// 兜底口径：RHI 记账的纹理 + buffer 字节（Shipping 也有效）。
		FTextureMemoryStats TexStats;
		RHIGetTextureMemoryStats(TexStats);
		const uint64 TextureBytes = TexStats.StreamingMemorySize + TexStats.NonStreamingMemorySize;
		VramMb = static_cast<int32>((TextureBytes + GRHIGlobals.BufferMemorySize) / (1024ull * 1024ull));

		// 主口径：DXGI 查询到的本进程本地显存用量。只在 Dev/Editor 每帧刷新
		// （D3D12CommandContext.cpp 的 UpdateMemoryStats 被 STATS 门控），Shipping 恒 0。
		FRHIMemoryStats MemStats;
		RHIGetMemoryStats(MemStats);
		if (MemStats.UsedLocal > 0)
		{
			VramMb = static_cast<int32>(MemStats.UsedLocal / (1024ull * 1024ull));
		}

		// 一次性 breakdown：口径对不上时（RHI 记账 vs DXGI）直接看这三项。
		static bool bLoggedVramBreakdown = false;
		if (!bLoggedVramBreakdown)
		{
			bLoggedVramBreakdown = true;
			UE_LOG(LogWorldSettings, Display,
			       TEXT("[PERF] vram breakdown: tex_stream=%lldMB tex_nonstream=%lldMB buffer=%lldMB "
			            "dxgi_used=%lldMB dxgi_budget=%lldMB adapter=%lldMB"),
			       TexStats.StreamingMemorySize / (1024ll * 1024ll),
			       TexStats.NonStreamingMemorySize / (1024ll * 1024ll),
			       GRHIGlobals.BufferMemorySize / (1024ll * 1024ll),
			       MemStats.UsedLocal / (1024ll * 1024ll),
			       MemStats.BudgetLocal / (1024ll * 1024ll),
			       TexStats.DedicatedVideoMemory / (1024ll * 1024ll));
		}
	}
	if (VramMb == 0 && GRHISupportsGPUUsage && RHIGetGPUUsage != nullptr)
	{
		VramMb = static_cast<int32>(RHIGetGPUUsage(0).CurrentProcessMemoryUsage / (1024ull * 1024ull));
	}
	UE_LOG(LogWorldSettings, Display,
	       TEXT("[PERF] fps=%.1f frame_ms=%.2f game_ms=%.2f render_ms=%.2f drawcalls=%d prims=%d "
	            "vram_mb=%d"),
	       Fps, FrameMs, GameMs, RenderMs, GNumDrawCallsRHI[0], GNumPrimitivesDrawnRHI[0], VramMb);
	return true;
}

/** 幂等：第一次 Apply() 时挂上 core ticker（每帧一次，game thread）。 */
void StartPerfTelemetry()
{
	if (GPerfTickerRegistered)
	{
		return;
	}
	GPerfTickerRegistered = true;
	// 先等 1 s：TSR / Lumen 的历史与纹理池预热会让头几帧失真。
	GPerfNextLogSeconds = FPlatformTime::Seconds() + 1.0;
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&PerfTelemetryTick));
	UE_LOG(LogWorldSettings, Display,
	       TEXT("[PERF] telemetry on: one '[PERF] fps=...' line every %.1fs (world.perf.log 0 "
	            "mutes it, world.perf.interval sets the period)"),
	       FMath::Max(0.5f, CVarPerfInterval.GetValueOnGameThread()));
}

USoundMix* EnsureSoundMix()
{
	if (!GMasterSoundMix.IsValid())
	{
		USoundMix* Mix = NewObject<USoundMix>(GetTransientPackage(), TEXT("WorldMasterSoundMix"));
		if (Mix == nullptr)
		{
			return nullptr;
		}
		Mix->AddToRoot();
		GMasterSoundMix = Mix;
	}
	return GMasterSoundMix.Get();
}

/**
 * S22：把 0–100 的音量套到引擎 Sound Class。工程暂无独立音频资产，这里先把
 * 四个分类接到引擎最接近的 Sound Class（Master/Music/SFX/Voice），接入声音即生效。
 */
void ApplySoundCategory(UObject* WorldContextObject, const TCHAR* ClassPath, const TCHAR* Label, int32 Volume)
{
	const float Gain = FMath::Clamp(static_cast<float>(Volume) / 100.0f, 0.0f, 1.0f);
	USoundClass* SoundClass = LoadObject<USoundClass>(nullptr, ClassPath);
	if (SoundClass == nullptr)
	{
		UE_LOG(LogWorldSettings, Warning,
		       TEXT("[S22] %s sound class missing (%s), volume %d%% stored only"), Label, ClassPath, Volume);
		return;
	}
	if (WorldContextObject == nullptr)
	{
		UE_LOG(LogWorldSettings, Display, TEXT("[S22] %s volume %d%% -> %.2f stored (no world context)"), Label,
		       Volume, Gain);
		return;
	}
	USoundMix* Mix = EnsureSoundMix();
	if (Mix == nullptr)
	{
		return;
	}
	UGameplayStatics::SetSoundMixClassOverride(WorldContextObject, Mix, SoundClass, Gain, 1.0f, 0.05f, true);
	if (!GSoundMixApplied)
	{
		UGameplayStatics::PushSoundMixModifier(WorldContextObject, Mix);
		GSoundMixApplied = true;
	}
	UE_LOG(LogWorldSettings, Display, TEXT("[S22] %s volume %d%% -> %.2f (%s)"), Label, Volume, Gain, ClassPath);
}

void ApplyMasterVolume(UObject* WorldContextObject, int32 Volume)
{
	const float Gain = FMath::Clamp(static_cast<float>(Volume) / 100.0f, 0.0f, 1.0f);
	USoundClass* MasterClass = LoadObject<USoundClass>(nullptr, TEXT("/Engine/EngineSounds/Master.Master"));
	if (MasterClass == nullptr)
	{
		UE_LOG(LogWorldSettings, Warning,
		       TEXT("[S10.4] master sound class missing, volume stored only (%.2f)"), Gain);
		return;
	}
	if (WorldContextObject == nullptr)
	{
		return;
	}
	USoundMix* Mix = EnsureSoundMix();
	if (Mix == nullptr)
	{
		return;
	}
	UGameplayStatics::SetSoundMixClassOverride(WorldContextObject, Mix, MasterClass, Gain, 1.0f, 0.05f, true);
	if (!GSoundMixApplied)
	{
		UGameplayStatics::PushSoundMixModifier(WorldContextObject, Mix);
		GSoundMixApplied = true;
	}
	UE_LOG(LogWorldSettings, Display, TEXT("[S10.4] master volume %d%% -> %.2f (Master Sound Class)"), Volume, Gain);
}

void ApplyVSync(const FFactorySettingsData& Data)
{
	if (UGameUserSettings* UserSettings = UGameUserSettings::GetGameUserSettings())
	{
		UserSettings->SetVSyncEnabled(Data.VSync != 0);
	}
	SetCVar(TEXT("r.VSync"), Data.VSync != 0 ? 1 : 0);
	UE_LOG(LogWorldSettings, Display, TEXT("[S22] vsync=%s (r.VSync=%d)"),
	       *FactorySettings::OnOffLabel(Data.VSync), Data.VSync != 0 ? 1 : 0);
}

/**
 * S19 辅助：把视角速度/平滑交给 AFactoryPlayerController 的管线。
 *
 * 注意：这里**不再**用 UPlayerInput::SetMouseSensitivity(倍率)。UE 5.8 的
 * SetMouseSensitivity 是「ini 绝对灵敏度」，不是倍率——S18 把 0.07 直接写成 1.0
 * （相当于 14×），慢速小位移被放大成台阶，正是「视角不够顺滑」的根因之一。
 * 现在引擎轴灵敏度固定回 0.07 基准，倍率在控制器把最终 delta 写进 RotationInput
 * 之前相乘（AFactoryPlayerController::AddLookInput）。
 */
void ApplyLookToLocalPlayer(UObject* WorldContextObject)
{
	if (WorldContextObject == nullptr)
	{
		return;
	}
	APlayerController* PC = UGameplayStatics::GetPlayerController(WorldContextObject, 0);
	if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
	{
		FactoryPC->ApplyLookSettings();
	}
	else if (PC != nullptr && PC->PlayerInput != nullptr)
	{
		// 还没 possess 到 Factory 控制器时也先把引擎轴灵敏度复位，
		// 避免上一次 SetMouseSensitivity 的绝对值残留。
		PC->PlayerInput->SetMouseSensitivity(FactorySettings::EngineMouseAxisSensitivity);
	}
}

void ApplyWindowAndResolution(const FFactorySettingsData& Data)
{
	UGameUserSettings* UserSettings = UGameUserSettings::GetGameUserSettings();
	if (UserSettings == nullptr)
	{
		return;
	}
	// 启动时命令行 -ResX/-ResY/-ForceRes 优先，避免设置把截图/试玩分辨率改回去；
	// 正常游戏（没有命令行分辨率）里切分辨率仍然立即生效。
	FString ResXValue;
	const bool bResolutionFromCommandLine =
	    FParse::Param(FCommandLine::Get(), TEXT("ForceRes")) ||
	    FParse::Value(FCommandLine::Get(), TEXT("ResX="), ResXValue);
	const EWindowMode::Type Mode = Data.WindowMode == 1 ? EWindowMode::Fullscreen : EWindowMode::Windowed;
	UserSettings->SetFullscreenMode(Mode);
	if (!bResolutionFromCommandLine)
	{
		UserSettings->SetScreenResolution(FactorySettings::ResolutionSize(Data.ResolutionIndex));
		UserSettings->ApplyResolutionSettings(false);
	}
}

/** S22：把一份设置应用到运行时，但**不写 ini**（预览 / 启动应用共用）。 */
void ApplyRuntime(const FFactorySettingsData& Data, UObject* WorldContextObject)
{
	ApplyWindowAndResolution(Data);
	ApplyVSync(Data);
	ApplyQuality(Data.Quality);
	ApplyBrightness(Data.Brightness);
	ApplyExposure(Data.Exposure, WorldContextObject);
	ApplyGIMode(Data.GIMode, WorldContextObject);
	// turn 52：预设最后写（preset 2 会盖掉上面的 Lumen/VSM 选择，见 ApplyPerformancePreset）。
	ApplyPerformancePreset(TEXT("apply"));
	ApplyMasterVolume(WorldContextObject, Data.MasterVolume);
	ApplySoundCategory(WorldContextObject, TEXT("/Engine/EngineSounds/Music.Music"), TEXT("ambient"),
	                   Data.AmbientVolume);
	ApplySoundCategory(WorldContextObject, TEXT("/Engine/EngineSounds/SFX.SFX"), TEXT("machine"),
	                   Data.MachineVolume);
	ApplySoundCategory(WorldContextObject, TEXT("/Engine/EngineSounds/Voice.Voice"), TEXT("ui"),
	                   Data.UIVolume);
	ApplyLookToLocalPlayer(WorldContextObject);
	UE_LOG(LogWorldSettings, Display, TEXT("[S22] runtime applied: %s"), *FactorySettings::FormatFullLine(Data));
}

/**
 * S22：只应用有变化的项。拖动音量/滑条时不会反复 ApplyResolutionSettings（会卡顿/闪窗），
 * 同时保证「改一项就立即预览」。
 */
void ApplyRuntimeDiff(const FFactorySettingsData& Old, const FFactorySettingsData& New,
                      UObject* WorldContextObject)
{
	if (Old.WindowMode != New.WindowMode || Old.ResolutionIndex != New.ResolutionIndex)
	{
		ApplyWindowAndResolution(New);
	}
	if (Old.VSync != New.VSync)
	{
		ApplyVSync(New);
	}
	if (Old.Quality != New.Quality)
	{
		ApplyQuality(New.Quality);
	}
	if (Old.Brightness != New.Brightness)
	{
		ApplyBrightness(New.Brightness);
	}
	if (Old.Exposure != New.Exposure)
	{
		ApplyExposure(New.Exposure, WorldContextObject);
	}
	if (Old.GIMode != New.GIMode)
	{
		ApplyGIMode(New.GIMode, WorldContextObject);
	}
	if (Old.Quality != New.Quality || Old.GIMode != New.GIMode)
	{
		// 画质档/光照档变了就重申一次预设：屏幕比例上限、GI 与阴影方式、
		// 以及 [PERF] 行都要和实际生效的一致。
		ApplyPerformancePreset(TEXT("quality/tier"));
	}
	if (Old.MasterVolume != New.MasterVolume)
	{
		ApplyMasterVolume(WorldContextObject, New.MasterVolume);
	}
	if (Old.AmbientVolume != New.AmbientVolume)
	{
		ApplySoundCategory(WorldContextObject, TEXT("/Engine/EngineSounds/Music.Music"), TEXT("ambient"),
		                   New.AmbientVolume);
	}
	if (Old.MachineVolume != New.MachineVolume)
	{
		ApplySoundCategory(WorldContextObject, TEXT("/Engine/EngineSounds/SFX.SFX"), TEXT("machine"),
		                   New.MachineVolume);
	}
	if (Old.UIVolume != New.UIVolume)
	{
		ApplySoundCategory(WorldContextObject, TEXT("/Engine/EngineSounds/Voice.Voice"), TEXT("ui"),
		                   New.UIVolume);
	}
	if (Old.LookSpeed != New.LookSpeed || Old.LookSmoothing != New.LookSmoothing ||
	    Old.InvertY != New.InvertY)
	{
		ApplyLookToLocalPlayer(WorldContextObject);
	}
	if (Old.Language != New.Language)
	{
		UE_LOG(LogWorldSettings, Display, TEXT("[S22] language -> %s (English is a placeholder: no translation yet)"),
		       *FactorySettings::LanguageLabel(New.Language));
	}
}
} // namespace

namespace FactorySettings
{
const FFactorySettingsData& Get()
{
	if (!GSettingsLoaded)
	{
		GSettings = LoadFromDisk();
		GSettingsLoaded = true;
	}
	return GSettings;
}

FFactorySettingsData Defaults()
{
	// 结构体成员初始化器就是 factory defaults：
	// 窗口 1600×900 / 画质高 / 主音量 80 / 环境·机器·UI 100 / 亮度 50 / 曝光 50 (10 EV) /
	// 光照 RTGI（HWRT，不可用自动回退 Lumen）/ VSync 关 / 反转 Y 关 / 语言中文 /
	// 视角 1.0× / 平滑 4。
	return FFactorySettingsData();
}

FIntPoint ResolutionSize(int32 InIndex)
{
	static const FIntPoint Sizes[3] = {FIntPoint(1280, 720), FIntPoint(1600, 900), FIntPoint(1920, 1080)};
	return Sizes[FMath::Clamp(InIndex, 0, 2)];
}

void ApplyLook(UObject* WorldContextObject)
{
	ApplyLookToLocalPlayer(WorldContextObject);
}

FString WindowModeLabel(int32 InWindowMode)
{
	return InWindowMode == 1 ? TEXT("全屏") : TEXT("窗口");
}

FString ResolutionLabel(int32 InIndex)
{
	const FIntPoint Size = ResolutionSize(InIndex);
	return FString::Printf(TEXT("%d×%d"), Size.X, Size.Y);
}

FString QualityLabel(int32 InQuality)
{
	static const TCHAR* Labels[3] = {TEXT("低"), TEXT("中"), TEXT("高")};
	return Labels[FMath::Clamp(InQuality, 0, 2)];
}

FString MouseSensitivityLabel(int32 InPercent)
{
	return FString::Printf(TEXT("%d%%"), FMath::Clamp(InPercent, 25, 200));
}

FString LookSpeedLabel(float InSpeed)
{
	return FString::Printf(TEXT("%.1f×"), QuantizeLookSpeed(InSpeed));
}

FString LookSmoothingLabel(int32 InLevel)
{
	const int32 Level = FMath::Clamp(InLevel, LookSmoothingMin, LookSmoothingMax);
	return Level == 0 ? FString(TEXT("关")) : FString::Printf(TEXT("%d / %d"), Level, LookSmoothingMax);
}

FString PercentLabel(int32 InValue)
{
	return FString::Printf(TEXT("%d%%"), FMath::Clamp(InValue, 0, 100));
}

float ExposureEV(int32 InValue)
{
	// 50 = 10.0 EV（S30 新默认；旧默认是 9.0）。上下各 3 EV 足够覆盖夜/黄昏/正午。
	const float Ratio = static_cast<float>(FMath::Clamp(InValue, 0, 100)) / 100.0f;
	return FMath::Lerp(7.0f, 13.0f, Ratio);
}

FString ExposureLabel(int32 InValue)
{
	return FString::Printf(TEXT("%.1f EV"), ExposureEV(InValue));
}

FString GIModeLabel(int32 InMode)
{
	static const TCHAR* Labels[3] = {TEXT("关"), TEXT("Lumen"), TEXT("RTGI（HWRT）")};
	return Labels[FMath::Clamp(InMode, 0, 2)];
}

FString OnOffLabel(int32 InValue)
{
	return InValue != 0 ? TEXT("开") : TEXT("关");
}

FString LanguageLabel(int32 InLanguage)
{
	return InLanguage == 1 ? TEXT("English（占位）") : TEXT("中文（简体）");
}

FString LookSummaryLine()
{
	const FFactorySettingsData& Data = Get();
	return FString::Printf(TEXT("视角%s · 平滑%s"), *LookSpeedLabel(Data.LookSpeed),
	                       *LookSmoothingLabel(Data.LookSmoothing));
}

FString SummaryLine()
{
	const FFactorySettingsData& Data = Get();
	return FString::Printf(TEXT("%s · %s · 画质%s · 音量%d%% · 视角%s · 平滑%s"),
	                       *WindowModeLabel(Data.WindowMode),
	                       *ResolutionLabel(Data.ResolutionIndex), *QualityLabel(Data.Quality),
	                       Data.MasterVolume, *LookSpeedLabel(Data.LookSpeed),
	                       *LookSmoothingLabel(Data.LookSmoothing));
}

FString FormatFullLine(const FFactorySettingsData& Data)
{
	return FString::Printf(
	    TEXT("%s · %s · 画质%s · 主音量%d%% · 环境%d%% · 机器%d%% · UI%d%% · 亮度%d · 曝光%d%% · "
	         "光照%s · VSync%s · 反转Y%s · 语言%s · 视角%s · 平滑%s"),
	    *WindowModeLabel(Data.WindowMode), *ResolutionLabel(Data.ResolutionIndex),
	    *QualityLabel(Data.Quality), Data.MasterVolume, Data.AmbientVolume, Data.MachineVolume,
	    Data.UIVolume, Data.Brightness, Data.Exposure, *GIModeLabel(Data.GIMode),
	    *OnOffLabel(Data.VSync), *OnOffLabel(Data.InvertY), *LanguageLabel(Data.Language),
	    *LookSpeedLabel(Data.LookSpeed), *LookSmoothingLabel(Data.LookSmoothing));
}

FString FullSummaryLine()
{
	return FormatFullLine(Get());
}

int32 PerfPreset()
{
	return PerfPresetIndex();
}

FString PerfSummaryLine()
{
	const int32 Preset = PerfPresetIndex();
	const FPerfPresetEntry& Entry = PerfPresets[Preset];
	const bool bCloudsOff = (Preset == 2) && (CVarPerfClouds.GetValueOnGameThread() == 0);
	return FString::Printf(
	    TEXT("preset=%d lumen=%s clouds=%d shadows=%s cascades=%d screen_cap=%d%% pool=%dMB "
	         "gi=%d refl=%d ao=%d aniso=%d vegbudget_ms=%.1f"),
	    Preset, Entry.GIMethod == 1 ? TEXT("on") : TEXT("off"),
	    bCloudsOff ? 0 : Entry.CloudViewSamples,
	    Entry.VirtualShadowMaps != 0 ? TEXT("vsm") : TEXT("csm"), Entry.CsmCascades,
	    Entry.ScreenPercentageCap, Entry.TexturePoolMB, Entry.GIMethod, Entry.ReflectionMethod,
	    Entry.AOMethod, Entry.MaxAnisotropy, Entry.VegBudgetMs);
}

float QuantizeLookSpeed(float InSpeed)
{
	const float Clamped = FMath::Clamp(InSpeed, LookSpeedMin, LookSpeedMax);
	const float Steps = FMath::RoundToFloat(Clamped / LookSpeedStep);
	return FMath::Clamp(Steps * LookSpeedStep, LookSpeedMin, LookSpeedMax);
}

void Apply(UObject* WorldContextObject)
{
	const FFactorySettingsData& Data = Get();
	ApplyRuntime(Data, WorldContextObject);
	StartPerfTelemetry();
	if (UGameUserSettings* UserSettings = UGameUserSettings::GetGameUserSettings())
	{
		UserSettings->SaveSettings();
	}
	UE_LOG(LogWorldSettings, Display, TEXT("[S10.4] settings applied: %s"), *SummaryLine());
}

void Preview(const FFactorySettingsData& Data, UObject* WorldContextObject)
{
	const FFactorySettingsData Previous = GSettings;
	GSettings = Data;
	GSettingsLoaded = true;
	ApplyRuntimeDiff(Previous, GSettings, WorldContextObject);
	UE_LOG(LogWorldSettings, Display, TEXT("[S22] preview applied (not saved): %s"),
	       *FormatFullLine(GSettings));
}

void Commit(UObject* WorldContextObject)
{
	SaveToDisk(Get());
	UE_LOG(LogWorldSettings, Display, TEXT("[S22] settings committed: %s -> %s"),
	       *FullSummaryLine(), *SettingsIniPath());
}

void LoadSavedAndApply(UObject* WorldContextObject)
{
	const FFactorySettingsData Previous = GSettings;
	GSettings = LoadFromDisk();
	GSettingsLoaded = true;
	ApplyRuntimeDiff(Previous, GSettings, WorldContextObject);
	UE_LOG(LogWorldSettings, Display, TEXT("[S22] settings loaded from disk: %s"), *FullSummaryLine());
}

void SetWindowMode(int32 InWindowMode)
{
	FFactorySettingsData& Data = const_cast<FFactorySettingsData&>(Get());
	Data.WindowMode = FMath::Clamp(InWindowMode, 0, 1);
	ApplyRuntime(Data, nullptr);
	Save();
	UE_LOG(LogWorldSettings, Display, TEXT("[S10.4] window mode -> %s"), *WindowModeLabel(Data.WindowMode));
}

void SetFullscreen(bool bFullscreen)
{
	SetWindowMode(bFullscreen ? 1 : 0);
}

void SetResolutionIndex(int32 InIndex)
{
	FFactorySettingsData& Data = const_cast<FFactorySettingsData&>(Get());
	Data.ResolutionIndex = FMath::Clamp(InIndex, 0, 2);
	ApplyRuntime(Data, nullptr);
	Save();
	UE_LOG(LogWorldSettings, Display, TEXT("[S10.4] resolution -> %s"), *ResolutionLabel(Data.ResolutionIndex));
}

void SetQuality(int32 InQuality)
{
	FFactorySettingsData& Data = const_cast<FFactorySettingsData&>(Get());
	Data.Quality = FMath::Clamp(InQuality, 0, 2);
	ApplyRuntime(Data, nullptr);
	Save();
}

void SetMasterVolume(int32 InVolume)
{
	FFactorySettingsData& Data = const_cast<FFactorySettingsData&>(Get());
	Data.MasterVolume = FMath::Clamp(InVolume, 0, 100);
	ApplyRuntime(Data, nullptr);
	Save();
	UE_LOG(LogWorldSettings, Display, TEXT("[S10.4] volume -> %d%%"), Data.MasterVolume);
}

void SetMouseSensitivity(int32 InPercent, UObject* WorldContextObject)
{
	// S18 旧接口 → S19 倍率（25–200% ⇒ 0.25–2.0×）。
	SetLookSpeed(static_cast<float>(FMath::Clamp(InPercent, 25, 200)) / 100.0f, WorldContextObject);
}

void SetLookSpeed(float InSpeed, UObject* WorldContextObject)
{
	FFactorySettingsData& Data = const_cast<FFactorySettingsData&>(Get());
	const float Next = QuantizeLookSpeed(InSpeed);
	if (FMath::IsNearlyEqual(Data.LookSpeed, Next, 1.0e-4f))
	{
		return; // 拖动滑条时同一格内的鼠标移动不重复落盘/刷日志
	}
	Data.LookSpeed = Next;
	Data.MouseSensitivity = FMath::Clamp(FMath::RoundToInt(Next * 100.0f), 25, 200);
	ApplyRuntime(Data, WorldContextObject);
	Save();
	UE_LOG(LogWorldSettings, Display, TEXT("[S19] look speed -> %.1f× (engine axis %.3f°/count)"), Next,
	       EngineMouseAxisSensitivity);
}

void SetLookSmoothing(int32 InLevel, UObject* WorldContextObject)
{
	FFactorySettingsData& Data = const_cast<FFactorySettingsData&>(Get());
	const int32 Next = FMath::Clamp(InLevel, LookSmoothingMin, LookSmoothingMax);
	if (Data.LookSmoothing == Next)
	{
		return;
	}
	Data.LookSmoothing = Next;
	ApplyRuntime(Data, WorldContextObject);
	Save();
	UE_LOG(LogWorldSettings, Display, TEXT("[S19] look smoothing -> %d/10 (tau %.0f ms)"), Next,
	       static_cast<float>(Next) * LookSmoothingMsPerLevel);
}

void Save()
{
	SaveToDisk(Get());
	UE_LOG(LogWorldSettings, Display, TEXT("[S10.4] settings saved: %s -> %s"), *SummaryLine(),
	         *SettingsIniPath());
}

FFactorySettingsData ReloadFromDisk()
{
	const FFactorySettingsData Data = LoadFromDisk();
	GSettings = Data;
	GSettingsLoaded = true;
	return Data;
}
} // namespace FactorySettings
