// The tables and relation tables of a store kept in memory, and whether a record in them meets the conditions of a search.
// Nothing here locks: whoever calls holds the store's lock (StoreMemory.cpp).
#pragma once

#include "storage/Store.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Strata::Core
{

	using FMemoryRow = std::unordered_map<std::string, FVal>;

	struct FMemoryTable
	{
		st_id Next = 1;
		std::map<st_id, FMemoryRow> Rows;
	};
	// A relation table keeps its pairs in the column order it was first created with.
	struct FMemoryRelation
	{
		std::string HolderColumn, LinkedColumn;
		std::set<std::pair<st_id, st_id>> Pairs;
	};

	class FMemoryTables
	{
	public:
		// The table of that name, made when missing.
		FMemoryTable& Table(const std::string& Name)
		{
			return Tables[Name];
		}
		// The columns given new names by a change of apps that was made lasting, as (table, old name, new name).
		std::set<std::vector<std::string>>& MovesDone()
		{
			return Moves;
		}
		// The relation table as it is kept, to give back what was taken from it.
		FMemoryRelation& KeptRelation(const std::string& Name)
		{
			return Relations[Name];
		}
		// The relation table `RelationTable` names, made when missing. A table kept under other
		// column names (from an app that left) is refused, never read as the other side.
		// `bSwapped`: its pairs have this side's ids second.
		FMemoryRelation& Relation(const FRelSpec& RelationTable, bool& bSwapped);
		// Takes one out with all it holds; none when it is not there.
		std::optional<FMemoryTable> TakeTable(const std::string& Name);
		std::optional<FMemoryRelation> TakeRelation(const std::string& Name);

		// What the record at the end of some links holds in a column; nothing where a link is empty.
		FVal CellAt(st_id Id, const FMemoryRow& Row, const FStorePath& Through, const std::string& Column);

		bool MeetsConditions(st_id Id, const FMemoryRow& Row, const std::vector<FStoreTerm>& Terms);
		bool MeetsOne(st_id Id, const FMemoryRow& Row, const FStoreTerm& Term);

	private:
		friend class FRememberLinks;

		bool IsLinkedRecordMatching(st_id Id, const FMemoryRow& Row, const FStoreLink& Link);
		bool IsParentMatching(const FMemoryRow& Row, const FStoreLink& Link);
		// Whether a child, or a record related through a relation table, of the record `Id` meets Link.Terms.
		bool IsLinkMatching(st_id Id, const FStoreLink& Link);
		// The records that have such a child or related record: the other table read once.
		std::unordered_set<st_id> FindLinkedMatches(const FStoreLink& Link);

		std::unordered_map<std::string, FMemoryTable> Tables;
		std::unordered_map<std::string, FMemoryRelation> Relations;
		std::set<std::vector<std::string>> Moves;
		// While a question is answered (FRememberLinks), what FindLinkedMatches found for each of its links.
		bool bRemembering = false;
		std::unordered_map<const FStoreLink*, std::unordered_set<st_id>> Remembered;
	};

	// Kept while one question about a table is answered, under the store's lock: each link through children or a relation
	// table is then read once, not once for each row the question looks at. Nothing is kept past it, as rows may change
	// between two questions.
	class FRememberLinks
	{
	public:
		explicit FRememberLinks(FMemoryTables& Kept) : Tables(Kept)
		{
			Tables.bRemembering = true; // untested: left out, each row reads the other table again, as before (problem 335)
		}
		~FRememberLinks()
		{
			Tables.bRemembering = false; // untested: no check of a table's rules looks through a link yet, outside of a question
			Tables.Remembered.clear();
		}
		FRememberLinks(const FRememberLinks&) = delete;
		FRememberLinks& operator=(const FRememberLinks&) = delete;

	private:
		FMemoryTables& Tables;
	};

} // namespace Strata::Core
