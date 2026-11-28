// world - S7 供电可视化实现（调试用；不再绘制电线）。
#include "FactoryPowerOverlay.h"

#include "SimSubsystem.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldPower, Log, All);

namespace
{
const TCHAR* OverlayMaterialPath = TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");

const FLinearColor PoweredColor(0.15f, 1.0f, 0.35f, 1.0f);
const FLinearColor UnpoweredColor(1.0f, 0.10f, 0.08f, 1.0f);
const FLinearColor WireColor(0.10f, 0.85f, 1.0f, 1.0f);
} // namespace

AFactoryPowerOverlay::AFactoryPowerOverlay()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("PowerShadowRoot"));
	RootComponent = SceneRoot;

	auto CreateBucket = [this](const TCHAR* Name) -> UHierarchicalInstancedStaticMeshComponent*
	{
		UHierarchicalInstancedStaticMeshComponent* Component =
		    CreateDefaultSubobject<UHierarchicalInstancedStaticMeshComponent>(Name);
		Component->SetupAttachment(SceneRoot);
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCastShadow(false);
		return Component;
	};

	PoweredPips = CreateBucket(TEXT("PoweredPips"));
	UnpoweredPips = CreateBucket(TEXT("UnpoweredPips"));
	WireInstances = CreateBucket(TEXT("WireInstances"));

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeFinder.Succeeded())
	{
		CubeMesh = CubeFinder.Object;
		PoweredPips->SetStaticMesh(CubeMesh);
		UnpoweredPips->SetStaticMesh(CubeMesh);
		WireInstances->SetStaticMesh(CubeMesh);
	}

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MaterialFinder(OverlayMaterialPath);
	if (MaterialFinder.Succeeded())
	{
		BaseMaterial = MaterialFinder.Object;
	}
}

void AFactoryPowerOverlay::BeginPlay()
{
	Super::BeginPlay();
	EnsureMaterials();
}

UStaticMesh* AFactoryPowerOverlay::GetCubeMesh()
{
	if (CubeMesh == nullptr)
	{
		CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	}
	return CubeMesh;
}

void AFactoryPowerOverlay::EnsureMaterials()
{
	if (PoweredMaterial != nullptr && UnpoweredMaterial != nullptr && WireMaterial != nullptr)
	{
		return;
	}
	if (BaseMaterial == nullptr)
	{
		BaseMaterial = LoadObject<UMaterialInterface>(nullptr, OverlayMaterialPath);
	}
	if (BaseMaterial == nullptr)
	{
		return;
	}
	PoweredMaterial = UMaterialInstanceDynamic::Create(BaseMaterial, this);
	UnpoweredMaterial = UMaterialInstanceDynamic::Create(BaseMaterial, this);
	WireMaterial = UMaterialInstanceDynamic::Create(BaseMaterial, this);
	if (PoweredMaterial != nullptr)
	{
		PoweredMaterial->SetVectorParameterValue(TEXT("Color"), PoweredColor);
	}
	if (UnpoweredMaterial != nullptr)
	{
		UnpoweredMaterial->SetVectorParameterValue(TEXT("Color"), UnpoweredColor);
	}
	if (WireMaterial != nullptr)
	{
		WireMaterial->SetVectorParameterValue(TEXT("Color"), WireColor);
	}
}

void AFactoryPowerOverlay::SetBucketMaterial(UHierarchicalInstancedStaticMeshComponent* Bucket,
                                              UMaterialInstanceDynamic* Material)
{
	if (Bucket != nullptr && Material != nullptr)
	{
		Bucket->SetMaterial(0, Material);
	}
}

