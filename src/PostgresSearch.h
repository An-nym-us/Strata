// Writes the statements that search, count and total a table. Only StorePostgres.cpp uses it.
#pragma once

#include "PostgresQuery.h"
#include "Store.h"

#include <map>
#include <string>
#include <vector>

namespace Strata::Core
{

	// A table's or column's name, quoted by libpq: names come from app definitions.
	std::string QuotedName(PGconn* ServerConnection, const std::string& Name);

	// How SQL writes the four comparisons that put values in order.
	const char* ComparisonSign(uint32_t OperatorCode);

	// One statement over a table, which is known in it as t0. Its values go to `Params`, never into the text.
	class FSearchText
	{
	public:
		FSearchText(PGconn* InConnection, const std::string& InTable, const std::vector<FStoreTerm>& Terms, FParams& InParams);

		// The ids of the records on the page, and these columns of them.
		std::string Records(const FStorePage& Page, const std::vector<std::string>& ColumnList);
		// How many there are; not zero: at most `Most` of them are counted.
		std::string Count(uint32_t Most);
		// One line per group: its values, then its totals.
		std::string Totals(const std::vector<FStoreGroup>& By, const std::vector<FStoreAggregate>& Aggregates, const FStorePage& Page);

	private:
		std::string Quoted(const std::string& Name) const
		{
			return QuotedName(Connection, Name);
		}
		// The column at the end of some links, the tables on the way being joined once each (Joined).
		std::string ColumnOf(const FStorePath& Through, const std::string& Column);
		std::string Conditions(const std::vector<FStoreTerm>& Terms, const std::string& Alias);
		std::string Combined(const FStoreTerm& Term, const std::string& Alias);
		std::string OfLinked(const FStoreLink& Link, const std::string& Alias);
		std::string Comparison(const FStoreTerm& Term, const std::string& ColumnText);
		std::string GroupColumn(const FStoreGroup& Group, size_t Place);

		PGconn* Connection;
		FParams& Params;
		std::string Table;
		int Aliases = 0;                           // the linked tables named so far
		std::string Joins;                         // the tables beside t0
		std::map<std::string, std::string> Joined; // the way to a linked table -> what it is known as
		std::string Where;                         // with the word itself; empty when every record is meant
	};

} // namespace Strata::Core
