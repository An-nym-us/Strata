// Checks made from the lists themselves: every path the server answers, and every model and field
// of every app there is, asked by a user of each kind. A new route, model or field is covered the
// day it is added, with nothing to write here. A model none of whose records can be made from its
// fields alone fails the test until MakeOne() is told how.
#include "LoginWorld.h"

using namespace Strata;

namespace
{
	// Someone who asks, and what they answered to so far is checked against.
	struct FWhoAsks
	{
		std::string Name;
		Server::FHeaders Who;
	};

	// What the registry says of the installed models, kept for the length of a test.
	struct FModelFacts
	{
		std::string Name;
		bool bTransient = false;
		std::vector<std::string> Methods; // those a request may name
		struct FFieldFacts
		{
			std::string Name, Comodel;
			uint32_t Type = 0;
			bool bStored = false, bRequired = false, bMany = false;
			bool bPart = false;     // the record is a part of the one it links to, and goes with it
			bool bComputed = false; // worked out from other fields
		};
		std::vector<FFieldFacts> Fields;
	};
	std::vector<FModelFacts> EveryModel()
	{
		std::vector<FModelFacts> Out;
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		for (const auto& Model : Core::Owner(Env.Raw())->Reg->Models)
		{
			if (Model->bAbstract)
			{
				continue;
			}
			FModelFacts Facts;
			Facts.Name = Model->NameS;
			Facts.bTransient = Model->bTransient;
			for (const Core::FField& Field : Model->Fields)
			{
				Facts.Fields.push_back({Core::NameToText(Field.Name), Field.Comodel ? Core::NameToText(Field.Comodel) : "", Field.Type, Field.Stored() && !Field.bInherited, Field.Required(),
				                        Field.Type == ST_F_ONE2MANY || Field.Type == ST_F_MANY2MANY,
				                        // a model that is reached through one record (a message, an activity) is a part of that one alone
				                        Field.Type == ST_F_MANY2ONE && Field.Required() && Field.Ondelete == ST_OD_CASCADE && !Field.bInherited && (!Model->Through || Field.Name == Model->Through),
				                        Field.Computed()});
			}
			Out.push_back(std::move(Facts));
		}
		return Out;
	}

	// Everything the database holds, as text: the same before and after means nothing was changed.
	std::map<std::string, std::string> WholeDatabase()
	{
		std::map<std::string, std::string> Out;
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		Core::FEnv* Host = Core::Owner(Env.Raw());
		for (const auto& Model : Host->Reg->Models)
		{
			if (Model->bAbstract)
			{
				continue;
			}
			std::vector<std::string> Columns;
			for (const Core::FField& Field : Model->Fields)
			{
				const bool bColumn = !Field.Column.empty() && Field.Type != ST_F_ONE2MANY && Field.Type != ST_F_MANY2MANY && Field.Stored() && !Field.bInherited;
				// Sessions and keys note when they were last used: that is not a change anyone asked for.
				if (bColumn && Field.Column != "last_use" && Field.Column != "last_seen")
				{
					Columns.push_back(Field.Column);
				}
			}
			const std::vector<st_id> Ids = Host->Store().Search(Model->Table, {}, {});
			const std::vector<std::vector<Core::FVal>> Rows = Host->Store().Read(Model->Table, Ids, Columns);
			for (size_t Row = 0; Row < Ids.size(); ++Row)
			{
				std::string& Text = Out[Model->NameS + "(" + std::to_string(Ids[Row]) + ")"];
				for (size_t At = 0; At < Columns.size(); ++At)
				{
					Text += Columns[At] + "=" + (Rows[Row][At].IsNull() ? "-" : Rows[Row][At].Text()) + ";";
				}
			}
			for (const Core::FField& Field : Model->Fields)
			{
				if (Field.Type != ST_F_MANY2MANY || Field.Computed() || Field.bInherited)
				{
					continue;
				}
				for (const auto& [One, Other] : Host->Store().RelRead({Field.RelTable, Field.RelCol1, Field.RelCol2}, Ids))
				{
					Out[Model->NameS + "(" + std::to_string(One) + ")"] += Core::NameToText(Field.Name) + "+" + std::to_string(Other) + ";";
				}
			}
		}
		return Out;
	}
	// The first few records that differ between two of the above.
	std::string Differences(const std::map<std::string, std::string>& Before, const std::map<std::string, std::string>& After)
	{
		std::string Out;
		int Left = 4;
		for (const auto& [Record, Text] : After)
		{
			const auto Was = Before.find(Record);
			if ((Was == Before.end() || Was->second != Text) && Left-- > 0)
			{
				Out += Record + (Was == Before.end() ? " is new: " + Text : " was " + Was->second + " is " + Text) + "\n";
			}
		}
		for (const auto& [Record, Text] : Before)
		{
			if (!After.count(Record) && Left-- > 0)
			{
				Out += Record + " is gone\n";
			}
		}
		return Out;
	}

