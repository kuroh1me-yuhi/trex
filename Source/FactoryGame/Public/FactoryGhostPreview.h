// world - S7 幽灵预览：建造/拆除时贴地画的半透明方块。
//
// 设计（S6 报告 §5 的交接要求）：
//   - 单独一个 HISM + 动态材质，不和真实机器实例混在同一个桶里，
//     否则每帧移动幽灵都会触发整份实例重建；
//   - 每个被占地块画一个扁平方块；绿 = 可建造，红 = 不可（占位/缺资源/无矿/海洋）；
//   - 材质用 /Engine/BasicShapes/BasicShapeMaterial 的 Color 参数（引擎自带，无新资产）。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "FactoryGame/Core/S7/BuildSystem.h"
#include "SimRuntime.h"

#include "FactoryGhostPreview.generated.h"

class UHierarchicalInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USceneComponent;
class UStaticMesh;

UCLASS()
class FACTORYGAME_API AFactoryGhostPreview : public AActor
{
	GENERATED_BODY()

public:
	AFactoryGhostPreview();

	virtual void BeginPlay() override;

	/** 应用一个幽灵状态；Def 为空或 bVisible=false 时隐藏。 */
	void ApplyGhost(const World::Game::FGhostState& Ghost, const World::Game::FSimRuntime* Runtime);

	void HideGhost();

	int32 GetGhostInstanceCount() const;
	bool IsGhostVisible() const { return bGhostVisible; }
	bool IsGhostValid() const { return bLastValid; }
	bool HasGhostMaterial() const { return ValidMaterial != nullptr && InvalidMaterial != nullptr; }

	/** 拆/建共用的红色方块（X 拆除模式下的目标提示）。 */
	void ShowDemolishCursor(std::int32_t X, std::int32_t Y, std::int32_t Width, std::int32_t Height,
	                        const World::Game::FSimRuntime* Runtime);

protected:
	UStaticMesh* GetCubeMesh();
	void EnsureMaterials();
	void SetInstances(const TArray<FTransform>& Transforms, bool bValid);

	UPROPERTY(VisibleAnywhere, Category = "World|Build")
	TObjectPtr<USceneComponent> SceneRoot;

	UPROPERTY(VisibleAnywhere, Category = "World|Build")
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> GhostInstances;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> CubeMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> BaseMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> ValidMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> InvalidMaterial;

	UPROPERTY(EditDefaultsOnly, Category = "World|Build")
	float GhostHeightCm = 60.0f;

	bool bGhostVisible = false;
	bool bLastValid = true;
};
