// The transaction of an environment: its start, its savepoints, its end, and lending it to another environment.
#include "records/Transaction.h"
#include "records/Database.h"

#include <algorithm>

namespace Strata::Core
{

	IStore& FTransaction::Store()
	{
		if (bLent)
		{
			throw FError("these records belong to the work around a batch that is being processed; inside it, use the batch itself");
		}
		if (!Connection)
		{
			Connection = Database->Connections.Take(TablesThen);
		}
		if (!bOpen)
		{
			Database->Connections.Begin(Connection, TablesThen);
			bOpen = true;
			Noted = Connection->ChangesNoted();
			Began = FDatetimeValue::Now().Micros;
			if (TimeLimit > 0)
			{
				Connection->LimitTime(TimeLimit);
			}
		}
		return *Connection;
	}

	void FTransaction::LimitTime(int Milliseconds)
	{
		TimeLimit = Milliseconds;
		if (bOpen && !bLent)
		{
			Connection->LimitTime(Milliseconds);
		}
	}

	void FTransaction::End(bool bKeep)
	{
		std::unique_ptr<IStore> Ending = std::move(Connection);
		const bool bWasOpen = std::exchange(bOpen, false);
		There.clear(); // from here others may delete them
		Savepoints.clear();
		if (!Ending)
		{
			return;
		}
		if (bWasOpen)
		{
			if (bKeep)
			{
				Ending->Commit(); // if this throws, the connection is dropped
			}
			else
			{
				Ending->Rollback();
			}
		}
		Database->Connections.GiveBack(std::move(Ending), TablesThen);
	}

	void FTransaction::RequireUnshared() const
	{
		if (bLent || bBorrowed)
		{
			throw FError("a batch and the work around it are one transaction: it is committed or taken back as a whole, after the last batch");
		}
	}

	// What the database knows the savepoint with this number by.
	static std::string SavepointName(uint32_t Number)
	{
		return "sp" + std::to_string(Number);
	}

	uint32_t FTransaction::SetSavepoint()
	{
		IStore& Open = Store();
		const uint32_t Number = ++LastSavepoint;
		Open.Savepoint(SavepointName(Number));
		Savepoints.push_back(Number);
		return Number;
	}

	std::string FTransaction::CloseSavepoint(uint32_t Number)
	{
		if (bLent)
		{ // one set before the loan is the lender's: it ends after the last batch; the borrower's own are its to end
			RequireUnshared();
		}
		const auto Found = std::find(Savepoints.begin(), Savepoints.end(), Number);
		if (!bOpen || Found == Savepoints.end())
		{
			throw FError("that savepoint is not open any more");
		}
		Savepoints.erase(Found, Savepoints.end()); // savepoints set after it end with it
		return SavepointName(Number);
	}

	void FTransaction::LendTo(FTransaction& Borrower)
	{
		Borrower.Connection = std::move(Connection);
		Borrower.bOpen = true;
		Borrower.bBorrowed = true;
		Borrower.Began = Began;
		Borrower.LastSavepoint = LastSavepoint;
		Borrower.Noted = Noted; // untested: without it what it says of is only worked out again
		bLent = true;
	}

	void FTransaction::TakeBack(FTransaction& Borrower)
	{
		Connection = std::move(Borrower.Connection);
		Borrower.bOpen = false;
		Borrower.bBorrowed = false;
		Borrower.Savepoints.clear();
		LastSavepoint = Borrower.LastSavepoint;
		bLent = false;
	}

	bool FTransaction::IsThere(const FModelClass* Model, st_id Id) const
	{
		return Model->Abi.index < There.size() && There[Model->Abi.index].count(Id); // untested (never so; < as <=): not known only means the database is asked at once; and no model comes after the last
	}

	void FTransaction::NoteThere(const FModelClass* Model, st_id Id)
	{
		There.resize(std::max<size_t>(There.size(), Model->ModelRegistry->AllModels().size()));
		There[Model->Abi.index].insert(Id); // untested: not noted, the database is asked at once, which only takes longer
	}

	void FTransaction::ForgetThere(const FModelClass* Model)
	{
		if (Model->Abi.index < There.size()) // untested (< as <=): no model comes after the last
		{
			There[Model->Abi.index].clear();
		}
	}

} // namespace Strata::Core
