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

	std::atomic<void (*)(bool)> OnWaiting{nullptr};
	namespace
	{
		constexpr int64_t Second = 1000000; // microseconds

		// An environment of the system's, for the lookups that come before there is a user.
		struct FSystem
		{
			Host::FEnvPtr Handle = Host::NewEnv();
			Strata::FEnv Env{Handle.get()};
		};

		// How long a session lasts without being used, in seconds: what the settings say, a day at the least.
		int64_t LifeOf(const Strata::FEnv& Env)
		{
			return std::max<int64_t>(1, Env.Setting("session_days").AsInt()) * 24 * 3600;
		}

		// ---- the slowdown ------------------------------------------------------------------

		struct FTries
		{
			int Failures = 0;
			int Inside = 0;  // attempts that arrived and are not answered yet
			double Last = 0; // the moment the last attempt to arrive could start
			std::mutex One;  // attempts on one key are checked one at a time
		};
		std::mutex GMu;
		std::unordered_map<std::string, std::shared_ptr<FTries>> GTries;
		int GWaiting[2] = {0, 0}; // others, known browsers
		double RealNow()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}
		void RealSleep(double Seconds)
		{
			std::this_thread::sleep_for(std::chrono::duration<double>(Seconds));
		}
		std::function<double()> GNow = RealNow;
		std::function<void(double)> GSleep = RealSleep;
		std::atomic<uint64_t> GChecks{0};
		size_t GMostKeys = MostKeys;
		double GSwept = 0; // when the table was last read through for what is over
		constexpr double ForgetAfter = 15 * 60;
		constexpr double SweepEvery = 60;

		// What has been tried for `Key` so far. The caller holds GMu. Failures are never dropped
		// while their quarter of an hour runs, however many other logins are tried meanwhile: once
		// the table holds GMostKeys it is read through, a minute apart at the least, and what is
		// over goes. What can be in it at once is bounded by how many passwords the server can
		// check in a quarter of an hour.
		std::shared_ptr<FTries> TriesOf(const std::string& Key, double At)
		{
			if (!GTries.contains(Key) && GTries.size() >= GMostKeys && At - GSwept > SweepEvery) // untested (without "GTries.size() >= GMostKeys"; > as >=): reading the table through sooner only takes longer
			{
				GSwept = At;
				// Never one that is being checked: it arrived a moment ago.
				std::erase_if(GTries, [At](const auto& Entry)
				{
					return At - Entry.second->Last > ForgetAfter; // untested (> as >=): the very second it is over does not matter
				});
			}
			std::shared_ptr<FTries>& Tries = GTries[Key];
			if (!Tries)
			{
				Tries = std::make_shared<FTries>();
			}
			return Tries;
		}

		// An attempt on `Key` is over: it no longer waits inside, and its outcome is counted. A
		// right password forgets the failures before it.
		void Finished(const std::string& Key, FTries& Tries, bool bOk)
		{
			std::lock_guard Lock(GMu);
			--Tries.Inside;
			Tries.Failures = bOk ? 0 : Tries.Failures + 1;
			if (bOk && !Tries.Inside) // untested (without "!Tries.Inside"): needs a right password to land while a wrong one still waits its turn
			{
				GTries.erase(Key);
			}
		}

		// Runs one password check for `Key` after the delay earned by its earlier failures and by
		// the attempts that arrived before this one and are not answered yet: guesses sent together
		// wait one behind the other, as if each of the others had failed. The delay is fixed when
		// the attempt arrives, so what comes in after it cannot make it longer: someone guessing at
		// a login cannot keep its owner out. Nothing: too many attempts were already waiting, and
		// the check did not run.
		std::optional<bool> Slowed(const std::string& Key, bool bKnown, const std::function<bool()>& Check)
		{
			double Wait = 0;
			std::shared_ptr<FTries> Tries;
			{
				std::lock_guard Lock(GMu);
				const double At = GNow();
				Tries = TriesOf(Key, At);
				if (At - Tries->Last > ForgetAfter)
				{
					Tries->Failures = 0;
				}
				const int Before = Tries->Failures + Tries->Inside;
				const double Start = Before ? std::max(At, Tries->Last + std::min(std::ldexp(1.0, std::min(Before - 1, 10)), LongestWait)) : At;
				Wait = Start - At;
				if (Wait > 0)
				{
					if (GWaiting[bKnown] >= MostWaiting)
					{
						return std::nullopt;
					}
					++GWaiting[bKnown];
				}
				Tries->Last = Start;
				++Tries->Inside;
			}
			if (Wait > 0)
			{
				const auto Say = OnWaiting.load();
				if (Say) // untested (always so): only a server lets people log in, and it says this when it starts
				{
					Say(true);
				}
				GSleep(Wait);
				if (Say) // untested (always so): only a server lets people log in, and it says this when it starts
				{
					Say(false);
				}
				std::lock_guard Lock(GMu);
				--GWaiting[bKnown];
			}
			bool bOk = false;
			try
			{
				std::lock_guard Turn(Tries->One);
				bOk = Check();
			}
			catch (...) // untested: a check throws only when the database fails under it
			{
				Finished(Key, *Tries, false); // untested: as above. A check that could not be made counts as one that failed
				throw;                        // untested: as above
			}
			Finished(Key, *Tries, bOk);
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
			const bool bMay = !User.IsEmpty() && User.Id() != 1 && User.Get("active").AsBool() && !Password.empty();
			const std::string Kept(bMay ? User.Get("password").AsStr() : std::string_view());
			return Hashed(Password, Kept.empty() ? NobodysPassword() : Kept, bReplace);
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

		// What a slowed check says: nothing when it did not run.
		EResult Answered(std::optional<bool> Check)
		{
			return !Check ? EResult::Busy : *Check ? EResult::Ok
			                                       : EResult::Wrong;
		}

		FRecordset Row(const Strata::FEnv& Env, std::string_view Token, const char* Kind)
		{
			return Token.empty() ? Env["res.users.session"]
			                     : Base::Search(Env["res.users.session"], FDomain{{"token_hash", ST_EQ, Crypto::Sha256Hex(Token)}, {"kind", ST_EQ, Kind}});
		}

		// A check of a user's own password once they are logged in (to change it, to make a key, to
		// give someone else a password), counted apart from the login's, so that wrong guesses from
		// outside do not delay them. `Then` runs, as the system, when the password was right.
		EResult WithOwnPassword(st_id Uid, std::string_view Password, const std::function<void(Strata::FEnv&, const FRecordset&)>& Then)
		{
			return Answered(Slowed("own\n" + std::to_string(Uid), true, [&]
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
			}));
		}

		// The password was right, but what was asked was not acceptable: Why says so.
		FChange Settled(FChange Out)
		{
			if (!Out.Why.empty())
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
			Out.Token = Open(Env, User.Id(), "session", LifeOf(Env));
			Env.Commit();
		}
		constexpr const char* SameAsBefore = "the new password is the old one";
	} // namespace

	void SetClock(std::function<double()> NowFn, std::function<void(double)> SleepFn, size_t Most)
	{
		std::lock_guard Lock(GMu);
		GNow = NowFn ? std::move(NowFn) : RealNow;
		GSleep = SleepFn ? std::move(SleepFn) : RealSleep;
		GMostKeys = Most;
		GSwept = 0;
		GTries.clear();
	}

	size_t SlowedKeys()
	{
		std::lock_guard Lock(GMu);
		return GTries.size();
	}

	uint64_t PasswordChecks()
	{
		return GChecks.exchange(0);
	}

	FWho BySession(std::string_view Token)
	{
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
		const int64_t Life = LifeOf(Sys.Env);
		const bool bOver = At - Seen > Life * Second, bLongAgo = At - Seen > TouchSeconds * Second;
		if (bOver || !User.Get("active").AsBool())
		{
			Base::Unlink(Session);
			Sys.Env.Commit();
			return {};
		}
		FWho Who{User.Id(), User.Get("must_change_password").AsBool(), false, false, {}};
		const FValue Kept = Session.Get("companies");
		if (!Kept.IsNull())
		{ // written by KeepCompanies alone: a list of ids
			Who.Companies = nlohmann::json::parse(Kept.AsStr()).get<std::vector<st_id>>();
		}
		if (bLongAgo)
		{
			Who.bNoted = true;
			Base::Write(Session, Sys.Env.Vals({{"last_seen", FValue(FDatetimeValue{At})}, {"expires", FValue(FDatetimeValue{At + Life * Second})}}));
			Sys.Env.Commit();
		}
		return Who;
	}

	FWho ByKey(std::string_view Key)
	{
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
			// untested: to the microsecond
			const bool bOver = !Expires.IsNull() && Expires.AsDatetime().Micros <= At;
			if (bOver || User.Id() == 1 || !User.Get("active").AsBool() || User.Get("must_change_password").AsBool())
			{
				return {};
			}
			return FWho{User.Id(), false, true, false, {}};
		}
		return {};
	}

	FLogin Login(std::string_view Login, std::string_view Password, std::string_view Device)
	{
		FLogin Out;
		const std::string Name = Lower(Login);
		// A browser that logged in as this user before has a counter of its own, so a flood of
		// wrong guesses from elsewhere does not delay the user at their own browser.
		std::string Key = "login\n" + Crypto::Sha256Hex(Name); // untested: any text that tells logins apart does; this one is as short for a name of any length
		st_id OldDevice = 0;
		{
			FSystem Sys;
			const FRecordset Known = Row(Sys.Env, Device, "device");
			// untested: to the microsecond
			const bool bLasts = !Known.IsEmpty() && Known.Get("expires").AsDatetime().Micros > FDatetimeValue::Now().Micros;
			if (bLasts && Lower(Known.Related("user_id").Get("login").AsStr()) == Name)
			{
				OldDevice = Known.Id();
				Key = "device\n" + Crypto::Sha256Hex(Device);
			}
		}
		Out.Result = Answered(Slowed(Key, OldDevice != 0, [&]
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
			Base::Unlink(Stale);
			Base::Unlink(Sys.Env["res.users.session"].Browse({OldDevice}).Exists());
			Out.Who = FWho{User.Id(), User.Get("must_change_password").AsBool(), false, false, {}};
			Out.Token = Open(Sys.Env, User.Id(), "session", LifeOf(Sys.Env));
			Out.Device = Open(Sys.Env, User.Id(), "device", DeviceSeconds);
			Sys.Env.Commit();
			return true;
		}));
		return Out;
	}

	void Logout(std::string_view Token)
	{
		FSystem Sys;
		Base::Unlink(Row(Sys.Env, Token, "session"));
		Sys.Env.Commit();
	}

	void KeepCompanies(std::string_view Token, const std::vector<st_id>& Companies)
	{
		FSystem Sys;
		Base::Write(Row(Sys.Env, Token, "session"), Sys.Env.Vals({{"companies", FValue(nlohmann::json(Companies).dump())}}));
		Sys.Env.Commit();
	}

	int64_t SessionLife()
	{
		FSystem Sys;
		return LifeOf(Sys.Env);
	}

	// Why a text is not acceptable as a user's new password; empty when it is.
	static std::string PasswordProblem(const Strata::FEnv& Env, std::string_view Login, std::string_view New)
	{
		// What the settings ask for, and never under MinPassword whatever is kept there.
		const size_t Least = static_cast<size_t>(std::max<int64_t>(MinPassword, Env.Setting("password_minlength").AsInt()));
		const size_t Characters = static_cast<size_t>(std::count_if(New.begin(), New.end(), [](unsigned char Ch)
		{
			return (Ch & 0xC0) != 0x80; // a UTF-8 character's first byte
		}));
		if (Characters < Least)
		{
			return "a password has " + std::to_string(Least) + " characters or more";
		}
		if (Lower(New) == Lower(Login))
		{
			return "the password may not be the login";
		}
		return {};
	}

	FChange ChangePassword(st_id Uid, std::string_view Old, std::string_view New)
	{
		FChange Out;
		Out.Result = WithOwnPassword(Uid, Old, [&](Strata::FEnv& Env, const FRecordset& User)
		{
			Out.Why = New == Old ? SameAsBefore : PasswordProblem(Env, User.Get("login").AsStr(), New);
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
		Out.Why = PasswordProblem(Sys.Env, User.Get("login").AsStr(), New);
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

	FChange GivePassword(st_id ByUid, std::string_view OwnPassword, st_id ToUid, std::string_view New)
	{
		FChange Out;
		Out.Result = WithOwnPassword(ByUid, OwnPassword, [&](Strata::FEnv& Env, const FRecordset&)
		{
			const FRecordset User = Env["res.users"].Browse({ToUid}).Exists();
			Out.Why = User.IsEmpty() || ToUid == 1 ? "there is no such user who can log in" : PasswordProblem(Env, User.Get("login").AsStr(), New);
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
		Err = PasswordProblem(Sys.Env, Login, New);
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
			Key.Id = One.Id();
			Key.Name = std::string(One.Get("name").AsStr());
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