	// Makes one record of a model as the system, from what its fields need; `Nth` makes texts
	// that must differ differ. Throws when the model wants more than that.
	// With `Company`, a model that says which company a record is of makes it of that one.
	st_id MakeOne(FEnv& Env, const std::string& Model, int Nth, int Depth = 0, st_id Company = 0);

	// A value for a field that must have one.
	FValue Needed(FEnv& Env, const FModelFacts::FFieldFacts& Field, const std::vector<std::pair<std::string, std::string>>& Choices, int Nth, int Depth)
	{
		static std::deque<std::string> Texts; // a value only points at its text
		switch (Field.Type)
		{
			case ST_F_BOOL:
				return FValue(true);
			case ST_F_INT:
				return FValue(int64_t(Nth + 1));
			case ST_F_FLOAT:
			case ST_F_MONETARY:
				return FValue(Nth + 1.5);
			case ST_F_SELECTION:
				Texts.push_back(Choices.empty() ? "" : Choices.front().first);
				return FValue(std::string_view(Texts.back()));
			case ST_F_DATE:
				return FValue(Today());
			case ST_F_DATETIME:
				return FValue(Now());
			case ST_F_MANY2ONE:
			{
				const FRecordset There = Base::Search(Env[Field.Comodel], FDomain().Limit(1).OrderBy("id desc"));
				return FValue::Ref(There.IsEmpty() ? MakeOne(Env, Field.Comodel, Nth, Depth + 1) : There.Id());
			}
			default:
				Texts.push_back("every " + Field.Name + " " + std::to_string(Nth));
				return FValue(std::string_view(Texts.back()));
		}
	}

	st_id MakeOne(FEnv& Env, const std::string& Model, int Nth, int Depth, st_id Company)
	{
		if (Depth > 4)
		{
			throw FError("the models it needs need each other");
		}
		FVals Vals = Env.Vals({});
		// What a model asks beyond its fields' own declarations. Add a line when a new model needs one.
		static const std::map<std::string, std::vector<std::pair<std::string, std::string>>> Special = {
			{"ir.ui.view", {{"arch", "<list><field name=\"name\"/></list>"}, {"type", "list"}, {"model", "res.partner"}}},
			{"ir.actions.act_window", {{"res_model", "res.partner"}}},
			{"ir.ui.menu", {}},
		};
		const auto Known = Special.find(Model);
		if (Known != Special.end())
		{
			for (const auto& [Name, Text] : Known->second)
			{
				Vals.Set(Name, FValue(std::string_view(Text)));
			}
		}
		Core::FEnv* Host = Core::Owner(Env.Raw());
		const Core::FModelClass* Class = Host->Reg->Get(Core::MakePermanentName(Model));
		for (const Core::FField& Field : Class->Fields)
		{
			const std::string Name = Core::NameToText(Field.Name);
			if (Company && Name == "company_id" && !Field.Computed() && Field.Type == ST_F_MANY2ONE)
			{
				Vals.Set(Name, FValue::Ref(Company));
			}
			const bool bWrites = !Field.Computed() && Field.Type != ST_F_ONE2MANY && Field.Type != ST_F_MANY2MANY;
			const bool bName = Name == "name" || Name == "login";
			if (!bWrites || Vals.Has(Name) || !((Field.Required() && !Field.bHasDefault && Field.DefaultMethod.empty()) || bName))
			{
				continue;
			}
			if (Field.bInherited && !Field.Required())
			{
				continue;
			}
			Vals.Set(Name, Needed(Env, {Name, Field.Comodel ? Core::NameToText(Field.Comodel) : "", Field.Type}, Field.Selection, Nth, Depth));
		}
		return Base::Create(Env[Model], Vals).Id();
	}

	// The ids in an answer's list of records or ids.
	std::set<st_id> IdsOf(const FJsonDoc& List)
	{
		std::set<st_id> Out;
		for (const FJsonDoc& One : List)
		{
			Out.insert(One.is_object() ? One["id"].get<st_id>() : One.is_array() ? One[0].get<st_id>()
			                                                                     : One.get<st_id>());
		}
		return Out;
	}
	std::string Shorten(const std::string& Text)
	{
		return Text.size() > 300 ? Text.substr(0, 300) + "..." : Text;
	}

	// A check whose place is the model, user and way in, not the line.
	void Hold(bool bHolds, const std::string& Where, const std::string& What)
	{
		++GChecks;
		if (!bHolds)
		{
			Fail(__FILE__, __LINE__, Where + ": " + Shorten(What));
		}
	}

	// A login world with every app there is installed, a second company with a salesperson of its
	// own, someone who works in both, and at least two records of every model.
	struct FEveryWorld : FLoginWorld
	{
		std::vector<FWhoAsks> People;
		st_id South = 0;

