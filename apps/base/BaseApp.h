// The base app, which is always installed and built into the host: its models, and the countries a new database starts with.
#pragma once

#include "models/Definitions.h"

namespace Strata::Core
{
	void DefineBaseApp(FAppDef& App);
	void DefineBaseModels(FAppDef& App);         // currencies, companies, users, roles, external ids, sequences and the rest
	void MakeCountries(const Strata::FEnv& Env); // every country there is, and the states of some (models/res_country.cpp)
} // namespace Strata::Core
