// Strata: records as files and back. Export writes the records a search finds as an Excel workbook or
// a CSV file; import makes and changes records from the rows of one. What a person may see and do is
// what it is everywhere else: export reads as them, import creates and writes as them.
#pragma once
#include "Core.h"

#include <json.hpp>

#include <functional>

namespace Strata::Server::Exchange
{
	using FJson = nlohmann::ordered_json; // keeps fields in the order they were declared

	// A request that is not put together as these functions ask.
	struct FMalformed : FError
	{
		using FError::FError;
	};

	// {"fields": ["name", "partner_id/city"], "format": "xlsx" or "csv", "compatible": true}: a file of
	// these records, as {"name", "data" (base64), "rows"}. "compatible" heads the columns with the
	// fields' own names, as an import takes them. For holders of base.group_allow_export.
	FJson Export(Core::FEnv* Env, Core::FModelClass* Model, const FRecordset& Records, const FJson& In);

	// Turns {"field": value} as a client sends it into values to save, with the same checks.
	using FValuesOf = std::function<FVals(const Core::FModelClass*, const FJson&)>;
	// {"fields": ["name", "partner_id/id", null], "rows": [["Ada", "base.main_partner", "left out"]], each a
	// text, or a number, which is read the same whatever "decimal" says,
	// "mode": "test", "save" or "good", "dates": "iso", "dmy" or "mdy", "decimal": "." or ",",
	// "tracking": true}. "test" saves nothing and says what would go wrong; "save" saves all of it or
	// nothing; "good" saves the rows that can be saved. Gives {"saved", "created", "updated", "ids",
	// "failed": [rows], "problems": [{"row", "column", "message", "warning"}], "more_problems"}.
	FJson Import(Core::FEnv* Env, Core::FModelClass* Model, const FJson& In, const FValuesOf& Values);

	// {"data": base64, "sheet", "separator"}: a file a person chose, as {"sheets", "sheet", "separator", "rows"}:
	// texts, and numbers where a workbook holds numbers.
	FJson ReadFile(const FJson& In);
	// {"name", "rows": [[...]], "format"}: rows a client has, as a file.
	FJson MakeFile(const FJson& In);
} // namespace Strata::Server::Exchange
