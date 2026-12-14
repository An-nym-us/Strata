// Strata/BaseModels.h
//
// The models every database has besides its apps' own: contacts, currencies,
// their rates and companies; users, roles (res.groups), what roles may do
// (ir.model.access, ir.rule), API keys and sessions; the models themselves (ir.model), the ids data
// files give records (ir.model.data), the apps the database knows
// (ir.module.module), sequences, system parameters, scheduled jobs, and what a
// client draws: views, window actions and menus. They carry Odoo's names and
// fields. Include this to use their classes:
//
//   TMany2one<FResCurrency> CurrencyId = Many2one("currency_id", "res.currency");
//   ...
//   Order.Total = Order.CurrencyId->Round(Sum);
#pragma once

#include "Model.h"

#include <cmath>

namespace Strata
{
	struct FResCurrencyRate;
	struct FResCompany;
	struct FResPartner;
	struct FResUsersPasskey;
	struct FIrModel;

	namespace Detail
	{
		// A day given as a date value or as text, as a method called from outside may get it.
		inline FDateValue DayOf(const FValue& Given)
		{
			if (Given.IsNull())
			{
				return Today();
			}
			FDateValue Day = Given.AsDate();
			if (Given.Raw.type == ST_STR && !FDateValue::Parse(Given.AsStr(), Day))
			{
				throw FError("'" + std::string(Given.AsStr()) + "' is not a date; write it like 2026-12-31");
			}
			return Day;
		}
	} // namespace Detail

	// class Currency(models.Model):
	//     _name = 'res.currency'
	struct FResCurrency : TModel<FResCurrency>
	{
		static constexpr auto _name = "res.currency";
		static constexpr auto _description = "Currency";
		static constexpr auto _order = "active desc, name";

		FChar Name = Char("name").String("Currency").Size(3).Required().Help("Currency Code (ISO 4217)");
		FChar FullName = Char("full_name").String("Name");
		FChar Symbol = Char("symbol").Required().Help("Currency sign, to be used when printing amounts.");
		FFloat Rounding = Float("rounding").String("Rounding Factor").Digits(6).Default(0.01).Help("Amounts in this currency are rounded off to the nearest multiple of the rounding factor.");
		FInteger DecimalPlaces = Integer("decimal_places").Compute("_compute_decimal_places").Depends({"rounding"}).Store();
		FBoolean Active = Boolean("active").Default(true);
		FSelection Position = Selection("position", {{"after", "After Amount"}, {"before", "Before Amount"}}).Default("after").String("Symbol Position");
		FChar CurrencyUnitLabel = Char("currency_unit_label").String("Currency Unit");
		FChar CurrencySubunitLabel = Char("currency_subunit_label").String("Currency Subunit");
		TOne2many<FResCurrencyRate> RateIds = One2many("rate_ids", "res.currency.rate", "currency_id").String("Rates");
		// The rate in force for the company and day the work is being done for.
		FFloat Rate = Float("rate").String("Current Rate").Compute("_compute_current_rate").Depends({"rate_ids.rate", "rate_ids.name", "rate_ids.company_id"}).DependsContext({"company_id", "date"}).Help("The rate of the currency to the currency of rate 1.");

		FConstraint UniqueName = Unique("unique_name", {"name"}, "The currency code must be unique!");
		FConstraint RoundingGtZero = Check("rounding_gt_zero", FDomain{{"rounding", ST_GT, 0.0}}, "The rounding factor must be greater than 0!");

		// The rate in force on a day for a company: the newest one not after that
		// day, the company's own before one shared by all; 1 when there is none.
		double RateOn(FDateValue Day, st_id Company) const;

		STRATA_METHOD("_compute_decimal_places", ComputeDecimalPlaces)
		void ComputeDecimalPlaces_Implementation()
		{
			for (FResCurrency& Currency : *this)
			{
				const double Factor = Currency.Rounding;
				Currency.DecimalPlaces = Factor > 0 && Factor < 1 ? static_cast<int64_t>(std::ceil(std::log10(1 / Factor) - 1e-9)) : 0;
			}
		}

		STRATA_METHOD("_compute_current_rate", ComputeCurrentRate)
		void ComputeCurrentRate_Implementation()
		{
			const FRecordset Company = Env().Company();
			const FDateValue Day = Detail::DayOf(Env().Context("date"));
			for (FResCurrency& Currency : *this)
			{
				Currency.Rate = Currency.RateOn(Day, Company.IsEmpty() ? 0 : Company.Id());
			}
		}

		// An amount rounded as this currency rounds: Usd.Round(2.675) is 2.68.
		STRATA_METHOD("round", Round)
		double Round_Implementation(double Amount)
		{
			return RoundTo(Amount, Rounding);
		}

		// Whether an amount is nothing once rounded.
		STRATA_METHOD("is_zero", IsZero)
		bool IsZero_Implementation(double Amount)
		{
			const double Factor = Rounding;
			return Amount == 0 || std::fabs(RoundTo(Amount, Factor)) < Factor;
		}

		// -1, 0 or 1: how two amounts compare once both are rounded.
		STRATA_METHOD("compare_amounts", CompareAmounts)
		int64_t CompareAmounts_Implementation(double First, double Second)
		{
			const double Factor = Rounding;
			const double Gap = RoundTo(First, Factor) - RoundTo(Second, Factor);
			if (Gap == 0 || std::fabs(RoundTo(Gap, Factor)) < Factor)
			{
				return 0;
			}
			return Gap < 0 ? -1 : 1;
		}

		// An amount of this currency in another, at the rates of a company and a
		// day. Without a company: the one the work is being done for; without a
		// day: today.
		STRATA_METHOD("_convert", Convert)
		double Convert_Implementation(double FromAmount, FRecordset ToCurrency, FRecordset Company, FValue Date, bool bRound)
		{
			if (ToCurrency.IsEmpty())
			{
				throw FError("convert needs the currency to convert to");
			}
			const FResCurrency To = Cast<FResCurrency>(ToCurrency);
			double Amount = FromAmount;
			if (To.Id() != Id() && FromAmount != 0)
			{
				const FRecordset Whose = Company.IsEmpty() ? Env().Company() : Company;
				const st_id CompanyId = Whose.IsEmpty() ? 0 : Whose.Id();
				const FDateValue Day = Detail::DayOf(Date);
				Amount = FromAmount * To.RateOn(Day, CompanyId) / RateOn(Day, CompanyId);
			}
			return bRound ? To.Round(Amount) : Amount;
		}
	};

	// class CurrencyRate(models.Model):
	//     _name = 'res.currency.rate'
	struct FResCurrencyRate : TModel<FResCurrencyRate>
	{
		static constexpr auto _name = "res.currency.rate";
		static constexpr auto _description = "Currency Rate";
		static constexpr auto _order = "name desc, id";

		FDate Name = Date("name").String("Date").Required().Index().DefaultFrom("_default_today");
		FFloat Rate = Float("rate").Default(1.0).Help("The rate of the currency to the currency of rate 1");
		TMany2one<FResCurrency> CurrencyId = Many2one("currency_id", "res.currency").String("Currency").Required().OnDelete(Cascade);
		// The company whose rates they are: a company's branches use its rates, so a rate is never a branch's.
		FMany2one CompanyId = Many2one("company_id", "res.company").String("Company").DefaultFrom("_default_rate_company");

		// Odoo's res_currency_rate_rule.
		FRecordRule CompanyRule = Rule("res_currency_rate_rule", FLocText("Base", "RuleRateCompany", "Rates of every company, and of the companies the user works in"),
		                               FDomain{{"company_id", ST_EQ, FValue()}} || FDomain{{"company_id", ST_PARENT_OF, UserCompanies}})
		                              .Global();

		STRATA_METHOD("_default_rate_company", DefaultRateCompany)
		FValue DefaultRateCompany_Implementation();
		STRATA_CONSTRAINS("_check_company_id", CheckCompanyId, "company_id")
		void CheckCompanyId_Implementation();
	};

	// class Partner(models.Model):
	//     _name = 'res.partner'
	//
	// A person or an organisation: a customer, a supplier, a company's own
	// address, and (once users exist) everyone who logs in. Apps add to it; the
	// contacts app gives it its screens.
	struct FResPartner : TModel<FResPartner>
	{
		static constexpr auto _name = "res.partner";
		static constexpr auto _description = "Contact";

		FChar Name = Char("name").Index().TextIndex();
		FSelection Type = Selection("type", {{"contact", "Contact"}, {"invoice", "Invoice Address"}, {"delivery", "Delivery Address"}, {"other", "Other Address"}})
		                      .String("Address Type")
		                      .Default("contact");
		FChar Email = Char("email").TextIndex();
		FChar Phone = Char("phone");
		// A language code such as fr_FR. Odoo picks it from the installed languages; Strata has no res.lang yet.
		FChar Lang = Char("lang").String("Language").Help("All the emails and documents sent to this contact will be translated in this language.");
		FBoolean Active = Boolean("active").Default(true);
		// The companies that share the contact; none: every company. It takes the place of Odoo's
		// one company_id (the owner: "never 2 or 3 select companies, lets make that happen"); an
		// imported Odoo database's single company becomes a list of one.
		FMany2many CompanyIds = Many2many("company_ids", "res.company").Relation("res_partner_company_rel", "partner_id", "company_id").String("Companies").Help("The companies that share this contact. None: every company.");
		// Odoo's base.res_partner_rule, for a list of companies.
		// speed: every read of contacts asks this through the link table (two sub-queries); a stored
		// "has no company" flag would make the common case a plain column. Not measured at a million yet.
		FRecordRule CompanyRule = Rule("res_partner_rule", FLocText("Base", "RulePartnerCompany", "Contacts of every company, and of the companies the user works in"),
		                               FDomain{{"company_ids", ST_EQ, FValue()}} || FDomain{{"company_ids", ST_PARENT_OF, UserCompanies}})
		                              .Global();
		TMany2one<FResPartner> ParentId = Many2one("parent_id", "res.partner").String("Related Company").Index();
		TOne2many<FResPartner> ChildIds = One2many("child_ids", "res.partner", "parent_id").String("Contact");
		FOne2many UserIds = One2many("user_ids", "res.users", "partner_id").String("Users");

