#include "AnomalyLabelWriter.h"
#include "AnomalyLodPreLockRule.h"
#include "Containers/Set.h"
#include "HAL/CriticalSection.h"
#include "PixelFormat.h"
#if __has_include("Templates/SharedPointerFwd.h")
#include "Templates/SharedPointerFwd.h"
#endif
#include "Templates/SharedPointerInternals.h"

#include "AnomalyCaptureLog.h"

#if ANOMALY_CAPTURE

#include "AnomalyPreviewCapture.h"
#include "AnomalyViewport.h"
#include "AnomalyAutoInjectorSubsystem.h"
#include "AnomalyCensus.h"
#include "AnomalyLabelSync.h"
#include "AnomalyInstallState.h"
#include "AnomalyLabelsOrder.h"
#include "AnomalyCaptureSubsystem.h"

#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "CoreGlobals.h"
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Math/Float16Color.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonWriter.h"
#include "Serialization/JsonSerializer.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Policies/PrettyJsonPrintPolicy.h"

namespace
{
	TSharedPtr<FJsonValue> LabelNum(double V) { return MakeShared<FJsonValueNumber>(V); }

	TArray<TSharedPtr<FJsonValue>> LabelVec3(double X, double Y, double Z)
	{
		return { LabelNum(X), LabelNum(Y), LabelNum(Z) };
	}

	AnomalyLabelSync::EEntryEmit EmitAt(const TArray<uint8>* Modes, int32 Index)
	{
		return (Modes && Modes->IsValidIndex(Index))
			? (AnomalyLabelSync::EEntryEmit)(*Modes)[Index] : AnomalyLabelSync::EEntryEmit::Normal;
	}

	bool TransitionAt(const TArray<uint8>* Modes, const TArray<uint16>* Transition, int32 Index)
	{
		const AnomalyLabelSync::EEntryEmit Mode = EmitAt(Modes, Index);
		if (Mode == AnomalyLabelSync::EEntryEmit::TransitionOnly)
		{
			return true;
		}
		return Mode == AnomalyLabelSync::EEntryEmit::Normal
			&& Transition && Transition->IsValidIndex(Index) && (*Transition)[Index] != 0;
	}

	uint16 ReasonsAt(const TArray<uint8>* Modes, const TArray<uint16>* Transition, int32 Index)
	{
		const uint16 Raw = (Transition && Transition->IsValidIndex(Index)) ? (*Transition)[Index] : 0;
		if (EmitAt(Modes, Index) == AnomalyLabelSync::EEntryEmit::TransitionOnly)
		{
			return Raw != 0 ? AnomalyLabelSync::ReasonsOrLegacy(Raw) : AnomalyLabelSync::ReasonTemporal;
		}
		return AnomalyLabelSync::ReasonsOrLegacy(Raw);
	}

	TArray<TSharedPtr<FJsonValue>> ReasonValues(uint16 Bits)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		for (int32 b = 0; b < AnomalyLabelSync::NumReasons; ++b)
		{
			if (Bits & (1 << b))
			{
				Out.Add(MakeShared<FJsonValueString>(FString(UTF8_TO_TCHAR(AnomalyLabelSync::DescribeReasonBit(b)))));
			}
		}
		return Out;
	}

	AnomalyLabel::FLabelEntryCounts CountEntries(int32 NumFires, const TArray<uint8>* Modes, const TArray<uint16>* Transition,
		const TArray<FAutoLiveFireInfo>* TransitionFires)
	{
		AnomalyLabel::FLabelEntryCounts C;
		for (int32 i = 0; i < NumFires; ++i)
		{
			const AnomalyLabelSync::EEntryEmit Mode = EmitAt(Modes, i);
			if (Mode == AnomalyLabelSync::EEntryEmit::Normal)
			{
				C.bPresent = true;
			}
			else if (Mode == AnomalyLabelSync::EEntryEmit::Suppress)
			{
				++C.Suppressed;
			}
			if (TransitionAt(Modes, Transition, i))
			{
				++C.TransitionEntries;
			}
		}
		if (TransitionFires)
		{
			C.TransitionEntries += TransitionFires->Num();
		}
		return C;
	}

	FString BuildFrameLabelRecord(const TArray<FAutoLiveFireInfo>& Fires,
		const FAnomalyViewInfo& View, int32 W, int32 H, uint64 FrameIndex, int32 SessionIndex, double TimeSeconds,
		double WallSeconds, const FString& ImageName, int32& OutNumLabels,
		bool bTargetMask = false, const FString& MaskFileRel = FString(), const TArray<int32>* MaskValues = nullptr,
		AnomalyLabel::EAnomalyMaskState MaskState = AnomalyLabel::EAnomalyMaskState::Unmeasured,
		int32 ShadersPending = 0, int32 AnomalyMaterialsIncomplete = 0, bool bExposureDip = false,
		const TArray<int32>* TargetPixels = nullptr, const TArray<uint8>* Observable = nullptr,
		const TArray<FIntRect>* DrawnBounds = nullptr, const TArray<int32>* TargetDrawnPixels = nullptr,
		bool bExposureDipScopeExcluded = false, const TArray<FAnomalyTelemetry>* Telemetry = nullptr,
		const TArray<uint8>* EntryEmit = nullptr, const TArray<uint16>* EntryTransition = nullptr,
		const TArray<FAutoLiveFireInfo>* TransitionFires = nullptr,
		const AnomalyLabel::FCameraClipFrameDiag* CameraClip = nullptr,
		const TArray<uint8>* FireActive = nullptr, const TArray<uint16>* TransitionFireReasons = nullptr,
		const TArray<uint8>* FirePolicy = nullptr, const TArray<uint8>* FireOnScreen = nullptr,
		const TArray<uint8>* FireInstalled = nullptr,
		const TArray<AnomalyLabel::FFrozenFireGeometry>* FireGeometry = nullptr,
		const TArray<AnomalyLabel::FFrozenFireGeometry>* TransitionGeometry = nullptr,
		bool bCaptureUnpaired = false, uint8 FrameRole = 0, int32 TickIndex = -1, double WallRun = -1.0)
	{
		OutNumLabels = 0;
		int32 NumLabelledWithBox = 0;
		static const AnomalyLabel::FFrozenFireGeometry GUnsampled{};

		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		if (!FireActive)
		{
			Root->SetStringField(TEXT("label_rule"), TEXT("legacy_shot"));
		}
		Root->SetNumberField(TEXT("frame_index"), (double)FrameIndex);
		Root->SetNumberField(TEXT("session_index"), (double)SessionIndex);
		Root->SetNumberField(TEXT("t"), TimeSeconds);
		Root->SetNumberField(TEXT("t_wall"), WallSeconds);
		if (TickIndex >= 0)
		{
			Root->SetNumberField(TEXT("tick_index"), TickIndex);
			Root->SetNumberField(TEXT("t_wall_run"), WallRun >= 0.0 ? WallRun : 0.0);
		}
		Root->SetStringField(TEXT("image"), ImageName);
		Root->SetNumberField(TEXT("width"), W);
		Root->SetNumberField(TEXT("height"), H);
		const AnomalyLabel::FLabelEntryCounts Counts = CountEntries(Fires.Num(), EntryEmit, EntryTransition, TransitionFires);
		Root->SetBoolField(TEXT("anomaly_present"), Counts.bPresent);
		const bool bSettleFrame = AnomalyLabelSync::IsSettleRole((AnomalyLabelSync::EFrameRole)FrameRole);
		if (Counts.TransitionEntries > 0 || bSettleFrame)
		{
			Root->SetBoolField(TEXT("transition_present"), true);
		}
		if (bCaptureUnpaired)
		{
			Root->SetBoolField(TEXT("capture_unpaired"), true);
		}
		const uint16 RowReasons = (uint16)((bCaptureUnpaired ? AnomalyLabelSync::ReasonCaptureUnpaired : 0)
			| (bSettleFrame ? AnomalyLabelSync::ReasonSettle : 0));
		if (RowReasons != 0)
		{
			Root->SetArrayField(TEXT("transition_reason"), ReasonValues(RowReasons));
		}

		TArray<TSharedPtr<FJsonValue>> Anoms;
		auto EmitEntry = [&](const FAutoLiveFireInfo& F, int32 FireIndex, bool bTransition, bool bSetsPresent, uint16 Reasons,
			const AnomalyLabel::FFrozenFireGeometry& Geometry)
		{
			TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetStringField(TEXT("id"), F.Id.ToString());
			O->SetStringField(TEXT("event_id"), AnomalyLabel::EventId(F));
			O->SetStringField(TEXT("target_name"), F.Target);
			if (bTargetMask)
			{
				const int32 MaskValue =
					(MaskValues && MaskValues->IsValidIndex(FireIndex)) ? (*MaskValues)[FireIndex] : 0;
				O->SetNumberField(TEXT("mask_value"), MaskValue);
			}

			const int32 Px = (TargetPixels && TargetPixels->IsValidIndex(FireIndex))
				? (*TargetPixels)[FireIndex] : AnomalyLabel::GTargetPixelsUnmeasured;
			O->SetNumberField(TEXT("target_pixels"), Px);

			const int32 DrawnPx = (TargetDrawnPixels && TargetDrawnPixels->IsValidIndex(FireIndex))
				? (*TargetDrawnPixels)[FireIndex] : AnomalyLabel::GTargetPixelsUnmeasured;
			O->SetNumberField(TEXT("target_drawn_pixels"), DrawnPx);

			const uint8 Obs = (Observable && Observable->IsValidIndex(FireIndex))
				? (*Observable)[FireIndex] : (uint8)AnomalyLabel::EObservable::Unmeasured;
			if (Obs == (uint8)AnomalyLabel::EObservable::Unmeasured)
			{
				O->SetField(TEXT("observable"), MakeShared<FJsonValueNull>());
			}
			else
			{
				O->SetBoolField(TEXT("observable"), Obs == (uint8)AnomalyLabel::EObservable::True);
			}

			O->SetNumberField(TEXT("seconds_remaining"), F.SecondsRemaining);
			O->SetNumberField(TEXT("start_frame"), (double)F.StartFrame);

			FVector2D Min(FVector2D::ZeroVector);
			FVector2D Max(FVector2D::ZeroVector);
			const bool bValid = AnomalyLabel::ProjectFrozenFireBox(Geometry, View, Min, Max);
			O->SetBoolField(TEXT("bbox_valid"), bValid);

			O->SetArrayField(TEXT("bbox_norm"), { LabelNum(Min.X), LabelNum(Min.Y), LabelNum(Max.X), LabelNum(Max.Y) });

			const double X0 = FMath::Clamp((double)Min.X * W, 0.0, (double)W);
			const double Y0 = FMath::Clamp((double)Min.Y * H, 0.0, (double)H);
			const double X1 = FMath::Clamp((double)Max.X * W, 0.0, (double)W);
			const double Y1 = FMath::Clamp((double)Max.Y * H, 0.0, (double)H);
			O->SetArrayField(TEXT("bbox_px"), { LabelNum(X0), LabelNum(Y0), LabelNum(X1 - X0), LabelNum(Y1 - Y0) });

			const FIntRect Drawn = (DrawnBounds && DrawnBounds->IsValidIndex(FireIndex))
				? (*DrawnBounds)[FireIndex] : FIntRect();
			if (Drawn.Width() > 0 && Drawn.Height() > 0)
			{
				O->SetArrayField(TEXT("bbox_drawn_px"),
					{ LabelNum(Drawn.Min.X), LabelNum(Drawn.Min.Y),
					  LabelNum(Drawn.Width()), LabelNum(Drawn.Height()) });
			}
			else
			{
				O->SetField(TEXT("bbox_drawn_px"), MakeShared<FJsonValueNull>());
			}

			if (Telemetry && Telemetry->IsValidIndex(FireIndex))
			{
				const FAnomalyTelemetry& T = (*Telemetry)[FireIndex];
				for (const TPair<FString, int32>& KV : T.Ints)
				{
					O->SetNumberField(KV.Key, (double)KV.Value);
				}
				for (const TPair<FString, double>& KV : T.Floats)
				{
					O->SetNumberField(KV.Key, KV.Value);
				}
				for (const TPair<FString, bool>& KV : T.Bools)
				{
					O->SetBoolField(KV.Key, KV.Value);
				}
				for (const TPair<FString, FString>& KV : T.Strings)
				{
					O->SetStringField(KV.Key, KV.Value);
				}
				for (const TPair<FString, TArray<FAnomalyTelemetryFields>>& KV : T.Arrays)
				{
					TArray<TSharedPtr<FJsonValue>> Entries;
					Entries.Reserve(KV.Value.Num());
					for (const FAnomalyTelemetryFields& Rec : KV.Value)
					{
						TSharedRef<FJsonObject> E = MakeShared<FJsonObject>();
						for (const TPair<FString, int32>& RV : Rec.Ints)
						{
							E->SetNumberField(RV.Key, (double)RV.Value);
						}
						for (const TPair<FString, double>& RV : Rec.Floats)
						{
							E->SetNumberField(RV.Key, RV.Value);
						}
						for (const TPair<FString, bool>& RV : Rec.Bools)
						{
							E->SetBoolField(RV.Key, RV.Value);
						}
						for (const TPair<FString, FString>& RV : Rec.Strings)
						{
							E->SetStringField(RV.Key, RV.Value);
						}
						Entries.Add(MakeShared<FJsonValueObject>(E));
					}
					O->SetArrayField(KV.Key, Entries);
				}
			}

			if (bTransition)
			{
				O->SetNumberField(TEXT("transition"), 1);
				const TArray<TSharedPtr<FJsonValue>> ReasonList = ReasonValues(Reasons != 0 ? Reasons : AnomalyLabelSync::ReasonTemporal);
				O->SetArrayField(TEXT("transition_reason"), ReasonList);
			}
			bool bLabelled = bSetsPresent;
			if (FireActive)
			{
				bLabelled = bSetsPresent && FireIndex != INDEX_NONE && !bCaptureUnpaired
					&& AnomalyLabel::IsFireInAnnotation(FirePolicy, FireActive, FireOnScreen, FireInstalled, FireIndex);
				O->SetBoolField(TEXT("labelled"), bLabelled);
			}
			if (bValid && bSetsPresent)
			{
				++OutNumLabels;
			}
			if (bValid && bLabelled)
			{
				++NumLabelledWithBox;
			}
			Anoms.Add(MakeShared<FJsonValueObject>(O));
		};
		for (int32 FireIndex = 0; FireIndex < Fires.Num(); ++FireIndex)
		{
			const AnomalyLabelSync::EEntryEmit Mode = EmitAt(EntryEmit, FireIndex);
			if (Mode == AnomalyLabelSync::EEntryEmit::Suppress)
			{
				continue;
			}
			EmitEntry(Fires[FireIndex], FireIndex, TransitionAt(EntryEmit, EntryTransition, FireIndex),
				Mode == AnomalyLabelSync::EEntryEmit::Normal, ReasonsAt(EntryEmit, EntryTransition, FireIndex),
				(FireGeometry && FireGeometry->IsValidIndex(FireIndex)) ? (*FireGeometry)[FireIndex] : GUnsampled);
		}
		if (TransitionFires)
		{
			for (int32 t = 0; t < TransitionFires->Num(); ++t)
			{
				const uint16 Reasons = (TransitionFireReasons && TransitionFireReasons->IsValidIndex(t))
					? (*TransitionFireReasons)[t] : AnomalyLabelSync::ReasonTemporal;
				EmitEntry((*TransitionFires)[t], INDEX_NONE, true, false, Reasons,
					(TransitionGeometry && TransitionGeometry->IsValidIndex(t)) ? (*TransitionGeometry)[t] : GUnsampled);
			}
		}
		Root->SetArrayField(TEXT("anomalies"), Anoms);

		Root->SetBoolField(TEXT("visible_positive"), Counts.bPresent && (NumLabelledWithBox > 0));

		if (bTargetMask)
		{
			const bool bPresent = (MaskState == AnomalyLabel::EAnomalyMaskState::Present) && !MaskFileRel.IsEmpty();
			if (bPresent)
			{
				Root->SetStringField(TEXT("mask_file"), MaskFileRel);
			}
			else
			{
				Root->SetField(TEXT("mask_file"), MakeShared<FJsonValueNull>());
			}
			Root->SetStringField(TEXT("mask_state"), AnomalyLabel::DescribeMaskState(MaskState));
		}

		if (bExposureDip)
		{
			Root->SetBoolField(TEXT("exposure_dip"), true);
			Root->SetStringField(TEXT("exposure_dip_scope"),
				bExposureDipScopeExcluded ? TEXT("frame_minus_targets") : TEXT("frame"));
		}

		if (AnomalyMaterialsIncomplete > 0)
		{
			Root->SetStringField(TEXT("render_state"), TEXT("shaders_pending"));
			Root->SetNumberField(TEXT("anomaly_materials_incomplete"), AnomalyMaterialsIncomplete);
			Root->SetNumberField(TEXT("shader_jobs_pending"), ShadersPending);
		}

		if (CameraClip && CameraClip->bPresent)
		{
			Root->SetBoolField(TEXT("camera_clipping.slab"), CameraClip->bSlab);
			Root->SetBoolField(TEXT("camera_clipping.sphere_proxy"), CameraClip->bSphereProxy);
			Root->SetNumberField(TEXT("camera_clipping.slab_primitives"), CameraClip->SlabPrimitives);
			Root->SetNumberField(TEXT("camera_clipping.eye_inside_box"), CameraClip->EyeInsideBox);
			Root->SetBoolField(TEXT("camera_clipping.bounds_candidate"), CameraClip->bSatPositive);
			Root->SetNumberField(TEXT("camera_clipping.clipped_ray_fraction"), CameraClip->ClippedRayFraction);
			Root->SetNumberField(TEXT("camera_clipping.confirm_traces"), CameraClip->ConfirmTraces);
			Root->SetNumberField(TEXT("camera_clipping.confirm_hits"), CameraClip->ConfirmHits);
			Root->SetNumberField(TEXT("camera_clipping.confirm_misses"), CameraClip->ConfirmMisses);
			Root->SetNumberField(TEXT("camera_clipping.confirm_unresolved"), CameraClip->ConfirmUnresolved);
			if (CameraClip->bUnconfirmed)
			{
				Root->SetBoolField(TEXT("camera_clipping.unconfirmed"), true);
			}
			if (CameraClip->bNearOverridden)
			{
				Root->SetBoolField(TEXT("camera_clipping.near_overridden"), true);
			}
		}

		TSharedRef<FJsonObject> V = MakeShared<FJsonObject>();
		V->SetArrayField(TEXT("origin"), LabelVec3(View.Origin.X, View.Origin.Y, View.Origin.Z));
		V->SetArrayField(TEXT("rot"), LabelVec3(View.Rotation.Pitch, View.Rotation.Yaw, View.Rotation.Roll));
		V->SetNumberField(TEXT("fovDeg"), View.HorizontalFOVDeg);
		V->SetNumberField(TEXT("aspect"), View.AspectRatio);
		V->SetBoolField(TEXT("valid"), View.bValid);
		Root->SetObjectField(TEXT("view"), V);

		FString Out;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Out);
		FJsonSerializer::Serialize(Root, Writer);
		return Out;
	}

	FString BuildLegacyShotRecord(const TArray<FAutoLiveFireInfo>& Fires, const FAnomalyViewInfo& View, int32 W, int32 H,
		uint64 FrameIndex, int32 SessionIndex, double TimeSeconds, double WallSeconds, const FString& ImageName,
		int32& OutNumLabels)
	{
		TArray<AnomalyLabel::FFrozenFireGeometry> Geometry;
		Geometry.Reserve(Fires.Num());
		for (const FAutoLiveFireInfo& F : Fires)
		{
			Geometry.Add(AnomalyLabel::FreezeFireGeometry(F));
		}
		return BuildFrameLabelRecord(Fires, View, W, H, FrameIndex, SessionIndex, TimeSeconds, WallSeconds, ImageName,
			OutNumLabels, false, FString(), nullptr, AnomalyLabel::EAnomalyMaskState::Unmeasured, 0, 0, false,
			nullptr, nullptr, nullptr, nullptr, false, nullptr, nullptr, nullptr, nullptr, nullptr,
			nullptr, nullptr, nullptr, nullptr, nullptr, &Geometry, nullptr, false);
	}

	bool AppendRecordAndImage(const FString& OutputDir, const TArray<uint8>& ImageBytes,
		const FString& Record, const FString& ImageRelName, FString& OutImagePath, FString& OutSidecarPath, bool bLog,
		bool bWriteLabels, bool* bOutLabelFailed = nullptr)
	{
		const FString ImagePath = FPaths::Combine(OutputDir, ImageRelName);
		const FString SidecarPath = FPaths::Combine(OutputDir, TEXT("labels.jsonl"));

		IFileManager::Get().MakeDirectory(*FPaths::GetPath(ImagePath), true);
		if (!FFileHelper::SaveArrayToFile(ImageBytes, *ImagePath))
		{
			if (bLog)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Capture: failed to write image '%s'."), *ImagePath);
			}
			return false;
		}

		if (bWriteLabels)
		{
			const bool bAppended = FFileHelper::SaveStringToFile(Record + TEXT("\n"), *SidecarPath,
				FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
			if (!bAppended && bOutLabelFailed) { *bOutLabelFailed = true; }
		}

		OutImagePath = ImagePath;
		OutSidecarPath = SidecarPath;
		return true;
	}

}

