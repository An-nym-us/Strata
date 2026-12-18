// The API keys of a person: /api/session/apikeys.
#include "login/ApiKeys.h"
#include "server/SessionParts.h"

namespace Strata::Server::Session
{

	namespace
	{

		FJson KeyJson(const Auth::FKey& Key)
		{
			FJson Out = FJson::object();
			Out["id"] = Key.Id;
			Out["name"] = Key.Name;
			Out["create_date"] = MomentJson(Key.Created);
			Out["expiration_date"] = MomentJson(Key.Expires);
			return Out;
		}

		// A user's keys, never the keys themselves.
		FReply KeysOf(st_id Uid)
		{
			FJson Out = FJson::array();
			for (const Auth::FKey& Key : Auth::Keys(Uid))
			{
				Out.push_back(KeyJson(Key));
			}
			return Answer(Out);
		}

		FReply OwnKeys(const FAsked& Asked)
		{
			return KeysOf(Asked.Who.Uid);
		}

		FReply MakeKey(const FAsked& Asked)
		{
			const std::string Name = TextOf(Asked.Given, "name");
			if (Name.empty())
			{
				return Refuse(422, "give the key a name, to know it by later");
			}
			const std::optional<int64_t> Until = UntilOf(Asked.Given);
			if (!Until)
			{
				return Refuse(422, NoMoment);
			}
			const Auth::FKey Made = Auth::NewKey(Asked.By(), TextOf(Asked.Given, "password"), Name, *Until);
			if (const std::optional<FReply> Refused = RefusedFor(Made.Result))
			{
				return *Refused;
			}
			FJson Out = FJson::object();
			Out["id"] = Made.Id;
			Out["key"] = Made.Key; // shown this once
			return Answer(Out);
		}

		FReply RevokeKey(const FAsked& Asked)
		{
			const std::optional<st_id> Which = IdOf(Asked.Given);
			if (!Which)
			{
				return Refuse(422, "say which key: {\"id\": <number>}");
			}
			return Auth::RevokeKey(Asked.Who.Uid, *Which, Asked.bManages) ? Answer(FJson::object()) : Refuse(404, "there is no such key of yours");
		}

	} // namespace

	void AddKeyRoutes(FRoutes& Routes)
	{
		Routes["apikeys"] = {OwnKeys, MakeKey, FRoute::Session, FRoute::AnyWay};
		Routes["apikeys/of"] = {nullptr, [](const FAsked& Asked)
		{ return OfAnother(Asked, KeysOf); }};
		Routes["apikeys/revoke"] = {nullptr, RevokeKey};
	}

} // namespace Strata::Server::Session