		// Odoo's check_name: a contact has a name; an invoice, delivery or other address may go without.
		FConstraint CheckName = Check("check_name", FDomain{{"type", ST_NE, "contact"}} || FDomain{{"name", ST_NE, FValue()}}, "Contacts require a name");
	};

	// class Company(models.Model):
	//     _name = 'res.company'
	struct FResCompany : TModel<FResCompany>
	{
		static constexpr auto _name = "res.company";
		static constexpr auto _description = "Companies";
		static constexpr auto _order = "sequence, name";

		// The company's contact's name, kept in this table as well (Odoo's related, stored and
		// writable): renaming the company renames its contact, and the other way round.
		FChar Name = Char("name").String("Company Name").Required().Related("partner_id.name").Store().Readonly(false);
		FBoolean Active = Boolean("active").Default(true);
		FInteger Sequence = Integer("sequence").Default(10).Help("Used to order Companies in the company switcher");
		// The company this one is a branch of, said when it is made and never changed after.
		TMany2one<FResCompany> ParentId = Many2one("parent_id", "res.company").String("Parent Company").Index().OnDelete(Restrict);
		TOne2many<FResCompany> ChildIds = One2many("child_ids", "res.company", "parent_id").String("Branches");
		TMany2one<FResCurrency> CurrencyId = Many2one("currency_id", "res.currency").String("Currency").Required();
		// The company's own contact: its name and address as documents show them.
		TMany2one<FResPartner> PartnerId = Many2one("partner_id", "res.partner").String("Partner").Required();
		// Who works in the company: the other side of a user's company_ids. Adding a user here gives
		// them the company, removing one takes it away.
		FMany2many UserIds = Many2many("user_ids", "res.users").Relation("res_company_users_rel", "cid", "user_id").String("Accepted Users");

		// Odoo's res_company_rule_employee and res_company_rule_erp_manager: a user reads the
		// companies they work in and learns of no other; who manages users reads them all, to
		// give them out (the owner, 2026-12-11: "they should have no knowledge that other companies exist").
		FRecordRule EmployeeRule = Rule("res_company_rule_employee", FLocText("Base", "RuleCompanyOwn", "The companies the user works in"),
		                                FDomain{{"id", ST_IN, UserCompanies}})
		                               .OnFor({"base.group_user"});
		FRecordRule ManagerRule = Rule("res_company_rule_erp_manager", FLocText("Base", "RuleCompanyAll", "Every company"), FDomain()).OnFor({"base.group_erp_manager"});

		// The company at the top of the tree this one is in: itself, when it is nobody's branch.
		FResCompany Root() const
		{
			FRecordset At = Sudo();
			while (At.Get("parent_id").AsBool())
			{
				At = At.Related("parent_id");
			}
			return Cast<FResCompany>(At);
		}

		// A branch keeps its accounts in its parent's currency (Odoo's root delegated fields).
		STRATA_CONSTRAINS("_check_root_delegated_fields", CheckRootDelegatedFields, "currency_id", "parent_id")
		void CheckRootDelegatedFields_Implementation()
		{
			const FRecordset All = Sudo();
			for (uint32_t Index = 0; Index < All.Num(); ++Index)
			{
				const FRecordset Parent = All[Index].Related("parent_id");
				if (!Parent.IsEmpty() && Parent.Related("currency_id").Id() != All[Index].Related("currency_id").Id())
				{
					throw FError(FLocText("Base", "BranchCurrency", "The currency of a branch is its parent company's."));
				}
			}
		}

		// Odoo's _check_active: a company people still have as their own stays.
		STRATA_CONSTRAINS("_check_active", CheckActive, "active")
		void CheckActive_Implementation()
		{
			const FRecordset All = Sudo();
			for (uint32_t Index = 0; Index < All.Num(); ++Index)
			{
				const int64_t People = All[Index].Get("active").AsBool() ? 0 : Base::SearchCount(All.Env()["res.users"], FDomain{{"company_id", ST_EQ, FValue::Ref(All[Index].Id())}});
				if (People)
				{
					throw FError(FLocText::Format(FLocText("Base", "CompanyInUse", "{0} cannot be archived. Active users who have it as their own company: {1}"), std::string(Base::DisplayName(All[Index])), std::to_string(People)));
				}
			}
		}

		// Where a company stands never changes. Its branches take over a new currency, and are
		// archived with it, each through this method, so theirs follow in turn.
		STRATA_METHOD("write", OnWrite)
		bool OnWrite_Implementation(FSuper Super, FVals Vals)
		{
			bool bDone = false;
			Env().Atomic([&]
			{
				for (uint32_t Index = 0; Vals.Has("parent_id") && Index < Num(); ++Index)
				{
					const FValue Now = (*this)[Index].Get("parent_id"), New = Vals.Get("parent_id");
					if ((Now.AsBool() ? Now.AsInt() : 0) != (New.AsBool() ? New.AsInt() : 0))
					{
						throw FError(FLocText("Base", "CompanyTreeFixed", "The company hierarchy cannot be changed."));
					}
				}
				const std::vector<st_id> Before = Vals.Has("user_ids") && !Env().IsSudo() ? CompaniesWithPeople(Env().Sudo(), Ids()) : std::vector<st_id>();
				bDone = Super(Vals);
				if (Vals.Has("user_ids") || Vals.Has("active")) // untested (always so): asking after the ticked at every change of a company would only take longer
				{
					KeepTicked(*this);
				}
				RequireStaffed(Env().Sudo(), Before);
				const bool bArchive = Vals.Has("active") && !Vals.Get("active").AsBool();
				if (bArchive || Vals.Has("currency_id")) // untested (always so): the branches are then given nothing
				{
					FVals Along = Env().Vals({});
					if (bArchive)
					{
						Along.Set("active", false);
					}
					if (Vals.Has("currency_id"))
					{
						Along.Set("currency_id", Vals.Get("currency_id"));
					}
					const FRecordset Branches = Base::Search(Sudo().Env()["res.company"], FDomain{{"parent_id", ST_IN, FValue::Ids(*this)}}.WithArchived());
					if (!Branches.IsEmpty())
					{
						Base::Write(Branches, Along);
					}
				}
			});
			return bDone;
		}

		// A form that is told the parent shows the currency the branch will have.
		STRATA_ONCHANGE("_onchange_parent_id", OnchangeParentId, "parent_id")
		void OnchangeParentId_Implementation()
		{
			const FRecordset Parent = Sudo().Related("parent_id");
			if (!Parent.IsEmpty())
			{
				CurrencyId = Cast<FResCurrency>(Parent.Related("currency_id"));
			}
		}

		// Those of `Companies` that an active user works in.
		static std::vector<st_id> CompaniesWithPeople(const FEnv& SystemEnv, const std::vector<st_id>& Companies)
		{
			std::vector<st_id> Out;
			for (const st_id Company : Companies)
			{ // speed: one count for each company; they could be counted together.
				if (Base::SearchCount(SystemEnv["res.users"], FDomain{{"company_ids", ST_IN, FValue::Ids({Company})}}) > 0)
				{
					Out.push_back(Company);
				}
			}
			return Out;
		}
		// Refuses what took the last active user out of a company that had one before, `Before`
		// (the owner, 2026-12-12): nobody could work in it any more.
		static void RequireStaffed(const FEnv& SystemEnv, const std::vector<st_id>& Before)
		{
			const std::vector<st_id> Still = CompaniesWithPeople(SystemEnv, Before);
			for (const st_id Company : Before)
			{
				if (std::find(Still.begin(), Still.end(), Company) == Still.end())
				{
					throw FError(FLocText::Format(FLocText("Base", "CompanyKeepsSomebody", "This would leave {0} with nobody. At least one active user must work in each company."), std::string(Base::DisplayName(SystemEnv["res.company"].Browse({Company})))));
				}
			}
		}
		// The users with "All companies" ticked work in each of these, whatever was just saved.
		static void KeepTicked(const FRecordset& Companies)
		{
			const FRecordset Ours = Companies.Sudo();
			const std::vector<st_id> Ticked = Base::Search(Ours.Env()["res.users"], FDomain{{"all_companies", ST_EQ, true}}).Ids();
			for (uint32_t Index = 0; Index < Ours.Num(); ++Index)
			{
				const std::vector<st_id> Has = Ours[Index].Related("user_ids").Ids();
				std::vector<st_id> Missing;
				std::copy_if(Ticked.begin(), Ticked.end(), std::back_inserter(Missing), [&](st_id Uid)
				{ return std::find(Has.begin(), Has.end(), Uid) == Has.end(); });
				if (!Missing.empty())
				{
					Base::Write(Ours[Index], Ours.Env().Vals({{"user_ids", FValue::Ids(Missing.data(), static_cast<uint32_t>(Missing.size()), ST_IDS_ADD)}}));
				}
			}
		}

		// A company given without its contact gets a new one with its name, and whoever makes a
		// company works in it from then on, as in Odoo. All in one step: a refused company leaves
		// no contact behind.
		STRATA_METHOD("create", OnCreate)
		FRecordset OnCreate_Implementation(FSuper Super, FVals Vals)
		{
			FRecordset Made;
			Env().Atomic([&]
			{
				if (Vals.Get("parent_id").AsBool() && !Vals.Get("currency_id").AsBool()) // untested: without a parent there is no currency to find either
				{
					const FRecordset Parent = Sudo().Env()["res.company"].Browse({static_cast<st_id>(Vals.Get("parent_id").AsInt())}).Exists();
					Vals.Set("currency_id", Parent.IsEmpty() ? FValue() : Parent.Get("currency_id"));
				}
				if (!Vals.Get("partner_id").AsBool() && !Vals.Get("name").AsStr().empty())
				{
					const FRecordset Partner = Base::Create(Env()["res.partner"], Env().Vals({{"name", Vals.Get("name")}}));
					Vals.Set("partner_id", FValue::Ref(Partner.Id()));
				}
				Made = Super(Vals);
				if (!Env().IsSudo())
				{
					Base::Write(Env().User(), Env().Vals({{"company_ids", FValue::Link(Made)}}));
				}
				KeepTicked(Made);
			});
			return Made;
		}
	};

