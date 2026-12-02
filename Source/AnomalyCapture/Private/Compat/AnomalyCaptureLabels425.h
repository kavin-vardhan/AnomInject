#pragma once
#include "AnomalyCaptureFeatures.h"
#if ANOMALY_CAPTURE_FRAMES425
#include "CoreMinimal.h"
#include "HAL/IConsoleManager.h"
#include "AnomalyLabelFrame425.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "AnomalyMasks425.h"
#include "AnomalyStreetBench425.h"
#include "AnomalyAnnotation425.h"
#include "AnomalyCameraSession425.h"

struct FAnomalyPacingReport425
{
    bool bValid = false;
    bool bPaced = true;
    int32 TargetFps = 30;
    double SustainedWallFps = 30.0;
    double SpeedRatio = 1.0;
    double GameWallSpeed = 1.0;
    double StampedFps = 30.0;
    double GameClockSpeedRatio = 1.0;
    bool bSlowerThanRealtime = false;
    int32 SlowTicksUnderTarget = 0;
    double MaxTickWallMs = 0.0;
};

class FAnomalyCaptureLabels425
{
public:
    bool Start(UWorld* World, const FString& Directory, bool Boundary, int32 InTargetFps = 30, bool bInPace = true);
    void SetNext(int32 Index) { Next = Index; }
    bool Snapshot(UWorld* World, uint64 Request, bool bPaceApplied);
    bool Observe(const FAnomalyCapturedFrame& Frame);
    bool Ready() const { return Prepared == Next && (!Street || Street->Ready(Next)); }
    bool Pair(const FAnomalyLabelKey425& Key, const FString& File);
    void Stop(int32 Written, int32 Dropped, bool Complete, bool StoppedByUser = false, const FAnomalyPacingReport425* Pacing = nullptr);
    void Abort();
    uint64 Epoch() const { return RunEpoch; }
    bool Failed() const { return !Failure.IsEmpty(); }
    const FString& FailureReason() const { return Failure; }
private:
    void Prepare(UWorld* World, ELevelTick TickType, float Delta);
    FAnomalyCameraSession425 SessionGlobals;
    TMap<FString,AnomalyAnnotation425::FSessionTransition> Transitions;
    TUniquePtr<FAnomalyMasks425> MaskOwner;
    TUniquePtr<FAnomalyStreetBench425> Street;
    TMap<FString,AnomalyAnnotation425::FSessionEvent> AnnotationEvents;
    TMap<FString,double> CoverageSum;
    TMap<FString,int32> CoverageCount;
    TWeakObjectPtr<UWorld> Owner;
    FDelegateHandle PrepareHandle;
    FString Output;
    FString Failure;
    uint64 RunEpoch = 0;
    int32 Next = 0;
    int32 Prepared = -1;
    bool BoundaryOnly = false;
    bool SavedFixed = false;
    int32 TargetFps = 30;
    bool bPaceConfigured = true;
    double SavedDelta = 0;
    double Started = 0;
    TMap<uint64, TSharedPtr<FJsonObject>> Pending;
    TMap<int32, TSharedPtr<FJsonObject>> Frames;
    TMap<FString,TSharedPtr<FJsonObject>> MaskMap;
    TArray<TSharedPtr<FJsonValue>> Commands;
    TMap<FString,TSharedPtr<FJsonObject>> Events;
    TSet<FString> PreviousFires;
    FIntPoint Size = FIntPoint::ZeroValue;
    bool Initialized = false;
    bool AutoStarted = false;
    bool SavedEnabled = false;
    bool SavedRunning = false;
    bool SavedPersist = false;
    int32 SavedSeed = 0;
    int32 SavedMax = 1;
    float SavedIntervalMin = 0, SavedIntervalMax = 0, SavedHoldMin = 0, SavedHoldMax = 0;
    TArray<FString> SavedIds;
    bool bSavedDynRes = false;
    int32 SavedDynResMode = 0;
    EConsoleVariableFlags SavedDynResFlags = ECVF_Default;
    bool bSavedScreenPct = false;
    float SavedScreenPct = 100.0f;
    EConsoleVariableFlags SavedScreenPctFlags = ECVF_Default;
};

namespace AnomalyCaptureC2
{
    bool Enabled();
    bool Street();
    bool FreePlay();
    bool Evidence();
    bool Boundary();
    bool Masks();
    void Finished(UWorld* World, bool Success);
    bool StartC5(UWorld* World,const FString& Root,int32 Seed,const TArray<FString>& Routes,bool ExitOnFinish,FString& Error);
    bool StartFreePlay(UWorld* World,const FString& Root,int32 Seed,int32 Count,const TArray<FString>& Routes,FString& Error);
    bool Pending(UWorld* World);
    bool Starting(UWorld* World);
    void Cancel(UWorld* World);
}
#endif
