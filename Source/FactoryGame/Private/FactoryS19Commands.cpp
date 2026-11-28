// world - S19 验收命令：视角灵敏度（速度滑条）/ 视角平滑 / 帧率一致性 / 持久化。
//
//   world.s19test [AutoQuit=1] [ExpectRestart=0]
//       真注入 MouseX（不是直接调函数），逐项验证：
//         1) 启动读回的设置（速度/平滑）在 0.2–3.0 / 0–10 范围内；
//         2) 引擎鼠标轴灵敏度已复位成 0.07°/count（S18 把它写成绝对值 1.0 = 14×，是"不滑"根因）；
//         3) 设置页滑条：按屏幕坐标真实按下 → 拖动即变 → 控制器立刻换值；
//         4) 同一鼠标输入下 1.0× / 2.0× / 0.5× 的旋转量成比例（2 倍 / 一半）；
//         5) 平滑 0 = 立刻应用完，平滑 8 = 多帧收敛，但总旋转量不变；
//         6) 30 / 60 / 120 fps 同一输入的总旋转量一致（按 dt 平滑，不是每帧固定步进）；
//         7) 写 1.7× / 7 级 → 落盘 → ReloadFromDisk 读回；ExpectRestart=1 校验重启读回并恢复默认。
//   world.s19shot [AutoQuit=1]
//       设置页截图（两个滑条 + 当前值）：Saved/Screenshots/S19/S19_01_settings_look_sliders.png
//   world.s19stats
//       打印当前视角速度/平滑/时间常数/引擎轴灵敏度/残余角度。
//
// 只驱动/读状态，不改 Core/Sim 判定、不改存档格式、不改地形。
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
#include "GameFramework/GameUserSettings.h"
#include "GameFramework/PlayerInput.h"
#include "InputKeyEventArgs.h"
#include "UnrealClient.h"

#include "FactoryMenuWidget.h"
#include "FactoryPlayerController.h"
#include "FactorySettings.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldS19, Log, All);

namespace
{
const TCHAR* S19SettingsSection = TEXT("/Script/FactoryGame.FactorySettings");

void S19InjectAxis(APlayerController* PC, const FKey& Key, float Delta)
{
	if (PC == nullptr)
	{
		return;
	}
	FInputKeyEventArgs Args = FInputKeyEventArgs::CreateSimulated(Key, IE_Axis, Delta);
	PC->InputKey(Args);
}

void S19TakeScreenshot(const TCHAR* Name)
{
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S19"));
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = FPaths::Combine(Directory, FString(Name) + TEXT(".png"));
	FScreenshotRequest::RequestScreenshot(Path, /*bInShowUI=*/true, /*bAddFilenameSuffix=*/false);
	UE_LOG(LogWorldS19, Display, TEXT("[S19][SHOT] requested %s"), *Path);
}

AFactoryPlayerController* FindS19PC(UWorld* World)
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

float EngineAxisSensitivity(const AFactoryPlayerController* PC)
{
	if (PC == nullptr || PC->PlayerInput == nullptr)
	{
		return -1.0f;
	}
	return PC->PlayerInput->GetMouseSensitivityX();
}

/** 引擎自带的 legacy 偏航/俯仰系数（Engine/Config/BaseGame.ini 的 [/Script/Engine.PlayerController]）。 */
float LegacyInputScale(const TCHAR* Key, float Fallback)
{
	if (GConfig == nullptr)
	{
		return Fallback;
	}
	float Value = Fallback;
	const FString BaseGameIni = FPaths::Combine(FPaths::EngineConfigDir(), TEXT("BaseGame.ini"));
	if (GConfig->GetFloat(TEXT("/Script/Engine.PlayerController"), Key, Value, BaseGameIni))
	{
		return Value;
	}
	return Fallback;
}

/** 真正落盘的设置文件（Saved/Config/<Platform>/GameUserSettings.ini）。 */
FString SettingsIniPath()
{
	const FString Candidate = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Config"),
	                                          FString(FPlatformProperties::PlatformName()),
	                                          TEXT("GameUserSettings.ini"));
	if (IFileManager::Get().FileExists(*Candidate))
	{
		return Candidate;
	}
	return FPaths::ConvertRelativePathToFull(GGameUserSettingsIni);
}

