// Strata: what the files that check who somebody is share (Auth.cpp, TwoFactor.cpp, Passkeys.cpp).
#pragma once
#include "Auth.h"
#include "Core.h"

#include <Strata/Host.h>

#include <functional>

namespace Strata::Core::Auth
{
	constexpr int64_t Second = 1000000; // microseconds

	// An environment of the system's, for the lookups that come before there is a user.
	struct FSystem
	{
		Host::FEnvPtr Handle = Host::NewEnv();
		Strata::FEnv Env{Handle.get()};
	};

	// Keeps a user to this transaction until it ends: what decides whether somebody is let in (the password, the
	// second step, the logins) is changed and used by one at a time.
	void LockUser(const Strata::FEnv& System, st_id Uid);
	// Keeps two, always in the same order: each of them may be doing the same to the other at this moment.
	void LockUsers(const Strata::FEnv& System, st_id One, st_id Other);

	// The user with a login, archived ones apart; empty when there is none.
	FRecordset UserByLogin(const Strata::FEnv& Env, std::string_view Login);

	// Writes down what was done to the way a user logs in, and by whom (0: nobody in particular).
	void Note(const Strata::FEnv& System, st_id Uid, const char* What, st_id By);
	// Opens a session for a user whose passkey was right, kept with LockUser before that was looked at. `Device`: the
	// device token their browser sent.
	void LetInByPasskey(Strata::FEnv& System, const FRecordset& User, std::string_view Device, st_id PasskeyId, FLogin& Out);
	// Logs out whoever came in by a passkey, and makes their browsers strangers again; the session of `Token` stays, as
	// one that gave no second step.
	void EndLoginsBy(const Strata::FEnv& System, st_id PasskeyId, std::string_view Token);
	// Keeps the user to this transaction (LockUser), and says whether the session of `Token` is still open: what is
	// added to the ways a user logs in does not outlive a password that was changed meanwhile.
	bool IsStillLoggedIn(const Strata::FEnv& System, st_id Uid, std::string_view Token);

	// A check of a user's own password once they are logged in (to change it, to make a key, to
	// give someone else a password), counted apart from the login's, so that wrong guesses from
	// outside do not delay them. `Then` runs, as the system, when the password was right and still is: nobody
	// changes it before `Then` has saved what it does (LockUser). Nor does it run for a login that was ended while it waited.
	EResult WithOwnPassword(const FAsker& By, std::string_view Password, const std::function<void(Strata::FEnv&, const FRecordset&)>& Then);
} // namespace Strata::Core::Auth
