// What databases are called, and which of them a web address opens.
#pragma once

#include <string>

namespace Strata::Databases
{

	// Why a database cannot be called this; empty: it can. 1 to 63 letters, digits, dots, hyphens and underscores, the first a
	// letter or a digit (client/src/databases/database-names.js says the same).
	std::string WhyNoName(const std::string& Name);

	// The database an address opens by the setting dbfilter, as Odoo has it: "%d" stands for the first part of the host ("acme" of
	// acme.example.com; "www" does not count), "%h" for all of it. Odoo's "^%d$" means the same. Empty: none could be.
	std::string NameByAddress(const std::string& Filter, const std::string& Host);

	// Whether some address opens a database of this name by the setting: one that none does is left alone.
	bool CanBeOpened(const std::string& Filter, const std::string& Name);

	// The address that opens a database of this name, as it looks to somebody who asks at `Host`: "acme.example.com" of "acme" for
	// somebody at example.com or manage.example.com, "acme.localhost" on this computer. Empty: it cannot be told.
	std::string AddressOf(const std::string& Filter, const std::string& Name, const std::string& Host);

	// Whether two names are one to whoever types them: addresses do not know capitals.
	bool IsSameName(const std::string& Left, const std::string& Right);

} // namespace Strata::Databases
