// world - E2a wind subsystem implementation + world.env.wind* console commands.
#include "FactoryWindSubsystem.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "MaterialShared.h"
#include "Materials/MaterialParameterCollection.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldWind, Display, All);

namespace
{
const TCHAR* const WindCollectionAssetPath = TEXT("/Game/Environment/Materials/MPC_Wind.MPC_Wind");

/** E2a defaults (keep in sync with Tools/art/make_env_materials_e2a.py build_mpc()). */
constexpr float DefaultStrength = 1.0f;
/**
 * E9 (user "草的摇摆太快了"): 1.0 -> 0.40.
 *
 * Speed multiplies the Time node every vegetation material uses, so it is a single global
 * "how fast does the wind clock run" knob. At 1.0 the grass cards' WindFreq is literally
 * 1.1-1.4 Hz (see MI_baked_grass_*), which reads as a nervous flutter. 0.40 turns that into
 * 0.32-0.40 Hz on top of the per-card WindFreq values lowered in Tools/art/e9_assets.py, while
 * the gust envelope (Strength / Gust) keeps its shape - the motion gets slower, not weaker.
 */
constexpr float DefaultSpeed = 0.40f;
constexpr float DefaultGust = 0.35f;
} // namespace

FString UFactoryWindSubsystem::CollectionPath()
{
	return FString(WindCollectionAssetPath);
}

bool UFactoryWindSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	// Game + PIE worlds only; editor preview worlds have no gameplay meaning for wind.
	const UWorld* World = Cast<UWorld>(Outer);
	return World != nullptr && World->IsGameWorld();
}

void UFactoryWindSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	WindCollection = LoadObject<UMaterialParameterCollection>(nullptr, WindCollectionAssetPath);
	if (WindCollection == nullptr)
	{
		UE_LOG(LogWorldWind, Warning,
		       TEXT("[E2aWIND] MPC_Wind not found at %s - run Tools/art/make_env_materials_e2a.py"),
		       WindCollectionAssetPath);
		return;
	}
	ApplyToCollection();
	UE_LOG(LogWorldWind, Display, TEXT("[E2aWIND] owned by %s; %s"), *DescribeState(),
	       *WindCollection->GetPathName());
}

void UFactoryWindSubsystem::Deinitialize()
{
	WindCollection = nullptr;
	Super::Deinitialize();
}

void UFactoryWindSubsystem::ApplyToCollection()
{
	if (WindCollection == nullptr)
	{
		WindCollection = LoadObject<UMaterialParameterCollection>(nullptr, WindCollectionAssetPath);
	}
	if (WindCollection == nullptr || GEngine == nullptr)
	{
		bApplied = false;
		return;
	}
	UWorld* World = GetWorld();
	UKismetMaterialLibrary::SetScalarParameterValue(World, WindCollection, TEXT("Strength"), Strength);
	UKismetMaterialLibrary::SetScalarParameterValue(World, WindCollection, TEXT("Speed"), Speed);
	UKismetMaterialLibrary::SetScalarParameterValue(World, WindCollection, TEXT("Gust"), Gust);
	UKismetMaterialLibrary::SetVectorParameterValue(
	    World, WindCollection, TEXT("WindDirection"),
	    FLinearColor(static_cast<float>(Direction.X), static_cast<float>(Direction.Y), 0.0f, 0.0f));
	bApplied = true;
}

void UFactoryWindSubsystem::SetWind(float InStrength, float InSpeed, float InGust,
                                    const FVector& InDirection)
{
	Strength = FMath::Max(0.0f, InStrength);
	Speed = FMath::Max(0.0f, InSpeed);
	Gust = FMath::Clamp(InGust, 0.0f, 1.0f);
	SetWindDirection(InDirection);
	UE_LOG(LogWorldWind, Display, TEXT("[E2aWIND] set %s"), *DescribeState());
}

void UFactoryWindSubsystem::SetWindDirection(const FVector& InDirection)
{
	FVector Flat(InDirection.X, InDirection.Y, 0.0);
	if (!Flat.Normalize())
	{
		UE_LOG(LogWorldWind, Warning, TEXT("[E2aWIND] winddir ignored: zero-length direction"));
		return;
	}
	Direction = Flat;
	ApplyToCollection();
}

