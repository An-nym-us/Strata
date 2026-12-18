// Strata: logging in: the password, the second step, and the session that is opened.
#include "login/Auth.h"

#include "basics/Crypto.h"
#include "login/AuthParts.h"
#include "login/LoginSlowdown.h"
#include "login/TwoFactor.h"

#include <Strata/BaseModels.h>

namespace Strata::Core::Auth
{
	namespace
	{
		// Opens a session for a user who said everything that was asked of them, and makes the browser known. The user is
		// kept to this transaction, and it was looked at since whether all of it still holds: a login under way does not
		// outlive the password it gave.
		void LetIn(Strata::FEnv& Env, const FRecordset& User, const FKnownBrowser& Browser, int64_t TrustedUntil, FLogin& Out)
		{
			const FRecordset All = Env["res.users.session"];
			Base::Unlink(Base::Search(All, FDomain{{"user_id", ST_EQ, FValue::Ref(User.Id())}, {"expires", ST_LT, FValue(FDatetimeValue::Now())}}));
			Base::Unlink(All.Browse({Browser.Id}).Exists());
			Out.Who = FWho{User.Id(), User.Get("must_change_password").AsBool(), TwoFactor::MustSetUp(Env, User.Id()), false, false, {}};
			const FSessionRows Sessions(Env);
			Out.Token = Sessions.AddLogin(User.Id());
			Out.Device = Sessions.AddBrowser(User.Id(), TrustedUntil);
			Base::Write(Sessions.Login(Out.Token), Env.Vals({{"device_id", FValue::Ref(Sessions.Browser(Out.Device).Id())}}));
		}

		// Whose login this is, when the browser of a device token is one it was used in before; else 0.
		st_id KnownIn(std::string_view Device, std::string_view Login)
		{
			const FKnownBrowser Browser = KnownBrowser(Device);
			FSystem SystemLogin;
			const FRecordset User = UserByLogin(SystemLogin.Env, Login);
			return Browser.Id && !User.IsEmpty() && User.Id() == Browser.Uid ? Browser.Uid : 0;
		}
	} // namespace

	void LetInByPasskey(Strata::FEnv& System, const FRecordset& User, std::string_view Device, st_id PasskeyId, FLogin& Out)
	{
		const FKnownBrowser Browser = KnownBrowserOf(Device, User.Id());
		LetIn(System, User, Browser, Browser.TrustedUntil, Out);
		Out.Who.bMustSetUp = false;
		Base::Write(FSessionRows(System).Login(Out.Token), System.Vals({{"passkey_id", FValue::Ref(PasskeyId)}}));
		System.Commit();
	}

	FLogin Login(const FAttempt& Attempt)
	{
		FLogin Out;
		// A browser that logged in as this user before has a counter of its own, so a flood of
		// wrong guesses from elsewhere does not delay the user at their own browser.
		const st_id Known = KnownIn(Attempt.Device, Attempt.Login);
		// untested: any text that tells logins apart does; this one is as short for a name of any length
		const std::string Key = Known ? "device\n" + Crypto::Sha256Hex(Attempt.Device) : "login\n" + Crypto::Sha256Hex(Attempt.Login); // as the login is looked up: case and all (F18)
		const std::optional<EOutcome> Outcome = Slowdown().Check(Key, Known, Attempt.From, [&]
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
			const FUserAsChecked Checked(User, Browser);
			Out.Result = Browser.TrustedUntil ? EResult::Ok : TwoFactor::Check(SystemLogin.Env, User.Id(), Attempt.Code, Browser.Id != 0);
			if (Out.Result != EResult::Ok)
			{
				return Out.Result == EResult::CodeWrong ? EOutcome::Wrong : EOutcome::Half;
			}
			// Only a code that was looked at begins the ninety days: a trusted browser is asked for none.
			const bool bTrustNow = Attempt.bTrust && !Browser.TrustedUntil && TwoFactor::IsOn(SystemLogin.Env, User.Id());
			const int64_t TrustedUntil = bTrustNow ? FDatetimeValue::Now().Micros + TwoFactor::TrustSeconds * Second : Browser.TrustedUntil;
			if (!Checked.StillHolds(SystemLogin.Env))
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
} // namespace Strata::Core::Auth
