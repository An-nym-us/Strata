// What each role sees. Somebody who holds one role alone asks for every model in every way there is: what one way keeps from
// them no other gives, and what one shows them all show. And a picture of it, read and accepted like the other snapshots.
#include "worlds/EveryWorld.h"

using namespace Strata;
using namespace Everything;

namespace
{
	const FDomain All = FDomain().WithArchived();

	std::string XmlidOf(FEnv& Env, const FRecordset& Record)
	{
		const FRecordset Row = Base::Search(Env["ir.model.data"], FDomain{{"model", ST_EQ, Record.Model()}, {"res_id", ST_EQ, static_cast<int64_t>(Record.Id())}}.Limit(1));
		return Row.IsEmpty() ? std::string() : std::string(Row.Get("module").AsStr()) + "." + std::string(Row.Get("name").AsStr());
	}

	// Somebody with one role and no other, who works in the first company.
	struct FHolder
	{
		std::string Role;
		st_id User = 0;
		std::string Login() const
		{
			return "only " + Role;
		}
	};
	// One for each role that an app brings.
	std::vector<FHolder> OneOfEachRole(FEnv& Env)
	{
		std::vector<FHolder> Out;
		const st_id Company = Env.Ref("base.main_company").Id();
		const st_id Export = Env.Ref("base.group_allow_export").Id(); // it gives no right to any model, and what is exported is to be asked too
		for (const FRecordset Role : Base::Search(Env["res.groups"], FDomain().WithArchived().OrderBy("id")))
		{
			FHolder One{XmlidOf(Env, Role)};
			if (!One.Role.empty())
			{
				One.User = Base::Create(Env["res.users"], Env.Vals({{"name", One.Login()}, {"login", One.Login()}, {"password", SalPw}, {"group_ids", FValue::Ids({Role.Id(), Export})}, {"company_id", FValue::Ref(Company)}, {"company_ids", FValue::Ids({Company})}})).Id();
				Base::Write(Env["res.users"].Browse({One.User}), Env.Vals({{"must_change_password", false}}));
				Out.push_back(std::move(One));
			}
		}
		Env.Commit();
		return Out;
	}

	// The records of a model somebody may see, by one way: all of them, archived too.
	std::set<st_id> SeenBy(const FWhoAsks& One, const std::string& Model, const FJsonDoc& More = FJsonDoc::object())
	{
		FJsonDoc Body = {{"domain", FJsonDoc::array()}, {"fields", {"id"}}, {"active_test", false}, {"limit", 100000}};
		Body.update(More);
		const FRemote Got = On(One.Who, Model, "search", Body);
		Hold(Got.Status == 200, One.Name + " " + Model + "/search " + Body.dump(), "failed: " + Got.Body.dump());
		return Got.Status == 200 ? IdsOf(Got.Body["records"]) : std::set<st_id>();
	}

	// Asks for one model in every way there is, as somebody who may see `Seen` of all its records and not `Hidden`.
	class FOneModel
	{
	public:
		FOneModel(const FWhoAsks& InOne, const FModelFacts& InModel, std::set<st_id> InSeen, std::set<st_id> InHidden)
			: One(InOne), Model(InModel), Seen(std::move(InSeen)), Hidden(std::move(InHidden)), Where(One.Name + " " + Model.Name)
		{
		}
		void AskEverything() const
		{
			AskForEach();
			AskForAll();
			for (const FModelFacts::FFieldFacts& Field : Model.Fields)
			{
				if (Field.bStored && !Field.bMany && IsShown(Field.Name))
				{
					AskBy(Field);
				}
			}
		}

