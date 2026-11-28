#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "WarehouseSubsystem.generated.h"

/**
 * Runtime-only world subsystem:
 *  - replaces every static forklift mesh in the loaded levels with a drivable AForklift
 *  - keeps a list of actors (pallets, boxes, packaging) that a forklift can pick up
 */
UCLASS()
class DEPOZIT_API UWarehouseSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

	/** Pickable actors whose location is within Radius of Location. */
	void GetPickablesNear(const FVector& Location, float Radius, TArray<AActor*>& Out) const;

	/** Every pickable actor currently in the world. */
	void GetAllPickables(TArray<AActor*>& Out) const;

	static bool IsPickable(const AActor* Actor);

private:
	void OnLevelAdded(ULevel* Level, UWorld* World);
	void ProcessLevel(ULevel* Level);

	TArray<TWeakObjectPtr<AActor>> Pickables;
	TSet<TWeakObjectPtr<ULevel>> ProcessedLevels;
	FDelegateHandle LevelAddedHandle;
};
