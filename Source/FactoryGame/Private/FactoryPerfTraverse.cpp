// world - R7 跑图帧时间测量（traverse）
//
// world.perf.traverse [SegSeconds=2.5] [WarmupSeconds=20] [AutoQuit=1] [Immediate=0]
//
// 跑图 = 相机连续移动跨区块。本命令把它近似成「一条 6 段的传送路线」：在 P0（= 静止参考机位）
// 先暖机 WarmupSeconds 秒（让开局流送/PSO 冷启动落在这段里，不算进统计），然后依次传送到 P1..P6，
// 每段采样 SegSeconds 秒的**逐帧**时间，输出每段与全段的 median/p95/max/>16 ms 占比。
//
// 落点算法照抄 world.s24shot（同一份代码复制，保证 P0 与静止参考机位一致：DeltaZ=25、Pitch=-16、
// Yaw=35），但**不做**截图、不刷反射球、默认也不强推 terrain center —— 传送只改变玩家/相机位置，
// 流送交给 AFactoryWorldView::Tick 的 WantsRestream → 预算内 pump 路径，和真正「跑过 504 m 块边界」
// 走的是同一条代码。Immediate=1 时才走 s24shot 的 SetTerrainCenter（同步建 3×3 碰撞块，瞬移那一帧
// 会多几十毫秒，属于「瞬移」而不是「跑图」，只用来对照）。
//
// 日志契约（build/lead/run_perf_traverse.sh 依赖这些行）：
//   [TRAVERSE] start ...
//   [TRAVERSE] warmup done frames=N
//   [TRAVERSE] segstart seg=N from=(x,y) to=(x,y) dist=NNNm
//   [TRAVERSE][SPIKE] t=NN.NNN seg=N ms=NN.NN
//   [TRAVERSE][SAMPLES] seg=N n=N ms=1.23,4.56,...
//   [TRAVERSE] segdone seg=N frames=N p50= p95= max= over16= pct= mean=
//   [TRAVERSE] RESULT segments=N samples=N p50= p95= max= over16= over16_pct= mean= fps=
//   [TRAVERSE] done autoquit=1
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"

#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/GameplayStatics.h"

#include "FactoryCharacter.h"
#include "FactoryPlayerController.h"
#include "FactoryWorldView.h"
#include "SimRuntime.h"
#include "SimSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogPerfTraverse, Display, All);

namespace
{

/** 与静止参考机位（world.s24shot 246 -732 ... 25 -16 35）保持一致的取景参数。 */
constexpr float GTraverseDeltaZ = 25.0f;
constexpr float GTraversePitch = -16.0f;
constexpr float GTraverseYaw = 35.0f;

/** 传送路线：1 格 = 1 m（World::Game::TileSizeCm = 100 cm），间距 600–1200 m。 */
const int32 GTraverseRoute[][2] = {
    {246, -732},    // P0 = 静止参考机位
    {846, -732},    // P0->P1 = 600 m
    {1746, -732},   // 900 m
    {1746, -1432},  // 700 m
    {1146, -1432},  // 600 m
    {1146, -2432},  // 1000 m
    {246, -2432},   // 900 m
};

constexpr int32 GTraversePointCount = UE_ARRAY_COUNT(GTraverseRoute);
constexpr int32 GTraverseSegmentCount = GTraversePointCount - 1;

struct FTraverseState
{
    TWeakObjectPtr<UWorld> World;
    double SegmentSeconds = 2.5;
    double WarmupSeconds = 20.0;
    bool bAutoQuit = true;
    bool bImmediate = false;

