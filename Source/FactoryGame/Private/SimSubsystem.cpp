// world - S5 UE 接入：模拟子系统实现。
#include "SimSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "FactoryAudio.h"
#include "GameFramework/Character.h"
#include "Camera/PlayerCameraManager.h"
#include "InputCoreTypes.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Stats/Stats.h"
#include "WorldClockSubsystem.h"

#include "Async/Async.h"
#include "FactorySave/Core/SaveFormat.h"
#include "FactorySave/Core/SaveWriter.h"
#include "FactorySim/Core/World/SeededAnchor.h"
#include "FactoryGame/Core/S8/StartingKit.h"
#include "HAL/PlatformTime.h"
#include "Misc/DateTime.h"

#include <filesystem>
#include <string>
#include <utility>

DEFINE_LOG_CATEGORY_STATIC(LogWorldSim, Log, All);

namespace
{

/** 世界种子：默认每次启动随机（熵 = 周期计数 ^ UTC 刻度）；-worldseed=<n> 钉死（复现/测试用）。 */
std::uint32_t ResolveWorldSeed()
{
	int32 SeedValue = 0;
	if (FParse::Value(FCommandLine::Get(), TEXT("worldseed="), SeedValue) && SeedValue != 0)
	{
		const std::uint32_t Value = static_cast<std::uint32_t>(SeedValue) & 0x7FFFFFFFu;
		return Value == 0 ? 1u : Value;
	}
	const std::uint64_t Entropy = static_cast<std::uint64_t>(FPlatformTime::Cycles64()) ^
								  static_cast<std::uint64_t>(FDateTime::UtcNow().GetTicks());
	return World::Game::RandomWorldSeed(Entropy);
}

// S9.6：玩家坠落兜底。地形按 64 m 分块流式生成，碰撞体可能还没就绪；
// 地面高度以模拟的 Runtime.GroundHeightCm 为准（与出生点落位同一个权威口径）。
TAutoConsoleVariable<float> CVarSimFallThreshold(
	TEXT("world.sim.fallthreshold"), 400.0f,
	TEXT("S9.6: 玩家低于权威地面高度超过这个厘米数就判定为坠落并救回地表（默认 400）。"),
	ECVF_Default);

// turn 39: interactive water - the pawn switches to MOVE_Swimming under the sea surface.
static TAutoConsoleVariable<int32> CVarSimSwim(
    TEXT("world.sim.swim"), 1,
    TEXT("turn 39: 1 = the player swims below the water surface, 0 = water is decorative only."),
    ECVF_Default);

namespace
{
constexpr float SwimSurfaceSlackCm = 30.0f;
constexpr float SwimBuoyancyCmPerSec2 = 620.0f;
}

TAutoConsoleVariable<int32> CVarSimFallRescue(
	TEXT("world.sim.fallrescue"), 1,
	TEXT("S9.6: 1=开启坠落兜底（默认），0=关闭（A/B 对比用）。"),
	ECVF_Default);

// S45：固定大地图硬边界。world.terrain.bounds=0 关掉；boundscm 是半边长（cm），默认 403200。
TAutoConsoleVariable<int32> CVarTerrainBounds(
	TEXT("world.terrain.bounds"), 1,
	TEXT("S45: 1=把玩家 XY 夹在固定大地图边界内（默认），0=关闭（无限地形/A-B 对比用）。"),
	ECVF_Default);

// S45：固定大地图的半边长（cm）。默认 403200 = 玩家被夹在 +-403200 cm（8.064 km 见方）以内。
TAutoConsoleVariable<float> CVarTerrainBoundsCm(
	TEXT("world.terrain.boundscm"), 403200.0f,
	TEXT("S45: 固定大地图半边长（cm），默认 403200，即把玩家 XY 夹到 +-403200 cm 以内。"),
	ECVF_Default);

/** S45：边界夹取日志节流（离上次打印不足 1 s 就不重复刷）。 */
double TerrainBoundsLastLogTime = -1000.0;

/** 与 TeleportPlayerToPlaySpawn 的落位余量保持一致（cm）。 */
constexpr float FallRescueSpawnMarginCm = 300.0f;

/** 掉出世界底板的兜底线（cm）：低于它一律算坠落。 */
constexpr float FallRescueWorldFloorZ = -100000.0f;

} // namespace

USimSubsystem::USimSubsystem() = default;

bool USimSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	// 只在真正跑游戏的世界里开模拟：编辑器视口 / 预览 / 缩略图世界都不建。
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void USimSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	Runtime.Initialize(ResolveWorldSeed());
	bRuntimeReady = true;
	SetupS7World();

	UE_LOG(LogWorldSim, Display,
	       TEXT("[S5] SimSubsystem initialized: seed=%u map=%s worldType=%d"),
	       Runtime.GetSeed(), *GetWorld()->GetMapName(), static_cast<int32>(GetWorld()->WorldType));
}

void USimSubsystem::Deinitialize()
{
	FlushBackgroundSave();
	if (bRuntimeReady)
	{
		Runtime.SetPostStepHook(nullptr);
		Runtime.GetWorld().SetMinerOreProvider(nullptr);
		BuildSystem.reset();
		OreField.Clear();
		Runtime.Shutdown();
		bRuntimeReady = false;
	}
	Super::Deinitialize();
}

void USimSubsystem::SetupS7World()
{
	// 地形/世界可能刚被重建（Initialize/Reset/读档），S7 的引用必须重新绑定：
	// FSimRuntime::GetTerrain() 返回 optional 里的对象，emplace 后旧引用会悬空。
	OreField.Initialize(Runtime.GetTerrain(), Runtime.GetSeed());
	Runtime.GetWorld().SetMinerOreProvider(&OreField);

	BuildSystem = std::make_unique<World::Game::FBuildSystem>(
	    Runtime.GetWorld(), Runtime.GetTerrain(), Runtime.GetInventory(), OreField);
	BuildSystem->SetStepHook([this]() { return Runtime.StepFixed(1); });

	PowerModel = World::Game::FPowerOverlayModel{};

	SetupS8World();

	UE_LOG(LogWorldSim, Display,
	       TEXT("[S7] world services ready: seed=%u serial=%u ore=%s"),
	       Runtime.GetSeed(), Runtime.GetWorldSerial(),
	       UTF8_TO_TCHAR(OreField.FormatSummary().c_str()));
}

