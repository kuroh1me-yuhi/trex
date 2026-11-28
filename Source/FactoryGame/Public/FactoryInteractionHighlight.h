// world - S18 交互高亮：准心目标的金色平面描边（后处理）。
//
// 目标形状（机器用自己的 StaticMesh 放大 3.5%，矿脉/POI/管道用 /Engine/BasicShapes/Cube 包围盒）
// 只以 CustomDepth 模板值 1 写入 CustomStencil，不进主通道（bRenderInMainPass=false）。
// 后处理材质 /Game/Art/Materials/M_GoldOutline 在模板边缘外侧画 2px 平涂金色描边（需 r.CustomDepth=3）。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "FactoryInteractionHighlight.generated.h"

class UMaterialInstanceDynamic;
class UMaterialInterface;
class UPostProcessComponent;
class UStaticMesh;
class UStaticMeshComponent;

UCLASS()
class FACTORYGAME_API AFactoryInteractionHighlight : public AActor
{
	GENERATED_BODY()

public:
	AFactoryInteractionHighlight();

	virtual void BeginPlay() override;

	/** 用目标网格写模板（机器）。Transform 是目标在世界里的变换。 */
	void ShowMesh(UStaticMesh* InMesh, const FTransform& TargetTransform, float ScaleMultiplier = 1.03f);

	/** 用包围盒写模板（矿脉 / POI / 管道）。 */
	void ShowBox(const FBox& Bounds);

	void HideHighlight();

	/** 金色描边颜色（RGB）。 */
	void SetHighlightColor(const FLinearColor& Color);

	/** 描边强度 0..1（准心目标超出交互距离时调低）。 */
	void SetHighlightStrength(float Strength);

	bool IsHighlightVisible() const;

	UStaticMeshComponent* GetHighlightMesh() const { return MeshComponent; }

	const FString& GetHighlightLabel() const { return HighlightLabel; }

protected:
	void EnsureMaterial();
	void ApplyShellMaterial();
	void SetOutlineActive(bool bActive);

	UPROPERTY(VisibleAnywhere, Category = "World|Interaction")
	TObjectPtr<UStaticMeshComponent> MeshComponent;

	/** 金色描边后处理（unbound，激活时才生效）。 */
	UPROPERTY(VisibleAnywhere, Category = "World|Interaction")
	TObjectPtr<UPostProcessComponent> OutlinePostProcess;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> CubeMesh;

	/** 写模板用的不透明默认材质（半透明材质不写 CustomDepth）。 */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> ShellMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> OutlineMaterial;

	FString HighlightLabel;
};
