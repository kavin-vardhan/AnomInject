#include "AnomalyLodTrigger.h"

#include "AnomalyAutoInjectorSubsystem.h"
#include "AnomalyDefaults.h"
#include "AnomalyInjectorLog.h"
#include "AnomalyTerrain.h"
#include "AnomalyViewport.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/PlatformTime.h"
#include "UObject/ObjectKey.h"
#include "UObject/UObjectIterator.h"

namespace
{
	struct FViewSample
	{
		FVector Location = FVector::ZeroVector;
		float Yaw = 0.0f;
		double Time = 0.0;
		uint64 Frame = 0;
	};

	static constexpr int32 RingSize = 16;
	static constexpr int32 MotionFramesBack = AnomalyLodTriggerRule::MotionEstimateFrames;
	static constexpr float CandidateMaxDistanceCm = 10000.0f;
	static constexpr uint64 CandidateRebuildIntervalFrames = 600;
	static constexpr uint64 PreLockScanIntervalFrames = 10;

	struct FViewRing
	{
		TWeakObjectPtr<UWorld> World;
		FViewSample Samples[RingSize];
		int32 Count = 0;
		int32 Head = 0;
	};

	struct FCachedCandidate
	{
		TWeakObjectPtr<UStaticMeshComponent> Mesh;
		FObjectKey Key;
		int32 NumLods = 0;
		int32 FinestLod = 0;
		int32 CoarsestLod = 0;
		int32 FinestTris = 0;
		int32 CoarsestTris = 0;
		int32 Triangles[AnomalyLod::MaxLodEntries] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	};

	struct FPreLockEntry
	{
		TWeakObjectPtr<UStaticMeshComponent> Mesh;
		FObjectKey Key;
		int32 SavedForcedLod = 0;
		int32 NumLods = 0;
		int32 FinestLod = 0;
		int32 CoarsestLod = 0;
		int32 FinestTris = 0;
		int32 CoarsestTris = 0;
		int32 Triangles[AnomalyLod::MaxLodEntries] = { 0, 0, 0, 0, 0, 0, 0, 0 };
		AnomalyLodPreLockRule::EPreLockReason Reason = AnomalyLodPreLockRule::EPreLockReason::NotEligible;
		bool bWasOffScreen = false;
		uint64 LockedAtFrame = 0;
	};

	struct FPostPopEntry
	{
		TWeakObjectPtr<UStaticMeshComponent> Mesh;
		FObjectKey Key;
		int32 SavedForcedLod = 0;
		int32 FinestLod = 0;
	};

	struct FNaturalSession
	{
		bool bActive = false;
		bool bMaskAvailable = true;
		TWeakObjectPtr<UWorld> World;
		uint64 CandidateListFrame = 0;
		uint64 LastPreLockScanFrame = 0;
		TArray<FCachedCandidate> Candidates;
		TArray<FPreLockEntry> PreLockPool;
		TArray<FPostPopEntry> PostPopHolds;
		TMap<FObjectKey, uint64> CooldownFrameByMesh;
		TSet<FObjectKey> HiddenBlacklist;
		TMap<uint64, TArray<AnomalyLodTrigger::FHeldPixelSample>> HeldPixelsByFire;
	};

	struct FWorldNaturalState
	{
		FNaturalSession Session;
		int32 EarlyEnds = 0;
	};

	TMap<FObjectKey, FWorldNaturalState>& NaturalStates()
	{
		static TMap<FObjectKey, FWorldNaturalState> Map;
		return Map;
	}

	TMap<FObjectKey, FViewRing>& ViewRings()
	{
		static TMap<FObjectKey, FViewRing> Map;
		return Map;
	}

	TMap<FObjectKey, AnomalyLodTrigger::ECaptureRenderRecord>& RenderRecords()
	{
		static TMap<FObjectKey, AnomalyLodTrigger::ECaptureRenderRecord> Map;
		return Map;
	}

	TMap<FObjectKey, AnomalyLodTrigger::FPredictStats>& PredictStatsByWorld()
	{
		static TMap<FObjectKey, AnomalyLodTrigger::FPredictStats> Map;
		return Map;
	}

	FString DescribeWorldName(const UWorld* World)
	{
		if (!World)
		{
			return FString(TEXT("<null>"));
		}
		const TCHAR* Net = TEXT("standalone");
		switch (World->GetNetMode())
		{
			case NM_DedicatedServer: Net = TEXT("dedicated_server"); break;
			case NM_ListenServer: Net = TEXT("listen_server"); break;
			case NM_Client: Net = TEXT("client"); break;
			default: break;
		}
		return FString::Printf(TEXT("%s(%s)"), *World->GetName(), Net);
	}

	void RestoreAndClearNaturalSession(FNaturalSession& NS, const FString& WorldLabel, const TCHAR* Reason, bool bEarly, int32* OutEarlyEnds)
	{
		int32 RestoredPreLock = 0;
		int32 RestoredPostPop = 0;
		for (const FPreLockEntry& E : NS.PreLockPool)
		{
			if (UStaticMeshComponent* Mesh = E.Mesh.Get())
			{
				if (Mesh->ForcedLodModel != E.SavedForcedLod)
				{
					Mesh->SetForcedLodModel(E.SavedForcedLod);
					++RestoredPreLock;
				}
			}
		}
		for (const FPostPopEntry& E : NS.PostPopHolds)
		{
			if (UStaticMeshComponent* Mesh = E.Mesh.Get())
			{
				if (Mesh->ForcedLodModel != E.SavedForcedLod)
				{
					Mesh->SetForcedLodModel(E.SavedForcedLod);
					++RestoredPostPop;
				}
			}
		}
		const bool bWasActive = NS.bActive;
		if (bWasActive && bEarly && OutEarlyEnds)
		{
			++(*OutEarlyEnds);
		}
		if (bWasActive || RestoredPreLock > 0 || RestoredPostPop > 0)
		{
			UE_LOG(LogAnomaly, Log,
				TEXT("lod_popping(natural): SESSION ENDED world='%s' reason=%s early=%d restored_prelock=%d restored_postpop=%d."),
				*WorldLabel, Reason ? Reason : TEXT("unknown"), (bWasActive && bEarly) ? 1 : 0, RestoredPreLock, RestoredPostPop);
		}
		NS = FNaturalSession();
	}

	void PruneStaleWorlds()
	{
		TArray<FObjectKey> DeadRings;
		for (const TPair<FObjectKey, FViewRing>& KV : ViewRings())
		{
			if (!KV.Value.World.IsValid())
			{
				DeadRings.Add(KV.Key);
			}
		}
		for (const FObjectKey& K : DeadRings)
		{
			ViewRings().Remove(K);
		}

		TArray<FObjectKey> DeadSessions;
		for (TPair<FObjectKey, FWorldNaturalState>& KV : NaturalStates())
		{
			const AnomalyLodPreLockRule::EWorldTickAction Act =
				AnomalyLodPreLockRule::DecideWorldSessionTick(KV.Value.Session.bActive, KV.Value.Session.World.IsValid(), false);
			if (Act == AnomalyLodPreLockRule::EWorldTickAction::PruneStaleSession)
			{
				RestoreAndClearNaturalSession(KV.Value.Session, TEXT("<stale_world>"), TEXT("world_gc"), true, &KV.Value.EarlyEnds);
				DeadSessions.Add(KV.Key);
			}
			else if (!KV.Value.Session.bActive && !KV.Value.Session.World.IsValid())
			{
				DeadSessions.Add(KV.Key);
			}
		}
		for (const FObjectKey& K : DeadSessions)
		{
			NaturalStates().Remove(K);
			RenderRecords().Remove(K);
			PredictStatsByWorld().Remove(K);
		}
	}

	FNaturalSession* FindActiveNaturalSession(UWorld* World)
	{
		if (!World)
		{
			return nullptr;
		}
		FWorldNaturalState* State = NaturalStates().Find(FObjectKey(World));
		if (!State || !State->Session.bActive || State->Session.World.Get() != World)
		{
			return nullptr;
		}
		return &State->Session;
	}

	struct FPredictTimer
	{
		FObjectKey WorldKey;
		double Start = FPlatformTime::Seconds();
		int32 Candidates = 0;
		explicit FPredictTimer(UWorld* World) : WorldKey(World) {}
		~FPredictTimer()
		{
			if (!WorldKey.ResolveObjectPtr())
			{
				return;
			}
			const double Ms = (FPlatformTime::Seconds() - Start) * 1000.0;
			AnomalyLodTrigger::FPredictStats& Stats = PredictStatsByWorld().FindOrAdd(WorldKey);
			++Stats.Calls;
			Stats.Candidates += Candidates;
			Stats.MsTotal += Ms;
			Stats.MsMax = FMath::Max(Stats.MsMax, Ms);
		}
	};

	float CoveragePctFromRect(const FVector2D& Min, const FVector2D& Max)
	{
		const double W = FMath::Clamp((double)Max.X, 0.0, 1.0) - FMath::Clamp((double)Min.X, 0.0, 1.0);
		const double H = FMath::Clamp((double)Max.Y, 0.0, 1.0) - FMath::Clamp((double)Min.Y, 0.0, 1.0);
		return (float)(FMath::Max(0.0, W) * FMath::Max(0.0, H) * 100.0);
	}

