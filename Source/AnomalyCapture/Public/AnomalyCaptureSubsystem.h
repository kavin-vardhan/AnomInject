#pragma once

#include "CoreMinimal.h"
#if __has_include("Stats/LightweightStats.h")
#include "Stats/LightweightStats.h"
#endif
#include "Stats/Stats.h"
#if __has_include("Stats/StatsSystemTypes.h")
#include "Stats/StatsSystemTypes.h"
#endif
#if __has_include("Templates/SharedPointerFwd.h")
#include "Templates/SharedPointerFwd.h"
#endif
#include "Templates/SharedPointerInternals.h"
#include "Subsystems/WorldSubsystem.h"
#include "HAL/FileManager.h"
#include "Engine/EngineBaseTypes.h"
#include "AnomalyViewport.h"
#include "AnomalyCaptureSubsystem.generated.h"

struct FAnomalyCaptureAsyncState;
struct FAnomalyChangeReceipt;
struct FAnomalyCapturedFrame;
class FAnomalyPreviewTee;
class FAnomalyRunLog;
class UTexture2D;
namespace AnomalyLabel { struct FCaptureSnapshot; }
namespace AnomalyFrozenGeometry { template <class TBox> struct TFrozen; }

struct FCameraClipRunAccum
{
	int32 FramesEvaluated = 0;
	int32 SlabPositiveFrames = 0;
	int32 SphereProxyPositiveFrames = 0;
	int32 SlabOnlyFrames = 0;
	int32 ProxyOnlyFrames = 0;
	int32 EyeInsideBoxFrames = 0;
	int32 NearOverriddenFrames = 0;
	int32 BoxFallbacks = 0;
	int32 FxExcludedMax = 0;
	int64 EnumeratedTotal = 0;
	int64 CandidatesTotal = 0;
	int64 InstancesTestedTotal = 0;
	double MicrosTotal = 0.0;
	double MicrosMax = 0.0;
	float BaselineNear = 0.0f;
	float AnomalousNear = 0.0f;
	TMap<FString, int32> FirstHits;
	int32 BoundsCandidateFrames = 0;
	int32 ConfirmedPositiveFrames = 0;
	int32 UnconfirmedFrames = 0;
	int32 RejectedByTrianglesFrames = 0;
	int64 ConfirmTracesTotal = 0;
	int32 ConfirmTracesMax = 0;
	int64 UnconfirmableTotal = 0;
	int64 OverCapTotal = 0;
	int64 TraceCappedTotal = 0;
	int64 NoRayTotal = 0;
	int64 TooFewValidTotal = 0;
	int64 FullSlabFallbacksTotal = 0;
	int64 InvalidSegmentsTotal = 0;
	int64 LandscapeTotal = 0;
	int64 SkinnedTotal = 0;
	int64 NoCollisionTotal = 0;
	int64 NoComplexTotal = 0;
	int64 WeldedTotal = 0;
	int64 InstanceTransformTotal = 0;
	double ConfirmMicrosTotal = 0.0;
	double ConfirmMicrosLabelledTotal = 0.0;
	double ConfirmMicrosMax = 0.0;
	double ClippedRayFractionSum = 0.0;
};

