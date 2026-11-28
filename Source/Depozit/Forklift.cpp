#include "Forklift.h"

#include "DepozitCharacter.h"
#include "ForkliftDriverAnimInstance.h"
#include "WarehouseSubsystem.h"

#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "KismetProceduralMeshLibrary.h"
#include "Misc/ScopeExit.h"
#include "ProceduralMeshComponent.h"
#include "StaticMeshResources.h"
#include "UObject/ConstructorHelpers.h"

namespace ForkliftConst
{
	// All in the forklift mesh's local space (X = forward towards the forks, origin on the floor).
	// Values measured on SM_WM00246-Standing_Forklift_Extended.
	// Collision box around the body + mast (the straddle legs and forks are left out so the
	// forks can slide under pallets). Covers the extended mast up to ~580 cm.
	const FVector BoxCenter(-28.f, 0.f, 293.f);
	const FVector BoxExtent(84.f, 72.f, 287.f);

	// Mesh split: in section 1, connected pieces fully in front of / above these limits are
	// the fork carriage (+ reach linkage); the rest of section 1 is the inner mast.
	constexpr int32 ForkSection = 1;
	constexpr float ForkMinX = 15.f;
	constexpr float ForkMinZ = 495.f;

	// The model has the forks raised to ~500 cm; this brings them down to the floor at Lift = 0.
	constexpr float ForkBaseOffset = -496.f;
	constexpr float TineTopZ = 504.f;      // top of the tines (mesh space, before offset)
	constexpr float ForkProbeX = 154.f;    // middle of the tines
	constexpr float CarriageTopZ = 596.f;
	constexpr float MastTopZ = 574.f;

	// Telescoping mast stage: a slightly slimmer copy of the inner mast that rises when the
	// carriage would otherwise go above it.
	const FVector MastCenter(12.f, 0.f, 0.f);
	constexpr float MastStageScale = 0.95f;

	constexpr float TurnPivotX = 90.f;     // front load wheels
	const FVector CabEye(-75.f, 0.f, 215.f);

	constexpr double TransitionCooldown = 0.5;

	// Collision shapes built from the mesh.
	const float BodyFrontX = BoxCenter.X + BoxExtent.X; // front face of the body box
	constexpr float ChassisMaxZ = 40.f;     // legs / low chassis parts are below this
	constexpr float CollisionSkin = 0.5f;   // query boxes are this much smaller than the shapes
	constexpr float DriveCargoBottomInset = 3.f; // cargo resting low may scrape the floor while driving
	constexpr float MaxDepenetration = 10.f;
}

AForklift::AForklift()
{
	using namespace ForkliftConst;

	PrimaryActorTick.bCanEverTick = true;
	AutoPossessPlayer = EAutoReceiveInput::Disabled;
	bUseControllerRotationYaw = false;
	bUseControllerRotationPitch = false;
	bUseControllerRotationRoll = false;

	Collision = CreateDefaultSubobject<UBoxComponent>(TEXT("Collision"));
	Collision->InitBoxExtent(BoxExtent);
	Collision->SetCollisionProfileName(TEXT("Pawn"));
	Collision->SetCanEverAffectNavigation(false);
	RootComponent = Collision;

	MeshRoot = CreateDefaultSubobject<USceneComponent>(TEXT("MeshRoot"));
	MeshRoot->SetupAttachment(Collision);
	MeshRoot->SetRelativeLocation(-BoxCenter);

	auto MakeProcMesh = [this](const TCHAR* Name, USceneComponent* Parent)
	{
		UProceduralMeshComponent* Comp = CreateDefaultSubobject<UProceduralMeshComponent>(Name);
		Comp->SetupAttachment(Parent);
		Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Comp->bUseAsyncCooking = false;
		return Comp;
	};

	BodyMesh = MakeProcMesh(TEXT("BodyMesh"), MeshRoot);

	MastStageMesh = MakeProcMesh(TEXT("MastStageMesh"), MeshRoot);
	MastStageMesh->SetRelativeScale3D(FVector(MastStageScale, MastStageScale, 1.f));
	MastStageMesh->SetRelativeLocation(MastCenter * (1.f - MastStageScale));
	MastStageMesh->SetVisibility(false);

	ForkRoot = CreateDefaultSubobject<USceneComponent>(TEXT("ForkRoot"));
	ForkRoot->SetupAttachment(MeshRoot);
	ForkRoot->SetRelativeLocation(FVector(0.f, 0.f, ForkBaseOffset));

	ForkMesh = MakeProcMesh(TEXT("ForkMesh"), ForkRoot);

	FallbackMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("FallbackMesh"));
	FallbackMesh->SetupAttachment(MeshRoot);
	FallbackMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FallbackMesh->SetVisibility(false);

	SpringArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("SpringArm"));
	SpringArm->SetupAttachment(Collision);
	SpringArm->SetRelativeLocation(FVector(0.f, 0.f, 233.f - BoxCenter.Z)); // ~2.3 m above the floor
	SpringArm->TargetArmLength = 650.f;
	SpringArm->bUsePawnControlRotation = true;
	SpringArm->bEnableCameraLag = true;
	SpringArm->CameraLagSpeed = 10.f;
	SpringArm->bInheritRoll = false;

	ChaseCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("ChaseCamera"));
	ChaseCamera->SetupAttachment(SpringArm);

	CabCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("CabCamera"));
	CabCamera->SetupAttachment(MeshRoot);
	CabCamera->SetRelativeLocation(CabEye);
	CabCamera->bUsePawnControlRotation = true;
	CabCamera->SetAutoActivate(false);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> MeshFinder(
		TEXT("/Game/Warehouse/Assets/Props/WM00246-Standing_Forklift/SM_WM00246-Standing_Forklift_Extended.SM_WM00246-Standing_Forklift_Extended"));
	if (MeshFinder.Succeeded())
	{
		ForkliftMesh = MeshFinder.Object;
	}
}

void AForklift::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	BuildMeshes();
	SetLift(Lift);
}

