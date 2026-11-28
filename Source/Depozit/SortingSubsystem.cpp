#include "SortingSubsystem.h"

#include "WarehouseSubsystem.h"
#include "DepozitGameMode.h"

#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/Engine.h"
#include "Engine/LevelStreaming.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace SortingConst
{
	const TCHAR* MaterialPath = TEXT("/Game/Sorting/M_SortColor.M_SortColor");
	const TCHAR* CubePath = TEXT("/Engine/BasicShapes/Cube.Cube");

	constexpr float MinWaitSeconds = 1.f;     // let streaming levels and the warehouse subsystem settle
	constexpr float MaxWaitSeconds = 15.f;    // start anyway if some level never finishes streaming
	constexpr float ProgressInterval = 0.5f;

	constexpr float BandHeight = 30.f;
	constexpr float StripeWidth = 18.f;

	constexpr int32 HudKeyBase = 9201;
}

bool USortingSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE);
}

TStatId USortingSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(USortingSubsystem, STATGROUP_Tickables);
}

FLinearColor USortingSubsystem::GetColorValue(ESortColor Color)
{
	switch (Color)
	{
	case ESortColor::Red:    return FLinearColor(0.75f, 0.02f, 0.02f);
	case ESortColor::White:  return FLinearColor(0.85f, 0.85f, 0.85f);
	case ESortColor::Black:  return FLinearColor(0.015f, 0.015f, 0.015f);
	case ESortColor::Yellow: return FLinearColor(0.9f, 0.65f, 0.0f);
	case ESortColor::Blue:   return FLinearColor(0.02f, 0.08f, 0.75f);
	case ESortColor::Green:  return FLinearColor(0.03f, 0.45f, 0.04f);
	case ESortColor::Brown:  return FLinearColor(0.22f, 0.08f, 0.02f);
	default:                 return FLinearColor::Gray;
	}
}

const TCHAR* USortingSubsystem::GetColorName(ESortColor Color)
{
	switch (Color)
	{
	case ESortColor::Red:    return TEXT("ROSU");
	case ESortColor::White:  return TEXT("ALB");
	case ESortColor::Black:  return TEXT("NEGRU");
	case ESortColor::Yellow: return TEXT("GALBEN");
	case ESortColor::Blue:   return TEXT("ALBASTRU");
	case ESortColor::Green:  return TEXT("VERDE");
	case ESortColor::Brown:  return TEXT("MARO");
	default:                 return TEXT("?");
	}
}

ESortColor USortingSubsystem::GetBoxColor(const AActor* Actor) const
{
	const ESortColor* Found = ActorColors.Find(Actor);
	return Found ? *Found : ESortColor::Count;
}

void USortingSubsystem::Tick(float DeltaTime)
{
	using namespace SortingConst;

	UWorld* World = GetWorld();
	if (!World || !World->HasBegunPlay())
	{
		return;
	}

	if (!bSetUp)
	{
		WaitTime += DeltaTime;
		if (WaitTime >= MinWaitSeconds && (AreLevelsReady() || WaitTime >= MaxWaitSeconds))
		{
			SetupGame();
		}
		return;
	}

	ProgressTimer -= DeltaTime;
	if (ProgressTimer <= 0.f)
	{
		ProgressTimer = ProgressInterval;
		UpdateProgress();
	}
}

bool USortingSubsystem::AreLevelsReady() const
{
	for (const ULevelStreaming* Streaming : GetWorld()->GetStreamingLevels())
	{
		if (Streaming && Streaming->ShouldBeLoaded() && !Streaming->IsLevelVisible())
		{
			return false;
		}
	}
	return true;
}

// ---------------------------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------------------------

namespace
{
	/** Name used to recognise an actor (mesh name for static mesh actors, class name otherwise). */
	FString GetSortName(const AActor* Actor)
	{
		if (const AStaticMeshActor* SMA = Cast<AStaticMeshActor>(Actor))
		{
			const UStaticMesh* Mesh = SMA->GetStaticMeshComponent() ? SMA->GetStaticMeshComponent()->GetStaticMesh() : nullptr;
			return Mesh ? Mesh->GetName() : FString();
		}
		return Actor->GetClass()->GetName();
	}

