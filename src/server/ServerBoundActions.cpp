// Server actions (ir.actions.server) run on the records a person chose, as that person: which ones a model's screens offer,
// and running one. Each step is an ordinary write or method call of the request, checked as one sent from outside is.
#include "access/Access.h"
#include "basics/OutsideJson.h"
#include "server/ServerActions.h"
#include "server/ServerInput.h"
#include "server/ServerReply.h"

#include <base/models/ir_actions.h>

namespace Strata::Server
{

	namespace
	{

		std::string TextIn(const FRecordset& Record, const char* Field)
		{
			return std::string(Record.Get(Field).AsStr());
		}

		// Whether the person may run the action: it is for everybody, or for one of their roles.
		bool MayUse(FRequest& ClientRequest, const FRecordset& Action)
		{
			const std::vector<st_id> Roles = Action.Related("group_ids").Ids();
			return Roles.empty() || Core::HoldsAny(ClientRequest.Env(), Roles);
		}

		// The action, if it is one of `Model`'s the person may run. Any other is answered as one that is not there.
		FRecordset UsableAction(FRequest& ClientRequest, const FModelClass* Model, st_id Id)
		{
			const FRecordset Action = Strata::FEnv(ClientRequest.Env()->Raw()).Sudo()["ir.actions.server"].Browse({Id}).Exists();
			if (Action.IsEmpty() || TextIn(Action, "model_name") != Model->NameText || !MayUse(ClientRequest, Action))
			{
				RefuseRequest(404, "there is no server action " + std::to_string(Id) + " for model '" + Model->NameText + "'");
			}
			return Action;
		}

		// Runs one action and those under it on the records `Ids`; what to show next, or null.
		FJson RunOne(FRequest& ClientRequest, FModelClass* Model, st_id Id, const FJson& Ids, int Depth)
		{
			const FRecordset Action = UsableAction(ClientRequest, Model, Id);
			const std::string State = TextIn(Action, "state");
			if (State == "object_write")
			{
				FJson Values = FJson::object();
				Values[TextIn(Action, "update_path")] = Core::ReadOutsideJson(TextIn(Action, "value"), true); // checked when saved
				DoWrite(ClientRequest, Model, FJson{{"ids", Ids}, {"values", std::move(Values)}});
				return nullptr;
			}
			if (State == "method")
			{
				return DoCall(ClientRequest, Model, TextIn(Action, "method"), FJson{{"ids", Ids}})["result"];
			}
			if (Depth >= FIrActionsServer::DeepestChain) // untested: saving refuses deeper ones; one changed under it since is stopped here
			{
				// untested: as above
				RefuseRequest(400, "multi actions go " + std::to_string(FIrActionsServer::DeepestChain) + " actions deep at the most");
			}
			FJson Next = nullptr;
			const FRecordset Children = Base::Search(Action.Env()["ir.actions.server"], FDomain{{"id", ST_IN, FValue::Ids(Action.Related("child_ids").Ids())}}.OrderBy("sequence, id"));
			for (uint32_t Index = 0; Index < Children.Num(); ++Index)
			{
				if (FJson Got = RunOne(ClientRequest, Model, Children[Index].Id(), Ids, Depth + 1); !Got.is_null())
				{
					Next = std::move(Got);
				}
			}
			return Next;
		}

	} // namespace

	FJson DoRunAction(FRequest& ClientRequest, FModelClass* Model, const FJson& In)
	{
		RefuseUnknownKeys(In, {"action", "ids"}, "run_action");
		const FJson Action = In.value("action", FJson());
		if (!Action.is_number_integer())
		{
			RefuseRequest(400, "\"action\" is the id of a server action, like 7");
		}
		FJson Out = FJson::object();
		Out["result"] = RunOne(ClientRequest, Model, Action.get<st_id>(), In.value("ids", FJson::array()), 0);
		return Out;
	}

	FJson OtherActionJson(FRequest& ClientRequest, const std::string& Kind, st_id Id)
	{
		const Strata::FEnv System = Strata::FEnv(ClientRequest.Env()->Raw()).Sudo();
		if (Kind != "ir.actions.server" && Kind != "ir.actions.act_url" && Kind != "ir.actions.client")
		{
			return nullptr;
		}
		const FRecordset Action = System[Kind].Browse({Id}).Exists();
		if (Action.IsEmpty())
		{
			return nullptr;
		}
		FJson Out{{"model", Kind}, {"id", Id}, {"name", TextIn(Action, "name")}};
		if (Kind == "ir.actions.server")
		{
			const st_name Name = Core::FindPermanentName(TextIn(Action, "model_name"));
			const FModelClass* Model = Name ? ClientRequest.Env()->ModelRegistry->Get(Name) : nullptr;
			if (!Model || !MayUse(ClientRequest, Action) || !Core::IsOperationAllowed(ClientRequest.Env(), Model, ST_PERM_READ))
			{
				return nullptr;
			}
			Out["res_model"] = Model->NameText;
		}
		else if (Kind == "ir.actions.act_url")
		{
			const std::string Address = TextIn(Action, "url");
			if (!FIrActionsActUrl::IsSafeAddress(Address)) // saving refuses any other; this holds for one written past it
			{
				return nullptr;
			}
			Out["url"] = Address;
			Out["target"] = TextIn(Action, "target");
		}
		else
		{
			Out["tag"] = TextIn(Action, "tag");
			const FJson Params = Core::ReadOutsideJson(TextIn(Action, "params"));
			Out["params"] = Params.is_object() ? Params : FJson::object();
		}
		return Out;
	}

	FJson BoundActions(FRequest& ClientRequest, const FModelClass* Model)
	{
		const Strata::FEnv System = Strata::FEnv(ClientRequest.Env()->Raw()).Sudo();
		const FRecordset Bound = Base::Search(System["ir.actions.server"], FDomain{{"binding_model_id.model", ST_EQ, FValue(std::string_view(Model->NameText))}, {"binding_type", ST_EQ, "action"}}.OrderBy("sequence, name, id"));
		FJson Out = FJson::array();
		for (uint32_t Index = 0; Index < Bound.Num(); ++Index)
		{
			const FRecordset Action = Bound[Index];
			if (TextIn(Action, "model_name") == Model->NameText && MayUse(ClientRequest, Action))
			{
				Out.push_back({{"id", Action.Id()}, {"name", TextIn(Action, "name")}, {"views", TextIn(Action, "binding_view_types")}});
			}
		}
		return Out;
	}

} // namespace Strata::Server