void AForklift::BuildMeshes()
{
	using namespace ForkliftConst;


	BodyMesh->ClearAllMeshSections();
	MastStageMesh->ClearAllMeshSections();
	ForkMesh->ClearAllMeshSections();
	bMeshesBuilt = false;

	// Collision boxes, gathered from the vertices below. Index 0 = left (-Y), 1 = right (+Y).
	FBox LegBox[2] = { FBox(ForceInit), FBox(ForceInit) };
	FBox FrontUpperBox(ForceInit);
	FBox TineBox[2] = { FBox(ForceInit), FBox(ForceInit) };
	FBox Carriage(ForceInit);
	ChassisBoxes.Reset();
	TineBoxes.Reset();
	CarriageBox = FBox(ForceInit);

	ON_SCOPE_EXIT
	{
		for (const FBox& Box : LegBox)
		{
			if (Box.IsValid)
			{
				ChassisBoxes.Add(Box);
			}
		}
		if (FrontUpperBox.IsValid)
		{
			ChassisBoxes.Add(FrontUpperBox);
		}
		for (const FBox& Box : TineBox)
		{
			if (Box.IsValid)
			{
				TineBoxes.Add(Box);
			}
		}
		CarriageBox = Carriage;

		if (TineBoxes.Num() == 0)
		{
			// Mesh could not be read: rough tines so the forks still collide and pick up.
			TineBoxes.Add(FBox(FVector(105.f, -38.f, TineTopZ - 5.f), FVector(198.f, -22.f, TineTopZ)));
			TineBoxes.Add(FBox(FVector(105.f, 22.f, TineTopZ - 5.f), FVector(198.f, 38.f, TineTopZ)));
		}
	};

	if (!ForkliftMesh)
	{
		return;
	}

	const FStaticMeshRenderData* RenderData = ForkliftMesh->GetRenderData();
	const int32 NumSections = ForkliftMesh->GetNumSections(0);

	int32 BodySection = 0;
	int32 MastSection = 0;
	int32 ForkSectionOut = 0;
	int32 BuiltTriangles = 0;

	for (int32 S = 0; S < NumSections; ++S)
	{
		TArray<FVector> Verts;
		TArray<int32> Tris;
		TArray<FVector> Normals;
		TArray<FVector2D> UVs;
		TArray<FProcMeshTangent> Tangents;
		UKismetProceduralMeshLibrary::GetSectionFromStaticMesh(ForkliftMesh, 0, S, Verts, Tris, Normals, UVs, Tangents);
		if (Verts.Num() == 0 || Tris.Num() < 3)
		{
			continue;
		}

		int32 MaterialIndex = S;
		if (RenderData && RenderData->LODResources.IsValidIndex(0) && RenderData->LODResources[0].Sections.IsValidIndex(S))
		{
			MaterialIndex = RenderData->LODResources[0].Sections[S].MaterialIndex;
		}
		UMaterialInterface* Material = ForkliftMesh->GetMaterial(MaterialIndex);

		TArray<int32> BodyTris;
		TArray<int32> MastTris;
		TArray<int32> ForkTris;

		if (S == ForkSection)
		{
			// Find connected pieces (union-find on triangles + vertices sharing a position).
			TArray<int32> Parent;
			Parent.SetNumUninitialized(Verts.Num());
			for (int32 i = 0; i < Verts.Num(); ++i)
			{
				Parent[i] = i;
			}
			auto Find = [&Parent](int32 A)
			{
				while (Parent[A] != A)
				{
					Parent[A] = Parent[Parent[A]];
					A = Parent[A];
				}
				return A;
			};
			auto Union = [&](int32 A, int32 B)
			{
				A = Find(A);
				B = Find(B);
				if (A != B)
				{
					Parent[B] = A;
				}
			};

			for (int32 i = 0; i + 2 < Tris.Num(); i += 3)
			{
				Union(Tris[i], Tris[i + 1]);
				Union(Tris[i], Tris[i + 2]);
			}

			TMap<FIntVector, int32> ByPosition;
			for (int32 i = 0; i < Verts.Num(); ++i)
			{
				const FIntVector Key(FMath::RoundToInt(Verts[i].X * 10.f), FMath::RoundToInt(Verts[i].Y * 10.f), FMath::RoundToInt(Verts[i].Z * 10.f));
				if (const int32* Existing = ByPosition.Find(Key))
				{
					Union(*Existing, i);
				}
				else
				{
					ByPosition.Add(Key, i);
				}
			}

			TMap<int32, FBox> PieceBounds;
			for (int32 i = 0; i < Verts.Num(); ++i)
			{
				PieceBounds.FindOrAdd(Find(i), FBox(ForceInit)) += Verts[i];
			}

			for (int32 i = 0; i + 2 < Tris.Num(); i += 3)
			{
				const FBox& Piece = PieceBounds[Find(Tris[i])];
				const bool bFork = Piece.Min.X >= ForkMinX && Piece.Min.Z >= ForkMinZ;
				TArray<int32>& Target = bFork ? ForkTris : MastTris;
				Target.Add(Tris[i]);
				Target.Add(Tris[i + 1]);
				Target.Add(Tris[i + 2]);
			}
			BodyTris = MastTris;
		}
		else
		{
			BodyTris = Tris;
		}

		for (const int32 Index : BodyTris)
		{
			const FVector& V = Verts[Index];
			if (V.X > BodyFrontX)
			{
				if (V.Z < ChassisMaxZ)
				{
					LegBox[V.Y < 0.f ? 0 : 1] += V;
				}
				else if (V.Z < MastTopZ && V.X > BodyFrontX + 2.f)
				{
					FrontUpperBox += V;
				}
			}
		}
		for (const int32 Index : ForkTris)
		{
			const FVector& V = Verts[Index];
			if (V.Z <= TineTopZ + 0.5f)
			{
				TineBox[V.Y < 0.f ? 0 : 1] += V;
			}
			else if (V.Z > TineTopZ + 2.f)
			{
				Carriage += V;
			}
		}

		const TArray<FColor> NoColors;
		if (BodyTris.Num() > 0)
		{
			BodyMesh->CreateMeshSection(BodySection, Verts, BodyTris, Normals, UVs, NoColors, Tangents, false);
			BodyMesh->SetMaterial(BodySection++, Material);
		}
		if (MastTris.Num() > 0)
		{
			MastStageMesh->CreateMeshSection(MastSection, Verts, MastTris, Normals, UVs, NoColors, Tangents, false);
			MastStageMesh->SetMaterial(MastSection++, Material);
		}
		if (ForkTris.Num() > 0)
		{
			ForkMesh->CreateMeshSection(ForkSectionOut, Verts, ForkTris, Normals, UVs, NoColors, Tangents, false);
			ForkMesh->SetMaterial(ForkSectionOut++, Material);
		}
		BuiltTriangles += Tris.Num() / 3;
	}

	bMeshesBuilt = BuiltTriangles > 0 && ForkSectionOut > 0;

	if (!bMeshesBuilt)
	{
		// Could not split the mesh: show it whole, forks just won't move visually.
		BodyMesh->ClearAllMeshSections();
		MastStageMesh->ClearAllMeshSections();
		ForkMesh->ClearAllMeshSections();
		FallbackMesh->SetStaticMesh(ForkliftMesh);
		FallbackMesh->SetVisibility(true);
	}
	else
	{
		FallbackMesh->SetStaticMesh(nullptr);
		FallbackMesh->SetVisibility(false);
	}
}

