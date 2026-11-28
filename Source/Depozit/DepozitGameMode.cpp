#include "DepozitGameMode.h"
#include "DepozitCharacter.h"
#include "Forklift.h"
#include "UObject/ConstructorHelpers.h"

ADepozitGameMode::ADepozitGameMode()
{
	DefaultPawnClass = ADepozitCharacter::StaticClass();

	ForkliftClass = AForklift::StaticClass();
	static ConstructorHelpers::FClassFinder<AForklift> ForkliftBP(TEXT("/Game/Blueprints/BP_Forklift"));
	if (ForkliftBP.Succeeded())
	{
		ForkliftClass = ForkliftBP.Class;
	}
}
