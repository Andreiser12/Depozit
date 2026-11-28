#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimInstanceProxy.h"
#include "ForkliftDriverAnimInstance.generated.h"

class UAnimSequence;

/** Hand IK goal in world space, plus the elbow pole (where the elbow should point). */
struct FDriverHandGoal
{
	FVector Hand = FVector::ZeroVector;
	FVector Pole = FVector::ZeroVector;
};

/**
 * Native (no-graph) anim proxy for the forklift driver:
 * idle pose -> fingers from a gripping pose -> two-bone IK on both arms.
 */
struct FForkliftDriverAnimProxy : public FAnimInstanceProxy
{
	FForkliftDriverAnimProxy() = default;
	explicit FForkliftDriverAnimProxy(UAnimInstance* InAnimInstance) : FAnimInstanceProxy(InAnimInstance) {}

	virtual void PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds) override;
	virtual bool Evaluate(FPoseContext& Output) override;

private:
	void SolveArm(FCSPose<FCompactPose>& CSPose, const FName Upper, const FName Lower, const FName Hand,
		const FVector& GoalCS, const FVector& PoleCS) const;
	bool IsFingerOf(const FBoneContainer& Bones, FCompactPoseBoneIndex Bone, FCompactPoseBoneIndex Hand) const;

	TObjectPtr<UAnimSequence> BaseAnim = nullptr;
	TObjectPtr<UAnimSequence> GripAnim = nullptr;
	double BaseTime = 0.0;
	float IKAlpha = 0.f;

	// Component space
	FVector LeftHandCS = FVector::ZeroVector;
	FVector LeftPoleCS = FVector::ZeroVector;
	FVector RightHandCS = FVector::ZeroVector;
	FVector RightPoleCS = FVector::ZeroVector;
};

/**
 * Used on the player's mesh while driving a forklift: stands idle with the left hand on the
 * steering wheel and the right hand on the control lever. The forklift feeds the hand goals.
 */
UCLASS(Transient, NotBlueprintable)
class DEPOZIT_API UForkliftDriverAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

public:
	UForkliftDriverAnimInstance();

	/** World-space goals for the wrists (hand_l / hand_r) and elbow poles. */
	void SetHandGoals(const FDriverHandGoal& Left, const FDriverHandGoal& Right);

	/** Body animation (idle). */
	UPROPERTY(EditAnywhere, Category = "Driver")
	TObjectPtr<UAnimSequence> BaseAnim;

	/** Animation whose finger pose is used for both hands (something holding a grip). */
	UPROPERTY(EditAnywhere, Category = "Driver")
	TObjectPtr<UAnimSequence> GripAnim;

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
	virtual void DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) override;

private:
	friend struct FForkliftDriverAnimProxy;

	FDriverHandGoal LeftGoal;
	FDriverHandGoal RightGoal;
	bool bHasGoals = false;
};
