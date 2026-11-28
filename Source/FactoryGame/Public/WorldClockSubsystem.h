// world - 昼夜交替（game/16 §6 Phase 2）：游戏内时钟 + 太阳几何。
//
// 约定：
//   - 游戏内 1 天 = 60 分钟真实时间（DayLengthRealSeconds=3600），1 小时 = 150 秒；
//   - 时间只是一个 0–24 的浮点小时数，光照/雾/曝光由 AFactorySceneLighting 按小时驱动；
//   - 太阳几何放在这里（而不是光照 Actor）是为了让 HUD、威胁权重、自测都读到同一套数：
//       elevation = MaxElevation * sin(PI * (hour - 6) / 12)
//     6:00 日出、12:00 正午（最高）、18:00 日落、0:00 最低。yaw 由光照 Actor 叠加。
//   - 不写进存档：存档格式（S4 JSON）没有 WorldTime 字段，读档后从 StartTimeOfDayHours
//     重新开始；等 Phase 2 真正做「时间持久化」时再加（见 game/16 §6）。
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "WorldClockSubsystem.generated.h"

/**
 * 游戏内时钟。USimSubsystem 是模拟泵，本子系统只负责「现在几点」：
 * Tick 推进小时数，读档/重开世界时随 UWorld 重建。
 */
UCLASS()
class FACTORYGAME_API UWorldClockSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	UWorldClockSubsystem();

	// ---- UWorldSubsystem ----
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	// ---- FTickableGameObject ----
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** 便捷取法；世界没有该子系统时返回 nullptr。 */
	static UWorldClockSubsystem* Get(const UObject* WorldContextObject);

	// ---- 查询（HUD / 天气 / 威胁权重 / 自测）----

	/** 当前时刻，0–24 小时（例如 17.5 = 17:30）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Time")
	float GetTimeOfDayHours() const { return static_cast<float>(TimeOfDayHours); }

	/** 第几天（从 1 开始；跨过 24:00 加 1）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Time")
	int32 GetDayNumber() const { return DayNumber; }

	/** 太阳高度角（度）：>0 在地平线上，<0 在地平线下。 */
	UFUNCTION(BlueprintCallable, Category = "World|Time")
	float GetSunElevationDegrees() const;

	/** 0 = 白天，1 = 深夜；地平线附近 0.5 平滑过渡。 */
	UFUNCTION(BlueprintCallable, Category = "World|Time")
	float GetNightFactor() const;

	/** 中文时段名：黎明 / 上午 / 正午 / 下午 / 黄昏 / 夜晚 / 深夜。 */
	UFUNCTION(BlueprintCallable, Category = "World|Time")
	FString GetPhaseName() const;

	/** "第 1 天 · 17:00"。 */
	UFUNCTION(BlueprintCallable, Category = "World|Time")
	FString GetClockText() const;

	/** "第 1 天 · 17:00 · 黄昏"（HUD 用）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Time")
	FString GetTimeText() const;

	/** 一行完整状态（日志 / world.time 用）。 */
	FString Describe() const;

	// ---- 控制 ----

	/** 设置时刻（0–24，自动折返）；bResetDay=true 时把天数重置为 1。 */
	UFUNCTION(BlueprintCallable, Category = "World|Time")
	void SetTimeOfDay(float Hours, bool bResetDay = false);

	/** 快进 Hours 小时（负数可回拨；跨越 24:00 时天数跟着变）。 */
	UFUNCTION(BlueprintCallable, Category = "World|Time")
	void AdvanceHours(float Hours);

	void SetTimeScale(float Scale);
	float GetTimeScale() const { return TimeScale; }

	/** 暂停时钟（光照停在当前时刻；和游戏暂停是两件事）。 */
	void SetPaused(bool bPaused);
	bool IsPaused() const { return bPaused; }

	// ---- 太阳几何（光照 Actor / 自测共用，纯函数）----

	/** 由时刻算太阳高度角（度）。6:00=0，12:00=Max，18:00=0，0:00=-Max。 */
	static float ComputeSunElevationDegrees(float Hours, float MaxElevationDegrees = 62.0f);

	/** 由太阳高度角算夜晚权重：高度 +10° 以上=0，-10° 以下=1。 */
	static float ComputeNightFactor(float SunElevationDegrees);

	/** 时段名（纯函数，HUD 之外的自测/日志也能用）。 */
	static FString ComputePhaseName(float Hours);

	// ---- 可调参数 ----

	/** 一整天对应的真实秒数（默认 1200 = 20 分钟）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Time")
	float DayLengthRealSeconds = 3600.0f;

	/** 开局时刻（小时）。默认黄昏前，玩家进场几十秒后就能看到日落。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Time")
	float StartTimeOfDayHours = 15.5f;   // turn 2: afternoon start (15:30): warm, bright, readable; 17:00 was hazy, 10:30 grey

	/** 时间倍率：1 = 正常，2 = 两倍速。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Time")
	float TimeScale = 1.0f;

	/** false = 时钟不走（光照停在当前时刻，截图/调参用）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Time")
	bool bAutoAdvance = true;

	/** 正午太阳高度角（度）。影响昼夜长度比例与阳光角度。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Time")
	float MaxSunElevationDegrees = 62.0f;

protected:
	/** 当前小时数，[0, 24)。double 防止长时间运行累积误差。 */
	double TimeOfDayHours = 17.0;

	int32 DayNumber = 1;

	bool bPaused = false;
};
