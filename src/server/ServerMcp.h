// AI agents over the Model Context Protocol: /api/mcp.
#pragma once
#include "Strata/Server.h"

#include <string>

namespace Strata::Server
{
	// What an agent sends with its key.
	FReply AnswerAgent(const std::string& Method, const std::string& Body, const FHeaders& In);
} // namespace Strata::Server