float YawTotal(const AFactoryPlayerController* PC)
{
	return PC != nullptr ? FRotator::NormalizeAxis(PC->GetControlRotation().Yaw) : 0.0f;
}

/** 一次"鼠标脉冲"：视角归零 → 清残余 → 注入单帧 MouseX。 */
void FireLookPulse(AFactoryPlayerController* PC, float AxisAmount)
{
	if (PC == nullptr)
	{
		return;
	}
	PC->SetControlRotation(FRotator(0.0f, 0.0f, 0.0f));
	PC->ResetPendingLook();
	S19InjectAxis(PC, EKeys::MouseX, AxisAmount);
}

float SliderMin(const FString& SliderId)
{
	return SliderId == UFactoryMenuWidget::LookSpeedSliderId ? FactorySettings::LookSpeedMin
	                                                         : static_cast<float>(FactorySettings::LookSmoothingMin);
}

float SliderMax(const FString& SliderId)
{
	return SliderId == UFactoryMenuWidget::LookSpeedSliderId ? FactorySettings::LookSpeedMax
	                                                         : static_cast<float>(FactorySettings::LookSmoothingMax);
}

/**
 * 走真实 UI 滑条：打开设置页 → 按 Value 对应的屏幕坐标按下 → 松手。
 * 与鼠标拖动完全同一条 Handler（HandleSliderPress → ApplySliderFromScreenX → SetSliderValue）。
 */
bool SetLookSliderViaUI(AFactoryPlayerController* PC, const FString& SliderId, float Value, FString& OutDetail)
{
	OutDetail.Reset();
	if (PC == nullptr)
	{
		return false;
	}
	UFactoryMenuWidget* Menu = PC->GetMenuWidget();
	if (Menu == nullptr || Menu->GetScreen() != EFactoryMenuScreen::Settings)
	{
		PC->OpenSettingsMenu();
		Menu = PC->GetMenuWidget();
	}
	if (Menu == nullptr)
	{
		return false;
	}
	// S22：视角滑条移到了「控制」分类的选项页；切到该分类再按真实屏幕坐标拖动。
	Menu->ShowSettingsCategory(EFactorySettingsCategory::Controls);
	const float Ratio = FMath::Clamp((Value - SliderMin(SliderId)) /
	                                    FMath::Max(1.0e-3f, SliderMax(SliderId) - SliderMin(SliderId)),
	                                0.0f, 1.0f);
	const FVector2D Point = Menu->GetSliderScreenPoint(SliderId, Ratio);
	const bool bPressed = Menu->HandleSliderPress(Point);
	const int32 Dragging = Menu->GetDraggingSlider();
	Menu->EndSliderDrag();
	OutDetail = FString::Printf(TEXT("press=%d dragging=%d point=(%.0f,%.0f) -> %s"), bPressed ? 1 : 0,
	                            Dragging, Point.X, Point.Y, *Menu->GetSliderValueLabel(SliderId));
	return bPressed && Dragging >= 0;
}

/** 关掉菜单回到 GameOnly（CloseMenus 会解除暂停）。 */
void CloseMenuAndResume(AFactoryPlayerController* PC)
{
	if (PC == nullptr)
	{
		return;
	}
	if (PC->IsMenuOpen())
	{
		PC->CloseMenu();
	}
	PC->SyncInputMode();
}

// ---------------------------------------------------------------------------
// world.s19test
// ---------------------------------------------------------------------------
struct FS19TestState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;

	int32 Step = 0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	bool bExpectRestart = false;
	bool bDone = false;

	float PulseYaw1x = 0.0f;
	float PulseYaw2x = 0.0f;
	float PulseYawHalf = 0.0f;
	float PulseYawSmoothOff = 0.0f;
	float PulseYawSmoothOn = 0.0f;
	int32 FramesSmoothOff = 0;
	int32 FramesSmoothOn = 0;
	float FpsPulseYaw[3] = {0.0f, 0.0f, 0.0f};
	int32 FpsPulseFrames[3] = {0, 0, 0};
	int32 FpsStepBase = 7;
	int32 FpsValues[3] = {30, 60, 120};

	int32 Pass = 0;
	int32 Fail = 0;
	FString FailList;
};

