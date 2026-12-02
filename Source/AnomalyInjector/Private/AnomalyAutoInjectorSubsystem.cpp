#include "AnomalyAutoInjectorSubsystem.h"
#include "Compat/AnomalyCapabilities.h"
#include "Compat/AnomalyEngineCompat.h"
#if __has_include("Stats/LightweightStats.h")
#include "Stats/LightweightStats.h"
#endif
#include "Stats/Stats.h"
#if __has_include("Stats/StatsSystemTypes.h")
#include "Stats/StatsSystemTypes.h"
#endif
#include "Subsystems/SubsystemCollection.h"
#include "AnomalyCensusProvider.h"
#include "AnomalyInjectorLog.h"
#include "AnomalyInjectorSubsystem.h"
#include "AnomalySelectorSubsystem.h"
#include "AnomalyViewport.h"
#include "AnomalyTargeting.h"
#include "AnomalyTexCorrupt.h"
#include "Anomalies/TexCorruptPure.h"
#include "AnomalyTargetPolicy.h"
#include "AnomalyDefaults.h"
#include "AnomalyLod.h"
#include "AnomalyTerrain.h"
#include "AnomalyTerrainRule.h"
#if ANOMALY_ENGINE_425
#include "AnomalyLodNatural425.h"
#endif
#include "Components/MeshComponent.h"
#include "Components/LightComponent.h"
#include "EngineUtils.h"

#include "Misc/Crc.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/Canvas.h"
#include "Debug/DebugDrawService.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "CoreGlobals.h"

namespace
{
	const FName GAutoPool[] =
	{
		FName(TEXT("blinking")),
		FName(TEXT("missing_texture")),
		FName(TEXT("corrupted_texture")),
		FName(TEXT("lod_popping")),
		FName(TEXT("camera_clipping")),
		FName(TEXT("stuck_low_mip")),
		FName(TEXT("uv_corruption")),
		FName(TEXT("normal_corruption")),
		FName(TEXT("lighting_mismatch")),
		FName(TEXT("lod_corruption")),
	};
	constexpr int32 GNumAutoPool = UE_ARRAY_COUNT(GAutoPool);
	static_assert(GNumAutoPool == UAnomalyAutoInjectorSubsystem::NumPoolKeys, "pool size must match the keybind count");

	const FName GAutoPoolDefaultEnabled[] =
	{
		FName(TEXT("blinking")),
		FName(TEXT("missing_texture")),
		FName(TEXT("corrupted_texture")),
		FName(TEXT("lod_popping")),
	};

	UAnomalyInjectorSubsystem* ResolveInjector(UWorld* World)
	{
		return World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	}

	bool IsSessionGlobalId(UAnomalyInjectorSubsystem* Injector, const FName& Id)
	{
		if (!Injector)
		{
			return false;
		}
		for (const FAnomalyCatalogEntry& Entry : Injector->GetAnomalyCatalog())
		{
			if (Entry.Id == Id)
			{
				return Entry.Scope == EAnomalyScope::Global;
			}
		}
		return false;
	}

	FString FingerprintNames(const TArray<FString>& Names)
	{
		TArray<FString> Sorted = Names;
		Sorted.Sort([](const FString& A, const FString& B) { return A.Compare(B, ESearchCase::CaseSensitive) < 0; });
		const FString Joined = FString::Join(Sorted, TEXT("\n"));
		const FTCHARToUTF8 Utf8(*Joined);
		const uint32 Crc = FCrc::MemCrc32(Utf8.Get(), Utf8.Length(), 0);
		return FString::Printf(TEXT("%d:%08x"), Names.Num(), Crc);
	}

	FString JoinIds(const TArray<FName>& Ids)
	{
		if (Ids.Num() == 0)
		{
			return FString(TEXT("-"));
		}
		TArray<FString> Names;
		Names.Reserve(Ids.Num());
		for (const FName& Id : Ids)
		{
			Names.Add(Id.ToString());
		}
		return FString::Join(Names, TEXT(","));
	}
}


void UAnomalyAutoInjectorSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	KeyPool[0] = EKeys::One;
	KeyPool[1] = EKeys::Two;
	KeyPool[2] = EKeys::Three;
	KeyPool[3] = EKeys::Four;
	KeyPool[4] = EKeys::Five;
	KeyPool[5] = EKeys::Six;
	KeyPool[6] = EKeys::Seven;
	KeyPool[7] = EKeys::Eight;
	KeyPool[8] = EKeys::Nine;
	KeyRun     = EKeys::J;
	KeyReseed  = EKeys::K;

	Seed = static_cast<int32>(FPlatformTime::Cycles());
	Stream.Initialize(Seed);

	for (const FName& Id : GAutoPoolDefaultEnabled)
	{

#if ANOMALY_ENGINE_425
		if (!AnomalyCompat::SupportsAnomaly(Id)) { continue; }
#endif
		if (AnomalyDefaults::IsAnomalyDisabled(Id)) { continue; }
		EnabledIds.Add(Id);
	}

	UE_LOG(LogAnomaly, Log,
		TEXT("AutoInjector subsystem initialized for world '%s' (Enable OFF; IAI.Auto.Enable 1 to show the UI, IAI.Auto.Run 1 to fire). Default pool: %s."),
		*GetNameSafe(GetWorld()), *FString::Join(GetEnabledIds(), TEXT(", ")));

	{
		const UWorld* W = GetWorld();
		const TCHAR* Kind = !W ? TEXT("none") : W->WorldType == EWorldType::PIE ? TEXT("PIE") : W->WorldType == EWorldType::Game ? TEXT("Game") : TEXT("other");
		const IConsoleVariable* Vt = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VirtualTextures"));
		const IConsoleVariable* Nanite = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Nanite.ProjectEnabled"));
		UE_LOG(LogAnomaly, Display,
			TEXT("IAI-STARTUP world='%s' type=%s editor=%d nanite_policy=%s nanite_probe=%s virtual_textures=%d nanite_project=%d - ")
			TEXT("Nanite targets are refused unless IAI.Targets.AllowNanite is 1, and with no probe registered every target is ")
			TEXT("refused (fail closed); virtual-textured textures are refused by stuck_low_mip and the texture-corruption anomalies."),
			*GetNameSafe(W), Kind, GIsEditor ? 1 : 0, *AnomalyDefaults::DescribeAllowNaniteTargets(),
			AnomalyViewport::HasNaniteComponentProbe() ? TEXT("registered") : TEXT("MISSING"),
			Vt ? Vt->GetInt() : -1, Nanite ? Nanite->GetInt() : -1);
	}
}

void UAnomalyAutoInjectorSubsystem::Deinitialize()
{
#if ANOMALY_ENGINE_425
	if (bAutoOwnedNaturalLod)
	{
		AnomalyLodNatural425::EndSession();
		bAutoOwnedNaturalLod = false;
	}
#endif
	UnregisterHUD();
	LiveFires.Reset();
	Super::Deinitialize();
}


TStatId UAnomalyAutoInjectorSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UAnomalyAutoInjectorSubsystem, STATGROUP_Tickables);
}

void UAnomalyAutoInjectorSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (!bEnabled && !bRunning)
	{
		return;
	}

	if (bEnabled)
	{
		PollInput();
	}
	if (bRunning)
	{
		AdvanceTime(DeltaTime);
	}
}


void UAnomalyAutoInjectorSubsystem::SetEnabled(bool bInEnabled)
{
	if (bInEnabled == bEnabled)
	{
		UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Enable: already %s."), bInEnabled ? TEXT("ON") : TEXT("OFF"));
		return;
	}

	bEnabled = bInEnabled;
	if (bEnabled)
	{
		WarnOnCoexistence();
		RegisterHUD();
	}
	else
	{
		if (bRunning)
		{
			SetRunning(false);
		}
		UnregisterHUD();
		LastFireResult.Reset();
	}

	UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Enable -> %s."), bEnabled ? TEXT("ON") : TEXT("OFF"));
}

