// Fuzz target: what a Json field is given, checked and spelled one way by Core::NormalizeJson.
// What it gives back must read again as the same thing.
#include "Fuzz.h"

#include <basics/Values.h>

STRATA_FUZZ_TARGET(Json)
{
	std::string Once, Twice;
	if (Strata::Core::NormalizeJson(std::string(Input), Once))
	{
		Strata::Fuzz::Expect(Strata::Core::NormalizeJson(Once, Twice) && Twice == Once, "NormalizeJson does not take back what it gave");
	}
}
