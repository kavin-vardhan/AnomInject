#pragma once

#include "CoreMinimal.h"
#include "IAnomaly.h"
#include "AnomalyLodPreLockRule.h"

class AActor;
class UWorld;
class UMeshComponent;
class UStaticMeshComponent;

class FAnomaly_LodPopping final : public IAnomaly
{
public:
	virtual FName   GetId() const override { return FName(TEXT("lod_popping")); }
	virtual FString GetDescription() const override { return TEXT("Natural LOD popping: pre-locks distant/off-screen meshes at coarse LOD and pops them to full detail as the player approaches or looks at them."); }
	virtual FString GetUsage() const override { return TEXT("<substring> [half_period_frames]"); }

	virtual bool Apply(UWorld* World, const TArray<FString>& Args) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void Revert() override;
	virtual bool IsActive() const override { return bActive; }
	virtual bool IsCurrentlyAnomalous() const override { return bActive && (bNaturalManaged ? NaturalState.bHeld : bPoppedPhase); }
	virtual FString GetLastRefusalReason() const override { return LastRefusal; }
	virtual void OnWorldTeardown() override;

private:
	struct FPoppingTarget
	{
		TWeakObjectPtr<UMeshComponent> Mesh;
		int32 BaselineLod = 0;
		int32 PoppedLod = 0;
	};

	TArray<FPoppingTarget> Targets;
	int32 HalfPeriodFrames = DefaultHalfPeriodFrames;
	int32 FramesSinceToggle = 0;
	bool  bPoppedPhase = false;
	bool  bActive = false;

	bool bNaturalManaged = false;
	bool bNaturalMaskAvailable = true;
	TWeakObjectPtr<UWorld> WorldRef;
	TWeakObjectPtr<UStaticMeshComponent> NaturalMesh;
	TWeakObjectPtr<AActor> ScopedOwner;
	int32 SavedForcedLod = 0;
	uint64 AppliedFrame = 0;
	int32 NaturalTicksActive = 0;
	FString NaturalOrigin;
	FString LastRefusal;
	AnomalyLodPreLockRule::FSettings NaturalSettings;
	AnomalyLodPreLockRule::FActiveState NaturalState;

	static constexpr int32 DefaultHalfPeriodFrames = 8;
	static constexpr int32 MinHalfPeriodFrames = 1;
	static constexpr int32 MaxHalfPeriodFrames = 600;
	static constexpr int32 MaxNaturalHoldTicks = 150;

	static constexpr float MinCoveragePct = 7.0f;
};