void USimSubsystem::SetupS8World()
{
	if (!bRuntimeReady)
	{
		return;
	}

	// 世界重建/读档后：敌人清空、研究缓存重置、生存状态从 S4 的 Player 恢复。
	Combat.Clear();
	Research.Reset();
	Survival.SetFromSaved(Runtime.GetPlayer().Health, Runtime.GetPlayer().Power);
	bPendingDeathEvent = false;
	bSimTickPaused = false;

	// 科技门：建造幽灵/建造命令都先问这里（默认开；S7 回归会话关掉）。
	if (BuildSystem)
	{
		BuildSystem->SetBuildGate(
		    [this](std::uint16_t RecipeId, std::uint16_t ItemId, std::string* OutReason)
		    {
			    if (!bTechGateEnabled)
			    {
				    return true;
			    }
			    (void)RecipeId;
			    if (World::Game::IsBuildItemUnlocked(Runtime.GetWorld(), ItemId))
			    {
				    return true;
			    }
			    if (OutReason != nullptr)
			    {
				    *OutReason = World::Game::BuildLockReason(Runtime.GetWorld(), ItemId);
			    }
			    return false;
		    });
	}

	// 每个固定步之后跑 S8 的研究提示/敌人/护盾（压测时 SetS8TickEnabled(false)）。
	Runtime.SetPostStepHook([this](int Steps) { TickS8(Steps); });

	UE_LOG(LogWorldSim, Display,
	       TEXT("[S8] P1 services ready: techGate=%d s8Tick=%d research=%s"),
	       bTechGateEnabled ? 1 : 0, bS8TickEnabled ? 1 : 0,
	       UTF8_TO_TCHAR(World::Game::FormatTechStatus(Runtime.GetWorld()).c_str()));
}

void USimSubsystem::TickS8(int32 Steps)
{
	if (!bRuntimeReady)
	{
		return;
	}

	if (!bS8TickEnabled || Steps <= 0)
	{
		return;
	}

	const World::Sim::SimWorld& World = Runtime.GetWorld();
	const bool bIdle = Combat.GetAliveCount() == 0 &&
	                   Survival.GetPower() >= World::Game::FPlayerSurvival::MaxPower &&
	                   Survival.GetHealth() >= World::Game::FPlayerSurvival::MaxHealth;
	if (bIdle)
	{
		for (const std::string& Line : Research.PollUnlocks(World))
		{
			PushToast(UTF8_TO_TCHAR(Line.c_str()));
			FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Research); // S31: research finished
		}
		return;
	}

	// world.step 这类显式命令可能一次推进几百步；战斗/生存要逐步跟上，
	// 只对异常大的值做上限保护（正常帧泵最多 3 步）。
	const int32 TickCount = FMath::Clamp(Steps, 1, 1000);
	const std::int32_t PlayerXMilli =
	    Runtime.GetPlayer().TileX * 1000 + static_cast<std::int32_t>(Runtime.GetPlayer().SubTileXMilli);
	const std::int32_t PlayerYMilli =
	    Runtime.GetPlayer().TileY * 1000 + static_cast<std::int32_t>(Runtime.GetPlayer().SubTileYMilli);
	for (int32 Index = 0; Index < TickCount; ++Index)
	{
		Survival.Tick(World, Runtime.GetPlayer().TileX, Runtime.GetPlayer().TileY);
		Combat.Tick(Runtime.GetWorld(), 1, Survival, PlayerXMilli, PlayerYMilli);
		if (Survival.IsDead())
		{
			// S14：不在 World.Step 的循环里读档。置一次死亡事件，由状态机
			// （UFactoryGameFlow）进入 GameOver → 0.5 s 黑屏 → 自动读 Auto 槽。
			if (!bPendingDeathEvent.exchange(true))
			{
				PushToast(TEXT("生命耗尽 —— GameOver，正在准备读取自动存档"));
				UE_LOG(LogWorldSim, Display, TEXT("[S14][DEATH] player health reached 0 at tick=%llu"),
				       static_cast<unsigned long long>(World.Tick()));
			}
			break;
		}
	}
	for (const std::string& Line : Research.PollUnlocks(World))
	{
		PushToast(UTF8_TO_TCHAR(Line.c_str()));
		FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Research); // S31: research finished
	}
	SyncSurvivalToPlayer();
}

void USimSubsystem::PushToast(const FString& Text)
{
	if (Text.IsEmpty())
	{
		return;
	}
	PendingToasts.Add(Text);
	while (PendingToasts.Num() > 4)
	{
		PendingToasts.RemoveAt(0);
	}
	UE_LOG(LogWorldSim, Display, TEXT("[S8] %s"), *Text);
}

bool USimSubsystem::ConsumeToast(FString& OutText)
{
	if (PendingToasts.Num() == 0)
	{
		return false;
	}
	OutText = PendingToasts[0];
	PendingToasts.RemoveAt(0);
	return true;
}

const World::Game::FPowerOverlayData& USimSubsystem::RefreshPowerOverlay()
{
	if (!bRuntimeReady)
	{
		return PowerModel.GetData();
	}
	// 大世界（压测）不做可视化重建：节点是给玩家看的，不是模拟的一部分。
	// 注意：HUD 的断电警告也读这份数据，所以不依赖 AFactoryPowerOverlay 是否生成。
	if (Runtime.GetWorld().GetStats().MachineCount <= 1500)
	{
		PowerModel.Rebuild(Runtime.GetWorld(), [this](std::int32_t X, std::int32_t Y)
		                   { return static_cast<float>(Runtime.GroundHeightCm(X, Y)); });
	}
	return PowerModel.GetData();
}

void USimSubsystem::GiveS7StartingKit()
{
	World::Game::GiveS7StartingKit(Runtime.GetInventory());
	Runtime.SyncPlayerFromInventory();
	UE_LOG(LogWorldSim, Display, TEXT("[S7] starting kit: %s"),
	       UTF8_TO_TCHAR(Runtime.GetInventory().FormatSummary().c_str()));
}

