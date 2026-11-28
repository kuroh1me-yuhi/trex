// world - S5 GameMode 实现。
#include "FactoryGameMode.h"

#include "FactoryCombatView.h"
#include "FactoryCharacter.h"
#include "FactoryGameFlow.h"
#include "FactoryPlayerController.h"
#include "FactoryPowerOverlay.h"
#include "FactorySceneLighting.h"
#include "FactoryWorldView.h"
#include "SimSubsystem.h"

#include "GameFramework/PlayerStart.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldGameMode, Log, All);

AFactoryGameMode::AFactoryGameMode()
{
	// S14：默认 Pawn 从飞行 ADefaultPawn 换成 ACharacter（重力/跳跃/台阶/斜坡）。
	DefaultPawnClass = AFactoryCharacter::StaticClass();
	PlayerControllerClass = AFactoryPlayerController::StaticClass();
	bStartPlayersAsSpectators = false;
	bUseSeamlessTravel = false;
}

void AFactoryGameMode::BeginPlay()
{
	Super::BeginPlay();

	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr)
	{
		UE_LOG(LogWorldGameMode, Error, TEXT("[S5] no USimSubsystem in world - simulation disabled"));
		return;
	}

	// -s5：S5 回归入口（显式）：铺 100 台测试机器（测试布局，不是试玩预设，保留）。
	// 其余启动（含无参数）= 种子随机世界的 Clean 开局（S43 起唯一的开局方式，见 USimSubsystem::StartPlaySession）。
	const bool bS5Mode = FParse::Param(FCommandLine::Get(), TEXT("s5"));
	if (!bS5Mode)
	{
		Sim->StartPlaySession();
		UE_LOG(LogWorldGameMode, Display,
			   TEXT("[S43] clean start: seeded anchor, empty world (no auto-built machines)"));
	}
	else if (bSpawnTestMachines)
	{
		const int32 Built = Sim->SpawnTestMachines(TestMachineCount);
		UE_LOG(LogWorldGameMode, Display, TEXT("[S5] GameMode spawned %d/%d test machines"),
		       Built, TestMachineCount);
	}

	SpawnWorldView();
	// S10.1：光照必须在 WorldView 之后（它要关掉 WorldView 自带的太阳/补光，并把地形材质放好）。
	SpawnSceneLighting();
	// 2026-11-22：改为供电塔范围供电，不再生成电线/节点覆盖层。
	SpawnCombatView();

	// S14：统一状态机入口。Boot →（-menu ? MainMenu : Playing）。
	if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
	{
		Flow->BeginBoot();
	}
	else
	{
		UE_LOG(LogWorldGameMode, Warning, TEXT("[S14] no UFactoryGameFlow - state machine disabled"));
	}

}

void AFactoryGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// S14：退出游戏时写一次 Auto（世界销毁前，SimSubsystem 仍然可用）。
	if (UFactoryGameFlow* Flow = UFactoryGameFlow::Get(this))
	{
		Flow->SaveOnExit(TEXT("game mode endplay"));
	}
	Super::EndPlay(EndPlayReason);
}

AFactorySceneLighting* AFactoryGameMode::SpawnSceneLighting()
{
	if (SceneLighting != nullptr)
	{
		return SceneLighting;
	}
	// -nofx：只给 A/B 性能测量用，完全退回 S9.5 的观感（地图模板自带的那套光照原样保留）。
	if (FParse::Param(FCommandLine::Get(), TEXT("nofx")))
	{
		UE_LOG(LogWorldGameMode, Display,
		       TEXT("[S10.1] scene lighting skipped (-nofx): legacy template lighting only"));
		return nullptr;
	}
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.Owner = this;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	SceneLighting = World->SpawnActor<AFactorySceneLighting>(
	    SceneLightingClass != nullptr ? SceneLightingClass.Get() : AFactorySceneLighting::StaticClass(),
	    FTransform::Identity, Params);
	if (SceneLighting == nullptr)
	{
		UE_LOG(LogWorldGameMode, Error, TEXT("[S10.1] failed to spawn AFactorySceneLighting"));
	}
	return SceneLighting;
}

AFactoryPowerOverlay* AFactoryGameMode::SpawnPowerOverlay(){
	if (PowerOverlay != nullptr)
	{
		return PowerOverlay;
	}
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.Owner = this;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	PowerOverlay = World->SpawnActor<AFactoryPowerOverlay>(
	    PowerOverlayClass != nullptr ? PowerOverlayClass.Get() : AFactoryPowerOverlay::StaticClass(),
	    FTransform::Identity, Params);
	if (PowerOverlay != nullptr)
	{
		if (USimSubsystem* Sim = USimSubsystem::Get(this))
		{
			Sim->SetPowerOverlayEnabled(true);
		}
		UE_LOG(LogWorldGameMode, Display, TEXT("[S7] power overlay spawned"));
	}
	return PowerOverlay;
}

