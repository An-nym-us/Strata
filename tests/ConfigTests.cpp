// The settings apps declare: whose value holds (a company's own, its parent company's, the one
// everyone starts with, a user's own), who may read and change them, secrets, the Odoo key a
// setting takes over, what an upgrade and an uninstall leave, and the switch that stands for a role.
#include "LoginWorld.h"

#include <regex>

using namespace Strata;

static TMethod<bool(FVals)> SaveSettings{"set_values"};

// A setting declared as a member of a class, with the options of one.
struct FTConf : TModel<FTConf>
{
	static constexpr auto _inherit = "res.config.settings";

	FInteger Later = Integer("t_later").Default(1).Replaces("tconf.later");
	FChar Each = Char("t_each").ForDatabase(false);
};

// Settings of every kind, a role-kept one, a contact field kept for multi-company, and a contact
// field that has the name of a setting.
STRATA_STATIC_APP(AppTconf, "tconf", "1.0", "sale")
{
	App.Register<FTConf>();
	App.Extend("res.config.settings")
		.Field("t_flag", Boolean().Label("Flag"))
		.Field("t_note", Text().Label("Note").Secret())
		.Field("t_limit", Integer().Label("Limit").Default(5))
		.Field("t_title", Char().Label("Title"))
		.Field("t_token", Char().Label("Token").Secret())
		.Field("t_site", Char().Label("Site").ForDatabase().Replaces("web.base.url"))
		.Field("t_rate", Float().Label("Rate").Default(0.5).Replaces("tconf.rate"))
		.Field("t_partner", Many2one("res.partner").Label("Partner"))
		.Field("t_mode", Selection({{"a", "A"}, {"b", "B"}}).Label("Mode").Default("a").Required())
		.Field("t_kept", Char().Label("Kept").Groups("sale.group_sale_manager"));
	App.Extend("res.users.settings").Field("t_rows", Integer().Label("Rows").Default(80));
	App.Extend("res.partner").Field("t_where", Char().Groups("base.group_multi_company")).Field("t_title", Char());
}

// Declarations that cannot be kept; each fails its install.
STRATA_STATIC_APP(AppTconfbad1, "tconfbad1", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_many", Many2many("res.partner"));
}
STRATA_STATIC_APP(AppTconfbad2, "tconfbad2", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_pass", Char().Secret().Default("letmein"));
}
STRATA_STATIC_APP(AppTconfbad3, "tconfbad3", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_must", Integer().Required());
}
STRATA_STATIC_APP(AppTconfbad4, "tconfbad4", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_flag", Boolean().ImpliedGroup("base.group_no_such"));
}
STRATA_STATIC_APP(AppTconfbad5, "tconfbad5", "1.0", "")
{
	App.Extend("res.users.settings").Field("t_all", Char().ForDatabase());
}
STRATA_STATIC_APP(AppTconfbad6, "tconfbad6", "1.0", "")
{
	App.Extend("res.partner").Field("t_stray", Char().ForDatabase());
}
STRATA_STATIC_APP(AppTconfbad7, "tconfbad7", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_one", Char().Replaces("t.same")).Field("t_two", Char().Replaces("t.same"));
}
STRATA_STATIC_APP(AppTconfbad8, "tconfbad8", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_twice", Char());
	App.Extend("res.users.settings").Field("t_twice", Char());
}
STRATA_STATIC_APP(AppTconfbad9, "tconfbad9", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_again", Boolean().ForDatabase().ImpliedGroup("base.group_multi_company"));
}
STRATA_STATIC_APP(AppTconfbad10, "tconfbad10", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_secret_number", Integer().Secret());
}
STRATA_STATIC_APP(AppTconfbad11, "tconfbad11", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_who", Many2one("res.partner").Default(1));
}

STRATA_STATIC_APP(AppTconfbad12, "tconfbad12", "1.0", "")
{
	App.Extend("res.partner").Field("t_stray", Char().Replaces("t.stray"));
}
STRATA_STATIC_APP(AppTconfbad13, "tconfbad13", "1.0", "")
{
	App.Extend("res.partner").Field("t_stray", Boolean().ImpliedGroup("base.group_no_such"));
}
STRATA_STATIC_APP(AppTconfbad14, "tconfbad14", "1.0", "")
{
	TMethod<void()> Sum{"t_sum_up"};
	Sum.Bind();
	App.Extend("res.config.settings").Field("t_sum", Integer().Compute(Sum).Depends({"t_part"})).Field("t_part", Integer()).Method(Sum, [](TCall<void()>&) {});
}
STRATA_STATIC_APP(AppTconfbad15, "tconfbad15", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_when", Integer().DefaultFrom("_default_when"));
}
STRATA_STATIC_APP(AppTconfbad16, "tconfbad16", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_screen", Many2one("res.users.settings"));
}
STRATA_STATIC_APP(AppTconfbad17, "tconfbad17", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_word", Char().ForDatabase().ImpliedGroup("base.group_no_such"));
}
STRATA_STATIC_APP(AppTconfbad18, "tconfbad18", "1.0", "")
{
	App.Extend("res.config.settings").Field("t_flag", Boolean().ForDatabase().ImpliedGroup("no_app_named"));
}

// The login world with the settings app, two more companies (one a branch of the other) the
// administrator works in, and an administrator of settings who works in the first company only.
// Multi-company is on, unless the test is about the switch itself.
struct FConfWorld : FLoginWorld
{
	st_id Beta = 0, North = 0, Sys = 0, AdminId = 0;
	Server::FHeaders Admin, Sal, Eva, Nia, SysIn;

