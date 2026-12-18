// What a client sent, turned into values: every name looked up, every value converted to its field's type.
#pragma once
#include "server/ServerRequest.h"

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>

namespace Strata::Server
{
	// A request's body as a JSON object; an empty body is an empty one.
	FJson ParseBody(const std::string& Body);

	void RefuseUnknownKeys(const FJson& In, std::initializer_list<const char*> Known, const char* Action);

	// The whole number under a key, from 0 to `Most`; nothing when the request does not give it. `Expected`: what anything
	// else is refused with.
	std::optional<int64_t> NumberUnder(const FJson& In, const char* Key, int64_t Most, const char* Expected);

	// A value of one type, or a refusal that says what `What` expects.
	st_value BooleanFrom(const FJson& Json, const std::string& What);
	st_value WholeNumberFrom(const FJson& Json, const std::string& What);
	st_value NumberFrom(const FJson& Json, const std::string& What);
	// `Expected`: what the text has to be, like "a date".
	st_value TextFrom(const FJson& Json, const std::string& What, const char* Expected = "text");
	// A value whose type the request itself decides (search values, "any value" arguments).
	st_value ValueOfAnyType(FRequest& ClientRequest, const FJson& Json, const std::string& What);

	FVals ValsFrom(FRequest& ClientRequest, const FModelClass* Model, const FJson& Json, const std::string& What);

	// Search conditions as Odoo writes them; null for none.
	FDomain& DomainFrom(FRequest& ClientRequest, const FModelClass* Model, const FJson& Json, uint32_t Limit);
	// The records a request is about: its "domain", or all of them, and the archived ones too with {"active_test": false}.
	FDomain& DomainUnder(FRequest& ClientRequest, const FModelClass* Model, const FJson& In, uint32_t Limit);
	// The "order" of a search, when it gives one.
	void OrderFrom(FDomain& Domain, const FJson& In);

	FRecordset RecordsFrom(FRequest& ClientRequest, FModelClass* Model, const FJson& In, bool bRequired);
} // namespace Strata::Server
