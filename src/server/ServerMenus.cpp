// Menus and the windows they open: where a client starts (ServerMenus.h).
#include "server/ServerMenus.h"
#include "server/ServerActions.h"
#include "access/Access.h"
#include "basics/PythonText.h"
#include "basics/Text.h"
#include "basics/Texts.h"

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <vector>

namespace Strata::Server
{

	namespace
	{

		std::string TextOf(const FRecordset& Record, std::string_view Field)
		{
			const FValue Value = Record.Get(Field);
			return Value.IsNull() ? std::string() : std::string(Value.AsStr());
		}

		// The names of a model's records that came from data files, by record: "sale.menu_root".
		// A menu or an action is translated under that name.
		std::map<st_id, std::string> ExternalIds(const Strata::FEnv& Env, const char* Model)
		{
			std::map<st_id, std::string> Out;
			// External ids are the administrators' to read; the ones of menus and actions name their texts for every user.
			const FRecordset Rows = Base::Search(Env.Sudo()["ir.model.data"], FDomain{{"model", ST_EQ, Model}});
			for (uint32_t Index = 0; Index < Rows.Num(); ++Index)
			{
				Out[static_cast<st_id>(Rows[Index].Get("res_id").AsInt())] = TextOf(Rows[Index], "module") + "." + TextOf(Rows[Index], "name");
			}
			return Out;
		}

		std::string NamedIn(const std::map<st_id, std::string>& Keys, const char* Model, st_id Id, const std::string& Source)
		{
			const auto Key = Keys.find(Id);
			const std::string* Text = Key == Keys.end() || Core::GLang.empty() ? nullptr : Core::TextFor(Core::GLang, Model, Key->second, Source);
			return Text ? *Text : Source;
		}

		// The model a window action opens, if the person asking may read it: only then is the action
		// there for them. Null for an action that is gone, too.
		const FModelClass* ModelOfAction(FRequest& ClientRequest, const FRecordset& Action)
		{
			if (Action.IsEmpty())
			{
				return nullptr;
			}
			const st_name Name = FindPermanentName(TextOf(Action, "res_model"));
			const FModelClass* Model = Name ? ClientRequest.Env()->ModelRegistry->Get(Name) : nullptr;
			return Model && Core::IsOperationAllowed(ClientRequest.Env(), Model, ST_PERM_READ) ? Model : nullptr;
		}

	} // namespace

	FJson MenusJson(FRequest& ClientRequest)
	{
		const Strata::FEnv Env = Strata::FEnv(ClientRequest.Env()->Raw()).Sudo();
		const std::map<st_id, std::string> Keys = ExternalIds(Env, "ir.ui.menu");
		const FRecordset Menus = Base::Search(Env["ir.ui.menu"], FDomain().OrderBy("sequence, id"));
		const FRecordset Actions = Env["ir.actions.act_window"];
		std::set<st_id> Opening; // entries with an action the user may use
		std::map<st_id, FJson> Nodes;
		std::map<st_id, std::vector<st_id>> Children;
		for (uint32_t Index = 0; Index < Menus.Num(); ++Index)
		{
			const FRecordset Menu = Menus[Index];
			FJson Node = FJson::object();
			Node["id"] = Menu.Id();
			Node["name"] = NamedIn(Keys, "ir.ui.menu", Menu.Id(), TextOf(Menu, "name"));
			Node["sequence"] = Menu.Get("sequence").AsInt();
			const std::string Icon = TextOf(Menu, "web_icon"), Action = TextOf(Menu, "action");
			const size_t IconComma = Icon.find(',');
			if (const std::string Picture = IconComma == std::string::npos ? "" : Host::Picture(Icon.substr(0, IconComma), Icon.substr(IconComma + 1)); !Picture.empty())
			{
				Node["icon"] = Picture;
			}
			const size_t Comma = Action.find(',');
			Node["action"] = nullptr;
			if (!Core::HoldsAny(ClientRequest.Env(), Menu.Related("group_ids").Ids()) && !Menu.Related("group_ids").IsEmpty())
			{
				continue; // not for this user: nothing under it is reached either
			}
			if (Comma != std::string::npos)
			{
				const st_id ActionId = Core::WholeNumber(std::string_view(Action).substr(Comma + 1)).value_or(0);
				const std::string Kind = Action.substr(0, Comma);
				const FModelClass* Opened = Kind == "ir.actions.act_window" ? ModelOfAction(ClientRequest, Actions.Browse({ActionId}).Exists()) : nullptr;
				Node["action"] = Opened ? FJson{{"model", Kind}, {"id", ActionId}, {"res_model", Opened->NameText}} : OtherActionJson(ClientRequest, Kind, ActionId);
				if (Node["action"].is_null())
				{
					continue;
				}
				Opening.insert(Menu.Id());
			}
			Nodes[Menu.Id()] = std::move(Node);
			const FValue Parent = Menu.Get("parent_id");
			Children[Parent.IsNull() ? 0 : static_cast<st_id>(Parent.AsInt())].push_back(Menu.Id());
		}
		const std::function<FJson(st_id)> Below = [&](st_id Parent)
		{
			FJson Out = FJson::array();
			for (const st_id Id : Children[Parent])
			{
				FJson Node = Nodes[Id];
				Node["children"] = Below(Id);
				if (Opening.count(Id) || !Node["children"].empty())
				{ // an entry that opens nothing and holds nothing is not shown
					Out.push_back(std::move(Node));
				}
			}
			return Out;
		};
		return Below(0);
	}

