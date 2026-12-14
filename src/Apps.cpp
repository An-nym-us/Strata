// App dependencies: what an app needs and at which versions, the order apps are set up in, and the
// checks a library meets before it runs (built against what is mounted now, not older than the database).
#include "Core.h"

#include <Strata/Base.h>

#include <algorithm>
#include <cctype>
#include <functional>

namespace Strata::Core
{

	namespace
	{
		bool IsName(std::string_view Text)
		{
			if (Text.empty() || Text.size() > 64 || Text[0] < 'a' || Text[0] > 'z' || Text == "after")
			{
				return false;
			}
			return std::all_of(Text.begin(), Text.end(), [](char Character)
			{ return (Character >= 'a' && Character <= 'z') || (Character >= '0' && Character <= '9') || Character == '_'; });
		}

		// "1", "1.2", "19.0.1.3": numbers joined by dots.
		bool IsVersion(std::string_view Text)
		{
			if (Text.empty() || Text.size() > 32 || Text.front() == '.' || Text.back() == '.' || Text.find("..") != std::string_view::npos)
			{
				return false;
			}
			return std::all_of(Text.begin(), Text.end(), [](char Character)
			{ return (Character >= '0' && Character <= '9') || Character == '.'; });
		}

		bool IsFingerprint(std::string_view Text)
		{
			return !Text.empty() && Text.size() <= 64 && std::all_of(Text.begin(), Text.end(), [](char Character)
			{ return (Character >= '0' && Character <= '9') || (Character >= 'a' && Character <= 'f'); });
		}

		// The first number of a version: the one that changes when an app breaks what was built against it.
		std::string MajorVersion(std::string_view Version)
		{
			const std::string_view First = Version.substr(0, Version.find('.'));
			const size_t Digit = First.find_first_not_of('0');
			return Digit == std::string_view::npos ? "0" : std::string(First.substr(Digit));
		}

		// Whether a version is one a dependency written with `Min` accepts: Min or newer, below the next major version.
		bool DoesVersionFit(const std::string& Min, const std::string& Version)
		{
			return Min.empty() || (CompareVersions(Version, Min) >= 0 && MajorVersion(Version) == MajorVersion(Min));
		}

		// "1.2 or newer, below 2.0"
		std::string VersionRangeText(const std::string& Min)
		{
			return Min + " or newer, below " + std::to_string(std::stoll(MajorVersion(Min).substr(0, 15)) + 1) + ".0";
		}

		Host::FAppProblem Problem(Host::FAppProblem::EKind Kind, const std::string& App, std::string Text)
		{
			Host::FAppProblem Out;
			Out.Kind = Kind;
			Out.App = App;
			Out.Text = std::move(Text);
			return Out;
		}

		// The apps one app is set up after: what it depends on, and what it names in "after" that is in `Want`.
		std::vector<std::string> AppsToSetUpBefore(const FAppDef& App, const std::set<std::string>& Want)
		{
			std::vector<std::string> Out = App.Depends;
			for (const std::string& Other : App.After)
			{
				if (Want.count(Other))
				{
					Out.push_back(Other);
				}
			}
			return Out;
		}

		const char* ChoicePrefix = "strata.apps."; // ir.config_parameter keys: strata.apps.<app> = "off" or "run anyway: ..."

		// Why an app that is wanted is not mounted: no library for it, or its library was refused.
		std::string NotMounted(const std::string& Name)
		{
			const auto Refused = std::find_if(TheRuntime().Unmounted.begin(), TheRuntime().Unmounted.end(), [&](const auto& Each)
			{ return Each.second.App == Name; });
			return "app '" + Name + "' is not mounted" + (Refused == TheRuntime().Unmounted.end() ? std::string(": no library for it was found") : ": its library was refused: " + Refused->second.Path + ": " + Refused->second.Why);
		}
	} // namespace