	float ProjectComponentBoxPct(const FAnomalyViewInfo& View, const UStaticMeshComponent* Component)
	{
		if (!Component)
		{
			return 0.0f;
		}
		FVector2D Min(FVector2D::ZeroVector);
		FVector2D Max(FVector2D::ZeroVector);
		if (!AnomalyViewport::ProjectBoxToScreenRect(View, Component->Bounds.GetBox(), Min, Max))
		{
			return 0.0f;
		}
		return CoveragePctFromRect(Min, Max);
	}

	bool IsRecentlyRendered(UWorld* World, const UStaticMeshComponent* Mesh, float FrameSeconds)
	{
		if (!World || !Mesh)
		{
			return false;
		}
		const float LastRender = Mesh->GetLastRenderTimeOnScreen();
		if (LastRender <= 0.0f)
		{
			return false;
		}
		const float Now = (float)World->GetTimeSeconds();
		const float Threshold = FMath::Max(0.15f, 2.5f * FMath::Max(0.008f, FrameSeconds));
		return (Now - LastRender) <= Threshold;
	}

	void ComputeBoundsViewAngles(const FAnomalyViewInfo& View, const UStaticMeshComponent* Mesh,
		bool& bOutInFront, float& OutHorizontalInsetDeg)
	{
		bOutInFront = false;
		OutHorizontalInsetDeg = -180.0f;
		if (!Mesh || !View.bValid)
		{
			return;
		}
		const FVector ToCentre = Mesh->Bounds.Origin - View.Origin;
		if (ToCentre.IsNearlyZero())
		{
			return;
		}
		const FVector Forward = View.Rotation.Vector();
		bOutInFront = FVector::DotProduct(Forward, ToCentre) > 0.0;
		if (!bOutInFront)
		{
			return;
		}
		const float DeltaYaw = FMath::Abs(FRotator::NormalizeAxis(ToCentre.Rotation().Yaw - View.Rotation.Yaw));
		const float HalfFov = FMath::Max(1.0f, View.HorizontalFOVDeg * 0.5f);
		OutHorizontalInsetDeg = HalfFov - DeltaYaw;
	}

	bool IsActorTargetedByOtherLiveFire(UWorld* World, const AActor* Actor)
	{
		if (!World || !Actor)
		{
			return false;
		}
		const UAnomalyAutoInjectorSubsystem* Auto = World->GetSubsystem<UAnomalyAutoInjectorSubsystem>();
		if (!Auto)
		{
			return false;
		}
		for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
		{
			if (F.TargetActor.Get() == Actor)
			{
				return true;
			}
		}
		return false;
	}

	bool IsKeyInPoolOrPostPop(const FNaturalSession& NS, const FObjectKey& Key)
	{
		for (const FPreLockEntry& E : NS.PreLockPool)
		{
			if (E.Key == Key)
			{
				return true;
			}
		}
		for (const FPostPopEntry& E : NS.PostPopHolds)
		{
			if (E.Key == Key)
			{
				return true;
			}
		}
		return false;
	}

	int32 FramesSinceMeshCooldown(const FNaturalSession& NS, const FObjectKey& Key)
	{
		const uint64* At = NS.CooldownFrameByMesh.Find(Key);
		if (!At)
		{
			return 1000000;
		}
		return GFrameCounter >= *At ? (int32)FMath::Min<uint64>(1000000ull, GFrameCounter - *At) : 0;
	}

	void RebuildCandidateList(UWorld* World, FNaturalSession& NS, const AnomalyLodPreLockRule::FSettings& S)
	{
		NS.Candidates.Reset();
		NS.CandidateListFrame = GFrameCounter;
		if (!World)
		{
			return;
		}
		TMap<const AActor*, float> ActorMaxRadius;
		for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
		{
			const UPrimitiveComponent* P = *It;
			if (!P || P->IsTemplate() || P->GetWorld() != World || !P->IsRegistered())
			{
				continue;
			}
			const AActor* Owner = P->GetOwner();
			if (!Owner || !AnomalyViewport::IsRenderableComponentReadOnly(P))
			{
				continue;
			}
			float& MaxR = ActorMaxRadius.FindOrAdd(Owner);
			MaxR = FMath::Max(MaxR, (float)P->Bounds.SphereRadius);
		}
		const bool bAllowTranslucent = AnomalyDefaults::GetAllowTranslucentOnlyTargets();
		for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
		{
			UStaticMeshComponent* C = *It;
			if (!C || C->IsTemplate() || C->GetWorld() != World || !C->IsRegistered() || !C->IsVisible())
			{
				continue;
			}
			if (C->IsA<UInstancedStaticMeshComponent>())
			{
				continue;
			}
			AActor* Owner = C->GetOwner();
			if (!Owner || !AnomalyViewport::IsRenderableComponentReadOnly(C))
			{
				continue;
			}
			if (AnomalyViewport::IsActorHostHidden(Owner) || AnomalyViewport::IsActorHlodProxy(Owner)
				|| !AnomalyViewport::GetTargetRefusal(Owner).IsEmpty())
			{
				continue;
			}
			if (AnomalyViewport::ComponentDrawsNanite(C))
			{
				continue;
			}
			if (!bAllowTranslucent && AnomalyViewport::IsTranslucentOnlyComponent(C, true))
			{
				continue;
			}
			if (C->ForcedLodModel != 0 && !AnomalyLodTrigger::IsMeshOwnedByPreLock(C))
			{
				continue;
			}
			if (AnomalyLod::GetForcedLodRefusal(C) != AnomalyLodPolicy::EForcedLodRefusal::None)
			{
				continue;
			}
			float Sizes[AnomalyLod::MaxLodEntries];
			int32 Tris[AnomalyLod::MaxLodEntries];
			const int32 NumLods = AnomalyLod::GetLodScreenSizes(C, Sizes, Tris);
			const AnomalyLod::FLodFacts Facts = AnomalyLod::GetLodFacts(C);
			const int32 FinestLod = FMath::Clamp(Facts.FirstUsable, 0, FMath::Max(0, NumLods - 1));
			const int32 CoarsestLod = NumLods - 1;

			AnomalyLodPreLockRule::FCandidateGeomInput G;
			G.NumLods = NumLods;
			G.MinLod = FinestLod;
			G.CoarsestLod = CoarsestLod;
			G.FinestTriangles = (FinestLod >= 0 && FinestLod < AnomalyLod::MaxLodEntries) ? Tris[FinestLod] : 0;
			G.CoarsestTriangles = (CoarsestLod >= 0 && CoarsestLod < AnomalyLod::MaxLodEntries) ? Tris[CoarsestLod] : 0;
			G.BoundsRadiusCm = (float)C->Bounds.SphereRadius;
			G.ActorMaxRadiusCm = ActorMaxRadius.FindRef(Owner);
			G.BoxExtentX = (float)C->Bounds.BoxExtent.X;
			G.BoxExtentY = (float)C->Bounds.BoxExtent.Y;
			G.BoxExtentZ = (float)C->Bounds.BoxExtent.Z;
			G.bTerrain = AnomalyTerrain::Classify(Owner).bTerrain;
			if (AnomalyLodPreLockRule::CandidateGeometryRefusal(G, S) != nullptr)
			{
				continue;
			}
			FCachedCandidate Cand;
			Cand.Mesh = C;
			Cand.Key = FObjectKey(C);
			Cand.NumLods = NumLods;
			Cand.FinestLod = FinestLod;
			Cand.CoarsestLod = CoarsestLod;
			Cand.FinestTris = G.FinestTriangles;
			Cand.CoarsestTris = G.CoarsestTriangles;
			for (int32 i = 0; i < AnomalyLod::MaxLodEntries; ++i)
			{
				Cand.Triangles[i] = Tris[i];
			}
			NS.Candidates.Add(MoveTemp(Cand));
		}
		UE_LOG(LogAnomaly, Log,
			TEXT("lod_popping(natural): candidate list rebuilt - %d eligible static mesh(es) (minRadius=%.0fcm triRatio=%d)."),
			NS.Candidates.Num(), S.MinBoundsRadiusCm, S.MinFinestTriangleRatio);
	}