	/** Boxes get painted; bare pallets, trolleys and pallet jacks don't. */
	bool IsSortableBox(const AActor* Actor)
	{
		const FString Name = GetSortName(Actor);
		if (Name.Contains(TEXT("Trolley")) || Name.Contains(TEXT("Jack")))
		{
			return false;
		}
		return Name.Contains(TEXT("Box")) || Name.Contains(TEXT("Packaging")) || Name.Contains(TEXT("Container"));
	}

	template <typename T>
	void Shuffle(TArray<T>& Array)
	{
		for (int32 i = Array.Num() - 1; i > 0; --i)
		{
			Array.Swap(i, FMath::RandRange(0, i));
		}
	}
}

void USortingSubsystem::SetupGame()
{
	bSetUp = true;
	UWorld* World = GetWorld();
	StartTime = World->GetTimeSeconds();

	ColorMaterial = LoadObject<UMaterialInterface>(nullptr, SortingConst::MaterialPath);
	CubeMesh = LoadObject<UStaticMesh>(nullptr, SortingConst::CubePath);
	if (!ColorMaterial)
	{
		UE_LOG(LogTemp, Warning, TEXT("Sorting: missing material %s, boxes and racks won't be coloured."), SortingConst::MaterialPath);
	}

	FindSections();
	if (Sections.Num() == 0)
	{
		UE_LOG(LogTemp, Warning, TEXT("Sorting: no rack sections found."));
		return;
	}

	TArray<FLoad> Candidates;
	BuildLoads(Candidates);
	AssignColors(Candidates);

	for (FLoad& Load : Loads)
	{
		for (const TWeakObjectPtr<AActor>& Weak : Load.Members)
		{
			if (AActor* Member = Weak.Get())
			{
				ActorColors.Add(Member, Load.Color);
				if (IsSortableBox(Member))
				{
					PaintBox(Member, Load.Color);
				}
			}
		}
		++TotalPerColor[(int32)Load.Color];
	}
	Total = Loads.Num();

	for (FSection& Section : Sections)
	{
		MarkSection(Section);
	}

	UE_LOG(LogTemp, Log, TEXT("Sorting: %d rack sections, %d loads on the racks, %d loads to sort."), Sections.Num(), Candidates.Num(), Total);
	UpdateProgress();
}

void USortingSubsystem::FindSections()
{
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		AActor* Actor = *It;
		if (!IsValid(Actor) || !Actor->GetClass()->GetName().Contains(TEXT("Scaffolding")))
		{
			continue;
		}
		const FBox Local = Actor->CalculateComponentsBoundingBoxInLocalSpace(true);
		if (!Local.IsValid || Local.GetSize().X < 50.f || Local.GetSize().Y < 50.f)
		{
			continue;
		}
		FSection& Section = Sections.AddDefaulted_GetRef();
		Section.Actor = Actor;
		Section.Transform = Actor->GetActorTransform();
		Section.LocalBounds = Local;
	}

	// All section blueprints are built the same way: find which local axis the beams run along
	// from the clearly elongated ones (some end sections are almost square).
	int32 AlongX = 0, AlongY = 0;
	for (const FSection& Section : Sections)
	{
		const FVector Size = Section.LocalBounds.GetSize();
		AlongX += Size.X > Size.Y * 1.5f;
		AlongY += Size.Y > Size.X * 1.5f;
	}
	bBeamsAlongX = AlongX >= AlongY;

	// Neighbouring sections get different colours: walk them in a stable spatial order,
	// starting from a random colour so the layout changes between games.
	Sections.Sort([](const FSection& A, const FSection& B)
	{
		const FVector LA = A.Transform.GetLocation();
		const FVector LB = B.Transform.GetLocation();
		const int32 RowA = FMath::RoundToInt(LA.Y / 200.f);
		const int32 RowB = FMath::RoundToInt(LB.Y / 200.f);
		return RowA != RowB ? RowA < RowB : LA.X < LB.X;
	});
	const int32 NumColors = (int32)ESortColor::Count;
	const int32 Offset = FMath::RandRange(0, NumColors - 1);
	for (int32 i = 0; i < Sections.Num(); ++i)
	{
		Sections[i].Color = (ESortColor)((i + Offset) % NumColors);
	}
}