void UAnomalyAutoInjectorSubsystem::SetRunning(bool bInRunning)
{
	if (bInRunning == bRunning)
	{
		UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Run: already %s."), bInRunning ? TEXT("ON") : TEXT("OFF"));
		return;
	}
	if (bInRunning && !bEnabled)
	{
		UE_LOG(LogAnomaly, Warning, TEXT("IAI.Auto.Run: enable the auto-injector first (IAI.Auto.Enable 1)."));
		return;
	}

	bRunning = bInRunning;
	if (bRunning)
	{
		RevertAllLiveFires();
		WarnOnCoexistence();
		Stream.Initialize(Seed);
		DrawAttemptOrdinal = 0;
		TargetedModeCounters.Reset();
		FireTimer = Stream.FRandRange(IntervalMin, IntervalMax);
#if ANOMALY_ENGINE_425
		if (!AnomalyLodNatural425::IsSessionActive()
			&& EnabledIds.Contains(FName(TEXT("lod_popping")))
			&& AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LodNaturalMode) != 0)
		{
			AnomalyLodNatural425::BeginSession(GetWorld(), false);
			bAutoOwnedNaturalLod = AnomalyLodNatural425::IsSessionActive();
		}
#endif
		UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Run -> ON (seed %d, first fire in %.2fs)."), Seed, FireTimer);
	}
	else
	{
		const int32 Reverted = RevertAllLiveFires();
#if ANOMALY_ENGINE_425
		if (bAutoOwnedNaturalLod)
		{
			AnomalyLodNatural425::EndSession();
			bAutoOwnedNaturalLod = false;
		}
#endif
		UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Run -> OFF (reverted %d live fire(s))."), Reverted);
	}
}


void UAnomalyAutoInjectorSubsystem::AdvanceTime(float DeltaSeconds)
{
#if ANOMALY_ENGINE_425
	AnomalyLodNatural425::TickSession(GetWorld());
#endif
	ServiceReverts(DeltaSeconds);

#if ANOMALY_ENGINE_425
	if (EnabledIds.Num() == 1 && EnabledIds.Contains(FName(TEXT("lod_popping")))
		&& AnomalyLodNatural425::IsSessionActive() && !IsIdLive(FName(TEXT("lod_popping")))
		&& LiveFires.Num() < MaxConcurrent)
	{
		if (TryFireOnce())
		{
			FireTimer = Stream.FRandRange(IntervalMin, IntervalMax);
		}
		return;
	}
#endif

	FireTimer -= DeltaSeconds;
	if (FireTimer <= 0.0f)
	{
		TryFireOnce();
		FireTimer = Stream.FRandRange(IntervalMin, IntervalMax);
	}
}