		FEveryWorld()
		{
			FStrings Apps = GMounted;
			Apps.push_back("tvault");
			CHECK(Install(Apps));
			AsSystem([&](FEnv& Env)
			{
				South = Base::Create(Env["res.company"], Env.Vals({{"name", "South"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}})).Id();
				const st_id Salesman = Env.Ref("sale.group_sale_salesman").Id();
				const auto User = [&](const char* Login, st_id Role, st_id Home, std::initializer_list<st_id> Companies)
				{
					return Base::Create(Env["res.users"], Env.Vals({{"name", Login}, {"login", Login}, {"password", SalPw}, {"group_ids", FValue::Ids({Role})}, {"company_id", FValue::Ref(Home)}, {"company_ids", FValue::Ids(Companies)}})).Id();
				};
				const st_id Bob = User("bob", Salesman, South, {South});
				User("duo", Env.Ref("sale.group_sale_manager").Id(), Company, {Company, South});
				const st_id Theirs = Base::Create(Env["res.partner"], Env.Vals({{"name", "South only"}, {"company_ids", FValue::Ids({South})}})).Id();
				Base::Create(Env["sale.order"], Env.Vals({{"name", "O-south"}, {"partner_id", FValue::Ref(Theirs)}, {"user_id", FValue::Ref(Bob)}, {"company_id", FValue::Ref(South)}}));
				Base::Create(Env["res.partner"], Env.Vals({{"name", "Archived"}, {"active", false}}));
				Env.Commit();
			});
			for (const FModelFacts& Model : EveryModel())
			{
				AsSystem([&](FEnv& Env)
				{
					for (int Nth = 0; Nth < 2; ++Nth)
					{
						try
						{
							MakeOne(Env, Model.Name, Nth);
							Env.Commit();
						}
						catch (const FError& Problem)
						{
							Env.Rollback();
							const bool bEnough = Base::SearchCount(Env[Model.Name], FDomain().WithArchived()) > 1;
							Hold(bEnough, Model.Name, std::string("no record of it could be made, so nothing is known of it; tell MakeOne() what it needs: ") + Problem.what());
							break;
						}
					}
				});
			}
			for (const auto& [Login, Password] : std::vector<std::pair<const char*, const char*>>{{"sal", SalPw}, {"bob", SalPw}, {"duo", SalPw}, {"nia", NiaPw}, {"eva", EvaPw}, {"admin", AdminPw}})
			{
				People.push_back({Login, LogIn(Login, Password)});
				CHECK(!People.back().Who.empty());
			}
		}
	};
} // namespace

static void EveryPathTests()
{
	Run("every path: without a session it answers 401, and while a password must be changed 403", [&]
	{
		FLoginWorld W;
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["res.users"].Browse({W.Nia}), Env.Vals({{"must_change_password", true}}));
			Env.Commit();
		});
		const Server::FHeaders Nia = LogIn("nia", NiaPw);
		CHECK(!Nia.empty());
		const std::set<std::string> Anyone{"/api/session/login", "/api/session/logout"}, Changing{"/api/session", "/api/session/login", "/api/session/logout", "/api/session/password"};
		const FStrings All = Server::Paths();
		for (const char* Path : {"/api", "/api/menus", "/api/actions/<id>", "/api/models/<model>", "/api/models/<model>/search", "/api/rpc/atomic", "/api/session", "/api/session/apikeys/of"})
		{ // one of each kind: a list that lost some would walk past them
			Hold(std::find(All.begin(), All.end(), Path) != All.end(), Path, "is not in the list of paths");
		}
		int Seen = 0;
		for (std::string Path : All)
		{
			const bool bAnyone = Anyone.count(Path) > 0, bChanging = Changing.count(Path) > 0;
			for (const auto& [What, With] : std::map<std::string, std::string>{{"<model>", "res.partner"}, {"<id>", "1"}, {"<method>", "display_name"}})
			{
				if (const size_t At = Path.find(What); At != std::string::npos)
				{
					Path.replace(At, What.size(), With);
				}
			}
			for (const char* Method : {"GET", "POST"})
			{
				const FRemote No = AskAs({}, Method, Path, std::string(Method) == "POST" ? FJsonDoc::object() : FJsonDoc(nullptr));
				if (No.Status == 405)
				{
					continue; // not asked this way
				}
				++Seen;
				Hold(bAnyone || (No.Status == 401 && No.Body.size() == 1), Path, std::string(Method) + " without a session: " + std::to_string(No.Status) + " " + No.Body.dump());
				if (!bChanging)
				{
					const FRemote First = AskAs(Nia, Method, Path, std::string(Method) == "POST" ? FJsonDoc::object() : FJsonDoc(nullptr));
					Hold(First.Status == 403 && CodeOf(First) == "password_change_required", Path, std::string(Method) + " before the password is changed: " + std::to_string(First.Status) + " " + First.Body.dump());
				}
			}
		}
		CHECK(Seen > 25);
	});
}

