// world - S23 太空 Phase 2 预写：太空运行时 + 控制台命令入口。
//
// 这个头文件是「新命令文件」的一部分，里面放两样东西：
//   1. `UFactorySpaceSubsystem`：把纯 C++ 的太空层（`World::Space`）挂到 UWorld 上，
//      10 Hz 推进、持有演示场景/扫描点/地面缓冲、读写 v4 存档的 Space 块；
//   2. HUD（`UFactoryOrbitHUDWidget`）与控制台命令共用的入口函数。
//
// 为什么不是改 `SimSubsystem`：S20.1 / S22 正在改 `SimSubsystem`/菜单/设置相关文件，
// S23 的预写把太空层单独放进一个 WorldSubsystem，避免抢文件。
//
// 控制台命令（实现见 FactoryS23Commands.cpp）：
//   world.launch [add|stock] <itemKey> <count> | world.launch log
//   world.orbit [close|launch|log|select <nodeId>]
//   world.asteroid [ticks]
//   world.spacesave            （v4 Space 块写读往返自检）
//   world.s23shot [AutoQuit]   （2 张 1920×1080 截图）
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"

#include "FactoryGame/Core/Space/SpaceCargoLink.h"
#include "FactoryGame/Core/Space/SpaceHudModel.h"
#include "FactoryGame/Core/Space/SpaceSave.h"
#include "FactoryGame/Core/Space/SpaceScan.h"
#include "FactoryGame/Core/Space/SpaceScenario.h"
#include "FactoryGame/Core/Space/SpaceWorld.h"

#include "FactoryS23Commands.generated.h"

class UFactoryOrbitHUDWidget;

UCLASS()
class FACTORYGAME_API UFactorySpaceSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	static UFactorySpaceSubsystem* Get(const UObject* WorldContextObject);

	// ---- 场景 ----
	/** 建演示场景（幂等）。已经建过直接返回 true。 */
	bool EnsureScene(FString* OutError = nullptr);
	bool IsSceneReady() const { return bSceneReady; }
	const World::Space::SpaceDemoScene& GetSceneIds() const { return SceneIds; }
	const World::Space::SpaceScanResult& GetScan() const { return ScanResult; }

	// ---- 数据（HUD/命令只读）----
	World::Space::SpaceHudModel BuildHudModel() const;
	const World::Space::SpaceWorld& GetSpaceWorld() const { return Space; }
	World::Space::SpaceWorld& GetSpaceWorldMutable() { return Space; }
	const World::Space::SpaceCargoLink& GetCargoLink() const { return CargoLink; }
	World::Space::SpaceCargoLink& GetCargoLinkMutable() { return CargoLink; }

	// ---- 坐标/物品显示 ----
	FString GetSummaryLine() const;
	FString GetNodeDisplayName(int32 NodeId) const;

	// ---- 轨道 HUD ----
	UFactoryOrbitHUDWidget* OpenOrbitView(bool bLaunchPanel = false);
	void CloseOrbitView();
	bool IsOrbitViewOpen() const;
	void LogOrbitModel();

	// ---- 存档（v4 Space 块）----
	World::Save::SpaceSave CaptureSpaceSave() const;
	bool ApplySpaceSaveBlock(const World::Save::SpaceSave& In, FString& OutError);

	// ---- 命令实现 ----
	/** 地面缓冲补货（调试/演示用）。返回实际入库件数。 */
	int32 RestockGround(const FString& ItemKey, int32 Count);
	/** 从玩家背包搬进地面缓冲（真实「装货」入口）。返回实际搬运件数。 */
	int32 StockFromPlayer(const FString& ItemKey, int32 Count, FString& OutMessage);
	/** 装货 + 发射 + 推进到到货；返回是否成功。 */
	bool LaunchItem(const FString& ItemKey, int32 Count, FString& OutMessage);
	/** 小行星采矿结算。 */
	bool MineAsteroid(int32 Ticks, FString& OutMessage);
	/** v4 Space 块写读往返自检（Saved/SaveGames/S23Space.aur1）。 */
	bool SaveRoundTrip(FString& OutMessage);

	/** 每帧/命令都会用：把一行状态打到日志。 */
	void LogSceneLine() const;

private:
	void HandleKeys();
	std::uint16_t ItemIdFromKey(const FString& ItemKey) const;

	World::Space::SpaceWorld Space;
	World::Space::SpaceCargoLink CargoLink;
	World::Space::SpaceDemoScene SceneIds;
	World::Space::SpaceScanResult ScanResult;

	UPROPERTY(Transient)
	TObjectPtr<UFactoryOrbitHUDWidget> OrbitWidget;

	bool bSceneReady = false;
	bool bPrevM = false;
	bool bPrevL = false;
	bool bPrevF = false;
	bool bPrevG = false;
	bool bPrevH = false;
};
