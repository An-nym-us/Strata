// Menus and actions: where a client starts, and which action a request names.
#include "ServerParts.h"
#include "PythonText.h"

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
			const FModelClass* Model = Name ? ClientRequest.Env->ModelRegistry->Get(Name) : nullptr;
			return Model && Core::IsOperationAllowed(ClientRequest.Env, Model, ST_PERM_READ) ? Model : nullptr;
		}

		FJson RunAction(FRequest& ClientRequest, FModelClass* Model, const std::string& Action, const FJson& In);

		// The context a request gave, in force for as long as this lives, and marked as the
		// request's own (FEnv::Asked): what it says is the sender's choice, not the server's.
		struct FAskedContext
		{
			Core::FEnv* Env;
			size_t Was;
			uint32_t Mark;
			FAskedContext(Core::FEnv* Of, const FVals& Values)
				: Env(Of), Was(Of->Asked), Mark(GApi->context_push(Of->Raw(), Values.Raw()))
			{
				Env->Asked = Mark;
			}
			FAskedContext(const FAskedContext&) = delete;
			FAskedContext& operator=(const FAskedContext&) = delete;
			~FAskedContext()
			{
				Env->Asked = Was; // untested: only a batch whose next call's own code sets a default in the same place would show it
				GApi->context_pop(Env->Raw(), Mark);
			}
		};

		// The built-in actions come first; any other name is a method of the model.
		FJson RunAction(FRequest& ClientRequest, FModelClass* Model, const std::string& Action, const FJson& In)
		{
			if (Action.rfind("call/", 0) == 0)
			{
				return DoCall(ClientRequest, Model, Action.substr(5), In);
			}
			if (Action == "copy")
			{
				return DoCopy(ClientRequest, Model, In);
			}
			if (Action == "default_get")
			{
				return DoDefaultGet(ClientRequest, Model, In);
			}
			if (Action == "name_search")
			{
				return DoNameSearch(ClientRequest, Model, In);
			}
			if (Action == "onchange")
			{
				return DoOnchange(ClientRequest, Model, In);
			}
			if (Action == "exists")
			{
				return DoExists(ClientRequest, Model, In);
			}
			if (Action == "read_group")
			{
				return DoReadGroup(ClientRequest, Model, In);
			}
			if (Action == "get_views")
			{ // what a client needs to draw a model: its views, each with every app's changes applied, and its fields
				RefuseUnknownKeys(In, {"views"}, "get_views");
				static const char* const Shape = "\"views\" is a list of [view id or false, type], like [[false, \"list\"], [false, \"form\"]]";
				const FJson Asked = In.contains("views") ? In["views"] : FJson::parse(R"([[false, "list"], [false, "form"], [false, "search"]])");
				if (!Asked.is_array())
				{
					RefuseRequest(400, Shape);
				}
				FJson Views = FJson::object();
				for (const FJson& One : Asked)
				{
					if (!One.is_array() || One.size() != 2 || !One[1].is_string() || !(One[0].is_number_integer() || One[0].is_boolean() || One[0].is_null()))
					{
						RefuseRequest(400, Shape);
					}
					const FVals Got = Base::GetView(ClientRequest.All(Model), One[0].is_number_integer() ? One[0].get<int64_t>() : int64_t(0), One[1].get<std::string>());
					FJson View = FJson::object();
					View["arch"] = std::string(Got.Get("arch").AsStr());
					View["id"] = Got.Get("id").AsInt() ? FJson(Got.Get("id").AsInt()) : FJson(nullptr);
					Views[std::string(Got.Get("type").AsStr())] = std::move(View);
				}
				FJson Out = FJson::object();
				Out["model"] = Model->NameText;
				Out["views"] = std::move(Views);
				Out["may"] = MayJson(Model);
				Out["fields"] = ModelJson(Model)["fields"];
				return Out;
			}
			if (Action == "fields_get")
			{
				RefuseUnknownKeys(In, {}, "fields_get");
				FJson Out = FJson::object();
				Out["fields"] = ModelJson(Model)["fields"];
				return Out;
			}
			if (Action == "search_read")
			{ // a search that always gives the records; without "fields", all of them
				FJson With = In.is_object() ? In : FJson::object();
				if (!With.contains("fields"))
				{
					FJson All = FJson::array();
					for (const FField& Field : Model->Fields)
					{
						if (IsVisibleToUser(Model, Field))
						{
							All.push_back(NameToText(Field.Name));
						}
					}
					With["fields"] = std::move(All);
				}
				return DoSearch(ClientRequest, Model, With);
			}
			if (Action == "search")
			{
				return DoSearch(ClientRequest, Model, In);
			}
			if (Action == "count")
			{
				return DoCount(ClientRequest, Model, In);
			}
			if (Action == "read")
			{
				return DoRead(ClientRequest, Model, In);
			}
			if (Action == "create")
			{
				return DoCreate(ClientRequest, Model, In);
			}
			if (Action == "write")
			{
				return DoWrite(ClientRequest, Model, In);
			}
			if (Action == "resequence")
			{
				return DoResequence(ClientRequest, Model, In);
			}
			if (Action == "export")
			{
				return DoExport(ClientRequest, Model, In);
			}
			if (Action == "import")
			{
				return DoImport(ClientRequest, Model, In);
			}
			if (Action == "unlink")
			{
				return DoUnlink(ClientRequest, Model, In);
			}
			return DoCall(ClientRequest, Model, Action, In);
		}

	} // namespace

	// The menu, as a tree: [{"id", "name", "sequence", "action": {"model", "id", "res_model"} or null, "children": [...]}].
	// Only what is there for the person asking: an entry kept for roles they hold none of is left
	// out with everything under it, so is one that opens records they may not read, and so is one
	// that opens nothing and has nothing left under it. The menu itself is read as the system,
	// as views are: what a user gets of it is decided here, not by rights on ir.ui.menu.
	FJson MenusJson(FRequest& ClientRequest)
	{
		const Strata::FEnv Env = Strata::FEnv(ClientRequest.Env->Raw()).Sudo();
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
			if (!Core::HoldsAny(ClientRequest.Env, Menu.Related("group_ids").Ids()) && !Menu.Related("group_ids").IsEmpty())
			{
				continue; // not for this user: nothing under it is reached either
			}
			if (Comma != std::string::npos)
			{
				const st_id ActionId = Core::WholeNumber(std::string_view(Action).substr(Comma + 1)).value_or(0);
				const FModelClass* Opened = Action.substr(0, Comma) == "ir.actions.act_window" ? ModelOfAction(ClientRequest, Actions.Browse({ActionId}).Exists()) : nullptr;
				if (!Opened)
				{
					continue;
				}
				Node["action"] = FJson{{"model", Action.substr(0, Comma)}, {"id", ActionId}, {"res_model", Opened->NameText}};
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

	// A window action, ready for a client: its conditions and context as JSON, its kinds of view as a list.
	FJson ActionJson(FRequest& ClientRequest, const std::string& IdText)
	{
		const Strata::FEnv Env(ClientRequest.Env->Raw());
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
			Out[Name] = Written.empty() ? (std::string_view(Name) == "domain" ? FJson::array() : FJson::object()) : Core::PythonToJson(Written, Json) ? FJson::parse(Json)
			                                                                                                                                          : FJson(nullptr);
			Out[std::string(Name) + "_text"] = Written;
		}
		return Out;
	}

	const std::set<std::string>& BuiltIn()
	{
		static const std::set<std::string> Names{"search", "count", "read", "create", "write", "unlink", "copy", "default_get", "name_search",
		                                         "onchange", "exists", "search_read", "fields_get", "read_group", "get_views", "resequence", "export", "import"};
		return Names;
	}

	// Any action may come with "context": what travels with the work, as in Odoo
	// ({"active_test": false, "default_partner_id": 7, "date": "2026-01-31"}).
	FJson RunActionInContext(FRequest& ClientRequest, FModelClass* Model, const std::string& Action, const FJson& In)
	{
		if (!In.is_object() || !In.contains("context"))
		{
			return RunAction(ClientRequest, Model, Action, In);
		}
		const FJson& Given = In["context"];
		if (!Given.is_object())
		{
			RefuseRequest(400, "\"context\" is an object, like {\"active_test\": false}");
		}
		FVals Values(GApi->vals_new(ClientRequest.Env->Raw()));
		for (auto Item = Given.begin(); Item != Given.end(); ++Item)
		{
			if (Item.key() == "uid" || Item.key() == "su" || Item.key() == "superuser")
			{ // who a request is for is its session's business alone
				RefuseRequest(403, "\"" + Item.key() + "\" cannot be given in the context: a request works for the user who is logged in");
			}
			if (Item.key() == "tracking_disable")
			{ // only the server's own code and apps may keep a change out of a record's history
				RefuseRequest(403, "\"tracking_disable\" cannot be given in the context: what changes is always noted");
			}
			if (Item.value().is_array() || Item.value().is_object())
			{
				continue; // lists and objects in a context are for the client; allowed_company_ids alone is read, below
			}
			GApi->vals_set(Values.Raw(), MakeRequestName(Item.key()), ValueOfAnyType(ClientRequest, Item.value(), "\"" + Item.key() + "\" in the context"));
		}
		const FAskedContext Pushed(ClientRequest.Env, Values);
		struct FWorking
		{ // the companies the request worked in before this action said its own
			Core::FEnv* Env;
			std::vector<st_id> Was;
			~FWorking()
			{
				Env->SetWorking(std::move(Was));
			}
		} Working{ClientRequest.Env, ClientRequest.Env->Working};
		if (Given.contains("allowed_company_ids"))
		{ // Odoo's key: the companies to work in for this action, the current one first; none: all of the user's
			const FJson& List = Given["allowed_company_ids"];
			if (!List.is_array() || !std::all_of(List.begin(), List.end(), [](const FJson& One)
			{ return One.is_number_integer(); }))
			{
				RefuseRequest(400, "\"allowed_company_ids\" in the context is a list of company ids, the one to work in first");
			}
			Core::WorkIn(ClientRequest.Env, List.get<std::vector<st_id>>());
		}
		if (Given.contains("company_id"))
		{ // a company that is not one of the user's is refused here, before anything is done for it
			Strata::FEnv(ClientRequest.Env->Raw()).Company();
		}
		FJson Rest = In;
		Rest.erase("context");
		return RunAction(ClientRequest, Model, Action, Rest);
	}

} // namespace Strata::Server