	void MaintainPostPopHolds(UWorld* World, FNaturalSession& NS, const FAnomalyViewInfo& View, const AnomalyLod::FLodViewScope& Scope,
		float FrameSeconds, const AnomalyLodPreLockRule::FSettings& S)
	{
		for (int32 i = NS.PostPopHolds.Num() - 1; i >= 0; --i)
		{
			FPostPopEntry& E = NS.PostPopHolds[i];
			UStaticMeshComponent* Mesh = E.Mesh.Get();
			if (!Mesh)
			{
				NS.PostPopHolds.RemoveAtSwap(i);
				continue;
			}
			bool bCentreInView = false;
			float InsetDeg = -180.0f;
			const bool bOnScreen = AnomalyLodTrigger::IsComponentRendererOnScreen(World, View, Mesh, 0.0f, bCentreInView, InsetDeg);
			int32 EngineLod = -1;
			bool bTemporalAgree = false;
			if (bOnScreen && Scope.IsValid())
			{
				const AnomalyLod::FEngineLodPrediction Pred = AnomalyLod::PredictEngineLod(Scope.GetView(), Mesh);
				if (Pred.bValid)
				{
					EngineLod = Pred.EngineLod;
					bTemporalAgree = AnomalyLodTriggerRule::TemporalAgree(Pred.TemporalLod0, Pred.TemporalLod1);
				}
			}
			if (AnomalyLodPreLockRule::ShouldReleasePostPop(bOnScreen, EngineLod, E.FinestLod, bTemporalAgree))
			{
				Mesh->SetForcedLodModel(E.SavedForcedLod);
				NS.CooldownFrameByMesh.Add(E.Key, GFrameCounter);
				UE_LOG(LogAnomaly, Log,
					TEXT("lod_popping(natural): POST-POP RELEASE '%s' -> forced_lod_model=%d (onScreen=%d engineLod=%d finest=%d)."),
					*Mesh->GetName(), E.SavedForcedLod, bOnScreen ? 1 : 0, EngineLod, E.FinestLod);
				NS.PostPopHolds.RemoveAtSwap(i);
			}
		}
	}

	void MaintainPreLockPool(UWorld* World, FNaturalSession& NS, const FAnomalyViewInfo& View, float FrameSeconds,
		const AnomalyLodPreLockRule::FSettings& S)
	{
		const FVector Forward = View.Rotation.Vector();
		for (int32 i = NS.PreLockPool.Num() - 1; i >= 0; --i)
		{
			FPreLockEntry& E = NS.PreLockPool[i];
			UStaticMeshComponent* Mesh = E.Mesh.Get();
			if (!Mesh || !Mesh->IsRegistered())
			{
				NS.PreLockPool.RemoveAtSwap(i);
				continue;
			}
			const AActor* Owner = Mesh->GetOwner();
			const bool bHiddenOrInvalid = !Owner || AnomalyViewport::IsActorHostHidden(Owner) || !Mesh->IsVisible()
				|| NS.HiddenBlacklist.Contains(E.Key) || IsActorTargetedByOtherLiveFire(World, Owner);
			const float DistCm = AnomalyLodTrigger::GetDistanceToBoundsCm(View.Origin, Mesh);
			const bool bInFrustum = AnomalyViewport::IsComponentInFrustum(View, Mesh);
			const bool bDrawn = IsRecentlyRendered(World, Mesh, FrameSeconds);
			const bool bBehind = FVector::DotProduct(Forward, Mesh->Bounds.Origin - View.Origin) < 0.0;
			const bool bFarEvict = AnomalyLodPreLockRule::ShouldEvictPreLockEntry(bInFrustum, bDrawn, bBehind, DistCm, S);
			if (bHiddenOrInvalid || bFarEvict)
			{
				if (Mesh->ForcedLodModel != E.SavedForcedLod)
				{
					Mesh->SetForcedLodModel(E.SavedForcedLod);
				}
				NS.PreLockPool.RemoveAtSwap(i);
			}
		}

		struct FBehindEvictCand
		{
			int32 Index = -1;
			float DistCm = 0.0f;
		};
		int32 BehindOrSideCount = 0;
		TArray<FBehindEvictCand> Evictable;
		for (int32 i = 0; i < NS.PreLockPool.Num(); ++i)
		{
			const UStaticMeshComponent* Mesh = NS.PreLockPool[i].Mesh.Get();
			if (!Mesh)
			{
				continue;
			}
			const FVector ToMesh = (Mesh->Bounds.Origin - View.Origin).GetSafeNormal();
			const float ForwardDot = (float)FVector::DotProduct(Forward, ToMesh);
			if (!AnomalyLodPreLockRule::IsInAheadCone(ForwardDot, S))
			{
				++BehindOrSideCount;
				const bool bInFrustum = AnomalyViewport::IsComponentInFrustum(View, Mesh);
				const bool bDrawn = IsRecentlyRendered(World, Mesh, FrameSeconds);
				if (!bInFrustum || !bDrawn)
				{
					Evictable.Add({ i, AnomalyLodTrigger::GetDistanceToBoundsCm(View.Origin, Mesh) });
				}
			}
		}
		if (BehindOrSideCount > S.MaxBehindOrSidePreLocked && Evictable.Num() > 0)
		{
			Evictable.Sort([](const FBehindEvictCand& A, const FBehindEvictCand& B) { return A.DistCm > B.DistCm; });
			const int32 ToDrop = FMath::Min(BehindOrSideCount - S.MaxBehindOrSidePreLocked, Evictable.Num());
			TArray<int32> DropIndices;
			DropIndices.Reserve(ToDrop);
			for (int32 k = 0; k < ToDrop; ++k)
			{
				DropIndices.Add(Evictable[k].Index);
			}
			DropIndices.Sort([](int32 A, int32 B) { return A > B; });
			for (int32 Idx : DropIndices)
			{
				FPreLockEntry& E = NS.PreLockPool[Idx];
				if (UStaticMeshComponent* Mesh = E.Mesh.Get())
				{
					if (Mesh->ForcedLodModel != E.SavedForcedLod)
					{
						Mesh->SetForcedLodModel(E.SavedForcedLod);
					}
				}
				NS.PreLockPool.RemoveAtSwap(Idx);
			}
		}
	}

	void ReplenishPreLockPool(UWorld* World, FNaturalSession& NS, const FAnomalyViewInfo& View, const AnomalyLod::FLodViewScope& Scope,
		float FrameSeconds, const AnomalyLodPreLockRule::FSettings& S, bool bCaptureStartInit)
	{
		if (!World || !View.bValid || NS.PreLockPool.Num() >= S.MaxPreLocked)
		{
			return;
		}
		if (AnomalyLod::IsForceLodCvarActive())
		{
			return;
		}
		const FVector Forward = View.Rotation.Vector();
		int32 BehindOrSideCount = 0;
		for (const FPreLockEntry& Existing : NS.PreLockPool)
		{
			if (const UStaticMeshComponent* ExMesh = Existing.Mesh.Get())
			{
				const FVector ToEx = (ExMesh->Bounds.Origin - View.Origin).GetSafeNormal();
				const float ExDot = (float)FVector::DotProduct(Forward, ToEx);
				if (!AnomalyLodPreLockRule::IsInAheadCone(ExDot, S))
				{
					++BehindOrSideCount;
				}
			}
		}
		struct FScoredCand
		{
			int32 Index = -1;
			float DistCm = 0.0f;
			bool bAhead = false;
			AnomalyLodPreLockRule::EPreLockReason Reason = AnomalyLodPreLockRule::EPreLockReason::NotEligible;
		};
		TArray<FScoredCand> Ready;
		for (int32 i = 0; i < NS.Candidates.Num(); ++i)
		{
			const FCachedCandidate& C = NS.Candidates[i];
			UStaticMeshComponent* Mesh = C.Mesh.Get();
			if (!Mesh || !Mesh->IsRegistered() || !Mesh->IsVisible() || Mesh->ForcedLodModel != 0)
			{
				continue;
			}
			const AActor* Owner = Mesh->GetOwner();
			if (!Owner || AnomalyViewport::IsActorHostHidden(Owner) || NS.HiddenBlacklist.Contains(C.Key)
				|| IsKeyInPoolOrPostPop(NS, C.Key) || IsActorTargetedByOtherLiveFire(World, Owner))
			{
				continue;
			}
			if (FramesSinceMeshCooldown(NS, C.Key) < S.CooldownFrames)
			{
				continue;
			}
			const float DistCm = AnomalyLodTrigger::GetDistanceToBoundsCm(View.Origin, Mesh);
			if (DistCm > S.PreLockMaxDistCm)
			{
				continue;
			}
			const bool bInFrustum = AnomalyViewport::IsComponentInFrustum(View, Mesh);
			const bool bDrawn = IsRecentlyRendered(World, Mesh, FrameSeconds);
			const float BoxPct = bInFrustum ? ProjectComponentBoxPct(View, Mesh) : 0.0f;
			int32 EngineLod = -1;
			bool bTemporalAgree = false;
			if (Scope.IsValid())
			{
				const AnomalyLod::FEngineLodPrediction Pred = AnomalyLod::PredictEngineLod(Scope.GetView(), Mesh);
				if (Pred.bValid)
				{
					EngineLod = Pred.EngineLod;
					bTemporalAgree = AnomalyLodTriggerRule::TemporalAgree(Pred.TemporalLod0, Pred.TemporalLod1);
				}
			}
			AnomalyLodPreLockRule::FPreLockEvalInput In;
			In.bCaptureStartInit = bCaptureStartInit;
			In.bInFrustum = bInFrustum;
			In.bRecentlyRendered = bDrawn;
			In.DistanceCm = DistCm;
			In.BoxPct = BoxPct;
			In.EngineLod = EngineLod;
			In.CoarsestLod = C.CoarsestLod;
			In.bTemporalAgree = bTemporalAgree;
			const AnomalyLodPreLockRule::EPreLockReason Reason = AnomalyLodPreLockRule::EvaluatePreLock(In, S);
			if (Reason != AnomalyLodPreLockRule::EPreLockReason::NotEligible)
			{
				const FVector ToMesh = (Mesh->Bounds.Origin - View.Origin).GetSafeNormal();
				const float ForwardDot = (float)FVector::DotProduct(Forward, ToMesh);
				const bool bAhead = AnomalyLodPreLockRule::IsInAheadCone(ForwardDot, S);
				Ready.Add({ i, DistCm, bAhead, Reason });
			}
		}
		Ready.Sort([](const FScoredCand& A, const FScoredCand& B)
		{
			if (A.bAhead != B.bAhead)
			{
				return A.bAhead;
			}
			return A.DistCm < B.DistCm;
		});

		int32 Added = 0;
		for (const FScoredCand& SC : Ready)
		{
			if (!AnomalyLodPreLockRule::CanPreLockInPool(NS.PreLockPool.Num(), BehindOrSideCount, SC.bAhead, S))
			{
				if (NS.PreLockPool.Num() >= S.MaxPreLocked)
				{
					break;
				}
				continue;
			}
			const FCachedCandidate& C = NS.Candidates[SC.Index];
			UStaticMeshComponent* Mesh = C.Mesh.Get();
			if (!Mesh)
			{
				continue;
			}
			const FVector Pos = Mesh->Bounds.Origin;
			bool bSpaced = true;
			for (const FPreLockEntry& Existing : NS.PreLockPool)
			{
				if (const UStaticMeshComponent* ExMesh = Existing.Mesh.Get())
				{
					const float Sep = (float)FVector::Dist(Pos, ExMesh->Bounds.Origin);
					if (!AnomalyLodPreLockRule::IsSpacingClear(Sep, S.PreLockSpacingCm))
					{
						bSpaced = false;
						break;
					}
				}
			}
			if (!bSpaced)
			{
				continue;
			}
			FPreLockEntry Entry;
			Entry.Mesh = Mesh;
			Entry.Key = C.Key;
			Entry.SavedForcedLod = Mesh->ForcedLodModel;
			Entry.NumLods = C.NumLods;
			Entry.FinestLod = C.FinestLod;
			Entry.CoarsestLod = C.CoarsestLod;
			Entry.FinestTris = C.FinestTris;
			Entry.CoarsestTris = C.CoarsestTris;
			for (int32 k = 0; k < AnomalyLod::MaxLodEntries; ++k)
			{
				Entry.Triangles[k] = C.Triangles[k];
			}
			Entry.Reason = SC.Reason;
			Entry.bWasOffScreen = (SC.Reason == AnomalyLodPreLockRule::EPreLockReason::OffScreenOrOccluded);
			Entry.LockedAtFrame = GFrameCounter;
			Mesh->SetForcedLodModel(C.CoarsestLod + 1);
			NS.PreLockPool.Add(MoveTemp(Entry));
			if (!SC.bAhead)
			{
				++BehindOrSideCount;
			}
			++Added;
		}
		if (Added > 0)
		{
			const int32 AheadCount = NS.PreLockPool.Num() - BehindOrSideCount;
			UE_LOG(LogAnomaly, Log,
				TEXT("lod_popping(natural): PRE-LOCKED +%d mesh(es) (pool=%d/%d ahead=%d behind_or_side=%d init=%d)."),
				Added, NS.PreLockPool.Num(), S.MaxPreLocked, AheadCount, BehindOrSideCount, bCaptureStartInit ? 1 : 0);
		}
	}

