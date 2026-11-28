#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "Forklift.generated.h"

class UAnimInstance;
class UBoxComponent;
class UCameraComponent;
class UInputAction;
class UInputMappingContext;
class UProceduralMeshComponent;
class USpringArmComponent;
class UStaticMesh;
class UStaticMeshComponent;
class ADepozitCharacter;
struct FInputActionValue;
struct FCollisionQueryParams;

/** Parts of the forklift that are collision-tested by hand (sweeps / overlaps). */
namespace EForkliftPart
{
	enum Type : uint8
	{
		Body    = 1 << 0, // chassis + mast box, blocks everything
		Chassis = 1 << 1, // straddle legs / front of the chassis, ignores pickables
		Forks   = 1 << 2, // tines + carriage, ignores pickables (so they slide under pallets)
		Cargo   = 1 << 3, // whatever is on the forks, blocks everything
		All     = Body | Chassis | Forks | Cargo,
	};
}

/** One oriented box of the forklift, in world space. */
struct FForkliftShape
{
	FVector Center;
	FQuat Rotation;
	FVector Extent;
	uint8 Part;
};

/**
 * Drivable reach forklift.
 *
 * The static mesh is split at runtime into a fixed body, a telescoping mast stage and a
 * moving fork carriage. Raising the forks under a pallet/box picks it up (together with
 * whatever is stacked on it); lowering it onto a surface sets it down.
 *
 * Controls: W/S drive, A/D steer, Mouse look, R/F forks up/down,
 *           Space pick up / drop, V camera, E get out, C show collision boxes.
 */
UCLASS()
class DEPOZIT_API AForklift : public APawn
{
	GENERATED_BODY()

public:
	AForklift();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void NotifyControllerChanged() override;
	virtual void UnPossessed() override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

	/** Moves the actor so the forklift mesh pivot (floor, rear of the mesh origin) matches Pivot. */
	void PlaceAtMeshPivot(const FTransform& Pivot);

	bool CanEnter() const;
	void Enter(ADepozitCharacter* Character);
	void Exit();

	bool IsCarrying() const { return Cargo.Num() > 0; }

	// --- Components ---
	UPROPERTY(VisibleAnywhere, Category = "Forklift")
	TObjectPtr<UBoxComponent> Collision;

	UPROPERTY(VisibleAnywhere, Category = "Forklift")
	TObjectPtr<USceneComponent> MeshRoot;

	UPROPERTY(VisibleAnywhere, Category = "Forklift")
	TObjectPtr<UProceduralMeshComponent> BodyMesh;

	UPROPERTY(VisibleAnywhere, Category = "Forklift")
	TObjectPtr<UProceduralMeshComponent> MastStageMesh;

	UPROPERTY(VisibleAnywhere, Category = "Forklift")
	TObjectPtr<USceneComponent> ForkRoot;

	UPROPERTY(VisibleAnywhere, Category = "Forklift")
	TObjectPtr<UProceduralMeshComponent> ForkMesh;

	/** Used only if the mesh cannot be split (e.g. no CPU access in a cooked build). */
	UPROPERTY(VisibleAnywhere, Category = "Forklift")
	TObjectPtr<UStaticMeshComponent> FallbackMesh;

	UPROPERTY(VisibleAnywhere, Category = "Camera")
	TObjectPtr<USpringArmComponent> SpringArm;

	UPROPERTY(VisibleAnywhere, Category = "Camera")
	TObjectPtr<UCameraComponent> ChaseCamera;

	UPROPERTY(VisibleAnywhere, Category = "Camera")
	TObjectPtr<UCameraComponent> CabCamera;

	// --- Tuning ---
	UPROPERTY(EditAnywhere, Category = "Forklift|Mesh")
	TObjectPtr<UStaticMesh> ForkliftMesh;

	UPROPERTY(EditAnywhere, Category = "Forklift|Drive")
	float MaxForwardSpeed = 420.f;

	UPROPERTY(EditAnywhere, Category = "Forklift|Drive")
	float MaxReverseSpeed = 250.f;

	UPROPERTY(EditAnywhere, Category = "Forklift|Drive")
	float Acceleration = 260.f;

	UPROPERTY(EditAnywhere, Category = "Forklift|Drive")
	float BrakeDeceleration = 700.f;

	UPROPERTY(EditAnywhere, Category = "Forklift|Drive")
	float CoastDeceleration = 350.f;

	/** Degrees per second. */
	UPROPERTY(EditAnywhere, Category = "Forklift|Drive")
	float TurnRate = 55.f;

	UPROPERTY(EditAnywhere, Category = "Forklift|Forks")
	float LiftSpeed = 100.f;

	/** Tines reach ~680 cm: enough for the top shelf (~630-660 cm). */
	UPROPERTY(EditAnywhere, Category = "Forklift|Forks")
	float MaxLift = 670.f;

	/** Where the driver's capsule centre sits while driving (forklift mesh space, origin on the floor). */
	UPROPERTY(EditAnywhere, Category = "Forklift|Driver")
	FVector DriverLocation = FVector(-80.f, 0.f, 120.f);

	/** Centre of the steering wheel knob (mesh space). The left wrist goes here. */
	UPROPERTY(EditAnywhere, Category = "Forklift|Driver")
	FVector SteeringWheelCenter = FVector(-82.f, -33.f, 143.f);

