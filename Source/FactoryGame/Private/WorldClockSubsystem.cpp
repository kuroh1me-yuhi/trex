// world - 昼夜交替（Phase 2）实现：游戏内时钟、太阳几何、world.time 系列命令。
#include "WorldClockSubsystem.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FactorySceneLighting.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "TimerManager.h"
#include "UnrealClient.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldClock, Log, All);

namespace
{
/** 解析 "17" / "17.5" / "17:30" 三种写法。 */
bool ParseHourArg(const FString& Arg, float& OutHours)
{
	FString Text = Arg.TrimStartAndEnd();
	if (Text.IsEmpty())
	{
		return false;
	}
	if (Text.Contains(TEXT(":")))
	{
		FString HourPart;
		FString MinutePart;
		if (!Text.Split(TEXT(":"), &HourPart, &MinutePart))
		{
			return false;
		}
		const float Hour = FCString::Atof(*HourPart);
		const float Minute = FCString::Atof(*MinutePart);
		if (Minute < 0.0f || Minute >= 60.0f)
		{
			return false;
		}
		OutHours = Hour + Minute / 60.0f;
	}
	else
	{
		OutHours = FCString::Atof(*Text);
	}
	return OutHours >= 0.0f && OutHours <= 24.0f;
}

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

FString FormatHourValue(float Hours)
{
	const int32 TotalMinutes = FMath::RoundToInt(Hours * 60.0f) % 1440;
	return FString::Printf(TEXT("%02d%02d"), TotalMinutes / 60, TotalMinutes % 60);
}

void LogClock(const UWorldClockSubsystem* Clock, const AFactorySceneLighting* Lighting)
{
	UE_LOG(LogWorldClock, Display, TEXT("[DAYNIGHT] %s"), Clock != nullptr ? *Clock->Describe() : TEXT("(no clock)"));
	if (Lighting != nullptr)
	{
		UE_LOG(LogWorldClock, Display, TEXT("[DAYNIGHT] %s"), *Lighting->DescribeTimeOfDay());
	}
}

/**
 * world.time [HH[:MM]|info]
 * 无参 = 打印；给值 = 跳到该时刻并立刻刷新光照（截图/验收不用等下一帧）。
 */
void HandleTimeCommand(const TArray<FString>& Args, UWorld* World)
{
	UWorldClockSubsystem* Clock = UWorldClockSubsystem::Get(World);
	if (Clock == nullptr)
	{
		UE_LOG(LogWorldClock, Warning, TEXT("[DAYNIGHT] world.time: no UWorldClockSubsystem (world type not Game/PIE?)"));
		return;
	}
	AFactorySceneLighting* Lighting = FindSceneLighting(World);

	if (Args.Num() == 0 || Args[0].Equals(TEXT("info"), ESearchCase::IgnoreCase))
	{
		LogClock(Clock, Lighting);
		return;
	}

	float Hours = 0.0f;
	if (!ParseHourArg(Args[0], Hours))
	{
		UE_LOG(LogWorldClock, Warning,
		       TEXT("[DAYNIGHT] world.time: bad hour '%s' (use HH[:MM] in 0-24)"), *Args[0]);
		return;
	}
	Clock->SetTimeOfDay(Hours);
	if (Lighting != nullptr && Lighting->IsDayNightCycleEnabled())
	{
		Lighting->ApplyTimeOfDay(Clock->GetTimeOfDayHours());
	}
	LogClock(Clock, Lighting);
}

/**
 * world.dayspeed [seconds|info]
 * 一整天对应的真实秒数（默认 3600 = 60 分钟）。
 */
void HandleDaySpeedCommand(const TArray<FString>& Args, UWorld* World)
{
	UWorldClockSubsystem* Clock = UWorldClockSubsystem::Get(World);
	if (Clock == nullptr)
	{
		return;
	}
	if (Args.Num() > 0 && !Args[0].Equals(TEXT("info"), ESearchCase::IgnoreCase))
	{
		const float Seconds = FCString::Atof(*Args[0]);
		if (Seconds < 10.0f || Seconds > 86400.0f)
		{
			UE_LOG(LogWorldClock, Warning, TEXT("[DAYNIGHT] world.dayspeed: seconds must be 10-86400"));
			return;
		}
		Clock->DayLengthRealSeconds = Seconds;
	}
	UE_LOG(LogWorldClock, Display,
	       TEXT("[DAYNIGHT] dayspeed: %.0fs per day (%.1fs per game hour, scale=%.2f)"),
	       Clock->DayLengthRealSeconds, Clock->DayLengthRealSeconds / 24.0f, Clock->GetTimeScale());
}

/** world.timepause [0|1|info] */
void HandleTimePauseCommand(const TArray<FString>& Args, UWorld* World)
{
	UWorldClockSubsystem* Clock = UWorldClockSubsystem::Get(World);
	if (Clock == nullptr)
	{
		return;
	}
	if (Args.Num() > 0 && !Args[0].Equals(TEXT("info"), ESearchCase::IgnoreCase))
	{
		Clock->SetPaused(FCString::Atoi(*Args[0]) != 0);
	}
	UE_LOG(LogWorldClock, Display, TEXT("[DAYNIGHT] clock %s: %s"),
	       Clock->IsPaused() ? TEXT("paused") : TEXT("running"), *Clock->Describe());
}

/**
 * world.daynight [0|1|info]
 * 开关光照 Actor 的昼夜驱动；关掉时恢复 S30 定稿的静态黄昏（world.look 可继续调）。
 */
void HandleDayNightCommand(const TArray<FString>& Args, UWorld* World)
{
	AFactorySceneLighting* Lighting = FindSceneLighting(World);
	if (Lighting == nullptr)
	{
		UE_LOG(LogWorldClock, Warning,
		       TEXT("[DAYNIGHT] world.daynight: no AFactorySceneLighting (is -nofx on?)"));
		return;
	}
	if (Args.Num() > 0 && !Args[0].Equals(TEXT("info"), ESearchCase::IgnoreCase))
	{
		Lighting->SetDayNightCycle(FCString::Atoi(*Args[0]) != 0);
	}
	UE_LOG(LogWorldClock, Display, TEXT("[DAYNIGHT] cycle=%s %s"),
	       Lighting->IsDayNightCycleEnabled() ? TEXT("on") : TEXT("off"),
	       *Lighting->DescribeTimeOfDay());
}

/**
 * 验收截图只摆一台独立相机（不动玩家 Pawn）。
 * 直接瞬移 Pawn 到空中会让角色反复摔落，S14 摔落伤害会把人摔死并触发 GameOver 自动读档。
 */
ACameraActor* EnsureSweepCamera(UWorld* World, AFactorySceneLighting* Lighting, float YawOffsetDegrees,
                                float DistanceScale, float HeightScale, float FovDegrees)
{
	if (World == nullptr || Lighting == nullptr)
	{
		return nullptr;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	if (PC == nullptr)
	{
		return nullptr;
	}
	FVector Location;
	FRotator Rotation;
	if (!Lighting->GetSceneCameraTransform(Location, Rotation, DistanceScale, HeightScale,
	                                       YawOffsetDegrees))
	{
		return nullptr;
	}
	for (TActorIterator<ACameraActor> It(World); It; ++It)
	{
		if (It->ActorHasTag(TEXT("DayNightSweepCam")))
		{
			It->Destroy();
		}
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACameraActor* Camera =
	    World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), Location, Rotation, Params);
	if (Camera == nullptr)
	{
		return nullptr;
	}
	Camera->Tags.Add(TEXT("DayNightSweepCam"));
	if (UCameraComponent* CameraComponent = Camera->GetCameraComponent())
	{
		CameraComponent->SetFieldOfView(FovDegrees > 1.0f ? FovDegrees : 65.0f);
	}
	PC->SetViewTarget(Camera);
	return Camera;
}

/**
 * world.timesweep <h1+h2+...> [StartSec] [StepSec] [YawOffset] [DistScale] [HeightScale] [Fov] [ShowHud]
 * 昼夜验收：依次跳时刻并各截一张图（独立相机，不动玩家）。
 * 例：world.timesweep 6+12+17.5+19+22 8 3
 */
void HandleTimeSweep(const TArray<FString>& Args, UWorld* World)
{
	UWorldClockSubsystem* Clock = UWorldClockSubsystem::Get(World);
	AFactorySceneLighting* Lighting = FindSceneLighting(World);
	if (Clock == nullptr || Lighting == nullptr || World == nullptr)
	{
		UE_LOG(LogWorldClock, Warning, TEXT("[DAYNIGHT] world.timesweep: needs clock + AFactorySceneLighting"));
		return;
	}
	if (Args.Num() < 1)
	{
		UE_LOG(LogWorldClock, Warning, TEXT("[DAYNIGHT] world.timesweep <h1+h2+...> [StartSec] [StepSec] [YawOffset] [DistScale] [HeightScale] [Fov] [ShowHud]"));
		return;
	}
	TArray<FString> Values;
	Args[0].ParseIntoArray(Values, TEXT(","), /*bCullEmpty=*/true);
	if (Values.Num() <= 1)
	{
		// -ExecCmds 用逗号分隔命令，所以批处理里用 '+' 当分隔符（例：6+12+17.5）。
		Args[0].ParseIntoArray(Values, TEXT("+"), /*bCullEmpty=*/true);
	}
	if (Values.Num() == 0)
	{
		return;
	}
	const float StartSec = Args.Num() > 1 ? FCString::Atof(*Args[1]) : 8.0f;
	const float StepSec = Args.Num() > 2 ? FCString::Atof(*Args[2]) : 3.0f;
	const float YawOffset = Args.Num() > 3 ? FCString::Atof(*Args[3]) : 0.0f;
	const float DistanceScale = Args.Num() > 4 ? FCString::Atof(*Args[4]) : 1.05f;
	const float HeightScale = Args.Num() > 5 ? FCString::Atof(*Args[5]) : 0.34f;
	const float Fov = Args.Num() > 6 ? FCString::Atof(*Args[6]) : 65.0f;
	const bool bShowHud = Args.Num() > 7 && FCString::Atoi(*Args[7]) != 0;

	const FString Directory =
	    FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("S10.1"));
	IFileManager::Get().MakeDirectory(*Directory, true);

