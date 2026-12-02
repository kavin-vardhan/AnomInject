#pragma once
#include "AnomalyCaptureFeatures.h"
#include "CoreMinimal.h"
#if ANOMALY_CAPTURE_FRAMES425
#include "AnomalyCaptureBackend425.h"
#include "Async/Future.h"
#include "AnomalyCaptureLabels425.h"
#include "AnomalyCaptureDiagnostic425.h"
class FAnomalyCaptureSession425
{
public:
    bool Start(UWorld* World, const FString& Directory, int32 Count, bool bInPng = true, int32 InTargetFps = 30, bool bInPace = true);
    void Tick(UWorld* World,ELevelTick TickType,FName Hook);
    void Stop();
    void RequestStop();
    bool IsRunning() const { return Running; }
    int32 Written() const { return Completed; }
    int32 RequestedFrames() const { return Requested; }
    int32 PlannedFrames() const { return Count; }
    const FAnomalyPacingReport425& LastPacing() const { return PacingReport; }
private:
    bool PaceThisTick();
    void ComputePacingReport();
    TUniquePtr<IAnomalyCaptureBackend> Backend;
    TUniquePtr<FAnomalyCaptureLabels425> Labels;
    TUniquePtr<FAnomalyCaptureDiagnostic425> Diagnostic;
    TWeakObjectPtr<UWorld> SessionWorld;
    TArray<TFuture<bool>> Writes;
    TArray<FString> Rows;
    FString Output;
    FString RHI;
    FString FailureReason;
    uint64 NextId = 1;
    int32 Requested = 0;
    int32 Completed = 0;
    int32 Count = 0;
    int32 Failures = 0;
    int32 PeakPendingWrites = 0;
    int32 WriterDrains = 0;
    bool Running = false;
    bool Draining = false;
    double DrainStarted = 0;
    double Started = 0;
    double LastProgress = 0;
    bool FreePlay = false;
    bool UsePng = true;
    int32 TargetFps = 30;
    bool bPaceCapture = true;
    bool bPaceInitialized = false;
    double NextPaceWallTarget = 0.0;
    int32 CaptureGameTicks = 0;
    int32 TicksAtFirstArm = -1;
    int32 TicksAtLastArm = -1;
    double FirstArmWallSeconds = -1.0;
    double LastArmWallSeconds = -1.0;
    double FirstFrameGameSeconds = -1.0;
    double LastFrameGameSeconds = -1.0;
    double PrevCaptureTickWall = -1.0;
    int32 SlowTicksUnderTarget = 0;
    double MaxTickWallMs = 0.0;
    bool bEarlyRatioWarned = false;
    FAnomalyPacingReport425 PacingReport;
};
#else
class FAnomalyCaptureSession425 {};
#endif
