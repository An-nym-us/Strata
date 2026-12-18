// The database manager, as Odoo has one: what its screen asks of the server (client/src/databases). Whoever knows the master password
// may do everything here, and nobody else anything, not even see which databases there are.
#pragma once

#include "databases/DatabaseServers.h"
#include "databases/DatabaseWork.h"
#include "Strata/Server.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>

namespace Strata::Databases
{

	// The fewest characters of a master password: it opens every database there is.
	inline constexpr size_t MinMasterPassword = 12;
	// Writes a new master password, sealed, into the settings file, and gives it as it is written there. Throws when it is too short.
	std::string KeepMasterPassword(const std::string& File, const std::string& New);

	class FDatabaseManager
	{
	public:
		FDatabaseManager(FWorkSetup Setup, std::shared_ptr<FDatabaseServers> Servers);
		~FDatabaseManager(); // ends the work that is under way
		FDatabaseManager(const FDatabaseManager&) = delete;
		FDatabaseManager& operator=(const FDatabaseManager&) = delete;

		// Whether this request may know that there is a manager: from this computer, unless the settings let others.
		bool IsFor(const Server::FHeaders& In) const;
		// Whether it comes from somebody who gave the master password a while ago.
		bool IsKnown(const Server::FHeaders& In);
		// Answers what is under Server::DatabasesPath. The caller asked IsFor() first.
		//   POST /enter {password}: a pass, which the rest takes as "Authorization: Bearer"; GET /: the databases and the work under way;
		//   POST /upload {size}, /upload/<id>/<at>: a backup, in pieces; GET /backup/<word>: one that was made, for an hour.
		//   POST /create, /duplicate, /backup, /restore, /remove, /password: each takes the master password itself.
		Server::FReply Answer(const std::string& Method, const std::string& Path, const std::string& Body, const Server::FHeaders& In);
		// For the tests: what lasts a while (a pass, a backup, an upload) is let go as if `By` had gone by.
		void MoveClockForTests(std::chrono::minutes By);

	private:
		struct FImpl;
		std::unique_ptr<FImpl> Impl;
	};

} // namespace Strata::Databases