void USortingSubsystem::BuildLoads(TArray<FLoad>& Out) const
{
	TArray<AActor*> Pickables;
	if (const UWarehouseSubsystem* Warehouse = GetWorld()->GetSubsystem<UWarehouseSubsystem>())
	{
		Warehouse->GetAllPickables(Pickables);
	}
	Pickables.RemoveAll([](const AActor* Actor) { return !IsValid(Actor) || Actor->GetAttachParentActor(); });

	TArray<FBox> Bounds;
	Bounds.Reserve(Pickables.Num());
	for (const AActor* Actor : Pickables)
	{
		Bounds.Add(Actor->GetComponentsBoundingBox(true));
	}

	// "A rests on B": same rule the forklift uses to pick up a whole stack.
	auto RestsOn = [&Bounds](int32 A, int32 B)
	{
		const FBox& Top = Bounds[A];
		const FBox& Base = Bounds[B];
		const FVector C = Top.GetCenter();
		return FMath::Abs(Top.Min.Z - Base.Max.Z) <= 12.f &&
			C.X >= Base.Min.X - 5.f && C.X <= Base.Max.X + 5.f &&
			C.Y >= Base.Min.Y - 5.f && C.Y <= Base.Max.Y + 5.f;
	};

	// Spatial hash so finding neighbours doesn't test every pair.
	constexpr float Cell = 400.f;
	TMultiMap<FIntPoint, int32> Grid;
	auto CellOf = [](const FVector& P) { return FIntPoint(FMath::FloorToInt(P.X / Cell), FMath::FloorToInt(P.Y / Cell)); };
	for (int32 i = 0; i < Pickables.Num(); ++i)
	{
		Grid.Add(CellOf(Bounds[i].GetCenter()), i);
	}
	auto ForNeighbours = [&](int32 i, TFunctionRef<void(int32)> Fn)
	{
		const FIntPoint C = CellOf(Bounds[i].GetCenter());
		for (int32 dx = -1; dx <= 1; ++dx)
		{
			for (int32 dy = -1; dy <= 1; ++dy)
			{
				for (auto It = Grid.CreateConstKeyIterator(C + FIntPoint(dx, dy)); It; ++It)
				{
					if (It.Value() != i)
					{
						Fn(It.Value());
					}
				}
			}
		}
	};

	for (int32 i = 0; i < Pickables.Num(); ++i)
	{
		bool bSupported = false;
		ForNeighbours(i, [&](int32 j) { bSupported |= RestsOn(i, j); });
		if (bSupported)
		{
			continue; // not the bottom of a stack
		}

		const int32 HomeSection = FindSectionFor(Pickables[i]);
		if (HomeSection == INDEX_NONE)
		{
			continue; // on the floor: stays neutral, room to manoeuvre
		}

		// Gather the stack on top of this root.
		TArray<int32> Stack = { i };
		for (int32 k = 0; k < Stack.Num() && Stack.Num() < 32; ++k)
		{
			const int32 Base = Stack[k];
			ForNeighbours(Base, [&](int32 j)
			{
				if (!Stack.Contains(j) && RestsOn(j, Base))
				{
					Stack.Add(j);
				}
			});
		}

		bool bHasBox = false;
		FBox LoadBounds(ForceInit);
		FLoad Load;
		Load.Root = Pickables[i];
		Load.HomeSection = HomeSection;
		for (const int32 Index : Stack)
		{
			Load.Members.Add(Pickables[Index]);
			LoadBounds += Bounds[Index];
			bHasBox |= IsSortableBox(Pickables[Index]);
		}
		if (!bHasBox)
		{
			continue; // empty pallets aren't part of the game
		}

		// Loads only swap colours with loads of about the same footprint and height.
		const FVector Footprint = Bounds[i].GetSize();
		Load.SizeKey = FIntVector(
			FMath::RoundToInt(FMath::Max(Footprint.X, Footprint.Y) / 20.f),
			FMath::RoundToInt(FMath::Min(Footprint.X, Footprint.Y) / 20.f),
			FMath::RoundToInt(LoadBounds.GetSize().Z / 30.f));
		Out.Add(MoveTemp(Load));
	}
}