void AForklift::BeginPlay()
{
	Super::BeginPlay();

	for (const FBox& Box : ChassisBoxes)
	{
		UE_LOG(LogTemp, Log, TEXT("Forklift collision: chassis box %s"), *Box.ToString());
	}
	for (const FBox& Box : TineBoxes)
	{
		UE_LOG(LogTemp, Log, TEXT("Forklift collision: tine box %s"), *Box.ToString());
	}
	UE_LOG(LogTemp, Log, TEXT("Forklift collision: carriage box %s"), *CarriageBox.ToString());
}

void AForklift::PlaceAtMeshPivot(const FTransform& Pivot)
{
	const FRotator Yaw(0.f, Pivot.Rotator().Yaw, 0.f);
	const FVector Location = Pivot.GetLocation() + Yaw.RotateVector(ForkliftConst::BoxCenter);
	SetActorLocationAndRotation(Location, Yaw, false, nullptr, ETeleportType::TeleportPhysics);
}

// ---------------------------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------------------------

void AForklift::BuildInput()
{
	if (MappingContext)
	{
		return;
	}

	auto MakeAction = [this](const TCHAR* Name, EInputActionValueType Type)
	{
		UInputAction* Action = NewObject<UInputAction>(this, Name);
		Action->ValueType = Type;
		return Action;
	};

	ThrottleAction = MakeAction(TEXT("IA_Throttle"), EInputActionValueType::Axis1D);
	SteerAction = MakeAction(TEXT("IA_Steer"), EInputActionValueType::Axis1D);
	LookAction = MakeAction(TEXT("IA_ForkliftLook"), EInputActionValueType::Axis2D);
	LiftAction = MakeAction(TEXT("IA_Lift"), EInputActionValueType::Axis1D);
	GrabAction = MakeAction(TEXT("IA_Grab"), EInputActionValueType::Boolean);
	ExitAction = MakeAction(TEXT("IA_Exit"), EInputActionValueType::Boolean);
	CameraAction = MakeAction(TEXT("IA_Camera"), EInputActionValueType::Boolean);
	DebugAction = MakeAction(TEXT("IA_ForkliftDebug"), EInputActionValueType::Boolean);

	MappingContext = NewObject<UInputMappingContext>(this, TEXT("IMC_Forklift"));

	auto Negate = [this](FEnhancedActionKeyMapping& Mapping, bool bX = true, bool bY = true)
	{
		UInputModifierNegate* Mod = NewObject<UInputModifierNegate>(this);
		Mod->bX = bX;
		Mod->bY = bY;
		Mod->bZ = false;
		Mapping.Modifiers.Add(Mod);
	};

	MappingContext->MapKey(ThrottleAction, EKeys::W);
	Negate(MappingContext->MapKey(ThrottleAction, EKeys::S));
	MappingContext->MapKey(ThrottleAction, EKeys::Gamepad_RightTriggerAxis);
	Negate(MappingContext->MapKey(ThrottleAction, EKeys::Gamepad_LeftTriggerAxis));

	MappingContext->MapKey(SteerAction, EKeys::D);
	Negate(MappingContext->MapKey(SteerAction, EKeys::A));
	MappingContext->MapKey(SteerAction, EKeys::Gamepad_LeftX);

	Negate(MappingContext->MapKey(LookAction, EKeys::Mouse2D), false, true);
	Negate(MappingContext->MapKey(LookAction, EKeys::Gamepad_Right2D), false, true);

	MappingContext->MapKey(LiftAction, EKeys::R);
	Negate(MappingContext->MapKey(LiftAction, EKeys::F));
	MappingContext->MapKey(LiftAction, EKeys::Gamepad_DPad_Up);
	Negate(MappingContext->MapKey(LiftAction, EKeys::Gamepad_DPad_Down));

	MappingContext->MapKey(GrabAction, EKeys::SpaceBar);
	MappingContext->MapKey(GrabAction, EKeys::LeftMouseButton);
	MappingContext->MapKey(GrabAction, EKeys::Gamepad_FaceButton_Bottom);

	MappingContext->MapKey(ExitAction, EKeys::E);
	MappingContext->MapKey(ExitAction, EKeys::Gamepad_FaceButton_Top);

	MappingContext->MapKey(CameraAction, EKeys::V);
	MappingContext->MapKey(CameraAction, EKeys::Gamepad_RightThumbstick);

	MappingContext->MapKey(DebugAction, EKeys::C);
}

void AForklift::NotifyControllerChanged()
{
	Super::NotifyControllerChanged();

	BuildInput();
	if (APlayerController* PC = Cast<APlayerController>(Controller))
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem =
			ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
		{
			Subsystem->AddMappingContext(MappingContext, 0);
		}
	}
}

void AForklift::UnPossessed()
{
	if (APlayerController* PC = Cast<APlayerController>(Controller))
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem =
			ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
		{
			Subsystem->RemoveMappingContext(MappingContext);
		}
	}
	Super::UnPossessed();
}

void AForklift::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);

	BuildInput();
	if (UEnhancedInputComponent* EIC = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		EIC->BindAction(ThrottleAction, ETriggerEvent::Triggered, this, &AForklift::OnThrottle);
		EIC->BindAction(SteerAction, ETriggerEvent::Triggered, this, &AForklift::OnSteer);
		EIC->BindAction(LookAction, ETriggerEvent::Triggered, this, &AForklift::OnLook);
		EIC->BindAction(LiftAction, ETriggerEvent::Triggered, this, &AForklift::OnLift);
		EIC->BindAction(GrabAction, ETriggerEvent::Started, this, &AForklift::OnGrab);
		EIC->BindAction(ExitAction, ETriggerEvent::Started, this, &AForklift::OnExit);
		EIC->BindAction(CameraAction, ETriggerEvent::Started, this, &AForklift::OnToggleCamera);
		EIC->BindAction(DebugAction, ETriggerEvent::Started, this, &AForklift::OnToggleCollisionDebug);
	}
}

void AForklift::OnThrottle(const FInputActionValue& Value) { ThrottleInput = FMath::Clamp(Value.Get<float>(), -1.f, 1.f); }
void AForklift::OnSteer(const FInputActionValue& Value)    { SteerInput = FMath::Clamp(Value.Get<float>(), -1.f, 1.f); }
void AForklift::OnLift(const FInputActionValue& Value)     { LiftInput = FMath::Clamp(Value.Get<float>(), -1.f, 1.f); }

