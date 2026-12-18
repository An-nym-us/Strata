// The servers of many databases, a process for each (ROADMAP.md, "Several databases and servers"): started, kept running, and
// asked what a request wants to know. None of this reads a record.
#pragma once

#include "Strata/Server.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace Strata::Databases
{

	// The line a database's server prints once it can be asked, with its port after it.
	inline constexpr const char* ReadyLine = "strata is ready behind its front door on port ";
	// That line in full: the port, and a proof that it comes from who was given the door's `Secret`. Other lines of the
	// server may hold what a user typed; only this one moves where the door sends requests.
	std::string ReadyLineFor(const std::string& Secret, int Port);

	struct FServersSetup
	{
		std::filesystem::path Program;                                              // strata itself
		std::function<std::vector<std::string>(const std::string& Database)> Words; // what it is started with
		int PatienceSeconds = 30;                                                   // how long a request waits for a server that is starting
	};

	// The server of one database.
	class FDatabaseServer
	{
	public:
		FDatabaseServer(const FServersSetup& Setup, std::string Database);
		~FDatabaseServer(); // stops it
		FDatabaseServer(const FDatabaseServer&) = delete;
		FDatabaseServer& operator=(const FDatabaseServer&) = delete;

		// Starts it unless it runs. One that just failed is left for a few seconds.
		void KeepRunning();
		// Stops it, and answers everybody with `Why` until Resume().
		void Pause(const std::string& Why);
		void Resume();
		// "ready", "working" while it is being opened or is paused, "broken" when it cannot be opened.
		const char* State() const;
		// Passes a request on and gives its answer, starting the server when it has to. 503 while it cannot be asked. `More`: what the
		// two servers say to each other beside the request's own headers (Server::Behind).
		Server::FReply Ask(const std::string& Method, const std::string& Path, const std::string& Body, const Server::FHeaders& In, const Server::FHeaders& More = {});

	private:
		struct FImpl;
		std::unique_ptr<FImpl> Impl;
	};

	// Those of all databases. `Find` says which there are now; it is asked again at most every few seconds.
	class FDatabaseServers
	{
	public:
		FDatabaseServers(FServersSetup Setup, std::function<std::vector<std::string>()> Find);
		~FDatabaseServers();
		FDatabaseServers(const FDatabaseServers&) = delete;
		FDatabaseServers& operator=(const FDatabaseServers&) = delete;

		// The server of the database called this; none when there is no such database.
		std::shared_ptr<FDatabaseServer> Of(const std::string& Name);
		// Looks which databases there are now, starts the servers of new ones and of those that stopped, and lets go of the others.
		void Refresh();
		std::vector<std::string> Names();
		// What State() says of one of them; "broken" when there is none.
		const char* StateOf(const std::string& Name);

		// While one of these lives, nobody reaches the database and no server of it runs: everybody is told `Why`.
		class FPause
		{
		public:
			FPause(FDatabaseServers& AllServers, const std::string& Name, const std::string& Why);
			~FPause();
			FPause(const FPause&) = delete;
			FPause& operator=(const FPause&) = delete;
			// It is not to run again: the database is gone.
			void StayPaused()
			{
				Server = nullptr;
			}

		private:
			std::shared_ptr<FDatabaseServer> Server;
		};

	private:
		const FServersSetup Setup;
		const std::function<std::vector<std::string>()> Find;
		std::mutex Mutex, Looking;
		std::map<std::string, std::shared_ptr<FDatabaseServer>> Servers;
		std::chrono::steady_clock::time_point Looked;
	};

} // namespace Strata::Databases
