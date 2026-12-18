// How a request is answered: as JSON, as a refusal with the status that goes with it, or as what went wrong.
#pragma once
#include "Strata/Server.h"

#include <json.hpp>

#include <functional>
#include <string>
#include <string_view>

namespace Strata::Server
{
	using FJson = nlohmann::ordered_json; // keeps fields in the order they were declared

	struct FProblem
	{ // a request that cannot be carried out, and the status to answer with
		int Status;
		std::string Message;
		const char* Kind = ""; // what the client is to do about it, when it can do more than show it ("LosesOwnAccess")
	};

	[[noreturn]] void RefuseRequest(int Status, std::string Message);

	FReply Reply(const FJson& Json, int Status = 200);

	// `Kind` is the name Odoo gives the refusal ("ValidationError"), for a program that reads the answer.
	FReply Problem(int Status, const std::string& Message, const char* Kind = "");
	// The same text with each run of digits as one "#": requests for different records are one notice for the operator.
	std::string WithoutNumbers(std::string_view Text);

	// Runs `Body`; what stops it becomes the answer that says so. `What` names the request in the server's log.
	FReply AnswerOrProblem(const std::string& What, const std::function<FReply()>& Body);

	// A name the client sent, as shown back in a message.
	std::string NameForMessage(std::string_view Text);

	// What a path under /api that leads nowhere is answered with. The list of apps is not named:
	// it is the administrators', and for anyone else it is one of these paths.
	std::string NoSuchPath(const std::string& Name);
} // namespace Strata::Server
