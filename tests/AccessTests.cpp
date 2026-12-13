// What a user may do and see, tried through every way in to a record.
#include "Harness.h"

using namespace Strata;

// A vault with an owner, values that may be empty, and notes pointing at it: for rules over
// empty values, and for a link to a record the rules hide. It has no access rows, so only
// administrators reach it; the rules hold for them like for anyone.
struct FTVault : TModel<FTVault>
{
	static constexpr auto _name = "t.vault";
	static constexpr auto _description = "Vault";

	FChar Name = Char("name");
	FChar Tag = Char("tag");
	FChar Mark = Char("mark");
	FMany2one OwnerId = Many2one("owner_id", "res.users");
	FOne2many NoteIds = One2many("note_ids", "t.note", "vault_id");

	FRecordRule NotSecret = Rule("t_vault_not_secret", NSLOCTEXT("TVault", "NotSecret", "Vaults not tagged secret"), FDomain{{"tag", ST_NE, "secret"}}).Global();
	FRecordRule Own = Rule("t_vault_own", NSLOCTEXT("TVault", "Own", "The user's own vaults"), FDomain{{"owner_id", ST_EQ, Strata::UserId}}).OnFor({"base.group_user"});
	FRecordRule Marked = Rule("t_vault_marked", NSLOCTEXT("TVault", "Marked", "Vaults marked x"), FDomain{{"mark", ST_EQ, "x"}}).ForbidFor({"base.group_erp_manager"});
};
struct FTNote : TModel<FTNote>
{
	static constexpr auto _name = "t.note";
	static constexpr auto _description = "Note";

	FChar Name = Char("name");
	FMany2one VaultId = Many2one("vault_id", "t.vault");
};
// A badge is its contact's alone: a rule over the user's own contact.
struct FTBadge : TModel<FTBadge>
{
	static constexpr auto _name = "t.badge";
	static constexpr auto _description = "Badge";

	FMany2one ContactId = Many2one("contact_id", "res.partner");

	FRecordRule Theirs = Rule("t_badge_theirs", NSLOCTEXT("TVault", "Theirs", "The user's own badge"), FDomain{{"contact_id", ST_EQ, Strata::UserPartner}}).Global();
};
STRATA_STATIC_APP(AppTvault, "tvault", "1.0", "")
{
	App.Register<FTNote, FTVault, FTBadge>();
}

// What the tests of hidden things add to a contact: a remark with a default, kept for the sales
// roles, and the parent's remark read through the link, which is kept with it. Then three fields
// kept from roles ("!"): from the sales roles, from the sales administrator among the sales
// roles, and from a role nobody holds. And a model whose records have several companies.
STRATA_STATIC_APP(AppThide, "thide", "1.0", "sale")
{
	App.Extend("res.partner").Field("t_remark", Char().Default("in house").Groups("sale.group_sale_salesman")).Field("t_parent_remark", Related("parent_id.t_remark"));
	App.Extend("res.partner").Field("t_house", Char().Groups("!sale.group_sale_salesman")).Field("t_floor", Char().Groups("sale.group_sale_salesman, ! sale.group_sale_manager")).Field("t_open", Char().Groups("!sale.group_no_such"));
	App.Extend("res.partner").Field("t_job", Many2one("ir.cron")); // a link to records only an administrator may read
	// A record of several companies with a link that must stay inside them.
	App.Model("t.shared").Field("name", Char()).Field("company_ids", Many2many("res.company")).Field("partner_id", Many2one("res.partner").CheckCompany());
}

// The ids of the sales world the tests below start from: two companies, one customer, four
// orders (the salesperson's own, a colleague's, nobody's, and one of the other company), and a
// user for each kind of reach.
struct FSalesWorld
{
	st_id CompanyA = 0, CompanyB = 0, Partner = 0;
	st_id Sal = 0, Sam = 0, Lea = 0, Max = 0, Bob = 0, Duo = 0, Nia = 0; // salespeople, all-documents, manager, the other company's, both companies, no role
	st_id Own = 0, Other = 0, Nobody = 0, Abroad = 0;                    // orders: Sal's, Sam's, nobody's (company A), Bob's (company B)
	st_id Salesman = 0, AllDocs = 0, Manager = 0, OrderModel = 0;        // roles and sale.order's ir.model row
};

