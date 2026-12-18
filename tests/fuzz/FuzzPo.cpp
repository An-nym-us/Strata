// Fuzz target: a language's .po file taken into the texts (Core::FTranslations), then looked
// up as a screen would.
#include "Fuzz.h"

#include <basics/Texts.h>

STRATA_FUZZ_TARGET(Po)
{
	Strata::Core::FTranslations Texts;
	Texts.Add("zz_FUZZ", Input);
	Texts.Find("zz_FUZZ", "fuzz.thing", "view.Lines", "Lines");
	Texts.Find("zz_FUZZ_BE", "fuzz.thing", "view.Notes", "Notes"); // through the fallback to zz_FUZZ
}
