// Mounting library files: one by its path, or the newest version of each app in a folder.
#include "mounting/AppLibraries.h"
#include "basics/Text.h"
#include "mounting/AppVersions.h"
#include "mounting/Runtime.h"
#include "mounting/StoredApps.h"

#include <algorithm>

namespace Strata::Core
{

	// The app a library holds, as its file is named, for one that cannot be read: "sale-1.3" is sale.
	static std::string AppOfFile(const std::string& File)
	{
		const size_t Cut = File.rfind('-'); // npos without one: the whole name is taken then, whatever is in it
		const bool bVersion = Cut + 1 < File.size() && File.find_first_not_of("0123456789.", Cut + 1) == std::string::npos;
		return bVersion ? File.substr(0, Cut) : File;
	}

	// A library that was loaded and not mounted yet, or why it could not be.
	struct FAppLibraries::FLoaded
	{
		std::string Path, File, App, Version, Missing, Why; // Missing: the protections it was built without
		FLibraryFile Library;
		st_entry_fn Entry = nullptr;
	};

	FAppLibraries::FLoaded FAppLibraries::Load(const std::string& Path, bool bAnyway)
	{
		FLoaded Out;
		Out.Path = Path;
		Out.File = Utf8Of(PathFrom(Path).stem());
		Out.App = AppOfFile(Out.File);
		Out.Missing = WeakerThanHost(Path);
		if (!Out.Missing.empty())
		{
			if (FWeak& Known = Weak[Out.File]; !Known.bRuns) // mounted again, one that runs is still the one that was accepted
			{
				Known = {Path, Out.App, Out.Missing, false};
			}
			if (!bAnyway)
			{
				Out.Why = "it was built without protections this server has (" + Out.Missing + "): build it again with strata_add_app, or choose to run it anyway";
				return Out;
			}
		}
		if (!Out.Library.Open(Path, Out.Why))
		{
			return Out;
		}
		Out.Entry = Out.Library.Entry();
		if (!Out.Entry)
		{
			Out.Why = "not a Strata app (no '" STRATA_ENTRY_SYMBOL "' entry point)";
		}
		if (const st_app_info* Info = Out.Entry ? InfoOf(Out.Entry, Out.Why) : nullptr)
		{
			Out.App = Info->name;
			Out.Version = Info->version ? Info->version : "";
		}
		return Out;
	}

	// A library that is refused is remembered, so a database that has the app installed can say why it is missing.
	bool FAppLibraries::MountLoaded(FLoaded& Given, std::string& ErrorText)
	{
		if (!Given.Entry || !Runtime.RegisterEntry(Given.Entry, Given.Path, Given.Why))
		{
			Unmounted[Given.File] = {Given.Path, Given.App, Given.Why};
			ErrorText = Given.Path + ": " + Given.Why;
			return false;
		}
		Given.Library.KeepLoaded();
		Unmounted.erase(Given.File);
		Read.insert(Given.Path);
		if (!Given.Missing.empty())
		{
			Weak[Given.File].bRuns = true;
		}
		return true;
	}

	bool FAppLibraries::Mount(const std::string& Path, std::string& ErrorText, bool bAnyway)
	{
		FLoaded Given = Load(Path, bAnyway);
		return MountLoaded(Given, ErrorText);
	}

	std::vector<std::string> FAppLibraries::LibrariesIn(const std::string& FolderPath, bool bAgain, std::vector<std::string>& Errors) const
	{
		std::vector<std::string> Files;
		std::error_code FileError;
		for (const auto& Entry : std::filesystem::directory_iterator(FolderPath, FileError))
		{
			const std::filesystem::path Extension = Entry.path().extension();
			const std::string File = Utf8Of(Entry.path());
			if ((Extension == ".dll" || Extension == ".so") && !(bAgain && Read.count(File))) // untested (without "Extension == ".so""): there are no such files on Windows
			{
				Files.push_back(File);
			}
		}
		if (FileError)
		{
			Errors.push_back(FolderPath + ": " + FileError.message());
		}
		std::sort(Files.begin(), Files.end());
		return Files;
	}