	const char* EvaluateEntryPromotion(UWorld* World, const FNaturalSession& NS, const FAnomalyViewInfo& View, const AnomalyLod::FLodViewScope& Scope,
		const AnomalyLodTrigger::FMotion& Motion, const UAnomalyAutoInjectorSubsystem* Auto,
		const UStaticMeshComponent* Mesh, const FObjectKey& Key, int32 CoarsestLod, int32 CoarsestTris,
		const int32 (&Triangles)[AnomalyLod::MaxLodEntries], bool bWasOffScreen, bool bWasPreLocked, bool bForceTrigger,
		const AnomalyLodPreLockRule::FSettings& S, float& OutScore, AnomalyLod::FEngineLodPrediction& OutPred)
	{
		OutScore = 0.0f;
		OutPred = AnomalyLod::FEngineLodPrediction();
		if (!Mesh || !Mesh->IsRegistered() || !Mesh->IsVisible())
		{
			return "not_rendering";
		}
		const AActor* Owner = Mesh->GetOwner();
		if (!Owner || AnomalyViewport::IsActorHostHidden(Owner))
		{
			return "target_hidden";
		}
		bool bCentreInView = false;
		float InsetDeg = -180.0f;
		ComputeBoundsViewAngles(View, Mesh, bCentreInView, InsetDeg);
		const bool bInFrustum = AnomalyViewport::IsComponentInFrustum(View, Mesh);
		const float FrameSec = Motion.bValid ? Motion.FrameSeconds : (1.0f / 30.0f);
		const bool bDrawn = IsRecentlyRendered(World, Mesh, FrameSec);
		const float DistCm = AnomalyLodTrigger::GetDistanceToBoundsCm(View.Origin, Mesh);
		const float BoxPct = bInFrustum ? ProjectComponentBoxPct(View, Mesh) : 0.0f;

		if (Scope.IsValid())
		{
			OutPred = AnomalyLod::PredictEngineLod(Scope.GetView(), Mesh);
		}
		const int32 EngineLod = OutPred.bValid ? OutPred.EngineLod : -1;
		const bool bTemporalAgree = OutPred.bValid && AnomalyLodTriggerRule::TemporalAgree(OutPred.TemporalLod0, OutPred.TemporalLod1);
		const int32 EngineTris = (EngineLod >= 0 && EngineLod < AnomalyLod::MaxLodEntries) ? Triangles[EngineLod] : 0;

		bool bCensusActive = false;
		bool bHasCensusSample = false;
		int32 CensusAge = -1;
		int32 CensusWindow = 0;
		float CensusDrawnPct = -1.0f;
		bool bCensusZero = false;
		if (Auto && Auto->HasCensusProvider())
		{
			bCensusActive = true;
			const FAnomalyCensusOpinion Op = Auto->QueryCensusOpinion(Owner);
			CensusWindow = FMath::Max(0, Op.WindowTicks);
			if (Op.Decision == EAnomalyCensusDecision::ExcludedZero)
			{
				bHasCensusSample = true;
				CensusAge = Op.AgeTicks;
				CensusDrawnPct = 0.0f;
				bCensusZero = true;
			}
			else if (Op.AgeTicks >= 0 && Op.DrawnPct >= 0.0f)
			{
				bHasCensusSample = true;
				CensusAge = Op.AgeTicks;
				CensusDrawnPct = Op.DrawnPct;
				bCensusZero = (Op.DrawnPct <= 0.0f);
			}
		}

		AnomalyLodPreLockRule::FPromoteInput P;
		P.bBlacklisted = NS.HiddenBlacklist.Contains(Key);
		P.FramesSinceCooldown = FramesSinceMeshCooldown(NS, Key);
		P.bHasMotion = Motion.bValid;
		P.MoveSpeedCmPerS = Motion.MoveSpeedCmPerS;
		P.AbsYawRateDegPerS = FMath::Abs(Motion.YawRateDegPerS);
		P.bForceTrigger = bForceTrigger;
		P.bBoundsCentreInFront = bCentreInView;
		P.HorizontalInsetDeg = InsetDeg;
		P.bInFrustum = bInFrustum;
		P.bRecentlyRendered = bDrawn;
		P.DistanceCm = DistCm;
		P.EngineLod = EngineLod;
		P.CoarsestLod = CoarsestLod;
		P.bTemporalAgree = bTemporalAgree;
		P.EngineTriangles = EngineTris;
		P.CoarsestTriangles = CoarsestTris;
		P.BoxPct = BoxPct;
		P.bCensusActive = bCensusActive;
		P.bHasCensusSample = bHasCensusSample;
		P.CensusAgeFrames = CensusAge;
		P.CensusWindowFrames = CensusWindow;
		P.CensusDrawnPct = CensusDrawnPct;
		P.bCensusExcludedZero = bCensusZero;
		P.bWasOffScreen = bWasOffScreen;
		P.bWasPreLocked = bWasPreLocked;

		const char* Why = AnomalyLodPreLockRule::EvaluatePromoteRefusal(P, S);
		if (!Why)
		{
			OutScore = AnomalyLodPreLockRule::ComputeRankScore(CensusDrawnPct, BoxPct);
		}
		return Why;
	}