	private:
		FRemote Ask(const std::string& Action, const FJsonDoc& Body) const
		{
			return On(One.Who, Model.Name, Action, Body);
		}
		bool IsShown(const std::string& Field) const
		{
			return Told.contains("fields") && Told["fields"].contains(Field);
		}
		// What one action says to one record's number, the number itself left out.
		std::pair<int, std::string> Said(const std::string& Action, st_id Id) const
		{
			FJsonDoc Body = FJsonDoc::object({{"ids", FJsonDoc::array({Id})}});
			if (Action == "read" || Action == "export")
			{
				Body["fields"] = {"id"};
			}
			if (Action == "write")
			{
				Body["values"] = FJsonDoc::object();
			}
			const FRemote Got = Ask(Action, Body);
			std::string Text = Got.Body.dump();
			const std::string Number = std::to_string(Id);
			for (size_t At = Text.find(Number); At != std::string::npos; At = Text.find(Number, At))
			{
				Text.replace(At, Number.size(), "#");
			}
			return {Got.Status, Text};
		}
		// Each record by its number: to what is hidden everything says the same as to a number no record has.
		void AskForEach() const
		{
			for (const char* Action : {"read", "print", "export", "copy", "write", "unlink"})
			{
				if (Hidden.empty())
				{
					break;
				}
				const auto Nothing = Said(Action, 987654321);
				for (const st_id Id : Hidden)
				{
					const auto This = Said(Action, Id);
					Hold(This == Nothing, Where + "/" + Action, "tells record " + std::to_string(Id) + " from one that is not there: " + std::to_string(This.first) + " " + This.second + " / " + std::to_string(Nothing.first) + " " + Nothing.second);
				}
			}
			std::set<st_id> Both = Seen;
			Both.insert(Hidden.begin(), Hidden.end());
			const FRemote There = Ask("exists", FJsonDoc::object({{"ids", Both}}));
			Hold(There.Status == 200 && IdsOf(There.Body["ids"]) == Seen, Where + "/exists", There.Body.dump());
			if (!Seen.empty())
			{
				const FRemote Read = Ask("read", {{"ids", Seen}, {"fields", {"id"}}});
				Hold(Read.Status == 200 && IdsOf(Read.Body["records"]) == Seen, Where + "/read", "does not give what a search shows: " + Read.Body.dump());
			}
		}
		void AskForAll() const
		{
			const FRemote Count = Ask("count", {{"domain", FJsonDoc::array()}, {"active_test", false}});
			Hold(Count.Status == 200 && Count.Body["count"] == Seen.size(), Where + "/count", Count.Body.dump() + " of " + std::to_string(Seen.size()));
			const FRemote Named = Ask("name_search", {{"name", ""}, {"limit", 100000}, {"context", {{"active_test", false}}}});
			Hold(Named.Status == 200, Where + "/name_search", "failed: " + Named.Body.dump());
			if (Named.Status == 200)
			{
				for (const st_id Id : IdsOf(Named.Body["result"]))
				{
					Hold(Seen.contains(Id), Where + "/name_search", "names record " + std::to_string(Id));
				}
			}
			HoldTotal(FJsonDoc::array());
		}
		// Sorted by it, grouped by it, and through it where it is a link.
		void AskBy(const FModelFacts::FFieldFacts& Field) const
		{
			Hold(SeenBy(One, Model.Name, FJsonDoc::object({{"order", Field.Name}})) == Seen, Where + "/search by " + Field.Name, "sorting changes which records there are");
			if (Field.Type == ST_F_CHAR || Field.Type == ST_F_MANY2ONE || Field.Type == ST_F_SELECTION || Field.Type == ST_F_BOOL)
			{
				HoldTotal(FJsonDoc::array({Field.Name}));
			}
		}
		// The groups together count each record once, and no other.
		void HoldTotal(const FJsonDoc& GroupBy) const
		{
			const FRemote Got = Ask("read_group", {{"domain", FJsonDoc::array()}, {"groupby", GroupBy}, {"aggregates", {"__count"}}, {"context", {{"active_test", false}}}});
			size_t Total = 0;
			if (Got.Status == 200)
			{
				for (const FJsonDoc& Group : Got.Body["groups"])
				{
					Total += Group[GroupBy.size()].get<size_t>();
				}
			}
			Hold(Got.Status == 200 && Total == Seen.size(), Where + "/read_group " + GroupBy.dump(), std::to_string(Total) + " of " + std::to_string(Seen.size()) + ": " + Got.Body.dump());
			if (Got.Status == 200 && !GroupBy.empty())
			{
				HoldSets(GroupBy, Got.Body["groups"]);
			}
		}
		// Asked in one pass with the whole as a set of its own, the same groups and the same whole.
		void HoldSets(const FJsonDoc& GroupBy, const FJsonDoc& Groups) const
		{
			const FRemote Got = Ask("read_group", {{"domain", FJsonDoc::array()}, {"groupby", GroupBy}, {"aggregates", {"__count"}}, {"grouping_sets", {FJsonDoc::array(), GroupBy}}, {"context", {{"active_test", false}}}});
			std::multiset<std::string> Own, Asked;
			for (const FJsonDoc& Group : Groups)
			{
				Asked.insert(Group.dump());
			}
			const bool bAnswered = Got.Status == 200 && Got.Body["sets"].size() == 2 && Got.Body["sets"][0].size() == 1;
			for (const FJsonDoc& Group : bAnswered ? Got.Body["sets"][1] : FJsonDoc::array())
			{
				Own.insert(Group.dump());
			}
			Hold(bAnswered && Got.Body["sets"][0][0][0] == Seen.size() && Own == Asked, Where + "/grouping_sets " + GroupBy.dump(), Got.Body.dump());
		}

