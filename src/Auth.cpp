// Strata: who a request is. Logins, sessions, API keys and the slowdown after wrong passwords.
#include "Auth.h"

#include "AuthParts.h"
#include "Crypto.h"
#include "TwoFactor.h"

#include <json.hpp>

#include <Strata/BaseModels.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace Strata::Core::Auth
{

	std::atomic<void (*)(bool)> OnWaiting{nullptr};
	namespace
	{
		// How long a user's session lasts without being used, in seconds: what their roles say, else the settings, a day at the least.
		int64_t LifeOf(const Strata::FEnv& Env, st_id Uid)
		{
			const Host::FEnvPtr Theirs = Host::NewEnvAs(Uid);
			const int64_t Days = PlanOf(Owner(Theirs.get())).LoginDays;
			return std::max<int64_t>(1, Days ? Days : Env.Setting("session_days").AsInt()) * 24 * 3600;
		}

		// ---- the slowdown ------------------------------------------------------------------

		struct FLoginAttempts
		{
			int Failures = 0;
			int Inside = 0;  // attempts that arrived and are not answered yet
			double Last = 0; // the moment the last attempt to arrive could start
			std::mutex One;  // attempts on one key are checked one at a time
		};
		std::mutex GLoginMutex;
		std::unordered_map<std::string, std::shared_ptr<FLoginAttempts>> GLoginAttempts;
		int GWaiting[2] = {0, 0};        // others, known browsers
		std::map<st_id, int> GWaitingOf; // the known ones, by person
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
		std::shared_ptr<FLoginAttempts> TriesOf(const std::string& Key, double At)
		{
			if (!GLoginAttempts.contains(Key) && GLoginAttempts.size() >= GMostKeys && At - GSwept > SweepEvery) // untested (without "GLoginAttempts.size() >= GMostKeys"; > as >=): reading the table through sooner only takes longer
			{
				GSwept = At;
				// Never one that is being checked: it arrived a moment ago.
				std::erase_if(GLoginAttempts, [At](const auto& Entry)
				{
					return At - Entry.second->Last > ForgetAfter; // untested (> as >=): the very second it is over does not matter
				});
			}
			std::shared_ptr<FLoginAttempts>& Tries = GLoginAttempts[Key];
			if (!Tries)
			{
				Tries = std::make_shared<FLoginAttempts>();
			}
			return Tries;
		}

		// What came of an attempt. Half: the password was right and the code is still to come; that is
		// no failure, and no reason to forget the ones before it either.
		enum class EOutcome
		{
			Wrong,
			Half,
			Right,
		};

		// An attempt on `Key` is over: it no longer waits inside, and its outcome is counted. A
		// right one forgets the failures before it.
		void CountLoginAttempt(const std::string& Key, FLoginAttempts& Tries, EOutcome Outcome)
		{
			std::lock_guard Lock(GLoginMutex);
			const bool bOk = Outcome == EOutcome::Right;
			--Tries.Inside;
			Tries.Failures = bOk ? 0 : Tries.Failures + (Outcome == EOutcome::Wrong ? 1 : 0);
			if (bOk && !Tries.Inside) // untested (without "!Tries.Inside"): needs a right password to land while a wrong one still waits its turn
			{
				GLoginAttempts.erase(Key);
			}
		}

		// Waits `Wait` seconds in the place taken for it, and gives the place back.
		void WaitOut(double Wait, st_id Known)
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
			std::lock_guard Lock(GLoginMutex);
			--GWaiting[Known != 0];
			if (--GWaitingOf[Known] == 0)
			{
				GWaitingOf.erase(Known);
			}
		}

		// Runs one password check for `Key` after the delay earned by its earlier failures and by
		// the attempts that arrived before this one and are not answered yet: guesses sent together
		// wait one behind the other, as if each of the others had failed. The delay is fixed when
		// the attempt arrives, so what comes in after it cannot make it longer: someone guessing at
		// a login cannot keep its owner out. Nothing: too many attempts were already waiting, and
		// the check did not run. `Known`: whose it is, when they are logged in or were in this browser; else 0.
		std::optional<EOutcome> CheckPasswordSlowed(const std::string& Key, st_id Known, const std::function<EOutcome()>& Check)
		{
			const bool bKnown = Known != 0;
			double Wait = 0;
			std::shared_ptr<FLoginAttempts> Tries;
			{
				std::lock_guard Lock(GLoginMutex);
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
					if (GWaiting[bKnown] >= MostWaiting || (bKnown && GWaitingOf[Known] >= MostWaitingEach))
					{
						return std::nullopt;
					}
					++GWaiting[bKnown];
					++GWaitingOf[Known];
				}
				Tries->Last = Start;
				++Tries->Inside;
			}
			if (Wait > 0)
			{
				WaitOut(Wait, Known);
			}
			EOutcome Outcome = EOutcome::Wrong;
			try
			{
				std::lock_guard Turn(Tries->One);
				Outcome = Check();
			}
			catch (...) // untested: a check throws only when the database fails under it
			{
				CountLoginAttempt(Key, *Tries, EOutcome::Wrong); // untested: as above. A check that could not be made counts as one that failed
				throw;                                           // untested: as above
			}
			CountLoginAttempt(Key, *Tries, Outcome);
			return Outcome;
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
		bool IsPasswordRight(std::string_view Password, const std::string& Kept, bool& bReplace)
		{
			++GChecks;
			return Crypto::CheckPassword(Password, Kept, bReplace);
		}

		bool IsPasswordOf(const FRecordset& User, std::string_view Password, bool& bReplace)
		{
			const bool bMay = !User.IsEmpty() && User.Id() != 1 && User.Get("active").AsBool() && !Password.empty();
			const std::string Kept(bMay ? User.Get("password").AsStr() : std::string_view());
			return IsPasswordRight(Password, Kept.empty() ? NobodysPassword() : Kept, bReplace);
		}

		// ---- sessions ----------------------------------------------------------------------

		// A new row of res.users.session; returns the token it stands for. `TrustedUntil`: for a browser let off the second step.
		std::string Open(const Strata::FEnv& Env, st_id Uid, const char* Kind, int64_t Seconds, int64_t TrustedUntil = 0)
		{
			const std::string Token = Crypto::NewToken();
			const FDatetimeValue At = FDatetimeValue::Now();
			Base::Create(Env["res.users.session"], Env.Vals({{"user_id", FValue::Ref(Uid)},
			                                                 {"token_hash", Crypto::Sha256Hex(Token)},
			                                                 {"kind", Kind},
			                                                 {"last_seen", FValue(At)},
			                                                 {"trusted_until", TrustedUntil ? FValue(FDatetimeValue{TrustedUntil}) : FValue()},
			                                                 {"expires", FValue(FDatetimeValue{At.Micros + Seconds * Second})}}));
			return Token;
		}

		FRecordset Row(const Strata::FEnv& Env, std::string_view Token, const char* Kind)
		{
			return Token.empty() ? Env["res.users.session"]
			                     : Base::Search(Env["res.users.session"], FDomain{{"token_hash", ST_EQ, Crypto::Sha256Hex(Token)}, {"kind", ST_EQ, Kind}});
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

		// The browser a login comes from, when somebody logged in there before.
		struct FKnownBrowser
		{
			st_id Id = 0, Uid = 0;
			int64_t TrustedUntil = 0; // microseconds since 1970: a login there is not asked for a code before that
		};

		// What a check of a user rested on: the password kept, whether they may log in and must choose a password, as
		// `User` was read; and, read anew, their second step and whether the browser is still known.
		std::string RestsOn(const FRecordset& User, const FKnownBrowser& Browser = {})
		{
			FSystem SystemLogin;
			const bool bKnown = !SystemLogin.Env["res.users.session"].Browse({Browser.Id}).Exists().IsEmpty();
			const bool bTwoSteps = TwoFactor::IsOn(SystemLogin.Env, User.Id());
			return std::string(User.Get("password").AsStr()) + (User.Get("active").AsBool() ? " active" : " archived") + (User.Get("must_change_password").AsBool() ? " given" : " own") + (bTwoSteps ? " two steps" : " one step") + (bKnown ? " known" : " a stranger");
		}
		// Keeps a user to this transaction, and says whether what a check rested on is still so.
		bool StillRestsOn(const std::string& Was, const Strata::FEnv& Env, st_id Uid, const FKnownBrowser& Browser = {})
		{
			LockUser(Env, Uid);
			FSystem Now;
			return RestsOn(Now.Env["res.users"].Browse({Uid}), Browser) == Was;
		}

		// Keeps a password the user chose. Writing it ends every session of theirs (res.users'
		// write), so the one at work, of `Token`, starts anew under the token this leaves in Out.
		void Renew(Strata::FEnv& Env, const FRecordset& User, std::string_view Token, std::string_view New, FChange& Out)
		{
			const FRecordset Passkey = Row(Env, Token, "session").Related("passkey_id");
			const FValue OpenedBy = Passkey.IsEmpty() ? FValue() : FValue::Ref(Passkey.Id());
			Base::Write(User, Env.Vals({{"password", New}, {"must_change_password", false}}));
			Out.Token = Open(Env, User.Id(), "session", LifeOf(Env, User.Id()));
			Base::Write(Row(Env, Out.Token, "session"), Env.Vals({{"passkey_id", OpenedBy}}));
			Note(Env, User.Id(), "password_changed", User.Id());
			Env.Commit();
		}
		constexpr const char* SameAsBefore = "the new password is the old one";
	} // namespace

	void Note(const Strata::FEnv& System, st_id Uid, const char* What, st_id By)
	{
		Base::Create(System["res.users.history"], System.Vals({{"user_id", FValue::Ref(Uid)}, {"what", What}, {"by_id", By ? FValue::Ref(By) : FValue()}}));
	}

	void LockUser(const Strata::FEnv& System, st_id Uid)
	{
		// access: the system's own lookup, and nothing is read by it
		Core::Owner(System.Raw())->Store().LockRow("res_users", Uid);
	}

	void LockUsers(const Strata::FEnv& System, st_id One, st_id Other)
	{
		LockUser(System, std::min(One, Other));
		LockUser(System, std::max(One, Other));
	}

	FRecordset UserByLogin(const Strata::FEnv& Env, std::string_view Login)
	{
		return Login.empty() ? Env["res.users"] : Base::Search(Env["res.users"], FDomain{{"login", ST_EQ, Login}});
	}

	EResult WithOwnPassword(const FAsker& By, std::string_view Password, const std::function<void(Strata::FEnv&, const FRecordset&)>& Then)
	{
		EResult Right = EResult::Ok; // what comes of a right password
		const std::optional<EOutcome> Outcome = CheckPasswordSlowed("own\n" + std::to_string(By.Uid), By.Uid, [&]
		{
			FSystem SystemLogin;
			const FRecordset User = SystemLogin.Env["res.users"].Browse({By.Uid}).Exists();
			bool bReplace = false;
			if (!IsPasswordOf(User, Password, bReplace))
			{
				return EOutcome::Wrong;
			}
			// Checking takes a while, and the password may be another by now: whoever knew the old one is too late.
			const std::string Checked = RestsOn(User);
			LockUsers(SystemLogin.Env, By.Uid, By.About ? By.About : By.Uid);
			if (!StillRestsOn(Checked, SystemLogin.Env, By.Uid))
			{
				return EOutcome::Wrong;
			}
			if (Row(SystemLogin.Env, By.Token, "session").IsEmpty())
			{
				Right = EResult::LoggedOut;
			}
			else if (By.bAsManager && !Strata::FEnv(Host::NewEnvAs(By.Uid).get()).HasGroup("base.group_erp_manager"))
			{
				Right = EResult::NotAllowed;
			}
			else
			{
				Then(SystemLogin.Env, User);
			}
			return EOutcome::Right;
		});
		return !Outcome ? EResult::Busy : *Outcome == EOutcome::Right ? Right
		                                                              : EResult::Wrong;
	}

	void SetClock(std::function<double()> NowFn, std::function<void(double)> SleepFn, size_t Most)
	{
		std::lock_guard Lock(GLoginMutex);
		GNow = NowFn ? std::move(NowFn) : RealNow;
		GSleep = SleepFn ? std::move(SleepFn) : RealSleep;
		GMostKeys = Most;
		GSwept = 0;
		GLoginAttempts.clear();
	}

	size_t SlowedKeys()
	{
		std::lock_guard Lock(GLoginMutex);
		return GLoginAttempts.size();
	}

	uint64_t PasswordChecks()
	{
		return GChecks.exchange(0);
	}

	FWho BySession(std::string_view Token)
	{
		// speed: every request asks storage for its session and its user (two or three
		// statements). Remembering a session in the process for a few seconds would save them.
		FSystem SystemLogin;
		const FRecordset Session = Row(SystemLogin.Env, Token, "session");
		if (Session.IsEmpty())
		{
			return {};
		}
		const int64_t At = FDatetimeValue::Now().Micros;
		const int64_t Seen = Session.Get("last_seen").AsDatetime().Micros;
		const FRecordset User = Session.Related("user_id");
		const int64_t Life = LifeOf(SystemLogin.Env, User.Id());
		const bool bOver = At - Seen > Life * Second, bLongAgo = At - Seen > TouchSeconds * Second;
		if (bOver || !User.Get("active").AsBool())
		{
			Base::Unlink(Session);
			SystemLogin.Env.Commit();
			return {};
		}
		const bool bSetUp = !Session.Related("passkey_id").IsEmpty() || !TwoFactor::MustSetUp(SystemLogin.Env, User.Id()); // a passkey is a second step itself
		FWho Who{User.Id(), User.Get("must_change_password").AsBool(), !bSetUp, false, false, {}};
		const FValue Kept = Session.Get("companies");
		if (!Kept.IsNull())
		{ // written by KeepCompanies alone: a list of ids
			Who.Companies = nlohmann::json::parse(Kept.AsStr()).get<std::vector<st_id>>();
		}
		if (bLongAgo)
		{
			Who.bNoted = true;
			Base::Write(Session, SystemLogin.Env.Vals({{"last_seen", FValue(FDatetimeValue{At})}, {"expires", FValue(FDatetimeValue{At + Life * Second})}}));
			SystemLogin.Env.Commit();
		}
		return Who;
	}

	FWho ByKey(std::string_view Key)
	{
		FSystem SystemLogin;
		const FRecordset Rows = Base::Search(SystemLogin.Env["res.users.apikeys"], FDomain{{"index", ST_EQ, Key.substr(0, 8)}});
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
			return FWho{User.Id(), false, false, true, false, {}};
		}
		return {};
	}

	namespace
	{
		FKnownBrowser KnownBrowser(std::string_view Device)
		{
			FSystem SystemLogin;
			const int64_t Now = FDatetimeValue::Now().Micros;
			const FRecordset Known = Row(SystemLogin.Env, Device, "device");
			// untested: to the microsecond
			const bool bLasts = !Known.IsEmpty() && Known.Get("expires").AsDatetime().Micros > Now;
			if (!bLasts)
			{
				return {};
			}
			const FValue Until = Known.Get("trusted_until");
			// untested (> as >=): to the microsecond
			const bool bTrusted = !Until.IsNull() && Until.AsDatetime().Micros > Now;
			return {Known.Id(), Known.Related("user_id").Id(), bTrusted ? Until.AsDatetime().Micros : 0};
		}
		// The same, when it is this user who logged in there before: whom a name is close to is not enough.
		FKnownBrowser KnownBrowserOf(std::string_view Device, st_id Uid)
		{
			const FKnownBrowser Browser = KnownBrowser(Device);
			return Browser.Uid == Uid ? Browser : FKnownBrowser{};
		}

		// Opens a session for a user who said everything that was asked of them, and makes the browser known. The user is
		// kept to this transaction, and it was looked at since whether all of it still holds: a login under way does not
		// outlive the password it gave.
		void LetIn(Strata::FEnv& Env, const FRecordset& User, const FKnownBrowser& Browser, int64_t TrustedUntil, FLogin& Out)
		{
			const FRecordset Rows = Env["res.users.session"];
			Base::Unlink(Base::Search(Rows, FDomain{{"user_id", ST_EQ, FValue::Ref(User.Id())}, {"expires", ST_LT, FValue(FDatetimeValue::Now())}}));
			Base::Unlink(Rows.Browse({Browser.Id}).Exists());
			Out.Who = FWho{User.Id(), User.Get("must_change_password").AsBool(), TwoFactor::MustSetUp(Env, User.Id()), false, false, {}};
			Out.Token = Open(Env, User.Id(), "session", LifeOf(Env, User.Id()));
			Out.Device = Open(Env, User.Id(), "device", DeviceSeconds, TrustedUntil);
			Base::Write(Row(Env, Out.Token, "session"), Env.Vals({{"device_id", FValue::Ref(Row(Env, Out.Device, "device").Id())}}));
		}
	} // namespace

	void LetInByPasskey(Strata::FEnv& System, const FRecordset& User, std::string_view Device, st_id PasskeyId, FLogin& Out)
	{
		const FKnownBrowser Browser = KnownBrowserOf(Device, User.Id());
		LetIn(System, User, Browser, Browser.TrustedUntil, Out);
		Out.Who.bMustSetUp = false;
		Base::Write(Row(System, Out.Token, "session"), System.Vals({{"passkey_id", FValue::Ref(PasskeyId)}}));
		System.Commit();
	}

	void EndLoginsBy(const Strata::FEnv& System, st_id PasskeyId, std::string_view Token)
	{
		const FRecordset Opened = Base::Search(System["res.users.session"], FDomain{{"passkey_id", ST_EQ, FValue::Ref(PasskeyId)}}) - Row(System, Token, "session");
		Base::Unlink(Opened.Mapped("device_id") | Opened);
	}

	bool IsStillLoggedIn(const Strata::FEnv& System, st_id Uid, std::string_view Token)
	{
		LockUser(System, Uid);
		return !Row(System, Token, "session").IsEmpty();
	}

	// Whose login this is, when the browser of a device token is one it was used in before; else 0.
	static st_id KnownIn(std::string_view Device, std::string_view Login)
	{
		const FKnownBrowser Browser = KnownBrowser(Device);
		FSystem SystemLogin;
		const FRecordset User = UserByLogin(SystemLogin.Env, Login);
		return Browser.Id && !User.IsEmpty() && User.Id() == Browser.Uid ? Browser.Uid : 0;
	}

	FLogin Login(const FAttempt& Attempt)
	{
		FLogin Out;
		const std::string Name = Lower(Attempt.Login);
		// A browser that logged in as this user before has a counter of its own, so a flood of
		// wrong guesses from elsewhere does not delay the user at their own browser.
		const st_id Known = KnownIn(Attempt.Device, Attempt.Login);
		// untested: any text that tells logins apart does; this one is as short for a name of any length
		const std::string Key = Known ? "device\n" + Crypto::Sha256Hex(Attempt.Device) : "login\n" + Crypto::Sha256Hex(Name);
		const std::optional<EOutcome> Outcome = CheckPasswordSlowed(Key, Known, [&]
		{
			FSystem SystemLogin;
			const FRecordset User = UserByLogin(SystemLogin.Env, Attempt.Login);
			// Looked up here, after the delay: the browser may have been forgotten meanwhile.
			const FKnownBrowser Browser = KnownBrowserOf(Attempt.Device, User.IsEmpty() ? 0 : User.Id());
			bool bReplace = false;
			if (!IsPasswordOf(User, Attempt.Password, bReplace))
			{
				return EOutcome::Wrong;
			}
			const std::string Checked = RestsOn(User, Browser);
			Out.Result = Browser.TrustedUntil ? EResult::Ok : TwoFactor::Check(SystemLogin.Env, User.Id(), Attempt.Code, Browser.Id != 0);
			if (Out.Result != EResult::Ok)
			{
				return Out.Result == EResult::CodeWrong ? EOutcome::Wrong : EOutcome::Half;
			}
			// Only a code that was looked at begins the ninety days: a trusted browser is asked for none.
			const bool bTrustNow = Attempt.bTrust && !Browser.TrustedUntil && TwoFactor::IsOn(SystemLogin.Env, User.Id());
			const int64_t TrustedUntil = bTrustNow ? FDatetimeValue::Now().Micros + TwoFactor::TrustSeconds * Second : Browser.TrustedUntil;
			if (!StillRestsOn(Checked, SystemLogin.Env, User.Id(), Browser))
			{
				Out.Result = EResult::Wrong;
				return EOutcome::Wrong;
			}
			if (bReplace)
			{ // kept the way Odoo keeps it, or with older costs: it is kept anew now that it is known
				Base::Write(User, SystemLogin.Env.Vals({{"password", Attempt.Password}}));
			}
			LetIn(SystemLogin.Env, User, Browser, TrustedUntil, Out);
			SystemLogin.Env.Commit();
			return EOutcome::Right;
		});
		Out.Result = Outcome ? Out.Result : EResult::Busy;
		return Out;
	}

	// The row of a login or browser, its user kept to this transaction before it is read (LockUser): somebody may be
	// logging in with it, or changing their password in it, at this moment.
	static FRecordset KeptRow(const Strata::FEnv& System, const FDomain& Which)
	{
		const FSystem Before;
		const FRecordset There = Base::Search(Before.Env["res.users.session"], Which);
		if (!There.IsEmpty())
		{
			LockUser(System, There.Related("user_id").Id());
		}
		return Base::Search(System["res.users.session"], Which);
	}
	static FRecordset KeptLogin(const Strata::FEnv& System, std::string_view Token)
	{
		return KeptRow(System, {{"token_hash", ST_EQ, Crypto::Sha256Hex(Token)}, {"kind", ST_EQ, "session"}});
	}

	void Logout(std::string_view Token)
	{
		FSystem SystemLogin;
		Base::Unlink(KeptLogin(SystemLogin.Env, Token));
		SystemLogin.Env.Commit();
	}

	void KeepCompanies(std::string_view Token, const std::vector<st_id>& Companies)
	{
		FSystem SystemLogin;
		Base::Write(Row(SystemLogin.Env, Token, "session"), SystemLogin.Env.Vals({{"companies", FValue(nlohmann::json(Companies).dump())}}));
		SystemLogin.Env.Commit();
	}

	int64_t SessionLife(st_id Uid)
	{
		FSystem SystemLogin;
		return LifeOf(SystemLogin.Env, Uid);
	}

	namespace
	{
		// The first of the words a browser's description holds, under the name people know it by.
		const char* NamedIn(std::string_view Agent, std::initializer_list<std::pair<const char*, const char*>> Words)
		{
			for (const auto& [Word, Name] : Words)
			{
				if (Agent.find(Word) != std::string_view::npos)
				{
					return Name;
				}
			}
			return "";
		}

		// The logins of a user that have not ended, the last used first.
		FRecordset OpenRows(const Strata::FEnv& Env, st_id Uid)
		{
			const int64_t Since = FDatetimeValue::Now().Micros - LifeOf(Env, Uid) * Second;
			return Base::Search(Env["res.users.session"], FDomain{{"user_id", ST_EQ, FValue::Ref(Uid)}, {"kind", ST_EQ, "session"}, {"last_seen", ST_GE, FValue(FDatetimeValue{Since})}}.OrderBy("last_seen desc, id desc"));
		}

		// The browsers that are trusted to come back without a code.
		FRecordset TrustedRows(const Strata::FEnv& Env, st_id Uid)
		{
			return Base::Search(Env["res.users.session"], FDomain{{"user_id", ST_EQ, FValue::Ref(Uid)}, {"kind", ST_EQ, "device"}, {"trusted_until", ST_GT, FValue(FDatetimeValue::Now())}}.OrderBy("last_seen desc, id desc"));
		}
	} // namespace

	void NoteWhere(std::string_view Token, std::string_view Agent, std::string_view Address)
	{
		FSystem SystemLogin;
		// Most browsers name others they are like as well: the order says which name is their own.
		const char* const Browser = NamedIn(Agent, {{"Edg", "Edge"}, {"OPR/", "Opera"}, {"Firefox/", "Firefox"}, {"FxiOS/", "Firefox"}, {"Chrome/", "Chrome"}, {"CriOS/", "Chrome"}, {"Safari/", "Safari"}});
		const char* const System = NamedIn(Agent, {{"Windows", "Windows"}, {"Android", "Android"}, {"iPhone", "iPhone"}, {"iPad", "iPad"}, {"Macintosh", "Mac"}, {"Linux", "Linux"}});
		const FRecordset Made = KeptLogin(SystemLogin.Env, Token);
		Base::Write(Made | Made.Related("device_id"), SystemLogin.Env.Vals({{"browser", Browser}, {"system", System}, {"address", Address}}));
		SystemLogin.Env.Commit();
	}

	std::vector<FOpenLogin> OpenLogins(st_id Uid, std::string_view Token)
	{
		FSystem SystemLogin;
		if (Uid <= 1 || SystemLogin.Env["res.users"].Browse({Uid}).Exists().IsEmpty())
		{ // the system itself, and nobody at all
			return {};
		}
		const FRecordset Open = OpenRows(SystemLogin.Env, Uid), This = Row(SystemLogin.Env, Token, "session"), Trusted = TrustedRows(SystemLogin.Env, Uid);
		const FRecordset Rows = Open | (Trusted - Open.Mapped("device_id"));
		const auto Text = [](const FRecordset& One, const char* Name)
		{
			const FValue Value = One.Get(Name);
			return Value.IsNull() ? std::string() : std::string(Value.AsStr());
		};
		std::vector<FOpenLogin> Out;
		for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
		{
			const FRecordset One = Rows[Index], Browser = Index < Open.Num() ? One.Related("device_id") : One;
			const int64_t Until = Trusted.Contains(Browser.Id()) ? Browser.Get("trusted_until").AsDatetime().Micros : 0;
			Out.push_back({One.Id(), Text(One, "browser"), Text(One, "system"), Text(One, "address"), One.Get("create_date").AsDatetime().Micros, One.Get("last_seen").AsDatetime().Micros, !This.IsEmpty() && One.Id() == This.Id(), Until, Index >= Open.Num()});
		}
		return Out;
	}

	bool EndLogin(st_id Uid, st_id LoginId, bool bAny)
	{
		FSystem SystemLogin;
		const FRecordset One = KeptRow(SystemLogin.Env, {{"id", ST_EQ, LoginId}});
		const bool bShown = !One.IsEmpty() && (One.Get("kind").AsStr() == "session" || TrustedRows(SystemLogin.Env, One.Related("user_id").Id()).Contains(One.Id()));
		if (!bShown || (!bAny && One.Related("user_id").Id() != Uid))
		{
			return false;
		}
		Base::Unlink(One.Related("device_id") | One); // the browser is a stranger again: trusted no longer
		SystemLogin.Env.Commit();
		return true;
	}

	size_t EndOtherLogins(st_id Uid, std::string_view Token)
	{
		FSystem SystemLogin;
		LockUser(SystemLogin.Env, Uid);
		const FRecordset This = Row(SystemLogin.Env, Token, "session");
		const size_t Open = (OpenRows(SystemLogin.Env, Uid) - This).Num();
		// Those that have ended by themselves go too: with a longer life for logins they would be good again. And every
		// other browser is a stranger again: none is trusted to come back without a code.
		Base::Unlink(Base::Search(SystemLogin.Env["res.users.session"], FDomain{{"user_id", ST_EQ, FValue::Ref(Uid)}}) - This - This.Related("device_id"));
		SystemLogin.Env.Commit();
		return Open;
	}

	// Why a text is not acceptable as a user's new password; empty when it is.
	static std::string PasswordProblem(const Strata::FEnv& Env, std::string_view Login, std::string_view New)
	{
		// What the settings ask for, and never under MinPassword whatever is kept there.
		const size_t Least = static_cast<size_t>(std::max<int64_t>(MinPassword, Env.Setting("password_minlength").AsInt()));
		const size_t Characters = static_cast<size_t>(std::count_if(New.begin(), New.end(), [](unsigned char Character)
		{
			return (Character & 0xC0) != 0x80; // a UTF-8 character's first byte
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

	FChange ChangePassword(const FAsker& By, std::string_view Old, std::string_view New)
	{
		FChange Out;
		Out.Result = WithOwnPassword(By, Old, [&](Strata::FEnv& Env, const FRecordset& User)
		{
			Out.Why = New == Old ? SameAsBefore : PasswordProblem(Env, User.Get("login").AsStr(), New);
			if (Out.Why.empty())
			{
				Renew(Env, User, By.Token, New, Out);
			}
		});
		return Settled(Out);
	}

	FChange ChooseFirstPassword(st_id Uid, std::string_view Token, std::string_view New)
	{
		FChange Out;
		Out.Result = EResult::Refused;
		FSystem SystemLogin;
		const FRecordset User = SystemLogin.Env["res.users"].Browse({Uid}).Exists();
		if (User.IsEmpty() || !User.Get("must_change_password").AsBool())
		{ // read here, not taken from the request: without the old password nobody else's is changed
			Out.Why = "this password was chosen already: log in with it";
			return Out;
		}
		Out.Why = PasswordProblem(SystemLogin.Env, User.Get("login").AsStr(), New);
		bool bReplace = false;
		if (Out.Why.empty() && IsPasswordOf(User, New, bReplace))
		{
			Out.Why = SameAsBefore;
		}
		// Their login ended with the password it was made with: only whoever came in by the one that counts now goes on.
		if (Out.Why.empty() && (!StillRestsOn(RestsOn(User), SystemLogin.Env, Uid) || Row(SystemLogin.Env, Token, "session").IsEmpty()))
		{
			Out.Why = "this password was changed meanwhile: log in again";
		}
		if (Out.Why.empty())
		{
			Renew(SystemLogin.Env, User, Token, New, Out);
			Out.Result = EResult::Ok;
		}
		return Out;
	}

	FChange GivePassword(const FAsker& By, std::string_view OwnPassword, st_id ToUid, std::string_view New)
	{
		FChange Out;
		Out.Result = WithOwnPassword({By.Uid, By.Token, true, ToUid}, OwnPassword, [&](Strata::FEnv& Env, const FRecordset&)
		{
			const FRecordset User = Env["res.users"].Browse({ToUid}).Exists();
			Out.Why = User.IsEmpty() || ToUid == 1 ? "there is no such user who can log in" : PasswordProblem(Env, User.Get("login").AsStr(), New);
			if (Out.Why.empty())
			{
				Base::Write(User, Env.Vals({{"password", New}, {"must_change_password", true}}));
				Note(Env, ToUid, "password_given", By.Uid);
				Env.Commit();
			}
		});
		return Settled(Out);
	}

	std::string MadeUpPassword()
	{
		return Crypto::Hex(Crypto::RandomBytes(8));
	}

	bool SetPassword(std::string_view Login, std::string_view New, std::string& ErrorText)
	{
		FSystem SystemLogin;
		const FRecordset User = UserByLogin(SystemLogin.Env, Login);
		if (User.IsEmpty() || User.Id() == 1)
		{
			ErrorText = "there is no user with the login '" + std::string(Login) + "' who can log in";
			return false;
		}
		ErrorText = PasswordProblem(SystemLogin.Env, Login, New);
		if (!ErrorText.empty())
		{
			return false;
		}
		LockUser(SystemLogin.Env, User.Id());
		Base::Write(User, SystemLogin.Env.Vals({{"password", New}, {"must_change_password", false}}));
		Note(SystemLogin.Env, User.Id(), "password_set", 0);
		SystemLogin.Env.Commit();
		return true;
	}

	FKey NewKey(const FAsker& By, std::string_view Password, std::string_view Name, int64_t Expires)
	{
		FKey Out;
		Out.Result = WithOwnPassword(By, Password, [&](Strata::FEnv& Env, const FRecordset&)
		{
			// 20 random bytes, as Odoo's keys: long enough that its plain SHA-256 cannot be guessed
			// back, so checking a key at every request stays cheap.
			Out.Key = Crypto::Hex(Crypto::RandomBytes(20));
			Out.Id = Base::Create(Env["res.users.apikeys"], Env.Vals({{"name", Name},
			                                                          {"user_id", FValue::Ref(By.Uid)},
			                                                          {"index", std::string_view(Out.Key).substr(0, 8)},
			                                                          {"key", "$sha256$" + Crypto::Sha256Hex(Out.Key)},
			                                                          {"expiration_date", Expires ? FValue(FDatetimeValue{Expires}) : FValue()}}))
			             .Id();
			Note(Env, By.Uid, "key_made", By.Uid);
			Env.Commit();
		});
		return Out;
	}

	std::vector<FKey> Keys(st_id Uid)
	{
		FSystem SystemLogin;
		const FRecordset Rows = Base::Search(SystemLogin.Env["res.users.apikeys"], FDomain{{"user_id", ST_EQ, FValue::Ref(Uid)}}.OrderBy("id"));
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
		FSystem SystemLogin;
		const FRecordset Key = SystemLogin.Env["res.users.apikeys"].Browse({KeyId}).Exists();
		if (Key.IsEmpty() || (!bAny && Key.Related("user_id").Id() != Uid))
		{
			return false;
		}
		Note(SystemLogin.Env, Key.Related("user_id").Id(), "key_revoked", Uid);
		Base::Unlink(Key);
		SystemLogin.Env.Commit();
		return true;
	}
} // namespace Strata::Core::Auth