	int CompareVersions(std::string_view Left, std::string_view Right)
	{
		size_t LeftAt = 0, RightAt = 0;
		const auto Part = [](std::string_view Text, size_t& At)
		{
			long long Number = 0;
			for (; At < Text.size() && Text[At] != '.'; ++At)
			{
				if (std::isdigit(static_cast<unsigned char>(Text[At])) && Number < 100000000000LL)
				{
					Number = Number * 10 + (Text[At] - '0');
				}
			}
			++At;
			return Number;
		};
		while (LeftAt < Left.size() || RightAt < Right.size())
		{
			const long long First = Part(Left, LeftAt), Second = Part(Right, RightAt);
			if (First != Second)
			{
				return First < Second ? -1 : 1;
			}
		}
		return 0;
	}

	void ReadDepends(FAppDef& App, std::string_view Text)
	{
		const auto Refuse = [&](std::string_view Entry, const char* Why)
		{
			throw FError("its dependencies are not written as Strata reads them (see st_app_info in Strata/Abi.h): '" + std::string(Entry) + "' " + Why);
		};
		if (!IsName(App.Name))
		{
			throw FError("its name '" + App.Name + "' is not lowercase letters, digits and '_', starting with a letter");
		}
		if (!IsVersion(App.Version))
		{ // the apps built against it carry it in their build notes, which must stay readable
			throw FError("its version '" + App.Version + "' is not numbers and dots (\"1.2\")");
		}
		while (!Text.empty())
		{
			const size_t Comma = Text.find(',');
			const std::string Entry(Text.substr(0, Comma));
			Text = Comma == std::string_view::npos ? std::string_view() : Text.substr(Comma + 1);
			const std::vector<std::string> Words = Split(Entry, ' ');
			if (Words.empty())
			{
				continue;
			}
			if (Words[0] == "after")
			{
				if (Words.size() != 2 || !IsName(Words[1]))
				{
					Refuse(Entry, "should be \"after <app>\"");
				}
				App.After.push_back(Words[1]);
				continue;
			}
			if (Words[0][0] == '=')
			{
				if (Words.size() != 1 || !IsFingerprint(std::string_view(Words[0]).substr(1)) || !App.Interface.empty())
				{
					Refuse(Entry, "should be one \"=<fingerprint>\" in lowercase hexadecimal");
				}
				App.Interface = Words[0].substr(1);
				continue;
			}
			FAppDef::FNeed Need;
			Need.App = Words[0];
			if (!IsName(Need.App))
			{
				Refuse(Entry, "does not start with an app name (lowercase letters, digits and '_')");
			}
			size_t At = 1;
			if (At < Words.size() && Words[At][0] != '@')
			{
				Need.Min = Words[At++];
				if (!IsVersion(Need.Min))
				{
					Refuse(Entry, "has a version that is not numbers and dots");
				}
			}
			if (At < Words.size() && Words[At][0] == '@')
			{
				const std::string_view Built = std::string_view(Words[At++]).substr(1);
				const size_t Colon = Built.find(':');
				Need.Built = std::string(Built.substr(0, Colon));
				if (Colon != std::string_view::npos)
				{
					Need.Interface = std::string(Built.substr(Colon + 1));
				}
				if (!IsVersion(Need.Built) || (Colon != std::string_view::npos && !IsFingerprint(Need.Interface)))
				{
					Refuse(Entry, "has a build note that is not \"@<version>:<fingerprint>\"");
				}
			}
			if (At != Words.size())
			{
				Refuse(Entry, "has more than a name, a version and a build note");
			}
			if (Need.App == App.Name || std::find(App.Depends.begin(), App.Depends.end(), Need.App) != App.Depends.end())
			{
				Refuse(Entry, "names an app twice, or the app itself");
			}
			App.Depends.push_back(Need.App);
			App.Needs.push_back(std::move(Need));
		}
	}

