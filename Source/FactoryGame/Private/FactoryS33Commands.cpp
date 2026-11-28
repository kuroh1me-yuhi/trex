// world - S33 光线追踪全局光照：运行时切档 / 验收 / 1080p A-B 截图命令。
//
//   world.s33gi <0|1|2>       切档：0 = 关（S30 HDRI 直光）/ 1 = Lumen / 2 = RTGI（HWRT）。
//                             与设置页「光照」循环按钮、world.look gi 走同一条 FactoryGI::ApplyTier。
//   world.s33status           一行能力 + 档位 + cvar + 持久化设置（日志/报告用）。
//   world.s33test [AutoQuit=1]
//      验收：(a) DefaultEngine.ini 的 UE 5.8 键值（DX12/SM6/RT/SkinCache/Lumen/DF）；
//            (b) 本机能力（D3D12/SM6/RHI DXR/r.RayTracing）；
//            (c) 三档 cvar 组合 + 请求/生效/回退语义；
//            (d) 设置页「光照」循环按钮 + 预览不落盘 + 完成(Esc)落盘 + 重开读回 + 恢复；
//            (e) HUD toast（切档提示；不支持 RTGI 时必须提示已回退）。
//   world.s33shot [AutoQuit=1] [MinMachines=0]
//      同一机位三档 A/B（RTGI / Lumen / 关）+ 设置页「光照」档位截图，写
//      Saved/Screenshots/S33/*.png（1920×1080 由启动参数决定）。
//
// 只读/切换渲染 cvar、设置与截图；不改 Core/Sim/存档/世界生成/资产导入。
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProperties.h"
#include "HAL/PlatformTime.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#include "Containers/Ticker.h"
#include "CoreGlobals.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "UnrealClient.h"

#include "FactoryHUDWidget.h"
#include "FactoryMenuWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySceneLighting.h"
#include "FactorySettings.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS33, Log, All);

