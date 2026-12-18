// How a store's statements run: the rows held back go out before each, so that every statement sees them.
#pragma once

#include "storage/PostgresConnection.h"
#include "storage/PostgresHeldRows.h"

#include <string>

namespace Strata::Core
{

	class FStatements
	{
	public:
		FStatements(FPostgresConnection& InConnection, FHeldRows& InHeld)
			: Connection(InConnection), Held(InHeld)
		{
		}

		// As the connection's own (FPostgresConnection).
		void RunStatement(const FSql& Sql, const char* Doing)
		{
			Held.Send();
			Connection.RunStatement(Sql, Doing);
		}
		FQueryResult RunPrepared(const FSql& Sql, const FParams& Params, const char* Doing, bool bBinary = false)
		{
			Held.Send();
			return Connection.RunPrepared(Sql, Params, Doing, bBinary);
		}

		// For changes to tables and to the list of installed apps. A table that an
		// open environment is working on cannot be changed; rather than wait for it
		// for ever, the change gives up after a while.
		template <class F>
		void InTransaction(F&& Body)
		{
			RunStatement("BEGIN", "starting a transaction");
			try
			{
				RunStatement("SET LOCAL lock_timeout = '10s'", "starting a transaction");
				Body();
			}
			catch (const std::exception& Exception)
			{
				Connection.TryStatement("ROLLBACK");
				const auto* const Refusal = dynamic_cast<const FStoreRefusal*>(&Exception);
				if (Refusal && Refusal->Kind == "55P03") // the lock was waited for long enough
				{
					throw FError(std::string(Exception.what()) + " (an open environment is using that table: commit or close it, then try again)");
				}
				throw;
			}
			RunStatement("COMMIT", "committing");
		}

	private:
		FPostgresConnection& Connection;
		FHeldRows& Held;
	};

} // namespace Strata::Core
