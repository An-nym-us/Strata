// The base model's write and unlink, with the checks and the commands of to-many fields that create shares.
#include "EnvParts.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>

namespace Strata::Core
{

	namespace
	{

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
					{
						FVals Values(Command.vals ? Command.vals : GApi->vals_new(Env->Raw()));
						if (Field.Type == ST_F_ONE2MANY)
						{ // a line belongs to its record through the link back
							GApi->vals_set(Values.Raw(), Field.Inverse, FValue::Ref(Id).Raw);
							Base::Create(Others, Values);
						}
						else
						{
							const st_id New = Base::Create(Others, Values).Id();
							Links(ST_IDS_ADD, &New, 1);
						}
						break;
					}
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

	FRecordset ModelOf(FEnv* Env, st_name Name)
	{
		FCache* ParentModelClass = Env->Cache(Env->ModelRegistry->Get(Name));
		return FRecordset(Env->Raw(), st_rs{&ParentModelClass->Abi, nullptr, 0, 0});
	}

	std::string NotSettable(const FModelClass* Model, const FField& Field)
	{
		return "'" + Field.Label + "' on " + Model->Description + " is worked out from other fields and cannot be set directly";
	}

	bool IsCertain(const FEnv* Env, const FField& Field, const FVal& Value)
	{
		constexpr size_t LongestIndexed = 2000;
		return Value.IsNull() || (Field.Type == ST_F_MANY2ONE ? Env->IsThere(Field.LinkedModel, Value.IntValue) : !Field.bIndex || Value.StringValue.size() <= LongestIndexed);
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

	// Applies a value written to a to-many field of one record: replace, add or remove links.
	// A record just made has none yet, so there is nothing to take away from it first.
	void WriteMany(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Value, bool bNew)
	{
		if (Value.type == ST_COMMANDS)
		{
			ApplyCommands(Env, Cache, Row, Field, Value);
			return;
		}
		std::vector<st_id> Ids;
		if (Value.type == ST_IDS || Value.type == ST_IDS_ADD || Value.type == ST_IDS_REMOVE)
		{
			for (uint32_t Index = 0; Index < Value.len; ++Index)
			{
				if (Value.u.ids[Index] > 0 && std::find(Ids.begin(), Ids.end(), Value.u.ids[Index]) == Ids.end())
				{
					Ids.push_back(Value.u.ids[Index]);
				}
			}
		}
		else if (Value.type != ST_NULL)
		{
			throw FError("field '" + Cache->ModelClass->NameText + "." + NameToText(Field.Name) + "' expects a list of record ids");
		}
		const uint32_t Given = Value.type == ST_NULL ? uint32_t(ST_IDS) : Value.type; // null clears the list
		const uint32_t OperatorCode = bNew && Given == ST_IDS && Field.Type == ST_F_MANY2MANY ? uint32_t(ST_IDS_ADD) : Given;
		const st_id Id = Cache->Ids[Row];

		if (Field.Type == ST_F_MANY2MANY)
		{
			const FRelSpec RelationTable{Field.RelationTableName, Field.RelationColumn1, Field.RelationColumn2};
			IStore& Store = Env->StoreToChange();
			MarkDependentsOutOfDate(Env, Cache->ModelClass, {Field.Slot}, {Id}, EWhen::Before);
			if (OperatorCode == ST_IDS)
			{
				if (RulesMayHideRecords(Env, Field.LinkedModel)) // untested (always so): of a model without rules, and without archived records, everything is shown: asked for nothing
				{                                                // a new list replaces what its writer could see: links to hidden and archived records stay (Odoo)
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
				Store.RelRemove(RelationTable, {Id}, nullptr);
			}
			if (OperatorCode == ST_IDS || OperatorCode == ST_IDS_ADD)
			{
				const bool bCertain = Env->IsThere(Cache->ModelClass, Id) && std::all_of(Ids.begin(), Ids.end(), [&](st_id Other)
				{ return Env->IsThere(Field.LinkedModel, Other); });
				Store.RelAdd(RelationTable, Id, Ids, bCertain);
				for (const st_id Other : Ids)
				{
					if (!Env->CreatedInBatch) // untested: noted or not, only the speed differs; in a batch it is not known yet
					{
						Env->NoteThere(Field.LinkedModel, Other); // untested: only faster, as NoteThere() says
					}
				}
			}
			else
			{
				Store.RelRemove(RelationTable, {Id}, &Ids);
			}
			Cache->States[Field.Slot][Row] = 0;
			Invalidate(Env, Field.Mirrors);
			MarkDependentsOutOfDate(Env, Cache->ModelClass, {Field.Slot}, {Id}, EWhen::After);
			return;
		}

		// One2many: the links are the children's many2one, so they are changed by
		// writing that field, through the children's own write chain.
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

	// The company the work is being done for: the one in the context, else the first there is. 0: there is none.
	st_id CompanyOf(FEnv* Env)
	{
		static const st_name Key = MakePermanentName("company_id"), ModelName = MakePermanentName("res.company");
		if (!Env->Who.bSystem && !Env->bPlanning)
		{ // a user: a company the context names must be one of theirs, and without one it is their own
			const FAccessPlan& Plan = PlanOf(Env);
			if (!Env->bAsSystem && Env->ContextValue(Key))
			{
				return UserCompany(Env, Plan);
			}
			if (!Env->ContextValue(Key) && (Plan.Company || !Env->Working.empty()))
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
		for (const FModelClass::FRule& Rule : Model->Rules)
		{
			if (What.find('"' + Rule.Store.Name + '"') != std::string::npos)
			{
				throw FValidationError(DeclaredText(Model, Rule.TextKey, Rule.Message));
			}
		}
		if (Detail::IsFault(&Problem))
		{
			throw FFault(What);
		}
		throw FError(What);
	}

	namespace
	{

		// One write to some records of a model. The steps run in the order Run() has them.
		struct FWriting
		{
			FEnv* Env;
			FCache* Cache;
			st_rs Records;
			const FValsObj* Vals;
			FModelClass* Model = Cache->ModelClass;
			std::vector<st_id> Ids = {}; // of the records

			FRow Stored = {};                                        // what goes to the store, by column
			std::vector<std::pair<uint32_t, FVal>> Own = {};         // the values the records keep themselves
			std::vector<std::pair<uint32_t, st_value>> Many = {};    // lists
			std::vector<std::pair<uint32_t, FVal>> Inversed = {};    // computed fields that take a value through their inverse method
			std::vector<std::pair<uint32_t, st_value>> Through = {}; // related fields whose value goes to the record it is read from
			std::vector<uint32_t> Written = {};                      // every field named
			FPassed Passed = {};                                     // values that belong to a parent model
			FGiven GivenValues{Env};

			void Run()
			{
				for (uint32_t Index = 0; Index < Records.n; ++Index)
				{
					Ids.push_back(Cache->Ids[Records.rows[Index]]);
				}
				CheckAccess();
				// A change may move a record to a company where the user's roles let them change none.
				const bool bByCompany = !Env->bDraft && HasCompanyRights(Env, Model, ST_PERM_WRITE);
				FUndo Undo(Env, bByCompany);
				SortValues();
				RoundAmounts();
				NoteWho();
				WriteParents();
				if (!Own.empty())
				{
					WriteOwn();
				}
				for (uint32_t Index = 0; Index < Records.n; ++Index)
				{
					for (const auto& [Slot, Value] : Many)
					{
						WriteMany(Env, Cache, Records.rows[Index], Model->Fields[Slot], Value);
					}
				}
				for (const auto& [Slot, Value] : Through)
				{
					WriteThrough(Model->Fields[Slot], Value);
				}
				for (const auto& [Slot, Value] : Inversed)
				{
					WriteInversed(Model->Fields[Slot], Value);
				}
				Finish();
				if (bByCompany)
				{
					RequireCompanyRights(Env, Model, ST_PERM_WRITE, Ids);
				}
				Undo.KeepChanges();
			}

			void CheckAccess()
			{
				RequireRight(Env, Model, ST_PERM_WRITE);
				if (const FField* Link = Env->bAsSystem ? nullptr : Model->ThroughLink())
				{ // what belongs to a record is moved to another one only by who may change that one too
					for (const auto& [Name, Value] : Vals->Items)
					{
						if (Name == Link->Name && Value.type == ST_REF + 0u) // untested (without "Value.type == ST_REF + 0u"): a link to nothing is refused either way: the field is required
						{
							RequireRows(Env, Link->LinkedModel, ST_PERM_WRITE, {Value.u.i}); // the right to the model is the one asked for above
						}
					}
				}
				// Under record rules the records are checked before the change, as in Odoo, and not
				// after it (the owner's decision, 2026-12-11): a user may change a record into one
				// they could not have changed, and it is out of their reach from then on.
				if (!Env->bDraft)
				{
					RequireRows(Env, Model, ST_PERM_WRITE, Ids);
				}
			}

			void SortValues()
			{
				for (const auto& NameAndValue : Vals->Items)
				{
					const int FieldPosition = Model->Find(NameAndValue.first);
					if (FieldPosition < 0)
					{
						throw FError("model '" + Model->NameText + "' has no field '" + NameToText(NameAndValue.first) + "'");
					}
					if (Model->IsLogField(FieldPosition))
					{
						continue;
					}
					Written.push_back(static_cast<uint32_t>(FieldPosition));
					SortValue(Model->Fields[static_cast<size_t>(FieldPosition)], NameAndValue.second);
				}
			}
			void SortValue(const FField& Field, const st_value& Given)
			{
				if (Field.bInherited)
				{
					Passed[Field.ParentModel].emplace_back(Field.Name, Given);
					return;
				}
				const bool bGoesElsewhere = Field.Computed() && !Field.bOverwritable;
				if (bGoesElsewhere && !Field.bWriteThrough && !Field.InverseId)
				{
					throw FError(NotSettable(Model, Field));
				}
				if (IsMany(Field.Type))
				{
					Many.emplace_back(Field.Slot, Given);
					return;
				}
				FVal Value = Checked(Model, Field, Given);
				RequireValue(Env, Model, Field, Value);
				if (bGoesElsewhere && Field.bWriteThrough)
				{
					Through.emplace_back(Field.Slot, Given);
				}
				else if (bGoesElsewhere)
				{
					Inversed.emplace_back(Field.Slot, std::move(Value));
				}
				else
				{
					if (Field.Stored())
					{
						Stored.emplace_back(Field.Column, Value);
					}
					Own.emplace_back(Field.Slot, std::move(Value));
				}
			}

			// The currency an amount is in: the one being written, or the one the first record has.
			st_id CurrencyOf(const FField& Amount)
			{
				const uint32_t Currency = static_cast<uint32_t>(Model->Find(Amount.CurrencyName));
				for (const auto& [Slot, Value] : Own)
				{
					if (Slot == Currency)
					{
						return Value.Type == ST_REF ? Value.IntValue : 0;
					}
				}
				const st_value Has = ReadCell(Env, Cache, Records.rows[0], Currency);
				return Has.type == ST_REF ? Has.u.i : 0;
			}
			// Money is kept to the decimals of its currency.
			void RoundAmounts()
			{
				for (auto& [Slot, Value] : Own)
				{
					const FField& Field = Model->Fields[Slot];
					if (Field.Type != ST_F_MONETARY || Value.IsNull() || Model->Find(Field.CurrencyName) < 0)
					{
						continue;
					}
					RoundMoney(Env, CurrencyOf(Field), Value);
					for (auto& [Column, Kept] : Stored)
					{
						if (Column == Field.Column)
						{
							Kept = Value;
						}
					}
				}
			}

			// Who changes the records, and when, unless only fields kept aside are written.
			void NoteWho()
			{
				static const st_name AsideMark = MakePermanentName("aside");
				const bool bChanges = std::any_of(Written.begin(), Written.end(), [&](uint32_t Slot)
				{
					const std::vector<st_name>& Marks = Model->Fields[Slot].Marks;
					return std::find(Marks.begin(), Marks.end(), AsideMark) == Marks.end();
				});
				if (Model->WriteDateSlot >= 0 && bChanges) // untested (>= as >): a model's first field is never this one
				{
					Env->Store();
					FVal Now;
					Now.Type = ST_DATETIME;
					Now.IntValue = Env->TxNow;
					Stored.emplace_back(Model->Fields[static_cast<size_t>(Model->WriteDateSlot)].Column, Now);
					Own.emplace_back(static_cast<uint32_t>(Model->WriteDateSlot), std::move(Now));
				}
				if (Model->WriteUidSlot >= 0 && bChanges) // untested (>= as >): a model's first field is never this one
				{
					Stored.emplace_back(Model->Fields[static_cast<size_t>(Model->WriteUidSlot)].Column, ActingUser(Env));
					Own.emplace_back(static_cast<uint32_t>(Model->WriteUidSlot), ActingUser(Env));
				}
			}

			// Passes on to the linked parent records what they keep.
			void WriteParents()
			{
				for (const auto& [Parent, Items] : Passed)
				{
					const auto Delegate = std::find_if(Model->Delegates.begin(), Model->Delegates.end(), [Wanted = Parent](const auto& Each)
					{ return Each.first == Wanted; });
					const uint32_t Link = static_cast<uint32_t>(Model->Find(Delegate->second));
					std::set<st_id> Found;
					for (uint32_t Index = 0; Index < Records.n; ++Index)
					{
						Found.insert(ReadCell(Env, Cache, Records.rows[Index], Link).u.i); // every one has its parent: the link is required
					}
					const std::vector<st_id> Parents(Found.begin(), Found.end());
					Base::Write(ModelOf(Env, Parent).Browse(Parents.data(), static_cast<uint32_t>(Parents.size())), MakeVals(Env, Items));
				}
			}

			// Whether a write to one record, of plain values that no rule of the database has to see at once, waits: a
			// loop that changes a million records one by one then sends them a batch to a statement, as computed values go.
			bool PutOff()
			{
				std::vector<std::pair<uint32_t, const FVal*>> Later;
				bool bLater = Ids.size() == 1 && Model->Rules.empty();
				for (const auto& [Slot, Value] : Own)
				{
					const FField& Field = Model->Fields[Slot];
					if (!Field.Stored())
					{
						continue;
					}
					// write_uid is a link, but always to the user doing the work, who exists: no rule can refuse it.
					bLater = bLater && (static_cast<int>(Slot) == Model->WriteUidSlot || IsCertain(Env, Field, Value)); // untested (never so; without "static_cast<int>(Slot) == Model->WriteUidSlot"; without "IsCertain(Env, Field, Value)"): the change then goes out by itself, only slower
					Later.emplace_back(Slot, &Value);
				}
				if (!bLater)
				{
					return false;
				}
				Env->Store(); // the transaction is open from here
				for (const auto& [Slot, Value] : Later)
				{
					Env->Computed.push_back(FEnv::FComputed{Model->Abi.index, Slot, Ids[0], *Value});
				}
				if (Env->Computed.size() >= 100000)
				{
					WriteComputed(Env);
				}
				return true;
			}
			void StoreOwn()
			{
				if (Stored.empty() || PutOff())
				{
					return;
				}
				try
				{
					WriteComputed(Env); // what waits goes first, so the order of changes holds
					Env->StoreToChange().Update(Model->Table, Ids, Stored);
				}
				catch (const std::exception& Problem)
				{
					ExplainRefusal(Model, Problem);
				}
			}
			// What the records hold in a field some method follows, before it is written.
			void NoteFollowed(const FField& Field)
			{
				for (uint32_t Index = 0; Field.bFollowed && Index < Records.n; ++Index)
				{
					NoteChange(Env, Model, Field, Ids[Index], FVal::From(ReadCell(Env, Cache, Records.rows[Index], Field.Slot)));
				}
			}
			void WriteOwn()
			{
				std::vector<uint32_t> Slots;
				for (const auto& [Slot, Value] : Own)
				{
					if (Model->bReacts)
					{
						Slots.push_back(Slot);
					}
					if (Model->Fields[Slot].bOverwritable)
					{
						GivenValues.Protect(Model, Slot, Ids);
					}
				}
				MarkDependentsOutOfDate(Env, Model, Slots, Ids, EWhen::Before);
				for (const auto& [Slot, Value] : Own)
				{
					NoteFollowed(Model->Fields[Slot]);
				}
				StoreOwn();
				for (const auto& [Slot, Value] : Own)
				{
					for (uint32_t Index = 0; Index < Records.n; ++Index)
					{
						Cache->Set(Records.rows[Index], Slot, Value);
					}
				}
				for (const auto& [Slot, Value] : Own)
				{
					Invalidate(Env, Model->Fields[Slot].Watchers); // parents' lists may have changed
				}
				MarkDependentsOutOfDate(Env, Model, Slots, Ids, EWhen::After);
			}
			// Follows the path of a related field to the records its value is read from, and writes it there.
			void WriteThrough(const FField& Field, const st_value& Given)
			{
				std::vector<st_id> Targets;
				FModelClass* TargetModel = Model;
				for (uint32_t Index = 0; Index < Records.n; ++Index)
				{
					FCache* At = Cache;
					uint32_t AtRow = Records.rows[Index];
					bool bReached = true;
					for (size_t Step = 0; Step + 1 < Field.Related.size(); ++Step)
					{
						const FField& Link = At->ModelClass->Fields[static_cast<size_t>(At->ModelClass->Find(Field.Related[Step]))];
						const st_value Value = ReadCell(Env, At, AtRow, Link.Slot);
						if (Value.type == ST_NULL)
						{
							bReached = false; // nothing is linked: there is nowhere to write, as in Odoo
							break;
						}
						At = Env->Cache(Env->ModelRegistry->Get(Link.Comodel));
						AtRow = At->Row(Value.u.i);
					}
					if (bReached)
					{
						TargetModel = At->ModelClass;
						if (std::find(Targets.begin(), Targets.end(), At->Ids[AtRow]) == Targets.end())
						{
							Targets.push_back(At->Ids[AtRow]);
						}
					}
				}
				if (!Targets.empty())
				{
					Base::Write(ModelOf(Env, TargetModel->Name).Browse(Targets.data(), static_cast<uint32_t>(Targets.size())), MakeVals(Env, {{Field.Related.back(), Given}}));
				}
			}

			// The records take the value, then the field's inverse method carries it over to what it is worked out from.
			void WriteInversed(const FField& Field, const FVal& Value)
			{
				NoteFollowed(Field);
				for (uint32_t Index = 0; Index < Records.n; ++Index)
				{
					Cache->Set(Records.rows[Index], Field.Slot, Value);
				}
				if (Field.Stored())
				{
					Env->StoreToChange().Update(Model->Table, Ids, FRow{{Field.Column, Value}});
					SettleComputed(Env, Model, Field.Slot, Ids);
				}
				RunMethod(Env, Model, Field.InverseId, Records);
				MarkDependentsOutOfDate(Env, Model, {Field.Slot}, Ids, EWhen::After);
			}

			void Finish()
			{
				if (!Model->Checks.empty())
				{
					RunChecks(Env, Cache, Records, &Written);
				}
				CheckCompanies(Env, Cache, Records, &Written);
				if (Cache->SeenEpoch == Env->SeenEpoch)
				{ // whether the user may read these is asked again: the change may have moved them out of reach
					for (uint32_t Index = 0; Index < Records.n; ++Index)
					{
						Cache->Seen[Records.rows[Index]] = 0;
					}
				}
				if (Model->bAccessTable && (Model->AccessSlots.empty() || std::find_first_of(Written.begin(), Written.end(), Model->AccessSlots.begin(), Model->AccessSlots.end()) != Written.end()))
				{
					Env->AccessWritten();
				}
			}
		};

	} // namespace

	uint8_t STRATA_CALL BaseWrite(st_call* Call, st_vals* RawValues) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			if (!RawValues)
			{
				throw FError("write needs a set of values");
			}
			if (Call->self.n != 0)
			{
				FWriting{Env, CacheOf(Call->self.cache), Call->self, reinterpret_cast<const FValsObj*>(RawValues)}.Run();
			}
			return 1;
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return 0;
	}

	// Deleted records: nothing is left to work out for them, and nobody is told of what changed on them.
	static void ForgetWork(FEnv* Env, const FModelClass* Model, const std::vector<st_id>& Ids)
	{
		for (const uint32_t Slot : Model->ComputedSlots)
		{
			SettleComputed(Env, Model, Slot, Ids);
		}
		for (auto Change = Env->Changes.lower_bound({Model->Abi.index, 0}); Change != Env->Changes.end() && Change->first.first == Model->Abi.index; ++Change)
		{
			for (const st_id Id : Ids)
			{
				Change->second.erase(Id);
			}
		}
	}

	uint8_t STRATA_CALL BaseUnlink(st_call* Call) noexcept
	{
		const FEntry Env = Enter(Call->env);
		FCache* Cache = CacheOf(Call->self.cache);
		FModelClass* Model = Cache->ModelClass;
		const uint32_t ModelNumber = Model->Abi.index;
		const bool bOutermost = Env->Deleting.empty();
		uint32_t Guard = 0;
		// Records already being deleted further up (a cascade that loops back) are left to that call.
		std::vector<st_id> Ids;
		std::vector<uint32_t> Rows;
		for (uint32_t Index = 0; Index < Call->self.n; ++Index)
		{
			const uint32_t Row = Call->self.rows[Index];
			if (!Cache->Gone[Row] && Env->Deleting.insert({ModelNumber, Cache->Ids[Row]}).second)
			{
				Ids.push_back(Cache->Ids[Row]);
				Rows.push_back(Row);
			}
		}
		uint8_t Ok = 1;
		try
		{
			if (!Ids.empty())
			{
				RequireRight(Env, Model, ST_PERM_UNLINK);
				RequireRows(Env, Model, ST_PERM_UNLINK, Ids);
				const bool bUser = !Env->bAsSystem;
				// From here it is the framework's work: what goes with these records, or lets go of
				// them, is not the user's to be refused (in Odoo the database does it).
				const FAsSystem Framework(Env);
				if (Model->bAccessTable)
				{
					Env->AccessWritten();
				}
				IStore& Store = Env->StoreToChange();
				// Records elsewhere that point at these: refuse, delete them too, or clear their link.
				struct FHit
				{
					FModelClass* Owner;
					const FField* Field;
					std::vector<st_id> Ids, Targets = {}; // beside each other: the record that points, and what at
				};
				std::vector<FHit> Hits;
				for (const auto& [Owner, Slot] : Model->Referrers)
				{
					FHit Hit{Owner, &Owner->Fields[Slot], {}};
					// access: none, the framework finds everything that points at the records being deleted
					for (const auto& [Target, Pointing] : Store.Children(Owner->Table, Hit.Field->Column, Ids))
					{
						if (!Env->Deleting.count({Owner->Abi.index, Pointing}))
						{
							Hit.Ids.push_back(Pointing);
							Hit.Targets.push_back(Target);
						}
					}
					if (Hit.Ids.empty())
					{
						continue;
					}
					if (Hit.Field->Ondelete == ST_OD_RESTRICT)
					{
						const size_t Known = bUser ? KnownTo(Env, Owner, Hit.Ids) : Hit.Ids.size();
						throw FError("cannot delete this " + Model->Description + ": " +
						             (Known == 0 ? std::string("it is still in use") : std::to_string(Known) + " " + Owner->Description + (Known == 1 ? " record still refers" : " records still refer") + " to it through '" + Hit.Field->Label + "'"));
					}
					Hits.push_back(std::move(Hit));
				}
				// A delete that reaches other records is all or nothing: if it is refused
				// further down, what was already cleared or deleted comes back.
				if (bOutermost && !Hits.empty())
				{
					Guard = Env->Savepoint();
				}
				for (const FHit& Hit : Hits)
				{
					if (Hit.Field->Ondelete == ST_OD_CASCADE)
					{ // through their own unlink, so overrides and their own rules apply; what belongs to
						// the record (its messages) goes with it, whoever may delete the record
						const FRecordset Theirs = ModelOf(Env, Hit.Owner->Name).Browse(Hit.Ids.data(), static_cast<uint32_t>(Hit.Ids.size()));
						Base::Unlink(Hit.Owner->Through == Hit.Field->Name ? Theirs.Sudo() : Theirs);
						continue;
					}
					MarkDependentsOutOfDate(Env, Hit.Owner, {Hit.Field->Slot}, Hit.Ids, EWhen::After); // while the links are still there to follow
					for (size_t Index = 0; Hit.Field->bFollowed && Index < Hit.Ids.size(); ++Index)
					{
						NoteChange(Env, Hit.Owner, *Hit.Field, Hit.Ids[Index], FVal::From(FValue::Ref(Hit.Targets[Index]).Raw));
					}
					Store.Update(Hit.Owner->Table, Hit.Ids, FRow{{Hit.Field->Column, FVal{}}});
					if (FCache* OwnerCache = Env->Caches[Hit.Owner->Abi.index].get())
					{
						for (st_id Id : Hit.Ids)
						{
							auto FoundEntry = OwnerCache->RowOf.find(Id);
							if (FoundEntry != OwnerCache->RowOf.end())
							{
								OwnerCache->Set(FoundEntry->second, Hit.Field->Slot, FVal{});
							}
						}
					}
					Invalidate(Env, Hit.Field->Watchers);
				}

				if (Model->bReacts)
				{
					std::vector<uint32_t> Slots;
					for (const FField& Field : Model->Fields)
					{
						if (!Field.bInherited)
						{
							Slots.push_back(Field.Slot);
						}
					}
					MarkDependentsOutOfDate(Env, Model, Slots, Ids, EWhen::Gone);
				}
				Store.Remove(Model->Table, Ids);
				if (ModelNumber < Env->There.size()) // untested (< as <=): no model comes after the last
				{
					Env->There[ModelNumber].clear();
				}
				ForgetWork(Env, Model, Ids);
				for (const FRelSpec& RelationTable : Model->RelCleanup)
				{
					Store.RelRemove(RelationTable, Ids, nullptr);
				}
				Invalidate(Env, Model->RelDependents);
				for (const FField& Field : Model->Fields)
				{
					Invalidate(Env, Field.Watchers);
				}
				for (uint32_t Row : Rows)
				{
					Cache->Gone[Row] = 1;
					Cache->RowOf.erase(Cache->Ids[Row]);
				}
			}
			if (Guard)
			{
				const uint32_t Other = Guard;
				Guard = 0;
				Env->SavepointEnd(Other, true);
			}
		}
		catch (const std::exception& Exception)
		{
			if (Guard)
			{
				try
				{
					Env->SavepointEnd(Guard, false);
				}
				catch (const std::exception&)
				{ // the transaction itself is lost; the caller learns the first reason
				}
			}
			Env->Fail(Exception);
			Ok = 0;
		}
		for (st_id Id : Ids)
		{
			Env->Deleting.erase({ModelNumber, Id});
		}
		return Ok;
	}

} // namespace Strata::Core