namespace
{
const TCHAR* S33SettingsSection = TEXT("/Script/FactoryGame.FactorySettings");

AFactoryPlayerController* FindS33PC(UWorld* World)
{
	if (World == nullptr)
	{
		return nullptr;
	}
	for (TActorIterator<AFactoryPlayerController> It(World); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

AFactorySceneLighting* FindS33Lighting(UWorld* World)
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

int32 ReadIniInt(const TCHAR* Key, int32 Fallback)
{
	int32 Value = Fallback;
	if (GConfig != nullptr && GConfig->GetInt(S33SettingsSection, Key, Value, GGameUserSettingsIni))
	{
		return Value;
	}
	return Fallback;
}

FString S33SettingsIniPath()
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

void Check(int32& Pass, int32& Fail, FString& FailList, const TCHAR* Name, bool bOk, const FString& Detail)
{
	if (bOk)
	{
		++Pass;
	}
	else
	{
		++Fail;
		FailList += FString::Printf(TEXT("%s; "), Name);
	}
	UE_LOG(LogWorldS33, Display, TEXT("[S33][TEST] CHECK %s=%s %s"), Name,
	       bOk ? TEXT("PASS") : TEXT("FAIL"), *Detail);
}

int32 CVarInt(const TCHAR* Name)
{
	const IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name);
	return Variable != nullptr ? Variable->GetInt() : -1;
}

/** 期望的生效档位（与 FactoryGI::ApplyTier 的回退链一致）。 */
int32 ExpectedActiveTier(int32 Requested)
{
	if (Requested == FactoryGI::RTGI && !FactoryGI::IsHardwareRayTracingAvailable())
	{
		return FactoryGI::IsLumenAvailable() ? FactoryGI::Lumen : FactoryGI::Off;
	}
	if (Requested == FactoryGI::Lumen && !FactoryGI::IsLumenAvailable())
	{
		return FactoryGI::Off;
	}
	return Requested;
}

/** 生效档位对应的 cvar 组合（与 ApplyTier 相同）。 */
bool CVarsMatchTier(int32 Tier)
{
	const int32 ExpectedGI = Tier == FactoryGI::Off ? 0 : 1;
	const int32 ExpectedRefl = Tier == FactoryGI::Off ? 2 : 1;
	const int32 ExpectedHWRT = Tier == FactoryGI::RTGI ? 1 : 0;
	const int32 ExpectedVSM = Tier == FactoryGI::Off ? 0 : 1;
	return CVarInt(TEXT("r.DynamicGlobalIlluminationMethod")) == ExpectedGI &&
	       CVarInt(TEXT("r.ReflectionMethod")) == ExpectedRefl &&
	       CVarInt(TEXT("r.Lumen.HardwareRayTracing")) == ExpectedHWRT &&
	       CVarInt(TEXT("r.Shadow.Virtual.Enable")) == ExpectedVSM;
}

FString DescribeCVars()
{
	return FString::Printf(TEXT("gi=%d refl=%d hwrt=%d vsm=%d rt=%d df=%d"),
	                       CVarInt(TEXT("r.DynamicGlobalIlluminationMethod")),
	                       CVarInt(TEXT("r.ReflectionMethod")),
	                       CVarInt(TEXT("r.Lumen.HardwareRayTracing")),
	                       CVarInt(TEXT("r.Shadow.Virtual.Enable")), CVarInt(TEXT("r.RayTracing")),
	                       CVarInt(TEXT("r.GenerateMeshDistanceFields")));
}

// ---------------------------------------------------------------------------
// world.s33status
// ---------------------------------------------------------------------------
void HandleS33Status(const TArray<FString>& Args, UWorld* World)
{
	UE_LOG(LogWorldS33, Display, TEXT("[S33] capabilities: %s"), *FactoryGI::GetAvailabilityLine());
	UE_LOG(LogWorldS33, Display,
	       TEXT("[S33] tier active=%s(%d) requested=%s(%d) fallback=%d reason='%s'"),
	       *FactoryGI::TierName(FactoryGI::GetActiveTier()), FactoryGI::GetActiveTier(),
	       *FactoryGI::TierName(FactoryGI::GetRequestedTier()), FactoryGI::GetRequestedTier(),
	       FactoryGI::IsFallbackActive() ? 1 : 0, *FactoryGI::GetFallbackReason());
	UE_LOG(LogWorldS33, Display, TEXT("[S33] cvars: %s"), *DescribeCVars());
	UE_LOG(LogWorldS33, Display, TEXT("[S33] settings=%s ini=%s"),
	       *FactorySettings::FullSummaryLine(), *S33SettingsIniPath());
	if (const AFactorySceneLighting* Lighting = FindS33Lighting(World))
	{
		UE_LOG(LogWorldS33, Display, TEXT("[S33] lighting: %s"), *Lighting->DescribeLighting());
	}
}

// ---------------------------------------------------------------------------
// world.s33test
// ---------------------------------------------------------------------------
struct FS33TestState
{
	TWeakObjectPtr<UWorld> World;
	int32 Pass = 0;
	int32 Fail = 0;
	FString FailList;
	bool bAutoQuit = true;
	bool bDone = false;
	double RunAtSeconds = 0.0;
};

TSharedPtr<FS33TestState> GS33TestState;
FTSTicker::FDelegateHandle GS33TestTicker;

void RunS33Test(FS33TestState& State, UWorld* World)
{
	AFactoryPlayerController* PC = FindS33PC(World);
	UFactoryHUDWidget* HUD = PC != nullptr ? PC->GetHudWidget() : nullptr;
	AFactorySceneLighting* Lighting = FindS33Lighting(World);

	// ---- (a) DefaultEngine.ini 的 UE 5.8 键值 ----
	const FString IniPath = FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("DefaultEngine.ini"));
	FString IniText;
	const bool bIniRead = FFileHelper::LoadFileToString(IniText, *IniPath);
	auto HasKey = [&IniText](const TCHAR* Key) { return IniText.Contains(Key); };
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_read"), bIniRead,
	      FString::Printf(TEXT("read %s len=%d"), *IniPath, IniText.Len()));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_gi_lumen"), HasKey(TEXT("r.DynamicGlobalIlluminationMethod=1")),
	      TEXT("r.DynamicGlobalIlluminationMethod=1 (Lumen)"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_reflection_lumen"), HasKey(TEXT("r.ReflectionMethod=1")),
	      TEXT("r.ReflectionMethod=1 (Lumen)"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_lumen_hwrt"), HasKey(TEXT("r.Lumen.HardwareRayTracing=1")),
	      TEXT("r.Lumen.HardwareRayTracing=1"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_vsm"), HasKey(TEXT("r.Shadow.Virtual.Enable=1")),
	      TEXT("r.Shadow.Virtual.Enable=1"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_rt_project_setting"), HasKey(TEXT("r.RayTracing=True")),
	      TEXT("r.RayTracing=True (ReadOnly project setting; UE 5.8 has no r.RayTracing.Enable)"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_no_invalid_rt_enable"),
	      !HasKey(TEXT("r.RayTracing.Enable=")), TEXT("no bogus r.RayTracing.Enable key"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_rt_on_demand"),
	      HasKey(TEXT("r.RayTracing.EnableOnDemand=1")), TEXT("r.RayTracing.EnableOnDemand=1 (runtime toggle)"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_vsm_project"),
	      HasKey(TEXT("r.Shadow.Virtual.ProjectEnabled=1")), TEXT("r.Shadow.Virtual.ProjectEnabled=1"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_skin_cache"), HasKey(TEXT("r.SkinCache.CompileShaders=True")),
	      TEXT("r.SkinCache.CompileShaders=True (required by RT init)"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_distance_fields"),
	      HasKey(TEXT("r.GenerateMeshDistanceFields=True")), TEXT("r.GenerateMeshDistanceFields=True"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_dx12"), HasKey(TEXT("DefaultGraphicsRHI=DefaultGraphicsRHI_DX12")),
	      TEXT("DefaultGraphicsRHI=DefaultGraphicsRHI_DX12"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_sm6"),
	      HasKey(TEXT("+D3D12TargetedShaderFormats=PCD3D_SM6")), TEXT("+D3D12TargetedShaderFormats=PCD3D_SM6"));
	Check(State.Pass, State.Fail, State.FailList, TEXT("ini_rt_mode_full"), HasKey(TEXT("RayTracingMode=Full")),
	      TEXT("RayTracingMode=Full"));

	// ---- (b) 本机能力 ----
	const FString Capabilities = FactoryGI::GetAvailabilityLine();
	const bool bD3D12 = Capabilities.Contains(TEXT("rhi=D3D12"));
	const bool bSM6 = Capabilities.Contains(TEXT("feature=SM6"));
	const bool bProjectRT = CVarInt(TEXT("r.RayTracing")) == 1;
	const bool bHWRT = FactoryGI::IsHardwareRayTracingAvailable();
	Check(State.Pass, State.Fail, State.FailList, TEXT("cap_d3d12_sm6"), bD3D12 && bSM6, Capabilities);
	Check(State.Pass, State.Fail, State.FailList, TEXT("cap_project_rt"), bProjectRT,
	      FString::Printf(TEXT("r.RayTracing=%d"), CVarInt(TEXT("r.RayTracing"))));
	Check(State.Pass, State.Fail, State.FailList, TEXT("cap_hwrt"),
	      bHWRT || !bD3D12 || !bSM6 || !bProjectRT,
	      FString::Printf(TEXT("hwrt=%d blocker='%s'"), bHWRT ? 1 : 0,
	                      *FactoryGI::GetHardwareRayTracingBlocker()));
	UE_LOG(LogWorldS33, Display, TEXT("[S33][TEST] NOTE hwrt_available=%d (%s)"),
	       bHWRT ? 1 : 0, bHWRT ? TEXT("RTX/DXR path is the active default") : TEXT("software Lumen fallback path"));

	// ---- (c) 三档 cvar + 回退语义 ----
	for (int32 Requested = 0; Requested < FactoryGI::TierCount; ++Requested)
	{
		FString Detail;
		const int32 Active = FactoryGI::ApplyTier(Requested, World, /*bNotify=*/false, &Detail);
		const int32 Expected = ExpectedActiveTier(Requested);
		Check(State.Pass, State.Fail, State.FailList,
		      *FString::Printf(TEXT("tier_%d_active"), Requested), Active == Expected,
		      FString::Printf(TEXT("requested=%d active=%d expected=%d %s"), Requested, Active, Expected, *Detail));
		Check(State.Pass, State.Fail, State.FailList,
		      *FString::Printf(TEXT("tier_%d_cvars"), Requested), CVarsMatchTier(Active),
		      DescribeCVars());
	}
	// RTGI 不可用时必须回退且记录原因；可用时申请即生效。
	if (bHWRT)
	{
		FactoryGI::ApplyTier(FactoryGI::RTGI, World, false);
		Check(State.Pass, State.Fail, State.FailList, TEXT("fallback_not_needed"),
		      FactoryGI::GetActiveTier() == FactoryGI::RTGI && !FactoryGI::IsFallbackActive(),
		      FString::Printf(TEXT("active=%d fallback=%d"), FactoryGI::GetActiveTier(),
		                      FactoryGI::IsFallbackActive() ? 1 : 0));
		UE_LOG(LogWorldS33, Display,
		       TEXT("[S33][TEST] NOTE fallback_ui path not exercised on this machine (HWRT available); "
		            "reason '')"));
	}
	else
	{
		FactoryGI::ApplyTier(FactoryGI::RTGI, World, /*bNotify=*/true);
		const bool bFallback = FactoryGI::IsFallbackActive() &&
		                       FactoryGI::GetActiveTier() == FactoryGI::Lumen &&
		                       !FactoryGI::GetFallbackReason().IsEmpty();
		Check(State.Pass, State.Fail, State.FailList, TEXT("fallback_to_lumen"), bFallback,
		      FString::Printf(TEXT("active=%d reason='%s'"), FactoryGI::GetActiveTier(),
		                      *FactoryGI::GetFallbackReason()));
		const bool bToast = HUD != nullptr &&
		                    (HUD->GetToastLine().Contains(TEXT("光照")) ||
		                     HUD->GetToastLine().Contains(TEXT("回退")));
		Check(State.Pass, State.Fail, State.FailList, TEXT("fallback_hud_toast"), bToast,
		      FString::Printf(TEXT("toast='%s'"), HUD != nullptr ? *HUD->GetToastLine() : TEXT("<no HUD>")));
	}

	// ---- (d) 设置页「光照」循环按钮 + 预览/落盘/读回 ----
	const FFactorySettingsData SavedData = FactorySettings::Get();
	const int32 SavedMode = SavedData.GIMode;
	const int32 IniBefore = ReadIniInt(TEXT("GIMode"), -1);
	if (PC != nullptr)
	{
		PC->CloseMenu();
		PC->OpenPauseMenu();
		UFactoryMenuWidget* Menu = PC->GetMenuWidget();
		if (Menu != nullptr)
		{
			Menu->ClickButton(TEXT("pause.settings"));
			Menu->ShowSettingsCategory(EFactorySettingsCategory::Video);
			const FString Label0 = Menu->GetButtonLabel(TEXT("set.video.gi"));
			Check(State.Pass, State.Fail, State.FailList, TEXT("menu_gi_row"), !Label0.IsEmpty(),
			      FString::Printf(TEXT("label='%s' category=%s"), *Label0, *Menu->GetSettingsCategoryName()));

			// 循环到 Lumen（预览，不落盘）。
			for (int32 Guard = 0; Guard < 4 && !Menu->GetButtonLabel(TEXT("set.video.gi")).Contains(TEXT("Lumen"));
			     ++Guard)
			{
				Menu->ClickButton(TEXT("set.video.gi"));
			}
			const bool bLumenPreview = FactorySettings::Get().GIMode == FactoryGI::Lumen &&
			                           FactoryGI::GetActiveTier() == ExpectedActiveTier(FactoryGI::Lumen) &&
			                           CVarsMatchTier(FactoryGI::GetActiveTier());
			Check(State.Pass, State.Fail, State.FailList, TEXT("menu_gi_preview"), bLumenPreview,
			      FString::Printf(TEXT("edit=%d active=%d cvars[%s] label='%s'"), FactorySettings::Get().GIMode,
			                      FactoryGI::GetActiveTier(), *DescribeCVars(),
			                      *Menu->GetButtonLabel(TEXT("set.video.gi"))));
			const bool bNotSavedYet = ReadIniInt(TEXT("GIMode"), -1) == IniBefore;
			Check(State.Pass, State.Fail, State.FailList, TEXT("menu_gi_preview_not_saved"), bNotSavedYet,
			      FString::Printf(TEXT("ini GIMode=%d (before=%d)"), ReadIniInt(TEXT("GIMode"), -1), IniBefore));

			// 完成 = 保存并返回（与 Esc 同一路径）。
			Menu->ConfirmSettingsAndBack();
			const bool bCommitted = ReadIniInt(TEXT("GIMode"), -1) == FactorySettings::Get().GIMode &&
			                        FactorySettings::Get().GIMode == FactoryGI::Lumen;
			Check(State.Pass, State.Fail, State.FailList, TEXT("menu_gi_commit"), bCommitted,
			      FString::Printf(TEXT("ini GIMode=%d edit=%d"), ReadIniInt(TEXT("GIMode"), -1),
			                      FactorySettings::Get().GIMode));

			// 重开设置：从磁盘读回，按钮显示已保存的 Lumen。
			PC->OpenPauseMenu();
			Menu = PC->GetMenuWidget();
			if (Menu != nullptr)
			{
				Menu->ClickButton(TEXT("pause.settings"));
				Menu->ShowSettingsCategory(EFactorySettingsCategory::Video);
				const bool bReopen = Menu->GetButtonLabel(TEXT("set.video.gi")).Contains(TEXT("Lumen")) &&
				                     FactorySettings::Get().GIMode == FactoryGI::Lumen;
				Check(State.Pass, State.Fail, State.FailList, TEXT("menu_gi_reopen"), bReopen,
				      FString::Printf(TEXT("mode=%d label='%s'"), FactorySettings::Get().GIMode,
				                      *Menu->GetButtonLabel(TEXT("set.video.gi"))));
			}
			// 恢复测试前的设置（避免污染玩家配置）。
			PC->CloseMenu();
			FactorySettings::Preview(SavedData, PC);
			FactorySettings::Commit(PC);
			FactoryGI::ApplyTier(SavedMode, World, false);
			Check(State.Pass, State.Fail, State.FailList, TEXT("menu_gi_restore"),
			      FactorySettings::Get().GIMode == SavedMode &&
			                  ReadIniInt(TEXT("GIMode"), -1) == SavedMode,
			      FString::Printf(TEXT("restored=%d ini=%d"), FactorySettings::Get().GIMode,
			                      ReadIniInt(TEXT("GIMode"), -1)));
		}
		else
		{
			Check(State.Pass, State.Fail, State.FailList, TEXT("menu_gi_row"), false, TEXT("no menu widget"));
		}
	}
	else
	{
		Check(State.Pass, State.Fail, State.FailList, TEXT("menu_gi_row"), false, TEXT("no player controller"));
	}

	// ---- (e) HUD toast（正常切档） ----
	if (PC != nullptr && HUD != nullptr)
	{
		// 先切到 Off 再切 Lumen，确保 bChanged=true（否则如果保存档位就是 Lumen 不会弹）。
		FactoryGI::ApplyTier(FactoryGI::Off, World, /*bNotify=*/false);
		FactoryGI::ApplyTier(FactoryGI::Lumen, World, /*bNotify=*/true);
		const bool bToast = HUD->GetToastLine().Contains(TEXT("光照"));
		Check(State.Pass, State.Fail, State.FailList, TEXT("hud_toast_tier"), bToast,
		      FString::Printf(TEXT("toast='%s'"), *HUD->GetToastLine()));
	}
	// 最终回到测试前的档位。
	FactoryGI::ApplyTier(SavedMode, World, false);

	UE_LOG(LogWorldS33, Display, TEXT("[S33][TEST] RESULT: %s (%d checks, pass=%d fail=%d) failed='%s'"),
	       State.Fail == 0 ? TEXT("PASS") : TEXT("FAIL"), State.Pass + State.Fail, State.Pass, State.Fail,
	       *State.FailList);
	State.bDone = true;
}

bool TickS33Test(float DeltaSeconds)
{
	FS33TestState* State = GS33TestState.Get();
	if (State == nullptr || State->bDone)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		return true;
	}
	if (FPlatformTime::Seconds() < State->RunAtSeconds)
	{
		return true;
	}
	if (FindS33PC(World) == nullptr || FindS33Lighting(World) == nullptr)
	{
		return true;
	}
	RunS33Test(*State, World);
	if (State->bAutoQuit)
	{
		GLog->Flush();
		FPlatformMisc::RequestExitWithStatus(true, State->Fail == 0 ? 0 : 1, TEXT("world.s33test"));
	}
	return false;
}

// ---------------------------------------------------------------------------
// world.s33shot
// ---------------------------------------------------------------------------
struct FS33ShotState
{
	TWeakObjectPtr<UWorld> World;
	int32 Step = 0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	int32 MinMachines = 0;
	int32 Shots = 0;
	int32 SavedMode = FactoryGI::RTGI;
};

TSharedPtr<FS33ShotState> GS33ShotState;
FTSTicker::FDelegateHandle GS33ShotTicker;

void RequestS33Shot(const TCHAR* Name, bool bShowUI)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S33"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, FString(Name) + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, bShowUI, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS33, Display, TEXT("[S33][SHOT] requested %s (ui=%d)"), *Path, bShowUI ? 1 : 0);
}

bool TickS33Shot(float DeltaSeconds)
{
	FS33ShotState* State = GS33ShotState.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		return true;
	}
	AFactoryPlayerController* PC = FindS33PC(World);
	AFactorySceneLighting* Lighting = FindS33Lighting(World);
	if (PC == nullptr || Lighting == nullptr)
	{
		return true;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}

	USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
	const int32 Machines = Sim != nullptr && Sim->IsRuntimeReady() ? Sim->GetMachineCount() : 0;

	switch (State->Step)
	{
	case 0:
	{
		if (State->MinMachines > 0 && Machines < State->MinMachines)
		{
			return true; // world.perf 还在建场景
		}
		State->SavedMode = FactorySettings::Get().GIMode;
		// 1000 机器的 L_Perf 网格约 168×218 格：0.22/0.045 + 65° FOV 是「机器近景、金属面
		// 互相反射」的低机位；三档都停在这个机位（A/B 只变 GI，不变构图）。
		Lighting->FrameCameraOnScene(/*DistanceScale=*/0.22f, /*HeightScale=*/0.045f,
		                             /*FovDegrees=*/65.0f);
		// RTGI：可用则真硬件光追；不可用 ApplyTier 会回退 Lumen 并记录原因。
		const int32 Active = FactoryGI::ApplyTier(FactoryGI::RTGI, World, /*bNotify=*/false);
		UE_LOG(LogWorldS33, Display,
		       TEXT("[S33][SHOT] scene ready machines=%d tier active=%s(%d) hwrt=%d %s"), Machines,
		       *FactoryGI::TierName(Active), Active, FactoryGI::IsHardwareRayTracingAvailable() ? 1 : 0,
		       *Lighting->DescribeLighting());
		State->Step = 1;
		State->NextStepSeconds = Now + 3.0; // Lumen scene/VSM 首帧构建 + shader 编译
		return true;
	}
	case 1:
		RequestS33Shot(TEXT("S33_01_rtgi_reflection"), /*bShowUI=*/false);
		++State->Shots;
		State->Step = 2;
		State->NextStepSeconds = Now + 1.2;
		return true;
	case 2:
		FactoryGI::ApplyTier(FactoryGI::Lumen, World, /*bNotify=*/false);
		State->Step = 3;
		State->NextStepSeconds = Now + 2.2;
		return true;
	case 3:
		RequestS33Shot(TEXT("S33_02_lumen_compare"), /*bShowUI=*/false);
		++State->Shots;
		State->Step = 4;
		State->NextStepSeconds = Now + 1.2;
		return true;
	case 4:
		FactoryGI::ApplyTier(FactoryGI::Off, World, /*bNotify=*/false);
		State->Step = 5;
		State->NextStepSeconds = Now + 1.8;
		return true;
	case 5:
		RequestS33Shot(TEXT("S33_03_off_compare"), /*bShowUI=*/false);
		++State->Shots;
		State->Step = 6;
		State->NextStepSeconds = Now + 1.2;
		return true;
	case 6:
	{
		// 设置页「光照」行：把档位循环到 RTGI，光标停在按钮上，截带 UI 的 1080p。
		FactoryGI::ApplyTier(FactoryGI::RTGI, World, /*bNotify=*/false);
		PC->CloseMenu();
		PC->OpenPauseMenu();
		UFactoryMenuWidget* Menu = PC->GetMenuWidget();
		if (Menu == nullptr)
		{
			State->Step = 8;
			State->NextStepSeconds = Now + 0.5;
			return true;
		}
		Menu->ClickButton(TEXT("pause.settings"));
		Menu->ShowSettingsCategory(EFactorySettingsCategory::Video);
		for (int32 Guard = 0; Guard < 4 && !Menu->GetButtonLabel(TEXT("set.video.gi")).Contains(TEXT("RTGI"));
		     ++Guard)
		{
			Menu->ClickButton(TEXT("set.video.gi"));
		}
		Menu->SetCursorMarkerPosition(Menu->GetButtonScreenCenter(TEXT("set.video.gi")));
		UE_LOG(LogWorldS33, Display,
		       TEXT("[S33][SHOT] settings page: label='%s' edit=%d active=%s(%d) dirty=%d"),
		       *Menu->GetButtonLabel(TEXT("set.video.gi")), FactorySettings::Get().GIMode,
		       *FactoryGI::TierName(FactoryGI::GetActiveTier()), FactoryGI::GetActiveTier(),
		       Menu->IsSettingsDirty() ? 1 : 0);
		State->Step = 7;
		State->NextStepSeconds = Now + 0.8;
		return true;
	}
	case 7:
		RequestS33Shot(TEXT("S33_04_settings_gi"), /*bShowUI=*/true);
		++State->Shots;
		State->Step = 8;
		State->NextStepSeconds = Now + 1.2;
		return true;
	case 8:
	{
		// 截图演示不写回玩家设置：丢弃预览、关菜单、回到进入前的档位。
		if (UFactoryMenuWidget* Menu = PC->GetMenuWidget())
		{
			Menu->DiscardSettingsChanges();
		}
		PC->CloseMenu();
		const int32 Restored = FactoryGI::ApplyTier(State->SavedMode, World, /*bNotify=*/false);
		UE_LOG(LogWorldS33, Display, TEXT("[S33][SHOT] done shots=%d restored tier=%s(%d) settings=%s"),
		       State->Shots, *FactoryGI::TierName(Restored), Restored,
		       *FactorySettings::FullSummaryLine());
		State->Step = 9;
		State->NextStepSeconds = Now + 0.8;
		return true;
	}
	default:
		if (State->bAutoQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.s33shot"));
		}
		return false;
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GS33StatusCommand(
    TEXT("world.s33status"),
    TEXT("S33: print GI/RH capabilities, active tier, cvars and persisted lighting setting."),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleS33Status));

static FAutoConsoleCommandWithWorldAndArgs GS33GICommand(
    TEXT("world.s33gi"),
    TEXT("S33: switch lighting tier 0=off(S30 HDRI direct light) / 1=Lumen / 2=RTGI(HWRT, "
         "auto-fallback). Usage: world.s33gi <0|1|2>"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const int32 Requested = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : FactoryGI::RTGI;
            FString Detail;
            const int32 Active = FactoryGI::ApplyTier(Requested, World, /*bNotify=*/true, &Detail);
            UE_LOG(LogWorldS33, Display, TEXT("[S33] world.s33gi active=%s(%d) %s"),
                   *FactoryGI::TierName(Active), Active, *Detail);
            UE_LOG(LogWorldS33, Display, TEXT("[S33] capabilities: %s"), *FactoryGI::GetAvailabilityLine());
        }));

static FAutoConsoleCommandWithWorldAndArgs GS33TestCommand(
    TEXT("world.s33test"),
    TEXT("S33: verify UE 5.8 RT/Lumen ini keys, HWRT capability, three tiers, settings row, "
         "persistence and HUD toast. Usage: world.s33test [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
            if (GS33TestState.IsValid())
            {
                return;
            }
            TSharedPtr<FS33TestState> State = MakeShared<FS33TestState>();
            State->World = World;
            State->bAutoQuit = bAutoQuit;
            State->RunAtSeconds = FPlatformTime::Seconds() + 3.0;
            GS33TestState = State;
            if (GS33TestTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS33TestTicker);
            }
            GS33TestTicker =
                FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS33Test), 0.1f);
            UE_LOG(LogWorldS33, Display, TEXT("[S33][TEST] armed autoQuit=%d at +3.0s"), bAutoQuit ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS33ShotCommand(
    TEXT("world.s33shot"),
    TEXT("S33: three same-camera GI tier screenshots (RTGI/Lumen/off) + settings page lighting "
         "row, 1920x1080 -> Saved/Screenshots/S33. Usage: world.s33shot [AutoQuit=1] [MinMachines=0]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
            const int32 MinMachines = Args.Num() > 1 ? FMath::Max(0, FCString::Atoi(*Args[1])) : 0;
            if (GS33ShotState.IsValid())
            {
                return;
            }
            TSharedPtr<FS33ShotState> State = MakeShared<FS33ShotState>();
            State->World = World;
            State->bAutoQuit = bAutoQuit;
            State->MinMachines = MinMachines;
            State->NextStepSeconds = FPlatformTime::Seconds() + 2.0;
            GS33ShotState = State;
            if (GS33ShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS33ShotTicker);
            }
            GS33ShotTicker =
                FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS33Shot), 0.1f);
            UE_LOG(LogWorldS33, Display, TEXT("[S33][SHOT] armed autoQuit=%d minMachines=%d"), bAutoQuit ? 1 : 0,
                   MinMachines);
        }));