	for (int32 Index = 0; Index < Values.Num(); ++Index)
	{
		float Hours = 0.0f;
		if (!ParseHourArg(Values[Index], Hours))
		{
			UE_LOG(LogWorldClock, Warning, TEXT("[DAYNIGHT] timesweep: bad hour '%s'"), *Values[Index]);
			continue;
		}
		const FString Path = FPaths::Combine(
		    Directory, FString::Printf(TEXT("timesweep_%s.png"), *FormatHourValue(Hours)));
		FTimerHandle Timer;
		World->GetTimerManager().SetTimer(
		    Timer,
		    FTimerDelegate::CreateLambda([Clock, Lighting, World, Hours, Path, YawOffset, DistanceScale,
		                                  HeightScale, Fov, bShowHud]()
		    {
			    // 独立相机：ExecCmds 时刻场景还没建完，把摆机位推迟到第一张图之前。
			    EnsureSweepCamera(World, Lighting, YawOffset, DistanceScale, HeightScale, Fov);
			    Clock->SetTimeOfDay(Hours);
			    Lighting->ApplyTimeOfDay(Clock->GetTimeOfDayHours());
			    FScreenshotRequest::RequestScreenshot(Path, bShowHud,
			                                          /*bAddFilenameSuffix=*/false);
			    UE_LOG(LogWorldClock, Display, TEXT("[DAYNIGHT] timesweep: %s -> %s"),
			           *Clock->Describe(), *Path);
		    }),
		    StartSec + Index * StepSec, false);
	}

