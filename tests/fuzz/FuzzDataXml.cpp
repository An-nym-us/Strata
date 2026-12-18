// Fuzz target: an XML data file (records, menuitem, function, delete, ref=, eval=) loaded as
// installing an app loads it, into the harness's database; undone afterwards.
#include "Fuzz.h"

#include <mounting/Apps.h>
#include <records/Environment.h>

STRATA_FUZZ_TARGET(DataXml)
{
	const Strata::Fuzz::FScope Scope;
	Strata::Core::LoadDataFile(*Strata::Core::Owner(Scope.Raw()), "fuzz", "data/fuzzed.xml", Input);
}