	void TickNaturalSessionInternal(UWorld* World)
	{
		PruneStaleWorlds();
		if (!World)
		{
			return;
		}
		FWorldNaturalState* State = NaturalStates().Find(FObjectKey(World));
		if (!State)
		{
			return;
		}
		const AnomalyLodPreLockRule::EWorldTickAction Act = AnomalyLodPreLockRule::DecideWorldSessionTick(
			State->Session.bActive, State->Session.World.IsValid(), State->Session.World.Get() == World);
		if (Act == AnomalyLodPreLockRule::EWorldTickAction::PruneStaleSession)
		{
			RestoreAndClearNaturalSession(State->Session, DescribeWorldName(World), TEXT("world_stale"), true, &State->EarlyEnds);
			return;
		}
		if (Act != AnomalyLodPreLockRule::EWorldTickAction::TickOwnSession)
		{
			return;
		}
		FNaturalSession& NS = State->Session;
		FAnomalyViewInfo View;
		if (!AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid)
		{
			return;
		}
		const AnomalyLodPreLockRule::FSettings S = AnomalyLodTrigger::GetNaturalSettings();
		AnomalyLodTrigger::FMotion Motion;
		AnomalyLodTrigger::GetMotion(World, Motion);
		const float FrameSec = Motion.bValid ? Motion.FrameSeconds : (1.0f / 30.0f);

		const AnomalyLod::FLodViewScope Scope(World);
		MaintainPostPopHolds(World, NS, View, Scope, FrameSec, S);
		MaintainPreLockPool(World, NS, View, FrameSec, S);

		if (NS.Candidates.Num() == 0 || (GFrameCounter - NS.CandidateListFrame) >= CandidateRebuildIntervalFrames)
		{
			RebuildCandidateList(World, NS, S);
		}
		if ((GFrameCounter - NS.LastPreLockScanFrame) >= PreLockScanIntervalFrames || NS.PreLockPool.Num() < (S.MaxPreLocked / 2))
		{
			NS.LastPreLockScanFrame = GFrameCounter;
			ReplenishPreLockPool(World, NS, View, Scope, FrameSec, S, false);
		}
	}
}

void AnomalyLodTrigger::ResetPredictStats(UWorld* World)
{
	if (!World)
	{
		return;
	}
	const FObjectKey Key(World);
	PredictStatsByWorld().FindOrAdd(Key) = FPredictStats();
	if (FWorldNaturalState* State = NaturalStates().Find(Key))
	{
		State->EarlyEnds = 0;
	}
}

AnomalyLodTrigger::FPredictStats AnomalyLodTrigger::GetPredictStats(UWorld* World)
{
	if (!World)
	{
		return FPredictStats();
	}
	if (const FPredictStats* Stats = PredictStatsByWorld().Find(FObjectKey(World)))
	{
		return *Stats;
	}
	return FPredictStats();
}

int32 AnomalyLodTrigger::GetNaturalEarlyEnds(UWorld* World)
{
	if (!World)
	{
		return 0;
	}
	if (const FWorldNaturalState* State = NaturalStates().Find(FObjectKey(World)))
	{
		return State->EarlyEnds;
	}
	return 0;
}

void AnomalyLodTrigger::SetCaptureRenderRecord(UWorld* World, ECaptureRenderRecord State)
{
	if (!World)
	{
		return;
	}
	RenderRecords().FindOrAdd(FObjectKey(World)) = State;
}

AnomalyLodTrigger::ECaptureRenderRecord AnomalyLodTrigger::GetCaptureRenderRecord(UWorld* World)
{
	if (!World)
	{
		return ECaptureRenderRecord::Unknown;
	}
	if (const ECaptureRenderRecord* Found = RenderRecords().Find(FObjectKey(World)))
	{
		return *Found;
	}
	return ECaptureRenderRecord::Unknown;
}

AnomalyLodTriggerRule::FSettings AnomalyLodTrigger::GetSettings()
{
	AnomalyLodTriggerRule::FSettings S;
	S.CoverageMinPct = AnomalyDefaults::GetLodPoppingMinCoveragePct();
	S.EntryFrames = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::EntryFrames);
	S.HoldCapFrames = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::HoldCapFrames);
	S.bDownPop = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::DownPop) != 0;
	S.MinYawRateDegPerS = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::MinYawRate);
	return S;
}

AnomalyLodPreLockRule::FSettings AnomalyLodTrigger::GetNaturalSettings()
{
	AnomalyLodPreLockRule::FSettings S;
	S.bNaturalMode = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::NaturalMode) != 0;
	S.HoldFrames = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::HoldFrames);
	S.MinDistCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::MinDistCm);
	S.MaxDistCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::MaxDistCm);
	S.PreLockMinDistCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::PreLockMinDistCm);
	S.PreLockMaxDistCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::PreLockMaxDistCm);
	S.CooldownFrames = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::CooldownFrames);
	S.MinBoundsRadiusCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::MinRadiusCm);
	S.MinFinestTriangleRatio = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::TriangleRatio);
	S.MaxBoxPct = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::MaxBoxPct);
	S.MinCensusPct = AnomalyDefaults::GetLodMinCensusPct();
	S.CensusMaxAgeFrames = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::CensusMaxAgeFrames);
	S.CensusReachCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::CensusReachCm);
	S.LabelMinPx = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LabelMinPx);
	S.MinYawRateDegPerS = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::MinYawRate);
	S.bAllowVisibleDrop = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::AllowVisibleDrop) != 0;
	return S;
}

void AnomalyLodTrigger::BeginNaturalCaptureSession(UWorld* World, bool bEnableNaturalMode, bool bMaskAvailable)
{
	PruneStaleWorlds();
	if (!World)
	{
		return;
	}
	const FObjectKey Key(World);
	if (FWorldNaturalState* Existing = NaturalStates().Find(Key))
	{
		if (Existing->Session.bActive)
		{
			RestoreAndClearNaturalSession(Existing->Session, DescribeWorldName(World), TEXT("restarted_same_world"), false, &Existing->EarlyEnds);
		}
	}
	if (!bEnableNaturalMode)
	{
		return;
	}
	FWorldNaturalState& State = NaturalStates().FindOrAdd(Key);
	State.EarlyEnds = 0;
	FNaturalSession& NS = State.Session;
	NS = FNaturalSession();
	NS.bActive = true;
	NS.bMaskAvailable = bMaskAvailable;
	NS.World = World;
	NS.CandidateListFrame = 0;
	NS.LastPreLockScanFrame = GFrameCounter;
	const AnomalyLodPreLockRule::FSettings S = GetNaturalSettings();
	RebuildCandidateList(World, NS, S);
	FAnomalyViewInfo View;
	if (AnomalyViewport::GetActiveViewInfo(World, View) && View.bValid)
	{
		const AnomalyLod::FLodViewScope Scope(World);
		ReplenishPreLockPool(World, NS, View, Scope, 1.0f / 30.0f, S, true);
	}
	UE_LOG(LogAnomaly, Log,
		TEXT("lod_popping(natural): SESSION STARTED world='%s' candidates=%d preLocked=%d hold=%d dist=[%.0f..%.0f]cm preLockDist=%.0fcm labelMinPx=%d allowVisibleDrop=%d."),
		*DescribeWorldName(World), NS.Candidates.Num(), NS.PreLockPool.Num(), S.HoldFrames, S.MinDistCm, S.MaxDistCm, S.PreLockMinDistCm,
		S.LabelMinPx, S.bAllowVisibleDrop ? 1 : 0);
}

void AnomalyLodTrigger::EndNaturalCaptureSession(UWorld* World, const TCHAR* Reason, bool bEarly)
{
	PruneStaleWorlds();
	if (!World)
	{
		return;
	}
	FWorldNaturalState* State = NaturalStates().Find(FObjectKey(World));
	if (!State)
	{
		return;
	}
	const bool bMatches = State->Session.World.Get() == World;
	if (AnomalyLodPreLockRule::ShouldEndSessionOnTeardown(State->Session.bActive, State->Session.World.IsValid(), bMatches)
		|| State->Session.PreLockPool.Num() > 0 || State->Session.PostPopHolds.Num() > 0)
	{
		RestoreAndClearNaturalSession(State->Session, DescribeWorldName(World), Reason ? Reason : TEXT("run_stop"), bEarly, &State->EarlyEnds);
	}
}

void AnomalyLodTrigger::OnWorldTeardown(UWorld* World)
{
	if (!World)
	{
		PruneStaleWorlds();
		return;
	}
	const FObjectKey Key(World);
	if (FWorldNaturalState* State = NaturalStates().Find(Key))
	{
		if (State->Session.bActive || State->Session.PreLockPool.Num() > 0 || State->Session.PostPopHolds.Num() > 0)
		{
			RestoreAndClearNaturalSession(State->Session, DescribeWorldName(World), TEXT("world_teardown"), true, &State->EarlyEnds);
		}
		NaturalStates().Remove(Key);
	}
	ViewRings().Remove(Key);
	RenderRecords().Remove(Key);
	PredictStatsByWorld().Remove(Key);
	PruneStaleWorlds();
}

bool AnomalyLodTrigger::IsNaturalModeActive(UWorld* World)
{
	return FindActiveNaturalSession(World) != nullptr;
}

bool AnomalyLodTrigger::IsNaturalMaskAvailable(UWorld* World)
{
	const FNaturalSession* NS = FindActiveNaturalSession(World);
	return NS != nullptr && NS->bMaskAvailable;
}

bool AnomalyLodTrigger::IsMeshOwnedByPreLock(const UStaticMeshComponent* Component)
{
	if (!Component)
	{
		return false;
	}
	const FNaturalSession* NS = FindActiveNaturalSession(Component->GetWorld());
	if (!NS)
	{
		return false;
	}
	const FObjectKey Key(Component);
	for (const FPreLockEntry& E : NS->PreLockPool)
	{
		if (E.Key == Key)
		{
			return true;
		}
	}
	return false;
}