TSharedPtr<FS19TestState> GS19TestState;
FTSTicker::FDelegateHandle GS19TestTicker;

void Check(FS19TestState& State, const TCHAR* Name, bool bOk, const FString& Detail)
{
	if (bOk)
	{
		++State.Pass;
	}
	else
	{
		++State.Fail;
		State.FailList += FString::Printf(TEXT("%s; "), Name);
	}
	UE_LOG(LogWorldS19, Display, TEXT("[S19][TEST] CHECK %s=%s %s"), Name,
	       bOk ? TEXT("PASS") : TEXT("FAIL"), *Detail);
}

bool TickS19Test(float DeltaSeconds)
{
	FS19TestState* State = GS19TestState.Get();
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
		State->PC = FindS19PC(World);
	}
	AFactoryPlayerController* PC = State->PC.Get();
	if (PC == nullptr)
	{
		return true;
	}

	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}

	switch (State->Step)
	{
	// ---- 0：设置读回 + 滑条 UI 真实按下 + 引擎轴灵敏度复位 ----
	case 0:
	{
		const FFactorySettingsData& Data = FactorySettings::Get();
		const float YawScale = LegacyInputScale(TEXT("InputYawScale"), 1.0f);
		UE_LOG(LogWorldS19, Display,
		       TEXT("[S19][SETTINGS] startup loaded speed=%.2f smoothing=%d from %s | runtime "
		            "speed=%.2f tau=%.0fms engineAxisSens=%.4f legacyYawScale=%.3f "
		            "effectiveDegPerCount=%.4f"),
		       Data.LookSpeed, Data.LookSmoothing, *SettingsIniPath(), PC->GetLookSpeed(),
		       PC->GetLookTimeConstantMs(), EngineAxisSensitivity(PC), YawScale,
		       FactorySettings::EngineMouseAxisSensitivity * YawScale * PC->GetLookSpeed());
		Check(*State, TEXT("settings_loaded_in_range"),
		      Data.LookSpeed >= FactorySettings::LookSpeedMin - 1.0e-3f &&
		          Data.LookSpeed <= FactorySettings::LookSpeedMax + 1.0e-3f &&
		          Data.LookSmoothing >= FactorySettings::LookSmoothingMin &&
		          Data.LookSmoothing <= FactorySettings::LookSmoothingMax,
		      FString::Printf(TEXT("speed=%.2f smoothing=%d"), Data.LookSpeed, Data.LookSmoothing));
		if (State->bExpectRestart)
		{
			Check(*State, TEXT("settings_restart_readback"),
			      FMath::IsNearlyEqual(Data.LookSpeed, 1.7f, 0.01f) && Data.LookSmoothing == 7,
			      FString::Printf(TEXT("speed=%.2f smoothing=%d (expect 1.70 / 7 from ini)"),
			                      Data.LookSpeed, Data.LookSmoothing));
		}

		FString Detail;
		const bool bUiDrag = SetLookSliderViaUI(PC, UFactoryMenuWidget::LookSpeedSliderId, 1.0f, Detail);
		Check(*State, TEXT("slider_ui_drag"), bUiDrag, Detail);
		SetLookSliderViaUI(PC, UFactoryMenuWidget::LookSmoothingSliderId, 4.0f, Detail);
		Check(*State, TEXT("slider_live_effect"),
		      FMath::IsNearlyEqual(PC->GetLookSpeed(), 1.0f, 0.001f) && PC->GetLookSmoothing() == 4.0f,
		      FString::Printf(TEXT("speed=%.2f smoothing=%.0f tau=%.0fms"), PC->GetLookSpeed(),
		                      PC->GetLookSmoothing(), PC->GetLookTimeConstantMs()));
		Check(*State, TEXT("engine_axis_sens_baseline"),
		      FMath::IsNearlyEqual(EngineAxisSensitivity(PC), FactorySettings::EngineMouseAxisSensitivity,
		                           0.001f),
		      FString::Printf(TEXT("PlayerInput MouseX sens=%.4f expected=%.3f (S18 wrote 1.0 = 14x)"),
		                      EngineAxisSensitivity(PC), FactorySettings::EngineMouseAxisSensitivity));

		// 设置 → 暂停 → 继续（两下 Esc 走真实键路），否则世界暂停、注入不会生效。
		PC->SimulateEscape();
		PC->SimulateEscape();
		CloseMenuAndResume(PC);
		State->Step = 1;
		State->NextStepSeconds = Now + 0.7;
		return true;
	}

	// ---- 1：开启每帧 delta 日志 + 第一发 1.0× 脉冲 ----
	case 1:
	{
		Check(*State, TEXT("look_mode_playing"), PC->GetInputModeName() == TEXT("GameOnly"),
		      FString::Printf(TEXT("input=%s menu=%d"), *PC->GetInputModeName(),
		                      PC->IsMenuOpen() ? 1 : 0));
		PC->SetLookDeltaLogEnabled(true);
		FireLookPulse(PC, 300.0f);
		State->Step = 2;
		State->NextStepSeconds = Now + 0.8;
		return true;
	}

	// ---- 2：1.0× 结果 + 滑条设 2.0× ----
	case 2:
	{
		State->PulseYaw1x = YawTotal(PC);
		Check(*State, TEXT("look_speed_1x"), FMath::Abs(State->PulseYaw1x) > 1.0f,
		      FString::Printf(TEXT("yaw=%.3f deg for MouseX=300 @1.0x -> %.4f deg/count "
		                           "(0.07 axis x %.2f legacy yaw scale) pending=%.3f"),
		                      State->PulseYaw1x, State->PulseYaw1x / 300.0f,
		                      LegacyInputScale(TEXT("InputYawScale"), 1.0f),
		                      PC->GetPendingLookDegrees()));

		FString Detail;
		const bool bUi2x = SetLookSliderViaUI(PC, UFactoryMenuWidget::LookSpeedSliderId, 2.0f, Detail);
		CloseMenuAndResume(PC);
		Check(*State, TEXT("slider_2x_applied"),
		      bUi2x && FMath::IsNearlyEqual(PC->GetLookSpeed(), 2.0f, 0.001f),
		      FString::Printf(TEXT("%s runtime speed=%.2f"), *Detail, PC->GetLookSpeed()));
		FireLookPulse(PC, 300.0f);
		State->Step = 3;
		State->NextStepSeconds = Now + 0.8;
		return true;
	}

	// ---- 3：2.0× 应翻倍；滑条设 0.5× ----
	case 3:
	{
		State->PulseYaw2x = YawTotal(PC);
		const float Ratio = State->PulseYaw1x != 0.0f ? State->PulseYaw2x / State->PulseYaw1x : 0.0f;
		Check(*State, TEXT("look_speed_2x_doubles"), FMath::Abs(Ratio - 2.0f) < 0.03f,
		      FString::Printf(TEXT("yaw %.3f -> %.3f ratio=%.4f (expect 2.000)"), State->PulseYaw1x,
		                      State->PulseYaw2x, Ratio));

		FString Detail;
		SetLookSliderViaUI(PC, UFactoryMenuWidget::LookSpeedSliderId, 0.5f, Detail);
		CloseMenuAndResume(PC);
		FireLookPulse(PC, 300.0f);
		State->Step = 4;
		State->NextStepSeconds = Now + 0.8;
		return true;
	}

	// ---- 4：0.5× 应减半；切平滑 0 ----
	case 4:
	{
		State->PulseYawHalf = YawTotal(PC);
		const float Ratio = State->PulseYaw1x != 0.0f ? State->PulseYawHalf / State->PulseYaw1x : 0.0f;
		Check(*State, TEXT("look_speed_half_halves"), FMath::Abs(Ratio - 0.5f) < 0.02f,
		      FString::Printf(TEXT("yaw %.3f -> %.3f ratio=%.4f (expect 0.500)"), State->PulseYaw1x,
		                      State->PulseYawHalf, Ratio));

		FString Detail;
		SetLookSliderViaUI(PC, UFactoryMenuWidget::LookSpeedSliderId, 1.0f, Detail);
		SetLookSliderViaUI(PC, UFactoryMenuWidget::LookSmoothingSliderId, 0.0f, Detail);
		CloseMenuAndResume(PC);
		Check(*State, TEXT("smoothing_off_state"),
		      PC->GetLookSmoothing() <= 0.0f && FMath::IsNearlyZero(PC->GetLookTimeConstantMs()),
		      FString::Printf(TEXT("smoothing=%.0f tau=%.0fms"), PC->GetLookSmoothing(),
		                      PC->GetLookTimeConstantMs()));
		State->FramesSmoothOff = -PC->GetLookApplyFrames();
		FireLookPulse(PC, 300.0f);
		State->Step = 5;
		State->NextStepSeconds = Now + 0.8;
		return true;
	}

	// ---- 5：平滑 0 一帧应用完；切平滑 8 ----
	case 5:
	{
		State->PulseYawSmoothOff = YawTotal(PC);
		State->FramesSmoothOff += PC->GetLookApplyFrames();
		Check(*State, TEXT("smoothing_off_immediate"),
		      State->FramesSmoothOff <= 2 && FMath::IsNearlyEqual(PC->GetPendingLookDegrees(), 0.0f, 0.01f),
		      FString::Printf(TEXT("apply_frames=%d yaw=%.3f pending=%.3f"),
		                      State->FramesSmoothOff, State->PulseYawSmoothOff,
		                      PC->GetPendingLookDegrees()));

		FString Detail;
		SetLookSliderViaUI(PC, UFactoryMenuWidget::LookSmoothingSliderId, 8.0f, Detail);
		CloseMenuAndResume(PC);
		Check(*State, TEXT("smoothing_on_state"), PC->GetLookSmoothing() >= 8.0f,
		      FString::Printf(TEXT("smoothing=%.0f tau=%.0fms"), PC->GetLookSmoothing(),
		                      PC->GetLookTimeConstantMs()));
		State->FramesSmoothOn = -PC->GetLookApplyFrames();
		FireLookPulse(PC, 300.0f);
		State->Step = 6;
		State->NextStepSeconds = Now + 1.0;
		return true;
	}

	// ---- 6：平滑 8 多帧收敛但总量不变；开始 30/60/120 fps 扫描 ----
	case 6:
	{
		State->PulseYawSmoothOn = YawTotal(PC);
		State->FramesSmoothOn += PC->GetLookApplyFrames();
		Check(*State, TEXT("smoothing_on_spreads_over_frames"),
		      State->FramesSmoothOn >= 4 && State->FramesSmoothOn > State->FramesSmoothOff,
		      FString::Printf(TEXT("apply_frames=%d (smooth=0: %d) yaw=%.3f pending=%.3f"),
		                      State->FramesSmoothOn, State->FramesSmoothOff, State->PulseYawSmoothOn,
		                      PC->GetPendingLookDegrees()));
		Check(*State, TEXT("smoothing_keeps_total_rotation"),
		      FMath::Abs(State->PulseYawSmoothOn - State->PulseYawSmoothOff) < 0.05f,
		      FString::Printf(TEXT("off=%.3f on=%.3f delta=%.3f"), State->PulseYawSmoothOff,
		                      State->PulseYawSmoothOn,
		                      State->PulseYawSmoothOn - State->PulseYawSmoothOff));

		FString Detail;
		SetLookSliderViaUI(PC, UFactoryMenuWidget::LookSmoothingSliderId, 6.0f, Detail);
		CloseMenuAndResume(PC);
		PC->ConsoleCommand(FString::Printf(TEXT("t.MaxFPS %d"), State->FpsValues[0]));
		State->FpsPulseFrames[0] = -PC->GetLookApplyFrames();
		FireLookPulse(PC, 300.0f);
		State->Step = State->FpsStepBase; // 7
		State->NextStepSeconds = Now + 1.0;
		return true;
	}

	// ---- 7/8/9：30 / 60 / 120 fps ----
	case 7:
	case 8:
	case 9:
	{
		const int32 Index = State->Step - State->FpsStepBase;
		State->FpsPulseYaw[Index] = YawTotal(PC);
		State->FpsPulseFrames[Index] += PC->GetLookApplyFrames();
		UE_LOG(LogWorldS19, Display,
		       TEXT("[S19][TEST] sweep fps=%d yaw=%.3f deg apply_frames=%d pending=%.3f"),
		       State->FpsValues[Index], State->FpsPulseYaw[Index], State->FpsPulseFrames[Index],
		       PC->GetPendingLookDegrees());

		if (Index < 2)
		{
			PC->ConsoleCommand(FString::Printf(TEXT("t.MaxFPS %d"), State->FpsValues[Index + 1]));
			State->FpsPulseFrames[Index + 1] = -PC->GetLookApplyFrames();
			FireLookPulse(PC, 300.0f);
			++State->Step;
			State->NextStepSeconds = Now + 1.0;
			return true;
		}

		PC->ConsoleCommand(TEXT("t.MaxFPS 0"));
		const float AbsYaw[3] = {FMath::Abs(State->FpsPulseYaw[0]), FMath::Abs(State->FpsPulseYaw[1]),
		                         FMath::Abs(State->FpsPulseYaw[2])};
		const float Smallest = FMath::Min(AbsYaw[0], FMath::Min(AbsYaw[1], AbsYaw[2]));
		const float Largest = FMath::Max(AbsYaw[0], FMath::Max(AbsYaw[1], AbsYaw[2]));
		Check(*State, TEXT("look_fps_30_60_120_same_rotation"), (Largest - Smallest) < 0.05f,
		      FString::Printf(TEXT("30fps=%.3f 60fps=%.3f 120fps=%.3f spread=%.3f deg"),
		                      State->FpsPulseYaw[0], State->FpsPulseYaw[1], State->FpsPulseYaw[2],
		                      Largest - Smallest));
		Check(*State, TEXT("look_fps_frames_scale_with_fps"),
		      State->FpsPulseFrames[0] < State->FpsPulseFrames[2],
		      FString::Printf(TEXT("frames 30fps=%d 60fps=%d 120fps=%d (dt-based, not fixed per frame)"),
		                      State->FpsPulseFrames[0], State->FpsPulseFrames[1],
		                      State->FpsPulseFrames[2]));

		// ---- 持久化：滑条设 1.7× / 7 级 → 落盘 → 从 ini 读回 ----
		FString Detail;
		SetLookSliderViaUI(PC, UFactoryMenuWidget::LookSpeedSliderId, 1.7f, Detail);
		SetLookSliderViaUI(PC, UFactoryMenuWidget::LookSmoothingSliderId, 7.0f, Detail);
		CloseMenuAndResume(PC);
		FactorySettings::Save();
		const FFactorySettingsData Disk = FactorySettings::ReloadFromDisk();
		float IniSpeed = -1.0f;
		int32 IniSmoothing = -1;
		GConfig->GetFloat(S19SettingsSection, TEXT("LookSpeed"), IniSpeed, GGameUserSettingsIni);
		GConfig->GetInt(S19SettingsSection, TEXT("LookSmoothing"), IniSmoothing, GGameUserSettingsIni);
		Check(*State, TEXT("settings_persist_write"),
		      FMath::IsNearlyEqual(Disk.LookSpeed, 1.7f, 0.01f) && Disk.LookSmoothing == 7 &&
		          FMath::IsNearlyEqual(IniSpeed, 1.7f, 0.01f) && IniSmoothing == 7,
		      FString::Printf(TEXT("reload speed=%.2f smoothing=%d | ini LookSpeed=%.2f "
		                           "LookSmoothing=%d | %s"),
		                      Disk.LookSpeed, Disk.LookSmoothing, IniSpeed, IniSmoothing,
		                      *SettingsIniPath()));
		State->Step = 10;
		State->NextStepSeconds = Now + 0.4;
		return true;
	}

	// ---- 10：收尾（第二遍恢复默认 1.0/4）----
	default:
	{
		PC->SetLookDeltaLogEnabled(false);
		if (State->bExpectRestart)
		{
			FactorySettings::SetLookSpeed(FactorySettings::LookSpeedDefault, PC);
			FactorySettings::SetLookSmoothing(FactorySettings::LookSmoothingDefault, PC);
			FactorySettings::Save();
			UE_LOG(LogWorldS19, Display, TEXT("[S19][SETTINGS] restored defaults speed=%.1f smoothing=%d"),
			       FactorySettings::Get().LookSpeed, FactorySettings::Get().LookSmoothing);
		}
		UE_LOG(LogWorldS19, Display,
		       TEXT("[S19][TEST] RESULT: checks=%d pass=%d fail=%d failures=\"%s\" "
		            "(restart=%d speed=%.1f smoothing=%d)"),
		       State->Pass + State->Fail, State->Pass, State->Fail, *State->FailList,
		       State->bExpectRestart ? 1 : 0, FactorySettings::Get().LookSpeed,
		       FactorySettings::Get().LookSmoothing);
		State->bDone = true;
		if (State->bAutoQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExit(false, TEXT("world.s19test"));
		}
		return false;
	}
	}
}