	std::vector<Host::FAppProblem> NeedsProblems(const std::set<std::string>& Want)
	{
		FRuntime& Runtime = TheRuntime();
		std::vector<Host::FAppProblem> Out;
		const auto Add = [&](const std::string& App, std::string Text)
		{ Out.push_back(Problem(Host::FAppProblem::Error, App, std::move(Text))); };
		for (const std::string& Name : Want)
		{
			const auto FoundEntry = Runtime.ByName.find(Name);
			if (FoundEntry == Runtime.ByName.end())
			{
				Add(Name, NotMounted(Name) + ". Put it back, or open the database without the app: strata apps check --off " + Name);
				continue;
			}
			for (const FAppDef::FNeed& Need : FoundEntry->second->Needs)
			{
				const auto NeededApp = Runtime.ByName.find(Need.App);
				if (NeededApp == Runtime.ByName.end())
				{
					Add(Name, "app '" + Name + "' depends on '" + Need.App + "', which is not mounted");
				}
				else if (!Want.count(Need.App))
				{
					Add(Name, "app '" + Name + "' needs app '" + Need.App + "'");
				}
				else if (!DoesVersionFit(Need.Min, NeededApp->second->Version))
				{
					Add(Name, "app '" + Name + "' needs " + Need.App + " " + VersionRangeText(Need.Min) + ", and " + Need.App + " " + NeededApp->second->Version + " is mounted");
				}
			}
		}
		// Circles, through "depends" and the "after" that count. Each is said once, from its first app by name.
		std::map<std::string, int> State; // 1: being walked, 2: done
		std::vector<std::string> Path;
		std::function<void(const std::string&)> Walk = [&](const std::string& Name)
		{
			State[Name] = 1;
			Path.push_back(Name);
			const auto FoundEntry = Runtime.ByName.find(Name);
			for (const std::string& Next : FoundEntry == Runtime.ByName.end() ? std::vector<std::string>() : AppsToSetUpBefore(*FoundEntry->second, Want))
			{
				if (!Want.count(Next) || !Runtime.ByName.count(Next) || State[Next] == 2)
				{
					continue;
				}
				if (State[Next] == 1)
				{
					std::string Circle;
					for (auto At = std::find(Path.begin(), Path.end(), Next); At != Path.end(); ++At)
					{
						Circle += *At + " -> ";
					}
					Add(Next, "app '" + Next + "' depends on itself through other apps: " + Circle + Next);
					continue;
				}
				Walk(Next);
			}
			Path.pop_back();
			State[Name] = 2;
		};
		for (const std::string& Name : Want)
		{
			if (!State[Name])
			{
				Walk(Name);
			}
		}
		return Out;
	}

	std::vector<FAppDef*> FRuntime::Order(const std::set<std::string>& Want)
	{
		const std::vector<Host::FAppProblem> Problems = NeedsProblems(Want);
		if (!Problems.empty())
		{
			std::string Text;
			for (const Host::FAppProblem& Found : Problems)
			{
				Text += (Text.empty() ? "" : "; ") + Found.Text;
			}
			throw FError(Text);
		}
		std::vector<FAppDef*> Out;
		std::set<std::string> Placed;
		while (Out.size() < Want.size())
		{
			FAppDef* Next = nullptr;
			for (const std::string& Name : Want) // in the order of their names
			{
				FAppDef* App = ByName[Name];
				const std::vector<std::string> Before = AppsToSetUpBefore(*App, Want);
				const bool bReady = !Placed.count(Name) && (Name == "base" || !Want.count("base") || Placed.count("base")) &&
				                    std::all_of(Before.begin(), Before.end(), [&](const std::string& Other)
				{ return Placed.count(Other) != 0; });
				if (bReady)
				{
					Next = App;
					break;
				}
			}
			if (!Next)
			{
				throw FError("the apps cannot be put in order"); // NeedsProblems finds every circle first
			}
			Placed.insert(Next->Name);
			Out.push_back(Next);
		}
		return Out;
	}

	FStoredApps ReadStoredApps(IStore& Store)
	{
		FStoredApps Stored;
		for (const std::string& Name : Store.LoadApps())
		{
			Stored.Installed.insert(Name);
		}
		if (Stored.Installed.empty())
		{
			return Stored; // a new database: its tables are not there yet
		}
		// access: none, the system reads which apps are installed and the choices kept about them, before any user exists
		const std::vector<st_id> Modules = Store.Search("ir_module_module", {}, {});
		for (const std::vector<FVal>& Row : Store.Read("ir_module_module", Modules, {"name", "state", "latest_version"}))
		{
			if (Row.size() == 3 && Row[1].Text() == "installed")
			{
				Stored.Versions[Row[0].Text()] = Row[2].IsNull() ? "" : Row[2].Text();
			}
		}
		// access: none, as above
		const std::vector<st_id> Parameters = Store.Search("ir_config_parameter", {}, {});
		for (const std::vector<FVal>& Row : Store.Read("ir_config_parameter", Parameters, {"key", "value"}))
		{
			if (Row.size() == 2 && Row[0].Text().rfind(ChoicePrefix, 0) == 0)
			{
				Stored.Choices[Row[0].Text().substr(std::string(ChoicePrefix).size())] = Row[1].Text();
			}
		}
		return Stored;
	}

