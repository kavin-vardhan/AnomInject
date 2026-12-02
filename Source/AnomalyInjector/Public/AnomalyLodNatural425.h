#pragma once

#include "CoreMinimal.h"

class AActor;
class UStaticMeshComponent;
class UWorld;

namespace AnomalyLodNatural425
{
	ANOMALYINJECTOR_API void BeginSession(UWorld* World, bool bMaskAvailable = true);
	ANOMALYINJECTOR_API void EndSession();
	ANOMALYINJECTOR_API bool IsSessionActive();
	ANOMALYINJECTOR_API bool IsMeshOwnedByPreLock(const UStaticMeshComponent* Mesh);
	ANOMALYINJECTOR_API void TickSession(UWorld* World);
	ANOMALYINJECTOR_API int32 CollectPromotableActors(UWorld* World, TArray<AActor*>& OutActors);
	ANOMALYINJECTOR_API bool HasReadyCandidate(UWorld* World);
	ANOMALYINJECTOR_API void NoteHeldFramePixels(uint64 FireStartFrame, int32 MeasuredPx, bool bBoundsCentreInView);
	ANOMALYINJECTOR_API bool IsActorBoundsCentreInView(UWorld* World, const AActor* Actor);
}