void USimSubsystem::StartS7Session()
{
	ResetSimulation(static_cast<int32>(Runtime.GetSeed()));
	// S7 回归：全开放建造，不启用 S8 科技门/敌人。
	bTechGateEnabled = false;
	bS8TickEnabled = true;
	Combat.Clear();
	Survival.Reset();
	SyncSurvivalToPlayer();
	GiveS7StartingKit();
	RefreshPowerOverlay();
	UE_LOG(LogWorldSim, Display, TEXT("[S7] S7 session started (clean world + starting kit)"));
}

// ---------------------------------------------------------------------------
// 开局入口（S43：只剩种子随机生成的 Clean 世界）
// ---------------------------------------------------------------------------

void USimSubsystem::StartPlaySession()
{
	ResetSimulation(static_cast<int32>(Runtime.GetSeed()));
	bTechGateEnabled = true;
	bS8TickEnabled = true;
	bPlayTeleportPending = false;

	// 起始知识：InitializeP1 内部已授予 3 个起始科技（采矿/熔炉/组装/传送带/箱子/发电机/电线杆/研究所开局可造）。
	Research.InitializeP1(Runtime.GetWorld());
	World::Game::GiveP1StartingKit(Runtime.GetInventory());
	Runtime.SyncPlayerFromInventory();

	Survival.Reset();
	SyncSurvivalToPlayer();
	Combat.Clear();
	Combat.SetSeed(Runtime.GetSeed() ^ 0x53423831u);

	// 开局锚点 = 种子决定的平原地块；找不到时退回固定退路（固定退路，保持行为不变）。
	int32 AnchorX = World::Game::kSeededFallbackTileX;
	int32 AnchorY = World::Game::kSeededFallbackTileY;
	const bool bSeeded = GetSpawnAnchorTile(AnchorX, AnchorY);
	UE_LOG(LogWorldSim, Display, TEXT("[SEED] scenario=clean anchor=(%d,%d) seeded=%d seed=%u"),
		   AnchorX, AnchorY, bSeeded ? 1 : 0, Runtime.GetSeed());

	// 出生点 = 锚点本身，朝向 90（与删除前 Clean 的默认朝向一致）。
	PlaySpawnTileX = AnchorX;
	PlaySpawnTileY = AnchorY;
	PlaySpawnYaw = 90;

	// 吃掉一次解锁快照：起始科技不应在开局弹 RESEARCHED toast。
	(void)Research.PollUnlocks(Runtime.GetWorld());

	// 玩家落位：GameMode 可能还没 spawn Pawn，Tick 会继续重试。
	bPlayTeleportPending = true;
	TeleportPlayerToPlaySpawn();

	SetWelcomeHint(TEXT("CLEAN START - BUILD YOUR OWN FACTORY\nWASD move  V build cam  1-8 build  E inventory  R rotate  X demolish\nRMB interact/feed  Q drop  F recipe  T research  K save  L load  Esc close"));
	PushToast(TEXT("CLEAN READY - V build cam, Tab inventory, K/L save/load"));
	UE_LOG(LogWorldSim, Display, TEXT("[S9.5] play session started: %s"), *GetPlayStatusText());
}

FString USimSubsystem::GetPlayStatusText() const
{
	return FString::Printf(
		TEXT("mode=CLEAN machines=%d belts=%d power=%d%% spawn=(%d,%d yaw %d)"),
		GetMachineCount(), GetBeltCount(), GetPowerSupplyPercent(), PlaySpawnTileX, PlaySpawnTileY,
		PlaySpawnYaw);
}

bool USimSubsystem::TeleportPlayerToPlaySpawn()
{
	if (!bRuntimeReady)
	{
		return false;
	}
	UWorld* World = GetWorld();
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn == nullptr)
	{
		return false;
	}
	const float X = static_cast<float>(PlaySpawnTileX) * 100.0f + 50.0f;
	const float Y = static_cast<float>(PlaySpawnTileY) * 100.0f + 50.0f;
	// v8 (S49d/S49e): the simulated ground and the rendered terrain must come from the same
	// erosion state, otherwise the pawn is placed metres away from the visible surface and the
	// preflight selfcheck never sees it settle. Warm the 3x3 macro tiles around spawn first.
	const World::WorldGen::TerrainGenerator& SpawnTerrain = Runtime.GetTerrain();
	constexpr double MacroCellCm = 204800.0; // 2048 m, same macro grid the erosion cache uses
	const int32 SpawnMacroX = static_cast<int32>(
	    std::floor((static_cast<double>(PlaySpawnTileX) * 100.0) / MacroCellCm));
	const int32 SpawnMacroY = static_cast<int32>(
	    std::floor((static_cast<double>(PlaySpawnTileY) * 100.0) / MacroCellCm));
	// turn 42: the old call warmed the full 3x3 synchronously (9 x ~3.1 s = ~28 s of a single
	// frozen frame at newgame). Only the macro tile UNDER the pawn is needed to place him on the
	// same ground the terrain build sees; the neighbours go to the async prefetch queue
	// (2 workers) and finish while the player looks around.
	if (!SpawnTerrain.IsErosionTileResident(SpawnMacroX, SpawnMacroY))
	{
		SpawnTerrain.PrefetchTile(SpawnMacroX, SpawnMacroY, /*bFront=*/true);
		const bool bWarm = SpawnTerrain.WaitForErosionTile(SpawnMacroX, SpawnMacroY, 6000.0);
		SpawnTerrain.PrefetchAround(SpawnMacroX, SpawnMacroY, 1);
		UE_LOG(LogWorldSim, Display,
		       TEXT("[S49e] spawn erosion warmup macro=(%d,%d) complete=%d "
		            "(centre only, neighbours async)"),
		       SpawnMacroX, SpawnMacroY, bWarm ? 1 : 0);
	}
	const float Ground = static_cast<float>(Runtime.GroundHeightCm(PlaySpawnTileX, PlaySpawnTileY));
	Pawn->SetActorLocation(FVector(X, Y, Ground + 300.0f));
	const FRotator Rotation(0.0f, static_cast<float>(PlaySpawnYaw), 0.0f);
	Pawn->SetActorRotation(Rotation);
	PC->SetControlRotation(Rotation);
	bPlayTeleportPending = false;
	UE_LOG(LogWorldSim, Display,
	       TEXT("[S9.5][PLAY] player placed at (%d,%d) yaw=%d world=(%.0f,%.0f,%.0f)"), PlaySpawnTileX,
	       PlaySpawnTileY, PlaySpawnYaw, X, Y, Ground + 300.0f);
	return true;
}

