// What create and write both ask of values: whether a field takes one, who changes a record and for which company, how money
// is rounded, and the methods that check a record.
#include "access/Access.h"
#include "basics/Text.h"
#include "records/EnvParts.h"

#include <algorithm>

namespace Strata::Core
{

	FRecordset ModelOf(FEnv* Env, st_name Name)
	{
		FCache* ParentModelClass = Env->Cache(Env->ModelRegistry->Get(Name));
		return FRecordset(Env->Raw(), st_rs{&ParentModelClass->Abi, nullptr, 0, 0});
	}

	std::string NotSettable(const FModelClass* Model, const FField& Field)
	{
		return "'" + Field.Label + "' on " + Model->Description + " is worked out from other fields and cannot be set directly";
	}

	void RequireLinkStays(FEnv* Env, const FField& Field, const FVal& Value)
	{
		if (Value.Type != ST_REF || NotOnTheirWayOut(Env, Field.LinkedModel).empty()) // untested (without "NotOnTheirWayOut(Env, Field.LinkedModel).empty()"): asked for nothing, with every link written
		{
			return;
		}
		std::vector<st_id> Linked{Value.IntValue};
		DropOnTheirWayOut(Env, Field.LinkedModel, Linked);
		if (Linked.empty())
		{
			throw FError("'" + Field.Label + "' links to a record that does not exist");
		}
	}

	bool IsCertain(const FEnv* Env, const FField& Field, const FVal& Value)
	{
		constexpr size_t LongestIndexed = 2000;
		return Value.IsNull() || (Field.Type == ST_F_MANY2ONE ? Env->Transaction.IsThere(Field.LinkedModel, Value.IntValue) : !Field.bIndex || Value.StringValue.size() <= LongestIndexed);
	}

	void RoundMoney(FEnv* Env, st_id Currency, FVal& Amount)
	{
		static const st_name ModelName = MakePermanentName("res.currency"), PlacesName = MakePermanentName("decimal_places");
		FModelClass* Currencies = Env->ModelRegistry->Get(ModelName);
		const int Places = Currencies ? Currencies->Find(PlacesName) : -1;
		if (Places < 0 || Currency <= 0 || Amount.Type != ST_FLOAT)
		{
			return;
		}
		FCache* Cache = Env->Cache(Currencies);
		st_value Decimals{};
		if (!CellGet(Env, Cache, Cache->Row(Currency), static_cast<uint32_t>(Places), &Decimals))
		{
			Env->Abi.error = 0; // no such currency: the amount stays as given
			return;
		}
		if (Decimals.type == ST_INT)
		{
			Amount.FloatValue = RoundDigits(Amount.FloatValue, static_cast<int>(Decimals.u.i));
		}
	}

	void RunChecks(FEnv* Env, FCache* Cache, st_rs Records, const std::vector<uint32_t>* Slots)
	{
		FModelClass* Model = Cache->ModelClass;
		if (Env->bDraft)
		{
			return; // a form being filled in is checked when it is saved
		}
		for (const FModelClass::FCheck& Check : Model->Checks)
		{
			bool bWanted = !Slots;
			for (size_t Index = 0; !bWanted && Index < Slots->size(); ++Index)
			{
				bWanted = std::find(Check.Slots.begin(), Check.Slots.end(), (*Slots)[Index]) != Check.Slots.end();
			}
			if (!bWanted)
			{
				continue;
			}
			RunMethod(Env, Model, Check.Method, Records);
		}
	}

	FVal ActingUser(const FEnv* Env)
	{
		FVal Who;
		if (Env->Who.Uid)
		{
			Who.Type = ST_REF;
			Who.IntValue = Env->Who.Uid;
		}
		return Who;
	}

	FVals MakeVals(FEnv* Env, const std::vector<std::pair<st_name, st_value>>& Items)
	{
		FVals Vals(GApi->vals_new(Env->Raw()));
		for (const auto& NameAndValue : Items)
		{
			GApi->vals_set(Vals.Raw(), NameAndValue.first, NameAndValue.second);
		}
		return Vals;
	}

	void RequireValue(const FEnv* Env, const FModelClass* Model, const FField& Field, const FVal& Value)
	{
		if (Field.Required() && Value.IsNull() && !Env->bDraft)
		{
			throw FValidationError("'" + Field.Label + "' is required on " + Model->Description);
		}
	}

