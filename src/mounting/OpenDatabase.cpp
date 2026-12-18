// Opening a database where its storage is, closing it, and the environments that work in it.
#include <base/models/ir_notice.h>
#include "mounting/AppOrder.h"
#include "mounting/AppProblems.h"
#include "mounting/Apps.h"
#include "mounting/Runtime.h"
#include "mounting/StoredApps.h"
#include "records/Environment.h"

#include <Strata/Base.h>

#include "Strata/Host.h"

#include <iostream>
#include <mutex>

namespace Strata::Core
{

	// "postgres:<settings>", "postgres[<schema>]:<settings>", or a postgres:// address.
	// The settings are passed to libpq untouched and are never put in an error message.
	static bool ParsePostgres(const std::string& Text, std::string& Conninfo, std::string& Schema)
	{
		if (Text.rfind("postgresql://", 0) == 0 || Text.rfind("postgres://", 0) == 0)
		{
			Conninfo = Text;
			return true;
		}
		if (Text.rfind("postgres", 0) != 0)
		{
			return false;
		}
		size_t At = 8;
		if (At < Text.size() && Text[At] == '[')
		{
			size_t End = Text.find(']', At);
			if (End == std::string::npos)
			{
				return false;
			}
			Schema = Text.substr(At + 1, End - At - 1);
			At = End + 1;
		}
		if (At >= Text.size() || Text[At] != ':')
		{
			return false;
		}
		Conninfo = Text.substr(At + 1);
		return true;
	}

	std::unique_ptr<IStore> MakeStore(const std::string& Storage)
	{
		std::string Conninfo, Schema;
		if (Storage == "memory")
		{
			return MakeMemoryStore();
		}
		if (Storage.rfind("memory:", 0) == 0 && Storage.size() > 7)
		{
			return MakeMemoryStore(Storage.substr(7));
		}
		if (ParsePostgres(Storage, Conninfo, Schema))
		{
			return MakePostgresStore(Conninfo, Schema);
		}
		throw FError("unknown kind of storage (use \"memory\" or \"postgres:<connection settings>\")");
	}

} // namespace Strata::Core

namespace Strata::Host
{

	using namespace Strata::Core;

	void FEnvDeleter::operator()(st_env* Env) const
	{
		delete Owner(Env);
	}

	const st_host_api* Api()
	{
		return &TheRuntime().AppApi();
	}

	// A database just opened with the apps `Want`, of which it had `Had` the last time: apps new
	// to it get their data, and apps whose version moved on are upgraded.
	static void SyncOpened(const FRuntime& Runtime, FDatabase& Database, const std::set<std::string>& Want, const std::set<std::string>& Had)
	{
		FSync What;
		for (const std::string& Name : Want)
		{
			// untested (without "!Had.empty()"; without "Name != "base""): in a new database every app is set up as new anyway, and base is in every list
			if (!Had.empty() && Name != "base" && !Had.count(Name))
			{
				What.Fresh.insert(Name); // installed along: an installed app has come to need it
			}
		}
		SyncApps(Database, SetUpOrder(Runtime, Want), What);
	}

	// Throws an FError with every problem that keeps the database shut.
	static void RefuseErrors(const std::vector<FAppProblem>& Problems)
	{
		std::string Refused;
		for (const FAppProblem& Found : Problems)
		{
			Refused += Found.Kind == FAppProblem::Error ? "\n  " + Found.Text : "";
		}
		if (!Refused.empty())
		{
			throw FError("the database was not opened, because of its apps:" + Refused);
		}
	}

