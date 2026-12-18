// The values the records that are there get for the fields an app brings, when it is installed or upgraded.
#pragma once

#include <string>

namespace Strata::Core
{

	struct FEnv;
	class FRegistry;

	// The fields with a default that an app brings to a model that was there already: the records it has get that
	// default too, as in Odoo. A field is new when the classes until now (`Before`) did not have it; where those are
	// not known (a newer library found at a start), when no record has a value in it.
	void FillDefaults(FEnv& Env, const std::string& App, const FRegistry* Before);
	// The stored computed fields of the models an app has a part in, where the records that are there need them worked
	// out: none has a value, or (`Before`, the classes until now) the field is new or had another rule. That
	// happens when they are read or the transaction ends, so after the app's migration steps, which still find the old values.
	void FillComputed(FEnv& Env, const std::string& App, const FRegistry* Before);

} // namespace Strata::Core
