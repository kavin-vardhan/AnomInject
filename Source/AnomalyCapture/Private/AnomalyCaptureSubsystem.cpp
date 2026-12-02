#include "AnomalyCaptureSubsystem.h"
#include "AnomalyLod.h"
#include "AnomalyLodTriggerRule.h"
#include "AnomalyLodTrigger.h"
#include "RHIDefinitions.h"
#if __has_include("RHIFeatureLevel.h")
#include "RHIFeatureLevel.h"
#endif
#include "Components/ActorComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/EngineBaseTypes.h"
#include "Engine/Scene.h"
#include "Engine/Texture.h"
#include "Layout/Geometry.h"
#if __has_include("Stats/LightweightStats.h")
#include "Stats/LightweightStats.h"
#endif
#include "Stats/Stats.h"
#if __has_include("Stats/StatsSystemTypes.h")
#include "Stats/StatsSystemTypes.h"
#endif
#include "Subsystems/SubsystemCollection.h"
#if __has_include("Templates/SharedPointerFwd.h")
#include "Templates/SharedPointerFwd.h"
#endif
#include "Templates/SharedPointerInternals.h"
#if __has_include("UObject/StrongObjectPtrTemplates.h")
#include "UObject/StrongObjectPtrTemplates.h"
#endif

#include "AnomalyCaptureLog.h"
#include "AnomalyBenchGate.h"
#include "AnomalyInstallState.h"
#include "Engine/World.h"
#include "Engine/GameViewportClient.h"
#include "UnrealClient.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"
#include "Misc/DateTime.h"
#include "Misc/ConfigCacheIni.h"
#include "CoreGlobals.h"

#if ANOMALY_CAPTURE
#include "AnomalyLabelWriter.h"
#include "AnomalyWriterProgress.h"
#include "AnomalyPreviewCapture.h"
#include "AnomalyPreviewTee.h"
#include "AnomalyAutoInjectorSubsystem.h"
#include "AnomalyDefaults.h"
#include "AnomalyEngineCompat.h"
#include "AnomalyInjectorLog.h"
#include "AnomalyInjectorSubsystem.h"
#include "AnomalyHiddenClass.h"
#include "AnomalyTerrain.h"
#include "AnomalyTerrainRule.h"
#include "AnomalyRunLog.h"
#include "AnomalyFrameCapturer.h"
#include "AnomalySveCapturer.h"
#include "AnomalySceneViewExtension.h"
#include "AnomalyMaskSceneViewExtension.h"
#include "AnomalyMaskMeasure.h"
#include "AnomalyStencilTag.h"
#include "AnomalyCensus.h"
#include "AnomalyStuckMipStats.h"
#include "AnomalyTexCorrupt.h"
#include "Dom/JsonObject.h"
#include "AnomalyStuckMipWindow.h"
#include "AnomalyLabelSync.h"
#include "AnomalyExclusion.h"
#include "AnomalyActiveSource.h"
#include "EngineGlobals.h"
#include "RenderCore.h"
#include "SceneUtils.h"
#include "AnomalySveKeyRing.h"
#include "Components/DecalComponent.h"
#include "Engine/Level.h"
#include "Engine/LevelStreaming.h"
#include "Engine/StreamableRenderAsset.h"
#include "Engine/Texture2D.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectIterator.h"
#include "AnomalyAsyncWriter.h"
#include "AnomalyChangeStage.h"
#include "Misc/CoreDelegates.h"
#include "SceneViewExtension.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "RenderingThread.h"
#include "Modules/ModuleManager.h"
#include "ShaderCompiler.h"

#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "EngineUtils.h"
#include "Misc/EngineVersion.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Kismet/GameplayStatics.h"

#include "Components/MeshComponent.h"
#include "Misc/FileHelper.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "MaterialShared.h"
#include "Engine/PostProcessVolume.h"
#include "Camera/PlayerCameraManager.h"
#include "SceneInterface.h"
#include "RHI.h"

#include "Framework/Application/SlateApplication.h"
#include "Widgets/SWindow.h"
#include "Widgets/SViewport.h"
#include "Layout/WidgetPath.h"
#include "Layout/ArrangedWidget.h"
#include "Layout/ArrangedChildren.h"

#if WITH_EDITOR
#include "Settings/LevelEditorPlaySettings.h"
#endif
#endif

#if ANOMALY_CAPTURE
static TAutoConsoleVariable<int32> GChangeTeardownAt(TEXT("IAI.Bench.ChangeTeardownAt"), -1,
	TEXT("Fixture-only actual world teardown after N captures; -IAIBenchFixture and CB_GateLevel required. Default off."));
static bool GChangeTeardownIssued = false;
static TAutoConsoleVariable<int32> GBenchDropFrameAt(TEXT("IAI.Bench.DropFrameAt"), -1,
	TEXT("BENCH DEVICE, default -1 (OFF), console only - no ini key, never in a client payload; needs -IAIBench. The completed ")
	TEXT("frame with session_index=<si> is discarded just before the writer, after its label row was built, so the m56 drop ")
	TEXT("accounting must count it (cause bench_drop), list its tick in frames_dropped_ticks, leave its file number missing and ")
	TEXT("remove it from every annotation.json frame list. Usage: IAI.Bench.DropFrameAt <session_index>"));
static TAutoConsoleVariable<int32> GBenchSkipArmAt(TEXT("IAI.Bench.SkipArmAt"), -1,
	TEXT("BENCH DEVICE, default -1 (OFF), console only - no ini key, never in a client payload; needs -IAIBench. The capture ")
	TEXT("tick with tick_index=<t> passes without arming a frame, so no session_index is allocated; the m56 drop accounting ")
	TEXT("must count it (cause not_armed) and the rows on either side must differ by 2 in tick_index. ")
	TEXT("Usage: IAI.Bench.SkipArmAt <tick_index>"));
static constexpr int64 GWriterPendingByteCap = 1024ll * 1024ll * 1024ll;
static constexpr int32 GWriterPendingCountFloor = 4;
static TAutoConsoleVariable<int32> GStuckMipSettleTailFrames(TEXT("IAI.StuckMip.SettleTailFrames"), 0,
	TEXT("stuck_low_mip: captured frames that stay LABELLED after the render record shows every held texture back at ")
	TEXT("its baseline. Default 0. It exists for one measured case only: a residual that temporal history (anti-")
	TEXT("aliasing) carries past the restore. Read at the start of each capture run; the effective value is echoed."));
static TAutoConsoleVariable<int32> GLabelTransitionOnFrames(TEXT("IAI.Label.TransitionOnFrames"), -1,
	TEXT("labels.jsonl transition flag: the first N labelled frames of a held-window or fire-window event carry transition=1. Applies ")
	TEXT("when capture-time view/default evidence is temporal or unknown; without temporal or unknown evidence the ")
	TEXT("effective value is 0. -1 (default) = 0 (owner's choice, release freeze). Read at the start of each capture run; echoed and ")
	TEXT("written to run_summary.label_transition_on_frames. The 'partial' reason (held set part-way to its held level) is ")
	TEXT("independent of this value and of anti-aliasing."));
static TAutoConsoleVariable<int32> GLabelTransitionOffFrames(TEXT("IAI.Label.TransitionOffFrames"), -1,
	TEXT("labels.jsonl transition flag: the N captured frames after the last labelled frame of a held-window or fire-window event carry ")
	TEXT("an entry with transition=1 that does NOT set anomaly_present. Temporal or unknown AA only (0 when confirmed off). -1 (default) = 0 ")
	TEXT("(owner's choice, release freeze). Override read at run start; effective value refreshed during capture and written to run_summary.label_transition_off_frames."));
static TAutoConsoleVariable<int32> GLabelTransitionHideFrames(TEXT("IAI.Label.TransitionHideFrames"), -1,
	TEXT("labels.jsonl transition flag for hide anomalies (blinking, missing_object): the first N captured frames after the ")
	TEXT("object returns carry transition=1. Temporal AA only (0 without it). -1 (default) = 0 (owner's choice, release freeze). Read at run start; echoed ")
	TEXT("and written to run_summary.label_transition_hide_frames."));
static bool GBenchStuckMipLegacyTiming = false;
static bool GBenchStuckMipLeversRegistered = false;
static FString StuckMipEventKey(FName Id, uint64 StartFrame)
{
	return FString::Printf(TEXT("%s@%llu"), *Id.ToString(), StartFrame);
}
namespace AnomalyTickPin
{
#if ANOMINJECT_FW_TICKPIN
	static constexpr bool bCompiled = true;

	static bool Read()
	{
		return FApp::sUseFixedGameTickWithVariableRenderTick_Net;
	}

	static void Write(bool bValue)
	{
		FApp::sUseFixedGameTickWithVariableRenderTick_Net = bValue;
	}

#if defined(FW_BUILD_FIXEDTICKWITHVARIABLERENDER)
	static constexpr bool bForkDefineVisible = true;
#else
	static constexpr bool bForkDefineVisible = false;
#endif

#else
	static constexpr bool bCompiled = false;
	static constexpr bool bForkDefineVisible = false;

	static bool Read()
	{
		return false;
	}

	static void Write(bool)
	{
	}
#endif
}

struct FSessionEventAccum
{
	FName Id = NAME_None;
	FString Target;
	FString Subtype;
	FString StuckMipRoute;
	uint64 StartFrame = 0;

	bool bLod = false;
	FString LodTrigger;
	int32 LodHeldLod = -1;
	TArray<AnomalyLabel::FLodSwapRecord> LodSwaps;
	int32 LodLastIndex = -1;
	bool bLodLastPositive = false;
	bool bLodLastCapReached = false;
	AnomalyLabel::FLodSwapRecord LodLast;

	TArray<int32> AffectedFrames;
	double CoverageSum = 0.0;
	int32 CoverageCount = 0;

	FString NodeAssetName;
	FString NodeComponentClass;
	FVector NodeBoundsOrigin = FVector::ZeroVector;
	FVector NodeBoundsExtent = FVector::ZeroVector;

	FSelectionProvenance Provenance;

	int32 AnchorIndex = MAX_int32;
	FVector CamPos = FVector::ZeroVector;
	FRotator CamRot = FRotator::ZeroRotator;
	float CamFov = 0.0f;
	float CamAspect = 0.0f;
	float CamNear = 0.0f;
	FString CamPath;
	int64 TicksMsec = 0;
	FString NodeName;
	FString NodePath;
	FVector NodePos = FVector::ZeroVector;

	int32 InactiveFrames = 0;
	int32 ActiveFrames = 0;
	int32 DrawnBboxFrames = 0;
	TMap<int32, uint8> ActiveByIndex;
	uint8 Policy = 0;
	TMap<int32, uint8> MemberByIndex;
	TMap<int32, uint8> ObservableByIndex;
};
#endif

static void CountEntryReasons(const AnomalyLabel::FCaptureSnapshot& Snap, int32* ReasonEntries, int32& UnlabelledActive);

struct FAnomalyCaptureAsyncState
{
#if ANOMALY_CAPTURE
	TSharedPtr<FAnomalyFrameCapturer, ESPMode::ThreadSafe> Capturer;
	TSharedPtr<FAnomalySveCapturer, ESPMode::ThreadSafe> SveCapturer;
	TSharedPtr<FAnomalySceneViewExtension, ESPMode::ThreadSafe> SveExtension;
	TSharedPtr<FAnomalyMaskSceneViewExtension, ESPMode::ThreadSafe> MaskExtension;
	TSharedPtr<FAnomalyAsyncWriter, ESPMode::ThreadSafe> Writer;
	TSharedPtr<FAnomalyChangeStage, ESPMode::ThreadSafe> ChangeStage;
	TMap<uint64, AnomalyLabel::FCaptureSnapshot> PendingSnapshots;
	TArray<FSessionEventAccum> SessionEvents;
	TMap<FString, AnomalyLabel::FSessionTransition> SessionTransitions;
	FAnomalyMaskMeasure MaskMeasure;
	FAnomalyStencilTagLedger TagLedger;
	FAnomalyCensus Census;
	TMap<TWeakObjectPtr<UPrimitiveComponent>, int32> PreRunStencilSnapshot;
	TArray<FAnomalyCapturedFrame> TargetMaskHeldFrames;

	struct FStuckTrail
	{
		FString Key;
		AnomalyStuckMipWindow::FTrail Window;
		FAutoLiveFireInfo Fire;
		TArray<FAnomalyRenderTruthTexture> Textures;
		TMap<int32, uint64> RequestBySI;
		int32 ContamSI = -1;
		int32 ReopensHandled = 0;
		int32 ReopensAfterDetachHandled = 0;
		AnomalyStuckMipWindow::FTrailOwnership Own;
		bool bClosedLogged = false;
	};
	TArray<FStuckTrail> Trails;
	TArray<FStuckTrail> CarriedTrails;
	TArray<TStrongObjectPtr<UTexture2D>> RenderTruthKeepAlive;
	TMap<FString, TArray<FAnomalyRenderTruthTexture>> EventTextures;
	TMap<FString, int32> ContaminatedFromSI;
	TMap<FString, uint64> BoundResource;
	TSet<FString> ReplacedLogged;

	struct FRenderTexDetail
	{
		FString Name;
		int32 Baseline = 0;
		int32 HeldLevel = 0;
		FAnomalyRenderMipSample Sample;
		AnomalyStuckMipWindow::ELevel Level = AnomalyStuckMipWindow::ELevel::Unknown;
		bool bReplaced = false;
	};
	struct FRenderEventResult
	{
		AnomalyStuckMipWindow::EVerdict Verdict = AnomalyStuckMipWindow::EVerdict::Unknown;
		AnomalyStuckMipWindow::EMembership Membership = AnomalyStuckMipWindow::EMembership::Unknown;
		bool bTrailing = false;
		bool bRecord = false;
		bool bOrderPending = false;
		bool bWatchMissing = false;
		bool bForced = false;
		bool bLateReceiptSeen = false;
		bool bPartial = false;
		AnomalyStuckMipWindow::FHeldSetState Held;
		TArray<FRenderTexDetail> Textures;
	};
	TMap<int32, TMap<FString, FRenderEventResult>> RenderResultBySI;
	TSet<int32> ProductsUnrecoverableSI;

	struct FQueuedObserve
	{
		int32 SessionIndex = -1;
		uint64 RequestId = 0;
		TArray<FAnomalyChangeLabel> Labels;
		TArray<int32> GatedLabel;
		TArray<FString> GatedKey;
		bool bReady = false;
		int32 AgeTicks = 0;
	};
	TArray<FQueuedObserve> ObserveQueue;

	struct FDeferredMask
	{
		FAnomalyMaskResult Result;
		int32 AgeTicks = 0;
	};
	TMap<uint64, FDeferredMask> DeferredMasks;
	TMap<uint64, TSet<uint8>> MaskGatedTags;

	int32 RenderRecordFrames = 0;
	int32 RenderHeldFrames = 0;
	int32 RenderUnknownFrames = 0;
	int32 RenderRecordMissingFrames = 0;
	int32 TrailingFrames = 0;
	int32 TrailingLabelledFrames = 0;
	int32 SettleTailFrames = 0;
	int32 TrailsOpened = 0;
	int32 TrailsClosed = 0;
	int32 RestoreUnresolved = 0;
	int32 RestoreUnresolvedAtEnd = 0;
	int32 GtMirrorDisagreeFrames = 0;
	int32 MaskDeferredDropped = 0;
	int32 ObserveForced = 0;
	int32 ContaminatedFrames = 0;
	int32 ResourceReplacedFrames = 0;
	int32 TrailReopens = 0;
	int32 TrailMissingFrames = 0;
	int32 UnwatchedAfterClose = 0;
	int32 WatchRefrozenFrames = 0;
	int32 WatchMissingFrames = 0;
	int32 OrderHeldFrames = 0;
	int32 LiveWindowCut = 0;
	int32 RestoreCarriedAtEnd = 0;
	int32 RestoreInheritedAtStart = 0;
	int32 ObserveUnresolved = 0;
	int32 TrailDetaches = 0;
	int32 TrailDetachesAtNextFire = 0;
	int32 GraceFrames = 0;
	int32 ReopensInGrace = 0;
	int32 ReopensAfterDetach = 0;
	int32 ReopenUnrecoverableFrames = 0;
	int32 CrossTalkSuppressed = 0;
	int32 ForcedAuthorityFrames = 0;
	int32 LateReceiptAfterForce = 0;
	int32 InheritedMaskRecords = 0;

	int32 LabelAaMethod = 0;
	bool bLabelTemporalAa = false;
	FString LabelTemporalSource;
	uint32 LabelViewMethods = 0;
	bool bLabelViewUnknown = false;
	bool bLabelUpscaler = false;
	struct FFireWindowTrack
	{
		FAutoLiveFireInfo Fire;
		AnomalyLabel::FFrozenFireGeometry Geometry;
		AnomalyLabelSync::FEventTransitionTrack Track;
	};
	TMap<FString, FFireWindowTrack> FireWindowTracks;
	int32 LabelOnCvar = -1;
	int32 LabelOffCvar = -1;
	int32 LabelHideCvar = -1;
	int32 LabelOnFrames = 0;
	int32 LabelOffFrames = 0;
	int32 LabelHideFrames = 0;
	int32 LabelTransitionEntries = 0;
	int32 LabelTransitionFrames = 0;
	int32 LabelSuppressedEntries = 0;
	TMap<FString, AnomalyLabelSync::FEventTransitionTrack> TransitionTracks;
	struct FHideTrack
	{
		FAutoLiveFireInfo Fire;
		AnomalyLabel::FFrozenFireGeometry Geometry;
		AnomalyLabelSync::FHideReturnTrack Track;
	};
	TMap<FString, FHideTrack> HideTracks;
	TMap<FString, AnomalyStuckMipWindow::TPartialEdgeTrack<TArray<AnomalyStuckMipWindow::FSIRange>>> PartialTracks;
	int32 LabelReasonEntries[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	TArray<FAutoLiveFireInfo> SettleRevertedFires;
	TArray<AnomalyLabel::FFrozenFireGeometry> SettleRevertedGeometry;
	TSet<int32> SettleFrameSet;
	struct FPieSettleSlot
	{
		FAutoLiveFireInfo Fire;
		bool bLabelled = false;
	};
	TMap<FString, FPieSettleSlot> PieSettleSlots;
	bool bPieEndSettleActive = false;
	int32 PieEndSettleFrames = 0;
	int32 UnlabelledActiveEntries = 0;
	int64 InstalledChecks = 0;
	uint64 InstalledCheckCycles = 0;
	uint64 InstalledCheckMaxCycles = 0;
	int64 NaniteChecks = 0;
	int64 ConditionTimedFrames = 0;
	uint64 InstallFrameCyclesSum = 0;
	uint64 InstallFrameCyclesMax = 0;
	uint64 NaniteFrameCyclesSum = 0;
	uint64 NaniteFrameCyclesMax = 0;
	int32 LabelEffectPartialFrames = 0;
	int32 NaniteMidEventReverts = 0;
	int32 NaniteMidEventEvents = 0;
	bool bConditionWindowOpen = false;
	bool bConditionWindowSampled = false;
	uint64 WindowInstallCycles = 0;
	uint64 WindowNaniteCycles = 0;
	TMap<FName, uint8> InstallCache;
	TMap<const AActor*, uint8> NaniteCache;
	TSet<FString> NaniteRevertRequested;
	struct FPendingNaniteRevert
	{
		FName Id;
		uint64 StartFrame = 0;
		FString Target;
	};
	TArray<FPendingNaniteRevert> PendingNaniteReverts;

	struct FCarriedTransition
	{
		FString Key;
		FAutoLiveFireInfo Fire;
		AnomalyLabelSync::FEventTransitionTrack Track;
		bool bDetachedTail = false;
	};
	TArray<FCarriedTransition> CarriedTransitions;
	TMap<FString, FFireWindowTrack> CarriedFireWindowTracks;
	TMap<FString, FHideTrack> CarriedHideTracks;
	TArray<FAutoLiveFireInfo> CarriedTailFires;
	int32 CarriedTransitionTracksIn = 0;
	int32 CarriedHideTracksIn = 0;
	int32 SyncFramesWritten = 0;
	int32 SyncPositiveFramesWritten = 0;
	struct FFrozenAnchor
	{
		FString CamPath;
		FString NodePath;
		FString AssetName;
		FString ComponentClass;
		FVector BoundsOrigin = FVector::ZeroVector;
		FVector BoundsExtent = FVector::ZeroVector;
		FSelectionProvenance Provenance;
		bool bTerrain = false;
		FString TerrainRule;
	};
	TMap<FString, FFrozenAnchor> FrozenAnchors;

	void ResetLabelSync()
	{
		bLabelTemporalAa = false;
		LabelTemporalSource.Reset();
		LabelViewMethods = 0;
		bLabelViewUnknown = false;
		bLabelUpscaler = false;
		FireWindowTracks.Reset();
		SyncFramesWritten = 0;
		SyncPositiveFramesWritten = 0;
		FrozenAnchors.Reset();
		LabelTransitionEntries = 0;
		LabelTransitionFrames = 0;
		LabelSuppressedEntries = 0;
		TransitionTracks.Reset();
		HideTracks.Reset();
		PartialTracks.Reset();
		CarriedTailFires.Reset();
		for (int32 b = 0; b < AnomalyLabelSync::NumReasons; ++b) { LabelReasonEntries[b] = 0; }
		SettleRevertedFires.Reset();
		SettleRevertedGeometry.Reset();
		SettleFrameSet.Reset();
		PieSettleSlots.Reset();
		bPieEndSettleActive = false;
		PieEndSettleFrames = 0;
		UnlabelledActiveEntries = 0;
		InstalledChecks = 0;
		InstalledCheckCycles = 0;
		InstalledCheckMaxCycles = 0;
		NaniteChecks = 0;
		ConditionTimedFrames = 0;
		InstallFrameCyclesSum = 0;
		InstallFrameCyclesMax = 0;
		NaniteFrameCyclesSum = 0;
		NaniteFrameCyclesMax = 0;
		LabelEffectPartialFrames = 0;
		NaniteMidEventReverts = 0;
		NaniteMidEventEvents = 0;
		bConditionWindowOpen = false;
		bConditionWindowSampled = false;
		WindowInstallCycles = 0;
		WindowNaniteCycles = 0;
		InstallCache.Reset();
		NaniteCache.Reset();
		NaniteRevertRequested.Reset();
		PendingNaniteReverts.Reset();
		CarriedTransitionTracksIn = 0;
		CarriedHideTracksIn = 0;
	}

	int32 TransitionOutOfOrder() const
	{
		int32 N = 0;
		for (const TPair<FString, AnomalyLabelSync::FEventTransitionTrack>& KV : TransitionTracks)
		{
			N += KV.Value.OutOfOrder;
		}
		return N;
	}

	void ResetRenderTruth()
	{
		Trails.Reset();
		ProductsUnrecoverableSI.Reset();
		TrailDetaches = 0;
		TrailDetachesAtNextFire = 0;
		GraceFrames = 0;
		ReopensInGrace = 0;
		ReopensAfterDetach = 0;
		ReopenUnrecoverableFrames = 0;
		CrossTalkSuppressed = 0;
		ForcedAuthorityFrames = 0;
		LateReceiptAfterForce = 0;
		InheritedMaskRecords = 0;
		RenderTruthKeepAlive.Reset();
		EventTextures.Reset();
		ContaminatedFromSI.Reset();
		BoundResource.Reset();
		ReplacedLogged.Reset();
		RenderResultBySI.Reset();
		ObserveQueue.Reset();
		DeferredMasks.Reset();
		MaskGatedTags.Reset();
		ContaminatedFrames = 0;
		ResourceReplacedFrames = 0;
		TrailReopens = 0;
		TrailMissingFrames = 0;
		UnwatchedAfterClose = 0;
		WatchRefrozenFrames = 0;
		WatchMissingFrames = 0;
		OrderHeldFrames = 0;
		LiveWindowCut = 0;
		RestoreCarriedAtEnd = 0;
		RestoreInheritedAtStart = 0;
		ObserveUnresolved = 0;
		RenderRecordFrames = 0;
		RenderHeldFrames = 0;
		RenderUnknownFrames = 0;
		RenderRecordMissingFrames = 0;
		TrailingFrames = 0;
		TrailingLabelledFrames = 0;
		SettleTailFrames = 0;
		TrailsOpened = 0;
		TrailsClosed = 0;
		RestoreUnresolved = 0;
		RestoreUnresolvedAtEnd = 0;
		GtMirrorDisagreeFrames = 0;
		MaskDeferredDropped = 0;
		ObserveForced = 0;
	}

	FStuckTrail* FindTrail(const FString& Key)
	{
		return Trails.FindByPredicate([&Key](const FStuckTrail& T) { return T.Key == Key; });
	}
#endif
};

#if ANOMALY_CAPTURE
namespace
{
	constexpr int32 GTargetMaskMaxHoldTicks = 4;

	constexpr int32 GExposureDipWindowFrames = 8;
	constexpr int32 GExposureDipSampleStride = 3;
	constexpr double GExposureDipDropFraction = 0.04;

	constexpr int32 GMaskPairingProbeTag = AnomalyStencilTag::ReservedStencilMax;
	const FVector GMaskPairingProbePosA(-900.0, -250.0, 260.0);
	const FVector GMaskPairingProbePosB(-900.0,  250.0, 260.0);

	constexpr float GAnomalyDefaultFarPlane = 1000000.0f;

	constexpr double GFpsStampTolerance = 0.02;
	constexpr double GPaceCoarseSleepMarginSec = 0.0015;
	constexpr int32 GEarlyPacingWarnMinFrames = 30;

	FString ResolveCameraPath(UWorld* World)
	{
		if (APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr)
		{
			if (AActor* VT = PC->GetViewTarget())
			{
				return VT->GetPathName();
			}
			if (PC->PlayerCameraManager)
			{
				return PC->PlayerCameraManager->GetPathName();
			}
		}
		return FString();
	}

	void ResolveNodeIdentity(const AActor* Actor, FString& OutAssetName, FString& OutComponentClass,
		FVector& OutBoundsOrigin, FVector& OutBoundsExtent)
	{
		OutAssetName.Reset();
		OutComponentClass.Reset();
		OutBoundsOrigin = FVector::ZeroVector;
		OutBoundsExtent = FVector::ZeroVector;
		if (!Actor)
		{
			return;
		}

		TArray<UMeshComponent*> Meshes;
		Actor->GetComponents<UMeshComponent>(Meshes);
		for (UMeshComponent* Mesh : Meshes)
		{
			if (!Mesh || !Mesh->IsVisible() || !AnomalyViewport::IsInEventComponentScope(Mesh))
			{
				continue;
			}
			if (const UStaticMeshComponent* SM = Cast<UStaticMeshComponent>(Mesh))
			{
				if (const UStaticMesh* Asset = SM->GetStaticMesh())
				{
					OutAssetName = Asset->GetName();
				}
			}
			else if (const USkinnedMeshComponent* SK = Cast<USkinnedMeshComponent>(Mesh))
			{
				if (const UObject* Asset = SK->GetSkinnedAsset())
				{
					OutAssetName = Asset->GetName();
				}
			}
			OutComponentClass = Mesh->GetClass()->GetName();
			if (!OutAssetName.IsEmpty())
			{
				break;
			}
		}

		FBox Box(ForceInit);
		if (AnomalyViewport::GetActorRenderableBounds(Actor, Box))
		{
			OutBoundsOrigin = Box.GetCenter();
			OutBoundsExtent = Box.GetExtent();
		}
		else
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture: '%s' has NO renderable geometry component (no static or skinned mesh), so node.bounds is ")
				TEXT("left at zero rather than reporting a collision or visualisation primitive. An event on a target ")
				TEXT("that draws nothing is worth looking at."),
				*GetNameSafe(Actor));
		}
	}

	void MapAnomalyToClient(FName Id, bool bTerrain, FString& OutType, FString& OutSubtype)
	{
		if (Id == FName(TEXT("blinking")))
		{
			OutType = TEXT("blink");
			OutSubtype = bTerrain ? AnomalyTerrain::TerrainBlinkSubtype() : AnomalyTerrain::DefaultBlinkSubtype();
		}
		else
		{
			OutType = Id.ToString();
			OutSubtype = Id.ToString();
		}
	}

	using EAnomalyActiveSource = AnomalyActiveSource::ESource;

	EAnomalyActiveSource ResolveAnomalyActiveSource(FName Id, bool& bOutKnownId)
	{
		static const TMap<FName, EAnomalyActiveSource> SourceById = []()
		{
			TMap<FName, EAnomalyActiveSource> Map;
			int32 Num = 0;
			const AnomalyActiveSource::FEntry* Entries = AnomalyActiveSource::Table(Num);
			for (int32 i = 0; i < Num; ++i)
			{
				Map.Add(FName(ANSI_TO_TCHAR(Entries[i].Id)), Entries[i].Source);
			}
			return Map;
		}();
		const EAnomalyActiveSource* Found = SourceById.Find(Id);
		bOutKnownId = (Found != nullptr);
		return Found ? *Found : EAnomalyActiveSource::FireWindow;
	}

	const TCHAR* DescribeActiveSource(EAnomalyActiveSource Source)
	{
		switch (Source)
		{
		case EAnomalyActiveSource::ActorHidden:  return TEXT("actor-hidden");
		case EAnomalyActiveSource::AnomalyState: return TEXT("anomaly-state");
		default:                                 return TEXT("fire-window");
		}
	}
}
#endif


UAnomalyCaptureSubsystem::UAnomalyCaptureSubsystem()
{
	Async = MakeUnique<FAnomalyCaptureAsyncState>();
}

UAnomalyCaptureSubsystem::UAnomalyCaptureSubsystem(FVTableHelper& Helper) : Super(Helper) {}

UAnomalyCaptureSubsystem::~UAnomalyCaptureSubsystem() = default;

bool UAnomalyCaptureSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UAnomalyCaptureSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UAnomalyCaptureSubsystem, STATGROUP_Tickables);
}

#if ANOMALY_CAPTURE
static EAnomalyMaskReduceMode GMaskReduceMode = EAnomalyMaskReduceMode::Gpu;
static bool GMaskReduceFromIni = false;
static bool GMaskReduceFromConsole = false;

static bool ParseMaskReduceMode(const FString& In, EAnomalyMaskReduceMode& Out)
{
	if (In.Equals(TEXT("gpu"), ESearchCase::IgnoreCase)) { Out = EAnomalyMaskReduceMode::Gpu; return true; }
	if (In.Equals(TEXT("cpu"), ESearchCase::IgnoreCase)) { Out = EAnomalyMaskReduceMode::Cpu; return true; }
	if (In.Equals(TEXT("both"), ESearchCase::IgnoreCase)) { Out = EAnomalyMaskReduceMode::Both; return true; }
	return false;
}

static const TCHAR* DescribeMaskReduceSource()
{
	if (GMaskReduceFromConsole)
	{
		return TEXT("IAI.Capture.MaskReduce (console)");
	}
	if (GMaskReduceFromIni)
	{
		return TEXT("DefaultGame.ini [AnomalyCapture] MaskReduceDefault");
	}
	return TEXT("COMPILED DEFAULT (gpu)");
}
#endif

void UAnomalyCaptureSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
#if ANOMALY_CAPTURE
	RegisterBenchStuckMipLevers();
	MaskEndFrameHandle = FCoreDelegates::OnEndFrame.AddUObject(this, &UAnomalyCaptureSubsystem::OnEndFrameMaskSample);
	MaskWorldTickEndHandle = FWorldDelegates::OnWorldTickEnd.AddUObject(this, &UAnomalyCaptureSubsystem::OnWorldTickEndCombined);
	bool bConfigDelivery = false;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bDeliveryModeDefault"), bConfigDelivery, GGameIni))
	{
		bDeliveryMode = bConfigDelivery;
	}
	FString ConfigClock;
	if (GConfig && GConfig->GetString(TEXT("AnomalyCapture"), TEXT("ContentClockDefault"), ConfigClock, GGameIni))
	{
		if (ConfigClock.Equals(TEXT("game"), ESearchCase::IgnoreCase)) { ContentClock = EContentClock::Game; }
		else if (ConfigClock.Equals(TEXT("wall"), ESearchCase::IgnoreCase)) { ContentClock = EContentClock::Wall; }
	}
	bool bConfigFocusGate = false;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bFocusGateDefault"), bConfigFocusGate, GGameIni))
	{
		bFocusGate = bConfigFocusGate;
	}
	bool bConfigSve = false;
	bool bSveFromIni = false;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bSveCaptureDefault"), bConfigSve, GGameIni))
	{
		bSveCapture = bConfigSve;
		bSveFromIni = true;
	}
	bool bConfigMask = false;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bMaskMeasureDefault"), bConfigMask, GGameIni))
	{
		bMaskMeasure = bConfigMask;
		bMaskMeasureFromIni = true;
	}
	bool bConfigCensus = false;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bSelectionCensusDefault"), bConfigCensus, GGameIni))
	{
		bCensus = bConfigCensus;
		bCensusFromIni = true;
	}
	float ConfigCensusFloor = 0.0f;
	if (GConfig && GConfig->GetFloat(TEXT("AnomalyCapture"), TEXT("CensusMinDrawnCoveragePctDefault"), ConfigCensusFloor, GGameIni))
	{
		CensusFloorPct = FMath::Clamp(ConfigCensusFloor, 0.0f, 100.0f);
		bCensusFloorFromIni = true;
	}
	float ConfigCensusCeiling = 0.0f;
	if (GConfig && GConfig->GetFloat(TEXT("AnomalyCapture"), TEXT("CensusMaxDrawnCoveragePctDefault"), ConfigCensusCeiling, GGameIni))
	{
		CensusCeilingPct = FMath::Clamp(ConfigCensusCeiling, -1.0f, 100.0f);
		bCensusCeilingFromIni = true;
	}
	int32 ConfigCensusAge = 0;
	if (GConfig && GConfig->GetInt(TEXT("AnomalyCapture"), TEXT("CensusMaxVerdictAgeTicksDefault"), ConfigCensusAge, GGameIni))
	{
		CensusMaxVerdictAgeTicks = FMath::Clamp(ConfigCensusAge, 0, 600);
		bCensusMaxAgeFromIni = true;
	}
	bool bConfigCensusTranslucent = true;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bCensusExcludeTranslucentDefault"), bConfigCensusTranslucent, GGameIni))
	{
		bCensusExcludeTranslucent = bConfigCensusTranslucent;
		bCensusTranslucentFromIni = true;
	}
	bool bConfigTargetMask = true;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bTargetMaskDefault"), bConfigTargetMask, GGameIni))
	{
		bTargetMask = bConfigTargetMask;
		bTargetMaskFromIni = true;
	}
	bool bConfigShaderPrewarm = true;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bShaderPrewarmDefault"), bConfigShaderPrewarm, GGameIni))
	{
		bShaderPrewarm = bConfigShaderPrewarm;
		bShaderPrewarmFromIni = true;
	}
	bool bConfigCensusTranslucentWriters = false;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bCensusIncludeTranslucentCustomDepthWritersDefault"), bConfigCensusTranslucentWriters, GGameIni))
	{
		bCensusIncludeTranslucentWriters = bConfigCensusTranslucentWriters;
		bCensusTranslucentWritersFromIni = true;
	}
	if (!GMaskReduceFromConsole)
	{
		GMaskReduceMode = EAnomalyMaskReduceMode::Gpu;
		GMaskReduceFromIni = false;
		FString ConfigMaskReduce;
		if (GConfig && GConfig->GetString(TEXT("AnomalyCapture"), TEXT("MaskReduceDefault"), ConfigMaskReduce, GGameIni))
		{
			EAnomalyMaskReduceMode ParsedMode;
			if (ParseMaskReduceMode(ConfigMaskReduce, ParsedMode))
			{
				GMaskReduceMode = ParsedMode;
				GMaskReduceFromIni = true;
			}
			else
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(mask): m34 MaskReduceDefault '%s' is not one of gpu|cpu|both and is REFUSED ")
					TEXT("(G144: an unrecognised value never silently becomes a default). The compiled default ")
					TEXT("gpu stands."),
					*ConfigMaskReduce);
			}
		}
	}
	int32 ConfigOutputHeight = 0;
	if (GConfig && GConfig->GetInt(TEXT("AnomalyCapture"), TEXT("CaptureOutputHeightDefault"), ConfigOutputHeight, GGameIni))
	{
		OutputHeightIni = ConfigOutputHeight;
		bOutputHeightFromIni = true;
	}
	int32 ConfigObservableMin = 0;
	if (GConfig && GConfig->GetInt(TEXT("AnomalyCapture"), TEXT("ObservableMinPixels"), ConfigObservableMin, GGameIni))
	{
		ObservableMinPixels = FMath::Max(1, ConfigObservableMin);
		bObservableMinFromIni = true;
	}
	bool bConfigTickPin = false;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bTickModePinDefault"), bConfigTickPin, GGameIni))
	{
		bTickPinEnabled = bConfigTickPin;
		bTickPinFromIni = true;
	}
	bool bConfigLabelsInDelivery = false;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bWriteLabelsInDeliveryDefault"), bConfigLabelsInDelivery, GGameIni))
	{
		bLabelsInDelivery = bConfigLabelsInDelivery;
		bLabelsInDeliveryFromIni = true;
	}
	int32 ConfigRunLog = -1;
	if (GConfig && GConfig->GetInt(TEXT("AnomalyCapture"), TEXT("RunLogDefault"), ConfigRunLog, GGameIni))
	{
		RunLogIni = FMath::Clamp(ConfigRunLog, -1, 1);
		bRunLogFromIni = true;
	}
	bool bConfigRunLogVerbose = false;
	if (GConfig && GConfig->GetBool(TEXT("AnomalyCapture"), TEXT("bRunLogVerboseDefault"), bConfigRunLogVerbose, GGameIni))
	{
		bRunLogVerbose = bConfigRunLogVerbose;
		bRunLogVerboseFromIni = true;
	}
	UE_LOG(LogAnomalyCapture, Log, TEXT("AnomalyCapture subsystem initialized (idle Ã¢â‚¬â€ use IAI.Capture.Start). Delivery mode: %s. Content clock: %s. Focus gate: %s. Grab point: %s (%s), default from %s."),
		bDeliveryMode ? TEXT("ON (client-facing output only)") : TEXT("off (full fidelity)"),
		ContentClock == EContentClock::Game ? TEXT("game (stamp target fps)") : TEXT("wall (stamp sustained on slow runs)"),
		bFocusGate ? TEXT("on (start waits for game-window focus)") : TEXT("off (start begins immediately)"),
		DescribeGrabPoint(),
		bSveCapture ? TEXT("scene colour, pre-Slate Ã¢â‚¬â€ UI EXCLUDED") : TEXT("presented backbuffer Ã¢â‚¬â€ UI INCLUDED"),
		bSveFromIni
			? TEXT("DefaultGame.ini [AnomalyCapture] bSveCaptureDefault")
			: TEXT("S4 COMPILED-IN DEFAULT (SVE, UI-free); no ini key present; IAI.Capture.SVE 0 selects the backbuffer/UI-on path"));
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(mask): m27/m41 EFFECTIVE AT INIT - mask %s, from %s. m41 flipped the COMPILED default ON: ")
		TEXT("a missing ini key now DOWNGRADES PROVENANCE rather than silently restoring m25 labelling, which ")
		TEXT("is the failure G139 exists to make visible. Mask off means the m26 H5 cure is INACTIVE and this ")
		TEXT("build labels exactly as m25 did."),
		bMaskMeasure ? TEXT("ON (measure, report and veto)") : TEXT("off"),
		DescribeMaskSource());
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(mask): m34 REDUCE AT INIT - maskReduce=%s, from %s. gpu reduces the visible mask to a ")
		TEXT("5 KB per-tag table ON THE GPU and reads back the table, not the surface; cpu is the NAMED BISECT ")
		TEXT("(the pre-m34 full-surface readback + render-thread scan); both runs the two side by side and ")
		TEXT("compares per armed frame (MASK-REDUCE COMPARE). The reduction is integer-atomic and BIT-EXACT ")
		TEXT("across modes. Inert while the mask itself is off."),
		LexToStringAnomalyMaskReduceMode(GMaskReduceMode), DescribeMaskReduceSource());
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(census): m36/m37/m41 AT INIT - census %s (from %s), floor=%.2f%% (from %s), ")
		TEXT("maxVerdictAgeTicks=%d, excludeTranslucent=%d, includeTranslucentWriters=%d (from %s). m41 ")
		TEXT("flipped the COMPILED default ON. The census measures DRAWN PIXELS per selection candidate ")
		TEXT("through the m26 mask + m34 reduce, UPSTREAM of selection; the armed-frame measurement and the ")
		TEXT("zero-only veto are unchanged and remain the backstop. It requires the mask and async capture; ")
		TEXT("the EFFECTIVE value for a run is echoed at IAI.Capture.Start."),
		bCensus ? TEXT("ON") : TEXT("off"), DescribeCensusSource(),
		CensusFloorPct, DescribeCensusFloorSource(),
		CensusMaxVerdictAgeTicks, bCensusExcludeTranslucent ? 1 : 0,
		bCensusIncludeTranslucentWriters ? 1 : 0, DescribeCensusTranslucentWritersSource());
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m28): OUTPUT HEIGHT AT INIT - ini level %s. 0 means NATIVE and the written frames are ")
		TEXT("byte-identical to a pre-m28 build. This is the INI LEVEL ONLY; a console override or a per-run ")
		TEXT("argument can still beat it, and the EFFECTIVE value for a run is echoed at IAI.Capture.Start."),
		bOutputHeightFromIni
			? *FString::Printf(TEXT("%d, from DefaultGame.ini [AnomalyCapture] CaptureOutputHeightDefault"), OutputHeightIni)
			: TEXT("not set; no ini key present, so the compiled default 0 (native) stands unless overridden"));
	{
		FString RunLogInitSource;
		const bool bRunLogInitEffective = ResolveRunLogEffective(RunLogInitSource);
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(runlog): m38 AT INIT - run log would be %s (%s), verboseKnob=%d (from %s). The run log is a ")
			TEXT("run-scoped copy of LogAnomaly + LogAnomalyCapture written to anomaly_log.txt beside annotation.json, ")
			TEXT("so a capture carries its own explanation and survives a log rotation. Three-state: -1 auto (mirrors ")
			TEXT("run.json - on when delivery is off), 0 off, 1 on. This is the INIT LEVEL ONLY; the EFFECTIVE value ")
			TEXT("for a run is echoed at IAI.Capture.Start."),
			bRunLogInitEffective ? TEXT("ON") : TEXT("OFF"), *RunLogInitSource,
			bRunLogVerbose ? 1 : 0,
			bRunLogVerboseFromIni
				? TEXT("DefaultGame.ini [AnomalyCapture] bRunLogVerboseDefault")
				: TEXT("COMPILED DEFAULT (off); IAI.Capture.RunLogVerbose 1 raises LogAnomaly to Verbose FOR ONE RUN and restores it"));
	}
#if WITH_EDITOR
	if (ULevelEditorPlaySettings* PlaySettings = GetMutableDefault<ULevelEditorPlaySettings>())
	{
		bSavedShowMouseControlLabel = PlaySettings->ShowMouseControlLabel;
		PlaySettings->ShowMouseControlLabel = false;
		bMouseLabelOverridden = true;
	}
#endif
#else
	UE_LOG(LogAnomalyCapture, Log, TEXT("AnomalyCapture subsystem initialized (compiled out: ANOMALY_CAPTURE=0)."));
#endif
}

void UAnomalyCaptureSubsystem::Deinitialize()
{
	bDeinitializing = true;
	StopRun();
#if ANOMALY_CAPTURE
	ClearExclusionTrailProvider();
	EndRunLog();
	if (MaskEndFrameHandle.IsValid())
	{
		FCoreDelegates::OnEndFrame.Remove(MaskEndFrameHandle);
		MaskEndFrameHandle.Reset();
	}
	if (MaskWorldTickEndHandle.IsValid())
	{
		FWorldDelegates::OnWorldTickEnd.Remove(MaskWorldTickEndHandle);
		MaskWorldTickEndHandle.Reset();
	}
	if (bNaturalLodPollOverridden)
	{
		AnomalyViewport::SetPollRadius(SavedNaturalLodPollRadius);
		bNaturalLodPollOverridden = false;
	}
	AnomalyLodTrigger::EndNaturalCaptureSession(GetWorld(), TEXT("capture_deinit"), bRunning);
	PreviewTee.Reset();
	if (Async.IsValid())
	{
		if (Async->ChangeStage.IsValid())
		{
			if (Async->ChangeStage->HasSession()) { Async->ChangeStage->CloseAndPersist(true); }
			else { Async->ChangeStage->Discard(); }
		}
		Async->PendingSnapshots.Empty();
		if (Async->Capturer.IsValid())
		{
			Async->Capturer->UnregisterBackbufferHook();
			Async->Capturer.Reset();
		}
		if (Async->SveCapturer.IsValid())
		{
			Async->SveCapturer->SetOwnerView(nullptr, nullptr);
			Async->SveCapturer->SetActive(false);
		}
		if (Async->MaskExtension.IsValid())
		{
			Async->MaskExtension->SetOwnerView(nullptr, nullptr);
		}
		if (Async->SveExtension.IsValid())
		{
			Async->SveExtension.Reset();
			FlushRenderingCommands();
		}
		Async->SveCapturer.Reset();
		if (Async->Writer.IsValid())
		{
			Async->Writer->FlushPending(AnomalyWriterProgress::StallWindowSeconds);
			Async->Writer.Reset();
		}
	}
#if WITH_EDITOR
	if (bMouseLabelOverridden)
	{
		if (ULevelEditorPlaySettings* PlaySettings = GetMutableDefault<ULevelEditorPlaySettings>())
		{
			PlaySettings->ShowMouseControlLabel = bSavedShowMouseControlLabel;
		}
		bMouseLabelOverridden = false;
	}
#endif
#endif
	Super::Deinitialize();
}

void UAnomalyCaptureSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
#if ANOMALY_CAPTURE
	if (!bRunning)
	{
		return;
	}

	if (!GChangeTeardownIssued && GChangeTeardownAt.GetValueOnGameThread() >= 0 &&
		SessionFrameIndex >= GChangeTeardownAt.GetValueOnGameThread() &&
		FParse::Param(FCommandLine::Get(), TEXT("IAIBenchFixture")) &&
		GetWorld()->GetMapName().Contains(TEXT("CB_GateLevel")))
	{
		GChangeTeardownIssued = true;
		UE_LOG(LogAnomalyCapture, Log, TEXT("Capture(m55): TEARDOWN-DEVICE actual OpenLevel at si=%d"), SessionFrameIndex);
		UGameplayStatics::OpenLevel(GetWorld(), FName(TEXT("/Game/StackOBot/Maps/MainWorld")));
		return;
	}

	if (bRunBegun)
	{
		++CaptureGameTicks;
		if (bTickPinApplied)
		{
			if (AnomalyTickPin::Read())
			{
				++TickPinReasserts;
			}
			AnomalyTickPin::Write(false);
		}
	}

	if (Phase == ECapturePhase::ArmedPending)
	{
		UWorld* World = GetWorld();
		if (!HasGameWindow(World) || IsGameWindowFocused(World))
		{
			BeginActualRun();
			return;
		}
		const double NowWall = FPlatformTime::Seconds();
		if (NowWall - LastArmWaitLogWall >= 2.0)
		{
			LastArmWaitLogWall = NowWall;
			UE_LOG(LogAnomalyCapture, Log, TEXT("Capture armed Ã¢â‚¬â€ still waiting for game-window focus (%.0fs)."), NowWall - ArmWaitStartWall);
		}
		if (FocusWaitTimeoutSeconds > 0.0 && NowWall - ArmWaitStartWall >= FocusWaitTimeoutSeconds)
		{
			UE_LOG(LogAnomalyCapture, Warning, TEXT("Capture armed Ã¢â‚¬â€ game-window focus not acquired after %.0fs; starting anyway (IAI.Capture.Stop to cancel)."), FocusWaitTimeoutSeconds);
			BeginActualRun();
		}
		return;
	}

	ServicePendingNaniteReverts();

	PaceThisTick();

	SampleViewThisTick();

	if (bAsyncCapture)
	{
		ProcessCompletedFrames();
	}

	if (bWriterStallStopPending && Phase != ECapturePhase::Idle)
	{
		bWriterStallStopPending = false;
		UE_LOG(LogAnomalyCapture, Error,
			TEXT("Capture(m56): the frame writer stalled (no job completed for %.0f s); the capture run stops now. Frames not ")
			TEXT("written count as writer_timeout and run_summary.writer_stalled is true."),
			AnomalyWriterProgress::StallWindowSeconds);
		FinishRun(true);
		return;
	}

	if (bRenderTruthRun)
	{
		ServiceStuckMipTrails();
	}

	if (FrameCap > 0 && SessionFrameIndex >= FrameCap
		&& Phase != ECapturePhase::Idle && Phase != ECapturePhase::DrainTail)
	{
		if (bAsyncCapture)
		{
			Phase = ECapturePhase::DrainTail;
			PhaseFramesLeft = FMath::Max(10, ViewLagFrames + 4);
		}
		else
		{
			FinishRun(true);
			return;
		}
	}

	switch (Phase)
	{
	case ECapturePhase::TexCorruptWarm:
		if (!bTexCorruptWarmBegun)
		{
			bTexCorruptWarmBegun = true;
			AnomalyStuckMip::WarmWorldTextureCache(GetWorld());
			TexCorruptWarmDraws = AnomalyTexCorrupt::BeginWarmDraw(GetWorld());
			TexCorruptUniformKicked = AnomalyTexCorrupt::KickUniformMeasurements(GetWorld(), bTargetedMode ? TargetActorName : FString());
			TexCorruptUniformWaitFrames = 0;
		}
		if (PhaseFramesLeft > 0) { --PhaseFramesLeft; }
		++TexCorruptUniformWaitFrames;
		if (PhaseFramesLeft <= 0 && AnomalyTexCorrupt::NumUniformMeasurementsPending() > 0 && TexCorruptUniformWaitFrames < 300)
		{
			break;
		}
		if (PhaseFramesLeft <= 0)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m53): TEXTURE UNIFORMITY measured before the first captured frame - kicked %d texture(s) for %s, waited %d ")
				TEXT("uncaptured frame(s); %s. A slot whose every required texture is uniform for the drawn mode is refused texture_uniform."),
				TexCorruptUniformKicked, bTargetedMode ? *FString::Printf(TEXT("target '%s'"), *TargetActorName) : TEXT("the visible set"),
				TexCorruptUniformWaitFrames, *AnomalyTexCorrupt::DescribeUniformMeasurements());
			AnomalyTexCorrupt::EndWarmDraw();
			Phase = ECapturePhase::LeadIn;
			PhaseFramesLeft = PreFrames;
		}
		break;

	case ECapturePhase::LeadIn:
		if (PhaseFramesLeft > 0) { CaptureCurrentFrame(); --PhaseFramesLeft; }
		if (PhaseFramesLeft <= 0) { BeginFire(); }
		break;

	case ECapturePhase::SettleAfterFire:
		if (PhaseFramesLeft > 0)
		{
			CaptureCurrentFrame(bTargetGlobalHeld ? (uint8)AnomalyLabelSync::EFrameRole::Normal
				: (uint8)AnomalyLabelSync::EFrameRole::SettleAfterOnset);
			--PhaseFramesLeft;
		}
		if (PhaseFramesLeft <= 0) { Phase = ECapturePhase::Positives; PhaseFramesLeft = PositiveFrames; }
		break;

	case ECapturePhase::Positives:
		if (PhaseFramesLeft > 0)
		{
			int32 DeferredFires = 0;
			if (!bDeferredOnsetWindowStarted && BurstAwaitsDeferredOnset(DeferredFires))
			{
				CaptureCurrentFrame();
				++DeferredOnsetWaitFrames;
				AnomalyLodTriggerRule::FArmClock Clock;
				Clock.WaitedFrames = DeferredOnsetClockFrames;
				Clock.bRestarted = bDeferredOnsetClockRestarted;
				const bool bTimedOut = AnomalyLodTriggerRule::StepArmClock(Clock, BurstDeferredOnsetBegun(), ResolveBurstDeferredOnsetTimeout());
				if (Clock.bRestarted && !bDeferredOnsetClockRestarted)
				{
					++DeferredOnsetClockRestarts;
					UE_LOG(LogAnomalyCapture, Log,
						TEXT("Capture(m57): ARM CLOCK RESTART after %d pre-roll frame(s) - the held target showed its first wrong frame ")
						TEXT("(flagged or labelled), so the arm timeout (%d) counts again from here."),
						DeferredOnsetWaitFrames - 1, ResolveBurstDeferredOnsetTimeout());
				}
				DeferredOnsetClockFrames = Clock.WaitedFrames;
				bDeferredOnsetClockRestarted = Clock.bRestarted;
				if (bTimedOut)
				{
					NoteDeferredOnsetTimeout();
					BeginRevert();
				}
				break;
			}
			if (!bDeferredOnsetWindowStarted)
			{
				bDeferredOnsetWindowStarted = true;
				if (DeferredFires > 0)
				{
					DeferredOnsetPrerollMax = FMath::Max(DeferredOnsetPrerollMax, DeferredOnsetWaitFrames);
					UE_LOG(LogAnomalyCapture, Log,
						TEXT("Capture(m52): DEFERRED-ONSET window opens after %d pre-roll frame(s). A deferred-onset ")
						TEXT("anomaly's positive window starts at the FIRST frame its condition is measurably HELD, not ")
						TEXT("at the frame it was applied, so the engine's own latency is a captured NEGATIVE pre-roll ")
						TEXT("instead of silently eating labelled frames. The window is still %d frame(s) long."),
						DeferredOnsetWaitFrames, PositiveFrames);
				}
			}
			CaptureCurrentFrame();
			--PhaseFramesLeft;
			if (PhaseFramesLeft > 0 && AnomalyLodTrigger::IsNaturalModeActive(GetWorld()) && !BurstHoldsEventOpen())
			{
				if (const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
				{
					const TArray<FAutoLiveFireInfo> Live = Auto->GetLiveFires();
					bool bAllLodPopping = Live.Num() > 0;
					for (const FAutoLiveFireInfo& F : Live)
					{
						if (F.Id != FName(TEXT("lod_popping")))
						{
							bAllLodPopping = false;
							break;
						}
					}
					if (bAllLodPopping)
					{
						PhaseFramesLeft = 0;
					}
				}
			}
		}
		else if (bPositivesExtending)
		{
			CaptureCurrentFrame();
			++PositivesExtensionFramesThisBurst;
			++LodWindowExtensionFrames;
		}
		if (PhaseFramesLeft <= 0)
		{
			bPositivesExtending = BurstHoldsEventOpen();
			if (bPositivesExtending)
			{
				break;
			}
			BeginRevert();
		}
		break;

	case ECapturePhase::SettleAfterRevert:
		if (PhaseFramesLeft > 0)
		{
			CaptureCurrentFrame(bTargetGlobalHeld ? (uint8)AnomalyLabelSync::EFrameRole::Normal
				: (uint8)AnomalyLabelSync::EFrameRole::SettleAfterOffset);
			--PhaseFramesLeft;
		}
		if (PhaseFramesLeft <= 0) { Phase = ECapturePhase::PostGap; PhaseFramesLeft = PostFrames; }
		break;

	case ECapturePhase::PostGap:
		if (PhaseFramesLeft > 0) { CaptureCurrentFrame(); --PhaseFramesLeft; }
		if (PhaseFramesLeft <= 0)
		{
			++BurstsDone;
			if (BurstCount > 0 && BurstsDone >= BurstCount)
			{
				if (bAsyncCapture)
				{
					Phase = ECapturePhase::DrainTail;
					PhaseFramesLeft = FMath::Max(10, ViewLagFrames + 4);
				}
				else
				{
					FinishRun(true);
				}
			}
			else
			{
				BeginFire();
			}
		}
		break;

	case ECapturePhase::DrainTail:
		if ((Async.IsValid() && Async->PendingSnapshots.Num() == 0) || PhaseFramesLeft <= 0)
		{
			FinishRun(true);
		}
		else
		{
			--PhaseFramesLeft;
		}
		break;

	case ECapturePhase::RestoreTrail:
		CaptureCurrentFrame();
		if (!AnyStuckMipTrailGating())
		{
			Phase = ECapturePhase::PostGap;
			PhaseFramesLeft = PostFrames;
		}
		break;

	default:
		break;
	}

	FinalizeArmedLabel();
#endif
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeObservableMinSource() const
{
	if (bObservableMinOverridden)
	{
		return TEXT("IAI.Capture.ObservableMinPixels (between-runs override)");
	}
	if (bObservableMinFromIni)
	{
		return TEXT("DefaultGame.ini [AnomalyCapture] ObservableMinPixels");
	}
	return TEXT("COMPILED DEFAULT (1 = any drawn pixel counts)");
}

void UAnomalyCaptureSubsystem::SetObservableMinPixels(int32 InN)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.ObservableMinPixels: ignored mid-run (stop first)."));
		return;
	}
	if (InN < 1)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Capture.ObservableMinPixels: REFUSED value %d. The minimum is 1, which means 'any drawn ")
			TEXT("pixel counts' - the only threshold here that is not a guess. A value of 0 would make every ")
			TEXT("measured frame observable regardless of what was drawn, which is not a weaker gate but a ")
			TEXT("meaningless one."),
			InN);
		return;
	}
	ObservableMinPixels = InN;
	bObservableMinOverridden = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.ObservableMinPixels: EFFECTIVE READ-BACK = %d px, from %s. A frame's anomaly entry is ")
		TEXT("observable only if the target drew at least this many front-most pixels on THAT frame."),
		ObservableMinPixels, DescribeObservableMinSource());
}

int32 UAnomalyCaptureSubsystem::GetDeferredOnsetTimeoutFrames() const
{
	return DeferredOnsetTimeoutFrames;
}

void UAnomalyCaptureSubsystem::SetDeferredOnsetTimeoutFrames(int32 InFrames)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.DeferredOnsetTimeout: ignored mid-run (stop first)."));
		return;
	}
	if (InFrames < 1)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Capture.DeferredOnsetTimeout: REFUSED value %d. The minimum is 1: a value of 0 would abandon ")
			TEXT("every deferred-onset burst before the engine had a single frame in which to act, which reads as ")
			TEXT("'the anomaly never works' rather than as a configuration error."),
			InFrames);
		return;
	}
	DeferredOnsetTimeoutFrames = InFrames;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.DeferredOnsetTimeout: EFFECTIVE READ-BACK = %d captured pre-roll frame(s). A deferred-onset ")
		TEXT("fire that has not reached its anomalous condition by then is reverted, written manifested=false, and ")
		TEXT("counted as a hold timeout."),
		DeferredOnsetTimeoutFrames);
}

void UAnomalyCaptureSubsystem::OnWorldTickEndCombined(UWorld* World, ELevelTick TickType, float DeltaSeconds)
{
#if ANOMALY_CAPTURE
	const bool bConditionWindow = World == GetWorld() && bRunning;
	if (bConditionWindow)
	{
		OpenConditionWindow();
	}
	OnWorldTickEndMask(World, TickType, DeltaSeconds);
	OnWorldTickEndSample(World, TickType, DeltaSeconds);
	if (bConditionWindow)
	{
		CloseConditionWindow();
	}
#endif
}

void UAnomalyCaptureSubsystem::OnWorldTickEndSample(UWorld* World, ELevelTick TickType, float DeltaSeconds)
{
#if ANOMALY_CAPTURE
	if (World != GetWorld() || !bRunning)
	{
		return;
	}
	SampleDeferredActiveState();
#endif
}

void UAnomalyCaptureSubsystem::OnWorldTickEndMask(UWorld* World, ELevelTick TickType, float DeltaSeconds)
{
#if ANOMALY_CAPTURE
	if (World != GetWorld() || !bMaskMeasure || !bRunning || !Async.IsValid() || !Async->MaskExtension.IsValid())
	{
		return;
	}

	TSet<uint8> ExtraTags =
		(bCensusEffective && Async->Census.IsActive()) ? Async->Census.GetLegitTags() : TSet<uint8>();
	if (bBenchMaskPairingProbe && MaskPairingProbe.IsValid())
	{
		ExtraTags.Add((uint8)GMaskPairingProbeTag);
	}
	Async->MaskMeasure.SetExtraAssignedTags(ExtraTags);
	Async->MaskMeasure.VerifyPendingTags();
	Async->MaskExtension->EnqueueDrain();
	ReleaseTargetMaskSelfTags();
	ServiceTargetMask();
	Async->MaskMeasure.CollectResults(Async->MaskExtension.Get());

	const bool bCapturedThisTick = bTargetMaskEffective && (TargetMaskArmedTick == GFrameCounter)
		&& (TargetMaskArmedSessionIndex >= 0);
	const int32 OwnershipSessionIndex = bCapturedThisTick ? TargetMaskArmedSessionIndex : -1;
	UpdateMaskRecordLabelledWindow();
	const bool bArmedNormal = Async->MaskMeasure.ArmIfMeasurable(Async->MaskExtension.Get(), GFrameCounter, false);
	RefreshMaskTagReleasability();

	if (bCapturedThisTick)
	{
		EnsureMaskRecordsForCapturedFrame();
		StepBenchForceTagCollision(TargetMaskArmedSessionIndex);
		if (!ArmTargetMaskOwn(TargetMaskArmedSessionIndex))
		{
			TargetMaskOutcome.Add(TargetMaskArmedSessionIndex,
				FTargetMaskOutcome{ (uint8)AnomalyLabel::EAnomalyMaskState::Unmeasured, {} });
			++TargetMaskUnavailable;
		}
		if (Async->ChangeStage.IsValid()) { Async->ChangeStage->SealArm(TargetMaskArmedSessionIndex); }
		TargetMaskArmedSessionIndex = -1;
	}

	if (!bArmedNormal && bMaskProbe && !bMaskProbeFiredThisRun && !bDeliveryMode)
	{
		if (Async->MaskMeasure.ArmProbeOnHidden(Async->MaskExtension.Get(), GFrameCounter))
		{
			bMaskProbeFiredThisRun = true;
		}
	}

	if (bCensusEffective && Async->Census.IsActive())
	{
		Async->Census.Tick(World, Async->MaskExtension.Get(), bArmedNormal, Async->MaskMeasure.BuildBaseTagSet());
		if (Async->Census.ConsumeCycleJustCompleted())
		{
			RunStencilHygieneCheck(false);
		}
	}

	if (OwnershipSessionIndex >= 0)
	{
		TMap<uint8, TArray<FString>> ByValue;
		AnomalyStencilTag::GetTaggedActorsByValue(ByValue);
		int32 Shared = 0;
		FString First;
		for (const TPair<uint8, TArray<FString>>& Pair : ByValue)
		{
			if (Pair.Value.Num() > 1)
			{
				++Shared;
				if (First.IsEmpty())
				{
					First = FString::Printf(TEXT("%d carried by %s"),
						(int32)Pair.Key, *FString::Join(Pair.Value, TEXT(" AND ")));
				}
			}
		}
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(mask): TAG-OWNERS si=%d tick=%llu values=%d shared=%d [%s]"),
			OwnershipSessionIndex, (uint64)GFrameCounter, ByValue.Num(), Shared,
			*AnomalyStencilTag::DescribeOwnership(ByValue));
		if (Shared > 0)
		{
			++TagOwnerViolations;
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(mask): TAG-OWNER VIOLATION si=%d tick=%llu - %s. One stencil value is on more ")
				TEXT("than one actor at the moment this frame renders, so the per-tag reduce counts both and ")
				TEXT("target_pixels / bbox_drawn_px for that value describe TWO objects (G246). This is read ")
				TEXT("from this plugin's OWN tag map, not from allocator bookkeeping, so it sees a collision ")
				TEXT("however it was produced. MASK-TIE cannot see this: the intruder is in the reduce table ")
				TEXT("AND in the delivered PNG, so the tie reads MATCH."),
				OwnershipSessionIndex, (uint64)GFrameCounter, *First);
		}
	}
#endif
}

static constexpr uint64 GTargetMaskRequestBit = 1ull << 61;

void UAnomalyCaptureSubsystem::EnqueueTargetMaskPng(int32 SessionIndex, const TArray<uint8>& Gray, int32 W, int32 H,
	TSharedPtr<const TArray<uint8>, ESPMode::ThreadSafe> FrozenMask,
	TSharedPtr<const FAnomalyChangeReceipt, ESPMode::ThreadSafe> ChangeReceipt)
{
	if (!Async.IsValid() || !Async->Writer.IsValid() || SessionIndex < 0 || W <= 0 || H <= 0)
	{
		return;
	}
	FAnomalyAsyncWriter::FJob Job;
	Job.bGrayMask = true;
	Job.OutputDir = RunDir;
	Job.ImageRelPath = FString::Printf(TEXT("target_mask/frame_%05d.png"), SessionIndex);
	Job.FrozenMask = FrozenMask;
	Job.ChangeReceipt = ChangeReceipt;
	if (!FrozenMask.IsValid()) { Job.RawBytes = Gray; }
	Job.Width = W;
	Job.Height = H;
	Async->Writer->Enqueue(MoveTemp(Job));
}

void UAnomalyCaptureSubsystem::FoldExposureExclusion(const TArray<uint8>& Gray, int32 W, int32 H,
	const TMap<uint8, FString>* TagEvent)
{
	if (W <= 0 || H <= 0 || !TagEvent)
	{
		return;
	}
	const int64 N = (int64)W * (int64)H;
	if ((int64)Gray.Num() < N)
	{
		return;
	}

	if (ExposureExclusionW != W || ExposureExclusionH != H)
	{
		ExposureExclusionMask.Reset();
		ExposureExclusionMask.SetNumZeroed((int32)N);
		ExposureExclusionW = W;
		ExposureExclusionH = H;
		ExposureExclusionPx = 0;
		ExposureExclusionFolded.Reset();
	}

	TSet<uint8> FoldTags;
	for (const TPair<uint8, FString>& TE : *TagEvent)
	{
		if ((int32)TE.Key == GMaskPairingProbeTag)
		{
			continue;
		}
		if (ExposureExclusionFolded.Contains(TE.Value))
		{
			continue;
		}
		FoldTags.Add(TE.Key);
	}
	if (FoldTags.Num() == 0)
	{
		return;
	}

	int32 Added = 0;
	TSet<uint8> SeenTags;
	for (int64 i = 0; i < N; ++i)
	{
		const uint8 V = Gray[(int32)i];
		if (V == 0 || !FoldTags.Contains(V))
		{
			continue;
		}
		SeenTags.Add(V);
		if (ExposureExclusionMask[(int32)i] == 0)
		{
			ExposureExclusionMask[(int32)i] = 1;
			++Added;
		}
	}

	FString Names;
	for (const TPair<uint8, FString>& TE : *TagEvent)
	{
		if (SeenTags.Contains(TE.Key))
		{
			ExposureExclusionFolded.Add(TE.Value);
			Names += FString::Printf(TEXT(" %s(tag %d)"), *TE.Value, (int32)TE.Key);
		}
	}

	if (Added == 0)
	{
		return;
	}
	ExposureExclusionPx += Added;

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m49b): EXPOSURE EXCLUSION GREW +%d px to %d of %lld (%.2f%% of frame) from [%s ]. ")
		TEXT("m48's whole-picture mean is computed a SECOND time over the complement of this region, and a ")
		TEXT("frame is marked exposure_dip only if BOTH means fall more than the threshold below their own ")
		TEXT("rolling window. The region is STICKY for the run and is folded ONCE per event, because the ")
		TEXT("comparison is only sound if the SAME pixels are excluded from the frame and from its window - ")
		TEXT("excluding on the current frame alone compares A against a window of ((N-S)A + SB)/N, which is ")
		TEXT("the same size of step as the one it was meant to remove."),
		Added, ExposureExclusionPx, N,
		N > 0 ? (100.0 * (double)ExposureExclusionPx / (double)N) : 0.0, *Names);
}

void UAnomalyCaptureSubsystem::ReleaseTargetMaskSelfTags()
{
	if (TargetMaskSelfTagged.Num() == 0 || TargetMaskSelfTaggedTick == GFrameCounter)
	{
		return;
	}
	for (const TWeakObjectPtr<AActor>& Weak : TargetMaskSelfTagged)
	{
		if (AActor* Actor = Weak.Get())
		{
			AnomalyStencilTag::RestoreActor(Actor);
			++TargetMaskTagFlips;
		}
	}
	TargetMaskSelfTagged.Reset();
}

void UAnomalyCaptureSubsystem::EnsureMaskRecordsForCapturedFrame()
{
	if (!Async.IsValid() || !bMaskMeasure)
	{
		return;
	}
	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	if (!Auto)
	{
		return;
	}
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
	{
		if (!AnomalyStuckMipWindow::NeedsMaskRecordAtArm(true, false, bRenderTruthRun))
		{
			continue;
		}
		FAnomalyMaskRecord* Rec =
			Async->MaskMeasure.FindOrAddRecord(F.Id, F.Target, F.StartFrame, const_cast<AActor*>(F.TargetActor.Get()));
		if (Rec)
		{
			Rec->bAwaitLabelled = Injector && Injector->DoesAnomalyHaveDeferredOnset(F.Id);
		}
	}
	for (const FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
	{
		if (!AnomalyStuckMipWindow::NeedsMaskRecordAtArm(false, Trail.Window.AttachedForProducts(), bRenderTruthRun))
		{
			continue;
		}
		const FAutoLiveFireInfo& F = Trail.Fire;
		const bool bExisted = Async->MaskMeasure.FindRecord(F.Id, F.Target, F.StartFrame) != nullptr;
		FAnomalyMaskRecord* Rec =
			Async->MaskMeasure.FindOrAddRecord(F.Id, F.Target, F.StartFrame, const_cast<AActor*>(F.TargetActor.Get()));
		if (Rec && !bExisted)
		{
			Rec->bAwaitLabelled = Injector && Injector->DoesAnomalyHaveDeferredOnset(F.Id);
			++Async->InheritedMaskRecords;
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m52): MASK RECORD FOR TRAIL event=%s target=%s tag=%d inherited=%d - the trailing event had no ")
				TEXT("mask record in this run (the run's mask ledger starts empty and records were made only for live fires), ")
				TEXT("so it is created BEFORE this frame's mask is armed and the frame's target mask carries the event's tag."),
				*Trail.Key, *F.Target, (int32)Rec->Tag, Trail.Window.bInherited ? 1 : 0);
		}
	}
}

void UAnomalyCaptureSubsystem::UpdateMaskRecordLabelledWindow()
{
	if (!Async.IsValid() || !bMaskMeasure)
	{
		return;
	}
	Async->MaskMeasure.ClearLabelledThisTick();
	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	if (!Auto)
	{
		return;
	}
	for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
	{
		Async->MaskMeasure.SetRecordLabelledThisTick(F.Id, F.Target, F.StartFrame, IsFireLabelledThisFrame(F));
	}
}

bool UAnomalyCaptureSubsystem::ArmTargetMaskOwn(int32 SessionIndex)
{
	if (!Async.IsValid() || !Async->MaskExtension.IsValid())
	{
		return false;
	}

	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	if (!Auto)
	{
		return false;
	}

	TArray<AActor*> Visible;
	TArray<uint8> Tags;
	TSet<uint8> LiveTags;
	TMap<uint8, FString> TagEvent;
	int32 ScanFires = 0;
	int32 ScanLabelled = 0;
	int32 ScanWithRecord = 0;
	TArray<FAutoLiveFireInfo> ArmFires = Auto->GetLiveFires();
	if (bRenderTruthRun)
	{
		for (const FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
		{
			if (Trail.Window.AttachedForProducts())
			{
				ArmFires.Add(Trail.Fire);
			}
		}
	}
	TSet<uint8> GatedTags;
	for (const FAutoLiveFireInfo& F : ArmFires)
	{
		++ScanFires;
		AActor* Actor = F.TargetActor.Get();
		if (!Actor)
		{
			continue;
		}
		const bool bGated = IsRenderTruthFire(F);
		if (!bGated && !IsFireLabelledThisFrame(F))
		{
			continue;
		}
		++ScanLabelled;
		for (const FAnomalyMaskRecord& R : Async->MaskMeasure.GetRecords())
		{
			if (R.Id == F.Id && R.Target == F.Target && R.StartFrame == F.StartFrame && R.Tag != 0)
			{
				++ScanWithRecord;
				LiveTags.Add(R.Tag);
				if (bGated)
				{
					GatedTags.Add(R.Tag);
				}
				TagEvent.Add(R.Tag, FString::Printf(TEXT("%s@%llu"), *R.Id.ToString(), R.StartFrame));
				if (!Actor->IsHidden())
				{
					Visible.Add(Actor);
					Tags.Add(R.Tag);
				}
				break;
			}
		}
	}

	bool bProbeForcesArm = false;
	if (bBenchMaskPairingProbe && MaskPairingProbe.IsValid())
	{
		LiveTags.Add((uint8)GMaskPairingProbeTag);
		bProbeForcesArm = true;
	}

	if (Visible.Num() == 0 && !bProbeForcesArm)
	{
		if (ScanFires > 0)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m44): TARGET MASK NOT ARMED session_index=%d scanned fires=%d labelled=%d ")
				TEXT("withRecord=%d visible=%d. A bare 'not armed' cannot be diagnosed; these counts say ")
				TEXT("WHICH stage refused. Silent when there are no live fires, because not arming is ")
				TEXT("then the correct behaviour."),
				SessionIndex, ScanFires, ScanLabelled, ScanWithRecord, Visible.Num());
		}
		return false;
	}

	int32 TaggedCount = 0;
	for (int32 i = 0; i < Visible.Num(); ++i)
	{
		FString Before;
		bool bForeign = false;
		for (const UActorComponent* AC : Visible[i]->GetComponents())
		{
			if (const UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(AC))
			{
				Before += FString::Printf(TEXT(" %d/%d"),
					Prim->bRenderCustomDepth ? 1 : 0, Prim->CustomDepthStencilValue);
				if (Prim->bRenderCustomDepth && Prim->CustomDepthStencilValue != (int32)Tags[i])
				{
					bForeign = true;
				}
			}
		}
		const bool bWasTagged = AnomalyStencilTag::IsAnyComponentTagged(Visible[i]);
		if (bForeign)
		{
			++TargetMaskEventRetags;
		}
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m44): TAG-OWNERSHIP session_index=%d actor=%s eventTag=%d alreadyTagged=%d ")
			TEXT("foreignValue=%d before(customDepth/stencil)=[%s ]. An actor under a live fire belongs ")
			TEXT("to its EVENT: a foreign value here means the reduce, which filters on eventTag, would ")
			TEXT("have found nothing for this event on this frame."),
			SessionIndex, *Visible[i]->GetName(), (int32)Tags[i], bWasTagged ? 1 : 0,
			bForeign ? 1 : 0, *Before);

		if (AnomalyStencilTag::TagActor(Visible[i], (int32)Tags[i]) > 0)
		{
			if (!bWasTagged)
			{
				TargetMaskSelfTagged.Add(Visible[i]);
				TargetMaskSelfTaggedTick = GFrameCounter;
				++TargetMaskTagFlips;
			}
			++TaggedCount;
		}
	}

	if (TaggedCount == 0 && !bProbeForcesArm)
	{
		return false;
	}

	const uint64 RequestId = GTargetMaskRequestBit | (++TargetMaskOwnSerial);
	Async->MaskExtension->SetAssignedTags(Async->MaskMeasure.BuildAssignedTagSet());
	FAnomalyChangeIssuePtr ChangeIssue;
	if (Async->ChangeStage.IsValid())
	{
		ChangeIssue = Async->ChangeStage->FindIssue(SessionIndex);
		Async->ChangeStage->ExpectMask(SessionIndex);
	}
	Async->MaskExtension->ArmMask(RequestId, true, ChangeIssue);
	TargetMaskPendingSessionIndex.Add(RequestId, SessionIndex);
	TargetMaskPendingTags.Add(RequestId, LiveTags);
	TargetMaskPendingTagEvent.Add(RequestId, MoveTemp(TagEvent));
	if (GatedTags.Num() > 0)
	{
		Async->MaskGatedTags.Add(RequestId, MoveTemp(GatedTags));
	}
	return true;
}

void UAnomalyCaptureSubsystem::ServiceTargetMask()
{
	if (!bTargetMaskEffective || !Async.IsValid() || !Async->MaskExtension.IsValid()
		|| TargetMaskPendingSessionIndex.Num() == 0)
	{
		return;
	}

	TArray<uint64> Ready;
	for (const TPair<uint64, int32>& Pair : TargetMaskPendingSessionIndex)
	{
		FAnomalyMaskResult Result;
		int32 CarriedAge = 0;
		if (FAnomalyCaptureAsyncState::FDeferredMask* Deferred = Async->DeferredMasks.Find(Pair.Key))
		{
			Result = MoveTemp(Deferred->Result);
			CarriedAge = Deferred->AgeTicks;
			Async->DeferredMasks.Remove(Pair.Key);
		}
		else if (!Async->MaskExtension->TakeMaskResult(Pair.Key, Result, true))
		{
			continue;
		}

		TSet<uint8> DroppedGated;
		if (const TSet<uint8>* Gated = Async->MaskGatedTags.Find(Pair.Key))
		{
			const TMap<FString, FAnomalyCaptureAsyncState::FRenderEventResult>* FrameResults =
				Async->RenderResultBySI.Find(Pair.Value);
			if (!FrameResults || IsRenderOrderPending(Pair.Value))
			{
				FAnomalyCaptureAsyncState::FDeferredMask& Hold = Async->DeferredMasks.Add(Pair.Key);
				Hold.Result = MoveTemp(Result);
				Hold.AgeTicks = CarriedAge;
				continue;
			}
			FrameResults = Async->RenderResultBySI.Find(Pair.Value);
			const TMap<uint8, FString>* GatedTagEvent = TargetMaskPendingTagEvent.Find(Pair.Key);
			for (uint8 Tag : *Gated)
			{
				const FString* Key = GatedTagEvent ? GatedTagEvent->Find(Tag) : nullptr;
				const FAnomalyCaptureAsyncState::FRenderEventResult* EventResult = Key ? FrameResults->Find(*Key) : nullptr;
				if (!EventResult || !AnomalyStuckMipWindow::IsMember(EventResult->Membership))
				{
					DroppedGated.Add(Tag);
				}
			}
		}
		Ready.Add(Pair.Key);

		const TSet<uint8>* LiveTagsPtr = TargetMaskPendingTags.Find(Pair.Key);
		TSet<uint8> EventTags = LiveTagsPtr ? *LiveTagsPtr : TSet<uint8>();
		for (uint8 Tag : DroppedGated)
		{
			EventTags.Remove(Tag);
		}
		const TMap<uint8, FString>* TagEventPtr = TargetMaskPendingTagEvent.Find(Pair.Key);

		const int32 W = Result.ViewRectSize.X;
		const int32 H = Result.ViewRectSize.Y;
		if (W <= 0 || H <= 0 || Result.MaskPixels.Num() < (int64)W * (int64)H)
		{
			if (Async->ChangeStage.IsValid()) { Async->ChangeStage->Mask(Result.ChangeReceipt, nullptr, false); }
			++TargetMaskUnavailable;
			TargetMaskOutcome.Add(Pair.Value,
				FTargetMaskOutcome{ (uint8)AnomalyLabel::EAnomalyMaskState::Unmeasured, {} });
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m43): TARGET MASK UNAVAILABLE for session_index %d (id=%llu, %dx%d, pixels=%d). ")
				TEXT("The labels row for this frame carries mask_file:null - NOT MEASURED, which is a different ")
				TEXT("fact from a blank mask."),
				Pair.Value, Pair.Key, W, H, Result.MaskPixels.Num());
			continue;
		}

		TargetMaskW = W;
		TargetMaskH = H;

		TArray<uint8> Gray = MoveTemp(Result.MaskPixels);
		const int32 N = W * H;
		int32 KeptPixels = 0;
		for (int32 i = 0; i < N; ++i)
		{
			const uint8 V = Gray[i];
			if (V != 0 && !EventTags.Contains(V))
			{
				Gray[i] = 0;
			}
			else if (V != 0)
			{
				++KeptPixels;
			}
		}

		for (uint8 Tag : EventTags)
		{
			if (const FAnomalyMaskTagResult* R = Result.TagResults.Find(Tag))
			{
				if (R->Count > 0)
				{
					const FString* EventId = TagEventPtr ? TagEventPtr->Find(Tag) : nullptr;
					if (EventId)
					{
						if (!TargetMaskFirstFrame.Contains(*EventId))
						{
							TargetMaskFirstFrame.Add(*EventId, Pair.Value);
						}
						TargetMaskLastFrame.Add(*EventId, Pair.Value);
					}
				}
			}
		}

		TMap<uint8, int32> TagCounts;
		TMap<uint8, FIntRect> TagBounds;
		TMap<uint8, int32> TagDrawn;
		for (uint8 Tag : EventTags)
		{
			const FAnomalyMaskTagResult* R = Result.TagResults.Find(Tag);
			const int32 TableCount = R ? R->Count : 0;
			const int32 DrawnCount = R ? R->DrawnCount : (TableCount > 0 ? 0 : GAnomalyMaskDrawnUnmeasured);
			TagCounts.Add(Tag, TableCount);
			TagDrawn.Add(Tag, DrawnCount);
			if (R && R->Count > 0 && R->MaxX >= R->MinX && R->MaxY >= R->MinY)
			{
				TagBounds.Add(Tag, FIntRect(R->MinX, R->MinY, R->MaxX + 1, R->MaxY + 1));
			}
			int32 PngCount = 0;
			for (int32 i = 0; i < N; ++i)
			{
				if (Gray[i] == Tag) { ++PngCount; }
			}
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m43): MASK-TIE session_index=%d tag=%d tableCount=%d pngCount=%d drawnCount=%d %s - the ")
				TEXT("delivered mask is counted against the SAME reduce table the veto reads, so the shipped ")
				TEXT("silhouette is provably the one the labels were judged on. drawnCount (m49 phase B) is the ")
				TEXT("subset of tableCount where the target's own depth IS the scene's front-most depth; it does ")
				TEXT("not enter the tie, which is RT0 against the delivered PNG."),
				Pair.Value, (int32)Tag, TableCount, PngCount, DrawnCount,
				(TableCount == PngCount) ? TEXT("MATCH") : TEXT("*** MISMATCH ***"));
		}

		FoldExposureExclusion(Gray, W, H, TagEventPtr);
		FAnomalyChangeMaskPtr FrozenMask;
		if (Result.ChangeReceipt.IsValid() && Async->ChangeStage.IsValid())
		{
			FrozenMask = MakeShared<const TArray<uint8>, ESPMode::ThreadSafe>(MoveTemp(Gray));
			Async->ChangeStage->Mask(Result.ChangeReceipt, FrozenMask, KeptPixels == 0, TagCounts);
		}

		if (KeptPixels > 0)
		{
			EnqueueTargetMaskPng(Pair.Value, FrozenMask.IsValid() ? *FrozenMask : Gray, W, H, FrozenMask, Result.ChangeReceipt);
			++TargetMaskMeasured;
			TargetMaskOutcome.Add(Pair.Value,
				FTargetMaskOutcome{ (uint8)AnomalyLabel::EAnomalyMaskState::Present, MoveTemp(TagCounts),
					MoveTemp(TagBounds), MoveTemp(TagDrawn) });
		}
		else
		{
			++TargetMaskHiddenBlank;
			TargetMaskOutcome.Add(Pair.Value,
				FTargetMaskOutcome{ (uint8)AnomalyLabel::EAnomalyMaskState::Empty, MoveTemp(TagCounts),
					MoveTemp(TagBounds), MoveTemp(TagDrawn) });
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m44): TARGET MASK EMPTY for session_index %d - the mask was MEASURED and the ")
				TEXT("target contributed zero pixels, so NO file is written and the labels row reads ")
				TEXT("mask_state:\"empty\" with mask_file:null. That is a different fact from ")
				TEXT("mask_state:\"unmeasured\", which means no measurement exists."),
				Pair.Value);
		}
	}

	for (uint64 Id : Ready)
	{
		TargetMaskPendingSessionIndex.Remove(Id);
		TargetMaskPendingTags.Remove(Id);
		TargetMaskPendingTagEvent.Remove(Id);
		Async->MaskGatedTags.Remove(Id);
	}
}

void UAnomalyCaptureSubsystem::RunStencilHygieneCheck(bool bFinal)
{
#if ANOMALY_CAPTURE
	if (!Async.IsValid())
	{
		return;
	}
	TMap<TWeakObjectPtr<UPrimitiveComponent>, int32> Now;
	AnomalyStencilTag::SnapshotCustomDepthEnabled(GetWorld(), Now);
	TSet<TWeakObjectPtr<UPrimitiveComponent>> Exclude;
	if (!bFinal)
	{
		AnomalyStencilTag::GetTaggedComponents(Exclude);
	}
	FString FirstDiff;
	int32 OursDiffs = 0;
	int32 HostDiffs = 0;
	const int32 Diffs = AnomalyStencilTag::DiffCustomDepthSnapshots(
		Async->PreRunStencilSnapshot, Now, bFinal ? nullptr : &Exclude, FirstDiff, &OursDiffs, &HostDiffs);
	if (Diffs > 0 && OursDiffs == 0)
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Census: CENSUS-HYGIENE %s HOST-ATTRIBUTED n=%d (ours=0 host=%d) first=%s - custom-depth state ")
			TEXT("differs from the pre-run snapshot, but NOT ONE differing value is inside the plugin's reserved ")
			TEXT("range %d..%d, which is the only range this plugin ever writes. The host changed its own ")
			TEXT("custom-depth state while the capture ran, which a game is entitled to do (an outline or ")
			TEXT("highlight system does exactly this). THE LEG DOES NOT FAIL P-C6 ON THIS. A pre/post snapshot ")
			TEXT("answers 'did this change', never 'did WE change it'; the stencil VALUE is what answers the ")
			TEXT("second question, and it is what this line reads."),
			bFinal ? TEXT("final") : TEXT("cycle"), Diffs, HostDiffs, *FirstDiff,
			AnomalyStencilTag::ReservedStencilBase, AnomalyStencilTag::ReservedStencilMax);
	}
	else if (Diffs == 0)
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Census: CENSUS-HYGIENE %s identical=1 excluded=%d - the set of components with ")
			TEXT("bRenderCustomDepth and their stencil values matches the pre-run snapshot%s."),
			bFinal ? TEXT("final") : TEXT("cycle"), Exclude.Num(),
			bFinal ? TEXT("") : TEXT(" (components currently and legitimately tagged are excluded from the cycle check)"));
	}
	else
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Census: CENSUS-HYGIENE %s DIFF n=%d (ours=%d host=%d) first=%s - %d differing component(s) carry ")
			TEXT("a stencil value INSIDE the plugin's reserved range %d..%d, which only this plugin writes, so the ")
			TEXT("difference is ATTRIBUTED TO US. With the leak probe ON this is the G96 proof firing as designed; ")
			TEXT("otherwise it is a hygiene defect and the leg FAILS P-C6. (The host=%d component(s) whose values ")
			TEXT("lie outside that range are the host's own custom-depth state and are NOT counted against us.)"),
			bFinal ? TEXT("final") : TEXT("cycle"), Diffs, OursDiffs, HostDiffs, *FirstDiff, OursDiffs,
			AnomalyStencilTag::ReservedStencilBase, AnomalyStencilTag::ReservedStencilMax, HostDiffs);
	}
#endif
}

void UAnomalyCaptureSubsystem::OnEndFrameMaskSample()
{
#if ANOMALY_CAPTURE
	if (!bMaskMeasure || !bRunning || !Async.IsValid())
	{
		return;
	}
	Async->MaskMeasure.SampleEndOfFrame();
#endif
}


void UAnomalyCaptureSubsystem::SetBurstConfig(int32 K, int32 Pre, int32 Positive, int32 Post, int32 Bursts)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.Config: ignored mid-run (stop first)."));
		return;
	}
	SettleFrames    = FMath::Max(0, K);
	PreFrames       = FMath::Max(0, Pre);
	PositiveFrames  = FMath::Max(0, Positive);
	PostFrames      = FMath::Max(0, Post);
	BurstCount      = FMath::Max(0, Bursts);
	UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.Config: K=%d pre=%d positive=%d post=%d bursts=%d. K is the number of ")
		TEXT("CAPTURED frames after each anomaly onset and offset that carry transition_reason settle (m56); no tick is ever ")
		TEXT("skipped, and K=0 means no flagged frames."),
		SettleFrames, PreFrames, PositiveFrames, PostFrames, BurstCount);
}

void UAnomalyCaptureSubsystem::SetViewLag(int32 L)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.ViewLag: ignored mid-run (stop first)."));
		return;
	}
	ViewLagFrames = FMath::Max(0, L);
	UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.ViewLag: L=%d frame(s)."), ViewLagFrames);
}

void UAnomalyCaptureSubsystem::SetAsyncCapture(bool bInAsync)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.Async: ignored mid-run (stop first)."));
		return;
	}
	bAsyncCapture = bInAsync;
	UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.Async: %s (%s)."),
		bAsyncCapture ? TEXT("ON") : TEXT("OFF"),
		bAsyncCapture ? TEXT("backbuffer readback, game UI included") : TEXT("synchronous ReadPixels fallback"));
}

void UAnomalyCaptureSubsystem::SetCaptureFps(int32 InFps)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.Fps: ignored mid-run (stop first)."));
		return;
	}
	VideoFps = FMath::Clamp(InFps, 1, 240);
	UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.Fps: %d (fixed timestep 1/%d s per frame during runs)."),
		VideoFps, VideoFps);
}

void UAnomalyCaptureSubsystem::SetCapturePace(bool bInPace)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.Pace: ignored mid-run (stop first)."));
		return;
	}
	bPaceCapture = bInPace;
	UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.Pace: %s (%s)."),
		bPaceCapture ? TEXT("ON") : TEXT("OFF"),
		bPaceCapture
			? TEXT("each captured frame is held to >= 1/fps of wall time; game == wall == video clock")
			: TEXT("engine free-runs during capture; video.fps stamping stays honest"));
}

void UAnomalyCaptureSubsystem::SetCaptureDelivery(bool bInDelivery)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.Delivery: ignored mid-run (stop first)."));
		return;
	}
	bDeliveryMode = bInDelivery;
	UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.Delivery: %s (%s)."),
		bDeliveryMode ? TEXT("ON") : TEXT("OFF"),
		bDeliveryMode
			? TEXT("client-facing output only: Actual_Frames + Video_Clip + run_summary.json + annotation.json (no labels.jsonl, no run.json)")
			: TEXT("full fidelity: all capture artifacts written"));
}

void UAnomalyCaptureSubsystem::SetSveCapture(bool bInSve)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.SVE: ignored mid-run (stop first)."));
		return;
	}
	bSveCapture = bInSve;
	UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.SVE: %s (effective=%d) (%s)."),
		bSveCapture ? TEXT("ON") : TEXT("OFF"),
		bSveCapture ? 1 : 0,
		bSveCapture
			? TEXT("B' scene-view-extension grab: scene colour after tonemap and BEFORE Slate, so the frame is UI-free; frame/state keyed by identity through the view-family ring, not by arm-to-present order")
			: TEXT("backbuffer grab (default): the presented frame including game UI, keyed by arm-to-present pairing"));
}

void UAnomalyCaptureSubsystem::SetMaskMeasure(bool bInMask)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.Mask: ignored - a capture run is in progress."));
		return;
	}
	bMaskMeasure = bInMask;
	bMaskMeasureFromIni = false;
	bMaskMeasureFromConsole = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.Mask: %s - THE BISECT SWITCH, and it takes effect BETWEEN RUNS, not mid-run. It gates ")
		TEXT("m26 slices 1+2+3 together: MEASURE, mask{provided}, and the VETO. Setting it 0 and re-capturing ")
		TEXT("returns the build to m25 labelling behaviour in about thirty seconds, with no rebuild. It overrides ")
		TEXT("DefaultGame.ini [AnomalyCapture] bMaskMeasureDefault for this session. The full banner prints at ")
		TEXT("IAI.Capture.Start."),
		bMaskMeasure ? TEXT("ON") : TEXT("off"));
}

void UAnomalyCaptureSubsystem::SetCensus(bool bInCensus)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.Census: ignored - a capture run is in progress."));
		return;
	}
	bCensus = bInCensus;
	bCensusFromIni = false;
	bCensusFromConsole = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.Census: %s - takes effect BETWEEN RUNS. Overrides DefaultGame.ini [AnomalyCapture] ")
		TEXT("bSelectionCensusDefault for this session. It requires the mask (IAI.Capture.Mask) and async capture; ")
		TEXT("read the EFFECTIVE value and its provenance from the StartRun echo, never from here."),
		bCensus ? TEXT("ON") : TEXT("off"));
}

void UAnomalyCaptureSubsystem::SetCensusFloorPct(float InPct)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.CensusFloor: ignored - a capture run is in progress."));
		return;
	}
	if (InPct < 0.0f || InPct > 100.0f)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Capture.CensusFloor: %.2f is outside [0,100] and is REFUSED (out-of-range is refused, ")
			TEXT("never clamped). Current value unchanged (%.2f)."), InPct, CensusFloorPct);
		return;
	}
	CensusFloorPct = InPct;
	bCensusFloorFromIni = false;
	bCensusFloorFromConsole = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.CensusFloor: %.2f%% - the census eligibility floor on MEASURED DRAWN coverage ")
		TEXT("(drawn_px/frame_px). DELIBERATELY a separate knob from IAI.SetMinScreenCoverage, whose operand ")
		TEXT("stays the BOUNDS rect and which still governs the NOT_MEASURABLE fallback path - one knob driving ")
		TEXT("two operands would couple the fallback to the future floor decision. Takes effect BETWEEN RUNS."),
		CensusFloorPct);
}

void UAnomalyCaptureSubsystem::SetCensusMaxVerdictAgeTicks(int32 InTicks)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.CensusMaxAge: ignored - a capture run is in progress."));
		return;
	}
	if (InTicks < 0 || InTicks > 600)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Capture.CensusMaxAge: %d is outside [0,600] and is REFUSED. Current value unchanged (%d)."),
			InTicks, CensusMaxVerdictAgeTicks);
		return;
	}
	CensusMaxVerdictAgeTicks = InTicks;
	bCensusMaxAgeFromIni = false;
	bCensusMaxAgeFromConsole = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.CensusMaxAge: %d tick(s) - a census verdict older than this at fire time is EXPIRED ")
		TEXT("and the candidate re-measures before regaining eligibility. 0 makes every verdict expired, which ")
		TEXT("is the P-C11 loud-inert control. Takes effect BETWEEN RUNS."),
		CensusMaxVerdictAgeTicks);
}

void UAnomalyCaptureSubsystem::SetCensusExcludeTranslucent(bool bInExclude)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.CensusTranslucent: ignored - a capture run is in progress."));
		return;
	}
	bCensusExcludeTranslucent = bInExclude;
	bCensusTranslucentFromIni = false;
	bCensusTranslucentFromConsole = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.CensusTranslucent: %s - R2 ruling: a candidate whose EVERY renderable slot is ")
		TEXT("translucent without AllowTranslucentCustomDepthWrites is EXCLUDED from selection (owner ruled ")
		TEXT("such targets unusable; they also cannot write custom depth, so a census measurement of them ")
		TEXT("would be a false zero - the H6 route-e shape). OFF exists so the route-e v2 experiment needs ")
		TEXT("no cook. Takes effect BETWEEN RUNS."),
		bCensusExcludeTranslucent ? TEXT("ON (exclude)") : TEXT("off (translucent candidates are measured)"));
}

void UAnomalyCaptureSubsystem::SetCensusIncludeTranslucentWriters(bool bInInclude)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.CensusTranslucentWriters: ignored - a capture run is in progress."));
		return;
	}
	bCensusIncludeTranslucentWriters = bInInclude;
	bCensusTranslucentWritersFromIni = false;
	bCensusTranslucentWritersFromConsole = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.CensusTranslucentWriters: %s - m41. TWO KNOBS, ONE QUESTION EACH: ")
		TEXT("IAI.Capture.CensusTranslucent decides WHETHER translucent-only candidates are excluded at all; ")
		TEXT("this one decides WHETHER a translucent slot that opts into custom-depth writes still counts as ")
		TEXT("translucent-only. It is consulted only when the first is ON. m41 default OFF: a translucent-only ")
		TEXT("candidate is EXCLUDED regardless of AllowTranslucentCustomDepthWrites, because the opt-in makes ")
		TEXT("the census measure a GEOMETRIC SILHOUETTE for a target that contributes no visible colour - and ")
		TEXT("the armed-frame veto reads THE SAME custom-depth silhouette, so on that class the two are not ")
		TEXT("independent checks. ON restores the pre-m41 behaviour for hosts that want glass-type targets. ")
		TEXT("Takes effect BETWEEN RUNS."),
		bCensusIncludeTranslucentWriters
			? TEXT("ON (custom-depth-writing translucents are MEASURED, pre-m41 behaviour)")
			: TEXT("off (translucent-only is EXCLUDED regardless of the opt-in)"));
}

#if !UE_BUILD_SHIPPING
void UAnomalyCaptureSubsystem::SetBenchMaskPairingProbe(bool bInOn)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Bench.MaskPairingProbe: ignored - a capture run is in progress."));
		return;
	}
	bBenchMaskPairingProbe = bInOn;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.MaskPairingProbe -> %s. BENCH DEVICE, console only, no ini key, never in a client ")
		TEXT("payload. ON spawns a MOVABLE magenta cube in front of the settled bench camera, tags it ONCE ")
		TEXT("at spawn (so no render-state recreate is ever involved) and alternates its position every ")
		TEXT("captured tick. The picture is the trusted reference (m31-paired); the mask centroid for the ")
		TEXT("probe tag is compared against it. If the mask shows the PREVIOUS tick's position, the mask ")
		TEXT("arm is being served by the previous render. NEVER ship a capture taken with this ON."),
		bBenchMaskPairingProbe ? TEXT("ON") : TEXT("OFF"));
}

void UAnomalyCaptureSubsystem::SetBenchVetoArmUngated(bool bInUngated)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Bench.VetoArmUngated: ignored - a capture run is in progress."));
		return;
	}
	bBenchVetoArmUngated = bInUngated;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.VetoArmUngated -> %s. BENCH DEVICE, console only, no ini key, never in a client ")
		TEXT("payload. OFF (the default) means a DEFERRED-ONSET record is armed only on ticks inside its ")
		TEXT("LABELLED window, so the m26 veto's evidence comes from the frames the event actually claims. ")
		TEXT("ON restores the pre-fix ungated arm EXACTLY - the whole 4-arm budget is spent on the four ticks ")
		TEXT("after the record is created, which for a deferred-onset anomaly is entirely PRE-ROLL. It exists ")
		TEXT("so the gated leg can FAIL (G96): without it, 'every arm lies inside injected_frames' is ")
		TEXT("unfalsifiable. It changes NOTHING for any other anomaly, because bAwaitLabelled is set from ")
		TEXT("HasDeferredOnset() and stuck_low_mip is the only anomaly that overrides it. NEVER ship a ")
		TEXT("capture taken with this ON."),
		bBenchVetoArmUngated ? TEXT("ON (UNGATED - pre-fix behaviour)") : TEXT("off (gated on the labelled window)"));
}
#endif

void UAnomalyCaptureSubsystem::SpawnMaskPairingProbe()
{
	if (!bBenchMaskPairingProbe || MaskPairingProbe.IsValid())
	{
		return;
	}
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UMaterialInterface* Pink = LoadObject<UMaterialInterface>(
		nullptr, TEXT("/AnomalyInjector/Materials/M_CorruptedTexture_Pink.M_CorruptedTexture_Pink"));
	if (!Cube)
	{
		UE_LOG(LogAnomalyCapture, Error,
			TEXT("Capture(bench): MASK-PAIRING PROBE REFUSED - /Engine/BasicShapes/Cube did not load. ")
			TEXT("Nothing was spawned and no fixture was improvised."));
		return;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AStaticMeshActor* Probe = World->SpawnActor<AStaticMeshActor>(
		AStaticMeshActor::StaticClass(), FTransform(GMaskPairingProbePosA), Params);
	if (!Probe)
	{
		UE_LOG(LogAnomalyCapture, Error, TEXT("Capture(bench): MASK-PAIRING PROBE REFUSED - spawn failed."));
		return;
	}

	UStaticMeshComponent* Comp = Probe->GetStaticMeshComponent();
	Comp->SetMobility(EComponentMobility::Movable);
	Comp->SetStaticMesh(Cube);
	if (Pink)
	{
		Comp->SetMaterial(0, Pink);
	}
	Comp->SetWorldScale3D(FVector(1.5f, 1.5f, 1.5f));
	Comp->SetRenderCustomDepth(true);
	Comp->SetCustomDepthStencilValue(GMaskPairingProbeTag);

	MaskPairingProbe = Probe;
	MaskPairingProbePos = 0;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("Capture(bench): MASK-PAIRING PROBE SPAWNED tag=%d posA=(%s) posB=(%s) - tagged ONCE at spawn, ")
		TEXT("Movable, position alternates per captured tick via SetActorLocation (a transform update, NOT a ")
		TEXT("render-state recreate). The tag is ReservedStencilMax, which AllocateTag can NEVER hand out ")
		TEXT("(it allocates up to AssignableStencilMax), so the census cannot overtake the probe and no ")
		TEXT("other actor can appear under the probe's value. An earlier build used 250 and the census ")
		TEXT("silently took it - that produced a false 'the mask is wrong' reading."),
		GMaskPairingProbeTag, *GMaskPairingProbePosA.ToString(), *GMaskPairingProbePosB.ToString());
}

void UAnomalyCaptureSubsystem::StepMaskPairingProbe(int32 SessionIndex)
{
	if (!bBenchMaskPairingProbe)
	{
		return;
	}
	AActor* Probe = MaskPairingProbe.Get();
	if (!Probe)
	{
		return;
	}
	MaskPairingProbePos = (SessionIndex % 2);
	const FVector Where = (MaskPairingProbePos == 0) ? GMaskPairingProbePosA : GMaskPairingProbePosB;
	Probe->SetActorLocation(Where);
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(bench): MASK-PAIRING PROBE STEP session_index=%d pos=%s y=%.1f gameFrame=%llu"),
		SessionIndex, (MaskPairingProbePos == 0) ? TEXT("A") : TEXT("B"), Where.Y, (uint64)GFrameCounter);
}

void UAnomalyCaptureSubsystem::DestroyMaskPairingProbe()
{
	if (AActor* Probe = MaskPairingProbe.Get())
	{
		Probe->Destroy();
	}
	MaskPairingProbe = nullptr;
}

#if !UE_BUILD_SHIPPING
void UAnomalyCaptureSubsystem::SetBenchTeleportOffscreenAt(int32 InSessionIndex)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Bench.TeleportTargetOffscreenAt: ignored - a capture run is in progress."));
		return;
	}
	BenchTeleportOffscreenAt = (InSessionIndex < 0) ? -1 : InSessionIndex;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.TeleportTargetOffscreenAt -> %d. BENCH DEVICE, console only, no ini key, never in a ")
		TEXT("client payload. -1 = OFF and the run is byte-inert. Otherwise, on the tick that arms captured ")
		TEXT("frame session_index=%d, every live fire's target actor is TELEPORTED far off screen and left ")
		TEXT("there for the rest of the run (restored at FinishRun). It exists to make m49's OBS-2 gate ")
		TEXT("able to FAIL (G96): from that frame on the target draws no pixels, so target_pixels reads 0, ")
		TEXT("observable reads false, and those frames must leave affected_frames while staying in ")
		TEXT("injected_frames. NEVER ship a capture taken with this set."),
		BenchTeleportOffscreenAt, BenchTeleportOffscreenAt);
}

void UAnomalyCaptureSubsystem::SetBenchRetakeMaterialAfter(int32 InSessionIndex)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Bench.RetakeMaterialAfter: ignored - a capture run is in progress."));
		return;
	}
	BenchRetakeMaterialAfter = (InSessionIndex < 0) ? -1 : InSessionIndex;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.RetakeMaterialAfter -> %d. BENCH DEVICE, console only, no ini key, never in a client ")
		TEXT("payload. -1 = OFF and the run is byte-inert. Otherwise, on the tick that arms captured frame ")
		TEXT("session_index=%d, every live fire's target has its mesh material overrides CLEARED to the ")
		TEXT("mesh's built-in defaults - which is what a host doing its own material work looks like from ")
		TEXT("here. It synthesises the SYMPTOM (the swap is no longer on the object) and not the cause. It ")
		TEXT("exists to make m49's OBS-3 gate able to FAIL (G96): from that frame on the two texture types' ")
		TEXT("IsVisualConditionHeld override reads false, so observable reads false and ")
		TEXT("run_summary.frames_condition_lost must be > 0. NEVER ship a capture taken with this set."),
		BenchRetakeMaterialAfter, BenchRetakeMaterialAfter);
}

void UAnomalyCaptureSubsystem::SetBenchRawRevertAt(int32 InSessionIndex)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Bench.RawRevertAt: ignored - a capture run is in progress."));
		return;
	}
	BenchRawRevertAt = (InSessionIndex < 0) ? -1 : InSessionIndex;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.RawRevertAt -> %d. BENCH DEVICE, console only, no ini key, never in a client payload. -1 = ")
		TEXT("OFF and the run is byte-inert. Otherwise, on the tick that arms captured frame session_index=%d, every ")
		TEXT("auto live fire's anomaly is reverted with the injector's raw RevertAnomaly - exactly what an IAI.Revert ")
		TEXT("typed mid-event does - while the auto live-fire entry stays until its scheduled end. It exists to prove ")
		TEXT("the 090-05 F1 rule from pixels: from that frame on the event must be unlabelled and flagged ")
		TEXT("effect_interrupted. NEVER ship a capture taken with this set."),
		BenchRawRevertAt, BenchRawRevertAt);
}

void UAnomalyCaptureSubsystem::SetBenchCensusMaskDump(int32 InFrames)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Bench.CensusMaskDump: ignored - a capture run is in progress."));
		return;
	}
	if (InFrames < 0 || InFrames > 4096)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Bench.CensusMaskDump: %d is outside [0,4096] and is REFUSED. Current value unchanged (%d)."),
			InFrames, BenchCensusMaskDumpFrames);
		return;
	}
	BenchCensusMaskDumpFrames = InFrames;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.CensusMaskDump -> %d. BENCH DEVICE, console only, no ini key, never in a client ")
		TEXT("payload. 0 = off. N writes the CENSUS batch's own mask PNG for the first N collected batches ")
		TEXT("into census_mask/tick_<armTick>.png, plus one census_mask/census_mask_map.jsonl row per batch ")
		TEXT("naming each tag's actor, pixel count and drawn bounds. It is a PNG WRITE, NOT A NEW PASS: the ")
		TEXT("census already performs a full mask readback and a per-tag reduce every cycle and throws the ")
		TEXT("pixels away. It exists because the census is the ONLY thing in this system that tags a ")
		TEXT("NON-ANOMALOUS object, which is what a tagged-vs-untagged differential needs in order to ask ")
		TEXT("whether a host post-process stencil reader draws on our tags without the anomaly's own ")
		TEXT("appearance change confounding it. armTick is GFrameCounter at arm, which joins to ")
		TEXT("labels.jsonl frame_index. NEVER ship a capture taken with this set."),
		BenchCensusMaskDumpFrames);
}

void UAnomalyCaptureSubsystem::SetBenchTagPoolLimit(int32 InValues)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Bench.TagPoolLimit: ignored - a capture run is in progress."));
		return;
	}
	const int32 Span = AnomalyStencilTag::AssignableStencilMax - AnomalyStencilTag::ReservedStencilBase + 1;
	if (InValues < 0 || InValues > Span)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Bench.TagPoolLimit: %d is outside [0,%d] and is REFUSED. Current value unchanged (%d)."),
			InValues, Span, BenchTagPoolLimit);
		return;
	}
	BenchTagPoolLimit = InValues;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.TagPoolLimit -> %d. BENCH DEVICE, console only, no ini key, never in a client ")
		TEXT("payload. 0 = OFF and the run is byte-inert. N narrows the ASSIGNABLE stencil pool to %d..%d, ")
		TEXT("which is how m50 reproduces the G246 defect ON DEMAND instead of waiting for the census to ")
		TEXT("exhaust the 55-value pool by chance. Step 0 measured the exhaustion fallback in ")
		TEXT("FAnomalyMaskMeasure::AllocateTag to be the SOLE producer of one-value/two-objects frames, and ")
		TEXT("the natural incidence is timing-dependent (12 of 448 tag-instances on one binary, 0 of 448 on ")
		TEXT("the next), so a natural leg is NOT a reliable before-picture. This lever makes it one. NEVER ")
		TEXT("ship a capture taken with this set."),
		BenchTagPoolLimit, AnomalyStencilTag::ReservedStencilBase,
		AnomalyStencilTag::ReservedStencilBase + FMath::Max(BenchTagPoolLimit, 1) - 1);
}

void UAnomalyCaptureSubsystem::SetBenchForceTagCollision(int32 InSessionIndex)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Bench.ForceTagCollision: ignored - a capture run is in progress."));
		return;
	}
	BenchForceTagCollision = (InSessionIndex < 0) ? -1 : InSessionIndex;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.ForceTagCollision -> %d. BENCH DEVICE, console only, no ini key, never in a client ")
		TEXT("payload. -1 = OFF and the run is byte-inert. Otherwise, on the tick that arms captured frame ")
		TEXT("session_index=%d, ONE extra actor that is not a live target is tagged with a LIVE EVENT'S OWN ")
		TEXT("stencil value, so that value carries two objects in that frame's mask. It is m50's G2 lever ")
		TEXT("and it exists to prove the SINGLE-OWNER gate can FAIL (G96): the gate replaces MASK-TIE, ")
		TEXT("which passed this defect for two milestones because the intruder is in the reduce table AND ")
		TEXT("in the PNG, so the tie reads MATCH. It bypasses the allocator on purpose, so it fires ")
		TEXT("whatever the allocator does - a green gate on a fixed binary is then a reading and not ")
		TEXT("blindness. NEVER ship a capture taken with this set."),
		BenchForceTagCollision, BenchForceTagCollision);
}
#endif

void UAnomalyCaptureSubsystem::StepBenchForceTagCollision(int32 SessionIndex)
{
#if ANOMALY_CAPTURE
	if (BenchForceTagCollision < 0 || bBenchForceTagCollisionFired || SessionIndex != BenchForceTagCollision)
	{
		return;
	}
	bBenchForceTagCollisionFired = true;

	TSet<uint8> LiveTags;
	TSet<const AActor*> LiveTargets;
	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	if (Auto)
	{
		for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
		{
			AActor* Actor = F.TargetActor.Get();
			if (!Actor || !IsFireLabelledThisFrame(F))
			{
				continue;
			}
			LiveTargets.Add(Actor);
			for (const FAnomalyMaskRecord& R : Async->MaskMeasure.GetRecords())
			{
				if (R.Id == F.Id && R.Target == F.Target && R.StartFrame == F.StartFrame && R.Tag != 0)
				{
					LiveTags.Add(R.Tag);
					break;
				}
			}
		}
	}
	if (LiveTags.Num() == 0)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(bench): FORCED-COLLISION session_index=%d did NOT fire - no fire is LABELLED on that ")
			TEXT("frame, so no tag will be in that frame's mask and there is nothing to collide with. The leg ")
			TEXT("is INVALID, not passed. Pick a session_index inside a labelled window."),
			SessionIndex);
		return;
	}
	TArray<uint8> Sorted = LiveTags.Array();
	Sorted.Sort();
	const uint8 Victim = Sorted[0];

	AActor* Chosen = nullptr;
	AActor* Fallback = nullptr;
	for (const TWeakObjectPtr<AActor>& Weak : AnomalyViewport::GetVisibleRenderableActors(GetWorld()))
	{
		AActor* A = Weak.Get();
		if (!A || LiveTargets.Contains(A))
		{
			continue;
		}
		if (!AnomalyStencilTag::IsAnyComponentTagged(A))
		{
			Chosen = A;
			break;
		}
		if (!Fallback)
		{
			Fallback = A;
		}
	}
	const bool bTookCensusActor = (Chosen == nullptr);
	if (!Chosen)
	{
		Chosen = Fallback;
	}
	if (!Chosen)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(bench): FORCED-COLLISION session_index=%d did NOT fire - there is no visible ")
			TEXT("renderable non-target actor to tag. The leg is INVALID, not passed."),
			SessionIndex);
		return;
	}
	if (bTookCensusActor)
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(bench): FORCED-COLLISION is overwriting a CENSUS-held tag on '%s' because with the ")
			TEXT("census on every visible renderable actor is already tagged. TagActor keeps the FIRST saved ")
			TEXT("prior state, so the run-end RestoreAll still restores the actor's original value; the census ")
			TEXT("will log TAG-OVERTAKEN for it at release, which is that path working as designed."),
			*Chosen->GetName());
	}

	const int32 Tagged = AnomalyStencilTag::TagActor(Chosen, (int32)Victim);
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("Capture(bench): FORCED-COLLISION at si=%d tick=%llu value=%d actor='%s' taggedComponents=%d. ")
		TEXT("This is m50's G2 can-fail lever: a NON-TARGET actor has deliberately been given a LIVE EVENT'S ")
		TEXT("own stencil value, so that value now carries two objects in this frame's mask and the per-tag ")
		TEXT("reduce counts both. The SINGLE-OWNER gate MUST report it. taggedComponents=0 means the lever ")
		TEXT("did not fire and the leg is INVALID, not passed (G245). MASK-TIE will still read MATCH here, ")
		TEXT("which is the point: the intruder is in the table AND in the PNG."),
		SessionIndex, (uint64)GFrameCounter, (int32)Victim, *Chosen->GetName(), Tagged);
#endif
}

void UAnomalyCaptureSubsystem::StepBenchObservabilityLevers(int32 SessionIndex)
{
	if (BenchTeleportOffscreenAt >= 0 && !bBenchTeleportFired && SessionIndex == BenchTeleportOffscreenAt)
	{
		bBenchTeleportFired = true;
		const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
		int32 Moved = 0;
		if (Auto)
		{
			for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
			{
				AActor* Actor = const_cast<AActor*>(F.TargetActor.Get());
				if (!Actor)
				{
					continue;
				}
				const FVector Was = Actor->GetActorLocation();

				int32 Promoted = 0;
				TInlineComponentArray<USceneComponent*> Scenes;
				Actor->GetComponents(Scenes);
				for (USceneComponent* SC : Scenes)
				{
					if (SC && SC->Mobility != EComponentMobility::Movable)
					{
						SC->SetMobility(EComponentMobility::Movable);
						++Promoted;
					}
				}

				Actor->SetActorLocation(Was + FVector(0.0, 0.0, 1000000.0));
				const FVector Now = Actor->GetActorLocation();
				const bool bReallyMoved = !Now.Equals(Was, 1.0);

				if (bReallyMoved)
				{
					BenchTeleportRestore.Add(TPair<TWeakObjectPtr<AActor>, FVector>(Actor, Was));
					++Moved;
				}
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(bench): TELEPORT-OFFSCREEN session_index=%d actor=%s id=%s from=(%.1f,%.1f,%.1f) ")
					TEXT("to=(%.1f,%.1f,%.1f) promotedToMovable=%d MOVED=%s. The location is READ BACK after the ")
					TEXT("call, never assumed: an actor whose components are STATIC silently refuses ")
					TEXT("SetActorLocation, and the first version of this lever logged its INTENT and produced an ")
					TEXT("artifact identical to the control - a clean OBS-2 that was blindness. MOVED=0 means the ")
					TEXT("lever did not fire and the leg is INVALID, not passed. The target is still un-hidden and ")
					TEXT("still tagged, so the mask IS armed and IS measured - it simply draws nothing: ")
					TEXT("target_pixels 0 is MEASURED ZERO, not -1 UNMEASURED."),
					SessionIndex, *Actor->GetName(), *F.Id.ToString(), Was.X, Was.Y, Was.Z,
					Now.X, Now.Y, Now.Z, Promoted, bReallyMoved ? TEXT("1") : TEXT("0"));
			}
		}
		if (Moved == 0)
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(bench): TELEPORT-OFFSCREEN session_index=%d moved NOTHING - either there was no ")
				TEXT("live fire with a resolvable target actor on that frame, or every candidate refused the ")
				TEXT("move. The lever did not fire; a clean OBS-2 reading here would be BLINDNESS, not a pass."),
				SessionIndex);
		}
	}

	if (BenchRetakeMaterialAfter >= 0 && !bBenchRetakeFired && SessionIndex == BenchRetakeMaterialAfter)
	{
		bBenchRetakeFired = true;
		const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
		int32 Cleared = 0;
		if (Auto)
		{
			for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
			{
				AActor* Actor = const_cast<AActor*>(F.TargetActor.Get());
				if (!Actor)
				{
					continue;
				}
				TInlineComponentArray<UMeshComponent*> Meshes;
				Actor->GetComponents(Meshes);
				for (UMeshComponent* Mesh : Meshes)
				{
					const int32 NumSlots = Mesh->GetNumMaterials();
					for (int32 Slot = 0; Slot < NumSlots; ++Slot)
					{
						Mesh->SetMaterial(Slot, nullptr);
						++Cleared;
					}
				}
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(bench): RETAKE-MATERIAL session_index=%d actor=%s id=%s - every mesh slot ")
					TEXT("override cleared to the mesh built-in default. For missing_texture / ")
					TEXT("corrupted_texture this makes IsVisualConditionHeld read FALSE from this frame on."),
					SessionIndex, *Actor->GetName(), *F.Id.ToString());
			}
		}
		if (Cleared == 0)
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(bench): RETAKE-MATERIAL session_index=%d cleared NOTHING - no live fire with a ")
				TEXT("resolvable target actor and a mesh component on that frame. The lever did not fire; a ")
				TEXT("frames_condition_lost of 0 here would be BLINDNESS, not a pass."),
				SessionIndex);
		}
	}

	if (BenchRawRevertAt >= 0 && !bBenchRawRevertFired && SessionIndex == BenchRawRevertAt)
	{
		bBenchRawRevertFired = true;
		UWorld* RevertWorld = GetWorld();
		UAnomalyInjectorSubsystem* RevertInjector =
			RevertWorld ? RevertWorld->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
		const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
		int32 Reverted = 0;
		if (RevertInjector && Auto)
		{
			for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
			{
				if (RevertInjector->RevertAnomaly(F.Id))
				{
					++Reverted;
					UE_LOG(LogAnomalyCapture, Warning,
						TEXT("Capture(bench): RAW-REVERT session_index=%d actor=%s id=%s - reverted with the raw ")
						TEXT("RevertAnomaly; the auto live-fire entry stays until its scheduled end. From this frame ")
						TEXT("on the event must be unlabelled and flagged effect_interrupted."),
						SessionIndex, *F.Target, *F.Id.ToString());
				}
			}
		}
		if (Reverted == 0)
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(bench): RAW-REVERT session_index=%d reverted NOTHING - no active auto live fire on that ")
				TEXT("frame. The lever did not fire; an effect_interrupted count of 0 here would be BLINDNESS, not a pass."),
				SessionIndex);
		}
	}
}

void UAnomalyCaptureSubsystem::RestoreBenchTeleports()
{
	for (const TPair<TWeakObjectPtr<AActor>, FVector>& Pair : BenchTeleportRestore)
	{
		if (AActor* Actor = Pair.Key.Get())
		{
			Actor->SetActorLocation(Pair.Value);
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(bench): TELEPORT-OFFSCREEN RESTORED actor=%s to (%.1f,%.1f,%.1f)."),
				*Actor->GetName(), Pair.Value.X, Pair.Value.Y, Pair.Value.Z);
		}
	}
	BenchTeleportRestore.Reset();
	bBenchTeleportFired = false;
	bBenchRetakeFired = false;
	bBenchRawRevertFired = false;
}

void UAnomalyCaptureSubsystem::EnqueueCensusMaskDump(uint64 ArmTick, const TArray<uint8>& Gray, int32 W, int32 H,
	const TArray<FString>& TagRows)
{
	if (!Async.IsValid() || !Async->Writer.IsValid() || W <= 0 || H <= 0)
	{
		return;
	}
	FAnomalyAsyncWriter::FJob Job;
	Job.bGrayMask = true;
	Job.OutputDir = RunDir;
	Job.ImageRelPath = FString::Printf(TEXT("census_mask/tick_%llu.png"), (unsigned long long)ArmTick);
	Job.RawBytes = Gray;
	Job.Width = W;
	Job.Height = H;
	Async->Writer->Enqueue(MoveTemp(Job));
	++BenchCensusMaskDumpsWritten;

	FString Row = FString::Printf(
		TEXT("{\"arm_tick\":%llu,\"file\":\"census_mask/tick_%llu.png\",\"width\":%d,\"height\":%d,\"tags\":["),
		(unsigned long long)ArmTick, (unsigned long long)ArmTick, W, H);
	for (int32 i = 0; i < TagRows.Num(); ++i)
	{
		if (i > 0) { Row += TEXT(","); }
		Row += TagRows[i];
	}
	Row += TEXT("]}\n");
	FFileHelper::SaveStringToFile(Row, *FPaths::Combine(RunDir, TEXT("census_mask/census_mask_map.jsonl")),
		FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
}

#if !UE_BUILD_SHIPPING
void UAnomalyCaptureSubsystem::SetBenchCensusFixedExpiry(bool bInFixed)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Bench.CensusFixedExpiry: ignored - a capture run is in progress."));
		return;
	}
	bBenchCensusFixedExpiry = bInFixed;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.CensusFixedExpiry -> %s. BENCH DEVICE, console only, no ini key, never in a client ")
		TEXT("payload. ON forces the PRE-m41 FIXED expiry window (the knob alone, cycle length ignored) so ")
		TEXT("D-G1's A-side and B-side can run on ONE binary. NEVER ship a capture taken with this ON."),
		bBenchCensusFixedExpiry ? TEXT("ON") : TEXT("OFF"));
}

void UAnomalyCaptureSubsystem::SetBenchCensusBatchCap(int32 InCap)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Bench.CensusBatchCap: ignored - a capture run is in progress."));
		return;
	}
	if (InCap < 0 || InCap > 55)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Bench.CensusBatchCap: %d is outside [0,55] and is REFUSED. Current value unchanged (%d)."),
			InCap, BenchCensusBatchCap);
		return;
	}
	BenchCensusBatchCap = InCap;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.CensusBatchCap -> %d. BENCH DEVICE, console only, no ini key, never in a client ")
		TEXT("payload. 0 = off. A small cap stretches a census cycle over many more ticks, which is how ")
		TEXT("D-G1 manufactures a cycle longer than the expiry knob without needing a 300-candidate host."),
		BenchCensusBatchCap);
}

void UAnomalyCaptureSubsystem::SetBenchCensusDropEveryNth(int32 InN)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Bench.CensusDropEntry: ignored - a capture run is in progress."));
		return;
	}
	if (InN < 0 || InN > 64)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Bench.CensusDropEntry: %d is outside [0,64] and is REFUSED. Current value unchanged (%d)."),
			InN, BenchCensusDropEveryNth);
		return;
	}
	BenchCensusDropEveryNth = InN;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.CensusDropEntry -> %d. BENCH DEVICE, console only, no ini key, never in a client ")
		TEXT("payload. 0 = off. N omits every Nth prefiltered actor from the census's own candidate list ")
		TEXT("while leaving it visible to the fire path, so census_fires_unseen_candidates is PROVEN ABLE TO ")
		TEXT("BE NON-ZERO (E-G2, G96) - without that its zero on a client host would be blindness, not a ")
		TEXT("reading. NEVER ship a capture taken with this ON."),
		BenchCensusDropEveryNth);
}
#endif

void UAnomalyCaptureSubsystem::SetCensusReservation(bool bInReserve)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.CensusReservation: ignored - a capture run is in progress."));
		return;
	}
	bCensusReservation = bInReserve;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Capture.CensusReservation: %s - R10 host stencil reservation. OFF is a GATE LEVER for the ")
		TEXT("P-C12 companion ONLY (proving the instrument can fail, G96); it must be ON in any real leg, or ")
		TEXT("host-set custom-depth pixels can be COUNTED under a plugin tag. Takes effect BETWEEN RUNS."),
		bCensusReservation ? TEXT("ON") : TEXT("OFF"));
}

void UAnomalyCaptureSubsystem::SetCensusLeakProbe(bool bInProbe)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.CensusLeakProbe: ignored - a capture run is in progress."));
		return;
	}
	bCensusLeakProbe = bInProbe;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Capture.CensusLeakProbe: %s - GATE ARTEFACT, default OFF, MUST be OFF in any build that ships. ")
		TEXT("ON: the census DELIBERATELY leaves exactly one tagged component un-restored so the final ")
		TEXT("CENSUS-HYGIENE check is proven able to report a DIFF (P-C6 companion, G96). Takes effect BETWEEN RUNS."),
		bCensusLeakProbe ? TEXT("ON") : TEXT("off"));
}

void UAnomalyCaptureSubsystem::SetCensusCoArm(bool bInCoArm)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.CensusCoArm: ignored - a capture run is in progress."));
		return;
	}
	bCensusCoArm = bInCoArm;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Capture.CensusCoArm: %s - GATE ARTEFACT, default OFF. ON: the census arms ONLY on ticks where ")
		TEXT("the event mask also armed, forcing the census arm to queue BEHIND the event arm and pop on the ")
		TEXT("NEXT view family - the P-C10 delayed-pop attribution control (R4). Takes effect BETWEEN RUNS."),
		bCensusCoArm ? TEXT("ON") : TEXT("off"));
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeCensusSource() const
{
	if (bCensusFromConsole)
	{
		return TEXT("IAI.Capture.Census (console)");
	}
	if (bCensusFromIni)
	{
		return TEXT("DefaultGame.ini [AnomalyCapture] bSelectionCensusDefault");
	}
	return TEXT("COMPILED DEFAULT (on)");
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeMaskSource() const
{
	if (bMaskMeasureFromConsole)
	{
		return TEXT("IAI.Capture.Mask (console)");
	}
	if (bMaskMeasureFromIni)
	{
		return TEXT("DefaultGame.ini [AnomalyCapture] bMaskMeasureDefault");
	}
	return TEXT("COMPILED DEFAULT (on)");
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeTargetMaskSource() const
{
	if (bTargetMaskFromConsole)
	{
		return TEXT("IAI.Capture.TargetMask (console)");
	}
	if (bTargetMaskFromIni)
	{
		return TEXT("DefaultGame.ini [AnomalyCapture] bTargetMaskDefault");
	}
	return TEXT("COMPILED DEFAULT (on)");
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeTargetMaskIneffectiveReason() const
{
	if (!bTargetMask)                    { return TEXT(" (requested off)"); }
	if (!bMaskMeasure)                   { return TEXT(" (THE MASK IS OFF - the target mask reuses the m26 visible-mask pass, so it cannot run without it)"); }
	if (!bAsyncCapture)                  { return TEXT(" (async capture is off)"); }
	if (EffectiveOutputHeight != 0)      { return TEXT(" (REFUSED: IAI.Capture.OutputHeight is non-zero. The mask is view-rect sized while m28 RESAMPLES the written frame, so the two would disagree in size, and a LABEL MASK MUST NEVER BE FILTERED - bilinear would invent stencil values that were never assigned to anything. Nearest-neighbour mask resampling is a named follow-up, NOT built. Set the output height to 0 to get masks.)"); }
	return TEXT("");
}

void UAnomalyCaptureSubsystem::SetTargetMask(bool bInOn)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.TargetMask: ignored - a capture run is in progress."));
		return;
	}
	bTargetMask = bInOn;
	bTargetMaskFromIni = false;
	bTargetMaskFromConsole = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.TargetMask: %s - m43. Takes effect BETWEEN RUNS. It writes one 8-bit grayscale PNG ")
		TEXT("per captured frame at target_mask/frame_NNNNN.png (numbered by SESSION INDEX, so it sorts with ")
		TEXT("Actual_Frames), whose non-zero values are the stencil tags of the ANOMALY TARGETS visible in ")
		TEXT("that frame. It reuses the m26 visible-mask pass - no new shader, no new render pass - and it ")
		TEXT("does NOT touch the m26 measurement or the veto. Requires the mask (IAI.Capture.Mask)."),
		bTargetMask ? TEXT("ON") : TEXT("off"));
}

int32 UAnomalyCaptureSubsystem::GetShaderJobsPending()
{
#if ANOMALY_CAPTURE
	return GShaderCompilingManager ? GShaderCompilingManager->GetNumRemainingJobs() : 0;
#else
	return 0;
#endif
}

void UAnomalyCaptureSubsystem::GatherAnomalySwapMaterials(TArray<UMaterialInterface*>& Out) const
{
#if ANOMALY_CAPTURE
	Out.Reset();
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	if (!Injector)
	{
		return;
	}
	if (UMaterialInterface* Checker = Injector->GetMissingTextureMaterial()) { Out.Add(Checker); }
	if (UMaterialInterface* Pink = Injector->GetCorruptedTextureMaterial())  { Out.Add(Pink); }
#endif
}

void UAnomalyCaptureSubsystem::GatherAnomalyPrewarmMaterials(TArray<UMaterialInterface*>& Out) const
{
#if ANOMALY_CAPTURE
	GatherAnomalySwapMaterials(Out);
	AnomalyTexCorrupt::GatherCorruptorMaterials(GetWorld(), Out);
#endif
}

bool UAnomalyCaptureSubsystem::IsTexCorruptWarmWanted() const
{
	if (bTargetedMode && (AnomalyTexCorrupt::IsTexCorruptId(TargetAnomalyId)
		|| (TargetAnomalyId == FName(TEXT("stuck_low_mip")) && AnomalyStuckMip::GetRoute() != AnomalyProxyBlur::ERoute::Hold)))
	{
		return true;
	}
	UWorld* World = GetWorld();
	const UAnomalyAutoInjectorSubsystem* Auto = World ? World->GetSubsystem<UAnomalyAutoInjectorSubsystem>() : nullptr;
	return Auto && (Auto->IsAnomalyEnabled(FName(TEXT("uv_corruption"))) || Auto->IsAnomalyEnabled(FName(TEXT("normal_corruption")))
		|| (Auto->IsAnomalyEnabled(FName(TEXT("stuck_low_mip"))) && AnomalyStuckMip::GetRoute() != AnomalyProxyBlur::ERoute::Hold));
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeTexCorruptWarmDrawSource() const
{
	if (bTexCorruptWarmDrawFromConsole)
	{
		return TEXT("IAI.Capture.TexCorruptWarmDraw (console)");
	}
	return TEXT("COMPILED DEFAULT (on)");
}

void UAnomalyCaptureSubsystem::SetTexCorruptWarmDraw(bool bInOn)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.TexCorruptWarmDraw: ignored - a capture run is in progress."));
		return;
	}
	bTexCorruptWarmDraw = bInOn;
	bTexCorruptWarmDrawFromConsole = true;
	UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.TexCorruptWarmDraw: %s - m53. Takes effect BETWEEN RUNS. OFF is the G-COST control for the cold first fire."),
		bTexCorruptWarmDraw ? TEXT("ON") : TEXT("off"));
}

int32 UAnomalyCaptureSubsystem::CountIncompleteAnomalyMaterials() const
{
#if ANOMALY_CAPTURE
	TArray<UMaterialInterface*> Materials;
	GatherAnomalySwapMaterials(Materials);
	int32 Incomplete = 0;
	for (const UMaterialInterface* Material : Materials)
	{
		if (Material && !Material->IsComplete())
		{
			++Incomplete;
		}
	}
	return Incomplete;
#else
	return 0;
#endif
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeShaderPrewarmSource() const
{
	if (bShaderPrewarmFromConsole)
	{
		return TEXT("IAI.Capture.ShaderPrewarm (console)");
	}
	if (bShaderPrewarmFromIni)
	{
		return TEXT("DefaultGame.ini [AnomalyCapture] bShaderPrewarmDefault");
	}
	return TEXT("COMPILED DEFAULT (on)");
}

void UAnomalyCaptureSubsystem::SetShaderPrewarm(bool bInOn)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.ShaderPrewarm: ignored - a capture run is in progress."));
		return;
	}
	bShaderPrewarm = bInOn;
	bShaderPrewarmFromIni = false;
	bShaderPrewarmFromConsole = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.ShaderPrewarm: %s - m47. Takes effect BETWEEN RUNS. Before the first armed frame it ")
		TEXT("calls UMaterialInterface::EnsureIsComplete() on every material this plugin can swap in, which ")
		TEXT("submits any missing shader jobs at ForceLocal priority and BLOCKS until they land. That body is ")
		TEXT("WITH_EDITOR only in the engine, so a packaged build reaches it and does nothing - the cost and ")
		TEXT("the benefit are both editor-side. OFF is the CONTROL leg: it reproduces the pre-m47 behaviour ")
		TEXT("where the first draw of an uncompiled material renders the engine fallback."),
		bShaderPrewarm ? TEXT("ON") : TEXT("off"));
}

void UAnomalyCaptureSubsystem::BenchForceAnomalyShaderRecompile()
{
#if ANOMALY_CAPTURE
	TArray<UMaterialInterface*> Materials;
	GatherAnomalySwapMaterials(Materials);

#if WITH_EDITOR
	const int32 Before = CountIncompleteAnomalyMaterials();
	for (UMaterialInterface* Material : Materials)
	{
		if (Material)
		{
			Material->ForceRecompileForRendering();
		}
	}
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.ForceAnomalyShaderRecompile: BENCH DEVICE - cleared the shader cache of %d anomaly ")
		TEXT("material(s) and asked for a recompile. incomplete BEFORE=%d AFTER=%d, jobs pending=%d. This ")
		TEXT("SYNTHESISES the editor's on-demand-compile condition on purpose: until those maps land, a draw ")
		TEXT("resolves through FMaterialRenderProxy::GetMaterialWithFallback and the target renders the ENGINE ")
		TEXT("FALLBACK. It exists so the m47 counter is proven ABLE TO FIRE - a zero from an instrument that ")
		TEXT("has never fired is blindness, not a reading (G96). NEVER in a client payload."),
		Materials.Num(), Before, CountIncompleteAnomalyMaterials(), GetShaderJobsPending());
#else
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Bench.ForceAnomalyShaderRecompile: REFUSED - UMaterialInterface::ForceRecompileForRendering ")
		TEXT("is WITH_EDITOR only, so this build (%d anomaly material(s) resolved) cannot synthesise the ")
		TEXT("condition. That refusal is itself the point: a packaged build carries precompiled shader maps ")
		TEXT("and CANNOT enter the on-demand-compile path, which is exactly why the editor and packaged legs ")
		TEXT("read differently."),
		Materials.Num());
#endif
#endif
}

void UAnomalyCaptureSubsystem::PrewarmAnomalyShaders()
{
#if ANOMALY_CAPTURE
	ShaderPrewarmMs = -1.0;
	ShaderPrewarmMaterials = 0;
	ShaderPrewarmIncomplete = 0;

	if (!bShaderPrewarm)
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m47): PREWARM SKIPPED - IAI.Capture.ShaderPrewarm is off (from %s). This is the ")
			TEXT("CONTROL configuration; pending=%d at this point."),
			DescribeShaderPrewarmSource(), GetShaderJobsPending());
		return;
	}

	TArray<UMaterialInterface*> Materials;
	GatherAnomalyPrewarmMaterials(Materials);

	const int32 PendingBefore = GetShaderJobsPending();
	const double T0 = FPlatformTime::Seconds();

	for (UMaterialInterface* Material : Materials)
	{
		++ShaderPrewarmMaterials;
		if (!Material->IsComplete())
		{
			++ShaderPrewarmIncomplete;
		}
		Material->EnsureIsComplete();
	}

	ShaderPrewarmMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	const int32 PendingAfter = GetShaderJobsPending();

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m47): PREWARM shaders materials=%d incomplete=%d waited=%.1fms pendingBefore=%d ")
		TEXT("pendingAfter=%d (from %s). incomplete counts materials whose shader map was NOT complete when the ")
		TEXT("run began - the count a host reports is the honest measure of how much on-demand compilation this ")
		TEXT("run would otherwise have done at draw time. It is STRUCTURALLY ZERO in a packaged build, where ")
		TEXT("EnsureIsComplete's body is compiled out, so a zero there is a READING and not a test."),
		ShaderPrewarmMaterials, ShaderPrewarmIncomplete, ShaderPrewarmMs, PendingBefore, PendingAfter,
		DescribeShaderPrewarmSource());
#endif
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeCensusTranslucentWritersSource() const
{
	if (bCensusTranslucentWritersFromConsole)
	{
		return TEXT("IAI.Capture.CensusTranslucentWriters (console)");
	}
	if (bCensusTranslucentWritersFromIni)
	{
		return TEXT("DefaultGame.ini [AnomalyCapture] bCensusIncludeTranslucentCustomDepthWritersDefault");
	}
	return TEXT("COMPILED DEFAULT (off)");
}

int32 UAnomalyCaptureSubsystem::ScanHostPostProcessCustomDepthReaders(UWorld* World, TArray<FString>* OutNames) const
{
	int32 Volumes = 0;
	int32 CameraBlends = 0;
	int32 BlendableEntries = 0;
	int32 MaterialsSeen = 0;
	int32 Readers = 0;
	int32 SceneTextureUsers = 0;
	FString Names;

	const ERHIFeatureLevel::Type FeatureLevel =
		(World && World->Scene) ? World->Scene->GetFeatureLevel() : GMaxRHIFeatureLevel;

	auto ConsiderBlendable = [&](UObject* Object)
	{
		UMaterialInterface* MI = Cast<UMaterialInterface>(Object);
		if (!MI)
		{
			return;
		}
		++MaterialsSeen;

		const FMaterialResource* Resource = MI->GetMaterialResource(FeatureLevel);
		if (!Resource)
		{
			return;
		}
		FMaterialShaderMap* ShaderMap = Resource->GetGameThreadShaderMap();
		if (!ShaderMap)
		{
			return;
		}

		if (ShaderMap->UsesSceneTexture(PPI_PostProcessInput0)
			|| ShaderMap->UsesSceneTexture(PPI_SceneColor)
			|| ShaderMap->UsesSceneTexture(PPI_SceneDepth))
		{
			++SceneTextureUsers;
		}

		const bool bDepth = ShaderMap->UsesSceneTexture(PPI_CustomDepth);
		const bool bStencil = ShaderMap->UsesSceneTexture(PPI_CustomStencil);
		if (bDepth || bStencil)
		{
			++Readers;
			const FString Entry = FString::Printf(TEXT("%s(%s)"), *MI->GetName(),
				(bDepth && bStencil) ? TEXT("depth+stencil") : (bDepth ? TEXT("depth") : TEXT("stencil")));
			Names += TEXT(" ") + Entry;
			if (OutNames)
			{
				OutNames->Add(Entry);
			}
		}
	};

	auto ConsiderSettings = [&](const FPostProcessSettings& Settings)
	{
		for (const FWeightedBlendable& Blendable : Settings.WeightedBlendables.Array)
		{
			++BlendableEntries;
			ConsiderBlendable(Blendable.Object);
		}
	};

	if (World)
	{
		for (TActorIterator<APostProcessVolume> It(World); It; ++It)
		{
			if (APostProcessVolume* Volume = *It)
			{
				++Volumes;
				ConsiderSettings(Volume->Settings);
			}
		}

		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			if (APlayerCameraManager* CameraManager = PC->PlayerCameraManager)
			{
				TArray<FPostProcessSettings> const* BlendSettings = nullptr;
				TArray<float> const* BlendWeights = nullptr;
				CameraManager->GetCachedPostProcessBlends(BlendSettings, BlendWeights);
				if (BlendSettings)
				{
					for (const FPostProcessSettings& Settings : *BlendSettings)
					{
						++CameraBlends;
						ConsiderSettings(Settings);
					}
				}

				++CameraBlends;
				ConsiderSettings(CameraManager->GetCameraCacheView().PostProcessSettings);
			}
		}
	}

	if (Readers > 0)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(census): HOST-PP CUSTOM-DEPTH READERS = %d [%s ] (scanned %d volume(s), %d camera ")
			TEXT("blend(s), %d blendable entr(ies), %d material(s), %d of which read some scene texture). The census tags candidates ")
			TEXT("with CUSTOM DEPTH on captured frames, so a host post-process that READS custom depth or ")
			TEXT("custom stencil can tint or outline census-tagged objects in frames the labels call CLEAN - ")
			TEXT("an unlabelled artifact no counter can see. THIS IS A 'LOOK AT THIS', NOT A DEFECT: the ")
			TEXT("bitmask says the material SAMPLES the texture, never that the sample changes a pixel."),
			Readers, *Names, Volumes, CameraBlends, BlendableEntries, MaterialsSeen, SceneTextureUsers);
	}
	else
	{
#if !UE_BUILD_SHIPPING
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(census): HOST-PP CUSTOM-DEPTH READERS = 0 (scanned %d volume(s), %d camera blend(s), ")
			TEXT("%d blendable entr(ies), %d material(s), %d of which read some scene texture). ")
			TEXT("THE DISCRIMINATOR IS 'blendable entries' vs 'materials': entries 0 means the scanned ")
			TEXT("post-process settings CARRY NO BLENDABLE AT ALL (they only tune exposure/bloom-style ")
			TEXT("values), which is the ordinary case and makes a 0 here a TRUE zero; entries > 0 with ")
			TEXT("materials 0 would mean the walk found blendables it could not resolve, which would be a ")
			TEXT("DEFECT IN THIS SCAN. READ THE SCANNED COUNTS, NOT JUST THE ")
			TEXT("ZERO: a zero with nothing scanned is BLINDNESS, not a clean read (G96) - a synthetic level ")
			TEXT("with no post-process volume and a camera-less pawn reads 0/0/0 legitimately, and the ")
			TEXT("instrument for that case is IAI.Bench.ProbeSceneTextureUsage, not this line. The three ")
			TEXT("sources scanned are the engine's own three (LocalPlayer.cpp:866-881): post-process VOLUMES, ")
			TEXT("the camera manager's CACHED BLENDS (camera modifiers), and the view target's CAMERA POV ")
			TEXT("OVERRIDE. Source of truth per material is its SERIALIZED UsedSceneTextures bitmask, so this ")
			TEXT("works in a cooked build with no editor-only data. ")
			TEXT("LIMITS: it cannot see a reader OUTSIDE the material system (a host scene-view extension, a ")
			TEXT("custom pass, Niagara, UMG, a decal), and it is a snapshot taken now, so a blendable added ")
			TEXT("later is missed. ZERO DOES NOT MEAN 'NOTHING ON THIS HOST READS CUSTOM DEPTH'."),
			Volumes, CameraBlends, BlendableEntries, MaterialsSeen, SceneTextureUsers);
#endif
	}

	return Readers;
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeCensusFloorSource() const
{
	if (bCensusFloorFromConsole)
	{
		return TEXT("IAI.Capture.CensusFloor (console)");
	}
	if (bCensusFloorFromIni)
	{
		return TEXT("DefaultGame.ini [AnomalyCapture] CensusMinDrawnCoveragePctDefault");
	}
	return TEXT("COMPILED DEFAULT (0.5)");
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeCensusCeilingSource() const
{
	if (bCensusCeilingFromConsole)
	{
		return TEXT("IAI.Capture.CensusCeiling (console)");
	}
	if (bCensusCeilingFromIni)
	{
		return TEXT("DefaultGame.ini [AnomalyCapture] CensusMaxDrawnCoveragePctDefault");
	}
	return TEXT("COMPILED DEFAULT (25.0)");
}

void UAnomalyCaptureSubsystem::SetCensusCeilingPct(float InPct)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.CensusCeiling: ignored - a capture run is in progress."));
		return;
	}
	if (InPct > 100.0f)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Capture.CensusCeiling: %.2f is above 100 and is REFUSED (out-of-range is refused, never ")
			TEXT("clamped). Current value unchanged (%.2f)."), InPct, CensusCeilingPct);
		return;
	}
	CensusCeilingPct = InPct;
	bCensusCeilingFromIni = false;
	bCensusCeilingFromConsole = true;
	if (InPct > 0.0f)
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("IAI.Capture.CensusCeiling: %.2f%% - the census eligibility CEILING on MEASURED DRAWN coverage. ")
			TEXT("The band is INCLUSIVE: a candidate is eligible iff floor <= coverage <= ceiling. A MEASURED ")
			TEXT("NON-ZERO candidate ABOVE the ceiling is EXCLUDED CATEGORICALLY, because at scenery scale the ")
			TEXT("LABEL is unusable - not because the anomaly fails. Takes effect BETWEEN RUNS."),
			CensusCeilingPct);
	}
	else
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Capture.CensusCeiling: %.2f - the ceiling is DISABLED (<= 0). NO upper bound is applied and ")
			TEXT("scenery-scale targets ARE eligible. This is a real setting, not an error, and StartRun says so ")
			TEXT("out loud so a disabled ceiling can never read like a healthy one."),
			CensusCeilingPct);
	}
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeTickPinSource() const
{
	if (bTickPinFromConsole)
	{
		return TEXT("IAI.Capture.TickPin (console override, beats the ini)");
	}
	if (bTickPinFromIni)
	{
		return TEXT("DefaultGame.ini [AnomalyCapture] bTickModePinDefault");
	}
	return TEXT("COMPILED DEFAULT (on where the fork is detected)");
}

FString UAnomalyCaptureSubsystem::DescribeLabelsInDelivery() const
{
	const TCHAR* Source = bLabelsInDeliveryFromConsole
		? TEXT("console")
		: (bLabelsInDeliveryFromIni ? TEXT("ini") : TEXT("COMPILED DEFAULT"));
	return FString::Printf(TEXT("%s(%s)"), bLabelsInDelivery ? TEXT("on") : TEXT("off"), Source);
}

void UAnomalyCaptureSubsystem::SetLabelsInDelivery(bool bInWrite)
{
#if ANOMALY_CAPTURE
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.DeliveryLabels: ignored mid-run (stop first)."));
		return;
	}
	bLabelsInDelivery = bInWrite;
	bLabelsInDeliveryFromConsole = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.DeliveryLabels: %s. This decides whether labels.jsonl is written WHEN DELIVERY MODE IS ON; ")
		TEXT("with delivery OFF the file is written regardless and this setting changes nothing. It ADDS a file to the ")
		TEXT("delivered set and nothing else - annotation.json's field set does not move and run.json stays suppressed. ")
		TEXT("The overlay inspection tool reads labels.jsonl, so turning this OFF makes that tool inert on a delivered ")
		TEXT("session."),
		bLabelsInDelivery ? TEXT("ON (labels.jsonl IS written in delivery mode)") : TEXT("off (pre-m32 minimal file set)"));
#endif
}

bool UAnomalyCaptureSubsystem::IsTickPinCompiled()
{
#if ANOMALY_CAPTURE
	return AnomalyTickPin::bCompiled;
#else
	return false;
#endif
}

void UAnomalyCaptureSubsystem::SetTickPin(bool bInPin)
{
#if ANOMALY_CAPTURE
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.TickPin: ignored mid-run (stop first)."));
		return;
	}
	bTickPinEnabled = bInPin;
	bTickPinFromConsole = true;
	if (!AnomalyTickPin::bCompiled)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Capture.TickPin: %s RECORDED but this build is TICKPIN not-compiled (no decoupled-tick ")
			TEXT("fork was detected at build time), so NOTHING is pinned whatever you set. The command exists on ")
			TEXT("every build on purpose - a silently missing command on the host that matters is worse than a ")
			TEXT("command that says it can do nothing."),
			bTickPinEnabled ? TEXT("ON") : TEXT("off"));
		return;
	}
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.TickPin: %s - THE BISECT SWITCH FOR THE PIN, and it takes effect BETWEEN RUNS, not ")
		TEXT("mid-run. It overrides DefaultGame.ini [AnomalyCapture] bTickModePinDefault for this session, which ")
		TEXT("matters because a loose ini beside a package is a no-op (G88) - the cooked config wins, so without ")
		TEXT("this command the unpinned control leg would need a second COOK. Set it 0 and re-capture for the ")
		TEXT("unpinned control, 1 for the pinned leg; the full provenance prints at IAI.Capture.Start."),
		bTickPinEnabled ? TEXT("ON") : TEXT("off"));
#endif
}

void UAnomalyCaptureSubsystem::SetMaskProbe(bool bInProbe)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.MaskProbe: ignored - a capture run is in progress."));
		return;
	}
	bMaskProbe = bInProbe;
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("IAI.Capture.MaskProbe: %s (GATE ARTEFACT, default OFF - one deliberate KNOWN-HIDDEN arm per run ")
		TEXT("to prove the 255 detector, the end-of-frame confirmation and the frame-scoped discard are LIVE. ")
		TEXT("LOCK-1 is bypassed for that ONE arm. INERT IN DELIVERY MODE BY GUARD regardless of this flag. ")
		TEXT("MUST be OFF in any build that ships - see docs/PRE-DELIVERY-CHECKLIST.md)."),
		bMaskProbe ? TEXT("ON") : TEXT("off"));
}

void UAnomalyCaptureSubsystem::SetOutputHeightOverride(int32 InHeight)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.OutputHeight: ignored mid-run (stop first)."));
		return;
	}
	OutputHeightOverride = (InHeight < 0) ? -1 : InHeight;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.OutputHeight: EFFECTIVE READ-BACK = %s. This is the BETWEEN-RUNS override (precedence ")
		TEXT("level 2). It BEATS the ini and is BEATEN by a per-run argument. -1 means CLEARED, which is NOT the ")
		TEXT("same as 0: cleared falls through to the ini or the compiled default, while 0 is a deliberate ")
		TEXT("request for NATIVE that overrides the ini."),
		(OutputHeightOverride < 0)
			? TEXT("-1 (cleared - falls through to the ini / compiled default)")
			: *FString::Printf(TEXT("%d"), OutputHeightOverride));
}

void UAnomalyCaptureSubsystem::SetContentClock(EContentClock InClock)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.ContentClock: ignored mid-run (stop first)."));
		return;
	}
	ContentClock = InClock;
	UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.ContentClock: %s (%s)."),
		ContentClock == EContentClock::Game ? TEXT("game") : TEXT("wall"),
		ContentClock == EContentClock::Game
			? TEXT("content advances on the GAME clock (StackOBot etc.): video.fps stamped at TARGET; a slow run is a capture-time perf issue, not a video defect")
			: TEXT("content advances on the WALL clock (sequencer/real-time titles): a slow run stamps the sustained rate so the video plays at true speed"));
}

void UAnomalyCaptureSubsystem::SetFocusGate(bool bInGate)
{
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.FocusGate: ignored mid-run (stop first)."));
		return;
	}
	bFocusGate = bInGate;
	UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.FocusGate: %s (%s)."),
		bFocusGate ? TEXT("ON") : TEXT("OFF"),
		bFocusGate
			? TEXT("Start waits for game-window focus before the first frame")
			: TEXT("Start begins immediately regardless of focus"));
}

void UAnomalyCaptureSubsystem::StartRun(const FString& BaseDir, bool bPng, int32 InSeed, int32 InFrameCap,
	const FString& InTargetAnomaly, const FString& InTargetActor, const TArray<FString>& InTargetArgs,
	int32 InOutputHeight)
{
#if ANOMALY_CAPTURE
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.Start: already running (stop first)."));
		return;
	}

	UWorld* World = GetWorld();
	UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	if (!World || !Auto)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.Start: no world / no auto-injector (run inside a Game/PIE world)."));
		return;
	}
	UAnomalyInjectorSubsystem* Injector = World->GetSubsystem<UAnomalyInjectorSubsystem>();

	FString CleanBaseDir = BaseDir.TrimStartAndEnd();
	if (CleanBaseDir.Len() >= 2
		&& ((CleanBaseDir.StartsWith(TEXT("\"")) && CleanBaseDir.EndsWith(TEXT("\"")))
			|| (CleanBaseDir.StartsWith(TEXT("'")) && CleanBaseDir.EndsWith(TEXT("'")))))
	{
		CleanBaseDir = CleanBaseDir.Mid(1, CleanBaseDir.Len() - 2).TrimStartAndEnd();
	}
	if (CleanBaseDir.Contains(TEXT("\"")))
	{
		UE_LOG(LogAnomalyCapture, Error,
			TEXT("IAI.Capture.Start: CAP-RUNDIR-REFUSED outDir %s still contains a quote character after unwrapping Ã¢â‚¬â€ ")
			TEXT("REFUSING TO START rather than failing silently at annotation-write time. Pass the path without ")
			TEXT("embedded quotes."),
			*CleanBaseDir);
		return;
	}

	bAutoWasRunning = Auto->IsRunning();
	if (bAutoWasRunning)
	{
		Auto->SetRunning(false);
		UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.Start: paused the auto-injector's Run for the capture (will resume on finish)."));
	}

	Seed = (InSeed >= 0) ? InSeed : Auto->GetSeed();
	Auto->SetSeed(Seed);

	Auto->RevertAllLiveFires();
	if (Injector)
	{
		Injector->RevertAllActive();
	}

	const bool bHasAnomaly = !InTargetAnomaly.IsEmpty();
	const bool bHasActor = !InTargetActor.IsEmpty();
	bTargetedMode = bHasAnomaly && bHasActor;
	TargetAnomalyId = bTargetedMode ? FName(*InTargetAnomaly) : NAME_None;
	TargetActorName = bTargetedMode ? InTargetActor : FString();
	TargetAnomalyArgs = bTargetedMode ? InTargetArgs : TArray<FString>();
	if ((bHasAnomaly || bHasActor) && !bTargetedMode)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Capture.Start: targeted mode needs BOTH an anomaly and a target actor (got only one) Ã¢â‚¬â€ falling back to auto-pool."));
	}

	bFormatPng = bPng;
	FrameCap = FMath::Max(0, InFrameCap);

	if (InOutputHeight >= 0)
	{
		EffectiveOutputHeight = InOutputHeight;
		OutputHeightSource = EOutputHeightSource::PerRun;
	}
	else if (OutputHeightOverride >= 0)
	{
		EffectiveOutputHeight = OutputHeightOverride;
		OutputHeightSource = EOutputHeightSource::Override;
	}
	else if (bOutputHeightFromIni)
	{
		EffectiveOutputHeight = OutputHeightIni;
		OutputHeightSource = EOutputHeightSource::Ini;
	}
	else
	{
		EffectiveOutputHeight = 0;
		OutputHeightSource = EOutputHeightSource::CompiledDefault;
	}
	EffectiveOutputHeight = FMath::Max(0, EffectiveOutputHeight);

	const FString ConfiguredBase = CleanBaseDir.IsEmpty() ? AnomalyDefaults::GetDefaultCaptureOutputDir() : FString();
	const FString Base = !CleanBaseDir.IsEmpty()
		? CleanBaseDir
		: (!ConfiguredBase.IsEmpty() ? ConfiguredBase : FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AnomalyCaptures")));
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture: output base dir = '%s' (source=%s; default=%s)."),
		*Base,
		!CleanBaseDir.IsEmpty() ? TEXT("argument") : (!ConfiguredBase.IsEmpty() ? TEXT("default_setting") : TEXT("project_saved")),
		*AnomalyDefaults::DescribeDefaultCaptureOutputDir());
	const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d-%H%M%S"));
	const FString BaseId = FString::Printf(TEXT("session_%s"), *Stamp);
	SessionId = BaseId;
	RunDir = FPaths::Combine(Base, SessionId);
	for (int32 Disamb = 2; IFileManager::Get().DirectoryExists(*RunDir); ++Disamb)
	{
		SessionId = FString::Printf(TEXT("%s-%d"), *BaseId, Disamb);
		RunDir = FPaths::Combine(Base, SessionId);
	}

	if (!IFileManager::Get().MakeDirectory(*FPaths::Combine(RunDir, TEXT("Actual_Frames")), true))
	{
		UE_LOG(LogAnomalyCapture, Error,
			TEXT("IAI.Capture.Start: CAP-RUNDIR-REFUSED could not create run directory %s Ã¢â‚¬â€ REFUSING TO START ")
			TEXT("rather than failing silently at annotation-write time. Check the outDir argument."),
			*RunDir);
		RunDir.Reset();
		SessionId.Reset();
		if (bAutoWasRunning)
		{
			Auto->SetRunning(true);
			bAutoWasRunning = false;
		}
		return;
	}
	LastRunDir = RunDir;

	StartRunLog();
	if (Async.IsValid())
	{
		if (Async->ChangeStage.IsValid())
		{
			if (Async->ChangeStage->HasSession()) { Async->ChangeStage->CloseAndPersist(); }
			else { Async->ChangeStage->Discard(); }
		}
		Async->ChangeStage.Reset();
		if (FAnomalyChangeStage::IsEnabled()) { Async->ChangeStage = MakeShared<FAnomalyChangeStage, ESPMode::ThreadSafe>(RunDir); }
	}

	int32 VW = 0, VH = 0;
	if (UGameViewportClient* GV = World->GetGameViewport())
	{
		FVector2D Size = FVector2D::ZeroVector;
		GV->GetViewportSize(Size);
		VW = (int32)Size.X;
		VH = (int32)Size.Y;
	}
	ViewportW = VW;
	ViewportH = VH;

	const FEngineVersion& EV = FEngineVersion::Current();
	EngineVersion = FString::Printf(TEXT("%u.%u"), (uint32)EV.GetMajor(), (uint32)EV.GetMinor());
	EngineProject = FApp::GetProjectName();

	BurstsDone = 0;
	FramesWritten = 0;
	PositiveFramesWritten = 0;
	ZeroMatchBursts = 0;
	SettleFramesArmed = 0;
	SettleFramesWritten = 0;
	FramesArmed = 0;
	OrphanCompletions = 0;
	SyncLabelRowsFailed = 0;
	bWriterFlushComplete = true;
	bWriterStalled = false;
	bWriterStallStopPending = false;
	ArmedTickBySession.Reset();
	DropCauseBySession.Reset();
	UnarmedTickCause.Reset();
	NonManifestedEvents = 0;
	VetoedEvents = 0;
	BlinkTerrainEvents = 0;
	BlinkEventsInRun = 0;
	VetoedEventIds.Reset();
	SessionFrameIndex = 0;
	CameraClipAccum = FCameraClipRunAccum();
	SyncResamplesPerformed = 0;
	SyncFirstWrittenW = 0;
	SyncFirstWrittenH = 0;
	SyncDimMismatches = 0;
	bLoggedFirstFrameMeasuredLine = false;
	FirstFrameTimeSeconds = -1.0;
	LastFrameTimeSeconds = -1.0;
	FirstArmWallSeconds = -1.0;
	LastArmWallSeconds = -1.0;
	TicksAtFirstArm = -1;
	TicksAtLastArm = -1;
	GameClockSpeedRatio = 1.0;
	bPaceInitialized = false;
	NextPaceWallTarget = 0.0;
	bEarlyRatioWarned = false;
	LastRunPacing = FLastRunPacing();
	ViewRing.Reset();
	if (Async.IsValid())
	{
		Async->SessionEvents.Reset();
		Async->SessionTransitions.Reset();
	}

	if (bAsyncCapture)
	{
		EnsureCapturer();
		if (Async.IsValid())
		{
			Async->PendingSnapshots.Empty();
			if (Async->Writer.IsValid())
			{
				Async->Writer->ResetCounters();
			}
		}
	}

	bRunning = true;
	bRunBegun = false;
	bRectDeltaLogged = false;

	if (bSveCapture && Async.IsValid() && Async->SveCapturer.IsValid())
	{
		UGameViewportClient* OwnerGV = World ? World->GetGameViewport() : nullptr;
		const FRenderTarget* OwnerTarget = (OwnerGV && OwnerGV->Viewport)
			? static_cast<const FRenderTarget*>(OwnerGV->Viewport) : nullptr;
		AnomalySveKeyRing::Reset();
		Async->SveCapturer->Reset();
		Async->SveCapturer->SetOwnerView(World ? World->Scene : nullptr, OwnerTarget);
		Async->SveCapturer->SetActive(true);
	}
	if (Async.IsValid() && Async->MaskExtension.IsValid())
	{
		UGameViewportClient* OwnerGV = World ? World->GetGameViewport() : nullptr;
		const FRenderTarget* OwnerTarget = (OwnerGV && OwnerGV->Viewport)
			? static_cast<const FRenderTarget*>(OwnerGV->Viewport) : nullptr;
		Async->MaskExtension->SetOwnerView(World ? World->Scene : nullptr, OwnerTarget);
	}

	if (Async.IsValid() && Async->Capturer.IsValid())
	{
		Async->Capturer->ResetReadbackLayout();
	}

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("=== Capture(mask): EFFECTIVE FOR THIS RUN - mask %s, default from %s, maskReduce=%s(from %s) === ")
		TEXT("READ THIS LINE, NOT THE ")
		TEXT("INI. Mask off means the m26 H5 cure is INACTIVE and this session labels exactly as m25 did. In a ")
		TEXT("packaged build the ini that counts is the COOKED DefaultGame.ini - a loose ini beside the package ")
		TEXT("is a SILENT NO-OP (G88), which is why this line reports the EFFECTIVE value and not the file."),
		bMaskMeasure ? TEXT("ON (measure, report and veto)") : TEXT("off"),
		DescribeMaskSource(),
		LexToStringAnomalyMaskReduceMode(GMaskReduceMode), DescribeMaskReduceSource());

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("=== Capture(m28): EFFECTIVE FOR THIS RUN - requested output height %d, from %s === READ THIS LINE, ")
		TEXT("NOT THE INI. 0 means NATIVE: no resample runs and the written frames are byte-identical to a ")
		TEXT("pre-m28 build. The render is ALWAYS native - this resamples at the WRITE step only, so it cannot ")
		TEXT("affect selection, labelling geometry or the m26/m27 mask veto. Width is NEVER specified: it is ")
		TEXT("derived from each frame's own aspect, so a non-aspect-preserving output is unrepresentable. A ")
		TEXT("request at or above the frame's own height is NOT an upscale - it yields native. In a packaged ")
		TEXT("build the ini that counts is the COOKED DefaultGame.ini - a loose ini beside the package is a ")
		TEXT("SILENT NO-OP (G88), which is why this line reports the EFFECTIVE value and not the file. The ")
		TEXT("ACTUAL output size is measured from the first written frame and logged separately."),
		EffectiveOutputHeight, DescribeOutputHeightSource());

	bTargetMaskEffective = bTargetMask && bMaskMeasure && bAsyncCapture && (EffectiveOutputHeight == 0);
	TargetMaskMeasured = 0;
	TargetMaskHiddenBlank = 0;
	TargetMaskUnavailable = 0;
	TargetMaskPendingSessionIndex.Reset();
	TargetMaskPendingTags.Reset();
	TargetMaskPendingTagEvent.Reset();
	TargetMaskFirstFrame.Reset();
	TargetMaskLastFrame.Reset();
	TargetMaskOutcome.Reset();
	bTargetMaskUnavailableReasonLogged = false;
	FramesConditionLost = 0;
	ObservableFramesTotal = 0;
	FramesDrawnUnexpected = 0;
	TargetDrawnMeasuredRows = 0;
	StuckMipFramesHeld = 0;
	DeferredOnsetTimeouts = 0;
	DeferredOnsetPrerollMax = -1;
	bDeferredOnsetWindowStarted = false;
	DeferredOnsetWaitFrames = 0;
	DeferredOnsetTimeoutsById.Reset();
	DeferredOnsetClockFrames = 0;
	bDeferredOnsetClockRestarted = false;
	DeferredOnsetClockRestarts = 0;
	AnomalyLodTrigger::ResetPredictStats(GetWorld());
	bPositivesExtending = false;
	PositivesExtensionFramesThisBurst = 0;
	LodWindowExtensionFrames = 0;
	bLodFiredThisRun = false;
	LodUntriggeredEventIds.Reset();
	LodEventsByKind.Reset();
	LodSwapsByCause.Reset();
	LodRenderMismatchFrames = 0;
	LodRenderCheckedFrames = 0;
	AnomalyStuckMip::ResetRunStats();
	AnomalyTexCorrupt::ResetRunStats();
	TexCorruptWarmDraws = -1;
	bTexCorruptWarmBegun = false;
	if (Async.IsValid())
	{
		Async->ResetRenderTruth();
	}
	bRenderTruthRun = bSveCapture && bAsyncCapture && !GBenchStuckMipLegacyTiming;
	StuckMipSettleTailFrames = FMath::Clamp(GStuckMipSettleTailFrames.GetValueOnGameThread(), 0, 120);
	StuckMipTrailTimeoutFrames = FMath::Max(1, AnomalyDefaults::GetStuckMipRestoreTimeout());
	TexCorruptM52OverlapFrames = 0;
	if (UAnomalyInjectorSubsystem* RtInjector = GetWorld() ? GetWorld()->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr)
	{
		RtInjector->ClearAnomalyRefusals();
		RtInjector->ClearReservedActors();
		RtInjector->ResetExclusionStats();
		RegisterExclusionTrailProvider();
		if (!bRenderTruthRun && !GBenchStuckMipLegacyTiming)
		{
			RtInjector->SetAnomalyRefusal(FName(TEXT("stuck_low_mip")),
				TEXT("no_render_record: this capture run does not use the SVE grab point with async capture, so no ")
				TEXT("render-thread residency record exists for a captured frame and the label could only follow the ")
				TEXT("game-thread mirror, which is known to be late at onset and early at offset"));
		}
	}
	if (Async.IsValid())
	{
		if (bRenderTruthRun)
		{
			AdoptCarriedTrails();
		}
		else if (Async->CarriedTrails.Num() > 0)
		{
			ApplyCarriedTrailOwnership(true);
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m52): %d CARRIED restore(s) cannot be observed by this run - it has no render-thread residency ")
				TEXT("record (not SVE + async). Their target reservation and m52 refusal stay in force; a later render-record ")
				TEXT("run adopts them."),
				Async->CarriedTrails.Num());
		}
	}
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("=== Capture(m52): EFFECTIVE FOR THIS RUN - stuck_low_mip label source %s, settle tail %d frame(s) ")
		TEXT("(IAI.StuckMip.SettleTailFrames), restore trail timeout %d captured frame(s), texture purity rule %s === ")
		TEXT("With the render record, a frame is labelled iff that frame's own render drew a held texture below its ")
		TEXT("baseline; the event outlives the revert until a record shows every texture back; the next burst waits."),
		bRenderTruthRun ? TEXT("RENDER RECORD") : (GBenchStuckMipLegacyTiming ? TEXT("LEGACY GAME-THREAD MIRROR (IAI.Bench.StuckMipLegacyTiming)") : TEXT("NONE - stuck_low_mip refused")),
		StuckMipSettleTailFrames, StuckMipTrailTimeoutFrames,
		AnomalyStuckMip::IsLegacyPurityLeverOn() ? TEXT("LEGACY visible-only (IAI.Bench.StuckMipLegacyPurity)") : TEXT("exactly one user component in the whole loaded world"));
	ResolveLabelSyncForRun();
	ExposureLumBySessionIndex.Reset();
	ExposureExclusionMask.Reset();
	ExposureExclusionFolded.Reset();
	ExposureExclusionW = 0;
	ExposureExclusionH = 0;
	ExposureExclusionPx = 0;
	FramesExposureDip = 0;
	FramesExposureDipSuppressed = 0;
	ExposureDipFirstIndex = -1;
	if (Async.IsValid())
	{
		Async->TargetMaskHeldFrames.Reset();
	}
	TargetMaskSelfTagged.Reset();
	TargetMaskOwnSerial = 0;
	TargetMaskTagFlips = 0;
	TargetMaskEventRetags = 0;
	TargetMaskW = 0;
	TargetMaskH = 0;
	TargetMaskArmedSessionIndex = -1;
	{
		const TCHAR* Why = DescribeTargetMaskIneffectiveReason();
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("=== Capture(m43): TARGET MASK %s FOR THIS RUN%s - requested %s, from %s, output dir '%s/target_mask' === ")
			TEXT("READ THIS LINE, NOT THE INI. One 8-bit grayscale PNG per captured frame, numbered by SESSION ")
			TEXT("INDEX; non-zero pixel values are the stencil tags of the ANOMALY TARGETS visible in that frame ")
			TEXT("and 0 is background. mask_map.json maps value+event to target and anomaly type. m44: A FILE ")
			TEXT("EXISTS IF AND ONLY IF IT HAS CONTENT - no all-zero PNG is written. labels.jsonl mask_state ")
			TEXT("says which fact a frame carries: 'present' (measured, a target was visible), 'empty' ")
			TEXT("(measured, the target drew nothing) or 'unmeasured' (no measurement exists). empty and ")
			TEXT("unmeasured are DIFFERENT FACTS. It reuses the m26 pass and does NOT change the ")
			TEXT("m26 measurement, the veto, or annotation.json. Delivery mode does NOT suppress it."),
			bTargetMaskEffective ? TEXT("ON") : TEXT("OFF"), Why,
			bTargetMask ? TEXT("on") : TEXT("off"), DescribeTargetMaskSource(), *RunDir);
	}

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("=== Capture(m47): SHADER PREWARM %s FOR THIS RUN - requested %s, from %s === READ THIS LINE, ")
		TEXT("NOT THE INI. When on, every material this plugin can swap in is driven to a complete shader map ")
		TEXT("BEFORE the first armed frame, so an anomaly's first frames cannot draw the engine fallback while ")
		TEXT("the label says the anomaly is present. The engine body it calls is WITH_EDITOR only: on a ")
		TEXT("packaged build this runs and does nothing, which is why frames_shaders_pending == 0 there is a ")
		TEXT("READING and the black-frame pixel gate is what actually tests a packaged cook."),
		bShaderPrewarm ? TEXT("ON") : TEXT("OFF"),
		bShaderPrewarm ? TEXT("on") : TEXT("off"), DescribeShaderPrewarmSource());

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("=== Capture(m53): TEXCORRUPT WARM DRAW %s FOR THIS RUN (from %s) - %s ==="),
		bTexCorruptWarmDraw ? TEXT("ON") : TEXT("OFF"), DescribeTexCorruptWarmDrawSource(),
		IsTexCorruptWarmWanted() ? TEXT("an m53 id is targeted or enabled, so a 2-frame NON-CAPTURING phase runs before the lead-in") : TEXT("no m53 id is targeted or enabled, so no phase is added and the run is byte-identical to one without m53"));

	bCensusEffective = bCensus && bMaskMeasure && bAsyncCapture;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("=== Capture(census): EFFECTIVE FOR THIS RUN - census %s (requested %s, from %s), floor=%.2f%%(from %s), ")
		TEXT("ceiling=%s(from %s) [band is INCLUSIVE: eligible iff floor <= coverage <= ceiling], ")
		TEXT("maxVerdictAgeTicks=%d(%s, m41: the FLOOR of the freshness window, not a fixed age), ")
		TEXT("excludeTranslucent=%d(%s), includeTranslucentWriters=%d(%s), reservation=%d ")
		TEXT("=== READ THIS LINE, NOT THE INI. ")
		TEXT("The census measures DRAWN PIXELS per selection candidate (m26 mask + m34 reduce, rolling batches ")
		TEXT("upstream of selection); the armed-frame measurement and the ZERO-ONLY veto are unchanged and remain ")
		TEXT("the backstop; annotation.json's field set does not move."),
		bCensusEffective ? TEXT("ON") : TEXT("off"),
		bCensus ? TEXT("on") : TEXT("off"), DescribeCensusSource(),
		CensusFloorPct, DescribeCensusFloorSource(),
		(CensusCeilingPct > 0.0f)
			? *FString::Printf(TEXT("%.2f%%"), CensusCeilingPct)
			: TEXT("DISABLED (<=0; NO upper bound is applied and scenery-scale targets ARE eligible)"),
		DescribeCensusCeilingSource(),
		CensusMaxVerdictAgeTicks,
		bCensusMaxAgeFromConsole ? TEXT("console") : (bCensusMaxAgeFromIni ? TEXT("ini") : TEXT("compiled")),
		bCensusExcludeTranslucent ? 1 : 0,
		bCensusTranslucentFromConsole ? TEXT("console") : (bCensusTranslucentFromIni ? TEXT("ini") : TEXT("compiled")),
		bCensusIncludeTranslucentWriters ? 1 : 0, DescribeCensusTranslucentWritersSource(),
		bCensusReservation ? 1 : 0);
	if (bCensus && !bCensusEffective)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(census): THE MASK IS OFF, so the census is INACTIVE for this run - it requires the ")
			TEXT("mask (currently %d, from %s) and async capture (currently %d). m41 ships BOTH compiled ")
			TEXT("defaults ON, so reaching this line means something TURNED THE MASK OFF: console ")
			TEXT("(IAI.Capture.Mask 0) or an ini key setting bMaskMeasureDefault=False. It is never the ")
			TEXT("shipped default and must never read as routine noise. A census that silently did not run ")
			TEXT("would look like a clean null, which is why this is a WARNING."),
			bMaskMeasure ? 1 : 0, DescribeMaskSource(), bAsyncCapture ? 1 : 0);
	}

	if (bMaskMeasure && Async.IsValid())
	{
		if (Async->MaskExtension.IsValid())
		{
			Async->MaskExtension->Reset();
			Async->MaskExtension->SetReduceMode(GMaskReduceMode);
		}
		Async->TagLedger.Reset();
		Async->TagLedger.BenchPoolLimit = BenchTagPoolLimit;
		bBenchForceTagCollisionFired = false;
		TagOwnerViolations = 0;
		if (bCensusReservation)
		{
			Async->TagLedger.HostReserved = AnomalyStencilTag::SnapshotHostReservedValues(World);
		}
		{
			TArray<uint8> ReservedSorted = Async->TagLedger.HostReserved.Array();
			ReservedSorted.Sort();
			FString ReservedList;
			for (uint8 V : ReservedSorted)
			{
				ReservedList += FString::Printf(TEXT(" %d"), (int32)V);
			}
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(mask): M36 STENCIL RESERVATION %s - reserved=%d [%s ]. Host-set bRenderCustomDepth ")
				TEXT("with a stencil value in 200..254, snapshotted at StartRun, is never assigned by the census ")
				TEXT("OR the event allocator this run: hygiene restores host values AFTER, this prevents host ")
				TEXT("pixels being COUNTED under a plugin tag DURING. No per-cycle rescan in v1."),
				bCensusReservation ? TEXT("ON") : TEXT("OFF (gate lever - P-C12 companion only)"),
				Async->TagLedger.HostReserved.Num(), *ReservedList);
		}
		AnomalyStencilTag::SnapshotCustomDepthEnabled(World, Async->PreRunStencilSnapshot);
		Async->MaskMeasure.BeginRun(&Async->TagLedger);
		Async->MaskMeasure.SetArmWindowGate(!bBenchVetoArmUngated);
		bMaskProbeFiredThisRun = false;
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(mask): m26 SLICES 1+2+3 ACTIVE - MEASURE, REPORT AND VETO. annotation.json's ")
			TEXT("ALREADY-SHIPPING mask{provided} carries the measurement tri-state's bool (NOT_MEASURED -> ")
			TEXT("false, MEASURED_ZERO/MEASURED_NONZERO -> true); NO sub-fields are added and depth{} is ")
			TEXT("untouched. THE VETO IS ZERO-ONLY: an event is removed from annotation.json IF AND ONLY IF it ")
			TEXT("is manifested AND its target was MEASURED at ZERO drawn pixels. NOT_MEASURED is never ")
			TEXT("vetoed, and a measured NON-ZERO count is never vetoed however small a fraction of its ")
			TEXT("claimed extent it is - there is NO ratio and NO threshold. The captured frames are NOT ")
			TEXT("un-written. Reserved stencil base %d, max %d arms/event."),
			AnomalyStencilTag::ReservedStencilBase, FAnomalyMaskMeasure::MaxArmsPerEvent);
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(mask): probe EFFECTIVE=%d (flag=%d, deliveryMode=%d - the probe is INERT in ")
			TEXT("delivery mode by GUARD regardless of the flag; default OFF; gate use only)."),
			(bMaskProbe && !bDeliveryMode) ? 1 : 0, bMaskProbe ? 1 : 0, bDeliveryMode ? 1 : 0);
	}

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture: grab point EFFECTIVE = %s (sve=%d, sveCapturer=%d, sveExtension=%d, backbufferCapturer=%d, forceMiss=%d)."),
		bSveCapture ? TEXT("SVE/scene-colour (UI-free)") : TEXT("backbuffer (UI included)"),
		bSveCapture ? 1 : 0,
		(Async.IsValid() && Async->SveCapturer.IsValid()) ? 1 : 0,
		(Async.IsValid() && Async->SveExtension.IsValid()) ? 1 : 0,
		(Async.IsValid() && Async->Capturer.IsValid()) ? 1 : 0,
		AnomalySveKeyRing::GetForceMissMode());

	if (bFocusGate && HasGameWindow(World) && !IsGameWindowFocused(World))
	{
		Phase = ECapturePhase::ArmedPending;
		ArmWaitStartWall = FPlatformTime::Seconds();
		LastArmWaitLogWall = ArmWaitStartWall;
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("=== Capture ARMED: %s | waiting for game-window focus before the first frame (Start held; focus the game window to begin, or IAI.Capture.Stop to cancel) ==="),
			*RunDir);
	}
	else
	{
		BeginActualRun();
	}
#else
	UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.Start: capture compiled out (ANOMALY_CAPTURE=0)."));
#endif
}

bool UAnomalyCaptureSubsystem::ResolveRunLogEffective(FString& OutSource) const
{
#if ANOMALY_CAPTURE
	if (RunLogOverride >= 0)
	{
		OutSource = FString::Printf(TEXT("forced %s, from IAI.Capture.RunLog"),
			RunLogOverride != 0 ? TEXT("ON") : TEXT("OFF"));
		return RunLogOverride != 0;
	}
	if (bRunLogFromIni && RunLogIni >= 0)
	{
		OutSource = FString::Printf(TEXT("forced %s, from DefaultGame.ini [AnomalyCapture] RunLogDefault"),
			RunLogIni != 0 ? TEXT("ON") : TEXT("OFF"));
		return RunLogIni != 0;
	}
	OutSource = FString::Printf(TEXT("auto, from delivery=%s"), bDeliveryMode ? TEXT("on") : TEXT("off"));
	return !bDeliveryMode;
#else
	OutSource = TEXT("compiled out");
	return false;
#endif
}

void UAnomalyCaptureSubsystem::StartRunLog()
{
#if ANOMALY_CAPTURE
	FString Source;
	const bool bWant = ResolveRunLogEffective(Source);

	if (bWant)
	{
		const FString Path = FPaths::Combine(RunDir, TEXT("anomaly_log.txt"));
		const FString Header = FString::Printf(
			TEXT("# anomaly_log.txt - LogAnomaly + LogAnomalyCapture for THIS RUN ONLY. session=%s dir=%s ")
			TEXT("| timestamps are forced UTC and the bracketed number is GFrameCounter modulo 1000, regardless of ")
			TEXT("this build's log.Timestamp setting, so a line here joins to labels.jsonl frame_index. ")
			TEXT("| written and flushed ONE LINE AT A TIME, so a process killed mid-run still leaves everything ")
			TEXT("logged before the kill."),
			*SessionId, *RunDir);

		RunLog = MakeUnique<FAnomalyRunLog>();
		if (RunLog->Open(Path, Header))
		{
			GLog->AddOutputDevice(RunLog.Get());
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(runlog): EFFECTIVE FOR THIS RUN - run log ON (%s) -> %s"), *Source, *Path);
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(runlog): this file carries LogAnomaly and LogAnomalyCapture ONLY, for this run only. ")
				TEXT("It is CLOSED at FinishRun, so any async-writer tail lines emitted after that point are in the ")
				TEXT("MAIN log ONLY and will not appear here."));
		}
		else
		{
			RunLog.Reset();
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(runlog): EFFECTIVE FOR THIS RUN - run log was ON (%s) but the file could NOT be opened ")
				TEXT("at %s, so NO anomaly_log.txt will be written. Reported rather than silently degraded: a run ")
				TEXT("with no run log must never read like a run that was not asked for one."),
				*Source, *Path);
		}
	}
	else
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(runlog): EFFECTIVE FOR THIS RUN - run log OFF (%s) - NO anomaly_log.txt will be written."),
			*Source);
	}

	if (bRunLogVerbose && !bRunLogVerbosityRaised)
	{
		RunLogSavedVerbosity = (uint8)LogAnomaly.GetVerbosity();
		LogAnomaly.SetVerbosity(ELogVerbosity::Verbose);
		bRunLogVerbosityRaised = true;
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(runlog): VERBOSITY RAISED - LogAnomaly %s(%d) -> Verbose(%d) FOR THIS RUN ONLY, and it is ")
			TEXT("RESTORED at FinishRun. The blinking toggle line is Verbose (Anomaly_Blinking.cpp:95) and is absent ")
			TEXT("from any run that did not ask for it. The device FILTERS; this knob is the only thing that RAISES, ")
			TEXT("and it never leaves the level changed."),
			::ToString((ELogVerbosity::Type)RunLogSavedVerbosity), (int32)RunLogSavedVerbosity,
			(int32)ELogVerbosity::Verbose);
		UE_LOG(LogAnomaly, Verbose, TEXT("Capture(runlog): RUNLOG-VERBOSE-PROBE raised=1"));
	}
#endif
}

void UAnomalyCaptureSubsystem::EndRunLog()
{
#if ANOMALY_CAPTURE
	if (bRunLogVerbosityRaised)
	{
		LogAnomaly.SetVerbosity((ELogVerbosity::Type)RunLogSavedVerbosity);
		bRunLogVerbosityRaised = false;
		UE_LOG(LogAnomaly, Verbose, TEXT("Capture(runlog): RUNLOG-VERBOSE-PROBE raised=0"));
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(runlog): VERBOSITY RESTORED - LogAnomaly is back to %s(%d). The paired probe is the proof ")
			TEXT("BOTH WAYS: RUNLOG-VERBOSE-PROBE raised=1 is present because the raise took, and raised=0 is ABSENT ")
			TEXT("because the restore took. A restore never shown to suppress anything is not a restore."),
			::ToString((ELogVerbosity::Type)RunLogSavedVerbosity), (int32)RunLogSavedVerbosity);
	}

	if (!RunLog.IsValid())
	{
		return;
	}

	const FString Path = RunLog->GetFilePath();
	const int32 Lines = RunLog->GetLinesWritten();

	GLog->RemoveOutputDevice(RunLog.Get());
	RunLog->Close(TEXT("# closed at FinishRun; any writer tail lines after this point are in the main log only."));
	RunLog.Reset();

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(runlog): CLOSED %s (%d line(s) plus the close marker). This line itself is in the MAIN log only ")
		TEXT("- the device was already removed when it was emitted, which is the same reason the writer's tail lines ")
		TEXT("are."),
		*Path, Lines);
#endif
}

void UAnomalyCaptureSubsystem::SetRunLog(int32 InState)
{
#if ANOMALY_CAPTURE
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.RunLog: ignored - a capture run is in progress."));
		return;
	}
	if (InState < -1 || InState > 1)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("IAI.Capture.RunLog: %d is outside [-1..1] and is REFUSED (out-of-range is refused, never clamped). ")
			TEXT("Current value unchanged (%d)."),
			InState, RunLogOverride);
		return;
	}
	RunLogOverride = InState;
	FString Source;
	const bool bEff = ResolveRunLogEffective(Source);
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.RunLog: EFFECTIVE READ-BACK = %s (%s). -1 auto mirrors run.json (ON when delivery is off), ")
		TEXT("0 off, 1 on. Takes effect at the next IAI.Capture.Start, not mid-run. It adds ONE FILE, ")
		TEXT("anomaly_log.txt; no artifact field moves."),
		bEff ? TEXT("ON") : TEXT("OFF"), *Source);
#endif
}

void UAnomalyCaptureSubsystem::SetRunLogVerbose(bool bInVerbose)
{
#if ANOMALY_CAPTURE
	if (bRunning)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.RunLogVerbose: ignored - a capture run is in progress."));
		return;
	}
	bRunLogVerbose = bInVerbose;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("IAI.Capture.RunLogVerbose: EFFECTIVE READ-BACK = %d. ON raises LogAnomaly to Verbose FOR THE DURATION ")
		TEXT("OF ONE RUN and RESTORES the prior level at FinishRun, echoing both transitions. It is SEPARATE from ")
		TEXT("the run log itself, which only ever FILTERS and never raises. Takes effect at the next ")
		TEXT("IAI.Capture.Start."),
		bRunLogVerbose ? 1 : 0);
#endif
}

void UAnomalyCaptureSubsystem::BeginActualRun()
{
#if ANOMALY_CAPTURE
	StartFrame = GFrameCounter;

	AnomalyLabel::FRunManifest M;
	M.Seed = Seed;
	M.SettleFrames = SettleFrames;
	M.ViewLagFrames = ViewLagFrames;
	M.PreFrames = PreFrames;
	M.PositiveFrames = PositiveFrames;
	M.PostFrames = PostFrames;
	M.BurstCount = BurstCount;
	M.FrameCap = FrameCap;
	M.SessionId = SessionId;
	M.ViewportW = ViewportW;
	M.ViewportH = ViewportH;
	M.Format = bFormatPng ? TEXT("png") : TEXT("jpeg");
	M.StartFrame = StartFrame;
	M.StartTimeUtc = FDateTime::UtcNow().ToIso8601();
	M.Mode = bTargetedMode ? TEXT("targeted") : TEXT("auto_pool");
	M.TargetAnomaly = bTargetedMode ? TargetAnomalyId.ToString() : FString();
	M.TargetActor = bTargetedMode ? TargetActorName : FString();
	M.TargetFps = VideoFps;
	M.bPaced = bPaceCapture;
	if (!bDeliveryMode)
	{
		AnomalyLabel::WriteRunManifest(RunDir, M);
	}

	bSavedUseFixedTimeStep = FApp::UseFixedTimeStep();
	SavedFixedDeltaTime = FApp::GetFixedDeltaTime();
	FApp::SetUseFixedTimeStep(true);
	FApp::SetFixedDeltaTime(1.0 / (double)VideoFps);
	bFixedTimeStepOverridden = true;

	AnomalyViewport::ResetTargetExclusionStats();
	AnomalyTerrain::ResetRunStats();
	PatternExcludedTargets = 0;
	TranslucentOnlyExcludedTargets = 0;
	HiddenExcludedTargets = 0;
	HlodProxyExcludedTargets = 0;

	FramesShadersPending = 0;
	PrewarmAnomalyShaders();

	TickPinReasserts = 0;
	CaptureGameTicks = 0;
	bTickPinApplied = false;
	TickPinSaved = -1;
	if (AnomalyTickPin::bCompiled && bTickPinEnabled)
	{
		TickPinSaved = AnomalyTickPin::Read() ? 1 : 0;
		AnomalyTickPin::Write(false);
		bTickPinApplied = true;
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(tickpin): TICKPIN active saved=%d (decoupled sim/render tick forced OFF for the ")
			TEXT("duration of this capture, re-applied every capture tick, restored at finish; default from %s%s)."),
			TickPinSaved,
			DescribeTickPinSource(),
			AnomalyTickPin::bForkDefineVisible ? TEXT("; fork build define visible to this TU") : TEXT(""));
	}
	else if (AnomalyTickPin::bCompiled)
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(tickpin): TICKPIN disabled-by-ini (the fork WAS detected at build time; the pin is off ")
			TEXT("for this session, default from %s). This is the UNPINNED CONTROL leg."),
			DescribeTickPinSource());
	}
	else
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(tickpin): TICKPIN not-compiled (no decoupled-tick fork detected) Ã¢â‚¬â€ this build never ")
			TEXT("touches the engine tick mode and behaves exactly as it did before the pin existed."));
	}

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("=== Capture(G-M9): EFFECTIVE FOR THIS RUN - dualPathReadback=%s. off is the shipped path ")
		TEXT("and is byte-for-byte what it is without the instrument. on enqueues a SECOND readback in ")
		TEXT("the PRE-m35 form alongside the m35 owned-copy readback ON THE SAME FRAME and byte-compares ")
		TEXT("the two drained pictures; the comparison is sound ONLY because both passes are added ")
		TEXT("consecutively and are read-only with respect to scene colour, so they observe identical ")
		TEXT("contents. A non-zero diff has TWO causes and the output line names both - check ADJACENCY ")
		TEXT("first. Mode 2 corrupts the legacy picture on purpose so the comparator can be proven to ")
		TEXT("fire, and never touches what is written to disk. ==="),
		*AnomalyReadback::DescribeDualPathReadback());

	AnomalyViewport::SetOverlaysSuppressed(true);

	Phase = ECapturePhase::LeadIn;
	PhaseFramesLeft = PreFrames;
	if (bTexCorruptWarmDraw && IsTexCorruptWarmWanted())
	{
		Phase = ECapturePhase::TexCorruptWarm;
		PhaseFramesLeft = 2;
		bTexCorruptWarmBegun = false;
	}
	bRunBegun = true;
	if (Async.IsValid() && Async->ChangeStage.IsValid()) { Async->ChangeStage->MarkSessionBegun(); }

	SpawnMaskPairingProbe();

	if (bCensusEffective && Async.IsValid() && Async->MaskExtension.IsValid())
	{
		FAnomalyCensusParams CensusParams;
		CensusParams.FloorPct = CensusFloorPct;
		CensusParams.CeilingPct = CensusCeilingPct;
		CensusParams.MaxVerdictAgeTicks = CensusMaxVerdictAgeTicks;
		CensusParams.bExcludeTranslucent = bCensusExcludeTranslucent;
		CensusParams.bIncludeTranslucentCustomDepthWriters = bCensusIncludeTranslucentWriters;
		CensusParams.bLeakProbe = bCensusLeakProbe && !bDeliveryMode;
		CensusParams.bCoArmOnly = bCensusCoArm && !bDeliveryMode;
		CensusParams.bBenchFixedExpiry = bBenchCensusFixedExpiry;
		CensusParams.BenchBatchCap = BenchCensusBatchCap;
		CensusParams.BenchDropEveryNth = BenchCensusDropEveryNth;
		CensusParams.BenchMaskDumpFrames = bDeliveryMode ? 0 : BenchCensusMaskDumpFrames;
		BenchCensusMaskDumpsWritten = 0;
		if (CensusParams.BenchMaskDumpFrames > 0)
		{
			Async->Census.OnMaskDump.BindUObject(this, &UAnomalyCaptureSubsystem::EnqueueCensusMaskDump);
		}
		else
		{
			Async->Census.OnMaskDump.Unbind();
		}
		Async->Census.Begin(GetWorld(), &Async->TagLedger, CensusParams);

		{
		TArray<FString> HostPpReaderNames;
		const int32 HostPpReaders = ScanHostPostProcessCustomDepthReaders(GetWorld(), &HostPpReaderNames);
		Async->Census.NoteHostPpReaders(HostPpReaders, MoveTemp(HostPpReaderNames));
	}

		if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
		{
			TWeakObjectPtr<UAnomalyCaptureSubsystem> WeakSelf(this);
			Auto->SetCensusProvider(
				[WeakSelf](const AActor* Actor) -> FAnomalyCensusOpinion
				{
					if (UAnomalyCaptureSubsystem* Self = WeakSelf.Get())
					{
						if (Self->Async.IsValid())
						{
							return Self->Async->Census.QueryActor(Actor);
						}
					}
					return FAnomalyCensusOpinion();
				},
				[WeakSelf]() -> bool
				{
					if (UAnomalyCaptureSubsystem* Self = WeakSelf.Get())
					{
						if (Self->Async.IsValid())
						{
							return Self->Async->Census.HasCompletedACycle();
						}
					}
					return true;
				},
				[WeakSelf](int32 Consulted, int32 Fallback, int32 Unseen)
				{
					if (UAnomalyCaptureSubsystem* Self = WeakSelf.Get())
					{
						if (Self->Async.IsValid())
						{
							Self->Async->Census.NoteFire(Consulted, Fallback, Unseen);
						}
					}
				},
				CensusMaxVerdictAgeTicks);
		}
	}

	AnomalyDefaults::LatchLodAllowSkeletalForRun();
	ApplySessionGlobals();

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("=== Capture run STARTED: %s | mode=%s | delivery=%s | clock=%s | seed=%d fmt=%s capture=%s fps=%d(fixed-step%s) | K=%d(settle frames captured and flagged) L=%d pre=%d positive=%d post=%d bursts=%s frameCap=%s | blinkHalf=%s lodHalf=%s lodMaxDist=%s lodMinCov=%s lodHighestOnly=%s lodSkeletal=%s clipRadius=%s | excludePatterns=%s | labelsInDelivery=%s | writerCap=%lldMiB(min %d jobs in flight; blocks, never drops) ==="),
		*RunDir,
		bTargetedMode ? *FString::Printf(TEXT("targeted[%s on %s]"), *TargetAnomalyId.ToString(), *TargetActorName) : TEXT("auto-pool"),
		bDeliveryMode ? TEXT("on") : TEXT("off"),
		ContentClock == EContentClock::Game ? TEXT("game") : TEXT("wall"),
		Seed, *M.Format, DescribeGrabPoint(), VideoFps,
		bPaceCapture ? TEXT(", paced") : TEXT(", unpaced"),
		SettleFrames, ViewLagFrames, PreFrames, PositiveFrames, PostFrames,
		BurstCount > 0 ? *FString::FromInt(BurstCount) : TEXT("until-stop"),
		FrameCap > 0 ? *FString::FromInt(FrameCap) : TEXT("none"),
		*AnomalyDefaults::DescribeBlinkingHalfPeriod(),
		*AnomalyDefaults::DescribeLodPoppingHalfPeriod(),
		*AnomalyDefaults::DescribeLodPoppingMaxDistance(),
		*AnomalyDefaults::DescribeLodPoppingMinCoverage(),
		*AnomalyDefaults::DescribeLodPoppingRequireHighestLod(),
		*AnomalyDefaults::DescribeLodAllowSkeletal(),
		*AnomalyDefaults::DescribeCameraClippingTriggerRadius(),
		*AnomalyDefaults::DescribeExcludedTargetPatterns(),
		*DescribeLabelsInDelivery(),
		(long long)(GWriterPendingByteCap / (1024ll * 1024ll)), GWriterPendingCountFloor);

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m58): TERRAIN RULES %s. EFFECTIVE READ-BACK, not the values requested. Terrain is decided ONCE per ")
		TEXT("blinking event, at its anchor freeze, while the target is alive: an actor is terrain if the actor or ANY of ")
		TEXT("its primitive components matches a rule, and the rule text in TERRAIN-SUBTYPE and selection_provenance.json ")
		TEXT("says which. Selection and eligibility are unchanged by these rules."),
		*AnomalyTerrain::DescribeRules());

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(096-07): HLOD RULE %s. An HLOD proxy is an engine-made stand-in for a cell of distant objects: it is ")
		TEXT("never a candidate or a target, for every anomaly. Matched by class path, so the plugin needs no HLOD module or ")
		TEXT("header; a class that does not resolve on this engine simply matches nothing and says so here."),
		*AnomalyViewport::DescribeHlodRule());

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m52): DEFERRED-ONSET TIMEOUT = %d captured pre-roll frame(s); stuck_low_mip RESTORE TIMEOUT = ")
		TEXT("%s frame(s). The first governs how long a burst waits for a deferred-onset anomaly to become measurably ")
		TEXT("anomalous before it is abandoned as manifested=false; the second governs how long a reverted texture's ")
		TEXT("stream-in is re-asserted before the shortfall is COUNTED AND NAMED. Both are EFFECTIVE READ-BACKS, not ")
		TEXT("the values requested."),
		DeferredOnsetTimeoutFrames, *AnomalyDefaults::DescribeStuckMipRestoreTimeout());

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m57): LOD TRIGGER %s coverage_min=%.2f%%. EFFECTIVE READ-BACK. lod_popping fires spatially ")
		TEXT("(distance_threshold or view_entry); its arm timeout replaces the deferred-onset timeout above for its own fires, a ")
		TEXT("visibly wrong target holds the positive window open up to the hold cap, and periodic is bench-only. Render record: %s."),
		*AnomalyDefaults::DescribeLodTriggerSettings(), AnomalyDefaults::GetLodPoppingMinCoveragePct(),
		(bAsyncCapture && bSveCapture) ? TEXT("available (SVE path)") : TEXT("UNAVAILABLE (backbuffer or sync path) - spatial lod_popping fires are refused render_record_unavailable"));
	AnomalyLodTrigger::SetCaptureRenderRecord(GetWorld(), (bAsyncCapture && bSveCapture)
		? AnomalyLodTrigger::ECaptureRenderRecord::Available : AnomalyLodTrigger::ECaptureRenderRecord::Unavailable);
	{
		static const FName GLodPoppingId(TEXT("lod_popping"));
		const UAnomalyAutoInjectorSubsystem* StartAuto = ResolveAuto();
		const bool bLodInRun = (!bTargetedMode && StartAuto && StartAuto->IsAnomalyEnabled(GLodPoppingId))
			|| (bTargetedMode && TargetAnomalyId == GLodPoppingId);
		const bool bWantNaturalLod = bLodInRun && bAsyncCapture && bSveCapture
			&& AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::NaturalMode) != 0;
		if (bWantNaturalLod)
		{
			SavedNaturalLodPollRadius = AnomalyViewport::GetPollRadius();
			const float DesiredReach = (float)AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::CensusReachCm);
			if (DesiredReach > SavedNaturalLodPollRadius)
			{
				AnomalyViewport::SetPollRadius(DesiredReach);
				bNaturalLodPollOverridden = true;
			}
		}
		AnomalyLodTrigger::BeginNaturalCaptureSession(GetWorld(), bWantNaturalLod, bTargetMaskEffective);
	}

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m52): VETO ARM WINDOW = %s. EFFECTIVE READ-BACK, not the value requested. A ")
		TEXT("deferred-onset anomaly's labelled window opens only once its hold is measurably down, so with ")
		TEXT("the gate OFF the m26 veto's entire %d-arm budget lands in the PRE-ROLL and the veto judges an ")
		TEXT("event on frames that are not the event's frames. The gate is scoped by HasDeferredOnset() and ")
		TEXT("stuck_low_mip is the only anomaly that overrides it, so every other anomaly is byte-unchanged. ")
		TEXT("It does NOT claim any past MEASURED_ZERO was wrong; that mechanism is NOT ESTABLISHED ")
		TEXT("(080-05 section 5)."),
		bBenchVetoArmUngated
			? TEXT("UNGATED (IAI.Bench.VetoArmUngated 1 - BENCH LEVER, pre-fix behaviour)")
			: TEXT("gated on the LABELLED window (compiled default)"),
		FAnomalyMaskMeasure::MaxArmsPerEvent);

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(bench): m40 SYNTH TICK ORDER = %s (compiled default off). When ON, the injector's anomaly ")
		TEXT("dispatch is relocated to OnWorldPreActorTick to synthesise the SYMPTOM of a reversed subsystem tick ")
		TEXT("order. It is a bench device: console-only, no ini key, never in a client payload. A session captured ")
		TEXT("with it ON has labels that deliberately disagree with its pixels."),
		UAnomalyInjectorSubsystem::IsSynthTickOrderEnabled(GetWorld()) ? TEXT("ON") : TEXT("off"));
#endif
}

bool UAnomalyCaptureSubsystem::HasGameWindow(UWorld* World) const
{
	UGameViewportClient* GV = World ? World->GetGameViewport() : nullptr;
	return GV && GV->Viewport;
}

bool UAnomalyCaptureSubsystem::IsGameWindowFocused(UWorld* World) const
{
	UGameViewportClient* GV = World ? World->GetGameViewport() : nullptr;
	if (GV && GV->Viewport)
	{
		return GV->Viewport->IsForegroundWindow();
	}
	return true;
}

void UAnomalyCaptureSubsystem::StopRun()
{
#if ANOMALY_CAPTURE
	if (!bRunning)
	{
		return;
	}
	FinishRun(true);
#endif
}

void UAnomalyCaptureSubsystem::GetStatus(bool& bOutRunning, int32& OutFrames, FString& OutRunDir, int32& OutSeed) const
{
	bOutRunning = bRunning;
	OutFrames = FramesWritten;
	OutRunDir = LastRunDir;
	OutSeed = Seed;
}

void UAnomalyCaptureSubsystem::LogStatus() const
{
#if ANOMALY_CAPTURE
	if (!bRunning)
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture: idle. Config K=%d(settle frames captured and flagged) L=%d pre=%d positive=%d post=%d bursts=%s capture=%s fps=%d pace=%s delivery=%s clock=%s focusgate=%s. Start: IAI.Capture.Start [dir] [png|jpeg] [seed]."),
			SettleFrames, ViewLagFrames, PreFrames, PositiveFrames, PostFrames,
			BurstCount > 0 ? *FString::FromInt(BurstCount) : TEXT("until-stop"),
			DescribeGrabPoint(),
			VideoFps, bPaceCapture ? TEXT("on") : TEXT("off"),
			bDeliveryMode ? TEXT("on") : TEXT("off"),
			ContentClock == EContentClock::Game ? TEXT("game") : TEXT("wall"),
			bFocusGate ? TEXT("on") : TEXT("off"));
		return;
	}
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture: RUNNING %s | seed=%d | burst %d%s | frames=%d (positive=%d) | zero-match bursts=%d"),
		*RunDir, Seed, BurstsDone + 1,
		BurstCount > 0 ? *FString::Printf(TEXT("/%d"), BurstCount) : TEXT(""),
		FramesWritten, PositiveFramesWritten, ZeroMatchBursts);
#else
	UE_LOG(LogAnomalyCapture, Log, TEXT("Capture: compiled out (ANOMALY_CAPTURE=0)."));
#endif
}

#if ANOMALY_CAPTURE

namespace
{
	bool ComputeGameViewportCapture(UWorld* World, SWindow*& OutWindow, FIntRect& OutRect)
	{
		OutWindow = nullptr;
		OutRect = FIntRect(0, 0, 0, 0);

		UGameViewportClient* GVC = World ? World->GetGameViewport() : nullptr;
		if (!GVC || !FSlateApplication::IsInitialized())
		{
			return false;
		}

		TSharedPtr<SViewport> ViewportWidget = GVC->GetGameViewportWidget();
		if (!ViewportWidget.IsValid())
		{
			return false;
		}

		TSharedPtr<SWindow> Window = FSlateApplication::Get().FindWidgetWindow(ViewportWidget.ToSharedRef());
		if (!Window.IsValid())
		{
			return false;
		}
		OutWindow = Window.Get();

		const FGeometry InnerWindowGeometry = Window->GetWindowGeometryInWindow();
		FArrangedChildren JustWindow(EVisibility::Visible);
		JustWindow.AddWidget(FArrangedWidget(Window.ToSharedRef(), InnerWindowGeometry));

		FWidgetPath WidgetPath(Window.ToSharedRef(), JustWindow);
		if (!WidgetPath.ExtendPathTo(FWidgetMatcher(ViewportWidget.ToSharedRef()), EVisibility::Visible))
		{
			return false;
		}

		const FArrangedWidget ArrangedWidget =
			WidgetPath.FindArrangedWidget(ViewportWidget.ToSharedRef()).Get(FArrangedWidget::GetNullWidget());
		const FVector2D Position = ArrangedWidget.Geometry.GetAbsolutePosition();
		const FVector2D Size = ArrangedWidget.Geometry.GetAbsoluteSize();

		OutRect = FIntRect(
			FMath::RoundToInt(Position.X),
			FMath::RoundToInt(Position.Y),
			FMath::RoundToInt(Position.X + Size.X),
			FMath::RoundToInt(Position.Y + Size.Y));

		return OutRect.Width() > 0 && OutRect.Height() > 0;
	}
}


UAnomalyAutoInjectorSubsystem* UAnomalyCaptureSubsystem::ResolveAuto() const
{
	UWorld* World = GetWorld();
	return World ? World->GetSubsystem<UAnomalyAutoInjectorSubsystem>() : nullptr;
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeGrabPoint() const
{
	if (bSveCapture)
	{
		return TEXT("sve/scene-colour");
	}
	return bAsyncCapture ? TEXT("async/backbuffer") : TEXT("sync");
}

const TCHAR* UAnomalyCaptureSubsystem::DescribeOutputHeightSource() const
{
	switch (OutputHeightSource)
	{
	case EOutputHeightSource::PerRun:
		return TEXT("PER-RUN ARGUMENT (dashboard outputHeight / console Start oh=)");
	case EOutputHeightSource::Override:
		return TEXT("IAI.Capture.OutputHeight (between-runs override)");
	case EOutputHeightSource::Ini:
		return TEXT("DefaultGame.ini [AnomalyCapture] CaptureOutputHeightDefault");
	default:
		break;
	}
	return TEXT("COMPILED DEFAULT (0 = native); no ini key present, no override set, no per-run argument");
}

void UAnomalyCaptureSubsystem::LogFirstFrameMeasuredLine(int32 SrcW, int32 SrcH, int32 OutW, int32 OutH, bool bResampled)
{
	if (bLoggedFirstFrameMeasuredLine)
	{
		return;
	}
	bLoggedFirstFrameMeasuredLine = true;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m28): MEASURED FROM THE FIRST WRITTEN FRAME - native %dx%d -> output %dx%d, resample %s. ")
		TEXT("This is the authoritative pair; it is what labels.jsonl width/height, every bbox_px and ")
		TEXT("annotation.video.resolution are computed from."),
		SrcW, SrcH, OutW, OutH,
		bResampled ? TEXT("YES") : TEXT("no - native, path unchanged"));

	const double FramePx = (double)SrcW * (double)SrcH;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m49): OBSERVABLE MIN PIXELS = %d px, from %s. Against this frame's %dx%d render that is ")
		TEXT("%.4f per-mille of the picture. The STORED field and the knob are ABSOLUTE PIXELS; the per-mille is ")
		TEXT("printed only so the number can be compared across resolutions, and it is NOT what is stored. The ")
		TEXT("compiled default 1 means 'any drawn pixel counts' - it is the only value here that is not a guess."),
		ObservableMinPixels, DescribeObservableMinSource(), SrcW, SrcH,
		FramePx > 0.0 ? (1000.0 * (double)ObservableMinPixels / FramePx) : 0.0);
}

void UAnomalyCaptureSubsystem::NoteSyncWrittenSize(int32 W, int32 H, const FString& ImageRelPath)
{
	if (SyncFirstWrittenW <= 0 || SyncFirstWrittenH <= 0)
	{
		SyncFirstWrittenW = W;
		SyncFirstWrittenH = H;
		return;
	}
	if (SyncFirstWrittenW != W || SyncFirstWrittenH != H)
	{
		++SyncDimMismatches;
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(m28): FRAME DIMENSIONS CHANGED MID-RUN - '%s' was written at %dx%d but the FIRST written ")
			TEXT("frame of this session was %dx%d. annotation.json video.resolution reports the FIRST frame's ")
			TEXT("pair, so it does NOT describe this frame."),
			*ImageRelPath, W, H, SyncFirstWrittenW, SyncFirstWrittenH);
	}
}

void UAnomalyCaptureSubsystem::EnsureCapturer()
{
	if (!Async.IsValid())
	{
		return;
	}
	if (bSveCapture)
	{
		if (!Async->SveCapturer.IsValid())
		{
			Async->SveCapturer = MakeShared<FAnomalySveCapturer, ESPMode::ThreadSafe>();
		}
		if (!Async->SveExtension.IsValid())
		{
			Async->SveExtension = FSceneViewExtensions::NewExtension<FAnomalySceneViewExtension>(Async->SveCapturer);
		}
	}
	else if (!Async->Capturer.IsValid())
	{
		Async->Capturer = MakeShared<FAnomalyFrameCapturer, ESPMode::ThreadSafe>();
		Async->Capturer->RegisterBackbufferHook();
	}
	if (bMaskMeasure && !Async->MaskExtension.IsValid())
	{
		Async->MaskExtension = FSceneViewExtensions::NewExtension<FAnomalyMaskSceneViewExtension>();
		Async->MaskExtension->SetReduceMode(GMaskReduceMode);
	}
	if (!Async->Writer.IsValid())
	{
		Async->Writer = MakeShared<FAnomalyAsyncWriter, ESPMode::ThreadSafe>();
	}
	FModuleManager::Get().LoadModule(TEXT("ImageWrapper"));
}

void UAnomalyCaptureSubsystem::ProcessCompletedFrames()
{
	if (!Async.IsValid() || !Async->Writer.IsValid())
	{
		return;
	}
	if (Async->ChangeStage.IsValid()) { Async->ChangeStage->Pulse(); }

	const bool bUseSve = bSveCapture && Async->SveCapturer.IsValid();
	if (!bUseSve && !Async->Capturer.IsValid())
	{
		return;
	}

	if (bUseSve)
	{
		Async->SveCapturer->EnqueueDrain();
	}
	else
	{
		Async->Capturer->EnqueueDrain();
	}

	const AnomalyPreview::EImageFormat Format =
		bFormatPng ? AnomalyPreview::EImageFormat::PNG : AnomalyPreview::EImageFormat::JPEG;
	const TCHAR* Ext = bFormatPng ? TEXT("png") : TEXT("jpg");

	if (bTargetMaskEffective && Async->MaskExtension.IsValid())
	{
		Async->MaskExtension->EnqueueDrain();
		ServiceTargetMask();
	}

	TArray<FAnomalyCapturedFrame> Batch = MoveTemp(Async->TargetMaskHeldFrames);
	Async->TargetMaskHeldFrames.Reset();
	{
		FAnomalyCapturedFrame Popped;
		while (bUseSve ? Async->SveCapturer->PopCompleted(Popped) : Async->Capturer->PopCompleted(Popped))
		{
			Batch.Add(MoveTemp(Popped));
		}
	}

	bool bBatchHasRenderTruth = false;
	if (bRenderTruthRun)
	{
		ResolveTrailGaps(false);
		for (const FAnomalyCapturedFrame& Frame : Batch)
		{
			const AnomalyLabel::FCaptureSnapshot* RSnap = Async->PendingSnapshots.Find(Frame.RequestId);
			if (Frame.bRenderRecord || (RSnap && (RSnap->bRenderWatchArmed || RSnap->Trailing.Contains(1))))
			{
				bBatchHasRenderTruth = true;
				break;
			}
		}
		if (!bBatchHasRenderTruth)
		{
			for (const FAnomalyCapturedFrame& Frame : Batch)
			{
				const AnomalyLabel::FCaptureSnapshot* RSnap = Async->PendingSnapshots.Find(Frame.RequestId);
				if (RSnap && RSnap->Fires.ContainsByPredicate([this](const FAutoLiveFireInfo& F) { return IsRenderTruthFire(F); }))
				{
					bBatchHasRenderTruth = true;
					break;
				}
			}
		}
	}
	if (bBatchHasRenderTruth)
	{
		Batch.StableSort([](const FAnomalyCapturedFrame& A, const FAnomalyCapturedFrame& B) { return A.RequestId < B.RequestId; });
		for (const FAnomalyCapturedFrame& Frame : Batch)
		{
			if (const AnomalyLabel::FCaptureSnapshot* RSnap = Async->PendingSnapshots.Find(Frame.RequestId))
			{
				ComputeRenderMembership(Frame, *RSnap);
			}
		}
		if (Async->DeferredMasks.Num() > 0 && bTargetMaskEffective && Async->MaskExtension.IsValid())
		{
			ServiceTargetMask();
		}
	}

	for (int32 BatchIndex = 0; BatchIndex < Batch.Num(); ++BatchIndex)
	{
		FAnomalyCapturedFrame& Frame = Batch[BatchIndex];
		if (!bRectDeltaLogged)
		{
			bRectDeltaLogged = true;
			SWindow* DeltaWindow = nullptr;
			FIntRect SlateRect;
			const bool bHaveSlateRect = ComputeGameViewportCapture(GetWorld(), DeltaWindow, SlateRect);
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture: RESOLUTION DELTA (3-rect) Ã¢â‚¬â€ grab=%s | grabbed %dx%d | slate-window %s | viewport-size %dx%d ")
				TEXT("| dW_slate=%s dH_slate=%s | dW_vp=%d dH_vp=%d. ")
				TEXT("GRABBED is the delivered image (SVE takes the VIEW rect, backbuffer takes the Slate WINDOW rect); ")
				TEXT("VIEWPORT-SIZE is GetViewportSize() and is what annotation.video.resolution and run.json viewport report, ")
				TEXT("so a non-zero dW_vp/dH_vp means the reported resolution disagrees with the delivered pixels."),
				DescribeGrabPoint(),
				Frame.Width, Frame.Height,
				bHaveSlateRect ? *FString::Printf(TEXT("%dx%d"), SlateRect.Width(), SlateRect.Height()) : TEXT("unresolved"),
				ViewportW, ViewportH,
				bHaveSlateRect ? *FString::Printf(TEXT("%d"), Frame.Width - SlateRect.Width()) : TEXT("?"),
				bHaveSlateRect ? *FString::Printf(TEXT("%d"), Frame.Height - SlateRect.Height()) : TEXT("?"),
				Frame.Width - ViewportW,
				Frame.Height - ViewportH);
		}
		AnomalyLabel::FCaptureSnapshot* Snap = Async->PendingSnapshots.Find(Frame.RequestId);
		if (!Snap)
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(async): CAP-PAIR-DROP completed frame id=%llu has no pending snapshot Ã¢â‚¬â€ frame DROPPED, ")
				TEXT("never labelled by guess (pendingSnapshots=%d). This drop used to log at Verbose, which made a ")
				TEXT("broken pairing indistinguishable from a path that never submitted."),
				Frame.RequestId, Async->PendingSnapshots.Num());
			++OrphanCompletions;
			continue;
		}

		if (bRenderTruthRun && IsRenderOrderPending(Snap->SessionIndex))
		{
			++Async->OrderHeldFrames;
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m52): ORDER HOLD si=%d - an earlier request of the same restore trail has not reported yet, ")
				TEXT("so this frame's membership is not final. It (and the frames after it in this batch) waits for the ")
				TEXT("ordered cursor instead of being labelled out of capture order."),
				Snap->SessionIndex);
			for (int32 k = BatchIndex; k < Batch.Num(); ++k)
			{
				Async->TargetMaskHeldFrames.Add(MoveTemp(Batch[k]));
			}
			break;
		}

		if (Snap->bTargetMask && !Snap->bAwaitingTargetMask)
		{
			Snap->MaskState = AnomalyLabel::EAnomalyMaskState::Unmeasured;
			Snap->TargetPixels.Reset();
			Snap->TargetPixels.Init(AnomalyLabel::GTargetPixelsUnmeasured, Snap->Fires.Num());
			Snap->TargetDrawnPixels.Reset();
			Snap->TargetDrawnPixels.Init(AnomalyLabel::GTargetPixelsUnmeasured, Snap->Fires.Num());
			Snap->DrawnBounds.Reset();
			Snap->DrawnBounds.AddDefaulted(Snap->Fires.Num());
			if (!bTargetMaskUnavailableReasonLogged)
			{
				bTargetMaskUnavailableReasonLogged = true;
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m51/F1): TARGET MASK REQUESTED BUT NOT EFFECTIVE for this run - no frame waits ")
					TEXT("for an outcome that cannot exist. Every row reads mask_state:\"unmeasured\", mask_file:null ")
					TEXT("and target_pixels:-1, which is the honest reading; run_summary target_mask_frames_unavailable ")
					TEXT("counts every captured frame. This is the m51 F1 fix: before it, the drain held each completed ")
					TEXT("RGB frame for %d ticks against a mask that was never armed, so most of the session was ")
					TEXT("dropped at finalize. Reason for ineffectiveness: %s"),
					GTargetMaskMaxHoldTicks, DescribeTargetMaskIneffectiveReason());
			}
		}
		else if (Snap->bAwaitingTargetMask)
		{
			const FTargetMaskOutcome* Outcome = TargetMaskOutcome.Find(Snap->SessionIndex);
			if (!Outcome && Snap->TargetMaskHeldTicks < GTargetMaskMaxHoldTicks)
			{
				++Snap->TargetMaskHeldTicks;
				for (int32 k = BatchIndex; k < Batch.Num(); ++k)
				{
					Async->TargetMaskHeldFrames.Add(MoveTemp(Batch[k]));
				}
				break;
			}
			if (Outcome)
			{
				Snap->MaskState = (AnomalyLabel::EAnomalyMaskState)Outcome->State;
			}
			else
			{
				Snap->MaskState = AnomalyLabel::EAnomalyMaskState::Unmeasured;
				++TargetMaskUnavailable;
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m44): TARGET MASK NEVER RESOLVED for session_index %d after %d held ticks - ")
					TEXT("the row reads mask_state:\"unmeasured\", which is the honest reading. It is NOT ")
					TEXT("\"empty\": no measurement exists for this frame."),
					Snap->SessionIndex, GTargetMaskMaxHoldTicks);
			}

			Snap->TargetPixels.Reset();
			Snap->TargetPixels.AddUninitialized(Snap->Fires.Num());
			Snap->TargetDrawnPixels.Reset();
			Snap->TargetDrawnPixels.AddUninitialized(Snap->Fires.Num());
			Snap->DrawnBounds.Reset();
			Snap->DrawnBounds.AddDefaulted(Snap->Fires.Num());
			for (int32 i = 0; i < Snap->Fires.Num(); ++i)
			{
				const int32 Tag = Snap->MaskValues.IsValidIndex(i) ? Snap->MaskValues[i] : 0;
				const int32* Found =
					(Outcome && Tag > 0) ? Outcome->Counts.Find((uint8)Tag) : nullptr;
				Snap->TargetPixels[i] = Found ? *Found : AnomalyLabel::GTargetPixelsUnmeasured;

				const int32* FoundDrawn =
					(Outcome && Tag > 0) ? Outcome->DrawnCounts.Find((uint8)Tag) : nullptr;
				Snap->TargetDrawnPixels[i] =
					FoundDrawn ? *FoundDrawn : AnomalyLabel::GTargetPixelsUnmeasured;
				if (Snap->TargetDrawnPixels[i] >= 0)
				{
					++TargetDrawnMeasuredRows;
				}

				const FIntRect* Box =
					(Outcome && Tag > 0) ? Outcome->Bounds.Find((uint8)Tag) : nullptr;
				if (Box)
				{
					Snap->DrawnBounds[i] = *Box;
				}
			}
			TargetMaskOutcome.Remove(Snap->SessionIndex);
		}

		RefreshLabelTemporalState(&Frame);
		if (bRenderTruthRun)
		{
			ApplyRenderTruthToSnapshot(*Snap);
		}

		Snap->Observable.Reset();
		Snap->Observable.AddUninitialized(Snap->Fires.Num());
		for (int32 i = 0; i < Snap->Fires.Num(); ++i)
		{
			const bool bLabelled = Snap->FireLabelled.IsValidIndex(i) && Snap->FireLabelled[i] != 0;
			const bool bHeld = !Snap->ConditionHeld.IsValidIndex(i) || Snap->ConditionHeld[i] != 0;
			if (bLabelled && !bHeld)
			{
				++FramesConditionLost;
			}

			const int32 Px = Snap->TargetPixels.IsValidIndex(i)
				? Snap->TargetPixels[i] : AnomalyLabel::GTargetPixelsUnmeasured;
			if (Px == AnomalyLabel::GTargetPixelsUnmeasured)
			{
				Snap->Observable[i] = (uint8)AnomalyLabel::EObservable::Unmeasured;
				continue;
			}

			if (bRenderTruthRun && Snap->Fires.IsValidIndex(i) && IsRenderTruthFire(Snap->Fires[i]))
			{
				const FAnomalyCaptureAsyncState::FRenderEventResult* RenderResult = nullptr;
				if (const TMap<FString, FAnomalyCaptureAsyncState::FRenderEventResult>* FrameResults =
					Async->RenderResultBySI.Find(Snap->SessionIndex))
				{
					RenderResult = FrameResults->Find(StuckMipEventKey(Snap->Fires[i].Id, Snap->Fires[i].StartFrame));
				}
				if (RenderResult && RenderResult->Membership == AnomalyStuckMipWindow::EMembership::Unknown)
				{
					Snap->Observable[i] = (uint8)AnomalyLabel::EObservable::Unmeasured;
					continue;
				}
			}

			const bool bObservable = bLabelled && bHeld && Px >= ObservableMinPixels;

			bool bKnownId = false;
			const bool bHideClass = Snap->Fires.IsValidIndex(i)
				&& ResolveAnomalyActiveSource(Snap->Fires[i].Id, bKnownId) == EAnomalyActiveSource::ActorHidden;
			const int32 DrawnPx = Snap->TargetDrawnPixels.IsValidIndex(i)
				? Snap->TargetDrawnPixels[i] : AnomalyLabel::GTargetPixelsUnmeasured;
			if (bHideClass && bLabelled && DrawnPx > 0)
			{
				++FramesDrawnUnexpected;
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m49b): DRAWN-UNEXPECTED session_index=%d id=%s target=%s target_pixels=%d ")
					TEXT("target_drawn_pixels=%d - this frame is LABELLED as a hide and the target's own depth is ")
					TEXT("STILL the scene's front-most depth there. That is a DEPTH statement and it does NOT ")
					TEXT("establish that the target is in the PICTURE: m45 hides by dropping the MAIN pass, and ")
					TEXT("the depth-pass silencing is a separate flag, so a frame can carry the target's depth ")
					TEXT("while the picture correctly does not contain it. MEASURED on this bench (session 077): ")
					TEXT("a frame reading drawn == count had in-bbox mean luminance 191.5 against a hidden band ")
					TEXT("of 191.5-192.1 and a visible band of 167-168 - the object was ABSENT from the picture. ")
					TEXT("SO THIS DOES NOT TOUCH observable: deleting a true positive is dataset loss, and m26's ")
					TEXT("admit bias governs. It is a READING, and the m45 IAI.Bench.HideOmitDepthPassSilencing ")
					TEXT("lever is what proves it can fire."),
					Snap->SessionIndex, *Snap->Fires[i].Id.ToString(), *Snap->Fires[i].Target, Px, DrawnPx);
			}

			Snap->Observable[i] = bObservable
				? (uint8)AnomalyLabel::EObservable::True
				: (uint8)AnomalyLabel::EObservable::False;
			if (Snap->Observable[i] == (uint8)AnomalyLabel::EObservable::True)
			{
				++ObservableFramesTotal;
			}
		}

		int32 OutW = Frame.Width;
		int32 OutH = Frame.Height;
		bool bNeedsResample = false;
		AnomalyLabel::DeriveOutputSize(Frame.Width, Frame.Height, EffectiveOutputHeight, OutW, OutH, bNeedsResample);
		LogFirstFrameMeasuredLine(Frame.Width, Frame.Height, OutW, OutH, bNeedsResample);

		{
			const bool bExclusionUsable = ExposureExclusionPx > 0
				&& ExposureExclusionW == Frame.Width && ExposureExclusionH == Frame.Height;
			double LumaAll = -1.0;
			double LumaExcl = -1.0;
			AnomalyLabel::ComputeSubsampledMeanLumaSplit(Frame.Format, Frame.BytesPerPixel, Frame.RawBytes,
				Frame.Width, Frame.Height, GExposureDipSampleStride,
				bExclusionUsable ? &ExposureExclusionMask : nullptr, LumaAll, LumaExcl);
			if (LumaAll >= 0.0)
			{
				ExposureLumBySessionIndex.Add(Snap->SessionIndex, FExposureSample{ LumaAll, LumaExcl });
			}

			if (const FExposureSample* ThisLuma = ExposureLumBySessionIndex.Find(Snap->SessionIndex))
			{
				double WindowSumAll = 0.0;
				double WindowSumExcl = 0.0;
				int32 WindowN = 0;
				for (int32 Back = 1; Back <= GExposureDipWindowFrames; ++Back)
				{
					if (const FExposureSample* Prev = ExposureLumBySessionIndex.Find(Snap->SessionIndex - Back))
					{
						WindowSumAll += Prev->LumaAll;
						WindowSumExcl += Prev->LumaExcl;
						++WindowN;
					}
				}
				if (WindowN == GExposureDipWindowFrames)
				{
					const double MeanAll = WindowSumAll / (double)GExposureDipWindowFrames;
					const double MeanExcl = WindowSumExcl / (double)GExposureDipWindowFrames;
					const bool bDipAll =
						MeanAll > 0.0 && ((MeanAll - ThisLuma->LumaAll) / MeanAll) > GExposureDipDropFraction;
					const bool bDipExcl =
						MeanExcl > 0.0 && ((MeanExcl - ThisLuma->LumaExcl) / MeanExcl) > GExposureDipDropFraction;

					if (bDipAll && bDipExcl)
					{
						Snap->bExposureDip = true;
						Snap->bExposureDipScopeExcluded = bExclusionUsable;
						++FramesExposureDip;
						if (ExposureDipFirstIndex < 0)
						{
							ExposureDipFirstIndex = Snap->SessionIndex;
							UE_LOG(LogAnomalyCapture, Warning,
								TEXT("Capture(m48): EXPOSURE DIP at session_index %d - whole-picture mean luminance %.3f is ")
								TEXT("%.2f%% below the rolling mean %.3f of the previous %d captured frames (threshold %.1f%%), ")
								TEXT("AND the same drop survives with every live target's silhouette excluded (%.3f vs %.3f). ")
								TEXT("This is the GAME's auto-exposure re-adapting; the plugin never overrides exposure. The ")
								TEXT("row carries exposure_dip:true and run_summary counts every such frame in ")
								TEXT("frames_exposure_dip. This line prints ONCE per run - the counter is the reading."),
								Snap->SessionIndex, ThisLuma->LumaAll,
								100.0 * (MeanAll - ThisLuma->LumaAll) / MeanAll, MeanAll,
								GExposureDipWindowFrames, 100.0 * GExposureDipDropFraction,
								ThisLuma->LumaExcl, MeanExcl);
						}
					}
					else if (bDipAll)
					{
						++FramesExposureDipSuppressed;
						UE_LOG(LogAnomalyCapture, Log,
							TEXT("Capture(m49b): EXPOSURE DIP SUPPRESSED at session_index %d - the whole picture fell ")
							TEXT("%.2f%% below its rolling mean, but with %d excluded pixel(s) of live-fire silhouette ")
							TEXT("removed the same comparison reads %.2f%%. The drop is OUR anomaly removing a bright ")
							TEXT("object, not the game's auto-exposure, which is what the key is named for. Marking it ")
							TEXT("would have told the client their exposure moved when it did not."),
							Snap->SessionIndex,
							100.0 * (MeanAll - ThisLuma->LumaAll) / MeanAll, ExposureExclusionPx,
							MeanExcl > 0.0 ? (100.0 * (MeanExcl - ThisLuma->LumaExcl) / MeanExcl) : 0.0);
					}
				}
			}
		}

		const FString ImageName = FString::Printf(TEXT("Actual_Frames/frame_%05d.%s"), Snap->SessionIndex, Ext);
		int32 NumLabels = 0;
		Snap->LodRender = MoveTemp(Frame.LodRender);
		FillAnnotationInputs(*Snap);
		{
			bool bLodChecked = false;
			const int32 LodMismatches = AnomalyLabel::MarkLodUnconfirmed(*Snap, bLodChecked);
			if (bLodChecked)
			{
				++LodRenderCheckedFrames;
			}
			if (LodMismatches > 0)
			{
				++LodRenderMismatchFrames;
				if (LodRenderMismatchFrames <= 8)
				{
					UE_LOG(LogAnomalyCapture, Warning,
						TEXT("Capture(m57): LOD RENDER MISMATCH at session_index %d - the render thread's LOD for the captured view ")
						TEXT("differs from the tick-end prediction on %d lod_popping entr(ies); they are written transition-only with ")
						TEXT("lod_unconfirmed and are not labelled (safe direction). Prediction: 0 on every leg."),
						Snap->SessionIndex, LodMismatches);
				}
			}
		}
		{
			static const FName GLodPoppingId(TEXT("lod_popping"));
			static const FString GHeldKey(TEXT("lod.held"));
			static const FString GCentreKey(TEXT("lod.bounds_centre_in_view"));
			for (int32 i = 0; i < Snap->Fires.Num(); ++i)
			{
				if (Snap->Fires[i].Id != GLodPoppingId || !Snap->Telemetry.IsValidIndex(i))
				{
					continue;
				}
				bool bHeld = false;
				bool bCentreInView = true;
				for (const TPair<FString, bool>& KV : Snap->Telemetry[i].Bools)
				{
					if (KV.Key == GHeldKey) { bHeld = KV.Value; }
					else if (KV.Key == GCentreKey) { bCentreInView = KV.Value; }
				}
				if (bHeld)
				{
					const int32 Px = Snap->TargetPixels.IsValidIndex(i)
						? Snap->TargetPixels[i] : AnomalyLabel::GTargetPixelsUnmeasured;
					AnomalyLodTrigger::NoteHeldFramePixels(GetWorld(), Snap->Fires[i].StartFrame, Px, bCentreInView);
				}
			}
			if (bTargetMaskEffective)
			{
				const int32 MinPx = AnomalyDefaults::GetLodTriggerSetting(AnomalyDefaults::ELodTriggerSetting::LabelMinPx);
				AnomalyLabel::MarkLodUnseen(*Snap, MinPx);
			}
		}
		StepHideTransitions(*Snap);
		StepFireWindowTransitions(*Snap);
		StepSettleFlags(*Snap);
		const bool bSettleFrame = AnomalyLabelSync::IsSettleRole((AnomalyLabelSync::EFrameRole)Snap->FrameRole);
		if (AnomalyLabel::FrameHasPartialLabelledEntry(*Snap))
		{
			++Async->LabelEffectPartialFrames;
		}
		const FString Record = AnomalyLabel::BuildLabelRecordForSnapshot(*Snap, OutW, OutH, ImageName, NumLabels);
		const AnomalyLabel::FLabelEntryCounts EntryCounts = AnomalyLabel::CountLabelEntries(*Snap);
		Async->LabelTransitionEntries += EntryCounts.TransitionEntries;
		Async->LabelSuppressedEntries += EntryCounts.Suppressed;
		if (EntryCounts.TransitionEntries > 0 || bSettleFrame)
		{
			++Async->LabelTransitionFrames;
		}
		if (bSettleFrame)
		{
			Async->SettleFrameSet.Add(Snap->SessionIndex);
		}
		CountEntryReasons(*Snap, Async->LabelReasonEntries, Async->UnlabelledActiveEntries);
		NoteTexCorruptM52Overlap(*Snap);
		AnomalyLabel::AccumulateTransitions(*Snap, Async->SessionTransitions);

		AccumulateFrameEvents(Snap->Fires, Snap->FireActive, Snap->FirePolicy, Snap->FireOnScreen, Snap->ConditionHeld, Snap->FirePos,
			Snap->View, Snap->NearClip, Snap->SessionIndex, Snap->TimeSeconds, &Snap->Observable, &Snap->DrawnBounds, &Snap->Telemetry,
			&Snap->FireNaniteBlocked, &Snap->FireGeometry);

		FAnomalyAsyncWriter::FJob Job;
		Job.OutputDir = RunDir;
		Job.OutFormat = Format;
		Job.RawBytes = MoveTemp(Frame.RawBytes);
		Job.ChangeReceipt = Frame.ChangeReceipt;
		Job.SrcFormat = Frame.Format;
		Job.BytesPerPixel = Frame.BytesPerPixel;
		Job.Width = Frame.Width;
		Job.Height = Frame.Height;
		Job.OutWidth = OutW;
		Job.OutHeight = OutH;
		Job.ImageRelPath = ImageName;
		Job.Record = Record;
		Job.bPositive = EntryCounts.bPresent;
		Job.bSettle = bSettleFrame;
		Job.SessionIndex = Snap->SessionIndex;
		Job.bWriteLabels = !bDeliveryMode || bLabelsInDelivery;
		if (AnomalyBenchGate::IsEnabled() && GBenchDropFrameAt.GetValueOnGameThread() >= 0
			&& Snap->SessionIndex == GBenchDropFrameAt.GetValueOnGameThread())
		{
			NoteDroppedSession(Snap->SessionIndex, TEXT("bench_drop"));
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m56-bench): DROP-FRAME-AT si=%d - the completed frame is discarded before the writer (its label ")
				TEXT("row was built). Expected: frames_dropped 1, cause bench_drop, its tick listed, frame_%05d missing, and the ")
				TEXT("index absent from every annotation.json frame list."),
				Snap->SessionIndex, Snap->SessionIndex);
			Async->PendingSnapshots.Remove(Frame.RequestId);
			continue;
		}
		Async->Writer->WaitForCapacity(Job.RawBytes.Num(), GWriterPendingByteCap, GWriterPendingCountFloor);
		if (Async->Writer->IsStalled())
		{
			NoteDroppedSession(Snap->SessionIndex, TEXT("writer_timeout"));
			Async->PendingSnapshots.Remove(Frame.RequestId);
			if (!bWriterStalled)
			{
				bWriterStalled = true;
				bWriterStallStopPending = true;
			}
			continue;
		}
		Async->Writer->Enqueue(MoveTemp(Job));

		Async->PendingSnapshots.Remove(Frame.RequestId);
	}

	if (bRenderTruthRun)
	{
		FlushObserveQueue(false);
	}

	FramesWritten = Async->Writer->GetFramesWritten() + Async->SyncFramesWritten;
	PositiveFramesWritten = Async->Writer->GetPositiveWritten() + Async->SyncPositiveFramesWritten;
}

void UAnomalyCaptureSubsystem::DrainAsyncToCompletion()
{
	if (!Async.IsValid() || !Async->Writer.IsValid())
	{
		return;
	}

	const bool bUseSve = bSveCapture && Async->SveCapturer.IsValid();
	if (!bUseSve && !Async->Capturer.IsValid())
	{
		return;
	}

	const int32 PendingAtDrainEntry = Async->PendingSnapshots.Num();
	int32 IterationsConsumed = 0;

	for (int32 Iter = 0; Iter < 8 && Async->PendingSnapshots.Num() > 0; ++Iter)
	{
		if (bUseSve)
		{
			Async->SveCapturer->EnqueueDrain();
		}
		else
		{
			Async->Capturer->EnqueueDrain();
		}
		FlushRenderingCommands();
		ProcessCompletedFrames();
		++IterationsConsumed;
	}

	if (bRenderTruthRun && Async->PendingSnapshots.Num() > 0)
	{
		ResolveTrailGaps(true);
		for (int32 Extra = 0; Extra < 16 && Async->TargetMaskHeldFrames.Num() > 0; ++Extra)
		{
			ProcessCompletedFrames();
		}
	}

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(drain): M1 pendingAtDrainEntry=%d flushIterationsConsumed=%d pendingAfter=%d ")
		TEXT("(drainTailBudget=%d, stencilBranchHeldBudget=12)."),
		PendingAtDrainEntry, IterationsConsumed, Async->PendingSnapshots.Num(),
		FMath::Max(10, ViewLagFrames + 4));

	if (bUseSve && Async->SveCapturer.IsValid())
	{
		const FAnomalyReadbackLatencyStats Stats = Async->SveCapturer->GetLatencyStats();
		FString HistText;
		TArray<int32> Keys;
		Stats.Histogram.GetKeys(Keys);
		Keys.Sort();
		for (int32 Key : Keys)
		{
			HistText += FString::Printf(TEXT("%d:%d "), Key, Stats.Histogram[Key]);
		}
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(drain): M1 readbackLatencyFrames samples=%d min=%d max=%d mean=%.3f notReadyPolls=%d hist=[%s]"),
			Stats.Samples,
			Stats.Samples > 0 ? Stats.MinFrames : -1,
			Stats.Samples > 0 ? Stats.MaxFrames : -1,
			Stats.Samples > 0 ? (double)Stats.SumFrames / (double)Stats.Samples : -1.0,
			Stats.NotReadyPolls,
			*HistText);
	}

	if (Async->PendingSnapshots.Num() > 0)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("Capture(async): %d frame(s) did not resolve by run end (dropped). Each is ")
			TEXT("counted in run_summary.frames_dropped with cause unresolved_at_end, and its tick is listed in ")
			TEXT("frames_dropped_ticks; its file number stays missing."),
			Async->PendingSnapshots.Num());
		for (const TPair<uint64, AnomalyLabel::FCaptureSnapshot>& KV : Async->PendingSnapshots)
		{
			NoteDroppedSession(KV.Value.SessionIndex, TEXT("unresolved_at_end"));
		}
		Async->PendingSnapshots.Empty();
	}

	bWriterFlushComplete = Async->Writer->FlushPending(AnomalyWriterProgress::StallWindowSeconds);
	bWriterStalled = bWriterStalled || Async->Writer->IsStalled();
	if (!bWriterFlushComplete)
	{
		TArray<int32> Unfinished;
		Async->Writer->GetInFlightSessions(Unfinished);
		for (int32 Si : Unfinished)
		{
			NoteDroppedSession(Si, TEXT("writer_timeout"));
		}
	}
	{
		TArray<int32> Failed;
		Async->Writer->TakeFailedSessions(Failed);
		for (int32 Si : Failed)
		{
			NoteDroppedSession(Si, TEXT("write_failed"));
		}
	}
	FramesWritten = Async->Writer->GetFramesWritten() + Async->SyncFramesWritten;
	PositiveFramesWritten = Async->Writer->GetPositiveWritten() + Async->SyncPositiveFramesWritten;
	if (Async->Writer->GetDropped() > 0)
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("Capture(async): %d frame(s) failed to encode/write."),
			Async->Writer->GetDropped());
	}
}

FAnomalyViewInfo UAnomalyCaptureSubsystem::ProjectionView() const
{
	const int32 Idx = ViewRing.Num() - 1 - ViewLagFrames;
	if (ViewRing.IsValidIndex(Idx))
	{
		return ViewRing[Idx];
	}
	return ViewRing.Num() > 0 ? ViewRing.Last() : FAnomalyViewInfo{};
}

void UAnomalyCaptureSubsystem::SampleViewThisTick()
{
	FAnomalyViewInfo V;
	AnomalyViewport::GetActiveViewInfo(GetWorld(), V);
	ViewRing.Add(V);

	const int32 MaxDepth = ViewLagFrames + 2;
	while (ViewRing.Num() > MaxDepth)
	{
		ViewRing.RemoveAt(0);
	}
}

bool UAnomalyCaptureSubsystem::BurstAwaitsDeferredOnset(int32& OutDeferredFires) const
{
	OutDeferredFires = 0;

	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	if (!Auto)
	{
		return false;
	}
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	if (!Injector)
	{
		return false;
	}

	bool bAnyHeld = false;
	for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
	{
		if (!Injector->DoesAnomalyHaveDeferredOnset(F.Id))
		{
			continue;
		}
		++OutDeferredFires;
		if (IsFireLabelledThisFrame(F))
		{
			bAnyHeld = true;
		}
	}
	return OutDeferredFires > 0 && !bAnyHeld;
}

int32 UAnomalyCaptureSubsystem::ResolveBurstDeferredOnsetTimeout() const
{
	int32 Frames = -1;
	if (const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
	{
		UWorld* World = GetWorld();
		const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
		for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
		{
			if (Injector && Injector->DoesAnomalyHaveDeferredOnset(F.Id))
			{
				const int32 Own = Injector->GetAnomalyDeferredOnsetTimeoutFrames(F.Id);
				Frames = FMath::Max(Frames, Own > 0 ? Own : DeferredOnsetTimeoutFrames);
			}
		}
	}
	return Frames > 0 ? Frames : DeferredOnsetTimeoutFrames;
}

bool UAnomalyCaptureSubsystem::BurstHoldsEventOpen() const
{
	static constexpr int32 ExtensionSafetyFrames = 3000;
	if (PositivesExtensionFramesThisBurst >= ExtensionSafetyFrames)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(m57): the positive window has been extended %d frame(s), the capture's safety bound; it closes now ")
			TEXT("whatever the anomaly says. The anomaly's own hold cap should have closed it first."), PositivesExtensionFramesThisBurst);
		return false;
	}
	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	if (!Auto || !Injector)
	{
		return false;
	}
	for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
	{
		if (Injector->IsAnomalyHoldingEventOpen(F.Id))
		{
			return true;
		}
	}
	return false;
}

bool UAnomalyCaptureSubsystem::BurstDeferredOnsetBegun() const
{
	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	if (!Auto || !Injector)
	{
		return false;
	}
	for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
	{
		if (Injector->DoesAnomalyHaveDeferredOnset(F.Id) && Injector->IsAnomalyDeferredOnsetBegun(F.Id))
		{
			return true;
		}
	}
	return false;
}

void UAnomalyCaptureSubsystem::NoteDeferredOnsetTimeout()
{
	FString Names;
	bool bStuckMip = false;
	if (const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
	{
		UWorld* World = GetWorld();
		const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
		for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
		{
			if (Injector && Injector->DoesAnomalyHaveDeferredOnset(F.Id))
			{
				Names += FString::Printf(TEXT("%s on '%s' "), *F.Id.ToString(), *F.Target);
				DeferredOnsetTimeoutsById.FindOrAdd(F.Id) += 1;
				bStuckMip = bStuckMip || F.Id == FName(TEXT("stuck_low_mip"));
			}
		}
	}
	if (bStuckMip || Names.IsEmpty())
	{
		++DeferredOnsetTimeouts;
	}

	if (!bStuckMip && !Names.IsEmpty())
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m57): ARM TIMEOUT after %d pre-roll frame(s) - %snever became visibly wrong (the camera did not approach or ")
			TEXT("turn toward the held target), so the burst is reverted with nothing shown. A lod_popping fire with no labelled ")
			TEXT("frame writes NO event; its id is listed in run_summary.lod_untriggered_event_ids."),
			DeferredOnsetWaitFrames, *Names);
		return;
	}
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("Capture(m52): HOLD TIMEOUT after %d pre-roll frame(s) - %sdid not reach its anomalous condition, so the ")
		TEXT("burst is reverted WITHOUT opening a positive window. The event is written with manifested=false and zero ")
		TEXT("injected frames, exactly as an anomaly that never showed must be. The reason is hold_timeout and it is ")
		TEXT("counted in run_summary.stuck_mip_hold_timeouts; it is NOT written into annotation.json, because that ")
		TEXT("file's field set does not move (P6). NO CAUSE IS CLAIMED for the failure to engage."),
		DeferredOnsetWaitFrames, Names.IsEmpty() ? TEXT("the deferred-onset fire ") : *Names);
}

static void BenchLogStuckMipTextureUsers(UWorld* World, const FString& EventKey, const FAutoLiveFireInfo& Fire,
	const TArray<FAnomalyRenderTruthTexture>& Textures)
{
	TSet<const UTexture2D*> Wanted;
	for (const FAnomalyRenderTruthTexture& T : Textures)
	{
		if (const UTexture2D* Tex = T.Texture.Get())
		{
			Wanted.Add(Tex);
		}
	}
	TMap<const UTexture2D*, TArray<const UActorComponent*>> Users;
	int32 Scanned = 0;
	TArray<UTexture*> Used;
	TArray<UMaterialInterface*> Mats;
	auto Consider = [&](const UActorComponent* C)
	{
		for (UMaterialInterface* M : Mats)
		{
			if (!M)
			{
				continue;
			}
			Used.Reset();
			M->GetUsedTextures(Used, EMaterialQualityLevel::Num, true, ERHIFeatureLevel::Num, true);
			for (UTexture* T : Used)
			{
				const UTexture2D* T2 = Cast<UTexture2D>(T);
				if (T2 && Wanted.Contains(T2))
				{
					Users.FindOrAdd(T2).AddUnique(C);
				}
			}
		}
	};
	TSet<const ULevel*> LoadedLevels;
	if (World)
	{
		for (ULevel* L : World->GetLevels())
		{
			if (L)
			{
				LoadedLevels.Add(L);
			}
		}
		for (ULevelStreaming* S : World->GetStreamingLevels())
		{
			if (S && S->GetLoadedLevel())
			{
				LoadedLevels.Add(S->GetLoadedLevel());
			}
		}
	}
	for (TObjectIterator<UActorComponent> It; It; ++It)
	{
		UActorComponent* AC = *It;
		if (!AC || AC->IsTemplate() || !IsValid(AC))
		{
			continue;
		}
		const ULevel* Level = AC->GetComponentLevel();
		if (!Level || !LoadedLevels.Contains(Level))
		{
			continue;
		}
		if (UPrimitiveComponent* P = Cast<UPrimitiveComponent>(AC))
		{
			++Scanned;
			Mats.Reset();
			P->GetUsedMaterials(Mats, false);
			Consider(P);
		}
		else if (UDecalComponent* D = Cast<UDecalComponent>(AC))
		{
			++Scanned;
			Mats.Reset();
			Mats.Add(D->GetDecalMaterial());
			Consider(D);
		}
	}
	const AActor* TargetActor = Fire.TargetActor.Get();
	for (const FAnomalyRenderTruthTexture& T : Textures)
	{
		const UTexture2D* Tex = T.Texture.Get();
		const TArray<const UActorComponent*>* List = Tex ? Users.Find(Tex) : nullptr;
		int32 TargetUsers = 0;
		int32 InactiveUsers = 0;
		int32 UnregisteredUsers = 0;
		FString Names;
		if (List)
		{
			for (const UActorComponent* C : *List)
			{
				if (C && C->GetOwner() == TargetActor)
				{
					++TargetUsers;
				}
				const ULevel* UL = C ? C->GetComponentLevel() : nullptr;
				if (C && !C->IsRegistered())
				{
					++UnregisteredUsers;
				}
				if (UL && !UL->bIsVisible)
				{
					++InactiveUsers;
				}
				if (Names.Len() < 600)
				{
					Names += FString::Printf(TEXT("%s.%s(%s%s%s) "), C ? *GetNameSafe(C->GetOwner()) : TEXT("null"),
						*GetNameSafe(C), C ? *C->GetClass()->GetName() : TEXT("null"),
						(UL && !UL->bIsVisible) ? TEXT(",inactive_level") : TEXT(""),
						(C && !C->IsRegistered()) ? TEXT(",unregistered") : TEXT(""));
				}
			}
		}
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m52-bench): TEXUSERS event=%s target=%s texture=%s users=%d target_users=%d scanned=%d ")
			TEXT("scope=all_loaded_levels levels=%d inactive_users=%d unregistered_users=%d list=[ %s]"),
			*EventKey, *Fire.Target, *T.Name, List ? List->Num() : 0, TargetUsers, Scanned, LoadedLevels.Num(),
			InactiveUsers, UnregisteredUsers, *Names);
	}
}

void UAnomalyCaptureSubsystem::BeginFire()
{
	bDeferredOnsetWindowStarted = false;
	DeferredOnsetWaitFrames = 0;
	DeferredOnsetClockFrames = 0;
	bDeferredOnsetClockRestarted = false;
	bPositivesExtending = false;
	PositivesExtensionFramesThisBurst = 0;
	DetachClosedTrailsForNextFire();
	if (Async.IsValid())
	{
		Async->SettleRevertedFires.Reset();
		Async->SettleRevertedGeometry.Reset();
	}

	if (bTargetGlobalHeld)
	{
		if (BurstsDone == 0 && SettleFrames > 0)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m56): '%s' is held for the whole session, so the burst cycle starts and stops nothing. Its settle ticks ")
				TEXT("are captured as normal frames and carry no settle flag. The held anomaly's only edges are its apply before the ")
				TEXT("first captured frame and its revert after the last, so no captured frame follows a real fire or revert."),
				*TargetAnomalyId.ToString());
		}
		Phase = SettleFrames > 0 ? ECapturePhase::SettleAfterFire : ECapturePhase::Positives;
		PhaseFramesLeft = SettleFrames > 0 ? SettleFrames : PositiveFrames;
		return;
	}

	UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	const bool bFired = Auto
		? (bTargetedMode ? Auto->TryFireSpecific(TargetAnomalyId, TargetActorName, TargetAnomalyArgs) : Auto->TryFireOnce())
		: false;
	if (!bFired)
	{
		if (AnomalyLodTrigger::IsNaturalModeActive(GetWorld()) && (!Auto || Auto->GetLiveFireCount() == 0))
		{
			Phase = ECapturePhase::LeadIn;
			PhaseFramesLeft = 1;
			return;
		}
		++ZeroMatchBursts;
		UE_LOG(LogAnomalyCapture, Log, TEXT("Capture: burst %d fired nothing (zero-match / empty) Ã¢â‚¬â€ negatives only."),
			BurstsDone + 1);
	}
	else if (Auto && AnomalyBenchGate::IsEnabled())
	{
		UWorld* BenchWorld = GetWorld();
		const UAnomalyInjectorSubsystem* BenchInjector = BenchWorld ? BenchWorld->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
		for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
		{
			TArray<FAnomalyRenderTruthTexture> Textures;
			if (F.StartFrame == GFrameCounter && BenchInjector && BenchInjector->DoesAnomalyUseRenderTruth(F.Id)
				&& BenchInjector->GetAnomalyRenderTruthTextures(F.Id, Textures))
			{
				BenchLogStuckMipTextureUsers(BenchWorld, StuckMipEventKey(F.Id, F.StartFrame), F, Textures);
			}
		}
	}
	Phase = SettleFrames > 0 ? ECapturePhase::SettleAfterFire : ECapturePhase::Positives;
	PhaseFramesLeft = SettleFrames > 0 ? SettleFrames : PositiveFrames;
}

void UAnomalyCaptureSubsystem::BeginRevert()
{
	const bool bTrail = bRenderTruthRun && OpenStuckMipTrails();
	if (!bTrail && Async.IsValid() && Async->ChangeStage.IsValid()) { Async->ChangeStage->EndEvents(TEXT("event_end")); }
	if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
	{
		if (Async.IsValid())
		{
			Async->SettleRevertedFires = Auto->GetLiveFires();
			Async->SettleRevertedGeometry.Reset();
			Async->SettleRevertedGeometry.Reserve(Async->SettleRevertedFires.Num());
			for (const FAutoLiveFireInfo& F : Async->SettleRevertedFires)
			{
				Async->SettleRevertedGeometry.Add(AnomalyLabel::FreezeFireGeometry(F));
			}
		}
		Auto->RevertAllLiveFires();
	}
	if (bTrail)
	{
		Phase = ECapturePhase::RestoreTrail;
		PhaseFramesLeft = 0;
		return;
	}
	Phase = SettleFrames > 0 ? ECapturePhase::SettleAfterRevert : ECapturePhase::PostGap;
	PhaseFramesLeft = SettleFrames > 0 ? SettleFrames : PostFrames;
}

void UAnomalyCaptureSubsystem::CaptureCurrentFrame(uint8 FrameRole)
{
	const bool bSettleRole = AnomalyLabelSync::IsSettleRole((AnomalyLabelSync::EFrameRole)FrameRole);
	if (AnomalyBenchGate::IsEnabled() && GBenchSkipArmAt.GetValueOnGameThread() >= 0
		&& CurrentTickIndex() == GBenchSkipArmAt.GetValueOnGameThread())
	{
		NoteUnarmedTick(TEXT("not_armed"));
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(m56-bench): SKIP-ARM-AT tick_index=%d - this tick passes without arming a frame. Expected: frames_dropped 1, ")
			TEXT("cause not_armed, the tick listed, no file missing, and a tick_index step of 2 between two consecutive rows."),
			CurrentTickIndex());
		return;
	}
	UWorld* World = GetWorld();
	const AnomalyPreview::EImageFormat Format =
		bFormatPng ? AnomalyPreview::EImageFormat::PNG : AnomalyPreview::EImageFormat::JPEG;

	const FAnomalyViewInfo ProjView = ProjectionView();

	LogTexCorruptCostLine();

	const bool bUseSve = bSveCapture && Async.IsValid() && Async->SveCapturer.IsValid();

	if (bAsyncCapture && Async.IsValid() && (Async->Capturer.IsValid() || bUseSve))
	{
		SWindow* TargetWindow = nullptr;
		FIntRect CaptureRect;
		if (bUseSve || ComputeGameViewportCapture(World, TargetWindow, CaptureRect))
		{
			const uint64 RequestId = ++CaptureRequestSerial;
			AnomalyLabel::FCaptureSnapshot Snap;
			Snap.FrameCounter = GFrameCounter;
			Snap.SessionIndex = SessionFrameIndex;
			Snap.FrameRole = FrameRole;
			Snap.TimeSeconds = World ? World->GetTimeSeconds() : 0.0;
			Snap.NearClip = GNearClippingPlane;
			Snap.View = ProjView;
			if (FirstFrameTimeSeconds < 0.0)
			{
				FirstFrameTimeSeconds = Snap.TimeSeconds;
			}
			LastFrameTimeSeconds = Snap.TimeSeconds;
			Snap.WallSeconds = FPlatformTime::Seconds();
			StampArmWallClock(Snap.WallSeconds);
			Snap.TickIndex = CurrentTickIndex();
			Snap.WallRun = Snap.WallSeconds - FirstArmWallSeconds;
			ArmedTickBySession.Add(Snap.SessionIndex, Snap.TickIndex);
			++FramesArmed;
			Snap.ShadersPending = GetShaderJobsPending();
			Snap.AnomalyMaterialsIncomplete = CountIncompleteAnomalyMaterials();
			if (Snap.AnomalyMaterialsIncomplete > 0)
			{
				++FramesShadersPending;
			}
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m47): SHADERS pending=%d incomplete=%d si=%d gfc=%llu"),
				Snap.ShadersPending, Snap.AnomalyMaterialsIncomplete, Snap.SessionIndex,
				(unsigned long long)GFrameCounter);
			Snap.bTargetMask = bTargetMask;
			Snap.bAwaitingTargetMask = bTargetMaskEffective;
			if (bTargetMaskEffective)
			{
				Snap.MaskFileRel = FString::Printf(TEXT("target_mask/frame_%05d.png"), Snap.SessionIndex);
				TargetMaskArmedTick = GFrameCounter;
				TargetMaskArmedSessionIndex = Snap.SessionIndex;
				StepMaskPairingProbe(Snap.SessionIndex);
			}
			StepBenchObservabilityLevers(Snap.SessionIndex);
			FAnomalyChangeIssuePtr ChangeIssue;
			if (Async->ChangeStage.IsValid())
			{
				if ((Async->ChangeStage->GetGate() == 7 || Async->ChangeStage->GetGate() == 15) && Snap.SessionIndex == 9) { Async->ChangeStage->ResetEpoch(); }
				UGameViewportClient* GV = World ? World->GetGameViewport() : nullptr;
				FAnomalyViewInfo ReceiptCamera = ProjView;
				ChangeIssue = Async->ChangeStage->Issue(RequestId, Snap.SessionIndex, ReceiptCamera,
					GV ? GV->Viewport : nullptr, World ? World->Scene : nullptr,
					World ? World->PersistentLevel : nullptr,
					FString::Printf(TEXT("Actual_Frames/frame_%05d.%s"), Snap.SessionIndex, bFormatPng ? TEXT("png") : TEXT("jpg")),
					bUseSve && bFormatPng && EffectiveOutputHeight == 0 && bTargetMaskEffective);
				TArray<uint64> CancelledColour, CancelledMask;
				if (Async->SveCapturer.IsValid()) { Async->SveCapturer->CancelPendingOtherGeneration(ChangeIssue, CancelledColour); }
				if (Async->MaskExtension.IsValid()) { Async->MaskExtension->CancelPendingOtherGeneration(ChangeIssue, CancelledMask); }
				for (uint64 Id : CancelledColour)
				{
					if (const AnomalyLabel::FCaptureSnapshot* Cancelled = Async->PendingSnapshots.Find(Id))
					{
						NoteDroppedSession(Cancelled->SessionIndex, TEXT("cancelled_epoch"));
					}
					Async->PendingSnapshots.Remove(Id);
				}
				for (uint64 Id : CancelledMask)
				{
					if (const int32* OldIndex = TargetMaskPendingSessionIndex.Find(Id))
					{
						++TargetMaskUnavailable;
						TargetMaskOutcome.Add(*OldIndex, FTargetMaskOutcome{ (uint8)AnomalyLabel::EAnomalyMaskState::Unmeasured, {} });
					}
					TargetMaskPendingSessionIndex.Remove(Id);
					TargetMaskPendingTags.Remove(Id);
					TargetMaskPendingTagEvent.Remove(Id);
				}
				Async->ChangeStage->Diagnostic(TEXT("pending_colour_cancelled"), CancelledColour.Num());
				Async->ChangeStage->Diagnostic(TEXT("pending_mask_cancelled"), CancelledMask.Num());
				if (!bTargetMaskEffective) { Async->ChangeStage->SealArm(Snap.SessionIndex); }
			}
			TArray<UTexture2D*> RenderWatchPtrs;
			if (bRenderTruthRun && bUseSve)
			{
				BuildRenderWatch(Snap, RenderWatchPtrs);
			}
			const bool bRenderWatch = Snap.bRenderWatchArmed;
			Async->PendingSnapshots.Add(RequestId, MoveTemp(Snap));
			if (bUseSve)
			{
				UGameViewportClient* ArmGV = World ? World->GetGameViewport() : nullptr;
				const FRenderTarget* ArmOwnerTarget = (ArmGV && ArmGV->Viewport)
					? static_cast<const FRenderTarget*>(ArmGV->Viewport) : nullptr;
				Async->SveCapturer->SetOwnerView(World ? World->Scene : nullptr, ArmOwnerTarget);
				if (Async->MaskExtension.IsValid())
				{
					Async->MaskExtension->SetOwnerView(World ? World->Scene : nullptr, ArmOwnerTarget);
				}
				if (Async->ChangeStage.IsValid() && Async->ChangeStage->Gate(2, SessionFrameIndex))
				{
					NoteDroppedSession(SessionFrameIndex, TEXT("bench_gate"));
					Async->PendingSnapshots.Remove(RequestId);
					Async->ChangeStage->Diagnostic(TEXT("capture_arm_dropped"));
				}
				else { Async->SveCapturer->ArmWanted(RequestId, ChangeIssue, bRenderWatch ? &RenderWatchPtrs : nullptr); }
			}
			else
			{
				Async->Capturer->ArmForCapture(RequestId, TargetWindow, CaptureRect);
			}
			ArmedLabelRequestId = RequestId;
			bHasArmedLabel = true;
			if (bSettleRole)
			{
				++SettleFramesArmed;
			}
			++SessionFrameIndex;
			CheckEarlyPacingWarning();
			return;
		}

		UE_LOG(LogAnomalyCapture, Verbose,
			TEXT("Capture(async): could not resolve the game-viewport rect this tick Ã¢â‚¬â€ falling back to sync grab."));
	}

	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();

	AnomalyLabel::FCaptureSnapshot SyncFrame;
	SyncFrame.SessionIndex = SessionFrameIndex;
	SyncFrame.FrameRole = FrameRole;
	if (Auto) { SyncFrame.Fires = Auto->GetLiveFires(); }
	if (ActiveSessionGlobals.Num() > 0)
	{
		const bool bViewDependent = HasViewDependentGlobal();
		const bool bEarlyPositive = AppendSessionGlobalFires(SyncFrame.Fires, bViewDependent);
		if (bViewDependent)
		{
			SyncFrame.bGlobalEarlyPositive = bEarlyPositive;
			AppendViewDependentGlobals(SyncFrame);
		}
		else if (bEarlyPositive)
		{
			++SessionGlobalPositiveFrames;
		}
		else
		{
			++SessionGlobalNegativeFrames;
		}
	}
	SyncFrame.FireActive.Reserve(SyncFrame.Fires.Num());
	SyncFrame.FireLabelled.Reserve(SyncFrame.Fires.Num());
	SyncFrame.ConditionHeld.Reserve(SyncFrame.Fires.Num());
	SyncFrame.FireNaniteBlocked.Reserve(SyncFrame.Fires.Num());
	{
		OpenConditionWindow();
		for (const FAutoLiveFireInfo& F : SyncFrame.Fires)
		{
			SyncFrame.FireActive.Add(ComputeFireActive(F));
			SyncFrame.FireLabelled.Add(IsFireLabelledThisFrame(F) ? 1 : 0);
			SyncFrame.ConditionHeld.Add(GetFireInstallState(F));
			const bool bNaniteBlocked = IsFireNaniteBlocked(F);
			SyncFrame.FireNaniteBlocked.Add(bNaniteBlocked ? 1 : 0);
			if (bNaniteBlocked)
			{
				NoteNaniteBlocked(F, SessionFrameIndex);
			}
		}
		if (Async.IsValid())
		{
			Async->bConditionWindowSampled = true;
		}
		CloseConditionWindow();
	}
	SyncFrame.View = ProjView;
	FAnomalyCapturedFrame UnknownView;
	RefreshLabelTemporalState(&UnknownView);
	StepHideTransitions(SyncFrame);
	AnomalyLabel::FreezeSnapshotGeometry(SyncFrame);
	StepProxyBlurTransitions(SyncFrame, true);
	StepPieEndSettle(SyncFrame, true);
	AddSettleRevertedFires(SyncFrame);
	FillAnnotationInputs(SyncFrame);
	SyncFrame.bCaptureUnpaired = true;
	AnomalyLabel::MarkCaptureUnpaired(SyncFrame);
	StepSettleFlags(SyncFrame);
	const AnomalyLabel::FLabelEntryCounts SyncCounts = AnomalyLabel::CountLabelEntries(SyncFrame);
	const bool bPositive = SyncCounts.bPresent;

	const TCHAR* Ext = bFormatPng ? TEXT("png") : TEXT("jpg");
	const FString ImageName = FString::Printf(TEXT("Actual_Frames/frame_%05d.%s"), SessionFrameIndex, Ext);

	FString ImagePath, SidecarPath;
	int32 NumLabels = 0;
	int32 NativeW = 0, NativeH = 0, WrittenW = 0, WrittenH = 0;
	bool bResampled = false;
	const double NowWall = FPlatformTime::Seconds();
	SyncFrame.TickIndex = TicksAtFirstArm < 0 ? 0 : CurrentTickIndex();
	SyncFrame.WallRun = FirstArmWallSeconds < 0.0 ? 0.0 : NowWall - FirstArmWallSeconds;
	bool bSyncLabelFailed = false;
	if (AnomalyLabel::CaptureLabeledShot(World, RunDir, Format, ProjView, ImageName, SessionFrameIndex, NowWall,
		EffectiveOutputHeight, ImagePath, SidecarPath, NumLabels, NativeW, NativeH, WrittenW, WrittenH, bResampled,
		false, !bDeliveryMode || bLabelsInDelivery, &SyncFrame, &bSyncLabelFailed))
	{
		if (bSyncLabelFailed)
		{
			++SyncLabelRowsFailed;
		}
		if (bResampled)
		{
			++SyncResamplesPerformed;
		}
		LogFirstFrameMeasuredLine(NativeW, NativeH, WrittenW, WrittenH, bResampled);
		NoteSyncWrittenSize(WrittenW, WrittenH, ImageName);

		if (Async.IsValid())
		{
			if (Async->SyncFramesWritten == 0)
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(090-10): CAPTURE-UNPAIRED si=%d path=%s - this frame was grabbed by the synchronous ")
					TEXT("ReadPixels path, which returns the picture presented BEFORE this tick while the fire state was read ")
					TEXT("during this tick, so its label is not paired with its picture. Every such frame is written with ")
					TEXT("transition_reason capture_unpaired, no labelled entry and no mask, is never listed in annotation.json, ")
					TEXT("and is counted in run_summary.capture_unpaired_frames. The sync path (IAI.Capture.Async 0, or the ")
					TEXT("IAI.Capture.SVE 0 rectangle fallback) is UNSUPPORTED FOR DELIVERY; the shipped defaults never reach it. ")
					TEXT("This line prints once per run - the counter is the reading."),
					SessionFrameIndex, bAsyncCapture ? TEXT("async_rect_fallback") : TEXT("async_off"));
			}
			Async->LabelTransitionEntries += SyncCounts.TransitionEntries;
			Async->LabelSuppressedEntries += SyncCounts.Suppressed;
			if (SyncCounts.TransitionEntries > 0 || bSettleRole)
			{
				++Async->LabelTransitionFrames;
			}
			CountEntryReasons(SyncFrame, Async->LabelReasonEntries, Async->UnlabelledActiveEntries);
			NoteTexCorruptM52Overlap(SyncFrame);
			AnomalyLabel::AccumulateTransitions(SyncFrame, Async->SessionTransitions);
			if (AnomalyLabel::FrameHasPartialLabelledEntry(SyncFrame))
			{
				++Async->LabelEffectPartialFrames;
			}
			++Async->SyncFramesWritten;
			if (bPositive)
			{
				++Async->SyncPositiveFramesWritten;
			}
			if (bSettleRole)
			{
				Async->SettleFrameSet.Add(SessionFrameIndex);
			}
		}
		if (bSettleRole)
		{
			++SettleFramesArmed;
			++SettleFramesWritten;
		}
		const double NowT = World ? World->GetTimeSeconds() : 0.0;
		if (FirstFrameTimeSeconds < 0.0)
		{
			FirstFrameTimeSeconds = NowT;
		}
		LastFrameTimeSeconds = NowT;
		StampArmWallClock(NowWall);
		ArmedTickBySession.Add(SessionFrameIndex, CurrentTickIndex());
		++FramesArmed;

		++SessionFrameIndex;
		++FramesWritten;
		if (bPositive)
		{
			++PositiveFramesWritten;
		}
		CheckEarlyPacingWarning();
	}
	else
	{
		NoteUnarmedTick(TEXT("not_armed"));
	}
}

int32 UAnomalyCaptureSubsystem::CurrentTickIndex() const
{
	return TicksAtFirstArm < 0 ? -1 : CaptureGameTicks - TicksAtFirstArm;
}

void UAnomalyCaptureSubsystem::NoteDroppedSession(int32 InSessionIndex, const TCHAR* Cause)
{
	if (!DropCauseBySession.Contains(InSessionIndex))
	{
		DropCauseBySession.Add(InSessionIndex, FString(Cause));
	}
}

void UAnomalyCaptureSubsystem::NoteUnarmedTick(const TCHAR* Cause)
{
	const int32 Tick = CurrentTickIndex();
	if (Tick >= 0 && !UnarmedTickCause.Contains(Tick))
	{
		UnarmedTickCause.Add(Tick, FString(Cause));
	}
}

void UAnomalyCaptureSubsystem::PreviewPump()
{
#if ANOMALY_CAPTURE
	if (PreviewTee.IsValid())
	{
		PreviewTee->Pump(IsCaptureActive());
	}
#endif
}

void UAnomalyCaptureSubsystem::PreviewArm(uint32 InViewEpoch)
{
#if ANOMALY_CAPTURE
	if (IsCaptureActive())
	{
		return;
	}

	UWorld* World = GetWorld();
	SWindow* TargetWindow = nullptr;
	FIntRect CaptureRect;
	if (!ComputeGameViewportCapture(World, TargetWindow, CaptureRect))
	{
		return;
	}

	if (!PreviewTee.IsValid())
	{
		PreviewTee = MakeUnique<FAnomalyPreviewTee>();
		UE_LOG(LogAnomalyCapture, Log, TEXT("Preview(tee): backbuffer preview armed for the first time (hook registered)."));
	}
	if (PreviewTee->IsBusy())
	{
		return;
	}
	PreviewTee->Arm(TargetWindow, CaptureRect, InViewEpoch);
#endif
}

bool UAnomalyCaptureSubsystem::PreviewPoll(TArray<uint8>& OutJpeg, int32& OutW, int32& OutH, uint32& OutEpoch)
{
#if ANOMALY_CAPTURE
	if (!PreviewTee.IsValid())
	{
		return false;
	}
	if (IsCaptureActive())
	{
		PreviewTee->DiscardReady();
		return false;
	}
	return PreviewTee->PollJpeg(OutJpeg, OutW, OutH, OutEpoch);
#else
	return false;
#endif
}

void UAnomalyCaptureSubsystem::FinalizeArmedLabel()
{
	if (!bHasArmedLabel)
	{
		return;
	}
	bHasArmedLabel = false;

	if (!Async.IsValid())
	{
		return;
	}
	AnomalyLabel::FCaptureSnapshot* Snap = Async->PendingSnapshots.Find(ArmedLabelRequestId);
	if (!Snap)
	{
		return;
	}

	if (const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
	{
		Snap->Fires = Auto->GetLiveFires();
	}
	if (ActiveSessionGlobals.Num() > 0)
	{
		const bool bDeferViewDependent = HasViewDependentGlobal();
		const bool bEarlyPositive = AppendSessionGlobalFires(Snap->Fires, bDeferViewDependent);
		if (bDeferViewDependent)
		{
			Snap->bViewGlobalPending = true;
			Snap->bGlobalEarlyPositive = bEarlyPositive;
		}
		else if (bEarlyPositive)
		{
			++SessionGlobalPositiveFrames;
		}
		else
		{
			++SessionGlobalNegativeFrames;
		}
	}
	if (bRenderTruthRun)
	{
		Snap->Trailing.Reset();
		Snap->Trailing.AddZeroed(Snap->Fires.Num());
		for (const FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
		{
			if (Trail.Window.AttachedForProducts())
			{
				Snap->Fires.Add(Trail.Fire);
				Snap->Trailing.Add(1);
				if (Trail.Window.bClosed)
				{
					++Async->GraceFrames;
				}
			}
		}
		FinalizeRenderTruthArm(*Snap);
		RefreshLabelTemporalState(nullptr);
		AddDetachedTransitionCandidates(*Snap);
	}

	DeferredActiveRequestId = ArmedLabelRequestId;
	bHasDeferredActive = true;
}

void UAnomalyCaptureSubsystem::ApplySessionGlobals()
{
	ActiveSessionGlobals.Reset();
	SessionGlobalPositiveFrames = 0;
	SessionGlobalNegativeFrames = 0;
	SessionGlobalBaselineNearClip = GNearClippingPlane;
	bTargetGlobalHeld = false;

	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	if (!Injector)
	{
		return;
	}

	if (bTargetedMode)
	{
		bool bGlobalScope = false;
		for (const FAnomalyCatalogEntry& Entry : Injector->GetAnomalyCatalog())
		{
			if (Entry.Id == TargetAnomalyId)
			{
				bGlobalScope = (Entry.Scope == EAnomalyScope::Global);
				break;
			}
		}
		if (!bGlobalScope)
		{
			return;
		}

		TArray<FString> Args;
		Args.Reserve(1 + TargetAnomalyArgs.Num());
		Args.Add((TargetActorName.StartsWith(TEXT("@")) || TargetActorName.StartsWith(TEXT("="))) ? TargetActorName : FString(TEXT("=")) + TargetActorName);
		Args.Append(TargetAnomalyArgs);

		if (Injector->ApplyAnomaly(TargetAnomalyId, Args))
		{
			ActiveSessionGlobals.Add(TargetAnomalyId);
			bTargetGlobalHeld = true;
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("=== Capture(session-global): TARGETED '%s' on '%s' IS HELD FOR THE WHOLE SESSION - applied once here, ")
				TEXT("reverted at finish, and NEVER fired per burst, so the effect no longer switches off and on with the ")
				TEXT("burst cycle. While it is held the anomaly's own proximity trigger drives it: the near clip is pushed ")
				TEXT("whenever the player is within range of the target and restored when the player leaves. Baseline ")
				TEXT("near-clip was %.3f, it is now %.3f. A frame is labelled positive ONLY when the near clip is pushed ")
				TEXT("AND rendered geometry lies in the view slab between the two planes, decided after the camera update ")
				TEXT("of that frame - standing inside the trigger radius is NOT by itself a positive frame. ==="),
				*TargetAnomalyId.ToString(), *TargetActorName, SessionGlobalBaselineNearClip, GNearClippingPlane);
		}
		else
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(session-global): TARGETED '%s' on '%s' returned false from Apply - it is NOT active for this ")
				TEXT("session, and because global ids are held rather than fired per burst, no burst will fire it either."),
				*TargetAnomalyId.ToString(), *TargetActorName);
		}
		return;
	}

	UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	if (!Auto)
	{
		return;
	}

	for (const FAnomalyCatalogEntry& Entry : Injector->GetAnomalyCatalog())
	{
		if (Entry.Scope != EAnomalyScope::Global || !Auto->IsAnomalyEnabled(Entry.Id))
		{
			continue;
		}
		if (Injector->ApplyAnomaly(Entry.Id, TArray<FString>()))
		{
			ActiveSessionGlobals.Add(Entry.Id);
		}
		else
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(session-global): '%s' is enabled in the pool but its Apply returned false - it is NOT active for this session."),
				*Entry.Id.ToString());
		}
	}

	if (ActiveSessionGlobals.Num() > 0)
	{
		TArray<FString> Names;
		for (const FName& Id : ActiveSessionGlobals) { Names.Add(Id.ToString()); }
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("=== Capture(session-global): APPLIED FOR THE WHOLE SESSION: %s. Baseline near-clip was %.3f, it is now %.3f. ")
			TEXT("These are held from StartRun to FinishRun and NEVER routed through the auto-injector's per-burst fire path, ")
			TEXT("so no target actor is drawn and no '=ActorName' token is ever built for them. ")
			TEXT("For camera_clipping a frame is labelled positive ONLY when rendered geometry lies in the view slab between ")
			TEXT("the baseline and the anomalous near plane, decided after that frame's camera update - the near plane being ")
			TEXT("wrong is not the same as the viewer seeing anything wrong. ==="),
			*FString::Join(Names, TEXT(", ")), SessionGlobalBaselineNearClip, GNearClippingPlane);
	}
}

void UAnomalyCaptureSubsystem::RevertSessionGlobals()
{
	bTargetGlobalHeld = false;

	if (ActiveSessionGlobals.Num() == 0)
	{
		return;
	}

	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	if (Injector)
	{
		for (const FName& Id : ActiveSessionGlobals)
		{
			Injector->RevertAnomaly(Id);
		}
	}

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("=== Capture(session-global): REVERTED %d id(s). Near-clip is now %.3f (baseline at StartRun was %.3f). ")
		TEXT("Frames labelled positive: %d, negative: %d - the split is each id's OWN per-frame anomalous test, not the ")
		TEXT("session flag; for camera_clipping that means the near clip was pushed AND rendered geometry lay in the view ")
		TEXT("slab on that frame. ==="),
		ActiveSessionGlobals.Num(), GNearClippingPlane, SessionGlobalBaselineNearClip,
		SessionGlobalPositiveFrames, SessionGlobalNegativeFrames);

	if (CameraClipAccum.FramesEvaluated > 0)
	{
		const FCameraClipRunAccum& A = CameraClipAccum;
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(camera_clipping) RUN SUMMARY rule=view_slab_bounds_then_triangle_confirm_v4 near %.3f->%.3f frames=%d ")
			TEXT("labelled=%d (confirmed %d, unconfirmed %d) bounds_candidate=%d rejected_by_triangles=%d sphere_proxy_positive=%d ")
			TEXT("eye_inside_box_frames=%d near_overridden_frames=%d box_fallbacks=%d fx_excluded_max=%d enumerated_mean=%.1f ")
			TEXT("candidates_mean=%.2f instances_tested=%lld traces_max=%d confirm_us_mean_per_labelled_frame=%.1f confirm_us_max=%.1f ")
			TEXT("(budget 500) eval_us_mean=%.1f eval_us_max=%.1f. Bounds are the broad phase; a frame is labelled when a ")
			TEXT("complex trace inside the slab hits the candidate's triangles, or FLAGGED camera_clipping_unconfirmed when a ")
			TEXT("candidate cannot be confirmed at triangle level."),
			A.BaselineNear, A.AnomalousNear, A.FramesEvaluated, A.SlabPositiveFrames, A.ConfirmedPositiveFrames,
			A.UnconfirmedFrames, A.BoundsCandidateFrames, A.RejectedByTrianglesFrames, A.SphereProxyPositiveFrames,
			A.EyeInsideBoxFrames, A.NearOverriddenFrames, A.BoxFallbacks,
			A.FxExcludedMax, (double)A.EnumeratedTotal / A.FramesEvaluated, (double)A.CandidatesTotal / A.FramesEvaluated,
			A.InstancesTestedTotal, A.ConfirmTracesMax,
			A.ConfirmMicrosLabelledTotal / (double)FMath::Max(1, A.ConfirmedPositiveFrames + A.UnconfirmedFrames),
			A.ConfirmMicrosMax, A.MicrosTotal / A.FramesEvaluated, A.MicrosMax);
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(camera_clipping) UNCONFIRMABLE CANDIDATES skinned=%lld no_collision=%lld no_complex=%lld welded=%lld ")
			TEXT("instance_transform=%lld - a welded body can carry another component's shapes, and an instance whose collision body ")
			TEXT("is placed by the composed transform where the renderer uses the matrix product (a rotated instance under non-uniform ")
			TEXT("component scale) is not traced; both keep the bounds verdict and FLAG the frame camera_clipping_unconfirmed."),
			A.SkinnedTotal, A.NoCollisionTotal, A.NoComplexTotal, A.WeldedTotal, A.InstanceTransformTotal);
	}

	ActiveSessionGlobals.Reset();
}

bool UAnomalyCaptureSubsystem::IsViewDependentGlobalId(const FName& Id)
{
	return Id == FName(TEXT("camera_clipping"));
}

bool UAnomalyCaptureSubsystem::HasViewDependentGlobal() const
{
	for (const FName& Id : ActiveSessionGlobals)
	{
		if (IsViewDependentGlobalId(Id))
		{
			return true;
		}
	}
	return false;
}

void UAnomalyCaptureSubsystem::AppendViewDependentGlobals(AnomalyLabel::FCaptureSnapshot& Snap)
{
	Snap.bViewGlobalPending = false;
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;

	bool bAny = false;
	for (const FName& Id : ActiveSessionGlobals)
	{
		if (!IsViewDependentGlobalId(Id))
		{
			continue;
		}
		const bool bPositive = Injector && Injector->IsAnomalyCurrentlyAnomalous(Id);

		FAnomalyNearClipSlabResult Slab;
		bool bSphereProxy = false;
		if (Injector && Injector->GetCameraClippingFrameEvaluation(Slab, bSphereProxy))
		{
			Snap.CameraClip.bPresent = true;
			Snap.CameraClip.bSlab = bPositive;
			Snap.CameraClip.bSphereProxy = bSphereProxy;
			Snap.CameraClip.bNearOverridden = Slab.bNearOverridden;
			Snap.CameraClip.SlabPrimitives = Slab.SlabPrimitives;
			Snap.CameraClip.EyeInsideBox = Slab.EyeInsideBox;
			Snap.CameraClip.bSatPositive = Slab.bSatPositive;
			Snap.CameraClip.bUnconfirmed = bPositive && Slab.bUnconfirmed;
			Snap.CameraClip.ClippedRayFraction = Slab.ClippedRayFraction;
			Snap.CameraClip.ConfirmTraces = Slab.ConfirmTraces;
			Snap.CameraClip.ConfirmHits = Slab.ConfirmHits;
			Snap.CameraClip.ConfirmMisses = Slab.ConfirmMisses;
			Snap.CameraClip.ConfirmUnresolved = Slab.ConfirmUnconfirmable + Slab.ConfirmOverCap + Slab.ConfirmTraceCapped
				+ Slab.ConfirmNoRay + Slab.ConfirmTooFewValid;

			FCameraClipRunAccum& A = CameraClipAccum;
			A.BoundsCandidateFrames += Slab.bSatPositive ? 1 : 0;
			A.ConfirmedPositiveFrames += (bPositive && !Slab.bUnconfirmed) ? 1 : 0;
			A.UnconfirmedFrames += (bPositive && Slab.bUnconfirmed) ? 1 : 0;
			A.RejectedByTrianglesFrames += (Slab.bSatPositive && !bPositive) ? 1 : 0;
			A.ConfirmTracesTotal += Slab.ConfirmTraces;
			A.ConfirmTracesMax = FMath::Max(A.ConfirmTracesMax, Slab.ConfirmTraces);
			A.UnconfirmableTotal += Slab.ConfirmUnconfirmable;
			A.OverCapTotal += Slab.ConfirmOverCap;
			A.TraceCappedTotal += Slab.ConfirmTraceCapped;
			A.NoRayTotal += Slab.ConfirmNoRay;
			A.TooFewValidTotal += Slab.ConfirmTooFewValid;
			A.FullSlabFallbacksTotal += Slab.ConfirmFullSlabFallbacks;
			A.InvalidSegmentsTotal += Slab.ConfirmInvalidSegments;
			A.LandscapeTotal += Slab.LandscapeCandidates;
			A.SkinnedTotal += Slab.SkinnedUnconfirmable;
			A.NoCollisionTotal += Slab.NoCollisionUnconfirmable;
			A.NoComplexTotal += Slab.NoComplexUnconfirmable;
			A.WeldedTotal += Slab.WeldedUnconfirmable;
			A.InstanceTransformTotal += Slab.InstanceTransformUnconfirmable;
			A.ConfirmMicrosTotal += Slab.ConfirmMicros;
			A.ConfirmMicrosLabelledTotal += bPositive ? Slab.ConfirmMicros : 0.0;
			A.ConfirmMicrosMax = FMath::Max(A.ConfirmMicrosMax, Slab.ConfirmMicros);
			A.ClippedRayFractionSum += (bPositive && !Slab.bUnconfirmed) ? Slab.ClippedRayFraction : 0.0;
			++A.FramesEvaluated;
			A.SlabPositiveFrames += bPositive ? 1 : 0;
			A.SphereProxyPositiveFrames += bSphereProxy ? 1 : 0;
			A.SlabOnlyFrames += (bPositive && !bSphereProxy) ? 1 : 0;
			A.ProxyOnlyFrames += (!bPositive && bSphereProxy) ? 1 : 0;
			A.EyeInsideBoxFrames += Slab.EyeInsideBox > 0 ? 1 : 0;
			A.NearOverriddenFrames += Slab.bNearOverridden ? 1 : 0;
			A.BoxFallbacks += Slab.BoxFallbacks;
			A.FxExcludedMax = FMath::Max(A.FxExcludedMax, Slab.FxExcluded);
			A.EnumeratedTotal += Slab.Enumerated;
			A.CandidatesTotal += Slab.Candidates;
			A.InstancesTestedTotal += Slab.InstancesTested;
			A.MicrosTotal += Slab.Micros;
			A.MicrosMax = FMath::Max(A.MicrosMax, Slab.Micros);
			A.BaselineNear = Slab.BaselineNear;
			A.AnomalousNear = Slab.AnomalousNear;
			if (bPositive && !Slab.FirstHit.IsEmpty())
			{
				++A.FirstHits.FindOrAdd(Slab.FirstHit);
			}
		}

		if (!bPositive)
		{
			continue;
		}
		const int32 OldNum = Snap.Fires.Num();
		FAutoLiveFireInfo F;
		F.Id = Id;
		F.Target = FString();
		F.TargetActor = nullptr;
		F.SecondsRemaining = 0.0f;
		F.StartFrame = (uint64)StartFrame;
		F.bWholeFrameExtent = true;
		Snap.Fires.Add(F);
		if (Snap.FirePos.Num() == OldNum)
		{
			Snap.FirePos.Add(FVector::ZeroVector);
		}
		if (Snap.Trailing.Num() == OldNum)
		{
			Snap.Trailing.Add(0);
		}
		if (Snap.RenderSettled.Num() == OldNum)
		{
			Snap.RenderSettled.Add(0);
		}
		if (Snap.CameraClip.bPresent && Snap.CameraClip.bUnconfirmed)
		{
			if (Snap.EntryTransition.Num() < Snap.Fires.Num())
			{
				Snap.EntryTransition.SetNumZeroed(Snap.Fires.Num());
			}
			Snap.EntryTransition[Snap.Fires.Num() - 1] |= AnomalyLabelSync::ReasonCameraUnconfirmed;
		}
		bAny = true;
	}

	if (bAny || Snap.bGlobalEarlyPositive)
	{
		++SessionGlobalPositiveFrames;
	}
	else
	{
		++SessionGlobalNegativeFrames;
	}
}

bool UAnomalyCaptureSubsystem::AppendSessionGlobalFires(TArray<FAutoLiveFireInfo>& InOutFires, bool bSkipViewDependent) const
{
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;

	bool bAny = false;
	for (const FName& Id : ActiveSessionGlobals)
	{
		if (bSkipViewDependent && IsViewDependentGlobalId(Id))
		{
			continue;
		}
		if (!Injector || !Injector->IsAnomalyCurrentlyAnomalous(Id))
		{
			continue;
		}
		FAutoLiveFireInfo F;
		F.Id = Id;
		F.Target = FString();
		F.TargetActor = nullptr;
		F.SecondsRemaining = 0.0f;
		F.StartFrame = (uint64)StartFrame;
		F.bWholeFrameExtent = true;
		InOutFires.Add(F);
		bAny = true;
	}
	return bAny;
}

void UAnomalyCaptureSubsystem::SampleDeferredActiveState()
{
	if (!bHasDeferredActive)
	{
		return;
	}
	bHasDeferredActive = false;

	if (!Async.IsValid())
	{
		return;
	}
	AnomalyLabel::FCaptureSnapshot* Snap = Async->PendingSnapshots.Find(DeferredActiveRequestId);
	if (!Snap)
	{
		return;
	}

	if (Snap->bViewGlobalPending)
	{
		AppendViewDependentGlobals(*Snap);
	}
	Async->bConditionWindowSampled = true;

	Snap->FireActive.Reset();
	Snap->FireActive.Reserve(Snap->Fires.Num());
	for (const FAutoLiveFireInfo& F : Snap->Fires)
	{
		Snap->FireActive.Add(ComputeFireActive(F));
	}

	Snap->FireLabelled.Reset();
	Snap->FireLabelled.Reserve(Snap->Fires.Num());
	for (const FAutoLiveFireInfo& F : Snap->Fires)
	{
		Snap->FireLabelled.Add(IsFireLabelledThisFrame(F) ? 1 : 0);
	}
	RefreshLabelTemporalState(nullptr);
	FreezeSampleGeometry(*Snap);

	{
		const UWorld* CondWorld = GetWorld();
		const UAnomalyInjectorSubsystem* Injector =
			CondWorld ? CondWorld->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
		Snap->ConditionHeld.Reset();
		Snap->ConditionHeld.Reserve(Snap->Fires.Num());
		Snap->FireNaniteBlocked.Reset();
		Snap->FireNaniteBlocked.Reserve(Snap->Fires.Num());
		for (const FAutoLiveFireInfo& F : Snap->Fires)
		{
			Snap->ConditionHeld.Add(GetFireInstallState(F));
			const bool bNaniteBlocked = IsFireNaniteBlocked(F);
			Snap->FireNaniteBlocked.Add(bNaniteBlocked ? 1 : 0);
			if (bNaniteBlocked)
			{
				NoteNaniteBlocked(F, Snap->SessionIndex);
			}
		}

		StepProxyBlurTransitions(*Snap, false);
		StepPieEndSettle(*Snap, false);
		AddSettleRevertedFires(*Snap);

		Snap->Telemetry.Reset();
		Snap->Telemetry.AddDefaulted(Snap->Fires.Num());
		Snap->LodRender.Reset();
		UWorld* NoteWorld = GetWorld();
		UAnomalyInjectorSubsystem* NoteInjector =
			NoteWorld ? NoteWorld->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
		static const FString GStuckMipHeldKey(TEXT("stuck_mip.held"));
		for (int32 i = 0; i < Snap->Fires.Num(); ++i)
		{
			if (!Injector)
			{
				continue;
			}
			if (NoteInjector && Snap->FireLabelled.IsValidIndex(i))
			{
				NoteInjector->NoteAnomalyCapturedFrame(Snap->Fires[i].Id, Snap->FireLabelled[i] != 0);
			}
			Injector->GetAnomalyTelemetry(Snap->Fires[i].Id, Snap->Telemetry[i]);
			if (bRenderTruthRun)
			{
				continue;
			}
			for (const TPair<FString, bool>& KV : Snap->Telemetry[i].Bools)
			{
				if (KV.Key == GStuckMipHeldKey && KV.Value)
				{
					++StuckMipFramesHeld;
					break;
				}
			}
		}
	}

	if (Async->SveCapturer.IsValid())
	{
		static const FString GLodComponentKey(TEXT("lod.component"));
		static const FString GLodProbeKey(TEXT("lod.probe"));
		TArray<FAnomalyLodRenderProbe> LodProbes;
		for (int32 i = 0; i < Snap->Fires.Num(); ++i)
		{
			if (Snap->Fires[i].Id != FName(TEXT("lod_popping")) || !Snap->Telemetry.IsValidIndex(i))
			{
				continue;
			}
			bool bProbe = false;
			FString ComponentName;
			for (const TPair<FString, bool>& KV : Snap->Telemetry[i].Bools)
			{
				if (KV.Key == GLodProbeKey) { bProbe = KV.Value; }
			}
			for (const TPair<FString, FString>& KV : Snap->Telemetry[i].Strings)
			{
				if (KV.Key == GLodComponentKey) { ComponentName = KV.Value; }
			}
			const AActor* LodActor = Snap->Fires[i].TargetActor.Get();
			if (!bProbe || !LodActor || ComponentName.IsEmpty())
			{
				continue;
			}
			TInlineComponentArray<UStaticMeshComponent*> Comps;
			LodActor->GetComponents(Comps);
			for (const UStaticMeshComponent* C : Comps)
			{
				FAnomalyLodRenderProbe P;
				if (C && C->GetName() == ComponentName
					&& AnomalyLod::GetRenderProbeInputs(C, P.RenderData, P.MinLod, P.NumLods, P.FactorScale, P.RequestedMinLod))
				{
					P.FireIndex = i;
					P.Origin = C->Bounds.Origin;
					P.Radius = (float)C->Bounds.SphereRadius;
					LodProbes.Add(P);
					break;
				}
			}
		}
		if (LodProbes.Num() > 0)
		{
			Async->SveCapturer->SetLodWatch(DeferredActiveRequestId, MoveTemp(LodProbes));
		}
	}

	if (Snap->bTargetMask)
	{
		Snap->MaskValues.Reset();
		Snap->MaskValues.Reserve(Snap->Fires.Num());
		for (const FAutoLiveFireInfo& F : Snap->Fires)
		{
			int32 Value = 0;
			for (const FAnomalyMaskRecord& R : Async->MaskMeasure.GetRecords())
			{
				if (R.Id == F.Id && R.Target == F.Target && R.StartFrame == F.StartFrame)
				{
					Value = (int32)R.Tag;
					break;
				}
			}
			Snap->MaskValues.Add(Value);
		}
	}
	if (Async->ChangeStage.IsValid())
	{
		TArray<FAnomalyChangeLabel> Labels;
		TArray<int32> GatedLabel;
		TArray<FString> GatedKey;
		for (int32 I = 0; I < Snap->Fires.Num(); ++I)
		{
			const auto& F = Snap->Fires[I];
			if (F.Id == FName(TEXT("lighting_mismatch")) || F.Id == FName(TEXT("camera_clipping")) || F.Id == FName(TEXT("time_dilation"))) { continue; }
			FAnomalyChangeLabel L;
			L.Event = FString::Printf(TEXT("%s@%llu"), *F.Id.ToString(), F.StartFrame);
			L.Type = F.Id.ToString(); L.Target = F.Target;
			L.bLabelled = Snap->FireLabelled.IsValidIndex(I) && Snap->FireLabelled[I] != 0;
			L.Tag = Snap->MaskValues.IsValidIndex(I) ? Snap->MaskValues[I] : 0;
			if (bRenderTruthRun && IsRenderTruthFire(F))
			{
				GatedLabel.Add(Labels.Num());
				GatedKey.Add(StuckMipEventKey(F.Id, F.StartFrame));
				L.bLabelled = false;
			}
			Labels.Add(MoveTemp(L));
		}
		if (GatedLabel.Num() > 0 || Async->ObserveQueue.Num() > 0)
		{
			FAnomalyCaptureAsyncState::FQueuedObserve Q;
			Q.SessionIndex = Snap->SessionIndex;
			Q.RequestId = DeferredActiveRequestId;
			Q.Labels = MoveTemp(Labels);
			Q.GatedLabel = MoveTemp(GatedLabel);
			Q.GatedKey = MoveTemp(GatedKey);
			Q.bReady = Q.GatedLabel.Num() == 0;
			Async->ObserveQueue.Add(MoveTemp(Q));
			FlushObserveQueue(false);
		}
		else
		{
			Async->ChangeStage->Observe(Snap->SessionIndex, Labels);
		}
	}

}

bool UAnomalyCaptureSubsystem::IsFireLabelledThisFrame(const FAutoLiveFireInfo& F) const
{
	if (IsFireNaniteBlocked(F))
	{
		return false;
	}
	bool bKnownId = false;
	const EAnomalyActiveSource Source = ResolveAnomalyActiveSource(F.Id, bKnownId);
	const AActor* FActor = F.TargetActor.Get();

	switch (Source)
	{
	case EAnomalyActiveSource::ActorHidden:
		return FActor && AnomalyHiddenClass::IsLogicallyHidden(FActor);
	case EAnomalyActiveSource::AnomalyState:
	{
		UWorld* World = GetWorld();
		const UAnomalyInjectorSubsystem* Injector =
			World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
		return Injector && Injector->IsAnomalyCurrentlyAnomalous(F.Id);
	}
	default:
		return AnomalyInstall::IsInstalledByte(GetFireInstallState(F));
	}
}

uint8 UAnomalyCaptureSubsystem::GetFireInstallState(const FAutoLiveFireInfo& F) const
{
	if (Async.IsValid() && Async->bConditionWindowOpen)
	{
		if (const uint8* Cached = Async->InstallCache.Find(F.Id))
		{
			return *Cached;
		}
	}
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	const uint64 C0 = FPlatformTime::Cycles64();
	const uint8 State = Injector ? Injector->GetAnomalyVisualConditionState(F.Id) : 0;
	const uint64 Dt = FPlatformTime::Cycles64() - C0;
	if (Async.IsValid())
	{
		++Async->InstalledChecks;
		Async->InstalledCheckCycles += Dt;
		Async->InstalledCheckMaxCycles = FMath::Max(Async->InstalledCheckMaxCycles, Dt);
		if (Async->bConditionWindowOpen)
		{
			Async->WindowInstallCycles += Dt;
			Async->InstallCache.Add(F.Id, State);
		}
	}
	return State;
}

bool UAnomalyCaptureSubsystem::IsFireNaniteBlocked(const FAutoLiveFireInfo& F) const
{
	const AActor* Actor = F.bWholeFrameExtent ? nullptr : F.TargetActor.Get();
	if (!Actor)
	{
		return false;
	}
	if (Async.IsValid() && Async->bConditionWindowOpen)
	{
		if (const uint8* Cached = Async->NaniteCache.Find(Actor))
		{
			return *Cached != 0;
		}
	}
	const uint64 C0 = FPlatformTime::Cycles64();
	const bool bBlocked = AnomalyViewport::ActorBlocksLabelForNanite(Actor);
	const uint64 Dt = FPlatformTime::Cycles64() - C0;
	if (Async.IsValid())
	{
		++Async->NaniteChecks;
		if (Async->bConditionWindowOpen)
		{
			Async->WindowNaniteCycles += Dt;
			Async->NaniteCache.Add(Actor, bBlocked ? 1 : 0);
		}
	}
	return bBlocked;
}

void UAnomalyCaptureSubsystem::OpenConditionWindow() const
{
	if (!Async.IsValid())
	{
		return;
	}
	Async->bConditionWindowOpen = true;
	Async->bConditionWindowSampled = false;
	Async->WindowInstallCycles = 0;
	Async->WindowNaniteCycles = 0;
	Async->InstallCache.Reset();
	Async->NaniteCache.Reset();
}

void UAnomalyCaptureSubsystem::CloseConditionWindow() const
{
	if (!Async.IsValid())
	{
		return;
	}
	if (Async->bConditionWindowOpen && Async->bConditionWindowSampled)
	{
		++Async->ConditionTimedFrames;
		Async->InstallFrameCyclesSum += Async->WindowInstallCycles;
		Async->InstallFrameCyclesMax = FMath::Max(Async->InstallFrameCyclesMax, Async->WindowInstallCycles);
		Async->NaniteFrameCyclesSum += Async->WindowNaniteCycles;
		Async->NaniteFrameCyclesMax = FMath::Max(Async->NaniteFrameCyclesMax, Async->WindowNaniteCycles);
	}
	Async->bConditionWindowOpen = false;
	Async->bConditionWindowSampled = false;
	Async->InstallCache.Reset();
	Async->NaniteCache.Reset();
}

void UAnomalyCaptureSubsystem::NoteNaniteBlocked(const FAutoLiveFireInfo& F, int32 SessionIndex)
{
	if (!Async.IsValid())
	{
		return;
	}
	const FString Key = FString::Printf(TEXT("%s@%llu"), *F.Id.ToString(), (unsigned long long)F.StartFrame);
	if (Async->NaniteRevertRequested.Contains(Key))
	{
		return;
	}
	Async->NaniteRevertRequested.Add(Key);
	++Async->NaniteMidEventEvents;
	FAnomalyCaptureAsyncState::FPendingNaniteRevert P;
	P.Id = F.Id;
	P.StartFrame = F.StartFrame;
	P.Target = F.Target;
	Async->PendingNaniteReverts.Add(P);
	UE_LOG(LogAnomalyCapture, Warning,
		TEXT("Capture(090-09): NANITE-MIDEVENT session_index=%d actor=%s id=%s - the target now draws a Nanite primitive ")
		TEXT("(IAI.Targets.AllowNanite 0), so its mask cannot be made. From this frame the entry is unlabelled with ")
		TEXT("transition_reason nanite_unmaskable, and the effect is reverted at the next tick."),
		SessionIndex, *F.Target, *F.Id.ToString());
}

void UAnomalyCaptureSubsystem::ServicePendingNaniteReverts()
{
	if (!Async.IsValid() || Async->PendingNaniteReverts.Num() == 0)
	{
		return;
	}
	TArray<FAnomalyCaptureAsyncState::FPendingNaniteRevert> Pending = MoveTemp(Async->PendingNaniteReverts);
	Async->PendingNaniteReverts.Reset();
	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	if (!Injector || !Auto)
	{
		return;
	}
	for (const FAnomalyCaptureAsyncState::FPendingNaniteRevert& P : Pending)
	{
		bool bStillLive = false;
		for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
		{
			if (F.Id == P.Id && F.StartFrame == P.StartFrame)
			{
				bStillLive = true;
				break;
			}
		}
		if (!bStillLive)
		{
			continue;
		}
		if (Injector->RevertAnomaly(P.Id))
		{
			++Async->NaniteMidEventReverts;
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(090-09): NANITE-MIDEVENT REVERTED actor=%s id=%s start_frame=%llu - raw revert; the live-fire ")
				TEXT("entry stays until its scheduled end and every later frame of it is unlabelled."),
				*P.Target, *P.Id.ToString(), (unsigned long long)P.StartFrame);
		}
	}
}

bool UAnomalyCaptureSubsystem::IsRenderTruthFire(const FAutoLiveFireInfo& F) const
{
	if (!bRenderTruthRun || F.bProxyBlur)
	{
		return false;
	}
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	return Injector && (F.Id == FName(TEXT("stuck_low_mip")) || Injector->DoesAnomalyUseRenderTruth(F.Id));
}

bool UAnomalyCaptureSubsystem::ResolveEventTextures(const FAutoLiveFireInfo& F, TArray<FAnomalyRenderTruthTexture>& Out)
{
	Out.Reset();
	if (!Async.IsValid())
	{
		return false;
	}
	const FString Key = StuckMipEventKey(F.Id, F.StartFrame);
	if (const TArray<FAnomalyRenderTruthTexture>* Cached = Async->EventTextures.Find(Key))
	{
		Out = *Cached;
		return Out.Num() > 0;
	}
	if (const FAnomalyCaptureAsyncState::FStuckTrail* Trail = Async->FindTrail(Key))
	{
		Out = Trail->Textures;
		return Out.Num() > 0;
	}
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	if (!Injector)
	{
		return false;
	}
	if (!Injector->GetAnomalyRenderTruthTextures(F.Id, Out))
	{
		Out.Reset();
		TArray<FAnomalyRenderTruthTexture> Restoring;
		if (Injector->GetAnomalyRestoringTextures(F.Id, Restoring))
		{
			const AActor* Target = F.TargetActor.Get();
			for (const FAnomalyRenderTruthTexture& R : Restoring)
			{
				if (!Target || R.Owner.Get() == Target)
				{
					Out.Add(R);
				}
			}
		}
		if (Out.Num() > 0)
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m52): event %s is live but its anomaly has already reverted (target lost or hold contaminated). ")
				TEXT("Its texture set is recovered from the RESTORING list (%d texture(s)), so its frames stay labelled from ")
				TEXT("their own render record instead of silently clean."),
				*Key, Out.Num());
		}
	}
	if (Out.Num() > 0)
	{
		Async->EventTextures.Add(Key, Out);
		return true;
	}
	return false;
}

void UAnomalyCaptureSubsystem::BuildRenderWatch(AnomalyLabel::FCaptureSnapshot& Snap, TArray<UTexture2D*>& OutPtrs)
{
	OutPtrs.Reset();
	Snap.RenderWatch.Reset();
	Snap.bRenderWatchArmed = false;
	if (!Async.IsValid())
	{
		return;
	}
	TSet<FString> Seen;
	auto AddEvent = [this, &Snap, &OutPtrs, &Seen](const FAutoLiveFireInfo& F, const TArray<FAnomalyRenderTruthTexture>& Textures)
	{
		const FString Key = StuckMipEventKey(F.Id, F.StartFrame);
		if (Seen.Contains(Key))
		{
			return;
		}
		Seen.Add(Key);
		for (const FAnomalyRenderTruthTexture& T : Textures)
		{
			UTexture2D* Tex = T.Texture.Get();
			AnomalyLabel::FCaptureSnapshot::FRenderTruthWatch W;
			W.Id = F.Id;
			W.Target = F.Target;
			W.StartFrame = F.StartFrame;
			W.TextureName = T.Name;
			W.Baseline = T.BaselineResidentMips;
			W.HeldLevel = T.HeldResidentMips;
			W.BaselineResourceId = T.BaselineResourceId;
			Snap.RenderWatch.Add(W);
			OutPtrs.Add(Tex);
			if (Tex && !Async->RenderTruthKeepAlive.ContainsByPredicate(
				[Tex](const TStrongObjectPtr<UTexture2D>& P) { return P.Get() == Tex; }))
			{
				Async->RenderTruthKeepAlive.Emplace(Tex);
			}
		}
	};
	if (const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
	{
		for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
		{
			if (!IsRenderTruthFire(F))
			{
				continue;
			}
			TArray<FAnomalyRenderTruthTexture> Textures;
			if (ResolveEventTextures(F, Textures))
			{
				AddEvent(F, Textures);
			}
		}
	}
	for (const FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
	{
		if (Trail.Window.AttachedForProducts())
		{
			AddEvent(Trail.Fire, Trail.Textures);
		}
	}
	Snap.bRenderWatchArmed = OutPtrs.Num() > 0;
}

void UAnomalyCaptureSubsystem::FinalizeRenderTruthArm(AnomalyLabel::FCaptureSnapshot& Snap)
{
	if (!Async.IsValid())
	{
		return;
	}
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	const int32 N = Snap.Fires.Num();
	Snap.RenderSettled.Reset();
	Snap.RenderSettled.AddZeroed(N);
	if (Snap.Trailing.Num() != N)
	{
		Snap.Trailing.SetNumZeroed(N);
	}
	TArray<UTexture2D*> Added;
	TSet<FString> Seen;
	for (int32 i = 0; i < N; ++i)
	{
		const FAutoLiveFireInfo& F = Snap.Fires[i];
		if (!IsRenderTruthFire(F))
		{
			continue;
		}
		const FString Key = StuckMipEventKey(F.Id, F.StartFrame);
		TArray<FAnomalyRenderTruthTexture> Textures;
		ResolveEventTextures(F, Textures);
		TArray<FAnomalyRenderTruthTexture> Restoring;
		if (Injector)
		{
			Injector->GetAnomalyRestoringTextures(F.Id, Restoring);
		}
		bool bAnyRestoring = false;
		bool bAnyPending = false;
		for (const FAnomalyRenderTruthTexture& T : Textures)
		{
			UTexture2D* Tex = T.Texture.Get();
			if (!Tex)
			{
				bAnyPending = true;
				continue;
			}
			bAnyRestoring |= Restoring.ContainsByPredicate(
				[Tex](const FAnomalyRenderTruthTexture& R) { return R.Texture.Get() == Tex; });
			bAnyPending |= static_cast<UStreamableRenderAsset*>(Tex)->HasPendingInitOrStreaming();
		}
		const bool bSettled = AnomalyStuckMipWindow::IsArmSettled(Textures.Num(), bAnyRestoring, bAnyPending, true);
		Snap.RenderSettled[i] = bSettled ? 1 : 0;
		if (Seen.Contains(Key))
		{
			continue;
		}
		Seen.Add(Key);
		const bool bHasWatch = Snap.RenderWatch.ContainsByPredicate(
			[&F](const AnomalyLabel::FCaptureSnapshot::FRenderTruthWatch& X) { return X.Id == F.Id && X.StartFrame == F.StartFrame; });
		if (!bHasWatch)
		{
			if (Textures.Num() == 0)
			{
				++Async->WatchMissingFrames;
			}
			for (const FAnomalyRenderTruthTexture& T : Textures)
			{
				UTexture2D* Tex = T.Texture.Get();
				AnomalyLabel::FCaptureSnapshot::FRenderTruthWatch W;
				W.Id = F.Id;
				W.Target = F.Target;
				W.StartFrame = F.StartFrame;
				W.TextureName = T.Name;
				W.Baseline = T.BaselineResidentMips;
				W.HeldLevel = T.HeldResidentMips;
				W.BaselineResourceId = T.BaselineResourceId;
				Snap.RenderWatch.Add(W);
				Added.Add(Tex);
				if (Tex && !Async->RenderTruthKeepAlive.ContainsByPredicate(
					[Tex](const TStrongObjectPtr<UTexture2D>& P) { return P.Get() == Tex; }))
				{
					Async->RenderTruthKeepAlive.Emplace(Tex);
				}
			}
		}
		if (Snap.Trailing[i] != 0)
		{
			if (FAnomalyCaptureAsyncState::FStuckTrail* Trail = Async->FindTrail(Key))
			{
				Trail->RequestBySI.Add(Snap.SessionIndex, ArmedLabelRequestId);
				Trail->Window.NoteArmed(Snap.SessionIndex);
			}
		}
	}
	if (Added.Num() > 0)
	{
		if (Async->SveCapturer.IsValid() && Async->SveCapturer->ExtendRenderWatch(ArmedLabelRequestId, Added))
		{
			++Async->WatchRefrozenFrames;
			Snap.bRenderWatchArmed = true;
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m52): WATCH RE-FROZEN si=%d - an m52 fire became live AFTER this frame was armed (the fire ")
				TEXT("happens later in the same tick), so %d texture(s) were added to the frame's render watch before its ")
				TEXT("family was served. The frame is then labelled from its own render record, not assumed before-apply."),
				Snap.SessionIndex, Added.Num());
		}
		else
		{
			++Async->WatchMissingFrames;
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m52): WATCH NOT RE-FROZEN si=%d - the request was already served before the fire's textures ")
				TEXT("could be added, so this frame has NO render record for the event. It is UNKNOWN and therefore ")
				TEXT("LABELLED, never assumed clean."),
				Snap.SessionIndex);
		}
	}
	HandleTrailReopens();
}

bool UAnomalyCaptureSubsystem::OpenStuckMipTrails()
{
	if (!Async.IsValid())
	{
		return false;
	}
	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	if (!Auto)
	{
		return false;
	}
	bool bOpened = false;
	for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
	{
		if (!IsRenderTruthFire(F))
		{
			continue;
		}
		const FString Key = StuckMipEventKey(F.Id, F.StartFrame);
		if (Async->FindTrail(Key))
		{
			continue;
		}
		TArray<FAnomalyRenderTruthTexture> Textures;
		if (!ResolveEventTextures(F, Textures))
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m52): RESTORE TRAIL NOT OPENED for %s - neither the held nor the restoring texture set could be ")
				TEXT("recovered. Frames after the revert cannot be watched for this event; counted as a missing watch."),
				*Key);
			++Async->WatchMissingFrames;
			continue;
		}
		FAnomalyCaptureAsyncState::FStuckTrail& Trail = Async->Trails.AddDefaulted_GetRef();
		Trail.Key = Key;
		Trail.Fire = F;
		Trail.Textures = Textures;
		Trail.Window.Open(SessionFrameIndex, StuckMipSettleTailFrames, StuckMipTrailTimeoutFrames);
		++Async->TrailsOpened;
		bOpened = true;
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m52): RESTORE TRAIL OPEN event=%s target=%s textures=%d revertTickSi=%d settleTail=%d ")
			TEXT("timeout=%d - the event OUTLIVES the revert. Every captured frame from here is labelled from its OWN ")
			TEXT("render-thread residency record, taken in CAPTURE ORDER through an ordered cursor, masks stay armed, and the ")
			TEXT("event closes only after %d consecutive baseline records armed with NO stream operation pending and every ")
			TEXT("request in flight at that point has also read baseline."),
			*Trail.Key, *F.Target, Textures.Num(), SessionFrameIndex - 1, StuckMipSettleTailFrames,
			StuckMipTrailTimeoutFrames, AnomalyStuckMipWindow::ConfirmFrames);
	}
	return bOpened;
}

bool UAnomalyCaptureSubsystem::AnyStuckMipTrailGating() const
{
	if (!Async.IsValid())
	{
		return false;
	}
	for (const FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
	{
		if (Trail.Window.GatesNextBurst())
		{
			return true;
		}
	}
	return false;
}

uint8 UAnomalyCaptureSubsystem::QueryExclusionTrail(FName PartnerId, FString& OutEventKey) const
{
	AnomalyExclusion::ETrail Best = AnomalyExclusion::ETrail::None;
	if (!Async.IsValid())
	{
		return (uint8)Best;
	}
	const bool bRunEmitsTail = AnomalyExclusion::RunEmitsTransitionTail(bRenderTruthRun, Async->LabelOffFrames);
	const AnomalyExclusion::EFamily PartnerFamily = AnomalyExclusion::FamilyOf(TCHAR_TO_ANSI(*PartnerId.ToString()));
	TSet<FString> PendingKeys;
	for (const TPair<uint64, AnomalyLabel::FCaptureSnapshot>& Pending : Async->PendingSnapshots)
	{
		for (const FAutoLiveFireInfo& F : Pending.Value.Fires)
		{
			if (F.Id == PartnerId && AnomalyExclusion::PendingFireOwesFrames(PartnerFamily, IsRenderTruthFire(F)))
			{
				PendingKeys.Add(StuckMipEventKey(F.Id, F.StartFrame));
			}
		}
		for (const FAutoLiveFireInfo& C : Pending.Value.TransitionCandidates)
		{
			if (C.Id == PartnerId)
			{
				PendingKeys.Add(StuckMipEventKey(C.Id, C.StartFrame));
			}
		}
	}
	auto LabelTailOf = [this, &PendingKeys, bRunEmitsTail](const FString& Key) -> bool
	{
		if (PendingKeys.Contains(Key))
		{
			return true;
		}
		const AnomalyLabelSync::FEventTransitionTrack* Track = Async->TransitionTracks.Find(Key);
		return Track && AnomalyExclusion::TransitionTailOwed(bRunEmitsTail, *Track);
	};
	auto Consider = [&Best, &OutEventKey](AnomalyExclusion::ETrail State, const FString& Key)
	{
		if (AnomalyExclusion::CombineTrail(Best, State) != Best)
		{
			Best = State;
			OutEventKey = Key;
		}
	};
	TSet<FString> Seen;
	auto Scan = [&](const TArray<FAnomalyCaptureAsyncState::FStuckTrail>& List)
	{
		for (const FAnomalyCaptureAsyncState::FStuckTrail& Trail : List)
		{
			if (Trail.Fire.Id != PartnerId)
			{
				continue;
			}
			Seen.Add(Trail.Key);
			Consider(AnomalyExclusion::ClassifyTrail(Trail.Window, LabelTailOf(Trail.Key)), Trail.Key);
		}
	};
	Scan(Async->Trails);
	Scan(Async->CarriedTrails);
	for (const FAutoLiveFireInfo& Tail : Async->CarriedTailFires)
	{
		if (Tail.Id != PartnerId)
		{
			continue;
		}
		const FString Key = StuckMipEventKey(Tail.Id, Tail.StartFrame);
		if (Seen.Contains(Key))
		{
			continue;
		}
		Seen.Add(Key);
		AnomalyExclusion::FTrailFacts NoTrail;
		NoTrail.bLabelTail = LabelTailOf(Key);
		Consider(AnomalyExclusion::ClassifyTrail(NoTrail), Key);
	}
	if (AnomalyExclusion::RetainedLiveFireOwesFrames(PartnerFamily))
	{
		if (const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
		{
			for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
			{
				if (F.Id != PartnerId)
				{
					continue;
				}
				const FString Key = StuckMipEventKey(F.Id, F.StartFrame);
				if (Seen.Contains(Key))
				{
					continue;
				}
				Seen.Add(Key);
				Consider(AnomalyExclusion::EmitterTrail(true), Key);
			}
		}
	}
	for (const FString& Key : PendingKeys)
	{
		if (Seen.Contains(Key))
		{
			continue;
		}
		Consider(AnomalyExclusion::EmitterTrail(true), Key);
	}
	return (uint8)Best;
}

void UAnomalyCaptureSubsystem::RegisterExclusionTrailProvider()
{
	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	if (!Injector)
	{
		return;
	}
	TWeakObjectPtr<UAnomalyCaptureSubsystem> WeakSelf(this);
	Injector->SetTrailProvider([WeakSelf](FName PartnerId, FString& OutEventKey) -> AnomalyExclusion::ETrail
	{
		if (const UAnomalyCaptureSubsystem* Self = WeakSelf.Get())
		{
			return (AnomalyExclusion::ETrail)Self->QueryExclusionTrail(PartnerId, OutEventKey);
		}
		return AnomalyExclusion::ETrail::None;
	});
}

void UAnomalyCaptureSubsystem::ClearExclusionTrailProvider()
{
	UWorld* World = GetWorld();
	if (UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr)
	{
		Injector->ClearTrailProvider();
	}
}

void UAnomalyCaptureSubsystem::NoteTexCorruptM52Overlap(const AnomalyLabel::FCaptureSnapshot& Snap)
{
	static const FName M52Name(ANSI_TO_TCHAR(AnomalyExclusion::M52Id));
	TArray<AnomalyExclusion::FFrameEntry, TInlineAllocator<8>> Entries;
	auto FamilyOfId = [](const FName& Id)
	{
		if (Id == M52Name)
		{
			return AnomalyExclusion::EFamily::M52;
		}
		return AnomalyTexCorrupt::IsTexCorruptId(Id) ? AnomalyExclusion::EFamily::M53 : AnomalyExclusion::EFamily::Other;
	};
	for (int32 i = 0; i < Snap.Fires.Num(); ++i)
	{
		const AnomalyLabelSync::EEntryEmit Mode = Snap.EntryEmit.IsValidIndex(i)
			? (AnomalyLabelSync::EEntryEmit)Snap.EntryEmit[i] : AnomalyLabelSync::EEntryEmit::Normal;
		if (Mode == AnomalyLabelSync::EEntryEmit::Suppress)
		{
			continue;
		}
		AnomalyExclusion::FFrameEntry& E = Entries.AddDefaulted_GetRef();
		E.Family = FamilyOfId(Snap.Fires[i].Id);
		E.bLabelled = Mode == AnomalyLabelSync::EEntryEmit::Normal && AnomalyLabel::IsSnapshotEntryLabelled(Snap, i);
		E.bTransition = Mode == AnomalyLabelSync::EEntryEmit::TransitionOnly
			|| (Snap.EntryTransition.IsValidIndex(i) && Snap.EntryTransition[i] != 0);
	}
	for (const FAutoLiveFireInfo& T : Snap.TransitionFires)
	{
		AnomalyExclusion::FFrameEntry& E = Entries.AddDefaulted_GetRef();
		E.Family = FamilyOfId(T.Id);
		E.bTransition = true;
	}
	if (AnomalyExclusion::IsCoEntryFrame(Entries.GetData(), Entries.Num()))
	{
		++TexCorruptM52OverlapFrames;
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(m53): M52-M53 OVERLAP si=%d - this captured frame carries a stuck_low_mip entry (labelled or ")
			TEXT("transition) AND a uv_corruption / normal_corruption entry (labelled or not). The exclusion keeps each ")
			TEXT("family out until the other's last labelled and transition frames are emitted, so outside a partner ")
			TEXT("admitted after restore_unresolved this is impossible; counted in run_summary.texcorrupt_m52_overlap_frames."),
			Snap.SessionIndex);
	}
}

void UAnomalyCaptureSubsystem::LogTexCorruptCostLine()
{
	if (!AnomalyBenchGate::IsEnabled() || !IsTexCorruptWarmWanted())
	{
		return;
	}
	UE_LOG(LogAnomalyCapture, Log, TEXT("TEXCORRUPT-COST si=%d gfc=%llu gpu_ms=%.3f gt_ms=%.3f"),
		SessionFrameIndex, (unsigned long long)GFrameCounter, FPlatformTime::ToMilliseconds(GGPUFrameTime),
		FPlatformTime::ToMilliseconds(GGameThreadTime));
}

void UAnomalyCaptureSubsystem::ApplyCarriedTrailOwnership(bool bOn)
{
	if (!Async.IsValid())
	{
		return;
	}
	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	if (!Injector)
	{
		return;
	}
	for (FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->CarriedTrails)
	{
		if (!bOn)
		{
			Injector->SetActorReserved(Trail.Fire.TargetActor.Get(), false);
			Injector->SetAnomalyRefusal(Trail.Fire.Id, FString());
			Trail.Own = AnomalyStuckMipWindow::FTrailOwnership();
			continue;
		}
		Injector->SetActorReserved(Trail.Fire.TargetActor.Get(), true);
		Injector->SetAnomalyRefusal(Trail.Fire.Id, FString::Printf(
			TEXT("restore_carried: event %s on '%s' ended its capture run before a render record showed every held texture ")
			TEXT("back at its baseline, so its ownership, target reservation and this refusal persist until a later ")
			TEXT("capture's record does"),
			*Trail.Key, *Trail.Fire.Target));
		AnomalyStuckMipWindow::OwnOnReserve(Trail.Own);
		AnomalyStuckMipWindow::OwnOnRefusal(Trail.Own);
		Trail.Own.bServiced = false;
	}
}

void UAnomalyCaptureSubsystem::ServiceTrailDetach(int32 TrailIndex, bool bQuiet)
{
	if (!Async.IsValid() || !Async->Trails.IsValidIndex(TrailIndex))
	{
		return;
	}
	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	FAnomalyCaptureAsyncState::FStuckTrail& Trail = Async->Trails[TrailIndex];
	const AActor* Target = Trail.Fire.TargetActor.Get();
	bool bOtherReserver = false;
	bool bOtherRefusalOwner = false;
	auto Scan = [&](const FAnomalyCaptureAsyncState::FStuckTrail& Other, bool bCarried)
	{
		if (&Other == &Trail || (!bCarried && !Other.Window.AttachedForProducts()))
		{
			return;
		}
		if (Other.Own.bReserved && Target && Other.Fire.TargetActor.Get() == Target)
		{
			bOtherReserver = true;
		}
		if (Other.Own.bOwnsRefusal && Other.Fire.Id == Trail.Fire.Id)
		{
			bOtherRefusalOwner = true;
		}
	};
	for (const FAnomalyCaptureAsyncState::FStuckTrail& Other : Async->Trails) { Scan(Other, false); }
	for (const FAnomalyCaptureAsyncState::FStuckTrail& Other : Async->CarriedTrails) { Scan(Other, true); }
	const bool bWasServiced = Trail.Own.bServiced;
	const AnomalyStuckMipWindow::FOwnershipRelease Release =
		AnomalyStuckMipWindow::OwnOnDetach(Trail.Own, bOtherReserver, bOtherRefusalOwner);
	if (bWasServiced)
	{
		return;
	}
	++Async->TrailDetaches;
	if (!bQuiet)
	{
		++Async->TrailDetachesAtNextFire;
	}
	if (Injector)
	{
		if (Release.bUnreserve)
		{
			Injector->SetActorReserved(Trail.Fire.TargetActor.Get(), false);
		}
		if (Release.bClearRefusal)
		{
			Injector->SetAnomalyRefusal(Trail.Fire.Id, FString());
		}
	}
	if (bQuiet && Async->ChangeStage.IsValid() && (!Auto || Auto->GetLiveFireCount() == 0))
	{
		Async->ChangeStage->EndEvents(TEXT("event_end"));
	}
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m52): RESTORE TRAIL DETACHED event=%s at si=%d (%s) closedAt=%d lastNoted=%d unreserved=%d ")
		TEXT("refusalCleared=%d - the event stopped carrying products (watch, target mask, m55 label) only now. Between its ")
		TEXT("closure and here every captured frame kept all three, so a late held or unknown receipt reopened it with ")
		TEXT("continuity instead of leaving frames without a mask or an m55 label."),
		*Trail.Key, Trail.Window.DetachedAtSI,
		bQuiet ? TEXT("every noted request processed") : TEXT("the next fire begins, before its hold can reach a frame"),
		Trail.Window.ClosedAtSI, Trail.Window.LastArmedSI, Release.bUnreserve ? 1 : 0, Release.bClearRefusal ? 1 : 0);
}

void UAnomalyCaptureSubsystem::DetachClosedTrailsForNextFire()
{
	if (!Async.IsValid() || !bRenderTruthRun)
	{
		return;
	}
	for (int32 i = 0; i < Async->Trails.Num(); ++i)
	{
		if (Async->Trails[i].Window.TryDetach(SessionFrameIndex, true))
		{
			ServiceTrailDetach(i, false);
		}
	}
}

void UAnomalyCaptureSubsystem::CarryAttachedTrails()
{
	if (!Async.IsValid())
	{
		return;
	}
	for (FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
	{
		if (!AnomalyStuckMipWindow::ShouldCarryAcrossRun(Trail.Window))
		{
			continue;
		}
		FAnomalyCaptureAsyncState::FStuckTrail Carried = Trail;
		Carried.RequestBySI.Reset();
		if (const int32* C = Async->ContaminatedFromSI.Find(Trail.Key))
		{
			Carried.ContamSI = *C;
		}
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(m52): RESTORE CARRIED event=%s target=%s - the run ended with this event still attached (%s). Its ")
			TEXT("texture set, target reservation and an m52 refusal are KEPT past the run boundary; the next capture run ")
			TEXT("re-attaches it and labels every frame whose render record still shows a held texture, until a record ")
			TEXT("shows baseline. Nothing is released by the run ending."),
			*Trail.Key, *Trail.Fire.Target, Trail.Window.bUnresolved ? TEXT("restore unresolved") : TEXT("trail open"));
		Async->CarriedTrails.Add(MoveTemp(Carried));
	}
}

void UAnomalyCaptureSubsystem::AdoptCarriedTrails()
{
	if (!Async.IsValid())
	{
		return;
	}
	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	TArray<FAnomalyCaptureAsyncState::FStuckTrail> Carried = MoveTemp(Async->CarriedTrails);
	Async->CarriedTrails.Reset();
	TSet<const UTexture2D*> Covered;
	for (FAnomalyCaptureAsyncState::FStuckTrail& Trail : Carried)
	{
		for (const FAnomalyRenderTruthTexture& T : Trail.Textures)
		{
			Covered.Add(T.Texture.Get());
		}
	}
	if (Injector)
	{
		TArray<FName> Ids;
		for (const FAnomalyCatalogEntry& Entry : Injector->GetAnomalyCatalog())
		{
			if (Injector->DoesAnomalyUseRenderTruth(Entry.Id))
			{
				Ids.Add(Entry.Id);
			}
		}
		for (const FName& Id : Ids)
		{
			TArray<FAnomalyRenderTruthTexture> Restoring;
			if (!Injector->GetAnomalyRestoringTextures(Id, Restoring))
			{
				continue;
			}
			TMap<FString, TArray<FAnomalyRenderTruthTexture>> ByOwner;
			for (const FAnomalyRenderTruthTexture& R : Restoring)
			{
				if (!Covered.Contains(R.Texture.Get()))
				{
					ByOwner.FindOrAdd(R.OwnerName).Add(R);
				}
			}
			uint64 OrphanIndex = 0;
			for (TPair<FString, TArray<FAnomalyRenderTruthTexture>>& KV : ByOwner)
			{
				FAnomalyCaptureAsyncState::FStuckTrail Orphan;
				Orphan.Fire.Id = Id;
				Orphan.Fire.Target = KV.Key;
				Orphan.Fire.TargetActor = KV.Value[0].Owner;
				Orphan.Fire.StartFrame = GFrameCounter + (++OrphanIndex) * 1000000000ull;
				Orphan.Key = StuckMipEventKey(Id, Orphan.Fire.StartFrame);
				Orphan.Textures = KV.Value;
				Orphan.Window.Open(0, StuckMipSettleTailFrames, StuckMipTrailTimeoutFrames);
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m52): RESTORE INHERITED (orphan) %s target=%s textures=%d - a hold was reverted OUTSIDE a ")
					TEXT("render-truth capture (for example by this run's clean-slate revert) and its textures are still ")
					TEXT("restoring. The run adopts it as a trailing event so its still-blurred frames are LABELLED."),
					*Orphan.Key, *KV.Key, KV.Value.Num());
				Carried.Add(MoveTemp(Orphan));
			}
		}
	}
	for (FAnomalyCaptureAsyncState::FStuckTrail& Trail : Carried)
	{
		Trail.Window.RebaseForNewRun(0);
		Trail.RequestBySI.Reset();
		Trail.ReopensHandled = 0;
		Trail.ReopensAfterDetachHandled = 0;
		Trail.bClosedLogged = false;
		Trail.Own = AnomalyStuckMipWindow::FTrailOwnership();
		if (Trail.ContamSI >= 0)
		{
			Async->ContaminatedFromSI.Add(Trail.Key, 0);
			Trail.ContamSI = 0;
		}
		if (Injector)
		{
			Injector->SetActorReserved(Trail.Fire.TargetActor.Get(), true);
			Injector->SetAnomalyRefusal(Trail.Fire.Id, FString::Printf(
				TEXT("restore_inherited: event %s on '%s' is still restoring from before this run; m52 fires are refused and ")
				TEXT("the target is reserved until a render record shows every held texture back at its baseline"),
				*Trail.Key, *Trail.Fire.Target));
			AnomalyStuckMipWindow::OwnOnReserve(Trail.Own);
			AnomalyStuckMipWindow::OwnOnRefusal(Trail.Own);
		}
		++Async->RestoreInheritedAtStart;
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(m52): RESTORE INHERITED event=%s target=%s textures=%d unresolved=%d - re-attached at the start of ")
			TEXT("this run in its session-index space. Every frame whose render record shows a held texture is labelled ")
			TEXT("for it; it closes only on %d consecutive settled baseline records."),
			*Trail.Key, *Trail.Fire.Target, Trail.Textures.Num(), Trail.Window.bUnresolved ? 1 : 0,
			AnomalyStuckMipWindow::ConfirmFrames);
		Async->Trails.Add(MoveTemp(Trail));
	}
}

void UAnomalyCaptureSubsystem::HandleTrailReopens()
{
	if (!Async.IsValid())
	{
		return;
	}
	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	const UAnomalyAutoInjectorSubsystem* ReopenAuto = ResolveAuto();
	for (FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
	{
		if (Trail.Window.Reopens <= Trail.ReopensHandled)
		{
			continue;
		}
		Trail.ReopensHandled = Trail.Window.Reopens;
		const bool bAfterDetach = Trail.Window.ReopensAfterDetach > Trail.ReopensAfterDetachHandled;
		Trail.ReopensAfterDetachHandled = Trail.Window.ReopensAfterDetach;
		Trail.bClosedLogged = false;
		if (bAfterDetach && ReopenAuto)
		{
			bool bNewFireOnTarget = false;
			for (const FAutoLiveFireInfo& F : ReopenAuto->GetLiveFires())
			{
				if (F.TargetActor.Get() == Trail.Fire.TargetActor.Get()
					&& !(F.Id == Trail.Fire.Id && F.StartFrame == Trail.Fire.StartFrame))
				{
					bNewFireOnTarget = true;
				}
			}
			if (bNewFireOnTarget)
			{
				Trail.Window.bClosed = true;
				Trail.Window.bDetached = true;
				++Async->CrossTalkSuppressed;
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m52): REOPEN SUPPRESSED event=%s at si=%d - a held or unknown receipt reached this event AFTER it ")
					TEXT("detached, while a NEW fire is live on the same target, so the reading cannot be told apart from the new ")
					TEXT("hold. The old event stays closed; the new event labels its own frames. Counted in ")
					TEXT("run_summary.stuck_mip_reopen_crosstalk_suppressed."),
					*Trail.Key, Trail.Window.LastReopenSI);
				continue;
			}
		}
		++Async->TrailReopens;
		if (bAfterDetach)
		{
			++Async->ReopensAfterDetach;
		}
		else
		{
			++Async->ReopensInGrace;
		}
		const int32 LastBefore = Trail.Window.LastArmedSI;
		TArray<TPair<int32, uint64>> Unwatched;
		for (const TPair<uint64, AnomalyLabel::FCaptureSnapshot>& KV : Async->PendingSnapshots)
		{
			const AnomalyLabel::FCaptureSnapshot& S = KV.Value;
			if (S.SessionIndex <= LastBefore)
			{
				continue;
			}
			const bool bHas = S.Fires.ContainsByPredicate([&Trail](const FAutoLiveFireInfo& F)
			{
				return F.Id == Trail.Fire.Id && F.StartFrame == Trail.Fire.StartFrame;
			});
			if (!bHas)
			{
				Unwatched.Add(TPair<int32, uint64>(S.SessionIndex, KV.Key));
			}
		}
		Unwatched.Sort([](const TPair<int32, uint64>& A, const TPair<int32, uint64>& B) { return A.Key < B.Key; });
		TSet<int32> Relabelled;
		for (const TPair<int32, uint64>& U : Unwatched)
		{
			AnomalyLabel::FCaptureSnapshot* S = Async->PendingSnapshots.Find(U.Value);
			if (!S)
			{
				continue;
			}
			const int32 Before = S->Fires.Num();
			S->Fires.Add(Trail.Fire);
			S->Trailing.SetNumZeroed(Before);
			S->Trailing.Add(1);
			S->RenderSettled.SetNumZeroed(Before + 1);
			S->FirePos.SetNumZeroed(Before);
			const AActor* TA = Trail.Fire.TargetActor.Get();
			S->FirePos.Add(TA ? TA->GetActorLocation() : FVector::ZeroVector);
			S->FireGeometry.SetNum(Before);
			S->FireGeometry.Add(AnomalyLabel::FreezeFireGeometry(Trail.Fire));
			FreezeEventAnchor(Trail.Fire);
			if (S->MaskValues.Num() == Before)
			{
				S->MaskValues.Add(0);
			}
			Trail.RequestBySI.Add(U.Key, U.Value);
			Trail.Window.NoteArmed(U.Key);
			Async->RenderResultBySI.Remove(U.Key);
			Async->ProductsUnrecoverableSI.Add(U.Key);
			++Async->ReopenUnrecoverableFrames;
			Relabelled.Add(U.Key);
		}
		int32 WrittenUnwatched = 0;
		for (int32 s = LastBefore + 1; s < SessionFrameIndex; ++s)
		{
			if (!Relabelled.Contains(s))
			{
				++WrittenUnwatched;
			}
		}
		Async->UnwatchedAfterClose += WrittenUnwatched;
		if (Injector)
		{
			Injector->SetActorReserved(Trail.Fire.TargetActor.Get(), true);
			Injector->SetAnomalyRefusal(Trail.Fire.Id, FString::Printf(
				TEXT("restore_reopened: event %s on '%s' read a held or unknown render record at or after its closure"),
				*Trail.Key, *Trail.Fire.Target));
		}
		AnomalyStuckMipWindow::OwnOnReopen(Trail.Own);
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(m52): RESTORE TRAIL REOPENED event=%s at si=%d - a HELD or UNKNOWN record arrived at or after the ")
			TEXT("closure (reopen #%d, %s). The event is attached again. %s %d not-yet-written frame(s) armed without it are ")
			TEXT("re-labelled for it as UNKNOWN (labelled) and flagged stuck_mip.products_unrecoverable = 1, because their ")
			TEXT("target mask and m55 observation were issued without the event; %d frame(s) already written in that span ")
			TEXT("could not be re-labelled (run_summary.stuck_mip_unwatched_after_close). m52 is refused and the target ")
			TEXT("reserved again; this trail OWNS both and releases them when it detaches."),
			*Trail.Key, Trail.Window.LastReopenSI, Trail.Window.Reopens,
			bAfterDetach ? TEXT("AFTER it detached") : TEXT("inside its grace, before it detached"),
			bAfterDetach ? TEXT("Frames armed after the detach lack its products:")
				: TEXT("Every frame since the closure still carried its watch, target mask and m55 label, so continuity holds;"),
			Relabelled.Num(), WrittenUnwatched);
	}
}

void UAnomalyCaptureSubsystem::ResolveTrailGaps(bool bForceAll)
{
	if (!Async.IsValid())
	{
		return;
	}
	for (FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
	{
		if (!Trail.Window.bOpen)
		{
			continue;
		}
		int32 Guard = 0;
		while (Trail.Window.HasPendingHead() && Guard++ < AnomalyStuckMipWindow::CursorCapacity)
		{
			const int32 Head = Trail.Window.NextSI;
			const uint64* Req = Trail.RequestBySI.Find(Head);
			const bool bTerminal = !Req || !Async->PendingSnapshots.Contains(*Req);
			if (!bForceAll && !bTerminal)
			{
				break;
			}
			if (!Trail.Window.MarkMissing(Head))
			{
				break;
			}
			++Async->TrailMissingFrames;
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m52): TRAIL GAP event=%s si=%d (%s) - no render record will arrive for this request. It is ")
				TEXT("UNKNOWN: labelled if its frame exists, and it breaks the confirmation run, so an unresolved gap never ")
				TEXT("counts toward closing the event."),
				*Trail.Key, Head, bForceAll ? TEXT("forced at run end") : TEXT("request no longer pending"));
		}
		for (auto It = Trail.RequestBySI.CreateIterator(); It; ++It)
		{
			if (It->Key < Trail.Window.NextSI - AnomalyStuckMipWindow::CursorCapacity)
			{
				It.RemoveCurrent();
			}
		}
	}
	HandleTrailReopens();
}

bool UAnomalyCaptureSubsystem::ResolvePendingMembership(int32 SessionIndex)
{
	if (!Async.IsValid())
	{
		return true;
	}
	TMap<FString, FAnomalyCaptureAsyncState::FRenderEventResult>* Results = Async->RenderResultBySI.Find(SessionIndex);
	if (!Results)
	{
		return true;
	}
	bool bAll = true;
	for (TPair<FString, FAnomalyCaptureAsyncState::FRenderEventResult>& KV : *Results)
	{
		FAnomalyCaptureAsyncState::FRenderEventResult& R = KV.Value;
		if (!R.bOrderPending)
		{
			continue;
		}
		const FAnomalyCaptureAsyncState::FStuckTrail* Trail = Async->FindTrail(KV.Key);
		AnomalyStuckMipWindow::EMembership M = AnomalyStuckMipWindow::EMembership::Unknown;
		if (!Trail)
		{
			R.Membership = AnomalyStuckMipWindow::EMembership::Unknown;
			R.bOrderPending = false;
		}
		else if (Trail->Window.TryGetMembership(SessionIndex, M))
		{
			R.Membership = M;
			R.bOrderPending = false;
		}
		else if (!Trail->Window.IsOrderPending(SessionIndex))
		{
			R.Membership = AnomalyStuckMipWindow::EMembership::Unknown;
			R.bOrderPending = false;
		}
		else
		{
			bAll = false;
		}
	}
	return bAll;
}

bool UAnomalyCaptureSubsystem::IsRenderOrderPending(int32 SessionIndex)
{
	return !ResolvePendingMembership(SessionIndex);
}

void UAnomalyCaptureSubsystem::ServiceStuckMipTrails()
{
	if (!Async.IsValid())
	{
		return;
	}
	UWorld* World = GetWorld();
	UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();

	if (Injector)
	{
		for (const FAnomalyCatalogEntry& Entry : Injector->GetAnomalyCatalog())
		{
			if (!Injector->DoesAnomalyUseRenderTruth(Entry.Id))
			{
				continue;
			}
			FString Reason;
			if (!Injector->ConsumeAnomalyContamination(Entry.Id, Reason))
			{
				continue;
			}
			FString Key;
			if (Auto)
			{
				for (const FAutoLiveFireInfo& F : Auto->GetLiveFires())
				{
					if (F.Id == Entry.Id)
					{
						Key = StuckMipEventKey(F.Id, F.StartFrame);
					}
				}
			}
			if (Key.IsEmpty())
			{
				for (const FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
				{
					if (Trail.Fire.Id == Entry.Id && Trail.Window.StillAttached())
					{
						Key = Trail.Key;
					}
				}
			}
			const int32 FromSI = FMath::Max(0, SessionFrameIndex - 1);
			if (!Key.IsEmpty() && !Async->ContaminatedFromSI.Contains(Key))
			{
				Async->ContaminatedFromSI.Add(Key, FromSI);
			}
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m52): HOLD CONTAMINATED event=%s from si=%d - %s. The hold was reverted immediately; every ")
				TEXT("labelled frame of this event from si=%d until its render record shows baseline carries ")
				TEXT("stuck_mip.contaminated = 1."),
				Key.IsEmpty() ? TEXT("(no live event)") : *Key, FromSI, *Reason, FromSI);
		}
	}

	for (int32 TrailIndex = 0; TrailIndex < Async->Trails.Num(); ++TrailIndex)
	{
		FAnomalyCaptureAsyncState::FStuckTrail& Trail = Async->Trails[TrailIndex];
		if (!Trail.Window.bOpen)
		{
			continue;
		}
		if (Trail.Window.TickHeadWait())
		{
			const int32 Head = Trail.Window.NextSI;
			if (Trail.Window.MarkMissing(Head))
			{
				++Async->TrailMissingFrames;
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m52): TRAIL GAP event=%s si=%d - its render record did not arrive within %d ticks while later ")
					TEXT("frames did. It is declared LOST: UNKNOWN (labelled if the frame ever lands) and never a clean ")
					TEXT("confirmation."),
					*Trail.Key, Head, AnomalyStuckMipWindow::GapAgeTicks);
			}
		}
		if (Trail.Window.bClosed)
		{
			if (!Trail.bClosedLogged)
			{
				Trail.bClosedLogged = true;
				++Async->TrailsClosed;
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("Capture(m52): RESTORE TRAIL CLOSED event=%s at si=%d - trailing frames held=%d unknown=%d missing=%d ")
					TEXT("settleTail=%d unsettledBaseline=%d%s%s. The render record showed every held texture back at its ")
					TEXT("baseline on %d consecutive captured frames armed with no stream operation pending and the streamer ")
					TEXT("fence past, in capture order, through the fence si=%d; the next burst is released. The event keeps ")
					TEXT("its watch, target mask and m55 label on every frame until it DETACHES (every noted request processed, ")
					TEXT("or the next fire begins), so a late receipt can still reopen it with continuity."),
					*Trail.Key, Trail.Window.ClosedAtSI, Trail.Window.HeldFrames, Trail.Window.UnknownFrames,
					Trail.Window.MissingFrames, Trail.Window.TailFrames, Trail.Window.UnsettledBaselineFrames,
					Trail.Window.bUnresolved ? TEXT(" (LATE: this trail was already marked restore unresolved)") : TEXT(""),
					Trail.Window.bInherited ? TEXT(" (INHERITED from before this run)") : TEXT(""),
					AnomalyStuckMipWindow::ConfirmFrames, Trail.Window.ClosedAtSI);
			}
			if (Trail.Window.TryDetach(SessionFrameIndex, false))
			{
				ServiceTrailDetach(TrailIndex, true);
			}
			continue;
		}
		if (Trail.Window.ShouldTimeout(SessionFrameIndex))
		{
			Trail.Window.bUnresolved = true;
			++Async->RestoreUnresolved;
			if (Injector)
			{
				Injector->SetAnomalyRefusal(Trail.Fire.Id, FString::Printf(
					TEXT("restore_unresolved: event %s on '%s' did not show every held texture back at its baseline in %d ")
					TEXT("captured frames, so a further hold could not be told apart from this one"),
					*Trail.Key, *Trail.Fire.Target, StuckMipTrailTimeoutFrames));
				Injector->SetActorReserved(Trail.Fire.TargetActor.Get(), true);
				AnomalyStuckMipWindow::OwnOnRefusal(Trail.Own);
				AnomalyStuckMipWindow::OwnOnReserve(Trail.Own);
				Trail.Own.bServiced = false;
			}
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m52): RESTORE UNRESOLVED event=%s target=%s after %d captured frame(s). The run is NOT ")
				TEXT("stopped and NOTHING is labelled clean by this: the trail stays attached, so every frame whose render ")
				TEXT("record still shows a held texture keeps its label and mask. Further %s fires are REFUSED and no anomaly ")
				TEXT("may fire on this target while the trail is attached, across run boundaries too. Counted in ")
				TEXT("run_summary.stuck_mip_restore_unresolved."),
				*Trail.Key, *Trail.Fire.Target, StuckMipTrailTimeoutFrames, *Trail.Fire.Id.ToString());
		}
	}

	TArray<uint64> Drop;
	for (TPair<uint64, FAnomalyCaptureAsyncState::FDeferredMask>& KV : Async->DeferredMasks)
	{
		if (AnomalyStuckMipWindow::DeferredMaskExpired(++KV.Value.AgeTicks))
		{
			Drop.Add(KV.Key);
		}
	}
	for (uint64 Id : Drop)
	{
		if (const int32* DroppedSi = TargetMaskPendingSessionIndex.Find(Id))
		{
			TargetMaskOutcome.Add(*DroppedSi, FTargetMaskOutcome{ (uint8)AnomalyLabel::EAnomalyMaskState::Unmeasured, {} });
			++TargetMaskUnavailable;
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m52): TARGET MASK DROPPED for session_index %d - its frame's render record never became final ")
				TEXT("within %d ticks, so the mask cannot be filtered to the labelled window and is not delivered; the row ")
				TEXT("reads mask_state unmeasured and the held mask payload is released."),
				*DroppedSi, AnomalyStuckMipWindow::DeferredMaskMaxAgeTicks);
		}
		Async->DeferredMasks.Remove(Id);
		TargetMaskPendingSessionIndex.Remove(Id);
		TargetMaskPendingTags.Remove(Id);
		TargetMaskPendingTagEvent.Remove(Id);
		Async->MaskGatedTags.Remove(Id);
		++Async->MaskDeferredDropped;
	}
	for (FAnomalyCaptureAsyncState::FQueuedObserve& Q : Async->ObserveQueue)
	{
		++Q.AgeTicks;
	}
	if (Async->ObserveQueue.Num() > 0)
	{
		FlushObserveQueue(false);
	}
}

void UAnomalyCaptureSubsystem::ComputeRenderMembership(const FAnomalyCapturedFrame& Frame, const AnomalyLabel::FCaptureSnapshot& Snap)
{
	if (!Async.IsValid())
	{
		return;
	}
	if (TMap<FString, FAnomalyCaptureAsyncState::FRenderEventResult>* Existing = Async->RenderResultBySI.Find(Snap.SessionIndex))
	{
		for (TPair<FString, FAnomalyCaptureAsyncState::FRenderEventResult>& KV : *Existing)
		{
			AnomalyStuckMipWindow::FFrameAuthority A;
			A.bHasResult = true;
			A.bOrderPending = KV.Value.bOrderPending;
			if (KV.Value.bForced && !KV.Value.bLateReceiptSeen && !AnomalyStuckMipWindow::AcceptsLateReceipt(A))
			{
				KV.Value.bLateReceiptSeen = true;
				if (++Async->LateReceiptAfterForce <= 8)
				{
					UE_LOG(LogAnomalyCapture, Warning,
						TEXT("Capture(m52): LATE RECEIPT AFTER FORCED UNKNOWN event=%s si=%d - this frame's m55 observation was ")
						TEXT("already submitted as LABELLED at the hard bound, and that terminal UNKNOWN is the frame's single ")
						TEXT("authority: the late render record does NOT change its label or mask, so label, mask and m55 agree. ")
						TEXT("Counted in run_summary.stuck_mip_late_receipt_after_force."),
						*KV.Key, Snap.SessionIndex);
				}
			}
		}
		ResolvePendingMembership(Snap.SessionIndex);
		return;
	}
	TMap<FString, FAnomalyCaptureAsyncState::FRenderEventResult> Results;
	bool bAny = false;
	bool bReplacedThisFrame = false;
	for (int32 i = 0; i < Snap.Fires.Num(); ++i)
	{
		const FAutoLiveFireInfo& F = Snap.Fires[i];
		if (!IsRenderTruthFire(F))
		{
			continue;
		}
		bAny = true;
		const FString Key = StuckMipEventKey(F.Id, F.StartFrame);
		if (Results.Contains(Key))
		{
			continue;
		}
		FAnomalyCaptureAsyncState::FRenderEventResult R;
		R.bTrailing = Snap.Trailing.IsValidIndex(i) && Snap.Trailing[i] != 0;
		R.bRecord = Frame.bRenderRecord;
		const bool bSettled = Snap.RenderSettled.IsValidIndex(i) && Snap.RenderSettled[i] != 0;
		TArray<AnomalyStuckMipWindow::ETexState> States;
		for (int32 j = 0; j < Snap.RenderWatch.Num(); ++j)
		{
			const AnomalyLabel::FCaptureSnapshot::FRenderTruthWatch& W = Snap.RenderWatch[j];
			if (W.Id != F.Id || W.StartFrame != F.StartFrame)
			{
				continue;
			}
			FAnomalyCaptureAsyncState::FRenderTexDetail D;
			D.Name = W.TextureName;
			D.Baseline = W.Baseline;
			D.HeldLevel = W.HeldLevel;
			const bool bSampled = Frame.bRenderRecord && Frame.RenderMips.IsValidIndex(j);
			if (bSampled)
			{
				D.Sample = Frame.RenderMips[j];
			}
			const bool bKnown = bSampled && D.Sample.Status == EAnomalyRenderMipStatus::Ok;
			const FString BindKey = Key + TEXT("|") + W.TextureName;
			uint64 Bound = W.BaselineResourceId != 0 ? W.BaselineResourceId : Async->BoundResource.FindRef(BindKey);
			if (Bound == 0 && bKnown && D.Sample.ResourceId != 0)
			{
				Async->BoundResource.Add(BindKey, D.Sample.ResourceId);
				Bound = D.Sample.ResourceId;
			}
			bool bReplaced = false;
			States.Add(AnomalyStuckMipWindow::ClassifyTextureSample(D.Sample.Resident, D.Baseline, bKnown, Bound,
				D.Sample.ResourceId, &bReplaced));
			D.Level = AnomalyStuckMipWindow::ClassifyLevel(States.Last(), D.Sample.Resident, D.Baseline, D.HeldLevel);
			D.bReplaced = bReplaced;
			if (bReplaced)
			{
				bReplacedThisFrame = true;
				if (!Async->ReplacedLogged.Contains(BindKey))
				{
					Async->ReplacedLogged.Add(BindKey);
					UE_LOG(LogAnomalyCapture, Warning,
						TEXT("Capture(m52): RENDER RESOURCE REPLACED event=%s texture=%s si=%d - the texture's render resource ")
						TEXT("changed identity mid-event (bound 0x%llx, now 0x%llx), so its resident count can no longer be ")
						TEXT("compared with the baseline taken on the old resource. Every such frame is UNKNOWN and LABELLED; ")
						TEXT("counted in run_summary.stuck_mip_resource_replaced_frames."),
						*Key, *W.TextureName, Snap.SessionIndex, (unsigned long long)Bound,
						(unsigned long long)D.Sample.ResourceId);
				}
			}
			R.Textures.Add(D);
		}
		R.bWatchMissing = States.Num() == 0;
		R.Verdict = AnomalyStuckMipWindow::Combine(States.GetData(), States.Num());
		{
			TArray<AnomalyStuckMipWindow::ELevel> Levels;
			Levels.Reserve(R.Textures.Num());
			for (const FAnomalyCaptureAsyncState::FRenderTexDetail& TD : R.Textures)
			{
				Levels.Add(TD.Level);
			}
			AnomalyStuckMipWindow::ClassifyHeldSetState(R.Held, Levels.GetData(), Levels.Num());
			R.bPartial = R.Held.Set == AnomalyStuckMipWindow::EHeldSet::Partial;
		}
		if (!Frame.bRenderRecord || R.bWatchMissing)
		{
			++Async->RenderRecordMissingFrames;
		}
		FAnomalyCaptureAsyncState::FStuckTrail* Trail = R.bTrailing ? Async->FindTrail(Key) : nullptr;
		if (Trail)
		{
			if (!Trail->Window.Receive(Snap.SessionIndex, R.Verdict, bSettled) && Snap.SessionIndex < Trail->Window.NextSI)
			{
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("Capture(m52): LATE RECEIPT event=%s si=%d - the cursor had already declared this request missing; ")
					TEXT("the frame keeps the UNKNOWN membership the cursor recorded for it."),
					*Key, Snap.SessionIndex);
			}
			AnomalyStuckMipWindow::EMembership M = AnomalyStuckMipWindow::EMembership::Unknown;
			if (Trail->Window.TryGetMembership(Snap.SessionIndex, M))
			{
				R.Membership = M;
			}
			else if (Trail->Window.IsOrderPending(Snap.SessionIndex))
			{
				R.bOrderPending = true;
			}
			else
			{
				R.Membership = AnomalyStuckMipWindow::EMembership::Unknown;
			}
		}
		else
		{
			R.Membership = AnomalyStuckMipWindow::LiveMembership(R.Verdict);
		}
		Results.Add(Key, MoveTemp(R));
	}
	if (bReplacedThisFrame)
	{
		++Async->ResourceReplacedFrames;
	}
	if (bAny)
	{
		Async->RenderResultBySI.Add(Snap.SessionIndex, MoveTemp(Results));
	}
	HandleTrailReopens();
}

static void AdoptCarriedLabelSync(FAnomalyCaptureAsyncState& A);
static void CarryLabelSyncAcrossRun(FAnomalyCaptureAsyncState& A, int32 LastSI);

void UAnomalyCaptureSubsystem::ResolveLabelSyncForRun()
{
	if (!Async.IsValid())
	{
		return;
	}
	Async->ResetLabelSync();
	UWorld* World = GetWorld();
	int32 CvarValue = -1;
	if (IConsoleVariable* AaVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.AntiAliasingMethod")))
	{
		CvarValue = AaVar->GetInt();
	}
	Async->LabelAaMethod = World ? (int32)GetDefaultAntiAliasingMethod(AnomalyEngineCompat::WorldFeatureLevel(World)) : CvarValue;
	Async->bLabelTemporalAa = AnomalyLabelSync::IsTemporalMethod(Async->LabelAaMethod);
	Async->LabelOnCvar = GLabelTransitionOnFrames.GetValueOnGameThread();
	Async->LabelOffCvar = GLabelTransitionOffFrames.GetValueOnGameThread();
	Async->LabelHideCvar = GLabelTransitionHideFrames.GetValueOnGameThread();
	RefreshLabelTemporalState(nullptr);
	Async->LabelOnFrames = AnomalyLabelSync::ResolveTransitionFrames(Async->LabelOnCvar,
		AnomalyLabelSync::DefaultOnFramesTemporal, Async->bLabelTemporalAa);
	Async->LabelOffFrames = AnomalyLabelSync::ResolveTransitionFrames(Async->LabelOffCvar,
		AnomalyLabelSync::DefaultOffFramesTemporal, Async->bLabelTemporalAa);
	Async->LabelHideFrames = AnomalyLabelSync::ResolveTransitionFrames(Async->LabelHideCvar,
		AnomalyLabelSync::DefaultHideFramesTemporal, Async->bLabelTemporalAa);
	AdoptCarriedLabelSync(*Async);
	Async->bPieEndSettleActive = World && World->WorldType == EWorldType::PIE;
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("=== Capture(labelsync): PIE END SETTLE %s FOR THIS RUN - capture world type %s === In a Play-In-Editor capture ")
		TEXT("the first captured frame after each fire-window label run ends is written with transition_reason ")
		TEXT("pie_end_settle (unlabelled, unmasked, never a member, never an anti-aliasing excuse) and counted in ")
		TEXT("run_summary.pie_end_settle_frames; run_summary.pie_end_settle_active records this line's state. A staged or ")
		TEXT("packaged game world never carries it."),
		Async->bPieEndSettleActive ? TEXT("ON") : TEXT("OFF"),
		!World ? TEXT("none") : (World->WorldType == EWorldType::PIE ? TEXT("PIE")
			: (World->WorldType == EWorldType::Game ? TEXT("Game") : TEXT("other"))));
}

void UAnomalyCaptureSubsystem::RefreshLabelTemporalState(const FAnomalyCapturedFrame* Frame)
{
	if (!Async.IsValid()) { return; }
	UWorld* World = GetWorld();
	const int32 DefaultMethod = World ? (int32)GetDefaultAntiAliasingMethod(AnomalyEngineCompat::WorldFeatureLevel(World)) : -1;
	Async->bLabelTemporalAa |= AnomalyLabelSync::IsTemporalMethod(DefaultMethod);
	if (Frame)
	{
		Async->bLabelViewUnknown |= !Frame->bTemporalViewKnown
			|| Frame->TemporalAaMethod < 0 || Frame->TemporalAaMethod > AnomalyLabelSync::AaTsr;
		Async->bLabelUpscaler |= Frame->bTemporalUpscaler;
		if (Frame->bTemporalViewKnown && Frame->TemporalAaMethod >= 0 && Frame->TemporalAaMethod <= AnomalyLabelSync::AaTsr)
		{
			Async->LabelViewMethods |= 1u << Frame->TemporalAaMethod;
		}
		Async->bLabelTemporalAa |= AnomalyLabelSync::HasTemporalHistory(Frame->TemporalAaMethod,
			Frame->bTemporalViewKnown, Frame->bTemporalUpscaler);
		Async->LabelAaMethod = Frame->bTemporalViewKnown ? Frame->TemporalAaMethod : -1;
	}
	Async->LabelOnFrames = AnomalyLabelSync::ResolveTransitionFrames(Async->LabelOnCvar,
		AnomalyLabelSync::DefaultOnFramesTemporal, Async->bLabelTemporalAa);
	Async->LabelOffFrames = AnomalyLabelSync::ResolveTransitionFrames(Async->LabelOffCvar,
		AnomalyLabelSync::DefaultOffFramesTemporal, Async->bLabelTemporalAa);
	Async->LabelHideFrames = AnomalyLabelSync::ResolveTransitionFrames(Async->LabelHideCvar,
		AnomalyLabelSync::DefaultHideFramesTemporal, Async->bLabelTemporalAa);
	const FString Source = FString::Printf(TEXT("capture_view_methods=0x%x third_party_upscaler=%d unknown=%d default_method=%d feature_level=%d retained_temporal=%d"),
		Async->LabelViewMethods, Async->bLabelUpscaler ? 1 : 0, Async->bLabelViewUnknown ? 1 : 0,
		DefaultMethod, World ? (int32)AnomalyEngineCompat::WorldFeatureLevel(World) : -1, Async->bLabelTemporalAa ? 1 : 0);
	if (Source != Async->LabelTemporalSource)
	{
		Async->LabelTemporalSource = Source;
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("=== Capture(labelsync): EFFECTIVE FOR THIS RUN - anti-aliasing method %s (effective %d), temporal=%d; ")
			TEXT("transition frames on=%d off=%d hide=%d; label_temporal_source=%s; capture view re-evaluated every frame, ")
			TEXT("unknown is temporal, temporal evidence retained until run end ==="),
			UTF8_TO_TCHAR(AnomalyLabelSync::DescribeAaMethod(Async->LabelAaMethod)), Async->LabelAaMethod,
			Async->bLabelTemporalAa ? 1 : 0, Async->LabelOnFrames, Async->LabelOffFrames, Async->LabelHideFrames, *Source);
	}
}

static void CountEntryReasons(const AnomalyLabel::FCaptureSnapshot& Snap, int32* ReasonEntries, int32& UnlabelledActive)
{
	auto CountBits = [ReasonEntries](uint16 Bits)
	{
		for (int32 b = 0; b < AnomalyLabelSync::NumReasons; ++b)
		{
			if (Bits & (1 << b)) { ++ReasonEntries[b]; }
		}
	};
	for (int32 i = 0; i < Snap.Fires.Num(); ++i)
	{
		const AnomalyLabelSync::EEntryEmit Mode = Snap.EntryEmit.IsValidIndex(i)
			? (AnomalyLabelSync::EEntryEmit)Snap.EntryEmit[i] : AnomalyLabelSync::EEntryEmit::Normal;
		const uint16 Raw = Snap.EntryTransition.IsValidIndex(i) ? Snap.EntryTransition[i] : 0;
		if (Mode == AnomalyLabelSync::EEntryEmit::TransitionOnly)
		{
			CountBits(Raw != 0 ? AnomalyLabelSync::ReasonsOrLegacy(Raw) : AnomalyLabelSync::ReasonTemporal);
			continue;
		}
		if (Mode != AnomalyLabelSync::EEntryEmit::Normal)
		{
			continue;
		}
		CountBits(AnomalyLabelSync::ReasonsOrLegacy(Raw));
		if (!AnomalyLabel::IsSnapshotEntryLabelled(Snap, i))
		{
			++UnlabelledActive;
		}
	}
	for (int32 t = 0; t < Snap.TransitionFires.Num(); ++t)
	{
		CountBits(Snap.TransitionFireReasons.IsValidIndex(t) ? Snap.TransitionFireReasons[t] : AnomalyLabelSync::ReasonTemporal);
	}
}

static void CarryLabelSyncAcrossRun(FAnomalyCaptureAsyncState& A, int32 LastSI)
{
	A.CarriedTransitions.Reset();
	A.CarriedFireWindowTracks.Reset();
	A.CarriedHideTracks.Reset();
	for (const TPair<FString, AnomalyLabelSync::FEventTransitionTrack>& KV : A.TransitionTracks)
	{
		const FAnomalyCaptureAsyncState::FStuckTrail* Trail = A.FindTrail(KV.Key);
		const FAutoLiveFireInfo* Tail = Trail ? nullptr : A.CarriedTailFires.FindByPredicate([&KV](const FAutoLiveFireInfo& F)
		{
			return StuckMipEventKey(F.Id, F.StartFrame) == KV.Key;
		});
		const AnomalyLabelSync::ECarrySource Source = Trail
			? (Trail->Window.StillAttached() ? AnomalyLabelSync::ECarrySource::AttachedTrail : AnomalyLabelSync::ECarrySource::DetachedTrail)
			: (Tail ? AnomalyLabelSync::ECarrySource::CarriedTail : AnomalyLabelSync::ECarrySource::None);
		const AnomalyLabelSync::FCarryDecision D = AnomalyLabelSync::DecideRunEndCarry(KV.Value, LastSI, A.LabelOffFrames, Source);
		if (!D.bCarry)
		{
			continue;
		}
		FAnomalyCaptureAsyncState::FCarriedTransition C;
		C.Key = KV.Key;
		C.Fire = Trail ? Trail->Fire : *Tail;
		C.Track = AnomalyLabelSync::CarryTransitionTrack(KV.Value, LastSI);
		C.bDetachedTail = D.bDetachedTail;
		A.CarriedTransitions.Add(MoveTemp(C));
	}
	for (const TPair<FString, FAnomalyCaptureAsyncState::FFireWindowTrack>& KV : A.FireWindowTracks)
	{
		if (AnomalyLabelSync::ShouldCarryTransitionTrack(KV.Value.Track, LastSI, A.LabelOffFrames, false))
		{
			auto C = KV.Value;
			C.Track = AnomalyLabelSync::CarryTransitionTrack(KV.Value.Track, LastSI);
			A.CarriedFireWindowTracks.Add(KV.Key, MoveTemp(C));
		}
	}
	for (const TPair<FString, FAnomalyCaptureAsyncState::FHideTrack>& KV : A.HideTracks)
	{
		if (AnomalyLabelSync::ShouldCarryHideTrack(KV.Value.Track))
		{
			A.CarriedHideTracks.Add(KV.Key, KV.Value);
		}
	}
	if (A.CarriedTransitions.Num() > 0 || A.CarriedFireWindowTracks.Num() > 0 || A.CarriedHideTracks.Num() > 0)
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(labelsync): CARRY AT RUN END lastSI=%d - %d transition track(s) and %d hide track(s) still owe transition ")
			TEXT("frames. The next run adopts them rebased so its first frames continue the same history (the boundary is ")
			TEXT("treated as uninterrupted, which can only add flagged frames, never remove a label)."),
			LastSI, A.CarriedTransitions.Num() + A.CarriedFireWindowTracks.Num(), A.CarriedHideTracks.Num());
	}
}

static void AdoptCarriedLabelSync(FAnomalyCaptureAsyncState& A)
{
	for (FAnomalyCaptureAsyncState::FCarriedTransition& C : A.CarriedTransitions)
	{
		A.TransitionTracks.Add(C.Key, C.Track);
		++A.CarriedTransitionTracksIn;
		if (C.bDetachedTail)
		{
			A.CarriedTailFires.Add(C.Fire);
		}
	}
	for (const TPair<FString, FAnomalyCaptureAsyncState::FHideTrack>& KV : A.CarriedHideTracks)
	{
		A.HideTracks.Add(KV.Key, KV.Value);
		++A.CarriedHideTracksIn;
	}
	for (const TPair<FString, FAnomalyCaptureAsyncState::FFireWindowTrack>& KV : A.CarriedFireWindowTracks)
	{
		A.FireWindowTracks.Add(KV.Key, KV.Value);
		++A.CarriedTransitionTracksIn;
	}
	A.CarriedTransitions.Reset();
	A.CarriedFireWindowTracks.Reset();
	A.CarriedHideTracks.Reset();
}

static bool IsSettleSnap(const AnomalyLabel::FCaptureSnapshot& Snap)
{
	return AnomalyLabelSync::IsSettleRole((AnomalyLabelSync::EFrameRole)Snap.FrameRole);
}

static void NoteSettleOnTracks(FAnomalyCaptureAsyncState& A, const AnomalyLabel::FCaptureSnapshot& Snap)
{
	if (!IsSettleSnap(Snap)) { return; }
	for (TPair<FString, AnomalyLabelSync::FEventTransitionTrack>& KV : A.TransitionTracks) { KV.Value.NoteSettle(Snap.SessionIndex); }
	for (TPair<FString, FAnomalyCaptureAsyncState::FFireWindowTrack>& KV : A.FireWindowTracks) { KV.Value.Track.NoteSettle(Snap.SessionIndex); }
}

static void AddTransitionFire(AnomalyLabel::FCaptureSnapshot& Snap, FAutoLiveFireInfo&& Fire, uint16 Reason,
	const AnomalyLabel::FFrozenFireGeometry* Geometry = nullptr)
{
	while (Snap.TransitionFireReasons.Num() < Snap.TransitionFires.Num())
	{
		Snap.TransitionFireReasons.Add(AnomalyLabelSync::ReasonTemporal);
	}
	for (int32 i = 0; i < Snap.TransitionFires.Num(); ++i)
	{
		const FAutoLiveFireInfo& Existing = Snap.TransitionFires[i];
		if (Existing.Id == Fire.Id && Existing.StartFrame == Fire.StartFrame && Existing.Target == Fire.Target)
		{
			Snap.TransitionFireReasons[i] |= Reason;
			return;
		}
	}
	if (Geometry)
	{
		Snap.TransitionGeometry.SetNum(Snap.TransitionFires.Num());
		Snap.TransitionGeometry.Add(*Geometry);
	}
	Snap.TransitionFires.Add(MoveTemp(Fire));
	Snap.TransitionFireReasons.Add(Reason);
}

void UAnomalyCaptureSubsystem::StepFireWindowTransitions(AnomalyLabel::FCaptureSnapshot& Snap)
{
	if (!Async.IsValid() || Snap.bCaptureUnpaired) { return; }
	NoteSettleOnTracks(*Async, Snap);
	TSet<FString> Seen;
	for (int32 i = 0; i < Snap.Fires.Num(); ++i)
	{
		if (!Snap.FirePolicy.IsValidIndex(i)
			|| Snap.FirePolicy[i] != (uint8)AnomalyLabelSync::EAnnotationPolicy::FireWindow) { continue; }
		const FAutoLiveFireInfo& Fire = Snap.Fires[i];
		const FString Key = AnomalyLabel::EventId(Fire);
		Seen.Add(Key);
		auto& T = Async->FireWindowTracks.FindOrAdd(Key);
		T.Fire = Fire;
		if (Snap.FireGeometry.IsValidIndex(i)) { T.Geometry = Snap.FireGeometry[i]; }
		bool bOn = false, bOff = false;
		T.Track.Observe(Snap.SessionIndex, AnomalyLabel::IsSnapshotEntryLabelled(Snap, i),
			Async->LabelOnFrames, Async->LabelOffFrames, bOn, bOff, IsSettleSnap(Snap));
		if (bOn || bOff)
		{
			if (Snap.EntryTransition.Num() < Snap.Fires.Num()) { Snap.EntryTransition.SetNumZeroed(Snap.Fires.Num()); }
			Snap.EntryTransition[i] |= AnomalyLabelSync::ReasonTemporal;
			if (bOff && Snap.EntryEmit.IsValidIndex(i)) { Snap.EntryEmit[i] = (uint8)AnomalyLabelSync::EEntryEmit::TransitionOnly; }
		}
	}
	for (auto It = Async->FireWindowTracks.CreateIterator(); It; ++It)
	{
		if (Seen.Contains(It.Key())) { continue; }
		auto& T = It.Value();
		bool bOn = false, bOff = false;
		T.Track.Observe(Snap.SessionIndex, false, Async->LabelOnFrames, Async->LabelOffFrames, bOn, bOff, IsSettleSnap(Snap));
		if (bOff)
		{
			AddTransitionFire(Snap, FAutoLiveFireInfo(T.Fire), AnomalyLabelSync::ReasonTemporal, &T.Geometry);
		}
		if (T.Track.OffWindowPassed(Snap.SessionIndex, AnomalyLabelSync::MaxTransitionFrames)) { It.RemoveCurrent(); }
	}
}

void UAnomalyCaptureSubsystem::StepHideTransitions(AnomalyLabel::FCaptureSnapshot& Snap)
{
	if (!Async.IsValid())
	{
		return;
	}
	TSet<FString> Seen;
	for (int32 i = 0; i < Snap.Fires.Num(); ++i)
	{
		const FAutoLiveFireInfo& F = Snap.Fires[i];
		bool bKnownId = false;
		if (ResolveAnomalyActiveSource(F.Id, bKnownId) != EAnomalyActiveSource::ActorHidden)
		{
			continue;
		}
		const FString Key = FString::Printf(TEXT("%s@%llu|%s"), *F.Id.ToString(), F.StartFrame, *F.Target);
		Seen.Add(Key);
		FAnomalyCaptureAsyncState::FHideTrack& H = Async->HideTracks.FindOrAdd(Key);
		H.Fire = F;
		if (Snap.FireGeometry.IsValidIndex(i)) { H.Geometry = Snap.FireGeometry[i]; }
		const bool bHidden = Snap.FireLabelled.IsValidIndex(i) && Snap.FireLabelled[i] != 0;
		if (AnomalyLabelSync::StepHideLive(H.Track, bHidden, Async->LabelHideFrames, IsSettleSnap(Snap)))
		{
			if (Snap.EntryTransition.Num() != Snap.Fires.Num())
			{
				Snap.EntryTransition.SetNumZeroed(Snap.Fires.Num());
			}
			Snap.EntryTransition[i] |= AnomalyLabelSync::ReasonHideReturn;
		}
	}
	for (auto It = Async->HideTracks.CreateIterator(); It; ++It)
	{
		if (Seen.Contains(It.Key()))
		{
			continue;
		}
		if (AnomalyLabelSync::StepHideGone(It.Value().Track, Async->LabelHideFrames, IsSettleSnap(Snap)))
		{
			FAutoLiveFireInfo Returned = It.Value().Fire;
			Returned.SecondsRemaining = 0;
			AddTransitionFire(Snap, MoveTemp(Returned), AnomalyLabelSync::ReasonHideReturn, &It.Value().Geometry);
		}
		if (AnomalyLabelSync::HideTrackDone(It.Value().Track))
		{
			It.RemoveCurrent();
		}
	}
}

bool UAnomalyCaptureSubsystem::IsSampledFireLabelled(const AnomalyLabel::FCaptureSnapshot& Snap, int32 FireIndex) const
{
	if (!Snap.Fires.IsValidIndex(FireIndex))
	{
		return false;
	}
	const AnomalyLabelSync::EAnnotationPolicy Policy =
		(AnomalyLabelSync::EAnnotationPolicy)ResolveAnnotationPolicy(Snap.Fires[FireIndex]);
	FVector2D Min(FVector2D::ZeroVector);
	FVector2D Max(FVector2D::ZeroVector);
	const bool bOnScreen = AnomalyLabel::ProjectSnapshotFireBox(Snap, FireIndex, Min, Max);
	const bool bActive = Snap.FireActive.IsValidIndex(FireIndex) && Snap.FireActive[FireIndex] != 0;
	return AnomalyLabelSync::IsAnnotationMemberGated(Policy, bActive, bOnScreen,
		AnomalyLabel::IsFireInstalledAt(&Snap.ConditionHeld, FireIndex),
		AnomalyLabel::IsFireNaniteBlockedAt(&Snap.FireNaniteBlocked, FireIndex));
}

void UAnomalyCaptureSubsystem::StepProxyBlurTransitions(AnomalyLabel::FCaptureSnapshot& Snap, bool bUnpaired)
{
	if (!Async.IsValid()) { return; }
	NoteSettleOnTracks(*Async, Snap);
	TSet<FString> Seen;
	for (int32 i = 0; i < Snap.Fires.Num(); ++i)
	{
		const FAutoLiveFireInfo& F = Snap.Fires[i];
		if (!AnomalyProxyBlur::UsesTransitions(F.bProxyBlur, Async->LabelOnFrames, Async->LabelOffFrames)) { continue; }
		const FString Key = StuckMipEventKey(F.Id, F.StartFrame);
		Seen.Add(Key);
		AnomalyLabelSync::FEventTransitionTrack& Track = Async->TransitionTracks.FindOrAdd(Key);
		bool bOn = false;
		bool bOff = false;
		Track.Observe(Snap.SessionIndex, !bUnpaired && IsSampledFireLabelled(Snap, i),
			Async->LabelOnFrames, Async->LabelOffFrames, bOn, bOff, IsSettleSnap(Snap));
		if (bOn || bOff)
		{
			if (Snap.EntryTransition.Num() != Snap.Fires.Num()) { Snap.EntryTransition.SetNumZeroed(Snap.Fires.Num()); }
			Snap.EntryTransition[i] |= AnomalyLabelSync::ReasonTemporal;
		}
		if (!Async->CarriedTailFires.ContainsByPredicate([&Key](const FAutoLiveFireInfo& Tail)
			{ return StuckMipEventKey(Tail.Id, Tail.StartFrame) == Key; }))
		{
			Async->CarriedTailFires.Add(F);
		}
	}
	for (const FAutoLiveFireInfo& Tail : Async->CarriedTailFires)
	{
		if (!Tail.bProxyBlur) { continue; }
		const FString Key = StuckMipEventKey(Tail.Id, Tail.StartFrame);
		if (Seen.Contains(Key)) { continue; }
		AnomalyLabelSync::FEventTransitionTrack* Track = Async->TransitionTracks.Find(Key);
		if (!Track || Track->bOffDone) { continue; }
		bool bOn = false;
		bool bOff = false;
		Track->Observe(Snap.SessionIndex, false, Async->LabelOnFrames, Async->LabelOffFrames, bOn, bOff, IsSettleSnap(Snap));
		if (bOff)
		{
			FAutoLiveFireInfo Entry = Tail;
			Entry.SecondsRemaining = 0;
			AddTransitionFire(Snap, MoveTemp(Entry), AnomalyLabelSync::ReasonTemporal);
		}
		else if (Track->OffWindowPassed(Snap.SessionIndex, Async->LabelOffFrames)) { Track->bOffDone = true; }
	}
}

void UAnomalyCaptureSubsystem::AddSettleRevertedFires(AnomalyLabel::FCaptureSnapshot& Snap)
{
	if (!Async.IsValid() || (AnomalyLabelSync::EFrameRole)Snap.FrameRole != AnomalyLabelSync::EFrameRole::SettleAfterOffset)
	{
		return;
	}
	for (int32 r = 0; r < Async->SettleRevertedFires.Num(); ++r)
	{
		const FAutoLiveFireInfo& Reverted = Async->SettleRevertedFires[r];
		const bool bStillLive = Snap.Fires.ContainsByPredicate([&Reverted](const FAutoLiveFireInfo& F)
		{
			return F.Id == Reverted.Id && F.StartFrame == Reverted.StartFrame && F.Target == Reverted.Target;
		});
		if (bStillLive)
		{
			continue;
		}
		FAutoLiveFireInfo Entry = Reverted;
		Entry.SecondsRemaining = 0;
		AddTransitionFire(Snap, MoveTemp(Entry), AnomalyLabelSync::ReasonSettle,
			Async->SettleRevertedGeometry.IsValidIndex(r) ? &Async->SettleRevertedGeometry[r] : nullptr);
	}
}

void UAnomalyCaptureSubsystem::StepSettleFlags(AnomalyLabel::FCaptureSnapshot& Snap)
{
	const AnomalyLabelSync::EFrameRole Role = (AnomalyLabelSync::EFrameRole)Snap.FrameRole;
	if (!AnomalyLabelSync::IsSettleRole(Role))
	{
		return;
	}
	const int32 N = Snap.Fires.Num();
	if (Snap.EntryTransition.Num() < N)
	{
		Snap.EntryTransition.SetNumZeroed(N);
	}
	for (int32 i = 0; i < N; ++i)
	{
		const AnomalyLabelSync::EEntryEmit Mode = Snap.EntryEmit.IsValidIndex(i)
			? (AnomalyLabelSync::EEntryEmit)Snap.EntryEmit[i] : AnomalyLabelSync::EEntryEmit::Normal;
		uint16 Bits = Snap.EntryTransition[i];
		AnomalyLabelSync::DecideSettleEntry(Mode, Role, Bits);
		Snap.EntryTransition[i] = Bits;
	}
	while (Snap.TransitionFireReasons.Num() < Snap.TransitionFires.Num())
	{
		Snap.TransitionFireReasons.Add(AnomalyLabelSync::ReasonTemporal);
	}
	for (int32 t = 0; t < Snap.TransitionFires.Num(); ++t)
	{
		uint16 Bits = Snap.TransitionFireReasons[t];
		AnomalyLabelSync::DecideSettleEntry(AnomalyLabelSync::EEntryEmit::TransitionOnly, Role, Bits);
		Snap.TransitionFireReasons[t] = Bits;
	}
}

void UAnomalyCaptureSubsystem::StepPieEndSettle(AnomalyLabel::FCaptureSnapshot& Snap, bool bUnpaired)
{
	if (!Async.IsValid())
	{
		return;
	}
	const int32 N = Snap.Fires.Num();
	TSet<FString> Seen;
	bool bFlagged = false;
	for (int32 i = 0; i < N; ++i)
	{
		const FAutoLiveFireInfo& F = Snap.Fires[i];
		const FString Key = FString::Printf(TEXT("%s@%llu|%s"), *F.Id.ToString(), F.StartFrame, *F.Target);
		Seen.Add(Key);
		const bool bLabelledNow = !bUnpaired && IsSampledFireLabelled(Snap, i);
		const FAnomalyCaptureAsyncState::FPieSettleSlot* Slot = Async->PieSettleSlots.Find(Key);
		const bool bWasLabelled = Slot && Slot->bLabelled;
		if (AnomalyLabelSync::DecidePieEndSettle(bWasLabelled, true, bLabelledNow) == AnomalyLabelSync::EPieSettleAction::FlagPresent)
		{
			if (Snap.EntryEmit.Num() != N) { Snap.EntryEmit.SetNumZeroed(N); }
			if (Snap.EntryTransition.Num() != N) { Snap.EntryTransition.SetNumZeroed(N); }
			Snap.EntryEmit[i] = (uint8)AnomalyLabelSync::DecidePieSettleEntry((AnomalyLabelSync::EEntryEmit)Snap.EntryEmit[i]);
			Snap.EntryTransition[i] |= AnomalyLabelSync::ReasonPieEndSettle;
			bFlagged = true;
		}
		if (AnomalyLabelSync::TrackPieEndSettle(Async->bPieEndSettleActive,
			(AnomalyLabelSync::EAnnotationPolicy)ResolveAnnotationPolicy(F), bLabelledNow))
		{
			FAnomalyCaptureAsyncState::FPieSettleSlot& S = Async->PieSettleSlots.FindOrAdd(Key);
			S.Fire = F;
			S.bLabelled = true;
		}
		else
		{
			Async->PieSettleSlots.Remove(Key);
		}
	}
	for (auto It = Async->PieSettleSlots.CreateIterator(); It; ++It)
	{
		if (Seen.Contains(It.Key()))
		{
			continue;
		}
		if (AnomalyLabelSync::DecidePieEndSettle(It.Value().bLabelled, false, false) == AnomalyLabelSync::EPieSettleAction::FlagGone)
		{
			FAutoLiveFireInfo Gone = It.Value().Fire;
			Gone.SecondsRemaining = 0;
			const AnomalyLabel::FFrozenFireGeometry Geometry = AnomalyLabel::FreezeFireGeometry(Gone);
			AddTransitionFire(Snap, MoveTemp(Gone), AnomalyLabelSync::ReasonPieEndSettle, &Geometry);
			bFlagged = true;
		}
		It.RemoveCurrent();
	}
	if (bFlagged)
	{
		++Async->PieEndSettleFrames;
		if (Async->PieEndSettleFrames == 1)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(labelsync): PIE END SETTLE si=%d - in a Play-In-Editor capture the first captured frame after a ")
				TEXT("fire-window label's last labelled frame is written with transition_reason pie_end_settle: unlabelled, ")
				TEXT("unmasked, never a member of the event and never an anti-aliasing excuse; run_summary.pie_end_settle_frames ")
				TEXT("counts the frames. In PIE the picture was measured to stay changed one frame after the label end on about one ")
				TEXT("event per run (090-10b2); the cause is not established. Staged and packaged runs never carry it. This line ")
				TEXT("prints once per run - the counter is the reading."),
				Snap.SessionIndex);
		}
	}
}

void UAnomalyCaptureSubsystem::AddDetachedTransitionCandidates(AnomalyLabel::FCaptureSnapshot& Snap)
{
	if (!Async.IsValid() || !bRenderTruthRun)
	{
		return;
	}
	for (const FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
	{
		if (Trail.Window.AttachedForProducts())
		{
			continue;
		}
		const AnomalyLabelSync::FEventTransitionTrack* Track = Async->TransitionTracks.Find(Trail.Key);
		if (Track && !Track->bOffDone && Track->LastMember() != AnomalyLabelSync::FEventTransitionTrack::NoMember)
		{
			Snap.TransitionCandidates.Add(Trail.Fire);
		}
	}
	for (const FAutoLiveFireInfo& Tail : Async->CarriedTailFires)
	{
		if (Tail.bProxyBlur) { continue; }
		const FString Key = StuckMipEventKey(Tail.Id, Tail.StartFrame);
		const AnomalyLabelSync::FEventTransitionTrack* Track = Async->TransitionTracks.Find(Key);
		const bool bAlready = Snap.TransitionCandidates.ContainsByPredicate([&Tail](const FAutoLiveFireInfo& C)
		{
			return C.Id == Tail.Id && C.StartFrame == Tail.StartFrame;
		});
		if (!bAlready && Track && !Track->bOffDone && Track->LastMember() != AnomalyLabelSync::FEventTransitionTrack::NoMember)
		{
			Snap.TransitionCandidates.Add(Tail);
		}
	}
}

void UAnomalyCaptureSubsystem::ResolveDetachedTransitionCandidates(AnomalyLabel::FCaptureSnapshot& Snap)
{
	if (!Async.IsValid() || Snap.TransitionCandidates.Num() == 0)
	{
		return;
	}
	static const AnomalyLabel::FFrozenFireGeometry GUnsampled{};
	for (int32 c = 0; c < Snap.TransitionCandidates.Num(); ++c)
	{
		const FAutoLiveFireInfo& C = Snap.TransitionCandidates[c];
		const AnomalyLabel::FFrozenFireGeometry& CandidateGeometry =
			Snap.CandidateGeometry.IsValidIndex(c) ? Snap.CandidateGeometry[c] : GUnsampled;
		const bool bInFrame = Snap.Fires.ContainsByPredicate([&C](const FAutoLiveFireInfo& F)
		{
			return F.Id == C.Id && F.StartFrame == C.StartFrame;
		});
		if (bInFrame)
		{
			continue;
		}
		AnomalyLabelSync::FEventTransitionTrack* Track = Async->TransitionTracks.Find(StuckMipEventKey(C.Id, C.StartFrame));
		if (!Track)
		{
			continue;
		}
		bool bOn = false;
		bool bOff = false;
		Track->Observe(Snap.SessionIndex, false, Async->LabelOnFrames, Async->LabelOffFrames, bOn, bOff, IsSettleSnap(Snap));
		if (bOff)
		{
			FAutoLiveFireInfo Entry = C;
			Entry.SecondsRemaining = 0;
			AddTransitionFire(Snap, MoveTemp(Entry), AnomalyLabelSync::ReasonTemporal, &CandidateGeometry);
		}
		else if (Track->OffWindowPassed(Snap.SessionIndex, Async->LabelOffFrames))
		{
			Track->bOffDone = true;
		}
	}
	Snap.TransitionCandidates.Reset();
	Snap.CandidateGeometry.Reset();
}

void UAnomalyCaptureSubsystem::RefreshMaskTagReleasability()
{
	if (!Async.IsValid())
	{
		return;
	}
	const UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto();
	const TArray<FAutoLiveFireInfo> Live = Auto ? Auto->GetLiveFires() : TArray<FAutoLiveFireInfo>();
	TSet<uint8> PendingMaskTags;
	for (const TPair<uint64, TSet<uint8>>& Pair : TargetMaskPendingTags)
	{
		PendingMaskTags.Append(Pair.Value);
	}
	Async->MaskMeasure.RefreshTagReleasability([this, &Live, &PendingMaskTags](const FAnomalyMaskRecord& R)
	{
		FAnomalyTagReleaseExternal Ext;
		const auto SameEvent = [&R](const FAutoLiveFireInfo& F)
		{
			return F.Id == R.Id && F.StartFrame == R.StartFrame && F.Target == R.Target;
		};
		Ext.bFireLive = Live.ContainsByPredicate(SameEvent) || ActiveSessionGlobals.Contains(R.Id);
		if (const FAnomalyCaptureAsyncState::FStuckTrail* Trail = Async->FindTrail(StuckMipEventKey(R.Id, R.StartFrame)))
		{
			Ext.bTrailBlocks = AnomalyLabelSync::TrailBlocksRelease(true, Trail->Window.AttachedForProducts(),
				Trail->Window.AllNotedProcessed());
		}
		for (const TPair<uint64, AnomalyLabel::FCaptureSnapshot>& Pending : Async->PendingSnapshots)
		{
			if (Pending.Value.Fires.ContainsByPredicate(SameEvent))
			{
				Ext.bInPendingSnapshot = true;
				break;
			}
		}
		Ext.bInPendingTargetMask = PendingMaskTags.Contains(R.Tag);
		return Ext;
	}, (uint64)GFrameCounter);
}

void UAnomalyCaptureSubsystem::ApplyRenderTruthToSnapshot(AnomalyLabel::FCaptureSnapshot& Snap)
{
	if (!Async.IsValid())
	{
		return;
	}
	NoteSettleOnTracks(*Async, Snap);
	ResolveDetachedTransitionCandidates(Snap);
	ResolvePendingMembership(Snap.SessionIndex);
	const TMap<FString, FAnomalyCaptureAsyncState::FRenderEventResult>* FrameResults =
		Async->RenderResultBySI.Find(Snap.SessionIndex);
	if (!FrameResults)
	{
		return;
	}
	const int32 N = Snap.Fires.Num();
	if (Snap.FireActive.Num() != N) { Snap.FireActive.SetNumZeroed(N); }
	if (Snap.FireLabelled.Num() != N) { Snap.FireLabelled.SetNumZeroed(N); }
	if (Snap.ConditionHeld.Num() != N) { Snap.ConditionHeld.SetNumZeroed(N); }
	if (Snap.Telemetry.Num() != N) { Snap.Telemetry.SetNum(N); }
	if (Snap.EntryEmit.Num() != N) { Snap.EntryEmit.SetNumZeroed(N); }
	if (Snap.EntryTransition.Num() != N) { Snap.EntryTransition.SetNumZeroed(N); }
	static const FString HeldKey(TEXT("stuck_mip.held"));
	for (int32 i = 0; i < N; ++i)
	{
		const FAutoLiveFireInfo& F = Snap.Fires[i];
		if (!IsRenderTruthFire(F))
		{
			continue;
		}
		const FString Key = StuckMipEventKey(F.Id, F.StartFrame);
		const FAnomalyCaptureAsyncState::FRenderEventResult* R = FrameResults->Find(Key);
		if (!R)
		{
			continue;
		}
		const bool bMember = AnomalyStuckMipWindow::IsMember(R->Membership);
		if ((Snap.FireLabelled[i] != 0) != bMember)
		{
			++Async->GtMirrorDisagreeFrames;
		}
		Snap.FireActive[i] = bMember ? 1 : 0;
		Snap.FireLabelled[i] = bMember ? 1 : 0;
		Snap.ConditionHeld[i] = bMember ? 1 : 0;

		{
			const bool bNewTrack = !Async->TransitionTracks.Contains(Key);
			AnomalyLabelSync::FEventTransitionTrack& Track = Async->TransitionTracks.FindOrAdd(Key);
			if (bNewTrack && R->bTrailing)
			{
				const FAnomalyCaptureAsyncState::FStuckTrail* OwnTrail = Async->FindTrail(Key);
				Track.bOnsetPast = OwnTrail && OwnTrail->Window.bInherited;
			}
			bool bOnTransition = false;
			bool bOffTransition = false;
			Track.Observe(Snap.SessionIndex, bMember, Async->LabelOnFrames, Async->LabelOffFrames, bOnTransition, bOffTransition, IsSettleSnap(Snap));
			Snap.EntryEmit[i] = (uint8)AnomalyLabelSync::DecideRenderTruthEntry(bMember, bOffTransition);
			const AnomalyStuckMipWindow::EHeldSet HeldSet = R->Held.Set;
			const bool bPartialFrame = AnomalyStuckMipWindow::IsPartialMemberFrame(bMember, R->Held);
			const bool bUnresolvedFrame = AnomalyStuckMipWindow::IsUnresolvedMemberFrame(bMember, R->Held);
			Snap.EntryTransition[i] = (uint16)((bOnTransition ? AnomalyLabelSync::ReasonTemporal : 0)
				| (bPartialFrame ? AnomalyLabelSync::ReasonPartial : 0)
				| (bUnresolvedFrame ? AnomalyLabelSync::ReasonUnresolved : 0));
			Async->PartialTracks.FindOrAdd(Key).Observe(Snap.SessionIndex, bMember, HeldSet);
		}

		if (R->bRecord) { ++Async->RenderRecordFrames; }
		if (R->Membership == AnomalyStuckMipWindow::EMembership::Held) { ++Async->RenderHeldFrames; }
		if (R->Membership == AnomalyStuckMipWindow::EMembership::Unknown) { ++Async->RenderUnknownFrames; }
		if (R->Membership == AnomalyStuckMipWindow::EMembership::SettleTail) { ++Async->SettleTailFrames; }
		if (R->bTrailing)
		{
			++Async->TrailingFrames;
			if (bMember) { ++Async->TrailingLabelledFrames; }
		}
		if (bMember) { ++StuckMipFramesHeld; }

		FAnomalyTelemetry& T = Snap.Telemetry[i];
		bool bGtHeld = false;
		bool bHadHeld = false;
		for (TPair<FString, bool>& KV : T.Bools)
		{
			if (KV.Key == HeldKey)
			{
				bHadHeld = true;
				bGtHeld = KV.Value;
				KV.Value = bMember;
			}
		}
		if (!bHadHeld)
		{
			T.AddBool(HeldKey, bMember);
		}
		T.AddBool(TEXT("stuck_mip.held_gt_mirror"), bGtHeld);
		T.AddString(TEXT("stuck_mip.render_state"), FString(UTF8_TO_TCHAR(AnomalyStuckMipWindow::DescribeMembership(R->Membership))));
		T.AddBool(TEXT("stuck_mip.trailing"), R->bTrailing);
		T.AddBool(TEXT("stuck_mip.partial"), bMember && R->bPartial);
		T.AddBool(TEXT("stuck_mip.unresolved"), AnomalyStuckMipWindow::IsUnresolvedMemberFrame(bMember, R->Held));
		T.AddString(TEXT("stuck_mip.held_set"), FString(UTF8_TO_TCHAR(AnomalyStuckMipWindow::DescribeHeldSet(R->Held.Set))));
		T.AddString(TEXT("stuck_mip.label_source"), TEXT("render_record"));
		if (R->bWatchMissing)
		{
			T.AddInt(TEXT("stuck_mip.watch_missing"), 1);
		}
		if (R->bForced)
		{
			T.AddInt(TEXT("stuck_mip.forced_unknown"), 1);
		}
		if (R->bTrailing && Async->ProductsUnrecoverableSI.Contains(Snap.SessionIndex))
		{
			T.AddInt(TEXT("stuck_mip.products_unrecoverable"), 1);
		}
		const int32* ContamSI = Async->ContaminatedFromSI.Find(Key);
		if (ContamSI && AnomalyStuckMipWindow::IsContaminatedFrame(*ContamSI, Snap.SessionIndex, R->Membership))
		{
			T.AddInt(TEXT("stuck_mip.contaminated"), 1);
			++Async->ContaminatedFrames;
		}
		for (const FAnomalyCaptureAsyncState::FRenderTexDetail& D : R->Textures)
		{
			FAnomalyTelemetryFields& Rec = T.AddArrayEntry(TEXT("stuck_mip.render_textures"));
			Rec.AddString(TEXT("name"), D.Name);
			Rec.AddInt(TEXT("baseline_mips"), D.Baseline);
			Rec.AddInt(TEXT("held_level_mips"), D.HeldLevel);
			Rec.AddString(TEXT("level"), FString(UTF8_TO_TCHAR(AnomalyStuckMipWindow::DescribeLevel(D.Level))));
			Rec.AddInt(TEXT("render_resident_mips"), D.Sample.Resident);
			Rec.AddInt(TEXT("render_first_mip"), D.Sample.FirstMip);
			Rec.AddInt(TEXT("render_status"), (int32)D.Sample.Status);
			if (D.bReplaced)
			{
				Rec.AddInt(TEXT("resource_replaced"), 1);
			}
		}
	}

	if (FAnomalyCaptureAsyncState::FQueuedObserve* Q = Async->ObserveQueue.FindByPredicate(
		[&Snap](const FAnomalyCaptureAsyncState::FQueuedObserve& E) { return E.SessionIndex == Snap.SessionIndex; }))
	{
		for (int32 g = 0; g < Q->GatedLabel.Num(); ++g)
		{
			const FAnomalyCaptureAsyncState::FRenderEventResult* R = FrameResults->Find(Q->GatedKey[g]);
			if (Q->Labels.IsValidIndex(Q->GatedLabel[g]))
			{
				Q->Labels[Q->GatedLabel[g]].bLabelled = R ? AnomalyStuckMipWindow::IsMember(R->Membership) : true;
			}
		}
		Q->bReady = true;
	}
}

void UAnomalyCaptureSubsystem::FlushObserveQueue(bool bForce)
{
	if (!Async.IsValid())
	{
		return;
	}
	while (Async->ObserveQueue.Num() > 0)
	{
		FAnomalyCaptureAsyncState::FQueuedObserve& Head = Async->ObserveQueue[0];
		if (!Head.bReady)
		{
			const TMap<FString, FAnomalyCaptureAsyncState::FRenderEventResult>* FrameResults =
				Async->RenderResultBySI.Find(Head.SessionIndex);
			const bool bFinal = FrameResults && !IsRenderOrderPending(Head.SessionIndex);
			if (bFinal)
			{
				for (int32 g = 0; g < Head.GatedLabel.Num(); ++g)
				{
					const FAnomalyCaptureAsyncState::FRenderEventResult* R = FrameResults->Find(Head.GatedKey[g]);
					if (Head.Labels.IsValidIndex(Head.GatedLabel[g]))
					{
						Head.Labels[Head.GatedLabel[g]].bLabelled = R ? AnomalyStuckMipWindow::IsMember(R->Membership) : true;
					}
				}
				Head.bReady = true;
			}
			else
			{
				const bool bTerminal = Head.RequestId != 0 && !Async->PendingSnapshots.Contains(Head.RequestId);
				const AnomalyStuckMipWindow::EObserve Decision =
					AnomalyStuckMipWindow::ResolveObserve(false, false, bTerminal, Head.AgeTicks, bForce);
				if (Decision == AnomalyStuckMipWindow::EObserve::Wait)
				{
					break;
				}
				TMap<FString, FAnomalyCaptureAsyncState::FRenderEventResult>& Authority =
					Async->RenderResultBySI.FindOrAdd(Head.SessionIndex);
				bool bWroteAuthority = false;
				for (int32 g = 0; g < Head.GatedLabel.Num(); ++g)
				{
					if (Head.Labels.IsValidIndex(Head.GatedLabel[g]))
					{
						Head.Labels[Head.GatedLabel[g]].bLabelled = true;
					}
					if (!Head.GatedKey.IsValidIndex(g))
					{
						continue;
					}
					FAnomalyCaptureAsyncState::FRenderEventResult* Existing = Authority.Find(Head.GatedKey[g]);
					AnomalyStuckMipWindow::FFrameAuthority A;
					A.bHasResult = Existing != nullptr;
					A.bOrderPending = Existing && Existing->bOrderPending;
					if (Existing)
					{
						A.Membership = Existing->Membership;
					}
					AnomalyStuckMipWindow::ForceTerminalUnknown(A);
					if (!A.bForced)
					{
						continue;
					}
					FAnomalyCaptureAsyncState::FRenderEventResult& R = Existing ? *Existing : Authority.Add(Head.GatedKey[g]);
					R.Membership = A.Membership;
					R.Verdict = AnomalyStuckMipWindow::EVerdict::Unknown;
					R.bOrderPending = false;
					R.bForced = true;
					AnomalyStuckMipWindow::ForceHeldSetUnknown(R.Held);
					bWroteAuthority = true;
				}
				if (bWroteAuthority)
				{
					++Async->ForcedAuthorityFrames;
				}
				Head.bReady = true;
				++Async->ObserveForced;
				if (++Async->ObserveUnresolved <= 8)
				{
					UE_LOG(LogAnomalyCapture, Warning,
						TEXT("Capture(m52): m55 OBSERVATION UNRESOLVED si=%d (%s, age %d ticks) - no final render record exists ")
						TEXT("for this frame, so its m52 membership is UNKNOWN and is submitted as LABELLED, never as a ")
						TEXT("provisional negative. Counted in run_summary.stuck_mip_observe_unresolved."),
						Head.SessionIndex, bForce ? TEXT("forced at shutdown") : (bTerminal ? TEXT("request no longer pending")
							: TEXT("hard bound")), Head.AgeTicks);
				}
			}
		}
		if (Async->ChangeStage.IsValid())
		{
			Async->ChangeStage->Observe(Head.SessionIndex, Head.Labels);
		}
		Async->ObserveQueue.RemoveAt(0);
	}
}

void UAnomalyCaptureSubsystem::RegisterBenchStuckMipLevers()
{
	if (GBenchStuckMipLeversRegistered || !AnomalyBenchGate::IsEnabled())
	{
		return;
	}
	GBenchStuckMipLeversRegistered = true;
	IConsoleManager::Get().RegisterConsoleCommand(
		TEXT("IAI.Bench.StuckMipLegacyTiming"),
		TEXT("BENCH DEVICE, registered only when the bench gate is open (-IAIBench or -IAIBenchFixture) and compiled out of Shipping. ON restores the pre-084-02 ")
		TEXT("stuck_low_mip label timing for the NEXT capture run: the label, masks, held and observable follow the ")
		TEXT("game-thread resident-mip mirror, and the event ends at the revert with no restore trail. It exists only ")
		TEXT("so the sync gate can be shown to FAIL on today's timing. Usage: IAI.Bench.StuckMipLegacyTiming <0|1>"),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			if (Args.Num() >= 1)
			{
				GBenchStuckMipLegacyTiming = FCString::Atoi(*Args[0]) != 0;
			}
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("IAI.Bench.StuckMipLegacyTiming -> %s. BENCH DEVICE: takes effect at the next IAI.Capture.Start."),
				GBenchStuckMipLegacyTiming ? TEXT("ON (legacy game-thread timing)") : TEXT("off"));
		}),
		ECVF_Default);
	IConsoleManager::Get().RegisterConsoleCommand(
		TEXT("IAI.Bench.StuckMipLegacyPurity"),
		TEXT("BENCH DEVICE, registered only when the bench gate is open (-IAIBench or -IAIBenchFixture) and compiled out of Shipping. ON restores the pre-084-02 ")
		TEXT("stuck_low_mip texture-sharing rule: only VISIBLE co-users are counted, and a targeted fire bypasses the ")
		TEXT("gate. It exists only so the purity gate can be shown to FAIL on the old rule. ")
		TEXT("Usage: IAI.Bench.StuckMipLegacyPurity <0|1>"),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			if (Args.Num() >= 1)
			{
				AnomalyStuckMip::SetLegacyPurityLever(FCString::Atoi(*Args[0]) != 0);
			}
			UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Bench.StuckMipLegacyPurity -> %s. BENCH DEVICE."),
				AnomalyStuckMip::IsLegacyPurityLeverOn() ? TEXT("ON (legacy visible-only rule)") : TEXT("off"));
		}),
		ECVF_Default);
	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture(m52): bench gate open (%s) - bench levers IAI.Bench.StuckMipLegacyTiming and ")
		TEXT("IAI.Bench.StuckMipLegacyPurity are registered, and every stuck_low_mip fire logs an independent ")
		TEXT("texture-user enumeration (TEXUSERS)."), *AnomalyBenchGate::DescribeFlags());
}

uint8 UAnomalyCaptureSubsystem::ResolveAnnotationPolicy(const FAutoLiveFireInfo& F) const
{
	bool bKnownId = false;
	return (uint8)AnomalyProxyBlur::Policy(F.bProxyBlur,
		AnomalyActiveSource::PolicyFor(ResolveAnomalyActiveSource(F.Id, bKnownId), IsRenderTruthFire(F)));
}

static FString FrozenAnchorKey(const FAutoLiveFireInfo& F)
{
	return FString::Printf(TEXT("%s@%llu|%s"), *F.Id.ToString(), F.StartFrame, *F.Target);
}

void UAnomalyCaptureSubsystem::FreezeEventAnchor(const FAutoLiveFireInfo& F)
{
	if (!Async.IsValid())
	{
		return;
	}
	const FString Key = FrozenAnchorKey(F);
	if (Async->FrozenAnchors.Contains(Key))
	{
		return;
	}
	UWorld* World = GetWorld();
	FAnomalyCaptureAsyncState::FFrozenAnchor& Anchor = Async->FrozenAnchors.Add(Key);
	Anchor.CamPath = ResolveCameraPath(World);
	if (const AActor* FActor = F.TargetActor.Get())
	{
		Anchor.NodePath = FActor->GetPathName();
		ResolveNodeIdentity(FActor, Anchor.AssetName, Anchor.ComponentClass, Anchor.BoundsOrigin, Anchor.BoundsExtent);
		AnomalyViewport::EvaluateSelectionProvenance(World, FActor, Anchor.Provenance);
		if (F.Id == FName(TEXT("blinking")))
		{
			const AnomalyTerrain::FTerrainVerdict Terrain = AnomalyTerrain::Classify(FActor);
			Anchor.bTerrain = Terrain.bTerrain;
			Anchor.TerrainRule = Terrain.Rule;
		}
	}
}

void UAnomalyCaptureSubsystem::FreezeSampleGeometry(AnomalyLabel::FCaptureSnapshot& Snap)
{
	AnomalyLabel::FreezeSnapshotGeometry(Snap);
	Snap.FirePos.Reset();
	Snap.FirePos.Reserve(Snap.Fires.Num());
	for (const FAutoLiveFireInfo& F : Snap.Fires)
	{
		const AActor* FActor = F.TargetActor.Get();
		Snap.FirePos.Add(FActor ? FActor->GetActorLocation() : FVector::ZeroVector);
		FreezeEventAnchor(F);
	}
}

void UAnomalyCaptureSubsystem::FillAnnotationInputs(AnomalyLabel::FCaptureSnapshot& Snap) const
{
	const int32 N = Snap.Fires.Num();
	Snap.FirePolicy.SetNumZeroed(N);
	Snap.FireOnScreen.SetNumZeroed(N);
	for (int32 i = 0; i < N; ++i)
	{
		Snap.FirePolicy[i] = ResolveAnnotationPolicy(Snap.Fires[i]);
		FVector2D Min(FVector2D::ZeroVector);
		FVector2D Max(FVector2D::ZeroVector);
		Snap.FireOnScreen[i] = AnomalyLabel::ProjectSnapshotFireBox(Snap, i, Min, Max) ? 1 : 0;
	}
	AnomalyLabel::MarkInterruptedEffects(Snap);
	AnomalyLabel::MarkNaniteUnmaskable(Snap);
	AnomalyLabel::MarkLodSubvisible(Snap);
}

uint8 UAnomalyCaptureSubsystem::ComputeFireActive(const FAutoLiveFireInfo& F) const
{
	UWorld* World = GetWorld();
	const UAnomalyInjectorSubsystem* Injector = World ? World->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;

	const AActor* FActor = F.TargetActor.Get();
	bool bKnownId = false;
	const EAnomalyActiveSource Source = ResolveAnomalyActiveSource(F.Id, bKnownId);

	if (Source == EAnomalyActiveSource::AnomalyState)
	{
		if (!FActor)
		{
			return F.bWholeFrameExtent ? 1 : 0;
		}
		return (Injector && Injector->IsAnomalyCurrentlyAnomalous(F.Id)) ? 1 : 0;
	}
	return (FActor && AnomalyHiddenClass::IsLogicallyHidden(FActor)) ? 1 : 0;
}

void UAnomalyCaptureSubsystem::PaceThisTick()
{
	if (!bPaceCapture || VideoFps <= 0)
	{
		return;
	}
	const double Period = 1.0 / (double)VideoFps;
	const double Now = FPlatformTime::Seconds();
	if (!bPaceInitialized)
	{
		bPaceInitialized = true;
		NextPaceWallTarget = Now + Period;
		return;
	}
	if (Now < NextPaceWallTarget)
	{
		const double Coarse = NextPaceWallTarget - Now - GPaceCoarseSleepMarginSec;
		if (Coarse > 0.0)
		{
			FPlatformProcess::SleepNoStats((float)Coarse);
		}
		while (FPlatformTime::Seconds() < NextPaceWallTarget)
		{
			FPlatformProcess::SleepNoStats(0.0f);
		}
		NextPaceWallTarget += Period;
	}
	else
	{
		NextPaceWallTarget = Now + Period;
	}
}

void UAnomalyCaptureSubsystem::StampArmWallClock(double NowWall)
{
	if (FirstArmWallSeconds < 0.0)
	{
		FirstArmWallSeconds = NowWall;
	}
	LastArmWallSeconds = NowWall;
	if (TicksAtFirstArm < 0)
	{
		TicksAtFirstArm = CaptureGameTicks;
	}
	TicksAtLastArm = CaptureGameTicks;
}

double UAnomalyCaptureSubsystem::ComputeNominalGameSpan() const
{
	if (VideoFps <= 0 || TicksAtFirstArm < 0 || TicksAtLastArm <= TicksAtFirstArm)
	{
		return 0.0;
	}
	return (double)(TicksAtLastArm - TicksAtFirstArm) * (1.0 / (double)VideoFps);
}

void UAnomalyCaptureSubsystem::CheckEarlyPacingWarning()
{
	if (bEarlyRatioWarned || SessionFrameIndex < GEarlyPacingWarnMinFrames)
	{
		return;
	}
	const double GameSpan = ComputeNominalGameSpan();
	const double WallSpan = LastArmWallSeconds - FirstArmWallSeconds;
	if (GameSpan <= KINDA_SMALL_NUMBER || WallSpan <= KINDA_SMALL_NUMBER)
	{
		return;
	}
	const double Ratio = WallSpan / GameSpan;
	if (Ratio > 1.0 + GFpsStampTolerance)
	{
		bEarlyRatioWarned = true;
		if (ContentClock == EContentClock::Game)
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture: live capture running slow (~%.1f of %d fps, ratio %.2f) Ã¢â‚¬â€ the video will be stamped at target %d and plays natural; this is a capture-time perf issue only. Lower IAI.Capture.Fps or run packaged to speed the live capture."),
				(double)VideoFps / Ratio, VideoFps, Ratio, VideoFps);
		}
		else
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture: sustaining ~%.1f of %d fps (ratio %.2f) Ã¢â‚¬â€ the video will be stamped at the true rate; lower IAI.Capture.Fps or run a packaged build."),
				(double)VideoFps / Ratio, VideoFps, Ratio);
		}
	}
}

void UAnomalyCaptureSubsystem::ComputeRunPacing()
{
	LastRunPacing = FLastRunPacing();
	LastRunPacing.bPaced = bPaceCapture;
	LastRunPacing.TargetFps = (double)VideoFps;
	LastRunPacing.SustainedWallFps = (double)VideoFps;
	LastRunPacing.SpeedRatio = 1.0;
	LastRunPacing.StampedFps = (double)VideoFps;
	GameClockSpeedRatio = 1.0;

	const double GameSpan = ComputeNominalGameSpan();
	const double WallSpan = LastArmWallSeconds - FirstArmWallSeconds;
	const double GameClockSpan = LastFrameTimeSeconds - FirstFrameTimeSeconds;
	if (SessionFrameIndex < 2 || FirstFrameTimeSeconds < 0.0 || FirstArmWallSeconds < 0.0
		|| GameSpan <= KINDA_SMALL_NUMBER || WallSpan <= KINDA_SMALL_NUMBER)
	{
		return;
	}

	LastRunPacing.bValid = true;
	LastRunPacing.SpeedRatio = WallSpan / GameSpan;
	LastRunPacing.SustainedWallFps = (double)VideoFps / LastRunPacing.SpeedRatio;
	if (GameClockSpan > KINDA_SMALL_NUMBER)
	{
		GameClockSpeedRatio = WallSpan / GameClockSpan;
	}

	const int32 SpanTicks = TicksAtLastArm - TicksAtFirstArm + 1;
	const int32 WrittenFrames = FramesWritten;
	const bool bLossy = WrittenFrames >= 2 && SpanTicks >= 2 && WrittenFrames != SpanTicks;
	const double GameStamp = bLossy
		? FMath::RoundToDouble((double)VideoFps * (double)(WrittenFrames - 1) / (double)(SpanTicks - 1) * 1000.0) / 1000.0
		: (double)VideoFps;
	if (bLossy)
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(m56): %d frame(s) written over a span of %d tick(s) - the fps stamp follows the WRITTEN frames ")
			TEXT("(game clock: target x (written-1)/(span-1) = %.3f), so the assembled video still lasts as long as the time it ")
			TEXT("covers. run_summary.frames_dropped names every missing tick and its cause."),
			WrittenFrames, SpanTicks, GameStamp);
	}

	if (ContentClock == EContentClock::Game)
	{
		LastRunPacing.StampedFps = GameStamp;
		if (LastRunPacing.SpeedRatio > 1.0 + GFpsStampTolerance)
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture: live capture ran slow (sustained %.3f of target %d fps, ratio %.3f) Ã¢â‚¬â€ video.fps stamped at target %d and plays natural; the slowness is a capture-time performance issue, not a video defect."),
				LastRunPacing.SustainedWallFps, VideoFps, LastRunPacing.SpeedRatio, VideoFps);
		}
	}
	else
	{
		LastRunPacing.StampedFps = GameStamp;
		if (LastRunPacing.SpeedRatio > 1.0 + GFpsStampTolerance)
		{
			LastRunPacing.StampedFps = bLossy
				? FMath::RoundToDouble((double)(WrittenFrames - 1) / WallSpan * 1000.0) / 1000.0
				: FMath::RoundToDouble(LastRunPacing.SustainedWallFps * 1000.0) / 1000.0;
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture: could not hold %d fps wall-clock (sustained %.3f fps, ratio %.3f) Ã¢â‚¬â€ video.fps stamped at the true rate %.3f."),
				VideoFps, LastRunPacing.SustainedWallFps, LastRunPacing.SpeedRatio, LastRunPacing.StampedFps);
		}
		else if (LastRunPacing.SpeedRatio < 1.0 - GFpsStampTolerance)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture: ran faster than %d fps wall-clock (ratio %.3f, pace=%s) Ã¢â‚¬â€ video.fps stays %d."),
				VideoFps, LastRunPacing.SpeedRatio, bPaceCapture ? TEXT("on") : TEXT("off"), VideoFps);
		}
	}

	UE_LOG(LogAnomalyCapture, Log,
		TEXT("Capture: pacing=%s | clock=%s | target=%d fps | sustained=%.3f fps | ratio=%.3f | stamped=%.3f | legacyRatio=%.7f | armTicks=%d."),
		bPaceCapture ? TEXT("on") : TEXT("off"),
		ContentClock == EContentClock::Game ? TEXT("game") : TEXT("wall"), VideoFps,
		LastRunPacing.SustainedWallFps, LastRunPacing.SpeedRatio, LastRunPacing.StampedFps,
		GameClockSpeedRatio, TicksAtLastArm - TicksAtFirstArm);
}

#if ANOMALY_CAPTURE
static bool MaskStateProvidesMeasurement(EAnomalyMaskState State)
{
	switch (State)
	{
	case EAnomalyMaskState::MeasuredZero:    return true;
	case EAnomalyMaskState::MeasuredNonZero: return true;
	default:                                 return false;
	}
}

static bool MaskStateVetoes(EAnomalyMaskState State)
{
	return State == EAnomalyMaskState::MeasuredZero;
}

static bool AnyTranslucentSlotOnTaggedComponents(const AActor* Actor, int32& OutTranslucentSlots, int32& OutTotalSlots, bool& bOutKnown)
{
	OutTranslucentSlots = 0;
	OutTotalSlots = 0;
	bOutKnown = false;
	if (!Actor)
	{
		return false;
	}

	int32 RenderableComponents = 0;
	TInlineComponentArray<UPrimitiveComponent*> Prims;
	const_cast<AActor*>(Actor)->GetComponents(Prims);
	for (const UPrimitiveComponent* Prim : Prims)
	{
		if (!AnomalyViewport::IsRenderableComponent(Prim))
		{
			continue;
		}
		++RenderableComponents;
		const int32 NumSlots = Prim->GetNumMaterials();
		for (int32 SlotIndex = 0; SlotIndex < NumSlots; ++SlotIndex)
		{
			const UMaterialInterface* Mat = Prim->GetMaterial(SlotIndex);
			if (!Mat)
			{
				continue;
			}
			++OutTotalSlots;
			if (IsTranslucentBlendMode(Mat->GetBlendMode()))
			{
				++OutTranslucentSlots;
			}
		}
	}

	bOutKnown = (RenderableComponents > 0) && (OutTotalSlots > 0);
	return bOutKnown && OutTranslucentSlots > 0;
}

static bool AccumEventManifested(const FSessionEventAccum& Ev)
{
	bool bKnownId = false;
	if (ResolveAnomalyActiveSource(Ev.Id, bKnownId) == EAnomalyActiveSource::FireWindow)
	{
		return true;
	}
	for (const TPair<int32, uint8>& Pair : Ev.ActiveByIndex)
	{
		if (Pair.Value)
		{
			return true;
		}
	}
	return false;
}
#endif

void UAnomalyCaptureSubsystem::FinishRun(bool bLogLine)
{
	OpenConditionWindow();
	SampleDeferredActiveState();
	CloseConditionWindow();
#if ANOMALY_CAPTURE
	const bool bDeferM55Closure = bRenderTruthRun && Async.IsValid() && Async->ObserveQueue.Num() > 0;
	if (Async.IsValid() && Async->ChangeStage.IsValid() && !bDeferM55Closure)
	{
		if (bDeinitializing) { Async->ChangeStage->EndEvents(TEXT("teardown")); }
		Async->ChangeStage->BeginClosure();
	}
	if (bRenderTruthRun && Async.IsValid())
	{
		if (const UAnomalyAutoInjectorSubsystem* CutAuto = ResolveAuto())
		{
			int32 LiveCut = 0;
			for (const FAutoLiveFireInfo& F : CutAuto->GetLiveFires())
			{
				if (IsRenderTruthFire(F))
				{
					++LiveCut;
				}
			}
			if (LiveCut > 0)
			{
				Async->LiveWindowCut += LiveCut;
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m52): LIVE WINDOW CUT - the run is ending (frame cap, stop or teardown) while %d m52 event(s) ")
					TEXT("are still LIVE. Each is given a restore trail before the revert, so it is counted as unresolved at ")
					TEXT("the end and CARRIED into the next run instead of being forgotten. Counted in ")
					TEXT("run_summary.stuck_mip_live_window_cut."),
					LiveCut);
				OpenStuckMipTrails();
			}
		}
	}
#endif

	if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
	{
		Auto->RevertAllLiveFires();
	}
	AnomalyTexCorrupt::EndWarmDraw();
	AnomalyStuckMip::ResetWorldTextureCache();
	AnomalyTexCorrupt::RestoreBenchAssetSlotMid(TEXT("run end"));

	const bool bWroteSession = bRunBegun;

	if (bWroteSession)
	{
		if (bAsyncCapture)
		{
			DrainAsyncToCompletion();
		}

		if (bRenderTruthRun && Async.IsValid())
		{
			FlushObserveQueue(true);
			if (bDeferM55Closure && Async->ChangeStage.IsValid())
			{
				if (bDeinitializing) { Async->ChangeStage->EndEvents(TEXT("teardown")); }
				Async->ChangeStage->BeginClosure();
			}
			for (const FAnomalyCaptureAsyncState::FStuckTrail& Trail : Async->Trails)
			{
				if (Trail.Window.StillAttached())
				{
					++Async->RestoreUnresolvedAtEnd;
					++Async->RestoreCarriedAtEnd;
					UE_LOG(LogAnomalyCapture, Warning,
						TEXT("Capture(m52): RESTORE UNRESOLVED AT RUN END event=%s target=%s - the capture ended before a ")
						TEXT("render record showed every held texture back at its baseline. Every captured frame up to the ")
						TEXT("end was labelled from its own record, so nothing was labelled clean by the cut. The event is ")
						TEXT("CARRIED: its reservation and m52 refusal persist, and the next capture run re-attaches it. Counted ")
						TEXT("in run_summary.stuck_mip_restore_unresolved_at_end and stuck_mip_restore_carried_at_end."),
						*Trail.Key, *Trail.Fire.Target);
				}
			}
			Async->MaskDeferredDropped += Async->DeferredMasks.Num();
			Async->DeferredMasks.Reset();
		}
		if (Async.IsValid())
		{
			CarryLabelSyncAcrossRun(*Async, SessionFrameIndex - 1);
		}

		RevertSessionGlobals();
		AnomalyDefaults::ReleaseLodAllowSkeletalLatch();
		AnomalyLodTrigger::EndNaturalCaptureSession(GetWorld(), bDeinitializing ? TEXT("world_teardown") : TEXT("run_stop"), bDeinitializing);
		if (bNaturalLodPollOverridden)
		{
			AnomalyViewport::SetPollRadius(SavedNaturalLodPollRadius);
			bNaturalLodPollOverridden = false;
		}
		AnomalyLodTrigger::SetCaptureRenderRecord(GetWorld(), AnomalyLodTrigger::ECaptureRenderRecord::Unknown);

		ComputeRunPacing();

		int32 MaskProbeArms = 0;
		int32 MaskResidualDiscards = 0;
		int32 MaskNoPassDiscards = 0;
		if (bMaskMeasure && Async.IsValid() && Async->MaskExtension.IsValid())
		{
			Async->MaskExtension->EnqueueDrain(true);
			FlushRenderingCommands();
			Async->MaskMeasure.CollectResults(Async->MaskExtension.Get());
			MaskProbeArms = Async->MaskMeasure.TotalProbeArms();
			MaskResidualDiscards = Async->MaskMeasure.TotalResidualDiscards();
			MaskNoPassDiscards = Async->MaskMeasure.TotalNoPassDiscards();
		}

		{
			const int32 AsyncResamples = (Async.IsValid() && Async->Writer.IsValid())
				? Async->Writer->GetResamplesPerformed() : 0;
			const int32 AsyncMismatches = (Async.IsValid() && Async->Writer.IsValid())
				? Async->Writer->GetDimMismatches() : 0;
			int32 FirstW = 0, FirstH = 0;
			if (Async.IsValid() && Async->Writer.IsValid())
			{
				Async->Writer->GetFirstWrittenSize(FirstW, FirstH);
			}
			if (FirstW <= 0 || FirstH <= 0)
			{
				FirstW = SyncFirstWrittenW;
				FirstH = SyncFirstWrittenH;
			}
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m28): RESAMPLE SUMMARY resamples_performed=%d framesWritten=%d ")
				TEXT("requestedOutputHeight=%d source=%s firstWrittenFrame=%dx%d dimMismatches=%d. ")
				TEXT("resamples_performed is INTERNAL/LOG ONLY and is deliberately NOT written to ")
				TEXT("run_summary.json. On a NATIVE run it must be EXACTLY 0; on a downscaled run it must ")
				TEXT("EXACTLY equal framesWritten."),
				AsyncResamples + SyncResamplesPerformed, FramesWritten,
				EffectiveOutputHeight, DescribeOutputHeightSource(),
				FirstW, FirstH, AsyncMismatches + SyncDimMismatches);
		}

		VetoedEvents = 0;
		VetoedEventIds.Reset();
		TranslucentVetoes = 0;
		TranslucencyUnknownVetoes = 0;
		int32 CountedEventsBefore = Async.IsValid() ? Async->SessionEvents.Num() : 0;
		if (bMaskMeasure && Async.IsValid())
		{
			for (int32 i = Async->SessionEvents.Num() - 1; i >= 0; --i)
			{
				const FSessionEventAccum& Ev = Async->SessionEvents[i];
				const bool bManifested = AccumEventManifested(Ev);
				const FAnomalyMaskRecord* Rec =
					Async->MaskMeasure.FindRecord(Ev.Id, Ev.Target, Ev.StartFrame);

				FString ArmCounts;
				if (Rec)
				{
					for (int32 c : Rec->PerArmCounts)
					{
						ArmCounts += FString::Printf(TEXT("%s%d"), ArmCounts.IsEmpty() ? TEXT("") : TEXT(","), c);
					}
				}
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("Capture(mask): M26 VETO-READ id=%s target=%s startFrame=%llu manifested=%d record=%d ")
					TEXT("tag=%d state=%s arms=%d resolved=%d contributed=%d armsDeferred=%d awaitLabelled=%d ")
					TEXT("maxCount=%d counts=[%s] vetoes=%d - the numbers the m26 veto decides on, printed for ")
					TEXT("EVERY event and not only for removed ones, because the comparison that matters is a ")
					TEXT("zero against a non-zero on the same actor. counts is this tag's count on each ")
					TEXT("CONTRIBUTING frame in order; maxCount is their MAX and is the only value the rule reads. ")
					TEXT("The veto is ZERO-ONLY: it fires iff the event is manifested AND its state is ")
					TEXT("MEASURED_ZERO. There is no ratio and no threshold. armsDeferred counts ticks on which ")
					TEXT("the labelled window was not open and no arm was issued - it is a DIAGNOSTIC and gates ")
					TEXT("nothing. record=0 means no mask record exists for this event at all, which is ")
					TEXT("NOT_MEASURED and ADMITS."),
					*Ev.Id.ToString(), *Ev.Target, Ev.StartFrame, bManifested ? 1 : 0, Rec ? 1 : 0,
					Rec ? (int32)Rec->Tag : 0,
					Rec ? LexToStringAnomalyMaskState(Rec->State) : TEXT("NO_RECORD"),
					Rec ? Rec->ArmsIssued : 0, Rec ? Rec->ArmsResolved : 0, Rec ? Rec->FramesContributed : 0,
					Rec ? Rec->ArmsDeferred : 0, (Rec && Rec->bAwaitLabelled) ? 1 : 0,
					Rec ? Rec->MaxCount : 0, *ArmCounts,
					(bManifested && Rec && MaskStateVetoes(Rec->State)) ? 1 : 0);

				if (!bManifested)
				{
					continue;
				}
				if (!Rec || !MaskStateVetoes(Rec->State))
				{
					continue;
				}
				int32 TranslucentSlots = 0;
				int32 TotalSlots = 0;
				bool bTranslucencyKnown = false;
				const bool bAnyTranslucent = AnyTranslucentSlotOnTaggedComponents(
					Rec->TargetActor.Get(), TranslucentSlots, TotalSlots, bTranslucencyKnown);
				if (!bTranslucencyKnown)
				{
					++TranslucencyUnknownVetoes;
				}
				else if (bAnyTranslucent)
				{
					++TranslucentVetoes;
				}

				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("VETOED-OBJECT target=%s asset=%s componentClass=%s state=%s maxCount=%d ")
					TEXT("translucency=%s translucentSlots=%d/%d anomaly=%s startFrame=%llu"),
					*Ev.Target,
					Ev.NodeAssetName.IsEmpty() ? TEXT("(none)") : *Ev.NodeAssetName,
					Ev.NodeComponentClass.IsEmpty() ? TEXT("(none)") : *Ev.NodeComponentClass,
					LexToStringAnomalyMaskState(Rec->State),
					Rec->MaxCount,
					bTranslucencyKnown ? (bAnyTranslucent ? TEXT("TRANSLUCENT") : TEXT("opaque")) : TEXT("UNKNOWN"),
					TranslucentSlots, TotalSlots,
					*Ev.Id.ToString(), Ev.StartFrame);

				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(mask): M26S3 VETO id=%s target=%s startFrame=%llu state=%s - the target was ")
					TEXT("MEASURED and contributed ZERO drawn pixels, so this event is removed from ")
					TEXT("annotation.json before it is written. The captured FRAMES are NOT un-written (L1). ")
					TEXT("NOT_MEASURED is never vetoed, and a measured NON-ZERO count is never vetoed however ")
					TEXT("small it is - the rule is zero-only and there is no ratio or threshold."),
					*Ev.Id.ToString(), *Ev.Target, Ev.StartFrame,
					LexToStringAnomalyMaskState(Rec->State));
				VetoedEventIds.Add(FString::Printf(TEXT("%s@%llu|%s"), *Ev.Id.ToString(), Ev.StartFrame, *Ev.Target));
				Async->SessionEvents.RemoveAt(i);
				++VetoedEvents;
			}
		}

		WriteSessionAnnotationFile();

		if (bMaskMeasure && Async.IsValid())
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(mask): M27 VETO SUMMARY vetoedEvents=%d translucentVetoes=%d ")
				TEXT("translucencyUnknownVetoes=%d - one line per removed object was logged above, each prefixed ")
				TEXT("with the single grep token named in client-delivery.md; ")
				TEXT("a vetoed event leaves NO trace in annotation.json, so those lines and vetoed_events are the ")
				TEXT("only record. translucentVetoes counts vetoes whose target carried at least one TRANSLUCENT ")
				TEXT("material slot: on UE 5.1 such a target cannot write custom depth unless its material ticks ")
				TEXT("Allow Custom Depth Writes, so its zero may mean the mask could not see it rather than that ")
				TEXT("it drew nothing. UNKNOWN is counted SEPARATELY and is NOT the same as opaque. Both counters ")
				TEXT("are DIAGNOSTIC - they feed nothing, gate nothing, and must never become a filter."),
				VetoedEvents, TranslucentVetoes, TranslucencyUnknownVetoes);
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(mask): M26S3 G-11 countedEventsBefore=%d countedEventsAfter=%d vetoedEvents=%d ")
				TEXT("nonManifestedEvents=%d - the two counters are DISJOINT by construction: manifested is ")
				TEXT("evaluated FIRST and a non-manifested event is NEVER vetoed. non_manifested_events means ")
				TEXT("'the hide never showed in pixels'; vetoed_events means 'the target contributed no pixels ")
				TEXT("to hide'. A CERTIFYING leg with fewer than 3 counted events AFTER the veto is INVALID and ")
				TEXT("must be reported as invalid, never graded on the reduced set. A demonstration leg that ")
				TEXT("vetoes everything is the veto WORKING, not a validity failure - the distinction is the ")
				TEXT("leg's ROLE, fixed before it runs."),
				CountedEventsBefore, Async->SessionEvents.Num(), VetoedEvents, NonManifestedEvents);
		}

		AnomalyLabel::FRingTelemetry RingTelemetry;
		if (bSveCapture)
		{
			const AnomalySveKeyRing::FCounters Ring = AnomalySveKeyRing::GetCounters();
			RingTelemetry.Published = Ring.Published;
			RingTelemetry.Consumed = Ring.Consumed;
			RingTelemetry.Missed = Ring.Missed;
			RingTelemetry.Wrapped = Ring.Wrapped;
			RingTelemetry.Corrupted = Ring.Corrupted;
			RingTelemetry.WantedMatches = Ring.WantedMatches;
		}

		PatternExcludedTargets = AnomalyViewport::GetTargetExclusionCount();
		if (PatternExcludedTargets > 0)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture: %d distinct actor(s) were REFUSED as injection candidates by the target-exclusion ")
				TEXT("patterns (%s) during this run Ã¢â‚¬â€ see the EXCLUDED-TARGET lines above for which, and which ")
				TEXT("pattern matched each. This counts DISTINCT ACTORS refused at the selection chokepoint, not ")
				TEXT("anomalies that would otherwise have fired."),
				PatternExcludedTargets, *AnomalyDefaults::DescribeExcludedTargetPatterns());
		}

		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m58): TERRAIN SUMMARY blink_terrain_events=%d terrain_unlabelable_refusals=%d (rules: %s). ")
			TEXT("A refusal is a blinking fire on ENGINE LANDSCAPE that was not applied because its event could not be ")
			TEXT("labelled to the product standard (no mask, wrong box); see the REFUSED-TERRAIN lines. A zero is a READING ")
			TEXT("only if a terrain target was fired at all."),
			BlinkTerrainEvents, AnomalyTerrain::GetUnlabelableRefusalCount(), *AnomalyTerrain::DescribeRules());
		if (AnomalyTerrainRule::WarnEveryBlinkWasTerrain(BlinkEventsInRun, BlinkTerrainEvents))
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m58): EVERY blink event of this run (%d of %d) was labelled terrain_disappear_reappear. Terrain is ")
				TEXT("normally a minority of blink targets, so check the terrain rules (%s): an over-broad pattern (for example ")
				TEXT("'SM_') marks every mesh as terrain. The labels were written as decided; nothing was changed."),
				BlinkTerrainEvents, BlinkEventsInRun, *AnomalyTerrain::DescribeRules());
		}

		TranslucentOnlyExcludedTargets = AnomalyViewport::GetTranslucentOnlyExclusionCount();
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m49): TRANSLUCENT-ONLY EXCLUSION = %d distinct actor(s) refused as AUTO-POOL candidates ")
			TEXT("this run, setting %s. A zero here is a READING only if the run met such an actor at all; see the ")
			TEXT("EXCLUDED-TRANSLUCENT lines for which. The rule uses the SAME shared predicate as the census's ")
			TEXT("EXCLUDED(translucent) verdict, so selection and the census cannot drift apart. G140 BOUNDARY: this ")
			TEXT("changes which targets a given seed picks, so an auto-pool run is non-comparable across it."),
			TranslucentOnlyExcludedTargets, *AnomalyDefaults::DescribeAllowTranslucentOnlyTargets());

		HiddenExcludedTargets = AnomalyViewport::GetHiddenExclusionCount();
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(096-07): HIDDEN EXCLUSION = %d distinct actor(s) in view that the game keeps hidden were refused as ")
			TEXT("candidates (reason target_hidden; see the EXCLUDED-HIDDEN lines). A targeted fire on such an actor is refused ")
			TEXT("the same way. A zero is a reading only if the run met such an actor."),
			HiddenExcludedTargets);

		HlodProxyExcludedTargets = AnomalyViewport::GetHlodProxyExclusionCount();
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(096-07): HLOD PROXY EXCLUSION = %d distinct proxy actor(s) in view refused as candidates (reason ")
			TEXT("hlod_proxy; see the EXCLUDED-HLOD-PROXY lines). Rule: %s."),
			HlodProxyExcludedTargets, *AnomalyViewport::DescribeHlodRule());

		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(090-05): NANITE TARGETS REFUSED = %d distinct actor(s) (%d refusal(s)) as nanite_unmaskable ")
			TEXT("this run, setting %s. A refused target draws at least one Nanite primitive, which on UE 5.1 writes no ")
			TEXT("custom depth, so its mask could not be made; it was skipped before apply in the auto-pool, a targeted ")
			TEXT("fire or ApplyAnomaly. See the REFUSED-NANITE lines for which. A zero is a READING only if a Nanite ")
			TEXT("target was on screen at all; census_unmeasurable_nanite says whether such a candidate existed."),
			AnomalyViewport::GetNaniteRefusalCount(), AnomalyViewport::GetNaniteRefusalAttempts(),
			*AnomalyDefaults::DescribeAllowNaniteTargets());
		if (AnomalyViewport::GetNaniteProbeMissingRefusals() > 0)
		{
			UE_LOG(LogAnomalyCapture, Error,
				TEXT("Capture(090-09): NANITE PROBE MISSING - %d target refusal(s) as nanite_probe_missing this run. With ")
				TEXT("IAI.Targets.AllowNanite 0 a target is admitted only when the Nanite classifier is registered; it was not, ")
				TEXT("so those targets were refused (fail closed). run_summary.refused_nanite_probe_missing carries the count."),
				AnomalyViewport::GetNaniteProbeMissingRefusals());
		}

		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m50): TAG-OWNER VIOLATIONS = %d captured frame(s) on which one stencil value was on ")
			TEXT("more than one actor. The per-frame TAG-OWNERS lines carry the whole ownership map and are ")
			TEXT("read by the m50 single-owner gate. A 0 here is a READING and not a pass on its own - the ")
			TEXT("gate is proven able to fire by IAI.Bench.ForceTagCollision, because MASK-TIE passed this ")
			TEXT("defect for two milestones."),
			TagOwnerViolations);

		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m50): UNMEASURABLE TARGETS ADMITTED = %d event record(s) never armed because the ")
			TEXT("target was known unmeasurable before the fire, and censusHeadroomStops = %d batch(es) cut ")
			TEXT("short to keep %d stencil value(s) free for the event allocator. An admitted-unmeasurable ")
			TEXT("event ships with observability_measured false; it is NOT a claim the anomaly was visible. ")
			TEXT("A zero on the first counter is a READING, not a pass - on a host with no Nanite it is the ")
			TEXT("correct answer, and census_unmeasurable_nanite is what says whether such a target exists."),
			Async.IsValid() ? Async->MaskMeasure.NumKnownUnmeasurable() : 0,
			(bCensusEffective && Async.IsValid()) ? Async->Census.GetCounters().HeadroomStops : 0,
			FAnomalyCensus::EventTagHeadroom);

		if (BenchCensusMaskDumpFrames > 0)
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(bench): CENSUS MASK DUMP requested=%d written=%d. A written count of 0 with a ")
				TEXT("non-zero request means NO census batch was collected with pixels this run - that is ")
				TEXT("BLINDNESS, not a null result, and any downstream reading taken from an empty ")
				TEXT("census_mask/ folder must be reported as unrunnable."),
				BenchCensusMaskDumpFrames, BenchCensusMaskDumpsWritten);
		}

		AnomalyLabel::FTickPinTelemetry TickPinReport;
		TickPinReport.bCompiled = AnomalyTickPin::bCompiled;
		TickPinReport.bApplied = bTickPinApplied;
		TickPinReport.Saved = TickPinSaved;
		TickPinReport.Reasserts = TickPinReasserts;
		TickPinReport.GameTicks = CaptureGameTicks;

		FAnomalyReadbackLayout DrainLayout;
		if (Async.IsValid())
		{
			if (bSveCapture && Async->SveCapturer.IsValid())
			{
				DrainLayout = Async->SveCapturer->GetReadbackLayout();
			}
			else if (Async->Capturer.IsValid())
			{
				DrainLayout = Async->Capturer->GetReadbackLayout();
			}
		}

		AnomalyLabel::FReadbackLayoutTelemetry LayoutReport;
		if (DrainLayout.bValid)
		{
			LayoutReport.SourceExtentX = DrainLayout.SourceExtent.X;
			LayoutReport.SourceExtentY = DrainLayout.SourceExtent.Y;
			LayoutReport.RectMinX = DrainLayout.Rect.Min.X;
			LayoutReport.RectMinY = DrainLayout.Rect.Min.Y;
			LayoutReport.RectMaxX = DrainLayout.Rect.Max.X;
			LayoutReport.RectMaxY = DrainLayout.Rect.Max.Y;
			LayoutReport.W = DrainLayout.W;
			LayoutReport.H = DrainLayout.H;
			LayoutReport.BufferHeight = DrainLayout.BufferHeight;
			LayoutReport.RowPitchInPixels = DrainLayout.RowPitchInPixels;
			LayoutReport.Format = DrainLayout.Format;
		}

		DestroyMaskPairingProbe();
		RestoreBenchTeleports();

		AnomalyLabel::FTargetMaskTelemetry TargetMaskReport;
		if (bTargetMaskEffective)
		{
			if (Async.IsValid() && Async->MaskExtension.IsValid())
			{
				ReleaseTargetMaskSelfTags();
				for (int32 Attempt = 0; Attempt < 8 && TargetMaskPendingSessionIndex.Num() > 0; ++Attempt)
				{
					Async->MaskExtension->EnqueueDrain(true);
					FlushRenderingCommands();
					ServiceTargetMask();
				}
			}
			ProcessCompletedFrames();
			if (TargetMaskPendingSessionIndex.Num() > 0)
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m43): %d target-mask readback(s) were STILL PENDING after the bounded final ")
					TEXT("drain (8 attempts, each EnqueueDrain(final) + FlushRenderingCommands). Those frames ")
					TEXT("carry mask_file:null - NOT MEASURED, which is a different fact from a blank mask. ")
					TEXT("The number is reported rather than forced: holding a handle into teardown to chase it ")
					TEXT("is the leak shape m38 gate (iii) exists to catch."),
					TargetMaskPendingSessionIndex.Num());
			}
			for (const TPair<uint64, int32>& Pair : TargetMaskPendingSessionIndex)
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m43): UNAVAILABLE session_index %d (id=%llu) - its mask readback never ")
					TEXT("arrived. Its labels row says mask_file:null - NOT MEASURED, which is a different ")
					TEXT("fact from a blank mask."),
					Pair.Value, Pair.Key);
			}
			TargetMaskUnavailable += TargetMaskPendingSessionIndex.Num();
			TargetMaskPendingSessionIndex.Reset();
			TargetMaskPendingTags.Reset();
			TargetMaskPendingTagEvent.Reset();

			const int32 Residual = FramesWritten - (TargetMaskMeasured + TargetMaskHiddenBlank + TargetMaskUnavailable);
			if (Residual > 0)
			{
				TargetMaskUnavailable += Residual;
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m43): %d captured frame(s) never reached a target-mask decision at all - a sync ")
					TEXT("fallback grab, or a captured frame whose tick did not run the mask block. Counted as ")
					TEXT("UNAVAILABLE, never as blank: a blank asserts MEASURED AND NOTHING VISIBLE, and asserting ")
					TEXT("that about a frame we did not measure is worse than writing no file at all."),
					Residual);
			}

			TArray<AnomalyLabel::FTargetMaskMapEntry> MapEntries;
			if (Async.IsValid())
			{
				for (const FAnomalyMaskRecord& R : Async->MaskMeasure.GetRecords())
				{
					AnomalyLabel::FTargetMaskMapEntry E;
					E.MaskValue = (int32)R.Tag;
					E.EventId = FString::Printf(TEXT("%s@%llu"), *R.Id.ToString(), R.StartFrame);
					E.TargetName = R.Target;
					E.AnomalyType = R.Id.ToString();
					const int32* First = TargetMaskFirstFrame.Find(E.EventId);
					const int32* Last = TargetMaskLastFrame.Find(E.EventId);
					E.FirstFrame = First ? *First : -1;
					E.LastFrame = Last ? *Last : -1;
					MapEntries.Add(E);
				}
			}
			AnomalyLabel::WriteTargetMaskMap(RunDir, MapEntries);

			const int32 MaskPngsDropped = (Async.IsValid() && Async->Writer.IsValid()) ? Async->Writer->GetMasksDropped() : 0;
			TargetMaskReport.Measured = FMath::Max(0, TargetMaskMeasured - MaskPngsDropped);
			TargetMaskReport.HiddenBlank = TargetMaskHiddenBlank;
			TargetMaskReport.Unavailable = TargetMaskUnavailable + MaskPngsDropped;

			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m43): TARGET MASK SUMMARY measured=%d hiddenBlank=%d unavailable=%d tagFlips=%d ")
				TEXT("(measured + hiddenBlank should equal the captured frame count; unavailable is frames whose ")
				TEXT("readback never arrived and whose labels row says mask_file:null). tagFlips counts the ")
				TEXT("target mask's OWN stencil tag applications and restores on live targets - one flip queues a ")
				TEXT("deferred render-proxy recreate. NAMED LIMITATION of m43: that churn is per fire-active ")
				TEXT("frame, and m42 (persist tags, rotate values in place) is its fix. Its effect on PIXELS is ")
				TEXT("UNMEASURED - the count is reported so the cost is visible, not so it can be claimed harmless."),
				TargetMaskMeasured, TargetMaskHiddenBlank, TargetMaskUnavailable, TargetMaskTagFlips);
			if (Async.IsValid() && Async->MaskExtension.IsValid())
			{
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("Capture(mask): ARM HOLD SUMMARY holds=%d familiesWithoutBound=%d - a hold is a mask arm left pending ")
					TEXT("because the family rendering at the time began before the arm was made; it is served by its own frame's ")
					TEXT("render instead. familiesWithoutBound counts renders that carried no arm bound and served every pending arm."),
					Async->MaskExtension->NumArmsHeldForOwnFamily(), Async->MaskExtension->NumFamiliesWithoutBound());
			}
		}
		else if (bTargetMask)
		{
			TargetMaskReport.Unavailable = FramesWritten;
		}

		AnomalyLabel::FShaderReadinessTelemetry ShaderReadinessReport;
		ShaderReadinessReport.PrewarmMs = ShaderPrewarmMs;
		ShaderReadinessReport.PrewarmMaterials = ShaderPrewarmMaterials;
		ShaderReadinessReport.PrewarmIncomplete = ShaderPrewarmIncomplete;
		ShaderReadinessReport.FramesShadersPending = FramesShadersPending;
		if (FramesShadersPending > 0)
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m47): %d of %d captured frame(s) were ARMED WHILE AN ANOMALY SWAP MATERIAL'S ")
				TEXT("SHADER MAP WAS INCOMPLETE (labels.jsonl render_state='shaders_pending'). On such a frame ")
				TEXT("the target resolves through the engine fallback instead of the material the label names, ")
				TEXT("so an anomaly labelled present may not look the way the label says. These frames are ")
				TEXT("COUNTED, never silently labelled clean. NOTE the counter keys on THIS PLUGIN'S materials, ")
				TEXT("not on the global compile queue: GetNumRemainingJobs() is process-wide and is routinely ")
				TEXT("non-zero for the whole of an editor run while our materials are perfectly complete, so ")
				TEXT("gating on it would mark every frame of every editor leg."),
				FramesShadersPending, FramesWritten);
		}

		AnomalyLabel::FObservabilityTelemetry ObservabilityReport;
		ObservabilityReport.ObservableFrames = ObservableFramesTotal;
		ObservabilityReport.FramesConditionLost = FramesConditionLost;
		ObservabilityReport.ObservableMinPixels = ObservableMinPixels;

	const AnomalyStuckMip::FRunStats StuckMipStats = AnomalyStuckMip::GetRunStats();
	AnomalyLabel::FStuckMipTelemetry StuckMipReport;
	StuckMipReport.FiresApplied = StuckMipStats.FiresApplied;
	StuckMipReport.HoldFires = StuckMipStats.HoldFires;
	StuckMipReport.ProxyFires = StuckMipStats.ProxyFires;
	StuckMipReport.TexturesHeld = StuckMipStats.TexturesHeld;
	StuckMipReport.FramesHeld = StuckMipFramesHeld;
	StuckMipReport.RefusedShared = StuckMipStats.RefusedShared;
	StuckMipReport.RefusedNotStreamable = StuckMipStats.RefusedNotStreamable;
	StuckMipReport.RefusedVirtual = StuckMipStats.RefusedVirtual;
	StuckMipReport.RefusedImperceptible = StuckMipStats.RefusedImperceptible;
	StuckMipReport.RefusedTooSmallForRatio = StuckMipStats.RefusedTooSmallForRatio;
	StuckMipReport.RefusedNoEligibleTextures = StuckMipStats.RefusedNoEligibleTextures;
	StuckMipReport.RefusedNotRestored = StuckMipStats.RefusedNotRestored;
	StuckMipReport.RefusedAlreadyHeld = StuckMipStats.RefusedAlreadyHeld;
	StuckMipReport.RestoreTimeouts = StuckMipStats.RestoreTimeouts;
	StuckMipReport.RestoreFramesMax = StuckMipStats.RestoreFramesMax;
	StuckMipReport.TexturesAwaitingRestore = StuckMipStats.TexturesAwaitingRestore;
	StuckMipReport.HoldTimeouts = DeferredOnsetTimeouts;
	StuckMipReport.OnsetPrerollMax = DeferredOnsetPrerollMax;
	StuckMipReport.RevertOnDestroy = StuckMipStats.RevertOnDestroy;
	StuckMipReport.UnverifiedAtTeardown = StuckMipStats.UnverifiedAtTeardown;
	StuckMipReport.LabelSource = StuckMipStats.ProxyFires > 0
		? (StuckMipStats.HoldFires > 0 ? TEXT("per_event_route") : TEXT("proxy_installed_fire_window"))
		: (bRenderTruthRun ? TEXT("render_record")
			: (GBenchStuckMipLegacyTiming ? TEXT("gt_mirror_legacy_bench") : TEXT("refused_no_render_record")));
	StuckMipReport.SettleTailSetting = StuckMipSettleTailFrames;
	StuckMipReport.RefusedSharedWorld = StuckMipStats.RefusedSharedWorld;
	StuckMipReport.RefusedBaselinePending = StuckMipStats.RefusedBaselinePending;
	StuckMipReport.RestoreTrackedWhileBusy = StuckMipStats.RestoreTrackedWhileBusy;
	StuckMipReport.PurityEnumerationMsMax = StuckMipStats.PurityEnumerationMsMax;
	{
		TArray<float> ScanMs = StuckMipStats.HoldMonitorScanMs;
		ScanMs.Sort();
		const AnomalyStuckMipWindow::FCostSummary Cost =
			AnomalyStuckMipWindow::SummarizeCost(ScanMs.GetData(), ScanMs.Num(), StuckMipStats.HoldMonitorScanMsSum);
		StuckMipReport.HoldMonitorScans = StuckMipStats.HoldMonitorScans;
		StuckMipReport.HoldMonitorMsMean = Cost.MeanMs;
		StuckMipReport.HoldMonitorMsP95 = Cost.P95Ms;
		StuckMipReport.HoldMonitorMsMax = Cost.MaxMs;
		StuckMipReport.HoldMonitorComponentsWalkedMax = StuckMipStats.HoldMonitorComponentsWalkedMax;
		StuckMipReport.HoldMonitorUnregisteredWatchedMax = StuckMipStats.HoldMonitorUnregisteredWatchedMax;
		StuckMipReport.HoldMonitorRegistrationRejudges = StuckMipStats.HoldMonitorRegistrationRejudges;
		StuckMipReport.HoldMonitorDirtyRequeued = StuckMipStats.HoldMonitorDirtyRequeued;
		StuckMipReport.StreamerFences = StuckMipStats.StreamerFences;
		StuckMipReport.StreamerFenceMsMax = StuckMipStats.StreamerFenceMsMax;
		StuckMipReport.StreamerFenceIncomplete = StuckMipStats.StreamerFenceIncomplete;
		StuckMipReport.RestoreHeldForStreamerPlans = StuckMipStats.RestoreHeldForStreamerPlans;
		if (StuckMipStats.FiresApplied > 0)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m52): HOLD MONITOR COST scans=%d samples=%d meanMs=%.4f p95Ms=%.4f maxMs=%.4f ")
				TEXT("componentsWalkedMax=%d unregisteredWatchedMax=%d registrationRejudges=%d dirtyRequeued=%d ")
				TEXT("contaminations=%d - game-thread time of the per-tick hold-monitor scan, timed around every scan of ")
				TEXT("this run; the 30 fps pacer absorbs any cost below its budget, so this timer, not speed_ratio, is the reading. ")
				TEXT("STREAMER FENCE fences=%d maxMs=%.3f incomplete=%d restoresHeldForPlans=%d."),
				StuckMipStats.HoldMonitorScans, Cost.Samples, Cost.MeanMs, Cost.P95Ms, Cost.MaxMs,
				StuckMipStats.HoldMonitorComponentsWalkedMax, StuckMipStats.HoldMonitorUnregisteredWatchedMax,
				StuckMipStats.HoldMonitorRegistrationRejudges, StuckMipStats.HoldMonitorDirtyRequeued,
				StuckMipStats.HoldContaminations, StuckMipStats.StreamerFences, StuckMipStats.StreamerFenceMsMax,
				StuckMipStats.StreamerFenceIncomplete, StuckMipStats.RestoreHeldForStreamerPlans);
		}
	}
	if (Async.IsValid())
	{
		StuckMipReport.TrailDetaches = Async->TrailDetaches;
		StuckMipReport.TrailDetachesAtNextFire = Async->TrailDetachesAtNextFire;
		StuckMipReport.GraceFrames = Async->GraceFrames;
		StuckMipReport.ReopensInGrace = Async->ReopensInGrace;
		StuckMipReport.ReopensAfterDetach = Async->ReopensAfterDetach;
		StuckMipReport.ReopenUnrecoverableFrames = Async->ReopenUnrecoverableFrames;
		StuckMipReport.ReopenCrossTalkSuppressed = Async->CrossTalkSuppressed;
		StuckMipReport.ForcedAuthorityFrames = Async->ForcedAuthorityFrames;
		StuckMipReport.LateReceiptAfterForce = Async->LateReceiptAfterForce;
		StuckMipReport.InheritedMaskRecords = Async->InheritedMaskRecords;
		for (const auto& KV : Async->PartialTracks)
		{
			const auto& P = KV.Value;
			const int32 OnsetN = P.CountOnset();
			const int32 MidN = P.CountMid();
			const int32 OffsetN = P.CountOffset();
			const int32 UnresolvedN = P.NumUnresolved();
			StuckMipReport.PartialFrames += P.NumPartial();
			StuckMipReport.PartialOnsetFrames += OnsetN;
			StuckMipReport.PartialMidFrames += MidN;
			StuckMipReport.PartialOffsetFrames += OffsetN;
			StuckMipReport.PartialMaxPerEdge = FMath::Max(StuckMipReport.PartialMaxPerEdge, FMath::Max(OnsetN, OffsetN));
			StuckMipReport.UnresolvedFrames += UnresolvedN;
			StuckMipReport.UnresolvedEvents += UnresolvedN > 0 ? 1 : 0;
			if (OnsetN > 3 || OffsetN > 3)
			{
				++StuckMipReport.PartialEventsOverThree;
			}
			if (P.NumPartial() == 0 && UnresolvedN == 0)
			{
				continue;
			}
			auto Ranges = [](const TArray<AnomalyStuckMipWindow::FSIRange>& L, int32 Lo, int32 Hi)
			{
				FString S;
				AnomalyStuckMipWindow::ForEachRangeWithin(L, Lo, Hi, [&S](int32 A, int32 B)
				{
					if (!S.IsEmpty())
					{
						S += TEXT(",");
					}
					S += (A == B) ? FString::FromInt(A) : FString::Printf(TEXT("%d-%d"), A, B);
				});
				return S;
			};
			const int32 AllLo = AnomalyStuckMipWindow::SIRangeMin;
			const int32 AllHi = AnomalyStuckMipWindow::SIRangeMax;
			const FString Onset = Ranges(P.Partial, AllLo, P.OnsetHi());
			const FString Mid = P.FirstFullSI < 0 ? FString() : Ranges(P.Partial, P.FirstFullSI, P.LastFullSI - 1);
			const FString Offset = P.FirstFullSI < 0 ? FString() : Ranges(P.Partial, P.LastFullSI, AllHi);
			const FString Unresolved = Ranges(P.Unresolved, AllLo, AllHi);
			StuckMipReport.PartialEvents.Add(FString::Printf(TEXT("%s onset=[%s] mid=[%s] offset=[%s] unresolved=[%s] first_full=%d"),
				*KV.Key, *Onset, *Mid, *Offset, *Unresolved, P.FirstFullSI));
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m52): PARTIAL-SET event=%s onset=%d [%s] mid=%d [%s] offset=%d [%s] unresolved=%d [%s] firstFull=%d - ")
				TEXT("frames whose render record shows the held set between baseline and the held level carry transition reason ")
				TEXT("'partial'; member frames whose record cannot decide (an unknown texture or held level, or no texture record) ")
				TEXT("carry 'unresolved' and never set the full-set boundary. Every frame is listed as an exact range%s."),
				*KV.Key, OnsetN, *Onset, MidN, *Mid, OffsetN, *Offset, UnresolvedN, *Unresolved, P.FirstFullSI,
				(OnsetN > 3 || OffsetN > 3) ? TEXT(" - MORE THAN 3 ON ONE EDGE: investigate") : TEXT(""));
		}
		if (Async->TrailsOpened > 0 || Async->RestoreInheritedAtStart > 0)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m52): TRAIL LIFECYCLE detaches=%d atNextFire=%d graceFrames=%d reopensInGrace=%d ")
				TEXT("reopensAfterDetach=%d unrecoverableFrames=%d crossTalkSuppressed=%d forcedAuthorityFrames=%d ")
				TEXT("lateReceiptAfterForce=%d trailMaskRecords=%d"),
				Async->TrailDetaches, Async->TrailDetachesAtNextFire, Async->GraceFrames, Async->ReopensInGrace,
				Async->ReopensAfterDetach, Async->ReopenUnrecoverableFrames, Async->CrossTalkSuppressed,
				Async->ForcedAuthorityFrames, Async->LateReceiptAfterForce, Async->InheritedMaskRecords);
		}
		StuckMipReport.RenderRecordFrames = Async->RenderRecordFrames;
		StuckMipReport.RenderHeldFrames = Async->RenderHeldFrames;
		StuckMipReport.RenderUnknownFrames = Async->RenderUnknownFrames;
		StuckMipReport.RenderRecordMissingFrames = Async->RenderRecordMissingFrames;
		StuckMipReport.TrailingFrames = Async->TrailingFrames;
		StuckMipReport.TrailingLabelledFrames = Async->TrailingLabelledFrames;
		StuckMipReport.SettleTailFrames = Async->SettleTailFrames;
		StuckMipReport.TrailsOpened = Async->TrailsOpened;
		StuckMipReport.TrailsClosed = Async->TrailsClosed;
		StuckMipReport.RestoreUnresolved = Async->RestoreUnresolved;
		StuckMipReport.RestoreUnresolvedAtEnd = Async->RestoreUnresolvedAtEnd;
		StuckMipReport.GtMirrorDisagreeFrames = Async->GtMirrorDisagreeFrames;
		StuckMipReport.MaskDeferredDropped = Async->MaskDeferredDropped;
		StuckMipReport.PurityInactiveLevelUsers = StuckMipStats.PurityInactiveLevelUsers;
		StuckMipReport.PurityUnregisteredUsers = StuckMipStats.PurityUnregisteredUsers;
		StuckMipReport.HoldContaminations = StuckMipStats.HoldContaminations;
		StuckMipReport.ContaminatedFrames = Async->ContaminatedFrames;
		StuckMipReport.ResourceReplacedFrames = Async->ResourceReplacedFrames;
		StuckMipReport.TrailReopens = Async->TrailReopens;
		StuckMipReport.TrailMissingFrames = Async->TrailMissingFrames;
		StuckMipReport.UnwatchedAfterClose = Async->UnwatchedAfterClose;
		StuckMipReport.WatchRefrozenFrames = Async->WatchRefrozenFrames;
		StuckMipReport.WatchMissingFrames = Async->WatchMissingFrames;
		StuckMipReport.OrderHeldFrames = Async->OrderHeldFrames;
		StuckMipReport.LiveWindowCut = Async->LiveWindowCut;
		StuckMipReport.RestoreCarriedAtEnd = Async->RestoreCarriedAtEnd;
		StuckMipReport.RestoreInheritedAtStart = Async->RestoreInheritedAtStart;
		StuckMipReport.ObserveUnresolved = Async->ObserveUnresolved;
		if (StuckMipReport.FiresApplied > 0 || StuckMipReport.TrailsOpened > 0 || StuckMipReport.RestoreInheritedAtStart > 0)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m52): RENDER-TRUTH SUMMARY source=%s recordFrames=%d heldFrames=%d unknownFrames=%d ")
				TEXT("missingRecord=%d trailingFrames=%d trailingLabelled=%d settleTail=%d/%d trails=%d/%d unresolved=%d ")
				TEXT("unresolvedAtEnd=%d gtMirrorDisagree=%d maskDeferredDropped=%d observeForced=%d refusedSharedWorld=%d ")
				TEXT("refusedBaselinePending=%d purityMsMax=%.2f contaminations=%d contaminatedFrames=%d resourceReplaced=%d ")
				TEXT("reopens=%d missing=%d unwatchedAfterClose=%d watchRefrozen=%d watchMissing=%d orderHeld=%d liveCut=%d ")
				TEXT("carriedAtEnd=%d inheritedAtStart=%d observeUnresolved=%d"),
				*StuckMipReport.LabelSource, Async->RenderRecordFrames, Async->RenderHeldFrames, Async->RenderUnknownFrames,
				Async->RenderRecordMissingFrames, Async->TrailingFrames, Async->TrailingLabelledFrames, Async->SettleTailFrames,
				StuckMipSettleTailFrames, Async->TrailsClosed, Async->TrailsOpened, Async->RestoreUnresolved,
				Async->RestoreUnresolvedAtEnd, Async->GtMirrorDisagreeFrames, Async->MaskDeferredDropped, Async->ObserveForced,
				StuckMipStats.RefusedSharedWorld, StuckMipStats.RefusedBaselinePending, StuckMipStats.PurityEnumerationMsMax,
				StuckMipStats.HoldContaminations, Async->ContaminatedFrames, Async->ResourceReplacedFrames, Async->TrailReopens,
				Async->TrailMissingFrames, Async->UnwatchedAfterClose, Async->WatchRefrozenFrames, Async->WatchMissingFrames,
				Async->OrderHeldFrames, Async->LiveWindowCut, Async->RestoreCarriedAtEnd, Async->RestoreInheritedAtStart,
				Async->ObserveUnresolved);
		}
	}

		if (Async.IsValid() && Async->ChangeStage.IsValid()) { Async->ChangeStage->CloseAndPersist(bDeinitializing); }
		if (Async.IsValid() && Async->ChangeStage.IsValid() && Async->ChangeStage->GetGate() == 11 && Async->SveCapturer.IsValid())
		{
			const FString EvidencePath = FPaths::Combine(RunDir, TEXT("change_evidence.jsonl"));
			FString Before, After; FFileHelper::LoadFileToString(Before, *EvidencePath);
			const double GateDeadline = FPlatformTime::Seconds() + 4.0;
			while (FPlatformTime::Seconds() < GateDeadline)
			{
				Async->SveCapturer->EnqueueDrain(); FlushRenderingCommands(); FPlatformProcess::Sleep(0.01f);
			}
			FFileHelper::LoadFileToString(After, *EvidencePath);
			Async->ChangeStage->Diagnostic(TEXT("late_record_mutations"), Before == After ? 0 : 1);
			UE_LOG(LogAnomalyCapture, Log, TEXT("Capture(m55): LATE-FROZEN beforeChars=%d afterChars=%d mutations=%d"), Before.Len(), After.Len(), Before == After ? 0 : 1);
		}
		TSharedPtr<FJsonObject> TexCorruptSummary = MakeShared<FJsonObject>();
		{
			const AnomalyTexCorrupt::FRunStats TC = AnomalyTexCorrupt::GetRunStats();
			TexCorruptSummary->SetNumberField(TEXT("texcorrupt_fires_applied"), TC.FiresApplied);
			for (const FString& Reason : AnomalyTexCorrupt::AllFinalReasons())
			{
				TexCorruptSummary->SetNumberField(FString::Printf(TEXT("texcorrupt_refused_%s"), *Reason), TC.RefusedByReason.FindRef(Reason));
			}
			for (const TPair<FString, int32>& KV : TC.RefusedByReason)
			{
				const FString Key = FString::Printf(TEXT("texcorrupt_refused_%s"), *KV.Key);
				if (!TexCorruptSummary->HasField(Key))
				{
					TexCorruptSummary->SetNumberField(Key, KV.Value);
				}
			}
			TSharedPtr<FJsonObject> SlotDisp = MakeShared<FJsonObject>();
			for (const TPair<FString, int32>& KV : TC.SlotDispositions) { SlotDisp->SetNumberField(KV.Key, KV.Value); }
			TexCorruptSummary->SetObjectField(TEXT("texcorrupt_slot_dispositions"), SlotDisp);
			TSharedPtr<FJsonObject> BindDisp = MakeShared<FJsonObject>();
			for (const TPair<FString, int32>& KV : TC.BindingDispositions) { BindDisp->SetNumberField(KV.Key, KV.Value); }
			TexCorruptSummary->SetObjectField(TEXT("texcorrupt_binding_dispositions"), BindDisp);
			TexCorruptSummary->SetNumberField(TEXT("texcorrupt_rt_bytes_peak"), (double)TC.RtBytesPeak);
			for (const FString& Step : AnomalyTexCorrupt::AllRollbackSteps())
			{
				TexCorruptSummary->SetNumberField(FString::Printf(TEXT("texcorrupt_rollback_%s"), *Step), TC.RollbackByStep.FindRef(Step));
			}
			for (const TPair<FString, int32>& KV : TC.RollbackByStep)
			{
				const FString Key = FString::Printf(TEXT("texcorrupt_rollback_%s"), *KV.Key);
				if (!TexCorruptSummary->HasField(Key))
				{
					TexCorruptSummary->SetNumberField(Key, KV.Value);
				}
			}
			TexCorruptSummary->SetNumberField(TEXT("texcorrupt_restored_exact"), TC.RestoredExact);
			TexCorruptSummary->SetNumberField(TEXT("texcorrupt_restored_default"), TC.RestoredDefault);
			TexCorruptSummary->SetNumberField(TEXT("texcorrupt_left_to_game"), TC.LeftToGame);
			TexCorruptSummary->SetNumberField(TEXT("texcorrupt_swept"), TC.Swept);
			TexCorruptSummary->SetNumberField(TEXT("texcorrupt_rt_mip_mismatch"), TC.RtMipMismatch);
			TexCorruptSummary->SetNumberField(TEXT("texcorrupt_collateral_drops"), TC.CollateralDrops);
			TexCorruptSummary->SetNumberField(TEXT("texcorrupt_collateral_incomplete_frames"), TC.CollateralIncompleteFrames);
			TexCorruptSummary->SetNumberField(TEXT("texcorrupt_slots_partial_set"), TC.SlotsPartialSet);
		TexCorruptSummary->SetNumberField(TEXT("texcorrupt_copy_source_changed"), TC.CopySourceChanged);
		TexCorruptSummary->SetNumberField(TEXT("texcorrupt_resident_chain_outputs"), TC.ResidentChainOutputs);
		TexCorruptSummary->SetNumberField(TEXT("texcorrupt_fires_with_skipped_parts"), TC.FiresWithSkippedParts);
		TexCorruptSummary->SetNumberField(TEXT("texcorrupt_components_skipped"), TC.ComponentsSkipped);
			{
				const UAnomalyInjectorSubsystem* ExclInjector = GetWorld() ? GetWorld()->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr;
				const FAnomalyExclusionStats Excl = ExclInjector ? ExclInjector->GetExclusionStats() : FAnomalyExclusionStats();
				TexCorruptSummary->SetNumberField(TEXT("auto_excluded_uv_corruption"), Excl.ExcludedUvCorruption);
				TexCorruptSummary->SetNumberField(TEXT("auto_excluded_normal_corruption"), Excl.ExcludedNormalCorruption);
				TexCorruptSummary->SetNumberField(TEXT("auto_excluded_stuck_low_mip"), Excl.ExcludedStuckLowMip);
				TexCorruptSummary->SetNumberField(TEXT("texcorrupt_admitted_after_unresolved"), Excl.AdmittedAfterUnresolved);
				TexCorruptSummary->SetNumberField(TEXT("texcorrupt_m52_overlap_frames"), TexCorruptM52OverlapFrames);
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("Capture(m53): EXCLUSION SUMMARY auto_excluded_uv_corruption=%d auto_excluded_normal_corruption=%d ")
					TEXT("auto_excluded_stuck_low_mip=%d texcorrupt_admitted_after_unresolved=%d texcorrupt_m52_overlap_frames=%d ")
					TEXT("(overlap expected 0)."),
					Excl.ExcludedUvCorruption, Excl.ExcludedNormalCorruption, Excl.ExcludedStuckLowMip,
					Excl.AdmittedAfterUnresolved, TexCorruptM52OverlapFrames);
			}
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m53): TEXCORRUPT SUMMARY fires_applied=%d rt_mip_mismatch=%d rt_bytes_peak=%lld restored_exact=%d ")
				TEXT("restored_default=%d left_to_game=%d swept=%d collateral_drops=%d collateral_incomplete_frames=%d warm_draws=%d. ")
				TEXT("rt_mip_mismatch is the render-thread tripwire (plan R3.4.5); any non-zero stops S1. A collateral reading from ")
				TEXT("an incomplete set is never a clean reading."),
				TC.FiresApplied, TC.RtMipMismatch, TC.RtBytesPeak, TC.RestoredExact, TC.RestoredDefault, TC.LeftToGame, TC.Swept,
				TC.CollateralDrops, TC.CollateralIncompleteFrames, TexCorruptWarmDraws);
		}
		AnomalyLabel::FLabelSyncTelemetry LabelSyncReport;
		if (Async.IsValid())
		{
			LabelSyncReport.AaMethod = UTF8_TO_TCHAR(AnomalyLabelSync::DescribeAaMethod(Async->LabelAaMethod));
			LabelSyncReport.AaMethodValue = Async->LabelAaMethod;
			LabelSyncReport.bTemporalAa = Async->bLabelTemporalAa;
			LabelSyncReport.TemporalSource = Async->LabelTemporalSource;
			LabelSyncReport.OnFramesConfigured = Async->LabelOnCvar;
			LabelSyncReport.OffFramesConfigured = Async->LabelOffCvar;
			LabelSyncReport.HideFramesConfigured = Async->LabelHideCvar;
			LabelSyncReport.OnFrames = Async->LabelOnFrames;
			LabelSyncReport.OffFrames = Async->LabelOffFrames;
			LabelSyncReport.HideFrames = Async->LabelHideFrames;
			LabelSyncReport.TransitionEntries = Async->LabelTransitionEntries;
			LabelSyncReport.TransitionFrames = Async->LabelTransitionFrames;
			LabelSyncReport.SuppressedEntries = Async->LabelSuppressedEntries;
			LabelSyncReport.OutOfOrderFrames = Async->TransitionOutOfOrder();
			LabelSyncReport.MaskTagRecycles = Async->MaskMeasure.GetTagRecycles();
			LabelSyncReport.MaskTagPeakLive = Async->MaskMeasure.GetTagPeakLive();
			LabelSyncReport.MaskTagExhausted = Async->MaskMeasure.GetTagExhausted();
			LabelSyncReport.MaskTagRetireQuarantined = Async->MaskMeasure.GetTagRetireQuarantined();
			LabelSyncReport.MaskTagRetireHostFlagKept = Async->MaskMeasure.GetTagRetireHostFlagKept();
			LabelSyncReport.MaskPriorCollisions = Async->MaskMeasure.GetPriorCollisions();
			LabelSyncReport.MaskPriorCollisionQuarantined = Async->MaskMeasure.GetPriorCollisionQuarantined();
			static_assert(AnomalyLabelSync::NumReasons == 12, "the reason arrays and the run_summary keys carry twelve reasons");
			LabelSyncReport.SettleFrames = SettleFramesWritten + (Async->Writer.IsValid() ? Async->Writer->GetSettleWritten() : 0);
			LabelSyncReport.bPieEndSettleActive = Async->bPieEndSettleActive;
			LabelSyncReport.PieEndSettleFrames = Async->PieEndSettleFrames;
			LabelSyncReport.LabelEffectPartialFrames = Async->LabelEffectPartialFrames;
			LabelSyncReport.NaniteMidEventReverts = Async->NaniteMidEventReverts;
			LabelSyncReport.RefusedNaniteProbeMissing = AnomalyViewport::GetNaniteProbeMissingRefusals();
			for (int32 b = 0; b < AnomalyLabelSync::NumReasons; ++b)
			{
				LabelSyncReport.ReasonEntries[b] = Async->LabelReasonEntries[b];
			}
			{
				const double CycleUs = FPlatformTime::GetSecondsPerCycle64() * 1.0e6;
				const double FrameMs = CycleUs / 1000.0;
				const double InstallMean = Async->ConditionTimedFrames > 0
					? (double)Async->InstallFrameCyclesSum * FrameMs / (double)Async->ConditionTimedFrames : 0.0;
				const double InstallMax = (double)Async->InstallFrameCyclesMax * FrameMs;
				const double NaniteMean = Async->ConditionTimedFrames > 0
					? (double)Async->NaniteFrameCyclesSum * FrameMs / (double)Async->ConditionTimedFrames : 0.0;
				const double NaniteMax = (double)Async->NaniteFrameCyclesMax * FrameMs;
				const bool bCostPass = InstallMean <= 0.05 && InstallMax <= 0.5;
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("Capture(F1): EFFECT-INSTALLED COST PER CAPTURED FRAME frames=%lld mean=%.4f ms max=%.4f ms ")
					TEXT("(threshold mean<=0.05 max<=0.5: %s); calls=%lld. NANITE RECHECK PER CAPTURED FRAME mean=%.4f ms ")
					TEXT("max=%.4f ms calls=%lld. A frame's cost is the sum of every installed/Nanite evaluation in that frame's ")
					TEXT("sample window (evaluated once per fire and shared by the mask, m26 and label consumers). ")
					TEXT("effect_interrupted entries=%d, nanite_unmaskable entries=%d, partial-effect labelled frames=%d, ")
					TEXT("Nanite mid-event reverts=%d of %d event(s)."),
					Async->ConditionTimedFrames, InstallMean, InstallMax, bCostPass ? TEXT("PASS") : TEXT("OVER"),
					Async->InstalledChecks, NaniteMean, NaniteMax, Async->NaniteChecks,
					Async->LabelReasonEntries[5], Async->LabelReasonEntries[6], Async->LabelEffectPartialFrames,
					Async->NaniteMidEventReverts, Async->NaniteMidEventEvents);
			}
			LabelSyncReport.CarriedTransitionTracks = Async->CarriedTransitionTracksIn;
			LabelSyncReport.CarriedHideTracks = Async->CarriedHideTracksIn;
			LabelSyncReport.UnlabelledActiveEntries = Async->UnlabelledActiveEntries;
			LabelSyncReport.SyncFramesWritten = Async->SyncFramesWritten;
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(labelsync): TRANSITION REASONS temporal_aa=%d hide_return=%d partial=%d camera_clipping_unconfirmed=%d ")
				TEXT("unresolved=%d effect_interrupted=%d nanite_unmaskable=%d capture_unpaired=%d pie_end_settle=%d settle=%d ")
				TEXT("(settle frames armed %d written %d; pie_end_settle frames %d, active %d); ")
				TEXT("carried in: %d transition track(s), %d hide track(s); active-but-unlabelled entries %d; ")
				TEXT("sync (capture_unpaired) frames %d; ")
				TEXT("mask retire: quarantined %d, host custom-depth-off holders restored value-only %d; ")
				TEXT("mask_prior_collision %d (quarantined %d)"),
				LabelSyncReport.ReasonEntries[0], LabelSyncReport.ReasonEntries[1], LabelSyncReport.ReasonEntries[2],
				LabelSyncReport.ReasonEntries[3], LabelSyncReport.ReasonEntries[4], LabelSyncReport.ReasonEntries[5],
				LabelSyncReport.ReasonEntries[6], LabelSyncReport.ReasonEntries[7], LabelSyncReport.ReasonEntries[8],
				LabelSyncReport.ReasonEntries[9], SettleFramesArmed, LabelSyncReport.SettleFrames,
				LabelSyncReport.PieEndSettleFrames, LabelSyncReport.bPieEndSettleActive ? 1 : 0,
				LabelSyncReport.CarriedTransitionTracks,
				LabelSyncReport.CarriedHideTracks,
				LabelSyncReport.UnlabelledActiveEntries, LabelSyncReport.SyncFramesWritten,
				LabelSyncReport.MaskTagRetireQuarantined, LabelSyncReport.MaskTagRetireHostFlagKept,
				LabelSyncReport.MaskPriorCollisions, LabelSyncReport.MaskPriorCollisionQuarantined);
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(labelsync): RUN SUMMARY aa=%s temporal=%d on=%d off=%d hide=%d transitionEntries=%d transitionFrames=%d ")
				TEXT("suppressedEntries=%d outOfOrder=%d maskTagRecycles=%d maskTagPeakLive=%d maskTagExhausted=%d"),
				*LabelSyncReport.AaMethod, LabelSyncReport.bTemporalAa ? 1 : 0, LabelSyncReport.OnFrames, LabelSyncReport.OffFrames,
				LabelSyncReport.HideFrames, LabelSyncReport.TransitionEntries, LabelSyncReport.TransitionFrames,
				LabelSyncReport.SuppressedEntries, LabelSyncReport.OutOfOrderFrames, LabelSyncReport.MaskTagRecycles,
				LabelSyncReport.MaskTagPeakLive, LabelSyncReport.MaskTagExhausted);
		}
		AnomalyLabel::FLodTriggerTelemetry LodReport;
		LodReport.bAny = bLodFiredThisRun || LodUntriggeredEventIds.Num() > 0 || DeferredOnsetTimeoutsById.Contains(FName(TEXT("lod_popping")));
		LodReport.EventsByKind = LodEventsByKind;
		LodReport.SwapsByCause = LodSwapsByCause;
		LodReport.UntriggeredEventIds = LodUntriggeredEventIds;
		LodReport.ArmTimeouts = DeferredOnsetTimeoutsById.FindRef(FName(TEXT("lod_popping")));
		LodReport.WindowExtensionFrames = LodWindowExtensionFrames;
		LodReport.ArmClockRestarts = DeferredOnsetClockRestarts;
		{
			const AnomalyLodTrigger::FPredictStats Predict = AnomalyLodTrigger::GetPredictStats(GetWorld());
			LodReport.PredictCalls = Predict.Calls;
			LodReport.PredictCandidates = Predict.Candidates;
			LodReport.PredictMsMean = Predict.Calls > 0 ? Predict.MsTotal / Predict.Calls : 0.0;
			LodReport.PredictMsMax = Predict.MsMax;
			LodReport.NaturalEarlyEnds = AnomalyLodTrigger::GetNaturalEarlyEnds(GetWorld());
			LodReport.bAny = LodReport.bAny || Predict.Calls > 0 || LodReport.NaturalEarlyEnds > 0;
		}
		LodReport.RenderCheckedFrames = LodRenderCheckedFrames;
		LodReport.RenderMismatchFrames = LodRenderMismatchFrames;
		LodReport.Settings = AnomalyDefaults::DescribeLodTriggerSettings();
		AnomalyLabel::FContinuityTelemetry ContinuityReport;
		{
			const int32 Span = TicksAtFirstArm >= 0 ? (TicksAtLastArm - TicksAtFirstArm + 1) : 0;
			ContinuityReport.SpanTicks = Span;
			ContinuityReport.FramesArmed = FramesArmed;
			ContinuityReport.OrphanCompletions = OrphanCompletions;
			ContinuityReport.LabelRowsFailed = SyncLabelRowsFailed;
			ContinuityReport.WriterPendingByteCap = GWriterPendingByteCap;
			ContinuityReport.WriterPendingCountFloor = GWriterPendingCountFloor;
			ContinuityReport.bWriterFlushComplete = bWriterFlushComplete;
			ContinuityReport.bWriterStalled = bWriterStalled;
			ContinuityReport.VetoedEventIds = VetoedEventIds;
			if (Async.IsValid() && Async->Writer.IsValid())
			{
				ContinuityReport.LabelRowsFailed += Async->Writer->GetLabelRowsFailed();
				ContinuityReport.WriterPendingBytesPeak = Async->Writer->GetPendingBytesPeak();
				ContinuityReport.WriterBackpressureWaits = Async->Writer->GetBackpressureWaits();
				ContinuityReport.WriterBackpressureSeconds = Async->Writer->GetBackpressureSeconds();
			}
			static const TCHAR* GKnownCauses[] = { TEXT("unresolved_at_end"), TEXT("cancelled_epoch"), TEXT("bench_gate"),
				TEXT("bench_drop"), TEXT("write_failed"), TEXT("writer_timeout"), TEXT("not_armed"), TEXT("unknown") };
			for (const TCHAR* Known : GKnownCauses) { ContinuityReport.DroppedByCause.Add(FString(Known), 0); }
			TMap<int32, FString> TickCause;
			TSet<int32> WrittenTicks;
			for (const TPair<int32, int32>& KV : ArmedTickBySession)
			{
				if (const FString* Cause = DropCauseBySession.Find(KV.Key)) { TickCause.Add(KV.Value, *Cause); }
				else { WrittenTicks.Add(KV.Value); }
			}
			for (int32 T = 0; T < Span; ++T)
			{
				if (WrittenTicks.Contains(T)) { continue; }
				const FString* Cause = TickCause.Find(T);
				if (!Cause) { Cause = UnarmedTickCause.Find(T); }
				++ContinuityReport.DroppedByCause.FindOrAdd(Cause ? *Cause : FString(TEXT("unknown")));
				++ContinuityReport.FramesDropped;
				if (ContinuityReport.DroppedTicks.Num() < AnomalyLabel::GDroppedTicksCap) { ContinuityReport.DroppedTicks.Add(T); }
				else { ContinuityReport.bDroppedTicksTruncated = true; }
			}
			FString CauseText;
			for (const TPair<FString, int32>& KV : ContinuityReport.DroppedByCause)
			{
				if (KV.Value > 0) { CauseText += FString::Printf(TEXT("%s=%d "), *KV.Key, KV.Value); }
			}
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m56): CONTINUITY span_ticks=%d frames_armed=%d frames_written=%d frames_dropped=%d settle_frames_armed=%d ")
				TEXT("orphan_completions=%d causes=[ %s] - on a healthy run frames_dropped is 0 and every row's tick_index is the ")
				TEXT("previous row's plus one."),
				Span, FramesArmed, FramesWritten, ContinuityReport.FramesDropped, SettleFramesArmed, OrphanCompletions, *CauseText);
			if (ContinuityReport.FramesDropped != Span - FramesWritten)
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m56): CONTINUITY ACCOUNTING DISAGREES - span %d minus written %d is %d, but %d missing tick(s) were ")
					TEXT("attributed. A frame was counted written that the accounting thinks was lost, or the reverse; read the ")
					TEXT("causes above before trusting frames_dropped."),
					Span, FramesWritten, Span - FramesWritten, ContinuityReport.FramesDropped);
			}
		}
		{
			const bool bLabelsWritten = !bDeliveryMode || bLabelsInDelivery;
			const AnomalyLabel::FLabelsSortResult Sort = AnomalyLabel::SortLabelsFile(RunDir, bLabelsWritten, bWriterStalled, bWriterFlushComplete);
			ContinuityReport.bLabelsSorted = Sort.bInFrameOrder;
			ContinuityReport.LabelsSortedReason = Sort.Reason;
			const bool bQuietSkip = Sort.bInFrameOrder || Sort.Reason == TEXT("not_written");
			if (bQuietSkip)
			{
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("Capture(m56): LABELS ORDER labels_sorted=%s result=%s rows=%d moved=%d rewritten=%d ms=%.1f - labels.jsonl rows ")
					TEXT("are put in session_index order at run end, after the writer finished and before run_summary.json; each row ")
					TEXT("is kept byte for byte."),
					Sort.bInFrameOrder ? TEXT("true") : TEXT("false"), *Sort.Reason, Sort.Rows, Sort.RowsMoved, Sort.bRewritten ? 1 : 0,
					Sort.Milliseconds);
			}
			else
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m56): LABELS ORDER labels_sorted=false reason=%s rows=%d ms=%.1f - labels.jsonl is left in the order ")
					TEXT("the writer finished its rows; sort it by session_index. %s"),
					*Sort.Reason, Sort.Rows, Sort.Milliseconds,
					Sort.bTempKept
						? TEXT("The original was removed and the sorted copy could not be renamed: the complete rows are in labels.jsonl.tmp.")
						: TEXT("The file on disk is the one the writer produced."));
			}
		}
		AnomalyLabel::WriteRunSummary(RunDir, FramesWritten, PositiveFramesWritten, BurstsDone, ZeroMatchBursts, GFrameCounter,
			VideoFps, LastRunPacing.SustainedWallFps, LastRunPacing.SpeedRatio, LastRunPacing.StampedFps, GameClockSpeedRatio, bPaceCapture, bDeliveryMode,
			ContentClock == EContentClock::Game ? TEXT("game") : TEXT("wall"), NonManifestedEvents,
			bSveCapture ? TEXT("sve") : TEXT("backbuffer"),
			bSveCapture ? &RingTelemetry : nullptr,
			MaskProbeArms, MaskResidualDiscards, MaskNoPassDiscards, VetoedEvents,
			TranslucentVetoes, TranslucencyUnknownVetoes, &TickPinReport, PatternExcludedTargets,
			DrainLayout.bValid ? &LayoutReport : nullptr,
			(bCensusEffective && Async.IsValid()) ? &Async->Census.GetCounters() : nullptr,
			bTargetMask ? &TargetMaskReport : nullptr,
			&ShaderReadinessReport,
			FramesExposureDip,
			&ObservabilityReport,
			TranslucentOnlyExcludedTargets,
			HiddenExcludedTargets,
			HlodProxyExcludedTargets,
			Async.IsValid() ? Async->MaskMeasure.NumKnownUnmeasurable() : 0,
			TargetDrawnMeasuredRows, FramesDrawnUnexpected, FramesExposureDipSuppressed, &StuckMipReport,
			Async.IsValid() && Async->ChangeStage.IsValid() ? Async->ChangeStage->Summary() : nullptr, TexCorruptSummary,
			Async.IsValid() ? &LabelSyncReport : nullptr,
			CameraClipAccum.FramesEvaluated > 0 ? &CameraClipAccum : nullptr,
			AnomalyViewport::GetNaniteRefusalCount(), AnomalyDefaults::DescribeAllowNaniteTargets(),
			BlinkTerrainEvents, AnomalyTerrain::GetUnlabelableRefusalCount(), &ContinuityReport, &LodReport);

		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m48): EXPOSURE DIP SUMMARY frames_exposure_dip=%d of %d captured frame(s), first at ")
			TEXT("session_index %s. A frame is marked when its whole-picture mean luminance falls more than %.1f%% ")
			TEXT("below the rolling mean of the previous %d CAPTURED frames, so the first %d frames of a session ")
			TEXT("can never be marked. ZERO is the expected reading on an exposure-pinned leg and is a READING, ")
			TEXT("not a test that passed - the detector is proven able to fire only on a leg with the game's own ")
			TEXT("auto-exposure live."),
			FramesExposureDip, FramesWritten,
			ExposureDipFirstIndex >= 0 ? *FString::FromInt(ExposureDipFirstIndex) : TEXT("none"),
			100.0 * GExposureDipDropFraction, GExposureDipWindowFrames, GExposureDipWindowFrames);

		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m49b): DRAWN SUMMARY target_drawn_pixels measured on %d row(s), ")
			TEXT("frames_drawn_unexpected=%d, exposure exclusion %d px, frames_exposure_dip_suppressed=%d. ")
			TEXT("frames_drawn_unexpected counts LABELLED hide-class rows where the GPU still found the ")
			TEXT("target's own depth front-most - a hide that did not take. frames_exposure_dip_suppressed ")
			TEXT("counts frames the whole-picture test marked and the target-excluded test did not, and it is ")
			TEXT("the m48-on-hide-class false positive being removed. READ IT BESIDE frames_exposure_dip: a ")
			TEXT("zero dip count with a zero suppressed count is a leg with no exposure movement at all, ")
			TEXT("while a zero dip count with a NON-zero suppressed count is this fix doing its job."),
			TargetDrawnMeasuredRows, FramesDrawnUnexpected, ExposureExclusionPx, FramesExposureDipSuppressed);

		if (bSveCapture)
		{
			const AnomalySveKeyRing::FCounters Ring = AnomalySveKeyRing::GetCounters();
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(sve): key ring Ã¢â‚¬â€ published=%d consumed=%d missed=%d wrapped=%d corrupted=%d (forceMiss=%d)."),
				Ring.Published, Ring.Consumed, Ring.Missed, Ring.Wrapped, Ring.Corrupted,
				AnomalySveKeyRing::GetForceMissMode());

			if (Async.IsValid() && Async->SveCapturer.IsValid())
			{
				const FAnomalySveHandshakeStats Shake = Async->SveCapturer->GetHandshakeStats();
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("Capture(sve): SVE-WANT-SUMMARY marksIssued=%d publishesSeen=%d wantedMatches=%d ")
					TEXT("submitsIssued=%d framesWritten=%d pendingWantedAtEnd=%d maxPendingDepth=%d ")
					TEXT("(traced %d arm / %d publish event(s) of first %d each; the per-event lines above carry ")
					TEXT("their own token). The handshake is CONNECTED when marksIssued, wantedMatches, submitsIssued ")
					TEXT("and framesWritten agree; a gap between ADJACENT numbers names the stage that missed Ã¢â‚¬â€ ")
					TEXT("marks>matches: arms never met an eligible publish; matches>submits: the render pass dropped ")
					TEXT("keyed frames; submits>frames: readback or snapshot pairing lost them (pairing losses now ")
					TEXT("warn per frame with their own token)."),
					Shake.ArmsIssued, Ring.Published, Ring.WantedMatches,
					Shake.SubmitsIssued, FramesWritten, Shake.PendingNow, Shake.MaxPendingDepth,
					Shake.TracedArms, Shake.TracedPublishes, (int32)FAnomalySveCapturer::HandshakeTraceLimit);
			}
		}

		if (bLogLine)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("=== Capture run FINISHED: %s | %d frame(s) (positive=%d) | %d burst(s), %d zero-match ==="),
				*RunDir, FramesWritten, PositiveFramesWritten, BurstsDone, ZeroMatchBursts);
		}
	}

	if (!bWroteSession)
	{
#if ANOMALY_CAPTURE
		if (Async.IsValid() && Async->ChangeStage.IsValid())
		{
			Async->ChangeStage->Discard();
			Async->ChangeStage.Reset();
		}
#endif
		EndRunLog();
		IFileManager::Get().DeleteDirectory(*RunDir, false, true);
		if (bLogLine)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("=== Capture run CANCELLED before focus: %s | no frames written (armed-pending run stopped) ==="),
				*RunDir);
		}
	}

	if (bMaskMeasure && Async.IsValid())
	{
		if (!bWroteSession && Async->MaskExtension.IsValid())
		{
			Async->MaskExtension->EnqueueDrain(true);
			FlushRenderingCommands();
			Async->MaskMeasure.CollectResults(Async->MaskExtension.Get());
		}

		const TArray<FAnomalyMaskRecord>& Recs = Async->MaskMeasure.GetRecords();
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(mask): M26S1 SUMMARY events=%d notMeasured=%d"),
			Recs.Num(), Async->MaskMeasure.NumUnmeasured());
		for (const FAnomalyMaskRecord& R : Recs)
		{
			const double PctOfFrame = (R.ViewportPixels > 0)
				? (100.0 * (double)R.MaxCount / (double)R.ViewportPixels) : -1.0;
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(mask): M26S1 EVENT id=%s target=%s startFrame=%llu tag=%d state=%s ")
				TEXT("maxCount=%d viewportPx=%d pctOfFrame=%.4f arms=%d resolved=%d framesDiscarded=%d ")
				TEXT("framesResidual=%d framesUnconfirmed=%d framesNoPass=%d framesContributed=%d probeArms=%d ")
				TEXT("skippedHidden=%d collisions=%d tagFailed=%d armsDeferred=%d awaitLabelled=%d%s%s"),
				*R.Id.ToString(), *R.Target, R.StartFrame, (int32)R.Tag,
				LexToStringAnomalyMaskState(R.State),
				R.MaxCount, R.ViewportPixels, PctOfFrame,
				R.ArmsIssued, R.ArmsResolved, R.FramesDiscarded,
				R.FramesResidualDiscarded, R.FramesUnconfirmed, R.FramesNoPass,
				R.FramesContributed, R.ProbeArms,
				R.SkippedHidden,
				R.CollisionHits, R.bTagFailed ? 1 : 0,
				R.ArmsDeferred, R.bAwaitLabelled ? 1 : 0,
				R.FirstCollisionDetail.IsEmpty() ? TEXT("") : TEXT(" detail="),
				*R.FirstCollisionDetail);

			if (R.State == EAnomalyMaskState::NotMeasured)
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(mask): M26S1 NOT_MEASURED for '%s' on '%s' - no clean frame ")
					TEXT("(armsIssued=%d resolved=%d framesDiscarded=%d framesResidual=%d ")
					TEXT("framesUnconfirmed=%d framesNoPass=%d probeArms=%d skippedHidden=%d tagFailed=%d ")
					TEXT("collisions=%d). Slice 3 MUST ADMIT this event: never-measured is not measured-zero.%s"),
					*R.Id.ToString(), *R.Target, R.ArmsIssued, R.ArmsResolved, R.FramesDiscarded,
					R.FramesResidualDiscarded, R.FramesUnconfirmed, R.FramesNoPass, R.ProbeArms,
					R.SkippedHidden, R.bTagFailed ? 1 : 0, R.CollisionHits,
					(R.FramesNoPass > 0 && R.FramesNoPass == R.ArmsResolved)
						? TEXT(" EVERY resolved frame lacked the custom-depth pass for this target. framesNoPass ")
						  TEXT("is NOT a Nanite counter: the causes include NANITE geometry (G134), FRUSTUM ")
						  TEXT("CULLING, and any other route by which the target is absent from the view's ")
						  TEXT("relevant set. Distinguish them by whether the target projected on screen at all.")
						: TEXT(""));
			}
		}
		if (bCensusEffective)
		{
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
			{
				Auto->ClearCensusProvider();
			}
			Async->Census.End(GetWorld());
		}
		Async->MaskMeasure.EndRun();
		RunStencilHygieneCheck(true);
	}
	bCensusEffective = false;

	if (Async.IsValid() && Async->SveCapturer.IsValid())
	{
		Async->SveCapturer->SetOwnerView(nullptr, nullptr);
		Async->SveCapturer->SetActive(false);
	}
	if (Async.IsValid() && Async->MaskExtension.IsValid())
	{
		Async->MaskExtension->SetOwnerView(nullptr, nullptr);
	}

	bRunBegun = false;
	bRunning = false;
	Phase = ECapturePhase::Idle;
	PhaseFramesLeft = 0;
	RunDir.Reset();

	if (UAnomalyInjectorSubsystem* EndInjector = GetWorld() ? GetWorld()->GetSubsystem<UAnomalyInjectorSubsystem>() : nullptr)
	{
		EndInjector->ClearAnomalyRefusals();
		EndInjector->ClearReservedActors();
	}
	ClearExclusionTrailProvider();
	if (Async.IsValid())
	{
		if (bDeferM55Closure && Async->ChangeStage.IsValid())
		{
			Async->ChangeStage->BeginClosure();
		}
		if (bRenderTruthRun && !bDeinitializing)
		{
			CarryAttachedTrails();
		}
		if (AnomalyStuckMipWindow::ShouldReapplyCarriedOwnership(Async->CarriedTrails.Num(), bDeinitializing))
		{
			ApplyCarriedTrailOwnership(true);
			if (!bRenderTruthRun)
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m52): %d CARRIED restore(s) kept their target reservation and m52 refusal through this run's end ")
					TEXT("- this run had no render record (not SVE + async), so it could neither observe nor close them, and the ")
					TEXT("run-end clear no longer drops the ownership a later render-record run adopts."),
					Async->CarriedTrails.Num());
			}
		}
		Async->ResetRenderTruth();
	}
	bRenderTruthRun = false;

	bTargetedMode = false;
	TargetAnomalyId = NAME_None;
	TargetActorName.Reset();
	TargetAnomalyArgs.Reset();

	if (bFixedTimeStepOverridden)
	{
		FApp::SetUseFixedTimeStep(bSavedUseFixedTimeStep);
		FApp::SetFixedDeltaTime(SavedFixedDeltaTime);
		bFixedTimeStepOverridden = false;
	}

	if (bTickPinApplied)
	{
		AnomalyTickPin::Write(TickPinSaved != 0);
		bTickPinApplied = false;
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(tickpin): TICKPIN restored=%d reasserts=%d gameTicks=%d. If the process dies mid-capture ")
			TEXT("this restore never runs and the host re-asserts its own mode on the next round entry."),
			TickPinSaved, TickPinReasserts, CaptureGameTicks);
	}

	AnomalyViewport::SetOverlaysSuppressed(false);

	if (bAutoWasRunning)
	{
		if (!bDeinitializing)
		{
			if (UAnomalyAutoInjectorSubsystem* Auto = ResolveAuto())
			{
				Auto->SetRunning(true);
				UE_LOG(LogAnomalyCapture, Log, TEXT("Capture: resumed the auto-injector's Run (paused for the capture)."));
			}
		}
		bAutoWasRunning = false;
	}

	EndRunLog();
}

void UAnomalyCaptureSubsystem::AccumulateFrameEvents(const TArray<FAutoLiveFireInfo>& Fires,
	const TArray<uint8>& FireActive, const TArray<uint8>& FirePolicy, const TArray<uint8>& FireOnScreen,
	const TArray<uint8>& FireInstalled, const TArray<FVector>& FirePos, const FAnomalyViewInfo& View,
	float NearClip, int32 SessionIndex, double TimeSeconds, const TArray<uint8>* Observable,
	const TArray<FIntRect>* DrawnBounds, const TArray<FAnomalyTelemetry>* CapturedTelemetry,
	const TArray<uint8>* FireNaniteBlocked, const TArray<AnomalyLabel::FFrozenFireGeometry>* FireGeometry)
{
	if (!Async.IsValid())
	{
		return;
	}
	static const AnomalyLabel::FFrozenFireGeometry GUnsampled{};

	for (int32 i = 0; i < Fires.Num(); ++i)
	{
		const FAutoLiveFireInfo& F = Fires[i];

		FSessionEventAccum* Ev = Async->SessionEvents.FindByPredicate(
			[&F](const FSessionEventAccum& E){ return E.Id == F.Id && E.StartFrame == F.StartFrame && E.Target == F.Target; });
		if (!Ev)
		{
			FSessionEventAccum NewEv;
			NewEv.Id = F.Id;
			NewEv.Target = F.Target;
			NewEv.StartFrame = F.StartFrame;
			NewEv.Policy = FirePolicy.IsValidIndex(i) ? FirePolicy[i] : (uint8)AnomalyLabelSync::EAnnotationPolicy::FireWindow;
			Ev = &Async->SessionEvents[Async->SessionEvents.Add(MoveTemp(NewEv))];
		}

		const bool bNewAnchor = SessionIndex < Ev->AnchorIndex;
		if (F.Id == FName(TEXT("stuck_low_mip")) && CapturedTelemetry && CapturedTelemetry->IsValidIndex(i))
		{
			for (const TPair<FString, FString>& KV : (*CapturedTelemetry)[i].Strings)
			{
				if (KV.Key == TEXT("stuck_mip.route")) { Ev->StuckMipRoute = KV.Value; }
			}
		}
		if (AnomalyTexCorrupt::IsTexCorruptId(F.Id) && CapturedTelemetry && CapturedTelemetry->IsValidIndex(i))
		{
			static const FString GModeKey(TEXT("texcorrupt.mode"));
			for (const TPair<FString, FString>& KV : (*CapturedTelemetry)[i].Strings)
			{
				if (KV.Key == GModeKey && !KV.Value.IsEmpty() && (bNewAnchor || Ev->Subtype.IsEmpty()))
				{
					Ev->Subtype = KV.Value;
					break;
				}
			}
		}

		if (F.Id == FName(TEXT("lod_popping")) && CapturedTelemetry && CapturedTelemetry->IsValidIndex(i) && !(*CapturedTelemetry)[i].IsEmpty())
		{
			const FAnomalyTelemetry& T = (*CapturedTelemetry)[i];
			AnomalyLabel::FLodSwapRecord Now;
			Now.Frame = SessionIndex;
			FString State;
			bool bSwap = false;
			bool bCap = false;
			int32 EngineLod = -1;
			for (const TPair<FString, FString>& KV : T.Strings)
			{
				if (KV.Key == TEXT("lod.trigger")) { Ev->LodTrigger = KV.Value; if (bNewAnchor || Ev->Subtype.IsEmpty()) { Ev->Subtype = KV.Value; } }
				else if (KV.Key == TEXT("lod.state")) { State = KV.Value; }
				else if (KV.Key == TEXT("lod.swap_cause")) { Now.Cause = KV.Value; }
				else if (KV.Key == TEXT("lod.swap_direction")) { Now.Direction = KV.Value; }
			}
			for (const TPair<FString, int32>& KV : T.Ints)
			{
				if (KV.Key == TEXT("lod.held_lod")) { Ev->LodHeldLod = KV.Value; }
				else if (KV.Key == TEXT("lod.engine_lod")) { EngineLod = KV.Value; }
				else if (KV.Key == TEXT("lod.swap_from_lod")) { Now.FromLod = KV.Value; }
				else if (KV.Key == TEXT("lod.swap_to_lod")) { Now.ToLod = KV.Value; }
			}
			for (const TPair<FString, double>& KV : T.Floats)
			{
				if (KV.Key == TEXT("lod.screen_size")) { Now.ScreenSize = (float)KV.Value; }
				else if (KV.Key == TEXT("lod.distance_cm")) { Now.DistanceCm = (float)KV.Value; }
				else if (KV.Key == TEXT("lod.coverage_pct")) { Now.CoveragePct = (float)KV.Value; }
			}
			for (const TPair<FString, bool>& KV : T.Bools)
			{
				if (KV.Key == TEXT("lod.swap")) { bSwap = KV.Value; }
				else if (KV.Key == TEXT("lod.cap_reached")) { bCap = KV.Value; }
				else if (KV.Key == TEXT("lod.on_screen")) { Now.bOnScreen = KV.Value; }
			}
			Ev->bLod = true;
			if (bSwap)
			{
				Ev->LodSwaps.Add(Now);
			}
			if (SessionIndex >= Ev->LodLastIndex)
			{
				Ev->LodLastIndex = SessionIndex;
				Ev->bLodLastPositive = State == TEXT("labelled");
				Ev->bLodLastCapReached = bCap;
				Ev->LodLast = Now;
				Ev->LodLast.FromLod = Ev->LodHeldLod;
				Ev->LodLast.ToLod = EngineLod;
			}
		}

		if (bNewAnchor)
		{
			Ev->AnchorIndex = SessionIndex;
			Ev->CamPos = View.Origin;
			Ev->CamRot = View.Rotation;
			Ev->CamFov = View.HorizontalFOVDeg;
			Ev->CamAspect = View.AspectRatio;
			Ev->CamNear = NearClip;
			Ev->TicksMsec = (int64)FMath::RoundToDouble(TimeSeconds * 1000.0);
			Ev->NodeName = F.Target;
			if (const FAnomalyCaptureAsyncState::FFrozenAnchor* Anchor = Async->FrozenAnchors.Find(FrozenAnchorKey(F)))
			{
				Ev->CamPath = Anchor->CamPath;
				Ev->NodePath = Anchor->NodePath;
				Ev->NodeAssetName = Anchor->AssetName;
				Ev->NodeComponentClass = Anchor->ComponentClass;
				Ev->NodeBoundsOrigin = Anchor->BoundsOrigin;
				Ev->NodeBoundsExtent = Anchor->BoundsExtent;
				Ev->Provenance = Anchor->Provenance;
			}
			Ev->NodePos = FirePos.IsValidIndex(i) ? FirePos[i] : FVector::ZeroVector;
		}

		if (bMaskMeasure)
		{
			Async->MaskMeasure.FindOrAddRecord(F.Id, F.Target, F.StartFrame, const_cast<AActor*>(F.TargetActor.Get()));
		}

		if (FireOnScreen.IsValidIndex(i) && FireOnScreen[i] != 0)
		{
			FVector2D Min(FVector2D::ZeroVector), Max(FVector2D::ZeroVector);
			AnomalyLabel::ProjectFrozenFireBox(
				(FireGeometry && FireGeometry->IsValidIndex(i)) ? (*FireGeometry)[i] : GUnsampled, View, Min, Max);
			Ev->AffectedFrames.Add(SessionIndex);
			const double BoxW = FMath::Clamp((double)Max.X, 0.0, 1.0) - FMath::Clamp((double)Min.X, 0.0, 1.0);
			const double BoxH = FMath::Clamp((double)Max.Y, 0.0, 1.0) - FMath::Clamp((double)Min.Y, 0.0, 1.0);
			Ev->CoverageSum += FMath::Max(0.0, BoxW) * FMath::Max(0.0, BoxH);
			++Ev->CoverageCount;
		}

		const int32 Active = (FireActive.IsValidIndex(i) && FireActive[i]) ? 1 : 0;
		if (Active) { ++Ev->ActiveFrames; } else { ++Ev->InactiveFrames; }
		Ev->ActiveByIndex.Add(SessionIndex, (uint8)Active);
		Ev->MemberByIndex.Add(SessionIndex,
			AnomalyLabel::IsFireInAnnotation(&FirePolicy, &FireActive, &FireOnScreen, &FireInstalled, i, FireNaniteBlocked) ? 1 : 0);

		const uint8 Obs = (Observable && Observable->IsValidIndex(i))
			? (*Observable)[i] : (uint8)AnomalyLabel::EObservable::Unmeasured;
		Ev->ObservableByIndex.Add(SessionIndex, Obs);

		if (DrawnBounds && DrawnBounds->IsValidIndex(i))
		{
			const FIntRect& Drawn = (*DrawnBounds)[i];
			if (Drawn.Width() > 0 && Drawn.Height() > 0)
			{
				++Ev->DrawnBboxFrames;
			}
		}
	}
}

void UAnomalyCaptureSubsystem::WriteSessionAnnotationFile()
{
	if (!Async.IsValid())
	{
		return;
	}

	BlinkTerrainEvents = 0;
	BlinkEventsInRun = 0;
	auto ResolveTerrainSubtype = [this](const FString& EventId, FName Id, const FString& Target) -> bool
	{
		if (Id == FName(TEXT("blinking")))
		{
			++BlinkEventsInRun;
		}
		const FAnomalyCaptureAsyncState::FFrozenAnchor* Anchor = Async->FrozenAnchors.Find(EventId);
		if (!Anchor || !Anchor->bTerrain || Id != FName(TEXT("blinking")))
		{
			return false;
		}
		++BlinkTerrainEvents;
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("TERRAIN-SUBTYPE event=%s target=%s rule=%s -> anomaly_subtype %s. The terrain verdict was taken ONCE, at ")
			TEXT("the event's anchor freeze while the target was alive; selection and eligibility are unchanged."),
			*EventId, *Target, *Anchor->TerrainRule, *AnomalyTerrain::TerrainBlinkSubtype());
		return true;
	};

	AnomalyLabel::FSessionAnnotation A;
	A.Transitions = Async->SessionTransitions;
	A.SettleFrames = Async->SettleFrameSet;
	if (DropCauseBySession.Num() > 0)
	{
		int32 Removed = 0;
		for (const TPair<int32, FString>& KV : DropCauseBySession)
		{
			Removed += A.SettleFrames.Remove(KV.Key);
		}
		for (TPair<FString, AnomalyLabel::FSessionTransition>& KV : A.Transitions)
		{
			Removed += KV.Value.Frames.RemoveAll([this](int32 Frame) { return DropCauseBySession.Contains(Frame); });
		}
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(m56): %d frame(s) of this session were armed but never written; they are removed from every ")
			TEXT("annotation.json frame list (%d transition/settle listing(s) removed here, event lists below) and counted in ")
			TEXT("run_summary.frames_dropped. Their file numbers stay missing; nothing is renumbered."),
			DropCauseBySession.Num(), Removed);
	}
	A.SessionId = SessionId;
	A.Video.FramesDir = TEXT("Actual_Frames");
	A.Video.VideoPath = FString::Printf(TEXT("Video_Clip/%s.mp4"), *SessionId);
	int32 AsyncW = 0, AsyncH = 0;
	if (Async->Writer.IsValid())
	{
		Async->Writer->GetFirstWrittenSize(AsyncW, AsyncH);
	}

	int32 ResolvedW = 0, ResolvedH = 0;
	if (AsyncW > 0 && AsyncH > 0)
	{
		ResolvedW = AsyncW;
		ResolvedH = AsyncH;
		if (SyncFirstWrittenW > 0 && SyncFirstWrittenH > 0
			&& (SyncFirstWrittenW != AsyncW || SyncFirstWrittenH != AsyncH))
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture(m28): THIS SESSION WROTE FRAMES ON BOTH PATHS AND THEY DISAGREE - async first-written ")
				TEXT("%dx%d vs sync-fallback first-written %dx%d. video.resolution reports the ASYNC pair. The ")
				TEXT("session's frames are NOT all one size."),
				AsyncW, AsyncH, SyncFirstWrittenW, SyncFirstWrittenH);
		}
	}
	else if (SyncFirstWrittenW > 0 && SyncFirstWrittenH > 0)
	{
		ResolvedW = SyncFirstWrittenW;
		ResolvedH = SyncFirstWrittenH;
	}
	else
	{
		UE_LOG(LogAnomalyCapture, Warning,
			TEXT("Capture(m28): NO FRAME WAS WRITTEN THIS SESSION, so annotation.json video.resolution is [0,0]. ")
			TEXT("It is sourced from the FIRST WRITTEN FRAME by design (m28/D4) and a session with no pixels ")
			TEXT("describes no pixels. It is deliberately NOT falling back to GetViewportSize(), which is the ")
			TEXT("quantity survey S0 found does not describe the delivered image."));
	}

	A.Video.ResolutionW = ResolvedW;
	A.Video.ResolutionH = ResolvedH;
	A.Video.TotalFrames = FramesWritten;

	A.Video.Fps = LastRunPacing.StampedFps > 0.0 ? LastRunPacing.StampedFps : (double)VideoFps;
	A.Video.TargetFps = VideoFps;

	for (FSessionEventAccum& Ev : Async->SessionEvents)
	{
		TArray<int32> ActiveKeys;
		Ev.ActiveByIndex.GetKeys(ActiveKeys);
		ActiveKeys.Sort();

		TArray<int32> MemberIdx;
		for (int32 Key : ActiveKeys)
		{
			const uint8* Member = Ev.MemberByIndex.Find(Key);
			if (Member && *Member && !DropCauseBySession.Contains(Key)) { MemberIdx.Add(Key); }
		}

		AnomalyLabel::FSessionEvent Out;
		Out.EventId = FString::Printf(TEXT("%s@%llu|%s"), *Ev.Id.ToString(), Ev.StartFrame, *Ev.Target);
		const bool bLodEvent = Ev.Id == FName(TEXT("lod_popping"));
		if (bLodEvent)
		{
			bLodFiredThisRun = true;
		}
		if (bLodEvent && Ev.LodTrigger != TEXT("periodic") && MemberIdx.Num() == 0)
		{
			LodUntriggeredEventIds.Add(Out.EventId);
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m57): lod_popping event %s never became visibly wrong (trigger %s) - NO EVENT is written; its id goes to ")
				TEXT("run_summary.lod_untriggered_event_ids, and readers accept its orphan settle entries by that id."),
				*Out.EventId, Ev.LodTrigger.IsEmpty() ? TEXT("none sampled") : *Ev.LodTrigger);
			continue;
		}
		MapAnomalyToClient(Ev.Id, ResolveTerrainSubtype(Out.EventId, Ev.Id, Ev.Target), Out.AnomalyType, Out.AnomalySubtype);
		Out.StuckMipRoute = Ev.StuckMipRoute;
		if (!Ev.Subtype.IsEmpty())
		{
			Out.AnomalySubtype = Ev.Subtype;
		}

		bool bKnownId = false;
		const EAnomalyActiveSource Source = ResolveAnomalyActiveSource(Ev.Id, bKnownId);
		if (!bKnownId)
		{
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Capture: anomaly id '%s' is not registered in the active-state table Ã¢â‚¬â€ falling back to the whole fire ")
				TEXT("window. If this anomaly TOGGLES its anomalous state inside its own fire window it MUST be added to ")
				TEXT("ResolveAnomalyActiveSource, or every frame of the window is labelled positive whether or not the ")
				TEXT("anomaly was actually showing."),
				*Ev.Id.ToString());
		}

		TArray<int32> FrameIndices;
		if (Source != EAnomalyActiveSource::FireWindow)
		{
			Out.bManifested = MemberIdx.Num() > 0;
			if (Out.bManifested)
			{
				FrameIndices = MoveTemp(MemberIdx);
			}
			else
			{
				++NonManifestedEvents;
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture: '%s' event on '%s' NEVER MANIFESTED Ã¢â‚¬â€ no captured frame sampled the anomaly as active ")
					TEXT("(state source: %s). Writing zero positive frames and manifested=false (previously this emitted %d ")
					TEXT("on-screen frames as positives)."),
					*Ev.Id.ToString(), *Ev.NodeName, DescribeActiveSource(Source), Ev.AffectedFrames.Num());
			}
		}
		else
		{
			FrameIndices = MoveTemp(MemberIdx);
		}
		FrameIndices.Sort();
		Out.InjectedFrameIndices = FrameIndices;

		{
			TArray<int32> ObservableIdx;
			int32 Unmeasured = 0;
			int32 Measured = 0;
			for (int32 Key : Out.InjectedFrameIndices)
			{
				const uint8* Obs = Ev.ObservableByIndex.Find(Key);
				const uint8 V = Obs ? *Obs : (uint8)AnomalyLabel::EObservable::Unmeasured;
				if (V == (uint8)AnomalyLabel::EObservable::Unmeasured)
				{
					++Unmeasured;
					continue;
				}
				++Measured;
				if (V == (uint8)AnomalyLabel::EObservable::True)
				{
					ObservableIdx.Add(Key);
				}
			}
			Out.UnmeasuredFrameCount = Unmeasured;
			Out.ObservableFrameCount = ObservableIdx.Num();
			Out.bObservabilityMeasured = (Measured > 0);

			if (Out.bObservabilityMeasured)
			{
				FrameIndices = MoveTemp(ObservableIdx);
			}
			else if (Out.InjectedFrameIndices.Num() > 0)
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(m49): OBSERVABILITY UNMEASURED for '%s' on '%s' - not one of its %d injected ")
					TEXT("frame(s) carried a target-pixel measurement, so affected_frames FALLS BACK to the ")
					TEXT("injected subset and observability_measured is false. This is the honest reading, not a ")
					TEXT("claim that the anomaly was visible: a mask-blind host (mask off, Nanite or ")
					TEXT("translucent-only target, sync fallback) reads exactly like this."),
					*Ev.Id.ToString(), *Ev.NodeName, Out.InjectedFrameIndices.Num());
			}
		}

		Out.FrameIndices = MoveTemp(FrameIndices);
		if (Source != EAnomalyActiveSource::FireWindow && Out.bManifested)
		{
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture: TOGGLING-SUBSET id=%s target=%s source=%s positives=%d of %d fire-active frame(s) Ã¢â‚¬â€ ")
				TEXT("annotation.json carries the ACTIVE SUBSET (gapped), never the whole fire window. labels.jsonl still ")
				TEXT("covers the whole window, which is why the overlay tool shows AMBER OUTSIDE-SUBSET boxes there."),
				*Ev.Id.ToString(), *Ev.NodeName, DescribeActiveSource(Source),
				Out.FrameIndices.Num(), Ev.ActiveByIndex.Num());
		}
		Out.CoverageRatio = Ev.CoverageCount > 0 ? (Ev.CoverageSum / (double)Ev.CoverageCount) : 0.0;
		Out.CoveragePct = Ev.Provenance.CoveragePct;
		Out.BboxSource = (Ev.DrawnBboxFrames > 0) ? TEXT("drawn") : TEXT("projected");

		AnomalyLabel::FSessionNode Node;
		Node.Name = Ev.NodeName;
		Node.Path = Ev.NodePath;
		Node.GlobalPosition = Ev.NodePos;
		Node.AssetName = Ev.NodeAssetName;
		Node.ComponentClass = Ev.NodeComponentClass;
		Node.BoundsOrigin = Ev.NodeBoundsOrigin;
		Node.BoundsExtent = Ev.NodeBoundsExtent;
		Out.Nodes.Add(Node);
		Out.PrimaryIndex = 0;

		Out.CamPath = Ev.CamPath;
		Out.CamPosition = Ev.CamPos;
		Out.CamRotation = Ev.CamRot;
		Out.CamFovDeg = Ev.CamFov;
		Out.CamAspect = Ev.CamAspect;
		Out.CamNear = Ev.CamNear;
		Out.CamFar = GAnomalyDefaultFarPlane;

		Out.TicksMsec = Ev.TicksMsec;
		Out.EngineName = TEXT("UnrealEngine");
		Out.EngineVersion = EngineVersion;
		Out.EngineProject = EngineProject;

		Out.bMaskProvided = false;
		if (bLodEvent && Ev.bLod)
		{
			Out.bLod = true;
			Out.LodTrigger = Ev.LodTrigger;
			Out.LodHeldLod = Ev.LodHeldLod;
			Out.LodSwaps = Ev.LodSwaps;
			if (Ev.bLodLastPositive && Ev.bLodLastCapReached)
			{
				AnomalyLabel::FLodSwapRecord Cap = Ev.LodLast;
				Cap.Frame = -1;
				for (int32 Key : ActiveKeys)
				{
					if (Key > Ev.LodLastIndex)
					{
						Cap.Frame = Key;
						break;
					}
				}
				if (Cap.Frame < 0 && ArmedTickBySession.Contains(Ev.LodLastIndex + 1))
				{
					Cap.Frame = Ev.LodLastIndex + 1;
				}
				if (Cap.Frame >= 0)
				{
					Cap.Cause = TEXT("hold_cap");
					Cap.Direction = TEXT("up");
					Out.LodSwaps.Add(Cap);
				}
				else
				{
					UE_LOG(LogAnomalyCapture, Log,
						TEXT("Capture(m57): lod_popping event %s reached its hold cap on session_index %d, but no later frame was captured ")
						TEXT("(the run ended or hit the frame cap), so no frame shows the release: no hold_cap swap is recorded."),
						*Out.EventId, Ev.LodLastIndex);
				}
			}
			for (AnomalyLabel::FLodSwapRecord& W : Out.LodSwaps)
			{
				const int32* Tick = ArmedTickBySession.Find(W.Frame);
				W.Tick = Tick ? *Tick : -1;
				LodSwapsByCause.FindOrAdd(W.Cause) += 1;
				if (AnomalyLabel::IsSpatialSwapVisible(W))
				{
					Out.bLodSpatialSwapVisible = true;
				}
			}
			const bool bHoldCap = Out.LodSwaps.ContainsByPredicate([](const AnomalyLabel::FLodSwapRecord& W) { return W.Cause == TEXT("hold_cap"); });
			Out.LodEventKind = Ev.LodTrigger == TEXT("periodic") ? TEXT("periodic")
				: Out.bLodSpatialSwapVisible ? TEXT("spatial_swap") : bHoldCap ? TEXT("hold_cap_only") : TEXT("no_swap");
			LodEventsByKind.FindOrAdd(Out.LodEventKind) += 1;
			UE_LOG(LogAnomalyCapture, Log,
				TEXT("Capture(m57): lod_popping event %s trigger=%s kind=%s swaps=%d spatial_swap_visible=%d labelled_frames=%d - kept in ")
				TEXT("annotation.json whatever its kind; a client keeps only events with lod_spatial_swap_visible true if it wants a visible ")
				TEXT("spatial pop."),
				*Out.EventId, *Out.LodTrigger, *Out.LodEventKind, Out.LodSwaps.Num(), Out.bLodSpatialSwapVisible ? 1 : 0, Out.InjectedFrameIndices.Num());
		}
		if (bMaskMeasure)
		{
			if (const FAnomalyMaskRecord* Rec = Async->MaskMeasure.FindRecord(Ev.Id, Ev.Target, Ev.StartFrame))
			{
				Out.bMaskProvided = MaskStateProvidesMeasurement(Rec->State);
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("Capture(mask): M26S2 MAP id=%s target=%s startFrame=%llu state=%s -> mask.provided=%s ")
					TEXT("(NOT_MEASURED maps to false and MUST BE ADMITTED; MEASURED_ZERO maps to TRUE and is a ")
					TEXT("measurement, not an absence - the two zeros never share a representation)"),
					*Ev.Id.ToString(), *Ev.Target, Ev.StartFrame,
					LexToStringAnomalyMaskState(Rec->State),
					Out.bMaskProvided ? TEXT("true") : TEXT("false"));
			}
			else
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Capture(mask): M26S2 MAP id=%s target=%s startFrame=%llu - NO MASK RECORD for this event ")
					TEXT("-> mask.provided=false (never measured, MUST BE ADMITTED)"),
					*Ev.Id.ToString(), *Ev.Target, Ev.StartFrame);
			}
		}

		A.Events.Add(MoveTemp(Out));
	}

	if (!bDeliveryMode)
	{
		TArray<AnomalyLabel::FProvenanceRecord> Prov;
		for (const FSessionEventAccum& Ev : Async->SessionEvents)
		{
			AnomalyLabel::FProvenanceRecord R;
			R.AnomalyId = Ev.Id.ToString();
			R.Target = Ev.Target;
			R.AnchorIndex = Ev.AnchorIndex == MAX_int32 ? -1 : Ev.AnchorIndex;
			R.CoveragePct = Ev.Provenance.CoveragePct;
			R.OcclusionSamplesPassed = Ev.Provenance.OcclusionSamplesPassed;
			R.OcclusionSamplesTotal = Ev.Provenance.OcclusionSamplesTotal;
			R.PollDistance = Ev.Provenance.PollDistance;
			R.bValid = Ev.Provenance.bValid;
			if (const FAnomalyCaptureAsyncState::FFrozenAnchor* Anchor = Async->FrozenAnchors.Find(
				FString::Printf(TEXT("%s@%llu|%s"), *Ev.Id.ToString(), Ev.StartFrame, *Ev.Target)))
			{
				R.TerrainRule = Anchor->TerrainRule;
			}
			Prov.Add(MoveTemp(R));
		}
		AnomalyLabel::WriteSelectionProvenance(RunDir, Prov);
	}

	int32 VetoedTransitionKeysSkipped = 0;
	for (const TPair<FString, AnomalyLabel::FSessionTransition>& KV : A.Transitions)
	{
		if (A.Events.ContainsByPredicate([&](const AnomalyLabel::FSessionEvent& E) { return E.EventId == KV.Key; }))
		{
			continue;
		}
		if (VetoedEventIds.Contains(KV.Key))
		{
			++VetoedTransitionKeysSkipped;
			continue;
		}
		if (LodUntriggeredEventIds.Contains(KV.Key))
		{
			continue;
		}
		AnomalyLabel::FSessionEvent Out;
		Out.EventId = KV.Key;
		MapAnomalyToClient(KV.Value.Fire.Id, ResolveTerrainSubtype(KV.Key, KV.Value.Fire.Id, KV.Value.Fire.Target),
			Out.AnomalyType, Out.AnomalySubtype);
		Out.bManifested = false;
		Out.bObservabilityMeasured = false;
		AnomalyLabel::FSessionNode Node;
		Node.Name = KV.Value.Fire.Target;
		Out.Nodes.Add(Node);
		A.Events.Add(MoveTemp(Out));
	}
	if (VetoedTransitionKeysSkipped > 0)
	{
		UE_LOG(LogAnomalyCapture, Log,
			TEXT("Capture(m56): %d vetoed event(s) carried transition-only entries (their settle frames); no event is written for ")
			TEXT("them, so a vetoed event still leaves no event in annotation.json. Their frames stay in the session transition ")
			TEXT("list, and run_summary.vetoed_event_ids names them for the readers."),
			VetoedTransitionKeysSkipped);
	}
	if (AnomalyLabel::WriteSessionAnnotation(RunDir, A))
	{
		UE_LOG(LogAnomalyCapture, Log, TEXT("Capture: wrote annotation.json (%d anomaly event(s))."), A.Events.Num());
	}
	else
	{
		UE_LOG(LogAnomalyCapture, Warning, TEXT("Capture: failed to write annotation.json."));
	}
}


namespace
{
	UAnomalyCaptureSubsystem* ResolveCapture(UWorld* World)
	{
		if (!World)
		{
			UE_LOG(LogAnomalyCapture, Warning, TEXT("No world for this command; run it from a Game/PIE world."));
			return nullptr;
		}
		UAnomalyCaptureSubsystem* Cap = World->GetSubsystem<UAnomalyCaptureSubsystem>();
		if (!Cap)
		{
			UE_LOG(LogAnomalyCapture, Warning, TEXT("AnomalyCapture subsystem not present for world '%s'."), *GetNameSafe(World));
		}
		return Cap;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GCaptureStartCmd(
	TEXT("IAI.Capture.Start"),
	TEXT("Start a labeled burst-capture run. Usage: IAI.Capture.Start [outDir] [png|jpeg] [seed] [maxFrames] [anomaly] [targetActor] [anomalyArgs...]  ")
	TEXT("(default dir <ProjectSaved>/AnomalyCaptures; png; seed = auto-injector's current; maxFrames 0 = until "
	     "Stop / burst schedule). Pass BOTH [anomaly] and [targetActor] for a TARGETED run (fires only that anomaly on "
	     "only that actor each burst); omit both for AUTO-POOL (random mix from the enabled pool). Empty \"\" placeholders "
	     "resolve to defaults for the leading args. The auto-injector's Run is paused for the run and resumed on finish. "
	     "Configure bursts first with IAI.Capture.Config. ")
	TEXT("OUTPUT RESOLUTION: an optional NON-POSITIONAL token oh=<height> may appear ANYWHERE in the argument list. ")
	TEXT("It is the PER-RUN output height (precedence level 1 - it beats IAI.Capture.OutputHeight and the ini) and is ")
	TEXT("STRIPPED before the anomaly args are collected. oh=0 requests NATIVE explicitly; omitting it entirely falls ")
	TEXT("through to the override, then the ini, then the compiled default. It is deliberately NOT positional because ")
	TEXT("args 6+ are forwarded to the anomaly VERBATIM and there is no free slot."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				int32 PerRunOutputHeight = -1;
				TArray<FString> Positional;
				Positional.Reserve(Args.Num());
				for (const FString& A : Args)
				{
					if (A.StartsWith(TEXT("oh="), ESearchCase::IgnoreCase))
					{
						const FString Value = A.Mid(3);
						PerRunOutputHeight = Value.IsEmpty() ? -1 : FMath::Max(0, FCString::Atoi(*Value));
						continue;
					}
					Positional.Add(A);
				}

				auto Slot = [&Positional](int32 Index) -> FString
				{
					if (!Positional.IsValidIndex(Index)) { return FString(); }
					const FString& S = Positional[Index];
					if (S.IsEmpty() || S == TEXT("\"\"") || S == TEXT("''")) { return FString(); }
					return S;
				};
				const FString Dir = Slot(0);
				const FString Fmt = Slot(1);
				const FString SeedStr = Slot(2);
				const FString MaxStr = Slot(3);
				const FString Anomaly = Slot(4);
				const FString TargetActor = Slot(5);
				TArray<FString> TargetArgs;
				for (int32 i = 6; Positional.IsValidIndex(i); ++i)
				{
					TargetArgs.Add(Positional[i]);
				}
				const bool bPng = !(Fmt.Equals(TEXT("jpeg"), ESearchCase::IgnoreCase) || Fmt.Equals(TEXT("jpg"), ESearchCase::IgnoreCase));
				const int32 Seed = !SeedStr.IsEmpty() ? FCString::Atoi(*SeedStr) : -1;
				const int32 MaxFrames = !MaxStr.IsEmpty() ? FCString::Atoi(*MaxStr) : 0;
				Cap->StartRun(Dir, bPng, Seed, MaxFrames, Anomaly, TargetActor, TargetArgs, PerRunOutputHeight);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureObservableMinPixelsCmd(
	TEXT("IAI.Capture.ObservableMinPixels"),
	TEXT("Set the minimum number of front-most drawn pixels a target must contribute on a frame for that frame's ")
	TEXT("anomaly entry to be observable=true (default 1 = any drawn pixel). Precedence: this BETWEEN-RUNS override ")
	TEXT("beats DefaultGame.ini [AnomalyCapture] ObservableMinPixels, which beats the compiled default. Values below ")
	TEXT("1 are REFUSED, not clamped. Mid-run changes are ignored (stop first). Usage: ")
	TEXT("IAI.Capture.ObservableMinPixels <n>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (UAnomalyCaptureSubsystem* Sub = World ? World->GetSubsystem<UAnomalyCaptureSubsystem>() : nullptr)
			{
				if (Args.Num() < 1)
				{
					UE_LOG(LogAnomalyCapture, Log,
						TEXT("IAI.Capture.ObservableMinPixels: EFFECTIVE READ-BACK = %d px, from %s."),
						Sub->GetObservableMinPixels(), Sub->DescribeObservableMinSource());
					return;
				}
				Sub->SetObservableMinPixels(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureDeferredOnsetTimeoutCmd(
	TEXT("IAI.Capture.DeferredOnsetTimeout"),
	TEXT("Set how many captured PRE-ROLL frames a burst will wait for a DEFERRED-ONSET anomaly to reach its ")
	TEXT("anomalous condition before the burst is abandoned (default 30). A deferred-onset anomaly is one whose ")
	TEXT("effect is produced by an engine subsystem on its own schedule rather than by the Apply call itself - ")
	TEXT("stuck_low_mip is the first, because the texture streamer performs the stream-out and ticks AFTER the ")
	TEXT("world tick that set the bias. For such a fire the positive window STARTS AT THE FIRST FRAME THE ")
	TEXT("CONDITION IS MEASURABLY HELD: the frames before that are still captured, are labelled NEGATIVE exactly ")
	TEXT("as they were, and no longer consume the window, so the event gets its full frame count instead of a ")
	TEXT("truncated one. A fire that never holds within this many frames is reverted with manifested=false and ")
	TEXT("counted in run_summary.stuck_mip_hold_timeouts. EVERY OTHER ANOMALY IS UNAFFECTED BY CONSTRUCTION - ")
	TEXT("IAnomaly::HasDeferredOnset() is false unless an anomaly overrides it, so the wait is never entered. ")
	TEXT("Values below 1 are REFUSED, not clamped. Mid-run changes are ignored (stop first). Usage: ")
	TEXT("IAI.Capture.DeferredOnsetTimeout <frames>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (UAnomalyCaptureSubsystem* Sub = World ? World->GetSubsystem<UAnomalyCaptureSubsystem>() : nullptr)
			{
				if (Args.Num() < 1)
				{
					UE_LOG(LogAnomalyCapture, Log,
						TEXT("IAI.Capture.DeferredOnsetTimeout: EFFECTIVE READ-BACK = %d frame(s)."),
						Sub->GetDeferredOnsetTimeoutFrames());
					return;
				}
				Sub->SetDeferredOnsetTimeoutFrames(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureOutputHeightCmd(
	TEXT("IAI.Capture.OutputHeight"),
	TEXT("Set the capture OUTPUT HEIGHT for subsequent runs (default 0 = NATIVE). This is a DOWNSCALE ON WRITE: the ")
	TEXT("render is always native and only the WRITTEN frame is resampled, so it cannot affect selection, labelling ")
	TEXT("geometry or the m26/m27 mask veto - the mask counts at the view's render resolution and never sees the ")
	TEXT("written file. There is NO width parameter by design: width is derived from each frame's own aspect and both ")
	TEXT("are snapped to even, so a non-aspect-preserving output cannot be requested. A value at or above the frame's ")
	TEXT("own height is NOT an upscale - it yields native and no resample runs. Mid-run changes are ignored (stop ")
	TEXT("first). This is the BETWEEN-RUNS override, precedence level 2: it BEATS DefaultGame.ini [AnomalyCapture] ")
	TEXT("CaptureOutputHeightDefault and is BEATEN by a per-run argument (dashboard outputHeight, console Start oh=). ")
	TEXT("Pass -1 to CLEAR it, which is NOT the same as 0. Usage: IAI.Capture.OutputHeight <height|0|-1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.OutputHeight <height|0|-1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetOutputHeightOverride(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureStopCmd(
	TEXT("IAI.Capture.Stop"),
	TEXT("Stop the capture run (reverts any in-flight fire, writes run_summary.json)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>&  , UWorld* World)
		{
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World)) { Cap->StopRun(); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureStatusCmd(
	TEXT("IAI.Capture.Status"),
	TEXT("Log capture run state, config, and counters."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>&  , UWorld* World)
		{
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World)) { Cap->LogStatus(); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureConfigCmd(
	TEXT("IAI.Capture.Config"),
	TEXT("Set the burst schedule. Usage: IAI.Capture.Config <settleK> <preFrames> <positiveFrames> <postFrames> <burstCount>  (burstCount 0 = until Stop). ")
	TEXT("settleK = captured frames after each onset and offset flagged transition_reason settle (default 2); every tick is captured, K=0 flags none."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 5)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.Config <settleK> <preFrames> <positiveFrames> <postFrames> <burstCount>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBurstConfig(FCString::Atoi(*Args[0]), FCString::Atoi(*Args[1]), FCString::Atoi(*Args[2]),
					FCString::Atoi(*Args[3]), FCString::Atoi(*Args[4]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureViewLagCmd(
	TEXT("IAI.Capture.ViewLag"),
	TEXT("Set the bbox-projection view-lag L in frames (default 0). Legacy/sync-path projection knob; ")
	TEXT("the async stencil box (later stages) is frame-locked and does not use it. Usage: IAI.Capture.ViewLag <frames>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.ViewLag <frames>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World)) { Cap->SetViewLag(FCString::Atoi(*Args[0])); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureAsyncCmd(
	TEXT("IAI.Capture.Async"),
	TEXT("Toggle async backbuffer readback (game UI included) vs the synchronous ReadPixels fallback. ")
	TEXT("Default ON. Usage: IAI.Capture.Async <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.Async <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World)) { Cap->SetAsyncCapture(FCString::Atoi(*Args[0]) != 0); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureFpsCmd(
	TEXT("IAI.Capture.Fps"),
	TEXT("Set the native capture/playback rate (default 30). During a run the engine ticks on a FIXED ")
	TEXT("timestep of 1/fps, so every frame is an exact 1/fps slice of game time and the mp4 encodes at ")
	TEXT("exactly this rate. Usage: IAI.Capture.Fps <fps>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.Fps <fps>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World)) { Cap->SetCaptureFps(FCString::Atoi(*Args[0])); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GCapturePaceCmd(
	TEXT("IAI.Capture.Pace"),
	TEXT("Toggle real-time frame pacing during capture runs (default ON). ON: each captured frame is held ")
	TEXT("to >= 1/fps of WALL time, so game time == wall time == video time and the live game runs at 1x ")
	TEXT("while capturing (slow-motion only if the machine cannot hold the rate). OFF: the engine free-runs ")
	TEXT("(old behavior); video.fps stamping stays honest either way. Usage: IAI.Capture.Pace <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.Pace <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World)) { Cap->SetCapturePace(FCString::Atoi(*Args[0]) != 0); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureDeliveryCmd(
	TEXT("IAI.Capture.Delivery"),
	TEXT("Toggle client-delivery mode (default OFF). ON: a run writes ONLY the client-facing artifacts Ã¢â‚¬â€ ")
	TEXT("Actual_Frames/ + Video_Clip/ + run_summary.json + annotation.json Ã¢â‚¬â€ and suppresses labels.jsonl ")
	TEXT("and run.json (so the seed is not shipped and the session is not client-reproducible). Ground-truth ")
	TEXT("is still computed, just not written. OFF: full fidelity (all artifacts). The packaged default is ")
	TEXT("read at startup from DefaultGame.ini [AnomalyCapture] bDeliveryModeDefault; this command overrides ")
	TEXT("it for the session. Usage: IAI.Capture.Delivery <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.Delivery <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World)) { Cap->SetCaptureDelivery(FCString::Atoi(*Args[0]) != 0); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureDeliveryLabelsCmd(
	TEXT("IAI.Capture.DeliveryLabels"),
	TEXT("Whether labels.jsonl is written WHEN DELIVERY MODE IS ON. COMPILED DEFAULT is ON. With delivery OFF the ")
	TEXT("file is written regardless and this changes nothing. It exists because the overlay INSPECTION tool draws ")
	TEXT("its boxes from labels.jsonl, and delivery mode used to suppress that file while still COMPUTING the data - ")
	TEXT("so the tool could not run in the config the client actually ships. This ADDS one small text file to the ")
	TEXT("delivered set and nothing else: annotation.json's field set does NOT move and run.json stays suppressed, ")
	TEXT("so the seed is still withheld and the session is still not client-reproducible. Turn it off to restore the ")
	TEXT("pre-m32 minimal file set. The packaged default is read at startup from DefaultGame.ini [AnomalyCapture] ")
	TEXT("bWriteLabelsInDeliveryDefault; this command overrides it for the session, BETWEEN RUNS. Read the effective ")
	TEXT("value and its provenance from the StartRun echo (labelsInDelivery=...), never from this help text. ")
	TEXT("Usage: IAI.Capture.DeliveryLabels <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.DeliveryLabels <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World)) { Cap->SetLabelsInDelivery(FCString::Atoi(*Args[0]) != 0); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureRunLogCmd(
	TEXT("IAI.Capture.RunLog"),
	TEXT("m38 THE RUN-SCOPED SESSION LOG. Writes anomaly_log.txt beside annotation.json holding this run's ")
	TEXT("LogAnomaly and LogAnomalyCapture lines and NOTHING ELSE, so a capture carries its own explanation and ")
	TEXT("survives the engine rotating its main log on the next launch. THREE-STATE: -1 AUTO, 0 OFF, 1 ON. AUTO ")
	TEXT("MIRRORS run.json - on when delivery mode is off, off when it is on - so a client-facing capture stays ")
	TEXT("minimal unless you force it. Out-of-range is REFUSED, never clamped. It adds ONE FILE and moves NO ")
	TEXT("artifact field: annotation.json and run_summary.json keysets are unchanged. The device FILTERS by ")
	TEXT("category and NEVER changes verbosity - IAI.Capture.RunLogVerbose is the separate knob that does that. ")
	TEXT("The packaged default is read at startup from DefaultGame.ini [AnomalyCapture] RunLogDefault; this ")
	TEXT("command overrides it for the session, BETWEEN RUNS. Read the effective value and its provenance from ")
	TEXT("the StartRun echo (Capture(runlog): EFFECTIVE FOR THIS RUN ...), never from this help text. ")
	TEXT("Usage: IAI.Capture.RunLog <-1|0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.RunLog <-1|0|1>  (-1 auto, 0 off, 1 on)"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World)) { Cap->SetRunLog(FCString::Atoi(*Args[0])); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureRunLogVerboseCmd(
	TEXT("IAI.Capture.RunLogVerbose"),
	TEXT("m38 RAISE LogAnomaly TO Verbose FOR THE DURATION OF ONE RUN, AND RESTORE IT AT FinishRun. Default OFF. ")
	TEXT("This is DELIBERATELY SEPARATE from IAI.Capture.RunLog: the run log only ever FILTERS lines that are ")
	TEXT("already being emitted, and a run that silently changed global log verbosity and left it changed would be ")
	TEXT("a defect, not a feature. Both transitions are echoed - a VERBOSITY RAISED line naming the level being ")
	TEXT("saved, and a VERBOSITY RESTORED line naming the level put back - and a paired RUNLOG-VERBOSE-PROBE line ")
	TEXT("proves it BOTH WAYS inside the same run: raised=1 appears, raised=0 does not. The reason to want it is ")
	TEXT("the blinking toggle line, which is Verbose (Anomaly_Blinking.cpp:95) and is therefore absent from every ")
	TEXT("run that did not ask for it. Takes effect at the next IAI.Capture.Start, not mid-run. The packaged ")
	TEXT("default is read at startup from DefaultGame.ini [AnomalyCapture] bRunLogVerboseDefault. ")
	TEXT("Usage: IAI.Capture.RunLogVerbose <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.RunLogVerbose <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World)) { Cap->SetRunLogVerbose(FCString::Atoi(*Args[0]) != 0); }
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureMaskCmd(
	TEXT("IAI.Capture.Mask"),
	TEXT("m26 SLICES 1+2+3 - MEASURE, REPORT AND VETO. The COMPILED default is OFF, but that is only the ")
	TEXT("fallback: [AnomalyCapture] bMaskMeasureDefault in DefaultGame.ini carries delivered behaviour, and ")
	TEXT("this switch overrides whichever of the two applies, for the session, BETWEEN RUNS. Read the effective ")
	TEXT("value and its provenance from the StartRun echo, never from this help text. ON: tag each fired target into custom stencil using ")
	TEXT("the SHARED renderable predicate (AnomalyViewport::IsRenderableComponent), rasterise an ")
	TEXT("occlusion-correct silhouette mask after tonemap, and reduce it to a per-event SURVIVING-PIXEL COUNT. ")
	TEXT("A frame contributes only on POSITIVE evidence the custom-depth pass ran and the target rendered ")
	TEXT("visible. The mask is armed only on a tick where the target is KNOWN NOT HIDDEN, so a hide-type target ")
	TEXT("is measured post-revert; an event with no qualifying frame stays NOT_MEASURED. SLICE 2 REPORTING: ")
	TEXT("annotation.json's already-shipping mask{provided} carries the tri-state's bool - NOT_MEASURED false ")
	TEXT("(never measured, MUST be admitted), MEASURED_ZERO and MEASURED_NONZERO true. NO sub-fields are added ")
	TEXT("under mask and depth{} is untouched. SLICE 3 VETO, ZERO-ONLY: an event is removed from ")
	TEXT("annotation.json IF AND ONLY IF it is manifested AND its target was MEASURED at ZERO drawn pixels. ")
	TEXT("NOT_MEASURED is NEVER vetoed; a measured NON-ZERO count is NEVER vetoed however small a fraction of ")
	TEXT("its claimed extent it is - there is NO ratio and NO threshold. Removed events are counted in ")
	TEXT("run_summary vetoed_events, which stays DISJOINT from non_manifested_events; the captured frames are ")
	TEXT("NOT un-written. With this OFF no event has a record, so mask{provided} is false everywhere, nothing ")
	TEXT("is vetoed and the output is unchanged. Mid-run changes are ignored (stop first). ")
	TEXT("Usage: IAI.Capture.Mask <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.Mask <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetMaskMeasure(FCString::Atoi(*Args[0]) != 0);
				UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.Mask: EFFECTIVE READ-BACK = %d."),
					Cap->IsMaskMeasure() ? 1 : 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureMaskReduceCmd(
	TEXT("IAI.Capture.MaskReduce"),
	TEXT("m34 - HOW the visible mask is reduced to per-tag counts+bounds. gpu (the COMPILED DEFAULT): a compute ")
	TEXT("shader reduces the mask to a 5 KB per-tag table on the GPU and the CPU reads back the TABLE, not the ")
	TEXT("full surface - this removes the per-armed-frame render-thread W*H scan (the owner-bisected capture ")
	TEXT("hitch, journal 054 s7). cpu: THE NAMED BISECT (the IAI.Capture.SVE 0 / TickPin precedent) - the ")
	TEXT("pre-m34 full-surface readback + render-thread scan, one setting away, no rebuild, no re-cook. both: ")
	TEXT("run the two side by side and compare EVERY tag's count and bounds on EVERY armed frame, one greppable ")
	TEXT("line each (MASK-REDUCE COMPARE id=... IDENTICAL | FIRST-DIFF tag=... field=...), result fed from the ")
	TEXT("gpu table. The reduction is INTEGER-ATOMIC, so gpu and cpu are BIT-EXACT equal - any difference is a ")
	TEXT("defect, no tolerance. WHAT is measured, the veto rule, FAnomalyMaskResult and every artifact are ")
	TEXT("UNCHANGED across modes; inert while the mask itself is off. Takes effect BETWEEN RUNS. PRECEDENCE: ")
	TEXT("this console override beats DefaultGame.ini [AnomalyCapture] MaskReduceDefault, which beats the ")
	TEXT("compiled default (G88: a loose ini beside a package is a silent no-op, the cooked config wins). Read ")
	TEXT("the effective value and its provenance from the StartRun echo (maskReduce=...), never from this help ")
	TEXT("text. Usage: IAI.Capture.MaskReduce <gpu|cpu|both>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.MaskReduce <gpu|cpu|both>"));
				return;
			}
			EAnomalyMaskReduceMode Parsed;
			if (!ParseMaskReduceMode(Args[0], Parsed))
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("IAI.Capture.MaskReduce: '%s' is not one of gpu|cpu|both - REFUSED (G144: an ")
					TEXT("unrecognised value never silently becomes a default). Current value unchanged (%s)."),
					*Args[0], LexToStringAnomalyMaskReduceMode(GMaskReduceMode));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				if (Cap->IsCaptureActive())
				{
					UE_LOG(LogAnomalyCapture, Warning,
						TEXT("IAI.Capture.MaskReduce: ignored - a capture run is in progress."));
					return;
				}
				GMaskReduceMode = Parsed;
				GMaskReduceFromConsole = true;
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("IAI.Capture.MaskReduce: EFFECTIVE READ-BACK = %s (source=%s). Takes effect at the ")
					TEXT("next IAI.Capture.Start."),
					LexToStringAnomalyMaskReduceMode(GMaskReduceMode), DescribeMaskReduceSource());
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureTickPinCmd(
	TEXT("IAI.Capture.TickPin"),
	TEXT("THE BISECT SWITCH FOR THE CAPTURE-TIME ENGINE TICK-MODE PIN, in the IAI.Capture.SVE 0 tradition: one ")
	TEXT("setting that reaches the other behaviour with no rebuild and NO RE-COOK. On a decoupled-tick fork the ")
	TEXT("pin forces the fixed-sim/variable-render mode OFF for the duration of a capture and restores it at ")
	TEXT("finish. PRECEDENCE: this console override beats DefaultGame.ini [AnomalyCapture] bTickModePinDefault, ")
	TEXT("which beats the compiled default (on where the fork is detected). The override exists because a loose ")
	TEXT("ini beside a package is a NO-OP (G88) - the cooked config wins - so without it the unpinned control leg ")
	TEXT("would cost a second COOK, and the pinned-vs-unpinned A/B is the whole measurement. Settable BOTH ways: ")
	TEXT("0 for the unpinned control leg, 1 for the pinned leg. On a build where the pin compiled out this ")
	TEXT("command STILL EXISTS and says so - a silently missing command on the host that matters is the failure ")
	TEXT("mode we refuse. Mid-run changes are ignored (stop first). The effective value and its source print in ")
	TEXT("the single TICKPIN line at IAI.Capture.Start. Usage: IAI.Capture.TickPin <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.TickPin <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetTickPin(FCString::Atoi(*Args[0]) != 0);
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("IAI.Capture.TickPin: EFFECTIVE READ-BACK = %d (compiled=%d, source=%s)."),
					Cap->IsTickPinEnabled() ? 1 : 0,
					UAnomalyCaptureSubsystem::IsTickPinCompiled() ? 1 : 0,
					Cap->DescribeTickPinSource());
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureMaskProbeCmd(
	TEXT("IAI.Capture.MaskProbe"),
	TEXT("GATE ARTEFACT - default OFF, MUST be OFF in any build that ships (docs/PRE-DELIVERY-CHECKLIST.md). ")
	TEXT("ON: during a mask-measure run, issue ONE deliberate arm on a KNOWN-HIDDEN tick to prove the ")
	TEXT("255/StencilDummy detector, the end-of-frame confirmation and the frame-scoped discard are all LIVE ")
	TEXT("on this binary (F-6 item 5, G96 both ways). LOCK-1 is bypassed for that ONE arm only; the probe ")
	TEXT("frame is bucketed PROBE and can never contribute to a measurement. INERT IN DELIVERY MODE by a ")
	TEXT("guard at the fire site, regardless of this flag. Mid-run changes are ignored (stop first). ")
	TEXT("Usage: IAI.Capture.MaskProbe <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.MaskProbe <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetMaskProbe(FCString::Atoi(*Args[0]) != 0);
				UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.MaskProbe: EFFECTIVE READ-BACK = %d."),
					Cap->IsMaskProbe() ? 1 : 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureSveCmd(
	TEXT("IAI.Capture.SVE"),
	TEXT("Select the capture grab point (default OFF = backbuffer). ON: capture via a SceneViewExtension Ã¢â‚¬â€ scene ")
	TEXT("colour after tonemap and BEFORE Slate composites the UI, so the frame is UI-free, and the frame/state key ")
	TEXT("is recovered by IDENTITY through the view-family ring instead of by arm-to-present ORDER. OFF: the m21 ")
	TEXT("backbuffer path Ã¢â‚¬â€ the presented frame including game UI. Mid-run changes are ignored (stop first). The ")
	TEXT("packaged default is read at startup from DefaultGame.ini [AnomalyCapture] bSveCaptureDefault; this command ")
	TEXT("overrides it for the session. Usage: IAI.Capture.SVE <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.SVE <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetSveCapture(FCString::Atoi(*Args[0]) != 0);
				UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.SVE: EFFECTIVE READ-BACK = %d."),
					Cap->IsSveCapture() ? 1 : 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureContentClockCmd(
	TEXT("IAI.Capture.ContentClock"),
	TEXT("Select which clock the game's visible content advances on, so the honest fps stamp picks the right ")
	TEXT("rate on a slow run (default WALL). game: content follows the GAME clock (StackOBot world under fixed ")
	TEXT("step) Ã¢â‚¬â€ every frame is an exact 1/target game-time slice, so video.fps is stamped at TARGET at any ")
	TEXT("ratio and plays natural; a slow run is a capture-time perf issue, not a video defect. wall: content ")
	TEXT("follows the WALL clock (sequencer/real-time titles) Ã¢â‚¬â€ a run slower than target stamps the sustained ")
	TEXT("rate so the video plays at true speed (the m11 office fix). Packaged default: DefaultGame.ini ")
	TEXT("[AnomalyCapture] ContentClockDefault=game|wall; this command overrides it for the session. ")
	TEXT("Usage: IAI.Capture.ContentClock <game|wall>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.ContentClock <game|wall>"));
				return;
			}
			UAnomalyCaptureSubsystem* Cap = ResolveCapture(World);
			if (!Cap) { return; }
			if (Args[0].Equals(TEXT("game"), ESearchCase::IgnoreCase))
			{
				Cap->SetContentClock(UAnomalyCaptureSubsystem::EContentClock::Game);
			}
			else if (Args[0].Equals(TEXT("wall"), ESearchCase::IgnoreCase))
			{
				Cap->SetContentClock(UAnomalyCaptureSubsystem::EContentClock::Wall);
			}
			else
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("IAI.Capture.ContentClock: unknown token '%s' Ã¢â‚¬â€ expected 'game' or 'wall'. No change."), *Args[0]);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureFocusGateCmd(
	TEXT("IAI.Capture.FocusGate"),
	TEXT("Gate the first captured frame on game-window focus (default ON). ON: a capture Start ARMS immediately ")
	TEXT("but holds the first frame until the game window has foreground focus Ã¢â‚¬â€ so clicking Start in the ")
	TEXT("external dashboard (browser) does not record idle frames during the click-and-move-back gap; focus the ")
	TEXT("game window to begin, or IAI.Capture.Stop to cancel the armed run. The gate is skipped when there is no ")
	TEXT("game window at all (headless / Simulate), and a safety timeout starts the run anyway if focus never ")
	TEXT("arrives. Packaged default: DefaultGame.ini [AnomalyCapture] bFocusGateDefault; this command overrides it ")
	TEXT("for the session. Usage: IAI.Capture.FocusGate <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.FocusGate <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetFocusGate(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureCensusCmd(
	TEXT("IAI.Capture.Census"),
	TEXT("m36/m41 SELECTION CENSUS - candidate selection based on PIXELS ACTUALLY DRAWN, not bounds. m41 ")
	TEXT("flipped the COMPILED default to ON (with the mask's, since the census requires it); ")
	TEXT("[AnomalyCapture] bSelectionCensusDefault in DefaultGame.ini remains as an explicit provenance ")
	TEXT("readout, and this switch overrides whichever applies, for the session, BETWEEN RUNS. Read the ")
	TEXT("effective value and its provenance from the StartRun echo, never from this help text. ON: during a ")
	TEXT("capture run the m26 mask pass + m34 per-tag reduce run as a rolling multi-target CENSUS over the ")
	TEXT("prefiltered candidate set (frustum + poll radius + renderable type + exclusion patterns - NO bounds ")
	TEXT("occlusion trace, NO bounds coverage), up to 55 tags per census frame, batched until every candidate ")
	TEXT("is measured. Selection rule: MEASURED_ZERO is excluded categorically; MEASURED_NONZERO is eligible ")
	TEXT("iff measured drawn coverage >= IAI.Capture.CensusFloor; NOT_MEASURABLE falls back to the bounds path ")
	TEXT("per reason (nanite/tag_failed/hidden/not_yet_measured), except translucent-without-opt-in which is ")
	TEXT("EXCLUDED (IAI.Capture.CensusTranslucent). Requires the mask (IAI.Capture.Mask) and async capture. ")
	TEXT("The armed-frame measurement and the ZERO-ONLY veto are UNCHANGED and remain the backstop; ")
	TEXT("annotation.json's field set does not move. Usage: IAI.Capture.Census <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.Census <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetCensus(FCString::Atoi(*Args[0]) != 0);
				UE_LOG(LogAnomalyCapture, Log, TEXT("IAI.Capture.Census: EFFECTIVE READ-BACK = %d."),
					Cap->IsCensus() ? 1 : 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureCensusFloorCmd(
	TEXT("IAI.Capture.CensusFloor"),
	TEXT("m36 - the census eligibility floor, as a PERCENT of the viewport area of MEASURED DRAWN pixels ")
	TEXT("(drawn_px/frame_px), compiled default 6.0. A MEASURED_NONZERO candidate below the floor is not ")
	TEXT("selectable. DELIBERATELY a separate knob from IAI.SetMinScreenCoverage (whose operand stays the ")
	TEXT("BOUNDS rect and which still governs the NOT_MEASURABLE fallback path). Out-of-range is REFUSED, ")
	TEXT("never clamped. PRECEDENCE: console > DefaultGame.ini [AnomalyCapture] ")
	TEXT("CensusMinDrawnCoveragePctDefault > compiled 0.5 (m37 lowered it from 6.0). Takes effect BETWEEN ")
	TEXT("RUNS; the effective value echoes at StartRun. Usage: IAI.Capture.CensusFloor <pct>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.CensusFloor <pct>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetCensusFloorPct(FCString::Atof(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureCensusCeilingCmd(
	TEXT("IAI.Capture.CensusCeiling"),
	TEXT("m37 - the census eligibility CEILING, as a PERCENT of the view-rect area of MEASURED DRAWN pixels ")
	TEXT("(drawn_px/frame_px), compiled default 25.0. The band is INCLUSIVE: a candidate is eligible iff ")
	TEXT("floor <= coverage <= ceiling. A MEASURED_NONZERO candidate ABOVE the ceiling is EXCLUDED ")
	TEXT("CATEGORICALLY - at scenery scale the LABEL is unusable, which is NOT the same as the anomaly ")
	TEXT("failing (a landscape hide blacks the frame and boxes half of it). SET <= 0 TO DISABLE the ceiling ")
	TEXT("entirely; StartRun says DISABLED out loud so a disabled ceiling can never read like a healthy one. ")
	TEXT("Above 100 is REFUSED, never clamped. PRECEDENCE: console > DefaultGame.ini [AnomalyCapture] ")
	TEXT("CensusMaxDrawnCoveragePctDefault > compiled 25.0. Takes effect BETWEEN RUNS; the effective value ")
	TEXT("echoes at StartRun. Usage: IAI.Capture.CensusCeiling <pct>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.CensusCeiling <pct>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetCensusCeilingPct(FCString::Atof(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureCensusMaxAgeCmd(
	TEXT("IAI.Capture.CensusMaxAge"),
	TEXT("m36/m41 - the FLOOR OF THE FRESHNESS WINDOW for a census verdict at fire time, in GAME TICKS ")
	TEXT("(compiled default 12, ini [AnomalyCapture] CensusMaxVerdictAgeTicksDefault). m41 CHANGED THE ")
	TEXT("SEMANTICS: the window is max(this knob, lastCompletedCycleTicks + 8), so it can never be shorter ")
	TEXT("than one census cycle. A fixed 12 on a host whose cycle exceeds 12 ticks expires the ")
	TEXT("EARLIEST-MEASURED candidates before the cycle even closes, biasing selection toward whatever was ")
	TEXT("measured last, and the only loud signal fires on ALL-fallback so a PARTIAL bias was silent. A ")
	TEXT("verdict older than the window is EXPIRED: the candidate falls back to the bounds path meanwhile. ")
	TEXT("0 STILL expires everything and is still the P-C11 loud-inert control (special-cased, so m41 does ")
	TEXT("not retire that lever by accident): every fire then logs the all-fallback WARNING and increments ")
	TEXT("census_fires_fallback_all. Read the EFFECTIVE window from the StartRun echo and from each ")
	TEXT("'Auto.Fire: census consulted=' line. Out-of-range is REFUSED. Takes effect BETWEEN ")
	TEXT("RUNS. Usage: IAI.Capture.CensusMaxAge <ticks>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.CensusMaxAge <ticks>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetCensusMaxVerdictAgeTicks(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureCensusTranslucentCmd(
	TEXT("IAI.Capture.CensusTranslucent"),
	TEXT("m36 R2 - whether a candidate whose EVERY renderable slot is translucent WITHOUT ")
	TEXT("AllowTranslucentCustomDepthWrites is EXCLUDED from selection (compiled default ON, ini ")
	TEXT("[AnomalyCapture] bCensusExcludeTranslucentDefault). Such a target cannot write custom depth ")
	TEXT("(CustomDepthRendering.cpp ignores translucent materials without the opt-in), so measuring it would ")
	TEXT("produce a FALSE ZERO - the H6 route-e shape - and the owner ruled such targets unusable anyway ")
	TEXT("(the decal case, journal 060). OFF measures them instead (the route-e v2 experiment, no cook ")
	TEXT("needed). Counted in census_excluded_translucent. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Capture.CensusTranslucent <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.CensusTranslucent <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetCensusExcludeTranslucent(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureCensusTranslucentWritersCmd(
	TEXT("IAI.Capture.CensusTranslucentWriters"),
	TEXT("m41 - whether a translucent slot that opts into AllowTranslucentCustomDepthWrites still counts as ")
	TEXT("translucent-only (compiled default OFF, ini [AnomalyCapture] ")
	TEXT("bCensusIncludeTranslucentCustomDepthWritersDefault). TWO KNOBS, ONE QUESTION EACH: ")
	TEXT("IAI.Capture.CensusTranslucent decides WHETHER translucent-only candidates are excluded at all; this ")
	TEXT("one decides WHETHER the custom-depth opt-in rescues them. It is consulted only when the first is ON. ")
	TEXT("OFF (the m41 default) EXCLUDES translucent-only candidates REGARDLESS of the opt-in: with the opt-in ")
	TEXT("the census measures a GEOMETRIC SILHOUETTE for a target that contributes no visible colour (a fog ")
	TEXT("card), it passes the floor, it is selected, it is hidden, and nothing visibly changes - and the ")
	TEXT("armed-frame veto reads THE SAME custom-depth silhouette, so on that class the census and the veto ")
	TEXT("are NOT independent checks. ON restores the pre-m41 behaviour for hosts that want glass-type ")
	TEXT("targets. Counted in census_excluded_translucent. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Capture.CensusTranslucentWriters <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.CensusTranslucentWriters <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetCensusIncludeTranslucentWriters(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureTargetMaskCmd(
	TEXT("IAI.Capture.TargetMask"),
	TEXT("m43 TARGET ID MASK - one 8-bit grayscale PNG per captured frame at target_mask/frame_NNNNN.png, ")
	TEXT("numbered by SESSION INDEX so it sorts with Actual_Frames. Non-zero pixel values are the stencil ")
	TEXT("tags of the ANOMALY TARGETS visible in that frame; 0 is background. mask_map.json maps ")
	TEXT("value+event to target name and anomaly type; labels.jsonl gains mask_file and mask_state on the ")
	TEXT("frame row and mask_value on each anomaly row. THIS IS NOT A MASK OF EVERY OBJECT IN THE SCENE - ")
	TEXT("only anomaly targets appear, by design. m44: a FILE EXISTS IF AND ONLY IF IT HAS CONTENT - no ")
	TEXT("all-zero PNG is ever written. mask_state says which of three facts a frame carries: 'present' ")
	TEXT("(measured, a target was visible, mask_file names the file), 'empty' (measured, the target drew ")
	TEXT("nothing) and 'unmeasured' (NO measurement exists). empty and unmeasured are different facts. ")
	TEXT("It reuses the m26 ")
	TEXT("visible-mask pass - no new shader, no new render pass - and does NOT change the m26 measurement, ")
	TEXT("the veto or annotation.json. Requires IAI.Capture.Mask. REFUSED when IAI.Capture.OutputHeight is ")
	TEXT("non-zero, because a label mask must never be filtered. COMPILED default ON; ini ")
	TEXT("[AnomalyCapture] bTargetMaskDefault. Takes effect BETWEEN RUNS; delivery mode does NOT suppress ")
	TEXT("it. Usage: IAI.Capture.TargetMask <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.TargetMask <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetTargetMask(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureTexCorruptWarmDrawCmd(
	TEXT("IAI.Capture.TexCorruptWarmDraw"),
	TEXT("m53 WARM DRAW. When a run targets an m53 id (or has one enabled in the pool), a 2-frame NON-CAPTURING phase runs ")
	TEXT("between the run start and the lead-in and draws each corruptor once into small scratch targets of each format ")
	TEXT("(the allocation update, a clear, a draw and one per-mip copy), then releases them, so first-use PSO creation can ")
	TEXT("happen outside captured frames. That it hits the same PSOs is NOT proved; G-COST measures the first Apply with it on ")
	TEXT("and off. Runs that involve no m53 id are unchanged. COMPILED default ON. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Capture.TexCorruptWarmDraw <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.TexCorruptWarmDraw <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetTexCorruptWarmDraw(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureShaderPrewarmCmd(	TEXT("IAI.Capture.ShaderPrewarm"),
	TEXT("m47 SHADER READINESS PREWARM. Before the first armed frame of a run, calls ")
	TEXT("UMaterialInterface::EnsureIsComplete() on every material this plugin can swap in - the ")
	TEXT("missing_texture checker and the corrupted_texture pink - which submits any missing shader jobs at ")
	TEXT("ForceLocal priority and BLOCKS until they land. WHY IT EXISTS: in the EDITOR a material whose ")
	TEXT("shader map is incomplete does not draw itself. FMaterialRenderProxy::GetMaterialWithFallback walks ")
	TEXT("to a complete fallback - terminating at the engine default material - and kicks the compile from ")
	TEXT("the RENDER THREAD at draw time, so the first frames of an anomaly can show the fallback while the ")
	TEXT("label says the anomaly is present. The engine body of EnsureIsComplete is WITH_EDITOR only, so a ")
	TEXT("packaged build reaches this and does nothing: the cost and the benefit are both editor-side, and ")
	TEXT("a packaged zero is a READING, not a test that passed. run_summary gains shader_prewarm_ms, ")
	TEXT("shader_prewarm_incomplete and frames_shaders_pending. COMPILED default ON; ini [AnomalyCapture] ")
	TEXT("bShaderPrewarmDefault. Takes effect BETWEEN RUNS. OFF is the CONTROL leg. ")
	TEXT("Usage: IAI.Capture.ShaderPrewarm <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.ShaderPrewarm <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetShaderPrewarm(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorld GBenchForceAnomalyShaderRecompileCmd(
	TEXT("IAI.Bench.ForceAnomalyShaderRecompile"),
	TEXT("BENCH DEVICE, console only - no ini key, never in a client payload. Clears the shader cache of ")
	TEXT("both anomaly swap materials and asks for a recompile, so their shader maps go INCOMPLETE and the ")
	TEXT("next draws resolve to the engine fallback. It exists to prove the m47 counter can FIRE: this bench's ")
	TEXT("derived-data cache is warm, so an honest editor leg reads incomplete=0 throughout, and a zero from ")
	TEXT("an instrument never shown to fire is blindness rather than a reading (G96). It is also the ")
	TEXT("DISCRIMINATOR for what the fallback looks like - measure the target's pixels while it is incomplete ")
	TEXT("and you learn the fallback's actual colour instead of assuming one. WITH_EDITOR only; a packaged ")
	TEXT("build REFUSES BY NAME, which is itself the measurement that a cooked build cannot enter this path."),
	FConsoleCommandWithWorldDelegate::CreateLambda(
		[](UWorld* World)
		{
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->BenchForceAnomalyShaderRecompile();
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchProbeSceneTextureUsageCmd(
	TEXT("IAI.Bench.ProbeSceneTextureUsage"),
	TEXT("BENCH DEVICE, console only - no ini key, never in a client payload, touches no level and no ")
	TEXT("capture. Resolves ONE named material through EXACTLY the code path the m41 host-PP preflight ")
	TEXT("uses (GetMaterialResource -> GetGameThreadShaderMap -> UsesSceneTexture) and prints the scene ")
	TEXT("textures it finds. It exists because a synthetic level with no post-process volume and a ")
	TEXT("camera-less pawn makes the preflight read 0 volumes / 0 blends / 0 materials, which is a TRUE ")
	TEXT("answer on that fixture and simultaneously proves nothing about the query - blindness and a clean ")
	TEXT("read are the same number there (G96). This probe separates them WITHOUT depending on any level. ")
	TEXT("Usage: IAI.Bench.ProbeSceneTextureUsage <object path>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Usage: IAI.Bench.ProbeSceneTextureUsage <object path>"));
				return;
			}

			const FString Path = Args[0];
			UMaterialInterface* MI = LoadObject<UMaterialInterface>(nullptr, *Path);
			if (!MI)
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Bench.ProbeSceneTextureUsage: '%s' -> NOT PRESENT IN THIS CONTAINER. That is a ")
					TEXT("MEASUREMENT, not a failure, and no substitute material is chosen for you."),
					*Path);
				return;
			}

			const ERHIFeatureLevel::Type FeatureLevel =
				(World && World->Scene) ? World->Scene->GetFeatureLevel() : GMaxRHIFeatureLevel;

			const FMaterialResource* Resource = MI->GetMaterialResource(FeatureLevel);
			FMaterialShaderMap* ShaderMap = Resource ? Resource->GetGameThreadShaderMap() : nullptr;
			if (!ShaderMap)
			{
				UE_LOG(LogAnomalyCapture, Warning,
					TEXT("Bench.ProbeSceneTextureUsage: '%s' -> resource=%d shaderMap=0. The material is ")
					TEXT("present but carries no game-thread shader map at this feature level, so the query ")
					TEXT("has nothing to read. Reported, not worked around."),
					*Path, Resource ? 1 : 0);
				return;
			}

			struct FProbeId { const TCHAR* Name; ESceneTextureId Id; };
			static const FProbeId Ids[] =
			{
				{ TEXT("CustomDepth"),       PPI_CustomDepth },
				{ TEXT("CustomStencil"),     PPI_CustomStencil },
				{ TEXT("PostProcessInput0"), PPI_PostProcessInput0 },
				{ TEXT("SceneColor"),        PPI_SceneColor },
				{ TEXT("SceneDepth"),        PPI_SceneDepth },
				{ TEXT("WorldNormal"),       PPI_WorldNormal },
				{ TEXT("Velocity"),          PPI_Velocity },
			};

			FString Found;
			int32 NumFound = 0;
			for (const FProbeId& Probe : Ids)
			{
				if (ShaderMap->UsesSceneTexture((uint32)Probe.Id))
				{
					Found += FString::Printf(TEXT(" %s"), Probe.Name);
					++NumFound;
				}
			}

			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("Bench.ProbeSceneTextureUsage: '%s' -> domain=%d blendMode=%d sceneTextures=%d [%s ] ")
				TEXT("customDepth=%d customStencil=%d. Read through the SAME path as the preflight, so a ")
				TEXT("bit that lights here is a bit the preflight can see."),
				*Path, (int32)MI->GetMaterial()->MaterialDomain, (int32)MI->GetBlendMode(),
				NumFound, Found.IsEmpty() ? TEXT(" none") : *Found,
				ShaderMap->UsesSceneTexture(PPI_CustomDepth) ? 1 : 0,
				ShaderMap->UsesSceneTexture(PPI_CustomStencil) ? 1 : 0);
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchMaskPairingProbeCmd(
	TEXT("IAI.Bench.MaskPairingProbe"),
	TEXT("BENCH DEVICE, default OFF, console only - no ini key, never in a client payload. ON spawns a ")
	TEXT("MOVABLE magenta cube in front of the settled bench camera, tags it ONCE at spawn (so no ")
	TEXT("render-state recreate can confound the reading) and alternates its position every captured tick. ")
	TEXT("The picture is the trusted reference because the capturer has the m31 frame handshake; the mask ")
	TEXT("centroid for the probe's tag is compared against it. A mask that shows the PREVIOUS tick's ")
	TEXT("position is a mask arm served by the PREVIOUS render. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Bench.MaskPairingProbe <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.MaskPairingProbe <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchMaskPairingProbe(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchTeleportOffscreenAtCmd(
	TEXT("IAI.Bench.TeleportTargetOffscreenAt"),
	TEXT("BENCH DEVICE, default -1 (OFF), console only - no ini key, never in a client payload. On the tick ")
	TEXT("that arms captured frame session_index=<si>, every live fire's target actor is teleported ")
	TEXT("+1,000,000 cm in Z and left there for the rest of the run; the original locations are restored at ")
	TEXT("FinishRun. The target is NOT hidden and stays tagged, so the mask is still armed and still ")
	TEXT("MEASURED - it just finds nothing. This is the F4 shape from the Concorde feedback (a labelled ")
	TEXT("window whose target is not on screen) and it is what makes m49's OBS-2 gate able to FAIL (G96): ")
	TEXT("from <si> on, target_pixels must read 0 (not -1), observable must read false, those indices must ")
	TEXT("leave affected_frames, and injected_frames must NOT change. With it OFF the run is byte-inert. ")
	TEXT("Takes effect BETWEEN RUNS. Usage: IAI.Bench.TeleportTargetOffscreenAt <si|-1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.TeleportTargetOffscreenAt <si|-1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchTeleportOffscreenAt(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchRetakeMaterialAfterCmd(
	TEXT("IAI.Bench.RetakeMaterialAfter"),
	TEXT("BENCH DEVICE, default -1 (OFF), console only - no ini key, never in a client payload. On the tick ")
	TEXT("that arms captured frame session_index=<si>, every live fire's target has EVERY mesh material ")
	TEXT("slot override cleared to the mesh's built-in default - the shape a host that re-takes ownership of ")
	TEXT("its own materials presents to us (the m17/Concorde case). It synthesises the SYMPTOM, not the ")
	TEXT("cause. For missing_texture and corrupted_texture, IsVisualConditionHeld then reads FALSE from ")
	TEXT("that frame on, which is what makes m49's OBS-3 gate able to FAIL (G96): observable must go false ")
	TEXT("and run_summary.frames_condition_lost must exceed 0. Note frames_condition_lost is STRUCTURALLY ")
	TEXT("ZERO for hide-class and toggle-class ids, so this lever only bites on the two texture types. With ")
	TEXT("it OFF the run is byte-inert. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Bench.RetakeMaterialAfter <si|-1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.RetakeMaterialAfter <si|-1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchRetakeMaterialAfter(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchRawRevertAtCmd(
	TEXT("IAI.Bench.RawRevertAt"),
	TEXT("BENCH DEVICE, default -1 (OFF), console only - no ini key, never in a client payload. On the tick that ")
	TEXT("arms captured frame session_index=<si>, every auto live fire's anomaly is reverted with the injector's raw ")
	TEXT("RevertAnomaly (what IAI.Revert typed mid-event does) while the auto live-fire entry stays retained until ")
	TEXT("its scheduled end. It proves the 090-05 F1 rule from pixels: from that frame on a FireWindow event must be ")
	TEXT("unlabelled and flagged effect_interrupted. With it OFF the run is byte-inert. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Bench.RawRevertAt <si|-1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.RawRevertAt <si|-1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchRawRevertAt(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchCensusMaskDumpCmd(
	TEXT("IAI.Bench.CensusMaskDump"),
	TEXT("BENCH DEVICE, default 0 (OFF), console only - no ini key, never in a client payload, and forced ")
	TEXT("OFF in delivery mode. N writes the CENSUS batch's own mask PNG for the first N collected batches ")
	TEXT("to census_mask/tick_<armTick>.png, plus one JSON row per batch in ")
	TEXT("census_mask/census_mask_map.jsonl naming each tag's actor, pixel count and drawn bounds. It is a ")
	TEXT("PNG WRITE, NOT A NEW PASS - the census already does a full mask readback and a per-tag reduce ")
	TEXT("every cycle and discards the pixels. WHY IT EXISTS: the census is the only thing in this system ")
	TEXT("that tags a NON-ANOMALOUS object, so it is the only way to get a tagged-vs-untagged frame pair ")
	TEXT("whose only difference is the tag - which is what deciding whether a host post-process stencil ")
	TEXT("reader draws on our tags requires, with the anomaly's own appearance change absent. armTick is ")
	TEXT("GFrameCounter at arm and joins to labels.jsonl frame_index. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Bench.CensusMaskDump <n>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.CensusMaskDump <n>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchCensusMaskDump(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchTagPoolLimitCmd(
	TEXT("IAI.Bench.TagPoolLimit"),
	TEXT("BENCH DEVICE, default 0 (OFF), console only - no ini key, never in a client payload. N narrows the ")
	TEXT("ASSIGNABLE stencil pool to 200..200+N-1 so the event tag allocator's TAG-POOL EXHAUSTED fallback ")
	TEXT("can be reached ON DEMAND. m50 step 0 measured that fallback to be the SOLE producer of the G246 ")
	TEXT("one-value/two-objects defect, and the natural incidence is timing-dependent (12 of 448 ")
	TEXT("tag-instances on the m49 A1 binary, 0 of 448 on the A2 binary), so a natural leg is not a reliable ")
	TEXT("before-picture. Takes effect BETWEEN RUNS. Usage: IAI.Bench.TagPoolLimit <n>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.TagPoolLimit <n>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchTagPoolLimit(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchVetoArmUngatedCmd(
	TEXT("IAI.Bench.VetoArmUngated"),
	TEXT("BENCH DEVICE, default 0 (OFF = gated), console only - no ini key, never in a client payload. ")
	TEXT("OFF, a DEFERRED-ONSET record is armed for the m26 veto only on ticks inside its LABELLED window. ")
	TEXT("ON restores the pre-fix ungated arm EXACTLY: the whole 4-arm budget is spent on the four ticks ")
	TEXT("after the record is created, which for a deferred-onset anomaly is entirely PRE-ROLL (measured ")
	TEXT("19-22 captured frames), so the veto judges an event on frames that are not the event's frames. ")
	TEXT("Its job is to make the gated leg able to FAIL (G96) - without it, 'every arm lies inside ")
	TEXT("injected_frames' is unfalsifiable. It is byte-inert for every anomaly that is not deferred-onset, ")
	TEXT("and stuck_low_mip is the only one. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Bench.VetoArmUngated <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.VetoArmUngated <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchVetoArmUngated(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchForceTagCollisionCmd(
	TEXT("IAI.Bench.ForceTagCollision"),
	TEXT("BENCH DEVICE, default -1 (OFF), console only - no ini key, never in a client payload. On the tick ")
	TEXT("that arms captured frame session_index=N, one visible non-target actor is tagged with a LIVE ")
	TEXT("EVENT'S own stencil value, so that value carries two objects in that frame's mask. It is m50's G2 ")
	TEXT("lever and its whole job is to prove the SINGLE-OWNER gate can FAIL (G96) - that gate replaces ")
	TEXT("MASK-TIE, which passed this defect for two milestones because the intruder is in the reduce table ")
	TEXT("AND in the delivered PNG, so the tie reads MATCH. It bypasses the allocator deliberately, so it ")
	TEXT("fires whatever the allocator does. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Bench.ForceTagCollision <sessionIndex|-1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.ForceTagCollision <sessionIndex|-1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchForceTagCollision(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchCensusFixedExpiryCmd(
	TEXT("IAI.Bench.CensusFixedExpiry"),
	TEXT("BENCH DEVICE, default OFF, console only - no ini key, never in a client payload. ON forces the ")
	TEXT("PRE-m41 FIXED census expiry window (IAI.Capture.CensusMaxAge alone, cycle length ignored) instead ")
	TEXT("of m41's max(knob, lastCompletedCycleTicks + 8). It exists so D-G1's A-side and B-side run on ONE ")
	TEXT("BINARY - m40's L2 leg needed an unarchived intermediate build for exactly this reason and that is ")
	TEXT("not repeated. Takes effect BETWEEN RUNS. Usage: IAI.Bench.CensusFixedExpiry <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.CensusFixedExpiry <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchCensusFixedExpiry(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchCensusBatchCapCmd(
	TEXT("IAI.Bench.CensusBatchCap"),
	TEXT("BENCH DEVICE, default 0 (off), console only - no ini key, never in a client payload. Caps the ")
	TEXT("number of candidates tagged per census batch, which stretches one census cycle over many more ")
	TEXT("ticks. D-G1 uses it to manufacture a cycle longer than the expiry knob without needing a host with ")
	TEXT("hundreds of candidates. Out-of-range is REFUSED. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Bench.CensusBatchCap <0..55>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.CensusBatchCap <0..55>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchCensusBatchCap(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GBenchCensusDropEntryCmd(
	TEXT("IAI.Bench.CensusDropEntry"),
	TEXT("BENCH DEVICE, default 0 (off), console only - no ini key, never in a client payload. N omits every ")
	TEXT("Nth prefiltered actor from the census's own candidate list while leaving it fully visible to the ")
	TEXT("FIRE path, so those actors reach selection with NO census entry and must read 'unseen'. This is ")
	TEXT("E-G2, the positive control for census_fires_unseen_candidates: without it a zero on a client host ")
	TEXT("would be blindness rather than a reading (G96). Out-of-range is REFUSED. Takes effect BETWEEN RUNS. ")
	TEXT("Usage: IAI.Bench.CensusDropEntry <0..64>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Bench.CensusDropEntry <0..64>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetBenchCensusDropEveryNth(FCString::Atoi(*Args[0]));
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureCensusReservationCmd(
	TEXT("IAI.Capture.CensusReservation"),
	TEXT("m36 R10 - host stencil reservation (default ON). At StartRun, every stencil value in 200..254 found ")
	TEXT("on a component with bRenderCustomDepth that the plugin did not tag is RESERVED for the run and never ")
	TEXT("assigned by the census or the event allocator, so host pixels cannot be COUNTED under a plugin tag. ")
	TEXT("OFF is a GATE LEVER for the P-C12 companion only (proving the instrument can fail, G96) and must be ")
	TEXT("ON in any real leg. Takes effect BETWEEN RUNS. Usage: IAI.Capture.CensusReservation <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.CensusReservation <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetCensusReservation(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureCensusLeakProbeCmd(
	TEXT("IAI.Capture.CensusLeakProbe"),
	TEXT("GATE ARTEFACT - default OFF, MUST be OFF in any build that ships. ON: the census DELIBERATELY leaves ")
	TEXT("exactly one tagged component un-restored, so the final CENSUS-HYGIENE check is proven able to report ")
	TEXT("a DIFF (P-C6 companion, G96 - a clean pass from an instrument never proven able to fail is not a ")
	TEXT("pass). Inert in delivery mode by guard. Usage: IAI.Capture.CensusLeakProbe <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.CensusLeakProbe <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetCensusLeakProbe(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureCensusCoArmCmd(
	TEXT("IAI.Capture.CensusCoArm"),
	TEXT("GATE ARTEFACT - default OFF, MUST be OFF in any build that ships. ON: the census arms ONLY on ticks ")
	TEXT("where the event mask also armed, forcing the census arm to queue BEHIND the event arm on the SVE and ")
	TEXT("pop on the NEXT view family - the P-C10 delayed-pop attribution control (R4: tags stay on until ")
	TEXT("collected, values never reused in flight, so a delayed pop must still attribute every count to the ")
	TEXT("right candidate). Inert in delivery mode by guard. Usage: IAI.Capture.CensusCoArm <0|1>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.CensusCoArm <0|1>"));
				return;
			}
			if (UAnomalyCaptureSubsystem* Cap = ResolveCapture(World))
			{
				Cap->SetCensusCoArm(FCString::Atoi(*Args[0]) != 0);
			}
		}));

static FAutoConsoleCommandWithWorldAndArgs GCaptureCensusHostTagCmd(
	TEXT("IAI.Capture.CensusHostTag"),
	TEXT("GATE ARTEFACT - default absent, MUST NOT be used outside a gate leg. Sets bRenderCustomDepth plus ")
	TEXT("the given CustomDepthStencilValue on every primitive component of the exact-named actor, DIRECTLY ")
	TEXT("and OUTSIDE the plugin's tag map - simulating HOST-set custom depth for the P-C12 reservation ")
	TEXT("control. The plugin will treat that value as host-owned: with reservation ON it must appear in the ")
	TEXT("StartRun reserved set and never be assigned. This command does NOT restore anything; the state ")
	TEXT("persists for the process. Usage: IAI.Capture.CensusHostTag <ActorName> <value>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 2 || !World)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Usage: IAI.Capture.CensusHostTag <ActorName> <value>"));
				return;
			}
			const int32 Value = FMath::Clamp(FCString::Atoi(*Args[1]), 0, 255);
			int32 Touched = 0;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Actor = *It;
				if (!Actor || !Actor->GetName().Equals(Args[0], ESearchCase::IgnoreCase))
				{
					continue;
				}
				TInlineComponentArray<UPrimitiveComponent*> Prims;
				Actor->GetComponents(Prims);
				for (UPrimitiveComponent* Prim : Prims)
				{
					Prim->SetCustomDepthStencilValue(Value);
					Prim->SetRenderCustomDepth(true);
					++Touched;
				}
				break;
			}
			UE_LOG(LogAnomalyCapture, Warning,
				TEXT("IAI.Capture.CensusHostTag: actor '%s' value %d -> %d component(s) set OUTSIDE the plugin ")
				TEXT("tag map (GATE USE ONLY - simulates host-set custom depth; 0 components means the actor was ")
				TEXT("not found by exact name)."),
				*Args[0], Value, Touched);
		}));

#endif