	/** Radius the left hand circles on while steering. */
	UPROPERTY(EditAnywhere, Category = "Forklift|Driver")
	float SteeringWheelRadius = 7.f;

	/** Control lever grip (mesh space). The right wrist goes here. */
	UPROPERTY(EditAnywhere, Category = "Forklift|Driver")
	FVector ControlLeverGrip = FVector(-32.f, 10.f, 142.f);

	/** Where the left elbow points, relative to Driver Location (so it follows the driver). */
	UPROPERTY(EditAnywhere, Category = "Forklift|Driver")
	FVector LeftElbowPoleOffset = FVector(-40.f, -60.f, 10.f);

	/** Where the right elbow points, relative to Driver Location (so it follows the driver). */
	UPROPERTY(EditAnywhere, Category = "Forklift|Driver")
	FVector RightElbowPoleOffset = FVector(10.f, 60.f, -20.f);

	/** Draws the hand targets (green) and elbow poles (yellow) while driving. */
	UPROPERTY(EditAnywhere, Category = "Forklift|Driver")
	bool bShowHandTargets = false;

	/** Driver facing relative to the forklift (0 = towards the forks). */
	UPROPERTY(EditAnywhere, Category = "Forklift|Driver")
	float DriverYaw = 0.f;

	/** Draws the collision boxes (body, legs, forks, cargo) while playing. Also toggled with C while driving. */
	UPROPERTY(EditAnywhere, Category = "Forklift|Collision")
	bool bShowCollision = false;

	/** Legs and tines are kept this far above the floor so floor seams don't stop the forklift. */
	UPROPERTY(EditAnywhere, Category = "Forklift|Collision")
	float FloorClearance = 4.f;

	/** The cargo box is shrunk this much on each side so wrap / plastic bounds don't snag on racks. */
	UPROPERTY(EditAnywhere, Category = "Forklift|Collision")
	float CargoInset = 2.f;

	/** Also collide with the render triangles of props that have no simple collision (more expensive). */
	UPROPERTY(EditAnywhere, Category = "Forklift|Collision")
	bool bUseComplexCollision = false;

private:
	void BuildMeshes();
	void BuildInput();

	void UpdateDrive(float Dt);
	void UpdateLift(float Dt);
	void UpdateHud() const;
	void SetLift(float NewLift);
	void SnapToGround();
	bool IsBlockedAt(const FVector& Location, const FQuat& Rotation) const;

	// --- Collision (multi-box, tested by hand because only the root box is swept by the engine) ---
	void GetShapes(const FVector& Location, const FQuat& Rotation, float LiftValue, uint8 Parts, float CargoBottomInset, TArray<FForkliftShape>& Out) const;
	void MakeQueryParams(FCollisionQueryParams& Blocking, FCollisionQueryParams& NoPickables) const;
	bool SweepShapes(const FVector& Delta, uint8 Parts, float CargoBottomInset, FHitResult& OutHit, uint8& OutPart) const;
	void MoveWithCollision(FVector Delta);
	void DrawCollision() const;
	void OnToggleCollisionDebug();

	void GetForkSamples(TArray<FVector>& Out) const;
	bool TryPickup();
	void GatherStack(AActor* Base, TArray<AActor*>& Out, int32 Depth) const;
	void AttachCargo(const TArray<AActor*>& Actors);
	void ReleaseCargo();
	void DropCargo();
	FBox GetCargoBounds() const;
	bool FindSurfaceBelowCargo(float MaxDistance, float& OutGap) const;
	void AddIgnoredActors(struct FCollisionQueryParams& Params) const;

	void OnThrottle(const FInputActionValue& Value);
	void OnSteer(const FInputActionValue& Value);
	void OnLook(const FInputActionValue& Value);
	void OnLift(const FInputActionValue& Value);
	void OnGrab();
	void OnExit();
	void OnToggleCamera();
	void UpdateDriverVisibility();
	void UpdateDriverHands(float Dt);

	UPROPERTY(Transient)
	TObjectPtr<ADepozitCharacter> Driver;

	/** The driver's normal anim class, restored when getting out. */
	UPROPERTY(Transient)
	TSubclassOf<UAnimInstance> DriverPreviousAnimClass;

	float WheelAngle = 0.f;
	float LeverThrottle = 0.f;
	float LeverLift = 0.f;

	UPROPERTY(Transient)
	TArray<TObjectPtr<AActor>> Cargo;

	UPROPERTY(Transient)
	TObjectPtr<UInputMappingContext> MappingContext;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> ThrottleAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> SteerAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> LookAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> LiftAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> GrabAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> ExitAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> CameraAction;

	UPROPERTY(Transient)
	TObjectPtr<UInputAction> DebugAction;

	/** Straddle legs / low front of the chassis (forklift mesh space). Built from the mesh. */
	TArray<FBox> ChassisBoxes;
	/** Tines, one per side (ForkRoot space). Built from the mesh. */
	TArray<FBox> TineBoxes;
	/** Fork carriage above the tines (ForkRoot space). */
	FBox CarriageBox = FBox(ForceInit);
	/** Bounds of everything on the forks (ForkRoot space), set when picking up. */
	FBox CargoLocalBox = FBox(ForceInit);

	float Speed = 0.f;
	float Lift = 0.f;
	float ThrottleInput = 0.f;
	float SteerInput = 0.f;
	float LiftInput = 0.f;
	double LastTransitionTime = -10.0;
	bool bMeshesBuilt = false;
};
