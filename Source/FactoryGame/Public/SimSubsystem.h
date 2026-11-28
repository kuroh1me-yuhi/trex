// world - S5 UE 接入：模拟子系统（UWorldSubsystem）。
//
// 生命周期跟着 UWorld 走：
//   - Initialize：创建 FSimRuntime（SimWorld + TerrainGenerator + 存档读写）；
//   - Tick：每帧把经过时间喂给运行时的整数微秒累加器，内部固定 100 ms 一步；
//   - Deinitialize：关闭运行时。
//
// 这里是 S3/S4 的 Core 与 UE 之间唯一的"接线处"：Core 不知道 UE 存在，
// 表现层（FactoryWorldView / HUD）只通过本子系统读快照、下命令。
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "FactoryGame/Core/S7/BuildSystem.h"
#include "FactoryGame/Core/S7/OreField.h"
#include "FactoryGame/Core/S7/PowerOverlayModel.h"
#include "FactoryGame/Core/S8/Combat.h"
#include "FactoryGame/Core/S8/Research.h"
#include "FactoryGame/Core/S8/TechSlice.h"
#include "SimRuntime.h"

#include "Async/Future.h"

#include <atomic>
#include <future>
#include <memory>

#include "SimSubsystem.generated.h"

/**
 * 游戏世界里的模拟泵。放在 FactoryGame 而不是 FactorySim，是因为它同时要用
 * FactorySim（S3 核心）和 FactorySave（S4 存档），而 FactorySave 已经依赖
 * FactorySim，塞进 FactorySim 会形成模块循环依赖。
 */
