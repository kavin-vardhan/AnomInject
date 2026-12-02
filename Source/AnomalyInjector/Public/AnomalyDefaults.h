#pragma once

#include "CoreMinimal.h"

namespace AnomalyDefaults
{
	inline constexpr int32 BlinkingHalfPeriodCompiled = 3;
	inline constexpr int32 LodPoppingHalfPeriodCompiled = 8;
	inline constexpr int32 HalfPeriodMin = 1;
	inline constexpr int32 HalfPeriodMax = 600;

	ANOMALYINJECTOR_API FString DescribeBlinkingHalfPeriod();
	ANOMALYINJECTOR_API FString DescribeLodPoppingHalfPeriod();

	ANOMALYINJECTOR_API int32 GetHalfPeriodFrames(const TCHAR* IniKey, int32 CompiledDefault,
		int32 MinFrames, int32 MaxFrames, const TCHAR* AnomalyName);

	ANOMALYINJECTOR_API FString Describe(const TCHAR* IniKey, int32 CompiledDefault,
		int32 MinFrames, int32 MaxFrames, const TCHAR* AnomalyName);

	ANOMALYINJECTOR_API const TCHAR* BlinkingHalfPeriodKey();
	ANOMALYINJECTOR_API const TCHAR* LodPoppingHalfPeriodKey();
	ANOMALYINJECTOR_API const TCHAR* SectionName();

	ANOMALYINJECTOR_API bool SetConsoleOverride(const TCHAR* IniKey, int32 Frames,
		int32 MinFrames, int32 MaxFrames, const TCHAR* AnomalyName);
	ANOMALYINJECTOR_API void ClearConsoleOverride(const TCHAR* IniKey);

	ANOMALYINJECTOR_API const TCHAR* ExcludedTargetPatternsKey();
	ANOMALYINJECTOR_API const TArray<FString>& GetExcludedTargetPatterns();
	ANOMALYINJECTOR_API FString DescribeExcludedTargetPatterns();
	ANOMALYINJECTOR_API void SetExcludedTargetPatternsOverride(const TArray<FString>& Patterns);
	ANOMALYINJECTOR_API void ClearExcludedTargetPatternsOverride();
	ANOMALYINJECTOR_API FString ExcludedTargetPatternsSource();

	ANOMALYINJECTOR_API const TCHAR* TerrainPatternsKey();
	ANOMALYINJECTOR_API const TArray<FString>& GetTerrainPatterns();
	ANOMALYINJECTOR_API FString DescribeTerrainPatterns();
	ANOMALYINJECTOR_API void SetTerrainPatternsOverride(const TArray<FString>& Patterns);
	ANOMALYINJECTOR_API void ClearTerrainPatternsOverride();
	ANOMALYINJECTOR_API FString TerrainPatternsSource();

	inline constexpr float LodPoppingMaxDistanceCompiled = 200.0f;
	inline constexpr float MaxDistanceMin = 0.0f;
	inline constexpr float MaxDistanceMax = 1000000.0f;

	ANOMALYINJECTOR_API const TCHAR* LodPoppingMaxDistanceKey();
	ANOMALYINJECTOR_API float GetLodPoppingMaxDistanceCm();
	ANOMALYINJECTOR_API FString DescribeLodPoppingMaxDistance();
	ANOMALYINJECTOR_API bool SetLodPoppingMaxDistanceOverride(float Cm);
	ANOMALYINJECTOR_API void ClearLodPoppingMaxDistanceOverride();

	inline constexpr float LodPoppingMinCoverageCompiled = 7.0f;
	inline constexpr float MinCoverageMin = 0.0f;
	inline constexpr float MinCoverageMax = 100.0f;

	ANOMALYINJECTOR_API const TCHAR* LodPoppingMinCoverageKey();
	ANOMALYINJECTOR_API float GetLodPoppingMinCoveragePct();
	ANOMALYINJECTOR_API FString DescribeLodPoppingMinCoverage();
	ANOMALYINJECTOR_API bool SetLodPoppingMinCoverageOverride(float Pct);
	ANOMALYINJECTOR_API void ClearLodPoppingMinCoverageOverride();

	inline constexpr bool LodPoppingRequireHighestLodCompiled = true;

