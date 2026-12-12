// The `strata` command: scaffold an app, list mounted apps, check how they fit together, describe the models, serve them.
#include "Auth.h"
#include "Core.h"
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

namespace Fs = std::filesystem;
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
					 "  strata gather <app-source-folder> [apps-folder]\n"
					 "                                         collect the texts to translate into i18n/<app>.pot, and bring\n"
					 "                                         every i18n/<language>.po in line with it\n"
					 "  strata passwd <apps-folder> <login> [--db <storage>]\n"
					 "                                         give a user a new password, read from the next line typed:\n"
					 "                                         for an administrator who forgot theirs\n"
					 "  strata serve <apps-folder> [options]   answer JSON requests from this computer (http://127.0.0.1:8700/api)\n"
					 "      --install <app>[,<app>...]         install these apps first\n"
					 "      --upgrade <app>[,<app>...]         load these apps' data files again\n"
					 "      --port <number>                    listen on another port\n"
					 "      --client <folder>                  also serve the web client built in that folder (client/dist)\n"
					 "      --db <storage>                     where records are kept, for example postgres:dbname=mydb\n"
					 "                                         (or set STRATA_DATABASE, which keeps it off the command line)\n";
		return 2;
	}

	std::string ReplaceAll(std::string Text, const std::string& From, const std::string& To)
	{
		for (size_t Pos = 0; (Pos = Text.find(From, Pos)) != std::string::npos; Pos += To.size())
		{
			Text.replace(Pos, From.size(), To);
		}
		return Text;
	}

	bool WriteFile(const Fs::path& Path, const std::string& Text)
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
		for (char Ch : Name)
		{
			bOk = bOk && (std::islower(static_cast<unsigned char>(Ch)) || std::isdigit(static_cast<unsigned char>(Ch)) || Ch == '_');
		}
		if (!bOk)
		{
			std::cerr << "app names use lowercase letters, digits and '_', and start with a letter\n";
			return 1;
		}
		Fs::path Dir = Args.size() > 1 ? Fs::path(Args[1]) : Fs::path("apps") / Name;
		std::error_code Ec;
		if (Fs::exists(Dir, Ec) && !Fs::is_empty(Dir, Ec))
		{
			std::cerr << Dir.string() << " already exists and is not empty\n";
			return 1;
		}
		// The app is "stock_levels"; its namespace and source file are "StockLevels".
		std::string Pascal;
		bool bStartOfWord = true;
		for (char Ch : Name)
		{
			if (Ch == '_')
			{
				bStartOfWord = true;
				continue;
			}
			Pascal += bStartOfWord ? static_cast<char>(std::toupper(static_cast<unsigned char>(Ch))) : Ch;
			bStartOfWord = false;
		}
		Fs::create_directories(Dir, Ec);
		const std::string Source = ReplaceAll(ReplaceAll(SourceTemplate, "@NAME@", Name), "@PASCAL@", Pascal);
		if (Ec || !WriteFile(Dir / "app.json", ReplaceAll(AppJsonTemplate, "@NAME@", Name)) || !WriteFile(Dir / "CMakeLists.txt", CMakeTemplate) ||
		    !WriteFile(Dir / (Pascal + ".cpp"), Source))
		{
			std::cerr << "could not write to " << Dir.string() << "\n";
			return 1;
		}
		std::cout << "created app '" << Name << "' in " << Dir.string() << "\n"
				  << "  app.json        name, version, the apps it depends on, and its data files\n"
				  << "  " << Pascal << ".cpp   models, fields and methods\n"
				  << "Inside the Strata tree it is built with everything else. To build it on its own, with any compiler:\n"
				  << "  cmake -S " << Dir.string() << " -B <build folder> -DSTRATA_ROOT=<strata folder>\n";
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

	bool Mount(const std::string& Dir)
	{
		std::vector<std::string> Errors;
		Host::MountDir(Dir, Errors);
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
		std::string Err;
		if (!Host::Install(std::vector<std::string>(Args.begin() + 1, Args.end()), Err))
		{
			std::cerr << "install failed: " << Err << "\n";
			return 1;
		}
		std::cout << Host::Describe();
		return 0;
	}

	// ---- strata gather: the texts of an app, for translators ----

	std::string ReadFile(const Fs::path& Path)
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
		for (char Ch : Text)
		{
			if (Ch == '"' || Ch == '\\')
			{
				Out += '\\';
				Out += Ch;
			}
			else if (Ch == '\n')
			{
				Out += "\\n";
			}
			else
			{
				Out += Ch;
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
		if (Args.empty())
		{
			return Usage();
		}
		const Fs::path Dir = Args[0];
		const std::string Manifest = ReadFile(Dir / "app.json");
		std::smatch Found;
		if (!std::regex_search(Manifest, Found, std::regex("\"name\"\\s*:\\s*\"([^\"]+)\"")))
		{
			std::cerr << Dir.string() << " has no app.json with a name\n";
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
		// LOCTEXT("Key", "Text") and NSLOCTEXT("Namespace", "Key", "Text") in the source files.
		static const std::string Lit = "\"((?:[^\"\\\\]|\\\\.)*)\"";
		const std::regex Pattern("#\\s*define\\s+LOCTEXT_NAMESPACE\\s+" + Lit + "|\\bNSLOCTEXT\\s*\\(\\s*" + Lit + "\\s*,\\s*" + Lit + "\\s*,\\s*" + Lit + "\\s*\\)|\\bLOCTEXT\\s*\\(\\s*" + Lit +
		                         "\\s*,\\s*" + Lit + "\\s*\\)");
		std::vector<Fs::path> Sources;
		std::error_code Ec;
		for (const auto& Entry : Fs::directory_iterator(Dir, Ec))
		{
			const std::string Ext = Entry.path().extension().string();
			if (Ext == ".cpp" || Ext == ".h" || Ext == ".hpp")
			{
				Sources.push_back(Entry.path());
			}
		}
		std::sort(Sources.begin(), Sources.end());
		for (const Fs::path& Source : Sources)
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
		if (Args.size() > 1)
		{
			Mount(Args[1]);
			std::string Err;
			if (!Host::Install({App}, Err))
			{
				std::cerr << "could not install '" << App << "' to read its models: " << Err << "\n";
				return 1;
			}
			for (const Host::FTextInfo& Text : Host::ModelTexts(App))
			{
				Add(Text.Namespace, Text.Key, Text.Source, "model " + Text.Namespace);
			}
		}
		else
		{
			std::cout << "only the texts in the source were collected; add the folder of built apps to include field labels\n";
		}
		Fs::create_directories(Dir / "i18n", Ec);
		const std::string Head = "msgid \"\"\nmsgstr \"\"\n\"Content-Type: text/plain; charset=UTF-8\\n\"\n";
		std::string Template = "# Texts of the app '" + App + "'. Written by `strata gather`.\n# Copy it to <language>.po (fr.po, pt_BR.po) and fill in each msgstr.\n" + Head;
		for (const FGathered& Text : Texts)
		{
			Template += "\n#: " + Text.Where + "\nmsgctxt " + PoQuote(Text.Context) + "\nmsgid " + PoQuote(Text.Source) + "\nmsgstr \"\"\n";
		}
		if (!WriteFile(Dir / "i18n" / (App + ".pot"), Template))
		{
			std::cerr << "could not write to " << (Dir / "i18n").string() << "\n";
			return 1;
		}
		std::cout << Texts.size() << " texts in " << (Dir / "i18n" / (App + ".pot")).string() << "\n";
		// Each language file is brought in line: what is translated stays, new texts
		// are added empty, and a text whose source changed is asked for again.
		static const std::regex Entry("msgctxt\\s+" + Lit + "\\s*msgid\\s+" + Lit + "\\s*msgstr\\s+" + Lit);
		for (const auto& File : Fs::directory_iterator(Dir / "i18n", Ec))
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
	void Shout(const std::string& Title, const std::vector<std::string>& Lines)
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
			Shout("ERROR: " + std::to_string(Errors.size()) + " problem(s) with the apps: a database that has them installed is not opened", Errors);
		}
		if (!Warnings.empty())
		{
			Shout("WARNING: " + std::to_string(Warnings.size()) + " problem(s) with the apps: they run, but may misbehave", Warnings);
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
	bool Rebuild(const std::string& App, const Fs::path& BuildDir)
	{
		const bool bName = !App.empty() && std::all_of(App.begin(), App.end(), [](char Ch)
		{ return (Ch >= 'a' && Ch <= 'z') || (Ch >= '0' && Ch <= '9') || Ch == '_'; });
		const std::string Dir = BuildDir.string();
		std::error_code Ec;
		if (!bName || !Fs::exists(BuildDir / "CMakeCache.txt", Ec) || Dir.find_first_of("\"%!^&|<>$`\r\n") != std::string::npos)
		{
			std::cerr << "cannot rebuild '" << App << "': " << (bName ? Dir + " is not a CMake build folder (give --build-dir)" : "that is not an app name") << "\n";
			return false;
		}
		const std::string Command = "cmake --build \"" + Dir + "\" --target app_" + App;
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
		std::string Storage = Core::EnvironmentValue("STRATA_DATABASE"), Err;
		Fs::path BuildDir = Fs::path(Folder).parent_path();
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
			if (!Host::ChooseForApp(Storage, App, Choice, Changed, Err))
			{
				std::cerr << "'" << Choice << "' for " << App << ": " << Err << "\n";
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
		if (!Storage.empty() && !Host::CheckApps(Storage, Problems, Err))
		{
			std::cerr << "could not read the database: " << Err << "\n"; // the storage text may hold a password: it is not repeated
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
		if (!Host::Open("memory", Err) || !Host::Install(Together, Err))
		{
			std::cout << "the order of the apps could not be looked at: " << Err << "\n";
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
	int CmdPasswd(const std::vector<std::string>& Args)
	{
		if (Args.size() < 2)
		{
			return Usage();
		}
		std::string Storage = Core::EnvironmentValue("STRATA_DATABASE"), Err;
		for (size_t Index = 2; Index < Args.size(); ++Index)
		{
			if (Args[Index] == "--db" && Index + 1 < Args.size())
			{
				Storage = Args[++Index];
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
		if (!Host::Open(Storage, Err))
		{
			std::cerr << "could not open the database: " << Err << "\n";
			return 1;
		}
		std::cout << "new password for " << Args[1] << " (it shows as you type): " << std::flush;
		std::string New;
		std::getline(std::cin, New);
		if (!New.empty() && New.back() == '\r')
		{
			New.pop_back();
		}
		if (!Core::Auth::SetPassword(Args[1], New, Err))
		{
			std::cerr << "not changed: " << Err << "\n";
			return 1;
		}
		std::cout << "the password of " << Args[1] << " is changed, and their open sessions are ended\n";
		return Host::Close(Err) ? 0 : 1;
	}

	int CmdServe(const std::vector<std::string>& Args)
	{
		if (Args.empty())
		{
			return Usage();
		}
		std::string Storage, Err, Client;
		std::vector<std::string> InstallList, Upgrade;
		int Port = 8700;
		Storage = Core::EnvironmentValue("STRATA_DATABASE");
		for (size_t Index = 1; Index < Args.size(); ++Index)
		{
			const bool bMore = Index + 1 < Args.size();
			if (Args[Index] == "--port" && bMore)
			{
				Port = static_cast<int>(Core::WholeNumber(Args[++Index]).value_or(0));
				if (Port < 1 || Port > 65535)
				{
					std::cerr << "--port takes a number from 1 to 65535\n";
					return 2;
				}
			}
			else if (Args[Index] == "--db" && bMore)
			{
				Storage = Args[++Index];
			}
			else if (Args[Index] == "--client" && bMore)
			{
				Client = Args[++Index];
			}
			else if ((Args[Index] == "--install" || Args[Index] == "--upgrade") && bMore)
			{
				AddNames(Args[Index] == "--install" ? InstallList : Upgrade, Args[Index + 1]);
				++Index;
			}
			else
			{
				return Usage();
			}
		}
		Mount(Args[0]);
		// The storage settings may hold a password: they are never printed.
		if (!Storage.empty() && !Host::Open(Storage, Err))
		{
			std::vector<Host::FAppProblem> Problems;
			std::string Why;
			if (Host::CheckApps(Storage, Problems, Why) && !SayProblems(Problems, Args[0]))
			{
				std::cerr << "THE SERVER DOES NOT START.\n";
				return 1;
			}
			std::cerr << "could not open the database: " << Err << "\n";
			return 1;
		}
		if (!InstallList.empty() && !Host::Install(InstallList, Err))
		{
			std::cerr << "install failed: " << Err << "\n";
			return 1;
		}
		if (!Upgrade.empty() && !Host::Upgrade(Upgrade, Err))
		{
			std::cerr << "upgrade failed: " << Err << "\n";
			return 1;
		}
		std::vector<Host::FAppProblem> Problems;
		if (Host::CheckApps("", Problems, Err)) // the database in use: without --db, an empty one in memory
		{
			SayProblems(Problems, Args[0]); // it is open, so what is left are warnings and notes
		}
		Server::FServer Server;
		if (!Client.empty() && !Server.ServeClient(Client, Err))
		{
			std::cerr << Err << "\n";
			return 1;
		}
		if (!Server.Start("127.0.0.1", Port, Err))
		{
			std::cerr << Err << "\n";
			return 1;
		}
		Server.StartJobs(); // scheduled jobs (ir.cron), every minute
		GServer = &Server;
		std::signal(SIGINT, OnStopSignal);
		std::signal(SIGTERM, OnStopSignal);
		std::cout << "Strata is serving";
		for (const std::string& App : Host::Installed())
		{
			std::cout << " " << App;
		}
		std::cout << "\n  http://127.0.0.1:" << Server.Port() << "/api\n";
		if (!Client.empty())
		{
			std::cout << "  http://127.0.0.1:" << Server.Port() << "/      the web client\n";
		}
		std::cout << "  only this computer can connect: connections are not encrypted yet\n";
		{
			const Host::FEnvPtr Handle = Host::NewEnv();
			const Strata::FEnv Env(Handle.get());
			if (Env.Ref("base.user_admin").Get("must_change_password").AsBool())
			{
				std::cout << "  the first login is admin with the password admin; a new password is asked for at once\n";
			}
		}
		if (Storage.empty())
		{
			std::cout << "  records are kept in memory and are gone when the server stops (use --db or STRATA_DATABASE to keep them)\n";
		}
		std::cout << "  press Ctrl+C to stop" << std::endl;
		Server.Wait();
		GServer = nullptr;
		std::cout << "stopped\n";
		return 0;
	}

} // namespace

int main(int argc, char** argv)
{
	std::vector<std::string> Args(argv + (argc > 1 ? 2 : 1), argv + argc);
	std::string Cmd = argc > 1 ? argv[1] : "";
	try
	{
		if (Cmd == "new")
		{
			return CmdNew(Args);
		}
		if (Cmd == "list")
		{
			return CmdList(Args);
		}
		if (Cmd == "apps")
		{
			return CmdApps(Args);
		}
		if (Cmd == "describe")
		{
			return CmdDescribe(Args);
		}
		if (Cmd == "serve")
		{
			return CmdServe(Args);
		}
		if (Cmd == "gather")
		{
			return CmdGather(Args);
		}
		if (Cmd == "passwd")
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