void AForklift::OnLook(const FInputActionValue& Value)
{
	const FVector2D Axis = Value.Get<FVector2D>();
	AddControllerYawInput(Axis.X);
	AddControllerPitchInput(Axis.Y);
}

void AForklift::OnGrab()
{
	if (IsCarrying())
	{
		DropCargo();
	}
	else if (!TryPickup() && GEngine)
	{
		GEngine->AddOnScreenDebugMessage(-1, 2.f, FColor::Orange, TEXT("Nu e nimic pe furci. Baga furcile sub un palet sau o cutie."));
	}
}

void AForklift::OnExit()
{
	if (GetWorld()->TimeSince(LastTransitionTime) > ForkliftConst::TransitionCooldown)
	{
		Exit();
	}
}

void AForklift::OnToggleCamera()
{
	const bool bCab = !CabCamera->IsActive();
	CabCamera->SetActive(bCab);
	ChaseCamera->SetActive(!bCab);
	UpdateDriverVisibility();
}

void AForklift::OnToggleCollisionDebug()
{
	bShowCollision = !bShowCollision;
}

void AForklift::UpdateDriverHands(float Dt)
{
	if (!Driver)
	{
		return;
	}
	UForkliftDriverAnimInstance* Anim = Cast<UForkliftDriverAnimInstance>(Driver->GetMesh()->GetAnimInstance());
	if (!Anim)
	{
		return;
	}

	// Left hand turns the wheel knob with the steering; right hand pushes the lever with throttle / lift.
	WheelAngle += SteerInput * 240.f * Dt;
	LeverThrottle = FMath::FInterpTo(LeverThrottle, ThrottleInput, Dt, 8.f);
	LeverLift = FMath::FInterpTo(LeverLift, LiftInput, Dt, 8.f);

	const float Rad = FMath::DegreesToRadians(WheelAngle);
	const FVector WheelHand = SteeringWheelCenter + FVector(FMath::Cos(Rad), FMath::Sin(Rad), 0.f) * SteeringWheelRadius - FVector(SteeringWheelRadius, 0.f, 0.f);
	const FVector LeverHand = ControlLeverGrip + FVector(LeverThrottle * 5.f, 0.f, LeverLift * 3.f);

	const FTransform& ToWorld = MeshRoot->GetComponentTransform();
	FDriverHandGoal Left, Right;
	Left.Hand = ToWorld.TransformPosition(WheelHand);
	Left.Pole = ToWorld.TransformPosition(DriverLocation + LeftElbowPoleOffset);
	Right.Hand = ToWorld.TransformPosition(LeverHand);
	Right.Pole = ToWorld.TransformPosition(DriverLocation + RightElbowPoleOffset);
	Anim->SetHandGoals(Left, Right);

	if (bShowHandTargets)
	{
		DrawDebugSphere(GetWorld(), Left.Hand, 3.f, 8, FColor::Green);
		DrawDebugSphere(GetWorld(), Right.Hand, 3.f, 8, FColor::Green);
		DrawDebugSphere(GetWorld(), Left.Pole, 3.f, 8, FColor::Yellow);
		DrawDebugSphere(GetWorld(), Right.Pole, 3.f, 8, FColor::Yellow);
	}
}

void AForklift::UpdateDriverVisibility()
{
	// Show the driver on the forklift, except in the cab view where the camera is inside their head.
	if (Driver)
	{
		Driver->GetMesh()->SetVisibility(!CabCamera->IsActive(), true);
	}
}

// ---------------------------------------------------------------------------------------------
// Enter / exit
// ---------------------------------------------------------------------------------------------

bool AForklift::CanEnter() const
{
	return Driver == nullptr && GetWorld()->TimeSince(LastTransitionTime) > ForkliftConst::TransitionCooldown;
}

void AForklift::Enter(ADepozitCharacter* Character)
{
	if (!Character || !CanEnter())
	{
		return;
	}
	AController* PC = Character->GetController();
	if (!PC)
	{
		return;
	}

	Driver = Character;
	LastTransitionTime = GetWorld()->GetTimeSeconds();

	Character->GetCharacterMovement()->StopMovementImmediately();
	Character->GetCharacterMovement()->DisableMovement();
	Character->SetActorEnableCollision(false);
	Character->AttachToComponent(MeshRoot, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
	Character->SetActorRelativeLocation(DriverLocation);
	Character->SetActorRelativeRotation(FRotator(0.f, DriverYaw, 0.f));
	Collision->IgnoreActorWhenMoving(Character, true);

	// Drive pose: idle with the hands on the wheel and the lever.
	USkeletalMeshComponent* DriverMesh = Character->GetMesh();
	DriverPreviousAnimClass = DriverMesh->GetAnimClass();
	DriverMesh->SetAnimInstanceClass(UForkliftDriverAnimInstance::StaticClass());
	WheelAngle = LeverThrottle = LeverLift = 0.f;
	UpdateDriverHands(0.f);
	UpdateDriverVisibility();

	PC->Possess(this);
	PC->SetControlRotation(FRotator(-15.f, GetActorRotation().Yaw, 0.f));
}

void AForklift::Exit()
{
	if (!Driver || !Controller)
	{
		return;
	}

	using namespace ForkliftConst;

	const UCapsuleComponent* Capsule = Driver->GetCapsuleComponent();
	const FCollisionShape CapsuleShape = Capsule->GetCollisionShape();
	const float HalfHeight = Capsule->GetScaledCapsuleHalfHeight();
	const FTransform MeshTransform = MeshRoot->GetComponentTransform();

	FCollisionQueryParams Params(SCENE_QUERY_STAT(ForkliftExit), false, this);
	AddIgnoredActors(Params);

	// Try left, right, behind, then a bit further out.
	const FVector Candidates[] = {
		FVector(-40.f, -125.f, 0.f), FVector(-40.f, 125.f, 0.f), FVector(-175.f, 0.f, 0.f),
		FVector(-40.f, -180.f, 0.f), FVector(-40.f, 180.f, 0.f), FVector(-230.f, 0.f, 0.f),
	};

	bool bFound = false;
	FVector ExitLocation = FVector::ZeroVector;
	for (const FVector& Local : Candidates)
	{
		ExitLocation = MeshTransform.TransformPosition(Local) + FVector(0.f, 0.f, HalfHeight + 5.f);
		if (!GetWorld()->OverlapBlockingTestByChannel(ExitLocation, FQuat::Identity, ECC_Pawn, CapsuleShape, Params))
		{
			bFound = true;
			break;
		}
	}

	if (!bFound)
	{
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(-1, 2.f, FColor::Orange, TEXT("Nu e loc sa cobori aici."));
		}
		return;
	}

	ADepozitCharacter* Character = Driver;
	AController* PC = Controller;
	Driver = nullptr;
	Speed = 0.f;
	LastTransitionTime = GetWorld()->GetTimeSeconds();

	Collision->IgnoreActorWhenMoving(Character, false);
	Character->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	Character->SetActorLocationAndRotation(ExitLocation, FRotator(0.f, GetActorRotation().Yaw, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
	Character->GetMesh()->SetVisibility(true, true);
	Character->GetMesh()->SetAnimInstanceClass(DriverPreviousAnimClass);
	Character->SetActorEnableCollision(true);
	Character->GetCharacterMovement()->SetMovementMode(MOVE_Walking);

	PC->Possess(Character);
	PC->SetControlRotation(FRotator(0.f, GetActorRotation().Yaw, 0.f));
}

// ---------------------------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------------------------

void AForklift::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!Driver)
	{
		ThrottleInput = SteerInput = LiftInput = 0.f;
	}

	UpdateLift(DeltaSeconds);
	UpdateDrive(DeltaSeconds);
	UpdateDriverHands(DeltaSeconds);
	UpdateHud();
	if (bShowCollision)
	{
		DrawCollision();
	}

	// Triggered input fires every frame while held, so clear it for the next frame.
	ThrottleInput = SteerInput = LiftInput = 0.f;
}

