// The sale app as a library Strata mounts: registers the models declared in Sale.h.
#include "Sale.h"

using namespace Strata;

STRATA_APP()
{
	App.Register<FSaleSettings, FSaleOrderLine, FSalePartner, FSaleOrder>();

	App.Service<Sale::FCounter>("sale.counter");
	App.Subscribe("partner.changed", [](FEnv Env, const FValue*, uint32_t)
	{
		Env.Service<Sale::FCounter>("sale.counter").Changes++;
	});
}
