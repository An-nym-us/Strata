// Records as files and files as records: exporting, importing and printing for a request (Exchange.h and Print.h do the work).
#pragma once
#include "server/ServerRequest.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Strata::Server
{
	// Does the import; `Progress` is told how many of the rows are done, and may throw to end it.
	FJson ImportRows(FRequest& ClientRequest, FModelClass* Model, const FJson& In, const std::function<void(int64_t, int64_t)>& Progress);
	// Does an export that was kept for later: the file is kept for whoever asked, on no record, and the answer says which it
	// is, {"file": {"id", "name", "kind", "size", "small"}, "rows"}. `Progress` is told how many of the records are written.
	FJson ExportToFile(FRequest& ClientRequest, FModelClass* Model, const FJson& In, const std::function<void(int64_t, int64_t)>& Progress);

	// POST /api/sheets/read and /api/sheets/write: turns a file into rows and rows into a file. No record is asked for.
	FReply AnswerSheets(bool bPost, const std::vector<std::string>& Parts, const std::string& Body);
	// The printers the person may print on, for the Print menu: [{"id", "name", "on"}]; "on" while its machine asked for work
	// in the last minute.
	FJson PrintersFor(FRequest& ClientRequest);

} // namespace Strata::Server
