// The commands of the `strata` program, a file for each, and what they share. Each takes the words after its name and gives what
// the program ends with.
#pragma once

#include "Strata/Host.h"
#include "Strata/Server.h"
#include "server/ServerSettings.h"

#include <filesystem>
#include <string>
#include <vector>

namespace Strata::Commands
{

	namespace FileSystem = std::filesystem;
	using FArguments = std::vector<std::string>;

	// strata new: the files of a new app.
	int NewApp(const FArguments& Args);
	// strata gather: the texts of an app, for translators.
	int GatherTexts(const FArguments& Args);
	// strata apps check: how the apps fit together, and the admin's choice per app.
	int CheckApps(const FArguments& Args);
	// strata passwd: a new password for a user, set from the console by whoever runs the server.
	int ChangePassword(const FArguments& Args);
	// strata master-password: the password of the database manager, written into the settings file.
	int SetMasterPassword(const FArguments& Args);
	int Serve(const FArguments& Args);
	// What the database manager starts for a new database before anybody can reach it: opens it once, and writes into it what a line
	// of JSON on its input says (a first administrator, or that it is a silent copy). Ends with 0 when it is ready.
	int PrepareDatabase(const FArguments& Args);
	// The same for many databases (dbfilter): a front door, and behind it a server for each.
	int ServeMany(const FArguments& Args, Server::FServerSettings& Options);

	// ---- what they share ----

	// Says what the program can do; gives what it ends with when a command is written wrong.
	int Usage();
	// "a,b,,c" as a, b, c.
	void AddNames(std::vector<std::string>& Out, const std::string& Names);
	// Mounts every app library in a folder, and says which could not be. True when all were.
	bool Mount(const std::string& FolderPath);
	// Mounts the app libraries of every apps folder the settings name.
	void MountAll(const Server::FServerSettings& Settings);
	// The settings of a command that works on a database: from its words, the environment and the settings file. `Left` keeps
	// the words that are no setting.
	Server::FServerSettings ReadSettings(const FArguments& Args, std::vector<std::string>& Left);
	// The apps folder typed before anything else counts before the one in the settings.
	void TakeAppsFolder(std::vector<std::string>& Left, Server::FServerSettings& Settings);
	// Gives the server the certificate its connections are encrypted with: the one given on the Settings screen (of the one
	// database served), the one named when it started, or Strata's own.
	bool EncryptServer(Server::FServer& Server, Server::FServerSettings& Options, std::string& ErrorText);
	// Answers until it is stopped: by Ctrl+C, or by whoever started it.
	void WaitForStop(Server::FServer& Server);
	// Errors and warnings about the apps, loud; notes, plain. True when there was no error.
	bool SayProblems(const std::vector<Host::FAppProblem>& Problems, const std::string& Folder);
	bool WriteFile(const FileSystem::path& Path, const std::string& Text);

} // namespace Strata::Commands
