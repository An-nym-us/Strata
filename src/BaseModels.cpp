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
				if (Self.IsEmpty())
				{
					Record = Base::Create(Self, Sent ? Values : Self.Env().Vals());
				}
				else if (Sent && !Sent->Items.empty())
				{
					Base::Write(Self, Values);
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
		Sdk.Register<FResCurrency, FResCurrencyRate, FResCompany>();
	}

} // namespace Strata::Core
