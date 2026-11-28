// FactoryAudio - S31 runtime audio: ambience, machine layering, UI, pipe flow.
//
// 设计（复用优先，见 game/18）：
//   - 播放走引擎现成的 UAudioComponent + USoundWave（导入的 /Game/Audio/*.uasset）；
//   - 分类/音量走引擎 USoundClass + USoundMix（GameplayStatics::SetSoundMixClassOverride），
//     不写自己的混音器；
//   - 防爆音走 USoundSubmix + AudioMixer 的 DynamicsProcessor preset（压缩/限幅）；
//   - 空间衰减走 USoundAttenuation（距离衰减由引擎做，本类只决定层数和基础增益）。
//
// 为什么没有 MetaSound 图：本工程的资产全部由无头 commandlet 导入（没有打开编辑器
// 手工建图），MetaSoundSource 的图需要在编辑器里编排后存盘。S31 用「SoundWave +
// SoundClass + SoundSubmix」这条引擎原生链路，等价于 MetaSounds 的播放侧能力；混音
// 与效果仍然全部由引擎 AudioMixer 完成。后续要加 MetaSound 图时，把本类加载的
// USoundWave 换成 UMetaSoundSource 即可，外部接口不变。
//
// 数据流：FactoryGame 的 AFactorySceneLighting::Tick（运行时音频挂载点）→
// WorldAudio::Tick → 采样玩家位置/群系/附近机器/管道流量 → SubmitFrame；
// 本子系统在 Tick 里做淡入淡出、层数切换、混音增益更新。
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "FactoryAudio.generated.h"

class UAudioComponent;
class USoundAttenuation;
class USoundClass;
class USoundMix;
class USoundSubmix;
class USoundWave;

/** S22 设置的四个音量分类；S31 的每类声音接到对应 Sound Class。 */
UENUM()
enum class EFactoryAudioCategory : uint8
{
	Master = 0,
	Ambient,
	Machine,
	UI,
};

/** 四个 UI 事件音（按钮 / 建造 / 研究 / 错误）。 */
UENUM()
enum class EFactoryUiSound : uint8
{
	Click = 0,
	Build,
	Research,
	Error,
};

/**
 * 一帧的音频世界状态（由 FactoryGame 采样后提交）。
 * 纯数据，不依赖 FactoryGame 头文件，避免 FactoryAudio ↔ FactoryGame 循环依赖。
 */
USTRUCT()
struct FACTORYAUDIO_API FFactoryAudioFrame
{
	GENERATED_BODY()

	/** 群系 key：plains / forest / desert / volcano / ocean（World::WorldGen::BiomeKey）。 */
	UPROPERTY()
	FString Biome = TEXT("plains");

	/** 玩家 4000 cm 内的存活机器数。 */
	UPROPERTY()
	int32 NearbyMachines = 0;

	/** 最近一台机器的位置/距离（供 3D 衰减挂点）。 */
	UPROPERTY()
	FVector NearestMachineLocation = FVector::ZeroVector;

	UPROPERTY()
	float NearestMachineDistanceCm = 0.0f;

	/** 管道流量强度 0..1（管内件数 / 总容量）。 */
	UPROPERTY()
	float PipeFlow01 = 0.0f;

	UPROPERTY()
	FVector NearestPipeLocation = FVector::ZeroVector;

	UPROPERTY()
	float NearestPipeDistanceCm = 0.0f;

	/** 听者位置（玩家/相机）。 */
	UPROPERTY()
	FVector ListenerLocation = FVector::ZeroVector;

	/** S22 的四条音量（0–100，来自 FactorySettings；持久化由 S22 负责）。 */
	UPROPERTY()
	int32 MasterVolume = 80;
	UPROPERTY()
	int32 AmbientVolume = 100;
	UPROPERTY()
	int32 MachineVolume = 100;
	UPROPERTY()
	int32 UIVolume = 100;
};

/**
 * 每世界一个音频子系统。挂在 UWorld 上，随游戏世界创建/销毁；UTickableWorldSubsystem
 * 每帧 Tick 一次（世界暂停时不推进）。
 */
UCLASS()
class FACTORYAUDIO_API UFactoryAudioSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	UFactoryAudioSubsystem();

	// ---- UWorldSubsystem ----
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	// ---- FTickableGameObject ----
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** 便捷取法；世界没有音频子系统（commandlet/编辑器预览）时返回 nullptr。 */
	static UFactoryAudioSubsystem* Get(const UObject* WorldContextObject);

	/** FactoryGame 每帧提交采样结果；重复调用只保留最新值。 */
	void SubmitFrame(const FFactoryAudioFrame& InFrame);

	/** 播一个 UI 事件音（按钮/建造/研究/错误）。 */
	void PlayUi(EFactoryUiSound Sound);

	/** 一行状态（验收日志 / world.audiotest 用）。 */
	FString DescribeState() const;

	const FFactoryAudioFrame& GetFrame() const { return Frame; }
	FString GetAmbientKey() const { return CurrentAmbientKey; }
	int32 GetActiveMachineLayers() const;
	float GetPipeGain() const { return CurrentPipeGain; }
	int32 GetUiPlayCount() const { return UiPlayCount; }
	bool IsAudioDeviceAvailable() const { return bAudioDevice; }
	bool IsRuntimeReady() const { return bRuntimeReady; }

	/** 机器层数档位（0/1–5/6–20/20+ 四档；纯函数，自测与日志共用）。 */
	static int32 ResolveMachineLayers(int32 NearbyMachines);
	static FString MachineTierLabel(int32 NearbyMachines);

	/** 群系 key → 环境循环资产 key（volcano→desert，ocean→plains 兜底）。 */
	static FString AmbientKeyForBiome(const FString& BiomeKey);

	// ---- 测试注入（world.audiotest 用；正常游戏不调用）----
	void SetTestBiomeOverride(const FString& Biome);
	void ClearTestBiomeOverride();
	void SetTestMachineCountOverride(int32 NearbyMachines);
	void ClearTestMachineCountOverride();
	void SetTestFlowOverride(float Flow01);
	void ClearTestFlowOverride();

