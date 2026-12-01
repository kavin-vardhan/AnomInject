#pragma once

#include "CoreMinimal.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "Misc/EngineVersionComparison.h"

namespace AnomalyEngineCompat
{
	inline ERHIFeatureLevel::Type WorldFeatureLevel(const UWorld* World)
	{
#if UE_VERSION_OLDER_THAN(5, 3, 0)
		return World->FeatureLevel;
#else
		return World->GetFeatureLevel();
#endif
	}

	inline void UpdateTextureCachedLODBias(UTexture* Texture)
	{
#if UE_VERSION_OLDER_THAN(5, 3, 0)
		if (Texture)
		{
			Texture->UpdateCachedLODBias();
		}
#else
		(void)Texture;
#endif
	}
}