namespace AnomalyLabel
{
	static FColor DecodeTightPixel(EPixelFormat Format, const uint8* P)
	{
		switch (Format)
		{
		case PF_B8G8R8A8:
			return FColor(P[2], P[1], P[0], 255);
		case PF_R8G8B8A8:
			return FColor(P[0], P[1], P[2], 255);
		case PF_A2B10G10R10:
		{
			const uint32 V = *reinterpret_cast<const uint32*>(P);
			const uint8 R = (uint8)(((V >> 0) & 0x3FF) >> 2);
			const uint8 G = (uint8)(((V >> 10) & 0x3FF) >> 2);
			const uint8 B = (uint8)(((V >> 20) & 0x3FF) >> 2);
			return FColor(R, G, B, 255);
		}
		case PF_FloatRGBA:
		{
			const FFloat16* H16 = reinterpret_cast<const FFloat16*>(P);
			auto ToByte = [](const FFloat16& In) -> uint8
			{
				return (uint8)FMath::Clamp(FMath::RoundToInt(In.GetFloat() * 255.0f), 0, 255);
			};
			return FColor(ToByte(H16[0]), ToByte(H16[1]), ToByte(H16[2]), 255);
		}
		default:
			return FColor(0, 0, 0, 255);
		}
	}

	void ConvertTightToBGRA(EPixelFormat Format, int32 BytesPerPixel, const TArray<uint8>& RawBytes,
		int32 W, int32 H, TArray<FColor>& OutPixels)
	{
		OutPixels.SetNumUninitialized(W * H);
		const uint8* Base = RawBytes.GetData();

		for (int32 i = 0; i < W * H; ++i)
		{
			OutPixels[i] = DecodeTightPixel(Format, Base + (int64)i * BytesPerPixel);
		}
	}

	void ComputeSubsampledMeanLumaSplit(EPixelFormat Format, int32 BytesPerPixel, const TArray<uint8>& RawBytes,
		int32 W, int32 H, int32 Stride, const TArray<uint8>* ExclusionMask,
		double& OutLumaAll, double& OutLumaExcl)
	{
		OutLumaAll = -1.0;
		OutLumaExcl = -1.0;

		if (W <= 0 || H <= 0 || BytesPerPixel <= 0 || Stride <= 0)
		{
			return;
		}
		if ((int64)RawBytes.Num() < (int64)W * (int64)H * (int64)BytesPerPixel)
		{
			return;
		}

		const bool bHaveMask = ExclusionMask && (int64)ExclusionMask->Num() >= (int64)W * (int64)H;
		const uint8* Excl = bHaveMask ? ExclusionMask->GetData() : nullptr;

		const uint8* Base = RawBytes.GetData();
		double Sum = 0.0;
		double SumExcl = 0.0;
		int64 N = 0;
		int64 NExcl = 0;
		for (int32 y = 0; y < H; y += Stride)
		{
			const uint8* Row = Base + (int64)y * (int64)W * (int64)BytesPerPixel;
			const uint8* ExclRow = Excl ? (Excl + (int64)y * (int64)W) : nullptr;
			for (int32 x = 0; x < W; x += Stride)
			{
				const FColor C = DecodeTightPixel(Format, Row + (int64)x * BytesPerPixel);
				const double L = 0.299 * (double)C.R + 0.587 * (double)C.G + 0.114 * (double)C.B;
				Sum += L;
				++N;
				if (!ExclRow || ExclRow[x] == 0)
				{
					SumExcl += L;
					++NExcl;
				}
			}
		}
		OutLumaAll = (N > 0) ? (Sum / (double)N) : -1.0;
		OutLumaExcl = (NExcl > 0) ? (SumExcl / (double)NExcl) : OutLumaAll;
	}

	double ComputeSubsampledMeanLuma(EPixelFormat Format, int32 BytesPerPixel, const TArray<uint8>& RawBytes,
		int32 W, int32 H, int32 Stride)
	{
		double All = -1.0;
		double Excl = -1.0;
		ComputeSubsampledMeanLumaSplit(Format, BytesPerPixel, RawBytes, W, H, Stride, nullptr, All, Excl);
		return All;
	}
	void DeriveOutputSize(int32 SrcW, int32 SrcH, int32 TargetH, int32& OutW, int32& OutH, bool& bOutNeedsResample)
	{
		OutW = SrcW;
		OutH = SrcH;
		bOutNeedsResample = false;

		if (SrcW <= 0 || SrcH <= 0 || TargetH <= 0 || TargetH >= SrcH)
		{
			return;
		}

		const int32 SnappedH = FMath::Max(2, 2 * ((TargetH + 1) / 2));
		if (SnappedH >= SrcH)
		{
			return;
		}

		int32 DerivedW = FMath::RoundToInt((double)SnappedH * (double)SrcW / (double)SrcH);
		DerivedW = FMath::Max(2, 2 * ((DerivedW + 1) / 2));
		if (DerivedW > SrcW)
		{
			DerivedW = FMath::Max(2, (SrcW / 2) * 2);
		}

		if (DerivedW == SrcW && SnappedH == SrcH)
		{
			return;
		}

		OutW = DerivedW;
		OutH = SnappedH;
		bOutNeedsResample = true;
	}

	bool ResampleAndEncodeBGRA(AnomalyPreview::EImageFormat Format, const TArray<FColor>& Pixels,
		int32 SrcW, int32 SrcH, int32 OutW, int32 OutH, TArray<uint8>& OutBytes, bool& bOutResampled)
	{
		bOutResampled = false;

		if (SrcW <= 0 || SrcH <= 0 || Pixels.Num() < SrcW * SrcH)
		{
			return false;
		}

		if (OutW <= 0 || OutH <= 0 || (OutW == SrcW && OutH == SrcH))
		{
			return AnomalyPreview::EncodePixels(Format, Pixels, SrcW, SrcH, OutBytes);
		}

		TArray<FColor> Scaled;
		Scaled.SetNumUninitialized(OutW * OutH);

		const double ScaleX = (double)SrcW / (double)OutW;
		const double ScaleY = (double)SrcH / (double)OutH;
		const FColor* Base = Pixels.GetData();

		for (int32 Dy = 0; Dy < OutH; ++Dy)
		{
			const double SrcY0 = (double)Dy * ScaleY;
			const double SrcY1 = (double)(Dy + 1) * ScaleY;
			const int32 Y0 = FMath::Clamp((int32)FMath::FloorToDouble(SrcY0), 0, SrcH - 1);
			const int32 Y1 = FMath::Clamp((int32)FMath::CeilToDouble(SrcY1) - 1, 0, SrcH - 1);

			for (int32 Dx = 0; Dx < OutW; ++Dx)
			{
				const double SrcX0 = (double)Dx * ScaleX;
				const double SrcX1 = (double)(Dx + 1) * ScaleX;
				const int32 X0 = FMath::Clamp((int32)FMath::FloorToDouble(SrcX0), 0, SrcW - 1);
				const int32 X1 = FMath::Clamp((int32)FMath::CeilToDouble(SrcX1) - 1, 0, SrcW - 1);

				double AccR = 0.0, AccG = 0.0, AccB = 0.0, AccWeight = 0.0;
				for (int32 Sy = Y0; Sy <= Y1; ++Sy)
				{
					const double WeightY = FMath::Min(SrcY1, (double)(Sy + 1)) - FMath::Max(SrcY0, (double)Sy);
					if (WeightY <= 0.0)
					{
						continue;
					}
					const FColor* Row = Base + (int64)Sy * SrcW;
					for (int32 Sx = X0; Sx <= X1; ++Sx)
					{
						const double WeightX = FMath::Min(SrcX1, (double)(Sx + 1)) - FMath::Max(SrcX0, (double)Sx);
						if (WeightX <= 0.0)
						{
							continue;
						}
						const double Weight = WeightX * WeightY;
						const FColor& C = Row[Sx];
						AccR += (double)C.R * Weight;
						AccG += (double)C.G * Weight;
						AccB += (double)C.B * Weight;
						AccWeight += Weight;
					}
				}

				FColor& Out = Scaled[(int64)Dy * OutW + Dx];
				if (AccWeight > 0.0)
				{
					Out = FColor(
						(uint8)FMath::Clamp(FMath::RoundToInt(AccR / AccWeight), 0, 255),
						(uint8)FMath::Clamp(FMath::RoundToInt(AccG / AccWeight), 0, 255),
						(uint8)FMath::Clamp(FMath::RoundToInt(AccB / AccWeight), 0, 255),
						255);
				}
				else
				{
					Out = FColor(0, 0, 0, 255);
				}
			}
		}

		bOutResampled = true;
		return AnomalyPreview::EncodePixels(Format, Scaled, OutW, OutH, OutBytes);
	}