static void EnforcementTests()
{

	// Runs `Body` as that user, or as the system, in an environment of its own.
	const auto As = [](st_id Uid, const std::function<void(FEnv&)>& Body)
	{
		auto Handle = Host::NewEnvAs(Uid);
		FEnv Env(Handle.get());
		Body(Env);
	};
	const auto AsSystem = [](const std::function<void(FEnv&)>& Body)
	{
		auto Handle = Host::NewEnv();
		FEnv Env(Handle.get());
		Body(Env);
	};
	const auto MakeUser = [](FEnv& Env, const char* Login, const std::vector<st_id>& Roles, st_id Company, const std::vector<st_id>& Companies)
	{
		return Base::Create(Env["res.users"], Env.Vals({{"name", Login}, {"login", Login}, {"group_ids", FValue::Ids(Roles)}, {"company_id", FValue::Ref(Company)}, {"company_ids", FValue::Ids(Companies)}})).Id();
	};
	const auto MakeOrder = [](FEnv& Env, const char* Name, st_id Partner, st_id User, st_id Company, double Extra, std::initializer_list<double> Prices)
	{
		const FRecordset Order = Base::Create(Env["sale.order"], Env.Vals({{"name", Name}, {"partner_id", FValue::Ref(Partner)}, {"user_id", User ? FValue::Ref(User) : FValue()}, {"company_id", FValue::Ref(Company)}, {"amount", Extra}}));
		for (const double Price : Prices)
		{
			Base::Create(Env["sale.order.line"], Env.Vals({{"name", "line"}, {"order_id", FValue::Ref(Order.Id())}, {"price", Price}}));
		}
		return Order.Id();
	};
	const auto Build = [&](const char* Name)
	{
		FSalesWorld W;
		if (!Start(Storage(Name)) || !Install({"sale", "loyalty", "tvault"}))
		{
			throw FError("the sales world could not be set up");
		}
		MultiCompany(true); // with it off everyone works in one company, whatever else is theirs
		AsSystem([&](FEnv& Env)
		{
			W.CompanyA = Env.Ref("base.main_company").Id();
			W.CompanyB = Cast<FResCompany>(Env["res.company"]).Create({{"name", "Branch"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}}).Id();
			W.Salesman = Env.Ref("sale.group_sale_salesman").Id();
			W.AllDocs = Env.Ref("sale.group_sale_salesman_all_leads").Id();
			W.Manager = Env.Ref("sale.group_sale_manager").Id();
			W.OrderModel = Env.Ref("sale.model_sale_order").Id();
			W.Partner = Base::Create(Env["res.partner"], Env.Vals({{"name", "Customer"}, {"credit_limit", 5000.0}})).Id();
			W.Sal = MakeUser(Env, "sal", {W.Salesman}, W.CompanyA, {W.CompanyA});
			W.Sam = MakeUser(Env, "sam", {W.Salesman}, W.CompanyA, {W.CompanyA});
			W.Lea = MakeUser(Env, "lea", {W.AllDocs}, W.CompanyA, {W.CompanyA});
			W.Max = MakeUser(Env, "max", {W.Manager}, W.CompanyA, {W.CompanyA});
			W.Bob = MakeUser(Env, "bob", {W.Salesman}, W.CompanyB, {W.CompanyB});
			W.Duo = MakeUser(Env, "duo", {W.AllDocs}, W.CompanyA, {W.CompanyA, W.CompanyB});
			W.Nia = MakeUser(Env, "nia", {}, W.CompanyA, {W.CompanyA});
			W.Own = MakeOrder(Env, "O-own", W.Partner, W.Sal, W.CompanyA, 0, {10, 5});
			W.Other = MakeOrder(Env, "O-other", W.Partner, W.Sam, W.CompanyA, 900, {100});
			W.Nobody = MakeOrder(Env, "O-nobody", W.Partner, 0, W.CompanyA, 0, {7});
			W.Abroad = MakeOrder(Env, "O-abroad", W.Partner, W.Bob, W.CompanyB, 0, {1000});
			Env.Commit();
		});
		return W;
	};
	// A role an administrator made: built on `Bases`, with one access row on sale.order in `Mode` for `Perm`.
	const auto MakeRole = [](FEnv& Env, const FSalesWorld& W, const char* Name, const std::vector<st_id>& Bases, const char* Mode, const char* Perm)
	{
		const st_id Role = Base::Create(Env["res.groups"], Env.Vals({{"name", Name}, {"implied_ids", FValue::Ids(Bases)}})).Id();
		if (Mode)
		{
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", Name}, {"model_id", FValue::Ref(W.OrderModel)}, {"group_id", FValue::Ref(Role)}, {"mode", Mode}, {"perm_read", false}, {"perm_write", false}, {"perm_create", false}, {"perm_unlink", false}, {Perm, true}}));
		}
		return Role;
	};
	// The orders a user's search finds.
	const auto Finds = [&](st_id Uid)
	{
		std::vector<st_id> Ids;
		As(Uid, [&](FEnv& Env)
		{ Ids = Sorted(Base::Search(Env["sale.order"], FDomain()).Ids()); });
		return Ids;
	};
	const std::string OutOfReach = "does not exist, or you may not";

	Run("access: a user with no role is refused every way in, and a model nobody is given is the administrators' alone (A1, A2)", [&]
	{
		const FSalesWorld W = Build("norole");
		As(W.Nia, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"], One = Orders.Browse({W.Own});
			CHECK_ACCESS("you may not read Sales order records (sale.order)", Base::Search(Orders, FDomain()));
			CHECK_ACCESS("you may not read", Base::SearchCount(Orders, FDomain()));
			CHECK_ACCESS("you may not read", One.Get("name"));
			CHECK_ACCESS("you may not read", One.Get(Sale::Amount));
			CHECK_ACCESS("you may not read", One.Get("total_amount"));
			CHECK_ACCESS("you may not read", One.Get("partner_email"));
			CHECK_ACCESS("you may not read", One.Related("line_ids"));
			CHECK_ACCESS("you may not read", One.Related("partner_id"));
			CHECK_ACCESS("you may not read", One.Sum(Sale::Amount));
			CHECK_ACCESS("you may not read", Orders.ReadGroup(FDomain(), {}, {"__count"}));
			CHECK_ACCESS("you may not read", Orders.ForEachBatch(FDomain(), 10, [](const FRecordset&) {}));
			CHECK_ACCESS("you may not read", Base::NameSearch(Orders, "O", FDomain(), 10));
			CHECK_ACCESS("you may not read", One.Exists());
			CHECK_ACCESS("you may not", Base::Create(Orders, Env.Vals({{"partner_id", FValue::Ref(W.Partner)}})));
			CHECK_ACCESS("you may not create", Orders.CreateMany({Env.Vals({{"name", "X"}, {"partner_id", FValue::Ref(W.Partner)}})}));
			CHECK_ACCESS("you may not write", Base::Write(One, Env.Vals({{"amount", 1.0}})));
			CHECK_ACCESS("you may not unlink", Base::Unlink(One));
			CHECK_ACCESS("you may not", Base::Copy(One, Env.Vals({})));
			CHECK_ACCESS("you may not", Sale::Confirm(One));
			CHECK_ACCESS("you may not", Sale::Total(One));
			CHECK_ACCESS("(res.partner)", Env["res.partner"].Browse({W.Partner}).Get("name"));
			CHECK_ACCESS("(sale.order.line)", Base::Search(Env["sale.order.line"], FDomain{{"order_id.name", ST_EQ, "O-own"}}));
		});
		// Nothing the refused calls tried was kept.
		AsSystem([&](FEnv& Env)
		{
			CHECK_EQ(Base::SearchCount(Env["sale.order"], FDomain()), int64_t(4));
			CHECK_EQ(Env["sale.order"].Browse({W.Own}).Get("amount").AsFloat(), 0.0);
		});
		// Scheduled jobs and the test's vaults have no access rows: an administrator works with
		// them, nobody else does, whatever else they may do.
		As(2, [&](FEnv& Env)
		{
			CHECK(Base::SearchCount(Env["ir.cron"], FDomain()) >= 0);
			CHECK(!Base::Create(Env["t.note"], Env.Vals({{"name", "an administrator's"}})).IsEmpty());
		});
		for (const st_id Uid : {W.Lea, W.Max})
		{
			As(Uid, [&](FEnv& Env)
			{
				CHECK_ACCESS("(ir.cron)", Base::Search(Env["ir.cron"], FDomain()));
				CHECK_ACCESS("you may not create Note records (t.note)", Base::Create(Env["t.note"], Env.Vals({{"name", "x"}})));
				CHECK_ACCESS("(ir.model.data)", Base::Search(Env["ir.model.data"], FDomain()));
				CHECK(!Env.Ref("base.main_company").IsEmpty()); // an external id is still found: the lookup is the system's
			});
		}
	});

	Run("access: records the rules hide are in no search, count, sum, batch or name search, and each company's stay its own (B1, B11, X2)", [&]
	{
		const FSalesWorld W = Build("hidden");
		CHECK_EQ(Finds(W.Sal), Sorted({W.Own, W.Nobody})); // their own, and nobody's
		CHECK_EQ(Finds(W.Sam), Sorted({W.Other, W.Nobody}));
		CHECK_EQ(Finds(W.Lea), Sorted({W.Own, W.Other, W.Nobody})); // all of company A
		CHECK_EQ(Finds(W.Max), Sorted({W.Own, W.Other, W.Nobody}));
		CHECK_EQ(Finds(W.Bob), (std::vector<st_id>{W.Abroad}));               // company B's salesperson: nothing of A
		CHECK_EQ(Finds(W.Duo), Sorted({W.Own, W.Other, W.Nobody, W.Abroad})); // works in both
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"];
			CHECK_EQ(Base::SearchCount(Orders, FDomain()), int64_t(2));
			const auto Total = Orders.ReadGroup(FDomain(), {}, {"__count", "total_amount:sum"});
			CHECK_EQ(Total.size(), size_t(1));
			CHECK_EQ(Total[0][0].AsInt(), int64_t(2));
			CHECK_EQ(Total[0][1].AsFloat(), 22.0);
			CHECK_EQ(Orders.ReadGroup(FDomain(), {"user_id"}, {"__count"}).size(), size_t(2));
			uint32_t Batched = 0;
			Orders.ForEachBatch(FDomain(), 1, [&](const FRecordset& Batch)
			{
				Batched += Batch.Num();
				CHECK(!Batch.Contains(W.Other) && !Batch.Contains(W.Abroad));
			});
			CHECK_EQ(Batched, 2u);
			CHECK_EQ(Sorted(Base::NameSearch(Orders, "O-", FDomain(), 100).Ids()), Sorted({W.Own, W.Nobody}));
			// Asking for a hidden record by what it is finds nothing.
			CHECK(Base::Search(Orders, FDomain{{"id", ST_EQ, static_cast<int64_t>(W.Other)}}).IsEmpty());
			CHECK(Base::Search(Orders, FDomain{{"name", ST_EQ, "O-other"}}).IsEmpty());
			CHECK(Base::Search(Orders, FDomain{{"id", ST_IN, FValue::Ids({W.Other, W.Abroad})}}.WithArchived()).IsEmpty());
			CHECK(Base::Search(Orders, FDomain{{"user_id", ST_EQ, FValue::Ref(W.Sam)}} || FDomain{{"company_id", ST_EQ, FValue::Ref(W.CompanyB)}}).IsEmpty());
			CHECK_EQ(Base::SearchCount(Orders, !FDomain{{"id", ST_EQ, static_cast<int64_t>(W.Own)}}), int64_t(1));
			CHECK_EQ(Base::SearchCount(Env["sale.order.line"], FDomain()), int64_t(3)); // a line goes with its order
		});
		// The context's company must be one of the user's; with it, the same records are seen.
		As(W.Duo, [&](FEnv& Env)
		{
			const FContextScope Scope = Env.WithContext({{"company_id", FValue::Ref(W.CompanyB)}});
			CHECK_EQ(Base::SearchCount(Env["sale.order"], FDomain()), int64_t(4));
		});
		// The loyalty app's rule, as its library declares it: a card is seen by who handed it out.
		st_id Theirs = 0, Mine = 0, Loy = 0;
		AsSystem([&](FEnv& Env)
		{
			Theirs = Base::Create(Env["loyalty.card"], Env.Vals({{"name", "Cy"}, {"points", 5}})).Id();
			Loy = MakeUser(Env, "loy", {Env.Ref("loyalty.group_loyalty_user").Id()}, W.CompanyA, {W.CompanyA});
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{ CHECK_ACCESS("(loyalty.card)", Base::Search(Env["loyalty.card"], FDomain())); });
		As(Loy, [&](FEnv& Env)
		{
			const FRecordset Cards = Env["loyalty.card"];
			Mine = Base::Create(Cards, Env.Vals({{"name", "Lo"}, {"points", 3}})).Id();
			Env.Commit();
			CHECK_EQ(Base::Search(Cards, FDomain()).Ids(), (std::vector<st_id>{Mine}));
			CHECK_EQ(std::string(Cards.Browse({Mine}).Get("label").AsStr()), std::string("Lo (3)"));
			CHECK_ACCESS(OutOfReach, Cards.Browse({Theirs}).Get("points"));
			// A search on a model they may read (contacts) cannot look into one they may not (orders).
			CHECK_ERROR("model 'res.partner' has no field 'order_ids'", Base::Search(Env["res.partner"], FDomain{{"order_ids.name", ST_EQ, "O-own"}}));
			CHECK_ACCESS(OutOfReach, Base::Write(Cards.Browse({Theirs}), Env.Vals({{"points", 99}})));
		});
		As(2, [&](FEnv& Env)
		{ CHECK_EQ(Sorted(Base::Search(Env["loyalty.card"], FDomain()).Ids()), Sorted({Theirs, Mine})); });
	});

	Run("access: reading a hidden record by its id is refused like reading one that does not exist; holding it is not (B2)", [&]
	{
		const FSalesWorld W = Build("byid");
		const auto Without = [](std::string Text, st_id Id)
		{
			const std::string Number = "(" + std::to_string(Id) + ")";
			const size_t At = Text.find(Number);
			return At == std::string::npos ? Text : Text.replace(At, Number.size(), "(#)");
		};
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"];
			const FRecordset Both = Orders.Browse({W.Own, W.Other}); // holding a hidden record refuses nothing
			CHECK_EQ(Both.Num(), 2u);
			CHECK_EQ(std::string(Both[0].Get("name").AsStr()), std::string("O-own"));
			std::string Hidden, Missing;
			try
			{
				Both[1].Get("name");
			}
			catch (const FAccessError& Why)
			{
				Hidden = Why.what();
			}
			try
			{
				Orders.Browse({999999}).Get("name");
			}
			catch (const FAccessError& Why)
			{
				Missing = Why.what();
			}
			CHECK(!Hidden.empty() && Hidden.find("O-other") == std::string::npos);
			CHECK_EQ(Without(Hidden, W.Other), Without(Missing, 999999));
			CHECK_EQ(Orders.Browse({W.Other, 999999, W.Own}).Exists().Ids(), (std::vector<st_id>{W.Own}));
			// Every way of reading one value of it.
			const FRecordset Theirs = Both[1];
			CHECK_ACCESS(OutOfReach, Theirs.Get(Sale::Amount));
			CHECK_ACCESS(OutOfReach, Theirs.Get("total_amount"));  // stored, worked out
			CHECK_ACCESS(OutOfReach, Theirs.Get("partner_email")); // read through a link
			CHECK_ACCESS(OutOfReach, Theirs.Get("user_id"));
			CHECK_ACCESS(OutOfReach, Theirs.Related("line_ids"));
			CHECK_ACCESS(OutOfReach, Theirs.Related("partner_id"));
			CHECK_ACCESS(OutOfReach, Theirs.Get("line_ids"));
			CHECK_ACCESS(OutOfReach, Both.Sum(Sale::TotalAmount)); // a sum over a set with a hidden record in it
			CHECK_ACCESS(OutOfReach, Both.Sum(Sale::Amount));
			CHECK_ACCESS(OutOfReach, Base::Copy(Theirs, Env.Vals({})));
			CHECK_EQ(Both[0].Sum(Sale::Amount), 0.0);
			// A read that failed did not leave the record readable.
			CHECK_ACCESS(OutOfReach, Theirs.Get("name"));
		});
		// To the system a missing record is just missing.
		AsSystem([&](FEnv& Env)
		{ CHECK_ERROR("record sale.order(999999) does not exist", Env["sale.order"].Browse({999999}).Get("name")); });
	});

	Run("access: a search cannot look through a link at records the rules hide; a list shows the readable ones; a hidden target is an id and no more (B3, B4)", [&]
	{
		const FSalesWorld W = Build("links");
		st_id Mine = 0, Theirs = 0, OnMine = 0, OnTheirs = 0;
		AsSystem([&](FEnv& Env)
		{
			Mine = Base::Create(Env["t.vault"], Env.Vals({{"name", "mine"}, {"owner_id", FValue::Ref(2)}})).Id();
			Theirs = Base::Create(Env["t.vault"], Env.Vals({{"name", "theirs"}, {"owner_id", FValue::Ref(W.Sal)}})).Id();
			OnMine = Base::Create(Env["t.note"], Env.Vals({{"name", "on mine"}, {"vault_id", FValue::Ref(Mine)}})).Id();
			OnTheirs = Base::Create(Env["t.note"], Env.Vals({{"name", "on theirs"}, {"vault_id", FValue::Ref(Theirs)}})).Id();
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Partners = Env["res.partner"];
			const std::vector<st_id> Customer{W.Partner};
			// The customer has a hidden order with an extra amount of 900, sold by sam: none of it can be found out.
			CHECK(Base::Search(Partners, FDomain{{"order_ids.amount", ST_GT, 500.0}}).IsEmpty());
			CHECK(Base::Search(Partners, FDomain{{"order_ids.name", ST_EQ, "O-other"}}).IsEmpty());
			CHECK(Base::Search(Partners, FDomain{{"order_ids.user_id.login", ST_EQ, "sam"}}).IsEmpty());
			CHECK(Base::Search(Partners, FDomain{{"order_ids.line_ids.price", ST_GE, 100.0}}).IsEmpty());
			CHECK(Base::Search(Partners, FDomain{{"order_ids", ST_IN, FValue::Ids({W.Other, W.Abroad})}}).IsEmpty());
			CHECK(Base::Search(Env["sale.order.line"], FDomain{{"order_id.name", ST_EQ, "O-other"}}).IsEmpty());
			CHECK(Base::Search(Env["sale.order.line"], FDomain{{"order_id", ST_EQ, FValue::Ref(W.Other)}}).IsEmpty());
			// What they may read is found the same ways.
			CHECK_EQ(Base::Search(Partners, FDomain{{"order_ids.name", ST_EQ, "O-own"}}).Ids(), Customer);
			CHECK_EQ(Base::Search(Partners, FDomain{{"order_ids.line_ids.price", ST_EQ, 7.0}}).Ids(), Customer);
			CHECK_EQ(Base::Search(Partners, FDomain{{"order_ids", ST_IN, FValue::Ids({W.Other, W.Own})}}).Ids(), Customer);
			// The customer's list of orders shows the readable ones, however it is read.
			CHECK_EQ(Sorted(Partners.Browse({W.Partner}).Related("order_ids").Ids()), Sorted({W.Own, W.Nobody}));
			CHECK_EQ(Partners.Browse({W.Partner}).Related("order_ids").Sum(Sale::TotalAmount), 22.0);
		});
		As(W.Lea, [&](FEnv& Env)
		{
			CHECK_EQ(Base::Search(Env["res.partner"], FDomain{{"order_ids.amount", ST_GT, 500.0}}).Ids(), (std::vector<st_id>{W.Partner}));
			CHECK_EQ(Sorted(Env["res.partner"].Browse({W.Partner}).Related("order_ids").Ids()), Sorted({W.Own, W.Other, W.Nobody}));
		});
		AsSystem([&](FEnv& Env)
		{ CHECK_EQ(Env["res.partner"].Browse({W.Partner}).Related("order_ids").Num(), 4u); });
		// A note on someone else's vault: the administrator reads the note, and gets the vault's id from it, no more.
		As(2, [&](FEnv& Env)
		{
			const FRecordset Notes = Env["t.note"];
			CHECK_EQ(std::string(Notes.Browse({OnMine}).Related("vault_id").Get("name").AsStr()), std::string("mine"));
			const FRecordset Target = Notes.Browse({OnTheirs}).Related("vault_id");
			CHECK_EQ(Target.Id(), Theirs);
			CHECK_ACCESS(OutOfReach, Target.Get("name"));
			CHECK_ACCESS(OutOfReach, Target.Related("note_ids"));
			CHECK(Base::Search(Notes, FDomain{{"vault_id.name", ST_EQ, "theirs"}}).IsEmpty());
			CHECK_EQ(Base::Search(Notes, FDomain{{"vault_id.name", ST_EQ, "mine"}}).Ids(), (std::vector<st_id>{OnMine}));
			CHECK_EQ(std::string(Target.Sudo().Get("name").AsStr()), std::string("theirs")); // sudo is how code shows its name
		});
	});

	Run("access: a hidden record cannot be changed or deleted, one out of reach cannot be made, and a write is checked before the change only (B5, B6, B7)", [&]
	{
		const FSalesWorld W = Build("writes");
		st_id Del = 0, Made = 0;
		AsSystem([&](FEnv& Env) { // a salesperson who may also delete: the rules still say which orders
			Del = MakeUser(Env, "del", {MakeRole(Env, W, "Deleter", {W.Salesman}, "allow", "perm_unlink")}, W.CompanyA, {W.CompanyA});
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"], Own = Orders.Browse({W.Own});
			const FValue Customer = FValue::Ref(W.Partner);
			CHECK_ACCESS(OutOfReach + " change it", Base::Write(Orders.Browse({W.Other}), Env.Vals({{"amount", 1.0}})));
			CHECK_ACCESS(OutOfReach, Base::Write(Orders.Browse({W.Own, W.Other}), Env.Vals({{"amount", 1.0}}))); // one hidden among them: none is written
			CHECK_ACCESS(OutOfReach, Base::Write(Orders.Browse({W.Abroad}), Env.Vals({{"company_id", FValue::Ref(W.CompanyA)}})));
			CHECK_ACCESS(OutOfReach, Sale::Confirm(Orders.Browse({W.Other}))); // a method's own write is checked (B13)
			CHECK_ACCESS("you may not unlink", Base::Unlink(Own));             // salespeople delete nothing
			CHECK(Base::Write(Own, Env.Vals({{"amount", 3.0}})));
			// A new order must be one they may make: not a colleague's, not the other company's.
			CHECK_ACCESS("you may not create this Sales order record", Base::Create(Orders, Env.Vals({{"partner_id", Customer}, {"user_id", FValue::Ref(W.Sam)}})));
			CHECK_ACCESS("you may not create", Base::Create(Orders, Env.Vals({{"partner_id", Customer}, {"company_id", FValue::Ref(W.CompanyB)}})));
			CHECK_ACCESS("you may not create", Orders.CreateMany({Env.Vals({{"partner_id", Customer}}), Env.Vals({{"partner_id", Customer}, {"user_id", FValue::Ref(W.Sam)}})})); // all, or none
			{
				const FContextScope Scope = Env.WithContext({{"default_user_id", FValue::Ref(W.Sam)}});
				CHECK_ACCESS("you may not create", Base::Create(Orders, Env.Vals({{"partner_id", Customer}})));
			}
			{ // working "for" a company that is not theirs is refused wherever the company is asked for
				const FContextScope Scope = Env.WithContext({{"company_id", FValue::Ref(W.CompanyB)}});
				CHECK_ACCESS("is not one of the companies you work in", Base::Create(Orders, Env.Vals({{"partner_id", Customer}})));
				CHECK_ACCESS("is not one of the companies you work in", Env.Company());
			}
			const FRecordset New = Base::Create(Orders, Env.Vals({{"partner_id", Customer}, {"line_ids", FCommand::List({FCommand::Create(Env.Vals({{"name", "pen"}, {"price", 2.0}}))})}}));
			Made = New.Id();
			CHECK_EQ(New.Get("user_id").AsInt(), static_cast<int64_t>(W.Sal)); // theirs by default
			CHECK_EQ(New.Get("company_id").AsInt(), static_cast<int64_t>(W.CompanyA));
			const FRecordset Two = Orders.CreateMany({Env.Vals({{"partner_id", Customer}}), Env.Vals({{"partner_id", Customer}})});
			CHECK_EQ(Two.Num(), 2u);
			// As in Odoo, a write is checked before the change only: they may hand an order of theirs
			// to a colleague, and it is out of their reach from then on.
			const FRecordset Given = Two[0];
			CHECK(Base::Write(Given, Env.Vals({{"user_id", FValue::Ref(W.Sam)}})));
			CHECK(Base::Search(Orders, FDomain{{"id", ST_EQ, static_cast<int64_t>(Given.Id())}}).IsEmpty());
			CHECK_ACCESS(OutOfReach + " change it", Base::Write(Given, Env.Vals({{"user_id", FValue::Ref(W.Sal)}})));
			Env.Commit();
		});
		As(Del, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"];
			CHECK_ACCESS(OutOfReach + " delete it", Base::Unlink(Orders.Browse({W.Other})));
			CHECK_ACCESS(OutOfReach, Base::Unlink(Orders.Browse({W.Nobody, W.Other})));
			CHECK(Base::Unlink(Orders.Browse({W.Nobody}))); // nobody's is in reach, and its lines go with it
			Env.Commit();
		});
		AsSystem([&](FEnv& Env) { // what was refused left nothing, read back from storage
			const FRecordset Orders = Env["sale.order"];
			CHECK_EQ(Base::SearchCount(Orders, FDomain()), int64_t(6)); // 4, less nobody's, plus the three sal made
			const FRecordset Other = Orders.Browse({W.Other}), Own = Orders.Browse({W.Own});
			CHECK_EQ(Other.Get("amount").AsFloat(), 900.0);
			CHECK_EQ(std::string(Other.Get("state").AsStr()), std::string("draft"));
			CHECK_EQ(Own.Get("user_id").AsInt(), static_cast<int64_t>(W.Sal));
			CHECK_EQ(Own.Get("company_id").AsInt(), static_cast<int64_t>(W.CompanyA));
			CHECK_EQ(Own.Get("amount").AsFloat(), 3.0);
			CHECK_EQ(Orders.Browse({W.Abroad}).Get("company_id").AsInt(), static_cast<int64_t>(W.CompanyB));
			CHECK_EQ(Orders.Browse({Made}).Get("total_amount").AsFloat(), 2.0);
			CHECK(Base::Search(Env["sale.order.line"], FDomain{{"order_id", ST_EQ, FValue::Ref(W.Nobody)}}).IsEmpty());
			CHECK_EQ(Base::SearchCount(Orders, FDomain{{"user_id", ST_EQ, FValue::Ref(W.Sam)}, {"id", ST_NE, static_cast<int64_t>(W.Other)}}), int64_t(1)); // the one sal handed over
		});
	});

	Run("access: a forbid wins over every allow, a remove stays with its role, and a rule forbidden to a role takes its records out (A3, A4, B10)", [&]
	{
		const FSalesWorld W = Build("combine");
		st_id Ina = 0, Nod = 0, Nod2 = 0, Jus = 0, Jus2 = 0, Lok = 0, MakePermanentName = 0;
		AsSystem([&](FEnv& Env)
		{
			const st_id Personal = Env.Ref("sale.sale_order_personal_rule").Id(), Confirmed = Env.Ref("sale.sale_order_confirmed").Id();
			MakePermanentName = MakeRole(Env, W, "MakePermanentName", {W.Salesman}, "forbid", "perm_create");
			const st_id NoDelete = MakeRole(Env, W, "NoDelete", {W.Manager}, "remove", "perm_unlink");
			const st_id JustAll = MakeRole(Env, W, "JustAll", {W.Salesman}, nullptr, nullptr);
			Base::Write(Env["res.groups"].Browse({JustAll}), Env.Vals({{"remove_rule_ids", FValue::Ids({Personal})}}));
			const st_id Locked = MakeRole(Env, W, "Locked", {}, nullptr, nullptr);
			Base::Write(Env["res.groups"].Browse({Locked}), Env.Vals({{"forbid_rule_ids", FValue::Ids({Confirmed})}}));
			Ina = MakeUser(Env, "ina", {MakePermanentName, W.Manager}, W.CompanyA, {W.CompanyA});
			Nod = MakeUser(Env, "nod", {NoDelete}, W.CompanyA, {W.CompanyA});
			Nod2 = MakeUser(Env, "nod2", {NoDelete, W.Manager}, W.CompanyA, {W.CompanyA});
			Jus = MakeUser(Env, "jus", {JustAll}, W.CompanyA, {W.CompanyA});
			Jus2 = MakeUser(Env, "jus2", {JustAll, W.Salesman}, W.CompanyA, {W.CompanyA});
			Lok = MakeUser(Env, "lok", {W.Manager, Locked}, W.CompanyA, {W.CompanyA});
			Base::Write(Env["sale.order"].Browse({W.Other}), Env.Vals({{"state", "sale"}})); // one confirmed order
			Env.Commit();
		});
		const auto NewOrder = [&](FEnv& Env)
		{ return Base::Create(Env["sale.order"], Env.Vals({{"partner_id", FValue::Ref(W.Partner)}})); };
		// MakePermanentName forbids making orders: holding Manager as well does not give it back, but gives the rest.
		As(Ina, [&](FEnv& Env)
		{
			CHECK_ACCESS("you may not create Sales order records", NewOrder(Env));
			CHECK(Base::Write(Env["sale.order"].Browse({W.Own}), Env.Vals({{"amount", 1.0}})));
		});
		// A role built on MakePermanentName cannot be given what MakePermanentName forbids.
		As(2, [&](FEnv& Env)
		{
			const st_id Plus = Base::Create(Env["res.groups"], Env.Vals({{"name", "InternPlus"}, {"implied_ids", FValue::Ids({MakePermanentName})}})).Id();
			CHECK_ERROR("forbidden by", Base::Create(Env["ir.model.access"], Env.Vals({{"name", "back in"}, {"model_id", FValue::Ref(W.OrderModel)}, {"group_id", FValue::Ref(Plus)}, {"perm_create", true}})));
		});
		// NoDelete takes deleting away from what it is built on; Manager held directly still gives it.
		As(Nod, [&](FEnv& Env)
		{
			CHECK(Base::Write(Env["sale.order"].Browse({W.Nobody}), Env.Vals({{"amount", 2.0}})));
			CHECK_ACCESS("you may not unlink Sales order records", Base::Unlink(Env["sale.order"].Browse({W.Nobody})));
		});
		As(Nod2, [&](FEnv& Env)
		{ CHECK(Base::Unlink(NewOrder(Env))); });
		// JustAll takes the "own orders" rule off: with no rule switched on, the company's orders are all in reach.
		// Holding Salesman as well switches it on again (Odoo: the rules of all held roles, one of them enough).
		CHECK_EQ(Finds(Jus), Sorted({W.Own, W.Other, W.Nobody}));
		CHECK_EQ(Finds(Jus2), (std::vector<st_id>{W.Nobody}));
		// "Confirmed orders" forbidden to Locked: its holders read them, and change or delete only the others.
		As(Lok, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"];
			CHECK_EQ(Sorted(Base::Search(Orders, FDomain()).Ids()), Sorted({W.Own, W.Other, W.Nobody}));
			CHECK_EQ(std::string(Orders.Browse({W.Other}).Get("state").AsStr()), std::string("sale"));
			CHECK_ACCESS(OutOfReach + " change it", Base::Write(Orders.Browse({W.Other}), Env.Vals({{"amount", 1.0}})));
			CHECK_ACCESS("sale.order(" + std::to_string(W.Other) + ")", Base::Write(Orders.Browse({W.Own, W.Other}), Env.Vals({{"amount", 1.0}}))); // names the one in the way
			CHECK_ACCESS(OutOfReach + " delete it", Base::Unlink(Orders.Browse({W.Other})));
			CHECK(Base::Write(Orders.Browse({W.Own}), Env.Vals({{"amount", 4.0}})));
			CHECK(Sale::Confirm(Orders.Browse({W.Own})));                                                              // a draft may be confirmed: the check is before the change
			CHECK_ACCESS(OutOfReach + " change it", Base::Write(Orders.Browse({W.Own}), Env.Vals({{"amount", 5.0}}))); // and is then out of their hands
			CHECK_EQ(std::string(Orders.Browse({W.Own}).Get("state").AsStr()), std::string("sale"));
			CHECK(Base::Unlink(NewOrder(Env)));
		});
		As(W.Max, [&](FEnv& Env)
		{ CHECK(Base::Write(Env["sale.order"].Browse({W.Other}), Env.Vals({{"amount", 901.0}}))); }); // not Locked: the rule is off for them
	});

	Run("access: a change to a role reaches its holders at once, in requests already open too, and not before it is committed (A5)", [&]
	{
		const FSalesWorld W = Build("regen");
		st_id Jobs = 0;
		auto Open = Host::NewEnvAs(W.Sal); // a request that stays open across the changes
		FEnv Sal(Open.get());
		CHECK_ACCESS("(ir.cron)", Base::Search(Sal["ir.cron"], FDomain()));
		AsSystem([&](FEnv& Env)
		{
			Jobs = Base::Create(Env["res.groups"], Env.Vals({{"name", "Jobs"}})).Id();
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "jobs"}, {"model_id", FValue::Ref(Env.Ref("base.model_ir_cron").Id())}, {"group_id", FValue::Ref(Jobs)}, {"perm_read", true}}));
			Base::Write(Env["res.users"].Browse({W.Sal}), Env.Vals({{"group_ids", FValue::Link(Env["res.groups"].Browse({Jobs}))}}));
			CHECK_ACCESS("(ir.cron)", Base::Search(Sal["ir.cron"], FDomain())); // not committed: nobody else sees it
			Env.Commit();
		});
		CHECK(Base::SearchCount(Sal["ir.cron"], FDomain()) >= 0); // no restart, no new request
		// An administrator's own uncommitted change counts for the administrator's request, and is gone with a rollback.
		As(2, [&](FEnv& Env)
		{
			CHECK(Base::SearchCount(Env["sale.order"], FDomain()) > 0);
			const FRecordset Blind = Base::Create(Env["res.groups"], Env.Vals({{"name", "Blind"}}));
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "no orders"}, {"model_id", FValue::Ref(W.OrderModel)}, {"group_id", FValue::Ref(Blind.Id())}, {"mode", "forbid"}, {"perm_read", true}}));
			CHECK(Base::SearchCount(Env["sale.order"], FDomain()) > 0); // a role nobody holds changes nothing
			Base::Write(Env["res.users"].Browse({2, W.Max}), Env.Vals({{"group_ids", FValue::Link(Blind)}}));
			CHECK_ACCESS("you may not read Sales order records", Base::Search(Env["sale.order"], FDomain()));
			if (!GPostgres.empty())
			{ // what is not committed is nobody else's (the store in memory does not keep transactions apart)
				CHECK_EQ(Finds(W.Max).size(), size_t(3));
			}
			Env.Rollback();
			CHECK(Base::SearchCount(Env["sale.order"], FDomain()) > 0);
			CHECK_EQ(Finds(W.Max).size(), size_t(3));
		});
		AsSystem([&](FEnv& Env) { // the role loses its row; a user is archived
			Base::Unlink(Base::Search(Env["ir.model.access"], FDomain{{"group_id", ST_EQ, FValue::Ref(Jobs)}}));
			Base::Write(Env["res.users"].Browse({W.Sam}), Env.Vals({{"active", false}}));
			Env.Commit();
		});
		CHECK_ACCESS("(ir.cron)", Base::Search(Sal["ir.cron"], FDomain()));
		As(W.Sam, [&](FEnv& Env)
		{ CHECK_ACCESS("you may not read", Base::Search(Env["sale.order"], FDomain())); }); // an archived user may do nothing
	});

	Run("access: sudo reads what the rules hide and carries into links and methods; stored values are worked out over everything; what goes with a record goes (B12, B13, B14)", [&]
	{
		const FSalesWorld W = Build("sudo");
		st_id Ord = 0;
		AsSystem([&](FEnv& Env) { // may delete orders, and only read their lines; no rule is switched on for it, so the company's orders are all in reach
			const st_id OrderOnly = MakeRole(Env, W, "OrderOnly", {Env.Ref("base.group_user").Id()}, "allow", "perm_unlink");
			Base::Write(Base::Search(Env["ir.model.access"], FDomain{{"group_id", ST_EQ, FValue::Ref(OrderOnly)}}), Env.Vals({{"perm_read", true}}));
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "lines"}, {"model_id", FValue::Ref(Env.Ref("sale.model_sale_order_line").Id())}, {"group_id", FValue::Ref(OrderOnly)}, {"perm_read", true}}));
			Ord = MakeUser(Env, "ord", {OrderOnly}, W.CompanyA, {W.CompanyA});
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Orders = Env["sale.order"], Hidden = Orders.Browse({W.Other});
			CHECK_ACCESS(OutOfReach, Sale::Total(Hidden));
			CHECK_ACCESS(OutOfReach, Hidden.Get("name"));
			CHECK_EQ(std::string(Hidden.Sudo().Get("name").AsStr()), std::string("O-other"));
			CHECK(Hidden.Sudo().Related("partner_id").IsSudo() && Hidden.Sudo().Related("line_ids").IsSudo());
			CHECK_EQ(Hidden.Sudo().Related("line_ids").Num(), 1u);
			CHECK_EQ(Sale::Total(Hidden.Sudo()), 100.0);                        // a method called through sudo reads under it
			CHECK_ACCESS(OutOfReach, Hidden.Sudo().Sudo(false).Get("user_id")); // taken off again: checked again
			// What sudo read stays with the request, as in Odoo: its code may read that value again
			// without sudo. Nothing else of the record, and nothing in the next request (below).
			CHECK_EQ(std::string(Hidden.Get("name").AsStr()), std::string("O-other"));
			CHECK_ACCESS(OutOfReach, Hidden.Get(Sale::Amount));
			CHECK_ACCESS(OutOfReach, Sale::Confirm(Hidden));
			CHECK_ACCESS(OutOfReach, Base::Write(Hidden, Env.Vals({{"amount", 0.0}})));
			// Their own order: a line more. The customer's revenue is stored, the same for everyone,
			// and so counts every order, also those this user cannot see.
			Base::Create(Env["sale.order.line"], Env.Vals({{"name", "more"}, {"order_id", FValue::Ref(W.Own)}, {"price", 20.0}}));
			CHECK_EQ(Orders.Browse({W.Own}).Get("total_amount").AsFloat(), 35.0);
			CHECK_EQ(Env["res.partner"].Browse({W.Partner}).Get("revenue").AsFloat(), 35.0 + 100.0 + 7.0 + 1000.0);
			CHECK(Sale::Confirm(Orders.Browse({W.Own})));
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{ CHECK_ACCESS(OutOfReach, Env["sale.order"].Browse({W.Other}).Get("name")); }); // nothing carries into the next request
		As(Ord, [&](FEnv& Env)
		{
			CHECK_ACCESS("you may not unlink Sales order line records", Base::Unlink(Env["sale.order"].Browse({W.Nobody}).Related("line_ids")));
			CHECK(Base::Unlink(Env["sale.order"].Browse({W.Nobody}))); // its lines go with it: that is the order's doing
			Env.Commit();
		});
		AsSystem([&](FEnv& Env)
		{
			CHECK(Base::Search(Env["sale.order.line"], FDomain{{"order_id", ST_EQ, FValue::Ref(W.Nobody)}}).IsEmpty());
			CHECK_EQ(Env["res.partner"].Browse({W.Partner}).Get("revenue").AsFloat(), 35.0 + 100.0 + 1000.0);
			CHECK_EQ(std::string(Env["sale.order"].Browse({W.Own}).Get("state").AsStr()), std::string("sale"));
		});
	});

	Run("access: a row without a role holds for everyone, and only allows", [&]
	{
		const FSalesWorld W = Build("everyone");
		AsSystem([&](FEnv& Env)
		{
			const st_id Notes = Base::Search(Env["ir.model"], FDomain{{"model", ST_EQ, "t.note"}}).Id();
			// Storage itself takes no row that forbids something to everyone.
			const FRecordset Stay = Base::Create(Env["ir.model.access"], Env.Vals({{"name", "orders"}, {"model_id", FValue::Ref(W.OrderModel)}, {"mode", "allow"}, {"perm_read", true}, {"perm_write", false}, {"perm_create", false}, {"perm_unlink", false}}));
			CHECK_ERROR("ir_model_access_allow_only_for_all", Env.Atomic([&]
			{ Core::Owner(Env.Raw())->Store().Update("ir_model_access", {Stay.Id()}, {{"mode", Core::FVal::OfStr("forbid")}}); }));
			Base::Create(Env["ir.model.access"], Env.Vals({{"name", "notes are read"}, {"model_id", FValue::Ref(Notes)}, {"mode", "allow"}, {"perm_read", true}, {"perm_write", false}, {"perm_create", false}, {"perm_unlink", false}}));
			Base::Create(Env["t.note"], Env.Vals({{"name", "for all"}}));
			const FRecordset Admin = Env["res.users"].Browse({2});
			Base::Create(Env["t.badge"], Env.Vals({{"contact_id", FValue::Ref(Admin.Related("partner_id").Id())}}));
			Base::Create(Env["t.badge"], Env.Vals({{"contact_id", FValue::Ref(W.Partner)}}));
			Env.Commit();
		});
		As(W.Nia, [&](FEnv& Env) { // a user with no role at all
			const FRecordset One = Env["sale.order"].Browse({W.Nobody});
			CHECK_EQ(One.Get("name").AsStr(), std::string_view("O-nobody"));
			CHECK_ACCESS("you may not write", Base::Write(One, Env.Vals({{"amount", 1.0}})));
			CHECK_EQ(Base::SearchCount(Env["t.note"], FDomain()), int64_t(1));
			CHECK_ACCESS("you may not create", Base::Create(Env["t.note"], Env.Vals({{"name", "x"}})));
		});
		As(2, [&](FEnv& Env)
		{
			// Somebody is given something on notes now, so they are no longer the administrators' to do all with.
			CHECK_ACCESS("you may not create", Base::Create(Env["t.note"], Env.Vals({{"name", "x"}})));
			const FRecordset Badges = Base::Search(Env["t.badge"], FDomain());
			CHECK(Badges.Num() == 1 && Badges.Related("contact_id").Id() == Env["res.users"].Browse({2}).Related("partner_id").Id());
		});
	});

	Run("access: a user's own company is theirs though the list leaves it out, and roles that go in a circle refuse instead of running on", [&]
	{
		const FSalesWorld W = Build("crooked");
		st_id Round = 0;
		AsSystem([&](FEnv& Env)
		{
			Core::IStore& Store = Core::Owner(Env.Raw())->Store();
			// As another program could have left the tables.
			Store.Update("res_users", {W.Sal}, {{"company_id", Core::FVal::From(FValue::Ref(W.CompanyB).Raw)}});
			const FRecordset Roles = Env["res.groups"];
			const st_id First = Base::Create(Roles, Env.Vals({{"name", "First"}, {"implied_ids", FValue::Ids({W.Salesman})}})).Id();
			const st_id Second = Base::Create(Roles, Env.Vals({{"name", "Second"}, {"implied_ids", FValue::Ids({First})}})).Id();
			Round = MakeUser(Env, "round", {Second}, W.CompanyA, {W.CompanyA});
			Store.RelAdd({"res_groups_implied_rel", "gid", "hid"}, First, {Second});
			Env.Commit();
		});
		As(W.Sal, [&](FEnv& Env)
		{
			const FRecordset Made = Base::Create(Env["sale.order"], Env.Vals({{"name", "O-new"}, {"partner_id", FValue::Ref(W.Partner)}, {"user_id", FValue::Ref(W.Sal)}, {"company_id", FValue::Ref(W.CompanyB)}}));
			CHECK_EQ(Made.Get("name").AsStr(), std::string_view("O-new"));
		});
		As(Round, [&](FEnv& Env)
		{ CHECK_ERROR("is built on itself", Base::Search(Env["sale.order"], FDomain())); });
	});

	Run("access: a rule no app declares chooses nothing (B16), and empty values read the same in every rule on both stores (B17)", [&]
	{
		const FSalesWorld W = Build("nulls");
		st_id Imported = 0, Wid = 0;
		std::vector<st_id> Vaults;
		AsSystem([&](FEnv& Env)
		{
			// As an importer would leave it: a rule row with conditions nothing here can read.
			Imported = Base::Create(Env["ir.rule"], Env.Vals({{"name", "imported"}, {"model_id", FValue::Ref(W.OrderModel)}, {"global", true}, {"domain_force", "[(1, '=', 1)]"}})).Id();
			Env.Commit();
		});
		CHECK(Finds(W.Lea).empty() && Finds(W.Sal).empty() && Finds(2).empty()); // for everyone: it hides everything
		As(W.Max, [&](FEnv& Env)
		{ CHECK_ACCESS("you may not create this Sales order record", Base::Create(Env["sale.order"], Env.Vals({{"partner_id", FValue::Ref(W.Partner)}}))); });
		AsSystem([&](FEnv& Env) { // switched on for a role instead: it lets nothing more through than the role's other rules do
			Base::Write(Env["ir.rule"].Browse({Imported}), Env.Vals({{"global", false}}));
			const st_id Wide = Base::Create(Env["res.groups"], Env.Vals({{"name", "Wide"}, {"implied_ids", FValue::Ids({W.Salesman})}, {"rule_groups", FValue::Ids({Imported})}})).Id();
			Wid = MakeUser(Env, "wid", {Wide}, W.CompanyA, {W.CompanyA});
			// Six vaults of the administrator's: empty tag and mark, a secret one, one of nobody, a marked one, a plain one, someone else's.
			const FRecordset Made = Env["t.vault"];
			const FValue Admin = FValue::Ref(2);
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "1"}, {"owner_id", Admin}})).Id());
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "2"}, {"owner_id", Admin}, {"tag", "secret"}})).Id());
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "3"}, {"tag", "a"}})).Id());
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "4"}, {"owner_id", Admin}, {"tag", "a"}, {"mark", "x"}})).Id());
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "5"}, {"owner_id", Admin}, {"tag", "a"}})).Id());
			Vaults.push_back(Base::Create(Made, Env.Vals({{"name", "6"}, {"owner_id", FValue::Ref(W.Sal)}, {"mark", "y"}})).Id());
			Env.Commit();
		});
		CHECK_EQ(Finds(W.Lea), Sorted({W.Own, W.Other, W.Nobody}));
		CHECK_EQ(Finds(Wid), (std::vector<st_id>{W.Nobody}));
		// The global rule (tag is not "secret") keeps the empty tag; the switched-on rule (owner is
		// the user) leaves out the vault of nobody; the forbidden one (mark is "x") takes out only the marked.
		As(2, [&](FEnv& Env)
		{
			const FRecordset Mine = Env["t.vault"];
			const std::vector<st_id> Readable = Sorted({Vaults[0], Vaults[4]});
			CHECK_EQ(Sorted(Base::Search(Mine, FDomain()).Ids()), Readable);
			CHECK_EQ(Sorted(Mine.Browse(Vaults.data(), static_cast<uint32_t>(Vaults.size())).Exists().Ids()), Readable);
			CHECK_EQ(Base::SearchCount(Mine, FDomain{{"mark", ST_EQ, FValue()}}), int64_t(2));
			CHECK_EQ(Base::SearchCount(Mine, FDomain{{"mark", ST_NE, "x"}}), int64_t(2));
			for (const st_id Id : Vaults)
			{
				const bool bReadable = Id == Vaults[0] || Id == Vaults[4];
				bool bRead = true;
				try
				{
					Mine.Browse({Id}).Get("name");
				}
				catch (const FAccessError&)
				{
					bRead = false;
				}
				CHECK_EQ(bRead, bReadable);
			}
		});
	});
}

static const FArea GArea("access", {&AppTvault, &AppThide}, []
{
	EnforcementTests();
});