static void EveryModelTests()
{
	Run("every model: what a user may not read is in no answer, whichever way they ask", [&]
	{
		FEveryWorld W;
		const std::vector<FModelFacts> Models = EveryModel();
		std::map<std::string, std::vector<st_id>> Ids; // every record, archived ones too; of long tables some
		AsSystem([&](FEnv& Env)
		{
			for (const FModelFacts& Model : Models)
			{
				std::vector<st_id> All = Base::Search(Env[Model.Name], FDomain().OrderBy("id").WithArchived()).Ids();
				if (All.size() > 60)
				{ // the first and the last made
					All.erase(All.begin() + 30, All.end() - 30);
				}
				Ids[Model.Name] = All;
			}
		});
		const FJsonDoc Archived{{"active_test", false}};
		for (const FWhoAsks& One : W.People)
		{
			const auto Ask = [&](const std::string& Model, const std::string& Action, const FJsonDoc& Body)
			{
				FRemote Got = On(One.Who, Model, Action, Body);
				Hold(Got.Status < 500, One.Name + " " + Model + "/" + Action, Body.dump() + " failed: " + Got.Body.dump());
				return Got;
			};
			// What they may read is what reading it alone gives; every other way must agree with it.
			std::map<std::string, std::set<st_id>> Reads;
			std::map<std::string, std::set<std::string>> Fields; // by model, what they are told of; none: no such model for them
			for (const FModelFacts& Model : Models)
			{
				const FRemote Told = Ask(Model.Name, "fields_get", FJsonDoc::object());
				for (const FJsonDoc& Field : Told.Status == 200 ? Told.Body["fields"] : FJsonDoc::array())
				{
					Fields[Model.Name].insert(Field["name"].get<std::string>());
				}
				for (const st_id Id : Ids[Model.Name])
				{
					if (Ask(Model.Name, "read", {{"ids", {Id}}, {"fields", FJsonDoc::array()}}).Status == 200)
					{
						Reads[Model.Name].insert(Id);
					}
				}
			}
			for (const FModelFacts& Model : Models)
			{
				const std::string Where = One.Name + " " + Model.Name;
				const std::set<st_id>& Mine = Reads[Model.Name];
				const std::set<st_id> There(Ids[Model.Name].begin(), Ids[Model.Name].end());
				const bool bReads = !Mine.empty();
				const auto Only = [&](const char* Way, const std::set<st_id>& Given)
				{
					for (const st_id Id : Given)
					{
						Hold(Mine.count(Id) || !There.count(Id), Where, std::string(Way) + " gives record " + std::to_string(Id) + ", which they may not read");
					}
				};
				if (Fields[Model.Name].empty())
				{ // not there for them: as a model that does not exist, whatever is asked of it
					Hold(Mine.empty(), Where, "is not described to them, and yet read");
					for (const std::string& Path : Server::Paths())
					{
						const std::string Begins = "/api/models/<model>/";
						if (Path.rfind(Begins, 0) == 0 && Path.find('<', Begins.size()) == std::string::npos)
						{
							SameAnswer(One.Who, "POST", "/api/models/@/" + Path.substr(Begins.size()), R"({"ids": [#]})", Model.Name, "zz.zz", {1});
						}
					}
					SameAnswer(One.Who, "GET", "/api/models/@", "", Model.Name, "zz.zz");
					SameAnswer(One.Who, "POST", "/api/models/@/call/unlink", R"({"ids": [#]})", Model.Name, "zz.zz", {1});
					continue;
				}
				const FRemote Found = Ask(Model.Name, "search", {{"active_test", false}, {"limit", 100000}});
				const FRemote Counted = Ask(Model.Name, "count", Archived);
				const FRemote Rows = Ask(Model.Name, "search_read", {{"active_test", false}, {"limit", 100000}});
				const FRemote Named = Ask(Model.Name, "name_search", {{"name", ""}, {"limit", 100000}});
				const FRemote Alive = Ask(Model.Name, "exists", {{"ids", Ids[Model.Name]}});
				const FRemote Grouped = Ask(Model.Name, "read_group", {{"groupby", FJsonDoc::array()}, {"aggregates", {"__count"}}, {"context", {{"active_test", false}}}});
				if (Found.Status != 200)
				{
					Hold(!bReads, Where, "reads records by id and may not search: " + Found.Body.dump());
					Hold(Counted.Status != 200 && Rows.Status != 200 && Named.Status != 200 && Grouped.Status != 200, Where, "may not search, and is answered another way");
					continue;
				}
				const std::set<st_id> Given = IdsOf(Found.Body["ids"]);
				Only("search", Given);
				for (const st_id Id : Mine)
				{
					Hold(Given.count(Id) > 0, Where, "search leaves out record " + std::to_string(Id) + ", which they may read");
				}
				Hold(Counted.Body["count"] == Given.size(), Where, "count says " + Counted.Body.dump() + ", search finds " + std::to_string(Given.size()));
				if (Named.Status == 200)
				{
					Only("name_search", IdsOf(Named.Body["result"]));
				}
				Hold(Alive.Status != 200 || IdsOf(Alive.Body["ids"]) == Mine, Where, "exists says " + Alive.Body.dump());
				if (Grouped.Status == 200 && Grouped.Body.contains("groups") && !Grouped.Body["groups"].empty())
				{
					Hold(Grouped.Body["groups"][0][0] == Given.size(), Where, "read_group counts " + Grouped.Body.dump() + ", search finds " + std::to_string(Given.size()));
				}
				for (const FModelFacts::FFieldFacts& Field : Model.Fields)
				{ // grouped by a link, the records add up and none is refused for what it links to
					if (Field.Type != ST_F_MANY2ONE || !Field.bStored || !Fields[Model.Name].count(Field.Name))
					{
						continue;
					}
					const FRemote By = Ask(Model.Name, "read_group", {{"groupby", FJsonDoc::array({Field.Name})}, {"aggregates", {"__count"}}, {"context", {{"active_test", false}}}});
					size_t Sum = 0;
					for (const FJsonDoc& Line : By.Status == 200 ? By.Body["groups"] : FJsonDoc::array())
					{
						Sum += Line[1].get<size_t>();
					}
					Hold(Sum == Given.size(), Where, "grouped by " + Field.Name + " gives " + std::to_string(Sum) + " of " + std::to_string(Given.size()) + " records: " + By.Body.dump());
				}
				// Each record whole: the fields they are told of and no others, and in its lists only what they may read.
				Hold(Rows.Status == 200 && Rows.Body["records"].size() == Given.size(), Where, "search_read: " + Rows.Body.dump());
				for (const FJsonDoc& Row : Rows.Status == 200 ? Rows.Body["records"] : FJsonDoc::array())
				{
					std::set<std::string> Names;
					for (auto Item = Row.begin(); Item != Row.end(); ++Item)
					{
						Names.insert(Item.key());
					}
					Names.erase("id");
					std::set<std::string> Told = Fields[Model.Name];
					Told.erase("id");
					Hold(Names == Told, Where, "search_read sends other fields than fields_get tells of");
					for (const FModelFacts::FFieldFacts& Field : Model.Fields)
					{
						if (Field.bPart && Row.contains(Field.Name) && Row[Field.Name].is_object())
						{ // the lines of an order are no way to read an order that is hidden
							const st_id Whole = Row[Field.Name]["id"].get<st_id>();
							const std::vector<st_id>& Other = Ids[Field.Comodel];
							Hold(std::find(Other.begin(), Other.end(), Whole) == Other.end() || Reads[Field.Comodel].count(Whole), Where, "record " + Row["id"].dump() + " is read, and is a part of " + Field.Comodel + "(" + std::to_string(Whole) + "), which they may not read");
						}
						if (!Field.bMany || !Row.contains(Field.Name))
						{
							continue;
						}
						for (const FJsonDoc& Linked : Row[Field.Name])
						{
							const std::vector<st_id>& Other = Ids[Field.Comodel];
							const bool bKnown = std::find(Other.begin(), Other.end(), Linked.get<st_id>()) != Other.end();
							Hold(!bKnown || Reads[Field.Comodel].count(Linked.get<st_id>()), Where, "record " + Row["id"].dump() + " lists " + Field.Name + " " + Linked.dump() + " (" + Field.Comodel + "), which they may not read");
						}
					}
				}
				// A field kept from them is one that does not exist, in every place a field is named.
				const FRemote Screens = Ask(Model.Name, "get_views", FJsonDoc::object());
				for (const FModelFacts::FFieldFacts& Field : Model.Fields)
				{
					if (Fields[Model.Name].count(Field.Name) || Field.Name == "id")
					{
						continue;
					}
					const st_id Any = bReads ? *Mine.begin() : 1;
					for (const char* Body : {R"({"fields": ["@"]})", R"({"domain": [["@", "=", "x"]]})", R"({"domain": [["@", "!=", false]]})", R"({"order": "@ desc"})"})
					{
						SameAnswer(One.Who, "POST", "/api/models/" + Model.Name + "/search", Body, Field.Name, "zz_none");
					}
					SameAnswer(One.Who, "POST", "/api/models/" + Model.Name + "/read", R"({"ids": [#], "fields": ["@"]})", Field.Name, "zz_none", {Any});
					SameAnswer(One.Who, "POST", "/api/models/" + Model.Name + "/read_group", R"({"groupby": ["@"]})", Field.Name, "zz_none");
					SameAnswer(One.Who, "POST", "/api/models/" + Model.Name + "/read_group", R"({"groupby": [], "aggregates": ["@:max"]})", Field.Name, "zz_none");
					SameAnswer(One.Who, "POST", "/api/models/" + Model.Name + "/write", R"({"ids": [#], "values": {"@": "x"}})", Field.Name, "zz_none", {Any});
					SameAnswer(One.Who, "POST", "/api/models/" + Model.Name + "/onchange", R"({"values": {"@": "x"}, "field": "@"})", Field.Name, "zz_none");
					Hold(Screens.Status != 200 || !Has(Screens.Body.dump(), ("name=\\\"" + Field.Name + "\\\"").c_str()), Where, "a screen names " + Field.Name + ", which is kept from them");
				}
			}
		}
	});

	Run("every model: what a user may not change stays as it is, whichever way they try", [&]
	{
		FEveryWorld W;
		const std::vector<FModelFacts> Models = EveryModel();
		std::map<std::string, st_id> Last;
		AsSystem([&](FEnv& Env)
		{
			for (const FModelFacts& Model : Models)
			{
				Last[Model.Name] = Base::Search(Env[Model.Name], FDomain().OrderBy("id desc").Limit(1).WithArchived()).Id();
			}
		});
		for (const FWhoAsks& One : W.People)
		{
			const std::map<std::string, std::string> Before = WholeDatabase();
			int Tried = 0;
			for (const FModelFacts& Model : Models)
			{
				const FRemote Told = AskAs(One.Who, "GET", "/api/models/" + Model.Name);
				const FJsonDoc May = Told.Status == 200 ? Told.Body["may"] : FJsonDoc{{"create", false}, {"write", false}, {"unlink", false}};
				const FJsonDoc Id = IdList({Last[Model.Name]}), Nothing = FJsonDoc::object();
				const auto Refuse = [&](const std::string& Action, const FJsonDoc& Body)
				{
					++Tried;
					const FRemote Got = On(One.Who, Model.Name, Action, Body);
					Hold(Got.Status >= 400 && Got.Status < 500, One.Name + " " + Model.Name + "/" + Action, "may not, and is answered " + std::to_string(Got.Status) + " " + Got.Body.dump());
				};
				if (May["create"] == false)
				{
					Refuse("create", {{"values", Nothing}});
					Refuse("create", {{"values", FJsonDoc::array({Nothing, Nothing})}});
					Refuse("copy", {{"ids", Id}});
					Refuse("call/create", {{"args", FJsonDoc::array({Nothing})}});
				}
				if (May["write"] == false)
				{
					for (const FModelFacts::FFieldFacts& Field : Model.Fields)
					{
						if (Field.Type == ST_F_CHAR && Field.bStored)
						{
							Refuse("write", {{"ids", Id}, {"values", {{Field.Name, "taken over"}}}});
							Refuse("call/write", {{"ids", Id}, {"args", FJsonDoc::array({{{Field.Name, "taken over"}}})}});
							break;
						}
					}
				}
				if (May["unlink"] == false)
				{
					Refuse("unlink", {{"ids", Id}});
					Refuse("call/unlink", {{"ids", Id}});
				}
			}
			const std::string Changed = Differences(Before, WholeDatabase());
			Hold(Changed.empty(), One.Name, "refused, and yet: " + Changed);
			Hold(One.Name == "admin" || Tried > 50, One.Name, "only " + std::to_string(Tried) + " attempts were made");
		}
	});
}

