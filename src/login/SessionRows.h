// Strata: what is kept of the places people are logged in at (res.users.session), for the files that let somebody in or
// shut them out: the logins, and the browsers somebody logged in with before.
#pragma once
#include "records/Environment.h"

#include <Strata/Sdk.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace Strata::Core::Auth
{
	// The browser a login comes from, when somebody logged in there before.
	struct FKnownBrowser
	{
		st_id Id = 0, Uid = 0;
		int64_t TrustedUntil = 0; // microseconds since 1970: a login there is not asked for a code before that
	};
	// The browser of a device token, when it is known still; else none.
	FKnownBrowser KnownBrowser(std::string_view Device);
	// The same, when it is this user who logged in there before: whom a name is close to is not enough.
	FKnownBrowser KnownBrowserOf(std::string_view Device, st_id Uid);

	// The logins and the known browsers as an environment of the system's sees them. It has to outlive this.
	class FSessionRows
	{
	public:
		explicit FSessionRows(const Strata::FEnv& InSystem)
			: System(InSystem)
		{
		}
		// The row of a login's token, and of a browser's; empty when there is none.
		FRecordset Login(std::string_view Token) const;
		FRecordset Browser(std::string_view Device) const;
		// The same login, its user kept to this transaction before it is read (LockUser): somebody may be
		// logging in with it, or changing their password in it, at this moment.
		FRecordset KeptLogin(std::string_view Token) const;
		// The login or browser of this number, kept in the same way.
		FRecordset Kept(st_id Id) const;
		// The logins of a user that have not ended, the last used first.
		FRecordset OpenOf(st_id Uid) const;
		// The browsers of theirs that are trusted to come back without a code.
		FRecordset TrustedOf(st_id Uid) const;

		// Opens a login for a user, or keeps a browser of theirs as known; returns the token it is known by from now on.
		// `TrustedUntil`: for a browser let off the second step.
		std::string AddLogin(st_id Uid) const;
		std::string AddBrowser(st_id Uid, int64_t TrustedUntil) const;
		// How long a user's login lasts without being used, in seconds: what their roles say, else the settings, a day at the least.
		int64_t LifeOf(st_id Uid) const;

	private:
		FRecordset OfToken(std::string_view Token, const char* Kind) const;
		FRecordset KeptWhere(const FDomain& Which) const;
		std::string Add(st_id Uid, const char* Kind, int64_t Seconds, int64_t TrustedUntil) const;
		const Strata::FEnv& System;
	};
} // namespace Strata::Core::Auth
