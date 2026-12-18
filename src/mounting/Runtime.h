// The process and its database: the apps mounted, the functions they call, and the database that is open.
#pragma once

#include "mounting/AppLibraries.h"
#include "mounting/MountedApps.h"
#include "mounting/SharedServices.h"
#include "records/Database.h"

#include <memory>
#include <shared_mutex>
#include <string>

namespace Strata::Core
{

	class FRuntime
	{
	public:
		FRuntime();
		~FRuntime();

		FMountedApps Apps;
		FAppLibraries Libraries{*this};
		FSharedServices Services;
		// Mounting, installing, opening and closing take `Mutex` alone; opening an
		// environment shares it. Environments then run without it: each keeps the
		// model classes it was opened with, and those never change.
		std::shared_mutex Mutex;

		// The functions an app calls in the host.
		const st_host_api& AppApi() const
		{
			return Api;
		}
		// Takes an app in under its name. A newer version of one that is mounted takes its place, or
		// waits while the open database has the app installed.
		bool RegisterEntry(st_entry_fn Entry, const std::string& Path, std::string& ErrorText);

		FDatabase& OwningDatabase(); // the one Host::Open() opened; throws when there is none
		// The database that is open; null before the first use.
		FDatabase* OpenDatabase() const
		{
			return Database.get();
		}
		// Works with this database from now on; null lets go of the one there is.
		void UseDatabase(std::unique_ptr<FDatabase> Opened);

	private:
		st_host_api Api{};
		std::unique_ptr<FDatabase> Database; // the one database of this process
	};
	FRuntime& TheRuntime();
	// Writes the addresses of the host's functions that declare an app where an app finds them.
	void FillAppApi(st_host_api& Api);
} // namespace Strata::Core
