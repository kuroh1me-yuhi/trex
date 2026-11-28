// world - S14 游戏状态机（统一入口）。
//
// Boot → MainMenu → Playing ⇄ Paused
//                  ↓            ↓
//              GameOver ←───────┘
//                  ↓
//              Playing（读档后）
//
// 约定（game/16 §2）：
//   - 所有「开始新局 / 继续 / 读档 / 回主菜单 / 退出 / 死亡重生」都走本子系统；
//     菜单不直接 OpenLevel，也不自己决定暂停/读档顺序；
//   - Playing：模拟推进、输入启用、HUD 可见；
//   - Paused：SetGamePaused(true)，模拟冻结（世界 Tickable 子系统停止），Slate UI 仍走；
//   - GameOver：模拟显式冻结（SetSimTickPaused），0.5 s 黑屏后自动读 Auto 槽；
//     失败只停在 GameOver 并给提示，不崩、不覆盖 Auto；
//   - Loading：读档/开局的同步过渡态（进入时冻结模拟，日志可看到状态切换）。
//
// 自动存档（S14）：游戏内时间每 5 分钟（默认 3000 tick @ 10 Hz）一次，
// 通过 USimSubsystem::RequestBackgroundAutoSave 在后台写临时文件再原子替换；
// 退出时同步写一次 Auto（若玩家已死亡则不覆盖，避免把死档写进自动槽）。
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include <cstdint>

#include "FactoryGameFlow.generated.h"

class AFactoryPlayerController;
class USimSubsystem;

UENUM(BlueprintType)
enum class EFactoryGameState : uint8
{
	Boot = 0,
	MainMenu = 1,
	Playing = 2,
	Paused = 3,
	GameOver = 4,
	Loading = 5,
};

/** 菜单/命令能开的新局类型（S43 起只剩种子随机世界的 Clean 开局）。 */
UENUM(BlueprintType)
enum class EFactorySessionKind : uint8
{
	/** 不重开世界，沿用当前模拟状态（启动默认局 / 返回游戏）。 */
	Default = 0,
	/** 新游戏：种子随机世界的 Clean 开局（StartNewWorld + StartPlaySession）。 */
	NewGame = 1,
};

UCLASS()
class FACTORYGAME_API UFactoryGameFlow : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	// ---- UWorldSubsystem / FTickableGameObject ----
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	static UFactoryGameFlow* Get(const UObject* WorldContextObject);

	// ---- 统一入口 ----

	/** 世界开局：-menu → MainMenu；否则 Playing。GameMode::BeginPlay 末尾调用。 */
	void BeginBoot();

	/**
	 * 开一局。Loading →（模拟重开）→ Playing；开局会同步写一次 Auto 槽，
	 * 保证死亡时一定有可读的自动档。
	 */
	bool StartSession(EFactorySessionKind Kind, const FString& Reason, int32 Seed = 0);

	void RequestMainMenu(const FString& Reason);
	void RequestPause(const FString& Reason);
	void RequestResume(const FString& Reason);
	void RequestGameOver(const FString& Reason);

	/** 读档统一入口：Loading → 读 S4 槽 → Playing（失败回退到原状态并提示）。 */
	bool RequestLoadSlot(const FString& SlotId, const FString& Reason, FString* OutMessage = nullptr);

	/** 退出：先写一次 Auto（后台写盘先等完），再 QuitGame。 */
	void RequestQuit(const FString& Reason);

	/** 世界销毁/GameMode EndPlay 时调用；幂等。 */
	void SaveOnExit(const TCHAR* Reason);

	// ---- 查询（HUD / 验收命令 / 日志）----

	EFactoryGameState GetState() const { return State; }
	FString GetStateName() const;
	bool IsPlaying() const { return State == EFactoryGameState::Playing; }
	bool IsSessionActive() const;

	const FString& GetLastTransitionLine() const { return LastTransitionLine; }
	const TArray<FString>& GetTransitions() const { return Transitions; }
	int32 GetTransitionCount() const { return Transitions.Num(); }

	const FString& GetLastError() const { return LastError; }

	float GetAutoSaveIntervalSeconds() const { return AutoSaveIntervalSeconds; }
	/** 验收可临时调到 30 s；只影响自动存档计时，不改存档格式。 */
	void SetAutoSaveIntervalSeconds(float Seconds);
	double GetSecondsUntilAutoSave() const;
	int32 GetAutoSaveCount() const { return AutoSaveCount; }
	int32 GetAutoSaveFailCount() const { return AutoSaveFailCount; }
	int32 GetGameOverLoadAttempts() const { return GameOverLoadAttempts; }
	bool IsGameOverLoadFailed() const { return bGameOverLoadFailed; }

private:
	void SetState(EFactoryGameState NewState, const FString& Reason);
	void ApplyStateSideEffects(EFactoryGameState OldState);
	void ApplyBoot();
	void TickPlaying();
	void TickGameOver();
	void TryAutoLoadAfterDeath();
	void RequestInitialAutoSave();

	AFactoryPlayerController* GetPC() const;
	USimSubsystem* GetSim() const;
	void ShowToast(const FString& Text, float Seconds = 5.0f) const;
	void SetCameraFade(float From, float To, float Duration, bool bHold) const;
	void SetPlayerInputBlocked(bool bBlocked) const;

	EFactoryGameState State = EFactoryGameState::Boot;
	float StateElapsedSeconds = 0.0f;

	float AutoSaveIntervalSeconds = 300.0f; // 5 分钟游戏内时间
	static constexpr float GameOverBlackSeconds = 0.5f;
	/** Playing 状态下累积的游戏内时间（暂停/GameOver/Loading 不计时）。 */
	double GameTimeSeconds = 0.0;
	double LastAutoSaveGameTime = 0.0;
	std::uint64_t LastAutoSaveTick = 0;
	int32 AutoSaveCount = 0;
	int32 AutoSaveFailCount = 0;
	int32 GameOverLoadAttempts = 0;
	bool bSessionActive = false;
	bool bBootPending = false;
	bool bAutoSaveEnabled = true;
	bool bExitSaveDone = false;
	bool bGameOverAutoLoadAttempted = false;
	bool bGameOverLoadFailed = false;

	TArray<FString> Transitions;
	FString LastTransitionLine;
	FString LastError;
};
