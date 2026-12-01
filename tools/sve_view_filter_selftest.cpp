#include <cstdio>
#include <cstdlib>

#include "../Source/AnomalyCapture/Private/AnomalySveViewFilter.h"

namespace
{
	int GChecks = 0;
	int GFails = 0;

	void Check(bool bCond, const char* Name)
	{
		++GChecks;
		if (!bCond)
		{
			++GFails;
			std::printf("FAIL: %s\n", Name);
		}
	}
}

int main()
{
	using namespace AnomalySveViewFilter;
	int PieSceneObj = 1;
	int EditorSceneObj = 2;
	int PieViewportObj = 3;
	int EditorViewportObj = 4;

	const FOwnerView Owner{ &PieSceneObj, &PieViewportObj };
	const FOwnerView Unset{ nullptr, nullptr };

	Check(MatchesContext(Owner, &PieSceneObj, &PieViewportObj), "context exact match");
	Check(MatchesContext(Owner, &PieSceneObj, nullptr), "context scene-only match");
	Check(MatchesContext(Owner, nullptr, &PieViewportObj), "context viewport-only match");
	Check(MatchesContext(Owner, nullptr, nullptr), "context both-null defers to family check");
	Check(!MatchesContext(Owner, &EditorSceneObj, nullptr), "context foreign scene rejected");
	Check(!MatchesContext(Owner, nullptr, &EditorViewportObj), "context foreign viewport rejected");
	Check(!MatchesContext(Owner, &PieSceneObj, &EditorViewportObj), "context foreign viewport on same scene rejected");
	Check(!MatchesContext(Owner, &EditorSceneObj, &PieViewportObj), "context foreign scene on same viewport rejected");
	Check(MatchesContext(Unset, &EditorSceneObj, &EditorViewportObj), "context unset owner allows any");

	Check(MatchesFamily(Owner, &PieSceneObj, &PieViewportObj), "family exact match");
	Check(!MatchesFamily(Owner, &EditorSceneObj, &PieViewportObj), "family foreign scene rejected");
	Check(!MatchesFamily(Owner, &PieSceneObj, &EditorViewportObj), "family foreign render target rejected");
	Check(!MatchesFamily(Owner, &PieSceneObj, nullptr), "family null render target rejected (Gate 8 throwaway)");
	Check(!MatchesFamily(Owner, nullptr, &PieViewportObj), "family null scene rejected");
	Check(!MatchesFamily(Owner, nullptr, nullptr), "family both null rejected");
	Check(MatchesFamily(Unset, &EditorSceneObj, &EditorViewportObj), "family unset owner allows any");
	Check(MatchesFamily(Unset, nullptr, nullptr), "family unset owner allows null");

	const FOwnerView SceneOnly{ &PieSceneObj, nullptr };
	Check(MatchesFamily(SceneOnly, &PieSceneObj, &EditorViewportObj), "scene-only owner matches same scene");
	Check(!MatchesFamily(SceneOnly, &EditorSceneObj, &PieViewportObj), "scene-only owner rejects other scene");

	const FOwnerView TargetOnly{ nullptr, &PieViewportObj };
	Check(MatchesFamily(TargetOnly, &EditorSceneObj, &PieViewportObj), "target-only owner matches same target");
	Check(!MatchesFamily(TargetOnly, &PieSceneObj, &EditorViewportObj), "target-only owner rejects other target");

	std::printf("sve_view_filter_selftest: %d checks, %d failures\n", GChecks, GFails);
	return GFails == 0 ? 0 : 1;
}
