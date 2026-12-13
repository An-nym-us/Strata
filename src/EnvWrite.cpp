// The base model's create, write and unlink, with defaults, checks and the commands of to-many fields.
#include "Core.h"

#include "EnvParts.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <random>

namespace Strata::Core
{

	namespace
	{

		using FPassed = std::map<st_name, std::vector<std::pair<st_name, st_value>>>;

		FRecordset ModelOf(FEnv* Env, st_name Name)
		{
			FCache* Pc = Env->Cache(Env->Reg->Get(Name));
			return FRecordset(Env->Raw(), st_rs{&Pc->Abi, nullptr, 0, 0});
		}

		// ---- computed fields ----------------------------------------------------------------
		//
		// A computed field is worked out by a method of its model. When a field it
		// depends on changes, the records affected are found by following the path
		// backwards, and their value is marked out of date. A value that is not stored
		// is then worked out when it is next read; a stored one at the latest before a
		// search or a commit, a whole batch of records at a time.

		std::string NotSettable(const FModelClass* Model, const FField& Field)
		{
			return "'" + Field.Label + "' on " + Model->Description + " is worked out from other fields and cannot be set directly";
		}

		// Refuses an empty value for a required field, except in a form still being filled in.
		void RequireValue(const FEnv* Env, const FModelClass* Model, const FField& Field, const FVal& Value)
		{
			if (Field.Required() && Value.IsNull() && !Env->bDraft)
			{
				throw FError("'" + Field.Label + "' is required on " + Model->Description);
			}
		}

		// Whether nothing the database checks can refuse this value in this field: it may then wait
		// and go out with others, and no error is put off to a later line. What can be refused: a link
		// to a record that may be gone, and a text too long for the field's index (a third of a page).
		bool IsCertain(const FEnv* Env, const FField& Field, const FVal& Value)
		{
			constexpr size_t LongestIndexed = 2000;
			return Value.IsNull() || (Field.Type == ST_F_MANY2ONE ? Env->IsThere(Field.Co, Value.IntValue) : !Field.bIndex || Value.StringValue.size() <= LongestIndexed);
		}

		// A list of changes to the records of a to-many field, applied in order: Odoo's commands.
		void ApplyCommands(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Value)
		{
			const std::string Where = "field '" + Cache->Cls->NameS + "." + NameToText(Field.Name) + "'";
			if (!Field.Co)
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

		// An amount of money is kept to the decimals of its currency.
		void RoundMoney(FEnv* Env, st_id Currency, FVal& Amount)
		{
			static const st_name ModelName = MakePermanentName("res.currency"), PlacesName = MakePermanentName("decimal_places");
			FModelClass* Currencies = Env->Reg->Get(ModelName);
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

		// Runs the methods that check records; `Slots` are the fields written, or null for a new record.
		void RunChecks(FEnv* Env, FCache* Cache, st_rs Records, const std::vector<uint32_t>* Slots)
		{
			FModelClass* Model = Cache->Cls;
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
				st_call Call{Env->Raw(), Records, &Model->Chains[Check.Method], 0, Check.Method};
				reinterpret_cast<Detail::TRawFn<void>>(Model->ChainFns[Check.Method][0])(&Call);
				if (Env->Abi.error)
				{
					Env->Rethrow();
				}
			}
		}

		// An id for a record that only lives until a form's question is answered. It comes from far
		// above anything a table hands out (2^62 and up), and at random, so that two people working
		// on the same kind of form never wait for each other's number.
		st_id DraftId()
		{
			static thread_local std::mt19937_64 Random{std::random_device{}()};
			return (static_cast<st_id>(1) << 62) | static_cast<st_id>(Random() >> 3);
		}

		// What create_uid and write_uid get: the environment's user, the real one also under sudo
		// (Odoo). Empty while base makes its first records, before there is any user (uid 0).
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

		// What a field of a new record starts with: the value given; else what default_get said, for
		// a model that overrides it (`Decided`); else the context's default, the field's own
		// default method, or the default declared with the field.
		FVal StartValue(FEnv* Env, FCache* Cache, const FField& Field, const st_value* Given, const FValsObj* Decided)
		{
			FModelClass* Model = Cache->Cls;
			if (Given)
			{
				return Checked(Model, Field, *Given);
			}
			if (Decided)
			{
				FVal Value;
				for (const auto& [Key, Said] : Decided->Items)
				{
					if (Key == Field.Name)
					{
						Value = Checked(Model, Field, Said);
					}
				}
				return Value;
			}
			if (const FVal* FromContext = Env->Context.empty() ? nullptr : ContextDefault(Env, Model, Field))
			{
				return Checked(Model, Field, FromContext->View());
			}
			if (!Field.DefaultMethodId)
			{
				return Model->Defaults[Field.Slot];
			}
			// a method gives the default; it is called on the model, with no records
			st_call Ask{Env->Raw(), st_rs{&Cache->Abi, nullptr, 0, 0}, &Model->Chains[Field.DefaultMethodId], 0, Field.DefaultMethodId};
			st_value Said{};
			if (!Model->ChainThunks[Field.DefaultMethodId][0](Model->ChainFns[Field.DefaultMethodId][0], &Ask, nullptr, 0, &Said))
			{
				Env->Rethrow();
			}
			return Checked(Model, Field, Said);
		}

	} // namespace

