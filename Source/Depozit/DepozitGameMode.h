#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "DepozitGameMode.generated.h"

class AForklift;

UCLASS()
class DEPOZIT_API ADepozitGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ADepozitGameMode();

	/** Class spawned in place of the decorative forklift meshes. Defaults to BP_Forklift, edit its Class Defaults to tune the forklift. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Warehouse")
	TSubclassOf<AForklift> ForkliftClass;

	/** How many loads (a pallet with what is stacked on it, or a lone box) get a colour and must be sorted. Spread evenly over the colours. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Sorting", meta = (ClampMin = "1"))
	int32 LoadsToSort = 21;
};