	// class Users(models.Model):
	//     _name = 'res.users'
	//     _inherits = {'res.partner': 'partner_id'}
	//
	// Someone who logs in. A user is a contact: the name, email and the rest are
	// kept on the linked res.partner. User 1 (base.user_root, "__system__") is the
	// system itself and never logs in; base.user_admin is made with the password
	// "admin", which must be changed at the first login.
	struct FResUsers : TModel<FResUsers>
	{
		static constexpr auto _name = "res.users";
		static constexpr auto _description = "User";
		// Odoo orders by "name, login"; name is kept on the contact, and a search cannot yet be ordered by a linked record's field.
		static constexpr auto _order = "name, login";
		static constexpr auto _rec_name = "name";
		static constexpr std::pair _inherits{"res.partner", "partner_id"};

		TMany2one<FResPartner> PartnerId = Many2one("partner_id", "res.partner").String("Related Partner").Required().OnDelete(Restrict).Index();
		FChar Login = Char("login").Required().Help("Used to log into the system");
		// The kept text (Argon2id, or an imported Odoo hash), never the password itself.
		FChar Password = Char("password").Copy(false).Secret().Help("Keep empty if you don't want the user to be able to connect on the system.");
		FBoolean Active = Boolean("active").Default(true);
		// Only who manages users is told it: a colleague in two companies may start in one the reader knows nothing of.
		TMany2one<FResCompany> CompanyId = Many2one("company_id", "res.company").String("Company").Required().DefaultFrom("_default_company").Groups("base.group_erp_manager").Help("The default company for this user.");
		FMany2many CompanyIds = Many2many("company_ids", "res.company").Relation("res_company_users_rel", "user_id", "cid").String("Companies");
		// Strata's own (the owner, 2026-12-12): the user works in every company, also those made
		// later, so that no list kept by hand locks a person out of one. Only the Settings role sets it.
		FBoolean AllCompanies = Boolean("all_companies").String("All Companies").Default(false).Help("The user works in every company, also those created later. Only the Settings role can change it.");
		// The roles the user holds, as stored: roles they are built on count as held too.
		FMany2many GroupIds = Many2many("group_ids", "res.groups").Relation("res_groups_users_rel", "uid", "gid").String("Groups");
		// Those that count in chosen companies only. A copy of the user is held to them too.
		FOne2many RoleLimitIds = One2many("role_limit_ids", "res.groups.limit", "user_id").String("Roles that count in some companies only").Copy(true);
		FBoolean Share = Boolean("share").String("Share User").Default(false).Help("External user with limited access, created only for the purpose of sharing data.");
		// Strata's own: set on base.user_admin, whose first password everyone knows.
		FBoolean MustChangePassword = Boolean("must_change_password").Default(false).Readonly().Help("The user is asked for a new password at the next login and can do nothing else until then.");

		FConstraint LoginKey = Unique("login_key", {"login"}, "You can not have two users with the same login!");

		// Not Odoo's, where every employee reads every user: a person reads the users who work in a
		// company that person is working in, themself among them; who manages users reads them all
		// (the owner, 2026-12-12). A user's contact stays everyone's, as in Odoo.
		FRecordRule EmployeeRule = Rule("res_users_rule_employee", FLocText("Base", "RuleUsersShared", "Users of the companies the user works in"),
		                                FDomain{{"company_ids", ST_IN, UserCompanies}})
		                               .OnFor({"base.group_user"});
		FRecordRule ManagerRule = Rule("res_users_rule_erp_manager", FLocText("Base", "RuleUsersAll", "Every user"), FDomain()).OnFor({"base.group_erp_manager"});

		// The companies any of `Users` works in.
		static std::vector<st_id> CompaniesOf(const FRecordset& Users)
		{
			std::vector<st_id> Out;
			const FRecordset All = Users.Sudo();
			for (uint32_t Index = 0; Index < All.Num(); ++Index)
			{
				const std::vector<st_id> Theirs = All[Index].Related("company_ids").Ids();
				Out.insert(Out.end(), Theirs.begin(), Theirs.end());
			}
			std::sort(Out.begin(), Out.end());                         // untested: without it a company is only asked after once for each of them
			Out.erase(std::unique(Out.begin(), Out.end()), Out.end()); // untested: as above
			return Out;
		}
		// Gives those of `Users` with "All companies" ticked every company they do not have.
		static void GiveAllCompanies(const FRecordset& Users)
		{
			const FRecordset All = Users.Sudo();
			const std::vector<st_id> Companies = Base::Search(All.Env()["res.company"], FDomain()).Ids();
			for (uint32_t Index = 0; Index < All.Num(); ++Index)
			{
				const std::vector<st_id> Has = All[Index].Related("company_ids").Ids();
				std::vector<st_id> Missing;
				std::copy_if(Companies.begin(), Companies.end(), std::back_inserter(Missing), [&](st_id Company)
				{ return std::find(Has.begin(), Has.end(), Company) == Has.end(); });
				if (!Missing.empty() && All[Index].Get("all_companies").AsBool())
				{
					Base::Write(All[Index], All.Env().Vals({{"company_ids", FValue::Ids(Missing.data(), static_cast<uint32_t>(Missing.size()), ST_IDS_ADD)}}));
				}
			}
		}
		// Who works everywhere is for the Settings role to say: `Vals` may not change it for anyone else.
		static void RequireMayTick(const FRecordset& Users, const FVals& Vals)
		{
			const FEnv Env = Users.Env();
			// untested (without "Env.IsSudo()"): the system holds every role; only code working under sudo for somebody else would show it
			if (!Vals.Has("all_companies") || Env.IsSudo() || Env.HasGroup("base.group_system"))
			{
				return;
			}
			const bool bWanted = Vals.Get("all_companies").AsBool();
			const FRecordset All = Users.Sudo();
			bool bChanges = All.IsEmpty() && bWanted; // a new user
			for (uint32_t Index = 0; Index < All.Num(); ++Index)
			{
				bChanges = bChanges || All[Index].Get("all_companies").AsBool() != bWanted;
			}
			if (bChanges)
			{
				throw FAccessError(FLocText("Base", "AllCompaniesBySettings", "Only the Settings role can change \"All companies\"."));
			}
		}

		// A change to who works where, or to who is active: the ticked keep every company, and no
		// company that had somebody is left with nobody.
		STRATA_METHOD("write", OnWrite)
		bool OnWrite_Implementation(FSuper Super, FVals Vals)
		{
			RequireMayTick(*this, Vals);
			// untested (always so; never so): looking after the companies at every change of a user would only take longer
			const bool bWhere = Vals.Has("company_ids") || Vals.Has("active") || Vals.Has("all_companies");
			if (!bWhere) // untested (never so): as above
			{
				return Super(Vals);
			}
			bool bDone = false;
			Env().Atomic([&]
			{
				const std::vector<st_id> Before = Env().IsSudo() ? std::vector<st_id>() : FResCompany::CompaniesWithPeople(Env().Sudo(), CompaniesOf(*this));
				bDone = Super(Vals);
				GiveAllCompanies(*this);
				FResCompany::RequireStaffed(Env().Sudo(), Before);
			});
			return bDone;
		}

		// A user made without a list of companies works in their own company. (Odoo starts the
		// list at the maker's current company and then refuses a user whose company is another.)
		STRATA_METHOD("create", OnCreate)
		FRecordset OnCreate_Implementation(FSuper Super, FVals Vals)
		{
			RequireMayTick(Env()["res.users"], Vals);
			if (Vals.Get("company_ids").IsNull())
			{
				const FValue Own = Vals.Get("company_id").IsNull() ? Base::DefaultCompany(Env()["res.users"]) : Vals.Get("company_id");
				if (!Own.IsNull())
				{
					Vals.Set("company_ids", FValue::Ids({static_cast<st_id>(Own.AsInt())}));
				}
			}
			const FRecordset Made = Super(Vals);
			GiveAllCompanies(Made);
			return Made;
		}

		// Odoo's _check_company: a user's own company is one of the companies they work in. So a
		// company taken away from a user is really gone: it cannot stay behind as their own.
		STRATA_CONSTRAINS("_check_company", CheckOwnCompany, "company_id", "company_ids")
		void CheckOwnCompany_Implementation()
		{
			const FRecordset All = Sudo(); // what the user has, not what the person saving may see of it
			for (uint32_t Index = 0; Index < All.Num(); ++Index)
			{
				const std::vector<st_id> Theirs = All[Index].Related("company_ids").Ids();
				if (std::find(Theirs.begin(), Theirs.end(), All[Index].Related("company_id").Id()) == Theirs.end())
				{
					throw FError(FLocText::Format(FLocText("Base", "UserCompanyNotTheirs", "{0}: the user's own company must be one of the companies they work in"), std::string(Base::DisplayName(All[Index]))));
				}
			}
		}
	};

	// class GroupsPrivilege(models.Model):
	//     _name = 'res.groups.privilege'
	//
	// A heading roles are shown under ("Sales", "Administration"). Kept so an Odoo
	// database's roles keep theirs when they are brought over.
	struct FResGroupsPrivilege : TModel<FResGroupsPrivilege>
	{
		static constexpr auto _name = "res.groups.privilege";
		static constexpr auto _description = "Privileges";
		static constexpr auto _order = "sequence, name, id";

