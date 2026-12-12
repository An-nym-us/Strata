// The server's answers as JSON over HTTP: every route, what it refuses, batches, and the client's pages.
#include "Harness.h"

using namespace Strata;

// A model for the remote-interface tests: one method for each kind of argument.
namespace RemoteKeys
{
	inline TField<int64_t> Points{"points"};
	inline TMethod<int64_t(int64_t)> Add{"t_add"};
	inline TMethod<bool(std::string_view)> Rename{"t_rename"};
	inline TMethod<double(double)> Scale{"t_scale"};
	inline TMethod<FValue(FValue)> Echo{"t_echo"};
	inline TMethod<FRecordset(FDomain)> Find{"t_find"};
	inline TMethod<FRecordset(FVals)> Make{"t_make"};
	inline TMethod<bool(FRecordset)> Merge{"t_merge"};
	inline TMethod<bool()> Secret{"_t_secret"};
	inline TMethod<bool()> Spoil{"t_spoil"};
	inline TMethod<bool()> Break{"t_break"}; // fails with a bug, not a refusal
} // namespace RemoteKeys

STRATA_STATIC_APP(AppTremote, "tremote", "1.0", "")
{
	App.Model("t.note")
		.Description("Note")
		.Field("name", Char().Required())
		.Field("points", Integer().Default(0))
		.Field("ratio", Float())
		.Field("done", Boolean())
		.Field("parent_id", Many2one("t.note"))
		.Field("child_ids", One2many("t.note", "parent_id"))
		.Method(RemoteKeys::Add, [](TCall<int64_t(int64_t)>& Self, int64_t Count)
	{
		int64_t Total = 0;
		for (FRecordset Record : Self)
		{
			Base::Write(Record, Self.Env().Vals({{"points", Record.Get(RemoteKeys::Points) + Count}}));
			Total += Record.Get(RemoteKeys::Points);
		}
		return Total;
	}).Method(RemoteKeys::Rename, [](TCall<bool(std::string_view)>& Self, std::string_view Name)
	{ return Base::Write(Self, Self.Env().Vals({{"name", Name}})); })
		.Method(RemoteKeys::Scale, [](TCall<double(double)>&, double Value)
	{ return Value * 2; })
		.Method(RemoteKeys::Echo, [](TCall<FValue(FValue)>&, FValue Value)
	{ return Value; })
		.Method(RemoteKeys::Find, [](TCall<FRecordset(FDomain)>& Self, FDomain Domain)
	{ return Base::Search(Self, Domain); })
		.Method(RemoteKeys::Make, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
	{ return Base::Create(Self, Vals); })
		.Method(RemoteKeys::Merge, [](TCall<bool(FRecordset)>&, FRecordset)
	{ return true; })
		.Method(RemoteKeys::Secret, [](TCall<bool()>&)
	{ return true; })
		.Method(RemoteKeys::Spoil, [](TCall<bool()>& Self) -> bool
	{
		Base::Write(Self, Self.Env().Vals({{"name", "spoiled"}}));
		throw FError("spoiled on purpose");
	}).Method(RemoteKeys::Break, [](TCall<bool()>&) -> bool
	{ throw std::out_of_range("vector subscript out of range"); });
}

