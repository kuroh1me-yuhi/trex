// world - S22 验收命令：Minecraft 式设置（一个选项页 / 行式列表 / 立即预览 / 完成=Esc 保存）。
//
//   world.s22test [AutoQuit=1] [ExpectRestart=0]
//       两遍验证保存语义：
//         第一遍：主菜单/暂停菜单两个入口 → 同一设置页；打开时记录 baseline/defaults；
//               改主音量 = 立即预览 + 标记未保存 + ini 不变；关闭再打开显示已保存值；
//               改主音量 37 + 画质循环到「低」→ Esc（= Done）→ ini 读回 37 / 0。
//         第二遍（新进程，ExpectRestart=1）：启动读回 37 / 0 → 「恢复默认」只重置当前分类
//               （ini 不变）→ 「完成」→ 默认值持久化 → 重新打开显示默认值。
//   world.s22shot [AutoQuit=1]
//       1920×1080 三张截图：视频页 / 音频页 / 控制页（含滑条/开关/循环按钮）。
//
// 所有设置改动都走 UFactoryMenuWidget 的控件/滑条 handler，与鼠标操作同一条路径。
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProperties.h"
#include "HAL/PlatformTime.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"

#include "Containers/Ticker.h"
#include "CoreGlobals.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "UnrealClient.h"

#include "FactoryMenuWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySettings.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS22, Log, All);

namespace
{
const TCHAR* S22SettingsSection = TEXT("/Script/FactoryGame.FactorySettings");
constexpr int32 S22TargetMaster = 37;
constexpr int32 S22TargetQuality = 0;

AFactoryPlayerController* FindS22PC(UWorld* World)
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

int32 ReadIniInt(const TCHAR* Key, int32 Fallback)
{
	int32 Value = Fallback;
	if (GConfig != nullptr && GConfig->GetInt(S22SettingsSection, Key, Value, GGameUserSettingsIni))
	{
		return Value;
	}
	return Fallback;
}

int32 ReadCVarInt(const TCHAR* Name, int32 Fallback)
{
	if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(Name))
	{
		return Variable->GetInt();
	}
	return Fallback;
}

FString S22SettingsIniPath()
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
	UE_LOG(LogWorldS22, Display, TEXT("[S22][TEST] CHECK %s=%s %s"), Name,
	       bOk ? TEXT("PASS") : TEXT("FAIL"), *Detail);
}

FVector2D SliderPoint(UFactoryMenuWidget* Menu, const TCHAR* SliderId, float Ratio)
{
	return Menu != nullptr ? Menu->GetSliderScreenPoint(SliderId, Ratio) : FVector2D::ZeroVector;
}

void S22RequestShot(const TCHAR* Name)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S22"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, FString(Name) + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS22, Display, TEXT("[S22][SHOT] requested %s"), *Path);
}

// ---------------------------------------------------------------------------
// world.s22test
// ---------------------------------------------------------------------------
struct FS22TestState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;

	int32 Step = 0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	bool bExpectRestart = false;
	bool bDone = false;

	int32 Pass = 0;
	int32 Fail = 0;
	FString FailList;

	int32 SavedMaster = 0;
	int32 SavedQuality = 0;
};

TSharedPtr<FS22TestState> GS22TestState;
FTSTicker::FDelegateHandle GS22TestTicker;

