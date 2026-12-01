#pragma once

namespace AnomalySveViewFilter
{
	struct FOwnerView
	{
		const void* Scene = nullptr;
		const void* Target = nullptr;
	};

	inline bool MatchesContext(const FOwnerView& Owner, const void* ContextScene, const void* ContextTarget)
	{
		if (Owner.Scene && ContextScene && ContextScene != Owner.Scene)
		{
			return false;
		}
		if (Owner.Target && ContextTarget && ContextTarget != Owner.Target)
		{
			return false;
		}
		return true;
	}

	inline bool MatchesFamily(const FOwnerView& Owner, const void* FamilyScene, const void* FamilyTarget)
	{
		if (Owner.Scene && FamilyScene != Owner.Scene)
		{
			return false;
		}
		if (Owner.Target && FamilyTarget != Owner.Target)
		{
			return false;
		}
		return true;
	}
}