		FChar Name = Char("name").Required();
		Strata::FText Description = Text("description");
		FInteger Sequence = Integer("sequence").Default(100);
		FOne2many GroupIds = One2many("group_ids", "res.groups", "privilege_id").String("Groups");
	};

	// class Groups(models.Model):
	//     _name = 'res.groups'
	//
	// A role. It can be built on other roles (implied_ids): it then has what they
	// have, and stays linked to them. What it changes on top is its own rows: in
	// ir.model.access (mode allow, remove or forbid) and in the three rule
	// switches. A remove takes back an allow of a role it is built on, for this
	// role only; a forbid holds for every role built on this one and can never be
	// undone by them. The checks that keep that true run when a role is saved.
	struct FResGroups : TModel<FResGroups>
	{
		static constexpr auto _name = "res.groups";
		static constexpr auto _description = "Access Groups";
		static constexpr auto _order = "full_name, id";
		static constexpr auto _rec_name = "full_name";

		FChar Name = Char("name").Required();
		// The name under its heading, as Odoo 19 shows a role: "Sales / Administrator".
		FChar FullName = Char("full_name").String("Role").Compute("_compute_full_name").Depends({"name", "privilege_id.name"}).Store();
		Strata::FText Comment = Text("comment");
		FBoolean Share = Boolean("share").String("Share Group").Default(false).Help("Group created to set access rights for sharing data with some users.");
		FInteger Sequence = Integer("sequence");
		FInteger SessionDays = Integer("session_days").String("Days a login lasts").Groups("base.group_system").Help("People with this role are logged out after this many days without use. 0: as in the settings. Where roles differ, the fewest days count.").Default(0);
		FConstraint SessionDaysInBounds = Check("session_days_in_bounds", FDomain{{"session_days", ST_GE, 0}, {"session_days", ST_LE, 3650}}, "The days a login lasts are from 1 to 3650, or 0 for what the settings say.");
		TMany2one<FResGroupsPrivilege> PrivilegeId = Many2one("privilege_id", "res.groups.privilege").String("Privilege").Index();
		FMany2many UserIds = Many2many("user_ids", "res.users").Relation("res_groups_users_rel", "gid", "uid").String("Users");
		FOne2many ModelAccess = One2many("model_access", "ir.model.access", "group_id").String("Access Controls");
		// The roles this one is built on ("Inherits" in Odoo), and those built on it.
		FMany2many ImpliedIds = Many2many("implied_ids", "res.groups").Relation("res_groups_implied_rel", "gid", "hid").String("Inherits").Help("Users of this group automatically inherit those groups");
		FMany2many ImpliedByIds = Many2many("implied_by_ids", "res.groups").Relation("res_groups_implied_rel", "hid", "gid").String("Implying Groups");
		// Record rules switched on for this role: allowing (Odoo's), forbidding, and not passing on an allow of a base role.
		FMany2many RuleGroups = Many2many("rule_groups", "ir.rule").Relation("rule_group_rel", "group_id", "rule_group_id").String("Rules");
		FMany2many ForbidRuleIds = Many2many("forbid_rule_ids", "ir.rule").Relation("rule_group_forbid_rel", "group_id", "rule_group_id").String("Forbidding Rules");
		FMany2many RemoveRuleIds = Many2many("remove_rule_ids", "ir.rule").Relation("rule_group_remove_rel", "group_id", "rule_group_id").String("Removed Rules");
		FOne2many LimitIds = One2many("limit_ids", "res.groups.limit", "group_id").String("People for whom it counts in some companies only").Copy(true); // a copy has the same people
		// What the role may do, counted with the roles it is built on, for the Settings screen: a
		// JSON document {"models": [{"model", "name", "read", "write", "create", "unlink", "never": [...]}],
		// "rules": [{"model", "text", "forbid"}], "rest": whether it also has every model no role is
		// given}. Worked out when read, never stored (src/Access.cpp, RoleSummary).
		FJson AccessSummary = Json("access_summary").String("What it may do").Compute("_compute_access_summary").Depends({"implied_ids", "rule_groups", "forbid_rule_ids", "remove_rule_ids", "model_access.model_id", "model_access.mode", "model_access.perm_read", "model_access.perm_write", "model_access.perm_create", "model_access.perm_unlink", "model_access.active"});

		STRATA_METHOD("_compute_full_name", ComputeFullName)
		void ComputeFullName_Implementation()
		{
			for (FResGroups& Role : *this)
			{
				const FRecordset Heading = Role.Related("privilege_id");
				Role.FullName = Heading.IsEmpty() ? std::string(Role.Name) : std::string(Heading.Get("name").AsStr()) + " / " + std::string(Role.Name);
			}
		}
	};

	// A role a person holds in chosen companies only (Strata's own; the owner, 2026-12-12). Without such a row a role
	// counts in every company. Every record is held to the roles that count in its own company; what belongs to no
	// company, to those that count in all the companies the person is working in. When the last of its companies is
	// deleted the row stays, and the role counts nowhere.
	struct FResGroupsLimit : TModel<FResGroupsLimit>
	{
		static constexpr auto _name = "res.groups.limit";
		static constexpr auto _description = "Role in Some Companies";
		static constexpr auto _order = "id";

		TMany2one<FResUsers> UserId = Many2one("user_id", "res.users").String("User").Required().Index().OnDelete(Cascade);
		TMany2one<FResGroups> GroupId = Many2one("group_id", "res.groups").String("Role").Required().Index().OnDelete(Cascade);
		FMany2many CompanyIds = Many2many("company_ids", "res.company").Relation("res_groups_limit_company_rel", "limit_id", "company_id").String("Counts in");

		FConstraint Once = Unique("user_group_uniq", {"user_id", "group_id"}, "This role has a line for this person already: add the company to it.");
	};

	// class IrModelAccess(models.Model):
	//     _name = 'ir.model.access'
	//
	// What a role may do with a model's records: read, write, create, unlink. With
	// no role it holds for every user. `mode` is Strata's: an allow (Odoo's only
	// kind), a remove (takes back what a base role allows, for this role only) or a
	// forbid (holds for this role and every role built on it; it wins over any allow).
	struct FIrModelAccess : TModel<FIrModelAccess>
	{
		static constexpr auto _name = "ir.model.access";
		static constexpr auto _description = "Model Access";
		static constexpr auto _order = "model_id, group_id, name, id";

		FChar Name = Char("name").Required().Index();
		FBoolean Active = Boolean("active").Default(true).Help("If you uncheck the active field, it will disable the ACL without deleting it (if you delete a native ACL, it will be re-created when you reload the module).");
		TMany2one<FIrModel> ModelId = Many2one("model_id", "ir.model").String("Model").Required().Index().OnDelete(Cascade);
		TMany2one<FResGroups> GroupId = Many2one("group_id", "res.groups").String("Group").Index().OnDelete(Restrict);
		FBoolean PermRead = Boolean("perm_read").String("Read Access").Default(false);
		FBoolean PermWrite = Boolean("perm_write").String("Write Access").Default(false);
		FBoolean PermCreate = Boolean("perm_create").String("Create Access").Default(false);
		FBoolean PermUnlink = Boolean("perm_unlink").String("Delete Access").Default(false);
		FSelection Mode = Selection("mode", {{"allow", "Allow"}, {"remove", "Remove"}, {"forbid", "Forbid"}})
		                      .Default("allow")
		                      .Required()
		                      .Help("Allow: the role may. Remove: what a role this one is built on allows, this role does not (roles built on this one are not touched). Forbid: no user holding this role may, whatever other roles allow; roles built on it cannot undo it.");

		// A row for every user can only allow: there is no role to remove from, and a forbid for everyone is no access row at all.
		FConstraint AllowOnlyForAll = Check("allow_only_for_all", FDomain{{"group_id", ST_NE, FValue()}} || FDomain{{"mode", ST_EQ, "allow"}}, "An access row for every user (no group) can only allow.");
	};

	// class IrRule(models.Model):
	//     _name = 'ir.rule'
	//
	// A record rule: which records of a model an operation may touch. Rules are
	// declared in C++ next to their model, each with a sentence an administrator
	// reads (`name`); domain_force is the condition printed for people and
	// imports, never read back. A global rule holds for everyone; any other is
	// switched on per role (res.groups' rule_groups, forbid_rule_ids,
	// remove_rule_ids). Rows are written by Strata only.
	struct FIrRule : TModel<FIrRule>
	{
		static constexpr auto _name = "ir.rule";
		static constexpr auto _description = "Record Rule";
		static constexpr auto _order = "model_id desc, id";

		FChar Name = Char("name").Index();
		FBoolean Active = Boolean("active").Default(true).Help("If you uncheck the active field, it will disable the record rule without deleting it (if you delete a native record rule, it may be re-created when you reload the module).");
		TMany2one<FIrModel> ModelId = Many2one("model_id", "ir.model").String("Model").Required().Index().OnDelete(Cascade);
		FMany2many Groups = Many2many("groups", "res.groups").Relation("rule_group_rel", "rule_group_id", "group_id");
		Strata::FText DomainForce = Text("domain_force").String("Domain");
		FBoolean PermRead = Boolean("perm_read").String("Read").Default(true);
		FBoolean PermWrite = Boolean("perm_write").String("Write").Default(true);
		FBoolean PermCreate = Boolean("perm_create").String("Create").Default(true);
		FBoolean PermUnlink = Boolean("perm_unlink").String("Delete").Default(true);
		// Declared, not worked out from `groups` as in Odoo: a rule switched on for no role is not global here.
		FBoolean Global = Boolean("global").Default(false).Help("If no group is specified the rule is global and applied to everyone");
	};

