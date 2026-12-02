#include <cstdio>
#include <cstring>

#include "../Source/AnomalyInjector/Public/AnomalyLodPreLockRule.h"

using namespace AnomalyLodPreLockRule;

namespace
{
	int GChecks = 0;
	int GFails = 0;

	void Check(bool bOk, const char* Name)
	{
		++GChecks;
		if (!bOk)
		{
			++GFails;
			std::printf("FAIL: %s\n", Name);
		}
	}

	bool Eq(const char* Got, const char* Want)
	{
		return Got && Want && std::strcmp(Got, Want) == 0;
	}

	FCandidateGeomInput GoodGeom()
	{
		FCandidateGeomInput G;
		G.NumLods = 5;
		G.MinLod = 0;
		G.CoarsestLod = 4;
		G.FinestTriangles = 4000;
		G.CoarsestTriangles = 400;
		G.BoundsRadiusCm = 300.0f;
		G.ActorMaxRadiusCm = 320.0f;
		G.BoxExtentX = 250.0f;
		G.BoxExtentY = 250.0f;
		G.BoxExtentZ = 200.0f;
		G.bTerrain = false;
		return G;
	}

	FPromoteInput GoodPromote()
	{
		FPromoteInput P;
		P.bBlacklisted = false;
		P.FramesSinceCooldown = 300;
		P.bHasMotion = true;
		P.MoveSpeedCmPerS = 90.0f;
		P.AbsYawRateDegPerS = 1.0f;
		P.bBoundsCentreInFront = true;
		P.HorizontalInsetDeg = 20.0f;
		P.bInFrustum = true;
		P.bRecentlyRendered = true;
		P.DistanceCm = 1200.0f;
		P.EngineLod = 1;
		P.CoarsestLod = 4;
		P.bTemporalAgree = true;
		P.EngineTriangles = 2000;
		P.CoarsestTriangles = 400;
		P.BoxPct = 10.0f;
		P.bCensusActive = true;
		P.bHasCensusSample = true;
		P.CensusAgeFrames = 20;
		P.CensusDrawnPct = 1.5f;
		P.bCensusExcludedZero = false;
		P.bWasOffScreen = false;
		return P;
	}
}

