// world - E2a wind: one owner for MPC_Wind, so every vegetation material animates from a
// single place instead of each material hard-coding its own phase.
//
// Why a subsystem and not per-material parameters: E2b/E2c scatter thousands of instances
// across several materials (cards, meshes, impostors). Changing the wind then has to be one
// call, not a loop over material instances, and the demo must be able to dial it from the
// console while looking at the screen.
//
//   world.env.wind [Strength] [Speed] [Gust]      MPC_Wind Strength / Speed / Gust
//   world.env.winddir <X> <Y>                     MPC_Wind WindDirection (world XY)
//   world.env.windinfo                            current state as one log line
//   world.env.windreset                           back to the E2a defaults
//
// Time is NOT pushed from the CPU: materials read the Time node, scaled by MPC_Wind.Speed
// and offset by MPC_Wind.TimeOffset. That keeps the tick cost at zero and still lets the
// demo speed the wind up or freeze it (Speed = 0).
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/ObjectMacros.h"

#include "FactoryWindSubsystem.generated.h"

class UMaterialParameterCollection;

UCLASS()
class UFactoryWindSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** E2b entry point. Direction is world XY (Z ignored); it is normalised here. */
	UFUNCTION(BlueprintCallable, Category = "World|Environment|Wind")
	void SetWind(float InStrength, float InSpeed, float InGust, const FVector& InDirection);

	UFUNCTION(BlueprintCallable, Category = "World|Environment|Wind")
	void SetWindDirection(const FVector& InDirection);

	UFUNCTION(BlueprintCallable, Category = "World|Environment|Wind")
	void SetWindStrength(float InStrength);

	/** Pushes the stored values into MPC_Wind. Called automatically on every setter. */
	UFUNCTION(BlueprintCallable, Category = "World|Environment|Wind")
	void ApplyToCollection();

	UFUNCTION(BlueprintPure, Category = "World|Environment|Wind")
	float GetWindStrength() const { return Strength; }

	UFUNCTION(BlueprintPure, Category = "World|Environment|Wind")
	float GetWindSpeed() const { return Speed; }

	UFUNCTION(BlueprintPure, Category = "World|Environment|Wind")
	float GetWindGust() const { return Gust; }

	UFUNCTION(BlueprintPure, Category = "World|Environment|Wind")
	FVector GetWindDirection() const { return Direction; }

	/** "strength=1.00 speed=1.00 gust=0.35 dir=(1.00,0.00) applied=1" */
	FString DescribeState() const;

	UFUNCTION(BlueprintCallable, Category = "World|Environment|Wind")
	void ResetToDefaults();

	/** Loads /Game/Environment/Materials/MPC_Wind once; null when the E2a import has not run. */
	UMaterialParameterCollection* GetWindCollection() const { return WindCollection; }

	static FString CollectionPath();

private:
	UPROPERTY(Transient)
	TObjectPtr<UMaterialParameterCollection> WindCollection = nullptr;

	float Strength = 1.0f;
	/**
	 * E9 (user "草的摇摆太快了"): 1.0 -> 0.40, matching FactoryWindSubsystem.cpp's DefaultSpeed.
	 * This initialiser is what the collection actually gets at world start (Initialize() pushes
	 * these members), so both places have to agree - verified at runtime by world.e9wind.
	 */
	float Speed = 0.40f;
	float Gust = 0.35f;
	FVector Direction = FVector(1.0f, 0.0f, 0.0f);
	FVector PendingDirection = FVector::ZeroVector;
	bool bApplied = false;
};
