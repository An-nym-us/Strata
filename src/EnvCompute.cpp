// Computed fields: which values a change makes stale, working them out again, storing them.
//
// A computed field is worked out by a method of its model. When a field it depends on changes, the records
// affected are found by following the path backwards, and their value is marked out of date. A value that is
// not stored is then worked out when it is next read; a stored one at the latest before a search or a
// commit, a whole batch of records at a time.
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
			FModelClass* Model = Env->ModelRegistry->Models[First->first.first].get();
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
			Env->StoreToChange().UpdateRows(Model->Table, Columns, Ids, Rows);
		}
	}

	// Fields of some records of `Model` change: marks every computed value that depends on them as out of date.
	void MarkDependentsOutOfDate(FEnv* Env, FModelClass* Model, const std::vector<uint32_t>& Slots, const std::vector<st_id>& Ids, EWhen When)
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
				MarkOutOfDate(Env, Trigger->Target, Trigger->Slot, Ids);
				continue;
			}
			WriteComputed(Env); // the search below must see what was worked out so far
			st_value Value{};
			Value.type = ST_IDS;
			Value.len = static_cast<uint32_t>(Ids.size());
			Value.u.ids = Ids.data();
			// access: none, the framework finds every record whose stored value depends on the change, also ones the user cannot see
			MarkOutOfDate(Env, Trigger->Target, Trigger->Slot, Env->Store().Search(Trigger->Target->Table, {SearchTerm(Trigger->Target, Trigger->Path, ST_IN, Value)}, {}));
		}
	}

	void MarkOutOfDate(FEnv* Env, FModelClass* ModelClass, uint32_t Slot, const std::vector<st_id>& Ids)
	{
		if (Ids.empty())
		{
			return;
		}
		const FField& Field = ModelClass->Fields[Slot];
		FCache* Cache = Env->Caches[ModelClass->Abi.index].get();
		std::set<st_id>* Waiting = Field.Stored() ? &Env->Todo[{ModelClass->Abi.index, Slot}] : nullptr;
		Invalidate(Env, Field.Watchers); // a link about to be worked out again: the lists it puts records in are read again, after it
		std::vector<st_id> News;
		const auto Given = Env->Given.find({ModelClass->Abi.index, Slot});
		for (st_id Id : Ids)
		{
			if (Given != Env->Given.end() && Given->second.count(Id))
			{
				continue;
			}
			if (Cache)
			{
				auto FoundEntry = Cache->RowOf.find(Id);
				if (FoundEntry != Cache->RowOf.end())
				{
					uint8_t& State = Cache->States[Slot][FoundEntry->second];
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
		MarkDependentsOutOfDate(Env, ModelClass, {Slot}, News, EWhen::After); // and so is whatever is computed from this field
	}

	FWatch::FWatch(FEnv* InEnv, const FModelClass* Model, uint32_t Method)
		: Env(InEnv), Before(InEnv->Watched)
	{
		std::vector<std::pair<FCache*, const uint8_t*>> Marks;
		if (Model)
		{
			for (const auto& [From, Undeclared] : Model->Undeclared.at(Method))
			{
				Marks.emplace_back(Env->Cache(From), Undeclared.data());
			}
		}
		Put(Marks);
	}
	FWatch::~FWatch()
	{
		Put(Before);
	}
	void FWatch::Put(const std::vector<std::pair<FCache*, const uint8_t*>>& Marks)
	{
		for (const auto& [Cache, Undeclared] : Env->Watched)
		{
			Cache->Abi.undeclared = nullptr;
		}
		Env->Watched = Marks;
		for (const auto& [Cache, Undeclared] : Env->Watched)
		{
			Cache->Abi.undeclared = Undeclared;
		}
	}

	void RequireDeclared(const FEnv* Env, const FCache* Cache, uint32_t Slot)
	{
		if (!Cache->Abi.undeclared || !Cache->Abi.undeclared[Slot])
		{
			return;
		}
		const FEnv::FComputing& Running = Env->Computing.back();
		const FField& Field = Running.ModelClass->Fields[Running.Slot];
		throw FFault("method '" + Field.ComputeName + "' of '" + Running.ModelClass->NameText + "' reads '" + Cache->ModelClass->NameText + "." + NameToText(Cache->ModelClass->Fields[Slot].Name) + "', which '" + NameToText(Field.Name) +
		             "' does not say it depends on: its value would be wrong once that one changes. Name it in Depends()");
	}

	void RunMethod(FEnv* Env, const FModelClass* Model, uint32_t Method, st_rs Records)
	{
		st_call Call{Env->Raw(), Records, &Model->Chains[Method], 0, Method};
		reinterpret_cast<Detail::TRawFn<void>>(Model->ChainFns[Method][0])(&Call);
		if (Env->Abi.error)
		{
			Env->Rethrow();
		}
	}

	st_value ReadCell(FEnv* Env, FCache* Cache, uint32_t Row, uint32_t Slot)
	{
		st_value Value{};
		if (!CellGet(Env, Cache, Row, Slot, &Value))
		{
			Env->Rethrow(); // untested: the error stays with the environment, and whatever comes next throws it
		}
		return Value;
	}

	void NoteChange(FEnv* Env, const FModelClass* Model, const FField& Field, st_id Id, FVal Before)
	{
		if (!Env->bDraft)
		{
			Env->Changes[{Model->Abi.index, Field.Slot}].emplace(Id, std::move(Before));
		}
	}

	namespace
	{

		// The records of these changes on which one of the fields `Watch` names is no longer what it was.
		std::vector<uint32_t> ReallyChanged(FEnv* Env, FCache* Cache, const FModelClass::FCheck& Watch, const FEnv::FChanges& Changes)
		{
			std::set<st_id> Ids;
			const FAsSystem Framework(Env);
			for (const uint32_t Slot : Watch.Slots)
			{
				const auto Found = Changes.find({Cache->ModelClass->Abi.index, Slot});
				if (Found == Changes.end())
				{
					continue;
				}
				for (const auto& [Id, Before] : Found->second)
				{
					if (Compare(FVal::From(ReadCell(Env, Cache, Cache->Row(Id), Slot)), Before) != 0)
					{
						Ids.insert(Id);
					}
				}
			}
			std::vector<uint32_t> Rows;
			for (const st_id Id : Ids)
			{
				Rows.push_back(Cache->Row(Id));
			}
			return Rows;
		}

	} // namespace

	void TellOfChanges(FEnv* Env)
	{
		constexpr int DeepestTelling = 50;
		const FEnv::FChanges Changes = std::exchange(Env->Changes, {});
		const FWatch Everything(Env);
		struct FTelling
		{
			FEnv* Env;
			const FEnv::FChanges* Before = Env->Telling;
			~FTelling()
			{
				Env->Telling = Before;
				--Env->TellingDepth;
			}
		} Telling{Env};
		++Env->TellingDepth;
		const FModelClass* Last = nullptr;
		for (const auto& [Key, Records] : Changes)
		{
			const FModelClass* Model = Env->ModelRegistry->Models[Key.first].get();
			if (Model == Last)
			{
				continue; // its fields come one after another: they were all seen to with the first
			}
			Last = Model;
			FCache* Cache = Env->Cache(Env->ModelRegistry->Models[Key.first].get());
			for (const FModelClass::FCheck& Watch : Model->AfterChanges)
			{
				const std::vector<uint32_t> Rows = ReallyChanged(Env, Cache, Watch, Changes);
				if (Rows.empty())
				{
					continue;
				}
				if (Env->TellingDepth > DeepestTelling) // untested (> as >=): one round more or less, of so many
				{
					throw FFault("method '" + NameToText(MethodName(Watch.Method)) + "' of '" + Model->NameText + "' keeps changing what it is told of");
				}
				Env->Telling = &Changes;
				RunMethod(Env, Model, Watch.Method, Env->Rows(Cache, Rows));
			}
		}
		Flush(Env); // what they changed in turn: told of while this telling still counts as one
	}

	FGiven::~FGiven()
	{
		for (const auto& [Model, Slot, Id] : Mine)
		{
			Env->Given[{Model, Slot}].erase(Id);
		}
	}
	void FGiven::Protect(const FModelClass* Model, uint32_t Slot, const std::vector<st_id>& Ids)
	{
		SettleComputed(Env, Model, Slot, Ids);
		for (const st_id Id : Ids)
		{
			if (Env->Given[{Model->Abi.index, Slot}].insert(Id).second)
			{
				Mine.emplace_back(Model->Abi.index, Slot, Id);
			}
		}
	}

	void MarkWorkedOutFrom(FEnv* Env, FModelClass* Model, uint32_t Slot, st_id Id)
	{
		const std::string Name = NameToText(Model->Fields[Slot].Name);
		for (const uint32_t Computed : Model->ComputedSlots)
		{
			const std::vector<std::string>& Paths = Model->Fields[Computed].Depends;
			if (std::any_of(Paths.begin(), Paths.end(), [&](const std::string& Path)
			{ return Path.substr(0, Path.find('.')) == Name; }))
			{
				MarkOutOfDate(Env, Model, Computed, {Id});
			}
		}
	}

	void SettleComputed(FEnv* Env, const FModelClass* Model, uint32_t Slot, const std::vector<st_id>& Ids)
	{
		if (const auto Waiting = Env->Todo.find({Model->Abi.index, Slot}); Waiting != Env->Todo.end())
		{
			for (const st_id Id : Ids)
			{
				Waiting->second.erase(Id);
			}
		}
	}

	// A compute method sets a value.
	void Assign(FEnv* Env, FEnv::FComputing& Frame, FCache* Cache, uint32_t Row, const FField& Field, const st_value& Raw)
	{
		FModelClass* Model = Cache->ModelClass;
		const st_id Id = Cache->Ids[Row];
		if (IsMany(Field.Type))
		{ // a list of records that the method gives
			if (Raw.type != ST_IDS && Raw.type != ST_NULL)
			{
				throw FError("field '" + Model->NameText + "." + NameToText(Field.Name) + "' expects a list of records");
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
		if (Field.Stored())
		{
			RequireValue(Env, Model, Field, Value);
		}
		Cache->Set(Row, Field.Slot, Value);
		if (Field.Stored())
		{
			Env->Computed.push_back(FEnv::FComputed{Model->Abi.index, Field.Slot, Id, std::move(Value)});
			auto FoundEntry = Env->Todo.find({Model->Abi.index, Field.Slot});
			if (FoundEntry != Env->Todo.end())
			{
				FoundEntry->second.erase(Id);
			}
		}
		Frame.Assigned[Field.Slot].push_back(Id);
	}

	// Before a compute method runs: what the followed ones of the stored fields it sets held until now.
	static void NoteRecomputed(FEnv* Env, const FModelClass* Model, const FField& Computed, const std::vector<st_id>& Ids)
	{
		if (Model->AfterChanges.empty())
		{
			return;
		}
		std::vector<const FField*> Followed;
		std::vector<std::string> Columns;
		for (const FField& Field : Model->Fields)
		{
			// untested (without "Field.Compute == Computed.Compute"): one that does not change is found to be what it was
			if (Field.bFollowed && Field.Compute == Computed.Compute) // untested (without "Field.bFollowed"): noted for nobody, it only takes time
			{
				Followed.push_back(&Field);
				Columns.push_back(Field.Column);
			}
		}
		if (Followed.empty())
		{
			return;
		}
		// access: none, what is read is compared with what the records hold next and only shown to who may read them
		std::vector<std::vector<FVal>> Rows = Env->Store().Read(Model->Table, Ids, Columns);
		for (size_t Index = 0; Index < Ids.size(); ++Index)
		{
			for (size_t Column = 0; Column < Rows[Index].size(); ++Column)
			{
				NoteChange(Env, Model, *Followed[Column], Ids[Index], std::move(Rows[Index][Column]));
			}
		}
	}
	// The parts of working a field out (Recompute). While that goes on a value's state is 3: it reads as empty.
	namespace
	{
		std::vector<uint32_t> BeginRows(FCache* Cache, uint32_t Slot, const std::vector<st_id>& Ids)
		{
			std::vector<uint32_t> Rows;
			for (const st_id Id : Ids)
			{
				const uint32_t Row = Cache->Row(Id);
				if (!Cache->Gone[Row] && Cache->States[Slot][Row] != 3)
				{
					Cache->States[Slot][Row] = 3; // reads as empty until the method sets it
					Rows.push_back(Row);
				}
			}
			return Rows;
		}

		// Related fields: each record's value is the one at the end of the path.
		void ReadAlongPaths(FEnv* Env, FCache* Cache, const FField& Field, const std::vector<uint32_t>& Rows)
		{
			for (const uint32_t Row : Rows)
			{
				FCache* At = Cache;
				uint32_t AtRow = Row;
				st_value Value{};
				for (size_t Index = 0; Index < Field.Related.size(); ++Index)
				{
					const FField& Other = At->ModelClass->Fields[static_cast<size_t>(At->ModelClass->Find(Field.Related[Index]))];
					if (!CellGet(Env, At, AtRow, Other.Slot, &Value))
					{
						Env->Rethrow();
					}
					if (Index + 1 == Field.Related.size() || Value.type == ST_NULL)
					{
						break;
					}
					At = Env->Cache(Env->ModelRegistry->Get(Other.Comodel));
					AtRow = At->Row(Value.u.i);
				}
				Assign(Env, Env->Computing.back(), Cache, Row, Field, Value);
			}
		}

		void RequireAllSet(const FCache* Cache, const FField& Field, const std::vector<uint32_t>& Rows)
		{
			for (const uint32_t Row : Rows)
			{
				if (Cache->States[Field.Slot][Row] == 3)
				{
					throw FError("method '" + Field.ComputeName + "' did not set '" + NameToText(Field.Name) + "' on " + Cache->ModelClass->NameText + "(" +
					             std::to_string(Cache->Ids[Row]) + ")");
				}
			}
		}

		// The method failed: these records are still out of date.
		void LeaveOutOfDate(FEnv* Env, FCache* Cache, const FField& Field, const std::vector<uint32_t>& Rows)
		{
			for (const uint32_t Row : Rows)
			{
				Cache->States[Field.Slot][Row] = 0;
				if (Field.Stored())
				{
					Env->Todo[{Cache->ModelClass->Abi.index, Field.Slot}].insert(Cache->Ids[Row]);
				}
			}
		}
	} // namespace

	// Works one computed field out for these records, by calling its method once for all of them.
	void Recompute(FEnv* Env, FModelClass* ModelClass, uint32_t Slot, const std::vector<st_id>& Ids)
	{
		const FField& Field = ModelClass->Fields[Slot];
		FCache* Cache = Env->Cache(ModelClass);
		const std::vector<uint32_t> Rows = BeginRows(Cache, Slot, Ids);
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
		NoteRecomputed(Env, ModelClass, Field, Ids);
		Env->Computing.push_back(FEnv::FComputing{ModelClass, Field.Compute, Slot, {}});
		std::string Failed;
		uint32_t Kind = ST_ERROR_REFUSAL; // what the method failed with: a refusal, an access refusal, or a bug
		try
		{
			if (!Field.Related.empty())
			{ // a related field: read the value at the end of the path
				ReadAlongPaths(Env, Cache, Field, Rows);
			}
			else
			{
				const FWatch Declared(Env, ModelClass, Field.Compute);
				RunMethod(Env, ModelClass, Field.Compute, Env->Rows(Cache, Rows));
			}
			RequireAllSet(Cache, Field, Rows);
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
		{
			LeaveOutOfDate(Env, Cache, Field, Rows);
			Detail::Throw(Kind, Failed);
		}
		WriteComputed(Env);
		for (const auto& [Column, Changed] : Assigned)
		{
			Invalidate(Env, ModelClass->Fields[Column].Watchers); // a link that was worked out: the lists it puts records in
			MarkDependentsOutOfDate(Env, ModelClass, {Column}, Changed, EWhen::After);
		}
	}

} // namespace Strata::Core
