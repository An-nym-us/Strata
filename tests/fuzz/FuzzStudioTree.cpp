// Fuzz target: the generic Studio tree validator with the website block types registered.
#include "Fuzz.h"

#include <studio/StudioBlocks.h>
#include <website/WebsiteBlocks.h>

using namespace Strata;

STRATA_FUZZ_TARGET(StudioTree)
{
	const Studio::FJsonRead Read = Studio::ParseJson(Input, Studio::MostTreeBytes);
	if (!Read.bOk)
	{
		return;
	}
	Studio::FBlockRegistry Registry;
	Website::RegisterSiteBlocks(Registry);
	const Studio::FJson& Tree = Read.Value.is_object() && Read.Value.contains("tree") ? Read.Value["tree"] : Read.Value;
	const Studio::FValidation Checked = Registry.ValidateTree("site.page", Tree, {});
	if (!Checked.bOk)
	{
		Fuzz::Expect(!Checked.Code.empty() && !Checked.Path.empty(), "a refusal names a stable code and a safe path");
	}
}