UCLASS()
class ANOMALYCAPTURE_API UAnomalyCaptureSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	UAnomalyCaptureSubsystem();
	UAnomalyCaptureSubsystem(FVTableHelper& Helper);
	virtual ~UAnomalyCaptureSubsystem();

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;


	void StartRun(const FString& BaseDir, bool bPng, int32 InSeed, int32 InFrameCap,
		const FString& InTargetAnomaly = FString(), const FString& InTargetActor = FString(),
		const TArray<FString>& InTargetArgs = TArray<FString>(), int32 InOutputHeight = -1);

	void StopRun();

	void LogStatus() const;

	bool IsRunning() const { return bRunning; }

	bool IsCaptureActive() const { return bRunning; }

	void PreviewPump();
	void PreviewArm(uint32 InViewEpoch);
	bool PreviewPoll(TArray<uint8>& OutJpeg, int32& OutW, int32& OutH, uint32& OutEpoch);

	void SetFocusGate(bool bInGate);
	bool IsFocusGated() const { return bFocusGate; }

	void GetStatus(bool& bOutRunning, int32& OutFrames, FString& OutRunDir, int32& OutSeed) const;

	int32 GetFrameCap() const { return FrameCap; }
	FString GetSessionId() const { return SessionId; }
	int32 GetSessionFrameIndex() const { return SessionFrameIndex; }

	void SetBurstConfig(int32 K, int32 Pre, int32 Positive, int32 Post, int32 Bursts);

	void SetViewLag(int32 L);

	void SetAsyncCapture(bool bInAsync);
	bool IsAsyncCapture() const { return bAsyncCapture; }

	void SetCaptureFps(int32 InFps);

	void SetCapturePace(bool bInPace);
	bool IsCapturePaced() const { return bPaceCapture; }

	void SetCaptureDelivery(bool bInDelivery);
	bool IsDeliveryMode() const { return bDeliveryMode; }

	void SetSveCapture(bool bInSve);
	bool IsSveCapture() const { return bSveCapture; }

	void SetMaskMeasure(bool bInMask);
	bool IsMaskMeasure() const { return bMaskMeasure; }

	void SetMaskProbe(bool bInProbe);
	bool IsMaskProbe() const { return bMaskProbe; }

	void SetCensus(bool bInCensus);
	bool IsCensus() const { return bCensus; }
	void SetCensusFloorPct(float InPct);
	float GetCensusFloorPct() const { return CensusFloorPct; }
	void SetCensusCeilingPct(float InPct);
	float GetCensusCeilingPct() const { return CensusCeilingPct; }
	void SetCensusMaxVerdictAgeTicks(int32 InTicks);
	int32 GetCensusMaxVerdictAgeTicks() const { return CensusMaxVerdictAgeTicks; }
	void SetCensusExcludeTranslucent(bool bInExclude);
	bool IsCensusExcludeTranslucent() const { return bCensusExcludeTranslucent; }
	void SetTargetMask(bool bInOn);
	bool IsTargetMask() const { return bTargetMask; }
	const TCHAR* DescribeTargetMaskSource() const;
	const TCHAR* DescribeTargetMaskIneffectiveReason() const;
	void SetShaderPrewarm(bool bInOn);
	bool IsShaderPrewarm() const { return bShaderPrewarm; }
	const TCHAR* DescribeShaderPrewarmSource() const;

	void SetTexCorruptWarmDraw(bool bInOn);
	bool IsTexCorruptWarmDraw() const { return bTexCorruptWarmDraw; }
	const TCHAR* DescribeTexCorruptWarmDrawSource() const;
	static int32 GetShaderJobsPending();
	int32 CountIncompleteAnomalyMaterials() const;
	void BenchForceAnomalyShaderRecompile();
	void SetCensusIncludeTranslucentWriters(bool bInInclude);
	bool IsCensusIncludeTranslucentWriters() const { return bCensusIncludeTranslucentWriters; }
	void SetCensusReservation(bool bInReserve);
	void SetCensusLeakProbe(bool bInProbe);
	void SetCensusCoArm(bool bInCoArm);
	void SetBenchMaskPairingProbe(bool bInOn);
	bool IsBenchMaskPairingProbe() const { return bBenchMaskPairingProbe; }
	void SetBenchCensusFixedExpiry(bool bInFixed);
	void SetBenchCensusBatchCap(int32 InCap);
	void SetBenchCensusDropEveryNth(int32 InN);
	void SetBenchTeleportOffscreenAt(int32 InSessionIndex);
	void SetBenchRetakeMaterialAfter(int32 InSessionIndex);
	void SetBenchRawRevertAt(int32 InSessionIndex);
	void SetBenchCensusMaskDump(int32 InFrames);
	void SetBenchTagPoolLimit(int32 InValues);
	void SetBenchForceTagCollision(int32 InSessionIndex);
	void SetBenchVetoArmUngated(bool bInUngated);
	bool IsBenchVetoArmUngated() const { return bBenchVetoArmUngated; }

	void SetTickPin(bool bInPin);
	bool IsTickPinEnabled() const { return bTickPinEnabled; }
	const TCHAR* DescribeTickPinSource() const;
	static bool IsTickPinCompiled();

	FString DescribeLabelsInDelivery() const;
	void SetLabelsInDelivery(bool bInWrite);
	bool GetLabelsInDelivery() const { return bLabelsInDelivery; }

	void SetRunLog(int32 InState);
	int32 GetRunLogOverride() const { return RunLogOverride; }
	void SetRunLogVerbose(bool bInVerbose);
	bool IsRunLogVerbose() const { return bRunLogVerbose; }

	void SetObservableMinPixels(int32 InN);
	int32 GetObservableMinPixels() const { return ObservableMinPixels; }
	const TCHAR* DescribeObservableMinSource() const;

	void SetDeferredOnsetTimeoutFrames(int32 InFrames);
	int32 GetDeferredOnsetTimeoutFrames() const;
	void SetOutputHeightOverride(int32 InHeight);
	int32 GetOutputHeightOverride() const { return OutputHeightOverride; }
	int32 GetEffectiveOutputHeight() const { return EffectiveOutputHeight; }

	enum class EContentClock : uint8 { Wall, Game };
	void SetContentClock(EContentClock InClock);
	EContentClock GetContentClock() const { return ContentClock; }

	struct FLastRunPacing
	{
		bool bValid = false;
		bool bPaced = true;
		double TargetFps = 0.0;
		double SustainedWallFps = 0.0;
		double SpeedRatio = 1.0;
		double StampedFps = 0.0;
	};
	const FLastRunPacing& GetLastRunPacing() const { return LastRunPacing; }

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	enum class ECapturePhase : uint8
	{
		Idle,
		ArmedPending,
		TexCorruptWarm,
		LeadIn,
		SettleAfterFire,
		Positives,
		SettleAfterRevert,
		PostGap,
		DrainTail,
		RestoreTrail
	};

	bool IsRenderTruthFire(const struct FAutoLiveFireInfo& F) const;
	void BuildRenderWatch(AnomalyLabel::FCaptureSnapshot& Snap, TArray<UTexture2D*>& OutPtrs);
	bool OpenStuckMipTrails();
	void ServiceStuckMipTrails();
	bool AnyStuckMipTrailGating() const;
	void ComputeRenderMembership(const FAnomalyCapturedFrame& Frame, const AnomalyLabel::FCaptureSnapshot& Snap);
	void ApplyRenderTruthToSnapshot(AnomalyLabel::FCaptureSnapshot& Snap);
	void ResolveLabelSyncForRun();
	void RefreshLabelTemporalState(const FAnomalyCapturedFrame* Frame);
	void StepFireWindowTransitions(AnomalyLabel::FCaptureSnapshot& Snap);
	void StepHideTransitions(AnomalyLabel::FCaptureSnapshot& Snap);
	void StepProxyBlurTransitions(AnomalyLabel::FCaptureSnapshot& Snap, bool bUnpaired);
	void StepPieEndSettle(AnomalyLabel::FCaptureSnapshot& Snap, bool bUnpaired);
	void AddSettleRevertedFires(AnomalyLabel::FCaptureSnapshot& Snap);
	void StepSettleFlags(AnomalyLabel::FCaptureSnapshot& Snap);
	bool IsSampledFireLabelled(const AnomalyLabel::FCaptureSnapshot& Snap, int32 FireIndex) const;
	void AddDetachedTransitionCandidates(AnomalyLabel::FCaptureSnapshot& Snap);
	void ResolveDetachedTransitionCandidates(AnomalyLabel::FCaptureSnapshot& Snap);
	void RefreshMaskTagReleasability();
	void FlushObserveQueue(bool bForce);
	bool ResolveEventTextures(const struct FAutoLiveFireInfo& F, TArray<struct FAnomalyRenderTruthTexture>& Out);
	void FinalizeRenderTruthArm(AnomalyLabel::FCaptureSnapshot& Snap);
	bool ResolvePendingMembership(int32 SessionIndex);
	bool IsRenderOrderPending(int32 SessionIndex);
	void ResolveTrailGaps(bool bForceAll);
	void HandleTrailReopens();
	void CarryAttachedTrails();
	void AdoptCarriedTrails();
	void ApplyCarriedTrailOwnership(bool bOn);
	void ServiceTrailDetach(int32 TrailIndex, bool bQuiet);
	void DetachClosedTrailsForNextFire();
	uint8 QueryExclusionTrail(FName PartnerId, FString& OutEventKey) const;
	void RegisterExclusionTrailProvider();
	void ClearExclusionTrailProvider();
	void NoteTexCorruptM52Overlap(const AnomalyLabel::FCaptureSnapshot& Snap);
	void LogTexCorruptCostLine();
	int32 TexCorruptM52OverlapFrames = 0;
	void RegisterBenchStuckMipLevers();
	bool bRenderTruthRun = false;
	int32 StuckMipSettleTailFrames = 0;
	int32 StuckMipTrailTimeoutFrames = 120;

	void BeginActualRun();

	void PrewarmAnomalyShaders();

	void GatherAnomalySwapMaterials(TArray<class UMaterialInterface*>& Out) const;
	void GatherAnomalyPrewarmMaterials(TArray<class UMaterialInterface*>& Out) const;
	bool IsTexCorruptWarmWanted() const;
	void StartRunLog();
	void EndRunLog();
	bool ResolveRunLogEffective(FString& OutSource) const;
	void RunStencilHygieneCheck(bool bFinal);
	int32 ScanHostPostProcessCustomDepthReaders(UWorld* World, TArray<FString>* OutNames = nullptr) const;
	void ServiceTargetMask();
	void ReleaseTargetMaskSelfTags();
	bool ArmTargetMaskOwn(int32 SessionIndex);
	void EnsureMaskRecordsForCapturedFrame();
	void UpdateMaskRecordLabelledWindow();
	void SpawnMaskPairingProbe();
	void StepMaskPairingProbe(int32 SessionIndex);
	void DestroyMaskPairingProbe();
	void StepBenchObservabilityLevers(int32 SessionIndex);
	void StepBenchForceTagCollision(int32 SessionIndex);
	void RestoreBenchTeleports();
	void EnqueueCensusMaskDump(uint64 ArmTick, const TArray<uint8>& Gray, int32 W, int32 H,
		const TArray<FString>& TagRows);
	void EnqueueTargetMaskPng(int32 SessionIndex, const TArray<uint8>& Gray, int32 W, int32 H,
		TSharedPtr<const TArray<uint8>, ESPMode::ThreadSafe> FrozenMask = nullptr,
		TSharedPtr<const FAnomalyChangeReceipt, ESPMode::ThreadSafe> ChangeReceipt = nullptr);
	void FoldExposureExclusion(const TArray<uint8>& Gray, int32 W, int32 H,
		const TMap<uint8, FString>* TagEvent);
	const TCHAR* DescribeCensusSource() const;
	const TCHAR* DescribeMaskSource() const;
	const TCHAR* DescribeCensusTranslucentWritersSource() const;
	const TCHAR* DescribeCensusFloorSource() const;
	const TCHAR* DescribeCensusCeilingSource() const;
	void OnEndFrameMaskSample();
	void OnWorldTickEndCombined(UWorld* World, ELevelTick TickType, float DeltaSeconds);
	void OnWorldTickEndMask(UWorld* World, ELevelTick TickType, float DeltaSeconds);
	void OnWorldTickEndSample(UWorld* World, ELevelTick TickType, float DeltaSeconds);
	bool HasGameWindow(UWorld* World) const;
	bool IsGameWindowFocused(UWorld* World) const;
	void BeginFire();
	void BeginRevert();
	void CaptureCurrentFrame(uint8 FrameRole = 0);
	void FinalizeArmedLabel();
	void SampleDeferredActiveState();
	uint8 ComputeFireActive(const struct FAutoLiveFireInfo& F) const;
	bool IsFireLabelledThisFrame(const struct FAutoLiveFireInfo& F) const;
	uint8 GetFireInstallState(const struct FAutoLiveFireInfo& F) const;
	bool IsFireNaniteBlocked(const struct FAutoLiveFireInfo& F) const;
	void OpenConditionWindow() const;
	void CloseConditionWindow() const;
	void NoteNaniteBlocked(const struct FAutoLiveFireInfo& F, int32 SessionIndex);
	void ServicePendingNaniteReverts();
	uint8 ResolveAnnotationPolicy(const struct FAutoLiveFireInfo& F) const;
	void FillAnnotationInputs(AnomalyLabel::FCaptureSnapshot& Snap) const;
	void FreezeSampleGeometry(AnomalyLabel::FCaptureSnapshot& Snap);
	void FreezeEventAnchor(const struct FAutoLiveFireInfo& F);
	bool BurstAwaitsDeferredOnset(int32& OutPendingFires) const;
	void NoteDeferredOnsetTimeout();
	int32 ResolveBurstDeferredOnsetTimeout() const;
	bool BurstHoldsEventOpen() const;
	bool BurstDeferredOnsetBegun() const;
	void FinishRun(bool bLogLine);
	void PaceThisTick();
	void StampArmWallClock(double NowWall);
	double ComputeNominalGameSpan() const;
	void CheckEarlyPacingWarning();
	void ComputeRunPacing();
	void SampleViewThisTick();
	FAnomalyViewInfo ProjectionView() const;
	class UAnomalyAutoInjectorSubsystem* ResolveAuto() const;

	void AccumulateFrameEvents(const TArray<struct FAutoLiveFireInfo>& Fires, const TArray<uint8>& FireActive,
		const TArray<uint8>& FirePolicy, const TArray<uint8>& FireOnScreen, const TArray<uint8>& FireInstalled,
		const TArray<FVector>& FirePos, const FAnomalyViewInfo& View, float NearClip, int32 SessionIndex, double TimeSeconds,
		const TArray<uint8>* Observable = nullptr, const TArray<FIntRect>* DrawnBounds = nullptr,
		const TArray<struct FAnomalyTelemetry>* CapturedTelemetry = nullptr,
		const TArray<uint8>* FireNaniteBlocked = nullptr,
		const TArray<AnomalyFrozenGeometry::TFrozen<FBox>>* FireGeometry = nullptr);
	void WriteSessionAnnotationFile();

	void ApplySessionGlobals();
	void RevertSessionGlobals();
	bool AppendSessionGlobalFires(TArray<struct FAutoLiveFireInfo>& InOutFires, bool bSkipViewDependent = false) const;
	static bool IsViewDependentGlobalId(const FName& Id);
	bool HasViewDependentGlobal() const;
	void AppendViewDependentGlobals(AnomalyLabel::FCaptureSnapshot& Snap);

	FCameraClipRunAccum CameraClipAccum;

	TArray<FName> ActiveSessionGlobals;
	float SessionGlobalBaselineNearClip = 0.0f;
	int32 SessionGlobalPositiveFrames = 0;
	int32 SessionGlobalNegativeFrames = 0;
	bool bTargetGlobalHeld = false;

	const TCHAR* DescribeGrabPoint() const;
	void EnsureCapturer();
	void ProcessCompletedFrames();
	void DrainAsyncToCompletion();

	bool bRunning = false;
	bool bRunBegun = false;
	bool bFocusGate = true;
	double ArmWaitStartWall = 0.0;
	double LastArmWaitLogWall = 0.0;
	double FocusWaitTimeoutSeconds = 30.0;
	ECapturePhase Phase = ECapturePhase::Idle;
	int32 PhaseFramesLeft = 0;
	FString RunDir;
	FString LastRunDir;
	FString SessionId;
	int32 Seed = 0;
	bool bFormatPng = true;
	uint64 StartFrame = 0;

	enum class EOutputHeightSource : uint8 { CompiledDefault, Ini, Override, PerRun };

	int32 OutputHeightIni = 0;
	bool bOutputHeightFromIni = false;
	int32 OutputHeightOverride = -1;
	int32 EffectiveOutputHeight = 0;
	EOutputHeightSource OutputHeightSource = EOutputHeightSource::CompiledDefault;
	int32 SyncResamplesPerformed = 0;
	int32 SyncFirstWrittenW = 0;
	int32 SyncFirstWrittenH = 0;
	int32 SyncDimMismatches = 0;
	bool bLoggedFirstFrameMeasuredLine = false;

	const TCHAR* DescribeOutputHeightSource() const;
	void NoteSyncWrittenSize(int32 W, int32 H, const FString& ImageRelPath);
	void LogFirstFrameMeasuredLine(int32 SrcW, int32 SrcH, int32 OutW, int32 OutH, bool bResampled);

	int32 BurstsDone = 0;
	int32 FramesWritten = 0;
	int32 PositiveFramesWritten = 0;
	int32 ZeroMatchBursts = 0;
	int32 NonManifestedEvents = 0;
	int32 VetoedEvents = 0;
	TArray<FString> VetoedEventIds;
	int32 TranslucentVetoes = 0;
	int32 TranslucencyUnknownVetoes = 0;

	int32 SessionFrameIndex = 0;
	int32 FrameCap = 0;

	uint64 CaptureRequestSerial = 0;
	uint64 ArmedLabelRequestId = 0;
	bool bHasArmedLabel = false;
	uint64 DeferredActiveRequestId = 0;
	bool bHasDeferredActive = false;

	FName TargetAnomalyId = NAME_None;
	FString TargetActorName;
	TArray<FString> TargetAnomalyArgs;
	bool bTargetedMode = false;

	bool bAutoWasRunning = false;
	bool bDeinitializing = false;

	int32 ViewportW = 0;
	int32 ViewportH = 0;

	int32 VideoFps = 30;

	bool bSavedUseFixedTimeStep = false;
	double SavedFixedDeltaTime = 0.0;
	bool bFixedTimeStepOverridden = false;

	bool bTickPinEnabled = true;
	bool bTickPinFromIni = false;
	bool bTickPinFromConsole = false;
	bool bTickPinApplied = false;
	int32 TickPinSaved = -1;
	int32 TickPinReasserts = 0;
	int32 CaptureGameTicks = 0;

	double FirstFrameTimeSeconds = -1.0;
	double LastFrameTimeSeconds = -1.0;
	double FirstArmWallSeconds = -1.0;
	double LastArmWallSeconds = -1.0;
	int32 TicksAtFirstArm = -1;
	int32 TicksAtLastArm = -1;
	double GameClockSpeedRatio = 1.0;
	bool bPaceCapture = true;
	bool bPaceInitialized = false;
	double NextPaceWallTarget = 0.0;
	bool bEarlyRatioWarned = false;
	FLastRunPacing LastRunPacing;
	FString EngineVersion;
	FString EngineProject;

	int32 SettleFrames = 2;
	int32 SettleFramesArmed = 0;
	int32 SettleFramesWritten = 0;
	int32 FramesArmed = 0;
	int32 OrphanCompletions = 0;
	int32 SyncLabelRowsFailed = 0;
	bool bWriterFlushComplete = true;
	bool bWriterStalled = false;
	bool bWriterStallStopPending = false;
	TMap<int32, int32> ArmedTickBySession;
	TMap<int32, FString> DropCauseBySession;
	TMap<int32, FString> UnarmedTickCause;
	void NoteDroppedSession(int32 InSessionIndex, const TCHAR* Cause);
	void NoteUnarmedTick(const TCHAR* Cause);
	int32 CurrentTickIndex() const;
	int32 PreFrames = 4;
	int32 PositiveFrames = 8;
	int32 PostFrames = 4;
	int32 BurstCount = 0;

	int32 DeferredOnsetTimeoutFrames = 30;
	bool bDeferredOnsetWindowStarted = false;
	int32 DeferredOnsetWaitFrames = 0;
	int32 DeferredOnsetClockFrames = 0;
	bool bDeferredOnsetClockRestarted = false;
	int32 DeferredOnsetClockRestarts = 0;
	int32 DeferredOnsetTimeouts = 0;
	int32 DeferredOnsetPrerollMax = -1;
	TMap<FName, int32> DeferredOnsetTimeoutsById;
	bool bPositivesExtending = false;
	int32 PositivesExtensionFramesThisBurst = 0;
	int32 LodWindowExtensionFrames = 0;
	bool bLodFiredThisRun = false;
	TArray<FString> LodUntriggeredEventIds;
	TMap<FString, int32> LodEventsByKind;
	TMap<FString, int32> LodSwapsByCause;
	int32 LodRenderMismatchFrames = 0;
	int32 LodRenderCheckedFrames = 0;
	bool bNaturalLodPollOverridden = false;
	float SavedNaturalLodPollRadius = 0.0f;

	int32 ViewLagFrames = 0;
	TArray<FAnomalyViewInfo> ViewRing;

	bool bAsyncCapture = true;
	bool bSveCapture = true;
	bool bMaskMeasure = true;
	bool bMaskMeasureFromIni = false;
	bool bMaskMeasureFromConsole = false;
	bool bMaskProbe = false;
	bool bMaskProbeFiredThisRun = false;
	bool bCensus = true;
	bool bCensusFromIni = false;
	bool bCensusFromConsole = false;
	bool bCensusEffective = false;
	float CensusFloorPct = 0.5f;
	bool bCensusFloorFromIni = false;
	bool bCensusFloorFromConsole = false;
	float CensusCeilingPct = 25.0f;
	bool bCensusCeilingFromIni = false;
	bool bCensusCeilingFromConsole = false;
	int32 CensusMaxVerdictAgeTicks = 12;
	bool bCensusMaxAgeFromIni = false;
	bool bCensusMaxAgeFromConsole = false;
	bool bCensusExcludeTranslucent = true;
	bool bCensusTranslucentFromIni = false;
	bool bCensusTranslucentFromConsole = false;
	bool bCensusIncludeTranslucentWriters = false;
	bool bCensusTranslucentWritersFromIni = false;
	bool bCensusTranslucentWritersFromConsole = false;
	bool bCensusReservation = true;
	bool bCensusLeakProbe = false;
	bool bCensusCoArm = false;
	bool bShaderPrewarm = true;
	bool bShaderPrewarmFromIni = false;
	bool bShaderPrewarmFromConsole = false;
	double ShaderPrewarmMs = -1.0;
	int32 ShaderPrewarmMaterials = 0;
	int32 ShaderPrewarmIncomplete = 0;
	int32 FramesShadersPending = 0;
	bool bTargetMask = true;
	bool bTargetMaskFromIni = false;
	bool bTargetMaskFromConsole = false;
	bool bTargetMaskEffective = false;
	int32 TargetMaskMeasured = 0;
	int32 TargetMaskHiddenBlank = 0;
	int32 TargetMaskUnavailable = 0;
	uint64 TargetMaskArmedTick = 0;
	int32 TargetMaskArmedSessionIndex = -1;
	TMap<uint64, int32> TargetMaskPendingSessionIndex;
	TMap<uint64, TSet<uint8>> TargetMaskPendingTags;
	TMap<uint64, TMap<uint8, FString>> TargetMaskPendingTagEvent;
	struct FTargetMaskOutcome
	{
		uint8 State = 0;
		TMap<uint8, int32> Counts;
		TMap<uint8, FIntRect> Bounds;
		TMap<uint8, int32> DrawnCounts;
	};
	TMap<int32, FTargetMaskOutcome> TargetMaskOutcome;
	bool bTargetMaskUnavailableReasonLogged = false;
	int32 ObservableMinPixels = 1;
	bool bObservableMinFromIni = false;
	bool bObservableMinOverridden = false;
	int32 FramesConditionLost = 0;
	int32 ObservableFramesTotal = 0;
	int32 FramesDrawnUnexpected = 0;
	int32 TargetDrawnMeasuredRows = 0;
	int32 StuckMipFramesHeld = 0;

	bool bTexCorruptWarmDraw = true;
	bool bTexCorruptWarmDrawFromConsole = false;
	bool bTexCorruptWarmBegun = false;
	int32 TexCorruptWarmDraws = -1;
	int32 TexCorruptUniformKicked = 0;
	int32 TexCorruptUniformWaitFrames = 0;
	struct FExposureSample
	{
		double LumaAll = -1.0;
		double LumaExcl = -1.0;
	};
	TMap<int32, FExposureSample> ExposureLumBySessionIndex;
	TArray<uint8> ExposureExclusionMask;
	TSet<FString> ExposureExclusionFolded;
	int32 ExposureExclusionW = 0;
	int32 ExposureExclusionH = 0;
	int32 ExposureExclusionPx = 0;
	int32 FramesExposureDip = 0;
	int32 FramesExposureDipSuppressed = 0;
	int32 ExposureDipFirstIndex = -1;
	TArray<TWeakObjectPtr<AActor>> TargetMaskSelfTagged;
	uint64 TargetMaskSelfTaggedTick = 0;
	bool bBenchMaskPairingProbe = false;
	TWeakObjectPtr<AActor> MaskPairingProbe;
	int32 MaskPairingProbePos = 0;
	uint64 TargetMaskOwnSerial = 0;
	int32 TargetMaskTagFlips = 0;
	int32 TargetMaskEventRetags = 0;
	int32 TargetMaskW = 0;
	int32 TargetMaskH = 0;
	TMap<FString, int32> TargetMaskFirstFrame;
	TMap<FString, int32> TargetMaskLastFrame;
	bool bBenchCensusFixedExpiry = false;
	int32 BenchCensusBatchCap = 0;
	int32 BenchCensusDropEveryNth = 0;
	int32 BenchTeleportOffscreenAt = -1;
	int32 BenchRetakeMaterialAfter = -1;
	int32 BenchRawRevertAt = -1;
	int32 BenchCensusMaskDumpFrames = 0;
	int32 TagOwnerViolations = 0;
	int32 BenchTagPoolLimit = 0;
	int32 BenchForceTagCollision = -1;
	bool bBenchForceTagCollisionFired = false;
	bool bBenchVetoArmUngated = false;
	int32 BenchCensusMaskDumpsWritten = 0;
	bool bBenchTeleportFired = false;
	bool bBenchRetakeFired = false;
	bool bBenchRawRevertFired = false;
	TArray<TPair<TWeakObjectPtr<AActor>, FVector>> BenchTeleportRestore;
	FDelegateHandle MaskEndFrameHandle;
	FDelegateHandle MaskWorldTickEndHandle;
	bool bRectDeltaLogged = false;
	bool bDeliveryMode = false;
	bool bLabelsInDelivery = true;
	bool bLabelsInDeliveryFromIni = false;
	bool bLabelsInDeliveryFromConsole = false;
	int32 PatternExcludedTargets = 0;
	int32 TranslucentOnlyExcludedTargets = 0;
	int32 HiddenExcludedTargets = 0;
	int32 HlodProxyExcludedTargets = 0;
	int32 BlinkTerrainEvents = 0;
	int32 BlinkEventsInRun = 0;
	EContentClock ContentClock = EContentClock::Wall;
	TUniquePtr<FAnomalyCaptureAsyncState> Async;
	TUniquePtr<FAnomalyPreviewTee> PreviewTee;

	TUniquePtr<FAnomalyRunLog> RunLog;
	int32 RunLogOverride = -1;
	int32 RunLogIni = -1;
	bool bRunLogFromIni = false;
	bool bRunLogVerbose = false;
	bool bRunLogVerboseFromIni = false;
	bool bRunLogVerbosityRaised = false;
	uint8 RunLogSavedVerbosity = 0;

#if WITH_EDITOR
	bool bSavedShowMouseControlLabel = false;
	bool bMouseLabelOverridden = false;
#endif
};
