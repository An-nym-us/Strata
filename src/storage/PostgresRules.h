// The rules PostgreSQL itself keeps for a table: no two rows alike in some columns, or a condition on every row.
#pragma once

#include "storage/PostgresStatements.h"

#include <map>
#include <string>
#include <vector>

namespace Strata::Core
{

	// What a rule says is kept beside it, as a comment: PostgreSQL writes rules in its own words, so what it
	// shows could not be compared. A rule of these that is missing is added, one that says something else
	// is made again, and one that is not among them goes: an app that left, or an earlier version, put it
	// there. A rule without such a comment was made by somebody else and is left alone, unless it has the
	// name of one of these.
	class FPostgresRules
	{
	public:
		FPostgresRules(FPostgresConnection& InConnection, FStatements& InStatements)
			: Connection(InConnection), Statements(InStatements)
		{
		}

		// Makes these the rules of the table, named as they are kept in it, and gives them back with those names.
		std::vector<FStoreConstraint> Ensure(const std::string& Table, const std::vector<FStoreConstraint>& Rules);

	private:
		std::map<std::string, std::string> Existing(const std::string& Table);
		void Add(const std::string& Table, const std::string& Name, const FSql& Says, bool bReplaces);
		FSql Definition(const FStoreConstraint& Rule) const;
		FSql Conditions(const std::vector<FStoreTerm>& Terms, const FSql& Joiner) const;
		FSql Comparison(const FStoreTerm& Term) const;
		FSql QuotedValue(const FVal& Value) const;

		FPostgresConnection& Connection;
		FStatements& Statements;
	};

} // namespace Strata::Core