namespace
{
	const TMethod<int64_t(std::string_view, std::string_view, FValue)> PostMessage{"message_post"};

	// The wall's world: beside everything else, of every model that belongs to a company a record
	// of South alone, marked in its texts, with a comment, something to do and a change of its name.
	struct FWalledWorld : FEveryWorld
	{
		static constexpr const char* Mark = "zqxwall";
		std::map<std::string, std::vector<st_id>> Walled; // by model
		FStrings Left;                                    // models no such record could be made of, and why
		std::deque<std::string> Texts;

		static bool Belongs(const FModelFacts& Model)
		{
			const bool bCompany = std::any_of(Model.Fields.begin(), Model.Fields.end(), [](const FModelFacts::FFieldFacts& Field)
			{ return Field.Name == "company_id" && Field.bStored && Field.Comodel == "res.company"; });
			// Users and companies are told of by rules of their own (ROADMAP, "Several companies").
			static const std::set<std::string> Apart{"res.users", "res.company"};
			return !Model.bTransient && !Apart.count(Model.Name) && (bCompany || Model.Name == "res.partner");
		}
		// Puts the record `Id` behind the wall, with what is said and planned on it.
		void Wall(FEnv& Env, const FModelFacts& Model, st_id Id)
		{
			static const std::set<std::string> Marked{"name", "note", "description", "summary", "comment", "ref", "street", "city"};
			const FRecordset One = Env[Model.Name].Browse({Id});
			FVals Vals = Env.Vals({});
			bool bChatter = false;
			for (const FModelFacts::FFieldFacts& Field : Model.Fields)
			{
				bChatter = bChatter || Field.Name == "message_ids";
				if (Field.Name == (Model.Name == "res.partner" ? "company_ids" : "company_id") && !Field.bComputed)
				{
					Vals.Set(Field.Name, Field.bMany ? FValue::Ids({South}) : FValue::Ref(South));
				}
				else if (Field.Type == ST_F_MANY2ONE && Field.bStored && !Field.bComputed && Walled.count(Field.Comodel))
				{ // what is behind the wall links to what is behind it: a task to its project, which gives it its company
					Vals.Set(Field.Name, FValue::Ref(Walled[Field.Comodel].back()));
				}
				if (Field.bStored && (Field.Type == ST_F_CHAR || Field.Type == ST_F_TEXT) && Marked.count(Field.Name))
				{
					Vals.Set(Field.Name, FValue(std::string_view(Texts.emplace_back(std::string(Mark) + " " + Field.Name))));
				}
			}
			Base::Write(One, Vals);
			if (Model.Name != "res.partner" && One.Get("company_id").AsInt() != South)
			{
				throw FError("it is not South's");
			}
			if (bChatter)
			{
				PostMessage(One, Texts.emplace_back(std::string(Mark) + " said"), "comment", FValue::Ids(std::vector<st_id>{}));
				Base::Create(Env[Model.Name + ".activity"], Env.Vals({{"res_id", FValue::Ref(Id)}, {"summary", std::string_view(Texts.emplace_back(std::string(Mark) + " to do"))}, {"date_deadline", "2026-12-20"}}));
				Base::Create(Env["mail.notification"], Env.Vals({{"user_id", FValue::Ref(Sal)}, {"res_model", Model.Name}, {"res_id", FValue::Ref(Id)}, {"reason", "mention"}}));
			}
		}
		FWalledWorld()
		{
			MultiCompany(true);
			for (const FModelFacts& Model : EveryModel())
			{
				if (!Belongs(Model))
				{
					continue;
				}
				AsSystem([&](FEnv& Env)
				{
					try
					{
						const st_id Id = MakeOne(Env, Model.Name, 7, 0, South);
						Wall(Env, Model, Id);
						Env.Commit();
						Walled[Model.Name].push_back(Id);
					}
					catch (const FError& Why)
					{
						Env.Rollback();
						Left.push_back(Model.Name + ": " + Why.what());
					}
				});
			}
		}
	};

