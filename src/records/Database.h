// An open database: the model classes in use, what was worked out for its users, and the connections requests take turns with.
#pragma once

#include "models/Registry.h"
#include "records/Connections.h"
#include "records/SharedAccess.h"

#include <atomic>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Strata::Core
{

	// The services that were asked for. Kept by their declaration, not their name: a newer version of an
	// app has another object behind the same name, and it must not be given the old one.
	struct FServices
	{
		std::unordered_map<const FServiceDef*, void*> Made;
		FServices() = default;
		FServices(const FServices&) = delete;
		FServices& operator=(const FServices&) = delete;
		~FServices();
	};
	struct FDatabase
	{
		explicit FDatabase(std::unique_ptr<IStore> Store)
			: Connections(std::move(Store))
		{
		}

		FConnections Connections;
		FSharedAccess Access;
		std::set<std::string> Installed{"base"};
		std::set<std::string> Off; // installed, but switched off by the admin: kept out of the classes
		std::shared_ptr<FRegistry> ModelRegistry;
		FServices Services; // guarded by FSharedServices

		void Rebuild(const std::set<std::string>& Want); // throws Strata::FError, leaves state untouched on failure
		// The columns that Rebuild() copied to a new name: once the apps' own steps have run the old ones go, or the new ones,
		// should the older version go on (`bDone` false).
		void FinishMoves(bool bDone);
		// Notes in `Store`'s transaction, the one that makes the change of apps lasting, that the columns copied are now in use.
		void NoteMovesDone(IStore& Store) const
		{
			Store.NoteMovesDone(Moved); // untested: as at its call (SyncApps.cpp)
		}

		// Counts the environments that work with it: it is not closed under them.
		void NoteEnvironmentOpened()
		{
			++OpenEnvironments;
		}
		void NoteEnvironmentClosed()
		{
			--OpenEnvironments;
		}
		bool HasOpenEnvironments() const
		{
			return OpenEnvironments > 0;
		}

	private:
		// Takes away the database-wide services no installed app declares any more: an app that comes back, or whose install
		// failed, starts with a new one, not with what the last one remembered. They are freed with `Before`, the registry
		// environments still open began under (270).
		void FreeServicesGone(FRegistry* Before);

		std::atomic<int> OpenEnvironments{0};
		std::vector<FMovedColumn> Moved; // copied, and waiting for FinishMoves()
	};

	// Writes the addresses of the host's functions about records where an app finds them.
	void FillEnvApi(st_host_api& Api);
} // namespace Strata::Core