void AForklift::UpdateDrive(float Dt)
{
	using namespace ForkliftConst;

	// Speed
	const float Target = ThrottleInput >= 0.f ? ThrottleInput * MaxForwardSpeed : ThrottleInput * MaxReverseSpeed;
	float Rate = Acceleration;
	if (FMath::IsNearlyZero(ThrottleInput))
	{
		Rate = CoastDeceleration;
	}
	else if (Speed * Target < 0.f)
	{
		Rate = BrakeDeceleration;
	}
	Speed = FMath::FInterpConstantTo(Speed, Target, Dt, Rate);

	// Steering: rotate around the front load wheels, reversed when backing up.
	if (!FMath::IsNearlyZero(SteerInput))
	{
		const float Direction = Speed < -10.f ? -1.f : 1.f;
		const float DeltaYaw = SteerInput * TurnRate * Direction * Dt;
		const FQuat DeltaQuat(FVector::UpVector, FMath::DegreesToRadians(DeltaYaw));

		const FVector Pivot = MeshRoot->GetComponentTransform().TransformPosition(FVector(TurnPivotX, 0.f, 0.f));
		const FVector NewLocation = Pivot + DeltaQuat.RotateVector(GetActorLocation() - Pivot);
		const FQuat NewRotation = DeltaQuat * GetActorQuat();

		if (!IsBlockedAt(NewLocation, NewRotation))
		{
			SetActorLocationAndRotation(NewLocation, NewRotation, false, nullptr, ETeleportType::TeleportPhysics);
			if (Controller)
			{
				Controller->SetControlRotation(Controller->GetControlRotation() + FRotator(0.f, DeltaYaw, 0.f));
			}
		}
	}

	// Movement with sliding along walls (body, legs, forks and cargo all collide).
	if (FMath::Abs(Speed) > 0.1f)
	{
		MoveWithCollision(GetActorForwardVector() * Speed * Dt);
		SnapToGround();
	}
}

void AForklift::MoveWithCollision(FVector Delta)
{
	using namespace ForkliftConst;

	for (int32 Iteration = 0; Iteration < 3; ++Iteration)
	{
		const float Length = Delta.Size();
		if (Length < 0.01f)
		{
			return;
		}

		FHitResult Hit;
		uint8 Part = 0;
		if (!SweepShapes(Delta, EForkliftPart::All, DriveCargoBottomInset, Hit, Part))
		{
			AddActorWorldOffset(Delta, false, nullptr, ETeleportType::TeleportPhysics);
			return;
		}

		if (Hit.bStartPenetrating)
		{
			// Already inside something and pushing further in: only the body is pushed back out,
			// the legs / forks / cargo just stop.
			if (Part == EForkliftPart::Body)
			{
				const FVector Out = FVector(Hit.Normal.X, Hit.Normal.Y, 0.f).GetSafeNormal();
				AddActorWorldOffset(Out * (FMath::Min(Hit.PenetrationDepth, MaxDepenetration) + CollisionSkin), false, nullptr, ETeleportType::TeleportPhysics);
			}
			Speed = 0.f;
			return;
		}

		const float Moved = FMath::Max(0.f, Length * Hit.Time - CollisionSkin);
		AddActorWorldOffset(Delta / Length * Moved, false, nullptr, ETeleportType::TeleportPhysics);

		const FVector Normal = FVector(Hit.Normal.X, Hit.Normal.Y, 0.f).GetSafeNormal();
		if (Normal.IsNearlyZero())
		{
			Speed = 0.f;
			return;
		}
		if (Iteration == 0)
		{
			const float HeadOn = FMath::Abs(FVector::DotProduct(GetActorForwardVector(), Normal));
			Speed *= 1.f - HeadOn;
		}
		Delta = FVector::VectorPlaneProject(Delta * (1.f - Hit.Time), Normal);
	}
}

void AForklift::GetShapes(const FVector& Location, const FQuat& Rotation, float LiftValue, uint8 Parts, float CargoBottomInset, TArray<FForkliftShape>& Out) const
{
	using namespace ForkliftConst;

	// MeshBox is in forklift mesh space (origin on the floor, X towards the forks).
	auto Add = [&](FBox MeshBox, uint8 Part)
	{
		if (Part == EForkliftPart::Chassis || Part == EForkliftPart::Forks)
		{
			MeshBox.Min.Z = FMath::Max(MeshBox.Min.Z, (double)FloorClearance);
		}
		if (MeshBox.Max.Z - MeshBox.Min.Z < 1.f)
		{
			return;
		}
		const FVector Extent = (MeshBox.GetExtent() - FVector(CollisionSkin)).ComponentMax(FVector(0.5f));
		Out.Add({ Location + Rotation.RotateVector(MeshBox.GetCenter() - BoxCenter), Rotation, Extent, Part });
	};

	if (Parts & EForkliftPart::Body)
	{
		Add(FBox(BoxCenter - BoxExtent, BoxCenter + BoxExtent), EForkliftPart::Body);
	}
	if (Parts & EForkliftPart::Chassis)
	{
		for (const FBox& Box : ChassisBoxes)
		{
			Add(Box, EForkliftPart::Chassis);
		}
	}

	const FVector ForkOffset(0.f, 0.f, ForkBaseOffset + LiftValue);
	if (Parts & EForkliftPart::Forks)
	{
		for (const FBox& Box : TineBoxes)
		{
			Add(Box.ShiftBy(ForkOffset), EForkliftPart::Forks);
		}
		if (CarriageBox.IsValid)
		{
			Add(CarriageBox.ShiftBy(ForkOffset), EForkliftPart::Forks);
		}
	}
	if ((Parts & EForkliftPart::Cargo) && IsCarrying() && CargoLocalBox.IsValid)
	{
		FBox Box = CargoLocalBox.ExpandBy(FVector(-CargoInset, -CargoInset, 0.f));
		Box.Min.Z = FMath::Min(Box.Min.Z + CargoBottomInset, Box.Max.Z - 1.f);
		if (Box.Min.X < Box.Max.X && Box.Min.Y < Box.Max.Y)
		{
			Add(Box.ShiftBy(ForkOffset), EForkliftPart::Cargo);
		}
	}
}