void USimSubsystem::SetWelcomeHint(const FString& Text)
{
	WelcomeHint = Text;
}

bool USimSubsystem::ConsumeWelcomeHint(FString& OutText)
{
	if (WelcomeHint.IsEmpty())
	{
		return false;
	}
	OutText = WelcomeHint;
	WelcomeHint.Reset();
	return true;
}

int32 USimSubsystem::SpawnEnemies(int32 Count, int32 TileX, int32 TileY, int32 Spread)
{
	if (!bRuntimeReady)
	{
		return 0;
	}
	const int32 Spawned = Combat.SpawnWave(Runtime.GetWorld(), FMath::Clamp(Count, 0, 64), TileX,
	                                       TileY, FMath::Clamp(Spread, 1, 12));
	UE_LOG(LogWorldSim, Display, TEXT("[S8] spawned %d/%d enemies near (%d,%d): %s"), Spawned,
	       Count, TileX, TileY, UTF8_TO_TCHAR(Combat.FormatSummary(Runtime.GetWorld()).c_str()));
	return Spawned;
}

bool USimSubsystem::StartResearchNext(FString& OutMessage)
{
	if (!bRuntimeReady)
	{
		OutMessage = TEXT("research failed: runtime not ready");
		return false;
	}
	std::string Error;
	if (!Research.StartNext(Runtime.GetWorld(), &Error))
	{
		OutMessage = UTF8_TO_TCHAR(Error.c_str());
		PushToast(FString::Printf(TEXT("RESEARCH: %s"), *OutMessage));
		FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Error); // S31: cannot start research
		return false;
	}
	Runtime.StepFixed(1); // 应用 StartResearch 命令
	FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Research); // S31: research started
	const std::uint16_t Current = Research.GetCurrentTech(Runtime.GetWorld());
	const World::Data::TechDef* Def = World::Sim::LookupTech(Current);
	OutMessage = FString::Printf(TEXT("research started: %s (%u pts)"),
	                             Def != nullptr ? UTF8_TO_TCHAR(std::string(Def->Key).c_str())
	                                            : TEXT("?"),
	                             static_cast<unsigned>(Def != nullptr ? Def->Cost : 0u));
	PushToast(OutMessage);
	return true;
}

bool USimSubsystem::StartResearchByKey(const FString& TechKey, FString& OutMessage)
{
	if (!bRuntimeReady)
	{
		OutMessage = TEXT("research failed: runtime not ready");
		return false;
	}
	const std::uint16_t TechId = World::Game::FindTechIdByKey(std::string(TCHAR_TO_UTF8(*TechKey)));
	if (TechId == World::Data::InvalidId)
	{
		OutMessage = FString::Printf(TEXT("unknown tech '%s'"), *TechKey);
		FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Error); // S31: unknown tech
		return false;
	}
	std::string Error;
	if (!Research.StartTech(Runtime.GetWorld(), TechId, &Error))
	{
		OutMessage = UTF8_TO_TCHAR(Error.c_str());
		PushToast(FString::Printf(TEXT("RESEARCH: %s"), *OutMessage));
		FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Error); // S31: cannot start research
		return false;
	}
	Runtime.StepFixed(1);
	FactoryAudio::PlayUi(GetWorld(), EFactoryUiSound::Research); // S31: research started
	const World::Data::TechDef* Def = World::Sim::LookupTech(TechId);
	OutMessage = FString::Printf(TEXT("research started: %s"),
	                             Def != nullptr ? UTF8_TO_TCHAR(std::string(Def->Key).c_str())
	                                            : TEXT("?"));
	PushToast(OutMessage);
	return true;
}

void USimSubsystem::CapturePlayerFromWorld()
{
	UWorld* World = GetWorld();
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn == nullptr)
	{
		return;
	}
	const FVector Location = Pawn->GetActorLocation();
	World::Game::FPlayerSnapshot& Player = Runtime.GetPlayer();
	Player.TileX = FMath::FloorToInt(Location.X / 100.0f);	Player.TileY = FMath::FloorToInt(Location.Y / 100.0f);
	const float LocalX = Location.X - static_cast<float>(Player.TileX) * 100.0f;
	const float LocalY = Location.Y - static_cast<float>(Player.TileY) * 100.0f;
	Player.SubTileXMilli = static_cast<std::uint16_t>(
	    FMath::Clamp(FMath::RoundToInt(LocalX), 0, 999));
	Player.SubTileYMilli = static_cast<std::uint16_t>(
	    FMath::Clamp(FMath::RoundToInt(LocalY), 0, 999));
	int32 Yaw = FMath::RoundToInt(Pawn->GetActorRotation().Yaw);
	Yaw = ((Yaw % 360) + 360) % 360;
	Player.YawDegrees = static_cast<std::uint16_t>(Yaw);
}

void USimSubsystem::RestorePlayerToWorld()
{
	UWorld* World = GetWorld();
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn == nullptr)
	{
		return;
	}
	const World::Game::FPlayerSnapshot& Player = Runtime.GetPlayer();
	const float X = static_cast<float>(Player.TileX) * 100.0f + Player.SubTileXMilli;
	const float Y = static_cast<float>(Player.TileY) * 100.0f + Player.SubTileYMilli;
	const float Ground = static_cast<float>(
	    Runtime.GroundHeightCm(Player.TileX, Player.TileY));
	Pawn->SetActorLocation(FVector(X, Y, Ground + 300.0f));
	Pawn->SetActorRotation(FRotator(0.0f, static_cast<float>(Player.YawDegrees), 0.0f));
}

void USimSubsystem::SyncSurvivalToPlayer()
{
	World::Game::FPlayerSnapshot& Player = Runtime.GetPlayer();
	Player.Health = static_cast<std::uint8_t>(
	    FMath::Clamp(Survival.GetHealth(), 0, World::Game::FPlayerSurvival::MaxHealth));
	Player.Power = static_cast<std::uint8_t>(
	    FMath::Clamp(Survival.GetPower(), 0, World::Game::FPlayerSurvival::MaxPower));
}