	// class APIKeys(models.Model):
	//     _name = 'res.users.apikeys'
	//
	// A key a script logs in with instead of a password. The key is shown once
	// when it is made; only `index` (its first 8 characters, to find the row) and
	// a hash of it are kept.
	struct FResUsersApikeys : TModel<FResUsersApikeys>
	{
		static constexpr auto _name = "res.users.apikeys";
		static constexpr auto _description = "Users API Keys";
		static constexpr auto _order = "id";

		FChar Name = Char("name").String("Description").Required();
		TMany2one<FResUsers> UserId = Many2one("user_id", "res.users").Required().Index().OnDelete(Cascade);
		FChar Scope = Char("scope");
		FChar Index = Char("index").Size(8).Required().Index();
		// "$sha256$<hex>" for keys made here; a key brought over from Odoo keeps its passlib text.
		FChar Key = Char("key").Required().Copy(false).Secret();
		FDatetime ExpirationDate = Datetime("expiration_date");
	};

	// The sessions people are logged in with (Strata's own: Odoo keeps them in
	// files). Only the SHA-256 of a session's token is kept, so a copy of the
	// table logs no one in. A "device" row marks a browser that logged in before.
	struct FResUsersSession : TModel<FResUsersSession>
	{
		static constexpr auto _name = "res.users.session";
		static constexpr auto _description = "User Session";
		static constexpr auto _order = "id";

		TMany2one<FResUsers> UserId = Many2one("user_id", "res.users").Required().Index().OnDelete(Cascade);
		// A login: the row of the browser it was made in, which is a stranger again when somebody ends the login.
		TMany2one<FResUsersSession> DeviceId = Many2one("device_id", "res.users.session").Index().OnDelete(SetNull);
		FChar TokenHash = Char("token_hash").Required().Copy(false).Secret();
		FSelection Kind = Selection("kind", {{"session", "Session"}, {"device", "Device"}}).Default("session").Required();
		FDatetime LastSeen = Datetime("last_seen");
		FDatetime Expires = Datetime("expires").Index();
		// Where it was logged in from, for the person to know it by: "Edge", "Windows" and the network address.
		FChar Browser = Char("browser");
		FChar System = Char("system");
		FChar Address = Char("address");
		// A device row: until when a login there is not asked for a second code.
		FDatetime TrustedUntil = Datetime("trusted_until");
		// The passkey that opened it, if one did: it is then held to have passed the second step, whatever the settings
		// ask, and ends when the passkey is taken away.
		TMany2one<FResUsersPasskey> PasskeyId = Many2one("passkey_id", "res.users.passkey").Index().OnDelete(SetNull);
		// The companies the user ticked to work in, the current one first: a list of ids. Kept
		// here, on the server, so that what a browser works in is not the browser's to say.
		FJson Companies = Json("companies");

		FConstraint TokenHashUnique = Unique("token_hash_uniq", {"token_hash"}, "A session token is given once.");
	};

	// A user's second step at login (Odoo's totp_secret and its wizard): the secret their phone makes
	// codes from, and the codes to write down. No role changes it; src/TwoFactor.cpp alone works with it.
	struct FResUsersTwofactor : TModel<FResUsersTwofactor>
	{
		static constexpr auto _name = "res.users.twofactor";
		static constexpr auto _description = "Two-Factor Login";
		static constexpr auto _order = "id";

		TMany2one<FResUsers> UserId = Many2one("user_id", "res.users").Required().Index().OnDelete(Cascade);
		// In base32, as the phone is given it. Empty: not switched on.
		FChar Secret = Char("secret").Copy(false).Secret();
		// Being set up: it becomes the secret once a code made from it was typed.
		FChar WaitingSecret = Char("waiting_secret").Copy(false).Secret();
		// When that began, and the wrong codes typed since: it lapses, so that nobody else finishes what was left lying.
		FDatetime WaitingSince = Datetime("waiting_since");
		FInteger WaitingWrong = Integer("waiting_wrong").Default(0);
		// The half minute the last code taken was made for: none is taken twice.
		FInteger LastStep = Integer("last_step").Default(0);
		// Wrong codes since the last right one, and when the last of them came.
		FInteger WrongCodes = Integer("wrong_codes").Default(0);
		FDatetime WrongAt = Datetime("wrong_at");
		// SHA-256 of each code written down that was not used yet.
		FJson BackupCodes = Json("backup_codes").Secret();

		FConstraint UserUnique = Unique("user_uniq", {"user_id"}, "Two-factor login was just changed somewhere else. Try again.");
	};

	// A passkey of a user (Odoo's auth.passkey.key): the public half of a key their device keeps. No role changes it;
	// src/Passkeys.cpp alone works with it.
	struct FResUsersPasskey : TModel<FResUsersPasskey>
	{
		static constexpr auto _name = "res.users.passkey";
		static constexpr auto _description = "Passkey";
		static constexpr auto _order = "id";

		FChar Name = Char("name").Required();
		TMany2one<FResUsers> UserId = Many2one("user_id", "res.users").Required().Index().OnDelete(Cascade);
		// Both in base64 as URLs take it. The id is the device's name for the key.
		FChar CredentialId = Char("credential_id").Required().Copy(false).Secret();
		FChar PublicKey = Char("public_key").Required().Copy(false).Secret();
		// The server name it was made for: it works under no other.
		FChar Host = Char("host").String("Server name").Required();
		// How often the device says it was used; 0 for one that does not count.
		FInteger SignCount = Integer("sign_count").Default(0);
		FDatetime LastUsed = Datetime("last_used");

		FConstraint CredentialUnique = Unique("credential_uniq", {"credential_id"}, "This passkey is already known.");
	};

	struct FResUsersAgentApp;

	// An AI agent that works for a user, and the key it connects with. No role changes it; src/Agents.cpp alone works
	// with it, and with the two below.
	struct FResUsersAgent : TModel<FResUsersAgent>
	{
		static constexpr auto _name = "res.users.agent";
		static constexpr auto _description = "AI Agent";
		static constexpr auto _order = "id desc";

		FChar Name = Char("name").Required();
		TMany2one<FResUsers> UserId = Many2one("user_id", "res.users").Required().Index().OnDelete(Cascade);
		// Eight characters of the key to find the row by, and the SHA-256 of all of it.
		FChar Index = Char("index").Size(8).Required().Index();
		FChar KeyHash = Char("key_hash").Required().Copy(false).Secret();
		FDatetime ExpirationDate = Datetime("expiration_date");
		// When somebody stopped it. It never works again.
		FDatetime Stopped = Datetime("stopped");
		TOne2many<FResUsersAgentApp> AppIds = One2many("app_ids", "res.users.agent.app", "agent_id");
	};

	// What an agent may do with the records of one app.
	struct FResUsersAgentApp : TModel<FResUsersAgentApp>
	{
		static constexpr auto _name = "res.users.agent.app";
		static constexpr auto _description = "What an AI Agent May Touch";
		static constexpr auto _order = "app, id";

		TMany2one<FResUsersAgent> AgentId = Many2one("agent_id", "res.users.agent").Required().Index().OnDelete(Cascade);
		FChar App = Char("app").Required();
		FBoolean MayLook = Boolean("may_look").Default(false);
		FBoolean MayChange = Boolean("may_change").Default(false);
		FBoolean MayDelete = Boolean("may_delete").Default(false);

		FConstraint Once = Unique("agent_app_uniq", {"agent_id", "app"}, "Each app is ticked once.");
	};

	// What an agent did, or was refused, for its person to read. No values are kept, only what was touched.
	struct FResUsersAgentDeed : TModel<FResUsersAgentDeed>
	{
		static constexpr auto _name = "res.users.agent.deed";
		static constexpr auto _description = "What an AI Agent Did";
		static constexpr auto _order = "id desc";

		TMany2one<FResUsersAgent> AgentId = Many2one("agent_id", "res.users.agent").Required().Index().OnDelete(Cascade);
		FChar Tool = Char("tool").Required(); // as ServerMcp.cpp names it
		FChar Model = Char("model");
		FChar RecordIds = Char("record_ids"); // "5, 7", of what was changed
		FChar Fields = Char("fields");        // the fields that were given values, or the method called
		FInteger Records = Integer("records").Default(0);
		FInteger Times = Integer("times").Default(1);         // a day's looks and refusals of one kind are one line
		FBoolean Changed = Boolean("changed").Default(false); // something was changed by it: never joined with another
		FBoolean Refused = Boolean("refused").Default(false);
	};

	// What was done to the way a user logs in, for them and whoever manages users to see.
	struct FResUsersHistory : TModel<FResUsersHistory>
	{
		static constexpr auto _name = "res.users.history";
		static constexpr auto _description = "User Login History";
		static constexpr auto _order = "id desc";

		TMany2one<FResUsers> UserId = Many2one("user_id", "res.users").Required().Index().OnDelete(Cascade);
		TMany2one<FResUsers> ById = Many2one("by_id", "res.users").String("Done by");
		FSelection What = Selection("what", {{"two_factor_on", "Two-factor login switched on"}, {"two_factor_off", "Two-factor login switched off"}, {"codes_made", "New backup codes made"}, {"code_used", "A backup code was used"}, {"codes_wrong", "Wrong codes were typed again and again"}, {"passkey_made", "Passkey made"}, {"passkey_removed", "Passkey taken away"}, {"agent_made", "AI agent made"}, {"agent_changed", "What an AI agent may touch changed"}, {"agent_stopped", "AI agent stopped"}, {"password_changed", "Password changed"}, {"password_given", "Password given by somebody else"}, {"password_set", "Password set on the server itself"}, {"key_made", "API key made"}, {"key_revoked", "API key taken away"}}).Required();
	};

	// class IrModel(models.Model):
	//     _name = 'ir.model'
	//
	// One row per model of the database, written by Strata itself whenever an app
	// is installed or upgraded (Odoo's _reflect_models). Every app that declares a
	// model or adds to it gives the row the external id <app>.model_<name with dots
	// as underscores>, as Odoo does, so a data file names it: model_id:id = sale.model_sale_order.
	struct FIrModel : TModel<FIrModel>
	{
		static constexpr auto _name = "ir.model";
		static constexpr auto _description = "Models";
		static constexpr auto _order = "model";

