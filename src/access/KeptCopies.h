// The access tables and the settings are kept in memory as copies, and the database is the truth: whether a copy made
// earlier, by this environment or another, still holds.
#pragma once

#include "access/AccessPlan.h"
#include "records/Database.h"

#include <memory>

namespace Strata::Core
{

	// The state of those tables as an environment sees it now.
	class FTablesNow
	{
	public:
		explicit FTablesNow(FEnv* InEnv)
			: Env(InEnv), Generation(InEnv->OwningDatabase->Access.Generation()), Noted(InEnv->Transaction.NotedChanges())
		{
		}
		// Whether there is a copy and it says what the tables say now. While this transaction has changed them itself its own copy holds.
		template <class FCopy>
		bool StillHolds(const std::shared_ptr<const FCopy>& Copy) const
		{
			// An environment opened before an install may meet the settings of after it: reading them a second time costs only time.
			// untested (without "Env->Access.IsWritten()"): the plan would be worked out again at every question, to the same end
			return Copy && Copy->MadeFrom.ModelRegistry == Env->ModelRegistry.get() && (Env->Access.IsWritten() || (Copy->MadeFrom.Generation == Generation && Copy->MadeFrom.Noted == Noted));
		}
		// What a copy made now is made from.
		FTablesSeen Seen() const
		{
			return {Generation, Noted, Env->ModelRegistry.get()};
		}

	private:
		FEnv* Env;
		uint64_t Generation;
		const std::string& Noted;
	};

} // namespace Strata::Core
