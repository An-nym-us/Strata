// The standard models that are part of the built-in "base" app.
#include "Core.h"

#include "Strata/BaseModels.h"

namespace Strata::Core
{

	void DefineBaseModels(FAppDef& App)
	{
		Strata::FApp Sdk(reinterpret_cast<st_appdef*>(&App));
		Sdk.Register<FResCurrency, FResCurrencyRate, FResCompany>();
	}

} // namespace Strata::Core
