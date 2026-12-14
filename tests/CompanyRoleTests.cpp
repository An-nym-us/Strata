// Roles that count in chosen companies only (res.groups.limit): every record is held to the roles that count in its own
// company, and what belongs to no company to those that count in every company worked in.
#include "LoginWorld.h"

using namespace Strata;

namespace
{
	// Ann works in two companies of three. She may look at orders in all of them and is the sales manager in the first.
	struct FLimitWorld : FLoginWorld
	{
		st_id West = 0, Far = 0, Ann = 0, Viewer = 0, Manager = 0, Limit = 0;
		st_id Here = 0, There = 0, HereLine = 0, ThereLine = 0; // an order of the first company, and one of the second, with a line each
		st_id OfHere = 0, OfBoth = 0, OfAll = 0;                // contacts: of the first company, of both, of every one

		FLimitWorld()
		{
			MultiCompany(true);
			AsSystem([&](FEnv& Env)
			{
				const auto Made = [&](const char* Name)
				{ return Base::Create(Env["res.company"], Env.Vals({{"name", Name}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}})).Id(); };
				West = Made("West");
				Far = Made("Far");
				Manager = Env.Ref("sale.group_sale_manager").Id();
				Viewer = Base::Create(Env["res.groups"], Env.Vals({{"name", "Viewer"}})).Id();
				for (const char* Model : {"sale.model_sale_order", "sale.model_sale_order_line", "base.model_res_partner"})
				{
					Base::Create(Env["ir.model.access"], Env.Vals({{"name", Model}, {"model_id", FValue::Ref(Env.Ref(Model).Id())}, {"group_id", FValue::Ref(Viewer)}, {"perm_read", true}}));
				}
				Ann = Base::Create(Env["res.users"], Env.Vals({{"name", "ann"}, {"login", "ann"}, {"password", SalPw}, {"group_ids", FValue::Ids({Viewer, Manager})}, {"company_id", FValue::Ref(Company)}, {"company_ids", FValue::Ids({Company, West})}})).Id();
				Limit = Base::Create(Env["res.groups.limit"], Env.Vals({{"user_id", FValue::Ref(Ann)}, {"group_id", FValue::Ref(Manager)}, {"company_ids", FValue::Ids({Company})}})).Id();
				const auto Order = [&](const char* Name, st_id Whose, st_id& Line)
				{
					const st_id Id = Base::Create(Env["sale.order"], Env.Vals({{"name", Name}, {"partner_id", FValue::Ref(Partner)}, {"user_id", FValue::Ref(Sam)}, {"company_id", FValue::Ref(Whose)}})).Id();
					Line = Base::Create(Env["sale.order.line"], Env.Vals({{"name", "line"}, {"order_id", FValue::Ref(Id)}, {"price", 5.0}})).Id();
					return Id;
				};
				Here = Order("O-here", Company, HereLine);
				There = Order("O-there", West, ThereLine);
				const auto Contact = [&](const char* Name, const std::vector<st_id>& Whose)
				{ return Base::Create(Env["res.partner"], Env.Vals({{"name", Name}, {"company_ids", FValue::Ids(Whose)}})).Id(); };
				OfHere = Contact("of here", {Company});
				OfBoth = Contact("of both", {Company, West});
				OfAll = Contact("of all", {});
				Env.Commit();
			});
		}
		// Runs `Body` as Ann working in these companies (none: in both of hers); nothing of it is kept.
		void AsAnn(const std::vector<st_id>& In, const std::function<void(FEnv&)>& Body) const
		{
			const Host::FEnvPtr Handle = Host::NewEnvAs(Ann);
			Core::WorkIn(Core::Owner(Handle.get()), In);
			FEnv Env(Handle.get());
			Body(Env);
		}
		// Changes the one line that limits Ann's role.
		void Change(std::initializer_list<std::pair<std::string_view, FValue>> Vals) const
		{
			AsSystem([&](FEnv& Env)
			{
				Base::Write(Env["res.groups.limit"].Browse({Limit}), Env.Vals(Vals));
				Env.Commit();
			});
		}
	};

	const char* const OutOfReach = "does not exist, or you may not";

	// Whether `Try` passes, leaving nothing behind; a refusal must be one of access.
	bool May(FEnv& Env, const std::function<void()>& Try)
	{
		try
		{
			Env.Atomic([&]
			{
				Try();
				throw FError("taken back");
			});
		}
		catch (const FAccessError&)
		{
			return false;
		}
		catch (const FError& Problem)
		{
			CHECK_EQ(std::string(Problem.what()), std::string("taken back"));
		}
		return true;
	}
	bool MayWrite(FEnv& Env, const char* Model, st_id Id)
	{
		return May(Env, [&]
		{ Base::Write(Env[Model].Browse({Id}), Env.Vals({{"name", "changed"}})); });
	}
} // namespace

