#include "ForkliftDriverAnimInstance.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "Animation/AttributesRuntime.h"
#include "Animation/BoneReference.h"
#include "BonePose.h"
#include "Components/SkeletalMeshComponent.h"
#include "TwoBoneIK.h"
#include "UObject/ConstructorHelpers.h"

UForkliftDriverAnimInstance::UForkliftDriverAnimInstance()
{
	static ConstructorHelpers::FObjectFinder<UAnimSequence> IdleFinder(
		TEXT("/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle"));
	static ConstructorHelpers::FObjectFinder<UAnimSequence> GripFinder(
		TEXT("/Game/Characters/Mannequins/Anims/Rifle/MF_Rifle_Idle_ADS.MF_Rifle_Idle_ADS"));

	if (IdleFinder.Succeeded())
	{
		BaseAnim = IdleFinder.Object;
	}
	if (GripFinder.Succeeded())
	{
		GripAnim = GripFinder.Object;
	}
}

void UForkliftDriverAnimInstance::SetHandGoals(const FDriverHandGoal& Left, const FDriverHandGoal& Right)
{
	LeftGoal = Left;
	RightGoal = Right;
	bHasGoals = true;
}

FAnimInstanceProxy* UForkliftDriverAnimInstance::CreateAnimInstanceProxy()
{
	return new FForkliftDriverAnimProxy(this);
}

void UForkliftDriverAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy)
{
	delete static_cast<FForkliftDriverAnimProxy*>(InProxy);
}

// ---------------------------------------------------------------------------------------------

void FForkliftDriverAnimProxy::PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds)
{
	FAnimInstanceProxy::PreUpdate(InAnimInstance, DeltaSeconds);

	const UForkliftDriverAnimInstance* Instance = CastChecked<UForkliftDriverAnimInstance>(InAnimInstance);
	BaseAnim = Instance->BaseAnim;
	GripAnim = Instance->GripAnim;

	if (BaseAnim)
	{
		const double Length = FMath::Max<double>(BaseAnim->GetPlayLength(), UE_KINDA_SMALL_NUMBER);
		BaseTime = FMath::Fmod(BaseTime + DeltaSeconds, Length);
	}

	// Blend the IK in over a quarter of a second after getting on.
	IKAlpha = Instance->bHasGoals ? FMath::Min(1.f, IKAlpha + DeltaSeconds * 4.f) : 0.f;

	if (const USkeletalMeshComponent* Mesh = Instance->GetSkelMeshComponent())
	{
		const FTransform& ToWorld = Mesh->GetComponentTransform();
		LeftHandCS = ToWorld.InverseTransformPosition(Instance->LeftGoal.Hand);
		LeftPoleCS = ToWorld.InverseTransformPosition(Instance->LeftGoal.Pole);
		RightHandCS = ToWorld.InverseTransformPosition(Instance->RightGoal.Hand);
		RightPoleCS = ToWorld.InverseTransformPosition(Instance->RightGoal.Pole);
	}
}

bool FForkliftDriverAnimProxy::IsFingerOf(const FBoneContainer& Bones, FCompactPoseBoneIndex Bone, FCompactPoseBoneIndex Hand) const
{
	FCompactPoseBoneIndex Parent = Bones.GetParentBoneIndex(Bone);
	while (Parent.IsValid())
	{
		if (Parent == Hand)
		{
			return true;
		}
		Parent = Bones.GetParentBoneIndex(Parent);
	}
	return false;
}