	explicit FConfWorld(bool bMulti = true)
	{
		std::string Why;
		if (!Install({"tconf"}, &Why))
		{
			throw FError("tconf could not be installed: " + Why);
		}
		AsSystem([&](FEnv& Env)
		{
			const FValue Money = Env.Ref("base.main_company").Get("currency_id");
			Beta = Base::Create(Env["res.company"], Env.Vals({{"name", "Beta"}, {"currency_id", Money}})).Id();
			North = Base::Create(Env["res.company"], Env.Vals({{"name", "Beta North"}, {"currency_id", Money}, {"parent_id", FValue::Ref(Beta)}})).Id();
			AdminId = Env.Ref("base.user_admin").Id();
			Base::Write(Env.Ref("base.user_admin"), Env.Vals({{"company_ids", FValue::Ids({Company, Beta, North})}}));
			Sys = Base::Create(Env["res.users"], Env.Vals({{"name", "sys"}, {"login", "sys"}, {"password", "sys's own password"}, {"group_ids", FValue::Ids({Env.Ref("base.group_system").Id()})}, {"company_id", FValue::Ref(Company)}, {"company_ids", FValue::Ids({Company})}})).Id();
			Env.Commit();
		});
		MultiCompany(bMulti);
		Admin = LogIn("admin", AdminPw);
		Sal = LogIn("sal", SalPw);
		Eva = LogIn("eva", EvaPw);
		Nia = LogIn("nia", NiaPw);
		SysIn = LogIn("sys", "sys's own password");
	}
	// What the settings screen is given, as that person working in that company.
	FRemote Shown(const Server::FHeaders& Who, st_id In = 0, const char* Model = "res.config.settings") const
	{
		return On(Who, Model, "default_get", In ? FJsonDoc{{"context", {{"allowed_company_ids", IdList({In})}}}} : FJsonDoc::object());
	}
	// The screen's Save.
	FRemote Save(const Server::FHeaders& Who, const FJsonDoc& Values, st_id In = 0, const char* Model = "res.config.settings") const
	{
		FJsonDoc Body{{"args", FJsonDoc::array({Values})}};
		if (In)
		{
			Body["context"] = {{"allowed_company_ids", IdList({In})}};
		}
		return On(Who, Model, "call/set_values", Body);
	}
	// A setting as code reads it for that company (0: none), as the system. Not for texts: the
	// environment that holds them ends here.
	static FValue Read(const char* Key, st_id In)
	{
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const auto Scope = Env.WithCompany(In ? Env["res.company"].Browse({In}) : Env["res.company"]);
		return Env.Setting(Key);
	}
	// The same, for a setting that is a text ("-" for none).
	static std::string Text(const char* Key, st_id In)
	{
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		const auto Scope = Env.WithCompany(In ? Env["res.company"].Browse({In}) : Env["res.company"]);
		const FValue Value = Env.Setting(Key);
		return Value.IsNull() ? std::string("-") : std::string(Value.AsStr());
	}
	// The rows of ir.setting for a key, as "scope=value" in the order of their scope.
	static FStrings Rows(const char* Key)
	{
		FStrings Out;
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Found = Base::Search(Env["ir.setting"], FDomain{{"key", ST_EQ, Key}});
			for (uint32_t Index = 0; Index < Found.Num(); ++Index)
			{
				const FValue Value = Found[Index].Get("value");
				Out.push_back(std::string(Found[Index].Get("scope").AsStr()) + "=" + (Value.IsNull() ? std::string("-") : std::string(Value.AsStr())));
			}
		});
		return Sorted(Out);
	}
};

