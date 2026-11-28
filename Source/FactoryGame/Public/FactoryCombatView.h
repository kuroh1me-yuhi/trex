// world - S8 敌人表现（HISM；S10.5 后只有拾荒者，S10.8 换成正式网格 SM_Enemy_Scavenger）。
//
// 敌人不是 Actor：位置由 10 Hz 战斗模型给出，本 Actor 只按 SyncIntervalSeconds 同步 HISM 实例。
// S10.8：网格来自 /Game/Art/Enemies/SM_Enemy_Scavenger（资产缺失才退回红色方块）；
// 实例按 FCombatEnemy 的位置/朝向更新，死亡即移除，同屏最多 MaxEnemies 个。
// 没有敌人时清空实例、零开销；炮塔/城墙本身由 AFactoryWorldView 的机器桶绘制。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "FactoryGame/Core/S8/Combat.h"

#include "FactoryCombatView.generated.h"

class UHierarchicalInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USceneComponent;
class UStaticMesh;

UCLASS()
class FACTORYGAME_API AFactoryCombatView : public AActor
{
	GENERATED_BODY()

public:
	AFactoryCombatView();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** 把一份战斗模型画出来（自测直接调用）。 */
	void ApplyCombat(const World::Game::FCombatModel& Combat);

	int32 GetEnemyInstanceCount() const;
	int32 GetLastSyncedEnemies() const { return LastSyncedEnemies; }

	/** S10.8：敌人网格是否已经用上正式资产（0 = 红色方块占位）。 */
	bool HasArtMesh() const { return EnemyMesh != nullptr; }

	/** S10.8：同屏渲染上限（战斗模型允许 64 个，画面只画最近的 8 个）。 */
	static constexpr int32 MaxEnemies = 8;

	/** S10.8：同步开销（每次 ApplyCombat 的毫秒），验收日志用。 */
	double GetLastSyncMs() const { return LastSyncMs; }
	double GetPeakSyncMs() const { return PeakSyncMs; }
	int32 GetSyncCount() const { return SyncCount; }

	UPROPERTY(EditDefaultsOnly, Category = "World|Combat")
	float SyncIntervalSeconds = 0.1f;

	/** S10.8：正式敌人网格（/Game/Art/Enemies/SM_Enemy_Scavenger）。缺资产时退回方块。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Combat")
	FString EnemyMeshPath = TEXT("/Game/Art/Enemies/SM_Enemy_Scavenger.SM_Enemy_Scavenger");

	/** S10.8：网格朝向 → UE 偏航角的修正（资产正面朝 +X/-Y 时用得上）。 */
	UPROPERTY(EditDefaultsOnly, Category = "World|Combat")
	float EnemyYawOffset = 0.0f;

protected:
	UStaticMesh* GetCubeMesh();
	UStaticMesh* GetEnemyMesh();
	void EnsureMaterial();

	UPROPERTY(VisibleAnywhere, Category = "World|Combat")
	TObjectPtr<USceneComponent> SceneRoot;

	UPROPERTY(VisibleAnywhere, Category = "World|Combat")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> EnemyInstances;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> CubeMesh;

	/** S10.8：/Game/Art/Enemies/SM_Enemy_Scavenger（加载失败为 nullptr）。 */
	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> EnemyMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> BaseMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> EnemyMaterial;

	float SyncAccumulator = 0.0f;
	int32 LastSyncedEnemies = 0;
	bool bLoggedMesh = false;
	/** 正式网格只尝试加载一次（资产缺失时不每帧 LoadObject）。 */
	bool bTriedArtMesh = false;

	double LastSyncMs = 0.0;
	double PeakSyncMs = 0.0;
	int32 SyncCount = 0;
};