void USortingSubsystem::AssignColors(TArray<FLoad>& Candidates)
{
	const int32 NumColors = (int32)ESortColor::Count;
	int32 Wanted = 21;
	if (const ADepozitGameMode* GameMode = GetWorld()->GetAuthGameMode<ADepozitGameMode>())
	{
		Wanted = GameMode->LoadsToSort;
	}

	// Prefer the most common load size, so the colours can be mixed freely between them.
	TMap<FIntVector, int32> SizeCount;
	for (const FLoad& Load : Candidates)
	{
		++SizeCount.FindOrAdd(Load.SizeKey);
	}
	FIntVector Common = FIntVector::ZeroValue;
	int32 CommonCount = -1;
	for (const TPair<FIntVector, int32>& Pair : SizeCount)
	{
		if (Pair.Value > CommonCount)
		{
			Common = Pair.Key;
			CommonCount = Pair.Value;
		}
	}

	// Pick the same number of loads from the racks of every colour.
	TArray<int32> Pool[(int32)ESortColor::Count];
	for (int32 i = 0; i < Candidates.Num(); ++i)
	{
		Pool[(int32)Sections[Candidates[i].HomeSection].Color].Add(i);
	}
	TArray<int32> Chosen;
	for (int32 c = 0; c < NumColors; ++c)
	{
		Shuffle(Pool[c]);
		Pool[c].StableSort([&](int32 A, int32 B)
		{
			return (Candidates[A].SizeKey == Common) > (Candidates[B].SizeKey == Common);
		});
		const int32 Quota = Wanted / NumColors + (c < Wanted % NumColors ? 1 : 0);
		for (int32 k = 0; k < Quota && k < Pool[c].Num(); ++k)
		{
			Chosen.Add(Pool[c][k]);
		}
	}

	// Each chosen load brings one "place" of its rack's colour. Shuffle those colours between
	// loads of the same size: every colour keeps exactly enough room of the right size.
	TMap<FIntVector, TArray<int32>> Groups;
	for (const int32 Index : Chosen)
	{
		Groups.FindOrAdd(Candidates[Index].SizeKey).Add(Index);
	}
	for (TPair<FIntVector, TArray<int32>>& Group : Groups)
	{
		TArray<int32>& Members = Group.Value;
		TArray<ESortColor> Colors;
		for (const int32 Index : Members)
		{
			Colors.Add(Sections[Candidates[Index].HomeSection].Color);
		}
		Shuffle(Colors);

		// Avoid loads that start already on a rack of their colour, when a swap can fix it.
		for (int32 a = 0; a < Members.Num(); ++a)
		{
			const ESortColor HomeA = Sections[Candidates[Members[a]].HomeSection].Color;
			if (Colors[a] != HomeA)
			{
				continue;
			}
			for (int32 b = 0; b < Members.Num(); ++b)
			{
				const ESortColor HomeB = Sections[Candidates[Members[b]].HomeSection].Color;
				if (b != a && Colors[b] != HomeA && Colors[a] != HomeB)
				{
					Colors.Swap(a, b);
					break;
				}
			}
		}

		for (int32 k = 0; k < Members.Num(); ++k)
		{
			FLoad& Load = Candidates[Members[k]];
			Load.Color = Colors[k];
			Loads.Add(Load);
		}
	}
}

void USortingSubsystem::PaintBox(AActor* Box, ESortColor Color)
{
	if (!ColorMaterial)
	{
		return;
	}

	static const FName DetailParam(TEXT("DetailTexture"));
	static const FName NormalParam(TEXT("NormalTexture"));
	static const FName ColorParam(TEXT("Color"));

	TInlineComponentArray<UStaticMeshComponent*> Meshes(Box);
	for (UStaticMeshComponent* Mesh : Meshes)
	{
		for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
		{
			UMaterialInterface* Original = Mesh->GetMaterial(Slot);
			if (!Original)
			{
				continue;
			}
			// Leave plastic wrap (translucent) and pallet wood as they are.
			const EBlendMode Blend = Original->GetBlendMode();
			if (Blend != BLEND_Opaque && Blend != BLEND_Masked)
			{
				continue;
			}
			if (Original->GetName().Contains(TEXT("Pallet")))
			{
				continue;
			}

			UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(ColorMaterial, Mesh);
			MID->SetVectorParameterValue(ColorParam, GetColorValue(Color));

			// Keep the cardboard detail of the original texture.
			UTexture* Texture = nullptr;
			if (Original->GetTextureParameterValue(FMaterialParameterInfo(FName(TEXT("Base Color Texture"))), Texture) && Texture)
			{
				MID->SetTextureParameterValue(DetailParam, Texture);
			}
			Texture = nullptr;
			if (Original->GetTextureParameterValue(FMaterialParameterInfo(FName(TEXT("Normal Texture"))), Texture) && Texture)
			{
				MID->SetTextureParameterValue(NormalParam, Texture);
			}
			Mesh->SetMaterial(Slot, MID);
		}
	}
}

