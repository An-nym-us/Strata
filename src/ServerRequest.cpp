// One request to the remote interface: its environment, its replies, what it may see.
#include "ServerParts.h"

namespace Strata::Server
{

	namespace
	{

		int FindField(const FModelClass* Model, std::string_view Name)
		{
			const st_name NameId = FindPermanentName(Name);
			return NameId ? Model->Find(NameId) : -1;
		}

	} // namespace

	FGate GGate;
	std::atomic<int> GPatience{GatePatience}; // milliseconds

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

	// A name the client sent, as shown back in a message.
	std::string NameForMessage(std::string_view Text)
	{
		return Text.size() > 80 ? std::string(Text.substr(0, 80)) + "..." : std::string(Text);
	}

	// A request's environment is its user's: there is no way to make one without saying who
	// it is for, and none for the system (Host::NewEnvAs refuses user 1 and no one).
	// The environment of the request this thread is answering: what tells whether a model or a
	// field is there for the person asking (Core::KnowsModel, Core::FieldShown).
	thread_local Core::FEnv* GAskingEnv = nullptr;

	[[noreturn]] void ThrowPendingError(Core::FEnv* Env)
	{
		if (Env->Error.empty())
		{
			Env->Error = "the request failed";
		}
		Env->Rethrow();
	}

	FModelClass* FindModel(FRequest& ClientRequest, const std::string& Name)
	{
		const st_name NameId = FindPermanentName(Name);
		FModelClass* Model = NameId ? ClientRequest.Env->ModelRegistry->Get(NameId) : nullptr;
		if (!Model || !Core::KnowsModel(ClientRequest.Env, Model))
		{ // a model the user is allowed nothing on is answered as one that does not exist
			RefuseRequest(404, "there is no model '" + NameForMessage(Name) + "'");
		}
		return Model;
	}

	// Whether the field is there for the person asking: not a secret one, and not one kept for
	// roles they hold none of.
	bool IsVisibleToUser(const FModelClass* Model, const Core::FField& Field)
	{
		return GAskingEnv && Core::FieldShown(GAskingEnv, Model, Field);
	}

	// What a path under /api that leads nowhere is answered with. The list of apps is not named:
	// it is the administrators', and for anyone else it is one of these paths.
	std::string NoSuchPath(const std::string& Name)
	{
		return "there is no '" + NameForMessage(Name) + "' under /api; there are /api/models, /api/menus and /api/actions/<id>";
	}

	thread_local bool FInside::bHere = false;

	// An attempt to log in that sleeps out its delay is not inside meanwhile: a stranger who guesses passwords
	// would keep the apps from being changed, and everyone behind that change waiting.
	void WaitOutsideTheGate(bool bAway)
	{
		if (!FInside::bHere)
		{
			return;
		}
		if (bAway)
		{
			GGate.Leave();
		}
		else
		{
			GGate.Enter();
		}
	}

	// Whether the person asking administers the database (Settings). Only they are told which apps
	// there are, and which app gave a field or a method.
	bool IsAdministrator()
	{
		return GAskingEnv && !GAskingEnv->Who.Agent && Core::HoldsNamed(GAskingEnv, {"base.group_system"});
	}

	const Core::FField& FieldOf(const FModelClass* Model, std::string_view Name)
	{
		const int FieldPosition = FindField(Model, Name);
		if (FieldPosition < 0 || !IsVisibleToUser(Model, Model->Fields[static_cast<size_t>(FieldPosition)]))
		{ // every name a request gives comes through here: a secret field (a password, a key, a
			// token's hash) and one kept for other roles are answered as a field that does not exist
			RefuseRequest(400, Core::NoSuchField(Model, NameForMessage(Name)));
		}
		return Model->Fields[static_cast<size_t>(FieldPosition)];
	}

	FModelClass* TargetOf(FRequest& ClientRequest, const Core::FField& Field)
	{
		return Field.LinkedModel ? Field.LinkedModel : (Field.Comodel ? ClientRequest.Env->ModelRegistry->Get(Field.Comodel) : nullptr);
	}

} // namespace Strata::Server
