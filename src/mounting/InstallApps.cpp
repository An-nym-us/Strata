// Installing apps and upgrading them while requests run: each request goes on with the classes it began with, and the next
// one gets the new ones.
#include "mounting/AppOrder.h"
#include "mounting/AppProblems.h"
#include "mounting/Apps.h"
#include "mounting/Runtime.h"

#include "Strata/Host.h"

#include <algorithm>
#include <iterator>
#include <mutex>

namespace Strata::Host
{
	using namespace Strata::Core;

	// What went wrong, for whoever installs: a rule that records already there break is named, as the app declares it.
	static std::string SaidToInstaller(const std::exception& Exception)
	{
		const auto* const Refusal = dynamic_cast<const FStoreRefusal*>(&Exception);
		return Refusal && !Refusal->Rule.empty() ? std::string(Exception.what()) + " (the rule '" + Refusal->Rule + "')" : Exception.what();
	}

	// The apps to set up when `Name` joins those of `Want`: with it whatever it needs. Throws FError.
	static void AddWithNeeds(const FMountedApps& Apps, const FDatabase& Database, const std::string& Name, std::set<std::string>& Want)
	{
		const FAppDef* const App = Apps.Find(Name);
		if (!App)
		{
			throw FError("app '" + Name + "' is not mounted");
		}
		if (Database.Off.count(Name))
		{
			throw FError("app '" + Name + "' is switched off: bring it back with strata apps check --on " + Name);
		}
		Want.insert(Name);
		for (const std::string& NeededApp : App->Depends)
		{
			if (!Apps.Find(NeededApp))
			{
				throw FError("app '" + Name + "' depends on '" + NeededApp + "', which is not mounted");
			}
			if (!Want.count(NeededApp))
			{
				AddWithNeeds(Apps, Database, NeededApp, Want);
			}
		}
	}

	// A library built against another major version of an app it needs is not set up. Throws FError.
	static void RefuseBreaks(const FMountedApps& Apps, const std::set<std::string>& Names)
	{
		std::vector<FAppProblem> Built;
		for (const std::string& Name : Names)
		{
			BuildProblems(Apps, *Apps.Find(Name), {}, Built);
		}
		for (const FAppProblem& Found : Built)
		{
			if (Found.Kind == FAppProblem::Error)
			{
				throw FError(Found.Text);
			}
		}
	}

	// The apps of `Want` that are not in `Before`.
	static std::set<std::string> JoiningApps(const std::set<std::string>& Want, const std::set<std::string>& Before)
	{
		std::set<std::string> Out;
		std::set_difference(Want.begin(), Want.end(), Before.begin(), Before.end(), std::inserter(Out, Out.end()));
		return Out;
	}

	bool Install(const std::vector<std::string>& Names, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			std::unique_lock Lock(Runtime.Mutex);
			FDatabase& Database = Runtime.OwningDatabase();
			std::set<std::string> Want = Database.Installed;
			const std::set<std::string> Before = Database.Installed;
			const std::shared_ptr<FRegistry> ClassesBefore = Database.ModelRegistry;
			for (const std::string& Name : Names)
			{
				AddWithNeeds(Runtime.Apps, Database, Name, Want);
			}
			FSync What;
			What.Fresh = JoiningApps(Want, Before);
			RefuseBreaks(Runtime.Apps, What.Fresh);
			What.Before = ClassesBefore.get();
			What.bReady = true;
			try
			{
				Database.Rebuild(Want);
				SyncApps(Database, SetUpOrder(Runtime, Want), What); // the new apps' data files and hooks
			}
			catch (...)
			{
				Database.Rebuild(Before); // the app does not stay half installed
				throw;
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			ErrorText = SaidToInstaller(Exception);
			return false;
		}
	}

