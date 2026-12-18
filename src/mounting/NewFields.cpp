// The values the records that are there get for the fields an app brings: a field's default, or what is worked out for it.
#include "mounting/NewFields.h"
#include "records/Database.h"
#include "records/EnvParts.h"

#include <Strata/Base.h>

#include <algorithm>

namespace Strata::Core
{

	// Whether one of the app's definitions is part of a model, its own or that of a model it takes fields from.
	static bool HasPart(const FModelClass& Model, const std::string& App)
	{
		return std::any_of(Model.InheritanceOrder.begin(), Model.InheritanceOrder.end(), [&](const FNode& Node)
		{ return Node.Definition ? Node.Definition->App && Node.Definition->App->Name == App : Node.ModelClass && Node.ModelClass != &Model && HasPart(*Node.ModelClass, App); });
	}

	// Whether no record of a model has a value in this column.
	static bool IsEmptyInAll(FEnv& Env, const FModelClass& Model, const FField& Field)
	{
		FStoreTerm Valued;
		Valued.Column = Field.Column;
		Valued.OperatorCode = ST_NE;
		return !Env.Store().Count(Model.Table, {Valued}, 1); // access: none, whether any record has a value
	}

	void FillDefaults(FEnv& Env, const std::string& App, const FRegistry* Before)
	{
		for (const auto& Model : Env.ModelRegistry->AllModels())
		{
			const FModelClass* Old = Before ? Before->Get(Model->Name) : nullptr;
			if (Model->bAbstract || (Before && !Old) || !HasPart(*Model, App)) // untested (without "(Before && !Old)"): a new model has no records yet
			{
				continue;
			}
			const auto WasThere = [Old](const FField& Field)
			{ return std::any_of(Field.Formerly.begin(), Field.Formerly.end(), [Old](const std::string& Former)
			  { return Old->Find(MakePermanentName(Former)) >= 0; }); }; // untested (>= as >): a model's first field is the record's own number
			std::vector<const FField*> New;
			for (const FField& Field : Model->Fields)
			{
				const bool bHasDefault = Field.DefaultMethodId || !Model->Defaults[Field.Slot].IsNull();
				if (bHasDefault && !Field.bInherited && !IsMany(Field.Type) && (Old ? Old->Find(Field.Name) < 0 && !WasThere(Field) : IsEmptyInAll(Env, *Model, Field)))
				{
					New.push_back(&Field);
				}
			}
			// access: none, a new column is filled for every record
			const std::vector<st_id> Ids = New.empty() ? std::vector<st_id>() : Env.Store().Search(Model->Table, {}, {});
			if (Ids.empty()) // untested (never so): nothing is written to no records
			{
				continue;
			}
			const FVals Defaults = Base::DefaultGet(Strata::FEnv(Env.Raw())[Model->NameText]);
			FRow Values;
			for (const FField* Field : New)
			{
				Values.emplace_back(Field->Column, Checked(Model.get(), *Field, Defaults.Get(NameToText(Field->Name)).Raw));
			}
			Env.Store().Update(Model->Table, Ids, Values);
		}
	}

	void FillComputed(FEnv& Env, const std::string& App, const FRegistry* Before)
	{
		for (const auto& Model : Env.ModelRegistry->AllModels())
		{
			if (!HasPart(*Model, App))
			{
				continue;
			}
			const FModelClass* Old = Before ? Before->Get(Model->Name) : nullptr;
			for (const uint32_t Slot : Model->ComputedSlots)
			{
				const FField& Field = Model->Fields[Slot];
				if (!Field.Stored())
				{
					continue;
				}
				const int At = Old ? Old->Find(Field.Name) : -1;
				const FField* const Was = At >= 0 ? &Old->Fields[static_cast<size_t>(At)] : nullptr;
				const bool bFill = Before && !(Was && Was->ComputeName == Field.ComputeName && Was->Depends == Field.Depends);
				if (bFill || (!IsMany(Field.Type) && IsEmptyInAll(Env, *Model, Field)))
				{
					// access: none, an upgrade settles a changed stored field for every record
					const std::vector<st_id> Ids = Env.Store().Search(Model->Table, {}, {});
					Env.Outdated.Add(Model->Abi.index, Slot, Ids);
				}
			}
		}
	}

} // namespace Strata::Core