	ANOMALYINJECTOR_API const TCHAR* LodPoppingRequireHighestLodKey();
	ANOMALYINJECTOR_API bool GetLodPoppingRequireHighestLod();
	ANOMALYINJECTOR_API FString DescribeLodPoppingRequireHighestLod();
	ANOMALYINJECTOR_API void SetLodPoppingRequireHighestLodOverride(bool bRequire);
	ANOMALYINJECTOR_API void ClearLodPoppingRequireHighestLodOverride();

	inline constexpr bool LodAllowSkeletalCompiled = false;

	ANOMALYINJECTOR_API const TCHAR* LodAllowSkeletalKey();
	ANOMALYINJECTOR_API bool GetLodAllowSkeletal();
	ANOMALYINJECTOR_API FString DescribeLodAllowSkeletal();
	ANOMALYINJECTOR_API void SetLodAllowSkeletalOverride(bool bAllow);
	ANOMALYINJECTOR_API void ClearLodAllowSkeletalOverride();
	ANOMALYINJECTOR_API void LatchLodAllowSkeletalForRun();
	ANOMALYINJECTOR_API void ReleaseLodAllowSkeletalLatch();

	enum class ELodTriggerSetting : uint8
	{
		ArmTimeoutFrames = 0,
		HoldCapFrames = 1,
		EntryFrames = 2,
		DownPop = 3,
		MinYawRate = 4,
		NaturalMode = 5,
		HoldFrames = 6,
		MinDistCm = 7,
		MaxDistCm = 8,
		PreLockMinDistCm = 9,
		PreLockMaxDistCm = 10,
		CooldownFrames = 11,
		MinRadiusCm = 12,
		TriangleRatio = 13,
		MaxBoxPct = 14,
		CensusMaxAgeFrames = 15,
		CensusReachCm = 16,
		LabelMinPx = 17,
		AllowVisibleDrop = 18,
		Num = 19
	};

	ANOMALYINJECTOR_API const TCHAR* LodTriggerSettingKey(ELodTriggerSetting Setting);
	ANOMALYINJECTOR_API const TCHAR* LodTriggerSettingConsole(ELodTriggerSetting Setting);
	ANOMALYINJECTOR_API int32 GetLodTriggerSetting(ELodTriggerSetting Setting);
	ANOMALYINJECTOR_API FString DescribeLodTriggerSettings();
	ANOMALYINJECTOR_API bool SetLodTriggerSettingOverride(ELodTriggerSetting Setting, int32 Value);
	ANOMALYINJECTOR_API void ClearLodTriggerSettingOverride(ELodTriggerSetting Setting);
	ANOMALYINJECTOR_API const TCHAR* LodMinCensusPctKey();
	ANOMALYINJECTOR_API float GetLodMinCensusPct();
	ANOMALYINJECTOR_API FString DescribeLodMinCensusPct();
	ANOMALYINJECTOR_API bool SetLodMinCensusPctOverride(float Pct);
	ANOMALYINJECTOR_API void ClearLodMinCensusPctOverride();

	inline constexpr bool AllowTranslucentOnlyTargetsCompiled = false;

	ANOMALYINJECTOR_API const TCHAR* AllowTranslucentOnlyTargetsKey();
	ANOMALYINJECTOR_API bool GetAllowTranslucentOnlyTargets();
	ANOMALYINJECTOR_API FString DescribeAllowTranslucentOnlyTargets();
	ANOMALYINJECTOR_API void SetAllowTranslucentOnlyTargetsOverride(bool bAllow);
	ANOMALYINJECTOR_API void ClearAllowTranslucentOnlyTargetsOverride();

	inline constexpr bool AllowNaniteTargetsCompiled = false;

	ANOMALYINJECTOR_API const TCHAR* AllowNaniteTargetsKey();
	ANOMALYINJECTOR_API bool GetAllowNaniteTargets();
	ANOMALYINJECTOR_API FString DescribeAllowNaniteTargets();
	ANOMALYINJECTOR_API void SetAllowNaniteTargetsOverride(bool bAllow);
	ANOMALYINJECTOR_API void ClearAllowNaniteTargetsOverride();

	inline constexpr int32 StuckMipLevelsCompiled = -1;
	inline constexpr int32 StuckMipLevelsMin = -1;
	inline constexpr int32 StuckMipLevelsMax = 15;

	ANOMALYINJECTOR_API const TCHAR* StuckMipLevelsKey();
	ANOMALYINJECTOR_API int32 GetStuckMipLevels();
	ANOMALYINJECTOR_API FString DescribeStuckMipLevels();
	ANOMALYINJECTOR_API bool SetStuckMipLevelsOverride(int32 Levels);
	ANOMALYINJECTOR_API void ClearStuckMipLevelsOverride();

