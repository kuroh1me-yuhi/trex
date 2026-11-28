// world - GameMode：开局把模拟世界画出来（S5 测试机器 / S7 干净开局）+ 电网可视化。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"

#include "FactoryGameMode.generated.h"

class AFactoryCombatView;
class AFactoryPowerOverlay;
class AFactorySceneLighting;
class AFactoryWorldView;

UCLASS()
class FACTORYGAME_API AFactoryGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AFactoryGameMode();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void PostLogin(APlayerController* NewPlayer) override;

	/** 测试机器数量（S5 验收：100 台）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Test")
	int32 TestMachineCount = 100;

	UPROPERTY(EditDefaultsOnly, Category = "World|Test")
	bool bSpawnTestMachines = true;

	UPROPERTY(EditDefaultsOnly, Category = "World|Test")
	TSubclassOf<AFactoryWorldView> WorldViewClass;

	UPROPERTY(EditDefaultsOnly, Category = "World|S7")
	TSubclassOf<AFactoryPowerOverlay> PowerOverlayClass;

	UPROPERTY(EditDefaultsOnly, Category = "World|S8")
	TSubclassOf<AFactoryCombatView> CombatViewClass;

	/** S10.1：场景光照（太阳/大气/天空光/雾/反射球/后处理）。-nofx 时不生成。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|S10.1")
	TSubclassOf<AFactorySceneLighting> SceneLightingClass;

	/** 玩家出生点相对地面的高度（厘米）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Player")
	float SpawnHeightAboveGroundCm = 400.0f;

	UFUNCTION(BlueprintCallable, Category = "World|Test")
	AFactoryWorldView* GetWorldView() const { return WorldView; }

	UFUNCTION(BlueprintCallable, Category = "World|S7")
	AFactoryPowerOverlay* GetPowerOverlay() const { return PowerOverlay; }

	UFUNCTION(BlueprintCallable, Category = "World|S8")
	AFactoryCombatView* GetCombatView() const { return CombatView; }

	/** S10.1：场景光照 Actor（-nofx 时为 null）。 */
	UFUNCTION(BlueprintCallable, Category = "World|S10.1")
	AFactorySceneLighting* GetSceneLighting() const { return SceneLighting; }

protected:
	AFactoryWorldView* SpawnWorldView();
	AFactoryPowerOverlay* SpawnPowerOverlay();
	AFactoryCombatView* SpawnCombatView();
	AFactorySceneLighting* SpawnSceneLighting();
	float GroundHeightAtOrigin() const;
	float GroundHeightAtTile(int32 TileX, int32 TileY) const;
	/** S14：找一个没有机器/管道/传送带的地块出生（默认 S5 布局在原点有机器）。 */
	void FindFreeSpawnTile(int32& OutTileX, int32& OutTileY) const;

	UPROPERTY(Transient)
	TObjectPtr<AFactoryWorldView> WorldView;

	UPROPERTY(Transient)
	TObjectPtr<AFactoryPowerOverlay> PowerOverlay;

	UPROPERTY(Transient)
	TObjectPtr<AFactoryCombatView> CombatView;

	UPROPERTY(Transient)
	TObjectPtr<AFactorySceneLighting> SceneLighting;
};
