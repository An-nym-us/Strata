// Reading: loading fields into the cache, record rules on what is read, computed values on demand.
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

	// Computed fields: works out one value, or the whole column. False with the environment's error set.
	static bool ComputeCell(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot);

	static bool ComputeColumn(FEnv* Env, FCache* Cache, uint32_t Slot);

	// A read of one row brings its neighbours along, but not a whole table: this many rows at most.
	constexpr size_t PrefetchRows = 50000;

	// The Seen marks of a cache hold for one state of the user's access: after a change they start again.
	static void SyncSeen(FEnv* Env, FCache* Cache)
	{
		if (Cache->SeenEpoch != Env->SeenEpoch)
		{
			std::fill(Cache->Seen.begin(), Cache->Seen.end(), uint8_t(0));
			Cache->SeenEpoch = Env->SeenEpoch;
		}
	}

	// For a user whose reading of the model the record rules narrow: drops the rows they may not
	// read. Rows not asked about yet are settled with one query; a record that does not exist is
	// out of reach like a hidden one. Stored values that are out of date are settled first (Flush).
	static void KeepReadable(FEnv* Env, FCache* Cache, std::vector<uint32_t>& Rows)
	{
		std::vector<FStoreTerm> Terms = RuleTerms(Env, Cache->Cls, ST_PERM_READ);
		SyncSeen(Env, Cache);
		FStoreTerm Among;
		Among.Column = "id";
		Among.Op = ST_IN;
		for (const uint32_t Row : Rows)
		{
			if (Cache->Seen[Row] == 0)
			{
				Among.Ids.push_back(Cache->Ids[Row]);
				Cache->Seen[Row] = 2;
			}
		}
		if (!Among.Ids.empty())
		{
			Terms.push_back(std::move(Among));
			// speed: a query of its own before the read that follows it. The rules could go into
			// that read (SearchRead) so that a load under rules is one query, not two.
			// access: this is the check: the read rules, asked of storage for exactly these records
			for (const st_id Id : Env->Store().Search(Cache->Cls->Table, Terms, FStorePage{}))
			{
				Cache->Seen[Cache->Row(Id)] = 1;
			}
		}
		Rows.erase(std::remove_if(Rows.begin(), Rows.end(), [Cache](uint32_t Row)
		{ return Cache->Seen[Row] != 1; }),
		           Rows.end());
	}

	// Records a search under the rules found are known to be readable: reading them asks nothing more.
	void MarkSeen(FEnv* Env, FCache* Cache, const st_rs& Records)
	{
		if (!Ruled(Env, Cache->Cls, ST_PERM_READ))
		{
			return;
		}
		SyncSeen(Env, Cache);
		for (uint32_t Index = 0; Index < Records.n; ++Index)
		{
			Cache->Seen[Records.rows[Index]] = 1;
		}
	}

	// Whether a checked user may read this one record: the model right, then the rules. False
	// with the refusal left pending.
	static bool MayRead(FEnv* Env, FCache* Cache, uint32_t Row)
	{
		try
		{
			RequireRight(Env, Cache->Cls, ST_PERM_READ);
			if (!Ruled(Env, Cache->Cls, ST_PERM_READ))
			{
				return true;
			}
			Flush(Env);
			std::vector<uint32_t> Rows{Row};
			KeepReadable(Env, Cache, Rows);
			if (Rows.empty())
			{
				throw FAccessError(OutOfReach(Cache->Cls, ST_PERM_READ, {Cache->Ids[Row]}));
			}
			return true;
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
			return false;
		}
	}

	void RequireReadable(FEnv* Env, FCache* Cache, const st_rs& Records)
	{
		if (Env->bSu || !Records.n)
		{
			return;
		}
		RequireRight(Env, Cache->Cls, ST_PERM_READ);
		if (!Ruled(Env, Cache->Cls, ST_PERM_READ))
		{
			return;
		}
		Flush(Env);
		std::vector<uint32_t> Rows(Records.rows, Records.rows + Records.n);
		KeepReadable(Env, Cache, Rows);
		std::vector<st_id> Hidden;
		for (uint32_t Index = 0; Index < Records.n; ++Index)
		{
			if (Cache->Seen[Records.rows[Index]] != 1)
			{
				Hidden.push_back(Cache->Ids[Records.rows[Index]]);
			}
		}
		if (!Hidden.empty())
		{
			throw FAccessError(OutOfReach(Cache->Cls, ST_PERM_READ, Hidden));
		}
	}

	std::string NoSuchField(const FModelClass* Model, std::string_view Field)
	{
		return "model '" + Model->NameS + "' has no field '" + std::string(Field) + "'";
	}

	void RequireShown(FEnv* Env, const FModelClass* Model, const FField& Field, const char* Tail)
	{
		if (!FieldShown(Env, Model, Field))
		{
			throw FError(NoSuchField(Model, NameToText(Field.Name)) + Tail);
		}
	}

	const FVal* ContextDefault(FEnv* Env, const FModelClass* Model, const FField& Field)
	{
		for (size_t At = Env->Context.size(); At-- > 0;)
		{
			for (const auto& [Name, Value] : Env->Context[At])
			{
				if (Name != Field.ContextDefault)
				{
					continue;
				}
				if (At + 1 != Env->Asked)
				{
					return &Value;
				}
				if (Env->bSu || Model->bByCode || (Field.Flags & ST_FF_READONLY) || !FieldShown(Env, Model, Field)) // untested (without "Model->bByCode"): rows that only code makes are made under sudo, which is left out already
				{
					break; // not the sender's to say
				}
				if (Field.Type == ST_F_MANY2ONE && Field.Co && (Value.Type == ST_INT || Value.Type == ST_REF) && Value.IntValue > 0)
				{
					RequireRight(Env, Field.Co, ST_PERM_READ);
					if (Ruled(Env, Field.Co, ST_PERM_READ)) // untested (always so): asking after the rows of a model without rules only takes longer
					{
						RequireRows(Env, Field.Co, ST_PERM_READ, {Value.IntValue});
					}
				}
				return &Value;
			}
		}
		return nullptr;
	}

	// The records of a list a user under record rules may read, in the list's order: what
	// following a link to many records gives them.
	static std::vector<st_id> ReadableOf(FEnv* Env, FModelClass* Co, const std::vector<st_id>& Ids)
	{
		FCache* Cache = Env->Cache(Co);
		Flush(Env);
		std::vector<uint32_t> Rows;
		for (const st_id Id : Ids)
		{
			if (Id > 0)
			{
				Rows.push_back(Cache->Row(Id));
			}
		}
		KeepReadable(Env, Cache, Rows);
		std::vector<st_id> Mine;
		for (const uint32_t Row : Rows)
		{
			Mine.push_back(Cache->Ids[Row]);
		}
		return Mine;
	}

	// How many of these the user may read: what a message may say there are. For the framework's own work on their behalf.
	size_t KnownTo(FEnv* Env, FModelClass* Co, const std::vector<st_id>& Ids)
	{
		const bool bWas = std::exchange(Env->bSu, false);
		size_t Known = 0;
		if (Allowed(Env, Co, ST_PERM_READ))
		{
			Known = ReadableOf(Env, Co, Ids).size();
		}
		Env->bSu = bWas; // untested: the refusal this is asked for ends the delete, which puts it back as well
		return Known;
	}

	// Whether a list of links into `Co` may hold records its reader is not shown (ShownOf).
	bool Narrowed(FEnv* Env, const FModelClass* Co)
	{
		return Co->ActiveSlot >= 0 || Ruled(Env, Co, ST_PERM_READ); // untested (always so): a list nothing is hidden from comes out as it was
	}

	// The records of a list that following the link shows: those the user may read and, as in Odoo,
	// that are not archived, unless the context has `active_test` off.
	std::vector<st_id> ShownOf(FEnv* Env, FModelClass* Co, std::vector<st_id> Ids)
	{
		static const st_name ActiveTest = MakePermanentName("active_test");
		if (Ruled(Env, Co, ST_PERM_READ)) // untested (always so): of a model without rules everything is readable: asked for nothing
		{
			Ids = ReadableOf(Env, Co, Ids);
		}
		const FVal* Test = Env->Ctx(ActiveTest);
		if (Co->ActiveSlot < 0 || (Test && !Test->IntValue))
		{
			return Ids;
		}
		// speed: one read of `active` per list and column loaded; asked once for every list of a screen it would be one
		FCache* Cache = Env->Cache(Co);
		const uint32_t Slot = static_cast<uint32_t>(Co->ActiveSlot);
		for (const st_id Id : Ids)
		{
			// untested: only faster
			Cache->Row(Id); // known first, so that one read brings them all
		}
		std::erase_if(Ids, [&](st_id Id)
		{
			st_value Active{};
			if (!CellGet(Env, Cache, Cache->Row(Id), Slot, &Active))
			{
				Env->Rethrow(); // untested: only after a failure of the database
			}
			return !Active.u.i; // nothing counts as no, as in a search
		});
		return Ids;
	}

	// Whether a field is a small value in a column of its own, cheap to read along with another.
	static bool PlainColumn(const FField& Field)
	{
		switch (Field.Type)
		{
			case ST_F_CHAR:
			case ST_F_SELECTION:
			case ST_F_BOOL:
			case ST_F_INT:
			case ST_F_FLOAT:
			case ST_F_MONETARY:
			case ST_F_DATE:
			case ST_F_DATETIME:
			case ST_F_MANY2ONE:
				return Field.Stored();
			default: // a long text, a document, a list
				return false;
		}
	}

	// Whether values of a computed field wait to be worked out again.
	static bool HasStale(const FEnv* Env, const FModelClass* Model, uint32_t Slot)
	{
		const auto It = Env->Todo.find({Model->Abi.index, Slot});
		return It != Env->Todo.end() && !It->second.empty(); // untested (without "!It->second.empty()"): an empty one only keeps the column from being read along
	}

	static bool Prefetch(FEnv* Env, FCache* Cache, uint32_t Slot, uint32_t Around = UINT32_MAX)
	{
		const FField& Field = Cache->Cls->Fields[Slot];
		bool bRuled = false;
		if (!Env->bSu)
		{ // a user's read: the right to read the model first; the rules narrow the rows below
			try
			{
				RequireRight(Env, Cache->Cls, ST_PERM_READ);
				bRuled = Ruled(Env, Cache->Cls, ST_PERM_READ);
				if (bRuled)
				{
					Flush(Env); // a rule may read a stored value that is out of date
				}
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
				return false;
			}
		}
		std::vector<st_id> Ids;
		std::vector<uint32_t> Rows;
		// A stored computed value that is out of date is not worth reading back.
		const std::set<st_id>* StaleIds = nullptr;
		if (Field.Computed())
		{
			auto It = Env->Todo.find({Cache->Cls->Abi.index, Slot});
			if (It != Env->Todo.end() && !It->second.empty())
			{
				StaleIds = &It->second;
			}
		}
		const uint32_t RowCount = static_cast<uint32_t>(Cache->Ids.size());
		const bool bAround = Around < RowCount;
		for (uint32_t Row = bAround ? Around : 0; Row < RowCount && (!bAround || Ids.size() < PrefetchRows); ++Row)
		{
			if (Cache->States[Slot][Row] == 0 && !Cache->Gone[Row] && !(StaleIds && StaleIds->count(Cache->Ids[Row])))
			{
				Ids.push_back(Cache->Ids[Row]);
				Rows.push_back(Row);
			}
		}
		if (bRuled && !Rows.empty())
		{ // only what the user may read is loaded: the rest stays unread, and reading it is refused (CellGet)
			try
			{
				KeepReadable(Env, Cache, Rows);
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
				return false;
			}
			Ids.clear();
			for (const uint32_t Row : Rows)
			{
				Ids.push_back(Cache->Ids[Row]);
			}
		}
		if (Ids.empty())
		{
			return true;
		}
		const FField* Link = Field.Type == ST_F_ONE2MANY ? &Field.Co->Fields[static_cast<size_t>(Field.Co->Find(Field.Inverse))] : nullptr;
		const bool bLinkWorkedOut = Link && Link->Computed(); // untested (without "Link->Computed()"): what waits is then written earlier than it has to be
		if (!Env->Computed.empty() || bLinkWorkedOut)         // untested (always so): with nothing waiting there is nothing to do
		{                                                     // values on their way to storage go first, so what is read is what was written; and links that wait to be worked out, for the list they make
			try
			{
				bLinkWorkedOut ? Flush(Env) : WriteComputed(Env);
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
				return false;
			}
		}
		if (IsMany(Field.Type))
		{ // one store call lists the related records of every waiting row
			try
			{
				// access: the rows were narrowed to what the user may read above; the list itself is narrowed when it is followed (RelGet)
				FIdPairs Pairs = Link ? Env->Store().Children(Field.Co->Table, Link->Column, Ids)
				                      : Env->Store().RelRead(FRelSpec{Field.RelTable, Field.RelCol1, Field.RelCol2}, Ids);
				std::unordered_map<st_id, std::vector<st_id>> Found;
				for (const auto& [Mine, Other] : Pairs)
				{
					Found[Mine].push_back(Other);
				}
				for (size_t Index = 0; Index < Rows.size(); ++Index)
				{
					SetList(Cache, Rows[Index], Slot, Found[Ids[Index]]);
				}
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
				return false;
			}
			return true;
		}
		if (!Field.Stored())
		{
			for (uint32_t Row : Rows)
			{
				Cache->States[Slot][Row] = 2;
			}
			return true;
		}
		try
		{
			// The plain fields that were read before, by anyone, come in the same query: code that goes
			// through records reads the same few of them each time. (Odoo reads every plain column of
			// the model at the first read.)
			std::vector<uint32_t> Slots{Slot};
			std::vector<std::string> Columns{Field.Column};
			if (PlainColumn(Field)) // untested: only faster: what is read along is what would be read a moment later
			{
				Cache->Cls->ReadBefore[Slot] = true;
				for (const FField& Other : Cache->Cls->Fields)
				{
					if (Other.Slot != Slot && Cache->Cls->ReadBefore[Other.Slot] && !HasStale(Env, Cache->Cls, Other.Slot)) // untested (without "Other.Slot != Slot"): the same column twice, with the same value
					{
						Slots.push_back(Other.Slot);
						Columns.push_back(Other.Column);
					}
				}
			}
			// access: the rows were narrowed to what the user may read above
			auto Data = Env->Store().Read(Cache->Cls->Table, Ids, Columns);
			for (size_t Index = 0; Index < Rows.size(); ++Index)
			{
				if (Data[Index].empty())
				{
					Cache->Gone[Rows[Index]] = 1;
					Cache->States[Slot][Rows[Index]] = 2;
					continue;
				}
				for (size_t At = 0; At < Slots.size(); ++At)
				{
					if (At > 0 && Cache->States[Slots[At]][Rows[Index]] != 0) // untested: what was written goes out before anything is read, so both are the same value; kept for a value that cannot go out yet
					{
						// untested: as above
						continue; // known already, maybe newer than what is stored
					}
					FVal Value;
					std::string Err;
					if (!Coerce(Cache->Cls->Fields[Slots[At]], Data[Index][At], Value, Err))
					{
						Value = FVal{};
					}
					Cache->Set(Rows[Index], Slots[At], Value);
				}
			}
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
			return false;
		}
		return true;
	}

	bool EnsureLoaded(FEnv* Env, FCache* Cache, uint32_t Slot)
	{
		return Cache->Cls->Fields[Slot].Computed() ? ComputeColumn(Env, Cache, Slot) : Prefetch(Env, Cache, Slot);
	}

	bool CellGet(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot, st_value* Out)
	{
		const FField& Field = Cache->Cls->Fields[Slot];
		if (Field.bInherited)
		{ // follow the link to the parent record
			st_value Link{};
			if (!CellGet(Env, Cache, Row, static_cast<uint32_t>(Cache->Cls->Find(Field.ViaLink)), &Link))
			{
				return false;
			}
			if (Link.type == ST_NULL)
			{
				*Out = st_value{};
				return true;
			}
			FModelClass* Pm = Env->Reg->Get(Field.ParentModel);
			FCache* Pc = Env->Cache(Pm);
			// The part kept on the parent is the record's own: once the record itself was read, it
			// is read as Odoo reads a related field, without asking again.
			const FAsSystem Own(Env);
			return CellGet(Env, Pc, Pc->Row(Link.u.i), static_cast<uint32_t>(Pm->Find(Field.Name)), Out);
		}
		if (Cache->States[Slot][Row] == 0)
		{
			if (!Env->bSu && Field.Computed() && !MayRead(Env, Cache, Row))
			{ // nothing is worked out for a record the user may not read
				return false;
			}
			if (!(Field.Computed() ? ComputeCell(Env, Cache, Row, Slot) : Prefetch(Env, Cache, Slot, Row)))
			{
				return false;
			}
		}
		if (Cache->Gone[Row])
		{
			Env->SetError("record " + Cache->Cls->NameS + "(" + std::to_string(Cache->Ids[Row]) + ") does not exist");
			return false;
		}
		if (Cache->States[Slot][Row] == 0 && !Env->bSu)
		{ // not loaded: the rules keep the record from this user, or it is gone, which reads the same
			Env->SetError(OutOfReach(Cache->Cls, ST_PERM_READ, {Cache->Ids[Row]}), ST_ERROR_ACCESS);
			return false;
		}
		*Out = CellValue(Field, Cache->Cells[Slot][Row], Cache->States[Slot][Row]);
		return true;
	}

	st_rs RelGet(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot)
	{
		const FField& Field = Cache->Cls->Fields[Slot];
		if (Field.bInherited)
		{ // the field lives on the delegated parent record
			FModelClass* Pm = Env->Reg->Get(Field.ParentModel);
			FCache* Pc = Env->Cache(Pm);
			st_value Link{};
			if (!CellGet(Env, Cache, Row, static_cast<uint32_t>(Cache->Cls->Find(Field.ViaLink)), &Link))
			{
				return st_rs{};
			}
			uint32_t Pslot = static_cast<uint32_t>(Pm->Find(Field.Name));
			if (Link.type != ST_NULL)
			{
				return RelGet(Env, Pc, Pc->Row(Link.u.i), Pslot);
			}
			const FField& Pf = Pm->Fields[Pslot];
			return Pf.Co ? st_rs{&Env->Cache(Pf.Co)->Abi, nullptr, 0, 0} : st_rs{};
		}
		const std::string Where = "field '" + Cache->Cls->NameS + "." + NameToText(Field.Name) + "'";
		if (Field.Type != ST_F_MANY2ONE && !IsMany(Field.Type))
		{
			Env->SetError(Where + " does not refer to other records");
			return st_rs{};
		}
		if (!Field.Co)
		{
			Env->SetError(Where + " refers to model '" + NameToText(Field.Comodel) + "', which no installed app defines");
			return st_rs{};
		}
		st_value Value{};
		if (!CellGet(Env, Cache, Row, Slot, &Value))
		{
			return st_rs{};
		}
		FCache* Cc = Env->Cache(Field.Co);
		if (Value.type == ST_REF)
		{
			return Browse(Env, Cc, &Value.u.i, 1);
		}
		if (Value.type == ST_IDS)
		{
			const std::vector<st_id> All(Value.u.ids, Value.u.ids + Value.len);
			try
			{
				if (Narrowed(Env, Field.Co)) // untested (always so): of a model without rules, and without archived records, everything is shown: asked for nothing
				{
					const std::vector<st_id> Mine = ShownOf(Env, Field.Co, All);
					return Browse(Env, Cc, Mine.data(), static_cast<uint32_t>(Mine.size()));
				}
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
				return st_rs{};
			}
			return Browse(Env, Cc, All.data(), static_cast<uint32_t>(All.size()));
		}
		return st_rs{&Cc->Abi, nullptr, 0, 0};
	}

	st_rs Browse(FEnv* Env, FCache* Cache, const st_id* Ids, uint32_t Count)
	{
		std::vector<uint32_t> Rows;
		Rows.reserve(Count);
		for (uint32_t Index = 0; Index < Count; ++Index)
		{
			if (Ids[Index] > 0)
			{
				Rows.push_back(Cache->Row(Ids[Index]));
			}
		}
		return Env->Rows(Cache, Rows);
	}

	static bool ComputeCell(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot)
	{
		const FField& Field = Cache->Cls->Fields[Slot];
		try
		{
			if (!Field.Stored())
			{
				Recompute(Env, Cache->Cls, Slot, {Cache->Ids[Row]});
				return true;
			}
			auto It = Env->Todo.find({Cache->Cls->Abi.index, Slot});
			if (It != Env->Todo.end() && It->second.count(Cache->Ids[Row]))
			{ // out of date: settle every record that is waiting
				const std::vector<st_id> Ids(It->second.begin(), It->second.end());
				Env->Todo.erase(It);
				Recompute(Env, Cache->Cls, Slot, Ids);
				return true;
			}
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
			return false;
		}
		return Prefetch(Env, Cache, Slot); // up to date in storage
	}

	static bool ComputeColumn(FEnv* Env, FCache* Cache, uint32_t Slot)
	{
		const FField& Field = Cache->Cls->Fields[Slot];
		try
		{
			std::vector<st_id> Ids;
			if (Field.Stored())
			{
				auto It = Env->Todo.find({Cache->Cls->Abi.index, Slot});
				if (It != Env->Todo.end())
				{
					Ids.assign(It->second.begin(), It->second.end());
					Env->Todo.erase(It);
				}
			}
			else
			{
				bool bRuled = false;
				if (!Env->bSu)
				{ // nothing is worked out for records the user may not read
					RequireRight(Env, Cache->Cls, ST_PERM_READ);
					bRuled = Ruled(Env, Cache->Cls, ST_PERM_READ);
					if (bRuled)
					{
						Flush(Env);
					}
				}
				std::vector<uint32_t> Rows;
				for (uint32_t Row = 0; Row < Cache->Ids.size(); ++Row)
				{
					if (Cache->States[Slot][Row] == 0 && !Cache->Gone[Row])
					{
						Rows.push_back(Row);
					}
				}
				if (bRuled)
				{
					KeepReadable(Env, Cache, Rows);
				}
				for (const uint32_t Row : Rows)
				{
					Ids.push_back(Cache->Ids[Row]);
				}
			}
			Recompute(Env, Cache->Cls, Slot, Ids);
		}
		catch (const std::exception& Exception)
		{
			Env->Fail(Exception);
			return false;
		}
		return Field.Stored() ? Prefetch(Env, Cache, Slot) : true;
	}

} // namespace Strata::Core
