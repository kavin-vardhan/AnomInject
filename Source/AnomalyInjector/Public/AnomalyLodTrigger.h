#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"
#include "AnomalyLod.h"
#include "AnomalyLodTriggerRule.h"
#include "AnomalyLodPreLockRule.h"

class UWorld;
class AActor;
class UMeshComponent;
class UStaticMeshComponent;
struct FAnomalyViewInfo;

namespace AnomalyLodTrigger
{
	struct FMotion
	{
		bool bValid = false;
		FVector CameraNow = FVector::ZeroVector;
		FVector CameraOld = FVector::ZeroVector;
		float YawNow = 0.0f;
		float YawRateDegPerS = 0.0f;
		float MoveSpeedCmPerS = 0.0f;
		float Seconds = 0.0f;
		float FrameSeconds = 0.0f;
		int32 FramesBack = 0;
	};

	struct FArmEvaluation
	{
		bool bArmable = false;
		AnomalyLodTriggerRule::EMode Mode = AnomalyLodTriggerRule::EMode::Auto;
		FString Refusal;
		int32 HeldLod = -1;
		float ReleaseScreenSize = -1.0f;
		float LookAheadScreenSize = -1.0f;
		int32 FramesAhead = -1;
		float ClosingSpeedCmPerS = 0.0f;
		float AngleOutsideFrustumDeg = -1.0f;
		AnomalyLod::FEngineLodPrediction Prediction;
	};

	struct FNaturalClaim
	{
		bool bClaimed = false;
		TWeakObjectPtr<UStaticMeshComponent> Mesh;
		int32 SavedForcedLod = 0;
		int32 HeldLod = -1;
		int32 FinestLod = 0;
		bool bWasPreLocked = false;
		bool bWasOffScreen = false;
		AnomalyLodPreLockRule::EPreLockReason PreLockReason = AnomalyLodPreLockRule::EPreLockReason::NotEligible;
		FString Refusal;
	};

	struct FHeldPixelSample
	{
		int32 MeasuredPx = -1;
		bool bBoundsCentreInView = false;
	};

	enum class ECaptureRenderRecord : uint8 { Unknown = 0, Available = 1, Unavailable = 2 };

	ANOMALYINJECTOR_API void SetCaptureRenderRecord(UWorld* World, ECaptureRenderRecord State);

	ANOMALYINJECTOR_API ECaptureRenderRecord GetCaptureRenderRecord(UWorld* World);

	struct FPredictStats
	{
		int32 Calls = 0;
		int32 Candidates = 0;
		double MsTotal = 0.0;
		double MsMax = 0.0;
	};

	ANOMALYINJECTOR_API void ResetPredictStats(UWorld* World);

	ANOMALYINJECTOR_API FPredictStats GetPredictStats(UWorld* World);

	ANOMALYINJECTOR_API int32 GetNaturalEarlyEnds(UWorld* World);

	ANOMALYINJECTOR_API AnomalyLodTriggerRule::FSettings GetSettings();

	ANOMALYINJECTOR_API AnomalyLodPreLockRule::FSettings GetNaturalSettings();

	ANOMALYINJECTOR_API void BeginNaturalCaptureSession(UWorld* World, bool bEnableNaturalMode, bool bMaskAvailable = true);

	ANOMALYINJECTOR_API void EndNaturalCaptureSession(UWorld* World, const TCHAR* Reason = TEXT("run_stop"), bool bEarly = false);

	ANOMALYINJECTOR_API void OnWorldTeardown(UWorld* World);

	ANOMALYINJECTOR_API bool IsNaturalModeActive(UWorld* World);

	ANOMALYINJECTOR_API bool IsNaturalMaskAvailable(UWorld* World);

	ANOMALYINJECTOR_API bool IsMeshOwnedByPreLock(const UStaticMeshComponent* Component);

	ANOMALYINJECTOR_API bool IsComponentRendererOnScreen(UWorld* World, const FAnomalyViewInfo& View,
		const UStaticMeshComponent* Mesh, float FovInsetDeg, bool& bOutBoundsCentreInView, float& OutHorizontalInsetDeg);

	ANOMALYINJECTOR_API FNaturalClaim ClaimNaturalCandidateForActor(UWorld* World, const AActor* Actor, bool bForceTrigger = false);

	ANOMALYINJECTOR_API void HandOffPostPopHold(UStaticMeshComponent* Mesh, int32 SavedForcedLod, int32 FinestLod);

	ANOMALYINJECTOR_API void NoteCooldown(const UStaticMeshComponent* Mesh);

	ANOMALYINJECTOR_API void BlacklistHidden(const UStaticMeshComponent* Mesh);

	ANOMALYINJECTOR_API void NoteHeldFramePixels(UWorld* World, uint64 FireStartFrame, int32 MeasuredPx, bool bBoundsCentreInView);

	ANOMALYINJECTOR_API void ConsumeHeldFramePixels(UWorld* World, uint64 FireStartFrame, TArray<FHeldPixelSample>& OutSamples);

	ANOMALYINJECTOR_API void RecordViewSample(UWorld* World);

	ANOMALYINJECTOR_API bool GetMotion(UWorld* World, FMotion& Out);

	ANOMALYINJECTOR_API const TCHAR* GetStaticRefusal(const UMeshComponent* Component);

	ANOMALYINJECTOR_API float GetComponentCoveragePct(UWorld* World, const UStaticMeshComponent* Component, bool* bOutOnScreen);

	ANOMALYINJECTOR_API float GetDistanceToBoundsCm(const FVector& Camera, const UStaticMeshComponent* Component);

	ANOMALYINJECTOR_API bool IsShadowPossiblyInView(UWorld* World, const UStaticMeshComponent* Component);

	ANOMALYINJECTOR_API FArmEvaluation EvaluateArm(UWorld* World, const AnomalyLod::FLodViewScope& Scope,
		UStaticMeshComponent* Component, AnomalyLodTriggerRule::EMode Requested, const AnomalyLodTriggerRule::FSettings& Settings);

	ANOMALYINJECTOR_API TArray<TWeakObjectPtr<AActor>> CollectArmableActors(UWorld* World, TMap<FString, int32>& OutRefusals);
}
