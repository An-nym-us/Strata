// The `strata` command: scaffold an app, list mounted apps, check how they fit together, describe the models, serve them.
#include "commands/Commands.h"

#include "basics/ChildProcess.h"
#include "basics/Secrets.h"
#include "basics/Text.h"

#include <algorithm>
#include <exception>
#include <iostream>

using namespace Strata;
using namespace Strata::Commands;

namespace
{

	int ListApps(const FArguments& Args)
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

	int DescribeModels(const FArguments& Args)
	{
		if (Args.size() < 2)
		{
			return Usage();
		}
		Mount(Args[0]);
		std::string ErrorText;
		if (!Host::Open("memory", ErrorText) || !Host::Install(std::vector<std::string>(Args.begin() + 1, Args.end()), ErrorText))
		{
			std::cerr << "install failed: " << ErrorText << "\n";
			return 1;
		}
		std::cout << Host::Describe();
		return 0;
	}

	// strata config: a settings file to begin with. One that is there is never written over.
	int WriteSettingsFile(const FArguments& Args)
	{
		const std::string File = Args.empty() ? "strata.conf" : Args[0];
		if (Args.size() > 1)
		{
			return Usage();
		}
		if (FileSystem::exists(Core::PathFrom(File)))
		{
			std::cerr << File << " is there already, and left as it is\n";
			return 1;
		}
		if (!WriteFile(Core::PathFrom(File), Server::NewSettingsFile()))
		{
			std::cerr << File << " could not be written\n";
			return 1;
		}
		std::cout << File << " is written. Fill in the database, then: strata serve -c " << File << "\n";
		return 0;
	}

} // namespace

int main(int argc, char** argv)
{
	Core::KeepRunningWhenReadersLeave();
	Core::KeepNewFilesPrivate();
	const std::vector<std::string> Words = Core::WordsOfThisProgram(argc, argv);
	const std::string CommandName = Words.size() > 1 ? Words[1] : "";
	const std::vector<std::string> Args(Words.begin() + static_cast<ptrdiff_t>(std::min<size_t>(Words.size(), 2)), Words.end());
	try
	{
		if (CommandName == "new")
		{
			return NewApp(Args);
		}
		if (CommandName == "list")
		{
			return ListApps(Args);
		}
		if (CommandName == "apps")
		{
			return CheckApps(Args);
		}
		if (CommandName == "describe")
		{
			return DescribeModels(Args);
		}
		if (CommandName == "master-password")
		{
			return SetMasterPassword(Args);
		}
		if (CommandName == "prepare-database")
		{
			return PrepareDatabase(Args);
		}
		if (CommandName == "config")
		{
			return WriteSettingsFile(Args);
		}
		if (CommandName == "serve")
		{
			return Serve(Args);
		}
		if (CommandName == "gather")
		{
			return GatherTexts(Args);
		}
		if (CommandName == "passwd")
		{
			return ChangePassword(Args);
		}
	}
	catch (const std::exception& Exception)
	{
		std::cerr << "error: " << Exception.what() << "\n";
		return 1;
	}
	return Usage();
}