	FVal Checked(const FModelClass* Model, const FField& Field, const st_value& Raw)
	{
		FVal Value;
		std::string ErrorText;
		if (!ConvertToFieldType(Field, FVal::From(Raw), Value, ErrorText))
		{
			throw FError("field '" + Model->NameText + "." + NameToText(Field.Name) + "' " + ErrorText);
		}
		if (Value.Type == ST_STR && (Value.StringValue.find('\0') != std::string::npos || !IsUtf8(Value.StringValue)))
		{ // neither can be kept by PostgreSQL, nor sent to a client
			throw FError("field '" + Model->NameText + "." + NameToText(Field.Name) + "' takes UTF-8 text without zero bytes");
		}
		return Value;
	}

	// The company the work is being done for: the one in the context, else the first there is. 0: there is none.
	st_id CompanyOf(FEnv* Env)
	{
		static const st_name Key = MakePermanentName("company_id"), ModelName = MakePermanentName("res.company");
		if (!Env->Who.bSystem && !Env->Access.IsPlanning())
		{                                                                    // a user: a company the context names must be one of theirs, and without one it is their own
			const std::shared_ptr<const FAccessPlan> HeldPlan = PlanOf(Env); // held: a later lookup may replace the one kept
			const FAccessPlan& Plan = *HeldPlan;
			if (!Env->bAsSystem && Env->ContextValue(Key))
			{
				return UserCompany(Env, Plan);
			}
			if (!Env->ContextValue(Key) && (Plan.Company || !Env->Access.Companies().empty()))
			{
				return UserCompany(Env, Plan); // the first of those they are working in, or their own
			}
		}
		if (const FVal* Set = Env->ContextValue(Key))
		{
			return Set->Type == ST_INT || Set->Type == ST_REF ? Set->IntValue : 0;
		}
		if (!Env->DefaultCompany)
		{
			WriteComputed(Env);
			if (FModelClass* Companies = Env->ModelRegistry->Get(ModelName))
			{
				FStoreTerm Active;
				Active.Column = "active";
				Active.OperatorCode = ST_EQ;
				Active.Value.Type = ST_BOOL;
				Active.Value.IntValue = 1;
				FStorePage Page;
				Page.Order = {{"sequence", false, {}}, {"id", false, {}}};
				Page.Limit = 1;
				// access: none, the framework's own lookup of the first company, for the system
				const std::vector<st_id> Found = Env->Store().Search(Companies->Table, {Active}, Page);
				Env->DefaultCompany = Found.empty() ? 0 : Found[0];
			}
		}
		return Env->DefaultCompany;
	}

	st_value STRATA_CALL BaseDefaultToday(st_call*) noexcept
	{
		return FValue(Today()).Raw;
	}

	st_value STRATA_CALL BaseDefaultNow(st_call*) noexcept
	{
		return FValue(Now()).Raw;
	}

	st_value STRATA_CALL BaseDefaultCompany(st_call* Call) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			const st_id Company = CompanyOf(Env);
			return Company ? FValue::Ref(Company).Raw : st_value{};
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return st_value{};
	}

	// A change the store refused: if it broke one of the model's rules, the rule's own message is given.
	[[noreturn]] void ExplainRefusal(const FModelClass* Model, const std::exception& Problem)
	{
		const std::string What = Problem.what();
		const auto* const Refusal = dynamic_cast<const FStoreRefusal*>(&Problem);
		for (const FModelClass::FRule& Rule : Model->Rules)
		{
			if (Refusal && Refusal->Rule == Rule.Store.Name)
			{
				throw FValidationError(DeclaredText(Model, Rule.TextKey, Rule.Message));
			}
		}
		for (const FField& Field : Model->Fields)
		{ // a link to a record that is not there: the field is named, in the words a search for it uses
			if (Refusal && Refusal->Kind == "23503" && Refusal->Rule == ReferenceName(Model->Table, Field.Column))
			{
				throw FError("'" + Field.Label + "' links to a record that does not exist");
			}
		}
		if (Detail::IsFault(&Problem))
		{
			throw FFault(What);
		}
		throw FError(What);
	}

} // namespace Strata::Core
