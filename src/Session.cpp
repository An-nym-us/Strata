// Strata: who a request is for, and the routes under /api/session (log in, log out, who am
// I, change my password, my API keys). The checking itself is Auth.cpp's; this file reads
// requests and writes answers and cookies.
#include "Session.h"

#include <json.hpp>

#include "Core.h"

#include <Strata/BaseModels.h>
#include <Strata/Host.h>

#include <algorithm>
#include <optional>

namespace Strata::Server::Session
{
	namespace Auth = Core::Auth;

	namespace
	{
		using FJson = nlohmann::ordered_json;

		// The session's cookie is for /api only and is never shown to scripts; the device cookie
		// goes to the session routes alone. SameSite=Strict: no other site's page can make a
		// browser send them. No Secure flag yet: the server answers this computer only, over HTTP.
		constexpr const char* SessionCookie = "session_id";
		constexpr const char* DeviceCookie = "strata_device";
		constexpr size_t LongestSecret = 1024; // a login, password or token longer than this is not one

		std::string HeaderOf(const FHeaders& In, const char* Name)
		{
			for (const auto& [Key, Value] : In)
			{
				if (Core::Lower(Key) == Name)
				{
					return Value;
				}
			}
			return {};
		}

		// The value of one cookie of the request's Cookie header.
		std::string CookieOf(const FHeaders& In, std::string_view Name)
		{
			const std::string All = HeaderOf(In, "cookie");
			for (size_t At = 0; At < All.size();)
			{
				size_t End = All.find(';', At);
				End = End == std::string::npos ? All.size() : End;
				std::string_view Pair = std::string_view(All).substr(At, End - At);
				while (!Pair.empty() && Pair.front() == ' ')
				{
					Pair.remove_prefix(1);
				}
				if (Pair.size() > Name.size() && Pair.substr(0, Name.size()) == Name && Pair[Name.size()] == '=')
				{
					const std::string_view Value = Pair.substr(Name.size() + 1);
					return Value.size() > LongestSecret ? std::string() : std::string(Value);
				}
				At = End + 1;
			}
			return {};
		}

		std::string Cookie(const char* Name, const std::string& Value, const char* Path, int64_t Seconds)
		{
			return std::string(Name) + "=" + Value + "; Path=" + Path + "; Max-Age=" + std::to_string(Seconds) + "; HttpOnly; SameSite=Strict";
		}

		FReply Answer(const FJson& Json, int Status = 200)
		{
			FReply Out;
			Out.Status = Status;
			Out.Body = Json.dump();
			return Out;
		}

		FReply Refuse(int Status, const std::string& Message, const char* Code = nullptr)
		{
			FJson Error = FJson::object();
			Error["message"] = Message;
			if (Code)
			{
				Error["code"] = Code;
			}
			FJson Json = FJson::object();
			Json["error"] = std::move(Error);
			return Answer(Json, Status);
		}

		FReply Busy()
		{
			FReply Out = Refuse(503, "too many attempts are waiting: try again in a moment", "busy");
			Out.Headers.emplace_back("Retry-After", "1");
			return Out;
		}

		// A text field of the request's body; empty when it is missing, not text, or too long to be one.
		std::string TextOf(const FJson& In, const char* Name)
		{
			if (!In.contains(Name) || !In[Name].is_string())
			{
				return {};
			}
			const std::string& Text = In[Name].get_ref<const std::string&>();
			return Text.size() > LongestSecret ? std::string() : Text;
		}

		// The body as JSON; an empty object when it is not JSON (the routes then find nothing in it).
		FJson BodyOf(const std::string& Body)
		{
			if (Core::NestedDeeperThan(Body, 8))
			{
				return FJson::object();
			}
			FJson In = FJson::parse(Body, nullptr, false);
			return In.is_object() ? In : FJson::object();
		}

