// The standard models that are part of the built-in "base" app, the records base
// ships (currencies, roles and their access rows, the system user and the first
// administrator), and the methods of the base model that are written with the same tools apps use.
#include "Core.h"
#include "Crypto.h"

#include "Strata/BaseModels.h"

namespace Strata::Core
{
	namespace
	{
		FModelClass* ClassOf(const FRecordset& Records)
		{
			return reinterpret_cast<FCache*>(Records.Raw().cache)->ModelClass;
		}
		bool IsDelegateLink(const FModelClass* Model, const FField& Field)
		{
			for (const auto& [Parent, Link] : Model->Delegates)
			{
				if (Link == Field.Name)
				{
					return true;
				}
			}
			return false;
		}

		// Whether a copy is given what this field holds: not what is worked out (also on the record it delegates to), nor the
		// lines, which are copied one by one.
		bool IsGivenToCopy(const FModelClass* Model, const FField& Field)
		{
			FStorePath Through;
			// untested (without "!Model->IsLogField(static_cast<int>(Field.Slot))"): those the host adds are marked so; this is for an app that declares one itself
			return Field.bCopy && !KeptField(Model, Field, Through).Computed() && !Model->IsLogField(static_cast<int>(Field.Slot)) && Field.Type != ST_F_ONE2MANY && !IsDelegateLink(Model, Field);
		}

		FRecordset CopyRecords(TCall<FRecordset(FVals)>& Self, FVals Overrides)
		{
			const FModelClass* Model = ClassOf(Self);
			const Strata::FEnv Env = Self.Env();
			const FValsObj* Given = Overrides.Raw() ? reinterpret_cast<const FValsObj*>(Overrides.Raw()) : nullptr;
			const FRecordset None = Self.Browse(nullptr, 0);
			std::vector<st_id> Made;
			for (uint32_t Index = 0; Index < Self.Num(); ++Index)
			{
				const FRecordset Record = Self[Index];
				FVals Vals = Env.Vals();
				for (const FField& Field : Model->Fields)
				{
					if (!IsGivenToCopy(Model, Field))
					{
						continue;
					}
					const std::string Name = NameToText(Field.Name);
					if (Field.Type == ST_F_MANY2MANY)
					{
						Vals.Set(Name, FValue::Ids(Record.Related(Name)));
					}
					else
					{
						Vals.Set(Name, Record.Get(Name));
					}
				}
				if (Given)
				{
					for (const auto& [Key, Value] : Given->Items)
					{
						GApi->vals_set(Vals.Raw(), Key, Value);
					}
				}
				const FRecordset New = Base::Create(None, Vals);
				for (const FField& Field : Model->Fields)
				{ // lines that are copied along with their record
					if (Field.Type != ST_F_ONE2MANY || !Field.bCopy || Field.Computed() || Field.bInherited || !Field.Inverse)
					{
						continue;
					}
					const FRecordset Lines = Record.Related(NameToText(Field.Name));
					if (!Lines.IsEmpty())
					{
						Base::Copy(Lines, Env.Vals({{NameToText(Field.Inverse), FValue::Ref(New.Id())}}));
					}
				}
				Made.push_back(New.Id());
			}
			return Self.Browse(Made.data(), static_cast<uint32_t>(Made.size()));
		}

		FVals DefaultValues(TCall<FVals()>& Self)
		{
			const FModelClass* Model = ClassOf(Self);
			FEnv* Env = HostEnv(Self);
			FVals Vals = Self.Env().Vals();
			const FRecordset None = Self.Browse(nullptr, 0);
			for (const FField& Field : Model->Fields)
			{
				if (Field.Computed() || Model->IsLogField(static_cast<int>(Field.Slot)))
				{
					continue;
				}
				st_value Value{};
				if (const FVal* FromContext = ContextDefault(Env, Model, Field))
				{
					Value = FromContext->View();
				}
				else if (Field.DefaultMethodId)
				{
					if (!GApi->call_dynamic(Env->Raw(), None.Raw(), MethodName(Field.DefaultMethodId), nullptr, 0, &Value))
					{
						Detail::Raise(Env->Raw());
					}
				}
				else if (Field.bHasDefault)
				{
					Value = Model->Defaults[Field.Slot].View();
				}
				else
				{
					continue;
				}
				GApi->vals_set(Vals.Raw(), Field.Name, Value);
			}
			return Vals;
		}

		FRecordset SearchByName(TCall<FRecordset(std::string_view, FDomain, int64_t)>& Self, std::string_view Name, FDomain Conditions, int64_t Limit)
		{
			const FModelClass* Model = ClassOf(Self);
			FDomain All = Conditions;
			if (!Name.empty())
			{
				if (!Model->RecName)
				{
					throw FError("model '" + Model->NameText + "' has no name field to search by");
				}
				All = FDomain{{NameToText(Model->RecName), ST_ILIKE, FValue(Name)}} && Conditions;
			}
			if (Limit > 0)
			{
				All.Limit(static_cast<uint32_t>(Limit));
			}
			return Base::Search(Self.Browse(nullptr, 0), All);
		}

		// One answer to a form that is being filled in: the record is made or changed as a draft, the
		// methods that watch the changed field run, and what is then different from what was sent is told.
		struct FFormAnswer
		{
			TCall<FVals(FVals, std::string_view)>& Self;
			const FVals& Values;
			const FModelClass* Model = ClassOf(Self);
			FEnv* Env = HostEnv(Self);
			const FValsObj* Sent = Values.Raw() ? reinterpret_cast<const FValsObj*>(Values.Raw()) : nullptr;
			int ChangedSlot = -1; // -1: the form was opened, nothing was changed
			FRecordset Record = Self;
			std::vector<std::pair<st_name, FVal>> After = {};
			std::vector<std::pair<st_name, std::vector<st_id>>> AfterLists = {};

