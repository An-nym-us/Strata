// Debug mode's two questions: a screen's views, action, rights and rules for Settings, and a record's kept data.
#include "server/ServerDebug.h"
#include "server/ServerActions.h"
#include "server/ServerInput.h"
#include "server/ServerMenus.h"
#include "views/InheritedViews.h"

#include <pugixml.hpp>

#include <algorithm>
#include <set>

namespace Strata::Server
{

	namespace
	{

		std::string TextIn(const FRecordset& Record, const char* Field)
		{
			return std::string(Record.Get(Field).AsStr());
		}

		// A record's external id, "module.name", or none.
		FJson ExternalIdOf(const Strata::FEnv& System, const std::string& Model, st_id Id)
		{
			const FRecordset Row = Base::Search(System["ir.model.data"], FDomain{{"model", ST_EQ, Model}, {"res_id", ST_EQ, Id}}.Limit(1));
			return Row.IsEmpty() ? FJson(nullptr) : FJson(TextIn(Row, "module") + "." + TextIn(Row, "name"));
		}

		// The app a view comes from: the module of its external id, or none for one made on the screen.
		std::string AppOf(const Strata::FEnv& System, st_id View)
		{
			const FJson Named = ExternalIdOf(System, "ir.ui.view", View);
			return Named.is_string() ? Named.get<std::string>().substr(0, Named.get<std::string>().find('.')) : std::string();
		}

		// A view as written and as finished, and every view that changes it, those that change them too, in turn.
		FJson ViewJson(FRequest& ClientRequest, FModelClass* Model, st_id Wanted, const std::string& Type)
		{
			const Strata::FEnv System = Strata::FEnv(ClientRequest.Env()->Raw()).Sudo(); // access: Settings only, who reads every view anyway
			if (Wanted && TextIn(System["ir.ui.view"].Browse({Wanted}).Exists(), "model") != Model->NameText)
			{
				RefuseRequest(400, "view " + std::to_string(Wanted) + " is not a view of '" + Model->NameText + "'");
			}
			const FVals Got = Base::GetView(ClientRequest.All(Model), Wanted, Type); // the default view where none is asked for
			const st_id Id = Got.Get("id").AsInt();
			FJson Out = {{"id", Id ? FJson(Id) : FJson(nullptr)}, {"name", ""}, {"arch", ""}, {"combined", std::string(Got.Get("arch").AsStr())}, {"inherited", FJson::array()}};
			if (!Id)
			{
				return Out; // made by Strata from the fields: nothing is written
			}
			const FRecordset View = System["ir.ui.view"].Browse({Id});
			Out["name"] = TextIn(View, "name");
			Out["arch"] = TextIn(View, "arch_db");
			std::vector<st_id> Next{Id};
			std::set<st_id> ListedViews{Id};
			while (!Next.empty())
			{
				const FRecordset Changing = Base::Search(System["ir.ui.view"], FDomain{{"inherit_id", ST_IN, FValue::Ids(Next)}}.OrderBy("priority, id"));
				Next.clear();
				for (const FRecordset One : Changing)
				{
					if (ListedViews.insert(One.Id()).second) // untested (always so): a view changes one view, so none comes twice unless written round in a ring
					{
						Out["inherited"].push_back({{"id", One.Id()}, {"name", TextIn(One, "name")}, {"app", AppOf(System, One.Id())}, {"arch", TextIn(One, "arch_db")}});
						Next.push_back(One.Id());
					}
				}
			}
			return Out;
		}

