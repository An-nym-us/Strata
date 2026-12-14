// Strata: who a request is for, and the routes under /api/session (log in, log out, who am
// I, change my password, my API keys). The checking itself is Auth.cpp's; this file reads
// requests and writes answers and cookies.
#include "Session.h"

#include <json.hpp>

#include "Agents.h"
#include "Core.h"
#include "Crypto.h"
#include "Passkeys.h"
#include "TwoFactor.h"

#include <Strata/BaseModels.h>
#include <Strata/Host.h>

#include <algorithm>
#include <functional>
#include <map>
#include <optional>

namespace Strata::Server::Session
{
	namespace Auth = Core::Auth;

	namespace
	{
		using FJson = nlohmann::ordered_json;

		// The session's cookie is for /api only and is never shown to scripts; the device cookie
		// goes to the session routes alone. SameSite=Strict: no other site's page can make a
		// browser send them.
		// Over an encrypted connection their names say so ("__Secure-session_id"): a browser takes such a cookie from
		// an encrypted page only, so a page that only pretends to be this server cannot plant one.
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

		bool IsEncrypted(const FHeaders& In)
		{
			return HeaderOf(In, "encrypted-connection") == "1";
		}

		// Whether the request was made on the computer the server runs on.
		bool IsFromHere(const FHeaders& In)
		{
			const std::string From = HeaderOf(In, "remote-address");
			return From.empty() || From == "::1" || From.rfind("127.", 0) == 0 || From.rfind("::ffff:127.", 0) == 0;
		}

		std::string CookieName(const FHeaders& In, const char* Name)
		{
			return (IsEncrypted(In) ? "__Secure-" : "") + std::string(Name);
		}