static void RemoteTests()
{
	const std::string Notes = "/api/models/t.note";
	auto Note = [&](const FJsonDoc& Values)
	{ return Post(Notes + "/create", FJsonDoc{{"values", Values}}).Body["id"].get<st_id>(); };
	auto AllIds = [&]
	{ return Post(Notes + "/search", J(R"({"limit": 0})")).Body["ids"]; };

	Run("remote: the server describes its apps, models, fields and methods", [&]
	{
		CHECK(Fresh({"tremote"}));
		FRemote Info = Get("/api");
		CHECK_EQ(Info.Status, 200);
		CHECK(Info.Body["installed"] == J(R"(["base", "tremote"])"));
		CHECK_EQ(Info.Body["interface"].get<int>(), STRATA_ABI_VERSION);
		bool bInstalled = false;
		const FRemote Apps = Get("/api/apps");
		for (const FJsonDoc& Item : Apps.Body)
		{
			if (Item["name"] == "tremote")
			{
				bInstalled = Item["installed"].get<bool>();
			}
		}
		CHECK(bInstalled);
		FRemote Models = Get("/api/models");
		CHECK(std::find(Models.Body.begin(), Models.Body.end(), J(R"({"model": "t.note", "description": "Note", "order": "id", "abstract": false, "transient": false})")) != Models.Body.end());

		FRemote Described = Get(Notes);
		CHECK_EQ(Described.Status, 200);
		FStrings Names;
		FJsonDoc ByName = FJsonDoc::object();
		for (const FJsonDoc& Item : Described.Body["fields"])
		{
			Names.push_back(Item["name"]);
			ByName[Names.back()] = Item;
		}
		CHECK_EQ(Names, (FStrings{"name", "points", "ratio", "done", "parent_id", "child_ids", "create_date", "write_date", "create_uid", "write_uid"})); // in the order they were declared
		CHECK(ByName["create_uid"]["model"] == "res.users" && ByName["create_uid"]["readonly"] == true && ByName["write_uid"]["on_delete"] == "set null");
		CHECK(ByName["name"]["type"] == "char" && ByName["name"]["required"] == true);
		CHECK(ByName["points"]["type"] == "integer" && ByName["points"]["default"] == 0);
		CHECK(ByName["parent_id"]["model"] == "t.note" && ByName["parent_id"]["on_delete"] == "set null");
		CHECK(ByName["child_ids"]["type"] == "one2many" && ByName["child_ids"]["inverse"] == "parent_id");
		FJsonDoc Methods = FJsonDoc::object();
		for (const FJsonDoc& Item : Described.Body["methods"])
		{
			Methods[Item["name"].get<std::string>()] = Item;
		}
		CHECK(Methods["t_add"]["args"] == J(R"(["integer"])") && Methods["t_add"]["returns"] == "integer" && Methods["t_add"]["remote"] == true);
		CHECK(Methods["create"]["args"] == J(R"(["values"])") && Methods["create"]["returns"] == "records" && Methods["create"]["apps"] == J(R"(["base"])"));
		CHECK(Methods["search"]["args"] == J(R"(["conditions"])"));
		CHECK(Methods["_t_secret"]["remote"] == false); // an app's own helper
		CHECK(Methods["t_merge"]["remote"] == false);   // takes records, which cannot come from outside

		FRemote Missing = Get("/api/models/t.nothing");
		CHECK_EQ(Missing.Status, 404);
		CHECK(Has(Missing.Error(), "there is no model 't.nothing'"));
		CHECK_EQ(Get("/elsewhere").Status, 404);
		CHECK_EQ(Post("/api/models").Status, 405);
		CHECK_EQ(Get(Notes + "/search").Status, 405);
		CHECK_EQ(Post(Notes + "/explode").Status, 404);
	});

	Run("remote: create, read, search, write and unlink, each request its own transaction", [&]
	{
		CHECK(Fresh({"tremote"}));
		FRemote Made = Post(Notes + "/create", J(R"({"values": {"name": "first", "points": 3, "ratio": 0.5, "done": true}})"));
		CHECK_EQ(Made.Status, 200);
		const st_id First = Made.Body["id"].get<st_id>();
		CHECK(First > 0);
		{ // it was committed: another environment finds it
			auto Handle = Host::NewEnv();
			FEnv Env(Handle.get());
			CHECK_EQ(Base::Search(Env["t.note"], FDomain{{"name", ST_EQ, "first"}}).Ids(), (std::vector<st_id>{First}));
		}
		const st_id Second = Note({{"name", "second"}, {"parent_id", First}});

		FRemote Read = Post(Notes + "/read", FJsonDoc{{"ids", IdList({First, Second})}});
		CHECK_EQ(Read.Status, 200);
		FJsonDoc Item = Read.Body["records"][0], Entry = Read.Body["records"][1];
		CHECK(Item["id"] == First && Item["name"] == "first" && Item["points"] == 3 && Item["ratio"] == 0.5 && Item["done"] == true);
		CHECK(Item["parent_id"].is_null());
		CHECK(Item["child_ids"] == IdList({Second}));
		CHECK(Entry["parent_id"] == (FJsonDoc{{"id", First}, {"name", "first"}})); // a link comes with the name to show
		CHECK(Entry["points"] == 0);                                               // the default
		CHECK(Entry["ratio"].is_null() && Entry["child_ids"] == FJsonDoc::array());

		FRemote Found = Post(Notes + "/search", J(R"({"domain": [["points", ">", 2]], "fields": ["name"]})"));
		CHECK(Found.Body["ids"] == IdList({First}) && Found.Body["more"] == false);
		CHECK(Found.Body["records"] == FJsonDoc::array({FJsonDoc{{"id", First}, {"name", "first"}}}));
		CHECK(Post(Notes + "/search", J(R"({"domain": [["parent_id.name", "=", "first"]]})")).Body["ids"] == IdList({Second}));
		CHECK(Post(Notes + "/search", J(R"({"domain": [["child_ids", "=", null]]})")).Body["ids"] == IdList({Second}));

		// Pages: results come in id order, and "more" says whether to ask again.
		FRemote Page = Post(Notes + "/search", FJsonDoc{{"domain", FJsonDoc::array({FJsonDoc::array({"id", "in", IdList({First, Second})})})}, {"limit", 1}});
		CHECK(Page.Body["ids"] == IdList({First}) && Page.Body["more"] == true);
		Page = Post(Notes + "/search", FJsonDoc{{"domain", FJsonDoc::array({FJsonDoc::array({"id", ">", First})})}, {"limit", 1}});
		CHECK(Page.Body["ids"] == IdList({Second}) && Page.Body["more"] == false);
		// "|", "&" and "!" stand before what they apply to; "order" and "offset" choose the page; count only counts.
		const st_id Third = Note({{"name", "third"}, {"points", 7}});
		CHECK(Post(Notes + "/search", J(R"({"domain": ["|", ["points", ">", 5], ["name", "=", "second"]]})")).Body["ids"] == IdList({Second, Third}));
		CHECK(Post(Notes + "/search", J(R"({"domain": ["!", ["points", ">", 2]]})")).Body["ids"] == IdList({Second}));
		CHECK(Post(Notes + "/search", J(R"({"domain": ["&", "!", ["name", "=", "first"], "|", ["points", "=", 3], ["points", "=", 0]]})")).Body["ids"] == IdList({Second}));
		CHECK(Post(Notes + "/search", J(R"({"order": "points desc, name"})")).Body["ids"] == IdList({Third, First, Second}));
		Page = Post(Notes + "/search", J(R"({"order": "name", "offset": 1, "limit": 1})"));
		CHECK(Page.Body["ids"] == IdList({Second}) && Page.Body["more"] == true);
		Page = Post(Notes + "/search", J(R"({"order": "name", "offset": 2, "limit": 1})"));
		CHECK(Page.Body["ids"] == IdList({Third}) && Page.Body["more"] == false);
		CHECK(Post(Notes + "/count", J(R"({"domain": [["points", ">", 2]]})")).Body["count"] == 2);
		CHECK(Post(Notes + "/count", J("{}")).Body["count"] == 3);
		Refused(__LINE__, Notes + "/search", R"({"domain": ["|", ["points", ">", 5]]})", 400, "incomplete");
		Refused(__LINE__, Notes + "/search", R"({"domain": ["or", ["points", ">", 5], ["points", "<", 1]]})", 400, "only \"|\" (or)");
		Refused(__LINE__, Notes + "/search", R"({"order": "name sideways"})", 400, "is not understood");
		Refused(__LINE__, Notes + "/search", R"({"offset": -1})", 400, "\"offset\" is a whole number");
		CHECK(Post(Notes + "/unlink", FJsonDoc{{"ids", IdList({Third})}}).Body["ok"] == true);

		CHECK(Post(Notes + "/write", FJsonDoc{{"ids", IdList({First})}, {"values", {{"points", 10}, {"name", "renamed"}}}}).Body["ok"] == true);
		Read = Post(Notes + "/read", FJsonDoc{{"ids", IdList({First})}, {"fields", {"name", "points"}}});
		CHECK(Read.Body["records"] == FJsonDoc::array({FJsonDoc{{"id", First}, {"name", "renamed"}, {"points", 10}}}));

		// Lists of records: remove some, add some, or replace the list.
		auto ParentOfSecond = [&]
		{ return Post(Notes + "/read", FJsonDoc{{"ids", IdList({Second})}, {"fields", {"parent_id"}}}).Body["records"][0]["parent_id"]; };
		CHECK(Post(Notes + "/write", FJsonDoc{{"ids", IdList({First})}, {"values", {{"child_ids", {{"remove", IdList({Second})}}}}}}).Status == 200);
		CHECK(ParentOfSecond().is_null());
		CHECK(Post(Notes + "/write", FJsonDoc{{"ids", IdList({First})}, {"values", {{"child_ids", {{"add", IdList({Second})}}}}}}).Status == 200);
		CHECK(ParentOfSecond()["id"] == First);
		CHECK(Post(Notes + "/write", FJsonDoc{{"ids", IdList({First})}, {"values", {{"child_ids", FJsonDoc::array()}}}}).Status == 200);
		CHECK(ParentOfSecond().is_null());

		CHECK(Post(Notes + "/unlink", FJsonDoc{{"ids", IdList({Second})}}).Body["ok"] == true);
		FRemote Gone = Post(Notes + "/read", FJsonDoc{{"ids", IdList({Second})}});
		CHECK_EQ(Gone.Status, 422);
		CHECK(Has(Gone.Error(), "does not exist"));
		CHECK(AllIds() == IdList({First}));
	});

	Run("remote: a request that fails leaves nothing behind", [&]
	{
		CHECK(Fresh({"tremote"}));
		const st_id Keep = Note({{"name", "keep"}});
		FRemote Spoiled = Post(Notes + "/call/t_spoil", FJsonDoc{{"ids", IdList({Keep})}}); // changes the name, then fails
		CHECK_EQ(Spoiled.Status, 422);
		CHECK(Has(Spoiled.Error(), "spoiled on purpose"));
		CHECK(Post(Notes + "/read", FJsonDoc{{"ids", IdList({Keep})}, {"fields", {"name"}}}).Body["records"][0]["name"] == "keep");
		CHECK_EQ(Post(Notes + "/create", J(R"({"values": {"points": 1}})")).Status, 422); // a note needs a name
		CHECK(AllIds() == IdList({Keep}));
	});

	Run("remote: a method that fails with a bug says so on its way through the plain-C interface", [&]
	{
		CHECK(Fresh({"tremote"}));
		auto Handle = Host::NewEnv();
		const FEnv Env(Handle.get());
		const FRecordset Record = Base::Create(Env["t.note"], Env.Vals({{"name", "n"}}));
		bool bFault = false, bRefusal = false;
		try
		{
			RemoteKeys::Break(Record);
		}
		catch (const FFault& Fault)
		{
			bFault = Has(Fault.what(), "out of range");
		}
		try
		{
			RemoteKeys::Spoil(Record);
		}
		catch (const FFault&)
		{
		}
		catch (const FError& Refusal)
		{
			bRefusal = Has(Refusal.what(), "spoiled on purpose");
		}
		CHECK(bFault && bRefusal);
		Env.Rollback();
	});

	Run("remote: what a client sends is checked before it reaches a model", [&]
	{
		CHECK(Fresh({"tremote"}));
		const std::string Create = Notes + "/create", Search = Notes + "/search", Call = Notes + "/call/";
		REFUSED(Create, R"({"values": {"name": 5}})", 400, "field 't.note.name' expects text");
		REFUSED(Create, R"({"values": {"name": "n", "points": "many"}})", 400, "field 't.note.points' expects a whole number");
		REFUSED(Create, R"({"values": {"name": "n", "points": 1.5}})", 400, "expects a whole number");
		REFUSED(Create, R"({"values": {"name": "n", "ratio": "x"}})", 400, "expects a number");
		REFUSED(Create, R"({"values": {"name": "n", "done": 1}})", 400, "expects true or false");
		REFUSED(Create, R"({"values": {"name": "n", "parent_id": "x"}})", 400, "expects a record id");
		REFUSED(Create, R"({"values": {"name": "n", "child_ids": 5}})", 400, "expects a list of record ids");
		REFUSED(Create, R"({"values": {"name": "n", "nope": 1}})", 400, "model 't.note' has no field 'nope'");
		REFUSED(Create, R"({"vals": {"name": "n"}})", 400, "'vals' is not understood by create");
		REFUSED(Create, R"({})", 400, "\"values\" is missing");
		REFUSED(Create, R"([1])", 400, "must be a JSON object");
		REFUSED(Create, R"({"values": )", 400, "not valid JSON");
		REFUSED(Search, R"({"domain": [["points", "~", 1]]})", 400, "is not a search operator");
		REFUSED(Search, R"({"domain": [["nope", "=", 1]]})", 400, "has no field 'nope'");
		REFUSED(Search, R"({"domain": [["name.length", "=", 1]]})", 400, "does not lead to other records");
		REFUSED(Search, R"({"domain": [["points", "=", "x"]]})", 422, "expects a whole number");
		REFUSED(Search, R"({"domain": "all"})", 400, "search conditions are a list");
		REFUSED(Search, R"({"domain": [["points", ">"]]})", 400, "a search condition is [field, operator, value]");
		REFUSED(Search, R"({"limit": -1})", 400, "\"limit\" is a whole number");
		REFUSED(Search, R"({"fields": ["nope"]})", 400, "has no field 'nope'");
		REFUSED(Notes + "/read", R"({})", 400, "\"ids\" is missing");
		REFUSED(Notes + "/read", R"({"ids": [0]})", 400, "\"ids\" is a list of record ids");
		REFUSED(Call + "t_add", R"({"ids": [1]})", 400, "method 't_add' takes 1 argument");
		REFUSED(Call + "t_add", R"({"ids": [1], "args": ["x"]})", 400, "argument 1 of 't_add' expects a whole number");
		REFUSED(Call + "t_rename", R"({"ids": [1], "args": [7]})", 400, "expects text");
		REFUSED(Call + "_t_secret", R"({})", 403, "internal to its app");
		REFUSED(Call + "t_merge", R"({"args": [[1]]})", 400, "takes records as an argument");
		REFUSED(Call + "nothing", R"({})", 404, "model 't.note' has no method 'nothing'");
		CHECK(AllIds() == FJsonDoc::array());
	});

	Run("remote: methods are called by name, with arguments of the right type", [&]
	{
		CHECK(Fresh({"tremote"}));
		const st_id NoteA = Note({{"name", "a"}, {"points", 1}}), NoteB = Note({{"name", "b"}, {"points", 2}});
		auto Call = [&](const char* Method, const FJsonDoc& Args, const FJsonDoc& Ids = FJsonDoc::array())
		{
			return Post(Notes + "/call/" + Method, FJsonDoc{{"ids", Ids}, {"args", Args}});
		};
		CHECK(Call("t_add", J("[5]"), IdList({NoteA, NoteB})).Body["result"] == 13); // 6 + 7
		CHECK(Post(Notes + "/read", FJsonDoc{{"ids", IdList({NoteA, NoteB})}, {"fields", {"points"}}}).Body["records"] ==
		      FJsonDoc::array({FJsonDoc{{"id", NoteA}, {"points", 6}}, FJsonDoc{{"id", NoteB}, {"points", 7}}}));
		CHECK(Call("t_rename", J(R"(["new"])"), IdList({NoteA})).Body["result"] == true);
		CHECK(Call("display_name", J("[]"), IdList({NoteA})).Body["result"] == "new");
		CHECK(Call("t_scale", J("[2.5]")).Body["result"] == 5.0);
		CHECK(Call("t_scale", J("[2]")).Body["result"] == 4.0); // a whole number is a number
		CHECK(Call("t_echo", J(R"(["hi"])")).Body["result"] == "hi");
		CHECK(Call("t_echo", J("[7]")).Body["result"] == 7);
		CHECK(Call("t_echo", J("[1.5]")).Body["result"] == 1.5);
		CHECK(Call("t_echo", J("[true]")).Body["result"] == true);
		CHECK(Call("t_echo", J("[null]")).Body["result"].is_null());
		CHECK(Call("t_echo", J("[[1, 2]]")).Body["result"] == J("[1, 2]"));
		CHECK(Call("t_find", J(R"([[["points", ">", 6]]])")).Body["result"] == IdList({NoteB}));
		CHECK(Call("search", J("[[]]")).Body["result"] == IdList({NoteA, NoteB}));
		const FJsonDoc Made = Call("t_make", J(R"([{"name": "made", "parent_id": 1}])")).Body["result"];
		CHECK(Made.is_array() && Made.size() == 1);
		CHECK(AllIds().size() == 3);
	});

	Run("remote: the sample apps work the same from outside", [&]
	{
		CHECK(Start(Storage("remote")));
		CHECK(Install({"sale", "loyalty"}));
		const std::string Partners = "/api/models/res.partner", Orders = "/api/models/sale.order", Lines = "/api/models/sale.order.line";
		auto Make = [&](const std::string& Model, const FJsonDoc& Values)
		{ return Post(Model + "/create", FJsonDoc{{"values", Values}}).Body["id"].get<st_id>(); };
		const st_id Ada = Make(Partners, {{"name", "Ada"}, {"email", "ada@example.com"}, {"credit_limit", 400}});
		const st_id Order = Make(Orders, {{"name", "R-1"}, {"partner_id", Ada}, {"amount", 50}});
		const st_id Desk = Make(Lines, {{"name", "Desk"}, {"order_id", Order}, {"price", 300.0}});
		const st_id Lamp = Make(Lines, {{"name", "Lamp"}, {"order_id", Order}, {"price", 40}});

		FJsonDoc Got = Post(Orders + "/read", FJsonDoc{{"ids", IdList({Order})}}).Body["records"][0];
		CHECK(Got["partner_id"] == (FJsonDoc{{"id", Ada}, {"name", "Ada"}}));
		CHECK(Got["line_ids"] == IdList({Desk, Lamp}));
		CHECK(Got["total_amount"] == 340.0);              // worked out from the lines
		CHECK(Got["partner_email"] == "ada@example.com"); // read through the link
		CHECK(Got["state"] == "draft");

		CHECK(Post(Orders + "/call/confirm", FJsonDoc{{"ids", IdList({Order})}}).Body["result"] == true);
		CHECK(Post(Orders + "/call/total", FJsonDoc{{"ids", IdList({Order})}}).Body["result"] == 340.0);
		const st_id Big = Make(Orders, {{"name", "R-2"}, {"partner_id", Ada}, {"amount", 500}});
		FRemote Over = Post(Orders + "/call/confirm", FJsonDoc{{"ids", IdList({Big})}});
		CHECK_EQ(Over.Status, 422);
		CHECK(Has(Over.Error(), "over the customer's credit limit"));
		// What an order is worth is its lines as well: one whose lines alone pass the limit is refused too.
		const st_id Lined = Post(Orders + "/create", FJsonDoc{{"values", {{"name", "R-3"}, {"partner_id", Ada}, {"line_ids", J(R"([[0, 0, {"name": "Sofa", "price": 390}], [0, 0, {"name": "Rug", "price": 20}]])")}}}}).Body["id"].get<st_id>();
		Over = Post(Orders + "/call/confirm", FJsonDoc{{"ids", IdList({Lined})}});
		CHECK(Over.Status == 422 && Has(Over.Error(), "order R-3 is over the customer's credit limit"));
		CHECK(Post(Orders + "/unlink", FJsonDoc{{"ids", IdList({Lined})}}).Status == 200);
		Got = Post(Orders + "/search", FJsonDoc{{"domain", FJsonDoc::array({FJsonDoc::array({"partner_id", "=", Ada})})}, {"fields", {"state"}}}).Body["records"];
		CHECK(Got == FJsonDoc::array({FJsonDoc{{"id", Order}, {"state", "sale"}}, FJsonDoc{{"id", Big}, {"state", "draft"}}}));
		CHECK(Post(Partners + "/call/greeting", FJsonDoc{{"ids", IdList({Ada})}}).Body["result"] == "Hello Ada *member* [credit 400]"); // three apps, one method

		// A form that is still being filled in saves nothing and uses nothing up: the next record gets the next
		// id, the next order the next number, and what an app does when a record is saved has not happened.
		const st_id Before = Make(Partners, {{"name", "Before"}, {"email", "b@example.com"}});
		for (int Turn = 0; Turn < 5; ++Turn)
		{
			CHECK(Post(Partners + "/onchange", FJsonDoc{{"values", {{"name", "Typing"}}}, {"field", "name"}}).Status == 200);
			CHECK(Post(Partners + "/onchange", FJsonDoc{{"id", Ada}, {"values", {{"name", "Ada L."}}}, {"field", "name"}}).Status == 200);
		}
		CHECK_EQ(Make(Partners, {{"name", "After"}, {"email", "a@example.com"}}), Before + 1);
		const st_id First = Make(Orders, {{"partner_id", Ada}});
		const FRemote Typed = Post(Orders + "/onchange", FJsonDoc{{"values", {{"name", "New"}, {"partner_id", Ada}}}, {"field", "partner_id"}});
		CHECK(Typed.Status == 200 && Typed.Body["value"]["partner_email"] == "ada@example.com" && !Typed.Body["value"].contains("name"));
		const st_id Second = Make(Orders, {{"partner_id", Ada}});
		CHECK_EQ(Second, First + 1);
		Got = Post(Orders + "/read", FJsonDoc{{"ids", IdList({First, Second})}, {"fields", {"name"}}}).Body["records"];
		CHECK(Got[0]["name"] == "S00001" && Got[1]["name"] == "S00002");
		CHECK(Post(Partners + "/read", FJsonDoc{{"ids", IdList({Ada})}, {"fields", {"name"}}}).Body["records"][0]["name"] == "Ada");

		CHECK(Post(Orders + "/search", J(R"({"domain": [["line_ids.price", ">", 100]]})")).Body["ids"] == IdList({Order}));
		CHECK(Post(Partners + "/search", J(R"({"domain": [["revenue", ">=", 340]]})")).Body["ids"] == IdList({Ada}));
		FRemote Set = Post(Orders + "/write", FJsonDoc{{"ids", IdList({Order})}, {"values", {{"total_amount", 1}}}});
		CHECK_EQ(Set.Status, 422);
		CHECK(Has(Set.Error(), "cannot be set directly"));
		FRemote Choice = Post(Orders + "/write", FJsonDoc{{"ids", IdList({Order})}, {"values", {{"state", "nope"}}}});
		CHECK_EQ(Choice.Status, 422);
		CHECK(Has(Choice.Error(), "does not have the choice 'nope'"));
		CHECK_EQ(Post(Partners + "/unlink", FJsonDoc{{"ids", IdList({Ada})}}).Status, 422); // she has orders
		CHECK(Post(Partners + "/search", J(R"({"domain": [["name", "=", "Ada"]]})")).Body["ids"] == IdList({Ada}));

		const FRemote Described = Get(Orders);
		FJsonDoc Fields = FJsonDoc::object();
		for (const FJsonDoc& Item : Described.Body["fields"])
		{
			Fields[Item["name"].get<std::string>()] = Item;
		}
		CHECK(Fields["total_amount"]["computed"] == true && Fields["total_amount"]["stored"] == true && Fields["total_amount"]["readonly"] == true);
		CHECK(Fields["total_amount"]["depends"] == J(R"(["line_ids.price"])"));
		CHECK(Fields["partner_email"]["related"] == "partner_id.email" && Fields["partner_email"]["searchable"] == false);
		CHECK(Fields["state"]["selection"] == J(R"([{"value": "draft", "label": "Draft"}, {"value": "sale", "label": "Confirmed"}])"));
		CHECK(Fields["partner_id"]["on_delete"] == "restrict" && Fields["partner_id"]["model"] == "res.partner");

		const st_id Card = Make("/api/models/loyalty.card", {{"name", "Nia"}, {"points", 7}, {"email", "nia@example.com"}});
		Got = Post("/api/models/loyalty.card/read", FJsonDoc{{"ids", IdList({Card})}, {"fields", {"label", "name", "partner_id"}}}).Body["records"][0];
		CHECK(Got["label"] == "Nia (7)" && Got["name"] == "Nia" && Got["partner_id"]["name"] == "Nia");
	});

	Run("remote: JSON-RPC 2.0, one call or a batch in one request", [&]
	{
		CHECK(Fresh({"tremote"}));
		auto Rpc = [&](const FJsonDoc& Body)
		{ return Remote("POST", "/api/rpc", Body); };
		FRemote One = Rpc(J(R"({"jsonrpc": "2.0", "id": 1, "method": "t.note.create", "params": {"values": {"name": "a", "points": 1}}})"));
		CHECK_EQ(One.Status, 200);
		CHECK(One.Body["jsonrpc"] == "2.0" && One.Body["id"] == 1 && !One.Body.contains("error"));
		const st_id Created = One.Body["result"]["id"].get<st_id>();

		FJsonDoc Calls = J(R"([
            {"jsonrpc": "2.0", "id": "x", "method": "t.note.create", "params": {"values": {"name": "b"}}},
            {"jsonrpc": "2.0", "id": 2, "method": "t.note.create", "params": {"values": {"points": 5}}},
            {"jsonrpc": "2.0", "method": "t.note.create", "params": {"values": {"name": "quiet"}}},
            {"jsonrpc": "2.0", "id": 3, "method": "t.note.search", "params": {"fields": ["name"]}},
            {"jsonrpc": "2.0", "id": 4, "method": "t.nothing.read", "params": {"ids": [1]}},
            {"jsonrpc": "2.0", "id": 5, "method": "t.note.t_add", "params": {"ids": [1], "args": ["x"]}},
            {"id": 6, "method": "t.note.search"},
            7,
            {"jsonrpc": "2.0", "id": 8, "method": "t.note.t_add", "params": {"ids": [1], "args": [4]}},
            {"jsonrpc": "2.0", "id": 9, "method": "models"},
            {"jsonrpc": "2.0", "id": 10, "method": "t.note.search", "params": [1]}
        ])");
		Calls[5]["params"]["ids"] = IdList({Created});
		Calls[8]["params"]["ids"] = IdList({Created});
		FRemote Batch = Rpc(Calls);
		CHECK_EQ(Batch.Status, 200);
		CHECK(Batch.Body.is_array() && Batch.Body.size() == 10); // the call without an id gets no answer
		const FJsonDoc& Item = Batch.Body;
		CHECK(Item[0]["id"] == "x" && Item[0]["result"]["id"].is_number());
		CHECK(Item[1]["id"] == 2 && Item[1]["error"]["code"] == -32000 && !Item[1].contains("result")); // refused by the model; the rest goes on
		FStrings Names;
		for (const FJsonDoc& Rec : Item[2]["result"]["records"])
		{
			Names.push_back(Rec["name"]);
		}
		CHECK_EQ(Names, (FStrings{"a", "b", "quiet"})); // calls run in the order given, each kept as it finishes
		CHECK(Item[3]["id"] == 4 && Item[3]["error"]["code"] == -32601);
		CHECK(Item[4]["id"] == 5 && Item[4]["error"]["code"] == -32602);
		CHECK(Item[5]["id"] == 6 && Item[5]["error"]["code"] == -32600);
		CHECK(Item[6]["id"].is_null() && Item[6]["error"]["code"] == -32600);
		CHECK(Item[7]["id"] == 8 && Item[7]["result"]["result"] == 5);
		CHECK(Item[8]["result"].is_array());
		CHECK(Item[9]["error"]["code"] == -32602);

		const Server::FReply Quiet = Asked("POST", "/api/rpc", R"({"jsonrpc": "2.0", "method": "t.note.search"})");
		CHECK_EQ(Quiet.Status, 204);
		CHECK(Quiet.Body.empty());
		CHECK(FJsonDoc::parse(Asked("POST", "/api/rpc", "{oops").Body)["error"]["code"] == -32700);
		CHECK(Rpc(J("[]")).Body["error"]["code"] == -32600);
		CHECK(Rpc(J(R"({"jsonrpc": "2.0", "id": 1, "method": "model", "params": {"model": "t.note"}})")).Body["result"]["model"] == "t.note");
		CHECK(Rpc(J(R"({"jsonrpc": "2.0", "id": 1, "method": "nothing"})")).Body["error"]["code"] == -32601);
	});

	Run("remote: an all-or-nothing batch is one transaction", [&]
	{
		CHECK(Fresh({"tremote"}));
		auto Atomic = [&](const FJsonDoc& Body)
		{ return Remote("POST", "/api/rpc/atomic", Body); };
		FRemote Bad = Atomic(J(R"([
            {"jsonrpc": "2.0", "id": 1, "method": "t.note.create", "params": {"values": {"name": "a"}}},
            {"jsonrpc": "2.0", "id": 2, "method": "t.note.create", "params": {"values": {"points": 5}}},
            {"jsonrpc": "2.0", "id": 3, "method": "t.note.create", "params": {"values": {"name": "c"}}}
        ])"));
		CHECK(Bad.Body[0]["error"]["code"] == -32002 && Has(Bad.Body[0]["error"]["message"], "not kept: call 2"));
		CHECK(Bad.Body[1]["error"]["code"] == -32000);
		CHECK(Bad.Body[2]["error"]["code"] == -32002 && Has(Bad.Body[2]["error"]["message"], "not run: call 2"));
		CHECK(AllIds() == FJsonDoc::array());

		FRemote Good = Atomic(J(R"([
            {"jsonrpc": "2.0", "id": 1, "method": "t.note.create", "params": {"values": {"name": "a", "points": 1}}},
            {"jsonrpc": "2.0", "id": 2, "method": "t.note.create", "params": {"values": {"name": "b", "points": 2}}},
            {"jsonrpc": "2.0", "id": 3, "method": "t.note.search", "params": {"domain": [["points", ">", 0]], "fields": ["name"]}}
        ])"));
		CHECK(Good.Body[0]["result"]["id"].is_number() && Good.Body[1]["result"]["id"].is_number());
		CHECK(Good.Body[2]["result"]["ids"].size() == 2); // a later call sees what the earlier ones did
		CHECK(AllIds().size() == 2);
	});

	Run("remote: over HTTP, only this computer and its own pages may ask", [&]
	{
		CHECK(Fresh({"tremote"}));
		std::string Err;
		{
			Server::FServer Elsewhere;
			CHECK(!Elsewhere.Start("0.0.0.0", 0, Err)); // anyone on the network could reach it
			CHECK(Has(Err, "no encrypted connections"));
		}
		Server::FServer Server;
		CHECK(Server.Start("127.0.0.1", 0, Err));
		const int Port = Server.Port();
		CHECK(Port > 0);
		auto Ask = [&](const char* Method, const std::string& Path, const std::string& Body = "", const Server::FHeaders& Headers = {},
		               const std::string& Type = "application/json")
		{
			return Server::Request("127.0.0.1", Port, Method, Path, Body, AdminHeaders(Headers), Type);
		};
		const std::string Create = Notes + "/create", One = R"({"values": {"name": "over the wire"}})";

		Server::FReply Info = Ask("GET", "/api");
		CHECK_EQ(Info.Status, 200);
		CHECK(FJsonDoc::parse(Info.Body)["name"] == "strata");
		CHECK_EQ(Ask("POST", Create, One).Status, 200);
		CHECK_EQ(Ask("GET", "/favicon.ico").Status, 404);
		CHECK(FJsonDoc::parse(Ask("GET", "/favicon.ico").Body)["error"]["message"].is_string());

		// What a page of another website can make a browser send is refused.
		CHECK_EQ(Ask("POST", Create, One, {}, "text/plain").Status, 415);
		CHECK_EQ(Ask("POST", Create, One, {{"Origin", "http://evil.example"}}).Status, 403);
		CHECK_EQ(Ask("POST", Create, One, {{"Origin", "http://localhost.evil.example"}}).Status, 403);
		CHECK_EQ(Ask("GET", "/api", "", {{"Host", "evil.example"}}).Status, 403);
		// A page served from this computer (the web client while it is being developed) may ask.
		Server::FReply Local = Ask("GET", "/api", "", {{"Origin", "http://localhost:5173"}});
		CHECK_EQ(Local.Status, 200);
		CHECK_EQ(Local.Header("Access-Control-Allow-Origin"), std::string("http://localhost:5173"));
		Server::FReply Pre = Ask("OPTIONS", Create, "", {{"Origin", "http://localhost:5173"}, {"Access-Control-Request-Method", "POST"}});
		CHECK_EQ(Pre.Status, 204);
		CHECK(Has(Pre.Header("Access-Control-Allow-Methods"), "POST"));
		CHECK(AllIds().size() == 1);

		// A batch is one request on the wire.
		Server::FReply Batch = Ask("POST", "/api/rpc", R"([{"jsonrpc": "2.0", "id": 1, "method": "t.note.create", "params": {"values": {"name": "x"}}},
                                                         {"jsonrpc": "2.0", "id": 2, "method": "t.note.create", "params": {"values": {"name": "y"}}}])");
		CHECK_EQ(Batch.Status, 200);
		CHECK(FJsonDoc::parse(Batch.Body).size() == 2);

		// Many requests at once: each has its own environment, connection and transaction.
		std::atomic<int> Ok{0};
		std::vector<std::thread> Threads;
		for (int ThreadIndex = 0; ThreadIndex < 8; ++ThreadIndex)
		{
			Threads.emplace_back([&]
			{
				for (int Index = 0; Index < 20; ++Index)
				{
					if (Server::Request("127.0.0.1", Port, "POST", Create, One, GAdmin).Status == 200)
					{
						++Ok;
					}
				}
			});
		}
		for (auto& Worker : Threads)
		{
			Worker.join();
		}
		CHECK_EQ(Ok.load(), 160);
		CHECK(AllIds().size() == 163);

		Server.Stop();
		CHECK_EQ(Ask("GET", "/api").Status, 0); // nobody is listening any more
	});
}