		FChar Name = Char("name").String("Model Description").Required().Readonly();
		FChar Model = Char("model").Required().Index().Readonly();
		Strata::FText Info = Text("info").String("Information").Readonly();
		FBoolean Transient = Boolean("transient").String("Transient Model").Readonly();

		FConstraint ModelUnique = Unique("obj_name_uniq", {"model"}, "Each model must have a unique name.");
	};

	// class IrModelData(models.Model):
	//     _name = 'ir.model.data'
	//
	// The id a data file gives a record ("base.USD"): which record it is. Loading
	// the file again finds the record through it and updates it. Env().Ref() reads it.
	struct FIrModelData : TModel<FIrModelData>
	{
		static constexpr auto _name = "ir.model.data";
		static constexpr auto _description = "Model Data";
		static constexpr auto _order = "module, model, name";
		static constexpr auto _rec_name = "complete_name";

		FChar Name = Char("name").String("External Identifier").Required().Index();
		FChar Module = Char("module").Required().Index();
		FChar Model = Char("model").String("Model Name").Required().Index();
		FInteger ResId = Integer("res_id").String("Record ID").Index();
		FBoolean Noupdate = Boolean("noupdate").String("Non Updatable").Default(false).Help("Set on ids given from code (FIrModelData::Assign). A record a data file made follows its file on every upgrade.");
		FChar CompleteName = Char("complete_name").String("Complete ID").Compute("_compute_complete_name").Depends({"module", "name"});

		FConstraint NameUnique = Unique("module_name_uniq", {"module", "name"}, "Another record of this app already has that external id");

		// Gives a record made in code (an install hook, say) an external id, so
		// Env().Ref("sale.default_team") finds it. Data files never touch such a record.
		static void Assign(const FEnv& Env, std::string_view ExternalId, const FRecordset& Record)
		{
			const size_t Dot = ExternalId.find('.');
			if (Dot == std::string_view::npos || Record.Num() != 1)
			{
				throw FError("an external id is written 'app.name' and names one record");
			}
			const FRecordset Rows = Env["ir.model.data"];
			const FVals Values = Env.Vals({{"module", ExternalId.substr(0, Dot)}, {"name", ExternalId.substr(Dot + 1)}, {"model", Record.Model()}, {"res_id", static_cast<int64_t>(Record.Id())}, {"noupdate", true}});
			const FRecordset Had = Base::Search(Rows, FDomain{{"module", ST_EQ, ExternalId.substr(0, Dot)}, {"name", ST_EQ, ExternalId.substr(Dot + 1)}});
			if (Had.IsEmpty())
			{
				Base::Create(Rows, Values);
			}
			else
			{
				Base::Write(Had, Values);
			}
		}

		STRATA_METHOD("_compute_complete_name", ComputeCompleteName)
		void ComputeCompleteName_Implementation()
		{
			for (FIrModelData& Row : *this)
			{
				Row.CompleteName = std::string(Row.Module) + "." + std::string(Row.Name);
			}
		}
	};

	// class Module(models.Model):
	//     _name = 'ir.module.module'
	//
	// One row per app the database has met: whether it is installed, and at which
	// version. An app whose version here is older than the one mounted is upgraded.
	struct FIrModuleModule : TModel<FIrModuleModule>
	{
		static constexpr auto _name = "ir.module.module";
		static constexpr auto _description = "Module";
		static constexpr auto _order = "name";

		FChar Name = Char("name").String("Technical Name").Required().Index().Readonly();
		FChar Shortdesc = Char("shortdesc").String("Module Name").Readonly();
		FChar Summary = Char("summary").Readonly();
		FChar LatestVersion = Char("latest_version").String("Installed Version").Readonly();
		FSelection State = Selection("state", {{"uninstallable", "Uninstallable"}, {"uninstalled", "Not Installed"}, {"installed", "Installed"}, {"to upgrade", "To be upgraded"}, {"to remove", "To be removed"}, {"to install", "To be installed"}}).String("Status").Default("uninstalled").Readonly().Index();

		FConstraint NameUnique = Unique("name_uniq", {"name"}, "The name of the module must be unique!");
	};

	namespace Detail
	{
		// A sequence's prefix or suffix, with %(year)s and its like filled in.
		inline std::string SequenceText(std::string_view Pattern)
		{
			if (Pattern.find("%(") == std::string_view::npos)
			{
				return std::string(Pattern);
			}
			const FDatetimeValue Moment = Now();
			const FDateValue Day{Moment.Micros / MicrosPerDay};
			const int64_t Seconds = (Moment.Micros - Day.Days * MicrosPerDay) / 1000000;
			const auto Digits = [](int64_t Number, int Width)
			{
				char Buffer[24];
				std::snprintf(Buffer, sizeof(Buffer), "%0*lld", Width, static_cast<long long>(Number));
				return std::string(Buffer);
			};
			std::string Out;
			for (size_t At = 0; At < Pattern.size();)
			{
				const size_t Close = Pattern.compare(At, 2, "%(") == 0 ? Pattern.find(")s", At) : std::string_view::npos;
				if (Close == std::string_view::npos)
				{
					Out += Pattern[At++];
					continue;
				}
				const std::string_view Name = Pattern.substr(At + 2, Close - At - 2);
				if (Name == "year")
				{
					Out += std::to_string(Day.Year());
				}
				else if (Name == "y")
				{
					Out += Digits(Day.Year() % 100, 2);
				}
				else if (Name == "month")
				{
					Out += Digits(Day.Month(), 2);
				}
				else if (Name == "day")
				{
					Out += Digits(Day.Day(), 2);
				}
				else if (Name == "doy")
				{
					Out += Digits(Day.Days - FDateValue::Of(Day.Year(), 1, 1).Days + 1, 3);
				}
				else if (Name == "h24")
				{
					Out += Digits(Seconds / 3600, 2);
				}
				else if (Name == "min")
				{
					Out += Digits(Seconds / 60 % 60, 2);
				}
				else if (Name == "sec")
				{
					Out += Digits(Seconds % 60, 2);
				}
				else
				{
					throw FError("a sequence has '%(" + std::string(Name) + ")s' in its prefix or suffix; it can be year, y, month, day, doy, h24, min or sec");
				}
				At = Close + 2;
			}
			return Out;
		}
	} // namespace Detail

	// class IrSequence(models.Model):
	//     _name = 'ir.sequence'
	//
	// Numbers given out one after another, for order and invoice names:
	//   Order.Name = FIrSequence::Next(Env(), "sale.order");        // "S00042"
	struct FIrSequence : TModel<FIrSequence>
	{
		static constexpr auto _name = "ir.sequence";
		static constexpr auto _description = "Sequence";
		static constexpr auto _order = "name";

		FChar Name = Char("name").Required();
		FChar Code = Char("code").String("Sequence Code").Index();
		FSelection Implementation = Selection("implementation", {{"standard", "Standard"}, {"no_gap", "No gap"}}).Default("standard").Required().Help("Both give every number once and in order. Strata keeps the sequence's row locked until the transaction ends, so neither leaves gaps.");
		FBoolean Active = Boolean("active").Default(true);
		FChar Prefix = Char("prefix").Help("Text before the number. May hold %(year)s, %(y)s, %(month)s, %(day)s, %(doy)s, %(h24)s, %(min)s, %(sec)s.");
		FChar Suffix = Char("suffix").Help("Text after the number.");
		FInteger NumberNext = Integer("number_next").String("Next Number").Default(1).Required();
		FInteger NumberIncrement = Integer("number_increment").String("Step").Default(1).Required();
		FInteger Padding = Integer("padding").String("Sequence Size").Default(0).Required().Help("The number is filled with zeros on the left up to this many digits.");
		FMany2one CompanyId = Many2one("company_id", "res.company").String("Company");

		// Not Odoo's, where every employee reads every sequence: a person reads those of no company
		// and of the companies they work in; the Settings role, which keeps them, reads them all
		// (the owner, 2026-12-12; problem 167).
		FRecordRule CompanyRule = Rule("ir_sequence_rule_company", FLocText("Base", "RuleSequenceCompany", "Sequences of every company, and of the companies the user works in"),
		                               FDomain{{"company_id", ST_EQ, FValue()}} || FDomain{{"company_id", ST_PARENT_OF, UserCompanies}})
		                              .OnFor({"base.group_user"});
		FRecordRule SystemRule = Rule("ir_sequence_rule_system", FLocText("Base", "RuleSequenceAll", "Every sequence"), FDomain()).OnFor({"base.group_system"});

		// The next name of this sequence: takes the number and moves the sequence on.
		STRATA_METHOD("next_by_id", NextById)
		std::string NextById_Implementation()
		{
			const FRecordset Self(*this);
			Self.EnsureOne();
			// As Odoo: whoever may read a sequence may take its next number; the counting itself is the system's.
			Self.CheckAccess(EPerm::Read);
			const int64_t Step = NumberIncrement;
			std::string Number = std::to_string(Self.Sudo().Increment("number_next", Step ? Step : 1));
			const int64_t Width = Padding;
			if (static_cast<int64_t>(Number.size()) < Width)
			{
				Number.insert(0, static_cast<size_t>(Width) - Number.size(), '0');
			}
			return Detail::SequenceText(std::string(Prefix)) + Number + Detail::SequenceText(std::string(Suffix));
		}

