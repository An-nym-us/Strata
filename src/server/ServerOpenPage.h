// Pages people open from an email, without logging in (apps/base/OpenPages.h).
#pragma once
#include "Strata/Server.h"

#include <string>
#include <string_view>
#include <vector>

namespace Strata::Server
{
	// Below this path are those pages; what is sent from them is a form, not JSON.
	inline constexpr std::string_view OpenPath = "/open/";

	// A page somebody opens from an email, and the answer they send from it: the only thing here that asks for no login.
	// It runs no script and loads nothing, and no other page can show it inside itself.
	FReply AnswerOpenPage(const std::string& Method, const std::vector<std::string>& Parts, const std::string& Body);
} // namespace Strata::Server