	// What is asked of a model to read it, each way with each body that way takes.
	std::vector<std::pair<std::string, FJsonDoc>> WaysToRead(const FModelFacts& Model, const std::vector<st_id>& Walled)
	{
		const FJsonDoc Ids = Walled.empty() ? FJsonDoc::array({1}) : FJsonDoc(Walled);
		const FJsonDoc Named = FJsonDoc::array({FJsonDoc::array({"name", "ilike", "qxwal"})}); // not the mark itself: a refusal may repeat what was asked
		std::vector<std::pair<std::string, FJsonDoc>> Out{
			{"search", FJsonDoc::object()}, {"search", {{"domain", Named}}}, {"count", {{"domain", Named}}}, {"read", {{"ids", Ids}}}, {"exists", {{"ids", Ids}}}, {"search_read", {{"limit", 100000}, {"context", {{"active_test", false}}}}}, {"search_read", {{"domain", Named}}}, {"name_search", {{"name", "qxwal"}}}, {"name_search", {{"name", ""}, {"limit", 100000}}}, {"default_get", FJsonDoc::object()}, {"fields_get", FJsonDoc::object()}, {"get_views", J(R"({"views": [[false, "form"], [false, "list"], [false, "search"]]})")}, {"export", {{"fields", {"id"}}, {"format", "csv"}}}, {"read_group", {{"groupby", FJsonDoc::array()}, {"aggregates", {"__count"}}}}, {"call/display_name", {{"ids", Ids}}}};
		for (const FModelFacts::FFieldFacts& Field : Model.Fields)
		{
			if (Field.bStored && (Field.Type == ST_F_MANY2ONE || Field.Type == ST_F_CHAR))
			{
				Out.push_back({"read_group", {{"groupby", FJsonDoc::array({Field.Name})}, {"aggregates", {"__count"}}, {"context", {{"active_test", false}}}}});
				Out.push_back({"export", {{"fields", {Field.Name}}, {"format", "csv"}}});
			}
		}
		for (const std::string& Method : Model.Methods)
		{ // on the walled records themselves: a method is no way round the wall
			if (Method != "unlink" && Method != "write" && Method != "create" && Method != "copy")
			{
				Out.push_back({"call/" + Method, {{"ids", Ids}}});
			}
		}
		return Out;
	}
} // namespace