		// The next name of the sequence with this code: the one of the company the
		// work is being done for, or else one shared by all. Empty when there is none.
		STRATA_METHOD("next_by_code", NextByCode)
		std::string NextByCode_Implementation(std::string_view SequenceCode)
		{
			const FRecordset Sequences = Env()["ir.sequence"];
			const FRecordset Company = Env().Company();
			FRecordset Found;
			if (!Company.IsEmpty())
			{
				Found = Base::Search(Sequences, FDomain{{"code", ST_EQ, SequenceCode}, {"company_id", ST_EQ, FValue::Ref(Company.Id())}}.Limit(1));
			}
			if (Found.IsEmpty())
			{
				Found = Base::Search(Sequences, FDomain{{"code", ST_EQ, SequenceCode}, {"company_id", ST_EQ, FValue()}}.Limit(1));
			}
			return Found.IsEmpty() ? std::string() : Cast<FIrSequence>(Found).NextById();
		}

		// self.env['ir.sequence'].next_by_code(code), in one call.
		static std::string Next(const FEnv& Env, std::string_view SequenceCode)
		{
			return Cast<FIrSequence>(Env["ir.sequence"]).NextByCode(SequenceCode);
		}
	};

	// class ResConfigSettings(models.TransientModel):
	//     _name = 'res.config.settings'
	//
	// What an administrator can choose, one field per setting: an app adds its own with a class that
	// extends this one. Each is kept per company, or once for the whole database (ForDatabase), as a
	// row of ir.setting; the model itself holds no records. Env().Setting("<name>") reads one,
	// default_get gives a screen all of them, set_values keeps what was changed (src/Settings.cpp).
	struct FResConfigSettings : TModel<FResConfigSettings>
	{
		static constexpr auto _name = "res.config.settings";
		static constexpr auto _description = "Settings";
		static constexpr auto _abstract = true;

		// Odoo turns these fields on by itself once there is a second company; here it is a choice (the owner, 2026-12-10).
		FBoolean MultiCompany = Boolean("group_multi_company").String("Multi-company").Help("Work in several companies: shows who works where, and which company a record belongs to.").Default(false).ForDatabase().ImpliedGroup("base.group_multi_company");
		FBoolean CompanyBranches = Boolean("group_company_branches").String("Branches").Help("A company can be a branch of another: it has what its parent company shares, uses its settings and rates where it has none of its own, and keeps its own records apart.").Default(false).ForDatabase().ImpliedGroup("base.group_company_branches");
		// Odoo's auth_password_policy.minlength. Never under 8, whatever is kept (Auth::MinPassword).
		FInteger PasswordMinlength = Integer("password_minlength").String("Shortest password").Help("How many characters a password has at the least. 8 or more.").Default(8).Required().ForDatabase().Replaces("auth_password_policy.minlength");
		FInteger SessionDays = Integer("session_days").String("Days a login lasts").Help("A login that is not used for this many days ends. Any use starts the count again.").Default(7).Required().ForDatabase();
		FSelection TwoFactorFor = Selection("two_factor_for", {{"nobody", "Nobody"}, {"administrators", "Administrators"}, {"everyone", "Everyone"}}).String("Two-factor login is required of").Help("They set it up at their next login and reach nothing else before. Anybody may switch it on for themselves.").Default("nobody").Required().ForDatabase();
		// How dates, times and numbers read for the company's people; each of them may choose their own.
		FSelection DateFormat = Selection("date_format", {{"mdy", "12/31/2026"}, {"dmy", "31/12/2026"}, {"dmy_dot", "31.12.2026"}, {"iso", "2026-12-31"}}).String("Dates").Default("mdy").Required();
		FSelection TimeFormat = Selection("time_format", {{"12", "02:05:37 PM"}, {"24", "14:05:37"}}).String("Times").Default("12").Required();
		FSelection NumberFormat = Selection("number_format", {{"comma_dot", "1,000.00"}, {"dot_comma", "1.000,00"}, {"space_comma", "1 000,00"}, {"apostrophe_dot", "1'000.00"}}).String("Numbers").Default("comma_dot").Required();
	};

	// class ResUsersSettings(models.Model):
	//     _name = 'res.users.settings'
	//
	// What each user chooses for themselves: the same as res.config.settings, kept per user.
	struct FResUsersSettings : TModel<FResUsersSettings>
	{
		static constexpr auto _name = "res.users.settings";
		static constexpr auto _description = "User Settings";
		static constexpr auto _abstract = true;

		FSelection Theme = Selection("theme", {{"dark", "Dark"}, {"light", "Light"}}).String("Colours").Help("How the screens look, wherever you log in.").Default("dark").Required();
		// Empty: as the company has it (res.config.settings' date_format, time_format, number_format).
		FSelection OwnDateFormat = Selection("own_date_format", {{"mdy", "12/31/2026"}, {"dmy", "31/12/2026"}, {"dmy_dot", "31.12.2026"}, {"iso", "2026-12-31"}}).String("Dates").Help("Empty: as your company has it.");
		FSelection OwnTimeFormat = Selection("own_time_format", {{"12", "02:05:37 PM"}, {"24", "14:05:37"}}).String("Times").Help("Empty: as your company has it.");
		FSelection OwnNumberFormat = Selection("own_number_format", {{"comma_dot", "1,000.00"}, {"dot_comma", "1.000,00"}, {"space_comma", "1 000,00"}, {"apostrophe_dot", "1'000.00"}}).String("Numbers").Help("Empty: as your company has it.");
		// Odoo's res.users.tz: a name like America/Chicago. Empty: the clock of the browser.
		FChar Tz = Char("tz").String("Time zone").Help("Times are shown on this clock, such as America/Chicago. Empty: your browser's.");
	};

	// Where the values of settings are (Strata's own; Odoo spreads them over ir.config_parameter,
	// ir.default, the company and the roles): a row with the value everyone starts with, made when
	// the app is installed, and one for each company or user with a value of their own. Rows are
	// written by Strata only; an administrator reads them.
	struct FIrSetting : TModel<FIrSetting>
	{
		static constexpr auto _name = "ir.setting";
		static constexpr auto _description = "Setting";
		static constexpr auto _order = "key, id";
		static constexpr auto _rec_name = "key";

		FChar Key = Char("key").String("Setting").Required().Index();
		FChar App = Char("app").Required().Index();
		FSelection Level = Selection("level", {{"database", "Database"}, {"company", "Company"}, {"user", "User"}}).String("Kept per").Required();
		// Whose value the row holds: "default", "company,3" or "user,5".
		FChar Scope = Char("scope").Required();
		TMany2one<FResCompany> CompanyId = Many2one("company_id", "res.company").String("Company").OnDelete(Cascade);
		TMany2one<FResUsers> UserId = Many2one("user_id", "res.users").String("User").OnDelete(Cascade);
		// As readable text: true, 100, 2026-12-11, a record's id. A secret one is kept apart and never sent.
		Strata::FText Value = Text("value");
		Strata::FText SecretValue = Text("secret_value").Copy(false).Secret();
		FBoolean IsSecret = Boolean("is_secret").String("Secret").Default(false);

		FConstraint KeyUnique = Unique("key_scope_uniq", {"key", "scope"}, "Someone else just changed this setting. Try again.");
		FRecordRule CompanyRule = Rule("ir_setting_company_rule", FLocText("Base", "RuleSettingCompany", "Settings of every company, and of the companies the user works in"),
		                               FDomain{{"company_id", ST_EQ, FValue()}} || FDomain{{"company_id", ST_IN, UserCompanies}})
		                              .Global();
	};

	// class IrConfigParameter(models.Model):
	//     _name = 'ir.config_parameter'
	//
	// Values kept by key, for what no app declares a setting for.
	struct FIrConfigParameter : TModel<FIrConfigParameter>
	{
		static constexpr auto _name = "ir.config_parameter";
		static constexpr auto _description = "System Parameter";
		static constexpr auto _rec_name = "key";
		static constexpr auto _order = "key";

		FChar Key = Char("key").Required().Index();
		Strata::FText Value = Text("value").Required();

		FConstraint KeyUnique = Unique("key_uniq", {"key"}, "Key must be unique.");

		STRATA_METHOD("get_param", GetParam)
		std::string GetParam_Implementation(std::string_view ParamKey, std::string_view Default)
		{
			const FRecordset Found = Base::Search(Env()["ir.config_parameter"], FDomain{{"key", ST_EQ, ParamKey}}.Limit(1));
			return Found.IsEmpty() ? std::string(Default) : std::string(Found.Get("value").AsStr());
		}

		// Sets a parameter; an empty value removes it. True if it had a value before.
		STRATA_METHOD("set_param", SetParam)
		bool SetParam_Implementation(std::string_view ParamKey, std::string_view NewValue)
		{
			const FRecordset Parameters = Env()["ir.config_parameter"];
			const FRecordset Found = Base::Search(Parameters, FDomain{{"key", ST_EQ, ParamKey}}.Limit(1));
			if (Found.IsEmpty())
			{
				if (!NewValue.empty())
				{
					Base::Create(Parameters, Env().Vals({{"key", ParamKey}, {"value", NewValue}}));
				}
				return false;
			}
			if (NewValue.empty())
			{
				Base::Unlink(Found);
			}
			else
			{
				Base::Write(Found, Env().Vals({{"value", NewValue}}));
			}
			return true;
		}
	};

	// class IrCron(models.Model):
	//     _name = 'ir.cron'
	//
	// A method to run again and again: `method` of `model`, called on the model
	// (no records), every `interval_number` `interval_type`. Odoo keeps Python
	// code here; Strata names a method. The server runs the jobs that are due.
	struct FIrCron : TModel<FIrCron>
	{
		static constexpr auto _name = "ir.cron";
		static constexpr auto _description = "Scheduled Actions";
		static constexpr auto _order = "priority, id";

