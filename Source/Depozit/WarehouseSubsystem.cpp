#include "WarehouseSubsystem.h"

#include "Forklift.h"
#include "DepozitGameMode.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/Pawn.h"

bool UWarehouseSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE);
}

void UWarehouseSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	LevelAddedHandle = FWorldDelegates::LevelAddedToWorld.AddUObject(this, &UWarehouseSubsystem::OnLevelAdded);

	for (ULevel* Level : InWorld.GetLevels())
	{
		ProcessLevel(Level);
	}
}

void UWarehouseSubsystem::Deinitialize()
{
	FWorldDelegates::LevelAddedToWorld.Remove(LevelAddedHandle);
	Super::Deinitialize();
}

void UWarehouseSubsystem::OnLevelAdded(ULevel* Level, UWorld* World)
{
	if (World == GetWorld() && World->HasBegunPlay())
	{
		ProcessLevel(Level);
	}
}

void UWarehouseSubsystem::ProcessLevel(ULevel* Level)
{
	if (!Level || ProcessedLevels.Contains(Level))
	{
		return;
	}
	ProcessedLevels.Add(Level);

	TArray<AStaticMeshActor*> StaticForklifts;

	for (AActor* Actor : Level->Actors)
	{
		if (!IsValid(Actor))
		{
			continue;
		}

		if (AStaticMeshActor* SMA = Cast<AStaticMeshActor>(Actor))
		{
			const UStaticMesh* Mesh = SMA->GetStaticMeshComponent() ? SMA->GetStaticMeshComponent()->GetStaticMesh() : nullptr;
			if (Mesh && Mesh->GetName().Contains(TEXT("Standing_Forklift")))
			{
				StaticForklifts.Add(SMA);
				continue;
			}
		}

		if (IsPickable(Actor))
		{
			Pickables.Add(Actor);
		}
	}

	// Swap decorative forklifts for drivable ones at the same spot.
	UWorld* World = GetWorld();

	TSubclassOf<AForklift> ForkliftClass = AForklift::StaticClass();
	if (const ADepozitGameMode* GameMode = World->GetAuthGameMode<ADepozitGameMode>())
	{
		if (GameMode->ForkliftClass)
		{
			ForkliftClass = GameMode->ForkliftClass;
		}
	}

	for (AStaticMeshActor* SMA : StaticForklifts)
	{
		const FTransform Pivot = SMA->GetActorTransform();

		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AForklift* Forklift = World->SpawnActor<AForklift>(ForkliftClass, Pivot, Params))
		{
			Forklift->PlaceAtMeshPivot(Pivot);
			SMA->Destroy();
		}
	}
}

bool UWarehouseSubsystem::IsPickable(const AActor* Actor)
{
	if (!Actor || Actor->IsA<APawn>() || !Actor->GetRootComponent())
	{
		return false;
	}

	FString Name;
	if (const AStaticMeshActor* SMA = Cast<AStaticMeshActor>(Actor))
	{
		const UStaticMesh* Mesh = SMA->GetStaticMeshComponent() ? SMA->GetStaticMeshComponent()->GetStaticMesh() : nullptr;
		if (!Mesh)
		{
			return false;
		}
		Name = Mesh->GetName();
	}
	else
	{
		Name = Actor->GetClass()->GetName();
		if (!Name.StartsWith(TEXT("BP_")))
		{
			return false;
		}
	}

	static const TCHAR* Keywords[] = { TEXT("Pallet"), TEXT("Box"), TEXT("Packaging"), TEXT("Container") };
	bool bMatch = false;
	for (const TCHAR* Keyword : Keywords)
	{
		if (Name.Contains(Keyword))
		{
			bMatch = true;
			break;
		}
	}
	if (!bMatch || Name.Contains(TEXT("Scaffolding")) || Name.Contains(TEXT("Forklift")))
	{
		return false;
	}

	// Ignore anything too big to be carried.
	const FBox Bounds = Actor->GetComponentsBoundingBox(true);
	if (!Bounds.IsValid)
	{
		return false;
	}
	const FVector Extent = Bounds.GetExtent();
	return Extent.X <= 150.f && Extent.Y <= 150.f && Extent.Z <= 175.f;
}

void UWarehouseSubsystem::GetPickablesNear(const FVector& Location, float Radius, TArray<AActor*>& Out) const
{
	const float RadiusSq = Radius * Radius;
	for (const TWeakObjectPtr<AActor>& Weak : Pickables)
	{
		AActor* Actor = Weak.Get();
		if (Actor && FVector::DistSquared(Actor->GetActorLocation(), Location) <= RadiusSq)
		{
			Out.Add(Actor);
		}
	}
}

void UWarehouseSubsystem::GetAllPickables(TArray<AActor*>& Out) const
{
	for (const TWeakObjectPtr<AActor>& Weak : Pickables)
	{
		if (AActor* Actor = Weak.Get())
		{
			Out.Add(Actor);
		}
	}
}
