// What follows once an environment's transaction is committed.
#include "records/AfterCommit.h"
#include "basics/JobBell.h"
#include "live/ChangeLog.h"
#include "models/Registry.h"
#include "records/Files.h"

#include <algorithm>
#include <iostream>
#include <utility>

namespace Strata::Core
{

	void FAfterCommit::NoteTouched(const FModelClass* Model, std::span<const st_id> Ids)
	{
		if (Live::Changes().IsListening() && !Model->bTransient) // untested: only the memory and the time this takes
		{
			AddTouched(Model->Name, Ids);
		}
	}

	void FAfterCommit::AddTouched(st_name Model, std::span<const st_id> Ids)
	{
		constexpr size_t Many = 1000;
		std::vector<st_id>& Held = Touched[Model];
		if (Held.size() + Ids.size() > Many)
		{
			Held.assign(1, 0);
		}
		else if (Held.empty() || Held.front() != 0)
		{
			Held.insert(Held.end(), Ids.begin(), Ids.end());
		}
	}

	void FAfterCommit::TakeOver(FAfterCommit& Other)
	{
		for (const auto& [Model, Ids] : Other.Touched)
		{
			AddTouched(Model, Ids);
		}
		for (FStoredBytes& One : Other.Stored)
		{                                              // the other numbered its savepoints its own way: these go only with the whole transaction, and stay with any savepoint of this one's
			Stored.push_back({std::move(One.Key), 0}); // untested: no app stores a file in a batch of another's
		}
		Other.Stored.clear();
		bFilesGo = bFilesGo || Other.bFilesGo;          // untested: they go with the next ones, or with the daily clean-up
		bJobPlanned = bJobPlanned || Other.bJobPlanned; // untested: only sooner, as in Run()
		Other.Forget();                                 // untested: the one who did it is about to go
	}

	void FAfterCommit::TakeBackBytesSince(uint32_t Savepoint)
	{
		const auto Since = std::stable_partition(Stored.begin(), Stored.end(), [&](const FStoredBytes& One)
		{ return One.Savepoint < Savepoint; });
		const std::shared_ptr<IFileStore> Store = FileStore();
		for (auto One = Since; One != Stored.end() && Store; ++One)
		{
			try
			{
				Store->Remove(One->Key);
			}
			catch (const std::exception& Problem)
			{                                                                                                           // untested: somebody holds the file open, or the store is away
				std::cerr << "strata: bytes of a file that was not saved stay on the disk: " << Problem.what() << "\n"; // untested: as above
			}
		}
		Stored.erase(Since, Stored.end());
	}

	void FAfterCommit::Forget()
	{
		TakeBackBytesSince(0);
		Touched.clear();
		bFilesGo = false;
		bJobPlanned = false; // untested: they would only look for nothing
	}

	// What was just committed, handed over to whoever answers open screens. Nothing that goes wrong here reaches the save: it is done.
	void FAfterCommit::TellScreens(st_id Person) noexcept
	{
		const auto Told = std::exchange(Touched, {});
		if (Told.empty())
		{
			return;
		}
		try
		{
			Live::FRecordsOf Changed;
			for (const auto& [Model, Ids] : Told)
			{
				Changed.emplace(NameToText(Model), Ids);
			}
			Live::Changes().Add(Changed, Person);
		}
		catch (...) // untested: no memory left for a few names; a screen is then late
		{
		}
	}

	void FAfterCommit::Run(FDatabase* Database, st_id Person)
	{
		Stored.clear(); // they are a saved row's now
		if (std::exchange(bFilesGo, false))
		{
			RemoveNotedFiles(Database);
		}
		TellScreens(Person);
		if (std::exchange(bJobPlanned, false)) // untested: only sooner, whoever runs them looks every few seconds anyway
		{
			JobBell::Ring();
		}
	}

} // namespace Strata::Core