		// What a client is told about the user it works for. Read under sudo: a user may always
		// know who they are, whatever their roles let them read.
		FJson Describe(const Auth::FWho& Who)
		{
			const Host::FEnvPtr Handle = Host::NewEnvAs(Who.Uid);
			const Strata::FEnv Env(Handle.get());
			if (!Who.bKey)
			{ // a session works in the companies it kept, or in the user's own until it chooses
				Core::WorkIn(Core::Owner(Handle.get()), Who.Companies, true);
			}
			const FRecordset User = Env.User();
			FJson Out = FJson::object();
			Out["uid"] = Who.Uid;
			Out["login"] = std::string(User.Get("login").AsStr());
			Out["name"] = std::string(Base::DisplayName(User));
			const FRecordset Partner = User.Related("partner_id");
			Out["partner_id"] = Partner.IsEmpty() ? FJson() : FJson(Partner.Id());
			const FRecordset Company = User.Related("company_id");
			Out["company_id"] = Company.IsEmpty() ? FJson() : FJson(Company.Id());
			Out["company_ids"] = User.Related("company_ids").Ids();
			Out["allowed_company_ids"] = Core::WorkingIn(Core::Owner(Handle.get())); // the ones being worked in, the current one first
			FJson Names = FJson::array();                                            // for the picker: the user's companies by name, whatever their roles let them read
			const std::vector<st_id> Theirs = User.Related("company_ids").Ids();
			FJson Above = FJson::array(); // the companies theirs are branches of and that are not theirs: a name to show them under
			for (const st_id Id : Core::WithParents(Core::Owner(Handle.get()), Theirs))
			{
				const FRecordset One = Env.Sudo()["res.company"].Browse({Id});
				const FRecordset Parent = One.Related("parent_id");
				const bool bTheirs = std::find(Theirs.begin(), Theirs.end(), Id) != Theirs.end();
				(bTheirs ? Names : Above).push_back({{"id", Id}, {"name", std::string(Base::DisplayName(One))}, {"parent_id", Parent.IsEmpty() ? FJson() : FJson(Parent.Id())}});
			}
			Out["companies"] = std::move(Names);
			Out["parent_companies"] = std::move(Above);
			Out["groups"] = User.Related("group_ids").Ids();
			Out["is_admin"] = Env.HasGroup("base.group_system");
			Out["may_export"] = Env.HasGroup("base.group_allow_export");
			Out["must_change_password"] = Who.bMustChange;
			Out["multi_company"] = Env.HasGroup("base.group_multi_company"); // the switch: off, the screens show no company
			// How this person sees things: their own choice where they made one, else their company's.
			const auto Text = [](const FValue& Value)
			{ return Value.IsNull() ? FJson() : FJson(std::string(Value.AsStr())); };
			FJson Shows = FJson::object();
			Shows["theme"] = Text(Env.Setting("theme"));
			Shows["tz"] = Text(Env.Setting("tz"));
			for (const char* Format : {"date_format", "time_format", "number_format"})
			{
				const FValue Own = Env.Setting(std::string("own_") + Format);
				Shows[Format] = Text(Own.IsNull() ? Env.Setting(Format) : Own);
			}
			Shows["password_minlength"] = std::max<int64_t>(Auth::MinPassword, Env.Setting("password_minlength").AsInt());
			Out["settings"] = std::move(Shows);
			return Out;
		}

		// The record a request names with {"id": <number>}.
		std::optional<st_id> IdOf(const FJson& Given)
		{
			return Given.contains("id") && Given["id"].is_number_integer() ? std::optional<st_id>(Given["id"].get<st_id>()) : std::nullopt;
		}

		FJson KeyJson(const Auth::FKey& Key)
		{
			FJson Out = FJson::object();
			Out["id"] = Key.Id;
			Out["name"] = Key.Name;
			Out["create_date"] = Key.Created ? FJson(FDatetimeValue{Key.Created}.ToString()) : FJson();
			Out["expiration_date"] = Key.Expires ? FJson(FDatetimeValue{Key.Expires}.ToString()) : FJson();
			return Out;
		}
	} // namespace

	Auth::FWho Identify(const FHeaders& In)
	{
		const std::string Token = CookieOf(In, SessionCookie);
		if (!Token.empty())
		{
			return Auth::BySession(Token);
		}
		const std::string Given = HeaderOf(In, "authorization");
		if (Core::Lower(Given.substr(0, 7)) == "bearer " &&
		    Given.size() < LongestSecret) // untested: a longer one is no key either; this only saves hashing it
		{
			return Auth::ByKey(std::string_view(Given).substr(7));
		}
		return {};
	}

	void Renew(FReply& Out, const Auth::FWho& Who, const FHeaders& In)
	{
		if (Who.bNoted)
		{
			Out.Headers.emplace_back("Set-Cookie", Cookie(SessionCookie, CookieOf(In, SessionCookie), "/api", Auth::SessionLife()));
		}
	}

	FReply LoginFirst()
	{
		return Refuse(401, "log in first: POST /api/session/login with a login and a password, or send an API key as 'Authorization: Bearer <key>'", "login_required");
	}

	FReply ChangeFirst()
	{
		return Refuse(403, "choose a new password first: POST /api/session/password with {\"new\": ...}", "password_change_required");
	}