			void FindChanged(std::string_view Changed)
			{
				if (Changed.empty())
				{
					return;
				}
				ChangedSlot = Model->Find(MakePermanentName(Changed));
				if (ChangedSlot < 0)
				{
					throw FError("model '" + Model->NameText + "' has no field '" + std::string(Changed) + "'");
				}
			}

			// The framework's own create and write, not the apps' overrides of them: nothing is being
			// saved, so nothing an app does when a record is saved (numbering it, telling others) may happen.
			void FillIn()
			{
				if (Self.IsEmpty())
				{
					const FVals Start = Sent ? Values : Self.Env().Vals();
					const st_rs Made = DraftCreate(Env, Self.Raw(), Start.Raw());
					if (Env->Abi.error)
					{
						Detail::Raise(Env->Raw());
					}
					Record = FRecordset(Env->Raw(), Made);
				}
				else if (Sent && !Sent->Items.empty() && !DraftWrite(Env, Self.Raw(), Values.Raw()))
				{
					Detail::Raise(Env->Raw());
				}
				if (ChangedSlot >= 0)
				{ // a computed field that can be typed into was sent with what it held before this change
					MarkWorkedOutFrom(Env, CacheOf(Record.Raw().cache)->ModelClass, static_cast<uint32_t>(ChangedSlot), Record.Id());
				}
			}

			void RunWatchers()
			{
				for (const FModelClass::FCheck& Watch : Model->Onchanges)
				{
					if (ChangedSlot >= 0 && std::find(Watch.Slots.begin(), Watch.Slots.end(), static_cast<uint32_t>(ChangedSlot)) == Watch.Slots.end())
					{
						continue;
					}
					st_value Nothing{};
					if (!GApi->call_dynamic(Env->Raw(), Record.Raw(), MethodName(Watch.Method), nullptr, 0, &Nothing))
					{
						Detail::Raise(Env->Raw());
					}
				}
			}

			// Whether the form already shows this value: it was sent so.
			bool IsAsSent(const FField& Field, const FVal& Now) const
			{
				bool bAsSent = false;
				for (size_t Index = 0; Sent && Index < Sent->Items.size(); ++Index)
				{
					if (Sent->Items[Index].first != Field.Name)
					{
						continue;
					}
					const FVal Was = FVal::From(Sent->Items[Index].second);
					bAsSent = Was.Type == Now.Type && (Was.IsNull() || Compare(Was, Now) == 0);
					// A related field that is typed into, on a record that has nothing to read it from yet
					// (a new company's name, before the company has its contact): what was typed stays.
					FRecordset From = Record;
					for (size_t At = 0; Field.bWriteThrough && At + 1 < Field.Related.size() && !From.IsEmpty(); ++At)
					{
						From = From.Related(NameToText(Field.Related[At]));
					}
					bAsSent = bAsSent || (Field.bWriteThrough && From.IsEmpty());
				}
				return bAsSent;
			}

			static bool IsDraft(st_id Id)
			{
				return Id >= FirstDraftId; // untested (>= as >): that very number is never drawn
			}

			void NoteDifferences()
			{
				for (const FField& Field : Model->Fields)
				{
					if (Field.Type == ST_F_ONE2MANY || Model->IsLogField(static_cast<int>(Field.Slot)))
					{
						continue;
					}
					const std::string Name = NameToText(Field.Name);
					if (Field.Type == ST_F_MANY2MANY)
					{
						std::vector<st_id> Ids = Record.Related(Name).Ids();
						std::erase_if(Ids, IsDraft);
						AfterLists.emplace_back(Field.Name, std::move(Ids));
						continue;
					}
					FVal Now = FVal::From(Record.Get(Name).Raw);
					if (Field.Type == ST_F_MANY2ONE && IsDraft(Now.IntValue)) // untested (without "Field.Type == ST_F_MANY2ONE"): no number, day or moment is as large
					{                                                         // made for this answer only (a new user's contact): the form is not told of a record that will not be there
						Now = FVal();
					}
					if (!IsAsSent(Field, Now))
					{
						After.emplace_back(Field.Name, std::move(Now));
					}
				}
			}

			FVals Answer() const
			{
				FVals Out = Self.Env().Vals();
				for (const auto& [Name, Value] : After)
				{
					GApi->vals_set(Out.Raw(), Name, Value.View());
				}
				for (const auto& [Name, List] : AfterLists)
				{
					GApi->vals_set(Out.Raw(), Name, FValue::Ids(List).Raw);
				}
				return Out;
			}
		};

		FVals FormChanged(TCall<FVals(FVals, std::string_view)>& Self, FVals Values, std::string_view Changed)
		{
			if (Self.Num() > 1)
			{
				throw FError("onchange works on one record at a time");
			}
			FFormAnswer Form{Self, Values};
			Form.FindChanged(Changed);
			FEnv* Env = Form.Env;
			const uint32_t Mark = Env->Savepoint();
			const bool bWasDraft = Env->bDraft;
			Env->bDraft = true;
			try
			{
				Form.FillIn();
				Form.RunWatchers();
				Form.NoteDifferences();
			}
			catch (...)
			{
				Env->bDraft = bWasDraft;
				Env->SavepointEnd(Mark, false);
				throw;
			}
			Env->bDraft = bWasDraft;
			Env->SavepointEnd(Mark, false);
			return Form.Answer();
		}