UCLASS()
class FACTORYGAME_API USimSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	USimSubsystem();

	// ---- UWorldSubsystem ----
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	// ---- FTickableGameObject ----
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** 便捷取法；世界没有该子系统时返回 nullptr。 */
	static USimSubsystem* Get(const UObject* WorldContextObject);

	World::Game::FSimRuntime& GetRuntime() { return Runtime; }
	const World::Game::FSimRuntime& GetRuntime() const { return Runtime; }

	// ---- 给 GameMode / 控制台命令 / 蓝图 ----

	/** 生成 Count 台测试机器 + 一条传送带，返回实际建成的机器数。 */
	UFUNCTION(BlueprintCallable, Category = "World|Sim")
	int32 SpawnTestMachines(int32 Count, int32 OriginX = 0, int32 OriginY = 0);

	/** 直接跑 Count 个固定步（测试/压测用）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Sim")
	int32 StepSimulation(int32 Count);

	// ---- 模拟重置------------------------------------------------

	/** 重置模拟世界（等价于换种子开新档）；返回新的世界序号。 */
	int32 ResetSimulation(int32 Seed = 0);


	UFUNCTION(BlueprintCallable, Category = "World|Sim")
	int32 GetMachineCount() const;

	UFUNCTION(BlueprintCallable, Category = "World|Sim")
	int32 GetBeltCount() const;

	/// S13.3：存活管道节点数（HUD/日志/压测用）。
	UFUNCTION(BlueprintCallable, Category = "World|Sim")
	int32 GetPipeCount() const;

	/** 当前最低供电百分比（0..100）；S3 的 PowerSummary 派生值。 */
	UFUNCTION(BlueprintCallable, Category = "World|Sim")
	int32 GetPowerSupplyPercent() const;

	/** Saved/SaveGames/<Slot>.aur1；三份备份由 S4 自动轮转。 */
	UFUNCTION(BlueprintCallable, Category = "World|Sim")
	bool SaveGameToSlot(const FString& SlotName);

	UFUNCTION(BlueprintCallable, Category = "World|Sim")
	bool LoadGameFromSlot(const FString& SlotName);

	/** S5 占位玩家状态（S7 接管背包/建造后换成真正的玩家组件）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Sim")
	float GetPlayerHealth() const;

	// ---- S7 建造与采矿 ---------------------------------------------------

	/** 18 格背包（快捷栏 9 + 背包 9）；S7 起是玩家物品的唯一权威。 */
	World::Game::FInventory& GetInventory() { return Runtime.GetInventory(); }
	const World::Game::FInventory& GetInventory() const { return Runtime.GetInventory(); }

	/** S2 矿脉 + S3 采矿机接口的持有者。 */
	World::Game::FOreField& GetOreField() { return OreField; }
	const World::Game::FOreField& GetOreField() const { return OreField; }

	/** 建造系统；世界还没准备好时返回 nullptr。 */
	World::Game::FBuildSystem* GetBuildSystem() { return BuildSystem.get(); }
	const World::Game::FBuildSystem* GetBuildSystem() const { return BuildSystem.get(); }

	/** 电网可视化数据（按需刷新；不参与模拟）。 */
	World::Game::FPowerOverlayModel& GetPowerModel() { return PowerModel; }
	const World::Game::FPowerOverlayModel& GetPowerModel() const { return PowerModel; }
	const World::Game::FPowerOverlayData& RefreshPowerOverlay();

	/** 开关自动刷新（机器很多时可关掉：5000 台机器不需要每次重算可视化）。 */
	void SetPowerOverlayEnabled(bool bEnabled) { bPowerOverlayEnabled = bEnabled; }
	bool IsPowerOverlayEnabled() const { return bPowerOverlayEnabled; }

	/** 给玩家一套 S7 起始物资（够建一条完整产线）。 */
	void GiveS7StartingKit();

	/**
	 * 开一局 S7：重置模拟（同种子）+ 发起始物资。
	 * S14 验收基线（world.s14test）走这里，保证开局干净。
	 */
	void StartS7Session();

	bool IsRuntimeReady() const { return bRuntimeReady; }

	// ---- S8 P1 内容闭环 ---------------------------------------------------

	World::Game::FResearchModel& GetResearch() { return Research; }
	const World::Game::FResearchModel& GetResearch() const { return Research; }

	World::Game::FCombatModel& GetCombat() { return Combat; }
	const World::Game::FCombatModel& GetCombat() const { return Combat; }

	World::Game::FPlayerSurvival& GetSurvival() { return Survival; }
	const World::Game::FPlayerSurvival& GetSurvival() const { return Survival; }

	/** 科技门开关：S7 回归会话关掉，正常开局开。 */
	void SetTechGateEnabled(bool bEnabled) { bTechGateEnabled = bEnabled; }
	bool IsTechGateEnabled() const { return bTechGateEnabled; }

	/** 战斗/生存每 tick 逻辑开关：测试可关掉，避免干扰 P0 基线。 */
	void SetS8TickEnabled(bool bEnabled) { bS8TickEnabled = bEnabled; }
	bool IsS8TickEnabled() const { return bS8TickEnabled; }

	/** 在指定地块附近生成 Count 个敌人（HUD/控制台/自测用）。 */
	int32 SpawnEnemies(int32 Count, int32 TileX = 12, int32 TileY = 12, int32 Spread = 4);

	/** 选一个 P1 科技开始研究（next / 具体 key）。返回是否入队成功。 */
	bool StartResearchNext(FString& OutMessage);
	bool StartResearchByKey(const FString& TechKey, FString& OutMessage);

	/** 玩家位置/生存状态 ↔ FSimRuntime::Player（存档前采集，读档后还原）。 */
	void CapturePlayerFromWorld();
	void RestorePlayerToWorld();
	void SyncSurvivalToPlayer();

	/** K/L：Saved/SaveGames/Quick.aur1。返回给 HUD 的提示文本。 */
	bool QuickSave(FString& OutMessage);
	bool QuickLoad(FString& OutMessage);

	int32 GetEnemyCount() const;
	bool IsPlayerDead() const { return Survival.IsDead(); }

	// ---- S14：玩家运行逻辑（坠落伤害 / 状态机 / 自动存档）---------------

	/** 状态机在 GameOver/Loading 期间显式冻结模拟；暂停菜单仍用 SetGamePaused。 */
	void SetSimTickPaused(bool bPaused) { bSimTickPaused = bPaused; }
	bool IsSimTickPaused() const { return bSimTickPaused; }

	/**
	 * 坠落伤害：直接扣生命（不扣护盾），走 S8 的 FPlayerSurvival 现有状态。
	 * 不修改 Core 的伤害判定（敌人/护盾仍走 ApplyHit）。
	 */
	void ApplyFallDamage(int32 Damage, float ImpactSpeed);

	/** 取走一次「玩家死亡」事件（状态机据此进入 GameOver）。 */
	bool ConsumePlayerDeathEvent() { return bPendingDeathEvent.exchange(false); }

	/**
	 * S14 自动存档：在游戏线程组装 SaveGame，后台线程调用 S4 的
	 * SaveWriter::WriteFile（临时文件 + 原子替换 + 备份轮转），不阻塞帧。
	 * 返回 false 表示没有开始（未初始化 / 已有后台写盘在飞 / 组装失败）。
	 */
	bool RequestBackgroundAutoSave(FString& OutMessage);
	/** 后台写盘完成后取结果（Tick 里调用）。返回 true 表示本次取走了一条结果。 */
	bool ConsumeBackgroundSaveResult(FString& OutDetail, bool& bOutOk);
	bool IsBackgroundSaveInFlight() const { return bBackgroundSaveInFlight.load(); }
	int32 GetBackgroundSaveCompletions() const { return BackgroundSaveCompletions; }
	/** 关闭/退出前等待后台写盘结束（避免半截文件）。 */
	void FlushBackgroundSave();

	/** 供 HUD 消费的短提示（研究完成/解锁/破盾/死亡等）。 */
	void PushToast(const FString& Text);
	bool ConsumeToast(FString& OutText);

	// ---- 开局入口（S43：只剩种子随机生成的 Clean 世界）-----------------

	/** 开一局 Clean：重置世界 → 起始知识/物资 → 玩家落在种子锚点。菜单「新游戏」与 world.newgame 都走这里。 */
	void StartPlaySession();

	/** 开局落点（种子锚点）：取景/截图工具用；StartPlaySession 之前为 0,0。 */
	int32 GetPlaySpawnTileX() const { return PlaySpawnTileX; }
	int32 GetPlaySpawnTileY() const { return PlaySpawnTileY; }
	int32 GetPlaySpawnYaw() const { return PlaySpawnYaw; }

	/** 种子随机世界的开局锚点（平原地块）；false = 找不到，调用方退回原点。 */
	bool GetSpawnAnchorTile(int32& OutTileX, int32& OutTileY) const;

	/** 新世界：Seed>0 用指定种子，否则用熵抽新种子；会重建模拟（不开局，开局请接 StartPlaySession）。返回实际种子。 */
	int32 StartNewWorld(int32 Seed = 0);

	/** 一行运行时状态（`world.playmode` 与日志用）。 */
	FString GetPlayStatusText() const;

	/** 把 Pawn 挪到场景出生点；还没有 Pawn 时返回 false，Tick 会继续重试。 */
	bool TeleportPlayerToPlaySpawn();

	/** 首次进入的键位提示（HUD 中央 5 秒）；取走即清空。 */
	void SetWelcomeHint(const FString& Text);
	bool ConsumeWelcomeHint(FString& OutText);

	/** 运行时指标：模拟耗时 / 每步耗时（S6 性能门直接读这个）。 */
	const World::Game::FSimRuntime::FMetrics& GetMetrics() const { return Runtime.GetMetrics(); }

	static FString SaveSlotPath(const FString& SlotName);

