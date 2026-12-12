// Strata: who a request is. Logins, sessions, API keys and the slowdown after wrong passwords.
#include "Auth.h"

#include "Core.h"
#include "Crypto.h"

#include <json.hpp>

#include <Strata/BaseModels.h>
#include <Strata/Host.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace Strata::Core::Auth
{
	namespace
	{
		constexpr int64_t Second = 1000000; // microseconds

		// An environment of the system's, for the lookups that come before there is a user.
		struct FSystem
		{
			Host::FEnvPtr Handle = Host::NewEnv();
			Strata::FEnv Env{Handle.get()};
		};

		std::string Lower(std::string_view Text)
		{
			std::string Out(Text);
			std::transform(Out.begin(), Out.end(), Out.begin(), [](unsigned char Ch)
			{
				return static_cast<char>(Ch >= 'A' && Ch <= 'Z' ? Ch + 32 : Ch);
			});
			return Out;
		}

		// ---- the slowdown ------------------------------------------------------------------

		struct FTries
		{
			int Failures = 0;
			double Last = 0;                 // when the last failure was
			std::shared_ptr<std::mutex> One; // attempts on one key are checked one at a time
		};
		std::mutex GMu;
		std::unordered_map<std::string, FTries> GTries;
		int GWaiting[2] = {0, 0}; // others, known browsers
		std::function<double()> GNow;
		std::function<void(double)> GSleep;
		std::atomic<uint64_t> GChecks{0};
		constexpr size_t MostKeys = 10000;
		constexpr double ForgetAfter = 15 * 60;

		double Now()
		{
			return GNow ? GNow() : std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// The caller holds GMu. Keeps the table from growing without end: failures older than
		// ForgetAfter go first, then the oldest.
		void MakeRoom(double At)
		{
			if (GTries.size() < MostKeys)
			{
				return;
			}
			std::erase_if(GTries, [At](const auto& Entry)
			{
				return At - Entry.second.Last > ForgetAfter;
			});
			while (GTries.size() >= MostKeys)
			{
				GTries.erase(std::min_element(GTries.begin(), GTries.end(), [](const auto& Left, const auto& Right)
				{
					return Left.second.Last < Right.second.Last;
				}));
			}
		}

		// Runs one password check for `Key` after the delay its earlier failures earned. The delay
		// is fixed when the attempt arrives, so failures that come in meanwhile cannot make it
		// longer: someone guessing at a login cannot keep its owner out. False in bRan: too many
		// attempts were already waiting.
		bool Slowed(const std::string& Key, bool bKnown, const std::function<bool()>& Check, bool& bRan)
		{
			double Wait = 0;
			std::shared_ptr<std::mutex> One;
			{
				std::lock_guard Lock(GMu);
				const double At = Now();
				MakeRoom(At);
				FTries& Tries = GTries[Key];
				if (Tries.Failures && At - Tries.Last > ForgetAfter)
				{
					Tries.Failures = 0;
				}
				if (Tries.Failures)
				{
					Wait = Tries.Last + std::min(std::ldexp(1.0, std::min(Tries.Failures - 1, 10)), LongestWait) - At;
				}
				if (!Tries.One)
				{
					Tries.One = std::make_shared<std::mutex>();
				}
				One = Tries.One;
				if (Wait > 0)
				{
					if (GWaiting[bKnown] >= MostWaiting)
					{
						bRan = false;
						return false;
					}
					++GWaiting[bKnown];
				}
			}
			if (Wait > 0)
			{
				if (GSleep)
				{
					GSleep(Wait);
				}
				else
				{
					std::this_thread::sleep_for(std::chrono::duration<double>(Wait));
				}
				std::lock_guard Lock(GMu);
				--GWaiting[bKnown];
			}
			bRan = true;
			bool bOk = false;
			{
				std::lock_guard Turn(*One);
				bOk = Check();
			}
			std::lock_guard Lock(GMu);
			if (bOk)
			{
				GTries.erase(Key);
			}
			else
			{
				FTries& Tries = GTries[Key];
				++Tries.Failures;
				Tries.Last = Now();
				if (!Tries.One)
				{
					Tries.One = One;
				}
			}
			return bOk;
		}

		// ---- passwords ---------------------------------------------------------------------

		// A kept password nobody has: checking against it takes as long as checking a real one,
		// so an unknown login cannot be told from a wrong password by the clock.
		const std::string& NobodysPassword()
		{
			static const std::string Kept = Crypto::HashPassword(Crypto::NewToken());
			return Kept;
		}

		// Whether `Password` is this user's. Every way of not being it costs one check.
		// One run of the password hash, counted (tests see that every refusal ran one).
		bool Hashed(std::string_view Password, const std::string& Kept, bool& bReplace)
		{
			++GChecks;
			return Crypto::CheckPassword(Password, Kept, bReplace);
		}

		bool IsPasswordOf(const FRecordset& User, std::string_view Password, bool& bReplace)
		{
			bReplace = false;
			const bool bMay = !User.IsEmpty() && User.Id() != 1 && User.Get("active").AsBool() && !Password.empty();
			const std::string Kept(bMay ? User.Get("password").AsStr() : std::string_view());
			if (Kept.empty())
			{
				bool bUnused = false;
				Hashed(Password, NobodysPassword(), bUnused);
				return false;
			}
			return Hashed(Password, Kept, bReplace);
		}

		FRecordset UserByLogin(const Strata::FEnv& Env, std::string_view Login)
		{
			return Login.empty() ? Env["res.users"] : Base::Search(Env["res.users"], FDomain{{"login", ST_EQ, Login}});
		}

		// ---- sessions ----------------------------------------------------------------------

		// A new row of res.users.session; returns the token it stands for.
		std::string Open(const Strata::FEnv& Env, st_id Uid, const char* Kind, int64_t Seconds)
		{
			const std::string Token = Crypto::NewToken();
			const FDatetimeValue At = FDatetimeValue::Now();
			Base::Create(Env["res.users.session"], Env.Vals({{"user_id", FValue::Ref(Uid)},
			                                                 {"token_hash", Crypto::Sha256Hex(Token)},
			                                                 {"kind", Kind},
			                                                 {"last_seen", FValue(At)},
			                                                 {"expires", FValue(FDatetimeValue{At.Micros + Seconds * Second})}}));
			return Token;
		}

		FRecordset Row(const Strata::FEnv& Env, std::string_view Token, const char* Kind)
		{
			return Token.empty() ? Env["res.users.session"]
			                     : Base::Search(Env["res.users.session"], FDomain{{"token_hash", ST_EQ, Crypto::Sha256Hex(Token)}, {"kind", ST_EQ, Kind}});
		}

		// The key a user's own password checks count under once they are logged in: apart from
		// the login's, so wrong guesses from outside do not delay them.
		std::string OwnKey(const FRecordset& User)
		{
			return Lower(User.Get("login").AsStr()) + "\nown";
		}
		// A check of a user's own password once they are logged in (to change it, to make a key, to
		// give someone else a password), slowed under their own count. `Then` runs, as the system,
		// when the password was right.
		EResult WithOwnPassword(st_id Uid, std::string_view Password, const std::function<void(Strata::FEnv&, const FRecordset&)>& Then)
		{
			std::string Key;
			{
				FSystem Sys;
				const FRecordset User = Sys.Env["res.users"].Browse({Uid}).Exists();
				if (User.IsEmpty())
				{
					return EResult::Wrong;
				}
				Key = OwnKey(User);
			}
			bool bRan = false;
			const bool bOk = Slowed(Key, true, [&]
			{
				FSystem Sys;
				const FRecordset User = Sys.Env["res.users"].Browse({Uid}).Exists();
				bool bReplace = false;
				if (!IsPasswordOf(User, Password, bReplace))
				{
					return false;
				}
				Then(Sys.Env, User);
				return true;
			}, bRan);
			return !bRan ? EResult::Busy : bOk ? EResult::Ok
			                                   : EResult::Wrong;
		}

		// The password was right, but what was asked was not acceptable: Why says so.
		FChange Settled(FChange Out)
		{
			if (Out.Result == EResult::Ok && !Out.Why.empty())
			{
				Out.Result = EResult::Refused;
			}
			return Out;
		}

		// Keeps a password the user chose. Writing it ends every session of theirs (res.users'
		// write), so the one at work starts anew under the token this leaves in Out.
		void Renew(Strata::FEnv& Env, const FRecordset& User, std::string_view New, FChange& Out)
		{
			Base::Write(User, Env.Vals({{"password", New}, {"must_change_password", false}}));
			Out.Token = Open(Env, User.Id(), "session", SessionSeconds);
			Env.Commit();
		}
		constexpr const char* SameAsBefore = "the new password is the old one";
	} // namespace

	void SetClock(std::function<double()> NowFn, std::function<void(double)> SleepFn)
	{
		std::lock_guard Lock(GMu);
		GNow = std::move(NowFn);
		GSleep = std::move(SleepFn);
		GTries.clear();
	}

	uint64_t PasswordChecks()
	{
		return GChecks.exchange(0);
	}

	FWho BySession(std::string_view Token)
	{
		if (Token.empty())
		{
			return {};
		}
		// speed: every request asks storage for its session and its user (two or three
		// statements). Remembering a session in the process for a few seconds would save them.
		FSystem Sys;
		const FRecordset Session = Row(Sys.Env, Token, "session");
		if (Session.IsEmpty())
		{
			return {};
		}
		const int64_t At = FDatetimeValue::Now().Micros;
		const int64_t Seen = Session.Get("last_seen").AsDatetime().Micros;
		const FRecordset User = Session.Related("user_id");
		if (At - Seen > SessionSeconds * Second || User.IsEmpty() || !User.Get("active").AsBool())
		{
			Base::Unlink(Session);
			Sys.Env.Commit();
			return {};
		}
		FWho Who{User.Id(), User.Get("must_change_password").AsBool(), false, {}};
		const FValue Kept = Session.Get("companies");
		if (!Kept.IsNull())
		{ // written by KeepCompanies alone: a list of ids
			Who.Companies = nlohmann::json::parse(Kept.AsStr()).get<std::vector<st_id>>();
		}
		if (At - Seen > TouchSeconds * Second)
		{
			Base::Write(Session, Sys.Env.Vals({{"last_seen", FValue(FDatetimeValue{At})}, {"expires", FValue(FDatetimeValue{At + SessionSeconds * Second})}}));
			Sys.Env.Commit();
		}
		return Who;
	}

	FWho ByKey(std::string_view Key)
	{
		if (Key.size() < 8)
		{
			return {};
		}
		FSystem Sys;
		const FRecordset Rows = Base::Search(Sys.Env["res.users.apikeys"], FDomain{{"index", ST_EQ, Key.substr(0, 8)}});
		const std::string Hash = Crypto::Sha256Hex(Key);
		const int64_t At = FDatetimeValue::Now().Micros;
		for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
		{
			const FRecordset One = Rows[Index];
			const std::string Kept(One.Get("key").AsStr());
			bool bReplace = false;
			// A key made here is long and random: its SHA-256 is kept. A key an Odoo database
			// brought is kept the way Odoo kept it.
			const bool bSame = Kept.rfind("$sha256$", 0) == 0 ? Crypto::SameSecret(std::string_view(Kept).substr(8), Hash) : Crypto::CheckPassword(Key, Kept, bReplace);
			if (!bSame)
			{
				continue;
			}
			const FValue Expires = One.Get("expiration_date");
			const FRecordset User = One.Related("user_id");
			if ((!Expires.IsNull() && Expires.AsDatetime().Micros <= At) || User.IsEmpty() || User.Id() == 1 || !User.Get("active").AsBool() ||
			    User.Get("must_change_password").AsBool())
			{
				return {};
			}
			return FWho{User.Id(), false, true};
		}
		return {};
	}

	FLogin Login(std::string_view Login, std::string_view Password, std::string_view Device)
	{
		FLogin Out;
		const std::string Name = Lower(Login);
		// A browser that logged in as this user before has a counter of its own, so a flood of
		// wrong guesses from elsewhere does not delay the user at their own browser.
		std::string Key = Name;
		bool bKnown = false;
		st_id OldDevice = 0;
		if (!Device.empty())
		{
			FSystem Sys;
			const FRecordset Known = Row(Sys.Env, Device, "device");
			if (!Known.IsEmpty() && Known.Get("expires").AsDatetime().Micros > FDatetimeValue::Now().Micros &&
			    Lower(Known.Related("user_id").Get("login").AsStr()) == Name)
			{
				bKnown = true;
				OldDevice = Known.Id();
				Key += "\n" + Crypto::Sha256Hex(Device);
			}
		}
		bool bRan = false;
		const bool bOk = Slowed(Key, bKnown, [&]
		{
			FSystem Sys;
			const FRecordset User = UserByLogin(Sys.Env, Login);
			bool bReplace = false;
			if (!IsPasswordOf(User, Password, bReplace))
			{
				return false;
			}
			if (bReplace)
			{ // kept the way Odoo keeps it, or with older costs: kept anew, now that the password is known
				Base::Write(User, Sys.Env.Vals({{"password", Password}}));
			}
			const FDatetimeValue At = FDatetimeValue::Now();
			const FRecordset Stale = Base::Search(Sys.Env["res.users.session"], FDomain{{"user_id", ST_EQ, FValue::Ref(User.Id())}, {"expires", ST_LT, FValue(At)}});
			if (!Stale.IsEmpty())
			{
				Base::Unlink(Stale);
			}
			if (OldDevice)
			{
				Base::Unlink(Sys.Env["res.users.session"].Browse({OldDevice}).Exists());
			}
			Out.Who = FWho{User.Id(), User.Get("must_change_password").AsBool(), false};
			Out.Token = Open(Sys.Env, User.Id(), "session", SessionSeconds);
			Out.Device = Open(Sys.Env, User.Id(), "device", DeviceSeconds);
			Sys.Env.Commit();
			return true;
		}, bRan);
		Out.Result = !bRan ? EResult::Busy : bOk ? EResult::Ok
		                                         : EResult::Wrong;
		return Out;
	}

	void Logout(std::string_view Token)
	{
		FSystem Sys;
		const FRecordset Session = Row(Sys.Env, Token, "session");
		if (!Session.IsEmpty())
		{
			Base::Unlink(Session);
			Sys.Env.Commit();
		}
	}

	void KeepCompanies(std::string_view Token, const std::vector<st_id>& Companies)
	{
		FSystem Sys;
		const FRecordset Session = Row(Sys.Env, Token, "session");
		if (!Session.IsEmpty())
		{
			Base::Write(Session, Sys.Env.Vals({{"companies", FValue(nlohmann::json(Companies).dump())}}));
			Sys.Env.Commit();
		}
	}

	std::string PasswordProblem(std::string_view Login, std::string_view New)
	{
		const size_t Characters = static_cast<size_t>(std::count_if(New.begin(), New.end(), [](unsigned char Ch)
		{
			return (Ch & 0xC0) != 0x80; // a UTF-8 character's first byte
		}));
		if (Characters < MinPassword)
		{
			return "a password has " + std::to_string(MinPassword) + " characters or more";
		}
		if (Lower(New) == Lower(Login))
		{
			return "the password may not be the login";
		}
		if (Lower(New) == "admin")
		{
			return "the password may not be 'admin'";
		}
		return {};
	}

	FChange ChangePassword(st_id Uid, std::string_view Old, std::string_view New)
	{
		FChange Out;
		Out.Result = WithOwnPassword(Uid, Old, [&](Strata::FEnv& Env, const FRecordset& User)
		{
			Out.Why = New == Old ? SameAsBefore : PasswordProblem(User.Get("login").AsStr(), New);
			if (Out.Why.empty())
			{
				Renew(Env, User, New, Out);
			}
		});
		return Settled(Out);
	}

	FChange ChooseFirstPassword(st_id Uid, std::string_view New)
	{
		FChange Out;
		Out.Result = EResult::Refused;
		FSystem Sys;
		const FRecordset User = Sys.Env["res.users"].Browse({Uid}).Exists();
		if (User.IsEmpty() || !User.Get("must_change_password").AsBool())
		{ // read here, not taken from the request: without the old password nobody else's is changed
			Out.Why = "this password was chosen already: log in with it";
			return Out;
		}
		Out.Why = PasswordProblem(User.Get("login").AsStr(), New);
		bool bReplace = false;
		if (Out.Why.empty() && IsPasswordOf(User, New, bReplace))
		{
			Out.Why = SameAsBefore;
		}
		if (Out.Why.empty())
		{
			Renew(Sys.Env, User, New, Out);
			Out.Result = EResult::Ok;
		}
		return Out;
	}

	FChange GivePassword(st_id ByUid, std::string_view OwnPassword, st_id UserId, std::string_view New)
	{
		FChange Out;
		Out.Result = WithOwnPassword(ByUid, OwnPassword, [&](Strata::FEnv& Env, const FRecordset&)
		{
			const FRecordset User = Env["res.users"].Browse({UserId}).Exists();
			Out.Why = User.IsEmpty() || UserId == 1 ? "there is no such user who can log in" : PasswordProblem(User.Get("login").AsStr(), New);
			if (Out.Why.empty())
			{
				Base::Write(User, Env.Vals({{"password", New}, {"must_change_password", true}}));
				Env.Commit();
			}
		});
		return Settled(Out);
	}

	std::string MadeUpPassword()
	{
		return Crypto::Hex(Crypto::RandomBytes(8));
	}

	bool SetPassword(std::string_view Login, std::string_view New, std::string& Err)
	{
		FSystem Sys;
		const FRecordset User = UserByLogin(Sys.Env, Login);
		if (User.IsEmpty() || User.Id() == 1)
		{
			Err = "there is no user with the login '" + std::string(Login) + "' who can log in";
			return false;
		}
		Err = PasswordProblem(Login, New);
		if (!Err.empty())
		{
			return false;
		}
		Base::Write(User, Sys.Env.Vals({{"password", New}, {"must_change_password", false}}));
		Sys.Env.Commit();
		return true;
	}

	FKey NewKey(st_id Uid, std::string_view Password, std::string_view Name, int64_t Expires)
	{
		FKey Out;
		Out.Result = WithOwnPassword(Uid, Password, [&](Strata::FEnv& Env, const FRecordset&)
		{
			// 20 random bytes, as Odoo's keys: long enough that its plain SHA-256 cannot be guessed
			// back, so checking a key at every request stays cheap.
			Out.Key = Crypto::Hex(Crypto::RandomBytes(20));
			Out.Name = std::string(Name);
			Out.Expires = Expires;
			Out.Id = Base::Create(Env["res.users.apikeys"], Env.Vals({{"name", Name},
			                                                          {"user_id", FValue::Ref(Uid)},
			                                                          {"index", std::string_view(Out.Key).substr(0, 8)},
			                                                          {"key", "$sha256$" + Crypto::Sha256Hex(Out.Key)},
			                                                          {"expiration_date", Expires ? FValue(FDatetimeValue{Expires}) : FValue()}}))
			             .Id();
			Env.Commit();
		});
		return Out;
	}

	std::vector<FKey> Keys(st_id Uid)
	{
		FSystem Sys;
		const FRecordset Rows = Base::Search(Sys.Env["res.users.apikeys"], FDomain{{"user_id", ST_EQ, FValue::Ref(Uid)}}.OrderBy("id"));
		std::vector<FKey> Out;
		for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
		{
			const FRecordset One = Rows[Index];
			FKey Key;
			Key.Result = EResult::Ok;
			Key.Id = One.Id();
			Key.Name = std::string(One.Get("name").AsStr());
			Key.Scope = std::string(One.Get("scope").AsStr());
			Key.Created = One.Get("create_date").IsNull() ? 0 : One.Get("create_date").AsDatetime().Micros;
			Key.Expires = One.Get("expiration_date").IsNull() ? 0 : One.Get("expiration_date").AsDatetime().Micros;
			Out.push_back(std::move(Key));
		}
		return Out;
	}

	bool RevokeKey(st_id Uid, st_id KeyId, bool bAny)
	{
		FSystem Sys;
		const FRecordset Key = Sys.Env["res.users.apikeys"].Browse({KeyId}).Exists();
		if (Key.IsEmpty() || (!bAny && Key.Related("user_id").Id() != Uid))
		{
			return false;
		}
		Base::Unlink(Key);
		Sys.Env.Commit();
		return true;
	}
} // namespace Strata::Core::Auth