bool UAnomalyAutoInjectorSubsystem::TryFireOnce()
{

	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = ResolveInjector(World);
	if (!World || !Injector)
	{
		return false;
	}

	if (LiveFires.Num() >= MaxConcurrent)
	{
		return false;
	}

	if (CensusQuery && !bCensusFirstFireResolved)
	{
		const bool bReady = CensusReady ? CensusReady() : true;
		if (!bReady)
		{
			if (CensusWaitTicksUsed < CensusWaitBudgetTicks)
			{
				++CensusWaitTicksUsed;
				UE_LOG(LogAnomaly, Verbose,
					TEXT("Auto.Fire: WaitCensus DEFERRING the first fire (%d/%d ticks) - census cycle 1 ")
					TEXT("has not completed, so no verdict exists to select on yet."),
					CensusWaitTicksUsed, CensusWaitBudgetTicks);
				return false;
			}
			UE_LOG(LogAnomaly, Warning,
				TEXT("Auto.Fire: WaitCensus BUDGET EXHAUSTED - %d tick(s) elapsed without a completed ")
				TEXT("census cycle. Firing on the BOUNDS path this once rather than stalling the run ")
				TEXT("forever. This is the loud path, not the quiet one: a run that reaches here has a ")
				TEXT("census that is not cycling, and that is worth investigating before its numbers are ")
				TEXT("read."),
				CensusWaitBudgetTicks);
		}
		bCensusFirstFireResolved = true;
	}

	TArray<FName> Eligible;
	Eligible.Reserve(GNumAutoPool);
	TArray<FName> ExcludedIds;
	TArray<FAnomalyPartnerExclusion> ExcludedWhy;
	for (const FName& Id : GAutoPool)
	{
#if ANOMALY_ENGINE_425
		if (!AnomalyCompat::SupportsAnomaly(Id)) { continue; }
#endif
		if (!EnabledIds.Contains(Id) || IsIdLive(Id))
		{
			continue;
		}
		if (IsSessionGlobalId(Injector, Id))
		{
			continue;
		}
		const FAnomalyPartnerExclusion Excl = Injector->EvaluatePartnerExclusion(Id);
		if (Excl.bExcluded)
		{
			ExcludedIds.Add(Id);
			ExcludedWhy.Add(Excl);
			continue;
		}
		Eligible.Add(Id);
	}
	if (Eligible.Num() == 0 && ExcludedIds.Num() == 0)
	{
		return false;
	}

	const int32 Attempt = ++DrawAttemptOrdinal;
	const FString AttemptText = FString::FromInt(Attempt);
	for (int32 k = 0; k < ExcludedIds.Num(); ++k)
	{
		Injector->NoteExclusion(ExcludedIds[k], ExcludedWhy[k], AttemptText);
	}
	TArray<FString> EligibleNames;
	EligibleNames.Reserve(Eligible.Num());
	for (const FName& E : Eligible)
	{
		EligibleNames.Add(E.ToString());
	}
	const FString EligibleFp = FingerprintNames(EligibleNames);
	const FString ExcludedText = JoinIds(ExcludedIds);
	const uint32 SeedBefore = (uint32)Stream.GetCurrentSeed();
	auto LogDraw = [&](const FString& IdText, const FString& TargetText, const FString& CandidatesText,
		const FString& HoldText, const FString& ModeText, const TCHAR* Result)
	{
		UE_LOG(LogAnomaly, Log,
			TEXT("Auto.Draw attempt=%d seed_before=%u id=%s eligible=%s excluded=%s target=%s candidates=%s hold=%s ")
			TEXT("mode=%s seed_after=%u result=%s"),
			Attempt, SeedBefore, *IdText, *EligibleFp, *ExcludedText, *TargetText, *CandidatesText, *HoldText, *ModeText,
			(uint32)Stream.GetCurrentSeed(), Result);
	};
	const FString Dash(TEXT("-"));

	if (Eligible.Num() == 0)
	{
		LastFireResult = FString::Printf(TEXT("all excluded (%s): partner live"), *ExcludedText);
		LogDraw(Dash, Dash, Dash, Dash, Dash, TEXT("all_excluded"));
		return false;
	}

	TArray<TWeakObjectPtr<AActor>> Visible = AnomalyViewport::GetVisibleRenderableActors(World);
	const bool bHasNaturalLod =
#if ANOMALY_ENGINE_425
		Eligible.Contains(FName(TEXT("lod_popping"))) && AnomalyLodNatural425::IsSessionActive()
		&& AnomalyLodNatural425::HasReadyCandidate(World);
#else
		false;
#endif
	if (Visible.Num() == 0 && !bHasNaturalLod)
	{
		LogDraw(Dash, Dash, Dash, Dash, Dash, TEXT("no_visible"));
		{
			const double Now = FPlatformTime::Seconds();
			if (Now - LastNoVisibleLogSeconds >= 10.0)
			{
				LastNoVisibleLogSeconds = Now;
				UE_LOG(LogAnomaly, Warning,
					TEXT("Auto.Fire: no visible candidate this round - every renderable actor in view was removed by the ")
					TEXT("screen-coverage cull (IAI.SetMinScreenCoverage, now %.2f%% of the viewport) or the poll radius ")
					TEXT("(IAI.SetPollRadius, now %.0f cm), or none is in view. Nothing can fire until one passes."),
					AnomalyViewport::GetMinScreenCoveragePct(), AnomalyViewport::GetPollRadius());
			}
			for (const FName& NoVisId : Eligible)
			{
				NoteYieldRound(NoVisId, TEXT("auto-pool"), false, TMap<FString, int32>{ { TEXT("no_visible_candidate"), 1 } });
			}
		}
		return false;
	}
	Visible.Sort([](const TWeakObjectPtr<AActor>& A, const TWeakObjectPtr<AActor>& B)
	{
		const AActor* AA = A.Get();
		const AActor* BB = B.Get();
		if (!AA) { return false; }
		if (!BB) { return true; }
		return AA->GetName() < BB->GetName();
	});

	TArray<AActor*> Candidates;
	Candidates.Reserve(Visible.Num());
	int32 CensusConsulted = 0;
	int32 CensusFallback = 0;
	int32 CensusExcluded = 0;
	int32 CensusEligible = 0;
	int32 CensusExpired = 0;
	int32 CensusUnseen = 0;
	int32 CensusWindow = -1;
	int32 NaniteRefused = 0;
	int32 LiveOrGone = 0;
	TMap<FString, int32> RoundReasons;
	auto CandidateCount = [&](int32 IdIndex) -> int32
	{
		const FName DrawnId = Eligible.IsValidIndex(IdIndex) ? Eligible[IdIndex] : NAME_None;
		const bool bTexCorruptId = AnomalyTexCorrupt::IsTexCorruptId(DrawnId);
#if ANOMALY_ENGINE_425
		if (DrawnId == FName(TEXT("lod_popping")) && AnomalyLodNatural425::IsSessionActive())
		{
			TArray<AActor*> NaturalActors;
			AnomalyLodNatural425::CollectPromotableActors(World, NaturalActors);
			for (AActor* Actor : NaturalActors)
			{
				if (Actor && !IsActorLive(Actor))
				{
					Candidates.Add(Actor);
				}
			}
			return Candidates.Num();
		}
#endif
        if (DrawnId == FName(TEXT("lighting_mismatch")))
        {
            for (TActorIterator<AActor> It(World); It; ++It)
            {
                TInlineComponentArray<ULightComponent*> Lights(*It);
                bool AffectsVisible = false, ReceiversAvailable = true;
                for (ULightComponent* Light : Lights)
                {
                    if (!Light->GetVisibleFlag() || Light->Intensity <= 0) { continue; }
                    for (const auto& Weak : Visible)
                    {
                        if (!Weak.IsValid()) { continue; }
                        TInlineComponentArray<UPrimitiveComponent*> Prims(Weak.Get());
                        for (UPrimitiveComponent* Prim : Prims)
                        {
                            const bool Affected=AnomalyViewport::IsRenderableComponent(Prim) && Light->AffectsPrimitive(Prim);
                            AffectsVisible |= Affected;
#if ANOMALY_ENGINE_425
                            if (Affected && CensusQuery)
                            {
                                const auto Opinion=CensusQuery(Weak.Get());
                                const FString Reason=Opinion.Reason;
                                ReceiversAvailable &= Reason!=TEXT("private_unavailable") && Reason!=TEXT("private_unmeasured");
                            }
#endif
                        }
                    }
                }
                if (AffectsVisible && ReceiversAvailable && !IsActorLive(*It)) { Candidates.Add(*It); }
            }
            Candidates.Sort([](const AActor& A,const AActor& B) { return A.GetName() < B.GetName(); });
            return Candidates.Num();
        }

		for (const TWeakObjectPtr<AActor>& Weak : Visible)
		{
			AActor* Actor = Weak.Get();
			if (!Actor || IsActorLive(Actor))
			{
				++LiveOrGone;
				continue;
			}

			if (AnomalyViewport::RefuseNaniteTarget(Actor, TEXT("auto_pool")))
			{
				++NaniteRefused;
				continue;
			}

            if (DrawnId == FName(TEXT("lod_corruption")))
            {
                TInlineComponentArray<UMeshComponent*> Meshes(Actor);
                bool Multiple = false;
                for (UMeshComponent* Mesh : Meshes) { Multiple |= AnomalyLod::HasMultipleLods(Mesh); }
                if (!Multiple) { RoundReasons.FindOrAdd(TEXT("single_lod")) += 1; continue; }
            }

            if (DrawnId == FName(TEXT("blinking")))
            {
                const AnomalyTerrain::FTerrainVerdict Terrain = AnomalyTerrain::Classify(Actor);
                if (Terrain.bRefuseBlink)
                {
                    RoundReasons.FindOrAdd(AnomalyTerrain::UnlabelableReason()) += 1;
                    continue;
                }
            }

			if (CensusQuery)
			{
				const FAnomalyCensusOpinion Opinion = CensusQuery(Actor);
				if (Opinion.Decision != EAnomalyCensusDecision::NoOpinion)
				{
					++CensusConsulted;
					CensusWindow = Opinion.WindowTicks;
					UE_LOG(LogAnomaly, Verbose,
						TEXT("Auto.Fire: CENSUS '%s' -> %s (reason=%s ageTicks=%d drawnPct=%.3f)"),
						*Actor->GetName(), LexToStringAnomalyCensusDecision(Opinion.Decision),
						Opinion.Reason, Opinion.AgeTicks, Opinion.DrawnPct);

					bool bReadmitTerrainBlink = false;
					if (Opinion.Decision == EAnomalyCensusDecision::ExcludedAboveCeiling && DrawnId == FName(TEXT("blinking")))
					{
						const AnomalyTerrain::FTerrainVerdict Terrain = AnomalyTerrain::Classify(Actor);
						const float Ceiling = AnomalyDefaults::GetBlinkTerrainCeilingPct();
						bReadmitTerrainBlink = AnomalyTerrainRule::ReadmitAboveCeiling(true, true, Terrain.bTerrain, Opinion.DrawnPct, Ceiling);
					}

					if (!bReadmitTerrainBlink && (Opinion.Decision == EAnomalyCensusDecision::ExcludedZero
						|| Opinion.Decision == EAnomalyCensusDecision::ExcludedBelowFloor
						|| Opinion.Decision == EAnomalyCensusDecision::ExcludedAboveCeiling
						|| Opinion.Decision == EAnomalyCensusDecision::ExcludedTranslucent))
					{
						++CensusExcluded;
						continue;
					}
					if (Opinion.Decision == EAnomalyCensusDecision::Eligible)
					{
						++CensusEligible;
					}
					if (Opinion.Decision == EAnomalyCensusDecision::FallbackBounds)
					{
						++CensusFallback;
						if (Opinion.bExpired)
						{
							++CensusExpired;
						}
						if (Opinion.bUnseen)
						{
							++CensusUnseen;
						}
					}
				}
			}

			if (bTexCorruptId)
			{
				FString Why;
				if (!AnomalyTexCorrupt::IsEligibleTarget(World, DrawnId, Actor, Why))
				{
					RoundReasons.FindOrAdd(Why.IsEmpty() ? FString(TEXT("refused")) : Why) += 1;
					continue;
				}
			}

			Candidates.Add(Actor);
		}

		if (CensusQuery && CensusConsulted > 0)
		{
			const bool bAllFallback = (CensusFallback == CensusConsulted);

			UE_LOG(LogAnomaly, Log,
				TEXT("Auto.Fire: census consulted=%d eligible=%d excluded=%d fallback=%d expired=%d unseen=%d ")
				TEXT("(window=%d ticks) - fallback is the BOUNDS path deciding this candidate, not the census; ")
				TEXT("expired and unseen are its two silent shapes and are counted here so a partial fallback ")
				TEXT("cannot hide behind an all-fallback warning that never fires."),
				CensusConsulted, CensusEligible, CensusExcluded, CensusFallback, CensusExpired, CensusUnseen,
				CensusWindow);

			if (bAllFallback)
			{
				UE_LOG(LogAnomaly, Warning,
					TEXT("Auto.Fire: CENSUS ALL-FALLBACK - every one of %d consulted candidate(s) was ")
					TEXT("not_yet_measured or EXPIRED, so this fire was decided entirely by the BOUNDS path ")
					TEXT("and the census contributed nothing to it. The fire is still valid; what is not ")
					TEXT("valid is reading it as evidence the census selected anything. Report this count ")
					TEXT("rather than re-running to a green."),
					CensusConsulted);
			}
			if (CensusFireReport)
			{
				CensusFireReport(CensusConsulted, CensusFallback, CensusUnseen);
			}
		}
		return Candidates.Num();
	};

	TArray<FString> Modes;
	auto ModeCount = [&](int32 IdIndex) -> int32
	{
		if (!AnomalyTexCorrupt::IsTexCorruptId(Eligible[IdIndex]))
		{
			return -1;
		}
		Modes = AnomalyTexCorrupt::GetAutoDrawModes(Eligible[IdIndex]);
		return Modes.Num();
	};

	const TexCorruptPure::FDrawAttemptResult Draw =
		TexCorruptPure::DrawAttempt(Stream, Eligible.Num(), CandidateCount, ModeCount, HoldMin, HoldMax);
	const FName Id = Eligible.IsValidIndex(Draw.IdIndex) ? Eligible[Draw.IdIndex] : NAME_None;

	TArray<FString> CandidateNames;
	CandidateNames.Reserve(Candidates.Num());
	for (const AActor* C : Candidates)
	{
		CandidateNames.Add(C->GetName());
	}
	const FString CandidatesFp = FingerprintNames(CandidateNames);

	if (NaniteRefused > 0)
	{
		RoundReasons.FindOrAdd(UTF8_TO_TCHAR(AnomalyTargetPolicy::DescribeNaniteReason())) += NaniteRefused;
	}
	if (CensusExcluded > 0)
	{
		RoundReasons.FindOrAdd(TEXT("census_excluded")) += CensusExcluded;
	}
	if (Draw.Outcome != TexCorruptPure::EDrawOutcome::Drawn)
	{
		if (Draw.Outcome == TexCorruptPure::EDrawOutcome::NoCandidates && !Id.IsNone())
		{
			if (LiveOrGone > 0)
			{
				RoundReasons.FindOrAdd(TEXT("already_live")) += LiveOrGone;
			}
			NoteYieldRound(Id, TEXT("auto-pool"), false, RoundReasons);
		}
		if (Draw.Outcome == TexCorruptPure::EDrawOutcome::NoCandidates && NaniteRefused > 0)
		{
			UE_LOG(LogAnomaly, Log,
				TEXT("Auto.Fire: no candidate left after %d Nanite target(s) were refused as nanite_unmaskable - firing ")
				TEXT("nothing this tick (setting %s)."),
				NaniteRefused, *AnomalyDefaults::DescribeAllowNaniteTargets());
		}
		if (NaniteRefused > 0)
		{
			UE_LOG(LogAnomaly, Log,
				TEXT("Auto.Fire: no candidate left after %d Nanite target(s) were refused as nanite_unmaskable - firing ")
				TEXT("nothing this tick (setting %s)."),
				NaniteRefused, *AnomalyDefaults::DescribeAllowNaniteTargets());
		}
		if (CensusQuery && CensusExcluded > 0)
		{
			UE_LOG(LogAnomaly, Log,
				TEXT("Auto.Fire: no candidate survived the census (%d consulted, %d excluded, %d fallback) ")
				TEXT("- firing nothing this tick. An empty selection here is the census REFUSING, which is ")
				TEXT("the point of it, not a failure to find work."),
				CensusConsulted, CensusExcluded, CensusFallback);
		}
		LogDraw(Id.ToString(), Dash, CandidatesFp, Dash, Dash, TEXT("no_candidates"));
		return false;
	}

	AActor* Target = Candidates[Draw.TargetIndex];
	const float Hold = Draw.Hold;

	const FString TargetName = Target->GetName();
	const FString Token = FString(TEXT("=")) + TargetName;
	TArray<FString> ApplyArgs;
	ApplyArgs.Add(Token);

	FString ModeLog = Dash;
	if (Draw.bModeDrawn)
	{
		if (Modes.IsValidIndex(Draw.ModeIndex))
		{
			ApplyArgs.Add(Modes[Draw.ModeIndex]);
			ModeLog = Modes[Draw.ModeIndex];
		}
		else
		{
			ApplyArgs.Add(FString(TEXT("!none")));
			ModeLog = FString(TEXT("none"));
		}
	}
    if (Id == FName(TEXT("lod_corruption")))
    {
        TInlineComponentArray<UMeshComponent*> Meshes(Target);
        int32 Count=0,Minimum=MAX_int32;
        for (UMeshComponent* Mesh:Meshes) { if (AnomalyLod::HasMultipleLods(Mesh)) { ++Count; Minimum=FMath::Min(Minimum,AnomalyLod::GetWorstLod(Mesh)); } }
        UE_LOG(LogAnomaly,Log,TEXT("Auto.LodTarget target=%s eligible_components=%d min_lods=%d"),*TargetName,Count,Count?Minimum:0);
    }
	Injector->SetAutoPoolSelection(true);
	const bool bApplied = Injector->ApplyAnomaly(Id, ApplyArgs);
	Injector->SetAutoPoolSelection(false);
	LogDraw(Id.ToString(), TargetName, CandidatesFp, FString::Printf(TEXT("%.9g"), Hold), ModeLog,
		bApplied ? TEXT("applied") : TEXT("0 matched"));
	if (bApplied)
	{
		FAutoLiveFire Fire;
		Fire.Id = Id;
		Fire.Target = Target;
		Fire.TargetName = TargetName;
		Fire.SecondsRemaining = Hold;
		Fire.StartFrame = GFrameCounter;
		Fire.bProxyBlur = Id == FName(TEXT("stuck_low_mip")) && !Injector->DoesAnomalyUseRenderTruth(Id);
		LiveFires.Add(Fire);
		LastFireResult = FString::Printf(TEXT("fire %s on %s (hold %.1fs)"), *Id.ToString(), *TargetName, Hold);
	}
	else
	{
		LastFireResult = FString::Printf(TEXT("fire %s on %s: 0 matched (skipped)"), *Id.ToString(), *TargetName);
	}
	UE_LOG(LogAnomaly, Log, TEXT("Auto.Fire: '%s' on '%s' -> %s."),
		*Id.ToString(), *TargetName, bApplied ? TEXT("applied") : TEXT("0 matched"));
	if (!bApplied)
	{
		const FString Why = Injector->GetAnomalyLastRefusalReason(Id);
		RoundReasons.FindOrAdd(Why.IsEmpty() ? FString(TEXT("refused")) : Why) += 1;
	}
	NoteYieldRound(Id, TEXT("auto-pool"), bApplied, RoundReasons);
	return bApplied;
}

