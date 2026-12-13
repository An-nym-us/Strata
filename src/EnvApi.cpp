// The host functions an app calls on an environment (the st_host_api table).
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

		st_cache* STRATA_CALL ApiEnvCache(st_env* RawEnv, st_name Model)
		{
			const FEntry Env = Enter(RawEnv);
			FModelClass* Cls = Env->Reg->Get(Model);
			if (!Cls)
			{
				Env->SetError("there is no model '" + NameToText(Model) + "' (is the app that defines it installed?)");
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
			static const st_name Lang = MakePermanentName("lang"), Company = MakePermanentName("company_id");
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
			static const st_name Company = MakePermanentName("company_id");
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

		// The field a read_group names, for `Spec` ("amount:sum"): one the user is shown, kept in the model's own table.
		const FField& FieldToGroupOrTotal(FEnv* Env, const FModelClass* Model, const std::string& Name, const std::string& Spec)
		{
			const int Index = Model->Find(FindPermanentName(Name));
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
		}

		int STRATA_CALL ApiReadGroup(st_env* RawEnv, st_rs ModelRs, const st_domain* Domain, const st_name* GroupBy, uint32_t GroupCount, const st_name* Aggregates,
		                             uint32_t AggregateCount, const st_value** Cells, uint32_t* RowCount)
		{
			const FEntry Env = Enter(RawEnv);
			try
			{
				FModelClass* Model = C(ModelRs.cache)->Cls;
				const std::vector<FStoreTerm> Terms = SearchTerms(Env, Model, *Domain);
				Flush(Env);
				std::vector<FStoreGroup> By;
				std::vector<uint32_t> Types; // the field type of each column of the result; 0 for a count
				for (uint32_t Index = 0; Index < GroupCount; ++Index)
				{
					const std::string Spec = NameToText(GroupBy[Index]);
					const size_t Colon = Spec.find(':');
					// untested (>= as >): the first field of every model is its id, which is no list of links
					if (const int Links = Model->Find(GroupBy[Index]); Links >= 0 && Model->Fields[static_cast<size_t>(Links)].Type == ST_F_MANY2MANY && !Model->Fields[static_cast<size_t>(Links)].Computed())
					{
						By.push_back(ByLinks(Env, Model, Model->Fields[static_cast<size_t>(Links)], Terms));
						Types.push_back(ST_F_MANY2ONE);
						continue;
					}
					const FField& Field = FieldToGroupOrTotal(Env, Model, Spec.substr(0, Colon), Spec);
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
					const std::string Spec = NameToText(Aggregates[Index]);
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
					const FField& Field = FieldToGroupOrTotal(Env, Model, Spec.substr(0, Colon), Spec);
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
						throw FError("groups are ordered by what they are grouped by or by a total that is asked for, not by '" + NameToText(Wanted) + "'");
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
				return HasGroup(Env, NameToText(Xmlid)) ? 1 : 0;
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
				Env->SetError("model '" + Model->NameS + "' has no method '" + NameToText(Method) + "'");
				return 0;
			}
			st_call Call{RawEnv, Self, &Model->Chains[Mid], 0, Mid};
			return Model->ChainThunks[Mid][0](Model->ChainFns[Mid][0], &Call, Args, Count, Ret);
		}

	} // namespace

	std::string ZoneOf(FEnv* Env)
	{
		static const st_name Tz = MakePermanentName("tz");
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

} // namespace Strata::Core