bool AnomalyLodTrigger::IsComponentRendererOnScreen(UWorld* World, const FAnomalyViewInfo& View,
	const UStaticMeshComponent* Mesh, float FovInsetDeg, bool& bOutBoundsCentreInView, float& OutHorizontalInsetDeg)
{
	bOutBoundsCentreInView = false;
	OutHorizontalInsetDeg = -180.0f;
	if (!World || !Mesh || !View.bValid)
	{
		return false;
	}
	bool bInFront = false;
	ComputeBoundsViewAngles(View, Mesh, bInFront, OutHorizontalInsetDeg);
	bOutBoundsCentreInView = bInFront && OutHorizontalInsetDeg >= 0.0f;
	if (!bInFront || OutHorizontalInsetDeg < FovInsetDeg)
	{
		return false;
	}
	if (!AnomalyViewport::IsComponentInFrustum(View, Mesh))
	{
		return false;
	}
	FMotion Motion;
	GetMotion(World, Motion);
	const float FrameSec = Motion.bValid ? Motion.FrameSeconds : (1.0f / 30.0f);
	return IsRecentlyRendered(World, Mesh, FrameSec);
}

AnomalyLodTrigger::FNaturalClaim AnomalyLodTrigger::ClaimNaturalCandidateForActor(UWorld* World, const AActor* Actor, bool bForceTrigger)
{
	FNaturalClaim Out;
	FNaturalSession* NSPtr = FindActiveNaturalSession(World);
	if (!NSPtr || !World || !Actor)
	{
		Out.Refusal = TEXT("natural_inactive");
		return Out;
	}
	FNaturalSession& NS = *NSPtr;
	FAnomalyViewInfo View;
	if (!AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid)
	{
		Out.Refusal = TEXT("no_view");
		return Out;
	}
	const AnomalyLodPreLockRule::FSettings S = GetNaturalSettings();
	const AnomalyLod::FLodViewScope Scope(World);
	FMotion Motion;
	GetMotion(World, Motion);
	const UAnomalyAutoInjectorSubsystem* Auto = World->GetSubsystem<UAnomalyAutoInjectorSubsystem>();

	int32 BestPoolIdx = -1;
	float BestScore = -1.0f;
	FString LastWhy;
	for (int32 i = 0; i < NS.PreLockPool.Num(); ++i)
	{
		const FPreLockEntry& E = NS.PreLockPool[i];
		UStaticMeshComponent* Mesh = E.Mesh.Get();
		if (!Mesh || Mesh->GetOwner() != Actor)
		{
			continue;
		}
		float Score = 0.0f;
		AnomalyLod::FEngineLodPrediction Pred;
		const char* Why = EvaluateEntryPromotion(World, NS, View, Scope, Motion, Auto, Mesh, E.Key,
			E.CoarsestLod, E.CoarsestTris, E.Triangles, E.bWasOffScreen, true, bForceTrigger, S, Score, Pred);
		if (!Why && Score > BestScore)
		{
			BestScore = Score;
			BestPoolIdx = i;
		}
		else if (Why)
		{
			LastWhy = UTF8_TO_TCHAR(Why);
		}
	}
	if (BestPoolIdx >= 0)
	{
		const FPreLockEntry Claimed = NS.PreLockPool[BestPoolIdx];
		NS.PreLockPool.RemoveAtSwap(BestPoolIdx);
		Out.bClaimed = true;
		Out.Mesh = Claimed.Mesh;
		Out.SavedForcedLod = Claimed.SavedForcedLod;
		Out.HeldLod = Claimed.CoarsestLod;
		Out.FinestLod = Claimed.FinestLod;
		Out.bWasPreLocked = true;
		Out.bWasOffScreen = Claimed.bWasOffScreen;
		Out.PreLockReason = Claimed.Reason;
		return Out;
	}

	if (S.bAllowVisibleDrop || bForceTrigger)
	{
		int32 BestCandIdx = -1;
		for (int32 i = 0; i < NS.Candidates.Num(); ++i)
		{
			const FCachedCandidate& C = NS.Candidates[i];
			UStaticMeshComponent* Mesh = C.Mesh.Get();
			if (!Mesh || Mesh->GetOwner() != Actor || Mesh->ForcedLodModel != 0 || IsKeyInPoolOrPostPop(NS, C.Key))
			{
				continue;
			}
			float Score = 0.0f;
			AnomalyLod::FEngineLodPrediction Pred;
			const char* Why = EvaluateEntryPromotion(World, NS, View, Scope, Motion, Auto, Mesh, C.Key,
				C.CoarsestLod, C.CoarsestTris, C.Triangles, false, false, bForceTrigger, S, Score, Pred);
			if (!Why && Score > BestScore)
			{
				BestScore = Score;
				BestCandIdx = i;
			}
			else if (Why)
			{
				LastWhy = UTF8_TO_TCHAR(Why);
			}
		}
		if (BestCandIdx >= 0)
		{
			const FCachedCandidate& C = NS.Candidates[BestCandIdx];
			Out.bClaimed = true;
			Out.Mesh = C.Mesh;
			Out.SavedForcedLod = C.Mesh.IsValid() ? C.Mesh->ForcedLodModel : 0;
			Out.HeldLod = C.CoarsestLod;
			Out.FinestLod = C.FinestLod;
			Out.bWasPreLocked = false;
			Out.bWasOffScreen = false;
			Out.PreLockReason = AnomalyLodPreLockRule::EPreLockReason::NotEligible;
			return Out;
		}
	}

	Out.Refusal = LastWhy.IsEmpty() ? FString(TEXT("not_prelocked")) : LastWhy;
	return Out;
}

void AnomalyLodTrigger::HandOffPostPopHold(UStaticMeshComponent* Mesh, int32 SavedForcedLod, int32 FinestLod)
{
	if (!Mesh)
	{
		return;
	}
	FNaturalSession* NS = FindActiveNaturalSession(Mesh->GetWorld());
	if (!NS)
	{
		Mesh->SetForcedLodModel(SavedForcedLod);
		return;
	}
	FPostPopEntry E;
	E.Mesh = Mesh;
	E.Key = FObjectKey(Mesh);
	E.SavedForcedLod = SavedForcedLod;
	E.FinestLod = FinestLod;
	NS->PostPopHolds.Add(E);
}

void AnomalyLodTrigger::NoteCooldown(const UStaticMeshComponent* Mesh)
{
	if (!Mesh)
	{
		return;
	}
	if (FNaturalSession* NS = FindActiveNaturalSession(Mesh->GetWorld()))
	{
		NS->CooldownFrameByMesh.Add(FObjectKey(Mesh), GFrameCounter);
	}
}

void AnomalyLodTrigger::BlacklistHidden(const UStaticMeshComponent* Mesh)
{
	if (!Mesh)
	{
		return;
	}
	if (FNaturalSession* NS = FindActiveNaturalSession(Mesh->GetWorld()))
	{
		NS->HiddenBlacklist.Add(FObjectKey(Mesh));
	}
}

void AnomalyLodTrigger::NoteHeldFramePixels(UWorld* World, uint64 FireStartFrame, int32 MeasuredPx, bool bBoundsCentreInView)
{
	FNaturalSession* NS = FindActiveNaturalSession(World);
	if (!NS || FireStartFrame == 0)
	{
		return;
	}
	TArray<FHeldPixelSample>& Queue = NS->HeldPixelsByFire.FindOrAdd(FireStartFrame);
	if (Queue.Num() < 256)
	{
		Queue.Add({ MeasuredPx, bBoundsCentreInView });
	}
}

void AnomalyLodTrigger::ConsumeHeldFramePixels(UWorld* World, uint64 FireStartFrame, TArray<FHeldPixelSample>& OutSamples)
{
	OutSamples.Reset();
	FNaturalSession* NS = FindActiveNaturalSession(World);
	if (!NS || FireStartFrame == 0)
	{
		return;
	}
	if (TArray<FHeldPixelSample>* Found = NS->HeldPixelsByFire.Find(FireStartFrame))
	{
		OutSamples = MoveTemp(*Found);
		NS->HeldPixelsByFire.Remove(FireStartFrame);
	}
}

void AnomalyLodTrigger::RecordViewSample(UWorld* World)
{
	if (!World || World->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}
	const FObjectKey Key(World);
	FViewRing& R = ViewRings().FindOrAdd(Key);
	if (R.World.Get() != World)
	{
		R = FViewRing();
		R.World = World;
	}
	FAnomalyViewInfo View;
	if (!AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid)
	{
		return;
	}
	if (R.Count == 0 || R.Samples[(R.Head + RingSize - 1) % RingSize].Frame != GFrameCounter)
	{
		FViewSample& S = R.Samples[R.Head];
		S.Location = View.Origin;
		S.Yaw = View.Rotation.Yaw;
		S.Time = World->GetTimeSeconds();
		S.Frame = GFrameCounter;
		R.Head = (R.Head + 1) % RingSize;
		R.Count = FMath::Min(R.Count + 1, RingSize);
	}
	TickNaturalSessionInternal(World);
}

