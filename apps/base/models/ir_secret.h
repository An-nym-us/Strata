// Secrets an app keeps and reads again, such as the password of a mailbox: kept in a field declared Secret(), sealed here
// first. What only has to be compared (a user's own password, a token given out) is hashed instead and never kept so.
#pragma once

#include <Strata/Model.h>

namespace Strata
{

	// Not a table: the two methods are the host's (src/basics/Secrets.cpp), and nobody calls them from outside.
	struct FIrSecret : TModel<FIrSecret>
	{
		static constexpr auto _name = "ir.secret";
		static constexpr auto _description = "Sealed Secrets";
		static constexpr bool _abstract = true;

		STRATA_METHOD("_seal", Seal)
		std::string_view Seal_Implementation(std::string_view Purpose, std::string_view Text);
		STRATA_METHOD("_open", Open)
		std::string_view Open_Implementation(std::string_view Purpose, std::string_view Sealed);
	};

	namespace Base
	{
		inline TMethod<std::string_view(std::string_view, std::string_view)> SecretSeal{"_seal"};
		// A secret as it may stand in the database, and back. It opens only for the purpose it was sealed for.
		inline std::string_view SealSecret(const FEnv& Env, std::string_view Purpose, std::string_view Text)
		{
			return SecretSeal(Env["ir.secret"], Purpose, Text);
		}
		inline TMethod<std::string_view(std::string_view, std::string_view)> SecretOpen{"_open"};
		inline std::string_view OpenSecret(const FEnv& Env, std::string_view Purpose, std::string_view Sealed)
		{
			return SecretOpen(Env["ir.secret"], Purpose, Sealed);
		}
	} // namespace Base

} // namespace Strata
