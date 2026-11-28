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
};