bool AnomalyLodTrigger::GetMotion(UWorld* World, FMotion& Out)
{
	Out = FMotion();
	if (!World)
	{
		return false;
	}
	const FViewRing* RPtr = ViewRings().Find(FObjectKey(World));
	FAnomalyViewInfo View;
	if (!RPtr || RPtr->World.Get() != World || RPtr->Count < 2 || !AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid)
	{
		return false;
	}
	const FViewRing& R = *RPtr;
	const int32 Back = FMath::Min(MotionFramesBack, R.Count - 1);
	const FViewSample& Old = R.Samples[(R.Head + RingSize - 1 - Back) % RingSize];
	const FViewSample& Last = R.Samples[(R.Head + RingSize - 1) % RingSize];
	const double Now = World->GetTimeSeconds();
	const double Seconds = Now - Old.Time;
	const int32 Frames = (int32)FMath::Max<uint64>(1, GFrameCounter - Old.Frame);
	if (Seconds <= 0.0)
	{
		return false;
	}
	Out.CameraNow = View.Origin;
	Out.CameraOld = Old.Location;
	Out.YawNow = View.Rotation.Yaw;
	Out.YawRateDegPerS = (float)(FRotator::NormalizeAxis(View.Rotation.Yaw - Old.Yaw) / Seconds);
	Out.MoveSpeedCmPerS = (float)(FVector::Dist(View.Origin, Old.Location) / Seconds);
	Out.Seconds = (float)Seconds;
	Out.FramesBack = Frames;
	Out.FrameSeconds = (float)(Seconds / (double)Frames);
	Out.bValid = Last.Frame != 0;
	return Out.bValid;
}

const TCHAR* AnomalyLodTrigger::GetStaticRefusal(const UMeshComponent* Component)
{
	if (!Component)
	{
		return TEXT("no_component");
	}
	if (Component->IsA<USkinnedMeshComponent>())
	{
		return TEXT("skeletal_not_supported");
	}
	const UStaticMeshComponent* Static = Cast<UStaticMeshComponent>(Component);
	if (!Static)
	{
		return TEXT("not_static_mesh");
	}
	if (Static->IsA<UInstancedStaticMeshComponent>())
	{
		return TEXT("instanced_not_supported");
	}
	if (AnomalyLod::GetWorstLod(Static) < 2)
	{
		return TEXT("single_lod");
	}
	if (AnomalyViewport::ComponentDrawsNanite(Static))
	{
		return TEXT("nanite_no_discrete_lods");
	}
	if (Static->ForcedLodModel != 0 && !IsMeshOwnedByPreLock(Static))
	{
		return TEXT("forced_lod_present");
	}
	if (!Static->IsRegistered() || !Static->IsVisible())
	{
		return TEXT("not_rendering");
	}
	if (AnomalyLod::IsForceLodCvarActive())
	{
		return TEXT("force_lod_cvar_active");
	}
	return nullptr;
}

float AnomalyLodTrigger::GetComponentCoveragePct(UWorld* World, const UStaticMeshComponent* Component, bool* bOutOnScreen)
{
	if (bOutOnScreen)
	{
		*bOutOnScreen = false;
	}
	FAnomalyViewInfo View;
	if (!World || !Component || !AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid)
	{
		return 0.0f;
	}
	if (bOutOnScreen)
	{
		*bOutOnScreen = AnomalyViewport::IsComponentVisible(View, World, Component);
	}
	FVector2D Min(FVector2D::ZeroVector);
	FVector2D Max(FVector2D::ZeroVector);
	if (!AnomalyViewport::ProjectBoxToScreenRect(View, Component->Bounds.GetBox(), Min, Max))
	{
		return 0.0f;
	}
	return CoveragePctFromRect(Min, Max);
}

float AnomalyLodTrigger::GetDistanceToBoundsCm(const FVector& Camera, const UStaticMeshComponent* Component)
{
	if (!Component)
	{
		return -1.0f;
	}
	return FMath::Max(0.0f, (float)(FVector::Dist(Camera, Component->Bounds.Origin) - Component->Bounds.SphereRadius));
}

bool AnomalyLodTrigger::IsShadowPossiblyInView(UWorld* World, const UStaticMeshComponent* Component)
{
	if (!World || !Component || !Component->CastShadow)
	{
		return false;
	}
	const UDirectionalLightComponent* Sun = nullptr;
	for (TObjectIterator<UDirectionalLightComponent> It; It; ++It)
	{
		const UDirectionalLightComponent* L = *It;
		if (L && L->GetWorld() == World && L->IsRegistered() && L->IsVisible() && L->CastShadows && L->bAffectsWorld)
		{
			Sun = L;
			break;
		}
	}
	if (!Sun)
	{
		return false;
	}
	FAnomalyViewInfo View;
	if (!AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid)
	{
		return true;
	}
	const FVector Dir = Sun->GetDirection().GetSafeNormal();
	const float Length = FMath::Clamp(Sun->DynamicShadowDistanceMovableLight, 1000.0f, 20000.0f);
	const FBox Box = Component->Bounds.GetBox();
	const FBox Swept = Box + Box.ShiftBy(Dir * Length);
	FVector2D Min(FVector2D::ZeroVector);
	FVector2D Max(FVector2D::ZeroVector);
	return AnomalyViewport::ProjectBoxToScreenRect(View, Swept, Min, Max);
}

AnomalyLodTrigger::FArmEvaluation AnomalyLodTrigger::EvaluateArm(UWorld* World, const AnomalyLod::FLodViewScope& Scope,
	UStaticMeshComponent* Component, AnomalyLodTriggerRule::EMode Requested, const AnomalyLodTriggerRule::FSettings& Settings)
{
	using namespace AnomalyLodTriggerRule;
	FArmEvaluation E;
	if (const TCHAR* Static = GetStaticRefusal(Component))
	{
		E.Refusal = Static;
		return E;
	}
	E.Prediction = AnomalyLod::PredictEngineLod(Scope.GetView(), Component);
	if (!E.Prediction.bValid)
	{
		E.Refusal = E.Prediction.Refusal;
		return E;
	}
	float Sizes[AnomalyLod::MaxLodEntries];
	int32 Triangles[AnomalyLod::MaxLodEntries];
	const int32 NumLods = AnomalyLod::GetLodScreenSizes(Component, Sizes, Triangles);
	FAnomalyViewInfo View;
	if (!AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid)
	{
		E.Refusal = TEXT("no_view");
		return E;
	}
	FMotion Motion;
	AnomalyLodTrigger::GetMotion(World, Motion);
	bool bOnScreen = false;
	const float CoveragePct = GetComponentCoveragePct(World, Component, &bOnScreen);
	const FVector Target = Component->Bounds.Origin;
	const float Radius = (float)Component->Bounds.SphereRadius;

	auto TryDistance = [&]() -> FString
	{
		if (!bOnScreen)
		{
			return TEXT("not_in_view");
		}
		FDistanceArmInput D;
		D.EngineLod = E.Prediction.EngineLod;
		D.TemporalLod0 = E.Prediction.TemporalLod0;
		D.TemporalLod1 = E.Prediction.TemporalLod1;
		D.BoundsScreenSize = E.Prediction.BoundsScreenSize;
		D.ReleaseScreenSize = ReleaseScreenSize(Sizes, AnomalyLod::MaxLodEntries, Triangles, NumLods, E.Prediction.EngineLod,
			E.Prediction.Scale, Settings);
		D.CoveragePct = CoveragePct;
		D.DistanceCm = FMath::Max(1.0f, (float)FVector::Dist(View.Origin, Target));
		if (Motion.bValid)
		{
			const float DistNow = FMath::Max(1.0f, (float)FVector::Dist(Motion.CameraNow, Target));
			const float DistOld = FMath::Max(1.0f, (float)FVector::Dist(Motion.CameraOld, Target));
			D.ClosingSpeedCmPerS = (DistOld - DistNow) / FMath::Max(0.001f, Motion.Seconds);
			D.FrameSeconds = Motion.FrameSeconds;
			const FVector Travel = Motion.CameraNow - Motion.CameraOld;
			const FVector ToTarget = Target - Motion.CameraNow;
			if (!Travel.IsNearlyZero() && !ToTarget.IsNearlyZero())
			{
				D.ApproachAngleDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(
					(float)FVector::DotProduct(Travel.GetSafeNormal(), ToTarget.GetSafeNormal()), -1.0f, 1.0f)));
			}
		}
		E.ClosingSpeedCmPerS = D.ClosingSpeedCmPerS;
		int32 Ahead = -1;
		float LookAhead = -1.0f;
		const char* Why = DistanceArmRefusal(D, Settings, Ahead, &LookAhead);
		E.LookAheadScreenSize = LookAhead;
		E.FramesAhead = Ahead;
		if (Why)
		{
			return FString(UTF8_TO_TCHAR(Why));
		}
		E.HeldLod = E.Prediction.EngineLod;
		E.ReleaseScreenSize = D.ReleaseScreenSize;
		E.FramesAhead = Ahead;
		return FString();
	};

	auto TryViewEntry = [&]() -> FString
	{
		const FVector ToTarget = Target - View.Origin;
		const float Dist = FMath::Max(1.0f, (float)ToTarget.Size());
		const float Delta = FRotator::NormalizeAxis(ToTarget.Rotation().Yaw - View.Rotation.Yaw);
		const float AngularRadius = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(Radius / Dist, 0.0f, 1.0f)));
		FViewEntryArmInput V;
		V.AngleOutsideFrustumDeg = FMath::Abs(Delta) - View.HorizontalFOVDeg * 0.5f - AngularRadius;
		if (bOnScreen && V.AngleOutsideFrustumDeg > 0.0f)
		{
			V.AngleOutsideFrustumDeg = 0.0f;
		}
		V.YawRateDegPerS = Motion.bValid ? FMath::Abs(Motion.YawRateDegPerS) : 0.0f;
		V.bYawTowardTarget = Motion.bValid && Motion.YawRateDegPerS != 0.0f && (Delta > 0.0f) == (Motion.YawRateDegPerS > 0.0f);
		V.FrameSeconds = Motion.bValid ? Motion.FrameSeconds : 0.0f;
		E.AngleOutsideFrustumDeg = V.AngleOutsideFrustumDeg;
		int32 Held = -1;
		for (int32 Lod = NumLods - 1; Lod > E.Prediction.EngineLod; --Lod)
		{
			if (ContrastPasses(Triangles, NumLods, Lod, E.Prediction.EngineLod, Settings.TriangleRatio))
			{
				Held = Lod;
				break;
			}
		}
		V.bContrastAtHeld = Held >= 0;
		FAnomalyViewInfo Facing = View;
		Facing.Rotation = ToTarget.Rotation();
		FVector2D Min(FVector2D::ZeroVector);
		FVector2D Max(FVector2D::ZeroVector);
		V.CoverageAsIfInViewPct = AnomalyViewport::ProjectBoxToScreenRect(Facing, Component->Bounds.GetBox(), Min, Max)
			? CoveragePctFromRect(Min, Max) : 0.0f;
		V.bShadowInView = V.AngleOutsideFrustumDeg > 0.0f && IsShadowPossiblyInView(World, Component);
		int32 Ahead = -1;
		const char* Why = ViewEntryArmRefusal(V, Settings, Ahead);
		if (Why)
		{
			return FString(UTF8_TO_TCHAR(Why));
		}
		E.HeldLod = Held;
		E.FramesAhead = Ahead;
		return FString();
	};

	FString Why;
	if (Requested == EMode::DistanceThreshold || Requested == EMode::Auto)
	{
		Why = TryDistance();
		if (Why.IsEmpty())
		{
			E.Mode = EMode::DistanceThreshold;
			E.bArmable = true;
			return E;
		}
		if (Requested == EMode::DistanceThreshold)
		{
			E.Refusal = Why;
			return E;
		}
	}
	const FString ViewWhy = TryViewEntry();
	if (ViewWhy.IsEmpty())
	{
		E.Mode = EMode::ViewEntry;
		E.bArmable = true;
		return E;
	}
	E.Refusal = (Requested == EMode::Auto && bOnScreen) ? Why : ViewWhy;
	return E;
}