static void ConfigTests()
{
	Run("settings: a company's value is its own, a branch without one uses its parent's, the rest start with the default, and a user's is theirs alone", [&]
	{
		FConfWorld W;
		const std::string Main = std::to_string(W.Company), Beta = std::to_string(W.Beta), North = std::to_string(W.North);
		// Nothing chosen yet: what the code says, for everyone.
		const FRemote First = W.Shown(W.Admin);
		CHECK_EQ(First.Status, 200);
		CHECK(First.Body["values"]["t_limit"] == 5 && First.Body["values"]["t_mode"] == "a" && First.Body["values"]["t_rate"] == 0.5 && First.Body["values"]["default_credit"] == 100.0);
		CHECK(First.Body["values"].contains("t_title") && !First.Body["values"].contains("t_rows")); // a user's is not a company's
		CHECK_EQ(W.Rows("t_limit"), (FStrings{"default=5"}));                                        // one row, made at install
		// One company's choice is that company's.
		CHECK_EQ(W.Save(W.Admin, {{"t_limit", 9}}).Status, 200);
		CHECK(W.Shown(W.Admin).Body["values"]["t_limit"] == 9 && W.Shown(W.Admin, W.Beta).Body["values"]["t_limit"] == 5 && W.Shown(W.Admin, W.North).Body["values"]["t_limit"] == 5);
		// A branch uses its parent's until it has its own; the parent never uses the branch's.
		CHECK_EQ(W.Save(W.Admin, {{"t_limit", 7}}, W.Beta).Status, 200);
		CHECK(W.Shown(W.Admin, W.North).Body["values"]["t_limit"] == 7 && W.Shown(W.Admin).Body["values"]["t_limit"] == 9);
		CHECK_EQ(W.Save(W.Admin, {{"t_limit", 3}}, W.North).Status, 200);
		CHECK(W.Shown(W.Admin, W.North).Body["values"]["t_limit"] == 3 && W.Shown(W.Admin, W.Beta).Body["values"]["t_limit"] == 7);
		CHECK_EQ(W.Rows("t_limit"), Sorted(FStrings{"default=5", "company," + Main + "=9", "company," + Beta + "=7", "company," + North + "=3"}));
		// Saving the same again changes the row it has, and makes no second one.
		CHECK_EQ(W.Save(W.Admin, {{"t_limit", 4}}, W.North).Status, 200);
		CHECK_EQ(W.Rows("t_limit").size(), size_t(4));
		// Code reads the same: the company it works for, and the default where it works for none.
		CHECK(FConfWorld::Read("t_limit", W.North).AsInt() == 4 && FConfWorld::Read("t_limit", W.Beta).AsInt() == 7 && FConfWorld::Read("t_limit", 0).AsInt() == 5);
		// A value emptied is the company's own "nothing", not the parent's again.
		CHECK_EQ(W.Save(W.Admin, {{"t_title", "Beta's"}}, W.Beta).Status, 200);
		CHECK(W.Shown(W.Admin, W.North).Body["values"]["t_title"] == "Beta's");
		CHECK_EQ(W.Save(W.Admin, {{"t_title", ""}}, W.North).Status, 200);
		CHECK(W.Shown(W.Admin, W.North).Body["values"]["t_title"].is_null() && W.Shown(W.Admin, W.Beta).Body["values"]["t_title"] == "Beta's");
		// A setting for the whole database is the same wherever it is saved from.
		CHECK_EQ(W.Save(W.Admin, {{"t_site", "https://strata.example"}}, W.Beta).Status, 200);
		CHECK(W.Shown(W.Admin).Body["values"]["t_site"] == "https://strata.example" && W.Shown(W.Admin, W.North).Body["values"]["t_site"] == "https://strata.example");
		CHECK_EQ(W.Rows("t_site"), (FStrings{"default=https://strata.example"}));
		// What an app reads a setting for follows the company worked in: a new customer's credit limit.
		CHECK_EQ(W.Save(W.Admin, {{"default_credit", 250.5}}).Status, 200);
		CHECK(On(W.Sal, "res.partner", "default_get").Body["values"]["credit_limit"] == 250.5);
		CHECK(On(W.Admin, "res.partner", "default_get", FJsonDoc{{"context", {{"allowed_company_ids", IdList({W.North})}}}}).Body["values"]["credit_limit"] == 100.0);
		// A user's own: whoever is logged in, whatever company; nobody else's moves.
		CHECK(W.Shown(W.Sal, 0, "res.users.settings").Body["values"]["t_rows"] == 80 && W.Shown(W.Sal, 0, "res.users.settings").Body["values"]["theme"] == "dark");
		CHECK_EQ(W.Save(W.Sal, {{"t_rows", 40}, {"theme", "light"}}, 0, "res.users.settings").Status, 200);
		CHECK_EQ(W.Save(W.Admin, {{"t_rows", 20}}, W.Beta, "res.users.settings").Status, 200);
		const FJsonDoc Hers = W.Shown(W.Sal, 0, "res.users.settings").Body["values"], His = W.Shown(W.Admin, 0, "res.users.settings").Body["values"];
		CHECK(Hers["t_rows"] == 40 && Hers["theme"] == "light" && His["t_rows"] == 20 && His["theme"] == "dark" && !Hers.contains("t_limit"));
		CHECK(W.Shown(W.Eva, 0, "res.users.settings").Body["values"]["t_rows"] == 80); // and who chose nothing has the default
		CHECK_EQ(W.Rows("t_rows"), Sorted(FStrings{"default=80", "user," + std::to_string(W.FLoginWorld::Sal) + "=40", "user," + std::to_string(W.AdminId) + "=20"}));
	});

	Run("settings: only the Settings role reads or changes them, only for a company of theirs, and all of a save is kept or none", [&]
	{
		FConfWorld W;
		// Without the role the screen's model is not there at all, to read or to write.
		for (const Server::FHeaders* Who : {&W.Sal, &W.Eva, &W.Nia})
		{
			CHECK(W.Shown(*Who).Status >= 400 && !W.Shown(*Who).Body.contains("values"));
			CHECK(W.Save(*Who, {{"t_limit", 1}}).Status >= 400);
		}
		CHECK(W.Save(W.Nia, {{"t_rows", 1}}, 0, "res.users.settings").Status >= 400); // no internal user: not even their own
		CHECK_EQ(W.Rows("t_limit"), (FStrings{"default=5"}));
		CHECK_EQ(W.Rows("t_rows"), (FStrings{"default=80"}));
		// A setting of the other screen, or of no app, is no setting; what came with it is not kept.
		const FRemote Unknown = W.Save(W.Admin, {{"t_limit", 8}, {"t_nope", 1}});
		CHECK(Unknown.Status == 400 && Has(Unknown.Error(), "has no field 't_nope'"));
		const FRemote Crossed = W.Save(W.Admin, {{"t_title", "x"}, {"t_rows", 1}});
		CHECK(Crossed.Status == 400 && Has(Crossed.Error(), "model 'res.config.settings' has no field 't_rows'"));
		const FRemote Reached = W.Save(W.Sal, {{"t_rows", 30}, {"t_limit", 1}}, 0, "res.users.settings"); // a company's setting through one's own screen
		CHECK(Reached.Status == 400 && Has(Reached.Error(), "model 'res.users.settings' has no field 't_limit'"));
		CHECK(W.Shown(W.Admin).Body["values"]["t_limit"] == 5 && W.Shown(W.Admin).Body["values"]["t_title"].is_null() && W.Shown(W.Sal, 0, "res.users.settings").Body["values"]["t_rows"] == 80);
		// A value that does not fit is refused, naming the setting; the one before it in the same save is not kept.
		const FRemote Word = W.Save(W.Admin, {{"t_title", "kept?"}, {"t_limit", "many"}});
		CHECK(Word.Status == 400 && Has(Word.Error(), "t_limit' expects a whole number"));
		CHECK_EQ(W.Save(W.Admin, {{"t_mode", "z"}}).Error(), std::string("'Mode' does not have the choice 'z'"));
		CHECK_EQ(W.Save(W.Admin, {{"t_mode", nullptr}}).Error(), std::string("'Mode' is required"));
		CHECK(W.Shown(W.Admin).Body["values"]["t_title"].is_null() && W.Shown(W.Admin).Body["values"]["t_mode"] == "a");
		CHECK(W.Save(W.Admin, {{"t_mode", "b"}}).Status == 200 && W.Shown(W.Admin).Body["values"]["t_mode"] == "b");
		// A setting kept for a role is no setting to an administrator without it, and is one with it.
		CHECK(!W.Shown(W.SysIn).Body["values"].contains("t_kept") && W.Shown(W.SysIn).Body["values"].contains("t_limit"));
		const FRemote Kept = W.Save(W.SysIn, {{"t_kept", "mine now"}});
		CHECK(Kept.Status == 400 && Has(Kept.Error(), "has no field 't_kept'"));
		CHECK_EQ(W.Rows("t_kept"), (FStrings{"default=-"}));
		// Code that runs as a person is held to the same: who may not change settings cannot, and a
		// setting that is not there for them is none. Reading is for everyone: code works by them.
		{
			auto AsSal = Host::NewEnvAs(W.FLoginWorld::Sal), AsSys = Host::NewEnvAs(W.Sys);
			FEnv Sal(AsSal.get()), Sys(AsSys.get());
			CHECK_EQ(Sal.Setting("t_limit").AsInt(), int64_t(5));
			CHECK_ACCESS("Settings", Sal.SetSetting("t_limit", 1));
			CHECK_ACCESS("User Settings", FEnv(Host::NewEnvAs(W.FLoginWorld::Nia).get()).SetSetting("t_rows", 1));
			CHECK_ERROR("no installed app declares the setting 't_kept'", Sys.SetSetting("t_kept", "mine now"));
			CHECK_ERROR("'Partner': there is no Contact record with id 987654", Sys.SetSetting("t_partner", FValue::Ref(987654)));
			CHECK_ERROR("'Limit' ", Sys.SetSetting("t_limit", "many"));
			{ // what is changed and taken back was never anyone else's
				auto ASys = Host::NewEnvAs(W.Sys);
				FEnv Changing(ASys.get());
				Changing.SetSetting("t_limit", 9);
				CHECK_EQ(Changing.Setting("t_limit").AsInt(), int64_t(9));
				Changing.Rollback();
				CHECK_EQ(FEnv(Host::NewEnvAs(W.FLoginWorld::Sal).get()).Setting("t_limit").AsInt(), int64_t(5));
			}
			Sal.SetSetting("t_rows", 33); // their own is theirs to set
			CHECK_EQ(Sal.Setting("t_rows").AsInt(), int64_t(33));
			CHECK_EQ(Sys.Setting("t_rows").AsInt(), int64_t(80));
			Sal.Rollback();
		}
		CHECK_EQ(W.Rows("t_limit"), (FStrings{"default=5"}));
		CHECK_EQ(W.Rows("t_rows"), (FStrings{"default=80"}));
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["res.users"].Browse({W.Sys}), Env.Vals({{"group_ids", FValue::Ids({Env.Ref("base.group_system").Id(), Env.Ref("sale.group_sale_manager").Id()})}}));
			Env.Commit();
		});
		CHECK(W.Save(W.SysIn, {{"t_kept", "mine now"}}).Status == 200 && W.Shown(W.SysIn).Body["values"]["t_kept"] == "mine now");
		// Another company's settings are not reached by naming it: the administrator of one company stays in it.
		CHECK(W.Save(W.SysIn, {{"t_limit", 2}}, W.Beta).Status >= 400 && W.Shown(W.SysIn, W.Beta).Status >= 400);
		CHECK(W.Save(W.SysIn, {{"t_limit", 6}}).Status == 200 && W.Shown(W.Admin, W.Beta).Body["values"]["t_limit"] == 5 && W.Shown(W.Admin).Body["values"]["t_limit"] == 6);
		// The rows themselves: read by the Settings role for the companies it works in, written by nobody.
		CHECK_EQ(W.Save(W.Admin, {{"t_limit", 7}}, W.Beta).Status, 200);
		const FRemote Theirs = On(W.SysIn, "ir.setting", "search_read", J(R"({"domain": [["key", "=", "t_limit"]], "fields": ["scope", "value"]})"));
		CHECK(Theirs.Status == 200 && Theirs.Body["records"].size() == 2 && !Has(Theirs.Body.dump(), ("company," + std::to_string(W.Beta)).c_str()));
		CHECK_EQ(On(W.Admin, "ir.setting", "search_read", JF(R"({"domain": [["key", "=", "t_limit"]], "fields": ["scope"], "context": {"allowed_company_ids": [#, #]}})", {W.Company, W.Beta})).Body["records"].size(), size_t(3));
		CHECK_EQ(On(W.Admin, "ir.setting", "search_read", J(R"({"domain": [["key", "=", "t_limit"]], "fields": ["scope"]})")).Body["records"].size(), size_t(2)); // and only those being worked in
		CHECK(On(W.Sal, "ir.setting", "search_read", J(R"({"domain": [], "fields": ["scope"]})")).Status >= 400);
		const st_id Row = Theirs.Body["records"][0]["id"].get<st_id>();
		CHECK(On(W.Admin, "ir.setting", "write", JF(R"({"ids": [#], "values": {"value": "99"}})", {Row})).Status >= 400);
		CHECK(On(W.Admin, "ir.setting", "unlink", JF(R"({"ids": [#]})", {Row})).Status >= 400);
		CHECK(On(W.Admin, "ir.setting", "create", J(R"({"values": {"key": "t_limit", "app": "tconf", "level": "company", "scope": "x", "value": "1"}})")).Status >= 400);
		CHECK_EQ(W.Rows("t_limit").size(), size_t(3));
	});

	Run("settings: code that calls the screen's methods itself is held to the same as a client", [&]
	{
		FConfWorld W;
		const auto AsSal = Host::NewEnvAs(W.FLoginWorld::Sal), AsSys = Host::NewEnvAs(W.Sys), AsSystemItself = Host::NewEnv();
		const FEnv Sal(AsSal.get()), Sys(AsSys.get()), System(AsSystemItself.get());
		CHECK_ACCESS("Settings", Base::DefaultGet(Sal["res.config.settings"]));
		const FVals Given = Base::DefaultGet(Sys["res.config.settings"]);
		CHECK(Given.Has("t_limit") && !Given.Has("t_kept") && !Given.Has("t_rows"));
		CHECK_ERROR("no installed app declares the setting 't_rows'", SaveSettings(System["res.config.settings"], System.Vals({{"t_rows", 1}})));
		CHECK(SaveSettings(System["res.config.settings"], System.Vals({{"t_limit", 11}})));
		CHECK_EQ(System.Setting("t_limit").AsInt(), int64_t(11));
	});

	Run("settings: what one piece of work changed holds for it at once, for the others when it is kept, and for nobody when it is taken back", [&]
	{
		FConfWorld W;
		const auto Mine = Host::NewEnvAs(W.AdminId), Other = Host::NewEnvAs(W.AdminId);
		FEnv Env(Mine.get()), Else(Other.get());
		const auto Limit = [](const FEnv& Of)
		{ return Of.Setting("t_limit").AsInt(); };
		const auto Rows = [](const FEnv& Of)
		{ return Of.Setting("t_rows").AsInt(); };
		CHECK(Limit(Env) == 5 && Limit(Else) == 5 && Rows(Env) == 80 && Rows(Else) == 80); // both have read them, and keep what they read
		Else.Rollback();                                                                   // so that it holds nothing the other waits for
		Env.SetSetting("t_limit", 6);
		Env.SetSetting("t_rows", 60);
		CHECK(Limit(Env) == 6 && Rows(Env) == 60);
		CHECK_EQ(Limit(Else), int64_t(5)); // not yet anybody else's
		Else.Rollback();
		// A step inside it that is taken back leaves what there was before the step.
		CHECK_ERROR("changed my mind", Env.Atomic([&]
		{
			Env.SetSetting("t_limit", 7);
			CHECK_EQ(Limit(Env), int64_t(7));
			throw FError("changed my mind");
		}));
		CHECK_EQ(Limit(Env), int64_t(6));
		Env.Commit();
		CHECK(Limit(Env) == 6 && Limit(Else) == 6);
		Else.Rollback();
		// Taken back as a whole, it never was.
		Env.SetSetting("t_limit", 8);
		CHECK_EQ(Limit(Env), int64_t(8));
		Env.Rollback();
		CHECK(Limit(Env) == 6 && Limit(Else) == 6);
		Else.Rollback();
		// A value that is taken away: the next one stands in, at once.
		const FEnv Su = Env.Sudo();
		Base::Unlink(Base::Search(Su["ir.setting"], FDomain{{"key", ST_EQ, "t_limit"}, {"scope", ST_NE, "default"}}));
		Base::Unlink(Base::Search(Su["ir.setting"], FDomain{{"key", ST_EQ, "t_rows"}, {"scope", ST_NE, "default"}}));
		CHECK(Limit(Env) == 5 && Rows(Env) == 80);
		Env.Rollback();
	});

	Run("settings: a yes-or-no one is never nothing, a text that looks like a hidden one is a text, and a row of no setting is passed over", [&]
	{
		FConfWorld W;
		CHECK(W.Shown(W.Admin).Body["values"]["t_flag"] == false); // it has no Default()
		CHECK_EQ(FConfWorld::Read("t_flag", W.Company).Raw.type, static_cast<uint32_t>(ST_BOOL));
		CHECK(W.Save(W.Admin, {{"t_flag", true}}).Status == 200 && W.Shown(W.Admin).Body["values"]["t_flag"] == true);
		CHECK(W.Save(W.Admin, {{"t_flag", nullptr}}).Status == 200 && W.Shown(W.Admin).Body["values"]["t_flag"] == false);
		CHECK_EQ(W.Rows("t_flag"), Sorted(FStrings{"default=false", "company," + std::to_string(W.Company) + "=false"}));
		const FRemote Stars = W.Save(W.Admin, {{"t_title", "********"}});
		CHECK(Stars.Status == 200 && Stars.Body["result"] == true && W.Shown(W.Admin).Body["values"]["t_title"] == "********");
		CHECK(W.Save(W.Admin, {{"t_note", "long\nand secret"}}).Status == 200 && W.Shown(W.Admin).Body["values"]["t_note"] == "********");
		CHECK_EQ(FConfWorld::Text("t_note", W.Company), std::string("long\nand secret"));
		// Nothing where the setting cannot be nothing, and a name nobody declares.
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Rows = Env["ir.setting"];
			const auto Put = [&](const char* Key, FValue Value)
			{
				Base::Create(Rows, Env.Vals({{"key", Key}, {"app", "tconf"}, {"level", "user"}, {"scope", std::string("user,") + std::to_string(W.AdminId)}, {"user_id", FValue::Ref(W.AdminId)}, {"value", Value}}));
			};
			Put("t_unheard_of", "x");
			for (const char* Key : {"t_mode", "t_flag"})
			{
				Base::Write(Base::Search(Rows, FDomain{{"key", ST_EQ, Key}}), Env.Vals({{"value", FValue()}}));
			}
			Env.Commit();
		});
		CHECK(W.Shown(W.Admin, 0, "res.users.settings").Body["values"]["t_rows"] == 80);
		CHECK(W.Shown(W.Admin).Body["values"]["t_mode"] == "a" && W.Shown(W.Admin).Body["values"]["t_flag"] == false);
	});

	Run("settings: an upgrade puts right what the rows say of a setting: where its value is kept, whose it is, and the one everyone starts with", [&]
	{
		FConfWorld W;
		CHECK_EQ(W.Save(W.Admin, {{"t_token", "once in the open"}, {"t_title", "ours"}}).Status, 200);
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Rows = Env["ir.setting"];
			const auto Of = [&](const char* Key, const std::string& Scope)
			{ return Base::Search(Rows, FDomain{{"key", ST_EQ, Key}, {"scope", ST_EQ, Scope}}); };
			// Secret only since this version; kept per company until it; the starting value lost; another app's in the last one.
			Base::Write(Of("t_token", "company," + std::to_string(W.Company)), Env.Vals({{"is_secret", false}, {"value", "once in the open"}, {"secret_value", FValue()}}));
			Base::Write(Of("t_site", "default"), Env.Vals({{"level", "company"}, {"value", "https://kept.example"}}));
			Base::Unlink(Of("t_title", "default"));
			Base::Write(Of("default_credit", "default"), Env.Vals({{"app", "tconf"}, {"value", "77"}}));
			Env.Commit();
		});
		std::string Err;
		CHECK(Host::Upgrade({"tconf"}, Err));
		CHECK_EQ(W.Rows("t_token"), Sorted(FStrings{"default=-", "company," + std::to_string(W.Company) + "=-"}));
		CHECK_EQ(FConfWorld::Text("t_token", W.Company), std::string("once in the open"));
		CHECK_EQ(W.Rows("t_site"), (FStrings{"default=https://kept.example"}));
		CHECK_EQ(W.Rows("t_title"), Sorted(FStrings{"default=-", "company," + std::to_string(W.Company) + "=ours"}));
		CHECK_EQ(W.Rows("default_credit"), (FStrings{"default=77"})); // not thrown away by the app that no longer has it
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(std::string(Base::Search(Env["ir.setting"], FDomain{{"key", ST_EQ, "t_site"}}).Get("level").AsStr()), std::string("database"));
		});
	});

	Run("settings: a secret is kept and used, and never sent back by any answer", [&]
	{
		FConfWorld W;
		const char* Secret = "tok-8f3a-never-shown";
		CHECK(W.Shown(W.Admin).Body["values"]["t_token"].is_null()); // none yet: the screen can say so
		CHECK_EQ(W.Save(W.Admin, {{"t_token", Secret}}).Status, 200);
		const FRemote Shown = W.Shown(W.Admin);
		CHECK(Shown.Body["values"]["t_token"] == "********" && !Has(Shown.Body.dump(), Secret));
		const FRemote AllRows = On(W.Admin, "ir.setting", "search_read", J(R"({"domain": [["key", "=", "t_token"]]})"));
		CHECK(AllRows.Status == 200 && AllRows.Body["records"].size() == 2 && !Has(AllRows.Body.dump(), Secret) && !Has(AllRows.Body.dump(), "secret_value"));
		CHECK(On(W.Admin, "ir.setting", "search_read", J(R"({"domain": [["key", "=", "t_token"]], "fields": ["secret_value"]})")).Status >= 400);
		CHECK_EQ(On(W.Admin, "ir.setting", "search_read", J(R"({"domain": [["secret_value", "like", "tok"]]})")).Status, 400); // nor guessed at by searching
		CHECK_EQ(W.Rows("t_token"), Sorted(FStrings{"default=-", "company," + std::to_string(W.Company) + "=-"}));             // not in the column anyone reads
		CHECK_EQ(FConfWorld::Text("t_token", W.Company), std::string(Secret));                                                 // code has it
		CHECK(FConfWorld::Read("t_token", W.Beta).IsNull());                                                                   // and only that company's
		// What the screen was shown, sent back, changes nothing; a new text does; empty takes it away.
		CHECK_EQ(W.Save(W.Admin, {{"t_token", "********"}, {"t_title", "with it"}}).Status, 200);
		CHECK_EQ(FConfWorld::Text("t_token", W.Company), std::string(Secret));
		CHECK_EQ(W.Save(W.Admin, {{"t_token", "second"}}).Status, 200);
		CHECK_EQ(FConfWorld::Text("t_token", W.Company), std::string("second"));
		CHECK_EQ(W.Save(W.Admin, {{"t_token", ""}}).Status, 200);
		CHECK(FConfWorld::Read("t_token", W.Company).IsNull() && W.Shown(W.Admin).Body["values"]["t_token"].is_null());
	});

	Run("settings: a setting takes over the value of the Odoo key it replaces, once, and leaves one that does not fit", [&]
	{
		FLoginWorld W;
		AsSystem([&](FEnv& Env)
		{
			Cast<FIrConfigParameter>(Env["ir.config_parameter"]).SetParam("web.base.url", "https://old.example");
			Cast<FIrConfigParameter>(Env["ir.config_parameter"]).SetParam("tconf.rate", "a lot");
			Cast<FIrConfigParameter>(Env["ir.config_parameter"]).SetParam("tconf.later", "12");
			Env.Commit();
		});
		std::string Why;
		CHECK(Install({"tconf"}, &Why));
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(std::string(Env.Setting("t_site").AsStr()), std::string("https://old.example"));
			CHECK_EQ(Base::SearchCount(Env["ir.config_parameter"], FDomain{{"key", ST_EQ, "web.base.url"}}), int64_t(0));    // it lives in one place now
			CHECK_EQ(Env.Setting("t_later").AsInt(), int64_t(12));                                                           // declared as a class's member
			CHECK_EQ(Env.Setting("t_rate").AsFloat(), 0.5);                                                                  // "a lot" is no number: the default
			CHECK_EQ(Cast<FIrConfigParameter>(Env["ir.config_parameter"]).GetParam("tconf.rate", ""), std::string("a lot")); // and what was there is not thrown away
			// Later the key appears again (an import): the setting has its value and keeps it.
			Cast<FIrConfigParameter>(Env["ir.config_parameter"]).SetParam("web.base.url", "https://later.example");
			Env.SetSetting("t_rate", 0.25);
			Env.Commit();
		});
		std::string Err;
		CHECK(Host::Upgrade({"tconf"}, Err));
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(std::string(Env.Setting("t_site").AsStr()), std::string("https://old.example"));
			CHECK_EQ(Cast<FIrConfigParameter>(Env["ir.config_parameter"]).GetParam("web.base.url", ""), std::string("https://later.example"));
			CHECK_EQ(Env.Setting("t_rate").AsFloat(), 0.25);
		});
	});

	Run("settings: an upgrade keeps what was chosen and drops what no longer fits, a deleted record is no value, and an uninstall takes the app's settings along", [&]
	{
		FConfWorld W;
		CHECK(W.Save(W.Admin, {{"t_limit", 9}}).Status == 200 && W.Save(W.Admin, {{"t_limit", 7}, {"t_title", "Beta's"}}, W.Beta).Status == 200);
		st_id Friend = 0;
		AsSystem([&](FEnv& Env)
		{
			Friend = Base::Create(Env["res.partner"], Env.Vals({{"name", "Friend"}})).Id();
			Env.Commit();
		});
		// A record that is not there cannot be chosen; one that is can, and is nothing once it is deleted.
		const FRemote Ghost = W.Save(W.Admin, {{"t_partner", 987654}});
		CHECK(Ghost.Status >= 400 && Has(Ghost.Error(), "987654"));
		CHECK(W.Save(W.Admin, {{"t_partner", Friend}}).Status == 200 && FConfWorld::Read("t_partner", W.Company).AsInt() == static_cast<int64_t>(Friend));
		AsSystem([&](FEnv& Env)
		{
			Base::Unlink(Env["res.partner"].Browse({Friend}));
			Env.Commit();
		});
		CHECK(FConfWorld::Read("t_partner", W.Company).IsNull() && W.Shown(W.Admin).Body["values"]["t_partner"].is_null());
		// As an older version left it: Beta's limit is a word, the default row holds that version's
		// default, a setting that is gone still has a row, and one now for the whole database has a company's.
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Rows = Env["ir.setting"];
			Base::Write(Base::Search(Rows, FDomain{{"key", ST_EQ, "t_limit"}, {"scope", ST_EQ, "company," + std::to_string(W.Beta)}}), Env.Vals({{"value", "seven"}}));
			Base::Write(Base::Search(Rows, FDomain{{"key", ST_EQ, "t_limit"}, {"scope", ST_EQ, "default"}}), Env.Vals({{"value", "12"}}));
			Base::Create(Rows, Env.Vals({{"key", "t_gone"}, {"app", "tconf"}, {"level", "company"}, {"scope", "default"}, {"value", "x"}}));
			Base::Create(Rows, Env.Vals({{"key", "t_site"}, {"app", "tconf"}, {"level", "company"}, {"scope", "company," + std::to_string(W.Beta)}, {"company_id", FValue::Ref(W.Beta)}, {"value", "https://beta.example"}}));
			Env.Commit();
		});
		// Before any upgrade a value nobody understands is as if it were not there: the next one stands in.
		CHECK(W.Shown(W.Admin, W.Beta).Body["values"]["t_limit"] == 12 && W.Shown(W.Admin, W.North).Body["values"]["t_limit"] == 12 && W.Shown(W.Admin).Body["values"]["t_limit"] == 9);
		CHECK(W.Shown(W.Admin, W.Beta).Body["values"]["t_site"].is_null()); // a company's row of a database setting says nothing
		std::string Err;
		CHECK(Host::Upgrade({"tconf"}, Err));
		CHECK_EQ(W.Rows("t_limit"), Sorted(FStrings{"default=12", "company," + std::to_string(W.Company) + "=9"})); // the word is gone; the stored default stays, whatever the code says now
		CHECK_EQ(W.Rows("t_gone"), FStrings{});
		CHECK_EQ(W.Rows("t_site"), (FStrings{"default=-"}));
		CHECK_EQ(W.Rows("t_title"), Sorted(FStrings{"default=-", "company," + std::to_string(W.Beta) + "=Beta's"}));
		CHECK_EQ(W.Rows("default_credit"), (FStrings{"default=100"})); // another app's are not this upgrade's
		// A company that goes takes its values along; a user too.
		CHECK_EQ(W.Save(W.Sal, {{"t_rows", 40}}, 0, "res.users.settings").Status, 200);
		AsSystem([&](FEnv& Env)
		{
			Base::Unlink(Env["res.users"].Browse({W.FLoginWorld::Sal}));
			Base::Unlink(Env["res.company"].Browse({W.North}));
			Base::Unlink(Env["res.company"].Browse({W.Beta}));
			Env.Commit();
		});
		CHECK_EQ(W.Rows("t_rows"), (FStrings{"default=80"}));
		CHECK_EQ(W.Rows("t_title"), (FStrings{"default=-"}));
		// The app leaves: its settings are no settings any more, the others' stay.
		CHECK(Host::Uninstall("tconf", Err));
		CHECK_EQ(W.Rows("t_limit"), FStrings{});
		CHECK_EQ(W.Rows("default_credit"), (FStrings{"default=100"}));
		AsSystem([&](FEnv& Env)
		{
			CHECK_ERROR("no installed app declares the setting 't_limit'", Env.Setting("t_limit"));
			CHECK_ERROR("no installed app declares the setting 't_limit'", Env.SetSetting("t_limit", 1));
			CHECK_EQ(Base::SearchCount(Env["ir.setting"], FDomain{{"app", ST_EQ, "tconf"}}), int64_t(0));
		});
		CHECK(!W.Shown(W.Admin).Body["values"].contains("t_limit") && W.Shown(W.Admin).Body["values"].contains("default_credit"));
	});

	Run("settings: a declaration that cannot be kept fails the install, naming the setting and why", [&]
	{
		CHECK(Start(Storage("confbad")));
		const std::pair<const char*, const char*> Bad[] = {
			{"tconfbad1", "setting 't_many' (res.config.settings, app 'tconfbad1') cannot be kept: a setting is a Boolean"},
			{"tconfbad2", "setting 't_pass' (res.config.settings, app 'tconfbad2') is secret, so it has no Default()"},
			{"tconfbad3", "setting 't_must' (res.config.settings, app 'tconfbad3') is required, so it needs a Default()"},
			{"tconfbad4", "setting 't_flag' (res.config.settings, app 'tconfbad4'): ImpliedGroup(\"app.role\") is for a Boolean setting with ForDatabase()"},
			{"tconfbad5", "setting 't_all' (res.users.settings, app 'tconfbad5') is each user's own"},
			{"tconfbad6", "field 'res.partner.t_stray': ForDatabase(), Replaces() and ImpliedGroup() are for settings"},
			{"tconfbad7", "replaces 't.same', and so does 't_"},
			{"tconfbad8", "a setting of that name is on both res.config.settings and res.users.settings"},
			{"tconfbad9", "setting 't_again' (res.config.settings, app 'tconfbad9') answers for 'base.group_multi_company', and so does 'group_multi_company'"},
			{"tconfbad10", "setting 't_secret_number' (res.config.settings, app 'tconfbad10'): only a Char or Text setting can be Secret()"},
			{"tconfbad11", "setting 't_who' (res.config.settings, app 'tconfbad11'): a record cannot be given as a Default()"},
			{"tconfbad12", "field 'res.partner.t_stray': ForDatabase(), Replaces() and ImpliedGroup() are for settings"},
			{"tconfbad13", "field 'res.partner.t_stray': ForDatabase(), Replaces() and ImpliedGroup() are for settings"},
			{"tconfbad14", "setting 't_sum' (res.config.settings, app 'tconfbad14') cannot be kept: a setting is a Boolean"},
			{"tconfbad15", "setting 't_when' (res.config.settings, app 'tconfbad15'): a setting starts with the value Default() gives"},
			{"tconfbad16", "setting 't_screen' (res.config.settings, app 'tconfbad16') links to 'res.users.settings', which holds no records here"},
			{"tconfbad17", "setting 't_word' (res.config.settings, app 'tconfbad17'): ImpliedGroup(\"app.role\") is for a Boolean setting with ForDatabase()"},
			{"tconfbad18", "setting 't_flag' (res.config.settings, app 'tconfbad18'): ImpliedGroup(\"app.role\") is for a Boolean setting with ForDatabase()"},
		};
		for (const auto& [App, Expected] : Bad)
		{
			std::string Why;
			CHECK(!Install({App}, &Why));
			CHECK_EQ(Why.find(Expected) != std::string::npos ? std::string(Expected) : Why, std::string(Expected));
		}
		CHECK_EQ(Host::Installed(), (FStrings{"base"}));
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(Base::SearchCount(Env["ir.setting"], FDomain{{"app", ST_NE, "base"}}), int64_t(0)); // and nothing of theirs was kept
		});
	});

	Run("settings: the shortest password and how long a login lasts are what the settings say, within their bounds", [&]
	{
		FConfWorld W;
		// Out of bounds is refused, naming the setting; in bounds is kept.
		for (const int Bad : {7, 0, -3, 129})
		{
			const FRemote Short = W.Save(W.Admin, {{"password_minlength", Bad}});
			CHECK(Short.Status == 422 && Has(Short.Error(), "'Shortest password' is a number from 8 to 128"));
		}
		for (const char* Key : {"password_minlength", "session_days"})
		{ // emptied, and the least and the most there may be
			const bool bPassword = Key[0] == 'p';
			const FRemote Emptied = W.Save(W.Admin, FJsonDoc{{Key, nullptr}});
			CHECK(Emptied.Status >= 400 && Has(Emptied.Error(), "is required"));
			CHECK(W.Save(W.Admin, FJsonDoc{{Key, bPassword ? 128 : 3650}}).Status == 200 && W.Save(W.Admin, FJsonDoc{{Key, 1}}).Status == (bPassword ? 422 : 200));
		}
		CHECK_EQ(W.Save(W.Admin, {{"password_minlength", 8}, {"session_days", 7}}).Status, 200);
		CHECK(W.Save(W.Admin, {{"session_days", 0}}).Status == 422 && W.Save(W.Admin, {{"session_days", 3651}}).Status == 422);
		CHECK(W.Shown(W.Admin).Body["values"]["password_minlength"] == 8 && W.Shown(W.Admin).Body["values"]["session_days"] == 7);
		CHECK_EQ(W.Save(W.Admin, {{"password_minlength", 12}, {"session_days", 2}}).Status, 200);
		// One character short of the new least is refused, exactly the least is taken.
		std::string Err;
		CHECK(!Core::Auth::SetPassword("nia", "elevenchars", Err) && Has(Err, "a password has 12 characters or more"));
		CHECK(Core::Auth::SetPassword("nia", "twelve chars", Err));
		CHECK_EQ(AskAs(W.Admin, "GET", "/api/session").Body["settings"]["password_minlength"].get<int>(), 12);
		// A login not used for two days and a second is over; one second less, it goes on.
		// Makes the sessions of sal look last used that many seconds ago.
		const auto LastUsed = [&](int64_t SecondsAgo)
		{
			AsSystem([&](FEnv& Env)
			{
				Base::Write(Base::Search(Env["res.users.session"], FDomain{{"user_id", ST_EQ, FValue::Ref(W.FLoginWorld::Sal)}}), Env.Vals({{"last_seen", FValue(FDatetimeValue{FDatetimeValue::Now().Micros - SecondsAgo * 1000000})}}));
				Env.Commit();
			});
		};
		const Server::FHeaders Early = LogIn("sal", SalPw);
		LastUsed(2 * 24 * 3600 - 60);
		CHECK_EQ(AskAs(Early, "GET", "/api/session").Status, 200);
		LastUsed(2 * 24 * 3600 + 60);
		CHECK_EQ(AskAs(Early, "GET", "/api/session").Status, 401);
		// A value under the least that got into the table some other way is not obeyed.
		AsSystem([&](FEnv& Env)
		{
			for (const char* Key : {"password_minlength", "session_days"})
			{
				Base::Write(Base::Search(Env["ir.setting"], FDomain{{"key", ST_EQ, Key}}), Env.Vals({{"value", "0"}}));
			}
			Env.Commit();
		});
		CHECK(!Core::Auth::SetPassword("nia", "7 chars", Err) && Has(Err, "a password has 8 characters or more"));
		const Server::FHeaders Late = LogIn("sal", SalPw);
		LastUsed(24 * 3600 - 60);
		CHECK_EQ(AskAs(Late, "GET", "/api/session").Status, 200); // a day at the least
		LastUsed(24 * 3600 + 60);
		CHECK_EQ(AskAs(Late, "GET", "/api/session").Status, 401);
	});

	Run("settings: dates, times and numbers read as the company has them, or as the person chose for themselves", [&]
	{
		FConfWorld W;
		const auto Reads = [&](const Server::FHeaders& Who)
		{
			const FJsonDoc Shows = AskAs(Who, "GET", "/api/session").Body["settings"];
			return Shows["date_format"].get<std::string>() + " " + Shows["time_format"].get<std::string>() + " " + Shows["number_format"].get<std::string>() + " " + Shows["theme"].get<std::string>() + " " + (Shows["tz"].is_null() ? std::string("-") : Shows["tz"].get<std::string>());
		};
		CHECK_EQ(Reads(W.Sal), std::string("mdy 12 comma_dot dark -")); // a new database
		CHECK_EQ(W.Save(W.Admin, {{"date_format", "dmy_dot"}, {"time_format", "24"}}).Status, 200);
		CHECK_EQ(Reads(W.Sal), std::string("dmy_dot 24 comma_dot dark -")); // the company's, for its people
		CHECK_EQ(W.Save(W.Sal, {{"own_date_format", "iso"}, {"tz", "America/Chicago"}, {"theme", "light"}}, 0, "res.users.settings").Status, 200);
		CHECK_EQ(Reads(W.Sal), std::string("iso 24 comma_dot light America/Chicago")); // their own where they chose, the company's where not
		CHECK_EQ(Reads(W.Eva), std::string("dmy_dot 24 comma_dot dark -"));            // and nobody else's moved
		CHECK_EQ(W.Save(W.Sal, {{"own_date_format", nullptr}}, 0, "res.users.settings").Status, 200);
		CHECK_EQ(Reads(W.Sal), std::string("dmy_dot 24 comma_dot light America/Chicago")); // emptied: the company's again
		CHECK_EQ(W.Save(W.Sal, {{"own_time_format", "13"}}, 0, "res.users.settings").Status, 422);
		// The screens say whose each setting is, and which are never shown.
		const FJsonDoc Fields = On(W.Admin, "res.config.settings", "fields_get").Body["fields"];
		const auto Field = [&](const char* Name)
		{
			for (const FJsonDoc& One : Fields)
			{
				if (One["name"] == Name)
				{
					return One;
				}
			}
			return FJsonDoc(FJsonDoc::object());
		};
		CHECK(Field("date_format")["level"] == "company" && Field("group_multi_company")["level"] == "database" && Field("t_token")["secret"] == true && Field("t_limit")["secret"] == false);
		CHECK(Has(On(W.Sal, "res.users.settings", "fields_get").Body.dump(), "\"level\":\"user\"") && !Has(On(W.Sal, "res.partner", "fields_get").Body.dump(), "\"level\""));
	});

	Run("settings: multi-company is a switch of the Settings role: off, everyone works in the company they start in and nothing shows another; on, in all of theirs", [&]
	{
		FConfWorld W(false);
		st_id Abroad = 0;
		AsSystem([&](FEnv& Env) { // an order of the administrator's second company
			Abroad = Base::Create(Env["sale.order"], Env.Vals({{"name", "O-beta"}, {"partner_id", FValue::Ref(W.Partner)}, {"company_id", FValue::Ref(W.Beta)}})).Id();
			Env.Commit();
		});
		const auto Sees = [&](const Server::FHeaders& Who)
		{ return Has(On(Who, "res.partner", "fields_get").Body.dump(), "\"t_where\""); };
		const auto Form = [&](const char* Model)
		{ return On(W.Admin, Model, "get_views", J(R"({"views": [[false, "form"], [false, "list"]]})")).Body["views"].dump(); }; // the screens, not the model's fields
		const auto Works = [&]
		{ return AskAs(W.Admin, "GET", "/api/session").Body; };
		const auto Orders = [&](const FJsonDoc& Body = FJsonDoc::object())
		{ return On(W.Admin, "sale.order", "search_read", Body); };
		const FJsonDoc InBeta{{"context", {{"allowed_company_ids", IdList({W.Beta})}}}};

		// Off, in a new database, although the administrator has three companies.
		CHECK(!Sees(W.Admin) && !Sees(W.Sal) && W.Shown(W.SysIn).Body["values"]["group_multi_company"] == false); // a yes-or-no setting is never nothing
		CHECK(Works()["multi_company"] == false && Works()["allowed_company_ids"].dump() == "[" + std::to_string(W.Company) + "]");
		CHECK(Orders().Status == 200 && !Has(Orders().Body.dump(), "O-beta") && Has(Orders().Body.dump(), "O-own"));
		CHECK_EQ(On(W.Admin, "sale.order", "read", JF(R"({"ids": [#], "fields": ["name"]})", {Abroad})).Status, On(W.Admin, "sale.order", "read", J(R"({"ids": [987654], "fields": ["name"]})")).Status); // as one that is not there
		// Naming another of their companies is refused in the words for a company that is not theirs at all.
		const FRemote Named = Orders(InBeta), Strange = Orders(J(R"({"context": {"allowed_company_ids": [987654]}})"));
		CHECK(Named.Status == 403 && Strange.Status == 403);
		CHECK_EQ(std::regex_replace(Named.Error(), std::regex(std::to_string(W.Beta)), "N"), std::regex_replace(Strange.Error(), std::regex("987654"), "N"));
		CHECK_EQ(AskAs(W.Admin, "POST", "/api/session/companies", FJsonDoc{{"ids", IdList({W.Beta})}}).Status, 403);
		CHECK_EQ(W.Shown(W.Admin, W.Beta).Status, 403); // and so are its settings
		{                                               // the system's own work, done in a person's name, reaches every company all the same
			const Host::FEnvPtr Handle = Host::NewEnvAs(W.AdminId);
			const FEnv Su = FEnv(Handle.get()).Sudo();
			const FContextScope There = Su.WithCompany(Su["res.company"].Browse({W.Beta}));
			CHECK_EQ(Su.Company().Id(), W.Beta);
		}
		for (const char* Model : {"res.users", "res.partner", "sale.order"})
		{
			CHECK(!Has(Form(Model), "company_id")); // no screen shows a company
		}
		// Only the Settings role flips it.
		CHECK(W.Save(W.Sal, {{"group_multi_company", true}}).Status >= 400 && W.Save(W.Eva, {{"group_multi_company", true}}).Status >= 400);
		CHECK(!Sees(W.Admin) && Works()["multi_company"] == false);
		CHECK_EQ(W.Save(W.SysIn, {{"group_multi_company", true}}).Status, 200);

		// On: for the whole database, whoever asks.
		CHECK(Sees(W.Admin) && Sees(W.Sal) && W.Shown(W.Admin, W.Beta).Body["values"]["group_multi_company"] == true);
		CHECK(Works()["multi_company"] == true);
		CHECK(Orders(InBeta).Status == 200 && Has(Orders(InBeta).Body.dump(), "O-beta") && !Has(Orders(InBeta).Body.dump(), "O-own"));
		CHECK_EQ(AskAs(W.Admin, "POST", "/api/session/companies", FJsonDoc{{"ids", IdList({W.Beta, W.Company})}}).Status, 200);
		CHECK(Has(Orders().Body.dump(), "O-beta") && Has(Orders().Body.dump(), "O-own")); // the session's own choice holds
		CHECK(Has(Form("res.users"), "company_ids") && Has(Form("res.partner"), "company_ids") && Has(Form("sale.order"), "company_id"));
		CHECK_EQ(On(W.Sal, "res.partner", "write", JF(R"({"ids": [#], "values": {"t_where": "upstairs"}})", {W.Partner})).Status, 200);

		// Off again: the choice the session kept is not obeyed, and what is not there cannot be written.
		CHECK_EQ(W.Save(W.SysIn, {{"group_multi_company", false}}).Status, 200);
		CHECK(!Sees(W.Admin) && !Sees(W.Sal));
		{ // the same for code that works as a person, whom no request gave a company
			const Host::FEnvPtr Handle = Host::NewEnvAs(W.AdminId);
			CHECK_EQ(Base::SearchCount(FEnv(Handle.get())["sale.order"], FDomain{{"name", ST_EQ, "O-beta"}}), int64_t(0));
			CHECK_EQ(Base::SearchCount(FEnv(Handle.get())["sale.order"], FDomain{{"name", ST_EQ, "O-own"}}), int64_t(1));
		}
		CHECK(Works()["allowed_company_ids"].dump() == "[" + std::to_string(W.Company) + "]" && !Has(Orders().Body.dump(), "O-beta") && Has(Orders().Body.dump(), "O-own"));
		CHECK(On(W.Sal, "res.partner", "write", JF(R"({"ids": [#], "values": {"t_where": "downstairs"}})", {W.Partner})).Status >= 400);
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(std::string(Env["res.partner"].Browse({W.Partner}).Get("t_where").AsStr()), std::string("upstairs"));
			CHECK_EQ(Base::SearchCount(Env["sale.order"], FDomain()), int64_t(3)); // the system's own code still reaches every company
		});
	});
}

static const FArea GArea("config", {&AppTconf, &AppTconfbad1, &AppTconfbad2, &AppTconfbad3, &AppTconfbad4, &AppTconfbad5, &AppTconfbad6, &AppTconfbad7, &AppTconfbad8, &AppTconfbad9, &AppTconfbad10, &AppTconfbad11, &AppTconfbad12, &AppTconfbad13, &AppTconfbad14, &AppTconfbad15, &AppTconfbad16, &AppTconfbad17, &AppTconfbad18}, []
{
	ConfigTests();
});