	const std::vector<std::string>& Known()
	{
		static const std::vector<std::string> Names{"", "login", "logout", "password", "password/give", "companies", "apikeys", "apikeys/of", "apikeys/revoke"};
		return Names;
	}

	FReply Route(const std::string& Method, const std::vector<std::string>& Parts, const std::string& Body, const FHeaders& In)
	{
		const bool bGet = Method == "GET", bPost = Method == "POST";
		const std::string What = Parts.size() == 2 ? "" : Parts.size() == 3 ? Parts[2]
		                                              : Parts.size() == 4   ? Parts[2] + "/" + Parts[3]
		                                                                    : "?";
		const bool bReads = What.empty() || What == "apikeys";
		if (std::find(Known().begin(), Known().end(), What) == Known().end())
		{
			return Refuse(404, "under /api/session there are login, logout, password, password/give, companies, apikeys, apikeys/of and apikeys/revoke");
		}
		if (!bPost && !(bGet && bReads))
		{
			return Refuse(405, bReads ? "use GET or POST" : "use POST");
		}
		const FJson Given = bPost ? BodyOf(Body) : FJson::object();

		if (What == "login")
		{
			const Auth::FLogin Made = Auth::Login(TextOf(Given, "login"), TextOf(Given, "password"), CookieOf(In, DeviceCookie));
			if (Made.Result == Auth::EResult::Busy)
			{
				return Busy();
			}
			if (Made.Result != Auth::EResult::Ok)
			{
				return Refuse(401, "Wrong login or password", "wrong_login");
			}
			FReply Out = Answer(Describe(Made.Who));
			Out.Headers.emplace_back("Set-Cookie", Cookie(SessionCookie, Made.Token, "/api", Auth::SessionLife()));
			Out.Headers.emplace_back("Set-Cookie", Cookie(DeviceCookie, Made.Device, "/api/session", Auth::DeviceSeconds));
			return Out;
		}
		if (What == "logout")
		{
			Auth::Logout(CookieOf(In, SessionCookie));
			FReply Out = Answer(FJson::object());
			Out.Headers.emplace_back("Set-Cookie", Cookie(SessionCookie, "", "/api", 0));
			return Out;
		}

		const Auth::FWho Who = Identify(In);
		if (!Who.Uid)
		{
			return LoginFirst();
		}
		if (What.empty())
		{
			FReply Out = Answer(Describe(Who));
			Renew(Out, Who, In);
			return Out;
		}
		if (Who.bMustChange && What != "password")
		{ // one gate for every route here, so a new one cannot be forgotten
			return ChangeFirst();
		}
		if (bGet)
		{ // the user's own keys, never the keys themselves
			FJson Out = FJson::array();
			for (const Auth::FKey& Key : Auth::Keys(Who.Uid))
			{
				Out.push_back(KeyJson(Key));
			}
			return Answer(Out);
		}
		if (What == "companies")
		{ // which of their companies the person works in from now on, the current one first: kept with the session
			if (Who.bKey)
			{
				return Refuse(403, "a request with an API key says its companies itself: {\"context\": {\"allowed_company_ids\": [...]}}", "session_required");
			}
			const bool bList = Given.contains("ids") && Given["ids"].is_array() && !Given["ids"].empty() &&
			                   std::all_of(Given["ids"].begin(), Given["ids"].end(), [](const FJson& One)
			{ return One.is_number_integer(); });
			if (!bList)
			{
				return Refuse(422, "say which: {\"ids\": [<a company's id>, ...]}, the one to work in first");
			}
			const Host::FEnvPtr Handle = Host::NewEnvAs(Who.Uid);
			try
			{
				Core::WorkIn(Core::Owner(Handle.get()), Given["ids"].get<std::vector<st_id>>());
			}
			catch (const FAccessError& Error)
			{ // a company that is not theirs, or that does not exist: the same words
				return Refuse(403, Error.what());
			}
			Auth::FWho Now = Who;
			Now.Companies = Core::Owner(Handle.get())->Working;
			Auth::KeepCompanies(CookieOf(In, SessionCookie), Now.Companies);
			return Answer(Describe(Now));
		}
		if (Who.bKey)
		{ // a key that leaked cannot make itself permanent: it changes no password and makes no key
			return Refuse(403, "an API key cannot change the password or the keys: log in with the password", "session_required");
		}
		if (What == "password")
		{
			const Auth::FChange Changed = Who.bMustChange ? Auth::ChooseFirstPassword(Who.Uid, TextOf(Given, "new")) : Auth::ChangePassword(Who.Uid, TextOf(Given, "old"), TextOf(Given, "new"));
			switch (Changed.Result)
			{
				case Auth::EResult::Busy:
					return Busy();
				case Auth::EResult::Wrong:
					return Refuse(422, "the old password is wrong", "wrong_password");
				case Auth::EResult::Refused:
					return Refuse(422, Changed.Why, "weak_password");
				case Auth::EResult::Ok:
					break;
			}
			Auth::FWho Now = Who;
			Now.bMustChange = false;
			Auth::KeepCompanies(Changed.Token, Who.Companies); // the session goes on where it was, under its new token
			FReply Out = Answer(Describe(Now));
			Out.Headers.emplace_back("Set-Cookie", Cookie(SessionCookie, Changed.Token, "/api", Auth::SessionLife()));
			return Out;
		}
		const bool bManages = Strata::FEnv(Host::NewEnvAs(Who.Uid).get()).HasGroup("base.group_erp_manager"); // nothing stays open while a wrong password is waited out
		if (What == "password/give")
		{ // a first password for a new user, or a new one for someone who forgot theirs
			if (!bManages)
			{
				return Refuse(403, "only someone who manages users (Access Rights) gives another user a password");
			}
			const std::optional<st_id> Whose = IdOf(Given);
			if (!Whose)
			{
				return Refuse(422, "say whose: {\"id\": <the user's id>, \"new\": ..., \"password\": <your own>}");
			}
			// With no "new" the server makes the password up and says it this once, to pass on; the
			// user has to choose their own at the next login either way.
			const bool bMade = !Given.contains("new");
			const std::string New = bMade ? Auth::MadeUpPassword() : TextOf(Given, "new");
			const Auth::FChange Done = Auth::GivePassword(Who.Uid, TextOf(Given, "password"), *Whose, New);
			switch (Done.Result)
			{
				case Auth::EResult::Busy:
					return Busy();
				case Auth::EResult::Wrong:
					return Refuse(422, "your own password is wrong", "wrong_password");
				case Auth::EResult::Refused:
					return Refuse(422, Done.Why, "weak_password");
				case Auth::EResult::Ok:
					break;
			}
			FJson Out = FJson::object();
			if (bMade)
			{
				Out["password"] = New;
			}
			return Answer(Out);
		}
		if (What == "apikeys/of")
		{ // another user's keys, never the keys themselves: whoever may take them away may see which there are
			if (!bManages)
			{
				return Refuse(403, "only someone who manages users (Access Rights) sees another user's keys");
			}
			const std::optional<st_id> Whose = IdOf(Given);
			if (!Whose)
			{
				return Refuse(422, "say whose: {\"id\": <the user's id>}");
			}
			FJson Out = FJson::array();
			for (const Auth::FKey& Key : Auth::Keys(*Whose))
			{
				Out.push_back(KeyJson(Key));
			}
			return Answer(Out);
		}
		if (What == "apikeys")
		{
			const std::string Name = TextOf(Given, "name");
			if (Name.empty())
			{
				return Refuse(422, "give the key a name, to know it by later");
			}
			FDatetimeValue Expires{0};
			const std::string Until = TextOf(Given, "expiration");
			// untested: whether a key that expires this very microsecond is made; it is no one's either way
			if (!Until.empty() && (!FDatetimeValue::Parse(Until, Expires) || Expires.Micros < FDatetimeValue::Now().Micros))
			{
				return Refuse(422, "'expiration' is a date and time still to come, as 2027-01-31 00:00:00");
			}
			const Auth::FKey Made = Auth::NewKey(Who.Uid, TextOf(Given, "password"), Name, Expires.Micros);
			if (Made.Result == Auth::EResult::Busy)
			{
				return Busy();
			}
			if (Made.Result != Auth::EResult::Ok)
			{
				return Refuse(422, "the password is wrong", "wrong_password");
			}
			FJson Out = FJson::object();
			Out["id"] = Made.Id;
			Out["key"] = Made.Key; // shown this once
			return Answer(Out);
		}
		// apikeys/revoke
		const std::optional<st_id> Which = IdOf(Given);
		if (!Which)
		{
			return Refuse(422, "say which key: {\"id\": <number>}");
		}
		if (!Auth::RevokeKey(Who.Uid, *Which, bManages))
		{
			return Refuse(404, "there is no such key of yours");
		}
		return Answer(FJson::object());
	}
} // namespace Strata::Server::Session