	// What a choice to run a library without protections is kept as: it ends when the library lacks something else.
	static std::string WeakChoice(const std::string& Missing)
	{
		return "run without: " + Missing;
	}

	void MountAccepted(const FStoredApps& Stored)
	{
		for (const auto& [App, Choice] : Stored.Choices)
		{
			const auto Weak = TheRuntime().Weak.find(App);
			if (Weak != TheRuntime().Weak.end() && !Weak->second.bRuns && Choice == WeakChoice(Weak->second.Missing)) // untested (without "Weak != TheRuntime().Weak.end()"): memory past the end is then read, and what that gives is chance
			{
				std::string Why; // kept in Unmounted too
				MountLibrary(std::string(Weak->second.Path), Why, true);
			}
		}
	}

	std::string BuildProblems(const FAppDef& App, const std::map<std::string, std::string>& Choices, std::vector<Host::FAppProblem>& Out)
	{
		FRuntime& Runtime = TheRuntime();
		std::string Key, Seen;
		for (const FAppDef::FNeed& Need : App.Needs)
		{
			const auto NeededApp = Runtime.ByName.find(Need.App);
			if (Need.Built.empty() || NeededApp == Runtime.ByName.end())
			{
				continue; // nothing recorded, or said by NeedsProblems
			}
			const FAppDef& Other = *NeededApp->second;
			const std::string Saw = Need.App + " " + Need.Built + (Need.Interface.empty() ? "" : " (headers " + Need.Interface + ")");
			const std::string Now = Need.App + " " + Other.Version + (Other.Interface.empty() ? "" : " (headers " + Other.Interface + ")");
			if (MajorVersion(Need.Built) != MajorVersion(Other.Version))
			{
				Out.push_back(Problem(Host::FAppProblem::Error, App.Name,
				                      "app '" + App.Name + "' was built against " + Saw + ", and " + Now + " is mounted: a new major version breaks what was built against an older one. Rebuild " + App.Name + ", or switch it off"));
			}
			else if (CompareVersions(Need.Built, Other.Version) != 0 || (!Need.Interface.empty() && !Other.Interface.empty() && Need.Interface != Other.Interface))
			{
				Key += (Key.empty() ? "" : ", ") + Need.App + " " + Other.Version + ":" + Other.Interface;
				Seen += (Seen.empty() ? "" : "; ") + Saw + ", and " + Now + " is mounted";
			}
		}
		if (Key.empty())
		{
			return Key;
		}
		const auto Choice = Choices.find(App.Name);
		if (Choice != Choices.end() && Choice->second == "run anyway: " + Key)
		{
			Out.push_back(Problem(Host::FAppProblem::Note, App.Name, "app '" + App.Name + "' runs anyway, as the admin chose, though it was built against " + Seen));
		}
		else
		{
			Out.push_back(Problem(Host::FAppProblem::Warning, App.Name,
			                      "app '" + App.Name + "' was built against " + Seen + ". It may misbehave: rebuild it, run it anyway or switch it off (strata apps check)"));
		}
		return Key;
	}