int main()
{
	FSettings S;

	{
		Check(CandidateGeometryRefusal(GoodGeom(), S) == nullptr, "good geometry accepted");
		auto G = GoodGeom(); G.bTerrain = true;
		Check(Eq(CandidateGeometryRefusal(G, S), "terrain"), "terrain rejected");
		G = GoodGeom(); G.NumLods = 1; G.CoarsestLod = 0;
		Check(Eq(CandidateGeometryRefusal(G, S), "single_lod"), "single lod rejected");
		G = GoodGeom(); G.MinLod = 4; G.CoarsestLod = 4;
		Check(Eq(CandidateGeometryRefusal(G, S), "single_lod"), "minlod==coarsest rejected");
		G = GoodGeom(); G.CoarsestTriangles = 1500;
		Check(Eq(CandidateGeometryRefusal(G, S), "no_contrast_lod"), "low contrast coarsest vs finest rejected");
		G = GoodGeom(); G.BoundsRadiusCm = 100.0f;
		Check(Eq(CandidateGeometryRefusal(G, S), "too_small"), "too small rejected");
		G = GoodGeom(); G.BoundsRadiusCm = 3000.0f;
		Check(Eq(CandidateGeometryRefusal(G, S), "too_large"), "giant rejected");
		G = GoodGeom(); G.ActorMaxRadiusCm = 500.0f;
		Check(Eq(CandidateGeometryRefusal(G, S), "not_primary_part"), "small child part rejected");
		G = GoodGeom(); G.BoxExtentX = 800.0f; G.BoxExtentY = 800.0f; G.BoxExtentZ = 100.0f;
		Check(Eq(CandidateGeometryRefusal(G, S), "flat_slab"), "flat slab rejected");
	}

	{
		FPreLockEvalInput I;
		I.bCaptureStartInit = true;
		I.bInFrustum = true;
		I.bRecentlyRendered = true;
		I.DistanceCm = 1000.0f;
		I.BoxPct = 12.0f;
		I.EngineLod = 0;
		I.CoarsestLod = 4;
		I.bTemporalAgree = true;
		Check(EvaluatePreLock(I, S) == EPreLockReason::CaptureStart, "capture start >= 8m eligible");

		I.DistanceCm = 500.0f;
		Check(EvaluatePreLock(I, S) == EPreLockReason::NotEligible, "capture start < 8m rejected");

		I.bCaptureStartInit = false;
		I.DistanceCm = 1000.0f;
		Check(EvaluatePreLock(I, S) == EPreLockReason::NotEligible, "close visible high-lod never visibly dropped during run");

		I.bInFrustum = false;
		Check(EvaluatePreLock(I, S) == EPreLockReason::OffScreenOrOccluded, "off-screen eligible");

		I.bInFrustum = true;
		I.bRecentlyRendered = false;
		Check(EvaluatePreLock(I, S) == EPreLockReason::OffScreenOrOccluded, "occluded not-rendered eligible");

		I.bRecentlyRendered = true;
		I.EngineLod = 4;
		Check(EvaluatePreLock(I, S) == EPreLockReason::AlreadyAtCoarsest, "already at coarsest eligible");

		I.EngineLod = 2;
		I.DistanceCm = 1800.0f;
		I.BoxPct = 3.5f;
		Check(EvaluatePreLock(I, S) == EPreLockReason::FarDistance, "far small ahead object eligible at >=15m <5% box");

		I.BoxPct = 6.0f;
		Check(EvaluatePreLock(I, S) == EPreLockReason::NotEligible, "far large >=5% box object rejected");

		I.DistanceCm = 12000.0f;
		I.bInFrustum = false;
		Check(EvaluatePreLock(I, S) == EPreLockReason::NotEligible, "beyond PreLockMaxDistCm rejected");

		Check(IsSpacingClear(450.0f, S.PreLockSpacingCm), "spacing clear at 4.5m");
		Check(!IsSpacingClear(399.0f, S.PreLockSpacingCm), "spacing too close under 4m");
		Check(IsInAheadCone(0.95f, S), "straight ahead in ahead cone");
		Check(IsInAheadCone(0.35f, S), "cone edge in ahead cone");
		Check(!IsInAheadCone(0.20f, S), "side outside ahead cone");
		Check(!IsInAheadCone(-0.80f, S), "behind outside ahead cone");
		Check(CanPreLockInPool(12, 12, true, S), "ahead object admitted when behind/side cap full");
		Check(!CanPreLockInPool(12, 12, false, S), "behind/side object refused once behind/side cap full");
		Check(!CanPreLockInPool(24, 10, true, S), "pool hard cap enforced at 24");
		Check(ShouldEvictPreLockEntry(false, false, true, 1300.0f, S), "behind object >12m evicted");
		Check(!ShouldEvictPreLockEntry(false, false, true, 1100.0f, S), "behind object <=12m kept");
		Check(!ShouldEvictPreLockEntry(true, true, true, 5000.0f, S), "visible rendered object never evicted");
	}

	{
		Check(EvaluatePromoteRefusal(GoodPromote(), S) == nullptr, "good promote accepted");
		auto P = GoodPromote(); P.bBlacklisted = true;
		Check(Eq(EvaluatePromoteRefusal(P, S), "hidden_blacklisted"), "blacklisted refused");
		P = GoodPromote(); P.FramesSinceCooldown = 100;
		Check(Eq(EvaluatePromoteRefusal(P, S), "cooldown"), "cooldown refused");
		P = GoodPromote(); P.MoveSpeedCmPerS = 0.0f; P.AbsYawRateDegPerS = 0.0f;
		Check(Eq(EvaluatePromoteRefusal(P, S), "camera_still"), "stationary camera refused");
		P.AbsYawRateDegPerS = 7.0f;
		Check(EvaluatePromoteRefusal(P, S) == nullptr, "turning in place accepted");
		P = GoodPromote(); P.HorizontalInsetDeg = 4.0f;
		Check(Eq(EvaluatePromoteRefusal(P, S), "not_in_view"), "edge of FOV refused");
		P = GoodPromote(); P.bRecentlyRendered = false;
		Check(Eq(EvaluatePromoteRefusal(P, S), "not_rendered"), "not recently rendered refused");
		P = GoodPromote(); P.DistanceCm = 250.0f;
		Check(Eq(EvaluatePromoteRefusal(P, S), "distance"), "too close refused");
		P = GoodPromote(); P.DistanceCm = 2800.0f;
		Check(EvaluatePromoteRefusal(P, S) == nullptr, "28m accepted under 30m max distance");
		P = GoodPromote(); P.DistanceCm = 3200.0f;
		Check(Eq(EvaluatePromoteRefusal(P, S), "distance"), "too far refused");
		P = GoodPromote(); P.EngineLod = 4;
		Check(Eq(EvaluatePromoteRefusal(P, S), "engine_at_coarsest_or_dither"), "engine still at coarsest refused");
		P = GoodPromote(); P.bTemporalAgree = false;
		Check(Eq(EvaluatePromoteRefusal(P, S), "engine_at_coarsest_or_dither"), "dithering refused");
		P = GoodPromote(); P.EngineTriangles = 600;
		Check(Eq(EvaluatePromoteRefusal(P, S), "no_contrast"), "engine contrast < 2x refused");
		P = GoodPromote(); P.BoxPct = 65.0f;
		Check(Eq(EvaluatePromoteRefusal(P, S), "box_size"), "box > 60% refused");
		P = GoodPromote(); P.BoxPct = 55.0f;
		Check(EvaluatePromoteRefusal(P, S) == nullptr, "box 55% accepted (F11)");
		P = GoodPromote(); P.CensusAgeFrames = 85;
		Check(EvaluatePromoteRefusal(P, S) == nullptr, "census 85 frames old accepted (F6)");
		P = GoodPromote(); P.CensusAgeFrames = 130; P.CensusWindowFrames = 150;
		Check(EvaluatePromoteRefusal(P, S) == nullptr, "census within m41 cycle window accepted");
		P = GoodPromote(); P.CensusAgeFrames = 95;
		Check(Eq(EvaluatePromoteRefusal(P, S), "census_not_visible"), "census > 90 frames refused for non-prelocked in-view");
		P.bWasPreLocked = true;
		Check(EvaluatePromoteRefusal(P, S) == nullptr, "pre-locked ahead target allowed when census stale/unmeasured");
		P = GoodPromote(); P.bHasCensusSample = false; P.bWasPreLocked = true;
		Check(EvaluatePromoteRefusal(P, S) == nullptr, "pre-locked ahead target allowed when census has not reached actor yet");
		P = GoodPromote(); P.bCensusExcludedZero = true; P.bWasPreLocked = true;
		Check(Eq(EvaluatePromoteRefusal(P, S), "census_not_visible"), "fresh zero census still refused for pre-locked target");
		P = GoodPromote(); P.CensusAgeFrames = 95; P.bWasOffScreen = true;
		Check(EvaluatePromoteRefusal(P, S) == nullptr, "fresh view_entry allowed without prior census");
		P = GoodPromote(); P.bCensusExcludedZero = true; P.bWasOffScreen = true;
		Check(Eq(EvaluatePromoteRefusal(P, S), "census_not_visible"), "measured zero census refused even for view_entry");
		P = GoodPromote(); P.CensusDrawnPct = 0.2f;
		Check(Eq(EvaluatePromoteRefusal(P, S), "census_not_visible"), "census below 0.4% refused");
	}

	{
		FActiveState St;
		St.HeldLod = 4;
		St.FinestLod = 0;
		FActiveTickInput Tick{ true, true, true };
		for (int i = 0; i < 17; ++i)
		{
			StepActiveMeasuredPixels(St, 1200, true, S);
			Check(DecideActiveTick(St, Tick, S) == EActiveAction::KeepHolding, "hold before 18 frames");
		}
		StepActiveMeasuredPixels(St, 1, true, S);
		Check(DecideActiveTick(St, Tick, S) == EActiveAction::KeepHolding, "1 px does not satisfy R5 pop gate");
		StepActiveMeasuredPixels(St, 500, true, S);
		Check(DecideActiveTick(St, Tick, S) == EActiveAction::PopToFinest, "18 visible frames + >= 500 px triggers pop");
		Check(St.bPopped && !St.bHeld, "state transitioned to popped");
	}

	{
		FActiveState St;
		St.HeldLod = 4;
		St.FinestLod = 0;
		FActiveTickInput Tick{ true, true, true };
		for (int i = 0; i < 10; ++i)
		{
			StepActiveMeasuredPixels(St, 0, false, S);
			Check(DecideActiveTick(St, Tick, S) == EActiveAction::KeepHolding, "zero px before bounds centre in view does not abort (F7)");
		}
		for (int i = 0; i < 7; ++i)
		{
			StepActiveMeasuredPixels(St, 0, true, S);
			Check(DecideActiveTick(St, Tick, S) == EActiveAction::KeepHolding, "under 8 zero px holds");
		}
		StepActiveMeasuredPixels(St, 0, true, S);
		Check(DecideActiveTick(St, Tick, S) == EActiveAction::AbortHiddenBlacklist, "8 zero px with centre in view aborts and blacklists (R7)");
	}

	{
		FActiveState St;
		St.HeldLod = 4;
		FActiveTickInput Off{ false, true, true };
		Check(DecideActiveTick(St, Off, S) == EActiveAction::AbortOutOfView, "leaving view aborts immediately (R6)");
	}

	{
		Check(ShouldReleasePostPop(false, 2, 0, true), "post-pop releases when off screen (R8)");
		Check(!ShouldReleasePostPop(true, 2, 0, true), "post-pop holds finest while engine wants coarser on screen");
		Check(!ShouldReleasePostPop(true, 0, 0, false), "post-pop waits for temporal agreement");
		Check(ShouldReleasePostPop(true, 0, 0, true), "post-pop releases when engine draws finest");
	}

	{
		Check(ShouldMarkUnseen(true, -1, 500), "unmeasured held frame marked unseen (R10)");
		Check(ShouldMarkUnseen(true, 499, 500), "499 px held frame marked unseen (R10)");
		Check(!ShouldMarkUnseen(true, 500, 500), "500 px held frame labelled");
		Check(!ShouldMarkUnseen(false, 0, 500), "unheld frame not touched by unseen rule");
		Check(!ShouldMarkUnseen(true, 10, 0), "min px 0 disables unseen rule");
	}

	{
		Check(DecideWorldSessionTick(true, true, true) == EWorldTickAction::TickOwnSession, "single world ticks its own active session");
		Check(DecideWorldSessionTick(true, true, false) == EWorldTickAction::IgnoreOtherWorld, "server world tick ignores client active session (R1/R3)");
		Check(DecideWorldSessionTick(false, true, true) == EWorldTickAction::IgnoreOtherWorld, "inactive session ignored");
		Check(DecideWorldSessionTick(true, false, false) == EWorldTickAction::PruneStaleSession, "stale GC'd world pruned");
		Check(!ShouldEndSessionOnTeardown(true, true, false), "other world teardown does not end active client session (R1/R3)");
		Check(ShouldEndSessionOnTeardown(true, true, true), "own world teardown ends its own active session");
		Check(ShouldEndSessionOnTeardown(true, false, false), "invalid world ends stale session on teardown");
		Check(!ShouldEndSessionOnTeardown(false, true, true), "inactive session needs no teardown end");
	}

	std::printf("lod_prelock_selftest: %d checks, %d failures\n", GChecks, GFails);
	return GFails == 0 ? 0 : 1;
}