private:
	void EnsureRuntime();
	void BuildMix();
	void LoadWaves();
	void ApplyGainsFromFrame();
	void UpdateAmbient();
	void UpdateMachines();
	void UpdatePipe();
	void LogStatus(const TCHAR* Reason);

	USoundClass* FindClass(EFactoryAudioCategory Category) const;
	USoundSubmix* FindSubmix(EFactoryAudioCategory Category) const;
	USoundWave* FindAmbientWave(const FString& BiomeKey) const;
	USoundWave* FindUiWave(EFactoryUiSound Sound) const;

	UPROPERTY(Transient)
	TObjectPtr<USoundClass> ClassMaster;
	UPROPERTY(Transient)
	TObjectPtr<USoundClass> ClassAmbient;
	UPROPERTY(Transient)
	TObjectPtr<USoundClass> ClassMachine;
	UPROPERTY(Transient)
	TObjectPtr<USoundClass> ClassUI;

	UPROPERTY(Transient)
	TObjectPtr<USoundSubmix> SubmixMaster;
	UPROPERTY(Transient)
	TObjectPtr<USoundSubmix> SubmixAmbient;
	UPROPERTY(Transient)
	TObjectPtr<USoundSubmix> SubmixMachine;
	UPROPERTY(Transient)
	TObjectPtr<USoundSubmix> SubmixUI;

	UPROPERTY(Transient)
	TObjectPtr<USoundMix> SoundMix;

	UPROPERTY(Transient)
	TObjectPtr<USoundAttenuation> MachineAttenuation;
	UPROPERTY(Transient)
	TObjectPtr<USoundAttenuation> PipeAttenuation;

	UPROPERTY(Transient)
	TObjectPtr<USoundWave> AmbientForest;
	UPROPERTY(Transient)
	TObjectPtr<USoundWave> AmbientPlains;
	UPROPERTY(Transient)
	TObjectPtr<USoundWave> AmbientDesert;
	UPROPERTY(Transient)
	TObjectPtr<USoundWave> MachineLow;
	UPROPERTY(Transient)
	TObjectPtr<USoundWave> MachineMid;
	UPROPERTY(Transient)
	TObjectPtr<USoundWave> MachineHigh;
	UPROPERTY(Transient)
	TObjectPtr<USoundWave> UiClick;
	UPROPERTY(Transient)
	TObjectPtr<USoundWave> UiBuild;
	UPROPERTY(Transient)
	TObjectPtr<USoundWave> UiResearch;
	UPROPERTY(Transient)
	TObjectPtr<USoundWave> UiError;
	UPROPERTY(Transient)
	TObjectPtr<USoundWave> PipeFlowWave;

	/** 两个 2D 环境音槽位，切换时旧槽位淡出、新槽位淡入（交叉淡化）。 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAudioComponent>> AmbientComponents;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UAudioComponent>> MachineComponents;
	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> PipeComponent;

	FFactoryAudioFrame Frame;
	bool bHasFrame = false;
	bool bRuntimeReady = false;
	bool bWavesLoaded = false;
	bool bAudioDevice = true;
	bool bMixPushed = false;

	FString CurrentAmbientKey;
	int32 CurrentAmbientSlot = 0;
	int32 CurrentMachineTier = -1;
	FVector LastMachineLocation = FVector::ZeroVector;
	float CurrentPipeGain = 0.0f;
	FVector LastPipeLocation = FVector::ZeroVector;

	int32 AppliedMaster = -1;
	int32 AppliedAmbient = -1;
	int32 AppliedMachine = -1;
	int32 AppliedUI = -1;

	int32 UiPlayCount = 0;
	float SecondsSinceStatusLog = 0.0f;
	float LastAmbientSwitchSeconds = -100.0f;

	bool bTestBiomeValid = false;
	FString TestBiome;
	bool bTestMachineCountValid = false;
	int32 TestMachineCount = 0;
	bool bTestFlowValid = false;
	float TestFlow = 0.0f;
};

namespace FactoryAudio
{
	/** 提交一帧世界状态（无子系统时安全忽略）。 */
	FACTORYAUDIO_API void SubmitFrame(UWorld* World, const FFactoryAudioFrame& InFrame);

	/** 播 UI 事件音（无子系统时安全忽略）。 */
	FACTORYAUDIO_API void PlayUi(UWorld* World, EFactoryUiSound Sound);

	/** 一行状态；没有子系统时返回 "AUDIO: unavailable"。 */
	FACTORYAUDIO_API FString DescribeState(UWorld* World);

	/** 子系统是否已加载资产。 */
	FACTORYAUDIO_API bool IsReady(UWorld* World);
} // namespace FactoryAudio