bool TickS22Test(float DeltaSeconds)
{
	FS22TestState* State = GS22TestState.Get();
	if (State == nullptr || State->bDone)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		return true;
	}
	if (State->PC.Get() == nullptr)
	{
		State->PC = FindS22PC(World);
	}
	AFactoryPlayerController* PC = State->PC.Get();
	if (PC == nullptr)
	{
		return true;
	}
	UFactoryMenuWidget* Menu = PC->GetMenuWidget();
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}

	switch (State->Step)
	{
	case 0:
	{
		const FFactorySettingsData& Startup = FactorySettings::Get();
		UE_LOG(LogWorldS22, Display,
		       TEXT("[S22][TEST] startup: master=%d quality=%d ini=%s | full=\"%s\""),
		       Startup.MasterVolume, Startup.Quality, *S22SettingsIniPath(), *FactorySettings::FullSummaryLine());
		if (State->bExpectRestart)
		{
			Check(State->Pass, State->Fail, State->FailList, TEXT("restart_readback"),
			      Startup.MasterVolume == S22TargetMaster && Startup.Quality == S22TargetQuality &&
			          ReadIniInt(TEXT("MasterVolume"), -1) == S22TargetMaster &&
			          ReadIniInt(TEXT("Quality"), -1) == S22TargetQuality,
			      FString::Printf(TEXT("loaded master=%d quality=%d | ini master=%d quality=%d "
			                           "(expect %d / %d)"),
			                      Startup.MasterVolume, Startup.Quality,
			                      ReadIniInt(TEXT("MasterVolume"), -1), ReadIniInt(TEXT("Quality"), -1),
			                      S22TargetMaster, S22TargetQuality));
		}

		// 入口 1：主菜单「设置」→ 同一个页面；Esc = Done 保存并回主菜单。
		PC->OpenMainMenu();
		Menu = PC->GetMenuWidget();
		if (Menu == nullptr)
		{
			return true;
		}
		const bool bMainSettings = Menu->ClickButton(TEXT("main.settings")) &&
		                           Menu->GetScreen() == EFactoryMenuScreen::Settings;
		const bool bVideoDefault = Menu->GetSettingsCategory() == EFactorySettingsCategory::Video;
		const bool bCleanOpen = !Menu->IsSettingsDirty();
		UE_LOG(LogWorldS22, Display,
		       TEXT("[S22][TEST] entry main.settings=%d category=%s dirty=%d baseline=\"%s\" defaults=\"%s\""),
		       bMainSettings ? 1 : 0, *Menu->GetSettingsCategoryName(), Menu->IsSettingsDirty() ? 1 : 0,
		       *Menu->GetSettingsBaselineSummary(), *Menu->GetSettingsDefaultsSummary());
		PC->SimulateEscape(); // Esc = Done
		const bool bMainReturn = Menu->GetScreen() == EFactoryMenuScreen::Main && !Menu->IsSettingsDirty();
		Check(State->Pass, State->Fail, State->FailList, TEXT("entry_main_and_esc_done"),
		      bMainSettings && bVideoDefault && bCleanOpen && bMainReturn,
		      FString::Printf(TEXT("main.settings=%d videoDefault=%d clean=%d escBackToMain=%d"),
		                      bMainSettings ? 1 : 0, bVideoDefault ? 1 : 0, bCleanOpen ? 1 : 0,
		                      bMainReturn ? 1 : 0));

		// 入口 2：暂停菜单「设置」→ 同一个页面；Esc = Done 回暂停菜单。
		PC->OpenPauseMenu();
		Menu = PC->GetMenuWidget();
		const bool bPauseSettings = Menu != nullptr && Menu->ClickButton(TEXT("pause.settings")) &&
		                            Menu->GetScreen() == EFactoryMenuScreen::Settings;
		PC->SimulateEscape();
		const bool bPauseReturn = Menu != nullptr && Menu->GetScreen() == EFactoryMenuScreen::Pause;
		Check(State->Pass, State->Fail, State->FailList, TEXT("entry_pause_and_esc_done"),
		      bPauseSettings && bPauseReturn,
		      FString::Printf(TEXT("pause.settings=%d escBackToPause=%d"), bPauseSettings ? 1 : 0,
		                      bPauseReturn ? 1 : 0));

		State->SavedMaster = ReadIniInt(TEXT("MasterVolume"), Startup.MasterVolume);
		State->SavedQuality = ReadIniInt(TEXT("Quality"), Startup.Quality);
		State->Step = 1;
		State->NextStepSeconds = Now + 0.4;
		return true;
	}

	case 1:
	{
		// 打开设置（记录 baseline）→ 改主音量到 65：立即预览 + dirty，但 ini 不变。
		Menu = PC->GetMenuWidget();
		const bool bOpened = Menu != nullptr && Menu->ClickButton(TEXT("pause.settings")) &&
		                     Menu->GetScreen() == EFactoryMenuScreen::Settings;
		const int32 ShownMaster = Menu != nullptr
		                              ? FMath::RoundToInt(Menu->GetSliderValue(TEXT("set.audio.master")))
		                              : -1;
		const bool bShowsSaved = ShownMaster == State->SavedMaster;
		const bool bChanged = Menu != nullptr && Menu->SetSliderValue(TEXT("set.audio.master"), 65.0f);
		const int32 PreviewMaster = FactorySettings::Get().MasterVolume;
		const int32 IniMasterNow = ReadIniInt(TEXT("MasterVolume"), -1);
		const bool bDirty = Menu != nullptr && Menu->IsSettingsDirty();
		const bool bStatusUnsaved =
		    Menu != nullptr && Menu->GetSettingsStatusLine().Contains(TEXT("未保存"));
		Check(State->Pass, State->Fail, State->FailList, TEXT("open_records_baseline"),
		      bOpened && bShowsSaved && bChanged && PreviewMaster == 65 && bDirty,
		      FString::Printf(TEXT("open=%d shown=%d saved=%d preview=%d dirty=%d status=\"%s\""),
		                      bOpened ? 1 : 0, ShownMaster, State->SavedMaster, PreviewMaster,
		                      bDirty ? 1 : 0, Menu != nullptr ? *Menu->GetSettingsStatusLine() : TEXT("")));
		Check(State->Pass, State->Fail, State->FailList, TEXT("preview_not_saved"),
		      IniMasterNow == State->SavedMaster && bStatusUnsaved,
		      FString::Printf(TEXT("ini master=%d (saved %d) preview=65 status=\"%s\""), IniMasterNow,
		                      State->SavedMaster,
		                      Menu != nullptr ? *Menu->GetSettingsStatusLine() : TEXT("")));

		// 绕过「完成」直接关菜单，再打开：应显示已保存值，而不是 65。
		PC->CloseMenu();
		PC->OpenSettingsMenu();
		Menu = PC->GetMenuWidget();
		const int32 ReopenedMaster =
		    Menu != nullptr ? FMath::RoundToInt(Menu->GetSliderValue(TEXT("set.audio.master"))) : -1;
		Check(State->Pass, State->Fail, State->FailList, TEXT("reopen_shows_saved"),
		      Menu != nullptr && ReopenedMaster == State->SavedMaster &&
		          !Menu->IsSettingsDirty() && FactorySettings::Get().MasterVolume == State->SavedMaster,
		      FString::Printf(TEXT("reopened=%d saved=%d dirty=%d runtime=%d"), ReopenedMaster,
		                      State->SavedMaster, Menu != nullptr && Menu->IsSettingsDirty() ? 1 : 0,
		                      FactorySettings::Get().MasterVolume));

		State->Step = State->bExpectRestart ? 2 : 3;
		State->NextStepSeconds = Now + 0.4;
		return true;
	}

	case 2:
	{
		// 第二遍：恢复默认（只重置当前分类、不保存）→ 完成 → 默认值持久化。
		Menu = PC->GetMenuWidget();
		if (Menu == nullptr)
		{
			return true;
		}
		const FFactorySettingsData Defaults = FactorySettings::Defaults();
		Menu->ShowSettingsCategory(EFactorySettingsCategory::Video);
		for (int32 Guard = 0; Guard < 3 && FactorySettings::Get().Quality != 1; ++Guard)
		{
			Menu->ClickButton(TEXT("set.video.quality"));
		}
		Menu->ClickButton(TEXT("set.restore")); // 视频分类 → 默认画质高/亮度50/VSync关
		const bool bVideoDefaultPreview = FactorySettings::Get().Quality == Defaults.Quality &&
		                                  FactorySettings::Get().Brightness == Defaults.Brightness &&
		                                  FactorySettings::Get().VSync == Defaults.VSync;
		const int32 IniQualityDuringPreview = ReadIniInt(TEXT("Quality"), -1);
		Check(State->Pass, State->Fail, State->FailList, TEXT("restore_video_preview_not_saved"),
		      bVideoDefaultPreview && IniQualityDuringPreview == S22TargetQuality &&
		          Menu->IsSettingsDirty(),
		      FString::Printf(TEXT("quality=%d brightness=%d vsync=%d | ini quality=%d (target %d) dirty=%d"),
		                      FactorySettings::Get().Quality, FactorySettings::Get().Brightness,
		                      FactorySettings::Get().VSync, IniQualityDuringPreview,
		                      S22TargetQuality, Menu->IsSettingsDirty() ? 1 : 0));

		Menu->ShowSettingsCategory(EFactorySettingsCategory::Audio);
		Menu->SetSliderValue(TEXT("set.audio.master"), 55.0f);
		Menu->ClickButton(TEXT("set.restore")); // 音频分类 → 默认主音量 80
		const bool bAudioDefaultPreview = FactorySettings::Get().MasterVolume == Defaults.MasterVolume;
		const int32 IniMasterDuringPreview = ReadIniInt(TEXT("MasterVolume"), -1);
		Check(State->Pass, State->Fail, State->FailList, TEXT("restore_audio_preview_not_saved"),
		      bAudioDefaultPreview && IniMasterDuringPreview == S22TargetMaster,
		      FString::Printf(TEXT("master=%d (default %d) | ini master=%d (target %d)"),
		                      FactorySettings::Get().MasterVolume, Defaults.MasterVolume,
		                      IniMasterDuringPreview, S22TargetMaster));

		// 完成 = 保存并返回。
		Menu->ClickButton(TEXT("set.done"));
		const bool bDoneSaved = FactorySettings::Get().MasterVolume == Defaults.MasterVolume &&
		                        FactorySettings::Get().Quality == Defaults.Quality &&
		                        ReadIniInt(TEXT("MasterVolume"), -1) == Defaults.MasterVolume &&
		                        ReadIniInt(TEXT("Quality"), -1) == Defaults.Quality;
		const FFactorySettingsData Disk = FactorySettings::ReloadFromDisk();
		const bool bDiskDefaults = Disk.MasterVolume == Defaults.MasterVolume &&
		                           Disk.Quality == Defaults.Quality &&
		                           Disk.Brightness == Defaults.Brightness &&
		                           Disk.VSync == Defaults.VSync;
		Check(State->Pass, State->Fail, State->FailList, TEXT("restore_done_persists_defaults"),
		      bDoneSaved && bDiskDefaults && Menu->GetScreen() != EFactoryMenuScreen::Settings,
		      FString::Printf(TEXT("master=%d quality=%d | ini master=%d quality=%d | disk=\"%s\" screen=%s"),
		                      FactorySettings::Get().MasterVolume, FactorySettings::Get().Quality,
		                      ReadIniInt(TEXT("MasterVolume"), -1), ReadIniInt(TEXT("Quality"), -1),
		                      *FactorySettings::FormatFullLine(Disk), *Menu->GetScreenName()));

		// 重新打开：显示默认值（已保存），dirty=0。
		PC->OpenSettingsMenu();
		Menu = PC->GetMenuWidget();
		const int32 ReopenedMaster =
		    Menu != nullptr ? FMath::RoundToInt(Menu->GetSliderValue(TEXT("set.audio.master"))) : -1;
		const FString QualityLabel =
		    Menu != nullptr ? Menu->GetButtonLabel(TEXT("set.video.quality")) : FString();
		Check(State->Pass, State->Fail, State->FailList, TEXT("reopen_after_defaults"),
		      Menu != nullptr && ReopenedMaster == Defaults.MasterVolume &&
		          QualityLabel.Contains(TEXT("高")) && !Menu->IsSettingsDirty(),
		      FString::Printf(TEXT("master=%d (default %d) qualityLabel=\"%s\" dirty=%d"),
		                      ReopenedMaster, Defaults.MasterVolume, *QualityLabel,
		                      Menu != nullptr && Menu->IsSettingsDirty() ? 1 : 0));
		if (Menu != nullptr)
		{
			Menu->ClickButton(TEXT("set.done"));
		}
		State->Step = 4;
		State->NextStepSeconds = Now + 0.4;
		return true;
	}

	case 3:
	{
		// 第一遍：改主音量 37 + 画质循环到低（立即预览 CVar）→ Esc 保存。
		Menu = PC->GetMenuWidget();
		if (Menu == nullptr)
		{
			return true;
		}
		Menu->ShowSettingsCategory(EFactorySettingsCategory::Video);
		const bool bVolume = Menu->SetSliderValue(TEXT("set.audio.master"), S22TargetMaster);
		for (int32 Guard = 0; Guard < 3 && FactorySettings::Get().Quality != S22TargetQuality; ++Guard)
		{
			Menu->ClickButton(TEXT("set.video.quality"));
		}
		const bool bQuality = FactorySettings::Get().Quality == S22TargetQuality;
		const int32 ScreenPercentage = ReadCVarInt(TEXT("r.ScreenPercentage"), -1);
		const bool bPreviewCvar = ScreenPercentage == 60; // 低 = 60%
		const int32 IniMasterBeforeEsc = ReadIniInt(TEXT("MasterVolume"), -1);
		const int32 IniQualityBeforeEsc = ReadIniInt(TEXT("Quality"), -1);
		Check(State->Pass, State->Fail, State->FailList, TEXT("preview_runtime_applied"),
		      bVolume && bQuality && bPreviewCvar && Menu->IsSettingsDirty(),
		      FString::Printf(TEXT("master=%d quality=%d r.ScreenPercentage=%d dirty=%d"),
		                      FactorySettings::Get().MasterVolume, FactorySettings::Get().Quality,
		                      ScreenPercentage, Menu->IsSettingsDirty() ? 1 : 0));
		Check(State->Pass, State->Fail, State->FailList, TEXT("preview_ini_unchanged"),
		      IniMasterBeforeEsc != S22TargetMaster || IniQualityBeforeEsc != S22TargetQuality,
		      FString::Printf(TEXT("ini master=%d quality=%d (target %d/%d)"), IniMasterBeforeEsc,
		                      IniQualityBeforeEsc, S22TargetMaster, S22TargetQuality));

		// Esc = Done：保存并返回（不是取消）。
		PC->SimulateEscape();
		Menu = PC->GetMenuWidget();
		const bool bLeftSettings = Menu != nullptr && Menu->GetScreen() != EFactoryMenuScreen::Settings;
		const bool bSaved = FactorySettings::Get().MasterVolume == S22TargetMaster &&
		                    FactorySettings::Get().Quality == S22TargetQuality &&
		                    ReadIniInt(TEXT("MasterVolume"), -1) == S22TargetMaster &&
		                    ReadIniInt(TEXT("Quality"), -1) == S22TargetQuality;
		Check(State->Pass, State->Fail, State->FailList, TEXT("esc_equals_done_saves"),
		      bLeftSettings && bSaved,
		      FString::Printf(TEXT("screen=%s ini master=%d quality=%d (expect %d/%d)"),
		                      Menu != nullptr ? *Menu->GetScreenName() : TEXT("none"),
		                      ReadIniInt(TEXT("MasterVolume"), -1), ReadIniInt(TEXT("Quality"), -1),
		                      S22TargetMaster, S22TargetQuality));
		State->Step = 4;
		State->NextStepSeconds = Now + 0.4;
		return true;
	}

	default:
	{
		UE_LOG(LogWorldS22, Display,
		       TEXT("[S22][TEST] RESULT: checks=%d pass=%d fail=%d failures=\"%s\" "
		            "(restart=%d master=%d quality=%d ini=%s)"),
		       State->Pass + State->Fail, State->Pass, State->Fail, *State->FailList,
		       State->bExpectRestart ? 1 : 0, FactorySettings::Get().MasterVolume,
		       FactorySettings::Get().Quality, *S22SettingsIniPath());
		State->bDone = true;
		if (State->bAutoQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExit(false, TEXT("world.s22test"));
		}
		return false;
	}
	}
}