void AForklift::MakeQueryParams(FCollisionQueryParams& Blocking, FCollisionQueryParams& NoPickables) const
{
	Blocking = FCollisionQueryParams(SCENE_QUERY_STAT(ForkliftMove), bUseComplexCollision, this);
	AddIgnoredActors(Blocking);

	// Legs and forks pass through pallets / boxes (that is how they get under them);
	// they still hit walls, racks and everything else.
	NoPickables = Blocking;
	if (const UWarehouseSubsystem* Warehouse = GetWorld()->GetSubsystem<UWarehouseSubsystem>())
	{
		TArray<AActor*> Nearby;
		Warehouse->GetPickablesNear(GetActorLocation(), 1200.f, Nearby);
		NoPickables.AddIgnoredActors(Nearby);
	}
}

bool AForklift::SweepShapes(const FVector& Delta, uint8 Parts, float CargoBottomInset, FHitResult& OutHit, uint8& OutPart) const
{
	TArray<FForkliftShape> Shapes;
	GetShapes(GetActorLocation(), GetActorQuat(), Lift, Parts, CargoBottomInset, Shapes);

	FCollisionQueryParams Blocking, NoPickables;
	MakeQueryParams(Blocking, NoPickables);

	const UWorld* World = GetWorld();
	const FVector Direction = Delta.GetSafeNormal();
	bool bAnyHit = false;

	for (const FForkliftShape& Shape : Shapes)
	{
		const FCollisionQueryParams& Params = (Shape.Part & (EForkliftPart::Chassis | EForkliftPart::Forks)) ? NoPickables : Blocking;
		const FVector End = Shape.Center + Delta;

		FHitResult Hit;
		if (!World->SweepSingleByChannel(Hit, Shape.Center, End, Shape.Rotation, ECC_Pawn, FCollisionShape::MakeBox(Shape.Extent), Params))
		{
			continue;
		}

		if (Hit.bStartPenetrating)
		{
			if (FVector::DotProduct(Hit.Normal, Direction) < -0.2f)
			{
				// Pushing deeper into something we are already touching: blocked right away.
				OutHit = Hit;
				OutPart = Shape.Part;
				return true;
			}
			// Moving away from / along it: check the rest of the way with a slightly smaller box.
			const FVector Shrunk = Shape.Extent - FVector(Hit.PenetrationDepth + 1.f);
			if (Shrunk.GetMin() < 0.5f ||
				!World->SweepSingleByChannel(Hit, Shape.Center, End, Shape.Rotation, ECC_Pawn, FCollisionShape::MakeBox(Shrunk), Params) ||
				Hit.bStartPenetrating)
			{
				continue;
			}
		}

		if (!bAnyHit || Hit.Time < OutHit.Time)
		{
			OutHit = Hit;
			OutPart = Shape.Part;
			bAnyHit = true;
		}
	}
	return bAnyHit;
}

void AForklift::DrawCollision() const
{
	TArray<FForkliftShape> Shapes;
	GetShapes(GetActorLocation(), GetActorQuat(), Lift, EForkliftPart::All, ForkliftConst::DriveCargoBottomInset, Shapes);
	for (const FForkliftShape& Shape : Shapes)
	{
		FColor Color = FColor::Green;
		switch (Shape.Part)
		{
		case EForkliftPart::Chassis: Color = FColor::Cyan; break;
		case EForkliftPart::Forks:   Color = FColor::Yellow; break;
		case EForkliftPart::Cargo:   Color = FColor::Magenta; break;
		default: break;
		}
		DrawDebugBox(GetWorld(), Shape.Center, Shape.Extent, Shape.Rotation, Color, false, -1.f, 0, 1.5f);
	}

	TArray<FVector> Samples;
	GetForkSamples(Samples);
	for (const FVector& Sample : Samples)
	{
		DrawDebugPoint(GetWorld(), Sample, 6.f, FColor::Red);
	}
}

void AForklift::SnapToGround()
{
	FCollisionQueryParams Params(SCENE_QUERY_STAT(ForkliftGround), false, this);
	AddIgnoredActors(Params);

	const FVector Start = GetActorLocation();
	const FVector End = Start - FVector(0.f, 0.f, ForkliftConst::BoxCenter.Z + 100.f);
	FHitResult Hit;
	if (GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_WorldStatic, Params))
	{
		const float DesiredZ = Hit.ImpactPoint.Z + ForkliftConst::BoxCenter.Z;
		const float Diff = DesiredZ - Start.Z;
		if (FMath::Abs(Diff) > 0.5f && FMath::Abs(Diff) < 60.f)
		{
			SetActorLocation(FVector(Start.X, Start.Y, DesiredZ), false, nullptr, ETeleportType::TeleportPhysics);
		}
	}
}

bool AForklift::IsBlockedAt(const FVector& Location, const FQuat& Rotation) const
{
	using namespace ForkliftConst;

	TArray<FForkliftShape> NewShapes, OldShapes;
	GetShapes(Location, Rotation, Lift, EForkliftPart::All, DriveCargoBottomInset, NewShapes);
	GetShapes(GetActorLocation(), GetActorQuat(), Lift, EForkliftPart::All, DriveCargoBottomInset, OldShapes);
	if (NewShapes.Num() != OldShapes.Num())
	{
		return false;
	}

	FCollisionQueryParams Blocking, NoPickables;
	MakeQueryParams(Blocking, NoPickables);

	const UWorld* World = GetWorld();
	for (int32 i = 0; i < NewShapes.Num(); ++i)
	{
		const FForkliftShape& Shape = NewShapes[i];
		const FCollisionQueryParams& Params = (Shape.Part & (EForkliftPart::Chassis | EForkliftPart::Forks)) ? NoPickables : Blocking;
		if (World->OverlapBlockingTestByChannel(Shape.Center, Shape.Rotation, ECC_Pawn, FCollisionShape::MakeBox(Shape.Extent), Params))
		{
			// Only block turning into something new; if this part is already touching something,
			// let it turn (otherwise the forklift could get stuck for good).
			const FForkliftShape& Old = OldShapes[i];
			if (!World->OverlapBlockingTestByChannel(Old.Center, Old.Rotation, ECC_Pawn, FCollisionShape::MakeBox(Old.Extent), Params))
			{
				return true;
			}
		}
	}
	return false;
}

