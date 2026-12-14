// Writes the statements that search, count and total a table (PostgresSearch.h).
#if defined(STRATA_HAVE_POSTGRES)

#	include "PostgresSearch.h"

#	include <Strata/Sdk.h>

namespace Strata::Core
{

	std::string QuotedName(PGconn* ServerConnection, const std::string& Name)
	{
		char* Pointer = PQescapeIdentifier(ServerConnection, Name.data(), Name.size());
		if (!Pointer)
		{
			// untested: only for a name that is no text, and names come from the code of apps
			throw FError(std::string("database error while quoting a name: ") + PQerrorMessage(ServerConnection));
		}
		std::string Out(Pointer);
		PQfreemem(Pointer);
		return Out;
	}

	const char* ComparisonSign(uint32_t OperatorCode)
	{
		return OperatorCode == ST_LT ? " < " : OperatorCode == ST_LE ? " <= "
		                                   : OperatorCode == ST_GT   ? " > "
		                                                             : " >= ";
	}

	// Which part of what was found is wanted.
	static std::string PageText(const FStorePage& Page)
	{
		return (Page.Limit ? " LIMIT " + std::to_string(Page.Limit) : "") + (Page.Offset ? " OFFSET " + std::to_string(Page.Offset) : "");
	}

	FSearchText::FSearchText(PGconn* InConnection, const std::string& InTable, const std::vector<FStoreTerm>& Terms, FParams& InParams)
		: Connection(InConnection), Params(InParams), Table(Quoted(InTable)), Where(Conditions(Terms, "t0"))
	{
		Where = Where.empty() ? "" : " WHERE " + Where;
	}

	std::string FSearchText::Records(const FStorePage& Page, const std::vector<std::string>& ColumnList)
	{
		std::string Select = "t0.id", Order;
		for (const std::string& Column : ColumnList)
		{
			Select += ", t0." + Quoted(Column);
		}
		for (const FStoreOrder& Key : Page.Order)
		{
			Order += std::string(Order.empty() ? "" : ", ") + ColumnOf(Key.Through, Key.Column) + (Key.bDescending ? " DESC" : "");
		}
		return "SELECT " + Select + " FROM " + Table + " t0" + Joins + Where + " ORDER BY " + (Order.empty() ? "t0.id" : Order) + PageText(Page);
	}

	std::string FSearchText::Count(uint32_t Most)
	{
		const std::string Rows = " FROM " + Table + " t0" + Where;
		return Most ? "SELECT count(*) FROM (SELECT 1" + Rows + " LIMIT " + std::to_string(Most) + ") counted" : "SELECT count(*)" + Rows;
	}

	std::string FSearchText::ColumnOf(const FStorePath& Through, const std::string& Column)
	{
		std::string Alias = "t0", Way;
		for (const FStoreStep& Step : Through)
		{
			Way += Step.Column + "/";
			const std::string From = Alias + "." + Quoted(Step.Column);
			const auto [Known, bNew] = Joined.try_emplace(Way, "o" + std::to_string(Joined.size()));
			Alias = Known->second;
			if (bNew)
			{
				Joins += " LEFT JOIN " + Quoted(Step.Table) + " " + Alias + " ON " + Alias + ".id = " + From;
			}
		}
		return Alias + "." + Quoted(Column);
	}

	// The conditions on the table known as `Alias`. Conditions on linked records become EXISTS
	// sub-selects, so the whole search stays one statement.
	std::string FSearchText::Conditions(const std::vector<FStoreTerm>& Terms, const std::string& Alias)
	{
		std::string Sql;
		for (const FStoreTerm& Term : Terms)
		{
			Sql += Sql.empty() ? "" : " AND ";
			Sql += Term.Group != FStoreTerm::Leaf ? Combined(Term, Alias) : Term.Link ? OfLinked(*Term.Link, Alias)
			                                                                          : Comparison(Term, Alias + "." + Quoted(Term.Column));
		}
		return Sql;
	}