		// The model's access rights and record rules, as kept.
		void RightsJson(const FRequest& ClientRequest, const FModelClass* Model, FJson& Out)
		{
			const Strata::FEnv System = Strata::FEnv(ClientRequest.Env()->Raw()).Sudo(); // access: Settings only
			FJson Access = FJson::array();
			for (const FRecordset Row : Base::Search(System["ir.model.access"], FDomain{{"model_id.model", ST_EQ, Model->NameText}}))
			{
				const FRecordset Group = Row.Related("group_id");
				Access.push_back({{"name", TextIn(Row, "name")}, {"group", Group.IsEmpty() ? std::string() : TextIn(Group, "name")}, {"mode", TextIn(Row, "mode")}, {"read", Row.Get("perm_read").AsBool()}, {"write", Row.Get("perm_write").AsBool()}, {"create", Row.Get("perm_create").AsBool()}, {"unlink", Row.Get("perm_unlink").AsBool()}});
			}
			Out["access"] = std::move(Access);
			FJson Rules = FJson::array();
			for (const FRecordset Rule : Base::Search(System["ir.rule"], FDomain{{"model_id.model", ST_EQ, Model->NameText}}))
			{
				FJson Groups = FJson::array();
				for (const FRecordset Group : Rule.Related("groups"))
				{
					Groups.push_back(TextIn(Group, "name"));
				}
				Rules.push_back({{"name", TextIn(Rule, "name")}, {"groups", std::move(Groups)}, {"domain", TextIn(Rule, "domain_force")}, {"read", Rule.Get("perm_read").AsBool()}, {"write", Rule.Get("perm_write").AsBool()}, {"create", Rule.Get("perm_create").AsBool()}, {"unlink", Rule.Get("perm_unlink").AsBool()}});
			}
			Out["rules"] = std::move(Rules);
		}

		// The text under `Key`, or none where there is no text.
		const std::string* TextUnder(const FJson& In, const char* Key)
		{
			const auto Found = In.find(Key);
			return Found != In.end() && Found->is_string() ? Found->get_ptr<const std::string*>() : nullptr;
		}

		// A number under `Key` that names a record, if it is there.
		st_id IdUnder(const FJson& In, const char* Key, bool bRequired)
		{
			const auto Found = In.find(Key);
			if (Found == In.end() && !bRequired)
			{
				return 0;
			}
			if (Found == In.end() || !Found->is_number_integer() || Found->get<int64_t>() <= 0)
			{
				RefuseRequest(400, std::string("\"") + Key + "\" is the id of a record, a whole number above 0");
			}
			return Found->get<st_id>();
		}

		FJson ScreenJson(FRequest& ClientRequest, const FJson& In)
		{
			RefuseUnknownKeys(In, {"model", "view_type", "view_id", "action_id"}, "debug/screen");
			if (!IsAdministrator())
			{
				RefuseRequest(403, "a screen's views, rights and rules are shown to Settings alone");
			}
			const std::string *ModelName = TextUnder(In, "model"), *ViewType = TextUnder(In, "view_type");
			if (!ModelName || !ViewType)
			{
				RefuseRequest(400, "\"model\" and \"view_type\" are texts, like \"res.partner\" and \"form\"");
			}
			FModelClass* Model = FindModel(ClientRequest, *ModelName);
			const st_id ViewId = IdUnder(In, "view_id", false), ActionId = IdUnder(In, "action_id", false);
			FJson Out = FJson::object();
			Out["view"] = ViewJson(ClientRequest, Model, ViewId, *ViewType);
			FJson Search = ViewJson(ClientRequest, Model, 0, "search");
			Search.erase("inherited");
			Out["search"] = std::move(Search);
			Out["action"] = ActionId ? ActionJson(ClientRequest, std::to_string(ActionId)) : FJson(nullptr);
			RightsJson(ClientRequest, Model, Out);
			return Out;
		}

		FJson RecordJson(FRequest& ClientRequest, const FJson& In)
		{
			RefuseUnknownKeys(In, {"model", "id"}, "debug/record");
			const std::string* ModelName = TextUnder(In, "model");
			if (!ModelName)
			{
				RefuseRequest(400, "\"model\" is a text, like \"res.partner\"");
			}
			FModelClass* Model = FindModel(ClientRequest, *ModelName);
			const st_id Id = IdUnder(In, "id", true);
			if (Base::Search(ClientRequest.All(Model), FDomain{{"id", ST_EQ, Id}}).IsEmpty())
			{ // one that is not there, and one the person may not read, alike
				RefuseRequest(404, "there is no such record");
			}
			FJson Values = DoRead(ClientRequest, Model, {{"ids", {Id}}})["records"][0];
			FJson Out = {{"id", Id}, {"external_id", nullptr}};
			for (const char* Kept : {"create_uid", "create_date", "write_uid", "write_date"})
			{
				Out[Kept] = Values.contains(Kept) ? Values[Kept] : FJson(false);
				Values.erase(Kept);
			}
			Values.erase("id");
			if (IsAdministrator())
			{ // external ids name the apps: the administrators' to read
				Out["external_id"] = ExternalIdOf(Strata::FEnv(ClientRequest.Env()->Raw()).Sudo(), Model->NameText, Id);
			}
			Out["values"] = std::move(Values);
			return Out;
		}

