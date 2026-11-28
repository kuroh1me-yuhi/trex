// world - S40f：入轨与平台对接（太空场景层 + 对接序列 + 控制台命令）。
//
// 只加「太空场景层」与「对接状态」，不动 Core/Sim 已验收逻辑：
//   - 场景几何全部在运行时用 /Engine/BasicShapes 生成（桁架/太阳能板/火箭/机械臂），
//     不新增 .umap、不 cook；
//   - 停靠状态写入 S23 的 SpaceWorld（复用 OrbitCore 的 Progress/ProgressTarget/
//     bCompleted 三格，见 FactoryGame/Core/Space/S40fDocking.h），不升存档版本；
//   - 命令 world.s40f 打印接近距离 / 对接状态 / 耗时，并拍 2 张 1920×1080 截图。
//
// 命令（实现见 FactoryS40fCommands.cpp）：
//   world.s40f [run|shot|accept|status|reset] [AutoQuit=1]
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "FactoryS40fCommands.generated.h"

class UMaterialInterface;
class UStaticMesh;
class UStaticMeshComponent;

/**
 * 一个由许多动态 UStaticMeshComponent 组成的「装配体」。
 *
 * 为什么不用 AStaticMeshActor：火箭/空间站/平台/机械臂都是几十个零件的组合，需要
 * 作为整体平移/旋转（对接序列）。把所有零件挂在同一个 AActor 的根节点下，动画只改
 * ActorTransform；截图里的太阳翼/桁架/喷口也能各自保留材质。
 */
UCLASS()
class FACTORYGAME_API AS40fAssembly : public AActor
{
	GENERATED_BODY()

public:
	AS40fAssembly();

	/** 追加一个零件（相对根节点）。返回的组件由本 Actor 持有。 */
	UStaticMeshComponent* AddPart(UStaticMesh* Mesh, UMaterialInterface* Material,
	                              const FVector& RelLocation, const FRotator& RelRotation,
	                              const FVector& RelScale);

	/** 清空所有零件（重置场景用）。 */
	void ClearParts();

private:
	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> Parts;
};
