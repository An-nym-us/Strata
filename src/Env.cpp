// Environments and their column caches.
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

	void SetList(FCache* Cache, uint32_t Row, uint32_t Slot, const std::vector<st_id>& Ids)
	{
		auto* Ptr = static_cast<FIdList*>(Cache->Env->Arena.Alloc(sizeof(uint64_t) + sizeof(st_id) * (Ids.empty() ? 1 : Ids.size())));
		Ptr->Count = Ids.size();
		std::copy(Ids.begin(), Ids.end(), Ptr->Ids);
		Cache->Cells[Slot][Row].p = reinterpret_cast<const st_blob*>(Ptr);
		Cache->States[Slot][Row] = 1;
	}

	// Marks cached to-many values as not loaded, so the next read asks the store again.
	void Invalidate(FEnv* Env, const FField::FTargets& Targets)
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

	st_value CellValue(const FField& Field, st_cell Cell, uint8_t State)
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
		ModelDef.Name = MakePermanentName("base");
		FVal Yes;
		Yes.Type = ST_BOOL;
		Yes.IntValue = 1;
		ModelDef.Attrs.emplace_back(MakePermanentName("abstract"), Yes);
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
