// The transaction of an environment: the connection it goes over, the savepoints set in it, and the records that are there
// for as long as it lasts.
#pragma once

#include "storage/Store.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace Strata::Core
{

	struct FDatabase;
	struct FModelClass;

	class FTransaction
	{
	public:
		explicit FTransaction(FDatabase* In)
			: Database(In)
		{
		}
		FTransaction(const FTransaction&) = delete;
		FTransaction& operator=(const FTransaction&) = delete;

		// The connection, with the transaction open on it: both start at the first use of storage and last until End().
		IStore& Store();
		bool IsOpen() const
		{
			return bOpen;
		}
		// When it began: every record it touches gets this time.
		int64_t BeganAt() const
		{
			return Began;
		}
		// The database is the truth, and rights and settings kept in memory are copies: what it had noted of changes to them
		// when the transaction began says whether they still hold (IStore::ChangesNoted).
		const std::string& NotedChanges()
		{
			// untested (always so): the connection it has is the one it gets
			if (!bOpen)
			{
				Store();
			}
			return Noted;
		}
		// Commits it, or takes back all of it, and hands the connection back for other environments to use.
		void End(bool bKeep);
		// From now on, in this transaction and those after it, a statement that takes longer is stopped (IStore::LimitTime).
		void LimitTime(int Milliseconds);
		// Throws while it is lent or borrowed: neither side may end it under the other, which would go on with no transaction.
		void RequireUnshared() const;

		// Sets a savepoint and gives its number, never 0.
		uint32_t SetSavepoint();
		// The number of the one set last, open or not; 0: none was. Whatever is done now is undone by going back to that one or
		// to one before it.
		uint32_t LatestSavepoint() const
		{
			return LastSavepoint;
		}
		// The savepoint with this number is done with, and so are those set after it. Gives its name, which RollbackTo() and
		// Release() take; throws when it is not open any more.
		std::string CloseSavepoint(uint32_t Number);
		void RollbackTo(const std::string& Savepoint)
		{
			Connection->RollbackTo(Savepoint);
		}
		void Release(const std::string& Savepoint)
		{
			Connection->Release(Savepoint);
		}

		// Another environment goes on in this transaction, on this connection, until it is taken back: nothing else reaches
		// storage from here meanwhile.
		void LendTo(FTransaction& Borrower);
		void TakeBack(FTransaction& Borrower);

		// Records that are there until the transaction ends: it made them, or the database let a row link to them and keeps
		// them since. A link to one cannot be refused.
		bool IsThere(const FModelClass* Model, st_id Id) const;
		void NoteThere(const FModelClass* Model, st_id Id);
		void ForgetThere()
		{
			There.clear();
		}
		// Some of this model's were deleted.
		void ForgetThere(const FModelClass* Model);

	private:
		FDatabase* Database;
		std::unique_ptr<IStore> Connection;
		bool bOpen = false;
		bool bLent = false;
		bool bBorrowed = false;
		int64_t Began = 0;
		int TimeLimit = 0;       // milliseconds a statement may take; 0: no limit
		uint64_t TablesThen = 0; // how often tables had gone when the connection was taken (FConnections)
		std::string Noted;
		std::vector<uint32_t> Savepoints; // the open ones, oldest first
		uint32_t LastSavepoint = 0;
		std::vector<std::unordered_set<st_id>> There; // by the model's place in the registry
	};

} // namespace Strata::Core
