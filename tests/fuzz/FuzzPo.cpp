// Fuzz target: a language's .po file taken into the texts table (Core::AddTexts), then looked
// up as a screen would. The table of the language it used is taken out again afterwards.
#include "Fuzz.h"

#include <Core.h>

#include <mutex>

STRATA_FUZZ_TARGET(Po)
{
	using namespace Strata::Core;
	FRuntime& Runtime = TheRuntime();
	struct FForget
	{ // runs on a refusal too
		FRuntime& Runtime;
		~FForget()
		{
			std::unique_lock Lock(Runtime.TextMu);
			Runtime.Texts.erase("zz_FUZZ");
		}
	} Forget{Runtime};
	AddTexts(Runtime, "zz_FUZZ", Input);
	TextFor("zz_FUZZ", "fuzz.thing", "view.Lines", "Lines");
	TextFor("zz_FUZZ_BE", "fuzz.thing", "view.Notes", "Notes"); // through the fallback to zz_FUZZ
}