void FForkliftDriverAnimProxy::SolveArm(FCSPose<FCompactPose>& CSPose, const FName Upper, const FName Lower, const FName Hand,
	const FVector& GoalCS, const FVector& PoleCS) const
{
	const FBoneContainer& Bones = CSPose.GetPose().GetBoneContainer();

	FBoneReference UpperRef(Upper), LowerRef(Lower), HandRef(Hand);
	UpperRef.Initialize(Bones);
	LowerRef.Initialize(Bones);
	HandRef.Initialize(Bones);
	if (!UpperRef.IsValidToEvaluate(Bones) || !LowerRef.IsValidToEvaluate(Bones) || !HandRef.IsValidToEvaluate(Bones))
	{
		return;
	}

	const FCompactPoseBoneIndex UpperIdx = UpperRef.GetCompactPoseIndex(Bones);
	const FCompactPoseBoneIndex LowerIdx = LowerRef.GetCompactPoseIndex(Bones);
	const FCompactPoseBoneIndex HandIdx = HandRef.GetCompactPoseIndex(Bones);

	FTransform UpperCS = CSPose.GetComponentSpaceTransform(UpperIdx);
	FTransform LowerCS = CSPose.GetComponentSpaceTransform(LowerIdx);
	FTransform HandCS = CSPose.GetComponentSpaceTransform(HandIdx);
	const FQuat HandLocalRot = CSPose.GetPose()[HandIdx].GetRotation();

	const FVector Goal = FMath::Lerp(HandCS.GetLocation(), GoalCS, IKAlpha);
	const FVector Pole = FMath::Lerp(LowerCS.GetLocation(), PoleCS, IKAlpha);

	// A little stretch (max 5%) so the hand still reaches a control that is just out of reach,
	// instead of stopping short with a locked arm.
	AnimationCore::SolveTwoBoneIK(UpperCS, LowerCS, HandCS, Pole, Goal, true, 0.98, 1.05);

	// Keep the wrist as it was relative to the forearm, so the hand follows the arm naturally.
	HandCS.SetRotation(LowerCS.GetRotation() * HandLocalRot);

	const FBoneTransform Result[] = {
		FBoneTransform(UpperIdx, UpperCS),
		FBoneTransform(LowerIdx, LowerCS),
		FBoneTransform(HandIdx, HandCS),
	};
	CSPose.SafeSetCSBoneTransforms(Result);
}

bool FForkliftDriverAnimProxy::Evaluate(FPoseContext& Output)
{
	if (!BaseAnim)
	{
		Output.ResetToRefPose();
		return true;
	}

	// 1) Idle body pose.
	{
		FAnimationPoseData PoseData(Output);
		BaseAnim->GetAnimationPose(PoseData, FAnimExtractContext(BaseTime, false, {}, true));
	}

	const FBoneContainer& Bones = Output.Pose.GetBoneContainer();

	// 2) Fingers curled around a grip (copied from a weapon-holding pose).
	if (GripAnim && IKAlpha > 0.f)
	{
		FCompactPose GripPose;
		FBlendedCurve GripCurve;
		UE::Anim::FStackAttributeContainer GripAttributes;
		GripPose.SetBoneContainer(&Bones);
		GripCurve.InitFrom(Output.Curve);
		FAnimationPoseData GripData(GripPose, GripCurve, GripAttributes);
		GripAnim->GetAnimationPose(GripData, FAnimExtractContext(0.0));

		FBoneReference LeftHand(TEXT("hand_l")), RightHand(TEXT("hand_r"));
		LeftHand.Initialize(Bones);
		RightHand.Initialize(Bones);
		const FCompactPoseBoneIndex LeftIdx = LeftHand.GetCompactPoseIndex(Bones);
		const FCompactPoseBoneIndex RightIdx = RightHand.GetCompactPoseIndex(Bones);

		for (FCompactPoseBoneIndex Bone : Output.Pose.ForEachBoneIndex())
		{
			if ((LeftIdx.IsValid() && IsFingerOf(Bones, Bone, LeftIdx)) || (RightIdx.IsValid() && IsFingerOf(Bones, Bone, RightIdx)))
			{
				FTransform& Local = Output.Pose[Bone];
				Local.SetRotation(FQuat::Slerp(Local.GetRotation(), GripPose[Bone].GetRotation(), IKAlpha));
			}
		}
	}

	// 3) Arms to the wheel and the lever.
	if (IKAlpha > 0.f)
	{
		FCSPose<FCompactPose> CSPose;
		CSPose.InitPose(Output.Pose);
		SolveArm(CSPose, TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("hand_l"), LeftHandCS, LeftPoleCS);
		SolveArm(CSPose, TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("hand_r"), RightHandCS, RightPoleCS);
		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(CSPose), Output.Pose);
	}

	return true;
}