	FTimerHandle QuitTimer;
	World->GetTimerManager().SetTimer(
	    QuitTimer,
	    FTimerDelegate::CreateLambda([World]()
	    {
		    if (APlayerController* PC = World->GetFirstPlayerController())
		    {
			    if (APawn* Pawn = PC->GetPawn())
			    {
				    PC->SetViewTarget(Pawn);
			    }
		    }
		    for (TActorIterator<ACameraActor> It(World); It; ++It)
		    {
			    if (It->ActorHasTag(TEXT("DayNightSweepCam")))
			    {
				    It->Destroy();
			    }
		    }
		    FPlatformMisc::RequestExit(/*Force=*/true, TEXT("world.timesweep"));
	    }),
	    StartSec + Values.Num() * StepSec + 2.0f, false);

	UE_LOG(LogWorldClock, Display,
	       TEXT("[DAYNIGHT] timesweep: values=%d start=%.1f step=%.1f yaw=%.0f dist=%.2f height=%.2f "
	            "fov=%.0f dir=%s"),
	       Values.Num(), StartSec, StepSec, YawOffset, DistanceScale, HeightScale, Fov, *Directory);
}

/** world.timetable [step]：只打印太阳几何表（不需要 GPU，便于无头核对）。 */
void HandleTimeTable(const TArray<FString>& Args, UWorld* World)
{
	const float Step = Args.Num() > 0 ? FMath::Max(0.25f, FCString::Atof(*Args[0])) : 2.0f;
	UE_LOG(LogWorldClock, Display, TEXT("[DAYNIGHT] timetable step=%.2fh"), Step);
	for (float Hours = 0.0f; Hours < 24.0f; Hours += Step)
	{
		const float Elevation = UWorldClockSubsystem::ComputeSunElevationDegrees(Hours);
		const float Night = UWorldClockSubsystem::ComputeNightFactor(Elevation);
		UE_LOG(LogWorldClock, Display, TEXT("[DAYNIGHT] %05.2fh elev=%6.1fdeg night=%.2f phase=%s"),
		       Hours, Elevation, Night, *UWorldClockSubsystem::ComputePhaseName(Hours));
	}
}

