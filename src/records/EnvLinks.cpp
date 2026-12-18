// Values written to a to-many field: a list of records, records added or taken away, and the commands that make, change and
// delete them along the way.
#include "access/Access.h"
#include "records/EnvParts.h"

#include <algorithm>

namespace Strata::Core
{

	namespace
	{

		// Makes a record for the list that `Field` is of the record `Id`. Gives its own id when it is still to be linked, 0 for a
		// line, which belongs to its record through the link back.
		st_id CreateForList(FEnv* Env, const FField& Field, const FRecordset& Others, st_id Id, st_vals* Given)
		{
			FVals Values(Given ? Given : GApi->vals_new(Env->Raw()));
			if (Field.Type == ST_F_ONE2MANY)
			{
				GApi->vals_set(Values.Raw(), Field.Inverse, FValue::Ref(Id).Raw);
				Base::Create(Others, Values);
				return 0;
			}
			return Base::Create(Others, Values).Id();
		}

		// A list of changes to the records of a to-many field, applied in order: Odoo's commands.
		void ApplyCommands(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Value)
		{
			const std::string Where = "field '" + Cache->ModelClass->NameText + "." + NameToText(Field.Name) + "'";
			if (!Field.LinkedModel)
			{
				throw FError(Where + " refers to model '" + NameToText(Field.Comodel) + "', which is not installed");
			}
			const FRecordset Others = ModelOf(Env, Field.Comodel);
			const st_command* Commands = static_cast<const st_command*>(Value.u.p);
			const st_id Id = Cache->Ids[Row];
			const auto Links = [&](uint32_t Type, const st_id* Ids, uint32_t Count)
			{
				st_value List{};
				List.type = Type;
				List.len = Count;
				List.u.ids = Ids;
				WriteMany(Env, Cache, Row, Field, List);
			};
			for (uint32_t Index = 0; Index < Value.len; ++Index)
			{
				const st_command& Command = Commands[Index];
				switch (Command.op)
				{
					case ST_CMD_CREATE:
						if (const st_id New = CreateForList(Env, Field, Others, Id, Command.vals))
						{
							Links(ST_IDS_ADD, &New, 1);
						}
						break;
					case ST_CMD_UPDATE:
						if (!Command.vals || Command.id <= 0)
						{
							throw FError(Where + ": an update names a record and gives values");
						}
						Base::Write(Others.Browse({Command.id}), FVals(Command.vals));
						break;
					case ST_CMD_DELETE:
						Base::Unlink(Others.Browse({Command.id}));
						break;
					case ST_CMD_UNLINK:
						Links(ST_IDS_REMOVE, &Command.id, 1);
						break;
					case ST_CMD_LINK:
						Links(ST_IDS_ADD, &Command.id, 1);
						break;
					case ST_CMD_CLEAR:
						Links(ST_IDS, nullptr, 0);
						break;
					case ST_CMD_SET:
						Links(ST_IDS, Command.ids, Command.n);
						break;
					default:
						throw FError(Where + ": there is no command " + std::to_string(Command.op) + "; they go from 0 to 6");
				}
			}
		}

	} // namespace

	// Which lines of a record's one2many are to be put under it, and which no longer, for its list to become what was written.
	static std::pair<std::vector<st_id>, std::vector<st_id>> LinesToChange(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, uint32_t OperatorCode, const std::vector<st_id>& Ids)
	{
		std::vector<st_id> Add, Drop;
		if (OperatorCode == ST_IDS_ADD)
		{
			Add = Ids;
		}
		else if (OperatorCode == ST_IDS_REMOVE)
		{
			Drop = Ids;
		}
		else
		{
			const st_value Now = ReadCell(Env, Cache, Row, Field.Slot);
			std::vector<st_id> Current(Now.u.ids, Now.u.ids + (Now.type == ST_IDS ? Now.len : 0));
			if (RulesMayHideRecords(Env, Field.LinkedModel)) // untested (always so): of a model without rules, and without archived records, everything is shown: asked for nothing
			{                                                // as for a many2many: the lines the writer is not shown are not dropped
				Current = ShownOf(Env, Field.LinkedModel, Current);
			}
			for (st_id Line : Current)
			{
				if (std::find(Ids.begin(), Ids.end(), Line) == Ids.end())
				{
					Drop.push_back(Line);
				}
			}
			for (st_id Line : Ids)
			{
				if (std::find(Current.begin(), Current.end(), Line) == Current.end()) // untested: giving a line its own parent again changes nothing
				{
					Add.push_back(Line);
				}
			}
		}
		return {Add, Drop};
	}

	std::vector<st_id> DistinctIds(const st_value& List)
	{
		std::vector<st_id> Ids;
		for (uint32_t Index = 0; Index < List.len; ++Index)
		{
			if (List.u.ids[Index] > 0 && std::find(Ids.begin(), Ids.end(), List.u.ids[Index]) == Ids.end())
			{
				Ids.push_back(List.u.ids[Index]);
			}
		}
		return Ids;
	}

