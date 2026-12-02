#include "AnomalyCaptureSession425.h"
#include "AnomalyBenchGate.h"
#if ANOMALY_CAPTURE_FRAMES425
#include "AnomalyCaptureSubsystem.h"
#include "AnomalyCaptureLog.h"
#include "AnomalyPixel425.h"
#include "AnomalyWriteQueue425.h"
#include "AnomalyInjectorSubsystem.h"
#include "Engine/GameViewportClient.h"
#include "Misc/App.h"
#include "Camera/PlayerCameraManager.h"
#include "AnomalyPreviewCapture.h"
#include "Async/Async.h"
#include "DynamicRHI.h"
#include "CoreGlobals.h"
#include "EngineUtils.h"
#include "Camera/CameraActor.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "IImageWrapperModule.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#if WITH_EDITOR
#include "Editor.h"
#include "PlayInEditorDataTypes.h"
#include "Settings/LevelEditorPlaySettings.h"
#endif

bool FAnomalyCaptureSession425::Start(UWorld* World, const FString& Directory, int32 InCount, bool bInPng)
{
    FreePlay=AnomalyCaptureC2::FreePlay();
    UsePng=bInPng;
    if (Running || !World || !World->IsGameWorld() || (FreePlay ? InCount<0 : InCount<1 || InCount>8192) || FPaths::IsRelative(Directory) || IFileManager::Get().DirectoryExists(*Directory)) { return false; }
    if (!IFileManager::Get().MakeDirectory(*Directory, true)) { return false; }
    if (FreePlay && (!IFileManager::Get().MakeDirectory(*(Directory/TEXT("Actual_Frames")),true) || !IFileManager::Get().MakeDirectory(*(Directory/TEXT("target_mask")),true))) { return false; }
    FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
    Backend = AnomalyCompat::CreateCaptureBackend425();
    SessionWorld = World;
    FailureReason.Empty();
    if (AnomalyCaptureC2::Enabled())
    {
        Labels = MakeUnique<FAnomalyCaptureLabels425>();
        if (!Labels->Start(World, Directory, AnomalyCaptureC2::Boundary()))
        {
            Labels->Abort();
            const FString FailText = Labels->FailureReason().IsEmpty() ? TEXT("Label initialization failed") : Labels->FailureReason();
            UE_LOG(LogAnomalyCapture, Warning, TEXT("Capture425: FAILED written=0 requested=0 dropped=0 reason=%s"), *FailText);
            const FString FailureNote = FString::Printf(TEXT("status=FAILED written=0 requested=0 dropped=0 reason=%s\n"), *FailText);
            FFileHelper::SaveStringToFile(FailureNote, *(Directory / TEXT("capture_failed.txt")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
            Labels.Reset(); Backend->Stop(); Backend.Reset(); return false;
        }
        static_cast<FAnomalyCaptureBackend425*>(Backend.Get())->Labelled(Labels->Epoch());
    }
    Output = Directory; Count = InCount; Requested = Completed = Failures = 0; NextId = 1;
    Writes.Empty(); Rows.Empty(); Running = true; Started = FPlatformTime::Seconds();
    Draining = false; DrainStarted = 0; LastProgress=Started;
    PeakPendingWrites = WriterDrains = 0;
    RHI = GDynamicRHI ? GDynamicRHI->GetName() : TEXT("unknown");
    Diagnostic=MakeUnique<FAnomalyCaptureDiagnostic425>(); Diagnostic->Start(World,Output);
    UE_LOG(LogAnomalyCapture, Log, TEXT("Capture425: start RHI=%s frames=%d native=viewport labels=paired_when_enabled masks=live_targets_when_enabled"), *RHI, Count);
    return true;
}

void FAnomalyCaptureSession425::Tick(UWorld* World,ELevelTick TickType,FName Hook)
{
    if (!Running) { return; }
    Diagnostic->Tick(TickType,Hook);
    if (!Draining && FPlatformTime::Seconds() - Started < 3.0) { return; }
    FAnomalyCapturedFrame Frame;
    while (Backend->PollFrame(Frame))
    {
        if (Frame.RequestId < 1 || (Count>0 && Frame.RequestId > uint64(Count)) || Frame.Width <= 0 || Frame.Height <= 0 ||
            Frame.BytesPerPixel != 4 || !AnomalyPixel425::Accept(Frame.Format) || Frame.RawBytes.Num() != Frame.Width * Frame.Height * 4)
        {
            if (FailureReason.IsEmpty())
            {
                FailureReason = FString::Printf(TEXT("Invalid frame readback format=%d size=%dx%d bytes=%d"),
                    int32(Frame.Format), Frame.Width, Frame.Height, Frame.RawBytes.Num());
            }
            ++Failures; continue;
        }
        LastProgress=FPlatformTime::Seconds();
        const TCHAR* Ext = UsePng ? TEXT("png") : TEXT("jpg");
        const FString Name = FreePlay ? FString::Printf(TEXT("Actual_Frames/frame_%05llu.%s"),Frame.RequestId-1,Ext) : FString::Printf(TEXT("frame-%06llu.%s"), Frame.RequestId - 1, Ext);
        const FString Path = Output / Name;
        const FString MaskOutput = AnomalyCaptureC2::Masks() ? Output : FString();
        if (Labels) { FAnomalyMasks425::Observe(Frame); if (!Labels->Observe(Frame)) { if (FailureReason.IsEmpty()) { FailureReason = TEXT("Label observation failed"); } ++Failures; continue; } }
        if (Labels && !Labels->Pair(Frame.LabelKey425, Name)) { ++Failures; continue; }
        Diagnostic->Observe(Frame);
        if (Frame.RequestId==1 || Frame.RequestId==300)
        {
            const int32 Hooks=static_cast<FAnomalyCaptureBackend425*>(Backend.Get())->PostRenderCount();
            UE_LOG(LogAnomalyCapture,Log,TEXT("Capture425 SELF_CHECK stage=%s frames=%llu size=%dx%d format=%d RHI=%s PostRenderViewFamily=%d synth=%d %s %s"),
                Frame.RequestId==1?TEXT("start"):TEXT("300"),Frame.RequestId,
                Frame.Width,Frame.Height,int32(Frame.Format),*RHI,
                Hooks,UAnomalyInjectorSubsystem::IsSynthTickOrderEnabled(World)?1:0,*Diagnostic->Line(),*FAnomalyMasks425::Diagnostic(World));
        }
        Rows.Add(FString::Printf(TEXT("{\"index\":%llu,\"request\":%llu,\"file\":\"%s\",\"width\":%d,\"height\":%d,\"format\":%d,\"aa\":%d}"),
            Frame.RequestId - 1, Frame.RequestId, *Name, Frame.Width, Frame.Height, int32(Frame.Format), Frame.TemporalAaMethod));
        WriterDrains += AnomalyWriteQueue425::MakeRoom(Writes,[this](bool Good) { if (Good) { ++Completed; } else { ++Failures; } });
        Writes.Add(Async(EAsyncExecution::ThreadPool, [Frame = MoveTemp(Frame), Path, MaskOutput, Flat=FreePlay, Evidence=AnomalyCaptureC2::Evidence(), bPng=UsePng]()
        {
            if (!MaskOutput.IsEmpty() && !FAnomalyMasks425::Save(Frame,MaskOutput,Flat,Evidence)) { return false; }
            TArray<FColor> Pixels; Pixels.SetNumUninitialized(Frame.Width * Frame.Height);
            for (int32 I = 0; I < Pixels.Num(); ++I)
            {
                const uint8* P = Frame.RawBytes.GetData() + I * 4;
                const AnomalyPixel425::FPixel Pixel = AnomalyPixel425::Decode(Frame.Format, AnomalyPixel425::Word(P));
                if (!Pixel.Valid) { return false; }
                Pixels[I] = FColor(Pixel.R, Pixel.G, Pixel.B, 255);
            }
            TArray<uint8> Encoded;
            const AnomalyPreview::EImageFormat Fmt = bPng ? AnomalyPreview::EImageFormat::PNG : AnomalyPreview::EImageFormat::JPEG;
            const int32 Quality = bPng ? 0 : 95;
            return AnomalyPreview::EncodePixels(Fmt, Pixels, Frame.Width, Frame.Height, Encoded, Quality) && FFileHelper::SaveArrayToFile(Encoded, *Path);
        }));
        PeakPendingWrites = FMath::Max(PeakPendingWrites,Writes.Num());
    }
    FAnomalyMasks425::Tick(World);
    for (int32 I = Writes.Num() - 1; I >= 0; --I)
    {
        if (Writes[I].IsReady())
        {
            if (Writes[I].Get()) { ++Completed; } else { ++Failures; }
            Writes.RemoveAt(I);
        }
    }
    const bool bTimedOut = FPlatformTime::Seconds() - (FreePlay ? LastProgress : Started) >= (AnomalyCaptureC2::Street() ? 2000.0 : Labels ? 480.0 : 80.0);
    if (bTimedOut && FailureReason.IsEmpty())
    {
        FailureReason = TEXT("Capture progress timeout");
    }
    if ((Count>0 && Completed + Failures >= Count) || Failures || (Labels && Labels->Failed()) || bTimedOut)
    {
        Stop(); return;
    }
    if (Draining)
    {
        const int32 Pending=static_cast<FAnomalyCaptureBackend425*>(Backend.Get())->PendingFrames();
        if (!Pending && !Writes.Num()) { Stop(); }
        else if (FPlatformTime::Seconds()-DrainStarted>=10.0)
        {
            if (FailureReason.IsEmpty())
            {
                FailureReason = FString::Printf(TEXT("Stop drain timeout pending=%d writers=%d"), Pending, Writes.Num());
            }
            ++Failures;
            UE_LOG(LogAnomalyCapture,Error,TEXT("Capture425: stop drain timeout pending=%d writers=%d"),Pending,Writes.Num());
            Stop();
        }
        return;
    }
    if ((Count==0 || Requested < Count) && (!Labels || Labels->Ready()) && Backend->RequestFrame(World, NextId))
    {
        Diagnostic->Requested(NextId,GFrameCounter);
        if (Labels && !Labels->Snapshot(World, NextId))
        {
            if (FailureReason.IsEmpty()) { FailureReason = TEXT("Label snapshot failed"); }
            ++Failures;
        }
        ++NextId; ++Requested;
        if (Labels) { Labels->SetNext(Requested); }
    }
}

void FAnomalyCaptureSession425::RequestStop()
{
    if (!Running || Draining) { return; }
    Draining=true; DrainStarted=FPlatformTime::Seconds();
}

void FAnomalyCaptureSession425::Stop()
{
    if (!Running) { return; }
    Running = false;
    Backend->Stop();
    if (!Diagnostic->Stop()) { ++Failures; }
    Diagnostic.Reset();
    for (TFuture<bool>& Write : Writes) { if (Write.Get()) { ++Completed; } else { ++Failures; } }
    Writes.Empty();
    FAnomalyCaptureBackend425* Concrete = static_cast<FAnomalyCaptureBackend425*>(Backend.Get());
    const FAnomalyReadbackLayout Layout = Concrete->Layout();
    const int32 Dropped = Concrete->Dropped() + Failures;
    bool LabelsPassed = true;
    bool LabelsFailed = false;
    const bool HadLabels = bool(Labels);
    const bool UserStopped=FreePlay && Draining;
    const bool NormalEnd=(Count>0 && Completed==Count) || (UserStopped && Completed==Requested);
    FString FailText;
    if (Labels)
    {
        Labels->Stop(Completed, Dropped, NormalEnd, UserStopped);
        LabelsFailed = Labels->Failed();
        FailText = Labels->FailureReason();
        LabelsPassed = !Labels->Failed() && Dropped == 0 && NormalEnd;
        Labels.Reset();
    }
    if (FailText.IsEmpty()) { FailText = FailureReason; }
    const bool bFailed = (Dropped > 0) || LabelsFailed || (FreePlay && !NormalEnd);
    if (bFailed)
    {
        if (FailText.IsEmpty()) { FailText = TEXT("incomplete_or_dropped_frames"); }
        UE_LOG(LogAnomalyCapture, Warning, TEXT("Capture425: FAILED written=%d requested=%d dropped=%d reason=%s"),
            Completed, Requested, Dropped, *FailText);
        const FString FailureNote = FString::Printf(TEXT("status=FAILED written=%d requested=%d dropped=%d reason=%s\n"),
            Completed, Requested, Dropped, *FailText);
        FFileHelper::SaveStringToFile(FailureNote, *(Output / TEXT("capture_failed.txt")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    }
    FString Json = FString::Printf(TEXT("{\"rhi\":\"%s\",\"backbuffer_format\":%d,\"requested\":%d,\"written\":%d,\"dropped\":%d,\"pitch\":%d,\"mapped_height\":%d,\"elapsed_seconds\":%.6f,\"labels\":\"unqualified\",\"masks\":\"unavailable\",\"frames\":["),
        *RHI, Layout.Format, Requested, Completed, Dropped, Layout.RowPitchInPixels, Layout.BufferHeight, FPlatformTime::Seconds() - Started);
    Json += FString::Join(Rows, TEXT(",")) + FString::Printf(TEXT("],\"peak_pending_writes\":%d,\"writer_drains\":%d,\"writer_limit\":%d}"),PeakPendingWrites,WriterDrains,AnomalyWriteQueue425::MaxPending);
    Json.RemoveAt(Json.Len()-1);
    Json+=FString::Printf(TEXT(",\"planned\":%d,\"complete\":%s,\"result\":\"%s\"}"),Count,
        Count>0 && Completed==Count && !Dropped && !LabelsFailed ? TEXT("true") : TEXT("false"),Dropped || LabelsFailed || (FreePlay && !NormalEnd) ? TEXT("FAIL") : NormalEnd ? TEXT("PASS") : TEXT("PARTIAL"));
    if (FreePlay) { Json.RemoveAt(Json.Len()-1); Json+=FString::Printf(TEXT(",\"stopped_by_user\":%s}"),UserStopped ? TEXT("true") : TEXT("false")); }
    if (AnomalyCaptureC2::Masks()) { Json.ReplaceInline(TEXT("\"masks\":\"unavailable\""),TEXT("\"masks\":\"stencil-depth-rdg425\"")); }

    bool Saved = !AnomalyCaptureC2::Evidence() || FFileHelper::SaveStringToFile(Json, *(Output / TEXT("capture.json")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    if (FreePlay && Saved && LabelsPassed)
    {
        Saved=IFileManager::Get().Move(*(Output/TEXT("run_summary.json")),*(Output/TEXT("run_summary.pending.json")),false,true,false,true);
    }
    UE_LOG(LogAnomalyCapture, Log, TEXT("Capture425: finish RHI=%s written=%d requested=%d dropped=%d receipt=%d"), *RHI, Completed, Requested, Dropped, Saved ? 1 : 0);
    UE_LOG(LogAnomalyCapture, Log, TEXT("Capture425: writer peak=%d limit=%d drains=%d"),PeakPendingWrites,AnomalyWriteQueue425::MaxPending,WriterDrains);
    Backend.Reset();
    if (HadLabels) { AnomalyCaptureC2::Finished(SessionWorld.Get(), LabelsPassed && Saved); }
    else if (FParse::Param(FCommandLine::Get(), TEXT("IAICaptureExit"))) { FPlatformMisc::RequestExit(false); }
}

static FAutoConsoleCommandWithWorldAndArgs CaptureFrames425(TEXT("IAI.Capture.C1"), TEXT("C1 native PNG frames: absolute output directory and count; labels/masks unavailable"),
    FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
    {
        if (!World || Args.Num() != 2) { return; }
        APlayerController* PC = World->GetFirstPlayerController();
        if (!PC) { return; }
        const IConsoleVariable* BenchCamera=IConsoleManager::Get().FindConsoleVariable(TEXT("IAI.Capture.BenchCamera"));
        if (AnomalyBenchGate::IsCapture425Enabled() && BenchCamera && BenchCamera->GetInt())
        {
            for (TActorIterator<ACameraActor> It(World);It;++It) { PC->SetViewTarget(*It); break; }
        }
        PC->bShowMouseCursor = false;
        UE_LOG(LogAnomalyCapture, Log, TEXT("Capture425: view target=%s location=%s rotation=%s"), *GetNameSafe(PC->GetViewTarget()),
            PC->PlayerCameraManager ? *PC->PlayerCameraManager->GetCameraLocation().ToString() : TEXT("unknown"),
            PC->PlayerCameraManager ? *PC->PlayerCameraManager->GetCameraRotation().ToString() : TEXT("unknown"));
        if (UAnomalyCaptureSubsystem* Capture = World->GetSubsystem<UAnomalyCaptureSubsystem>())
        {
            Capture->StartRun(Args[0], true, 0, FCString::Atoi(*Args[1]));
        }
    }));

#if WITH_EDITOR
static FAutoConsoleCommand CapturePIEStart425(TEXT("IAI.Capture.PIEStart"), TEXT("Begin the C1 in-process PIE viewport"),
    FConsoleCommandDelegate::CreateLambda([]()
    {
        if (!GEditor || GEditor->PlayWorld) { return; }
        FRequestPlaySessionParams Params;
        GEditor->RequestPlaySession(Params);
    }));
static FAutoConsoleCommand CapturePIEEnd425(TEXT("IAI.Capture.PIEEnd"), TEXT("End the C1 PIE viewport"),
    FConsoleCommandDelegate::CreateLambda([]()
    {
        if (GEditor) { GEditor->RequestEndPlayMap(); }
    }));
#endif
#endif