static void CompanyRoleTests()
{
	Run("company roles: a role held in one company does nothing to the records of another", []
	{
		const FLimitWorld World;
		const auto Orders = [&](FEnv& Env)
		{ return Sorted(Base::Search(Env["sale.order"], FDomain{{"id", ST_IN, FValue::Ids({World.Here, World.There})}}).Ids()); };
		World.AsAnn({}, [&](FEnv& Env)
		{
			const auto Make = [&](st_id Company)
			{ return May(Env, [&]
			  { Base::Create(Env["sale.order"], Env.Vals({{"name", "new"}, {"partner_id", FValue::Ref(World.Partner)}, {"company_id", FValue::Ref(Company)}})); }); };
			const auto Delete = [&](const char* Model, st_id Id)
			{ return May(Env, [&]
			  { Base::Unlink(Env[Model].Browse({Id})); }); };
			CHECK_EQ(Orders(Env), Sorted({World.Here, World.There})); // looked at in both
			CHECK_EQ(Env["sale.order"].Browse({World.There}).Get("name").AsStr(), std::string_view("O-there"));
			CHECK(MayWrite(Env, "sale.order", World.Here) && !MayWrite(Env, "sale.order", World.There));
			CHECK(Make(World.Company) && !Make(World.West));
			CHECK(Delete("sale.order", World.Here) && !Delete("sale.order", World.There));
			CHECK_ACCESS(OutOfReach, Base::Write(Env["sale.order"].Browse({World.Here, World.There}), Env.Vals({{"name", "both"}})));
			// A line is of its order's company, which the rule of the lines says.
			CHECK(MayWrite(Env, "sale.order.line", World.HereLine) && !MayWrite(Env, "sale.order.line", World.ThereLine));
			CHECK(Delete("sale.order.line", World.HereLine) && !Delete("sale.order.line", World.ThereLine));
			// Nor is a record moved there, or through what it belongs to.
			const auto Move = [&](const char* Model, st_id Id, const char* Field, st_id To)
			{ return May(Env, [&]
			  { Base::Write(Env[Model].Browse({Id}), Env.Vals({{Field, FValue::Ref(To)}})); }); };
			CHECK(!Move("sale.order", World.Here, "company_id", World.West) && Move("sale.order", World.Here, "company_id", World.Company));
			CHECK(!Move("sale.order.line", World.HereLine, "order_id", World.There));
			CHECK_ACCESS(OutOfReach, Base::Write(Env["sale.order"].Browse({World.Here}), Env.Vals({{"company_id", FValue::Ref(World.West)}}))); // with nobody there to undo it
			CHECK_EQ(Env["sale.order"].Browse({World.Here}).Related("company_id").Id(), World.Company);
		});
		World.AsAnn({World.Company}, [&](FEnv& Env)
		{
			CHECK_EQ(Orders(Env), std::vector<st_id>{World.Here});
			CHECK(MayWrite(Env, "sale.order", World.Here) && !MayWrite(Env, "sale.order", World.There));
		});
		World.AsAnn({World.West}, [&](FEnv& Env)
		{
			CHECK_EQ(Orders(Env), std::vector<st_id>{World.There});
			CHECK_ACCESS("you may not write", Base::Write(Env["sale.order"].Browse({World.There}), Env.Vals({{"name", "x"}})));
			CHECK_ACCESS("you may not create", Base::Create(Env["sale.order"], Env.Vals({{"name", "x"}})));
		});
	});

	Run("company roles: what belongs to no company asks for the role in every company worked in, and what belongs to several in each of them", []
	{
		const FLimitWorld World;
		const auto Writes = [&](const std::vector<st_id>& In)
		{
			std::string Out;
			World.AsAnn(In, [&](FEnv& Env)
			{
				for (const st_id Contact : {World.OfHere, World.OfBoth, World.OfAll})
				{
					Out += MayWrite(Env, "res.partner", Contact) ? "yes " : "no ";
				}
			});
			return Out;
		};
		CHECK_EQ(Writes({World.Company}), std::string("yes no yes "));
		CHECK_EQ(Writes({World.Company, World.West}), std::string("yes no no "));
		CHECK_EQ(Writes({World.West, World.Company}), std::string("yes no no "));
		CHECK_EQ(Writes({World.West}), std::string("no no no "));
		World.AsAnn({World.Company}, [&](FEnv& Env)
		{ CHECK(!May(Env, [&]
		  { Base::Write(Env["res.partner"].Browse({World.OfHere}), Env.Vals({{"company_ids", FValue::Ids({World.Company, World.West})}})); })); });
	});

	Run("company roles: fields, menus and buttons kept for a role go by the companies worked in", []
	{
		const FLimitWorld World;
		const auto Says = [&](const std::vector<st_id>& In)
		{
			std::string Out;
			World.AsAnn(In, [&](FEnv& Env)
			{
				Core::FEnv* const Own = Core::Owner(Env.Raw());
				const Core::FModelClass* const Partners = Own->ModelRegistry->Get(Core::MakePermanentName("res.partner"));
				const auto Shown = [&](const char* Field)
				{ return Core::FieldShown(Own, Partners, Partners->Fields[static_cast<size_t>(Partners->Find(Core::MakePermanentName(Field)))]); };
				for (const bool bHolds : {Env.HasGroup("sale.group_sale_manager"), Env.Sudo().HasGroup("sale.group_sale_salesman"), Core::HoldsNamed(Own, {"sale.group_sale_manager"}), Core::HoldsNamed(Own, {"!sale.group_sale_manager"}), Core::HoldsAny(Own, {World.Manager}), Shown("t_remark"), Shown("t_house")})
				{
					Out += bHolds ? 'y' : '-';
				}
			});
			return Out;
		};
		CHECK_EQ(Says({World.Company}), std::string("yyy-yy-"));
		CHECK_EQ(Says({World.West}), std::string("---y--y"));
		CHECK_EQ(Says({World.Company, World.West}), std::string("----y--")); // a menu opens what is checked record by record
		CHECK_EQ(Says({}), Says({World.West, World.Company}));
		// A branch is shown what its parent shares, so a field kept for a role asks for it there too.
		st_id Branch = 0;
		AsSystem([&](FEnv& Env)
		{
			Branch = Base::Create(Env["res.company"], Env.Vals({{"name", "Branch"}, {"parent_id", FValue::Ref(World.West)}})).Id();
			Base::Write(Env["res.users"].Browse({World.Ann}), Env.Vals({{"company_ids", FValue::Ids({World.Company, World.West, Branch})}}));
			Env.Commit();
		});
		World.Change({{"company_ids", FValue::Ids({Branch})}});
		CHECK_EQ(Says({Branch}), std::string("yyy-y--"));
		World.Change({{"company_ids", FValue::Ids({Branch, World.West})}});
		CHECK_EQ(Says({Branch}), std::string("yyy-yy-"));
	});

	Run("company roles: a change counts at once, and a company that goes leaves a role that counts nowhere", []
	{
		const FLimitWorld World;
		const Server::FHeaders Ann = LogIn("ann", SalPw);
		const auto Write = [&](st_id Order)
		{ return On(Ann, "sale.order", "write", {{"ids", {Order}}, {"values", {{"name", "by request"}}}, {"context", {{"allowed_company_ids", {World.Company, World.West}}}}}).Status; };
		CHECK(Write(World.Here) == 200 && Write(World.There) == 403);
		World.Change({{"company_ids", FValue::Ids({World.West})}});
		CHECK(Write(World.Here) == 403 && Write(World.There) == 200);
		// A company put away and brought back is worked in as before, whoever asked in between and how.
		const auto PutAway = [&](bool bAway)
		{ AsSystem([&](FEnv& Env)
		  {
			  Base::Write(Env["res.company"].Browse({World.West}), Env.Vals({{"active", !bAway}}));
			  Env.Commit();
		  }); };
		PutAway(true);
		const FRemote Archived = On(Ann, "sale.order", "count", {{"context", {{"active_test", false}}}});
		CHECK_EQ(Archived.Status, 200);
		CHECK(On(Ann, "sale.order", "count", {{"context", {{"allowed_company_ids", {World.West}}}}}).Status == 403);
		PutAway(false);
		CHECK(Write(World.Here) == 403 && Write(World.There) == 200);
		World.Change({{"company_ids", FValue::Ids({World.Far})}});
		CHECK(Write(World.Here) == 403 && Write(World.There) == 403);
		AsSystem([&](FEnv& Env)
		{
			Base::Write(Env["res.company"].Browse({World.Far}), Env.Vals({{"active", false}}));
			Env.Commit();
		});
		CHECK(Write(World.Here) == 403 && Write(World.There) == 403);
		AsSystem([&](FEnv& Env)
		{
			Base::Unlink(Env["res.company"].Browse({World.Far}));
			Env.Commit();
		});
		CHECK(Write(World.Here) == 403 && Write(World.There) == 403);
		AsSystem([&](FEnv& Env)
		{
			Base::Unlink(Env["res.groups.limit"].Browse({World.Limit}));
			Env.Commit();
		});
		CHECK(Write(World.Here) == 200 && Write(World.There) == 200);
	});

	Run("company roles: what a role forbids, and the rules it switches on, hold in its companies alone", []
	{
		const FLimitWorld World;
		st_id Careful = 0;
		AsSystem([&](FEnv& Env)
		{
			// The manager everywhere, but in West no order is deleted, and no confirmed one touched.
			Careful = Base::Create(Env["res.groups"], Env.Vals({{"name", "Careful"}, {"forbid_rule_ids", FValue::Ids({Env.Ref("sale.sale_order_confirmed").Id()})}, {"session_days", int64_t(2)}})).Id();
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "never"}, {"model_id", FValue::Ref(Env.Ref("sale.model_sale_order").Id())}, {"group_id", FValue::Ref(Careful)}, {"mode", "forbid"}, {"perm_unlink", true}}));
			Base::Write(Env["res.users"].Browse({World.Ann}), Env.Vals({{"group_ids", FValue::Ids({World.Viewer, World.Manager, Careful})}}));
			Base::Write(Env["sale.order"].Browse({World.Here, World.There}), Env.Vals({{"state", "sale"}}));
			Env.Commit();
		});
		World.Change({{"group_id", FValue::Ref(Careful)}, {"company_ids", FValue::Ids({World.West})}});
		World.AsAnn({}, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"];
			CHECK(MayWrite(Env, "sale.order", World.Here) && !MayWrite(Env, "sale.order", World.There));
			CHECK(May(Env, [&]
			{ Base::Unlink(Orders.Browse({World.Here})); }));
			Base::Write(Env.Sudo()["sale.order"].Browse({World.There}), Env.Vals({{"state", "draft"}}));
			CHECK(MayWrite(Env, "sale.order", World.There));
			CHECK(!May(Env, [&]
			{ Base::Unlink(Orders.Browse({World.There})); }));
		});
		CHECK_EQ(Core::Auth::SessionLife(World.Ann), int64_t(2 * 24 * 3600)); // a login is one, wherever its person works
	});

	Run("company roles: only who manages users limits a role, never one that manages users, and a copy of a person is held to the same", []
	{
		const FLimitWorld World;
		const Server::FHeaders Ann = LogIn("ann", SalPw), Eva = LogIn("eva", EvaPw);
		CHECK_EQ(On(Ann, "res.groups.limit", "search_read").Status, 404);
		CHECK_EQ(On(Ann, "res.groups.limit", "unlink", {{"ids", {World.Limit}}}).Status, 404);
		CHECK_EQ(On(Eva, "res.users", "write", {{"ids", {World.Ann}}, {"values", {{"role_limit_ids", {{0, 0, {{"group_id", World.Viewer}, {"company_ids", {World.West}}}}}}}}}).Status, 200);
		const FRemote Twice = On(Eva, "res.groups.limit", "create", {{"values", {{"user_id", World.Ann}, {"group_id", World.Viewer}, {"company_ids", {World.West}}}}, {"context", {{"lang", "fr"}}}});
		CHECK(Twice.Status == 422 && Has(Twice.Body.dump(), "une ligne pour cette personne"));
		World.AsAnn({}, [&](FEnv& Env)
		{
			CHECK(MayWrite(Env, "sale.order", World.Here)); // the manager's role reads them too
			CHECK_EQ(Sorted(Base::Search(Env["sale.order"], FDomain{{"id", ST_IN, FValue::Ids({World.Here, World.There})}}).Ids()), Sorted({World.Here, World.There}));
		});
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Limits = Env["res.groups.limit"], Roles = Env["res.groups"];
			const auto Limited = [&](st_id Role, const std::vector<st_id>& Companies)
			{ Env.Atomic([&]
			  { Base::Create(Limits, Env.Vals({{"user_id", FValue::Ref(World.Sal)}, {"group_id", FValue::Ref(Role)}, {"company_ids", FValue::Ids(Companies)}})); }); };
			const st_id Managers = Env.Ref("base.group_erp_manager").Id(), Settings = Env.Ref("base.group_system").Id();
			const st_id Clerk = Base::Create(Roles, Env.Vals({{"name", "Clerk"}})).Id(), Chief = Base::Create(Roles, Env.Vals({{"name", "Chief"}, {"implied_ids", FValue::Ids({World.Viewer})}})).Id();
			const FRecordset Row = Base::Create(Env["ir.model.access"], Env.Vals({{"name", "people"}, {"model_id", FValue::Ref(Env.Ref("base.model_res_users").Id())}, {"group_id", FValue::Ref(Clerk)}, {"perm_read", true}, {"perm_create", true}}));
			Base::Write(Env["res.users"].Browse({World.Sal}), Env.Vals({{"group_ids", FValue::Ids({Managers, Settings, Clerk, Chief})}}));
			CHECK_ERROR("this line would limit nothing", Limited(World.Viewer, {World.West})); // it comes with Chief
			Base::Write(Env["res.users"].Browse({World.Sal}), Env.Vals({{"group_ids", FValue::Ids({Managers, Settings, Clerk, World.Viewer})}}));
			// Whoever may change who may do what could free themselves: such a role is not limited, by whatever name.
			CHECK_ERROR("it cannot count in some companies only", Limited(Clerk, {World.West}));
			Base::Write(Row, Env.Vals({{"perm_create", false}}));
			Limited(Clerk, {World.West});
			for (const char* May : {"perm_write", "perm_create", "perm_unlink"})
			{
				CHECK_ERROR("it cannot count in some companies only", Env.Atomic([&]
				{ Base::Write(Row, Env.Vals({{May, true}})); }));
			}
			CHECK_ERROR("it cannot count in some companies only", Limited(Managers, {World.West}));
			CHECK_ERROR("it cannot count in some companies only", Limited(Settings, {World.West}));
			CHECK_ERROR("Say in which companies the role counts", Limited(World.Viewer, {}));
			Limited(World.Viewer, {World.West});
			CHECK_ERROR("a line for this person already", Limited(World.Viewer, {World.Far}));
			// Nor does a role that is limited somewhere come to manage users, from either side.
			CHECK_ERROR("it cannot count in some companies only", Env.Atomic([&]
			{ Base::Write(Roles.Browse({World.Viewer}), Env.Vals({{"implied_ids", FValue::Ids({Managers})}})); }));
			CHECK_ERROR("it cannot count in some companies only", Env.Atomic([&]
			{ Base::Create(Roles, Env.Vals({{"name", "Above"}, {"implied_ids", FValue::Ids({Managers})}, {"implied_by_ids", FValue::Ids({World.Viewer})}})); }));
			// Nor does one come along with another role that counts everywhere, whichever came first.
			const FRecordset Sal = Env["res.users"].Browse({World.Sal});
			const auto Holds = [&](const std::vector<st_id>& Given)
			{ Env.Atomic([&]
			  { Base::Write(Sal, Env.Vals({{"group_ids", FValue::Ids(Given)}})); }); };
			CHECK_ERROR("as it comes with their role 'Chief'", Holds({Managers, Settings, Clerk, World.Viewer, Chief}));
			CHECK_ERROR("as it comes with their role 'Chief'", Env.Atomic([&]
			{ Base::Write(Roles.Browse({Chief}), Env.Vals({{"user_ids", FValue::Ids({World.Sal})}})); }));
			Base::Unlink(Base::Search(Limits, FDomain{{"user_id", ST_EQ, FValue::Ref(World.Sal)}, {"group_id", ST_EQ, FValue::Ref(World.Viewer)}}));
			Holds({Managers, Settings, Clerk, World.Viewer, Chief});
			CHECK_ERROR("as it comes with their role 'Chief'", Limited(World.Viewer, {World.West}));
			Limited(Chief, {World.West});
			Limited(World.Viewer, {World.Far}); // both are limited: it counts in either's companies
			const FRecordset Copy = Base::Copy(Env["res.users"].Browse({World.Ann}), Env.Vals({{"login", "ann2"}}));
			CHECK_EQ(Copy.Related("role_limit_ids").Num(), 2u);
			CHECK_EQ(Copy.Related("role_limit_ids").Mapped("company_ids").Num(), 2u);
		});
	});

	Run("company roles: a copy of a role has the same people, held to the same companies", []
	{
		const FLimitWorld World;
		const FRemote Copied = On(LogIn("eva", EvaPw), "res.groups", "copy", {{"ids", {World.Manager}}});
		CHECK_EQ(Copied.Status, 200);
		AsSystem([&](FEnv& Env)
		{
			const FRecordset Copy = Env["res.groups"].Browse({Copied.Body["ids"][0].get<st_id>()});
			CHECK(Copy.Related("user_ids").Contains(World.Ann));
			CHECK_EQ(Copy.Related("limit_ids").Num(), 1u);
			CHECK_EQ(Copy.Related("limit_ids").Related("company_ids").Ids(), std::vector<st_id>{World.Company});
		});
		World.AsAnn({}, [&](FEnv& Env)
		{ CHECK(MayWrite(Env, "sale.order", World.Here) && !MayWrite(Env, "sale.order", World.There)); });
	});

	Run("company roles: work done for a company asks for the roles that count there, though it is not ticked", []
	{
		const FLimitWorld World;
		World.AsAnn({World.Company}, [&](FEnv& Env)
		{
			CHECK(Env.HasGroup("sale.group_sale_manager"));
			{
				const auto Scope = Env.WithCompany(Env["res.company"].Browse({World.West}));
				CHECK(!Env.HasGroup("sale.group_sale_manager") && !MayWrite(Env, "res.partner", World.OfAll));
			}
			const auto Scope = Env.WithCompany(Env["res.company"].Browse(nullptr, 0)); // for none
			CHECK(Env.HasGroup("sale.group_sale_manager"));
		});
		// A setting of a company is that company's: the one ticked does not stand in for it.
		st_id Keeper = 0;
		AsSystem([&](FEnv& Env)
		{
			Keeper = Base::Create(Env["res.groups"], Env.Vals({{"name", "Keeper"}})).Id();
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "settings"}, {"model_id", FValue::Ref(Env.Ref("base.model_res_config_settings").Id())}, {"group_id", FValue::Ref(Keeper)}, {"perm_read", true}, {"perm_write", true}}));
			Base::Write(Env["res.users"].Browse({World.Ann}), Env.Vals({{"group_ids", FValue::Ids({World.Viewer, Keeper})}}));
			Env.Commit();
		});
		World.Change({{"group_id", FValue::Ref(Keeper)}});
		const auto Keeps = [&](st_id For)
		{
			bool bMay = false;
			World.AsAnn({World.Company}, [&](FEnv& Env)
			{
				const auto Scope = Env.WithCompany(Env["res.company"].Browse({For}));
				bMay = May(Env, [&]
				{ Env["res.config.settings"].CheckAccess(EPerm::Write); });
			});
			return bMay;
		};
		CHECK(Keeps(World.Company) && !Keeps(World.West));
	});

	Run("company roles: a refusal does not tell that a record is also a hidden company's", []
	{
		const FLimitWorld World;
		st_id WithFar = 0, BothFar = 0;
		AsSystem([&](FEnv& Env)
		{
			const auto Contact = [&](const std::vector<st_id>& Whose)
			{ return Base::Create(Env["res.partner"], Env.Vals({{"name", "shared"}, {"company_ids", FValue::Ids(Whose)}})).Id(); };
			WithFar = Contact({World.Company, World.Far});
			BothFar = Contact({World.West, World.Far});
			Env.Commit();
		});
		World.AsAnn({}, [&](FEnv& Env)
		{
			CHECK(MayWrite(Env, "res.partner", WithFar) && MayWrite(Env, "res.partner", World.OfHere));
			CHECK(!MayWrite(Env, "res.partner", BothFar));
		});
		// What is shared by a company above theirs is asked of the roles that count there.
		st_id Branch = 0, Shared = 0;
		AsSystem([&](FEnv& Env)
		{
			Branch = Base::Create(Env["res.company"], Env.Vals({{"name", "Branch"}, {"parent_id", FValue::Ref(World.Far)}})).Id();
			Shared = Base::Create(Env["res.partner"], Env.Vals({{"name", "from above"}, {"company_ids", FValue::Ids({World.Far})}})).Id();
			Base::Write(Env["res.users"].Browse({World.Ann}), Env.Vals({{"company_ids", FValue::Ids({World.Company, Branch})}}));
			Env.Commit();
		});
		World.Change({{"company_ids", FValue::Ids({Branch})}});
		World.AsAnn({Branch}, [&](FEnv& Env)
		{ CHECK(Env["res.partner"].Browse({Shared}).Get("name").AsStr() == "from above" && !MayWrite(Env, "res.partner", Shared)); });
		World.Change({{"company_ids", FValue::Ids({Branch, World.Far})}});
		World.AsAnn({Branch}, [&](FEnv& Env)
		{ CHECK(MayWrite(Env, "res.partner", Shared)); });
	});

	Run("company roles: a record whose company cannot be told asks for the role in every company worked in", []
	{
		const FLimitWorld World;
		st_id Unsent = 0, Sent = 0;
		AsSystem([&](FEnv& Env)
		{
			for (const st_id Role : {World.Viewer, World.Manager})
			{
				Base::Create(Env["ir.model.access"], Env.Vals({{"name", "parcels"}, {"model_id", FValue::Ref(Env.Ref("thide.model_t_parcel").Id())}, {"group_id", FValue::Ref(Role)}, {"perm_read", true}, {"perm_write", Role == World.Manager}}));
			}
			Unsent = Base::Create(Env["t.parcel"], Env.Vals({{"name", "loose"}})).Id();
			Sent = Base::Create(Env["t.parcel"], Env.Vals({{"name", "sent"}, {"order_id", FValue::Ref(World.Here)}})).Id();
			Env.Commit();
		});
		World.AsAnn({}, [&](FEnv& Env)
		{
			CHECK_EQ(Base::SearchCount(Env["t.parcel"], FDomain()), int64_t(2));
			CHECK(!MayWrite(Env, "t.parcel", Unsent) && MayWrite(Env, "t.parcel", Sent));
		});
		World.AsAnn({World.Company}, [&](FEnv& Env)
		{ CHECK(MayWrite(Env, "t.parcel", Unsent)); });
	});

	Run("company roles: batches keep to the companies ticked, and a check of records looks at those records", []
	{
		const FLimitWorld World;
		World.AsAnn({World.Company}, [&](FEnv& Env)
		{
			std::vector<st_id> Met;
			Env["sale.order"].ForEachBatch(FDomain{{"id", ST_IN, FValue::Ids({World.Here, World.There})}}, 10, [&](const FRecordset& Batch)
			{ Met = Batch.Ids(); });
			CHECK_EQ(Met, std::vector<st_id>{World.Here});
		});
		World.AsAnn({}, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"];
			Orders.CheckAccess(EPerm::Write);
			Orders.Browse({World.Here}).CheckAccess(EPerm::Write);
			Orders.Browse({World.Here, World.There}).CheckAccess(EPerm::Read);
			CHECK_ACCESS(OutOfReach, Orders.Browse({World.Here, World.There}).CheckAccess(EPerm::Write));
		});
		// The companies of one call of a batch are not the next one's.
		const auto Read = [&](st_id Order, const std::vector<st_id>& In)
		{
			FJsonDoc Params{{"ids", {Order}}, {"fields", {"name"}}};
			if (!In.empty())
			{
				Params["context"] = {{"allowed_company_ids", In}};
			}
			return FJsonDoc{{"jsonrpc", "2.0"}, {"id", In.size()}, {"method", "sale.order.read"}, {"params", Params}};
		};
		const FRemote Both = AskAs(LogIn("ann", SalPw), "POST", "/api/rpc/atomic", FJsonDoc::array({Read(World.There, {World.West}), Read(World.There, {})}));
		CHECK(!Has(Both.Body.dump(), "O-there"));
		CHECK(Has(Both.Body[1]["error"]["message"], OutOfReach));
	});

	Run("company roles: with one company worked in by everybody, the role counts where its person is", []
	{
		const FLimitWorld World;
		MultiCompany(false);
		World.AsAnn({}, [&](FEnv& Env)
		{ CHECK(Env.HasGroup("sale.group_sale_manager") && MayWrite(Env, "sale.order", World.Here) && MayWrite(Env, "res.partner", World.OfAll)); });
		World.Change({{"company_ids", FValue::Ids({World.West})}});
		World.AsAnn({}, [&](FEnv& Env)
		{ CHECK(!Env.HasGroup("sale.group_sale_manager") && !MayWrite(Env, "sale.order", World.Here) && !MayWrite(Env, "res.partner", World.OfAll)); });
	});
}

static const FArea GArea("company roles", {}, []
{ CompanyRoleTests(); });