		FChar Name = Char("name").Required();
		FChar Model = Char("model").Required().Help("The model whose method is called, like 'sale.order'.");
		FChar Method = Char("method").Required().Help("The method to call, like '_cron_send_reminders'. It takes nothing and is called on the model.");
		FInteger IntervalNumber = Integer("interval_number").String("Repeat every").Default(1).Required();
		FSelection IntervalType = Selection("interval_type", {{"minutes", "Minutes"}, {"hours", "Hours"}, {"days", "Days"}, {"weeks", "Weeks"}, {"months", "Months"}}).String("Interval Unit").Default("months").Required();
		FDatetime Nextcall = Datetime("nextcall").String("Next Execution Date").Required().DefaultFrom("_default_now");
		FDatetime Lastcall = Datetime("lastcall").String("Last Execution Date");
		FBoolean Active = Boolean("active").Default(true);
		FInteger Priority = Integer("priority").Default(5).Help("Jobs due at the same time run lowest number first.");
		FInteger FailureCount = Integer("failure_count").Default(0).Help("How many times in a row the job failed.");
		Strata::FText LastError = Text("last_error").Help("What went wrong the last time the job failed.");

		FConstraint IntervalPositive = Check("check_strictly_positive_interval", FDomain{{"interval_number", ST_GT, 0}}, "The interval number must be a strictly positive number.");
	};

	namespace Detail
	{
		// The name of the outermost element of an XML text: "form" for "<form string=...>".
		inline std::string RootTag(std::string_view Xml)
		{
			for (size_t At = Xml.find('<'); At != std::string_view::npos; At = Xml.find('<', At + 1))
			{
				if (At + 1 < Xml.size() && (Xml[At + 1] == '?' || Xml[At + 1] == '!'))
				{
					continue; // <?xml ...?> and comments
				}
				size_t End = At + 1;
				while (End < Xml.size() && Xml[End] != ' ' && Xml[End] != '>' && Xml[End] != '/' && Xml[End] != '\n' && Xml[End] != '\t' && Xml[End] != '\r')
				{
					++End;
				}
				return std::string(Xml.substr(At + 1, End - At - 1));
			}
			return std::string();
		}
	} // namespace Detail

	// class View(models.Model):
	//     _name = 'ir.ui.view'
	//
	// A screen, written in Odoo's XML: a form, a list, a search panel, a kanban
	// board. A view with `inherit_id` changes another one, with <xpath> or by
	// naming the element; any app can change any view that way. What a client
	// gets is the view with every such change applied (Base::GetView).
	struct FIrUiView : TModel<FIrUiView>
	{
		static constexpr auto _name = "ir.ui.view";
		static constexpr auto _description = "View";
		static constexpr auto _order = "priority, name, id";

		FChar Name = Char("name").String("View Name").Required();
		FChar Model = Char("model").Index();
		FChar Key = Char("key").Index();
		FInteger Priority = Integer("priority").String("Sequence").Default(16).Required();
		FSelection Type = Selection("type", {{"list", "List"}, {"form", "Form"}, {"search", "Search"}, {"kanban", "Kanban"}, {"graph", "Graph"}, {"pivot", "Pivot"}, {"calendar", "Calendar"}, {"gantt", "Gantt"}, {"activity", "Activity"}}).String("View Type").Help("Taken from the view's outermost element when it is not given.");
		Strata::FText ArchDb = Text("arch_db").String("Arch Blob");
		// What data files and people write; it is kept in arch_db.
		Strata::FText Arch = Text("arch").String("View Architecture").Compute("_compute_arch").Inverse("_inverse_arch").Depends({"arch_db"});
		TMany2one<FIrUiView> InheritId = Many2one("inherit_id", "ir.ui.view").String("Inherited View").OnDelete(Restrict).Index();
		TOne2many<FIrUiView> InheritChildrenIds = One2many("inherit_children_ids", "ir.ui.view", "inherit_id").String("Views which inherit from this one");
		FSelection Mode = Selection("mode", {{"primary", "Base view"}, {"extension", "Extension View"}}).String("View inheritance mode").Help("Left empty, a view with an inherited view changes that view (extension), and one without stands on its own (primary). 'primary' on a view with an inherited view makes a new view of its own out of the other.");
		FBoolean Active = Boolean("active").Default(true);

		STRATA_METHOD("_compute_arch", ComputeArch)
		void ComputeArch_Implementation()
		{
			for (FIrUiView& View : *this)
			{
				View.Arch = std::string(View.ArchDb);
			}
		}

		STRATA_METHOD("_inverse_arch", InverseArch)
		void InverseArch_Implementation()
		{
			for (FIrUiView& View : *this)
			{
				const std::string Xml = View.Arch;
				View.ArchDb = Xml;
				if (std::string(View.Type).empty() && FRecordset(View).Get("inherit_id").IsNull())
				{
					const std::string Root = Detail::RootTag(Xml);
					View.Type = Root == "tree" ? std::string("list") : Root; // Odoo called lists trees until version 17
				}
			}
		}

		// Whether this view changes another one, rather than standing on its own.
		bool IsExtension() const
		{
			const std::string Said = Mode;
			return Said.empty() ? !FRecordset(*this).Get("inherit_id").IsNull() : Said == "extension";
		}
	};

	// class IrActionsActWindow(models.Model):
	//     _name = 'ir.actions.act_window'
	//
	// "Open these records": what a menu entry or a button leads to.
	struct FIrActionsActWindow : TModel<FIrActionsActWindow>
	{
		static constexpr auto _name = "ir.actions.act_window";
		static constexpr auto _description = "Action Window";
		static constexpr auto _table = "ir_act_window";
		static constexpr auto _order = "name";

		FChar Name = Char("name").String("Action Name").Required();
		FChar Type = Char("type").Default("ir.actions.act_window").Required();
		FChar ResModel = Char("res_model").String("Destination Model").Required().Help("Model name of the object to open in the view window");
		FChar ViewMode = Char("view_mode").Default("list,form").Required().Help("The kinds of view to offer, first one first, separated by commas: list,form,kanban");
		TMany2one<FIrUiView> ViewId = Many2one("view_id", "ir.ui.view").String("View Ref.").OnDelete(SetNull);
		TMany2one<FIrUiView> SearchViewId = Many2one("search_view_id", "ir.ui.view").String("Search View Ref.").OnDelete(SetNull);
		FChar Domain = Char("domain").String("Domain Value").Help("Which records to show, written as in Odoo: [('state', '=', 'draft')]");
		FChar Context = Char("context").String("Context Value").Default("{}").Required().Help("Context values for the views, written as in Odoo: {'default_state': 'draft'}");
		FInteger ResId = Integer("res_id").String("Record ID").Help("The record to open when the action shows a form only");
		FSelection Target = Selection("target", {{"current", "Current Window"}, {"new", "New Window"}, {"fullscreen", "Full Screen"}, {"main", "Main action of Current Window"}}).String("Target Window").Default("current");
		FInteger Limit = Integer("limit").Default(80).Help("Default limit for the list view");
		FHtml Help = Html("help").String("Action Description").Help("What the screen shows when there is nothing to list yet");
	};

	// class IrUiMenu(models.Model):
	//     _name = 'ir.ui.menu'
	struct FIrUiMenu : TModel<FIrUiMenu>
	{
		static constexpr auto _name = "ir.ui.menu";
		static constexpr auto _description = "Menu";
		static constexpr auto _order = "sequence, id";

		FChar Name = Char("name").String("Menu").Required();
		FBoolean Active = Boolean("active").Default(true);
		FInteger Sequence = Integer("sequence").Default(10);
		TMany2one<FIrUiMenu> ParentId = Many2one("parent_id", "ir.ui.menu").String("Parent Menu").Index().OnDelete(Restrict);
		TOne2many<FIrUiMenu> ChildId = One2many("child_id", "ir.ui.menu", "parent_id").String("Child IDs");
		FChar WebIcon = Char("web_icon").String("Web Icon File");
		// What the entry opens, written as Odoo keeps it: "ir.actions.act_window,12".
		FChar Action = Char("action");
		// The roles the entry is for; none: everyone. Whoever holds none of them is not sent it.
		FMany2many GroupIds = Many2many("group_ids", "res.groups").Relation("ir_ui_menu_group_rel", "menu_id", "gid").String("Groups");
	};

	inline FValue FResCurrencyRate::DefaultRateCompany_Implementation()
	{
		const FRecordset Company = Env().Company();
		return Company.IsEmpty() ? FValue() : FValue::Ref(Cast<FResCompany>(Company).Root().Id());
	}
	// Odoo's _check_company_id.
	inline void FResCurrencyRate::CheckCompanyId_Implementation()
	{
		const FRecordset Whose = Sudo().Mapped("company_id");
		if (!Whose.Mapped("parent_id").IsEmpty())
		{
			throw FError(FLocText("Base", "RateOfBranch", "Currency rates should only be created for main companies"));
		}
	}

	inline double FResCurrency::RateOn(FDateValue Day, st_id Company) const
	{
		// As the system: the amount must come out right, also for a company the user does not work in.
		const FEnv SystemEnv = Sudo().Env();
		const FRecordset Rates = SystemEnv["res.currency.rate"];
		const FValue Mine = FValue::Ref(Id());
		const st_id Root = Company ? Cast<FResCompany>(SystemEnv["res.company"].Browse({Company})).Root().Id() : 0;
		const FDomain Own{{"company_id", ST_EQ, FValue::Ref(Root)}}, Shared{{"company_id", ST_EQ, FValue()}};
		const auto First = [&](const FDomain& Whose, st_op When, const char* Order)
		{
			return Base::Search(Rates, (FDomain{{"currency_id", ST_EQ, Mine}, {"name", When, Day}} && Whose).OrderBy(Order).Limit(1));
		};
		FRecordset Found;
		if (Company)
		{
			Found = First(Own, ST_LE, "name desc");
		}
		if (Found.IsEmpty())
		{
			Found = First(Shared, ST_LE, "name desc");
		}
		if (Found.IsEmpty() && Company)
		{ // none yet on that day: the first one there will be
			Found = First(Own, ST_GT, "name");
		}
		if (Found.IsEmpty())
		{
			Found = First(Shared, ST_GT, "name");
		}
		return Found.IsEmpty() ? 1.0 : Found.Get("rate").AsFloat();
	}

} // namespace Strata