// ---------------------------------------------------------------------------
// world.s19shot：设置页（两个滑条 + 当前值）
// ---------------------------------------------------------------------------
struct FS19ShotState
{
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AFactoryPlayerController> PC;
	int32 Step = 0;
	double NextStepSeconds = 0.0;
	bool bAutoQuit = true;
	int32 ShotCount = 0;
};

TSharedPtr<FS19ShotState> GS19ShotState;
FTSTicker::FDelegateHandle GS19ShotTicker;

bool TickS19Shot(float DeltaSeconds)
{
	FS19ShotState* State = GS19ShotState.Get();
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
		State->PC = FindS19PC(World);
	}
	AFactoryPlayerController* PC = State->PC.Get();
	if (PC == nullptr)
	{
		return true;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now < State->NextStepSeconds)
	{
		return true;
	}

	switch (State->Step)
	{
	case 0:
	{
		PC->OpenSettingsMenu();
		UFactoryMenuWidget* Menu = PC->GetMenuWidget();
		if (Menu == nullptr)
		{
			return true;
		}
		Menu->SetSliderValue(UFactoryMenuWidget::LookSpeedSliderId, 2.0f);
		Menu->SetSliderValue(UFactoryMenuWidget::LookSmoothingSliderId, 6.0f);
		const float Ratio = (2.0f - FactorySettings::LookSpeedMin) /
		                    (FactorySettings::LookSpeedMax - FactorySettings::LookSpeedMin);
		Menu->SetCursorMarkerPosition(
		    Menu->GetSliderScreenPoint(UFactoryMenuWidget::LookSpeedSliderId, Ratio));
		UE_LOG(LogWorldS19, Display,
		       TEXT("[S19][SHOT] settings screen: speed=%s smoothing=%s summary=\"%s\""),
		       *Menu->GetSliderValueLabel(UFactoryMenuWidget::LookSpeedSliderId),
		       *Menu->GetSliderValueLabel(UFactoryMenuWidget::LookSmoothingSliderId),
		       *FactorySettings::SummaryLine());
		State->Step = 1;
		State->NextStepSeconds = Now + 0.7;
		return true;
	}
	case 1:
		S19TakeScreenshot(TEXT("S19_01_settings_look_sliders"));
		++State->ShotCount;
		State->Step = 2;
		State->NextStepSeconds = Now + 0.9;
		return true;
	case 2:
		// 截图落盘后恢复默认，别让试玩的人下次启动就是 2.0×。
		FactorySettings::SetLookSpeed(FactorySettings::LookSpeedDefault, PC);
		FactorySettings::SetLookSmoothing(FactorySettings::LookSmoothingDefault, PC);
		FactorySettings::Save();
		UE_LOG(LogWorldS19, Display,
		       TEXT("[S19][SHOT] done shots=%d restored speed=%.1f smoothing=%d"),
		       State->ShotCount, FactorySettings::Get().LookSpeed,
		       FactorySettings::Get().LookSmoothing);
		State->Step = 3;
		State->NextStepSeconds = Now + 0.4;
		return true;
	default:
		if (State->bAutoQuit)
		{
			GLog->Flush();
			FPlatformMisc::RequestExit(false, TEXT("world.s19shot"));
		}
		return false;
	}
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GS19TestCommand(
    TEXT("world.s19test"),
    TEXT("S19: verify look speed slider (1x/2x/0.5x), smoothing (off vs 8), 30/60/120 fps "
         "consistency and settings persistence via real MouseX injection. "
         "Usage: world.s19test [AutoQuit=1] [ExpectRestart=0]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
            const bool bExpectRestart = Args.Num() > 1 ? FCString::Atoi(*Args[1]) != 0 : false;
            if (GS19TestState.IsValid())
            {
                return;
            }
            TSharedPtr<FS19TestState> State = MakeShared<FS19TestState>();
            State->World = World;
            State->NextStepSeconds = FPlatformTime::Seconds() + 2.0;
            State->bAutoQuit = bAutoQuit;
            State->bExpectRestart = bExpectRestart;
            GS19TestState = State;
            if (GS19TestTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS19TestTicker);
            }
            GS19TestTicker =
                FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS19Test), 0.02f);
            UE_LOG(LogWorldS19, Display, TEXT("[S19][TEST] armed autoQuit=%d expectRestart=%d"),
                   bAutoQuit ? 1 : 0, bExpectRestart ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorldAndArgs GS19ShotCommand(
    TEXT("world.s19shot"),
    TEXT("S19: screenshot the settings panel with both look sliders. Usage: world.s19shot [AutoQuit=1]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
        [](const TArray<FString>& Args, UWorld* World)
        {
            const bool bAutoQuit = Args.Num() > 0 ? FCString::Atoi(*Args[0]) != 0 : true;
            if (GS19ShotState.IsValid())
            {
                return;
            }
            TSharedPtr<FS19ShotState> State = MakeShared<FS19ShotState>();
            State->World = World;
            State->bAutoQuit = bAutoQuit;
            State->NextStepSeconds = FPlatformTime::Seconds() + 1.5;
            GS19ShotState = State;
            if (GS19ShotTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GS19ShotTicker);
            }
            GS19ShotTicker =
                FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickS19Shot), 0.05f);
            UE_LOG(LogWorldS19, Display, TEXT("[S19][SHOT] armed autoQuit=%d"), bAutoQuit ? 1 : 0);
        }));