	std::vector<Host::FAppProblem> StartProblems(FStoredApps& Stored, std::set<std::string>& Off)
	{
		FRuntime& Runtime = TheRuntime();
		std::vector<Host::FAppProblem> Out;
		std::set<std::string> Want = Stored.Installed;
		Want.insert("base");
		Off.clear();
		for (const auto& [App, Choice] : Stored.Choices)
		{
			if (Choice == "off" && Want.count(App) && App != "base")
			{
				Off.insert(App);
				Out.push_back(Problem(Host::FAppProblem::Note, App,
				                      "app '" + App + "' is switched off by the admin: nothing of it runs or shows, its tables and records are kept (strata apps check --on " + App + " brings it back)"));
			}
		}
		std::vector<std::string> Look(Want.begin(), Want.end());
		for (size_t At = 0; At < Look.size(); ++At) // grows: what is installed along may need another in turn
		{
			const std::string Name = Look[At];
			const auto FoundEntry = Runtime.ByName.find(Name);
			if (FoundEntry == Runtime.ByName.end() || Off.count(Name))
			{
				continue;
			}
			for (const std::string& NeededApp : FoundEntry->second->Depends)
			{
				if (Runtime.ByName.count(NeededApp) && Want.insert(NeededApp).second)
				{
					Stored.Installed.insert(NeededApp);
					Look.push_back(NeededApp);
					Out.push_back(Problem(Host::FAppProblem::Note, NeededApp, "app '" + NeededApp + "' is installed along: '" + Name + "' needs it since its last version"));
				}
			}
		}
		for (bool bMore = !Off.empty(); bMore;) // what needs a switched-off app cannot run either
		{
			bMore = false;
			for (const std::string& Name : Want)
			{
				const auto FoundEntry = Runtime.ByName.find(Name);
				if (Off.count(Name) || FoundEntry == Runtime.ByName.end())
				{
					continue;
				}
				for (const std::string& NeededApp : FoundEntry->second->Depends)
				{
					if (Off.count(NeededApp))
					{
						Off.insert(Name);
						Out.push_back(Problem(Host::FAppProblem::Note, Name, "app '" + Name + "' is switched off too: it needs '" + NeededApp + "', which is switched off"));
						bMore = true;
						break;
					}
				}
			}
		}
		std::set<std::string> Active;
		for (const std::string& Name : Want)
		{
			if (!Off.count(Name))
			{
				Active.insert(Name);
			}
		}
		for (Host::FAppProblem& Found : NeedsProblems(Active))
		{
			Out.push_back(std::move(Found));
		}
		// Every installed app's library must be there, and not older than the database. One that is lost
		// for good can be switched off, and the database opens without it (the owner, 2026-12-11).
		for (const std::string& Name : Want)
		{
			const auto FoundEntry = Runtime.ByName.find(Name);
			if (FoundEntry == Runtime.ByName.end())
			{
				if (Off.count(Name)) // one that would run is said above
				{
					Out.push_back(Problem(Host::FAppProblem::Note, Name, NotMounted(Name) + ". It is switched off, so the database opens without it"));
				}
				continue;
			}
			const FAppDef& App = *FoundEntry->second;
			const auto Was = Stored.Versions.find(Name);
			if (Was != Stored.Versions.end() && !Was->second.empty() && CompareVersions(App.Version, Was->second) < 0)
			{
				Out.push_back(Problem(Host::FAppProblem::Error, Name,
				                      "app '" + Name + "' is at version " + App.Version + " in its library, older than the database, which has it at " + Was->second + ": mount that version or a newer one"));
			}
			if (!Off.count(Name))
			{
				BuildProblems(App, Stored.Choices, Out);
				const auto Weak = Runtime.Weak.find(Name);
				if (Weak != Runtime.Weak.end() && Weak->second.bRuns)
				{
					Out.push_back(Problem(Host::FAppProblem::Note, Name, "app '" + Name + "' runs anyway, as the admin chose, though it was built without " + Weak->second.Missing));
				}
			}
		}
		return Out;
	}

} // namespace Strata::Core

namespace Strata::Host
{
	using namespace Strata::Core;

	namespace
	{
		// Keeps the admin's choice for one app in ir.config_parameter ("" takes it away).
		void KeepChoice(IStore& Store, const std::string& App, const std::string& Value)
		{
			FStoreTerm Term;
			Term.Column = "key";
			Term.OperatorCode = ST_EQ;
			Term.Value = FVal::OfStr(ChoicePrefix + App);
			// access: none, the system keeps an administrator's choice about an app
			const std::vector<st_id> Ids = Store.Search("ir_config_parameter", {Term}, {});
			if (Value.empty())
			{
				if (!Ids.empty())
				{
					Store.Remove("ir_config_parameter", Ids);
				}
			}
			else if (!Ids.empty())
			{
				Store.Update("ir_config_parameter", Ids, FRow{{"value", FVal::OfStr(Value)}});
			}
			else
			{
				Store.Insert("ir_config_parameter", FRow{{"key", FVal::OfStr(ChoicePrefix + App)}, {"value", FVal::OfStr(Value)}});
			}
		}
		// Several choices, all of them or none.
		void KeepChoices(IStore& Store, const std::map<std::string, std::string>& Choices)
		{
			Store.Begin(); // untested: without a transaction each would be kept by itself, which only a lost connection shows
			try
			{
				for (const auto& [App, Value] : Choices)
				{
					KeepChoice(Store, App, Value);
				}
				Store.Commit();
			}
			catch (...)
			{
				Store.Rollback(); // untested: only a database that fails halfway comes here
				throw;            // untested: as above
			}
		}
	} // namespace