		// The system user (id 1) stays as base made it: every record the system makes names it as its
		// maker, and it passes every check. No one deletes it or makes it active (Odoo refuses both
		// for SUPERUSER_ID), only the system changes it at all, and it is never given a password, so
		// it can never log in. Its contact and the roles it holds are kept the same way (KeepSystemContact,
		// and the roles' side in src/Access.cpp).
		void KeepSystemUser(const FRecordset& Users, const FVals* Vals)
		{
			if (!Users.Contains(1))
			{
				return;
			}
			if (!Vals)
			{
				throw FError("the system user (base.user_root) cannot be deleted: it is the maker of what the system makes");
			}
			RequireSystemForRoot(Users.RawEnv());
			if (Vals->Has("password"))
			{
				throw FError("the system user (base.user_root) never logs in: it cannot be given a password");
			}
			if (Vals->Has("active") && Vals->Get("active").AsBool())
			{
				throw FError("the system user (base.user_root) never logs in: it stays archived");
			}
		}

		// The system user's name, email and the rest are kept on its contact (base.partner_root), which
		// every user written through to it writes too: refused outside the system, as for the user itself.
		void KeepSystemContact(const FRecordset& Partners)
		{
			if (IsSuperuser(Partners.RawEnv()))
			{
				return;
			}
			const FValue Contact = Partners.Env().Sudo()["res.users"].Browse({1}).Get("partner_id");
			if (Contact.AsBool() && Partners.Contains(static_cast<st_id>(Contact.AsInt())))
			{
				RequireSystemForRoot(Partners.RawEnv());
			}
		}

		// A password given to a user is kept as its hash, never as itself (Odoo's _set_password):
		// whoever writes `password`, from any app, writes the password.
		void KeepPasswordHashed(FVals& Vals)
		{
			if (Vals.Has("password"))
			{
				const std::string Given(Vals.Get("password").AsStr());
				Vals.Set("password", Given.empty() ? FValue() : FValue(Crypto::HashPassword(Given)));
			}
		}

		// A user whose password changes, or who is archived, is logged out everywhere: a session
		// someone else got hold of does not outlive the password it was opened with. The browsers
		// the user logged in from are strangers again, too. Wrong codes typed by somebody who knew the old
		// password are forgotten. Comes after the write, which keeps a login under way waiting until all of it is done.
		void EndSessions(const FRecordset& Users, const FVals& Vals)
		{
			if (!Vals.Has("password") && !(Vals.Has("active") && !Vals.Get("active").AsBool()))
			{
				return;
			}
			const FRecordset Open = Base::Search(Users.Env().Sudo()["res.users.session"], FDomain{{"user_id", ST_IN, FValue::Ids(Users)}});
			if (!Open.IsEmpty())
			{
				Base::Unlink(Open);
			}
			const FRecordset Codes = Base::Search(Users.Env().Sudo()["res.users.twofactor"], FDomain{{"user_id", ST_IN, FValue::Ids(Users)}, {"wrong_codes", ST_GT, FValue(int64_t(0))}});
			Base::Write(Codes, Codes.Env().Vals({{"wrong_codes", int64_t(0)}}));
		}

		// res.users' create. A password the defaults give (a default_password in the context, say)
		// is a password given too: it is taken into the values first, so it is hashed like one (Odoo
		// runs _set_password on defaults as well). default_get itself still gives it as it is, for a form.
		FRecordset CreateUsers(TCall<FRecordset(FVals)>& Self, FVals Vals)
		{
			if (Vals.Raw() && !Vals.Has("password"))
			{
				const FVals Defaults = Base::DefaultGet(Self.Browse(nullptr, 0));
				if (Defaults.Has("password"))
				{
					Vals.Set("password", Defaults.Get("password"));
				}
			}
			KeepPasswordHashed(Vals);
			return Self.Super(Vals);
		}

		// res.users' write. A password written to several users is hashed for each of them (each
		// hash salted on its own, as Odoo's _set_password does per user), so users sharing a
		// password do not show it and one cracking run does not break them all: the rest of the
		// chain then writes them one user at a time.
		bool WriteUsers(TCall<bool(FVals)>& Self, FVals Vals)
		{
			KeepSystemUser(Self, &Vals);
			if (!Vals.Has("password") || Self.Num() <= 1)
			{
				KeepPasswordHashed(Vals);
				const bool bWritten = Self.Super(Vals);
				EndSessions(Self, Vals);
				return bWritten;
			}
			const std::string Given(Vals.Get("password").AsStr());
			for (uint32_t Index = 0; Index < Self.Num(); ++Index)
			{
				const FRecordset User = Self[Index];
				st_call One = *Self.Frame; // the same place in the chain, for this user alone
				One.self = User.Raw();
				Vals.Set("password", FValue(Given));
				KeepPasswordHashed(Vals);
				TCall<bool(FVals)>(&One).Super(Vals);
			}
			EndSessions(Self, Vals);
			return true;
		}
	} // namespace

