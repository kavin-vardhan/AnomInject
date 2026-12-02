#pragma once

#include <cmath>

namespace AnomalyLodPreLockRule
{
	enum class EPreLockReason : unsigned char
	{
		NotEligible = 0,
		CaptureStart = 1,
		OffScreenOrOccluded = 2,
		AlreadyAtCoarsest = 3,
		FarDistance = 4
	};

	enum class EActiveAction : unsigned char
	{
		KeepHolding = 0,
		PopToFinest = 1,
		AbortOutOfView = 2,
		AbortHiddenBlacklist = 3
	};

	inline const char* DescribePreLockReason(EPreLockReason Reason)
	{
		switch (Reason)
		{
		case EPreLockReason::CaptureStart:        return "capture_start";
		case EPreLockReason::OffScreenOrOccluded: return "off_screen_or_occluded";
		case EPreLockReason::AlreadyAtCoarsest:   return "already_at_coarsest";
		case EPreLockReason::FarDistance:         return "far_distance";
		default:                                  return "not_eligible";
		}
	}

	inline const char* DescribeActiveAction(EActiveAction Action)
	{
		switch (Action)
		{
		case EActiveAction::PopToFinest:          return "pop_to_finest";
		case EActiveAction::AbortOutOfView:       return "abort_out_of_view";
		case EActiveAction::AbortHiddenBlacklist: return "abort_hidden_blacklist";
		default:                                  return "keep_holding";
		}
	}

	struct FSettings
	{
		bool bNaturalMode = true;
		int HoldFrames = 18;
		float MinDistCm = 300.0f;
		float MaxDistCm = 3000.0f;
		float PreLockMinDistCm = 1500.0f;
		float PreLockMaxDistCm = 10000.0f;
		float StartPreLockMinDistCm = 800.0f;
		float PreLockMaxBoxPct = 5.0f;
		float PreLockSpacingCm = 400.0f;
		int MaxPreLocked = 24;
		int MaxBehindOrSidePreLocked = 12;
		float AheadMinForwardDot = 0.35f;
		float BehindEvictDistCm = 1200.0f;
		int CooldownFrames = 150;
		float MinBoundsRadiusCm = 150.0f;
		float MaxBoundsRadiusCm = 2500.0f;
		float MinActorRadiusShare = 0.75f;
		float FlatSlabHalfWidthCm = 500.0f;
		int MinFinestTriangleRatio = 4;
		int EngineStepTriangleRatio = 2;
		float MinBoxPct = 2.0f;
		float MaxBoxPct = 60.0f;
		float MinCensusPct = 0.4f;
		float MaxCensusPct = 25.0f;
		int CensusMaxAgeFrames = 90;
		float CensusReachCm = 4000.0f;
		float FovInsetDeg = 8.0f;
		int LabelMinPx = 500;
		int HiddenZeroLimit = 8;
		float MinMoveSpeedCmPerS = 15.0f;
		float MinYawRateDegPerS = 5.0f;
		bool bAllowVisibleDrop = false;
	};

	struct FCandidateGeomInput
	{
		int NumLods = 0;
		int MinLod = 0;
		int CoarsestLod = 0;
		int FinestTriangles = 0;
		int CoarsestTriangles = 0;
		float BoundsRadiusCm = 0.0f;
		float ActorMaxRadiusCm = 0.0f;
		float BoxExtentX = 0.0f;
		float BoxExtentY = 0.0f;
		float BoxExtentZ = 0.0f;
		bool bTerrain = false;
	};

	inline const char* CandidateGeometryRefusal(const FCandidateGeomInput& In, const FSettings& S)
	{
		if (In.bTerrain)
		{
			return "terrain";
		}
		if (In.NumLods < 2 || In.CoarsestLod <= In.MinLod)
		{
			return "single_lod";
		}
		if (In.CoarsestTriangles <= 0 || In.FinestTriangles <= 0
			|| (long long)In.CoarsestTriangles * S.MinFinestTriangleRatio > (long long)In.FinestTriangles)
		{
			return "no_contrast_lod";
		}
		if (In.BoundsRadiusCm < S.MinBoundsRadiusCm)
		{
			return "too_small";
		}
		if (In.BoundsRadiusCm > S.MaxBoundsRadiusCm)
		{
			return "too_large";
		}
		if (In.ActorMaxRadiusCm > 0.0f && In.BoundsRadiusCm < In.ActorMaxRadiusCm * S.MinActorRadiusShare)
		{
			return "not_primary_part";
		}
		const float HalfWidth = In.BoxExtentX > In.BoxExtentY ? In.BoxExtentX : In.BoxExtentY;
		if (HalfWidth > S.FlatSlabHalfWidthCm && In.BoxExtentZ < HalfWidth * 0.25f)
		{
			return "flat_slab";
		}
		return nullptr;
	}

	struct FPreLockEvalInput
	{
		bool bCaptureStartInit = false;
		bool bInFrustum = false;
		bool bRecentlyRendered = false;
		float DistanceCm = 0.0f;
		float BoxPct = 0.0f;
		int EngineLod = -1;
		int CoarsestLod = -1;
		bool bTemporalAgree = false;
	};

