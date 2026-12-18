// What the commands of the `strata` program share: how it is used, mounting the apps, and saying what is wrong with them.
#include "commands/Commands.h"

#include "basics/ChildProcess.h"
#include "basics/Text.h"

#include <fstream>
#include <iostream>

namespace Strata::Commands
{

	int Usage()
	{
		std::cout << "strata - runtime-composed models in C++\n\n"
					 "  strata new <name> [folder]             create a new app (default folder: apps/<name>)\n"
					 "  strata list <apps-folder>              mount every app library in a folder and list them\n"
					 "  strata apps check <apps-folder> [options]\n"
					 "                                         list what is wrong between the apps, their libraries and the\n"
					 "                                         database, and choose per app what to do about it:\n"
					 "      --db <storage>                     the database to check (or STRATA_DATABASE); without one, every\n"
					 "                                         mounted app is checked as if all were installed\n"
					 "      --rebuild <app>[,<app>...]         build these apps again first (cmake --build)\n"
					 "      --build-dir <folder>               the build folder for that (default: the one above the apps folder)\n"
					 "      --run-anyway <app>[,<app>...]      accept their present mismatch; a different one warns again\n"
					 "      --off <app>[,<app>...]             switch them off, and the apps that need them; records stay\n"
					 "      --on <app>[,<app>...]              switch them back on, and the apps they need\n"
					 "  strata describe <apps-folder> <app>... install apps on a scratch database and show the result\n"
					 "  strata gather <app-source-folder> <apps-folder> [<code-folder>...]\n"
					 "                                         collect the texts to translate into i18n/<app>.pot, and bring\n"
					 "                                         every i18n/<language>.po in line with it; the code folders are\n"
					 "                                         read too (base's texts are also in the host's code, src)\n"
					 "  strata passwd [<apps-folder>] <login> [options of serve] [--two-factor-off]\n"
					 "                                         give a user a new password, read from the next line typed:\n"
					 "                                         for an administrator who forgot theirs\n"
					 "  strata master-password [-c <file>]     the password of the database manager, asked for and kept in the settings file\n"
					 "  strata config [file]                   write a settings file to begin with (strata.conf), every setting explained\n"
					 "  strata serve [<apps-folder>] [options] answer JSON requests from this computer (http://127.0.0.1:8700/api)\n"
				  << Server::ExplainOptions();
		return 2;
	}

	bool WriteFile(const FileSystem::path& Path, const std::string& Text)
	{
		std::ofstream Out(Path, std::ios::binary);
		Out << Text;
		return static_cast<bool>(Out);
	}

	void AddNames(std::vector<std::string>& Out, const std::string& Names)
	{
		for (size_t At = 0; At <= Names.size();)
		{
			size_t End = Names.find(',', At);
			if (End == std::string::npos)
			{
				End = Names.size();
			}
			if (End > At)
			{
				Out.push_back(Names.substr(At, End - At));
			}
			At = End + 1;
		}
	}

	bool Mount(const std::string& FolderPath)
	{
		std::vector<std::string> Errors;
		Host::MountDir(FolderPath, Errors);
		for (const std::string& Problem : Errors)
		{
			std::cerr << "not mounted: " << Problem << "\n";
		}
		return Errors.empty();
	}

	void MountAll(const Server::FServerSettings& Settings)
	{
		for (const std::string& Folder : Settings.AppsFolders)
		{
			Mount(Folder);
		}
	}

	namespace
	{

		// The folder this program is in.
		std::string ProgramFolder()
		{
			return Core::Utf8Of(Core::OwnProgram().parent_path());
		}

	} // namespace

	Server::FServerSettings ReadSettings(const FArguments& Args, std::vector<std::string>& Left)
	{
		std::vector<std::string> Warnings;
		Server::FServerSettings Settings = Server::ReadServerSettings(Args, ProgramFolder(), [](const char* Name)
		{ return Core::EnvironmentValue(Name); }, Left, Warnings);
		for (const std::string& Warning : Warnings)
		{
			std::cerr << "warning: " << Warning << "\n";
		}
		if (!Settings.File.empty())
		{
			std::cout << "settings from " << Settings.File << "\n";
		}
		return Settings;
	}

	void TakeAppsFolder(std::vector<std::string>& Left, Server::FServerSettings& Settings)
	{
		if (!Left.empty() && !Left.front().starts_with('-'))
		{
			Settings.AppsFolders = {Left.front()};
			Left.erase(Left.begin());
		}
	}

	namespace
	{

		// Said so nobody can miss it: framed in lines of '!', on the error stream.
		void PrintFramedWarning(const std::string& Title, const std::vector<std::string>& Lines)
		{
			const std::string Bar(100, '!');
			std::cerr << "\n"
					  << Bar << "\n!!  " << Title << "\n"
					  << Bar << "\n";
			for (const std::string& Line : Lines)
			{
				std::cerr << "!!  - " << Line << "\n";
			}
			std::cerr << Bar << "\n\n";
		}

		// The problems of one kind, as lines.
		std::vector<std::string> Lines(const std::vector<Host::FAppProblem>& Problems, Host::FAppProblem::EKind Kind)
		{
			std::vector<std::string> Out;
			for (const Host::FAppProblem& Found : Problems)
			{
				if (Found.Kind == Kind)
				{
					Out.push_back(Found.Text);
				}
			}
			return Out;
		}

	} // namespace

	bool SayProblems(const std::vector<Host::FAppProblem>& Problems, const std::string& Folder)
	{
		const std::vector<std::string> Errors = Lines(Problems, Host::FAppProblem::Error), Warnings = Lines(Problems, Host::FAppProblem::Warning);
		if (!Errors.empty())
		{
			PrintFramedWarning("ERROR: " + std::to_string(Errors.size()) + " problem(s) with the apps: a database that has them installed is not opened", Errors);
		}
		if (!Warnings.empty())
		{
			PrintFramedWarning("WARNING: " + std::to_string(Warnings.size()) + " problem(s) with the apps: they run, but may misbehave", Warnings);
		}
		for (const std::string& Note : Lines(Problems, Host::FAppProblem::Note))
		{
			std::cout << "note: " << Note << "\n";
		}
		if (!Errors.empty() || !Warnings.empty())
		{
			std::cerr << "`strata apps check " << Folder << " --db <storage>` lists them and lets you choose, per app: --rebuild, --run-anyway, --off\n\n";
		}
		return Errors.empty();
	}

} // namespace Strata::Commands