		const FWhoAsks& One;
		const FModelFacts& Model;
		const std::set<st_id> Seen, Hidden;
		const std::string Where;
		const FJsonDoc Told = AskAs(One.Who, "GET", "/api/models/" + Model.Name).Body;
	};

	// Every record of a model that the system finds.
	std::set<st_id> EveryRecord(const std::string& Model)
	{
		std::set<st_id> Out;
		AsSystem([&](FEnv& Env)
		{ const std::vector<st_id> Ids = Base::Search(Env[Model], All).Ids(); Out.insert(Ids.begin(), Ids.end()); });
		return Out;
	}
} // namespace

static void EveryWayTests()
{
	Run("every role: no way in gives a record another keeps from them, and all show the same ones", []
	{
		FEveryWorld World;
		std::vector<FHolder> Holders;
		AsSystem([&](FEnv& Env)
		{ Holders = OneOfEachRole(Env); });
		const std::vector<FModelFacts> Models = EveryModel();
		std::map<std::string, std::string> Parents; // of a model whose records belong to one of another: the link to it
		{
			const Host::FEnvPtr Handle = Host::NewEnv();
			const FEnv Env(Handle.get());
			for (const auto& Model : Core::Owner(Env.Raw())->ModelRegistry->AllModels())
			{
				if (!Model->bAbstract && Model->ThroughLink())
				{
					Parents[Model->NameText] = Core::NameToText(Model->Through) + " " + Model->ThroughLink()->LinkedModel->NameText;
				}
			}
		}
		size_t Hiding = 0;
		for (const FHolder& Holder : Holders)
		{
			const FWhoAsks One{Holder.Role, LogIn(Holder.Login(), SalPw)};
			std::map<std::string, std::set<st_id>> Seen;
			for (const FModelFacts& Model : Models)
			{
				const FRemote Got = On(One.Who, Model.Name, "count", {{"domain", FJsonDoc::array()}});
				if (Got.Status != 200)
				{ // not for them at all: no way in is
					for (const char* Action : {"search", "read_group", "name_search", "export", "read"})
					{
						const FRemote Other = On(One.Who, Model.Name, Action, Action == std::string_view("read") ? FJsonDoc::object({{"ids", {1}}}) : Action == std::string_view("read_group") ? FJsonDoc{{"groupby", FJsonDoc::array()}, {"aggregates", {"__count"}}}
						                                                                                                                          : Action == std::string_view("export")       ? FJsonDoc{{"fields", {"id"}}, {"format", "csv"}}
						                                                                                                                                                                       : FJsonDoc::object());
						Hold(Other.Status >= 400 && Other.Status < 500, Holder.Role + " " + Model.Name + "/" + Action, "is answered, and may not even count them: " + Other.Body.dump());
					}
					continue;
				}
				Seen[Model.Name] = SeenBy(One, Model.Name);
				std::set<st_id> Hidden;
				std::ranges::set_difference(EveryRecord(Model.Name), Seen[Model.Name], std::inserter(Hidden, Hidden.end()));
				Hiding += Hidden.size();
				FOneModel(One, Model, Seen[Model.Name], Hidden).AskEverything();
			}
			for (const auto& [Model, Link] : Parents)
			{ // what was said on a record, or is to be done about it, is seen by whoever sees the record
				const std::string Field = Link.substr(0, Link.find(' ')), Of = Link.substr(Link.find(' ') + 1);
				for (const st_id Id : Seen.contains(Model) ? Seen[Model] : std::set<st_id>())
				{
					const FJsonDoc Row = On(One.Who, Model, "read", {{"ids", {Id}}, {"fields", {Field}}}).Body["records"][0];
					const st_id Whose = *IdsOf(FJsonDoc::array({Row[Field]})).begin();
					Hold(Seen[Of].contains(Whose), Holder.Role + " " + Model, "is seen on " + Of + " " + std::to_string(Whose) + ", which is not");
				}
			}
		}
		Hold(Hiding > 50, "every role", "only " + std::to_string(Hiding) + " records are hidden from anybody: the test would notice little");
	});
}

static const FArea GArea("role_sight", {}, []
{
	EveryWayTests();
});