	std::vector<std::string> FAppLibraries::MountFolder(const std::string& FolderPath, bool bAgain, std::vector<std::string>& Errors)
	{
		std::vector<std::string> Mounted;
		std::vector<FLoaded> Found;
		for (const std::string& File : LibrariesIn(FolderPath, bAgain, Errors))
		{
			Found.push_back(Load(File, false));
		}
		// Of several versions the newest comes first and is the only one whose definitions are read; should it be
		// refused, the one before it is tried.
		std::stable_sort(Found.begin(), Found.end(), [](const FLoaded& Left, const FLoaded& Right)
		{ return Left.App != Right.App ? Left.App < Right.App : CompareVersions(Left.Version, Right.Version) > 0; });
		for (FLoaded& Each : Found)
		{
			const std::string* const Newest = Each.Version.empty() ? nullptr : Runtime.Apps.NewestOf(Each.App);
			if (Newest && CompareVersions(Each.Version, *Newest) < 0)
			{ // an older version left beside a newer one: nothing is wrong with it, and nothing is done with it
				Read.insert(Each.Path);
				continue;
			}
			std::string ErrorText;
			if (MountLoaded(Each, ErrorText))
			{
				Mounted.push_back(Each.App);
			}
			else
			{
				Errors.push_back(ErrorText);
			}
		}
		return Mounted;
	}

	// A folder named twice, or another way ("apps", "./apps/"), is one folder: what was read in it is not read again.
	std::vector<std::string> FAppLibraries::MountFolder(const std::string& FolderPath, std::vector<std::string>& Errors)
	{
		std::error_code FileError;
		std::filesystem::path Whole = std::filesystem::absolute(PathFrom(FolderPath), FileError).lexically_normal();
		if (!Whole.has_filename())
		{
			Whole = Whole.parent_path();
		}
		const std::string Folder = FileError ? FolderPath : Utf8Of(Whole); // untested: a path the computer cannot make whole is not one a folder has
		const bool bKnown = std::find(Folders.begin(), Folders.end(), Folder) != Folders.end();
		if (!bKnown)
		{
			Folders.push_back(Folder);
		}
		return MountFolder(Folder, bKnown, Errors);
	}

	std::vector<std::string> FAppLibraries::LookAgain(std::vector<std::string>& Errors)
	{
		// What was refused and is not in the folder any more has nothing left to say.
		std::erase_if(Unmounted, [](const auto& Each)
		{ return IsGone(Each.second.Path); });
		std::erase_if(Weak, [](const auto& Each)
		{ return !Each.second.bRuns && IsGone(Each.second.Path); });
		std::vector<std::string> Out;
		for (const std::string& FolderPath : Folders)
		{
			const std::vector<std::string> Found = MountFolder(FolderPath, true, Errors);
			Out.insert(Out.end(), Found.begin(), Found.end());
		}
		return Out;
	}

	void FAppLibraries::MountAccepted(const FStoredApps& Stored)
	{
		for (const auto& [App, Choice] : Stored.Choices)
		{
			const FWeak* const Found = FindWeak(App);
			if (Found && !Found->bRuns && Choice == WeakChoice(Found->Missing)) // untested (without "Found"): memory at no address is then read
			{
				std::string Why; // kept in Unmounted too
				Mount(std::string(Found->Path), Why, true);
			}
		}
	}

	const FAppLibraries::FRefusal* FAppLibraries::RefusalOf(const std::string& App) const
	{
		const auto Found = std::find_if(Unmounted.begin(), Unmounted.end(), [&](const auto& Each)
		{ return Each.second.App == App; });
		return Found == Unmounted.end() ? nullptr : &Found->second;
	}

	const FAppLibraries::FWeak* FAppLibraries::FindWeak(const std::string& Name) const
	{
		if (const auto Found = Weak.find(Name); Found != Weak.end())
		{
			return &Found->second;
		}
		const auto Found = std::find_if(Weak.begin(), Weak.end(), [&](const auto& Each)
		{ return Each.second.App == Name; });
		return Found == Weak.end() ? nullptr : &Found->second;
	}

} // namespace Strata::Core
