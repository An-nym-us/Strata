// The place of each record in the tree of a model kept with _parent_store: its parent_path, "1/5/12/", the ids from the
// top down to its own. What stands below a record is then found by the start of that text alone, in one search, as in Odoo.
#pragma once

#include "models/ModelClass.h"
#include "storage/Store.h"

#include <string>
#include <utility>
#include <vector>

namespace Strata::Core
{

	// The path a record placed under `Parent` gets (0: at the top).
	std::string NewParentPath(IStore& Store, const FModelClass& Model, st_id Id, st_id Parent);

	// Puts the records under `Parent` (0: at the top), and every record below them moves with them. A record is not put
	// below itself. Gives each record whose path changed, with its new path.
	std::vector<std::pair<st_id, std::string>> MoveParentPaths(IStore& Store, const FModelClass& Model, const std::vector<st_id>& Ids, st_id Parent);

	// The records with all those below them (`bBelow`), or with all those above them, read from their paths.
	std::vector<st_id> TreeByPath(IStore& Store, const FModelClass& Model, const std::vector<st_id>& Ids, bool bBelow);

	// Gives a path to every record of the model that has none yet: the model has just begun to keep them.
	void FillParentPaths(IStore& Store, const FModelClass& Model);

} // namespace Strata::Core
