// The `strata` command: scaffold an app, list mounted apps, check how they fit together, describe the models, serve them.
#include "Auth.h"
#include "Certificate.h"
#include "Core.h"
#include "Crypto.h"
#include "TwoFactor.h"
#include "Strata/Host.h"
#include "Strata/Server.h"

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#	define WIN32_LEAN_AND_MEAN
#	define NOMINMAX
#	include <windows.h>
#else
#	include <termios.h>
#	include <unistd.h>
#endif

namespace FileSystem = std::filesystem;
using namespace Strata;

namespace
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
					 "  strata gather <app-source-folder> <apps-folder>\n"
					 "                                         collect the texts to translate into i18n/<app>.pot, and bring\n"
					 "                                         every i18n/<language>.po in line with it\n"
					 "  strata passwd <apps-folder> <login> [--db <storage>] [--two-factor-off]\n"
					 "                                         give a user a new password, read from the next line typed:\n"
					 "                                         for an administrator who forgot theirs\n"
					 "  strata serve <apps-folder> [options]   answer JSON requests from this computer (http://127.0.0.1:8700/api)\n"
					 "      --install <app>[,<app>...]         install these apps first\n"
					 "      --upgrade <app>[,<app>...]         load these apps' data files again\n"
					 "      --port <number>                    listen on another port\n"
					 "      --address <address>                let other computers connect too: 0.0.0.0, or one address of this\n"
					 "                                         computer. Connections are then always encrypted (https)\n"
					 "      --https                            encrypt connections from this computer as well\n"
					 "      --certificate <file> --key <file>  the certificate to encrypt them with, instead of Strata's own\n"
					 "      --name <name>[,<name>...]          other names people reach the server under, for its own certificate\n"
					 "      --client <folder>                  also serve the web client built in that folder (client/dist)\n"
					 "      --db <storage>                     where records are kept, for example postgres:dbname=mydb\n"
					 "                                         (or set STRATA_DATABASE, which keeps it off the command line)\n";
		return 2;
	}

	std::string ReplaceAll(std::string Text, const std::string& From, const std::string& To)
	{
		for (size_t FoundAt = 0; (FoundAt = Text.find(From, FoundAt)) != std::string::npos; FoundAt += To.size())
		{
			Text.replace(FoundAt, From.size(), To);
		}
		return Text;
	}

	bool WriteFile(const FileSystem::path& Path, const std::string& Text)
	{
		std::ofstream Out(Path, std::ios::binary);
		Out << Text;
		return static_cast<bool>(Out);
	}

	const char* AppJsonTemplate = R"({
  "name": "@NAME@",
  "version": "1.0",
  "summary": "What this app does",
  "depends": [],
  "data": []
}
)";

	const char* CMakeTemplate = R"(cmake_minimum_required(VERSION 3.20)
if(NOT COMMAND strata_add_app) # building this app on its own
  project(strata_app CXX)
  include("${STRATA_ROOT}/cmake/StrataApp.cmake")
endif()
strata_add_app()
)";

	const char* SourceTemplate = R"(#include <Strata/Model.h>

using namespace Strata;

// A model is a class, declared the way Odoo declares one:
//
//   class Item(models.Model):
//       _name = '@NAME@.item'
//       name = fields.Char(required=True)
//       done = fields.Boolean(default=False)
//
// To add fields and methods to a model another app owns, write _inherit instead
// of _name (and list that app in app.json).
struct F@PASCAL@Item : TModel<F@PASCAL@Item>
{
	static constexpr auto _name = "@NAME@.item";
	static constexpr auto _description = "Item";

	FChar Name = Char("name").Required();
	FBoolean Done = Boolean("done").Default(false);

	// Called as Item.Summary(). Another app can override it: there, an FSuper
	// parameter gives the body Super() to run this version.
	STRATA_METHOD("summary", Summary)
	std::string Summary_Implementation()
{
    return "Item: " + Name;
}
};