		// The line of `Xml` a parse stopped at, counted from 1.
		int64_t LineAt(const std::string& Xml, ptrdiff_t Offset)
		{
			// untested (always so): pugixml's offset is inside what it read; the clamp only keeps a wrong one from reading past it
			const auto Stop = Xml.begin() + std::clamp<ptrdiff_t>(Offset, 0, static_cast<ptrdiff_t>(Xml.size()));
			return 1 + std::count(Xml.begin(), Stop, '\n');
		}

		// A view written anew from debug mode, with the person's own rights: kept only when it is checked as at install
		// (_check_xml), and answered with the screen it is part of as it now looks.
		FReply EditViewJson(FRequest& ClientRequest, const FJson& In)
		{
			RefuseUnknownKeys(In, {"id", "arch"}, "debug/view");
			if (!IsAdministrator())
			{
				RefuseRequest(403, "views are changed by Settings alone");
			}
			const st_id Id = IdUnder(In, "id", true);
			const std::string* Arch = TextUnder(In, "arch");
			if (!Arch)
			{
				RefuseRequest(400, "\"arch\" is the view's whole XML, as a text");
			}
			FModelClass* Views = FindModel(ClientRequest, "ir.ui.view");
			const FRecordset View = Base::Search(ClientRequest.All(Views), FDomain{{"id", ST_EQ, Id}});
			if (View.IsEmpty())
			{
				RefuseRequest(404, "there is no such view");
			}
			pugi::xml_document Document;
			// fuzzed: ViewInherit (the same reader, at the same limits, reads it again when it is written)
			const pugi::xml_parse_result Parsed = Document.load_buffer(Arch->data(), Arch->size());
			if (!Parsed)
			{ // where it went wrong, for the editor to show; the check below says the rest without a line
				return Reply({{"error", {{"message", std::string("the XML is not well-formed: ") + Parsed.description()}, {"name", "ValidationError"}, {"line", LineAt(*Arch, Parsed.offset)}}}}, 422);
			}
			Base::Write(View, View.Env().Vals({{"arch_db", *Arch}}));
			ClientRequest.KeepChanges();
			const FRecordset Root = Core::RootOf(View);
			FModelClass* Model = FindModel(ClientRequest, TextIn(Root, "model"));
			const FVals Got = Base::GetView(ClientRequest.All(Model), Root.Id(), TextIn(Root, "type"));
			return Reply({{"id", Id}, {"combined", std::string(Got.Get("arch").AsStr())}});
		}

	} // namespace

	FReply AnswerDebug(const Core::Auth::FWho& Who, bool bPost, const std::vector<std::string>& Parts, const std::string& Body)
	{
		if (Parts.size() != 3 || (Parts[2] != "screen" && Parts[2] != "record" && Parts[2] != "view"))
		{
			RefuseRequest(404, "debug mode asks /api/debug/screen, /api/debug/record and /api/debug/view");
		}
		if (!bPost)
		{
			RefuseRequest(405, "use POST for debug/" + Parts[2]);
		}
		const FJson In = ParseBody(Body);
		FRequest ClientRequest(Who);
		if (Parts[2] == "view")
		{
			return EditViewJson(ClientRequest, In);
		}
		return Reply(Parts[2] == "screen" ? ScreenJson(ClientRequest, In) : RecordJson(ClientRequest, In));
	}

} // namespace Strata::Server
