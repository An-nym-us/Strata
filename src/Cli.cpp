// The `strata` command: scaffold an app, list mounted apps, describe the models, serve them.
#include "Strata/Host.h"
#include "Strata/Server.h"

#include <cctype>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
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
					 "  strata describe <apps-folder> <app>... install apps on a scratch database and show the result\n"
					 "  strata gather <app-source-folder> [apps-folder]\n"
					 "                                         collect the texts to translate into i18n/<app>.pot, and bring\n"
					 "                                         every i18n/<language>.po in line with it\n"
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
			if (!Info.Depends.empty())
			{
				std::cout << "  (needs";
				for (const auto& Dependency : Info.Depends)
				{
					std::cout << " " << Dependency;
				}
				std::cout << ")";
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

	Server::FServer* GServer = nullptr;
	void OnStopSignal(int)
	{
		if (GServer)
		{
			GServer->RequestStop();
		}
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
		if (const char* FromEnv = std::getenv("STRATA_DATABASE"))
		{
			Storage = FromEnv;
		}
		for (size_t Index = 1; Index < Args.size(); ++Index)
		{
			const bool bMore = Index + 1 < Args.size();
			if (Args[Index] == "--port" && bMore)
			{
				Port = std::atoi(Args[++Index].c_str());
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
				std::vector<std::string>& Install = Args[Index] == "--install" ? InstallList : Upgrade;
				std::string Names = Args[++Index];
				for (size_t At = 0; At <= Names.size();)
				{
					size_t End = Names.find(',', At);
					if (End == std::string::npos)
					{
						End = Names.size();
					}
					if (End > At)
					{
						Install.push_back(Names.substr(At, End - At));
					}
					At = End + 1;
				}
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
		std::cout
			<< "  only this computer can connect: there are no logins yet\n";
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
	}
	catch (const std::exception& Exception)
	{
		std::cerr << "error: " << Exception.what() << "\n";
		return 1;
	}
	return Usage();
}