	bool CheckApps(const std::string& Storage, std::vector<FAppProblem>& Out, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			std::unique_lock Lock(Runtime.Mutex);
			if (!Storage.empty() && Runtime.Database)
			{
				throw FError("a database is open: check that one with no storage named, or close it first");
			}
			// "": the database in use, which the first use opens empty in memory, as every other call does.
			FStoredApps Stored = ReadStoredApps(Storage.empty() ? Runtime.OwningDatabase().LiveSchemaStore() : *MakeStore(Storage));
			MountAccepted(Stored);
			std::set<std::string> Off;
			Out = StartProblems(Stored, Off);
			return true;
		}
		catch (const std::exception& Exception)
		{
			ErrorText = Exception.what();
			return false;
		}
	}

	std::vector<FAppProblem> CheckMountedApps()
	{
		FRuntime& Runtime = TheRuntime();
		std::unique_lock Lock(Runtime.Mutex);
		FStoredApps Stored;
		for (const FAppDef& App : Runtime.Apps)
		{
			Stored.Installed.insert(App.Name); // every mounted app, as if all were installed
		}
		std::set<std::string> Off;
		std::vector<FAppProblem> Out = StartProblems(Stored, Off);
		for (const auto& [File, Refusal] : Runtime.Unmounted)
		{
			if (!Runtime.ByName.count(Refusal.App)) // stale or refused: installed, it would keep the database shut
			{
				Out.push_back(Problem(FAppProblem::Error, Refusal.App, "library '" + File + "' was not mounted: " + Refusal.Path + ": " + Refusal.Why));
			}
		}
		return Out;
	}

	bool ChooseForApp(const std::string& Storage, const std::string& App, const std::string& Choice, std::vector<std::string>& Changed, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			std::unique_lock Lock(Runtime.Mutex);
			if (Runtime.Database)
			{
				throw FError("close the database first: a choice is read when it is opened");
			}
			if (Storage.empty())
			{
				throw FError("name the database the choice is kept in");
			}
			const std::unique_ptr<IStore> Store = MakeStore(Storage);
			const FStoredApps Stored = ReadStoredApps(*Store);
			if (App == "base" || !Stored.Installed.count(App))
			{
				throw FError(App == "base" ? "the base app always runs" : "app '" + App + "' is not installed in this database");
			}
			std::map<std::string, std::string> Next = Stored.Choices;
			// The installed apps that need `Name`, or that `Name` needs, followed through.
			const auto Follow = [&](const std::string& Name, bool bNeededBy)
			{
				std::set<std::string> Found{Name};
				for (bool bMore = true; bMore;)
				{
					bMore = false;
					for (const std::string& Other : Stored.Installed)
					{
						const auto FoundEntry = Runtime.ByName.find(Other);
						if (FoundEntry == Runtime.ByName.end() || Other == "base")
						{
							continue;
						}
						for (const std::string& NeededApp : FoundEntry->second->Depends)
						{
							const bool bLinked = bNeededBy ? Found.count(NeededApp) && !Found.count(Other) : Found.count(Other) && !Found.count(NeededApp) && NeededApp != "base";
							if (bLinked)
							{
								Found.insert(bNeededBy ? Other : NeededApp);
								bMore = true;
							}
						}
					}
				}
				return Found;
			};
			if (Choice == "off")
			{
				for (const std::string& Name : Follow(App, true))
				{
					Next[Name] = "off";
				}
			}
			else if (Choice == "on")
			{
				for (const std::string& Name : Follow(App, false))
				{
					if (Next.count(Name) && Next[Name] == "off")
					{
						Next.erase(Name);
					}
				}
			}
			else if (Choice == "run anyway")
			{
				const auto FoundEntry = Runtime.ByName.find(App);
				const auto Weak = Runtime.Weak.find(App);
				const bool bWeak = FoundEntry == Runtime.ByName.end() && Weak != Runtime.Weak.end();
				if (FoundEntry == Runtime.ByName.end() && !bWeak)
				{
					throw FError("app '" + App + "' is not mounted: there is nothing to run");
				}
				std::vector<FAppProblem> Found;
				const std::string Key = bWeak ? "" : BuildProblems(*FoundEntry->second, {}, Found);
				for (const FAppProblem& Each : Found)
				{
					if (Each.Kind == FAppProblem::Error)
					{
						throw FError(Each.Text + ". A real break cannot be run anyway");
					}
				}
				if (Key.empty() && !bWeak)
				{
					throw FError("app '" + App + "' was built against what is mounted now: there is nothing to accept");
				}
				Next[App] = bWeak ? WeakChoice(Weak->second.Missing) : "run anyway: " + Key;
			}
			else
			{
				throw FError("the choices are \"off\", \"on\" and \"run anyway\"");
			}
			std::set<std::string> Names;
			for (const auto& [Name, Value] : Stored.Choices)
			{
				Names.insert(Name);
			}
			for (const auto& [Name, Value] : Next)
			{
				Names.insert(Name);
			}
			std::map<std::string, std::string> Differ;
			for (const std::string& Name : Names)
			{
				const auto Was = Stored.Choices.find(Name);
				const auto Will = Next.find(Name);
				const std::string Before = Was == Stored.Choices.end() ? "" : Was->second, After = Will == Next.end() ? "" : Will->second;
				if (Before != After)
				{
					Differ[Name] = After;
					Changed.push_back(Name);
				}
			}
			KeepChoices(*Store, Differ);
			return true;
		}
		catch (const std::exception& Exception)
		{
			ErrorText = Exception.what();
			return false;
		}
	}

	bool RunWeak(const std::string& Name, std::string& ErrorText)
	{
		try
		{
			FRuntime& Runtime = TheRuntime();
			std::unique_lock Lock(Runtime.Mutex);
			const auto Weak = Runtime.Weak.find(Name);
			if (Weak == Runtime.Weak.end() || Weak->second.bRuns)
			{
				throw FError("there is no library '" + Name + "' that was refused for the protections it was built without");
			}
			// The choice is stored first: a library that runs without it would be gone at the next
			// start, and with it whatever was installed from it meanwhile.
			const std::string Path = Weak->second.Path, Choice = WeakChoice(Weak->second.Missing);
			KeepChoices(Runtime.OwningDatabase().LiveSchemaStore(), {{Name, Choice}});
			if (!MountLibrary(Path, ErrorText, true)) // untested: the library was read when it was refused; only a file that went away since fails here
			{
				KeepChoices(Runtime.OwningDatabase().LiveSchemaStore(), {{Name, std::string()}}); // untested: as above
				return false;                                                                     // untested: as above
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			ErrorText = Exception.what();
			return false;
		}
	}

	std::vector<std::string> NameDecided()
	{
		FRuntime& Runtime = TheRuntime();
		std::unique_lock Lock(Runtime.Mutex);
		FDatabase& Database = Runtime.OwningDatabase();
		const FRegistry& ModelRegistry = *Database.ModelRegistry;
		std::set<std::string> Installed;
		std::map<std::string, size_t> Place;
		for (const FAppDef* App : ModelRegistry.Apps)
		{
			Place[App->Name] = Place.size();
			Installed.insert(App->Name);
		}
		// What comes before each app for a reason: what it depends on and what it names in "after", followed through.
		std::map<std::string, std::set<std::string>> Before;
		for (const FAppDef* App : ModelRegistry.Apps)
		{
			std::set<std::string>& Mine = Before[App->Name];
			for (const std::string& Other : AppsToSetUpBefore(*App, Installed))
			{
				Mine.insert(Other);
				Mine.insert(Before[Other].begin(), Before[Other].end());
			}
		}
		std::set<std::string> Out;
		// Every two apps of `Apps` (in the order they take effect) that neither depends on nor names the other.
		const auto Look = [&](const std::string& Where, const std::vector<std::string>& Apps, const char* Why = "of their names")
		{
			for (size_t First = 0; First < Apps.size(); ++First)
			{
				for (size_t Second = First + 1; Second < Apps.size(); ++Second)
				{
					const std::string &One = Apps[First], &Two = Apps[Second];
					if (One != Two && One != "base" && !Before[Two].count(One) && !Before[One].count(Two))
					{
						Out.insert(Where + ": '" + One + "' comes before '" + Two + "' only because " + Why);
					}
				}
			}
		};
		const auto InOrder = [&](std::vector<std::string> Apps)
		{
			std::sort(Apps.begin(), Apps.end(), [&](const std::string& Left, const std::string& Right)
			{ return Place[Left] < Place[Right]; });
			return Apps;
		};
		for (const auto& Model : ModelRegistry.Models)
		{
			for (size_t Method = 0; Method < Model->ChainOwner.size(); ++Method)
			{
				if (Model->ChainOwner[Method].size() > 1)
				{
					Look(Model->NameText + ", method " + NameToText(MethodName(static_cast<uint32_t>(Method))), InOrder(Model->ChainOwner[Method]));
				}
			}
			for (const Core::FField& Field : Model->Fields)
			{
				if (!Field.bInherited && Field.Apps.size() > 1)
				{
					Look(Model->NameText + ", field " + NameToText(Field.Name), InOrder(Field.Apps));
				}
			}
		}
		// Subscribers to one event are called in the order of their apps.
		std::map<std::string, std::vector<std::string>> Events, Writers;
		for (const FAppDef* App : ModelRegistry.Apps)
		{
			for (const FSubDef& Sub : App->Subs)
			{
				Events[NameToText(Sub.Event)].push_back(App->Name);
			}
			for (const std::string& Id : DataIds(*App))
			{
				Writers[Id].push_back(App->Name);
			}
		}
		for (const auto& [Event, Apps] : Events)
		{
			Look("event " + Event, Apps);
		}
		// A record two apps' data files give keeps the values of the one loaded last.
		for (const auto& [Id, Apps] : Writers)
		{
			Look("record " + Id, Apps, "of their names, or which was installed or upgraded last");
		}
		// Changes to one view at the same priority are applied in the order their records were made.
		Core::FEnv Env(&Database);
		const Strata::FEnv AppEnv(&Env.Abi);
		std::map<st_id, std::string> Owner, Named; // a view: the app its record is from; its external id
		const FRecordset Ids = Base::Search(AppEnv["ir.model.data"], FDomain{{"model", ST_EQ, "ir.ui.view"}});
		for (uint32_t Index = 0; Index < Ids.Num(); ++Index)
		{
			const FRecordset Row = Ids[Index];
			const st_id View = static_cast<st_id>(Row.Get("res_id").AsInt());
			Owner[View] = std::string(Row.Get("module").AsStr());
			Named[View] = Owner[View] + "." + std::string(Row.Get("name").AsStr());
		}
		const FRecordset Changes = Base::Search(AppEnv["ir.ui.view"], FDomain{{"inherit_id", ST_NE, FValue()}}.OrderBy("priority, id"));
		std::map<std::pair<int64_t, int64_t>, std::vector<std::string>> Changers; // (view changed, priority): the apps, in order
		for (uint32_t Index = 0; Index < Changes.Num(); ++Index)
		{
			const auto From = Owner.find(Changes[Index].Id());
			if (From != Owner.end()) // a view made in code, with no external id, is no app's
			{
				Changers[{Changes[Index].Get("inherit_id").AsInt(), Changes[Index].Get("priority").AsInt()}].push_back(From->second);
			}
		}
		for (const auto& [Key, Apps] : Changers)
		{
			const auto Name = Named.find(static_cast<st_id>(Key.first));
			Look("view " + (Name == Named.end() ? std::to_string(Key.first) : Name->second), Apps, "their changes were made in that order (by their names, or which was installed first)");
		}
		return std::vector<std::string>(Out.begin(), Out.end());
	}

} // namespace Strata::Host