void USortingSubsystem::MarkSection(FSection& Section)
{
	using namespace SortingConst;

	AActor* Actor = Section.Actor.Get();
	if (!Actor || !CubeMesh || !Actor->GetRootComponent())
	{
		return;
	}

	const FLinearColor Value = GetColorValue(Section.Color);
	UMaterialInstanceDynamic* MID = nullptr;
	if (ColorMaterial)
	{
		MID = UMaterialInstanceDynamic::Create(ColorMaterial, Actor);
		MID->SetVectorParameterValue(TEXT("Color"), Value);
		MID->SetScalarParameterValue(TEXT("DetailStrength"), 0.f);
		MID->SetScalarParameterValue(TEXT("EmissiveStrength"), Section.Color == ESortColor::Black ? 0.f : 0.6f);
		MID->SetScalarParameterValue(TEXT("Roughness"), 0.5f);
	}

	// Long side = along the beams; the rack is loaded from both faces across the short side.
	const FBox& L = Section.LocalBounds;
	const FVector Size = L.GetSize();
	const bool bAlongX = bBeamsAlongX;
	const FVector Along = bAlongX ? FVector::ForwardVector : FVector::RightVector;
	const FVector Across = bAlongX ? FVector::RightVector : FVector::ForwardVector;
	const float Length = (bAlongX ? Size.X : Size.Y) * 0.9f;
	const float HalfDepth = (bAlongX ? Size.Y : Size.X) * 0.5f;
	const FVector Center = L.GetCenter();

	auto AddBox = [&](const FVector& LocalCenter, const FVector& LocalSize)
	{
		UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(Actor);
		Comp->SetMobility(EComponentMobility::Movable);
		Comp->SetStaticMesh(CubeMesh);
		Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Comp->SetCastShadow(false);
		Comp->SetCanEverAffectNavigation(false);
		if (MID)
		{
			Comp->SetMaterial(0, MID);
		}
		Comp->SetupAttachment(Actor->GetRootComponent());
		Comp->RegisterComponent();
		// The cube mesh is 100 cm, centred on its pivot.
		const FTransform LocalTransform(FQuat::Identity, LocalCenter, LocalSize / 100.f);
		Comp->SetWorldTransform(LocalTransform * Section.Transform);
		Actor->AddInstanceComponent(Comp);
	};

	const FLinearColor TextColor = (Section.Color == ESortColor::White || Section.Color == ESortColor::Yellow)
		? FLinearColor::Black : FLinearColor::White;

	for (const float Side : { 1.f, -1.f })
	{
		const FVector Face = Center + Across * (Side * (HalfDepth + 2.f));
		if (IsFaceBlocked(Section, Center + Across * (Side * (HalfDepth + 60.f)), Across * Side))
		{
			continue; // back to back with another rack: nobody sees this side
		}

		// Coloured band at the top of the section, with the colour's name on it.
		const FVector BandCenter(Face.X, Face.Y, L.Max.Z - BandHeight * 0.5f);
		const FVector BandSize = Along * Length + Across * 3.f + FVector(0.f, 0.f, BandHeight);
		AddBox(BandCenter, BandSize);

		UTextRenderComponent* Text = NewObject<UTextRenderComponent>(Actor);
		Text->SetMobility(EComponentMobility::Movable);
		Text->SetText(FText::FromString(GetColorName(Section.Color)));
		Text->SetTextRenderColor(TextColor.ToFColor(true));
		Text->SetHorizontalAlignment(EHTA_Center);
		Text->SetVerticalAlignment(EVRTA_TextCenter);
		Text->SetWorldSize(BandHeight * 0.8f);
		Text->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Text->SetCastShadow(false);
		Text->SetupAttachment(Actor->GetRootComponent());
		Text->RegisterComponent();
		// Text faces +X by default: turn it to face out of this side of the rack.
		const FVector Out = Across * Side;
		const FVector TextPos = BandCenter + Out * 2.5f;
		const FTransform TextLocal(Out.Rotation(), TextPos);
		Text->SetWorldTransform(FTransform(TextLocal.GetRotation(), TextLocal.GetLocation()) * Section.Transform);
		Actor->AddInstanceComponent(Text);

		// Line on the floor in front of this face.
		const FVector StripeCenter = Center + Across * (Side * (HalfDepth + 25.f));
		AddBox(FVector(StripeCenter.X, StripeCenter.Y, L.Min.Z + 0.6f), Along * Length + Across * StripeWidth + FVector(0.f, 0.f, 1.f));
	}
}