	// A new list replaces what its writer could see: the links to hidden and archived records stay (Odoo), so they are added to `Ids`.
	static void KeepHiddenLinks(FEnv* Env, IStore& Store, const FRelSpec& RelationTable, const FField& Field, st_id Id, std::vector<st_id>& Ids)
	{
		// access: read to keep, never shown: the hidden links go back as they were
		std::vector<st_id> Linked;
		for (const auto& [Mine, Other] : Store.RelRead(RelationTable, {Id}))
		{
			Linked.push_back(Other);
		}
		const std::vector<st_id> Seen = ShownOf(Env, Field.LinkedModel, Linked);
		for (const st_id Other : Linked)
		{
			if (std::find(Seen.begin(), Seen.end(), Other) == Seen.end() && std::find(Ids.begin(), Ids.end(), Other) == Ids.end())
			{
				Ids.push_back(Other);
			}
		}
	}

	// Links the record `Id` of `Model` to these through a many2many.
	static void AddLinks(FEnv* Env, IStore& Store, const FRelSpec& RelationTable, const FModelClass* Model, const FField& Field, st_id Id, const std::vector<st_id>& Ids)
	{
		const bool bCertain = Env->Transaction.IsThere(Model, Id) && std::all_of(Ids.begin(), Ids.end(), [&](st_id Other)
		{ return Env->Transaction.IsThere(Field.LinkedModel, Other); });
		Store.RelAdd(RelationTable, Id, Ids, bCertain);
		for (const st_id Other : Ids)
		{
			if (!Env->CreatedInBatch) // untested: noted or not, only the speed differs; in a batch it is not known yet
			{
				Env->Transaction.NoteThere(Field.LinkedModel, Other); // untested: only faster, as NoteThere() says
			}
		}
	}

	// A many2many: the links are rows of a table of their own.
	static void WriteLinks(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, uint32_t OperatorCode, std::vector<st_id> Ids)
	{
		const st_id Id = Cache->Ids[Row];
		const FRelSpec RelationTable{Field.RelationTableName, Field.RelationColumn1, Field.RelationColumn2};
		IStore& Store = Env->StoreToChange(Cache->ModelClass, {Id});
		Env->NoteTouched(Field.LinkedModel, Ids); // the links can be a list of theirs too
		MarkDependentsOutOfDate(Env, Cache->ModelClass, {Field.Slot}, {Id}, EWhen::Before);
		if (OperatorCode == ST_IDS)
		{
			if (RulesMayHideRecords(Env, Field.LinkedModel)) // untested (always so): of a model without rules, and without archived records, everything is shown: asked for nothing
			{
				KeepHiddenLinks(Env, Store, RelationTable, Field, Id, Ids);
			}
			Store.RelRemove(RelationTable, {Id}, nullptr);
		}
		if (OperatorCode == ST_IDS || OperatorCode == ST_IDS_ADD)
		{
			AddLinks(Env, Store, RelationTable, Cache->ModelClass, Field, Id, Ids);
		}
		else
		{
			Store.RelRemove(RelationTable, {Id}, &Ids);
		}
		Cache->States[Field.Slot][Row] = 0;
		Invalidate(Env, Field.Mirrors);
		MarkDependentsOutOfDate(Env, Cache->ModelClass, {Field.Slot}, {Id}, EWhen::After);
	}

	// A one2many: the links are the children's many2one, so they are changed by
	// writing that field, through the children's own write chain.
	static void WriteLines(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, uint32_t OperatorCode, const std::vector<st_id>& Ids)
	{
		const st_id Id = Cache->Ids[Row];
		const auto [Add, Drop] = LinesToChange(Env, Cache, Row, Field, OperatorCode, Ids);
		FRecordset Children = ModelOf(Env, Field.LinkedModel->Name);
		if (!Drop.empty())
		{
			Base::Write(Children.Browse(Drop.data(), static_cast<uint32_t>(Drop.size())), MakeVals(Env, {{Field.Inverse, st_value{}}}));
		}
		if (!Add.empty())
		{
			Base::Write(Children.Browse(Add.data(), static_cast<uint32_t>(Add.size())), MakeVals(Env, {{Field.Inverse, FValue::Ref(Id).Raw}}));
		}
	}

	void WriteMany(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Value, bool bNew)
	{
		if (Value.type == ST_COMMANDS)
		{
			ApplyCommands(Env, Cache, Row, Field, Value);
			return;
		}
		const bool bList = Value.type == ST_IDS || Value.type == ST_IDS_ADD || Value.type == ST_IDS_REMOVE;
		if (!bList && Value.type != ST_NULL)
		{
			throw FError("field '" + Cache->ModelClass->NameText + "." + NameToText(Field.Name) + "' expects a list of record ids");
		}
		std::vector<st_id> Ids = bList ? DistinctIds(Value) : std::vector<st_id>(); // null clears the list
		const uint32_t Given = bList ? Value.type : uint32_t(ST_IDS);
		if (Field.Type == ST_F_MANY2MANY)
		{
			WriteLinks(Env, Cache, Row, Field, bNew && Given == ST_IDS ? uint32_t(ST_IDS_ADD) : Given, std::move(Ids));
		}
		else
		{
			WriteLines(Env, Cache, Row, Field, Given, Ids);
		}
	}

} // namespace Strata::Core