	// The currencies a new database can pick from, with Odoo's ids (base.USD) and
	// values. Which of them are in use is the user's business, so it is not here.
	static constexpr std::string_view BaseCurrencies = R"xml(<?xml version="1.0" encoding="utf-8"?>
<odoo>
    <record id="USD" model="res.currency"><field name="name">USD</field><field name="full_name">United States dollar</field><field name="symbol">$</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Dollars</field><field name="currency_subunit_label">Cents</field></record>
    <record id="EUR" model="res.currency"><field name="name">EUR</field><field name="full_name">Euro</field><field name="symbol">€</field><field name="rounding">0.01</field><field name="position">after</field><field name="currency_unit_label">Euros</field><field name="currency_subunit_label">Cents</field></record>
    <record id="GBP" model="res.currency"><field name="name">GBP</field><field name="full_name">Pound sterling</field><field name="symbol">£</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Pounds</field><field name="currency_subunit_label">Pence</field></record>
    <record id="JPY" model="res.currency"><field name="name">JPY</field><field name="full_name">Japanese yen</field><field name="symbol">¥</field><field name="rounding">1.0</field><field name="position">before</field><field name="currency_unit_label">Yen</field><field name="currency_subunit_label">Sen</field></record>
    <record id="CHF" model="res.currency"><field name="name">CHF</field><field name="full_name">Swiss franc</field><field name="symbol">CHF</field><field name="rounding">0.01</field><field name="position">after</field><field name="currency_unit_label">Francs</field><field name="currency_subunit_label">Centimes</field></record>
    <record id="CAD" model="res.currency"><field name="name">CAD</field><field name="full_name">Canadian dollar</field><field name="symbol">$</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Dollars</field><field name="currency_subunit_label">Cents</field></record>
    <record id="AUD" model="res.currency"><field name="name">AUD</field><field name="full_name">Australian dollar</field><field name="symbol">$</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Dollars</field><field name="currency_subunit_label">Cents</field></record>
    <record id="NZD" model="res.currency"><field name="name">NZD</field><field name="full_name">New Zealand dollar</field><field name="symbol">$</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Dollars</field><field name="currency_subunit_label">Cents</field></record>
    <record id="CNY" model="res.currency"><field name="name">CNY</field><field name="full_name">Chinese yuan</field><field name="symbol">¥</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Yuan</field><field name="currency_subunit_label">Fen</field></record>
    <record id="HKD" model="res.currency"><field name="name">HKD</field><field name="full_name">Hong Kong dollar</field><field name="symbol">$</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Dollars</field><field name="currency_subunit_label">Cents</field></record>
    <record id="SGD" model="res.currency"><field name="name">SGD</field><field name="full_name">Singapore dollar</field><field name="symbol">S$</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Dollars</field><field name="currency_subunit_label">Cents</field></record>
    <record id="INR" model="res.currency"><field name="name">INR</field><field name="full_name">Indian rupee</field><field name="symbol">₹</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Rupees</field><field name="currency_subunit_label">Paise</field></record>
    <record id="MXN" model="res.currency"><field name="name">MXN</field><field name="full_name">Mexican peso</field><field name="symbol">$</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Pesos</field><field name="currency_subunit_label">Centavos</field></record>
    <record id="BRL" model="res.currency"><field name="name">BRL</field><field name="full_name">Brazilian real</field><field name="symbol">R$</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Reais</field><field name="currency_subunit_label">Centavos</field></record>
    <record id="ZAR" model="res.currency"><field name="name">ZAR</field><field name="full_name">South African rand</field><field name="symbol">R</field><field name="rounding">0.01</field><field name="position">before</field><field name="currency_unit_label">Rand</field><field name="currency_subunit_label">Cents</field></record>
    <record id="SEK" model="res.currency"><field name="name">SEK</field><field name="full_name">Swedish krona</field><field name="symbol">kr</field><field name="rounding">0.01</field><field name="position">after</field><field name="currency_unit_label">Kronor</field><field name="currency_subunit_label">Öre</field></record>
    <record id="NOK" model="res.currency"><field name="name">NOK</field><field name="full_name">Norwegian krone</field><field name="symbol">kr</field><field name="rounding">0.01</field><field name="position">after</field><field name="currency_unit_label">Kroner</field><field name="currency_subunit_label">Øre</field></record>
    <record id="DKK" model="res.currency"><field name="name">DKK</field><field name="full_name">Danish krone</field><field name="symbol">kr</field><field name="rounding">0.01</field><field name="position">after</field><field name="currency_unit_label">Kroner</field><field name="currency_subunit_label">Øre</field></record>
    <record id="PLN" model="res.currency"><field name="name">PLN</field><field name="full_name">Polish złoty</field><field name="symbol">zł</field><field name="rounding">0.01</field><field name="position">after</field><field name="currency_unit_label">Zlotys</field><field name="currency_subunit_label">Groszy</field></record>
    <record id="AED" model="res.currency"><field name="name">AED</field><field name="full_name">United Arab Emirates dirham</field><field name="symbol">د.إ</field><field name="rounding">0.01</field><field name="position">after</field><field name="currency_unit_label">Dirhams</field><field name="currency_subunit_label">Fils</field></record>
</odoo>
)xml";

	// The roles base ships, with Odoo's ids. A role built on another has what that one has.
	static constexpr std::string_view BaseGroups = R"xml(<?xml version="1.0" encoding="utf-8"?>
<odoo>
    <record id="res_groups_privilege_administration" model="res.groups.privilege">
        <field name="name">Administration</field>
        <field name="sequence">900</field>
    </record>
    <record id="group_user" model="res.groups">
        <field name="name">Internal User</field>
        <field name="comment">Someone who works in the database: the role most others are built on.</field>
    </record>
    <record id="group_partner_manager" model="res.groups">
        <field name="name">Contact Creation</field>
        <field name="comment">Makes, changes and deletes contacts.</field>
        <field name="implied_ids" eval="[Command.link(ref('group_user'))]"/>
    </record>
    <!-- Built on Contact Creation (the owner, 2026-12-11; not so in Odoo): a user and a company
         each come with a contact of their own, so whoever makes them must be able to make that. -->
    <record id="group_erp_manager" model="res.groups">
        <field name="name">Access Rights</field>
        <field name="comment">Manages users, the roles they hold and the companies they work in.</field>
        <field name="privilege_id" ref="res_groups_privilege_administration"/>
        <field name="sequence">10</field>
        <field name="implied_ids" eval="[Command.link(ref('group_user')), Command.link(ref('group_partner_manager'))]"/>
    </record>
    <record id="res_groups_privilege_export" model="res.groups.privilege">
        <field name="name">Export</field>
        <field name="sequence">80</field>
    </record>
    <!-- Odoo gives it with Settings and asks for it in the web client only. Here it is held by those it
         is given to, the administrator at the start, and the server asks for it. -->
    <record id="group_allow_export" model="res.groups">
        <field name="name">Access to export feature</field>
        <field name="comment">Takes records out as Excel or CSV files: those they may read anyway.</field>
        <field name="privilege_id" ref="res_groups_privilege_export"/>
    </record>
    <record id="group_system" model="res.groups">
        <field name="name">Settings</field>
        <field name="comment">Administers the database: roles, what they may do, and every setting.</field>
        <field name="privilege_id" ref="res_groups_privilege_administration"/>
        <field name="sequence">20</field>
        <field name="implied_ids" eval="[Command.link(ref('group_erp_manager'))]"/>
    </record>