		// The value of one of the server's cookies in the request's Cookie header.
		std::string CookieOf(const FHeaders& In, const char* Wanted)
		{
			const std::string All = HeaderOf(In, "cookie"), Name = CookieName(In, Wanted);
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

		std::string Cookie(const FHeaders& In, const char* Name, const std::string& Value, const char* Path, int64_t Seconds)
		{
			return CookieName(In, Name) + "=" + Value + "; Path=" + Path + "; Max-Age=" + std::to_string(Seconds) + "; HttpOnly; SameSite=Strict" + (IsEncrypted(In) ? "; Secure" : "");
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
		std::string TextOf(const FJson& In, const char* Name, size_t Longest = LongestSecret)
		{
			if (!In.contains(Name) || !In[Name].is_string())
			{
				return {};
			}
			const std::string& Text = In[Name].get_ref<const std::string&>();
			return Text.size() > Longest ? std::string() : Text;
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
			Out["must_set_up_two_factor"] = Who.bMustSetUp;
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

		// Keeps with a login what its request says of where it was made, for its owner to know it by.
		void NoteWhere(const std::string& Token, const FHeaders& In)
		{
			Auth::NoteWhere(Token, HeaderOf(In, "user-agent"), HeaderOf(In, "remote-address"));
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
		const std::string Key = BearerOf(In);
		return Key.empty() ? Auth::FWho() : Auth::ByKey(Key);
	}

	std::string BearerOf(const FHeaders& In)
	{
		const std::string Given = HeaderOf(In, "authorization");
		const bool bShort = Given.size() < LongestSecret; // untested: a longer one is no key either; this only saves hashing it
		return bShort && Core::Lower(Given.substr(0, 7)) == "bearer " ? Given.substr(7) : std::string();
	}

	void Renew(FReply& Out, const Auth::FWho& Who, const FHeaders& In)
	{
		if (Who.bNoted)
		{
			NoteWhere(CookieOf(In, SessionCookie), In); // a login that moved elsewhere shows where it is used now
			Out.Headers.emplace_back("Set-Cookie", Cookie(In, SessionCookie, CookieOf(In, SessionCookie), "/api", Auth::SessionLife(Who.Uid)));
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

	FReply SetUpFirst()
	{
		return Refuse(403, "set up two-factor login first: POST /api/session/twofactor/begin with {\"password\": ...}", "two_factor_required");
	}

	namespace
	{
		// A request to one of the routes: who it is for, what was sent with it, and whether they manage users.
		struct FAsked
		{
			Auth::FWho Who;
			FJson Given;
			const FHeaders& In;
			bool bManages = false;

			std::string Token() const
			{
				return CookieOf(In, SessionCookie);
			}
			// Who gives their own password with it. `bAsManager`: it is for whoever manages users.
			Auth::FAsker By(bool bAsManager = false) const
			{
				return {Who.Uid, Token(), bAsManager};
			}
		};

		// The answer to a login that went well: who they are, and the cookies that say so from now on.
		FReply LetIn(const Auth::FLogin& Made, const FAsked& Asked)
		{
			NoteWhere(Made.Token, Asked.In);
			FReply Out = Answer(Describe(Made.Who));
			Out.Headers.emplace_back("Set-Cookie", Cookie(Asked.In, SessionCookie, Made.Token, "/api", Auth::SessionLife(Made.Who.Uid)));
			Out.Headers.emplace_back("Set-Cookie", Cookie(Asked.In, DeviceCookie, Made.Device, "/api/session", Auth::DeviceSeconds));
			return Out;
		}

		FReply LogIn(const FAsked& Asked)
		{
			const Auth::FLogin Made = Auth::Login({TextOf(Asked.Given, "login"), TextOf(Asked.Given, "password"), CookieOf(Asked.In, DeviceCookie), TextOf(Asked.Given, "code"), Asked.Given.value("trust", FJson()) == true});
			switch (Made.Result)
			{
				case Auth::EResult::Busy:
					return Busy();
				case Auth::EResult::CodeNeeded:
					return Refuse(401, "say the code your phone shows as well: {\"code\": ...}", "code_required");
				case Auth::EResult::CodeWrong:
					return Refuse(401, "Wrong code", "wrong_code");
				case Auth::EResult::CodeLocked:
					return Refuse(429, "too many wrong codes: try again later, at most in an hour", "code_locked");
				case Auth::EResult::Wrong:
				case Auth::EResult::Refused:
				case Auth::EResult::BeginAgain:
				case Auth::EResult::LoggedOut:
				case Auth::EResult::NotAllowed:
					return Refuse(401, "Wrong login or password", "wrong_login");
				case Auth::EResult::Ok:
					break;
			}
			// untested (without "Made.Who.bMustChange"): no other password is as short
			if (Made.Who.bMustChange && TextOf(Asked.Given, "password").size() < Auth::MinPassword && !IsFromHere(Asked.In))
			{ // the password a new database begins with, which everybody knows: no other could be so short
				Auth::Logout(Made.Token);
				return Refuse(403, "this password is the one every new database begins with: change it on the server's own computer first", "first_password");
			}
			return LetIn(Made, Asked);
		}

		FReply LogOut(const FAsked& Asked)
		{
			Auth::Logout(Asked.Token());
			FReply Out = Answer(FJson::object());
			Out.Headers.emplace_back("Set-Cookie", Cookie(Asked.In, SessionCookie, "", "/api", 0));
			return Out;
		}

		FReply WhoAmI(const FAsked& Asked)
		{
			FReply Out = Answer(Describe(Asked.Who));
			Renew(Out, Asked.Who, Asked.In);
			return Out;
		}

		// Which of their companies the person works in from now on, the current one first: kept with the session.
		FReply ChooseCompanies(const FAsked& Asked)
		{
			if (Asked.Who.bKey)
			{
				return Refuse(403, "a request with an API key says its companies itself: {\"context\": {\"allowed_company_ids\": [...]}}", "session_required");
			}
			const FJson& Given = Asked.Given;
			const bool bList = Given.contains("ids") && Given["ids"].is_array() && !Given["ids"].empty() &&
			                   std::all_of(Given["ids"].begin(), Given["ids"].end(), [](const FJson& One)
			{ return One.is_number_integer(); });
			if (!bList)
			{
				return Refuse(422, "say which: {\"ids\": [<a company's id>, ...]}, the one to work in first");
			}
			const Host::FEnvPtr Handle = Host::NewEnvAs(Asked.Who.Uid);
			try
			{
				Core::WorkIn(Core::Owner(Handle.get()), Given["ids"].get<std::vector<st_id>>());
			}
			catch (const FAccessError& Error)
			{ // a company that is not theirs, or that does not exist: the same words
				return Refuse(403, Error.what());
			}
			Auth::FWho Now = Asked.Who;
			Now.Companies = Core::Owner(Handle.get())->Working;
			Auth::KeepCompanies(Asked.Token(), Now.Companies);
			return Answer(Describe(Now));
		}

		// The answer to what needed the person's own password, or a code; nothing when it went well.
		// `Wrong`: what to say of a wrong password. `Why`: why a new password was not taken.
		std::optional<FReply> RefusedFor(Auth::EResult Result, const char* Wrong = "the password is wrong", const std::string& Why = {})
		{
			if (Result == Auth::EResult::Ok)
			{
				return std::nullopt;
			}
			if (Result == Auth::EResult::Busy)
			{
				return Busy();
			}
			if (Result == Auth::EResult::CodeWrong)
			{
				return Refuse(422, "that is not the code your phone shows now", "wrong_code");
			}
			if (Result == Auth::EResult::BeginAgain)
			{
				return Refuse(422, "begin again: nothing waits for a code, or it took too long, or too many were wrong", "begin_again");
			}
			if (Result == Auth::EResult::LoggedOut)
			{
				return LoginFirst();
			}
			if (Result == Auth::EResult::NotAllowed)
			{
				return Refuse(403, "only someone who manages users (Access Rights) does this for another user");
			}
			return Result == Auth::EResult::Refused ? Refuse(422, Why, "weak_password") : Refuse(422, Wrong, "wrong_password");
		}

		FReply ChangePassword(const FAsked& Asked)
		{
			const Auth::FWho& Who = Asked.Who;
			const std::string New = TextOf(Asked.Given, "new");
			const Auth::FChange Changed = Who.bMustChange ? Auth::ChooseFirstPassword(Who.Uid, Asked.Token(), New) : Auth::ChangePassword(Asked.By(), TextOf(Asked.Given, "old"), New);
			if (const std::optional<FReply> Refused = RefusedFor(Changed.Result, "the old password is wrong", Changed.Why))
			{
				return *Refused;
			}
			Auth::FWho Now = Who;
			Now.bMustChange = false;
			Auth::KeepCompanies(Changed.Token, Who.Companies); // the session goes on where it was, under its new token
			NoteWhere(Changed.Token, Asked.In);
			FReply Out = Answer(Describe(Now));
			Out.Headers.emplace_back("Set-Cookie", Cookie(Asked.In, SessionCookie, Changed.Token, "/api", Auth::SessionLife(Who.Uid)));
			return Out;
		}

		// A first password for a new user, or a new one for someone who forgot theirs.
		FReply GivePassword(const FAsked& Asked)
		{
			if (!Asked.bManages)
			{
				return Refuse(403, "only someone who manages users (Access Rights) gives another user a password");
			}
			const std::optional<st_id> Whose = IdOf(Asked.Given);
			if (!Whose)
			{
				return Refuse(422, "say whose: {\"id\": <the user's id>, \"new\": ..., \"password\": <your own>}");
			}
			// With no "new" the server makes the password up and says it this once, to pass on; the
			// user has to choose their own at the next login either way.
			const bool bMade = !Asked.Given.contains("new");
			const std::string New = bMade ? Auth::MadeUpPassword() : TextOf(Asked.Given, "new");
			const Auth::FChange Done = Auth::GivePassword(Asked.By(), TextOf(Asked.Given, "password"), *Whose, New);
			if (const std::optional<FReply> Refused = RefusedFor(Done.Result, "your own password is wrong", Done.Why))
			{
				return *Refused;
			}
			FJson Out = FJson::object();
			if (bMade)
			{
				Out["password"] = New;
			}
			return Answer(Out);
		}

		constexpr const char* NoMoment = "'expiration' is a date and time still to come, as 2027-01-31 00:00:00";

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

		// Until when something is to work, "expiration", in microseconds: 0 for no end, nothing when it is no moment to come.
		std::optional<int64_t> UntilOf(const FJson& Given)
		{
			FDatetimeValue Expires{0};
			const std::string Until = TextOf(Given, "expiration");
			// untested: whether a key that expires this very microsecond is made; it is no one's either way
			const bool bGood = Until.empty() || (FDatetimeValue::Parse(Until, Expires) && Expires.Micros >= FDatetimeValue::Now().Micros);
			return bGood ? std::optional(Expires.Micros) : std::nullopt;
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

		// Where a user is logged in. Never the tokens: the server keeps only what checks them.
		FReply LoginsOf(st_id Uid, const std::string& Token)
		{
			const auto Moment = [](int64_t Micros)
			{ return FDatetimeValue{Micros}.ToString(); };
			FJson Out = FJson::array();
			for (const Auth::FOpenLogin& One : Auth::OpenLogins(Uid, Token))
			{
				Out.push_back({{"id", One.Id}, {"browser", One.Browser}, {"system", One.System}, {"address", One.Address}, {"begun", Moment(One.Begun)}, {"last_seen", Moment(One.Seen)}, {"this", One.bThis}, {"trusted", One.Trusted ? FJson(Moment(One.Trusted)) : FJson()}, {"ended", One.bEnded}});
			}
			return Answer(Out);
		}

		FReply OwnLogins(const FAsked& Asked)
		{
			return LoginsOf(Asked.Who.Uid, Asked.Token());
		}

		// What another user has: whoever may take it away may see what there is.
		FReply OfAnother(const FAsked& Asked, const std::function<FReply(st_id)>& Show)
		{
			if (!Asked.bManages)
			{
				return Refuse(403, "only someone who manages users (Access Rights) sees another user's keys and logins");
			}
			const std::optional<st_id> Whose = IdOf(Asked.Given);
			return Whose ? Show(*Whose) : Refuse(422, "say whose: {\"id\": <the user's id>}");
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

		// A user's two-factor login as it stands, for themselves or whoever manages users. Who did
		// something to it is named where the one asking may know that person.
		FReply TwoFactorOf(st_id Uid, const FAsked& Asked)
		{
			const Auth::TwoFactor::FState State = Auth::TwoFactor::StateOf(Uid);
			const Host::FEnvPtr Handle = Host::NewEnvAs(Asked.Who.Uid);
			const FRecordset Users = Strata::FEnv(Handle.get())["res.users"];
			FJson Lately = FJson::array();
			for (const Auth::TwoFactor::FEvent& One : State.Lately)
			{
				const bool bNamed = One.By && One.By != Uid && Base::SearchCount(Users, FDomain{{"id", ST_EQ, FValue(One.By)}}) > 0;
				Lately.push_back({{"what", One.What}, {"when", FDatetimeValue{One.When}.ToString()}, {"own", One.By == Uid}, {"by", bNamed ? FJson(std::string(Base::DisplayName(Users.Browse({One.By})))) : FJson()}, {"at_server", One.By == 0}});
			}
			return Answer({{"on", State.bOn}, {"required", State.bRequired}, {"codes_left", State.CodesLeft}, {"lately", std::move(Lately)}});
		}

		FReply BeginTwoFactor(const FAsked& Asked)
		{
			const Auth::TwoFactor::FSetUp Made = Auth::TwoFactor::Begin(Asked.By(), TextOf(Asked.Given, "password"));
			const std::optional<FReply> Refused = RefusedFor(Made.Result);
			return Refused ? *Refused : Answer({{"secret", Made.Secret}});
		}

		// The codes to write down, said this once.
		FReply CodesOf(const Auth::TwoFactor::FSetUp& Made)
		{
			const std::optional<FReply> Refused = RefusedFor(Made.Result);
			return Refused ? *Refused : Answer({{"codes", Made.Codes}});
		}

		FReply ConfirmTwoFactor(const FAsked& Asked)
		{
			return CodesOf(Auth::TwoFactor::Confirm(Asked.Who.Uid, Asked.Token(), TextOf(Asked.Given, "code")));
		}

		FReply NewCodes(const FAsked& Asked)
		{
			return CodesOf(Auth::TwoFactor::NewCodes(Asked.By(), TextOf(Asked.Given, "password")));
		}

		// Switches it off: one's own, or with an id another's, for someone whose phone is lost.
		FReply EndTwoFactor(const FAsked& Asked)
		{
			const st_id Whose = IdOf(Asked.Given).value_or(Asked.Who.Uid);
			if (Whose != Asked.Who.Uid && !Asked.bManages)
			{
				return Refuse(403, "only someone who manages users (Access Rights) switches another user's two-factor login off");
			}
			const std::optional<FReply> Refused = RefusedFor(Auth::TwoFactor::TurnOff(Asked.By(), TextOf(Asked.Given, "password"), Whose));
			return Refused ? *Refused : Answer(FJson::object());
		}

		// ---- passkeys. Bytes go over the wire in base64 as URLs take it, as browsers write them.

		std::string BytesOf(const FAsked& Asked, const char* Name)
		{
			constexpr size_t LongestAnswer = size_t(8) * 1024;
			std::string Out;
			return Core::Crypto::FromBase64(TextOf(Asked.Given, Name, LongestAnswer), Core::Crypto::EBase64::Url, Out) ? Out : std::string();
		}
		std::string InUrl(const std::string& Bytes)
		{
			return Core::Crypto::ToBase64(Bytes, Core::Crypto::EBase64::Url);
		}
		Auth::Passkeys::FAnswer AnswerOf(const FAsked& Asked)
		{
			return {BytesOf(Asked, "id"), BytesOf(Asked, "client_data"), BytesOf(Asked, "authenticator_data"), BytesOf(Asked, "signature")};
		}
		Auth::Passkeys::FSite SiteOf(const FAsked& Asked)
		{
			return {HeaderOf(Asked.In, "host-name"), HeaderOf(Asked.In, "page-address")};
		}

		FReply AskPasskey(const FAsked& Asked)
		{
			return Answer({{"challenge", InUrl(Auth::Passkeys::AskToLogIn())}, {"host", SiteOf(Asked).Name}});
		}

		FReply LogInByPasskey(const FAsked& Asked)
		{
			const Auth::FLogin Made = Auth::Passkeys::Login(AnswerOf(Asked), SiteOf(Asked), CookieOf(Asked.In, DeviceCookie));
			if (Made.Result == Auth::EResult::Refused)
			{
				return Refuse(403, "a password was given to you: log in with it and choose your own, then passkeys work again", "password_first");
			}
			return Made.Result == Auth::EResult::Ok ? LetIn(Made, Asked) : Refuse(401, "that passkey is not known here", "wrong_passkey");
		}

		FReply PasskeysOf(st_id Uid)
		{
			FJson Out = FJson::array();
			for (const Auth::Passkeys::FPasskey& One : Auth::Passkeys::Of(Uid))
			{
				Out.push_back({{"id", One.Id}, {"name", One.Name}, {"host", One.Host}, {"made", FDatetimeValue{One.Made}.ToString()}, {"last_used", One.Used ? FJson(FDatetimeValue{One.Used}.ToString()) : FJson()}});
			}
			return Answer(Out);
		}

		FReply OwnPasskeys(const FAsked& Asked)
		{
			return PasskeysOf(Asked.Who.Uid);
		}

		// What the browser makes a passkey with. `user`: how the device tells its passkeys apart, which says nothing of the person.
		FReply BeginPasskey(const FAsked& Asked)
		{
			const Auth::Passkeys::FOffer Made = Auth::Passkeys::Offer(Asked.By(), TextOf(Asked.Given, "password"));
			const std::optional<FReply> Refused = RefusedFor(Made.Result);
			return Refused ? *Refused : Answer({{"challenge", InUrl(Made.Question)}, {"host", SiteOf(Asked).Name}, {"user", InUrl(Core::Crypto::RandomBytes(16))}, {"known", Made.Known}});
		}

		FReply KeepPasskey(const FAsked& Asked)
		{
			const std::string Name = TextOf(Asked.Given, "name");
			if (Name.empty())
			{
				return Refuse(422, "give the passkey a name: {\"name\": ...}");
			}
			const std::string Why = Auth::Passkeys::Keep(Asked.Who.Uid, Asked.Token(), AnswerOf(Asked), BytesOf(Asked, "public_key"), Name, SiteOf(Asked));
			return Why.empty() ? PasskeysOf(Asked.Who.Uid) : Refuse(422, Why);
		}

		FReply RemovePasskey(const FAsked& Asked)
		{
			const std::optional<st_id> Which = IdOf(Asked.Given);
			if (!Which)
			{
				return Refuse(422, "say which passkey: {\"id\": <number>}");
			}
			const Auth::EResult Result = Auth::Passkeys::Remove(Asked.By(Asked.bManages), TextOf(Asked.Given, "password"), *Which);
			if (Result == Auth::EResult::Refused)
			{
				return Refuse(404, "there is no such passkey of yours");
			}
			const std::optional<FReply> Refused = RefusedFor(Result);
			return Refused ? *Refused : Answer(FJson::object());
		}

		// ---- AI agents (Agents.h): what they connect with is in ServerMcp.cpp.

		FJson MomentJson(int64_t Micros)
		{
			return Micros ? FJson(FDatetimeValue{Micros}.ToString()) : FJson();
		}

		FJson AgentsJson(st_id Uid)
		{
			FJson Out = FJson::array();
			for (const Auth::Agents::FAgent& One : Auth::Agents::Of(Uid))
			{
				FJson Apps = FJson::array();
				for (const Auth::Agents::FTick& Tick : One.Ticks)
				{
					Apps.push_back({{"app", Tick.App}, {"look", Tick.bLook}, {"change", Tick.bChange}, {"delete", Tick.bDelete}});
				}
				Out.push_back({{"id", One.Id}, {"name", One.Name}, {"create_date", MomentJson(One.Made)}, {"expiration_date", MomentJson(One.Expires)}, {"last_used", MomentJson(One.Used)}, {"stopped", MomentJson(One.Stopped)}, {"apps", std::move(Apps)}});
			}
			return Out;
		}

		// One's own agents, and the apps there are to tick for one.
		FReply OwnAgents(const FAsked& Asked)
		{
			FJson Apps = FJson::array();
			for (const auto& [App, Holds] : Auth::Agents::AppsFor(Asked.Who.Uid))
			{
				Apps.push_back({{"app", App}, {"holds", Holds}});
			}
			return Answer({{"agents", AgentsJson(Asked.Who.Uid)}, {"apps", std::move(Apps)}});
		}

		// What was ticked: [{"app": "sale", "look": true, "change": true, "delete": false}, ...]. `Why` says what is wrong with it.
		std::vector<Auth::Agents::FTick> TicksOf(const FAsked& Asked, std::string& Why)
		{
			const FJson Given = Asked.Given.value("apps", FJson::array());
			const std::map<std::string, std::vector<std::string>> There = Auth::Agents::AppsFor(Asked.Who.Uid);
			std::vector<Auth::Agents::FTick> Out;
			for (const FJson& One : Given.is_array() ? Given : FJson::array())
			{
				const auto Ticked = [&](const char* Name)
				{ return One.is_object() && One.value(Name, FJson()) == true; };
				const Auth::Agents::FTick Tick{One.is_object() ? TextOf(One, "app") : std::string(), Ticked("look"), Ticked("change"), Ticked("delete")};
				const bool bTwice = std::any_of(Out.begin(), Out.end(), [&](const Auth::Agents::FTick& Before)
				{ return Before.App == Tick.App; });
				if (bTwice || !There.count(Tick.App))
				{
					Why = "\"apps\" names each app once, of those GET /api/session/agents lists";
				}
				else if (!Tick.bLook)
				{
					Why = "an agent may at least look at what is ticked for it: \"look\" is true, or the app is left out";
				}
				Out.push_back(Tick);
			}
			Why = Out.empty() ? "say what it may touch: {\"apps\": [{\"app\": \"sale\", \"look\": true}]}" : Why;
			return Out;
		}

		FReply MakeAgent(const FAsked& Asked)
		{
			const std::string Name = TextOf(Asked.Given, "name");
			const std::optional<int64_t> Until = UntilOf(Asked.Given);
			std::string Why;
			const std::vector<Auth::Agents::FTick> Ticks = TicksOf(Asked, Why);
			if (Name.empty() || !Until || !Why.empty())
			{
				return Refuse(422, Name.empty() ? "give the agent a name, to know it by later" : !Until ? NoMoment
				                                                                                        : Why);
			}
			const Auth::Agents::FMade Made = Auth::Agents::Make(Asked.By(), TextOf(Asked.Given, "password"), Name, *Until, Ticks);
			if (Made.Result == Auth::EResult::Refused)
			{
				return Refuse(422, "you have " + std::to_string(Auth::Agents::MostAgents) + " agents running: stop one first", "too_many_agents");
			}
			const std::optional<FReply> Refused = RefusedFor(Made.Result);
			return Refused ? *Refused : Answer({{"id", Made.Id}, {"key", Made.Key}}); // shown this once
		}

		// What a request about one agent names, or the refusal when it names none or does not find it.
		FReply AboutAgent(const FAsked& Asked, const std::function<std::optional<FReply>(st_id)>& Answering)
		{
			const std::optional<st_id> Which = IdOf(Asked.Given);
			return Which ? Answering(*Which).value_or(Refuse(404, "there is no such agent of yours")) : Refuse(422, "say which agent: {\"id\": <number>}");
		}

		FReply ChangeAgent(const FAsked& Asked)
		{
			return AboutAgent(Asked, [&](st_id Which) -> std::optional<FReply>
			{
				std::string Why;
				const std::vector<Auth::Agents::FTick> Ticks = TicksOf(Asked, Why);
				if (!Why.empty())
				{
					return Refuse(422, Why);
				}
				const Auth::EResult Result = Auth::Agents::Change(Asked.By(), TextOf(Asked.Given, "password"), Which, Ticks);
				if (Result == Auth::EResult::Refused)
				{
					return std::nullopt;
				}
				const std::optional<FReply> Refused = RefusedFor(Result);
				return Refused ? *Refused : Answer(FJson::object());
			});
		}

		// No password is asked: stopping takes nothing but the agent away, and must be quick.
		FReply StopAgent(const FAsked& Asked)
		{
			return AboutAgent(Asked, [&](st_id Which)
			{ return Auth::Agents::Stop(Asked.Who.Uid, Which, Asked.bManages) ? std::optional(Answer(FJson::object())) : std::nullopt; });
		}

		// What a model is called to somebody, where it is there for them.
		FJson NameOfModel(Core::FEnv* Env, const std::string& Name)
		{
			const st_name Known = Core::FindPermanentName(Name);
			const Core::FModelClass* const Model = Known ? Env->ModelRegistry->Get(Known) : nullptr;
			return Model && Core::KnowsModel(Env, Model) ? FJson(Core::DeclaredText(Model, "model", Model->Description)) : FJson();
		}

		// What an agent of one's own did.
		FReply DeedsOfAgent(const FAsked& Asked)
		{
			return AboutAgent(Asked, [&](st_id Which) -> std::optional<FReply>
			{
				const Host::FEnvPtr Handle = Host::NewEnvAs(Asked.Who.Uid);
				Core::FEnv* const Env = Core::Owner(Handle.get());
				FJson Out = FJson::array();
				const FJson Before = Asked.Given.value("before", FJson(0));
				for (const Auth::Agents::FDeed& One : Auth::Agents::DeedsOf(Asked.Who.Uid, Which, Before.is_number_integer() ? Before.get<st_id>() : 0))
				{
					// An agent may ask for anything: its person is not told that it is there. What it changed they know, also
					// of an app that is gone.
					const FJson Name = NameOfModel(Env, One.Model);
					const bool bHidden = Name.is_null() && (One.bRefused || One.Ids.empty());
					Out.push_back({{"id", One.Id}, {"when", MomentJson(One.At)}, {"tool", One.Tool}, {"model", bHidden ? "" : One.Model}, {"name", Name}, {"ids", One.Ids}, {"fields", One.Fields}, {"records", One.Records}, {"times", One.Times}, {"refused", One.bRefused}});
				}
				return Answer(Out);
			});
		}

		using FAnswer = FReply (*)(const FAsked&);
		// One path under /api/session: what answers GET and POST, and who may ask.
		struct FRoute
		{
			enum EWho
			{
				Anyone,  // without being logged in
				AnyWay,  // logged in, or with an API key
				Session, // logged in: a key that leaked cannot make itself permanent, so it changes nothing here
			};
			FAnswer Get = nullptr, Post = nullptr;
			EWho Who = Session;
			EWho WhoGets = Session;
			bool bSettingUp = false; // open to who must set up two-factor login before anything else
		};

		const std::map<std::string, FRoute>& Routes()
		{
			static const std::map<std::string, FRoute> All{
				{"", {WhoAmI, WhoAmI, FRoute::AnyWay, FRoute::AnyWay, true}},
				{"login", {nullptr, LogIn, FRoute::Anyone}},
				{"logout", {nullptr, LogOut, FRoute::Anyone}},
				{"password", {nullptr, ChangePassword}},
				{"password/give", {nullptr, GivePassword}},
				{"companies", {nullptr, ChooseCompanies, FRoute::AnyWay}}, // it tells a key what to do instead
				{"apikeys", {OwnKeys, MakeKey, FRoute::Session, FRoute::AnyWay}},
				{"apikeys/of", {nullptr, [](const FAsked& Asked)
			{ return OfAnother(Asked, KeysOf); }}},
				{"apikeys/revoke", {nullptr, RevokeKey}},
				{"agents", {OwnAgents, MakeAgent}},
				{"agents/change", {nullptr, ChangeAgent}},
				{"agents/stop", {nullptr, StopAgent}},
				{"agents/did", {nullptr, DeedsOfAgent}},
				{"agents/of", {nullptr, [](const FAsked& Asked)
			{ return OfAnother(Asked, [](st_id Uid)
			  { return Answer({{"agents", AgentsJson(Uid)}}); }); }}},
				{"logins", {OwnLogins, nullptr}},
				{"logins/of", {nullptr, [](const FAsked& Asked)
			{ return OfAnother(Asked, [&](st_id Uid)
			  { return LoginsOf(Uid, Asked.Token()); }); }}},
				{"logins/end", {nullptr, EndLogin}},
				{"passkeys", {OwnPasskeys, KeepPasskey}},
				{"passkeys/question", {nullptr, AskPasskey, FRoute::Anyone}},
				{"passkeys/login", {nullptr, LogInByPasskey, FRoute::Anyone}},
				{"passkeys/begin", {nullptr, BeginPasskey}},
				{"passkeys/remove", {nullptr, RemovePasskey}},
				{"passkeys/of", {nullptr, [](const FAsked& Asked)
			{ return OfAnother(Asked, PasskeysOf); }}},
				{"twofactor", {[](const FAsked& Asked)
			{ return TwoFactorOf(Asked.Who.Uid, Asked); }, nullptr, FRoute::Session, FRoute::Session, true}},
				{"twofactor/begin", {nullptr, BeginTwoFactor, FRoute::Session, FRoute::Session, true}},
				{"twofactor/confirm", {nullptr, ConfirmTwoFactor, FRoute::Session, FRoute::Session, true}},
				{"twofactor/codes", {nullptr, NewCodes}},
				{"twofactor/off", {nullptr, EndTwoFactor}},
				{"twofactor/of", {nullptr, [](const FAsked& Asked)
			{ return OfAnother(Asked, [&](st_id Uid)
			  { return TwoFactorOf(Uid, Asked); }); }}},
			};
			return All;
		}
	} // namespace

	std::vector<std::string> Known()
	{
		std::vector<std::string> Out;
		for (const auto& [Path, Each] : Routes())
		{
			Out.push_back(Path);
		}
		return Out;
	}

	FReply Route(const std::string& Method, const std::vector<std::string>& Parts, const std::string& Body, const FHeaders& In)
	{
		std::string What;
		for (size_t Index = 2; Index < Parts.size(); ++Index)
		{
			What += (What.empty() ? "" : "/") + Parts[Index];
		}
		const auto Found = Routes().find(What);
		if (Found == Routes().end())
		{
			std::string All;
			for (const std::string& Each : Known())
			{
				All += (All.empty() || Each.empty() ? "" : ", ") + Each;
			}
			return Refuse(404, "under /api/session there are: " + All);
		}
		const FRoute& Path = Found->second;
		const bool bGet = Method == "GET", bPost = Method == "POST";
		const FAnswer Does = bGet ? Path.Get : bPost ? Path.Post
		                                             : nullptr;
		if (!Does)
		{
			return Refuse(405, !Path.Get ? "use POST" : !Path.Post ? "use GET"
			                                                       : "use GET or POST");
		}
		FAsked Asked{{}, bPost ? BodyOf(Body) : FJson::object(), In};
		const FRoute::EWho Who = bGet ? Path.WhoGets : Path.Who;
		if (Who != FRoute::Anyone)
		{
			Asked.Who = Identify(In);
			if (!Asked.Who.Uid)
			{
				return LoginFirst();
			}
			if (Asked.Who.bMustChange && !What.empty() && What != "password")
			{ // one gate for every route here, so a new one cannot be forgotten
				return ChangeFirst();
			}
			if (Asked.Who.bMustSetUp && !Asked.Who.bMustChange && !Path.bSettingUp)
			{
				return SetUpFirst();
			}
			if (Asked.Who.bKey && Who == FRoute::Session)
			{
				return Refuse(403, "an API key cannot change the password, the keys or the agents, nor see where its owner is logged in: log in with the password", "session_required");
			}
			Asked.bManages = Strata::FEnv(Host::NewEnvAs(Asked.Who.Uid).get()).HasGroup("base.group_erp_manager"); // nothing stays open while a wrong password is waited out
		}
		return Does(Asked);
	}
} // namespace Strata::Server::Session