FAutoConsoleCommandWithWorldAndArgs GWorldTimeCommand(
    TEXT("world.time"),
    TEXT("Day/night: print or set the in-game clock. Usage: world.time [HH[:MM]|info]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTimeCommand));

FAutoConsoleCommandWithWorldAndArgs GWorldDaySpeedCommand(
    TEXT("world.dayspeed"),
    TEXT("Day/night: seconds of real time per in-game day (default 3600 = 60 min). "
         "Usage: world.dayspeed [seconds|info]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleDaySpeedCommand));

FAutoConsoleCommandWithWorldAndArgs GWorldTimePauseCommand(
    TEXT("world.timepause"),
    TEXT("Day/night: freeze/resume the clock. Usage: world.timepause [0|1|info]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTimePauseCommand));

FAutoConsoleCommandWithWorldAndArgs GWorldDayNightCommand(
    TEXT("world.daynight"),
    TEXT("Day/night: toggle the time-driven scene lighting (off = S30 static dusk look). "
         "Usage: world.daynight [0|1|info]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleDayNightCommand));

FAutoConsoleCommandWithWorldAndArgs GWorldTimeSweepCommand(
    TEXT("world.timesweep"),
    TEXT("Day/night QA: set N times of day and screenshot each. "
         "Usage: world.timesweep <h1+h2+...> [StartSec] [StepSec] [YawOffset] [DistScale] [HeightScale] [Fov] [ShowHud]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTimeSweep));

FAutoConsoleCommandWithWorldAndArgs GWorldTimeTableCommand(
    TEXT("world.timetable"),
    TEXT("Day/night: log the sun elevation/night factor table (no rendering). "
         "Usage: world.timetable [step]"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleTimeTable));
} // namespace

UWorldClockSubsystem::UWorldClockSubsystem() = default;

bool UWorldClockSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	// 只在真正跑游戏的世界里走时钟：编辑器视口/预览/缩略图世界都不建。
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UWorldClockSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	TimeOfDayHours = FMath::Clamp(static_cast<double>(StartTimeOfDayHours), 0.0, 24.0);
	DayNumber = 1;
	bPaused = false;

	// 截图/验收便利：-worldtime=17:30 覆盖开局时刻（不影响正常游戏）。
	FString TimeArg;
	if (FParse::Value(FCommandLine::Get(), TEXT("worldtime="), TimeArg))
	{
		float Hours = 0.0f;
		if (ParseHourArg(TimeArg, Hours))
		{
			TimeOfDayHours = FMath::Clamp(static_cast<double>(Hours), 0.0, 24.0);
			UE_LOG(LogWorldClock, Display, TEXT("[DAYNIGHT] -worldtime=%s override"), *TimeArg);
		}
	}

	UE_LOG(LogWorldClock, Display, TEXT("[DAYNIGHT] clock initialized: %s"), *Describe());
}

void UWorldClockSubsystem::Deinitialize()
{
	Super::Deinitialize();
}

TStatId UWorldClockSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UWorldClockSubsystem, STATGROUP_Tickables);
}

UWorldClockSubsystem* UWorldClockSubsystem::Get(const UObject* WorldContextObject)
{
	if (WorldContextObject == nullptr || GEngine == nullptr)
	{
		return nullptr;
	}
	const UWorld* World =
	    GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull);
	return World != nullptr ? World->GetSubsystem<UWorldClockSubsystem>() : nullptr;
}

void UWorldClockSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (!bAutoAdvance || bPaused)
	{
		return;
	}
	const double HoursPerSecond =
	    24.0 / FMath::Max(10.0f, DayLengthRealSeconds) * FMath::Max(0.0f, TimeScale);
	TimeOfDayHours += static_cast<double>(DeltaTime) * HoursPerSecond;
	while (TimeOfDayHours >= 24.0)
	{
		TimeOfDayHours -= 24.0;
		++DayNumber;
	}
	while (TimeOfDayHours < 0.0)
	{
		TimeOfDayHours += 24.0;
		--DayNumber;
	}
}

void UWorldClockSubsystem::SetTimeOfDay(float Hours, bool bResetDay)
{
	TimeOfDayHours = FMath::Fmod(static_cast<double>(Hours), 24.0);
	if (TimeOfDayHours < 0.0)
	{
		TimeOfDayHours += 24.0;
	}
	if (bResetDay)
	{
		DayNumber = 1;
	}
	UE_LOG(LogWorldClock, Display, TEXT("[DAYNIGHT] time set: %s"), *Describe());
}

void UWorldClockSubsystem::AdvanceHours(float Hours)
{
	TimeOfDayHours += static_cast<double>(Hours);
	while (TimeOfDayHours >= 24.0)
	{
		TimeOfDayHours -= 24.0;
		++DayNumber;
	}
	while (TimeOfDayHours < 0.0)
	{
		TimeOfDayHours += 24.0;
		--DayNumber;
	}
}

void UWorldClockSubsystem::SetTimeScale(float Scale)
{
	TimeScale = FMath::Clamp(Scale, 0.0f, 100.0f);
}

void UWorldClockSubsystem::SetPaused(bool bInPaused)
{
	bPaused = bInPaused;
}

float UWorldClockSubsystem::ComputeSunElevationDegrees(float Hours, float MaxElevationDegrees)
{
	// 6:00 日出、12:00 正午、18:00 日落；sin 在 [0, 24) 上以 24 小时为周期平滑。
	const float Phase = (Hours - 6.0f) / 12.0f * PI;
	return FMath::Max(0.0f, MaxElevationDegrees) * FMath::Sin(Phase);
}

float UWorldClockSubsystem::ComputeNightFactor(float SunElevationDegrees)
{
	// 高度 +10° 以上 = 白天，-10° 以下 = 深夜，中间平滑过渡（黄昏/黎明各占一半）。
	return 1.0f - FMath::SmoothStep(-10.0f, 10.0f, SunElevationDegrees);
}

FString UWorldClockSubsystem::ComputePhaseName(float Hours)
{
	float Wrapped = FMath::Fmod(Hours, 24.0f);
	if (Wrapped < 0.0f)
	{
		Wrapped += 24.0f;
	}
	if (Wrapped >= 5.0f && Wrapped < 7.0f)
	{
		return TEXT("黎明");
	}
	if (Wrapped >= 7.0f && Wrapped < 11.0f)
	{
		return TEXT("上午");
	}
	if (Wrapped >= 11.0f && Wrapped < 13.0f)
	{
		return TEXT("正午");
	}
	if (Wrapped >= 13.0f && Wrapped < 17.0f)
	{
		return TEXT("下午");
	}
	if (Wrapped >= 17.0f && Wrapped < 19.0f)
	{
		return TEXT("黄昏");
	}
	if (Wrapped >= 19.0f && Wrapped < 22.0f)
	{
		return TEXT("夜晚");
	}
	return TEXT("深夜");
}

float UWorldClockSubsystem::GetSunElevationDegrees() const
{
	return ComputeSunElevationDegrees(static_cast<float>(TimeOfDayHours), MaxSunElevationDegrees);
}

float UWorldClockSubsystem::GetNightFactor() const
{
	return ComputeNightFactor(GetSunElevationDegrees());
}

FString UWorldClockSubsystem::GetPhaseName() const
{
	return ComputePhaseName(static_cast<float>(TimeOfDayHours));
}

FString UWorldClockSubsystem::GetClockText() const
{
	const int32 TotalMinutes =
	    FMath::RoundToInt(static_cast<float>(TimeOfDayHours) * 60.0f) % 1440;
	return FString::Printf(TEXT("第 %d 天 · %02d:%02d"), DayNumber, TotalMinutes / 60,
	                       TotalMinutes % 60);
}

FString UWorldClockSubsystem::GetTimeText() const
{
	return FString::Printf(TEXT("%s · %s"), *GetClockText(), *GetPhaseName());
}

FString UWorldClockSubsystem::Describe() const
{
	const int32 TotalMinutes =
	    FMath::RoundToInt(static_cast<float>(TimeOfDayHours) * 60.0f) % 1440;
	return FString::Printf(
	    TEXT("day=%d time=%05.2fh (%02d:%02d) phase=%s elev=%.1fdeg night=%.2f "
	         "scale=%.2f dayLen=%.0fs %s"),
	    DayNumber, TimeOfDayHours, TotalMinutes / 60, TotalMinutes % 60, *GetPhaseName(),
	    GetSunElevationDegrees(), GetNightFactor(), TimeScale, DayLengthRealSeconds,
	    bPaused ? TEXT("paused") : (bAutoAdvance ? TEXT("running") : TEXT("frozen")));
}