void AFactoryPowerOverlay::ApplyOverlay(const World::Game::FPowerOverlayData& Data)
{
	EnsureMaterials();
	SetBucketMaterial(PoweredPips, PoweredMaterial);
	SetBucketMaterial(UnpoweredPips, UnpoweredMaterial);
	SetBucketMaterial(WireInstances, WireMaterial);

	TArray<FTransform> PoweredTransforms;
	TArray<FTransform> UnpoweredTransforms;
	TArray<FTransform> WireTransforms;
	PoweredTransforms.Reserve(Data.Pips.size());
	UnpoweredTransforms.Reserve(16);
	WireTransforms.Reserve(Data.Wires.size());

	constexpr float TileSize = static_cast<float>(World::Game::TileSizeCm);

	for (const World::Game::FPowerPip& Pip : Data.Pips)
	{
		const float CenterX = Pip.X * TileSize + Pip.Width * TileSize * 0.5f;
		const float CenterY = Pip.Y * TileSize + Pip.Height * TileSize * 0.5f;
		// 点浮在机器上方：电线杆最高（250），机器 180，发电机 200。
		float Height = 230.0f;
		if (Pip.State == World::Game::EPowerPipState::Pole)
		{
			Height = 300.0f;
		}
		else if (Pip.State == World::Game::EPowerPipState::Generator)
		{
			Height = 240.0f;
		}
		const FVector Location(CenterX, CenterY, Height);
		const FVector Scale(0.28f, 0.28f, 0.28f);
		if (Pip.State == World::Game::EPowerPipState::Unpowered)
		{
			UnpoweredTransforms.Emplace(FRotator::ZeroRotator, Location, Scale);
		}
		else
		{
			PoweredTransforms.Emplace(FRotator::ZeroRotator, Location, Scale);
		}
	}

	for (const World::Game::FPowerWire& Wire : Data.Wires)
	{
		const FVector Start(Wire.X0, Wire.Y0, Wire.Z0);
		const FVector End(Wire.X1, Wire.Y1, Wire.Z1);
		const FVector Delta = End - Start;
		const float Length = static_cast<float>(Delta.Size());
		if (Length < 1.0f)
		{
			continue;
		}
		const FVector Direction = Delta / Length;
		const FRotator Rotation = FRotationMatrix::MakeFromX(Direction).Rotator();
		const FVector Mid = (Start + End) * 0.5f;
		// Cube 的 X 轴是长度方向：ScaleX = 长度 / 100。
		WireTransforms.Emplace(Rotation, Mid, FVector(Length / 100.0f, 0.06f, 0.06f));
	}

	PoweredPips->ClearInstances();
	UnpoweredPips->ClearInstances();
	WireInstances->ClearInstances();
	if (PoweredTransforms.Num() > 0)
	{
		PoweredPips->AddInstances(PoweredTransforms, false, true);
	}
	if (UnpoweredTransforms.Num() > 0)
	{
		UnpoweredPips->AddInstances(UnpoweredTransforms, false, true);
	}
	if (WireTransforms.Num() > 0)
	{
		WireInstances->AddInstances(WireTransforms, false, true);
	}

	LastUnpoweredMachines = Data.UnpoweredMachines;
	LastWarning = UTF8_TO_TCHAR(Data.Warning.c_str());
}

void AFactoryPowerOverlay::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!bAutoRefresh)
	{
		return;
	}
	RefreshAccumulator += DeltaSeconds;
	if (RefreshAccumulator < RefreshIntervalSeconds)
	{
		return;
	}
	RefreshAccumulator = 0.0f;

	USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	Sim->SetPowerOverlayEnabled(true);
	ApplyOverlay(Sim->RefreshPowerOverlay());
}

int32 AFactoryPowerOverlay::GetPipCount() const
{
	return (PoweredPips != nullptr ? PoweredPips->GetInstanceCount() : 0) +
	       (UnpoweredPips != nullptr ? UnpoweredPips->GetInstanceCount() : 0);
}

int32 AFactoryPowerOverlay::GetUnpoweredPipCount() const
{
	return UnpoweredPips != nullptr ? UnpoweredPips->GetInstanceCount() : 0;
}

int32 AFactoryPowerOverlay::GetWireCount() const
{
	return WireInstances != nullptr ? WireInstances->GetInstanceCount() : 0;
}
