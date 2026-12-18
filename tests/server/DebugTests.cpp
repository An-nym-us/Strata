// Debug mode's questions to the server: a screen's technical facts for Settings alone, a record's data with one's own rights.
#include "worlds/LoginWorld.h"

using namespace Strata;

static const FArea GArea("debug mode", {}, []
{
	Run("debug: a screen's views, rights and rules are for Settings, with the views that change it and the app of each", []
	{
		const FLoginWorld World;
		const Server::FHeaders Root = LogIn("admin", AdminPw), Sal = LogIn("sal", SalPw), Nia = LogIn("nia", NiaPw);
		const FJsonDoc Form{{"model", "sale.order"}, {"view_type", "form"}};
		CHECK_EQ(AskAs(Sal, "POST", "/api/debug/screen", Form).Status, 403);
		CHECK_EQ(AskAs(Nia, "POST", "/api/debug/screen", Form).Status, 403);
		st_id FormView = 0, OtherView = 0, Action = 0;
		AsSystem([&](FEnv& Env)
		{
			FormView = Base::Search(Env["ir.ui.view"], FDomain{{"model", ST_EQ, "sale.order"}, {"type", ST_EQ, "form"}, {"inherit_id", ST_EQ, false}}.Limit(1)).Id();
			OtherView = Base::Search(Env["ir.ui.view"], FDomain{{"model", ST_EQ, "res.partner"}}.Limit(1)).Id();
			Action = Base::Search(Env["ir.actions.act_window"], FDomain{{"res_model", ST_EQ, "sale.order"}}.Limit(1)).Id();
			const st_id Made = Base::Create(Env["ir.ui.view"], Env.Vals({{"name", "made on the screen"}, {"model", "sale.order"}, {"inherit_id", FValue::Ref(FormView)}, {"arch", "<field name=\"name\" position=\"attributes\"><attribute name=\"string\">Number</attribute></field>"}})).Id();
			Base::Create(Env["ir.ui.view"], Env.Vals({{"name", "changing what was made"}, {"model", "sale.order"}, {"inherit_id", FValue::Ref(Made)}, {"arch", "<field name=\"name\" position=\"attributes\"><attribute name=\"string\">Order number</attribute></field>"}}));
			Env.Commit();
		});
		const FRemote Got = AskAs(Root, "POST", "/api/debug/screen", FJsonDoc{{"model", "sale.order"}, {"view_type", "form"}, {"view_id", FormView}, {"action_id", Action}});
		CHECK_EQ(Got.Status, 200);
		const FJsonDoc& View = Got.Body["view"];
		CHECK(View["id"] == FormView && View["arch"].get<std::string>().find("<form") != std::string::npos);
		CHECK(View["arch"].get<std::string>().find("Number") == std::string::npos);
		bool bMadeHere = false;
		for (const FJsonDoc& One : View["inherited"])
		{
			bMadeHere = bMadeHere || (One["name"] == "made on the screen" && One["app"] == "" && One["arch"].get<std::string>().find("Number") != std::string::npos);
		}
		CHECK(bMadeHere && View["inherited"].size() >= 2 && View["inherited"].back()["name"] == "changing what was made"); // a view that changes a changing one too
		CHECK(!View["name"].get<std::string>().empty() && View["combined"].get<std::string>().find("Order number") != std::string::npos);
		CHECK(Got.Body["search"]["combined"].get<std::string>().find("<search") != std::string::npos && !Got.Body["search"].contains("inherited"));
		CHECK(Action == 0 || Got.Body["action"]["res_model"] == "sale.order");
		bool bSalesmen = false;
		for (const FJsonDoc& Row : Got.Body["access"])
		{
			bSalesmen = bSalesmen || (Row["name"] == "sale.order salesman" && Row["group"] == "User: Own Documents Only" && Row["read"] == true && Row["unlink"] == false);
		}
		CHECK(bSalesmen);
		bool bRuleOfARole = false;
		for (const FJsonDoc& Rule : Got.Body["rules"])
		{
			bRuleOfARole = bRuleOfARole || (!Rule["groups"].empty() && Rule["groups"][0].is_string() && !Rule["domain"].get<std::string>().empty());
		}
		CHECK(bRuleOfARole);
		const FRemote Made = AskAs(Root, "POST", "/api/debug/screen", FJsonDoc{{"model", "sale.order.line"}, {"view_type", "form"}});
		CHECK(Made.Status == 200 && Made.Body["view"]["id"].is_null() && Has(Made.Body["view"]["combined"].get<std::string>(), "<form")); // made from the fields: nothing written
		const FRemote List = AskAs(Root, "POST", "/api/debug/screen", FJsonDoc{{"model", "sale.order"}, {"view_type", "list"}});
		CHECK(List.Status == 200 && List.Body["action"].is_null());
		CHECK(Has(AskAs(Root, "POST", "/api/debug/screen", FJsonDoc{{"model", "sale.order"}}).Error(), "are texts"));
		CHECK(Has(AskAs(Root, "POST", "/api/debug/screen", FJsonDoc{{"view_type", "form"}}).Error(), "are texts"));
		CHECK(Has(AskAs(Root, "POST", "/api/debug/screen", FJsonDoc{{"model", 1}, {"view_type", "form"}}).Error(), "are texts"));
		CHECK(Has(AskAs(Root, "POST", "/api/debug/screen", FJsonDoc{{"model", "sale.order"}, {"view_type", 1}}).Error(), "are texts"));
		CHECK(Has(AskAs(Root, "POST", "/api/debug/screen", FJsonDoc{{"model", "sale.order"}, {"view_type", "form"}, {"view_id", "1"}}).Error(), "whole number"));
		// What is asked wrongly is refused, and only by POST at the two paths.
		for (const FJsonDoc& Wrong : {FJsonDoc{{"model", "sale.order"}, {"view_type", "form"}, {"view_id", OtherView}}, FJsonDoc{{"model", "sale.order"}},
		                              FJsonDoc{{"model", "sale.order"}, {"view_type", "form"}, {"view_id", 0}}, FJsonDoc{{"model", "sale.order"}, {"view_type", "form"}, {"what", 1}}})
		{
			CHECK_EQ(AskAs(Root, "POST", "/api/debug/screen", Wrong).Status, 400);
		}
		CHECK_EQ(AskAs(Root, "POST", "/api/debug/screen", FJsonDoc{{"model", "no.such"}, {"view_type", "form"}}).Status, 404);
		CHECK_EQ(AskAs(Root, "GET", "/api/debug/screen").Status, 405);
		CHECK_EQ(AskAs(Root, "POST", "/api/debug/other", FJsonDoc::object()).Status, 404);
		CHECK_EQ(AskAs(Root, "POST", "/api/debug/screen/more", Form).Status, 404);
		CHECK(Has(AskAs(Root, "POST", "/api/debug", Form).Error(), "debug mode asks"));
	});

	Run("debug: a record's data is read with the person's own rights, and its external id is for Settings alone", []
	{
		const FLoginWorld World;
		const Server::FHeaders Root = LogIn("admin", AdminPw), Sal = LogIn("sal", SalPw);
		const FRemote Own = AskAs(Sal, "POST", "/api/debug/record", FJsonDoc{{"model", "sale.order"}, {"id", World.Own}});
		CHECK_EQ(Own.Status, 200);
		CHECK(Own.Body["id"] == World.Own && Own.Body["external_id"].is_null() && Own.Body["create_uid"]["name"] == "System" && Own.Body["write_date"].is_string());
		const FJsonDoc Read = On(Sal, "sale.order", "read", FJsonDoc{{"ids", {World.Own}}}).Body["records"][0];
		CHECK(Own.Body["values"]["name"] == "O-own" && Own.Body["values"].size() + 5 == Read.size()); // all she reads but the five above
		// One she may not read answers as one that is not there.
		const bool bSeesOther = !On(Sal, "sale.order", "search", FJsonDoc{{"domain", {{"id", "=", World.Other}}}}).Body["ids"].empty();
		CHECK_EQ(AskAs(Sal, "POST", "/api/debug/record", FJsonDoc{{"model", "sale.order"}, {"id", World.Other}}).Status, bSeesOther ? 200 : 404);
		CHECK_EQ(AskAs(Sal, "POST", "/api/debug/record", FJsonDoc{{"model", "sale.order"}, {"id", World.Other + 100000}}).Status, 404);
		CHECK(AskAs(Root, "POST", "/api/debug/record", FJsonDoc{{"model", "res.company"}, {"id", World.Company}}).Body["external_id"] == "base.main_company");
		const FRemote Theirs = AskAs(Sal, "POST", "/api/debug/record", FJsonDoc{{"model", "res.company"}, {"id", World.Company}});
		CHECK(Theirs.Status == 200 && Theirs.Body["external_id"].is_null()); // the administrators' to read
		CHECK(Has(AskAs(Sal, "POST", "/api/debug/record", FJsonDoc{{"id", World.Own}}).Error(), "is a text"));
		CHECK(Has(AskAs(Sal, "POST", "/api/debug/record", FJsonDoc{{"model", 2}, {"id", World.Own}}).Error(), "is a text"));
		CHECK(Has(AskAs(Sal, "POST", "/api/debug/record", FJsonDoc{{"model", "sale.order"}}).Error(), "whole number"));
		for (const FJsonDoc& Wrong : {FJsonDoc{{"model", "sale.order"}, {"id", 0}}, FJsonDoc{{"model", "sale.order"}, {"id", "1"}}, FJsonDoc{{"model", "sale.order"}},
		                              FJsonDoc{{"id", World.Own}}, FJsonDoc{{"model", "sale.order"}, {"id", World.Own}, {"fields", {"name"}}}})
		{
			CHECK_EQ(AskAs(Sal, "POST", "/api/debug/record", Wrong).Status, 400);
		}
	});
	Run("debug: Settings change a view, which is kept only when it is checked as at install, and see the screen it makes", []
	{
		const FLoginWorld World;
		const Server::FHeaders Root = LogIn("admin", AdminPw), Sal = LogIn("sal", SalPw), Nia = LogIn("nia", NiaPw);
		st_id Changing = 0;
		const std::string Kept = "<field name=\"name\" position=\"attributes\"><attribute name=\"string\">Number</attribute></field>";
		AsSystem([&](FEnv& Env)
		{
			const st_id FormView = Base::Search(Env["ir.ui.view"], FDomain{{"model", ST_EQ, "sale.order"}, {"type", ST_EQ, "form"}, {"inherit_id", ST_EQ, false}}.Limit(1)).Id();
			Changing = Base::Create(Env["ir.ui.view"], Env.Vals({{"name", "made on the screen"}, {"model", "sale.order"}, {"inherit_id", FValue::Ref(FormView)}, {"arch", Kept}})).Id();
			Env.Commit();
		});
		const auto ArchNow = [&]
		{
			std::string Arch;
			AsSystem([&](FEnv& Env)
			{ Arch = std::string(Env["ir.ui.view"].Browse({Changing}).Get("arch_db").AsStr()); });
			return Arch;
		};
		const std::string Better = "<field name=\"name\" position=\"attributes\"><attribute name=\"string\">Order reference</attribute></field>";
		CHECK_EQ(AskAs(Sal, "POST", "/api/debug/view", FJsonDoc{{"id", Changing}, {"arch", Better}}).Status, 403);
		CHECK_EQ(AskAs(Nia, "POST", "/api/debug/view", FJsonDoc{{"id", Changing}, {"arch", Better}}).Status, 403);
		const FRemote Broken = AskAs(Root, "POST", "/api/debug/view", FJsonDoc{{"id", Changing}, {"arch", "<field name=\"name\" position=\"attributes\">\n\n<attribute name=\"string\">Number</field>"}});
		CHECK(Broken.Status == 422 && Broken.Body["error"]["line"] == 3 && Has(Broken.Error(), "not well-formed"));
		const FRemote NoField = AskAs(Root, "POST", "/api/debug/view", FJsonDoc{{"id", Changing}, {"arch", "<field name=\"name\" position=\"after\"><field name=\"no_such_field\"/></field>"}});
		CHECK(NoField.Status == 422 && Has(NoField.Error(), "no_such_field") && !NoField.Body["error"].contains("line"));
		const FRemote NoPlace = AskAs(Root, "POST", "/api/debug/view", FJsonDoc{{"id", Changing}, {"arch", "<field name=\"no_such_place\" position=\"after\"><field name=\"name\"/></field>"}});
		CHECK_EQ(NoPlace.Status, 422);
		CHECK_EQ(ArchNow(), Kept); // none of them was kept
		const FRemote Saved = AskAs(Root, "POST", "/api/debug/view", FJsonDoc{{"id", Changing}, {"arch", Better}});
		CHECK(Saved.Status == 200 && Saved.Body["id"] == Changing);
		CHECK(Has(Saved.Body["combined"].get<std::string>(), "<form") && Has(Saved.Body["combined"].get<std::string>(), "Order reference")); // the whole screen
		CHECK_EQ(ArchNow(), Better);
		CHECK(Has(AskAs(Root, "POST", "/api/debug/view", FJsonDoc{{"arch", Better}}).Error(), "whole number"));
		CHECK(Has(AskAs(Root, "POST", "/api/debug/view", FJsonDoc{{"id", Changing}}).Error(), "whole XML"));
		CHECK(Has(AskAs(Root, "POST", "/api/debug/view", FJsonDoc{{"id", Changing}, {"arch", 5}}).Error(), "whole XML"));
		CHECK_EQ(AskAs(Root, "POST", "/api/debug/view", FJsonDoc{{"id", Changing}, {"arch", Better}, {"more", 1}}).Status, 400);
		CHECK_EQ(AskAs(Root, "POST", "/api/debug/view", FJsonDoc{{"id", Changing + 100000}, {"arch", Better}}).Status, 404);
	});
});
