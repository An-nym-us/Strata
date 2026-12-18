// Menus and the windows they open: where a client starts.
#pragma once
#include "server/ServerRequest.h"

#include <string>

namespace Strata::Server
{
	// The menu, as a tree: [{"id", "name", "sequence", "action": {"model", "id", "res_model"} or null, "children": [...]}].
	// Only what is there for the person asking: an entry kept for roles they hold none of is left
	// out with everything under it, so is one that opens records they may not read, and so is one
	// that opens nothing and has nothing left under it. The menu itself is read as the system,
	// as views are: what a user gets of it is decided here, not by rights on ir.ui.menu.
	FJson MenusJson(FRequest& ClientRequest);

	// A window action, ready for a client: its conditions and context as JSON, its kinds of view as a list.
	FJson ActionJson(FRequest& ClientRequest, const std::string& IdText);
} // namespace Strata::Server