	bool CaptureLabeledShot(UWorld* World, const FString& OutputDir, AnomalyPreview::EImageFormat Format,
		const FAnomalyViewInfo& ProjectionView, const FString& ImageRelName, int32 SessionIndex,
		double WallSeconds, int32 TargetOutputHeight, FString& OutImagePath, FString& OutSidecarPath,
		int32& OutNumLabels, int32& OutNativeW, int32& OutNativeH, int32& OutWrittenW, int32& OutWrittenH,
		bool& bOutResampled, bool bLog, bool bWriteLabels, const FCaptureSnapshot* SyncFrame, bool* bOutLabelFailed)
	{
		if (bOutLabelFailed) { *bOutLabelFailed = false; }
		OutNumLabels = 0;
		OutNativeW = 0;
		OutNativeH = 0;
		OutWrittenW = 0;
		OutWrittenH = 0;
		bOutResampled = false;
		if (!World)
		{
			return false;
		}

		TArray<FAutoLiveFireInfo> Fires;
		if (UAnomalyAutoInjectorSubsystem* Auto = World->GetSubsystem<UAnomalyAutoInjectorSubsystem>())
		{
			Fires = Auto->GetLiveFires();
		}

		TArray<FColor> Pixels;
		int32 W = 0, H = 0;
		if (!AnomalyPreview::CaptureGameViewportRaw(World, Pixels, W, H))
		{
			if (bLog)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Capture: game-viewport capture failed (no game viewport?)."));
			}
			return false;
		}

		OutNativeW = W;
		OutNativeH = H;

		int32 OutW = W, OutH = H;
		bool bNeedsResample = false;
		DeriveOutputSize(W, H, TargetOutputHeight, OutW, OutH, bNeedsResample);

