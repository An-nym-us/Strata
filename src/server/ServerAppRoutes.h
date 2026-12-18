// HTTP routes that installed apps register themselves (ServerAppRoutes.cpp).
#pragma once

#include "login/Auth.h"
#include "server/ServerReply.h"

#include <optional>
#include <string>

namespace Strata::Server
{

	// Whether an installed app registered a route of that access whose prefix covers `Path`.
	bool HasUserAppRoute(const std::string& Path);

	// review: fable: these dispatch app routes at the server edge: public ones in the public user's environment (base's
	// user_public: published things only), user ones in the signed-in person's. The app's handler owns its checks inside it.
	std::optional<FReply> AnswerPublicAppRoute(const std::string& Method, const std::string& Path, const std::string& Body);
	std::optional<FReply> AnswerUserAppRoute(const Core::Auth::FWho& Who, const std::string& Method, const std::string& Path, const std::string& Body);

} // namespace Strata::Server