	FVals MakeVals(FEnv* Env, const std::vector<std::pair<st_name, st_value>>& Items)
	{
		FVals Vals(GApi->vals_new(Env->Raw()));
		for (const auto& Kv : Items)
		{
			GApi->vals_set(Vals.Raw(), Kv.first, Kv.second);
		}
		return Vals;
	}

	FVal Checked(const FModelClass* Model, const FField& Field, const st_value& Raw)
	{
		FVal Value;
		std::string Err;
		if (!Coerce(Field, FVal::From(Raw), Value, Err))
		{
			throw FError("field '" + Model->NameS + "." + NameToText(Field.Name) + "' " + Err);
		}
		if (Value.Type == ST_STR && (Value.StringValue.find('\0') != std::string::npos || !IsUtf8(Value.StringValue)))
		{ // neither can be kept by PostgreSQL, nor sent to a client
			throw FError("field '" + Model->NameS + "." + NameToText(Field.Name) + "' takes UTF-8 text without zero bytes");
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
			throw FError("field '" + Cache->Cls->NameS + "." + NameToText(Field.Name) + "' expects a list of record ids");
		}
		const uint32_t Given = Value.type == ST_NULL ? uint32_t(ST_IDS) : Value.type; // null clears the list
		const uint32_t Op = bNew && Given == ST_IDS && Field.Type == ST_F_MANY2MANY ? uint32_t(ST_IDS_ADD) : Given;
		const st_id Id = Cache->Ids[Row];

		if (Field.Type == ST_F_MANY2MANY)
		{
			const FRelSpec Rel{Field.RelTable, Field.RelCol1, Field.RelCol2};
			IStore& Store = Env->Store();
			Touched(Env, Cache->Cls, {Field.Slot}, {Id}, EWhen::Before);
			if (Op == ST_IDS)
			{
				if (Narrowed(Env, Field.Co)) // untested (always so): of a model without rules, and without archived records, everything is shown: asked for nothing
				{                            // a new list replaces what its writer could see: links to hidden and archived records stay (Odoo)
					// access: read to keep, never shown: the hidden links go back as they were
					std::vector<st_id> Linked;
					for (const auto& [Mine, Other] : Store.RelRead(Rel, {Id}))
					{
						Linked.push_back(Other);
					}
					const std::vector<st_id> Seen = ShownOf(Env, Field.Co, Linked);
					for (const st_id Other : Linked)
					{
						if (std::find(Seen.begin(), Seen.end(), Other) == Seen.end() && std::find(Ids.begin(), Ids.end(), Other) == Ids.end())
						{
							Ids.push_back(Other);
						}
					}
				}
				Store.RelRemove(Rel, {Id}, nullptr);
			}
			if (Op == ST_IDS || Op == ST_IDS_ADD)
			{
				const bool bCertain = Env->IsThere(Cache->Cls, Id) && std::all_of(Ids.begin(), Ids.end(), [&](st_id Other)
				{ return Env->IsThere(Field.Co, Other); });
				Store.RelAdd(Rel, Id, Ids, bCertain);
				for (const st_id Other : Ids)
				{
					if (!Env->CreatedInBatch) // untested: noted or not, only the speed differs; in a batch it is not known yet
					{
						Env->NoteThere(Field.Co, Other); // untested: only faster, as NoteThere() says
					}
				}
			}
			else
			{
				Store.RelRemove(Rel, {Id}, &Ids);
			}
			Cache->States[Field.Slot][Row] = 0;
			Invalidate(Env, Field.Mirrors);
			Touched(Env, Cache->Cls, {Field.Slot}, {Id}, EWhen::After);
			return;
		}

		// One2many: the links are the children's many2one, so they are changed by
		// writing that field, through the children's own write chain.
		std::vector<st_id> Add, Drop;
		if (Op == ST_IDS_ADD)
		{
			Add = Ids;
		}
		else if (Op == ST_IDS_REMOVE)
		{
			Drop = Ids;
		}
		else
		{
			st_value Now{};
			if (!CellGet(Env, Cache, Row, Field.Slot, &Now))
			{
				Env->Rethrow();
			}
			std::vector<st_id> Current(Now.u.ids, Now.u.ids + (Now.type == ST_IDS ? Now.len : 0));
			if (Narrowed(Env, Field.Co)) // untested (always so): of a model without rules, and without archived records, everything is shown: asked for nothing
			{                            // as for a many2many: the lines the writer is not shown are not dropped
				Current = ShownOf(Env, Field.Co, Current);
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
		FRecordset Children = ModelOf(Env, Field.Co->Name);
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
			if (!Env->bSu && Env->Ctx(Key))
			{
				return UserCompany(Env, Plan);
			}
			if (!Env->Ctx(Key) && (Plan.Company || !Env->Working.empty()))
			{
				return UserCompany(Env, Plan); // the first of those they are working in, or their own
			}
		}
		if (const FVal* Set = Env->Ctx(Key))
		{
			return Set->Type == ST_INT || Set->Type == ST_REF ? Set->IntValue : 0;
		}
		if (!Env->DefaultCompany)
		{
			WriteComputed(Env);
			if (FModelClass* Companies = Env->Reg->Get(ModelName))
			{
				FStoreTerm Active;
				Active.Column = "active";
				Active.Op = ST_EQ;
				Active.Value.Type = ST_BOOL;
				Active.Value.IntValue = 1;
				FStorePage Page;
				Page.Order = {{"sequence", false}, {"id", false}};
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
	[[noreturn]] void Explain(const FModelClass* Model, const std::exception& Problem)
	{
		const std::string What = Problem.what();
		for (const FModelClass::FRule& Rule : Model->Rules)
		{
			if (What.find('"' + Rule.Store.Name + '"') != std::string::npos)
			{
				throw FError(Rule.Message);
			}
		}
		if (Detail::IsFault(&Problem))
		{
			throw FFault(What);
		}
		throw FError(What);
	}

	st_rs STRATA_CALL BaseCreate(st_call* Call, st_vals* Rv) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			FCache* Cache = C(Call->self.cache);
			FModelClass* Model = Cache->Cls;
			if (Model->bAbstract)
			{
				throw FError("model '" + Model->NameS + "' is abstract and cannot hold records");
			}
			if (!Rv)
			{
				throw FError("create needs a set of values");
			}
			auto* Vals = reinterpret_cast<FValsObj*>(Rv);
			RequireRight(Env, Model, ST_PERM_CREATE);
			// Under record rules the new record is checked once it is stored (a rule may read
			// anything of it), and taken back if it is not the user's to make. A form being
			// filled in is not checked: nothing of it is kept.
			// speed: under rules each single create costs a savepoint, its release and a query;
			// CreateMany pays once for the whole batch. Rules that read only the new record's own
			// columns could be judged from the values, with no query at all.
			const bool bRuled = !Env->bDraft && Ruled(Env, Model, ST_PERM_CREATE);
			FUndo Undo(Env, bRuled && !Env->CreatedInBatch);

			std::vector<const st_value*> Own(Model->Fields.size(), nullptr);
			std::vector<std::pair<st_name, st_value>> Afterwards;
			FPassed Passed; // values that belong to a parent model
			for (const auto& Kv : Vals->Items)
			{
				int Fi = Model->Find(Kv.first);
				if (Fi < 0)
				{
					throw FError("model '" + Model->NameS + "' has no field '" + NameToText(Kv.first) + "'");
				}
				const FField& Field = Model->Fields[static_cast<size_t>(Fi)];
				if (Model->IsLogField(Fi))
				{
					continue; // kept by the base model itself; what a caller gives is ignored, as in Odoo
				}
				if (Field.bInherited)
				{
					Passed[Field.ParentModel].push_back(Kv);
				}
				else if (Field.Computed())
				{
					if (!Field.bWriteThrough && !Field.InverseId)
					{
						throw FError(NotSettable(Model, Field));
					}
					Afterwards.push_back(Kv); // set once the record exists
				}
				else
				{
					Own[static_cast<size_t>(Fi)] = &Kv.second;
				}
			}

			std::vector<FVal> Row(Model->Fields.size());
			std::vector<uint8_t> FromParent(Model->Fields.size(), 0);
			for (const auto& [Parent, Link] : Model->Delegates)
			{
				const int Li = Model->Find(Link);
				if (!Own[static_cast<size_t>(Li)] || Own[static_cast<size_t>(Li)]->type == ST_NULL)
				{
					FromParent[static_cast<size_t>(Li)] = 1; // filled in below, with a new parent record
				}
			}
			// A model that overrides default_get decides the defaults itself.
			const FValsObj* Decided = nullptr;
			if (Base::DefaultGet.Id < Model->Chains.size() && Model->Chains[Base::DefaultGet.Id].len > 1)
			{
				Decided = reinterpret_cast<const FValsObj*>(Base::DefaultGet(FRecordset(Env->Raw(), st_rs{&Cache->Abi, nullptr, 0, 0})).Raw());
			}
			// This record's own values are checked first, so a mistake in them stops the create before anything is stored.
			for (const FField& Field : Model->Fields)
			{
				if (Field.bInherited || IsMany(Field.Type) || FromParent[Field.Slot] || Field.Computed())
				{
					continue;
				}
				FVal Value = StartValue(Env, Cache, Field, Own[Field.Slot], Decided);
				RequireValue(Env, Model, Field, Value);
				Row[Field.Slot] = std::move(Value);
			}
			for (const uint32_t Slot : Model->MonetarySlots)
			{
				const int Currency = Model->Find(Model->Fields[Slot].CurrencyName);
				RoundMoney(Env, Row[static_cast<size_t>(Currency)].IntValue, Row[Slot]);
			}
			for (const auto& [Parent, Link] : Model->Delegates)
			{
				int Li = Model->Find(Link);
				FRecordset Pmodel = ModelOf(Env, Parent);
				const bool bGiven = !FromParent[static_cast<size_t>(Li)];
				if (!bGiven)
				{ // create the parent record through its own chain
					FRecordset Created = Base::Create(Pmodel, MakeVals(Env, Passed[Parent]));
					Row[static_cast<size_t>(Li)].Type = ST_REF;
					Row[static_cast<size_t>(Li)].IntValue = Created.Id();
				}
				else if (!Passed[Parent].empty())
				{
					Base::Write(Pmodel.Browse({Own[static_cast<size_t>(Li)]->u.i}), MakeVals(Env, Passed[Parent]));
				}
			}

			IStore& Store = Env->Store();
			for (const int Slot : {Model->CreateDateSlot, Model->WriteDateSlot})
			{
				if (Slot >= 0)
				{
					Row[static_cast<size_t>(Slot)].Type = ST_DATETIME;
					Row[static_cast<size_t>(Slot)].IntValue = Env->TxNow;
				}
			}
			for (const int Slot : {Model->CreateUidSlot, Model->WriteUidSlot})
			{
				if (Slot >= 0)
				{
					Row[static_cast<size_t>(Slot)] = ActingUser(Env);
				}
			}
			FRow Stored;
			IStore::FInsertHint Hint;
			Hint.bCertain = Model->Rules.empty(); // untested (left out): then every record goes out by itself, only slower
			for (const FField& Field : Model->Fields)
			{
				if (!Field.bInherited && !IsMany(Field.Type) && Field.Stored())
				{
					const FVal& Value = Row[Field.Slot];
					Stored.emplace_back(Field.Column, Value);
					if (!Model->IsLogField(static_cast<int>(Field.Slot))) // untested (always so): the row then goes out by itself, only slower
					{
						Hint.bCertain = Hint.bCertain && IsCertain(Env, Field, Value); // untested (never so): the row then goes out by itself, only slower
						if (Field.Type == ST_F_MANY2ONE && !Value.IsNull())            // untested (without "!Value.IsNull()"): a table too many to send first
						{
							Hint.Links.push_back(Field.Co->Table);
						}
					}
				}
			}

			st_id Id = 0;
			try
			{
				if (Env->bDraft)
				{ // taken back when the form's question is answered: the table's numbering is not touched
					Id = DraftId();
					Store.InsertAt(Model->Table, Id, Stored);
				}
				else
				{
					Id = Store.Insert(Model->Table, Stored, Hint);
					if (!Env->CreatedInBatch)      // untested: noted or not, only the speed differs; in a batch it is not known yet
					{                              // the database took it, with every link it has; in a batch that is known at its end only
						Env->NoteThere(Model, Id); // untested: only faster, as NoteThere() says
						for (const FField& Field : Model->Fields)
						{
							if (!Hint.bCertain && Field.Type == ST_F_MANY2ONE && !Field.bInherited && Field.Stored() && !Row[Field.Slot].IsNull() && !Model->IsLogField(static_cast<int>(Field.Slot))) // untested: only faster, as NoteThere() says
							{
								Env->NoteThere(Field.Co, Row[Field.Slot].IntValue); // untested: as above
							}
						}
					}
				}
			}
			catch (const std::exception& Problem)
			{
				Explain(Model, Problem);
			}
			uint32_t RowIndex = Cache->AddRow(Id);
			std::vector<uint32_t> Given; // the fields that now have a value
			for (const FField& Field : Model->Fields)
			{
				if (Field.bInherited)
				{
					continue;
				}
				if (Field.Computed())
				{ // worked out when it is first needed
					if (Field.Stored())
					{
						Env->Todo[{Model->Abi.index, Field.Slot}].insert(Id);
						Invalidate(Env, Field.Watchers);
					}
					continue;
				}
				Given.push_back(Field.Slot);
				if (IsMany(Field.Type))
				{
					SetList(Cache, RowIndex, Field.Slot, {}); // a new record has no links yet
				}
				else
				{
					Cache->Set(RowIndex, Field.Slot, Row[Field.Slot]);
				}
				if (!Field.Watchers.empty())
				{
					Invalidate(Env, Field.Watchers); // it may now belong to a parent's list
				}
			}
			for (const FField& Field : Model->Fields)
			{
				if (Field.bInherited || !IsMany(Field.Type) || Field.Computed())
				{
					continue;
				}
				// What was given, or else what the model's own default_get says (a context holds no lists).
				st_value Links{};
				if (Own[Field.Slot])
				{
					Links = *Own[Field.Slot];
				}
				else if (Decided)
				{
					for (const auto& [Key, Value] : Decided->Items)
					{
						if (Key == Field.Name)
						{
							Links = Value;
						}
					}
				}
				if (Links.type != ST_NULL)
				{
					WriteMany(Env, Cache, RowIndex, Field, Links, true);
				}
			}
			Touched(Env, Model, Given, {Id}, EWhen::After);
			if (!Afterwards.empty())
			{
				Base::Write(FRecordset(Env->Raw(), Env->Rows(Cache, {RowIndex})), MakeVals(Env, Afterwards));
			}
			if (!Model->Checks.empty())
			{
				RunChecks(Env, Cache, Env->Rows(Cache, {RowIndex}), nullptr);
			}
			CheckCompanies(Env, Cache, Env->Rows(Cache, {RowIndex}), nullptr);
			if (bRuled)
			{
				if (Env->CreatedInBatch)
				{ // a batch checks everything it made at its end, with one query
					(*Env->CreatedInBatch)[Model].push_back(Id);
				}
				else
				{
					RequireRows(Env, Model, ST_PERM_CREATE, {Id});
				}
			}
			Undo.Keep();
			if (Model->bAccessTable)
			{
				Env->AccessWritten();
			}
			return Env->Rows(Cache, {RowIndex});
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return st_rs{};
	}

	uint8_t STRATA_CALL BaseWrite(st_call* Call, st_vals* Rv) noexcept
	{
		const FEntry Env = Enter(Call->env);
		try
		{
			FCache* Cache = C(Call->self.cache);
			FModelClass* Model = Cache->Cls;
			if (!Rv)
			{
				throw FError("write needs a set of values");
			}
			if (Call->self.n == 0)
			{
				return 1;
			}
			auto* Vals = reinterpret_cast<FValsObj*>(Rv);
			RequireRight(Env, Model, ST_PERM_WRITE);
			if (const FField* Link = Env->bSu ? nullptr : Model->ThroughLink())
			{ // what belongs to a record is moved to another one only by who may change that one too
				for (const auto& [Name, Value] : Vals->Items)
				{
					if (Name == Link->Name && Value.type == ST_REF + 0u) // untested (without "Value.type == ST_REF + 0u"): a link to nothing is refused either way: the field is required
					{
						RequireRows(Env, Link->Co, ST_PERM_WRITE, {Value.u.i}); // the right to the model is the one asked for above
					}
				}
			}
			// Under record rules the records are checked before the change, as in Odoo, and not
			// after it (the owner's decision, 2026-12-11): a user may change a record into one
			// they could not have changed, and it is out of their reach from then on.
			if (!Env->bDraft && Ruled(Env, Model, ST_PERM_WRITE))
			{
				std::vector<st_id> Changing;
				for (uint32_t Index = 0; Index < Call->self.n; ++Index)
				{
					Changing.push_back(Cache->Ids[Call->self.rows[Index]]);
				}
				RequireRows(Env, Model, ST_PERM_WRITE, Changing);
			}

			FRow Stored;
			std::vector<std::pair<uint32_t, FVal>> Own;
			std::vector<std::pair<uint32_t, st_value>> Many;
			std::vector<std::pair<uint32_t, FVal>> Inversed;    // computed fields that take a value through their inverse method
			std::vector<std::pair<uint32_t, st_value>> Through; // related fields whose value goes to the record it is read from
			std::vector<uint32_t> Written;                      // every field named
			FPassed Passed;
			for (const auto& Kv : Vals->Items)
			{
				int Fi = Model->Find(Kv.first);
				if (Fi < 0)
				{
					throw FError("model '" + Model->NameS + "' has no field '" + NameToText(Kv.first) + "'");
				}
				const FField& Field = Model->Fields[static_cast<size_t>(Fi)];
				if (Model->IsLogField(Fi))
				{
					continue;
				}
				Written.push_back(static_cast<uint32_t>(Fi));
				if (Field.bInherited)
				{
					Passed[Field.ParentModel].push_back(Kv);
					continue;
				}
				if (Field.Computed())
				{
					if (!Field.bWriteThrough && !Field.InverseId)
					{
						throw FError(NotSettable(Model, Field));
					}
					FVal Value = Checked(Model, Field, Kv.second);
					RequireValue(Env, Model, Field, Value);
					if (Field.bWriteThrough)
					{
						Through.emplace_back(Field.Slot, Kv.second);
					}
					else
					{
						Inversed.emplace_back(Field.Slot, std::move(Value));
					}
					continue;
				}
				if (IsMany(Field.Type))
				{
					Many.emplace_back(Field.Slot, Kv.second);
					continue;
				}
				FVal Value = Checked(Model, Field, Kv.second);
				RequireValue(Env, Model, Field, Value);
				if (Field.Stored())
				{
					Stored.emplace_back(Field.Column, Value);
				}
				Own.emplace_back(Field.Slot, std::move(Value));
			}

			for (auto& [Slot, Value] : Own)
			{ // money is kept to the decimals of its currency: the one being written, or the one the record has
				const FField& Field = Model->Fields[Slot];
				if (Field.Type != ST_F_MONETARY || Value.IsNull())
				{
					continue;
				}
				const int Currency = Model->Find(Field.CurrencyName);
				if (Currency < 0)
				{
					continue;
				}
				st_id Which = 0;
				bool bGiven = false;
				for (const auto& [OtherSlot, OtherValue] : Own)
				{
					if (static_cast<int>(OtherSlot) == Currency)
					{
						bGiven = true;
						Which = OtherValue.Type == ST_REF ? OtherValue.IntValue : 0;
					}
				}
				if (!bGiven)
				{
					st_value Has{};
					if (!CellGet(Env, Cache, Call->self.rows[0], static_cast<uint32_t>(Currency), &Has))
					{
						return 0;
					}
					Which = Has.type == ST_REF ? Has.u.i : 0;
				}
				RoundMoney(Env, Which, Value);
				for (auto& [Column, Kept] : Stored)
				{
					if (Column == Field.Column)
					{
						Kept = Value;
					}
				}
			}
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

			for (const auto& [Parent, Items] : Passed)
			{ // forward to the linked parent records
				st_name Link = 0;
				for (const auto& Delegate : Model->Delegates)
				{
					if (Delegate.first == Parent)
					{
						Link = Delegate.second;
					}
				}
				std::vector<st_id> Pids;
				for (uint32_t Index = 0; Index < Call->self.n; ++Index)
				{
					st_value Fk{};
					if (!CellGet(Env, Cache, Call->self.rows[Index], static_cast<uint32_t>(Model->Find(Link)), &Fk))
					{
						return 0;
					}
					if (Fk.type != ST_NULL && std::find(Pids.begin(), Pids.end(), Fk.u.i) == Pids.end())
					{
						Pids.push_back(Fk.u.i);
					}
				}
				FRecordset Precs = ModelOf(Env, Parent).Browse(Pids.data(), static_cast<uint32_t>(Pids.size()));
				Base::Write(Precs, MakeVals(Env, Items));
			}

			if (!Own.empty())
			{
				std::vector<st_id> Ids;
				for (uint32_t Index = 0; Index < Call->self.n; ++Index)
				{
					Ids.push_back(Cache->Ids[Call->self.rows[Index]]);
				}
				std::vector<uint32_t> Slots;
				if (Model->bReacts)
				{
					for (const auto& [Slot, Value] : Own)
					{
						Slots.push_back(Slot);
					}
				}
				Touched(Env, Model, Slots, Ids, EWhen::Before);
				if (!Stored.empty())
				{
					// A write to one record, of plain values that no rule of the database has
					// to see at once, waits: a loop that changes a million records one by one
					// then sends them a batch to a statement, as computed values go.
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
						bLater = bLater && (static_cast<int>(Slot) == Model->WriteUidSlot || IsCertain(Env, Field, Value)); // untested (never so; without "static_cast<int>(Slot) == Model->WriteUidSlot"): the change then goes out by itself, only slower
						Later.emplace_back(Slot, &Value);
					}
					if (bLater)
					{
						Env->Store(); // the transaction is open from here
						for (const auto& [Slot, Value] : Later)
						{
							Env->Computed.push_back(FEnv::FComputed{Model->Abi.index, Slot, Ids[0], *Value});
						}
						if (Env->Computed.size() >= 100000)
						{
							WriteComputed(Env);
						}
					}
					else
					{
						try
						{
							WriteComputed(Env); // what waits goes first, so the order of changes holds
							Env->Store().Update(Model->Table, Ids, Stored);
						}
						catch (const std::exception& Problem)
						{
							Explain(Model, Problem);
						}
					}
				}
				for (uint32_t Index = 0; Index < Call->self.n; ++Index)
				{
					for (const auto& [Slot, Value] : Own)
					{
						Cache->Set(Call->self.rows[Index], Slot, Value);
					}
				}
				for (const auto& [Slot, Value] : Own)
				{
					Invalidate(Env, Model->Fields[Slot].Watchers); // parents' lists may have changed
				}
				Touched(Env, Model, Slots, Ids, EWhen::After);
			}
			for (uint32_t Index = 0; Index < Call->self.n; ++Index)
			{
				for (const auto& [Slot, Value] : Many)
				{
					WriteMany(Env, Cache, Call->self.rows[Index], Model->Fields[Slot], Value);
				}
			}
			for (const auto& [Slot, Raw] : Through)
			{ // follow the path to the records the value is read from, and write it there
				const FField& Field = Model->Fields[Slot];
				std::vector<st_id> Targets;
				FModelClass* TargetModel = Model;
				for (uint32_t Index = 0; Index < Call->self.n; ++Index)
				{
					FCache* At = Cache;
					uint32_t AtRow = Call->self.rows[Index];
					bool bReached = true;
					for (size_t Step = 0; Step + 1 < Field.Related.size(); ++Step)
					{
						const FField& Link = At->Cls->Fields[static_cast<size_t>(At->Cls->Find(Field.Related[Step]))];
						st_value Value{};
						if (!CellGet(Env, At, AtRow, Link.Slot, &Value))
						{
							return 0;
						}
						if (Value.type == ST_NULL)
						{
							bReached = false; // nothing is linked: there is nowhere to write, as in Odoo
							break;
						}
						At = Env->Cache(Env->Reg->Get(Link.Comodel));
						AtRow = At->Row(Value.u.i);
					}
					if (bReached)
					{
						TargetModel = At->Cls;
						if (std::find(Targets.begin(), Targets.end(), At->Ids[AtRow]) == Targets.end())
						{
							Targets.push_back(At->Ids[AtRow]);
						}
					}
				}
				if (!Targets.empty())
				{
					Base::Write(ModelOf(Env, TargetModel->Name).Browse(Targets.data(), static_cast<uint32_t>(Targets.size())), MakeVals(Env, {{Field.Related.back(), Raw}}));
				}
			}
			for (auto& [Slot, Value] : Inversed)
			{ // the records take the value, then the method carries it over to what it is worked out from
				const FField& Field = Model->Fields[Slot];
				std::vector<st_id> Ids;
				for (uint32_t Index = 0; Index < Call->self.n; ++Index)
				{
					Cache->Set(Call->self.rows[Index], Slot, Value);
					Ids.push_back(Cache->Ids[Call->self.rows[Index]]);
				}
				if (Field.Stored())
				{
					Env->Store().Update(Model->Table, Ids, FRow{{Field.Column, Value}});
					auto Waiting = Env->Todo.find({Model->Abi.index, Slot});
					if (Waiting != Env->Todo.end())
					{
						for (st_id Id : Ids)
						{
							Waiting->second.erase(Id);
						}
					}
				}
				st_call Carry{Env->Raw(), Call->self, &Model->Chains[Field.InverseId], 0, Field.InverseId};
				reinterpret_cast<Detail::TRawFn<void>>(Model->ChainFns[Field.InverseId][0])(&Carry);
				if (Env->Abi.error)
				{
					return 0;
				}
				Touched(Env, Model, {Slot}, Ids, EWhen::After);
			}
			if (!Model->Checks.empty())
			{
				RunChecks(Env, Cache, Call->self, &Written);
			}
			CheckCompanies(Env, Cache, Call->self, &Written);
			if (Cache->SeenEpoch == Env->SeenEpoch)
			{ // whether the user may read these is asked again: the change may have moved them out of reach
				for (uint32_t Index = 0; Index < Call->self.n; ++Index)
				{
					Cache->Seen[Call->self.rows[Index]] = 0;
				}
			}
			if (Model->bAccessTable && (Model->AccessSlots.empty() || std::find_first_of(Written.begin(), Written.end(), Model->AccessSlots.begin(), Model->AccessSlots.end()) != Written.end()))
			{
				Env->AccessWritten();
			}
			return 1;
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
		}
		return 0;
	}

	uint8_t STRATA_CALL BaseUnlink(st_call* Call) noexcept
	{
		const FEntry Env = Enter(Call->env);
		FCache* Cache = C(Call->self.cache);
		FModelClass* Model = Cache->Cls;
		const uint32_t Mi = Model->Abi.index;
		const bool bOutermost = Env->Deleting.empty();
		uint32_t Guard = 0;
		// Records already being deleted further up (a cascade that loops back) are left to that call.
		std::vector<st_id> Ids;
		std::vector<uint32_t> Rows;
		for (uint32_t Index = 0; Index < Call->self.n; ++Index)
		{
			const uint32_t Row = Call->self.rows[Index];
			if (!Cache->Gone[Row] && Env->Deleting.insert({Mi, Cache->Ids[Row]}).second)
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
				const bool bUser = !Env->bSu;
				// From here it is the framework's work: what goes with these records, or lets go of
				// them, is not the user's to be refused (in Odoo the database does it).
				const FAsSystem Framework(Env);
				if (Model->bAccessTable)
				{
					Env->AccessWritten();
				}
				IStore& Store = Env->Store();
				// Records elsewhere that point at these: refuse, delete them too, or clear their link.
				struct FHit
				{
					FModelClass* Owner;
					const FField* Field;
					std::vector<st_id> Ids;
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
					Touched(Env, Hit.Owner, {Hit.Field->Slot}, Hit.Ids, EWhen::After); // while the links are still there to follow
					Store.Update(Hit.Owner->Table, Hit.Ids, FRow{{Hit.Field->Column, FVal{}}});
					if (FCache* Oc = Env->Caches[Hit.Owner->Abi.index].get())
					{
						for (st_id Id : Hit.Ids)
						{
							auto It = Oc->RowOf.find(Id);
							if (It != Oc->RowOf.end())
							{
								Oc->Set(It->second, Hit.Field->Slot, FVal{});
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
					Touched(Env, Model, Slots, Ids, EWhen::Gone);
				}
				Store.Remove(Model->Table, Ids);
				if (Mi < Env->There.size()) // untested (< as <=): no model comes after the last
				{
					Env->There[Mi].clear();
				}
				for (uint32_t Slot : Model->ComputedSlots)
				{ // nothing is left to work out for them
					auto It = Env->Todo.find({Mi, Slot});
					if (It != Env->Todo.end())
					{
						for (st_id Id : Ids)
						{
							It->second.erase(Id);
						}
					}
				}
				for (const FRelSpec& Rel : Model->RelCleanup)
				{
					Store.RelRemove(Rel, Ids, nullptr);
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
			Env->Deleting.erase({Mi, Id});
		}
		return Ok;
	}

} // namespace Strata::Core
