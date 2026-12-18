// How a request is answered (ServerReply.h).
#include "server/ServerReply.h"
#include "basics/Values.h"
#include "Strata/Host.h"

#include <cctype>
#include <iostream>

namespace Strata::Server
{

	[[noreturn]] void RefuseRequest(int Status, std::string Message)
	{
		throw FProblem{Status, std::move(Message)};
	}

	FReply Reply(const FJson& Json, int Status)
	{
		FReply Reply;
		Reply.Status = Status;
		Reply.Body = Json.dump(-1, ' ', false, FJson::error_handler_t::replace); // text that is not UTF-8 never fails the reply
		return Reply;
	}

	FReply Problem(int Status, const std::string& Message, const char* Kind)
	{
		FJson Error = FJson::object();
		Error["message"] = Message;
		if (*Kind)
		{
			Error["name"] = Kind;
		}
		FJson Json = FJson::object();
		Json["error"] = std::move(Error);
		return Reply(Json, Status);
	}

	std::string NameForMessage(std::string_view Text)
	{
		return Text.size() > 80 ? std::string(Text.substr(0, 80)) + "..." : std::string(Text);
	}

	std::string NoSuchPath(const std::string& Name)
	{
		return "there is no '" + NameForMessage(Name) + "' under /api; there are /api/models, /api/menus and /api/actions/<id>";
	}

	std::string WithoutNumbers(std::string_view Text)
	{
		std::string Out;
		for (const char Letter : Text)
		{
			const bool bDigit = std::isdigit(static_cast<unsigned char>(Letter)) != 0;
			if (!bDigit)
			{
				Out += Letter;
			}
			else if (Out.empty() || Out.back() != '#')
			{
				Out += '#';
			}
		}
		return Out;
	}

	FReply AnswerOrProblem(const std::string& What, const std::function<FReply()>& Body)
	{
		const auto Broken = [&](const std::exception& Exception) { // what went wrong is for the log and the operator, not for the client
			std::cerr << "strata server: " << What << " failed: " << Exception.what() << "\n";
			Host::NoteForOperator("server", WithoutNumbers(What), What + " failed: " + Exception.what());
			return Problem(500, "the server could not carry out the request");
		};
		try
		{
			return Body();
		}
		catch (const FProblem& Refusal)
		{
			return Problem(Refusal.Status, Refusal.Message, Refusal.Kind);
		}
		catch (const FAccessError& Exception)
		{ // Odoo's AccessError: the user may not do this
			return Problem(403, Exception.what(), "AccessError");
		}
		catch (const FMissingError& Exception)
		{
			return Problem(404, Exception.what(), "MissingError");
		}
		catch (const FValidationError& Exception)
		{
			return Problem(422, Exception.what(), "ValidationError");
		}
		catch (const FFault& Exception)
		{ // a bug in an app
			return Broken(Exception);
		}
		catch (const FError& Exception)
		{ // a model refused: a missing value, a delete rule, an app's own check
			return Problem(422, Exception.what(), "UserError");
		}
		catch (const FJson::exception&)
		{
			return Problem(400, "the request is not shaped the way this action expects");
		}
		catch (const std::exception& Exception)
		{
			return Broken(Exception);
		}
		catch (...)
		{
			Host::NoteForOperator("server", WithoutNumbers(What), What + " failed"); // untested: nothing in Strata throws what is no exception
			return Problem(500, "the server could not carry out the request");
		}
	}

} // namespace Strata::Server