void AForklift::AddIgnoredActors(FCollisionQueryParams& Params) const
{
	Params.AddIgnoredActor(this);
	if (Driver)
	{
		Params.AddIgnoredActor(Driver);
	}
	for (AActor* Actor : Cargo)
	{
		Params.AddIgnoredActor(Actor);
	}
}

// ---------------------------------------------------------------------------------------------
// Forks & cargo
// ---------------------------------------------------------------------------------------------

void AForklift::SetLift(float NewLift)
{
	using namespace ForkliftConst;

	Lift = FMath::Clamp(NewLift, 0.f, MaxLift);
	ForkRoot->SetRelativeLocation(FVector(0.f, 0.f, ForkBaseOffset + Lift));

	// Raise the inner mast stage once the carriage would rise above the fixed mast.
	const float StageOffset = FMath::Max(0.f, (CarriageTopZ + ForkBaseOffset + Lift + 15.f) - MastTopZ);
	MastStageMesh->SetRelativeLocation(MastCenter * (1.f - MastStageScale) + FVector(0.f, 0.f, StageOffset));
	MastStageMesh->SetVisibility(bMeshesBuilt && StageOffset > 0.5f);
}

void AForklift::UpdateLift(float Dt)
{
	if (FMath::IsNearlyZero(LiftInput))
	{
		return;
	}

	const float NewLift = FMath::Clamp(Lift + LiftInput * LiftSpeed * Dt, 0.f, MaxLift);
	float Delta = NewLift - Lift;
	const bool bRaising = Delta > 0.f;
	if (FMath::IsNearlyZero(Delta))
	{
		return;
	}

	FHitResult Hit;
	uint8 Part = 0;
	auto AllowedMove = [&Hit](float Wanted)
	{
		return Hit.bStartPenetrating ? 0.f : FMath::Sign(Wanted) * FMath::Max(0.f, FMath::Abs(Wanted) * Hit.Time - 0.2f);
	};

	if (!bRaising && IsCarrying())
	{
		// Lowering with a load: set it down as soon as any part of it touches something.
		if (SweepShapes(FVector(0.f, 0.f, Delta), EForkliftPart::Cargo, 0.f, Hit, Part))
		{
			const float Down = AllowedMove(Delta);
			SetLift(Lift + Down);
			ReleaseCargo();
			Delta -= Down;
		}
	}

	// The tines / carriage (and the load when going up) stop on shelves and beams.
	if (!FMath::IsNearlyZero(Delta))
	{
		const uint8 Parts = static_cast<uint8>(EForkliftPart::Forks | (bRaising ? EForkliftPart::Cargo : 0));
		if (SweepShapes(FVector(0.f, 0.f, Delta), Parts, 0.f, Hit, Part))
		{
			Delta = AllowedMove(Delta);
		}
		SetLift(Lift + Delta);
	}

	if (bRaising && !IsCarrying())
	{
		TryPickup();
	}
}

void AForklift::GetForkSamples(TArray<FVector>& Out) const
{
	using namespace ForkliftConst;

	// Points on top of the tines: several along each tine, plus the line between them,
	// so loads are found even when the forks are only partly under them or off-centre.
	TArray<float> Lines;
	float MinX = ForkProbeX - 45.f;
	float MaxX = ForkProbeX + 40.f;
	if (TineBoxes.Num() > 0)
	{
		MinX = TNumericLimits<float>::Max();
		MaxX = -TNumericLimits<float>::Max();
		float SumY = 0.f;
		for (const FBox& Tine : TineBoxes)
		{
			Lines.Add((float)Tine.GetCenter().Y);
			SumY += (float)Tine.GetCenter().Y;
			MinX = FMath::Min(MinX, (float)Tine.Min.X);
			MaxX = FMath::Max(MaxX, (float)Tine.Max.X);
		}
		if (TineBoxes.Num() > 1)
		{
			Lines.Add(SumY / TineBoxes.Num());
		}
	}
	else
	{
		Lines.Add(0.f);
	}

	const FTransform& ToWorld = ForkRoot->GetComponentTransform();
	static const float Fractions[] = { 0.2f, 0.45f, 0.7f, 0.95f };
	for (const float Y : Lines)
	{
		for (const float F : Fractions)
		{
			Out.Add(ToWorld.TransformPosition(FVector(FMath::Lerp(MinX, MaxX, F), Y, TineTopZ)));
		}
	}
}

bool AForklift::TryPickup()
{
	const UWarehouseSubsystem* Warehouse = GetWorld()->GetSubsystem<UWarehouseSubsystem>();
	if (!Warehouse)
	{
		return false;
	}

	TArray<FVector> Samples;
	GetForkSamples(Samples);
	if (Samples.Num() == 0)
	{
		return false;
	}
	FVector Middle = FVector::ZeroVector;
	for (const FVector& Sample : Samples)
	{
		Middle += Sample;
	}
	Middle /= Samples.Num();
	const float TineTop = Middle.Z;

	TArray<AActor*> Nearby;
	Warehouse->GetPickablesNear(Middle, 400.f, Nearby);

	AActor* Best = nullptr;
	int32 BestCount = 0;
	float BestGap = TNumericLimits<float>::Max();
	for (AActor* Actor : Nearby)
	{
		if (Actor->GetAttachParentActor())
		{
			continue;
		}

		// The tines must be inside the bottom of the object (e.g. in the pallet gaps) or just under it.
		const FBox Bounds = Actor->GetComponentsBoundingBox(true);
		if (!Bounds.IsValid || Bounds.Min.Z > TineTop + 4.f || Bounds.Max.Z < TineTop + 1.f)
		{
			continue;
		}

		// Footprint test in the object's own space, so a rotated pallet isn't treated as its
		// (much bigger) world-aligned box.
		const FBox Local = Actor->CalculateComponentsBoundingBoxInLocalSpace(true);
		if (!Local.IsValid)
		{
			continue;
		}
		const FTransform& ActorTransform = Actor->GetActorTransform();
		int32 Count = 0;
		for (const FVector& Sample : Samples)
		{
			const FVector P = ActorTransform.InverseTransformPosition(Sample);
			if (P.X >= Local.Min.X - 1.f && P.X <= Local.Max.X + 1.f && P.Y >= Local.Min.Y - 1.f && P.Y <= Local.Max.Y + 1.f)
			{
				++Count;
			}
		}
		if (Count == 0)
		{
			continue;
		}

		// Prefer what most of the forks are under, then what sits closest to the tines.
		const float Gap = FMath::Abs(TineTop - Bounds.Min.Z);
		if (Count > BestCount || (Count == BestCount && Gap < BestGap))
		{
			Best = Actor;
			BestCount = Count;
			BestGap = Gap;
		}
	}

	if (!Best)
	{
		return false;
	}

	TArray<AActor*> Stack;
	GatherStack(Best, Stack, 0);
	AttachCargo(Stack);
	return true;
}