	// The apps to upgrade with these: of the installed ones that have a newer version waiting, those that need one of
	// them (built against the older version, they might not run with the new one) and those the new versions need.
	static std::set<std::string> WithWaiting(const FMountedApps& Apps, const std::set<std::string>& Installed, const std::vector<std::string>& Names)
	{
		std::set<std::string> Out(Names.begin(), Names.end());
		const auto Needs = [&](const std::string& App, const std::string& Other)
		{
			const auto Waits = Apps.Newer().find(App);
			const FAppDef& Definition = *(Waits == Apps.Newer().end() ? Apps.Find(App) : Waits->second);
			return std::find(Definition.Depends.begin(), Definition.Depends.end(), Other) != Definition.Depends.end();
		};
		for (size_t Had = 0; Had != Out.size();)
		{
			Had = Out.size();
			for (const auto& [App, Newer] : Apps.Newer())
			{
				if (Installed.count(App) && std::any_of(Out.begin(), Out.end(), [&](const std::string& Other) // untested (without "Installed): a newer version waits for an app that is installed or switched off, and a switched-off one keeps its library until it is switched on
				{ return Needs(App, Other) || Needs(Other, App); }))
				{
					Out.insert(App);
				}
			}
		}
		return Out;
	}

	// The newer libraries of these apps take over. Gives the ones that ran until now, of the apps that have a newer one.
	static std::map<std::string, const FAppDef*> TakeWaiting(FMountedApps& Apps, const std::set<std::string>& Names)
	{
		std::map<std::string, const FAppDef*> Was;
		for (const std::string& Name : Names)
		{
			if (Apps.Newer().count(Name))
			{
				Was[Name] = Apps.TakeNewer(Name);
			}
		}
		return Was;
	}

	// The apps in `Was` have a newer library now: the database gets their new classes, and then their steps and data.
	static void SetUpNewer(const FRuntime& Runtime, FDatabase& Database, const std::map<std::string, const FAppDef*>& Was, FSync What)
	{
		const std::set<std::string> Before = Database.Installed;
		std::set<std::string> Want = Before;
		for (const auto& [Name, Older] : Was)
		{
			AddWithNeeds(Runtime.Apps, Database, Name, Want);
		}
		RefuseBreaks(Runtime.Apps, Want);       // the apps that were built against the older version, too
		What.Fresh = JoiningApps(Want, Before); // installed along: what the new version has come to need
		What.bReady = true;
		Database.Rebuild(Want);
		SyncApps(Database, SetUpOrder(Runtime, Want), What);
	}

	bool Upgrade(const std::vector<std::string>& Names, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			std::unique_lock Lock(Runtime.Mutex);
			FDatabase& Database = Runtime.OwningDatabase();
			for (const std::string& Name : Names)
			{
				if (!Database.Installed.count(Name))
				{
					throw FError("app '" + Name + "' is not installed");
				}
			}
			const std::set<std::string> Before = Database.Installed;
			FSync What;
			What.Upgrade = WithWaiting(Runtime.Apps, Before, Names);
			const std::map<std::string, const FAppDef*> Was = TakeWaiting(Runtime.Apps, What.Upgrade);
			if (Was.empty()) // untested (never so): the same is then done the longer way
			{                // the same libraries: no field is new, so no column is filled with its default (F44)
				const std::shared_ptr<FRegistry> Same = Database.ModelRegistry;
				What.Before = Same.get();
				What.bBeforeIsNow = true;
				SyncApps(Database, SetUpOrder(Runtime, Before), What);
				return true;
			}
			const std::shared_ptr<FRegistry> ClassesBefore = Database.ModelRegistry;
			What.Before = ClassesBefore.get();
			try
			{
				SetUpNewer(Runtime, Database, Was, What);
			}
			catch (...)
			{ // the older libraries go on; the newer ones still wait
				for (const auto& [Name, Older] : Was)
				{
					Runtime.Apps.PutBack(Name, Older);
				}
				Database.Rebuild(Before);
				throw;
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			ErrorText = SaidToInstaller(Exception);
			return false;
		}
	}

} // namespace Strata::Host