bool USortingSubsystem::IsFaceBlocked(const FSection& Section, const FVector& LocalPoint, const FVector& LocalDir) const
{
	const FVector World = Section.Transform.TransformPosition(LocalPoint);
	for (const FSection& Other : Sections)
	{
		if (&Other == &Section || !Other.Actor.IsValid())
		{
			continue;
		}
		const FVector P = Other.Transform.InverseTransformPosition(World);
		const FBox& L = Other.LocalBounds;
		if (P.X >= L.Min.X && P.X <= L.Max.X && P.Y >= L.Min.Y && P.Y <= L.Max.Y)
		{
			return true;
		}
	}
	return false;
}

// ---------------------------------------------------------------------------------------------
// Progress
// ---------------------------------------------------------------------------------------------

int32 USortingSubsystem::FindSectionFor(const AActor* Box) const
{
	const FVector Point = Box->GetComponentsBoundingBox(true).GetCenter();
	for (int32 i = 0; i < Sections.Num(); ++i)
	{
		const FSection& Section = Sections[i];
		if (!Section.Actor.IsValid())
		{
			continue;
		}
		const FVector P = Section.Transform.InverseTransformPosition(Point);
		const FBox& L = Section.LocalBounds;
		if (P.X >= L.Min.X && P.X <= L.Max.X && P.Y >= L.Min.Y && P.Y <= L.Max.Y && P.Z >= L.Min.Z && P.Z <= L.Max.Z)
		{
			return i;
		}
	}
	return INDEX_NONE;
}

void USortingSubsystem::UpdateProgress()
{
	using namespace SortingConst;

	Sorted = 0;
	FMemory::Memzero(SortedPerColor);
	for (const FLoad& Load : Loads)
	{
		const AActor* Root = Load.Root.Get();
		if (!Root || Root->GetAttachParentActor())
		{
			continue; // gone, or still on the forks
		}
		const int32 SectionIndex = FindSectionFor(Root);
		if (SectionIndex != INDEX_NONE && Sections[SectionIndex].Color == Load.Color)
		{
			++Sorted;
			++SortedPerColor[(int32)Load.Color];
		}
	}

	if (!GEngine || Total == 0)
	{
		return;
	}

	if (!bWon && Sorted == Total)
	{
		bWon = true;
		const int32 Seconds = FMath::RoundToInt(GetWorld()->GetTimeSeconds() - StartTime);
		GEngine->AddOnScreenDebugMessage(HudKeyBase + 9, 30.f, FColor::Green,
			FString::Printf(TEXT("FELICITARI! Toate incarcaturile sunt sortate (%d min %02d s)."), Seconds / 60, Seconds % 60), true, FVector2D(2.f, 2.f));
	}

	const float Duration = ProgressInterval + 0.2f;
	FString PerColor;
	for (int32 c = 0; c < (int32)ESortColor::Count; ++c)
	{
		if (TotalPerColor[c] > 0)
		{
			PerColor += FString::Printf(TEXT("%s %d/%d   "), GetColorName((ESortColor)c), SortedPerColor[c], TotalPerColor[c]);
		}
	}
	GEngine->AddOnScreenDebugMessage(HudKeyBase + 1, Duration, FColor::Silver, PerColor);
	GEngine->AddOnScreenDebugMessage(HudKeyBase, Duration, bWon ? FColor::Green : FColor::Cyan,
		FString::Printf(TEXT("Sortare: %d / %d incarcaturi pe raftul culorii lor"), Sorted, Total));
}