void AForklift::GatherStack(AActor* Base, TArray<AActor*>& Out, int32 Depth) const
{
	Out.AddUnique(Base);
	if (Depth > 8)
	{
		return;
	}

	const UWarehouseSubsystem* Warehouse = GetWorld()->GetSubsystem<UWarehouseSubsystem>();
	const FBox BaseBounds = Base->GetComponentsBoundingBox(true);

	TArray<AActor*> Nearby;
	Warehouse->GetPickablesNear(BaseBounds.GetCenter(), 400.f, Nearby);

	for (AActor* Actor : Nearby)
	{
		if (Out.Contains(Actor) || Actor->GetAttachParentActor())
		{
			continue;
		}
		const FBox Bounds = Actor->GetComponentsBoundingBox(true);
		const FVector Center = Bounds.GetCenter();
		const bool bRestsOnTop = FMath::Abs(Bounds.Min.Z - BaseBounds.Max.Z) <= 12.f;
		const bool bAbove = Center.X >= BaseBounds.Min.X - 5.f && Center.X <= BaseBounds.Max.X + 5.f &&
		                    Center.Y >= BaseBounds.Min.Y - 5.f && Center.Y <= BaseBounds.Max.Y + 5.f;
		if (bRestsOnTop && bAbove)
		{
			GatherStack(Actor, Out, Depth + 1);
		}
	}
}

void AForklift::AttachCargo(const TArray<AActor*>& Actors)
{
	for (AActor* Actor : Actors)
	{
		TInlineComponentArray<USceneComponent*> Components(Actor);
		for (USceneComponent* Comp : Components)
		{
			Comp->SetMobility(EComponentMobility::Movable);
			if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Comp))
			{
				Prim->RecreatePhysicsState();
			}
		}
		Actor->AttachToComponent(ForkRoot, FAttachmentTransformRules::KeepWorldTransform);
		Collision->IgnoreActorWhenMoving(Actor, true);
		Cargo.Add(Actor);
	}

	// Collision box of the whole load, in fork space (it moves with the forks from now on).
	const FTransform ToFork = ForkRoot->GetComponentTransform().Inverse();
	FBox Colliding(ForceInit);
	FBox Everything(ForceInit);
	for (AActor* Actor : Cargo)
	{
		TInlineComponentArray<UPrimitiveComponent*> Prims(Actor);
		for (UPrimitiveComponent* Prim : Prims)
		{
			if (!Prim->IsRegistered())
			{
				continue;
			}
			const FBox Box = Prim->CalcBounds(Prim->GetComponentTransform() * ToFork).GetBox();
			if (!Box.IsValid)
			{
				continue;
			}
			Everything += Box;
			if (Prim->IsCollisionEnabled())
			{
				Colliding += Box;
			}
		}
	}
	CargoLocalBox = Colliding.IsValid ? Colliding : Everything;
}

void AForklift::ReleaseCargo()
{
	for (AActor* Actor : Cargo)
	{
		if (IsValid(Actor))
		{
			Actor->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
			Collision->IgnoreActorWhenMoving(Actor, false);
		}
	}
	Cargo.Empty();
	CargoLocalBox = FBox(ForceInit);
}

void AForklift::DropCargo()
{
	float Gap = 0.f;
	if (FindSurfaceBelowCargo(5000.f, Gap) && Gap > 0.f)
	{
		for (AActor* Actor : Cargo)
		{
			Actor->AddActorWorldOffset(FVector(0.f, 0.f, -Gap));
		}
	}
	ReleaseCargo();
}

FBox AForklift::GetCargoBounds() const
{
	FBox Bounds(ForceInit);
	for (const AActor* Actor : Cargo)
	{
		if (IsValid(Actor))
		{
			Bounds += Actor->GetComponentsBoundingBox(true);
		}
	}
	return Bounds;
}

bool AForklift::FindSurfaceBelowCargo(float MaxDistance, float& OutGap) const
{
	const FBox Bounds = GetCargoBounds();
	if (!Bounds.IsValid)
	{
		return false;
	}

	const FVector Center = Bounds.GetCenter();
	const FVector Extent = Bounds.GetExtent();
	const FCollisionShape Shape = FCollisionShape::MakeBox(FVector(Extent.X * 0.7f, Extent.Y * 0.7f, 1.f));
	const FVector Start(Center.X, Center.Y, Bounds.Min.Z + 2.f);
	const FVector End = Start - FVector(0.f, 0.f, MaxDistance + 2.f);

	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	Objects.AddObjectTypesToQuery(ECC_WorldDynamic);

	FCollisionQueryParams Params(SCENE_QUERY_STAT(ForkliftCargo), false, this);
	AddIgnoredActors(Params);

	FHitResult Hit;
	if (GetWorld()->SweepSingleByObjectType(Hit, Start, End, FQuat::Identity, Objects, Shape, Params))
	{
		OutGap = Hit.bStartPenetrating ? 0.f : FMath::Max(0.f, Hit.Distance - 2.f);
		return true;
	}
	return false;
}

void AForklift::UpdateHud() const
{
	if (!GEngine || !IsLocallyControlled())
	{
		return;
	}

	GEngine->AddOnScreenDebugMessage(9101, 0.1f, FColor::White,
		TEXT("Forklift:  W/S mers  |  A/D viraj  |  R/F furci sus/jos  |  Space ia/lasa  |  V camera  |  E cobori"));
	GEngine->AddOnScreenDebugMessage(9102, 0.1f, FColor::Yellow,
		FString::Printf(TEXT("Viteza: %.1f km/h   Furci: %.0f cm   Incarcatura: %s"),
			FMath::Abs(Speed) * 0.036f, Lift, IsCarrying() ? *FString::Printf(TEXT("%d obiecte"), Cargo.Num()) : TEXT("-")));
}
