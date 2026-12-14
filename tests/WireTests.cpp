// What a logged-in user cannot do, reach or learn of over the wire.
#include "LoginWorld.h"

using namespace Strata;

static void WireTests()
{
	Run("logins: over the wire a user cannot raise themselves, say they are someone else, link to or learn of hidden records, or reach a secret field (A6, A7, B8, B9, B18)", [&]
	{
		FLoginWorld World;
		const Server::FHeaders Sal = LogIn("sal", SalPw), Nia = LogIn("nia", NiaPw), Eva = LogIn("eva", EvaPw), Admin = LogIn("admin", AdminPw);
		CHECK(!Sal.empty() && !Nia.empty() && !Eva.empty() && !Admin.empty());
		st_id System = 0;
		AsSystem([&](FEnv& Env)
		{ System = Env.Ref("base.group_system").Id(); });

		// A6: no way up.
		CHECK_EQ(On(Sal, "res.users", "write", ParseJsonWithIds(R"({"ids": [#], "values": {"group_ids": {"add": [#]}}})", {World.Sal, System})).Status, 400); // roles are not his to read: for him the field is not there
		CHECK_EQ(On(Sal, "res.users", "write", ParseJsonWithIds(R"({"ids": [#], "values": {"password": "mine now, all of it"}})", {World.Sal})).Status, 400);
		CHECK_EQ(On(Admin, "res.users", "write", ParseJsonWithIds(R"({"ids": [#], "values": {"password": "admin says so"}})", {World.Sal})).Status, 400); // not by this road, for anyone
		CHECK_EQ(On(Sal, "res.groups", "create", ParseJson(R"({"values": {"name": "Mine"}})")).Status, 404);
		CHECK_EQ(On(Sal, "ir.model.access", "create", ParseJson(R"({"values": {"name": "mine"}})")).Status, 404);
		CHECK_EQ(On(Sal, "ir.rule", "write", ParseJson(R"({"ids": [1], "values": {"name": "mine"}})")).Status, 404);
		CHECK(Has(On(Admin, "ir.rule", "write", ParseJson(R"({"ids": [1], "values": {"name": "mine"}})")).Error(), "declared by apps")); // nobody's to change
		CHECK_EQ(On(Sal, "ir.config_parameter", "search").Status, 404);
		CHECK_EQ(On(Sal, "res.users.session", "search").Status, 404);
		CHECK_EQ(On(Sal, "res.users.apikeys", "create", ParseJsonWithIds(R"({"values": {"name": "k", "user_id": #, "index": "01234567"}})", {World.Sal})).Status, 404);
		CHECK(!LogIn("sal", SalPw).empty()); // and the password is what it was

		// A7: a request works for the user who is logged in, in a company of theirs.
		for (const char* Forged : {R"({"context": {"uid": 1}})", R"({"context": {"su": true}})", R"({"context": {"superuser": true}})", R"({"context": {"tracking_disable": true}})", R"({"context": {"company_id": 99999}})"})
		{
			CHECK_EQ(On(Sal, "sale.order", "search", ParseJson(Forged)).Status, 403);
		}
		CHECK_EQ(On(Sal, "sale.order", "search", ParseJsonWithIds(R"({"context": {"company_id": #}})", {World.Company})).Status, 200);
		CHECK(AskAs(Sal, "POST", "/api/rpc", ParseJson(R"({"jsonrpc": "2.0", "id": 1, "method": "sale.order.search", "params": {"context": {"uid": 1}}})")).Body.contains("error"));

		// Reading: sal's own order, and sam's reads as one that is not there.
		const FRemote Mine = On(Sal, "sale.order", "search_read", ParseJson(R"({"fields": ["name", "user_id"]})"));
		CHECK(Mine.Status == 200 && Mine.Body["ids"] == IdList({World.Own}) && Mine.Body["records"][0]["user_id"]["name"] == "sal");
		const FRemote Theirs = On(Sal, "sale.order", "read", ParseJsonWithIds(R"({"ids": [#]})", {World.Other}));
		const FRemote Nothing = On(Sal, "sale.order", "read", ParseJson(R"({"ids": [987654]})"));
		CHECK(Theirs.Status == 403 && Nothing.Status == 403 && Has(Theirs.Error(), "does not exist, or you may not") && Has(Nothing.Error(), "does not exist, or you may not"));

		// B8: a link is no way to a hidden record, and tells nothing about it.
		const FRemote Hidden = On(Sal, "sale.order.line", "create", ParseJsonWithIds(R"({"values": {"name": "l", "order_id": #, "price": 1.0}})", {World.Other}));
		const FRemote Missing = On(Sal, "sale.order.line", "create", ParseJson(R"({"values": {"name": "l", "order_id": 987654, "price": 1.0}})"));
		CHECK(Hidden.Status == 403 && Missing.Status == 403 && Has(Hidden.Error(), "does not exist, or you may not") && Has(Missing.Error(), "does not exist, or you may not"));
		CHECK_EQ(On(Sal, "sale.order.line", "write", ParseJsonWithIds(R"({"ids": [#], "values": {"order_id": #}})", {World.OwnLine, World.Other})).Status, 403);
		CHECK_EQ(On(Sal, "sale.order.line", "write", ParseJsonWithIds(R"({"ids": [#], "values": {"order_id": {"id": #, "name": "x"}}})", {World.OwnLine, World.Other})).Status, 403);
		for (const char* Lines : {R"([[4, #]])", R"([[6, 0, [#]]])", R"({"add": [#]})", R"([#])", R"([[1, #, {"price": 1.0}]])", R"([[2, #]])"})
		{
			const std::string Body = std::string(R"({"ids": [#], "values": {"line_ids": )") + Lines + "}}";
			CHECK_EQ(On(Sal, "sale.order", "write", ParseJsonWithIds(Body.c_str(), {World.Own, World.OtherLine})).Status, 403);
		}
		CHECK_EQ(On(Sal, "sale.order", "onchange", ParseJsonWithIds(R"({"id": #, "values": {"partner_id": #}})", {World.Own, World.Partner})).Status, 200);
		CHECK_EQ(On(Sal, "sale.order", "onchange", ParseJsonWithIds(R"({"values": {"line_ids": [[4, #]]}})", {World.OtherLine})).Status, 403);
		for (const st_id Line : {World.OtherLine, st_id(987654)})
		{ // a form is filled in from what is in its lines: a hidden one would be in its total. It reads as one that is not there
			for (const std::string& Lines : {R"([[1, #, {"order_id": )" + std::to_string(World.Own) + "}]]", std::string("[[1, #, {}]]"), std::string("[[2, #]]"), std::string("[[3, #]]")})
			{
				const FRemote Answer = On(Sal, "sale.order", "onchange", ParseJsonWithIds((R"({"id": #, "values": {"line_ids": )" + Lines + "}}").c_str(), {World.Own, Line}));
				CHECK(Answer.Status == 403 && Has(Answer.Error(), "does not exist, or you may not") && !Has(Answer.Body.dump(), "777"));
			}
		}
		CHECK_EQ(On(Sal, "sale.order", "onchange", ParseJsonWithIds(R"({"id": #, "values": {"line_ids": [[1, #, {"price": 2.0}]]}})", {World.Own, World.OwnLine})).Status, 200);
		AsSystem([&](FEnv& Env) { // nothing of sam's moved or went
			const FRecordset Line = Env["sale.order.line"].Browse({World.OtherLine}).Exists();
			CHECK(!Line.IsEmpty() && Line.Related("order_id").Id() == World.Other && Line.Get("price").AsFloat() == 777.25);
		});
		CHECK_EQ(On(Sal, "sale.order.line", "create", ParseJsonWithIds(R"({"values": {"name": "l", "order_id": #, "price": 1.0}})", {World.Own})).Status, 200);

		// B9: an onchange is for someone who could save the form. Looking is not enough: sal may read the
		// company and not change it; lok may read a confirmed order of theirs and not change it.
		st_id Kept = 0;
		AsSystem([&](FEnv& Env)
		{
			const st_id Locked = Base::Create(Env["res.groups"], Env.Vals({{"name", "Locked"}, {"forbid_rule_ids", FValue::Ids({Env.Ref("sale.sale_order_confirmed").Id()})}})).Id();
			const st_id Lok = Base::Create(Env["res.users"], Env.Vals({{"name", "lok"},
			                                                           {"login", "lok"},
			                                                           {"password", "lok's own password"},
			                                                           {"group_ids", FValue::Ids({Env.Ref("sale.group_sale_salesman").Id(), Locked})},
			                                                           {"company_id", FValue::Ref(World.Company)},
			                                                           {"company_ids", FValue::Ids({World.Company})}}))
			                      .Id();
			Kept = Base::Create(Env["sale.order"], Env.Vals({{"name", "O-kept"}, {"partner_id", FValue::Ref(World.Partner)}, {"user_id", FValue::Ref(Lok)}, {"company_id", FValue::Ref(World.Company)}, {"state", "sale"}})).Id();
			Env.Commit();
		});
		const Server::FHeaders Lok = LogIn("lok", "lok's own password");
		CHECK_EQ(On(Sal, "res.company", "read", ParseJsonWithIds(R"({"ids": [#], "fields": ["name"]})", {World.Company})).Status, 200);
		CHECK_EQ(On(Sal, "res.company", "onchange", ParseJsonWithIds(R"({"id": #, "values": {}})", {World.Company})).Status, 403);
		CHECK_EQ(On(Lok, "sale.order", "read", ParseJsonWithIds(R"({"ids": [#], "fields": ["name"]})", {Kept})).Status, 200);
		CHECK_EQ(On(Lok, "sale.order", "onchange", ParseJsonWithIds(R"({"id": #, "values": {}})", {Kept})).Status, 403);
		CHECK_EQ(On(Sal, "sale.order", "onchange", ParseJsonWithIds(R"({"id": #, "values": {}})", {World.Other})).Status, 403);
		CHECK_EQ(On(Sal, "sale.order", "onchange", ParseJsonWithIds(R"({"id": #, "values": {}})", {World.Own})).Status, 200);
		CHECK_EQ(On(Nia, "sale.order", "onchange", ParseJson(R"({"values": {}})")).Status, 404);

		// What the framework read with everything in reach is not handed on: in one transaction, a
		// change that makes the customer's total be worked out again from every order, then sam's order.
		const FRemote Batch = AskAs(Sal, "POST", "/api/rpc/atomic",
		                            ParseJsonWithIds(R"([{"jsonrpc": "2.0", "id": 1, "method": "sale.order.line.write", "params": {"ids": [#], "values": {"price": 11.0}}},
		                                   {"jsonrpc": "2.0", "id": 2, "method": "res.partner.read", "params": {"ids": [#], "fields": ["revenue"]}},
		                                   {"jsonrpc": "2.0", "id": 3, "method": "sale.order.read", "params": {"ids": [#], "fields": ["total_amount"]}}])",
		                                             {World.OwnLine, World.Partner, World.Other}));
		CHECK(Batch.Body.is_array() && Batch.Body.size() == 3 && Batch.Body[2].contains("error"));
		CHECK(!Has(Batch.Body.dump(), "777.25"));

		// B18: a secret field is never sent, searched by, sorted by, grouped by, or described. Not for the
		// administrator either. Each request is answered exactly as for a field that does not exist.
		for (const Server::FHeaders* Who : {&Sal, &Eva, &Admin})
		{
			const auto Twin = [&](const char* Model, const char* Action, const char* Body)
			{ return SameAnswer(*Who, "POST", std::string("/api/models/") + Model + "/" + Action, Body, "password", "passwerd", {World.Sal}); };
			CHECK_EQ(Twin("res.users", "read", R"({"ids": [#], "fields": ["@"]})"), 400);
			CHECK_EQ(Twin("res.users", "search", R"({"domain": [["@", "like", "$"]]})"), 400);
			CHECK_EQ(Twin("res.users", "search", R"({"order": "@"})"), 422);
			CHECK_EQ(Twin("res.users", "search_read", R"({"fields": ["login", "@"]})"), 400);
			CHECK_EQ(Twin("res.users", "read_group", R"({"groupby": ["@"], "aggregates": ["__count"]})"), 422);
			CHECK_EQ(Twin("res.users", "write", R"({"ids": [#], "values": {"@": "a new one, long enough"}})"), 400);
			{
				const int Through = Twin("sale.order", "search", R"({"domain": [["user_id.@", "like", "$"]]})");
				CHECK(Through == 400 || Through == 404); // 404 for whoever has no right on orders at all
			}
		}
		{ // the core refuses the same, whatever road a search takes
			auto Handle = Host::NewEnvAs(World.Sal);
			FEnv Env(Handle.get());
			const FRecordset All = Env["res.users"];
			CHECK_ERROR("model 'res.users' has no field 'password'", Base::Search(All, FDomain{{"password", ST_LIKE, "$"}}));
			CHECK_ERROR("model 'res.users' has no field 'password'", Base::Search(Env["sale.order"], FDomain{{"user_id.password", ST_LIKE, "$"}}));
			CHECK_ERROR("model 'res.users' has no field 'password' to order by", Base::Search(All, FDomain().OrderBy("password")));
			CHECK_ERROR("model 'res.users' has no field 'password'", All.ReadGroup(FDomain(), {"password"}, {"__count"}));
			CHECK(!Base::Search(All.Sudo(), FDomain{{"password", ST_LIKE, "$argon2id$"}}).IsEmpty()); // the framework's own lookups go on
		}
		const FRemote Users = On(Admin, "res.users", "search_read");
		CHECK_EQ(Users.Error(), std::string());
		CHECK(Users.Status == 200 && Users.Body["records"].size() >= 5);
		CHECK(!Has(Users.Body.dump(), "argon2") && !Has(Users.Body.dump(), "\"password\"") && Has(Users.Body.dump(), "\"login\""));
		const FRemote One = On(Admin, "res.users", "read", ParseJsonWithIds(R"({"ids": [#]})", {World.Sal})); // every field: every one that may be sent
		CHECK(One.Status == 200 && One.Body["records"].size() == 1 && One.Body["records"][0]["login"] == "sal");
		CHECK(!Has(One.Body.dump(), "argon2") && !Has(One.Body.dump(), "\"password\""));
		const FRemote Described = On(Admin, "res.users", "fields_get");
		CHECK(Described.Status == 200 && !Has(Described.Body.dump(), "\"password\"") && Has(Described.Body.dump(), "\"login\""));
		CHECK(!Has(AskAs(Admin, "GET", "/api/models/res.users").Body.dump(), "\"password\""));
		const FRemote Sessions = On(Admin, "res.users.session", "search_read");
		CHECK_EQ(Sessions.Error(), std::string());
		CHECK(Sessions.Status == 200 && Sessions.Body["records"].size() >= 4 && !Has(Sessions.Body.dump(), "token_hash"));
		CHECK_EQ(On(Admin, "res.users.session", "search", ParseJson(R"({"domain": [["token_hash", "like", "a"]]})")).Status, 400);
		CHECK_EQ(On(Admin, "res.users.apikeys", "search", ParseJson(R"({"domain": [["key", "like", "$"]]})")).Status, 400);
		CHECK_EQ(On(Admin, "res.users", "default_get").Status, 200);

		// Screens are for whoever may read the model.
		const FRemote Views = On(Sal, "sale.order", "get_views");
		CHECK(Views.Status == 200 && Views.Body["views"].contains("form"));
		CHECK_EQ(AskAs(Sal, "GET", "/api/menus").Status, 200);
		CHECK_EQ(On(Nia, "sale.order", "get_views").Status, 404);
		CHECK_EQ(On(Sal, "ir.ui.view", "search").Status, 404);

		// A first password is given by someone who manages users, who gives their own again.
		const char* Give = "/api/session/password/give";
		CHECK_EQ(AskAs(Sal, "POST", Give, ParseJsonWithIds(R"({"id": #, "new": "sam's first password", "password": "sal's own password"})", {World.Sam})).Status, 403);
		CHECK_EQ(AskAs(Eva, "POST", Give, ParseJsonWithIds(R"({"id": #, "new": "sam's first password", "password": "not eva's"})", {World.Sam})).Status, 422);
		CHECK_EQ(AskAs(Eva, "POST", Give, ParseJsonWithIds(R"({"id": #, "new": "short", "password": "eva's own password"})", {World.Sam})).Status, 422);
		CHECK_EQ(AskAs(Eva, "POST", Give, ParseJson(R"({"id": 1, "new": "for the system itself", "password": "eva's own password"})")).Status, 422);
		CHECK_EQ(AskAs(Eva, "POST", Give, ParseJsonWithIds(R"({"id": #, "new": "sam's first password", "password": "eva's own password"})", {World.Sam})).Status, 200);
		const Server::FReply Sam = In("sam", "sam's first password");
		CHECK(Sam.Status == 200 && FJsonDoc::parse(Sam.Body)["must_change_password"] == true);
		CHECK_EQ(AskAs(With(CookieSet(Sam, "session_id")), "GET", "/api").Status, 403);
	});

	Run("hidden: what is not there for a user is answered as what does not exist: models, menus, actions, fields and views (H1, H2, H3)", [&]
	{
		FLoginWorld World;
		const Server::FHeaders Sal = LogIn("sal", SalPw), Nia = LogIn("nia", NiaPw), Eva = LogIn("eva", EvaPw), Admin = LogIn("admin", AdminPw);
		const auto Names = [](const FJsonDoc& List, const char* Key = "name")
		{
			std::set<std::string> Out;
			for (const FJsonDoc& One : List)
			{
				Out.insert(One.value(Key, std::string()));
			}
			return Out;
		};
		const auto ModelsOf = [&](const Server::FHeaders& Who)
		{ return Names(AskAs(Who, "GET", "/api/models").Body, "model"); };
		const auto On1 = [](const char* Action)
		{ return std::string("/api/models/@/") + Action; };

		// H2, models. Nia holds no role: orders are not there for her. Sal sells: settings are not there for him.
		for (const char* Action : {"search", "read", "search_read", "get_views", "onchange", "create", "fields_get"})
		{
			CHECK_EQ(SameAnswer(Nia, "POST", On1(Action), "{}", "sale.order", "sale.ordex"), 404);
			CHECK_EQ(SameAnswer(Sal, "POST", On1(Action), "{}", "ir.config_parameter", "ir.config_paramete"), 404);
		}
		CHECK_EQ(SameAnswer(Nia, "GET", "/api/models/@", "", "sale.order", "sale.ordex"), 404);
		// The tables that say what exists and who may use it are not an ordinary user's to read.
		for (const char* Table : {"ir.model", "ir.model.access", "ir.rule", "res.groups", "ir.ui.menu", "ir.actions.act_window", "ir.ui.view", "ir.model.data"})
		{
			CHECK_EQ(SameAnswer(Sal, "POST", On1("search_read"), "{}", Table, "no.such.table"), 404);
		}
		CHECK_EQ(On(Eva, "res.groups", "search").Status, 200); // whoever manages users reads roles
		CHECK(ModelsOf(Sal).count("sale.order") && !ModelsOf(Sal).count("ir.config_parameter") && !ModelsOf(Sal).count("ir.model") && !ModelsOf(Sal).count("res.groups"));
		CHECK(!ModelsOf(Nia).count("sale.order") && !ModelsOf(Eva).count("sale.order") && ModelsOf(Eva).count("res.groups"));
		CHECK(ModelsOf(Admin).count("ir.config_parameter") && ModelsOf(Admin).count("sale.order"));
		// Allowed something on a model, a user is told plainly what they may not do with it: nothing is given away.
		const FRemote NoDelete = On(Sal, "sale.order", "unlink", ParseJsonWithIds(R"({"ids": [#]})", {World.Own}));
		CHECK(NoDelete.Status == 403 && Has(NoDelete.Error(), "you may not unlink"));

		// Which apps there are is the administrators' to know: the list, the names in the server's card, and which app gave a field or a method.
		CHECK_EQ(SameAnswer(Sal, "GET", "/api/@", "", "apps", "appz"), 404);
		CHECK_EQ(AskAs(Admin, "GET", "/api/apps").Status, 200);
		CHECK_EQ(AskAs(Sal, "POST", "/api/apps", ParseJson(R"({"context": {"lang": "fr"}})")).Status, 404);
		const auto SaleSays = [](const FJsonDoc& Apps)
		{
			const auto Found = std::find_if(Apps.begin(), Apps.end(), [](const FJsonDoc& App)
			{ return App["name"] == "sale"; });
			return Found == Apps.end() ? std::string() : (*Found)["summary"].get<std::string>();
		};
		CHECK_EQ(SaleSays(AskAs(Admin, "GET", "/api/apps").Body), std::string("Sales orders and customer credit"));
		CHECK_EQ(SaleSays(AskAs(Admin, "POST", "/api/apps", ParseJson(R"({"context": {"lang": "fr"}})")).Body), std::string("Commandes clients et crédit client"));
		CHECK_EQ(SaleSays(AskAs(Admin, "POST", "/api/apps/look", ParseJson(R"({"context": {"lang": "fr"}})")).Body["apps"]), std::string("Commandes clients et crédit client"));
		CHECK(!AskAs(Sal, "GET", "/api").Body.contains("installed") && AskAs(Sal, "GET", "/api").Body.contains("languages") && AskAs(Admin, "GET", "/api").Body.contains("installed"));
		CHECK(!Has(AskAs(Sal, "GET", "/api/models/res.partner").Body.dump(), "\"apps\"") && Has(AskAs(Admin, "GET", "/api/models/res.partner").Body.dump(), "\"apps\""));
		CHECK(!Has(AskAs(Sal, "GET", "/api/nowhere").Error(), "apps"));

		// What a user may do with a model comes with its screens, so that a client shows no button the server would refuse.
		const auto May = [&](const Server::FHeaders& Who, const char* Model)
		{ return On(Who, Model, "get_views", ParseJson(R"({"views": [[null, "list"]]})")).Body["may"].dump(); };
		CHECK_EQ(May(Eva, "res.currency"), std::string(R"({"create":false,"unlink":false,"write":false})")); // she reads currencies, no more
		CHECK_EQ(May(Eva, "res.partner"), std::string(R"({"create":true,"unlink":true,"write":true})"));     // Access Rights is built on Contact Creation
		CHECK_EQ(May(Sal, "res.partner"), std::string(R"({"create":true,"unlink":false,"write":true})"));
		CHECK_EQ(May(Sal, "sale.order"), std::string(R"({"create":true,"unlink":false,"write":true})")); // deleting orders is the sales administrator's
		CHECK_EQ(May(Admin, "sale.order"), std::string(R"({"create":true,"unlink":true,"write":true})"));
		CHECK_EQ(AskAs(Sal, "GET", "/api/models/sale.order").Body["may"].dump(), May(Sal, "sale.order"));

		// H1, menus: only what a user's roles are given, and only what opens something they may read.
		const auto MenusOf = [&](const Server::FHeaders& Who)
		{ return AskAs(Who, "GET", "/api/menus").Body; };
		const auto Under = [&](const FJsonDoc& Menus, const char* Root)
		{
			for (const FJsonDoc& One : Menus)
			{
				if (One["name"] == Root)
				{
					return Names(One["children"]);
				}
			}
			return std::set<std::string>{"(no such menu)"};
		};
		CHECK(Names(MenusOf(Sal)) == (std::set<std::string>{"Contacts", "Sales"}));
		CHECK(Under(MenusOf(Sal), "Contacts") == (std::set<std::string>{"Contacts"})); // Configuration is the administrators'
		CHECK(Under(MenusOf(Sal), "Sales") == (std::set<std::string>{"Orders", "Customers"}));
		CHECK(Names(MenusOf(Eva)) == (std::set<std::string>{"Contacts", "Settings"})); // reads contacts, manages users, sells nothing
		CHECK(Under(MenusOf(Eva), "Settings") == (std::set<std::string>{"Users", "Roles", "Companies"}));
		CHECK(MenusOf(Nia).is_array() && MenusOf(Nia).empty());
		CHECK(Under(MenusOf(Admin), "Contacts") == (std::set<std::string>{"Contacts", "Configuration"}));
		CHECK(!Has(MenusOf(Sal).dump(), "group")); // which roles a menu is for is not sent
		// A window action that opens what a user may not read is answered as one that does not exist.
		st_id Orders = 0, Customers = 0;
		AsSystem([&](FEnv& Env)
		{
			Orders = Env.Ref("sale.action_orders").Id();
			Customers = Env.Ref("contacts.action_partners").Id();
		});
		CHECK_EQ(SameAnswer(Eva, "GET", "/api/actions/@", "", std::to_string(Orders), "987654"), 404);
		CHECK_EQ(SameAnswer(Nia, "GET", "/api/actions/@", "", std::to_string(Customers), "987654"), 404);
		CHECK_EQ(AskAs(Sal, "GET", "/api/actions/" + std::to_string(Orders)).Status, 200);
		CHECK_EQ(AskAs(Eva, "GET", "/api/actions/" + std::to_string(Customers)).Status, 200);

		// H3, fields. A customer's revenue is for the sales roles; the list of a customer's orders is for whoever may read orders.
		// Eva is let write contacts for this, so that nothing but the field stands between her and the answer.
		const auto Holds = [&](const char* Role, uint32_t How)
		{
			AsSystem([&](FEnv& Env)
			{
				const st_id Id = Env.Ref(Role).Id();
				Base::Write(Env["res.users"].Browse({World.Eva}), Env.Vals({{"group_ids", FValue::Ids(&Id, 1, How)}}));
				Env.Commit();
			});
		};
		Holds("base.group_partner_manager", ST_IDS_ADD);
		const auto Kept = [&](const char* Action, const char* Body, int Status)
		{ CHECK_EQ(SameAnswer(Eva, "POST", std::string("/api/models/res.partner/") + Action, Body, "revenue", "revenux", {World.Partner}), Status); };
		Kept("read", R"({"ids": [#], "fields": ["name", "@"]})", 400);
		Kept("search", R"({"domain": [["@", ">", 0]]})", 400);
		Kept("search", R"({"order": "@ desc"})", 422);
		Kept("search_read", R"({"fields": ["@"]})", 400);
		Kept("read_group", R"({"groupby": ["@"], "aggregates": ["__count"]})", 422);
		Kept("read_group", R"({"groupby": [], "aggregates": ["@:sum"]})", 422);
		Kept("write", R"({"ids": [#], "values": {"@": 5}})", 400);
		Kept("create", R"({"values": {"name": "New", "@": 5}})", 400);
		Kept("onchange", R"({"values": {"name": "x"}, "field": "@"})", 400);
		CHECK_EQ(SameAnswer(Eva, "POST", "/api/models/res.partner/search", R"({"domain": [["@.name", "=", "O-own"]]})", "order_ids", "order_idx"), 400);
		const auto FieldsOf = [&](const Server::FHeaders& Who)
		{ return Names(AskAs(Who, "GET", "/api/models/res.partner").Body["fields"]); };
		CHECK(FieldsOf(Sal).count("revenue") && FieldsOf(Sal).count("order_ids") && FieldsOf(Admin).count("revenue"));
		CHECK(!FieldsOf(Eva).count("revenue") && !FieldsOf(Eva).count("order_ids") && FieldsOf(Eva).count("name"));
		const FRemote Hers = On(Eva, "res.partner", "search_read", ParseJsonWithIds(R"({"domain": [["id", "=", #]]})", {World.Partner}));
		const FRemote His = On(Sal, "res.partner", "search_read", ParseJsonWithIds(R"({"domain": [["id", "=", #]]})", {World.Partner}));
		CHECK(Hers.Status == 200 && Hers.Body["records"].size() == 1 && Hers.Body["records"][0].contains("name"));
		CHECK(!Hers.Body["records"][0].contains("revenue") && !Hers.Body["records"][0].contains("order_ids"));
		CHECK(His.Status == 200 && His.Body["records"].size() == 1 && His.Body["records"][0].contains("revenue") && His.Body["records"][0].contains("order_ids"));
		// The screens: the field, its label and the page kept for the sales roles are gone, and nothing says they were there.
		const auto Screen = [&](const Server::FHeaders& Who, const char* Type = "form")
		{
			const FRemote Got = On(Who, "res.partner", "get_views", ParseJson((std::string(R"({"views": [[null, ")") + Type + R"("]]})").c_str()));
			CHECK_EQ(Got.Error(), std::string());
			return Got.Status == 200 ? Got.Body.dump() : std::string();
		};
		const std::string HerScreen = Screen(Eva), HisScreen = Screen(Sal);
		// The page of orders is marked for no role: it goes because the list in it is not there for her, and nothing is left in it.
		CHECK(!Has(HerScreen, "revenue") && !Has(HerScreen, "order_ids") && !Has(HerScreen, "Orders") && !Has(HerScreen, "groups") && Has(HerScreen, "credit_limit"));
		CHECK(Has(HisScreen, "revenue") && Has(HisScreen, "order_ids") && Has(HisScreen, "Orders") && !Has(HisScreen, "groups=") && !Has(HisScreen, "group_sale"));
		// The list's credit limit is a field she has, in a column marked for the sales roles: the column goes, the field stays hers.
		const auto ListArch = [&](const Server::FHeaders& Who)
		{
			const FRemote Got = On(Who, "res.partner", "get_views", ParseJson(R"({"views": [[null, "list"]]})"));
			return Got.Status == 200 ? Got.Body["views"]["list"]["arch"].get<std::string>() : std::string("(refused)");
		};
		CHECK(!Has(ListArch(Eva), "credit_limit") && Has(ListArch(Eva), "name") && !Has(ListArch(Eva), "groups") && FieldsOf(Eva).count("credit_limit"));
		CHECK(Has(ListArch(Sal), "credit_limit") && !Has(ListArch(Sal), "groups"));
		// What a method gives back leaves the kept fields out too: the defaults of a new contact.
		const FRemote HerNew = On(Eva, "res.partner", "default_get"), HisNew = On(Sal, "res.partner", "default_get");
		CHECK(HerNew.Status == 200 && HerNew.Body["values"].contains("type") && !HerNew.Body["values"].contains("t_remark"));
		CHECK(HisNew.Status == 200 && HisNew.Body["values"].value("t_remark", std::string()) == "in house");
		// A field that reads a kept field through a link is kept for the same roles.
		CHECK(FieldsOf(Sal).count("t_parent_remark") && FieldsOf(Sal).count("t_remark") && !FieldsOf(Eva).count("t_parent_remark") && !FieldsOf(Eva).count("t_remark"));
		CHECK_EQ(SameAnswer(Eva, "POST", "/api/models/res.partner/read", R"({"ids": [#], "fields": ["@"]})", "t_parent_remark", "t_parent_remarx", {World.Partner}), 400);
		// A role named with "!" keeps a field from its holders (Odoo's groups="a,!b"): everyone but the
		// salespeople, the salespeople but no sales administrator; a role nobody holds keeps it from nobody.
		CHECK(FieldsOf(Eva).count("t_house") && !FieldsOf(Sal).count("t_house") && !FieldsOf(Admin).count("t_house"));
		CHECK(FieldsOf(Sal).count("t_floor") && !FieldsOf(Eva).count("t_floor") && !FieldsOf(Admin).count("t_floor"));
		CHECK(FieldsOf(Eva).count("t_open") && FieldsOf(Sal).count("t_open") && FieldsOf(Admin).count("t_open"));
		CHECK_EQ(SameAnswer(Sal, "POST", "/api/models/res.partner/read", R"({"ids": [#], "fields": ["@"]})", "t_house", "t_housx", {World.Partner}), 400);
		{ // A condition that names such a field reads as one nobody knows; a filter by it is gone.
			st_id Form = 0, Search = 0;
			AsSystem([&](FEnv& Env)
			{
				const auto MakeScreen = [&](const char* Type, const char* Arch)
				{ return Base::Create(Env["ir.ui.view"], Env.Vals({{"name", "conditions"}, {"model", "res.partner"}, {"type", Type}, {"priority", 99}, {"arch_db", Arch}})).Id(); };
				Form = MakeScreen("form", R"(<form readonly="revenue"><separator string="revenue" invisible="t_remark"/><field name="credit_limit" context="{'group_by': 'revenue'}"/><field name="name" invisible="not revenue and name != 'revenue'" readonly="5 &gt;revenue" domain="[('id', '=', revenue)]"/><field name="child_ids"><list decoration-danger="parent.revenue or parent.name or revenue"><field name="name" required="parent.revenue"/></list></field></form>)");
				Search = MakeScreen("search", R"(<search><filter name="a" domain="[('revenue', '>', 5)]"/><filter name="b" domain="[ ('order_ids.name', '=', 'x')]"/><filter name="c" context="{'group_by': 'revenue:month'}"/><filter name="g" context='{"group_by": ["revenue"]}'/><filter name="d" domain="[('name', '=', 'revenue')]"/><filter name="e" domain="["/><filter name="f" domain="'"/></search>)");
				Env.Commit();
			});
			const auto Arch = [&](const Server::FHeaders& Who, const char* Type, st_id View)
			{ return On(Who, "res.partner", "get_views", ParseJsonWithIds((std::string(R"({"views": [[#, ")") + Type + R"("]]})").c_str(), {View})).Body["views"][Type]["arch"].get<std::string>(); };
			const std::string Hers2 = Arch(Eva, "form", Form), Hers3 = Arch(Eva, "search", Search), His3 = Arch(Sal, "search", Search);
			CHECK(Has(Hers2, "<form readonly=\"None\">") && Has(Hers2, "invisible=\"not None and name != 'revenue'\"") && Has(Hers2, "readonly=\"5 >None\"") && Has(Hers2, "domain=\"[('id', '=', None)]\""));
			CHECK(Has(Hers2, "decoration-danger=\"None or parent.name or None\"") && Has(Hers2, "required=\"None\"") && Has(Arch(Sal, "form", Form), "invisible=\"not revenue and name != 'revenue'\""));
			CHECK(Has(Hers2, "string=\"revenue\" invisible=\"None\"") && Has(Hers2, "name=\"credit_limit\"")); // a word to read is no name of a field, and only a filter goes
			for (const char* Name : {"a", "b", "c", "g"})
			{
				const std::string Named = std::string("name=\"") + Name + "\"";
				CHECK(!Has(Hers3, Named.c_str()) && Has(His3, Named.c_str()));
			}
			CHECK(Has(Hers3, "name=\"d\"") && Has(Hers3, "name=\"e\"") && Has(Hers3, "name=\"f\""));
		}
		{ // The same in a screen, and a part with an empty list is for nobody.
			FJsonDoc Values = {{"name", "t.partner.roles"}, {"model", "res.partner"}, {"type", "form"}, {"priority", 99}};
			// What holds things on a screen goes with the last thing in it; one that was empty from the start stays, and so does what is no holder.
			const char* Screens = "res.partner";
			st_id Held = 0;
			AsSystem([&](FEnv& Env)
			{
				Held = Base::Create(Env["ir.ui.view"], Env.Vals({{"name", "holders"}, {"model", Screens}, {"type", "form"}, {"priority", 99}, {"arch_db", R"(<form><group><field name="revenue"/></group><notebook><page><field name="revenue"/></page></notebook><app><block><setting><field name="revenue"/></setting></block></app><div><field name="revenue"/></div><group/><page/><field name="name"/></form>)"}})).Id();
				Env.Commit();
			});
			CHECK_EQ(On(Eva, Screens, "get_views", ParseJsonWithIds(R"({"views": [[#, "form"]]})", {Held})).Body["views"]["form"]["arch"].get<std::string>(), std::string(R"(<form><div/><group/><page/><field name="name"/></form>)"));
			Values["arch"] = R"(<form><field name="name"/><separator string="NotSales" groups="!sale.group_sale_salesman"/><separator string="SalesNotBoss" groups="sale.group_sale_salesman,!sale.group_sale_manager"/><separator string="NobodyAtAll" groups=""/><separator string="Everyone"/></form>)";
			const FRemote Made = On(Admin, "ir.ui.view", "create", FJsonDoc{{"values", Values}});
			CHECK_EQ(Made.Error(), std::string());
			const st_id View = Made.Status == 200 ? Made.Body.value("id", st_id(0)) : 0;
			const auto Parts = [&](const Server::FHeaders& Who)
			{
				const FRemote Got = On(Who, "res.partner", "get_views", ParseJsonWithIds(R"({"views": [[#, "form"]]})", {View}));
				const std::string Arch = Got.Status == 200 ? Got.Body["views"]["form"]["arch"].get<std::string>() : std::string("(refused)");
				std::string Seen;
				for (const char* Part : {"NotSales", "SalesNotBoss", "NobodyAtAll", "Everyone", "groups"})
				{
					Seen += Has(Arch, Part) ? std::string(Part) + " " : std::string();
				}
				return Seen;
			};
			CHECK_EQ(Parts(Eva), std::string("NotSales Everyone "));
			CHECK_EQ(Parts(Sal), std::string("SalesNotBoss Everyone "));
			CHECK_EQ(Parts(Admin), std::string("Everyone "));
			CHECK_EQ(On(Admin, "ir.ui.view", "unlink", ParseJsonWithIds(R"({"ids": [#]})", {View})).Error(), std::string());
		}
		// The server says which links the person may open: a salesperson a customer's company, nobody a model kept from them.
		const auto Opens = [&](const Server::FHeaders& Who, const char* Model, const char* Field)
		{
			const FRemote Got = AskAs(Who, "GET", (std::string("/api/models/") + Model).c_str());
			for (const FJsonDoc& One : Got.Status == 200 ? Got.Body["fields"] : FJsonDoc::array())
			{
				if (One.value("name", std::string()) == Field)
				{
					return One.value("open", false);
				}
			}
			return false;
		};
		CHECK(Opens(Sal, "sale.order", "partner_id") && Opens(Admin, "sale.order", "partner_id") && Opens(Eva, "res.partner", "parent_id"));
		CHECK(!Opens(Sal, "sale.order", "line_ids") && !Opens(Sal, "res.partner", "order_ids") && !Opens(Sal, "res.partner", "name"));
		CHECK(FieldsOf(Sal).count("t_job") && !Opens(Sal, "res.partner", "t_job") && !Opens(Eva, "res.partner", "t_job") && Opens(Admin, "res.partner", "t_job"));
		// The core holds the same line for code that searches as the user, and none for the system.
		{
			auto Handle = Host::NewEnvAs(World.Eva);
			FEnv Env(Handle.get());
			const FRecordset Partners = Env["res.partner"];
			CHECK_ERROR("model 'res.partner' has no field 'revenue'", Base::Search(Partners, FDomain{{"revenue", ST_GT, 0.0}}));
			CHECK_ERROR("model 'res.partner' has no field 'revenue' to order by", Base::Search(Partners, FDomain().OrderBy("revenue")));
			CHECK_ERROR("model 'res.partner' has no field 'revenue'", Partners.ReadGroup(FDomain(), {"revenue"}, {"__count"}));
			CHECK(Base::Search(Partners.Sudo(), FDomain{{"revenue", ST_GE, 0.0}}).Num() >= 1);
		}

		// A role given or taken away shows at the very next request.
		Holds("sale.group_sale_salesman", ST_IDS_ADD);
		CHECK(FieldsOf(Eva).count("revenue") && Names(MenusOf(Eva)).count("Sales") && Has(Screen(Eva), "revenue"));
		CHECK_EQ(AskAs(Eva, "GET", "/api/actions/" + std::to_string(Orders)).Status, 200);
		Holds("sale.group_sale_salesman", ST_IDS_REMOVE);
		CHECK(!FieldsOf(Eva).count("revenue") && !Names(MenusOf(Eva)).count("Sales") && !Has(Screen(Eva), "revenue"));
	});
}

static const FArea GArea("wire", {}, []
{
	WireTests();
});
