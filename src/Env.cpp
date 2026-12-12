// Environments, column caches, and the base model's create/write/unlink/search.
#include "Core.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <random>

namespace Strata::Core
{

	// ---- Val ----------------------------------------------------------------------

	FVal FVal::From(const st_value& Value)
	{
		FVal Result;
		Result.Type = Value.type;
		switch (Value.type)
		{
			case ST_BOOL:
			case ST_INT:
			case ST_REF:
			case ST_DATE:
			case ST_DATETIME:
			case ST_ENVREF:
				Result.IntValue = Value.u.i;
				break;
			case ST_FLOAT:
				Result.FloatValue = Value.u.f;
				break;
			case ST_STR:
			case ST_BYTES:
				Result.StringValue.assign(Value.u.s, Value.len);
				break;
			default:
				Result.Type = ST_NULL;
				break;
		}
		return Result;
	}

	st_value FVal::View() const
	{
		st_value Value{};
		Value.type = Type;
		switch (Type)
		{
			case ST_BOOL:
			case ST_INT:
			case ST_REF:
			case ST_DATE:
			case ST_DATETIME:
			case ST_ENVREF:
				Value.u.i = IntValue;
				break;
			case ST_FLOAT:
				Value.u.f = FloatValue;
				break;
			case ST_STR:
			case ST_BYTES:
				Value.len = static_cast<uint32_t>(StringValue.size());
				Value.u.s = StringValue.data();
				break;
			default:
				break;
		}
		return Value;
	}

	std::string FVal::Text() const
	{
		switch (Type)
		{
			case ST_BOOL:
				return IntValue ? "true" : "false";
			case ST_INT:
			case ST_REF:
				return std::to_string(IntValue);
			case ST_FLOAT:
			{ // the fewest digits that read back as the same number, never 1e+05; the widest double takes some 330
				char Digits[400];
				const std::to_chars_result End = std::to_chars(Digits, Digits + sizeof Digits, FloatValue, std::chars_format::fixed);
				return std::string(Digits, End.ptr);
			}
			case ST_STR:
				return StringValue;
			case ST_DATE:
				return FDateValue{IntValue}.ToString();
			case ST_DATETIME:
				return FDatetimeValue{IntValue}.ToString();
			case ST_BYTES:
				return std::to_string(StringValue.size()) + " bytes";
			default:
				return "";
		}
	}

	int Compare(const FVal& Left, const FVal& Right)
	{
		if (Left.IsNull() || Right.IsNull())
		{
			return static_cast<int>(!Left.IsNull()) - static_cast<int>(!Right.IsNull());
		}
		if (Left.IsText() && Right.IsText())
		{
			return Left.StringValue.compare(Right.StringValue) < 0 ? -1 : (Left.StringValue == Right.StringValue ? 0 : 1);
		}
		if (Left.IsText() || Right.IsText())
		{
			return Left.IsText() ? 1 : -1;
		}
		double LeftNumber = Left.Num(), RightNumber = Right.Num();
		return LeftNumber < RightNumber ? -1 : (LeftNumber > RightNumber ? 1 : 0);
	}

	const char* TypeName(uint32_t Type)
	{
		switch (Type)
		{
			case ST_F_BOOL:
				return "boolean";
			case ST_F_INT:
				return "integer";
			case ST_F_FLOAT:
				return "float";
			case ST_F_CHAR:
				return "char";
			case ST_F_TEXT:
				return "text";
			case ST_F_SELECTION:
				return "selection";
			case ST_F_MANY2ONE:
				return "many2one";
			case ST_F_ONE2MANY:
				return "one2many";
			case ST_F_MANY2MANY:
				return "many2many";
			case ST_F_DATE:
				return "date";
			case ST_F_DATETIME:
				return "datetime";
			case ST_F_MONETARY:
				return "monetary";
			case ST_F_HTML:
				return "html";
			case ST_F_BINARY:
				return "binary";
			case ST_F_JSON:
				return "json";
			default:
				return "?";
		}
	}

	static char Kind(uint32_t Type)
	{
		switch (Type)
		{
			case ST_F_FLOAT:
			case ST_F_MONETARY:
				return 'f';
			case ST_F_CHAR:
			case ST_F_TEXT:
			case ST_F_SELECTION:
			case ST_F_HTML:
			case ST_F_BINARY:
			case ST_F_JSON:
				return 's';
			default:
				return 'i';
		}
	}

	bool Coerce(const FField& Field, const FVal& In, FVal& Out, std::string& Err)
	{
		Out = FVal{};
		if (IsMany(Field.Type))
		{
			Err = "expects a list of record ids";
			return false;
		}
		if (In.IsNull())
		{
			return true;
		}
		if (In.Type == ST_ENVREF)
		{ // read as a plain number it would be a record id: user 1, company 3
			Err = "was given a stand-in for the user (UserId, UserPartner, UserCompany, UserCompanies), which only a record rule can hold";
			return false;
		}
		switch (Field.Type)
		{
			case ST_F_BOOL:
				if (In.Type == ST_STR)
				{
					Err = "expects true or false";
					return false;
				}
				Out.Type = ST_BOOL;
				Out.IntValue = In.Type == ST_FLOAT ? In.FloatValue != 0 : In.IntValue != 0;
				return true;
			case ST_F_INT:
				if (In.Type == ST_STR)
				{
					Err = "expects a whole number";
					return false;
				}
				Out.Type = ST_INT;
				Out.IntValue = In.Type == ST_FLOAT ? static_cast<int64_t>(In.FloatValue) : In.IntValue;
				return true;
			case ST_F_MANY2ONE:
				if (In.Type == ST_STR || In.Type == ST_FLOAT)
				{
					Err = "expects a record id";
					return false;
				}
				if (In.IntValue > 0)
				{
					Out.Type = ST_REF;
					Out.IntValue = In.IntValue;
				}
				return true;
			case ST_F_FLOAT:
			case ST_F_MONETARY:
				if (In.Type != ST_FLOAT && In.Type != ST_INT && In.Type != ST_BOOL)
				{
					Err = "expects a number";
					return false;
				}
				Out.Type = ST_FLOAT;
				Out.FloatValue = In.Num();
				Out.FloatValue = RoundDigits(Out.FloatValue, Field.Digits);
				return true;
			case ST_F_DATE:
			{
				FDateValue Date;
				if (In.Type == ST_DATE)
				{
					Date.Days = In.IntValue;
				}
				else if (In.Type == ST_DATETIME)
				{
					Date = FDatetimeValue{In.IntValue}.Date();
				}
				else if (In.Type != ST_STR || !FDateValue::Parse(In.StringValue, Date))
				{
					Err = "expects a date, like 2026-12-31";
					return false;
				}
				Out.Type = ST_DATE;
				Out.IntValue = Date.Days;
				return true;
			}
			case ST_F_DATETIME:
			{
				FDatetimeValue Moment;
				if (In.Type == ST_DATETIME)
				{
					Moment.Micros = In.IntValue;
				}
				else if (In.Type == ST_DATE)
				{
					Moment.Micros = In.IntValue * Detail::MicrosPerDay;
				}
				else if (In.Type != ST_STR || !FDatetimeValue::Parse(In.StringValue, Moment))
				{
					Err = "expects a date and time, like 2026-12-31 23:59:59";
					return false;
				}
				Out.Type = ST_DATETIME;
				Out.IntValue = Moment.Micros;
				return true;
			}
			case ST_F_BINARY:
				if (!In.IsText())
				{
					Err = "expects bytes";
					return false;
				}
				Out = In;
				Out.Type = ST_BYTES;
				return true;
			case ST_F_JSON:
				if (In.Type != ST_STR || !NormalizeJson(In.StringValue, Out.StringValue))
				{
					Err = "expects JSON";
					return false;
				}
				Out.Type = ST_STR;
				return true;
			case ST_F_SELECTION:
				if (In.Type != ST_STR)
				{
					Err = "expects one of its choices";
					return false;
				}
				if (std::none_of(Field.Selection.begin(), Field.Selection.end(), [&](const auto& Kv)
				{ return Kv.first == In.StringValue; }))
				{
					Err = "does not have the choice '" + In.StringValue + "'";
					return false;
				}
				Out = In;
				return true;
			default:
				if (In.Type != ST_STR)
				{
					Err = "expects text";
					return false;
				}
				Out = In;
				if (Field.Size && Out.StringValue.size() > Field.Size)
				{ // cut to its size, counted in characters, never inside one
					size_t At = 0;
					for (uint32_t Count = 0; At < Out.StringValue.size() && Count < Field.Size; ++Count)
					{
						for (++At; At < Out.StringValue.size() && (static_cast<unsigned char>(Out.StringValue[At]) & 0xC0) == 0x80; ++At)
						{
						}
					}
					Out.StringValue.resize(At);
				}
				return true;
		}
	}

	// ---- arena, cache, environment ------------------------------------------------

	void* FArena::Alloc(size_t Count)
	{
		Count = (Count + 7) & ~static_cast<size_t>(7);
		if (Count > Left)
		{
			size_t Sz = std::max<size_t>(Count, size_t(64) * 1024);
			Total += Sz;
			Blocks.emplace_back(new char[Sz]);
			Cur = Blocks.back().get();
			Left = Sz;
		}
		void* Ptr = Cur;
		Cur += Count;
		Left -= Count;
		return Ptr;
	}

	FCache::FCache(FEnv* RawEnv, FModelClass* Other)
		: Env(RawEnv), Cls(Other)
	{
		Abi.model = &Other->Abi;
		Cells.resize(Other->Fields.size());
		States.resize(Other->Fields.size());
		Cols.resize(Other->Fields.size());
		Sync();
	}

	void FCache::Sync()
	{
		for (size_t Index = 0; Index < Cols.size(); ++Index)
		{
			Cols[Index] = st_column{Cells[Index].data(), States[Index].data()};
		}
		Abi.cols = Cols.data();
		Abi.ids = Ids.data();
		Abi.nrows = static_cast<uint32_t>(Ids.size());
	}

	uint32_t FCache::AddRow(st_id Id)
	{
		uint32_t Row = static_cast<uint32_t>(Ids.size());
		Ids.push_back(Id);
		Gone.push_back(0);
		Seen.push_back(0);
		for (size_t Index = 0; Index < Cells.size(); ++Index)
		{
			Cells[Index].push_back(st_cell{});
			States[Index].push_back(0);
		}
		RowOf[Id] = Row;
		Sync();
		return Row;
	}

	uint32_t FCache::Row(st_id Id)
	{
		auto It = RowOf.find(Id);
		return It == RowOf.end() ? AddRow(Id) : It->second;
	}

	void FCache::Set(uint32_t Row, uint32_t Slot, const FVal& Value)
	{
		st_cell Cell{};
		uint8_t State = 1;
		if (Value.IsNull())
		{
			State = 2;
		}
		else
		{
			switch (Kind(Cls->Fields[Slot].Type))
			{
				case 'f':
					Cell.f = Value.Num();
					break;
				case 's':
					Cell.p = Env->Blob(Value.StringValue);
					break;
				default:
					Cell.i = Value.IntValue;
					break;
			}
		}
		Cells[Slot][Row] = Cell;
		States[Slot][Row] = State;
	}

	// What a loaded to-many cell points at (host-private, kept in the environment's arena).
	struct FIdList
	{
		uint64_t Count;
		st_id Ids[1];
	};

	static void SetList(FCache* Cache, uint32_t Row, uint32_t Slot, const std::vector<st_id>& Ids)
	{
		auto* Ptr = static_cast<FIdList*>(Cache->Env->Arena.Alloc(sizeof(uint64_t) + sizeof(st_id) * (Ids.empty() ? 1 : Ids.size())));
		Ptr->Count = Ids.size();
		std::copy(Ids.begin(), Ids.end(), Ptr->Ids);
		Cache->Cells[Slot][Row].p = reinterpret_cast<const st_blob*>(Ptr);
		Cache->States[Slot][Row] = 1;
	}