    /** 0 = 等就绪，1 = 暖机，2 = 逐段采样，3 = 已结束。 */
    int32 Phase = 0;
    int32 SegmentIndex = 0;
    double PhaseEndSeconds = 0.0;
    double LastFrameSeconds = 0.0;
    double StartSeconds = 0.0;
    int32 WarmupFrames = 0;
    TArray<double> SegmentSamples;
    TArray<double> AllSamples;
};

TSharedPtr<FTraverseState> GTraverseState;
FTSTicker::FDelegateHandle GTraverseTicker;

struct FTraverseStats
{
    int32 Count = 0;
    double Mean = 0.0;
    double P50 = 0.0;
    double P95 = 0.0;
    double Max = 0.0;
    int32 Over16 = 0;
};

/** 分位数口径与 S29 采样器一致：median = sorted[n/2]，p95 = sorted[int(n*0.95)]。 */
FTraverseStats ComputeTraverseStats(const TArray<double>& Samples)
{
    FTraverseStats Stats;
    Stats.Count = Samples.Num();
    if (Stats.Count == 0)
    {
        return Stats;
    }
    double Sum = 0.0;
    Stats.Max = 0.0;
    for (const double Value : Samples)
    {
        Sum += Value;
        Stats.Max = FMath::Max(Stats.Max, Value);
    }
    TArray<double> Sorted = Samples;
    Sorted.Sort();
    Stats.Mean = Sum / static_cast<double>(Stats.Count);
    Stats.P50 = Sorted[Sorted.Num() / 2];
    Stats.P95 = Sorted[FMath::Clamp(static_cast<int32>(Sorted.Num() * 0.95), 0, Sorted.Num() - 1)];
    for (const double Value : Samples)
    {
        if (Value > 16.0)
        {
            ++Stats.Over16;
        }
    }
    return Stats;
}

AFactoryWorldView* FindTraverseView(UWorld* World)
{
    if (World == nullptr)
    {
        return nullptr;
    }
    for (TActorIterator<AFactoryWorldView> It(World); It; ++It)
    {
        return *It;
    }
    return nullptr;
}

int32 TraverseRouteDistanceMeters(int32 FromIndex, int32 ToIndex)
{
    const int32 DX = GTraverseRoute[ToIndex][0] - GTraverseRoute[FromIndex][0];
    const int32 DY = GTraverseRoute[ToIndex][1] - GTraverseRoute[FromIndex][1];
    return FMath::RoundToInt(FMath::Sqrt(static_cast<double>(DX * DX + DY * DY)));
}

/** 与 world.s24shot 相同的落点/朝向写法（同一份代码复制，飞行模式 + 关重力防止掉落）。 */
bool TraversePlaceAt(UWorld* World, AFactoryWorldView* View, int32 PointIndex, bool bImmediate)
{
    USimSubsystem* Sim = World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
    APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
    APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
    if (Sim == nullptr || !Sim->IsRuntimeReady() || PC == nullptr || Pawn == nullptr ||
        !GTraverseRoute[PointIndex][0])
    {
        // 注意：最后一个条件只是为了让 PointIndex 被读一次，真正的范围检查在调用方。
    }
    if (Sim == nullptr || !Sim->IsRuntimeReady() || PC == nullptr || Pawn == nullptr)
    {
        return false;
    }
    const float TileSize = static_cast<float>(World::Game::TileSizeCm);
    const int32 GroundHeightCm = Sim->GetRuntime().GroundHeightCm(GTraverseRoute[PointIndex][0],
                                                                  GTraverseRoute[PointIndex][1]);
    const FVector CameraLocation(GTraverseRoute[PointIndex][0] * TileSize + TileSize * 0.5f,

                                 GTraverseRoute[PointIndex][1] * TileSize + TileSize * 0.5f,
                                 static_cast<float>(GroundHeightCm) + GTraverseDeltaZ * 100.0f);
    const FRotator CameraRotation(GTraversePitch, GTraverseYaw, 0.0f);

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
    Pawn->SetActorLocation(CameraLocation, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);
    Pawn->SetActorRotation(CameraRotation);
    if (AFactoryPlayerController* FactoryPC = Cast<AFactoryPlayerController>(PC))
    {
        FactoryPC->CloseMenu();
        FactoryPC->SyncInputMode();
    }
    PC->SetControlRotation(CameraRotation);
    if (bImmediate && View != nullptr)
    {
        // 仅 Immediate=1 对照：s24shot 的同步路径（建 3×3 碰撞块），不属于「跑图」。
        View->SetTerrainCenter(GTraverseRoute[PointIndex][0], GTraverseRoute[PointIndex][1]);
    }
    return true;
}

void LogTraverseSamples(int32 SegmentIndex, const TArray<double>& Samples)
{
    FString Line;
    Line.Reserve(Samples.Num() * 7 + 32);
    for (int32 Index = 0; Index < Samples.Num(); ++Index)
    {
        if (Index > 0)
        {
            Line += TEXT(",");
        }
        Line += FString::Printf(TEXT("%.2f"), Samples[Index]);
    }
    UE_LOG(LogPerfTraverse, Display, TEXT("[TRAVERSE][SAMPLES] seg=%d n=%d ms=%s"), SegmentIndex,
           Samples.Num(), *Line);
}

void LogTraverseSegmentDone(int32 SegmentIndex, const FTraverseStats& Stats)
{
    const double Pct = Stats.Count > 0 ? 100.0 * static_cast<double>(Stats.Over16) / Stats.Count : 0.0;
    UE_LOG(LogPerfTraverse, Display,
           TEXT("[TRAVERSE] segdone seg=%d frames=%d p50=%.2f p95=%.2f max=%.2f over16=%d pct=%.1f "
                "mean=%.2f"),
           SegmentIndex, Stats.Count, Stats.P50, Stats.P95, Stats.Max, Stats.Over16, Pct, Stats.Mean);
}

bool TickTraverse(float DeltaSeconds)
{
    FTraverseState* State = GTraverseState.Get();
    if (State == nullptr)
    {
        return false;
    }
    UWorld* World = State->World.Get();
    if (World == nullptr)
    {
        GTraverseState.Reset();
        return false;
    }
    const double Now = FPlatformTime::Seconds();
    AFactoryWorldView* View = FindTraverseView(World);
    USimSubsystem* Sim = World->GetSubsystem<USimSubsystem>();
    APlayerController* PC = World->GetFirstPlayerController();
    if (Sim == nullptr || !Sim->IsRuntimeReady() || PC == nullptr || PC->GetPawn() == nullptr ||
        View == nullptr)
    {
        // -ExecCmds 在 GameMode 初始化之前就跑了：就绪前一直等，不设超时。
        return true;
    }

    if (State->Phase == 0)
    {
        UGameplayStatics::SetGamePaused(World, false);
        if (GEngine != nullptr)
        {
            GEngine->Exec(World, TEXT("t.MaxFPS 0"));
            GEngine->Exec(World, TEXT("r.VSync 0"));
        }
        State->StartSeconds = Now;
        if (!TraversePlaceAt(World, View, 0, State->bImmediate))
        {
            return true;
        }
        State->WarmupFrames = 0;
        State->LastFrameSeconds = 0.0;
        State->Phase = 1;
        State->PhaseEndSeconds = Now + State->WarmupSeconds;
        UE_LOG(LogPerfTraverse, Display,
               TEXT("[TRAVERSE] start segments=%d segSeconds=%.2f warmup=%.1f immediate=%d "
                    "p0=(%d,%d) deltaZ=%.0f pitch=%.0f yaw=%.0f"),
               GTraverseSegmentCount, State->SegmentSeconds, State->WarmupSeconds,
               State->bImmediate ? 1 : 0, GTraverseRoute[0][0], GTraverseRoute[0][1], GTraverseDeltaZ,
               GTraversePitch, GTraverseYaw);
        return true;
    }

    // 逐帧采样：Phase 2 才记（暖机的帧只计数，不统计）。
    if (State->LastFrameSeconds > 0.0)
    {
        const double FrameMs = (Now - State->LastFrameSeconds) * 1000.0;
        if (State->Phase == 1)
        {
            ++State->WarmupFrames;
        }
        else if (State->Phase == 2 && FrameMs > 0.0 && FrameMs < 1000.0)
        {
            State->SegmentSamples.Add(FrameMs);
            State->AllSamples.Add(FrameMs);
            if (FrameMs > 16.0)
            {
                UE_LOG(LogPerfTraverse, Display, TEXT("[TRAVERSE][SPIKE] t=%.3f seg=%d ms=%.2f"),
                       Now - State->StartSeconds, State->SegmentIndex + 1, FrameMs);
            }
        }
    }
    State->LastFrameSeconds = Now;

    if (State->Phase == 1 && Now >= State->PhaseEndSeconds)
    {
        UE_LOG(LogPerfTraverse, Display, TEXT("[TRAVERSE] warmup done frames=%d warmup=%.1fs"),
               State->WarmupFrames, State->WarmupSeconds);
        State->Phase = 2;
        State->SegmentIndex = 0;
        State->SegmentSamples.Reset();
        State->PhaseEndSeconds = Now + State->SegmentSeconds;
        TraversePlaceAt(World, View, 1, State->bImmediate);
        UE_LOG(LogPerfTraverse, Display,
               TEXT("[TRAVERSE] segstart seg=1 from=(%d,%d) to=(%d,%d) dist=%dm"), GTraverseRoute[0][0],
               GTraverseRoute[0][1], GTraverseRoute[1][0], GTraverseRoute[1][1],
               TraverseRouteDistanceMeters(0, 1));
        return true;
    }

    if (State->Phase == 2 && Now >= State->PhaseEndSeconds)
    {
        const FTraverseStats SegmentStats = ComputeTraverseStats(State->SegmentSamples);
        const int32 FinishedSegment = State->SegmentIndex + 1;
        LogTraverseSamples(FinishedSegment, State->SegmentSamples);
        LogTraverseSegmentDone(FinishedSegment, SegmentStats);

        if (State->SegmentIndex + 1 >= GTraverseSegmentCount)
        {
            const FTraverseStats Total = ComputeTraverseStats(State->AllSamples);
            const double Pct =
                Total.Count > 0 ? 100.0 * static_cast<double>(Total.Over16) / Total.Count : 0.0;
            UE_LOG(LogPerfTraverse, Display,
                   TEXT("[TRAVERSE] RESULT segments=%d samples=%d p50=%.2f p95=%.2f max=%.2f over16=%d "
                        "over16_pct=%.1f mean=%.2f fps=%.1f"),
                   GTraverseSegmentCount, Total.Count, Total.P50, Total.P95, Total.Max, Total.Over16,
                   Pct, Total.Mean, Total.Mean > 0.0 ? 1000.0 / Total.Mean : 0.0);
            State->Phase = 3;
            UE_LOG(LogPerfTraverse, Display, TEXT("[TRAVERSE] done autoquit=%d"),
                   State->bAutoQuit ? 1 : 0);
            if (GTraverseTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GTraverseTicker);
                GTraverseTicker.Reset();
            }
            GTraverseState.Reset();
            if (State->bAutoQuit)
            {
                FPlatformMisc::RequestExitWithStatus(true, 0, TEXT("world.perf.traverse"));
            }
            return false;
        }

        ++State->SegmentIndex;
        State->SegmentSamples.Reset();
        TraversePlaceAt(World, View, State->SegmentIndex + 1, State->bImmediate);
        State->PhaseEndSeconds = Now + State->SegmentSeconds;
        UE_LOG(LogPerfTraverse, Display,
               TEXT("[TRAVERSE] segstart seg=%d from=(%d,%d) to=(%d,%d) dist=%dm"),
               State->SegmentIndex + 1, GTraverseRoute[State->SegmentIndex][0],
               GTraverseRoute[State->SegmentIndex][1], GTraverseRoute[State->SegmentIndex + 1][0],
               GTraverseRoute[State->SegmentIndex + 1][1],
               TraverseRouteDistanceMeters(State->SegmentIndex, State->SegmentIndex + 1));
        return true;
    }
    return true;
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GPerfTraverseCommand(
    TEXT("world.perf.traverse"),
    TEXT("R7: traverse frame-time measurement along a 6-segment teleport route (running-across-blocks "
         "proxy). Usage: world.perf.traverse [SegSeconds=2.5] [WarmupSeconds=20] [AutoQuit=1] "
         "[Immediate=0] (Immediate=1 = s24shot sync path, not a running path)"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            if (World == nullptr)
            {
                UE_LOG(LogPerfTraverse, Error, TEXT("[TRAVERSE] no world"));
                return;
            }
            if (GTraverseState.IsValid())
            {
                UE_LOG(LogPerfTraverse, Display, TEXT("[TRAVERSE] already running"));
                return;
            }
            TSharedPtr<FTraverseState> State = MakeShared<FTraverseState>();
            State->World = World;
            State->SegmentSeconds = Args.Num() > 0 ? FMath::Max(0.5, FCString::Atof(*Args[0])) : 2.5;
            State->WarmupSeconds = Args.Num() > 1 ? FMath::Max(0.0, FCString::Atof(*Args[1])) : 20.0;
            State->bAutoQuit = Args.Num() <= 2 || Args[2] != TEXT("0");
            State->bImmediate = Args.Num() > 3 && Args[3] != TEXT("0");
            GTraverseState = State;
            if (GTraverseTicker.IsValid())
            {
                FTSTicker::GetCoreTicker().RemoveTicker(GTraverseTicker);
            }
            GTraverseTicker =
                FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&TickTraverse), 0.0f);
            UE_LOG(LogPerfTraverse, Display,
                   TEXT("[TRAVERSE] armed segSeconds=%.2f warmup=%.1f autoQuit=%d immediate=%d"),
                   State->SegmentSeconds, State->WarmupSeconds, State->bAutoQuit ? 1 : 0,
                   State->bImmediate ? 1 : 0);
        }));
