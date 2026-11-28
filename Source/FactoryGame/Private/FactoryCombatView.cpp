// world - S8 敌人表现实现（S10.8：拾荒者正式网格 + 朝向 + 上限 8）。
#include "FactoryCombatView.h"

#include "SimSubsystem.h"

#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogWorldCombatView, Display, All);

namespace
{
const TCHAR* EnemyMaterialPath = TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");
const FLinearColor EnemyColor(1.0f, 0.12f, 0.08f, 1.0f);
/** 方块占位的半高（cm）：与旧观感一致。 */
constexpr float FallbackCubeHalfHeightCm = 60.0f;
} // namespace

AFactoryCombatView::AFactoryCombatView()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("CombatShadowRoot"));
	RootComponent = SceneRoot;

	EnemyInstances =
	    CreateDefaultSubobject<UHierarchicalInstancedStaticMeshComponent>(TEXT("EnemyInstances"));
	EnemyInstances->SetupAttachment(SceneRoot);
	EnemyInstances->SetMobility(EComponentMobility::Movable);
	EnemyInstances->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	EnemyInstances->SetGenerateOverlapEvents(false);
	EnemyInstances->SetCastShadow(true);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeFinder.Succeeded())
	{
		CubeMesh = CubeFinder.Object;
		EnemyInstances->SetStaticMesh(CubeMesh);
	}

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MaterialFinder(EnemyMaterialPath);
	if (MaterialFinder.Succeeded())
	{
		BaseMaterial = MaterialFinder.Object;
	}
}

void AFactoryCombatView::BeginPlay()
{
	Super::BeginPlay();
	// S10.8：优先用正式资产；这一步只做一次，之后每 0.1 s 只更新 HISM 实例。
	if (GetEnemyMesh() == nullptr)
	{
		EnsureMaterial();
	}
}

UStaticMesh* AFactoryCombatView::GetCubeMesh()
{
	if (CubeMesh == nullptr)
	{
		CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	}
	return CubeMesh;
}

UStaticMesh* AFactoryCombatView::GetEnemyMesh()
{
	if (EnemyMesh != nullptr)
	{
		return EnemyMesh;
	}
	// 只尝试一次：资产缺失时不会每帧 LoadObject。
	if (bTriedArtMesh)
	{
		return nullptr;
	}
	bTriedArtMesh = true;

	EnemyMesh = LoadObject<UStaticMesh>(nullptr, *EnemyMeshPath);
	if (EnemyMesh == nullptr)
	{
		UE_LOG(LogWorldCombatView, Warning,
		       TEXT("[S10.8] enemy mesh missing, falling back to red cube: %s"), *EnemyMeshPath);
		return nullptr;
	}
	if (EnemyInstances != nullptr)
	{
		EnemyInstances->SetStaticMesh(EnemyMesh);
		// 正式资产的材质来自 /Game/Art/Materials/MI_SM_Detail_*，不要再套红色方块材质。
		EnemyInstances->SetMaterial(0, nullptr);
	}
	UE_LOG(LogWorldCombatView, Display, TEXT("[S10.8] enemy mesh loaded: %s"), *EnemyMeshPath);
	return EnemyMesh;
}

void AFactoryCombatView::EnsureMaterial()
{
	if (EnemyInstances == nullptr)
	{
		return;
	}
	if (EnemyMaterial != nullptr)
	{
		EnemyInstances->SetMaterial(0, EnemyMaterial);
		return;
	}
	if (BaseMaterial == nullptr)
	{
		BaseMaterial = LoadObject<UMaterialInterface>(nullptr, EnemyMaterialPath);
	}
	if (BaseMaterial == nullptr)
	{
		return;
	}
	EnemyMaterial = UMaterialInstanceDynamic::Create(BaseMaterial, this);
	if (EnemyMaterial != nullptr)
	{
		EnemyMaterial->SetVectorParameterValue(TEXT("Color"), EnemyColor);
		EnemyInstances->SetMaterial(0, EnemyMaterial);
	}
}

