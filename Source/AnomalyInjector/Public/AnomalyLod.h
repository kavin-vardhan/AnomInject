#pragma once

#include "CoreMinimal.h"
#include "Compat/AnomalyEngineVersion.h"

class UWorld;
class UMeshComponent;
class UStaticMeshComponent;
class FSceneView;
class FSceneViewFamilyContext;

namespace AnomalyLod
{
	static constexpr int32 WorstLodSentinel = -1;
	static constexpr int32 MaxLodEntries = 8;

	ANOMALYINJECTOR_API TArray<TWeakObjectPtr<UMeshComponent>> ResolveLodComponents(UWorld* World, const FString& Substring);

	ANOMALYINJECTOR_API int32 GetWorstLod(const UMeshComponent* Component);

	ANOMALYINJECTOR_API bool HasMultipleLods(const UMeshComponent* Component);

	ANOMALYINJECTOR_API int32 GetForcedLod(const UMeshComponent* Component);

	ANOMALYINJECTOR_API void SetForcedLod(UMeshComponent* Component, int32 LodIndex);

	ANOMALYINJECTOR_API int32 ResolveTargetLod(const UMeshComponent* Component, int32 RequestedOrSentinel);

	struct FCurrentLod
	{
		int32 Level = -1;
		float ScreenSize = -1.0f;
		const TCHAR* Source = TEXT("undetermined");
		bool bKnown = false;
	};

	ANOMALYINJECTOR_API FCurrentLod GetCurrentLod(UWorld* World, const UMeshComponent* Component);
#if ANOMALY_ENGINE_425
	struct FEngineLodPrediction425
	{
		bool bValid = false;
		int32 EngineLod = -1;
		int32 MinLod = 0;
		int32 NumLods = 0;
		float ScreenSize = -1.0f;
	};
	struct ANOMALYINJECTOR_API FLodViewScope425
	{
		explicit FLodViewScope425(UWorld* World);
		~FLodViewScope425();
		FLodViewScope425(const FLodViewScope425&) = delete;
		FLodViewScope425& operator=(const FLodViewScope425&) = delete;
		bool IsValid() const { return View != nullptr; }
		const FSceneView* GetView() const { return View; }
		bool IsLodShowFlagEnabled() const { return bLodShowFlag; }
		float GetInvDistanceScale() const { return InvDistanceScale; }
	private:
		TUniquePtr<FSceneViewFamilyContext> Family;
		const FSceneView* View = nullptr;
		bool bLodShowFlag = true;
		float InvDistanceScale = 1.0f;
	};
	ANOMALYINJECTOR_API FCurrentLod PredictDrawnLod425(UWorld* World, const UMeshComponent* Component);
	ANOMALYINJECTOR_API FEngineLodPrediction425 PredictNaturalEngineLod425(const FLodViewScope425& Scope, const UStaticMeshComponent* Component);
	ANOMALYINJECTOR_API int32 GetLodTriangles425(const UStaticMeshComponent* Component, int32 (&OutTriangles)[MaxLodEntries]);
	ANOMALYINJECTOR_API bool IsForceLodCvarActive425();
#endif
}
