// Takes ids from a table's sequence (PostgresRecordIds.h): more each time, up to a limit.

#include "storage/PostgresRecordIds.h"

#include <algorithm>
#include <cstdlib>

namespace Strata::Core
{

	st_id FRecordIds::Next(const std::string& Table)
	{
		FTakenIds& Taken = Tables[Table];
		if (Taken.Spare.empty())
		{
			Taken.Block = Taken.Block ? std::min<uint32_t>(Taken.Block * 2, 2048) : 8;
			FParams Params;
			Params.Add(FVal::OfStr(std::string(Connection.QuotedName(Table).Text())));
			Params.Add(FVal::OfInt(Taken.Block));
			const FQueryResult Result = Connection.RunPrepared("SELECT nextval(pg_get_serial_sequence($1, 'id')) FROM generate_series(1, $2::int)", Params, "taking record ids");
			for (int Row = PQntuples(Result.get()) - 1; Row >= 0; --Row)
			{
				Taken.Spare.push_back(std::strtoll(PQgetvalue(Result.get(), Row, 0), nullptr, 10));
			}
		}
		const st_id Id = Taken.Spare.back();
		Taken.Spare.pop_back();
		return Id;
	}

} // namespace Strata::Core