	inline EPreLockReason EvaluatePreLock(const FPreLockEvalInput& In, const FSettings& S)
	{
		if (In.DistanceCm > S.PreLockMaxDistCm)
		{
			return EPreLockReason::NotEligible;
		}
		if (In.bCaptureStartInit && In.DistanceCm >= S.StartPreLockMinDistCm)
		{
			return EPreLockReason::CaptureStart;
		}
		if (!In.bInFrustum || !In.bRecentlyRendered)
		{
			return EPreLockReason::OffScreenOrOccluded;
		}
		if (In.bTemporalAgree && In.EngineLod >= 0 && In.CoarsestLod >= 0 && In.EngineLod >= In.CoarsestLod)
		{
			return EPreLockReason::AlreadyAtCoarsest;
		}
		if (In.DistanceCm >= S.PreLockMinDistCm && In.BoxPct < S.PreLockMaxBoxPct)
		{
			return EPreLockReason::FarDistance;
		}
		return EPreLockReason::NotEligible;
	}

	inline bool IsSpacingClear(float DistBetweenCm, float MinSpacingCm)
	{
		return MinSpacingCm <= 0.0f || DistBetweenCm >= MinSpacingCm;
	}

	inline bool IsInAheadCone(float ForwardDot, const FSettings& S)
	{
		return ForwardDot >= S.AheadMinForwardDot;
	}

	inline bool CanPreLockInPool(int CurrentPoolCount, int CurrentBehindOrSideCount, bool bInAheadCone, const FSettings& S)
	{
		if (CurrentPoolCount >= S.MaxPreLocked)
		{
			return false;
		}
		if (!bInAheadCone && CurrentBehindOrSideCount >= S.MaxBehindOrSidePreLocked)
		{
			return false;
		}
		return true;
	}

	inline bool ShouldEvictPreLockEntry(bool bInFrustum, bool bRecentlyRendered, bool bBehind, float DistanceCm, const FSettings& S)
	{
		return (!bInFrustum || !bRecentlyRendered)
			&& (DistanceCm > S.PreLockMaxDistCm + 1500.0f || (bBehind && DistanceCm > S.BehindEvictDistCm));
	}

	struct FPromoteInput
	{
		bool bBlacklisted = false;
		int FramesSinceCooldown = 100000;
		bool bHasMotion = false;
		float MoveSpeedCmPerS = 0.0f;
		float AbsYawRateDegPerS = 0.0f;
		bool bForceTrigger = false;
		bool bBoundsCentreInFront = false;
		float HorizontalInsetDeg = -180.0f;
		bool bInFrustum = false;
		bool bRecentlyRendered = false;
		float DistanceCm = 0.0f;
		int EngineLod = -1;
		int CoarsestLod = -1;
		bool bTemporalAgree = false;
		int EngineTriangles = 0;
		int CoarsestTriangles = 0;
		float BoxPct = 0.0f;
		bool bCensusActive = false;
		bool bHasCensusSample = false;
		int CensusAgeFrames = -1;
		int CensusWindowFrames = 0;
		float CensusDrawnPct = -1.0f;
		bool bCensusExcludedZero = false;
		bool bWasOffScreen = false;
		bool bWasPreLocked = false;
	};

	inline const char* EvaluatePromoteRefusal(const FPromoteInput& In, const FSettings& S)
	{
		if (In.bBlacklisted)
		{
			return "hidden_blacklisted";
		}
		if (In.FramesSinceCooldown < S.CooldownFrames)
		{
			return "cooldown";
		}
		if (!In.bForceTrigger)
		{
			const bool bMoving = In.bHasMotion
				&& (In.MoveSpeedCmPerS >= S.MinMoveSpeedCmPerS || In.AbsYawRateDegPerS >= S.MinYawRateDegPerS);
			if (!bMoving)
			{
				return "camera_still";
			}
		}
		if (!In.bBoundsCentreInFront || In.HorizontalInsetDeg < S.FovInsetDeg)
		{
			return "not_in_view";
		}
		if (!In.bInFrustum || !In.bRecentlyRendered)
		{
			return "not_rendered";
		}
		if (In.DistanceCm < S.MinDistCm || In.DistanceCm > S.MaxDistCm)
		{
			return "distance";
		}
		if (In.EngineLod < 0 || In.CoarsestLod < 0 || In.EngineLod >= In.CoarsestLod || !In.bTemporalAgree)
		{
			return "engine_at_coarsest_or_dither";
		}
		if (In.CoarsestTriangles <= 0 || In.EngineTriangles <= 0
			|| (long long)In.CoarsestTriangles * S.EngineStepTriangleRatio > (long long)In.EngineTriangles)
		{
			return "no_contrast";
		}
		if (In.BoxPct < S.MinBoxPct || In.BoxPct > S.MaxBoxPct)
		{
			return "box_size";
		}
		if (In.bCensusActive)
		{
			const int EffectiveMaxAge = In.CensusWindowFrames > S.CensusMaxAgeFrames
				? In.CensusWindowFrames : S.CensusMaxAgeFrames;
			const bool bUsableSample = In.bHasCensusSample && In.CensusAgeFrames >= 0 && In.CensusAgeFrames <= EffectiveMaxAge;
			if (bUsableSample)
			{
				if (In.bCensusExcludedZero || In.CensusDrawnPct < S.MinCensusPct || In.CensusDrawnPct > S.MaxCensusPct)
				{
					return "census_not_visible";
				}
			}
			else if (!In.bWasOffScreen && !In.bWasPreLocked)
			{
				return "census_not_visible";
			}
		}
		return nullptr;
	}

