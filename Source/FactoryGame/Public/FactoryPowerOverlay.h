// world - S7 供电可视化（调试用）：发电机/供电塔/机器的供电点 + 断电红点。
//
// 数据来自 `FPowerOverlayModel`（只读模拟状态整理出来的表现数据，不参与模拟）。
// 三个 HISM 桶，颜色用 /Engine/BasicShapes/BasicShapeMaterial 的 Color 参数：
//   PoweredPips   绿点：发电机有燃料 / 机器在供电塔范围内
//   UnpoweredPips 红点：不在任何供电塔范围内（或没有发电）
//   WireInstances 恒空：改为供电塔范围供电后不再画电线（保留组件以兼容旧存档/测试）
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "FactoryGame/Core/S7/PowerOverlayModel.h"

#include "FactoryPowerOverlay.generated.h"

class UHierarchicalInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USceneComponent;
class UStaticMesh;

UCLASS()
class FACTORYGAME_API AFactoryPowerOverlay : public AActor
{
	GENERATED_BODY()

public:
	AFactoryPowerOverlay();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** 把一份可视化数据画出来（自测直接调用它）。 */
	void ApplyOverlay(const World::Game::FPowerOverlayData& Data);

	int32 GetPipCount() const;
	int32 GetUnpoweredPipCount() const;
	int32 GetWireCount() const;
	int32 GetLastUnpoweredMachines() const { return LastUnpoweredMachines; }
	const FString& GetLastWarning() const { return LastWarning; }

	UPROPERTY(EditDefaultsOnly, Category = "World|Power")
	float RefreshIntervalSeconds = 0.25f;

	UPROPERTY(EditDefaultsOnly, Category = "World|Power")
	bool bAutoRefresh = true;

protected:
	UStaticMesh* GetCubeMesh();
	void EnsureMaterials();
	void SetBucketMaterial(UHierarchicalInstancedStaticMeshComponent* Bucket,
	                       UMaterialInstanceDynamic* Material);

	UPROPERTY(VisibleAnywhere, Category = "World|Power")
	TObjectPtr<USceneComponent> SceneRoot;

	UPROPERTY(VisibleAnywhere, Category = "World|Power")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> PoweredPips;

	UPROPERTY(VisibleAnywhere, Category = "World|Power")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> UnpoweredPips;

	UPROPERTY(VisibleAnywhere, Category = "World|Power")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> WireInstances;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> CubeMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> BaseMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> PoweredMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> UnpoweredMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> WireMaterial;

	float RefreshAccumulator = 0.0f;
	int32 LastUnpoweredMachines = 0;
	FString LastWarning;
};
