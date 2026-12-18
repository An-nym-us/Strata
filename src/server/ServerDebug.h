// What debug mode asks the server (DEBUG-MODE.md): a screen's technical facts, for Settings, and one record's kept data,
// for whoever may read it.
#pragma once
#include "server/ServerRequest.h"

#include <string>
#include <vector>

namespace Strata::Server
{
	// POST /api/debug/screen {"model", "view_type", "view_id"?, "action_id"?}: the view as written, as finished and the
	// views that change it, the search view, the window action, and the model's access rights and record rules. Settings
	// only (base.group_system): others are refused with 403.
	// POST /api/debug/record {"model", "id"}: the record's id, who made and last changed it and when, and its values as
	// read with the person's own rights; its external id for Settings alone. A record the person may not read is 404.
	FReply AnswerDebug(const Core::Auth::FWho& Who, bool bPost, const std::vector<std::string>& Parts, const std::string& Body);
} // namespace Strata::Server