static void ClientPagesTest()
{
	Run("the web client's pages are served next to /api", [&]
	{
		namespace fs = std::filesystem;
		const fs::path Folder = fs::temp_directory_path() / "strata_client_pages_test";
		fs::remove_all(Folder);
		fs::create_directories(Folder / "assets");
		std::string Err;
		{
			Server::FServer Empty;
			CHECK(!Empty.ServeClient(Folder.string(), Err) && Has(Err, "there is no index.html in"));
		}
		std::ofstream(Folder / "index.html") << "<!doctype html><title>Strata</title><script src=\"/assets/app.js\"></script>";
		std::ofstream(Folder / "assets" / "app.js") << "console.log('strata')";
		Server::FServer Server;
		CHECK(Server.ServeClient(Folder.string(), Err));
		CHECK(Server.Start("127.0.0.1", 0, Err));
		const Server::FReply Page = Server::Request("127.0.0.1", Server.Port(), "GET", "/");
		CHECK(Page.Status == 200 && Has(Page.Body, "<title>Strata</title>") && Has(Page.Header("Content-Type"), "text/html"));
		CHECK_EQ(Page.Header("Cache-Control"), std::string("no-cache")); // a client built again is seen at once
		// What the browser is told it may do with the pages: only this server's own scripts, no other site's frame.
		CHECK(Has(Page.Header("Content-Security-Policy"), "script-src 'self';") && Has(Page.Header("Content-Security-Policy"), "frame-ancestors 'none'"));
		CHECK(Page.Header("X-Frame-Options") == "DENY" && Page.Header("X-Content-Type-Options") == "nosniff");
		const Server::FReply Script = Server::Request("127.0.0.1", Server.Port(), "GET", "/assets/app.js");
		CHECK(Script.Status == 200 && Script.Body == "console.log('strata')" && Script.Header("Cache-Control").empty());
		const Server::FReply Info = Server::Request("127.0.0.1", Server.Port(), "GET", "/api", "", AdminHeaders());
		CHECK(Info.Status == 200 && Has(Info.Body, "\"interface\""));
		CHECK(Info.Header("X-Content-Type-Options") == "nosniff" && Info.Header("Cache-Control") == "no-store");
		CHECK_EQ(Server::Request("127.0.0.1", Server.Port(), "GET", "/nothing.txt").Status, 404);
		CHECK(!Server.ServeClient(Folder.string(), Err) && Has(Err, "before the server starts"));
		Server.Stop();
		fs::remove_all(Folder);
	});
}

static const FArea GArea("remote", {&AppTremote}, []
{
	RemoteTests();
	ClientPagesTest();
});