</odoo>
)xml";

	// What base's roles may do with base's own models. A model with no row here is the
	// administrators' alone (views, settings, scheduled jobs, external ids, the app list); API keys
	// and sessions are reached through the session routes only. Unlike Odoo's base, an ordinary
	// user reads none of the tables that say what exists and who may use it (models, roles, access
	// rows, record rules, menus, window actions): a user is not to learn of what they cannot see.
	// The server reads menus and actions for them and sends what is theirs; whoever manages users
	// reads roles, access rows, rules and the list of models.
	static constexpr std::string_view BaseAccess = R"csv(id,name,model_id:id,group_id:id,perm_read,perm_write,perm_create,perm_unlink
access_res_users_group_user,res_users group_user,model_res_users,group_user,1,0,0,0
access_res_users_group_erp_manager,res_users group_erp_manager,model_res_users,group_erp_manager,1,1,1,1
access_res_groups_group_erp_manager,res_groups group_erp_manager,model_res_groups,group_erp_manager,1,1,1,1
access_res_groups_limit_group_erp_manager,res_groups_limit group_erp_manager,model_res_groups_limit,group_erp_manager,1,1,1,1
access_ir_model_access_group_erp_manager,ir_model_access group_erp_manager,model_ir_model_access,group_erp_manager,1,0,0,0
access_ir_model_access_group_system,ir_model_access group_system,model_ir_model_access,group_system,1,1,1,1
access_ir_rule_group_erp_manager,ir_rule group_erp_manager,model_ir_rule,group_erp_manager,1,0,0,0
access_ir_rule_group_system,ir_rule group_system,model_ir_rule,group_system,1,1,1,1
access_ir_model_group_erp_manager,ir_model group_erp_manager,model_ir_model,group_erp_manager,1,0,0,0
access_ir_model_group_system,ir_model group_system,model_ir_model,group_system,1,1,1,1
access_res_partner_group_user,res_partner group_user,model_res_partner,group_user,1,0,0,0
access_res_partner_group_partner_manager,res_partner group_partner_manager,model_res_partner,group_partner_manager,1,1,1,1
access_res_company_group_user,res_company group_user,model_res_company,group_user,1,0,0,0
access_res_company_group_erp_manager,res_company group_erp_manager,model_res_company,group_erp_manager,1,1,1,1
access_res_currency_group_user,res_currency group_user,model_res_currency,group_user,1,0,0,0
access_res_currency_group_system,res_currency group_system,model_res_currency,group_system,1,1,1,1
access_res_currency_rate_group_user,res_currency_rate group_user,model_res_currency_rate,group_user,1,0,0,0
access_res_currency_rate_group_system,res_currency_rate group_system,model_res_currency_rate,group_system,1,1,1,1
access_res_groups_privilege_group_erp_manager,res_groups_privilege group_erp_manager,model_res_groups_privilege,group_erp_manager,1,0,0,0
access_res_groups_privilege_group_system,res_groups_privilege group_system,model_res_groups_privilege,group_system,1,1,1,1
access_ir_sequence_group_user,ir_sequence group_user,model_ir_sequence,group_user,1,0,0,0
access_ir_sequence_group_system,ir_sequence group_system,model_ir_sequence,group_system,1,1,1,1
access_ir_setting_group_system,ir_setting group_system,model_ir_setting,group_system,1,0,0,0
access_res_config_settings_group_system,res_config_settings group_system,model_res_config_settings,group_system,1,1,0,0
access_res_users_settings_group_user,res_users_settings group_user,model_res_users_settings,group_user,1,1,0,0
access_res_users_twofactor_group_system,res_users_twofactor group_system,model_res_users_twofactor,group_system,1,0,0,0
access_res_users_passkey_group_system,res_users_passkey group_system,model_res_users_passkey,group_system,1,0,0,0
access_res_users_agent_group_system,res_users_agent group_system,model_res_users_agent,group_system,1,0,0,0
access_res_users_agent_app_group_system,res_users_agent_app group_system,model_res_users_agent_app,group_system,1,0,0,0
access_res_users_agent_deed_group_system,res_users_agent_deed group_system,model_res_users_agent_deed,group_system,1,0,0,0
access_res_users_history_group_system,res_users_history group_system,model_res_users_history,group_system,1,0,0,0
access_ir_ui_menu_group_system,ir_ui_menu group_system,model_ir_ui_menu,group_system,1,1,1,1
access_ir_actions_act_window_group_system,ir_actions_act_window group_system,model_ir_actions_act_window,group_system,1,1,1,1
)csv";

	// The Settings app: the screens for users and for roles, for whoever manages users (Access Rights).
	// A role is looked at and given to people here; what it may do comes from the apps (the owner,
	// 2026-12-11: "Look and assign"), so its list and form offer no New and no Delete, and everything
	// but who holds it is read-only. Three parts are the web client's own widgets: `roles` (a user's
	// roles, one line per heading), `user_access` (change the user's password, their API keys) and
	// `role_rights` (the access_summary as a table).
	static constexpr std::string_view BaseViews = R"xml(<?xml version="1.0" encoding="utf-8"?>
