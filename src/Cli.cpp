// The `strata` command: scaffold an app, list mounted apps, describe the models, serve them.
#include "Strata/Host.h"
#include "Strata/Server.h"

#include <cctype>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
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
					 "  strata serve <apps-folder> [options]   answer JSON requests from this computer (http://127.0.0.1:8700/api)\n"
					 "      --install <app>[,<app>...]         install these apps first\n"
					 "      --port <number>                    listen on another port\n"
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
  "depends": []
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
				  << "  app.json        name, version and the apps it depends on\n"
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
		std::string Storage, Err;
		std::vector<std::string> Install;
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
			else if (Args[Index] == "--install" && bMore)
			{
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
		if (!Install.empty() && !Host::Install(Install, Err))
		{
			std::cerr << "install failed: " << Err << "\n";
			return 1;
		}
		Server::FServer Server;
		if (!Server.Start("127.0.0.1", Port, Err))
		{
			std::cerr << Err << "\n";
			return 1;
		}
		GServer = &Server;
		std::signal(SIGINT, OnStopSignal);
		std::signal(SIGTERM, OnStopSignal);
		std::cout << "Strata is serving";
		for (const std::string& App : Host::Installed())
		{
			std::cout << " " << App;
		}
		std::cout << "\n  http://127.0.0.1:" << Server.Port() << "/api\n"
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
	}
	catch (const std::exception& Exception)
	{
		std::cerr << "error: " << Exception.what() << "\n";
		return 1;
	}
	return Usage();
}
