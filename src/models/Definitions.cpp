// What apps declare, put down and read again: a definition's options and fields, and conditions that outlive the call they came with.
#include "models/Definitions.h"

namespace Strata::Core
{

	const FVal* FModelDef::Attr(st_name Key) const
	{
		for (auto FoundEntry = Attributes.rbegin(); FoundEntry != Attributes.rend(); ++FoundEntry)
		{
			if (FoundEntry->first == Key)
			{
				return &FoundEntry->second;
			}
		}
		return nullptr;
	}

	FFieldDef& FModelDef::Field(st_name Wanted)
	{
		for (FFieldDef& FieldDef : Fields)
		{
			if (FieldDef.Name == Wanted) // untested: several definitions of one field are put together later all the same
			{
				return FieldDef;
			}
		}
		Fields.emplace_back();
		Fields.back().Name = Wanted;
		return Fields.back();
	}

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

	std::vector<FConstraintDef::FCondition> KeepConditions(const st_domain* Domain)
	{
		std::vector<FConstraintDef::FCondition> Out;
		for (uint32_t Index = 0; Domain && Index < Domain->n; ++Index)
		{
			const st_term& Term = Domain->terms[Index];
			FConstraintDef::FCondition Condition{Term.field, Term.op, FVal::From(Term.value), {}};
			if (Term.value.type == ST_IDS)
			{
				Condition.Ids.assign(Term.value.u.ids, Term.value.u.ids + Term.value.len);
			}
			Out.push_back(std::move(Condition));
		}
		return Out;
	}

	std::vector<st_term> TermsOf(const std::vector<FConstraintDef::FCondition>& Conditions)
	{
		std::vector<st_term> Terms;
		for (const FConstraintDef::FCondition& Condition : Conditions)
		{
			st_term Term{Condition.Field, Condition.OperatorCode, Condition.Value.View()};
			const bool bList = Condition.OperatorCode == ST_IN || Condition.OperatorCode == ST_NOT_IN;
			if (Condition.Value.Type != ST_ENVREF && (!Condition.Ids.empty() || bList))
			{
				Term.value.type = ST_IDS;
				Term.value.len = static_cast<uint32_t>(Condition.Ids.size());
				Term.value.u.ids = Condition.Ids.data();
			}
			Terms.push_back(Term);
		}
		return Terms;
	}

} // namespace Strata::Core
