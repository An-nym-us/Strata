// What the files of the base app share with each other and nobody else.
#pragma once

#include "base/BaseApp.h"
#include "records/Environment.h"

#include <string>
#include <string_view>

namespace Strata::Core
{
	// What happens when users are made, changed and deleted (models/res_users.cpp).
	void DefineUserMethods(FAppDef& App);
	// What base adds to contacts: their address as it is written, and the system's own contact kept as it is (models/res_partner.cpp).
	void DefinePartnerMethods(FAppDef& App);
	// What a language calls a country; its two letters where it has no word for it (models/res_country.cpp).
	std::string CountryIn(const std::string& Lang, std::string_view Code);
} // namespace Strata::Core