	inline float ComputeRankScore(float CensusDrawnPct, float BoxPct)
	{
		if (CensusDrawnPct > 0.0f)
		{
			return CensusDrawnPct > 50.0f ? 50.0f : CensusDrawnPct;
		}
		return BoxPct > 50.0f ? 50.0f : (BoxPct > 0.0f ? BoxPct : 0.0f);
	}

	struct FActiveState
	{
		bool bHeld = true;
		bool bPopped = false;
		bool bAborted = false;
		int HeldLod = -1;
		int FinestLod = 0;
		int VisibleHeldFrames = 0;
		int ZeroPxCentreInViewFrames = 0;
		int LastMeasuredPx = -1;
		bool bAnyMaskSampleReceived = false;
	};

	inline void StepActiveMeasuredPixels(FActiveState& State, int MeasuredPx, bool bBoundsCentreInView, const FSettings& S)
	{
		if (!State.bHeld || State.bPopped || State.bAborted)
		{
			return;
		}
		if (MeasuredPx < 0)
		{
			return;
		}
		State.bAnyMaskSampleReceived = true;
		State.LastMeasuredPx = MeasuredPx;
		if (MeasuredPx >= S.LabelMinPx)
		{
			++State.VisibleHeldFrames;
			State.ZeroPxCentreInViewFrames = 0;
		}
		else if (MeasuredPx == 0)
		{
			if (bBoundsCentreInView)
			{
				++State.ZeroPxCentreInViewFrames;
			}
		}
		else
		{
			State.ZeroPxCentreInViewFrames = 0;
		}
	}

	struct FActiveTickInput
	{
		bool bOnScreen = false;
		bool bTemporalAgree = false;
		bool bMaskAvailable = true;
	};

	inline EActiveAction DecideActiveTick(FActiveState& State, const FActiveTickInput& In, const FSettings& S)
	{
		if (!State.bHeld || State.bPopped || State.bAborted)
		{
			return EActiveAction::KeepHolding;
		}
		if (!In.bOnScreen)
		{
			State.bHeld = false;
			State.bAborted = true;
			return EActiveAction::AbortOutOfView;
		}
		if (State.ZeroPxCentreInViewFrames >= S.HiddenZeroLimit)
		{
			State.bHeld = false;
			State.bAborted = true;
			return EActiveAction::AbortHiddenBlacklist;
		}
		if (!In.bMaskAvailable)
		{
			++State.VisibleHeldFrames;
		}
		const bool bMaskReadyForPop = !In.bMaskAvailable || (State.LastMeasuredPx >= S.LabelMinPx);
		if (State.VisibleHeldFrames >= S.HoldFrames && bMaskReadyForPop && In.bTemporalAgree)
		{
			State.bHeld = false;
			State.bPopped = true;
			return EActiveAction::PopToFinest;
		}
		return EActiveAction::KeepHolding;
	}

	inline bool ShouldReleasePostPop(bool bOnScreen, int EngineLod, int ForcedFinestLod, bool bTemporalAgree)
	{
		if (!bOnScreen)
		{
			return true;
		}
		return bTemporalAgree && EngineLod >= 0 && EngineLod == ForcedFinestLod;
	}

	inline bool ShouldMarkUnseen(bool bHeld, int MeasuredPx, int LabelMinPx)
	{
		if (!bHeld || LabelMinPx <= 0)
		{
			return false;
		}
		return MeasuredPx < LabelMinPx;
	}

	enum class EWorldTickAction : unsigned char
	{
		IgnoreOtherWorld = 0,
		TickOwnSession = 1,
		PruneStaleSession = 2
	};

	inline EWorldTickAction DecideWorldSessionTick(bool bSessionActive, bool bSessionWorldValid, bool bCallingWorldMatches)
	{
		if (!bSessionActive)
		{
			return EWorldTickAction::IgnoreOtherWorld;
		}
		if (!bSessionWorldValid)
		{
			return EWorldTickAction::PruneStaleSession;
		}
		return bCallingWorldMatches ? EWorldTickAction::TickOwnSession : EWorldTickAction::IgnoreOtherWorld;
	}

	inline bool ShouldEndSessionOnTeardown(bool bSessionActive, bool bSessionWorldValid, bool bTeardownWorldMatches)
	{
		if (!bSessionActive)
		{
			return false;
		}
		return !bSessionWorldValid || bTeardownWorldMatches;
	}
}
