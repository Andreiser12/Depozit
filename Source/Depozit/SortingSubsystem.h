#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SortingSubsystem.generated.h"

class UMaterialInterface;
class UStaticMesh;

/** The colours boxes are sorted by. */
UENUM(BlueprintType)
enum class ESortColor : uint8
{
	Red,
	White,
	Black,
	Yellow,
	Blue,
	Green,
	Brown,
	Count UMETA(Hidden)
};

/**
 * Sorting game:
 *  - every rack section gets one of the colours, shown on the rack (coloured band + name, floor line)
 *  - some loads on the racks (a pallet + what's stacked on it, or a lone box) get random colours,
 *    shuffled only between loads of the same size so every colour always has room on its racks
 *  - the player moves them with the forklift until every load sits on a rack of its own colour
 */
UCLASS()
class DEPOZIT_API USortingSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	static FLinearColor GetColorValue(ESortColor Color);
	static const TCHAR* GetColorName(ESortColor Color);

	/** Colour of a load (its bottom actor or anything stacked on it), or Count if it isn't part of the game. */
	ESortColor GetBoxColor(const AActor* Actor) const;

private:
	struct FSection
	{
		TWeakObjectPtr<AActor> Actor;
		FTransform Transform;
		FBox LocalBounds;
		ESortColor Color = ESortColor::Red;
	};

	struct FLoad
	{
		TWeakObjectPtr<AActor> Root;          // the actor at the bottom (pallet or lone box)
		TArray<TWeakObjectPtr<AActor>> Members; // root + everything stacked on it
		int32 HomeSection = INDEX_NONE;
		FIntVector SizeKey;
		ESortColor Color = ESortColor::Red;
	};

	bool AreLevelsReady() const;
	void SetupGame();
	void FindSections();
	void BuildLoads(TArray<FLoad>& Out) const;
	void AssignColors(TArray<FLoad>& Candidates);
	bool IsFaceBlocked(const FSection& Section, const FVector& LocalPoint, const FVector& LocalDir) const;
	void MarkSection(FSection& Section);
	void PaintBox(AActor* Box, ESortColor Color);
	int32 FindSectionFor(const AActor* Box) const;
	void UpdateProgress();

	TArray<FSection> Sections;
	TArray<FLoad> Loads;
	TMap<TWeakObjectPtr<AActor>, ESortColor> ActorColors;
	/** Local axis the beams run along (same for every section blueprint). */
	bool bBeamsAlongX = true;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> ColorMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> CubeMesh;

	bool bSetUp = false;
	bool bWon = false;
	float WaitTime = 0.f;
	float ProgressTimer = 0.f;
	double StartTime = 0.0;

	int32 Sorted = 0;
	int32 Total = 0;
	int32 SortedPerColor[(int32)ESortColor::Count] = {};
	int32 TotalPerColor[(int32)ESortColor::Count] = {};
};
