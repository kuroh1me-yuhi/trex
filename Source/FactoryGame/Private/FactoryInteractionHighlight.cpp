// world - S18 交互高亮实现：金色平面描边。
#include "FactoryInteractionHighlight.h"

#include "Components/PostProcessComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Scene.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldHighlight, Log, All);

namespace
{
const TCHAR* GoldOutlineMaterialPath = TEXT("/Game/Art/Materials/M_GoldOutline.M_GoldOutline");
const TCHAR* ShellMaterialPath = TEXT("/Engine/EngineMaterials/DefaultMaterial.DefaultMaterial");
const FLinearColor DefaultGold(1.0f, 0.78f, 0.22f, 1.0f);
}

AFactoryInteractionHighlight::AFactoryInteractionHighlight()
{
	PrimaryActorTick.bCanEverTick = false;
	SetActorEnableCollision(false);

	MeshComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("HighlightShell"));
	SetRootComponent(MeshComponent);
	MeshComponent->SetMobility(EComponentMobility::Movable);
	MeshComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	MeshComponent->SetGenerateOverlapEvents(false);
	MeshComponent->SetCastShadow(false);
	MeshComponent->bCastDynamicShadow = false;
	// 只写 CustomDepth 模板，不进主通道：玩家看到的是后处理描边，不是壳本身。
	MeshComponent->SetRenderInMainPass(false);
	MeshComponent->SetRenderCustomDepth(true);
	MeshComponent->SetCustomDepthStencilValue(1);
	MeshComponent->SetVisibility(false);

	OutlinePostProcess = CreateDefaultSubobject<UPostProcessComponent>(TEXT("GoldOutlinePostProcess"));
	OutlinePostProcess->SetupAttachment(MeshComponent);
	OutlinePostProcess->bUnbound = true;
	OutlinePostProcess->BlendWeight = 1.0f;
	OutlinePostProcess->Priority = 100.0f;
	OutlinePostProcess->bAutoActivate = false;

	CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
}

void AFactoryInteractionHighlight::BeginPlay()
{
	Super::BeginPlay();
	EnsureMaterial();
}

void AFactoryInteractionHighlight::EnsureMaterial()
{
	if (OutlineMaterial != nullptr || OutlinePostProcess == nullptr)
	{
		return;
	}
	UMaterialInterface* BaseMaterial = LoadObject<UMaterialInterface>(nullptr, GoldOutlineMaterialPath);
	if (BaseMaterial == nullptr)
	{
		UE_LOG(LogWorldHighlight, Warning,
		       TEXT("[S18] M_GoldOutline missing; interaction highlight has no outline"));
		return;
	}
	OutlineMaterial = UMaterialInstanceDynamic::Create(BaseMaterial, this);
	if (OutlineMaterial == nullptr)
	{
		return;
	}
	OutlineMaterial->SetVectorParameterValue(TEXT("OutlineColor"), DefaultGold);
	OutlineMaterial->SetScalarParameterValue(TEXT("OutlineStrength"), 1.0f);
	OutlinePostProcess->Settings.WeightedBlendables.Array.Add(FWeightedBlendable(1.0f, OutlineMaterial));
}

void AFactoryInteractionHighlight::ApplyShellMaterial()
{
	if (MeshComponent == nullptr)
	{
		return;
	}
	if (ShellMaterial == nullptr)
	{
		ShellMaterial = LoadObject<UMaterialInterface>(nullptr, ShellMaterialPath);
	}
	if (ShellMaterial == nullptr)
	{
		return;
	}
	const int32 SlotCount = MeshComponent->GetNumMaterials();
	for (int32 SlotIndex = 0; SlotIndex < SlotCount; ++SlotIndex)
	{
		MeshComponent->SetMaterial(SlotIndex, ShellMaterial);
	}
}

void AFactoryInteractionHighlight::SetOutlineActive(bool bActive)
{
	if (OutlinePostProcess != nullptr)
	{
		OutlinePostProcess->SetActive(bActive);
	}
}

void AFactoryInteractionHighlight::ShowMesh(UStaticMesh* InMesh, const FTransform& TargetTransform,
                                            float ScaleMultiplier)
{
	if (MeshComponent == nullptr || InMesh == nullptr)
	{
		return;
	}
	EnsureMaterial();
	MeshComponent->SetStaticMesh(InMesh);
	ApplyShellMaterial();
	MeshComponent->SetWorldTransform(TargetTransform);
	FVector Scale = TargetTransform.GetScale3D() * ScaleMultiplier;
	if (Scale.IsNearlyZero())
	{
		Scale = FVector(ScaleMultiplier);
	}
	MeshComponent->SetWorldScale3D(Scale);
	MeshComponent->SetVisibility(true, true);
	SetOutlineActive(true);
	HighlightLabel = InMesh->GetName();
	UE_LOG(LogWorldHighlight, Verbose,
	       TEXT("[S18] highlight mesh=%s loc=%s scale=(%.2f,%.2f,%.2f) visible=%d"),
	       *InMesh->GetName(), *MeshComponent->GetComponentLocation().ToString(), Scale.X, Scale.Y,
	       Scale.Z, MeshComponent->IsVisible() ? 1 : 0);
}

void AFactoryInteractionHighlight::ShowBox(const FBox& Bounds)
{
	if (MeshComponent == nullptr || CubeMesh == nullptr)
	{
		return;
	}
	EnsureMaterial();
	MeshComponent->SetStaticMesh(CubeMesh);
	ApplyShellMaterial();
	FVector Extent = Bounds.GetExtent();
	Extent.X = FMath::Max(Extent.X, 35.0f) + 4.0f;
	Extent.Y = FMath::Max(Extent.Y, 35.0f) + 4.0f;
	Extent.Z = FMath::Max(Extent.Z, 35.0f) + 4.0f;
	MeshComponent->SetWorldLocation(Bounds.GetCenter());
	// Cube 网格边长 100 cm，scale = 需要的边长 / 100。
	MeshComponent->SetWorldScale3D((Extent * 2.0f) / 100.0f);
	MeshComponent->SetWorldRotation(FRotator::ZeroRotator);
	MeshComponent->SetVisibility(true, true);
	SetOutlineActive(true);
	HighlightLabel = TEXT("box");
}

void AFactoryInteractionHighlight::HideHighlight()
{
	if (MeshComponent != nullptr)
	{
		MeshComponent->SetVisibility(false, true);
	}
	SetOutlineActive(false);
	HighlightLabel.Reset();
}

void AFactoryInteractionHighlight::SetHighlightColor(const FLinearColor& Color)
{
	EnsureMaterial();
	if (OutlineMaterial != nullptr)
	{
		OutlineMaterial->SetVectorParameterValue(TEXT("OutlineColor"), Color);
	}
}

void AFactoryInteractionHighlight::SetHighlightStrength(float Strength)
{
	EnsureMaterial();
	if (OutlineMaterial != nullptr)
	{
		OutlineMaterial->SetScalarParameterValue(TEXT("OutlineStrength"), FMath::Clamp(Strength, 0.0f, 1.0f));
	}
}

bool AFactoryInteractionHighlight::IsHighlightVisible() const
{
	return MeshComponent != nullptr && MeshComponent->IsVisible();
}
