// The standard models that are part of the built-in "base" app, and the
// methods of the base model that are written with the same tools apps use.
#include "Core.h"

#include "Strata/BaseModels.h"

namespace Strata::Core
{
	namespace
	{
		FEnv* HostEnv(const FRecordset& Records)
		{
			return reinterpret_cast<FEnv*>(Records.RawEnv());
		}
		FModelClass* ClassOf(const FRecordset& Records)
		{
			return reinterpret_cast<FCache*>(Records.Raw().cache)->Cls;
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
		bool IsMagic(const FModelClass* Model, const FField& Field)
		{
			return static_cast<int>(Field.Slot) == Model->CreateDateSlot || static_cast<int>(Field.Slot) == Model->WriteDateSlot;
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
					if (!Field.bCopy || Field.Computed() || IsMagic(Model, Field) || Field.Type == ST_F_ONE2MANY || IsDelegateLink(Model, Field))
					{
						continue;
					}
					const std::string Name = NameOf(Field.Name);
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
					const FRecordset Lines = Record.Related(NameOf(Field.Name));
					if (!Lines.IsEmpty())
					{
						Base::Copy(Lines, Env.Vals({{NameOf(Field.Inverse), FValue::Ref(New.Id())}}));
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
				if (Field.Computed() || IsMagic(Model, Field))
				{
					continue;
				}
				st_value Value{};
				if (const FVal* FromContext = Env->Ctx(Field.ContextDefault))
				{
					Value = FromContext->View();
				}
				else if (Field.DefaultMethodId)
				{
					if (!GApi->call_dynamic(&Env->Abi, None.Raw(), MethodName(Field.DefaultMethodId), nullptr, 0, &Value))
					{
						Detail::Raise(&Env->Abi);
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
					throw FError("model '" + Model->NameS + "' has no name field to search by");
				}
				All = FDomain{{NameOf(Model->RecName), ST_ILIKE, FValue(Name)}} && Conditions;
			}
			if (Limit > 0)
			{
				All.Limit(static_cast<uint32_t>(Limit));
			}
			return Base::Search(Self.Browse(nullptr, 0), All);
		}

		FVals FormChanged(TCall<FVals(FVals, std::string_view)>& Self, FVals Values, std::string_view Changed)
		{
			const FModelClass* Model = ClassOf(Self);
			FEnv* Env = HostEnv(Self);
			if (Self.Num() > 1)
			{
				throw FError("onchange works on one record at a time");
			}
			const FValsObj* Sent = Values.Raw() ? reinterpret_cast<const FValsObj*>(Values.Raw()) : nullptr;
			int ChangedSlot = -1;
			if (!Changed.empty())
			{
				ChangedSlot = Model->Find(Intern(Changed));
				if (ChangedSlot < 0)
				{
					throw FError("model '" + Model->NameS + "' has no field '" + std::string(Changed) + "'");
				}
			}
			std::vector<std::pair<st_name, FVal>> After;
			std::vector<std::pair<st_name, std::vector<st_id>>> AfterLists;
			const uint32_t Mark = Env->Savepoint();
			const bool bWasDraft = Env->bDraft;
			Env->bDraft = true;
			try
			{
				FRecordset Record = Self;
				// The framework's own create and write, not the apps' overrides of them: nothing is being
				// saved, so nothing an app does when a record is saved (numbering it, telling others) may happen.
				if (Self.IsEmpty())
				{
					FVals Given = Sent ? Values : Self.Env().Vals();
					const st_rs Made = DraftCreate(Env, Self.Raw(), Given.Raw());
					if (Env->Abi.error)
					{
						Detail::Raise(&Env->Abi);
					}
					Record = FRecordset(&Env->Abi, Made);
				}
				else if (Sent && !Sent->Items.empty() && !DraftWrite(Env, Self.Raw(), Values.Raw()))
				{
					Detail::Raise(&Env->Abi);
				}
				for (const FModelClass::FCheck& Watch : Model->Onchanges)
				{
					if (ChangedSlot >= 0 && std::find(Watch.Slots.begin(), Watch.Slots.end(), static_cast<uint32_t>(ChangedSlot)) == Watch.Slots.end())
					{
						continue;
					}
					st_value Nothing{};
					if (!GApi->call_dynamic(&Env->Abi, Record.Raw(), MethodName(Watch.Method), nullptr, 0, &Nothing))
					{
						Detail::Raise(&Env->Abi);
					}
				}
				for (const FField& Field : Model->Fields)
				{
					if (Field.Type == ST_F_ONE2MANY || IsMagic(Model, Field))
					{
						continue;
					}
					const std::string Name = NameOf(Field.Name);
					if (Field.Type == ST_F_MANY2MANY)
					{
						AfterLists.emplace_back(Field.Name, Record.Related(Name).Ids());
						continue;
					}
					FVal Now = FVal::From(Record.Get(Name).Raw);
					bool bAsSent = false;
					for (size_t Index = 0; Sent && Index < Sent->Items.size(); ++Index)
					{
						if (Sent->Items[Index].first == Field.Name)
						{
							const FVal Was = FVal::From(Sent->Items[Index].second);
							bAsSent = Was.Type == Now.Type && (Was.IsNull() || Compare(Was, Now) == 0);
						}
					}
					if (!bAsSent)
					{
						After.emplace_back(Field.Name, std::move(Now));
					}
				}
			}
			catch (...)
			{
				Env->bDraft = bWasDraft;
				Env->SavepointEnd(Mark, false);
				throw;
			}
			Env->bDraft = bWasDraft;
			Env->SavepointEnd(Mark, false);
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

	void DefineBaseModels(FAppDef& App)
	{
		for (FModelDef& ModelDef : App.Models)
		{
			if (ModelDef.Name == Intern("base"))
			{
				FModelBuilder(reinterpret_cast<st_modeldef*>(&ModelDef))
					.Method(Base::Copy, [](TCall<FRecordset(FVals)>& Self, FVals Overrides)
				{ return CopyRecords(Self, Overrides); })
					.Method(Base::DefaultGet, [](TCall<FVals()>& Self)
				{ return DefaultValues(Self); })
					.Method(Base::NameSearch, [](TCall<FRecordset(std::string_view, FDomain, int64_t)>& Self, std::string_view Name, FDomain Conditions, int64_t Limit)
				{ return SearchByName(Self, Name, Conditions, Limit); })
					.Method(Base::Onchange, [](TCall<FVals(FVals, std::string_view)>& Self, FVals Values, std::string_view Changed)
				{ return FormChanged(Self, Values, Changed); });
			}
		}
		Strata::FApp Sdk(reinterpret_cast<st_appdef*>(&App));
		Sdk.Register<FResCurrency, FResCurrencyRate, FResPartner, FResCompany, FIrModel, FIrModelData, FIrModuleModule, FIrSequence, FIrConfigParameter, FIrCron, FIrUiView, FIrActionsActWindow, FIrUiMenu>();
		DefineViewMethods(App);
		App.Data.push_back({"data/res_currency_data.xml", BaseCurrencies});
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

} // namespace Strata::Core