void UAnomalyAutoInjectorSubsystem::NoteYieldRound(FName Id, const TCHAR* Site, bool bApplied, const TMap<FString, int32>& Reasons)
{
	FAnomalyYieldTally& T = Yield.FindOrAdd(Id);
	if (bApplied)
	{
		T.Rounds = 0;
		T.Reasons.Reset();
		return;
	}
	++T.Rounds;
	for (const TPair<FString, int32>& R : Reasons)
	{
		T.Reasons.FindOrAdd(R.Key) += R.Value;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now - T.LastLineSeconds < 10.0)
	{
		return;
	}
	int32 Candidates = 0;
	TArray<TPair<FString, int32>> Sorted;
	for (const TPair<FString, int32>& R : T.Reasons)
	{
		Candidates += R.Value;
		Sorted.Emplace(R.Key, R.Value);
	}
	Sorted.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B)
	{
		return A.Value != B.Value ? A.Value > B.Value : A.Key < B.Key;
	});
	FString Text;
	for (const TPair<FString, int32>& R : Sorted)
	{
		Text += FString::Printf(TEXT("%s%s %d"), Text.IsEmpty() ? TEXT("") : TEXT(", "), *R.Key, R.Value);
	}
	LastFireResult = FString::Printf(TEXT("%s: 0 of %d candidates eligible - %s"), *Id.ToString(), Candidates,
		Text.IsEmpty() ? TEXT("no candidate") : *Text);
	UE_LOG(LogAnomaly, Warning,
		TEXT("Auto.Yield %s (%s, %d round(s) since the last line). Nothing of this type was applied; the line repeats at most ")
		TEXT("every 10 s while it stays at zero."),
		*LastFireResult, Site, T.Rounds);
	T.LastLineSeconds = Now;
	T.Rounds = 0;
	T.Reasons.Reset();
}