		TArray<uint8> ImageBytes;
		if (!ResampleAndEncodeBGRA(Format, Pixels, W, H, OutW, OutH, ImageBytes, bOutResampled))
		{
			if (bLog)
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Capture: encode failed for '%s' (%dx%d -> %dx%d)."),
					*ImageRelName, W, H, OutW, OutH);
			}
			return false;
		}

		const FString Record = SyncFrame
			? BuildFrameLabelRecord(SyncFrame->Fires, ProjectionView, OutW, OutH, GFrameCounter, SessionIndex,
				World->GetTimeSeconds(), WallSeconds, ImageRelName, OutNumLabels, false, FString(), nullptr,
				EAnomalyMaskState::Unmeasured, 0, 0, false, nullptr, nullptr, nullptr, nullptr, false, nullptr,
				&SyncFrame->EntryEmit, &SyncFrame->EntryTransition, &SyncFrame->TransitionFires, &SyncFrame->CameraClip,
				&SyncFrame->FireActive, &SyncFrame->TransitionFireReasons, &SyncFrame->FirePolicy, &SyncFrame->FireOnScreen,
				&SyncFrame->ConditionHeld, &SyncFrame->FireGeometry, &SyncFrame->TransitionGeometry, SyncFrame->bCaptureUnpaired,
				SyncFrame->FrameRole, SyncFrame->TickIndex, SyncFrame->WallRun)
			: BuildLegacyShotRecord(Fires, ProjectionView, OutW, OutH, GFrameCounter, SessionIndex,
				World->GetTimeSeconds(), WallSeconds, ImageRelName, OutNumLabels);

		if (!AppendRecordAndImage(OutputDir, ImageBytes, Record, ImageRelName, OutImagePath, OutSidecarPath, bLog, bWriteLabels,
			bOutLabelFailed))
		{
			return false;
		}

		OutWrittenW = OutW;
		OutWrittenH = OutH;
		return true;
	}

	FString BuildLabelRecordForSnapshot(const FCaptureSnapshot& Snapshot, int32 Width, int32 Height,
		const FString& ImageName, int32& OutNumLabels)
	{
		return BuildFrameLabelRecord(Snapshot.Fires, Snapshot.View, Width, Height,
			Snapshot.FrameCounter, Snapshot.SessionIndex, Snapshot.TimeSeconds, Snapshot.WallSeconds, ImageName, OutNumLabels,
			Snapshot.bTargetMask, Snapshot.MaskFileRel, &Snapshot.MaskValues, Snapshot.MaskState,
			Snapshot.ShadersPending, Snapshot.AnomalyMaterialsIncomplete, Snapshot.bExposureDip,
			&Snapshot.TargetPixels, &Snapshot.Observable, &Snapshot.DrawnBounds,
			&Snapshot.TargetDrawnPixels, Snapshot.bExposureDipScopeExcluded, &Snapshot.Telemetry,
			&Snapshot.EntryEmit, &Snapshot.EntryTransition, &Snapshot.TransitionFires, &Snapshot.CameraClip,
			&Snapshot.FireActive, &Snapshot.TransitionFireReasons, &Snapshot.FirePolicy, &Snapshot.FireOnScreen,
			&Snapshot.ConditionHeld, &Snapshot.FireGeometry, &Snapshot.TransitionGeometry, Snapshot.bCaptureUnpaired,
			Snapshot.FrameRole, Snapshot.TickIndex, Snapshot.WallRun);
	}

	FLabelEntryCounts CountLabelEntries(const FCaptureSnapshot& Snapshot)
	{
		return CountEntries(Snapshot.Fires.Num(), &Snapshot.EntryEmit, &Snapshot.EntryTransition, &Snapshot.TransitionFires);
	}

	FString EventId(const FAutoLiveFireInfo& Fire)
	{
		return FString::Printf(TEXT("%s@%llu|%s"), *Fire.Id.ToString(), Fire.StartFrame, *Fire.Target);
	}

	void AccumulateTransitions(const FCaptureSnapshot& S, TMap<FString, FSessionTransition>& Events)
	{
		auto Add = [&](const FAutoLiveFireInfo& Fire, uint16 Bits)
		{
			FSessionTransition& E = Events.FindOrAdd(EventId(Fire));
			E.Fire = Fire;
			E.Frames.AddUnique(S.SessionIndex);
			for (const TSharedPtr<FJsonValue>& Reason : ReasonValues(Bits != 0 ? Bits : AnomalyLabelSync::ReasonTemporal))
			{
				++E.Reasons.FindOrAdd(Reason->AsString());
			}
		};
		for (int32 i = 0; i < S.Fires.Num(); ++i)
		{
			if (TransitionAt(&S.EntryEmit, &S.EntryTransition, i))
			{
				Add(S.Fires[i], ReasonsAt(&S.EntryEmit, &S.EntryTransition, i));
			}
		}
		for (int32 i = 0; i < S.TransitionFires.Num(); ++i)
		{
			Add(S.TransitionFires[i], S.TransitionFireReasons.IsValidIndex(i)
				? S.TransitionFireReasons[i] : AnomalyLabelSync::ReasonTemporal);
		}
	}

	FFrozenFireGeometry FreezeFireGeometry(const FAutoLiveFireInfo& F)
	{
		const AActor* Actor = F.TargetActor.Get();
		FBox Box(ForceInit);
		const bool bBoxFound = Actor && AnomalyViewport::GetActorLabelBounds(Actor, Box);
		return AnomalyFrozenGeometry::Freeze(F.bWholeFrameExtent, Actor != nullptr, !F.Target.IsEmpty(), bBoxFound, Box);
	}

	void FreezeSnapshotGeometry(FCaptureSnapshot& Snapshot)
	{
		auto FreezeAll = [](const TArray<FAutoLiveFireInfo>& Fires, TArray<FFrozenFireGeometry>& Out)
		{
			Out.Reset();
			Out.Reserve(Fires.Num());
			for (const FAutoLiveFireInfo& F : Fires)
			{
				Out.Add(FreezeFireGeometry(F));
			}
		};
		FreezeAll(Snapshot.Fires, Snapshot.FireGeometry);
		FreezeAll(Snapshot.TransitionFires, Snapshot.TransitionGeometry);
		FreezeAll(Snapshot.TransitionCandidates, Snapshot.CandidateGeometry);
	}

	bool ProjectFrozenFireBox(const FFrozenFireGeometry& G, const FAnomalyViewInfo& View, FVector2D& OutMin, FVector2D& OutMax)
	{
		return AnomalyFrozenGeometry::Resolve(G, View,
			[](const FAnomalyViewInfo& V, const FBox& B, FVector2D& Min, FVector2D& Max)
			{
				return AnomalyViewport::ProjectBoxToScreenRect(V, B, Min, Max);
			},
			OutMin, OutMax);
	}

	bool ProjectSnapshotFireBox(const FCaptureSnapshot& Snapshot, int32 FireIndex, FVector2D& OutMin, FVector2D& OutMax)
	{
		static const FFrozenFireGeometry GUnsampled{};
		return ProjectFrozenFireBox(Snapshot.FireGeometry.IsValidIndex(FireIndex) ? Snapshot.FireGeometry[FireIndex] : GUnsampled,
			Snapshot.View, OutMin, OutMax);
	}

	int32 MarkCaptureUnpaired(FCaptureSnapshot& Snapshot)
	{
		if (!Snapshot.bCaptureUnpaired)
		{
			return 0;
		}
		const int32 N = Snapshot.Fires.Num();
		if (Snapshot.EntryEmit.Num() != N) { Snapshot.EntryEmit.SetNumZeroed(N); }
		if (Snapshot.EntryTransition.Num() != N) { Snapshot.EntryTransition.SetNumZeroed(N); }
		int32 Marked = 0;
		for (int32 i = 0; i < N; ++i)
		{
			const AnomalyLabelSync::EEntryEmit Before = (AnomalyLabelSync::EEntryEmit)Snapshot.EntryEmit[i];
			const AnomalyLabelSync::EEntryEmit After = AnomalyLabelSync::DecideUnpairedEntry(Before, true);
			if (After == AnomalyLabelSync::EEntryEmit::Suppress)
			{
				continue;
			}
			Snapshot.EntryEmit[i] = (uint8)After;
			Snapshot.EntryTransition[i] |= AnomalyLabelSync::ReasonCaptureUnpaired;
			++Marked;
		}
		while (Snapshot.TransitionFireReasons.Num() < Snapshot.TransitionFires.Num())
		{
			Snapshot.TransitionFireReasons.Add(AnomalyLabelSync::ReasonTemporal);
		}
		for (int32 t = 0; t < Snapshot.TransitionFires.Num(); ++t)
		{
			Snapshot.TransitionFireReasons[t] |= AnomalyLabelSync::ReasonCaptureUnpaired;
			++Marked;
		}
		return Marked;
	}

	bool IsFireInstalledAt(const TArray<uint8>* FireInstalled, int32 FireIndex)
	{
		return FireInstalled && FireInstalled->IsValidIndex(FireIndex) && (*FireInstalled)[FireIndex] != 0;
	}

	bool IsFireNaniteBlockedAt(const TArray<uint8>* FireNaniteBlocked, int32 FireIndex)
	{
		return FireNaniteBlocked && FireNaniteBlocked->IsValidIndex(FireIndex) && (*FireNaniteBlocked)[FireIndex] != 0;
	}

	bool IsFireInAnnotation(const TArray<uint8>* FirePolicy, const TArray<uint8>* FireActive, const TArray<uint8>* FireOnScreen,
		const TArray<uint8>* FireInstalled, int32 FireIndex, const TArray<uint8>* FireNaniteBlocked)
	{
		const AnomalyLabelSync::EAnnotationPolicy Policy = (FirePolicy && FirePolicy->IsValidIndex(FireIndex))
			? (AnomalyLabelSync::EAnnotationPolicy)(*FirePolicy)[FireIndex] : AnomalyLabelSync::EAnnotationPolicy::FireWindow;
		const bool bActive = FireActive && FireActive->IsValidIndex(FireIndex) && (*FireActive)[FireIndex] != 0;
		const bool bOnScreen = FireOnScreen && FireOnScreen->IsValidIndex(FireIndex) && (*FireOnScreen)[FireIndex] != 0;
		return AnomalyLabelSync::IsAnnotationMemberGated(Policy, bActive, bOnScreen, IsFireInstalledAt(FireInstalled, FireIndex),
			IsFireNaniteBlockedAt(FireNaniteBlocked, FireIndex));
	}

	bool IsSnapshotEntryLabelled(const FCaptureSnapshot& Snapshot, int32 FireIndex)
	{
		if (IsFireNaniteBlockedAt(&Snapshot.FireNaniteBlocked, FireIndex))
		{
			return false;
		}
		return AnomalyLabelSync::IsEntryLabelled(EmitAt(&Snapshot.EntryEmit, FireIndex) == AnomalyLabelSync::EEntryEmit::Normal,
			(Snapshot.FirePolicy.IsValidIndex(FireIndex)
				? (AnomalyLabelSync::EAnnotationPolicy)Snapshot.FirePolicy[FireIndex] : AnomalyLabelSync::EAnnotationPolicy::FireWindow),
			Snapshot.FireActive.IsValidIndex(FireIndex) && Snapshot.FireActive[FireIndex] != 0,
			Snapshot.FireOnScreen.IsValidIndex(FireIndex) && Snapshot.FireOnScreen[FireIndex] != 0,
			IsFireInstalledAt(&Snapshot.ConditionHeld, FireIndex));
	}

	int32 MarkInterruptedEffects(FCaptureSnapshot& Snapshot)
	{
		const int32 N = Snapshot.Fires.Num();
		int32 Marked = 0;
		for (int32 i = 0; i < N; ++i)
		{
			const AnomalyLabelSync::EAnnotationPolicy Policy = Snapshot.FirePolicy.IsValidIndex(i)
				? (AnomalyLabelSync::EAnnotationPolicy)Snapshot.FirePolicy[i] : AnomalyLabelSync::EAnnotationPolicy::FireWindow;
			const bool bInstalled = IsFireInstalledAt(&Snapshot.ConditionHeld, i);
			if (!AnomalyLabelSync::IsEffectInterrupted(Policy, bInstalled))
			{
				continue;
			}
			if (Snapshot.EntryEmit.Num() != N) { Snapshot.EntryEmit.SetNumZeroed(N); }
			if (Snapshot.EntryTransition.Num() != N) { Snapshot.EntryTransition.SetNumZeroed(N); }
			const AnomalyLabelSync::EEntryEmit Before = (AnomalyLabelSync::EEntryEmit)Snapshot.EntryEmit[i];
			const AnomalyLabelSync::EEntryEmit After = AnomalyLabelSync::DecideInterruptedEntry(Before, Policy, bInstalled);
			if (After == AnomalyLabelSync::EEntryEmit::TransitionOnly)
			{
				Snapshot.EntryEmit[i] = (uint8)After;
				Snapshot.EntryTransition[i] |= AnomalyLabelSync::ReasonEffectInterrupted;
				++Marked;
			}
		}
		return Marked;
	}

	int32 MarkNaniteUnmaskable(FCaptureSnapshot& Snapshot)
	{
		const int32 N = Snapshot.Fires.Num();
		int32 Marked = 0;
		for (int32 i = 0; i < N; ++i)
		{
			const bool bBlocked = IsFireNaniteBlockedAt(&Snapshot.FireNaniteBlocked, i);
			if (!bBlocked)
			{
				continue;
			}
			if (Snapshot.EntryEmit.Num() != N) { Snapshot.EntryEmit.SetNumZeroed(N); }
			if (Snapshot.EntryTransition.Num() != N) { Snapshot.EntryTransition.SetNumZeroed(N); }
			const AnomalyLabelSync::EEntryEmit Before = (AnomalyLabelSync::EEntryEmit)Snapshot.EntryEmit[i];
			const AnomalyLabelSync::EEntryEmit After = AnomalyLabelSync::DecideNaniteEntry(Before, bBlocked);
			if (After == AnomalyLabelSync::EEntryEmit::TransitionOnly)
			{
				Snapshot.EntryEmit[i] = (uint8)After;
				Snapshot.EntryTransition[i] |= AnomalyLabelSync::ReasonNaniteUnmaskable;
				++Marked;
			}
		}
		return Marked;
	}

	int32 MarkLodSubvisible(FCaptureSnapshot& Snapshot)
	{
		static const FString GLodId(TEXT("lod_popping"));
		static const FString GSubvisibleKey(TEXT("lod.subvisible"));
		const int32 N = Snapshot.Fires.Num();
		int32 Marked = 0;
		for (int32 i = 0; i < N; ++i)
		{
			if (Snapshot.Fires[i].Id.ToString() != GLodId || !Snapshot.Telemetry.IsValidIndex(i))
			{
				continue;
			}
			bool bSubvisible = false;
			for (const TPair<FString, bool>& KV : Snapshot.Telemetry[i].Bools)
			{
				if (KV.Key == GSubvisibleKey)
				{
					bSubvisible = KV.Value;
					break;
				}
			}
			if (!bSubvisible)
			{
				continue;
			}
			if (Snapshot.EntryEmit.Num() != N) { Snapshot.EntryEmit.SetNumZeroed(N); }
			if (Snapshot.EntryTransition.Num() != N) { Snapshot.EntryTransition.SetNumZeroed(N); }
			if ((AnomalyLabelSync::EEntryEmit)Snapshot.EntryEmit[i] == AnomalyLabelSync::EEntryEmit::Suppress)
			{
				continue;
			}
			Snapshot.EntryEmit[i] = (uint8)AnomalyLabelSync::EEntryEmit::TransitionOnly;
			Snapshot.EntryTransition[i] |= AnomalyLabelSync::ReasonLodSubvisible;
			++Marked;
		}
		return Marked;
	}

	int32 MarkLodUnconfirmed(FCaptureSnapshot& Snapshot, bool& bOutChecked)
	{
		bOutChecked = false;
		static const FString GLodId(TEXT("lod_popping"));
		static const FString GEngineKey(TEXT("lod.engine_lod"));
		static const FString GMinLodKey(TEXT("lod.min_lod"));
		static const FString GHeldKey(TEXT("lod.held"));
		static const FString GDitheredKey(TEXT("lod.dithered"));
		const int32 N = Snapshot.Fires.Num();
		int32 Marked = 0;
		for (const FAnomalyLodRenderResult& R : Snapshot.LodRender)
		{
			const int32 i = R.FireIndex;
			if (i < 0 || i >= N || Snapshot.Fires[i].Id.ToString() != GLodId || !Snapshot.Telemetry.IsValidIndex(i))
			{
				continue;
			}
			FAnomalyTelemetry& T = Snapshot.Telemetry[i];
			int32 TickEndLod = -1;
			int32 TickEndMinLod = -1;
			for (const TPair<FString, int32>& KV : T.Ints)
			{
				if (KV.Key == GEngineKey) { TickEndLod = KV.Value; }
				else if (KV.Key == GMinLodKey) { TickEndMinLod = KV.Value; }
			}
			bool bHeld = false;
			bool bDithered = false;
			for (const TPair<FString, bool>& KV : T.Bools)
			{
				if (KV.Key == GHeldKey) { bHeld = KV.Value; }
				else if (KV.Key == GDitheredKey) { bDithered = KV.Value; }
			}
			T.AddInt(TEXT("lod.engine_lod_render"), R.EngineLod);
			T.AddInt(TEXT("lod.min_lod_render"), R.MinLod);
			T.AddInt(TEXT("lod.temporal_render0"), R.TemporalLod0);
			T.AddInt(TEXT("lod.temporal_render1"), R.TemporalLod1);
			bOutChecked = true;
			const bool bEngineDiffers = R.EngineLod != TickEndLod;
			const bool bMinDiffers = TickEndMinLod >= 0 && R.MinLod >= 0 && R.MinLod != TickEndMinLod;
			const bool bCrossfade = !bHeld && bDithered && R.TemporalLod0 != R.TemporalLod1;
			if (!bEngineDiffers && !bMinDiffers && !bCrossfade)
			{
				continue;
			}
			T.AddString(TEXT("lod.unconfirmed_why"), bEngineDiffers ? TEXT("engine_lod") : bMinDiffers ? TEXT("min_lod") : TEXT("dither_crossfade"));
			if (Snapshot.EntryEmit.Num() != N) { Snapshot.EntryEmit.SetNumZeroed(N); }
			if (Snapshot.EntryTransition.Num() != N) { Snapshot.EntryTransition.SetNumZeroed(N); }
			if ((AnomalyLabelSync::EEntryEmit)Snapshot.EntryEmit[i] != AnomalyLabelSync::EEntryEmit::Suppress)
			{
				Snapshot.EntryEmit[i] = (uint8)AnomalyLabelSync::EEntryEmit::TransitionOnly;
				Snapshot.EntryTransition[i] |= AnomalyLabelSync::ReasonLodUnconfirmed;
			}
			if (Snapshot.FireActive.IsValidIndex(i))
			{
				Snapshot.FireActive[i] = 0;
			}
			++Marked;
		}
		return Marked;
	}

	int32 MarkLodUnseen(FCaptureSnapshot& Snapshot, int32 MinPixels)
	{
		if (MinPixels <= 0)
		{
			return 0;
		}
		static const FString GLodId(TEXT("lod_popping"));
		static const FString GHeldKey(TEXT("lod.held"));
		const int32 N = Snapshot.Fires.Num();
		int32 Marked = 0;
		for (int32 i = 0; i < N; ++i)
		{
			if (Snapshot.Fires[i].Id.ToString() != GLodId || !Snapshot.Telemetry.IsValidIndex(i))
			{
				continue;
			}
			bool bHeld = false;
			for (const TPair<FString, bool>& KV : Snapshot.Telemetry[i].Bools)
			{
				if (KV.Key == GHeldKey)
				{
					bHeld = KV.Value;
					break;
				}
			}
			const int32 Px = Snapshot.TargetPixels.IsValidIndex(i) ? Snapshot.TargetPixels[i] : GTargetPixelsUnmeasured;
			if (!AnomalyLodPreLockRule::ShouldMarkUnseen(bHeld, Px, MinPixels))
			{
				continue;
			}
			if (Snapshot.EntryEmit.Num() != N) { Snapshot.EntryEmit.SetNumZeroed(N); }
			if (Snapshot.EntryTransition.Num() != N) { Snapshot.EntryTransition.SetNumZeroed(N); }
			if ((AnomalyLabelSync::EEntryEmit)Snapshot.EntryEmit[i] != AnomalyLabelSync::EEntryEmit::Suppress)
			{
				Snapshot.EntryEmit[i] = (uint8)AnomalyLabelSync::EEntryEmit::TransitionOnly;
				Snapshot.EntryTransition[i] |= AnomalyLabelSync::ReasonLodSubvisible;
			}
			if (Snapshot.FireActive.IsValidIndex(i))
			{
				Snapshot.FireActive[i] = 0;
			}
			if (Snapshot.FireLabelled.IsValidIndex(i))
			{
				Snapshot.FireLabelled[i] = 0;
			}
			++Marked;
		}
		return Marked;
	}

	bool FrameHasPartialLabelledEntry(const FCaptureSnapshot& Snapshot)
	{
		for (int32 i = 0; i < Snapshot.Fires.Num(); ++i)
		{
			if (Snapshot.ConditionHeld.IsValidIndex(i) && AnomalyInstall::IsPartialByte(Snapshot.ConditionHeld[i])
				&& IsSnapshotEntryLabelled(Snapshot, i))
			{
				return true;
			}
		}
		return false;
	}

	bool EncodeAndWriteFrame(const FString& OutputDir, AnomalyPreview::EImageFormat OutFormat,
		const TArray<uint8>& RawBytes, EPixelFormat SrcFormat, int32 BytesPerPixel, int32 Width, int32 Height,
		int32 OutWidth, int32 OutHeight, const FString& ImageRelPath, const FString& Record,
		FCriticalSection& JsonlLock, bool bWriteLabels, bool& bOutResampled,
		TSharedPtr<const TArray<FColor>, ESPMode::ThreadSafe>* CanonicalPixels, bool* bOutLabelFailed)
	{
		bOutResampled = false;
		if (bOutLabelFailed) { *bOutLabelFailed = false; }

		if (Width <= 0 || Height <= 0 || BytesPerPixel <= 0 || RawBytes.Num() < (int64)Width * Height * BytesPerPixel)
		{
			return false;
		}

		TArray<FColor> Pixels;
		ConvertTightToBGRA(SrcFormat, BytesPerPixel, RawBytes, Width, Height, Pixels);
		if (CanonicalPixels) { *CanonicalPixels = MakeShared<const TArray<FColor>, ESPMode::ThreadSafe>(MoveTemp(Pixels)); }
		const TArray<FColor>& EncoderPixels = CanonicalPixels ? **CanonicalPixels : Pixels;

		TArray<uint8> ImageBytes;
		if (!ResampleAndEncodeBGRA(OutFormat, EncoderPixels, Width, Height, OutWidth, OutHeight, ImageBytes, bOutResampled))
		{
			return false;
		}

		const FString ImagePath = FPaths::Combine(OutputDir, ImageRelPath);

		IFileManager::Get().MakeDirectory(*FPaths::GetPath(ImagePath), true);
		if (!FFileHelper::SaveArrayToFile(ImageBytes, *ImagePath))
		{
			return false;
		}

		if (bWriteLabels)
		{
			FScopeLock Lock(&JsonlLock);
			const bool bAppended = FFileHelper::SaveStringToFile(Record + TEXT("\n"), *FPaths::Combine(OutputDir, TEXT("labels.jsonl")),
				FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
			if (!bAppended && bOutLabelFailed) { *bOutLabelFailed = true; }
		}

		return true;
	}

	bool WriteTargetMaskMap(const FString& RunDir, const TArray<FTargetMaskMapEntry>& Entries)
	{
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("type"), TEXT("target_mask_map"));
		Root->SetStringField(TEXT("note"),
			TEXT("One entry per (mask_value, event). Stencil tag values are REUSED across events, so a "
				 "value alone does not identify an event - key on mask_value together with the frame range. "
				 "m49-A2: first_frame/last_frame are now scoped to THIS EVENT. Before m49-A2 they were keyed "
				 "on the stencil VALUE alone, so two events sharing a reused value reported one merged range "
				 "for both - which broke the very disambiguation this note asks you to perform. -1 on both "
				 "means the event's tag was never counted non-zero in any measured mask. "
				 "Values are the 8-bit pixel values in target_mask/frame_NNNNN.png; 0 is background. Only "
				 "ANOMALY TARGETS appear - this is not a mask of every object in the scene."));

		TArray<TSharedPtr<FJsonValue>> Arr;
		for (const FTargetMaskMapEntry& E : Entries)
		{
			TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetNumberField(TEXT("mask_value"), E.MaskValue);
			O->SetStringField(TEXT("event_id"), E.EventId);
			O->SetStringField(TEXT("target_name"), E.TargetName);
			O->SetStringField(TEXT("anomaly_type"), E.AnomalyType);
			O->SetNumberField(TEXT("first_frame"), E.FirstFrame);
			O->SetNumberField(TEXT("last_frame"), E.LastFrame);
			Arr.Add(MakeShared<FJsonValueObject>(O));
		}
		Root->SetArrayField(TEXT("entries"), Arr);

		FString Out;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
		FJsonSerializer::Serialize(Root, Writer);

		IFileManager::Get().MakeDirectory(*RunDir, true);
		return FFileHelper::SaveStringToFile(Out, *FPaths::Combine(RunDir, TEXT("mask_map.json")),
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	bool WriteSelectionProvenance(const FString& RunDir, const TArray<FProvenanceRecord>& Records)
	{
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("type"), TEXT("selection_provenance"));

		TArray<TSharedPtr<FJsonValue>> Arr;
		for (const FProvenanceRecord& R : Records)
		{
			TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetStringField(TEXT("anomaly_id"), R.AnomalyId);
			O->SetStringField(TEXT("target"), R.Target);
			O->SetNumberField(TEXT("anchor_index"), R.AnchorIndex);
			O->SetBoolField(TEXT("valid"), R.bValid);
			O->SetNumberField(TEXT("coverage_pct"), R.CoveragePct);
			O->SetNumberField(TEXT("occlusion_samples_passed"), R.OcclusionSamplesPassed);
			O->SetNumberField(TEXT("occlusion_samples_total"), R.OcclusionSamplesTotal);
			O->SetNumberField(TEXT("poll_distance"), R.PollDistance);
			if (!R.TerrainRule.IsEmpty())
			{
				O->SetStringField(TEXT("terrain_rule"), R.TerrainRule);
			}
			Arr.Add(MakeShared<FJsonValueObject>(O));
		}
		Root->SetArrayField(TEXT("events"), Arr);

		FString Out;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
		FJsonSerializer::Serialize(Root, Writer);

		IFileManager::Get().MakeDirectory(*RunDir, true);
		return FFileHelper::SaveStringToFile(Out, *FPaths::Combine(RunDir, TEXT("selection_provenance.json")),
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	bool WriteRunManifest(const FString& RunDir, const FRunManifest& M)
	{
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("type"), TEXT("run_manifest"));
		Root->SetNumberField(TEXT("schema_version"), SchemaVersion);
		Root->SetNumberField(TEXT("seed"), M.Seed);
		Root->SetNumberField(TEXT("settle_frames"), M.SettleFrames);
		Root->SetNumberField(TEXT("view_lag_frames"), M.ViewLagFrames);
		Root->SetNumberField(TEXT("pre_frames"), M.PreFrames);
		Root->SetNumberField(TEXT("positive_frames"), M.PositiveFrames);
		Root->SetNumberField(TEXT("post_frames"), M.PostFrames);
		Root->SetNumberField(TEXT("burst_count"), M.BurstCount);
		Root->SetNumberField(TEXT("frame_cap"), M.FrameCap);
		Root->SetStringField(TEXT("session_id"), M.SessionId);
		Root->SetArrayField(TEXT("viewport"), { LabelNum(M.ViewportW), LabelNum(M.ViewportH) });
		Root->SetStringField(TEXT("format"), M.Format);
		Root->SetNumberField(TEXT("start_frame"), (double)M.StartFrame);
		Root->SetStringField(TEXT("start_time_utc"), M.StartTimeUtc);
		Root->SetStringField(TEXT("mode"), M.Mode);
		Root->SetStringField(TEXT("target_anomaly"), M.TargetAnomaly);
		Root->SetStringField(TEXT("target_actor"), M.TargetActor);
		Root->SetNumberField(TEXT("target_fps"), M.TargetFps);
		Root->SetBoolField(TEXT("paced"), M.bPaced);

		FString Out;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
		FJsonSerializer::Serialize(Root, Writer);

		IFileManager::Get().MakeDirectory(*RunDir, true);
		return FFileHelper::SaveStringToFile(Out, *FPaths::Combine(RunDir, TEXT("run.json")),
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	bool WriteRunSummary(const FString& RunDir, int32 TotalFrames, int32 PositiveFrames, int32 BurstsDone,
		int32 ZeroMatchBursts, uint64 EndFrame,
		int32 TargetFps, double SustainedWallFps, double SpeedRatio, double StampedFps, double GameClockSpeedRatio, bool bPaced, bool bDeliveryMode,
		const FString& ContentClock, int32 NonManifestedEvents, const FString& CapturePath,
		const FRingTelemetry* Ring,
		int32 MaskProbeArms, int32 MaskResidualDiscards, int32 MaskNoPassDiscards,
		int32 VetoedEvents, int32 TranslucentVetoes, int32 TranslucencyUnknownVetoes,
		const FTickPinTelemetry* TickPin, int32 PatternExcludedTargets,
		const FReadbackLayoutTelemetry* ReadbackLayout,
		const ::FAnomalyCensusCounters* Census,
		const FTargetMaskTelemetry* TargetMask,
		const FShaderReadinessTelemetry* ShaderReadiness,
		int32 FramesExposureDip, const FObservabilityTelemetry* Observability,
		int32 TranslucentOnlyExcludedTargets, int32 HiddenExcludedTargets, int32 HlodProxyExcludedTargets, int32 UnmeasurableTargetsAdmitted,
		int32 TargetDrawnPixelsMeasured, int32 FramesDrawnUnexpected, int32 FramesExposureDipSuppressed,
		const FStuckMipTelemetry* StuckMip, const TSharedPtr<FJsonObject>& ChangeSummary,
		const TSharedPtr<FJsonObject>& TexCorruptSummary, const FLabelSyncTelemetry* LabelSync, const ::FCameraClipRunAccum* CameraClip,
		int32 RefusedNaniteTargets, const FString& NaniteTargetPolicy,
		int32 BlinkTerrainEvents, int32 TerrainUnlabelableRefusals, const FContinuityTelemetry* Continuity,
		const FLodTriggerTelemetry* Lod)
	{
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("type"), TEXT("run_summary"));
		if (Lod && Lod->bAny)
		{
			TSharedRef<FJsonObject> Kinds = MakeShared<FJsonObject>();
			for (const TCHAR* K : { TEXT("spatial_swap"), TEXT("hold_cap_only"), TEXT("no_swap"), TEXT("periodic") })
			{
				Kinds->SetNumberField(K, Lod->EventsByKind.FindRef(K));
			}
			Root->SetObjectField(TEXT("lod_events_by_kind"), Kinds);
			TSharedRef<FJsonObject> Causes = MakeShared<FJsonObject>();
			for (const TCHAR* C : { TEXT("distance"), TEXT("view_entry"), TEXT("hold_cap") })
			{
				Causes->SetNumberField(C, Lod->SwapsByCause.FindRef(C));
			}
			Root->SetObjectField(TEXT("lod_swaps_by_cause"), Causes);
			TArray<FString> Ids = Lod->UntriggeredEventIds;
			Ids.Sort();
			TArray<TSharedPtr<FJsonValue>> IdValues;
			for (const FString& Id : Ids) { IdValues.Add(MakeShared<FJsonValueString>(Id)); }
			Root->SetNumberField(TEXT("lod_untriggered"), Ids.Num());
			Root->SetArrayField(TEXT("lod_untriggered_event_ids"), IdValues);
			Root->SetNumberField(TEXT("lod_arm_timeouts"), Lod->ArmTimeouts);
			Root->SetNumberField(TEXT("lod_window_extension_frames"), Lod->WindowExtensionFrames);
			Root->SetNumberField(TEXT("lod_arm_clock_restarts"), Lod->ArmClockRestarts);
			Root->SetNumberField(TEXT("lod_predict_calls"), Lod->PredictCalls);
			Root->SetNumberField(TEXT("lod_predict_candidates"), Lod->PredictCandidates);
			Root->SetNumberField(TEXT("lod_predict_ms_mean"), Lod->PredictMsMean);
			Root->SetNumberField(TEXT("lod_predict_ms_max"), Lod->PredictMsMax);
			Root->SetNumberField(TEXT("lod_render_checked_frames"), Lod->RenderCheckedFrames);
			Root->SetNumberField(TEXT("lod_render_mismatch_frames"), Lod->RenderMismatchFrames);
			Root->SetNumberField(TEXT("lod_natural_early_ends"), Lod->NaturalEarlyEnds);
			Root->SetStringField(TEXT("lod_trigger_settings"), Lod->Settings);
		}
		if (Continuity)
		{
			Root->SetNumberField(TEXT("capture_span_ticks"), Continuity->SpanTicks);
			Root->SetNumberField(TEXT("frames_armed"), Continuity->FramesArmed);
			Root->SetNumberField(TEXT("frames_dropped"), Continuity->FramesDropped);
			TArray<TSharedPtr<FJsonValue>> Ticks;
			for (int32 T : Continuity->DroppedTicks) { Ticks.Add(MakeShared<FJsonValueNumber>(T)); }
			Root->SetArrayField(TEXT("frames_dropped_ticks"), Ticks);
			Root->SetBoolField(TEXT("frames_dropped_ticks_truncated"), Continuity->bDroppedTicksTruncated);
			TSharedRef<FJsonObject> ByCause = MakeShared<FJsonObject>();
			for (const TPair<FString, int32>& KV : Continuity->DroppedByCause) { ByCause->SetNumberField(KV.Key, KV.Value); }
			Root->SetObjectField(TEXT("frames_dropped_by_cause"), ByCause);
			Root->SetNumberField(TEXT("orphan_completions"), Continuity->OrphanCompletions);
			Root->SetNumberField(TEXT("label_rows_failed"), Continuity->LabelRowsFailed);
			Root->SetNumberField(TEXT("writer_pending_byte_cap"), (double)Continuity->WriterPendingByteCap);
			Root->SetNumberField(TEXT("writer_pending_count_floor"), Continuity->WriterPendingCountFloor);
			Root->SetNumberField(TEXT("writer_pending_bytes_peak"), (double)Continuity->WriterPendingBytesPeak);
			Root->SetNumberField(TEXT("writer_backpressure_waits"), Continuity->WriterBackpressureWaits);
			Root->SetNumberField(TEXT("writer_backpressure_seconds"), Continuity->WriterBackpressureSeconds);
			Root->SetBoolField(TEXT("writer_flush_complete"), Continuity->bWriterFlushComplete);
			Root->SetBoolField(TEXT("writer_stalled"), Continuity->bWriterStalled);
			Root->SetBoolField(TEXT("labels_sorted"), Continuity->bLabelsSorted);
			if (!Continuity->bLabelsSorted)
			{
				Root->SetStringField(TEXT("labels_sorted_reason"), Continuity->LabelsSortedReason);
			}
			TArray<FString> VetoedIds = Continuity->VetoedEventIds;
			VetoedIds.Sort();
			TArray<TSharedPtr<FJsonValue>> VetoedIdValues;
			for (const FString& Id : VetoedIds) { VetoedIdValues.Add(MakeShared<FJsonValueString>(Id)); }
			Root->SetArrayField(TEXT("vetoed_event_ids"), VetoedIdValues);
		}
		Root->SetNumberField(TEXT("schema_version"), SchemaVersion);
		Root->SetNumberField(TEXT("total_frames"), TotalFrames);
		Root->SetNumberField(TEXT("positive_frames"), PositiveFrames);
		Root->SetNumberField(TEXT("bursts_done"), BurstsDone);
		Root->SetNumberField(TEXT("zero_match_bursts"), ZeroMatchBursts);
		Root->SetNumberField(TEXT("end_frame"), (double)EndFrame);
		Root->SetNumberField(TEXT("target_fps"), TargetFps);
		Root->SetNumberField(TEXT("sustained_wall_fps"), SustainedWallFps);
		Root->SetNumberField(TEXT("speed_ratio"), SpeedRatio);
		Root->SetNumberField(TEXT("stamped_fps"), StampedFps);
		Root->SetNumberField(TEXT("game_clock_speed_ratio"), GameClockSpeedRatio);
		Root->SetBoolField(TEXT("paced"), bPaced);
		Root->SetBoolField(TEXT("delivery_mode"), bDeliveryMode);
		Root->SetStringField(TEXT("content_clock"), ContentClock);
		Root->SetNumberField(TEXT("non_manifested_events"), NonManifestedEvents);

		Root->SetStringField(TEXT("capture_path"), CapturePath);

		Root->SetNumberField(TEXT("mask_probe_arms"), MaskProbeArms);
		Root->SetNumberField(TEXT("mask_residual_discards"), MaskResidualDiscards);
		Root->SetNumberField(TEXT("mask_nopass_discards"), MaskNoPassDiscards);
		Root->SetNumberField(TEXT("vetoed_events"), VetoedEvents);
		Root->SetNumberField(TEXT("translucent_vetoes"), TranslucentVetoes);
		Root->SetNumberField(TEXT("translucency_unknown_vetoes"), TranslucencyUnknownVetoes);
		Root->SetNumberField(TEXT("pattern_excluded_targets"), PatternExcludedTargets);
		Root->SetNumberField(TEXT("translucent_only_excluded_targets"), TranslucentOnlyExcludedTargets);
		Root->SetNumberField(TEXT("hidden_excluded_targets"), HiddenExcludedTargets);
		Root->SetNumberField(TEXT("hlod_proxy_excluded_targets"), HlodProxyExcludedTargets);
		Root->SetNumberField(TEXT("refused_nanite"), RefusedNaniteTargets);
		if (!NaniteTargetPolicy.IsEmpty())
		{
			Root->SetStringField(TEXT("nanite_target_policy"), NaniteTargetPolicy);
		}
		Root->SetNumberField(TEXT("unmeasurable_targets_admitted"), UnmeasurableTargetsAdmitted);
		Root->SetNumberField(TEXT("blink_terrain_events"), BlinkTerrainEvents);
		Root->SetNumberField(TEXT("terrain_unlabelable_refusals"), TerrainUnlabelableRefusals);
		if (StuckMip)
		{
			Root->SetNumberField(TEXT("stuck_mip_fires_applied"), StuckMip->FiresApplied);
			Root->SetNumberField(TEXT("stuck_mip_hold_fires"), StuckMip->HoldFires);
			Root->SetNumberField(TEXT("stuck_mip_proxy_fires"), StuckMip->ProxyFires);
			Root->SetNumberField(TEXT("stuck_mip_textures_held"), StuckMip->TexturesHeld);
			Root->SetNumberField(TEXT("stuck_mip_frames_held"), StuckMip->FramesHeld);
			Root->SetNumberField(TEXT("stuck_mip_refused_shared"), StuckMip->RefusedShared);
			Root->SetNumberField(TEXT("stuck_mip_refused_not_streamable"), StuckMip->RefusedNotStreamable);
			Root->SetNumberField(TEXT("stuck_mip_refused_virtual"), StuckMip->RefusedVirtual);
			Root->SetNumberField(TEXT("stuck_mip_refused_imperceptible"), StuckMip->RefusedImperceptible);
			Root->SetNumberField(TEXT("stuck_mip_refused_too_small_for_ratio"), StuckMip->RefusedTooSmallForRatio);
			Root->SetNumberField(TEXT("stuck_mip_refused_no_eligible_textures"), StuckMip->RefusedNoEligibleTextures);
			Root->SetNumberField(TEXT("stuck_mip_refused_not_restored"), StuckMip->RefusedNotRestored);
			Root->SetNumberField(TEXT("stuck_mip_refused_already_held"), StuckMip->RefusedAlreadyHeld);
			Root->SetNumberField(TEXT("stuck_mip_hold_timeouts"), StuckMip->HoldTimeouts);
			Root->SetNumberField(TEXT("stuck_mip_restore_timeout"), StuckMip->RestoreTimeouts);
			Root->SetNumberField(TEXT("stuck_mip_restore_frames_max"), StuckMip->RestoreFramesMax);
			Root->SetNumberField(TEXT("stuck_mip_textures_awaiting_restore"), StuckMip->TexturesAwaitingRestore);
			Root->SetNumberField(TEXT("stuck_mip_onset_preroll_max"), StuckMip->OnsetPrerollMax);
			Root->SetNumberField(TEXT("stuck_mip_revert_on_destroy"), StuckMip->RevertOnDestroy);
			Root->SetNumberField(TEXT("stuck_mip_unverified_at_teardown"), StuckMip->UnverifiedAtTeardown);
			if (StuckMip->FiresApplied > 0 || StuckMip->RenderRecordFrames > 0 || StuckMip->TrailsOpened > 0
				|| StuckMip->RestoreInheritedAtStart > 0 || StuckMip->RestoreCarriedAtEnd > 0)
			{
				Root->SetStringField(TEXT("stuck_mip_label_source"), StuckMip->LabelSource);
				Root->SetNumberField(TEXT("stuck_mip_render_record_frames"), StuckMip->RenderRecordFrames);
				Root->SetNumberField(TEXT("stuck_mip_render_held_frames"), StuckMip->RenderHeldFrames);
				Root->SetNumberField(TEXT("stuck_mip_render_unknown_frames"), StuckMip->RenderUnknownFrames);
				Root->SetNumberField(TEXT("stuck_mip_render_record_missing_frames"), StuckMip->RenderRecordMissingFrames);
				Root->SetNumberField(TEXT("stuck_mip_trailing_frames"), StuckMip->TrailingFrames);
				Root->SetNumberField(TEXT("stuck_mip_trailing_labelled_frames"), StuckMip->TrailingLabelledFrames);
				Root->SetNumberField(TEXT("stuck_mip_settle_tail_frames"), StuckMip->SettleTailFrames);
				Root->SetNumberField(TEXT("stuck_mip_settle_tail_setting"), StuckMip->SettleTailSetting);
				Root->SetNumberField(TEXT("stuck_mip_trails_opened"), StuckMip->TrailsOpened);
				Root->SetNumberField(TEXT("stuck_mip_trails_closed"), StuckMip->TrailsClosed);
				Root->SetNumberField(TEXT("stuck_mip_restore_unresolved"), StuckMip->RestoreUnresolved);
				Root->SetNumberField(TEXT("stuck_mip_restore_unresolved_at_end"), StuckMip->RestoreUnresolvedAtEnd);
				Root->SetNumberField(TEXT("stuck_mip_gt_mirror_disagree_frames"), StuckMip->GtMirrorDisagreeFrames);
				Root->SetNumberField(TEXT("stuck_mip_mask_deferred_dropped"), StuckMip->MaskDeferredDropped);
				Root->SetNumberField(TEXT("stuck_mip_refused_shared_world"), StuckMip->RefusedSharedWorld);
				Root->SetNumberField(TEXT("stuck_mip_refused_baseline_pending"), StuckMip->RefusedBaselinePending);
				Root->SetNumberField(TEXT("stuck_mip_restore_tracked_while_busy"), StuckMip->RestoreTrackedWhileBusy);
				Root->SetNumberField(TEXT("stuck_mip_purity_enumeration_ms_max"), StuckMip->PurityEnumerationMsMax);
				Root->SetNumberField(TEXT("stuck_mip_purity_inactive_level_users"), StuckMip->PurityInactiveLevelUsers);
				Root->SetNumberField(TEXT("stuck_mip_purity_unregistered_users"), StuckMip->PurityUnregisteredUsers);
				Root->SetNumberField(TEXT("stuck_mip_hold_contaminations"), StuckMip->HoldContaminations);
				Root->SetNumberField(TEXT("stuck_mip_contaminated_frames"), StuckMip->ContaminatedFrames);
				Root->SetNumberField(TEXT("stuck_mip_resource_replaced_frames"), StuckMip->ResourceReplacedFrames);
				Root->SetNumberField(TEXT("stuck_mip_trail_reopens"), StuckMip->TrailReopens);
				Root->SetNumberField(TEXT("stuck_mip_trail_missing_frames"), StuckMip->TrailMissingFrames);
				Root->SetNumberField(TEXT("stuck_mip_unwatched_after_close"), StuckMip->UnwatchedAfterClose);
				Root->SetNumberField(TEXT("stuck_mip_watch_refrozen_frames"), StuckMip->WatchRefrozenFrames);
				Root->SetNumberField(TEXT("stuck_mip_watch_missing_frames"), StuckMip->WatchMissingFrames);
				Root->SetNumberField(TEXT("stuck_mip_order_held_frames"), StuckMip->OrderHeldFrames);
				Root->SetNumberField(TEXT("stuck_mip_live_window_cut"), StuckMip->LiveWindowCut);
				Root->SetNumberField(TEXT("stuck_mip_restore_carried_at_end"), StuckMip->RestoreCarriedAtEnd);
				Root->SetNumberField(TEXT("stuck_mip_restore_inherited_at_start"), StuckMip->RestoreInheritedAtStart);
				Root->SetNumberField(TEXT("stuck_mip_observe_unresolved"), StuckMip->ObserveUnresolved);
				Root->SetNumberField(TEXT("stuck_mip_hold_monitor_scans"), StuckMip->HoldMonitorScans);
				Root->SetNumberField(TEXT("stuck_mip_hold_monitor_ms_mean"), StuckMip->HoldMonitorMsMean);
				Root->SetNumberField(TEXT("stuck_mip_hold_monitor_ms_p95"), StuckMip->HoldMonitorMsP95);
				Root->SetNumberField(TEXT("stuck_mip_hold_monitor_ms_max"), StuckMip->HoldMonitorMsMax);
				Root->SetNumberField(TEXT("stuck_mip_hold_monitor_components_walked_max"), StuckMip->HoldMonitorComponentsWalkedMax);
				Root->SetNumberField(TEXT("stuck_mip_hold_monitor_unregistered_watched_max"), StuckMip->HoldMonitorUnregisteredWatchedMax);
				Root->SetNumberField(TEXT("stuck_mip_hold_monitor_registration_rejudges"), StuckMip->HoldMonitorRegistrationRejudges);
				Root->SetNumberField(TEXT("stuck_mip_hold_monitor_dirty_requeued"), StuckMip->HoldMonitorDirtyRequeued);
				Root->SetNumberField(TEXT("stuck_mip_streamer_fences"), StuckMip->StreamerFences);
				Root->SetNumberField(TEXT("stuck_mip_streamer_fence_ms_max"), StuckMip->StreamerFenceMsMax);
				Root->SetNumberField(TEXT("stuck_mip_streamer_fence_incomplete"), StuckMip->StreamerFenceIncomplete);
				Root->SetNumberField(TEXT("stuck_mip_restore_held_for_streamer_plans"), StuckMip->RestoreHeldForStreamerPlans);
				Root->SetNumberField(TEXT("stuck_mip_trail_detaches"), StuckMip->TrailDetaches);
				Root->SetNumberField(TEXT("stuck_mip_trail_detaches_at_next_fire"), StuckMip->TrailDetachesAtNextFire);
				Root->SetNumberField(TEXT("stuck_mip_grace_frames"), StuckMip->GraceFrames);
				Root->SetNumberField(TEXT("stuck_mip_reopens_in_grace"), StuckMip->ReopensInGrace);
				Root->SetNumberField(TEXT("stuck_mip_reopens_after_detach"), StuckMip->ReopensAfterDetach);
				Root->SetNumberField(TEXT("stuck_mip_reopen_unrecoverable_frames"), StuckMip->ReopenUnrecoverableFrames);
				Root->SetNumberField(TEXT("stuck_mip_reopen_crosstalk_suppressed"), StuckMip->ReopenCrossTalkSuppressed);
				Root->SetNumberField(TEXT("stuck_mip_forced_authority_frames"), StuckMip->ForcedAuthorityFrames);
				Root->SetNumberField(TEXT("stuck_mip_late_receipt_after_force"), StuckMip->LateReceiptAfterForce);
				Root->SetNumberField(TEXT("stuck_mip_inherited_mask_records"), StuckMip->InheritedMaskRecords);
			Root->SetNumberField(TEXT("stuck_mip_partial_frames"), StuckMip->PartialFrames);
			Root->SetNumberField(TEXT("stuck_mip_partial_onset_frames"), StuckMip->PartialOnsetFrames);
			Root->SetNumberField(TEXT("stuck_mip_partial_mid_frames"), StuckMip->PartialMidFrames);
			Root->SetNumberField(TEXT("stuck_mip_partial_offset_frames"), StuckMip->PartialOffsetFrames);
			Root->SetNumberField(TEXT("stuck_mip_partial_max_per_edge"), StuckMip->PartialMaxPerEdge);
			Root->SetNumberField(TEXT("stuck_mip_partial_events_over_three"), StuckMip->PartialEventsOverThree);
			TArray<TSharedPtr<FJsonValue>> PartialValues;
			for (const FString& P : StuckMip->PartialEvents)
			{
				PartialValues.Add(MakeShared<FJsonValueString>(P));
			}
			Root->SetArrayField(TEXT("stuck_mip_partial_events"), PartialValues);
			Root->SetNumberField(TEXT("stuck_mip_unresolved_frames"), StuckMip->UnresolvedFrames);
			Root->SetNumberField(TEXT("stuck_mip_unresolved_events"), StuckMip->UnresolvedEvents);
			}
		}
		Root->SetNumberField(TEXT("frames_exposure_dip"), FramesExposureDip);
		Root->SetNumberField(TEXT("frames_exposure_dip_suppressed"), FramesExposureDipSuppressed);
		Root->SetNumberField(TEXT("target_drawn_pixels_measured"), TargetDrawnPixelsMeasured);
		Root->SetNumberField(TEXT("frames_drawn_unexpected"), FramesDrawnUnexpected);

		if (Observability)
		{
			Root->SetNumberField(TEXT("observable_frames"), Observability->ObservableFrames);
			Root->SetNumberField(TEXT("frames_condition_lost"), Observability->FramesConditionLost);
			Root->SetNumberField(TEXT("observable_min_pixels"), Observability->ObservableMinPixels);
		}

		if (Census)
		{
			Root->SetNumberField(TEXT("census_frames"), Census->CensusFrames);
			Root->SetNumberField(TEXT("census_cycles"), Census->Cycles);
			Root->SetNumberField(TEXT("census_candidates"), Census->Candidates);
			Root->SetNumberField(TEXT("census_zero"), Census->Zero);
			Root->SetNumberField(TEXT("census_below_floor"), Census->BelowFloor);
			Root->SetNumberField(TEXT("census_above_ceiling"), Census->AboveCeiling);
			Root->SetNumberField(TEXT("census_excluded_translucent"), Census->ExcludedTranslucent);
			Root->SetNumberField(TEXT("census_fires_fallback_all"), Census->FiresFallbackAll);
			Root->SetNumberField(TEXT("census_fires_partial_fallback"), Census->FiresPartialFallback);
			Root->SetNumberField(TEXT("census_fires_unseen_candidates"), Census->FiresUnseenCandidates);
			Root->SetNumberField(TEXT("census_host_pp_customdepth_readers"), Census->HostPpCustomDepthReaders);
			{
				TArray<TSharedPtr<FJsonValue>> ReaderNames;
				for (const FString& Name : Census->HostPpCustomDepthReaderNames)
				{
					ReaderNames.Add(MakeShared<FJsonValueString>(Name));
				}
				Root->SetArrayField(TEXT("census_host_pp_customdepth_reader_names"), ReaderNames);
			}
			Root->SetNumberField(TEXT("census_unmeasurable_nanite"), Census->UnmeasurableNanite);
			Root->SetNumberField(TEXT("census_unmeasurable_tag_failed"), Census->UnmeasurableTagFailed);
			Root->SetNumberField(TEXT("census_unmeasurable_hidden"), Census->UnmeasurableHidden);
			Root->SetNumberField(TEXT("census_unmeasurable_not_yet_measured"), Census->NotYetMeasured);
		}

		if (ShaderReadiness)
		{
			Root->SetNumberField(TEXT("shader_prewarm_ms"), ShaderReadiness->PrewarmMs);
			Root->SetNumberField(TEXT("shader_prewarm_incomplete"), ShaderReadiness->PrewarmIncomplete);
			Root->SetNumberField(TEXT("frames_shaders_pending"), ShaderReadiness->FramesShadersPending);
		}

		if (TargetMask)
		{
			Root->SetNumberField(TEXT("target_mask_frames_measured"), TargetMask->Measured);
			Root->SetNumberField(TEXT("target_mask_frames_hidden_blank"), TargetMask->HiddenBlank);
			Root->SetNumberField(TEXT("target_mask_frames_unavailable"), TargetMask->Unavailable);
		}

		if (Ring)
		{
			Root->SetNumberField(TEXT("key_ring_published"), Ring->Published);
			Root->SetNumberField(TEXT("key_ring_consumed"), Ring->Consumed);
			Root->SetNumberField(TEXT("key_ring_missed"), Ring->Missed);
			Root->SetNumberField(TEXT("key_ring_wrapped"), Ring->Wrapped);
			Root->SetNumberField(TEXT("key_ring_corrupted"), Ring->Corrupted);
			Root->SetNumberField(TEXT("wanted_matches"), Ring->WantedMatches);
		}

		if (TickPin)
		{
			Root->SetBoolField(TEXT("tickpin_compiled"), TickPin->bCompiled);
			Root->SetBoolField(TEXT("tickpin_applied"), TickPin->bApplied);
			Root->SetNumberField(TEXT("tickpin_saved"), TickPin->Saved);
			Root->SetNumberField(TEXT("tickpin_reasserts"), TickPin->Reasserts);
			Root->SetNumberField(TEXT("capture_game_ticks"), TickPin->GameTicks);
			const double PerFrameTicks = Continuity ? (double)Continuity->SpanTicks : (double)TickPin->GameTicks;
			Root->SetNumberField(TEXT("ticks_per_captured_frame"),
				TotalFrames > 0 ? (PerFrameTicks / (double)TotalFrames) : 0.0);
		}

		if (ReadbackLayout)
		{
			TSharedRef<FJsonObject> L = MakeShared<FJsonObject>();
			L->SetNumberField(TEXT("source_extent_w"), ReadbackLayout->SourceExtentX);
			L->SetNumberField(TEXT("source_extent_h"), ReadbackLayout->SourceExtentY);
			L->SetNumberField(TEXT("rect_min_x"), ReadbackLayout->RectMinX);
			L->SetNumberField(TEXT("rect_min_y"), ReadbackLayout->RectMinY);
			L->SetNumberField(TEXT("rect_max_x"), ReadbackLayout->RectMaxX);
			L->SetNumberField(TEXT("rect_max_y"), ReadbackLayout->RectMaxY);
			L->SetNumberField(TEXT("picture_w"), ReadbackLayout->W);
			L->SetNumberField(TEXT("picture_h"), ReadbackLayout->H);
			L->SetNumberField(TEXT("buffer_height"), ReadbackLayout->BufferHeight);
			L->SetNumberField(TEXT("row_pitch_in_pixels"), ReadbackLayout->RowPitchInPixels);
			L->SetNumberField(TEXT("pixel_format"), ReadbackLayout->Format);
			Root->SetObjectField(TEXT("readback_layout"), L);
		}

		if (LabelSync)
		{
			Root->SetStringField(TEXT("label_aa_method"), LabelSync->AaMethod);
			Root->SetNumberField(TEXT("label_aa_method_cvar"), LabelSync->AaMethodValue);
			Root->SetBoolField(TEXT("label_temporal_aa"), LabelSync->bTemporalAa);
			Root->SetStringField(TEXT("label_temporal_source"), LabelSync->TemporalSource);
			Root->SetNumberField(TEXT("label_transition_on_frames"), LabelSync->OnFrames);
			Root->SetNumberField(TEXT("label_transition_off_frames"), LabelSync->OffFrames);
			Root->SetNumberField(TEXT("label_transition_hide_frames"), LabelSync->HideFrames);
			Root->SetNumberField(TEXT("label_transition_on_frames_cvar"), LabelSync->OnFramesConfigured);
			Root->SetNumberField(TEXT("label_transition_off_frames_cvar"), LabelSync->OffFramesConfigured);
			Root->SetNumberField(TEXT("label_transition_hide_frames_cvar"), LabelSync->HideFramesConfigured);
			Root->SetNumberField(TEXT("label_transition_entries"), LabelSync->TransitionEntries);
			Root->SetNumberField(TEXT("label_transition_frames"), LabelSync->TransitionFrames);
			Root->SetNumberField(TEXT("label_entries_suppressed"), LabelSync->SuppressedEntries);
			Root->SetNumberField(TEXT("label_transition_out_of_order"), LabelSync->OutOfOrderFrames);
			Root->SetNumberField(TEXT("mask_tag_recycles"), LabelSync->MaskTagRecycles);
			Root->SetNumberField(TEXT("mask_tag_peak_live"), LabelSync->MaskTagPeakLive);
			Root->SetNumberField(TEXT("mask_tag_exhausted"), LabelSync->MaskTagExhausted);
			Root->SetNumberField(TEXT("mask_tag_retire_quarantined"), LabelSync->MaskTagRetireQuarantined);
			Root->SetNumberField(TEXT("mask_tag_retire_host_flag_kept"), LabelSync->MaskTagRetireHostFlagKept);
			Root->SetNumberField(TEXT("mask_prior_collision"), LabelSync->MaskPriorCollisions);
			Root->SetNumberField(TEXT("mask_prior_collision_quarantined"), LabelSync->MaskPriorCollisionQuarantined);
			Root->SetNumberField(TEXT("label_transition_temporal_aa_entries"), LabelSync->ReasonEntries[0]);
			Root->SetNumberField(TEXT("label_transition_hide_return_entries"), LabelSync->ReasonEntries[1]);
			Root->SetNumberField(TEXT("label_transition_partial_entries"), LabelSync->ReasonEntries[2]);
			Root->SetNumberField(TEXT("label_transition_camera_clipping_unconfirmed_entries"), LabelSync->ReasonEntries[3]);
			Root->SetNumberField(TEXT("label_transition_unresolved_entries"), LabelSync->ReasonEntries[4]);
			Root->SetNumberField(TEXT("label_transition_effect_interrupted_entries"), LabelSync->ReasonEntries[5]);
			Root->SetNumberField(TEXT("label_transition_nanite_unmaskable_entries"), LabelSync->ReasonEntries[6]);
			Root->SetNumberField(TEXT("label_transition_capture_unpaired_entries"), LabelSync->ReasonEntries[7]);
			Root->SetNumberField(TEXT("label_transition_pie_end_settle_entries"), LabelSync->ReasonEntries[8]);
			Root->SetNumberField(TEXT("label_transition_settle_entries"), LabelSync->ReasonEntries[9]);
			Root->SetNumberField(TEXT("label_transition_lod_subvisible_entries"), LabelSync->ReasonEntries[10]);
			Root->SetNumberField(TEXT("label_transition_lod_unconfirmed_entries"), LabelSync->ReasonEntries[11]);
			Root->SetNumberField(TEXT("settle_frames"), LabelSync->SettleFrames);
			Root->SetBoolField(TEXT("pie_end_settle_active"), LabelSync->bPieEndSettleActive);
			Root->SetNumberField(TEXT("pie_end_settle_frames"), LabelSync->PieEndSettleFrames);
			Root->SetNumberField(TEXT("capture_unpaired_frames"), LabelSync->SyncFramesWritten);
			Root->SetNumberField(TEXT("label_effect_partial_frames"), LabelSync->LabelEffectPartialFrames);
			Root->SetNumberField(TEXT("nanite_midevent_reverts"), LabelSync->NaniteMidEventReverts);
			Root->SetNumberField(TEXT("refused_nanite_probe_missing"), LabelSync->RefusedNaniteProbeMissing);
			Root->SetStringField(TEXT("label_labelled_rule"), TEXT("annotation_membership_per_policy_v4_sample_bound"));
			Root->SetStringField(TEXT("label_geometry_source"), TEXT("bounds_frozen_at_tick_end_sample"));
			Root->SetNumberField(TEXT("label_transition_tracks_carried_in"), LabelSync->CarriedTransitionTracks);
			Root->SetNumberField(TEXT("label_hide_tracks_carried_in"), LabelSync->CarriedHideTracks);
			Root->SetNumberField(TEXT("label_active_unlabelled_entries"), LabelSync->UnlabelledActiveEntries);
			Root->SetNumberField(TEXT("sync_frames_written"), LabelSync->SyncFramesWritten);
		}

		if (CameraClip && CameraClip->FramesEvaluated > 0)
		{
			const double Frames = (double)CameraClip->FramesEvaluated;
			Root->SetStringField(TEXT("camera_clipping_label_rule"), TEXT("view_slab_bounds_then_triangle_confirm_v4"));
			Root->SetNumberField(TEXT("camera_clipping_bounds_candidate_frames"), CameraClip->BoundsCandidateFrames);
			Root->SetNumberField(TEXT("camera_clipping_confirmed_positive_frames"), CameraClip->ConfirmedPositiveFrames);
			Root->SetNumberField(TEXT("camera_clipping_unconfirmed_frames"), CameraClip->UnconfirmedFrames);
			Root->SetNumberField(TEXT("camera_clipping_bounds_rejected_by_triangles_frames"), CameraClip->RejectedByTrianglesFrames);
			Root->SetNumberField(TEXT("camera_clipping_confirm_traces_total"), (double)CameraClip->ConfirmTracesTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_traces_max"), CameraClip->ConfirmTracesMax);
			Root->SetNumberField(TEXT("camera_clipping_confirm_unconfirmable_candidates"), (double)CameraClip->UnconfirmableTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_over_cap_candidates"), (double)CameraClip->OverCapTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_trace_capped_candidates"), (double)CameraClip->TraceCappedTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_no_ray_candidates"), (double)CameraClip->NoRayTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_too_few_valid_trace_candidates"), (double)CameraClip->TooFewValidTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_full_slab_fallback_traces"), (double)CameraClip->FullSlabFallbacksTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_invalid_segments"), (double)CameraClip->InvalidSegmentsTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_landscape_candidates"), (double)CameraClip->LandscapeTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_skinned_unconfirmable"), (double)CameraClip->SkinnedTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_no_collision_unconfirmable"), (double)CameraClip->NoCollisionTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_no_complex_unconfirmable"), (double)CameraClip->NoComplexTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_welded_unconfirmable"), (double)CameraClip->WeldedTotal);
			Root->SetNumberField(TEXT("camera_clipping_confirm_instance_transform_unconfirmable"), (double)CameraClip->InstanceTransformTotal);
			const double LabelledFrames = (double)FMath::Max(1, CameraClip->ConfirmedPositiveFrames + CameraClip->UnconfirmedFrames);
			Root->SetNumberField(TEXT("camera_clipping_confirm_us_mean_per_labelled_frame"), CameraClip->ConfirmMicrosLabelledTotal / LabelledFrames);
			Root->SetNumberField(TEXT("camera_clipping_confirm_us_mean_per_candidate_frame"),
				CameraClip->ConfirmMicrosTotal / (double)FMath::Max(1, CameraClip->BoundsCandidateFrames));
			Root->SetNumberField(TEXT("camera_clipping_confirm_us_max"), CameraClip->ConfirmMicrosMax);
			Root->SetNumberField(TEXT("camera_clipping_confirm_budget_us"), 500.0);
			Root->SetNumberField(TEXT("camera_clipping_clipped_ray_fraction_mean_confirmed"),
				CameraClip->ClippedRayFractionSum / (double)FMath::Max(1, CameraClip->ConfirmedPositiveFrames));
			Root->SetNumberField(TEXT("camera_clipping_baseline_near"), CameraClip->BaselineNear);
			Root->SetNumberField(TEXT("camera_clipping_anomalous_near"), CameraClip->AnomalousNear);
			Root->SetNumberField(TEXT("camera_clipping_frames_evaluated"), CameraClip->FramesEvaluated);
			Root->SetNumberField(TEXT("camera_clipping_slab_positive_frames"), CameraClip->SlabPositiveFrames);
			Root->SetNumberField(TEXT("camera_clipping_sphere_proxy_positive_frames"), CameraClip->SphereProxyPositiveFrames);
			Root->SetNumberField(TEXT("camera_clipping_slab_only_frames"), CameraClip->SlabOnlyFrames);
			Root->SetNumberField(TEXT("camera_clipping_sphere_proxy_only_frames"), CameraClip->ProxyOnlyFrames);
			Root->SetNumberField(TEXT("camera_clipping_eye_inside_box_frames"), CameraClip->EyeInsideBoxFrames);
			Root->SetNumberField(TEXT("camera_clipping_near_overridden_frames"), CameraClip->NearOverriddenFrames);
			Root->SetNumberField(TEXT("camera_clipping_box_fallbacks"), CameraClip->BoxFallbacks);
			Root->SetNumberField(TEXT("camera_clipping_fx_excluded_max"), CameraClip->FxExcludedMax);
			Root->SetNumberField(TEXT("camera_clipping_primitives_enumerated_mean"), CameraClip->EnumeratedTotal / Frames);
			Root->SetNumberField(TEXT("camera_clipping_candidates_mean"), CameraClip->CandidatesTotal / Frames);
			Root->SetNumberField(TEXT("camera_clipping_instances_tested_total"), (double)CameraClip->InstancesTestedTotal);
			Root->SetNumberField(TEXT("camera_clipping_eval_ms_total"), CameraClip->MicrosTotal / 1000.0);
			Root->SetNumberField(TEXT("camera_clipping_eval_us_mean"), CameraClip->MicrosTotal / Frames);
			Root->SetNumberField(TEXT("camera_clipping_eval_us_max"), CameraClip->MicrosMax);
			TArray<TPair<FString, int32>> Hits;
			for (const TPair<FString, int32>& Hit : CameraClip->FirstHits)
			{
				Hits.Add(Hit);
			}
			Hits.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B)
			{
				return A.Value != B.Value ? A.Value > B.Value : A.Key < B.Key;
			});
			TArray<TSharedPtr<FJsonValue>> HitValues;
			for (int32 i = 0; i < Hits.Num() && i < 16; ++i)
			{
				HitValues.Add(MakeShared<FJsonValueString>(FString::Printf(TEXT("%s=%d"), *Hits[i].Key, Hits[i].Value)));
			}
			Root->SetArrayField(TEXT("camera_clipping_first_hits"), HitValues);
		}

		FString Out;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
		FJsonSerializer::Serialize(Root, Writer);

		if (ChangeSummary.IsValid())
		{
			for (const auto& Field : ChangeSummary->Values) { Root->SetField(Field.Key, Field.Value); }
		}
		if (TexCorruptSummary.IsValid())
		{
			for (const auto& Field : TexCorruptSummary->Values) { Root->SetField(Field.Key, Field.Value); }
		}
		if (ChangeSummary.IsValid() || TexCorruptSummary.IsValid())
		{
			Out.Reset();
			const auto ChangeWriter = TJsonWriterFactory<>::Create(&Out);
			FJsonSerializer::Serialize(Root, ChangeWriter);
		}
		return FFileHelper::SaveStringToFile(Out, *FPaths::Combine(RunDir, TEXT("run_summary.json")),
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	FLabelsSortResult SortLabelsFile(const FString& RunDir, bool bLabelsWritten, bool bWriterStalled, bool bWriterFlushComplete)
	{
		namespace LO = AnomalyLabelsOrder;
		FLabelsSortResult Result;
		const double StartSeconds = FPlatformTime::Seconds();
		auto Finish = [&Result, StartSeconds](LO::EOutcome Outcome)
		{
			Result.bInFrameOrder = LO::IsInFrameOrder(Outcome);
			Result.Reason = FString(UTF8_TO_TCHAR(LO::Describe(Outcome)));
			Result.Milliseconds = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
			return Result;
		};

		LO::EOutcome Skip = LO::EOutcome::Sorted;
		if (!LO::ShouldAttempt(bLabelsWritten, bWriterStalled, bWriterFlushComplete, Skip))
		{
			return Finish(Skip);
		}
		IFileManager& FileManager = IFileManager::Get();
		const FString Path = FPaths::Combine(RunDir, TEXT("labels.jsonl"));
		if (!FileManager.FileExists(*Path))
		{
			return Finish(LO::EOutcome::NoFile);
		}
		TArray<uint8> Bytes;
		if (!FFileHelper::LoadFileToArray(Bytes, *Path))
		{
			return Finish(LO::EOutcome::ReadFailed);
		}
		const long long Length = static_cast<long long>(Bytes.Num());
		const long long RowCount = LO::CountRows(Bytes.GetData(), Length);
		TArray<LO::FRow> Rows;
		Rows.SetNum(static_cast<int32>(RowCount));
		if (LO::SplitRows(Bytes.GetData(), Length, Rows.GetData(), RowCount) != RowCount)
		{
			return Finish(LO::EOutcome::ReadFailed);
		}
		Result.Rows = static_cast<int32>(RowCount);
		if (LO::CountWithoutKey(Rows.GetData(), RowCount) > 0)
		{
			return Finish(LO::EOutcome::RowWithoutSessionIndex);
		}
		if (LO::InFrameOrder(Rows.GetData(), RowCount))
		{
			return Finish(LO::EOutcome::AlreadyInOrder);
		}
		TArray<LO::FRow> Scratch;
		Scratch.SetNum(static_cast<int32>(RowCount));
		LO::StableSort(Rows.GetData(), RowCount, Scratch.GetData());
		Result.RowsMoved = static_cast<int32>(LO::CountMoved(Rows.GetData(), RowCount));
		TArray<uint8> Sorted;
		Sorted.SetNumUninitialized(static_cast<int32>(LO::OutputSize(Rows.GetData(), RowCount)));
		LO::Assemble(Bytes.GetData(), Rows.GetData(), RowCount, Sorted.GetData());

		const FString TempPath = Path + TEXT(".tmp");
		if (!FFileHelper::SaveArrayToFile(Sorted, *TempPath) || FileManager.FileSize(*TempPath) != static_cast<int64>(Sorted.Num()))
		{
			FileManager.Delete(*TempPath, false, true, true);
			return Finish(LO::EOutcome::WriteFailed);
		}
		if (!FileManager.Move(*Path, *TempPath, true, false, false, false))
		{
			if (FileManager.FileExists(*Path))
			{
				FileManager.Delete(*TempPath, false, true, true);
			}
			else
			{
				Result.bTempKept = true;
			}
			return Finish(LO::EOutcome::ReplaceFailed);
		}
		Result.bRewritten = true;
		return Finish(LO::EOutcome::Sorted);
	}

	bool WriteSessionAnnotation(const FString& RunDir, const FSessionAnnotation& A)
	{
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetNumberField(TEXT("label_schema"), 2);
		Root->SetNumberField(TEXT("label_schema_minor"), 3);
		Root->SetStringField(TEXT("session_id"), A.SessionId);
		TSet<int32> TransitionFrames;
		for (const TPair<FString, FSessionTransition>& KV : A.Transitions)
		{
			for (int32 Frame : KV.Value.Frames) { TransitionFrames.Add(Frame); }
		}
		for (int32 Frame : A.SettleFrames) { TransitionFrames.Add(Frame); }
		Root->SetNumberField(TEXT("transition_frame_count"), TransitionFrames.Num());
		{
			TArray<int32> SortedTransitionFrames = TransitionFrames.Array();
			SortedTransitionFrames.Sort();
			TArray<TSharedPtr<FJsonValue>> TransitionFrameValues;
			for (int32 Frame : SortedTransitionFrames) { TransitionFrameValues.Add(LabelNum(Frame)); }
			Root->SetArrayField(TEXT("transition_frames"), TransitionFrameValues);
		}

		{
			TSharedRef<FJsonObject> V = MakeShared<FJsonObject>();
			V->SetStringField(TEXT("path"), A.Video.VideoPath);
			V->SetStringField(TEXT("frames_dir"), A.Video.FramesDir);
			V->SetArrayField(TEXT("resolution"), { LabelNum(A.Video.ResolutionW), LabelNum(A.Video.ResolutionH) });
			V->SetNumberField(TEXT("fps"), A.Video.Fps);
			V->SetNumberField(TEXT("target_fps"), A.Video.TargetFps);
			V->SetNumberField(TEXT("total_frames"), A.Video.TotalFrames);
			Root->SetObjectField(TEXT("video"), V);
		}

		TArray<TSharedPtr<FJsonValue>> Arr;
		for (const FSessionEvent& E : A.Events)
		{
			TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetStringField(TEXT("event_id"), E.EventId);
			TArray<TSharedPtr<FJsonValue>> TransitionIndices;
			TSharedRef<FJsonObject> TransitionReasons = MakeShared<FJsonObject>();
			if (const FSessionTransition* T = A.Transitions.Find(E.EventId))
			{
				TArray<int32> Sorted = T->Frames;
				Sorted.Sort();
				for (int32 Frame : Sorted) { TransitionIndices.Add(LabelNum(Frame)); }
				for (const TPair<FString, int32>& KV : T->Reasons) { TransitionReasons->SetNumberField(KV.Key, KV.Value); }
			}
			O->SetArrayField(TEXT("transition_frames"), TransitionIndices);
			O->SetObjectField(TEXT("transition_reasons"), TransitionReasons);
			O->SetStringField(TEXT("anomaly_type"), E.AnomalyType);
			O->SetStringField(TEXT("anomaly_subtype"), E.AnomalySubtype);
			if (!E.StuckMipRoute.IsEmpty()) { O->SetStringField(TEXT("stuck_mip_route"), E.StuckMipRoute); }
			if (E.bLod)
			{
				O->SetStringField(TEXT("lod_trigger"), E.LodTrigger);
				O->SetNumberField(TEXT("lod_held_lod"), E.LodHeldLod);
				O->SetStringField(TEXT("lod_event_kind"), E.LodEventKind);
				O->SetBoolField(TEXT("lod_spatial_swap_visible"), E.bLodSpatialSwapVisible);
				TArray<TSharedPtr<FJsonValue>> SwapFrames;
				TArray<TSharedPtr<FJsonValue>> Swaps;
				for (const FLodSwapRecord& W : E.LodSwaps)
				{
					SwapFrames.Add(LabelNum(W.Frame));
					TSharedRef<FJsonObject> SO = MakeShared<FJsonObject>();
					SO->SetNumberField(TEXT("frame"), W.Frame);
					SO->SetNumberField(TEXT("tick_index"), W.Tick);
					SO->SetStringField(TEXT("cause"), W.Cause);
					SO->SetStringField(TEXT("direction"), W.Direction);
					SO->SetNumberField(TEXT("from_lod"), W.FromLod);
					SO->SetNumberField(TEXT("to_lod"), W.ToLod);
					SO->SetNumberField(TEXT("screen_size"), W.ScreenSize);
					SO->SetNumberField(TEXT("distance_cm"), W.DistanceCm);
					SO->SetNumberField(TEXT("coverage_pct"), W.CoveragePct);
					SO->SetBoolField(TEXT("on_screen"), W.bOnScreen);
					SO->SetBoolField(TEXT("lod_spatial_swap_visible"), IsSpatialSwapVisible(W));
					Swaps.Add(MakeShared<FJsonValueObject>(SO));
				}
				O->SetArrayField(TEXT("lod_swap_frames"), SwapFrames);
				O->SetArrayField(TEXT("lod_swaps"), Swaps);
				O->SetNumberField(TEXT("lod_trigger_screen_size"), E.LodSwaps.Num() > 0 ? E.LodSwaps[0].ScreenSize : -1.0f);
				O->SetNumberField(TEXT("lod_trigger_distance_cm"), E.LodSwaps.Num() > 0 ? E.LodSwaps[0].DistanceCm : -1.0f);
			}

			{
				TSharedRef<FJsonObject> AF = MakeShared<FJsonObject>();
				int32 Start = 0, End = 0;
				const int32 Count = E.FrameIndices.Num();
				if (Count > 0)
				{
					Start = E.FrameIndices[0];
					End = E.FrameIndices.Last();
				}
				AF->SetNumberField(TEXT("start_frame"), Start);
				AF->SetNumberField(TEXT("end_frame"), End);
				AF->SetNumberField(TEXT("frame_count"), Count);
				AF->SetNumberField(TEXT("span_frame_count"), Count > 0 ? (End - Start + 1) : 0);
				TArray<TSharedPtr<FJsonValue>> Idx;
				for (int32 F : E.FrameIndices) { Idx.Add(LabelNum(F)); }
				AF->SetArrayField(TEXT("frame_indices"), Idx);
				O->SetObjectField(TEXT("affected_frames"), AF);
			}

			{
				TSharedRef<FJsonObject> IF = MakeShared<FJsonObject>();
				int32 Start = 0, End = 0;
				const int32 Count = E.InjectedFrameIndices.Num();
				if (Count > 0)
				{
					Start = E.InjectedFrameIndices[0];
					End = E.InjectedFrameIndices.Last();
				}
				IF->SetNumberField(TEXT("start_frame"), Start);
				IF->SetNumberField(TEXT("end_frame"), End);
				IF->SetNumberField(TEXT("frame_count"), Count);
				IF->SetNumberField(TEXT("span_frame_count"), Count > 0 ? (End - Start + 1) : 0);
				TArray<TSharedPtr<FJsonValue>> Idx;
				for (int32 F : E.InjectedFrameIndices) { Idx.Add(LabelNum(F)); }
				IF->SetArrayField(TEXT("frame_indices"), Idx);
				O->SetObjectField(TEXT("injected_frames"), IF);
			}

			O->SetStringField(TEXT("bbox_source"), E.BboxSource);
			O->SetNumberField(TEXT("observable_frame_count"), E.ObservableFrameCount);
			O->SetNumberField(TEXT("unmeasured_frame_count"), E.UnmeasuredFrameCount);
			O->SetBoolField(TEXT("observability_measured"), E.bObservabilityMeasured);
			O->SetBoolField(TEXT("manifested"), E.bManifested);
			O->SetNumberField(TEXT("coverage_ratio"), E.CoverageRatio);
			O->SetNumberField(TEXT("coverage_pct"), E.CoveragePct);

			{
				TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
				Obj->SetNumberField(TEXT("count"), E.Nodes.Num());
				Obj->SetNumberField(TEXT("primary_index"), E.PrimaryIndex);
				TArray<TSharedPtr<FJsonValue>> NodeArr;
				for (const FSessionNode& N : E.Nodes)
				{
					TSharedRef<FJsonObject> NO = MakeShared<FJsonObject>();
					NO->SetStringField(TEXT("name"), N.Name);
					NO->SetStringField(TEXT("path"), N.Path);
					NO->SetArrayField(TEXT("global_position"), LabelVec3(N.GlobalPosition.X, N.GlobalPosition.Y, N.GlobalPosition.Z));
					NO->SetStringField(TEXT("asset_name"), N.AssetName);
					NO->SetStringField(TEXT("component_class"), N.ComponentClass);
					{
						TSharedRef<FJsonObject> B = MakeShared<FJsonObject>();
						B->SetArrayField(TEXT("origin"), LabelVec3(N.BoundsOrigin.X, N.BoundsOrigin.Y, N.BoundsOrigin.Z));
						B->SetArrayField(TEXT("extent"), LabelVec3(N.BoundsExtent.X, N.BoundsExtent.Y, N.BoundsExtent.Z));
						NO->SetObjectField(TEXT("bounds"), B);
					}
					NodeArr.Add(MakeShared<FJsonValueObject>(NO));
				}
				Obj->SetArrayField(TEXT("nodes"), NodeArr);
				O->SetObjectField(TEXT("affected_objects"), Obj);
			}

			{
				TSharedRef<FJsonObject> Cam = MakeShared<FJsonObject>();
				Cam->SetStringField(TEXT("path"), E.CamPath);
				Cam->SetArrayField(TEXT("global_position"), LabelVec3(E.CamPosition.X, E.CamPosition.Y, E.CamPosition.Z));
				Cam->SetNumberField(TEXT("near"), E.CamNear);
				Cam->SetNumberField(TEXT("far"), E.CamFar);
				Cam->SetArrayField(TEXT("rotation"), LabelVec3(E.CamRotation.Pitch, E.CamRotation.Yaw, E.CamRotation.Roll));
				Cam->SetNumberField(TEXT("fov_deg"), E.CamFovDeg);
				Cam->SetNumberField(TEXT("aspect"), E.CamAspect);
				O->SetObjectField(TEXT("camera"), Cam);
			}

			{
				TSharedRef<FJsonObject> Eng = MakeShared<FJsonObject>();
				Eng->SetNumberField(TEXT("ticks_msec"), (double)E.TicksMsec);
				Eng->SetStringField(TEXT("name"), E.EngineName);
				Eng->SetStringField(TEXT("version"), E.EngineVersion);
				Eng->SetStringField(TEXT("project"), E.EngineProject);
				O->SetObjectField(TEXT("engine"), Eng);
			}

			{
				TSharedRef<FJsonObject> Mask = MakeShared<FJsonObject>();
				Mask->SetBoolField(TEXT("provided"), E.bMaskProvided);
				O->SetObjectField(TEXT("mask"), Mask);
				TSharedRef<FJsonObject> Depth = MakeShared<FJsonObject>();
				Depth->SetBoolField(TEXT("provided"), false);
				O->SetObjectField(TEXT("depth"), Depth);
			}

			Arr.Add(MakeShared<FJsonValueObject>(O));
		}
		Root->SetArrayField(TEXT("anomalies"), Arr);

		FString Out;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
		FJsonSerializer::Serialize(Root, Writer);

		IFileManager::Get().MakeDirectory(*RunDir, true);
		return FFileHelper::SaveStringToFile(Out, *FPaths::Combine(RunDir, TEXT("annotation.json")),
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}
}


static FAutoConsoleCommandWithWorldAndArgs GCaptureShotCmd(
	TEXT("IAI.Capture.Shot"),
	TEXT("Capture ONE labeled frame (PNG default) + append a JSONL label record. ")
	TEXT("Usage: IAI.Capture.Shot [outDir] [png|jpeg] [outputHeight]  (default outDir: ")
	TEXT("<ProjectSaved>/AnomalyCaptures/manual). outputHeight 0 or omitted = NATIVE; a value below the frame's ")
	TEXT("own height downscales the WRITTEN image only (width derived from the frame's aspect, both snapped even); ")
	TEXT("a value at or above it is NOT an upscale and yields native. This one-shot takes its height from the ")
	TEXT("argument alone and does NOT consult the run-level precedence chain."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args, UWorld* World)
		{
			const FString Dir = (Args.Num() > 0 && !Args[0].IsEmpty())
				? Args[0]
				: FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AnomalyCaptures"), TEXT("manual"));

			AnomalyPreview::EImageFormat Format = AnomalyPreview::EImageFormat::PNG;
			if (Args.Num() > 1 && (Args[1].Equals(TEXT("jpeg"), ESearchCase::IgnoreCase) || Args[1].Equals(TEXT("jpg"), ESearchCase::IgnoreCase)))
			{
				Format = AnomalyPreview::EImageFormat::JPEG;
			}

			const int32 TargetOutputHeight = (Args.Num() > 2 && !Args[2].IsEmpty()) ? FCString::Atoi(*Args[2]) : 0;

			FAnomalyViewInfo View;
			AnomalyViewport::GetActiveViewInfo(World, View);

			const TCHAR* Ext = (Format == AnomalyPreview::EImageFormat::PNG) ? TEXT("png") : TEXT("jpg");
			const FString ShotName = FString::Printf(TEXT("frame_%llu.%s"), GFrameCounter, Ext);

			FString ImagePath, SidecarPath;
			int32 NumLabels = 0;
			int32 NativeW = 0, NativeH = 0, WrittenW = 0, WrittenH = 0;
			bool bResampled = false;
			if (AnomalyLabel::CaptureLabeledShot(World, Dir, Format, View, ShotName, 0, FPlatformTime::Seconds(),
				TargetOutputHeight, ImagePath, SidecarPath, NumLabels, NativeW, NativeH, WrittenW, WrittenH, bResampled))
			{
				UE_LOG(LogAnomalyCapture, Log,
					TEXT("Capture.Shot: wrote '%s' - native %dx%d -> output %dx%d, resample %s (%d valid bbox ")
					TEXT("label(s)); record appended to '%s'."),
					*ImagePath, NativeW, NativeH, WrittenW, WrittenH,
					bResampled ? TEXT("YES") : TEXT("no - native"), NumLabels, *SidecarPath);
			}
			else
			{
				UE_LOG(LogAnomalyCapture, Warning, TEXT("Capture.Shot: failed (run inside a Game/PIE world with a live viewport)."));
			}
		}));

#endif