	bool Open(const std::string& Storage, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			std::unique_lock Lock(Runtime.Mutex);
			if (Runtime.OpenDatabase())
			{
				throw FError("the database is already open");
			}
			auto Fresh = std::make_unique<FDatabase>(MakeStore(Storage));
			// What it had installed last time, checked against the libraries mounted now: every problem is said at once.
			FStoredApps Stored = ReadStoredApps(Fresh->Connections.Schema());
			Runtime.Libraries.MountAccepted(Stored);
			const std::set<std::string> Had = Stored.Installed;
			RefuseErrors(StartProblems(Runtime, Stored, Fresh->Off));
			std::set<std::string> Want{"base"};
			for (const std::string& AppName : Stored.Installed)
			{
				if (!Fresh->Off.count(AppName))
				{
					Want.insert(AppName);
				}
			}
			Fresh->Rebuild(Want);
			Runtime.UseDatabase(std::move(Fresh));
			try
			{
				SyncOpened(Runtime, *Runtime.OpenDatabase(), Want, Had);
			}
			catch (...)
			{
				Runtime.UseDatabase(nullptr);
				throw;
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			ErrorText = Exception.what();
			return false;
		}
	}

	bool Close(std::string& ErrorText)
	{
		FRuntime& Runtime = TheRuntime();
		std::unique_lock Lock(Runtime.Mutex);
		if (!Runtime.OpenDatabase())
		{
			ErrorText = "the database is not open";
			return false;
		}
		if (Runtime.OpenDatabase()->HasOpenEnvironments())
		{
			ErrorText = "the database still has open environments";
			return false;
		}
		Runtime.UseDatabase(nullptr);
		return true;
	}

	// Many threads may open environments at once; each environment is then used by one thread at a time.
	static FEnvPtr NewEnvFor(const FPrincipal& Who)
	{
		FRuntime& Runtime = TheRuntime();
		Core::FEnv* Made = nullptr;
		{
			std::shared_lock Lock(Runtime.Mutex);
			Made = new Core::FEnv(&Runtime.OwningDatabase()); // refused while none is open
		}
		Made->SetWho(Who);
		return FEnvPtr(&Made->Abi);
	}

	FEnvPtr NewEnv()
	{
		return NewEnvFor(FPrincipal{});
	}

	FEnvPtr NewEnvAs(st_id Uid)
	{
		if (Uid < 2)
		{
			throw FError("an environment for user " + std::to_string(Uid) + " is refused: user 1 is the system, which never logs in (use NewEnv), and 0 is no one");
		}
		return NewEnvFor(FPrincipal{Uid, false});
	}

	void SetMemoryLimit(size_t Megabytes)
	{
		GMemoryLimit.store(Megabytes * 1024 * 1024);
	}

	void NoteForOperator(std::string_view Kind, std::string_view Key, std::string_view Text)
	{
		try
		{
			FEnvPtr Handle = NewEnv();
			const Strata::FEnv Env(Handle.get());
			Base::NoteForOperator(Env, Kind, Key, Text);
			Env.Commit();
		}
		catch (const std::exception& Exception)
		{ // untested: the database went away, which is likely what the notice was about
			std::cerr << "strata: a notice for the operator could not be written down: " << Exception.what() << "\n";
		}
	}

	int64_t Vacuum(int64_t OlderThanSeconds)
	{
		FEnvPtr Handle = NewEnv();
		Strata::FEnv Env(Handle.get());
		std::vector<std::string> Names;
		for (const auto& Model : Owner(Handle.get())->ModelRegistry->AllModels())
		{
			if (Model->bTransient && !Model->bAbstract && Model->CreateDateSlot >= 0)
			{
				Names.push_back(Model->NameText);
			}
		}
		int64_t Gone = 0;
		const FDatetimeValue Before = Now().AddSeconds(-static_cast<double>(OlderThanSeconds));
		for (const std::string& Name : Names)
		{
			const FRecordset Old = Base::Search(Env[Name], FDomain{{"create_date", ST_LT, FValue(Before)}}.WithArchived());
			if (!Old.IsEmpty())
			{
				Gone += Old.Num();
				Base::Unlink(Old);
			}
		}
		Env.Commit();
		return Gone;
	}

} // namespace Strata::Host