// ---------------------------------------------------------------------------
// S14：坠落伤害 / 自动存档
// ---------------------------------------------------------------------------

void USimSubsystem::ApplyFallDamage(int32 Damage, float ImpactSpeed)
{
	if (!bRuntimeReady || Damage <= 0 || Survival.IsDead())
	{
		return;
	}
	const int32 BeforeHealth = Survival.GetHealth();
	const int32 Power = Survival.GetPower();
	const int32 AfterHealth = FMath::Max(0, BeforeHealth - Damage);
	// S14：坠落直接扣生命（不扣护盾）。用现有 FPlayerSurvival 的 SetFromSaved 桥接，
	// 不改 Core 的敌人伤害/护盾规则（ApplyHit 仍按原逻辑走）。
	Survival.SetFromSaved(static_cast<std::uint8_t>(AfterHealth),
	                      static_cast<std::uint8_t>(FMath::Clamp(Power, 0, 255)));
	SyncSurvivalToPlayer();
	UE_LOG(LogWorldSim, Display,
	       TEXT("[S14][FALL] impact=%.0f cm/s damage=%d hp=%d->%d power=%d"),
	       ImpactSpeed, Damage, BeforeHealth, AfterHealth, Power);
	if (AfterHealth <= 0 && !bPendingDeathEvent.exchange(true))
	{
		UE_LOG(LogWorldSim, Display, TEXT("[S14][DEATH] fall damage reached 0 hp at tick=%llu"),
		       static_cast<unsigned long long>(Runtime.GetWorld().Tick()));
	}
}

bool USimSubsystem::RequestBackgroundAutoSave(FString& OutMessage)
{
	if (!bRuntimeReady)
	{
		OutMessage = TEXT("runtime not ready");
		return false;
	}
	if (bBackgroundSaveInFlight.exchange(true))
	{
		OutMessage = TEXT("background save already in flight");
		return false;
	}

	World::Save::SaveGame Game;
	std::string Error;
	if (!Runtime.BuildSaveGame("Auto.aur1", Game, &Error))
	{
		bBackgroundSaveInFlight = false;
		OutMessage = UTF8_TO_TCHAR(Error.empty() ? "BuildSaveGame failed" : Error.c_str());
		UE_LOG(LogWorldSim, Warning, TEXT("[S14][AUTOSAVE] build failed: %s"), *OutMessage);
		return false;
	}

	const std::string Path(TCHAR_TO_UTF8(*SaveSlotPath(TEXT("Auto"))));
	auto Outcome = std::make_shared<std::atomic<std::int32_t>>(0);
	BackgroundSaveOutcome = Outcome;
	const std::uint64_t SaveTick = Runtime.GetWorld().Tick();

	// 后台线程只碰纯数据 + S4 的 SaveWriter：写临时文件 → 原子替换 → 轮转备份（S4）。
	BackgroundSaveFuture = Async(
	    EAsyncExecution::ThreadPool,
	    [Game = std::move(Game), Path, Outcome, SaveTick]() mutable
	    {
		    const std::filesystem::path Target(Path);
		    std::error_code DirectoryError;
		    if (!Target.parent_path().empty())
		    {
			    std::filesystem::create_directories(Target.parent_path(), DirectoryError);
		    }
		    const World::Save::SaveIoResult Result = World::Save::SaveWriter::WriteFile(Target, Game);
		    Outcome->store(Result.bOk ? 1 : -1);
		    if (!Result.bOk)
		    {
			    UE_LOG(LogWorldSim, Error, TEXT("[S14][AUTOSAVE] background write failed: %s"),
			           UTF8_TO_TCHAR(Result.Error.empty() ? "unknown" : Result.Error.c_str()));
		    }
		    else
		    {
			    UE_LOG(LogWorldSim, Display,
			           TEXT("[S14][AUTOSAVE] background write done: tick=%llu path=%s tmp+atomic=1"),
			           static_cast<unsigned long long>(SaveTick), UTF8_TO_TCHAR(Path.c_str()));
		    }
	    });

	OutMessage = FString::Printf(TEXT("Auto tick=%llu started (background)"),
	                             static_cast<unsigned long long>(SaveTick));
	UE_LOG(LogWorldSim, Display, TEXT("[S14][AUTOSAVE] %s path=%s"), *OutMessage,
	       *SaveSlotPath(TEXT("Auto")));
	return true;
}

bool USimSubsystem::ConsumeBackgroundSaveResult(FString& OutDetail, bool& bOutOk)
{
	if (!BackgroundSaveFuture.IsValid() || !BackgroundSaveFuture.IsReady())
	{
		return false;
	}
	BackgroundSaveFuture.Reset();
	const std::int32_t Code =
	    BackgroundSaveOutcome != nullptr ? BackgroundSaveOutcome->load() : -2;
	BackgroundSaveOutcome.reset();
	bBackgroundSaveInFlight = false;
	++BackgroundSaveCompletions;

	bOutOk = Code == 1;
	OutDetail = bOutOk
	                ? FString::Printf(TEXT("Auto（tick %llu，后台写临时文件 + 原子替换）"),
	                                  static_cast<unsigned long long>(Runtime.GetWorld().Tick()))
	                : FString(TEXT("Auto（后台写盘失败，旧档保留）"));
	UE_LOG(LogWorldSim, Display, TEXT("[S14][AUTOSAVE] result: ok=%d %s"), bOutOk ? 1 : 0, *OutDetail);
	return true;
}

void USimSubsystem::FlushBackgroundSave()
{
	if (BackgroundSaveFuture.IsValid())
	{
		BackgroundSaveFuture.Wait();
		BackgroundSaveFuture.Reset();
	}
	if (BackgroundSaveOutcome != nullptr)
	{
		BackgroundSaveOutcome.reset();
	}
	bBackgroundSaveInFlight = false;
}