	FJson ActionJson(FRequest& ClientRequest, const std::string& IdText)
	{
		const Strata::FEnv Env(ClientRequest.Env()->Raw());
		const st_id Id = Core::WholeNumber(IdText).value_or(0);
		const FRecordset Action = Env.Sudo()["ir.actions.act_window"].Browse({Id}).Exists();
		if (!ModelOfAction(ClientRequest, Action))
		{ // the same answer for an action that is gone and for one that opens what the user may not read
			RefuseRequest(404, "there is no window action with id " + NameForMessage(IdText));
		}
		FJson Out = FJson::object();
		Out["id"] = Id;
		Out["type"] = "ir.actions.act_window";
		Out["name"] = NamedIn(ExternalIds(Env, "ir.actions.act_window"), "ir.actions.act_window", Id, TextOf(Action, "name"));
		Out["res_model"] = TextOf(Action, "res_model");
		Out["target"] = TextOf(Action, "target");
		Out["limit"] = Action.Get("limit").AsInt();
		Out["res_id"] = Action.Get("res_id").AsInt() ? FJson(Action.Get("res_id").AsInt()) : FJson(nullptr);
		Out["help"] = TextOf(Action, "help");
		const FValue ViewId = Action.Get("view_id"), SearchViewId = Action.Get("search_view_id");
		Out["search_view_id"] = SearchViewId.IsNull() ? FJson(nullptr) : FJson(SearchViewId.AsInt());
		FJson Modes = FJson::array(), Views = FJson::array();
		const std::string ViewMode = TextOf(Action, "view_mode");
		for (size_t At = 0; At <= ViewMode.size();)
		{
			const size_t End = std::min(ViewMode.find(',', At), ViewMode.size());
			std::string Mode = ViewMode.substr(At, End - At);
			Mode.erase(std::remove(Mode.begin(), Mode.end(), ' '), Mode.end());
			if (!Mode.empty())
			{
				Mode = Mode == "tree" ? "list" : Mode; // what Odoo called a list until version 17
				// The action's own view is for the first kind it offers.
				Views.push_back(FJson::array({Modes.empty() && !ViewId.IsNull() ? FJson(ViewId.AsInt()) : FJson(nullptr), Mode}));
				Modes.push_back(Mode);
			}
			At = End + 1;
		}
		Out["view_mode"] = std::move(Modes);
		Out["views"] = std::move(Views);
		for (const char* Name : {"domain", "context"})
		{
			const std::string Written = TextOf(Action, Name);
			std::string Json;
			// fuzzed: PyValue (the JSON is what PythonToJson wrote, no deeper than its reader allows)
			Out[Name] = Written.empty() ? (std::string_view(Name) == "domain" ? FJson::array() : FJson::object()) : Core::PythonToJson(Written, Json) ? FJson::parse(Json)
			                                                                                                                                          : FJson(nullptr);
			Out[std::string(Name) + "_text"] = Written;
		}
		return Out;
	}

} // namespace Strata::Server
