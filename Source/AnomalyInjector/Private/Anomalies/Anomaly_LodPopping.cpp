#include "Anomalies/Anomaly_LodPopping.h"
#include "Compat/AnomalyEngineVersion.h"
#include "AnomalyLod.h"
#include "AnomalyViewport.h"
#include "AnomalyDefaults.h"
#include "AnomalyInjectorSubsystem.h"
#include "AnomalyAutoInjectorSubsystem.h"
#include "AnomalyHiddenClass.h"
#include "AnomalyTerrain.h"
#include "AnomalyInjectorLog.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/MeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "UObject/ObjectKey.h"
#include "UObject/UObjectIterator.h"
#include "CoreGlobals.h"

#if ANOMALY_ENGINE_425
#include "AnomalyLodNatural425.h"

namespace
{
	struct FViewSample425
	{
		FVector Location = FVector::ZeroVector;
		float Yaw = 0.0f;
		double Time = 0.0;
		uint64 Frame = 0;
	};

	static constexpr int32 RingSize425 = 16;
	static constexpr int32 MotionFramesBack425 = 4;
	static constexpr uint64 CandidateRebuildIntervalFrames425 = 600;
	static constexpr uint64 PreLockScanIntervalFrames425 = 10;

	struct FMotion425
	{
		bool bValid = false;
		float MoveSpeedCmPerS = 0.0f;
		float YawRateDegPerS = 0.0f;
		float FrameSeconds = 1.0f / 30.0f;
	};

	struct FViewRing425
	{
		TWeakObjectPtr<UWorld> World;
		FViewSample425 Samples[RingSize425];
		int32 Count = 0;
		int32 Head = 0;
	};

	struct FCachedCandidate425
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

	struct FPreLockEntry425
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

	struct FPostPopEntry425
	{
		TWeakObjectPtr<UStaticMeshComponent> Mesh;
		FObjectKey Key;
		int32 SavedForcedLod = 0;
		int32 FinestLod = 0;
	};

	struct FHeldPixelSample425
	{
		int32 MeasuredPx = 0;
		bool bBoundsCentreInView = false;
	};

	struct FNaturalSession425
	{
		bool bActive = false;
		bool bMaskAvailable = true;
		TWeakObjectPtr<UWorld> World;
		uint64 CandidateListFrame = 0;
		uint64 LastPreLockScanFrame = 0;
		TArray<FCachedCandidate425> Candidates;
		TArray<FPreLockEntry425> PreLockPool;
		TArray<FPostPopEntry425> PostPopHolds;
		TMap<FObjectKey, uint64> CooldownFrameByMesh;
		TSet<FObjectKey> HiddenBlacklist;
		TMap<uint64, TArray<FHeldPixelSample425>> HeldPixelsByFire;
	};

	struct FNaturalClaim425
	{
		bool bClaimed = false;
		TWeakObjectPtr<UStaticMeshComponent> Mesh;
		int32 SavedForcedLod = 0;
		int32 HeldLod = 0;
		int32 FinestLod = 0;
		bool bWasPreLocked = false;
		bool bWasOffScreen = false;
		AnomalyLodPreLockRule::EPreLockReason PreLockReason = AnomalyLodPreLockRule::EPreLockReason::NotEligible;
		FString Refusal;
	};

	FViewRing425& Ring425()
	{
		static FViewRing425 Instance;
		return Instance;
	}

	FNaturalSession425& Natural425()
	{
		static FNaturalSession425 Instance;
		return Instance;
	}