void UFactoryWindSubsystem::SetWindStrength(float InStrength)
{
	Strength = FMath::Max(0.0f, InStrength);
	ApplyToCollection();
	UE_LOG(LogWorldWind, Display, TEXT("[E2aWIND] set %s"), *DescribeState());
}

void UFactoryWindSubsystem::ResetToDefaults()
{
	Strength = DefaultStrength;
	Speed = DefaultSpeed;
	Gust = DefaultGust;
	Direction = FVector(1.0f, 0.0f, 0.0f);
	ApplyToCollection();
	UE_LOG(LogWorldWind, Display, TEXT("[E2aWIND] reset %s"), *DescribeState());
}

FString UFactoryWindSubsystem::DescribeState() const
{
	return FString::Printf(
	    TEXT("strength=%.2f speed=%.2f gust=%.2f dir=(%.2f,%.2f) applied=%d collection=%s"),
	    Strength, Speed, Gust, Direction.X, Direction.Y, bApplied ? 1 : 0,
	    WindCollection != nullptr ? TEXT("MPC_Wind") : TEXT("MISSING"));
}

// ---------------------------------------------------------------------------
// console commands
// ---------------------------------------------------------------------------
namespace
{
UFactoryWindSubsystem* WindFromWorld(UWorld* World)
{
	return World != nullptr ? World->GetSubsystem<UFactoryWindSubsystem>() : nullptr;
}
} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvWindCommand(
    TEXT("world.env.wind"),
    TEXT("E2a: 设风 world.env.wind [Strength] [Speed] [Gust]（不给参数则打印当前值）。"
         "Strength 是 MPC 乘子：1 = 各材质 WindStrength 原值，0 = 完全静止。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        UFactoryWindSubsystem* Wind = WindFromWorld(World);
	        if (Wind == nullptr)
	        {
		        UE_LOG(LogWorldWind, Warning, TEXT("[E2aWIND] world.env.wind: no subsystem"));
		        return;
	        }
	        if (Args.Num() == 0)
	        {
		        UE_LOG(LogWorldWind, Display, TEXT("[E2aWIND] state %s"), *Wind->DescribeState());
		        return;
	        }
	        const float InStrength = FCString::Atof(*Args[0]);
	        const float InSpeed = Args.Num() > 1 ? FCString::Atof(*Args[1]) : Wind->GetWindSpeed();
	        const float InGust = Args.Num() > 2 ? FCString::Atof(*Args[2]) : Wind->GetWindGust();
	        Wind->SetWind(InStrength, InSpeed, InGust, Wind->GetWindDirection());
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvWindDirCommand(
    TEXT("world.env.winddir"),
    TEXT("E2a: 设风向 world.env.winddir <X> <Y>（世界 XY，Z 忽略；输入会被归一化）。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        UFactoryWindSubsystem* Wind = WindFromWorld(World);
	        if (Wind == nullptr || Args.Num() < 2)
	        {
		        UE_LOG(LogWorldWind, Warning, TEXT("Usage: world.env.winddir <X> <Y>"));
		        return;
	        }
	        Wind->SetWindDirection(FVector(FCString::Atof(*Args[0]), FCString::Atof(*Args[1]), 0.0));
	        UE_LOG(LogWorldWind, Display, TEXT("[E2aWIND] dir %s"), *Wind->DescribeState());
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvWindInfoCommand(
    TEXT("world.env.windinfo"),
    TEXT("E2a: 打印 MPC_Wind 当前值（含 collection 是否加载成功）。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        UFactoryWindSubsystem* Wind = WindFromWorld(World);
	        UE_LOG(LogWorldWind, Display, TEXT("[E2aWIND] info %s"),
	               Wind != nullptr ? *Wind->DescribeState() : TEXT("no subsystem"));
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldEnvWindResetCommand(
    TEXT("world.env.windreset"),
    TEXT("E2a: 风参数回到默认（strength=1 speed=1 gust=0.35 dir=+X）。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
	        if (UFactoryWindSubsystem* Wind = WindFromWorld(World))
	        {
		        Wind->ResetToDefaults();
	        }
        }));
