// world - 种子随机世界控制台：world.newgame [seed]、world.seed。
//
// - world.seed：打印当前世界种子与开局锚点（平原地块，由种子决定）；
// - world.newgame [seed]：开一个新世界（不给 seed 则随机抽），并以干净开局进入游戏。
//   与菜单「新游戏」走的是同一条路径：StartNewWorld -> StartPlaySession()。
#include "SimSubsystem.h"


#include "Containers/UnrealString.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldSeedCmd, Display, All);

namespace
{

void LogSeedState(const USimSubsystem& Sim)
{
    int32 TileX = 0;
    int32 TileY = 0;
    const bool bAnchor = Sim.GetSpawnAnchorTile(TileX, TileY);
    UE_LOG(LogWorldSeedCmd, Display, TEXT("[SEED] seed=%u anchor=(%d,%d) found=%d"), Sim.GetRuntime().GetSeed(),
           TileX, TileY, bAnchor ? 1 : 0);
}

} // namespace

static FAutoConsoleCommandWithWorldAndArgs GWorldSeedCommand(
    TEXT("world.seed"),
    TEXT("打印当前世界种子与开局锚点（种子随机世界）。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            USimSubsystem* Sim = USimSubsystem::Get(World);
            if (Sim == nullptr || !Sim->IsRuntimeReady())
            {
                UE_LOG(LogWorldSeedCmd, Warning, TEXT("[SEED] world.seed: no runtime"));
                return;
            }
            LogSeedState(*Sim);
        }));

static FAutoConsoleCommandWithWorldAndArgs GWorldNewGameCommand(
    TEXT("world.newgame"),
    TEXT("开新的随机种子世界：world.newgame [seed]（不给 seed 则随机）。"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
        [](const TArray<FString>& Args, UWorld* World)
        {
            USimSubsystem* Sim = USimSubsystem::Get(World);
            if (Sim == nullptr)
            {
                UE_LOG(LogWorldSeedCmd, Warning, TEXT("[SEED] world.newgame: no USimSubsystem"));
                return;
            }
            int32 Seed = 0;
            if (Args.Num() > 0)
            {
                Seed = FCString::Atoi(*Args[0]);
                if (Seed <= 0)
                {
                    UE_LOG(LogWorldSeedCmd, Warning, TEXT("Usage: world.newgame [seed>0]"));
                    return;
                }
            }
            Sim->StartNewWorld(Seed);
            Sim->StartPlaySession();
            LogSeedState(*Sim);
        }));