<odoo>
    <record id="view_users_form" model="ir.ui.view">
        <field name="name">res.users.form</field>
        <field name="model">res.users</field>
        <field name="arch" type="xml">
            <form string="User">
                <sheet>
                    <group>
                        <group name="who">
                            <field name="name" placeholder="Ada Lovelace" required="1"/>
                            <field name="login" placeholder="ada"/>
                            <field name="email" placeholder="name@example.com"/>
                        </group>
                        <group name="where" groups="base.group_multi_company">
                            <field name="all_companies"/>
                            <field name="company_ids" widget="many2many_tags" string="Works in" readonly="all_companies"/>
                            <field name="company_id" string="Starts in"/>
                        </group>
                    </group>
                    <notebook>
                        <page string="Roles" name="roles">
                            <field name="group_ids" widget="roles" nolabel="1"/>
                            <group name="limits" string="Roles that count in some companies only" groups="base.group_multi_company">
                                <field name="role_limit_ids" nolabel="1">
                                    <list editable="bottom">
                                        <field name="group_id" string="Role"/>
                                        <field name="company_ids" widget="many2many_tags" string="Counts in"/>
                                    </list>
                                </field>
                            </group>
                        </page>
                        <page string="Password and keys" name="access">
                            <widget name="user_access"/>
                        </page>
                    </notebook>
                </sheet>
            </form>
        </field>
    </record>

    <record id="view_users_list" model="ir.ui.view">
        <field name="name">res.users.list</field>
        <field name="model">res.users</field>
        <field name="arch" type="xml">
            <list>
                <field name="name"/>
                <field name="login"/>
                <field name="email"/>
                <field name="group_ids" widget="many2many_tags" string="Roles"/>
                <field name="company_ids" widget="many2many_tags" string="Works in" groups="base.group_multi_company"/>
            </list>
        </field>
    </record>

    <record id="view_users_search" model="ir.ui.view">
        <field name="name">res.users.search</field>
        <field name="model">res.users</field>
        <field name="arch" type="xml">
            <search>
                <field name="name"/>
                <field name="login"/>
                <filter name="archived" string="Archived" domain="[('active', '=', False)]"/>
            </search>
        </field>
    </record>

    <record id="view_groups_form" model="ir.ui.view">
        <field name="name">res.groups.form</field>
        <field name="model">res.groups</field>
        <field name="arch" type="xml">
            <form string="Role" create="0" delete="0">
                <sheet>
                    <group>
                        <group name="what">
                            <field name="full_name"/>
                            <field name="comment" string="What it is for" readonly="1"/>
                            <field name="implied_ids" widget="many2many_tags" string="Built on" readonly="1"/>
                        </group>
                        <group name="who">
                            <field name="user_ids" widget="many2many_tags" string="People who hold it"/>
                            <field name="session_days"/>
                        </group>
                    </group>
                    <group name="limits" string="People for whom it counts in some companies only" groups="base.group_multi_company">
                        <field name="limit_ids" nolabel="1" readonly="1">
                            <list>
                                <field name="user_id"/>
                                <field name="company_ids" widget="many2many_tags" string="Counts in"/>
                            </list>
                        </field>
                    </group>
                    <separator string="What it may do"/>
                    <field name="access_summary" widget="role_rights" nolabel="1"/>
                </sheet>
            </form>
        </field>
    </record>

    <record id="view_groups_list" model="ir.ui.view">
        <field name="name">res.groups.list</field>
        <field name="model">res.groups</field>
        <field name="arch" type="xml">
            <list create="0" delete="0">
                <field name="full_name"/>
                <field name="comment" string="What it is for"/>
                <field name="user_ids" widget="many2many_tags" string="People who hold it"/>
            </list>
        </field>
    </record>

    <record id="view_groups_search" model="ir.ui.view">
        <field name="name">res.groups.search</field>
        <field name="model">res.groups</field>
        <field name="arch" type="xml">
            <search>
                <field name="full_name"/>
                <filter name="by_heading" string="App" context="{'group_by': 'privilege_id'}"/>
            </search>
        </field>
    </record>

    <record id="view_company_form" model="ir.ui.view">
        <field name="name">res.company.form</field>
        <field name="model">res.company</field>
        <field name="arch" type="xml">
            <form string="Company">
                <sheet>
                    <group>
                        <group name="what">
                            <field name="name" placeholder="e.g. Northwind Ltd"/>
                            <field name="parent_id" groups="base.group_company_branches" readonly="id" placeholder="Nobody's branch"/>
                            <field name="currency_id" readonly="parent_id"/>
                        </group>
                        <group name="who">
                            <field name="user_ids" widget="many2many_tags" string="Users" placeholder="Nobody works here yet"/>
                        </group>
                    </group>
                    <notebook groups="base.group_company_branches">
                        <page name="branches" string="Branches">
                            <field name="child_ids" readonly="1">
                                <list>
                                    <field name="name"/>
                                    <field name="user_ids" widget="many2many_tags" string="Users"/>
                                </list>
                            </field>
                        </page>
                    </notebook>
                </sheet>
            </form>
        </field>
    </record>

    <record id="view_company_list" model="ir.ui.view">
        <field name="name">res.company.list</field>
        <field name="model">res.company</field>
        <field name="arch" type="xml">
            <list>
                <field name="name"/>
                <field name="parent_id" groups="base.group_company_branches"/>
                <field name="currency_id"/>
                <field name="user_ids" widget="many2many_tags" string="Users"/>
            </list>
        </field>
    </record>

    <record id="view_company_search" model="ir.ui.view">
        <field name="name">res.company.search</field>
        <field name="model">res.company</field>
        <field name="arch" type="xml">
            <search>
                <field name="name"/>
                <filter name="archived" string="Archived" domain="[('active', '=', False)]"/>
            </search>
        </field>
    </record>

    <record id="res_config_settings_view_form" model="ir.ui.view">
        <field name="name">res.config.settings.form</field>
        <field name="model">res.config.settings</field>
        <field name="arch" type="xml">
            <form string="Settings" class="oe_form_configuration">
                <app name="general_settings" string="General Settings">
                    <block title="Companies" name="companies_setting_container">
                        <setting id="company_details_settings">
                            <widget name="res_config_company"/>
                        </setting>
                        <setting id="multi_company">
                            <field name="group_multi_company"/>
                        </setting>
                        <setting id="company_branches" invisible="not group_multi_company">
                            <field name="group_company_branches"/>
                        </setting>
                    </block>
                    <block title="Users" name="users_setting_container">
                        <setting id="password_minlength">
                            <field name="password_minlength"/>
                        </setting>
                        <setting id="session_days">
                            <field name="session_days"/>
                        </setting>
                        <setting id="two_factor_for">
                            <field name="two_factor_for"/>
                        </setting>
                    </block>
                    <block title="Dates and numbers" name="formats_setting_container">
                        <setting id="date_format">
                            <field name="date_format"/>
                        </setting>
                        <setting id="time_format">
                            <field name="time_format"/>
                        </setting>
                        <setting id="number_format">
                            <field name="number_format"/>
                        </setting>
                    </block>
                </app>
            </form>
        </field>
    </record>

    <record id="res_users_settings_view_form" model="ir.ui.view">
        <field name="name">res.users.settings.form</field>
        <field name="model">res.users.settings</field>
        <field name="arch" type="xml">
            <form string="Preferences" class="oe_form_configuration">
                <app name="preferences" string="Preferences">
                    <block title="Look" name="look">
                        <setting id="theme">
                            <field name="theme"/>
                        </setting>
                    </block>
                    <block title="Dates and numbers" name="own_formats">
                        <setting id="own_date_format">
                            <field name="own_date_format"/>
                        </setting>
                        <setting id="own_time_format">
                            <field name="own_time_format"/>
                        </setting>
                        <setting id="own_number_format">
                            <field name="own_number_format"/>
                        </setting>
                        <setting id="tz">
                            <field name="tz" placeholder="America/Chicago"/>
                        </setting>
                    </block>
                </app>
            </form>
        </field>
    </record>

    <record id="action_general_configuration" model="ir.actions.act_window">
        <field name="name">Settings</field>
        <field name="res_model">res.config.settings</field>
        <field name="view_mode">form</field>
    </record>

    <record id="action_res_users" model="ir.actions.act_window">
        <field name="name">Users</field>
        <field name="res_model">res.users</field>
        <field name="view_mode">list,form</field>
    </record>

    <record id="action_res_groups" model="ir.actions.act_window">
        <field name="name">Roles</field>
        <field name="res_model">res.groups</field>
        <field name="view_mode">list,form</field>
    </record>

    <record id="action_res_company" model="ir.actions.act_window">
        <field name="name">Companies</field>
        <field name="res_model">res.company</field>
        <field name="view_mode">list,form</field>
    </record>

    <menuitem id="menu_administration" name="Settings" sequence="900" web_icon="base,static/icon.svg" groups="base.group_erp_manager">
        <menuitem id="menu_config" name="General Settings" action="action_general_configuration" sequence="0" groups="base.group_system"/>
        <menuitem id="menu_action_res_users" action="action_res_users" sequence="1"/>
        <menuitem id="menu_action_res_groups" action="action_res_groups" sequence="2"/>
        <menuitem id="menu_action_res_company" action="action_res_company" sequence="3"/>
    </menuitem>
