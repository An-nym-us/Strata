// What every model can do that is written with the same tools apps use: copying records, the values a new one starts
// with, and finding records by name. (Creating, reading and changing them is in src/records.)
#include "records/CommonMethods.h"

#include <Strata/BaseModels.h>

namespace Strata::Core
{
	namespace
	{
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
			// untested (without "!Model->IsKeptByHost(static_cast<int>(Field.Slot))"): those the host adds are marked so; this is for an app that declares one itself
			return Field.bCopy && !KeptField(Model, Field, Through).Computed() && !Model->IsKeptByHost(static_cast<int>(Field.Slot)) && Field.Type != ST_F_ONE2MANY && !IsDelegateLink(Model, Field);
		}

		// What a copy of a record is made with: its own values, and over them those the caller gave.
		FVals ValuesForCopy(const FModelClass* Model, const FRecordset& Record, const FVals& Overrides)
		{
			FVals Vals = Record.Env().Vals();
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
			const FValsObj* Given = Overrides.Raw() ? reinterpret_cast<const FValsObj*>(Overrides.Raw()) : nullptr;
			if (Given)
			{
				for (const auto& [Key, Value] : Given->Items)
				{
					GApi->vals_set(Vals.Raw(), Key, Value);
				}
			}
			return Vals;
		}

		// Copies the lines that are copied along with their record.
		void CopyLines(const FModelClass* Model, const FRecordset& Record, const FRecordset& New)
		{
			for (const FField& Field : Model->Fields)
			{
				if (Field.Type != ST_F_ONE2MANY || !Field.bCopy || Field.Computed() || Field.bInherited || !Field.Inverse)
				{
					continue;
				}
				const FRecordset Lines = Record.Related(NameToText(Field.Name));
				if (!Lines.IsEmpty())
				{
					Base::Copy(Lines, Record.Env().Vals({{NameToText(Field.Inverse), FValue::Ref(New.Id())}}));
				}
			}
		}

		FRecordset CopyRecords(TCall<FRecordset(FVals)>& Self, const FVals& Overrides)
		{
			const FModelClass* Model = ClassOf(Self);
			const FRecordset None = Self.Browse(nullptr, 0);
			std::vector<st_id> Made;
			for (uint32_t Index = 0; Index < Self.Num(); ++Index)
			{
				const FRecordset Record = Self[Index];
				const FRecordset New = Base::Create(None, ValuesForCopy(Model, Record, Overrides));
				CopyLines(Model, Record, New);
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
				if (Field.Computed() || Model->IsKeptByHost(static_cast<int>(Field.Slot)))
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
	} // namespace

	void DefineCommonMethods(FAppDef& App)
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
	}
} // namespace Strata::Core
