// Fuzz target: a view's XML as a request may save it (checked when saved), then shown to a client.
#include "Fuzz.h"

#include <Strata/Base.h>

using namespace Strata;

STRATA_FUZZ_TARGET(View)
{
	const Fuzz::FScope Scope;
	const FEnv Env = Scope.Env();
	const FRecordset View = Base::Create(Env["ir.ui.view"], Env.Vals({{"name", "fuzzed"}, {"model", "fuzz.thing"}, {"arch", Input}}));
	Fuzz::ShowView(Env, "fuzz.thing", View.Id());
}