void AFactoryCombatView::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	SyncAccumulator += DeltaSeconds;
	if (SyncAccumulator < SyncIntervalSeconds)
	{
		return;
	}
	SyncAccumulator = 0.0f;

	const USimSubsystem* Sim = USimSubsystem::Get(this);
	if (Sim == nullptr || !Sim->IsRuntimeReady())
	{
		return;
	}
	ApplyCombat(Sim->GetCombat());
}

void AFactoryCombatView::ApplyCombat(const World::Game::FCombatModel& Combat)
{
	if (EnemyInstances == nullptr)
	{
		return;
	}
	const double StartSeconds = FPlatformTime::Seconds();

	// S10.8：有正式网格就用它（无网格才退回方块 + 红材质）。
	const bool bArt = GetEnemyMesh() != nullptr;
	if (!bArt)
	{
		EnsureMaterial();
	}
	if (bLoggedMesh == false)
	{
		bLoggedMesh = true;
		UE_LOG(LogWorldCombatView, Display,
		       TEXT("[S10.8] enemy view mesh: art=%d path=%s cap=%d"),
		       bArt ? 1 : 0, bArt ? *EnemyMeshPath : TEXT("<red cube fallback>"), MaxEnemies);
	}

	const USimSubsystem* Sim = USimSubsystem::Get(this);
	const World::Game::FSimRuntime* Runtime =
	    Sim != nullptr && Sim->IsRuntimeReady() ? &Sim->GetRuntime() : nullptr;

	EnemyInstances->ClearInstances();
	int32 Count = 0;
	int32 Alive = 0;
	for (const World::Game::FCombatEnemy& Enemy : Combat.GetEnemies())
	{
		if (!Enemy.IsAlive())
		{
			continue; // 死亡/不可见 → 不留实例
		}
		++Alive;
		if (Count >= MaxEnemies)
		{
			continue;
		}
		const int32 TileX = Enemy.TileX();
		const int32 TileY = Enemy.TileY();
		const float X = static_cast<float>(Enemy.XMilli) * 0.1f; // 毫格 → 厘米（1 格 = 100 cm）
		const float Y = static_cast<float>(Enemy.YMilli) * 0.1f;
		const float Ground =
		    Runtime != nullptr ? static_cast<float>(Runtime->GroundHeightCm(TileX, TileY)) : 0.0f;
		const float Yaw = FMath::RadiansToDegrees(
		    FMath::Atan2(static_cast<float>(Enemy.FacingYMilli), static_cast<float>(Enemy.FacingXMilli))) +
		    EnemyYawOffset;
		const FTransform Transform =
		    bArt ? FTransform(FRotator(0.0f, Yaw, 0.0f), FVector(X, Y, Ground), FVector::OneVector)
		         : FTransform(FRotator(0.0f, Yaw, 0.0f), FVector(X, Y, Ground + FallbackCubeHalfHeightCm),
		                      FVector(0.55f, 0.55f, 1.1f));
		EnemyInstances->AddInstance(Transform, /*bWorldSpace=*/true);
		++Count;
	}

	LastSyncMs = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	PeakSyncMs = FMath::Max(PeakSyncMs, LastSyncMs);
	++SyncCount;
	if (Count != LastSyncedEnemies)
	{
		UE_LOG(LogWorldCombatView, Display,
		       TEXT("[S10.8] enemy view: instances=%d alive=%d cap=%d art=%d sync_ms=%.3f"), Count, Alive,
		       MaxEnemies, bArt ? 1 : 0, LastSyncMs);
	}
	LastSyncedEnemies = Count;
}

int32 AFactoryCombatView::GetEnemyInstanceCount() const
{
	return EnemyInstances != nullptr ? EnemyInstances->GetInstanceCount() : 0;
}
