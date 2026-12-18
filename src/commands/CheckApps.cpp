// strata apps check: what is wrong between the apps, their libraries and the database, and what to do about it per app.
#include "commands/Commands.h"

#include "basics/Text.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <set>

namespace Strata::Commands
{

	namespace
	{

		// Builds one app's library again with CMake. Nothing from a library reaches the command line:
		// the name is checked, the folder must be a CMake build folder, and neither may hold a quote or a shell sign.
		bool Rebuild(const std::string& App, const FileSystem::path& BuildDir)
		{
			const bool bName = !App.empty() && std::all_of(App.begin(), App.end(), [](char Character)
			{ return (Character >= 'a' && Character <= 'z') || (Character >= '0' && Character <= '9') || Character == '_'; });
			const std::string FolderPath = BuildDir.string();
			std::error_code FileError;
			if (!bName || !FileSystem::exists(BuildDir / "CMakeCache.txt", FileError) || FolderPath.find_first_of("\"%!^&|<>$`\r\n") != std::string::npos)
			{
				std::cerr << "cannot rebuild '" << App << "': " << (bName ? FolderPath + " is not a CMake build folder (give --build-dir)" : "that is not an app name") << "\n";
				return false;
			}
			const std::string Command = "cmake --build \"" + FolderPath + "\" --target app_" + App;
			std::cout << "rebuilding " << App << ": " << Command << std::endl;
			// NOLINTNEXTLINE(bugprone-command-processor,concurrency-mt-unsafe): what reaches it is checked above, and one thread runs here
			if (std::system(Command.c_str()) != 0)
			{
				std::cerr << "the rebuild of '" << App << "' failed; on Windows, run it from a Visual Studio developer prompt\n";
				return false;
			}
			return true;
		}

		// What `strata apps check` was asked for.
		struct FCheckOptions
		{
			std::string Folder, Storage;
			FileSystem::path BuildDir;
			std::vector<std::string> Rebuilds;
			std::vector<std::pair<std::string, std::string>> Choices; // (app, choice), in the order given
		};

		// Reads the words after `check`: options with a value each. False when they are wrong.
		bool ReadOptions(const FArguments& Args, FCheckOptions& Options)
		{
			Options.Folder = Args[1];
			Options.Storage = Core::EnvironmentValue("STRATA_DATABASE");
			Options.BuildDir = FileSystem::path(Options.Folder).parent_path();
			for (size_t Index = 2; Index + 1 < Args.size(); Index += 2)
			{
				const std::string& Flag = Args[Index];
				std::vector<std::string> Names;
				AddNames(Names, Args[Index + 1]);
				if (Flag == "--db")
				{
					Options.Storage = Args[Index + 1];
				}
				else if (Flag == "--build-dir")
				{
					Options.BuildDir = Args[Index + 1];
				}
				else if (Flag == "--rebuild")
				{
					Options.Rebuilds.insert(Options.Rebuilds.end(), Names.begin(), Names.end());
				}
				else if (Flag == "--run-anyway" || Flag == "--off" || Flag == "--on")
				{
					for (const std::string& Name : Names)
					{
						Options.Choices.emplace_back(Name, Flag == "--run-anyway" ? "run anyway" : Flag.substr(2));
					}
				}
				else
				{
					return false;
				}
			}
			return Args.size() % 2 == 0;
		}

		// Does what the admin chose for each app; true when all of it could be done.
		bool MakeChoices(const FCheckOptions& Options)
		{
			bool bOk = true;
			for (const auto& [App, Choice] : Options.Choices)
			{
				std::string ErrorText;
				std::vector<std::string> Changed;
				if (!Host::ChooseForApp(Options.Storage, App, Choice, Changed, ErrorText))
				{
					std::cerr << "'" << Choice << "' for " << App << ": " << ErrorText << "\n";
					bOk = false;
					continue;
				}
				std::cout << (Choice == "off" ? "switched off:" : Choice == "on" ? "switched on:"
				                                                                 : "runs anyway:");
				for (const std::string& Name : Changed)
				{
					std::cout << " " << Name;
				}
				std::cout << (Changed.empty() ? " nothing changed" : "") << "\n";
			}
			return bOk;
		}

		// Where only names decide the order: shown for the mounted apps that are not broken, installed together.
		void SayWhereNamesDecide(const std::vector<Host::FAppProblem>& Problems)
		{
			std::set<std::string> Broken;
			for (const Host::FAppProblem& Found : Problems)
			{
				if (Found.Kind == Host::FAppProblem::Error)
				{
					Broken.insert(Found.App);
				}
			}
			std::vector<std::string> Together;
			for (const Host::FAppInfo& Info : Host::Apps())
			{
				if (Info.Name != "base" && !Broken.count(Info.Name))
				{
					Together.push_back(Info.Name);
				}
			}
			std::string ErrorText;
			if (!Host::Open("memory", ErrorText) || !Host::Install(Together, ErrorText))
			{
				std::cout << "the order of the apps could not be looked at: " << ErrorText << "\n";
				return;
			}
			const std::vector<std::string> ByName = Host::NameDecided();
			std::cout << "\nwhere only their names decide the order of the mounted apps (\"after\" in app.json decides it instead):\n";
			for (const std::string& Spot : ByName)
			{
				std::cout << "  " << Spot << "\n";
			}
			std::cout << (ByName.empty() ? "  nowhere\n" : "");
		}

	} // namespace

	int CheckApps(const FArguments& Args)
	{
		FCheckOptions Options;
		if (Args.size() < 2 || Args[0] != "check" || !ReadOptions(Args, Options))
		{
			return Usage();
		}
		bool bOk = true;
		for (const std::string& App : Options.Rebuilds) // before mounting: a mounted library cannot be written over
		{
			bOk = Rebuild(App, Options.BuildDir) && bOk;
		}
		bOk = Mount(Options.Folder) && bOk;
		bOk = MakeChoices(Options) && bOk;
		const bool bMountedOnly = Options.Storage.empty();
		std::string ErrorText;
		std::vector<Host::FAppProblem> Problems = bMountedOnly ? Host::CheckMountedApps() : std::vector<Host::FAppProblem>();
		if (!bMountedOnly && !Host::CheckApps(Options.Storage, Problems, ErrorText))
		{
			std::cerr << "could not read the database: " << ErrorText << "\n"; // the storage text may hold a password: it is not repeated
			return 1;
		}
		std::cout << (bMountedOnly ? "every mounted app, as if all were installed:\n" : "the apps of the database:\n");
		bOk = SayProblems(Problems, Options.Folder) && bOk;
		if (Problems.empty() && bOk)
		{
			std::cout << "no problems\n";
		}
		SayWhereNamesDecide(Problems);
		return bOk ? 0 : 1;
	}

} // namespace Strata::Commands