	// Marks cached to-many values as not loaded, so the next read asks the store again.
	static void Invalidate(FEnv* Env, const FField::FTargets& Targets)
	{
		for (const auto& [Cls, Slot] : Targets)
		{
			FCache* Cache = Env->Caches[Cls->Abi.index].get();
			if (Cache)
			{
				std::fill(Cache->States[Slot].begin(), Cache->States[Slot].end(), uint8_t(0));
			}
		}
	}

	static st_value CellValue(const FField& Field, st_cell Cell, uint8_t State)
	{
		st_value Value{};
		if (State != 1)
		{
			return Value;
		}
		if (IsMany(Field.Type))
		{
			const auto* List = reinterpret_cast<const FIdList*>(Cell.p);
			Value.type = ST_IDS;
			Value.len = static_cast<uint32_t>(List->Count);
			Value.u.ids = List->Ids;
			return Value;
		}
		switch (Field.Type)
		{
			case ST_F_BOOL:
				Value.type = ST_BOOL;
				Value.u.i = Cell.i;
				break;
			case ST_F_INT:
				Value.type = ST_INT;
				Value.u.i = Cell.i;
				break;
			case ST_F_MANY2ONE:
				Value.type = ST_REF;
				Value.u.i = Cell.i;
				break;
			case ST_F_FLOAT:
			case ST_F_MONETARY:
				Value.type = ST_FLOAT;
				Value.u.f = Cell.f;
				break;
			case ST_F_DATE:
				Value.type = ST_DATE;
				Value.u.i = Cell.i;
				break;
			case ST_F_DATETIME:
				Value.type = ST_DATETIME;
				Value.u.i = Cell.i;
				break;
			default:
				Value.type = Field.Type == ST_F_BINARY ? ST_BYTES : ST_STR;
				Value.len = Cell.p ? Cell.p->len : 0;
				Value.u.s = Cell.p ? Cell.p->data : "";
				break;
		}
		return Value;
	}

	FVal FCache::Get(uint32_t Row, uint32_t Slot) const
	{
		return FVal::From(CellValue(Cls->Fields[Slot], Cells[Slot][Row], States[Slot][Row]));
	}

	FEnv::FEnv(FDatabase* Database)
		: FEnv(Database, Database->Reg)
	{
	}

	FEnv::FEnv(FDatabase* Database, std::shared_ptr<FRegistry> Classes)
		: Db(Database), Reg(std::move(Classes))
	{
		++Db->OpenEnvs;
		Caches.resize(Reg->Models.size());
		CachePtrs.assign(Reg->Models.size(), nullptr);
		for (st_env* Face : {&Abi, &SudoAbi})
		{
			Face->caches = CachePtrs.data();
			Face->ncaches = static_cast<uint32_t>(CachePtrs.size());
			Face->main = &Abi;
		}
		SetWho(FPrincipal{});
	}

	void FEnv::SetWho(const FPrincipal& Principal)
	{
		Who = Principal;
		bSu = Who.bSystem;
		Abi.uid = SudoAbi.uid = Who.Uid;
		Abi.flags = Who.bSystem ? ST_ENV_SU : 0;
		SudoAbi.flags = ST_ENV_SU;
	}

	FEnv::~FEnv()
	{
		Rollback();
		for (auto& [Name, Service] : Services)
		{
			if (Service.second && Service.first)
			{
				Service.second(Service.first);
			}
		}
		--Db->OpenEnvs;
	}

	static size_t StartingLimit()
	{
		return static_cast<size_t>(std::strtoull(EnvironmentValue("STRATA_MEMORY_MB").c_str(), nullptr, 10)) * 1024 * 1024;
	}
	std::atomic<size_t> GMemoryLimit{StartingLimit()};
	thread_local std::string GLang;

	void IStore::SearchRead(const std::string& Table, const std::vector<FStoreTerm>& Terms, const FStorePage& Page, const std::vector<std::string>& Cols,
	                        std::vector<st_id>& Ids, std::vector<std::vector<FVal>>& Rows)
	{
		Ids = Search(Table, Terms, Page);
		Rows = Cols.empty() ? std::vector<std::vector<FVal>>(Ids.size()) : Read(Table, Ids, Cols);
	}

	size_t FEnv::MemoryUsed() const
	{
		size_t Bytes = Arena.Total;
		for (const auto& Cache : Caches)
		{
			if (Cache)
			{ // a cell and its state for every field, the id, and its place in the index
				Bytes += Cache->Ids.size() * (Cache->Cells.size() * (sizeof(st_cell) + 1) + 64);
			}
		}
		return Bytes;
	}

	void FEnv::CheckMemory(size_t More) const
	{
		const size_t Limit = GMemoryLimit.load(std::memory_order_relaxed);
		if (Limit && MemoryUsed() + More > Limit)
		{
			throw FError("this work would hold more than " + std::to_string(Limit / (size_t(1024) * 1024)) +
			             " MB of records in memory; go through them a batch at a time (ForEachBatch), ask the database for totals (ReadGroup), or raise the limit");
		}
	}

	IStore& FEnv::Store()
	{
		if (bLent)
		{
			throw FError("these records belong to the work around a batch that is being processed; inside it, use the batch itself");
		}
		if (!Conn)
		{
			Conn = Db->Lease();
		}
		if (!bInTx)
		{
			Db->Begin(Conn);
			bInTx = true;
			TxNow = FDatetimeValue::Now().Micros;
		}
		return *Conn;
	}

	// Ends the transaction and hands the connection back for other environments to use.
	static void Finish(FEnv* Env, bool bKeep)
	{
		std::unique_ptr<IStore> Connection = std::move(Env->Conn);
		const bool bOpen = Env->bInTx;
		Env->bInTx = false;
		Env->There.clear(); // from here others may delete them
		Env->Savepoints.clear();
		if (!Connection)
		{
			return;
		}
		if (bOpen)
		{
			if (bKeep)
			{
				Connection->Commit(); // if this throws, the connection is dropped
			}
			else
			{
				Connection->Rollback();
			}
		}
		Env->Db->GiveBack(std::move(Connection));
	}

	void FEnv::Commit()
	{
		Flush(this); // if a value cannot be worked out, nothing is committed and the transaction stays open
		const bool bAccess = bWroteAccess;
		bWroteAccess = false;
		if (bAccess)
		{
			ForgetPlan(); // untested: the count below has it worked out again too; this is for a commit the database refuses
		}
		try
		{
			Finish(this, true);
		}
		catch (...)
		{
			Forget();
			throw;
		}
		if (bAccess)
		{ // every user's access is worked out again, from what is stored now
			++Db->AccessGen;
		}
	}

	void FEnv::Rollback()
	{
		Todo.clear();
		Computed.clear();
		const bool bChanged = bInTx;
		const bool bAccess = bWroteAccess;
		if (bAccess)
		{ // the change to the access tables is gone with the rest
			bWroteAccess = false;
			ForgetPlan(); // untested: the count below has it worked out again too
			++SeenEpoch;
		}
		Finish(this, false);
		if (bAccess)
		{ // a store that lets others read what is not committed (the one in memory) may have shown it to them
			++Db->AccessGen;
		}
		if (bChanged)
		{
			Forget();
		}
	}

	uint32_t FEnv::Savepoint()
	{
		Flush(this); // so that going back to the savepoint leaves nothing half worked out
		IStore& Connection = Store();
		const uint32_t Count = ++NextSavepoint;
		Connection.Savepoint("sp" + std::to_string(Count));
		Savepoints.push_back(Count);
		return Count;
	}

	void FEnv::SavepointEnd(uint32_t Count, bool bKeep)
	{
		auto It = std::find(Savepoints.begin(), Savepoints.end(), Count);
		if (!bInTx || It == Savepoints.end())
		{
			throw FError("that savepoint is not open any more");
		}
		const std::string Name = "sp" + std::to_string(Count);
		Savepoints.erase(It, Savepoints.end()); // savepoints set after it end with it
		if (!bKeep)
		{
			Conn->RollbackTo(Name);
			if (bWroteAccess)
			{
				ForgetPlan(); // it may have been worked out from what was just taken back
				++Db->AccessGen;
			}
			Todo.clear();
			Computed.clear();
			Forget();
		}
		Conn->Release(Name);
	}

	bool FEnv::IsThere(const FModelClass* Model, st_id Id) const
	{
		return Model->Abi.index < There.size() && There[Model->Abi.index].count(Id); // untested (never so; < as <=): not known only means the database is asked at once; and no model comes after the last
	}
	void FEnv::NoteThere(const FModelClass* Model, st_id Id)
	{
		There.resize(std::max<size_t>(There.size(), Caches.size()));
		There[Model->Abi.index].insert(Id); // untested: not noted, the database is asked at once, which only takes longer
	}

	// Record sets handed out earlier stay usable: rows keep their place, only their values go.
	void FEnv::Forget()
	{
		There.clear();
		++SeenEpoch; // what storage said about the user's reach is asked again as well
		Mine.reset();
		for (auto& Cache : Caches)
		{
			if (!Cache)
			{
				continue;
			}
			for (auto& Column : Cache->States)
			{
				std::fill(Column.begin(), Column.end(), uint8_t(0));
			}
			std::fill(Cache->Gone.begin(), Cache->Gone.end(), uint8_t(0));
			DefaultCompany = 0;
			Cache->RowOf.clear();
			for (uint32_t Row = 0; Row < Cache->Ids.size(); ++Row)
			{
				Cache->RowOf.emplace(Cache->Ids[Row], Row);
			}
		}
	}

	FCache* FEnv::Cache(FModelClass* Cls)
	{
		auto& Slot = Caches[Cls->Abi.index];
		if (!Slot)
		{
			Slot = std::make_unique<FCache>(this, Cls);
			CachePtrs[Cls->Abi.index] = &Slot->Abi;
		}
		return Slot.get();
	}

	const st_blob* FEnv::Blob(std::string_view Text)
	{
		auto* Ptr = static_cast<st_blob*>(Arena.Alloc(offsetof(st_blob, data) + Text.size() + 1));
		Ptr->len = static_cast<uint32_t>(Text.size());
		std::memcpy(Ptr->data, Text.data(), Text.size());
		Ptr->data[Text.size()] = 0;
		return Ptr;
	}

	void FEnv::SetError(std::string_view Msg, uint32_t Kind)
	{
		Error.assign(Msg);
		Abi.error = Kind == ST_ERROR_ACCESS || Kind == ST_ERROR_FAULT ? Kind : ST_ERROR_REFUSAL;
	}
	void FEnv::Fail(const std::exception& Problem)
	{
		SetError(Problem.what(), Detail::KindOf(&Problem));
	}
	void FEnv::Rethrow()
	{
		const uint32_t Kind = Abi.error;
		Abi.error = 0;
		Detail::Throw(Kind, Error);
	}

	st_rs FEnv::Rows(FCache* Cache, const std::vector<uint32_t>& Rows)
	{
		auto* Ptr = static_cast<uint32_t*>(Arena.Alloc(sizeof(uint32_t) * (Rows.size() ? Rows.size() : 1)));
		std::copy(Rows.begin(), Rows.end(), Ptr);
		return st_rs{&Cache->Abi, Ptr, static_cast<uint32_t>(Rows.size()), 0};
	}

	// ---- reading -------------------------------------------------------------------

	// Computed fields: works out one value, or the whole column. False with the environment's error set.
	static bool ComputeCell(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot);
	static bool ComputeColumn(FEnv* Env, FCache* Cache, uint32_t Slot);

	// Loads one field for every record of the cache that does not have it yet.
	namespace
	{
		void WriteComputed(FEnv* Env);
	}

	// A read of one row brings its neighbours along, but not a whole table: this many rows at most.
	constexpr size_t PrefetchRows = 50000;