STRATA_APP()
{
	App.Register<F@PASCAL@Item>();
}
)";

	int CmdNew(const std::vector<std::string>& Args)
	{
		if (Args.empty())
		{
			return Usage();
		}
		const std::string& Name = Args[0];
		bool bOk = !Name.empty() && std::islower(static_cast<unsigned char>(Name[0]));
		for (char Character : Name)
		{
			bOk = bOk && (std::islower(static_cast<unsigned char>(Character)) || std::isdigit(static_cast<unsigned char>(Character)) || Character == '_');
		}
		if (!bOk)
		{
			std::cerr << "app names use lowercase letters, digits and '_', and start with a letter\n";
			return 1;
		}
		FileSystem::path FolderPath = Args.size() > 1 ? FileSystem::path(Args[1]) : FileSystem::path("apps") / Name;
		std::error_code FileError;
		if (FileSystem::exists(FolderPath, FileError) && !FileSystem::is_empty(FolderPath, FileError))
		{
			std::cerr << FolderPath.string() << " already exists and is not empty\n";
			return 1;
		}
		// The app is "stock_levels"; its namespace and source file are "StockLevels".
		std::string Pascal;
		bool bStartOfWord = true;
		for (char Character : Name)
		{
			if (Character == '_')
			{
				bStartOfWord = true;
				continue;
			}
			Pascal += bStartOfWord ? static_cast<char>(std::toupper(static_cast<unsigned char>(Character))) : Character;
			bStartOfWord = false;
		}
		FileSystem::create_directories(FolderPath, FileError);
		const std::string Source = ReplaceAll(ReplaceAll(SourceTemplate, "@NAME@", Name), "@PASCAL@", Pascal);
		if (FileError || !WriteFile(FolderPath / "app.json", ReplaceAll(AppJsonTemplate, "@NAME@", Name)) || !WriteFile(FolderPath / "CMakeLists.txt", CMakeTemplate) ||
		    !WriteFile(FolderPath / (Pascal + ".cpp"), Source))
		{
			std::cerr << "could not write to " << FolderPath.string() << "\n";
			return 1;
		}
		std::cout << "created app '" << Name << "' in " << FolderPath.string() << "\n"
				  << "  app.json        name, version, the apps it depends on, and its data files\n"
				  << "  " << Pascal << ".cpp   models, fields and methods\n"
				  << "Inside the Strata tree it is built with everything else. To build it on its own, with any compiler:\n"
				  << "  cmake -S " << FolderPath.string() << " -B <build folder> -DSTRATA_ROOT=<strata folder>\n";
		return 0;
	}

	// "a,b,,c" as a, b, c.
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

	int CmdList(const std::vector<std::string>& Args)
	{
		if (Args.empty())
		{
			return Usage();
		}
		Mount(Args[0]);
		for (const Host::FAppInfo& Info : Host::Apps())
		{
			std::cout << Info.Name << " " << Info.Version;
			std::string Links;
			for (const std::string& Need : Info.Needs)
			{
				Links += (Links.empty() ? "needs " : ", needs ") + Need.substr(0, Need.find(" @")); // what it was built against is for `strata apps check`
			}
			for (const std::string& Other : Info.After)
			{
				Links += (Links.empty() ? "after " : ", after ") + Other;
			}
			if (!Links.empty())
			{
				std::cout << "  (" << Links << ")";
			}
			if (!Info.Summary.empty())
			{
				std::cout << "  - " << Info.Summary;
			}
			std::cout << "\n";
		}
		return 0;
	}

	int CmdDescribe(const std::vector<std::string>& Args)
	{
		if (Args.size() < 2)
		{
			return Usage();
		}
		Mount(Args[0]);
		std::string ErrorText;
		if (!Host::Install(std::vector<std::string>(Args.begin() + 1, Args.end()), ErrorText))
		{
			std::cerr << "install failed: " << ErrorText << "\n";
			return 1;
		}
		std::cout << Host::Describe();
		return 0;
	}

	// ---- strata gather: the texts of an app, for translators ----

	std::string ReadFile(const FileSystem::path& Path)
	{
		std::ifstream In(Path, std::ios::binary);
		std::ostringstream Text;
		Text << In.rdbuf();
		return Text.str();
	}

	// A text as a .po file writes it.
	std::string PoQuote(const std::string& Text)
	{
		std::string Out = "\"";
		for (char Character : Text)
		{
			if (Character == '"' || Character == '\\')
			{
				Out += '\\';
				Out += Character;
			}
			else if (Character == '\n')
			{
				Out += "\\n";
			}
			else
			{
				Out += Character;
			}
		}
		return Out + "\"";
	}

	// The other way: what a C++ or .po string literal stands for.
	std::string Unquote(const std::string& Text)
	{
		std::string Out;
		for (size_t At = 0; At < Text.size(); ++At)
		{
			if (Text[At] == '\\' && At + 1 < Text.size())
			{
				const char Next = Text[++At];
				Out += Next == 'n' ? '\n' : Next == 't' ? '\t'
				                                        : Next;
			}
			else
			{
				Out += Text[At];
			}
		}
		return Out;
	}

	struct FGathered
	{
		std::string Context, Source, Where;
	};

	int CmdGather(const std::vector<std::string>& Args)
	{
		if (Args.size() < 2) // without the built apps the translated labels would be dropped from the language files
		{
			return Usage();
		}
		const FileSystem::path FolderPath = Args[0];
		const std::string Manifest = ReadFile(FolderPath / "app.json");
		std::smatch Found;
		if (!std::regex_search(Manifest, Found, std::regex("\"name\"\\s*:\\s*\"([^\"]+)\"")))
		{
			std::cerr << FolderPath.string() << " has no app.json with a name\n";
			return 1;
		}
		const std::string App = Found[1];
		std::vector<FGathered> Texts;
		std::map<std::string, size_t> Seen;
		const auto Add = [&](const std::string& Namespace, const std::string& Key, const std::string& Source, const std::string& Where)
		{
			const std::string Context = Namespace + "," + Key;
			if (Seen.emplace(Context, Texts.size()).second)
			{
				Texts.push_back({Context, Source, Where});
			}
			else if (Texts[Seen[Context]].Source != Source)
			{
				std::cerr << "warning: " << Context << " has two different texts (" << Texts[Seen[Context]].Where << " and " << Where << "); the first is kept\n";
			}
		};
		static const std::string TextLiteral = "\"((?:[^\"\\\\]|\\\\.)*)\"";
		if (std::smatch Summary; std::regex_search(Manifest, Summary, std::regex("\"summary\"\\s*:\\s*" + TextLiteral)))
		{
			Add("app." + App, "summary", Unquote(Summary[1]), "app.json");
		}
		// What the source files give LOCTEXT and NSLOCTEXT.
		const std::regex Pattern("#\\s*define\\s+LOCTEXT_NAMESPACE\\s+" + TextLiteral + "|\\bNSLOCTEXT\\s*\\(\\s*" + TextLiteral + "\\s*,\\s*" + TextLiteral + "\\s*,\\s*" + TextLiteral + "\\s*\\)|\\bLOCTEXT\\s*\\(\\s*" + TextLiteral +
		                         "\\s*,\\s*" + TextLiteral + "\\s*\\)");
		std::vector<FileSystem::path> Sources;
		std::error_code FileError;
		for (const auto& Entry : FileSystem::directory_iterator(FolderPath, FileError))
		{
			const std::string Extension = Entry.path().extension().string();
			if (Extension == ".cpp" || Extension == ".h" || Extension == ".hpp")
			{
				Sources.push_back(Entry.path());
			}
		}
		std::sort(Sources.begin(), Sources.end());
		for (const FileSystem::path& Source : Sources)
		{
			const std::string Code = ReadFile(Source);
			std::string Namespace;
			for (std::sregex_iterator Match(Code.begin(), Code.end(), Pattern), End; Match != End; ++Match)
			{
				const std::smatch& Hit = *Match;
				if (Hit[1].matched)
				{
					Namespace = Unquote(Hit[1]);
				}
				else if (Hit[2].matched)
				{
					Add(Unquote(Hit[2]), Unquote(Hit[3]), Unquote(Hit[4]), Source.filename().string());
				}
				else if (Namespace.empty())
				{
					std::cerr << "warning: " << Source.filename().string() << " uses LOCTEXT before #define LOCTEXT_NAMESPACE\n";
				}
				else
				{
					Add(Namespace, Unquote(Hit[5]), Unquote(Hit[6]), Source.filename().string());
				}
			}
		}
		// What its models show: labels, help, choices. That needs the built app.
		Mount(Args[1]);
		std::string ErrorText;
		if (!Host::Install({App}, ErrorText))
		{
			std::cerr << "could not install '" << App << "' to read its models: " << ErrorText << "\n";
			return 1;
		}
		for (const Host::FTextInfo& Text : Host::ModelTexts(App))
		{
			Add(Text.Namespace, Text.Key, Text.Source, "model " + Text.Namespace);
		}
		FileSystem::create_directories(FolderPath / "i18n", FileError);
		const std::string Head = "msgid \"\"\nmsgstr \"\"\n\"Content-Type: text/plain; charset=UTF-8\\n\"\n";
		std::string Template = "# Texts of the app '" + App + "'. Written by `strata gather`.\n# Copy it to <language>.po (fr.po, pt_BR.po) and fill in each msgstr.\n" + Head;
		for (const FGathered& Text : Texts)
		{
			Template += "\n#: " + Text.Where + "\nmsgctxt " + PoQuote(Text.Context) + "\nmsgid " + PoQuote(Text.Source) + "\nmsgstr \"\"\n";
		}
		if (!WriteFile(FolderPath / "i18n" / (App + ".pot"), Template))
		{
			std::cerr << "could not write to " << (FolderPath / "i18n").string() << "\n";
			return 1;
		}
		std::cout << Texts.size() << " texts in " << (FolderPath / "i18n" / (App + ".pot")).string() << "\n";
		// Each language file is brought in line: what is translated stays, new texts
		// are added empty, and a text whose source changed is asked for again.
		static const std::regex Entry("msgctxt\\s+" + TextLiteral + "\\s*msgid\\s+" + TextLiteral + "\\s*msgstr\\s+" + TextLiteral);
		for (const auto& File : FileSystem::directory_iterator(FolderPath / "i18n", FileError))
		{
			if (File.path().extension() != ".po")
			{
				continue;
			}
			const std::string Had = ReadFile(File.path());
			std::map<std::string, std::pair<std::string, std::string>> Known;
			for (std::sregex_iterator Match(Had.begin(), Had.end(), Entry), End; Match != End; ++Match)
			{
				Known[Unquote((*Match)[1])] = {Unquote((*Match)[2]), Unquote((*Match)[3])};
			}
			std::string Out = "# Texts of the app '" + App + "' in '" + File.path().stem().string() + "'. Kept in line by `strata gather`.\n" + Head;
			size_t Missing = 0;
			for (const FGathered& Text : Texts)
			{
				const auto Old = Known.find(Text.Context);
				std::string Translation;
				Out += "\n#: " + Text.Where + "\n";
				if (Old != Known.end() && Old->second.first == Text.Source)
				{
					Translation = Old->second.second;
				}
				else if (Old != Known.end() && !Old->second.second.empty())
				{
					Out += "# the text changed; it was " + PoQuote(Old->second.first) + " = " + PoQuote(Old->second.second) + "\n";
				}
				Missing += Translation.empty();
				Out += "msgctxt " + PoQuote(Text.Context) + "\nmsgid " + PoQuote(Text.Source) + "\nmsgstr " + PoQuote(Translation) + "\n";
			}
			WriteFile(File.path(), Out);
			std::cout << "  " << File.path().filename().string() << ": " << Missing << " to translate\n";
		}
		return 0;
	}

	// ---- strata apps check: how the apps fit together, and the admin's choice per app ----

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

	// Errors and warnings about the apps, loud; notes, plain. True when there was no error.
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

	int CmdApps(const std::vector<std::string>& Args)
	{
		if (Args.size() < 2 || Args[0] != "check")
		{
			return Usage();
		}
		const std::string Folder = Args[1];
		std::string Storage = Core::EnvironmentValue("STRATA_DATABASE"), ErrorText;
		FileSystem::path BuildDir = FileSystem::path(Folder).parent_path();
		std::vector<std::string> Rebuilds;
		std::vector<std::pair<std::string, std::string>> Choices; // (app, choice), in the order given
		for (size_t Index = 2; Index + 1 < Args.size(); Index += 2)
		{
			const std::string& Flag = Args[Index];
			std::vector<std::string> Names;
			AddNames(Names, Args[Index + 1]);
			if (Flag == "--db")
			{
				Storage = Args[Index + 1];
			}
			else if (Flag == "--build-dir")
			{
				BuildDir = Args[Index + 1];
			}
			else if (Flag == "--rebuild")
			{
				Rebuilds.insert(Rebuilds.end(), Names.begin(), Names.end());
			}
			else if (Flag == "--run-anyway" || Flag == "--off" || Flag == "--on")
			{
				for (const std::string& Name : Names)
				{
					Choices.emplace_back(Name, Flag == "--run-anyway" ? "run anyway" : Flag.substr(2));
				}
			}
			else
			{
				return Usage();
			}
		}
		if (Args.size() % 2 != 0)
		{
			return Usage();
		}
		bool bOk = true;
		for (const std::string& App : Rebuilds) // before mounting: a mounted library cannot be written over
		{
			bOk = Rebuild(App, BuildDir) && bOk;
		}
		Mount(Folder);
		for (const auto& [App, Choice] : Choices)
		{
			std::vector<std::string> Changed;
			if (!Host::ChooseForApp(Storage, App, Choice, Changed, ErrorText))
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
		std::vector<Host::FAppProblem> Problems = Storage.empty() ? Host::CheckMountedApps() : std::vector<Host::FAppProblem>();
		if (!Storage.empty() && !Host::CheckApps(Storage, Problems, ErrorText))
		{
			std::cerr << "could not read the database: " << ErrorText << "\n"; // the storage text may hold a password: it is not repeated
			return 1;
		}
		std::cout << (Storage.empty() ? "every mounted app, as if all were installed:\n" : "the apps of the database:\n");
		bOk = SayProblems(Problems, Folder) && bOk;
		if (Problems.empty())
		{
			std::cout << "no problems\n";
		}
		// Where only names decide the order: shown for the mounted apps that are not broken, installed together.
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
		if (!Host::Open("memory", ErrorText) || !Host::Install(Together, ErrorText))
		{
			std::cout << "the order of the apps could not be looked at: " << ErrorText << "\n";
			return bOk ? 0 : 1;
		}
		const std::vector<std::string> ByName = Host::NameDecided();
		std::cout << "\nwhere only their names decide the order of the mounted apps (\"after\" in app.json decides it instead):\n";
		for (const std::string& Spot : ByName)
		{
			std::cout << "  " << Spot << "\n";
		}
		std::cout << (ByName.empty() ? "  nowhere\n" : "");
		return bOk ? 0 : 1;
	}

	Server::FServer* GServer = nullptr;
	void OnStopSignal(int) noexcept
	{
		if (GServer)
		{
			GServer->RequestStop();
		}
	}

	// strata passwd: a new password for a user, set from the console by whoever runs the server.
	// A line typed at the console, which does not show it. From a file or another program it is read as it comes.
	std::string ReadHidden()
	{
#ifdef _WIN32
		const HANDLE Console = GetStdHandle(STD_INPUT_HANDLE);
		DWORD Mode = 0;
		const bool bConsole = GetConsoleMode(Console, &Mode) && SetConsoleMode(Console, Mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
#else
		termios Mode{};
		const bool bConsole = tcgetattr(STDIN_FILENO, &Mode) == 0;
		termios Hidden = Mode;
		Hidden.c_lflag &= ~static_cast<tcflag_t>(ECHO);
		tcsetattr(STDIN_FILENO, TCSANOW, &Hidden);
#endif
		std::string Line;
		std::getline(std::cin, Line);
		if (bConsole)
		{
#ifdef _WIN32
			SetConsoleMode(Console, Mode);
#else
			tcsetattr(STDIN_FILENO, TCSANOW, &Mode);
#endif
		}
		if (!Line.empty() && Line.back() == '\r')
		{
			Line.pop_back();
		}
		return Line;
	}

	int CmdPasswd(const std::vector<std::string>& Args)
	{
		if (Args.size() < 2)
		{
			return Usage();
		}
		std::string Storage = Core::EnvironmentValue("STRATA_DATABASE"), ErrorText;
		bool bTwoFactorOff = false;
		for (size_t Index = 2; Index < Args.size(); ++Index)
		{
			if (Args[Index] == "--db" && Index + 1 < Args.size())
			{
				Storage = Args[++Index];
			}
			else if (Args[Index] == "--two-factor-off")
			{
				bTwoFactorOff = true;
			}
			else
			{
				return Usage();
			}
		}
		if (Storage.empty())
		{
			std::cerr << "say which database: --db <storage>, or set STRATA_DATABASE\n";
			return 2;
		}
		Mount(Args[0]);
		if (!Host::Open(Storage, ErrorText))
		{
			std::cerr << "could not open the database: " << ErrorText << "\n";
			return 1;
		}
		std::cout << "new password for " << Args[1] << " (it does not show as you type): " << std::flush;
		const std::string New = ReadHidden();
		std::cout << "\n";
		if (!Core::Auth::SetPassword(Args[1], New, ErrorText))
		{
			std::cerr << "not changed: " << ErrorText << "\n";
			return 1;
		}
		std::cout << "the password of " << Args[1] << " is changed, and their open sessions are ended\n";
		if (bTwoFactorOff)
		{
			std::cout << (Core::Auth::TwoFactor::TurnOffAtConsole(Args[1]) ? "two-factor login is switched off for them\n" : "two-factor login was not on for them\n");
		}
		return Host::Close(ErrorText) ? 0 : 1;
	}

	// What `serve` was asked for.
	struct FServeOptions
	{
		std::string Apps, Storage, Client;
		std::string Address = "127.0.0.1", Certificate, Key; // the last two: files, or empty for Strata's own
		std::string ShownName = "localhost";                 // what to call this computer to whoever wants to connect
		std::vector<std::string> InstallList, Upgrade, Names;
		int Port = 8700;
		bool bEncrypt = false;

		// Whether only this computer can connect.
		bool IsLocal() const
		{
			return Address == "127.0.0.1" || Address == "localhost" || Address == "::1";
		}
		// Every option that takes a text as it is.
		std::string* TextOf(const std::string& Option)
		{
			return Option == "--db" ? &Storage : Option == "--client"    ? &Client
			                                 : Option == "--address"     ? &Address
			                                 : Option == "--certificate" ? &Certificate
			                                 : Option == "--key"         ? &Key
			                                                             : nullptr;
		}
		// Every option that takes names with commas between them.
		std::vector<std::string>* ListOf(const std::string& Option)
		{
			return Option == "--install" ? &InstallList : Option == "--upgrade" ? &Upgrade
			                                          : Option == "--name"      ? &Names
			                                                                    : nullptr;
		}
	};

	// Reads the words after `serve`; gives 0, or what the command ends with when they are wrong.
	int ReadServeOptions(const std::vector<std::string>& Args, FServeOptions& Options)
	{
		if (Args.empty())
		{
			return Usage();
		}
		Options.Apps = Args[0];
		Options.Storage = Core::EnvironmentValue("STRATA_DATABASE");
		for (size_t Index = 1; Index < Args.size(); ++Index)
		{
			const bool bMore = Index + 1 < Args.size();
			if (Args[Index] == "--port" && bMore)
			{
				Options.Port = static_cast<int>(Core::WholeNumber(Args[++Index]).value_or(0));
				if (Options.Port < 1 || Options.Port > 65535)
				{
					std::cerr << "--port takes a number from 1 to 65535\n";
					return 2;
				}
			}
			else if (Args[Index] == "--https")
			{
				Options.bEncrypt = true;
			}
			else if (std::string* const Text = bMore ? Options.TextOf(Args[Index]) : nullptr)
			{
				*Text = Args[++Index];
			}
			else if (std::vector<std::string>* const List = bMore ? Options.ListOf(Args[Index]) : nullptr)
			{
				AddNames(*List, Args[++Index]);
			}
			else
			{
				return Usage();
			}
		}
		if (Options.Certificate.empty() != Options.Key.empty())
		{
			std::cerr << "--certificate and --key go together: the certificate, and the key it was made for\n";
			return 2;
		}
		if (!Options.Certificate.empty() && !Options.Names.empty())
		{
			std::cerr << "--name is for Strata's own certificate; the one given with --certificate says itself what it is for\n";
			return 2;
		}
		Options.bEncrypt = Options.bEncrypt || !Options.Certificate.empty() || !Options.IsLocal();
		return 0;
	}

	// Opens the database, and installs and upgrades what was asked for. Gives 0, or what the command ends with.
	int OpenToServe(const FServeOptions& Options)
	{
		std::string ErrorText;
		// The storage settings may hold a password: they are never printed.
		if (!Options.Storage.empty() && !Host::Open(Options.Storage, ErrorText))
		{
			std::vector<Host::FAppProblem> Problems;
			std::string Why;
			if (Host::CheckApps(Options.Storage, Problems, Why) && !SayProblems(Problems, Options.Apps))
			{
				std::cerr << "THE SERVER DOES NOT START.\n";
				return 1;
			}
			std::cerr << "could not open the database: " << ErrorText << "\n";
			return 1;
		}
		if (!Options.InstallList.empty() && !Host::Install(Options.InstallList, ErrorText))
		{
			std::cerr << "install failed: " << ErrorText << "\n";
			return 1;
		}
		if (!Options.Upgrade.empty() && !Host::Upgrade(Options.Upgrade, ErrorText))
		{
			std::cerr << "upgrade failed: " << ErrorText << "\n";
			return 1;
		}
		std::vector<Host::FAppProblem> Problems;
		if (Host::CheckApps("", Problems, ErrorText)) // the database in use: without --db, an empty one in memory
		{
			SayProblems(Problems, Options.Apps); // it is open, so what is left are warnings and notes
		}
		return 0;
	}

	// Gives the server the certificate its connections are encrypted with: the one named, or Strata's own.
	bool EncryptServer(Server::FServer& Server, FServeOptions& Options, std::string& ErrorText)
	{
		const bool bOwn = Options.Certificate.empty();
		const auto Look = [bOwn, Extra = Options.Names, Certificate = Options.Certificate, Key = Options.Key]
		{
			std::vector<std::string> Names = Core::NamesOfThisComputer();
			Names.insert(Names.end(), Extra.begin(), Extra.end());
			return bOwn ? Core::OwnCertificate(Core::OwnCertificateFolder(), Names) : Core::ReadCertificate(Certificate, Key);
		};
		const Core::FCertificate Pair = Look();
		if (!Server.Encrypt(Pair.Certificate, Pair.Key, ErrorText))
		{
			return false;
		}
		if (bOwn)
		{
			std::cout << "Connections are encrypted with Strata's own certificate. A browser asks once whether to trust it;\n"
						 "compare what it shows with this fingerprint (SHA-256) first:\n  "
					  << Core::CertificateFingerprint(Pair.Certificate) << "\n";
		}
		else
		{
			const std::vector<std::string> Names = Core::NamesOfCertificate(Pair.Certificate);
			Options.ShownName = Names.empty() ? Options.ShownName : Names.front();
			if (const int Days = Core::CertificateDaysLeft(Pair.Certificate); Days < Core::RenewDays)
			{
				std::cerr << "warning: the certificate in " << Options.Certificate << (Days < 0 ? " has ended: browsers refuse it" : " ends in " + std::to_string(Days) + " days") << "\n";
			}
		}
		Server.RenewCertificateFrom([Look]
		{
			const Core::FCertificate Found = Look();
			return std::pair(Found.Certificate, Found.Key);
		});
		return true;
	}

	// What a person has to know of a server that has just started.
	void SayWhatIsServed(const FServeOptions& Options, int Port)
	{
		const std::string Place = Options.Address == "0.0.0.0" || Options.Address == "::" || !Options.Certificate.empty() ? Options.ShownName : Options.Address;
		const std::string Where = (Options.bEncrypt ? "https://" : "http://") + Place + ":" + std::to_string(Port);
		std::cout << "Strata is serving";
		for (const std::string& App : Host::Installed())
		{
			std::cout << " " << App;
		}
		std::cout << "\n  " << Where << "/api\n";
		if (!Options.Client.empty())
		{
			std::cout << "  " << Where << "/      the web client\n";
		}
		std::cout << "  passwords and tokens: " << Core::Crypto::LibraryVersion() << "\n";
		if (const std::string Old = Core::Crypto::OldLibraryWarning(Core::Crypto::LibraryVersion(), FDateValue::Today()); !Old.empty())
		{
			std::cerr << "warning: " << Old << "\n";
		}
		std::cout << (Options.IsLocal() ? "  only this computer can connect (--address 0.0.0.0 lets others in, encrypted)\n" : "  other computers can connect: under this computer's name or address, and those given with --name\n");
		{
			const Host::FEnvPtr Handle = Host::NewEnv();
			const Strata::FEnv Env(Handle.get());
			if (Env.Ref("base.user_admin").Get("must_change_password").AsBool())
			{
				std::cout << "  the first login is admin with the password admin" << (Options.IsLocal() ? "" : ", on this computer only") << "; a new password is asked for at once\n";
			}
		}
		if (Options.Storage.empty())
		{
			std::cout << "  records are kept in memory and are gone when the server stops (use --db or STRATA_DATABASE to keep them)\n";
		}
		std::cout << "  press Ctrl+C to stop" << std::endl;
	}

	int CmdServe(const std::vector<std::string>& Args)
	{
		FServeOptions Options;
		if (const int Wrong = ReadServeOptions(Args, Options))
		{
			return Wrong;
		}
		Mount(Options.Apps);
		if (const int Wrong = OpenToServe(Options))
		{
			return Wrong;
		}
		std::string ErrorText;
		Server::FServer Server;
		if (!Options.Client.empty() && !Server.ServeClient(Options.Client, ErrorText))
		{
			std::cerr << ErrorText << "\n";
			return 1;
		}
		if ((Options.bEncrypt && !EncryptServer(Server, Options, ErrorText)) || !Server.Start(Options.Address, Options.Port, ErrorText))
		{
			std::cerr << ErrorText << "\n";
			return 1;
		}
		Server.StartJobs(); // scheduled jobs (ir.cron), every minute
		GServer = &Server;
		std::signal(SIGINT, OnStopSignal);
		std::signal(SIGTERM, OnStopSignal);
		SayWhatIsServed(Options, Server.Port());
		Server.Wait();
		GServer = nullptr;
		std::cout << "stopped\n";
		return 0;
	}

} // namespace

int main(int argc, char** argv)
{
	std::vector<std::string> Args(argv + (argc > 1 ? 2 : 1), argv + argc);
	std::string CommandName = argc > 1 ? argv[1] : "";
	try
	{
		if (CommandName == "new")
		{
			return CmdNew(Args);
		}
		if (CommandName == "list")
		{
			return CmdList(Args);
		}
		if (CommandName == "apps")
		{
			return CmdApps(Args);
		}
		if (CommandName == "describe")
		{
			return CmdDescribe(Args);
		}
		if (CommandName == "serve")
		{
			return CmdServe(Args);
		}
		if (CommandName == "gather")
		{
			return CmdGather(Args);
		}
		if (CommandName == "passwd")
		{
			return CmdPasswd(Args);
		}
	}
	catch (const std::exception& Exception)
	{
		std::cerr << "error: " << Exception.what() << "\n";
		return 1;
	}
	return Usage();
}
