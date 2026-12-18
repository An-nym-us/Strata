// The types of columns (PostgresColumnTypes.h), asked of PostgreSQL and kept.

#include "storage/PostgresColumnTypes.h"

namespace Strata::Core
{

	const FColumnTypes::FTypes& FColumnTypes::TypesOf(const std::string& Table)
	{
		const auto Found = Known.find(Table);
		if (Found != Known.end())
		{
			return Found->second;
		}
		FParams Params;
		Params.Add(FVal::OfStr(std::string(Connection.QuotedName(Table).Text())));
		const FQueryResult Result = Connection.RunPrepared("SELECT attname, format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = to_regclass($1) AND attnum > 0 AND NOT attisdropped", Params,
		                                                   "reading the columns of a table");
		FTypes Types;
		for (int Row = 0, RowCount = PQntuples(Result.get()); Row < RowCount; ++Row)
		{
			const std::string Type = PQgetvalue(Result.get(), Row, 1);
			if (!FSql::IsPlainTypeName(Type))
			{
				throw FFault("table '" + Table + "' has a column of a type Strata does not make: " + Type);
			}
			Types[PQgetvalue(Result.get(), Row, 0)] = Type;
		}
		return Known.emplace(Table, std::move(Types)).first->second;
	}

	const std::string& FColumnTypes::TypeOf(const std::string& Table, const std::string& Column)
	{
		const FTypes& Types = TypesOf(Table);
		auto Found = Types.find(Column);
		if (Found == Types.end())
		{
			Forget(Table); // the table may have gained the column since
			const FTypes& Again = TypesOf(Table);
			Found = Again.find(Column);
			if (Found == Again.end())
			{
				throw FError("table '" + Table + "' has no column '" + Column + "'");
			}
		}
		return Found->second;
	}

} // namespace Strata::Core