	// All, any or not all of the conditions a term holds.
	std::string FSearchText::Combined(const FStoreTerm& Term, const std::string& Alias)
	{
		std::string Inner;
		if (Term.Group == FStoreTerm::Any)
		{
			for (const FStoreTerm& Part : Term.Parts)
			{
				Inner += std::string(Inner.empty() ? "" : " OR ") + "(" + Conditions({Part}, Alias) + ")";
			}
			return "(" + (Inner.empty() ? "FALSE" : Inner) + ")";
		}
		Inner = Conditions(Term.Parts, Alias);
		Inner = "(" + (Inner.empty() ? "TRUE" : Inner) + ")";
		// A comparison with a missing value is neither true nor false to PostgreSQL:
		// "not" counts it as not holding, the same as the comparison itself does.
		return Term.Group == FStoreTerm::Not ? "(" + Inner + " IS NOT TRUE)" : Inner;
	}

	// "A linked record exists that meets these conditions", or none does.
	std::string FSearchText::OfLinked(const FStoreLink& Link, const std::string& Alias)
	{
		const std::string Number = std::to_string(++Aliases), LinkAlias = "t" + Number;
		std::string From = Quoted(Link.Table) + " " + LinkAlias, Join;
		if (Link.Kind == FStoreLink::Parent)
		{
			Join = LinkAlias + ".id = " + Alias + "." + Quoted(Link.Column);
		}
		else if (Link.Kind == FStoreLink::Children)
		{
			Join = LinkAlias + "." + Quoted(Link.Column) + " = " + Alias + ".id";
		}
		else
		{
			From = Quoted(Link.RelationTable) + " r" + Number + " JOIN " + From + " ON " + LinkAlias + ".id = r" + Number + "." + Quoted(Link.RelationColumnOther);
			Join = "r" + Number + "." + Quoted(Link.RelationColumnMine) + " = " + Alias + ".id";
		}
		const std::string Inner = Conditions(Link.Terms, LinkAlias);
		return std::string(Link.bNegate ? "NOT " : "") + "EXISTS (SELECT 1 FROM " + From + " WHERE " + Join + (Inner.empty() ? "" : " AND " + Inner) + ")";
	}

	// One column beside one value.
	std::string FSearchText::Comparison(const FStoreTerm& Term, const std::string& ColumnText)
	{
		if (Term.OperatorCode == ST_EQ && Term.Value.IsNull())
		{
			return ColumnText + " IS NULL"; // an index answers this and "=", but not IS NOT DISTINCT FROM, which is both
		}
		const bool bList = Term.OperatorCode == ST_IN || Term.OperatorCode == ST_NOT_IN;
		const bool bNotPart = Term.OperatorCode == ST_NOT_LIKE || Term.OperatorCode == ST_NOT_ILIKE;
		if (bList)
		{
			Params.AddIds(Term.Ids);
		}
		else if (bNotPart || Term.OperatorCode == ST_LIKE || Term.OperatorCode == ST_ILIKE)
		{
			Params.AddAnyPart(Term.Value);
		}
		else
		{
			Params.Add(Term.Value);
		}
		const std::string Value = "$" + std::to_string(Params.Count());
		const std::string UnlessEmpty = "(" + ColumnText + " IS NULL OR " + ColumnText; // a missing value is not any of those asked about
		switch (Term.OperatorCode)
		{
			case ST_IN:
				return ColumnText + " = ANY(" + Value + "::bigint[])";
			case ST_NOT_IN:
				return UnlessEmpty + " <> ALL(" + Value + "::bigint[]))";
			case ST_LIKE:
			case ST_EQ_LIKE:
				return ColumnText + " LIKE " + Value + "::text";
			case ST_ILIKE:
			case ST_EQ_ILIKE:
				return ColumnText + " ILIKE " + Value + "::text";
			case ST_NOT_LIKE:
				return UnlessEmpty + " NOT LIKE " + Value + "::text)";
			case ST_NOT_ILIKE:
				return UnlessEmpty + " NOT ILIKE " + Value + "::text)";
			case ST_EQ:
				return ColumnText + " = " + Value;
			case ST_NE:
				return ColumnText + " IS DISTINCT FROM " + Value;
			case ST_LT:
			case ST_LE:
			case ST_GT:
			case ST_GE:
				return ColumnText + ComparisonSign(Term.OperatorCode) + Value;
			default:
				throw FError("unknown search operator");
		}
	}

