// Strata: who a request is for (its session cookie or API key), and the routes under
// /api/session a user logs in and out through and manages their password and API keys with.
#pragma once
#include "Strata/Server.h"
#include "login/Auth.h"

#include <string>
#include <vector>

namespace Strata::Server::Session
{
	// Who a request is for: the session cookie's user, else the API key's. No one: Uid 0. `bUse`: the person does something,
	// so their login lasts longer from here.
	Core::Auth::FWho Identify(const FHeaders& In, bool bUse = true);
	// Whether a window asked this by itself (Strata/Server.h, AskedByItself).
	bool IsAskedByItself(const FHeaders& In);
	// The key a request was sent with ("Authorization: Bearer <key>"); empty for none.
	std::string BearerOf(const FHeaders& In);
	// What follows /api/session/ in the paths there are ("" is /api/session itself).
	std::vector<std::string> Known();
	// Answers a request under /api/session. `Parts` are the pieces of its path.
	FReply Route(const std::string& Method, const std::vector<std::string>& Parts, const std::string& Body, const FHeaders& In);
	// Sends the session's cookie again where its use was just noted, so that the browser keeps it for as long as the server does.
	void Renew(FReply& Out, const Core::Auth::FWho& Who, const FHeaders& In);
	// The answer to a request nobody is logged in for (401, code login_required).
	FReply LoginFirst();
	// The answer to a request of a user who must choose a new password before anything else
	// (403, code password_change_required).
	FReply ChangeFirst();
	// The answer to a request of a user who must set up two-factor login before anything else
	// (403, code two_factor_required).
	FReply SetUpFirst();
} // namespace Strata::Server::Session