void UAnomalyAutoInjectorSubsystem::SetCensusProvider(FAnomalyCensusQueryFn InQuery,
	FAnomalyCensusReadyFn InReady, FAnomalyCensusFireReportFn InFireReport, int32 InWaitBudgetTicks)
{
	CensusQuery = MoveTemp(InQuery);
	CensusReady = MoveTemp(InReady);
	CensusFireReport = MoveTemp(InFireReport);
	CensusWaitBudgetTicks = FMath::Max(0, InWaitBudgetTicks);
	CensusWaitTicksUsed = 0;
	bCensusFirstFireResolved = false;

	UE_LOG(LogAnomaly, Log,
		TEXT("Auto: CENSUS PROVIDER REGISTERED - selection now consults measured drawn pixels before ")
		TEXT("the bounds path. WaitCensus budget %d tick(s) for the FIRST fire only; every later fire ")
		TEXT("consumes the rolling table and never defers."),
		CensusWaitBudgetTicks);
}

void UAnomalyAutoInjectorSubsystem::ClearCensusProvider()
{
	const bool bHad = (bool)CensusQuery;
	AnomalyCompat::ResetFunction(CensusQuery);
	AnomalyCompat::ResetFunction(CensusReady);
	AnomalyCompat::ResetFunction(CensusFireReport);
	CensusWaitTicksUsed = 0;
	bCensusFirstFireResolved = false;
	if (bHad)
	{
		UE_LOG(LogAnomaly, Log,
			TEXT("Auto: census provider CLEARED - selection is back on the bounds path, byte-identical ")
			TEXT("to a build without the census."));
	}
}

FAnomalyCensusOpinion UAnomalyAutoInjectorSubsystem::QueryCensusOpinion(const AActor* Actor) const
{
	if (!Actor || !CensusQuery)
	{
		return FAnomalyCensusOpinion();
	}
	return CensusQuery(Actor);
}

bool UAnomalyAutoInjectorSubsystem::TryFireSpecific(FName Id, const FString& ActorName, const TArray<FString>& ExtraArgs)
{
#if ANOMALY_ENGINE_425
	if (!AnomalyCompat::SupportsAnomaly(Id))
	{
		UE_LOG(LogAnomaly, Warning, TEXT("Auto admission %s: %s"), *Id.ToString(), AnomalyCompat::UnsupportedAnomalyReason());
		return false;
	}
#endif
	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = ResolveInjector(World);
	if (!World || !Injector)
	{
		return false;
	}

	if (Id.IsNone() || ActorName.IsEmpty())
	{
		return false;
	}

	if (LiveFires.Num() >= MaxConcurrent)
	{
		return false;
	}

	if (IsIdLive(Id))
	{
		return false;
	}

	const int32 Attempt = ++DrawAttemptOrdinal;
	{
		const FAnomalyPartnerExclusion Excl = Injector->EvaluatePartnerExclusion(Id);
		if (Excl.bExcluded)
		{
			Injector->NoteExclusion(Id, Excl, FString::FromInt(Attempt));
			LastFireResult = FString::Printf(TEXT("fire %s on %s: excluded (%s)"), *Id.ToString(), *ActorName, *Excl.Describe());
			UE_LOG(LogAnomaly, Log, TEXT("Auto.FireSpecific: '%s' on '%s' -> excluded (excluded_partner_live:%s)."),
				*Id.ToString(), *ActorName, *Excl.Describe());
			return false;
		}
	}

	AActor* Target = nullptr;
	const TArray<TWeakObjectPtr<AActor>> Matches = AnomalyTargeting::FindActorsMatching(World, FString(TEXT("=")) + ActorName);
	for (const TWeakObjectPtr<AActor>& Weak : Matches)
	{
		AActor* Actor = Weak.Get();
		if (Actor && !IsActorLive(Actor))
		{
			Target = Actor;
			break;
		}
	}
	if (!Target)
	{
		UE_LOG(LogAnomaly, Log, TEXT("Auto.FireSpecific: '%s' on '%s' -> 0 matched."), *Id.ToString(), *ActorName);
		NoteYieldRound(Id, TEXT("targeted"), false, TMap<FString, int32>{ { TEXT("no_match"), 1 } });
		LastFireResult = FString::Printf(TEXT("target %s: 0 matched (skipped)"), *ActorName);
		return false;
	}

	if (!IsSessionGlobalId(Injector, Id) && AnomalyViewport::RefuseNaniteTarget(Target, TEXT("targeted")))
	{
		LastFireResult = FString::Printf(TEXT("target %s: refused (%s)"), *ActorName,
			UTF8_TO_TCHAR(AnomalyTargetPolicy::DescribeNaniteReason()));
		UE_LOG(LogAnomaly, Warning, TEXT("Auto.FireSpecific: '%s' on '%s' -> refused, %s (setting %s)."),
			*Id.ToString(), *ActorName, UTF8_TO_TCHAR(AnomalyTargetPolicy::DescribeNaniteReason()),
			*AnomalyDefaults::DescribeAllowNaniteTargets());
		NoteYieldRound(Id, TEXT("targeted"), false,
			TMap<FString, int32>{ { UTF8_TO_TCHAR(AnomalyTargetPolicy::DescribeNaniteReason()), 1 } });
		return false;
	}

	const bool bTexCorrupt = AnomalyTexCorrupt::IsTexCorruptId(Id);
	TArray<FString> Modes;
	if (bTexCorrupt)
	{
		Modes = AnomalyTexCorrupt::GetAutoDrawModes(Id);
	}
	const bool bModeGiven = ExtraArgs.Num() >= 1 && !ExtraArgs[0].IsEmpty();
	const FString BenchLever = (bTexCorrupt && !bModeGiven) ? AnomalyTexCorrupt::TargetedNoModeBenchLever(Id) : FString();
	uint32 UnusedModeCounter = 0;
	uint32& ModeCounter = bTexCorrupt ? TargetedModeCounters.FindOrAdd(Id) : UnusedModeCounter;
	const TexCorruptPure::FTargetedAttemptResult Targeted = TexCorruptPure::TargetedAttempt(Stream, HoldMin, HoldMax,
		bModeGiven, bTexCorrupt ? Modes.Num() : -1, ModeCounter, !BenchLever.IsEmpty());
	const float Hold = Targeted.Hold;
	const FString TargetName = Target->GetName();
	const FString Token = FString(TEXT("=")) + TargetName;
	TArray<FString> ApplyArgs;
	ApplyArgs.Reserve(1 + ExtraArgs.Num());
	ApplyArgs.Add(Token);
	ApplyArgs.Append(ExtraArgs);
	if (Targeted.bBenchLever)
	{
		UE_LOG(LogAnomaly, Log, TEXT("Auto.FireSpecific: '%s' mode_source=bench_lever lever=%s (no mode argument; the bench lever ")
			TEXT("selects the mode, so no round-robin mode is inserted and the round-robin counter does not advance)"),
			*Id.ToString(), *BenchLever);
	}
	else if (Targeted.bRoundRobin)
	{
		const bool bHaveMode = Modes.IsValidIndex(Targeted.ModeIndex);
		if (bHaveMode)
		{
			if (ExtraArgs.Num() >= 1)
			{
				ApplyArgs[1] = Modes[Targeted.ModeIndex];
			}
			else
			{
				ApplyArgs.Add(Modes[Targeted.ModeIndex]);
			}
		}
		UE_LOG(LogAnomaly, Log, TEXT("Auto.FireSpecific: '%s' mode_source=round_robin mode=%s index=%d/%d"),
			*Id.ToString(), bHaveMode ? *Modes[Targeted.ModeIndex] : TEXT("none"), Targeted.ModeIndex, Targeted.NumModes);
	}
	else if (bTexCorrupt)
	{
		UE_LOG(LogAnomaly, Log, TEXT("Auto.FireSpecific: '%s' mode_source=argument mode=%s"), *Id.ToString(), *ExtraArgs[0]);
	}
	const bool bApplied = Injector->ApplyAnomaly(Id, ApplyArgs);
	if (bApplied)
	{
		FAutoLiveFire Fire;
		Fire.Id = Id;
		Fire.Target = Target;
		Fire.TargetName = TargetName;
		Fire.SecondsRemaining = Hold;
		Fire.StartFrame = GFrameCounter;
		Fire.bProxyBlur = Id == FName(TEXT("stuck_low_mip")) && !Injector->DoesAnomalyUseRenderTruth(Id);
		Fire.bWholeFrameExtent = IsSessionGlobalId(Injector, Id);
		LiveFires.Add(Fire);
		LastFireResult = FString::Printf(TEXT("fire %s on %s (targeted)"), *Id.ToString(), *TargetName);
	}
	else
	{
		LastFireResult = FString::Printf(TEXT("fire %s on %s: not applied"), *Id.ToString(), *TargetName);
	}
	UE_LOG(LogAnomaly, Log, TEXT("Auto.FireSpecific: '%s' on '%s' -> %s."),
		*Id.ToString(), *TargetName, bApplied ? TEXT("applied") : TEXT("not applied"));
	{
		const FString Why = bApplied ? FString() : Injector->GetAnomalyLastRefusalReason(Id);
		NoteYieldRound(Id, TEXT("targeted"), bApplied,
			TMap<FString, int32>{ { Why.IsEmpty() ? FString(TEXT("refused")) : Why, 1 } });
	}
	return bApplied;
}


