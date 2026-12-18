// Puts the records of a store kept in memory into groups and adds up their totals.
#pragma once

#include "storage/MemoryTables.h"

#include <map>
#include <set>
#include <vector>

namespace Strata::Core
{

	// Groups in the order of their values, those without one last.
	struct FGroupOrder
	{
		bool operator()(const std::vector<FVal>& Left, const std::vector<FVal>& Right) const
		{
			for (size_t Index = 0; Index < Left.size(); ++Index)
			{
				if (Left[Index].IsNull() != Right[Index].IsNull())
				{
					return Right[Index].IsNull();
				}
				const int Order = Left[Index].IsNull() ? 0 : Compare(Left[Index], Right[Index]);
				if (Order != 0)
				{
					return Order < 0;
				}
			}
			return false;
		}
	};

	// One column's total over the records of a group, while they are gone through.
	class FRunningTotal
	{
	public:
		// `bDifferent`: how many different ones there are is asked for.
		void Add(const FVal& Value, bool bDifferent)
		{
			if (Value.IsNull())
			{
				return;
			}
			++Filled;
			Whole += Value.Type == ST_FLOAT ? 0 : Value.IntValue;
			Sum += Value.Type == ST_FLOAT ? Value.FloatValue : static_cast<double>(Value.IntValue);
			if (Least.IsNull() || Compare(Value, Least) < 0) // untested (< as <=): one as small is the same
			{
				Least = Value;
			}
			if (Compare(Value, Most) > 0) // untested (> as >=): one as large is the same
			{
				Most = Value;
			}
			if (bDifferent) // untested: only faster
			{
				Seen.insert({Value});
			}
		}

		// The total asked for; none over no values, except of how many there were.
		FVal Result(const FStoreAggregate& Asked) const
		{
			switch (Asked.TotalKind)
			{
				case EAggregate::Filled:
					return FVal::OfInt(Filled);
				case EAggregate::Different:
					return FVal::OfInt(static_cast<int64_t>(Seen.size()));
				case EAggregate::Least:
					return Least;
				case EAggregate::Most:
					return Most;
				case EAggregate::Average:
					return Filled ? FVal::From(FValue(Sum / static_cast<double>(Filled)).Raw) : FVal{};
				case EAggregate::Sum:
					return !Filled ? FVal{} : (Asked.Ftype == ST_F_INT ? FVal::OfInt(Whole) : FVal::From(FValue(Sum).Raw));
				case EAggregate::Records:
					break; // the group's, not a column's
			}
			return FVal{};
		}

	private:
		int64_t Filled = 0, Whole = 0;
		double Sum = 0;
		FVal Least, Most;
		std::set<std::vector<FVal>, FGroupOrder> Seen;
	};

	// One question for groups: the records it is about are added one by one, then it gives its lines.
	class FMemoryGrouping
	{
	public:
		FMemoryGrouping(FMemoryTables& InTables, const std::vector<FStoreGroup>& InBy, const std::vector<FStoreAggregate>& InAggregates);

		void Add(st_id Id, const FMemoryRow& Row);
		// One line per group: its values, then its totals; those on the page.
		std::vector<std::vector<FVal>> Lines(const FStorePage& Page);

	private:
		struct FGroupTotals
		{
			int64_t Records = 0;
			std::vector<FRunningTotal> Each;
		};

		using FLinks = std::map<st_id, std::vector<FVal>>; // a record, and those it is linked to

		std::vector<std::vector<FVal>> GroupsOf(st_id Id, const FMemoryRow& Row);

		FMemoryTables& Tables;
		const std::vector<FStoreGroup>& By;
		const std::vector<FStoreAggregate>& Aggregates;
		std::vector<FLinks> Links; // beside By; empty where that is a column
		std::map<std::vector<FVal>, FGroupTotals, FGroupOrder> Groups;
	};

} // namespace Strata::Core
