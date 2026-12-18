// The rules of a table (PostgresRules.h): which are added and which go, and how a rule is written in SQL.

#include "storage/PostgresRules.h"

#include "storage/PostgresNames.h"
#include "storage/PostgresSearch.h"

#include <set>

namespace Strata::Core
{

	static constexpr const char* Ours = "strata: "; // what the comment beside a rule of this framework starts with

	std::vector<FStoreConstraint> FPostgresRules::Ensure(const std::string& Table, const std::vector<FStoreConstraint>& Rules)
	{
		std::vector<FStoreConstraint> Named = Rules;
		for (FStoreConstraint& Rule : Named)
		{
			Rule.Name = PostgresRuleName(Connection, Statements, Table, Rule.Name);
		}
		const std::map<std::string, std::string> Have = Existing(Table);
		std::set<std::string> Wanted;
		for (const FStoreConstraint& Rule : Named)
		{
			Wanted.insert(Rule.Name);
		}
		for (const auto& [Name, Says] : Have)
		{
			if (!Wanted.count(Name) && Says.rfind(Ours, 0) == 0)
			{
				Statements.InTransaction([&]
				{ Statements.RunStatement("ALTER TABLE " + Connection.QuotedName(Table) + " DROP CONSTRAINT " + Connection.QuotedName(Name), "taking a rule away"); });
			}
		}
		for (const FStoreConstraint& Rule : Named)
		{
			const FSql What = Definition(Rule);
			const auto Was = Have.find(Rule.Name);
			if (Was == Have.end() || Was->second != Ours + std::string(What.Text()))
			{
				Add(Table, Rule.Name, What, Was != Have.end());
			}
		}
		return Named;
	}

	// The rules the table has: by name, what the comment beside each says.
	std::map<std::string, std::string> FPostgresRules::Existing(const std::string& Table)
	{
		FParams Params;
		Params.Add(FVal::OfStr(std::string(Connection.QuotedName(Table).Text())));
		const FQueryResult Result = Statements.RunPrepared("SELECT conname, obj_description(oid, 'pg_constraint') FROM pg_constraint WHERE conrelid = to_regclass($1) AND contype IN ('u', 'c')", Params,
		                                                   "checking the rules of a table");
		std::map<std::string, std::string> Have;
		for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
		{
			Have[PQgetvalue(Result.get(), Row, 0)] = PQgetvalue(Result.get(), Row, 1);
		}
		return Have;
	}

	// `bReplaces`: there is one of that name already, which says something else.
	void FPostgresRules::Add(const std::string& Table, const std::string& Name, const FSql& Says, bool bReplaces)
	{
		const FSql Alter = "ALTER TABLE " + Connection.QuotedName(Table);
		const std::string Doing = "adding the rule \"" + Name + "\"";
		Statements.InTransaction([&]
		{
			if (bReplaces)
			{
				Statements.RunStatement(Alter + " DROP CONSTRAINT " + Connection.QuotedName(Name), Doing.c_str());
			}
			Statements.RunStatement(Alter + " ADD CONSTRAINT " + Connection.QuotedName(Name) + " " + Says, Doing.c_str());
			Statements.RunStatement("COMMENT ON CONSTRAINT " + Connection.QuotedName(Name) + " ON " + Connection.QuotedName(Table) + " IS " + QuotedValue(FVal::OfStr(Ours + std::string(Says.Text()))), Doing.c_str());
		});
	}

	// What a rule says, as SQL.
	FSql FPostgresRules::Definition(const FStoreConstraint& Rule) const
	{
		if (Rule.Unique.empty())
		{
			const FSql Sql = Conditions(Rule.Check, " AND ");
			return "CHECK (" + (Sql.IsEmpty() ? FSql("TRUE") : Sql) + ")";
		}
		FSql What;
		for (const std::string& Column : Rule.Unique)
		{
			What += (What.IsEmpty() ? FSql("UNIQUE (") : FSql(", ")) + Connection.QuotedName(Column);
		}
		return What + ")";
	}

	FSql FPostgresRules::Conditions(const std::vector<FStoreTerm>& Terms, const FSql& Joiner) const
	{
		FSql Sql;
		for (const FStoreTerm& Term : Terms)
		{
			if (!Sql.IsEmpty())
			{
				Sql += Joiner;
			}
			if (Term.Group == FStoreTerm::Leaf)
			{
				Sql += Comparison(Term);
				continue;
			}
			const FSql Inner = Conditions(Term.Parts, Term.Group == FStoreTerm::Any ? FSql(" OR ") : FSql(" AND "));
			const FSql Empty = Term.Group == FStoreTerm::Any ? FSql("FALSE") : FSql("TRUE");
			Sql += (Term.Group == FStoreTerm::Not ? FSql("NOT (") : FSql("(")) + (Inner.IsEmpty() ? Empty : Inner) + ")";
		}
		return Sql;
	}

	// One column beside one value, or a list of ids.
	FSql FPostgresRules::Comparison(const FStoreTerm& Term) const
	{
		const FSql ColumnText = Connection.QuotedName(Term.Column);
		if (Term.OperatorCode == ST_IN || Term.OperatorCode == ST_NOT_IN)
		{
			FSql List;
			for (st_id Id : Term.Ids)
			{
				List += (List.IsEmpty() ? FSql() : FSql(",")) + FSql::Number(Id);
			}
			if (List.IsEmpty())
			{
				return Term.OperatorCode == ST_IN ? FSql("FALSE") : FSql("TRUE");
			}
			return ColumnText + (Term.OperatorCode == ST_IN ? FSql(" IN (") : FSql(" NOT IN (")) + List + ")";
		}
		if (Term.Value.IsNull())
		{
			if (Term.OperatorCode != ST_EQ && Term.OperatorCode != ST_NE)
			{
				throw FError("a rule can compare with no value only with = or !=");
			}
			return ColumnText + (Term.OperatorCode == ST_EQ ? FSql(" IS NULL") : FSql(" IS NOT NULL"));
		}
		const FSql ParameterText = QuotedValue(Term.Value);
		switch (Term.OperatorCode)
		{
			case ST_EQ:
				return ColumnText + " = " + ParameterText;
			case ST_NE:
				return ColumnText + " <> " + ParameterText;
			case ST_LT:
			case ST_LE:
			case ST_GT:
			case ST_GE:
				return ColumnText + ComparisonSign(Term.OperatorCode) + ParameterText;
			case ST_LIKE:
				return "strpos(" + ColumnText + ", " + ParameterText + ") > 0";
			case ST_ILIKE:
				return "strpos(lower(" + ColumnText + "), lower(" + ParameterText + ")) > 0";
			default:
				throw FError("a rule cannot use this comparison");
		}
	}

	// A value written into the text of a statement, for the one place parameters
	// cannot go: the definition of a rule.
	FSql FPostgresRules::QuotedValue(const FVal& Value) const
	{
		switch (Value.Type)
		{
			case ST_BOOL:
				return Value.IntValue ? FSql("TRUE") : FSql("FALSE");
			case ST_INT:
			case ST_REF:
				return FSql::Number(Value.IntValue);
			case ST_FLOAT:
				return FSql::Fraction(Value.FloatValue);
			case ST_DATE: // quoted by libpq as every text, so the statement holds whatever the text: the same as before for a date
				return Connection.QuotedText(Wire::AsText(Value)) + "::date";
			case ST_DATETIME:
				return Connection.QuotedText(Wire::AsText(Value)) + "::timestamp";
			default:
				return Connection.QuotedText(Value.StringValue);
		}
	}

} // namespace Strata::Core