// The owner, 2026-12-12: "when a user is assigned a company, they shoudl have no knowlege that
// other comapines exist". Whatever is asked, the mark of the other company's records is in no answer.
static void CompanyWallTests()
{
	Run("every model: a read-only field is refused from outside, whoever asks", [&]
	{
		const FEveryWorld W;
		int Tried = 0;
		for (const FModelFacts& Model : EveryModel())
		{
			for (const FWhoAsks& One : W.People)
			{
				const FRemote Told = AskAs(One.Who, "GET", "/api/models/" + Model.Name);
				if (Told.Status != 200)
				{
					continue; // not there for them
				}
				for (const FJsonDoc& Field : Told.Body["fields"])
				{
					const std::string Name = Field["name"].get<std::string>();
					if (!Field.value("readonly", false) || Field.value("computed", false) || Name == "id" || Name == "create_uid" || Name == "create_date" || Name == "write_uid" || Name == "write_date")
					{
						continue;
					}
					++Tried;
					const FRemote Got = On(One.Who, Model.Name, "create", {{"values", {{Name, nullptr}}}});
					Hold(Got.Status == 422 && Got.Body.dump().find("is read-only: it cannot be set from outside") != std::string::npos, One.Name + " " + Model.Name + "." + Name, "is read-only, and giving it is answered " + std::to_string(Got.Status) + " " + Got.Body.dump());
				}
			}
		}
		CHECK(Tried > 10);
	});

	Run("company wall: what belongs to another company alone is in no answer to one who does not work there, whatever they ask", [&]
	{
		FWalledWorld W;
		const std::vector<FModelFacts> Models = EveryModel();
		Hold(W.Walled.count("sale.order") && W.Walled.count("res.partner") && W.Walled.size() >= 3, "the wall", "too little is behind it: " + std::to_string(W.Walled.size()) + " models");
		for (const std::string& Why : W.Left)
		{
			Hold(false, "the wall", "no record of South alone could be made: " + Why);
		}
		int Asked = 0;
		const auto Clean = [&](const FRemote& Got, const std::string& Where)
		{
			++Asked;
			std::string Text = Got.Body.dump();
			if (Got.Body.is_object() && Got.Body.contains("data") && Got.Body["data"].is_string())
			{ // a file: read as what it holds
				std::string Bytes;
				Text += Core::Crypto::FromBase64(Got.Body["data"].get<std::string>(), Core::Crypto::EBase64::Standard, Bytes) ? Bytes : std::string();
			}
			const size_t At = Text.find(FWalledWorld::Mark);
			Hold(Got.Status < 500, Where, "failed: " + Text);
			Hold(At == std::string::npos, Where, "tells of what belongs to South alone: " + (At == std::string::npos ? std::string() : Text.substr(At > 100 ? At - 100 : 0, 260)));
		};
		// The mark is there to be found: who works in both companies reads it.
		const FRemote Duos = On(W.People[2].Who, "sale.order", "search_read", {{"context", {{"allowed_company_ids", {W.Company, W.South}}}}});
		Hold(W.People[2].Name == "duo" && Duos.Body.dump().find(FWalledWorld::Mark) != std::string::npos, "duo", "does not find the marked order: the test would notice nothing");
		for (const FWhoAsks& One : W.People)
		{
			if (One.Name != "sal" && One.Name != "nia")
			{
				continue; // the two who work in the first company alone: with a role, and with none
			}
			for (const FModelFacts& Model : Models)
			{
				const auto Found = W.Walled.find(Model.Name);
				for (const auto& [Action, Body] : WaysToRead(Model, Found == W.Walled.end() ? std::vector<st_id>() : Found->second))
				{
					Clean(On(One.Who, Model.Name, Action, Body), One.Name + " " + Model.Name + "/" + Action + " " + Shorten(Body.dump()));
					FJsonDoc There = Body; // and said to be working where they do not work
					There["context"] = {{"allowed_company_ids", {W.South}}};
					Clean(On(One.Who, Model.Name, Action, There), One.Name + " " + Model.Name + "/" + Action + " as if in South");
				}
				Clean(AskAs(One.Who, "GET", "/api/models/" + Model.Name), One.Name + " GET " + Model.Name);
			}
			for (const char* Path : {"/api", "/api/menus", "/api/models", "/api/session"})
			{
				Clean(AskAs(One.Who, "GET", Path), One.Name + " GET " + Path);
			}
			for (int Id = 1; Id < 40; ++Id)
			{
				Clean(AskAs(One.Who, "GET", "/api/actions/" + std::to_string(Id)), One.Name + " GET action " + std::to_string(Id));
			}
			Clean(On(One.Who, "mail.notification", "call/inbox", {{"args", {false, 0}}}), One.Name + " inbox");
			Clean(On(One.Who, "mail.notification", "call/systray", {{"args", {"2026-12-12"}}}), One.Name + " tray");
		}
		CHECK(Asked > 2000);
	});
}

static const FArea GArea("every", {}, []
{
	EveryPathTests();
	EveryModelTests();
	CompanyWallTests();
});
