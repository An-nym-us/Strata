// What a request may ask of a model's records: the actions there are, and running one by its name. Each takes the request's
// body and gives the answer's; what they refuse is thrown.
#pragma once
#include "server/ServerRequest.h"

#include <cstdint>
#include <functional>
#include <set>
#include <string>

namespace Strata::Server
{
	// The actions every model has, by name, besides its methods.
	const std::set<std::string>& BuiltIn();

	// Runs an action: one of BuiltIn(), or "call/<method>".
	// Any action may come with "context": what travels with the work, as in Odoo
	// ({"active_test": false, "default_partner_id": 7, "date": "2026-01-31"}).
	FJson RunActionInContext(FRequest& ClientRequest, FModelClass* Model, const std::string& Action, const FJson& In);

	// ---- ServerActions.cpp

	FJson DoSearch(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	// How many records a search would find, without fetching them.
	FJson DoCount(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	FJson DoRead(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	FJson DoCreate(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	// The same values for several records, or, as "each", its own for each of them: all of it or nothing.
	FJson DoWrite(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	// Records put in the order given, by a whole number field that keeps it. `moved`, a record that was
	// dragged, gets its new values first: {"id": 7, "values": {"stage_id": 3}}, all of it or nothing.
	// The list may be the first part of a longer one, so the last keeps its number and those above get
	// lower ones, and only where the order is not already right: what comes after them, which was not
	// sent, stays after them. Two with the same number keep the order they have by the model's own.
	FJson DoResequence(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	FJson DoUnlink(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	FJson DoCopy(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	FJson DoDefaultGet(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	FJson DoNameSearch(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	// {"id"?, "values", "field"}: what a form holds after a field changed, and, when its onchange methods
	// warned, {"warning": {"title", "message", "type"}}: text for the person, deciding nothing.
	FJson DoOnchange(FRequest& ClientRequest, FModelClass* Model, const FJson& In);
	// {"id"?, "values"}: what saving a form of roles or access would take from the person saving it, asked while they fill
	// it in: {"warning": "..."}, empty when nothing. The save is made and taken back; other models are not asked.
	FJson DoCheckSave(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	FJson DoExists(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	// ---- ServerCall.cpp

	// Calls a method of the model, as an app declared it.
	FJson DoCall(FRequest& ClientRequest, FModelClass* Model, const std::string& Name, const FJson& In);

	// ---- ServerGroups.cpp

	// Totals of records by group, for lists, boards and charts.
	FJson DoReadGroup(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	// ---- ServerSheets.cpp

	// The records named, or all those a search finds, as a file; see Exchange.h.
	FJson DoExport(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	// "later": "Import into Contacts" has it run as a background job under that name, and gives {"job": id}: for files that take long.
	FJson DoImport(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	// {"ids": [...], "document": id}: the records as a PDF. {"keep": true}: added as a file of the person asking, for a message to
	// carry, instead of being sent whole.
	FJson DoPrint(FRequest& ClientRequest, FModelClass* Model, const FJson& In);

	// ---- ServerBoundActions.cpp

	// {"action": id, "ids": [...]}: a server action of the model run on those records, as the person. {"result": what to show
	// next (an action, a text, or null)}.
	FJson DoRunAction(FRequest& ClientRequest, FModelClass* Model, const FJson& In);
	// The server actions the model's lists and forms offer the person in their Actions menu: [{"id", "name", "views"}].
	FJson BoundActions(FRequest& ClientRequest, const FModelClass* Model);
	// What a menu entry or a result leading to a server, address or client action gives the client: {"model", "id", "name"}
	// and, by kind, "res_model"; "url" and "target"; or "tag" and "params". Null for one the person may not use, or of no such kind.
	FJson OtherActionJson(FRequest& ClientRequest, const std::string& Kind, st_id Id);
} // namespace Strata::Server