	inline constexpr int32 StuckMipMaxCoAffectedCompiled = 0;
	inline constexpr int32 StuckMipMaxCoAffectedMin = 0;
	inline constexpr int32 StuckMipMaxCoAffectedMax = 4096;

	ANOMALYINJECTOR_API const TCHAR* StuckMipMaxCoAffectedKey();
	ANOMALYINJECTOR_API int32 GetStuckMipMaxCoAffected();
	ANOMALYINJECTOR_API FString DescribeStuckMipMaxCoAffected();
	ANOMALYINJECTOR_API bool SetStuckMipMaxCoAffectedOverride(int32 Max);
	ANOMALYINJECTOR_API void ClearStuckMipMaxCoAffectedOverride();

	inline constexpr int32 StuckMipRestoreTimeoutCompiled = 120;
	inline constexpr int32 StuckMipRestoreTimeoutMin = 1;
	inline constexpr int32 StuckMipRestoreTimeoutMax = 100000;

	ANOMALYINJECTOR_API const TCHAR* StuckMipRestoreTimeoutKey();
	ANOMALYINJECTOR_API int32 GetStuckMipRestoreTimeout();
	ANOMALYINJECTOR_API FString DescribeStuckMipRestoreTimeout();
	ANOMALYINJECTOR_API bool SetStuckMipRestoreTimeoutOverride(int32 Frames);
	ANOMALYINJECTOR_API void ClearStuckMipRestoreTimeoutOverride();

	inline constexpr float StuckMipMinTexelRatioCompiled = 8.0f;
	inline constexpr float StuckMipMinTexelRatioMin = 0.0f;
	inline constexpr float StuckMipMinTexelRatioMax = 4096.0f;

	inline constexpr int32 StuckMipMinResidentMips = 4;

	ANOMALYINJECTOR_API const TCHAR* StuckMipMinTexelRatioKey();
	ANOMALYINJECTOR_API float GetStuckMipMinTexelRatio();
	ANOMALYINJECTOR_API FString DescribeStuckMipMinTexelRatio();
	ANOMALYINJECTOR_API bool SetStuckMipMinTexelRatioOverride(float Ratio);
	ANOMALYINJECTOR_API void ClearStuckMipMinTexelRatioOverride();

	inline constexpr float CameraClippingTriggerRadiusCompiled = 200.0f;
	inline constexpr float TriggerRadiusMin = 1.0f;
	inline constexpr float TriggerRadiusMax = 1000000.0f;

	ANOMALYINJECTOR_API const TCHAR* CameraClippingTriggerRadiusKey();
	ANOMALYINJECTOR_API float GetCameraClippingTriggerRadiusCm();
	ANOMALYINJECTOR_API FString DescribeCameraClippingTriggerRadius();
	ANOMALYINJECTOR_API bool SetCameraClippingTriggerRadiusOverride(float Cm);
	ANOMALYINJECTOR_API void ClearCameraClippingTriggerRadiusOverride();
	ANOMALYINJECTOR_API const TCHAR* BlinkTerrainCeilingKey();
	ANOMALYINJECTOR_API float GetBlinkTerrainCeilingPct();
	ANOMALYINJECTOR_API FString DescribeBlinkTerrainCeiling();
	ANOMALYINJECTOR_API bool SetBlinkTerrainCeilingOverride(float Pct);
	ANOMALYINJECTOR_API void ClearBlinkTerrainCeilingOverride();
	ANOMALYINJECTOR_API const TCHAR* DefaultCaptureOutputDirKey();
	ANOMALYINJECTOR_API FString GetDefaultCaptureOutputDir();
	ANOMALYINJECTOR_API FString DescribeDefaultCaptureOutputDir();
	ANOMALYINJECTOR_API void SetDefaultCaptureOutputDirOverride(const FString& Dir);
	ANOMALYINJECTOR_API void ClearDefaultCaptureOutputDirOverride();
	ANOMALYINJECTOR_API const TCHAR* DisabledAnomaliesKey();
	ANOMALYINJECTOR_API const TArray<FName>& GetDisabledAnomalies();
	ANOMALYINJECTOR_API bool IsAnomalyDisabled(FName Id);
	ANOMALYINJECTOR_API FString DescribeDisabledAnomalies();
}