bool USimSubsystem::QuickSave(FString& OutMessage)
{
	if (!bRuntimeReady)
	{
		OutMessage = TEXT("QUICK SAVE FAILED: runtime not ready");
		return false;
	}
	CapturePlayerFromWorld();
	SyncSurvivalToPlayer();
	const bool bOk = SaveGameToSlot(TEXT("Quick"));
	OutMessage = bOk ? TEXT("QUICK SAVED (Quick.aur1)") : TEXT("QUICK SAVE FAILED");
	PushToast(OutMessage);
	return bOk;
}

bool USimSubsystem::QuickLoad(FString& OutMessage)
{
	if (!bRuntimeReady)
	{
		OutMessage = TEXT("QUICK LOAD FAILED: runtime not ready");
		return false;
	}
	const bool bOk = LoadGameFromSlot(TEXT("Quick"));
	if (bOk)
	{
		RestorePlayerToWorld();
		OutMessage = TEXT("QUICK LOADED (Quick.aur1)");
	}
	else
	{
		OutMessage = TEXT("QUICK LOAD FAILED: no Quick.aur1");
	}
	PushToast(OutMessage);
	return bOk;
}

int32 USimSubsystem::GetEnemyCount() const
{
	return Combat.GetAliveCount();
}

void USimSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	UE_LOG(LogWorldSim, Display, TEXT("[S5] simulation began play (tick=%llu)"),
	       static_cast<unsigned long long>(Runtime.GetWorld().Tick()));
}

// ---------------------------------------------------------------------------
// S9.6：坠落兜底——地形碰撞还没生成时把玩家拉回权威地表（不能一直往下掉）。
// ---------------------------------------------------------------------------

/** Turn 39: interactive water. Below the sea surface the pawn swims (and floats up a little);
 *  back above the surface it walks again. The level is the same SeaLevelCm the terrain uses. */
void USimSubsystem::TickWaterInteraction()
{
	if (CVarSimSwim.GetValueOnGameThread() == 0)
	{
		return;
	}
	UWorld* World = GetWorld();
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	ACharacter* Pawn = PC != nullptr ? Cast<ACharacter>(PC->GetPawn()) : nullptr;
	if (Pawn == nullptr)
	{
		return;
	}
	UCharacterMovementComponent* Move = Pawn->GetCharacterMovement();
	if (Move == nullptr)
	{
		return;
	}
	const World::WorldGen::TerrainSettings& Settings = Runtime.GetTerrain().GetSettings();
	const double SurfaceZ = static_cast<double>(Settings.SeaLevelCm);
	const double PawnZ = Pawn->GetActorLocation().Z;
	const float DeltaSeconds = static_cast<float>(Pawn->GetWorld()->GetDeltaSeconds());
	const bool bSubmerged = PawnZ < SurfaceZ - SwimSurfaceSlackCm;
	const bool bSwimming = Move->MovementMode == MOVE_Swimming;
	if (bSubmerged && !bSwimming)
	{
		Move->SetMovementMode(MOVE_Swimming);
		// turn 46: interactive water - a blue underwater tint the moment the head goes under
		if (PC->PlayerCameraManager != nullptr)
		{
			PC->PlayerCameraManager->StartCameraFade(0.0f, 0.42f, 0.35f,
			                                        FLinearColor(0.03f, 0.20f, 0.34f), false, true);
		}
		UE_LOG(LogWorldSim, Display, TEXT("[S9.7][SWIM] enter water z=%.0f surface=%.0f"), PawnZ, SurfaceZ);
	}
	else if (!bSubmerged && bSwimming && PawnZ > SurfaceZ)
	{
		Move->SetMovementMode(MOVE_Walking);
		if (PC->PlayerCameraManager != nullptr)
		{
			PC->PlayerCameraManager->StopCameraFade();
		}
		UE_LOG(LogWorldSim, Display, TEXT("[S9.7][SWIM] leave water z=%.0f surface=%.0f"), PawnZ, SurfaceZ);
	}
	if (bSubmerged)
	{
		FVector Velocity = Move->Velocity;
		// buoyancy: rises towards the surface, but only until it floats there
		const float DepthCm = static_cast<float>(SurfaceZ - PawnZ);
		if (DepthCm > 40.0f)
		{
			Velocity.Z += SwimBuoyancyCmPerSec2 * FMath::Clamp(DepthCm / 400.0f, 0.0f, 1.0f) * DeltaSeconds;
		}
		else
		{
			// floating at the surface: gentle bobbing instead of sinking
			const float Bob = FMath::Sin(static_cast<float>(World->GetTimeSeconds()) * 2.1f) * 6.0f;
			Velocity.Z = FMath::FInterpTo(Velocity.Z, Bob, DeltaSeconds, 3.0f);
		}
		// dive: hold crouch to swim down
		if (PC != nullptr && PC->IsInputKeyDown(EKeys::LeftControl))
		{
			Velocity.Z -= 340.0f * DeltaSeconds;
		}
		Move->Velocity = Velocity;
	}
}

bool USimSubsystem::TickFallRescue()
{
	// 运行时没就绪 / 开局还在等 Pawn 落位 / A/B 关掉兜底：都不插手。
	if (!bRuntimeReady || bPlayTeleportPending || CVarSimFallRescue.GetValueOnGameThread() == 0)
	{
		return false;
	}

	UWorld* World = GetWorld();
	APlayerController* PC = World != nullptr ? World->GetFirstPlayerController() : nullptr;
	APawn* Pawn = PC != nullptr ? PC->GetPawn() : nullptr;
	if (Pawn == nullptr)
	{
		return false;
	}

	const FVector Location = Pawn->GetActorLocation();
	// 和出生点落位相同的 100 cm 地块口径：FloorToInt(坐标 / 100)。
	const int32 TileX = FMath::FloorToInt(Location.X / 100.0f);
	const int32 TileY = FMath::FloorToInt(Location.Y / 100.0f);
	// GroundHeightCm 返回整数厘米（越界/未初始化返回 0），与 TeleportPlayerToPlaySpawn 同源。
	const float Ground = static_cast<float>(Runtime.GroundHeightCm(TileX, TileY));
	const float Threshold = FMath::Max(CVarSimFallThreshold.GetValueOnGameThread(), 0.0f);
	// 低于地面超过阈值算坠落；掉出世界底板（Z < -100000）无条件算坠落。
	const bool bBelowGround = Location.Z < Ground - Threshold;
	const bool bBelowWorldFloor = Location.Z < FallRescueWorldFloorZ;
	if (!bBelowGround && !bBelowWorldFloor)
	{
		return false;
	}

	// 与 TeleportPlayerToPlaySpawn 一致：地面高度 + 300 cm。
	Pawn->SetActorLocation(FVector(Location.X, Location.Y, Ground + FallRescueSpawnMarginCm));
	if (ACharacter* Character = Cast<ACharacter>(Pawn))
	{
		if (UCharacterMovementComponent* Movement = Character->GetCharacterMovement())
		{
			Movement->StopMovementImmediately();
		}
	}

	// 每秒最多一条告警；初值是很久以前，所以第一次坠落必定打印。
	if (World != nullptr && World->GetTimeSeconds() - FallRescueLastLogTime >= 1.0)
	{
		FallRescueLastLogTime = World->GetTimeSeconds();
		UE_LOG(LogWorldSim, Warning,
		       TEXT("[S9.6][FALL] rescued pawn z=%.0f ground=%.0f tile=(%d,%d)"), Location.Z,
		       static_cast<double>(Ground), TileX, TileY);
	}
	return true;
}

void USimSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (!bRuntimeReady)
	{
		return;
	}

	// S14：自动存档的后台写盘结果与暂停状态无关，先消费。
	{
		FString Detail;
		bool bSaveOk = false;
		if (ConsumeBackgroundSaveResult(Detail, bSaveOk))
		{
			PushToast(FString::Printf(TEXT("%s：%s"), bSaveOk ? TEXT("自动存档已写入") : TEXT("自动存档失败"),
			                          *Detail));
		}
	}

	// S14：暂停菜单（SetGamePaused）与状态机显式冻结（GameOver/Loading）都不推进模拟。
	if (bSimTickPaused || UGameplayStatics::IsGamePaused(this))
	{
		static int32 S14GateDebugCount = 0;
		if (S14GateDebugCount < 6)
		{
			++S14GateDebugCount;
			UE_LOG(LogWorldSim, Warning,
			       TEXT("[S14][DEBUG] sim tick gated: simPaused=%d gamePaused=%d dt=%.4f tick=%llu"),
			       bSimTickPaused ? 1 : 0, UGameplayStatics::IsGamePaused(this) ? 1 : 0, DeltaTime,
			       static_cast<unsigned long long>(Runtime.GetWorld().Tick()));
		}
		return;
	}

	// S9.5：场景出生点落位（BeginPlay 时 Pawn 可能还没 spawn，逐帧重试）。
	if (bPlayTeleportPending)
	{
		TeleportPlayerToPlaySpawn();
	}

	// S45：固定大地图硬边界——地形导出只覆盖 X/Y ∈ [-403200, +403200] cm，出界就没有地面了。
	// 每帧把本地玩家 Pawn 的 XY 夹回边界内；Z 不动，竖直方向交给 S9.6 的坠落兜底。
	if (CVarTerrainBounds.GetValueOnGameThread() != 0)
	{
		UWorld* BoundsWorld = GetWorld();
		APlayerController* BoundsPC =
			BoundsWorld != nullptr ? BoundsWorld->GetFirstPlayerController() : nullptr;
		APawn* BoundsPawn = BoundsPC != nullptr ? BoundsPC->GetPawn() : nullptr;
		if (BoundsPawn != nullptr && BoundsPawn->GetController() != nullptr &&
			BoundsPawn->GetController()->IsLocalPlayerController())
		{
			const float Limit = FMath::Max(1000.0f, (float)CVarTerrainBoundsCm.GetValueOnGameThread());
			const double LimitD = static_cast<double>(Limit);
			const FVector PawnLocation = BoundsPawn->GetActorLocation();
			const FVector Clamped(FMath::Clamp(PawnLocation.X, -LimitD, LimitD),
			                      FMath::Clamp(PawnLocation.Y, -LimitD, LimitD), PawnLocation.Z);
			if (!Clamped.Equals(PawnLocation, 0.0))
			{
				BoundsPawn->SetActorLocation(Clamped, false, nullptr, ETeleportType::TeleportPhysics);
				// 每秒最多一条日志；初值是很久以前，所以第一次越界必定打印。
				if (BoundsWorld->GetTimeSeconds() - TerrainBoundsLastLogTime >= 1.0)
				{
					TerrainBoundsLastLogTime = BoundsWorld->GetTimeSeconds();
					UE_LOG(LogTemp, Display, TEXT("[S45][BOUNDS] clamped pawn to %.0f,%.0f limit=%.0f"), Clamped.X, Clamped.Y, Limit);
				}
			}
		}
	}

	// 每帧把玩家位置写进 FSimRuntime::Player（存档/战斗/生存都用它）。
	CapturePlayerFromWorld();

	// S9.6：地形碰撞流式加载的空窗期把玩家兜住（地面高度以模拟为准）。
	TickFallRescue();

	// S9.7：可交互水体（潜到海平面以下自动进入游泳）
	TickWaterInteraction();

	// 卡顿/断点后不要一次补太多步：S3 的累加器本身也会限制每帧最多 3 步。
	constexpr float MaxFrameDeltaSeconds = 0.25f;
	const float ClampedDelta = FMath::Clamp(DeltaTime, 0.0f, MaxFrameDeltaSeconds);
	Runtime.PumpMilliseconds(static_cast<std::int64_t>(ClampedDelta * 1000.0f));

	// HUD 的供电警告需要最新的覆盖数据；没有 AFactoryPowerOverlay 时也按 0.25 s 刷新一次。
	PowerOverlayRefreshAccumulator += ClampedDelta;
	if (PowerOverlayRefreshAccumulator >= 0.25f)
	{
		PowerOverlayRefreshAccumulator = 0.0f;
		RefreshPowerOverlay();
	}
}

TStatId USimSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(USimSubsystem, STATGROUP_Tickables);
}

USimSubsystem* USimSubsystem::Get(const UObject* WorldContextObject)
{
	if (WorldContextObject == nullptr)
	{
		return nullptr;
	}
	const UWorld* World = GEngine != nullptr
	                          ? GEngine->GetWorldFromContextObject(WorldContextObject,
	                                                               EGetWorldErrorMode::ReturnNull)
	                          : nullptr;
	return World != nullptr ? World->GetSubsystem<USimSubsystem>() : nullptr;
}