static FAutoConsoleCommandWithWorld GS19StatsCommand(
    TEXT("world.s19stats"),
    TEXT("S19: print look speed / smoothing / time constant / engine axis sensitivity."),
    FConsoleCommandWithWorldDelegate::CreateStatic(
        [](UWorld* World)
        {
            AFactoryPlayerController* PC = FindS19PC(World);
            const FFactorySettingsData& Data = FactorySettings::Get();
            UE_LOG(LogWorldS19, Display,
                   TEXT("[S19][STATS] settings speed=%.2f smoothing=%d | runtime speed=%.2f "
                        "smoothing=%.0f tau=%.0fms | engineAxisSens=%.4f | pending=%.3f deg | "
                        "applyFrames=%d | %s | ini=%s"),
                   Data.LookSpeed, Data.LookSmoothing, PC != nullptr ? PC->GetLookSpeed() : 0.0f,
                   PC != nullptr ? PC->GetLookSmoothing() : 0.0f,
                   PC != nullptr ? PC->GetLookTimeConstantMs() : 0.0f, EngineAxisSensitivity(PC),
                   PC != nullptr ? PC->GetPendingLookDegrees() : 0.0f,
                   PC != nullptr ? PC->GetLookApplyFrames() : 0,
                   *FactorySettings::SummaryLine(), *SettingsIniPath());
        }));