TArray<TWeakObjectPtr<AActor>> AnomalyLodTrigger::CollectArmableActors(UWorld* World, TMap<FString, int32>& OutRefusals)
{
	FPredictTimer Timer(World);
	TArray<TWeakObjectPtr<AActor>> Out;
	if (GetCaptureRenderRecord(World) == ECaptureRenderRecord::Unavailable)
	{
		OutRefusals.FindOrAdd(TEXT("render_record_unavailable")) += 1;
		return Out;
	}
	const AnomalyLod::FLodViewScope Scope(World);
	FAnomalyViewInfo View;
	if (!World || !Scope.IsValid() || !AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid)
	{
		OutRefusals.FindOrAdd(TEXT("no_view")) += 1;
		return Out;
	}

	if (FNaturalSession* NSPtr = FindActiveNaturalSession(World))
	{
		FNaturalSession& NS = *NSPtr;
		const AnomalyLodPreLockRule::FSettings NatS = GetNaturalSettings();
		FMotion Motion;
		GetMotion(World, Motion);
		const UAnomalyAutoInjectorSubsystem* Auto = World->GetSubsystem<UAnomalyAutoInjectorSubsystem>();

		struct FScoredActor
		{
			AActor* Actor = nullptr;
			float Score = 0.0f;
			float DistCm = 0.0f;
		};
		TMap<AActor*, FScoredActor> BestByActor;

		auto ScanPool = [&]()
		{
			for (const FPreLockEntry& E : NS.PreLockPool)
			{
				UStaticMeshComponent* Mesh = E.Mesh.Get();
				if (!Mesh)
				{
					continue;
				}
				++Timer.Candidates;
				float Score = 0.0f;
				AnomalyLod::FEngineLodPrediction Pred;
				const char* Why = EvaluateEntryPromotion(World, NS, View, Scope, Motion, Auto, Mesh, E.Key,
					E.CoarsestLod, E.CoarsestTris, E.Triangles, E.bWasOffScreen, true, false, NatS, Score, Pred);
				if (Why)
				{
					OutRefusals.FindOrAdd(UTF8_TO_TCHAR(Why)) += 1;
					continue;
				}
				AActor* Owner = Mesh->GetOwner();
				const float DistCm = GetDistanceToBoundsCm(View.Origin, Mesh);
				FScoredActor* Prev = BestByActor.Find(Owner);
				if (!Prev || Score > Prev->Score || (Score == Prev->Score && DistCm < Prev->DistCm))
				{
					BestByActor.Add(Owner, { Owner, Score, DistCm });
				}
			}
		};

		ScanPool();

		if (BestByActor.Num() == 0 && NatS.bAllowVisibleDrop)
		{
			for (const FCachedCandidate& C : NS.Candidates)
			{
				UStaticMeshComponent* Mesh = C.Mesh.Get();
				if (!Mesh || Mesh->ForcedLodModel != 0 || IsKeyInPoolOrPostPop(NS, C.Key))
				{
					continue;
				}
				++Timer.Candidates;
				float Score = 0.0f;
				AnomalyLod::FEngineLodPrediction Pred;
				const char* Why = EvaluateEntryPromotion(World, NS, View, Scope, Motion, Auto, Mesh, C.Key,
					C.CoarsestLod, C.CoarsestTris, C.Triangles, false, false, false, NatS, Score, Pred);
				if (Why)
				{
					OutRefusals.FindOrAdd(UTF8_TO_TCHAR(Why)) += 1;
					continue;
				}
				AActor* Owner = Mesh->GetOwner();
				const float DistCm = GetDistanceToBoundsCm(View.Origin, Mesh);
				FScoredActor* Prev = BestByActor.Find(Owner);
				if (!Prev || Score > Prev->Score || (Score == Prev->Score && DistCm < Prev->DistCm))
				{
					BestByActor.Add(Owner, { Owner, Score, DistCm });
				}
			}
		}

		TArray<FScoredActor> Ranked;
		BestByActor.GenerateValueArray(Ranked);
		Ranked.Sort([](const FScoredActor& A, const FScoredActor& B)
		{
			if (A.Score != B.Score)
			{
				return A.Score > B.Score;
			}
			if (A.DistCm != B.DistCm)
			{
				return A.DistCm < B.DistCm;
			}
			return A.Actor->GetName() < B.Actor->GetName();
		});
		const int32 Limit = FMath::Min(Ranked.Num(), 6);
		for (int32 i = 0; i < Limit; ++i)
		{
			Out.Add(Ranked[i].Actor);
		}
		return Out;
	}

	const AnomalyLodTriggerRule::FSettings Settings = GetSettings();
	TSet<const AActor*> Seen;
	TArray<AActor*> Actors;
	for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
	{
		UStaticMeshComponent* C = *It;
		if (!C || C->IsTemplate() || C->GetWorld() != World || !C->IsRegistered())
		{
			continue;
		}
		AActor* Owner = C->GetOwner();
		if (!Owner || Seen.Contains(Owner) || !AnomalyViewport::IsRenderableComponent(C) || AnomalyLod::GetWorstLod(C) < 2)
		{
			continue;
		}
		if (AnomalyLod::GetForcedLodRefusal(C) != AnomalyLodPolicy::EForcedLodRefusal::None)
		{
			continue;
		}
		if (!AnomalyDefaults::GetAllowTranslucentOnlyTargets() && AnomalyViewport::IsTranslucentOnlyComponent(C, true))
		{
			OutRefusals.FindOrAdd(TEXT("translucent_only")) += 1;
			continue;
		}
		if (GetDistanceToBoundsCm(View.Origin, C) > CandidateMaxDistanceCm)
		{
			continue;
		}
		++Timer.Candidates;
		const FArmEvaluation E = EvaluateArm(World, Scope, C, AnomalyLodTriggerRule::EMode::Auto, Settings);
		if (E.bArmable)
		{
			Seen.Add(Owner);
			Actors.Add(Owner);
		}
		else
		{
			OutRefusals.FindOrAdd(E.Refusal.IsEmpty() ? FString(TEXT("refused")) : E.Refusal) += 1;
		}
	}
	Actors.Sort([](const AActor& A, const AActor& B)
	{
		const FString NameA = A.GetName();
		const FString NameB = B.GetName();
		return NameA != NameB ? NameA < NameB : A.GetPathName() < B.GetPathName();
	});
	for (AActor* A : Actors)
	{
		Out.Add(A);
	}
	return Out;
}