	AnomalyLodPreLockRule::FSettings GetNaturalSettings425()
	{
		AnomalyLodPreLockRule::FSettings S;
		S.bNaturalMode = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodNaturalMode) != 0;
		S.HoldFrames = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodHoldFrames);
		S.MinDistCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodMinDistCm);
		S.MaxDistCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodMaxDistCm);
		S.PreLockMinDistCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodPreLockDistCm);
		S.PreLockMaxDistCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodPreLockMaxDistCm);
		S.CooldownFrames = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodCooldownFrames);
		S.MinBoundsRadiusCm = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodMinRadiusCm);
		S.MinFinestTriangleRatio = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodTriangleRatio);
		S.MaxBoxPct = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodMaxBoxPct);
		S.LabelMinPx = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodLabelMinPx);
		S.bAllowVisibleDrop = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodAllowVisibleDrop) != 0;
		return S;
	}

	float CoveragePctFromRect425(const FVector2D& Min, const FVector2D& Max)
	{
		const double W = FMath::Clamp((double)Max.X, 0.0, 1.0) - FMath::Clamp((double)Min.X, 0.0, 1.0);
		const double H = FMath::Clamp((double)Max.Y, 0.0, 1.0) - FMath::Clamp((double)Min.Y, 0.0, 1.0);
		return (float)(FMath::Max(0.0, W) * FMath::Max(0.0, H) * 100.0);
	}

	float ProjectComponentBoxPct425(const FAnomalyViewInfo& View, const UStaticMeshComponent* Component)
	{
		if (!Component) { return 0.0f; }
		FVector2D Min(FVector2D::ZeroVector);
		FVector2D Max(FVector2D::ZeroVector);
		if (!AnomalyViewport::ProjectBoxToScreenRect(View, Component->Bounds.GetBox(), Min, Max)) { return 0.0f; }
		return CoveragePctFromRect425(Min, Max);
	}

	float GetDistanceToBoundsCm425(const FVector& Camera, const UStaticMeshComponent* Component)
	{
		if (!Component) { return -1.0f; }
		return FMath::Max(0.0f, (float)(FVector::Dist(Camera, Component->Bounds.Origin) - Component->Bounds.SphereRadius));
	}

	bool IsRecentlyRendered425(UWorld* World, const UStaticMeshComponent* Mesh, float FrameSeconds)
	{
		if (!World || !Mesh) { return false; }
		const float LastRender = Mesh->GetLastRenderTimeOnScreen();
		if (LastRender <= 0.0f) { return false; }
		const float Now = (float)World->GetTimeSeconds();
		const float Threshold = FMath::Max(0.15f, 2.5f * FMath::Max(0.008f, FrameSeconds));
		return (Now - LastRender) <= Threshold;
	}

	void ComputeBoundsViewAngles425(const FAnomalyViewInfo& View, const UStaticMeshComponent* Mesh,
		bool& bOutInFront, float& OutHorizontalInsetDeg)
	{
		bOutInFront = false;
		OutHorizontalInsetDeg = -180.0f;
		if (!Mesh || !View.bValid) { return; }
		const FVector ToCentre = Mesh->Bounds.Origin - View.Origin;
		if (ToCentre.IsNearlyZero()) { return; }
		const FVector Forward = View.Rotation.Vector();
		bOutInFront = FVector::DotProduct(Forward, ToCentre) > 0.0f;
		if (!bOutInFront) { return; }
		const float DeltaYaw = FMath::Abs(FRotator::NormalizeAxis(ToCentre.Rotation().Yaw - View.Rotation.Yaw));
		const float HalfFov = FMath::Max(1.0f, View.HorizontalFOVDeg * 0.5f);
		OutHorizontalInsetDeg = HalfFov - DeltaYaw;
	}

	bool GetMotion425(UWorld* World, FMotion425& Out)
	{
		Out = FMotion425();
		const FViewRing425& R = Ring425();
		FAnomalyViewInfo View;
		if (!World || R.World.Get() != World || R.Count < 2 || !AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid)
		{
			return false;
		}
		const int32 Back = FMath::Min(MotionFramesBack425, R.Count - 1);
		const FViewSample425& Old = R.Samples[(R.Head + RingSize425 - 1 - Back) % RingSize425];
		const FViewSample425& Last = R.Samples[(R.Head + RingSize425 - 1) % RingSize425];
		const double Now = World->GetTimeSeconds();
		const double Seconds = Now - Old.Time;
		const int32 Frames = (int32)FMath::Max<uint64>(1, GFrameCounter - Old.Frame);
		if (Seconds <= 0.0) { return false; }
		Out.YawRateDegPerS = (float)(FRotator::NormalizeAxis(View.Rotation.Yaw - Old.Yaw) / Seconds);
		Out.MoveSpeedCmPerS = (float)(FVector::Dist(View.Origin, Old.Location) / Seconds);
		Out.FrameSeconds = (float)(Seconds / (double)Frames);
		Out.bValid = Last.Frame != 0;
		return Out.bValid;
	}

	bool IsComponentRendererOnScreen425(UWorld* World, const FAnomalyViewInfo& View,
		const UStaticMeshComponent* Mesh, float FovInsetDeg, bool& bOutBoundsCentreInView, float& OutHorizontalInsetDeg)
	{
		bOutBoundsCentreInView = false;
		OutHorizontalInsetDeg = -180.0f;
		if (!World || !Mesh || !View.bValid) { return false; }
		bool bInFront = false;
		ComputeBoundsViewAngles425(View, Mesh, bInFront, OutHorizontalInsetDeg);
		bOutBoundsCentreInView = bInFront && OutHorizontalInsetDeg >= 0.0f;
		if (!bInFront || OutHorizontalInsetDeg < FovInsetDeg) { return false; }
		if (!AnomalyViewport::IsComponentInFrustum(View, Mesh)) { return false; }
		FMotion425 Motion;
		GetMotion425(World, Motion);
		const float FrameSec = Motion.bValid ? Motion.FrameSeconds : (1.0f / 30.0f);
		return IsRecentlyRendered425(World, Mesh, FrameSec);
	}

	bool IsActorTargetedByOtherLiveFire425(UWorld* World, const AActor* Actor)
	{
		if (!World || !Actor) { return false; }
		const UAnomalyAutoInjectorSubsystem* Auto = World->GetSubsystem<UAnomalyAutoInjectorSubsystem>();
		if (!Auto) { return false; }
		for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
		{
			if (F.TargetActor.Get() == Actor) { return true; }
		}
		return false;
	}

	bool IsKeyInPoolOrPostPop425(const FNaturalSession425& NS, const FObjectKey& Key)
	{
		for (const FPreLockEntry425& E : NS.PreLockPool) { if (E.Key == Key) { return true; } }
		for (const FPostPopEntry425& E : NS.PostPopHolds) { if (E.Key == Key) { return true; } }
		return false;
	}

	int32 FramesSinceMeshCooldown425(const FNaturalSession425& NS, const FObjectKey& Key)
	{
		const uint64* At = NS.CooldownFrameByMesh.Find(Key);
		if (!At) { return 1000000; }
		return GFrameCounter >= *At ? (int32)FMath::Min<uint64>(1000000ull, GFrameCounter - *At) : 0;
	}

	bool IsOwnerHidden425(const AActor* Owner)
	{
		return !Owner || Owner->IsHidden() || AnomalyHiddenClass::IsLogicallyHidden(Owner);
	}

	void RebuildCandidateList425(UWorld* World, FNaturalSession425& NS, const AnomalyLod::FLodViewScope425& Scope,
		const AnomalyLodPreLockRule::FSettings& S)
	{
		NS.Candidates.Reset();
		NS.CandidateListFrame = GFrameCounter;
		if (!World) { return; }

		TMap<const AActor*, float> ActorMaxRadius;
		for (TObjectIterator<UPrimitiveComponent> It; It; ++It)
		{
			const UPrimitiveComponent* P = *It;
			if (!P || P->IsTemplate() || P->GetWorld() != World || !P->IsRegistered()) { continue; }
			const AActor* Owner = P->GetOwner();
			if (!Owner || !AnomalyViewport::IsRenderableComponent(P)) { continue; }
			float& MaxR = ActorMaxRadius.FindOrAdd(Owner);
			MaxR = FMath::Max(MaxR, P->Bounds.SphereRadius);
		}

		for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
		{
			UStaticMeshComponent* C = *It;
			if (!C || C->IsTemplate() || C->GetWorld() != World || !C->IsRegistered() || !C->IsVisible()) { continue; }
			if (C->IsA<UInstancedStaticMeshComponent>()) { continue; }
			AActor* Owner = C->GetOwner();
			if (!Owner || IsOwnerHidden425(Owner) || !AnomalyViewport::IsRenderableComponent(C)) { continue; }
			if (AnomalyViewport::IsTranslucentOnlyComponent(C, false)) { continue; }
			if (C->ForcedLodModel != 0 && !AnomalyLodNatural425::IsMeshOwnedByPreLock(C)) { continue; }

			int32 Tris[AnomalyLod::MaxLodEntries];
			const int32 NumLods = AnomalyLod::GetLodTriangles425(C, Tris);
			if (NumLods < 2) { continue; }

			int32 FinestLod = 0;
			if (Scope.IsValid())
			{
				const AnomalyLod::FEngineLodPrediction425 Pred = AnomalyLod::PredictNaturalEngineLod425(Scope, C);
				if (Pred.bValid) { FinestLod = Pred.MinLod; }
			}
			const int32 CoarsestLod = NumLods - 1;

			AnomalyLodPreLockRule::FCandidateGeomInput G;
			G.NumLods = NumLods;
			G.MinLod = FinestLod;
			G.CoarsestLod = CoarsestLod;
			G.FinestTriangles = (FinestLod >= 0 && FinestLod < AnomalyLod::MaxLodEntries) ? Tris[FinestLod] : 0;
			G.CoarsestTriangles = (CoarsestLod >= 0 && CoarsestLod < AnomalyLod::MaxLodEntries) ? Tris[CoarsestLod] : 0;
			G.BoundsRadiusCm = C->Bounds.SphereRadius;
			G.ActorMaxRadiusCm = ActorMaxRadius.FindRef(Owner);
			G.BoxExtentX = C->Bounds.BoxExtent.X;
			G.BoxExtentY = C->Bounds.BoxExtent.Y;
			G.BoxExtentZ = C->Bounds.BoxExtent.Z;
			G.bTerrain = AnomalyTerrain::Classify(Owner).bTerrain;
			if (AnomalyLodPreLockRule::CandidateGeometryRefusal(G, S) != nullptr) { continue; }

			FCachedCandidate425 Cand;
			Cand.Mesh = C;
			Cand.Key = FObjectKey(C);
			Cand.NumLods = NumLods;
			Cand.FinestLod = FinestLod;
			Cand.CoarsestLod = CoarsestLod;
			Cand.FinestTris = G.FinestTriangles;
			Cand.CoarsestTris = G.CoarsestTriangles;
			for (int32 i = 0; i < AnomalyLod::MaxLodEntries; ++i) { Cand.Triangles[i] = Tris[i]; }
			NS.Candidates.Add(MoveTemp(Cand));
		}
		UE_LOG(LogAnomaly, Log,
			TEXT("lod_popping(natural425): candidate list rebuilt - %d eligible static mesh(es) (minRadius=%.0fcm triRatio=%d)."),
			NS.Candidates.Num(), S.MinBoundsRadiusCm, S.MinFinestTriangleRatio);
	}

	void MaintainPostPopHolds425(UWorld* World, FNaturalSession425& NS, const FAnomalyViewInfo& View,
		const AnomalyLod::FLodViewScope425& Scope)
	{
		for (int32 i = NS.PostPopHolds.Num() - 1; i >= 0; --i)
		{
			FPostPopEntry425& E = NS.PostPopHolds[i];
			UStaticMeshComponent* Mesh = E.Mesh.Get();
			if (!Mesh)
			{
				NS.PostPopHolds.RemoveAtSwap(i);
				continue;
			}
			bool bCentreInView = false;
			float InsetDeg = -180.0f;
			const bool bOnScreen = IsComponentRendererOnScreen425(World, View, Mesh, 0.0f, bCentreInView, InsetDeg);
			int32 EngineLod = -1;
			if (bOnScreen && Scope.IsValid())
			{
				const AnomalyLod::FEngineLodPrediction425 Pred = AnomalyLod::PredictNaturalEngineLod425(Scope, Mesh);
				if (Pred.bValid) { EngineLod = Pred.EngineLod; }
			}
			if (AnomalyLodPreLockRule::ShouldReleasePostPop(bOnScreen, EngineLod, E.FinestLod, true))
			{
				Mesh->SetForcedLodModel(E.SavedForcedLod);
				NS.CooldownFrameByMesh.Add(E.Key, GFrameCounter);
				UE_LOG(LogAnomaly, Log,
					TEXT("lod_popping(natural425): POST-POP RELEASE '%s' -> forced_lod_model=%d (onScreen=%d engineLod=%d finest=%d)."),
					*Mesh->GetName(), E.SavedForcedLod, bOnScreen ? 1 : 0, EngineLod, E.FinestLod);
				NS.PostPopHolds.RemoveAtSwap(i);
			}
		}
	}

	void MaintainPreLockPool425(UWorld* World, FNaturalSession425& NS, const FAnomalyViewInfo& View, float FrameSeconds,
		const AnomalyLodPreLockRule::FSettings& S)
	{
		const FVector Forward = View.Rotation.Vector();
		for (int32 i = NS.PreLockPool.Num() - 1; i >= 0; --i)
		{
			FPreLockEntry425& E = NS.PreLockPool[i];
			UStaticMeshComponent* Mesh = E.Mesh.Get();
			if (!Mesh || !Mesh->IsRegistered())
			{
				NS.PreLockPool.RemoveAtSwap(i);
				continue;
			}
			const AActor* Owner = Mesh->GetOwner();
			const bool bHiddenOrInvalid = IsOwnerHidden425(Owner) || !Mesh->IsVisible()
				|| NS.HiddenBlacklist.Contains(E.Key) || IsActorTargetedByOtherLiveFire425(World, Owner);
			const float DistCm = GetDistanceToBoundsCm425(View.Origin, Mesh);
			const bool bInFrustum = AnomalyViewport::IsComponentInFrustum(View, Mesh);
			const bool bDrawn = IsRecentlyRendered425(World, Mesh, FrameSeconds);
			const bool bBehind = FVector::DotProduct(Forward, Mesh->Bounds.Origin - View.Origin) < 0.0f;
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
			if (!Mesh) { continue; }
			const FVector ToMesh = (Mesh->Bounds.Origin - View.Origin).GetSafeNormal();
			const float ForwardDot = FVector::DotProduct(Forward, ToMesh);
			if (!AnomalyLodPreLockRule::IsInAheadCone(ForwardDot, S))
			{
				++BehindOrSideCount;
				const bool bInFrustum = AnomalyViewport::IsComponentInFrustum(View, Mesh);
				const bool bDrawn = IsRecentlyRendered425(World, Mesh, FrameSeconds);
				if (!bInFrustum || !bDrawn)
				{
					Evictable.Add({ i, GetDistanceToBoundsCm425(View.Origin, Mesh) });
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
				FPreLockEntry425& E = NS.PreLockPool[Idx];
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

	void ReplenishPreLockPool425(UWorld* World, FNaturalSession425& NS, const FAnomalyViewInfo& View,
		const AnomalyLod::FLodViewScope425& Scope, float FrameSeconds, const AnomalyLodPreLockRule::FSettings& S,
		bool bCaptureStartInit)
	{
		if (!World || !View.bValid || NS.PreLockPool.Num() >= S.MaxPreLocked || AnomalyLod::IsForceLodCvarActive425())
		{
			return;
		}
		const FVector Forward = View.Rotation.Vector();
		int32 BehindOrSideCount = 0;
		for (const FPreLockEntry425& Existing : NS.PreLockPool)
		{
			if (const UStaticMeshComponent* ExMesh = Existing.Mesh.Get())
			{
				const FVector ToEx = (ExMesh->Bounds.Origin - View.Origin).GetSafeNormal();
				const float ExDot = FVector::DotProduct(Forward, ToEx);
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
			const FCachedCandidate425& C = NS.Candidates[i];
			UStaticMeshComponent* Mesh = C.Mesh.Get();
			if (!Mesh || !Mesh->IsRegistered() || !Mesh->IsVisible() || Mesh->ForcedLodModel != 0) { continue; }
			const AActor* Owner = Mesh->GetOwner();
			if (IsOwnerHidden425(Owner) || NS.HiddenBlacklist.Contains(C.Key)
				|| IsKeyInPoolOrPostPop425(NS, C.Key) || IsActorTargetedByOtherLiveFire425(World, Owner))
			{
				continue;
			}
			if (FramesSinceMeshCooldown425(NS, C.Key) < S.CooldownFrames) { continue; }
			const float DistCm = GetDistanceToBoundsCm425(View.Origin, Mesh);
			if (DistCm > S.PreLockMaxDistCm) { continue; }
			const bool bInFrustum = AnomalyViewport::IsComponentInFrustum(View, Mesh);
			const bool bDrawn = IsRecentlyRendered425(World, Mesh, FrameSeconds);
			const float BoxPct = bInFrustum ? ProjectComponentBoxPct425(View, Mesh) : 0.0f;
			int32 EngineLod = -1;
			if (Scope.IsValid())
			{
				const AnomalyLod::FEngineLodPrediction425 Pred = AnomalyLod::PredictNaturalEngineLod425(Scope, Mesh);
				if (Pred.bValid) { EngineLod = Pred.EngineLod; }
			}
			AnomalyLodPreLockRule::FPreLockEvalInput In;
			In.bCaptureStartInit = bCaptureStartInit;
			In.bInFrustum = bInFrustum;
			In.bRecentlyRendered = bDrawn;
			In.DistanceCm = DistCm;
			In.BoxPct = BoxPct;
			In.EngineLod = EngineLod;
			In.CoarsestLod = C.CoarsestLod;
			In.bTemporalAgree = (EngineLod >= 0);
			const AnomalyLodPreLockRule::EPreLockReason Reason = AnomalyLodPreLockRule::EvaluatePreLock(In, S);
			if (Reason != AnomalyLodPreLockRule::EPreLockReason::NotEligible)
			{
				const FVector ToMesh = (Mesh->Bounds.Origin - View.Origin).GetSafeNormal();
				const float ForwardDot = FVector::DotProduct(Forward, ToMesh);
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
				if (NS.PreLockPool.Num() >= S.MaxPreLocked) { break; }
				continue;
			}
			const FCachedCandidate425& C = NS.Candidates[SC.Index];
			UStaticMeshComponent* Mesh = C.Mesh.Get();
			if (!Mesh) { continue; }
			const FVector Pos = Mesh->Bounds.Origin;
			bool bSpaced = true;
			for (const FPreLockEntry425& Existing : NS.PreLockPool)
			{
				if (const UStaticMeshComponent* ExMesh = Existing.Mesh.Get())
				{
					if (!AnomalyLodPreLockRule::IsSpacingClear(FVector::Dist(Pos, ExMesh->Bounds.Origin), S.PreLockSpacingCm))
					{
						bSpaced = false;
						break;
					}
				}
			}
			if (!bSpaced) { continue; }
			FPreLockEntry425 Entry;
			Entry.Mesh = Mesh;
			Entry.Key = C.Key;
			Entry.SavedForcedLod = Mesh->ForcedLodModel;
			Entry.NumLods = C.NumLods;
			Entry.FinestLod = C.FinestLod;
			Entry.CoarsestLod = C.CoarsestLod;
			Entry.FinestTris = C.FinestTris;
			Entry.CoarsestTris = C.CoarsestTris;
			for (int32 k = 0; k < AnomalyLod::MaxLodEntries; ++k) { Entry.Triangles[k] = C.Triangles[k]; }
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
				TEXT("lod_popping(natural425): PRE-LOCKED +%d mesh(es) (pool=%d/%d ahead=%d behind_or_side=%d init=%d)."),
				Added, NS.PreLockPool.Num(), S.MaxPreLocked, AheadCount, BehindOrSideCount, bCaptureStartInit ? 1 : 0);
		}
	}

	const char* EvaluateEntryPromotion425(UWorld* World, const FAnomalyViewInfo& View,
		const AnomalyLod::FLodViewScope425& Scope, const FMotion425& Motion,
		const UAnomalyAutoInjectorSubsystem* Auto, const UStaticMeshComponent* Mesh, const FObjectKey& Key,
		int32 CoarsestLod, int32 CoarsestTris, const int32 (&Triangles)[AnomalyLod::MaxLodEntries],
		bool bWasOffScreen, bool bWasPreLocked, const AnomalyLodPreLockRule::FSettings& S, float& OutScore)
	{
		OutScore = 0.0f;
		if (!Mesh || !Mesh->IsRegistered() || !Mesh->IsVisible()) { return "not_rendering"; }
		const AActor* Owner = Mesh->GetOwner();
		if (IsOwnerHidden425(Owner)) { return "target_hidden"; }
		const FNaturalSession425& NS = Natural425();
		bool bCentreInView = false;
		float InsetDeg = -180.0f;
		ComputeBoundsViewAngles425(View, Mesh, bCentreInView, InsetDeg);
		const bool bInFrustum = AnomalyViewport::IsComponentInFrustum(View, Mesh);
		const float FrameSec = Motion.bValid ? Motion.FrameSeconds : (1.0f / 30.0f);
		const bool bDrawn = IsRecentlyRendered425(World, Mesh, FrameSec);
		const float DistCm = GetDistanceToBoundsCm425(View.Origin, Mesh);
		const float BoxPct = bInFrustum ? ProjectComponentBoxPct425(View, Mesh) : 0.0f;

		int32 EngineLod = -1;
		if (Scope.IsValid())
		{
			const AnomalyLod::FEngineLodPrediction425 Pred = AnomalyLod::PredictNaturalEngineLod425(Scope, Mesh);
			if (Pred.bValid) { EngineLod = Pred.EngineLod; }
		}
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
		P.FramesSinceCooldown = FramesSinceMeshCooldown425(NS, Key);
		P.bHasMotion = Motion.bValid;
		P.MoveSpeedCmPerS = Motion.MoveSpeedCmPerS;
		P.AbsYawRateDegPerS = FMath::Abs(Motion.YawRateDegPerS);
		P.bForceTrigger = false;
		P.bBoundsCentreInFront = bCentreInView;
		P.HorizontalInsetDeg = InsetDeg;
		P.bInFrustum = bInFrustum;
		P.bRecentlyRendered = bDrawn;
		P.DistanceCm = DistCm;
		P.EngineLod = EngineLod;
		P.CoarsestLod = CoarsestLod;
		P.bTemporalAgree = (EngineLod >= 0);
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

	FNaturalClaim425 ClaimNaturalCandidateForActor425(UWorld* World, const AActor* Actor)
	{
		FNaturalClaim425 Out;
		FNaturalSession425& NS = Natural425();
		if (!NS.bActive || !World || !Actor)
		{
			Out.Refusal = TEXT("natural_inactive");
			return Out;
		}
		FAnomalyViewInfo View;
		if (!AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid)
		{
			Out.Refusal = TEXT("no_view");
			return Out;
		}
		const AnomalyLodPreLockRule::FSettings S = GetNaturalSettings425();
		const AnomalyLod::FLodViewScope425 Scope(World);
		FMotion425 Motion;
		GetMotion425(World, Motion);
		const UAnomalyAutoInjectorSubsystem* Auto = World->GetSubsystem<UAnomalyAutoInjectorSubsystem>();

		int32 BestPoolIdx = -1;
		float BestScore = -1.0f;
		FString LastWhy;
		for (int32 i = 0; i < NS.PreLockPool.Num(); ++i)
		{
			const FPreLockEntry425& E = NS.PreLockPool[i];
			UStaticMeshComponent* Mesh = E.Mesh.Get();
			if (!Mesh || Mesh->GetOwner() != Actor) { continue; }
			float Score = 0.0f;
			const char* Why = EvaluateEntryPromotion425(World, View, Scope, Motion, Auto, Mesh, E.Key,
				E.CoarsestLod, E.CoarsestTris, E.Triangles, E.bWasOffScreen, true, S, Score);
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
			const FPreLockEntry425 Claimed = NS.PreLockPool[BestPoolIdx];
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

		if (S.bAllowVisibleDrop)
		{
			int32 BestCandIdx = -1;
			for (int32 i = 0; i < NS.Candidates.Num(); ++i)
			{
				const FCachedCandidate425& C = NS.Candidates[i];
				UStaticMeshComponent* Mesh = C.Mesh.Get();
				if (!Mesh || Mesh->GetOwner() != Actor || Mesh->ForcedLodModel != 0 || IsKeyInPoolOrPostPop425(NS, C.Key)) { continue; }
				float Score = 0.0f;
				const char* Why = EvaluateEntryPromotion425(World, View, Scope, Motion, Auto, Mesh, C.Key,
					C.CoarsestLod, C.CoarsestTris, C.Triangles, false, false, S, Score);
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
				const FCachedCandidate425& C = NS.Candidates[BestCandIdx];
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

	void HandOffPostPopHold425(UStaticMeshComponent* Mesh, int32 SavedForcedLod, int32 FinestLod)
	{
		if (!Mesh) { return; }
		FNaturalSession425& NS = Natural425();
		if (!NS.bActive)
		{
			Mesh->SetForcedLodModel(SavedForcedLod);
			return;
		}
		FPostPopEntry425 E;
		E.Mesh = Mesh;
		E.Key = FObjectKey(Mesh);
		E.SavedForcedLod = SavedForcedLod;
		E.FinestLod = FinestLod;
		NS.PostPopHolds.Add(E);
	}

	void NoteCooldown425(const UStaticMeshComponent* Mesh)
	{
		if (!Mesh) { return; }
		FNaturalSession425& NS = Natural425();
		if (NS.bActive) { NS.CooldownFrameByMesh.Add(FObjectKey(Mesh), GFrameCounter); }
	}

	void BlacklistHidden425(const UStaticMeshComponent* Mesh)
	{
		if (!Mesh) { return; }
		FNaturalSession425& NS = Natural425();
		if (NS.bActive) { NS.HiddenBlacklist.Add(FObjectKey(Mesh)); }
	}

	void ConsumeHeldFramePixels425(uint64 FireStartFrame, TArray<FHeldPixelSample425>& OutSamples)
	{
		OutSamples.Reset();
		FNaturalSession425& NS = Natural425();
		if (!NS.bActive || FireStartFrame == 0) { return; }
		if (TArray<FHeldPixelSample425>* Found = NS.HeldPixelsByFire.Find(FireStartFrame))
		{
			OutSamples = MoveTemp(*Found);
			NS.HeldPixelsByFire.Remove(FireStartFrame);
		}
	}
}

void AnomalyLodNatural425::BeginSession(UWorld* World, bool bMaskAvailable)
{
	EndSession();
	if (!World || AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodNaturalMode) == 0)
	{
		return;
	}
	FNaturalSession425& NS = Natural425();
	NS.bActive = true;
	NS.bMaskAvailable = bMaskAvailable;
	NS.World = World;
	NS.CandidateListFrame = 0;
	NS.LastPreLockScanFrame = GFrameCounter;

	const AnomalyLodPreLockRule::FSettings S = GetNaturalSettings425();
	const AnomalyLod::FLodViewScope425 Scope(World);
	RebuildCandidateList425(World, NS, Scope, S);
	FAnomalyViewInfo View;
	if (AnomalyViewport::GetActiveViewInfo(World, View) && View.bValid)
	{
		ReplenishPreLockPool425(World, NS, View, Scope, 1.0f / 30.0f, S, true);
	}
	UE_LOG(LogAnomaly, Log,
		TEXT("lod_popping(natural425): SESSION STARTED candidates=%d preLocked=%d hold=%d dist=[%.0f..%.0f]cm preLockDist=%.0fcm labelMinPx=%d allowVisibleDrop=%d mask=%d."),
		NS.Candidates.Num(), NS.PreLockPool.Num(), S.HoldFrames, S.MinDistCm, S.MaxDistCm, S.PreLockMinDistCm,
		S.LabelMinPx, S.bAllowVisibleDrop ? 1 : 0, bMaskAvailable ? 1 : 0);
}

void AnomalyLodNatural425::EndSession()
{
	FNaturalSession425& NS = Natural425();
	int32 RestoredPreLock = 0;
	int32 RestoredPostPop = 0;
	for (const FPreLockEntry425& E : NS.PreLockPool)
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
	for (const FPostPopEntry425& E : NS.PostPopHolds)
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
	if (NS.bActive || RestoredPreLock > 0 || RestoredPostPop > 0)
	{
		UE_LOG(LogAnomaly, Log,
			TEXT("lod_popping(natural425): SESSION ENDED restored_prelock=%d restored_postpop=%d."),
			RestoredPreLock, RestoredPostPop);
	}
	NS = FNaturalSession425();
}

bool AnomalyLodNatural425::IsSessionActive()
{
	return Natural425().bActive;
}

bool AnomalyLodNatural425::IsMeshOwnedByPreLock(const UStaticMeshComponent* Mesh)
{
	if (!Mesh) { return false; }
	const FNaturalSession425& NS = Natural425();
	if (!NS.bActive) { return false; }
	const FObjectKey Key(Mesh);
	for (const FPreLockEntry425& E : NS.PreLockPool)
	{
		if (E.Key == Key) { return true; }
	}
	return false;
}

void AnomalyLodNatural425::TickSession(UWorld* World)
{
	FViewRing425& R = Ring425();
	if (R.World.Get() != World)
	{
		R = FViewRing425();
		R.World = World;
	}
	FAnomalyViewInfo View;
	if (!World || !AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid) { return; }
	if (R.Count == 0 || R.Samples[(R.Head + RingSize425 - 1) % RingSize425].Frame != GFrameCounter)
	{
		FViewSample425& S = R.Samples[R.Head];
		S.Location = View.Origin;
		S.Yaw = View.Rotation.Yaw;
		S.Time = World->GetTimeSeconds();
		S.Frame = GFrameCounter;
		R.Head = (R.Head + 1) % RingSize425;
		R.Count = FMath::Min(R.Count + 1, RingSize425);
	}

	FNaturalSession425& NS = Natural425();
	if (!NS.bActive) { return; }
	if (NS.World.Get() != World)
	{
		EndSession();
		return;
	}

	const AnomalyLodPreLockRule::FSettings Settings = GetNaturalSettings425();
	FMotion425 Motion;
	GetMotion425(World, Motion);
	const float FrameSec = Motion.bValid ? Motion.FrameSeconds : (1.0f / 30.0f);

	const AnomalyLod::FLodViewScope425 Scope(World);
	MaintainPostPopHolds425(World, NS, View, Scope);
	MaintainPreLockPool425(World, NS, View, FrameSec, Settings);

	if (NS.Candidates.Num() == 0 || (GFrameCounter - NS.CandidateListFrame) >= CandidateRebuildIntervalFrames425)
	{
		RebuildCandidateList425(World, NS, Scope, Settings);
	}
	if ((GFrameCounter - NS.LastPreLockScanFrame) >= PreLockScanIntervalFrames425 || NS.PreLockPool.Num() < (Settings.MaxPreLocked / 2))
	{
		NS.LastPreLockScanFrame = GFrameCounter;
		ReplenishPreLockPool425(World, NS, View, Scope, FrameSec, Settings, false);
	}
}

int32 AnomalyLodNatural425::CollectPromotableActors(UWorld* World, TArray<AActor*>& OutActors)
{
	OutActors.Reset();
	FNaturalSession425& NS = Natural425();
	if (!NS.bActive || !World || NS.World.Get() != World) { return 0; }
	FAnomalyViewInfo View;
	if (!AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid) { return 0; }

	const AnomalyLodPreLockRule::FSettings S = GetNaturalSettings425();
	const AnomalyLod::FLodViewScope425 Scope(World);
	FMotion425 Motion;
	GetMotion425(World, Motion);
	const UAnomalyAutoInjectorSubsystem* Auto = World->GetSubsystem<UAnomalyAutoInjectorSubsystem>();

	struct FRanked
	{
		AActor* Actor = nullptr;
		float Score = 0.0f;
	};
	TArray<FRanked> Ranked;
	TSet<AActor*> Seen;

	for (const FPreLockEntry425& E : NS.PreLockPool)
	{
		UStaticMeshComponent* Mesh = E.Mesh.Get();
		AActor* Owner = Mesh ? Mesh->GetOwner() : nullptr;
		if (!Mesh || !Owner || Seen.Contains(Owner) || IsActorTargetedByOtherLiveFire425(World, Owner)) { continue; }
		float Score = 0.0f;
		const char* Why = EvaluateEntryPromotion425(World, View, Scope, Motion, Auto, Mesh, E.Key,
			E.CoarsestLod, E.CoarsestTris, E.Triangles, E.bWasOffScreen, true, S, Score);
		if (!Why)
		{
			Seen.Add(Owner);
			Ranked.Add({ Owner, Score });
		}
	}

	if (Ranked.Num() == 0 && S.bAllowVisibleDrop)
	{
		for (const FCachedCandidate425& C : NS.Candidates)
		{
			UStaticMeshComponent* Mesh = C.Mesh.Get();
			AActor* Owner = Mesh ? Mesh->GetOwner() : nullptr;
			if (!Mesh || !Owner || Seen.Contains(Owner) || Mesh->ForcedLodModel != 0
				|| IsKeyInPoolOrPostPop425(NS, C.Key) || IsActorTargetedByOtherLiveFire425(World, Owner))
			{
				continue;
			}
			float Score = 0.0f;
			const char* Why = EvaluateEntryPromotion425(World, View, Scope, Motion, Auto, Mesh, C.Key,
				C.CoarsestLod, C.CoarsestTris, C.Triangles, false, false, S, Score);
			if (!Why)
			{
				Seen.Add(Owner);
				Ranked.Add({ Owner, Score });
			}
		}
	}

	Ranked.Sort([](const FRanked& A, const FRanked& B)
	{
		if (!FMath::IsNearlyEqual(A.Score, B.Score, 0.001f)) { return A.Score > B.Score; }
		return A.Actor->GetName() < B.Actor->GetName();
	});

	const int32 Limit = FMath::Min(Ranked.Num(), 6);
	OutActors.Reserve(Limit);
	for (int32 i = 0; i < Limit; ++i)
	{
		OutActors.Add(Ranked[i].Actor);
	}
	return OutActors.Num();
}

bool AnomalyLodNatural425::HasReadyCandidate(UWorld* World)
{
	TArray<AActor*> Actors;
	return CollectPromotableActors(World, Actors) > 0;
}

void AnomalyLodNatural425::NoteHeldFramePixels(uint64 FireStartFrame, int32 MeasuredPx, bool bBoundsCentreInView)
{
	FNaturalSession425& NS = Natural425();
	if (!NS.bActive || FireStartFrame == 0) { return; }
	TArray<FHeldPixelSample425>& Queue = NS.HeldPixelsByFire.FindOrAdd(FireStartFrame);
	if (Queue.Num() < 256)
	{
		Queue.Add({ MeasuredPx, bBoundsCentreInView });
	}
}

bool AnomalyLodNatural425::IsActorBoundsCentreInView(UWorld* World, const AActor* Actor)
{
	if (!World || !Actor) { return false; }
	FAnomalyViewInfo View;
	if (!AnomalyViewport::GetActiveViewInfo(World, View) || !View.bValid) { return false; }
	TInlineComponentArray<UStaticMeshComponent*> Meshes(Actor);
	for (const UStaticMeshComponent* Mesh : Meshes)
	{
		if (!Mesh || !Mesh->IsRegistered()) { continue; }
		bool bInFront = false;
		float InsetDeg = -180.0f;
		ComputeBoundsViewAngles425(View, Mesh, bInFront, InsetDeg);
		if (bInFront && InsetDeg >= 0.0f) { return true; }
	}
	return false;
}
#endif

bool FAnomaly_LodPopping::Apply(UWorld* World, const TArray<FString>& Args)
{
	LastRefusal.Reset();
	if (!World) { return false; }
	if (Args.Num() == 0 || Args[0].IsEmpty())
	{
		UE_LOG(LogAnomaly, Warning, TEXT("lod_popping: usage <substring> [half_period_frames]"));
		return false;
	}
	if (bActive) { Revert(); }

#if ANOMALY_ENGINE_425
	const bool bNaturalWant = AnomalyLodNatural425::IsSessionActive()
		|| (UAnomalyInjectorSubsystem::IsAutoPoolSelection(World)
			&& AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodNaturalMode) != 0);
	if (bNaturalWant && Args.Num() < 2)
	{
		if (!AnomalyLodNatural425::IsSessionActive())
		{
			AnomalyLodNatural425::BeginSession(World, false);
		}
		TArray<TWeakObjectPtr<UMeshComponent>> Meshes = AnomalyLod::ResolveLodComponents(World, Args[0]);
		TSet<const AActor*> Owners;
		for (const TWeakObjectPtr<UMeshComponent>& Weak : Meshes)
		{
			if (const UMeshComponent* M = Weak.Get())
			{
				if (const AActor* O = M->GetOwner()) { Owners.Add(O); }
			}
		}
		FNaturalClaim425 Claim;
		for (const AActor* Owner : Owners)
		{
			Claim = ClaimNaturalCandidateForActor425(World, Owner);
			if (Claim.bClaimed && Claim.Mesh.IsValid()) { break; }
		}
		if (Claim.bClaimed && Claim.Mesh.IsValid())
		{
			UStaticMeshComponent* Best = Claim.Mesh.Get();
			bNaturalManaged = true;
			bNaturalMaskAvailable = Natural425().bMaskAvailable;
			WorldRef = World;
			NaturalMesh = Best;
			ScopedOwner = Best->GetOwner();
			SavedForcedLod = Claim.SavedForcedLod;
			AppliedFrame = GFrameCounter;
			NaturalTicksActive = 0;
			NaturalSettings = GetNaturalSettings425();
			NaturalState = AnomalyLodPreLockRule::FActiveState();
			NaturalState.bHeld = true;
			NaturalState.HeldLod = Claim.HeldLod;
			NaturalState.FinestLod = Claim.FinestLod;
			NaturalOrigin = Claim.bWasPreLocked
				? (FString(TEXT("prelock_")) + UTF8_TO_TCHAR(AnomalyLodPreLockRule::DescribePreLockReason(Claim.PreLockReason)))
				: TEXT("visible_drop");
			if (Best->ForcedLodModel != Claim.HeldLod + 1)
			{
				Best->SetForcedLodModel(Claim.HeldLod + 1);
			}
			if (const AActor* OwnerActor = ScopedOwner.Get())
			{
				TArray<const UPrimitiveComponent*> ScopeComps;
				ScopeComps.Add(Best);
				AnomalyViewport::SetEventComponentScope(OwnerActor, ScopeComps);
			}
			bActive = true;
			UE_LOG(LogAnomaly, Log,
				TEXT("lod_popping(natural425): ARMED '%s' origin=%s held_lod=%d finest_lod=%d (forced=%d saved=%d) hold_frames=%d label_min_px=%d mask=%d."),
				*Best->GetName(), *NaturalOrigin, Claim.HeldLod, Claim.FinestLod, Best->ForcedLodModel, SavedForcedLod,
				NaturalSettings.HoldFrames, NaturalSettings.LabelMinPx, bNaturalMaskAvailable ? 1 : 0);
			return true;
		}
		LastRefusal = FString(TEXT("lod_not_armable:")) + (Claim.Refusal.IsEmpty() ? FString(TEXT("not_prelocked")) : Claim.Refusal);
		return false;
	}
#endif

	bNaturalManaged = false;
	const int32 EffectiveDefault = AnomalyDefaults::GetHalfPeriodFrames(
		AnomalyDefaults::LodPoppingHalfPeriodKey(), DefaultHalfPeriodFrames,
		MinHalfPeriodFrames, MaxHalfPeriodFrames, TEXT("lod_popping"));
	int32 Frames = EffectiveDefault;
	if (Args.Num() >= 2 && Args[1].IsNumeric())
	{
		Frames = FMath::Clamp(FCString::Atoi(*Args[1]), MinHalfPeriodFrames, MaxHalfPeriodFrames);
	}
	HalfPeriodFrames = Frames;

	const FString& Substring = Args[0];
	TArray<TWeakObjectPtr<UMeshComponent>> Meshes = AnomalyLod::ResolveLodComponents(World, Substring);
	if (UAnomalyInjectorSubsystem::IsViewportScopingEnabled(World))
	{
		FAnomalyViewInfo View;
		if (AnomalyViewport::GetActiveViewInfo(World, View))
		{
			Meshes = AnomalyViewport::FilterVisibleComponents(View, World, Meshes);
		}
	}
	Targets.Reset();
	for (const TWeakObjectPtr<UMeshComponent>& Weak : Meshes)
	{
		UMeshComponent* Mesh = Weak.Get();
		if (!Mesh || !AnomalyLod::HasMultipleLods(Mesh)) { continue; }
		FPoppingTarget Target;
		Target.Mesh = Mesh;
		Target.BaselineLod = AnomalyLod::GetForcedLod(Mesh);
		Target.PoppedLod = AnomalyLod::GetWorstLod(Mesh);
		Targets.Add(Target);
	}
	FramesSinceToggle = 0;
	bPoppedPhase = false;
	bActive = Targets.Num() > 0;
	return bActive;
}

void FAnomaly_LodPopping::Tick(float DeltaSeconds)
{
	if (!bActive) { return; }

#if ANOMALY_ENGINE_425
	if (bNaturalManaged)
	{
		UStaticMeshComponent* Mesh = NaturalMesh.Get();
		UWorld* World = WorldRef.Get();
		if (!Mesh || !World || !Mesh->IsRegistered())
		{
			Revert();
			return;
		}
		++NaturalTicksActive;
		if (NaturalState.bHeld)
		{
			TArray<FHeldPixelSample425> Samples;
			ConsumeHeldFramePixels425(AppliedFrame, Samples);
			for (const FHeldPixelSample425& Sample : Samples)
			{
				AnomalyLodPreLockRule::StepActiveMeasuredPixels(NaturalState, Sample.MeasuredPx, Sample.bBoundsCentreInView, NaturalSettings);
			}
			FAnomalyViewInfo View;
			bool bOnScreen = false;
			if (AnomalyViewport::GetActiveViewInfo(World, View) && View.bValid)
			{
				bool bCentreInView = false;
				float InsetDeg = -180.0f;
				bOnScreen = IsComponentRendererOnScreen425(World, View, Mesh, 0.0f, bCentreInView, InsetDeg);
			}
			AnomalyLodPreLockRule::FActiveTickInput TickIn;
			TickIn.bOnScreen = bOnScreen;
			TickIn.bTemporalAgree = true;
			TickIn.bMaskAvailable = bNaturalMaskAvailable;
			const AnomalyLodPreLockRule::EActiveAction Act =
				(NaturalTicksActive >= MaxNaturalHoldTicks)
					? AnomalyLodPreLockRule::EActiveAction::AbortOutOfView
					: AnomalyLodPreLockRule::DecideActiveTick(NaturalState, TickIn, NaturalSettings);

			if (Act == AnomalyLodPreLockRule::EActiveAction::PopToFinest)
			{
				Mesh->SetForcedLodModel(NaturalState.FinestLod + 1);
				UE_LOG(LogAnomaly, Log,
					TEXT("lod_popping(natural425): NATURAL POP '%s' origin=%s lod %d -> %d (visible_held=%d last_px=%d)."),
					*Mesh->GetName(), *NaturalOrigin, NaturalState.HeldLod, NaturalState.FinestLod,
					NaturalState.VisibleHeldFrames, NaturalState.LastMeasuredPx);
				HandOffPostPopHold425(Mesh, SavedForcedLod, NaturalState.FinestLod);
				if (const AActor* OwnerActor = ScopedOwner.Get())
				{
					AnomalyViewport::ClearEventComponentScope(OwnerActor);
				}
				NaturalMesh.Reset();
				ScopedOwner.Reset();
				bActive = false;
				bNaturalManaged = false;
				return;
			}
			else if (Act == AnomalyLodPreLockRule::EActiveAction::AbortOutOfView)
			{
				Mesh->SetForcedLodModel(SavedForcedLod);
				NoteCooldown425(Mesh);
				UE_LOG(LogAnomaly, Log, TEXT("lod_popping(natural425): NATURAL ABORT (out_of_view) '%s'."), *Mesh->GetName());
				if (const AActor* OwnerActor = ScopedOwner.Get())
				{
					AnomalyViewport::ClearEventComponentScope(OwnerActor);
				}
				NaturalMesh.Reset();
				ScopedOwner.Reset();
				bActive = false;
				bNaturalManaged = false;
				return;
			}
			else if (Act == AnomalyLodPreLockRule::EActiveAction::AbortHiddenBlacklist)
			{
				Mesh->SetForcedLodModel(SavedForcedLod);
				BlacklistHidden425(Mesh);
				UE_LOG(LogAnomaly, Log, TEXT("lod_popping(natural425): NATURAL ABORT (hidden_blacklisted) '%s' (zero_px=%d)."),
					*Mesh->GetName(), NaturalState.ZeroPxCentreInViewFrames);
				if (const AActor* OwnerActor = ScopedOwner.Get())
				{
					AnomalyViewport::ClearEventComponentScope(OwnerActor);
				}
				NaturalMesh.Reset();
				ScopedOwner.Reset();
				bActive = false;
				bNaturalManaged = false;
				return;
			}
		}
		return;
	}
#endif

	++FramesSinceToggle;
	while (FramesSinceToggle >= HalfPeriodFrames)
	{
		FramesSinceToggle -= HalfPeriodFrames;
		bPoppedPhase = !bPoppedPhase;
		for (const FPoppingTarget& Target : Targets)
		{
			if (UMeshComponent* Mesh = Target.Mesh.Get())
			{
				AnomalyLod::SetForcedLod(Mesh, bPoppedPhase ? Target.PoppedLod : Target.BaselineLod);
			}
		}
	}
}

void FAnomaly_LodPopping::Revert()
{
#if ANOMALY_ENGINE_425
	if (bNaturalManaged)
	{
		if (UStaticMeshComponent* Mesh = NaturalMesh.Get())
		{
			if (NaturalState.bPopped)
			{
				if (Mesh->ForcedLodModel != NaturalState.FinestLod + 1)
				{
					Mesh->SetForcedLodModel(NaturalState.FinestLod + 1);
				}
				HandOffPostPopHold425(Mesh, SavedForcedLod, NaturalState.FinestLod);
			}
			else
			{
				if (Mesh->ForcedLodModel != SavedForcedLod)
				{
					Mesh->SetForcedLodModel(SavedForcedLod);
				}
				NoteCooldown425(Mesh);
			}
		}
		if (const AActor* OwnerActor = ScopedOwner.Get())
		{
			AnomalyViewport::ClearEventComponentScope(OwnerActor);
		}
		NaturalMesh.Reset();
		ScopedOwner.Reset();
		WorldRef.Reset();
		bNaturalManaged = false;
		NaturalState = AnomalyLodPreLockRule::FActiveState();
		NaturalTicksActive = 0;
		bActive = false;
		return;
	}
#endif

	for (const FPoppingTarget& Target : Targets)
	{
		if (UMeshComponent* Mesh = Target.Mesh.Get())
		{
			AnomalyLod::SetForcedLod(Mesh, Target.BaselineLod);
		}
	}
	Targets.Reset();
	FramesSinceToggle = 0;
	bPoppedPhase = false;
	bActive = false;
}

void FAnomaly_LodPopping::OnWorldTeardown()
{
	Revert();
#if ANOMALY_ENGINE_425
	AnomalyLodNatural425::EndSession();
#endif
}
