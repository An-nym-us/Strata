// The apps whose libraries were read: the version of each that is mounted, and newer versions that wait to take its place.
#pragma once

#include "models/Definitions.h"

#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace Strata::Core
{

	inline constexpr const char* BuiltIn = "(built in)"; // the path of an app compiled into the program

	class FMountedApps
	{
	public:
		// The base app, for the host to write its definition into.
		FAppDef& AddBase();
		// Reads what a library declares: the app then waits, as a newer version does, until TakeNewer(). Null, with the
		// reason, for a library that is refused: it is none, it fails, or no newer than the version there is.
		const FAppDef* Declare(st_entry_fn Entry, const std::string& Path, const st_host_api& Api, std::string& ErrorText);

		// The mounted version of an app; null when there is none.
		const FAppDef* Find(const std::string& Name) const;
		// Every app that is mounted, in the order their libraries were read.
		std::vector<const FAppDef*> Mounted() const;
		// By app: a newer version found while the app is in use; it takes over when the app is upgraded.
		const std::map<std::string, const FAppDef*>& Newer() const
		{
			return Waiting;
		}
		// The newest version there is of an app, waiting or mounted; nullptr when there is none.
		const std::string* NewestOf(const std::string& Name) const;

		// The library that waits for an app takes the place of the one mounted; gives that one back.
		const FAppDef* TakeNewer(const std::string& Name);
		// Undoes TakeNewer: `Older` runs again, its texts with it, and the newer one waits.
		void PutBack(const std::string& Name, const FAppDef* Older);

	private:
		std::deque<FAppDef> Definitions; // replaced ones too: an environment that is still open works with them
		std::unordered_map<std::string, const FAppDef*> ByName;
		std::map<std::string, const FAppDef*> Waiting;
	};

} // namespace Strata::Core
