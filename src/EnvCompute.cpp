// Computed fields: which values a change makes stale, working them out again, storing them.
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
				throw FError("field '" + Model->NameS + "." + NameToText(Field.Name) + "' expects a list of records");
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
					throw FError("method '" + Field.ComputeName + "' did not set '" + NameToText(Field.Name) + "' on " + Cls->NameS + "(" +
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

} // namespace Strata::Core
