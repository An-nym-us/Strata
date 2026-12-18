// The library files apps come in: which were read, which were refused and why, and the folders they are looked for in.
#pragma once

#include "mounting/LibraryFile.h"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace Strata::Core
{

	class FRuntime;
	struct FStoredApps;

	// Every method that mounts is called with the runtime's lock held alone.
	class FAppLibraries
	{
	public:
		struct FRefusal
		{
			std::string Path, App, Why; // App: as the library says, or else as its file is named ("sale-1.3" is sale)
		};
		struct FWeak
		{
			std::string Path, App, Missing; // the library, the app it is named for, and the protections it lacks
			bool bRuns = false;             // the administrator accepted that
		};

		explicit FAppLibraries(FRuntime& MountingInto)
			: Runtime(MountingInto)
		{
		}

		// Reads one library file and mounts the app in it. One that was built without the protections this
		// program has is refused without any of its code being run, unless `bAnyway`.
		bool Mount(const std::string& Path, std::string& ErrorText, bool bAnyway = false);
		// Mounts the libraries in a folder, the newest version of each app. Gives the names of the apps found.
		std::vector<std::string> MountFolder(const std::string& FolderPath, std::vector<std::string>& Errors);
		// Mounts what has come into those folders since.
		std::vector<std::string> LookAgain(std::vector<std::string>& Errors);
		// Mounts the libraries built without protections that the administrator of this database accepted.
		void MountAccepted(const FStoredApps& Stored);

		// The libraries that were refused, by file name without extension.
		const std::map<std::string, FRefusal>& Refused() const
		{
			return Unmounted;
		}
		// Why the library of this app was refused; null when none was.
		const FRefusal* RefusalOf(const std::string& App) const;
		// The library with this file name without extension, or of this app, when it was built without protections; null otherwise.
		const FWeak* FindWeak(const std::string& Name) const;

	private:
		struct FLoaded;
		FLoaded Load(const std::string& Path, bool bAnyway);
		bool MountLoaded(FLoaded& Given, std::string& ErrorText);
		std::vector<std::string> LibrariesIn(const std::string& FolderPath, bool bAgain, std::vector<std::string>& Errors) const;
		// `bAgain`: only the files that were not read yet.
		std::vector<std::string> MountFolder(const std::string& FolderPath, bool bAgain, std::vector<std::string>& Errors);

		FRuntime& Runtime;
		std::map<std::string, FRefusal> Unmounted;
		std::map<std::string, FWeak> Weak; // by the library's file name without extension
		std::vector<std::string> Folders;  // the folders MountFolder() looked through
		std::set<std::string> Read;        // the libraries read so far, by path: Windows gives the same one again for a path
	};

} // namespace Strata::Core