	// What one grouping reads, the tables it needs going to `Joins`.
	std::string FSearchText::GroupColumn(const FStoreGroup& Group, size_t Place)
	{
		std::string Column;
		if (Group.RelationTable.Table.empty())
		{
			Column = ColumnOf(Group.Through, Group.Column);
		}
		else
		{
			const std::string Link = "links" + std::to_string(Place), Holder = ColumnOf(Group.Through, "id");
			Column = Link + "." + Quoted(Group.RelationTable.LinkedColumn);
			Joins += " LEFT JOIN " + Quoted(Group.RelationTable.Table) + " " + Link + " ON " + Link + "." + Quoted(Group.RelationTable.HolderColumn) + " = " + Holder;
			if (Group.Only)
			{
				Params.AddIds(*Group.Only);
				Joins += " AND " + Column + " = ANY($" + std::to_string(Params.Count()) + "::bigint[])";
			}
		}
		if (!Group.Zone.empty())
		{ // kept in UTC, read on that clock
			Params.Push(Group.Zone);
			Column = "(" + Column + " AT TIME ZONE 'UTC' AT TIME ZONE $" + std::to_string(Params.Count()) + "::text)";
		}
		if (Group.Ftype == ST_F_BOOL)
		{
			Column = "COALESCE(" + Column + ", false)"; // never set is not true: one group, as a search has it
		}
		if (!Group.Granularity.empty())
		{ // one of a fixed set of words, checked by the caller
			// untested (never so): it only takes longer
			const bool bDay = Group.Ftype == ST_F_DATE; // a date alone would go through the server's time zone, which takes half as long again
			Column = "date_trunc('" + Group.Granularity + "', " + Column + (bDay ? "::timestamp)::date" : ")");
		}
		return Column;
	}

	// A total of one column, or how many records there are.
	static std::string TotalOf(const FStoreAggregate& Total, const std::string& Column)
	{
		switch (Total.TotalKind)
		{
			case EAggregate::Sum:
				return "sum(" + Column + ")" + (Total.Ftype == ST_F_INT ? "::bigint" : "::float8");
			case EAggregate::Average:
				return "avg(" + Column + ")::float8";
			case EAggregate::Least:
				return "min(" + Column + ")";
			case EAggregate::Most:
				return "max(" + Column + ")";
			case EAggregate::Filled:
				return "count(" + Column + ")";
			case EAggregate::Different:
				return "count(DISTINCT " + Column + ")";
			case EAggregate::Records:
				break;
		}
		return "count(*)";
	}

	std::string FSearchText::Totals(const std::vector<FStoreGroup>& By, const std::vector<FStoreAggregate>& Aggregates, const FStorePage& Page)
	{
		std::string Select, Keys, Order;
		for (size_t Index = 0; Index < By.size(); ++Index)
		{
			Select += (Select.empty() ? "" : ", ") + GroupColumn(By[Index], Index);
			Keys += (Keys.empty() ? "" : ", ") + std::to_string(Index + 1);
		}
		for (const FStoreAggregate& Total : Aggregates)
		{
			Select += (Select.empty() ? "" : ", ") + TotalOf(Total, Total.Column.empty() ? std::string() : ColumnOf(Total.Through, Total.Column));
		}
		for (const auto& [Column, bDescending] : Page.ByResult)
		{
			Order += std::to_string(Column + 1) + (bDescending ? " DESC NULLS LAST, " : ", ");
		}
		return "SELECT " + (Select.empty() ? std::string("1") : Select) + " FROM " + Table + " t0" + Joins + Where + (Keys.empty() ? "" : " GROUP BY " + Keys + " ORDER BY " + Order + Keys) + PageText(Page);
	}

} // namespace Strata::Core

#endif