AFactoryCombatView* AFactoryGameMode::SpawnCombatView()
{
	if (CombatView != nullptr)
	{
		return CombatView;
	}
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.Owner = this;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	CombatView = World->SpawnActor<AFactoryCombatView>(
	    CombatViewClass != nullptr ? CombatViewClass.Get() : AFactoryCombatView::StaticClass(),
	    FTransform::Identity, Params);
	if (CombatView != nullptr)
	{
		UE_LOG(LogWorldGameMode, Display, TEXT("[S8] combat view spawned"));
	}
	return CombatView;
}

AFactoryWorldView* AFactoryGameMode::SpawnWorldView()
{
	if (WorldView != nullptr)
	{
		return WorldView;
	}
	UWorld* World = GetWorld();
	if (World == nullptr)
	{
		return nullptr;
	}

	FActorSpawnParameters Params;
	Params.Owner = this;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	WorldView = World->SpawnActor<AFactoryWorldView>(
	    WorldViewClass != nullptr ? WorldViewClass.Get() : AFactoryWorldView::StaticClass(),
	    FTransform::Identity, Params);

	if (WorldView != nullptr)
	{
		if (USimSubsystem* Sim = USimSubsystem::Get(this))
		{
			if (Sim->IsRuntimeReady())
			{
				WorldView->SyncFromRuntime(Sim->GetRuntime());
			}
		}
		UE_LOG(LogWorldGameMode, Display,
		       TEXT("[S5] world view spawned: machines=%d belts=%d inserters=%d terrain=%d"),
		       WorldView->GetMachineInstanceCount(), WorldView->GetBeltInstanceCount(),
		       WorldView->GetInserterInstanceCount(), WorldView->GetTerrainInstanceCount());
	}
	else
	{
		UE_LOG(LogWorldGameMode, Error, TEXT("[S5] failed to spawn AFactoryWorldView"));
	}
	return WorldView;
}

float AFactoryGameMode::GroundHeightAtOrigin() const
{
	return GroundHeightAtTile(0, 0);
}

float AFactoryGameMode::GroundHeightAtTile(int32 TileX, int32 TileY) const
{
	if (const USimSubsystem* Sim = USimSubsystem::Get(this))
	{
		if (Sim->IsRuntimeReady())
		{
			return static_cast<float>(Sim->GetRuntime().GroundHeightCm(TileX, TileY));
		}
	}
	return 0.0f;
}

void AFactoryGameMode::FindFreeSpawnTile(int32& OutTileX, int32& OutTileY) const
{
	OutTileX = 0;
	OutTileY = 0;
	const USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	const World::Sim::SimWorld& World = Sim->GetRuntime().GetWorld();
	auto IsFree = [&World](int32 TileX, int32 TileY)
	{
		return World.FindMachineAt(TileX, TileY) == nullptr &&
		       World.FindPipeAt(TileX, TileY) == nullptr &&
		       World.FindBeltAt(TileX, TileY) == nullptr;
	};
	if (IsFree(0, 0))
	{
		return;
	}
	// S5 测试布局从原点向 +X/+Y 铺 100 台机器：优先找原点附近的空格。
	for (int32 Radius = 1; Radius <= 16; ++Radius)
	{
		for (int32 DX = -Radius; DX <= Radius; ++DX)
		{
			for (int32 DY = -Radius; DY <= Radius; ++DY)
			{
				if (FMath::Max(FMath::Abs(DX), FMath::Abs(DY)) != Radius)
				{
					continue;
				}
				if (IsFree(DX, DY))
				{
					OutTileX = DX;
					OutTileY = DY;
					return;
				}
			}
		}
	}
}