	// Checks are skipped while one of these lives: the framework's own work for a request (settling
	// stored values, deleting what goes with a record), which is not the user's to be refused.
	struct FAsSystem
	{
		FEnv* Env;
		bool bWas;
		explicit FAsSystem(FEnv* InEnv)
			: Env(InEnv), bWas(InEnv->bSu)
		{
			Env->bSu = true;
		}
		~FAsSystem()
		{
			Env->bSu = bWas;
		}
		FAsSystem(const FAsSystem&) = delete;
		FAsSystem& operator=(const FAsSystem&) = delete;
	};

	// A savepoint a checked create is made inside: kept once the new record passes its check, and
	// otherwise everything since goes, so a refused create leaves nothing behind.
	struct FUndo
	{
		FEnv* Env;
		uint32_t Mark;
		FUndo(FEnv* InEnv, bool bNeeded)
			: Env(InEnv), Mark(bNeeded ? InEnv->Savepoint() : 0)
		{
		}
		void Keep()
		{
			if (Mark)
			{
				const uint32_t Mine = Mark;
				Mark = 0;
				Env->SavepointEnd(Mine, true);
			}
		}
		~FUndo()
		{
			if (Mark)
			{
				try
				{
					Env->SavepointEnd(Mark, false);
				}
				catch (const std::exception&)
				{ // the transaction itself is lost; the caller learns the first reason
				}
			}
		}
		FUndo(const FUndo&) = delete;
		FUndo& operator=(const FUndo&) = delete;
	};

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
	static void MarkSeen(FEnv* Env, FCache* Cache, const st_rs& Records)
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
			throw FError(NoSuchField(Model, NameOf(Field.Name)) + Tail);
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
				if (Env->bSu || Model->bByCode || !FieldShown(Env, Model, Field)) // untested (without "Model->bByCode"): rows that only code makes are made under sudo, which is left out already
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
	static size_t KnownTo(FEnv* Env, FModelClass* Co, const std::vector<st_id>& Ids)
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
	static std::vector<st_id> ShownOf(FEnv* Env, FModelClass* Co, std::vector<st_id> Ids)
	{
		static const st_name ActiveTest = Intern("active_test");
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
		const std::string Where = "field '" + Cache->Cls->NameS + "." + NameOf(Field.Name) + "'";
		if (Field.Type != ST_F_MANY2ONE && !IsMany(Field.Type))
		{
			Env->SetError(Where + " does not refer to other records");
			return st_rs{};
		}
		if (!Field.Co)
		{
			Env->SetError(Where + " refers to model '" + NameOf(Field.Comodel) + "', which no installed app defines");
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

	// ---- the base model ------------------------------------------------------------

	namespace
	{

		using FPassed = std::map<st_name, std::vector<std::pair<st_name, st_value>>>;

		FRecordset ModelOf(FEnv* Env, st_name Name)
		{
			FCache* Pc = Env->Cache(Env->Reg->Get(Name));
			return FRecordset(Env->Raw(), st_rs{&Pc->Abi, nullptr, 0, 0});
		}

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
				throw FError("field '" + Model->NameS + "." + NameOf(Field.Name) + "' " + Err);
			}
			if (Value.Type == ST_STR && (Value.StringValue.find('\0') != std::string::npos || !IsUtf8(Value.StringValue)))
			{ // neither can be kept by PostgreSQL, nor sent to a client
				throw FError("field '" + Model->NameS + "." + NameOf(Field.Name) + "' takes UTF-8 text without zero bytes");
			}
			return Value;
		}

		// ---- computed fields ----------------------------------------------------------------
		//
		// A computed field is worked out by a method of its model. When a field it
		// depends on changes, the records affected are found by following the path
		// backwards, and their value is marked out of date. A value that is not stored
		// is then worked out when it is next read; a stored one at the latest before a
		// search or a commit, a whole batch of records at a time.

		FStoreTerm SearchTerm(FModelClass* Model, std::string_view Path, uint32_t Op, const st_value& Value);
		void Stale(FEnv* Env, FModelClass* Cls, uint32_t Slot, const std::vector<st_id>& Ids);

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

		// Computed values wait here on their way to storage, so a batch goes out as one statement.
		void WriteComputed(FEnv* Env)
		{
			if (Env->Computed.empty())
			{
				return;
			}
			std::map<std::pair<uint32_t, uint32_t>, std::map<st_id, FVal>> Groups; // the last value set for a record wins
			for (FEnv::FComputed& Entry : Env->Computed)
			{
				Groups[{Entry.Model, Entry.Slot}][Entry.Id] = std::move(Entry.Value);
			}
			Env->Computed.clear();
			std::vector<bool> Sent(Groups.size(), false);
			size_t At = 0;
			for (auto First = Groups.begin(); First != Groups.end(); ++First, ++At)
			{
				if (Sent[At])
				{
					continue;
				}
				FModelClass* Model = Env->Reg->Models[First->first.first].get();
				// Fields of the same model set for the same records travel together.
				std::vector<const std::map<st_id, FVal>*> Together{&First->second};
				std::vector<std::string> Columns{Model->Fields[First->first.second].Column};
				size_t OtherAt = At + 1;
				for (auto Other = std::next(First); Other != Groups.end() && Other->first.first == First->first.first; ++Other, ++OtherAt)
				{
					const bool bSame = !Sent[OtherAt] && Other->second.size() == First->second.size() &&
					                   std::equal(Other->second.begin(), Other->second.end(), First->second.begin(), [](const auto& Left, const auto& Right)
					{ return Left.first == Right.first; });
					if (bSame)
					{
						Sent[OtherAt] = true;
						Together.push_back(&Other->second);
						Columns.push_back(Model->Fields[Other->first.second].Column);
					}
				}
				std::vector<st_id> Ids;
				std::vector<std::vector<FVal>> Rows;
				Ids.reserve(First->second.size());
				Rows.reserve(First->second.size());
				std::vector<std::map<st_id, FVal>::const_iterator> Cursors;
				for (const auto* Values : Together)
				{
					Cursors.push_back(Values->begin());
				}
				for (size_t Row = 0; Row < First->second.size(); ++Row)
				{
					Ids.push_back(Cursors[0]->first);
					std::vector<FVal> Line;
					Line.reserve(Cursors.size());
					for (auto& Cursor : Cursors)
					{
						Line.push_back(Cursor->second);
						++Cursor;
					}
					Rows.push_back(std::move(Line));
				}
				Env->Store().UpdateRows(Model->Table, Columns, Ids, Rows);
			}
		}

		enum class EWhen
		{
			Before, // the links of these records are about to change: only what depends on where they point now
			After,  // these fields have changed
			Gone    // these records are about to be deleted
		};

		// Fields of some records of `Model` change: marks every computed value that depends on them as out of date.
		void Touched(FEnv* Env, FModelClass* Model, const std::vector<uint32_t>& Slots, const std::vector<st_id>& Ids, EWhen When)
		{
			if (!Model->bReacts || Ids.empty())
			{
				return;
			}
			std::vector<const FField::FTrigger*> List;
			auto Add = [&](const FField::FTrigger& Trigger)
			{
				if (When == EWhen::Before && !Trigger.bBoth)
				{
					return;
				}
				for (const FField::FTrigger* Candidate : List)
				{
					if (Candidate->Target == Trigger.Target && Candidate->Slot == Trigger.Slot && Candidate->Path == Trigger.Path)
					{
						return;
					}
				}
				List.push_back(&Trigger);
			};
			for (uint32_t Slot : Slots)
			{
				for (const FField::FTrigger& Trigger : Model->Fields[Slot].Triggers)
				{
					Add(Trigger);
				}
			}
			if (When == EWhen::Gone)
			{
				for (const FField::FTrigger& Trigger : Model->GoneTriggers)
				{
					Add(Trigger);
				}
			}
			for (const FField::FTrigger* Trigger : List)
			{
				if (Trigger->Path.empty())
				{
					Stale(Env, Trigger->Target, Trigger->Slot, Ids);
					continue;
				}
				WriteComputed(Env); // the search below must see what was worked out so far
				st_value Value{};
				Value.type = ST_IDS;
				Value.len = static_cast<uint32_t>(Ids.size());
				Value.u.ids = Ids.data();
				// access: none, the framework finds every record whose stored value depends on the change, also ones the user cannot see
				Stale(Env, Trigger->Target, Trigger->Slot, Env->Store().Search(Trigger->Target->Table, {SearchTerm(Trigger->Target, Trigger->Path, ST_IN, Value)}, {}));
			}
		}

		void Stale(FEnv* Env, FModelClass* Cls, uint32_t Slot, const std::vector<st_id>& Ids)
		{
			if (Ids.empty())
			{
				return;
			}
			const FField& Field = Cls->Fields[Slot];
			FCache* Cache = Env->Caches[Cls->Abi.index].get();
			std::set<st_id>* Waiting = Field.Stored() ? &Env->Todo[{Cls->Abi.index, Slot}] : nullptr;
			Invalidate(Env, Field.Watchers); // a link about to be worked out again: the lists it puts records in are read again, after it
			std::vector<st_id> News;
			for (st_id Id : Ids)
			{
				if (Cache)
				{
					auto It = Cache->RowOf.find(Id);
					if (It != Cache->RowOf.end())
					{
						uint8_t& State = Cache->States[Slot][It->second];
						if (State == 3)
						{
							continue; // it is being worked out right now
						}
						State = 0;
					}
				}
				if (!Waiting || Waiting->insert(Id).second)
				{
					News.push_back(Id);
				}
			}
			Touched(Env, Cls, {Slot}, News, EWhen::After); // and so is whatever is computed from this field
		}

		// A compute method sets a value.
		void Assign(FEnv* Env, FEnv::FComputing& Frame, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Raw)
		{
			FModelClass* Model = Cache->Cls;
			const st_id Id = Cache->Ids[Row];
			if (IsMany(Field.Type))
			{ // a list of records that the method gives
				if (Raw.type != ST_IDS && Raw.type != ST_NULL)
				{
					throw FError("field '" + Model->NameS + "." + NameOf(Field.Name) + "' expects a list of records");
				}
				std::vector<st_id> Ids;
				for (uint32_t Index = 0; Raw.type == ST_IDS && Index < Raw.len; ++Index)
				{
					if (Raw.u.ids[Index] > 0 && std::find(Ids.begin(), Ids.end(), Raw.u.ids[Index]) == Ids.end())
					{
						Ids.push_back(Raw.u.ids[Index]);
					}
				}
				SetList(Cache, Row, Field.Slot, Ids);
				Frame.Assigned[Field.Slot].push_back(Id);
				return;
			}
			FVal Value = Checked(Model, Field, Raw);
			Cache->Set(Row, Field.Slot, Value);
			if (Field.Stored())
			{
				Env->Computed.push_back(FEnv::FComputed{Model->Abi.index, Field.Slot, Id, std::move(Value)});
				auto It = Env->Todo.find({Model->Abi.index, Field.Slot});
				if (It != Env->Todo.end())
				{
					It->second.erase(Id);
				}
			}
			Frame.Assigned[Field.Slot].push_back(Id);
		}

		// Works one computed field out for these records, by calling its method once for all of them.
		void Recompute(FEnv* Env, FModelClass* Cls, uint32_t Slot, const std::vector<st_id>& Ids)
		{
			const FField& Field = Cls->Fields[Slot];
			FCache* Cache = Env->Cache(Cls);
			std::vector<uint32_t> Rows;
			for (st_id Id : Ids)
			{
				const uint32_t Row = Cache->Row(Id);
				if (Cache->Gone[Row] || Cache->States[Slot][Row] == 3)
				{
					continue;
				}
				Cache->States[Slot][Row] = 3; // reads as empty until the method sets it
				Rows.push_back(Row);
			}
			if (Rows.empty())
			{
				return;
			}

			// A stored value is the same for everyone, so it is worked out with everything in reach
			// (Odoo's compute_sudo), and so is a related one (related_sudo). Others run as the caller.
			std::optional<FAsSystem> Framework;
			if (Field.Stored() || !Field.Related.empty())
			{
				Framework.emplace(Env);
			}
			Env->Computing.push_back(FEnv::FComputing{Cls, Field.Compute, Slot, {}});
			std::string Failed;
			uint32_t Kind = ST_ERROR_REFUSAL; // what the method failed with: a refusal, an access refusal, or a bug
			try
			{
				if (!Field.Related.empty())
				{ // a related field: read the value at the end of the path
					for (uint32_t Row : Rows)
					{
						FCache* At = Cache;
						uint32_t AtRow = Row;
						st_value Value{};
						for (size_t Index = 0; Index < Field.Related.size(); ++Index)
						{
							const FField& Other = At->Cls->Fields[static_cast<size_t>(At->Cls->Find(Field.Related[Index]))];
							if (!CellGet(Env, At, AtRow, Other.Slot, &Value))
							{
								Env->Rethrow();
							}
							if (Index + 1 == Field.Related.size() || Value.type == ST_NULL)
							{
								break;
							}
							At = Env->Cache(Env->Reg->Get(Other.Comodel));
							AtRow = At->Row(Value.u.i);
						}
						Assign(Env, Env->Computing.back(), Cache, Row, Field, Value);
					}
				}
				else
				{
					st_call Call{Env->Raw(), Env->Rows(Cache, Rows), &Cls->Chains[Field.Compute], 0, Field.Compute};
					reinterpret_cast<Detail::TRawFn<void>>(Cls->ChainFns[Field.Compute][0])(&Call);
					if (Env->Abi.error)
					{
						Env->Rethrow();
					}
				}
				for (uint32_t Row : Rows)
				{
					if (Cache->States[Slot][Row] == 3)
					{
						throw FError("method '" + Field.ComputeName + "' did not set '" + NameOf(Field.Name) + "' on " + Cls->NameS + "(" +
						             std::to_string(Cache->Ids[Row]) + ")");
					}
				}
			}
			catch (const std::exception& Exception)
			{
				Failed = Exception.what();
				if (Failed.empty())
				{
					Failed = "a compute method failed";
				}
				Kind = Detail::KindOf(&Exception);
			}
			const std::map<uint32_t, std::vector<st_id>> Assigned = std::move(Env->Computing.back().Assigned);
			Env->Computing.pop_back();
			if (!Failed.empty())
			{ // what was not set is still out of date
				for (uint32_t Row : Rows)
				{
					if (Cache->States[Slot][Row] != 3)
					{
						continue;
					}
					Cache->States[Slot][Row] = 0;
					if (Field.Stored())
					{
						Env->Todo[{Cls->Abi.index, Slot}].insert(Cache->Ids[Row]);
					}
				}
				Detail::Throw(Kind, Failed);
			}
			WriteComputed(Env);
			for (const auto& [Column, Changed] : Assigned)
			{
				Invalidate(Env, Cls->Fields[Column].Watchers); // a link that was worked out: the lists it puts records in
				Touched(Env, Cls, {Column}, Changed, EWhen::After);
			}
		}

		void WriteMany(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Value, bool bNew = false);

		// A list of changes to the records of a to-many field, applied in order: Odoo's commands.
		void ApplyCommands(FEnv* Env, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Value)
		{
			const std::string Where = "field '" + Cache->Cls->NameS + "." + NameOf(Field.Name) + "'";
			if (!Field.Co)
			{
				throw FError(Where + " refers to model '" + NameOf(Field.Comodel) + "', which is not installed");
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
				throw FError("field '" + Cache->Cls->NameS + "." + NameOf(Field.Name) + "' expects a list of record ids");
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
			static const st_name Key = Intern("company_id"), ModelName = Intern("res.company");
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

		// An amount of money is kept to the decimals of its currency.
		void RoundMoney(FEnv* Env, st_id Currency, FVal& Amount)
		{
			static const st_name ModelName = Intern("res.currency"), PlacesName = Intern("decimal_places");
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
						throw FError("model '" + Model->NameS + "' has no field '" + NameOf(Kv.first) + "'");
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
						throw FError("model '" + Model->NameS + "' has no field '" + NameOf(Kv.first) + "'");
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
				static const st_name AsideMark = Intern("aside");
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

		std::vector<st_id> IdList(const std::string& Where, const st_value& Value)
		{
			std::vector<st_id> Ids;
			if (Value.type == ST_IDS)
			{
				Ids.assign(Value.u.ids, Value.u.ids + Value.len);
			}
			else if (Value.type == ST_INT || Value.type == ST_REF)
			{
				Ids.push_back(Value.u.i);
			}
			else if (Value.type != ST_NULL)
			{
				throw FError("searching on " + Where + " takes a record id or a list of them");
			}
			return Ids;
		}

		// The environment a search is being prepared for; none while a rule is.
		thread_local FEnv* GSearching = nullptr;

		// The given records with all those below them (child_of) or above them
		// (parent_of) in the tree that the model's "parent_id" makes.
		std::vector<st_id> TreeIds(FModelClass* Tree, uint32_t Op, const std::string& Where, const st_value& Value)
		{
			static const st_name ParentName = Intern("parent_id");
			FEnv* Env = GSearching;
			if (!Env)
			{
				throw FError("child_of and parent_of cannot be used in a rule");
			}
			const int Parent = Tree->Find(ParentName);
			if (Parent < 0 || Tree->Fields[static_cast<size_t>(Parent)].Type != ST_F_MANY2ONE || Tree->Fields[static_cast<size_t>(Parent)].Co != Tree || !Tree->Fields[static_cast<size_t>(Parent)].Stored() || Tree->Fields[static_cast<size_t>(Parent)].bInherited)
			{
				throw FError("model '" + Tree->NameS + "' has no 'parent_id' that makes a tree of its records, so child_of and parent_of cannot be used on it");
			}
			std::vector<st_id> All = IdList(Where, Value);
			std::unordered_set<st_id> Seen(All.begin(), All.end());
			std::vector<st_id> Frontier = All;
			FCache* Cache = Env->Cache(Tree);
			while (!Frontier.empty())
			{
				std::vector<st_id> Next;
				if (Op == ST_CHILD_OF)
				{
					FStoreTerm Below;
					Below.Column = Tree->Fields[static_cast<size_t>(Parent)].Column;
					Below.Op = ST_IN;
					Below.Ids = Frontier;
					// access: none, the whole tree is walked; the search the ids go into is narrowed by the rules
					Next = Env->Store().Search(Tree->Table, {Below}, FStorePage{});
				}
				else
				{
					for (st_id Id : Frontier)
					{
						st_value Above{};
						if (!CellGet(Env, Cache, Cache->Row(Id), static_cast<uint32_t>(Parent), &Above))
						{
							Env->Abi.error = 0; // no such record: it has nothing above it
							continue;
						}
						if (Above.type == ST_REF)
						{
							Next.push_back(Above.u.i);
						}
					}
				}
				Frontier.clear();
				for (st_id Id : Next)
				{
					if (Seen.insert(Id).second)
					{
						Frontier.push_back(Id);
						All.push_back(Id);
					}
				}
			}
			return All;
		}

		// Turns one search condition on `Model` into what the store understands. `Path` is a
		// field name, "id", or a walk through relational fields ("line_ids.price").
		FStoreTerm SearchTerm(FModelClass* Model, std::string_view Path, uint32_t Op, const st_value& Value)
		{
			const size_t Dot = Path.find('.');
			const std::string Head(Path.substr(0, Dot));
			const std::string_view Rest = Dot == std::string_view::npos ? std::string_view() : Path.substr(Dot + 1);
			const std::string Where = "'" + Model->NameS + "." + Head + "'";
			const bool bLists = Op == ST_IN || Op == ST_NOT_IN;
			FStoreTerm Term;
			Term.Op = Op;

			if (Head == "id")
			{
				if (!Rest.empty())
				{
					throw FError("'id' is a record's own number, not a link to other records");
				}
				Term.Column = "id";
				if (Op == ST_CHILD_OF || Op == ST_PARENT_OF)
				{
					Term.Op = ST_IN;
					Term.Ids = TreeIds(Model, Op, Where, Value);
					return Term;
				}
				if (bLists)
				{
					Term.Ids = IdList(Where, Value);
				}
				else
				{
					if (Value.type != ST_INT && Value.type != ST_REF && Value.type != ST_NULL)
					{
						throw FError("searching on 'id' takes a record id");
					}
					Term.Value = FVal::From(Value);
					if (Term.Value.Type == ST_REF)
					{
						Term.Value.Type = ST_INT;
					}
				}
				return Term;
			}
			const int Fi = Model->Find(Intern(Head));
			if (Fi < 0)
			{
				throw FError(NoSuchField(Model, Head));
			}
			const FField& Field = Model->Fields[static_cast<size_t>(Fi)];
			if (GSearching)
			{ // a search by a field kept from the user would tell what it holds, a guess at a time
				RequireShown(GSearching, Model, Field);
			}

			if (Field.bInherited)
			{ // kept on the delegated parent record: the condition applies there
				FModelClass* Pm = Model->Reg->Get(Field.ParentModel);
				Term.Link = std::make_shared<FStoreLink>();
				Term.Link->Kind = FStoreLink::Parent;
				Term.Link->Table = Pm->Table;
				Term.Link->Column = Model->Fields[static_cast<size_t>(Model->Find(Field.ViaLink))].Column;
				Term.Link->Terms.push_back(SearchTerm(Pm, Path, Op, Value));
				return Term;
			}

			if (Field.Computed() && !Field.Stored())
			{
				throw FError("searching on " + Where + " is not supported: it is not stored (declare it with .stored() to search on it)");
			}
			if (Rest.empty() && (Op == ST_CHILD_OF || Op == ST_PARENT_OF))
			{
				if (Field.Type != ST_F_MANY2ONE || !Field.Co || !Field.Stored())
				{
					throw FError(Where + " is not a stored link to one record, so child_of and parent_of cannot be used on it");
				}
				Term.Column = Field.Column;
				Term.Op = ST_IN;
				Term.Ids = TreeIds(Field.Co, Op, Where, Value);
				return Term;
			}
			const bool bRelational = Field.Type == ST_F_MANY2ONE || IsMany(Field.Type);
			if (!Rest.empty() && !bRelational)
			{
				throw FError(Where + " does not refer to other records, so '" + std::string(Path) + "' cannot be searched");
			}
			if (bRelational && (!Rest.empty() || IsMany(Field.Type)))
			{
				if (!Field.Co)
				{
					throw FError(Where + " refers to model '" + NameOf(Field.Comodel) + "', which is not installed");
				}
				auto Link = std::make_shared<FStoreLink>();
				Link->Table = Field.Co->Table;
				if (Field.Type == ST_F_MANY2ONE)
				{
					Link->Kind = FStoreLink::Parent;
					Link->Column = Field.Column;
				}
				else if (Field.Type == ST_F_ONE2MANY)
				{
					Link->Kind = FStoreLink::Children;
					Link->Column = Field.Co->Fields[static_cast<size_t>(Field.Co->Find(Field.Inverse))].Column;
				}
				else
				{
					Link->Kind = FStoreLink::Related;
					Link->Rel = Field.RelTable;
					Link->RelMine = Field.RelCol1;
					Link->RelOther = Field.RelCol2;
				}
				if (!Rest.empty())
				{ // "some linked record meets the rest of the path"
					Link->Terms.push_back(SearchTerm(Field.Co, Rest, Op, Value));
				}
				else
				{ // the list itself: compared with record ids, or with null or False for "has none"
					if (Op != ST_EQ && Op != ST_NE && !bLists)
					{
						throw FError(Where + " lists records; search it with =, !=, in or not in");
					}
					const bool bNegative = Op == ST_NE || Op == ST_NOT_IN;
					if (Value.type == ST_NULL || (Value.type == ST_BOOL && !Value.u.i))
					{
						Link->bNegate = !bNegative;
					}
					else
					{
						Link->bNegate = bNegative;
						FStoreTerm In;
						In.Column = "id";
						In.Op = ST_IN;
						In.Ids = IdList(Where, Value);
						Link->Terms.push_back(std::move(In));
					}
				}
				if (FEnv* Env = GSearching; Env && !Env->bSu)
				{ // a user cannot find out about linked records they may not read: those do not count
					RequireRight(Env, Field.Co, ST_PERM_READ);
					for (FStoreTerm& Rule : RuleTerms(Env, Field.Co, ST_PERM_READ))
					{
						Link->Terms.push_back(std::move(Rule));
					}
				}
				Term.Link = std::move(Link);
				return Term;
			}

			if (!Field.Stored())
			{
				throw FError("searching on " + Where + " is not supported: it is not stored" +
				             (Field.Computed() ? " (declare it with .stored() to search on it)" : ""));
			}
			Term.Column = Field.Column;
			if (bLists)
			{
				if (Field.Type != ST_F_INT && Field.Type != ST_F_MANY2ONE)
				{
					throw FError("'in' on " + Where + " is not supported: it works on whole numbers and links");
				}
				Term.Ids = IdList(Where, Value);
			}
			else
			{
				// False stands for "has none", as Odoo writes it, where it is no value of the field's own.
				const bool bOwn = Field.Type == ST_F_BOOL || Field.Type == ST_F_INT || Field.Type == ST_F_FLOAT || Field.Type == ST_F_MONETARY;
				const bool bNone = !bOwn && Value.type == ST_BOOL && !Value.u.i;
				Term.Value = bNone ? FVal{} : Checked(Model, Field, Value);
			}
			return Term;
		}

		// The conditions of a search, as the store understands them: all must hold.
		// An "and", "or" or "not" stands before the conditions it applies to, so the
		// list is read from its end: what each one applies to is then already known.
		std::vector<FStoreTerm> SearchTerms(FEnv* Env, FModelClass* Model, const st_domain& Domain)
		{
			if (Model->bAbstract)
			{
				throw FError("model '" + Model->NameS + "' is abstract and cannot be searched");
			}
			const bool bChecked = Env && !Env->bSu; // a user's search: the right to read, and the record rules
			if (bChecked)
			{
				RequireRight(Env, Model, ST_PERM_READ);
			}
			struct FSearchingFor
			{
				FEnv* Before = GSearching;
				explicit FSearchingFor(FEnv* Env)
				{
					GSearching = Env;
				}
				~FSearchingFor()
				{
					GSearching = Before;
				}
			} SearchingFor(Env);
			struct FEntry
			{
				FStoreTerm Term;
				int Depth = 1;
			};
			std::vector<FEntry> Stack;
			static const st_name ActiveName = Intern("active"), ActiveTest = Intern("active_test");
			// Set once the conditions name "active" themselves or ask for archived records; the context can ask too.
			bool bArchivedToo = Model->ActiveSlot < 0 || !Env;
			if (const FVal* Test = Env ? Env->Ctx(ActiveTest) : nullptr; Test && Test->Type == ST_BOOL && !Test->IntValue)
			{
				bArchivedToo = true;
			}
			const auto Pop = [&Stack]()
			{
				if (Stack.empty())
				{
					throw FError("the search conditions are incomplete: an \"and\", \"or\" or \"not\" has nothing after it to apply to");
				}
				FEntry Top = std::move(Stack.back());
				Stack.pop_back();
				return Top;
			};
			for (uint32_t Index = Domain.n; Index-- > 0;)
			{
				const st_term& Term = Domain.terms[Index];
				FEntry Entry;
				if (Term.op == ST_AND || Term.op == ST_OR)
				{
					const FStoreTerm::EGroup Group = Term.op == ST_AND ? FStoreTerm::All : FStoreTerm::Any;
					FEntry First = Pop(), Second = Pop();
					// "a or (b or c)" is one list of three: long lists stay flat however they were written.
					if (Second.Term.Group == Group && (First.Term.Group != Group || Second.Term.Parts.size() > First.Term.Parts.size()))
					{
						std::swap(First, Second);
					}
					if (First.Term.Group == Group)
					{
						Entry = std::move(First);
					}
					else
					{
						Entry.Term.Group = Group;
						Entry.Depth = First.Depth + 1;
						Entry.Term.Parts.push_back(std::move(First.Term));
					}
					if (Second.Term.Group == Group)
					{
						Entry.Depth = std::max(Entry.Depth, Second.Depth);
						for (FStoreTerm& Part : Second.Term.Parts)
						{
							Entry.Term.Parts.push_back(std::move(Part));
						}
					}
					else
					{
						Entry.Depth = std::max(Entry.Depth, Second.Depth + 1);
						Entry.Term.Parts.push_back(std::move(Second.Term));
					}
				}
				else if (Term.op == ST_NOT)
				{
					FEntry Part = Pop();
					Entry.Term.Group = FStoreTerm::Not;
					Entry.Depth = Part.Depth + 1;
					Entry.Term.Parts.push_back(std::move(Part.Term));
				}
				else if (Term.op == ST_TRUE || Term.op == ST_WITH_ARCHIVED)
				{
					Entry.Term.Group = FStoreTerm::All; // every one of no conditions holds
					bArchivedToo = bArchivedToo || Term.op == ST_WITH_ARCHIVED;
				}
				else
				{
					bArchivedToo = bArchivedToo || Term.field == ActiveName;
					Entry.Term = SearchTerm(Model, NameOf(Term.field), Term.op, Term.value);
				}
				if (Entry.Depth > 64)
				{
					throw FError("the search conditions are nested too deeply");
				}
				Stack.push_back(std::move(Entry));
			}
			std::vector<FStoreTerm> Terms;
			for (auto It = Stack.rbegin(); It != Stack.rend(); ++It)
			{
				Terms.push_back(std::move(It->Term));
			}
			if (!bArchivedToo)
			{ // archived records stay out of sight
				FStoreTerm Active;
				Active.Column = Model->Fields[static_cast<size_t>(Model->ActiveSlot)].Column;
				Active.Op = ST_EQ;
				Active.Value.Type = ST_BOOL;
				Active.Value.IntValue = 1;
				Terms.push_back(std::move(Active));
			}
			if (Env && !Model->OffRecords.empty())
			{ // a switched-off app's records stay out of sight, archived or not
				FStoreTerm Off;
				Off.Column = "id";
				Off.Op = ST_NOT_IN;
				Off.Ids = Model->OffRecords;
				Terms.push_back(std::move(Off));
			}
			if (bChecked)
			{
				// speed: the rules are turned into store conditions again at every search; per
				// environment they change only with the user's access or the context's company.
				for (FStoreTerm& Rule : RuleTerms(Env, Model, ST_PERM_READ))
				{
					Terms.push_back(std::move(Rule));
				}
			}
			return Terms;
		}

		// The order and slice a search asks for. Without an order the model's own
		// applies; records that tie always come in id order, so pages never overlap.
		FStorePage SearchPage(FModelClass* Model, const st_domain& Domain)
		{
			FStorePage Page;
			Page.Limit = Domain.limit;
			Page.Offset = Domain.offset;
			if (Domain.norder)
			{
				for (uint32_t Index = 0; Index < Domain.norder; ++Index)
				{
					Page.Order.push_back({OrderColumn(Model, Domain.order[Index].field), Domain.order[Index].desc != 0});
				}
			}
			else
			{
				Page.Order = Model->Order;
			}
			for (const FStoreOrder& Key : Page.Order)
			{
				if (Key.Column == "id")
				{
					return Page;
				}
			}
			Page.Order.push_back({"id", false});
			return Page;
		}

		st_rs STRATA_CALL BaseSearch(st_call* Call, st_domain Domain) noexcept
		{
			const FEntry Env = Enter(Call->env);
			try
			{
				FCache* Cache = C(Call->self.cache);
				FModelClass* Model = Cache->Cls;
				const std::vector<FStoreTerm> Terms = SearchTerms(Env, Model, Domain);
				for (uint32_t Index = 0; Index < Domain.norder; ++Index)
				{ // the order of the answer would tell it too
					if (const int Fi = Model->Find(Domain.order[Index].field); Fi >= 0)
					{
						RequireShown(Env, Model, Model->Fields[static_cast<size_t>(Fi)], " to order by");
					}
				}
				const FStorePage Page = SearchPage(Model, Domain);
				Flush(Env); // stored computed values that are out of date are settled first
				// access: SearchTerms added the record rules
				std::vector<st_id> Ids = Env->Store().Search(Model->Table, Terms, Page);
				Env->CheckMemory(Ids.size() * (Cache->Cells.size() * (sizeof(st_cell) + 1) + 64));
				const st_rs Found = Browse(Env, Cache, Ids.data(), static_cast<uint32_t>(Ids.size()));
				MarkSeen(Env, Cache, Found);
				return Found;
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
			}
			return st_rs{};
		}

		int64_t STRATA_CALL BaseSearchCount(st_call* Call, st_domain Domain) noexcept
		{
			const FEntry Env = Enter(Call->env);
			try
			{
				FModelClass* Model = C(Call->self.cache)->Cls;
				const std::vector<FStoreTerm> Terms = SearchTerms(Env, Model, Domain);
				Flush(Env);
				// access: SearchTerms added the record rules
				return Env->Store().Count(Model->Table, Terms, Domain.limit);
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
			}
			return 0;
		}

		st_str STRATA_CALL BaseDisplayName(st_call* Call) noexcept
		{
			const FEntry Env = Enter(Call->env);
			try
			{
				if (Call->self.n == 0)
				{
					return st_str{"", 0};
				}
				FCache* Cache = C(Call->self.cache);
				FModelClass* Model = Cache->Cls;
				if (Model->RecName)
				{
					st_value Value{};
					if (!CellGet(Env, Cache, Call->self.rows[0], static_cast<uint32_t>(Model->Find(Model->RecName)), &Value))
					{
						return st_str{"", 0};
					}
					if (Value.type == ST_STR)
					{
						return st_str{Value.u.s, Value.len};
					}
				}
				const st_blob* Blob = Env->Blob(Model->NameS + "," + std::to_string(Cache->Ids[Call->self.rows[0]]));
				return st_str{Blob->data, Blob->len};
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
			}
			return st_str{"", 0};
		}

		// ---- host functions that work on an environment ---------------------------------

		st_cache* STRATA_CALL ApiEnvCache(st_env* RawEnv, st_name Model)
		{
			const FEntry Env = Enter(RawEnv);
			FModelClass* Cls = Env->Reg->Get(Model);
			if (!Cls)
			{
				Env->SetError("there is no model '" + NameOf(Model) + "' (is the app that defines it installed?)");
				return nullptr;
			}
			return &Env->Cache(Cls)->Abi;
		}
		st_rs STRATA_CALL ApiBrowse(st_env* Env, st_cache* Cache, const st_id* Ids, uint32_t Count)
		{
			return Browse(Enter(Env), C(Cache), Ids, Count);
		}
		int STRATA_CALL ApiCellGet(st_env* RawEnv, st_cache* RawCache, uint32_t Row, uint32_t Slot, st_value* Out)
		{
			const FEntry Env = Enter(RawEnv);
			FCache* Cache = C(RawCache);
			if (!CellGet(Env, Cache, Row, Slot, Out))
			{
				return 0;
			}
			const FField& Field = Cache->Cls->Fields[Slot];
			if (Out->type != ST_IDS || Out->len == 0 || !IsMany(Field.Type) || !Field.Co)
			{
				return 1;
			}
			try
			{                                // a list read as ids shows what following it shows (RelGet)
				if (Narrowed(Env, Field.Co)) // untested (always so): of a model without rules, and without archived records, everything is shown: asked for nothing
				{
					const std::vector<st_id> Mine = ShownOf(Env, Field.Co, std::vector<st_id>(Out->u.ids, Out->u.ids + Out->len));
					auto* Kept = static_cast<st_id*>(Env->Arena.Alloc(std::max<size_t>(Mine.size(), 1) * sizeof(st_id)));
					std::copy(Mine.begin(), Mine.end(), Kept);
					Out->u.ids = Kept;
					Out->len = static_cast<uint32_t>(Mine.size());
				}
				return 1;
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
			}
			return 0;
		}
		int STRATA_CALL ApiEnsureLoaded(st_env* Env, st_cache* Cache, uint32_t Slot)
		{
			return EnsureLoaded(Enter(Env), C(Cache), Slot) ? 1 : 0;
		}
		st_rs STRATA_CALL ApiRelGet(st_env* Env, st_cache* Cache, uint32_t Row, uint32_t Slot)
		{
			return RelGet(Enter(Env), C(Cache), Row, Slot);
		}
		void* STRATA_CALL ApiAlloc(st_env* Env, uint64_t Bytes)
		{
			return Owner(Env)->Arena.Alloc(static_cast<size_t>(Bytes));
		}

		int STRATA_CALL ApiCellSet(st_env* RawEnv, st_cache* RawCache, uint32_t Row, uint32_t Slot, st_value Value)
		{
			const FEntry Env = Enter(RawEnv);
			FCache* Cache = C(RawCache);
			try
			{
				if (Row >= Cache->Ids.size() || Slot >= Cache->Cls->Fields.size())
				{
					throw FError("set: no such record or field");
				}
				const FField& Field = Cache->Cls->Fields[Slot];
				if (Field.Computed())
				{ // inside its compute method this is how the value is given
					for (auto It = Env->Computing.rbegin(); It != Env->Computing.rend(); ++It)
					{
						if (It->Cls == Cache->Cls && (It->Slot == Slot || (It->Method && It->Method == Field.Compute)))
						{
							Assign(Env, *It, Cache, Row, Field, Value);
							return 1;
						}
					}
				}
				// speed: setting one field of one record goes the whole way of a write (a values object,
				// a record set, the method chain, the checks of every kind). A plain stored field no
				// method extends and nothing depends on could be set in the cache and noted for the next
				// flush directly: this is the inner step of every "for each record, set a field" loop.
				Base::Write(FRecordset(RawEnv, Env->Rows(Cache, {Row})), MakeVals(Env, {{Cache->Cls->Fields[Slot].Name, Value}}));
				return 1;
			}
			catch (const std::exception& Ex)
			{
				Env->Fail(Ex);
			}
			return 0;
		}

		int STRATA_CALL ApiFlush(st_env* RawEnv)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				Flush(Env);
				return 1;
			}
			catch (const std::exception& Ex)
			{
				Env->Fail(Ex);
			}
			return 0;
		}
		int STRATA_CALL ApiCommit(st_env* RawEnv)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				Env->Commit();
				return 1;
			}
			catch (const std::exception& Ex)
			{
				Env->Fail(Ex);
			}
			return 0;
		}
		int STRATA_CALL ApiRollback(st_env* RawEnv)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				Env->Rollback();
				return 1;
			}
			catch (const std::exception& Ex)
			{
				Env->Fail(Ex);
			}
			return 0;
		}
		uint32_t STRATA_CALL ApiSavepoint(st_env* RawEnv)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				return Env->Savepoint();
			}
			catch (const std::exception& Ex)
			{
				Env->Fail(Ex);
			}
			return 0;
		}
		int STRATA_CALL ApiSavepointEnd(st_env* RawEnv, uint32_t Savepoint, int Keep)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				Env->SavepointEnd(Savepoint, Keep != 0);
				return 1;
			}
			catch (const std::exception& Ex)
			{
				Env->Fail(Ex);
			}
			return 0;
		}

		st_vals* STRATA_CALL ApiValsNew(st_env* RawEnv)
		{
			const FEntry Env = Enter(RawEnv);
			Env->Vals.emplace_back();
			Env->Vals.back().Env = Env;
			return reinterpret_cast<st_vals*>(&Env->Vals.back());
		}
		void STRATA_CALL ApiValsSet(st_vals* Vals, st_name Field, st_value Value)
		{
			auto* Ptr = reinterpret_cast<FValsObj*>(Vals);
			if (Value.type == ST_STR)
			{
				Value.u.s = Ptr->Env->Blob(std::string_view(Value.u.s, Value.len))->data; // keep our own copy
			}
			if ((Value.type == ST_IDS || Value.type == ST_IDS_ADD || Value.type == ST_IDS_REMOVE) && Value.len)
			{
				auto* Copy = static_cast<st_id*>(Ptr->Env->Arena.Alloc(sizeof(st_id) * Value.len));
				std::copy(Value.u.ids, Value.u.ids + Value.len, Copy);
				Value.u.ids = Copy;
			}
			if (Value.type == ST_COMMANDS && Value.len)
			{
				auto* Copy = static_cast<st_command*>(Ptr->Env->Arena.Alloc(sizeof(st_command) * Value.len));
				std::copy(static_cast<const st_command*>(Value.u.p), static_cast<const st_command*>(Value.u.p) + Value.len, Copy);
				for (uint32_t Index = 0; Index < Value.len; ++Index)
				{
					if (Copy[Index].ids && Copy[Index].n)
					{
						auto* Ids = static_cast<st_id*>(Ptr->Env->Arena.Alloc(sizeof(st_id) * Copy[Index].n));
						std::copy(Copy[Index].ids, Copy[Index].ids + Copy[Index].n, Ids);
						Copy[Index].ids = Ids;
					}
				}
				Value.u.p = Copy;
			}
			for (auto& Kv : Ptr->Items)
			{
				if (Kv.first == Field)
				{
					Kv.second = Value;
					return;
				}
			}
			Ptr->Items.emplace_back(Field, Value);
		}
		int STRATA_CALL ApiValsGet(const st_vals* Vals, st_name Field, st_value* Out)
		{
			const auto* ValsObj = reinterpret_cast<const FValsObj*>(Vals);
			for (const auto& Kv : ValsObj->Items)
			{
				if (Kv.first == Field)
				{
					*Out = Kv.second;
					return 1;
				}
			}
			return 0;
		}
		uint32_t STRATA_CALL ApiValsCount(const st_vals* Vals)
		{
			return static_cast<uint32_t>(reinterpret_cast<const FValsObj*>(Vals)->Items.size());
		}
		void STRATA_CALL ApiValsAt(const st_vals* Vals, uint32_t Index, st_name* Field, st_value* Value)
		{
			const auto& Kv = reinterpret_cast<const FValsObj*>(Vals)->Items[Index];
			*Field = Kv.first;
			*Value = Kv.second;
		}

		void STRATA_CALL ApiSetError(st_env* Env, uint32_t Kind, const char* Msg, uint64_t Len)
		{
			Owner(Env)->SetError(std::string_view(Msg, static_cast<size_t>(Len)), Kind);
		}
		st_str STRATA_CALL ApiGetError(st_env* Env)
		{
			const FEnv* Host = Owner(Env);
			return st_str{Host->Error.data(), Host->Error.size()};
		}
		void STRATA_CALL ApiClearError(st_env* Env)
		{
			Owner(Env)->Abi.error = 0;
		}

		// A context value changes: what was worked out from it is worked out again when next read.
		void ContextChanged(FEnv* Env, const std::vector<std::pair<st_name, FVal>>& Frame)
		{
			static const st_name Lang = Intern("lang"), Company = Intern("company_id");
			for (const auto& [Key, Value] : Frame)
			{
				if (Key == Lang)
				{
					const FVal* Now = Env->Ctx(Lang);
					GLang = Now && Now->IsText() ? Now->StringValue : std::string();
				}
				if (Key == Company)
				{ // rules that name the user's company now choose other records
					++Env->SeenEpoch;
				}
				auto Found = Env->Reg->ContextDependents.find(Key);
				if (Found != Env->Reg->ContextDependents.end())
				{
					Invalidate(Env, Found->second);
				}
			}
		}
		int STRATA_CALL ApiContextGet(st_env* RawEnv, st_name Key, st_value* Out)
		{
			const FEntry Env = Enter(RawEnv);
			static const st_name Company = Intern("company_id");
			try
			{
				if (Key == Company && !Env->bSu && Env->Ctx(Key))
				{ // a company the context names must be one of the user's (throws otherwise)
					UserCompany(Env, PlanOf(Env));
				}
				if (const FVal* Set = Env->Ctx(Key))
				{
					*Out = Set->View();
					return 1;
				}
				if (Key == Company)
				{
					if (const st_id Id = CompanyOf(Env))
					{
						*Out = FValue(static_cast<int64_t>(Id)).Raw;
						return 1;
					}
				}
			}
			catch (const FAccessError& Refused)
			{ // a company that is not the user's: the caller is told, not given an empty answer
				Env->Fail(Refused);
			}
			catch (const std::exception&)
			{ // no storage to ask: as if not set
			}
			*Out = st_value{};
			return 0;
		}
		uint32_t STRATA_CALL ApiContextPush(st_env* RawEnv, const st_vals* Values)
		{
			const FEntry Env = Enter(RawEnv);
			std::vector<std::pair<st_name, FVal>> Frame;
			if (Values)
			{
				for (const auto& [Key, Value] : reinterpret_cast<const FValsObj*>(Values)->Items)
				{
					Frame.emplace_back(Key, FVal::From(Value));
				}
			}
			Env->Context.push_back(std::move(Frame));
			ContextChanged(Env, Env->Context.back());
			return static_cast<uint32_t>(Env->Context.size());
		}
		void STRATA_CALL ApiContextPop(st_env* RawEnv, uint32_t Pushed)
		{
			const FEntry Env = Enter(RawEnv);
			while (Pushed && Env->Context.size() >= Pushed)
			{
				const std::vector<std::pair<st_name, FVal>> Frame = std::move(Env->Context.back());
				Env->Context.pop_back();
				ContextChanged(Env, Frame);
			}
		}

		int STRATA_CALL ApiIncrement(st_env* RawEnv, st_rs Record, st_name FieldName, int64_t By, int64_t* Before)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				FCache* Cache = C(Record.cache);
				FModelClass* Model = Cache->Cls;
				const int Slot = Model->Find(FieldName);
				if (Record.n != 1 || Slot < 0 || Model->Fields[static_cast<size_t>(Slot)].Type != ST_F_INT || !Model->Fields[static_cast<size_t>(Slot)].Stored() || Model->Fields[static_cast<size_t>(Slot)].bInherited ||
				    Model->Fields[static_cast<size_t>(Slot)].Computed())
				{
					throw FError("increment takes one record and a stored whole-number field of its model");
				}
				RequireRight(Env, Model, ST_PERM_WRITE);
				RequireRows(Env, Model, ST_PERM_WRITE, {Cache->Ids[Record.rows[0]]});
				WriteComputed(Env); // what waits goes first, so the order of changes holds
				const int64_t Was = Env->Store().Increment(Model->Table, Model->Fields[static_cast<size_t>(Slot)].Column, Cache->Ids[Record.rows[0]], By);
				Cache->Set(Record.rows[0], static_cast<uint32_t>(Slot), FVal::OfInt(Was + By));
				*Before = Was;
				return 1;
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
				return 0;
			}
		}

		st_rs STRATA_CALL ApiCreateMany(st_env* RawEnv, st_rs ModelRs, st_vals* const* Values, uint32_t Count)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				FCache* Cache = C(ModelRs.cache);
				const FRecordset None(Env->Raw(), st_rs{&Cache->Abi, nullptr, 0, 0});
				std::vector<uint32_t> Rows;
				Rows.reserve(Count);
				const uint32_t Mark = Env->Savepoint(); // all of them, or none
				// What record rules say of the new records is asked once, at the end, per model.
				std::map<FModelClass*, std::vector<st_id>> Made;
				struct FCollect
				{
					FEnv* Env;
					bool bMine;
					~FCollect()
					{
						if (bMine)
						{
							Env->CreatedInBatch = nullptr;
						}
					}
				} Collect{Env, !Env->CreatedInBatch};
				if (Collect.bMine)
				{
					Env->CreatedInBatch = &Made;
				}
				IStore& Store = Env->Store();
				Store.BeginBatch();
				try
				{
					for (uint32_t Index = 0; Index < Count; ++Index)
					{
						const FRecordset One = Base::Create(None, FVals(Values[Index]));
						Rows.push_back(One.Raw().rows[0]);
					}
				}
				catch (...)
				{
					Store.EndBatch(false);
					Env->SavepointEnd(Mark, false);
					throw;
				}
				try
				{
					Store.EndBatch(true);
					Flush(Env);
				}
				catch (const std::exception& Problem)
				{
					Env->SavepointEnd(Mark, false);
					Explain(Cache->Cls, Problem);
				}
				try
				{
					for (const auto& [Model, Ids] : Made)
					{
						RequireRows(Env, Model, ST_PERM_CREATE, Ids);
					}
				}
				catch (...)
				{
					Env->SavepointEnd(Mark, false);
					throw;
				}
				Env->SavepointEnd(Mark, true);
				return Env->Rows(Cache, Rows);
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
			}
			return st_rs{};
		}

	} // namespace

	std::string ZoneOf(FEnv* Env)
	{
		static const st_name Tz = Intern("tz");
		const FVal* Given = Env->Ctx(Tz);
		const std::string Zone = Given && Given->Type == ST_STR ? Given->StringValue : std::string();
		try
		{
			return Zone.empty() ? Zone : std::string(std::chrono::locate_zone(Zone)->name());
		}
		catch (const std::runtime_error&)
		{
			throw FError("there is no time zone '" + Zone + "'");
		}
	}

	namespace
	{

		// Grouping by a list of links: by each record linked to. Those the user is not shown count
		// as no link, so that a group never tells of one.
		FStoreGroup ByLinks(FEnv* Env, const FModelClass* Model, const FField& Field, const std::vector<FStoreTerm>& Terms)
		{
			RequireShown(Env, Model, Field);
			FStoreGroup Group;
			Group.Ftype = ST_F_MANY2ONE;
			Group.Rel = FRelSpec{Field.RelTable, Field.RelCol1, Field.RelCol2};
			if (Narrowed(Env, Field.Co)) // untested (always so): of a model without rules, and without archived records, everything is shown: asked for nothing
			{
				std::vector<st_id> Linked;
				for (const std::vector<FVal>& One : Env->Store().Group(Model->Table, Terms, {Group}, {}, {})) // access: Terms hold the record rules
				{
					if (!One[0].IsNull())
					{
						Linked.push_back(One[0].IntValue);
					}
				}
				Group.Only = ShownOf(Env, Field.Co, std::move(Linked));
			}
			return Group;
		}

		int STRATA_CALL ApiReadGroup(st_env* RawEnv, st_rs ModelRs, const st_domain* Domain, const st_name* GroupBy, uint32_t GroupCount, const st_name* Aggregates,
		                             uint32_t AggregateCount, const st_value** Cells, uint32_t* RowCount)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				FModelClass* Model = C(ModelRs.cache)->Cls;
				const auto Own = [&](const std::string& Name, const std::string& Spec) -> const FField&
				{
					const int Index = Model->Find(Intern(Name));
					if (Index < 0)
					{
						throw FError(NoSuchField(Model, Name));
					}
					const FField& Field = Model->Fields[static_cast<size_t>(Index)];
					RequireShown(Env, Model, Field);
					if (Field.bInherited || !Field.Stored() || IsMany(Field.Type))
					{
						throw FError("'" + Spec + "': totals and groups work on fields stored with the record itself");
					}
					return Field;
				};
				const std::vector<FStoreTerm> Terms = SearchTerms(Env, Model, *Domain);
				Flush(Env);
				std::vector<FStoreGroup> By;
				std::vector<uint32_t> Types; // the field type of each column of the result; 0 for a count
				for (uint32_t Index = 0; Index < GroupCount; ++Index)
				{
					const std::string Spec = NameOf(GroupBy[Index]);
					const size_t Colon = Spec.find(':');
					if (const int Links = Model->Find(Intern(Spec)); Links >= 0 && Model->Fields[static_cast<size_t>(Links)].Type == ST_F_MANY2MANY && !Model->Fields[static_cast<size_t>(Links)].Computed())
					{
						By.push_back(ByLinks(Env, Model, Model->Fields[static_cast<size_t>(Links)], Terms));
						Types.push_back(ST_F_MANY2ONE);
						continue;
					}
					const FField& Field = Own(Spec.substr(0, Colon), Spec);
					FStoreGroup Group;
					Group.Column = Field.Column;
					Group.Ftype = Field.Type;
					if (Colon != std::string::npos)
					{
						Group.Granularity = Spec.substr(Colon + 1);
						static const std::set<std::string> Known{"day", "week", "month", "quarter", "year"};
						const bool bHour = Field.Type == ST_F_DATETIME && Group.Granularity == "hour";
						if ((Field.Type != ST_F_DATE && Field.Type != ST_F_DATETIME) || (!Known.count(Group.Granularity) && !bHour))
						{
							throw FError("'" + Spec + "': a date can be grouped by day, week, month, quarter or year, a moment by hour as well; other fields take nothing after their name");
						}
						Group.Zone = Field.Type == ST_F_DATETIME ? ZoneOf(Env) : std::string();
					}
					By.push_back(std::move(Group));
					Types.push_back(Field.Type);
				}
				std::vector<FStoreAggregate> Totals;
				for (uint32_t Index = 0; Index < AggregateCount; ++Index)
				{
					const std::string Spec = NameOf(Aggregates[Index]);
					FStoreAggregate Total;
					if (Spec == "__count")
					{
						Totals.push_back(Total);
						Types.push_back(0);
						continue;
					}
					const size_t Colon = Spec.find(':');
					static const std::pair<const char*, EAggregate> Known[] = {{"sum", EAggregate::Sum}, {"avg", EAggregate::Average}, {"min", EAggregate::Least}, {"max", EAggregate::Most}, {"count", EAggregate::Filled}, {"count_distinct", EAggregate::Different}};
					const std::string Fn = Colon == std::string::npos ? std::string() : Spec.substr(Colon + 1);
					bool bKnown = false;
					for (const auto& [Name, Which] : Known)
					{
						if (Fn == Name)
						{
							Total.Fn = Which;
							bKnown = true;
						}
					}
					if (!bKnown)
					{
						throw FError("'" + Spec + "': a total is written field:sum, field:avg, field:min, field:max, field:count or field:count_distinct, or __count");
					}
					const FField& Field = Own(Spec.substr(0, Colon), Spec);
					const bool bNumber = Field.Type == ST_F_INT || Field.Type == ST_F_FLOAT || Field.Type == ST_F_MONETARY;
					if ((Total.Fn == EAggregate::Sum || Total.Fn == EAggregate::Average) && !bNumber)
					{
						throw FError("'" + Spec + "': only numbers can be added up or averaged");
					}
					Total.Column = Field.Column;
					Total.Ftype = Field.Type;
					Totals.push_back(std::move(Total));
					const bool bCounts = Totals.back().Fn == EAggregate::Filled || Totals.back().Fn == EAggregate::Different;
					Types.push_back(bCounts ? 0 : (Totals.back().Fn == EAggregate::Average ? uint32_t(ST_F_FLOAT) : Field.Type));
				}
				FStorePage Page;
				Page.Limit = Domain->limit;
				Page.Offset = Domain->offset;
				for (uint32_t Index = 0; Index < Domain->norder; ++Index)
				{
					const st_name Wanted = Domain->order[Index].field;
					const auto Column = std::find(Aggregates, Aggregates + AggregateCount, Wanted) - Aggregates;
					const auto Key = std::find(GroupBy, GroupBy + GroupCount, Wanted) - GroupBy;
					if (Column == AggregateCount && Key == GroupCount)
					{
						throw FError("groups are ordered by what they are grouped by or by a total that is asked for, not by '" + NameOf(Wanted) + "'");
					}
					Page.ByResult.emplace_back(static_cast<uint32_t>(Key == GroupCount ? GroupCount + Column : Key), Domain->order[Index].desc != 0);
				}
				// access: SearchTerms added the record rules
				const std::vector<std::vector<FVal>> Found = Env->Store().Group(Model->Table, Terms, By, Totals, Page);
				const size_t Width = Types.size();
				auto* Out = static_cast<st_value*>(Env->Arena.Alloc(sizeof(st_value) * std::max<size_t>(1, Found.size() * Width)));
				for (size_t Row = 0; Row < Found.size(); ++Row)
				{
					for (size_t Column = 0; Column < Width; ++Column)
					{
						const FVal& Value = Found[Row][Column];
						st_value Cell = Value.View();
						if (Cell.type == ST_STR || Cell.type == ST_BYTES)
						{
							Cell.u.s = Env->Blob(std::string_view(Cell.u.s, Cell.len))->data;
						}
						if (Cell.type == ST_INT && Types[Column] == ST_F_MANY2ONE)
						{
							Cell.type = ST_REF;
						}
						if (Cell.type == ST_INT && (Types[Column] == ST_F_FLOAT || Types[Column] == ST_F_MONETARY))
						{
							Cell.type = ST_FLOAT;
							Cell.u.f = static_cast<double>(Value.IntValue);
						}
						if (Cell.type == ST_INT && Types[Column] == ST_F_BOOL)
						{
							Cell.type = ST_BOOL;
						}
						Out[Row * Width + Column] = Cell;
					}
				}
				*Cells = Out;
				*RowCount = static_cast<uint32_t>(Found.size());
				return 1;
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
			}
			return 0;
		}

		// Lends an environment's connection, and so its transaction, to another one for as long as this lives.
		struct FLoan
		{
			FEnv* Owner;
			FEnv* Borrower;
			// The borrower works for the same user, checked the same way; or for `Uid`, whose own access applies.
			FLoan(FEnv* From, FEnv* To, st_id Uid = 0)
				: Owner(From), Borrower(To)
			{
				Borrower->Conn = std::move(Owner->Conn);
				Borrower->bInTx = true;
				Borrower->TxNow = Owner->TxNow;
				Borrower->NextSavepoint = Owner->NextSavepoint;
				Borrower->bWroteAccess = Owner->bWroteAccess;
				Borrower->Kept = Owner->Kept; // untested: without it they are read again, which only takes longer
				if (Uid)
				{
					Borrower->SetWho(FPrincipal{Uid, false});
				}
				else
				{
					Borrower->Context = Owner->Context;
					Borrower->SetWho(Owner->Who);
					Borrower->bSu = Owner->bSu;
					Borrower->Plan = Owner->Plan;
					Borrower->bDraft = Owner->bDraft;
				}
				Owner->bLent = true;
			}
			FLoan(const FLoan&) = delete;
			FLoan& operator=(const FLoan&) = delete;
			~FLoan()
			{
				Borrower->Todo.clear();
				Borrower->Computed.clear();
				Owner->Conn = std::move(Borrower->Conn);
				Borrower->bInTx = false;
				Borrower->Savepoints.clear();
				Owner->NextSavepoint = Borrower->NextSavepoint;
				if (Borrower->bWroteAccess && !Owner->bWroteAccess)
				{ // a batch changed an access table: the transaction is the owner's to commit
					Owner->AccessWritten();
				}
				Owner->bLent = false;
			}
		};

		int STRATA_CALL ApiForEachBatch(st_env* RawEnv, st_rs ModelRs, const st_domain* Domain, uint32_t Batch, int(STRATA_CALL* Fn)(st_env*, st_rs, void*), void* User)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				FModelClass* Model = C(ModelRs.cache)->Cls;
				if (!Batch)
				{
					Batch = 1000;
				}
				Flush(Env);
				// untested: a search that finds anything opened it already; kept for the one that does not
				Env->Store(); // the batches are part of this environment's transaction
				st_id Last = 0;
				bool bMore = true;
				std::vector<uint32_t> Warm; // fields the function read in the batches so far: they come with the search
				while (bMore)
				{
					FEnv Child(Env->Db, Env->Reg);
					const FLoan Loan(Env, &Child);
					std::vector<FStoreTerm> Terms = SearchTerms(&Child, Model, *Domain);
					FStoreTerm After;
					After.Column = "id";
					After.Op = ST_GT;
					After.Value = FVal::OfInt(Last);
					Terms.push_back(std::move(After));
					FStorePage Page;
					Page.Order = {{"id", false}};
					Page.Limit = Batch;
					std::vector<st_id> Ids;
					std::vector<std::vector<FVal>> Values;
					std::vector<std::string> Columns;
					for (uint32_t Slot : Warm)
					{
						Columns.push_back(Model->Fields[Slot].Column);
					}
					// access: SearchTerms added the record rules
					Child.Store().SearchRead(Model->Table, Terms, Page, Columns, Ids, Values);
					if (Ids.empty())
					{
						break;
					}
					Last = Ids.back();
					bMore = Ids.size() == Batch;
					FCache* Batched = Child.Cache(Model);
					const st_rs Records = Browse(&Child, Batched, Ids.data(), static_cast<uint32_t>(Ids.size()));
					MarkSeen(&Child, Batched, Records);
					for (uint32_t Index = 0; Index < Records.n && !Warm.empty(); ++Index)
					{
						for (size_t Column = 0; Column < Warm.size() && Column < Values[Index].size(); ++Column)
						{
							FVal Value;
							std::string Problem;
							if (!Coerce(Model->Fields[Warm[Column]], Values[Index][Column], Value, Problem))
							{
								Value = FVal{};
							}
							Batched->Set(Records.rows[Index], Warm[Column], Value);
						}
					}
					if (!Fn(Child.Raw(), Records, User))
					{
						Child.Rethrow();
					}
					Flush(&Child);
					for (const FField& Field : Model->Fields)
					{ // what was read from storage this time is asked for with the search next time
						const bool bPlain = Field.Stored() && !Field.bInherited && !IsMany(Field.Type) && Field.Type != ST_F_BINARY;
						if (bPlain && Batched->States[Field.Slot][Records.rows[0]] != 0 && std::find(Warm.begin(), Warm.end(), Field.Slot) == Warm.end())
						{
							Warm.push_back(Field.Slot);
						}
					}
				}
				Env->Forget(); // what the batches changed is read again when asked for
				return 1;
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
			}
			return 0;
		}

		st_env* STRATA_CALL ApiEnvSudo(st_env* RawEnv, int On)
		{
			FEnv* Env = Owner(RawEnv);
			return On ? &Env->SudoAbi : &Env->Abi;
		}

		int STRATA_CALL ApiHasGroup(st_env* RawEnv, st_name Xmlid)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				return HasGroup(Env, NameOf(Xmlid)) ? 1 : 0;
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
			}
			return 0;
		}

		int STRATA_CALL ApiCheckAccess(st_env* RawEnv, st_rs Records, uint32_t Perm)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				if (!Records.cache)
				{
					throw FError("an access check needs records of a model");
				}
				RequireRight(Env, C(Records.cache)->Cls, Perm);
				return 1;
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception);
			}
			return 0;
		}

		// The fields of the model declared with `Attr` switched on, of those the user may see.
		int STRATA_CALL ApiFieldsWith(st_env* RawEnv, st_rs Records, st_name Attr, const st_name** Names, uint32_t* Count)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				const FModelClass* Model = C(Records.cache)->Cls;
				std::vector<st_name> Found;
				for (const FField& Field : Model->Fields)
				{
					if (std::find(Field.Marks.begin(), Field.Marks.end(), Attr) != Field.Marks.end() && FieldShown(Env, Model, Field))
					{
						Found.push_back(Field.Name);
					}
				}
				st_name* Out = static_cast<st_name*>(Env->Arena.Alloc(Found.size() * sizeof(st_name) + 1));
				std::copy(Found.begin(), Found.end(), Out);
				*Names = Out;
				*Count = static_cast<uint32_t>(Found.size());
				return 1;
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception); // untested: only when there is no memory left
			}
			return 0;
		}

		// Which of the records another user may do `Perm` to, by that user's own rights and rules.
		int STRATA_CALL ApiUserMay(st_env* RawEnv, st_id Uid, st_rs Records, uint32_t Perm, const st_id** Ids, uint32_t* Count)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				FModelClass* Model = C(Records.cache)->Cls;
				FStoreTerm Among;
				Among.Column = "id";
				Among.Op = ST_IN;
				for (uint32_t Index = 0; Index < Records.n; ++Index)
				{
					Among.Ids.push_back(Records.cache->ids[Records.rows[Index]]);
				}
				std::vector<st_id> Found;
				Flush(Env); // a rule may read a stored computed value
				Env->Store();
				{
					FEnv Other(Env->Db, Env->Reg);
					const FLoan Loan(Env, &Other, Uid);
					if (Uid > 0 && Allowed(&Other, Model, Perm))
					{
						std::vector<FStoreTerm> Terms = RuleTerms(&Other, Model, Perm);
						Terms.push_back(std::move(Among));
						// access: this is the check: the other user's rules, asked of storage for exactly these records
						Found = Other.Store().Search(Model->Table, Terms, FStorePage{});
					}
				}
				st_id* Out = static_cast<st_id*>(Env->Arena.Alloc(Found.size() * sizeof(st_id) + 1));
				std::copy(Found.begin(), Found.end(), Out);
				*Ids = Out;
				*Count = static_cast<uint32_t>(Found.size());
				return 1;
			}
			catch (const std::exception& Exception)
			{
				Env->Fail(Exception); // untested: only after a failure of the database
			}
			return 0;
		}

		int STRATA_CALL ApiCallDynamic(st_env* RawEnv, st_rs Self, st_name Method, const st_value* Args, uint32_t Count, st_value* Ret)
		{
			const FEntry Env = Enter(RawEnv);
			if (!Self.cache)
			{
				Env->SetError("name-based call on a null recordset");
				return 0;
			}
			FModelClass* Model = C(Self.cache)->Cls;
			uint32_t Mid = MethodFind(Method);
			if (!Mid || Mid >= Model->Chains.size() || Model->Chains[Mid].len == 0)
			{
				Env->SetError("model '" + Model->NameS + "' has no method '" + NameOf(Method) + "'");
				return 0;
			}
			st_call Call{RawEnv, Self, &Model->Chains[Mid], 0, Mid};
			return Model->ChainThunks[Mid][0](Model->ChainFns[Mid][0], &Call, Args, Count, Ret);
		}

	} // namespace

	std::vector<FStoreTerm> StoreTerms(FModelClass* Model, const st_domain& Domain)
	{
		return SearchTerms(nullptr, Model, Domain);
	}

	void Flush(FEnv* Env)
	{
		WriteComputed(Env);
		while (!Env->Todo.empty())
		{
			auto It = Env->Todo.begin();
			const std::pair<uint32_t, uint32_t> Key = It->first;
			const std::vector<st_id> Ids(It->second.begin(), It->second.end());
			Env->Todo.erase(It);
			if (!Ids.empty())
			{
				Recompute(Env, Env->Reg->Models[Key.first].get(), Key.second, Ids);
			}
		}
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

	void FillEnvApi(st_host_api& Api)
	{
		Api.env_cache = &ApiEnvCache;
		Api.browse = &ApiBrowse;
		Api.cell_get = &ApiCellGet;
		Api.ensure_loaded = &ApiEnsureLoaded;
		Api.rel_get = &ApiRelGet;
		Api.cell_set = &ApiCellSet;
		Api.commit = &ApiCommit;
		Api.rollback = &ApiRollback;
		Api.savepoint = &ApiSavepoint;
		Api.savepoint_end = &ApiSavepointEnd;
		Api.flush = &ApiFlush;
		Api.alloc = &ApiAlloc;
		Api.vals_new = &ApiValsNew;
		Api.vals_set = &ApiValsSet;
		Api.vals_get = &ApiValsGet;
		Api.vals_count = &ApiValsCount;
		Api.vals_at = &ApiValsAt;
		Api.set_error = &ApiSetError;
		Api.get_error = &ApiGetError;
		Api.clear_error = &ApiClearError;
		Api.call_dynamic = &ApiCallDynamic;
		Api.context_get = &ApiContextGet;
		Api.context_push = &ApiContextPush;
		Api.context_pop = &ApiContextPop;
		Api.create_many = &ApiCreateMany;
		Api.read_group = &ApiReadGroup;
		Api.for_each_batch = &ApiForEachBatch;
		Api.increment = &ApiIncrement;
		Api.env_sudo = &ApiEnvSudo;
		Api.has_group = &ApiHasGroup;
		Api.check_access = &ApiCheckAccess;
		Api.fields_with = &ApiFieldsWith;
		Api.user_may = &ApiUserMay;
	}

	void Lend(FEnv& Owner, FEnv& Borrower, const std::function<void()>& Work)
	{
		Flush(&Owner);
		Owner.Store(); // the work is part of the owner's transaction
		{
			const FLoan Loan(&Owner, &Borrower);
			Work();
			Flush(&Borrower);
		}
		Owner.Forget(); // what the work changed is read again when asked for
	}

	st_rs DraftCreate(FEnv* Env, st_rs Model, st_vals* Values)
	{
		const FModelClass* Class = C(Model.cache)->Cls;
		const st_chain& Chain = Class->Chains[Base::Create.Id];
		st_call Call{Env->Raw(), Model, &Chain, Chain.len - 1, Base::Create.Id}; // the last of the chain is the framework's own
		return BaseCreate(&Call, Values);
	}

	bool DraftWrite(FEnv* Env, st_rs Records, st_vals* Values)
	{
		const FModelClass* Class = C(Records.cache)->Cls;
		const st_chain& Chain = Class->Chains[Base::Write.Id];
		st_call Call{Env->Raw(), Records, &Chain, Chain.len - 1, Base::Write.Id};
		return BaseWrite(&Call, Values) != 0;
	}

	void DefineBaseApp(FAppDef& App)
	{
		App.Name = "base";
		App.Version = "1.1"; // untested: shown, and compared with nothing
		App.Summary = "Built-in base model";
		App.Models.emplace_back();
		FModelDef& ModelDef = App.Models.back();
		ModelDef.App = &App;
		ModelDef.Name = Intern("base");
		FVal Yes;
		Yes.Type = ST_BOOL;
		Yes.IntValue = 1;
		ModelDef.Attrs.emplace_back(Intern("abstract"), Yes);
		ModelDef.Methods.push_back({Base::Create.Id, reinterpret_cast<void*>(&BaseCreate), &Detail::TThunk<FRecordset, FVals>::Fn});
		ModelDef.Methods.push_back({Base::Write.Id, reinterpret_cast<void*>(&BaseWrite), &Detail::TThunk<bool, FVals>::Fn});
		ModelDef.Methods.push_back({Base::Unlink.Id, reinterpret_cast<void*>(&BaseUnlink), &Detail::TThunk<bool>::Fn});
		ModelDef.Methods.push_back({Base::Search.Id, reinterpret_cast<void*>(&BaseSearch), &Detail::TThunk<FRecordset, FDomain>::Fn});
		ModelDef.Methods.push_back({Base::SearchCount.Id, reinterpret_cast<void*>(&BaseSearchCount), &Detail::TThunk<int64_t, FDomain>::Fn});
		ModelDef.Methods.push_back({Base::DisplayName.Id, reinterpret_cast<void*>(&BaseDisplayName), &Detail::TThunk<std::string_view>::Fn});
		ModelDef.Methods.push_back({Base::DefaultToday.Id, reinterpret_cast<void*>(&BaseDefaultToday), &Detail::TThunk<FValue>::Fn});
		ModelDef.Methods.push_back({Base::DefaultNow.Id, reinterpret_cast<void*>(&BaseDefaultNow), &Detail::TThunk<FValue>::Fn});
		ModelDef.Methods.push_back({Base::DefaultCompany.Id, reinterpret_cast<void*>(&BaseDefaultCompany), &Detail::TThunk<FValue>::Fn});
	}

} // namespace Strata::Core