TArray<FString> UAnomalyAutoInjectorSubsystem::GetPoolIds() const
{
	TArray<FString> Ids;
	for (const FName& Id:GAutoPool)
	{
#if ANOMALY_ENGINE_425
		if (!AnomalyCompat::SupportsAnomaly(Id)) { continue; }
#endif
		if (AnomalyDefaults::IsAnomalyDisabled(Id)) { continue; }
		Ids.Add(Id.ToString());
	}
	return Ids;
}

bool UAnomalyAutoInjectorSubsystem::SetAnomalyEnabled(FName Id, bool bInEnabled)
{
#if ANOMALY_ENGINE_425
	if (!AnomalyCompat::SupportsAnomaly(Id))
	{
		UE_LOG(LogAnomaly, Warning, TEXT("Auto admission %s: %s"), *Id.ToString(), AnomalyCompat::UnsupportedAnomalyReason());
		return false;
	}
#endif
	if (AnomalyDefaults::IsAnomalyDisabled(Id))
	{
		UE_LOG(LogAnomaly, Warning, TEXT("IAI.Auto.Pool: '%s' is disabled by config for this game."), *Id.ToString());
		return false;
	}
	bool bInPool = false;
	for (const FName& PoolId : GAutoPool)
	{
		if (PoolId == Id) { bInPool = true; break; }
	}
	if (!bInPool)
	{
		TArray<FString> PoolNames;
		PoolNames.Reserve(GNumAutoPool);
		for (const FName& PoolId : GAutoPool)
		{
			PoolNames.Add(PoolId.ToString());
		}
		UE_LOG(LogAnomaly, Warning,
			TEXT("IAI.Auto.Pool: '%s' is not a pool id (%s)."),
			*Id.ToString(), *FString::Join(PoolNames, TEXT("/")));
		return false;
	}

	if (bInEnabled) { EnabledIds.Add(Id); } else { EnabledIds.Remove(Id); }
	UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Pool: '%s' -> %s."), *Id.ToString(), bInEnabled ? TEXT("ON") : TEXT("OFF"));
	return true;
}

void UAnomalyAutoInjectorSubsystem::SetAllAnomaliesEnabled(bool bInEnabled)
{
	EnabledIds.Reset();
	if (bInEnabled)
	{
		for (const FName& Id : GAutoPool)
		{

#if ANOMALY_ENGINE_425
		if (!AnomalyCompat::SupportsAnomaly(Id)) { continue; }
#endif
		if (AnomalyDefaults::IsAnomalyDisabled(Id)) { continue; }
		EnabledIds.Add(Id);
		}
	}
	UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Pool all -> %s."), bInEnabled ? TEXT("ON") : TEXT("OFF"));
}

void UAnomalyAutoInjectorSubsystem::SetSeed(int32 InSeed)
{
	Seed = InSeed;
	Stream.Initialize(Seed);
	DrawAttemptOrdinal = 0;
	TargetedModeCounters.Reset();
	UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Seed -> %d."), Seed);
}

void UAnomalyAutoInjectorSubsystem::SetIntervalRange(float MinSeconds, float MaxSeconds)
{
	IntervalMin = FMath::Max(0.01f, MinSeconds);
	IntervalMax = FMath::Max(IntervalMin, MaxSeconds);
	UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Interval -> [%.2f, %.2f]s."), IntervalMin, IntervalMax);
}

void UAnomalyAutoInjectorSubsystem::SetHoldRange(float MinSeconds, float MaxSeconds)
{
	HoldMin = FMath::Max(0.01f, MinSeconds);
	HoldMax = FMath::Max(HoldMin, MaxSeconds);
	UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Hold -> [%.2f, %.2f]s."), HoldMin, HoldMax);
}

void UAnomalyAutoInjectorSubsystem::SetMaxConcurrent(int32 InMax)
{
	MaxConcurrent = FMath::Max(1, InMax);
	UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.MaxConcurrent -> %d."), MaxConcurrent);
}

void UAnomalyAutoInjectorSubsystem::SetPersist(bool bInPersist)
{
	bPersist = bInPersist;
	UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Persist -> %s (fires %s auto-revert)."),
		bPersist ? TEXT("ON") : TEXT("OFF"), bPersist ? TEXT("do NOT") : TEXT("do"));
}


TArray<FString> UAnomalyAutoInjectorSubsystem::GetEnabledIds() const
{
	TArray<FString> Result;
	for (const FName& Id : GAutoPool)
	{
		if (!AnomalyDefaults::IsAnomalyDisabled(Id) && EnabledIds.Contains(Id))
		{
			Result.Add(Id.ToString());
		}
	}
	return Result;
}

bool UAnomalyAutoInjectorSubsystem::IsAnomalyEnabled(FName Id) const
{
	return !AnomalyDefaults::IsAnomalyDisabled(Id) && EnabledIds.Contains(Id);
}

TArray<FString> UAnomalyAutoInjectorSubsystem::GetLiveFireSummaries() const
{
	TArray<FString> Result;
	Result.Reserve(LiveFires.Num());
	for (const FAutoLiveFire& Fire : LiveFires)
	{
		Result.Add(bPersist
			? FString::Printf(TEXT("%s %s persist"), *Fire.Id.ToString(), *Fire.TargetName)
			: FString::Printf(TEXT("%s %s %.1fs"), *Fire.Id.ToString(), *Fire.TargetName, Fire.SecondsRemaining));
	}
	return Result;
}

TArray<FAutoLiveFireInfo> UAnomalyAutoInjectorSubsystem::GetLiveFires() const
{
	TArray<FAutoLiveFireInfo> Result;
	Result.Reserve(LiveFires.Num());
	for (const FAutoLiveFire& Fire : LiveFires)
	{
		FAutoLiveFireInfo Info;
		Info.Id = Fire.Id;
		Info.Target = Fire.TargetName;
		Info.TargetActor = Fire.Target;
		Info.SecondsRemaining = Fire.SecondsRemaining;
		Info.StartFrame = Fire.StartFrame;
		Info.bWholeFrameExtent = Fire.bWholeFrameExtent;
		Info.bProxyBlur = Fire.bProxyBlur;
		Result.Add(Info);
	}
	return Result;
}

void UAnomalyAutoInjectorSubsystem::LogStatus() const
{
	UE_LOG(LogAnomaly, Log, TEXT("--- IAI.Auto.Status ---"));
	UE_LOG(LogAnomaly, Log, TEXT("  enable: %s | run: %s | seed: %d | persist: %s"),
		bEnabled ? TEXT("ON") : TEXT("OFF"), bRunning ? TEXT("ON") : TEXT("OFF"), Seed, bPersist ? TEXT("ON") : TEXT("OFF"));
	UE_LOG(LogAnomaly, Log, TEXT("  interval: [%.2f,%.2f]s | hold: [%.2f,%.2f]s | maxConcurrent: %d | nextFire: %.2fs"),
		IntervalMin, IntervalMax, HoldMin, HoldMax, MaxConcurrent, FireTimer);

	const TArray<FString> Enabled = GetEnabledIds();
	UE_LOG(LogAnomaly, Log, TEXT("  enabled pool (%d): %s"), Enabled.Num(),
		Enabled.Num() ? *FString::Join(Enabled, TEXT(", ")) : TEXT("(none)"));

	const TArray<FString> Live = GetLiveFireSummaries();
	UE_LOG(LogAnomaly, Log, TEXT("  live fires (%d):"), Live.Num());
	for (const FString& Line : Live)
	{
		UE_LOG(LogAnomaly, Log, TEXT("    %s"), *Line);
	}
	UE_LOG(LogAnomaly, Log, TEXT("--- %d live fire(s) ---"), Live.Num());
}


