// What a new database starts with that is not in a data file (FirstInstall.cpp): base's users, and what people change.
#pragma once

#include "records/Environment.h"

namespace Strata::Core
{
	// What a new database gets that is not in a data file, because people change it: the first company, which currencies are in use.
	void BaseFirstInstall(const Strata::FEnv& Env);
	// Whether base still has to make its users: res_users is empty (a new database, or one made before
	// there were users). Read from the users themselves, not from an external id; users without user 1
	// (the system) throw, as everything the system does would name a user who is not there.
	bool NeedsBaseUsers(const Strata::FEnv& Env);
	// The system user (id 1, base.user_root, who never logs in) and the first administrator (id 2,
	// base.user_admin, password "admin" to be changed at the first login), when NeedsBaseUsers.
	// Records made before there is one name no one as their maker (uid 0).
	void BaseUsers(FEnv& Env);
	// review: fable: the public user (base.user_public, Odoo's): whoever is not logged in works as this user, archived, with
	// no password and only the Public role, so it never logs in and reads only what record rules let the public read. Made
	// when base is set up and missing, in a new database and in one from before it existed alike.
	void PublicUser(FEnv& Env);
} // namespace Strata::Core
