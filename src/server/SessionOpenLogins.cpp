// Where a person is logged in, and ending a login elsewhere: /api/session/logins.
#include "login/Sessions.h"
#include "server/SessionParts.h"

#include <Strata/Sdk.h>

namespace Strata::Server::Session
{

	namespace
	{

		// Where a user is logged in. Never the tokens: the server keeps only what checks them.
		FReply LoginsOf(st_id Uid, const std::string& Token)
		{
			FJson Out = FJson::array();
			for (const Auth::FOpenLogin& One : Auth::OpenLogins(Uid, Token))
			{
				Out.push_back({{"id", One.Id}, {"browser", One.Browser}, {"system", One.System}, {"address", One.Address}, {"begun", FDatetimeValue{One.Begun}.ToString()}, {"last_seen", FDatetimeValue{One.Seen}.ToString()}, {"this", One.bThis}, {"trusted", MomentJson(One.Trusted)}, {"ended", One.bEnded}});
			}
			return Answer(Out);
		}

		FReply OwnLogins(const FAsked& Asked)
		{
			return LoginsOf(Asked.Who.Uid, Asked.Token());
		}

		FReply EndLogin(const FAsked& Asked)
		{
			if (Asked.Given.value("others", FJson()) == true)
			{
				return Answer({{"ended", Auth::EndOtherLogins(Asked.Who.Uid, Asked.Token())}});
			}
			const std::optional<st_id> Which = IdOf(Asked.Given);
			if (!Which)
			{
				return Refuse(422, "say which login: {\"id\": <number>}, or {\"others\": true} for every one but this");
			}
			return Auth::EndLogin(Asked.Who.Uid, *Which, Asked.bManages) ? Answer(FJson::object()) : Refuse(404, "there is no such login of yours");
		}

	} // namespace

	void AddOpenLoginRoutes(FRoutes& Routes)
	{
		Routes["logins"] = {OwnLogins, nullptr};
		Routes["logins/of"] = {nullptr, [](const FAsked& Asked)
		{ return OfAnother(Asked, [&](st_id Uid)
		  { return LoginsOf(Uid, Asked.Token()); }); }};
		Routes["logins/end"] = {nullptr, EndLogin};
	}

} // namespace Strata::Server::Session