bool UAnomalyAutoInjectorSubsystem::SetKeyBinding(FName Action, FKey Key)
{
	if      (Action == FName(TEXT("pool1")))  { KeyPool[0] = Key; }
	else if (Action == FName(TEXT("pool2")))  { KeyPool[1] = Key; }
	else if (Action == FName(TEXT("pool3")))  { KeyPool[2] = Key; }
	else if (Action == FName(TEXT("pool4")))  { KeyPool[3] = Key; }
	else if (Action == FName(TEXT("pool5")))  { KeyPool[4] = Key; }
	else if (Action == FName(TEXT("pool6")))  { KeyPool[5] = Key; }
	else if (Action == FName(TEXT("pool7")))  { KeyPool[6] = Key; }
	else if (Action == FName(TEXT("pool8")))  { KeyPool[7] = Key; }
	else if (Action == FName(TEXT("pool9")))  { KeyPool[8] = Key; }
	else if (Action == FName(TEXT("run")))    { KeyRun = Key; }
	else if (Action == FName(TEXT("reseed"))) { KeyReseed = Key; }
	else
	{
		UE_LOG(LogAnomaly, Warning,
			TEXT("IAI.Auto.Bind: unknown action '%s' (use pool1/pool2/pool3/pool4/pool5/pool6/pool7/pool8/pool9/run/reseed)."), *Action.ToString());
		return false;
	}

	UE_LOG(LogAnomaly, Log, TEXT("IAI.Auto.Bind: '%s' -> '%s'."), *Action.ToString(), *Key.ToString());
	return true;
}


void UAnomalyAutoInjectorSubsystem::PollInput()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	APlayerController* PC = World->GetFirstPlayerController();
	if (!PC)
	{
		return;
	}

	for (int32 i = 0; i < NumPoolKeys; ++i)
	{
		if (KeyPool[i].IsValid() && PC->WasInputKeyJustPressed(KeyPool[i]))
		{
			SetAnomalyEnabled(GAutoPool[i], !IsAnomalyEnabled(GAutoPool[i]));
		}
	}
	if (KeyRun.IsValid()    && PC->WasInputKeyJustPressed(KeyRun))    { SetRunning(!bRunning); }
	if (KeyReseed.IsValid() && PC->WasInputKeyJustPressed(KeyReseed)) { SetSeed(static_cast<int32>(FPlatformTime::Cycles())); }
}

int32 UAnomalyAutoInjectorSubsystem::ServiceReverts(float DeltaSeconds)
{
	if (bPersist || LiveFires.Num() == 0)
	{
		return 0;
	}

	UAnomalyInjectorSubsystem* Injector = ResolveInjector(GetWorld());
	int32 Reverted = 0;
	for (int32 i = LiveFires.Num() - 1; i >= 0; --i)
	{
#if ANOMALY_ENGINE_425
		if (LiveFires[i].Id == FName(TEXT("lod_popping")) && AnomalyLodNatural425::IsSessionActive())
		{
			if (!Injector || !Injector->IsAnomalyActive(LiveFires[i].Id))
			{
				UE_LOG(LogAnomaly, Log, TEXT("Auto.Revert: '%s' on '%s' (natural pop finished)."),
					*LiveFires[i].Id.ToString(), *LiveFires[i].TargetName);
				LiveFires.RemoveAt(i);
				++Reverted;
			}
			continue;
		}
#endif
		LiveFires[i].SecondsRemaining -= DeltaSeconds;
		if (LiveFires[i].SecondsRemaining <= 0.0f)
		{
			if (Injector)
			{
				Injector->RevertAnomaly(LiveFires[i].Id);
			}
			UE_LOG(LogAnomaly, Log, TEXT("Auto.Revert: '%s' on '%s' (hold elapsed)."),
				*LiveFires[i].Id.ToString(), *LiveFires[i].TargetName);
			LiveFires.RemoveAt(i);
			++Reverted;
		}
	}
	return Reverted;
}

int32 UAnomalyAutoInjectorSubsystem::RevertAllLiveFires()
{
	UAnomalyInjectorSubsystem* Injector = ResolveInjector(GetWorld());
	const int32 Count = LiveFires.Num();
	for (const FAutoLiveFire& Fire : LiveFires)
	{
		if (Injector)
		{
			Injector->RevertAnomaly(Fire.Id);
		}
	}
	LiveFires.Reset();
	return Count;
}

void UAnomalyAutoInjectorSubsystem::WarnOnCoexistence() const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	if (const UAnomalySelectorSubsystem* Selector = World->GetSubsystem<UAnomalySelectorSubsystem>())
	{
		if (Selector->IsUIEnabled())
		{
			UE_LOG(LogAnomaly, Warning,
				TEXT("Auto-injector and the selector UI are BOTH enabled Ã¢â‚¬â€ UNSUPPORTED. Manual injection of a pool id "
				     "during an auto run will clobber via the injector's one-instance-per-id. Disable one (IAI.SelectorUI 0)."));
		}
	}

	if (UAnomalyInjectorSubsystem::IsViewportScopingEnabled(World))
	{
		UE_LOG(LogAnomaly, Warning,
			TEXT("IAI.SetViewportScoping is ON; the auto-injector is self-scoping (it draws from the renderable-visible "
			     "set), so its apply will REDUNDANTLY re-test visibility and may drop a target. Recommend IAI.SetViewportScoping 0."));
	}
}

bool UAnomalyAutoInjectorSubsystem::IsIdLive(FName Id) const
{
	for (const FAutoLiveFire& Fire : LiveFires)
	{
		if (Fire.Id == Id)
		{
			return true;
		}
	}
	return false;
}

bool UAnomalyAutoInjectorSubsystem::IsActorLive(const AActor* Actor) const
{
	for (const FAutoLiveFire& Fire : LiveFires)
	{
		if (Fire.Target.Get() == Actor)
		{
			return true;
		}
	}
	if (const UAnomalyInjectorSubsystem* Injector = ResolveInjector(GetWorld()))
	{
		return Injector->IsActorReserved(Actor);
	}
	return false;
}

void UAnomalyAutoInjectorSubsystem::RegisterHUD()
{
	if (DebugDrawHandle.IsValid())
	{
		return;
	}
	DebugDrawHandle = UDebugDrawService::Register(
		TEXT("Game"),
		FDebugDrawDelegate::CreateUObject(this, &UAnomalyAutoInjectorSubsystem::DrawHUD));
}

void UAnomalyAutoInjectorSubsystem::UnregisterHUD()
{
	if (DebugDrawHandle.IsValid())
	{
		UDebugDrawService::Unregister(DebugDrawHandle);
		DebugDrawHandle.Reset();
	}
}