</odoo>
)xml";

	st_modeldef* ModelDefOf(FAppDef& App, std::string_view Model)
	{
		for (FModelDef& ModelDef : App.Models)
		{
			if (ModelDef.Name == MakePermanentName(Model))
			{
				return reinterpret_cast<st_modeldef*>(&ModelDef);
			}
		}
		throw FError("app '" + App.Name + "' has no model '" + std::string(Model) + "'");
	}

	void DefineBaseModels(FAppDef& App)
	{
		FModelBuilder(ModelDefOf(App, "base"))
			.Method(Base::Copy, [](TCall<FRecordset(FVals)>& Self, FVals Overrides)
		{ return CopyRecords(Self, Overrides); })
			.Method(Base::DefaultGet, [](TCall<FVals()>& Self)
		{ return DefaultValues(Self); })
			.Method(Base::NameSearch, [](TCall<FRecordset(std::string_view, FDomain, int64_t)>& Self, std::string_view Name, FDomain Conditions, int64_t Limit)
		{ return SearchByName(Self, Name, Conditions, Limit); })
			.Method(Base::Onchange, [](TCall<FVals(FVals, std::string_view)>& Self, FVals Values, std::string_view Changed)
		{ return FormChanged(Self, Values, Changed); });
		Strata::FApp AppEnv(reinterpret_cast<st_appdef*>(&App));
		AppEnv.Register<FResCurrency, FResCurrencyRate, FResPartner, FResCompany, FResUsers, FResGroupsPrivilege, FResGroups, FResGroupsLimit, FIrModelAccess, FIrRule, FResUsersApikeys, FResUsersSession, FResUsersTwofactor, FResUsersPasskey, FResUsersAgent, FResUsersAgentApp, FResUsersAgentDeed, FResUsersHistory, FIrModel,
		                FIrModelData, FIrModuleModule, FIrSequence, FIrConfigParameter, FIrSetting, FResConfigSettings, FResUsersSettings, FIrCron, FIrUiView, FIrActionsActWindow, FIrUiMenu>();
		FModelBuilder(ModelDefOf(App, "res.users"))
			.Method(Base::Create, [](TCall<FRecordset(FVals)>& Self, FVals Vals)
		{ return CreateUsers(Self, Vals); })
			.Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
		{ return WriteUsers(Self, Vals); })
			.Method(Base::Unlink, [](TCall<bool()>& Self)
		{
			KeepSystemUser(Self, nullptr);
			const Strata::FEnv Env = Self.Env();
			const std::vector<st_id> CompaniesWithPeople = Env.IsSudo() ? std::vector<st_id>() : FResCompany::CompaniesWithPeople(Env.Sudo(), FResUsers::CompaniesOf(FRecordset(Self)));
			const bool bDone = Self.Super();
			RequireAdministrator(Env);
			FResCompany::RequireStaffed(Env.Sudo(), CompaniesWithPeople);
			return bDone;
		});
		FModelBuilder(ModelDefOf(App, "res.partner")).Method(Base::Write, [](TCall<bool(FVals)>& Self, FVals Vals)
		{
			KeepSystemContact(Self);
			return Self.Super(Vals);
		});
		DefineViewMethods(App);
		DefineAccessMethods(App);
		DefineSettingMethods(App);
		App.Data.push_back({"data/res_currency_data.xml", BaseCurrencies});
		App.Data.push_back({"security/base_groups.xml", BaseGroups});
		App.Data.push_back({"security/ir.model.access.csv", BaseAccess});
		App.Data.push_back({"views/base_views.xml", BaseViews});
	}

	void BaseFirstInstall(const Strata::FEnv& Env)
	{
		// Every currency is there to pick from; two are in use to begin with.
		const FRecordset Unused = Base::Search(Env["res.currency"], FDomain{{"name", ST_NE, "USD"}} && FDomain{{"name", ST_NE, "EUR"}});
		if (!Unused.IsEmpty())
		{
			Base::Write(Unused, Env.Vals({{"active", false}}));
		}
		// The first company, and its own contact (Odoo's base.main_partner).
		if (Env.Ref("base.main_company", false).IsEmpty())
		{
			const FRecordset Partner = Base::Create(Env["res.partner"], Env.Vals({{"name", "My Company"}}));
			FIrModelData::Assign(Env, "base.main_partner", Partner);
			const FRecordset Company = Base::Create(Env["res.company"], Env.Vals({{"name", "My Company"}, {"currency_id", FValue::Ref(Env.Ref("base.USD").Id())}, {"partner_id", FValue::Ref(Partner.Id())}}));
			FIrModelData::Assign(Env, "base.main_company", Company);
		}
	}

	bool NeedsBaseUsers(const Strata::FEnv& Env)
	{
		const FRecordset Users = Env["res.users"];
		if (Base::Search(Users, FDomain{}.WithArchived().Limit(1)).IsEmpty())
		{
			return true;
		}
		if (Base::Search(Users, FDomain{{"id", ST_EQ, int64_t(1)}}.WithArchived()).IsEmpty())
		{
			throw FError("the database has users but not the system user (id 1, base.user_root), whom everything the system does names; "
			             "it cannot be opened until res_users has it back");
		}
		return false;
	}

	void BaseUsers(FEnv& Env)
	{
		const Strata::FEnv AppEnv(&Env.Abi);
		if (!NeedsBaseUsers(AppEnv))
		{
			return;
		}
		const st_id Company = AppEnv.Ref("base.main_company").Id();
		// Made in code, not in a data file: data files follow their file at every upgrade, which
		// would set the administrator's password back to "admin".
		const auto Make = [&](std::string_view Id, st_id Want, FVals Partner, FVals User)
		{
			const FRecordset Contact = Base::Create(AppEnv["res.partner"], Partner);
			FIrModelData::Assign(AppEnv, "base.partner_" + std::string(Id), Contact);
			User.Set("partner_id", FValue::Ref(Contact.Id()));
			User.Set("company_id", FValue::Ref(Company));
			User.Set("company_ids", FValue::Ids({Company}));
			const FRecordset Made = Base::Create(AppEnv["res.users"], User);
			if (Made.Id() != Want)
			{ // uid 1 passes every check: it must be the system user and no one else
				throw FError("the user base.user_" + std::string(Id) + " was given id " + std::to_string(Made.Id()) + " instead of " + std::to_string(Want) +
				             "; res_users must be empty when base makes its users");
			}
			FIrModelData::Assign(AppEnv, "base.user_" + std::string(Id), Made);
		};
		// The system itself: no password and archived, so it can never log in.
		Make("root", 1, AppEnv.Vals({{"name", "System"}, {"active", false}}), AppEnv.Vals({{"login", "__system__"}, {"active", false}}));
		Env.SetWho(FPrincipal{});                                  // from here on, what is made is made by the system user
		Make("admin", 2, AppEnv.Vals({{"name", "Administrator"}}), // their contacts are every company's: no company is listed on them
		     AppEnv.Vals({{"login", "admin"}, {"password", "admin"}, {"must_change_password", true}, {"group_ids", FValue::Ids({AppEnv.Ref("base.group_system").Id(), AppEnv.Ref("base.group_partner_manager").Id(), AppEnv.Ref("base.group_allow_export").Id()})}}));
	}

} // namespace Strata::Core
