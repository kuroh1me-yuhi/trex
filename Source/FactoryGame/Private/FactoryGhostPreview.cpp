// world - S7 幽灵预览实现。
#include "FactoryGhostPreview.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldGhost, Log, All);

namespace
{
const TCHAR* GhostMaterialPath = TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");

FLinearColor ColorForValidity(bool bValid)
{
	return bValid ? FLinearColor(0.15f, 1.0f, 0.35f, 1.0f) : FLinearColor(1.0f, 0.12f, 0.10f, 1.0f);
}
} // namespace

AFactoryGhostPreview::AFactoryGhostPreview()
{
	PrimaryActorTick.bCanEverTick = false;

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("GhostRoot"));
	RootComponent = SceneRoot;

	GhostInstances = CreateDefaultSubobject<UHierarchicalInstancedStaticMeshComponent>(
	    TEXT("GhostInstances"));
	GhostInstances->SetupAttachment(SceneRoot);
	GhostInstances->SetMobility(EComponentMobility::Movable);
	GhostInstances->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	GhostInstances->SetGenerateOverlapEvents(false);
	GhostInstances->SetCastShadow(false);
	GhostInstances->SetVisibility(false);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeFinder.Succeeded())
	{
		CubeMesh = CubeFinder.Object;
		GhostInstances->SetStaticMesh(CubeMesh);
	}

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MaterialFinder(GhostMaterialPath);
	if (MaterialFinder.Succeeded())
	{
		BaseMaterial = MaterialFinder.Object;
	}
}

void AFactoryGhostPreview::BeginPlay()
{
	Super::BeginPlay();
	EnsureMaterials();
}

UStaticMesh* AFactoryGhostPreview::GetCubeMesh()
{
	if (CubeMesh == nullptr)
	{
		CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	}
	return CubeMesh;
}

void AFactoryGhostPreview::EnsureMaterials()
{
	if (ValidMaterial != nullptr && InvalidMaterial != nullptr)
	{
		return;
	}
	if (BaseMaterial == nullptr)
	{
		BaseMaterial = LoadObject<UMaterialInterface>(nullptr, GhostMaterialPath);
	}
	if (BaseMaterial == nullptr)
	{
		return;
	}
	ValidMaterial = UMaterialInstanceDynamic::Create(BaseMaterial, this);
	InvalidMaterial = UMaterialInstanceDynamic::Create(BaseMaterial, this);
	if (ValidMaterial != nullptr)
	{
		ValidMaterial->SetVectorParameterValue(TEXT("Color"), ColorForValidity(true));
	}
	if (InvalidMaterial != nullptr)
	{
		InvalidMaterial->SetVectorParameterValue(TEXT("Color"), ColorForValidity(false));
	}
}

void AFactoryGhostPreview::SetInstances(const TArray<FTransform>& Transforms, bool bValid)
{
	if (GhostInstances == nullptr)
	{
		return;
	}
	GhostInstances->ClearInstances();
	if (Transforms.Num() == 0)
	{
		GhostInstances->SetVisibility(false);
		bGhostVisible = false;
		return;
	}

	EnsureMaterials();
	if (bValid && ValidMaterial != nullptr)
	{
		GhostInstances->SetMaterial(0, ValidMaterial);
	}
	else if (!bValid && InvalidMaterial != nullptr)
	{
		GhostInstances->SetMaterial(0, InvalidMaterial);
	}

	GhostInstances->AddInstances(Transforms, /*bShouldReturnIndices=*/false, /*bWorldSpace=*/true);
	GhostInstances->SetVisibility(true);
	bGhostVisible = true;
	bLastValid = bValid;
}

void AFactoryGhostPreview::ApplyGhost(const World::Game::FGhostState& Ghost,
                                      const World::Game::FSimRuntime* Runtime)
{
	if (!Ghost.bVisible || Ghost.Def == nullptr || Runtime == nullptr)
	{
		HideGhost();
		return;
	}

	constexpr float TileSize = static_cast<float>(World::Game::TileSizeCm);
	TArray<FTransform> Transforms;
	Transforms.Reserve(Ghost.Width * Ghost.Height);

	for (int32 TileY = Ghost.Y; TileY < Ghost.Y + Ghost.Height; ++TileY)
	{
		for (int32 TileX = Ghost.X; TileX < Ghost.X + Ghost.Width; ++TileX)
		{
			const float Ground = static_cast<float>(Runtime->GroundHeightCm(TileX, TileY));
			const FVector Location(TileX * TileSize + TileSize * 0.5f,
			                       TileY * TileSize + TileSize * 0.5f,
			                       Ground + GhostHeightCm * 0.5f + 4.0f);
			const FVector Scale(0.92f, 0.92f, GhostHeightCm / 100.0f);
			Transforms.Emplace(FRotator::ZeroRotator, Location, Scale);
		}
	}
	SetInstances(Transforms, Ghost.bValid);
}

void AFactoryGhostPreview::ShowDemolishCursor(std::int32_t X, std::int32_t Y, std::int32_t Width,
                                              std::int32_t Height,
                                              const World::Game::FSimRuntime* Runtime)
{
	if (Runtime == nullptr)
	{
		HideGhost();
		return;
	}
	constexpr float TileSize = static_cast<float>(World::Game::TileSizeCm);
	TArray<FTransform> Transforms;
	for (int32 TileY = Y; TileY < Y + FMath::Max(1, Height); ++TileY)
	{
		for (int32 TileX = X; TileX < X + FMath::Max(1, Width); ++TileX)
		{
			const float Ground = static_cast<float>(Runtime->GroundHeightCm(TileX, TileY));
			const FVector Location(TileX * TileSize + TileSize * 0.5f,
			                       TileY * TileSize + TileSize * 0.5f, Ground + 12.0f);
			Transforms.Emplace(FRotator::ZeroRotator, Location, FVector(0.95f, 0.95f, 0.16f));
		}
	}
	SetInstances(Transforms, /*bValid=*/false);
}

void AFactoryGhostPreview::HideGhost()
{
	if (GhostInstances != nullptr)
	{
		GhostInstances->ClearInstances();
		GhostInstances->SetVisibility(false);
	}
	bGhostVisible = false;
}

int32 AFactoryGhostPreview::GetGhostInstanceCount() const
{
	return GhostInstances != nullptr ? GhostInstances->GetInstanceCount() : 0;
}