int32 USimSubsystem::SpawnTestMachines(int32 Count, int32 OriginX, int32 OriginY)
{
	if (!bRuntimeReady)
	{
		return 0;
	}
	const World::Game::FSimRuntime::FSpawnReport Report = Runtime.SpawnTestLayout(Count, OriginX, OriginY);
	UE_LOG(LogWorldSim, Display,
	       TEXT("[S5] spawn test layout: requested=%d built=%d belts=%d rejected=%d origin=(%d,%d)"),
	       Report.Requested, Report.MachinesBuilt, Report.BeltsBuilt, Report.Rejected, Report.OriginX,
	       Report.OriginY);
	return Report.MachinesBuilt;
}

int32 USimSubsystem::StepSimulation(int32 Count)
{
	return bRuntimeReady ? Runtime.StepFixed(Count) : 0;
}

int32 USimSubsystem::ResetSimulation(int32 Seed)
{
	const std::uint32_t EffectiveSeed =
	    Seed > 0 ? static_cast<std::uint32_t>(Seed) : Runtime.GetSeed();
	Runtime.Initialize(EffectiveSeed);
	bRuntimeReady = true;
	SetupS7World();

	UE_LOG(LogWorldSim, Display, TEXT("[S6] simulation reset: seed=%u worldSerial=%u"),
	       Runtime.GetSeed(), Runtime.GetWorldSerial());
	return static_cast<int32>(Runtime.GetWorldSerial());
}

bool USimSubsystem::GetSpawnAnchorTile(int32& OutTileX, int32& OutTileY) const
{
	if (!bRuntimeReady)
	{
		return false;
	}
	const World::Game::FSeededAnchor Anchor =
		World::Game::FindSeededAnchor(Runtime.GetTerrain(), Runtime.GetSeed());
	if (!Anchor.bFound)
	{
		return false;
	}
	OutTileX = Anchor.TileX;
	OutTileY = Anchor.TileY;
	return true;
}

int32 USimSubsystem::StartNewWorld(int32 Seed)
{
	const std::uint32_t NewSeed =
		Seed > 0 ? static_cast<std::uint32_t>(Seed)
				 : World::Game::RandomWorldSeed(static_cast<std::uint64_t>(FPlatformTime::Cycles64()) ^
												static_cast<std::uint64_t>(FDateTime::UtcNow().GetTicks()));
	ResetSimulation(static_cast<int32>(NewSeed));
	UE_LOG(LogWorldSim, Display, TEXT("[SEED] new world: seed=%u"), Runtime.GetSeed());
	return static_cast<int32>(Runtime.GetSeed());
}

int32 USimSubsystem::GetMachineCount() const
{
	return static_cast<int32>(Runtime.GetWorld().GetStats().MachineCount);
}

int32 USimSubsystem::GetBeltCount() const
{
	return static_cast<int32>(Runtime.GetWorld().GetStats().BeltCount);
}

int32 USimSubsystem::GetPipeCount() const
{
	return static_cast<int32>(Runtime.GetWorld().GetStats().PipeCount);
}

int32 USimSubsystem::GetPowerSupplyPercent() const
{
	return static_cast<int32>(Runtime.GetWorld().GetStats().PowerSupplyPercent);
}

float USimSubsystem::GetPlayerHealth() const
{
	return static_cast<float>(Runtime.GetPlayer().Health);
}

FString USimSubsystem::SaveSlotPath(const FString& SlotName)
{
	const FString SafeName = SlotName.IsEmpty() ? TEXT("S5") : SlotName;
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("SaveGames"), SafeName + TEXT(".aur1"));
}

bool USimSubsystem::SaveGameToSlot(const FString& SlotName)
{
	if (!bRuntimeReady)
	{
		UE_LOG(LogWorldSim, Error, TEXT("[S5] save failed: runtime not initialized"));
		return false;
	}

	const FString Path = SaveSlotPath(SlotName);
	std::string Error;
	// S8：玩家位置/护盾先写进 Player；S7：背包是权威状态，写盘前紧凑进 Player。
	CapturePlayerFromWorld();
	SyncSurvivalToPlayer();
	Runtime.SyncPlayerFromInventory();
	if (!Runtime.SaveToFile(std::string(TCHAR_TO_UTF8(*Path)), &Error))
	{
		UE_LOG(LogWorldSim, Error, TEXT("[S5] save failed: %s (%s)"), *Path,
		       UTF8_TO_TCHAR(Error.c_str()));
		return false;
	}
	UE_LOG(LogWorldSim, Display, TEXT("[S5] saved %s"), *Path);
	return true;
}

bool USimSubsystem::LoadGameFromSlot(const FString& SlotName)
{
	const FString Path = SaveSlotPath(SlotName);
	std::string Error;
	if (!Runtime.LoadFromFile(std::string(TCHAR_TO_UTF8(*Path)), &Error))
	{
		UE_LOG(LogWorldSim, Error, TEXT("[S5] load failed: %s (%s)"), *Path,
		       UTF8_TO_TCHAR(Error.c_str()));
		return false;
	}

	bRuntimeReady = true;
	// 读档会换种子/地形：矿脉、建造系统、供电缓存必须按新世界重建。
	SetupS7World();
	// S8：读档后把玩家放回存档位置，敌人清空（SetupS8World 已做），护盾按存档恢复。
	RestorePlayerToWorld();
	UE_LOG(LogWorldSim, Display,
	       TEXT("[S5] loaded %s (ticks=%llu machines=%u belts=%u backupIndex=%d inventory=%s)"), *Path,
	       static_cast<unsigned long long>(Runtime.GetWorld().Tick()),
	       Runtime.GetWorld().GetStats().MachineCount, Runtime.GetWorld().GetStats().BeltCount,
	       Runtime.LastLoadBackupIndex(),
	       UTF8_TO_TCHAR(Runtime.GetInventory().FormatSummary().c_str()));
	UE_LOG(LogWorldSim, Display, TEXT("[S8] loaded player: %s"),
	       UTF8_TO_TCHAR(Survival.FormatSummary().c_str()));
	return true;
}
