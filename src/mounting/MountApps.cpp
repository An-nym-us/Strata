// What the program that embeds Strata asks about apps: to mount their libraries, and which apps there are.
#include "mounting/AppOrder.h"
#include "mounting/Runtime.h"

#include "Strata/Host.h"

#include <mutex>

namespace Strata::Host
{

	using namespace Strata::Core;

	bool LoadApp(const std::string& Path, std::string& ErrorText)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		return TheRuntime().Libraries.Mount(Path, ErrorText);
	}

	std::vector<std::string> MountDir(const std::string& FolderPath, std::vector<std::string>& Errors)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		return TheRuntime().Libraries.MountFolder(FolderPath, Errors);
	}

	std::vector<std::string> LookAgain(std::vector<std::string>& Errors)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		return TheRuntime().Libraries.LookAgain(Errors);
	}

	bool RegisterStatic(st_entry_fn Entry, std::string& ErrorText)
	{
		std::unique_lock Lock(TheRuntime().Mutex);
		return TheRuntime().RegisterEntry(Entry, BuiltIn, ErrorText);
	}

	std::vector<FAppInfo> Apps()
	{
		FRuntime& Runtime = TheRuntime();
		std::shared_lock Lock(Runtime.Mutex);
		const FDatabase* const Database = Runtime.OpenDatabase();
		std::vector<FAppInfo> Out;
		for (const FAppDef* App : Runtime.Apps.Mounted())
		{
			FAppInfo Info{App->Name, App->Version, App->Summary, App->Path, App->Depends, {}, App->After, App->Interface, {}, {}};
			for (const FAppDef::FNeed& Need : App->Needs)
			{
				Info.Needs.push_back(Need.App + (Need.Min.empty() ? "" : " " + Need.Min) + (Need.Built.empty() ? "" : " @" + Need.Built) +
				                     (Need.Interface.empty() ? "" : ":" + Need.Interface));
			}
			const auto Newer = Runtime.Apps.Newer().find(App->Name);
			Info.Newer = Newer == Runtime.Apps.Newer().end() ? "" : Newer->second->Version;
			Info.State = Database && Database->Off.count(App->Name) ? "off" : Database && Database->Installed.count(App->Name) ? "installed"
			                                                                                                                   : "uninstalled";
			Out.push_back(std::move(Info));
		}
		return Out;
	}

	std::vector<FRefused> Refused()
	{
		FRuntime& Runtime = TheRuntime();
		std::shared_lock Lock(Runtime.Mutex);
		std::vector<FRefused> Out;
		for (const auto& [File, Refusal] : Runtime.Libraries.Refused())
		{
			Out.push_back({File, Refusal.Why, Runtime.Libraries.FindWeak(File) != nullptr});
		}
		return Out;
	}

	std::vector<std::string> Installed()
	{
		FRuntime& Runtime = TheRuntime();
		std::unique_lock Lock(Runtime.Mutex);
		FDatabase& Database = Runtime.OwningDatabase();
		std::vector<std::string> Out;
		for (const FAppDef* App : SetUpOrder(Runtime, Database.Installed))
		{
			Out.push_back(App->Name);
		}
		return Out;
	}

} // namespace Strata::Host
