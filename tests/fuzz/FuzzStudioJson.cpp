// Fuzz target: the bounded JSON reader used by Studio request bodies and stored page content.
#include "Fuzz.h"

#include <studio/StudioCommon.h>

using namespace Strata;

STRATA_FUZZ_TARGET(StudioJson)
{
	const Studio::FJsonRead Read = Studio::ParseJson(Input, Studio::MostContentBytes);
	if (!Read.bOk)
	{
		return;
	}
	// A successful read is dumped once too: canonical output must remain valid JSON.
	const std::string Said = Studio::DumpJson(Read.Value);
	Fuzz::Expect(!Said.empty(), "a parsed JSON value dumps to text");
}
