// The front door of many databases: what people connect to. The web address of a request says which database it is for, and
// that one's server answers it.
#pragma once

#include "databases/DatabaseManager.h"
#include "databases/DatabaseServers.h"
#include "server/HttpEdge.h"

#include <memory>
#include <string>

namespace Strata::Databases
{

	// `Filter`: which database an address opens (DatabaseNames.h). An address of no database has nothing at it, but for the pages of
	// the `Manager`, for whom that may be; none: there is none.
	std::shared_ptr<Server::IAnswers> AnswersOfDatabases(std::string Filter, std::shared_ptr<FDatabaseServers> Servers, std::shared_ptr<FDatabaseManager> Manager = nullptr);

} // namespace Strata::Databases