void AFactoryGameMode::PostLogin(APlayerController* NewPlayer)
{
	Super::PostLogin(NewPlayer);

	if (NewPlayer == nullptr)
	{
		return;
	}

	// S14：玩家是 ACharacter（胶囊半高 96）。出生点选在没有机器/管道的地块，
	// 离地 400 cm 让角色落地（远低于 1000 cm/s 首个坠落伤害档）。
	int32 SpawnTileX = 0;
	int32 SpawnTileY = 0;
	FindFreeSpawnTile(SpawnTileX, SpawnTileY);
	const float SpawnGround = GroundHeightAtTile(SpawnTileX, SpawnTileY);
	const FVector SpawnLocation(static_cast<float>(SpawnTileX) * 100.0f + 50.0f,
	                            static_cast<float>(SpawnTileY) * 100.0f + 50.0f,
	                            SpawnGround + SpawnHeightAboveGroundCm);

	const USimSubsystem* Sim = USimSubsystem::Get(this);
	// S17：默认开局先用地图里的 PlayerStart（随后 StartPlaySession 把玩家传到种子锚点）；-s5 等调试入口
	// 保持旧行为（自由地块出生），否则 S14 的固定 (0,0) 物理测试会先站在
	// PlayerStart 的地块上、再用错误的 ground 传送到原点。
	// PostLogin 可能早于 GameMode::BeginPlay，所以这里按命令行判定，而不是读 Sim 状态。
	const bool bDebugSpawnMode =
	    FParse::Param(FCommandLine::Get(), TEXT("s5"));
	const bool bUsePlayerStart = !bDebugSpawnMode;

	if (NewPlayer->GetPawn() == nullptr)
	{
		// S18：战役/默认开局必须真的落在 L_World 的 PlayerStart 上（并 Possess），
		// 不能因为 pawn 尚未生成就悄悄退回原点自由出生。
		if (bUsePlayerStart)
		{
			AActor* StartSpot = FindPlayerStart(NewPlayer);
			if (StartSpot != nullptr)
			{
				RestartPlayerAtPlayerStart(NewPlayer, StartSpot);
				UE_LOG(LogWorldGameMode, Display,
				       TEXT("[S18][FLOW] spawned at PlayerStart: spot=%s pawn=%s"),
				       *StartSpot->GetName(),
				       NewPlayer->GetPawn() != nullptr ? *NewPlayer->GetPawn()->GetName()
				                                       : TEXT("none"));
			}
			else
			{
				UE_LOG(LogWorldGameMode, Warning,
				       TEXT("[S18][FLOW] no PlayerStart found; falling back to free spawn"));
				RestartPlayerAtTransform(NewPlayer, FTransform(FRotator::ZeroRotator, SpawnLocation));
			}
		}
		else
		{
			RestartPlayerAtTransform(NewPlayer, FTransform(FRotator::ZeroRotator, SpawnLocation));
		}
	}
	else if (APawn* ExistingPawn = NewPlayer->GetPawn())
	{
		const FVector Location = ExistingPawn->GetActorLocation();
		const int32 PawnTileX = FMath::FloorToInt(Location.X / 100.0f);
		const int32 PawnTileY = FMath::FloorToInt(Location.Y / 100.0f);
		bool bOccupied = false;
		if (Sim != nullptr)
		{
			bOccupied = Sim->IsRuntimeReady() && Sim->GetRuntime().GetWorld().IsTileOccupied(PawnTileX, PawnTileY);
		}
		const float PawnGround = GroundHeightAtTile(PawnTileX, PawnTileY);
		// S14：原版飞行 Pawn 不会掉进地形；换成 Character 后必须保证出生点在地面之上，
		// 且不落在机器/管道碰撞盒里（默认 S5 布局的原点就有机器）。
		if (!bUsePlayerStart || Location.Z < PawnGround + 50.0f || bOccupied)
		{
			ExistingPawn->SetActorLocation(SpawnLocation);
			UE_LOG(LogWorldGameMode, Display,
			       TEXT("[S14] player pawn moved to free spawn (was tile=(%d,%d) z=%.0f occupied=%d "
			            "playerStart=%d)"),
			       PawnTileX, PawnTileY, Location.Z, bOccupied ? 1 : 0, bUsePlayerStart ? 1 : 0);
		}
	}

	UE_LOG(LogWorldGameMode, Display,
	       TEXT("[S5] player logged in: pawn=%s spawnTile=(%d,%d) loc=(%.0f,%.0f,%.0f)"),
	       NewPlayer->GetPawn() != nullptr ? *NewPlayer->GetPawn()->GetName() : TEXT("none"), SpawnTileX,
	       SpawnTileY, SpawnLocation.X, SpawnLocation.Y, SpawnLocation.Z);

	// S18：用户反馈「第一人称不能动/鼠标没反应」首先要能证明玩家真的被 Possess 了。
	if (APawn* PossessedPawn = NewPlayer->GetPawn())
	{
		const FVector PawnLocation = PossessedPawn->GetActorLocation();
		UE_LOG(LogWorldGameMode, Display,
		       TEXT("[S18][INPUT] possessed=1 pawn=%s controller=%s playerStart=%d "
		            "loc=(%.0f,%.0f,%.0f) yaw=%.0f"),
		       *PossessedPawn->GetName(), *NewPlayer->GetName(), bUsePlayerStart ? 1 : 0,
		       PawnLocation.X, PawnLocation.Y, PawnLocation.Z,
		       PossessedPawn->GetActorRotation().Yaw);
	}
	else
	{
		UE_LOG(LogWorldGameMode, Error,
		       TEXT("[S18][INPUT] possessed=0 pawn=none controller=%s - input will not work"),
		       *NewPlayer->GetName());
	}
}