private:
	/** 世界被重建/读档后重接 S2 矿脉、S7 建造系统与电网缓存。 */
	void SetupS7World();
	/** S8：科技门、研究/战斗/生存状态与 post-step 钩子。 */
	void SetupS8World();
	/** 每个固定步之后的 S8 逻辑（研究提示/敌人/护盾）。 */
	void TickS8(int32 Steps);
	/** S9.6：玩家坠落兜底；返回 true 表示这一帧把 Pawn 拉回了地表。 */
	bool TickFallRescue();

	/** Turn 39: switch the pawn to swimming below the sea surface and back to walking above it. */
	void TickWaterInteraction();

	World::Game::FSimRuntime Runtime;
	World::Game::FOreField OreField;
	World::Game::FPowerOverlayModel PowerModel;
	std::unique_ptr<World::Game::FBuildSystem> BuildSystem;

	World::Game::FResearchModel Research;
	World::Game::FCombatModel Combat;
	World::Game::FPlayerSurvival Survival;
	TArray<FString> PendingToasts;
	FString WelcomeHint;
	bool bTechGateEnabled = true;
	bool bS8TickEnabled = true;

	// S14：状态机显式冻结（GameOver/Loading）；暂停菜单走 SetGamePaused。
	bool bSimTickPaused = false;
	std::atomic<bool> bPendingDeathEvent{false};

	// S14：自动存档后台线程状态。
	std::atomic<bool> bBackgroundSaveInFlight{false};
	std::shared_ptr<std::atomic<std::int32_t>> BackgroundSaveOutcome;
	TFuture<void> BackgroundSaveFuture;
	int32 BackgroundSaveCompletions = 0;

	// 开局落位（种子锚点）
	bool bPlayTeleportPending = false;
	int32 PlaySpawnTileX = 0;
	int32 PlaySpawnTileY = 0;
	int32 PlaySpawnYaw = 90;

	bool bRuntimeReady = false;
	bool bPowerOverlayEnabled = false;
	float PowerOverlayRefreshAccumulator = 0.0f;
	// S9.6：坠落兜底告警节流（每秒最多一条），初值取很久以前保证首次必打。
	double FallRescueLastLogTime = -1000.0;
};