// ---------------------------------------------------------------------------
// world.s22shot：视频 / 音频 / 控制三张 1080p
// ---------------------------------------------------------------------------
struct FS22ShotState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	int32 Step = 0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	int32 ShotCount = 0;
};

TSharedPtr<FS22ShotState> GS22ShotState;
FTSTicker::FDelegateHandle GS22ShotTicker;

bool TickS22Shot(float DeltaSeconds)
{
	FS22ShotState* State = GS22ShotState.Get();
	if (State == nullptr)
	{
		return false;
	}
	UWorld* World = State->World.Get();
	if (World == nullptr)
	{
		return true;
	}
	if (State->PC.Get() == nullptr)
	{
		State->PC = FindS22PC(World);
	}
	AFactoryPlayerController* PC = State->PC.Get();
	if (PC == nullptr)
	{
		return true;
	}
	UFactoryMenuWidget* Menu = PC->GetMenuWidget();
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}

	switch (State->Step)
	{
	case 0:
	{
		PC->OpenPauseMenu();
		Menu = PC->GetMenuWidget();
		if (Menu == nullptr)
		{
			return true;
		}
		Menu->ClickButton(TEXT("pause.settings"));
		Menu->ShowSettingsCategory(EFactorySettingsCategory::Video);
		Menu->SetSliderValue(TEXT("set.video.brightness"), 70.0f);
		for (int32 Guard = 0; Guard < 3 && !Menu->GetButtonLabel(TEXT("set.video.quality")).Contains(TEXT("高"));
		     ++Guard)
		{
			Menu->ClickButton(TEXT("set.video.quality"));
		}
		for (int32 Guard = 0; Guard < 2 && !Menu->GetButtonLabel(TEXT("set.video.vsync")).Contains(TEXT("开"));
		     ++Guard)
		{
			Menu->ClickButton(TEXT("set.video.vsync"));
		}
		Menu->SetCursorMarkerPosition(SliderPoint(Menu, TEXT("set.video.brightness"), 0.7f));
		UE_LOG(LogWorldS22, Display,
		       TEXT("[S22][SHOT] video page: category=%s brightness=%s quality=\"%s\" vsync=\"%s\" dirty=%d"),
		       *Menu->GetSettingsCategoryName(),
		       *Menu->GetSliderValueLabel(TEXT("set.video.brightness")),
		       *Menu->GetButtonLabel(TEXT("set.video.quality")),
		       *Menu->GetButtonLabel(TEXT("set.video.vsync")), Menu->IsSettingsDirty() ? 1 : 0);
		State->Step = 1;
		State->NextStepSeconds = Now + 0.5;
		return true;
	}
	case 1:
		S22RequestShot(TEXT("S22_video"));
		++State->ShotCount;
		State->Step = 2;
		State->NextStepSeconds = Now + 0.7;
		return true;
	case 2:
		Menu = PC->GetMenuWidget();
		if (Menu == nullptr)
		{
			return true;
		}
		Menu->ShowSettingsCategory(EFactorySettingsCategory::Audio);
		Menu->SetSliderValue(TEXT("set.audio.master"), 80.0f);
		Menu->SetSliderValue(TEXT("set.audio.ambient"), 70.0f);
		Menu->SetSliderValue(TEXT("set.audio.machine"), 65.0f);
		Menu->SetSliderValue(TEXT("set.audio.ui"), 90.0f);
		Menu->SetCursorMarkerPosition(SliderPoint(Menu, TEXT("set.audio.master"), 0.8f));
		UE_LOG(LogWorldS22, Display,
		       TEXT("[S22][SHOT] audio page: master=%s ambient=%s machine=%s ui=%s"),
		       *Menu->GetSliderValueLabel(TEXT("set.audio.master")),
		       *Menu->GetSliderValueLabel(TEXT("set.audio.ambient")),
		       *Menu->GetSliderValueLabel(TEXT("set.audio.machine")),
		       *Menu->GetSliderValueLabel(TEXT("set.audio.ui")));
		State->Step = 3;
		State->NextStepSeconds = Now + 0.5;
		return true;
	case 3:
		S22RequestShot(TEXT("S22_audio"));
		++State->ShotCount;
		State->Step = 4;
		State->NextStepSeconds = Now + 0.7;
		return true;
	case 4:
		Menu = PC->GetMenuWidget();
		if (Menu == nullptr)
		{
			return true;
		}
		Menu->ShowSettingsCategory(EFactorySettingsCategory::Controls);
		Menu->SetSliderValue(TEXT("set.ctrl.speed"), 2.0f);
		Menu->SetSliderValue(TEXT("set.ctrl.smooth"), 6.0f);
		for (int32 Guard = 0; Guard < 2 && !Menu->GetButtonLabel(TEXT("set.ctrl.inverty")).Contains(TEXT("开"));
		     ++Guard)
		{
			Menu->ClickButton(TEXT("set.ctrl.inverty"));
		}
		Menu->SetCursorMarkerPosition(SliderPoint(Menu, TEXT("set.ctrl.speed"), 0.64f));
		UE_LOG(LogWorldS22, Display,
		       TEXT("[S22][SHOT] controls page: speed=%s smoothing=%s invertY=\"%s\" keys=\"%s\""),
		       *Menu->GetSliderValueLabel(TEXT("set.ctrl.speed")),
		       *Menu->GetSliderValueLabel(TEXT("set.ctrl.smooth")),
		       *Menu->GetButtonLabel(TEXT("set.ctrl.inverty")), *Menu->GetKeyListSummary());
		State->Step = 5;
		State->NextStepSeconds = Now + 0.5;
		return true;
	case 5:
		S22RequestShot(TEXT("S22_controls"));
		++State->ShotCount;
		State->Step = 6;
		State->NextStepSeconds = Now + 0.7;
		return true;
	case 6:
	{
		// 截图演示值不写回玩家设置：恢复 factory defaults 并落盘，再关菜单退出。
		FactorySettings::Preview(FactorySettings::Defaults(), PC);
		FactorySettings::Commit(PC);
		PC->CloseMenu();
		UE_LOG(LogWorldS22, Display,
		       TEXT("[S22][SHOT] done shots=%d restored defaults=\"%s\" ini=%s"), State->ShotCount,
		       *FactorySettings::FullSummaryLine(), *S22SettingsIniPath());
		State->Step = 7;
		State->NextStepSeconds = Now + 0.4;
		return true;
	}
	default:
		if (State->bAutoQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExit(false, TEXT("world.s22shot"));
		}
		return false;
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GS22TestCommand(
    TEXT("world.s22test"),
    TEXT("S22: verify Minecraft-style settings (preview -> Esc/Done saves -> restart readback -> "
         "restore defaults -> reopen shows saved). Usage: world.s22test [AutoQuit=1] [ExpectRestart=0]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
            const bool bExpectRestart = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : false;
            if (GS22TestState.IsValid())
            {
                return;
            }
            TSharedPtr<FS22TestState> State = MakeShared<FS22TestState>();
            State->World = World;
            State->NextStepSeconds = FPlatformTime::Seconds() + 2.0;
            State->bAutoQuit = bAutoQuit;
            State->bExpectRestart = bExpectRestart;
            GS22TestState = State;
            if (GS22TestTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS22TestTicker);
            }
            GS22TestTicker =
                FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS22Test), 0.05f);
            UE_LOG(LogWorldS22, Display, TEXT("[S22][TEST] armed autoQuit=%d expectRestart=%d"),
                   bAutoQuit ? 1 : 0, bExpectRestart ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS22ShotCommand(
    TEXT("world.s22shot"),
    TEXT("S22: screenshot the Minecraft-style options pages (video/audio/controls). "
         "Usage: world.s22shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
            if (GS22ShotState.IsValid())
            {
                return;
            }
            TSharedPtr<FS22ShotState> State = MakeShared<FS22ShotState>();
            State->World = World;
            State->bAutoQuit = bAutoQuit;
            State->NextStepSeconds = FPlatformTime::Seconds() + 1.5;
            GS22ShotState = State;
            if (GS22ShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS22ShotTicker);
            }
            GS22ShotTicker =
                FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS22Shot), 0.05f);
            UE_LOG(LogWorldS22, Display, TEXT("[S22][SHOT] armed autoQuit=%d"), bAutoQuit ? 1 : 0);
        }));