void UAnomalyAutoInjectorSubsystem::DrawHUD(UCanvas* Canvas, APlayerController*  )
{
	if (!bEnabled || !Canvas || AnomalyViewport::AreOverlaysSuppressed())
	{
		return;
	}
	UFont* Font = GEngine ? GEngine->GetSmallFont() : nullptr;
	if (!Font)
	{
		return;
	}

	const float X = FMath::Max(50.0f, Canvas->SizeX - 460.0f);
	float Y = 80.0f;
	const float LineH = 16.0f;

	Canvas->SetDrawColor(FColor::White);
	Canvas->DrawText(Font, FString::Printf(TEXT("[IAI] Auto-Injector  Ã¢â‚¬â€  Run: %s   (1-9: types   J: run   K: reseed)"),
		bRunning ? TEXT("ON") : TEXT("OFF")), X, Y);
	Y += LineH * 1.5f;

	Canvas->SetDrawColor(FColor(180, 180, 180));
	Canvas->DrawText(Font, FString::Printf(TEXT("seed %d   interval [%.1f,%.1f]s   hold [%.1f,%.1f]s   max %d%s"),
		Seed, IntervalMin, IntervalMax, HoldMin, HoldMax, MaxConcurrent, bPersist ? TEXT("   PERSIST") : TEXT("")), X, Y);
	Y += LineH * 1.5f;

	Canvas->SetDrawColor(FColor::White);
	Canvas->DrawText(Font, TEXT("Types:"), X, Y);
	Y += LineH;
	for (int32 i = 0; i < GNumAutoPool; ++i)
	{
		const bool bOn = EnabledIds.Contains(GAutoPool[i]);
		Canvas->SetDrawColor(bOn ? FColor::Green : FColor(120, 120, 120));
		Canvas->DrawText(Font, FString::Printf(TEXT("  [%d] %s %s"),
			i + 1, bOn ? TEXT("[x]") : TEXT("[ ]"), *GAutoPool[i].ToString()), X, Y);
		Y += LineH;
	}

	Y += LineH * 0.5f;

	Canvas->SetDrawColor(FColor::White);
	Canvas->DrawText(Font, FString::Printf(TEXT("Live (%d/%d):"), LiveFires.Num(), MaxConcurrent), X, Y);
	Y += LineH;
	for (const FAutoLiveFire& Fire : LiveFires)
	{
		Canvas->SetDrawColor(FColor::Yellow);
		Canvas->DrawText(Font, bPersist
			? FString::Printf(TEXT("  %s -> %s  (persist)"), *Fire.Id.ToString(), *Fire.TargetName)
			: FString::Printf(TEXT("  %s -> %s  (%.1fs)"), *Fire.Id.ToString(), *Fire.TargetName, Fire.SecondsRemaining),
			X, Y);
		Y += LineH;
	}

	if (!LastFireResult.IsEmpty())
	{
		Y += LineH * 0.5f;
		Canvas->SetDrawColor(FColor(120, 200, 255));
		Canvas->DrawText(Font, FString::Printf(TEXT("Last: %s"), *LastFireResult), X, Y);
	}
}


namespace
{
	UAnomalyAutoInjectorSubsystem* ResolveAuto(UWorld* World)
	{
		if (!World)
		{
			UE_LOG(LogAnomaly, Warning, TEXT("No world for this command; run it from a game/PIE world."));
			return nullptr;
		}
		UAnomalyAutoInjectorSubsystem* Auto = World->GetSubsystem<UAnomalyAutoInjectorSubsystem>();
		if (!Auto)
		{
			UE_LOG(LogAnomaly, Warning,
				TEXT("AnomalyAutoInjector subsystem not present for world '%s' (only active in Game/PIE worlds)."),
				*GetNameSafe(World));
		}
		return Auto;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GAutoEnableCmd(
	TEXT("IAI.Auto.Enable"),
	TEXT("Enable/disable the auto-injector eyeball shell (HUD + keys). Default OFF. Usage: IAI.Auto.Enable <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() == 0) { UE_LOG(LogAnomaly, Warning, TEXT("Usage: IAI.Auto.Enable <0|1>")); return; }
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->SetEnabled(FCString::Atoi(*Args[0]) != 0); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoRunCmd(
	TEXT("IAI.Auto.Run"),
	TEXT("Start/stop the auto-tick firing loop (requires Enable). Usage: IAI.Auto.Run <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() == 0) { UE_LOG(LogAnomaly, Warning, TEXT("Usage: IAI.Auto.Run <0|1>")); return; }
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->SetRunning(FCString::Atoi(*Args[0]) != 0); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoSeedCmd(
	TEXT("IAI.Auto.Seed"),
	TEXT("Set the run seed (re-initializes the stream now). Usage: IAI.Auto.Seed <int>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() == 0) { UE_LOG(LogAnomaly, Warning, TEXT("Usage: IAI.Auto.Seed <int>")); return; }
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->SetSeed(FCString::Atoi(*Args[0])); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoPoolCmd(
	TEXT("IAI.Auto.Pool"),
	TEXT("Enable/disable a pool id (or 'all'). Usage: IAI.Auto.Pool <id|all> <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 2) { UE_LOG(LogAnomaly, Warning, TEXT("Usage: IAI.Auto.Pool <id|all> <0|1>")); return; }
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World))
			{
				const bool bOn = FCString::Atoi(*Args[1]) != 0;
				if (Args[0].Equals(TEXT("all"), ESearchCase::IgnoreCase)) { Auto->SetAllAnomaliesEnabled(bOn); }
				else { Auto->SetAnomalyEnabled(FName(*Args[0]), bOn); }
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoIntervalCmd(
	TEXT("IAI.Auto.Interval"),
	TEXT("Set the inter-fire interval range. Usage: IAI.Auto.Interval <minSec> <maxSec>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 2) { UE_LOG(LogAnomaly, Warning, TEXT("Usage: IAI.Auto.Interval <minSec> <maxSec>")); return; }
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->SetIntervalRange(FCString::Atof(*Args[0]), FCString::Atof(*Args[1])); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoHoldCmd(
	TEXT("IAI.Auto.Hold"),
	TEXT("Set the per-fire hold (auto-revert) range. Usage: IAI.Auto.Hold <minSec> <maxSec>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 2) { UE_LOG(LogAnomaly, Warning, TEXT("Usage: IAI.Auto.Hold <minSec> <maxSec>")); return; }
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->SetHoldRange(FCString::Atof(*Args[0]), FCString::Atof(*Args[1])); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoMaxConcurrentCmd(
	TEXT("IAI.Auto.MaxConcurrent"),
	TEXT("Set the max concurrent live fires. Usage: IAI.Auto.MaxConcurrent <n>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() == 0) { UE_LOG(LogAnomaly, Warning, TEXT("Usage: IAI.Auto.MaxConcurrent <n>")); return; }
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->SetMaxConcurrent(FCString::Atoi(*Args[0])); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoPersistCmd(
	TEXT("IAI.Auto.Persist"),
	TEXT("Toggle persist-until-manual (off = auto-revert after hold). Usage: IAI.Auto.Persist <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() == 0) { UE_LOG(LogAnomaly, Warning, TEXT("Usage: IAI.Auto.Persist <0|1>")); return; }
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->SetPersist(FCString::Atoi(*Args[0]) != 0); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoStepCmd(
	TEXT("IAI.Auto.Step"),
	TEXT("Advance the scheduler by N seconds (deterministic core drive; no Enable/Run needed). Usage: IAI.Auto.Step <seconds>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() == 0) { UE_LOG(LogAnomaly, Warning, TEXT("Usage: IAI.Auto.Step <seconds>")); return; }
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->AdvanceTime(FCString::Atof(*Args[0])); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoFireOnceCmd(
	TEXT("IAI.Auto.FireOnce"),
	TEXT("Force one fire attempt now (deterministic core drive; no Enable/Run needed)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->TryFireOnce(); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoStatusCmd(
	TEXT("IAI.Auto.Status"),
	TEXT("Log enable/run state, seed, cadence, the enabled set, and the live fires."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->LogStatus(); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GAutoBindCmd(
	TEXT("IAI.Auto.Bind"),
	TEXT("Rebind an auto-injector key. Usage: IAI.Auto.Bind <pool1|pool2|pool3|pool4|pool5|pool6|pool7|pool8|pool9|run|reseed> <KeyName>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 2) { UE_LOG(LogAnomaly, Warning, TEXT("Usage: IAI.Auto.Bind <pool1|pool2|pool3|pool4|pool5|pool6|pool7|pool8|pool9|run|reseed> <KeyName>")); return; }
			const FName KeyName(*Args[1]);
			const FKey Key(KeyName);
			if (!EKeys::GetKeyDetails(Key).IsValid())
			{
				UE_LOG(LogAnomaly, Warning, TEXT("IAI.Auto.Bind: '%s' is not a known key."), *Args[1]);
				return;
			}
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto(World)) { Auto->SetKeyBinding(FName(*Args[0]), Key); }
		}));
